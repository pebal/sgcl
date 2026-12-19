//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/protobuf.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/anchors.h>
#include <sgcl/encoding/detail/text_block.h>
#include <sgcl/encoding/detail/utf8_check.h>
#include <sgcl/encoding/error.h>

#include <sgcl/encoding/protobuf.h>
#include <src/core/detail/stack_guard.h>
#include <src/encoding/detail/held_entries.h>
#include <src/encoding/detail/kept_way.h>
#include <src/encoding/detail/plain_copies.h>
#include <src/encoding/detail/protobuf_forms.h>
#include <src/encoding/detail/protobuf_index.h>
#include <cmath>
#include <charconv>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        // A map of std's entries from copies made first (written_by_keys,
        // PlainEntries; package 1576), in its own order, fn given the
        // copies: a frame of its own, so that the map's writer, a frame of
        // every level of messages nested through maps, keeps its size
        // (DepthRepairs.ProtobufWritersAtTheirLimitOnASmallStack); a value
        // the copy cannot take: the map's own iteration
        namespace {
            SGCL_NOINLINE bool pb_copied_entries(const void* p, const ValueOps* ops, void* ctx, EntryFn fn) {
                PlainEntries es;
                if (!es.gather(p, ops)) [[unlikely]] {
                    return ops->for_each_entry_in(p, ctx, fn, EntryOrder::unsorted);
                }
                return es.each(ctx, fn);
            }
        }

        PbWire pb_wire_of(const ValueOps* ops, uint8_t flags) noexcept {
            switch (ops->kind) {
                case ValueKind::floating:
                    return ops->size == 4 ? PbWire::i32 : PbWire::i64;
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                    if (flags & Fixed) {
                        return ops->size <= 4 ? PbWire::i32 : PbWire::i64;
                    }
                    return PbWire::varint;
                case ValueKind::boolean:
                case ValueKind::enumeration:
                    return PbWire::varint;
                default:
                    return PbWire::len;
            }
        }

        std::string pb_default_key(const ValueOps* key) noexcept {
            switch (key->kind) {
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                    return "0";
                case ValueKind::boolean:
                    return "false";
                default:
                    return std::string();
            }
        }

        bool pb_packable(const ValueOps* ops) noexcept {
            switch (ops->kind) {
                case ValueKind::boolean:
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating:
                case ValueKind::enumeration:
                    return true;
                default:
                    return false;
            }
        }

        const MapperAccessor* pb_value_form(const ViewSet& views, const ValueOps* ops, bool reading) noexcept {
            if (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                return nullptr;   // what it holds is the value
            }
            const MapperTable* t = views.find(ops);
            if (!t || !t->value_form || !(reading ? t->value_form->set != nullptr : t->value_form->get != nullptr) || (ops->kind == ValueKind::record && t->count)) {
                return nullptr;
            }
            return t->value_form;
        }

        uint32_t pb_number_of(const MapperTable& list, const MapperEntry& f, const void* p, const ValueOps* ops) noexcept {
            if (f.number) {
                return f.number;
            }
            while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                if (!ops->has_value(p)) {
                    return FieldAccess::alternative_number(list, f, 0);
                }
                p = ops->value(p);
                ops = ops->inner();
            }
            if (ops->kind != ValueKind::variant) {
                return FieldAccess::alternative_number(list, f, 0);
            }
            return FieldAccess::alternative_number(list, f, ops->index(p));
        }

        uint32_t pb_entry_number(const MapperTable& list, const MapperEntry& f, const void* object) {
            if (f.number || !(f.flags & GetsThrough)) [[likely]] {
                return f.number ? f.number : pb_number_of(list, f, f.at(object), f.ops);
            }
            uint32_t n = 0;
            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                n = pb_number_of(list, f, v, o);
                return true;
            };
            emit_entry(list, f, object, emit);
            return n;
        }

        // The writer goes by frames (DESIGN 1227): a message, a repeated
        // field's elements and a map's entries that may hold messages are
        // frames of _stack, a message met inside one is a frame on top of
        // it, not a call; the bytes are those the recursion wrote, in its
        // order. What a frame owes at its end (the lengths in front of it,
        // the views put in force over it, the values held for it) it takes
        // from _owed when it opens; a value that opens no frame does it at
        // once (_settle).
        void PbWriter::message(const void* p, const ValueOps* ops) {
            const size_t base = _stack.size();
            Tail tail;
            const uint8_t r = _open_message(p, AnchorAt{}, ops, tail, SIZE_MAX);
            if (r == OOpened) {
                _run(base);
            } else if (r == OTail) {
                ++_owed.depths;
                if (_put(tail.number, tail.p, tail.at, tail.ops, tail.flags, tail.present)) {
                    _run(base);
                } else {
                    _settle();
                }
            }
        }

        void PbWriter::write_one(uint32_t number, const void* p, const ValueOps* ops, uint8_t flags) {
            const size_t base = _stack.size();
            if (_put(number, p, AnchorAt{}, ops, flags, true)) {
                _run(base);
            } else {
                _settle();
            }
        }

        void PbWriter::write_elements(uint32_t number, const void* p, const ValueOps* ops, uint8_t flags) {
            MapperEntry f{};
            f.number = number;
            f.flags = flags;
            const size_t base = _stack.size();
            if (_repeated(f, p, AnchorAt{}, ops)) {
                _run(base);
            } else {
                _settle();
            }
        }

        void PbWriter::_run(size_t base) {
            while (_stack.size() > base) {
                _step(_stack.top());
            }
        }

        auto PbWriter::_push(uint8_t kind) -> Frame& {
            Frame& fr = _stack.push();
            fr.kind = kind;
            fr.next = 0;
            fr.end = 0;
            fr.order = SIZE_MAX;
            fr.at = AnchorAt{};
            fr.element = Anchors::None;
            fr.closes = _owed.closes;
            fr.view_pops = _owed.view_pops;
            fr.held = _owed.held;
            fr.anchors = _owed.anchors;
            fr.depths = _owed.depths;
            _owed = Owed{};
            return fr;
        }

        void PbWriter::_open_at(size_t i, size_t at) {
            _opens.push();
            for (size_t k = _opens.size() - 1; k > i; --k) {
                _opens.at(k) = _opens.at(k - 1);
            }
            _opens.at(i) = at;
        }

        void PbWriter::_under(size_t base) noexcept {
            const size_t top = _stack.size() - 1;
            if (top == base) {
                return;
            }
            const Frame last = _stack.at(top);
            for (size_t k = top; k > base; --k) {
                _stack.at(k) = _stack.at(k - 1);
            }
            _stack.at(base) = last;
        }

        uint8_t PbWriter::_open_message(const void* p, AnchorAt where, const ValueOps* ops, Tail& tail, size_t at) {
            if (++_depth > MaxDepth) {
                throw std::invalid_argument("protobuf: messages nested deeper than " + std::to_string(MaxDepth) + " (a cycle?)");
            }
            if (ops->per_object) {
                ++_anchors.code;   // describe, the program's code, run on this object
            }
            const MapperTable* t = record_table(p, ops, views, _frames, _depth);
            if (!t) {
                --_depth;
                if (!no_view) {
                    no_view = ops;
                }
                return OWhole;
            }
            const MapperTable& list = *t;
            const bool ordered = !old_elements && pb_check_fields("protobuf::encode", t, ops, views);
            // the place again after the program's code ran (a describe, a
            // oneof's getter, a field's getter or value form or text): an
            // element by value, an optional's value, a variant's alternative
            // it lies in found by its holder (gone: std::logic_error, DESIGN
            // 1515). Once after record_table, as to_json does: a describe run
            // on this object raised the counter before it ran, so a mark
            // taken after it would never see that raise (DESIGN 1502, round 3)
            p = _again(p, where);
            uint64_t seen = _anchors.code;
            auto again = [&]() {
                if (_anchors.code != seen) [[unlikely]] {
                    seen = _anchors.code;
                    p = _again(p, where);
                }
            };
            // an entry's number; a oneof's read through its getter calls the
            // program's code
            auto number = [&](const MapperEntry& f) -> uint32_t {
                if (!f.number && (f.flags & GetsThrough)) [[unlikely]] {
                    ++_anchors.code;
                }
                return pb_entry_number(list, f, p);
            };
            // in the order of their numbers, as protoc writes them
            // (a oneof by the number of its alternative that is set):
            // as described when they are in order already, the usual
            // case; else sorted in _order
            uint32_t last = 0;
            bool sorted = true;
            if (!ordered) {
                for (const MapperEntry& f : list) {
                    if ((f.number || f.numbers_count) && !(f.flags & NoGet)) {
                        const uint32_t n = number(f);
                        sorted &= n >= last;
                        last = n;
                        again();
                    }
                }
            }
            size_t order = SIZE_MAX;
            if (!sorted) {
                order = _order.size();
                for (const MapperEntry& f : list) {
                    if ((f.number || f.numbers_count) && !(f.flags & NoGet)) {
                        _order.emplace_back(number(f), &f);
                        again();
                    }
                }
                std::stable_sort(_order.begin() + std::ptrdiff_t(order), _order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            }
            // the fields written here, each in its place, while none opens a
            // frame: a message of scalars, strings, empty containers and
            // messages written whole (a leaf of a tree, an element of a list
            // of records) costs no frame. A field that may hold messages is
            // written so only InPlace messages deep inside the one a frame or
            // the call writes (the calls this nests are bounded by that
            // constant, never by the data); deeper, and from the first field
            // that opens a frame, this message's frame goes on, under that
            // one's. What the message owes is held aside meanwhile
            const Owed outer = _owed;
            _owed = Owed{};
            size_t next = sorted ? 0 : order;
            const size_t end = sorted ? list.size() : _order.size();
            size_t base = _stack.size();
            size_t opens = _opens.size();
            for (; next < end; ++next) {
                again();
                const MapperEntry* f;
                if (order == SIZE_MAX) {
                    f = &list[next];
                    if (!(f->number || f->numbers_count) || (f->flags & NoGet)) {
                        continue;
                    }
                } else {
                    f = _order[next].second;
                }
                const ValueOps* o = f->ops;
                if (!(f->flags & (GetsThrough | Viewed))) [[likely]] {
                    const bool optional = o->kind == ValueKind::pointer || o->kind == ValueKind::optional;
                    if (!optional && _leaf(o)) {
                        _put_leaf(f->number, f->at(p), o, uint8_t(f->flags), (f->flags & Required) != 0);   // as _field writes a leaf
                        continue;
                    }
                    const void* v = f->at(p);
                    if (optional) {
                        if (!o->has_value(v)) {
                            continue;
                        }
                    } else if (o->kind == ValueKind::sequence || o->kind == ValueKind::fixed) {
                        if (!_anchors.program_container(o) && o->count(v) == 0) {
                            continue;   // empty, it writes nothing
                        }
                    } else if (o->kind == ValueKind::map || o->kind == ValueKind::set) {
                        if (!_anchors.program_container(o) && o->is_empty(v)) {
                            continue;
                        }
                    }
                    if ((optional || o->kind == ValueKind::record) && _tail(list, *f, p, where, next, end, order, tail)) {
                        _owed = outer;
                        _hold_pointed(v, o);   // the last field's message, written in the caller's place
                        if (o->kind == ValueKind::optional) {
                            tail.at = _inside_holder(anchored_member(where, f->offset), v, Anchors::Optional, o, 0, tail.p);
                        } else if (o->kind == ValueKind::pointer) {
                            tail.at = AnchorAt{};   // held
                        }
                        if (order != SIZE_MAX) {
                            _order.resize(order);
                        }
                        return OTail;   // its depth and length owed by the caller, until the last field is written
                    }
                }
                if (_in_place == InPlace) {
                    break;   // this field and the rest by the frame
                }
                ++_in_place;
                const bool opened = _entry(list, *f, p, where);
                --_in_place;
                if (opened) {
                    ++next;   // its frames on top: this message's goes on after them
                    break;
                }
                _settle_owed();
            }
            _owed = outer;
            if (next == end && _stack.size() == base) {
                again();
                if (auto u = FieldAccess::unknown(list, p)) {
                    _put_unknown(list, *u);
                }
                --_depth;
                if (order != SIZE_MAX) {
                    _order.resize(order);
                }
                return OWhole;   // what the value owes is settled by its caller
            }
            // its length closed at the frame's end, after those of the frames
            // a field opened
            if (at != SIZE_MAX) {
                _open_at(opens, at);
                ++_owed.closes;
            }
            Frame& fr = _push(KMessage);
            fr.list = t;
            fr.p = p;
            fr.at = where;
            fr.order = order;
            fr.next = next;
            fr.end = end;
            _under(base);
            return OOpened;
        }

        bool PbWriter::_tail(const MapperTable& list, const MapperEntry& f, const void* p, AnchorAt where, size_t next, size_t end, size_t order, Tail& tail) {
            // the last field written, no unknown field after it
            if (order == SIZE_MAX) {
                for (size_t k = next + 1; k < end; ++k) {
                    const MapperEntry& g = list[k];
                    if ((g.number || g.numbers_count) && !(g.flags & NoGet)) {
                        return false;
                    }
                }
            } else if (next + 1 != end) {
                return false;
            }
            if (auto u = FieldAccess::unknown(list, p); u && !u->empty()) {
                return false;
            }
            // the value _field writes by _put: a message's (a pointer's or an
            // optional's, not a oneof), not a container's; at the field's
            // place (an optional's anchor and a pointer's held object are
            // the caller's to make)
            const void* v = f.at(p);
            const ValueOps* o = f.ops;
            switch (o->kind) {
                case ValueKind::optional:
                case ValueKind::pointer:
                    if (o->inner()->kind == ValueKind::variant) {
                        return false;
                    }
                    tail = Tail{o->value(v), anchored_member(where, f.offset), o->inner(), f.number, uint8_t(f.flags), true};
                    return true;
                case ValueKind::sequence:
                case ValueKind::fixed:
                case ValueKind::set:
                case ValueKind::map:
                    return false;
                default:
                    tail = Tail{v, anchored_member(where, f.offset), o, f.number, uint8_t(f.flags), (f.flags & Required) != 0};
                    return true;
            }
        }

        void PbWriter::_step(Frame& fr) {
            switch (fr.kind) {
                case KMessage: {
                    // the message found again at each field by its holder
                    // when the program's code ran since (gone:
                    // std::logic_error)
                    const MapperTable& list = *fr.list;
                    const void* p = _again(fr.p, fr.at);
                    while (fr.next < fr.end) {
                        const MapperEntry* f;
                        if (fr.order == SIZE_MAX) {
                            f = &list[fr.next++];
                            if (!(f->number || f->numbers_count) || (f->flags & NoGet)) {
                                continue;
                            }
                        } else {
                            f = _order[fr.next++].second;
                        }
                        const ValueOps* o = f->ops;
                        if (!(f->flags & (GetsThrough | Viewed)) && o->kind != ValueKind::pointer && o->kind != ValueKind::optional && _leaf(o)) {
                            _put_leaf(f->number, f->at(p), o, uint8_t(f->flags), (f->flags & Required) != 0);   // as _field writes a leaf
                        } else {
                            if (_entry(list, *f, p, fr.at)) {
                                return;   // a frame opened on top: this one goes on after it
                            }
                            _settle();
                        }
                        p = _again(p, fr.at);
                    }
                    if (auto u = FieldAccess::unknown(list, p)) {
                        _put_unknown(list, *u);
                    }
                    break;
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
                        if (_put(fr.number, e, AnchorAt{fr.element, 0}, fr.in, fr.flags, true)) {
                            return;
                        }
                        _settle();
                    }
                    break;
            }
            _finish();
        }

        void PbWriter::_finish() {
            Frame& fr = _stack.top();
            Owed owed{fr.closes, fr.view_pops, fr.held, fr.anchors, fr.depths};
            if (fr.kind == KMessage) {
                --_depth;
                if (fr.order != SIZE_MAX) {
                    _order.resize(fr.order);
                }
            }
            _stack.pop();
            _owed = owed;
            _settle();
        }

        void PbWriter::_settle() {
            for (; _owed.closes; --_owed.closes) {
                _close();
            }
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
            _depth -= _owed.depths;
            _owed.depths = 0;
        }

        void PbWriter::_close() {
            const size_t at = _opens.top();
            _opens.pop();
            _close_at(at);
        }

        // A string a merge's old elements hold, watched for UTF-8: the place
        // of the first that is not, which lies inside its old element's
        // occurrence (a length closed later or a hashed map's entries put
        // in order move it within that occurrence, never out of it)
        void PbWriter::_watch(std::string_view text) noexcept {
            if (utf8_bad == SIZE_MAX && !utf8_text_valid(text.data(), text.data() + text.size())) {
                utf8_bad = _out.size();
            }
        }

        // A record's kept unknown fields written after its known ones, and
        // watched for a merge's old elements (DESIGN 1565, round 4). Out of
        // line: the watch's branch inside the writer's walk cost a merge of
        // 1000 numbers 14 %, the walk's own loop compiled worse
        SGCL_NOINLINE void PbWriter::_put_unknown(const MapperTable& list, const vector<byte>& u) {
            if (watch_unknown && !u.empty()) [[unlikely]] {
                _watch_unknown(list, u);
            }
            _out.append(reinterpret_cast<const char*>(u.data()), u.size());
        }

        // A record's kept unknown fields, written as they are after its
        // known ones: the reader reads them back as unknown fields alone when
        // each is whole (its varints of at most ten bytes, the tenth 0 or 1,
        // as PbReader::_read_varint takes them; a length within the bytes),
        // of a number from 1 to 2^29 - 1 that no field of the record the
        // reader sets has, of the wire type 0, 1, 2 or 5. Anything else (a
        // group, which the reader counts against max_depth; a number of a
        // field, read as that field; bytes cut short) is told to the merge,
        // which reads its old elements back apart (DESIGN 1565, round 4). One
        // pass over the bytes, a look at the record's fields a field
        void PbWriter::_watch_unknown(const MapperTable& list, const vector<byte>& u) noexcept {
            if (unknown_bad) {
                return;
            }
            const uint8_t* q = reinterpret_cast<const uint8_t*>(u.data());
            const uint8_t* const end = q + u.size();
            auto varint = [&](uint64_t& v) {
                v = 0;
                for (int shift = 0; shift < 70; shift += 7) {
                    if (q == end) {
                        return false;
                    }
                    const uint8_t b = *q++;
                    if (shift == 63 && b > 1) {
                        return false;
                    }
                    v |= uint64_t(b & 0x7F) << shift;
                    if (!(b & 0x80)) {
                        return true;
                    }
                }
                return false;
            };
            while (q < end) {
                uint64_t tag = 0;
                uint64_t v = 0;
                if (!varint(tag) || tag >> 3 == 0 || tag >> 3 > 536870911) {
                    unknown_bad = true;
                    return;
                }
                for (size_t i = 0; i < list.size(); ++i) {
                    const MapperEntry& f = list[i];
                    if (f.number == uint32_t(tag >> 3) && !(f.flags & NoSet)) {
                        unknown_bad = true;   // read as that field
                        return;
                    }
                }
                bool whole = true;
                switch (PbWire(tag & 7)) {
                    case PbWire::varint:
                        whole = varint(v);
                        break;
                    case PbWire::i64:
                        whole = end - q >= 8;
                        q += whole ? 8 : 0;
                        break;
                    case PbWire::len:
                        whole = varint(v) && v <= uint64_t(end - q);
                        q += whole ? size_t(v) : 0;
                        break;
                    case PbWire::i32:
                        whole = end - q >= 4;
                        q += whole ? 4 : 0;
                        break;
                    default:
                        whole = false;   // a group, or a wire type of 6 or 7
                        break;
                }
                if (!whole) {
                    unknown_bad = true;
                    return;
                }
            }
        }

        void PbWriter::_close_long(size_t at, size_t n) {
            char buf[10];
            size_t k = 0;
            uint64_t v = n;
            while (v >= 0x80) {
                buf[k++] = char(uint8_t(v) | 0x80);
                v >>= 7;
            }
            buf[k++] = char(v);
            _out.append(k - 1, '\0');
            char* d = _out.mutable_data();
            move_bytes(d + at + k, d + at + 1, n);
            copy_bytes(d + at, buf, k);
        }

        const void* PbWriter::_hold(tracked_ptr<const void> value) {
            if (_owed.held == SIZE_MAX) {
                _owed.held = _held.size();
            }
            const void* p = value.get();
            _held.push_back(value);
            return p;
        }

        AnchorAt PbWriter::_anchor(AnchorAt where, const void* holder, uint8_t kind, const ValueOps* ops, size_t index, const void* place) {
            if (_owed.anchors == SIZE_MAX) {
                _owed.anchors = _anchors.size();
            }
            return AnchorAt{_anchors.push(where, holder, kind, ops, index, place), 0};
        }

        void PbWriter::_gone() {
            throw std::logic_error(
                "protobuf::encode: the program's code (a getter, a value form, a text, a describe, a key's text, a sequence of its own) emptied an optional, switched a "
                "variant or changed a container while it was written, and the value being written is gone");
        }

        SGCL_NOINLINE bool PbWriter::_entry_through(const MapperTable& list, const MapperEntry& f, const void* object, AnchorAt where) {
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
            if (_leaf(a.value_ops)) {
                // written whole inside the getter's call
                auto emit = [&](const void* v, const ValueOps* o) -> bool {
                    _put_leaf(f.number, v, o, uint8_t(f.flags), (f.flags & Required) != 0);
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
            // a value that cannot be copied: walked inside the getter's
            // call, the one recursion left (DESIGN 1227), under the net of
            // the stack left
            if (sgcl::detail::stack_low()) {
                throw std::invalid_argument("protobuf: messages nested too deep for the thread's stack through getters whose values cannot be copied");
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

        bool PbWriter::_field(const MapperTable& list, const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops) {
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
                    AnchorAt vat = ops->kind == ValueKind::pointer || _leaf(in) ? AnchorAt{} : _inside_holder(where, p, Anchors::Optional, ops, 0, v);
                    if (in->kind == ValueKind::variant) {
                        const ValueOps* alt = nullptr;
                        const void* a = in->alternative(v, &alt);
                        const size_t i = in->index(v);
                        const uint32_t n = FieldAccess::alternative_number(list, f, i);
                        if (a && n) {
                            if (!old_elements && !_leaf(alt) && (alt->kind != ValueKind::record || !views.empty())) {
                                _alternative(list, f, i, alt);
                            }
                            return _put(n, a, _leaf(alt) ? AnchorAt{} : _inside_holder(vat, v, Anchors::Alternative, in, i, a), alt, uint8_t(f.flags), true);
                        }
                        return false;
                    }
                    return _put(f.number, v, vat, in, uint8_t(f.flags), true);
                }
                case ValueKind::sequence:
                case ValueKind::fixed:
                case ValueKind::set:
                    if (ops->bytes) {
                        return _put(f.number, p, where, ops, uint8_t(f.flags), (f.flags & Required) != 0);
                    }
                    return _repeated(f, p, where, ops);
                case ValueKind::map:
                    return _map(f, p, where, ops);
                default:
                    return _put(f.number, p, where, ops, uint8_t(f.flags), (f.flags & Required) != 0);
            }
        }

        SGCL_NOINLINE void PbWriter::_alternative(const MapperTable& list, const MapperEntry& f, size_t i, const ValueOps* alt) {
            if (const char* why = pb_no_single(views, alt)) [[unlikely]] {
                const std::string_view name = FieldAccess::name(list, f, i);
                pb_refuse_field("protobuf::encode", list, name.empty() ? f.name : name, why);
            }
        }

        bool PbWriter::_put(uint32_t number, const void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, bool present) {
            for (;;) {
                if (!views.empty() && ops->kind != ValueKind::optional && ops->kind != ValueKind::pointer) [[unlikely]] {
                    if (const MapperTable* t = views.find(ops); t && t->value_form && t->value_form->get && (ops->kind != ValueKind::record || !t->count)) {
                        // the value form: the value as one value (a relation
                        // by its id), of its type plainly over it; its getter
                        // the program's code, its value held or walked inside
                        // its call
                        if (views.push(ops, nullptr)) {
                            ++_owed.view_pops;
                        }
                        ++_anchors.code;
                        const MapperAccessor& a = *t->value_form;
                        if (_leaf(a.value_ops)) {
                            // written whole inside the getter's call
                            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                                _put_leaf(number, v, o, flags, present);
                                return true;
                            };
                            emit_value_form(a, p, emit);
                            ++_anchors.code;   // the value's destructor, the program's code (DESIGN 1515)
                            return false;
                        }
                        if (!a.hold) {
                            return _put_value_form(a, number, p, flags, present);
                        }
                        p = _hold(a.hold(a.get_fn, p));
                        ++_anchors.code;   // the getter's value destroyed once held
                        where = AnchorAt{};
                        ops = a.value_ops;
                        continue;
                    }
                }
                if (ops->kind == ValueKind::text) {
                    _put_leaf(number, p, ops, flags, present);   // its text read once
                    return false;
                }
                if (ops->bytes && ops->calls_program) [[unlikely]] {
                    _own_bytes(number, p, where, ops, flags, present);
                    return false;
                }
                if (!present && _is_default(p, ops)) {
                    return false;
                }
                if (ops->kind == ValueKind::record) {
                    pb_tag(_out, number, PbWire::len);
                    const size_t at = _out.size();
                    _out.push_back(0);
                    Tail tail;
                    const uint8_t r = _open_message(p, where, ops, tail, at);
                    if (r == OOpened) {
                        return true;   // its length closed by the frame it opened, at its end
                    }
                    if (r == OWhole) {
                        _close_at(at);
                        return false;
                    }
                    // its last field next, in its place: its length and depth
                    // owed by that field's value
                    _opens.push() = at;
                    ++_owed.closes;
                    ++_owed.depths;
                    number = tail.number;
                    p = tail.p;
                    where = tail.at;
                    ops = tail.ops;
                    flags = tail.flags;
                    present = tail.present;
                    continue;
                }
                if (ops->kind == ValueKind::pointer || ops->kind == ValueKind::optional) {
                    if (!ops->has_value(p)) {
                        return false;
                    }
                    _hold_pointed(p, ops);
                    const void* v = ops->value(p);
                    // a pointer's object held; an optional's value its own
                    // anchor (DESIGN 1515)
                    where = ops->kind == ValueKind::pointer || _leaf(ops->inner()) ? AnchorAt{} : _inside_holder(where, p, Anchors::Optional, ops, 0, v);
                    p = v;
                    ops = ops->inner();
                    present = true;
                    continue;
                }
                pb_tag(_out, number, pb_wire_of(ops, flags));
                _scalar(p, ops, flags);
                return false;
            }
        }

        void PbWriter::_put_leaf(uint32_t number, const void* p, const ValueOps* ops, uint8_t flags, bool present) {
            if (ops->kind == ValueKind::text) [[unlikely]] {
                // a text type's text: the program's code, run once, the
                // place read no more after it
                ++_anchors.code;
                const string s = ops->get_text(p);
                if (!present && s.empty()) {
                    return;
                }
                pb_tag(_out, number, PbWire::len);
                pb_varint(_out, s.size());
                _out.append(s.data(), s.size());
                return;
            }
            if (!present && _is_default(p, ops)) {
                return;
            }
            pb_tag(_out, number, pb_wire_of(ops, flags));
            _scalar(p, ops, flags);
        }

        // A value form whose value cannot be copied and may hold messages:
        // walked inside the getter's call, the writers' one recursion left
        // (DESIGN 1227: making it a frame needs a getter that gives a place,
        // or a move of the value, which core's MapperAccessor has not), under
        // the net of the stack left
        SGCL_NOINLINE bool PbWriter::_put_value_form(const MapperAccessor& a, uint32_t number, const void* p, uint8_t flags, bool present) {
            if (sgcl::detail::stack_low()) {
                throw std::invalid_argument("protobuf: messages nested too deep for the thread's stack through getters whose values cannot be copied");
            }
            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                const size_t base = _stack.size();
                if (_put(number, v, AnchorAt{}, o, flags, present)) {   // the stack-left net above (DESIGN 1227)
                    _run(base);
                } else {
                    _settle();
                }
                return true;
            };
            emit_value_form(a, p, emit);
            ++_anchors.code;   // the value's destructor, the program's code (DESIGN 1515)
            return false;
        }

        // A bytes value of a sequence of the program's own (pitfall 35),
        // which _leaf never takes as written whole, so that its optional
        // and its alternative are anchored and a vector's or a deque's
        // elements are written by index: its count and its data (data())
        // the program's code, the counter raised before each and the place
        // found again after each (gone: std::logic_error), before a byte is
        // read from the block data() gave (DESIGN 1515, round 5). A type
        // without data() gives its bytes through its iteration, the
        // program's begin() and iterator inside core's for_each: the place is
        // found again before it, and what that code does to what holds the
        // type inside the iteration is core's limit, as it is for a
        // program's own sequence's elements; a count of bytes other than its
        // size() is a value changed while it was written
        SGCL_NOINLINE void PbWriter::_own_bytes(uint32_t number, const void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, bool present) {
            if (ops->byte_data_checked) {
                // one block (DESIGN 1564): core's checked read, data() and
                // then size(), the place found again after each (moved or
                // gone: a std::logic_error), the bytes copied before the
                // program's code runs again
                struct Look {
                    PbWriter* w;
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
                if (m == 0 && !present) {
                    return;
                }
                pb_tag(_out, number, pb_wire_of(ops, flags));
                pb_varint(_out, m);
                if (m) {
                    _out.append(reinterpret_cast<const char*>(d), m);
                }
                return;
            }
            ++_anchors.code;
            const size_t n = ops->count(p);
            p = _again(p, where);
            if (n == 0 && !present) {
                return;
            }
            const char* d = nullptr;
            if (n && ops->byte_data) {
                ++_anchors.code;
                d = reinterpret_cast<const char*>(ops->byte_data(p));
                (void)_again(p, where);
            }
            pb_tag(_out, number, pb_wire_of(ops, flags));
            pb_varint(_out, n);
            if (n == 0) {
                return;
            }
            if (d) {
                _out.append(d, n);
                return;
            }
            struct Ctx {
                TextBlock* out;
                size_t left;
                bool more;
            } ctx{&_out, n, false};
            ++_anchors.code;   // its begin(), its iterator: the program's code
            ops->for_each(p, &ctx, [](void* c, const void* e) {
                auto* x = static_cast<Ctx*>(c);
                if (x->left == 0) {
                    x->more = true;
                    return false;
                }
                --x->left;
                x->out->push_back(char(*static_cast<const std::byte*>(e)));
                return true;
            });
            ++_anchors.code;   // after its iteration
            if (ctx.left || ctx.more) [[unlikely]] {
                _gone();   // more or fewer bytes than its size(): changed while it was written
            }
        }

        bool PbWriter::_is_default(const void* p, const ValueOps* ops) {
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
                case ValueKind::sequence:
                case ValueKind::fixed:
                    return ops->count(p) == 0;
                case ValueKind::record:
                    return false;   // a message by value is there
                default:
                    return ops->is_empty(p);
            }
        }

        void PbWriter::_scalar(const void* p, const ValueOps* ops, uint8_t flags) {
            switch (ops->kind) {
                case ValueKind::boolean:
                    _out += char(ops->get_bool(p) ? 1 : 0);
                    return;
                case ValueKind::signed_integer:
                case ValueKind::enumeration: {
                    const int64_t v = ops->get_int(p);
                    // fixed() is an integer's: an enum is a varint whatever
                    // it says, as its tag says and the reader reads it
                    // (pb_wire_of; DESIGN 1565, round 4)
                    if ((flags & Fixed) && ops->kind != ValueKind::enumeration) {
                        ops->size <= 4 ? pb_fixed32(_out, uint32_t(int32_t(v))) : pb_fixed64(_out, uint64_t(v));
                    } else if (flags & Zigzag) {
                        pb_varint(_out, ops->size <= 4 ? uint64_t(uint32_t((uint32_t(v) << 1) ^ uint32_t(int32_t(v) >> 31))) : pb_zigzag(v));
                    } else {
                        pb_varint(_out, uint64_t(v));   // a negative int32 as ten bytes, as protobuf writes it
                    }
                    return;
                }
                case ValueKind::unsigned_integer: {
                    const uint64_t v = ops->get_uint(p);
                    if (flags & Fixed) {
                        ops->size <= 4 ? pb_fixed32(_out, uint32_t(v)) : pb_fixed64(_out, v);
                    } else {
                        pb_varint(_out, v);
                    }
                    return;
                }
                case ValueKind::floating:
                    if (ops->size == 4) {
                        const float f = float(ops->get_double(p));
                        uint32_t b;
                        std::memcpy(&b, &f, 4);
                        pb_fixed32(_out, b);
                    } else {
                        const double d = ops->get_double(p);
                        uint64_t b;
                        std::memcpy(&b, &d, 8);
                        pb_fixed64(_out, b);
                    }
                    return;
                case ValueKind::string:
                case ValueKind::text: {
                    const string s = ops->get_text(p);
                    if (watch_utf8 && ops->kind == ValueKind::string) [[unlikely]] {
                        _watch(std::string_view(s.data(), s.size()));   // a merge's old elements (DESIGN 1565, round 3)
                    }
                    pb_varint(_out, s.size());
                    _out.append(s.data(), s.size());
                    return;
                }
                case ValueKind::sequence:
                case ValueKind::fixed: {
                    if (!ops->bytes) [[unlikely]] {
                        pb_varint(_out, 0);   // a merge's old element protobuf has no form for (old_elements): refused when read back
                        return;
                    }
                    const size_t n = ops->count(p);
                    pb_varint(_out, n);
                    if (ops->byte_data) {   // in one block: copied at once; the library's or std's (a program's own goes to _own_bytes): no code of the program (DESIGN 1564)
                        if (n) {
                            _out.append(reinterpret_cast<const char*>(ops->byte_data(p)), n);
                        }
                        return;
                    }
                    struct Ctx {
                        TextBlock* out;
                    } ctx{&_out};
                    ops->for_each(p, &ctx, [](void* c, const void* e) {
                        static_cast<Ctx*>(c)->out->push_back(char(*static_cast<const std::byte*>(e)));
                        return true;
                    });
                    return;
                }
                default:
                    pb_varint(_out, 0);
                    return;
            }
        }

        namespace {
            // What a container's for_each gives each element of a repeated
            // field: the writer, the elements' type, the field's number and
            // its encoding (the low byte of its flags: Zigzag, Fixed,
            // Unpacked)
            struct PbEach {
                PbWriter* w;
                const ValueOps* in;
                uint32_t number;
                uint8_t flags;
            };
        }

        bool PbWriter::_repeated(const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops) {
            // a container neither the library's nor std's (a program's own
            // sequence, pitfall 35): its count and its iteration the
            // program's code, the counter raised
            // before them and after its iteration, the container found
            // again after its count (DESIGN 1515)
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
            struct Raise {
                Anchors& a;
                bool code;
                ~Raise() {
                    if (code) {
                        ++a.code;   // after its iteration, the program's code
                    }
                }
            } raise{_anchors, code};
            const ValueOps* in = ops->inner();
            PbEach ctx{this, in, f.number, uint8_t(f.flags)};   // the low byte: Zigzag, Fixed, Unpacked
            // a view's value form in force over the elements' type: the
            // field's elements are the form's values, of its value type,
            // packed when that type is packable, in every container alike
            // (DESIGN 1565)
            const MapperAccessor* form = views.empty() ? nullptr : pb_value_form(views, in, false);
            if (pb_packable(form ? form->value_ops : in) && !(f.flags & Unpacked)) {
                if (form) [[unlikely]] {
                    if (_packed_forms(f, p, where, ops, *form, code)) {
                        return false;
                    }
                    // a view over the form's own value: one element an occurrence, through _put below
                } else {
                // packed numbers: _scalar alone, none of the program's code,
                // so no copies first
                pb_tag(_out, f.number, PbWire::len);
                _nested([&] {
                    ops->for_each(p, &ctx, [](void* c, const void* e) {
                        auto* x = static_cast<PbEach*>(c);
                        x->w->_scalar(e, x->in, x->flags);
                        return true;
                    });
                });
                return false;
                }
            }
            if (written_from_copies(p, ops, views) && _copied(f, p, ops)) [[unlikely]] {
                return false;   // std's iteration holds no element the program's code may erase: written from copies, no frame owed
            }
            const bool by_index = (ops->kind == ValueKind::fixed || (ops->in_place && !code)) && ops->element_of;
            if (!by_index && elements_held(ops) && value_runs_code(in, views)) {
                // a list's, a set's of the library's whose elements' writing
                // may run the program's code: each node held, never the
                // container's own iteration, which would step from a node
                // the code erased (package 1576); one whose elements run
                // none (value_runs_code) keeps its own iteration, its frame
                // and its stack a level
                _held_elements(f, p, where, ops);
                return false;
            }
            if (_leaf(in) && (in->kind != ValueKind::text || !by_index)) {
                // no program's code runs for these elements but a text type's,
                // which a vector, a deque or a fixed array have by index below
                ops->for_each(p, &ctx, [](void* c, const void* e) {
                    auto* x = static_cast<PbEach*>(c);
                    (void)x->w->_put(x->number, e, AnchorAt{}, x->in, x->flags, true);
                    return true;
                });
                return false;
            }
            // elements that may hold messages, each written in its place
            // while it opens no frame (a list of records of scalars costs
            // none): by index or by calls, each in a frame of its own, so
            // that this one, a frame of every level of messages nested
            // through a list or a set, keeps its size
            // (WritersHeldDepth.ChainOfMessagesThroughListsOnASmallStack)
            if (by_index) {
                return _indexed_elements(f, p, where, ops);
            }
            _called_elements(f, p, ops);
            return false;
        }

        // A vector's, a deque's, a fixed array's elements that may hold
        // messages: by index, the container found again and the count read
        // again at each element, the element kept by its anchor (the
        // container and its index: found again after the program's code
        // ran, DESIGN 1502, round 2), from the first that opens a frame the
        // rest by a frame under that one's. What the field owes is held
        // aside meanwhile, for the frame that ends last
        SGCL_NOINLINE bool PbWriter::_indexed_elements(const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops) {
            const ValueOps* in = ops->inner();
            const Owed outer = _owed;
            _owed = Owed{};
            const size_t base = _stack.size();
            const size_t mark = _anchors.size();
            const size_t element = _anchors.push(where, p, Anchors::Element, ops, 0, nullptr);
            for (size_t i = 0;; ++i) {
                const void* c = _again(p, where);
                if (i >= ops->count(c)) {
                    break;
                }
                const ValueOps* eo = nullptr;
                const void* e = ops->element_of(c, i, &eo);
                _anchors.set(element, i, e);
                if (!_put(f.number, e, AnchorAt{element, 0}, in, uint8_t(f.flags), true)) {
                    _settle_owed();
                    continue;
                }
                // its frames on top
                const void* now = _again(p, where);
                if (i + 1 >= ops->count(now)) {
                    // the last element's first frame: it ends last, and takes it over
                    Frame& last = _stack.at(base);
                    last.closes += outer.closes;
                    last.view_pops += outer.view_pops;
                    last.held = std::min(last.held, outer.held);
                    last.anchors = std::min(last.anchors, std::min(outer.anchors, mark));
                    last.depths += outer.depths;
                    return true;
                }
                _owed = outer;
                _owed.anchors = std::min(outer.anchors, mark);
                Frame& fr = _push(KElements);
                fr.p = p;
                fr.at = where;
                fr.ops = ops;
                fr.in = in;
                fr.number = f.number;
                fr.flags = uint8_t(f.flags);
                fr.next = i + 1;
                fr.element = element;
                _under(base);   // the rest after the opened element's frames
                return true;
            }
            _anchors.truncate(mark);
            _owed = outer;
            return false;
        }

        // A set's, a list's and every other container's elements that may
        // hold messages: inside its own iteration, which alone keeps an
        // element another actor may erase, by calls, each element's frames
        // run there, the stack left asked first. What the field owes is
        // held aside meanwhile
        SGCL_NOINLINE void PbWriter::_called_elements(const MapperEntry& f, const void* p, const ValueOps* ops) {
            if (sgcl::detail::stack_low()) {
                throw std::invalid_argument("protobuf: messages nested too deep for the thread's stack (in a set, a map or a list, written by calls)");
            }
            PbEach ctx{this, ops->inner(), f.number, uint8_t(f.flags)};
            const Owed outer = _owed;
            _owed = Owed{};
            ops->for_each(p, &ctx, [](void* c, const void* e) {
                auto* x = static_cast<PbEach*>(c);
                const size_t at = x->w->_stack.size();
                if (x->w->_put(x->number, e, AnchorAt{}, x->in, x->flags, true)) {   // the stack-left net above (DESIGN 1502)
                    x->w->_run(at);
                } else {
                    x->w->_settle_owed();
                }
                return true;
            });
            _owed = outer;
        }

        SGCL_NOINLINE void PbWriter::_held_elements(const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops) {
            // every element's node held from the start
            // (walk_held_elements_inline, its state in this frame: no call
            // an element but the writer's own, DESIGN 1576 round 2);
            // each element kept by an anchor of its node (Anchors::Held):
            // a place inside it found again after the program's code is
            // gone where the code erased the element; its frames run inside
            // the walk, by calls, the stack left asked first (DESIGN 1502).
            // What the field owes is held aside meanwhile
            if (sgcl::detail::stack_low()) {
                throw std::invalid_argument("protobuf: messages nested too deep for the thread's stack (in a set, a map or a list, written by calls)");
            }
            const ValueOps* in = ops->inner();
            const uint32_t number = f.number;
            const uint8_t flags = uint8_t(f.flags);
            const Owed outer = _owed;
            _owed = Owed{};
            const size_t mark = _anchors.size();
            const size_t held = _anchors.push(where, p, Anchors::Held, ops, 0, nullptr);
            (void)walk_held_elements_inline(_held_store, p, ops, [&](const void* q) {
                return _again(q, where);
            }, [] {
                _gone();
            }, [&](const void* e, const void* node, const void*) {
                _anchors.truncate(held + 1);
                _anchors.set(held, reinterpret_cast<uintptr_t>(node), e);
                const size_t at = _stack.size();
                if (_put(number, e, AnchorAt{held, 0}, in, flags, true)) {
                    _run(at);
                } else {
                    _settle_owed();
                }
                return true;
            });
            _anchors.truncate(mark);
            _owed = outer;
        }

        // A repeated field whose elements a view's value form gives as
        // numbers (DESIGN 1565): one packed record of the form's values,
        // each written by _scalar as the form's value type, the getter run
        // once an element, its value read inside the getter's call. The
        // elements walked as a field that runs the program's code is: a
        // list's or a set's of std's from copies made first (core's plain
        // walk, which runs none of it); a vector's, a deque's, a fixed
        // array's by index, the container found again and its count read
        // again before each element; any other container inside its own
        // iteration, as its text elements are. False, nothing written: a
        // view over the form's own value type (a form over a form), whose
        // values _put writes one an occurrence
        SGCL_NOINLINE bool PbWriter::_packed_forms(const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops, const MapperAccessor& a, bool code) {
            // decided before the plain view below hides the form
            const bool copies = written_from_copies(p, ops, views);
            const ValueOps* in = ops->inner();
            ViewScope plain(views, in);   // the form's own value, of its type plainly
            if (!_leaf(a.value_ops)) [[unlikely]] {
                return false;
            }
            const bool by_index = !copies && (ops->kind == ValueKind::fixed || (ops->in_place && !code)) && ops->element_of;
            struct Ctx {
                PbWriter* w;
                const MapperAccessor* a;
                uint8_t flags;
            } ctx{this, &a, uint8_t(f.flags)};
            auto one = [&ctx](const void* e) {
                ++ctx.w->_anchors.code;   // the getter, the program's code
                emit_value_form(*ctx.a, e, [&ctx](const void* v, const ValueOps* o) {
                    ctx.w->_scalar(v, o, ctx.flags);
                    return true;
                });
                ++ctx.w->_anchors.code;   // the value's destructor (DESIGN 1515)
            };
            pb_tag(_out, f.number, PbWire::len);
            _nested([&] {
                if (copies) {
                    PlainCopies c;
                    if (c.gather(p, ops)) {
                        for (size_t i = 0; i < c.size(); ++i) {
                            one(c.at(i));
                        }
                        return;
                    }
                }
                if (by_index) {
                    for (size_t i = 0;; ++i) {
                        const void* c = _again(p, where);
                        if (i >= ops->count(c)) {
                            break;
                        }
                        const ValueOps* eo = nullptr;
                        one(ops->element_of(c, i, &eo));
                    }
                    return;
                }
                if (elements_held(ops)) {
                    // a list's, a set's of the library's: each node held, the
                    // getter's code erasing its own element gone (package 1576)
                    (void)walk_held_elements_inline(_held_store, p, ops, [&](const void* q) {
                        return _again(q, where);
                    }, [] {
                        _gone();
                    }, [&](const void* e, const void*, const void*) {
                        one(e);
                        return true;
                    });
                    return;
                }
                ops->for_each(p, &one, [](void* c, const void* e) {
                    (*static_cast<decltype(one)*>(c))(e);
                    return true;
                });
            });
            return true;
        }

        SGCL_NOINLINE bool PbWriter::_copied(const MapperEntry& f, const void* p, const ValueOps* ops) {
            // the elements copied by core's plain walk, which runs nothing
            // of the program's, then written from the copies with no
            // iterator of std's alive, each unpacked through its value form
            // as the calls' path writes an element: what the container held
            // when the write began (DESIGN 1564)
            PlainCopies copies;
            if (!copies.gather(p, ops)) [[unlikely]] {
                return false;   // not every part plain: the container's own iteration
            }
            if (sgcl::detail::stack_low()) {
                throw std::invalid_argument("protobuf: messages nested too deep for the thread's stack (in a set, a map or a list, written by calls)");
            }
            const Owed outer = _owed;
            _owed = Owed{};
            for (size_t i = 0; i < copies.size(); ++i) {
                const size_t at = _stack.size();
                // the writer's own copy, at no anchor: it stays where it is
                if (_put(f.number, copies.at(i), AnchorAt{}, copies.ops(), uint8_t(f.flags), true)) {   // the stack-left net above (DESIGN 1502)
                    _run(at);
                } else {
                    _settle_owed();
                }
            }
            _owed = outer;
            return true;
        }

        // Whether a map's key's text is the library's own: a string's, an
        // integer's, a boolean's; every other kind's (a text type's, a
        // custom json's to_text, an enum's) counted as the program's code
        static bool pb_key_runs_no_code(const ValueOps* key) noexcept {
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

        // A map's entry's key field (1) by its text, as its type writes it:
        // its wire type and encoding the entry's key field's (sint, fixed,
        // sfixed, bool as protoc writes them)
        static void pb_key_field(TextBlock& out, const ValueOps* kops, uint8_t key_flags, std::string_view key) {
            const bool small = kops->size <= 4;
            switch (kops->kind) {
                case ValueKind::signed_integer: {
                    int64_t k = 0;
                    std::from_chars(key.data(), key.data() + key.size(), k);
                    if (key_flags & Fixed) {
                        pb_tag(out, 1, small ? PbWire::i32 : PbWire::i64);
                        small ? pb_fixed32(out, uint32_t(int32_t(k))) : pb_fixed64(out, uint64_t(k));
                    } else {
                        pb_tag(out, 1, PbWire::varint);
                        pb_varint(out, (key_flags & Zigzag) ? pb_zigzag(k) : uint64_t(k));
                    }
                    break;
                }
                case ValueKind::unsigned_integer: {
                    uint64_t k = 0;
                    std::from_chars(key.data(), key.data() + key.size(), k);
                    if (key_flags & Fixed) {
                        pb_tag(out, 1, small ? PbWire::i32 : PbWire::i64);
                        small ? pb_fixed32(out, uint32_t(k)) : pb_fixed64(out, k);
                    } else {
                        pb_tag(out, 1, PbWire::varint);
                        pb_varint(out, k);
                    }
                    break;
                }
                case ValueKind::boolean:
                    pb_tag(out, 1, PbWire::varint);
                    out += char(key == "true" ? 1 : 0);
                    break;
                default:
                    pb_tag(out, 1, PbWire::len);
                    pb_varint(out, key.size());
                    out.append(key);
            }
        }

        // A map of the library's node containers whose leaf entries run the
        // program's code (a key's to_text, a value's text) is written held
        // (_held_map: each node held, asked before its entry is given, DESIGN
        // 1558); any other map inside its own iteration, where code that
        // erases the entry it stands on or grows the map is core's limit (a
        // map whose values may hold messages, whose frames run inside the
        // walk by calls, a map of std's or the program's own, a key of its
        // own JSON): a hashed map too, whose order is no order and is
        // written in the order of its keys' texts, as protoc's deterministic
        // output and the reading's tests want it. Its entries are staged as
        // they are written, where their bytes begin and their keys' texts,
        // and put in that order once the iteration has ended (_in_key_order);
        // core's sorted iteration gathered the places of every value first,
        // past 16 in plain memory, and the program's code that ran for the
        // entries before one could erase it (DESIGN 1502, round 1)
        bool PbWriter::_map(const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops) {
            struct Ctx {
                PbWriter* w;
                const ValueOps* key;
                const ValueOps* value;
                uint32_t number;
                uint8_t key_flags;
                uint8_t value_flags;
                bool staged;
            };
            // the keys' texts but a string's, an integer's, a boolean's (a
            // text type's, a custom json's to_text), a count and an
            // iteration of a map neither the library's nor std's: the program's
            // code, the counter raised before them and after the iteration
            // (DESIGN 1515, pitfall 35)
            const bool code = !pb_key_runs_no_code(ops->key()) || _anchors.program_container(ops);
            if (code) [[unlikely]] {
                ++_anchors.code;
            }
            const bool staged = ops->hashed && ops->count(p) > 1;
            if (code) [[unlikely]] {
                p = _again(p, where);
            }
            struct Raise {
                Anchors& a;
                bool code;
                ~Raise() {
                    if (code) {
                        ++a.code;
                    }
                }
            } raise{_anchors, code};
            Ctx ctx{this, ops->key(), ops->inner(), f.number, pb_key_flags(f), pb_value_flags(f), staged};
            const size_t entries = _staged.size();
            const size_t keys = _staged_keys.size();
            const size_t from = _out.size();
            const bool leaf = _leaf(ctx.value);
            // values a view's value form gives as leaves (DESIGN 1565): the
            // getter the program's code at every entry, so a map of the
            // library's is held as for a value's text
            bool leaf_form = false;
            if (!leaf && !views.empty()) [[unlikely]] {
                if (const MapperAccessor* vf = pb_value_form(views, ctx.value, false)) {
                    ViewScope plain(views, ctx.value);
                    leaf_form = _leaf(vf->value_ops);
                }
            }
            // a map of std's whose values run the program's code: from
            // copies of its entries made first, in its own order (a hashed
            // one's staged and put in the order of the keys' texts), never
            // on std's own iteration, which would step from a node the code
            // erased (package 1576)
            const bool by_keys = written_by_keys(p, ops, views);
            auto walk_entries = [&](EntryFn fn) {
                return by_keys ? pb_copied_entries(p, ops, &ctx, fn) : ops->for_each_entry_in(p, &ctx, fn, EntryOrder::unsorted);
            };
            if ((leaf_form || (leaf && (ctx.value->kind == ValueKind::text || !pb_key_runs_no_code(ops->key())))) && walked_held(ops)) {
                _held_map(f, p, where, ops, staged);
                if (staged) {
                    _in_key_order(entries, keys, from);
                }
                return false;
            }
            if (leaf) {
                walk_entries([](void* c, std::string_view key, const void* v) {
                    auto* x = static_cast<Ctx*>(c);
                    if (x->staged) {
                        x->w->_stage_entry(key);
                    }
                    TextBlock& out = x->w->_out;
                    pb_tag(out, x->number, PbWire::len);
                    x->w->_nested([&] {
                        if (x->w->watch_utf8 && x->key->kind == ValueKind::string) [[unlikely]] {
                            x->w->_watch(key);
                        }
                        pb_key_field(out, x->key, x->key_flags, key);
                        (void)x->w->_put(2, v, AnchorAt{}, x->value, x->value_flags, true);
                    });
                    return true;
                });
                if (staged) {
                    _in_key_order(entries, keys, from);
                }
                return false;
            }
            // values that may hold messages: by calls, the frames an entry's
            // value opens run inside the iteration, the stack left asked
            // first (DESIGN 1480, 1502); an entry whose value opens no frame
            // costs none. What the field owes is held aside meanwhile
            if (sgcl::detail::stack_low()) {
                throw std::invalid_argument("protobuf: messages nested too deep for the thread's stack (in a set, a map or a list, written by calls)");
            }
            if (walked_held(ops) && !by_keys && (code || value_runs_code(ctx.value, views))) {
                // a map of the library's node containers whose entries'
                // writing may run the program's code: each entry's node
                // held, never the map's own iteration, which would step from
                // a node the code erased (package 1576); one whose entries
                // run none keeps its own iteration, its frame and its stack
                // a level
                _held_messages(f, p, where, ops, staged);
                if (staged) {
                    _in_key_order(entries, keys, from);
                }
                return false;
            }
            const Owed outer = _owed;
            _owed = Owed{};
            walk_entries([](void* c, std::string_view key, const void* v) {
                auto* x = static_cast<Ctx*>(c);
                PbWriter* w = x->w;
                if (x->staged) {
                    w->_stage_entry(key);
                }
                pb_tag(w->_out, x->number, PbWire::len);
                const size_t at = w->_out.size();
                w->_out.push_back(0);
                if (w->watch_utf8 && x->key->kind == ValueKind::string) [[unlikely]] {
                    w->_watch(key);
                }
                pb_key_field(w->_out, x->key, x->key_flags, key);
                const size_t base = w->_stack.size();
                const size_t opens = w->_opens.size();
                if (w->_put(2, v, AnchorAt{}, x->value, x->value_flags, true)) {   // the stack-left net above (DESIGN 1502)
                    // its frames on top: the entry's length closed by the
                    // first, which ends last, after theirs
                    w->_open_at(opens, at);
                    ++w->_stack.at(base).closes;
                    w->_run(base);
                } else {
                    w->_settle_owed();
                    w->_close_at(at);
                }
                return true;
            });
            _owed = outer;
            if (staged) {
                _in_key_order(entries, keys, from);
            }
            return false;
        }

        SGCL_NOINLINE void PbWriter::_held_map(const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops, bool staged) {
            // every entry's node held from the start (held_begin); before
            // an entry is given, the map found again where the program's
            // code ran since (gone: a std::logic_error) and the node asked
            // whether it is still linked (erased meanwhile: passed over, its
            // key and value never read); a key's text the program's
            // (to_text) asked first, the counter raised before it, and the
            // node again after it; a value's text (to_text) raises the
            // counter, the map found again before the next entry. A map
            // whose values may hold messages is not held (_map): their
            // frames run inside the walk, by calls, and the held walk's
            // state on every level of maps inside one another would pass the
            // depth a small stack keeps (DESIGN 1502, 1558)
            const ValueOps* key = ops->key();
            const ValueOps* value = ops->inner();
            const uint32_t number = f.number;
            const uint8_t key_flags = pb_key_flags(f);
            const uint8_t value_flags = pb_value_flags(f);
            // what the field owes held aside: a value form's plain view, which
            // _put owes, taken back after each entry (DESIGN 1565)
            const Owed outer = _owed;
            _owed = Owed{};
            // _again at every entry: its test of the counter is the flag
            (void)walk_held(_held_store, p, ops, true, &_anchors.code, [&](const void* q) {
                return _again(q, where);
            }, [] {
                _gone();
            }, [&](std::string_view k, const void* v, const void*, const void*) {
                if (staged) {
                    _stage_entry(k);
                }
                pb_tag(_out, number, PbWire::len);
                if (value->kind == ValueKind::text) [[unlikely]] {
                    ++_anchors.code;   // its to_text, the program's code: the map found again before the next entry
                }
                _nested([&] {
                    if (watch_utf8 && key->kind == ValueKind::string) [[unlikely]] {
                        _watch(k);
                    }
                    pb_key_field(_out, key, key_flags, k);
                    (void)_put(2, v, AnchorAt{}, value, value_flags, true);
                });
                _settle_owed();
                return true;
            });
            _owed = outer;
        }

        SGCL_NOINLINE void PbWriter::_held_messages(const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops, bool staged) {
            // every entry's node held from the start (walk_held), each value
            // kept by an anchor of its node (Anchors::Held), its frames run
            // inside the walk, by calls: the entry's length closed by the
            // first, which ends last
            const ValueOps* key = ops->key();
            const ValueOps* value = ops->inner();
            const uint32_t number = f.number;
            const uint8_t key_flags = pb_key_flags(f);
            const uint8_t value_flags = pb_value_flags(f);
            const Owed outer = _owed;
            _owed = Owed{};
            const size_t mark = _anchors.size();
            const size_t held = _anchors.push(where, p, Anchors::Held, ops, 0, nullptr);
            (void)walk_held(_held_store, p, ops, true, &_anchors.code, [&](const void* q) {
                return _again(q, where);
            }, [] {
                _gone();
            }, [&](std::string_view k, const void* v, const void* node, const void*) {
                _anchors.truncate(held + 1);
                _anchors.set(held, reinterpret_cast<uintptr_t>(node), v);
                if (staged) {
                    _stage_entry(k);
                }
                pb_tag(_out, number, PbWire::len);
                const size_t at = _out.size();
                _out.push_back(0);
                if (watch_utf8 && key->kind == ValueKind::string) [[unlikely]] {
                    _watch(k);
                }
                pb_key_field(_out, key, key_flags, k);
                const size_t base = _stack.size();
                const size_t opens = _opens.size();
                if (_put(2, v, AnchorAt{held, 0}, value, value_flags, true)) {
                    _open_at(opens, at);
                    ++_stack.at(base).closes;
                    _run(base);
                } else {
                    _settle_owed();
                    _close_at(at);
                }
                return true;
            });
            _anchors.truncate(mark);
            _owed = outer;
        }

        void PbWriter::_in_key_order(size_t staged, size_t keys, size_t from) {
            // each entry's bytes end where the next one's begin: an entry is
            // whole when the next is staged (its frames ran inside the
            // iteration, its length closed), and a length closed long moved
            // only the bytes after its own place
            const size_t end = _out.size();
            const size_t n = _staged.size() - staged;
            for (size_t i = staged; i < _staged.size(); ++i) {
                _staged[i].size = (i + 1 < _staged.size() ? _staged[i + 1].at : end) - _staged[i].at;
            }
            if (n > 1) {
                const char* texts = _staged_keys.data();
                std::sort(_staged.begin() + std::ptrdiff_t(staged), _staged.end(), [texts](const StagedEntry& a, const StagedEntry& b) noexcept {
                    return std::string_view(texts + a.key_at, a.key_size) < std::string_view(texts + b.key_at, b.key_size);
                });
                // the entries copied in that order after the map's bytes,
                // then moved over them
                const size_t total = end - from;
                _out.append(total, '\0');
                char* d = _out.mutable_data();
                size_t to = end;
                for (size_t i = staged; i < _staged.size(); ++i) {
                    copy_bytes(d + to, d + _staged[i].at, _staged[i].size);
                    to += _staged[i].size;
                }
                copy_bytes(d + from, d + end, total);
                _out.truncate(end);
            }
            _staged.resize(staged);
            _staged_keys.truncate(keys);
        }

        auto PbReader::path() const -> std::string {
            std::string s;
            for (const auto& p : _path) {
                s += '/';
                s += p;
            }
            return s;
        }

        constinit bool pb_general_index = false;
        constinit TestCount pb_general_indexed;
        constinit TestCount pb_general_steps;
        constinit TestCount pb_pointer_holds;
        constinit TestCount pb_holds_decided;

        // The numbers of t sorted into ix (stable, an insertion sort: a
        // type's fields usually come in order, and std::stable_sort takes a
        // buffer from the heap on some libraries; once a table and call, its
        // cost a type's fields squared where they are described against the
        // order of their numbers), no dense table yet
        void PbReader::_sort_numbers(const MapperTable& t, PbIndex& ix) {
            auto& numbers = ix.numbers;
            numbers.clear();
            ix.dense.clear();
            ix.dense_done = false;
            for (size_t i = 0; i < t.size(); ++i) {
                const MapperEntry& f = t[i];
                if (f.flags & NoSet) {
                    continue;   // a field the view does not write: its occurrences unknown
                }
                if (f.number) {
                    numbers.push_back(PbNumber{f.number, int32_t(i), -1});
                }
                for (uint32_t a = f.numbers_count; a-- > 0;) {
                    numbers.push_back(PbNumber{FieldAccess::alternative_number(t, f, a), int32_t(i), int32_t(a)});
                }
            }
            for (size_t i = 1; i < numbers.size(); ++i) {
                const auto x = numbers[i];
                size_t j = i;
                for (; j > 0 && numbers[j - 1].number > x.number; --j) {
                    numbers[j] = numbers[j - 1];
                }
                numbers[j] = x;
            }
        }

        // The dense table of ix, where it is compact (DenseNumbers,
        // DenseSlack): each number below its size the table has, the first
        // of its run (the one lower_bound finds)
        void PbReader::_dense_numbers(PbIndex& ix) {
            ix.dense_done = true;
            const auto& numbers = ix.numbers;
            if (numbers.empty()) {
                return;
            }
            const uint32_t top = numbers[numbers.size() - 1].number;   // sorted: the largest last
            const uint32_t size = top < DenseNumbers ? top + 1 : DenseNumbers;
            if (size > 4 * numbers.size() + DenseSlack) {
                return;   // sparse numbers: the search over them
            }
            ix.dense.assign(size, PbNumber{0, -1, -1});
            for (size_t k = numbers.size(); k-- > 0;) {
                if (numbers[k].number < size) {
                    ix.dense[numbers[k].number] = numbers[k];   // from the back: the first of a run written last
                }
            }
            for (uint32_t k = 0; k < size; ++k) {
                ix.dense[k].number = k;
            }
        }

        auto PbReader::_index_of(const MapperTable& t, PbScratch& scratch, bool per_object) -> const PbIndex& {
            PbIndex& own = scratch.own;
            if (per_object) [[unlikely]] {
                // its object's own table, made again each message
                own.table = nullptr;
                _sort_numbers(t, own);
                own.dense_done = true;
                scratch.index = &own;
                return own;
            }
            // the table this depth read last: from its second message, its
            // dense table
            if (scratch.index && scratch.index->table == &t) [[likely]] {
                if (scratch.index == &own && !own.dense_done) [[unlikely]] {
                    _dense_numbers(own);
                }
                return *scratch.index;
            }
            for (const auto& x : _indexes) {
                if (x->table == &t) {
                    scratch.index = x.get();
                    return *x;
                }
            }
            if (std::find(_met.begin(), _met.end(), &t) == _met.end()) {
                // the table's first message of the call: its numbers in the
                // depth's own index, no dense table, nothing allocated for a
                // type of 16 numbers or fewer
                _met.push_back(&t);
                own.table = &t;
                _sort_numbers(t, own);
                scratch.index = &own;
                return own;
            }
            // met before at another place: an index of the call's own
            _indexes.push_back(std::make_unique<PbIndex>());
            PbIndex* ix = _indexes.back().get();
            ix->table = &t;
            _sort_numbers(t, *ix);
            _dense_numbers(*ix);
            scratch.index = ix;
            return *ix;
        }

        bool PbReader::_fail(errc code, const uint8_t* at, std::string words) {
            if (!failure) {
                failure = error(code, uint64_t(at - _begin), string(words));
            }
            return false;
        }

        bool PbReader::_read_varint(const uint8_t*& p, const uint8_t* end, uint64_t& v) {
            v = 0;
            const uint8_t* start = p;
            if (end - p >= 10) [[likely]] {
                // ten bytes there: no test of the end a byte (package 1242)
                for (int shift = 0; shift < 63; shift += 7) {
                    const uint8_t b = *p++;
                    v |= uint64_t(b & 0x7F) << shift;
                    if (!(b & 0x80)) {
                        return true;
                    }
                }
                const uint8_t b = *p++;   // the tenth: bit 63 alone, as the loop below reads it
                if (b > 1) {
                    return _fail(errc::out_of_range, start, "a varint past 64 bits");
                }
                v |= uint64_t(b) << 63;
                return true;
            }
            for (int shift = 0; shift < 70; shift += 7) {
                if (p == end) {
                    return _fail(errc::unexpected_end, start, "a varint cut short");
                }
                const uint8_t b = *p++;
                if (shift == 63 && b > 1) {
                    return _fail(errc::out_of_range, start, "a varint past 64 bits");
                }
                v |= uint64_t(b & 0x7F) << shift;
                if (!(b & 0x80)) {
                    return true;
                }
            }
            return _fail(errc::out_of_range, start, "a varint past ten bytes");
        }

        bool PbReader::_one(const uint8_t*& p, const uint8_t* end, PbOccurrence& o) {
            {
                o.start = p;
                uint64_t tag = 0;
                if (p < end && *p < 0x80) [[likely]] {
                    tag = *p++;   // a tag of one byte: field numbers to 15
                } else if (!_read_varint(p, end, tag)) {
                    return false;
                }
                if (tag >> 3 == 0 || tag >> 3 > 536870911) {
                    return _fail(errc::syntax, o.start, "a field number of 0 or past 2^29 - 1");
                }
                o.number = uint32_t(tag >> 3);
                o.wire = PbWire(tag & 7);
                switch (o.wire) {
                    case PbWire::varint:
                        if (p < end && *p < 0x80) [[likely]] {
                            o.varint = *p++;
                        } else if (!_read_varint(p, end, o.varint)) {
                            return false;
                        }
                        break;
                    case PbWire::i64:
                        if (end - p < 8) {
                            return _fail(errc::unexpected_end, o.start, "a fixed64 cut short");
                        }
                        for (int k = 7; k >= 0; --k) {
                            o.varint = o.varint << 8 | p[k];
                        }
                        p += 8;
                        break;
                    case PbWire::i32:
                        if (end - p < 4) {
                            return _fail(errc::unexpected_end, o.start, "a fixed32 cut short");
                        }
                        for (int k = 3; k >= 0; --k) {
                            o.varint = o.varint << 8 | p[k];
                        }
                        p += 4;
                        break;
                    case PbWire::len: {
                        uint64_t n = 0;
                        if (p < end && *p < 0x80) [[likely]] {
                            n = *p++;
                        } else if (!_read_varint(p, end, n)) {
                            return false;
                        }
                        if (n > uint64_t(end - p)) {
                            return _fail(errc::unexpected_end, o.start, "a length past the end of the message");
                        }
                        o.data = p;
                        o.size = size_t(n);
                        p += n;
                        break;
                    }
                    case PbWire::sgroup: {
                        // a group of proto2: skipped whole to its end
                        if (!_skip_group(p, end, o.number, 0)) {
                            return false;
                        }
                        break;
                    }
                    default:
                        return _fail(errc::syntax, o.start, "a wire type of 4 (a group's end without its start), 6 or 7");
                }
                o.end = p;
            }
            return true;
        }

        bool PbReader::_wire_failed(const PbOccurrence& o, PbWire w) {
            return _fail(errc::type_mismatch, o.start, "a field of wire type " + std::to_string(int(o.wire)) + " where " + std::to_string(int(w)) + " belongs");
        }

        // An enumeration's value its signed reading refused (PbReader::_scalar):
        // its type is unsigned, and the value is the unsigned number the
        // writer wrote (PbWriter::_scalar: the underlying value, never
        // sign-extended), set when the type holds it whole: an 8-bit type's
        // 200 is 200. A varint past the type's range (a negative int32 of
        // another writer, sign-extended) stays refused. Out of line: the
        // signed reading stays as small as it was (DESIGN 1565, round 4)
        static SGCL_NOINLINE bool pb_unsigned_enum(void* p, const ValueOps* ops, uint8_t flags, uint64_t v) {
            uint64_t u = v;
            if (flags & Zigzag) {
                if (ops->size <= 4) {
                    if (v >> 32) {
                        return false;   // a sint32's zigzag never passes 32 bits
                    }
                    u = uint64_t(uint32_t(int32_t(uint32_t(v) >> 1) ^ -int32_t(uint32_t(v) & 1)));
                } else {
                    u = uint64_t(pb_unzigzag(v));
                }
            }
            if (ops->size < 8 && u >> (8 * ops->size)) {
                return false;
            }
            return ops->set_uint(p, u);
        }

        bool PbReader::_scalar(void* p, const ValueOps* ops, uint8_t flags, const PbOccurrence& o, uint64_t v) {
            switch (ops->kind) {
                case ValueKind::boolean:
                    ops->set_bool(p, v != 0);
                    return true;
                case ValueKind::signed_integer:
                case ValueKind::enumeration: {
                    int64_t x;
                    if (flags & Zigzag) {
                        x = ops->size <= 4 ? int64_t(int32_t(uint32_t(v) >> 1) ^ -int32_t(uint32_t(v) & 1)) : pb_unzigzag(v);
                    } else if (ops->size <= 4) {
                        x = int64_t(int32_t(uint32_t(v)));   // the low 32 bits, as protobuf truncates
                    } else {
                        x = int64_t(v);
                    }
                    if (ops->size < 4) {
                        x = ops->size == 1 ? int64_t(int8_t(x)) : int64_t(int16_t(x));
                    }
                    if (!ops->set_int(p, x)) {
                        // narrowed to its width, a signed type holds every
                        // value: refused, the enumeration's type is unsigned
                        // and the value at or past half its range
                        if (ops->kind == ValueKind::enumeration && pb_unsigned_enum(p, ops, flags, v)) [[unlikely]] {
                            return true;
                        }
                        return _fail(errc::out_of_range, o.start, "a value out of the field's range");
                    }
                    return true;
                }
                case ValueKind::unsigned_integer: {
                    uint64_t x = v;
                    if (ops->size < 8) {
                        x &= (uint64_t(1) << (8 * ops->size)) - 1;
                    }
                    ops->set_uint(p, x);
                    return true;
                }
                case ValueKind::floating:
                    if (ops->size == 4) {
                        float f;
                        const uint32_t b = uint32_t(v);
                        std::memcpy(&f, &b, 4);
                        ops->set_double(p, double(f));
                    } else {
                        double d;
                        std::memcpy(&d, &v, 8);
                        ops->set_double(p, d);
                    }
                    return true;
                default:
                    return _fail(errc::type_mismatch, o.start, "a scalar where the field is " + std::string(ops->name));
            }
        }

        // A program's own sequence of bytes runs the program's code where core
        // fills it (its clear, then its push_back a byte at a time): the
        // counter raised around core's call, and the container found again in
        // each call of core's more, after the clear and after each byte added,
        // the last before a container that is not filled in place is assigned
        // (DESIGN 1515, round 2). A program's own block of bytes in one
        // block (its resize, data() and size() its code) is set at once by
        // core's checked form, at an anchor or at none (DESIGN 1564): the
        // container found again after each of its three calls, before core
        // copies into it; a resize that leaves fewer bytes than were read is
        // refused (type_mismatch), nothing copied. Core's plain one-call copy
        // stays for the library's and std's blocks, which run no code of the
        // program. One test a value; the counter raised around the call all
        // the same, for the places kept above
        bool PbReader::_bytes(void* p, AnchorAt where, const ValueOps* ops, const PbOccurrence& o) {
            struct Ctx {
                const uint8_t* at;
                size_t left;
                PbReader* r;
                void* p;            // the container, where core holds it
                AnchorAt where;
                bool code;          // a program's own sequence: its clear and its adding the program's code
            } ctx{o.data, o.size, this, p, where, false};
            if (ops->kind == ValueKind::fixed) {
                if (o.size != ops->fixed_count) {
                    return _fail(errc::type_mismatch, o.start, "bytes of another length than the field's " + std::to_string(ops->fixed_count));
                }
                for (size_t i = 0; i < o.size; ++i) {
                    const ValueOps* e = nullptr;
                    *static_cast<std::byte*>(ops->element(p, i, &e)) = std::byte(o.data[i]);
                }
                return true;
            }
            ctx.code = _anchors.program_container(ops);
            if (ctx.code) [[unlikely]] {
                _ran();
            }
            bool ok = true;
            if (ctx.code && ops->assign_bytes_checked) [[unlikely]] {
                // a program's own block: set at once, the test after each of
                // its resize, data() and size()
                struct Look {
                    PbReader* r;
                    void* p;
                    AnchorAt where;
                } look{this, p, where};
                if (!ops->assign_bytes_checked(p, o.data, o.size, &look, [](void* c) {
                        auto& x = *static_cast<Look*>(c);
                        x.r->_ran();
                        x.r->_stays(x.p, x.where);   // gone: std::logic_error
                        return true;
                    })) {
                    return _fail(errc::type_mismatch, o.start, "bytes past what the field's type holds (its resize left fewer than " + std::to_string(o.size) + ")");
                }
            } else if (ops->assign_bytes && !ctx.code) {
                ops->assign_bytes(p, o.data, o.size);   // the library's or std's block: no code of the program, set at once
            } else {
                ok = ops->read_elements(p, &ctx, [](void* c) {
                    auto* x = static_cast<Ctx*>(c);
                    if (x->code) [[unlikely]] {
                        // the program's own sequence's clear before the first
                        // call, its push_back of the byte before at every other
                        x->r->_ran();
                        x->r->_stays(x->p, x->where);
                    }
                    return x->left > 0;
                }, [](void* c, void* e) {
                    auto* x = static_cast<Ctx*>(c);
                    *static_cast<std::byte*>(e) = std::byte(*x->at++);
                    --x->left;
                    return true;
                }, ctx.code ? +[](void* c) {
                    // core's test after the program's code no more() follows
                    // (its sequence built apart or gathered; DESIGN 1568)
                    auto* x = static_cast<Ctx*>(c);
                    x->r->_ran();
                    x->r->_stays(x->p, x->where);
                    return true;
                } : nullptr);
            }
            if (ctx.code) [[unlikely]] {
                _ran();
            }
            return ok;
        }

        bool PbReader::_packed_element(const uint8_t*& q, const uint8_t* end, uint32_t number, PbWire w, PbOccurrence& e) {
            e.number = number;
            e.wire = w;
            e.start = q;
            if (w == PbWire::varint) {
                if (q < end && *q < 0x80) [[likely]] {
                    e.varint = *q++;
                } else if (!_read_varint(q, end, e.varint)) {
                    return false;
                }
            } else {
                const int n = w == PbWire::i32 ? 4 : 8;
                if (end - q < n) {
                    return _fail(errc::unexpected_end, q, "a packed field cut short");
                }
                for (int b = n - 1; b >= 0; --b) {
                    e.varint = e.varint << 8 | q[b];
                }
                q += n;
            }
            e.end = q;
            return true;
        }

        void PbReader::_key_text(const ValueOps* kops, uint8_t key_flags, uint32_t key, std::string& out) {
            if (key == PbNone) {
                out = pb_default_key(kops);
                return;
            }
            const PbOccurrence part = _at(key);
            const bool small = kops->size <= 4;
            switch (kops->kind) {
                case ValueKind::signed_integer: {
                    int64_t x;
                    if (key_flags & Fixed) {
                        x = small ? int64_t(int32_t(uint32_t(part.varint))) : int64_t(part.varint);
                    } else if (key_flags & Zigzag) {
                        // sint32: the low 32 bits taken, then unzigzagged, as a field's and protoc's
                        x = small ? int64_t(int32_t(uint32_t(part.varint) >> 1) ^ -int32_t(uint32_t(part.varint) & 1)) : pb_unzigzag(part.varint);
                    } else {
                        x = small ? int64_t(int32_t(uint32_t(part.varint))) : int64_t(part.varint);
                    }
                    out = std::to_string(x);
                    return;
                }
                case ValueKind::unsigned_integer:
                    out = std::to_string(small ? uint64_t(uint32_t(part.varint)) : part.varint);   // the low 32 bits, as protobuf truncates
                    return;
                case ValueKind::boolean:
                    out = part.varint != 0 ? "true" : "false";
                    return;
                default:
                    out.assign(reinterpret_cast<const char*>(part.data), part.size);
            }
        }

        // A group skipped whole, the groups inside it too: by a stack of the
        // groups open (their numbers and where each began), not a call a
        // group; each error at the start of the group it is in
        bool PbReader::_skip_group(const uint8_t*& p, const uint8_t* end, uint32_t number, uint32_t depth) {
            if (depth > _o.max_depth) {
                return _fail(errc::depth_limit, p, "groups nested too deep");
            }
            const size_t base = _groups.size();
            _groups.emplace_back(number, p);
            auto failed = [&](errc code, const char* words) {
                const uint8_t* start = _groups.back().second;
                _groups.resize(base);
                return _fail(code, start, words);
            };
            while (p < end) {
                uint64_t tag = 0;
                if (!_read_varint(p, end, tag)) {
                    _groups.resize(base);
                    return false;
                }
                uint64_t v = 0;
                switch (PbWire(tag & 7)) {
                    case PbWire::varint:
                        if (!_read_varint(p, end, v)) {
                            _groups.resize(base);
                            return false;
                        }
                        break;
                    case PbWire::i64:
                        if (end - p < 8) {
                            return failed(errc::unexpected_end, "a group cut short");
                        }
                        p += 8;
                        break;
                    case PbWire::i32:
                        if (end - p < 4) {
                            return failed(errc::unexpected_end, "a group cut short");
                        }
                        p += 4;
                        break;
                    case PbWire::len:
                        if (!_read_varint(p, end, v)) {
                            _groups.resize(base);
                            return false;
                        }
                        if (v > uint64_t(end - p)) {
                            return failed(errc::unexpected_end, "a group cut short");
                        }
                        p += v;
                        break;
                    case PbWire::sgroup:
                        // a group inside: its depth the open ones' count
                        if (depth + (_groups.size() - base) > _o.max_depth) {
                            _groups.resize(base);
                            return _fail(errc::depth_limit, p, "groups nested too deep");
                        }
                        _groups.emplace_back(uint32_t(tag >> 3), p);
                        break;
                    case PbWire::egroup:
                        if (uint32_t(tag >> 3) != _groups.back().first) {
                            return failed(errc::syntax, "a group ended by the end of another");
                        }
                        _groups.pop_back();
                        if (_groups.size() == base) {
                            return true;
                        }
                        break;
                    default:
                        return failed(errc::syntax, "a wire type of 6 or 7");
                }
            }
            return failed(errc::unexpected_end, "a group without its end");
        }

        // --- the reader's frames (DESIGN 1227) ---

        // A kind the walk below needs not look into: a value of its own,
        // which runs the program's code only by its node's flags
        static SGCL_INLINE_HOT bool pb_plain_kind(ValueKind k) noexcept {
            switch (k) {
                case ValueKind::boolean:
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating:
                case ValueKind::enumeration:
                case ValueKind::string:
                    return true;
                default:
                    return false;
            }
        }

        // Why a record's table counts as the program's code in the walk
        // below, its entries looked at in one pass: one of a plain kind
        // judged where it is met, every other put on todo to look into (the
        // white-box header says more; package 1242, round 2)
        PbTableCode pb_table_entries(const MapperTable* t, PbPending& todo) noexcept {
            if (!t) {
                return PbTableCode::no_table;
            }
            if (!t->plain) {
                return PbTableCode::not_plain;
            }
            for (const MapperEntry& f : *t) {
                if (f.flags & NoSet) {
                    continue;   // read as an unknown field
                }
                if (f.flags & Viewed) {
                    return PbTableCode::viewed;   // a view of the entry's own, which a plain table does not see
                }
                const ValueOps* e = f.ops;
                if (e->calls_program || e->read_calls_program) {
                    return PbTableCode::entry_code;
                }
                if (pb_plain_kind(e->kind)) {
                    continue;
                }
                if (todo.size() == PbPendingMost) {
                    return PbTableCode::past_bound;   // counted as code
                }
                todo.push_back(e);
            }
            return PbTableCode::none;
        }

        PbTableCode pb_table_code(const MapperTable* t) noexcept {
            PbPending todo;
            return pb_table_entries(t, todo);
        }

        // Whether reading into a value of ops may run code of the program
        // anywhere (DESIGN 1609): a walk over the type's graph, iterative,
        // each record's table once, through the inner type of an optional, a
        // pointer, a sequence, a fixed array, a set and a map (bytes aside)
        // and through every entry of a record the reader writes. Code is a
        // node whose writing or reading may call the program
        // (calls_program: a set's or a map's hash, equality or order of the
        // program's, run at each insert, a key of the program's text, a
        // program's own container; read_calls_program as well), a record
        // described object by object, without a default view or whose table
        // is not plain (a setter, a value form, a type of its fields with
        // the program's code), an entry under a view of its own, and every
        // kind but a boolean, an integer, a
        // floating number, an enumeration and the library's string: a text
        // type of the program, a tuple, a variant, a json value and what
        // this walk does not know count as code. A merge into objects the
        // target already holds reads the same types, and so does a oneof (a
        // variant: code), a map's value and an optional's. Not seen: a
        // described type's constructor, move and destructor, which core
        // counts as no code and PointerOps::emplace runs; one that changes
        // the value being read is the limit the pages of decode state
        // (DESIGN 1609, points 6 and 7)
        //
        // Bounded: past PbCodeTables tables or PbPendingMost entries waiting
        // the answer is "code" and the holds are taken (a superset), so the
        // walk costs at most a constant a call and its lists stay inline
        static constexpr size_t PbCodeTables = 16;

        static bool pb_reaches_code(const ValueOps* top) {
            PbPending todo;
            sgcl::detail::SmallVector<const MapperTable*, PbCodeTables> seen;
            todo.push_back(top);
            while (!todo.empty()) {
                const ValueOps* ops = todo[todo.size() - 1];
                todo.resize(todo.size() - 1);
                while (ops) {
                    if (ops->calls_program || ops->read_calls_program) {
                        return true;
                    }
                    const ValueOps* next = nullptr;
                    switch (ops->kind) {
                        case ValueKind::optional:
                        case ValueKind::pointer:
                        case ValueKind::sequence:
                        case ValueKind::fixed:
                        case ValueKind::set:
                        case ValueKind::map:
                            if (!ops->bytes) {
                                next = ops->inner();
                                if (!next) {
                                    return true;   // no inner type to look at: open
                                }
                            }
                            break;
                        case ValueKind::record: {
                            if (ops->per_object || !ops->default_view) {
                                return true;
                            }
                            const MapperTable* t = ops->default_view(nullptr, nullptr);
                            if (t && std::find(seen.begin(), seen.end(), t) != seen.end()) {
                                break;   // looked into already
                            }
                            if (seen.size() == PbCodeTables) {
                                return true;   // past the bound: counted as code
                            }
                            if (pb_table_entries(t, todo) != PbTableCode::none) {
                                return true;
                            }
                            seen.push_back(t);
                            break;
                        }
                        default:
                            if (!pb_plain_kind(ops->kind)) {
                                return true;
                            }
                            break;
                    }
                    ops = next;
                }
            }
            return false;
        }

        void PbReader::_decide_holds() {
            _holds_pointed = pb_reaches_code(_call_ops) ? HoldsTaken : HoldsSkipped;
            if (pb_holds_decided.armed.load(std::memory_order_relaxed)) [[unlikely]] {
                pb_holds_decided.count.fetch_add(1, std::memory_order_relaxed);
            }
        }

        bool PbReader::message(void* p, const ValueOps* ops, const uint8_t* at, const uint8_t* end, uint32_t depth) {
            // a view in force: the holds taken; else whether the call's type
            // reaches code of the program is decided at the first pointer
            // met (DESIGN 1609)
            _holds_pointed = views.empty() ? HoldsUndecided : HoldsTaken;
            _call_ops = ops;
            const size_t base = _stack.size();
            if (!_open_message(p, AnchorAt{}, ops, nullptr, 0, at, end, depth)) {
                return false;
            }
            return _run(base);
        }

        auto PbReader::_push(uint8_t kind, uint32_t depth) -> Frame& {
            Frame& fr = _stack.push();
            fr.kind = kind;
            fr.depth = depth;
            fr.begin = _begin;
            fr.end = _end;
            fr.next = 0;
            fr.open = false;
            fr.alt_value = nullptr;
            fr.staged = nullptr;
            fr.olds = SIZE_MAX;
            fr.old_count = 0;
            fr.acts = _owed;
            _owed = 0;
            return fr;
        }

        bool PbReader::_run(size_t base) {
            while (_stack.size() > base) {
                if (!_step(_stack.top())) {
                    return false;
                }
            }
            return true;
        }

        void PbReader::_under(size_t base) noexcept {
            const size_t top = _stack.size() - 1;
            if (top == base) {
                return;
            }
            const Frame last = _stack.at(top);
            for (size_t k = top; k > base; --k) {
                _stack.at(k) = _stack.at(k - 1);
            }
            _stack.at(base) = last;
        }

        void PbReader::_act(uint8_t kind, const MapperAccessor* a, void* object, void* value, const uint8_t* at, AnchorAt where) {
            _acts.push_back(Act{a, object, where, value, at, _held.size(), kind});
            ++_owed;
        }

        void* PbReader::_hold(tracked_ptr<const void> owner, void* p) {
            if (!p && pb_pointer_holds.armed.load(std::memory_order_relaxed)) [[unlikely]] {
                pb_pointer_holds.count.fetch_add(1, std::memory_order_relaxed);   // _hold_pointed's (a setter's value comes with its place)
            }
            _act(AHeld, nullptr, nullptr, nullptr, nullptr);
            _held.push_back(owner);
            return p;
        }

        void PbReader::_gone() {
            throw std::logic_error(
                "protobuf::decode: the program's code (a setter, a value form, a text, a describe, a key's text, a sequence of its own) emptied an optional or "
                "switched a variant while its value was read, and the value being read is gone");
        }

        AnchorAt PbReader::_anchor(AnchorAt where, const void* holder, uint8_t kind, const ValueOps* ops, size_t index, const void* place) {
            const size_t k = _anchors.push(where, holder, kind, ops, index, place);
            _acts.push_back(Act{nullptr, nullptr, AnchorAt{}, nullptr, nullptr, k, AAnchor});
            ++_owed;
            return AnchorAt{k, 0};
        }

        bool PbReader::_shallow(const ValueOps* in) {
            // a record of a table made once, no view in force, every field
            // it writes flat and its own (no setter, no view, no oneof): its
            // message reads every field in place, in its call, and opens no
            // frame at any depth
            if (in->kind != ValueKind::record || in->per_object || !in->default_view || !views.empty()) {
                return false;
            }
            const MapperTable* t = in->default_view(nullptr, nullptr);
            if (!t || t->value_form) {
                return false;
            }
            for (size_t i = 0; i < t->size(); ++i) {
                const MapperEntry& f = (*t)[i];
                if (!(f.flags & NoSet) && ((f.flags & (SetsThrough | Viewed)) || f.numbers_count || !_flat(f.ops))) {
                    return false;
                }
            }
            return true;
        }

        void PbReader::_hold_under(const tracked_ptr<const void>& owner, size_t acts, size_t held) {
            // where _hold would have put it before the acts at acts and up:
            // the owners those let go of lie one place higher, so do their marks
            // (every one at least held: nothing above them was let go of below it)
            for (size_t k = acts; k < _acts.size(); ++k) {
                ++_acts[k].mark;
            }
            _acts.insert(_acts.begin() + std::ptrdiff_t(acts), Act{nullptr, nullptr, AnchorAt{}, nullptr, nullptr, held, AHeld});
            _held.insert(_held.begin() + std::ptrdiff_t(held), owner);
            ++_owed;
        }

        bool PbReader::_settle_acts() {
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
                            return _fail(errc::invalid_value, a.at, refused.empty() ? std::string("the value was refused") : refused);
                        }
                        break;
                    }
                    case AView:
                        views.pop();
                        break;
                    case APath:
                        _path.pop_back();
                        break;
                    case AAnchor:
                        _anchors.truncate(a.mark);
                        break;
                    default:
                        // what was held above it let go of by its own acts,
                        // settled before it (_hold_under keeps the marks so)
                        assert(_held.size() == a.mark + 1);
                        while (_held.size() > a.mark) {
                            _held.pop_back();
                        }
                        break;
                }
            }
            return true;
        }

        bool PbReader::_stack_left(const uint8_t* at) {
            if (sgcl::detail::stack_low()) {
                return _fail(errc::depth_limit, at, "messages nested too deep for the stack left");
            }
            return true;
        }

        bool PbReader::_open_message(void* p, AnchorAt where, const ValueOps* ops, const uint32_t* mine, size_t count, const uint8_t* at0, const uint8_t* end0, uint32_t depth, ReadTail* tail) {
            struct Range {
                const uint8_t* at;
                const uint8_t* end;
            };
            auto range = [&](size_t i) -> Range {
                if (!mine) {
                    return Range{at0, end0};
                }
                const PbOccurrence o = _at(mine[i]);
                return Range{o.data, o.data + o.size};
            };
            if (!mine) {
                count = 1;
            }
            const uint8_t* at = range(0).at;
            if (depth > _o.max_depth) {
                return _fail(errc::depth_limit, at, "messages nested deeper than " + std::to_string(_o.max_depth));
            }
            // the lists of this depth, kept between the messages read
            // at it: no allocation once they have grown
            PbScratch& scratch = _scratch_at(depth);
            // a type described object by object: its list on the heap
            // too, 2 KB a level on the stack; its describe the program's
            // code, the message found again after it
            if (ops->per_object) [[unlikely]] {
                _ran();
            }
            const MapperTable* t = record_table(p, ops, views, scratch.list);
            p = _again(p, where);
            if (!t) {
                return _fail(errc::unsupported_value, at, no_view_message(ops));
            }
            if (t->value_form && t->value_form->set && !t->count) {
                return _fail(errc::unsupported_value, at, std::string("a value form of ") + ops->type + " where protobuf has a message");
            }
            const MapperTable& fields = *t;
            vector<byte>* unknown = FieldAccess::unknown(fields, p);
            const PbIndex& index = _index_of(fields, scratch, ops->per_object);
            // One walk over the bytes (package 1242): each field's
            // occurrences counted, the unknown ones copied, and each known
            // occurrence's place in the input put in order as it comes while
            // the fields come in the table's order (every field's
            // occurrences after the earlier fields', as an encoder writing
            // in the order of the numbers gives them): then the places lie
            // by field already, each field's in their order. A field that
            // comes after a later one (out of order, a repeated field in
            // pieces, a oneof's alternative after a later field), or a place
            // past the room the depth's list has (its first messages, a
            // message with more fields than the depth read before), ends the
            // placing, the counting goes on, and a second walk puts every
            // place by its field (the general form), the list then grown to
            // the message's count exactly, as before: no growth by doubling
            std::vector<uint32_t>& first = scratch.first;
            if (first.size() < fields.size() + 1) {
                first.resize(fields.size() + 1);
            }
            sgcl::detail::fill_bytes(first.data(), 0, (fields.size() + 1) * sizeof(uint32_t));
            auto& order = scratch.order;
            size_t placed = 0;
            bool in_order = !pb_general_index;
            {
                // the walk's state in locals: the occurrence of a tag, a
                // varint or a length of one byte, and of a fixed value,
                // stepped over here, the rest by _one
                uint32_t* counts = first.data() + 1;
                uint32_t* places = order.data();
                const size_t room = order.size();
                const PbNumber* dense = index.dense.data();
                const size_t dense_size = index.dense.size();
                const uint8_t* const begin = _begin;
                int32_t put = 0;   // the field of the last place put
                for (size_t r = 0; r < count; ++r) {
                    const Range g = range(r);
                    const uint8_t* q = g.at;
                    const uint8_t* const e = g.end;
                    while (q < e) {
                        const uint8_t* const start = q;
                        uint32_t number = 0;
                        bool stepped = false;
                        if (const uint8_t tag = *q; tag < 0x80 && tag >= 8) [[likely]] {   // a field number of 1 to 15 (0 refused by _one)
                            number = uint32_t(tag >> 3);
                            ++q;
                            const size_t left = size_t(e - q);
                            switch (PbWire(tag & 7)) {
                                case PbWire::varint:
                                    stepped = left && *q < 0x80;
                                    q += stepped;
                                    break;
                                case PbWire::len:
                                    if (left && *q < 0x80 && size_t(*q) < left) {
                                        q += size_t(*q) + 1;
                                        stepped = true;
                                    }
                                    break;
                                case PbWire::i64:
                                    if (left >= 8) {
                                        q += 8;
                                        stepped = true;
                                    }
                                    break;
                                case PbWire::i32:
                                    if (left >= 4) {
                                        q += 4;
                                        stepped = true;
                                    }
                                    break;
                                default:
                                    break;
                            }
                        }
                        if (!stepped) [[unlikely]] {
                            q = start;
                            PbOccurrence o{};
                            if (!_one(q, e, o)) {
                                return false;
                            }
                            number = o.number;
                        }
                        const int32_t field = number < dense_size ? dense[number].field : index.of(number).field;
                        if (field >= 0) {
                            ++counts[field];
                            if (in_order) {
                                if (field < put || placed == room) [[unlikely]] {
                                    in_order = false;   // out of order, or past the room an earlier message of the depth left
                                } else {
                                    put = field;
                                    places[placed++] = uint32_t(start - begin);
                                }
                            }
                        } else if (unknown) {
                            const size_t was = unknown->size();
                            const size_t k = size_t(q - start);
                            VectorOverwrite::resize(*unknown, was + k);
                            sgcl::detail::copy_bytes(unknown->data() + was, start, k);
                        }
                    }
                }
            }
            {
                uint32_t* counts = first.data();
                const size_t fn = fields.size();
                for (size_t i = 0; i < fn; ++i) {
                    counts[i + 1] += counts[i];
                }
            }
            if (!in_order) [[unlikely]] {
                // the general form: each occurrence's place in the input, by
                // its field, in their order, from a second walk
                std::vector<uint32_t>& fill = scratch.fill;
                if (order.size() < first[fields.size()]) {
                    order.resize(first[fields.size()]);
                }
                // its work counted in its loops, a step a slot and a step an
                // occurrence placed (pb_general_steps, the tests' counter)
                uint64_t steps = 0;
                fill.resize(fields.size());
                for (size_t k = 0; k < fields.size(); ++k) {
                    fill[k] = first[k];
                    ++steps;
                }
                for (size_t r = 0; r < count; ++r) {
                    const Range g = range(r);
                    (void)_walk(g.at, g.end, [&](const PbOccurrence& o) {   // walked once already: no failure
                        const PbNumber n = index.of(o.number);
                        if (n.field >= 0) {
                            order[fill[size_t(n.field)]++] = uint32_t(o.start - _begin);
                            ++steps;
                        }
                        return true;
                    });
                }
                if (pb_general_indexed.armed.load(std::memory_order_relaxed)) [[unlikely]] {
                    pb_general_indexed.count.fetch_add(1, std::memory_order_relaxed);
                    pb_general_steps.count.fetch_add(steps, std::memory_order_relaxed);
                }
            }
            // the fields read here, as the frame's step reads them: one of
            // scalars and strings whole; one that may hold messages in its
            // place, by a call, InPlace deep at most (DESIGN 1227, round 2),
            // but the message's last given when it is one message (tail).
            // From the first field that opens a frame, or past InPlace, the
            // rest by the message's own frame, under the frames that field
            // opened. What the message owes is held aside meanwhile
            size_t outer = _owed;   // and the names of a chain owed (below)
            _owed = 0;
            const size_t base = _stack.size();
            size_t last = SIZE_MAX;   // the last field given or required: found at the first that may hold messages
            bool opened = false;
            size_t i = 0;
            for (; i < fields.size(); ++i) {
                const MapperEntry& f = fields[i];
                if (f.flags & NoSet) {
                    continue;
                }
                const size_t n = first[i + 1] - first[i];
                if (n == 0) {
                    if (f.flags & Required) {
                        _path.push_back(f.name);
                        return _fail(errc::missing_field, at, "missing field");
                    }
                    continue;
                }
                const uint32_t* mine_i = order.data() + first[i];
                const bool through = f.flags & (SetsThrough | Viewed);
                p = _again(p, where);   // a field's setter, the program's code, may have run since
                if (!through && _flat(f.ops)) {
                    _path.push_back(f.name);
                    if (!_field(f, f.at(p), anchored_member(where, f.offset), f.ops, mine_i, n, depth) || !_settle()) {
                        return false;
                    }
                    _path.pop_back();
                    continue;
                }
                if (tail) {
                    if (last == SIZE_MAX) {
                        last = fields.size() - 1;
                        while (last > i && ((fields[last].flags & NoSet) || (first[last + 1] == first[last] && !(fields[last].flags & Required)))) {
                            --last;
                        }
                    }
                    if (i == last && _tail(fields, i, p, where, scratch, *tail)) {
                        _owed += outer;   // the holds of the tail's pointers (_tail) owed with the message's acts
                        _path.push_back(f.name);   // taken off by the caller
                        return true;   // its last field read next, in its place, by the caller
                    }
                }
                // a map counts itself when it reads inside read_entries'
                // call (its values by a frame past InPlace)
                const uint32_t counted = through || f.ops->kind != ValueKind::map;
                if (_in_place + counted > InPlace) {
                    break;
                }
                if (!counted && f.ops->merge_entries && f.ops->count(f.at(p)) != 0) {
                    // a merge into a map that holds entries (DESIGN 1227
                    // point 4b): by the frame, whose step reads it, as before
                    // round 2; read here, this call would stay on the stack
                    // under each level the stack-left net counts
                    break;
                }
                if (tail && tail->names && (counted || _in_place == InPlace)) {
                    // the chain's names owed under whatever this field opens
                    // (a map read inside read_entries leaves no frame: the
                    // frames its values open run there; past InPlace its
                    // values' frame stays)
                    for (size_t k = 0; k < tail->names; ++k) {
                        _acts.push_back(Act{nullptr, nullptr, AnchorAt{}, nullptr, nullptr, 0, APath});
                    }
                    outer += tail->names;
                    tail->names = 0;
                }
                _path.push_back(f.name);
                _in_place += counted;
                const bool ok = through ? _entry(fields, f, p, where, mine_i, n, depth) : _field(f, f.at(p), anchored_member(where, f.offset), f.ops, mine_i, n, depth);
                _in_place -= counted;
                if (!ok) {
                    return false;
                }
                if (_stack.size() > base) {
                    opened = true;   // its name taken off by the message's frame, after the frames it opened
                    ++i;
                    break;
                }
                if (!_settle()) {
                    return false;
                }
                _path.pop_back();
            }
            _owed = outer;
            if (i == fields.size() && !opened) {
                return true;   // read whole: what it owes is settled by its caller
            }
            Frame& fr = _push(KMessage, depth);
            fr.p = p;
            fr.at = where;
            fr.ops = ops;
            fr.fields = t;
            fr.fail_at = at;
            fr.next = i;
            fr.open = opened;
            if (opened) {
                _under(base);
            }
            return true;
        }

        bool PbReader::_tail(const MapperTable& fields, size_t i, void* p, AnchorAt where, const PbScratch& scratch, ReadTail& tail) {
            const MapperEntry& f = fields[i];
            // one occurrence of a message, as _field gives it to _value whole,
            // with no view to look up on the way
            if (scratch.first[i + 1] - scratch.first[i] != 1 || (f.flags & (SetsThrough | Viewed)) || f.numbers_count || !views.empty()) {
                return false;
            }
            const ValueOps* ops = f.ops;
            while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                ops = ops->inner();
            }
            if (ops->kind != ValueKind::record) {
                return false;
            }
            // the last: no later field given, nor one required (its error
            // comes after this value's)
            for (size_t j = i + 1; j < fields.size(); ++j) {
                const MapperEntry& g = fields[j];
                if (!(g.flags & NoSet) && (scratch.first[j + 1] != scratch.first[j] || (g.flags & Required))) {
                    return false;
                }
            }
            void* v = f.at(p);
            AnchorAt at = anchored_member(where, f.offset);
            ops = f.ops;
            while (ops->kind != ValueKind::record) {
                void* place = v;
                v = ops->has_value(v) ? const_cast<void*>(ops->value(v)) : ops->emplace(v);
                _hold_pointed(place, ops);   // an act the caller owes (_open_message)
                // a pointer's object held; an optional's value its own
                // anchor, an act the caller owes too (DESIGN 1515)
                at = ops->kind == ValueKind::pointer ? AnchorAt{} : _anchor(at, place, Anchors::Optional, ops, 0, v);
                ops = ops->inner();
            }
            tail.p = v;
            tail.at = at;
            tail.ops = ops;
            tail.o = _at(scratch.order[scratch.first[i]]);
            tail.set = true;
            return true;
        }

        // A fixed array's frame: its elements from fr.next on, until one opens a
        // frame of its own
        SGCL_NOINLINE bool PbReader::_fixed_elements(Frame& fr) {
            while (fr.next < fr.n) {
                const size_t i = fr.next++;
                const ValueOps* in = nullptr;
                void* c = _again(fr.p, fr.at);   // the array found again, its element at its offset
                void* e = fr.ops->element(c, i, &in);
                if (in->clear) {
                    in->clear(e);   // a message's is the program's assignment and destructor
                    _ran();
                    c = _again(fr.p, fr.at);
                    e = fr.ops->element(c, i, &in);
                }
                const size_t base = _stack.size();
                if (!_value(e, anchored_member(fr.at, static_cast<char*>(e) - static_cast<char*>(c)), in, fr.flags, _at(fr.mine[i]), fr.depth)) {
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

        bool PbReader::_step(Frame& fr) {
            _begin = fr.begin;
            _end = fr.end;
            switch (fr.kind) {
                case KMessage: {
                    if (fr.open) {
                        _path.pop_back();   // the field read to its end
                        fr.open = false;
                    }
                    PbScratch& scratch = *_scratch[fr.depth];
                    const MapperTable& fields = *fr.fields;
                    while (fr.next < fields.size()) {
                        const size_t i = fr.next++;
                        const MapperEntry& f = fields[i];
                        if (f.flags & NoSet) {
                            continue;
                        }
                        const size_t n = scratch.first[i + 1] - scratch.first[i];
                        if (n == 0) {
                            if (f.flags & Required) {
                                _path.push_back(f.name);
                                return _fail(errc::missing_field, fr.fail_at, "missing field");
                            }
                            continue;
                        }
                        _path.push_back(f.name);
                        const uint32_t* mine = scratch.order.data() + scratch.first[i];
                        const size_t base = _stack.size();
                        void* p = _again(fr.p, fr.at);   // found again after the program's code (DESIGN 1515)
                        if (!(f.flags & (SetsThrough | Viewed))) [[likely]] {
                            if (!_field(f, f.at(p), anchored_member(fr.at, f.offset), f.ops, mine, n, fr.depth)) {
                                return false;
                            }
                        } else if (!_entry(fields, f, p, fr.at, mine, n, fr.depth)) {
                            return false;
                        }
                        if (_stack.size() > base) {
                            fr.open = true;   // its value's frame on top: this one goes on after it
                            return true;
                        }
                        if (!_settle()) {
                            return false;
                        }
                        _path.pop_back();
                    }
                    return _finish();
                }
                case KOneof: {
                    // a oneof: the last alternative given wins; a message
                    // given again in the same alternative is merged
                    const PbIndex& index = *_scratch[fr.depth]->index;
                    auto alt_of = [&](size_t k) { return index.of(_at(fr.mine[k]).number).alt; };
                    const uint8_t flags = uint8_t(fr.f->flags);
                    // the oneof's field, its value and the alternative found
                    // again from the field at each occurrence: a setter run
                    // since may have emptied the field or set another
                    // alternative (gone: std::logic_error, DESIGN 1515);
                    // their anchors let go of with the value read
                    auto alternative = [&](void*& a, AnchorAt& at) {
                        void* o = _again(fr.p, fr.at);
                        const ValueOps* var = fr.ops->inner();
                        if (!fr.ops->has_value(o)) {
                            _gone();
                        }
                        void* v = const_cast<void*>(fr.ops->value(o));
                        const ValueOps* alt = nullptr;
                        if (var->index(v) != size_t(fr.which)) {
                            _gone();
                        }
                        a = const_cast<void*>(var->alternative(v, &alt));
                        // anchored where it may run the program's code: one
                        // that opens frames, or a flat one whose filling is
                        // the program's (its own bytes type; round 4)
                        if (fr.alt->calls_program || !_flat(fr.alt)) {
                            at = _anchor(_anchor(fr.at, o, Anchors::Optional, fr.ops, 0, v), v, Anchors::Alternative, var, size_t(fr.which), a);
                        }
                    };
                    for (;;) {
                        if (fr.alt_value) {
                            // a run of an alternative read an occurrence at a time
                            while (fr.next < fr.run_end) {
                                const PbOccurrence o = _at(fr.mine[fr.next++]);
                                const size_t base = _stack.size();
                                void* a = nullptr;
                                AnchorAt at{};
                                alternative(a, at);
                                if (!_value(a, at, fr.alt, flags, o, fr.depth)) {
                                    return false;
                                }
                                if (_stack.size() > base) {
                                    return true;
                                }
                                if (!_settle()) {
                                    return false;
                                }
                            }
                            fr.alt_value = nullptr;
                        }
                        if (fr.next >= fr.n) {
                            return _finish();
                        }
                        // a run of occurrences of one alternative: a message
                        // read once of all their bytes
                        const size_t j = fr.next;
                        const int32_t which = alt_of(j);
                        size_t e = j + 1;
                        while (e < fr.n && alt_of(e) == which) {
                            ++e;
                        }
                        const ValueOps* var = fr.ops->inner();
                        void* field = _again(fr.p, fr.at);
                        void* v = fr.ops->has_value(field) ? const_cast<void*>(fr.ops->value(field)) : fr.ops->emplace(field);
                        const ValueOps* alt = nullptr;
                        void* a = nullptr;
                        if (var->index(v) == size_t(which)) {
                            a = const_cast<void*>(var->alternative(v, &alt));
                        } else {
                            a = var->emplace_alternative(v, size_t(which), &alt);
                        }
                        fr.which = which;
                        if (e - j > 1 && pb_is_message(alt)) {
                            fr.next = e;
                            const size_t base = _stack.size();
                            const AnchorAt at = _anchor(_anchor(fr.at, field, Anchors::Optional, fr.ops, 0, v), v, Anchors::Alternative, var, size_t(which), a);
                            if (!_merged(a, at, alt, fr.mine + j, e - j, fr.depth)) {
                                return false;
                            }
                            if (_stack.size() > base) {
                                return true;
                            }
                            if (!_settle()) {
                                return false;
                            }
                            continue;
                        }
                        fr.alt_value = a;
                        fr.alt = alt;
                        fr.run_end = e;
                    }
                }
                case KFixed:
                    return _fixed_elements(fr);   // apart: its locals in no frame of a message nested below
                case KElements: {
                    const ValueOps* in = fr.alt;
                    while (fr.next < fr.end_at) {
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
                            fr.next = fr.end_at;
                            break;
                        }
                        PbOccurrence o{};
                        if (i < fr.old_count) {
                            // an element held before, read with its places in
                            // its own bytes, not in the input's (a message
                            // among them): the reader's bounds that element's
                            const OldBytes& old = _olds[fr.olds];
                            const uint8_t* old_end = old.data.get() + old.size;
                            _begin = fr.old_at;
                            _end = old_end;
                            (void)_one(fr.old_at, old_end, o);   // the library's own writing: well formed
                            _end = o.end;
                        } else {
                            _begin = fr.begin;
                            _end = fr.end;
                            o = _at(fr.mine[i - fr.old_count]);
                        }
                        const size_t base = _stack.size();
                        if (!_value(e, AnchorAt{}, in, fr.flags, o, fr.depth)) {
                            return false;
                        }
                        if (_stack.size() > base) {
                            return true;
                        }
                        if (!_settle()) {
                            return false;
                        }
                    }
                    _begin = fr.begin;
                    _end = fr.end;
                    return _finish();
                }
                default: {
                    const std::vector<PbMapEntry>& entries = _scratch[fr.depth]->entries;
                    const ValueOps* value = fr.ops->inner();
                    while (fr.next < fr.end_at) {
                        const size_t i = fr.next++;
                        const PbMapEntry e = entries[i];
                        void* v = static_cast<char*>(fr.staged) + i * fr.ops->stage_stride;
                        if (e.value == PbNone) {
                            // the value's default; a message behind a
                            // pointer an empty one, as protoc reads it
                            if (value->kind == ValueKind::pointer && value->inner()->kind == ValueKind::record) {
                                value->emplace(v);
                                _hold_pointed(v, value);
                            }
                            continue;
                        }
                        const size_t base = _stack.size();
                        if (!_value(v, AnchorAt{}, value, fr.flags, _at(e.value), fr.depth)) {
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

        SGCL_NOINLINE void PbReader::_take(const ValueOps* ops, void* c, AnchorAt where, void* staged, size_t n) {
            if (!ops->take_checked) {
                ops->take(c, staged, n);   // the library's or std's container: its adds run none of the program's code but an element's comparison or hash (core's limit)
                return;
            }
            // a program's own container: its clear, each add, a container
            // built apart (its default constructor, its adds, its assignment
            // and the built one's destructor) its code; the container found
            // where core holds it after each, before core touches it again
            struct Look {
                PbReader* r;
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

        bool PbReader::_finish() {
            Frame& fr = _stack.top();
            bool ok = true;
            if (fr.kind == KElements) {
                if (fr.staged) {
                    _take(fr.ops, _again(fr.p, fr.at), fr.at, fr.staged, fr.end_at);   // the elements moved in at once, into the container found again
                }
                if (fr.olds != SIZE_MAX) {
                    _olds.pop_back();
                }
            } else if (fr.kind == KEntries) {
                if (fr.end_at < fr.n) {
                    // a key the map's key type does not read: refused where
                    // read_entries refuses it, after the values before it
                    ok = _fail(errc::type_mismatch, fr.fail_at, "a map's key its type does not read");
                } else {
                    struct Ctx {
                        PbReader* r;
                        const ValueOps* key;
                        uint8_t key_flags;
                        const std::vector<PbMapEntry>* entries;
                        std::string text;
                        size_t next = 0;
                        void* map = nullptr;       // where core holds it
                        AnchorAt where{};
                        bool code = false;         // the keys' from_text, a program's own map
                        bool own = true;           // a map of the library's or std's (own_iteration)
                    } ctx{this, fr.ops->key(), fr.key_flags, &_scratch[fr.depth]->entries, std::string()};
                    void* map = _again(fr.p, fr.at);
                    ctx.map = map;
                    ctx.where = fr.at;
                    ctx.code = !pb_key_runs_no_code(fr.ops->key()) || _anchors.program_container(fr.ops);
                    ctx.own = fr.ops->own_iteration;
                    _ran();   // the keys' from_text, the program's code (pitfall 35)
                    // core makes each key after this callback gives its text
                    // and puts it into a map of its own, assigned to the map
                    // after the last call: the map found again at each call
                    // after the first, the last included (DESIGN 1515, round 1)
                    const EntryStatus s = fr.ops->take_entries(map, &ctx, [](void* c, std::string_view& key) {
                        auto* x = static_cast<Ctx*>(c);
                        if ((x->next || !x->own) && x->code) [[unlikely]] {   // before the first: a program's own map's default constructor (DESIGN 1564)
                            x->r->_ran();
                            x->r->_stays(x->map, x->where);
                        }
                        if (x->next >= x->entries->size()) {
                            return false;
                        }
                        x->r->_key_text(x->key, x->key_flags, (*x->entries)[x->next++].key, x->text);
                        key = x->text;
                        return true;
                    }, fr.staged);
                    if (s == EntryStatus::bad_key) {
                        ok = _fail(errc::type_mismatch, fr.fail_at, "a map's key its type does not read");
                    }
                }
            }
            const size_t acts = fr.acts;
            _stack.pop();
            if (!ok) {
                return false;
            }
            _owed += acts;
            return _settle();
        }

        bool PbReader::_value(void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, const PbOccurrence& o, uint32_t depth) {
            for (;;) {
                if (!views.empty() && ops->kind != ValueKind::optional && ops->kind != ValueKind::pointer) [[unlikely]] {
                    if (const MapperTable* t = views.find(ops); t && t->value_form && t->value_form->set && (ops->kind != ValueKind::record || !t->count)) {
                        if (value_form_takes_json(*t)) {
                            return _fail(errc::unsupported_value, o.start, "a setter of json, which protobuf cannot give");
                        }
                        // of its type plainly over the value form's own value
                        if (views.push(ops, nullptr)) {
                            _act(AView, nullptr, nullptr, nullptr, nullptr);
                        }
                        const MapperAccessor& a = *t->value_form;
                        if (_flat(a.value_ops) || !a.make || !a.set_from) {
                            return _value_form(a, p, where, flags, o, depth);
                        }
                        // the setter's value made apart, filled by frames,
                        // given to the setter at their end
                        tracked_ptr<void> made = a.make();
                        void* v = _hold(made, made.get());
                        _act(ASet, &a, p, v, o.start, where);
                        p = v;
                        where = AnchorAt{};   // held
                        ops = a.value_ops;
                        continue;
                    }
                }
                switch (ops->kind) {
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
                            return _flat_in_optional(p, where, ops, flags, o, depth);
                        }
                        void* place = p;
                        p = ops->has_value(p) ? const_cast<void*>(ops->value(p)) : ops->emplace(p);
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
                    case ValueKind::record: {
                        if (!_wire_is(o, PbWire::len)) {
                            return false;
                        }
                        // a chain read here, a message after another: each
                        // one's last field, a message, read in its place.
                        // The fields' names it puts on the path are counted
                        // (t.names) and taken off here when no frame opened;
                        // a message of the chain owes them as acts (APath)
                        // before it reads a field that may open a frame, so
                        // that they lie under that field's; when only its own
                        // frame opened, that frame takes them
                        const size_t base = _stack.size();
                        ReadTail t;
                        t.set = false;
                        t.names = 0;
                        if (!_open_message(p, where, ops, nullptr, 0, o.data, o.data + o.size, depth + 1, &t)) {
                            return false;
                        }
                        while (t.set) {
                            t.set = false;
                            ++depth;
                            ++t.names;
                            const PbOccurrence x = t.o;
                            if (!_wire_is(x, PbWire::len) || !_open_message(t.p, t.at, t.ops, nullptr, 0, x.data, x.data + x.size, depth + 1, &t)) {
                                return false;   // the path names the field that failed
                            }
                        }
                        if (t.names) {
                            if (_stack.size() > base) {
                                // the last message's own frame, nothing above it
                                for (size_t k = 0; k < t.names; ++k) {
                                    _acts.push_back(Act{nullptr, nullptr, AnchorAt{}, nullptr, nullptr, 0, APath});
                                }
                                _stack.top().acts += t.names;
                            } else {
                                _path.resize(_path.size() - t.names);
                            }
                        }
                        return true;
                    }
                    case ValueKind::string:
                    case ValueKind::text:
                        if (!_wire_is(o, PbWire::len)) {
                            return false;
                        }
                        if (_o.check_utf8 && ops->kind == ValueKind::string && !_utf8_known &&
                            !utf8_text_valid(reinterpret_cast<const char*>(o.data), reinterpret_cast<const char*>(o.data + o.size))) {
                            return _fail(errc::invalid_utf8, o.start, "a string field of invalid UTF-8");
                        }
                        if (ops->kind == ValueKind::text) {
                            _ran();   // a text type's from_text, the program's code
                        }
                        if (!ops->set_text(p, std::string_view(reinterpret_cast<const char*>(o.data), o.size))) {
                            return _fail(errc::type_mismatch, o.start, "a text the field's type does not read");
                        }
                        return true;
                    case ValueKind::sequence:
                    case ValueKind::fixed:
                    case ValueKind::set:
                        if (ops->bytes) {
                            if (!_wire_is(o, PbWire::len)) {
                                return false;
                            }
                            return _bytes(p, where, ops, o);
                        }
                        return _fail(errc::type_mismatch, o.start, PbRepeatedInside);
                    case ValueKind::map:
                        return _fail(errc::type_mismatch, o.start, PbMapInside);
                    default: {
                        const PbWire w = pb_wire_of(ops, flags);
                        if (!_wire_is(o, w)) {
                            return false;
                        }
                        return _scalar(p, ops, flags, o, o.varint);
                    }
                }
            }
        }

        // An optional (or a pointer) whose value opens no frame and still runs
        // the program's code inside core's filling of it (a bytes field of the program's own
        // sequence type: its resize, or its clear and push_back; a text type's
        // from_text): its value anchored while it is read, as one that opens
        // frames is, so that the filling finds it gone when that code emptied
        // it, and let go of when it is read (a flat value owes no act, and its
        // callers settle none). Every level of optionals under it so too; the
        // object a pointer leads to is held by this frame while the value is
        // read, so that the program's code that lets go of the pointer (the
        // text's from_text, a resize) leaves nothing the walk writes into to
        // the collector: a raw place keeps nothing alive (RULES 3.5; DESIGN
        // 1515, round 4; 1558, review O7). The innermost pointer's object
        // alone: the place lies in it, the outer ones are not read again
        SGCL_NOINLINE bool PbReader::_flat_in_optional(void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, const PbOccurrence& o, uint32_t depth) {
            const size_t mark = _anchors.size();
            tracked_ptr<const void> pointed;
            // the optional and pointer levels of one value, bounded by its
            // C++ type's nesting; the leaf read once, opening no frame
            while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                void* place = p;
                p = ops->has_value(p) ? const_cast<void*>(ops->value(p)) : ops->emplace(p);
                if (ops->kind == ValueKind::pointer) {
                    pointed = ops->pointer_of(place);
                    where = AnchorAt{};
                } else {
                    where = AnchorAt{_anchors.push(where, place, Anchors::Optional, ops, 0, p), 0};
                }
                ops = ops->inner();
            }
// rules-lint: ok one level: _flat_in_optional unwraps every optional and pointer of the value and calls _value with what is neither, which never calls it back; the input chooses no depth
            const bool ok = _value(p, where, ops, flags, o, depth);
            _anchors.truncate(mark);
            return ok;
        }

        // A value form read inside its setter's call: a flat value whole; one
        // that may hold messages, when the setter's value cannot be made
        // apart, by frames run there under the net of the stack left
        SGCL_NOINLINE bool PbReader::_value_form(const MapperAccessor& a, void* p, AnchorAt where, uint8_t flags, const PbOccurrence& o, uint32_t depth) {
            if (!_flat(a.value_ops) && !_stack_left(o.start)) {
                return false;
            }
            const uint8_t* begin = _begin;
            const uint8_t* end = _end;
            const size_t owed = _owed;
            _owed = 0;
            std::string refused;
            auto fill = [&](void* v, const ValueOps* vo) -> bool {
                const size_t base = _stack.size();
                const bool ok = _inside_end(_value(v, AnchorAt{}, vo, flags, o, depth), base);   // flat, or under the stack-left net (DESIGN 1227)
                // core calls the setter on p next: p found again after the
                // value's own code (a text type's from_text, a setter)
                _stays(p, where);
                return ok;
            };
            // the setter's call, the program's code, around the value read
            // inside it: the counter raised before and after (DESIGN 1515)
            _ran();
            const int s = fill_value_form(a, p, fill, refused);
            _ran();
            _begin = begin;
            _end = end;
            _owed = owed;
            if (s == SetRefused) {
                return _fail(errc::invalid_value, o.start, refused.empty() ? std::string("the value was refused") : refused);
            }
            return s == SetDone;
        }

        SGCL_NOINLINE bool PbReader::_entry(const MapperTable& list, const MapperEntry& f, void* object, AnchorAt where, const uint32_t* mine, size_t n, uint32_t depth) {
            if (f.flags & Viewed) {
                const MapperAccessor& a = list.accessors[f.accessor - 1];
                if (views.push(a.view_of, a.view)) {
                    _act(AView, nullptr, nullptr, nullptr, nullptr);
                }
            }
            if (!(f.flags & SetsThrough)) {
                return _field(f, f.at(object), anchored_member(where, f.offset), f.ops, mine, n, depth);
            }
            const MapperAccessor& a = list.accessors[f.accessor - 1];
            if (a.set_place) {
                // a member's setter: read in place, at the same offset in
                // every object of the type
                void* v = const_cast<void*>(a.set_place(a.set_fn, object));
                return _field(f, v, anchored_member(where, static_cast<char*>(v) - static_cast<char*>(object)), a.value_ops, mine, n, depth);
            }
            const bool flat = _flat(a.value_ops);
            if (!flat && a.make && a.set_from) {
                tracked_ptr<void> made = a.make();
                void* v = _hold(made, made.get());
                _act(ASet, &a, object, v, _begin + mine[0], where);
                return _field(f, v, AnchorAt{}, a.value_ops, mine, n, depth);
            }
            if (!flat && !_stack_left(_begin + mine[0])) {
                return false;
            }
            const uint8_t* begin = _begin;
            const uint8_t* end = _end;
            const size_t owed = _owed;
            _owed = 0;
            std::string refused;
            auto fill = [&](void* v, const ValueOps* o) -> bool {
                const size_t base = _stack.size();
                const bool ok = _inside_end(_field(f, v, AnchorAt{}, o, mine, n, depth), base);
                // core calls the setter on the object next: found again
                // after the value's own code (DESIGN 1515, round 1)
                _stays(object, where);
                return ok;
            };
            // the setter's call, the program's code, around the value read
            // inside it: the counter raised before and after (DESIGN 1515)
            _ran();
            const int s = fill_entry(list, f, object, fill, refused);
            _ran();
            _begin = begin;
            _end = end;
            _owed = owed;
            if (s == SetRefused) {
                return _fail(errc::invalid_value, _begin + mine[0], refused.empty() ? std::string("the value was refused") : refused);
            }
            return s == SetDone;
        }

        bool PbReader::_field(const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, const uint32_t* mine, size_t n, uint32_t depth) {
            if (f.numbers_count) {
                // a oneof: its runs of one alternative read by a frame
                if (ops->kind != ValueKind::optional || ops->inner()->kind != ValueKind::variant) {
                    return _fail(errc::type_mismatch, _begin + mine[0], "oneof() of a field that is no optional<variant>");
                }
                Frame& fr = _push(KOneof, depth);
                fr.p = p;
                fr.at = where;
                fr.ops = ops;
                fr.f = &f;
                fr.mine = mine;
                fr.n = n;
                return true;
            }
            switch (ops->kind) {
                case ValueKind::sequence:
                case ValueKind::set:
                    if (ops->bytes) {
                        return _value(p, where, ops, uint8_t(f.flags), _at(mine[n - 1]), depth);
                    }
                    return _repeated(p, where, ops, uint8_t(f.flags), mine, n, depth);
                case ValueKind::map:
                    return _map(p, where, ops, pb_key_flags(f), pb_value_flags(f), mine, n, depth);
                case ValueKind::fixed:
                    if (ops->bytes) {
                        return _value(p, where, ops, uint8_t(f.flags), _at(mine[n - 1]), depth);
                    }
                    return _fixed(p, where, ops, uint8_t(f.flags), mine, n, depth);
                default:
                    // a scalar: the last one wins; a message: merged, its
                    // occurrences read as one
                    if (pb_is_message(ops)) {
                        if (n == 1) {
                            return _value(p, where, ops, uint8_t(f.flags), _at(mine[0]), depth);
                        }
                        return _merged(p, where, ops, mine, n, depth);
                    }
                    return _value(p, where, ops, uint8_t(f.flags), _at(mine[n - 1]), depth);
            }
        }

        // How many varints end in a packed block: its bytes under 0x80. In
        // steps of at most 240, each summed in one byte, so that the
        // compiler counts 16 and more bytes an instruction on every
        // processor: 0.016 ns a byte, 0.14 by one sum of size_t (arm64)
        static size_t count_varints(const uint8_t* data, size_t size) noexcept {
            size_t count = 0;
            while (size) {
                const size_t step = std::min<size_t>(size, 240);
                uint8_t ends = 0;
                for (size_t i = 0; i < step; ++i) {
                    ends = uint8_t(ends + (data[i] < 0x80));
                }
                count += ends;
                data += step;
                size -= step;
            }
            return count;
        }

        // A field of a fixed array: a repeated field of exactly N elements
        // over all its occurrences in the message (DESIGN 1653). The count
        // is taken first, from the occurrences and, of a packed one, from
        // its size or its varints' last bytes, so that another length is
        // refused before an element is read and none is stored past the
        // N-th. The elements read stand in the place of those held, each
        // begun from its type's default, as a container's new element is (a
        // pointer's object is its own again, what a setter leaves alone its
        // default); a number, a text and bytes are written over
        static bool pb_written_over(const ValueOps* ops) noexcept {
            switch (ops->kind) {
                case ValueKind::boolean:
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating:
                case ValueKind::enumeration:
                case ValueKind::string:
                    return true;
                default:
                    return ops->bytes;
            }
        }

        SGCL_NOINLINE bool PbReader::_fixed(void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, const uint32_t* mine, size_t n, uint32_t depth) {
            const ValueOps* in = ops->inner();
            const MapperAccessor* form = views.empty() ? nullptr : pb_value_form(views, in, true);
            const ValueOps* eo = form ? form->value_ops : in;
            const bool packable = pb_packable(eo);
            const PbWire w = pb_wire_of(eo, flags);
            size_t given = n;
            for (size_t k = 0; packable && k < n; ++k) {
                const PbOccurrence o = _at(mine[k]);
                if (o.wire != PbWire::len) {
                    continue;
                }
                if (w != PbWire::varint) {
                    const size_t each = w == PbWire::i32 ? 4 : 8;
                    given += (o.size + each - 1) / each - 1;   // a block cut short: its last element refused when read
                    continue;
                }
                given += count_varints(o.data, o.size) - 1;
            }
            if (given != ops->fixed_count) {
                return _fail(errc::type_mismatch, _begin + mine[0], "an array of another length than the field's");
            }
            if (!_flat(in) && !packable) {
                // elements that may hold messages, one an occurrence: a frame
                Frame& fr = _push(KFixed, depth);
                fr.p = p;
                fr.at = where;
                fr.ops = ops;
                fr.flags = flags;
                fr.mine = mine;
                fr.n = n;
                return true;
            }
            // what the field owes held aside: each element settles its own
            const size_t owed = _owed;
            _owed = 0;
            size_t i = 0;
            const bool begun = in->clear && !pb_written_over(in);
            auto element = [&](const PbOccurrence& o) {
                assert(i < ops->fixed_count);
                const ValueOps* e = nullptr;
                void* c = _again(p, where);   // the array found again after an element's code
                void* x = ops->element(c, i, &e);
                if (begun) {
                    in->clear(x);   // a message's is the program's assignment and destructor
                    _ran();
                    c = _again(p, where);
                    x = ops->element(c, i, &e);
                }
                ++i;
                return _value(x, anchored_member(where, static_cast<char*>(x) - static_cast<char*>(c)), in, flags, o, depth) && _settle();
            };
            for (size_t k = 0; k < n; ++k) {
                const PbOccurrence o = _at(mine[k]);
                if (!packable || o.wire != PbWire::len) {
                    if (!element(o)) {
                        return false;
                    }
                    continue;
                }
                for (const uint8_t* q = o.data; q < o.data + o.size;) {
                    PbOccurrence one{};
                    if (!_packed_element(q, o.data + o.size, o.number, w, one) || !element(one)) {
                        return false;
                    }
                }
            }
            _owed = owed;
            return true;
        }

        bool PbReader::_merged(void* p, AnchorAt where, const ValueOps* ops, const uint32_t* mine, size_t n, uint32_t depth) {
            // every level of optionals and pointers down to the record
            // (pb_is_message; package 1242, round 1, review L1)
            while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                void* place = p;
                p = ops->has_value(p) ? const_cast<void*>(ops->value(p)) : ops->emplace(p);
                _hold_pointed(place, ops);
                // a pointer's object held; an optional's value its own anchor (DESIGN 1515)
                where = ops->kind == ValueKind::pointer ? AnchorAt{} : _anchor(where, place, Anchors::Optional, ops, 0, p);
                ops = ops->inner();
            }
            for (size_t i = 0; i < n; ++i) {
                if (!_wire_is(_at(mine[i]), PbWire::len)) {
                    return false;
                }
            }
            return _open_message(p, where, ops, mine, n, nullptr, nullptr, depth + 1);
        }

        // The elements a repeated field holds before a merge, written to
        // the wire format as field 1 each, to be read again in front of the
        // new ones. A function of its own: the writer it makes (eight frames
        // inside it) stays off the frame of _repeated, which a list's
        // elements read one at a time take once a level (DESIGN 1502, round 1)
        // watch: every string written watched for UTF-8, utf8_bad the place
        // in out of the first that is not (PbWriter::_watch; DESIGN 1565,
        // round 3); watch_unknown: every record's kept unknown fields,
        // unknown_bad when one's would not read back as such
        // (PbWriter::_watch_unknown; round 4)
        static SGCL_NOINLINE void pb_old_elements(const void* p, const ValueOps* ops, uint8_t flags, const ViewSet& views, TextBlock& out, bool watch,
                                                  bool watch_unknown, size_t& utf8_bad, bool& unknown_bad) {
            PbWriter writer(out);
            writer.watch_utf8 = watch;
            writer.watch_unknown = watch_unknown;
            writer.old_elements = true;
            struct Bad {
                PbWriter& w;
                size_t& to;
                bool& unknown;
                ~Bad() {
                    to = w.utf8_bad;
                    unknown = w.unknown_bad;
                }
            } bad{writer, utf8_bad, unknown_bad};
            // through the views in force, as encode writes them: a value
            // form's getter gives what its setter reads back (DESIGN 1565)
            writer.views.inherit(views);
            // a value form's getter in force over the elements' type, or over
            // a type inside them (a list's or a set's of std's written from
            // copies): written as encode writes the field (_repeated), one
            // occurrence each (the old elements' reader takes them so), whose
            // walk is the one for elements that run the program's code: a
            // list's or a set's of std's from copies made first, a vector's,
            // a deque's, a fixed array's by index, never a getter inside
            // std's own iteration, which would step from a node it erased
            if (!views.empty() && (pb_value_form(views, ops->inner(), false) || written_from_copies(p, ops, views))) [[unlikely]] {
                writer.write_elements(1, p, ops, uint8_t(flags | Unpacked));
                return;
            }
            if ((ops->kind == ValueKind::fixed || ops->in_place) && ops->element_of && !pb_packable(ops->inner())) {
                // a vector's, a deque's, a fixed array's by index, as encode
                // writes them, an occurrence each (numbers are written one
                // at a time below, never packed): an element the program's
                // code (a text type's text, a describe run on each object)
                // moves is found again by its index, never written from its
                // old place
                writer.write_elements(1, p, ops, flags);
                return;
            }
            struct Old {
                PbWriter* w;
                const ValueOps* in;
                uint8_t flags;
            } octx{&writer, ops->inner(), flags};
            ops->for_each(p, &octx, [](void* c, const void* e) {
                auto* x = static_cast<Old*>(c);
                x->w->write_one(1, e, x->in, x->flags);
                return true;
            });
        }

        // Whether an old element read back apart (_old_read_back) is given
        // to the element read_elements makes from the value kept of it: a
        // boolean, an integer, an enum, whose value the accessors carry
        // whole; a floating one is read again (a signalling NaN would not
        // come through a double unchanged), and so is every other type
        // (DESIGN 1565, round 2)
        static bool pb_takes_apart(const ValueOps* in) noexcept {
            switch (in->kind) {
                case ValueKind::boolean:
                    return in->get_bool && in->set_bool;
                case ValueKind::signed_integer:
                case ValueKind::enumeration:
                    return in->get_int && in->set_int;
                case ValueKind::unsigned_integer:
                    return in->get_uint && in->set_uint;
                default:
                    return false;
            }
        }

        // Whether an old element of the type is read back apart in one
        // scratch element on the frame, its value kept in plain memory,
        // never a managed block: a number, an enum, a boolean of at most 8
        // bytes, which holds no tracked word and whose default is zero
        // bytes, as the element read_elements makes (RULES 3.6 d; DESIGN
        // 1565, round 3)
        static bool pb_scalar_apart(const ValueOps* ops, const ValueOps* in) noexcept {
            return ops->stage_stride <= sizeof(uint64_t) && (pb_takes_apart(in) || (in->kind == ValueKind::floating && in->get_double && in->set_double));
        }

        // An old element's value as kept (pb_takes_apart's kinds): its bits
        static uint64_t pb_scalar_value(const ValueOps* in, const void* e) {
            switch (in->kind) {
                case ValueKind::boolean:
                    return in->get_bool(e) ? 1 : 0;
                case ValueKind::signed_integer:
                case ValueKind::enumeration:
                    return uint64_t(in->get_int(e));
                default:
                    return in->get_uint(e);
            }
        }

        // An old element put into e from what _old_read_back found: from
        // its value kept (from), or, a string whose UTF-8 it checked (from
        // null), from its bytes (o) without the check again. false: not
        // taken, read again. Out of line: the reading of every element stays
        // as small as it was
        static SGCL_NOINLINE bool pb_take_apart(const ValueOps* in, const uint64_t* from, void* e, const PbOccurrence& o) {
            if (!from) {
                return in->set_text(e, std::string_view(reinterpret_cast<const char*>(o.data), o.size));
            }
            switch (in->kind) {
                case ValueKind::boolean:
                    in->set_bool(e, *from != 0);
                    return true;
                case ValueKind::signed_integer:
                    return in->set_int(e, int64_t(*from));
                case ValueKind::enumeration:
                    // a 64-bit unsigned type's value past INT64_MAX, which
                    // get_int kept as a negative one, by its bits (DESIGN
                    // 1565, round 4)
                    return in->set_int(e, int64_t(*from)) || in->set_uint(e, *from);
                case ValueKind::unsigned_integer:
                    return in->set_uint(e, *from);
                default:
                    return false;
            }
        }

        // The scalars' values read back apart (_old_read_back): plain memory
        // of the call, the first sixteen inline
        struct PbReader::OldValues {
            sgcl::detail::SmallVector<uint64_t, 16> v;
        };

        // What may refuse an element of type in, read back from the bytes the
        // library wrote of it, the answer of _reread_refusal (DESIGN 1565,
        // rounds 2 to 4):
        // - none: numbers, booleans, enums, bytes, strings with the UTF-8
        //   check off, and records, containers, optionals, pointers and maps
        //   of them, a map's key a string, an integer or a boolean;
        // - watched: as none, with a string under the UTF-8 check (strings)
        //   or a record keeping its unknown fields (unknown) among them,
        //   which the old elements' writer watches as it writes them, no
        //   element made;
        // - may: a view over a type it meets (its setters, its value form), a
        //   text type's from_text, a record's required field, setter or
        //   numbers, a record described object by object, with no default
        //   view or converting itself to a text, a map's key of another kind,
        //   a variant; the program's own container or bytes, or a set or a
        //   map under the program's hash, equality or order (their code); a
        //   shape protobuf has no form for, which the old elements' writer
        //   leaves to the reader to refuse (old_elements): a container or a
        //   map inside a container, an optional, a pointer or a map's value;
        //   a fixed array that is not bytes, refused where the writer gave
        //   fewer elements than its length (an empty optional or pointer
        //   among them); a record's field number past 2^29 - 1 or shared by two of
        //   its fields; a record of more than 32 fields.
        // messages: the most messages one inside another an element holds,
        // itself one, which the caller holds against max_depth; calls: the
        // most containers of messages one inside another in it, each read by
        // calls under the net of the stack left (a list's, a vector's, a
        // deque's messages by value one at a time, a map's values merged)
        struct PbReader::Reread {
            Refusal refusal = Refusal::none;
            bool strings = false;
            bool unknown = false;
            uint32_t messages = 0;
            uint32_t calls = 0;
        };

        // The types it meets on a small stack, at most 8 levels and 64 types,
        // past them "may"; each with whether it is a record's field (where a
        // container is a repeated field and a map a map) or a value inside
        // another (an element, an optional's or a pointer's, a map's value)
        auto PbReader::_reread_refusal(const ValueOps* in) const noexcept -> Reread {
            constexpr size_t Room = 16;
            struct Place {
                const ValueOps* t;
                uint8_t level;
                uint8_t messages;   // the messages around it, itself not counted
                uint8_t calls;      // the containers of messages around it
                bool field;         // a record's field
            };
            Place pending[Room];
            size_t top = 0;
            size_t steps = 0;
            Reread r;
            pending[top++] = Place{in, 0, 0, 0, false};   // an element of the field
            auto may = [&r] {
                r.refusal = Refusal::may;
                return r;
            };
            while (top) {
                const Place x = pending[--top];
                const ValueOps* t = x.t;
                if (++steps > 64 || x.level > 8) {
                    return may();
                }
                if (!views.empty() && views.find(t)) {
                    return may();   // a view over the type: its setters, its value form
                }
                switch (t->kind) {
                    case ValueKind::boolean:
                    case ValueKind::signed_integer:
                    case ValueKind::unsigned_integer:
                    case ValueKind::floating:
                    case ValueKind::enumeration:
                        break;   // read back as written (an unsigned enum's too: _scalar)
                    case ValueKind::string:
                        if (_o.check_utf8) {
                            r.strings = true;   // a string the program set to bytes that are not UTF-8
                        }
                        break;
                    case ValueKind::optional:
                    case ValueKind::pointer:
                        if (top == Room || !t->inner) {
                            return may();
                        }
                        pending[top++] = Place{t->inner(), uint8_t(x.level + 1), x.messages, x.calls, false};
                        break;
                    case ValueKind::sequence:
                    case ValueKind::fixed:
                    case ValueKind::set: {
                        if (t->bytes) {
                            if (t->calls_program) {
                                return may();   // the program's own bytes: its resize, its data() (DESIGN 1564)
                            }
                            break;   // bytes, read back as written
                        }
                        // a container inside another value: refused by the
                        // reader (PbRepeatedInside); a fixed array: of
                        // another length where an element is empty; the
                        // program's own container, a set under the
                        // program's order or hash: its code
                        if (!x.field || t->kind == ValueKind::fixed || t->calls_program || top == Room || !t->inner) {
                            return may();
                        }
                        const ValueOps* e = t->inner();
                        pending[top++] = Place{e, uint8_t(x.level + 1), x.messages, uint8_t(x.calls + !_flat(e)), false};
                        break;
                    }
                    case ValueKind::map: {
                        const ValueOps* key = t->key ? t->key() : nullptr;
                        // a map inside another value: refused by the reader
                        // (PbMapInside); one under the program's hash,
                        // equality or order: its code
                        if (!x.field || t->calls_program || !key || !t->inner || top == Room) {
                            return may();
                        }
                        switch (key->kind) {
                            case ValueKind::string:
                                if (views.empty() || !views.find(key)) {
                                    if (_o.check_utf8) {
                                        r.strings = true;
                                    }
                                    break;
                                }
                                return may();
                            case ValueKind::signed_integer:
                            case ValueKind::unsigned_integer:
                            case ValueKind::boolean:
                                break;
                            default:
                                return may();   // a text type's or an enum's key, read back by its text
                        }
                        const ValueOps* v = t->inner();
                        pending[top++] = Place{v, uint8_t(x.level + 1), x.messages, uint8_t(x.calls + !_flat(v)), false};
                        break;
                    }
                    case ValueKind::record: {
                        if (t->per_object || !t->default_view || t->calls_program) {
                            return may();
                        }
                        const MapperTable* table = t->default_view(nullptr, nullptr);
                        if (!table || table->value_form) {
                            return may();
                        }
                        if (table->unknown != NoUnknown) {
                            r.unknown = true;   // its kept unknown fields, written as they are
                        }
                        const uint8_t messages = uint8_t(x.messages + 1);
                        r.messages = std::max<uint32_t>(r.messages, messages);
                        r.calls = std::max<uint32_t>(r.calls, x.calls);
                        // a number the reader refuses (past 2^29 - 1), or
                        // one two fields share, which the writer writes for
                        // each and the reader reads into the first, refused
                        // where their wire types differ: a description's
                        // mistake encode does not check. More than 32 fields:
                        // "may", the pairs not looked at
                        if (table->size() > 32) {
                            return may();
                        }
                        for (size_t i = 0; i < table->size(); ++i) {
                            const uint32_t number = (*table)[i].number;
                            if (number > 536870911) {
                                return may();
                            }
                            for (size_t j = 0; number && j < i; ++j) {
                                if ((*table)[j].number == number) {
                                    return may();
                                }
                            }
                        }
                        for (size_t i = 0; i < table->size(); ++i) {
                            const MapperEntry& f = (*table)[i];
                            if (f.flags & NoSet) {
                                continue;
                            }
                            if ((f.flags & (Required | SetsThrough | Viewed)) || f.numbers_count || top == Room) {
                                return may();
                            }
                            pending[top++] = Place{f.ops, uint8_t(x.level + 1), messages, x.calls, true};
                        }
                        break;
                    }
                    default:
                        return may();   // a text type's from_text, a variant
                }
            }
            r.refusal = r.strings || r.unknown ? Refusal::watched : Refusal::none;
            return r;
        }

        // The error of a merge whose old element k (from 1) was refused when
        // read back: the field's first occurrence in the input, which the
        // caller saw, and the words saying it was an old element
        static error pb_old_refused(errc code, uint64_t field_at, size_t k, const string& said) {
            std::string text = "old element ";
            text += std::to_string(k);
            text += " of the field, read back: ";
            text.append(said.data(), said.size());
            return error(code, field_at, string(text));
        }

        // A merge's old elements (old..old + old_size, one occurrence each)
        // checked before the field is touched, by what may refuse one read
        // back (_reread_refusal): a refused one fails the merge with the
        // field holding every old element, the error placed at the field's
        // first occurrence in the input and naming the old element.
        // - watched, a string with no view: the old elements' bytes checked
        //   whole, string by string where they are not UTF-8 as a whole; the
        //   strings then set without the check again (utf8_checked).
        // - watched, another type (messages holding strings or keeping
        //   unknown fields): the old elements' writer watched every string
        //   it wrote (utf8_bad, the place of the first that is not UTF-8);
        //   none made, nothing read twice. Kept unknown fields its watch
        //   found would not read back as such come here as may (the caller).
        // - may: every old element read back apart, each frame it opens run
        //   to its end here, under the net of the stack left; the program's
        //   code ran (ran: the caller finds the container again). A number,
        //   an enum, a boolean, a float is read into one scratch element on
        //   the frame, a value kept in values where given (plain memory);
        //   another type into a managed block of them all, held here while
        //   they are read.
        //   The field then reads them again in their places, but for the
        //   values a flat field takes from values (pb_take_apart).
        // (DESIGN 1565, rounds 2 to 4)
        bool PbReader::_old_read_back(const ValueOps* ops, uint8_t flags, const uint8_t* old, size_t old_size, Refusal refusal, size_t utf8_bad,
                                      const uint32_t* mine, size_t n, uint32_t depth, OldValues* values, bool& ran, bool& utf8_checked) {
            ran = false;
            utf8_checked = false;
            if (refusal == Refusal::none) {
                return true;
            }
            const ValueOps* in = ops->inner();
            const uint8_t* begin = _begin;
            const uint8_t* end = _end;
            const uint8_t* old_end = old + old_size;
            const uint64_t field_at = n ? mine[0] : 0;
            if (refusal == Refusal::watched) {
                if (in->kind == ValueKind::string) {
                    // a string with no view over it: refused only for bytes
                    // that are not UTF-8. The whole block first, one pass:
                    // each string lies between bytes under 0x80 (its length's
                    // last byte before it, the next tag 0x0a or the end after
                    // it), so a block of UTF-8 holds strings of UTF-8 each; a
                    // block that is not (a long string's length bytes among
                    // them) is told string by string
                    utf8_checked = true;
                    if (utf8_text_valid(reinterpret_cast<const char*>(old), reinterpret_cast<const char*>(old_end))) [[likely]] {
                        return true;
                    }
                    size_t k = 0;
                    for (const uint8_t* q = old; q < old_end;) {
                        PbOccurrence o{};
                        _begin = q;
                        (void)_one(q, old_end, o);
                        ++k;
                        if (!utf8_text_valid(reinterpret_cast<const char*>(o.data), reinterpret_cast<const char*>(o.data + o.size))) {
                            _begin = begin;
                            failure = pb_old_refused(errc::invalid_utf8, field_at, k, string("a string of invalid UTF-8"));
                            return false;
                        }
                    }
                    _begin = begin;
                    return true;
                }
                if (utf8_bad == SIZE_MAX) [[likely]] {
                    return true;   // every string the writer wrote is UTF-8
                }
                // the old element whose occurrence holds that place
                size_t k = 0;
                _begin = old;
                _end = old_end;
                for (const uint8_t* q = old; q < old_end && size_t(q - old) <= utf8_bad;) {
                    PbOccurrence o{};
                    (void)_one(q, old_end, o);   // the library's own writing: well formed
                    ++k;
                }
                _begin = begin;
                _end = end;
                failure = pb_old_refused(errc::invalid_utf8, field_at, k, string("a string of invalid UTF-8"));
                return false;
            }
            // a scalar into one scratch element on the frame, zeroed before
            // each (its default); another type into a managed block of them
            // all, held by this frame while they are read
            const bool scalar = pb_scalar_apart(ops, in);
            if (!scalar && !ops->stage) [[unlikely]] {
                return true;   // a container no element apart is made for: read in place as before (core gives every set, map and sequence one)
            }
            if (!_stack_left(begin + field_at)) {
                return false;
            }
            size_t count = 0;
            _begin = old;
            _end = old_end;
            for (const uint8_t* q = old; q < old_end; ++count) {
                PbOccurrence o{};
                (void)_one(q, old_end, o);   // the library's own writing: well formed
            }
            alignas(uint64_t) unsigned char scratch[sizeof(uint64_t)];
            tracked_ptr<const void> owner;
            char* block = scalar ? nullptr : static_cast<char*>(ops->stage(count, owner));
            const bool keep = scalar && values && pb_takes_apart(in);
            if (keep) {
                values->v.resize(count);
            }
            ran = true;
            const size_t owed = _owed;
            _owed = 0;
            const size_t base = _stack.size();
            bool ok = true;
            size_t k = 0;
            const uint8_t* q = old;
            while (ok && k < count) {
                void* e = scratch;
                if (scalar) {
                    std::memset(scratch, 0, sizeof(scratch));   // the element's default, as read_elements' E e{}
                } else {
                    e = block + k * ops->stage_stride;
                }
                _begin = q;   // its places in its own bytes
                _end = old_end;
                PbOccurrence o{};
                (void)_one(q, old_end, o);
                _end = o.end;
                ok = _inside_end(_value(e, AnchorAt{}, in, flags, o, depth), base);
                if (ok && keep) {
                    values->v[k] = pb_scalar_value(in, e);
                }
                ++k;
            }
            _begin = begin;
            _end = end;
            _owed = owed;
            if (ok || !failure) {
                return ok;
            }
            // the place and the words of a value the caller never saw as
            // bytes: the field's first occurrence in the input, and which
            // old element it was
            error words = *failure;
            ErrorAccess::without_place(words);
            failure = pb_old_refused(words.code(), field_at, k, words.message());
            return false;
        }

        bool PbReader::_repeated(void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, const uint32_t* mine, size_t n, uint32_t depth) {
            const ValueOps* in = ops->inner();
            // a program's own container: its count, its iteration and its
            // filling the program's code, the counter raised before them
            // and after (pitfall 35); the container found again after the
            // elements held before are written (their getters and texts)
            const bool code = _anchors.program_container(ops);
            struct Raise {
                PbReader* r;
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
            // a view's value form in force over the elements' type: the
            // field's elements are of the form's value type, which decides
            // whether a LEN occurrence is a packed record or one element, and
            // the wire of a packed one's elements (DESIGN 1565)
            const MapperAccessor* form = views.empty() ? nullptr : pb_value_form(views, in, true);
            const ValueOps* eo = form ? form->value_ops : in;
            if (!_flat(in) && !pb_packable(eo)) {
                // elements that may hold messages: made first, default, and
                // filled in their places, by calls, never inside the call
                // that fills the container; from the first that opens a
                // frame the rest by a frame of their own, under it. The elements
                // held before (a merge) written to the wire format and read
                // again first, as below, all of them by the frame
                OldBytes old{};
                size_t old_count = 0;
                bool old_checked = false;   // every string of the old elements found UTF-8 as written: not checked again when read
                const size_t had = ops->count(p);
                if (code) [[unlikely]] {
                    p = _again(p, where);   // found again after its count
                }
                if (had != 0) {
                    TextBlock text;
                    // what may refuse an old element read back: a string's
                    // UTF-8 and a record's kept unknown fields are watched by
                    // the writer (DESIGN 1565, rounds 3 and 4); a message of
                    // an old element past max_depth is refused when read
                    // back, which it then is apart, first
                    const Reread rr = _reread_refusal(in);
                    Refusal refusal = rr.refusal;
                    if (refusal != Refusal::may && depth + rr.messages > _o.max_depth) [[unlikely]] {
                        refusal = Refusal::may;
                    }
                    const bool watch = refusal == Refusal::watched;
                    size_t utf8_bad = SIZE_MAX;
                    bool unknown_bad = false;
                    pb_old_elements(p, ops, flags, views, text, watch && rr.strings, watch && rr.unknown, utf8_bad, unknown_bad);
                    _ran();   // their getters and texts, the program's code
                    p = _again(p, where);
                    if (unknown_bad) [[unlikely]] {
                        refusal = Refusal::may;   // kept unknown fields that may not read back: told by reading them
                    }
                    // kept while the frame reads them: plain, at their size
                    old.size = text.size();
                    old.data = std::make_unique_for_overwrite<uint8_t[]>(old.size ? old.size : 1);
                    copy_bytes(old.data.get(), text.data(), old.size);
                    const uint8_t* q = old.data.get();
                    const uint8_t* q_end = q + old.size;
                    while (q < q_end) {
                        PbOccurrence o{};
                        (void)_one(q, q_end, o);   // the library's own writing: well formed
                        ++old_count;
                        // an element's places in its own bytes are 32-bit
                        // offsets, as the input's (decode refuses 4 GiB):
                        // one past them refused before the field is touched
                        if (old.size > UINT32_MAX && size_t(o.end - o.start) > UINT32_MAX) [[unlikely]] {
                            failure = pb_old_refused(errc::limit_exceeded, n ? mine[0] : 0, old_count, string("an element of 4 GiB or more"));
                            return false;
                        }
                    }
                    // an element whose containers of messages are read by
                    // calls, each under the net of the stack left: the stack
                    // their depth may take there left before the field is
                    // touched, a quarter of the net's reserve a level (a level
                    // takes at most about 2.5 KB in an optimized build: the
                    // README's 101 levels read on 256 KB), else
                    // refused here as the net would refuse it there
                    if (rr.calls && sgcl::detail::stack_low(sgcl::detail::StackReserve + rr.calls * (sgcl::detail::StackReserve / 4))) [[unlikely]] {
                        return _fail(errc::depth_limit, _begin + (n ? mine[0] : 0), "messages nested too deep for the stack left");
                    }
                    // read back apart first where one may be refused: the
                    // field untouched until every old element reads back;
                    // these read again in their places below (messages,
                    // strings and records under a form, each read by a
                    // frame or one at a time)
                    bool ran = false;
                    bool utf8_checked = false;
                    if (!_old_read_back(ops, flags, old.data.get(), old.size, refusal, utf8_bad, mine, n, depth, nullptr, ran, utf8_checked)) {
                        return false;
                    }
                    old_checked = watch;   // read back, so none of them is refused
                    if (ran) [[unlikely]] {
                        _ran();   // the elements' setters and texts, the program's code
                        p = _again(p, where);
                    }
                }
                const size_t total = old_count + n;
                const uint8_t* begin = _begin;
                const uint8_t* end = _end;
                void* staged = nullptr;
                size_t next = 0;
                const size_t base = _stack.size();
                if (ops->in_place && ops->element_of && in->kind == ValueKind::pointer && !code) {
                    // a vector's, a deque's pointers to messages: the slots
                    // made in place, where read_elements puts them, each
                    // found by its index when it is read, the count read
                    // again (DESIGN 1502, round 1), its object made there and
                    // held, filled by frames: a setter that shortens the
                    // container ends the field there, the elements it
                    // removed never read into; no place of an element is
                    // kept across the program's setters
                    struct Count {
                        size_t left;
                    } count{total};
                    (void)ops->read_elements(p, &count, [](void* c) { return static_cast<Count*>(c)->left > 0; }, [](void* c, void*) {
                        --static_cast<Count*>(c)->left;
                        return true;
                    }, nullptr /* in place, pointers and never a program's own container (!code): core's clear and void adds run none of the program's code; DESIGN 1568 */);
                    if (!old_count) {
                        // read in their places, by calls: from the first
                        // that opens a frame the rest by the frame after the
                        // frames it opened. What the field owes held aside:
                        // the frame's, or its caller's to settle
                        const size_t owed = _owed;
                        _owed = 0;
                        while (next < total && next < ops->count(p = _again(p, where))) {
                            const ValueOps* eo = nullptr;
                            void* e = const_cast<void*>(ops->element_of(p, next, &eo));
                            if (!_value(e, AnchorAt{}, in, flags, _at(mine[next++]), depth)) {
                                return false;
                            }
                            if (_stack.size() > base) {
                                break;   // the rest after the frames it opened
                            }
                            if (!_settle()) {
                                return false;
                            }
                        }
                        _owed = owed;
                        if (_stack.size() == base) {
                            return true;   // read whole: what it owes settled by its caller
                        }
                    }
                } else if (ops->in_place) {
                    // a list, and a vector's or a deque's messages by value
                    // (a setter that grows the container would move the
                    // element being read): its elements read one at a time as
                    // read_elements adds them, each in read_elements' own
                    // element until it is whole, the frames it opens run
                    // there, by calls, under the net of the stack left
                    // (DESIGN 1502, round 1); a setter given an element meets
                    // only those before it in the container, never one made
                    // and not yet read. A failure leaves the old elements and
                    // the new ones before the failing one
                    return _one_at_a_time(p, where, ops, flags, mine, n, depth, old.data.get(), old.size, code, old_checked);
                } else if (!old_count && _shallow(in)) {
                    // elements that never open a frame (records of scalars
                    // and strings): read as read_elements adds them, one at
                    // a time, none made apart; a failure empties the
                    // container again, as it was (it held none)
                    struct Add {
                        PbReader* r;
                        const ValueOps* in;
                        const uint32_t* mine;
                        size_t n;
                        size_t next;
                        size_t base;
                        void* p;             // the container, where core holds it
                        AnchorAt where;
                        uint32_t depth;
                        uint8_t flags;
                        bool code;           // a program's own container: its adding the program's code
                    } add{this, in, mine, n, 0, base, p, where, depth, flags, code};
                    const size_t owed = _owed;
                    _owed = 0;
                    const bool ok = ops->read_elements(p, &add, [](void* c) {
                        auto* x = static_cast<Add*>(c);
                        if (x->code) [[unlikely]] {
                            // the program's own container's code before this
                            // call (its constructor or clear, the add of the
                            // element before): its place tested again (DESIGN
                            // 1568)
                            x->r->_ran();
                            x->r->_stays(x->p, x->where);
                        }
                        return x->next < x->n;
                    }, [](void* c, void* e) {
                        auto* x = static_cast<Add*>(c);
                        PbReader* r = x->r;
                        if (!r->_value(e, AnchorAt{}, x->in, x->flags, r->_at(x->mine[x->next++]), x->depth)) {
                            return false;
                        }
                        assert(r->_stack.size() == x->base);   // _shallow: no frame, the element on read_elements' stack
                        const bool settled = r->_settle();
                        r->_stays(x->p, x->where);   // core adds the element next: the container found again (DESIGN 1515, round 1)
                        return settled;
                    }, add.code ? +[](void* c) {
                        // core's test after the program's code no more() follows
                        // (its container built apart or gathered; DESIGN 1568)
                        auto* x = static_cast<Add*>(c);
                        x->r->_ran();
                        x->r->_stays(x->p, x->where);
                        return true;
                    } : nullptr);
                    _owed = owed;
                    if (!ok) {
                        _take(ops, _again(p, where), where, nullptr, 0);   // emptied again: a program's own built apart runs its default constructor and its assignment
                        return false;
                    }
                    return true;
                } else {
                    // apart, moved in at once at the end
                    tracked_ptr<const void> owner;
                    staged = ops->stage(total, owner);
                    if (!old_count) {
                        // read where they lie, the block kept by this local;
                        // from the one that opens a frame the rest by the
                        // frame, the block's hold then placed under the
                        // frames that element opened. What the field owes
                        // held aside, as above
                        const size_t acts = _acts.size();
                        const size_t held = _held.size();
                        const size_t owed = _owed;
                        _owed = 0;
                        while (next < total) {
                            void* e = static_cast<char*>(staged) + next * ops->stage_stride;
                            if (!_value(e, AnchorAt{}, in, flags, _at(mine[next++]), depth)) {
                                return false;
                            }
                            if (_stack.size() > base) {
                                break;
                            }
                            if (!_settle()) {
                                return false;
                            }
                        }
                        _owed = owed;
                        if (_stack.size() == base) {
                            _take(ops, _again(p, where), where, staged, total);
                            return true;
                        }
                        _hold_under(owner, acts, held);
                    } else {
                        (void)_hold(owner, staged);
                    }
                }
                Frame& fr = _push(KElements, depth);
                fr.begin = begin;
                fr.end = end;
                fr.p = p;
                fr.at = where;
                fr.ops = ops;
                fr.alt = in;
                fr.flags = flags;
                fr.mine = mine;
                fr.n = n;
                fr.next = next;
                fr.end_at = total;
                fr.staged = staged;
                fr.old_count = old_count;
                if (old.data) {
                    fr.old_at = old.data.get();
                    fr.olds = _olds.size();
                    _olds.push_back(std::move(old));
                }
                _under(base);
                return true;
            }
            const PbWire w = pb_wire_of(eo, flags);
            const bool packable = pb_packable(eo);
            const size_t had = ops->count(p);
            if (code) [[unlikely]] {
                p = _again(p, where);   // found again after its count
            }
            if (had != 0) {
                // a merge: the elements held before first, by a frame of
                // their own (_flat_merge), whose locals this path never pays
                return _flat_merge(p, where, ops, flags, w, packable, mine, n, depth, code);
            }
            return _flat_elements(p, where, ops, flags, w, packable, mine, n, depth, code, FlatOld{});
        }

        // A merge's flat or packable repeated field that holds elements: they
        // are written to the wire format and read in front of the new ones,
        // read back apart first where one may be refused (a value form's
        // setter, a text type's from_text, a string's UTF-8), the field
        // untouched until every old element reads back (DESIGN 1565, round 2)
        SGCL_NOINLINE bool PbReader::_flat_merge(void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, PbWire w, bool packable, const uint32_t* mine, size_t n,
                                                 uint32_t depth, bool code) {
            const ValueOps* in = ops->inner();
            TextBlock old;
            // what may refuse an old element read back: a string's UTF-8 is
            // watched by the writer, a field of strings checked over its
            // bytes (DESIGN 1565, round 3); a flat element holds no message
            // and no record's unknown fields (round 4)
            const Reread rr = _reread_refusal(in);
            Refusal refusal = rr.refusal;
            const bool watch = refusal == Refusal::watched && in->kind != ValueKind::string;
            size_t utf8_bad = SIZE_MAX;
            bool unknown_bad = false;
            pb_old_elements(p, ops, flags, views, old, watch && rr.strings, watch && rr.unknown, utf8_bad, unknown_bad);
            _ran();   // their getters and texts, the program's code
            p = _again(p, where);
            if (unknown_bad) [[unlikely]] {
                refusal = Refusal::may;
            }
            // the scalars' values read back apart (plain memory of the
            // call), and whether the strings' UTF-8 was checked
            OldValues values;
            bool ran = false;
            bool utf8_checked = false;
            if (!_old_read_back(ops, flags, reinterpret_cast<const uint8_t*>(old.data()), old.size(), refusal, utf8_bad, mine, n, depth, &values, ran,
                                utf8_checked)) {
                return false;
            }
            if (ran) [[unlikely]] {
                _ran();   // the elements' setters and texts, the program's code
                p = _again(p, where);
            }
            FlatOld f;
            f.old = reinterpret_cast<const uint8_t*>(old.data());
            f.old_end = f.old + old.size();
            if (ran && pb_takes_apart(in)) {
                f.takes = true;
                f.apart = values.v.data();
            } else if (utf8_checked) {
                f.takes = true;
            }
            return _flat_elements(p, where, ops, flags, w, packable, mine, n, depth, code, f);
        }

        // The elements of a flat or packable repeated field read into it by
        // core's read_elements: the old ones of a merge (f) first, then the
        // new ones, packed or not
        bool PbReader::_flat_elements(void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, PbWire w, bool packable, const uint32_t* mine, size_t n,
                                      uint32_t depth, bool code, const FlatOld& f) {
            const ValueOps* in = ops->inner();
            struct Ctx {
                PbReader* r;
                const ValueOps* in;
                uint8_t flags;
                PbWire w;
                bool packable;
                uint32_t depth;
                FlatOld old;                   // the elements held before, one occurrence each, read first
                const uint32_t* mine;
                size_t n;
                size_t next = 0;               // the next occurrence of mine
                uint32_t number = 0;           // the packed occurrence's number
                const uint8_t* q = nullptr;    // inside a packed occurrence: its next element
                const uint8_t* end = nullptr;
                void* p = nullptr;             // the container, where core holds it
                AnchorAt where{};
                bool code = false;             // a program's own container: its adding the program's code
            } ctx{this, in, flags, w, packable, depth, f, mine, n};
            ctx.p = p;
            ctx.where = where;
            ctx.code = code;
            // the element's own code (a text type's from_text) and a program's
            // own container's adding run inside core's call, which adds each
            // element to the container where it holds it: the container found
            // again at the end of each element's reading (DESIGN 1515, round 1).
            // Each element settles what it owes (a value form's plain view)
            // before the next is read, what the field owes held aside: else
            // the view stood over every later element, which was read past
            // the form's setter (DESIGN 1565)
            const size_t owed = _owed;
            _owed = 0;
            const bool read = ops->read_elements(p, &ctx, [](void* c) {
                auto* x = static_cast<Ctx*>(c);
                if (x->code) [[unlikely]] {
                    // the program's own container's clear, or the add of the
                    // element before: its place tested after them, before
                    // core touches it again (the in-place form gives this
                    // more() the point after its clear and each add; DESIGN
                    // 1568)
                    x->r->_ran();
                    x->r->_stays(x->p, x->where);
                }
                if (x->old.old < x->old.old_end || x->q < x->end) {
                    return true;
                }
                while (x->next < x->n) {
                    const PbOccurrence o = x->r->_at(x->mine[x->next]);
                    if (!x->packable || o.wire != PbWire::len) {
                        return true;   // an element of its own, read next
                    }
                    ++x->next;
                    x->number = o.number;
                    x->q = o.data;
                    x->end = o.data + o.size;
                    if (x->q < x->end) {
                        return true;
                    }
                }
                return false;
            }, [](void* c, void* e) {
                auto* x = static_cast<Ctx*>(c);
                if (x->old.old < x->old.old_end) {
                    // an old element read with its places in its own
                    // bytes, not in the input's (a message among them):
                    // the reader's bounds that element's, its places
                    // within its size
                    const uint8_t* begin = x->r->_begin;
                    const uint8_t* end = x->r->_end;
                    x->r->_begin = x->old.old;
                    x->r->_end = x->old.old_end;
                    PbOccurrence o{};
                    (void)x->r->_one(x->old.old, x->old.old_end, o);   // the library's own writing: well formed
                    x->r->_end = o.end;
                    if (x->old.takes) [[unlikely]] {
                        // read back apart already (_old_read_back): the
                        // setter or the UTF-8 test not run a second time
                        const uint64_t* from = x->old.apart;
                        if (from) {
                            ++x->old.apart;
                        }
                        if (pb_take_apart(x->in, from, e, o)) {
                            x->r->_begin = begin;
                            x->r->_end = end;
                            x->r->_stays(x->p, x->where);
                            return true;
                        }
                    }
                    const bool ok = x->r->_value(e, AnchorAt{}, x->in, x->flags, o, x->depth) && x->r->_settle();
                    x->r->_begin = begin;
                    x->r->_end = end;
                    x->r->_stays(x->p, x->where);
                    return ok;
                }
                if (x->q < x->end) {
                    PbOccurrence one{};
                    if (!x->r->_packed_element(x->q, x->end, x->number, x->w, one)) {
                        return false;
                    }
                    const bool ok = x->r->_value(e, AnchorAt{}, x->in, x->flags, one, x->depth) && x->r->_settle();
                    x->r->_stays(x->p, x->where);
                    return ok;
                }
                const bool ok = x->r->_value(e, AnchorAt{}, x->in, x->flags, x->r->_at(x->mine[x->next++]), x->depth) && x->r->_settle();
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
            _owed += owed;   // an element that failed leaves its own above the field's
            return read;
        }


        bool PbReader::_one_at_a_time(void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, const uint32_t* mine, size_t n, uint32_t depth, const uint8_t* old,
                                      size_t old_size, bool code, bool old_checked) {
            if (!_stack_left(_begin + mine[0])) {
                return false;
            }
            struct One {
                PbReader* r;
                const ValueOps* in;
                const uint32_t* mine;
                size_t n;
                size_t next;
                size_t base;
                const uint8_t* begin;    // the field's bounds, the frames an element ran left others
                const uint8_t* end;
                const uint8_t* old;      // the elements held before, one occurrence each, read first
                const uint8_t* old_end;
                void* p;                 // the container, where core holds it
                AnchorAt where;
                uint32_t depth;
                uint8_t flags;
                bool code;               // a program's own container: its adding the program's code
                bool old_checked;        // the old elements' strings found UTF-8 as written (_old_read_back)
            } one{this, ops->inner(), mine, n, 0, _stack.size(), _begin, _end, old, old + old_size, p, where, depth, flags, code, old_checked};
            // what the field owes held aside: each element settles its own
            const size_t owed = _owed;
            _owed = 0;
            const bool ok = ops->read_elements(p, &one, [](void* c) {
                auto* x = static_cast<One*>(c);
                if (x->code) [[unlikely]] {
                    // the program's own container's clear, or the add of the
                    // element before: its place tested after them, before
                    // core touches it again (the in-place form gives this
                    // more() the point after its clear and each add; DESIGN
                    // 1568)
                    x->r->_ran();
                    x->r->_stays(x->p, x->where);
                }
                return x->old < x->old_end || x->next < x->n;
            }, [](void* c, void* e) {
                auto* x = static_cast<One*>(c);
                PbReader* r = x->r;
                PbOccurrence o{};
                // an old element's strings, which the old elements' writer
                // found UTF-8, are not checked again while it is read whole
                // here, its frames included (DESIGN 1565, round 3)
                struct Known {
                    PbReader* r;
                    ~Known() {
                        r->_utf8_known = false;
                    }
                } known{r};
                if (x->old < x->old_end) {
                    // an old element read with its places in its own bytes
                    r->_begin = x->old;
                    r->_end = x->old_end;
                    (void)r->_one(x->old, x->old_end, o);   // the library's own writing: well formed
                    r->_end = o.end;
                    r->_utf8_known = x->old_checked;
                } else {
                    r->_begin = x->begin;
                    r->_end = x->end;
                    o = r->_at(x->mine[x->next++]);
                }
                // its frames run here to their end (the stack-left net above, DESIGN 1502)
                const bool read = r->_inside_end(r->_value(e, AnchorAt{}, x->in, x->flags, o, x->depth), x->base);
                r->_begin = x->begin;
                r->_end = x->end;
                // core adds the element to the container next: the
                // container found again after the element's code (DESIGN
                // 1515, round 1)
                r->_stays(x->p, x->where);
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

        bool PbReader::_map(void* p, AnchorAt where, const ValueOps* ops, uint8_t key_flags, uint8_t value_flags, const uint32_t* mine, size_t n, uint32_t depth) {
            PbScratch& scratch = _scratch_at(depth);
            std::vector<PbMapEntry>& entries = scratch.entries;
            std::vector<uint32_t>& slots = scratch.slots;   // past 16 entries: open addressing, an entry's index + 1
            entries.clear();
            slots.clear();
            const ValueOps* kops = ops->key();
            const PbWire key_wire = kops->kind == ValueKind::boolean ? PbWire::varint : pb_wire_of(kops, key_flags);
            std::string text, other;
            auto same = [&](const PbMapEntry& x, uint32_t h) {
                if (x.hash != h) {
                    return false;
                }
                _key_text(kops, key_flags, x.key, other);
                return other == text;
            };
            auto place = [&](uint32_t index) {
                const size_t mask = slots.size() - 1;
                size_t i = entries[index].hash & mask;
                while (slots[i]) {
                    i = (i + 1) & mask;
                }
                slots[i] = index + 1;
            };
            for (size_t k = 0; k < n; ++k) {
                const PbOccurrence o = _at(mine[k]);
                if (!_wire_is(o, PbWire::len)) {
                    return false;
                }
                PbMapEntry e{PbNone, PbNone, 0};
                const bool ok = _walk(o.data, o.data + o.size, [&](const PbOccurrence& part) {
                    if (part.number == 1) {
                        if (part.wire != key_wire) {
                            return _fail(errc::type_mismatch, part.start, "a map's key of another wire type");
                        }
                        if (_o.check_utf8 && kops->kind == ValueKind::string && !_utf8_known &&
                            !utf8_text_valid(reinterpret_cast<const char*>(part.data), reinterpret_cast<const char*>(part.data + part.size))) {
                            return _fail(errc::invalid_utf8, part.start, "a map's string key of invalid UTF-8");
                        }
                        e.key = uint32_t(part.start - _begin);
                    } else if (part.number == 2) {
                        e.value = uint32_t(part.start - _begin);
                    }
                    return true;
                });
                if (!ok) {
                    return false;
                }
                _key_text(kops, key_flags, e.key, text);
                e.hash = uint32_t(sgcl::detail::KeyedHash()(std::string_view(text)));
                // a key given again: the last entry's value wins (a scan
                // of a few entries, a table of many)
                bool replaced = false;
                if (slots.empty()) {
                    for (auto& x : entries) {
                        if (same(x, e.hash)) {
                            x.value = e.value;
                            replaced = true;
                            break;
                        }
                    }
                } else {
                    const size_t mask = slots.size() - 1;
                    for (size_t i = e.hash & mask; slots[i]; i = (i + 1) & mask) {
                        if (same(entries[slots[i] - 1], e.hash)) {
                            entries[slots[i] - 1].value = e.value;
                            replaced = true;
                            break;
                        }
                    }
                }
                if (replaced) {
                    continue;
                }
                entries.push_back(e);
                if (entries.size() >= 16 && slots.size() < 2 * entries.size()) {
                    // a table of twice the entries at least, built again as it grows
                    slots.assign(std::bit_ceil(3 * entries.size()), 0);   // 8 to 24 bytes an entry, at most half full
                    for (size_t i = 0; i < entries.size(); ++i) {
                        place(uint32_t(i));
                    }
                } else if (!slots.empty()) {
                    place(uint32_t(entries.size() - 1));
                }
            }
            const ValueOps* value = ops->inner();
            // the keys' from_text but a string's, an integer's, a boolean's,
            // a program's own map's count and filling: the program's code,
            // the counter raised before them and after (pitfall 35)
            const bool code = !pb_key_runs_no_code(kops) || _anchors.program_container(ops);
            struct Raise {
                PbReader* r;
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
            const bool merging = ops->count(p) != 0 && ops->merge_entries;
            if (code) [[unlikely]] {
                p = _again(p, where);   // found again after its count
            }
            const bool deep = !merging && !_flat(value);
            if (deep && _in_place == InPlace) {
                // values that may hold messages, past InPlace: made apart,
                // filled by a frame, moved in under their keys at its end;
                // a key the key type does not read found first, refused
                // after the values before it, as read_entries refuses it
                const size_t bad = _first_bad_key(p, ops, key_flags, depth);
                if (code) [[unlikely]] {
                    _ran();
                    p = _again(p, where);   // the map found again after its keys' texts
                }
                tracked_ptr<const void> owner;
                void* block = ops->stage(entries.size(), owner);
                void* staged = _hold(owner, block);
                Frame& fr = _push(KEntries, depth);
                fr.p = p;
                fr.at = where;
                fr.ops = ops;
                fr.staged = staged;
                fr.n = entries.size();
                fr.end_at = bad;
                fr.flags = value_flags;
                fr.key_flags = key_flags;
                fr.fail_at = _begin + mine[0];
                return true;
            }
            if (merging && !_flat(value) && !_stack_left(_begin + mine[0])) {
                return false;
            }
            struct Ctx {
                PbReader* r;
                const ValueOps* key;
                uint8_t key_flags;
                const ValueOps* value;
                uint8_t value_flags;
                uint32_t depth;
                std::vector<PbMapEntry>* entries;
                std::string text;              // the key given last: kept until its value is read
                size_t next = 0;
                void* p = nullptr;             // the map, where core holds it
                AnchorAt where{};
                bool code = false;             // the keys' from_text, a program's own map
                bool own = true;               // a map of the library's or std's (own_iteration)
            } ctx{this, kops, key_flags, value, value_flags, depth, &entries, std::string()};
            ctx.p = p;
            ctx.where = where;
            ctx.code = code;
            ctx.own = ops->own_iteration;
            // core makes each key (its from_text) after this callback gives
            // its text, reads its value, then puts the entry into a map of its
            // own (read_entries, assigned to the map after the last call) or
            // into the map (merge_entries): the map found again at the end of
            // each value's reading and, where the keys or the map run the
            // program's code, at each call after the first, the last
            // included (DESIGN 1515, round 1)
            const KeyFn next = [](void* c, std::string_view& key) {
                auto* x = static_cast<Ctx*>(c);
                if ((x->next || !x->own) && x->code) [[unlikely]] {   // before the first: a program's own map's default constructor (DESIGN 1564)
                    x->r->_ran();   // the entry before put: a program's key compared or hashed, a program's map
                    x->r->_stays(x->p, x->where);
                }
                if (x->next >= x->entries->size()) {
                    return false;
                }
                x->r->_key_text(x->key, x->key_flags, (*x->entries)[x->next].key, x->text);
                key = x->text;
                return true;
            };
            const ReadFn read = [](void* c, void* v) {
                auto* x = static_cast<Ctx*>(c);
                if (x->code) [[unlikely]] {
                    x->r->_ran();   // the key made from its text
                }
                const PbMapEntry e = (*x->entries)[x->next++];
                if (e.value == PbNone) {
                    // the value's default; a message behind a pointer an
                    // empty one, as protoc reads it (package 1242, round 1)
                    if (x->value->kind == ValueKind::pointer && x->value->inner()->kind == ValueKind::record) {
                        x->value->emplace(v);
                        x->r->_hold_pointed(v, x->value);
                    }
                    x->r->_stays(x->p, x->where);
                    return true;
                }
                // read inside the map's own call: a flat value whole; one
                // that may hold messages, InPlace deep at most, its frames
                // run here (DESIGN 1227, round 2); in a merge into a map that
                // holds entries any value, its frames run here (under the
                // net of the stack)
                PbReader* r = x->r;
                const uint8_t* begin = r->_begin;
                const uint8_t* end = r->_end;
                const size_t owed = r->_owed;
                r->_owed = 0;
                const size_t base = r->_stack.size();
                const bool ok = r->_inside_end(r->_value(v, AnchorAt{}, x->value, x->value_flags, r->_at(e.value), x->depth), base);
                r->_begin = begin;   // the frames' steps set them
                r->_end = end;
                r->_owed = owed;
                r->_stays(x->p, x->where);   // core puts the entry next
                return ok;
            };
            _in_place += deep;
            const EntryStatus s = merging ? ops->merge_entries(p, &ctx, next, read) : ops->read_entries(p, &ctx, next, read);
            _in_place -= deep;
            if (s == EntryStatus::bad_key) {
                return _fail(errc::type_mismatch, _begin + mine[0], "a map's key its type does not read");
            }
            return s == EntryStatus::done;
        }


        size_t PbReader::_first_bad_key(void* p, const ValueOps* ops, uint8_t key_flags, uint32_t depth) {
            const std::vector<PbMapEntry>& entries = _scratch_at(depth).entries;
            const ValueOps* kops = ops->key();
            switch (kops->kind) {
                case ValueKind::string:
                case ValueKind::boolean:
                    return entries.size();   // every text a string, "true" and "false" a bool
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer: {
                    if (kops->size >= 4) {
                        return entries.size();   // a 32- or 64-bit value of its own width
                    }
                    // a narrower key from a 32-bit value: within its range
                    const bool is_signed = kops->kind == ValueKind::signed_integer;
                    const int64_t lo = is_signed ? -(int64_t(1) << (8 * kops->size - 1)) : 0;
                    const int64_t hi = is_signed ? (int64_t(1) << (8 * kops->size - 1)) - 1 : (int64_t(1) << (8 * kops->size)) - 1;
                    for (size_t i = 0; i < entries.size(); ++i) {
                        const uint32_t key = entries[i].key;
                        if (key == PbNone) {
                            continue;   // 0
                        }
                        const uint64_t v = _at(key).varint;
                        int64_t x;
                        if (!is_signed) {
                            x = int64_t(uint32_t(v));
                        } else if ((key_flags & Zigzag) && !(key_flags & Fixed)) {
                            x = int64_t(int32_t(uint32_t(v) >> 1) ^ -int32_t(uint32_t(v) & 1));
                        } else {
                            x = int64_t(int32_t(uint32_t(v)));
                        }
                        if (x < lo || x > hi) {
                            return i;
                        }
                    }
                    return entries.size();
                }
                default: {
                    // a key type of its own text: asked of read_entries a key
                    // at a time, its reading of the value refused at once, so
                    // that the map is not changed
                    struct Probe {
                        PbReader* r;
                        const ValueOps* key;
                        uint8_t key_flags;
                        uint32_t place;
                        std::string text;
                        bool given = false;
                    };
                    for (size_t i = 0; i < entries.size(); ++i) {
                        Probe probe{this, kops, key_flags, entries[i].key, std::string()};
                        const EntryStatus s = ops->read_entries(p, &probe, [](void* c, std::string_view& key) {
                            auto* x = static_cast<Probe*>(c);
                            if (x->given) {
                                return false;
                            }
                            x->given = true;
                            x->r->_key_text(x->key, x->key_flags, x->place, x->text);
                            key = x->text;
                            return true;
                        }, [](void*, void*) { return false; });
                        if (s == EntryStatus::bad_key) {
                            return i;
                        }
                    }
                    return entries.size();
                }
            }
        }

        auto PbReader::_scratch_at(uint32_t depth) -> PbScratch& {
            while (_scratch.size() <= depth) {
                _scratch.push_back(std::make_unique<PbScratch>());
                // room for the places of a message of 32 fields given, inline
                // in the depth's block: such a message is indexed by one walk
                // the first time its depth is read (package 1242)
                _scratch.back()->order.resize(32);
            }
            return *_scratch[depth];
        }
    }
}
