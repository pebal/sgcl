//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the pieces of the special
// functions (special.cpp) the distributions and tests use too
#include <sgcl/core/detail/os.h>

#include <cmath>
#include <limits>

namespace sgcl::inline v1::math::detail {
    constexpr double SpecialNaN = std::numeric_limits<double>::quiet_NaN();
    constexpr double SpecialInf = std::numeric_limits<double>::infinity();
    constexpr double HalfLog2Pi = 0.91893853320467274178032973640561764;   // ½ ln 2π

    // Φ⁻¹(p) outside the center (|p - ½| > 0.425), and NaN, 0, 1
    double ndtri_outer(double p) noexcept;

    // the center's coefficients, numerator and denominator interleaved
    // (p0, q0, p1, q1, …): read from memory by pairs where ndtri is
    // inlined (as immediates each would cost five instructions)
    extern const double ndtri_center_pq[16];

    // Φ⁻¹(p), the standard normal quantile, p in [0, 1]: the center's
    // rational function inline (one call layer less on the common path;
    // a NaN fails the test and goes to ndtri_outer)
    SGCL_INLINE_HOT double ndtri(double p) noexcept {
        const double q = p - 0.5;
        if (std::fabs(q) <= 0.425) {
            const double r = 0.180625 - q * q;
            const double* c = ndtri_center_pq;
            double num = c[14], den = c[15];
            for (int i = 6; i >= 0; --i) {
                num = num * r + c[2 * i];
                den = den * r + c[2 * i + 1];
            }
            return q * num / den;
        }
        return ndtri_outer(p);
    }

    // ½ erfc(t + d): t + d an argument known to more than a double (d a
    // correction far below t's last bit), the tail relative to its own
    // size, as erfc gives it at t
    double half_erfc(double t, double d) noexcept;

    // Φ(z) and 1 - Φ(z), the argument's rounding of z / √2 corrected
    double normal_cdf(double z) noexcept;
    double normal_sf(double z) noexcept;

    // ln Γ(a) - ((a - ½) ln a - a + ½ ln 2π), Stirling's correction, a > 0
    double stirling_correction(double a) noexcept;

    // ln Γ(1 + a), accurate near a = 0
    double lgamma1p(double a) noexcept;

    // x^a e^-x / Γ(a)
    double gamma_prefix(double a, double x) noexcept;

    // P(a, x) and Q(a, x), each accurate (the one below ½ relative)
    struct GammaPQ {
        double p, q;
    };
    GammaPQ gamma_pq(double a, double x) noexcept;

    // x with P = p (lower) or Q = q (upper); p + q = 1, the given one exact
    double gamma_inverse(double a, double p, double q) noexcept;

    // x^a y^b / B(a, b), y = 1 - x given as accurately as x
    double beta_prefix(double a, double b, double x, double y) noexcept;

    // I_x(a, b) and 1 - I_x(a, b) of x and y = 1 - x (each given as it is
    // known: the t and F distributions have both to full precision)
    struct BetaPair {
        double i, complement;
    };
    BetaPair beta_pair(double a, double b, double x, double y) noexcept;

    // x and y = 1 - x with I_x(a, b) = p, 1 - I_x(a, b) = q (p + q = 1, the
    // smaller of the two given exactly)
    struct BetaRoot {
        double x, y;
    };
    BetaRoot beta_inverse(double a, double b, double p, double q) noexcept;

    // x ln(x / m) + m - x (Loader's deviance term), x ≥ 0, m > 0
    double deviance(double x, double m) noexcept;
    // the same with x - m given (formed exactly by the caller: m may be a
    // rounded product whose own error would dominate x - m)
    double deviance(double x, double m, double diff) noexcept;
}
