//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/ticks.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/ticks.h>

#include <chrono>
#include <cstdint>

namespace sgcl::inline v1::detail {
    namespace ticks_detail {
        uint64_t steady_nanoseconds() noexcept {
            return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
        }
    }

    uint64_t cpu_ticks() noexcept {
#if defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
        uint64_t t;
        __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t));
        return t;
#elif defined(__x86_64__) || defined(_M_X64)
        if (ticks_detail::tsc_per_second()) [[likely]] {
            return __rdtsc();
        }
        return ticks_detail::steady_nanoseconds();
#else
        return ticks_detail::steady_nanoseconds();
#endif
    }
}
