//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/error.h>
#include <sgcl/math/matrix.h>   // IWYU pragma: export (API: a jacobian's view, its operators come with it, DESIGN 1015)

#include <cstddef>
#include <cstdint>

// Roots and minima (DESIGN 627): a root of a function of one variable in a
// bracket (bisection with inverse quadratic and secant steps) or from a
// start (Newton's, kept in the bracket its steps find), a minimum in an
// interval (golden section with parabolic steps), and minima of functions of many variables: the
// Nelder–Mead simplex (no derivatives), L-BFGS (a gradient; a strong
// Wolfe line search) and Levenberg–Marquardt for least squares
// (residuals and, optionally, their Jacobian).
//
// Every method is bounded by its options: iterations and evaluations of
// the function. What the numbers decide — no sign change in the bracket, a
// NaN from the function, no convergence within the bounds of a root or a
// one-variable minimum — is an expected with a math::error (error.h), its
// code and its sentence; the solvers of many
// variables return their best point with converged false when the bounds
// end the run, and an error only for a NaN or input of the wrong size. The
// callables may throw: the exception goes through, nothing leaks.
namespace sgcl::inline v1::math {
    struct solve_options {
        double tolerance = 1e-12;          // absolute, on x (relative ε·|x| added)
        uint32_t max_iterations = 200;
    };

    // A root of f in [a, b], f(a) and f(b) of opposite signs (or one of
    // them 0): interpolation steps (inverse quadratic, secant) inside a
    // bracket kept at every step, with forced bisections when it does not
    // shrink; within tolerance + 2ε|x| of a root, at most
    // max_iterations + 2 calls of f, else an error
    SGCL_API expected<double, error> find_root(const function<double(double)>& f, double a, double b, const solve_options& o = {});

    // A root of f by Newton's iteration from x0 with the derivative df; once
    // two points of opposite signs are seen, a step that leaves their
    // bracket is a bisection instead. A zero derivative outside a bracket,
    // or no convergence: an error
    SGCL_API expected<double, error> newton(const function<double(double)>& f, const function<double(double)>& df, double x0,
                                             const solve_options& o = {});

    struct minimum {
        double x = 0;
        double value = 0;
        uint32_t iterations = 0;
    };

    // A local minimum of f in [a, b] (the bounds in either order): parabolic
    // steps inside the interval, with golden section steps when it does not
    // shrink; the position within 2(√ε|x| + tolerance/2), at most
    // max_iterations + 1 calls of f, else an error
    SGCL_API expected<minimum, error> minimize(const function<double(double)>& f, double a, double b, const solve_options& o = {});

    struct optimize_options {
        double tolerance = 1e-8;           // see each method
        uint32_t max_iterations = 1000;
        uint32_t max_evaluations = 0;      // 0: 200 per variable (at least 200); levenberg_marquardt: see there
    };

    struct optimum {
        vector<double> x;
        double value = 0;
        uint32_t iterations = 0;
        uint32_t evaluations = 0;          // of the function (a gradient's call with it counted once)
        bool converged = false;
    };

    using objective = function<double(span<const double> x)>;
    using gradient = function<void(span<const double> x, span<double> g)>;
    using residuals = function<void(span<const double> x, span<double> r)>;
    using jacobian = function<void(span<const double> x, const mdslice<double, 2>& j)>;

    // Nelder–Mead (1965) with the standard coefficients (reflection 1,
    // expansion 2, contraction ½, shrink ½), the start's simplex of steps of
    // 5 % of each coordinate (0.00025 for a zero one). Converged: the
    // simplex within tolerance in x and in the values
    SGCL_API expected<optimum, error> nelder_mead(const objective& f, span<const double> x0, const optimize_options& o = {});

    // L-BFGS (Nocedal 1980) of the last 10 pairs; each step's length meets
    // the strong Wolfe conditions (sufficient decrease 1e-4, curvature
    // 0.9): steps growing threefold until a minimizer is bracketed, then
    // the interval narrowed by safeguarded cubic interpolation. Converged:
    // ‖g‖∞ ≤ tolerance · max(1, |f(x0)|)
    SGCL_API expected<optimum, error> lbfgs(const objective& f, const gradient& g, span<const double> x0, const optimize_options& o = {});

    // Nonlinear least squares: x minimizing ½ Σ r_i(x)² of m residuals, by
    // Levenberg–Marquardt with Moré's scaling (1978), each step the least
    // squares solution of [J D⁻¹; √λ I] u = [-r; 0] by QR (δ = D⁻¹u, D the
    // largest column norms of J seen). No Jacobian: forward differences of
    // steps √ε·|x_i| (√ε for a zero x_i). A trial point whose residuals are
    // NaN or infinite is a rejected step (λ grows); NaN at the start is an
    // error. value is ½ Σ r². Converged: the largest cosine between r and a
    // column of J at most tolerance (|J_iᵀr| ≤ tolerance·‖J_i‖‖r‖, free of
    // the residuals' units), or r = 0; the step test ‖Dδ‖ ≤ tolerance·(‖Dx‖ +
    // tolerance·‖D‖) and the cost's relative decrease below tolerance² stop
    // the run only at a step near Gauss–Newton's (λ ≤ 1), and report it
    // converged only where the cosine is at most √tolerance or ‖r‖ fell to
    // √ε of its start (a zero-residual problem): a run stopped elsewhere, or
    // by the caps, reports converged false. max_evaluations 0: 200·(n + 1)
    // residual calls, times n + 1 without a Jacobian (each step's
    // differences counted)
    SGCL_API expected<optimum, error> levenberg_marquardt(const residuals& r, size_t m, span<const double> x0,
                                                           const optimize_options& o = {}, const jacobian& j = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::solve_options) == 16);
    static_assert(alignof(sgcl::math::solve_options) == 8);
    static_assert(offsetof(sgcl::math::solve_options, tolerance) == 0);
    static_assert(offsetof(sgcl::math::solve_options, max_iterations) == 8);
    static_assert(sizeof(sgcl::math::minimum) == 24);
    static_assert(alignof(sgcl::math::minimum) == 8);
    static_assert(offsetof(sgcl::math::minimum, x) == 0);
    static_assert(offsetof(sgcl::math::minimum, value) == 8);
    static_assert(offsetof(sgcl::math::minimum, iterations) == 16);
    static_assert(sizeof(sgcl::math::optimize_options) == 16);
    static_assert(alignof(sgcl::math::optimize_options) == 8);
    static_assert(offsetof(sgcl::math::optimize_options, tolerance) == 0);
    static_assert(offsetof(sgcl::math::optimize_options, max_iterations) == 8);
    static_assert(offsetof(sgcl::math::optimize_options, max_evaluations) == 12);
    static_assert(sizeof(sgcl::math::optimum) == 48);
    static_assert(alignof(sgcl::math::optimum) == 8);
    static_assert(offsetof(sgcl::math::optimum, x) == 0);
    static_assert(offsetof(sgcl::math::optimum, value) == 24);
    static_assert(offsetof(sgcl::math::optimum, iterations) == 32);
    static_assert(offsetof(sgcl::math::optimum, evaluations) == 36);
    static_assert(offsetof(sgcl::math::optimum, converged) == 40);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
