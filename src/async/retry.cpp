//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/retry.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/retry.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif

namespace sgcl::inline v1::async {
    namespace detail {
        duration retry_delay(const retry_policy& p, size_t n, duration previous, double u) noexcept {
            double cap = (double)p.max_delay.nanoseconds();
            double first = (double)p.initial.nanoseconds();
            if (cap < 0) {
                cap = 0;
            }
            if (first < 0) {
                first = 0;
            }
            double ns;
            if (p.jitter == async::jitter::decorrelated) {
                double hi = 3 * (double)previous.nanoseconds();
                ns = hi > first ? first + u * (hi - first) : first;
            } else {
                double m = p.multiplier > 1 ? p.multiplier : 1;
                double v = first > 0 ? first * std::pow(m, (double)(n - 1)) : 0;   // inf past the double's range: capped below (0 * inf would be NaN)
                if (!(v < cap)) {
                    v = cap;
                }
                switch (p.jitter) {
                    case async::jitter::none: ns = v; break;
                    case async::jitter::full: ns = u * v; break;
                    case async::jitter::equal: ns = v / 2 + u * (v / 2); break;
                    default: ns = v; break;
                }
            }
            return retry_capped(p, ns, cap);
        }
    }
}

namespace sgcl::inline v1::async {
    namespace detail {
        double retry_uniform() noexcept {
#if SGCL_SIMULATION
            if (sim::detail::running()) [[unlikely]] {
                return sim::detail::draw_retry();
            }
#endif
            static thread_local uint64_t x = (uint64_t)(uintptr_t)&x ^ (uint64_t)std::chrono::steady_clock::now().time_since_epoch().count();
            uint64_t z = (x += 0x9e3779b97f4a7c15ull);
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
            z ^= z >> 31;
            return (double)(z >> 11) * 0x1.0p-53;
        }

        auto RetryState::next(const retry_policy& p) -> optional<duration> {
            if (p.attempts != 0 && n >= p.attempts) {
                return nullopt;
            }
            if (v < 0) {
                v = p.initial.nanoseconds() > 0 ? (double)p.initial.nanoseconds() : 0;
                previous = p.initial;
            }
            double cap = p.max_delay.nanoseconds() > 0 ? (double)p.max_delay.nanoseconds() : 0;
            double ns;
            if (p.jitter == async::jitter::decorrelated) {
                double first = p.initial.nanoseconds() > 0 ? (double)p.initial.nanoseconds() : 0;
                double hi = 3 * (double)previous.nanoseconds();
                ns = hi > first ? first + retry_uniform() * (hi - first) : first;
            } else {
                double e = v < cap ? v : cap;
                switch (p.jitter) {
                    case async::jitter::full: ns = e > 0 ? retry_uniform() * e : 0; break;
                    case async::jitter::equal: ns = e > 0 ? e / 2 + retry_uniform() * (e / 2) : 0; break;
                    default: ns = e; break;
                }
                if (v > 0 && v < cap) {   // a zero first wait stays zero (0 * inf would be NaN, and NaN < cap false: the cap)
                    v *= p.multiplier > 1 ? p.multiplier : 1;
                }
            }
            duration d = retry_capped(p, ns, cap);
            previous = d;
            if (p.max_elapsed > duration::zero() && duration(clock::now() - start) + d > p.max_elapsed) {
                return nullopt;
            }
            return d;
        }
    }
}
