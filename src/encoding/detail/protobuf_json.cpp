//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/protobuf_json.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/detail/anchors.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/protobuf.h>   // protobuf_json.h compiles after it
#include <sgcl/encoding/detail/protobuf_json.h>
#include <src/core/detail/stack_guard.h>
#include <src/encoding/detail/held_entries.h>
#include <src/encoding/detail/kept_way.h>
#include <src/encoding/detail/kind_values.h>
#include <src/encoding/detail/plain_copies.h>
#include <src/encoding/detail/protobuf_forms.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        std::string pb_json_name(std::string_view name) {
            std::string out;
            bool upper = false;
            for (char c : name) {
                if (c == '_') {
                    upper = true;
                    continue;
                }
                out += upper && c >= 'a' && c <= 'z' ? char(c - 32) : c;
                upper = false;
            }
            return out;
        }

        // The JSON writer goes by frames (DESIGN 1227), as PbWriter does: a
        // message, a value form, a repeated field's elements and a map's
        // entries that may hold messages are frames of _stack, each building
        // its JSON in a builder of _builders; at its end it hands what it
        // built to the frame under it (_deliver), in the place the recursion
        // returned it to, so the JSON is the recursion's, member for member
        auto PbJsonWriter::message(const void* p, const ValueOps* ops) -> json {
            _root = _stack.size();
            _open_message(p, AnchorAt{}, ops);
            _run(_root);
            return _result;
        }

        void PbJsonWriter::_run(size_t base) {
            while (_stack.size() > base) {
                _step(_stack.top());
            }
        }

        auto PbJsonWriter::_push(uint8_t kind) -> Frame& {
            Frame& fr = _stack.push();
            fr.kind = kind;
            fr.next = 0;
            fr.end = 0;
            fr.count = 0;
            fr.builder = SIZE_MAX;
            fr.to_f = nullptr;
            fr.at = AnchorAt{};
            fr.element = Anchors::None;
            fr.view_pops = _owed.view_pops;
            fr.held = _owed.held;
            fr.anchors = _owed.anchors;
            _owed = Owed{};
            return fr;
        }

        void PbJsonWriter::_settle() {
            for (; _owed.view_pops; --_owed.view_pops) {
                views.pop();
            }
            if (_owed.held != SIZE_MAX) {
                while (_held.size() > _owed.held) {
                    _held.pop_back();
                }
                _owed.held = SIZE_MAX;
            }
            if (_owed.anchors != SIZE_MAX) {
                _anchors.truncate(_owed.anchors);
                _owed.anchors = SIZE_MAX;
            }
        }

        AnchorAt PbJsonWriter::_anchor(AnchorAt where, const void* holder, uint8_t kind, const ValueOps* ops, size_t index, const void* place) {
            if (_owed.anchors == SIZE_MAX) {
                _owed.anchors = _anchors.size();
            }
            return AnchorAt{_anchors.push(where, holder, kind, ops, index, place), 0};
        }

        void PbJsonWriter::_gone() {
            throw std::logic_error(
                "protobuf::to_json: the program's code (a getter, a value form, a text, a describe, a key's text, a sequence of its own) emptied an optional, switched a "
                "variant or changed a container while it was written, and the value being written is gone");
        }

        const void* PbJsonWriter::_hold(tracked_ptr<const void> value) {
            if (_owed.held == SIZE_MAX) {
                _owed.held = _held.size();
            }
            const void* p = value.get();
            _held.push_back(value);
            return p;
        }

        void PbJsonWriter::_deliver(const json& value) {
            if (_stack.size() == _root) {
                _result = value;
                return;
            }
            Frame& fr = _stack.top();
            switch (fr.kind) {
                case KMessage: {
                    const std::string_view n = fr.to_alt == SIZE_MAX ? fr.to_f->name : FieldAccess::name(*fr.to_list, *fr.to_f, fr.to_alt);
                    _builders[fr.builder].set(string(pb_json_name(n)), value);
                    ++fr.count;
                    return;
                }
                case KForm:
                    _forms[fr.items] = value;
                    return;
                case KArray:
                    _builders[fr.builder].push_back(value);
                    return;
                default:
                    _builders[fr.builder].set(string(std::string_view(_keys).substr(fr.keys)), value);
                    return;
            }
        }

        SGCL_NOINLINE void PbJsonWriter::_root_form(const MapperTable& t, const ValueOps* ops) {
            ViewScope plain(views, ops);   // the form's own value, of its type plainly
            if (const char* why = pb_no_single(views, t.value_form->value_ops)) [[unlikely]] {
                throw std::invalid_argument("protobuf::to_json: the value form of " + std::string(ops->type) + ": " + why);
            }
        }

        void PbJsonWriter::_open_message(const void* p, AnchorAt where, const ValueOps* ops) {
            if (++_depth > PbWriter::MaxDepth) {
                throw std::invalid_argument("protobuf::to_json: messages nested deeper than " + std::to_string(PbWriter::MaxDepth) + " (a cycle?)");
            }
            if (ops->per_object) {
                ++_anchors.code;   // describe, the program's code, run on this object
            }
            const MapperTable* t = record_table(p, ops, views, _frames, _depth);
            if (!t) {
                throw invalid_argument("protobuf::to_json: " + no_view_message(ops));
            }
            if (writes_value_form(*t)) [[unlikely]] {
                if (_stack.size() == _root) {
                    _root_form(*t, ops);   // the call's message: below it the field that holds the value was looked at
                }
                // the value of a view's unnamed entry, as the message's place
                // holds it, of its type plainly: written by the frame's first step
                Frame& fr = _push(KForm);
                fr.list = t;
                fr.p = p;
                fr.at = where;
                fr.in = ops;
                fr.items = _forms.size();
                _forms.push_back(json());
                return;
            }
            const MapperTable& list = *t;
            const bool ordered = pb_check_fields("protobuf::to_json", t, ops, views);
            const size_t order = _order.size();
            // the message found again after the program's code ran (a
            // describe, a oneof's getter) by its holder (gone:
            // std::logic_error, DESIGN 1515)
            p = _again(p, where);
            for (const MapperEntry& f : list) {
                if ((f.number || f.numbers_count) && !(f.flags & NoGet)) {
                    if (!f.number && (f.flags & GetsThrough)) [[unlikely]] {
                        ++_anchors.code;   // a oneof's number through its getter
                        _order.emplace_back(pb_entry_number(list, f, p), &f);
                        p = _again(p, where);
                        continue;
                    }
                    _order.emplace_back(pb_entry_number(list, f, p), &f);
                }
            }
            // by their numbers, a oneof by its alternative's that is set
            if (!ordered) {
                std::stable_sort(_order.begin() + std::ptrdiff_t(order), _order.end(), [&](const auto& a, const auto& b) { return a.first < b.first; });
            }
            Frame& fr = _push(KMessage);
            fr.list = t;
            fr.p = p;
            fr.at = where;
            fr.items = order;
            fr.next = order;
            fr.end = _order.size();
            fr.builder = _builders.size();
            _builders.push_back(json::builder());
        }

        void PbJsonWriter::_step(Frame& fr) {
            switch (fr.kind) {
                case KMessage: {
                    // the message found again at each field by its holder
                    // when the program's code ran since (gone:
                    // std::logic_error)
                    const MapperTable& list = *fr.list;
                    while (fr.next < fr.end) {
                        const void* p = _again(fr.p, fr.at);
                        const MapperEntry& f = *_order[fr.next++].second;
                        const bool opened = !(f.flags & (GetsThrough | Viewed)) ? _field(list, f, f.at(p), anchored_member(fr.at, f.offset), f.ops) : _entry_through(list, f, p, fr.at);
                        if (opened) {
                            return;
                        }
                        _settle();
                    }
                    const json value = fr.count ? _builders[fr.builder].build() : json::object({});
                    _builders.pop_back();
                    _order.resize(fr.items);
                    --_depth;
                    _finish(value);
                    return;
                }
                case KForm: {
                    if (fr.next == 0) {
                        fr.next = 1;
                        if (views.push(fr.in, nullptr)) {
                            ++_owed.view_pops;
                        }
                        static const MapperEntry none{};
                        const MapperTable& t = *fr.list;
                        const MapperAccessor& a = *t.value_form;
                        const void* p = _again(fr.p, fr.at);
                        ++_anchors.code;   // the value form's getter, the program's code
                        if (_plain(a.value_ops)) {
                            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                                _deliver(_whole_value(t, none, v, o));
                                return true;
                            };
                            emit_value_form(a, p, emit);
                            ++_anchors.code;   // the value's destructor, the program's code (DESIGN 1515)
                        } else if (a.hold) {
                            const void* v = _hold(a.hold(a.get_fn, p));
                            ++_anchors.code;   // the getter's value destroyed once held
                            if (_put(t, none, v, AnchorAt{}, a.value_ops)) {
                                return;   // the frame it opened delivers to this one
                            }
                        } else {
                            // a value that cannot be copied, which may hold
                            // messages: walked inside the getter's call under
                            // the net of the stack left (DESIGN 1227)
                            if (sgcl::detail::stack_low()) {
                                throw std::invalid_argument("protobuf::to_json: messages nested too deep for the thread's stack through getters whose values cannot be copied");
                            }
                            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                                const size_t base = _stack.size();
                                if (_put(t, none, v, AnchorAt{}, o)) {
                                    _run(base);   // the stack-left net above (DESIGN 1227)
                                } else {
                                    _settle();
                                }
                                return true;
                            };
                            emit_value_form(a, p, emit);
                            ++_anchors.code;   // the value's destructor, the program's code
                        }
                        _settle();
                    }
                    const json value = _forms[fr.items];
                    _forms.pop_back();
                    --_depth;
                    _finish(value);
                    return;
                }
                default:
                    // a vector's, a deque's, a fixed array's elements by
                    // index, the container found again and the count read
                    // again at each (one a callback shrinks it to ends it
                    // there), the element kept by its anchor
                    for (;;) {
                        const void* c = _again(fr.p, fr.at);
                        if (fr.next >= fr.ops->count(c)) {
                            break;
                        }
                        const ValueOps* eo = nullptr;
                        const void* e = fr.ops->element_of(c, fr.next, &eo);
                        _anchors.set(fr.element, fr.next++, e);
                        if (_put(*fr.list, *fr.f, e, AnchorAt{fr.element, 0}, fr.in)) {
                            return;
                        }
                        _settle();
                    }
                    break;
            }
            const json value = _builders[fr.builder].build();
            _builders.pop_back();
            _finish(value);
        }

        void PbJsonWriter::_finish(json value) {
            Frame& fr = _stack.top();
            Owed owed{fr.view_pops, fr.held, fr.anchors};
            _stack.pop();
            _owed = owed;
            _settle();
            _deliver(value);
        }

        void PbJsonWriter::_inside(const void* e, std::string_view key, AnchorAt where) {
            Frame& fr = _stack.top();   // the container's
            if (fr.kind == KMap) {
                _keys.resize(fr.keys);
                _keys.append(key);
            }
            const size_t base = _stack.size();
            if (_put(*fr.list, *fr.f, e, where, fr.in)) {
                _run(base);
            } else {
                _settle();
            }
        }

        void PbJsonWriter::_inside_end(bool in_key_order) {
            Frame& fr = _stack.top();
            if (fr.kind == KMap) {
                _keys.resize(fr.keys);
            }
            const json value = in_key_order ? _in_key_order(_builders[fr.builder].build()) : _builders[fr.builder].build();
            _builders.pop_back();
            _finish(value);
        }

        auto PbJsonWriter::_in_key_order(const json& built) -> json {
            const slice<const json::member> ms = built.members();
            if (ms.size() < 2) {
                return built;
            }
            // the positions sorted in plain memory, each member copied once
            // (RULES 3.11), by its key's text: the order core's sorted
            // iteration gave, whose gathered places outlived the iteration
            std::vector<size_t> order(ms.size());
            for (size_t i = 0; i < order.size(); ++i) {
                order[i] = i;
            }
            std::sort(order.begin(), order.end(), [&ms](size_t a, size_t b) {
                return ms[a].key.as_string_view() < ms[b].key.as_string_view();
            });
            vector<json::member> sorted;
            sorted.reserve(ms.size());
            for (const size_t i : order) {
                sorted.push_back(ms[i]);
            }
            return JsonAccess::object_of(sorted.data(), sorted.size());
        }

        auto PbJsonWriter::_in_key_order(vector<json::member>& ms) -> json {
            const size_t n = ms.size();
            if (n > 1) {
                // the positions sorted in plain memory, then each member
                // moved once along the permutation's cycles (RULES 3.11):
                // order[to] is the member that goes to to, set to to once
                // it is there
                std::vector<size_t> order(n);
                for (size_t i = 0; i < n; ++i) {
                    order[i] = i;
                }
                std::sort(order.begin(), order.end(), [&ms](size_t a, size_t b) {
                    return ms[a].key.as_string_view() < ms[b].key.as_string_view();
                });
                for (size_t start = 0; start < n; ++start) {
                    if (order[start] == start) {
                        continue;
                    }
                    json::member moving = std::move(ms[start]);
                    size_t to = start;
                    for (;;) {
                        const size_t from = order[to];
                        order[to] = to;
                        if (from == start) {
                            ms[to] = std::move(moving);
                            break;
                        }
                        ms[to] = std::move(ms[from]);
                        to = from;
                    }
                }
            }
            // as json::builder::build makes it: a key given twice kept once,
            // the last
            JsonAccess::distinct(ms, 0, true);
            return JsonAccess::object_of(ms.data(), ms.size());
        }

        // Whether a map's key's text is the library's own: a string's, an
        // integer's, a boolean's; every other kind's (a text type's, a
        // custom json's to_text, an enum's) counted as the program's code
        static bool pb_json_key_runs_no_code(const ValueOps* key) noexcept {
            switch (key->kind) {
                case ValueKind::string:
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::boolean:
                    return true;
                default:
                    return false;
            }
        }

        // An enumeration's number, its underlying value: an unsigned type's
        // value past INT64_MAX (a 64-bit type's, which get_int gives back
        // negative) as the unsigned number it is, asked of the type by a
        // set_int of -1 into a scratch, which an unsigned type refuses; read
        // back by from_json through set_uint (DESIGN 1565, round 4)
        static SGCL_NOINLINE json pb_json_enum_number(const void* p, const ValueOps* ops, int64_t v) {
            alignas(uint64_t) unsigned char scratch[sizeof(uint64_t)] = {};
            if (!ops->set_int(scratch, -1)) {
                return json(ops->get_uint(p));
            }
            return json(v);
        }

        // Whether a whole value's text is a text type's (the program's code
        // gives it), through an optional or a pointer
        static bool pb_json_text(const ValueOps* ops) noexcept {
            while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                ops = ops->inner();
            }
            return ops->kind == ValueKind::text;
        }

        bool PbJsonWriter::_whole(const ValueOps* ops) noexcept {
            for (;;) {
                switch (ops->kind) {
                    case ValueKind::record:
                        return false;
                    case ValueKind::optional:
                    case ValueKind::pointer:
                        ops = ops->inner();
                        break;
                    case ValueKind::sequence:
                    case ValueKind::fixed:
                        // bytes of a sequence of the program's own: by _own_bytes
                        return !ops->bytes || !ops->calls_program;
                    default:
                        return true;   // a value _whole_value writes: a scalar, a text, bytes, or null
                }
            }
        }

        // A bytes value of a sequence of the program's own (pitfall 35),
        // which _whole never takes as whole, so that its optional and its
        // alternative are anchored and a vector's or a deque's elements are
        // written by index: its count and its data (data()) the program's
        // code, the counter raised before each and the place found again
        // after each (gone: std::logic_error), before a byte is read from
        // the block data() gave (DESIGN 1515, round 5). A type without
        // data() gives its bytes through its iteration, the program's begin()
        // and iterator inside core's for_each: the place is found again
        // before it, and what that code does to what holds the type inside
        // the iteration is core's limit, as it is for a program's own
        // sequence's elements; a count of bytes other than its size() is a
        // value changed while it was written
        SGCL_NOINLINE void PbJsonWriter::_own_bytes(const void* p, AnchorAt where, const ValueOps* ops, bool omit_empty) {
            if (ops->byte_data_checked) {
                // one block (DESIGN 1564): core's checked read, data() and
                // then size(), the place found again after each (moved or
                // gone: a std::logic_error), the bytes encoded before the
                // program's code runs again
                struct Look {
                    PbJsonWriter* w;
                    const void* p;
                    AnchorAt where;
                } look{this, p, where};
                size_t m = 0;
                const std::byte* d = ops->byte_data_checked(p, &m, &look, [](void* c) {
                    auto& x = *static_cast<Look*>(c);
                    ++x.w->_anchors.code;   // the program's data() or size() ran
                    if (x.w->_again(x.p, x.where) != x.p) [[unlikely]] {
                        _gone();
                    }
                    return true;
                });
                if (m == 0 && omit_empty) {
                    return;
                }
                _deliver(json(base64::standard.encode(m ? span<const byte>(reinterpret_cast<const byte*>(d), m) : span<const byte>())));
                return;
            }
            ++_anchors.code;
            const size_t n = ops->count(p);
            p = _again(p, where);
            if (n == 0) {
                if (!omit_empty) {
                    _deliver(json(base64::standard.encode(span<const byte>())));
                }
                return;
            }
            if (ops->byte_data) {
                ++_anchors.code;
                const byte* d = static_cast<const byte*>(ops->byte_data(p));
                (void)_again(p, where);
                _deliver(json(base64::standard.encode(span<const byte>(d, n))));
                return;
            }
            struct Ctx {
                std::string raw;
                size_t left;
                bool more;
            } ctx{std::string(), n, false};
            ctx.raw.reserve(n);
            ++_anchors.code;   // its begin(), its iterator: the program's code
            ops->for_each(p, &ctx, [](void* c, const void* e) {
                auto* x = static_cast<Ctx*>(c);
                if (x->left == 0) {
                    x->more = true;
                    return false;
                }
                --x->left;
                x->raw.push_back(char(*static_cast<const std::byte*>(e)));
                return true;
            });
            ++_anchors.code;   // after its iteration
            if (ctx.left || ctx.more) [[unlikely]] {
                _gone();   // more or fewer bytes than its size(): changed while it was written
            }
            _deliver(json(base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(ctx.raw.data()), ctx.raw.size()))));
        }

        SGCL_NOINLINE bool PbJsonWriter::_entry_through(const MapperTable& list, const MapperEntry& f, const void* object, AnchorAt where) {
            if (f.flags & Viewed) {
                const MapperAccessor& a = list.accessors[f.accessor - 1];
                if (views.push(a.view_of, a.view)) {
                    ++_owed.view_pops;
                }
            }
            if (!(f.flags & GetsThrough)) {
                return _field(list, f, f.at(object), anchored_member(where, f.offset), f.ops);
            }
            const MapperAccessor& a = list.accessors[f.accessor - 1];
            if (a.get_place) {
                // a member a pointer names: its place, at the same offset in
                // every object of the type
                const void* v = a.get_place(a.get_fn, object);
                return _field(list, f, v, anchored_member(where, static_cast<const char*>(v) - static_cast<const char*>(object)), a.value_ops);
            }
            ++_anchors.code;   // the getter, the program's code; its value held or walked inside its call
            const ValueOps* in = a.value_ops;
            const bool whole = _plain(in) && ((in->kind != ValueKind::sequence && in->kind != ValueKind::set && in->kind != ValueKind::fixed) || in->bytes || _plain(in->inner()))
                && (in->kind != ValueKind::map || _plain(in->inner()));
            if (whole) {
                // written whole inside the getter's call: it opens no frame
                auto emit = [&](const void* v, const ValueOps* o) -> bool {
                    (void)_field(list, f, v, AnchorAt{}, o);
                    return true;
                };
                emit_entry(list, f, object, emit);
                ++_anchors.code;   // the getter's value destroyed as its call returned: the program's code (DESIGN 1515)
                return false;
            }
            if (a.hold) {
                const void* v = _hold(a.hold(a.get_fn, object));
                ++_anchors.code;   // the getter's value destroyed once held
                return _field(list, f, v, AnchorAt{}, a.value_ops);
            }
            if (sgcl::detail::stack_low()) {
                throw std::invalid_argument("protobuf::to_json: messages nested too deep for the thread's stack through getters whose values cannot be copied");
            }
            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                const size_t base = _stack.size();
                if (_field(list, f, v, AnchorAt{}, o)) {   // the stack-left net above (DESIGN 1227)
                    _run(base);
                } else {
                    _settle();
                }
                return true;
            };
            emit_entry(list, f, object, emit);
            ++_anchors.code;   // the getter's value destroyed as its call returned
            return false;
        }

        // A held map's members gathered whole (walk_held, DESIGN 1558): a
        // function of its own, so that the walk's state widens no frame of
        // _field, which every level of a message runs (the depth on a small
        // stack, DESIGN 1502); _again at every entry (value_code true), its
        // test of the counter the flag
        SGCL_NOINLINE void PbJsonWriter::_held_whole(const MapperTable& list, const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops, bool text) {
            const ValueOps* in = ops->inner();
            vector<json::member> ms;
            json::builder b;
            const bool hashed = ops->hashed;
            (void)walk_held(_held_store, p, ops, true, &_anchors.code, [&](const void* q) {
                return _again(q, where);
            }, [] {
                _gone();
            }, [&](std::string_view key, const void* v, const void*, const void*) {
                if (text) {
                    ++_anchors.code;   // the value's to_text: the program's code, the place found again before the next entry
                }
                // the key's text made a string before the value's code runs,
                // in its own statement: the arguments of a call are not
                // ordered (the walk's copy outlives the entry all the same)
                string k(key);
                if (hashed) {
                    ms.push_back(json::member{k, _leaf_json(list, f, v, in)});
                } else {
                    b.set(k, _leaf_json(list, f, v, in));
                }
                return true;
            });
            _deliver(hashed ? _in_key_order(ms) : b.build());
        }

        SGCL_NOINLINE void PbJsonWriter::_held_elements_inside(const void* p, AnchorAt where, const ValueOps* ops) {
            // each element kept by an anchor of its node (Anchors::Held): a
            // place inside it found again after the program's code is gone
            // where the code erased it; its frames run inside the walk, by
            // calls (the stack-left net of the caller)
            const size_t held = held_push(_anchors, where, p, ops);
            (void)walk_held_elements(_held_store, p, ops, true, [&](const void* q) {
                return _held_again(q, held);   // where: the walk's frame keeps no copy (the depth, DESIGN 1502)
            }, [] {
                _gone();
            }, [&](const void* element, const void* node, const void*) {
                const void* e = held_anchor(_anchors, held, node, element);   // e from its answer: no register kept across the call
                _inside(e, std::string_view(), AnchorAt{held, 0});
                return true;
            });
            _anchors.truncate(held);   // held: the size before its push
        }

        SGCL_NOINLINE const void* PbJsonWriter::_held_again(const void* q, size_t held) {
            return _again(q, _anchors.at_of(held));
        }

        SGCL_NOINLINE void PbJsonWriter::_held_entries_inside(const void* p, AnchorAt where, const ValueOps* ops) {
            // each value kept by an anchor of its entry's node, as
            // _held_elements_inside keeps an element; the key's text the
            // walk's copy (HeldKey), in this frame alone
            const size_t held = held_push(_anchors, where, p, ops);
            (void)walk_held(_held_store, p, ops, true, &_anchors.code, [&](const void* q) {
                return _held_again(q, held);   // where: the walk's frame keeps no copy (the depth, DESIGN 1502)
            }, [] {
                _gone();
            }, [&](std::string_view k, const void* v, const void* node, const void*) {
                _anchors.truncate(held + 1);
                _anchors.set(held, reinterpret_cast<uintptr_t>(node), v);
                _inside(v, k, AnchorAt{held, 0});
                return true;
            });
            _anchors.truncate(held);   // held: the size before its push
        }

        SGCL_NOINLINE bool PbJsonWriter::_copied_members(const void* p, const ValueOps* ops) {
            // core's plain walk, which runs nothing of the program's for a
            // map of std's but a key's text of its own type, the values then
            // written from the copies with no iterator of std's alive, each
            // the writer's own place
            PlainEntries es;
            if (!es.gather(p, ops)) [[unlikely]] {
                return false;   // a value the copy cannot take: the map's own iteration
            }
            (void)es.each(this, [](void* c, std::string_view key, const void* v) {
                static_cast<PbJsonWriter*>(c)->_inside(v, key);   // the stack-left net of the caller (DESIGN 1502)
                return true;
            });
            return true;
        }

        SGCL_NOINLINE json PbJsonWriter::_held_texts(const MapperTable& list, const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops) {
            const ValueOps* in = ops->inner();
            json::builder a;
            (void)walk_held_elements(_held_store, p, ops, true, [&](const void* q) {
                return _again(q, where);
            }, [] {
                _gone();
            }, [&](const void* e, const void*, const void*) {
                a.push_back(_whole_value(list, f, e, in));
                return true;
            });
            return a.build();
        }

        bool PbJsonWriter::_field(const MapperTable& list, const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops) {
            Frame& fr = _stack.top();   // the message
            fr.to_list = &list;
            fr.to_f = &f;
            fr.to_alt = SIZE_MAX;
            if (!views.empty() && ops->kind != ValueKind::record) [[unlikely]] {
                // a view's value form: the field is its value (a message's
                // own, a record's, at _open_message)
                if (const MapperAccessor* a = pb_value_form(views, ops, false)) {
// rules-lint: ok a chain of the program's types: _field_form puts the view out of force over ops before it gives the form's value back to _field, so each type's form is met once a field; the types a program describes bound the chain, which no input chooses
                    return _field_form(list, f, p, ops, *a);
                }
            }
            switch (ops->kind) {
                case ValueKind::optional:
                case ValueKind::pointer: {
                    if (!ops->has_value(p)) {
                        return false;
                    }
                    const ValueOps* in = ops->inner();
                    const void* v = ops->value(p);
                    _hold_pointed(p, ops);
                    // a pointer's object held; an optional's value and a
                    // variant's alternative their own anchors (DESIGN 1515)
                    const AnchorAt vat = ops->kind == ValueKind::pointer || (_plain(in) && in->kind != ValueKind::variant) ? AnchorAt{} : _inside_holder(where, p, Anchors::Optional, ops, 0, v);
                    if (in->kind == ValueKind::variant && f.numbers_count) {
                        const size_t i = in->index(v);
                        const ValueOps* alt = nullptr;
                        const void* a = in->alternative(v, &alt);
                        if (!a) {
                            return false;   // valueless by an exception: no alternative set, as encode writes it
                        }
                        fr.to_alt = i;
                        if (alt->kind != ValueKind::record || !views.empty()) {
                            if (const char* why = pb_no_single(views, alt)) [[unlikely]] {
                                const std::string_view name = FieldAccess::name(list, f, i);
                                pb_refuse_field("protobuf::to_json", list, name.empty() ? f.name : name, why);
                            }
                        }
                        return _put(list, f, a, _plain(alt) ? AnchorAt{} : _inside_holder(vat, v, Anchors::Alternative, in, i, a), alt);
                    }
                    return _put(list, f, v, vat, in);
                }
                case ValueKind::sequence:
                case ValueKind::set:
                case ValueKind::fixed: {
                    if (ops->bytes && ops->calls_program) [[unlikely]] {
                        _own_bytes(p, where, ops, true);   // nothing for an empty one
                        return false;
                    }
                    // a container neither the library's nor std's (a
                    // program's own sequence, pitfall 35): its count and its
                    // iteration the program's code, the counter raised before them and
                    // after its iteration, the container found again after
                    // its count (DESIGN 1515)
                    const bool code = _anchors.program_container(ops);
                    if (code) [[unlikely]] {
                        ++_anchors.code;
                    }
                    const size_t count = ops->count(p);
                    if (code) [[unlikely]] {
                        p = _again(p, where);
                    }
                    if (count == 0) {
                        return false;
                    }
                    if (ops->bytes) {
                        return _put(list, f, p, AnchorAt{}, ops);
                    }
                    const ValueOps* in = ops->inner();
                    const bool by_index = (ops->kind == ValueKind::fixed || (ops->in_place && !code)) && ops->element_of;
                    // a set's, a list's of the library's whose elements are
                    // texts (their to_text the program's code): every node
                    // held, never the container's own iteration, which would
                    // step from a node the code erased (package 1576)
                    if (!by_index && _plain(in) && pb_json_text(in) && elements_held(ops)) {
                        ++_anchors.code;   // the elements' texts
                        _deliver(_held_texts(list, f, p, where, ops));
                        return false;
                    }
                    // a text type's elements (the program's code) of a
                    // vector, a deque or a fixed array by index below
                    if (_plain(in) && (!by_index || !pb_json_text(in))) {
                        if (pb_json_text(in)) {
                            ++_anchors.code;   // the elements' texts: the program's code, run inside the iteration
                        }
                        json::builder a;
                        struct Ctx {
                            const MapperTable* list;
                            const MapperEntry* f;
                            const ValueOps* in;
                            json::builder* a;
                        } ctx{&list, &f, in, &a};
                        ops->for_each(p, &ctx, [](void* c, const void* e) {
                            auto* x = static_cast<Ctx*>(c);
                            x->a->push_back(_whole_value(*x->list, *x->f, e, x->in));
                            return true;
                        });
                        if (code) [[unlikely]] {
                            ++_anchors.code;   // after its iteration, the program's code
                        }
                        _deliver(a.build());
                        return false;
                    }
                    // elements that may hold messages: a frame keeps no
                    // place of an element across the program's code (DESIGN
                    // 1480, 1502). A vector's, a deque's, a fixed array's by
                    // index, the container found again and the count read
                    // again at each, by the array's frame, a place inside the
                    // element kept by its anchor and found again after the
                    // program's code ran (round 2); a set's, a list's,
                    // another sequence's inside the container's own
                    // iteration, which alone keeps an element another actor
                    // may erase, by calls, the frames each opens run there,
                    // the stack left asked first
                    if (!by_index && sgcl::detail::stack_low()) {
                        throw std::invalid_argument("protobuf::to_json: messages nested too deep for the thread's stack (in a set, a map or a list, written by calls)");
                    }
                    const size_t mark = _anchors.size();
                    if (by_index) {
                        // its elements' anchor, the frame's own
                        if (_owed.anchors == SIZE_MAX) {
                            _owed.anchors = mark;
                        }
                        (void)_anchors.push(where, p, Anchors::Element, ops, 0, nullptr);
                    }
                    Frame& a = _push(KArray);
                    a.list = &list;
                    a.f = &f;
                    a.p = p;
                    a.at = where;
                    a.in = in;
                    a.ops = ops;
                    a.element = mark;
                    a.builder = _builders.size();
                    _builders.push_back(json::builder());
                    if (by_index) {
                        return true;
                    }
                    // a list's, a set's of std's whose elements' writing runs
                    // the program's code (a view's value form): from copies of
                    // its elements made first, std's iteration holding none
                    // (DESIGN 1564, 1565)
                    if (elements_held(ops) && value_runs_code(in, views)) {
                        // a set's, a list's of the library's whose elements'
                        // writing may run the program's code: every node held
                        // (package 1576); else its own iteration, its frame
                        // and its stack a level
                        _held_elements_inside(p, where, ops);
                    } else if (!written_from_copies(p, ops, views) || !_copied_inside(p, ops)) {
                        ops->for_each(p, this, [](void* c, const void* e) {
                            static_cast<PbJsonWriter*>(c)->_inside(e, std::string_view());   // the stack-left net above (DESIGN 1502)
                            return true;
                        });
                    }
                    if (code) [[unlikely]] {
                        ++_anchors.code;   // after its iteration, the program's code
                    }
                    _inside_end(false);
                    return false;
                }
                case ValueKind::map: {
                    // the keys' texts but a string's, an integer's, a
                    // boolean's (a text type's, a custom json's to_text),
                    // the values' texts, a count and an iteration of a map
                    // neither the library's nor std's: the program's code, the
                    // counter raised before them and after the iteration
                    // (DESIGN 1515, pitfall 35)
                    const ValueOps* in = ops->inner();
                    // values a view's value form gives as whole values (DESIGN
                    // 1565): the getter the program's code at every entry, as a
                    // value's text is
                    bool leaf_form = false;
                    if (!views.empty()) [[unlikely]] {
                        if (const MapperAccessor* vf = pb_value_form(views, in, false)) {
                            ViewScope plain(views, in);
                            leaf_form = _plain(vf->value_ops);
                        }
                    }
                    const bool code = !pb_json_key_runs_no_code(ops->key()) || pb_json_text(in) || leaf_form || _anchors.program_container(ops);
                    if (code) [[unlikely]] {
                        ++_anchors.code;
                    }
                    const size_t count = ops->count(p);
                    if (code) [[unlikely]] {
                        p = _again(p, where);
                    }
                    if (count == 0) {
                        return false;
                    }
                    struct Raise {
                        Anchors& a;
                        bool code;
                        ~Raise() {
                            if (code) {
                                ++a.code;   // after its iteration
                            }
                        }
                    } raise{_anchors, code};
                    // a map of the library's node containers whose whole
                    // values or keys run the program's code (a key's to_text,
                    // a value that is a text): every entry's node held, an
                    // entry the code erased meanwhile passed over, one it
                    // added not given (_held_whole, walk_held, DESIGN 1558);
                    // any other map inside its own iteration, where code that
                    // erases the entry it stands on or grows the map is core's
                    // limit: a map whose values may hold messages too, whose
                    // frames run inside the walk by calls, where the held
                    // walk's state on every level of maps inside one another
                    // would pass the depth a small stack keeps (DESIGN 1502)
                    const bool text = pb_json_text(in) || leaf_form;
                    const bool held = (leaf_form || _plain(in)) && (text || !pb_json_key_runs_no_code(ops->key())) && walked_held(ops);
                    if (held) {
                        _held_whole(list, f, p, where, ops, text);
                        return false;
                    }
                    if (_plain(in) && ops->hashed) {
                        // its members gathered where the map's order puts
                        // them, then put in the order of their keys
                        vector<json::member> ms;
                        struct Ctx {
                            const MapperTable* list;
                            const MapperEntry* f;
                            const ValueOps* in;
                            vector<json::member>* ms;
                        } ctx{&list, &f, in, &ms};
                        ops->for_each_entry(p, &ctx, [](void* c, std::string_view key, const void* v) {
                            auto* x = static_cast<Ctx*>(c);
                            x->ms->push_back(json::member{string(key), _whole_value(*x->list, *x->f, v, x->in)});
                            return true;
                        }, false);
                        _deliver(_in_key_order(ms));
                        return false;
                    }
                    if (_plain(in)) {
                        json::builder m;
                        struct Ctx {
                            const MapperTable* list;
                            const MapperEntry* f;
                            const ValueOps* in;
                            json::builder* m;
                        } ctx{&list, &f, in, &m};
                        ops->for_each_entry(p, &ctx, [](void* c, std::string_view key, const void* v) {
                            auto* x = static_cast<Ctx*>(c);
                            string k(key);   // before the value's code, in its own statement: the arguments of a call are not ordered
                            x->m->set(k, _whole_value(*x->list, *x->f, v, x->in));
                            return true;
                        }, false);
                        _deliver(m.build());
                        return false;
                    }
                    // values that may hold messages: inside the map's own
                    // iteration, which alone keeps an entry another actor may
                    // erase, by calls, the frames each value opens run there,
                    // the stack left asked first (DESIGN 1480, 1502); a hashed
                    // map's members put in the order of their keys after it
                    if (sgcl::detail::stack_low()) {
                        throw std::invalid_argument("protobuf::to_json: messages nested too deep for the thread's stack (in a set, a map or a list, written by calls)");
                    }
                    // a map of std's whose values' writing runs the
                    // program's code (a view's value form): from copies of
                    // its entries made first, in its own order, never on
                    // std's own iteration, which would step from a node the
                    // code erased (as encode's _map; package 1576)
                    const bool by_keys = written_by_keys(p, ops, views);
                    Frame& m = _push(KMap);
                    m.list = &list;
                    m.f = &f;
                    m.in = in;
                    m.keys = _keys.size();
                    m.builder = _builders.size();
                    _builders.push_back(json::builder());
                    if (by_keys && _copied_members(p, ops)) [[unlikely]] {
                        // written from the copies
                    } else if (walked_held(ops) && (!pb_json_key_runs_no_code(ops->key()) || value_runs_code(in, views))) {
                        // a map of the library's node containers whose
                        // entries' writing may run the program's code: every
                        // entry's node held, never the map's own iteration,
                        // which would step from a node the code erased
                        // (package 1576); else its own iteration
                        _held_entries_inside(p, where, ops);
                    } else {
                        ops->for_each_entry(p, this, [](void* c, std::string_view key, const void* v) {
                            static_cast<PbJsonWriter*>(c)->_inside(v, key);
                            return true;
                        }, false);
                    }
                    _inside_end(ops->hashed);
                    return false;
                }
                case ValueKind::record:
                    _open_message(p, where, ops);
                    return true;
                case ValueKind::text: {
                    // a text type's text: the program's code, run once, the
                    // place read no more after it
                    ++_anchors.code;
                    const string s = ops->get_text(p);
                    if (!(f.flags & Required) && s.empty()) {
                        return false;
                    }
                    _deliver(json(s));
                    return false;
                }
                default:
                    if (!(f.flags & Required) && _is_default(p, ops)) {
                        return false;
                    }
                    _deliver(_whole_value(list, f, p, ops));
                    return false;
            }
        }

        bool PbJsonWriter::_put(const MapperTable& list, const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops) {
            for (;;) {
                if (!views.empty() && ops->kind != ValueKind::record) [[unlikely]] {
                    if (const MapperAccessor* fa = pb_value_form(views, ops, false)) {
                        // the value form: the value as one value, of its type
                        // plainly over it, as encode's _put writes it; its
                        // getter the program's code, its value held or
                        // written inside its call (DESIGN 1565)
                        if (views.push(ops, nullptr)) {
                            ++_owed.view_pops;
                        }
                        ++_anchors.code;
                        const MapperAccessor& a = *fa;
                        if (_plain(a.value_ops)) {
                            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                                _deliver(_whole_value(list, f, v, o));
                                return true;
                            };
                            emit_value_form(a, p, emit);
                            ++_anchors.code;   // the value's destructor, the program's code
                            return false;
                        }
                        if (a.hold) {
                            p = _hold(a.hold(a.get_fn, p));
                            ++_anchors.code;   // the getter's value destroyed once held
                            where = AnchorAt{};
                            ops = a.value_ops;
                            continue;
                        }
                        _put_form_inside(list, f, p, a);
                        return false;
                    }
                }
                switch (ops->kind) {
                    case ValueKind::record:
                        _open_message(p, where, ops);
                        return true;
                    case ValueKind::optional:
                    case ValueKind::pointer: {
                        if (!ops->has_value(p)) {
                            _deliver(json());
                            return false;
                        }
                        _hold_pointed(p, ops);
                        const void* v = ops->value(p);
                        const ValueOps* in = ops->inner();
                        // a pointer's object held; an optional's value its
                        // own anchor (DESIGN 1515)
                        where = ops->kind == ValueKind::pointer || _plain(in) ? AnchorAt{} : _inside_holder(where, p, Anchors::Optional, ops, 0, v);
                        p = v;
                        ops = in;
                        break;
                    }
                    default:
                        if (ops->kind == ValueKind::text) {
                            ++_anchors.code;   // a text type's text, the program's code, read once
                        } else if (ops->bytes && ops->calls_program) [[unlikely]] {
                            _own_bytes(p, where, ops, false);
                            return false;
                        }
                        _deliver(_whole_value(list, f, p, ops));
                        return false;
                }
            }
        }

        bool PbJsonWriter::_viewed(const ValueOps* ops) const noexcept {
            for (;;) {
                if (ops->kind != ValueKind::optional && ops->kind != ValueKind::pointer) {
                    return pb_value_form(views, ops, false) != nullptr;
                }
                ops = ops->inner();
            }
        }

        // A field through a view's value form, as encode's _put writes one:
        // the getter's value written as the field by its kind (a default
        // left out where the field has no presence), of its type plainly;
        // held where it may hold messages, or walked inside the getter's call
        SGCL_NOINLINE bool PbJsonWriter::_field_form(const MapperTable& list, const MapperEntry& f, const void* p, const ValueOps* ops, const MapperAccessor& a) {
            if (views.push(ops, nullptr)) {
                ++_owed.view_pops;
            }
            ++_anchors.code;   // the getter, the program's code
            if (_plain(a.value_ops)) {
                auto emit = [&](const void* v, const ValueOps* o) -> bool {
                    (void)_field(list, f, v, AnchorAt{}, o);
                    return true;
                };
                emit_value_form(a, p, emit);
                ++_anchors.code;   // the value's destructor, the program's code
                return false;
            }
            if (a.hold) {
                const void* v = _hold(a.hold(a.get_fn, p));
                ++_anchors.code;   // the getter's value destroyed once held
// rules-lint: ok a chain of the program's types: the view is out of force over ops for the form's value, so _field meets each type's form once a field; the types a program describes bound the chain, which no input chooses
                return _field(list, f, v, AnchorAt{}, a.value_ops);
            }
            if (sgcl::detail::stack_low()) {
                throw std::invalid_argument("protobuf::to_json: messages nested too deep for the thread's stack through getters whose values cannot be copied");
            }
            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                const size_t base = _stack.size();
                if (_field(list, f, v, AnchorAt{}, o)) {   // the stack-left net above (DESIGN 1227)
                    _run(base);
                } else {
                    _settle();
                }
                return true;
            };
            emit_value_form(a, p, emit);
            ++_anchors.code;   // the value's destructor
            return false;
        }

        // A value form whose value cannot be copied and may hold messages:
        // walked inside the getter's call, under the net of the stack left
        // (DESIGN 1227), as encode's _put_value_form
        SGCL_NOINLINE void PbJsonWriter::_put_form_inside(const MapperTable& list, const MapperEntry& f, const void* p, const MapperAccessor& a) {
            if (sgcl::detail::stack_low()) {
                throw std::invalid_argument("protobuf::to_json: messages nested too deep for the thread's stack through getters whose values cannot be copied");
            }
            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                const size_t base = _stack.size();
                if (_put(list, f, v, AnchorAt{}, o)) {   // the stack-left net above (DESIGN 1227)
                    _run(base);
                } else {
                    _settle();
                }
                return true;
            };
            emit_value_form(a, p, emit);
            ++_anchors.code;   // the value's destructor
        }

        SGCL_NOINLINE bool PbJsonWriter::_copied_inside(const void* p, const ValueOps* ops) {
            // the elements copied by core's plain walk, which runs nothing
            // of the program's, then each given to the array on top with no
            // iterator of std's alive: what the container held when the
            // write began (DESIGN 1564, 1565)
            PlainCopies copies;
            if (!copies.gather(p, ops)) [[unlikely]] {
                return false;   // not every part plain: the container's own iteration
            }
            for (size_t i = 0; i < copies.size(); ++i) {
                _inside(copies.at(i), std::string_view());   // the writer's own copy, at no anchor
            }
            return true;
        }

        auto PbJsonWriter::_leaf_json(const MapperTable& list, const MapperEntry& f, const void* p, const ValueOps* ops) -> json {
            if (!views.empty()) [[unlikely]] {
                if (const MapperAccessor* a = pb_value_form(views, ops, false)) {
                    ViewScope plain(views, ops);   // the form's own value, of its type plainly
                    ++_anchors.code;               // the getter, the program's code
                    json r;
                    emit_value_form(*a, p, [&](const void* v, const ValueOps* o) {
                        r = _whole_value(list, f, v, o);
                        return true;
                    });
                    ++_anchors.code;   // the value's destructor
                    return r;
                }
            }
            return _whole_value(list, f, p, ops);
        }

        auto PbJsonWriter::_whole_value(const MapperTable& list, const MapperEntry& f, const void* p, const ValueOps* ops) -> json {
            for (;;) {
                switch (ops->kind) {
                    case ValueKind::boolean:
                        return json(ops->get_bool(p));
                    case ValueKind::signed_integer:
                        if (ops->size == 8) {
                            return json(string(std::to_string(ops->get_int(p))));
                        }
                        return json(ops->get_int(p));
                    case ValueKind::unsigned_integer:
                        if (ops->size == 8) {
                            return json(string(std::to_string(ops->get_uint(p))));
                        }
                        return json(ops->get_uint(p));
                    case ValueKind::enumeration: {
                        const int64_t v = ops->get_int(p);
                        if (v >= 0 && uint64_t(v) < f.names_count) {
                            return json(string(FieldAccess::name(list, f, size_t(v))));
                        }
                        if (v < 0) [[unlikely]] {
                            return pb_json_enum_number(p, ops, v);
                        }
                        return json(v);
                    }
                    case ValueKind::floating: {
                        const double d = ops->get_double(p);
                        if (std::isnan(d)) {
                            return json(string("NaN"));
                        }
                        if (std::isinf(d)) {
                            return json(string(d > 0 ? "Infinity" : "-Infinity"));
                        }
                        return ops->size == 4 ? json(float(d)) : json(d);
                    }
                    case ValueKind::string:
                    case ValueKind::text:
                        return json(ops->get_text(p));
                    case ValueKind::sequence:
                    case ValueKind::fixed: {
                        std::string raw;
                        ops->for_each(p, &raw, [](void* c, const void* e) {
                            static_cast<std::string*>(c)->push_back(char(*static_cast<const std::byte*>(e)));
                            return true;
                        });
                        return json(base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(raw.data()), raw.size())));
                    }
                    case ValueKind::optional:
                    case ValueKind::pointer:
                        if (!ops->has_value(p)) {
                            return json();
                        }
                        p = ops->value(p);
                        ops = ops->inner();
                        break;
                    default:
                        return json();   // a message is no whole value: _put opens its frame
                }
            }
        }

        bool PbJsonWriter::_is_default(const void* p, const ValueOps* ops) {
            switch (ops->kind) {
                case ValueKind::boolean:
                    return !ops->get_bool(p);
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::enumeration:
                    return ops->get_uint(p) == 0;
                case ValueKind::floating: {
                    const double d = ops->get_double(p);
                    return d == 0 && !std::signbit(d);
                }
                case ValueKind::string:
                case ValueKind::text:
                    return ops->get_text(p).empty();
                default:
                    return ops->is_empty(p);
            }
        }

        // --- from_json's frames (DESIGN 1227) ---

        bool PbJsonReader::message(void* p, const ValueOps* ops, const json& j, uint32_t depth) {
            const size_t base = _stack.size();
            if (!_open_message(p, AnchorAt{}, ops, j, depth)) {
                return false;
            }
            return _stack.size() > base ? _run(base) : _settle();
        }

        auto PbJsonReader::_push(uint8_t kind, uint32_t depth) -> Frame& {
            Frame& fr = _stack.push();
            fr.kind = kind;
            fr.depth = depth;
            fr.next = 0;
            fr.open = false;
            fr.staged = nullptr;
            fr.places = 0;
            fr.given = _given.size();
            fr.acts = _owed;
            _owed = 0;
            return fr;
        }

        bool PbJsonReader::_run(size_t base) {
            while (_stack.size() > base) {
                if (!_step(_stack.top())) {
                    return false;
                }
            }
            return true;
        }

        void PbJsonReader::_act(uint8_t kind, const MapperAccessor* a, void* object, void* value, AnchorAt where) {
            _acts.push_back(Act{a, object, where, value, _held.size(), kind});
            ++_owed;
        }

        void PbJsonReader::_gone() {
            throw std::logic_error(
                "protobuf::from_json: the program's code (a setter, a value form, a text, a describe, a key's text, a sequence of its own) emptied an optional or "
                "switched a variant while its value was read, and the value being read is gone");
        }

        AnchorAt PbJsonReader::_anchor(AnchorAt where, const void* holder, uint8_t kind, const ValueOps* ops, size_t index, const void* place) {
            const size_t k = _anchors.push(where, holder, kind, ops, index, place);
            _acts.push_back(Act{nullptr, nullptr, AnchorAt{}, nullptr, k, AAnchor});
            ++_owed;
            return AnchorAt{k, 0};
        }

        void* PbJsonReader::_hold(tracked_ptr<const void> owner, void* p) {
            _act(AHeld, nullptr, nullptr, nullptr);
            _held.push_back(owner);
            return p;
        }

        bool PbJsonReader::_settle() {
            for (; _owed; --_owed) {
                const Act a = _acts.back();
                _acts.pop_back();
                switch (a.kind) {
                    case ASet: {
                        // the object found again (gone: std::logic_error),
                        // then its setter, the program's code
                        void* object = _again(a.object, a.where);
                        _ran();
                        std::string refused;
                        if (a.a->set_from(a.a->set_fn, object, a.value, &refused) == SetRefused) {
                            --_owed;
                            return _fail(errc::invalid_value, refused.empty() ? std::string("the value was refused") : refused);
                        }
                        break;
                    }
                    case AView:
                        views.pop();
                        break;
                    case AAnchor:
                        _anchors.truncate(a.mark);
                        break;
                    default:
                        while (_held.size() > a.mark) {
                            _held.pop_back();
                        }
                        break;
                }
            }
            return true;
        }

        bool PbJsonReader::_inside_end(bool ok, size_t base) {
            if (!ok) {
                return false;
            }
            return _stack.size() > base ? _run(base) : _settle();
        }

        bool PbJsonReader::_stack_left() {
            if (sgcl::detail::stack_low()) {
                return _fail(errc::depth_limit, "messages nested too deep for the stack left");
            }
            return true;
        }

        bool PbJsonReader::_flat(const ValueOps* ops) noexcept {
            for (;;) {
                switch (ops->kind) {
                    case ValueKind::record:
                    case ValueKind::variant:
                        return false;
                    case ValueKind::sequence:
                    case ValueKind::set:
                    case ValueKind::fixed:
                        if (ops->bytes) {
                            return true;
                        }
                        ops = ops->inner();
                        break;
                    case ValueKind::optional:
                    case ValueKind::pointer:
                    case ValueKind::map:
                        ops = ops->inner();
                        break;
                    default:
                        return true;
                }
            }
        }

        bool PbJsonReader::_open_message(void* p, AnchorAt where, const ValueOps* ops, const json& j, uint32_t depth) {
            if (depth > 100) {
                return _fail(errc::depth_limit, "messages nested deeper than 100");
            }
            if (ops->per_object) [[unlikely]] {
                _ran();   // its describe, the program's code
            }
            const MapperTable* t = record_table(p, ops, views, _frames, depth);
            p = _again(p, where);
            if (!t) {
                return _fail(errc::unsupported_value, no_view_message(ops));
            }
            if (t->value_form && t->value_form->set && (!t->count || !j.is_object() || value_form_takes_json(*t))) {
                // the value of a view's unnamed entry, read by the frame's first step
                Frame& fr = _push(KForm, depth);
                fr.p = p;
                fr.at = where;
                fr.ops = ops;
                fr.list = t;
                fr.src = &j;
                return true;
            }
            if (!j.is_object()) {
                return _fail(errc::type_mismatch, "expected an object");
            }
            const slice<const json::member> members = j.members();
            Frame& fr = _push(KMessage, depth);
            fr.p = p;
            fr.at = where;
            fr.ops = ops;
            fr.list = t;
            fr.members = members.data();
            fr.count = members.size();
            // the fields given: one given twice, by its JSON name and its
            // own ("fooBar" and "foo_bar") or two alternatives of a
            // oneof, is refused, as protobuf's parser refuses it
            _given.resize(fr.given + t->size(), 0);
            return true;
        }

        bool PbJsonReader::_step(Frame& fr) {
            switch (fr.kind) {
                case KForm: {
                    if (fr.next == 0) {
                        fr.next = 1;
                        if (views.push(fr.ops, nullptr)) {
                            _act(AView, nullptr, nullptr, nullptr);
                        }
                        static const MapperEntry none{};
                        const MapperTable& t = *fr.list;
                        const MapperAccessor& a = *t.value_form;
                        const json& j = *fr.src;
                        const uint32_t depth = fr.depth;
                        const bool flat = _flat(a.value_ops);
                        if (!flat && a.make && a.set_from) {
                            tracked_ptr<void> made = a.make();
                            void* v = _hold(made, made.get());
                            _act(ASet, &a, fr.p, v, fr.at);
                            const size_t base = _stack.size();
                            if (!_value(t, none, v, AnchorAt{}, a.value_ops, j, depth)) {
                                return false;
                            }
                            if (_stack.size() > base) {
                                return true;   // the value's frames settle the setter
                            }
                            if (!_settle()) {
                                return false;
                            }
                        } else {
                            if (!flat && !_stack_left()) {
                                return false;
                            }
                            const size_t owed = _owed;
                            _owed = 0;
                            std::string refused;
                            void* object = _again(fr.p, fr.at);
                            auto fill = [&](void* v, const ValueOps* o) -> bool {
                                const size_t base = _stack.size();
                                const bool ok = _inside_end(_value(t, none, v, AnchorAt{}, o, j, depth), base);   // the stack-left net above (DESIGN 1227)
                                // core calls the setter on the object next: found
                                // again after the value's own code (DESIGN 1515,
                                // round 1)
                                _stays(object, fr.at);
                                return ok;
                            };
                            // the setter's call, the program's code, around
                            // the value read inside it (DESIGN 1515)
                            _ran();
                            const int s = fill_value_form(a, object, fill, refused);
                            _ran();
                            _owed = owed;
                            if (s == SetRefused) {
                                return _fail(errc::invalid_value, refused.empty() ? std::string("the value was refused") : refused);
                            }
                            if (s != SetDone || !_settle()) {
                                return false;
                            }
                        }
                    }
                    return _finish();
                }
                case KMessage: {
                    if (fr.open) {
                        path.pop_back();   // the member read to its end
                        fr.open = false;
                    }
                    const MapperTable& fields = *fr.list;
                    while (fr.next < fr.count) {
                        const json::member& m = fr.members[fr.next++];
                        const std::string_view key = m.key.as_string_view();
                        const MapperEntry* field = nullptr;
                        int alternative = -1;
                        for (const MapperEntry& f : fields) {
                            if ((!f.number && !f.numbers_count) || (f.flags & NoSet)) {
                                continue;
                            }
                            if (f.numbers_count) {
                                for (uint32_t a = 0; a < f.names_count; ++a) {
                                    std::string_view n = FieldAccess::name(fields, f, a);
                                    if (key == n || key == pb_json_name(n)) {
                                        field = &f;
                                        alternative = int(a);
                                    }
                                }
                            } else if (key == f.name || key == pb_json_name(f.name)) {
                                field = &f;
                            }
                            if (field) {
                                break;
                            }
                        }
                        path.push_back(std::string(key));
                        if (!field) {
                            return _fail(errc::unknown_field, "unknown field");
                        }
                        const size_t at = size_t(field - fields.begin());
                        if (_given[fr.given + at]) {
                            return _fail(errc::duplicate_key, field->numbers_count ? "a second field of one oneof" : "a field given twice, by its JSON name and its own");
                        }
                        _given[fr.given + at] = 1;
                        if (m.value.is_null()) {
                            path.pop_back();
                            continue;   // the default
                        }
                        const size_t base = _stack.size();
                        void* p = _again(fr.p, fr.at);   // found again after the program's code (DESIGN 1515)
                        if (field->flags & (SetsThrough | Viewed)) [[unlikely]] {
                            if (!_entry(fields, *field, p, fr.at, alternative, m.value, fr.depth)) {
                                return false;
                            }
                        } else if (!_member(fields, *field, field->at(p), anchored_member(fr.at, field->offset), field->ops, alternative, m.value, fr.depth)) {
                            return false;
                        }
                        if (_stack.size() > base) {
                            fr.open = true;
                            return true;
                        }
                        if (!_settle()) {
                            return false;
                        }
                        path.pop_back();
                    }
                    return _finish();
                }
                case KElements: {
                    if (fr.open) {
                        path.pop_back();
                        fr.open = false;
                    }
                    const ValueOps* in = fr.ops->inner();
                    while (fr.next < fr.count) {
                        const size_t i = fr.next++;
                        void* e;
                        if (fr.staged) {
                            e = static_cast<char*>(fr.staged) + i * fr.ops->stage_stride;
                        } else if (void* c = _again(fr.p, fr.at); i < fr.ops->count(c)) {
                            // a vector's, a deque's element (a pointer, whose
                            // object _value holds) by its index, the container
                            // found again and the count read again: one a
                            // setter removed is not read
                            const ValueOps* eo = nullptr;
                            e = const_cast<void*>(fr.ops->element_of(c, i, &eo));
                        } else {
                            fr.next = fr.count;
                            break;
                        }
                        path.push_back(std::to_string(i));
                        const size_t base = _stack.size();
                        if (!_value(*fr.list, *fr.f, e, AnchorAt{}, in, (*fr.src)[i], fr.depth)) {
                            return false;
                        }
                        if (_stack.size() > base) {
                            fr.open = true;
                            return true;
                        }
                        if (!_settle()) {
                            return false;
                        }
                        path.pop_back();
                    }
                    return _finish();
                }
                case KFixed:
                    while (fr.next < fr.count) {
                        const size_t i = fr.next++;
                        const ValueOps* e = nullptr;
                        void* c = _again(fr.p, fr.at);   // the fixed array found again, its element at its offset
                        void* x = fr.ops->element(c, i, &e);
                        const size_t base = _stack.size();
                        if (!_value(*fr.list, *fr.f, x, anchored_member(fr.at, static_cast<char*>(x) - static_cast<char*>(c)), e, (*fr.src)[i], fr.depth)) {
                            return false;
                        }
                        if (_stack.size() > base) {
                            return true;
                        }
                        if (!_settle()) {
                            return false;
                        }
                    }
                    return _finish();
                default: {
                    const ValueOps* in = fr.ops->inner();
                    const size_t end = fr.places;   // the values to read: those before the first key refused
                    while (fr.next < end) {
                        const size_t i = fr.next++;
                        void* v = static_cast<char*>(fr.staged) + i * fr.ops->stage_stride;
                        const size_t base = _stack.size();
                        if (!_value(*fr.list, *fr.f, v, AnchorAt{}, in, fr.members[i].value, fr.depth)) {
                            return false;
                        }
                        if (_stack.size() > base) {
                            return true;
                        }
                        if (!_settle()) {
                            return false;
                        }
                    }
                    return _finish();
                }
            }
        }

        SGCL_NOINLINE void PbJsonReader::_take(const ValueOps* ops, void* c, AnchorAt where, void* staged, size_t n) {
            if (!ops->take_checked) {
                ops->take(c, staged, n);   // the library's or std's container: its adds run none of the program's code but an element's comparison or hash (core's limit)
                return;
            }
            // a program's own container: its clear, each add, a container
            // built apart (its default constructor, its adds, its assignment
            // and the built one's destructor) its code; the container found
            // where core holds it after each, before core touches it again
            struct Look {
                PbJsonReader* r;
                void* p;
                AnchorAt where;
            } look{this, c, where};
            (void)ops->take_checked(c, staged, n, &look, [](void* x) {
                auto* l = static_cast<Look*>(x);
                l->r->_ran();
                l->r->_stays(l->p, l->where);   // gone: std::logic_error
                return true;
            });
        }

        bool PbJsonReader::_finish() {
            Frame& fr = _stack.top();
            bool ok = true;
            switch (fr.kind) {
                case KMessage:
                    _given.resize(fr.given);
                    break;
                case KElements:
                    if (fr.staged) {
                        _take(fr.ops, _again(fr.p, fr.at), fr.at, fr.staged, fr.count);   // the elements moved in at once, into the container found again
                    }
                    break;
                case KEntries:
                    if (fr.places < fr.count) {
                        ok = _fail(errc::type_mismatch, "a map's key its type does not read");
                    } else {
                        struct Ctx {
                            const json::member* members;
                            size_t count;
                            size_t next = 0;
                            PbJsonReader* r = nullptr;
                            void* map = nullptr;       // where core holds it
                            AnchorAt where{};
                            bool code = false;         // the keys' from_text, a program's own map
                            bool own = true;           // a map of the library's or std's (own_iteration)
                        } ctx{fr.members, fr.count};
                        void* map = _again(fr.p, fr.at);
                        ctx.r = this;
                        ctx.map = map;
                        ctx.where = fr.at;
                        ctx.code = !pb_json_key_runs_no_code(fr.ops->key()) || _anchors.program_container(fr.ops);
                        ctx.own = fr.ops->own_iteration;
                        _ran();   // the keys' from_text, the program's code (pitfall 35)
                        // core makes each key after this callback gives its
                        // text and puts it into a map of its own, assigned to
                        // the map after the last call: the map found again at
                        // each call after the first, the last included (DESIGN
                        // 1515, round 1)
                        const EntryStatus s = fr.ops->take_entries(map, &ctx, [](void* c, std::string_view& key) {
                            auto* x = static_cast<Ctx*>(c);
                            if ((x->next || !x->own) && x->code) [[unlikely]] {   // before the first: a program's own map's default constructor (DESIGN 1564)
                                x->r->_ran();
                                x->r->_stays(x->map, x->where);
                            }
                            if (x->next >= x->count) {
                                return false;
                            }
                            key = x->members[x->next++].key.as_string_view();
                            return true;
                        }, fr.staged);
                        if (s == EntryStatus::bad_key) {
                            ok = _fail(errc::type_mismatch, "a map's key its type does not read");
                        }
                    }
                    break;
                default:
                    break;
            }
            const size_t acts = fr.acts;
            _stack.pop();
            if (!ok) {
                return false;
            }
            _owed += acts;
            return _settle();
        }

        size_t PbJsonReader::_first_bad_key(void* p, const ValueOps* ops, const json::member* members, size_t count) {
            const ValueOps* kops = ops->key();
            switch (kops->kind) {
                case ValueKind::string:
                    return count;
                case ValueKind::boolean:
                    for (size_t i = 0; i < count; ++i) {
                        const std::string_view t = members[i].key.as_string_view();
                        if (t != "true" && t != "false") {
                            return i;
                        }
                    }
                    return count;
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer: {
                    // the text whole, no '+', within the type's range: as
                    // read_entries reads it (from_chars into the key's type)
                    const bool is_signed = kops->kind == ValueKind::signed_integer;
                    const unsigned bits = 8 * kops->size;
                    for (size_t i = 0; i < count; ++i) {
                        const std::string_view t = members[i].key.as_string_view();
                        if (t.empty() || t[0] == '+') {
                            return i;
                        }
                        if (is_signed) {
                            int64_t v = 0;
                            auto r = std::from_chars(t.data(), t.data() + t.size(), v);
                            if (r.ec != std::errc() || r.ptr != t.data() + t.size()) {
                                return i;
                            }
                            if (bits < 64 && (v < -(int64_t(1) << (bits - 1)) || v > (int64_t(1) << (bits - 1)) - 1)) {
                                return i;
                            }
                        } else {
                            uint64_t v = 0;
                            auto r = std::from_chars(t.data(), t.data() + t.size(), v);
                            if (r.ec != std::errc() || r.ptr != t.data() + t.size()) {
                                return i;
                            }
                            if (bits < 64 && v > (uint64_t(1) << bits) - 1) {
                                return i;
                            }
                        }
                    }
                    return count;
                }
                default: {
                    // a key type of its own text: asked of read_entries a key
                    // at a time, its reading of the value refused at once, so
                    // that the map is not changed
                    struct Probe {
                        const json::member* m;
                        bool given = false;
                    };
                    for (size_t i = 0; i < count; ++i) {
                        Probe probe{&members[i]};
                        const EntryStatus s = ops->read_entries(p, &probe, [](void* c, std::string_view& key) {
                            auto* x = static_cast<Probe*>(c);
                            if (x->given) {
                                return false;
                            }
                            x->given = true;
                            key = x->m->key.as_string_view();
                            return true;
                        }, [](void*, void*) { return false; });
                        if (s == EntryStatus::bad_key) {
                            return i;
                        }
                    }
                    return count;
                }
            }
        }

        bool PbJsonReader::_member(const MapperTable& list, const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, int alternative, const json& j, uint32_t depth) {
            if (alternative >= 0) {
                void* x = ops->emplace(p);
                const ValueOps* alt = nullptr;
                void* a = ops->inner()->emplace_alternative(x, size_t(alternative), &alt);
                // the field's value and the alternative their own anchors
                // where the alternative may run the program's code: one that
                // holds a message, or a flat one whose filling is the
                // program's (DESIGN 1515; round 4)
                const AnchorAt at = _flat(alt) && !alt->calls_program ? AnchorAt{} : _anchor(_anchor(where, p, Anchors::Optional, ops, 0, x), x, Anchors::Alternative, ops->inner(), size_t(alternative), a);
                return _value(list, f, a, at, alt, j, depth);
            }
            // a field's own repetition or map, which a value inside another
            // has not (_value). A mapper's value form stands over what a
            // field's container holds, never over the container (core's
            // mapper refuses it where it is made)
            switch (ops->kind) {
                case ValueKind::sequence:
                case ValueKind::set:
                case ValueKind::fixed:
                    if (!ops->bytes) {
                        return _elements(list, f, p, where, ops, j, depth);
                    }
                    break;
                case ValueKind::map:
                    return _entries(list, f, p, where, ops, j, depth);
                default:
                    break;
            }
            return _value(list, f, p, where, ops, j, depth);
        }

        SGCL_NOINLINE bool PbJsonReader::_entry(const MapperTable& list, const MapperEntry& f, void* object, AnchorAt where, int alternative, const json& j, uint32_t depth) {
            if (f.flags & Viewed) {
                const MapperAccessor& a = list.accessors[f.accessor - 1];
                if (views.push(a.view_of, a.view)) {
                    _act(AView, nullptr, nullptr, nullptr);
                }
            }
            if (!(f.flags & SetsThrough)) {
                return _member(list, f, f.at(object), anchored_member(where, f.offset), f.ops, alternative, j, depth);
            }
            const MapperAccessor& a = list.accessors[f.accessor - 1];
            if (a.set_place) {
                void* v = const_cast<void*>(a.set_place(a.set_fn, object));
                return _member(list, f, v, anchored_member(where, static_cast<char*>(v) - static_cast<char*>(object)), a.value_ops, alternative, j, depth);
            }
            const bool flat = _flat(a.value_ops);
            if (!flat && a.make && a.set_from) {
                tracked_ptr<void> made = a.make();
                void* v = _hold(made, made.get());
                _act(ASet, &a, object, v, where);
                return _member(list, f, v, AnchorAt{}, a.value_ops, alternative, j, depth);
            }
            if (!flat && !_stack_left()) {
                return false;
            }
            const size_t owed = _owed;
            _owed = 0;
            auto fill = [&](void* v, const ValueOps* o) -> bool {
                const size_t base = _stack.size();
                const bool ok = _inside_end(_member(list, f, v, AnchorAt{}, o, alternative, j, depth), base);
                // core calls the setter on the object next: found again
                // after the value's own code (DESIGN 1515, round 1)
                _stays(object, where);
                return ok;
            };
            std::string refused;
            // the setter's call, the program's code, around the value read
            // inside it (DESIGN 1515)
            _ran();
            const int s = fill_entry(list, f, object, fill, refused);
            _ran();
            _owed = owed;
            if (s == SetRefused) {
                return _fail(errc::invalid_value, refused.empty() ? std::string("the value was refused") : refused);
            }
            return s == SetDone;
        }

        auto PbJsonReader::path_text() const -> std::string {
            std::string s;
            for (const auto& x : path) {
                s += '/';
                s += x;
            }
            return s;
        }

        bool PbJsonReader::_fail(errc code, std::string words) {
            if (!failure) {
                failure = error(code, 0, string(words));
                ErrorAccess::without_place(*failure);
            }
            return false;
        }

        bool PbJsonReader::_integer(const json& j, bool is_signed, int64_t& i, uint64_t& u) {
            optional<int64_t> si;
            optional<uint64_t> ui;
            if (j.is_number()) {
                si = encoding::detail::number_int(j);
                ui = encoding::detail::number_uint(j);
            } else if (j.is_string()) {
                auto n = json::parse(j.as_string());
                if (n && n->is_number()) {
                    si = encoding::detail::number_int(*n);
                    ui = encoding::detail::number_uint(*n);
                }
            }
            if (is_signed ? !si : !ui) {
                return _fail(errc::type_mismatch, "expected an integer");
            }
            if (si) {
                i = *si;
            }
            if (ui) {
                u = *ui;
            }
            return true;
        }
        bool PbJsonReader::_one_at_a_time(const MapperTable& list, const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, const json& j, uint32_t depth,
                                          bool code) {
            if (!_stack_left()) {
                return false;
            }
            struct One {
                PbJsonReader* r;
                const MapperTable* list;
                const MapperEntry* f;
                const ValueOps* in;
                const json* array;
                size_t base;
                uint32_t depth;
                size_t next = 0;
                void* p = nullptr;       // the container, where core holds it
                AnchorAt where{};
                bool code = false;       // a program's own container: its adding the program's code
            } one{this, &list, &f, ops->inner(), &j, _stack.size(), depth};
            one.p = p;
            one.where = where;
            one.code = code;
            // what the field owes held aside: each element settles its own
            const size_t owed = _owed;
            _owed = 0;
            const bool ok = ops->read_elements(p, &one, [](void* c) {
                auto* x = static_cast<One*>(c);
                if (x->code) [[unlikely]] {
                    // the program's own container's code before this call
                    // (its clear, the add of the element before): its place
                    // tested again before core touches it (DESIGN 1568)
                    x->r->_ran();
                    x->r->_stays(x->p, x->where);
                }
                return x->next < x->array->size();
            }, [](void* c, void* e) {
                auto* x = static_cast<One*>(c);
                x->r->path.push_back(std::to_string(x->next));
                // its frames run here to their end (the stack-left net above, DESIGN 1502)
                const bool read = x->r->_inside_end(x->r->_value(*x->list, *x->f, e, AnchorAt{}, x->in, (*x->array)[x->next], x->depth), x->base);
                ++x->next;
                if (read) {
                    x->r->path.pop_back();
                }
                // core adds the element to the container next: the container
                // found again after the element's code (DESIGN 1515, round 1)
                x->r->_stays(x->p, x->where);
                return read;
            }, one.code ? +[](void* c) {
                // core's test after the program's code no more() follows (its
                // container built apart or gathered; DESIGN 1568)
                auto* x = static_cast<One*>(c);
                x->r->_ran();
                x->r->_stays(x->p, x->where);
                return true;
            } : nullptr);
            _owed = owed;
            return ok;
        }

        // An optional (or a pointer) whose value holds no message and still
        // runs the program's code inside core's filling of it (a container of the
        // program's own, bytes among them: its clear and its adding; a text
        // type's from_text; a map of a key of the program's): its value
        // anchored while it is read, as one that opens frames is, so that the
        // filling finds it gone when that code emptied it, and let go of when
        // it is read (a flat value owes no act, and its callers settle none).
        // Every level of optionals under it so too; the object a pointer leads
        // to is held by this frame while the value is read, so that the
        // program's code that lets go of the pointer leaves nothing the walk
        // writes into to the collector: a raw place keeps nothing alive (RULES
        // 3.5; DESIGN 1515, round 4; 1558, review O7). The innermost
        // pointer's object alone: the place lies in it
        SGCL_NOINLINE bool PbJsonReader::_flat_in_optional(const MapperTable& list, const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, const json& j,
                                                           uint32_t depth) {
            const size_t mark = _anchors.size();
            tracked_ptr<const void> pointed;
            // the optional and pointer levels of one value, bounded by its
            // C++ type's nesting; the value read once, opening no frame
            while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                void* place = p;
                p = ops->emplace(p);
                if (ops->kind == ValueKind::pointer) {
                    pointed = ops->pointer_of(place);
                    where = AnchorAt{};
                } else {
                    where = AnchorAt{_anchors.push(where, place, Anchors::Optional, ops, 0, p), 0};
                }
                ops = ops->inner();
            }
// rules-lint: ok one level: _flat_in_optional unwraps every optional and pointer of the value and calls _value with what is neither, which never calls it back; the input chooses no depth
            const bool ok = _value(list, f, p, where, ops, j, depth);
            _anchors.truncate(mark);
            return ok;
        }

        SGCL_NOINLINE bool PbJsonReader::_floating_text(void* p, const ValueOps* ops, const json& j) {
            const string s = j.as_string();   // a string: the caller asked
            const std::string_view t = s.as_string_view();
            if (t == "NaN") {
                ops->set_double(p, std::numeric_limits<double>::quiet_NaN());
            } else if (t == "Infinity") {
                ops->set_double(p, std::numeric_limits<double>::infinity());
            } else if (t == "-Infinity") {
                ops->set_double(p, -std::numeric_limits<double>::infinity());
            } else {
                auto n = json::parse(s);
                if (!n || !n->is_number()) {
                    return _fail(errc::type_mismatch, "expected a number");
                }
                if (!_fits_float(ops, n->as_double(0))) {
                    return _fail(errc::out_of_range, "a number past a float's range");
                }
                ops->set_double(p, n->as_double(0));
            }
            return true;
        }

        SGCL_NOINLINE bool PbJsonReader::_base64_bytes(void* p, AnchorAt where, const ValueOps* ops, const json& j) {
            if (!j.is_string()) {
                return _fail(errc::type_mismatch, "expected bytes in base64");
            }
            auto s = j.as_string();
            // either alphabet, the padding optional
            std::string t(s.as_string_view());
            for (char& c : t) {
                c = c == '-' ? '+' : c == '_' ? '/' : c;
            }
            while (!t.empty() && t.back() == '=') {
                t.pop_back();
            }
            auto raw = base64::raw_standard.decode(t);   // read where it lies (string_view, DESIGN 970)
            if (!raw) {
                return _fail(errc::invalid_character, "bytes that are no base64");
            }
            // a program's own sequence of bytes: its clear and
            // its push_back the program's code, the counter
            // raised around core's call and the container found
            // again in each call of core's more (DESIGN 1515,
            // round 2)
            struct Ctx {
                const vector<byte>* raw;
                size_t next = 0;
                PbJsonReader* r = nullptr;
                void* p = nullptr;       // the container, where core holds it
                AnchorAt where{};
                bool code = false;
            } ctx{&*raw};
            if (ops->kind == ValueKind::fixed) {
                if (raw->size() != ops->fixed_count) {
                    return _fail(errc::type_mismatch, "bytes of another length than the field's");
                }
                for (size_t i = 0; i < raw->size(); ++i) {
                    const ValueOps* e = nullptr;
                    *static_cast<std::byte*>(ops->element(p, i, &e)) = (*raw)[i];
                }
                return true;
            }
            ctx.r = this;
            ctx.p = p;
            ctx.where = where;
            ctx.code = _anchors.program_container(ops);
            if (ctx.code) [[unlikely]] {
                _ran();
            }
            const bool ok = ops->read_elements(p, &ctx, [](void* c) {
                auto* x = static_cast<Ctx*>(c);
                if (x->code) [[unlikely]] {
                    // the program's own sequence's clear before
                    // the first call, its push_back of the byte
                    // before at every other
                    x->r->_ran();
                    x->r->_stays(x->p, x->where);
                }
                return x->next < x->raw->size();
            }, [](void* c, void* e) {
                auto* x = static_cast<Ctx*>(c);
                *static_cast<std::byte*>(e) = (*x->raw)[x->next++];
                return true;
            }, ctx.code ? +[](void* c) {
                // core's test after the program's code no more() follows (its
                // container built apart or gathered; DESIGN 1568)
                auto* x = static_cast<Ctx*>(c);
                x->r->_ran();
                x->r->_stays(x->p, x->where);
                return true;
            } : nullptr);
            if (ctx.code) [[unlikely]] {
                _ran();
            }
            return ok;
        }

        SGCL_NOINLINE bool PbJsonReader::_elements(const MapperTable& list, const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, const json& j, uint32_t depth) {
            if (!j.is_array()) {
                return _fail(errc::type_mismatch, "expected an array");
            }
            // a program's own container: its count and its
            // filling the program's code, the counter raised
            // before them and after (pitfall 35)
            const bool code = _anchors.program_container(ops);
            struct Raise {
                PbJsonReader* r;
                bool code;
                ~Raise() {
                    if (code) {
                        r->_ran();
                    }
                }
            } raise{this, code};
            if (code) [[unlikely]] {
                _ran();
            }
            struct Ctx {
                PbJsonReader* r;
                const MapperTable* list;
                const MapperEntry* f;
                const ValueOps* in;
                const json* array;
                uint32_t depth;
                size_t next = 0;
                void* p = nullptr;       // the container, where core holds it
                AnchorAt where{};
                bool code = false;       // a program's own container: its adding the program's code
            } ctx{this, &list, &f, ops->inner(), &j, depth};
            ctx.p = p;
            ctx.where = where;
            ctx.code = code;
            if (ops->kind == ValueKind::fixed) {
                if (j.size() != ops->fixed_count) {
                    return _fail(errc::type_mismatch, "an array of another length than the field's");
                }
                if (!_flat(ops)) {
                    // elements that may hold messages: a frame
                    Frame& fr = _push(KFixed, depth);
                    fr.p = p;
                    fr.at = where;
                    fr.ops = ops;
                    fr.list = &list;
                    fr.f = &f;
                    fr.src = &j;
                    fr.count = j.size();
                    return true;
                }
                for (size_t i = 0; i < j.size(); ++i) {
                    const ValueOps* e = nullptr;
                    p = _again(p, where);   // an element's text, the program's code, may have run
                    void* x = ops->element(p, i, &e);
                    // an element of the array, at its offset from where the array lies (a program's own
                    // container among them, which may empty what holds the array: round 4)
                    // (one level: a container inside the array is refused by _value)
                    if (!_value(list, f, x, anchored_member(where, static_cast<char*>(x) - static_cast<char*>(p)), e, j[i], depth)) {
                        return false;
                    }
                }
                return true;
            }
            if (!_flat(ops->inner())) {
                // elements that may hold messages: a list's, and a
                // vector's or a deque's of messages by value, one at
                // a time as read_elements adds them, each read in
                // read_elements' own element, never inside the
                // container, by calls (DESIGN 1502, round 1): a
                // setter that grows or shortens the container moves
                // no element being read. Pointers to messages: the
                // objects made first and filled by a frame, never
                // inside the container's own call, a vector's or a
                // deque's slots each found by its index when it is
                // read, the count read again (a setter that
                // shortens the container ends the array there); no
                // place of an element kept across the program's
                // setters
                const size_t n = j.size();
                if (ops->in_place && (!ops->element_of || ops->inner()->kind != ValueKind::pointer || code)) {
                    return _one_at_a_time(list, f, p, where, ops, j, depth, code);
                }
                void* staged = nullptr;
                if (ops->in_place) {
                    struct Count {
                        size_t left;
                    } count{n};
                    (void)ops->read_elements(p, &count, [](void* c) { return static_cast<Count*>(c)->left > 0; }, [](void* c, void*) {
                        --static_cast<Count*>(c)->left;
                        return true;
                    }, nullptr /* in place, pointers and never a program's own container (!code, the branch above): core's clear and void adds run none of the program's code; DESIGN 1568 */);
                } else {
                    tracked_ptr<const void> owner;
                    void* block = ops->stage(n, owner);
                    staged = _hold(owner, block);
                }
                Frame& fr = _push(KElements, depth);
                fr.p = p;
                fr.at = where;
                fr.ops = ops;
                fr.list = &list;
                fr.f = &f;
                fr.src = &j;
                fr.count = n;
                fr.staged = staged;
                return true;
            }
            return ops->read_elements(p, &ctx, [](void* c) {
                auto* x = static_cast<Ctx*>(c);
                if (x->code) [[unlikely]] {
                    // the program's own container's code before this call
                    // (its clear, the add of the element before): its place
                    // tested again before core touches it (DESIGN 1568)
                    x->r->_ran();
                    x->r->_stays(x->p, x->where);
                }
                return x->next < x->array->size();
            }, [](void* c, void* e) {
                auto* x = static_cast<Ctx*>(c);
                x->r->path.push_back(std::to_string(x->next));
                const bool ok = x->r->_value(*x->list, *x->f, e, AnchorAt{}, x->in, (*x->array)[x->next], x->depth);
                ++x->next;
                if (ok) {
                    x->r->path.pop_back();
                }
                // core adds the element next: the container found
                // again after its code (a text type's from_text;
                // DESIGN 1515, round 1)
                x->r->_stays(x->p, x->where);
                return ok;
            }, ctx.code ? +[](void* c) {
                // core's test after the program's code no more() follows (its
                // container built apart or gathered; DESIGN 1568)
                auto* x = static_cast<Ctx*>(c);
                x->r->_ran();
                x->r->_stays(x->p, x->where);
                return true;
            } : nullptr);
        }

        SGCL_NOINLINE bool PbJsonReader::_entries(const MapperTable& list, const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, const json& j, uint32_t depth) {
            if (!j.is_object()) {
                return _fail(errc::type_mismatch, "expected an object");
            }
            // the keys' from_text but a string's, an integer's, a
            // boolean's, a program's own map's filling: the
            // program's code, the counter raised before them and
            // after (pitfall 35)
            const bool code = !pb_json_key_runs_no_code(ops->key()) || _anchors.program_container(ops);
            struct Raise {
                PbJsonReader* r;
                bool code;
                ~Raise() {
                    if (code) {
                        r->_ran();
                    }
                }
            } raise{this, code};
            if (code) [[unlikely]] {
                _ran();
            }
            if (!_flat(ops->inner())) {
                // values that may hold messages: made apart, filled
                // by a frame, moved in under their keys at its end
                // (read_entries leaves the map as it was on a
                // failure, and so does this); a key the key type
                // does not read found first, refused after the
                // values before it, as read_entries refuses it
                const slice<const json::member> members = j.members();
                const size_t bad = _first_bad_key(p, ops, members.data(), members.size());
                if (code) [[unlikely]] {
                    _ran();
                    p = _again(p, where);   // the map found again after its keys' texts
                }
                tracked_ptr<const void> owner;
                void* block = ops->stage(members.size(), owner);
                void* staged = _hold(owner, block);
                Frame& fr = _push(KEntries, depth);
                fr.p = p;
                fr.at = where;
                fr.ops = ops;
                fr.list = &list;
                fr.f = &f;
                fr.members = members.data();
                fr.count = members.size();
                fr.staged = staged;
                fr.places = bad;
                return true;
            }
            struct Ctx {
                PbJsonReader* r;
                const MapperTable* list;
                const MapperEntry* f;
                const ValueOps* in;
                slice<const json::member> members;
                uint32_t depth;
                size_t next = 0;
                void* p = nullptr;       // the map, where core holds it
                AnchorAt where{};
                bool code = false;       // the keys' from_text, a program's own map
                bool own = true;         // a map of the library's or std's (own_iteration)
            } ctx{this, &list, &f, ops->inner(), j.members(), depth};
            ctx.p = p;
            ctx.where = where;
            ctx.code = code;
            ctx.own = ops->own_iteration;
            // core makes each key (its from_text) after this
            // callback gives its text, reads its value and puts
            // the entry into a map of its own, assigned to the map
            // after the last call: the map found again at the end
            // of each value's reading and, where the keys or the
            // map run the program's code, at each call after the
            // first, the last included (DESIGN 1515, round 1)
            const EntryStatus st = ops->read_entries(p, &ctx, [](void* c, std::string_view& key) {
                auto* x = static_cast<Ctx*>(c);
                if ((x->next || !x->own) && x->code) [[unlikely]] {   // before the first: a program's own map's default constructor (DESIGN 1564)
                    x->r->_ran();   // the entry before put: a program's key compared or hashed, a program's map
                    x->r->_stays(x->p, x->where);
                }
                if (x->next >= x->members.size()) {
                    return false;
                }
                key = x->members[x->next].key.as_string_view();
                return true;
            }, [](void* c, void* v) {
                auto* x = static_cast<Ctx*>(c);
                if (x->code) [[unlikely]] {
                    x->r->_ran();   // the key made from its text
                }
                const auto& m = x->members[x->next++];
                const bool ok = x->r->_value(*x->list, *x->f, v, AnchorAt{}, x->in, m.value, x->depth);
                x->r->_stays(x->p, x->where);   // core puts the entry next
                return ok;
            });
            if (st == EntryStatus::bad_key) {
                return _fail(errc::type_mismatch, "a map's key its type does not read");
            }
            return st == EntryStatus::done;
        }

        // The value form read inside its setter's call (as decode's
        // _value_form, DESIGN 1565): the view out of force over the form's own
        // value for that call alone, so that the elements of a container
        // read one after another each meet the form; a value that may hold
        // messages read there by frames run to their end, under the net of
        // the stack left (DESIGN 1227)
        SGCL_NOINLINE bool PbJsonReader::_value_form(const MapperTable& list, const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, const MapperAccessor& a,
                                                     const json& j, uint32_t depth) {
            ViewScope plain(views, ops);
            if (!_flat(a.value_ops) && !_stack_left()) {
                return false;
            }
            const size_t owed = _owed;
            _owed = 0;
            std::string refused;
            auto fill = [&](void* v, const ValueOps* o) -> bool {
                const size_t base = _stack.size();
                const bool ok = _inside_end(_value(list, f, v, AnchorAt{}, o, j, depth), base);
                // core calls the setter on p next: found again after the
                // value's own code (a text type's from_text)
                _stays(p, where);
                return ok;
            };
            // the setter's call, the program's code, around the value read
            // inside it: the counter raised before and after (DESIGN 1515)
            _ran();
            const int s = fill_value_form(a, p, fill, refused);
            _ran();
            _owed = owed;
            if (s == SetRefused) {
                return _fail(errc::invalid_value, refused.empty() ? std::string("the value was refused") : refused);
            }
            return s == SetDone;
        }

        bool PbJsonReader::_value(const MapperTable& list, const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, const json& j, uint32_t depth) {
            for (;;) {
                if (!views.empty() && ops->kind != ValueKind::record) [[unlikely]] {
                    // a view's value form: a record's at _open_message
                    if (const MapperAccessor* a = pb_value_form(views, ops, true)) {
                        return _value_form(list, f, p, where, ops, *a, j, depth);
                    }
                }
                switch (ops->kind) {
                    case ValueKind::boolean:
                        if (j.type() != json::kind::boolean) {
                            return _fail(errc::type_mismatch, "expected a boolean");
                        }
                        ops->set_bool(p, *encoding::detail::boolean_of(j));
                        return true;
                    case ValueKind::signed_integer: {
                        int64_t i = 0;
                        uint64_t u = 0;
                        if (!_integer(j, true, i, u)) {
                            return false;
                        }
                        if (!ops->set_int(p, i)) {
                            return _fail(errc::out_of_range, "a value out of the field's range");
                        }
                        return true;
                    }
                    case ValueKind::unsigned_integer: {
                        int64_t i = 0;
                        uint64_t u = 0;
                        if (!_integer(j, false, i, u)) {
                            return false;
                        }
                        if (!ops->set_uint(p, u)) {
                            return _fail(errc::out_of_range, "a value out of the field's range");
                        }
                        return true;
                    }
                    case ValueKind::enumeration: {
                        if (auto s = encoding::detail::string_of(j)) {
                            const size_t i = FieldAccess::index_of(list, f, s->as_string_view());
                            if (i >= f.names_count) {
                                return _fail(errc::type_mismatch, "an enum's name the field has not");
                            }
                            ops->set_int(p, int64_t(i));
                            return true;
                        }
                        auto i = encoding::detail::number_int(j);
                        if (!i || !ops->set_int(p, *i)) {
                            // an unsigned type's value past INT64_MAX (to_json
                            // writes it as the unsigned number it is)
                            auto u = encoding::detail::number_uint(j);
                            if (!u || !ops->set_uint(p, *u)) {
                                return _fail(errc::type_mismatch, "expected an enum's name or number");
                            }
                        }
                        return true;
                    }
                    case ValueKind::floating: {
                        if (j.is_string()) {
                            return _floating_text(p, ops, j);
                        }
                        auto d = encoding::detail::number_double(j);
                        if (!d) {
                            return _fail(errc::type_mismatch, "expected a number");
                        }
                        if (!_fits_float(ops, *d)) {
                            return _fail(errc::out_of_range, "a number past a float's range");
                        }
                        ops->set_double(p, *d);
                        return true;
                    }
                    case ValueKind::string:
                    case ValueKind::text: {
                        auto s = encoding::detail::string_of(j);
                        if (s && ops->kind == ValueKind::text) {
                            _ran();   // a text type's from_text, the program's code
                        }
                        if (!s || !ops->set_text(p, s->as_string_view())) {
                            return _fail(errc::type_mismatch, "expected a string");
                        }
                        return true;
                    }
                    case ValueKind::optional:
                    case ValueKind::pointer: {
                        const ValueOps* in = ops->inner();
                        // a flat value that runs the program's code, in an
                        // optional or a pointer's object: read below, with its
                        // optional anchored and its pointer's object held
                        // (DESIGN 1515, round 4; 1558, review O7)
                        const bool flat = _flat(in);
                        if (flat && in->calls_program) [[unlikely]] {
// rules-lint: ok one level: _flat_in_optional unwraps every optional and pointer of the value and calls _value with what is neither, which never calls it back; the input chooses no depth
                            return _flat_in_optional(list, f, p, where, ops, j, depth);
                        }
                        void* place = p;
                        p = ops->emplace(p);
                        _hold_pointed(place, ops);
                        // a pointer's object held; an optional's value that
                        // may run the program's code its own anchor (DESIGN 1515)
                        if (ops->kind == ValueKind::pointer) {
                            where = AnchorAt{};
                        } else if (!flat) {
                            where = _anchor(where, place, Anchors::Optional, ops, 0, p);
                        }
                        ops = in;
                        continue;
                    }
                    case ValueKind::record:
                        return _open_message(p, where, ops, j, depth + 1);   // a frame on top
                    case ValueKind::sequence:
                    case ValueKind::set:
                    case ValueKind::fixed:
                        if (ops->bytes) {
                            return _base64_bytes(p, where, ops, j);
                        }
                        return _fail(errc::type_mismatch, PbRepeatedInside);   // as decode and the writers refuse it (DESIGN 1653)
                    case ValueKind::map:
                        return _fail(errc::type_mismatch, PbMapInside);
                    default:
                        return _fail(errc::unsupported_value, "a field protobuf's JSON has no form for");
                }
            }
        }
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
    }
}
