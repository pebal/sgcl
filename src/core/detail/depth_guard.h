//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>

// A recursion whose depth the input chooses (DESIGN 540, the audit's group
// (d)): nested arrays, a JSONPath, a plural rule, the references of a
// thread of mails. Each level is a frame on the stack, and the stack of a
// thread other than the main one is 512 KB on macOS (the async workers',
// the blocking pool's, a std::thread's), so an input of a few kilobytes
// nested deep enough ends the process. The rule: a recursion driven by
// input either is iterative or holds a DepthGuard with a budget derived
// from the size of its frame, and its depth past the budget is an error
// (depth_limit; unsupported_value for a cycle), never a result silently
// cut short.
//
//     uint32_t _depth = 0;                    // in the parser's state
//     bool _value(...) {
//         DepthGuard guard(_depth);           // InputDepthBudget levels
//         if (!guard) {
//             return _fail(errc::depth_limit, ...);
//         }
//         ... recurse ...
//     }
//
// A recursion with a large frame takes depth_budget(frame bytes) instead
// of the default, or moves its big locals to the heap, one block a level.
// Functions that call one another (a value, an array, an object) hold
// guards on one counter, so the budget is of the whole nesting; a second
// recursion started inside the first (a nested parser) has the levels
// left, or a budget of its own sized for both. The budget is the same in
// every build (a Debug frame is larger, and half the stack is left for it),
// so that what an input is accepted with does not depend on the build.
// A constant, not a setting of the build: the library's parsers count on
// one budget (DESIGN 573). A private header since DESIGN 1650: no inline
// code of a program counts its levels so.
namespace sgcl::inline v1::detail {
    inline constexpr size_t InputStackBytes = 512 * 1024;   // the stack a recursion over input may count on

    // The levels a recursion of `frame_bytes` a level may go to: half the
    // stack, the other half left to the code around it and to what the
    // deepest level calls; at least 1
    SGCL_INLINE_HOT constexpr uint32_t depth_budget(size_t frame_bytes) noexcept {
        const size_t levels = InputStackBytes / 2 / (frame_bytes ? frame_bytes : 1);
        return levels == 0 ? 1 : levels > UINT32_MAX ? UINT32_MAX : uint32_t(levels);
    }

    // The default: frames of at most 1 KB, 256 levels on a 512 KB stack
    inline constexpr uint32_t InputDepthBudget = depth_budget(1024);

    // One level of a recursion: counts it in `depth` while the guard
    // lives; false (operator bool) when the level is past `limit`, the
    // caller then returns its error without going deeper. The count goes
    // down again when the guard ends, on an error path as well.
    class DepthGuard {
    public:
        SGCL_INLINE_HOT explicit DepthGuard(uint32_t& depth, uint32_t limit = InputDepthBudget) noexcept
        : _depth(depth)
        , _ok(++depth <= limit) {
        }

        SGCL_INLINE_HOT ~DepthGuard() {
            --_depth;
        }

        DepthGuard(const DepthGuard&) = delete;
        DepthGuard& operator=(const DepthGuard&) = delete;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _ok;
        }

    private:
        uint32_t& _depth;
        bool _ok;
    };
}
