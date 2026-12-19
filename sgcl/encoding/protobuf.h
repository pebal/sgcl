//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/frame_stack.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/encoding/detail/text_block.h>
#include <sgcl/encoding/error.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/json.h>
#include <sgcl/core/aliases.h>
#include <sgcl/encoding/detail/anchors.h>
#include <sgcl/encoding/detail/held_store.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The operations of the types and their tables are core's (core/detail/value_ops.h)
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
}

// Protocol Buffers: the wire format of proto2 and proto3 and proto3's JSON
// mapping, for a program's types described by describe(field_list&) with the
// numbers of their fields (f.add("name", name).number(1)), as the generator
// tools/sgcl_protoc.py writes them from .proto files.
//
//     struct person {
//         string name;
//         int32_t id = 0;
//         vector<string> emails;
//         vector<byte> unknown;
//
//         void describe(field_list& f) {
//             f.add("name", name).number(1);
//             f.add("id", id).number(2);
//             f.add("emails", emails).number(3);
//             f.keep_unknown(unknown);
//         }
//     };
//
//     vector<byte> wire = protobuf::encode(p);
//     auto back = protobuf::decode<person>(wire);
//
// A field's type gives its wire type: bool, the integers and the enums are
// varints (zigzag(): sint32, sint64; fixed(): fixed32, fixed64, sfixed32,
// sfixed64), float and double fixed32 and fixed64, a string and a
// vector<byte> length-delimited, a type with describe() a message; optional,
// tracked_ptr and a container of them the field's presence and repetition; a
// map a repeated entry of a key (1) and a value (2); an optional<variant>
// with oneof() a oneof. A repeated number is written packed unless
// unpacked(), and read either way. A scalar without presence (a plain member)
// is written when it is not its default, as proto3 writes it, or always when
// it is required() (proto2's required). Fields are written in the order of
// their numbers, the unknown ones kept by keep_unknown after them, as protoc
// writes them.
namespace sgcl::inline v1::encoding {
    class protobuf {
    public:
        using error = encoding::error;

        // What a decoding accepts: messages inside one another, and whether a
        // string field must hold UTF-8 (proto3's rule; proto2 has none)
        struct options {
            uint32_t max_depth = 100;
            bool check_utf8 = true;
        };

        // The message in the wire format
        template<class T>
        static vector<byte> encode(const T& message);

        // The message through a view of its type: the view's entries by
        // their numbers (field_options::number); invalid_argument for a
        // record of a type with no view
        template<class T>
        static vector<byte> encode(const T& message, const mapper_view<T>& view);

        // A message from the wire format. errc::unexpected_end for a
        // value cut short, errc::syntax for a wire type the field cannot
        // have, a field number 0 or a group, errc::out_of_range for a varint
        // past ten bytes, errc::invalid_utf8, errc::depth_limit; the offset
        // of the field and the path of its names
        template<class T>
        static expected<T, error> decode(span<const byte> data);
        template<class T>
        static expected<T, error> decode(span<const byte> data, const options& o);

        // The message read into one there is: its fields set, its repeated
        // fields appended, its messages merged, as protobuf merges.
        // Not caught, by decode and merge alike: a constructor, a move or a
        // destructor of a described type that changes the value being read
        // (lets go of, moves or erases any part of it) leaves what follows
        // undefined, on three roads: the object a pointer leads to where no
        // hold is taken, a merge's message itself, a message held by value
        // in a container's element or an optional. It stands while core
        // gives no answer on a type's special members; with one, the reader
        // would hold and find again what such members may change (DESIGN
        // 1609)
        template<class T>
        static expected<void, error> merge(T& message, span<const byte> data);
        template<class T>
        static expected<void, error> merge(T& message, span<const byte> data, const options& o);

        // The same through a mapper: its writable entries by their numbers,
        // through their setters (a field the mapper does not write is
        // passed over; unknown fields are kept only by a default view's
        // keep_unknown)
        template<class T>
        static expected<T, error> decode(span<const byte> data, const mapper<T>& m);
        template<class T>
        static expected<T, error> decode(span<const byte> data, const mapper<T>& m, const options& o);
        template<class T>
        static expected<void, error> merge(T& message, span<const byte> data, const mapper<T>& m);
        template<class T>
        static expected<void, error> merge(T& message, span<const byte> data, const mapper<T>& m, const options& o);

        // proto3's JSON mapping: the fields by their lowerCamelCase names,
        // 64-bit integers as strings, bytes in base64, enums by their names,
        // the defaults left out
        template<class T>
        static json to_json(const T& message);
        template<class T>
        static json to_json(const T& message, const mapper_view<T>& view);

        // And back: a field by its lowerCamelCase or its own name, a number
        // as a number or a string, an enum by its name or its number, bytes
        // in either base64, null for the default
        template<class T>
        static expected<T, error> from_json(const json& value);
        template<class T>
        static expected<T, error> from_json(const json& value, const mapper<T>& m);
    };

    namespace detail {
        enum class PbWire : uint8_t {
            varint = 0,
            i64 = 1,
            len = 2,
            sgroup = 3,
            egroup = 4,
            i32 = 5
        };

        SGCL_INLINE_HOT void pb_varint(TextBlock& out, uint64_t v) {
            char buf[10];
            size_t n = 0;
            while (v >= 0x80) {
                buf[n++] = char(uint8_t(v) | 0x80);
                v >>= 7;
            }
            buf[n++] = char(v);
            out.append(buf, n);
        }

        SGCL_INLINE_HOT void pb_tag(TextBlock& out, uint32_t number, PbWire w) {
            pb_varint(out, uint64_t(number) << 3 | uint64_t(w));
        }

        SGCL_INLINE_HOT void pb_fixed32(TextBlock& out, uint32_t v) {
            char b[4] = {char(v), char(v >> 8), char(v >> 16), char(v >> 24)};
            out.append(b, 4);
        }

        SGCL_INLINE_HOT void pb_fixed64(TextBlock& out, uint64_t v) {
            pb_fixed32(out, uint32_t(v));
            pb_fixed32(out, uint32_t(v >> 32));
        }

        SGCL_INLINE_HOT uint64_t pb_zigzag(int64_t v) noexcept {
            return (uint64_t(v) << 1) ^ uint64_t(v >> 63);
        }

        SGCL_INLINE_HOT int64_t pb_unzigzag(uint64_t v) noexcept {
            return int64_t(v >> 1) ^ -int64_t(v & 1);
        }

        // The wire type of a scalar's ops and options
        SGCL_API PbWire pb_wire_of(const ValueOps* ops, uint8_t flags) noexcept;

        // The encodings of a map's key and value as the flags of a field
        // (Zigzag, Fixed): key_zigzag() and the rest, a map field's own
        // zigzag() its key's as before
        SGCL_INLINE_HOT uint8_t pb_key_flags(const MapperEntry& f) noexcept {
            return uint8_t(((f.map_flags & KeyZigzag) || (f.flags & Zigzag) ? Zigzag : 0) | (f.map_flags & KeyFixed ? Fixed : 0));
        }

        SGCL_INLINE_HOT uint8_t pb_value_flags(const MapperEntry& f) noexcept {
            return uint8_t((f.map_flags & ValueZigzag ? Zigzag : 0) | (f.map_flags & ValueFixed ? Fixed : 0));
        }

        // Whether a field's type is a message: a record behind any number of
        // optionals and pointers (an optional of a pointer included; the
        // type's levels, never the input's)
        SGCL_INLINE_HOT bool pb_is_message(const ValueOps* ops) noexcept {
            while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                ops = ops->inner();
            }
            return ops->kind == ValueKind::record;
        }

        // The text of a map's key that an entry without one has: its type's
        // default (an absent field of a message is its default, the key of
        // an entry too)
        SGCL_API std::string pb_default_key(const ValueOps* key) noexcept;

        // Whether a kind is a number packed in a repeated field
        SGCL_API bool pb_packable(const ValueOps* ops) noexcept;

        // The value form of the view in force over a value of ops, with its
        // getter (writing) or its setter (reading), or nullptr: a scalar's, a
        // record's whose view has no named entries. A repeated field's
        // elements under one are of the form's value type (DESIGN 1565)
        SGCL_API const MapperAccessor* pb_value_form(const ViewSet& views, const ValueOps* ops, bool reading) noexcept;

        // A field's number; a oneof's, the number of its alternative
        // that is set (the first one's when none is), of the value (p, ops)
        SGCL_API uint32_t pb_number_of(const MapperTable& list, const MapperEntry& f, const void* p, const ValueOps* ops) noexcept;

        // An entry's number, its getter called for a oneof read through one
        SGCL_API uint32_t pb_entry_number(const MapperTable& list, const MapperEntry& f, const void* object);

        // --- writing ---

        class PbWriter {
        public:
            explicit PbWriter(TextBlock& out) noexcept
            : _out(out) {
            }

            PbWriter(const PbWriter&) = delete;
            PbWriter& operator=(const PbWriter&) = delete;

            // One value as a field of its own, present: an element read
            // again in a merge
            SGCL_API void write_one(uint32_t number, const void* p, const ValueOps* ops, uint8_t flags);

            // The elements of a vector, a deque or a fixed array (p, of ops)
            // as fields of their own, by index, as a repeated field's: a
            // merge's old elements written again (DESIGN 1502, round 2)
            SGCL_API void write_elements(uint32_t number, const void* p, const ValueOps* ops, uint8_t flags);

            // The messages a message may hold inside one another when
            // written (decode takes 100 by default): a cycle of tracked_ptr
            // ends here. A bound of the value, not of the thread's stack:
            // the walk goes by frames of its own (DESIGN 1227), a level a
            // frame of about a hundred bytes, the first eight inside the
            // writer, the deeper ones on the heap. A set's, a map's and a
            // list's elements are written inside the container's own
            // iteration, by calls (DESIGN 1502): nesting through them is
            // bounded by the stack left as well, invalid_argument "messages
            // nested too deep for the thread's stack" past it
            static constexpr uint32_t MaxDepth = 128;
            // The messages deep a field that may hold messages is written in
            // its place, by calls, inside the message a frame or the call
            // writes; deeper ones by frames (DESIGN 1227, round 1)
            static constexpr uint32_t InPlace = 2;

            SGCL_API void message(const void* p, const ValueOps* ops);

            // The views of the call and of the entries the writer is in
            ViewSet views;

            // A record no view reaches: the first one met, for the error
            const ValueOps* no_view = nullptr;

            // A merge's old elements (pb_old_elements): every string written,
            // a map's string key included, watched for UTF-8; utf8_bad the
            // place in the output of the first that is not (SIZE_MAX: none),
            // inside the occurrence of the old element that holds it
            // (DESIGN 1565, round 3)
            bool watch_utf8 = false;
            size_t utf8_bad = SIZE_MAX;
            SGCL_API void _watch(std::string_view text) noexcept;
            // ... and every record's kept unknown fields, unknown_bad when
            // one's bytes would not read back as unknown fields alone (a
            // field cut short, a group, a number the reader takes) (DESIGN
            // 1565, round 4)
            bool watch_unknown = false;
            bool unknown_bad = false;
            // ... and no field refused that protobuf has no form for (a list
            // inside a list: DESIGN 1653): written without a value, for the
            // reader to refuse with the merge's own error
            bool old_elements = false;
            SGCL_API void _watch_unknown(const MapperTable& list, const vector<byte>& u) noexcept;
            SGCL_API void _put_unknown(const MapperTable& list, const vector<byte>& u);

        private:
            // A level of the walk: a message whose fields are written one
            // after another, or the elements of a vector, a deque or a fixed
            // array that may hold messages, by index. Plain data: what it
            // points at is kept by the value written or by _held (a getter's
            // value, an object a pointer led to: _hold_pointed); a place
            // inside a vector's, a deque's or a fixed array's element by
            // value is kept by its anchor (at), found again by the
            // container and the index after the program's code ran (DESIGN
            // 1502, round 2). At its end it fixes the lengths written in
            // front of it (closes), takes back the views put in force over
            // it and lets go of the values held and the anchors made for it
            struct Frame {
                const MapperTable* list;   // a message's fields
                const void* p;             // the message, the container (at None: as it is)
                AnchorAt at;
                const ValueOps* ops;       // the container's
                const ValueOps* in;        // the elements' type
                size_t next;               // the next field (or place in _order), element
                size_t end;
                size_t order;              // a message: its fields sorted, from here in _order (SIZE_MAX: in the list's order)
                size_t element;            // the elements: their anchor, moved to each
                size_t held;               // _held's size to go back to; SIZE_MAX: none
                size_t anchors;            // _anchors' size to go back to; SIZE_MAX: none
                uint32_t number;
                uint32_t closes;
                uint32_t view_pops;
                uint32_t depths;           // messages ending with this one (Owed::depths)
                uint8_t flags;             // the elements' encoding (Zigzag, Fixed)
                uint8_t kind;
            };

            static constexpr uint8_t KMessage = 0;
            static constexpr uint8_t KElements = 1;

            // What the value being written owes at its end: taken by the
            // frame it opens, or done at once when it opens none
            struct Owed {
                uint32_t closes = 0;
                uint32_t view_pops = 0;
                size_t held = SIZE_MAX;
                size_t anchors = SIZE_MAX;
                uint32_t depths = 0;   // messages written to their last field, their depth counted until then
            };

            // A message's last field, written in its place: a message whose
            // last field is a message (a chain, a list's next) opens no frame
            // for itself, what it owes taken over by that field's value
            struct Tail {
                const void* p;
                AnchorAt at;
                const ValueOps* ops;
                uint32_t number;
                uint8_t flags;
                bool present;
            };

            static constexpr uint8_t OWhole = 0;    // written whole, no frame
            static constexpr uint8_t OOpened = 1;   // a frame opened on top
            static constexpr uint8_t OTail = 2;     // its fields but the last written; the last one to write (Tail)

            // The frames on top of base run to their end
            SGCL_API void _run(size_t base);

            SGCL_API void _step(Frame& fr);

            SGCL_API void _finish();

            // What is owed done now: the value opened no frame
            SGCL_API void _settle();

            SGCL_INLINE_HOT void _settle_owed() {
                if (_owed.closes | _owed.view_pops | _owed.depths || (_owed.held & _owed.anchors) != SIZE_MAX) {
                    _settle();
                }
            }

            // The frames pushed from base on, the last one pushed moved to
            // base: it goes on after the others
            SGCL_API void _under(size_t base) noexcept;

            // A length's place put at i of _opens: closed after those above
            SGCL_API void _open_at(size_t i, size_t at);

            // A message (its tag and the place of its length, at, written
            // before; SIZE_MAX: the call's message), at where: its fields written
            // in their places while none opens a frame (OWhole); from the
            // first that opens one, the rest by a frame of its own under
            // that one's, its length closed at its end (OOpened); or its
            // last field left to the caller, which owes its length (OTail,
            // tail set). OWhole also when it has no view (no_view set)
            SGCL_API uint8_t _open_message(const void* p, AnchorAt where, const ValueOps* ops, Tail& tail, size_t at);

            // Whether f, at next of the fields to write, is the message's
            // last and writes a value _put takes whole (tail set to it)
            SGCL_API bool _tail(const MapperTable& list, const MapperEntry& f, const void* p, AnchorAt where, size_t next, size_t end, size_t order, Tail& tail);

            SGCL_API Frame& _push(uint8_t kind);

            // An entry of the object: its value in place or by its getter;
            // true when it opened a frame
            SGCL_INLINE_HOT bool _entry(const MapperTable& list, const MapperEntry& f, const void* object, AnchorAt where) {
                if (!(f.flags & (GetsThrough | Viewed))) [[likely]] {
                    return _field(list, f, f.at(object), anchored_member(where, f.offset), f.ops);
                }
                return _entry_through(list, f, object, where);
            }

            SGCL_API SGCL_NOINLINE bool _entry_through(const MapperTable& list, const MapperEntry& f, const void* object, AnchorAt where);

            SGCL_API bool _field(const MapperTable& list, const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops);

            // A oneof's alternative i set, of alt, about to be written: an
            // invalid_argument where protobuf has no form for it
            SGCL_API SGCL_NOINLINE void _alternative(const MapperTable& list, const MapperEntry& f, size_t i, const ValueOps* alt);

            // One value of a field: present (an optional, a oneof's
            // alternative, required) is written even when it is its
            // default; true when it opened a frame (a message)
            SGCL_API bool _put(uint32_t number, const void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, bool present);

            // A scalar, a text or bytes, no view in force over its type
            SGCL_API void _put_leaf(uint32_t number, const void* p, const ValueOps* ops, uint8_t flags, bool present);

            SGCL_API SGCL_NOINLINE bool _put_value_form(const MapperAccessor& a, uint32_t number, const void* p, uint8_t flags, bool present);

            // A bytes value of a sequence of the program's own: its count and
            // its data the program's code, the place found again after each
            SGCL_API SGCL_NOINLINE void _own_bytes(uint32_t number, const void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, bool present);

            // Whether a value of the type is written whole where it is met:
            // a scalar, a text, bytes of the library's or std's, with no view
            // of its type in force; never bytes of a sequence of the
            // program's own, whose count and data, the program's code, are
            // asked apart, its place found again after each (_own_bytes);
            // called per field
            SGCL_INLINE_HOT bool _leaf(const ValueOps* ops) const noexcept {
                switch (ops->kind) {
                    case ValueKind::boolean:
                    case ValueKind::signed_integer:
                    case ValueKind::unsigned_integer:
                    case ValueKind::floating:
                    case ValueKind::enumeration:
                    case ValueKind::string:
                    case ValueKind::text:
                        break;
                    case ValueKind::sequence:
                    case ValueKind::fixed:
                        if (!ops->bytes || ops->calls_program) {
                            return false;
                        }
                        break;
                    default:
                        return false;
                }
                return views.empty() || !views.find(ops);
            }

            // A getter's value kept until the value written ends
            SGCL_API const void* _hold(tracked_ptr<const void> value);

            // The place p at where again, after the program's code may have
            // run: as it is when it lies in no anchored value; else found
            // again when that code ran; gone (an optional emptied, another
            // alternative, an element past the count) a std::logic_error
            // (DESIGN 1514); called per field of an anchored message
            SGCL_INLINE_HOT const void* _again(const void* p, AnchorAt where) {
                if (where.anchor == Anchors::None) {
                    return p;
                }
                const void* q = _anchors.place(where);
                if (!q) [[unlikely]] {
                    _gone();
                }
                return q;
            }

            // What encode throws where the value it writes is gone (DESIGN 1514)
            [[noreturn]] SGCL_API static void _gone();

            // An anchor of a step from the place at where (holder: the
            // optional's or the variant's place, which lies there), made now
            // and kept until the value written ends
            SGCL_API AnchorAt _anchor(AnchorAt where, const void* holder, uint8_t kind, const ValueOps* ops, size_t index, const void* place);

            // The value of an optional or the alternative of a variant
            // (holder, of ops; place: the value): its own anchor wherever it
            // lies, so that the program's code that empties the optional or
            // switches the variant, at any level above, is seen (DESIGN 1515)
            SGCL_INLINE_HOT AnchorAt _inside_holder(AnchorAt where, const void* holder, uint8_t kind, const ValueOps* ops, size_t index, const void* place) {
                return _anchor(where, holder, kind, ops, index, place);
            }

            // The object the pointer at place (of ops) leads to, held until
            // the value written ends, where it may hold messages: a frame
            // keeps it by its place alone, past the eighth in memory the
            // collector does not read, while the program's code (a getter, a
            // value form) runs (DESIGN 1502); called per pointer
            SGCL_INLINE_HOT void _hold_pointed(const void* place, const ValueOps* ops) {
                if (ops->kind == ValueKind::pointer && !_leaf(ops->inner())) {
                    (void)_hold(ops->pointer_of(place));
                }
            }

            SGCL_API static bool _is_default(const void* p, const ValueOps* ops);

            // A scalar's value, its tag written
            SGCL_API void _scalar(const void* p, const ValueOps* ops, uint8_t flags);

            // A length opened in front of what follows, and the last one
            // opened fixed: one byte kept for it, the usual one; a longer
            // length moves what was written after it right by the rest
            SGCL_INLINE_HOT void _open() {
                _opens.push() = _out.size();
                _out.push_back(0);
            }

            SGCL_API void _close();

            // The length kept at at fixed: one byte, the usual one, here
            SGCL_INLINE_HOT void _close_at(size_t at) {
                const size_t n = _out.size() - at - 1;
                if (n < 0x80) [[likely]] {
                    _out.mutable_data()[at] = char(n);
                    return;
                }
                _close_long(at, n);
            }

            SGCL_API void _close_long(size_t at, size_t n);

            // A packed run or a map's entry of leaves written after its
            // length (no frame opens inside: the place kept here)
            template<class F>
            void _nested(F&& body) {
                const size_t at = _out.size();
                _out.push_back(0);
                body();
                _close_at(at);
            }

            SGCL_API bool _repeated(const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops);

            // A vector's, a deque's, a fixed array's elements that may hold
            // messages, by index; true when a frame opened (a frame of its
            // own: _repeated's, which every level of messages nested through
            // a list or a set takes, keeps its size)
            SGCL_API SGCL_NOINLINE bool _indexed_elements(const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops);

            // Any other container's elements that may hold messages, inside
            // its own iteration, by calls, the stack left asked first
            SGCL_API SGCL_NOINLINE void _called_elements(const MapperEntry& f, const void* p, const ValueOps* ops);

            // A list's, a set's of std's whose elements' writing runs the
            // program's code: from copies of its elements made first
            // (DESIGN 1564); false: an element the copy cannot take, nothing
            // written (the container's own iteration then)
            SGCL_API SGCL_NOINLINE bool _copied(const MapperEntry& f, const void* p, const ValueOps* ops);

            // A list's, a set's of the library's node containers
            // (elements_held) whose elements' writing may run the program's
            // code, in its own order: every element's node held, one the
            // code erased meanwhile passed over, one it added not given, the
            // element kept by a held anchor, its own code erasing it a
            // std::logic_error (DESIGN 1514; package 1576)
            SGCL_API SGCL_NOINLINE void _held_elements(const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops);

            // A repeated field whose elements a view's value form a gives as
            // numbers: packed from the form's values (DESIGN 1565); false,
            // nothing written, where a view stands over the form's own value
            SGCL_API SGCL_NOINLINE bool _packed_forms(const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops, const MapperAccessor& a, bool code);

            SGCL_API bool _map(const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops);

            // A map of the library's node containers whose leaf entries run
            // the program's code (a key's to_text, a value's text), in its
            // own order: every entry's node held, an entry the code erased
            // meanwhile passed over, one it added not given (DESIGN 1558)
            SGCL_API void _held_map(const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops, bool staged);

            // A map of the library's node containers whose values may hold
            // messages, in its own order: every entry's node held as by
            // _held_map, each value kept by a held anchor, its frames run
            // inside the walk by calls (package 1576)
            SGCL_API SGCL_NOINLINE void _held_messages(const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops, bool staged);

            // An entry of a hashed map written in the map's own order: where
            // its bytes begin in _out (their size once the next begins), and
            // its key's text, copied into _staged_keys
            struct StagedEntry {
                size_t key_at;
                size_t key_size;
                size_t at;
                size_t size;
            };

            // The entry about to be written at the end of _out staged with
            // its key's text (a hashed map's, written inside its own
            // iteration, DESIGN 1502); called per entry
            SGCL_INLINE_HOT void _stage_entry(std::string_view key) {
                _staged.push_back(StagedEntry{_staged_keys.size(), key.size(), _out.size(), 0});
                _staged_keys.append(key);
            }

            // The entries staged from staged on (their keys' texts from keys
            // on in _staged_keys), written from from to the end of _out in the
            // map's own order, put in the order of their keys' texts — the
            // order core's sorted iteration gave — and let go of
            SGCL_API void _in_key_order(size_t staged, size_t keys, size_t from);

            TextBlock& _out;
            uint32_t _depth = 0;      // the messages open
            uint32_t _in_place = 0;   // the fields written in their places by calls now (InPlace at most)
            Owed _owed;
            FieldFrames _frames;     // the field lists of the types described object by object, a depth each
            sgcl::detail::FrameStack<Frame, 8> _stack;
            sgcl::detail::FrameStack<size_t, 32> _opens;                                // the lengths open, where each is
            std::vector<pair<uint32_t, const MapperEntry*>> _order;       // the open messages' fields sorted
            std::vector<StagedEntry> _staged;                             // the open hashed maps' entries written, 32 bytes each
            TextBlock _staged_keys;                                       // their keys' texts (plain, inline appends)
            vector<tracked_ptr<const void>> _held;                        // getters' values, objects pointers led to, kept while written
            Anchors _anchors;                                           // the anchors of the places kept inside elements by value
            HeldStore _held_store;                                      // the entries of the held maps open (walk_held, DESIGN 1558)
        };

        // --- reading ---

        // A field of a message as it lies in the bytes
        struct PbOccurrence {
            uint32_t number;
            PbWire wire;
            uint64_t varint;            // varint, i32, i64: the value
            const uint8_t* data;        // len: the bytes
            size_t size;
            const uint8_t* start;       // the tag, for the unknown fields and the errors
            const uint8_t* end;
        };

        // The tests' hook of decode's field index (package 1242): true, and
        // every message's occurrences are put in their fields' order by the
        // general form, a second walk over its bytes, as when they come out
        // of order; false (a program), and a message whose fields come in
        // their order is indexed by one walk. Read once a message
        SGCL_API extern constinit bool pb_general_index;

        class PbReader {
        public:
            PbReader(const uint8_t* begin, const uint8_t* end, const protobuf::options& o) noexcept
            : _begin(begin), _end(end), _o(o) {
            }

            PbReader(const PbReader&) = delete;
            PbReader& operator=(const PbReader&) = delete;

            optional<error> failure;

            // The message of the bytes at..end, read by frames of its own
            // (DESIGN 1227): a field, a repeated field's elements and a
            // map's values that may hold messages are read in their places,
            // by calls, InPlace messages deep at most; past that, and from
            // the first element or field that opens a frame, a message, a
            // oneof's runs, the rest of a repeated field's elements and a
            // map's values are frames of _stack, not calls; the depth of the
            // input is bounded by max_depth and memory, never by the
            // thread's stack
            SGCL_API bool message(void* p, const ValueOps* ops, const uint8_t* at, const uint8_t* end, uint32_t depth);

            // The views of the call and of the entries the reader is in
            ViewSet views;

            SGCL_API std::string path() const;

        private:
            // A number of a message's type: its field, and its alternative
            // when the field is a oneof (-1 for none); field -1 for a number
            // the type has none of
            struct PbNumber {
                uint32_t number;
                int32_t field;
                int32_t alt;
            };

            // The numbers of a message's table (package 1242): sorted by
            // number, stable, the first of a number's run the one a scan of
            // the fields in their order takes (a field's own number before
            // its alternatives, the last alternative of a number before the
            // others); and the same answers for the numbers below
            // DenseNumbers in a table indexed by the number, which the walk
            // over a message's bytes asks per field (12 bytes a number up to
            // the table's largest below DenseNumbers, 12 KB at most), made at
            // the table's second message of the call and only where it is
            // compact (DenseNumbers' rule). A table's first message of the
            // call sorts its numbers into the depth's own index, inline up to
            // 16 numbers, no table; from its second, the depth's own index
            // gains the dense table, or a table met before at another place
            // gets an index of the call's own. A type described object by
            // object: once a message, with no dense table. Sized by the type,
            // never the input
            struct PbIndex {
                const MapperTable* table = nullptr;
                bool dense_done = false;       // the dense table decided
                sgcl::detail::SmallVector<PbNumber, 16> numbers;
                std::vector<PbNumber> dense;   // by number; field -1 for none

                SGCL_INLINE_HOT PbNumber of(uint32_t number) const noexcept {
                    if (number < dense.size()) {
                        return dense[number];
                    }
                    auto it = std::lower_bound(numbers.begin(), numbers.end(), number, [](const PbNumber& n, uint32_t v) { return n.number < v; });
                    return it != numbers.end() && it->number == number ? *it : PbNumber{number, -1, -1};
                }
            };

            // The numbers below it a table answers by a look into its dense
            // table: 12 bytes a number, at most 12 KB a table. The table is
            // made only where its size is at most DenseSlack numbers past
            // four times the type's count: a type of 16 fields numbered 1
            // to 16 has one, two fields numbered 1 and 1000 search their
            // two numbers (package 1242, round 1: a 2-byte message of that
            // type cleared 12 KB a call)
            static constexpr uint32_t DenseNumbers = 1024;
            static constexpr uint32_t DenseSlack = 16;

            // A level of the walk. Plain data: the values it fills are kept
            // by the message read into, a container's staged elements, a
            // setter's value and an object a pointer led to (_hold_pointed)
            // by _held; the bytes are the caller's (or an old element's
            // written again, in _olds)
            struct Frame {
                const uint8_t* begin;          // the reader's bounds over the frame
                const uint8_t* end;
                void* p;                       // the message, the oneof's field, the container, the map
                AnchorAt at;                       // where p lies: found again after the program's code (DESIGN 1515)
                const ValueOps* ops;
                const MapperTable* fields;     // a message's
                const MapperEntry* f;          // a oneof's field
                const uint32_t* mine;          // a field's occurrences, by their places
                size_t n;
                size_t next;                   // the next field, run, element or entry
                size_t end_at;                 // the elements, the entries to fill
                size_t run_end;                // a oneof: the run's end; past next, the run read an occurrence at a time
                void* alt_value;               // a oneof's alternative being read
                const ValueOps* alt;
                int32_t which;                 // a oneof: the alternative being read
                void* staged;                  // a container's elements, a map's values made apart; null: in place, each found by its index
                size_t olds;                  // the elements held before: their bytes in _olds[olds]; SIZE_MAX none
                size_t old_count;
                const uint8_t* old_at;         // the next of them
                const uint8_t* fail_at;        // a map: the place of its key's error
                size_t acts;                   // the actions owed at the end
                uint32_t depth;
                uint8_t flags;
                uint8_t key_flags;
                uint8_t kind;
                bool open;                     // a message: its field's name on the path, the field being read
            };

            // The containers and fields deep a value that may hold messages
            // is read in its place, by calls (a map's values inside
            // read_entries' own call, any frame they open run there); deeper
            // ones by frames (DESIGN 1227, round 2): a bound of the calls,
            // never of the data
            static constexpr uint32_t InPlace = 2;

            static constexpr uint8_t KMessage = 0;
            static constexpr uint8_t KOneof = 1;
            static constexpr uint8_t KElements = 2;
            static constexpr uint8_t KEntries = 3;
            static constexpr uint8_t KFixed = 4;

            // What a value read owes at its end, done in the reverse order
            // of their making: a setter given its value, a view taken back,
            // a held value let go of
            struct Act {
                const MapperAccessor* a;
                void* object;
                AnchorAt where;            // where object lies, found again before its setter runs
                void* value;
                const uint8_t* at;
                size_t mark;           // AHeld: the held values' count under it; AAnchor: the anchors'
                uint8_t kind;
            };

            static constexpr uint8_t ASet = 0;
            static constexpr uint8_t AView = 1;
            static constexpr uint8_t AHeld = 2;
            static constexpr uint8_t APath = 3;     // a field's name off the path: a message read to its last field ended
            static constexpr uint8_t AAnchor = 4;   // an anchor let go of: the value it found again read (DESIGN 1515)

            // A message's last field, read in its place (a chain, a list's
            // next): the message opens no frame for it, what it owes (its
            // field's name on the path among it) taken over by that value
            struct ReadTail {
                void* p;               // the record, made where it was empty
                AnchorAt at;               // where it lies
                const ValueOps* ops;
                PbOccurrence o;
                size_t names;          // the fields' names the chain put on the path, not yet owed as acts
                bool set;
            };

            // A message's frame opened: of the bytes of its occurrences
            // (mine, n: their places), or of at..end when mine is null; the
            // merge of a message given several times is the message of
            // their bytes put together (the protobuf encoding's rule), so
            // its repeated fields gather every element at once. The bytes
            // are walked once to count each field's occurrences (the unknown
            // ones copied) and, where the fields come in the table's order,
            // to note each occurrence's place in the input, 4 bytes an
            // occurrence; where they come out of it, a second walk puts each
            // place among its field's (the general form); an occurrence is
            // decoded again from its place when its field is read
            // tail (when given) set instead of a frame when the field left is
            // the message's last and one message (ReadTail)
            SGCL_API bool _open_message(void* p, AnchorAt where, const ValueOps* ops, const uint32_t* mine, size_t n, const uint8_t* at, const uint8_t* end, uint32_t depth, ReadTail* tail = nullptr);

// Whether field i of a message at depth is its last given, one
            // message read whole: then tail is set to it
            struct PbScratch;
            SGCL_API bool _tail(const MapperTable& fields, size_t i, void* p, AnchorAt where, const PbScratch& scratch, ReadTail& tail);

            SGCL_API Frame& _push(uint8_t kind, uint32_t depth);

            // The frame on top moved to base, under the frames a value read
            // in its place opened: it goes on after them
            SGCL_API void _under(size_t base) noexcept;

            // The frames on top of base run to their end; false on a failure
            SGCL_API bool _run(size_t base);

            SGCL_API bool _step(Frame& fr);

            SGCL_API bool _finish();

            // The n staged elements moved into the container c, which lies at
            // where: a program's own container by core's take_checked, its
            // place found again after each of the program's calls (gone:
            // std::logic_error), any other by take (DESIGN 1564)
            SGCL_API SGCL_NOINLINE void _take(const ValueOps* ops, void* c, AnchorAt where, void* staged, size_t n);

            // What is owed done now: the value opened no frame
            SGCL_INLINE_HOT bool _settle() {
                return !_owed || _settle_acts();
            }

            SGCL_API bool _settle_acts();

            SGCL_API void _act(uint8_t kind, const MapperAccessor* a, void* object, void* value, const uint8_t* at, AnchorAt where = AnchorAt{});

            // The place p at where again after the program's code may have
            // run: an optional's value, a variant's alternative found again
            // from its holder (DESIGN 1515); gone (the optional emptied,
            // another alternative) a std::logic_error, never the old place
            SGCL_INLINE_HOT void* _again(void* p, AnchorAt where) {
                if (where.anchor == Anchors::None) {
                    return p;
                }
                const void* q = _anchors.place(where);
                if (!q) [[unlikely]] {
                    _gone();
                }
                return const_cast<void*>(q);
            }

            // Inside core's filling of what lies at where (a container's
            // element or key callback, a value form's fill): p, where core
            // holds it and writes next (an element added, the map assigned,
            // the setter called), still where it lies after the program's
            // code ran; gone or moved a std::logic_error before core's
            // write (DESIGN 1515, round 1)
            SGCL_INLINE_HOT void _stays(const void* p, AnchorAt where) {
                if (where.anchor != Anchors::None && _anchors.place(where) != p) [[unlikely]] {
                    _gone();
                }
            }

            [[noreturn]] SGCL_API static void _gone();

            // The anchor of the value place (an optional's value, a
            // variant's alternative index) of holder, which lies at where:
            // let go of by an act once the value is read
            SGCL_API AnchorAt _anchor(AnchorAt where, const void* holder, uint8_t kind, const ValueOps* ops, size_t index, const void* place);

            // The program's code runs (a setter, a value form, a text type's
            // from_text, a describe, a program's own container): every place
            // kept is found again before it is read
            SGCL_INLINE_HOT void _ran() noexcept {
                ++_anchors.code;
            }

            SGCL_API void* _hold(tracked_ptr<const void> owner, void* p);

            // The object the pointer at place (of ops) leads to, made or
            // there, held until the value read ends, where it may hold
            // messages: a frame keeps it by its place alone, past the eighth
            // in memory the collector does not read, while the program's
            // code (a setter, a value form) runs (DESIGN 1502); per pointer
            SGCL_INLINE_HOT void _hold_pointed(void* place, const ValueOps* ops) {
                if (ops->kind == ValueKind::pointer && !_flat(ops->inner())) {
                    if (_holds_pointed == HoldsUndecided) [[unlikely]] {
                        _decide_holds();
                    }
                    if (_holds_pointed == HoldsTaken) {
                        (void)_hold(ops->pointer_of(place), nullptr);
                    }
                }
            }

            // _holds_pointed decided at the call's first pointer that may
            // hold messages (DESIGN 1609): the call's type walked once. The
            // walk makes the tables of the types it looks at, the program's
            // default constructors and describe: what they throw passes, and
            // _holds_pointed stays undecided (package 1242, round 2)
            SGCL_API void _decide_holds();

            // _hold made late: owner held as if _hold had run when _acts and
            // _held had the sizes given (the block of a set read in place, its
            // hold made only once an element opened a frame)
            SGCL_API void _hold_under(const tracked_ptr<const void>& owner, size_t acts, size_t held);

            // Whether reading an element of the type never opens a frame: a
            // record whose fields are all flat (a set's elements then read
            // where read_elements adds them, none made apart)
            SGCL_API bool _shallow(const ValueOps* in);

            // A value read where it is met, a call inside a container's or a
            // setter's own call: its frames run there to their end, under
            // the net of the stack left (DESIGN 1227: a merge into a map that
            // holds entries; a setter with no value made apart)
            SGCL_INLINE_HOT bool _inside_end(bool ok, size_t base) {
                if (!ok) {
                    return false;
                }
                return _stack.size() > base ? _run(base) : _settle();
            }

            // The net of the stack left under a value read inside such a call
            SGCL_API bool _stack_left(const uint8_t* at);

            // Whether reading a value of the type never opens a frame
            SGCL_INLINE_HOT bool _flat(const ValueOps* ops) const noexcept {
                for (;;) {
                    if (!views.empty() && views.find(ops)) {
                        return false;
                    }
                    switch (ops->kind) {
                        case ValueKind::boolean:
                        case ValueKind::signed_integer:
                        case ValueKind::unsigned_integer:
                        case ValueKind::floating:
                        case ValueKind::enumeration:
                        case ValueKind::string:
                        case ValueKind::text:
                            return true;
                        case ValueKind::sequence:
                        case ValueKind::fixed:
                        case ValueKind::set:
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
                            return false;
                    }
                }
            }

            SGCL_API bool _fail(errc code, const uint8_t* at, std::string words);

            SGCL_API bool _read_varint(const uint8_t*& p, const uint8_t* end, uint64_t& v);

            // Every field of a message's bytes, in order, to f (false from f
            // stops the walk)
            template<class F>
            bool _walk(const uint8_t* p, const uint8_t* end, F&& f) {
                while (p < end) {
                    PbOccurrence o{};
                    if (!_one(p, end, o) || !f(o)) {
                        return false;
                    }
                }
                return true;
            }

            // The occurrence at the place pos of the input, walked before:
            // decoded again from its bytes, which the walk found whole, with
            // no test of their bounds where its tag, a varint or a length
            // takes one byte (package 1242); the rest by _one
            SGCL_INLINE_HOT PbOccurrence _at(uint32_t pos) {
                PbOccurrence o{};
                const uint8_t* q = _begin + pos;
                o.start = q;
                const uint8_t tag = q[0];
                if (!(tag & 0x80)) [[likely]] {
                    o.number = uint32_t(tag >> 3);
                    o.wire = PbWire(tag & 7);
                    ++q;
                    switch (o.wire) {
                        case PbWire::varint:
                            if (!(q[0] & 0x80)) [[likely]] {
                                o.varint = q[0];
                                o.end = q + 1;
                                return o;
                            }
                            break;
                        case PbWire::len:
                            if (!(q[0] & 0x80)) [[likely]] {
                                o.data = q + 1;
                                o.size = q[0];
                                o.end = o.data + o.size;
                                return o;
                            }
                            break;
                        case PbWire::i64:
                            for (int k = 7; k >= 0; --k) {
                                o.varint = o.varint << 8 | q[k];
                            }
                            o.end = q + 8;
                            return o;
                        case PbWire::i32:
                            for (int k = 3; k >= 0; --k) {
                                o.varint = o.varint << 8 | q[k];
                            }
                            o.end = q + 4;
                            return o;
                        default:
                            break;
                    }
                    o = PbOccurrence{};
                    q = _begin + pos;
                }
                (void)_one(q, _end, o);
                return o;
            }

            // One field at p, p moved past it
            SGCL_API bool _one(const uint8_t*& p, const uint8_t* end, PbOccurrence& o);

            SGCL_API bool _skip_group(const uint8_t*& p, const uint8_t* end, uint32_t number, uint32_t depth);

            // Whether o is of the wire type w: a type_mismatch where not
            SGCL_INLINE_HOT bool _wire_is(const PbOccurrence& o, PbWire w) {
                return o.wire == w || _wire_failed(o, w);
            }

            SGCL_API bool _wire_failed(const PbOccurrence& o, PbWire w);

            // A scalar from an occurrence of its wire type
            SGCL_API bool _scalar(void* p, const ValueOps* ops, uint8_t flags, const PbOccurrence& o, uint64_t v);

            // One value of a field from one occurrence (a repeated element,
            // a singular field, an optional's value); a message's frame
            // opened for a message
            SGCL_API bool _value(void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, const PbOccurrence& o, uint32_t depth);

            // An optional of a flat value whose filling runs the program's code: anchored while it is read
            SGCL_API SGCL_NOINLINE bool _flat_in_optional(void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, const PbOccurrence& o, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _value_form(const MapperAccessor& a, void* p, AnchorAt where, uint8_t flags, const PbOccurrence& o, uint32_t depth);

            SGCL_API bool _bytes(void* p, AnchorAt where, const ValueOps* ops, const PbOccurrence& o);

            // A field from its occurrences: mine the places of its n
            // occurrences in the input, in their order
            SGCL_API bool _field(const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, const uint32_t* mine, size_t n, uint32_t depth);

            // An entry through its setter or its view: the value made, read,
            // and given to the setter
            SGCL_API SGCL_NOINLINE bool _entry(const MapperTable& list, const MapperEntry& f, void* object, AnchorAt where, const uint32_t* mine, size_t n, uint32_t depth);

            // A message field given n times (mine the places of its
            // occurrences): the message, made when it is an empty optional or
            // pointer, read once of the bytes of all of them
            SGCL_API bool _merged(void* p, AnchorAt where, const ValueOps* ops, const uint32_t* mine, size_t n, uint32_t depth);

            // A repeated field: every occurrence, packed or not, appended to
            // what the container holds, read into it as the elements are
            // decoded: a packed run's elements one at a time from its bytes,
            // none held in between (an occurrence of 48 bytes for each
            // element of a byte was 48 times the input). A container that
            // has elements already (a merge) keeps them in front of the new
            // ones: written to the wire format and read again first.
            // Elements that may hold messages are made first, default (in
            // place in a vector, a deque, each found by its index when it is
            // read; apart, then moved in, in a set or another sequence) and
            // filled in their places, by calls, the rest by a frame from the
            // first that opens one (all of them by a frame in a merge); a
            // list's one at a time (_one_at_a_time); a set's or another sequence's that open
            // no frame (_shallow), when it holds none, read as read_elements
            // adds them, the container emptied again on a failure
            SGCL_API bool _repeated(void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, const uint32_t* mine, size_t n, uint32_t depth);

            // A fixed array's field: exactly its length of elements over all
            // the occurrences, packed or not, each read into its place; a
            // type_mismatch for another count, found before any is read
            SGCL_API SGCL_NOINLINE bool _fixed(void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, const uint32_t* mine, size_t n, uint32_t depth);
            SGCL_API SGCL_NOINLINE bool _fixed_elements(Frame& fr);

            // A list's elements that may hold messages (an in-place sequence
            // without an element found by its index): read one at a time as
            // read_elements adds them, the old ones (old..old + old_size, a
            // merge's) first, the frames each opens run in its call, under
            // the net of the stack left (DESIGN 1502, round 1)
            SGCL_API bool _one_at_a_time(void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, const uint32_t* mine, size_t n, uint32_t depth, const uint8_t* old,
                                         size_t old_size, bool code, bool old_checked);

            // A merge's old elements of a flat or packable field: their bytes,
            // and what _old_read_back found (takes: an old element is taken
            // from there, not read again; apart: the next one's value read
            // back apart, as pb_scalar_value keeps it; null: strings whose
            // UTF-8 it checked)
            struct FlatOld {
                const uint8_t* old = nullptr;
                const uint8_t* old_end = nullptr;
                const uint64_t* apart = nullptr;
                bool takes = false;
            };
            SGCL_API bool _flat_merge(void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, PbWire w, bool packable, const uint32_t* mine, size_t n, uint32_t depth,
                             bool code);
            SGCL_API bool _flat_elements(void* p, AnchorAt where, const ValueOps* ops, uint8_t flags, PbWire w, bool packable, const uint32_t* mine, size_t n, uint32_t depth,
                                bool code, const FlatOld& f);

            // Whether an old element of the type, read back, may be refused:
            // never; only for what the old elements' bytes or their writer
            // tell (a string's UTF-8, a record's kept unknown fields); or for
            // what only reading them tells (the program's code, a message
            // past max_depth, a shape protobuf has no wire form for), the old
            // elements then read back apart before the field is touched. One
            // refused, the merge fails with the field as it was (DESIGN
            // 1565, rounds 2 to 4; Reread in src/). values: the scalars'
            // values read apart (OldValues, in src/; null: not kept); ran:
            // the program's code ran; utf8_checked: the strings' UTF-8
            // checked, none made
            enum class Refusal : uint8_t {
                none,
                watched,
                may
            };
            struct OldValues;
            struct Reread;
            SGCL_API Reread _reread_refusal(const ValueOps* in) const noexcept;
            SGCL_API bool _old_read_back(const ValueOps* ops, uint8_t flags, const uint8_t* old, size_t old_size, Refusal refusal, size_t utf8_bad, const uint32_t* mine,
                                size_t n, uint32_t depth, OldValues* values, bool& ran, bool& utf8_checked);

            // One element of a packed run at q, q moved past it
            SGCL_API bool _packed_element(const uint8_t*& q, const uint8_t* end, uint32_t number, PbWire w, PbOccurrence& e);

            // A map entry's key as text, the map's keys are compared by and
            // read_entries takes: its type's default without one (key
            // PbNone), else as the key's encoding gives it
            SGCL_API void _key_text(const ValueOps* kops, uint8_t key_flags, uint32_t key, std::string& out);

            // A map: each entry a message of the key (1) and the value (2);
            // a key given again replaces the value. The key's wire type and
            // encoding the entry's key field's (key_flags: Zigzag, Fixed), a
            // bool key a varint; an entry without a key is its type's
            // default key, one without a value the value's default. An entry
            // kept as the places of its key and value and its key's hash, 12
            // bytes (and 8 of a table past 16 entries); its key's text made
            // again when it is compared or read. Read into a map that holds
            // entries (a merge): the entries put into it, a key's value given
            // in the place of the one it holds, as protobuf merges a map.
            // Values that may hold messages are read inside read_entries'
            // call, InPlace deep at most; deeper, made apart, filled by a
            // frame and moved in at once
            SGCL_API bool _map(void* p, AnchorAt where, const ValueOps* ops, uint8_t key_flags, uint8_t value_flags, const uint32_t* mine, size_t n, uint32_t depth);

            // The first entry whose key the map's key type does not read
            // (the count when none), found before any value is read
            SGCL_API size_t _first_bad_key(void* p, const ValueOps* ops, uint8_t key_flags, uint32_t depth);

            const uint8_t* _begin;
            const uint8_t* _end;
            const protobuf::options& _o;
            // An old element of a merge read whole by _one_at_a_time whose
            // strings the old elements' writer found UTF-8: not checked again
            // (DESIGN 1565, round 3)
            bool _utf8_known = false;
            // whether _hold_pointed holds what a pointer leads to: not for a
            // call with no view in force whose type reaches no type the
            // reader counts as the program's code (pb_reaches_code; DESIGN
            // 1609, its limit on decode's page). A call with a view: taken,
            // set by message(); else decided at the first pointer met, so
            // that a call that meets none pays nothing
            static constexpr uint8_t HoldsUndecided = 0;
            static constexpr uint8_t HoldsTaken = 1;
            static constexpr uint8_t HoldsSkipped = 2;
            uint8_t _holds_pointed = HoldsTaken;
            const ValueOps* _call_ops = nullptr;   // the call's type, for _decide_holds

            // No place: an entry without its key or its value
            static constexpr uint32_t PbNone = UINT32_MAX;

            // An entry of a map: the places of its key's and its value's
            // occurrences (PbNone without one), its key's hash
            struct PbMapEntry {
                uint32_t key;
                uint32_t value;
                uint32_t hash;
            };

            // The lists of one depth's message, and of its maps' entries
            struct PbScratch {
                field_list list;                 // the message's fields
                const PbIndex* index = nullptr;  // its table's numbers (the call's, or own's)
                PbIndex own;                     // a type described object by object: its message's numbers
                std::vector<uint32_t> first;     // where each field's places begin in order (and the end)
                std::vector<uint32_t> fill;      // where its next place goes
                // the occurrences' places, by field: inline room for a
                // message of 32 fields given, in the depth's block (a
                // message is indexed by one walk while its places fit)
                sgcl::detail::SmallVector<uint32_t, 32> order;
                std::vector<PbMapEntry> entries;
                std::vector<uint32_t> slots;
            };

            SGCL_API PbScratch& _scratch_at(uint32_t depth);

            // The numbers of the table t of a message at scratch's depth:
            // the call's index of t, made at its first message (of the
            // object's own table, for a type described object by object,
            // made each time into scratch.own)
            SGCL_API const PbIndex& _index_of(const MapperTable& t, PbScratch& scratch, bool per_object);
            SGCL_API static void _sort_numbers(const MapperTable& t, PbIndex& ix);
            SGCL_API static void _dense_numbers(PbIndex& ix);

            std::vector<std::string_view> _path;   // the fields' names: of the types' tables, kept for the call
            std::vector<std::unique_ptr<PbScratch>> _scratch;
            std::vector<std::unique_ptr<PbIndex>> _indexes;   // the call's tables' numbers, a table met at two places
            sgcl::detail::SmallVector<const MapperTable*, 16> _met;   // the tables the call has indexed once
            sgcl::detail::FrameStack<Frame, 8> _stack;
            uint32_t _in_place = 0;                          // the values read in their places by calls now (InPlace at most)
            size_t _owed = 0;                                // actions on _acts no frame has taken yet
            std::vector<Act> _acts;
            // The elements a repeated field held before, written again: plain
            // bytes (a TextBlock holds a word of its own managed block)
            struct OldBytes {
                std::unique_ptr<uint8_t[]> data;
                size_t size;
            };

            std::vector<OldBytes> _olds;
            std::vector<pair<uint32_t, const uint8_t*>> _groups;   // the groups open in a skip: number, start
            vector<tracked_ptr<const void>> _held;           // staged elements and values, setters' values, objects pointers led to
            Anchors _anchors;                              // the anchors of the optionals' values and the alternatives being read
        };
    }

    namespace detail {
        template<class T>
        vector<byte> pb_encode(const T& message, CallView view) {
            TextBlock out;
            PbWriter w(out);
            w.views.use(view);
            w.message(std::addressof(message), value_ops<T>());
            if (w.no_view) {
                throw invalid_argument("protobuf::encode: " + no_view_message(w.no_view));
            }
            vector<byte> bytes;
            VectorOverwrite::resize(bytes, out.size());
            copy_bytes(bytes.data(), out.data(), out.size());
            return bytes;
        }

        template<class T>
        expected<void, protobuf::error> pb_merge(T& message, span<const byte> data, const protobuf::options& o, CallView view) {
            const uint8_t* p = reinterpret_cast<const uint8_t*>(data.data());
            if (data.size() > UINT32_MAX) {
                // the reader keeps an occurrence as its place, 4 bytes (protobuf's
                // own messages stop at 2 GiB)
                return unexpected<protobuf::error>(protobuf::error(errc::limit_exceeded, 0, string("a message of 4 GiB or more")));
            }
            PbReader r(p, p + data.size(), o);
            r.views.use(view);
            if (!r.message(std::addressof(message), value_ops<T>(), p, p + data.size(), 0)) {
                protobuf::error e = *r.failure;
                e.set_path(string(r.path()));
                return unexpected<protobuf::error>(std::move(e));
            }
            return {};
        }
    }

    template<class T>
    SGCL_INLINE_HOT vector<byte> protobuf::encode(const T& message) {
        return detail::pb_encode(message, {});
    }

    template<class T>
    SGCL_INLINE_HOT vector<byte> protobuf::encode(const T& message, const mapper_view<T>& view) {
        return detail::pb_encode(message, detail::MapperAccess::call(view));
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, protobuf::error> protobuf::decode(span<const byte> data, const mapper<T>& m) {
        return decode(data, m, options());
    }

    template<class T>
    expected<T, protobuf::error> protobuf::decode(span<const byte> data, const mapper<T>& m, const options& o) {
        static_assert(std::is_default_constructible_v<T>, "protobuf::decode: T needs a default constructor");
        T value{};
        auto r = detail::pb_merge(value, data, o, detail::MapperAccess::call(m));
        if (!r) {
            return unexpected<error>(std::move(r.error()));
        }
        return value;
    }

    template<class T>
    SGCL_INLINE_HOT expected<void, protobuf::error> protobuf::merge(T& message, span<const byte> data, const mapper<T>& m) {
        return merge(message, data, m, options());
    }

    template<class T>
    SGCL_INLINE_HOT expected<void, protobuf::error> protobuf::merge(T& message, span<const byte> data, const mapper<T>& m, const options& o) {
        return detail::pb_merge(message, data, o, detail::MapperAccess::call(m));
    }

    template<class T>
    expected<T, protobuf::error> protobuf::decode(span<const byte> data) {
        return decode<T>(data, options());
    }

    template<class T>
    expected<T, protobuf::error> protobuf::decode(span<const byte> data, const options& o) {
        T value{};
        auto r = merge(value, data, o);
        if (!r) {
            return unexpected<error>(std::move(r.error()));
        }
        return value;
    }

    template<class T>
    expected<void, protobuf::error> protobuf::merge(T& message, span<const byte> data) {
        return merge(message, data, options());
    }

    template<class T>
    SGCL_INLINE_HOT expected<void, protobuf::error> protobuf::merge(T& message, span<const byte> data, const options& o) {
        static_assert(detail::HasDescribe<T> || detail::HasFreeDescribe<T>, "protobuf: a message is a type with describe(), or one read through a mapper");
        return detail::pb_merge(message, data, o, {});
    }
}

#include <sgcl/encoding/detail/protobuf_json.h>   // IWYU pragma: export (the bodies of protobuf::to_json and from_json, declared here)