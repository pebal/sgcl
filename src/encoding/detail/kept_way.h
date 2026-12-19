//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>    // SGCL_INLINE_HOT
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/detail/kept_way.h>

#include <cstddef>
#include <cstdint>

// The bodies of detail::KeptWay (its layout in sgcl/encoding/detail/
// kept_way.h) and what json's and cbor's writers decide by: whether a
// value's writing, or its emptiness test, runs the program's code
// (DESIGN 1507). After a call that may run it, a level finds its place
// again from the last anchor, each element by its index with the count
// read again; a link that finds nothing (an index past the count, an
// optional emptied, another alternative) means the open element is gone,
// which a writer answers with std::logic_error (DESIGN 1514). An element a
// container's own iteration gives is found again by its position in the
// container where the container moved, only for a container of the
// library's closed list (container_class); a std vector's or deque's element
// by its index is found again outside any noexcept function
namespace sgcl::inline v1::detail {
    SGCL_INLINE_HOT uint32_t KeptWay::size() const noexcept {
        return _size;
    }

    SGCL_INLINE_HOT KeptWay::Place KeptWay::place(const void* p) const noexcept {
        const uint32_t k = size();
        return Place{k, reinterpret_cast<uintptr_t>(p) - _base(k)};
    }

    // The place as the way finds it now (after find_again)
    SGCL_INLINE_HOT const void* KeptWay::at(const Place& p) const noexcept {
        return reinterpret_cast<const void*>(_base(p.links) + p.offset);
    }

    // A level's place found again after the program's code may have run,
    // what its levels below passed taken back: nullptr where what it lay in
    // is gone
    SGCL_INLINE_HOT const void* KeptWay::again(const Place& p) {
        back_to(p.links);
        return find_again(p.links) ? at(p) : nullptr;
    }

    // The same, its open element gone a std::logic_error (DESIGN 1514)
    SGCL_INLINE_HOT const void* KeptWay::again_or_throw(const Place& p) {
        const void* q = again(p);
        if (!q) [[unlikely]] {
            gone();
        }
        return q;
    }

    // A link from `holder` (the container, the optional, the variant, which
    // lies in what the last link found) to `found`
    SGCL_INLINE_HOT void KeptWay::pass(Kind kind, const void* holder, const void* found, const ValueOps* ops, size_t index) {
        _put(reinterpret_cast<uintptr_t>(holder) - _base(_size), found, ops, index, kind);
    }

    SGCL_INLINE_HOT void KeptWay::anchor(const void* object) {
        _put(0, object, nullptr, 0, Anchor);
    }

    SGCL_INLINE_HOT void KeptWay::pass_iterated(Kind kind, const void* container, const void* found, const ValueOps* ops, size_t position) {
        _put(reinterpret_cast<uintptr_t>(container) - _base(_size), found, ops, position, kind, container);
    }

    SGCL_INLINE_HOT void KeptWay::pass_held(const void* map, const void* found, const ValueOps* ops, const void* node) {
        _put(reinterpret_cast<uintptr_t>(map) - _base(_size), found, ops, 0, HeldEntry, map, node);
    }

    // Back to the first k links: what the levels below them passed
    SGCL_INLINE_HOT void KeptWay::back_to(uint32_t k) noexcept {
        _size = k;
    }

    // The first k links found again from the last anchor among them: false
    // when one of them finds nothing. Nothing to find under an anchor or
    // with no link: a test inline. Not noexcept: a std vector's or deque's
    // link finds its element through std's code, where a program
    // allocator's pointer type runs (the second class of the closed list)
    SGCL_INLINE_HOT bool KeptWay::find_again(uint32_t k) {
        return k == 0 || _links[k - 1].kind == Anchor || _find_again(k);
    }

    SGCL_INLINE_HOT uintptr_t KeptWay::_base(uint32_t k) const noexcept {
        return k ? reinterpret_cast<uintptr_t>(_links[k - 1].found) : 0;
    }

    // the link at _size: over one a level let go of, or a new one out of
    // line (its fields in registers: the level calling keeps no link of its
    // own on the stack)
    SGCL_INLINE_HOT void KeptWay::_put(uintptr_t holder, const void* found, const ValueOps* ops, size_t index, Kind kind, const void* container, const void* node) {
        if (_size < _links.size()) [[likely]] {
            Link& l = _links[_size];
            l.holder = holder;
            l.found = found;
            l.ops = ops;
            l.index = index;
            l.container = container;
            l.node = node;
            l.kind = kind;
        } else {
            _grow(holder, found, ops, index, kind, container, node);
        }
        ++_size;
    }

    // A kind whose writing runs none of the program's code (a number, a
    // string, an enum, a json: the library's own conversions) where no view
    // of the call is in force for the type: a view's getters and value
    // form are the program's code, whatever the kind they read
    SGCL_INLINE_HOT bool runs_no_code(const ValueOps* ops) noexcept {
        switch (ops->kind) {
            case ValueKind::boolean:
            case ValueKind::signed_integer:
            case ValueKind::unsigned_integer:
            case ValueKind::floating:
            case ValueKind::string:
            case ValueKind::enumeration:
            case ValueKind::json:
                return true;
            default:
                return false;
        }
    }

    SGCL_INLINE_HOT bool runs_no_code(const ValueOps* ops, const ViewSet& views) noexcept {
        return runs_no_code(ops) && (views.empty() || !views.find(ops));
    }

    // Whether writing a value of type o under views may run the program's
    // code anywhere in what it reaches (package 1576): a type's own text or
    // JSON, a program's container (ValueOps::read_calls_program), a view of
    // a type that is not a record, a record made per object or read by a
    // table with a getter, a value form, representations or an entry under
    // a view of its own, a variant or a tuple (asked no further); a setter
    // and a set's or a map's order, hash and equality run nothing when a
    // value is written. Iterative over the type's parts (RULES
    // 5 "Small stack"), each type once, so a type that holds itself (a map
    // of pointers to its own kind) ends; past 64 parts: true. A record's
    // default table is asked as the writer asks it (its first ask runs the
    // type's default constructor and describe, as the writing would).
    // json's, cbor's, xml's, protobuf's, protobuf::to_json's and avro's
    // writers hold a library's set's or list's nodes (protobuf's two a map's
    // too) only where this answers true (avro's under its own views,
    // element_runs_code): where it answers false no code of the
    // program runs to erase an element under the container's own
    // iteration, which keeps its frame and its stack a level
    bool value_runs_code(const ValueOps* o, const ViewSet& views);

    // What json's and cbor's readers throw where the program's code (a
    // setter, a value form, a from_text, a from_json, a program's
    // container) emptied or changed what holds a level being read: the
    // level's place is gone, and nothing is written there (DESIGN 1514,
    // 1528)
    [[noreturn]] void read_gone();

    // Whether core makes a map's key by the program's code (RULES pitfall
    // 35): every key but the library's own kinds — a string, an integer, a
    // boolean — runs a from_text between the key's and the value's
    // callbacks
    SGCL_INLINE_HOT bool key_runs_code(const ValueOps* key) noexcept {
        switch (key->kind) {
            case ValueKind::boolean:
            case ValueKind::signed_integer:
            case ValueKind::unsigned_integer:
            case ValueKind::string:
                return false;
            default:
                return true;
        }
    }

    // A value a view of named entries stands over as a map of them, neither
    // a record nor a scalar: a pair, a tuple, a fixed array, a container
    // (DESIGN 1528). json and cbor write it as a map or an object of the
    // view's readable entries, one at least; with none, as its kind writes
    // it. Their readers read a map or an object as a record of the view's
    // entries, any other item as the kind plainly. A scalar under such a
    // view is written as its first readable representation alone, a map or
    // an object of that one key, and with none as its kind writes it; its
    // readers take exactly one (DESIGN 1538)
    SGCL_INLINE_HOT bool entries_kind(const ValueOps* ops) noexcept {
        switch (ops->kind) {
            case ValueKind::sequence:
            case ValueKind::set:
            case ValueKind::fixed:
            case ValueKind::tuple:
            case ValueKind::map:
                return true;
            default:
                return false;
        }
    }

    // The first named entry of a view a writer reads (one with a getter), in
    // the order of the view's entries, or null
    SGCL_INLINE_HOT const MapperEntry* first_readable(const MapperTable& t) noexcept {
        for (const MapperEntry& e : t) {
            if (!(e.flags & NoGet)) {
                return &e;
            }
        }
        return nullptr;
    }

    // Whether a view has a named entry a writer reads
    SGCL_INLINE_HOT bool has_readable(const MapperTable& t) noexcept {
        return first_readable(t) != nullptr;
    }

    // The representation a scalar under a view of named entries is written
    // as, which json's and cbor's writers take by calls and by frames alike:
    // the first readable entry, in the order of the view's entries, that
    // omit_empty does not take out (an entry with omit_empty and an empty
    // value is no representation written); nullptr where every readable one
    // is taken out, the scalar then written as its kind writes it, the form
    // of a view with no readable entry (DESIGN 1538, 1528). A test of
    // emptiness that runs the program's code (a getter, the type's own
    // empty() or ==) is followed by the scalar found again from here, into
    // p: std::logic_error where it is gone (DESIGN 1514)
    const MapperEntry* written_representation(const MapperTable& t, KeptWay& way, const KeptWay::Place& here, const void*& p);

    // Whose code a container's operations — its count, its element by index,
    // its iteration — are, by the closed list of container templates
    // (DESIGN 1507, round 3), each told by its template's name, never by a
    // namespace alone:
    // - library: a container of the library's list (vector, deque, list,
    //   forward_list, dynamic_array, inplace_vector, slice, the hash, ordered,
    //   sorted and flat maps and sets, the immutable vector, list, map and
    //   set): its operations are its own, none of its template arguments
    //   reaches them (an element's type, a hash, an equality and a comparison
    //   are never called by a count, an element by index or an iteration).
    //   Found again by index or by position inside the noexcept re-find;
    // - standard: std::vector, std::deque: walked by index, its count and
    //   element read through std's code over the allocator's pointer type,
    //   which may be a program's: found again outside any noexcept function,
    //   never taken up again by its iteration where it moved;
    // - program: everything else — a program's own range, map or set, a
    //   class derived from one of the library's, a type a program declares in
    //   namespace sgcl, sgcl::range over an iterator, sgcl::generator, the
    //   concurrent containers, std's node containers: written by its own
    //   iteration, gone where it moved (a std::logic_error), its count the
    //   program's code
    enum class ContainerClass : uint8_t {
        program,
        library,
        standard
    };

    ContainerClass container_class(const ValueOps* ops) noexcept;

    // Whether filling the container (core's read_elements, read_entries,
    // take, take_entries) runs the program's code (DESIGN 1528): a
    // program's container (its own clear, push_back, insert, assignment), a
    // set of elements of the program (their comparison or hash), a map of
    // keys of the program's text (their from_text, their comparison)
    bool adds_run_code(const ValueOps* ops) noexcept;

    // Whether an element of the container's own iteration is found again by
    // its position where the container moved: a container of the library's
    // list, not hashed (a copy keeps the order), a map's keys of a text the
    // library makes (the iteration runs a key's to_text before the entry);
    // else the moved container's element is gone. The re-find runs none of
    // the program's code (DESIGN 1514)
    bool found_by_position(const ValueOps* ops) noexcept;

    // Whether omit_empty's test of a value runs none of the program's code:
    // the kinds whose emptiness the library answers itself (a number, an
    // enum, a string, an optional, a pointer, a fixed array, a json); every
    // other one asks the type's own empty() or ==
    SGCL_INLINE_HOT bool empty_runs_no_code(const ValueOps* ops) noexcept {
        switch (ops->kind) {
            case ValueKind::boolean:
            case ValueKind::signed_integer:
            case ValueKind::unsigned_integer:
            case ValueKind::floating:
            case ValueKind::string:
            case ValueKind::enumeration:
            case ValueKind::optional:
            case ValueKind::pointer:
            case ValueKind::fixed:
            case ValueKind::json:
                return true;
            default:
                return false;
        }
    }

    // A record whose writing by the table t runs none of the program's
    // code: named entries alone, each a member read in place (no getter, no
    // view of its own) of a kind that runs no code under the views in
    // force, no kept unknown members. A writer decides it once for a
    // vector, a deque or a fixed array of such records, from the first
    // element's table: the elements' writing then changes nothing of the
    // container, which its iteration walks with no way kept
    bool plain_record(const MapperTable& t, const ViewSet& views) noexcept;
}
