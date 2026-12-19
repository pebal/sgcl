//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The distributions of sgcl/math/distributions.h (DESIGN 627): each one's
// functions through the special functions (special_detail.h). The
// binomial and Poisson masses by Loader's saddle-point form ("Fast and
// accurate computation of binomial probabilities", 2000): Stirling's
// corrections and the deviance x ln(x/m) + m - x, so that n of 10^15 keeps
// its digits; the gamma draws by Marsaglia and Tsang's method (2000).
#include <src/math/special_detail.h>

#include <sgcl/core/aliases.h>
#include <sgcl/math/distributions.h>
#include <sgcl/math/random.h>
#include <sgcl/math/special.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

namespace sgcl::inline v1::math {
    namespace {
        using detail::SpecialInf;
        using detail::SpecialNaN;
        constexpr double InvSqrt2Pi = 0.3989422804014327;
        constexpr double TwoPi = 6.283185307179586;

        [[noreturn]] void bad(const char* what) {
            throw invalid_argument(std::string("sgcl::math::") + what);
        }

        bool finite(double x) noexcept {
            return std::isfinite(x);
        }

        bool is_probability(double p) noexcept {
            return p >= 0 && p <= 1;
        }

        // ln(x^a e^-x / Γ(a)), the gamma density's logarithm before 1/x
        double log_gamma_prefix(double a, double x) noexcept {
            if (a >= 10) {
                return 0.5 * std::log(a / TwoPi) + a * log1pmx((x - a) / a) - detail::stirling_correction(a);
            }
            return a * std::log(x) - x - detail::log_gamma(a);
        }

        // (1 + c z)³ d of Marsaglia and Tsang, a gamma variate of shape k ≥ 1
        double gamma_variate(random& r, double k) noexcept {
            if (k < 1) {
                // Γ(k + 1) U^(1/k)
                const double u = 1.0 - r.next_double();
                return gamma_variate(r, k + 1.0) * std::pow(u, 1.0 / k);
            }
            const double d = k - 1.0 / 3.0;
            const double c = 1.0 / std::sqrt(9.0 * d);
            for (;;) {
                double z, v;
                do {
                    z = r.next_normal();
                    v = 1.0 + c * z;
                } while (v <= 0);
                v = v * v * v;
                const double u = 1.0 - r.next_double();
                const double z2 = z * z;
                if (u < 1.0 - 0.0331 * z2 * z2 || std::log(u) < 0.5 * z2 + d * (1.0 - v + std::log(v))) {
                    return d * v;
                }
            }
        }

        // The least k in [0, kmax] with pred(k) (false below it, true from
        // it on), from a guess: a doubling bracket, then bisection
        template<class Pred>
        uint64_t least(uint64_t guess, uint64_t kmax, Pred pred) noexcept {
            guess = std::min(guess, kmax);
            uint64_t lo, hi;   // pred(lo - 1) false or lo = 0; pred(hi) true
            if (pred(guess)) {
                hi = guess;
                uint64_t step = 1;
                lo = guess;
                for (;;) {
                    if (lo == 0) {
                        return 0;
                    }
                    const uint64_t below = lo > step ? lo - step : 0;
                    if (!pred(below)) {
                        lo = below + 1;
                        break;
                    }
                    hi = below;
                    lo = below;
                    step *= 2;
                }
            } else {
                lo = guess + 1;
                uint64_t step = 1;
                for (;;) {
                    if (lo > kmax) {
                        return kmax;
                    }
                    const uint64_t above = kmax - lo > step ? lo + step : kmax;
                    if (pred(above)) {
                        hi = above;
                        break;
                    }
                    if (above == kmax) {
                        return kmax;
                    }
                    lo = above + 1;
                    step *= 2;
                }
            }
            while (lo < hi) {
                const uint64_t mid = lo + (hi - lo) / 2;
                if (pred(mid)) {
                    hi = mid;
                } else {
                    lo = mid + 1;
                }
            }
            return lo;
        }

        uint64_t to_count(double x, uint64_t kmax) noexcept {
            if (!(x > 0)) {
                return 0;
            }
            if (x >= double(kmax)) {
                return kmax;
            }
            return uint64_t(x);
        }

        // The far tails (DESIGN 1634): where a beta or gamma variable falls
        // below the least normal double, 2.2e-308, it has lost its digits
        // (a subnormal) or passed the doubles (0), while the quantile or the
        // probability built from it may still be a double; there both come
        // from the tail's leading term, exact to rounding at such x: the
        // gamma's and student_t's formed as m 2^e (Scaled below), fisher_f's
        // in logs
        constexpr double Eps = std::numeric_limits<double>::epsilon();
        constexpr double LeastNormal = std::numeric_limits<double>::min();
        constexpr double LogLeastNormal = -708.39641853226408;   // ln 2.2250738585072014e-308

        // ln(a B(a, b)) = ln(Γ(1 + a) Γ(b) / Γ(a + b)), without the
        // cancellation of ln a against ln B(a, b) ≈ ln(1/a) of a small a
        // (each near ln(1/a), their sum O(a), which a quotient by a takes
        // to the root)
        double log_a_beta(double a, double b) noexcept {
            if (a >= 1) {
                return std::log(a) + log_beta(a, b);
            }
            if (b < 10) {
                return detail::lgamma1p(a) + detail::log_gamma(b) - detail::log_gamma(a + b);
            }
            // ln Γ(b) - ln Γ(a + b) by Stirling's correction, as log_beta takes it
            using detail::stirling_correction;
            return detail::lgamma1p(a) - (b - 0.5) * std::log1p(a / b) - a * std::log(b + a) + a + stirling_correction(b) -
                   stirling_correction(a + b);
        }

        // S = 2F1(a, 1 - b; a + 1; x) = Σ_n a/(a + n) (1 - b)_n x^n / n! and
        // x dS/dx, for x = e^lx below the least normal double: I_x(a, b) =
        // x^a S / (a B(a, b)). A term's factor (n - b) x / n is (n x - z) / n,
        // z = b x below 2 (b ≤ 9e307), n x below 1e-305: S is 1 to the last
        // digit unless b passes about 1e290, and then the terms fall as
        // z^n / n!
        struct SmallSeries {
            double s, ds;
        };

        SmallSeries small_series(double a, double b, double lx) noexcept {
            const double x = std::exp(lx), z = std::exp(std::log(b) + lx);
            double c = 1, s = 1, ds = 0;
            for (int n = 1; n < 200; ++n) {
                c *= (n * x - z) / n;
                const double t = a / (a + n) * c;
                s += t;
                ds += n * t;
                if (!(std::fabs(n * t) > 1e-17 * s)) {
                    break;
                }
            }
            return {s, ds};
        }

        // ln I_x(a, b) of x = e^lx below the least normal double
        double small_beta_log_i(double a, double b, double lx) noexcept {
            return a * lx + std::log(small_series(a, b, lx).s) - log_a_beta(a, b);
        }

        // ln x of the root of I_x(a, b) = p (lnp = ln p > -∞) where the root
        // lies below the least normal double: Newton on a ln x + ln S =
        // ln p + ln(a B(a, b)) in ln x from S = 1 (the leading term; one
        // step where S is 1). Where S is not 1 (b above 1e290) it falls
        // with x and x^a S is about Γ(1 + a) P(a, z) / z^a · x^a, whose
        // logarithm is concave in ln x as ln P(a, z) is in ln z: the steps
        // from the leading term, below the root, rise to it without passing
        double small_beta_log_root(double a, double b, double lnp) noexcept {
            const double c = lnp + log_a_beta(a, b);
            double v = c / a;
            if (std::isinf(v)) {
                return v;   // a shape a below the doubles' reach: the root 0
            }
            for (int it = 0; it < 50; ++it) {
                const SmallSeries r = small_series(a, b, v);
                const double step = (a * v + std::log(r.s) - c) / (a + r.ds / r.s);
                v -= step;
                if (!(std::fabs(step) > 4 * Eps * std::fabs(v))) {
                    break;
                }
            }
            return v;
        }

        // A positive value m 2^e, m in [½, 1), e past the doubles' exponents
        // where need be: the leading terms of the gamma and of student_t are
        // formed in it, so that only their last step rounds into the
        // subnormals. A logarithm would not do near the least normal double:
        // e^l of l near -708 carries |l| ε/2 of l's own rounding, 8e-14,
        // hundreds of spacings of a result there (DESIGN 1634, round 1)
        struct Scaled {
            double m;
            int64_t e;
        };

        constexpr int64_t ScaledFar = int64_t(1) << 40;   // 2^±ScaledFar: past every double

        Scaled scaled(double m, int64_t e = 0) noexcept {
            int k = 0;
            const double f = std::frexp(m, &k);
            return {f, e + k};
        }

        double value(const Scaled& v) noexcept {
            return std::ldexp(v.m, int(std::clamp<int64_t>(v.e, -4096, 4096)));
        }

        // f 2^(q + lo) of a split exponent (q its leading part, lo its rest)
        Scaled scaled_exp2(double f, double q, double lo) noexcept {
            const double n = std::nearbyint(q);
            return scaled(f * std::exp2((q - n) + lo), int64_t(n));
        }

        // v^a: m^a times 2^(e a), e a split into q and its rest by fma, so the
        // power's digits do not depend on how far e lies; for an a above 512,
        // where m^a may underflow, 2^(a log2 m) joins the exponent (its
        // rounding, a log2 m ε, is the power's own condition)
        Scaled scaled_pow(const Scaled& v, double a) noexcept {
            const double e = double(v.e), q = e * a, l = std::log2(v.m) * a;
            if (!(std::fabs(q + l) < 1e6)) {
                return {0.5, q + l < 0 ? -ScaledFar : ScaledFar};
            }
            const double lo = std::fma(e, a, -q);
            if (a < 512) {
                return scaled_exp2(std::pow(v.m, a), q, lo);
            }
            const double n = std::nearbyint(q + l);
            return scaled(std::exp2(((q - n) + l) + lo), int64_t(n));
        }

        // v^(1/a): e/a split into q and its rest e - q a (exact by fma) over a
        Scaled scaled_root(const Scaled& v, double a) noexcept {
            const double e = double(v.e), q = e / a, l = std::log2(v.m) / a;
            if (!(std::fabs(q + l) < 1e6)) {
                return {0.5, q + l < 0 ? -ScaledFar : ScaledFar};
            }
            const double lo = std::fma(-q, a, e) / a;
            if (a > 1.0 / 512) {
                return scaled_exp2(std::pow(v.m, 1.0 / a), q, lo);
            }
            const double n = std::nearbyint(q + l);
            return scaled(std::exp2(((q - n) + l) + lo), int64_t(n));
        }

        // v c (c > 0) by one rounding, also where it lands among the
        // subnormals: there both factors are made normal, their product
        // rounds once
        double scaled_times(const Scaled& v, double c) noexcept {
            const Scaled w = scaled(c);
            const int64_t e = v.e + w.e;   // v c = v.m w.m 2^e, v.m w.m in [¼, 1)
            if (e >= -1019) {
                return value({v.m * w.m, e});
            }
            if (e < -1100) {
                return 0.0;   // below 2^-1100: 0, as its rounding is
            }
            return std::ldexp(v.m, int(e) + 100) * std::ldexp(w.m, -100);
        }

        // θ x of the root x of P(a, x) = p: θ x itself, but where x lies below
        // 2^-1024 and θ above 1 (θ x has the digits x lost, over 2 units in
        // the last place), θ (p Γ(1 + a))^(1/a) of P = x^a / Γ(1 + a) (1 +
        // O(x)), formed scaled: a few units in its last place, a subnormal
        // within a spacing. There a is below 1.06 (a root of a larger shape
        // is above 2^-1024 for every positive double p)
        double scaled_gamma_root(double a, double theta, double x, double p) noexcept {
            if (std::isnan(x) || x >= 0x1p-1024 || !(theta > 1) || p == 0) {
                return theta * x;
            }
            const Scaled sp = scaled(p);
            return scaled_times(scaled_root(scaled(sp.m * std::tgamma(1.0 + a), sp.e), a), theta);
        }

        // P(a, y) and Q(a, y) of y = x / θ, x > 0: y itself where its rounding
        // costs P at most 2 units in the last place (y from 2^-1024, θ 1, or a
        // 1, where P = y, which x / θ gives correctly rounded); below,
        // P = y^a / Γ(1 + a) (1 + O(y)), formed scaled from x and θ (an e^-1
        // or larger P from logarithms, which cost it at most one unit)
        detail::GammaPQ gamma_tails(double a, double x, double theta) noexcept {
            const double y = x / theta;
            if (y >= 0x1p-1024 || theta == 1 || a == 1) {
                return detail::gamma_pq(a, y);
            }
            const double lp = a * (std::log(x) - std::log(theta)) - detail::lgamma1p(a);
            if (lp > -1) {
                return {std::exp(lp), -std::expm1(lp)};
            }
            const Scaled sx = scaled(x), st = scaled(theta);
            const double pv = scaled_times(scaled_pow(scaled(sx.m / st.m, sx.e - st.e), a), 1.0 / std::tgamma(1.0 + a));
            return {pv, 1.0 - pv};
        }
    }

    // ---- normal

    normal::normal(double mean, double sd)
    : _mean(mean)
    , _sd(sd) {
        if (!finite(mean) || !(sd > 0) || !finite(sd)) {
            bad("normal: a finite mean and a standard deviation above 0 wanted");
        }
    }

    double normal::variance() const noexcept {
        return _sd * _sd;
    }

    double normal::pdf(double x) const noexcept {
        const double z = (x - _mean) / _sd;
        // e^(-z²/2) with the rounding of z² taken in: z² = h + e exactly
        const double h = z * z;
        const double e = std::fma(z, z, -h);
        return std::exp(-0.5 * h) * (1.0 - 0.5 * e) * InvSqrt2Pi / _sd;
    }

    double normal::log_pdf(double x) const noexcept {
        const double z = (x - _mean) / _sd;
        return -0.5 * z * z - std::log(_sd) - detail::HalfLog2Pi;
    }

    double normal::cdf(double x) const noexcept {
        return detail::normal_cdf((x - _mean) / _sd);
    }

    double normal::sf(double x) const noexcept {
        return detail::normal_sf((x - _mean) / _sd);
    }

    double normal::quantile(double p) const noexcept {
        return _mean + _sd * detail::ndtri(p);
    }

    double normal::isf(double q) const noexcept {
        return _mean - _sd * detail::ndtri(q);
    }

    double normal::sample(random& r) const noexcept {
        return _mean + _sd * r.next_normal();
    }

    // ---- lognormal

    lognormal::lognormal(double mu, double sigma)
    : _mu(mu)
    , _sigma(sigma) {
        if (!finite(mu) || !(sigma > 0) || !finite(sigma)) {
            bad("lognormal: a finite mu and a sigma above 0 wanted");
        }
    }

    double lognormal::mean() const noexcept {
        return std::exp(_mu + 0.5 * _sigma * _sigma);
    }

    double lognormal::variance() const noexcept {
        const double s2 = _sigma * _sigma;
        return std::expm1(s2) * std::exp(2.0 * _mu + s2);
    }

    double lognormal::pdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (!(x > 0) || std::isinf(x)) {
            return 0.0;
        }
        return normal(_mu, _sigma).pdf(std::log(x)) / x;
    }

    double lognormal::log_pdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (!(x > 0) || std::isinf(x)) {
            return -SpecialInf;
        }
        const double l = std::log(x);
        return normal(_mu, _sigma).log_pdf(l) - l;
    }

    double lognormal::cdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (!(x > 0)) {
            return 0.0;
        }
        return detail::normal_cdf((std::log(x) - _mu) / _sigma);
    }

    double lognormal::sf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (!(x > 0)) {
            return 1.0;
        }
        return detail::normal_sf((std::log(x) - _mu) / _sigma);
    }

    double lognormal::quantile(double p) const noexcept {
        return std::exp(_mu + _sigma * detail::ndtri(p));
    }

    double lognormal::isf(double q) const noexcept {
        return std::exp(_mu - _sigma * detail::ndtri(q));
    }

    double lognormal::sample(random& r) const noexcept {
        return std::exp(_mu + _sigma * r.next_normal());
    }

    // ---- uniform

    uniform::uniform(double lower, double upper)
    : _lower(lower)
    , _upper(upper) {
        if (!finite(lower) || !finite(upper) || !(lower < upper) || !finite(upper - lower)) {
            bad("uniform: finite bounds, lower below upper, wanted");
        }
    }

    double uniform::mean() const noexcept {
        return 0.5 * _lower + 0.5 * _upper;
    }

    double uniform::variance() const noexcept {
        const double w = _upper - _lower;
        return w * w / 12.0;
    }

    double uniform::pdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        return x >= _lower && x <= _upper ? 1.0 / (_upper - _lower) : 0.0;
    }

    double uniform::log_pdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        return x >= _lower && x <= _upper ? -std::log(_upper - _lower) : -SpecialInf;
    }

    double uniform::cdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        return x <= _lower ? 0.0 : x >= _upper ? 1.0 : (x - _lower) / (_upper - _lower);
    }

    double uniform::sf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        return x <= _lower ? 1.0 : x >= _upper ? 0.0 : (_upper - x) / (_upper - _lower);
    }

    double uniform::quantile(double p) const noexcept {
        if (!is_probability(p)) {
            return SpecialNaN;
        }
        return p == 1 ? _upper : _lower + p * (_upper - _lower);
    }

    double uniform::isf(double q) const noexcept {
        if (!is_probability(q)) {
            return SpecialNaN;
        }
        return q == 1 ? _lower : _upper - q * (_upper - _lower);
    }

    double uniform::sample(random& r) const noexcept {
        return _lower + r.next_double() * (_upper - _lower);
    }

    // ---- exponential

    exponential::exponential(double rate)
    : _rate(rate) {
        if (!(rate > 0) || !finite(rate)) {
            bad("exponential: a finite rate above 0 wanted");
        }
    }

    double exponential::mean() const noexcept {
        return 1.0 / _rate;
    }

    double exponential::variance() const noexcept {
        return 1.0 / (_rate * _rate);
    }

    double exponential::pdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        return x < 0 ? 0.0 : _rate * std::exp(-_rate * x);
    }

    double exponential::log_pdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        return x < 0 ? -SpecialInf : std::log(_rate) - _rate * x;
    }

    double exponential::cdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        return x <= 0 ? 0.0 : -std::expm1(-_rate * x);
    }

    double exponential::sf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        return x <= 0 ? 1.0 : std::exp(-_rate * x);
    }

    double exponential::quantile(double p) const noexcept {
        if (!is_probability(p)) {
            return SpecialNaN;
        }
        return -std::log1p(-p) / _rate;
    }

    double exponential::isf(double q) const noexcept {
        if (!is_probability(q)) {
            return SpecialNaN;
        }
        return -std::log(q) / _rate;
    }

    double exponential::sample(random& r) const noexcept {
        return r.next_exponential(_rate);
    }

    // ---- gamma

    gamma_dist::gamma_dist(double shape, double scale)
    : _shape(shape)
    , _scale(scale) {
        if (!(shape > 0) || !finite(shape) || !(scale > 0) || !finite(scale)) {
            bad("gamma_dist: a finite shape and scale above 0 wanted");
        }
    }

    double gamma_dist::mean() const noexcept {
        return _shape * _scale;
    }

    double gamma_dist::variance() const noexcept {
        return _shape * _scale * _scale;
    }

    double gamma_dist::pdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (x < 0 || std::isinf(x)) {
            return 0.0;
        }
        if (x == 0) {
            return _shape < 1 ? SpecialInf : _shape == 1 ? 1.0 / _scale : 0.0;
        }
        const double y = x / _scale;
        const double pre = detail::gamma_prefix(_shape, y);
        if (pre > 0 && std::isfinite(pre)) {
            return pre / x;
        }
        return std::exp(log_gamma_prefix(_shape, y) - std::log(x));
    }

    double gamma_dist::log_pdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (x < 0 || std::isinf(x)) {
            return -SpecialInf;
        }
        if (x == 0) {
            return _shape < 1 ? SpecialInf : _shape == 1 ? -std::log(_scale) : -SpecialInf;
        }
        return log_gamma_prefix(_shape, x / _scale) - std::log(x);
    }

    double gamma_dist::cdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        return x <= 0 ? 0.0 : gamma_tails(_shape, x, _scale).p;
    }

    double gamma_dist::sf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        return x <= 0 ? 1.0 : gamma_tails(_shape, x, _scale).q;
    }

    double gamma_dist::quantile(double p) const noexcept {
        return scaled_gamma_root(_shape, _scale, detail::gamma_inverse(_shape, p, 1.0 - p), p);
    }

    double gamma_dist::isf(double q) const noexcept {
        return scaled_gamma_root(_shape, _scale, detail::gamma_inverse(_shape, 1.0 - q, q), 1.0 - q);
    }

    double gamma_dist::sample(random& r) const noexcept {
        return _scale * gamma_variate(r, _shape);
    }

    // ---- beta

    beta_dist::beta_dist(double a, double b)
    : _a(a)
    , _b(b) {
        if (!(a > 0) || !finite(a) || !(b > 0) || !finite(b)) {
            bad("beta_dist: finite a and b above 0 wanted");
        }
    }

    double beta_dist::mean() const noexcept {
        return _a / (_a + _b);
    }

    double beta_dist::variance() const noexcept {
        const double s = _a + _b;
        return _a / s * (_b / s) / (s + 1.0);
    }

    namespace {
        // the density at an end: x^(c-1) near 0 of exponent c - 1
        double end_density(double c, double other) noexcept {
            if (c < 1) {
                return SpecialInf;
            }
            if (c == 1) {
                return other;   // 1 / B(1, other) = other
            }
            return 0.0;
        }
    }

    double beta_dist::pdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (x < 0 || x > 1) {
            return 0.0;
        }
        if (x == 0) {
            return end_density(_a, _b);
        }
        if (x == 1) {
            return end_density(_b, _a);
        }
        const double y = 1.0 - x;
        const double pre = detail::beta_prefix(_a, _b, x, y);
        if (pre > 0 && std::isfinite(pre)) {
            return pre / (x * y);
        }
        return std::exp((_a - 1.0) * std::log(x) + (_b - 1.0) * std::log1p(-x) - log_beta(_a, _b));
    }

    double beta_dist::log_pdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (x < 0 || x > 1) {
            return -SpecialInf;
        }
        const double p = pdf(x);
        if (p > 0 && std::isfinite(p) && p > 1e-290) {
            return std::log(p);
        }
        if (x == 0 || x == 1) {
            return std::log(p);
        }
        return (_a - 1.0) * std::log(x) + (_b - 1.0) * std::log1p(-x) - log_beta(_a, _b);
    }

    double beta_dist::cdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (x <= 0) {
            return 0.0;
        }
        if (x >= 1) {
            return 1.0;
        }
        return detail::beta_pair(_a, _b, x, 1.0 - x).i;
    }

    double beta_dist::sf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (x <= 0) {
            return 1.0;
        }
        if (x >= 1) {
            return 0.0;
        }
        return detail::beta_pair(_a, _b, x, 1.0 - x).complement;
    }

    double beta_dist::quantile(double p) const noexcept {
        return detail::beta_inverse(_a, _b, p, 1.0 - p).x;
    }

    double beta_dist::isf(double q) const noexcept {
        return detail::beta_inverse(_a, _b, 1.0 - q, q).x;
    }

    double beta_dist::sample(random& r) const noexcept {
        const double x = gamma_variate(r, _a);
        const double y = gamma_variate(r, _b);
        return x / (x + y);
    }

    // ---- χ²

    chi_squared::chi_squared(double df)
    : _df(df) {
        if (!(df > 0) || !finite(df)) {
            bad("chi_squared: finite degrees of freedom above 0 wanted");
        }
    }

    double chi_squared::mean() const noexcept {
        return _df;
    }

    double chi_squared::variance() const noexcept {
        return 2.0 * _df;
    }

    double chi_squared::pdf(double x) const noexcept {
        return gamma_dist(0.5 * _df, 2.0).pdf(x);
    }

    double chi_squared::log_pdf(double x) const noexcept {
        return gamma_dist(0.5 * _df, 2.0).log_pdf(x);
    }

    double chi_squared::cdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        return x <= 0 ? 0.0 : gamma_tails(0.5 * _df, x, 2.0).p;
    }

    double chi_squared::sf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        return x <= 0 ? 1.0 : gamma_tails(0.5 * _df, x, 2.0).q;
    }

    double chi_squared::quantile(double p) const noexcept {
        return scaled_gamma_root(0.5 * _df, 2.0, detail::gamma_inverse(0.5 * _df, p, 1.0 - p), p);
    }

    double chi_squared::isf(double q) const noexcept {
        return scaled_gamma_root(0.5 * _df, 2.0, detail::gamma_inverse(0.5 * _df, 1.0 - q, q), 1.0 - q);
    }

    double chi_squared::sample(random& r) const noexcept {
        return 2.0 * gamma_variate(r, 0.5 * _df);
    }

    // ---- Student's t

    student_t::student_t(double df)
    : _df(df) {
        if (!(df > 0) || !finite(df)) {
            bad("student_t: finite degrees of freedom above 0 wanted");
        }
    }

    double student_t::mean() const noexcept {
        return _df > 1 ? 0.0 : SpecialNaN;
    }

    double student_t::variance() const noexcept {
        return _df > 2 ? _df / (_df - 2.0) : _df > 1 ? SpecialInf : SpecialNaN;
    }

    double student_t::pdf(double x) const noexcept {
        return std::exp(log_pdf(x));
    }

    double student_t::log_pdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (std::isinf(x)) {
            return -SpecialInf;
        }
        return -log_beta(0.5 * _df, 0.5) - 0.5 * std::log(_df) - 0.5 * (_df + 1.0) * std::log1p(x * x / _df);
    }

    namespace {
        // ½ I_x(ν/2, ½) of x = ν / (ν + t²) and its complement, both full precision
        detail::BetaPair t_tails(double df, double t) noexcept {
            if (std::isinf(t)) {
                return {0.0, 1.0};
            }
            const double t2 = t * t, s = df + t2;
            if (s <= std::numeric_limits<double>::max()) {
                const double x = df / s;
                // x from 2^-1024: its rounding costs the tail at most ν units
                // in its last place, the base's form kept
                if (x >= 0x1p-1024) {
                    const detail::BetaPair r = detail::beta_pair(0.5 * df, 0.5, x, t2 / s);
                    return {0.5 * r.i, 0.5 + 0.5 * r.complement};
                }
            }
            // t² or ν + t² past the doubles (|t| above 1.3e154), or x below
            // 2^-1024: x = (ν / (m² + ν 2^-2e)) 2^-2e of t = m 2^e, formed
            // scaled, and where it is below the least normal, ½ I_x by the
            // leading term, ½ x^(ν/2) / ((ν/2) B(ν/2, ½)) (S is 1 there: b = ½)
            int te = 0;
            const double tm = std::frexp(std::fabs(t), &te);
            const double den = tm * tm + std::ldexp(df, -2 * te);
            const Scaled sd = scaled(df);
            const Scaled x = scaled(sd.m / den, sd.e - 2 * int64_t(te));
            const double xv = value(x);
            if (xv < LeastNormal) {
                const double f = scaled_times(scaled_pow(x, 0.5 * df), 0.5 * std::exp(-log_a_beta(0.5 * df, 0.5)));
                return {f, 1.0 - f};
            }
            const detail::BetaPair r = detail::beta_pair(0.5 * df, 0.5, xv, tm * tm / den);
            return {0.5 * r.i, 0.5 + 0.5 * r.complement};
        }

        // t of the lower tail probability p ≤ ½ (negative)
        double t_lower(double df, double p) noexcept {
            if (p == 0.5) {
                return 0.0;
            }
            if (p == 0) {
                return -SpecialInf;
            }
            const double target = 2.0 * p;
            const detail::BetaRoot r = detail::beta_inverse(0.5 * df, 0.5, target, 1.0 - target);
            if (r.x >= 0x1p-1023) {
                // the base's form where x's rounding costs t at most a unit
                // in its last place and t² = ν y / x is a double
                const double t2 = df * (r.y / r.x);
                if (t2 <= std::numeric_limits<double>::max()) {
                    return -std::sqrt(t2);
                }
            }
            // the root below 2^-1023 (lost digits, or 0; y/x past the doubles
            // from 5.6e-309): t = -√(ν/x), y = 1, of the leading term's root,
            // x^(ν/2) = 2p (ν/2) B(ν/2, ½): t = -√ν / (2p (ν/2) B(ν/2, ½))^(1/ν),
            // formed scaled
            const Scaled sp = scaled(target);
            const Scaled root = scaled_root(scaled(sp.m * std::exp(log_a_beta(0.5 * df, 0.5)), sp.e), df);   // √x
            return -value(scaled(std::sqrt(df) / root.m, -root.e));
        }
    }

    double student_t::cdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (x == 0) {
            return 0.5;
        }
        const detail::BetaPair r = t_tails(_df, x);
        return x < 0 ? r.i : r.complement;
    }

    double student_t::sf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (x == 0) {
            return 0.5;
        }
        const detail::BetaPair r = t_tails(_df, x);
        return x > 0 ? r.i : r.complement;
    }

    double student_t::quantile(double p) const noexcept {
        if (!is_probability(p)) {
            return SpecialNaN;
        }
        return p <= 0.5 ? t_lower(_df, p) : -t_lower(_df, 1.0 - p);
    }

    double student_t::isf(double q) const noexcept {
        if (!is_probability(q)) {
            return SpecialNaN;
        }
        return q <= 0.5 ? -t_lower(_df, q) : t_lower(_df, 1.0 - q);
    }

    double student_t::sample(random& r) const noexcept {
        const double z = r.next_normal();
        const double v = 2.0 * gamma_variate(r, 0.5 * _df);
        return z / std::sqrt(v / _df);
    }

    // ---- Fisher's F

    fisher_f::fisher_f(double df1, double df2)
    : _df1(df1)
    , _df2(df2) {
        if (!(df1 > 0) || !finite(df1) || !(df2 > 0) || !finite(df2)) {
            bad("fisher_f: finite degrees of freedom above 0 wanted");
        }
    }

    double fisher_f::mean() const noexcept {
        return _df2 > 2 ? _df2 / (_df2 - 2.0) : SpecialNaN;
    }

    double fisher_f::variance() const noexcept {
        if (!(_df2 > 4)) {
            return SpecialNaN;
        }
        const double d = _df2 - 2.0;
        return 2.0 * _df2 * _df2 * (_df1 + _df2 - 2.0) / (_df1 * d * d * (_df2 - 4.0));
    }

    namespace {
        // x' = d1 x / (d1 x + d2) and 1 - x'
        void f_split(double d1, double d2, double x, double& xb, double& yb) noexcept {
            const double u = d1 * x;
            if (std::isinf(u)) {
                xb = 1;
                yb = 0;
                return;
            }
            xb = u / (u + d2);
            yb = d2 / (u + d2);
        }

        // I_x'(d1/2, d2/2) and its complement, x' as f_split gives it where
        // d1 x, d1 x + d2, x' and 1 - x' are normal doubles; else from the
        // odds' logarithm L = ln(d1 x / d2) (ln x' = L - ln(1 + e^L), ln y' =
        // -ln(1 + e^L)), and a side below the least normal double by the
        // leading term in logs (its complement by expm1, which keeps a
        // complement near 0 of a small shape)
        detail::BetaPair f_tails(double d1, double d2, double x) noexcept {
            const double a = 0.5 * d1, b = 0.5 * d2;
            const double u = d1 * x, s = u + d2;
            if (u >= LeastNormal && s <= std::numeric_limits<double>::max()) {
                const double xb = u / s, yb = d2 / s;
                if (xb >= LeastNormal && yb >= LeastNormal) {
                    return detail::beta_pair(a, b, xb, yb);
                }
            }
            if (std::isinf(x)) {
                return {1.0, 0.0};
            }
            const double l = std::log(d1) + std::log(x) - std::log(d2);
            const double lxb = l < 0 ? l - std::log1p(std::exp(l)) : -std::log1p(std::exp(-l));
            const double lyb = l < 0 ? -std::log1p(std::exp(l)) : -l - std::log1p(std::exp(-l));
            if (lxb < LogLeastNormal) {
                const double li = small_beta_log_i(a, b, lxb);
                return {std::exp(li), -std::expm1(li)};
            }
            if (lyb < LogLeastNormal) {
                const double lj = small_beta_log_i(b, a, lyb);
                return {-std::expm1(lj), std::exp(lj)};
            }
            return detail::beta_pair(a, b, std::exp(lxb), std::exp(lyb));
        }

        // (d2/d1) x/y of the root (x, y) of I_x(d1/2, d2/2) = p, 1 - I = q
        // (lnp and lnq their logarithms, each of the probability as given):
        // as before where d2 x and d1 y are normal doubles; a side of the
        // root below the least normal double (its digits lost, or 0) from
        // its logarithm by the leading term, the other side 1; else in logs
        double f_of_root(double d1, double d2, const detail::BetaRoot& r, double lnp, double lnq) noexcept {
            if (std::isnan(r.x) || lnp == -SpecialInf) {
                return r.x;   // NaN, or p = 0: the root 0
            }
            if (lnq == -SpecialInf) {
                return SpecialInf;
            }
            if (r.x < LeastNormal) {
                return std::exp(std::log(d2) - std::log(d1) + small_beta_log_root(0.5 * d1, 0.5 * d2, lnp));
            }
            if (r.y < LeastNormal) {
                return std::exp(std::log(d2) - std::log(d1) - small_beta_log_root(0.5 * d2, 0.5 * d1, lnq));
            }
            const double u = d2 * r.x, w = d1 * r.y;
            if (u >= LeastNormal && w >= LeastNormal) {
                return u / w;
            }
            return std::exp(std::log(d2) + std::log(r.x) - std::log(d1) - std::log(r.y));
        }
    }

    double fisher_f::pdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (x < 0 || std::isinf(x)) {
            return 0.0;
        }
        if (x == 0) {
            return _df1 < 2 ? SpecialInf : _df1 == 2 ? 1.0 : 0.0;
        }
        double xb, yb;
        f_split(_df1, _df2, x, xb, yb);
        return detail::beta_prefix(0.5 * _df1, 0.5 * _df2, xb, yb) / x;
    }

    double fisher_f::log_pdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        const double p = pdf(x);
        if (p > 1e-290 && std::isfinite(p)) {
            return std::log(p);
        }
        if (!(x > 0) || std::isinf(x)) {
            return std::log(p);
        }
        double xb, yb;
        f_split(_df1, _df2, x, xb, yb);
        return 0.5 * _df1 * std::log(xb) + 0.5 * _df2 * std::log(yb) - log_beta(0.5 * _df1, 0.5 * _df2) - std::log(x);
    }

    double fisher_f::cdf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (x <= 0) {
            return 0.0;
        }
        return f_tails(_df1, _df2, x).i;
    }

    double fisher_f::sf(double x) const noexcept {
        if (std::isnan(x)) {
            return x;
        }
        if (x <= 0) {
            return 1.0;
        }
        return f_tails(_df1, _df2, x).complement;
    }

    double fisher_f::quantile(double p) const noexcept {
        const detail::BetaRoot r = detail::beta_inverse(0.5 * _df1, 0.5 * _df2, p, 1.0 - p);
        return f_of_root(_df1, _df2, r, std::log(p), std::log1p(-p));
    }

    double fisher_f::isf(double q) const noexcept {
        const detail::BetaRoot r = detail::beta_inverse(0.5 * _df1, 0.5 * _df2, 1.0 - q, q);
        return f_of_root(_df1, _df2, r, std::log1p(-q), std::log(q));
    }

    double fisher_f::sample(random& r) const noexcept {
        const double x = 2.0 * gamma_variate(r, 0.5 * _df1) / _df1;
        const double y = 2.0 * gamma_variate(r, 0.5 * _df2) / _df2;
        return x / y;
    }

    // ---- binomial

    binomial::binomial(uint64_t n, double p)
    : _n(n)
    , _p(p) {
        if (n > (uint64_t(1) << 53) || !is_probability(p)) {
            bad("binomial: n up to 2^53 and p in [0, 1] wanted");
        }
    }

    double binomial::mean() const noexcept {
        return double(_n) * _p;
    }

    double binomial::variance() const noexcept {
        return double(_n) * _p * (1.0 - _p);
    }

    double binomial::log_pmf(uint64_t k) const noexcept {
        if (k > _n) {
            return -SpecialInf;
        }
        const double n = double(_n), q = 1.0 - _p;
        if (_p == 0) {
            return k == 0 ? 0.0 : -SpecialInf;
        }
        if (_p == 1) {
            return k == _n ? 0.0 : -SpecialInf;
        }
        if (k == 0) {
            return n * std::log1p(-_p);
        }
        if (k == _n) {
            return n * std::log(_p);
        }
        const double kd = double(k), r = double(_n - k);
        using detail::stirling_correction;
        // k - np with one rounding (np rounded first would leave an error of
        // ulp(np) in it: 1e-10 relative in the pmf at n = 1e12); (n - k) -
        // n(1 - p) is its negative
        const double diff = std::fma(-n, _p, kd);
        return stirling_correction(n) - stirling_correction(kd) - stirling_correction(r) - detail::deviance(kd, n * _p, diff) -
               detail::deviance(r, n * q, -diff) + 0.5 * std::log(n / (TwoPi * kd * r));
    }

    double binomial::pmf(uint64_t k) const noexcept {
        return std::exp(log_pmf(k));
    }

    double binomial::cdf(uint64_t k) const noexcept {
        if (k >= _n) {
            return 1.0;
        }
        if (_p == 0) {
            return 1.0;
        }
        if (_p == 1) {
            return 0.0;
        }
        // P(X ≤ k) = I_(1-p)(n - k, k + 1)
        return detail::beta_pair(double(_n - k), double(k) + 1.0, 1.0 - _p, _p).i;
    }

    double binomial::sf(uint64_t k) const noexcept {
        if (k >= _n) {
            return 0.0;
        }
        if (_p == 0) {
            return 0.0;
        }
        if (_p == 1) {
            return 1.0;
        }
        return detail::beta_pair(double(_n - k), double(k) + 1.0, 1.0 - _p, _p).complement;
    }

    uint64_t binomial::quantile(double p) const noexcept {
        if (!is_probability(p)) {
            return UINT64_MAX;
        }
        if (p == 0 || _n == 0) {
            return 0;
        }
        const double m = mean(), s = std::sqrt(variance());
        const uint64_t guess = to_count(std::floor(m + s * detail::ndtri(std::min(std::max(p, 1e-300), 1 - 1e-16))), _n);
        return least(guess, _n, [&](uint64_t k) { return cdf(k) >= p; });
    }

    uint64_t binomial::isf(double q) const noexcept {
        if (!is_probability(q)) {
            return UINT64_MAX;
        }
        if (q == 1 || _n == 0) {
            return 0;
        }
        const double m = mean(), s = std::sqrt(variance());
        const uint64_t guess = to_count(std::floor(m - s * detail::ndtri(std::min(std::max(q, 1e-300), 1 - 1e-16))), _n);
        return least(guess, _n, [&](uint64_t k) { return sf(k) <= q; });
    }

    uint64_t binomial::sample(random& r) const {
        return r.next_binomial(_n, _p);
    }

    // ---- Poisson

    poisson::poisson(double mean)
    : _mean(mean) {
        if (!(mean > 0) || !(mean <= 0x1p62)) {
            bad("poisson: a mean above 0 and at most 2^62 wanted");
        }
    }

    double poisson::mean() const noexcept {
        return _mean;
    }

    double poisson::variance() const noexcept {
        return _mean;
    }

    double poisson::log_pmf(uint64_t k) const noexcept {
        if (k == 0) {
            return -_mean;
        }
        const double kd = double(k);
        return -detail::stirling_correction(kd) - detail::deviance(kd, _mean) - 0.5 * std::log(TwoPi * kd);
    }

    double poisson::pmf(uint64_t k) const noexcept {
        return std::exp(log_pmf(k));
    }

    double poisson::cdf(uint64_t k) const noexcept {
        return detail::gamma_pq(double(k) + 1.0, _mean).q;
    }

    double poisson::sf(uint64_t k) const noexcept {
        return detail::gamma_pq(double(k) + 1.0, _mean).p;
    }

    namespace {
        constexpr uint64_t PoissonMax = uint64_t(1) << 63;
    }

    uint64_t poisson::quantile(double p) const noexcept {
        if (!is_probability(p)) {
            return UINT64_MAX;
        }
        if (p == 0) {
            return 0;
        }
        if (p == 1) {
            return UINT64_MAX;   // no finite k has cdf 1
        }
        const double s = std::sqrt(_mean);
        const uint64_t guess = to_count(std::floor(_mean + s * detail::ndtri(std::max(p, 1e-300))), PoissonMax);
        return least(guess, PoissonMax, [&](uint64_t k) { return cdf(k) >= p; });
    }

    uint64_t poisson::isf(double q) const noexcept {
        if (!is_probability(q)) {
            return UINT64_MAX;
        }
        if (q == 1) {
            return 0;
        }
        if (q == 0) {
            return UINT64_MAX;
        }
        const double s = std::sqrt(_mean);
        const uint64_t guess = to_count(std::floor(_mean - s * detail::ndtri(std::max(q, 1e-300))), PoissonMax);
        return least(guess, PoissonMax, [&](uint64_t k) { return sf(k) <= q; });
    }

    uint64_t poisson::sample(random& r) const {
        return r.next_poisson(_mean);
    }
}
