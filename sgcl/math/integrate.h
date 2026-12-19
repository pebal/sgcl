//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/aliases.h>   // span
#include <sgcl/math/error.h>
#include <sgcl/math/matrix.h>

#include <cstdint>

// Integrals and ordinary differential equations (DESIGN 627).
//
// integrate: adaptive 21-point Gauss–Kronrod quadrature (the interval of
// the largest error bisected, in a heap of at most max_intervals of 40
// bytes each, grown by doubling as the bisections need it), Wynn's ε-algorithm over the estimates at the depths the
// bisection reaches (the idea of QUADPACK's QAGS: an end-point singularity
// like 1/√x converges); an infinite end by the substitution x = a + t/(1-t)
// (both: x = t/(1-t²)). integrate_singular: the tanh–sinh rule (Takahasi
// and Mori), its nodes crowding at both ends at a double exponential rate,
// for integrands singular at an end; levels of halved steps until two
// agree, at most 12.
//
// solve_ode: the explicit Runge–Kutta pair of Dormand and Prince of
// orders 5 and 4 with the step controlled by the local error (Hairer,
// Nørsett and Wanner, Solving ODEs I, II.4) and the solution at the
// requested times by the pair's continuous extension of order 4 (II.6):
// the steps are not cut to land on them.
//
// Each run is bounded by its options (intervals, levels, steps); the
// function returning NaN or infinity, or a bound reached before the
// tolerance, is a math::error (error.h) naming it by its code and
// sentence. The callables may throw: the
// exception goes through, nothing leaks.
namespace sgcl::inline v1::math {
    struct integral {
        double value = 0;
        double error = 0;          // the estimate of |value - the integral|
        uint32_t evaluations = 0;
    };

    struct quad_options {
        double abs_tolerance = 1e-10;
        double rel_tolerance = 1e-10;   // met when error ≤ max(abs_tolerance, rel_tolerance·|value|)
        uint32_t max_intervals = 1000;
    };

    SGCL_API expected<integral, error> integrate(const function<double(double)>& f, double a, double b, const quad_options& o = {});

    SGCL_API expected<integral, error> integrate_singular(const function<double(double)>& f, double a, double b, const quad_options& o = {});

    struct ode_options {
        double rel_tolerance = 1e-6;
        double abs_tolerance = 1e-9;
        double first_step = 0;     // 0: chosen from the problem (Hairer's estimate)
        double max_step = 0;       // 0: the span of the times
        uint64_t max_steps = 100000;
    };

    // dy = f(t, y), y and dy of y0's size
    using ode_function = function<void(double t, span<const double> y, span<double> dy)>;

    // The solution at each of the times (ascending or descending; times[0]
    // the start, where y = y0): row i the state at times[i], one column a
    // component
    SGCL_API expected<matrix, error> solve_ode(const ode_function& f, span<const double> y0, span<const double> times,
                                                const ode_options& o = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::integral) == 24);
    static_assert(alignof(sgcl::math::integral) == 8);
    static_assert(offsetof(sgcl::math::integral, value) == 0);
    static_assert(offsetof(sgcl::math::integral, error) == 8);
    static_assert(offsetof(sgcl::math::integral, evaluations) == 16);
    static_assert(sizeof(sgcl::math::quad_options) == 24);
    static_assert(alignof(sgcl::math::quad_options) == 8);
    static_assert(offsetof(sgcl::math::quad_options, abs_tolerance) == 0);
    static_assert(offsetof(sgcl::math::quad_options, rel_tolerance) == 8);
    static_assert(offsetof(sgcl::math::quad_options, max_intervals) == 16);
    static_assert(sizeof(sgcl::math::ode_options) == 40);
    static_assert(alignof(sgcl::math::ode_options) == 8);
    static_assert(offsetof(sgcl::math::ode_options, rel_tolerance) == 0);
    static_assert(offsetof(sgcl::math::ode_options, abs_tolerance) == 8);
    static_assert(offsetof(sgcl::math::ode_options, first_step) == 16);
    static_assert(offsetof(sgcl::math::ode_options, max_step) == 24);
    static_assert(offsetof(sgcl::math::ode_options, max_steps) == 32);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
