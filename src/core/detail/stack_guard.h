//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): no public header reaches it
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

// The stack a thread has left (DESIGN 546 point 2, 549 point 2): the net
// under a recursion that cannot sensibly be made iterative. By the rule of
// DESIGN 545 input drives no recursion (documents are walked with explicit
// stacks, expressions run as code over stacks of their own); where a
// recursion remains, each level asks stack_low() and, when the stack left
// is under the reserve, ends with its depth error instead of going deeper.
// Not a count of levels: a level's frame differs between builds and
// compilers, the stack between threads (512 KB on macOS's threads other
// than the main one, 128 KB under musl, 8 MB on Linux's main thread), and a
// count fit for one is too many or too few for another.
//
//     bool _value(...) {
//         if (detail::stack_low()) {
//             return _fail(errc::depth_limit, ...);
//         }
//         ... recurse ...
//     }
//
// The bounds of the thread's stack come from the documented calls
// (os::thread_stack: pthread_get_stackaddr_np and pthread_get_stacksize_np
// on macOS, pthread_getattr_np and pthread_attr_getstack on Linux,
// GetCurrentThreadStackLimits on Windows), read once a thread, the first
// time it asks; the check itself is a subtraction of the frame's address.
// A thread whose bounds cannot be read is never stopped (stack_left gives
// SIZE_MAX), nor is a frame outside them: code run on another stack than
// the thread's own (a signal handler on sigaltstack, a fiber, a coroutine
// library's stack) is not this thread's stack to measure.
//
// Where the bounds are looser than the stack really usable:
// - Windows: the low limit is the end of the reservation, below the guard
//   page and the stack guarantee kept for the handling of an overflow
//   (SetThreadStackGuarantee; about 12 KB on x64 by default); the floor is
//   raised by the guarantee and two pages.
// - Linux, the main thread: pthread_getattr_np gives the stack the
//   resource limit allows, not counting the gap the kernel keeps below it
//   (stack_guard_gap, 1 MB by default) nor a mapping placed in that range
//   since; with `ulimit -s unlimited` it reports the limit it assumes. The
//   reserve covers the gap's guard page, not a mapping in the way.
// - macOS, the main thread: the size is the resource limit at the start of
//   the process; a setrlimit later does not move it.
//
// The reserve is what the deepest level may still use below the check: its
// own frame, what it calls (an allocation, an error's message, a parse of
// a piece), and the frames of the code around the recursion. 32 KB in
// optimized code, with assertions or without (the optimization decides, not
// NDEBUG, as for SGCL_INLINE_HOT, os.h; DESIGN 1650), 64 KB without
// optimization (each local in a slot of its own, nothing inlined); under a sanitizer 256 KB: ASan puts a red zone around each
// local whose address is taken and spills its checks, TSan and UBSan grow
// the frames too, and the runtime's own calls (a report, an interceptor)
// run on the same stack. SGCL_STACK_RESERVE sets another.
#if defined(__has_feature)
#if __has_feature(undefined_behavior_sanitizer)
#define SGCL_STACK_GUARD_UBSAN 1
#endif
#endif
#ifndef SGCL_STACK_RESERVE
#if defined(SGCL_ASAN) || defined(SGCL_TSAN) || defined(SGCL_STACK_GUARD_UBSAN)
#define SGCL_STACK_RESERVE (256 * 1024)
#elif defined(__OPTIMIZE__) || (defined(_MSC_VER) && !defined(__clang__) && defined(NDEBUG))
#define SGCL_STACK_RESERVE (32 * 1024)
#else
#define SGCL_STACK_RESERVE (64 * 1024)
#endif
#endif

namespace sgcl::inline v1::detail {
    inline constexpr size_t StackReserve = SGCL_STACK_RESERVE;

    // The lowest and the highest address of the thread's stack, 0 before
    // the thread first asks; a floor of 1 when the bounds are unknown. A
    // constant initializer: read without the guard of a thread_local with a
    // constructor
    SGCL_API extern thread_local constinit uintptr_t stack_floor;     // the lowest address usable
    SGCL_API extern thread_local constinit uintptr_t stack_bottom;    // the lowest of the stack (below the floor on Windows)
    SGCL_API extern thread_local constinit uintptr_t stack_ceiling;

    SGCL_API SGCL_NOINLINE uintptr_t read_stack_bounds() noexcept;

    // The address of the calling frame. Under ASan's detection of a use
    // after return a local may live on its fake stack, on the heap; the
    // frame's own address is on the thread's stack in every build
    SGCL_INLINE_HOT uintptr_t stack_here() noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
        return (uintptr_t)_AddressOfReturnAddress();
#else
        return (uintptr_t)__builtin_frame_address(0);
#endif
    }

    // The bytes of the thread's stack below the calling frame; SIZE_MAX
    // when the bounds are unknown or the frame is not within them (another
    // stack: sigaltstack, a fiber)
    SGCL_INLINE_HOT size_t stack_left() noexcept {
        uintptr_t lo = stack_floor;
        if (lo == 0) {
            lo = read_stack_bounds();
        }
        const uintptr_t here = stack_here();
        if (lo == 1 || here < stack_bottom || here >= stack_ceiling) {
            return SIZE_MAX;
        }
        return here > lo ? size_t(here - lo) : 0;
    }

    // The size of the thread's stack, 0 when unknown
    SGCL_API size_t stack_size() noexcept;

    // Whether the stack left is under `reserve`: the recursion stops here
    SGCL_INLINE_HOT bool stack_low(size_t reserve = StackReserve) noexcept {
        return stack_left() < reserve;
    }
}
