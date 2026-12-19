//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of stack_guard.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/os.h>
#include <src/core/detail/stack_guard.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::detail {
    constinit thread_local uintptr_t stack_floor = 0;

    constinit thread_local uintptr_t stack_bottom = 0;

    constinit thread_local uintptr_t stack_ceiling = 0;

    SGCL_NOINLINE uintptr_t read_stack_bounds() noexcept {
        uintptr_t lo = 0, hi = 0;
        bool known = os::thread_stack(lo, hi);
        const uintptr_t bottom = lo;
#if defined(_WIN32)
        // above the guard page and the guarantee (the size asked with 0)
        ULONG guarantee = 0;
        if (known && ::SetThreadStackGuarantee(&guarantee)) {
            lo += uintptr_t(guarantee) + 2 * os::page_size();
        }
#endif
        if (known && lo > 1 && hi > lo) {
            stack_floor = lo;
            stack_bottom = bottom;
            stack_ceiling = hi;
        } else {
            stack_floor = 1;
            stack_ceiling = 0;
        }
        return stack_floor;
    }

    size_t stack_size() noexcept {
        if (stack_floor == 0) {
            read_stack_bounds();
        }
        return stack_floor > 1 ? size_t(stack_ceiling - stack_floor) : 0;
    }
}
