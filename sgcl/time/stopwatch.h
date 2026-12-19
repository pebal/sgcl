//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>

#include <concepts>
#include <functional>
#include <type_traits>

namespace sgcl::inline v1::time {
    // The time elapsed since a start, on the monotonic clock of the
    // library (sgcl::clock): a change of the system's wall clock does not
    // move it, and a test's manual_clock does, so that code measuring
    // itself is tested with no real waiting. Go keeps such a reading
    // inside every time.Time; here it has a name of its own, and a date
    // and time stays a plain value.
    class stopwatch {
    public:
        // Started at once
        SGCL_INLINE_HOT stopwatch() noexcept
        : _start(clock::now()) {
        }

        SGCL_INLINE_HOT duration elapsed() const noexcept {
            return clock::now() - _start;
        }

        // What had elapsed, and a new start from now
        SGCL_INLINE_HOT duration restart() noexcept {
            time_point now = clock::now();
            duration elapsed = now - _start;
            _start = now;
            return elapsed;
        }

        // How long f takes, on the same clock: `auto d =
        // time::stopwatch::measure([&] { build_index(); });`. What f returns is
        // dropped; what it throws goes through, unmeasured
        template<class F>
            requires std::invocable<F&>
        SGCL_INLINE_HOT static duration measure(F&& f) noexcept(std::is_nothrow_invocable_v<F&>) {
            stopwatch sw;
            (void)std::invoke(f);
            return sw.elapsed();
        }

    private:
        time_point _start;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::time::stopwatch) == 8);
    static_assert(alignof(sgcl::time::stopwatch) == 8);
}
#endif
// ABI layout end
