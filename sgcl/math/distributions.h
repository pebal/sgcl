//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/math/family.h>

#include <cstdint>

// Probability distributions (DESIGN 627): the density (or for the
// discrete ones the mass), the distribution function and its complement,
// their inverses, the moments and a draw from a math::random, for the
// normal, lognormal, uniform, exponential, gamma, beta, χ², Student's t,
// Fisher's F, binomial and Poisson distributions.
//
// Each is a small value of its parameters, checked once in the
// constructor (std::invalid_argument for a parameter outside its domain,
// NaN or infinite); its functions never throw. sf(x) = 1 - cdf(x) is
// computed on its own, so that a tail far out keeps its relative
// precision (sf of the normal at 30 is 4.9e-198, not 0), and isf(q) is the
// inverse of sf: quantile(1e-300) and isf(1e-300) are both full precision.
// A probability outside [0, 1] or NaN gives NaN. The discrete quantile is
// the least k with cdf(k) ≥ p; isf the least k with sf(k) ≤ q.
//
// Accuracy (against mpmath at 50 digits; tests Distributions.*): the
// standard normal's quantile within 4 ulp; cdf and sf relative within
// 1e-13 + 4ε·|ln F| + 4ε·κ, κ = |x| f(x) / F (the normal's tails to 1e-300
// at a few ulp), the density within 1e-13 + 4ε·|x (ln f)'(x)|, quantile and
// isf within 1e-12 relative over the tested parameters (a gamma's or a
// beta's root among the subnormal doubles within the larger of that and
// their spacing, 4.9e-324, and for a subnormal p of 2·4.9e-324 / (a p)
// relative, a the first shape); the binomial and
// Poisson cdf and sf within 1e-13 + 4ε·|ln F| + 8ε·p ∂F/∂p / F, pmf within
// 1e-13 + 4ε·|ln pmf|, n to 2^53. A location and scale add the rounding of
// mean + sd·z.
namespace sgcl::inline v1::math {
    class random;

    // Normal (Gaussian) of a mean and a standard deviation > 0
    class normal {
    public:
        using families = sgcl::families<family::distribution>;

        SGCL_API explicit normal(double mean = 0, double sd = 1);

        SGCL_INLINE_HOT double mean() const noexcept {
            return _mean;
        }

        SGCL_INLINE_HOT double sd() const noexcept {
            return _sd;
        }

        SGCL_API double variance() const noexcept;
        SGCL_API double pdf(double x) const noexcept;
        SGCL_API double log_pdf(double x) const noexcept;
        SGCL_API double cdf(double x) const noexcept;
        SGCL_API double sf(double x) const noexcept;
        SGCL_API double quantile(double p) const noexcept;
        SGCL_API double isf(double q) const noexcept;
        SGCL_API double sample(random& r) const noexcept;

    private:
        double _mean;
        double _sd;
    };

    // e^X of X normal(mu, sigma): its logarithm's mean and deviation
    class lognormal {
    public:
        using families = sgcl::families<family::distribution>;

        SGCL_API explicit lognormal(double mu = 0, double sigma = 1);

        SGCL_INLINE_HOT double mu() const noexcept {
            return _mu;
        }

        SGCL_INLINE_HOT double sigma() const noexcept {
            return _sigma;
        }

        SGCL_API double mean() const noexcept;
        SGCL_API double variance() const noexcept;
        SGCL_API double pdf(double x) const noexcept;
        SGCL_API double log_pdf(double x) const noexcept;
        SGCL_API double cdf(double x) const noexcept;
        SGCL_API double sf(double x) const noexcept;
        SGCL_API double quantile(double p) const noexcept;
        SGCL_API double isf(double q) const noexcept;
        SGCL_API double sample(random& r) const noexcept;

    private:
        double _mu;
        double _sigma;
    };

    // Continuous uniform on [lower, upper], lower < upper
    class uniform {
    public:
        using families = sgcl::families<family::distribution>;

        SGCL_API explicit uniform(double lower = 0, double upper = 1);

        SGCL_INLINE_HOT double lower() const noexcept {
            return _lower;
        }

        SGCL_INLINE_HOT double upper() const noexcept {
            return _upper;
        }

        SGCL_API double mean() const noexcept;
        SGCL_API double variance() const noexcept;
        SGCL_API double pdf(double x) const noexcept;
        SGCL_API double log_pdf(double x) const noexcept;
        SGCL_API double cdf(double x) const noexcept;
        SGCL_API double sf(double x) const noexcept;
        SGCL_API double quantile(double p) const noexcept;
        SGCL_API double isf(double q) const noexcept;
        SGCL_API double sample(random& r) const noexcept;

    private:
        double _lower;
        double _upper;
    };

    // Exponential of a rate > 0 (the mean is 1 / rate)
    class exponential {
    public:
        using families = sgcl::families<family::distribution>;

        SGCL_API explicit exponential(double rate = 1);

        SGCL_INLINE_HOT double rate() const noexcept {
            return _rate;
        }

        SGCL_API double mean() const noexcept;
        SGCL_API double variance() const noexcept;
        SGCL_API double pdf(double x) const noexcept;
        SGCL_API double log_pdf(double x) const noexcept;
        SGCL_API double cdf(double x) const noexcept;
        SGCL_API double sf(double x) const noexcept;
        SGCL_API double quantile(double p) const noexcept;
        SGCL_API double isf(double q) const noexcept;
        SGCL_API double sample(random& r) const noexcept;

    private:
        double _rate;
    };

    // Gamma of a shape k > 0 and a scale θ > 0 (std::tgamma's name is taken)
    class gamma_dist {
    public:
        using families = sgcl::families<family::distribution>;

        SGCL_API explicit gamma_dist(double shape, double scale = 1);

        SGCL_INLINE_HOT double shape() const noexcept {
            return _shape;
        }

        SGCL_INLINE_HOT double scale() const noexcept {
            return _scale;
        }

        SGCL_API double mean() const noexcept;
        SGCL_API double variance() const noexcept;
        SGCL_API double pdf(double x) const noexcept;
        SGCL_API double log_pdf(double x) const noexcept;
        SGCL_API double cdf(double x) const noexcept;
        SGCL_API double sf(double x) const noexcept;
        SGCL_API double quantile(double p) const noexcept;
        SGCL_API double isf(double q) const noexcept;
        SGCL_API double sample(random& r) const noexcept;

    private:
        double _shape;
        double _scale;
    };

    // Beta of a > 0 and b > 0 on [0, 1] (std::beta's name is taken)
    class beta_dist {
    public:
        using families = sgcl::families<family::distribution>;

        SGCL_API beta_dist(double a, double b);

        SGCL_INLINE_HOT double a() const noexcept {
            return _a;
        }

        SGCL_INLINE_HOT double b() const noexcept {
            return _b;
        }

        SGCL_API double mean() const noexcept;
        SGCL_API double variance() const noexcept;
        SGCL_API double pdf(double x) const noexcept;
        SGCL_API double log_pdf(double x) const noexcept;
        SGCL_API double cdf(double x) const noexcept;
        SGCL_API double sf(double x) const noexcept;
        SGCL_API double quantile(double p) const noexcept;
        SGCL_API double isf(double q) const noexcept;
        SGCL_API double sample(random& r) const noexcept;

    private:
        double _a;
        double _b;
    };

    // χ² of df > 0 degrees of freedom
    class chi_squared {
    public:
        using families = sgcl::families<family::distribution>;

        SGCL_API explicit chi_squared(double df);

        SGCL_INLINE_HOT double df() const noexcept {
            return _df;
        }

        SGCL_API double mean() const noexcept;
        SGCL_API double variance() const noexcept;
        SGCL_API double pdf(double x) const noexcept;
        SGCL_API double log_pdf(double x) const noexcept;
        SGCL_API double cdf(double x) const noexcept;
        SGCL_API double sf(double x) const noexcept;
        SGCL_API double quantile(double p) const noexcept;
        SGCL_API double isf(double q) const noexcept;
        SGCL_API double sample(random& r) const noexcept;

    private:
        double _df;
    };

    // Student's t of df > 0 degrees of freedom; the mean is NaN for df ≤ 1,
    // the variance infinite for 1 < df ≤ 2 and NaN for df ≤ 1
    class student_t {
    public:
        using families = sgcl::families<family::distribution>;

        SGCL_API explicit student_t(double df);

        SGCL_INLINE_HOT double df() const noexcept {
            return _df;
        }

        SGCL_API double mean() const noexcept;
        SGCL_API double variance() const noexcept;
        SGCL_API double pdf(double x) const noexcept;
        SGCL_API double log_pdf(double x) const noexcept;
        SGCL_API double cdf(double x) const noexcept;
        SGCL_API double sf(double x) const noexcept;
        SGCL_API double quantile(double p) const noexcept;
        SGCL_API double isf(double q) const noexcept;
        SGCL_API double sample(random& r) const noexcept;

    private:
        double _df;
    };

    // Fisher's F of df1 > 0 and df2 > 0; the mean is NaN for df2 ≤ 2, the
    // variance NaN for df2 ≤ 4
    class fisher_f {
    public:
        using families = sgcl::families<family::distribution>;

        SGCL_API fisher_f(double df1, double df2);

        SGCL_INLINE_HOT double df1() const noexcept {
            return _df1;
        }

        SGCL_INLINE_HOT double df2() const noexcept {
            return _df2;
        }

        SGCL_API double mean() const noexcept;
        SGCL_API double variance() const noexcept;
        SGCL_API double pdf(double x) const noexcept;
        SGCL_API double log_pdf(double x) const noexcept;
        SGCL_API double cdf(double x) const noexcept;
        SGCL_API double sf(double x) const noexcept;
        SGCL_API double quantile(double p) const noexcept;
        SGCL_API double isf(double q) const noexcept;
        SGCL_API double sample(random& r) const noexcept;

    private:
        double _df1;
        double _df2;
    };

    // The successes of n trials (n ≤ 2^53) of probability p each (p in [0, 1])
    class binomial {
    public:
        using families = sgcl::families<family::distribution>;

        SGCL_API binomial(uint64_t n, double p);

        SGCL_INLINE_HOT uint64_t trials() const noexcept {
            return _n;
        }

        SGCL_INLINE_HOT double probability() const noexcept {
            return _p;
        }

        SGCL_API double mean() const noexcept;
        SGCL_API double variance() const noexcept;
        SGCL_API double pmf(uint64_t k) const noexcept;
        SGCL_API double log_pmf(uint64_t k) const noexcept;
        // P(X ≤ k), P(X > k)
        SGCL_API double cdf(uint64_t k) const noexcept;
        SGCL_API double sf(uint64_t k) const noexcept;
        // a probability outside [0, 1] or NaN gives UINT64_MAX (no such k)
        SGCL_API uint64_t quantile(double p) const noexcept;
        SGCL_API uint64_t isf(double q) const noexcept;
        SGCL_API uint64_t sample(random& r) const;

    private:
        uint64_t _n;
        double _p;
    };

    // The events of a Poisson process of the mean > 0 (at most 2^62) in a
    // unit of time
    class poisson {
    public:
        using families = sgcl::families<family::distribution>;

        SGCL_API explicit poisson(double mean);

        SGCL_API double mean() const noexcept;
        SGCL_API double variance() const noexcept;
        SGCL_API double pmf(uint64_t k) const noexcept;
        SGCL_API double log_pmf(uint64_t k) const noexcept;
        SGCL_API double cdf(uint64_t k) const noexcept;
        SGCL_API double sf(uint64_t k) const noexcept;
        // a probability outside [0, 1] or NaN gives UINT64_MAX
        SGCL_API uint64_t quantile(double p) const noexcept;
        SGCL_API uint64_t isf(double q) const noexcept;
        SGCL_API uint64_t sample(random& r) const;

    private:
        double _mean;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::normal) == 16);
    static_assert(alignof(sgcl::math::normal) == 8);
    static_assert(sizeof(sgcl::math::lognormal) == 16);
    static_assert(alignof(sgcl::math::lognormal) == 8);
    static_assert(sizeof(sgcl::math::uniform) == 16);
    static_assert(alignof(sgcl::math::uniform) == 8);
    static_assert(sizeof(sgcl::math::exponential) == 8);
    static_assert(alignof(sgcl::math::exponential) == 8);
    static_assert(sizeof(sgcl::math::gamma_dist) == 16);
    static_assert(alignof(sgcl::math::gamma_dist) == 8);
    static_assert(sizeof(sgcl::math::beta_dist) == 16);
    static_assert(alignof(sgcl::math::beta_dist) == 8);
    static_assert(sizeof(sgcl::math::chi_squared) == 8);
    static_assert(alignof(sgcl::math::chi_squared) == 8);
    static_assert(sizeof(sgcl::math::student_t) == 8);
    static_assert(alignof(sgcl::math::student_t) == 8);
    static_assert(sizeof(sgcl::math::fisher_f) == 16);
    static_assert(alignof(sgcl::math::fisher_f) == 8);
    static_assert(sizeof(sgcl::math::binomial) == 16);
    static_assert(alignof(sgcl::math::binomial) == 8);
    static_assert(sizeof(sgcl::math::poisson) == 8);
    static_assert(alignof(sgcl::math::poisson) == 8);
}
#endif
// ABI layout end
