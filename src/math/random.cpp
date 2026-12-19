//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/random.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/detail/chacha8.h>
#include <sgcl/math/random.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <pthread.h>
#endif

namespace sgcl::inline v1::math {
    namespace detail {
        constinit std::atomic<uint64_t> fork_generation{0};

        void count_forks() noexcept {
#if !defined(_WIN32)
            static const bool registered = [] {
                ::pthread_atfork(nullptr, nullptr, +[] {
                    fork_generation.fetch_add(1, std::memory_order_relaxed);
                });
                return true;
            }();
            (void)registered;
#endif
        }

        void fresh_key(uint64_t (&key)[4]) {
#if SGCL_SIMULATION
            if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {
                sim::detail::draw_bytes(sim::detail::KeyMath, reinterpret_cast<unsigned char*>(key), sizeof key);   // the run's stream: math's draws the same every run
                return;
            }
#endif
            thread_local ChaCha8 source;
            thread_local uint64_t seeded_in = ~uint64_t(0);
            count_forks();
            uint64_t generation = fork_generation.load(std::memory_order_relaxed);
            if (seeded_in != generation) {
                std::random_device device;
                unsigned char bytes[32];
                for (int i = 0; i < 32; i += 4) {
                    auto w = uint32_t(device());
                    for (int b = 0; b < 4; ++b) {
                        bytes[i + b] = (unsigned char)(w >> (8 * b));
                    }
                }
                source.init(bytes);
                seeded_in = generation;
            }
            for (auto& w : key) {
                w = source.take();
            }
        }

        void PoissonConstants::set(double m) noexcept {
            mean = m;
            if (m < 10) {
                limit = std::exp(-m);
                return;
            }
            // Table 1 of Hörmann's preprint, in its order, for a mean of 10
            // and more
            b = 0.931 + 2.53 * std::sqrt(m);
            a = -0.059 + 0.02483 * b;
            bound = 1.1239 + 1.1328 / (b - 3.4);
            vr = 0.9277 - 3.6224 / (b - 2);
            log_mean = std::log(m);
        }

        void BinomialConstants::set(uint64_t trials, double prob) noexcept {
            n = trials;
            p = prob;
            const double q = 1 - prob;
            const double nd = double(trials);
            inversion = nd * prob < 10;
            if (inversion) {
                s = prob / q;
                a = (nd + 1) * s;
                r0 = std::pow(q, nd);
                for (unsigned x = 1; x < 16; ++x) {
                    factor[x] = a / double(x) - s;
                }
                return;
            }
            const double spq = std::sqrt(nd * prob * q);
            b = 1.15 + 2.53 * spq;
            a = -0.0873 + 0.0248 * b + 0.01 * prob;
            c = nd * prob + 0.5;
            vr = 0.92 - 4.2 / b;
            alpha = (2.83 + 5.1 / b) * spq;
            lpq = std::log(prob / q);
            m = std::floor((nd + 1) * prob);
            h = detail::log_gamma(m + 1) + detail::log_gamma(nd - m + 1);
        }
    }

    void random::next_bytes(span<byte> out) noexcept {
        byte* p = out.data();
        size_t n = out.size();
        for (; n >= 8; n -= 8, p += 8) {
            uint64_t w = _state.take();
            for (int b = 0; b < 8; ++b) {
                p[b] = byte(w >> (8 * b));
            }
        }
        if (n) {
            uint64_t w = _state.take();
            for (size_t b = 0; b < n; ++b) {
                p[b] = byte(w >> (8 * b));
            }
        }
    }

    auto random::permutation(size_t n) -> vector<size_t> {
        vector<size_t> p;
        p.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            p.push_back(i);
        }
        shuffle(p);
        return p;
    }

    namespace {
        // k! for k of 0 … 9, each exact in a double, made by the compiler
        struct SmallFactorials {
            double value[10] = {};

            constexpr SmallFactorials() {
                double f = 1;
                for (int k = 0; k < 10; ++k) {
                    value[k] = f;
                    f *= k + 1;
                }
            }
        };

        constexpr SmallFactorials small_factorials;

        // ln √(2π), rounded to the nearest double
        constexpr double LogRootTwoPi = 0.91893853320467274178;

        // ln k! - ln √(2π) - (k + 1/2) ln k + k for k of 10 and more:
        // Stirling's series, the sum of B(2n) / (2n (2n - 1) k^(2n - 1))
        // for n of 1 … 6 (the Bernoulli numbers 1/6, -1/30, 1/42, -1/30,
        // 5/66, -691/2730). The first term left out, 1/(156 k^13), is below
        // 6.5e-16 from k = 10, under the rounding of the sum it joins;
        // Hörmann's two terms would leave 1/(1260 k^5), 7.9e-9 at k = 10
        SGCL_INLINE_HOT double stirling_tail(double k) noexcept {
            const double r = 1 / k;
            const double r2 = r * r;
            return r * (1.0 / 12 - r2 * (1.0 / 360 - r2 * (1.0 / 1260 - r2 * (1.0 / 1680 - r2 * (1.0 / 1188 - r2 * (691.0 / 360360))))));
        }
    }

    uint64_t random::next_poisson(double mean) {
        if (!(mean >= 0) || mean > 0x1p62) {
            throw domain_error("sgcl::math::random::next_poisson: a mean of 0 to 2^62");
        }
        auto& c = _poisson_constants;
        if (c.mean != mean) [[unlikely]] {
            c.set(mean);
        }
        if (mean < 10) {
            uint64_t k = 0;
            double prod = next_double();
            while (prod > c.limit) {
                ++k;
                prod *= next_double();
            }
            return k;
        }
        // From 10: Hörmann's transformed rejection with squeeze (PTRS; "The
        // transformed rejection method for generating Poisson random
        // variables", 1992). A point (u, v) uniform in (-1/2, 1/2) × (0, 1)
        // gives k = floor(G(u)), G(u) = (2a / (1/2 - |u|) + b) u + mean +
        // 0.445, kept when v <= α f(k) G'(u), f the Poisson mass and G'(u) =
        // a / (1/2 - |u|)^2 + b. G' integrates to 1 over the u that give k,
        // so k comes with probability α f(k) where α f(floor G) G' <= 1,
        // which Table 1's constants hold for every mean of 10 and more, as
        // they hold the two shortcuts: α f G' >= vr while |u| <= 0.43 (kept
        // without the mass), α f G' <= 1/2 - |u| while |u| >= 0.487
        // (refused without it). The box of PTRS adds 0.43 to the mean where
        // the table's c adds 0.445: with 0.43, α f G' passes 1 (by 0.0058
        // at a mean of 14.05, the worst) and falls under vr inside the
        // squeeze (by 0.0040 at 28.45, the worst); with 0.445 the largest
        // α f G' is 0.9999962 (24.13) and the squeeze's least margin 1.43e-5
        // (30.84), so the table's is taken. Random_Poisson.MethodConditions
        // holds the three conditions for the constants here.
        //
        // k is whole + j, whole the mean's integer part, so j and mean - k
        // stay exact past the doubles' integers (2^53). The test is the
        // box's one logarithm of a quotient against ln f(k); for k of 10 and
        // more ln f(k) is (k + 1/2) ln(mean / k) + k - mean - ln √(2π mean)
        // - the Stirling tail, the order of the preprint's page 6, with
        // ln(mean / k) as log1p((mean - k) / k): the box's -mean + k ln mean
        // - ln k! subtracts terms of mean·ln mean, which a double cannot
        // hold to a unit past a mean of about 2^47. Below 10 k! is exact and
        // goes into the quotient.
        //
        // The box's test takes ln V, so its V is above 0; next_double() is
        // 0 once in 2^53, and a try with v = 0 is refused before anything
        // else. That thins the tries by an event that does not depend on u,
        // so those left have v uniform over the steps of (0, 1) and come out
        // as before; with v = 0 kept, ln v = -infinity would pass the final
        // test for any candidate, of any mass (at a mean of 10, a k up to
        // 1.5e15). A seed's values move only where a try drew v = 0
        // (1 - next_double() would move every try's decision).
        const double whole = std::floor(mean);
        const double part = mean - whole;
        for (;;) {
            const double u = next_double() - 0.5;
            const double v = next_double();
            if (v == 0) [[unlikely]] {
                continue;
            }
            const double us = 0.5 - std::fabs(u);
            const double j = std::floor((2 * c.a / us + c.b) * u + (part + detail::PoissonConstants::Shift));
            if (us >= detail::PoissonConstants::SqueezeUs && v <= c.vr) {
                // |u| <= 0.43: k >= mean - 1.86 √mean + 0.48, 4 or more
                return uint64_t(int64_t(whole) + int64_t(j));
            }
            // k below 0; or k at whole + 2^62 or past it, which keeps k
            // below 2^63 (its mass, t = k - mean >= 2^62 - 1, is under
            // e^-(t^2 / (2 (mean + t/3))) = e^-1.7e18 by Bernstein's bound of
            // the Poisson tail, so the final test would refuse it: with v and
            // us at least 2^-53 and a under 1.4e8, its left side is above
            // -129, and it refuses every k of a mass under e^-129). Or the
            // outer squeeze. us of 0 (u of -1/2) gives j of -infinity
            if (!(j >= -whole) || j >= 0x1p62 || (us < detail::PoissonConstants::RefuseUs && v > us)) {
                continue;
            }
            const int64_t k = int64_t(whole) + int64_t(j);
            const double slope = c.a / (us * us) + c.b;
            if (k < 10) {
                if (std::log(v * c.bound * small_factorials.value[k] / slope) <= double(k) * c.log_mean - mean) {
                    return uint64_t(k);
                }
                continue;
            }
            const double kd = double(k);
            const double gap = part - j;   // mean - k
            const double log_mass = (kd + 0.5) * std::log1p(gap / kd) - gap - (0.5 * c.log_mean + LogRootTwoPi) - stirling_tail(kd);
            if (std::log(v * c.bound / slope) <= log_mass) {
                return uint64_t(k);
            }
        }
    }

    uint64_t random::next_binomial(uint64_t n, double p) {
        if (!(p >= 0 && p <= 1)) {
            throw domain_error("sgcl::math::random::next_binomial: a probability of 0 to 1");
        }
        if (p > 0.5) {
            return n - _binomial(n, 1 - p);
        }
        return _binomial(n, p);
    }

    size_t random::next_weighted(span<const double> weights) {
        // the sum in four lanes and the least weight, checked once: a
        // NaN or an infinity makes the sum NaN or infinite
        const double* w = weights.data();
        const size_t n = weights.size();
        double t0 = 0, t1 = 0, t2 = 0, t3 = 0;
        double least = 0;
        size_t i = 0;
        for (; i + 4 <= n; i += 4) {
            t0 += w[i];
            t1 += w[i + 1];
            t2 += w[i + 2];
            t3 += w[i + 3];
            least = std::min(least, std::min(std::min(w[i], w[i + 1]), std::min(w[i + 2], w[i + 3])));
        }
        for (; i < n; ++i) {
            t0 += w[i];
            least = std::min(least, w[i]);
        }
        const double total = (t0 + t1) + (t2 + t3);
        if (least < 0 || !std::isfinite(total)) {
            // which of the two: a weight, or only their sum past the doubles
            if (least < 0 || std::any_of(w, w + n, [](double x) { return !std::isfinite(x); })) {
                throw domain_error("sgcl::math::random::next_weighted: a weight that is negative, infinite or NaN");
            }
        }
        if (!(total > 0) || !std::isfinite(total)) {
            throw domain_error("sgcl::math::random::next_weighted: weights whose sum is not a positive finite number");
        }
        const double target = next_double() * total;
        double at = 0;
        for (i = 0; i < n; ++i) {
            at += w[i];
            if (target < at) {
                return i;   // never a weight of 0: the one before it would have been taken
            }
        }
        // the sums' rounding: the last weight that is not 0
        i = n - 1;
        while (w[i] == 0) {
            --i;
        }
        return i;
    }

    auto random::sample(size_t n, size_t k) -> vector<size_t> {
        if (k > n) {
            throw domain_error("sgcl::math::random::sample: more than there are");
        }
        vector<size_t> out;
        out.reserve(k);
        if (k == 0) {
            return out;
        }
        if (k > n / 8 || n <= 64) {
            std::vector<size_t> p(n);
            for (size_t i = 0; i < n; ++i) {
                p[i] = i;
            }
            for (size_t i = 0; i < k; ++i) {
                const size_t j = i + size_t(_below(uint64_t(n - i)));
                std::swap(p[i], p[j]);
                out.push_back(p[i]);
            }
            return out;
        }
        // Floyd: for j from n - k to n - 1, a draw of [0, j], taken unless
        // taken before, else j itself; then a shuffle for the order
        std::vector<size_t> taken;
        taken.reserve(2 * k);
        auto seen = [&](size_t v) {
            return std::find(taken.begin(), taken.end(), v) != taken.end();
        };
        if (k <= 32) {
            for (size_t j = n - k; j < n; ++j) {
                const size_t t = size_t(_below(uint64_t(j) + 1));
                taken.push_back(seen(t) ? j : t);
            }
        } else {
            std::vector<size_t> sorted;
            sorted.reserve(k);
            for (size_t j = n - k; j < n; ++j) {
                const size_t t = size_t(_below(uint64_t(j) + 1));
                auto it = std::lower_bound(sorted.begin(), sorted.end(), t);
                const size_t v = (it != sorted.end() && *it == t) ? j : t;
                sorted.insert(std::lower_bound(sorted.begin(), sorted.end(), v), v);
                taken.push_back(v);
            }
        }
        for (size_t v : taken) {
            out.push_back(v);
        }
        shuffle(out);
        return out;
    }

    uint64_t random::_binomial(uint64_t n, double p) noexcept {
        if (n == 0 || p == 0) {
            return 0;
        }
        auto& c = _binomial_constants;
        if (c.n != n || c.p != p) [[unlikely]] {
            c.set(n, p);
        }
        if (c.inversion) {
            // inversion: P(0) = q^n, P(x) = P(x - 1)·((n + 1)/x - 1)·p/q
            for (;;) {
                double r = c.r0;
                double u = next_double();
                uint64_t x = 0;
                while (u > r) {
                    u -= r;
                    ++x;
                    if (x > n) {
                        break;   // the rounding of the sums: drawn again
                    }
                    r *= x < 16 ? c.factor[x] : c.a / double(x) - c.s;
                }
                if (x <= n) {
                    return x;
                }
            }
        }
        const double nd = double(n);
        for (;;) {
            const double u = next_double() - 0.5;
            double v = next_double();
            const double us = 0.5 - std::fabs(u);
            const double k = std::floor((2 * c.a / us + c.b) * u + c.c);
            if (k < 0 || k > nd) {
                continue;
            }
            if (us >= 0.07 && v <= c.vr) {
                return uint64_t(k);
            }
            v = std::log(v * c.alpha / (c.a / (us * us) + c.b));
            if (v <= c.h - detail::log_gamma(k + 1) - detail::log_gamma(nd - k + 1) + (k - c.m) * c.lpq) {
                return uint64_t(k);
            }
        }
    }

    weighted_index::weighted_index(span<const double> weights)
    : _s(make_tracked<State>()) {
        const size_t n = weights.size();
        double total = 0;
        for (double w : weights) {
            if (!(w >= 0) || !std::isfinite(w)) {
                throw domain_error("sgcl::math::weighted_index: a weight that is negative, infinite or NaN");
            }
            total += w;
        }
        if (n == 0 || !(total > 0) || !std::isfinite(total)) {
            throw domain_error("sgcl::math::weighted_index: weights whose sum is not a positive finite number");
        }
        _s->threshold.resize(n);
        _s->alias.resize(n);
        _s->weights.reserve(n);
        std::vector<double> scaled(n);
        std::vector<uint32_t> small, large;
        for (size_t i = 0; i < n; ++i) {
            _s->weights.push_back(weights[i] / total);
            scaled[i] = weights[i] * double(n) / total;
            (scaled[i] < 1 ? small : large).push_back(uint32_t(i));
        }
        while (!small.empty() && !large.empty()) {
            const uint32_t l = small.back();
            small.pop_back();
            const uint32_t g = large.back();
            large.pop_back();
            _s->threshold[l] = _threshold(scaled[l]);
            _s->alias[l] = g;
            scaled[g] = (scaled[g] + scaled[l]) - 1;
            (scaled[g] < 1 ? small : large).push_back(g);
        }
        // what is left is 1 to the rounding: its own column
        for (uint32_t i : large) {
            _s->threshold[i] = UINT64_MAX;
            _s->alias[i] = i;
        }
        for (uint32_t i : small) {
            _s->threshold[i] = UINT64_MAX;
            _s->alias[i] = i;
        }
    }

    // Rejection-inversion (Hörmann and Derflinger, 1996) for p(k) = h(k),
    // h(x) = (v + x)^-q: h is convex, so h(k) is at most the area under h
    // over [k - 1/2, k + 1/2]. A uniform point of the area under h over
    // [x0, imax + 1/2] is drawn by inverting H; it lands over k's interval
    // and k is kept when the point falls in the right-hand h(k) of that
    // interval's area. x0 is placed so that the interval of 0 holds h(0)
    // exactly (0 is never refused). The squeeze s accepts without the
    // power: the rule k - x <= s is exact at k = 1 and inside the
    // accepted part for every larger k
    namespace {
        // H(x) = (v + x)^e / e
        SGCL_INLINE_HOT double zipf_area(double x, double v, double e, double e_inv) noexcept {
            return std::exp(e * std::log(v + x)) * e_inv;
        }

        // H^-1(y) = (e y)^(1/e) - v
        SGCL_INLINE_HOT double zipf_area_inverse(double y, double v, double e, double e_inv) noexcept {
            return std::exp(e_inv * std::log(e * y)) - v;
        }

        // h(x) = (v + x)^-q
        SGCL_INLINE_HOT double zipf_weight(double x, double v, double q) noexcept {
            return std::exp(-q * std::log(v + x));
        }

        // expm1(z) / z, 1 at 0: an integral of a power without the
        // cancellation of two nearly equal powers
        double zipf_expm1_ratio(double z) noexcept {
            return z == 0 ? 1 : std::expm1(z) / z;
        }

        // The share of the draws the double arithmetic of next_zipf may
        // move off their rank (a bound). Each operation on the way from a
        // uniform variate to k rounds by at most u = 2^-53 of its result
        // (exp and log of the platform within one rounding): y and e*y
        // (each u/(s-1) of a rank at x, since |H(x)| = (v + x) h(x) / (s-1)),
        // the log, the product with 1/e and 1/e itself (u ln(v + x) each),
        // the exp and the subtraction of v (u each), so the inverse lands
        // within E(x) = u (v + x) (2/(s-1) + 3 ln(v + x) + 2) of the true x
        // at both ends of a rank's interval, and the acceptance test's
        // H(k + 1/2) - h(k) within 3u (v + k)/(s-1); with the squeeze's
        // own rounding, the mass rank k gives away or takes is at most
        // u (v + k) (8/(s-1) + 6 ln(v + imax + 1) + 6) h(k) / W, W the
        // drawn area. The sum over k is bounded with the sum of
        // (v + k)^(1-s) <= v^(1-s) + the integral over [0, imax], and W
        // = h(0) + the integral of h over [1/2, imax + 1/2], both
        // divided by v^-s (so neither underflows) and integrated by
        // expm1/log1p (so a large v loses nothing)
        double zipf_misplaced_share(double s, double v, double imax) noexcept {
            const double l0 = std::log1p(imax / v);
            const double a = v + 0.5;
            const double l1 = std::log1p(imax / a);
            const double sum = v + v * v * l0 * zipf_expm1_ratio((2 - s) * l0);
            const double area = 1 + a * std::exp(-s * std::log1p(0.5 / v)) * l1 * zipf_expm1_ratio((1 - s) * l1);
            return 0x1p-53 * (8 / (s - 1) + 6 * std::log(v + imax + 1) + 6) * (sum / area);
        }
    }

    zipf::zipf(double s, double v, uint64_t imax) {
        if (!(s > 1) || !(v >= 1) || !std::isfinite(s) || !std::isfinite(v)) {
            throw domain_error("sgcl::math::zipf: s > 1 and v >= 1");
        }
        // past double precision: more than 2^-20 of the draws (one in a
        // million) could land on a rank other than their own
        if (!(zipf_misplaced_share(s, v, double(imax)) < 0x1p-20)) {
            throw invalid_argument("sgcl::math::zipf: parameters past double precision (v too large or s too near 1 for imax)");
        }
        _q = s;
        _v = v;
        _imax = double(imax);
        _e = 1 - s;
        _e_inv = 1 / _e;
        _area_end = zipf_area(_imax + 0.5, v, _e, _e_inv);
        const double area_start = zipf_area(0.5, v, _e, _e_inv) - zipf_weight(0, v, s);
        _area_width = area_start - _area_end;
        _squeeze = 1 - zipf_area_inverse(zipf_area(1.5, v, _e, _e_inv) - zipf_weight(1, v, s), v, _e, _e_inv);
    }

    uint64_t random::next_zipf(const zipf& z) noexcept {
        // The constructor refused parameters whose arithmetic could
        // misplace draws, so a refused draw is the method's own (a few
        // percent at most), and a k outside 0 … imax only the rounding of
        // the inverse at an end of the area: both are drawn again
        [[maybe_unused]] unsigned draws = 0;
        for (;;) {
            assert(++draws <= 64 && "sgcl::math::zipf: 64 refused draws in a row");
            const double y = z._area_end + next_double() * z._area_width;
            const double x = zipf_area_inverse(y, z._v, z._e, z._e_inv);
            const double k = std::floor(x + 0.5);
            if (!(k >= 0) || k > z._imax) {
                continue;
            }
            if (k - x <= z._squeeze || y >= zipf_area(k + 0.5, z._v, z._e, z._e_inv) - zipf_weight(k, z._v, z._q)) {
                return k >= 0x1p64 ? UINT64_MAX : uint64_t(k);
            }
        }
    }
}
