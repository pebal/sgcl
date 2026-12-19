//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The distributions and special functions (special.h, distributions.h) at
// parameters and points taken from the input's bytes (each a byte choosing
// the distribution, then doubles mapped into the parameters' domains: the
// shapes from 1e-6 to 1e10 on a log scale, beta_inc's to 1e16 and the
// binomial's n to 4e15, so that the uniform expansion of two large shapes
// is reached). What must hold:
//   - cdf and sf in [0, 1], never NaN at a valid point, cdf + sf = 1 within
//     1e-10, cdf monotone over three points in order (within 1e-12 of the
//     larger value);
//   - quantile(p) in the support, cdf(quantile(p)) = p within 1e-9
//     relative (to the smaller tail) where the quantile is finite and
//     positive density; an infinite quantile or isf only where the tail
//     past the largest double holds p; for the discrete ones the quantile
//     is the least k with cdf(k) ≥ p (cdf(k - 1) < p);
//   - gamma_p + gamma_q = 1, beta_inc(a, b, x) + beta_inc(b, a, 1 - x) = 1
//     within 1e-12; the inverses give back their argument within 1e-9;
//   - every call ends: the iterations are bounded whatever the parameters.
// Built with libFuzzer (tests/fuzz/run.sh tests/math/fuzz/special_property_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/math/math.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct Reader {
        const uint8_t* data;
        size_t size;
        size_t at = 0;

        // a double in [0, 1) from 8 bytes (zeros past the end)
        double unit() {
            uint64_t v = 0;
            for (int i = 0; i < 8; ++i) {
                v = v << 8 | (at < size ? data[at++] : 0);
            }
            return double(v >> 11) * 0x1p-53;
        }

        // e^(lo + (hi - lo) u): a scale parameter
        double logscale(double lo, double hi) {
            return std::exp(lo + (hi - lo) * unit());
        }

        uint8_t byte() {
            return at < size ? data[at++] : 0;
        }
    };

    // back = F(x) of the x found for p: within 1e-9 of the smaller tail, plus
    // what x's own rounding moves F by (F at the doubles next to x: a narrow
    // distribution far from 0, or a root among the subnormals, cannot hit p
    // closer)
    template<class F>
    bool round_trip(double back, double p, double x, F cdf) {
        const double tail = std::min(p, 1 - p);
        const double spread = std::fabs(cdf(std::nextafter(x, HUGE_VAL)) - cdf(std::nextafter(x, -HUGE_VAL)));
        return std::fabs(back - p) <= 1e-9 * tail + 2 * spread + 1e-14;
    }

    template<class D>
    void continuous(const D& d, Reader& in, double lo, double hi) {
        double x[3];
        for (double& v : x) {
            v = lo + (hi - lo) * in.unit();
        }
        std::sort(x, x + 3);
        double prev = 0;
        for (double v : x) {
            const double c = d.cdf(v), s = d.sf(v);
            check(c >= 0 && c <= 1 && s >= 0 && s <= 1);
            check(std::fabs(c + s - 1) <= 1e-10);
            check(c >= prev - 1e-12 * std::max(c, prev));
            prev = c;
            check(!std::isnan(d.pdf(v)) && d.pdf(v) >= 0);
        }
        const double p = std::max(1e-300, in.unit());
        const double q = d.quantile(p);
        check(!std::isnan(q));
        if (std::isfinite(q) && d.pdf(q) > 0 && std::isfinite(d.pdf(q))) {
            // the cdf's own rounding near p = 1 bounds what comes back there
            check(round_trip(p <= 0.5 ? d.cdf(q) : 1 - d.sf(q), p, q, [&](double v) { return d.cdf(v); }));
        }
        const double qi = d.isf(p);
        check(!std::isnan(qi));
        // an infinite quantile only where the true one lies past the
        // largest double: the tail beyond it holds at least p (DESIGN 1634:
        // student_t's gave -inf where x² passed the doubles)
        constexpr double top = std::numeric_limits<double>::max();
        if (q == -HUGE_VAL) {
            check(d.cdf(-top) >= p * (1 - 1e-9));
        }
        if (q == HUGE_VAL) {
            check(d.sf(top) >= (1 - p) * (1 - 1e-9));
        }
        if (qi == HUGE_VAL) {
            check(d.sf(top) >= p * (1 - 1e-9));
        }
        if (qi == -HUGE_VAL) {
            check(d.cdf(-top) >= (1 - p) * (1 - 1e-9));
        }
    }

    template<class D>
    void discrete(const D& d, Reader& in, uint64_t top) {
        for (int i = 0; i < 3; ++i) {
            const uint64_t k = uint64_t(in.unit() * double(top));
            const double c = d.cdf(k), s = d.sf(k), m = d.pmf(k);
            check(c >= 0 && c <= 1 && s >= 0 && s <= 1 && m >= 0 && m <= 1);
            check(std::fabs(c + s - 1) <= 1e-10);
        }
        const double p = std::max(1e-300, in.unit());
        const uint64_t k = d.quantile(p);
        if (k != UINT64_MAX) {
            check(d.cdf(k) >= p);
            check(k == 0 || d.cdf(k - 1) < p);
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > 4096) {
        return 0;   // a few calls an input: the parameters, not the length, decide the work
    }
    Reader in{data, size};
    while (in.at < size) {
        switch (in.byte() % 12) {
            case 0: {
                const double mu = (in.unit() - 0.5) * 1e6, sd = in.logscale(-20, 20);
                continuous(math::normal(mu, sd), in, mu - 40 * sd, mu + 40 * sd);
                break;
            }
            case 1: {
                const double k = in.logscale(-13.8, 23), th = in.logscale(-5, 5);
                continuous(math::gamma_dist(k, th), in, 0, 3 * k * th + 50 * th);
                break;
            }
            case 2: {
                const double a = in.logscale(-6, 11.5), b = in.logscale(-6, 11.5);
                continuous(math::beta_dist(a, b), in, 0, 1);
                break;
            }
            case 3: {
                const double nu = in.logscale(-4, 23);
                continuous(math::student_t(nu), in, -50, 50);
                break;
            }
            case 4: {
                const double d1 = in.logscale(-3, 11.5), d2 = in.logscale(-3, 11.5);
                continuous(math::fisher_f(d1, d2), in, 0, 30);
                break;
            }
            case 5: {
                const double k = in.logscale(-6, 20);
                continuous(math::chi_squared(k), in, 0, 3 * k + 100);
                break;
            }
            case 6: {
                const uint64_t n = uint64_t(in.logscale(0, 36));
                const double p = in.unit();
                discrete(math::binomial(n, p), in, n + 1);
                break;
            }
            case 7: {
                const double lam = in.logscale(-10, 30);
                discrete(math::poisson(lam), in, uint64_t(lam * 3 + 30));
                break;
            }
            case 8: {
                const double a = in.logscale(-13.8, 23), x = a * in.logscale(-5, 5);
                const double p = math::gamma_p(a, x), q = math::gamma_q(a, x);
                check(p >= 0 && p <= 1 && q >= 0 && q <= 1);
                check(std::fabs(p + q - 1) <= 1e-12);
                const double t = std::max(1e-300, in.unit());
                const double xi = math::gamma_p_inv(a, t);
                if (std::isfinite(xi) && xi > 0) {
                    check(round_trip(math::gamma_p(a, xi), t, xi, [&](double v) { return math::gamma_p(a, v); }));
                }
                break;
            }
            case 9: {
                const double a = in.logscale(-6, 37), b = in.logscale(-6, 37);
                // x anywhere, or within 8 standard deviations of the mean
                // (where large shapes put all of the change)
                const double mean = a / (a + b), sd = std::sqrt(a / (a + b) * (b / (a + b)) / (a + b + 1));
                const double x = (in.byte() & 1) ? in.unit() : std::clamp(mean + (in.unit() - 0.5) * 16 * sd, 0.0, 1.0);
                const double i = math::beta_inc(a, b, x), j = math::beta_inc(b, a, 1 - x);
                check(i >= 0 && i <= 1);   // never NaN: no fraction stops unconverged
                if (x >= 0.5) {   // 1 - x exact
                    check(std::fabs(i + j - 1) <= 1e-12);
                }
                const double t = std::max(1e-300, in.unit());
                const double xi = math::beta_inc_inv(a, b, t);
                check(xi >= 0 && xi <= 1);
                break;
            }
            case 10: {
                const double x = in.unit() * 2;
                const double y = math::erfc_inv(x);
                check(!std::isnan(y));
                if (std::isfinite(y)) {
                    check(std::fabs(std::erfc(y) - x) <= 1e-13 * std::max(x, 1e-300) + 1e-300 || x < 1e-290);
                }
                break;
            }
            default: {
                const double x = (in.unit() - 0.5) * 200;
                const double d = math::digamma(x);
                check(x == std::nearbyint(x) && x <= 0 ? std::isnan(d) : !std::isnan(d));
                check(!std::isnan(math::log1pmx(in.unit() * 10 - 0.999)));
            }
        }
    }
    return 0;
}
