//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/detail/chacha8.h>
#include <sgcl/math/detail/limb.h>
#include <sgcl/math/detail/ziggurat.h>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <ranges>

// Random numbers: what Go's math/rand/v2 is, as one type. A random is a
// generator and its methods are the questions a program asks of one —
// a number below a bound, a die, a coin, a double, a normal or an
// exponential variate, a shuffle, one element of a list — with nothing
// global and no second road: make one and ask it.
//
// The generator is ChaCha8Rand (detail/chacha8.h), the one Go's ChaCha8
// is: a key of 32 bytes gives the same stream of 64-bit words here and in
// Go, on every platform, which random(seed) makes use of — its key is the
// seed's eight bytes, little-endian, and 24 zeros, so Go's
// rand.NewChaCha8 of that key draws the same Uint64s, and the same
// Int64N, Float64, Shuffle and Perm, which are computed from them the
// same way. The distributions are this library's own implementations:
// next_normal and next_exponential are Marsaglia and Tsang's ziggurats
// (detail/ziggurat.h, the tables computed from the method's equations
// by tools/gen_ziggurat.py) and give neither Go's numbers nor the
// standard library's. Their tables are literals,
// so one seed gives the same numbers on every platform — which the
// distributions of <random> do not promise — but for the rare draw
// that falls outside the ziggurat's rectangles and goes through
// std::exp or std::log, whose last bit a platform's library may round
// otherwise.
//
// random() takes its key from a generator of the thread, which takes its
// own from the system (std::random_device, arc4random on macOS) the first
// time the thread asks and again in a child after fork(): two defaults
// never repeat each other, in two threads or across a fork. random(seed)
// is the one to write down when a run has to be replayed.
//
// A random is a value of 592 bytes with no pointer in it, so it
// goes anywhere, and is not for sharing between threads: one to a thread
// or a task. A copy copies the stream (both draw the same numbers after).
// It is strong as a stream, but it is not the source of keys and secrets
// — a seed is a number and a copy repeats — that is crypto's.
namespace sgcl::inline v1::math {
    class big_integer;
    class random;

    namespace detail {
        // ln |Γ(x)| without the global: POSIX's lgamma writes the sign of
        // Γ(x) to signgam, a variable of the whole process, so two threads
        // drawing a Poisson or a binomial variate from their own randoms
        // would race on it. The reentrant lgamma_r (Apple's libm and glibc,
        // which declare it only under _REENTRANT or _DEFAULT_SOURCE) gives
        // the sign through a pointer and the same value (asm-labelled;
        // tests/math/lgamma_platform.cpp holds it against <math.h>, macOS 26.5
        // SDK). The fallback,
        // std::lgamma, is race-free only on MSVC's runtime, whose lgamma
        // sets no global; MinGW-w64's libm and the BSDs write signgam
        // there, left to the platform matrix (P30).
#if defined(__APPLE__) || defined(__linux__)
        extern "C" {
#if defined(__APPLE__)
            double sgcl_lgamma_r(double x, int* sign) noexcept __asm__("_lgamma_r");
#else
            double sgcl_lgamma_r(double x, int* sign) noexcept __asm__("lgamma_r");
#endif
        }

        SGCL_INLINE_HOT double log_gamma(double x) noexcept {
            int sign;
            return sgcl_lgamma_r(x, &sign);
        }
#else
        SGCL_INLINE_HOT double log_gamma(double x) noexcept {
            return std::lgamma(x);
        }
#endif
    }

    namespace detail {
        // Bumped in the child of every fork(): a thread's generator seeded
        // under another number seeds itself again
        SGCL_API extern constinit std::atomic<uint64_t> fork_generation;

        SGCL_API void count_forks() noexcept;

        // A key for a new default random: four words of the thread's own
        // ChaCha8Rand, which was keyed from the system
        SGCL_API void fresh_key(uint64_t (&key)[4]);

        struct RandomAccess;

        // next_poisson's constants of a mean: e^-mean for Knuth's method
        // below 10; from 10 up, those of Hörmann's transformed rejection
        // (PTRS, his Table 1 of 1992): the slope b and the bend a of the
        // transformation, the bound 1/α of the density it draws, the
        // squeeze's height vr, and ln mean. A mean of -1 is none yet
        struct PoissonConstants {
            // Table 1's c - mean; the squeeze keeps where 1/2 - |u| is at
            // least SqueezeUs (|u| <= 0.43), the outer test refuses where
            // it is below RefuseUs (|u| > 0.487); constants of the type, no
            // storage (read by the test of the method's conditions)
            static constexpr double Shift = 0.445;
            static constexpr double SqueezeUs = 0.07;
            static constexpr double RefuseUs = 0.013;

            double mean = -1;
            double limit = 0;
            double b = 0, a = 0, bound = 0, vr = 0, log_mean = 0;

            SGCL_API void set(double m) noexcept;
        };

        // next_binomial's constants of n trials of p <= 0.5: inversion's
        // while n·p is below 10, BTRS's from there; p of -1 is none yet
        struct BinomialConstants {
            uint64_t n = 0;
            double p = -1;
            bool inversion = true;
            double r0 = 0, s = 0;            // inversion: q^n, p/q
            double factor[16] = {};          // inversion: P(x) / P(x - 1) for x of 1 … 15
            double a = 0;                    // inversion: (n + 1)·p/q; BTRS: its a
            double b = 0, c = 0, vr = 0, alpha = 0, lpq = 0, m = 0, h = 0;

            SGCL_API void set(uint64_t trials, double prob) noexcept;
        };
    }

    class weighted_index;
    class zipf;

    class random {
    public:
        // Unpredictable: a new stream, keyed from the thread's generator
        SGCL_INLINE_HOT random() {
            uint64_t key[4];
            detail::fresh_key(key);
            _state.init(key);
        }

        // Repeatable: the same numbers in every run and on every platform,
        // the stream of Go's ChaCha8 whose key is the seed little-endian
        // followed by 24 zero bytes
        SGCL_INLINE_HOT explicit random(uint64_t seed) noexcept {
            const uint64_t key[4] = {seed, 0, 0, 0};
            _state.init(key);
        }

        // [0, bound); a bound of zero or below is domain_error.
        // Lemire's multiplication with the rejection that makes it exact,
        // a mask for a power of two — what Go's Int64N does, so from the
        // same stream the same numbers
        SGCL_INLINE_HOT int64_t next_int(int64_t bound) {
            if (bound <= 0) {
                throw domain_error("sgcl::math::random::next_int: a bound of zero or below");
            }
            return int64_t(_below(uint64_t(bound)));
        }

        // [first, last), as range(first, last): a die is next_int(1, 7);
        // an empty range is domain_error. Any two int64_t, the span
        // between them up to 2^64 - 1.
        SGCL_INLINE_HOT int64_t next_int(int64_t first, int64_t last) {
            if (first >= last) {
                throw domain_error("sgcl::math::random::next_int: an empty range");
            }
            return int64_t(uint64_t(first) + _below(uint64_t(last) - uint64_t(first)));
        }

        // [0, bound) for a bound of any size (big_integer.h, where it is
        // defined; including this header alone does not bring it): as many
        // bits as the bound has, drawn again while the value is not below
        // it, which takes fewer than two draws on the average. A bound
        // within int64_t is next_int(int64_t)'s, so the same stream gives
        // the same numbers either way; zero or below is domain_error.
        SGCL_API big_integer next_int(const big_integer& bound);

        // All 64 bits
        SGCL_INLINE_HOT uint64_t next_uint64() noexcept {
            return _state.take();
        }

        // [0, 1) in steps of 2^-53, as Go's Float64: the low 53 bits of a
        // draw over 2^53
        SGCL_INLINE_HOT double next_double() noexcept {
            return double(_state.take() << 11 >> 11) * 0x1p-53;
        }

        SGCL_INLINE_HOT bool next_bool() noexcept {
            return (_state.take() >> 63) != 0;
        }

        // A normal variate of the mean and the standard deviation; a
        // negative or NaN deviation is domain_error
        SGCL_INLINE_HOT double next_normal(double mean = 0, double stddev = 1) {
            if (!(stddev >= 0)) {
                throw domain_error("sgcl::math::random::next_normal: a negative standard deviation");
            }
            return mean + stddev * _normal();
        }

        // An exponential variate of the rate (the mean is 1 / rate); a
        // rate of zero, below or NaN is domain_error
        SGCL_INLINE_HOT double next_exponential(double rate = 1) {
            if (!(rate > 0)) {
                throw domain_error("sgcl::math::random::next_exponential: a rate of zero or below");
            }
            return _exponential() / rate;
        }

        // The bytes filled from the stream, eight to a draw, little-endian;
        // the bytes of a last draw not wanted are dropped, so every call
        // starts on a new draw
        SGCL_API void next_bytes(span<byte> out) noexcept;

        // The elements in a random order, every order as likely: Fisher
        // and Yates from the back, as Go's Shuffle, so with Go's stream
        // the same order. Any range of random access.
        template<std::ranges::random_access_range R>
        void shuffle(R&& range) noexcept(noexcept(std::ranges::begin(range)) && noexcept(std::ranges::distance(range))
                                         && noexcept(std::ranges::iter_swap(std::ranges::begin(range) + std::ranges::distance(range), std::ranges::begin(range)))) {
            auto first = std::ranges::begin(range);
            auto n = std::ranges::distance(range);
            for (auto i = n - 1; i > 0; --i) {
                auto j = decltype(i)(_below(uint64_t(i) + 1));
                std::ranges::iter_swap(first + i, first + j);
            }
        }

        // One element, each as likely; an empty range is out_of_range.
        // The element itself, not a copy: the range has to be one that
        // outlives the call, which is why a temporary is not taken.
        template<std::ranges::random_access_range R>
        requires std::is_lvalue_reference_v<std::ranges::range_reference_t<R>>
        SGCL_INLINE_HOT decltype(auto) pick(R& range) {
            auto n = std::ranges::distance(range);
            if (n <= 0) {
                throw out_of_range("sgcl::math::random::pick: an empty range");
            }
            return *(std::ranges::begin(range) + decltype(n)(_below(uint64_t(n))));
        }

        // A const temporary would bind to the one above (R deduced const)
        // and leave the reference hanging; a non-const one does not bind
        template<class R>
        void pick(const R&&) = delete;

        // 0 … n - 1 in a random order, as Go's Perm
        SGCL_API vector<size_t> permutation(size_t n);

        // A Poisson variate of the mean: the number of events of a process
        // of that rate in a unit of time. Knuth's multiplication of uniform
        // variates below a mean of 10, Hörmann's transformed rejection with
        // squeeze (PTRS, 1992) from 10 up, a constant number of draws on
        // the average whatever the mean. A negative or NaN mean, or one past
        // 2^62, is domain_error
        SGCL_API uint64_t next_poisson(double mean);

        // A binomial variate: the successes of n trials of probability p
        // each. Inversion (a walk up the distribution from 0) while
        // n·min(p, 1 - p) is below 10, Hörmann's transformed rejection
        // (BTRS, 1993) from there; a constant number of draws on the
        // average. p outside [0, 1] or NaN is domain_error
        SGCL_API uint64_t next_binomial(uint64_t n, double p);

        // An index of 0 … weights.size() - 1, each in proportion to its
        // weight, Python's random.choices: a walk over the weights' sum, for
        // a draw now and then; many draws from the same weights take a
        // weighted_index (the alias method, constant time a draw). No
        // weights, a negative, infinite or NaN one, or all of them 0 is
        // domain_error
        SGCL_API size_t next_weighted(span<const double> weights);

        // An index drawn from the weights of the table, in constant time
        size_t next_weighted(const weighted_index& table) noexcept;

        // A Zipf variate of the distribution
        SGCL_API uint64_t next_zipf(const zipf& z) noexcept;

        // k distinct indexes of 0 … n - 1, each set as likely and in a
        // random order, Python's random.sample(range(n), k): a partial
        // Fisher-Yates over a permutation when k is a large part of n,
        // Floyd's algorithm (k draws, a set of the taken) when it is not.
        // k past n is domain_error
        SGCL_API vector<size_t> sample(size_t n, size_t k);

        // k distinct elements of the range, as Python's random.sample:
        // copies, in a random order; k past its size is domain_error
        template<std::ranges::random_access_range R>
        vector<std::ranges::range_value_t<R>> sample(const R& range, size_t k) {
            auto first = std::ranges::begin(range);
            const size_t n = size_t(std::ranges::distance(range));
            auto picked = sample(n, k);
            vector<std::ranges::range_value_t<R>> out;
            out.reserve(k);
            for (size_t i : picked) {
                out.push_back(*(first + std::ptrdiff_t(i)));
            }
            return out;
        }

        // A uniform random bit generator of the standard library's, so
        // that std::normal_distribution, std::ranges::sample and the rest
        // take a random as they take mt19937_64
        using result_type = uint64_t;

        SGCL_INLINE_HOT static constexpr result_type min() noexcept {
            return 0;
        }

        SGCL_INLINE_HOT static constexpr result_type max() noexcept {
            return std::numeric_limits<result_type>::max();
        }

        SGCL_INLINE_HOT result_type operator()() noexcept {
            return _state.take();
        }

    private:
        // Uniform in [0, n) for n > 0
        uint64_t _below(uint64_t n) noexcept {
            if (!(n & (n - 1))) {
                return _state.take() & (n - 1);
            }
            uint64_t lo;
            uint64_t hi = detail::mul_wide(_state.take(), n, lo);
            if (lo < n) {
                uint64_t threshold = (0 - n) % n;
                while (lo < threshold) {
                    hi = detail::mul_wide(_state.take(), n, lo);
                }
            }
            return hi;
        }

        // n trials of p <= 0.5
        SGCL_API uint64_t _binomial(uint64_t n, double p) noexcept;

        // (0, 1), never zero, for the logarithms of the slow paths
        SGCL_INLINE_HOT double _open_unit() noexcept {
            return (double(_state.take() >> 11) + 0.5) * 0x1p-53;
        }

        // The ziggurat of 128 layers: the low 7 bits of a draw choose the
        // layer, the 57 above them are the value and its sign. Inside the
        // layer's rectangle — nearly always — the value is the answer;
        // otherwise the wedge is tried against the density, and the
        // bottom layer's tail sampled by Marsaglia's method.
        double _normal() noexcept {
            for (;;) {
                uint64_t u = _state.take();
                size_t i = size_t(u & 127);
                int64_t j = int64_t(u) >> 7;
                uint64_t m = j < 0 ? uint64_t(0) - uint64_t(j) : uint64_t(j);
                double x = double(j) * detail::NormalW[i];
                if (m < detail::NormalK[i]) {
                    return x;
                }
                if (i == 0) {
                    double r = detail::NormalTail;
                    double tx;
                    double ty;
                    do {
                        tx = -std::log(_open_unit()) / r;
                        ty = -std::log(_open_unit());
                    } while (ty + ty < tx * tx);
                    return j < 0 ? -(r + tx) : r + tx;
                }
                double f0 = detail::NormalF[i];
                double f1 = detail::NormalF[i - 1];
                if (f0 + _open_unit() * (f1 - f0) < std::exp(-0.5 * x * x)) {
                    return x;
                }
            }
        }

        // The ziggurat of 256 layers: the low 8 bits the layer, the 56
        // above them the value
        double _exponential() noexcept {
            for (;;) {
                uint64_t u = _state.take();
                size_t i = size_t(u & 255);
                uint64_t j = u >> 8;
                double x = double(j) * detail::ExponentialW[i];
                if (j < detail::ExponentialK[i]) {
                    return x;
                }
                if (i == 0) {
                    return detail::ExponentialTail - std::log(_open_unit());
                }
                double f0 = detail::ExponentialF[i];
                double f1 = detail::ExponentialF[i - 1];
                if (f0 + _open_unit() * (f1 - f0) < std::exp(-x)) {
                    return x;
                }
            }
        }

        detail::ChaCha8 _state;
        // the constants of the last mean and of the last n and p, made
        // when they change (as NumPy keeps its binomial's): draws of the
        // same distribution one after another pay for the logarithms,
        // the power and the gamma functions once
        detail::PoissonConstants _poisson_constants;
        detail::BinomialConstants _binomial_constants;

        friend struct detail::RandomAccess;
    };

    // Weights made once into Walker's alias table (Vose's construction,
    // exact in floating point to the last rounding): a draw is one index
    // and one coin, constant time whatever the number of weights, for the
    // many draws of a load balancer, a simulation or a test's traffic. A
    // handle: copies share the table, which nothing changes
    class weighted_index {
        friend class random;

    public:
        // No weights, a negative, infinite or NaN one, or all of them 0 is
        // domain_error
        SGCL_API explicit weighted_index(span<const double> weights);

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _s->weights.size();
        }

        // The probability of index i: its weight over their sum
        SGCL_INLINE_HOT double probability(size_t i) const {
            if (i >= _s->weights.size()) {
                throw out_of_range("sgcl::math::weighted_index::probability: an index past the weights");
            }
            return _s->weights[i];
        }

    private:
        // A column's probability of its own index as a fraction of 2^64
        static uint64_t _threshold(double probability) noexcept {
            return probability < 1 ? uint64_t(std::ldexp(probability, 64)) : UINT64_MAX;
        }

        struct State {
            vector<double> weights;       // normalized
            vector<uint64_t> threshold;   // of the column's own index, of 2^64
            vector<uint32_t> alias;       // the column's other index
        };

        tracked_ptr<State> _s;
    };

    // The Zipf distribution of Go's rand.Zipf: P(k) proportional to
    // (v + k)^-s for k of 0 … imax, s > 1 and v >= 1, sampled by Hörmann and
    // Derflinger's rejection-inversion ("Rejection-inversion to generate
    // variates from monotone discrete distributions", 1996): one uniform
    // variate and one power a draw on the average, no table. The ranks of
    // words, of web pages, of keys in a cache: a value, its constants made
    // once
    class zipf {
        friend class random;

    public:
        // s <= 1, v < 1 or NaN is domain_error; parameters past double
        // precision (more than 2^-20 of the draws could land off their
        // rank: v too large or s too near 1 for imax) invalid_argument
        SGCL_API zipf(double s, double v, uint64_t imax);

        SGCL_INLINE_HOT double s() const noexcept {
            return _q;
        }

        SGCL_INLINE_HOT double v() const noexcept {
            return _v;
        }

        SGCL_INLINE_HOT uint64_t imax() const noexcept {
            return uint64_t(_imax);
        }

    private:
        // The hat of the rejection-inversion: h(x) = (v + x)^-q and its
        // integral H(x) = (v + x)^e / e with e = 1 - q (negative, so H
        // rises towards 0); a draw is uniform over H from _area_end =
        // H(imax + 1/2) down by _area_width to H(1/2) - h(0), its inverse
        // rounded to k, accepted at once when k - x <= _squeeze
        double _q = 2, _v = 1, _imax = 0;
        double _e = -1, _e_inv = -1;
        double _area_end = 0, _area_width = 0, _squeeze = 0;
    };

    SGCL_INLINE_HOT size_t random::next_weighted(const weighted_index& table) noexcept {
        // one draw: its product with the columns, the column in the high
        // word, the low word uniform over the column (to n / 2^64) and
        // compared with the column's threshold
        const auto& s = *table._s;
        uint64_t lo;
        const size_t i = size_t(detail::mul_wide(_state.take(), uint64_t(s.alias.size()), lo));
        return lo < s.threshold[i] ? i : s.alias[i];
    }

    namespace detail {
        // A random over a key of 32 bytes, for the tests that check the
        // stream against the specification's vectors and against Go
        struct RandomAccess {
            SGCL_INLINE_HOT static random from_key(const unsigned char (&key)[32]) noexcept {
                random r(0);
                r._state.init(key);
                return r;
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::random) == 592);
    static_assert(alignof(sgcl::math::random) == 8);
    static_assert(sizeof(sgcl::math::weighted_index) == 8);
    static_assert(alignof(sgcl::math::weighted_index) == 8);
    static_assert(sizeof(sgcl::math::zipf) == 64);
    static_assert(alignof(sgcl::math::zipf) == 8);
    static_assert(sizeof(sgcl::math::detail::ChaCha8) == 304);
    static_assert(alignof(sgcl::math::detail::ChaCha8) == 8);
}
#endif
// ABI layout end
