//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/frame_stack.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>

#include <cstddef>
#include <cstdint>

// The places protobuf's four walks and xml's typed readers keep across the
// program's code, found again from their holders after it ran: a gone one
// (an element past the count, an optional emptied, another alternative)
// is the walk's std::logic_error (DESIGN 1502, 1514, 1515)
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;

    // Where a place a walk keeps lies (DESIGN 1502, round 2; 1515):
    // at an anchor and an offset from the anchor's place, when it lies
    // inside a vector's, a deque's or a fixed array's element by value,
    // an optional's value or a variant's alternative (the element or
    // the value, a record by value inside it at any depth), which the
    // program's code may move (a growth), shift (an erase or an insert
    // before it), empty, switch or destroy; nowhere such (anchor None),
    // and then it is kept as it is: the call's value, a held value, an
    // object a pointer led to, a set's, a map's or a list's element
    // inside the container's own iteration
    struct AnchorAt {
        size_t anchor = SIZE_MAX;
        ptrdiff_t off = 0;
    };

    // The anchors of the places a walk keeps: each a step from its
    // parent's place (a container's element by its index, an
    // optional's value, a variant's alternative by its index, a node
    // container's element or entry by its node, held), found
    // again from the outermost one in when the program's code ran since
    // it was found. Plain data, a stack of the open values' anchors
    class Anchors {
    public:
        static constexpr size_t None = SIZE_MAX;
        static constexpr uint8_t Element = 0;
        static constexpr uint8_t Optional = 1;
        static constexpr uint8_t Alternative = 2;
        static constexpr uint8_t Held = 3;   // a held element or entry of a library's node container: index the word of its node (package 1576)

        struct Anchor {
            const void* from;      // up None: the place the step starts from, kept as it is
            const void* place;     // the step's place as last found; null: it ended (an element past the count, an optional emptied, another alternative)
            const ValueOps* ops;   // the container's, the optional's, the variant's
            size_t up;             // else the step starts from up's place + off
            ptrdiff_t off;
            size_t index;          // the element's, the alternative's; a held one's node
            uint64_t found;        // code when it was found
            uint8_t kind;
        };

        // Raised before every call of the program's code a walk makes
        // (a getter, a value form, a text type's text, a record
        // described object by object, a map's key's text but a
        // string's, an integer's, a boolean's, a count and an iteration
        // of a program's own container) and after one whose
        // effects come after its call (a getter's value's destructor, an
        // iteration): a place kept since is found again before it is read
        uint64_t code = 0;

        // An anchor on top: the step of kind from the place at (where
        // from lies, found now), its place found now
        SGCL_INLINE_HOT size_t push(AnchorAt at, const void* from, uint8_t kind, const ValueOps* ops, size_t index, const void* place) {
            const size_t k = _anchors.size();
            Anchor& a = _anchors.push();
            a.from = at.anchor == None ? from : nullptr;
            a.place = place;
            a.ops = ops;
            a.up = at.anchor;
            a.off = at.off;
            a.index = index;
            a.found = code;
            a.kind = kind;
            return k;
        }

        // An element anchor moved to the element index, found now
        SGCL_INLINE_HOT void set(size_t k, size_t index, const void* place) noexcept {
            Anchor& a = _anchors.at(k);
            a.index = index;
            a.place = place;
            a.found = code;
        }

        // The place at (anchored), found again first when the program's
        // code ran since; null when what it lies in is gone (an element
        // past the count, an optional emptied, another alternative, a
        // held node no longer linked)
        SGCL_INLINE_HOT const void* place(AnchorAt at) {
            const Anchor& a = _anchors.at(at.anchor);
            if (a.found != code) [[unlikely]] {
                _find(at.anchor);
            }
            return a.place ? static_cast<const char*>(a.place) + at.off : nullptr;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _anchors.size();
        }

        // Where anchor k's step starts: what it was pushed at (a held walk
        // finds its container again by it, keeping no copy in its frame)
        SGCL_INLINE_HOT AnchorAt at_of(size_t k) noexcept {
            const Anchor& a = _anchors.at(k);
            return AnchorAt{a.up, a.off};
        }

        SGCL_INLINE_HOT void truncate(size_t n) noexcept {
            while (_anchors.size() > n) {
                _anchors.pop();
            }
        }

        // Whether a container is a program's own, neither the library's nor
        // std's (its count, its elements and its iteration the program's
        // code, pitfall 35; a fixed array never): the answer is a constant
        // of the type, and finding it reads the type's name, so the walk
        // keeps it for the last types it asked about (8 slots by the table's
        // address)
        SGCL_INLINE_HOT bool program_container(const ValueOps* ops) const noexcept {
            if (ops->kind == ValueKind::fixed) {
                return false;
            }
            const size_t k = (reinterpret_cast<uintptr_t>(ops) >> 4) & (ClassSlots - 1);
            if (_class_ops[k] != ops) [[unlikely]] {
                _class_program[k] = _program(ops);
                _class_ops[k] = ops;
            }
            return _class_program[k];
        }

    private:
        static constexpr size_t ClassSlots = 8;

        // The anchors up to k found again, from the outermost one in
        SGCL_API void _find(size_t k);
        SGCL_API static bool _program(const ValueOps* ops) noexcept;

        sgcl::detail::FrameStack<Anchor, 8> _anchors;
        mutable const ValueOps* _class_ops[ClassSlots] = {};
        mutable bool _class_program[ClassSlots] = {};
    };

    // A held walk's anchor (Anchors::Held) of the container at from,
    // pushed at at: its index answered. held_anchor: anchor k set to its
    // element, the anchors above it cut, its node and place noted, the
    // place answered. Out of line, so that a held walk's frame keeps none
    // of the anchors' registers (the depth on a small stack, DESIGN 1502)
    SGCL_API size_t held_push(Anchors& anchors, AnchorAt at, const void* from, const ValueOps* ops);
    SGCL_API const void* held_anchor(Anchors& anchors, size_t k, const void* node, const void* place) noexcept;

    // A place at at, its member at offset off from it
    SGCL_INLINE_HOT AnchorAt anchored_member(AnchorAt at, ptrdiff_t off) noexcept {
        return at.anchor == Anchors::None ? at : AnchorAt{at.anchor, at.off + off};
    }
}
