//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <cstddef>
#include <memory>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    // What the program's getters and value forms gave a call, by the place
    // each was asked at, so that none is asked twice at one (DESIGN 1656):
    // objects are read into classes once (GraphClasses) and compared after,
    // and a getter that makes its object anew would give the comparison
    // objects the reading never met. Made by a call that turns to classes or
    // may never see that it should, by a diff_fields that meets an object
    // again (GraphDiff::_resume) and for its texts (GraphText::part), and by
    // no other.
    //
    // A place is an address that stays the value's to the call's end: a
    // field, an element in its node or buffer, or what a getter gave (held).
    // Nothing is kept of a place that does not stay (GraphViews::kept).
    // The elements a walk gives at no place of their own (GraphViews::apart)
    // are copied once, and the copies' places kept here by the container's.
    //
    // Plain memory of one call, no tracked word in it: what the places lead
    // to is held by the call (GraphHeld). 32 bytes a slot, 43 to 85 a place
    class GraphGiven {
    public:
        struct Slot {
            const void* at = nullptr;       // the place,
            const void* of = nullptr;       // and what was asked there: the getter's or the form's MapperAccessor, the container's ValueOps
            const void* value = nullptr;    // the value given; the first copy; the copies' places (list)
            size_t count = 0;               // the copies'
        };

        GraphGiven() noexcept = default;
        GraphGiven(const GraphGiven&) = delete;
        GraphGiven& operator=(const GraphGiven&) = delete;

        // What was given there, or null
        const Slot* find(const void* at, const void* of) const noexcept;

        void add(const void* at, const void* of, const void* value, size_t count = 0);

        // n places (null), to be filled by the caller with its copies'
        const void** list(const void* at, const void* of, size_t n);

    private:
        size_t _slot(const void* at, const void* of) const noexcept;

        std::unique_ptr<Slot[]> _slots;
        size_t _cap = 0;
        size_t _n = 0;
        std::vector<std::unique_ptr<const void*[]>> _lists;
    };
}
