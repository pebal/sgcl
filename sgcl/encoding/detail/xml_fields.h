//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/encoding/xml.h>   // included at the end of xml.h, after what it builds on (a header of its own compiles too)

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/encoding/detail/anchors.h>
#include <sgcl/encoding/detail/held_store.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/io/reader.h>

#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// The operations of the types and their tables are core's (core/detail/value_ops.h)
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
}

// The types of a program in XML, through their default views
// (describe(field_list&)) or the views a call gives: the definitions of
// xml's members parse<T>, async_parse<T>, as<T>, from,
// stringify, reader::read<T> and writer::value. A type is mapped as Go
// maps a structure:
//
//   - a field is a child element named as the field (a name as written,
//     "dc:title", or "{namespace}local" to match by namespace). Written,
//     "{namespace}local" is the element local declaring its namespace
//     (xmlns="namespace"), an attribute "{namespace}local" is local under
//     a prefix ns1, ns2, ... its element declares (xml:local for the XML
//     namespace); a prefixed name is written as it is, and its prefix is
//     declared by an attribute field "xmlns:dc" of the element or of one
//     around it, as the document it is read from declares it (the prefixes
//     ns1, ns2, ... are best left to "{namespace}local" attributes: an
//     element with such attributes may declare them again for what is
//     inside it);
//   - a field marked attribute() is an attribute of the element, one
//     marked text() the element's own text;
//   - a number, a boolean, a string, an enum (by its names() or its value)
//     or a type with to_text/from_text is text: the element's text, or the
//     attribute's value;
//   - a sequence or a set (vector, list, set, the immutable ones, array<T,
//     N>) is the element repeated, once for each value; an optional or a
//     tracked_ptr is an element that may be absent (an attribute too);
//   - a type with describe() is an element holding its fields.
//
// Maps, tuples, variants and json values have no form in XML here: a field
// of one is errc::unsupported_value when written and errc::type_mismatch
// when read, with its path.
//
// The mapping goes through a tree: a document is read into xml nodes, and
// the nodes are mapped onto the type (so an element may come in any order,
// the elements of a sequence among others); a value is made into nodes and
// the nodes written. An error of the mapping has the path of the element
// or attribute ("/catalog/book[2]/@id", indexes from 1 as XPath counts)
// and the offset where the element read began.
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;

    SGCL_API bool xml_scalar(ValueKind k) noexcept;

    SGCL_API std::string_view xml_trimmed(std::string_view t) noexcept;

    // Where a mapping is in the tree: a chain of links on the stack, one a
    // level, made into the text of the path ("/order/item[2]/@sku") only
    // when a mapping fails. A path built as a std::string at every field
    // and element was two to four allocations a field on the way that did
    // not fail, which is every way but one.
    struct XmlPath {
        const XmlPath* up = nullptr;
        std::string_view name;   // an element's or an attribute's
        size_t index = 0;        // the position of an element of a list, from 1
        char kind = 0;           // 0 none, '/' an element, '@' an attribute, '[' a position, 't' the text

        // The text of the chain from its first link to this one: two passes
        // up the chain, its length and then its pieces right to left, with
        // no call a link (the chain is as deep as the mapping goes)
        SGCL_API std::string text() const noexcept;
    };

    // What a mapping failed with: the code, the words, the path; the place
    // in the document is set by whoever read it
    struct XmlMapFailure {
        errc code = errc::type_mismatch;
        std::string what;
        std::string path;
    };

    // The mapping of values onto nodes and back, over the operations of
    // their types (core/field_list.h): written once against the kinds, never
    // against the types
    class XmlMapper {
    public:
        static constexpr uint32_t MaxDepth = 512;

        // The levels mapped by calls, the code a shallow value has always
        // run; from CallLevels down a value goes by frames on a stack of
        // their own (_write_by_frames, _read_by_frames), so that MaxDepth
        // and not the thread's stack bounds the nesting
        static constexpr uint32_t CallLevels = 32;

        // Where a walk begins: the tests' hook (typed_walks_by_frames of
        // encoding/detail/typed_walks.h) read once
        SGCL_API XmlMapper() noexcept;
        XmlMapper(const XmlMapper&) = delete;
        XmlMapper& operator=(const XmlMapper&) = delete;

        optional<XmlMapFailure> failure;

        // Where a value the writer walks lies by value inside an element of
        // a vector, a deque or a fixed array (DESIGN 1501): what finds its
        // place again after the program's code ran, which may have grown the
        // container (its buffer moved) or erased before the element. A step
        // from the place of the value it lies in: an entry's member, the
        // place a getter names, an element by its index; then the optionals
        // it is taken out of. Kept: a place that moves with nothing written
        // here (the walk's value, an object a pointer leads to, a getter's
        // value copied or read before the program's code runs again, an
        // element of a set or a list inside the container's own iteration).
        // Same: a getter's or a value form's value that cannot be copied,
        // given for a value inside such an element: its place while that
        // value keeps its address and every vector and deque around it its
        // count, gone once either changed (an assignment of the element in
        // place, or an erase and an insert between two finds, changes
        // neither: a record's size in core's table would tell; DESIGN 1501).
        // Frames: the place of a value the walk by frames around a call by
        // calls keeps, found again by that walk. Value: the place of the
        // value it lies in itself, its optionals then taken out of (an
        // optional's value outside any element, DESIGN 1515). Held: an
        // element of a set or a list of the library's node containers,
        // whose node the walk holds (walk_held_elements): its place while
        // the container still links the node, gone once it does not
        // (package 1576)
        struct SameKeep;
        struct Spot {
            enum Step : uint8_t { Kept, Member, Place, Index, Same, Frames, Value, Held };
            Spot* up = nullptr;                 // the value it lies in (Kept, Frames: none)
            const void* how = nullptr;          // Member: the entry; Place: the getter's accessor; Index, Held: the container's operations;
                                                // Same: its SameKeep (the place the getter gave, what keeps it); Frames: the walk's finder
            size_t index = 0;                   // Index: the element's; Held: the word of its node
            const ValueOps* unwrap = nullptr;   // the optionals it is then taken out of (the outer's operations), or null
            const void* p = nullptr;            // the place, found when _epoch was seen; null: gone (an index past the count, an optional emptied, Same's value moved or a count around it changed, Held's node unlinked)
            uint32_t seen = 0;
            Step step = Kept;
        };

        // The place of s now: found again from the first value above it
        // found since the program's code last ran, a step a value; null
        // when it is gone
        SGCL_API SGCL_NOINLINE const void* _refind(Spot& s);

        // Same: the counts of the vectors and deques around the value s
        // finds, their places found now, outermost last, into k; and whether
        // the value k keeps still holds where the value it lies in is found
        // at u (its address and those counts unchanged; once not, never)
        SGCL_API void _counts_around(const Spot* s, SameKeep& k);
        SGCL_API SGCL_NOINLINE bool _same_holds(const SameKeep& k, const Spot& same, const void* u);

        // The program's code is about to run, or ran: every place found
        // before it is found again before it is read
        SGCL_INLINE_HOT void _ran() noexcept {
            ++_epoch;
            ++_anchors.code;
        }

        // The open value a walk is in is gone after the program's code ran
        // (an optional emptied, an element past the count, a container
        // moved): std::logic_error naming the walk (DESIGN 1514, 1515)
        [[noreturn]] SGCL_API static void _gone_writing();
        [[noreturn]] SGCL_API static void _gone_reading();

        // A place the reader keeps (at: where it lies) found again after the
        // program's code ran; gone, _gone_reading
        SGCL_INLINE_HOT void* _again(void* p, AnchorAt at) {
            if (at.anchor == Anchors::None) {
                return p;
            }
            const void* q = _anchors.place(at);
            if (!q) [[unlikely]] {
                _gone_reading();
            }
            return const_cast<void*>(q);
        }

        // Inside core's filling of what lies at at (a container's element
        // callback, a setter's or a value form's fill): p, where core holds
        // it and writes next (an element added, the setter called), still
        // where it lies after the program's code ran; gone or moved,
        // _gone_reading before core's write (DESIGN 1515, round 1)
        SGCL_INLINE_HOT void _stays(const void* p, AnchorAt at) {
            if (at.anchor != Anchors::None && _anchors.place(at) != p) [[unlikely]] {
                _gone_reading();
            }
        }

        // An optional's text value read (its from_text, the program's code,
        // ran): the optional (of opt, at holder, kept by at) found again and
        // still holding value, else _gone_reading, as protobuf's and avro's
        // readers throw (DESIGN 1558, review O9). Core's assignment of the
        // text into a value its from_text emptied is core's limit (DESIGN
        // 1521); the walk reads nothing of it after
        SGCL_API SGCL_NOINLINE void _text_stays(void* holder, AnchorAt at, const ValueOps* opt, const void* value);

        // The anchor of an optional's value the reader made (place) in the
        // optional holder lying at where
        SGCL_INLINE_HOT AnchorAt _anchor_value(AnchorAt where, const void* holder, const ValueOps* ops, const void* place) {
            return AnchorAt{_anchors.push(where, holder, Anchors::Optional, ops, 0, place), 0};
        }

        // --- a value into nodes ---

        // The element `name` for the value; xml() and a failure when it
        // has no form
        // (fields and f: the field the value is of, for an enum's names)
        //
        // The functions a level of the nesting goes through by calls
        // (element, _element_of, children) keep only what the level below
        // needs in their frames: what a level does on its own (a name
        // checked, a scalar's text, an attribute, a failure's words) is in
        // functions of their own, out of line, whose frames are gone before
        // the next level begins. From CallLevels down an element is made by
        // _write_by_frames, but inside a set's or a list's own iteration, a
        // getter's value that cannot be copied and a value form's that
        // cannot (_within), where a level asks for the stack left
        // (at: where v lies inside an element of a vector, a deque or a
        // fixed array; null: v keeps its place)
        SGCL_API xml element(const ValueOps* ops, const void* v, std::string_view name, const XmlPath& path, uint32_t depth,
                    const MapperTable* of = nullptr, const MapperEntry* field = nullptr, Spot* at = nullptr);

        // element() of an optional that keeps its place (no spot): its
        // value then found again through it, from spots of this frame
        SGCL_API SGCL_NOINLINE xml _element_in_optional(const ValueOps* ops, const void* v, std::string_view name, const XmlPath& path, uint32_t depth,
                                                        const MapperTable* of, const MapperEntry* field);

        // An element from CallLevels down: the calls' walk a level a frame
        // (a record's entries into a builder, a vector's, a deque's and a
        // fixed array's elements by their index), the same element as the
        // calls make; a set's and a list's elements, and a getter's or a
        // value form's value that cannot be copied, inside their own calls.
        // The objects its pointers lead to, the getters' values and the
        // builders of the elements open are held on the walk's stack until
        // their element is made
        SGCL_API SGCL_NOINLINE xml _write_by_frames(const ValueOps* ops, const void* v, std::string_view name, const XmlPath& path, uint32_t depth,
                                                    const MapperTable* of, const MapperEntry* field, Spot* at);

        // The element of a value of a type a view is given for that is not
        // a record: its value form's, or the element of its representations
        SGCL_API SGCL_NOINLINE xml _viewed_element(const ValueOps* ops, const void* v, const MapperTable* t, std::string_view name, const XmlPath& path,
                                                   uint32_t depth, const MapperTable* of, const MapperEntry* field, Spot* at);

        // The table _element_of writes a value by; null when the value is
        // written otherwise (made: a scalar's, a viewed value's, a value
        // form's element) or has no form (a failure)
        SGCL_API SGCL_NOINLINE const MapperTable* _element_table(const ValueOps* ops, const void* v, std::string_view name, const XmlPath& path,
                                                                 uint32_t depth, const MapperTable* of, const MapperEntry* field, xml& made, Spot* at);

        // The element of what a view's unnamed entry gives (at: where v
        // lies inside an element of a vector, a deque or a fixed array,
        // whose value is then copied, or kept while v keeps its place)
        SGCL_API SGCL_NOINLINE xml _value_form_element(const ValueOps* ops, const void* v, const MapperTable* t, std::string_view name, const XmlPath& path,
                                                       uint32_t depth, Spot* at);

        // Whether a getter's or a value form's value of the type o is read
        // before the program's code runs again: a scalar of the library's
        // kinds (a number, a boolean, a string, an enum), or an optional, a
        // fixed array, a vector or a deque of them, none with a view; any
        // other value of a value lying inside an element of a vector, a
        // deque or a fixed array is copied, or kept (Same)
        SGCL_API bool _read_at_once(const ValueOps* o) const noexcept;

        // Whether `name` can be an element's name: a qualified name, or
        // "{uri}local" (the element local declaring uri its default
        // namespace, so that it reads back by the same name); a failure
        // when not
        SGCL_API SGCL_NOINLINE bool _element_name_ok(std::string_view name, const XmlPath& path);

        // The element of a scalar: its text inside
        SGCL_API SGCL_NOINLINE xml _scalar_element(const ValueOps* ops, const void* v, std::string_view name, const XmlPath& path,
                                          const MapperTable* of, const MapperEntry* field);

        struct Expanded;
        struct AttributePrefixes;

        // The element `name` of a value's entries (a record's, a scalar's
        // representations): its attributes, its text and its children; a
        // scalar's one representation where `only` is one of the list's
        // entries: from entry `only` (its first readable) on, the first
        // that omit_empty does not take out, alone, *wrote saying whether
        // one was (DESIGN 1538, 1515)
        SGCL_API xml _element_of(const MapperTable& list, const void* v, std::string_view name, const XmlPath& path, uint32_t depth, Spot* at,
                                 uint32_t only = UINT32_MAX, bool* wrote = nullptr);

        // An entry of the element through its getter or its view: what
        // _element_of does with a value in place (*omitted: true when
        // omit_empty took the value out)
        SGCL_API SGCL_NOINLINE bool _entry_through(xml::builder& b, const MapperTable& list, const MapperEntry& f, const void* v, AttributePrefixes& prefixes,
                                                   const Expanded& x, std::string_view name, std::string_view n, const XmlPath& path, uint32_t depth,
                                                   bool elements, Spot* at, bool* omitted = nullptr);

        // A field written as an attribute of the element or as its text;
        // false on a failure (n: the element's name as written)
        SGCL_API SGCL_NOINLINE bool _attribute_or_text(xml::builder& b, const MapperEntry& f, const MapperTable& fields, const void* value,
                                              const ValueOps* ops, AttributePrefixes& prefixes, const Expanded& x, std::string_view name,
                                              std::string_view n, const XmlPath& path, bool elements);

        // A name "{uri}local" taken apart; expanded false for any other
        struct Expanded {
            bool expanded = false;
            std::string_view uri;
            std::string_view local;
        };

        SGCL_API static Expanded _expanded(std::string_view name) noexcept;

        // The prefixes an element declares for its attributes of the form
        // "{uri}local": ns1, ns2, ... one a namespace, past every prefix
        // the element's name and its other attribute fields use
        struct AttributePrefixes {
            std::vector<pair<std::string_view, std::string>> declared;   // uri, prefix
            size_t next = 0;

            SGCL_API const std::string& of(std::string_view uri, std::string_view element, const MapperTable& fields, xml::builder& b);
        };

        // The elements of a field: one, none (null), or one a value of a
        // sequence
        SGCL_API bool children(xml::builder& b, const MapperEntry& f, const void* value, const ValueOps* ops, const MapperTable* fields, const XmlPath& path,
                               uint32_t depth, Spot* at);

        // The elements of a list, one a value: out of line, out of the frame
        // of children(). A vector's, a deque's and a fixed array's by their
        // index, the count read again at each and the container's place
        // found again after the program's code ran; a set's and a list's
        // of the library's whose elements run the program's code by their
        // nodes held (_held_list); any other inside the container's own
        // iteration
        SGCL_API SGCL_NOINLINE bool _children_list(xml::builder& b, const MapperEntry& f, const void* value, const ValueOps* ops, const MapperTable* fields,
                                                   const XmlPath& path, uint32_t depth, Spot* at);

        // A list's, a set's of std's whose elements' writing runs the
        // program's code: from the writer's copies (DESIGN 1564); 1 written,
        // 0 failed, -1 an element the copy cannot take, nothing written
        SGCL_API SGCL_NOINLINE int _copied_list(xml::builder& b, const MapperEntry& f, const void* value, const ValueOps* ops, const MapperTable* fields,
                                                const XmlPath& path, uint32_t depth);

        // A set's, a list's of the library's node containers whose
        // elements' writing runs the program's code: each element's node
        // held, its place a spot of the node (Spot::Held), the open element
        // its own code erased the walk's std::logic_error (package 1576)
        SGCL_API SGCL_NOINLINE bool _held_list(xml::builder& b, const MapperEntry& f, const void* value, const ValueOps* ops, const MapperTable* fields,
                                               const XmlPath& path, uint32_t depth, Spot* at);

        // A vector's, a deque's and a fixed array's elements by their index:
        // the spots of the container and of the element under way in this
        // frame alone, out of the frame of a list's or a set's iteration
        SGCL_API SGCL_NOINLINE bool _children_by_index(xml::builder& b, const MapperEntry& f, const void* value, const ValueOps* ops, const MapperTable* fields,
                                                       const XmlPath& path, uint32_t depth, Spot* at);

        // A member of a value that lies inside a container's element (spot):
        // its elements with the member's spot in this frame alone, out of
        // the frame of _element_of, which a value that keeps its place goes
        // through without one
        SGCL_API SGCL_NOINLINE bool _member_children(xml::builder& b, const MapperTable& list, const MapperEntry& f, const void* value, const XmlPath& at,
                                                     uint32_t depth, Spot* spot);

        // The text of a value of a scalar kind (a text type's: its own
        // function, the program's code)
        optional<string> text(const ValueOps* ops, const void* v, const MapperTable* fields, const MapperEntry* f, const XmlPath& path) {
            char buf[64];
            switch (ops->kind) {
                case ValueKind::boolean:
                    return string(ops->get_bool(v) ? "true" : "false");
                case ValueKind::floating: {
                    double d = ops->get_double(v);
                    if (std::isnan(d)) {
                        return string("NaN");
                    }
                    if (std::isinf(d)) {
                        return string(d > 0 ? "INF" : "-INF");
                    }
                    return string(std::string_view(buf, ops->number_text(v, buf)));
                }
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                    return string(std::string_view(buf, ops->number_text(v, buf)));
                case ValueKind::enumeration:
                    if (fields && f && f->names_count) {
                        int64_t i = ops->get_int(v);
                        if (i < 0 || uint64_t(i) >= f->names_count) {
                            _fail(errc::unsupported_value, "the value " + std::to_string(i) + " has no name among the field's names()", path);
                            return nullopt;
                        }
                        return string(FieldAccess::name(*fields, *f, size_t(i)));
                    }
                    return string(std::string_view(buf, ops->number_text(v, buf)));
                case ValueKind::string:
                    return ops->get_text(v);
                case ValueKind::text:
                    return _text_of(ops, v);
                default:
                    _unsupported(ops, path);
                    return nullopt;
            }
        }

        // --- nodes into a value ---

        // The value from an element (or, for a scalar, from its text); from
        // CallLevels down by _read_by_frames, but inside the read_elements
        // of a vector, a deque or a list of anything but pointers
        // (_within), where a level asks for the stack left
        // (at: where v lies, found again after the program's code ran: an
        // optional's value the reader made, a member of one; None: v keeps
        // its place)
        SGCL_API bool from_element(const ValueOps* ops, void* v, const xml& node, const XmlPath& path, uint32_t depth,
                          const MapperTable* of = nullptr, const MapperEntry* field = nullptr, AnchorAt at = AnchorAt{});

        // from_element of an optional holding what may run the program's
        // code: its value made, anchored, read, the anchor let go of
        SGCL_API SGCL_NOINLINE bool _from_optional(const ValueOps* ops, void* v, const xml& node, const XmlPath& path, uint32_t depth,
                                                   const MapperTable* of, const MapperEntry* field, AnchorAt at);

        // A value from CallLevels down: the calls' walk a level a frame (a
        // record's entries; a set's, a forward_list's, a dynamic_array's
        // and an immutable sequence's elements made apart and moved in at
        // the end; a fixed array's in place; a vector's, a deque's and a
        // list's pointers to objects made apart, held, and handed in by
        // its read_elements at the end), what the calls read in the same
        // order. The other elements of a vector, a deque or a list (records
        // by value) are read by calls inside their read_elements, each made
        // apart and added once whole, and so is what lies below them
        // (_within, a level asking for the stack left): no place inside the
        // program's container is kept while its setters run. An entry whose setter
        // has no value of its own to make, and such a value form, by calls
        // inside the setter's call. The objects made for its pointers, the setters' and value
        // forms' values and the nodes the frames read are held on the
        // walk's stack until their value is read
        SGCL_API SGCL_NOINLINE bool _read_by_frames(const ValueOps* ops, void* v, const xml& node, const XmlPath& path, uint32_t depth,
                                                    const MapperTable* of, const MapperEntry* field, AnchorAt at);

        // The one element child of node a scalar's representations name:
        // its position among the children and its entry; a failure at path
        // when there is not one, or it names none
        SGCL_API SGCL_NOINLINE bool _representation(const xml& node, const MapperTable& t, const XmlPath& path, size_t& at, uint32_t& entry);

        // A representation's value read into its entry of v (in place, or
        // through its setter), as _fill reads an entry
        SGCL_API SGCL_NOINLINE bool _representation_from(const MapperTable& t, const MapperEntry& e, void* v, const xml& one, const XmlPath& path,
                                                         uint32_t depth, AnchorAt at);

        // Whether an element of node's children is named `wanted` (a name
        // as written, or "{uri}local"), as xml::child finds one
        SGCL_API static bool _named(const xml& k, std::string_view wanted) noexcept;

        // A scalar from an element's text: out of line, as all a level
        // does on its own (see element())
        SGCL_API SGCL_NOINLINE bool _scalar_from(const ValueOps* ops, void* v, const xml& node, const XmlPath& path, const MapperTable* of,
                                        const MapperEntry* field);

        // The entries of a value from the attributes, the text and the
        // children of its element
        SGCL_API bool _entries_from(void* v, const MapperTable& list, const xml& node, const XmlPath& path, uint32_t depth, AnchorAt at);

        // A field read from an attribute of the element or from its text;
        // false on a failure
        SGCL_API SGCL_NOINLINE bool _attribute_or_text_from(const MapperEntry& f, const MapperTable& fields, void* object, const xml& node, const XmlPath& path,
                                                            AnchorAt where);

        // A value of a type a view is given for: a record by its entries
        // (or its value form, from an element without child elements), a
        // scalar by the one representation among the element's children,
        // or its value form, or itself
        SGCL_API SGCL_NOINLINE bool _viewed_from(const ValueOps* ops, void* v, const MapperTable* t, const xml& node, const XmlPath& path, uint32_t depth,
                                                 const MapperTable* of, const MapperEntry* field, AnchorAt at = AnchorAt{});

        // A value of a scalar kind from its text: numbers and booleans with
        // the white space around them left out (XML Schema collapses it),
        // strings as they are
        SGCL_API bool from_text(const ValueOps* ops, void* v, std::string_view t, const MapperTable* fields, const MapperEntry* f, const XmlPath& path);

        // The views of the call and of the entries the mapping is in
        ViewSet views;

    private:
        SGCL_API SGCL_NOINLINE void _fail(errc code, const std::string& what, const XmlPath& path) noexcept;

        SGCL_NOINLINE void _unsupported(const ValueOps* ops, const XmlPath& path) noexcept {
            _fail(errc::unsupported_value, _no_form(ops), path);
        }

        // A text type's text: its own function, the program's code
        SGCL_API SGCL_NOINLINE string _text_of(const ValueOps* ops, const void* v);

        // OmitEmpty's test of a value: a type of the program's answers by
        // its own empty() or ==, the program's code
        SGCL_API bool _is_empty(const ValueOps* ops, const void* v);

        // A record's text by its view's value form: its getter, the
        // program's code
        SGCL_API SGCL_NOINLINE int _value_text(const void* v, const ValueOps* ops, const MapperTable& fields, const MapperEntry& f, std::string& out);

        SGCL_NOINLINE void _unsupported_read(const ValueOps* ops, const XmlPath& path) noexcept {
            _fail(errc::type_mismatch, _no_form(ops), path);
        }

        // Why a value has no element: a list is a field's element
        // repeated, never an element of its own (the root, an optional's)
        SGCL_INLINE_HOT static std::string _no_form(const ValueOps* ops) noexcept {
            if (ops->kind == ValueKind::sequence || ops->kind == ValueKind::set || ops->kind == ValueKind::fixed) {
                return "a list has no element of its own in XML: it is a field's element repeated";
            }
            return std::string(ops->name) + " of this kind (a map, a tuple, a variant, json) has no form in XML";
        }

        SGCL_API static bool _has_element_children(const xml& node) noexcept;

        SGCL_API bool _literal(const ValueOps* ops, void* v, std::string_view s, const XmlPath& path);

        // An attribute's or the text's value into a scalar field, or an
        // optional or pointer to one
        SGCL_API bool _scalar_into(const ValueOps* ops, void* v, std::string_view t, const MapperTable* fields, const MapperEntry* f, const XmlPath& path, AnchorAt at);

        // An entry filled through fill (in place, or through its setter);
        // a refusal of the setter is invalid_value at the path. v lies at
        // where: core calls the setter on it after fill, so it is found
        // again at fill's end (DESIGN 1515, round 1)
        template<class F>
        bool _fill(const MapperTable& list, const MapperEntry& f, void* v, F&& fill, const XmlPath& at, AnchorAt where) {
            std::string refused;
            auto checked = [&](void* x, const ValueOps* o) -> bool {
                const bool ok = fill(x, o);
                _stays(v, where);
                return ok;
            };
            // a setter's call, the program's code, around the value read
            // inside it (a member a pointer names runs none)
            _ran();
            const int s = fill_entry(list, f, v, checked, refused);
            _ran();
            if (s == SetRefused) {
                _fail(errc::invalid_value, refused.empty() ? std::string("the value was refused") : refused, at);
                return false;
            }
            if (s != SetDone && !failure) {
                _fail(errc::type_mismatch, "the value could not be read", at);
            }
            return s == SetDone;
        }

        // A field that is elements: the children of that name (into the
        // member in place, or into a value given to the entry's setter)
        SGCL_API bool _field_from(const MapperEntry& f, const MapperTable* fields, void* object, const xml& node, const XmlPath& path, uint32_t depth,
                                  AnchorAt where);

        // The elements of a field into its value
        SGCL_API bool _field_into(const MapperEntry& f, const MapperTable* fields, void* value, const ValueOps* ops, const xml& node, const XmlPath& at,
                                  uint32_t depth, AnchorAt where);

        // A field read through its setter: its element there, or none
        SGCL_API SGCL_NOINLINE bool _field_through(const MapperEntry& f, const MapperTable* fields, void* object, const xml& node, const XmlPath& at,
                                                   uint32_t depth, AnchorAt where);

        // A field's element not there: a failure when it is required
        SGCL_API SGCL_NOINLINE bool _absent(const MapperEntry& f, const XmlPath& at);

        // The elements of a list or an array field: out of line (their
        // context, the calls through read_elements), out of the frame of
        // _field_from
        SGCL_API SGCL_NOINLINE bool _field_from_list(const MapperEntry& f, const MapperTable* fields, void* value, const ValueOps* ops, const xml& node,
                                                     const XmlPath& at, uint32_t depth, AnchorAt where);

        FieldFrames _frames;   // the field lists of the types described object by object, a depth each
        uint32_t _calls = CallLevels;   // CallLevels, or 0 under the tests' hook (the constructor)
        uint32_t _framed = 0;           // the walks by frames open: a failure's path is then the piece below their place
        bool _within = false;           // inside a part written or read by calls below CallLevels (a level asks for the stack left)
        uint32_t _epoch = 0;            // the program's code run so far, a count: a Spot found at another is found again
        Anchors _anchors;               // the reader's anchors of the optionals' values it made (DESIGN 1515)
        HeldStore _held_store;          // the elements of the held sets and lists open (walk_held_elements, package 1576)
    };

    SGCL_API xml::error xml_map_error(const XmlMapFailure& f, uint64_t offset) noexcept;

    // A text given as the value of the element: a string_view (std's view),
    // a text slice, a literal or another array of char (to its first NUL or
    // its end), a char pointer (to its NUL, a null one the empty text). xml
    // writes it as a string's text, as json's JsonScalar takes the same kinds
    // (DESIGN 672), so save and async_save take one set of values
    template<class T>
    concept XmlTextValue = std::same_as<T, std::string_view> || std::same_as<T, string_slice>
                        || std::same_as<T, const char*> || std::same_as<T, char*>
                        || (std::is_array_v<T> && std::same_as<std::remove_cv_t<std::remove_extent_t<T>>, char>);
}

namespace sgcl::inline v1::encoding {
    template<class T>
    expected<T, xml::error> xml::_as(uint64_t offset, detail::CallView view) const {
        static_assert(std::is_default_constructible_v<T>, "encoding::xml: a type read from XML needs a default constructor");
        if (!exists()) {
            return unexpected<error>(error(errc::missing_field, offset, string("no element to read")));
        }
        T value{};
        detail::XmlMapper m;
        m.views.use(view);
        if (!m.from_element(detail::value_ops<T>(), &value, *this, detail::XmlPath{nullptr, name().as_string_view(), 0, '/'}, 0)) {
            return unexpected<error>(detail::xml_map_error(*m.failure, offset));
        }
        return value;
    }

    // A tree has no input text: the error is the path alone
    template<class T>
    SGCL_INLINE_HOT expected<T, xml::error> xml::as() const {
        auto v = _as<T>(0);
        if (!v) {
            detail::ErrorAccess::without_place(v.error());
        }
        return v;
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, xml::error> xml::as(const mapper<T>& m) const {
        auto v = _as<T>(0, detail::MapperAccess::call(m));
        if (!v) {
            detail::ErrorAccess::without_place(v.error());
        }
        return v;
    }

    template<class V, class T>
    requires (!std::is_same_v<V, T>)
    SGCL_INLINE_HOT expected<V, xml::error> xml::as(const mapper<T>& m) const {
        auto v = _as<V>(0, detail::MapperAccess::call(m));
        if (!v) {
            detail::ErrorAccess::without_place(v.error());
        }
        return v;
    }

    template<class T>
    expected<xml, xml::error> xml::_from(string_view name, const T& value, detail::CallView view) {
        if constexpr (detail::XmlTextValue<T>) {
            return _from(name, string(value), view);   // the text as a string's (string's constructors: a null pointer empty)
        } else {
            detail::XmlMapper m;
            m.views.use(view);
            auto n = m.element(detail::value_ops<T>(), &value, name, detail::XmlPath{nullptr, name, 0, '/'}, 0);
            if (m.failure) {
                auto e = detail::xml_map_error(*m.failure, 0);
                return unexpected<error>(std::move(detail::ErrorAccess::without_place(e)));
            }
            if (!n.exists()) {
                error e(errc::unsupported_value, 0, string("a null value has no element"));
                return unexpected<error>(std::move(detail::ErrorAccess::without_place(e)));
            }
            return n;
        }
    }

    template<class T>
    SGCL_INLINE_HOT expected<xml, xml::error> xml::from(string_view name, const T& value) {
        return _from(name, value, {});
    }

    template<class V, class T>
    SGCL_INLINE_HOT expected<xml, xml::error> xml::from(string_view name, const V& value, const mapper_view<T>& view) {
        return _from(name, value, detail::MapperAccess::call(view));
    }

    template<class T>
    SGCL_INLINE_HOT expected<string, xml::error> xml::stringify(string_view name, const T& value, const style& s) {
        auto n = from(name, value);
        if (!n) {
            return unexpected<error>(std::move(n.error()));
        }
        return n->to_string(s);
    }

    template<class V, class T>
    SGCL_INLINE_HOT expected<string, xml::error> xml::stringify(string_view name, const V& value, const mapper_view<T>& view, const style& s) {
        auto n = from(name, value, view);
        if (!n) {
            return unexpected<error>(std::move(n.error()));
        }
        return n->to_string(s);
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, xml::error> xml::_typed(expected<xml, error>&& tree, uint64_t at, detail::CallView view) {
        if (!tree) {
            return unexpected<error>(std::move(tree.error()));
        }
        return tree->template _as<T>(at, view);
    }

    // A document in memory: the error of the mapping has the line and the
    // column of the element it was found under the root of
    template<class T>
    SGCL_INLINE_HOT expected<T, xml::error> xml::parse(string_view text) {
        return parse<T>(text, options());
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, xml::error> xml::parse(const io::reader& in) {
        return parse<T>(in, options());
    }

    template<class T>
    SGCL_INLINE_HOT async::task<expected<T, xml::error>> xml::async_parse(const io::reader& in) noexcept {
        return async_parse<T>(in, options());
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, xml::error> xml::_parse_text(string_view text, const options& o, detail::CallView view) {
        uint64_t at = 0;
        auto v = _typed<T>(_parse_root(text, o, at), at, view);
        if (!v && v.error().line() == 0) {
            v.error().locate(text);
        }
        return v;
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, xml::error> xml::parse(string_view text, const options& o) {
        return _parse_text<T>(text, o, {});
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, xml::error> xml::parse(const io::reader& in, const options& o) {
        uint64_t at = 0;
        return _typed<T>(_parse_root(in, o, at), at);
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, xml::error> xml::parse(string_view text, const mapper<T>& m) {
        return _parse_text<T>(text, options(), detail::MapperAccess::call(m));
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, xml::error> xml::parse(string_view text, const mapper<T>& m, const options& o) {
        return _parse_text<T>(text, o, detail::MapperAccess::call(m));
    }

    template<class V, class T>
    requires (!std::is_same_v<V, T>)
    SGCL_INLINE_HOT expected<V, xml::error> xml::parse(string_view text, const mapper<T>& m) {
        return _parse_text<V>(text, options(), detail::MapperAccess::call(m));
    }

    template<class V, class T>
    requires (!std::is_same_v<V, T>)
    SGCL_INLINE_HOT expected<V, xml::error> xml::parse(string_view text, const mapper<T>& m, const options& o) {
        return _parse_text<V>(text, o, detail::MapperAccess::call(m));
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, xml::error> xml::parse(const io::reader& in, const mapper<T>& m) {
        uint64_t at = 0;
        return _typed<T>(_parse_root(in, options(), at), at, detail::MapperAccess::call(m));
    }

    template<class T>
    async::task<expected<T, xml::error>> xml::async_parse(io::reader in, options o) noexcept {
        uint64_t at = 0;   // in this frame: the library's task writes it, this one awaits
        auto tree = co_await _async_parse_root(std::move(in), std::move(o), at);
        co_return _typed<T>(std::move(tree), at);
    }

    template<class T>
    async::task<expected<T, xml::error>> xml::async_parse(io::reader in, mapper<T> m) noexcept {
        uint64_t at = 0;   // in this frame: the library's task writes it, this one awaits
        auto tree = co_await _async_parse_root(std::move(in), options(), at);
        co_return _typed<T>(std::move(tree), at, detail::MapperAccess::call(m));
    }

    template<class T>
    optional<T> xml::reader::_typed_node(detail::XmlReaderState& s, optional<xml> node, detail::CallView view) {
        if (!node) {
            return nullopt;
        }
        const uint64_t at = detail::XmlReaderAccess::node_offset(s);
        if (!node->is_element()) {
            detail::XmlReaderAccess::fail(s, error(errc::type_mismatch, at, string("expected an element, found text")));
            return nullopt;
        }
        auto v = node->template _as<T>(at, view);
        if (!v) {
            detail::XmlReaderAccess::fail(s, std::move(v.error()));
            return nullopt;
        }
        return std::move(*v);
    }

    template<class T, class M>
    async::task<optional<T>> xml::reader::_co_read(tracked_ptr<detail::XmlReaderState> w, M m) {
        using Access = detail::XmlReaderAccess;
        auto& s = *w;   // w, in this frame, holds the state
        if (Access::last_error(s)) {
            co_return nullopt;
        }
        auto node = co_await Access::async_read(w);
        if constexpr (std::is_same_v<M, std::nullptr_t>) {
            co_return _typed_node<T>(s, std::move(node));
        } else {
            co_return _typed_node<T>(s, std::move(node), detail::MapperAccess::call(m));
        }
    }

    template<class T>
    SGCL_INLINE_HOT optional<T> xml::reader::read() const {
        auto& s = *_held();
        if (detail::XmlReaderAccess::last_error(s)) {
            return nullopt;
        }
        return _typed_node<T>(s, detail::XmlReaderAccess::read(s));
    }

    template<class T>
    SGCL_INLINE_HOT async::task<optional<T>> xml::reader::async_read() const {
        return _co_read<T>(_held(), nullptr);
    }

    template<class T>
    SGCL_INLINE_HOT optional<T> xml::reader::read(const mapper<T>& m) const {
        auto& s = *_held();
        if (detail::XmlReaderAccess::last_error(s)) {
            return nullopt;
        }
        return _typed_node<T>(s, detail::XmlReaderAccess::read(s), detail::MapperAccess::call(m));
    }

    template<class T>
    SGCL_INLINE_HOT async::task<optional<T>> xml::reader::async_read(mapper<T> m) const {
        return _co_read<T>(_held(), std::move(m));
    }

    template<class T>
    SGCL_INLINE_HOT const xml::writer& xml::writer::value(string_view name, const T& v) const {
        detail::XmlOut& out = _core().out;
        if (out.stopped()) {
            return *this;
        }
        auto n = xml::from(name, v);
        if (!n) {
            out.fail(std::move(n.error()));
            return *this;
        }
        return node(*n);
    }

    template<class V, class T>
    SGCL_INLINE_HOT const xml::writer& xml::writer::value(string_view name, const V& v, const mapper_view<T>& view) const {
        detail::XmlOut& out = _core().out;
        if (out.stopped()) {
            return *this;
        }
        auto n = xml::from(name, v, view);
        if (!n) {
            out.fail(std::move(n.error()));
            return *this;
        }
        return node(*n);
    }
}
