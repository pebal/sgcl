//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

// The special functions the distributions of statistics are made of
// (DESIGN 627), beside <cmath>'s erf, erfc, tgamma and lgamma: the inverse
// error functions, the regularized incomplete gamma and beta functions and
// their inverses, ln B(a, b), ψ (digamma) and ln(1 + x) - x. Double in,
// double out, never an exception: an argument outside the domain gives NaN,
// as <cmath>'s functions do, and NaN goes through.
//
// Accuracy (against mpmath at 50 digits on exact doubles; tests
// SpecialFunctions.*, the worst error seen printed by them): erf_inv and
// erfc_inv within 4 ulp (erfc_inv down to the least subnormal); log1pmx
// within 2 ulp; digamma within 8 ulp for x > 0, 1e-14 · max(1, |ψ|)
// absolute below 0. gamma_p, gamma_q and beta_inc: the smaller of the value
// F and its complement relative within 1e-14 + 4ε·|ln F| + 4ε·κ, κ = x f(x)
// / F the condition number of F at x (f the density: what one ulp of x moves
// F by; the |ln F| term the exponent of a tail like 1e-200 rounded), the
// larger within 2e-15 + 4ε·x f(x) absolute; for beta_inc with one shape at
// most 0.1 and the other below 10 the smaller may be the complement of the
// other side's, within 8ε absolute. Measured over shapes 1e-300 … 1e10 for
// the incomplete gamma, 1e-3 … 1e5 for the incomplete beta, and for two
// large shapes (s + s²/l ≥ 1e5, s and l the smaller and the larger: a
// uniform expansion in erfc) 1e5 … 1e30, where an exact x gives the
// smaller value within 1e-13 + 4ε·|ln F| (the binomial's n to 2^53). The inverses: F at the root within the same bound,
// the root within 16ε + 2·bound / κ relative (a root among the subnormal
// doubles within the larger of that and their spacing, 4.9e-324, the larger
// below 4.9e-312 at 1e-12; for a subnormal p also 2·4.9e-324 / (a p)
// relative, a the first shape; a root below the least double is 0).
// log_beta within 4e-15 relative (absolute near 0).
namespace sgcl::inline v1::math {
    // erf⁻¹(x) for x in [-1, 1] (±1: ±infinity)
    SGCL_API double erf_inv(double x) noexcept;

    // erfc⁻¹(x) for x in [0, 2] (0: +infinity, 2: -infinity); the small
    // values of x, down to the least double, at full precision
    SGCL_API double erfc_inv(double x) noexcept;

    // The regularized lower incomplete gamma function P(a, x) = γ(a, x) /
    // Γ(a), a > 0, x ≥ 0
    SGCL_API double gamma_p(double a, double x) noexcept;

    // The upper one Q(a, x) = 1 - P(a, x), accurate where P is near 1
    SGCL_API double gamma_q(double a, double x) noexcept;

    // x with P(a, x) = p, p in [0, 1]
    SGCL_API double gamma_p_inv(double a, double p) noexcept;

    // x with Q(a, x) = q, q in [0, 1]: the upper tail without the loss of
    // 1 - q
    SGCL_API double gamma_q_inv(double a, double q) noexcept;

    // The regularized incomplete beta function I_x(a, b), a, b > 0, x in
    // [0, 1]
    SGCL_API double beta_inc(double a, double b, double x) noexcept;

    // x with I_x(a, b) = p, p in [0, 1]
    SGCL_API double beta_inc_inv(double a, double b, double p) noexcept;

    // ln B(a, b) = ln Γ(a) + ln Γ(b) - ln Γ(a + b), a, b > 0, without the
    // cancellation of the three terms when a or b is large
    SGCL_API double log_beta(double a, double b) noexcept;

    // ψ(x) = Γ'(x) / Γ(x); NaN at the poles 0, -1, -2, …
    SGCL_API double digamma(double x) noexcept;

    // ln(1 + x) - x for x > -1 (-1: -infinity): the tails of the
    // distributions need it near 0, where the two terms cancel
    SGCL_API double log1pmx(double x) noexcept;
}
