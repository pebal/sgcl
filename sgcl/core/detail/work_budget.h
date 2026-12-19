//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>

#include <cstdint>

// The work an algorithm that is superlinear by nature may do on one input
// (DESIGN 540, the audit's groups (c) and (l)): a CSS selector matched
// against a tree, an XPath, a JSONPath, a diff, a recurrence rule, a
// template's render. Such a call gets a budget of steps (or of nodes or
// bytes made) proportional to the size of its input, spends it as it
// works, and stops with too_large once it is gone: an input of kilobytes
// cannot then hold a thread for minutes. The budget is charged where the
// work grows (a node visited, a step of a search, an entry made), in
// batches where the loop allows, never per byte of a linear pass.
//
//     WorkBudget budget = WorkBudget::for_input(text.size());
//     while (...) {
//         if (!budget.spend()) {
//             return _fail(errc::too_large, ...);
//         }
//         ...
//     }
namespace sgcl::inline v1::detail {
    class WorkBudget {
    public:
        static constexpr uint64_t PerUnit = 64;           // the default steps for a byte (an element) of input
        static constexpr uint64_t Floor = 1u << 20;       // the default least budget, for a short input

        // A budget of `steps`
        constexpr explicit WorkBudget(uint64_t steps) noexcept
        : _left(steps) {
        }

        // A budget proportional to an input of `units` bytes (elements):
        // units·per_unit steps, never fewer than `floor`, UINT64_MAX when
        // the product does not fit
        static constexpr WorkBudget for_input(uint64_t units, uint64_t per_unit = PerUnit, uint64_t floor = Floor) noexcept {
            uint64_t steps;
            if (__builtin_mul_overflow(units, per_unit, &steps)) {
                steps = UINT64_MAX;
            }
            return WorkBudget(steps < floor ? floor : steps);
        }

        // `steps` spent: true while the budget lasts, false once a spend
        // has gone past it (and on every spend after: the budget stays
        // spent). A budget of n allows n steps exactly.
        SGCL_INLINE_HOT constexpr bool spend(uint64_t steps = 1) noexcept {
            const bool ok = steps <= _left;
            _left -= ok ? steps : _left;
            _over |= !ok;
            return !_over;
        }

        // Whether a spend went past the budget
        SGCL_INLINE_HOT constexpr bool exhausted() const noexcept {
            return _over;
        }

        // The steps left
        SGCL_INLINE_HOT constexpr uint64_t left() const noexcept {
            return _left;
        }

    private:
        uint64_t _left;
        bool _over = false;
    };
}
