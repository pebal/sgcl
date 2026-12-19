//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/small_vector.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::detail {
    struct ValueOps;

    // The way to the places of a value being written, kept instead of the
    // places (json's and cbor's typed writers, DESIGN 1507): its layout
    // alone, which a writer in a public header holds; the bodies lie in
    // src/encoding/detail/kept_way.h, which the writers' units include.
    // The program's code a writer calls (a getter, a value form, a
    // to_text, an emptiness test) may grow a vector or a deque the value
    // lies in, erase or insert before its element, reset an optional or
    // change a variant: the element's place, and every place inside it,
    // then names a destroyed object. So a level keeps its place as a link
    // and an offset: the link the way passed last (an element of a vector
    // or a deque by its index, an optional's value, a variant's
    // alternative) and its offset in what that link found, the members, a
    // fixed array's and a tuple's elements lying in it. An anchor is a
    // place nothing of the program's moves while it is written: an object
    // a pointer leads to (held), a getter's value (held, or its call's
    // own); the way to what lies below one starts there. An element a
    // container's own iteration gives, whose code may move the container
    // itself (the element of a vector it lies in, the vector grown), is a
    // link by its position, found again in the container where it moved
    // where the container is of the library's closed list (a hashed one's
    // copy need not keep the order, any other runs code the library does
    // not know: nothing). A held map's value (DESIGN 1558) is a link by
    // its entry's node, which the walk holds: there while the map, where it
    // lies now, links the node (a map moved with its nodes keeps it), and
    // nothing where the entry was erased or the map moved by a copy.
    // One call's
    // memory (RULES 3.6 d): the first eight links inline, deeper ones in a
    // block of its own (a level going back keeps the room: the links are
    // overwritten)
    class KeptWay {
    public:
        enum Kind : uint8_t {
            Anchor,
            Element,       // a vector's or a deque's element by its index
            Optional,      // an optional's value
            Alternative,   // a variant's alternative by its index
            Iterated,      // an element a container's own iteration gives, by its position
            IteratedEntry, // a map's value its own iteration gives, by the entry's position
            StandardElement,  // a std vector's or deque's element by its index: found again through std's code, outside any noexcept function
            HeldEntry         // a held map's value (DESIGN 1558): asked held_in by its node where the map lies now (erased or moved by a copy: gone)
        };

        // A level's place: the links under it and its offset in what the
        // last of them found (with none, the place itself)
        struct Place {
            uint32_t links;
            uintptr_t offset;
        };

        // inline, defined in src/encoding/detail/kept_way.h
        inline uint32_t size() const noexcept;
        inline Place place(const void* p) const noexcept;
        inline const void* at(const Place& p) const noexcept;
        inline const void* again(const Place& p);
        inline const void* again_or_throw(const Place& p);
        inline void pass(Kind kind, const void* holder, const void* found, const ValueOps* ops, size_t index);
        inline void anchor(const void* object);
        // the element (Iterated) or the value (IteratedEntry) at `position`
        // of the iteration of `container` (which lies in what the last link
        // found): where the program's code moves the container, the way
        // finds it again and that position in it (a hashed one, whose copy
        // need not keep the order, finds nothing)
        inline void pass_iterated(Kind kind, const void* container, const void* found, const ValueOps* ops, size_t position);
        // the value of a held map's entry (DESIGN 1558), or a held set's or
        // list's element (package 1576), by its node, which the walk holds:
        // found again where the container lies now while it links the node;
        // erased, or the container moved by a copy (its old nodes destroyed),
        // gone (DESIGN 1514)
        inline void pass_held(const void* map, const void* found, const ValueOps* ops, const void* node);
        inline void back_to(uint32_t k) noexcept;
        inline bool find_again(uint32_t k);

        // What a writer throws where its open element is gone (DESIGN 1514)
        [[noreturn]] SGCL_API static void gone();

    private:
        struct Link {
            uintptr_t holder;        // the holder's offset in what the link below found
            const void* found;
            const ValueOps* ops;     // the holder's
            size_t index;            // Iterated, IteratedEntry: the position
            const void* container;   // Iterated, IteratedEntry, HeldEntry: where the container lay when found
            const void* node;        // HeldEntry: the entry's node, held by the walk
            Kind kind;
        };

        inline uintptr_t _base(uint32_t k) const noexcept;
        inline void _put(uintptr_t holder, const void* found, const ValueOps* ops, size_t index, Kind kind, const void* container = nullptr, const void* node = nullptr);
        SGCL_API void _grow(uintptr_t holder, const void* found, const ValueOps* ops, size_t index, Kind kind, const void* container, const void* node);
        SGCL_API bool _find_again(uint32_t k);
        SGCL_API static bool _step(Link& l, const void* holder) noexcept;
        SGCL_API static bool _standard_step(Link& l, const void* holder);

        SmallVector<Link, 8> _links;   // the first _size of them in force
        uint32_t _size = 0;
    };
}
