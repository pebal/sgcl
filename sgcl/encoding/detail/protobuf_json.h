//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/frame_stack.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/detail/anchors.h>
#include <sgcl/encoding/detail/held_store.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/protobuf.h>   // included at the end of protobuf.h, after what it builds on (a header of its own compiles too)

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Included by protobuf.h: proto3's JSON mapping (the Protocol Buffers
// documentation's "ProtoJSON Format"), both ways, over the same
// descriptions. The well-known types' own forms (Timestamp as an RFC 3339
// text, Duration, the wrappers, Struct, Any) are not here: they are messages
// of their own, written as the messages they are.
namespace sgcl::inline v1::encoding {
    namespace detail {
        // A field's name as JSON writes it: lowerCamelCase, each '_' dropped
        // and the letter after it upper-cased (protoc's ToJsonName)
        SGCL_API std::string pb_json_name(std::string_view name);

        class PbJsonWriter {
        public:
            PbJsonWriter() noexcept = default;
            PbJsonWriter(const PbJsonWriter&) = delete;
            PbJsonWriter& operator=(const PbJsonWriter&) = delete;

            // As PbWriter: the messages nested inside one another bounded
            // (a cycle of tracked_ptr ends here) and walked by frames of
            // its own, not calls (DESIGN 1227): a message and the elements
            // of a vector, a deque or a fixed array that may hold messages
            // (by index) are frames, each building its JSON in a builder of
            // _builders and handing the value it built to the frame under
            // it; a set's, a list's and a map's that may hold messages are
            // written inside the container's own iteration, by calls, the
            // stack left asked first (DESIGN 1502)
            SGCL_API json message(const void* p, const ValueOps* ops);

            // The views of the call and of the entries the writer is in
            ViewSet views;

        private:
            // A level: plain data, what it points at kept by the value
            // written, by _held (a getter's value, an object a pointer led
            // to: _hold_pointed) or, an element of a container, by its
            // container; a place inside a vector's, a deque's or a fixed
            // array's element by value kept by its anchor (at), found again
            // by the container and the index after the program's code ran;
            // its JSON in _builders[builder]
            struct Frame {
                const MapperTable* list;    // a message's fields; a repeated field's or a map's table
                const MapperEntry* f;       // a repeated field, a map (its enum's names)
                const void* p;              // the message, the value form's record, the array by index (at None: as it is)
                AnchorAt at;                    // inside an element by value: its anchor (DESIGN 1502, round 2)
                const ValueOps* ops;        // the array's, walked by index
                const ValueOps* in;         // the elements', the values' type
                const MapperTable* to_list; // a message: the field its next value goes to
                const MapperEntry* to_f;
                size_t to_alt;              // the oneof's alternative named, or SIZE_MAX: the field's own name
                size_t next;
                size_t end;
                size_t items;               // a message: from here in _order; a value form's place in _forms
                size_t keys;                // a map: its entry's key under way from here in _keys
                size_t builder;
                size_t count;               // the members a message set
                size_t held;                // _held's size to go back to; SIZE_MAX: none
                size_t anchors;             // _anchors' size to go back to; SIZE_MAX: none
                size_t element;             // the array by index: its elements' anchor, moved to each
                uint32_t view_pops;
                uint8_t kind;
            };

            static constexpr uint8_t KMessage = 0;
            static constexpr uint8_t KForm = 1;
            static constexpr uint8_t KArray = 2;
            static constexpr uint8_t KMap = 3;

            struct Owed {
                uint32_t view_pops = 0;
                size_t held = SIZE_MAX;
                size_t anchors = SIZE_MAX;
            };

            SGCL_API void _run(size_t base);

            SGCL_API void _step(Frame& fr);

            SGCL_API void _finish(json value);

            SGCL_API void _settle();

            SGCL_API Frame& _push(uint8_t kind);

            // A value built: given to the frame on top (the member of the
            // field it waits for, an element, an entry), or the result
            SGCL_API void _deliver(const json& value);

            // The call's message given as its view's value form: an
            // invalid_argument where protobuf has no form for that value
            SGCL_API SGCL_NOINLINE void _root_form(const MapperTable& t, const ValueOps* ops);

            // A message's frame opened (or its value form's)
            SGCL_API void _open_message(const void* p, AnchorAt where, const ValueOps* ops);

            // A field of the message on top: its member set, or a frame
            // opened (true) that hands it over at its end
            SGCL_API bool _field(const MapperTable& list, const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops);

            SGCL_API SGCL_NOINLINE bool _entry_through(const MapperTable& list, const MapperEntry& f, const void* object, AnchorAt where);

            // An element of the set, the list or the map on top (key: a map
            // entry's), written inside the container's own iteration, by
            // calls, the frames it opens run here (DESIGN 1502); where: a
            // held map's value, anchored by its node (DESIGN 1558)
            SGCL_API void _inside(const void* e, std::string_view key, AnchorAt where = AnchorAt{});

            // The container on top written: its value given to the frame
            // under it; a hashed map's members, set in the map's own order,
            // put in the order of their keys first
            SGCL_API void _inside_end(bool in_key_order);
            // a held map's walk (DESIGN 1558): its members whole
            SGCL_API void _held_whole(const MapperTable& list, const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops, bool text);

            // A set's or a list's (_held_elements_inside) or a map's
            // (_held_entries_inside) of the library's node containers whose
            // elements or values run the program's code, on the frame on top:
            // every node held (walk_held_elements, walk_held), one the code
            // erased meanwhile passed over, one it added not given, each
            // element kept by a held anchor (Anchors::Held), the open one its
            // own code erased or the container moved by a copy the walk's
            // std::logic_error (DESIGN 1514; package 1576). Two functions, so
            // that a list's level, which a chain of messages through lists
            // runs at every level, carries no map walk's state (its key's
            // text) in its frame: the depth on a small stack (DESIGN 1502)
            SGCL_API SGCL_NOINLINE void _held_elements_inside(const void* p, AnchorAt where, const ValueOps* ops);
            SGCL_API SGCL_NOINLINE void _held_entries_inside(const void* p, AnchorAt where, const ValueOps* ops);
            // Their container found again from its held anchor: a call of
            // its own, so that a walk's loop keeps none of its registers
            SGCL_API SGCL_NOINLINE const void* _held_again(const void* q, size_t held);

            // A set's, a list's of the library's whose elements are texts
            // (their to_text the program's code): whole, every node held
            // (package 1576)
            SGCL_API SGCL_NOINLINE json _held_texts(const MapperTable& list, const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops);

            // A map of std's whose values' writing runs the program's code
            // (written_by_keys), on the frame on top: from copies of its
            // entries made first, in its own order (PlainEntries; package
            // 1576); false, nothing written: a value the copy cannot take
            SGCL_API SGCL_NOINLINE bool _copied_members(const void* p, const ValueOps* ops);

            // An object built in a hashed map's own order, its members in the
            // order of their keys' texts (the order a hashed map is written
            // in: DESIGN 1502, round 1)
            SGCL_API static json _in_key_order(const json& built);

            // The object of members a hashed map's whole values gave in its
            // own order, put in the order of their keys' texts where they
            // lie, each moved once: one object built, not two
            SGCL_API static json _in_key_order(vector<json::member>& ms);

            // A value of a field, given to the frame on top, or a frame opened
            SGCL_API bool _put(const MapperTable& list, const MapperEntry& f, const void* p, AnchorAt where, const ValueOps* ops);

            // Whether a value of the type holds no message (its JSON made
            // where it is met), and that JSON; never bytes of a sequence of
            // the program's own, whose count and data are asked apart, its
            // place found again after each (_own_bytes)
            SGCL_API static bool _whole(const ValueOps* ops) noexcept;

            // _whole, and no view's value form in force over the value or what
            // its optionals and pointers hold: its JSON made where it is met
            // with no code of the program's (DESIGN 1565)
            SGCL_INLINE_HOT bool _plain(const ValueOps* ops) const noexcept {
                return _whole(ops) && (views.empty() || !_viewed(ops));
            }

            // Whether a view's value form with a getter stands over the value
            // or what its optionals and pointers hold
            SGCL_API bool _viewed(const ValueOps* ops) const noexcept;

            // A field whose value a view's value form a gives: the form's
            // value written as the field, by its kind (DESIGN 1565)
            SGCL_API SGCL_NOINLINE bool _field_form(const MapperTable& list, const MapperEntry& f, const void* p, const ValueOps* ops, const MapperAccessor& a);

            // A list's, a set's of std's whose elements' writing runs the
            // program's code, from copies of its elements made first, each
            // given to the array on top (as PbWriter::_copied); false: an
            // element the copy cannot take, nothing written
            SGCL_API SGCL_NOINLINE bool _copied_inside(const void* p, const ValueOps* ops);

            // A value form's value that cannot be copied and may hold
            // messages, given to the frame on top inside the getter's call
            SGCL_API SGCL_NOINLINE void _put_form_inside(const MapperTable& list, const MapperEntry& f, const void* p, const MapperAccessor& a);

            // A leaf map value's JSON: through the view's value form in force
            // over its type, whose value is whole, or its own
            SGCL_API json _leaf_json(const MapperTable& list, const MapperEntry& f, const void* p, const ValueOps* ops);

            // A bytes value of a sequence of the program's own: its count and
            // its data the program's code, the place found again after each;
            // an empty one given to the frame on top unless omit_empty
            SGCL_API SGCL_NOINLINE void _own_bytes(const void* p, AnchorAt where, const ValueOps* ops, bool omit_empty);

            SGCL_API static json _whole_value(const MapperTable& list, const MapperEntry& f, const void* p, const ValueOps* ops);

            SGCL_API static bool _is_default(const void* p, const ValueOps* ops);

            SGCL_API const void* _hold(tracked_ptr<const void> value);

            // As PbWriter's: the place p at where again after the program's
            // code may have run (gone: std::logic_error, DESIGN 1515), and
            // the anchor of an optional's value or a variant's alternative
            // from its holder, kept until the value written ends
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

            [[noreturn]] SGCL_API static void _gone();

            SGCL_API AnchorAt _anchor(AnchorAt where, const void* holder, uint8_t kind, const ValueOps* ops, size_t index, const void* place);

            SGCL_INLINE_HOT AnchorAt _inside_holder(AnchorAt where, const void* holder, uint8_t kind, const ValueOps* ops, size_t index, const void* place) {
                return _anchor(where, holder, kind, ops, index, place);
            }

            // The object the pointer at place (of ops) leads to, held until
            // the value written ends, where it may hold messages (a record, a
            // oneof's alternative): a frame keeps it by its place alone, past
            // the eighth in memory the collector does not read, while the
            // program's code runs (DESIGN 1502); called per pointer
            SGCL_INLINE_HOT void _hold_pointed(const void* place, const ValueOps* ops) {
                if (ops->kind == ValueKind::pointer && (ops->inner()->kind == ValueKind::variant || !_plain(ops->inner()))) {
                    (void)_hold(ops->pointer_of(place));
                }
            }

            uint32_t _depth = 0;   // the messages open
            size_t _root = 0;      // the stack's size under the message of the call
            Owed _owed;
            FieldFrames _frames;   // the field lists of the types described object by object, a depth each
            sgcl::detail::FrameStack<Frame, 8> _stack;
            std::vector<pair<uint32_t, const MapperEntry*>> _order;   // the open messages' fields sorted
            std::string _keys;                                        // the open maps' keys under way
            vector<json::builder> _builders;                          // the open levels' JSON
            vector<json> _forms;                                      // the open value forms' values
            vector<tracked_ptr<const void>> _held;                    // getters' values, objects pointers led to, kept while written
            Anchors _anchors;                                       // the anchors of the places kept inside elements by value
            HeldStore _held_store;                                  // the entries of the held maps open (walk_held, DESIGN 1558)
            json _result;
        };

        class PbJsonReader {
        public:
            PbJsonReader() noexcept = default;
            PbJsonReader(const PbJsonReader&) = delete;
            PbJsonReader& operator=(const PbJsonReader&) = delete;

            optional<error> failure;
            std::vector<std::string> path;

            // The message of the JSON j, read by frames of its own (DESIGN
            // 1227): a message, an array's and a map's values that may hold
            // messages are frames, a message met inside one a frame on top of
            // it; the depth is bounded by 100 messages, never by the
            // thread's stack
            SGCL_API bool message(void* p, const ValueOps* ops, const json& j, uint32_t depth);

            SGCL_API std::string path_text() const;

            // The views of the call and of the entries the reader is in
            ViewSet views;

        private:
            // A level. Plain data: the values it fills are kept by the
            // message read into, staged elements, setters' values and the
            // objects pointers led to (_hold_pointed) by _held; the JSON by
            // the caller's value it is part of
            struct Frame {
                void* p;                        // the message, the container, the map
                AnchorAt at;                        // where p lies: found again after the program's code (DESIGN 1515)
                const ValueOps* ops;
                const MapperTable* list;        // a message's fields; a field's table (its enum's names)
                const MapperEntry* f;           // a container's field
                const json* src;                // an array
                const json::member* members;    // an object's, a map's
                size_t count;
                size_t next;
                size_t given;                   // a message: its fields given, from here in _given
                void* staged;                   // elements, values made apart; null: in place
                size_t places;                  // a map: the values to read, those before the first key refused
                size_t acts;
                uint32_t depth;
                uint8_t kind;
                bool open;                      // a member's or element's name on the path, its value being read
            };

            static constexpr uint8_t KMessage = 0;
            static constexpr uint8_t KElements = 1;
            static constexpr uint8_t KFixed = 2;
            static constexpr uint8_t KEntries = 3;
            static constexpr uint8_t KForm = 4;   // a value form: the message read as its unnamed entry's value

            struct Act {
                const MapperAccessor* a;
                void* object;
                AnchorAt where;            // where object lies, found again before its setter runs
                void* value;
                size_t mark;           // AHeld: the held values' count under it; AAnchor: the anchors'
                uint8_t kind;
            };

            static constexpr uint8_t ASet = 0;
            static constexpr uint8_t AView = 1;
            static constexpr uint8_t AHeld = 2;
            static constexpr uint8_t AAnchor = 3;   // an anchor let go of: the value it found again read (DESIGN 1515)

            SGCL_API bool _open_message(void* p, AnchorAt where, const ValueOps* ops, const json& j, uint32_t depth);

            SGCL_API Frame& _push(uint8_t kind, uint32_t depth);

            SGCL_API bool _run(size_t base);

            SGCL_API bool _step(Frame& fr);

            SGCL_API bool _finish();

            // The n staged elements moved into the container c, which lies at
            // where: a program's own container by core's take_checked, its
            // place found again after each of the program's calls (gone:
            // std::logic_error), any other by take (DESIGN 1564)
            SGCL_API SGCL_NOINLINE void _take(const ValueOps* ops, void* c, AnchorAt where, void* staged, size_t n);

            SGCL_API bool _settle();

            SGCL_API void _act(uint8_t kind, const MapperAccessor* a, void* object, void* value, AnchorAt where = AnchorAt{});

            // As PbReader's: the place p at where again after the program's
            // code may have run (gone: std::logic_error, DESIGN 1515)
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

            // As PbReader's: inside core's filling of what lies at where (a
            // container's element or key callback, a value form's fill), p
            // still where core holds it and writes next; gone or moved a
            // std::logic_error before core's write (DESIGN 1515, round 1)
            SGCL_INLINE_HOT void _stays(const void* p, AnchorAt where) {
                if (where.anchor != Anchors::None && _anchors.place(where) != p) [[unlikely]] {
                    _gone();
                }
            }

            [[noreturn]] SGCL_API static void _gone();

            // The anchor of the value place of holder (at where), let go of
            // by an act once the value is read
            SGCL_API AnchorAt _anchor(AnchorAt where, const void* holder, uint8_t kind, const ValueOps* ops, size_t index, const void* place);

            // The program's code runs: every place kept is found again
            // before it is read
            SGCL_INLINE_HOT void _ran() noexcept {
                ++_anchors.code;
            }

            SGCL_API void* _hold(tracked_ptr<const void> owner, void* p);

            // The object the pointer at place (of ops) leads to, made, held
            // until the value read ends, where it may hold messages: a frame
            // keeps it by its place alone, past the eighth in memory the
            // collector does not read, while the program's code (a setter, a
            // value form) runs (DESIGN 1502); called per pointer
            SGCL_INLINE_HOT void _hold_pointed(void* place, const ValueOps* ops) {
                if (ops->kind == ValueKind::pointer && !_flat(ops->inner())) {
                    (void)_hold(ops->pointer_of(place), nullptr);
                }
            }

            // A value read inside a container's or a setter's own call: its
            // frames run there, the net of the stack left before them
            SGCL_API bool _inside_end(bool ok, size_t base);

            SGCL_API bool _stack_left();

            // Whether a value of the type holds no message (read whole where
            // it is met, inside a container's own call)
            SGCL_API static bool _flat(const ValueOps* ops) noexcept;

            // The first member whose key the map's key type does not read
            // (the count when none), found before any value is read
            SGCL_API size_t _first_bad_key(void* p, const ValueOps* ops, const json::member* members, size_t count);

            SGCL_API bool _fail(errc code, std::string words);

            // Whether a finite number fits a float field (the ProtoJSON
            // format: a value out of the type's range is an error, not an
            // infinity); a double field takes every double. Out of range is
            // what rounds to a float's infinity: from FLT_MAX and half its
            // last place on (FLT_MAX's shortest digits, 3.4028235e38, are a
            // double past FLT_MAX that rounds to it: Go, Java and C++ write it)
            static bool _fits_float(const ValueOps* ops, double d) noexcept {
                return ops->size != 4 || !std::isfinite(d) || std::fabs(d) < 0x1.ffffffp+127;
            }

            // An integer from a number or a string of one
            SGCL_API bool _integer(const json& j, bool is_signed, int64_t& i, uint64_t& u);

            // A value of a field: read whole, or a frame opened. Its arms
            // whose locals are many are functions of their own, so that the
            // frame a level of messages through a list keeps on the stack
            // holds none of them (each local a slot of its own in a build
            // with assertions; DESIGN 1564)
            SGCL_API bool _value(const MapperTable& list, const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, const json& j, uint32_t depth);

            // A value read through a view's value form a: the form's value
            // read inside its setter's call, of its type plainly, and given to
            // the setter (DESIGN 1565)
            SGCL_API SGCL_NOINLINE bool _value_form(const MapperTable& list, const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, const MapperAccessor& a, const json& j,
                                                    uint32_t depth);

            // A float or double field given as a string ("NaN", "Infinity", a number's text)
            SGCL_API SGCL_NOINLINE bool _floating_text(void* p, const ValueOps* ops, const json& j);

            // A bytes field: base64 of either alphabet, the padding optional
            SGCL_API SGCL_NOINLINE bool _base64_bytes(void* p, AnchorAt where, const ValueOps* ops, const json& j);

            // A sequence's, a set's or a fixed array's elements: read whole, one at a time, or a frame opened
            SGCL_API SGCL_NOINLINE bool _elements(const MapperTable& list, const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, const json& j, uint32_t depth);

            // A map's entries: read whole, or a frame opened
            SGCL_API SGCL_NOINLINE bool _entries(const MapperTable& list, const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, const json& j, uint32_t depth);

            // An optional of a value holding no message whose filling runs the program's code: anchored while it is read
            SGCL_API SGCL_NOINLINE bool _flat_in_optional(const MapperTable& list, const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, const json& j,
                                                          uint32_t depth);

            // A list's elements that may hold messages (an in-place sequence
            // without an element found by its index): read one at a time as
            // read_elements adds them, the frames each opens run in its call,
            // under the net of the stack left (DESIGN 1502, round 1)
            SGCL_API bool _one_at_a_time(const MapperTable& list, const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, const json& j, uint32_t depth,
                                         bool code);

            // A member's value into the field's place (a oneof's alternative made first)
            SGCL_API bool _member(const MapperTable& list, const MapperEntry& f, void* p, AnchorAt where, const ValueOps* ops, int alternative, const json& j, uint32_t depth);

            // A member through its setter or its view
            SGCL_API SGCL_NOINLINE bool _entry(const MapperTable& list, const MapperEntry& f, void* object, AnchorAt where, int alternative, const json& j, uint32_t depth);

            FieldFrames _frames;   // the field lists of the types described object by object, a depth each
            sgcl::detail::FrameStack<Frame, 8> _stack;
            size_t _owed = 0;
            std::vector<Act> _acts;
            std::vector<uint8_t> _given;
            vector<tracked_ptr<const void>> _held;
            Anchors _anchors;   // the anchors of the optionals' values and the alternatives being read
        };
    }

    namespace detail {
        template<class T>
        expected<T, protobuf::error> pb_from_json(const json& value, CallView view) {
            T message{};
            PbJsonReader r;
            r.views.use(view);
            if (!r.message(std::addressof(message), value_ops<T>(), value, 0)) {
                protobuf::error e = *r.failure;
                e.set_path(string(r.path_text()));
                return unexpected<protobuf::error>(std::move(e));
            }
            return message;
        }
    }

    template<class T>
    json protobuf::to_json(const T& message) {
        detail::PbJsonWriter w;
        return w.message(std::addressof(message), detail::value_ops<T>());
    }

    template<class T>
    json protobuf::to_json(const T& message, const mapper_view<T>& view) {
        detail::PbJsonWriter w;
        w.views.use(detail::MapperAccess::call(view));
        return w.message(std::addressof(message), detail::value_ops<T>());
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, protobuf::error> protobuf::from_json(const json& value) {
        return detail::pb_from_json<T>(value, {});
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, protobuf::error> protobuf::from_json(const json& value, const mapper<T>& m) {
        return detail::pb_from_json<T>(value, detail::MapperAccess::call(m));
    }
}
