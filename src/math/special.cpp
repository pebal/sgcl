//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The special functions of sgcl/math/special.h (DESIGN 627). The methods,
// from the mathematics and the papers' descriptions:
//   - Φ⁻¹, erf⁻¹, erfc⁻¹: three rational functions in the layout of
//     Wichura's AS 241 (the center in q = p - ½, the tails in √(-ln p)),
//     their coefficients fitted by tools/math_tables.py to 7.6e-17 relative;
//   - P(a, x), Q(a, x): the power series of γ for x below a + 1, the
//     continued fraction of Γ(a, x) above (DLMF 8.9.2, its convergents by
//     their recurrence, rescaled by powers of two), Temme's
//     uniform expansion for a ≥ 20 near the transition (|η| ≤ 1.2;
//     coefficients derived in tools/math_tables.py), and for a < 1 the
//     forms in x^a / Γ(1 + a) - 1 and an alternating series that keep Q
//     relative where P is near 1 (DiDonato and Morris 1986 describe the
//     same split); the factor x^a e^-x / Γ(a) by Stirling's correction and
//     ln(1 + t) - t for a ≥ 10, so that a large a costs no digits;
//   - I_x(a, b): the continued fraction of the incomplete beta function
//     (DLMF 8.17.22, evaluated as the gamma one) on the side of the mean
//     where it converges, the other side by I_x(a, b) = 1 - I_(1-x)(b, a);
//     for two large shapes a uniform expansion in the error function
//     (Temme's method, derived at beta_uniform); the factor x^a y^b / B(a, b) in the
//     form of DiDonato and Morris (1992) for a, b ≥ 10 (λ = a - (a + b)x,
//     the linear terms cancelling exactly) and by Stirling's correction when
//     one of the two is large;
//   - the inverses: a start (Wilson and Hilferty for the gamma; Abramowitz
//     and Stegun 26.5.22 for the beta; the leading power of the tails) and
//     Halley's iteration inside a bracket that bisection keeps;
//   - ψ: the recurrence up to 10 and the asymptotic series, the
//     reflection below 0, a Taylor series at the positive zero;
//   - ln(1 + x) - x: 2 atanh's series in y = x / (2 + x) near 0.
#include <sgcl/core/detail/os.h>
#include <sgcl/math/special.h>   // IWYU pragma: keep (log1pmx, called by a template above its own definition)
#include <src/math/special_detail.h>
#include <src/math/math_tables.h>

#include <sgcl/math/random.h>   // detail::log_gamma (the reentrant lgamma_r)

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace sgcl::inline v1::math {
    namespace detail {
        namespace {
            constexpr double Eps = std::numeric_limits<double>::epsilon();
            constexpr double Sqrt1_2Hi = 0.7071067811865476;
            constexpr double Sqrt1_2Lo = -4.833646656726457e-17;
            constexpr double TwoOverSqrtPi = 1.1283791670955126;
            constexpr double Pi = 3.141592653589793;
            // a continued fraction's cap, in pairs of steps; never reached
            // where the library uses one (the uniform expansions take the
            // large parameters), an unconverged one gives NaN
            constexpr int FractionPairs = 100000;
            constexpr double LeastNormal = std::numeric_limits<double>::min();       // the least normal double, 2.2e-308
            constexpr double SubnormalSpacing = std::numeric_limits<double>::denorm_min();   // the doubles' spacing below it, 4.9e-324

            // The geometric middle of a bracket 0 < lo < hi of an inverse:
            // √(lo·hi), or √lo·√hi where lo·hi falls below the normal
            // doubles: a subnormal root's bracket, whose product loses its
            // digits or underflows to 0, which ended the iteration at 0 or
            // short of the root (the fuzz harness special_property)
            double geometric_middle(double lo, double hi) noexcept {
                const double m = lo * hi;
                return m >= LeastNormal ? std::sqrt(m) : std::sqrt(lo) * std::sqrt(hi);
            }

            // Whether a step of an inverse from v to next is within what the
            // doubles hold at v: 4ε·v, and never less than 2 of the
            // subnormals' spacing. 4ε·v alone is under 2 spacings for v
            // below 1.1e-308 and under one below 5.6e-309, where only a
            // step of 0 met it and the iteration ran to its cap; from
            // 1.1e-308 up the test is 4ε·v
            bool step_done(double next, double v) noexcept {
                return std::fabs(next - v) <= std::max(4 * Eps * std::fabs(v), 2 * SubnormalSpacing);
            }

            // Keeps the convergents' numerators and denominators of a
            // continued fraction inside the doubles: all four scaled by the
            // same power of two (exact) when the denominator drifts past
            // 2^±500; their ratios do not change
            SGCL_INLINE_HOT void rescale_convergents(double& n1, double& n0, double& d1, double& d0) noexcept {
                const double m = std::fabs(d1);
                if (m > 0x1p-500 && m < 0x1p500) {
                    return;
                }
                if (!(m > 0) || !std::isfinite(m)) {
                    return;
                }
                const int e = -std::ilogb(m);
                n1 = std::ldexp(n1, e);
                n0 = std::ldexp(n0, e);
                d1 = std::ldexp(d1, e);
                d0 = std::ldexp(d0, e);
            }

            template<size_t N>
            SGCL_INLINE_HOT double horner(const double (&c)[N], double x) noexcept {
                double s = c[N - 1];
                for (size_t i = N - 1; i-- > 0;) {
                    s = s * x + c[i];
                }
                return s;
            }

            // Φ⁻¹(½ + q) for |q| ≤ 0.425
            double ndtri_center(double q) noexcept {
                const double r = 0.180625 - q * q;
                return q * horner(tables::ndtri_center_p, r) / horner(tables::ndtri_center_q, r);
            }

            // -Φ⁻¹(p) for 0 < p < 0.075, of lp = ln p (p may be below the doubles)
            double ndtri_tail_log(double lp) noexcept {
                const double r = std::sqrt(-lp);
                if (r <= 5.0) {
                    const double t = r - 1.6;
                    return horner(tables::ndtri_tail1_p, t) / horner(tables::ndtri_tail1_q, t);
                }
                const double t = r - 5.0;
                return horner(tables::ndtri_tail2_p, t) / horner(tables::ndtri_tail2_q, t);
            }

            double ndtri_tail(double p) noexcept {
                return ndtri_tail_log(std::log(p));
            }

            // z / √2 with the rounding of √½ and of the product in it
            SGCL_INLINE_HOT double times_sqrt1_2(double z) noexcept {
                return std::fma(z, Sqrt1_2Hi, z * Sqrt1_2Lo);
            }
        }

        alignas(16) const double ndtri_center_pq[16] = {
            tables::ndtri_center_p[0], tables::ndtri_center_q[0], tables::ndtri_center_p[1], tables::ndtri_center_q[1],
            tables::ndtri_center_p[2], tables::ndtri_center_q[2], tables::ndtri_center_p[3], tables::ndtri_center_q[3],
            tables::ndtri_center_p[4], tables::ndtri_center_q[4], tables::ndtri_center_p[5], tables::ndtri_center_q[5],
            tables::ndtri_center_p[6], tables::ndtri_center_q[6], tables::ndtri_center_p[7], tables::ndtri_center_q[7]};

        double ndtri_outer(double p) noexcept {
            if (!(p >= 0 && p <= 1)) {
                return SpecialNaN;
            }
            if (p == 0) {
                return -SpecialInf;
            }
            if (p == 1) {
                return SpecialInf;
            }
            const double q = p - 0.5;
            if (std::fabs(q) <= 0.425) {
                return ndtri_center(q);
            }
            return q < 0 ? -ndtri_tail(p) : ndtri_tail(1.0 - p);
        }

        double half_erfc(double t, double d) noexcept {
            // erfc(t + d) = erfc(t) - d·(2/√π)·e^(-t²) to first order (d below t's last bit)
            const double e = std::erfc(t);
            if (d == 0) {
                return 0.5 * e;
            }
            return 0.5 * (e - d * TwoOverSqrtPi * std::exp(-t * t));
        }

        namespace {
            // s + e = z / √2, e the part below s's last bit
            SGCL_INLINE_HOT void split_sqrt1_2(double z, double& s, double& e) noexcept {
                s = z * Sqrt1_2Hi;
                e = std::fma(z, Sqrt1_2Hi, -s) + z * Sqrt1_2Lo;
            }
        }

        double normal_cdf(double z) noexcept {
            if (std::isinf(z)) {
                return z > 0 ? 1.0 : 0.0;
            }
            double s, e;
            split_sqrt1_2(z, s, e);
            return half_erfc(-s, -e);
        }

        double normal_sf(double z) noexcept {
            if (std::isinf(z)) {
                return z > 0 ? 0.0 : 1.0;
            }
            double s, e;
            split_sqrt1_2(z, s, e);
            return half_erfc(s, e);
        }

        double stirling_correction(double a) noexcept {
            if (a >= 10) {
                // the Bernoulli numbers' terms B_2k / (2k(2k - 1) a^(2k - 1)), k = 1 … 7
                const double x = 1.0 / a;
                const double x2 = x * x;
                return x * (1.0 / 12 - x2 * (1.0 / 360 - x2 * (1.0 / 1260 - x2 * (1.0 / 1680 - x2 * (1.0 / 1188 - x2 * (691.0 / 360360 - x2 / 156))))));
            }
            return log_gamma(a) - ((a - 0.5) * std::log(a) - a + HalfLog2Pi);
        }

        double lgamma1p(double a) noexcept {
            if (std::fabs(a) > 0.5) {
                return log_gamma(1.0 + a);
            }
            // -γa + Σ_(k≥2) (-1)^k ζ(k) a^k / k
            double s = 0;
            for (int k = tables::ZetaCount + 1; k >= 2; --k) {
                const double c = tables::zeta[k - 2] / k;
                s = s * a + ((k & 1) ? -c : c);
            }
            return a * (s * a - tables::euler_gamma);
        }

        double gamma_prefix(double a, double x) noexcept {
            if (x == 0) {
                return 0.0;
            }
            if (a < 10) {
                if (x <= 700) {
                    return std::pow(x, a) * std::exp(-x) / std::tgamma(a);
                }
                return std::exp(a * std::log(x) - x - log_gamma(a));
            }
            // (x/a)^a e^(a-x) √(a/2π) / Γ*(a): the exponent a·(ln(1 + t) - t) of t = (x - a)/a,
            // a·ln(x/a) + (a - x) where x is far from a (1 + t loses x/a's digits there)
            const double t = (x - a) / a;
            const double e = std::fabs(t) < 0.5 ? a * log1pmx(t) : a * std::log(x / a) + (a - x);
            return std::sqrt(a / (2 * Pi)) * std::exp(e - stirling_correction(a));
        }

        namespace {
            constexpr int SeriesLimit = 100000;

            // Temme's expansion for a ≥ 20 near x = a; t = x/a - 1, lm = ln(1 + t) - t
            GammaPQ temme(double a, double t, double lm) noexcept {
                const double eta = std::copysign(std::sqrt(-2.0 * lm), t);
                // the erfc's argument η√(a/2) = √(-a·lm), its roundings carried in d
                const double arg2 = -a * lm;
                const double arg2_err = std::fma(-a, lm, -arg2);
                const double arg = std::sqrt(arg2);
                const double d = arg > 0 ? (std::fma(-arg, arg, arg2) + arg2_err) / (2 * arg) : 0.0;
                // Σ_k g_k(η) a^-k / Σ_k c_k a^-k as Σ_j η^j (Σ_k g_kj a^-k): the
                // inner sums independent (no chain of dependent steps), then
                // one polynomial in η, split into its even and odd halves;
                // cut where (|η| / 3.5)^j (the series' radius is 2√π) and
                // a^-k are below 1e-17
                const double ae = std::max(std::fabs(eta), 1e-3);
                const int jn = std::min(tables::TemmeJ, int(39.2 / std::log(3.5 / ae)) + 2);
                const int kn = std::min(tables::TemmeK, int(39.2 / std::log(a)) + 1);
                const double ia = 1.0 / a;
                double coef[tables::TemmeJ] = {};
                double den = 0, power = 1;
                for (int k = 0; k < kn; ++k) {
                    const double* g = tables::temme_g[k];
                    for (int j = 0; j < jn; ++j) {
                        coef[j] += g[j] * power;
                    }
                    den += tables::temme_c[k] * power;
                    power *= ia;
                }
                const double e2 = eta * eta;
                double even = 0, odd = 0;
                for (int j = (jn - 1) & ~1; j >= 0; j -= 2) {
                    even = even * e2 + coef[j];
                    odd = odd * e2 + (j + 1 < jn ? coef[j + 1] : 0.0);
                }
                const double num = even + eta * odd;
                const double r = std::exp(a * lm) / std::sqrt(2 * Pi * a) * (num / den);
                GammaPQ out;
                if (t >= 0) {
                    out.q = half_erfc(arg, d) + r;
                    out.p = 1.0 - out.q;
                } else {
                    out.p = half_erfc(arg, d) - r;
                    out.q = 1.0 - out.p;
                }
                return out;
            }

            // P by the power series of γ(a, x): x^a e^-x / Γ(a) Σ x^n / (a (a+1) ⋯ (a+n))
            double gamma_series(double a, double x) noexcept {
                double sum = 1, term = 1;
                for (int n = 1; n < SeriesLimit; ++n) {
                    term *= x / (a + n);
                    sum += term;
                    if (term <= sum * Eps * 0.25) {
                        break;
                    }
                }
                return gamma_prefix(a, x) * sum / a;
            }

            // Q(a, x) by the continued fraction of Γ(a, x) (DLMF 8.9.2):
            //   Γ(a, x) = x^a e^-x / K,
            //   K = x + (1-a)/(1 + 1/(x + (2-a)/(1 + 2/(x + ⋯)))),
            // partial numerators k - a and k (over the denominators 1 and
            // x) for k = 1, 2, …. K is the limit of N_n / D_n, both by the
            // three-term recurrence of convergents from N = (1, x), D = (0,
            // 1); a pair of steps (k - a over 1, then k over x) per round, the
            // value compared with the last round's: done when they agree to
            // half an ulp. Q = (x^a e^-x / Γ(a)) / K
            double gamma_fraction(double a, double x) noexcept {
                double n0 = 1, n1 = x;   // N_(n-1), N_n
                double d0 = 0, d1 = 1;   // D_(n-1), D_n
                double last = x;
                for (int k = 1; k <= FractionPairs; ++k) {
                    const double odd = double(k) - a, even = double(k);
                    const double n2 = std::fma(odd, n0, n1), d2 = std::fma(odd, d0, d1);       // k - a over 1
                    const double n3 = std::fma(x, n2, even * n1), d3 = std::fma(x, d2, even * d1);   // k over x
                    n0 = n2;
                    n1 = n3;
                    d0 = d2;
                    d1 = d3;
                    rescale_convergents(n1, n0, d1, d0);
                    const double value = n1 / d1;
                    if (std::fabs(value - last) <= 0.5 * Eps * std::fabs(value)) {
                        return gamma_prefix(a, x) / value;
                    }
                    last = value;
                }
                return SpecialNaN;
            }

            // a < 1, x < a + 1: P = (1 + u)(1 + a·s), Q = -u - (1 + u)·a·s, u = x^a / Γ(1 + a) - 1,
            // s = Σ_(n≥1) (-x)^n / (n! (a + n)); no difference of two numbers near 1
            GammaPQ gamma_small_a(double a, double x) noexcept {
                const double le = a * std::log(x) - lgamma1p(a);   // ln(x^a / Γ(1 + a))
                const double u = std::expm1(le);
                double s = 0, t = 1;
                for (int n = 1; n < 200; ++n) {
                    t *= -x / n;
                    const double term = t / (a + n);
                    s += term;
                    if (std::fabs(term) <= Eps * 0.25 * std::fabs(s)) {
                        break;
                    }
                }
                if (le < -0.7) {
                    // x^a / Γ(1 + a) below ½: P directly (1 + u would cancel its digits)
                    const double xa = std::exp(le);
                    const double pv = xa * (1.0 + a * s);
                    return {pv, 1.0 - pv};
                }
                const double v = (1.0 + u) * a * s;
                return {(1.0 + u) + v, -u - v};
            }
        }

        GammaPQ gamma_pq(double a, double x) noexcept {
            if (!(a > 0) || !(x >= 0) || std::isinf(a)) {
                return {SpecialNaN, SpecialNaN};
            }
            if (x == 0) {
                return {0.0, 1.0};
            }
            if (std::isinf(x)) {
                return {1.0, 0.0};
            }
            if (a >= 20) {
                const double t = (x - a) / a;
                if (std::fabs(t) <= 0.9) {
                    const double lm = log1pmx(t);
                    if (-2.0 * lm <= 1.44) {   // |η| ≤ 1.2
                        return temme(a, t, lm);
                    }
                }
            }
            if (x < a + 1.0) {
                if (a < 1) {
                    return gamma_small_a(a, x);
                }
                const double p = gamma_series(a, x);
                return {p, 1.0 - p};
            }
            const double q = gamma_fraction(a, x);
            return {1.0 - q, q};
        }

        double gamma_inverse(double a, double p, double q) noexcept {
            if (!(a > 0) || std::isinf(a) || !(p >= 0 && p <= 1) || !(q >= 0 && q <= 1)) {
                return SpecialNaN;
            }
            if (p == 0) {
                return 0.0;
            }
            if (q == 0) {
                return SpecialInf;
            }
            const bool lower = p <= q;   // solve the smaller tail: P = p or Q = q
            const double t = lower ? p : q;
            const double lg1 = lgamma1p(a);   // ln Γ(1 + a)
            // the start: the leading term of P near 0 (in logs: no underflow),
            // Wilson and Hilferty's cube for a ≥ 1, the upper tail's
            // x = -ln(q Γ(a)) + (a - 1) ln x
            const double lead = ((lower ? std::log(p) : std::log1p(-q)) + lg1) / a;   // ln x of P ≈ x^a / Γ(1 + a)
            double x = 0;
            if (a >= 1) {
                const double z = lower ? ndtri(p) : -ndtri(q);
                const double s = 1.0 / (9.0 * a);
                const double c = 1.0 - s + z * std::sqrt(s);
                x = a * c * c * c;
            }
            if (!(x > 0.01 * a) || !std::isfinite(x)) {
                if (lower || q > 0.1) {
                    if (lead < -745.2) {
                        return 0.0;   // a root below the doubles
                    }
                    x = std::exp(lead);
                } else {
                    x = std::max(a, 1.0);
                    for (int i = 0; i < 3; ++i) {
                        x = -std::log(q) - log_gamma(a) + (a - 1.0) * std::log(x);
                    }
                }
            }
            if (!(x > 0) || !std::isfinite(x)) {
                x = std::max(a, 1.0);
            }
            // Newton on the tail itself, or on its logarithm where it is small
            // (an exponential tail moves the plain step by about 1 only); in
            // x, or in w = ln x for a < 1 (P is flat in x there). A bracket
            // the steps have shown keeps them, bisection where they leave it
            const bool in_log = a < 1;
            const bool log_tail = t < 1e-3;
            double w = in_log ? std::log(x) : x;
            double lo = in_log ? -SpecialInf : 0.0, hi = SpecialInf;
            for (int it = 0; it < 200; ++it) {
                const double xw = in_log ? std::exp(w) : w;
                const GammaPQ r = gamma_pq(a, xw);
                const double tv = lower ? r.p : r.q;
                if (tv == t) {
                    break;
                }
                const bool root_above = lower ? tv < t : tv > t;
                if (root_above) {
                    lo = w;
                } else {
                    hi = w;
                }
                const double dens = gamma_prefix(a, xw) / xw;           // |dT/dx|
                const double dtdw = (lower ? dens : -dens) * (in_log ? xw : 1.0);
                double next = std::numeric_limits<double>::quiet_NaN();
                if (tv > 0 && dtdw != 0 && std::isfinite(dtdw)) {
                    if (log_tail) {
                        // a tail near the least doubles (a ≥ 1 of a tiny p) may
                        // take the rate (ln T)' past the doubles, which lost
                        // the step: then (ln T - ln t) · T / T'
                        const double rate = dtdw / tv;
                        const double dl = std::log(tv) - std::log(t);
                        next = std::isfinite(rate) ? w - dl / rate : w - dl * (tv / dtdw);
                    } else {
                        next = w - (tv - t) / dtdw;
                    }
                }
                if (!in_log && w < LeastNormal && next >= 0 && std::fabs(next - w) <= 2 * SubnormalSpacing) {
                    // a subnormal root, as in beta_inverse: the step's
                    // subnormal taken, an end of the bracket or not
                    w = next;
                    break;
                }
                if (!(next > lo && next < hi)) {
                    if (std::isinf(hi)) {
                        next = in_log ? w + std::max(1.0, std::fabs(w)) : 2.0 * std::max(w, lo);
                    } else if (std::isinf(lo)) {
                        next = w - std::max(1.0, std::fabs(w));
                    } else if (!in_log && lo > 0 && hi / lo > 4) {
                        next = geometric_middle(lo, hi);
                    } else if (!in_log && lo == 0) {
                        next = 0.0625 * hi;
                    } else {
                        next = 0.5 * (lo + hi);
                    }
                }
                const bool done = in_log ? std::fabs(next - w) <= 4 * Eps : step_done(next, w);
                w = next;
                if (done) {
                    break;
                }
            }
            x = in_log ? std::exp(w) : w;
            if (in_log && x > 0 && std::isfinite(x)) {
                // the last digits in x: ln x as a double carries ulp(ln x) of
                // relative error; a subnormal x is the one of the two next to
                // the root that its ln x rounded to, moved to the nearer by
                // a step of one spacing (its density may pass the
                // doubles: the step then as (T - t) / pre · x)
                const GammaPQ r = gamma_pq(a, x);
                const double tv = lower ? r.p : r.q;
                const double pre = gamma_prefix(a, x);
                const double dens = pre / x;
                const double reach = std::max(1e-10 * x, 2 * SubnormalSpacing);   // 1e-10 · x from 9.9e-314 up
                double next = -1;
                if (dens > 0 && std::isfinite(dens)) {
                    next = x - (tv - t) / (lower ? dens : -dens);
                } else if (x < LeastNormal && pre > 0 && std::isfinite(pre)) {
                    next = x - (tv - t) / pre * x * (lower ? 1.0 : -1.0);
                }
                if (next > 0 && std::fabs(next - x) < reach) {
                    x = next;
                }
            }
            return x;
        }

        double beta_prefix(double a, double b, double x, double y) noexcept {
            const double lx = x <= 0.5 ? std::log(x) : std::log1p(-y);
            const double ly = y <= 0.5 ? std::log(y) : std::log1p(-x);
            if (a >= 10 && b >= 10) {
                // λ = a - (a + b)x = (a + b)y - b: x / x₀ = 1 - λ/a, y / y₀ = 1 + λ/b
                const double ab = a + b;
                const double lambda = x <= y ? a - ab * x : ab * y - b;
                const double e1 = -lambda / a, e2 = lambda / b;
                // near the mean the linear terms cancel exactly (log1pmx); far from it
                // 1 + e1 would lose x/x₀'s digits: the logarithms of the ratios themselves
                double e;
                if (std::fabs(e1) < 0.5 && std::fabs(e2) < 0.5) {
                    e = a * log1pmx(e1) + b * log1pmx(e2);
                } else {
                    const double l1 = std::fabs(e1) < 0.5 ? std::log1p(e1) : std::log(x * ab / a);
                    const double l2 = std::fabs(e2) < 0.5 ? std::log1p(e2) : std::log(y * ab / b);
                    e = a * l1 + b * l2;
                }
                const double corr = stirling_correction(a) + stirling_correction(b) - stirling_correction(ab);
                return std::sqrt(a) * std::sqrt(b / ab) * std::exp(e - corr) * (1.0 / std::sqrt(2 * Pi));
            }
            if (b >= 10 || a >= 10) {
                // the small one s (of t = x or y), the large one l: t^s u^l Γ(s + l) / (Γ(s) Γ(l)),
                // ln Γ(s + l) / Γ(l) = s ln l + (l + s - ½) ln(1 + s/l) - s + corr(s + l) - corr(l)
                const bool a_small = a < b;
                const double s = a_small ? a : b, l = a_small ? b : a;
                const double ls = a_small ? lx : ly, ll = a_small ? ly : lx;
                const double e = s * (ls + std::log(l)) + l * ll + (l + s - 0.5) * std::log1p(s / l) - s + stirling_correction(s + l) -
                                 stirling_correction(l);
                return std::exp(e) / std::tgamma(s);
            }
            return std::exp(a * lx + b * ly - log_beta(a, b));
        }

        namespace {
            // I_x(a, b) = x^a y^b / (a B(a, b)) · F (DLMF 8.17.22), F = 1 / C,
            //   C = 1 + d1/(1 + d2/(1 + d3/(1 + ⋯))),
            //   d(2m) = m(b - m)x / ((a + 2m - 1)(a + 2m)),
            //   d(2m+1) = -(a + m)(a + b + m)x / ((a + 2m)(a + 2m + 1)),
            // on the side x < (a + 1)/(a + b + 2), where it converges fast.
            // C is the limit of N_n / D_n by the recurrence of convergents
            // (N_n = N_(n-1) + d_n N_(n-2), likewise D) from N = (1, 1),
            // D = (0, 1); N_1 = 1 + d1 = (a + 1 - (a + b)x) / (a + 1) is
            // formed from y where x is near 1 (else the sum cancels). A round
            // adds d(2m) and d(2m+1); F = D / N compared with the last round's,
            // done when they agree to half an ulp. Returns F and the rounds
            // taken; NaN if the cap is reached
            double beta_fraction(double a, double b, double x, double y, int& rounds) noexcept {
                const double ab = a + b;
                const double first = (x <= 0.5 ? std::fma(-ab, x, a + 1.0) : std::fma(ab, y, 1.0 - b)) / (a + 1.0);
                double n0 = 1, n1 = first;   // N_0, N_1
                double d0 = 1, d1 = 1;       // D_0, D_1
                double last = 1.0 / first;
                for (int m = 1; m <= FractionPairs; ++m) {
                    const double dm = double(m);
                    const double low = a + 2.0 * dm;   // a + 2m
                    const double even = dm * (b - dm) * x / ((low - 1.0) * low);
                    const double odd = -(a + dm) * (ab + dm) * x / (low * (low + 1.0));
                    const double n2 = std::fma(even, n0, n1), d2 = std::fma(even, d0, d1);
                    const double n3 = std::fma(odd, n1, n2), d3 = std::fma(odd, d1, d2);
                    n0 = n2;
                    n1 = n3;
                    d0 = d2;
                    d1 = d3;
                    rescale_convergents(d1, d0, n1, n0);   // by the fraction's own denominator N
                    const double value = d1 / n1;
                    if (std::fabs(value - last) <= 0.5 * Eps * std::fabs(value)) {
                        rounds = m;
                        return value;
                    }
                    last = value;
                }
                rounds = FractionPairs;
                return SpecialNaN;
            }

            // The same F of `rounds` rounds from its last term back, t = 1 +
            // d_k / t: no differences of the convergents (the forward
            // recurrence subtracts, the odd d being negative), about half
            // its rounding error, at two dependent divisions a round. T = 1 +
            // d2/(1 + d3/(⋯(1 + d(2m+1)))), F = 1/(1 + d1/T) = (1 + q)/(1 +
            // d1 + q), q = T - 1 the last quotient exactly
            double beta_fraction_back(double a, double b, double x, double y, int rounds) noexcept {
                const double ab = a + b;
                const double first = (x <= 0.5 ? std::fma(-ab, x, a + 1.0) : std::fma(ab, y, 1.0 - b)) / (a + 1.0);
                // the innermost 1 + d(2m+1), then a round of d(2k+1), d(2k) to k = 1
                double t = 1.0, q = 0.0;
                for (int m = rounds; m >= 1; --m) {
                    const double dm = double(m);
                    const double low = a + 2.0 * dm;
                    const double odd = -(a + dm) * (ab + dm) * x / (low * (low + 1.0));
                    const double even = dm * (b - dm) * x / ((low - 1.0) * low);
                    t = m == rounds ? 1.0 + odd : 1.0 + odd / t;
                    q = even / t;
                    t = 1.0 + q;
                }
                return (1.0 + q) / (first + q);
            }

            // pre · F / a, the fraction's I_x(a, b); where it is above ½ (its
            // complement 1 - I the smaller value, the corner of a small
            // shape) F is taken once more from the back (rare: at most 64
            // rounds)
            double beta_by_fraction(double a, double b, double x, double y, double pre) noexcept {
                int rounds = 0;
                const double f = beta_fraction(a, b, x, y, rounds);
                const double i = pre * f / a;
                if (i > 0.5 && rounds <= 64) {
                    const double back = beta_fraction_back(a, b, x, y, rounds);
                    if (std::isfinite(back) && back > 0) {
                        return pre * back / a;
                    }
                }
                return i;
            }

            // ---- I_x(a, b) for two large shapes: the uniform expansion
            //
            // With μ = a + b, p = a/μ, q = b/μ, the substitution
            //   ½ζ² = -[p ln(t/p) + q ln((1-t)/q)],  sign ζ = sign(t - p),
            // turns t^(a-1)(1-t)^(b-1) dt into e^(μ(p ln p + q ln q)) e^(-μζ²/2)
            // f(ζ) dζ with f = ζ/(t - p) (from ζ dζ = (t - p) dt/(t(1-t))), so
            //   I_x = ∫_(-∞)^z e^(-μζ²/2) f dζ / ∫_(-∞)^∞ e^(-μζ²/2) f dζ,
            // z the ζ of x. Writing f_0 = f, f_k = c_k + ζ g_k (c_k = f_k(0))
            // and f_(k+1) = g_k', each ∫ e^(-μζ²/2) ζ g_k by parts gives
            //   I_x = ½erfc(-z√(μ/2)) - e^(-μz²/2)/√(2πμ) · Σ g_k(z) μ^-k / Σ c_k μ^-k.
            // f is known as a power series: with t - p = σw, σ = √(pq),
            //   ½ζ² = (w²/2) S(w),  S_j = 2/(j+2) · [(-1)^j q r^-j + p r^j],
            // r = √(p/q), radius min(r, 1/r) (the logarithms' poles). In the
            // variable v = w/ρ, ρ that radius, ξ = ζ/ρ: ξ = v √S̃(v), S̃_j =
            // S_j ρ^j (coefficients of size one), inverted by Lagrange:
            //   v = Σ_n ξ^n (1/n)[v^(n-1)] S̃^(-n/2),
            // and f = (ξ/v(ξ)) / σ. The chain in ξ (ζ = ρξ, d/dζ = d/(ρ dξ))
            // gives g_k = g̃_k / (σρ^(2k+1)), c_k = c̃_k / (σρ^(2k)), so that
            // with ν = μρ² = s + s²/l (s, l the smaller and larger shape)
            //   R = e^(-E) / √(2πν) · Σ g̃_k(ξ) ν^-k / Σ c̃_k ν^-k,  E = μz²/2,
            // I = ½erfc(√E) - R below the mean, 1 - I = ½erfc(√E) + R above.
            // E is formed from d = x - p exactly: d = (μx - a)/μ with one
            // rounding of μx - a, E = -[a·log1pmx(d/p) + b·log1pmx(-d/q)].
            // Used from ν ≥ 10^5, where |ξ| ≤ √(2·746/ν) < 0.13 wherever the
            // value is above the doubles' least, so 30 terms of the series and
            // 5 of the expansion are below the rounding.
            constexpr double UniformFrom = 1e5;
            constexpr int UniformTerms = 30;   // of f̃ = ξ/v(ξ)
            constexpr int UniformOrders = 5;   // the powers ν^-k

            // F = S^α as a power series to degree `count` - 1 (S_0 = 1):
            // j F_j = Σ_(k=1..j) ((α + 1)k - j) S_k F_(j-k) (from F' S = α S' F)
            void series_power(const double* sc, double alpha, int count, double* out) noexcept {
                out[0] = 1.0;
                for (int j = 1; j < count; ++j) {
                    double acc = 0;
                    for (int k = 1; k <= j; ++k) {
                        acc += ((alpha + 1.0) * k - j) * sc[k] * out[j - k];
                    }
                    out[j] = acc / j;
                }
            }

            bool beta_uniform(double a, double b, double x, double y, BetaPair& out) noexcept {
                // μ = a + b with its rounding (two-sum), then d = x - a/μ =
                // (μx - a)/μ from the smaller of x and y (the exact one of the
                // pair a caller forms as 1 - the other): one rounding of μx -
                // a, however near x is to the mean
                const double mu = a + b;
                const double bv = mu - a;
                const double mu_low = (a - (mu - bv)) + (b - bv);
                const double d = x <= y ? (std::fma(mu, x, -a) + mu_low * x) / mu : -(std::fma(mu, y, -b) + mu_low * y) / mu;
                const double e = -(a * log1pmx(d * mu / a) + b * log1pmx(-d * mu / b));
                if (!(e <= 746.0)) {
                    // both terms below the least subnormal
                    out = d < 0 ? BetaPair{0.0, 1.0} : BetaPair{1.0, 0.0};
                    return true;
                }
                const bool a_small = a <= b;
                const double sm = a_small ? a : b, lg = a_small ? b : a;
                const double lam = sm / lg;   // ρ²
                const double nu = sm + sm * lam;
                const double p = a / mu, q = b / mu;
                const double v = d / (std::sqrt(p * q) * std::sqrt(lam));
                if (!(std::fabs(v) <= 0.25)) {
                    return false;
                }
                // the terms the point needs: g̃'s series to |ξ|^n below 1e-17,
                // the orders to ν^-k below it (5 at ν = 1e5, 3 from ν = 1e15)
                const double xi = std::copysign(std::sqrt(2.0 * e / nu), d);
                const double axi = std::max(std::fabs(xi), 1e-6);
                const int orders = std::min(UniformOrders, int(39.2 / std::log(nu)) + 2);
                const int terms = std::min(UniformTerms, int(39.2 / -std::log(axi)) + 2 + 2 * orders);
                const int M = terms + 1;
                double sc[UniformTerms + 1];
                double power = 1;
                for (int j = 0; j < M; ++j) {
                    const double alt = (j & 1) ? -1.0 : 1.0;
                    sc[j] = 2.0 / (j + 2) * (a_small ? alt * q + p * power : alt * q * power + p);
                    power *= lam;
                }
                // β_n = (1/n)[v^(n-1)] S̃^(-n/2), v = Σ β_n ξ^n
                double beta[UniformTerms + 2];
                double work[UniformTerms + 1];
                for (int n = 1; n <= M; ++n) {
                    series_power(sc, -0.5 * n, n, work);
                    beta[n] = work[n - 1] / n;
                }
                // f̃ = ξ / v = 1 / Σ β_(n+1) ξ^n (β_1 = 1)
                double f[UniformTerms];
                f[0] = 1.0;
                for (int j = 1; j < terms; ++j) {
                    double acc = 0;
                    for (int k = 1; k <= j; ++k) {
                        acc -= beta[k + 1] * f[j - k];
                    }
                    f[j] = acc;
                }
                // c̃_k = f̃_k(0), g̃_k = (f̃_k - c̃_k)/ξ, f̃_(k+1) = g̃_k', summed
                // in powers of 1/ν at ξ
                double gsum = 0, csum = 0, scale = 1;
                int len = terms;
                for (int k = 0; k < orders; ++k) {
                    csum += scale * f[0];
                    // g̃_k: f̃'s coefficients from 1 on
                    double g = 0;
                    for (int j = len - 1; j >= 1; --j) {
                        g = g * xi + f[j];
                    }
                    gsum += scale * g;
                    // f̃_(k+1)[j] = (j + 1) g̃_k[j + 1] = (j + 1) f̃_k[j + 2]
                    for (int j = 0; j + 2 < len; ++j) {
                        f[j] = (j + 1) * f[j + 2];
                    }
                    len -= 2;
                    scale /= nu;
                }
                const double arg = std::sqrt(e);
                const double arg_low = arg > 0 ? std::fma(-arg, arg, e) / (2 * arg) : 0.0;
                const double tail = half_erfc(arg, arg_low);
                const double r = std::exp(-e) / std::sqrt(2 * Pi * nu) * (gsum / csum);
                if (d < 0) {
                    const double i = tail - r;
                    out = {i, 1.0 - i};
                } else {
                    const double c = tail + r;
                    out = {1.0 - c, c};
                }
                return true;
            }
        }

        namespace {
            // I_x(a, b) for a large and b small (a ≥ 1000, or a ≥ 10 and b ≤ 1;
            // L = ln(1/x) ≤ 1 and b·max(L, b/a) ≤ 4: the terms fall like
            // (b·max(L, b/a)/2)^k / k!),
            // relative: with t = e^-s, I = ∫_L^∞ e^(-as) (1 - e^-s)^(b-1) ds / B,
            // L = -ln x, and (1 - e^-s)^(b-1) = s^(b-1) Σ c_k s^k (the powers of
            // (1 - e^-s)/s by Miller's recurrence), so that
            // I = Γ(a+b)/(Γ(a) a^b) Σ c_k (b)_k Q(b + k, aL) / a^k — the
            // continued fraction near x = 1 cancels a·ε of its digits there
            // (the t distribution of a large df); this series loses none
            double beta_large_small(double a, double b, double y) noexcept {
                constexpr int K = 30;
                double f[K], c[K];
                double fact = 1;
                for (int k = 0; k < K; ++k) {
                    fact *= double(k + 1);
                    f[k] = ((k & 1) ? -1.0 : 1.0) / fact;   // (1 - e^-s)/s = Σ (-1)^k s^k / (k+1)!
                }
                const double beta = b - 1.0;
                c[0] = 1;
                for (int k = 1; k < K; ++k) {
                    double acc = 0;
                    for (int j = 1; j <= k; ++j) {
                        acc += ((beta + 1.0) * j - k) * f[j] * c[k - j];
                    }
                    c[k] = acc / k;
                }
                const double L = -std::log1p(-y);
                const double z = a * L;
                double q = gamma_pq(b, z).q;
                double pre = gamma_prefix(b, z);   // z^(b+k) e^-z / Γ(b+k)
                double rising = 1, power = 1, sum = 0;
                for (int k = 0; k < K; ++k) {
                    const double term = c[k] * rising * q * power;
                    sum += term;
                    if (k >= 2 && std::fabs(term) <= 1e-17 * std::fabs(sum)) {
                        break;
                    }
                    // Q(b + k + 1, z) = Q(b + k, z) + z^(b+k) e^-z / Γ(b + k + 1)
                    q += pre / (b + k);
                    pre *= z / (b + k);
                    rising *= b + k;
                    power /= a;
                }
                const double r = std::exp((a + b - 0.5) * std::log1p(b / a) - b + stirling_correction(a + b) - stirling_correction(a));
                return r * sum;
            }
        }

        BetaPair beta_pair(double a, double b, double x, double y) noexcept {
            if (!(a > 0) || !(b > 0) || std::isinf(a) || std::isinf(b) || !(x >= 0 && x <= 1) || !(y >= 0 && y <= 1)) {
                return {SpecialNaN, SpecialNaN};
            }
            if (x == 0) {
                return {0.0, 1.0};
            }
            if (y == 0) {
                return {1.0, 0.0};
            }
            const double big = std::max(a, b), small = std::min(a, b);
            if (small + small * (small / big) >= UniformFrom) {
                BetaPair r;
                if (beta_uniform(a, b, x, y, r)) {
                    return r;
                }
            }
            const bool big_a = a >= b;
            const double lnx = big_a ? -std::log1p(-y) : -std::log1p(-x);   // ln(1/x) of the large parameter's side
            if ((big >= 1000 || (big >= 10 && small <= 1)) && lnx <= 1 && small * std::max(lnx, small / big) <= 4) {
                // the large parameter's side by the series (its ln(1/x) ≤ 1: within the
                // expansion's reach), its complement (if it is the smaller) by the
                // fraction on the small parameter's side
                const double e = big_a ? beta_large_small(a, b, y) : beta_large_small(b, a, x);
                if (e <= 0.5) {
                    return big_a ? BetaPair{e, 1.0 - e} : BetaPair{1.0 - e, e};
                }
                const double sa = big_a ? b : a, la = big_a ? a : b, sx = big_a ? y : x, sy = big_a ? x : y;
                const double c = beta_by_fraction(sa, la, sx, sy, beta_prefix(sa, la, sx, sy));
                return big_a ? BetaPair{1.0 - c, c} : BetaPair{c, 1.0 - c};
            }
            const bool swap = x * (a + b + 2.0) > a + 1.0;
            if (swap) {
                std::swap(a, b);
                std::swap(x, y);
            }
            const double pre = beta_prefix(a, b, x, y);
            const double i = pre == 0 ? 0.0 : beta_by_fraction(a, b, x, y, pre);
            return swap ? BetaPair{1.0 - i, i} : BetaPair{i, 1.0 - i};
        }

        BetaRoot beta_inverse(double a, double b, double p, double q) noexcept {
            if (!(a > 0) || !(b > 0) || std::isinf(a) || std::isinf(b) || !(p >= 0 && p <= 1) || !(q >= 0 && q <= 1)) {
                return {SpecialNaN, SpecialNaN};
            }
            if (p == 0) {
                return {0.0, 1.0};
            }
            if (q == 0) {
                return {1.0, 0.0};
            }
            // the lower tail of (A, B): I_X(A, B) = t ≤ ½; the upper tail of (a, b) is the lower one of (b, a)
            const bool swap = q < p;
            const double A = swap ? b : a, B = swap ? a : b, t = swap ? q : p;
            double x = -1;
            if (A >= 1 && B >= 1) {
                // Abramowitz and Stegun 26.5.22
                const double yp = -ndtri(t);
                const double lam = (yp * yp - 3.0) / 6.0;
                const double h = 2.0 / (1.0 / (2.0 * A - 1.0) + 1.0 / (2.0 * B - 1.0));
                const double w = yp * std::sqrt(h + lam) / h - (1.0 / (2.0 * B - 1.0) - 1.0 / (2.0 * A - 1.0)) * (lam + 5.0 / 6.0 - 2.0 / (3.0 * h));
                x = A / (A + B * std::exp(2.0 * w));
            }
            if (!(x > 0 && x < 1)) {
                // I ≈ x^A / (A B(A, B)) near 0, also where 26.5.22's e^(2w)
                // passes the doubles (a tiny t: x 0), never the mean, which
                // above ½ (A > B) has the iteration on y = 1 - x, where a
                // root near 0 is lost; a root below the doubles (a small A
                // of a tiny t) is 0, as the leading term says: where e^lx
                // rounds to 0 (lx below -745.13, not only below -745.2,
                // where the start fell to the mean and gave 4.44e-16;
                // DESIGN 1634)
                const double lx = (std::log(t) + std::log(A) + log_beta(A, B)) / A;
                x = std::exp(lx);
                if (x == 0) {
                    return swap ? BetaRoot{1.0, 0.0} : BetaRoot{0.0, 1.0};
                }
                const double mean = A / (A + B);
                if (!(x < mean)) {
                    x = mean;
                }
            }
            if (!(x > 0 && x < 1)) {
                x = A / (A + B);
            }
            // the iteration on the smaller of x and y = 1 - x, so that a root
            // near 1 keeps its distance to 1 (the t quantile of a large df)
            const bool on_y = x > 0.5;
            double v = on_y ? 1.0 - x : x;
            double lo = 0, hi = 1;   // the bracket of v
            for (int it = 0; it < 300; ++it) {
                const double xv = on_y ? 1.0 - v : v, yv = on_y ? v : 1.0 - v;
                const BetaPair r = beta_pair(A, B, xv, yv);
                const double f = r.i - t;   // increasing in x
                if (f == 0) {
                    break;
                }
                if ((f < 0) != on_y) {
                    lo = v;
                } else {
                    hi = v;
                }
                const double pre = beta_prefix(A, B, xv, yv);
                const double dens = pre / (xv * yv);
                double next = -1;
                if (dens > 0 && std::isfinite(dens)) {
                    const double slope = on_y ? -dens : dens;
                    const double curv = ((A - 1.0) / xv - (B - 1.0) / yv) * (on_y ? -1.0 : 1.0);   // (d/dv) ln |f'|
                    const double step = f / slope;
                    const double h = 1.0 - 0.5 * step * curv;
                    next = v - (h > 0.5 && h < 2.0 ? step / h : step);
                } else if (v < LeastNormal && pre > 0 && std::isfinite(pre)) {
                    // a subnormal v whose density passes the doubles: Newton's
                    // step as f / pre · x y, which is a subnormal itself
                    const double step = f / pre * (xv * yv);
                    next = v - (on_y ? -step : step);
                }
                if (v < LeastNormal && next >= 0 && std::fabs(next - v) <= 2 * SubnormalSpacing) {
                    // below the normal doubles the steps land on the
                    // subnormal nearest the root, which is then an end of
                    // the bracket: taken as it is, not the bracket's middle
                    // (up to 3 spacings off)
                    v = next;
                    break;
                }
                if (!(next > lo && next < hi)) {
                    next = lo > 0 && hi / lo > 4 ? geometric_middle(lo, hi) : lo == 0 ? 0.0625 * hi : 0.5 * (lo + hi);
                }
                if (step_done(next, v)) {
                    v = next;
                    break;
                }
                v = next;
            }
            const double rx = on_y ? 1.0 - v : v, ry = on_y ? v : 1.0 - v;
            return swap ? BetaRoot{ry, rx} : BetaRoot{rx, ry};
        }

        double deviance(double x, double m) noexcept {
            if (x == 0) {
                return m;
            }
            // m ((1 + t) (ln(1 + t) - t) + t²), t = (x - m) / m
            const double t = (x - m) / m;
            return m * ((1.0 + t) * log1pmx(t) + t * t);
        }

        double deviance(double x, double m, double diff) noexcept {
            if (x == 0) {
                return m;
            }
            const double t = diff / m;
            return m * ((1.0 + t) * log1pmx(t) + t * t);
        }
    }

    double erf_inv(double x) noexcept {
        if (!(x >= -1 && x <= 1)) {
            return detail::SpecialNaN;
        }
        if (x == 1 || x == -1) {
            return std::copysign(detail::SpecialInf, x);
        }
        const double ax = std::fabs(x);
        double z;
        if (ax <= 0.85) {
            z = detail::ndtri_center(0.5 * ax);
        } else {
            z = detail::ndtri_tail(0.5 * (1.0 - ax));
        }
        return std::copysign(detail::times_sqrt1_2(z), x);
    }

    double erfc_inv(double x) noexcept {
        if (!(x >= 0 && x <= 2)) {
            return detail::SpecialNaN;
        }
        if (x == 0) {
            return detail::SpecialInf;
        }
        if (x == 2) {
            return -detail::SpecialInf;
        }
        const double p = 0.5 * x;
        double z;
        if (std::fabs(p - 0.5) <= 0.425) {
            z = -detail::ndtri_center(p - 0.5);
        } else if (p < 0.5) {
            z = detail::ndtri_tail_log(std::log(x) - 0.6931471805599453);   // ln(x/2): x/2 may underflow
        } else {
            z = -detail::ndtri_tail(0.5 * (2.0 - x));
        }
        return detail::times_sqrt1_2(z);
    }

    double gamma_p(double a, double x) noexcept {
        return detail::gamma_pq(a, x).p;
    }

    double gamma_q(double a, double x) noexcept {
        return detail::gamma_pq(a, x).q;
    }

    double gamma_p_inv(double a, double p) noexcept {
        return detail::gamma_inverse(a, p, 1.0 - p);
    }

    double gamma_q_inv(double a, double q) noexcept {
        return detail::gamma_inverse(a, 1.0 - q, q);
    }

    double beta_inc(double a, double b, double x) noexcept {
        return detail::beta_pair(a, b, x, 1.0 - x).i;
    }

    double beta_inc_inv(double a, double b, double p) noexcept {
        return detail::beta_inverse(a, b, p, 1.0 - p).x;
    }

    double log_beta(double a, double b) noexcept {
        if (!(a > 0) || !(b > 0)) {
            return detail::SpecialNaN;
        }
        if (std::isinf(a) || std::isinf(b)) {
            return -detail::SpecialInf;
        }
        const double big = std::max(a, b), small = std::min(a, b);
        if (big < 10) {
            return detail::log_gamma(a) + detail::log_gamma(b) - detail::log_gamma(a + b);
        }
        using detail::stirling_correction;
        if (small >= 10) {
            // ½ ln 2π - ½ ln b + (a - ½) ln(a / (a + b)) + b ln(b / (a + b)) + corr(a) + corr(b) - corr(a + b)
            return detail::HalfLog2Pi - 0.5 * std::log(b) - (a - 0.5) * std::log1p(b / a) - b * std::log1p(a / b) + stirling_correction(a) +
                   stirling_correction(b) - stirling_correction(a + b);
        }
        // ln Γ(small) + ln Γ(big) - ln Γ(big + small), the last two by Stirling's correction
        return detail::log_gamma(small) - (big - 0.5) * std::log1p(small / big) - small * std::log(big + small) + small +
               stirling_correction(big) - stirling_correction(big + small);
    }

    double digamma(double x) noexcept {
        if (std::isnan(x) || x == -detail::SpecialInf) {
            return detail::SpecialNaN;
        }
        if (x == detail::SpecialInf) {
            return x;
        }
        if (x <= 0) {
            const double n = std::nearbyint(x);
            if (x == n) {
                return detail::SpecialNaN;   // a pole
            }
            // ψ(x) = ψ(1 - x) - π / tan(πx), the tangent of the distance to the nearest integer
            return digamma(1.0 - x) - detail::Pi / std::tan(detail::Pi * (x - n));
        }
        const double d = (x - detail::tables::digamma_root_hi) - detail::tables::digamma_root_lo;
        if (std::fabs(d) < 0.2) {
            double s = 0;
            for (int k = 29; k >= 0; --k) {
                s = s * d + detail::tables::digamma_taylor[k];
            }
            return s * d;
        }
        double r = 0;
        while (x < 10) {
            r -= 1.0 / x;
            x += 1.0;
        }
        const double x2 = 1.0 / (x * x);
        return r + std::log(x) - 0.5 / x -
               x2 * (1.0 / 12 - x2 * (1.0 / 120 - x2 * (1.0 / 252 - x2 * (1.0 / 240 - x2 * (1.0 / 132 - x2 * (691.0 / 32760 - x2 / 12))))));
    }

    double log1pmx(double x) noexcept {
        if (std::isnan(x) || x < -1) {
            return detail::SpecialNaN;
        }
        if (x == -1) {
            return -detail::SpecialInf;
        }
        if (x >= -0.57 && x <= 1.3) {
            // ln(1 + x) = 2 atanh(y), y = x / (2 + x): -x·y + 2y Σ_(k≥1) y^2k / (2k + 1)
            const double y = x / (2.0 + x);
            const double y2 = y * y;
            // the terms y2^(k-1) / (2k + 1) while above 1e-17 of the first:
            // 22 for |y| ≤ 0.4, fewer nearer 0; two chains (even and odd k)
            const int n = y2 < 0.0025 ? 8 : y2 < 0.04 ? 13 : 22;
            const double y4 = y2 * y2;
            double even = 0, odd = 0;   // k odd: 1, 3, 5 …; k even: 2, 4, 6 …
            for (int k = n - (n % 2 == 0 ? 1 : 0); k >= 1; k -= 2) {
                odd = odd * y4 + 1.0 / (2 * k + 1);
                even = even * y4 + (k + 1 <= n ? 1.0 / (2 * k + 3) : 0.0);
            }
            const double s = odd + y2 * even;
            return 2.0 * y * y2 * s - x * y;
        }
        return std::log1p(x) - x;
    }
}
