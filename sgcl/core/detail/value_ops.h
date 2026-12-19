//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/json_number.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/held_access.h>
#include <sgcl/core/detail/lent.h>
#include <sgcl/core/detail/os.h>   // same_type
#include <sgcl/core/array.h>
#include <sgcl/core/detail/type_info.h>
#include <sgcl/core/family.h>
#include <sgcl/core/less.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/ordered_map.h>
#include <sgcl/core/ordered_set.h>
#include <sgcl/core/set.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/variant.h>
#include <sgcl/core/vector.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <concepts>
#include <cstddef>
#include <cstring>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <ranges>
#include <string>
#include <span>
#include <string_view>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <variant>
#include <vector>

// The operations of a type as the formats see it (one constant table per
// type, detail::ValueOps), and the tables of fields they walk
// (detail::MapperTable): what describe() gives a type by default
// (field_list.h) and what a mapper_view or a mapper gives it for one call
// (mapper.h).
//
// Every type a field may have is one of the kinds of ValueKind, so a format
// is written once against the kinds and never against the types. A record
// is walked through a table of entries: an entry is a name, the operations
// of its value's type, the options, and the way to its value — an offset
// from the object (a member, read and written in place), or the functions
// of a view (a value computed by a getter, given to a setter). A type's
// default table is made once for the type, from describe() run on one
// object made for it, and then serves every object of the type; nothing is
// kept per object. The tables hold no tracked pointer: a default one is a
// static of its own, the table of a view lives in the view's managed state.
namespace sgcl::inline v1 {
    template<class It>
    class range;   // range.h
}

namespace sgcl::inline v1::encoding {
    class json;
}

namespace sgcl::inline v1 {
    class field_list;
}

namespace sgcl::inline v1::detail {
    // What a value of a field is, as the formats see it
    enum class ValueKind : uint8_t {
        boolean,
        signed_integer,     // int8_t ... int64_t, and the enums without names
        unsigned_integer,
        floating,           // float or double (size() says which)
        string,             // sgcl::string, std::string
        text,               // a type with to_text() and from_text()
        enumeration,        // an enum: an integer, or one of the field's names
        optional,           // optional<T>: null or the value
        pointer,            // tracked_ptr<T>: null or a new object
        sequence,           // vector, deque, list, dynamic_array, the immutable ones... : an array
        fixed,              // array<T, N>, std::array, T[N]: an array of exactly N
        set,                // set, sorted_set...: an array
        map,                // map, sorted_map, ordered_map...: an object keyed by the key's text
        tuple,              // pair, tuple: an array of their elements
        record,             // a type of fields (describe(), or a view): an object of its fields
        variant,            // variant: an object with a tag (the field's tagged())
        json,               // encoding::json: the value as it is
        custom_json         // a type with to_json() and from_json()
    };

    // A callback of a format, called with a context of its own: what a
    // table of operations hands an element, an entry or a value to
    using ElementFn = bool (*)(void* ctx, const void* element);
    using EntryFn = bool (*)(void* ctx, std::string_view key, const void* value);
    using ReadFn = bool (*)(void* ctx, void* value);
    using MoreFn = bool (*)(void* ctx);
    using KeyFn = bool (*)(void* ctx, std::string_view& key);   // false: no more keys

    // An element (a map: an entry, its key's and its value's places) with
    // the word that keeps the node it lies in (ValueOps::for_each_held)
    using HeldFn = bool (*)(void* ctx, const void* element, const tracked_ptr<const void>& owner);
    using HeldEntryFn = bool (*)(void* ctx, const void* key, const void* value, const tracked_ptr<const void>& owner);

    // What a checked walk (ValueOps::for_each_checked, for_each_entry_checked)
    // hands out: an element (a map: an entry, its key's text and its value's
    // place) with the node core holds it by while fn runs, the place of the
    // node a held_in of the container asks about; null where the form holds
    // none (an index form, an immutable container's version, a map's found
    // or copied key order or its gathered places, a program's own container,
    // a concurrent one's or std's own iteration, a sequence's or a set's walk
    // and a map's own order with no test; a node map's key order gives it with
    // or without a test, its held forms the same code under either). The
    // node's memory is kept by core's word for the whole call, so a walk may
    // ask held_in of it after the program's code ran inside fn: false says
    // the element fn is reading was erased, and is not to be read again
    // (DESIGN 1514, 1568)
    using OpenElementFn = bool (*)(void* ctx, const void* element, const void* node);
    using OpenEntryFn = bool (*)(void* ctx, std::string_view key, const void* value, const void* node);

    // How a walk that keeps an element of a container across the
    // program's code holds it (ValueOps::element_hold)
    enum class ElementHold : uint8_t {
        calls,      // none: read inside the container's own iteration, by calls (a program's container)
        index,      // by its index, the count read again (vector, deque, the flat ones, a fixed array)
        node,       // by its node (for_each_held, held_in): list, forward_list, the sorted and hashed ones, the concurrent ones
        version     // by the container's version, held whole (hold_version): an immutable one
    };

    // How an index element's place is found again with no call
    // (ValueOps::contiguous)
    enum class ElementPlace : uint8_t {
        none,       // through element_of, an indirect call
        words,      // the count and the first element's address are words of the container object
        inline_n    // the object is its elements (a fixed array, fixed_count of them)
    };

    // The order of a map's entries a walk asks for (ValueOps::for_each_entry_in)
    enum class EntryOrder : uint8_t {
        unsorted,       // the map's own order; given with a walk's test (for_each_entry_checked), a node map's nodes held
                        // for the call, an entry the program's code erased meanwhile passed over
        sorted,         // the keys' texts in order; each entry's node held, an entry the program's code erased meanwhile passed over;
                        // a program's map with neither find nor entries that can be copied refused (logic_error, before any entry)
        sorted_plain,   // the same, from places the call gathers first: only where fn runs no code of the program
        unsorted_plain  // the map's own iteration, by calls inside it, with a walk's test too (DESIGN 1562): only where fn
                        // runs no code of the program
    };

    // The form a map's walk in key order (EntryOrder::sorted) takes, so that
    // a caller that keeps a place past the walk, or sends one kind
    // elsewhere, can tell (ValueOps::key_order; DESIGN 1562)
    enum class KeyOrderForm : uint8_t {
        none,       // not a map
        held,       // each entry's node held, held_in asked: the places lie in the map's nodes
        version,    // an immutable map's version held for the call, its entries' places gathered: the places lie in the version
        found,      // the keys copied, each entry found again by its key: the places lie in the map
        copied,     // the entries copied (a program's map without find): the places lie in core's copies, destroyed when
                    // the walk returns
        refused     // a logic_error before any entry (a program's map without find whose entries cannot be copied)
    };

    // A walk's own test (ValueOps::for_each_entry_checked, the checked byte
    // entries), called by core with its context after a call of the
    // program's code core made and before core touches the container, an
    // entry, a copy or the block again: false ends the walk; a test that
    // throws ends it with the exception (DESIGN 1562)
    using CheckFn = bool (*)(void* ctx);

    // The test as a walk of core calls it: none (null fn) passes with no call
    struct WalkCheck {
        CheckFn fn = nullptr;
        void* ctx = nullptr;

        SGCL_INLINE_HOT bool operator()() const {
            return !fn || fn(ctx);
        }
    };

    // No test: what the walks that pass none are instantiated with, so that
    // their code is that of a walk with no test at all
    struct NoCheck {
        SGCL_INLINE_HOT constexpr bool operator()() const noexcept {
            return true;
        }

        constexpr operator WalkCheck() const noexcept {
            return WalkCheck{};
        }
    };

    // A map walk's callback as core's forms call it, with the node of the
    // entry where the form holds one: the walks with no node to give
    // (for_each_entry_in) through EntryCall, which drops it, so that their
    // code is that of today; the checked ones through OpenEntryCall
    // (DESIGN 1568)
    struct EntryCall {
        EntryFn fn;
        void* ctx;

        SGCL_INLINE_HOT bool operator()(std::string_view key, const void* value, const void*) const {
            return fn(ctx, key, value);
        }
    };

    struct OpenEntryCall {
        OpenEntryFn fn;
        void* ctx;

        SGCL_INLINE_HOT bool operator()(std::string_view key, const void* value, const void* node) const {
            return fn(ctx, key, value, node);
        }
    };

    // The words an immutable container's version is held by (hold_version)
    inline constexpr size_t VersionWords = 2;

    // How reading an entry of a map ended
    enum class EntryStatus : uint8_t {
        done,
        failed,          // the format's callback said so
        bad_key          // the key's text is not a key of the map's type
    };

    struct MapperTable;

    // The operations of one type, as constant data: the kind and the
    // functions that kind needs (the others are null). A format reads
    // and writes a value through them, knowing nothing else of it.
    struct ValueOps {
        ValueKind kind;
        uint8_t size = 0;                  // the bytes of an integer, a floating or an enum type
        const char* name = "";             // a name for the messages: "int32", "string"...
        // the test of omit_empty(): the default value, an empty text or container, null
        bool (*is_empty)(const void*) = nullptr;
        // boolean
        bool (*get_bool)(const void*) = nullptr;
        void (*set_bool)(void*, bool) = nullptr;
        // integers and enums (an enum by its underlying value); a set
        // out of the type's range fails and leaves the value
        int64_t (*get_int)(const void*) = nullptr;
        bool (*set_int)(void*, int64_t) = nullptr;
        uint64_t (*get_uint)(const void*) = nullptr;
        bool (*set_uint)(void*, uint64_t) = nullptr;
        // floating
        double (*get_double)(const void*) = nullptr;
        void (*set_double)(void*, double) = nullptr;
        // a number set from its decimal literal (JSON's grammar): an
        // integer exactly, a float or a double rounded once. 0: done;
        // 1: not a value of the type (1.5 for an int); 2: out of its range
        int (*set_literal)(void*, std::string_view) = nullptr;
        // the text of a number: a float with a float's shortest digits
        size_t (*number_text)(const void*, char* out) = nullptr;
        // string and text: the value's text; set from a text (false:
        // from_text refused it)
        string (*get_text)(const void*) = nullptr;
        bool (*set_text)(void*, std::string_view) = nullptr;
        // optional, pointer: whether there is a value, the value, a
        // value made (default, or a new object) and given, and null
        bool (*has_value)(const void*) = nullptr;
        const void* (*value)(const void*) = nullptr;
        void* (*emplace)(void*) = nullptr;
        void (*reset)(void*) = nullptr;
        // pointer: the object as a word of no type, and the field set to
        // point to such an object (of its type: the caller checks) — what
        // the formats of object graphs share one object by
        tracked_ptr<const void> (*pointer_of)(const void*) = nullptr;
        void (*adopt)(void*, const tracked_ptr<const void>&) = nullptr;
        // the element's operations: of an optional, a pointer, a
        // sequence, a fixed array, a set; a map's value's
        const ValueOps* (*inner)() = nullptr;
        // a map's key's (string, an integer, text or an enum)
        const ValueOps* (*key)() = nullptr;
        // sequence, fixed, set, map: the count (a string: its characters', byte_data)
        size_t (*count)(const void*) = nullptr;
        // sequence, fixed, set: every element in order, to fn (false stops)
        bool (*for_each)(const void*, void* ctx, ElementFn fn) = nullptr;
        // sequence, set: the container emptied and filled with elements
        // read one at a time while more() says so (read() fills a
        // default element, which is then added); false: a read failed or
        // the test said so. check (given ctx; null: none) runs after each
        // call of the program's code core makes outside more() and read()
        // and before core touches the container again, where no more()
        // follows that call: a container of the program's own whose add
        // returns a new container, built apart (its default constructor,
        // then the assignment of the built one into the target and the built
        // one's destructor), and one gathered first and built by push_front
        // or by its constructor from two iterators (that construction, each
        // push_front, the assignment and the destructor). A container in
        // place (a clear and an add of no result) or one with no clear,
        // built apart, needs none: more() follows its clear and each add, and
        // after the assignment core touches nothing. False from the test
        // ends the read with nothing more asked of the container; a test
        // that throws ends it with the exception. The library's and std's
        // containers run no code of the program there (DESIGN 1568)
        bool (*read_elements)(void*, void* ctx, MoreFn more, ReadFn read, CheckFn check) = nullptr;
        // fixed and tuple: the element i and its operations
        void* (*element)(void*, size_t i, const ValueOps** ops) = nullptr;
        const void* (*element_of)(const void*, size_t i, const ValueOps** ops) = nullptr;
        size_t fixed_count = 0;            // fixed and tuple: N
        // map: every entry with its key's text, sorted by it when asked
        // (a hash map's order is no order), to fn: for_each_entry_in with
        // EntryOrder::sorted or unsorted (sorted may throw logic_error,
        // as for_each_entry_in)
        bool (*for_each_entry)(const void*, void* ctx, EntryFn fn, bool sorted) = nullptr;
        // map: emptied, and filled with an entry for every key next()
        // gives, the value read by read()
        EntryStatus (*read_entries)(void*, void* ctx, KeyFn next, ReadFn read) = nullptr;
        // map: an entry for every key next() gives put into what the map
        // holds, in the place of the one of its key (protobuf's merge);
        // the map as far as it got when a key or a value fails
        EntryStatus (*merge_entries)(void*, void* ctx, KeyFn next, ReadFn read) = nullptr;
        bool hashed = false;               // map, set: hashed (no order of its own), so written sorted
        bool bytes = false;                // sequence, fixed: of std::byte, which protobuf and CBOR write as bytes
        // sequence: the elements stay where read_elements put them, and
        // may be written there until the container is changed again — a
        // vector, a deque, a list; not an immutable one. What clone fills
        // after the sequence is read, a level at a time, not inside the
        // call that reads it
        bool in_place = false;
        // whether reading or writing a value of the type may run code of
        // the program outside the records it reaches, each of which answers
        // for its own fields by the table a walk reads it by
        // (MapperTable::plain): false, by construction, for a boolean, an
        // integer, an enum, a floating type, a string, a record without a
        // conversion to a string, and an optional, a pointer, a variant, a
        // tuple, the library's or std's sequence or fixed array of such,
        // and their set of such keys and map of such values whose key is a
        // string, an integer or a boolean under the library's or std's
        // default hash, equality and order (LibraryKeyOps); true for the
        // rest: a type with its own text or JSON, a record's conversion to
        // a string, a program's own range (its begin(), size() and
        // iterator), a map whose key is the program's (RULES pitfall 35), a
        // set or a map under a hash, an equality or an order of the
        // program's, which runs at every insert (a set of records always).
        // Not counted: the special members of an element or a record, its
        // constructors, assignments and destructor, which core's writes run
        // (a read moves, assigns and destroys elements; emplace makes and
        // moves one); a record with special members of its own runs them
        // in the middle of a write whatever this answers. In the padding
        // after in_place: no offset moved (DESIGN 1511)
        bool calls_program = true;
        // map: the form its walk in key order (EntryOrder::sorted) takes,
        // decided by the same function as the walk's branches. In the
        // padding after calls_program: no offset moved (DESIGN 1562)
        KeyOrderForm key_order = KeyOrderForm::none;
        // a container other threads change while it is walked (concurrent's
        // sets): its checked walk goes on its own iteration and gives no
        // node, and an element another thread or the program's code erased
        // meanwhile is ordinary use, never a walk's logic_error (DESIGN
        // 1514). In the padding after key_order: no offset moved (DESIGN 1568)
        bool concurrent = false;
        // whether READING a value of the type (its iteration, an element's
        // or an entry's read, a map key's text) may run code of the program
        // outside the records it reaches, which answer by their tables
        // (MapperTable::plain): calls_program less a set's or a map's hash,
        // equality and order, which only an insert or a find runs, so a set
        // of plain records under any order answers false. True for a type
        // with its own text or JSON, a record's conversion to a string, a
        // map whose key is of the program's text (RULES pitfall 35), a
        // program's own range or map (its begin(), size() and iterator);
        // an optional, a pointer, a variant, a tuple, a fixed array, the
        // library's or std's sequence or set answer by their parts, a map by
        // its key and its value. In the same padding (DESIGN 1568)
        bool read_calls_program = true;
        // a set, a map, a sequence: the elements (a map's values) such a
        // container takes whole, made first — n default ones in a managed
        // block that owner keeps, stage_stride bytes apart — and filled
        // where they lie, then moved in at once: take empties the container
        // and adds the n elements, take_entries the n values under the keys
        // next() gives (as read_entries puts them: a later key of the same
        // text replaces an earlier one). What clone fills them by, a level
        // at a time, never inside the container's own call. A sequence in
        // place has them too (DESIGN 1511): take(c, nullptr, 0) empties it
        // as read_elements does, and append moves one staged element in.
        // take_entries runs the program's code (a key's from_text, the
        // map's insertion) before each next call of next(), so a caller's
        // test rides in next(): one that finds its holder gone throws
        // there, since a false from next() means no more keys, after which
        // core assigns the map built apart and destroys the built one (for
        // a program's own map its code too), and the caller tests again
        // once take_entries returns (DESIGN 1562)
        void* (*stage)(size_t n, tracked_ptr<const void>& owner) = nullptr;
        size_t stage_stride = 0;
        void (*take)(void* container, void* staged, size_t n) = nullptr;
        EntryStatus (*take_entries)(void* map, void* ctx, KeyFn next, void* staged) = nullptr;
        // a sequence of std::byte held in one block (vector<byte>): its
        // bytes where they lie, and the sequence set to n bytes at once,
        // so that a format copies bytes in bulk, not an element at a time.
        // A string (sgcl::string, std::string): its characters where they
        // lie, count() of them, so that a format writes them without the
        // copy get_text makes (null for a text type)
        const std::byte* (*byte_data)(const void*) = nullptr;
        void (*assign_bytes)(void*, const uint8_t*, size_t) = nullptr;
        // record: the type's default view, its table of fields — made once
        // for the type, or for this object (into scratch) when the type is
        // described object by object; nullptr: the type has no default
        // view (no describe), and only a view a call gives reaches it
        const MapperTable* (*default_view)(void* object, field_list* scratch) = nullptr;
        // record: described object by object (no default constructor, or
        // virtual functions), so default_view fills a scratch list; a type
        // of a table made once needs none (scratch may be null)
        bool per_object = false;
        // a sequence, a set, a map, a fixed array: a container of the
        // library or of std, whose iteration, count and element access run
        // no code of the program; false for a program's own container (any
        // range with a value_type), whose begin(), size() and iterator are
        // its code (RULES pitfall 35), and for a sgcl::range, whose iterators
        // are whoever's made it. In the padding after per_object: no
        // offset moved (DESIGN 1511)
        bool own_iteration = false;
        // record: the type's name as a program writes it ("geo::point"),
        // and its text through a conversion operator to a string, when it
        // has one (its value form in the places of a text)
        const char* type = "";
        string (*convert_text)(const void*) = nullptr;
        // variant: the alternative held and its operations, an
        // alternative made (default) and given
        size_t alternatives = 0;
        size_t (*index)(const void*) = nullptr;
        const void* (*alternative)(const void*, const ValueOps** ops) = nullptr;
        void* (*emplace_alternative)(void*, size_t i, const ValueOps** ops) = nullptr;
        // json, custom_json: the value as a json, and set from one
        // (false: from_json refused it)
        encoding::json (*to_json)(const void*) = nullptr;
        bool (*from_json)(void*, const encoding::json&) = nullptr;
        // the default value of the type put in place (a JSON null read
        // into a field that is not optional); null for a type without one
        void (*clear)(void*) = nullptr;
        // the type itself: what same_ops compares across a shared library
        const std::type_info* type_id = nullptr;
        // DESIGN 1511, at the end (RULES 4 "Freeze"). A sequence, a set, a
        // map: how a walk keeps an element across the program's code
        ElementHold element_hold = ElementHold::calls;
        // ElementPlace::words: the count and the first element's address
        // are words of the container object at count_at and data_at;
        // inline_n: the elements are the object (a fixed array). Element i
        // lies at data + i * stride (contiguous_place)
        ElementPlace contiguous = ElementPlace::none;
        int8_t count_at = 0;
        int8_t data_at = 0;
        uint32_t stride = 0;
        // node: every element (a map: every entry, its key's and its
        // value's places) with the word of its node, inside one iteration
        // that runs no code of the program: fn stores what it keeps and
        // returns (false stops)
        bool (*for_each_held)(const void*, void* ctx, HeldFn fn) = nullptr;
        bool (*for_each_held_entry)(const void*, void* ctx, HeldEntryFn fn) = nullptr;
        // node: whether the element of a node held is alive and linked;
        // false once an erase destroyed it (a concurrent container: marked
        // it erased). Never true for a destroyed element
        bool (*held_in)(const void* container, const void* node) = nullptr;
        // version: the words that hold every element of the container's
        // version as it is now, unchanged (VersionWords of room); how many
        size_t (*hold_version)(const void*, tracked_ptr<const void>* words) = nullptr;
        // a sequence in place: one staged element (stage) moved to its end,
        // so that a reader by frames adds element i whole before element
        // i + 1 starts and never reads into the container
        void (*append)(void* container, void* staged) = nullptr;
        // map: every entry in the order asked for (EntryOrder), to fn; a
        // key order of a program's map with neither find nor entries that
        // can be copied throws logic_error before any entry is given
        bool (*for_each_entry_in)(const void*, void* ctx, EntryFn fn, EntryOrder order) = nullptr;
        // DESIGN 1562, at the end. map: for_each_entry_in with a walk's test
        // (check, given check_ctx; null: none), called after every call of
        // the program's code the walk makes — a key's text that is not a
        // string's, an integer's or a boolean's, a find that runs the
        // program's code (a program's map's, or under a key's or an order's
        // of the program's), a program's map's size(), begin() and end(), a
        // key its key order makes or copies and a value it copies (DESIGN
        // 1650), every fn — and before it touches the map, an entry or a copy
        // again; false ends the walk (it answers false). No test follows an
        // operation of an iterator or of a sentinel (a dereference, a step, a
        // comparison, its destructor), whosever it is: one that destroys its
        // own container is the program's defect, as in std (DESIGN 1651). With
        // EntryOrder::unsorted a node map's nodes are held for the call
        // (an entry the program's code erased passed over, one it added not
        // given), the test after each key's text before its node is asked
        // again; unsorted_plain keeps the map's own iteration. fn is given
        // the node of the entry where the form holds one (a node map's own
        // order with a test, its key order's held forms with a test or none:
        // DESIGN 1568), null elsewhere (OpenEntryFn)
        bool (*for_each_entry_checked)(const void*, void* ctx, OpenEntryFn fn, EntryOrder order, CheckFn check, void* check_ctx) = nullptr;
        // a sequence of std::byte of the program's own in one block (its
        // resize, data() and size() its code; null for the library's and
        // std's): set to n bytes, the test after each of the program's
        // three calls and before the copy; false: the test said so, or the
        // type's resize left fewer than n (nothing written)
        bool (*assign_bytes_checked)(void*, const uint8_t*, size_t, void* ctx, CheckFn check) = nullptr;
        // the same type's bytes where they lie and their count (n): one
        // call of the program's, as_span(), for a type of family::bytes,
        // otherwise data() and then size(), the test after each; null: the
        // test said so. What lies where the bytes are is read before the
        // program's code runs again, so a size() that moves the block is
        // not seen (the type's own broken contract)
        const std::byte* (*byte_data_checked)(const void*, size_t* n, void* ctx, CheckFn check) = nullptr;
        // DESIGN 1563, at the end. A sequence, a set: for_each with a walk's
        // test (null: none) after every fn and before the container or an
        // element is touched again; a node container of the library holds
        // its nodes for the call (an element the program's code erased
        // passed over, one it added not given), a random-access one of the
        // library or of std goes by index with its count read again before
        // each element, an immutable one holds its version; a concurrent
        // one, std's other containers and a program's own range go on their
        // own iteration, the test after each fn alone; null for a fixed
        // array, whose elements stay where they lie. fn is given the node of
        // the element in the held form of a node container (DESIGN 1568),
        // null in every other and with no test (OpenElementFn)
        bool (*for_each_checked)(const void*, void* ctx, OpenElementFn fn, CheckFn check, void* check_ctx) = nullptr;
        // a sequence or set of the program's own (its clear, push_back,
        // insert, push_front returning a new container or constructor from
        // two iterators its code; null for the library's and std's): take
        // with the test after each of those calls, in place after its clear
        // where an add changes the container itself, else in a container
        // built apart, tested after its construction and after each add,
        // then assigned and destroyed before the last test, so true means
        // the test held after the last of the program's code; false: the test said so,
        // the container as the program's code left it, the elements not yet
        // added left staged
        bool (*take_checked)(void* container, void* staged, size_t n, void* ctx, CheckFn check) = nullptr;
        // DESIGN 1624, round 2, at the end. A sequence or a set whose
        // iterator gives its elements by value (its reference type is no
        // reference): the address an iteration hands out is a temporary's,
        // gone when its step ends, so a walk that keeps an element's place
        // past its step keeps the copies copy_elements makes instead
        bool elements_by_value = false;
        // such a range's elements copied by their copy constructor, in its
        // own order, into a managed block owner holds: first the first copy,
        // n the copies (stage_stride bytes apart); begin(), end(), each
        // step of the iterator and each copy are the program's code, the
        // test after begin(), after end() and after each copy; false: the
        // test said so, nothing given. Null where the elements cannot be
        // copied, and for every range whose iterator gives references
        bool (*copy_elements)(const void* range, tracked_ptr<const void>& owner, const void*& first, size_t& n, CheckFn check, void* check_ctx) = nullptr;
    };

    // The place of element i of a container whose table gives the place
    // inline (ElementPlace::words, inline_n), found from the table alone
    // with no call; null when i is past the count. What a walk reads again
    // after the program's code ran while one of its elements was open: a
    // changed count or data address says the container was changed
    SGCL_INLINE_HOT const void* contiguous_place(const void* c, size_t i, const ValueOps* ops) noexcept {
        const char* o = static_cast<const char*>(c);
        if (ops->contiguous == ElementPlace::words) {
            size_t n;
            const char* d;
            std::memcpy(&n, o + ops->count_at, sizeof n);
            std::memcpy(&d, o + ops->data_at, sizeof d);
            return i < n ? d + i * ops->stride : nullptr;
        }
        return i < ops->fixed_count ? o + i * ops->stride : nullptr;
    }

    // The data address and the count of such a container, as a walk notes
    // them when it opens an element (ElementPlace::words; a fixed array's
    // are its own address and N)
    struct ContiguousState {
        // rules-lint: ok P2: an address a walk compares with the container's own at its next reading, never followed
        const void* data = nullptr;
        size_t count = 0;

        SGCL_INLINE_HOT friend bool operator==(const ContiguousState& a, const ContiguousState& b) noexcept {
            return a.data == b.data && a.count == b.count;
        }
    };

    SGCL_INLINE_HOT ContiguousState contiguous_state(const void* c, const ValueOps* ops) noexcept {
        const char* o = static_cast<const char*>(c);
        if (ops->contiguous == ElementPlace::words) {
            ContiguousState s;
            std::memcpy(&s.count, o + ops->count_at, sizeof s.count);
            std::memcpy(&s.data, o + ops->data_at, sizeof s.data);
            return s;
        }
        return ContiguousState{c, ops->fixed_count};
    }

    // Whether two tables of operations are of one type. One table per type
    // in a program; a shared library has its own of a type the program
    // instantiates too (a template's static, hidden in each image: DESIGN
    // 589), so in such a build two tables of different addresses are
    // compared by the type's identity (same_type: the names)
    SGCL_INLINE_HOT bool same_ops(const ValueOps* a, const ValueOps* b) noexcept {
#if defined(SGCL_SAME_TYPE_BY_NAME)
        return a == b || (a && b && same_type(*a->type_id, *b->type_id));
#else
        return a == b;
#endif
    }

    template<class T>
    const ValueOps* value_ops() noexcept;

    template<class T>
    struct OpsTable;

    // Whether a class has a pointer to a virtual table: virtual functions,
    // or a virtual base (a class std::is_polymorphic does not count). In
    // the Itanium ABI a class deriving from it with a virtual function of
    // its own adds no word when it has one; in Microsoft's a virtual base
    // is a word of its own, so there any class that is not standard-layout
    // counts (one with a virtual base never is)
    template<class T, bool = std::is_class_v<T> && !std::is_final_v<T>>
    struct HasVtablePointer : std::bool_constant<std::is_polymorphic_v<T>> {};

    template<class T>
    struct HasVtablePointer<T, true> {
        struct Probe : T {
            virtual void sgcl_vtable_probe();
        };
#if defined(_MSC_VER)
        static constexpr bool value = std::is_polymorphic_v<T> || !std::is_standard_layout_v<T>;
#else
        static constexpr bool value = sizeof(Probe) == sizeof(T);
#endif
    };

    // Whether the members of every T sit where a complete T holds them, so
    // that their places are offsets fixed for the type: not for a class
    // with virtual functions (its describe may be a derived type's), nor
    // for one with a virtual base that is not final (inside a derived
    // object the base sits elsewhere); a final one's objects are complete
    template<class T>
    inline constexpr bool MembersAtFixedOffsets = !std::is_polymorphic_v<T> && (std::is_final_v<T> || !HasVtablePointer<T>::value);

    // The options of an entry (field's methods, field_options' members),
    // and what a view's entry can do
    enum FieldFlag : uint16_t {
        Required = 1,       // missing when read: missing_field
        OmitEmpty = 2,      // not written when empty
        AsString = 4,       // a number or a boolean written as a string ("12") and read so
        Attribute = 8,      // XML: an attribute of the element
        Text = 16,          // XML: the text of the element
        Zigzag = 32,        // protobuf: sint32, sint64
        Fixed = 64,         // protobuf: fixed32, fixed64, sfixed32, sfixed64
        Unpacked = 128,     // protobuf: a repeated number written one field each, not packed
        GetsThrough = 256,  // read through the entry's getter, not in place
        SetsThrough = 512,  // written through the entry's setter, not in place
        NoGet = 1024,       // no getter: writers pass the entry over (a mapper's write-only entry)
        NoSet = 2048,       // no setter: readers pass the key over (a view's entry, inherited)
        Viewed = 4096       // the entry's values go through a view of their own (its accessor's)
    };

    // protobuf: the encodings of a map's key and value (a map's entry is
    // a message of its own: its key's and its value's types are not the
    // map field's)
    enum MapFlag : uint8_t {
        KeyZigzag = 1,      // the key a sint32 or a sint64
        KeyFixed = 2,       // the key a fixed32, fixed64, sfixed32 or sfixed64
        ValueZigzag = 4,    // the value a sint32 or a sint64
        ValueFixed = 8      // the value a fixed32, fixed64, sfixed32 or sfixed64
    };

    // What a field's value must be (min, max, length, pattern, one_of):
    // checked when a format reads it (JSON) and by validate()
    struct FieldConstraint {
        bool has_min = false;
        bool has_max = false;
        double min = 0;
        double max = 0;
        size_t min_length = 0;
        size_t max_length = SIZE_MAX;
        const char* pattern = nullptr;
        // one_of()'s values: in the table's names
        uint32_t one_of_from = 0;
        uint32_t one_of_count = 0;
    };

    // One entry of a table: a field as describe() gave it, or an entry of
    // a view. Plain data, the same for every object of the type: the value
    // is at object + offset, unless the flags say a getter or a setter
    // stands for it (its accessor)
    struct MapperEntry {
        std::string_view name;
        ptrdiff_t offset = 0;
        const ValueOps* ops = nullptr;
        uint16_t flags = 0;
        uint8_t map_flags = 0;   // protobuf: a map's key's and value's encodings (MapFlag)
        // an enum's names (names()), or a variant's alternatives'
        // (tagged()): indexes into the table's names
        uint32_t names_from = 0;
        uint32_t names_count = 0;
        const char* tag = nullptr;         // a variant's key of the tag
        // protobuf and the numbered formats: the field's number (0:
        // none), and a variant's alternatives' (oneof()): indexes into
        // the table's numbers
        uint32_t number = 0;
        uint32_t numbers_from = 0;
        uint32_t numbers_count = 0;
        // the constraints: 1 + their index in the table's, 0 for none
        uint32_t constraint = 0;
        // the getter, the setter and the view of the entry: 1 + its index
        // in the table's accessors, 0 for none
        uint32_t accessor = 0;

        SGCL_INLINE_HOT void* at(void* object) const noexcept {
            return static_cast<char*>(object) + offset;
        }

        SGCL_INLINE_HOT const void* at(const void* object) const noexcept {
            return static_cast<const char*>(object) + offset;
        }
    };

    static_assert(std::is_trivially_copyable_v<MapperEntry>);

    // A getter hands the value it makes to emit (a local of the getter's
    // type, with its operations); a setter has the value made by fill (a
    // local of the setter's type, default first) and then given to the
    // setter. A setter's result: 0 set, 1 fill failed (the format's own
    // error), 2 refused by the setter (its message in *message)
    using EmitFn = bool (*)(void* ctx, const void* value, const ValueOps* ops);
    using FillFn = bool (*)(void* ctx, void* value, const ValueOps* ops);
    using GetFn = bool (*)(const void* fn, const void* object, void* ctx, EmitFn emit);
    using SetFn = int (*)(const void* fn, void* object, void* ctx, FillFn fill, std::string* message);

    // What a walk by frames needs of a getter and a setter, whose values a
    // callback cannot hold past its return (the graph tools): the place of
    // a member a function stands for (a getter or a setter of a member,
    // where the place is no offset), the getter's value copied into a
    // managed object, a value of the setter's type made managed and given
    // to the setter later (moved)
    using PlaceFn = const void* (*)(const void* fn, const void* object);
    using HoldFn = tracked_ptr<const void> (*)(const void* fn, const void* object);
    using MakeFn = tracked_ptr<void> (*)();
    using SetFromFn = int (*)(const void* fn, void* object, void* value, std::string* message);

    enum SetResult : int {
        SetDone = 0,
        SetFailed = 1,
        SetRefused = 2
    };

    // What an entry of a view has beside its place: the getter and the
    // setter (their functions and their closures), and a view for its
    // values (of view_of: the record type it reaches through optionals,
    // pointers and containers)
    struct MapperAccessor {
        GetFn get = nullptr;
        const void* get_fn = nullptr;
        SetFn set = nullptr;
        const void* set_fn = nullptr;
        const ValueOps* value_ops = nullptr;       // the type the getter gives and the setter takes
        const MapperTable* view = nullptr;
        const ValueOps* view_of = nullptr;
        // the same for the walks by frames: one of get_place and hold for
        // a getter, one of set_place and make with set_from for a setter
        PlaceFn get_place = nullptr;
        HoldFn hold = nullptr;
        PlaceFn set_place = nullptr;
        MakeFn make = nullptr;
        SetFromFn set_from = nullptr;
    };

    // The names of a table found without a walk: open addressing over the
    // hashes of the names, made once with the table
    struct NameIndex {
        const uint32_t* slots = nullptr;          // 1 + an entry's index, 0 free
        uint32_t mask = 0;

        static SGCL_INLINE_HOT uint64_t hash(std::string_view k) noexcept {
            uint64_t h = 0xcbf29ce484222325ull ^ k.size();
            for (unsigned char c : k) {
                h = (h ^ c) * 0x100000001b3ull;
            }
            return h ^ (h >> 29);
        }
    };

    inline constexpr ptrdiff_t NoUnknown = PTRDIFF_MIN;

    // The fields of a type for a format: the entries in their order, the
    // side tables they index into, and the way to the type's unknown
    // fields (keep_unknown)
    struct MapperTable {
        const MapperEntry* entries = nullptr;
        uint32_t count = 0;
        const char* const* names = nullptr;
        const uint32_t* numbers = nullptr;
        const FieldConstraint* constraints = nullptr;
        const MapperAccessor* accessors = nullptr;
        ptrdiff_t unknown = NoUnknown;
        const ValueOps* record = nullptr;           // the type the table is of
        const MapperAccessor* value_form = nullptr;   // the unnamed entry, or nullptr
        NameIndex index;                            // slots null: walk the entries
        bool view = false;                          // a view's table, not the type's default
        bool representations = false;               // named entries of a scalar type: alternative forms of one value
        // a walk through this table runs no code of the program for the
        // table's own entries: not made per object, no getter, setter or
        // value form, every entry's type without the program's code
        // (ValueOps::calls_program); a record an entry reaches answers by
        // the table the walk reads it by. In the padding after
        // representations (DESIGN 1511; table_plain)
        bool plain = false;

        SGCL_INLINE_HOT const MapperEntry* begin() const noexcept {
            return entries;
        }

        SGCL_INLINE_HOT const MapperEntry* end() const noexcept {
            return entries + count;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return count;
        }

        SGCL_INLINE_HOT const MapperEntry& operator[](size_t i) const noexcept {
            return entries[i];
        }

        SGCL_INLINE_HOT const MapperAccessor* accessor(const MapperEntry& e) const noexcept {
            return e.accessor ? &accessors[e.accessor - 1] : nullptr;
        }

        // The entry of a name, or count: through the index, or a walk of
        // the entries of a short table
        uint32_t find(std::string_view k) const noexcept {
            if (index.slots) {
                for (uint64_t i = NameIndex::hash(k);; ++i) {
                    uint32_t s = index.slots[i & index.mask];
                    if (!s) {
                        return count;
                    }
                    if (entries[s - 1].name == k) {
                        return s - 1;
                    }
                }
            }
            for (uint32_t f = 0; f < count; ++f) {
                if (entries[f].name == k) {
                    return f;
                }
            }
            return count;
        }

        // The entry of a name looked for from `from` on first, where the
        // next key of an object written in the order of the fields is
        SGCL_INLINE_HOT uint32_t find_from(uint32_t from, std::string_view k) const noexcept {
            if (from < count && entries[from].name == k) {
                return from;
            }
            return find(k);
        }

        // The values of one_of
        SGCL_INLINE_HOT std::span<const char* const> one_of(const FieldConstraint& c) const noexcept {
            return c.one_of_count ? std::span<const char* const>(names + c.one_of_from, c.one_of_count) : std::span<const char* const>();
        }
    };

    // MapperTable::plain of a table whose entries, accessors, value form
    // and record are set: what the tables' builders store once (a default
    // view, a view of mapper.cpp; a table made per object is never plain)
    SGCL_API bool table_plain(const MapperTable& t) noexcept;

    // The side tables of a field_list (entries, names, numbers,
    // constraints): a few in the list itself, more on the heap. A type
    // described object by object is described once for every value written
    // or read, and a vector allocated and freed its block every time. The
    // inline room is raw bytes: the defaults would be written N times over
    // for every list otherwise.
    template<class T, size_t N>
    class SmallList {
        static_assert(std::is_trivially_copyable_v<T>);

    public:
        SmallList() noexcept = default;
        SmallList(const SmallList&) = delete;
        SmallList& operator=(const SmallList&) = delete;

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _n;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return !_n;
        }

        SGCL_INLINE_HOT const T* data() const noexcept {
            return _p;
        }

        SGCL_INLINE_HOT const T* begin() const noexcept {
            return _p;
        }

        SGCL_INLINE_HOT const T* end() const noexcept {
            return _p + _n;
        }

        SGCL_INLINE_HOT const T& operator[](size_t i) const noexcept {
            return _p[i];
        }

        SGCL_INLINE_HOT T& operator[](size_t i) noexcept {
            return _p[i];
        }

        SGCL_INLINE_HOT T& emplace_back() noexcept {
            if (_n == _capacity) {
                _grow(_n + 1);
            }
            return *::new (static_cast<void*>(_p + _n++)) T{};
        }

        SGCL_INLINE_HOT void push_back(const T& v) noexcept {
            if (_n == _capacity) {
                _grow(_n + 1);
            }
            std::memcpy(static_cast<void*>(_p + _n), &v, sizeof(T));
            ++_n;
        }

        template<class It>
        SGCL_INLINE_HOT void append(It b, It e) noexcept {
            const size_t k = size_t(e - b);
            if (_n + k > _capacity) {
                _grow(_n + k);
            }
            for (; b != e; ++b) {
                ::new (static_cast<void*>(_p + _n++)) T(*b);
            }
        }

        SGCL_INLINE_HOT void pop_back() noexcept {
            --_n;
        }

        SGCL_INLINE_HOT void clear() noexcept {
            _n = 0;
        }

    private:
        void _grow(size_t need) noexcept {
            size_t c = _capacity * 2;
            while (c < need) {
                c *= 2;
            }
            auto more = std::make_unique_for_overwrite<std::byte[]>(c * sizeof(T));
            sgcl::detail::copy_bytes(more.get(), _p, _n * sizeof(T));
            _heap = std::move(more);
            _p = reinterpret_cast<T*>(_heap.get());
            _capacity = c;
        }

        alignas(T) std::byte _inline[N * sizeof(T)];
        // plain: grows with the fields, names, numbers or constraints a type
        // describes — the program's type, never the input — past the N
        // inline (a field_list is 2 128 B inline, measured: a type of 16
        // fields or fewer makes no block); a field_list kept in a managed
        // object (csv's CsvTypedColumns) keeps it to the sweep (DESIGN 873,
        // 879)
        std::unique_ptr<std::byte[]> _heap;
        T* _p = reinterpret_cast<T*>(_inline);
        size_t _n = 0;
        size_t _capacity = N;
    };

    // --- the name of a type ---

    // The name of a type as __PRETTY_FUNCTION__ (clang, gcc) or __FUNCSIG__
    // (MSVC) shows it inside raw_type_name
    template<class T>
    constexpr std::string_view raw_type_name() noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
        std::string_view f = __FUNCSIG__;
        size_t b = f.find("raw_type_name<") + 14;
        size_t e = f.rfind(">(void)");
#else
        std::string_view f = __PRETTY_FUNCTION__;
        size_t b = f.find("T = ") + 4;
        size_t e = f.find(';', b);
        if (e == std::string_view::npos) {
            e = f.rfind(']');
        }
#endif
        return f.substr(b, e - b);
    }

    // The name of a type, the same on every compiler: without the words
    // class, struct, enum and union (MSVC), the inline namespaces of the
    // standard library (libc++'s __1, libstdc++'s __cxx11), one space after
    // a comma and none before a '>', and an anonymous namespace written as
    // clang writes it
    template<class T>
    struct TypeName {
        static constexpr std::string_view raw = raw_type_name<T>();
        static constexpr size_t Room = raw.size() * 2 + 32;

        static constexpr std::array<char, Room> make() noexcept {
            std::array<char, Room> out{};
            size_t n = 0;
            auto put = [&](std::string_view s) {
                for (char c : s) {
                    if (n + 1 < Room) {
                        out[n++] = c;
                    }
                }
            };
            for (size_t i = 0; i < raw.size();) {
                std::string_view r = raw.substr(i);
                const bool word_start = i == 0 || raw[i - 1] == '<' || raw[i - 1] == ',' || raw[i - 1] == ' ' || raw[i - 1] == '(';
                if (word_start && (r.starts_with("class ") || r.starts_with("struct ") || r.starts_with("union "))) {
                    i += r.find(' ') + 1;
                } else if (word_start && r.starts_with("enum ")) {
                    i += 5;
                } else if (r.starts_with("__1::")) {
                    i += 5;
                } else if (r.starts_with("__cxx11::")) {
                    i += 9;
                } else if (r.starts_with("`anonymous namespace'")) {
                    put("(anonymous namespace)");
                    i += 21;
                } else if (r.starts_with("{anonymous}")) {
                    put("(anonymous namespace)");
                    i += 11;
                } else if (r[0] == ',') {
                    put(", ");
                    ++i;
                    while (i < raw.size() && raw[i] == ' ') {
                        ++i;
                    }
                } else if (r[0] == ' ' && r.size() > 1 && r[1] == '>') {
                    ++i;
                } else {
                    put(r.substr(0, 1));
                    ++i;
                }
            }
            return out;
        }

        static constexpr std::array<char, Room> value = make();
    };

    template<class T>
    SGCL_INLINE_HOT constexpr const char* type_name_of() noexcept {
        return TypeName<T>::value.data();
    }

    // --- what a type is ---

    template<class T>
    concept HasDescribe = requires(T& t, field_list& f) { t.describe(f); };

    template<class T>
    concept HasFreeDescribe = requires(T& t, field_list& f) { describe(f, t); };

    template<class T>
    concept HasText = requires(const T& t, const string& s) {
        { t.to_text() } -> std::convertible_to<string>;
        { T::from_text(s) } -> std::convertible_to<optional<T>>;
    };

    template<class T>
    concept HasJson = requires(const T& t, const encoding::json& j) {
        t.to_json();
        T::from_json(j);
    };

    template<class T, template<class...> class Of>
    inline constexpr bool IsSpecialization = false;

    template<template<class...> class Of, class... A>
    inline constexpr bool IsSpecialization<Of<A...>, Of> = true;

    template<class T>
    inline constexpr bool IsOptional = false;

    template<class T>
    inline constexpr bool IsOptional<std::optional<T>> = true;

    template<class T>
    inline constexpr bool IsPointer = false;

    template<class T>
    inline constexpr bool IsPointer<tracked_ptr<T>> = true;

    template<class T>
    inline constexpr bool IsVariant = false;

    template<class... A>
    inline constexpr bool IsVariant<sgcl::variant<A...>> = true;

    template<class... A>
    inline constexpr bool IsVariant<std::variant<A...>> = true;

    template<class T>
    inline constexpr bool IsFixed = false;

    template<class T, size_t N>
    inline constexpr bool IsFixed<std::array<T, N>> = true;

    template<class T, size_t N>
    inline constexpr bool IsFixed<sgcl::array<T, N>> = true;

    template<class T, size_t N>
    inline constexpr bool IsFixed<T[N]> = true;

    template<class T>
    struct FixedOf;

    template<class T, size_t N>
    struct FixedOf<std::array<T, N>> {
        using element = T;
        static constexpr size_t count = N;
    };

    template<class T, size_t N>
    struct FixedOf<sgcl::array<T, N>> {
        using element = T;
        static constexpr size_t count = N;
    };

    template<class T, size_t N>
    struct FixedOf<T[N]> {
        using element = T;
        static constexpr size_t count = N;
    };

    template<class T>
    inline constexpr bool IsTuple = false;

    template<class A, class B>
    inline constexpr bool IsTuple<std::pair<A, B>> = true;

    template<class... A>
    inline constexpr bool IsTuple<std::tuple<A...>> = true;

    // The member types a kind asks, each asked here, in a class that can
    // name no protected or private member of another: a public one is seen,
    // a protected one (the hash table's mapped_type, void for a set) never,
    // wherever the kind is first asked. Asked in the concept itself, the
    // answer was the first place's, kept for every later question: under
    // Apple clang 21 the requires-expression asked first in mapper.h's
    // InnerOf (a partial specialization's constraint) or inside a class
    // derived from the container saw the protected name, and a set was
    // taken for a map (DESIGN 1617)
    template<class T>
    struct KindMembers {
        static constexpr bool key = requires { typename T::key_type; };
        static constexpr bool mapped = requires { typename T::mapped_type; };
        static constexpr bool element = requires { typename T::value_type; };
    };

    // A map: key_type and mapped_type; a set: key_type alone, and a range
    template<class T>
    concept IsMap = KindMembers<T>::key && KindMembers<T>::mapped && std::ranges::range<T>;

    template<class T>
    concept IsSet = KindMembers<T>::key && !IsMap<T> && std::ranges::range<T>;

    template<class T>
    concept IsSequence = std::ranges::range<T> && KindMembers<T>::element && !IsMap<T> && !IsSet<T>
        && !std::is_same_v<T, string> && !std::is_same_v<T, std::string> && !IsFixed<T>;

    template<class T>
    inline constexpr bool IsHashed = requires { typename T::hasher; };

    template<class K, class V, class H, class E>
    inline constexpr bool IsHashed<sgcl::map<K, V, H, E>> = true;

    template<class K, class H, class E>
    inline constexpr bool IsHashed<sgcl::set<K, H, E>> = true;

    // in the order of their insertion, which is an order
    template<class K, class V, class H, class E>
    inline constexpr bool IsHashed<sgcl::ordered_map<K, V, H, E>> = false;

    template<class K, class H, class E>
    inline constexpr bool IsHashed<sgcl::ordered_set<K, H, E>> = false;

    // IsCharacter: slice.h

    // A container of std is taken only for values that hold no tracked
    // pointer (its memory is not the collector's): numbers, enums,
    // std::string, and std's own containers of them
    template<class T>
    struct IsPlain : std::bool_constant<std::is_arithmetic_v<T> || std::is_enum_v<T>> {};

    template<>
    struct IsPlain<std::string> : std::true_type {};

    template<class T>
    struct IsPlain<std::optional<T>> : IsPlain<T> {};

    template<class A, class B>
    struct IsPlain<std::pair<A, B>> : std::bool_constant<IsPlain<A>::value && IsPlain<B>::value> {};

    template<class... A>
    struct IsPlain<std::tuple<A...>> : std::bool_constant<(IsPlain<A>::value && ...)> {};

    template<class T, size_t N>
    struct IsPlain<std::array<T, N>> : IsPlain<T> {};

    template<class T, class A>
    struct IsPlain<std::vector<T, A>> : IsPlain<T> {};

    // A container of std (vector, deque, list, map, set, their unordered
    // and multi kinds...): one of namespace std, told by its name, so that
    // none of their headers is parsed here
    template<class T>
    inline constexpr bool IsStdContainer = std::string_view(TypeName<T>::value.data()).starts_with("std::");

    // A container of the library or of std, iterated by their own code
    // (ValueOps::own_iteration, but a range: OwnIteration): told by its
    // namespace, as IsStdContainer
    template<class T>
    inline constexpr bool IsOwnContainer = IsStdContainer<T> || std::string_view(TypeName<T>::value.data()).starts_with("sgcl::");

    // Whether a sequence's or a set's own iteration runs no code of the
    // program: a container of the library's or std's, but the library's
    // range, whose begin() and end() give iterators it was made from, the
    // program's where the program made them (DESIGN 1653); walked as a
    // range of the program's own
    template<class T>
    inline constexpr bool OwnIteration = IsOwnContainer<T> && !IsSpecialization<T, range>;

    // A hash, an equality or an order of the library's or std's default
    // over the key K (their transparent void forms too), or an allocator
    template<class K, class A>
    inline constexpr bool DefaultKeyOp = std::is_same_v<A, std::hash<K>> || std::is_same_v<A, std::equal_to<K>> || std::is_same_v<A, std::equal_to<void>> // lint-std-hash: ok the type is compared, nothing is hashed
        || std::is_same_v<A, sgcl::less<K>> || std::is_same_v<A, sgcl::less<void>> || std::is_same_v<A, std::less<K>> || std::is_same_v<A, std::less<void>>
        || IsSpecialization<A, std::allocator>;

    // A set or a map whose every insert and lookup runs no code of the
    // program (ValueOps::calls_program): its key a string, an integer or a
    // boolean, and every template argument after the key (a map's after its
    // value) a default of DefaultKeyOp. A hasher, a key_equal or a
    // key_compare of the program's is its code, run at every insert; a
    // container whose template arguments are not types alone answers false
    template<class T>
    struct LibraryKeyOps : std::false_type {};

    template<template<class...> class C, class K, class... R>
    struct LibraryKeyOps<C<K, R...>> {
        template<class V, class... S>
        static constexpr bool after_value() noexcept {
            return (DefaultKeyOp<K, S> && ...);
        }

        static constexpr bool value = [] {
            using T = C<K, R...>;
            if constexpr (!KindMembers<T>::key) {
                return false;
            } else if constexpr (!std::is_same_v<typename T::key_type, K>
                                 || !(std::is_same_v<K, string> || std::is_same_v<K, std::string> || std::is_integral_v<K>)) {
                return false;
            } else if constexpr (KindMembers<T>::mapped) {
                if constexpr (sizeof...(R) == 0) {
                    return false;
                } else {
                    return after_value<R...>();
                }
            } else {
                return (DefaultKeyOp<K, R> && ...);
            }
        }();
    };

    // Whether reading a value of T runs code of the program, by its table
    // (ValueOps::calls_program); a type not made yet answers its own table
    template<class T>
    constexpr bool calls_program_of() noexcept {
        return OpsTable<std::remove_cv_t<T>>::value.calls_program;
    }

    // Whether reading a value of T runs code of the program, by its table
    // (ValueOps::read_calls_program; DESIGN 1568)
    template<class T>
    constexpr bool read_calls_program_of() noexcept {
        return OpsTable<std::remove_cv_t<T>>::value.read_calls_program;
    }

    // A container of std under an allocator of the program's, whose
    // pointers its iteration may step through (a set's or a map's elements
    // read otherwise run none of the program's code): such a container's
    // reading is the program's code
    template<class T>
    concept ProgramsAllocator = requires { typename T::allocator_type; } && !IsSpecialization<typename T::allocator_type, std::allocator>;

    // A sequence, a set or a map core may walk more than once: its count
    // (a sequence of the library's range without a size of its own counts
    // by a walk), then its elements, each walk from the container's begin():
    // a writer's count pass and its writing, a tool's count of the objects
    // and its walk, a decision and the walk it decides. An input iterator
    // that is no forward one (a stream's, every copy sharing one position)
    // gives nothing the second time: cbor wrote an array's or a map's head
    // with nothing after it, debug_string an empty list. Such a container is
    // refused at compile time, one condition a kind (DESIGN 1571 the
    // sequence, 1587 a set and a map of the program's, 1568). The iterator
    // asked is the one the walks use, const T's (a type whose begin() const
    // is single-pass and begin() is not is refused, the reverse passes); a
    // type with no begin() const is no range the walks take and is left to
    // their own errors. What a test asks of each refusal both ways
    template<class T>
    concept MultiPassSequence = !IsSequence<T> || !std::ranges::range<const T> || std::forward_iterator<std::ranges::iterator_t<const T>>;

    template<class T>
    concept MultiPassSet = !IsSet<T> || !std::ranges::range<const T> || std::forward_iterator<std::ranges::iterator_t<const T>>;

    template<class T>
    concept MultiPassMap = !IsMap<T> || !std::ranges::range<const T> || std::forward_iterator<std::ranges::iterator_t<const T>>;

    template<class T>
    struct ElementsPlain : std::false_type {};

    template<class T>
    requires IsMap<T>
    struct ElementsPlain<T> : std::bool_constant<IsPlain<typename T::key_type>::value && IsPlain<typename T::mapped_type>::value> {};

    template<class T>
    requires (!IsMap<T>) && requires { typename T::value_type; }
    struct ElementsPlain<T> : IsPlain<typename T::value_type> {};

    // A conversion operator to a string, explicit or not (never to a
    // string_view or a const char*): a record's text in the places of a
    // text, its value form there
    template<class T>
    concept ConvertsToString = requires(const T& t) { t.operator sgcl::string(); };

    template<class T>
    concept ConvertsToStdString = requires(const T& t) { t.operator std::string(); };

    template<class T>
    SGCL_INLINE_HOT void describe_of(T& value, field_list& f) {
        if constexpr (HasDescribe<T>) {
            value.describe(f);
        } else {
            describe(f, value);
        }
    }

    // The text of a map's key and the key from its text
    template<class K>
    concept TextKey = std::is_same_v<K, string> || std::is_same_v<K, std::string> || (std::is_integral_v<K> && !IsCharacter<K>) || HasText<K>;

    template<class K>
    std::string key_text(const K& k) noexcept(std::is_same_v<K, string> || std::is_same_v<K, std::string> || std::is_integral_v<K>) {
        if constexpr (std::is_same_v<K, string>) {
            return std::string(k.as_string_view());
        } else if constexpr (std::is_same_v<K, std::string>) {
            return k;
        } else if constexpr (std::is_same_v<K, bool>) {
            return k ? "true" : "false";   // as proto3's JSON writes a bool key
        } else if constexpr (std::is_integral_v<K>) {
            char buf[24];
            auto r = std::to_chars(buf, buf + sizeof buf, k);
            return std::string(buf, r.ptr);
        } else {
            auto t = k.to_text();
            return std::string(t.as_string_view());
        }
    }

    template<class K>
    optional<K> key_of(std::string_view t) {
        if constexpr (std::is_same_v<K, string>) {
            return string(t);
        } else if constexpr (std::is_same_v<K, std::string>) {
            return std::string(t);
        } else if constexpr (std::is_same_v<K, bool>) {
            if (t == "true" || t == "false") {
                return t == "true";
            }
            return nullopt;
        } else if constexpr (std::is_integral_v<K>) {
            K v{};
            auto r = std::from_chars(t.data(), t.data() + t.size(), v);
            if (r.ec != std::errc() || r.ptr != t.data() + t.size() || t.empty() || t[0] == '+') {
                return nullopt;
            }
            return v;
        } else {
            auto k = K::from_text(string(t));
            if (!k) {
                return nullopt;
            }
            return std::move(*k);
        }
    }

    template<class T>
    constexpr const char* type_name() noexcept {
        if constexpr (std::is_same_v<T, bool>) {
            return "a boolean";
        } else if constexpr (std::is_integral_v<T> || std::is_enum_v<T>) {
            return "an integer";
        } else if constexpr (std::is_floating_point_v<T>) {
            return "a number";
        } else if constexpr (std::is_same_v<T, string> || std::is_same_v<T, std::string> || HasText<T>) {
            return "a string";
        } else {
            return "a value";
        }
    }

    // --- the tables ---

    // Whether a value of T compares with ==: of a std::variant, a
    // std::pair and a std::tuple, whose == is declared for every T and
    // fails inside the library when an element has none, each element's
    template<class T>
    struct HasEquality : std::bool_constant<requires(const T& v) { { v == v } -> std::convertible_to<bool>; }> {};

    template<class... A>
    struct HasEquality<std::variant<A...>> : std::bool_constant<(HasEquality<A>::value && ...)> {};

    template<class... A>
    struct HasEquality<std::tuple<A...>> : std::bool_constant<(HasEquality<A>::value && ...)> {};

    template<class A, class B>
    struct HasEquality<std::pair<A, B>> : std::bool_constant<HasEquality<A>::value && HasEquality<B>::value> {};

    template<class T>
    struct BasicOps {
        // Whether is_empty below cannot throw: a container's empty() or
        // a comparison with the default value are the type's own
        static constexpr bool nothrow_empty() noexcept {
            if constexpr (std::is_arithmetic_v<T> || std::is_enum_v<T> || std::is_same_v<T, string> || std::is_same_v<T, std::string>
                          || IsOptional<T> || IsPointer<T> || IsFixed<T>) {
                return true;
            } else if constexpr (requires(const T& v) { v.empty(); }) {
                return noexcept(std::declval<const T&>().empty());
            } else if constexpr (HasEquality<T>::value && requires(const T& v) { v == T{}; }) {
                return noexcept(bool(std::declval<const T&>() == T{}));
            } else {
                return true;
            }
        }

        static bool is_empty(const void* p) noexcept(nothrow_empty()) {
            const T& v = *static_cast<const T*>(p);
            if constexpr (std::is_arithmetic_v<T>) {
                return v == T{};
            } else if constexpr (std::is_enum_v<T>) {
                // by its underlying value: a program may give its enum an
                // == of its own, which may disagree or throw (DESIGN 1650)
                return static_cast<std::underlying_type_t<T>>(v) == 0;
            } else if constexpr (std::is_same_v<T, string> || std::is_same_v<T, std::string>) {
                return v.empty();
            } else if constexpr (IsOptional<T> || IsPointer<T>) {
                return !v;
            } else if constexpr (IsFixed<T>) {
                return FixedOf<T>::count == 0;
            } else if constexpr (requires { v.empty(); }) {
                return v.empty();
            } else if constexpr (HasEquality<T>::value && requires { v == T{}; }) {
                return bool(v == T{});
            } else {
                // nothing to compare with: never empty
                return false;
            }
        }

        static void clear(void* p) noexcept(std::is_nothrow_default_constructible_v<std::remove_all_extents_t<T>> && std::is_nothrow_move_assignable_v<std::remove_all_extents_t<T>>) {
            if constexpr (std::is_array_v<T>) {
                for (auto& e : *static_cast<T*>(p)) {
                    BasicOps<std::remove_extent_t<T>>::clear(&e);
                }
            } else {
                *static_cast<T*>(p) = T{};
            }
        }
    };

    // Whether a literal's value is an integer, of any size: its
    // significant digits end at or before the point
    SGCL_API bool literal_is_integral(std::string_view lit) noexcept;

    template<class T>
    struct ScalarOps {
        SGCL_INLINE_HOT static bool get_bool(const void* p) noexcept {
            return *static_cast<const T*>(p);
        }

        SGCL_INLINE_HOT static void set_bool(void* p, bool b) noexcept {
            *static_cast<T*>(p) = b;
        }

        SGCL_INLINE_HOT static int64_t get_int(const void* p) noexcept {
            if constexpr (std::is_enum_v<T>) {
                return int64_t(std::underlying_type_t<T>(*static_cast<const T*>(p)));
            } else {
                return int64_t(*static_cast<const T*>(p));
            }
        }

        SGCL_INLINE_HOT static uint64_t get_uint(const void* p) noexcept {
            if constexpr (std::is_enum_v<T>) {
                return uint64_t(std::underlying_type_t<T>(*static_cast<const T*>(p)));
            } else {
                return uint64_t(*static_cast<const T*>(p));
            }
        }

        using Integer = typename std::conditional_t<std::is_enum_v<T>, std::underlying_type<T>, std::type_identity<T>>::type;

        SGCL_INLINE_HOT static bool set_int(void* p, int64_t v) noexcept {
            if constexpr (std::is_signed_v<Integer>) {
                if (v < int64_t(std::numeric_limits<Integer>::min()) || v > int64_t(std::numeric_limits<Integer>::max())) {
                    return false;
                }
            } else {
                if (v < 0 || uint64_t(v) > uint64_t(std::numeric_limits<Integer>::max())) {
                    return false;
                }
            }
            *static_cast<T*>(p) = T(Integer(v));
            return true;
        }

        SGCL_INLINE_HOT static bool set_uint(void* p, uint64_t v) noexcept {
            if (v > uint64_t(std::numeric_limits<Integer>::max())) {
                return false;
            }
            *static_cast<T*>(p) = T(Integer(v));
            return true;
        }

        SGCL_INLINE_HOT static double get_double(const void* p) noexcept {
            return double(*static_cast<const T*>(p));
        }

        SGCL_INLINE_HOT static void set_double(void* p, double d) noexcept {
            *static_cast<T*>(p) = T(d);
        }

        // A number from its literal in JSON's grammar (the whole text,
        // checked): an integer exactly, a float or a double rounded once
        static int set_literal(void* p, std::string_view lit) noexcept {
            const char* q = lit.data();
            NumberState st = NumberState::start;
            bool plain = true;
            if (lit.empty() || scan_number(q, lit.data() + lit.size(), true, st, plain) != ScanStatus::done || q != lit.data() + lit.size()) {
                return 1;
            }
            if constexpr (std::is_floating_point_v<T>) {
                auto v = floating_of<T>(lit);
                if (!v) {
                    return 2;
                }
                *static_cast<T*>(p) = *v;
                return 0;
            } else {
                if (plain) {
                    // an integer's literal: its digits, at once
                    auto r = integer_of(lit);
                    if (r.fit == IntegerFit::int64) {
                        return set_int(p, r.i) ? 0 : 2;
                    }
                    if (r.fit == IntegerFit::uint64) {
                        return set_uint(p, r.u) ? 0 : 2;
                    }
                    return 2;
                }
                auto v = exact_integer<Integer>(lit);
                if (!v) {
                    // an integer too large for the type, or no integer at all
                    return literal_is_integral(lit) ? 2 : 1;
                }
                *static_cast<T*>(p) = T(*v);
                return 0;
            }
        }

        SGCL_INLINE_HOT static size_t number_text(const void* p, char* out) noexcept {
            if constexpr (std::is_floating_point_v<T>) {
                return detail::number_text(out, *static_cast<const T*>(p));
            } else {
                return integer_text(out, Integer(*static_cast<const T*>(p)));
            }
        }
    };

    template<class T>
    struct TextOps {
        SGCL_INLINE_HOT static string get_text(const void* p) {
            const T& v = *static_cast<const T*>(p);
            if constexpr (std::is_same_v<T, string>) {
                return v;
            } else if constexpr (std::is_same_v<T, std::string>) {
                return string(v);
            } else {
                return v.to_text();
            }
        }

        // A string's characters where they lie, and their count
        // (ValueOps::byte_data and count of a string)
        SGCL_INLINE_HOT static const std::byte* chars(const void* p) noexcept {
            return reinterpret_cast<const std::byte*>(static_cast<const T*>(p)->data());
        }

        SGCL_INLINE_HOT static size_t length(const void* p) noexcept {
            return static_cast<const T*>(p)->size();
        }

        static bool set_text(void* p, std::string_view t) {
            T& v = *static_cast<T*>(p);
            if constexpr (std::is_same_v<T, string>) {
                v = string(t);
                return true;
            } else if constexpr (std::is_same_v<T, std::string>) {
                v.assign(t);
                return true;
            } else {
                auto r = T::from_text(string(t));
                if (!r) {
                    return false;
                }
                v = std::move(*r);
                return true;
            }
        }
    };

    template<class T>
    struct OptionalOps {
        using U = typename T::value_type;

        SGCL_INLINE_HOT static bool has_value(const void* p) noexcept {
            return static_cast<const T*>(p)->has_value();
        }

        SGCL_INLINE_HOT static const void* value(const void* p) noexcept {
            return std::addressof(**static_cast<const T*>(p));
        }

        SGCL_INLINE_HOT static void* emplace(void* p) {
            return std::addressof(static_cast<T*>(p)->emplace());
        }

        SGCL_INLINE_HOT static void reset(void* p) noexcept {
            static_cast<T*>(p)->reset();
        }

        SGCL_INLINE_HOT static const ValueOps* inner() noexcept {
            return value_ops<U>();
        }
    };

    template<class T>
    struct PointerOps {
        using U = typename T::element_type;

        SGCL_INLINE_HOT static bool has_value(const void* p) noexcept {
            return bool(*static_cast<const T*>(p));
        }

        SGCL_INLINE_HOT static const void* value(const void* p) noexcept {
            return static_cast<const T*>(p)->get();
        }

        // a new object: a pointer read is never shared with another.
        // Value-initialized (U(), then moved in), as a member of the
        // enclosing object is: a field the input does not name keeps
        // this value, zero for a number, where make_tracked<U>() alone
        // would leave the bytes of the slot's last user
        static void* emplace(void* p) {
            auto& t = *static_cast<T*>(p);
            tracked_ptr<U> made;
            if constexpr(std::is_move_constructible_v<U>) {
                made = make_tracked<U>(U());
            } else {
                made = make_tracked<U>();
            }
            t = made;
            return made.get();
        }

        SGCL_INLINE_HOT static void reset(void* p) noexcept {
            *static_cast<T*>(p) = nullptr;
        }

        SGCL_INLINE_HOT static tracked_ptr<const void> pointer_of(const void* p) noexcept {
            return static_pointer_cast<const void>(*static_cast<const T*>(p));
        }

        SGCL_INLINE_HOT static void adopt(void* p, const tracked_ptr<const void>& object) noexcept {
            *static_cast<T*>(p) = static_pointer_cast<U>(const_pointer_cast<void>(object));
        }

        SGCL_INLINE_HOT static const ValueOps* inner() noexcept {
            return value_ops<std::remove_cv_t<U>>();
        }
    };

    // Adding an element to a sequence or a set: in place, or through the
    // new version an immutable container returns
    template<class C, class E>
    concept VoidPush = requires(C& c, E&& e) { { c.push_back(std::move(e)) } -> std::same_as<void>; };

    template<class C, class E>
    concept ValuePush = requires(const C& c, E&& e) { { c.push_back(std::move(e)) } -> std::same_as<C>; };

    template<class C, class E>
    concept ValueInsert = requires(const C& c, E&& e) { { c.insert(std::move(e)) } -> std::same_as<C>; };

    template<class C, class E>
    concept PlainInsert = !ValueInsert<C, E> && requires(C& c, E&& e) { c.insert(std::move(e)); };

    template<class C, class E>
    concept Addable = VoidPush<C, E> || ValuePush<C, E> || ValueInsert<C, E> || PlainInsert<C, E>;

    template<class C, class E>
    SGCL_INLINE_HOT void add_element(C& c, E&& e) {
        if constexpr (VoidPush<C, E>) {
            c.push_back(std::move(e));
        } else if constexpr (ValuePush<C, E>) {
            c = c.push_back(std::move(e));
        } else if constexpr (ValueInsert<C, E>) {
            c = c.insert(std::move(e));
        } else {
            c.insert(std::move(e));
        }
    }

    template<class C>
    concept VoidClear = requires(C& c) { { c.clear() } -> std::same_as<void>; };

    template<class T>
    struct RangeOps {
        using E = std::ranges::range_value_t<T>;

        SGCL_INLINE_HOT static size_t count(const void* p) noexcept(requires(const T& c) { { c.size() } noexcept; }) {
            const T& c = *static_cast<const T*>(p);
            if constexpr (requires { c.size(); }) {
                return size_t(c.size());
            } else {
                return size_t(std::ranges::distance(c));
            }
        }

        SGCL_INLINE_HOT static const void* element_of(const void* p, size_t i, const ValueOps** ops) noexcept {
            *ops = value_ops<E>();
            const T& c = *static_cast<const T*>(p);
            return std::addressof(*(std::ranges::begin(c) + std::ptrdiff_t(i)));
        }

        static const std::byte* byte_data(const void* p) noexcept {
            return reinterpret_cast<const std::byte*>(std::ranges::data(*static_cast<const T*>(p)));
        }

        static void assign_bytes(void* p, const uint8_t* d, size_t n) {
            T& c = *static_cast<T*>(p);
            c.resize(n);
            if (n) {
                sgcl::detail::copy_bytes(std::ranges::data(c), d, n);
            }
        }

        // ValueOps::assign_bytes_checked: a program's own block, its resize,
        // data() and size() each followed by the walk's test before the
        // container is touched again; a count below n after the resize
        // refused (false), never written past (DESIGN 1562)
        static bool assign_bytes_checked(void* p, const uint8_t* d, size_t n, void* ctx, CheckFn check) {
            T& c = *static_cast<T*>(p);
            c.resize(n);
            if (!check(ctx)) {
                return false;
            }
            if (n == 0) {
                return true;
            }
            auto* q = std::ranges::data(c);
            if (!check(ctx)) {
                return false;
            }
            const size_t m = size_t(std::ranges::size(c));
            if (!check(ctx) || m < n) {
                return false;
            }
            sgcl::detail::copy_bytes(q, d, n);
            return true;
        }

        // ValueOps::byte_data_checked: one call of the program's for a type
        // of family::bytes (as_span()), else its data() and then its size(),
        // the walk's test after each (DESIGN 1562, Q7: a data() that changes
        // the count is seen by the size() read after it)
        static const std::byte* byte_data_checked(const void* p, size_t* n, void* ctx, CheckFn check) {
            static constexpr std::byte None[1] = {};
            const T& c = *static_cast<const T*>(p);
            if constexpr (req::declares<T, family::bytes>) {
                const span<const std::byte> s = c.as_span();
                if (!check(ctx)) {
                    return nullptr;
                }
                *n = s.size();
                return s.data() ? s.data() : None;
            } else {
                const std::byte* q = reinterpret_cast<const std::byte*>(std::ranges::data(c));
                if (!check(ctx)) {
                    return nullptr;
                }
                const size_t k = size_t(std::ranges::size(c));
                if (!check(ctx)) {
                    return nullptr;
                }
                *n = k;
                return q ? q : None;
            }
        }

        // The container's own iteration with no test: a program's own range
        // runs its begin() and its end() here with nothing between them, so a
        // walk that may run the program's code gives such a range to
        // for_each_checked, which tests after each (DESIGN 1624)
        static bool for_each(const void* p, void* ctx, ElementFn fn) {
            for (auto& e : *static_cast<const T*>(p)) {
                if (!fn(ctx, std::addressof(e))) {
                    return false;
                }
            }
            return true;
        }

        // ValueOps::for_each_checked (DESIGN 1563): every element to fn,
        // the walk's test after each fn and before the container or an
        // element is touched again. A node container of the library: every
        // node held by a word inside one iteration that runs no code of the
        // program, then each element given in that order while held_in says
        // its node is linked (one the program's code erased passed over,
        // never read; one added not given); a contiguous or random-access
        // container of the library or of std: by index, the count read
        // again before each element (an element appended is given, a growth
        // that moved the buffer read where the elements are now); an
        // immutable container: its version held by a copy of its handle for
        // the call; a concurrent container on its own iteration, which holds
        // the node it stands on as it does against another thread's erase;
        // std's other containers and a program's own range on their own
        // iteration. fn is given the node core holds the element by in the
        // held form (DESIGN 1568), null in every other. With no test: the
        // container's own iteration, as for_each, no node given
        static bool for_each_checked(const void* p, void* ctx, OpenElementFn fn, CheckFn check, void* check_ctx) {
            if (!check) {
                for (auto& e : *static_cast<const T*>(p)) {
                    if (!fn(ctx, std::addressof(e), nullptr)) {
                        return false;
                    }
                }
                return true;
            }
            return _each_checked(*static_cast<const T*>(p), ctx, fn, WalkCheck{check, check_ctx});
        }

        SGCL_NOINLINE static bool _each_checked(const T& c, void* ctx, OpenElementFn fn, WalkCheck chk) {
            if constexpr (HeldAccess::version<T, tracked_ptr<const void>>) {
                const T held = c;   // the version, whatever the program's code assigns to c
                for (auto& e : held) {
                    if (!fn(ctx, std::addressof(e), nullptr) || !chk()) {
                        return false;
                    }
                }
                return true;
            } else if constexpr (HeldAccess::held<T> && !HeldAccess::concurrent<T>) {
                // the count of a library container; a forward_list keeps none,
                // and its own iteration, which runs no code of the program, counts
                size_t n = 0;
                if constexpr (requires { c.size(); }) {
                    n = size_t(c.size());
                } else {
                    n = size_t(std::ranges::distance(c));
                }
                if (n == 0) {
                    return true;
                }
                if (n <= 4) {
                    return _each_held_in_frame<4>(c, n, ctx, fn, chk);
                }
                if (n <= 16) {
                    return _each_held_in_frame<16>(c, n, ctx, fn, chk);
                }
                return _each_held_big(c, n, ctx, fn, chk);
            } else if constexpr (IsOwnContainer<T> && std::ranges::random_access_range<const T>) {
                for (size_t i = 0; i < size_t(c.size()); ++i) {
                    if (!fn(ctx, std::addressof(*(std::ranges::begin(c) + std::ptrdiff_t(i))), nullptr) || !chk()) {
                        return false;
                    }
                }
                return true;
            } else if constexpr (!IsOwnContainer<T>) {
                // a program's own range: its begin() and its end() are its
                // code, each followed by the test before the range or an
                // element is touched again, so that a begin() that moved or
                // destroyed the range is seen before its end() runs on it,
                // and both before any element (DESIGN 1624)
                auto it = std::ranges::begin(c);
                if (!chk()) {
                    return false;
                }
                const auto stop = std::ranges::end(c);
                if (!chk()) {
                    return false;
                }
                for (; it != stop; ++it) {
                    auto& e = *it;   // as the range-for binds it: an iterator that gives its element by value lends a temporary for the step
                    if (!fn(ctx, std::addressof(e), nullptr) || !chk()) {
                        return false;
                    }
                }
                return true;
            } else {
                // a concurrent container, std's other containers and the
                // library's other ranges: their own iteration, the test after
                // each element
                for (auto& e : c) {
                    if (!fn(ctx, std::addressof(e), nullptr) || !chk()) {
                        return false;
                    }
                }
                return true;
            }
        }

        template<size_t Cap>
        SGCL_NOINLINE static bool _each_held_in_frame(const T& c, size_t n, void* ctx, OpenElementFn fn, WalkCheck chk) {
            const void* es[Cap];
            tracked_ptr<const void> hs[Cap];
            return _each_held(c, n, es, hs, ctx, fn, chk);
        }

        SGCL_NOINLINE static bool _each_held_big(const T& c, size_t n, void* ctx, OpenElementFn fn, WalkCheck chk) {
            std::vector<const void*> es(n);
            vector<tracked_ptr<const void>> hs;
            hs.resize(n);
            return _each_held(c, n, es.data(), hs.data(), ctx, fn, chk);
        }

        // The held iteration over room for n elements (n the count of a
        // library container, which its iteration cannot pass): 8 B of plain
        // memory and a word an element, freed when the call returns; fn
        // given the node its word holds (DESIGN 1568)
        static bool _each_held(const T& c, size_t n, const void** es, tracked_ptr<const void>* hs, void* ctx, OpenElementFn fn, WalkCheck chk) {
            size_t k = 0;
            HeldAccess::for_each(c, [&](const void* e, const tracked_ptr<const void>& owner) {
                if (k == n) {
                    return false;   // never: the iteration runs no code of the program
                }
                hs[k] = owner;
                es[k] = e;
                ++k;
                return true;
            });
            for (size_t j = 0; j < k; ++j) {
                if (!HeldAccess::held_in(c, hs[j].get())) {
                    continue;   // erased meanwhile: never read
                }
                if (!fn(ctx, es[j], hs[j].get()) || !chk()) {
                    return false;
                }
            }
            return true;
        }

        // ValueOps::read_elements (DESIGN 1568, shape 1 of its sketch): the
        // elements read one at a time while more() says so, each into a
        // default element, and added as the container takes them, check
        // (null: none) after each call of the program's code that no more()
        // follows. In place (a clear and an add of no result: a vector, a
        // list, a set of the library, a program's own like them): cleared,
        // each element added; the next more() follows the clear and each
        // add. A container with a clear whose add returns a new container (a
        // program's own) is built apart, as take_checked builds it: its
        // default constructor and the test, each add into it (the new
        // container's assignment into the local and the temporary's
        // destructor) followed by more(), then the assignment into the
        // target and the built one's destructor in a block of their own and
        // the test. One with no clear is built apart with no test: more()
        // follows its constructor and each add, and after the assignment core
        // touches nothing. A sequence built front to back (an immutable
        // list's push_front builds it back to front, a dynamic_array has a
        // size once, a program's container takes its elements by its
        // constructor from two iterators) from the elements gathered first:
        // _gathered
        static bool read_elements(void* p, void* ctx, MoreFn more, ReadFn read, CheckFn check) {
            T& c = *static_cast<T*>(p);
            if constexpr (Addable<T, E>) {
                if constexpr (VoidClear<T> && (VoidPush<T, E> || (!ValuePush<T, E> && !ValueInsert<T, E>))) {
                    c.clear();
                    while (more(ctx)) {
                        E e{};
                        if (!read(ctx, std::addressof(e))) {
                            return false;
                        }
                        add_element(c, std::move(e));
                    }
                    return true;
                } else if constexpr (VoidClear<T>) {
                    if (!check) {
                        return _read_apart(c, ctx, more, read, NoCheck{});
                    }
                    return _read_apart(c, ctx, more, read, WalkCheck{check, ctx});
                } else {
                    T fresh{};
                    while (more(ctx)) {
                        E e{};
                        if (!read(ctx, std::addressof(e))) {
                            return false;
                        }
                        add_element(fresh, std::move(e));
                    }
                    c = std::move(fresh);
                    return true;
                }
            } else if constexpr (std::is_trivially_copyable_v<E> && !sgcl::detail::MayContainTracked<E>::value) {
                // Elements with nothing the collector has to see — the
                // numbers of a dynamic_array<int> — are gathered in
                // plain memory the thread lends (core/detail/lent.h):
                // in a vector of the library its growth was managed
                // garbage, in a fresh std::vector a malloc per call
                Lent<ScratchVector<E>> gathered;
                if (!check) {
                    return _gathered(c, *gathered, ctx, more, read, NoCheck{});
                }
                return _gathered(c, *gathered, ctx, more, read, WalkCheck{check, ctx});
            } else {
                vector<E> gathered;
                if (!check) {
                    return _gathered(c, gathered, ctx, more, read, NoCheck{});
                }
                return _gathered(c, gathered, ctx, more, read, WalkCheck{check, ctx});
            }
        }

        // A program's own container with a clear whose add returns a new
        // container, read into one built apart (DESIGN 1568, gap a2 of its
        // sketch): in place, core would assign the target right after the
        // program's add. With no test (NoCheck) the code is the same with
        // its tests compiled away; false leaves the target as the program's
        // code left it, the built one never assigned
        template<class C>
        static bool _read_apart(T& c, void* ctx, MoreFn more, ReadFn read, C chk) {
            {
                T fresh{};
                if (!chk()) {
                    return false;
                }
                while (more(ctx)) {
                    E e{};
                    if (!read(ctx, std::addressof(e))) {
                        return false;
                    }
                    add_element(fresh, std::move(e));
                }
                c = std::move(fresh);
            }
            return chk();
        }

        // n default elements in a managed block owner keeps (ValueOps::stage)
        // ValueOps::copy_elements (DESIGN 1624, round 2): a range whose
        // iterator gives values, copied whole into a block owner holds
        static bool copy_elements(const void* p, tracked_ptr<const void>& owner, const void*& first, size_t& n, CheckFn check, void* check_ctx) {
            const T& c = *static_cast<const T*>(p);
            const WalkCheck chk{check, check_ctx};
            tracked_ptr<vector<E>> block = make_tracked<vector<E>>();
            auto it = std::ranges::begin(c);
            if (!chk()) {
                return false;
            }
            const auto stop = std::ranges::end(c);
            if (!chk()) {
                return false;
            }
            for (; it != stop; ++it) {
                block->push_back(*it);
                if (!chk()) {
                    return false;
                }
            }
            first = block->data();
            n = block->size();
            owner = static_pointer_cast<const void>(block);
            return true;
        }

        static void* stage(size_t n, tracked_ptr<const void>& owner) {
            tracked_ptr<vector<E>> block = make_tracked<vector<E>>();
            block->resize(n);
            void* data = block->data();
            owner = static_pointer_cast<const void>(block);
            return data;
        }

        // The n staged elements moved in, the container emptied first
        // (ValueOps::take), as read_elements adds them
        static void take(void* p, void* staged, size_t n) {
            T& c = *static_cast<T*>(p);
            E* es = static_cast<E*>(staged);
            if constexpr (Addable<T, E>) {
                if constexpr (VoidClear<T>) {
                    c.clear();
                    for (size_t i = 0; i < n; ++i) {
                        add_element(c, std::move(es[i]));
                    }
                } else {
                    T fresh{};
                    for (size_t i = 0; i < n; ++i) {
                        add_element(fresh, std::move(es[i]));
                    }
                    c = std::move(fresh);
                }
            } else if constexpr (requires(const T& t, E&& e) { { t.push_front(std::move(e)) } -> std::same_as<T>; }) {
                T built{};
                for (size_t i = n; i-- > 0;) {
                    built = built.push_front(std::move(es[i]));
                }
                c = std::move(built);
            } else {
                c = T(std::make_move_iterator(es), std::make_move_iterator(es + n));
            }
        }

        // ValueOps::take_checked (DESIGN 1563): take of a program's own
        // container, the walk's test after each of the program's calls that
        // change it (its clear, each element added, the assignment of the
        // container built apart) and before the next touches it again: false
        // ends it (the elements not yet added stay staged)
        static bool take_checked(void* p, void* staged, size_t n, void* ctx, CheckFn check) {
            T& c = *static_cast<T*>(p);
            E* es = static_cast<E*>(staged);
            if constexpr (Addable<T, E>) {
                // in place only where an add changes the container itself
                // (a push_back or an insert returning nothing core uses): a
                // push_back or insert returning a new container would have
                // core assign the target right after the program's code, so
                // such a container is built apart even when it has clear
                if constexpr (VoidClear<T> && (VoidPush<T, E> || (!ValuePush<T, E> && !ValueInsert<T, E>))) {
                    c.clear();
                    if (!check(ctx)) {
                        return false;
                    }
                    for (size_t i = 0; i < n; ++i) {
                        add_element(c, std::move(es[i]));
                        if (!check(ctx)) {
                            return false;
                        }
                    }
                    return true;
                } else {
                    // built apart in a block of its own: the program's
                    // default constructor tested, each add tested (a new
                    // container's assignment into the local and the
                    // temporary's destructor before it), and the assignment
                    // and the built container's destructor before the last
                    // test
                    {
                        T fresh{};
                        if (!check(ctx)) {
                            return false;
                        }
                        for (size_t i = 0; i < n; ++i) {
                            add_element(fresh, std::move(es[i]));
                            if (!check(ctx)) {
                                return false;
                            }
                        }
                        c = std::move(fresh);
                    }
                    return check(ctx);
                }
            } else if constexpr (requires(const T& t, E&& e) { { t.push_front(std::move(e)) } -> std::same_as<T>; }) {
                // built apart from the last element to the first, in a block
                // of its own as above (each statement's push_front, the
                // assignment of the new container and the temporary's
                // destructor before its test): false leaves the container as
                // it was, es[0 .. i - 1] staged
                {
                    T built{};
                    if (!check(ctx)) {
                        return false;
                    }
                    for (size_t i = n; i-- > 0;) {
                        built = built.push_front(std::move(es[i]));
                        if (!check(ctx)) {
                            return false;
                        }
                    }
                    c = std::move(built);
                }
                return check(ctx);
            } else {
                // the program's constructor takes every element at once:
                // false leaves the container as it was
                {
                    T built(std::make_move_iterator(es), std::make_move_iterator(es + n));
                    if (!check(ctx)) {
                        return false;
                    }
                    c = std::move(built);
                }
                return check(ctx);
            }
        }

        // One staged element moved to the end of a sequence in place
        // (ValueOps::append): what read_elements adds once an element is
        // read, so that the container holds elements 0 .. i - 1 while
        // element i is read apart
        static void append(void* p, void* staged) {
            add_element(*static_cast<T*>(p), std::move(*static_cast<E*>(staged)));
        }

        // Every element with the word of its node (ValueOps::for_each_held)
        static bool for_each_held(const void* p, void* ctx, HeldFn fn) {
            return HeldAccess::for_each(*static_cast<const T*>(p), [&](const void* e, const tracked_ptr<const void>& owner) {
                return fn(ctx, e, owner);
            });
        }

        SGCL_INLINE_HOT static bool held_in(const void* c, const void* node) noexcept {
            return HeldAccess::held_in(*static_cast<const T*>(c), node);
        }

        // The words of an immutable container's version (ValueOps::hold_version)
        static size_t hold_version(const void* p, tracked_ptr<const void>* words) noexcept {
            return HeldAccess::hold_version(*static_cast<const T*>(p), words);
        }

        // The elements read into `gathered`, and the sequence made of them,
        // the test (C: NoCheck where the caller gave none, its calls
        // compiled away) after each call of the program's code that builds
        // it, none of which a more() follows (DESIGN 1568, gap b of its
        // sketch): after the default constructor and after each push_front
        // statement (the new container's assignment into the local and the
        // temporary's destructor), or after the constructor from two
        // iterators, and after the assignment into the target and the built
        // one's destructor, in a block of their own. False leaves the target
        // as the program's code left it, the elements not yet moved in left
        // in the gathering, which the return destroys
        template<class G, class C>
        static bool _gathered(T& c, G& gathered, void* ctx, MoreFn more, ReadFn read, C chk) {
            while (more(ctx)) {
                E e{};
                if (!read(ctx, std::addressof(e))) {
                    return false;
                }
                gathered.push_back(std::move(e));
            }
            if constexpr (requires(const T& t, E&& e) { { t.push_front(std::move(e)) } -> std::same_as<T>; }) {
                {
                    T built{};
                    if (!chk()) {
                        return false;
                    }
                    for (size_t i = gathered.size(); i-- > 0;) {
                        built = built.push_front(std::move(gathered[i]));
                        if (!chk()) {
                            return false;
                        }
                    }
                    c = std::move(built);
                }
                return chk();
            } else {
                {
                    T built(std::make_move_iterator(gathered.begin()), std::make_move_iterator(gathered.end()));
                    if (!chk()) {
                        return false;
                    }
                    c = std::move(built);
                }
                return chk();
            }
        }

        SGCL_INLINE_HOT static const ValueOps* inner() noexcept {
            return value_ops<std::remove_cv_t<E>>();
        }
    };

    template<class T>
    struct FixedOps {
        using E = typename FixedOf<T>::element;
        static constexpr size_t N = FixedOf<T>::count;

        SGCL_INLINE_HOT static size_t count(const void*) noexcept {
            return N;
        }

        SGCL_INLINE_HOT static E* data(void* p) noexcept {
            if constexpr (std::is_array_v<T>) {
                return *static_cast<T*>(p);
            } else {
                return static_cast<T*>(p)->data();
            }
        }

        SGCL_INLINE_HOT static const E* data(const void* p) noexcept {
            if constexpr (std::is_array_v<T>) {
                return *static_cast<const T*>(p);
            } else {
                return static_cast<const T*>(p)->data();
            }
        }

        static bool for_each(const void* p, void* ctx, ElementFn fn) {
            const E* d = data(p);
            for (size_t i = 0; i < N; ++i) {
                if (!fn(ctx, d + i)) {
                    return false;
                }
            }
            return true;
        }

        SGCL_INLINE_HOT static void* element(void* p, size_t i, const ValueOps** ops) noexcept {
            *ops = value_ops<E>();
            return data(p) + i;
        }

        SGCL_INLINE_HOT static const void* element_of(const void* p, size_t i, const ValueOps** ops) noexcept {
            *ops = value_ops<E>();
            return data(p) + i;
        }

        SGCL_INLINE_HOT static const ValueOps* inner() noexcept {
            return value_ops<E>();
        }
    };

    template<class T>
    struct TupleOps {
        static constexpr size_t N = std::tuple_size_v<T>;

        // ValueOps::calls_program: whether any element's may
        static constexpr bool calls_program() noexcept {
            return []<size_t... I>(std::index_sequence<I...>) {
                return (calls_program_of<std::tuple_element_t<I, T>>() || ...);
            }(std::make_index_sequence<N>());
        }

        // ValueOps::read_calls_program: whether any element's reading may
        static constexpr bool read_calls_program() noexcept {
            return []<size_t... I>(std::index_sequence<I...>) {
                return (read_calls_program_of<std::tuple_element_t<I, T>>() || ...);
            }(std::make_index_sequence<N>());
        }

        template<size_t I = 0>
        SGCL_INLINE_HOT static void* at(T& t, size_t i, const ValueOps** ops) noexcept {
            if constexpr (I == N) {
                return nullptr;
            } else {
                if (i == I) {
                    *ops = value_ops<std::remove_cv_t<std::tuple_element_t<I, T>>>();
                    return std::addressof(std::get<I>(t));
                }
                return at<I + 1>(t, i, ops);
            }
        }

        SGCL_INLINE_HOT static void* element(void* p, size_t i, const ValueOps** ops) noexcept {
            return at(*static_cast<T*>(p), i, ops);
        }

        SGCL_INLINE_HOT static const void* element_of(const void* p, size_t i, const ValueOps** ops) noexcept {
            return at(*const_cast<T*>(static_cast<const T*>(p)), i, ops);
        }
    };

    // The element of a map whose held forms keep its entries' places: its
    // value_type, or void for a map that names none (a program's own)
    template<class M>
    struct HeldValue {
        using type = void;
    };

    template<class M>
    requires requires { typename M::value_type; }
    struct HeldValue<M> {
        using type = typename M::value_type;
    };

    template<class T>
    struct MapOps {
        using K = typename T::key_type;
        using V = typename T::mapped_type;

        SGCL_INLINE_HOT static size_t count(const void* p) noexcept(noexcept(std::declval<const T&>().size())) {
            return size_t(static_cast<const T*>(p)->size());
        }

        static constexpr bool TextKeys = std::is_same_v<K, string> || std::is_same_v<K, std::string>;

        SGCL_INLINE_HOT static std::string_view key_view(const K& k) noexcept requires TextKeys {
            if constexpr (std::is_same_v<K, string>) {
                return k.as_string_view();
            } else {
                return std::string_view(k);
            }
        }

        // Keys whose text runs no code of the program (RULES pitfall 35):
        // a string, an integer, a boolean
        static constexpr bool LibraryKeys = TextKeys || std::is_integral_v<K>;
        // The held key order compares a key read again from its node with
        // the one gathered: a text key by where its characters lie and how
        // many, an integer's or a boolean's by its value (DESIGN 1563); a
        // key of the program's text keeps the text gathered (a stated limit)
        static constexpr bool ComparesKeys = std::is_integral_v<K>;

        // A map iterated in its keys' text order already: a sorted one of
        // text keys under the library's less or std's, which order the
        // characters as unsigned, as the texts' order does
        template<class C>
        static constexpr bool ComparesAsText = std::is_same_v<C, sgcl::less<K>> || std::is_same_v<C, sgcl::less<void>> || std::is_same_v<C, std::less<K>> || std::is_same_v<C, std::less<void>>;

        static constexpr bool InTextOrder = [] {
            if constexpr (TextKeys && requires { typename T::key_compare; }) {
                return ComparesAsText<typename T::key_compare>;
            } else {
                return false;
            }
        }();

        // A map whose elements other threads change while it is walked
        // (concurrent's): its nodes are held in every sorted walk
        static constexpr bool Concurrent = HeldAccess::concurrent<T>;

        // A map that finds an entry by its key (a program's map that gives
        // no hook)
        static constexpr bool FindsByKey = requires(const T& m, const K& k) { { m.find(k) != m.end() } -> std::convertible_to<bool>; };

        // Whether a find runs the program's code: a program's map's own, or
        // under a key's or an order's of the program's (RULES pitfall 35)
        static constexpr bool FindRunsProgram = !IsOwnContainer<T> || !LibraryKeys || !LibraryKeyOps<T>::value;

        // A map of the program's own, whose size(), begin(), end() and find
        // are its code: a checked walk tests after each of them
        static constexpr bool ProgramsMap = !IsOwnContainer<T>;

        // Whether making or copying a key of such a map may be its code too
        static constexpr bool KeyCopiesRunProgram = ProgramsMap && !LibraryKeys;

        // The map's own iteration, each entry to step, false ending it. The
        // library's and std's maps, and a walk with no test: a range-for. A
        // program's own map walked with a test (DESIGN 1650, as RangeOps has
        // it since 1624): its begin(), the test, its end(), the test, so that
        // a begin() that moved or destroyed the map is seen before its end()
        // runs on it, and both before any entry. The iterator's own
        // operations have no test after them (DESIGN 1651)
        template<class C, class F>
        SGCL_INLINE_HOT static bool _each_entry(const T& m, C chk, F step) {
            if constexpr (!ProgramsMap || std::is_same_v<C, NoCheck>) {
                for (auto& kv : m) {
                    if (!step(kv)) {
                        return false;
                    }
                }
                return true;
            } else {
                auto it = std::ranges::begin(m);
                if (!chk()) {
                    return false;
                }
                const auto stop = std::ranges::end(m);
                if (!chk()) {
                    return false;
                }
                for (; it != stop; ++it) {
                    auto& kv = *it;   // as the range-for binds it
                    if (!step(kv)) {
                        return false;
                    }
                }
                return true;
            }
        }

        // The form a walk in key order takes (ValueOps::key_order): the
        // branches _in_order takes for EntryOrder::sorted, which asks this
        // function, so that the two cannot differ (DESIGN 1562)
        static constexpr KeyOrderForm key_order_form() noexcept {
            if constexpr (HeldAccess::held<T>) {
                return KeyOrderForm::held;
            } else if constexpr (HeldAccess::version<T, tracked_ptr<const void>> && LibraryKeys) {
                return KeyOrderForm::version;
            } else if constexpr (FindsByKey) {
                return KeyOrderForm::found;
            } else if constexpr (std::is_copy_constructible_v<K> && std::is_copy_constructible_v<V>) {
                return KeyOrderForm::copied;
            } else {
                return KeyOrderForm::refused;
            }
        }

        // The bool form of the table (ValueOps::for_each_entry): sorted is
        // the held form, EntryOrder::sorted
        static bool for_each_entry(const void* p, void* ctx, EntryFn fn, bool sorted) {
            return for_each_entry_in(p, ctx, fn, sorted ? EntryOrder::sorted : EntryOrder::unsorted);
        }

        // ValueOps::for_each_entry_in. In key order, no place the call
        // gathered is read after code of the program ran unless the entry
        // is still there: the library's node maps hold each entry's node
        // and ask held_in before fn is given it (_in_key_order_held), a
        // sorted map of text keys too, with only the sort left out; an
        // immutable map holds its version whole for the call, whatever order
        // is asked; a map of std and a program's map with find find each
        // entry again by its key (_in_key_order_found), one without find
        // gives copies (_in_key_order_copied); one without find whose key or
        // value cannot be copied is not walked in key order: a logic_error
        // naming its type and the missing find, before any entry is given
        // (DESIGN 1550). sorted_plain, from a caller whose fn runs no code of
        // the program, keeps the places of a map of the library's keys that
        // is not concurrent (_by_places), or walks a map iterated in text
        // order already as it is. Every key-ordered form is a call of its own
        // (SGCL_NOINLINE): a writer walking nested maps in their own order
        // goes through this function at every level, which then reserves
        // none of those forms' frames (on a map of int64 keys 1280 B a level
        // with them inlined, 96 B without, Release on arm64; DESIGN 1550)
        static bool for_each_entry_in(const void* p, void* ctx, EntryFn fn, EntryOrder order) {
            return _entries(*static_cast<const T*>(p), EntryCall{fn, ctx}, order, NoCheck{});
        }

        // ValueOps::for_each_entry_checked: the same forms with the walk's
        // test after every call of the program's code each makes, and a node
        // map's own order held (_in_own_order_held); fn given the node of the
        // entry in the held forms, own order and key order (DESIGN 1568),
        // null in every other; with no test, the walk of for_each_entry_in
        // (DESIGN 1562): no node in the own order, the node in the key
        // order's held forms, whose code is the same under NoCheck
        static bool for_each_entry_checked(const void* p, void* ctx, OpenEntryFn fn, EntryOrder order, CheckFn check, void* check_ctx) {
            if (!check) [[unlikely]] {
                return _entries(*static_cast<const T*>(p), OpenEntryCall{fn, ctx}, order, NoCheck{});
            }
            return _entries(*static_cast<const T*>(p), OpenEntryCall{fn, ctx}, order, WalkCheck{check, check_ctx});
        }

        template<class F, class C>
        static bool _entries(const T& m, F fn, EntryOrder order, C chk) {
            if constexpr (HeldAccess::version<T, tracked_ptr<const void>>) {
                // an immutable map: its version held whole for the call, before
                // every form (the found one and the map's own order included),
                // the places in it valid whatever the program's code assigns
                tracked_ptr<const void> words[VersionWords];
                (void)HeldAccess::hold_version(m, words);
                return _in_order(m, fn, order, chk);
            } else {
                return _in_order(m, fn, order, chk);
            }
        }

        // The forms: C is NoCheck for for_each_entry_in, whose walks in the
        // map's own order are then those of a walk with no test at all, or
        // WalkCheck for for_each_entry_checked; the key-ordered forms take a
        // WalkCheck either way (none: one test of a null word a point). F is
        // the callback: EntryCall, which drops the node, for
        // for_each_entry_in, whose code is then that of a walk that gives
        // none, or OpenEntryCall for for_each_entry_checked (DESIGN 1568)
        template<class F, class C>
        static bool _in_order(const T& m, F fn, EntryOrder order, C chk) {
            if (order == EntryOrder::unsorted || order == EntryOrder::unsorted_plain) {
                if constexpr (HeldAccess::held<T> && std::is_same_v<C, WalkCheck>) {
                    // a node map walked by a caller with a test: its nodes held
                    // (a walk without one keeps the map's own iteration, since a
                    // hashed map's held_in reads its table, which only the
                    // caller's test after the program's code keeps from reading
                    // a map that code destroyed)
                    if (order == EntryOrder::unsorted) {
                        return _in_own_order_held(m, fn, chk);
                    }
                }
                return _in_own_order(m, fn, chk);
            }
            if constexpr (LibraryKeys && !Concurrent) {
                if (order == EntryOrder::sorted_plain) {
                    if constexpr (InTextOrder) {
                        return _in_own_order(m, fn, chk);
                    } else {
                        return _by_places(m, fn, chk);
                    }
                }
            }
            constexpr KeyOrderForm Form = key_order_form();
            if constexpr (Form == KeyOrderForm::held) {
                return _in_key_order_held(m, fn, chk);
            } else if constexpr (Form == KeyOrderForm::version) {
                return _by_places(m, fn, chk);   // the version held by _entries
            } else if constexpr (Form == KeyOrderForm::found) {
                return _in_key_order_found(m, fn, chk);
            } else if constexpr (Form == KeyOrderForm::copied) {
                return _in_key_order_copied(m, fn, chk);
            } else {
                static_assert(Form == KeyOrderForm::refused);
                _refuse_key_order();
            }
        }

        // A program's map with neither find nor entries that can be copied,
        // asked for in key order: no form keeps what fn is given alive across
        // the program's code (places gathered first would be read after an
        // erase destroyed them), so the walk is refused, a mistake of the
        // calling program its type decides (RULES §4 "Errors"; DESIGN 1550).
        // At run time: the order is an argument of the table's entry, and the
        // same map walked in its own order is served
        [[noreturn]] SGCL_COLD static void _refuse_key_order() {
            const std::string_view type = type_name_of<T>();
            constexpr std::string_view Head = "sgcl: a walk in key order of ";
            constexpr std::string_view Tail = ", a map with no find(key) whose key or value cannot be copied: give the map find, or make its entries copyable";
            std::string text;
            text.reserve(Head.size() + type.size() + Tail.size());
            text.append(Head).append(type).append(Tail);
            throw logic_error(text);
        }

        // Every entry in the map's own order, by calls inside its iteration;
        // with a walk's test (C = WalkCheck), the test after a key's text of
        // the program's and after each fn: a program's map, or std's, is
        // walked on its own iteration, which is the program's code there
        // (RULES pitfall 35: the test after its begin() and its end() too,
        // _each_entry), and a holder the program's code destroyed is seen by
        // the test before the iteration moves on
        template<class F, class C>
        static bool _in_own_order(const T& m, F fn, C chk) {
            return _each_entry(m, chk, [&](auto& kv) {
                auto& [k, v] = kv;
                if constexpr (TextKeys) {
                    return fn(key_view(k), std::addressof(v), nullptr) && chk();
                } else {
                    auto t = key_text(k);
                    if constexpr (!LibraryKeys) {
                        if (!chk()) {
                            return false;
                        }
                    }
                    return fn(t, std::addressof(v), nullptr) && chk();
                }
            });
        }

        // An entry's place in its node, as a node map's held forms keep it
        // beside the node's word: its key and its value both read from it
        // (8 B an entry; DESIGN 1562, Q3). A program's map may name no
        // value_type: its held forms are never instantiated, and the type of
        // their declarations is then a pointer to void
        using HeldPlace = const typename HeldValue<T>::type*;

        // A node map in its own order for a caller with a test (DESIGN 1562,
        // the form D of its sketch): every node held by a word from one
        // iteration that runs no code of the program, then each entry given
        // in that order while held_in says its node is linked, asked after
        // the test that follows the program's code (a hashed map's held_in
        // reads its table, which the test keeps from reading a map that code
        // destroyed) and again after a key's text of the program's, so an
        // entry its own key's text erased is passed over; one added meanwhile
        // is not given, and a rehash changes nothing of the order. The key's
        // text is read from its node when its entry is given. An empty map
        // makes nothing; up to 4 and up to 16 entries in frames of those
        // sizes, more in _own_held_big: 8 B of plain memory (the entry's place)
        // and a word of a library vector an entry, freed when the call returns
        template<class F>
        SGCL_NOINLINE static bool _in_own_order_held(const T& m, F fn, WalkCheck chk) {
            const size_t n = size_t(m.size());
            if (n == 0) {
                return true;
            }
            if (n <= 4) {
                return _own_held_in_frame<4>(m, n, fn, chk);
            }
            if (n <= 16) {
                return _own_held_in_frame<16>(m, n, fn, chk);
            }
            return _own_held_big(m, n, fn, chk);
        }

        template<size_t Cap, class F>
        SGCL_NOINLINE static bool _own_held_in_frame(const T& m, size_t n, F fn, WalkCheck chk) {
            HeldPlace es[Cap];
            tracked_ptr<const void> hs[Cap];
            return _own_held_walk(m, n, es, hs, fn, chk);
        }

        template<class F>
        SGCL_NOINLINE static bool _own_held_big(const T& m, size_t n, F fn, WalkCheck chk) {
            std::vector<HeldPlace> es(n);
            vector<tracked_ptr<const void>> hs;
            hs.resize(n);
            return _own_held_walk(m, n, es.data(), hs.data(), fn, chk);
        }

        template<class F>
        static bool _own_held_walk(const T& m, size_t n, HeldPlace* es, tracked_ptr<const void>* hs, F fn, WalkCheck chk) {
            const size_t i = _hold_nodes(m, n, es, hs);
            for (size_t j = 0; j < i; ++j) {
                if (!HeldAccess::held_in(m, hs[j].get())) {
                    continue;   // erased meanwhile: never read
                }
                if constexpr (TextKeys) {
                    if (!fn(key_view(es[j]->first), std::addressof(es[j]->second), hs[j].get())) {
                        return false;
                    }
                } else {
                    auto t = key_text(es[j]->first);
                    if constexpr (!LibraryKeys) {
                        if (!chk()) {
                            return false;
                        }
                        if (!HeldAccess::held_in(m, hs[j].get())) {
                            continue;   // erased by its own key's text
                        }
                    }
                    if (!fn(t, std::addressof(es[j]->second), hs[j].get())) {
                        return false;
                    }
                }
                if (!chk()) {
                    return false;
                }
            }
            return true;
        }

        // Every node of a node map held by a word and its key's and value's
        // places kept, inside one iteration that runs no code of the
        // program; how many (at most n, the map's count)
        static size_t _hold_nodes(const T& m, size_t n, HeldPlace* es, tracked_ptr<const void>* hs) {
            size_t i = 0;
            HeldAccess::for_each(m, [&](const void* e, const tracked_ptr<const void>& owner) {
                if (i == n) {
                    return false;   // never: the iteration runs no code of the program
                }
                auto& kv = *static_cast<const typename T::value_type*>(e);
                hs[i] = owner;
                es[i] = std::addressof(kv);
                ++i;
                return true;
            });
            return i;
        }

        // An entry of the held key order of text keys: its key's text as
        // gathered (where its characters lay and how many), the entry's place
        // in its node (its value given from it, its key read again from it),
        // the index of its node's word. Trivial: a frame of them costs no
        // stores until the gathering fills it
        struct HeldEntry {
            const char* key;
            size_t key_size;
            // rules-lint: ok P1: the node of the entry, which the word of the frame's hs[hold] holds for the whole walk (RULES 3.5)
            HeldPlace at;
            uint32_t hold;

            std::string_view text() const noexcept {
                return std::string_view(key, key_size);
            }
        };

        // The entries in the order of their keys' texts, each node held by a
        // word from the gathering on. The gathering runs no code of the
        // program; a key of the program's text type gives its text after
        // it, its node asked first (an entry an earlier key's to_text
        // erased is passed over), every key's to_text before the first fn,
        // a walk's test after each (before the next node is asked: a hashed
        // map's held_in reads its table); the positions are sorted by the
        // texts (equal texts, a multimap's, in the map's order; a sorted map
        // of text keys under the library's or std's less is in that order
        // already and is not sorted), and before fn is given an entry
        // held_in asks whether its node is still linked: one erased
        // meanwhile is passed over, its key and value never read; one added
        // meanwhile is not given; one whose key read again from its node is
        // not the key gathered (taken out by a node handle, given another
        // key and put back: a text key's characters elsewhere or of another
        // size, an integer's or a boolean's another value) is passed over as
        // well, the gathered characters never read (DESIGN 1563). A key of
        // the program's text type keeps the text gathered before the first
        // fn; a text key whose new characters lie where the gathered ones
        // lay, with the same size (a std::string assigned in place into its
        // own buffer, or a new character object made at the address of the
        // old one after that was freed) is given under its characters as they
        // are then, at its old place in the order: nothing freed is read, the
        // order is the gathered one. An empty map makes nothing; up to 4 and up
        // to 16 entries in frames of those sizes, more in
        // _in_key_order_held_big: for text keys 32 B of plain memory and a
        // word of a library vector an entry (the vector garbage of the next
        // cycle); for a key that is not text 36 B (the entry's place, a
        // position, a std::string of the text: 24 B, its characters past the
        // inline ones apart), an integer's or a boolean's key besides (8 B
        // for a 64-bit one), and the word, freed when the call returns
        template<class F>
        SGCL_NOINLINE static bool _in_key_order_held(const T& m, F fn, WalkCheck chk) {
            const size_t n = size_t(m.size());
            if (n == 0) {
                return true;
            }
            if (n <= 4) {
                return _held_in_frame<4>(m, n, fn, chk);
            }
            if (n <= 16) {
                return _held_in_frame<16>(m, n, fn, chk);
            }
            return _in_key_order_held_big(m, n, fn, chk);
        }

        template<size_t Cap, class F>
        SGCL_NOINLINE static bool _held_in_frame(const T& m, size_t n, F fn, WalkCheck chk) {
            tracked_ptr<const void> hs[Cap];
            if constexpr (TextKeys) {
                HeldEntry es[Cap];
                return _held_walk(m, n, es, hs, fn, chk);
            } else if constexpr (ComparesKeys) {
                HeldPlace es[Cap];
                uint32_t order[Cap];
                std::string texts[Cap];
                K keys[Cap];
                return _held_walk_keyed(m, n, es, order, texts, keys, hs, fn, chk);
            } else {
                HeldPlace es[Cap];
                uint32_t order[Cap];
                std::string texts[Cap];
                return _held_walk_keyed(m, n, es, order, texts, nullptr, hs, fn, chk);
            }
        }

        template<class F>
        SGCL_NOINLINE static bool _in_key_order_held_big(const T& m, size_t n, F fn, WalkCheck chk) {
            vector<tracked_ptr<const void>> hs;
            hs.resize(n);
            if constexpr (TextKeys) {
                std::vector<HeldEntry> es(n);
                return _held_walk(m, n, es.data(), hs.data(), fn, chk);
            } else {
                std::vector<HeldPlace> es(n);
                std::vector<uint32_t> order(n);
                std::vector<std::string> texts(n);
                if constexpr (ComparesKeys) {
                    const std::unique_ptr<K[]> keys = std::make_unique<K[]>(n);   // not std::vector: a vector<bool> has no data()
                    return _held_walk_keyed(m, n, es.data(), order.data(), texts.data(), keys.get(), hs.data(), fn, chk);
                } else {
                    return _held_walk_keyed(m, n, es.data(), order.data(), texts.data(), nullptr, hs.data(), fn, chk);
                }
            }
        }

        // The held key order of text keys over room for n entries
        template<class F>
        static bool _held_walk(const T& m, size_t n, HeldEntry* es, tracked_ptr<const void>* hs, F fn, WalkCheck chk) {
            size_t i = 0;
            HeldAccess::for_each(m, [&](const void* e, const tracked_ptr<const void>& owner) {
                if (i == n) {
                    return false;   // never: the iteration runs no code of the program (an entry past the count read first is not given)
                }
                auto& kv = *static_cast<const typename T::value_type*>(e);
                hs[i] = owner;
                const std::string_view k = key_view(kv.first);
                es[i] = HeldEntry{k.data(), k.size(), std::addressof(kv), uint32_t(i)};
                ++i;
                return true;
            });
            if constexpr (!InTextOrder) {
                std::sort(es, es + i, [](const HeldEntry& a, const HeldEntry& b) {
                    const int c = a.text().compare(b.text());
                    return c < 0 || (c == 0 && a.hold < b.hold);
                });
            }
            for (size_t j = 0; j < i; ++j) {
                if (!HeldAccess::held_in(m, hs[es[j].hold].get())) {
                    continue;
                }
                // the key read again where it lies in its node (DESIGN 1563):
                // a node the program's code took out, gave another key and
                // put back is linked, but its key's characters are no longer
                // those gathered, which may be freed; it is passed over as an
                // entry erased and added is. A key whose characters lie where
                // the gathered ones lay, with the same size (assigned in place,
                // or a new object at a freed one's address), is given under
                // its characters as they are now, at its old place in the order
                const std::string_view now = key_view(es[j].at->first);
                if (now.data() != es[j].key || now.size() != es[j].key_size) {
                    continue;
                }
                if (!fn(now, std::addressof(es[j].at->second), hs[es[j].hold].get()) || !chk()) {
                    return false;
                }
            }
            return true;
        }

        // The held key order of keys that are not text over room for n
        // entries: each entry's place in its node (its key read for its text
        // alone, before the first fn), the positions sorted by the texts
        // beside them
        template<class F>
        static bool _held_walk_keyed(const T& m, size_t n, HeldPlace* es, uint32_t* order, std::string* texts, K* keys, tracked_ptr<const void>* hs, F fn, WalkCheck chk) {
            const size_t i = _hold_nodes(m, n, es, hs);
            for (size_t j = 0; j < i; ++j) {
                order[j] = uint32_t(j);
                if constexpr (!LibraryKeys) {
                    if (!HeldAccess::held_in(m, hs[j].get())) {
                        continue;   // erased by an earlier key's to_text
                    }
                }
                texts[j] = key_text(es[j]->first);
                if constexpr (ComparesKeys) {
                    keys[j] = es[j]->first;
                }
                if constexpr (!LibraryKeys) {
                    if (!chk()) {
                        return false;   // after a key's text of the program's, before the next node is asked
                    }
                }
            }
            std::sort(order, order + i, [&](uint32_t a, uint32_t b) {
                const int c = std::string_view(texts[a]).compare(texts[b]);
                return c < 0 || (c == 0 && a < b);
            });
            for (size_t j = 0; j < i; ++j) {
                const uint32_t o = order[j];
                if (!HeldAccess::held_in(m, hs[o].get())) {
                    continue;
                }
                if constexpr (ComparesKeys) {
                    if (!(es[o]->first == keys[o])) {
                        continue;   // re-keyed through a node handle and put back (DESIGN 1563): passed over
                    }
                }
                if (!fn(texts[o], std::addressof(es[o]->second), hs[o].get()) || !chk()) {
                    return false;
                }
            }
            return true;
        }

        // A map of std, or a program's map with find: the keys copied first
        // (a string's copy shares its characters), positions sorted by the
        // keys' texts, and each entry found again by its key just before fn
        // is given it: one the program erased meanwhile is passed over, one
        // it replaced given as it is then, one it added not given. A walk's
        // test after each key's text of the program's (before the next and
        // before the first find: a key's to_text that destroyed the map's
        // holder is seen before the map is touched), after each find that
        // runs the program's code and after each fn; a program's map's
        // size(), its iteration's begin() and end() (_each_entry), a key of
        // its own type made (the frame's room for the keys) or copied and the
        // end() a find is compared with are the program's code
        // too (RULES pitfall 35), each followed by the test before the map or
        // an entry is touched again (DESIGN 1650). The keys of up to 4 and
        // up to 16 entries in frames of those sizes, more in
        // _in_key_order_found_big;
        // a program's map may say any size(), so only the library's and
        // std's maps size the room from it (DESIGN 1550)
        template<class F>
        SGCL_NOINLINE static bool _in_key_order_found(const T& m, F fn, WalkCheck chk) {
            const size_t n = size_t(m.size());
            if constexpr (ProgramsMap) {
                if (!chk()) {
                    return false;
                }
            }
            if constexpr (std::is_nothrow_default_constructible_v<K> && std::is_copy_assignable_v<K>) {
                if (n <= 4) {
                    return _found_in_frame<4>(m, n, fn, chk);
                }
                if (n <= 16) {
                    return _found_in_frame<16>(m, n, fn, chk);
                }
            }
            return _in_key_order_found_big(m, n, fn, chk);
        }

        template<size_t Cap, class F>
        SGCL_NOINLINE static bool _found_in_frame(const T& m, size_t n, F fn, WalkCheck chk) {
            K keys[Cap];
            if constexpr (KeyCopiesRunProgram) {
                if (!chk()) {
                    return false;   // the key's default constructor ran the program's code: the test before the map's begin()
                }
            }
            size_t i = 0;
            bool more = false;   // a program's map with more entries than its size said
            const bool whole = _each_entry(m, chk, [&](auto& kv) {
                if (i == Cap) {
                    more = true;
                    return false;
                }
                keys[i++] = kv.first;
                if constexpr (KeyCopiesRunProgram) {
                    return chk();
                } else {
                    return true;
                }
            });
            if (more) [[unlikely]] {
                return _in_key_order_found_big(m, n, fn, chk);
            }
            return whole && _keys_in_frame<Cap>(m, keys, i, fn, chk);
        }

        template<class F>
        SGCL_NOINLINE static bool _in_key_order_found_big(const T& m, size_t n, F fn, WalkCheck chk) {
            using Keys = std::conditional_t<MayContainTracked<K>::value, vector<K>, std::vector<K>>;
            Keys keys;
            if constexpr (IsOwnContainer<T>) {
                keys.reserve(n);
            }
            const bool whole = _each_entry(m, chk, [&](auto& kv) {
                keys.push_back(kv.first);
                if constexpr (KeyCopiesRunProgram) {
                    return chk();
                } else {
                    return true;
                }
            });
            if (!whole) {
                return false;
            }
            const size_t count = keys.size();
            std::vector<uint32_t> order(count);
            if constexpr (TextKeys) {
                return _keys_in_order(m, keys.data(), order.data(), nullptr, count, fn, chk);
            } else {
                std::vector<std::string> texts(count);
                return _keys_in_order(m, keys.data(), order.data(), texts.data(), count, fn, chk);
            }
        }

        template<size_t Cap, class F>
        static bool _keys_in_frame(const T& m, const K* keys, size_t n, F fn, WalkCheck chk) {
            uint32_t order[Cap];
            if constexpr (TextKeys) {
                return _keys_in_order(m, keys, order, nullptr, n, fn, chk);
            } else {
                std::string texts[Cap];
                return _keys_in_order(m, keys, order, texts, n, fn, chk);
            }
        }

        // The found form over room for n keys (texts null for text keys)
        template<class F>
        static bool _keys_in_order(const T& m, const K* keys, uint32_t* order, std::string* texts, size_t n, F fn, WalkCheck chk) {
            for (size_t i = 0; i < n; ++i) {
                order[i] = uint32_t(i);
            }
            auto visit = [&](auto text_of) {
                if constexpr (!InTextOrder) {
                    std::sort(order, order + n, [&](uint32_t a, uint32_t b) {
                        const int c = text_of(a).compare(text_of(b));
                        return c < 0 || (c == 0 && a < b);
                    });
                }
                for (size_t i = 0; i < n; ++i) {
                    auto it = m.find(keys[order[i]]);
                    if constexpr (FindRunsProgram) {
                        if (!chk()) {
                            return false;   // the program's find, or its key's order, ran: the test before the entry is read
                        }
                    }
                    if constexpr (ProgramsMap) {
                        const auto stop = m.end();
                        if (!chk()) {
                            return false;
                        }
                        if (it == stop) {
                            continue;
                        }
                    } else if (it == m.end()) {
                        continue;
                    }
                    if (!fn(text_of(order[i]), std::addressof(it->second), nullptr) || !chk()) {
                        return false;
                    }
                }
                return true;
            };
            if constexpr (TextKeys) {
                return visit([&](uint32_t i) { return key_view(keys[i]); });
            } else {
                for (size_t i = 0; i < n; ++i) {
                    texts[i] = key_text(keys[i]);
                    if constexpr (!LibraryKeys) {
                        if (!chk()) {
                            return false;   // after a key's text of the program's, before the next and before any find
                        }
                    }
                }
                return visit([&](uint32_t i) -> std::string_view { return texts[i]; });
            }
        }

        // A program's map with neither a hook nor find (DESIGN 1514, Q4):
        // its entries copied, key and value, into a managed block inside one
        // iteration, and fn given the copies in the order of the keys' texts,
        // a walk's test after the iteration's begin() and end() (_each_entry),
        // after each copy of a key and of a value (a value trivially copyable
        // under a key of the library's aside), after the copies are put into
        // the block, after each key's text of the program's and after each fn;
        // where the key is the program's, its copy and the value's are locals
        // before they are put there, since a key with no move constructor of
        // its own is copied again by that, with nothing of the map read after;
        // the room sized from size() only for the library's and
        // std's maps (a program's may say any size; DESIGN 1550)
        template<class F>
        SGCL_NOINLINE static bool _in_key_order_copied(const T& m, F fn, WalkCheck chk) {
            vector<std::pair<K, V>> copies;
            if constexpr (IsOwnContainer<T>) {
                copies.reserve(size_t(m.size()));
            }
            const bool whole = _each_entry(m, chk, [&](auto& kv) {
                if constexpr (KeyCopiesRunProgram) {
                    K k(kv.first);
                    if (!chk()) {
                        return false;   // the key's copy ran the program's code: the test before the value is read
                    }
                    V v(kv.second);
                    if (!chk()) {
                        return false;
                    }
                    copies.push_back(std::pair<K, V>(std::move(k), std::move(v)));
                } else {
                    copies.push_back(std::pair<K, V>(kv.first, kv.second));
                }
                if constexpr (KeyCopiesRunProgram || (ProgramsMap && !std::is_trivially_copyable_v<V>)) {
                    return chk();
                } else {
                    return true;
                }
            });
            if (!whole) {
                return false;
            }
            const size_t n = copies.size();
            std::vector<std::string> texts(n);
            std::vector<uint32_t> order(n);
            for (size_t i = 0; i < n; ++i) {
                texts[i] = key_text(copies[i].first);
                if constexpr (!LibraryKeys) {
                    if (!chk()) {
                        return false;
                    }
                }
                order[i] = uint32_t(i);
            }
            std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
                const int c = std::string_view(texts[a]).compare(texts[b]);
                return c < 0 || (c == 0 && a < b);
            });
            for (uint32_t i : order) {
                if (!fn(texts[i], std::addressof(copies[i].second), nullptr) || !chk()) {
                    return false;
                }
            }
            return true;
        }

        // Every entry with its key's and its value's places and the word of
        // its node (ValueOps::for_each_held_entry); no code of the program
        // runs, a key's text is the walk's to ask for (key())
        static bool for_each_held_entry(const void* p, void* ctx, HeldEntryFn fn) {
            return HeldAccess::for_each(*static_cast<const T*>(p), [&](const void* e, const tracked_ptr<const void>& owner) {
                auto& kv = *static_cast<const typename T::value_type*>(e);
                return fn(ctx, std::addressof(kv.first), std::addressof(kv.second), owner);
            });
        }

        SGCL_INLINE_HOT static bool held_in(const void* c, const void* node) noexcept {
            return HeldAccess::held_in(*static_cast<const T*>(c), node);
        }

        static size_t hold_version(const void* p, tracked_ptr<const void>* words) noexcept {
            return HeldAccess::hold_version(*static_cast<const T*>(p), words);
        }

        // The places of every entry gathered and sorted by the keys' texts,
        // fn called across them: only where nothing gathered can go before fn
        // reads it — a caller whose fn runs no code of the program
        // (EntryOrder::sorted_plain) over a map that is not concurrent and
        // whose keys' texts run none, or an immutable map whose version
        // _entries holds for the call (keys of the library's either way, so
        // the walk's test runs after each fn alone). What the map's iteration
        // gives is gathered without trusting its size(): a program's map
        // may say any size (its size() and iterator are its own code), so
        // only the library's and std's containers size the room from it
        // (DESIGN 1550)
        template<class F>
        SGCL_NOINLINE static bool _by_places(const T& m, F fn, WalkCheck chk) {
            if constexpr (TextKeys) {
                // the keys are their texts: views of them, no copies; 16
                // entries in the frame's slots, then a list that grows
                using E = std::pair<std::string_view, const V*>;
                E small[16];
                std::vector<E> big;
                size_t n = 0;
                const bool whole = _each_entry(m, chk, [&](auto& kv) {
                    auto& [k, v] = kv;
                    if (n < 16) [[likely]] {
                        small[n] = E{key_view(k), std::addressof(v)};
                    } else {
                        if (n == 16) {
                            if constexpr (IsOwnContainer<T>) {
                                big.reserve(size_t(m.size()));
                            }
                            big.assign(small, small + 16);
                        }
                        big.push_back(E{key_view(k), std::addressof(v)});
                    }
                    ++n;
                    return true;
                });
                if (!whole) {
                    return false;
                }
                E* es = n <= 16 ? small : big.data();
                std::sort(es, es + n, [](const E& a, const E& b) { return a.first < b.first; });
                for (size_t i = 0; i < n; ++i) {
                    if (!fn(es[i].first, es[i].second, nullptr) || !chk()) {
                        return false;
                    }
                }
                return true;
            } else {
                // the keys' texts and the values, in order of the texts
                std::vector<std::pair<std::string, const V*>> entries;
                if constexpr (IsOwnContainer<T>) {
                    entries.reserve(size_t(m.size()));
                }
                const bool whole = _each_entry(m, chk, [&](auto& kv) {
                    auto& [k, v] = kv;
                    entries.emplace_back(key_text(k), std::addressof(v));
                    return true;
                });
                if (!whole) {
                    return false;
                }
                std::sort(entries.begin(), entries.end(), [](auto& a, auto& b) { return a.first < b.first; });
                for (auto& [k, v] : entries) {
                    if (!fn(k, v, nullptr) || !chk()) {
                        return false;
                    }
                }
                return true;
            }
        }

        // An entry put into a map being built
        static void _put(T& fresh, K&& k, V&& v) {
            if constexpr (requires { fresh.insert_or_assign(std::move(k), std::move(v)); }) {
                fresh.insert_or_assign(std::move(k), std::move(v));
            } else if constexpr (requires { { fresh.insert(std::move(k), std::move(v)) } -> std::convertible_to<T>; }) {
                fresh = fresh.insert(std::move(k), std::move(v));
            } else if constexpr (requires { { fresh.set(std::move(k), std::move(v)) } -> std::convertible_to<T>; }) {
                fresh = fresh.set(std::move(k), std::move(v));
            } else {
                fresh[std::move(k)] = std::move(v);
            }
        }

        static EntryStatus read_entries(void* p, void* ctx, KeyFn next, ReadFn read) {
            T& m = *static_cast<T*>(p);
            T fresh{};
            std::string_view t;
            while (next(ctx, t)) {
                auto k = key_of<K>(t);
                if (!k) {
                    return EntryStatus::bad_key;
                }
                V v{};
                if (!read(ctx, std::addressof(v))) {
                    return EntryStatus::failed;
                }
                _put(fresh, std::move(*k), std::move(v));
            }
            m = std::move(fresh);
            return EntryStatus::done;
        }

        // n default values in a managed block owner keeps (ValueOps::stage)
        static void* stage(size_t n, tracked_ptr<const void>& owner) {
            tracked_ptr<vector<V>> block = make_tracked<vector<V>>();
            block->resize(n);
            void* data = block->data();
            owner = static_pointer_cast<const void>(block);
            return data;
        }

        // The staged values moved in under the keys next() gives, the map
        // emptied first (ValueOps::take_entries)
        static EntryStatus take_entries(void* p, void* ctx, KeyFn next, void* staged) {
            T& m = *static_cast<T*>(p);
            V* vs = static_cast<V*>(staged);
            T fresh{};
            std::string_view t;
            size_t i = 0;
            while (next(ctx, t)) {
                auto k = key_of<K>(t);
                if (!k) {
                    return EntryStatus::bad_key;
                }
                _put(fresh, std::move(*k), std::move(vs[i++]));
            }
            m = std::move(fresh);
            return EntryStatus::done;
        }

        static EntryStatus merge_entries(void* p, void* ctx, KeyFn next, ReadFn read) {
            T& m = *static_cast<T*>(p);
            std::string_view t;
            while (next(ctx, t)) {
                auto k = key_of<K>(t);
                if (!k) {
                    return EntryStatus::bad_key;
                }
                V v{};
                if (!read(ctx, std::addressof(v))) {
                    return EntryStatus::failed;
                }
                // the value given wins over the one the map holds
                if constexpr (requires { m.insert_or_assign(std::move(*k), std::move(v)); }) {
                    m.insert_or_assign(std::move(*k), std::move(v));
                } else if constexpr (requires { { m.set(std::move(*k), std::move(v)) } -> std::convertible_to<T>; }) {
                    m = m.set(std::move(*k), std::move(v));
                } else if constexpr (requires { { m.erase(*k).insert(std::move(*k), std::move(v)) } -> std::convertible_to<T>; }) {
                    m = m.erase(*k).insert(std::move(*k), std::move(v));
                } else if constexpr (requires { { m.insert(std::move(*k), std::move(v)) } -> std::convertible_to<T>; }) {
                    m = m.insert(std::move(*k), std::move(v));   // a map that only adds: the key it holds kept
                } else {
                    m[std::move(*k)] = std::move(v);
                }
            }
            return EntryStatus::done;
        }

        SGCL_INLINE_HOT static const ValueOps* inner() noexcept {
            return value_ops<std::remove_cv_t<V>>();
        }

        SGCL_INLINE_HOT static const ValueOps* key() noexcept {
            return value_ops<std::remove_cv_t<K>>();
        }
    };

    // A record's default view and its text: field_list.h
    template<class T>
    struct RecordOps;

    template<class T>
    struct VariantOps;

    template<template<class...> class Var, class... A>
    struct VariantOps<Var<A...>> {
        using T = Var<A...>;
        static constexpr size_t N = sizeof...(A);

        // ValueOps::calls_program: whether any alternative's may
        static constexpr bool calls_program() noexcept {
            return (calls_program_of<A>() || ...);
        }

        // ValueOps::read_calls_program: whether any alternative's reading may
        static constexpr bool read_calls_program() noexcept {
            return (read_calls_program_of<A>() || ...);
        }

        SGCL_INLINE_HOT static size_t index(const void* p) noexcept {
            return static_cast<const T*>(p)->index();
        }

        template<size_t I = 0>
        static const void* held(const T& v, const ValueOps** ops) noexcept {
            if constexpr (I == N) {
                return nullptr;
            } else {
                if (v.index() == I) {
                    using U = std::tuple_element_t<I, std::tuple<A...>>;
                    *ops = value_ops<U>();
                    if constexpr (IsSpecialization<T, std::variant>) {
                        return std::addressof(std::get<I>(v));
                    } else {
                        return std::addressof(sgcl::get<I>(v));
                    }
                }
                return held<I + 1>(v, ops);
            }
        }

        SGCL_INLINE_HOT static const void* alternative(const void* p, const ValueOps** ops) noexcept {
            return held(*static_cast<const T*>(p), ops);
        }

        template<size_t I = 0>
        SGCL_INLINE_HOT static void* make(T& v, size_t i, const ValueOps** ops) {
            if constexpr (I == N) {
                return nullptr;
            } else {
                if (i == I) {
                    using U = std::tuple_element_t<I, std::tuple<A...>>;
                    *ops = value_ops<U>();
                    return std::addressof(v.template emplace<I>());
                }
                return make<I + 1>(v, i, ops);
            }
        }

        SGCL_INLINE_HOT static void* emplace_alternative(void* p, size_t i, const ValueOps** ops) {
            return make(*static_cast<T*>(p), i, ops);
        }
    };

    template<class T>
    struct JsonHooks {
        static encoding::json to_json(const void* p) noexcept(std::is_same_v<T, encoding::json>);   // encoding/json.h
        static bool from_json(void* p, const encoding::json& j) noexcept(std::is_same_v<T, encoding::json>);
    };

    template<class T>
    constexpr ValueOps make_value_ops() {
        ValueOps o{};
        o.is_empty = &BasicOps<T>::is_empty;
        o.type_id = &typeid(T);
        if constexpr (std::is_default_constructible_v<std::remove_all_extents_t<T>> && std::is_move_assignable_v<std::remove_all_extents_t<T>>) {
            o.clear = &BasicOps<T>::clear;   // none for a type without a default value: a JSON null leaves the value as it is
        }
        if constexpr (std::is_same_v<T, encoding::json>) {
            o.calls_program = false;   // the library's own value
            o.read_calls_program = false;
            o.kind = ValueKind::json;
            o.name = "json";
            o.to_json = &JsonHooks<T>::to_json;
            o.from_json = &JsonHooks<T>::from_json;
        } else if constexpr (HasJson<T>) {
            o.kind = ValueKind::custom_json;
            o.name = "a value";
            o.to_json = &JsonHooks<T>::to_json;
            o.from_json = &JsonHooks<T>::from_json;
        } else if constexpr (HasText<T>) {
            o.kind = ValueKind::text;
            o.name = "a string";
            o.get_text = &TextOps<T>::get_text;
            o.set_text = &TextOps<T>::set_text;
        } else if constexpr (HasDescribe<T> || HasFreeDescribe<T>) {
            // reading one needs a default constructor, which what reads
            // it asks for (json::parse<T>, an element, a pointer)
            o.kind = ValueKind::record;
            o.name = "an object";
            o.type = type_name_of<T>();
            o.default_view = &RecordOps<T>::default_view;
            o.per_object = !RecordOps<T>::Once;
            // its fields answer by its table (MapperTable::plain); its text
            // through a conversion operator is the program's code
            o.calls_program = ConvertsToString<T> || ConvertsToStdString<T>;
            o.read_calls_program = o.calls_program;
            if constexpr (ConvertsToString<T> || ConvertsToStdString<T>) {
                o.convert_text = &RecordOps<T>::convert_text;
            }
        } else if constexpr (std::is_same_v<T, bool>) {
            o.calls_program = false;
            o.read_calls_program = false;
            o.kind = ValueKind::boolean;
            o.name = "a boolean";
            o.size = 1;
            o.get_bool = &ScalarOps<T>::get_bool;
            o.set_bool = &ScalarOps<T>::set_bool;
        } else if constexpr (IsCharacter<T>) {
            static_assert(sizeof(T) == 0, "a character field; use a string, or an integer type for a number");
        } else if constexpr (std::is_integral_v<T> || std::is_enum_v<T>) {
            using I = typename ScalarOps<T>::Integer;
            o.calls_program = false;
            o.read_calls_program = false;
            o.kind = std::is_enum_v<T> ? ValueKind::enumeration : std::is_signed_v<I> ? ValueKind::signed_integer : ValueKind::unsigned_integer;
            o.name = "an integer";
            o.size = uint8_t(sizeof(T));
            o.get_int = &ScalarOps<T>::get_int;
            o.set_int = &ScalarOps<T>::set_int;
            o.get_uint = &ScalarOps<T>::get_uint;
            o.set_uint = &ScalarOps<T>::set_uint;
            o.set_literal = &ScalarOps<T>::set_literal;
            o.number_text = &ScalarOps<T>::number_text;
        } else if constexpr (std::is_same_v<T, float> || std::is_same_v<T, double>) {
            o.calls_program = false;
            o.read_calls_program = false;
            o.kind = ValueKind::floating;
            o.name = "a number";
            o.size = uint8_t(sizeof(T));
            o.get_double = &ScalarOps<T>::get_double;
            o.set_double = &ScalarOps<T>::set_double;
            o.set_literal = &ScalarOps<T>::set_literal;
            o.number_text = &ScalarOps<T>::number_text;
        } else if constexpr (std::is_same_v<T, string> || std::is_same_v<T, std::string>) {
            o.calls_program = false;
            o.read_calls_program = false;
            o.kind = ValueKind::string;
            o.name = "a string";
            o.get_text = &TextOps<T>::get_text;
            o.set_text = &TextOps<T>::set_text;
            o.byte_data = &TextOps<T>::chars;
            o.count = &TextOps<T>::length;
        } else if constexpr (IsOptional<T>) {
            o.kind = ValueKind::optional;
            o.name = "a value";
            o.has_value = &OptionalOps<T>::has_value;
            o.value = &OptionalOps<T>::value;
            o.emplace = &OptionalOps<T>::emplace;
            o.reset = &OptionalOps<T>::reset;
            o.inner = &OptionalOps<T>::inner;
            o.calls_program = calls_program_of<typename T::value_type>();
            o.read_calls_program = read_calls_program_of<typename T::value_type>();
        } else if constexpr (IsPointer<T>) {
            static_assert(std::is_default_constructible_v<typename T::element_type>, "a tracked_ptr field is read into a new object: its type needs a default constructor");
            o.kind = ValueKind::pointer;
            o.name = "a value";
            o.calls_program = calls_program_of<typename T::element_type>();
            o.read_calls_program = read_calls_program_of<typename T::element_type>();
            o.has_value = &PointerOps<T>::has_value;
            o.value = &PointerOps<T>::value;
            o.emplace = &PointerOps<T>::emplace;
            o.reset = &PointerOps<T>::reset;
            o.pointer_of = &PointerOps<T>::pointer_of;
            o.adopt = &PointerOps<T>::adopt;
            o.inner = &PointerOps<T>::inner;
        } else if constexpr (IsVariant<T>) {
            o.kind = ValueKind::variant;
            o.name = "an object";
            o.alternatives = VariantOps<T>::N;
            o.index = &VariantOps<T>::index;
            o.alternative = &VariantOps<T>::alternative;
            o.emplace_alternative = &VariantOps<T>::emplace_alternative;
            o.calls_program = VariantOps<T>::calls_program();
            o.read_calls_program = VariantOps<T>::read_calls_program();
        } else if constexpr (IsFixed<T>) {
            o.kind = ValueKind::fixed;
            o.name = "an array";
            o.bytes = std::is_same_v<std::remove_cv_t<typename FixedOf<T>::element>, std::byte>;
            o.fixed_count = FixedOps<T>::N;
            o.count = &FixedOps<T>::count;
            o.for_each = &FixedOps<T>::for_each;
            o.element = &FixedOps<T>::element;
            o.element_of = &FixedOps<T>::element_of;
            o.inner = &FixedOps<T>::inner;
            o.own_iteration = true;
            o.calls_program = calls_program_of<typename FixedOf<T>::element>();
            o.read_calls_program = read_calls_program_of<typename FixedOf<T>::element>();
            o.element_hold = ElementHold::index;
            if constexpr (std::is_array_v<T> || sizeof(T) == FixedOps<T>::N * sizeof(typename FixedOf<T>::element)) {
                if (FixedOps<T>::N) {
                    o.contiguous = ElementPlace::inline_n;   // the elements from the object's first byte, N of them
                    o.stride = uint32_t(sizeof(typename FixedOf<T>::element));
                }
            }
        } else if constexpr (IsTuple<T>) {
            o.kind = ValueKind::tuple;
            o.name = "an array";
            o.fixed_count = TupleOps<T>::N;
            o.element = &TupleOps<T>::element;
            o.element_of = &TupleOps<T>::element_of;
            o.calls_program = TupleOps<T>::calls_program();
            o.read_calls_program = TupleOps<T>::read_calls_program();
        } else if constexpr (IsMap<T>) {
            static_assert(TextKey<typename T::key_type>, "a map's key is a string, an integer, a bool or a type with to_text/from_text");
            static_assert(!IsStdContainer<T> || ElementsPlain<T>::value, "a container of std holds no managed values (a string, a tracked_ptr...): use the library's");
            static_assert(MultiPassMap<T>, "a map whose iterator is single-pass (an input iterator, not a forward one: a stream's) is no value core walks: it counts the entries and then walks them, and the second walk finds nothing; copy it into a container (a map) first");
            o.kind = ValueKind::map;
            o.name = "an object";
            o.hashed = IsHashed<T>;
            o.count = &MapOps<T>::count;
            o.for_each_entry = &MapOps<T>::for_each_entry;
            o.read_entries = &MapOps<T>::read_entries;
            o.stage = &MapOps<T>::stage;
            o.stage_stride = sizeof(typename T::mapped_type);
            o.take_entries = &MapOps<T>::take_entries;
            o.merge_entries = &MapOps<T>::merge_entries;
            o.inner = &MapOps<T>::inner;
            o.key = &MapOps<T>::key;
            o.for_each_entry_in = &MapOps<T>::for_each_entry_in;
            o.for_each_entry_checked = &MapOps<T>::for_each_entry_checked;
            o.key_order = MapOps<T>::key_order_form();
            o.own_iteration = IsOwnContainer<T>;
            if constexpr (IsOwnContainer<T> && MapOps<T>::LibraryKeys && LibraryKeyOps<T>::value) {
                o.calls_program = calls_program_of<typename T::mapped_type>();
            }
            // reading: the key's text (a key of the program's text is its
            // code: RULES pitfall 35) and the value's, whatever the map's
            // hash, equality and order, which reading never runs
            if constexpr (IsOwnContainer<T> && MapOps<T>::LibraryKeys && !ProgramsAllocator<T>) {
                o.read_calls_program = read_calls_program_of<typename T::mapped_type>();
            }
            o.concurrent = MapOps<T>::Concurrent;
            if constexpr (HeldAccess::held<T>) {
                o.element_hold = ElementHold::node;
                o.for_each_held_entry = &MapOps<T>::for_each_held_entry;
                o.held_in = &MapOps<T>::held_in;
            } else if constexpr (HeldAccess::version<T, tracked_ptr<const void>>) {
                o.element_hold = ElementHold::version;
                o.hold_version = &MapOps<T>::hold_version;
            }
        } else if constexpr (IsSet<T> || IsSequence<T>) {
            static_assert(!IsStdContainer<T> || ElementsPlain<T>::value, "a container of std holds no managed values (a string, a tracked_ptr...): use the library's");
            static_assert(MultiPassSequence<T>, "a sequence whose iterator is single-pass (an input iterator, not a forward one: a stream's) is no value core walks: it counts the elements and then walks them, and the second walk finds nothing; copy it into a container (a vector) first");
            static_assert(MultiPassSet<T>, "a set whose iterator is single-pass (an input iterator, not a forward one: a stream's) is no value core walks: it counts the elements and then walks them, and the second walk finds nothing; copy it into a container (a set) first");
            o.kind = IsSet<T> ? ValueKind::set : ValueKind::sequence;
            o.name = "an array";
            o.hashed = IsHashed<T>;
            o.bytes = !IsSet<T> && std::is_same_v<std::remove_cv_t<std::ranges::range_value_t<T>>, std::byte>;
            o.count = &RangeOps<T>::count;
            if constexpr (std::ranges::random_access_range<const T>) {
                o.element_of = &RangeOps<T>::element_of;   // an element by its index: the tools over describe walk two at once
            }
            o.for_each = &RangeOps<T>::for_each;
            o.read_elements = &RangeOps<T>::read_elements;
            // a sequence filled in place (push_back of no result, clear): its elements stay where they were put
            constexpr bool in_place = !IsSet<T> && VoidPush<T, std::ranges::range_value_t<T>> && VoidClear<T>;
            o.in_place = in_place;
            // in place too (DESIGN 1514, Q5): every walk asks in_place before
            // it stages, so none changes; a reader in place stages and appends
            o.stage = &RangeOps<T>::stage;
            o.stage_stride = sizeof(std::ranges::range_value_t<T>);
            o.take = &RangeOps<T>::take;
            o.for_each_checked = &RangeOps<T>::for_each_checked;
            if constexpr (!IsOwnContainer<T>) {
                o.take_checked = &RangeOps<T>::take_checked;   // a program's own container: its clear and push_back its code
            }
            // an iterator that gives values: copies for a walk that keeps places (DESIGN 1624, round 2)
            if constexpr (!std::is_reference_v<std::ranges::range_reference_t<const T>>) {
                o.elements_by_value = true;
                if constexpr (std::is_copy_constructible_v<std::ranges::range_value_t<T>>) {
                    o.copy_elements = &RangeOps<T>::copy_elements;
                }
            }
            if constexpr (in_place) {
                o.append = &RangeOps<T>::append;
            }
            o.inner = &RangeOps<T>::inner;
            o.own_iteration = OwnIteration<T>;
            if constexpr (IsOwnContainer<T> && (!IsSet<T> || LibraryKeyOps<T>::value)) {
                o.calls_program = calls_program_of<std::ranges::range_value_t<T>>();
            }
            // reading: the elements', whatever a set's hash, equality and
            // order, which reading never runs
            if constexpr (IsOwnContainer<T> && !ProgramsAllocator<T>) {
                o.read_calls_program = read_calls_program_of<std::ranges::range_value_t<T>>();
            }
            o.concurrent = HeldAccess::concurrent<T>;
            if constexpr (HeldAccess::version<T, tracked_ptr<const void>>) {
                o.element_hold = ElementHold::version;
                o.hold_version = &RangeOps<T>::hold_version;
            } else if constexpr (HeldAccess::held<T>) {
                o.element_hold = ElementHold::node;
                o.for_each_held = &RangeOps<T>::for_each_held;
                o.held_in = &RangeOps<T>::held_in;
            } else if constexpr (IsOwnContainer<T> && std::ranges::random_access_range<const T>) {
                // a program's range is read by calls: its operator[] and its
                // count are its code
                o.element_hold = ElementHold::index;
                if constexpr (HeldAccess::contiguous<T>) {
                    o.contiguous = ElementPlace::words;
                    o.count_at = HeldAccess::count_at<T>();
                    o.data_at = HeldAccess::data_at<T>();
                    o.stride = uint32_t(sizeof(std::ranges::range_value_t<T>));
                }
            }
            if constexpr (!IsSet<T> && std::is_same_v<std::remove_cv_t<std::ranges::range_value_t<T>>, std::byte> && std::ranges::contiguous_range<T>
                          && requires(T& c, size_t n) { c.resize(n); }) {
                o.byte_data = &RangeOps<T>::byte_data;
                o.assign_bytes = &RangeOps<T>::assign_bytes;
                if constexpr (!IsOwnContainer<T>) {
                    // a program's own block: its resize, data() and size() its code
                    o.assign_bytes_checked = &RangeOps<T>::assign_bytes_checked;
                    o.byte_data_checked = &RangeOps<T>::byte_data_checked;
                }
            }
        } else if constexpr (std::is_class_v<T>) {
            // a type of fields with no default view (one of another
            // library, not described): a call that reaches it gives a
            // view (mapper_view, mapper), or fails with the path
            o.kind = ValueKind::record;
            o.name = "an object";
            o.type = type_name_of<T>();
            if constexpr (ConvertsToString<T> || ConvertsToStdString<T>) {
                o.convert_text = &RecordOps<T>::convert_text;
            }
        } else {
            static_assert(sizeof(T) == 0, "a field of a type with no describe(), no to_text/from_text, no to_json/from_json, and no kind the formats know");
        }
        return o;
    }

    template<class T>
    struct OpsTable {
        static constexpr ValueOps value = make_value_ops<T>();
    };

    template<class T>
    SGCL_INLINE_HOT const ValueOps* value_ops() noexcept {
        return &OpsTable<T>::value;
    }
}
