//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/cbor_graph.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/frame_stack.h>
#include <sgcl/core/detail/lent.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/encoding/cbor.h>   // cbor_graph.h compiles after it
#include <sgcl/encoding/detail/cbor_graph.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/detail/graph.h>
#include <sgcl/encoding/detail/kept_way.h>
#include <sgcl/encoding/detail/text_block.h>
#include <sgcl/encoding/detail/utf8_check.h>
#include <sgcl/encoding/error.h>
#include <src/core/detail/stack_guard.h>
#include <src/encoding/detail/held_entries.h>
#include <src/encoding/detail/kept_way.h>
#include <src/encoding/detail/plain_copies.h>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        namespace {
            // What a level by calls below CallLevels says where the thread's
            // stack runs short (the frames take every other level)
            constexpr const char* WriterNetWords = "nesting too deep for the thread's stack (in a set, a map or a getter's value, written by calls)";
            constexpr const char* ReaderNetWords =
                "nesting too deep for the thread's stack (read by calls: the elements of a vector, a deque or a list of values or of a list of pointers, or a setter's value with none of its own to make)";
            constexpr const char* CountChangedWords = "the program's code changed the count of a container being read (a setter)";
            constexpr const char* ShortenedWords = "a vector shortened while it was written";
            // a level's place found again after the program's code ran (a
            // getter, a to_text) and gone: an element of a vector or a deque
            // it lay in erased, an optional emptied, another alternative

            // A sequence in place the frames read element by element, by
            // its index: a vector's or a deque's of pointers (each element's
            // object made where the element lies and held while it is read;
            // a program's own container's clear and adds are followed by the
            // frames' more(), which finds its place again: DESIGN 1568).
            // Every other one in place is read by the calls' code inside its
            // own read_elements
            SGCL_INLINE_HOT bool by_index(const ValueOps* seq) noexcept {
                return seq->element_of && seq->inner()->kind == ValueKind::pointer;
            }

            // A map's key as the map's key type writes it: an integer key
            // an integer, every other its text
            SGCL_INLINE_HOT void map_key(TextBlock& out, const ValueOps* key, std::string_view text) {
                if (key->kind == ValueKind::signed_integer) {
                    int64_t k = 0;
                    std::from_chars(text.data(), text.data() + text.size(), k);
                    cg_int(out, k);
                } else if (key->kind == ValueKind::unsigned_integer) {
                    uint64_t k = 0;
                    std::from_chars(text.data(), text.data() + text.size(), k);
                    cg_head(out, 0, k);
                } else {
                    cg_head(out, 3, text.size());
                    out.append(text);
                }
            }

            // The writer inside a value written by calls, for a scope
            struct WithinCalls {
                bool& within;
                bool was;

                explicit WithinCalls(bool& w) noexcept
                : within(w), was(w) {
                    within = true;
                }

                ~WithinCalls() {
                    within = was;
                }

                WithinCalls(const WithinCalls&) = delete;
                WithinCalls& operator=(const WithinCalls&) = delete;
            };

            // A head read where it lies, failing nowhere (the count's)
            struct PeekHead {
                uint8_t major;
                uint8_t info;
                uint64_t n;
            };

            SGCL_INLINE_HOT bool peek_head(const uint8_t*& q, const uint8_t* end, PeekHead& h) noexcept {
                if (q >= end) {
                    return false;
                }
                const uint8_t b = *q++;
                h.major = b >> 5;
                h.info = b & 31;
                if (h.info < 24) {
                    h.n = h.info;
                    return true;
                }
                if (h.info > 27) {
                    return false;   // reserved, or an indefinite length: refused
                }
                const size_t k = size_t(1) << (h.info - 24);
                if (size_t(end - q) < k) {
                    return false;
                }
                h.n = 0;
                for (size_t i = 0; i < k; ++i) {
                    h.n = h.n << 8 | *q++;
                }
                return true;
            }

            // The key a map's head made of an integer key gives: its digits
            std::string integer_key(const PeekHead& k) {
                if (k.major == 0) {
                    return std::to_string(k.n);
                }
                return k.n <= uint64_t(INT64_MAX) ? std::to_string(-int64_t(k.n) - 1) : std::string("-18446744073709551616");
            }

            // Whether the key type of a map refuses a key's text: asked of
            // the map's own reading, with a reading of its value that
            // refuses at once (the map unchanged), as read_entries refuses it
            bool key_refused(const ValueOps* ops, void* p, std::string_view key) {
                struct Probe {
                    const std::string_view* key;
                    bool given;
                } probe{&key, false};
                const EntryStatus st = ops->read_entries(p, &probe, [](void* c, std::string_view& k) {
                    auto& x = *static_cast<Probe*>(c);
                    if (x.given) {
                        return false;
                    }
                    x.given = true;
                    k = *x.key;
                    return true;
                }, [](void*, void*) { return false; });
                return st == EntryStatus::bad_key;
            }
        }

        void cg_double(TextBlock& out, double d) {
            uint16_t h;
            if (cbor_half(d, h)) {
                out += char(0xf9);
                out += char(h >> 8);
                out += char(h);
                return;
            }
            const float f = float(d);
            if (double(f) == d) {
                const uint32_t b = std::bit_cast<uint32_t>(f);
                out += char(0xfa);
                for (int s = 24; s >= 0; s -= 8) {
                    out += char(b >> s);
                }
                return;
            }
            const uint64_t b = std::bit_cast<uint64_t>(d);
            out += char(0xfb);
            for (int s = 56; s >= 0; s -= 8) {
                out += char(b >> s);
            }
        }

        SGCL_NOINLINE bool CborGraphWriter::_fail(const char* words) {
            if (!failure) {
                failure = error(errc::unsupported_value, 0, string(words));
                ErrorAccess::without_place(*failure);
            }
            return false;
        }

        bool CborGraphWriter::_value(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            if (depth >= _calls) [[unlikely]] {
                if (!_within) {
                    return _by_frames(p, ops, list, f, depth);
                }
                if (sgcl::detail::stack_low()) {
                    return _fail(WriterNetWords);
                }
            }
            ViewBarrier barrier;
            for (;;) {
                if (depth > GraphCount::MaxDepth) {
                    return _fail("a chain of values nested deeper than 1000");
                }
                if (ops->kind != ValueKind::optional && ops->kind != ValueKind::pointer) {
                    break;
                }
                if (!ops->has_value(p)) {
                    _out += char(0xf6);
                    return true;
                }
                const void* object = ops->value(p);
                if (ops->kind == ValueKind::pointer) {
                    if (_count.shared(object, ops->inner())) {
                        if (_staged && _marked(p, ops, object, list, f, depth)) [[unlikely]] {
                            return true;   // written where its mark falls, once the hashed map's entries are in order
                        }
                        if (_shared_head(object, ops->inner())) {
                            return true;   // a reference to it, written before
                        }
                    }
                    barrier.raise(views);   // an object: under the call's view alone, as the count walks it
                }
                _pass_way(p, object, ops);
                p = object;
                ops = ops->inner();
                ++depth;
            }
            if (!views.empty()) [[unlikely]] {
                if (const MapperTable* t = views.find(ops)) {
                    if (t->value_form && t->value_form->get && (ops->kind != ValueKind::record || !t->count)) {
                        // rules-lint: ok calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
                        return _value_form(p, ops, *t, depth);
                    }
                    if (ops->kind != ValueKind::record) {
                        if (const MapperEntry* first = first_readable(*t)) {
                            if (entries_kind(ops)) {
                                // a pair, a tuple, a container through a view
                                // of named entries, one readable at least: a
                                // map of the view's readable entries, as json
                                // writes an object of them, the type plain
                                // below (DESIGN 1528)
                                ViewScope plain(views, ops);
                                // rules-lint: ok calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
                                return _record_of(*t, p, depth);
                            }
                            // a scalar: the map of its first readable
                            // representation alone (DESIGN 1538)
                            // rules-lint: ok calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
                            return _representation_of(*t, p, ops, list, f, depth);
                        }
                    }
                }
            }
            switch (ops->kind) {
                case ValueKind::record:
                    return _record(p, ops, depth);
                case ValueKind::sequence:
                case ValueKind::fixed:
                case ValueKind::set:
                    // calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
                    return _sequence(p, ops, list, f, depth);
                case ValueKind::map:
                    // a hash map straight to its own walk: no frame of _map's
                    // on the stack a level
                    return ops->hashed ? _sorted_map(p, ops, list, f, depth) : _map(p, ops, list, f, depth);
                case ValueKind::tuple:
                    // rules-lint: ok calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
                    return _tuple(p, ops, list, f, depth);
                case ValueKind::variant:
                    // rules-lint: ok calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
                    return _variant(p, ops, list, f, depth);
                default:
                    return _scalar(p, ops);
            }
        }

        SGCL_NOINLINE bool CborGraphWriter::_shared_head(const void* object, const ValueOps* type) {
            bool fresh;
            const size_t at = _index.emplace(object, nullptr, _count.views.types->of(type), _index.size(), fresh);
            if (!fresh) {
                cg_head(_out, 6, 29);
                cg_head(_out, 0, _index.word(at));
                return true;
            }
            cg_head(_out, 6, 28);
            return false;
        }

        // Whether an enumeration's type is unsigned: its set_int refuses -1
        // (core's table keeps no sign; DESIGN 1565, round 4)
        static SGCL_NOINLINE bool cg_enum_unsigned(const ValueOps* ops) noexcept {
            alignas(uint64_t) unsigned char scratch[sizeof(uint64_t)] = {};
            return !ops->set_int(scratch, -1);
        }

        SGCL_NOINLINE bool CborGraphWriter::_scalar(const void* p, const ValueOps* ops) {
            switch (ops->kind) {
                case ValueKind::boolean:
                    _out += char(ops->get_bool(p) ? 0xf5 : 0xf4);
                    return true;
                case ValueKind::signed_integer:
                    cg_int(_out, ops->get_int(p));
                    return true;
                case ValueKind::enumeration: {
                    const int64_t v = ops->get_int(p);
                    // an unsigned 64-bit enum's value of 2^63 or more, which
                    // get_int gives negative: the unsigned integer it is (a
                    // narrower unsigned type's is never negative; DESIGN 1565,
                    // round 4)
                    if (v < 0 && ops->size == 8 && cg_enum_unsigned(ops)) [[unlikely]] {
                        cg_head(_out, 0, ops->get_uint(p));
                    } else {
                        cg_int(_out, v);
                    }
                    return true;
                }
                case ValueKind::unsigned_integer:
                    cg_head(_out, 0, ops->get_uint(p));
                    return true;
                case ValueKind::floating:
                    cg_double(_out, ops->get_double(p));
                    return true;
                case ValueKind::string:
                case ValueKind::text: {
                    if (ops->byte_data) {
                        // a string's characters where they lie (sgcl::string,
                        // std::string: no code of the program, DESIGN 1564)
                        const size_t n = ops->count(p);
                        cg_head(_out, 3, n);
                        _out.append(reinterpret_cast<const char*>(ops->byte_data(p)), n);
                        return true;
                    }
                    const string s = ops->get_text(p);
                    cg_head(_out, 3, s.size());
                    _out.append(s.data(), s.size());
                    return true;
                }
                case ValueKind::json:
                case ValueKind::custom_json: {
                    const auto bytes = cbor::from_json(ops->to_json(p)).to_bytes();
                    _out.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                    return true;
                }
                default:
                    return true;
            }
        }

        SGCL_NOINLINE bool CborGraphWriter::_sequence(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            if (ops->bytes) {
                std::string raw;
                ops->for_each(p, &raw, [](void* c, const void* e) {
                    static_cast<std::string*>(c)->push_back(char(*static_cast<const std::byte*>(e)));
                    return true;
                });
                cg_head(_out, 2, raw.size());
                _out.append(raw.data(), raw.size());
                return true;
            }
            if (written_from_copies(p, ops, views)) [[unlikely]] {
                // std's iteration holds no element the program's code may erase
                if (const int r = _copied(p, ops, list, f, depth); r >= 0) {
                    return r == 1;
                }
            }
            const ContainerClass cls = container_class(ops);
            const size_t told = ops->count(p);
            if (cls != ContainerClass::library) [[unlikely]] {
                p = _counted_again(p);   // a count not the library's (a program's, std's over an allocator's pointer): the container found again
            }
            const size_t head = _out.size();
            cg_head(_out, 4, told);
            const ValueOps* in = ops->inner();
            const bool indexed = ops->kind == ValueKind::fixed || (ops->kind == ValueKind::sequence && ops->in_place && ops->element_of && cls != ContainerClass::program);
            if (_leaf(in, depth + 1) && runs_no_code(in, views)) {
                // numbers or texts: each written at once, no code of the
                // program's run
                struct Leaf {
                    CborGraphWriter* w;
                    const ValueOps* in;
                } leaf{this, in};
                return ops->for_each(p, &leaf, [](void* c, const void* e) {
                    auto* x = static_cast<Leaf*>(c);
                    return x->w->_scalar(e, x->in);
                });
            }
            if (indexed && told && _elements_run_code(p, ops, depth)) {
                return _indexed(p, ops, told, list, f, depth, cls == ContainerClass::standard);
            }
            if (!indexed && elements_held(ops) && value_runs_code(in, views)) {
                // a set's or a list's of the library's node containers whose
                // elements' writing may run the program's code: each node
                // held, never the container's own iteration, which would step
                // from a node the code erased (package 1576)
                return _held_elements(p, ops, head, told, list, f, depth);
            }
            // a list's or another sequence's elements, each by its position
            // in the container's own iteration (which keeps it while the
            // container stays: a text's to_text, a to_json and the rest of
            // the program's code an element runs may move the container
            // itself, the element of a vector it lies in, the vector grown;
            // its iteration, over what it was, then stopped and taken up in
            // the container where it lies now, past the elements written; a
            // hashed one, whose copy need not keep the order, or one gone, a
            // std::logic_error); or a vector's, a deque's or a fixed array's
            // whose writing runs none of the program's code (plain records):
            // nothing changes the container meanwhile, no way kept
            struct Ctx {
                CborGraphWriter* w;
                const ValueOps* in;
                const MapperTable* list;
                const MapperEntry* f;
                uint32_t depth;
                uint32_t links;
                bool anchor;
                size_t index;
                size_t skip;
                const void* container;
                const ValueOps* ops;
                KeptWay::Place place;
            } ctx{this, in, list, f, depth, _way.size(), !indexed && !runs_no_code(in, views), 0, 0, p, ops, _way.place(p)};
            for (;;) {
                const bool ok = ops->for_each(p, &ctx, [](void* c, const void* e) {
                    auto* x = static_cast<Ctx*>(c);
                    if (x->skip) {
                        --x->skip;   // written before the container moved
                        return true;
                    }
                    if (x->anchor) {
                        x->w->_way.pass_iterated(KeptWay::Iterated, x->container, e, x->ops, x->index);
                    }
                    if (!x->w->_value(e, x->in, x->list, x->f, x->depth + 1)) {
                        return false;
                    }
                    x->w->_way.back_to(x->links);
                    ++x->index;
                    return !x->anchor || x->w->_container_stays(x->container, x->place);
                });
                if (ok) {
                    if (ctx.index != told && ctx.anchor) [[unlikely]] {
                        _recount(head, told, ctx.index);   // its count changed under the iteration (another thread's, a program's container)
                    }
                    return true;
                }
                if (ctx.container == p) {
                    return false;   // an element failed
                }
                if (!found_by_position(ops)) [[unlikely]] {
                    KeptWay::gone();   // hashed, whose copy need not keep the order, or not of the library's list, iterated by code the library does not know
                }
                p = ctx.container;
                ctx.skip = ctx.index;
            }
        }

        SGCL_NOINLINE bool CborGraphWriter::_held_elements(const void* p, const ValueOps* ops, size_t head, size_t told, const MapperTable* list, const MapperEntry* f,
                                                           uint32_t depth) {
            // every element's node held from the start (walk_held_elements):
            // one the program's code erased meanwhile passed over, never
            // read, one it added not given; the element's way its node
            // (KeptWay::HeldEntry), its own code erasing it gone (DESIGN
            // 1514); the head, written before the elements with the count the
            // container had, made the count of those written
            const ValueOps* in = ops->inner();
            const KeptWay::Place place = _way.place(p);
            const uint32_t links = _way.size();
            size_t written = 0;
            const bool ok = walk_held_elements(_held_store, p, ops, true, [&](const void*) {
                return _way.again_or_throw(place);
            }, [] {
                KeptWay::gone();
            }, [&](const void* e, const void* node, const void* container) {
                _way.pass_held(container, e, ops, node);
                // calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
                if (!_value(e, in, list, f, depth + 1)) {
                    return false;
                }
                _way.back_to(links);
                ++written;
                return true;
            });
            if (ok && written != told) [[unlikely]] {
                _recount(head, told, written);
            }
            return ok;
        }

        SGCL_NOINLINE int CborGraphWriter::_copied(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            // the elements copied by core's plain walk, which runs nothing
            // of the program's, then written from the copies with no
            // iterator of std's alive: what the container held when the
            // write began, the head their count (DESIGN 1564)
            PlainCopies copies;
            if (!copies.gather(p, ops)) [[unlikely]] {
                return -1;   // not every part plain: the container's own iteration
            }
            cg_head(_out, 4, copies.size());
            const uint32_t links = _way.size();
            for (size_t i = 0; i < copies.size(); ++i) {
                const void* e = copies.at(i);
                _way.anchor(e);   // the writer's own copy: it stays where it is
                if (!_value(e, copies.ops(), list, f, depth + 1)) {
                    return 0;
                }
                _way.back_to(links);
            }
            return 1;
        }

        // A container a count not the library's (a program's size(), std's
        // over an allocator's pointer type) may have moved, found again as
        // after any of the program's code
        // (DESIGN 1507): its place taken from the addresses as they were
        // before the count (p and the way's last link, neither found again
        // since), the way then found again; gone, a std::logic_error
        const void* CborGraphWriter::_counted_again(const void* p) {
            const KeptWay::Place here = _way.place(p);
            return _way.again_or_throw(here);
        }

        bool CborGraphWriter::_container_stays(const void*& container, const KeptWay::Place& place) {
            const void* now = _way.again_or_throw(place);
            if (now == container) [[likely]] {
                return true;
            }
            container = now;
            return false;
        }

        SGCL_NOINLINE bool CborGraphWriter::_indexed(const void* p, const ValueOps* ops, size_t told, const MapperTable* list, const MapperEntry* f, uint32_t depth, bool standard) {
            // a vector, a deque, a fixed array: by index, the container's
            // place found again after each element whose writing may run
            // the program's code (a getter, a to_text), a vector's count
            // read again: its head is written, so a vector shorter now than
            // its head is a failure, as the frames fail it, never a place
            // past its end
            const KeptWay::Place here = _way.place(p);
            const bool fixed = ops->kind == ValueKind::fixed;
            for (size_t i = 0; i < told; ++i) {
                if (i) {
                    p = _way.again_or_throw(here);   // what the container lay in gone: a std::logic_error
                    if (!fixed && i >= ops->count(p)) [[unlikely]] {
                        return _fail(ShortenedWords);
                    }
                }
                const ValueOps* eo = nullptr;
                const void* ep = ops->element_of(p, i, &eo);
                if (!fixed) {
                    _way.pass(standard ? KeptWay::StandardElement : KeptWay::Element, p, ep, ops, i);
                }
                // calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
                if (!_value(ep, eo, list, f, depth + 1)) {
                    return false;
                }
            }
            _way.back_to(here.links);
            return true;
        }

        SGCL_NOINLINE bool CborGraphWriter::_elements_run_code(const void* p, const ValueOps* ops, uint32_t depth) {
            const ValueOps* eo = nullptr;
            const void* e = ops->element_of(p, 0, &eo);
            if (runs_no_code(eo, views)) {
                return false;
            }
            if (eo->kind != ValueKind::record || eo->per_object) {
                return true;
            }
            const MapperTable* t = record_table(e, eo, views, _frames, depth + 1);
            return !t || !plain_record(*t, views);
        }

        SGCL_NOINLINE bool CborGraphWriter::_map(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            if (ops->hashed) {
                return _sorted_map(p, ops, list, f, depth);
            }
            if ((!runs_no_code(ops->inner(), views) || !runs_no_code(ops->key())) && walked_held(ops)) {
                // the program's code runs for the entries: each node held,
                // staged as a hashed map's are and written in the map's own
                // order, the head the entries written (DESIGN 1558)
                return _sorted_map(p, ops, list, f, depth, true);
            }
            if (written_by_keys(p, ops, views)) [[unlikely]] {
                // a map of std's whose values run the program's code: from
                // copies of its entries made first, staged in its own order
                // (package 1576); decided here once (review R1-O4)
                return _sorted_map(p, ops, list, f, depth, true, true);
            }
            // a map no code of the program runs for, or one core holds no
            // entry of (a map of std's or the program's own, a flat map, a
            // key of its own JSON): the entries inside the map's own
            // iteration, where code that erases the entry it stands on or
            // grows the map is core's limit (DESIGN 1558)
            const size_t told = ops->count(p);
            if (container_class(ops) != ContainerClass::library) [[unlikely]] {
                p = _counted_again(p);   // a count not the library's: the map found again
            }
            cg_head(_out, 5, told);
            // the entries inside the map's own iteration, each value by its
            // position; the map moved by an entry's code taken up where it
            // lies now, past the entries written, as _sequence takes up a
            // list (gone: a std::logic_error)
            struct Ctx {
                CborGraphWriter* w;
                const ValueOps* key;
                const ValueOps* in;
                const MapperTable* list;
                const MapperEntry* f;
                uint32_t depth;
                uint32_t links;
                bool code;
                bool key_code;   // a key's text the program's (to_text), which the map's iteration runs before the entry is given
                size_t index;
                size_t skip;
                const void* container;
                const ValueOps* ops;
                KeptWay::Place place;
            } ctx{this, ops->key(), ops->inner(), list, f, depth, _way.size(), !runs_no_code(ops->inner(), views), !runs_no_code(ops->key()), 0, 0, p, ops, _way.place(p)};
            size_t resumed = SIZE_MAX;
            for (;;) {
                const bool ok = ops->for_each_entry(p, &ctx, [](void* c, std::string_view key, const void* v) {
                    auto* x = static_cast<Ctx*>(c);
                    if (x->skip) {
                        // written before the map moved; the key's text the
                        // iteration ran for it may have moved the map
                        // again: the iteration ends, the guard below throws
                        if (x->key_code && !x->w->_container_stays(x->container, x->place)) {
                            return false;
                        }
                        --x->skip;
                        return true;
                    }
                    if (x->key_code && !x->w->_container_stays(x->container, x->place)) {
                        return false;   // moved by its key's text: the entry from the map where it lies now
                    }
                    map_key(x->w->_out, x->key, key);
                    if (x->code) {
                        x->w->_way.pass_iterated(KeptWay::IteratedEntry, x->container, v, x->ops, x->index);
                    } else {
                        x->w->_way.anchor(v);   // the iteration's entry: that iteration keeps it
                    }
                    if (!x->w->_value(v, x->in, x->list, x->f, x->depth + 1)) {
                        return false;
                    }
                    x->w->_way.back_to(x->links);
                    ++x->index;
                    return !x->code || x->w->_container_stays(x->container, x->place);
                }, false);
                if (ok) {
                    return true;
                }
                if (ctx.container == p) {
                    return false;
                }
                if (container_class(ops) != ContainerClass::library || ctx.index == resumed) [[unlikely]] {
                    KeptWay::gone();   // a map not of the library's list, iterated by code the library does not know; or moved again before an entry was written
                }
                p = ctx.container;   // a map that is not hashed: its copy keeps the order
                ctx.skip = resumed = ctx.index;
            }
        }

        // A hashed map's entry staged (CborGraphWriter::_sorted_map): its
        // bytes where the map's own iteration wrote them, its key's text in
        // the scratch's keys, its marks (in the order of their places); its
        // end and its marks' end set once its value is written
        struct StagedEntryOf {
            size_t key;
            size_t key_size;
            size_t from;          // its key's first byte in the text
            size_t to;
            size_t marks_from;
            size_t marks_to;
        };

        // One staged map open: its head's place, its entries' first byte,
        // the count its head says, where its entries, keys, marks,
        // alternatives and held objects begin in the scratch and in _held,
        // and what its entries are written with
        struct CborGraphWriter::StagedMap {
            size_t head;
            size_t start;
            size_t told;
            size_t entries;
            size_t keys;
            size_t marks;
            size_t numbers;
            size_t names;
            size_t held;
            const ValueOps* key;
            const ValueOps* in;
            const MapperTable* list;
            const MapperEntry* f;
            uint32_t depth;
            uint32_t links;       // the way's links under its entries
            const void* container;    // the map, its operations and its place: found again after an entry's code
            const ValueOps* ops;
            KeptWay::Place place;
            bool keep_order;      // written in the map's own order (a held map that is not hashed), not sorted
            bool copied;          // its entries the writer's copies (a map of std's by written_by_keys): no place of the map kept
        };

        // A shared object met with no number yet: where its bytes go, the
        // object (held in _held), the object's operations and depth, and
        // its entry's alternatives in the scratch's numbers and names,
        // copied: never kept by the place of a table, since the table of a
        // type described object by object is the walk's of its depth,
        // which the next entry fills again
        struct CborGraphWriter::StagedMark {
            size_t at;
            const void* object;
            const ValueOps* ops;
            uint32_t depth;
            uint32_t numbers_from;
            uint32_t numbers_count;
            uint32_t names_from;
            uint32_t names_count;
        };

        // The scratch of the hashed maps, lent by the thread to the
        // outermost (one call's memory, RULES 3.6 d): 48 bytes an entry,
        // its key's text, 48 bytes a mark, and a map's bytes once more while
        // they are put in order. The maps open (112 bytes a map) keep theirs
        // one above the other: an entry pushed before its value is written,
        // the inner maps' above it taken back by their close, and the marks
        // an inner map hands to the map around it left where they lie
        struct CborGraphWriter::Staging {
            ScratchVector<StagedEntryOf> entries;
            ScratchVector<char> keys;
            ScratchVector<char> moved;
            ScratchVector<StagedMark> marks;
            ScratchVector<uint32_t> numbers;
            ScratchVector<const char*> names;
            ScratchVector<StagedMap> open;

            template<class F>
            friend void lent_each(Staging& s, F&& f) noexcept {
                f(s.entries);
                f(s.keys);
                f(s.moved);
                f(s.marks);
                f(s.numbers);
                f(s.names);
                f(s.open);
            }
        };

        SGCL_NOINLINE void CborGraphWriter::_recount(size_t head, size_t told, size_t written) {
            // the array's head at head made the count written: the bytes
            // after it moved where the head's length changed, and the marks
            // of the shared objects staged among them with them (the maps
            // staged inside the elements are closed by now, those open
            // began before the head)
            auto encode = [](char* d, uint64_t n) noexcept -> size_t {
                const char m = char(4 << 5);
                if (n < 24) {
                    d[0] = char(m | char(n));
                    return 1;
                }
                const size_t w = n <= 0xFF ? 1 : n <= 0xFFFF ? 2 : n <= 0xFFFFFFFFu ? 4 : 8;
                d[0] = char(m | char(w == 1 ? 24 : w == 2 ? 25 : w == 4 ? 26 : 27));
                for (size_t k = 0; k < w; ++k) {
                    d[1 + k] = char(n >> (8 * (w - 1 - k)));
                }
                return 1 + w;
            };
            char was[9];
            char now[9];
            const size_t old_head = encode(was, told);
            const size_t now_head = encode(now, written);
            const size_t tail = _out.size() - head - old_head;
            if (now_head > old_head) {
                _out.append(now, now_head - old_head);   // room; the bytes are written over below
            }
            char* d = _out.mutable_data();
            if (now_head != old_head) {
                move_bytes(d + head + now_head, d + head + old_head, tail);
                if (now_head < old_head) {
                    _out.truncate(head + now_head + tail);
                }
                if (_staging) {
                    Staging& s = *_staging;
                    for (size_t i = 0; i < s.marks.size(); ++i) {
                        if (s.marks[i].at > head) {
                            s.marks[i].at = s.marks[i].at - old_head + now_head;
                        }
                    }
                }
            }
            copy_bytes(d + head, now, now_head);
        }

        bool CborGraphWriter::_marked(const void* pointer, const ValueOps* ops, const void* object, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            if (_index.find(object, nullptr, _count.views.types->of(ops->inner())) != GraphPairTable::npos) {
                return false;   // numbered before the map: a reference
            }
            Staging& s = *_staging;
            StagedMark m{_out.size(), object, ops->inner(), depth + 1, uint32_t(s.numbers.size()), 0, uint32_t(s.names.size()), 0};
            if (list && f && f->numbers_count) {
                m.numbers_count = f->numbers_count;
                s.numbers.append(list->numbers + f->numbers_from, list->numbers + f->numbers_from + f->numbers_count);
            } else if (list && f && f->names_count) {
                m.names_count = f->names_count;
                s.names.append(list->names + f->names_from, list->names + f->names_from + f->names_count);
            }
            s.marks.push_back(m);
            _held.push_back(ops->pointer_of(pointer));
            return true;
        }

        bool CborGraphWriter::_sorted_map_lent(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth, bool keep_order, bool by_keys) {
            Lent<Staging> scratch;
            _staging = &*scratch;
            struct Reset {
                Staging*& at;
                uint32_t& staged;

                ~Reset() {
                    at = nullptr;
                    staged = 0;   // the maps an exception left open
                }
            } reset{_staging, _staged};
            // rules-lint: ok once a walk: _sorted_map_lent lends the scratch and calls back, which then finds it
            return _sorted_map(p, ops, list, f, depth, keep_order, by_keys);
        }

        bool CborGraphWriter::_sorted_map(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth, bool keep_order, bool by_keys) {
            // The entries written inside the map's own iteration, which alone
            // keeps an entry the program's code (a getter, a to_json) may
            // erase meanwhile; the base gathered every entry's place first
            // and wrote them after, in order, a place an erased entry left
            // dangling (DESIGN 1507). The head says the count the map had,
            // as before; the entries the iteration gave are its count
            if (!_staging) {
                // rules-lint: ok once a walk: _sorted_map_lent lends the scratch and calls back, which then finds it
                return _sorted_map_lent(p, ops, list, f, depth, keep_order, by_keys);
            }
            Staging& s = *_staging;
            const size_t head = _out.size();
            const size_t told = ops->count(p);
            if (container_class(ops) != ContainerClass::library) [[unlikely]] {
                p = _counted_again(p);   // a count not the library's: the map found again
            }
            cg_head(_out, 5, told);
            s.open.push_back(StagedMap{head, _out.size(), told, s.entries.size(), s.keys.size(), s.marks.size(), s.numbers.size(), s.names.size(), _held.size(), ops->key(), ops->inner(), list, f, depth + 1, _way.size(), p, ops, _way.place(p), keep_order, false});
            ++_staged;
            if ((keep_order || !runs_no_code(ops->inner(), views) || !runs_no_code(ops->key())) && walked_held(ops)) {
                return _map_close(_held_staged(p, ops));   // the program's code runs for the entries: each node held
            }
            // no code of the program, or a map core holds no entry of: the
            // map's own iteration (DESIGN 1558); a map of std's whose values
            // run the program's code from copies of its entries made first
            // (PlainEntries, package 1576), staged in its own order, a
            // hashed one's put in the order of the keys' texts as every
            // hashed map's (by_keys: _map decided it, review R1-O4)
            if (by_keys || written_by_keys(p, ops, views)) [[unlikely]] {
                if (const int r = _sorted_copied(p, ops); r >= 0) {
                    return _map_close(r == 1);
                }
            }
            const bool ok = ops->for_each_entry_in(p, this, [](void* c, std::string_view key, const void* v) {
                return static_cast<CborGraphWriter*>(c)->_staged_entry(key, v);
            }, EntryOrder::unsorted);
            return _map_close(ok);
        }

        SGCL_NOINLINE int CborGraphWriter::_sorted_copied(const void* p, const ValueOps* ops) {
            PlainEntries es;
            if (!es.gather(p, ops)) [[unlikely]] {
                return -1;
            }
            _staging->open.back().copied = true;
            return es.each(this, [](void* c, std::string_view key, const void* v) {
                return static_cast<CborGraphWriter*>(c)->_staged_entry(key, v);
            }) ? 1 : 0;
        }

        SGCL_NOINLINE bool CborGraphWriter::_held_staged(const void* p, const ValueOps* ops) {
            // every entry's node held from the start (held_begin); before
            // an entry is given, the map found again where the program's
            // code ran since (gone: a std::logic_error; moved: where it lies
            // now) and the node asked whether it is still linked (erased
            // meanwhile: passed over, its key and value never read); a key's
            // text the program's (to_text) asked first, and the node again
            // after it (walk_held: a map moved with its nodes followed, one
            // moved by a copy gone); the key's text, the walk's copy, copied
            // into the scratch before the value runs
            const bool value_code = !runs_no_code(ops->inner(), views);
            const KeptWay::Place place = _way.place(p);
            return walk_held(_held_store, p, ops, value_code, nullptr, [&](const void*) {
                return _way.again_or_throw(place);
            }, [] {
                KeptWay::gone();
            }, [&](std::string_view k, const void* v, const void* node, const void* map) {
                return _staged_write(k, v, map, value_code ? node : nullptr);
            });
        }

        bool CborGraphWriter::_staged_entry(std::string_view key, const void* v) {
            Staging& s = *_staging;
            const StagedMap& m = s.open.back();
            if (!m.copied && !runs_no_code(m.key) && _way.again_or_throw(m.place) != m.container) [[unlikely]] {
                KeptWay::gone();   // moved by its key's text (to_text), which the iteration ran: over what it was
            }
            // the key's text copied: the map's own goes with the iteration
            // (an entry the program's code erases); the entry pushed before
            // its value, whose maps push theirs above it and take them back
            const size_t i = s.entries.size();
            s.entries.push_back(StagedEntryOf{s.keys.size(), key.size(), _out.size(), 0, s.marks.size(), 0});
            s.keys.append(key.data(), key.data() + key.size());
            const ValueOps* in = m.in;
            const MapperTable* list = m.list;
            const MapperEntry* f = m.f;
            const uint32_t depth = m.depth;
            map_key(_out, m.key, key);
            const bool code = !m.copied && !runs_no_code(in, views);
            if (m.copied) {
                _way.anchor(v);   // the writer's own copy: it stays where it is
            } else if (code) {
                // the iteration's entry by its position: the map moved by the
                // program's code finds nothing (a hashed map's copy need not
                // keep the order), a std::logic_error
                _way.pass_iterated(KeptWay::IteratedEntry, m.container, v, m.ops, i - m.entries);
            } else {
                _way.anchor(v);   // the iteration's entry: that iteration keeps it
            }
            // calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
            if (!_value(v, in, list, f, depth)) {
                return false;
            }
            Staging& t = *_staging;   // found again through the writer: only the index lives across the value
            const StagedMap& o = t.open.back();
            _way.back_to(o.links);
            StagedEntryOf& e = t.entries[i];
            e.to = _out.size();
            e.marks_to = t.marks.size();
            if (code && _way.again_or_throw(o.place) != o.container) [[unlikely]] {
                KeptWay::gone();   // the map moved by the entry's code: its iteration is over what it was
            }
            return true;
        }

        bool CborGraphWriter::_staged_write(std::string_view key, const void* v, const void* container, const void* node) {
            Staging& s = *_staging;
            const StagedMap& m = s.open.back();
            // the key's text copied: the map's own goes with the iteration
            // (an entry the program's code erases); the entry pushed before
            // its value, whose maps push theirs above it and take them back
            const size_t i = s.entries.size();
            s.entries.push_back(StagedEntryOf{s.keys.size(), key.size(), _out.size(), 0, s.marks.size(), 0});
            s.keys.append(key.data(), key.data() + key.size());
            const ValueOps* in = m.in;
            const MapperTable* list = m.list;
            const MapperEntry* f = m.f;
            const uint32_t depth = m.depth;
            map_key(_out, m.key, key);
            if (node) {
                // the value runs the program's code: by its node, found in
                // the map where it lies now; erased, or the map moved by a
                // copy, its value is gone
                _way.pass_held(container, v, m.ops, node);
            } else {
                _way.anchor(v);   // its value runs none of the program's code: the walk's node word keeps it
            }
            // calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
            if (!_value(v, in, list, f, depth)) {
                return false;
            }
            Staging& t = *_staging;   // found again through the writer: only the index lives across the value
            const StagedMap& o = t.open.back();
            _way.back_to(o.links);
            StagedEntryOf& e = t.entries[i];
            e.to = _out.size();
            e.marks_to = t.marks.size();
            return true;
        }

        bool CborGraphWriter::_map_close(bool ok) {
            Staging& s = *_staging;
            const StagedMap m = s.open.back();
            s.open.pop_back();
            --_staged;
            if (ok) {
                ok = _map_order(m);
            }
            s.entries.resize(m.entries);
            s.keys.resize(m.keys);
            return ok;
        }

        bool CborGraphWriter::_map_order(const StagedMap& m) {
            Staging& s = *_staging;
            const bool outer = _staged == 0;   // no map around stages its entries: the marks' objects are written here
            const size_t n = s.entries.size() - m.entries;
            {
                const char* keys = s.keys.data();
                auto before = [keys](const StagedEntryOf& a, const StagedEntryOf& b) {
                    return std::string_view(keys + a.key, a.key_size) < std::string_view(keys + b.key, b.key_size);
                };
                StagedEntryOf* const begin = s.entries.begin() + m.entries;
                const bool sorted = m.keep_order || std::is_sorted(begin, s.entries.end(), before);
                if (sorted && n == m.told && (s.marks.size() == m.marks || !outer)) {
                    // the bytes as written (most maps of one entry, every map
                    // whose iteration gave its keys in order); the marks left
                    // where they lie for the map around
                    return true;
                }
                if (!sorted) {
                    std::sort(begin, s.entries.end(), before);   // a map's keys' texts are distinct
                }
            }
            // the map's bytes aside, then written again: the head of the
            // entries written, the entries in the order of their keys' texts,
            // each mark's object written where the mark falls (by the
            // outermost staged map: numbered in the order of the bytes, as
            // the base numbered them), or marked again for the map around.
            // An entry and a mark are copied before the bytes after them are
            // written: a write may grow the scratch
            const size_t size = _out.size() - m.start;
            const size_t aside = s.moved.size();   // this map's bytes, above any an enclosing map holds
            s.moved.append(_out.data() + m.start, _out.data() + m.start + size);
            const size_t marks_end = s.marks.size();
            _out.truncate(m.head);
            cg_head(_out, 5, n);
            bool ok = true;
            for (size_t i = m.entries; ok && i < m.entries + n; ++i) {
                const StagedEntryOf e = s.entries[i];
                size_t at = e.from;
                for (size_t k = e.marks_from; k < e.marks_to; ++k) {
                    StagedMark mark = s.marks[k];
                    _out.append(s.moved.data() + aside + (at - m.start), mark.at - at);
                    at = mark.at;
                    if (!outer) {
                        mark.at = _out.size();
                        s.marks.push_back(mark);   // above this map's, moved down to them below
                        continue;
                    }
                    if (!_place(mark)) {
                        ok = false;
                        break;
                    }
                }
                if (ok) {
                    _out.append(s.moved.data() + aside + (at - m.start), e.to - at);
                }
            }
            s.moved.resize(aside);
            if (!outer) {
                // this map's marks in the order of the bytes written, where
                // its marks lay: the map around's now
                const size_t k = s.marks.size() - marks_end;
                std::copy(s.marks.data() + marks_end, s.marks.data() + marks_end + k, s.marks.data() + m.marks);   // down: the ranges overlap only with the target first
                s.marks.resize(m.marks + k);
                return ok;
            }
            s.marks.resize(m.marks);
            s.numbers.resize(m.numbers);
            s.names.resize(m.names);
            _held.resize(m.held);
            return ok;
        }

        bool CborGraphWriter::_place(const StagedMark& m) {
            if (_shared_head(m.object, m.ops)) {
                return true;   // numbered by a mark before it: a reference
            }
            ViewBarrier barrier;
            barrier.raise(views);   // an object: under the call's view alone, as the count walks it
            const uint32_t links = _way.size();
            struct Back {
                KeptWay& way;
                uint32_t links;

                ~Back() {
                    way.back_to(links);
                }
            } back{_way, links};
            _way.anchor(m.object);   // held in _held
            if (!m.numbers_count && !m.names_count) {
                return _value(m.object, m.ops, nullptr, nullptr, m.depth);
            }
            // its entry's alternatives, copied out of the scratch, which the
            // object's own hashed maps may grow while it is written
            const Staging& s = *_staging;
            std::vector<uint32_t> numbers(s.numbers.data() + m.numbers_from, s.numbers.data() + m.numbers_from + m.numbers_count);
            std::vector<const char*> names(s.names.data() + m.names_from, s.names.data() + m.names_from + m.names_count);
            MapperTable alternatives;
            alternatives.numbers = numbers.data();
            alternatives.names = names.data();
            MapperEntry entry;
            entry.numbers_count = m.numbers_count;
            entry.names_count = m.names_count;
            return _value(m.object, m.ops, &alternatives, &entry, m.depth);
        }

        SGCL_NOINLINE bool CborGraphWriter::_tuple(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            cg_head(_out, 4, ops->fixed_count);
            const KeptWay::Place here = _way.place(p);
            bool moved = false;
            for (size_t i = 0; i < ops->fixed_count; ++i) {
                if (moved) {
                    p = _way.again_or_throw(here);   // what the tuple lay in gone: a std::logic_error
                }
                const ValueOps* e = nullptr;
                const void* v = ops->element_of(p, i, &e);
                // rules-lint: ok calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
                if (!_value(v, e, list, f, depth + 1)) {
                    return false;
                }
                moved = !runs_no_code(e, views);
            }
            return true;
        }

        bool CborGraphWriter::_variant_head(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, const void*& v, const ValueOps*& a) {
            a = nullptr;
            v = ops->alternative(p, &a);
            if (!v) {
                return _fail("a variant valueless by an exception");
            }
            const size_t i = ops->index(p);
            cg_head(_out, 4, 2);
            if (list && f && f->numbers_count) {
                cg_head(_out, 0, FieldAccess::alternative_number(*list, *f, i));
            } else if (list && f && f->names_count) {
                const std::string_view n = FieldAccess::name(*list, *f, i);
                cg_head(_out, 3, n.size());
                _out.append(n);
            } else {
                cg_head(_out, 0, i);
            }
            return true;
        }

        SGCL_NOINLINE bool CborGraphWriter::_variant(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            const ValueOps* a = nullptr;
            const void* v = nullptr;
            if (!_variant_head(p, ops, list, f, v, a)) {
                return false;
            }
            if (!runs_no_code(a, views)) {
                _way.pass(KeptWay::Alternative, p, v, ops, ops->index(p));   // found again through the variant
            }
            // rules-lint: ok calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
            return _value(v, a, nullptr, nullptr, depth + 1);
        }

        void CborGraphWriter::_pass_way(const void* p, const void* v, const ValueOps* ops) {
            // the way to the levels below: an object a pointer leads to
            // stays where it is, an optional's value is found again through
            // the optional (the level that called takes it back); none to a
            // value whose writing runs no code of the program's
            if (runs_no_code(ops->inner(), views)) {
                return;
            }
            if (ops->kind == ValueKind::pointer) {
                _way.anchor(v);
            } else {
                _way.pass(KeptWay::Optional, p, v, ops, 0);
            }
        }

        bool CborGraphWriter::_record(const void* p, const ValueOps* ops, uint32_t depth) {
            if (ops->per_object) [[unlikely]] {
                return _record_by_object(p, ops, depth);   // its describe() is the program's code
            }
            const MapperTable* t = record_table(p, ops, views, _frames, depth);
            if (!t) {
                if (!failure) {
                    failure = error(errc::unsupported_value, 0, string(no_view_message(ops)));
                    ErrorAccess::without_place(*failure);
                }
                return false;
            }
            if (writes_value_form(*t)) [[unlikely]] {
                return _value_form(p, ops, *t, depth);
            }
            return _record_of(*t, p, depth);
        }

        bool CborGraphWriter::_record_by_object(const void* p, const ValueOps* ops, uint32_t depth) {
            const KeptWay::Place here = _way.place(p);
            const MapperTable* t = record_table(p, ops, views, _frames, depth);
            if (!t) {
                if (!failure) {
                    failure = error(errc::unsupported_value, 0, string(no_view_message(ops)));
                    ErrorAccess::without_place(*failure);
                }
                return false;
            }
            p = _way.again_or_throw(here);   // its describe() took away what it lay in: a std::logic_error
            if (writes_value_form(*t)) [[unlikely]] {
                return _value_form(p, ops, *t, depth);
            }
            return _record_of(*t, p, depth);
        }

        bool CborGraphWriter::_record_head(const MapperTable& fields, const void* p, const KeptWay::Place& here) {
            // true when the program's code ran (a getter, an emptiness test
            // of the type's own): the caller finds the record again from
            // `here` before it reads a place in it
            size_t n = 0;
            bool ran = false;   // since the record was last found
            bool any = false;
            for (const MapperEntry& f : fields) {
                if (f.flags & NoGet) {
                    continue;
                }
                if (!(f.flags & OmitEmpty)) {
                    ++n;
                    continue;
                }
                if (ran) {
                    p = _way.again_or_throw(here);   // the record found again before a place in it is read
                    ran = false;
                }
                if (!(f.flags & GetsThrough)) {
                    n += !f.ops->is_empty(f.at(p));
                    ran = !empty_runs_no_code(f.ops);
                } else {
                    auto emit = [&](const void* v, const ValueOps* o) -> bool {
                        n += !o->is_empty(v);
                        return true;
                    };
                    emit_entry(fields, f, p, emit);
                    ran = true;
                }
                any = any || ran;
            }
            cg_head(_out, 5, n);
            return any;
        }

        bool CborGraphWriter::_record_of(const MapperTable& fields, const void* p, uint32_t depth) {
            // The record's place found again after an entry whose writing
            // may have run the program's code (a getter, a value of a kind
            // other than a number, a string, an enum): it may have moved
            // what the record lies in (a vector grown) or taken it away (an
            // element erased, an optional emptied), a failure where its head
            // is written
            const KeptWay::Place here = _way.place(p);
            bool moved = _record_head(fields, p, here);
            for (const MapperEntry& f : fields) {
                if (moved) [[unlikely]] {
                    p = _way.again_or_throw(here);   // gone: a std::logic_error
                    moved = false;
                }
                if (f.flags & (NoGet | GetsThrough | Viewed)) [[unlikely]] {
                    if (!(f.flags & NoGet)) {
                        if (!_entry(fields, f, p, depth)) {
                            return false;
                        }
                        moved = true;
                    }
                    continue;
                }
                const void* v = f.at(p);
                if (f.flags & OmitEmpty) [[unlikely]] {
                    const bool own = !empty_runs_no_code(f.ops);   // the type's own empty() or ==: the program's code
                    const bool empty = f.ops->is_empty(v);
                    if (own) {
                        p = _way.again_or_throw(here);
                        v = f.at(p);
                    }
                    if (empty) {
                        continue;
                    }
                }
                if (f.number) {
                    cg_head(_out, 0, f.number);
                } else {
                    cg_head(_out, 3, f.name.size());
                    _out.append(f.name);
                }
                if (_leaf(f.ops, depth + 1)) [[likely]] {
                    if (!_scalar(v, f.ops)) {
                        return false;
                    }
                    // rules-lint: ok calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
                } else if (!_value(v, f.ops, &fields, &f, depth + 1)) {
                    return false;
                }
                moved = !runs_no_code(f.ops, views);
            }
            return true;
        }


        bool CborGraphWriter::_representation_of(const MapperTable& t, const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* entry, uint32_t depth) {
            // A scalar through a view of named entries, its representations:
            // the map of the one written_representation decides alone (the
            // first readable one omit_empty does not take out), the others
            // not written, as json writes the object of it (DESIGN 1538,
            // 1528); with none, the scalar as its kind writes it. The type
            // plain below, so that a representation of the type's own kind
            // (a string's text) is its value
            ViewScope plain(views, ops);
            const MapperEntry* chosen = written_representation(t, _way, _way.place(p), p);
            if (!chosen) {
                // rules-lint: ok calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
                return _value(p, ops, list, entry, depth);   // the type plain: its kind's form, no view found again
            }
            const MapperEntry& f = *chosen;
            const size_t at = _out.size();
            cg_head(_out, 5, 1);
            if (f.flags & (GetsThrough | Viewed)) {
                if (!_entry(t, f, p, depth)) {
                    return false;
                }
            } else {
                // a member's value written whole: written_representation
                // found it not empty
                const void* v = f.at(p);
                if (f.number) {
                    cg_head(_out, 0, f.number);
                } else {
                    cg_head(_out, 3, f.name.size());
                    _out.append(f.name);
                }
                // rules-lint: ok calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
                if (_leaf(f.ops, depth + 1) ? !_scalar(v, f.ops) : !_value(v, f.ops, &t, &f, depth + 1)) {
                    return false;
                }
            }
            if (_out.size() == at + 1) {
                // a getter's value _entry found empty where the decision
                // found it not (the program's getter or empty() answering
                // otherwise when asked again): a map of none, a well formed
                // item, which the reader refuses as no representation
                _out.mutable_data()[at] = char(0xa0);
            }
            return true;
        }


        SGCL_NOINLINE bool CborGraphWriter::_entry(const MapperTable& fields, const MapperEntry& f, const void* p, uint32_t depth) {
            ViewScope scope(views, fields, f);
            bool ok = true;
            const MapperAccessor* a = (f.flags & GetsThrough) ? &fields.accessors[f.accessor - 1] : nullptr;
            const bool member = !a || a->get_place;   // found again with the record's place
            auto key = [&] {
                if (f.number) {
                    cg_head(_out, 0, f.number);
                } else {
                    cg_head(_out, 3, f.name.size());
                    _out.append(f.name);
                }
            };
            if (!member && a->hold && !runs_no_code(a->value_ops, views)) {
                // a value whose writing runs the program's code held as a
                // copy: a getter's reference into its object would be a
                // place in it
                const tracked_ptr<const void> held = a->hold(a->get_fn, p);
                const void* v = held.get();
                if ((f.flags & OmitEmpty) && a->value_ops->is_empty(v)) {
                    return true;
                }
                _way.anchor(v);
                key();
                return _value(v, a->value_ops, &fields, &f, depth + 1);
            }
            // a member's place, whose omit_empty test of the type's own runs
            // the program's code: the record found again after it and the
            // member's place taken again from it
            const KeptWay::Place here = _way.place(p);
            bool tested = false;
            bool again = false;
            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                if ((f.flags & OmitEmpty) && !tested) {
                    if (member && !empty_runs_no_code(o)) {
                        again = !o->is_empty(v);
                        return true;
                    }
                    if (o->is_empty(v)) {
                        return true;
                    }
                }
                if (!member) {
                    _way.anchor(v);   // the getter's value: its call keeps it
                }
                key();
                ok = _value(v, o, &fields, &f, depth + 1);
                return ok;
            };
            emit_entry(fields, f, p, emit);
            if (ok && again) {
                tested = true;
                emit_entry(fields, f, _way.again_or_throw(here), emit);
            }
            return ok;
        }

        SGCL_NOINLINE bool CborGraphWriter::_value_form(const void* p, const ValueOps* ops, const MapperTable& t, uint32_t depth) {
            ViewScope plain(views, ops);
            bool ok = false;
            const MapperAccessor& a = *t.value_form;
            const bool member = a.get_place;   // a member's place: found again with the record's
            if (!member && a.hold && !runs_no_code(a.value_ops, views)) {
                // a value whose writing runs the program's code held as a
                // copy: a getter's reference into its object would be a
                // place in it
                const tracked_ptr<const void> held = a.hold(a.get_fn, p);
                _way.anchor(held.get());
                // rules-lint: ok calls for the first CallLevels (32) levels (2.8 KB of 128 KB) and in a set's, map's or list's own iteration (stack_low each level), else _by_frames
                return _value(held.get(), a.value_ops, nullptr, nullptr, depth + 1);
            }
            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                if (!member) {
                    _way.anchor(v);   // the getter's value: its call keeps it
                }
                ok = _value(v, o, nullptr, nullptr, depth + 1);
                return ok;
            };
            emit_value_form(*t.value_form, p, emit);
            return ok;
        }

        SGCL_NOINLINE bool CborGraphWriter::_by_frames(const void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            // The calls' walk, a level a frame: a record's entries; a fixed
            // array's, a tuple's and a vector's or a deque's elements by their
            // index (an element's place is kept across no callback: a getter,
            // a to_text, a to_json); a set's, a map's, a list's and another
            // sequence's elements inside the container's own iteration, by
            // calls (_within). The same bytes in the same order as the calls
            if (depth > _calls && sgcl::detail::stack_low()) {
                return _fail(WriterNetWords);
            }
            // Commit: what the calls do once a value is written, under the
            // frames of the value: the views pushed for it taken back, a
            // getter's value held for it let go, the barrier of its first
            // pointer lowered (ViewBarrier's state). The objects a value's
            // pointers lead to are held while it is written (a frame past the
            // first eight lies in memory the collector does not scan, where
            // the calls' place of the object lay on the stack), counted among
            // the holds of the first frame the value pushes, which its end
            // lets go of: its record's or its container's, a Commit only
            // where a view is in force
            enum Kind : uint8_t { Fields, Indexed, Commit };
            struct Frame {
                KeptWay::Place place;      // Fields: the record; Indexed: the container; kept as the way to it
                const MapperTable* t;      // Fields: the table; Indexed: the list its elements are written with
                const MapperEntry* f;      // Indexed: the entry its elements are written with
                const ValueOps* ops;       // Indexed: the container's
                size_t next;
                size_t n;
                size_t floor;              // Commit: the barrier's floor to give back
                uint32_t depth;
                Kind kind;
                uint32_t holds;            // what its value holds, last in held: the objects its pointers lead to, a getter's value
                uint8_t views;             // Commit: the views pushed for the value
                bool lower;                // Commit: a barrier raised
                bool moved;                // its place to find again: the value before may have run the program's code
                bool standard;             // Indexed: a std vector's or deque's, its elements found again outside noexcept (the closed list's second class)
            };
            sgcl::detail::FrameStack<Frame, 8> frames;
            vector<tracked_ptr<const void>> held;   // the getters' values and the pointers' objects of the frames open, each until its value is written
            // held for the value under way before its first frame, which
            // counts it among its holds (no Commit of its own where no view
            // is in force: the barrier needs none)
            uint32_t pending = 0;
            auto push = [&](Kind k, const void* fp, const MapperTable* ft, const MapperEntry* fe, const ValueOps* fo, size_t n, uint32_t d) -> Frame& {
                Frame& fr = frames.push();
                fr = Frame{_way.place(fp), ft, fe, fo, 0, n, 0, d, k, pending, 0, false, false, false};
                pending = 0;
                return fr;
            };
            // The value a getter or a value form gives, for a frame: its
            // place (a member a function names), or a copy held in a managed
            // object until it is written; nullptr when it can be neither (a
            // value that cannot be copied: written inside the getter's call)
            auto got = [&](const MapperAccessor& a, const void* object, bool& kept) -> const void* {
                kept = false;
                if (a.get_place) {
                    return a.get_place(a.get_fn, object);
                }
                if (a.hold) {
                    tracked_ptr<const void> v = a.hold(a.get_fn, object);
                    const void* place = v.get();
                    held.push_back(v);
                    _way.anchor(place);   // held: it stays where it is
                    kept = true;
                    return place;
                }
                return nullptr;
            };
            // a value: written whole (0), its frame pushed (1), failed (-1)
            auto start_value = [&](const void* vp, const ValueOps* vo, const MapperTable* vl, const MapperEntry* vf, uint32_t d) -> int {
            again_value:
                Frame* vc = nullptr;   // the value's Commit, once a pointer is passed under a view
                for (;;) {
                    if (d > GraphCount::MaxDepth) {
                        (void)_fail("a chain of values nested deeper than 1000");
                        return -1;
                    }
                    if (vo->kind != ValueKind::optional && vo->kind != ValueKind::pointer) {
                        break;
                    }
                    if (!vo->has_value(vp)) {
                        _out += char(0xf6);
                        return 0;
                    }
                    const void* object = vo->value(vp);
                    if (vo->kind == ValueKind::pointer) {
                        if (_count.shared(object, vo->inner())) {
                            if (_staged && _marked(vp, vo, object, vl, vf, d)) [[unlikely]] {
                                return 0;   // written where its mark falls, once the hashed map's entries are in order
                            }
                            if (_shared_head(object, vo->inner())) {
                                return 0;   // a reference to it, written before
                            }
                        }
                        if (!vc && !views.empty()) {
                            // an object: under the call's view alone, as the count walks it
                            vc = &push(Commit, nullptr, nullptr, nullptr, nullptr, 0, d);
                            vc->floor = views.raise();
                            vc->lower = true;
                        }
                        held.emplace_back(vo->pointer_of(vp));
                        if (vc) {
                            ++vc->holds;
                        } else {
                            ++pending;
                        }
                        _way.anchor(object);   // held: it stays where it is
                    } else if (!runs_no_code(vo->inner(), views)) {
                        _way.pass(KeptWay::Optional, vp, object, vo, 0);   // found again through the optional
                    }
                    vp = object;
                    vo = vo->inner();
                    ++d;
                }
                // a view's value form: its value, of its type plainly, as
                // _value_form writes it (a level below the value)
                auto value_form = [&](const MapperTable& vt) -> int {
                    bool kept = false;
                    const void* v = got(*vt.value_form, vp, kept);
                    if (!v) {
                        WithinCalls w(_within);
                        return _value_form(vp, vo, vt, d) ? 0 : -1;
                    }
                    const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                    if (pushed || kept) {
                        Frame& c = push(Commit, nullptr, nullptr, nullptr, nullptr, 0, d);
                        c.views = pushed;
                        c.holds += kept ? 1 : 0;   // the getter's value, above the pointers' objects
                    }
                    vp = v;
                    vo = vt.value_form->value_ops;
                    vl = nullptr;
                    vf = nullptr;
                    ++d;
                    return 1;
                };
                if (!views.empty()) [[unlikely]] {
                    if (const MapperTable* t = views.find(vo)) {
                        if (t->value_form && t->value_form->get && (vo->kind != ValueKind::record || !t->count)) {
                            const int r = value_form(*t);
                            if (r <= 0) {
                                return r;   // failed, or written inside the getter's call
                            }
                            goto again_value;
                        }
                        const MapperEntry* first = vo->kind != ValueKind::record ? first_readable(*t) : nullptr;
                        if (first && !entries_kind(vo)) {
                            // a scalar: the map of its first readable
                            // representation alone, a value of one level
                            // whose writing goes by calls below it, as a
                            // getter's value that cannot be copied does
                            // (DESIGN 1538)
                            WithinCalls w(_within);
                            return _representation_of(*t, vp, vo, vl, vf, d) ? 0 : -1;
                        }
                        if (first) {
                            // a pair, a tuple, a container through a view of
                            // named entries: a map of them, the type plain
                            // below, as the calls write it (DESIGN 1528)
                            const KeptWay::Place here = _way.place(vp);
                            const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                            if (pushed) {
                                push(Commit, nullptr, nullptr, nullptr, nullptr, 0, d).views = pushed;
                            }
                            const bool ran = _record_head(*t, vp, here);
                            Frame& fields = push(Fields, vp, t, nullptr, nullptr, t->count, d);
                            fields.place = here;   // as taken before the head's code: found again from it
                            fields.moved = ran;
                            return 1;
                        }
                    }
                }
                switch (vo->kind) {
                    case ValueKind::record: {
                        const KeptWay::Place here = _way.place(vp);
                        const MapperTable* t = record_table(vp, vo, views, _frames, d);
                        if (!t) {
                            if (!failure) {
                                failure = error(errc::unsupported_value, 0, string(no_view_message(vo)));
                                ErrorAccess::without_place(*failure);
                            }
                            return -1;
                        }
                        if (vo->per_object) [[unlikely]] {
                            vp = _way.again_or_throw(here);   // its describe() took away what it lay in: a std::logic_error
                        }
                        if (writes_value_form(*t)) [[unlikely]] {
                            const int r = value_form(*t);
                            if (r <= 0) {
                                return r;
                            }
                            goto again_value;
                        }
                        const bool ran = _record_head(*t, vp, here);
                        Frame& fields = push(Fields, vp, t, nullptr, nullptr, t->count, d);
                        fields.place = here;   // as taken before the head's code: found again from it
                        fields.moved = ran;
                        return 1;
                    }
                    case ValueKind::sequence:
                    case ValueKind::fixed:
                    case ValueKind::set: {
                        const bool code = !vo->bytes && (!_leaf(vo->inner(), d + 1) || !runs_no_code(vo->inner(), views));
                        const ContainerClass cls = !code || vo->kind == ValueKind::fixed || !vo->in_place || !vo->element_of ? ContainerClass::program : container_class(vo);
                        if (code && (vo->kind == ValueKind::fixed || cls != ContainerClass::program)) {
                            // a fixed array, a vector, a deque of the closed
                            // list (the library's, or std's: its second
                            // class): by index
                            const size_t n = vo->kind == ValueKind::fixed ? vo->fixed_count : vo->count(vp);
                            if (cls == ContainerClass::standard) [[unlikely]] {
                                vp = _counted_again(vp);   // a count through std's code over an allocator's pointer: the container found again
                            }
                            cg_head(_out, 4, n);
                            push(Indexed, vp, vl, vf, vo, n, d).standard = cls == ContainerClass::standard;
                            return 1;
                        }
                        // bytes, elements that are numbers or texts (no
                        // level below them), or a set, a list, a sequence
                        // not in place, a program's own range (any container
                        // not on the closed list): inside its own iteration,
                        // by calls, which alone keeps an element another
                        // actor may erase; its nesting bounded by the
                        // thread's stack (stack_low below the first levels)
                        WithinCalls w(_within);
                        return _sequence(vp, vo, vl, vf, d) ? 0 : -1;
                    }
                    case ValueKind::map: {
                        WithinCalls w(_within);
                        return (vo->hashed ? _sorted_map(vp, vo, vl, vf, d) : _map(vp, vo, vl, vf, d)) ? 0 : -1;
                    }
                    case ValueKind::tuple:
                        cg_head(_out, 4, vo->fixed_count);
                        push(Indexed, vp, vl, vf, vo, vo->fixed_count, d);
                        return 1;
                    case ValueKind::variant: {
                        const void* v = nullptr;
                        const ValueOps* a = nullptr;
                        if (!_variant_head(vp, vo, vl, vf, v, a)) {
                            return -1;
                        }
                        if (!runs_no_code(a, views)) {
                            _way.pass(KeptWay::Alternative, vp, v, vo, vo->index(vp));   // found again through the variant
                        }
                        vp = v;
                        vo = a;
                        vl = nullptr;
                        vf = nullptr;
                        ++d;
                        goto again_value;
                    }
                    default:
                        return _scalar(vp, vo) ? 0 : -1;
                }
            };
            // a value written whole lets go of what it held at once, one
            // that failed leaves it to the walk's end
            auto start = [&](const void* vp, const ValueOps* vo, const MapperTable* vl, const MapperEntry* vf, uint32_t d) -> int {
                const int r = start_value(vp, vo, vl, vf, d);
                if (r == 0) {
                    for (; pending; --pending) {
                        held.pop_back();
                    }
                }
                return r;
            };
            int s = start(p, ops, list, f, depth);
            while (s >= 0 && !frames.empty()) {
                Frame& fr = frames.top();
                const void* fp = nullptr;
                if (fr.next != fr.n && fr.kind != Commit) {
                    if (fr.moved) {
                        // the value before may have run the program's code:
                        // its place found again (gone: a std::logic_error)
                        fr.moved = false;
                        fp = _way.again_or_throw(fr.place);
                    } else {
                        _way.back_to(fr.place.links);   // the links its value before passed
                        fp = _way.at(fr.place);
                    }
                }
                if (fr.next == fr.n) {
                    // the frame's value whole
                    if (fr.kind == Commit) {
                        for (; fr.views; --fr.views) {
                            views.pop();
                        }
                        if (fr.lower) {
                            views.lower(fr.floor);
                        }
                    }
                    for (; fr.holds; --fr.holds) {
                        held.pop_back();
                    }
                    frames.pop();
                    continue;
                }
                const size_t i = fr.next++;
                if (fr.kind == Fields) {
                    const MapperTable& t = *fr.t;
                    const MapperEntry& e = t.entries[i];
                    const void* v = nullptr;
                    const ValueOps* vo = e.ops;
                    bool kept = false;
                    if (e.flags & (NoGet | GetsThrough | Viewed)) [[unlikely]] {
                        if (e.flags & NoGet) {
                            continue;
                        }
                        if (e.flags & GetsThrough) {
                            const MapperAccessor& a = t.accessors[e.accessor - 1];
                            fr.moved = !a.get_place;   // the program's getter ran
                            v = got(a, fp, kept);
                            vo = a.value_ops;
                            if (!v) {
                                // a value that cannot be copied: inside the
                                // getter's call, by calls below it
                                WithinCalls w(_within);
                                if (!_entry(t, e, fp, fr.depth)) {
                                    s = -1;
                                }
                                continue;
                            }
                        } else {
                            v = e.at(fp);
                        }
                    } else {
                        v = e.at(fp);
                    }
                    if (e.flags & OmitEmpty) [[unlikely]] {
                        const bool empty = vo->is_empty(v);
                        if (!kept && !empty_runs_no_code(vo)) {
                            // the type's own empty() or == over a place in the
                            // record (a member, a getter's member): the
                            // program's code, after which the record is found
                            // again and the place taken from it
                            fp = _way.again_or_throw(fr.place);
                            v = (e.flags & GetsThrough) ? t.accessors[e.accessor - 1].get_place(t.accessors[e.accessor - 1].get_fn, fp) : e.at(fp);
                        }
                        if (empty) {
                            if (kept) {
                                held.pop_back();
                            }
                            continue;
                        }
                    }
                    if (e.number) {
                        cg_head(_out, 0, e.number);
                    } else {
                        cg_head(_out, 3, e.name.size());
                        _out.append(e.name);
                    }
                    const uint32_t d = fr.depth + 1;
                    uint8_t pushed = 0;
                    if (e.flags & Viewed) {
                        const MapperAccessor& a = t.accessors[e.accessor - 1];
                        pushed = views.push(a.view_of, a.view) ? 1 : 0;
                    }
                    fr.moved = fr.moved || !runs_no_code(vo, views);
                    if (pushed || kept) {
                        Frame& c = push(Commit, nullptr, nullptr, nullptr, nullptr, 0, d);
                        c.views = pushed;
                        c.holds = kept ? 1 : 0;
                    }
                    if (!pushed && !kept && _leaf(vo, d)) [[likely]] {
                        if (!_scalar(v, vo)) {
                            s = -1;
                        }
                    } else {
                        s = start(v, vo, &t, &e, d);
                    }
                    continue;
                }
                // Indexed: an element by its index, a vector's count read
                // again (a callback may have changed it: its head is
                // written, so a vector shorter now than its head is a
                // failure, never a read past its end)
                const bool by_index = fr.ops->kind == ValueKind::sequence;   // a vector's, a deque's
                if (by_index && i >= fr.ops->count(fp)) [[unlikely]] {
                    (void)_fail(ShortenedWords);
                    s = -1;
                    break;
                }
                const ValueOps* eo = nullptr;
                const void* ep = fr.ops->element_of(fp, i, &eo);
                const uint32_t d = fr.depth + 1;
                fr.moved = !runs_no_code(eo, views);
                if (by_index && fr.moved) {
                    _way.pass(fr.standard ? KeptWay::StandardElement : KeptWay::Element, fp, ep, fr.ops, i);   // the way to it for what its writing calls; none for a number or a text
                }
                if (_leaf(eo, d)) {
                    if (!_scalar(ep, eo)) {
                        s = -1;
                    }
                } else {
                    s = start(ep, eo, fr.t, fr.f, d);
                }
            }
            if (s >= 0) {
                return true;
            }
            // the views and barriers of the frames still open given back,
            // the innermost first, as the calls' scopes give them back
            for (size_t k = frames.size(); k-- > 0;) {
                Frame& fr = frames.at(k);
                if (fr.kind == Commit) {
                    for (; fr.views; --fr.views) {
                        views.pop();
                    }
                    if (fr.lower) {
                        views.lower(fr.floor);
                    }
                }
            }
            return false;
        }

        bool CborGraphReader::read(void* p, const ValueOps* ops) {
            _calls = typed_walks_by_frames ? 0 : CallLevels;   // the tests' hook, read once where the walk begins
            if (!_value(p, ops, nullptr, nullptr, 0)) {
                return false;
            }
            if (_p != _end) {
                return _fail(errc::syntax, _p, "bytes after the value");
            }
            return true;
        }

        auto CborGraphReader::path_text() const -> std::string {
            std::string s;
            for (auto it = path.rbegin(); it != path.rend(); ++it) {
                const PathPart& x = *it;
                s += '/';
                if (x.kind == 0) {
                    s += std::to_string(x.index);
                } else if (x.kind == 1) {
                    s += x.name;
                } else {
                    s += x.key;
                }
            }
            return s;
        }

        bool CborGraphReader::_fail(errc code, const uint8_t* at, std::string words) {
            if (!failure) {
                failure = error(code, uint64_t(at - _begin), string(words));
            }
            return false;
        }

        SGCL_NOINLINE bool CborGraphReader::_head_long(Head& h) {
            h.at = _p;
            if (_p >= _end) {
                return _fail(errc::unexpected_end, _p, "unexpected end of input, expected a value");
            }
            const uint8_t b = *_p++;
            h.major = b >> 5;
            h.info = b & 31;
            if (h.info < 24) {
                h.n = h.info;
                return true;
            }
            if (h.info > 27) {
                if (h.info == 31) {
                    return _fail(errc::syntax, h.at, "an indefinite length: the graph's CBOR has definite ones");
                }
                return _fail(errc::syntax, h.at, "a reserved additional information");
            }
            const size_t k = size_t(1) << (h.info - 24);
            if (size_t(_end - _p) < k) {
                return _fail(errc::unexpected_end, h.at, "unexpected end of input inside a head");
            }
            h.n = 0;
            for (size_t i = 0; i < k; ++i) {
                h.n = h.n << 8 | *_p++;
            }
            return true;
        }

        bool CborGraphReader::_skip(uint32_t depth) {
            // a value passed over: what each container open still owes (its
            // items left) on a stack of counts, not a call a level; an item
            // lies as many levels below depth as containers and tags are open
            sgcl::detail::SmallVector<uint64_t, 16> owed;
            uint64_t left = 1;   // the items left at the innermost level
            for (;;) {
                while (left == 0) {
                    if (owed.empty()) {
                        return true;
                    }
                    left = owed[owed.size() - 1];
                    owed.resize(owed.size() - 1);
                }
                --left;
                if (depth + owed.size() > _o.max_depth) {
                    return _fail(errc::depth_limit, _p, "nesting deeper than " + std::to_string(_o.max_depth));
                }
                Head h;
                if (!_head(h)) {
                    return false;
                }
                switch (h.major) {
                    case 2:
                    case 3:
                        if (h.n > uint64_t(_end - _p)) {
                            return _fail(errc::unexpected_end, h.at, "a string past the end of the input");
                        }
                        _p += h.n;
                        break;
                    case 4:
                    case 5: {
                        const uint64_t items = h.major == 5 ? h.n * 2 : h.n;
                        if (h.n > uint64_t(_end - _p)) {
                            return _fail(errc::unexpected_end, h.at, "a container of more items than bytes left");
                        }
                        if (items) {
                            owed.push_back(left);
                            left = items;
                        }
                        break;
                    }
                    case 6:
                        owed.push_back(left);   // the content, a level down
                        left = 1;
                        break;
                    case 7:
                        if (h.info == 24 && h.n < 32) {
                            return _fail(errc::syntax, h.at, "a simple value of two bytes below 32");
                        }
                        break;
                    default:
                        break;
                }
            }
        }

        bool CborGraphReader::_integer(const Head& h, bool& negative, uint64_t& n) {
            if (h.major == 0) {
                negative = false;
                n = h.n;
                return true;
            }
            if (h.major == 1) {
                negative = true;
                n = h.n;
                return true;
            }
            return _fail(errc::type_mismatch, h.at, "expected an integer");
        }

        bool CborGraphReader::_value(void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            if (depth >= _calls) [[unlikely]] {
                if (!_within) {
                    return _by_frames(p, ops, list, f, depth);
                }
                if (sgcl::detail::stack_low()) {
                    return _fail(errc::depth_limit, _p, ReaderNetWords);
                }
            }
            ViewBarrier barrier;
            for (;;) {
                if (depth > _o.max_depth) {
                    return _too_deep();
                }
                if (ops->kind != ValueKind::optional && ops->kind != ValueKind::pointer) {
                    break;
                }
                // a shareable or a shared value, around a pointer
                // (around an optional, the optional's value is it); the two
                // bytes asked by the distance, never by _p + 1: an input of
                // no bytes may have no data pointer, and null + 1 is
                // undefined (DESIGN 1624); so too below and twice in _by_frames
                if (ops->kind == ValueKind::pointer && _end - _p > 1 && _p[0] == 0xd8 && (_p[1] == 28 || _p[1] == 29)) {
                    // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 32 levels take 8.1 KB of 128 KB, 12 KB through setters; a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
                    return _shared(p, ops, list, f, depth);
                }
                if (_null_next()) {
                    ++_p;
                    ops->reset(p);
                    return true;
                }
                if (ops->kind == ValueKind::pointer) {
                    barrier.raise(views);   // an object: under the call's view alone, as it was written
                }
                void* object = ops->emplace(p);
                if (ops->kind == ValueKind::optional) {
                    _way.pass(KeptWay::Optional, p, object, ops, 0);   // DESIGN 1528
                } else {
                    _way.anchor(object);
                }
                p = object;
                ops = ops->inner();
                ++depth;
            }
            // a shareable or a shared value, around anything
            if (_end - _p > 1 && _p[0] == 0xd8 && (_p[1] == 28 || _p[1] == 29)) {
                // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 32 levels take 8.1 KB of 128 KB, 12 KB through setters; a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
                return _shared(p, ops, list, f, depth);
            }
            if (!views.empty()) [[unlikely]] {
                // a value form: from an item that is no map of fields
                if (const MapperTable* t = views.find(ops)) {
                    if (t->value_form && t->value_form->set
                        && (ops->kind != ValueKind::record || !t->count || value_form_takes_json(*t) || (_p < _end && (*_p >> 5) != 5))) {
                        return _value_form(p, ops, *t, depth);
                    }
                    if (t->count && ops->kind != ValueKind::record && _p < _end && (*_p >> 5) == 5) {
                        // a map under a view of named entries: a pair's, a
                        // tuple's, a container's entries, or a scalar's
                        // representation (DESIGN 1528)
                        return entries_kind(ops) ? _viewed_entries(p, ops, *t, depth) : _representation(p, ops, *t, depth);
                    }
                }
            }
            Head h;
            if (!_head(h)) {
                return false;
            }
            while (h.major == 6) {
                // a tag of another meaning: its content read
                if (!_head(h)) {
                    return false;
                }
            }
            switch (ops->kind) {
                case ValueKind::record:
                    return _record(p, ops, h, depth);
                case ValueKind::sequence:
                case ValueKind::fixed:
                case ValueKind::set:
                    if (ops->bytes) {
                        return _bytes(p, ops, h);
                    }
                    // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 32 levels take 8.1 KB of 128 KB, 12 KB through setters; a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
                    return _array(p, ops, h, list, f, depth);
                case ValueKind::map:
                    return _map(p, ops, h, list, f, depth);
                case ValueKind::variant:
                    // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 32 levels take 8.1 KB of 128 KB, 12 KB through setters; a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
                    return _variant(p, ops, h, list, f, depth);
                default:
                    // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 32 levels take 8.1 KB of 128 KB, 12 KB through setters; a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
                    return _scalar(p, ops, h, list, f, depth);
            }
        }

        SGCL_NOINLINE bool CborGraphReader::_scalar(void* p, const ValueOps* ops, const Head& h, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            switch (ops->kind) {
                case ValueKind::boolean:
                    if (h.major != 7 || (h.info != 20 && h.info != 21)) {
                        return _fail(errc::type_mismatch, h.at, "expected a boolean");
                    }
                    ops->set_bool(p, h.info == 21);
                    return true;
                case ValueKind::signed_integer:
                case ValueKind::enumeration:
                case ValueKind::unsigned_integer: {
                    bool negative = false;
                    uint64_t n = 0;
                    if (!_integer(h, negative, n)) {
                        return false;
                    }
                    bool ok;
                    if (negative) {
                        ok = n <= uint64_t(INT64_MAX) && ops->set_int(p, -int64_t(n) - 1);
                    } else {
                        ok = ops->set_uint(p, n);
                    }
                    if (!ok) {
                        return _fail(errc::out_of_range, h.at, "a value out of the field's range");
                    }
                    return true;
                }
                case ValueKind::floating: {
                    double d;
                    if (h.major == 0 || h.major == 1) {
                        d = h.major == 0 ? double(h.n) : -1.0 - double(h.n);
                    } else if (h.major == 7 && h.info == 25) {
                        const uint16_t half = uint16_t(h.n);
                        const int e = (half >> 10) & 31;
                        const int m = half & 1023;
                        d = e == 0 ? std::ldexp(m, -24) : e == 31 ? (m ? std::numeric_limits<double>::quiet_NaN() : std::numeric_limits<double>::infinity())
                                                                  : std::ldexp(m + 1024, e - 25);
                        if (half & 0x8000) {
                            d = -d;
                        }
                    } else if (h.major == 7 && h.info == 26) {
                        d = std::bit_cast<float>(uint32_t(h.n));
                    } else if (h.major == 7 && h.info == 27) {
                        d = std::bit_cast<double>(h.n);
                    } else {
                        return _fail(errc::type_mismatch, h.at, "expected a number");
                    }
                    ops->set_double(p, d);
                    return true;
                }
                case ValueKind::string:
                case ValueKind::text: {
                    if (h.major != 3) {
                        return _fail(errc::type_mismatch, h.at, "expected a text");
                    }
                    if (h.n > uint64_t(_end - _p)) {
                        return _fail(errc::unexpected_end, h.at, "a text past the end of the input");
                    }
                    const std::string_view s(reinterpret_cast<const char*>(_p), size_t(h.n));
                    if (!_o.allow_invalid_utf8 && !utf8_text_valid(s.data(), s.data() + s.size())) {
                        return _fail(errc::invalid_utf8, h.at, "a text of invalid UTF-8");
                    }
                    _p += h.n;
                    if (ops->kind == ValueKind::text) {
                        ++_ran;   // its from_text, the program's code
                    }
                    if (!ops->set_text(p, s)) {
                        return _fail(errc::type_mismatch, h.at, "a text the field's type does not read");
                    }
                    return true;
                }
                case ValueKind::tuple: {
                    if (!_tuple_head(ops, h)) {
                        return false;
                    }
                    const KeptWay::Place here = _way.place(p);
                    uint32_t seen = _ran;
                    for (size_t i = 0; i < ops->fixed_count; ++i) {
                        if (_ran != seen) [[unlikely]] {
                            p = _found_again(here);
                            seen = _ran;
                        } else {
                            _way.back_to(here.links);
                        }
                        const ValueOps* e = nullptr;
                        // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 32 levels take 8.1 KB of 128 KB, 12 KB through setters; a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
                        if (!_value(ops->element(p, i, &e), e, list, f, depth + 1)) {
                            return false;
                        }
                    }
                    return true;
                }
                case ValueKind::json:
                case ValueKind::custom_json: {
                    // the item whole, read as a CBOR value, through JSON
                    _p = h.at;
                    const uint8_t* from = _p;
                    if (!_skip(depth)) {
                        return false;
                    }
                    auto v = cbor::parse(span<const byte>(reinterpret_cast<const byte*>(from), size_t(_p - from)));
                    if (ops->kind == ValueKind::custom_json) {
                        ++_ran;   // its from_json, the program's code
                    }
                    if (!v || !ops->from_json(p, v->to_json())) {
                        return _fail(errc::type_mismatch, from, "a value the field's JSON does not read");
                    }
                    return true;
                }
                default:
                    return _fail(errc::unsupported_value, h.at, "a field of no form");
            }
        }

        bool CborGraphReader::_shared(void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            const uint8_t* at = _p;
            const bool reference = _p[1] == 29;
            _p += 2;
            // the pointer the value goes into: the field's, or an
            // optional's pointer
            if (ops->kind != ValueKind::pointer) {
                if (reference) {
                    return _fail(errc::type_mismatch, at, "a reference to a shared object where no tracked_ptr is");
                }
                // shareable around a value that is no object: read as
                // it is, and remembered as no object
                _shares.push_back(Share{tracked_ptr<const void>(), nullptr});
                // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 32 levels take 8.1 KB of 128 KB, 12 KB through setters; a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
                return _value(p, ops, list, f, depth + 1);
            }
            if (reference) {
                Head h;
                if (!_head(h)) {
                    return false;
                }
                if (h.major != 0 || h.n >= _shares.size()) {
                    return _fail(errc::syntax, at, "a reference to no shareable value before it");
                }
                const Share& s = _shares[size_t(h.n)];
                if (s.type != ops->inner()) {
                    return _fail(errc::type_mismatch, at, "a reference to a shared object of another type");
                }
                ops->adopt(p, s.object);
                return true;
            }
            if (_null_next()) {
                return _fail(errc::syntax, at, "a shareable null");
            }
            // made and remembered before its content is read: a cycle
            // inside refers to it
            void* object = ops->emplace(p);
            _shares.push_back(Share{ops->pointer_of(p), ops->inner()});
            _way.anchor(object);   // held there
            ViewBarrier barrier;
            barrier.raise(views);   // an object: under the call's view alone, as it was written
            // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 32 levels take 8.1 KB of 128 KB, 12 KB through setters; a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
            return _value(object, ops->inner(), list, f, depth + 1);
        }

        bool CborGraphReader::_bytes(void* p, const ValueOps* ops, const Head& h) {
            if (h.major != 2) {
                return _fail(errc::type_mismatch, h.at, "expected bytes");
            }
            if (h.n > uint64_t(_end - _p)) {
                return _fail(errc::unexpected_end, h.at, "bytes past the end of the input");
            }
            struct Ctx {
                const uint8_t* at;
                size_t left;
            } ctx{_p, size_t(h.n)};
            _p += h.n;
            if (ops->kind == ValueKind::fixed) {
                if (h.n != ops->fixed_count) {
                    return _fail(errc::type_mismatch, h.at, "bytes of another length than the field's");
                }
                for (size_t i = 0; i < ctx.left; ++i) {
                    const ValueOps* e = nullptr;
                    *static_cast<std::byte*>(ops->element(p, i, &e)) = std::byte(ctx.at[i]);
                }
                return true;
            }
            if (container_class(ops) == ContainerClass::program) [[unlikely]] {
                // a program's container: its own operations between the
                // bytes, its place found again before core writes into it
                struct Checked {
                    CborGraphReader* r;
                    void* container;
                    KeptWay::Place here;
                    const uint8_t* at;
                    size_t left;
                } c{this, p, _way.place(p), ctx.at, ctx.left};
                return ops->read_elements(p, &c, [](void* x) {
                    auto& k = *static_cast<Checked*>(x);
                    ++k.r->_ran;
                    k.r->_stays(k.here, k.container);
                    return k.left > 0;
                }, [](void* x, void* e) {
                    auto& k = *static_cast<Checked*>(x);
                    *static_cast<std::byte*>(e) = std::byte(*k.at++);
                    --k.left;
                    return true;
                }, [](void* x) {
                    // core's test after the program's code no more() follows
                    // (its container built apart or gathered; DESIGN 1568)
                    auto& k = *static_cast<Checked*>(x);
                    ++k.r->_ran;
                    k.r->_stays(k.here, k.container);
                    return true;
                });
            }
            // the library's or std's container: no code of the program in it, no test
            return ops->read_elements(p, &ctx, [](void* c) { return static_cast<Ctx*>(c)->left > 0; }, [](void* c, void* e) {
                auto* x = static_cast<Ctx*>(c);
                *static_cast<std::byte*>(e) = std::byte(*x->at++);
                --x->left;
                return true;
            }, nullptr);
        }

        bool CborGraphReader::_array_head(const ValueOps* ops, const Head& h) {
            if (h.major != 4) {
                return _fail(errc::type_mismatch, h.at, "expected an array");
            }
            if (h.n > uint64_t(_end - _p)) {
                return _fail(errc::unexpected_end, h.at, "an array of more elements than bytes left");
            }
            if (ops->kind == ValueKind::fixed && h.n != ops->fixed_count) {
                return _fail(errc::type_mismatch, h.at, "an array of another length than the field's");
            }
            return true;
        }

        bool CborGraphReader::_tuple_head(const ValueOps* ops, const Head& h) {
            if (h.major != 4 || h.n != ops->fixed_count) {
                return _fail(errc::type_mismatch, h.at, "expected an array of " + std::to_string(ops->fixed_count));
            }
            return true;
        }

        bool CborGraphReader::_array(void* p, const ValueOps* ops, const Head& h, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            if (!_array_head(ops, h)) {
                return false;
            }
            if (ops->kind == ValueKind::fixed) {
                const KeptWay::Place here = _way.place(p);
                uint32_t seen = _ran;
                for (size_t i = 0; i < ops->fixed_count; ++i) {
                    if (_ran != seen) [[unlikely]] {
                        p = _found_again(here);
                        seen = _ran;
                    } else {
                        _way.back_to(here.links);
                    }
                    const ValueOps* e = nullptr;
                    // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 32 levels take 8.1 KB of 128 KB, 12 KB through setters; a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
                    if (!_value(ops->element(p, i, &e), e, list, f, depth + 1)) {
                        path.push_back(PathPart{i, {}, {}, 0});
                        return false;
                    }
                }
                return true;
            }
            // core writes into the container after each element and at the
            // end: its place found again first where the program's code ran
            // (an element's setter or from_text, the container's own
            // operations), and found where core holds it (DESIGN 1528)
            struct Ctx {
                CborGraphReader* r;
                const ValueOps* in;
                const MapperTable* list;
                const MapperEntry* f;
                uint32_t depth;
                uint64_t left;
                void* container;
                KeptWay::Place here;
                uint32_t seen;
                bool program;
                bool anchored;
                size_t i = 0;
            } ctx{this, ops->inner(), list, f, depth, h.n, p, _way.place(p), _ran, adds_run_code(ops), !runs_no_code(ops->inner(), views)};
            return ops->read_elements(p, &ctx, [](void* c) {
                auto* x = static_cast<Ctx*>(c);
                CborGraphReader& r = *x->r;
                if (x->program) {
                    ++r._ran;
                }
                if (r._ran != x->seen) [[unlikely]] {
                    r._stays(x->here, x->container);
                    x->seen = r._ran;
                }
                return x->left > 0;
            }, [](void* c, void* e) {
                auto* x = static_cast<Ctx*>(c);
                --x->left;
                CborGraphReader& r = *x->r;
                if (x->anchored) {
                    r._way.anchor(e);   // the element core made apart
                }
                if (r._leaf(x->in, x->depth + 1) ? !r._leaf_value(e, x->in, x->list, x->f, x->depth + 1)
                                                 : !r._value(e, x->in, x->list, x->f, x->depth + 1)) [[unlikely]] {
                    x->r->path.push_back(PathPart{x->i, {}, {}, 0});
                    return false;
                }
                r._way.back_to(x->here.links);
                if (r._ran != x->seen) [[unlikely]] {
                    r._stays(x->here, x->container);
                    x->seen = r._ran;
                }
                ++x->i;
                return true;
            }, ctx.program ? +[](void* c) {
                // core's test after the program's code no more() follows (its
                // container built apart or gathered; DESIGN 1568)
                auto* x = static_cast<Ctx*>(c);
                CborGraphReader& r = *x->r;
                ++r._ran;
                r._stays(x->here, x->container);
                x->seen = r._ran;
                return true;
            } : nullptr);
        }

        bool CborGraphReader::_map_head(const Head& h) {
            if (h.major != 5) {
                return _fail(errc::type_mismatch, h.at, "expected a map");
            }
            if (h.n > uint64_t(_end - _p)) {
                return _fail(errc::unexpected_end, h.at, "a map of more entries than bytes left");
            }
            return true;
        }

        bool CborGraphReader::_key(std::string& key) {
            Head k;
            if (!_head(k)) {
                return false;
            }
            if (k.major == 0 || k.major == 1) {
                key = integer_key(PeekHead{k.major, k.info, k.n});
            } else if (k.major == 3) {
                if (k.n > uint64_t(_end - _p)) {
                    return _fail(errc::unexpected_end, k.at, "a key past the end of the input");
                }
                key.assign(reinterpret_cast<const char*>(_p), size_t(k.n));
                _p += k.n;
            } else {
                return _fail(errc::type_mismatch, k.at, "a map's key of no text and no integer");
            }
            return true;
        }

        bool CborGraphReader::_map(void* p, const ValueOps* ops, const Head& h, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            if (!_map_head(h)) {
                return false;
            }
            struct Ctx {
                CborGraphReader* r;
                const ValueOps* in;
                const MapperTable* list;
                const MapperEntry* f;
                uint32_t depth;
                uint64_t left;
                std::string key;
                bool bad_key;   // a key that did not read: next() says no more keys, which read_entries takes for the map's end
                void* container;
                KeptWay::Place here;
                uint32_t seen;
                bool program;
                bool anchored;
                bool key_code;
            } ctx{this, ops->inner(), list, f, depth, h.n, {}, false, p, _way.place(p), _ran, adds_run_code(ops), !runs_no_code(ops->inner(), views), key_runs_code(ops->key())};
            const EntryStatus s = ops->read_entries(p, &ctx, [](void* c, std::string_view& key) {
                auto* x = static_cast<Ctx*>(c);
                CborGraphReader& r = *x->r;
                if (x->program) {
                    ++r._ran;
                }
                if (r._ran != x->seen) [[unlikely]] {
                    r._stays(x->here, x->container);
                    x->seen = r._ran;
                }
                if (x->left == 0) {
                    return false;
                }
                --x->left;
                if (!x->r->_key(x->key)) {
                    x->bad_key = true;
                    return false;
                }
                key = x->key;
                return true;
            }, [](void* c, void* v) {
                auto* x = static_cast<Ctx*>(c);
                CborGraphReader& r = *x->r;
                if (x->key_code) {
                    ++r._ran;   // the key's from_text, before this value
                }
                if (x->anchored) {
                    r._way.anchor(v);
                }
                if (!r._value(v, x->in, x->list, x->f, x->depth + 1)) [[unlikely]] {
                    r.path.push_back(PathPart{0, {}, x->key, 2});
                    return false;
                }
                r._way.back_to(x->here.links);
                if (r._ran != x->seen) [[unlikely]] {
                    r._stays(x->here, x->container);
                    x->seen = r._ran;
                }
                return true;
            });
            if (s == EntryStatus::bad_key) {
                return _fail(errc::type_mismatch, h.at, "a map's key its type does not read");
            }
            // a key that failed ends the map as a failure, never as its end
            // (the map then read short, and the bytes after it as the next
            // field's: a damaged map accepted)
            return s == EntryStatus::done && !ctx.bad_key;
        }

        bool CborGraphReader::_record_head(const Head& h) {
            if (h.major != 5) {
                return _fail(errc::type_mismatch, h.at, "expected a map of the fields");
            }
            if (h.n > uint64_t(_end - _p)) {
                return _fail(errc::unexpected_end, h.at, "a map of more entries than bytes left");
            }
            return true;
        }

        bool CborGraphReader::_record(void* p, const ValueOps* ops, const Head& h, uint32_t depth) {
            if (!_record_head(h)) {
                return false;
            }
            const KeptWay::Place here = _way.place(p);
            const MapperTable* t = record_table(p, ops, views, _frames, depth);
            if (!t) {
                return _fail(errc::unsupported_value, h.at, no_view_message(ops));
            }
            if (ops->per_object) [[unlikely]] {
                ++_ran;   // its describe, the program's code
                p = _found_again(here);
            }
            return _record_of(*t, p, h, depth);
        }

        bool CborGraphReader::_record_of(const MapperTable& fields, void* p, const Head& h, uint32_t depth) {
            // the fields read so far, a bit each: in the frame for a type
            // of up to 128 fields, on the heap past that
            uint64_t seen_here[2] = {0, 0};
            std::unique_ptr<uint64_t[]> seen_heap;
            uint64_t* seen = seen_here;
            if (fields.size() > 128) [[unlikely]] {
                seen_heap.reset(new uint64_t[(fields.size() + 63) / 64]());
                seen = seen_heap.get();
            }
            // the record's place, found again before a field where the
            // program's code ran since (DESIGN 1528)
            const KeptWay::Place here = _way.place(p);
            uint32_t ran = _ran;
            for (uint64_t k = 0; k < h.n; ++k) {
                Head key;
                if (!_head(key)) {
                    return false;
                }
                const MapperEntry* field = nullptr;
                size_t index = 0;
                std::string_view name;
                if (key.major == 0) {
                    // the last entry of the number, as describe() gave them
                    for (size_t i = fields.size(); i-- > 0;) {
                        if (fields[i].number && fields[i].number == key.n && !(fields[i].flags & NoSet)) {
                            field = &fields[i];
                            index = i;
                            break;
                        }
                    }
                } else if (key.major == 3) {
                    if (key.n > uint64_t(_end - _p)) {
                        return _fail(errc::unexpected_end, key.at, "a key past the end of the input");
                    }
                    name = std::string_view(reinterpret_cast<const char*>(_p), size_t(key.n));
                    _p += key.n;
                    const uint32_t i = fields.find(name);
                    if (i < fields.count && !fields[i].number && !(fields[i].flags & NoSet)) {
                        field = &fields[i];
                        index = i;
                    }
                } else {
                    return _fail(errc::type_mismatch, key.at, "a field's key of no text and no integer");
                }
                if (!field) {
                    // a field of another version of the type: skipped
                    if (!_skip(depth + 1)) {
                        return false;
                    }
                    continue;
                }
                const uint64_t bit = uint64_t(1) << (index % 64);
                if (seen[index / 64] & bit) {
                    return _fail(errc::duplicate_key, key.at, "the field " + (key.major == 0 ? std::to_string(key.n) : std::string(name)) + " given twice");
                }
                seen[index / 64] |= bit;
                if (_ran != ran) [[unlikely]] {
                    p = _found_again(here);
                    ran = _ran;
                } else {
                    _way.back_to(here.links);
                }
                // the path's part added only when the value fails (path)
                if (!(field->flags & (SetsThrough | Viewed))) [[likely]] {
                    if (_leaf(field->ops, depth + 1) ? !_leaf_value(field->at(p), field->ops, &fields, field, depth + 1)
                                                     : !_value(field->at(p), field->ops, &fields, field, depth + 1)) {
                        path.push_back(PathPart{0, field->name, {}, 1});
                        return false;
                    }
                } else if (!_entry(fields, *field, p, depth)) {
                    path.push_back(PathPart{0, field->name, {}, 1});
                    return false;
                }
            }
            for (size_t i = 0; i < fields.size(); ++i) {
                if (!(seen[i / 64] & (uint64_t(1) << (i % 64))) && (fields[i].flags & Required) && !(fields[i].flags & NoSet)) {
                    path.push_back(PathPart{0, fields[i].name, {}, 1});
                    return _fail(errc::missing_field, h.at, "missing field");
                }
            }
            return true;
        }

        SGCL_NOINLINE bool CborGraphReader::_entry(const MapperTable& fields, const MapperEntry& f, void* p, uint32_t depth) {
            const uint8_t* at = _p;
            ViewScope scope(views, fields, f);
            std::string refused;
            const KeptWay::Place here = _way.place(p);
            const uint32_t seen = _ran;
            auto fill = [&](void* v, const ValueOps* o) -> bool {
                if (!_value(v, o, &fields, &f, depth + 1)) {
                    return false;
                }
                if (_ran != seen) [[unlikely]] {
                    _stays(here, p);   // the object its setter is given
                }
                return true;
            };
            const int s = fill_entry(fields, f, p, fill, refused);
            if (f.flags & SetsThrough) {
                ++_ran;   // the setter
            }
            if (s == SetRefused) {
                return _fail(errc::invalid_value, at, refused.empty() ? std::string("the value was refused") : refused);
            }
            return s == SetDone;
        }

        SGCL_NOINLINE bool CborGraphReader::_value_form(void* p, const ValueOps* ops, const MapperTable& t, uint32_t depth) {
            const uint8_t* at = _p;
            ViewScope plain(views, ops);
            std::string refused;
            const KeptWay::Place here = _way.place(p);
            const uint32_t seen = _ran;
            auto fill = [&](void* v, const ValueOps* o) -> bool {
                if (!_value(v, o, nullptr, nullptr, depth + 1)) {
                    return false;
                }
                if (_ran != seen) [[unlikely]] {
                    _stays(here, p);
                }
                return true;
            };
            const int s = fill_value_form(*t.value_form, p, fill, refused);
            ++_ran;   // the value form's setter
            if (s == SetRefused) {
                return _fail(errc::invalid_value, at, refused.empty() ? std::string("the value was refused") : refused);
            }
            return s == SetDone;
        }

        bool CborGraphReader::_variant(void* p, const ValueOps* ops, const Head& h, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            void* v = nullptr;
            const ValueOps* a = nullptr;
            if (!_variant_head(p, ops, h, list, f, v, a)) {
                return false;
            }
            _way.pass(KeptWay::Alternative, p, v, ops, ops->index(p));
            // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 32 levels take 8.1 KB of 128 KB, 12 KB through setters; a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
            return _value(v, a, nullptr, nullptr, depth + 1);
        }

        SGCL_NOINLINE bool CborGraphReader::_viewed_entries(void* p, const ValueOps* ops, const MapperTable& t, uint32_t depth) {
            Head h;
            if (!_head(h) || !_record_head(h)) {
                return false;
            }
            ViewScope plain(views, ops);   // the type plain below, as the writer writes it
            return _record_of(t, p, h, depth);
        }

        SGCL_NOINLINE bool CborGraphReader::_representation(void* p, const ValueOps* ops, const MapperTable& t, uint32_t depth) {
            // a map of exactly one key, as json reads an object of one
            // (its reader's _representation): the key's entry read through
            // its setter, the type plain below
            Head h;
            if (!_head(h) || !_record_head(h)) {
                return false;
            }
            if (h.n != 1) {
                return _fail(errc::type_mismatch, h.at, h.n == 0 ? std::string("one representation expected, got none") : "one representation expected, got " + std::to_string(h.n));
            }
            const uint8_t* at = _p;
            std::string key;
            if (!_key(key)) {
                return false;
            }
            const uint32_t f = t.find(key);
            if (f == t.count || (t.entries[f].flags & NoSet)) {
                return _fail(errc::unknown_field, at, "\"" + key.substr(0, 40) + "\" is none of the representations");
            }
            const MapperEntry& e = t.entries[f];
            ViewScope plain(views, ops);
            std::string refused;
            const KeptWay::Place here = _way.place(p);
            const uint32_t seen = _ran;
            auto fill = [&](void* v, const ValueOps* o) -> bool {
                if (!_value(v, o, &t, &e, depth + 1)) {
                    return false;
                }
                if (_ran != seen) [[unlikely]] {
                    _stays(here, p);   // the object its setter is given
                }
                return true;
            };
            const uint8_t* value_at = _p;
            const int s = fill_entry(t, e, p, fill, refused);
            if (e.flags & SetsThrough) {
                ++_ran;
            }
            if (s != SetDone) {
                path.push_back(PathPart{0, {}, key, 2});
                if (s == SetRefused) {
                    return _fail(errc::invalid_value, value_at, refused.empty() ? std::string("the value was refused") : refused);
                }
                return false;
            }
            return true;
        }

        SGCL_NOINLINE void* CborGraphReader::_found_again(const KeptWay::Place& here) {
            const void* q = _way.again(here);
            if (!q) {
                read_gone();
            }
            return const_cast<void*>(q);
        }

        SGCL_NOINLINE void CborGraphReader::_stays(const KeptWay::Place& here, const void* p) {
            if (_way.again(here) != p) {
                read_gone();
            }
        }

        bool CborGraphReader::_variant_head(void* p, const ValueOps* ops, const Head& h, const MapperTable* list, const MapperEntry* f, void*& v, const ValueOps*& a) {
            if (h.major != 4 || h.n != 2) {
                return _fail(errc::type_mismatch, h.at, "expected [an alternative, its value]");
            }
            Head which;
            if (!_head(which)) {
                return false;
            }
            size_t alternative = SIZE_MAX;
            if (which.major == 0) {
                if (list && f && f->numbers_count) {
                    for (uint32_t a = 0; a < f->numbers_count; ++a) {
                        if (FieldAccess::alternative_number(*list, *f, a) == which.n) {
                            alternative = a;
                        }
                    }
                } else if (which.n < ops->alternatives) {
                    alternative = size_t(which.n);
                }
            } else if (which.major == 3) {
                if (which.n > uint64_t(_end - _p)) {
                    return _fail(errc::unexpected_end, which.at, "a name past the end of the input");
                }
                const std::string_view n(reinterpret_cast<const char*>(_p), size_t(which.n));
                _p += which.n;
                if (list && f) {
                    const size_t i = FieldAccess::index_of(*list, *f, n);
                    if (i < f->names_count) {
                        alternative = i;
                    }
                }
            }
            if (alternative >= ops->alternatives) {
                return _fail(errc::type_mismatch, which.at, "an alternative the variant has not");
            }
            a = nullptr;
            v = ops->emplace_alternative(p, alternative, &a);
            return true;
        }

        SGCL_NOINLINE void CborGraphReader::_count(const uint8_t* q, uint32_t depth, std::vector<Count>& out) const {
            // the containers open (a tag is no level: its content is the
            // same item), each with its record and its items left
            struct Open {
                size_t rec;      // its place in out; SIZE_MAX for a container of fewer than two
                uint64_t left;
            };
            sgcl::detail::SmallVector<Open, 16> open;
            Open cur{SIZE_MAX, 1};   // the value: one item
            for (;;) {
                while (cur.left == 0) {
                    if (open.empty()) {
                        return;
                    }
                    cur = open[open.size() - 1];
                    open.resize(open.size() - 1);
                    if (cur.rec != SIZE_MAX) {
                        ++out[cur.rec].done;   // the container whole: an item of its parent
                    }
                    --cur.left;
                }
                // an item of a container open d levels below the value lies
                // at least d levels below it in the walk (each container a
                // level of its own, an optional or a pointer one more)
                if (depth + open.size() > _o.max_depth) {
                    return;
                }
                const uint8_t* at = q;
                PeekHead h;
                if (!peek_head(q, _end, h)) {
                    return;
                }
                switch (h.major) {
                    case 2:
                    case 3:
                        if (h.n > uint64_t(_end - q)) {
                            return;
                        }
                        q += h.n;
                        break;
                    case 4:
                    case 5: {
                        if (h.n > uint64_t(_end - q)) {
                            return;
                        }
                        const uint64_t items = h.major == 5 ? h.n * 2 : h.n;
                        if (items == 0) {
                            break;
                        }
                        size_t rec = SIZE_MAX;
                        if (h.n >= 2) {
                            out.push_back(Count{at, 0});
                            rec = out.size() - 1;
                        }
                        open.push_back(cur);
                        cur = Open{rec, items};
                        continue;   // its first item next
                    }
                    case 6:
                        continue;   // a tag: its content is the item
                    case 7:
                        if (h.info == 24 && h.n < 32) {
                            return;
                        }
                        break;
                    default:
                        break;
                }
                if (cur.rec != SIZE_MAX) {
                    ++out[cur.rec].done;
                }
                --cur.left;
            }
        }

        SGCL_NOINLINE bool CborGraphReader::_by_frames(void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth) {
            // The calls' walk, a level a frame. A frame points at its value,
            // which the caller's T holds (a record's fields in place, a
            // pointer's object its pointer holds, held besides while the
            // value is read), or a block or a value this walk holds: a
            // vector or a deque of pointers made of its count of null ones
            // first, each then read by its index, the count read again
            // before each and at the end (a setter that changed it fails
            // the read: unsupported_value); the other sequences that keep
            // their elements where they are made (a vector, a deque or a
            // list of values, a list of pointers) read by the calls inside
            // their own read_elements (_within); a set, an immutable sequence and a
            // map's values made apart in a managed block, read there and
            // moved in whole at the end (a map's keys read again from their
            // places then, the first its key type refuses refused where the
            // map's own call refuses it, before its value is read). A
            // container makes no more elements than its items whole before
            // the walk would stop and one (_count). A failure leaves what
            // the calls' failure leaves: nothing the program sees, its T
            // dropped; its path is what the calls' way out gives it
            if (depth > _calls && sgcl::detail::stack_low()) {
                return _fail(errc::depth_limit, _p, ReaderNetWords);
            }
            // Commit: what the calls do once a value is read, under the
            // frames of the value: a setter's or a value form's value given
            // to it, the views pushed for it taken back, the barrier of its
            // first pointer lowered, the values held for it let go. The
            // objects emplaced for a value's pointers are held while it is
            // read (a tag-29 reference could reach an open object from a
            // setter), counted among the holds of the first frame the value
            // pushes, which its end lets go of
            enum Kind : uint8_t { Fields, Elements, Staged, Fixed, Entries, Commit };
            struct Frame {
                void* p;                   // the record, the container; Commit: the object a setter is given its value
                const ValueOps* ops;       // the container's
                const MapperTable* t;      // Fields: the table; the others: the list the elements are read with
                const MapperEntry* e;      // Fields: the entry being read; the others: the entry the elements are read with
                void* staged;              // Staged, Entries: the block; Commit: the value
                const uint8_t* at;         // the head (a missing field, a refused key); Commit: where the value began
                const MapperAccessor* a;   // Commit: the setter or the value form whose set_from it calls (nullptr: none)
                size_t next;
                size_t n;                  // the entries, or the elements made
                size_t total;              // the elements the head says
                size_t base;               // Fields: its seen marks; Entries: its keys' places
                size_t floor;              // Commit: the barrier's floor to give back
                uint32_t depth;
                uint32_t holds;            // what its value holds, last in held: the objects its pointers lead to, a setter's or a value form's value
                Kind kind;
                uint8_t views;             // Commit: the views pushed for the value
                bool child;                // a value of its own under way
                bool lower;                // Commit: a barrier raised
                bool tuple;                // Fixed: a tuple's, whose elements add nothing to the path
                bool program;              // Elements, Staged, Entries: filling it runs the program's code (adds_run_code)
                KeptWay::Place place;      // p's place, found again where the program's code ran since ran (DESIGN 1528)
                uint32_t ran;
            };
            sgcl::detail::FrameStack<Frame, 8> frames;
            std::vector<uint8_t> seen;                // the fields read of the records open
            std::vector<const uint8_t*> keys;         // the places of the keys of the maps open
            vector<tracked_ptr<const void>> held;     // the blocks, the values and the objects of the frames open, each until its frame ends
            std::vector<Count> counts;                // _count's, made at the first container of two items or more
            bool counted = false;
            const uint8_t* const from = _p;
            std::string key;
            // held for the value under way before its first frame, which
            // counts it among its holds (no Commit of its own where no view
            // is in force: the barrier needs none)
            uint32_t pending = 0;
            auto push = [&](Kind k, void* fp, const ValueOps* fo, const MapperTable* ft, const MapperEntry* fe, size_t n, uint32_t d) -> Frame& {
                Frame& fr = frames.push();
                fr = Frame{fp, fo, ft, fe, nullptr, nullptr, nullptr, 0, n, n, 0, 0, d, pending, k, 0, false, false, false, false, _way.place(fp), _ran};
                pending = 0;
                return fr;
            };
            // A frame come back to: its place found again where the program's
            // code ran since it was taken (a Commit's member, read in place,
            // with it; a barrier's Commit has no place), else the way back at
            // its level (DESIGN 1528)
            auto resume = [&](Frame& fr) {
                if (fr.ran == _ran || !fr.p) [[likely]] {
                    _way.back_to(fr.place.links);
                    fr.ran = _ran;
                    return;
                }
                char* q = static_cast<char*>(_found_again(fr.place));
                if (fr.kind == Commit && !fr.a && fr.staged) {
                    fr.staged = q + (static_cast<char*>(fr.staged) - static_cast<char*>(fr.p));
                }
                fr.p = q;
                fr.ran = _ran;
            };
            // The elements a frame makes for a container of h.n: its items
            // whole before the walk would stop, and one, at most h.n
            auto made = [&](const Head& h, bool map) -> size_t {
                if (h.n < 2) {
                    return size_t(h.n);
                }
                if (!counted) {
                    _count(from, depth, counts);
                    counted = true;
                }
                auto it = std::lower_bound(counts.begin(), counts.end(), h.at, [](const Count& c, const uint8_t* a) { return c.head < a; });
                if (it == counts.end() || it->head != h.at) {
                    return size_t(h.n);   // never: every head the frames reach lies in the value counted, before its stop
                }
                const uint64_t whole = map ? it->done / 2 : it->done;
                return size_t(whole < h.n ? whole + 1 : h.n);
            };
            // The text of the key at `at`, read again (read once before)
            auto key_at = [&](const uint8_t* at) -> std::string_view {
                const uint8_t* was = _p;
                _p = at;
                (void)_key(key);
                _p = was;
                return key;
            };
            // An entry read through its setter (its value made apart and
            // given to it at the Commit, or the member's place the setter
            // names) or its view: its Commit pushed under it, the value's
            // own place and operations in vp and vo. false: no frame can
            // take it (a setter with no value of its own to make), the calls
            // read it
            auto commit = [&](void* object, const MapperTable& t, const MapperEntry& e, void*& vp, const ValueOps*& vo) -> bool {
                const MapperAccessor* a = nullptr;
                uint32_t holds = 0;
                if (!(e.flags & SetsThrough)) {
                    vp = e.at(object);
                    vo = e.ops;
                } else {
                    const MapperAccessor& setter = t.accessors[e.accessor - 1];
                    vo = setter.value_ops;
                    if (setter.set_place) {
                        vp = const_cast<void*>(setter.set_place(setter.set_fn, object));
                    } else if (setter.make && setter.set_from) {
                        tracked_ptr<void> v = setter.make();
                        vp = v.get();
                        held.push_back(v);
                        holds = 1;
                        a = &setter;
                    } else {
                        return false;
                    }
                }
                uint8_t pushed = 0;
                if (e.flags & Viewed) {
                    const MapperAccessor& v = t.accessors[e.accessor - 1];
                    pushed = views.push(v.view_of, v.view) ? 1 : 0;
                }
                Frame& c = push(Commit, object, vo, nullptr, nullptr, 0, 0);
                c.staged = vp;
                c.at = _p;
                c.a = a;
                c.views = pushed;
                c.holds = holds;
                if (a) {
                    _way.anchor(vp);   // the value made apart, held
                }
                return true;
            };
            // a value: read whole (0), its frame pushed (1), failed (-1)
            auto start_value = [&](void* vp, const ValueOps* vo, const MapperTable* vl, const MapperEntry* vf, uint32_t d) -> int {
            again_value:
                Frame* vc = nullptr;   // the value's Commit, once a pointer is passed under a view
                // an object: under the call's view alone, as it was written
                auto value_commit = [&]() {
                    if (!vc && !views.empty()) {
                        vc = &push(Commit, nullptr, nullptr, nullptr, nullptr, 0, d);
                        vc->floor = views.raise();
                        vc->lower = true;
                    }
                };
                for (;;) {
                    if (d > _o.max_depth) {
                        (void)_too_deep();
                        return -1;
                    }
                    if (vo->kind != ValueKind::optional && vo->kind != ValueKind::pointer) {
                        break;
                    }
                    if (vo->kind == ValueKind::pointer && _end - _p > 1 && _p[0] == 0xd8 && (_p[1] == 28 || _p[1] == 29)) {
                        // a shareable or a shared object, as _shared reads it
                        const uint8_t* at = _p;
                        const bool reference = _p[1] == 29;
                        _p += 2;
                        if (reference) {
                            Head h;
                            if (!_head(h)) {
                                return -1;
                            }
                            if (h.major != 0 || h.n >= _shares.size()) {
                                (void)_fail(errc::syntax, at, "a reference to no shareable value before it");
                                return -1;
                            }
                            const Share& s = _shares[size_t(h.n)];
                            if (s.type != vo->inner()) {
                                (void)_fail(errc::type_mismatch, at, "a reference to a shared object of another type");
                                return -1;
                            }
                            vo->adopt(vp, s.object);
                            return 0;
                        }
                        if (_null_next()) {
                            (void)_fail(errc::syntax, at, "a shareable null");
                            return -1;
                        }
                        void* object = vo->emplace(vp);
                        _shares.push_back(Share{vo->pointer_of(vp), vo->inner()});   // held there
                        (void)value_commit();
                        _way.anchor(object);
                        vp = object;
                        vo = vo->inner();
                        ++d;
                        continue;
                    }
                    if (_null_next()) {
                        ++_p;
                        vo->reset(vp);
                        return 0;
                    }
                    void* object = vo->emplace(vp);
                    if (vo->kind == ValueKind::pointer) {
                        value_commit();
                        held.emplace_back(vo->pointer_of(vp));
                        if (vc) {
                            ++vc->holds;
                        } else {
                            ++pending;
                        }
                        _way.anchor(object);
                    } else {
                        _way.pass(KeptWay::Optional, vp, object, vo, 0);
                    }
                    vp = object;
                    vo = vo->inner();
                    ++d;
                }
                if (_end - _p > 1 && _p[0] == 0xd8 && (_p[1] == 28 || _p[1] == 29)) {
                    // shareable around a value that is no object: read as
                    // it is, a level below, and remembered as no object
                    const uint8_t* at = _p;
                    const bool reference = _p[1] == 29;
                    _p += 2;
                    if (reference) {
                        (void)_fail(errc::type_mismatch, at, "a reference to a shared object where no tracked_ptr is");
                        return -1;
                    }
                    _shares.push_back(Share{tracked_ptr<const void>(), nullptr});
                    ++d;
                    goto again_value;
                }
                if (!views.empty()) [[unlikely]] {
                    // a map under a view of named entries: a pair's, a
                    // tuple's, a container's entries (a frame of fields, the
                    // type plain below), a scalar's representation (by calls,
                    // behind the stack's net), as the calls read it (DESIGN 1528)
                    if (const MapperTable* t = views.find(vo); t && t->count && vo->kind != ValueKind::record && _p < _end && (*_p >> 5) == 5
                        && !(t->value_form && t->value_form->set)) {
                        if (!entries_kind(vo)) {
                            return _representation(vp, vo, *t, d) ? 0 : -1;
                        }
                        Head h;
                        if (!_head(h) || !_record_head(h)) {
                            return -1;
                        }
                        const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                        if (pushed) {
                            push(Commit, nullptr, nullptr, nullptr, nullptr, 0, d).views = pushed;
                        }
                        Frame& fr = push(Fields, vp, vo, t, nullptr, size_t(h.n), d);
                        fr.at = h.at;
                        fr.base = seen.size();
                        seen.resize(seen.size() + t->size(), 0);
                        return 1;
                    }
                    // a value form: from an item that is no map of fields
                    if (const MapperTable* t = views.find(vo); t && t->value_form && t->value_form->set
                        && (vo->kind != ValueKind::record || !t->count || value_form_takes_json(*t) || (_p < _end && (*_p >> 5) != 5))) {
                        const MapperAccessor& a = *t->value_form;
                        if (!a.make || !a.set_from) {
                            return _value_form(vp, vo, *t, d) ? 0 : -1;   // by calls, behind the stack's net
                        }
                        const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                        tracked_ptr<void> v = a.make();
                        held.push_back(v);
                        Frame& c = push(Commit, vp, a.value_ops, nullptr, nullptr, 0, d);
                        c.staged = v.get();
                        c.at = _p;
                        c.a = &a;
                        c.views = pushed;
                        c.holds += 1;   // the value form's value, above the pointers' objects
                        _way.anchor(v.get());
                        vp = v.get();
                        vo = a.value_ops;
                        vl = nullptr;
                        vf = nullptr;
                        ++d;
                        goto again_value;
                    }
                }
                Head h;
                if (!_head(h)) {
                    return -1;
                }
                while (h.major == 6) {
                    // a tag of another meaning: its content read
                    if (!_head(h)) {
                        return -1;
                    }
                }
                switch (vo->kind) {
                    case ValueKind::record: {
                        if (!_record_head(h)) {
                            return -1;
                        }
                        const KeptWay::Place vplace = _way.place(vp);
                        const MapperTable* t = record_table(vp, vo, views, _frames, d);
                        if (!t) {
                            (void)_fail(errc::unsupported_value, h.at, no_view_message(vo));
                            return -1;
                        }
                        if (vo->per_object) [[unlikely]] {
                            ++_ran;   // its describe, the program's code
                            vp = _found_again(vplace);
                        }
                        Frame& fr = push(Fields, vp, vo, t, nullptr, size_t(h.n), d);
                        fr.at = h.at;
                        fr.base = seen.size();
                        seen.resize(seen.size() + t->size(), 0);
                        return 1;
                    }
                    case ValueKind::sequence:
                    case ValueKind::fixed:
                    case ValueKind::set: {
                        if (vo->bytes) {
                            return _bytes(vp, vo, h) ? 0 : -1;
                        }
                        if (!_array_head(vo, h)) {
                            return -1;
                        }
                        if (vo->kind == ValueKind::fixed) {
                            push(Fixed, vp, vo, vl, vf, vo->fixed_count, d);
                            return 1;
                        }
                        if (graph_leaf(vo->inner()) && views.empty() && d + 1 <= _o.max_depth) {
                            // numbers or texts: read as the calls read them,
                            // each where read_elements adds it (no level
                            // below an element but a tagged one's)
                            return _array(vp, vo, h, vl, vf, d) ? 0 : -1;
                        }
                        if (vo->in_place && !by_index(vo)) {
                            // a vector's, a deque's or a list's values by
                            // value, a list's pointers: read inside the
                            // container's own read_elements by the calls'
                            // code, each element made apart and added whole
                            // (core gives such a container no block to stage
                            // its elements in, nor an element made apart), so
                            // that no place inside the program's container is
                            // kept while a setter of the program runs; what
                            // lies below by calls too, a level asking for the
                            // stack left
                            WithinCalls w(_within);
                            return _array(vp, vo, h, vl, vf, d) ? 0 : -1;
                        }
                        const size_t m = made(h, false);
                        if (vo->in_place) {
                            // a vector's or a deque's pointers: m null ones
                            // (no code of the program runs), each then stored
                            // by its index, the count read again before (the
                            // object a pointer leads to is held while it is
                            // read: no place of the container is kept)
                            // (in place: core gives the point after its
                            // clear and each add to more(), which for a
                            // program's own container counts its code and
                            // finds its place again before core's next add,
                            // gone a logic_error; DESIGN 1568)
                            struct Fill {
                                CborGraphReader* self;
                                KeptWay::Place place;
                                const void* p;
                                size_t left;
                                bool program;
                            } fill{this, _way.place(vp), vp, m, adds_run_code(vo)};
                            (void)vo->read_elements(vp, &fill, [](void* c) {
                                auto& x = *static_cast<Fill*>(c);
                                if (x.program) [[unlikely]] {
                                    ++x.self->_ran;   // the container's clear or its last add
                                    x.self->_stays(x.place, x.p);
                                }
                                return x.left-- > 0;
                            }, [](void*, void*) { return true; }, nullptr);
                            Frame& fr = push(Elements, vp, vo, vl, vf, m, d);
                            fr.total = size_t(h.n);
                            fr.at = h.at;
                            fr.program = fill.program;
                            return 1;
                        }
                        tracked_ptr<const void> owner;
                        void* block = vo->stage(m, owner);
                        held.push_back(owner);
                        Frame& fr = push(Staged, vp, vo, vl, vf, m, d);
                        fr.total = size_t(h.n);
                        fr.at = h.at;
                        fr.staged = block;
                        fr.program = adds_run_code(vo);
                        return 1;
                    }
                    case ValueKind::map: {
                        if (!_map_head(h)) {
                            return -1;
                        }
                        const size_t m = made(h, true);
                        tracked_ptr<const void> owner;
                        void* block = vo->stage(m, owner);
                        held.push_back(owner);
                        Frame& fr = push(Entries, vp, vo, vl, vf, m, d);
                        fr.total = size_t(h.n);
                        fr.at = h.at;
                        fr.staged = block;
                        fr.base = keys.size();
                        fr.program = adds_run_code(vo);
                        return 1;
                    }
                    case ValueKind::variant: {
                        void* v = nullptr;
                        const ValueOps* a = nullptr;
                        if (!_variant_head(vp, vo, h, vl, vf, v, a)) {
                            return -1;
                        }
                        _way.pass(KeptWay::Alternative, vp, v, vo, vo->index(vp));
                        vp = v;
                        vo = a;
                        vl = nullptr;
                        vf = nullptr;
                        ++d;
                        goto again_value;
                    }
                    case ValueKind::tuple: {
                        if (!_tuple_head(vo, h)) {
                            return -1;
                        }
                        push(Fixed, vp, vo, vl, vf, vo->fixed_count, d).tuple = true;
                        return 1;
                    }
                    default:
                        return _scalar(vp, vo, h, vl, vf, d) ? 0 : -1;
                }
            };
            // a value read whole lets go of what it held at once, one that
            // failed leaves it to the walk's end
            auto start = [&](void* vp, const ValueOps* vo, const MapperTable* vl, const MapperEntry* vf, uint32_t d) -> int {
                const int r = start_value(vp, vo, vl, vf, d);
                if (r == 0) {
                    for (; pending; --pending) {
                        held.pop_back();
                    }
                }
                return r;
            };
            int s = start(p, ops, list, f, depth);
            while (s >= 0 && !frames.empty()) {
                Frame& fr = frames.top();
                fr.child = false;
                resume(fr);
                if (fr.next == fr.n) {
                    // the frame's value whole
                    if (fr.n < fr.total) [[unlikely]] {
                        // never: the elements made end only where the
                        // item read after them fails (_count)
                        (void)_fail(errc::unexpected_end, _p, "a container of more items than its value holds");
                        s = -1;
                        break;
                    }
                    switch (fr.kind) {
                        case Fields: {
                            const MapperTable& t = *fr.t;
                            for (size_t i = 0; i < t.size(); ++i) {
                                if (!seen[fr.base + i] && (t[i].flags & Required) && !(t[i].flags & NoSet)) {
                                    path.push_back(PathPart{0, t[i].name, {}, 1});
                                    (void)_fail(errc::missing_field, fr.at, "missing field");
                                    s = -1;
                                    break;
                                }
                            }
                            seen.resize(fr.base);
                            break;
                        }
                        case Elements:
                            if (fr.ops->count(fr.p) != fr.n) [[unlikely]] {
                                (void)_fail(errc::unsupported_value, _p, CountChangedWords);
                                s = -1;
                            }
                            break;
                        case Staged:
                            if (fr.ops->take_checked) [[unlikely]] {
                                // a program's own container: its clear, each
                                // add and a container built apart its code,
                                // the place found again after each before
                                // core touches it again (DESIGN 1564)
                                struct Look {
                                    CborGraphReader* self;
                                    Frame* fr;
                                } look{this, &fr};
                                (void)fr.ops->take_checked(fr.p, fr.staged, fr.n, &look, [](void* c) {
                                    auto& x = *static_cast<Look*>(c);
                                    ++x.self->_ran;
                                    x.self->_stays(x.fr->place, x.fr->p);   // gone: std::logic_error
                                    x.fr->ran = x.self->_ran;
                                    return true;
                                });
                            } else {
                                fr.ops->take(fr.p, fr.staged, fr.n);   // the library's or std's container: its adds run none of the program's code but an element's comparison or hash (core's limit)
                            }
                            held.pop_back();
                            if (fr.program) {
                                ++_ran;   // its add or its comparison, the program's code
                            }
                            break;
                        case Entries: {
                            // core makes each key again (its from_text) and puts
                            // it into a map of its own between two calls of the
                            // key callback, then assigns the map after the last:
                            // where that runs the program's code, the map is
                            // found where core holds it at each call, before
                            // core goes on and before its assignment (DESIGN 1528)
                            struct Keys {
                                decltype(key_at)* again;
                                const uint8_t* const* at;
                                size_t n;
                                size_t i;
                                CborGraphReader* self;
                                Frame* fr;
                            } k{&key_at, keys.data() + fr.base, fr.n, 0, this, &fr};
                            (void)fr.ops->take_entries(fr.p, &k, [](void* c, std::string_view& out) {
                                auto& x = *static_cast<Keys*>(c);
                                if ((x.i || !x.fr->ops->own_iteration) && x.fr->program) [[unlikely]] {
                                    // the last key's from_text, its put; before the
                                    // first, a program's own map's default
                                    // constructor: the program's code. Gone, it
                                    // throws (DESIGN 1562, 1564)
                                    ++x.self->_ran;
                                    x.self->_stays(x.fr->place, x.fr->p);
                                    x.fr->ran = x.self->_ran;
                                }
                                if (x.i == x.n) {
                                    return false;
                                }
                                out = (*x.again)(x.at[x.i++]);
                                return true;
                            }, fr.staged);   // every key read and asked before (a refused one refused then)
                            held.pop_back();
                            keys.resize(fr.base);
                            if (fr.program) {
                                ++_ran;   // after the last key's ask: a program's map's own assignment
                            }
                            break;
                        }
                        case Fixed:
                            break;
                        case Commit:
                            // the value read: its setter given it, its views
                            // and its barrier taken back, as the calls end it
                            if (fr.a) {
                                std::string refused;
                                ++_ran;   // the setter or the value form, the program's code
                                if (fr.a->set_from(fr.a->set_fn, fr.p, fr.staged, &refused) == SetRefused) {
                                    (void)_fail(errc::invalid_value, fr.at, refused.empty() ? std::string("the value was refused") : refused);
                                    s = -1;
                                    break;
                                }
                            }
                            for (; fr.views; --fr.views) {
                                views.pop();
                            }
                            if (fr.lower) {
                                views.lower(fr.floor);
                                fr.lower = false;
                            }
                            break;
                    }
                    if (s < 0) {
                        break;
                    }
                    for (; fr.holds; --fr.holds) {
                        held.pop_back();
                    }
                    frames.pop();
                    continue;
                }
                const size_t i = fr.next++;
                const uint32_t d = fr.depth + 1;
                switch (fr.kind) {
                    case Fields: {
                        const MapperTable& t = *fr.t;
                        Head k;
                        if (!_head(k)) {
                            s = -1;
                            break;
                        }
                        const MapperEntry* field = nullptr;
                        size_t index = 0;
                        std::string_view name;
                        if (k.major == 0) {
                            // the last entry of the number, as describe() gave them
                            for (size_t x = t.size(); x-- > 0;) {
                                if (t[x].number && t[x].number == k.n && !(t[x].flags & NoSet)) {
                                    field = &t[x];
                                    index = x;
                                    break;
                                }
                            }
                        } else if (k.major == 3) {
                            if (k.n > uint64_t(_end - _p)) {
                                (void)_fail(errc::unexpected_end, k.at, "a key past the end of the input");
                                s = -1;
                                break;
                            }
                            name = std::string_view(reinterpret_cast<const char*>(_p), size_t(k.n));
                            _p += k.n;
                            const uint32_t x = t.find(name);
                            if (x < t.count && !t[x].number && !(t[x].flags & NoSet)) {
                                field = &t[x];
                                index = x;
                            }
                        } else {
                            (void)_fail(errc::type_mismatch, k.at, "a field's key of no text and no integer");
                            s = -1;
                            break;
                        }
                        if (!field) {
                            // a field of another version of the type: skipped
                            if (!_skip(d)) {
                                s = -1;
                            }
                            break;
                        }
                        if (seen[fr.base + index]) {
                            (void)_fail(errc::duplicate_key, k.at, "the field " + (k.major == 0 ? std::to_string(k.n) : std::string(name)) + " given twice");
                            s = -1;
                            break;
                        }
                        seen[fr.base + index] = 1;
                        fr.e = field;
                        fr.child = true;
                        if (!(field->flags & (SetsThrough | Viewed))) [[likely]] {
                            if (_leaf(field->ops, d)) {
                                if (!_leaf_value(field->at(fr.p), field->ops, &t, field, d)) {
                                    s = -1;
                                }
                            } else {
                                s = start(field->at(fr.p), field->ops, &t, field, d);
                            }
                            break;
                        }
                        void* vp = nullptr;
                        const ValueOps* vo = nullptr;
                        if (commit(fr.p, t, *field, vp, vo)) {
                            s = start(vp, vo, &t, field, d);
                        } else if (!_entry(t, *field, fr.p, fr.depth)) {
                            s = -1;   // by calls, behind the stack's net
                        }
                        break;
                    }
                    case Elements:
                    case Staged: {
                        const ValueOps* in = fr.ops->inner();
                        void* ep;
                        fr.child = true;
                        if (fr.kind == Staged) {
                            ep = static_cast<char*>(fr.staged) + i * fr.ops->stage_stride;
                        } else {
                            // the count read again: a setter of the program
                            // may have changed it while the element before
                            // was read
                            if (fr.ops->count(fr.p) != fr.n) [[unlikely]] {
                                (void)_fail(errc::unsupported_value, _p, CountChangedWords);
                                s = -1;
                                break;
                            }
                            if (fr.program) [[unlikely]] {
                                ++_ran;   // its count, the program's code
                                resume(fr);
                            }
                            const ValueOps* eo = nullptr;
                            ep = const_cast<void*>(fr.ops->element_of(fr.p, i, &eo));
                        }
                        if (_leaf(in, d)) {
                            if (!_leaf_value(ep, in, fr.t, fr.e, d)) {
                                s = -1;
                            }
                        } else {
                            if (fr.kind == Staged) {
                                _way.anchor(ep);   // in the block the walk holds
                            }
                            s = start(ep, in, fr.t, fr.e, d);
                        }
                        break;
                    }
                    case Fixed: {
                        const ValueOps* eo = nullptr;
                        void* ep = fr.ops->element(fr.p, i, &eo);
                        fr.child = true;
                        s = start(ep, eo, fr.t, fr.e, d);
                        break;
                    }
                    case Entries: {
                        // the key, as read_entries' next() reads it; one its
                        // key type refuses refused before its value is read
                        const uint8_t* at = _p;
                        if (!_key(key)) {
                            s = -1;
                            break;
                        }
                        if (fr.ops->key()->kind != ValueKind::string) {
                            const bool refused = key_refused(fr.ops, fr.p, key);
                            if (fr.program) {
                                ++_ran;   // the key's from_text, the map's own operations
                            }
                            if (refused) {
                                (void)_fail(errc::type_mismatch, fr.at, "a map's key its type does not read");
                                s = -1;
                                break;
                            }
                        }
                        keys.push_back(at);
                        fr.child = true;
                        void* vp = static_cast<char*>(fr.staged) + i * fr.ops->stage_stride;
                        _way.anchor(vp);   // in the block the walk holds
                        s = start(vp, fr.ops->inner(), fr.t, fr.e, d);
                        break;
                    }
                    case Commit:
                        break;   // never: a Commit has no elements (next == n)
                }
            }
            if (s >= 0) {
                return true;
            }
            // the path of the failure, the innermost first; the views and
            // the barriers of the Commits given back, as the calls' scopes
            // give them back
            for (size_t k = frames.size(); k-- > 0;) {
                Frame& fr = frames.at(k);
                if (fr.kind == Commit) {
                    for (; fr.views; --fr.views) {
                        views.pop();
                    }
                    if (fr.lower) {
                        views.lower(fr.floor);
                    }
                    continue;
                }
                if (!fr.child) {
                    continue;
                }
                if (fr.kind == Fields) {
                    path.push_back(PathPart{0, fr.e->name, {}, 1});
                } else if (fr.kind == Entries) {
                    // its entry's key: the map's keys from its base, one an
                    // entry begun (an inner map's keys lie after them)
                    path.push_back(PathPart{0, {}, std::string(key_at(keys[fr.base + fr.next - 1])), 2});
                } else if (!fr.tuple) {
                    path.push_back(PathPart{fr.next - 1, {}, {}, 0});
                }
            }
            return false;
        }
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        void CborGraphWriter::use(CallView view) noexcept {
            views.use(view);
            _count.views.use(view);
        }

        bool CborGraphWriter::write(const void* p, const ValueOps* ops) {
            _calls = typed_walks_by_frames ? 0 : CallLevels;   // the tests' hook, read once where the walk begins
            _count.walk_root(p, ops);   // its views the call's (use()); a walk of its own, a loop over a stack of the parts left
            if (ops->kind != ValueKind::pointer && _count.shared(p, ops)) {
                // a pointer inside back to the value itself: only a
                // tracked_ptr given whole comes back as that graph
                return _fail("the value is reached from inside itself: encode the tracked_ptr that holds it");
            }
            return _value(p, ops, nullptr, nullptr, 0);
        }

    }
}
