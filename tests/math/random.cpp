//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <sgcl/math/math.h>
#include <tests/math/c2sp_vectors.h>
#include <tests/math/random_vectors.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {
    math::random from_text_key(const char* text) {
        unsigned char key[32];
        std::memcpy(key, text, 32);
        return math::detail::RandomAccess::from_key(key);
    }

    // Kolmogorov–Smirnov: the largest distance between the sample's
    // distribution and the one it should have
    template<class Cdf>
    double ks_distance(std::vector<double> xs, Cdf cdf) {
        std::sort(xs.begin(), xs.end());
        double n = double(xs.size());
        double d = 0;
        for (size_t i = 0; i < xs.size(); ++i) {
            double f = cdf(xs[i]);
            d = std::max(d, std::max(f - double(i) / n, double(i + 1) / n - f));
        }
        return d;
    }

    // Whether pick takes an argument of this type and category (R&& of a
    // non-reference R is an rvalue)
    template<class R>
    concept can_pick = requires(math::random& g, R&& r) { g.pick(std::forward<R>(r)); };

    double chi_square(const std::vector<long>& counts, double expected) {
        double chi = 0;
        for (long c : counts) {
            chi += (double(c) - expected) * (double(c) - expected) / expected;
        }
        return chi;
    }
}

// The specification's own sample output: three iterations, two rekeyings
TEST(Random_Tests, C2spVectors) {
    auto r = from_text_key(math_vectors::c2sp_key);
    for (size_t i = 0; i < std::size(math_vectors::c2sp_output); ++i) {
        ASSERT_EQ(r.next_uint64(), math_vectors::c2sp_output[i]) << "word " << i;
    }
}

// Go's ChaCha8 past what the specification lists, and the key random(42)
// stands for
TEST(Random_Tests, SameStreamAsGo) {
    auto r = from_text_key(math_vectors::c2sp_key);
    for (size_t i = 0; i < std::size(math_vectors::go_ascii_key); ++i) {
        ASSERT_EQ(r.next_uint64(), math_vectors::go_ascii_key[i]) << "word " << i;
    }
    math::random seeded(42);
    for (size_t i = 0; i < std::size(math_vectors::go_seed_42); ++i) {
        ASSERT_EQ(seeded.next_uint64(), math_vectors::go_seed_42[i]) << "word " << i;
    }
}

// Bounds that take the mask (powers of two), Lemire's multiplication, and
// its rejection (3·2^61 rejects a quarter of the draws, 2^63 - 1 and
// 2^62 + 1 about half and a quarter): the numbers Go's Int64N gives
TEST(Random_Tests, NextIntAsGo) {
    for (auto& t : math_vectors::go_int64n) {
        math::random r(7);
        for (int i = 0; i < 20; ++i) {
            ASSERT_EQ(r.next_int(t.bound), t.draws[i]) << "bound " << t.bound << " draw " << i;
        }
    }
    math::random r(7);
    for (double expected : math_vectors::go_float64) {
        ASSERT_EQ(r.next_double(), expected);
    }
}

TEST(Random_Tests, PermutationAndShuffleAsGo) {
    math::random r(7);
    auto p = r.permutation(10);
    ASSERT_EQ(p.size(), 10u);
    for (size_t i = 0; i < 10; ++i) {
        EXPECT_EQ(p[i], math_vectors::go_perm_10[i]);
    }
    math::random s(7);
    vector<size_t> v;
    for (auto i : range(size_t(1000))) {
        v.push_back(i);
    }
    s.shuffle(v);
    for (size_t i = 0; i < 1000; ++i) {
        ASSERT_EQ(v[i], math_vectors::go_perm_1000[i]);
    }
    std::vector<int> std_vector = {1, 2, 3};
    s.shuffle(std_vector);                    // any range of random access
    std::sort(std_vector.begin(), std_vector.end());
    EXPECT_EQ(std_vector, (std::vector<int>{1, 2, 3}));
    vector<int> empty;
    s.shuffle(empty);
    EXPECT_EQ(s.permutation(0).size(), 0u);
}

TEST(Random_Tests, Ranges) {
    math::random r(1);
    for (int i = 0; i < 10000; ++i) {
        auto die = r.next_int(1, 7);
        ASSERT_TRUE(die >= 1 && die <= 6);
        auto x = r.next_int(-3, 2);
        ASSERT_TRUE(x >= -3 && x < 2);
        ASSERT_EQ(r.next_int(1), 0);
        ASSERT_EQ(r.next_int(5, 6), 5);
        auto whole = r.next_int(INT64_MIN, INT64_MAX);
        ASSERT_LT(whole, INT64_MAX);
        double d = r.next_double();
        ASSERT_TRUE(d >= 0 && d < 1);
    }
    EXPECT_THROW(r.next_int(0), std::domain_error);
    EXPECT_THROW(r.next_int(-5), std::domain_error);
    EXPECT_THROW(r.next_int(3, 3), std::domain_error);
    EXPECT_THROW(r.next_int(4, 3), std::domain_error);
    EXPECT_THROW(r.next_normal(0, -1), std::domain_error);
    EXPECT_THROW(r.next_normal(0, std::nan("")), std::domain_error);
    EXPECT_THROW(r.next_exponential(0), std::domain_error);
    EXPECT_THROW(r.next_exponential(-1), std::domain_error);
    EXPECT_EQ(r.next_normal(5, 0), 5);
}

// Every value as likely: small bounds, a range, a bound whose draws are
// rejected a quarter of the time, and a coin
TEST(Random_Tests, UniformByChiSquare) {
    math::random r(2);
    const long n = 600000;
    std::vector<long> six(6);
    std::vector<long> range(5);
    std::vector<long> thirds(3);
    std::vector<long> coin(2);
    for (long i = 0; i < n; ++i) {
        ++six[size_t(r.next_int(6))];
        ++range[size_t(r.next_int(-2, 3) + 2)];
        ++thirds[size_t(r.next_int(int64_t(3) << 61) >> 61)];
        ++coin[r.next_bool()];
    }
    // p = 0.001 for 5, 4, 2 and 1 degrees of freedom
    EXPECT_LT(chi_square(six, n / 6.0), 20.5);
    EXPECT_LT(chi_square(range, n / 5.0), 18.5);
    EXPECT_LT(chi_square(thirds, n / 3.0), 13.8);
    EXPECT_LT(chi_square(coin, n / 2.0), 10.8);
}

// All 24 orders of four elements, as often each
TEST(Random_Tests, ShuffleOfFourByChiSquare) {
    math::random r(3);
    std::vector<long> counts(24);
    const long n = 240000;
    for (long i = 0; i < n; ++i) {
        int v[4] = {0, 1, 2, 3};
        r.shuffle(v);
        // The rank of the permutation (Lehmer code)
        int rank = 0;
        for (int a = 0; a < 4; ++a) {
            int smaller = 0;
            for (int b = a + 1; b < 4; ++b) {
                smaller += v[b] < v[a];
            }
            rank = rank * (4 - a) + smaller;
        }
        ++counts[size_t(rank)];
    }
    EXPECT_LT(chi_square(counts, n / 24.0), 49.7);   // p = 0.001, 23 degrees of freedom
}

TEST(Random_Tests, NormalDistribution) {
    math::random r(4);
    const size_t n = 400000;
    std::vector<double> xs(n);
    double sum = 0;
    double squares = 0;
    size_t tail = 0;
    for (auto& x : xs) {
        x = r.next_normal();
        sum += x;
        squares += x * x;
        tail += std::fabs(x) > math::detail::NormalTail;
    }
    double mean = sum / n;
    double variance = squares / n - mean * mean;
    EXPECT_NEAR(mean, 0, 5 / std::sqrt(double(n)));
    EXPECT_NEAR(variance, 1, 5 * std::sqrt(2.0 / n));
    double d = ks_distance(xs, [](double x) { return 0.5 * std::erfc(-x / std::sqrt(2.0)); });
    EXPECT_LT(d, 1.95 / std::sqrt(double(n)));   // p = 0.001
    // The tail beyond the base layer, sampled apart: 2(1 - Φ(r)) of the draws, r = 3.4426
    double expected = 2 * n * 0.5 * std::erfc(math::detail::NormalTail / std::sqrt(2.0));
    EXPECT_NEAR(double(tail), expected, 5 * std::sqrt(expected));
    math::random s(4);
    double scaled = s.next_normal(100, 15);
    math::random t(4);
    EXPECT_EQ(scaled, 100 + 15 * t.next_normal());
}

TEST(Random_Tests, ExponentialDistribution) {
    math::random r(5);
    const size_t n = 400000;
    std::vector<double> xs(n);
    double sum = 0;
    size_t tail = 0;
    for (auto& x : xs) {
        x = r.next_exponential();
        ASSERT_GE(x, 0);
        sum += x;
        tail += x > math::detail::ExponentialTail;
    }
    EXPECT_NEAR(sum / n, 1, 5 / std::sqrt(double(n)));
    double d = ks_distance(xs, [](double x) { return 1 - std::exp(-x); });
    EXPECT_LT(d, 1.95 / std::sqrt(double(n)));
    double expected = n * std::exp(-math::detail::ExponentialTail);
    EXPECT_NEAR(double(tail), expected, 5 * std::sqrt(expected));
    math::random s(5);
    math::random t(5);
    EXPECT_EQ(s.next_exponential(4), t.next_exponential() / 4);
}

namespace {
    // Whether k is the least integer with k * w >= e, exactly, for doubles
    // e >= 0 and w > 0: the threshold of random.h's sure test m < k, which
    // then passes exactly the m whose m * w lies below e
    bool least_threshold(uint64_t k, double e, double w) {
        if (e == 0) {
            return k == 0;
        }
        int ee = 0;
        int ew = 0;
        auto me = (unsigned __int128)std::ldexp(std::frexp(e, &ee), 53);
        auto mw = (unsigned __int128)std::ldexp(std::frexp(w, &ew), 53);
        int d = ee - ew;   // e / w = me / mw * 2^d
        auto at_least = [&](unsigned __int128 n) {   // n * w >= e
            return d >= 0 ? n * mw >= (me << d) : ((n * mw) << -d) >= me;
        };
        return d < 64 && d > -64 && k > 0 && at_least(k) && !at_least(k - 1);
    }

    // The tables of one ziggurat held to the method's equations, from the
    // tables alone: n layers of one area v, the base r f(r) with the tail
    // beyond r, every other layer x_i (f(x_{i-1}) - f(x_i)), the top one
    // reaching f(0) = 1
    template<class Density>
    void expect_ziggurat(const uint64_t* k, const double* w, const double* f, size_t n, double r, double v,
                         Density density) {
        const double scale = 0x1p56;
        const double tolerance = 1e-13;   // the old tables were 1.2e-9 (normal) and 3.9e-13 (exponential) off
        EXPECT_EQ(w[n - 1] * scale, r);
        EXPECT_EQ(f[0], 1.0);
        EXPECT_NEAR(w[0] * scale * f[n - 1], v, tolerance * v) << "the base layer";
        EXPECT_TRUE(least_threshold(k[0], r, w[0])) << "the base layer's threshold " << k[0];
        EXPECT_EQ(k[1], 0u);
        for (size_t i = 1; i < n; ++i) {
            double x = w[i] * scale;
            double inner = i == 1 ? 0.0 : w[i - 1] * scale;
            EXPECT_LT(inner, x) << "layer " << i;
            EXPECT_NEAR(x * (f[i - 1] - f[i]), v, tolerance * v) << "layer " << i;
            EXPECT_NEAR(f[i], density(x), 1e-14 * density(x)) << "layer " << i;
            if (i > 1) {
                EXPECT_TRUE(least_threshold(k[i], inner, w[i])) << "layer " << i << " threshold " << k[i];
            }
        }
    }
}

// The six tables of detail/ziggurat.h from the method's equations, not from
// their generator: the area v of a layer is r f(r) plus the tail's integral,
// erfc for the normal, exp(-r) for the exponential, with r the tables' own
// tail edge; r agrees with the root the provenance probe of DESIGN 1181
// computed apart (3.44261985589665212..., 7.69711747013104971...)
TEST(Random_Tests, ZigguratTablesHoldTheEquations) {
    using namespace math::detail;
    const double pi = 3.14159265358979323846;
    double r = NormalTail;
    EXPECT_NEAR(r, 3.44261985589665212, 1e-15);
    double v = r * std::exp(-0.5 * r * r) + std::sqrt(pi / 2) * std::erfc(r / std::sqrt(2.0));
    expect_ziggurat(NormalK, NormalW, NormalF, 128, r, v, [](double x) { return std::exp(-0.5 * x * x); });
    r = ExponentialTail;
    EXPECT_NEAR(r, 7.69711747013104971, 1e-15);
    v = (r + 1) * std::exp(-r);
    expect_ziggurat(ExponentialK, ExponentialW, ExponentialF, 256, r, v, [](double x) { return std::exp(-x); });
}

// random(42) is a promise across versions of the library: these values
// are a record of this library's own stream (no other implementation draws
// these distributions so), written down when the distributions were made
// and must not move. The normal and the exponential moved once, in their
// low bits, when the ziggurat's tables were computed from the method's
// equations (DESIGN 1181): 0x1.d27b8160d0717p-3 and 0x1.c4706f7ed3e4bp+0
// before, the values below the library's after
TEST(Random_Tests, GoldenValues) {
    math::random r(42);
    EXPECT_EQ(r.next_uint64(), math_vectors::go_seed_42[0]);
    EXPECT_EQ(r.next_int(100), 20);
    EXPECT_EQ(r.next_normal(), 0x1.d27b815fdba3bp-3);
    EXPECT_EQ(r.next_exponential(), 0x1.c4706f7ed3e45p+0);
    EXPECT_EQ(r.next_bool(), true);
    EXPECT_EQ(r.next_double(), 0x1.43e6b4369249ap-2);
}

TEST(Random_Tests, Bytes) {
    math::random r(9);
    math::random s(9);
    byte buffer[21];
    r.next_bytes(span<byte>(buffer, sizeof buffer));
    for (size_t i = 0; i < sizeof buffer; i += 8) {
        uint64_t w = s.next_uint64();
        for (size_t b = 0; b < 8 && i + b < sizeof buffer; ++b) {
            ASSERT_EQ(buffer[i + b], byte(w >> (8 * b)));
        }
    }
    EXPECT_EQ(r.next_uint64(), s.next_uint64());   // the rest of the last draw dropped
    r.next_bytes(slice<byte>());
    EXPECT_EQ(r.next_uint64(), s.next_uint64());
}

TEST(Random_Tests, Pick) {
    math::random r(10);
    vector<int> cards = {1, 2, 3, 4, 5, 6, 7, 8};
    std::vector<long> counts(9);
    for (int i = 0; i < 80000; ++i) {
        ++counts[size_t(r.pick(cards))];
    }
    counts.erase(counts.begin());
    EXPECT_LT(chi_square(counts, 10000), 24.3);   // p = 0.001, 7 degrees of freedom
    int& chosen = r.pick(cards);                   // the element itself
    chosen = 100;
    EXPECT_TRUE(std::find(cards.begin(), cards.end(), 100) != cards.end());
    const vector<int>& view = cards;
    const int& seen = r.pick(view);
    EXPECT_TRUE(seen >= 1);
    vector<int> empty;
    EXPECT_THROW(r.pick(empty), std::out_of_range);
    int plain[] = {7};
    EXPECT_EQ(r.pick(plain), 7);
    // A temporary, const or not, is refused: the element handed back would
    // outlive it
    static_assert(!can_pick<std::vector<int>>);
    static_assert(!can_pick<const std::vector<int>>);
    static_assert(!can_pick<const vector<int>>);
    static_assert(can_pick<const std::vector<int>&>);
    static_assert(can_pick<vector<int>&>);
}

TEST(Random_Tests, StandardGenerator) {
    static_assert(std::uniform_random_bit_generator<math::random>);
    math::random r(11);
    math::random s(11);
    EXPECT_EQ(r(), s.next_uint64());
    std::uniform_int_distribution<int> dist(1, 6);
    int x = dist(r);
    EXPECT_TRUE(x >= 1 && x <= 6);
    std::vector<int> from = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    std::vector<int> out;
    std::ranges::sample(from, std::back_inserter(out), 3, r);
    EXPECT_EQ(out.size(), 3u);
}

// A copy draws what the original draws
TEST(Random_Tests, CopyCopiesTheStream) {
    math::random r(12);
    r.next_uint64();
    math::random c = r;
    for (int i = 0; i < 300; ++i) {
        ASSERT_EQ(r.next_uint64(), c.next_uint64());
    }
}

// Defaults never repeat one another: in one thread, and across threads
// each keyed from the system on its first default
TEST(Random_Tests, DefaultsAreDistinct) {
    std::mutex m;
    std::set<uint64_t> seen;
    auto draw = [&] {
        std::vector<uint64_t> mine;
        for (int i = 0; i < 200; ++i) {
            math::random r;
            mine.push_back(r.next_uint64());
        }
        std::lock_guard lock(m);
        seen.insert(mine.begin(), mine.end());
    };
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back(draw);
    }
    draw();
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(seen.size(), 9u * 200u);
}

#if !defined(_WIN32)
// A child of fork() has a copy of its parent's generator for the thread;
// it must key itself again, or the two draw the same numbers
TEST(Random_Tests, ForkedChildDiffers) {
    math::random warm;          // the thread's generator exists before the fork
    (void)warm;
    int fds[2];
    ASSERT_EQ(::pipe(fds), 0);
    pid_t pid = ::fork();
    ASSERT_GE(pid, 0);
    if (pid == 0) {
        math::random child;
        uint64_t v = child.next_uint64();
        (void)!::write(fds[1], &v, sizeof v);
        ::_exit(0);
    }
    math::random parent;
    uint64_t mine = parent.next_uint64();
    uint64_t theirs = 0;
    ASSERT_EQ(::read(fds[0], &theirs, sizeof theirs), ssize_t(sizeof theirs));
    int status = 0;
    ::waitpid(pid, &status, 0);
    ::close(fds[0]);
    ::close(fds[1]);
    EXPECT_NE(mine, theirs);
}
#endif

//----------------------------------------------------------------------------
// next_poisson, held to the Poisson mass (package 1496: the draw from a mean
// of 10 written again from Hörmann's preprint of 1992)
//----------------------------------------------------------------------------
//
// The test of fit. Each mean draws N = 10^7 variates; the counts go into
// cells of consecutive k, each expecting at least N/200 draws (17 cells at a
// mean of 10, 46 at 100, 194 at 10^6), and the chi-square statistic is held
// under its quantile of 1 - 10^-6 (Wilson and Hilferty, z = 4.75), so a
// correct draw fails one mean's test once in a million seeds; with the means'
// sample means and variances (each within 5 standard errors, 5.7e-7 apart)
// and the low bits, a run of the Poisson tests (thirteen chi-square tests,
// each failing with 7.3e-7 to 9.8e-7 by the regularized gamma function at
// its bound, and twenty-two checks of a moment) fails about once in 43 000
// seeds. The seeds are fixed: a pass is a pass every time. The power, from
// the distribution each wrong draw gives (integrated over u for every k, a
// scratch script of the package): a squeeze kept to |u| <= 0.45 for 0.43 has
// a noncentrality of 118 at a mean of 10, 310 at 100 and 2153 at 10^6, the
// statistic 21 of its standard deviations past the bound at 10^6; the final
// test with (k - 1/2) for (k + 1/2) 196 861 at 10 and 82 139 at 100; without
// its 1/α 57 871 at 10; without the Stirling tail (an error of 1/(12k) in ln
// k!, 0.0083 at k = 10) 126 at 10 and at 10.01, each past the bound with a
// probability of 0.9998. The paper's two Stirling terms and its box's 0.43
// for the table's 0.445 move the mass by less than any feasible sample sees
// (the latter's noncentrality is under 0.1 at 10^7 draws).
namespace {
    // The bound of a chi-square statistic of df degrees of freedom at p =
    // 10^-6 (Wilson and Hilferty: z = 4.75)
    double poisson_chi_bound(int df) {
        const double k = df;
        const double z = 4.75;
        const double t = 1 - 2 / (9 * k) + z * std::sqrt(2 / (9 * k));
        return k * t * t * t;
    }

    // The Poisson mass of k for k of lo … hi, computed exactly from its
    // definition, f(k + 1) = f(k)·mean / (k + 1): from the mode both ways,
    // then divided by the sum, so neither lgamma nor the exponential of a
    // large number enters, and each mass is within (hi - lo + 2)·2^-52 of
    // its value relative to it. The range is mean ± (12 sd + 20), outside
    // which the mass is under e^-(t^2 / (2 (mean + t/3))) for t = 12 sd + 20
    // (Bernstein's bound of each tail), below 10^-24 for every mean here,
    // left out of the sum.
    struct PoissonMass {
        int64_t lo = 0;
        std::vector<double> mass;
    };

    PoissonMass poisson_mass(double mean) {
        const double reach = 12 * std::sqrt(mean) + 20;
        PoissonMass p;
        p.lo = std::max<int64_t>(0, int64_t(std::ceil(mean - reach)));
        const int64_t hi = int64_t(std::floor(mean + reach));
        const int64_t mode = int64_t(std::floor(mean));
        p.mass.assign(size_t(hi - p.lo + 1), 0);
        p.mass[size_t(mode - p.lo)] = 1;
        for (int64_t k = mode; k < hi; ++k) {
            p.mass[size_t(k + 1 - p.lo)] = p.mass[size_t(k - p.lo)] * mean / double(k + 1);
        }
        for (int64_t k = mode; k > p.lo; --k) {
            p.mass[size_t(k - 1 - p.lo)] = p.mass[size_t(k - p.lo)] * double(k) / mean;
        }
        double sum = 0;
        for (double m : p.mass) {
            sum += m;
        }
        for (double& m : p.mass) {
            m /= sum;
        }
        return p;
    }

    // The chi-square statistic of the counts of k (counts[i] for k = lo + i;
    // the draws below lo and above the range in the first and the last) in
    // cells of consecutive k expecting at least n/200 draws each
    struct Fit {
        double stat = 0;
        int df = 0;
    };

    Fit poisson_fit(const PoissonMass& p, const std::vector<double>& counts, double n) {
        std::vector<double> observed;
        std::vector<double> expected;
        double o = 0;
        double e = 0;
        for (size_t i = 0; i < p.mass.size(); ++i) {
            o += counts[i];
            e += p.mass[i] * n;
            if (e >= n / 200) {
                observed.push_back(o);
                expected.push_back(e);
                o = 0;
                e = 0;
            }
        }
        // what is left after the last full cell joins it
        observed.back() += o;
        expected.back() += e;
        Fit f;
        for (size_t i = 0; i < observed.size(); ++i) {
            f.stat += (observed[i] - expected[i]) * (observed[i] - expected[i]) / expected[i];
        }
        f.df = int(observed.size()) - 1;
        return f;
    }

    // The draws of one mean: their counts by k, the sums of k - whole and of
    // its square, the least k
    struct PoissonSample {
        double mean = 0;
        int64_t whole = 0;
        PoissonMass p;
        std::vector<double> counts;
        double n = 0, sum = 0, squares = 0;
        uint64_t least = UINT64_MAX;

        explicit PoissonSample(double m)
        : mean(m)
        , whole(int64_t(std::floor(m)))
        , p(poisson_mass(m))
        , counts(p.mass.size(), 0) {}

        void add(uint64_t k) {
            least = std::min(least, k);
            const double d = double(int64_t(k) - whole);
            n += 1;
            sum += d;
            squares += d * d;
            counts[size_t(std::clamp<int64_t>(int64_t(k) - p.lo, 0, int64_t(p.mass.size()) - 1))] += 1;
        }

        // The fit to the mass, and the sample's mean and variance held to
        // the mean within 5 standard errors (the variance's from the
        // Poisson fourth moment, mean + 3 mean^2)
        void check() const {
            const Fit f = poisson_fit(p, counts, n);
            EXPECT_LT(f.stat, poisson_chi_bound(f.df)) << "mean " << mean << ": chi-square " << f.stat << " on " << f.df;
            const double centre = sum / n;   // the sample mean - whole
            const double variance = (squares - n * centre * centre) / (n - 1);
            EXPECT_NEAR(centre, mean - double(whole), 5 * std::sqrt(mean / n)) << "mean " << mean;
            EXPECT_NEAR(variance, mean, 5 * std::sqrt((mean + 2 * mean * mean) / n)) << "mean " << mean;
        }
    };

    double normal_cdf(double x) {
        return 0.5 * std::erfc(-x / std::sqrt(2.0));
    }
}

// Both sides of the switch at 10 (Knuth's below, the rejection from it),
// and two means of the rejection's range
TEST(Random_Poisson, FitsTheMass) {
    const long n = 10000000;
    struct Case {
        double mean;
        uint64_t seed;
    };
    for (Case c : {Case{9.99, 101}, Case{10, 102}, Case{10.01, 103}, Case{100, 104}, Case{1e6, 105}}) {
        math::random r(c.seed);
        PoissonSample s(c.mean);
        for (long i = 0; i < n; ++i) {
            s.add(r.next_poisson(c.mean));
        }
        s.check();
        if (c.mean <= 10.01) {
            // f(0) = e^-mean, about 4.5e-5: 0 is drawn some 450 times
            EXPECT_EQ(s.least, 0u) << c.mean;
        }
    }
}

// The largest means: mean ± 4.5 sd in cells of half a standard deviation,
// their masses from the normal distribution, which is within 0.4748/√mean
// of the Poisson's at every k (the Berry–Esseen bound, the Poisson being a
// sum of as many Poisson variates of small means as one likes): 2.2e-10 at
// 2^62 on the distribution function, twice that on a cell (the difference of
// two of its values), 4.4e-3 of a draw in a cell of 10^7. And the low four
// bits of k, each value as likely, to the sixteenth decimal for a deviation
// of 2^31: a k made in doubles at 2^62, whose unit there is 1024, has none
// of them
TEST(Random_Poisson, FitsAtTheLargestMeans) {
    const long n = 10000000;
    for (double mean : {0x1p62, std::nextafter(0x1p62, 0.0)}) {
        math::random r(mean == 0x1p62 ? 106 : 107);
        const double sd = std::sqrt(mean);
        const uint64_t whole = uint64_t(mean);   // an integer, past 2^53
        std::vector<int64_t> edges;              // k - whole of each cell's first k
        for (int i = -9; i <= 9; ++i) {
            edges.push_back(int64_t(std::llround(i * 0.5 * sd)));
        }
        std::vector<double> counts(edges.size() + 1, 0);
        std::vector<long> low(16, 0);
        double sum = 0;
        double squares = 0;
        int64_t farthest = 0;
        for (long i = 0; i < n; ++i) {
            const uint64_t k = r.next_poisson(mean);
            const int64_t d = int64_t(k - whole);   // the draw stays below 2^63
            farthest = std::max(farthest, d < 0 ? -d : d);
            sum += double(d);
            squares += double(d) * double(d);
            counts[size_t(std::upper_bound(edges.begin(), edges.end(), d) - edges.begin())] += 1;
            ++low[k & 15];
        }
        // P(k - whole < e) = P(k <= whole + e - 1), by the normal law with
        // the half unit of a lattice
        double stat = 0;
        double below = 0;
        for (size_t i = 0; i <= edges.size(); ++i) {
            const double upto = i < edges.size() ? normal_cdf((double(edges[i]) - 0.5) / sd) : 1;
            const double e = (upto - below) * double(n);
            stat += (counts[i] - e) * (counts[i] - e) / e;
            below = upto;
        }
        EXPECT_LT(stat, poisson_chi_bound(int(edges.size()))) << "mean " << mean;
        const double nd = double(n);
        const double centre = sum / nd;
        EXPECT_NEAR(centre, 0, 5 * std::sqrt(mean / nd)) << "mean " << mean;
        EXPECT_NEAR((squares - nd * centre * centre) / (nd - 1), mean, 5 * std::sqrt((mean + 2 * mean * mean) / nd)) << "mean " << mean;
        // past 8 sd: 1.2e-15 a draw
        EXPECT_LT(double(farthest), 8 * sd) << "mean " << mean;
        double low_stat = 0;
        for (long c : low) {
            low_stat += (double(c) - nd / 16) * (double(c) - nd / 16) / (nd / 16);
        }
        EXPECT_LT(low_stat, poisson_chi_bound(15)) << "mean " << mean;
    }
}

// The method's three conditions, for the constants the draw uses (Table 1
// through PoissonConstants::set, its Shift, SqueezeUs and RefuseUs), from the
// mathematics: with h(u) = α f(floor G(u)) G'(u), h <= 1 everywhere (the
// rejection is exact), h >= vr where 1/2 - |u| >= SqueezeUs (the squeeze keeps
// only what the test would keep), h <= 1/2 - |u| where 1/2 - |u| < RefuseUs
// (the outer test refuses only what it would refuse). No sample can see these:
// the box's 0.43 for the table's 0.445 moves the mass by a noncentrality of
// about 1e-4 at 10^7 draws. At one mean each is exact k by k: on the u of one
// k, h is monotone in |u| on each side of 0, so its extremes over any part of
// that interval lie at the part's ends, found by G's closed-form inverse.
// Over the means: a grid of 10 to 100 by 0.005, which holds h's worst near 1
// (24.13) between its points, and a geometric one to 10^6; and the means
// where an edge of the squeeze, u = ∓0.43, meets an integer, where an
// interval of k shrinks to the edge and the squeeze's margin is a limit
// (its least, 1.43e-5, at 30.8424), solved for every integer from 10 to 1000
namespace {
    // u with G(u) = y, G(u) = (2a / (1/2 - |u|) + b) u + c: for y >= c, s =
    // 1/2 - u is the positive root of b s^2 + (2a - b/2 + y - c) s - a = 0;
    // below c by G's symmetry about (0, c)
    double poisson_g_inverse(double y, double a, double b, double c) {
        if (y < c) {
            return -poisson_g_inverse(2 * c - y, a, b, c);
        }
        const double q = 2 * a - 0.5 * b + (y - c);
        const double r = std::sqrt(q * q + 4 * a * b);
        const double s = q < 0 ? (r - q) / (2 * b) : 2 * a / (q + r);
        return 0.5 - s;
    }

    double poisson_g_slope(double u, const math::detail::PoissonConstants& p) {
        const double us = 0.5 - std::fabs(u);
        return p.a / (us * us) + p.b;
    }

    double poisson_log_mass(double k, double mean) {
        return -mean + k * std::log(mean) - std::lgamma(k + 1);
    }

    struct PoissonMargins {
        double hat = -1;      // the largest h
        double squeeze = 9;   // the least h - vr inside the squeeze
        double outer = -9;    // the largest h - (1/2 - |u|) inside the outer test
    };

    PoissonMargins poisson_margins(double mean) {
        using math::detail::PoissonConstants;
        PoissonConstants p;
        p.set(mean);
        const double c = mean + PoissonConstants::Shift;
        const double keep = 0.5 - PoissonConstants::SqueezeUs;
        const double refuse = 0.5 - PoissonConstants::RefuseUs;
        const double sd = std::sqrt(mean);
        const double k0 = std::max(0.0, std::floor(mean - 12 * sd - 30));
        const double k1 = std::floor(mean + 12 * sd + 30);
        PoissonMargins m;
        double lo = poisson_g_inverse(k0, p.a, p.b, c);
        for (double k = k0; k <= k1; ++k) {
            const double hi = poisson_g_inverse(k + 1, p.a, p.b, c);
            const double base = poisson_log_mass(k, mean) - std::log(p.bound);
            auto h = [&](double u) { return std::exp(base + std::log(poisson_g_slope(u, p))); };
            for (double u : {lo, hi}) {
                if (std::fabs(u) < 0.5) {
                    m.hat = std::max(m.hat, h(u));
                }
            }
            const double l = std::max(lo, -keep);
            const double r = std::min(hi, keep);
            if (l <= r) {
                const double u = l <= 0 && 0 <= r ? 0 : (r < 0 ? r : l);
                m.squeeze = std::min(m.squeeze, h(u) - p.vr);
            }
            for (double u : {lo, hi}) {
                if (std::fabs(u) > refuse && std::fabs(u) < 0.5) {
                    m.outer = std::max(m.outer, h(u) - (0.5 - std::fabs(u)));
                }
            }
            lo = hi;
        }
        return m;
    }
}

TEST(Random_Poisson, MethodConditions) {
    using math::detail::PoissonConstants;
    std::vector<double> means;
    for (int i = 0; i <= 18000; ++i) {
        means.push_back(10 + i * 0.005);
    }
    for (double m = 100; m <= 1e6; m *= 1.05) {
        means.push_back(m);
    }
    double worst_hat = 0, worst_squeeze = 1, worst_outer = -1;
    double at_hat = 0, at_squeeze = 0, at_outer = 0;
    for (double mean : means) {
        const PoissonMargins m = poisson_margins(mean);
        if (m.hat > worst_hat) {
            worst_hat = m.hat;
            at_hat = mean;
        }
        if (m.squeeze < worst_squeeze) {
            worst_squeeze = m.squeeze;
            at_squeeze = mean;
        }
        if (m.outer > worst_outer) {
            worst_outer = m.outer;
            at_outer = mean;
        }
    }
    // the edges' crossings: the mean where G(∓0.43) = n, and the limit of the
    // interval that shrinks to the edge from inside (k = n - 1 at -0.43, k = n
    // at +0.43)
    const double keep = 0.5 - PoissonConstants::SqueezeUs;
    for (double edge : {-keep, keep}) {
        auto g = [&](double mean) {
            PoissonConstants p;
            p.set(mean);
            return (2 * p.a / (0.5 - keep) + p.b) * edge + mean + PoissonConstants::Shift;
        };
        for (double n = std::ceil(g(10)); g(1000) >= n; ++n) {
            double lo = 10, hi = 1000;
            for (int i = 0; i < 100; ++i) {
                const double mid = 0.5 * (lo + hi);
                (g(mid) < n ? lo : hi) = mid;
            }
            PoissonConstants p;
            p.set(hi);
            const double k = edge < 0 ? n - 1 : n;
            const double margin = std::exp(poisson_log_mass(k, hi) - std::log(p.bound) + std::log(poisson_g_slope(edge, p))) - p.vr;
            if (margin < worst_squeeze) {
                worst_squeeze = margin;
                at_squeeze = hi;
            }
        }
    }
    EXPECT_LE(worst_hat, 1) << "at a mean of " << at_hat;
    EXPECT_GE(worst_squeeze, 0) << "at a mean of " << at_squeeze;
    EXPECT_LE(worst_outer, 0) << "at a mean of " << at_outer;
    std::printf("hat %.7f at %.4f, squeeze %.4g at %.6f, outer %.4g at %.4f\n", worst_hat, at_hat, worst_squeeze, at_squeeze,
                worst_outer, at_outer);
}

// Means switched between calls and back: each draw is of its own mean,
// whichever the generator kept the constants of (Knuth's below 10, the
// rejection's from 10, two means of the rejection)
TEST(Random_Poisson, MeanChangedBetweenCalls) {
    math::random r(108);
    PoissonSample s[] = {PoissonSample(9.99), PoissonSample(10), PoissonSample(100), PoissonSample(1e6)};
    for (long i = 0; i < 1000000; ++i) {
        for (auto& one : s) {
            one.add(r.next_poisson(one.mean));
        }
    }
    for (const auto& one : s) {
        one.check();
    }
}

TEST(Random_Poisson, Boundaries) {
    static_assert(std::is_same_v<decltype(std::declval<math::random&>().next_poisson(1.0)), uint64_t>);
    math::random r(109);
    for (int i = 0; i < 1000; ++i) {
        ASSERT_EQ(r.next_poisson(0), 0u);
        ASSERT_EQ(r.next_poisson(-0.0), 0u);
        ASSERT_EQ(r.next_poisson(0x1p-1074), 0u);   // e^-mean rounds to 1
    }
    // a refused mean draws nothing and leaves the constants as they were
    (void)r.next_poisson(100);
    math::random before = r;
    EXPECT_THROW((void)r.next_poisson(-1), std::domain_error);
    EXPECT_THROW((void)r.next_poisson(-0x1p-1074), std::domain_error);
    EXPECT_THROW((void)r.next_poisson(std::nan("")), std::domain_error);
    EXPECT_THROW((void)r.next_poisson(std::numeric_limits<double>::infinity()), std::domain_error);
    EXPECT_THROW((void)r.next_poisson(-std::numeric_limits<double>::infinity()), std::domain_error);
    EXPECT_THROW((void)r.next_poisson(std::nextafter(0x1p62, 0x1p63)), std::domain_error);   // the next above the largest
    for (int i = 0; i < 1000; ++i) {
        ASSERT_EQ(r.next_poisson(100), before.next_poisson(100));
    }
    // the largest mean: a k near it, as a whole number of uint64_t
    const uint64_t k = r.next_poisson(0x1p62);
    EXPECT_LT(k > (uint64_t(1) << 62) ? k - (uint64_t(1) << 62) : (uint64_t(1) << 62) - k, uint64_t(1) << 35);
}

// A copy, and a moved-from generator (a value: the move copies), carry the
// constants of the mean with the stream and draw what the original draws
TEST(Random_Poisson, CopyAndMoveCarryTheConstants) {
    math::random a(110);
    (void)a.next_poisson(100);
    math::random b = a;
    math::random c = std::move(a);
    for (int i = 0; i < 1000; ++i) {
        const double mean = i % 3 == 0 ? 100 : (i % 3 == 1 ? 1e6 : 4.5);
        const uint64_t x = b.next_poisson(mean);
        ASSERT_EQ(c.next_poisson(mean), x) << i;
        ASSERT_EQ(a.next_poisson(mean), x) << i;
    }
}
