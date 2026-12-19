//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The distributions of math::random added in phase 1b: Poisson (Knuth's
// below 10, PTRS above), binomial (inversion, BTRS, p past one half),
// weighted draws (a walk, an alias table), Zipf (against Go's rand.Zipf on
// the same stream, tools/random_dist_oracle.go, and against its
// probabilities), sample (distinct, every set and order as likely, Floyd's
// path and the permutation's). The distributions are held to their exact
// probabilities by a chi-square test at a level that fails once in a
// million runs of a correct generator (the seeds are fixed: a pass is a pass
// every time).
#include <tests/types.h>
#include <sgcl/math/math.h>
#include <tests/math/random_dist_vectors.h>

#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace {
    namespace math = sgcl::math;

    // The chi-square statistic of the counts against the probabilities, the
    // cells under 5 expected pooled into one; and its degrees of freedom
    struct Chi {
        double stat = 0;
        int df = 0;
    };

    Chi chi_square(const std::vector<double>& counts, const std::vector<double>& probs, double draws) {
        Chi c;
        double pooled_o = 0, pooled_e = 0;
        int cells = 0;
        for (size_t i = 0; i < probs.size(); ++i) {
            const double e = probs[i] * draws;
            const double o = i < counts.size() ? counts[i] : 0;
            if (e < 5) {
                pooled_o += o;
                pooled_e += e;
                continue;
            }
            c.stat += (o - e) * (o - e) / e;
            ++cells;
        }
        if (pooled_e > 0) {
            c.stat += (pooled_o - pooled_e) * (pooled_o - pooled_e) / std::max(pooled_e, 1e-9);
            ++cells;
        }
        c.df = cells - 1;
        return c;
    }

    // The statistic's bound at p = 1e-6 (the Wilson-Hilferty approximation, z = 4.75)
    double bound(int df) {
        const double k = df;
        const double z = 4.75;
        const double t = 1 - 2 / (9 * k) + z * std::sqrt(2 / (9 * k));
        return k * t * t * t;
    }

    void expect_fits(const std::vector<double>& counts, const std::vector<double>& probs, double draws, const std::string& what) {
        auto c = chi_square(counts, probs, draws);
        ASSERT_GE(c.df, 1) << what;
        EXPECT_LT(c.stat, bound(c.df)) << what << ": chi-square " << c.stat << " on " << c.df;
    }

    double log_choose(double n, double k) {
        return std::lgamma(n + 1) - std::lgamma(k + 1) - std::lgamma(n - k + 1);
    }
}

TEST(Math_RandomDistributions, Poisson) {
    for (double mean : {0.0, 0.3, 3.5, 9.99, 10.0, 25.0, 1000.0}) {
        math::random r(uint64_t(mean * 100) + 1);
        const int draws = 200000;
        const size_t top = size_t(mean + 12 * std::sqrt(mean + 1) + 20);
        std::vector<double> counts(top + 1, 0);
        double sum = 0;
        for (int i = 0; i < draws; ++i) {
            uint64_t k = r.next_poisson(mean);
            sum += double(k);
            counts[std::min<size_t>(k, top)] += 1;
        }
        std::vector<double> probs(top + 1);
        double rest = 1;
        for (size_t k = 0; k < top; ++k) {
            probs[k] = mean == 0 ? (k == 0 ? 1 : 0) : std::exp(-mean + double(k) * std::log(mean) - std::lgamma(double(k) + 1));
            rest -= probs[k];
        }
        probs[top] = std::max(rest, 0.0);
        if (mean == 0) {
            EXPECT_EQ(sum, 0);
            continue;
        }
        EXPECT_NEAR(sum / draws, mean, 5 * std::sqrt(mean / draws)) << mean;
        expect_fits(counts, probs, draws, "poisson " + std::to_string(mean));
    }
    math::random r(1);
    EXPECT_THROW(r.next_poisson(-1), std::domain_error);
    EXPECT_THROW(r.next_poisson(std::nan("")), std::domain_error);
    EXPECT_THROW(r.next_poisson(0x1p63), std::domain_error);
    EXPECT_GT(r.next_poisson(1e12), 0u);   // far past the doubles' exact integers: a value near the mean
}

TEST(Math_RandomDistributions, Binomial) {
    struct Case {
        uint64_t n;
        double p;
    };
    for (Case c : {Case{0, 0.5}, Case{1, 0.5}, Case{10, 0.3}, Case{30, 0.2}, Case{100, 0.05}, Case{100, 0.5}, Case{1000, 0.3}, Case{1000, 0.97},
                   Case{100000, 0.0001}, Case{50, 1.0}, Case{50, 0.0}}) {
        math::random r(c.n * 7 + uint64_t(c.p * 1000));
        const int draws = 200000;
        std::vector<double> counts(c.n + 1, 0);
        double sum = 0;
        for (int i = 0; i < draws; ++i) {
            const uint64_t k = r.next_binomial(c.n, c.p);
            ASSERT_LE(k, c.n);
            sum += double(k);
            counts[k] += 1;
        }
        const std::string what = "binomial " + std::to_string(c.n) + " " + std::to_string(c.p);
        if (c.p == 0 || c.p == 1 || c.n == 0) {
            EXPECT_EQ(sum, c.p == 1 ? double(c.n) * draws : 0) << what;
            continue;
        }
        const double mean = double(c.n) * c.p;
        EXPECT_NEAR(sum / draws, mean, 5 * std::sqrt(mean * (1 - c.p) / draws)) << what;
        std::vector<double> probs(c.n + 1);
        for (uint64_t k = 0; k <= c.n; ++k) {
            probs[k] = std::exp(log_choose(double(c.n), double(k)) + double(k) * std::log(c.p) + double(c.n - k) * std::log1p(-c.p));
        }
        expect_fits(counts, probs, draws, what);
    }
    math::random r(2);
    EXPECT_THROW(r.next_binomial(10, -0.1), std::domain_error);
    EXPECT_THROW(r.next_binomial(10, 1.1), std::domain_error);
    EXPECT_THROW(r.next_binomial(10, std::nan("")), std::domain_error);
    EXPECT_LE(r.next_binomial(UINT64_MAX / 2, 0.5), UINT64_MAX / 2);
}

TEST(Math_RandomDistributions, Weighted) {
    const std::vector<double> weights = {1, 0, 3, 0.5, 2.5, 0, 3};
    const double total = 10;
    std::vector<double> probs;
    for (double w : weights) {
        probs.push_back(w / total);
    }
    sgcl::vector<double> w(weights.begin(), weights.end());
    math::weighted_index table(w);
    EXPECT_EQ(table.size(), weights.size());
    for (size_t i = 0; i < weights.size(); ++i) {
        EXPECT_DOUBLE_EQ(table.probability(i), probs[i]);
    }
    EXPECT_THROW((void)table.probability(7), std::out_of_range);
    math::random r(3);
    const int draws = 300000;
    std::vector<double> walk(weights.size(), 0), alias(weights.size(), 0);
    for (int i = 0; i < draws; ++i) {
        walk[r.next_weighted(w)] += 1;
        alias[r.next_weighted(table)] += 1;
    }
    EXPECT_EQ(walk[1] + walk[5], 0);
    EXPECT_EQ(alias[1] + alias[5], 0);
    expect_fits(walk, probs, draws, "weighted walk");
    expect_fits(alias, probs, draws, "weighted alias");
    // one weight, many equal ones, extreme ratios
    sgcl::vector<double> one = {5};
    math::weighted_index single(one);
    EXPECT_EQ(r.next_weighted(single), 0u);
    EXPECT_EQ(r.next_weighted(one), 0u);
    sgcl::vector<double> skewed = {1e-9, 1};
    math::weighted_index sk(skewed);
    int small = 0;
    for (int i = 0; i < 100000; ++i) {
        small += r.next_weighted(sk) == 0;
    }
    EXPECT_LE(small, 3);
    // refused
    for (auto bad : {std::vector<double>{}, std::vector<double>{0, 0}, std::vector<double>{1, -1}, std::vector<double>{1, std::nan("")},
                     std::vector<double>{1, INFINITY}, std::vector<double>{1e308, 1e308}}) {
        sgcl::vector<double> b(bad.begin(), bad.end());
        EXPECT_THROW((void)r.next_weighted(b), std::domain_error) << bad.size();
        EXPECT_THROW(math::weighted_index t(b), std::domain_error) << bad.size();
    }
}

// Go's rand.Zipf from the same stream: the same values
TEST(Math_RandomDistributions, ZipfAgainstGo) {
    for (const auto& c : random_dist_vectors::zipf) {
        math::random r(c.seed);
        math::zipf z(c.s, c.v, c.imax);
        EXPECT_EQ(z.s(), c.s);
        EXPECT_EQ(z.v(), c.v);
        EXPECT_EQ(z.imax(), c.imax);
        for (size_t i = 0; i < 64; ++i) {
            EXPECT_EQ(r.next_zipf(z), c.values[i]) << c.seed << " " << i;
        }
    }
}

TEST(Math_RandomDistributions, ZipfProbabilities) {
    struct Case {
        double s, v;
        uint64_t imax;
    };
    for (Case c : {Case{1.1, 1, 50}, Case{2, 1, 100}, Case{1.5, 3, 30}, Case{3, 1, 0}}) {
        math::random r(uint64_t(c.s * 10 + c.v));
        math::zipf z(c.s, c.v, c.imax);
        const int draws = 300000;
        std::vector<double> counts(c.imax + 1, 0), probs(c.imax + 1);
        double norm = 0;
        for (uint64_t k = 0; k <= c.imax; ++k) {
            norm += std::pow(c.v + double(k), -c.s);
        }
        for (uint64_t k = 0; k <= c.imax; ++k) {
            probs[k] = std::pow(c.v + double(k), -c.s) / norm;
        }
        for (int i = 0; i < draws; ++i) {
            const uint64_t k = r.next_zipf(z);
            ASSERT_LE(k, c.imax);
            counts[k] += 1;
        }
        if (c.imax == 0) {
            EXPECT_EQ(counts[0], draws);
            continue;
        }
        expect_fits(counts, probs, draws, "zipf " + std::to_string(c.s));
    }
    EXPECT_THROW(math::zipf(1, 1, 10), std::domain_error);
    EXPECT_THROW(math::zipf(2, 0.5, 10), std::domain_error);
    EXPECT_THROW(math::zipf(std::nan(""), 1, 10), std::domain_error);
    EXPECT_THROW(math::zipf(2, INFINITY, 10), std::domain_error);
}

// The share of draws double arithmetic may move off their rank, the bound
// documented on the zipf page ("How it works"), written out here from the
// page: u (8/(s-1) + 6 ln(v + imax + 1) + 6) S / W with S the sum of
// (v + k)^(1-s) bounded by v^(1-s) plus its integral over [0, imax] and W
// = h(0) plus the integral of h over [1/2, imax + 1/2], both over v^-s
namespace {
    double zipf_page_bound(double s, double v, double imax) {
        auto ratio = [](double z) { return z == 0 ? 1 : std::expm1(z) / z; };
        const double l0 = std::log1p(imax / v);
        const double a = v + 0.5;
        const double l1 = std::log1p(imax / a);
        const double sum = v + v * v * l0 * ratio((2 - s) * l0);
        const double area = 1 + a * std::exp(-s * std::log1p(0.5 / v)) * l1 * ratio((1 - s) * l1);
        return 0x1p-53 * (8 / (s - 1) + 6 * std::log(v + imax + 1) + 6) * (sum / area);
    }

    // The uniform draws n variates took: the place of the next word in the
    // plain stream of the same seed
    size_t zipf_draws(uint64_t seed, const math::zipf& z, int n) {
        math::random r(seed), plain(seed);
        std::vector<uint64_t> stream(size_t(n) * 4);
        for (auto& w : stream) {
            w = plain.next_uint64();
        }
        for (int i = 0; i < n; ++i) {
            (void)r.next_zipf(z);
        }
        const uint64_t next = r.next_uint64();
        size_t used = 0;
        while (used < stream.size() && stream[used] != next) {
            ++used;
        }
        return used;
    }
}

// Zipf at the edges of its parameters: the domain's limits on both sides,
// the precision limit (invalid_argument at it and past it, the right
// distribution just inside it) along v and along imax, the smallest
// ranges and ranges up to 2^64
TEST(Math_RandomDistributions, ZipfBoundaries) {
    EXPECT_THROW(math::zipf(std::nextafter(1.0, 0.0), 1, 10), std::domain_error);
    EXPECT_THROW(math::zipf(-2, 1, 10), std::domain_error);
    EXPECT_THROW(math::zipf(INFINITY, 1, 10), std::domain_error);
    EXPECT_THROW(math::zipf(2, std::nextafter(1.0, 0.0), 10), std::domain_error);
    EXPECT_THROW(math::zipf(2, std::nan(""), 10), std::domain_error);
    EXPECT_THROW(math::zipf(2, -INFINITY, 10), std::domain_error);
    EXPECT_NO_THROW(math::zipf(2, 1, 0));
    EXPECT_NO_THROW(math::zipf(1000, 1, 1000));   // the weights past 0 underflow: still exact
    EXPECT_NO_THROW(math::zipf(2, 1, UINT64_MAX));

    // past double precision whatever imax: s one ulp over 1, v = 1e15 or
    // 1e300 with s near 1, imax = 2^62 with s = 1.1
    EXPECT_THROW(math::zipf(std::nextafter(1.0, 2.0), 1, 0), std::invalid_argument);
    EXPECT_THROW(math::zipf(std::nextafter(1.0, 2.0), 1, 1000), std::invalid_argument);
    EXPECT_THROW(math::zipf(1.0001, 1e15, 10), std::invalid_argument);
    EXPECT_THROW(math::zipf(1.5, 1e300, 5), std::invalid_argument);
    EXPECT_THROW(math::zipf(1.1, 1, uint64_t(1) << 62), std::invalid_argument);

    const double limit = 0x1p-20;
    // along v (s = 1.0001, imax = 10): the bound rises with v; the first v
    // at the limit and the last one inside it, by bisection
    {
        double in = 1, out = 1e15;
        ASSERT_LT(zipf_page_bound(1.0001, in, 10), limit);
        ASSERT_GE(zipf_page_bound(1.0001, out, 10), limit);
        while (std::nextafter(in, out) != out) {
            const double mid = in + (out - in) / 2;
            (zipf_page_bound(1.0001, mid, 10) < limit ? in : out) = mid;
        }
        EXPECT_THROW(math::zipf(1.0001, out, 10), std::invalid_argument) << out;
        EXPECT_THROW(math::zipf(1.0001, out * 2, 10), std::invalid_argument);
        math::zipf z(1.0001, in, 10);
        // the distribution just inside: nearly flat, every rank right
        std::vector<double> counts(11, 0), probs(11);
        double norm = 0;
        for (int k = 0; k <= 10; ++k) {
            probs[size_t(k)] = std::pow(1 + k / in, -1.0001);
            norm += probs[size_t(k)];
        }
        for (auto& p : probs) {
            p /= norm;
        }
        math::random r(21);
        const int draws = 400000;
        for (int i = 0; i < draws; ++i) {
            const uint64_t k = r.next_zipf(z);
            ASSERT_LE(k, 10u);
            counts[k] += 1;
        }
        expect_fits(counts, probs, draws, "zipf at the limit along v");
        EXPECT_LE(zipf_draws(5, z, 2000), size_t(2200));   // about one uniform variate a draw
    }
    // along imax (s = 1.01, v = 1): the first imax at the limit and the
    // last one inside it
    {
        uint64_t in = 1, out = uint64_t(1) << 40;
        ASSERT_LT(zipf_page_bound(1.01, 1, double(in)), limit);
        ASSERT_GE(zipf_page_bound(1.01, 1, double(out)), limit);
        while (out - in > 1) {
            const uint64_t mid = in + (out - in) / 2;
            (zipf_page_bound(1.01, 1, double(mid)) < limit ? in : out) = mid;
        }
        EXPECT_THROW(math::zipf(1.01, 1, out), std::invalid_argument) << out;
        EXPECT_THROW(math::zipf(1.01, 1, out * 2), std::invalid_argument);
        math::zipf z(1.01, 1, in);
        EXPECT_EQ(z.imax(), in);
        math::random r(22);
        int zeros = 0;
        const int draws = 200000;
        for (int i = 0; i < draws; ++i) {
            const uint64_t k = r.next_zipf(z);
            ASSERT_LE(k, in);
            zeros += k == 0;
        }
        // P(0) = 1 / sum (1 + k)^-1.01 over 0 … imax: the sum by the
        // Euler-Maclaurin form, its terms past k = 10^6 as an integral
        double sum = 0;
        for (int k = 0; k < 1000000; ++k) {
            sum += std::pow(1.0 + k, -1.01);
        }
        const double a = 1e6, b = double(in);
        sum += (std::pow(a + 0.5, -0.01) - std::pow(b + 1.5, -0.01)) / 0.01;
        const double p0 = 1 / sum;
        EXPECT_NEAR(zeros / double(draws), p0, 5 * std::sqrt(p0 * (1 - p0) / draws)) << p0;
        EXPECT_LE(zipf_draws(6, z, 2000), size_t(2200));
    }
    // the smallest ranges and 2^64: one draw a variate for imax = 0, every
    // variate in range
    for (auto [s, v, imax] : {std::tuple{2.0, 1.0, uint64_t(0)}, std::tuple{2.0, 1.0, uint64_t(1)}, std::tuple{2.0, 1.0, UINT64_MAX},
                              std::tuple{1000.0, 1.0, uint64_t(1000)}}) {
        math::zipf z(s, v, imax);
        math::random r(9);
        for (int i = 0; i < 2000; ++i) {
            EXPECT_LE(r.next_zipf(z), imax);
        }
        if (imax == 0) {
            EXPECT_EQ(zipf_draws(9, z, 2000), size_t(2000));
        }
    }
    // two values: 0 four times as likely as 1 (v = 1, s = 2: 1 against 1/4)
    math::random r(3);
    math::zipf two(2, 1, 1);
    int ones = 0;
    for (int i = 0; i < 100000; ++i) {
        ones += int(r.next_zipf(two));
    }
    EXPECT_NEAR(ones / 100000.0, 0.2, 0.01);
}

TEST(Math_RandomDistributions, Sample) {
    math::random r(4);
    // distinct, in range, of size k; both paths
    for (size_t n : {size_t(1), size_t(10), size_t(64), size_t(65), size_t(1000), size_t(1) << 40}) {
        for (size_t k : {size_t(0), size_t(1), size_t(5), size_t(40), size_t(64)}) {
            if (k > n) {
                EXPECT_THROW((void)r.sample(n, k), std::domain_error);
                continue;
            }
            auto s = r.sample(n, k);
            ASSERT_EQ(s.size(), k);
            std::set<size_t> d(s.begin(), s.end());
            EXPECT_EQ(d.size(), k) << n << " " << k;
            for (size_t v : s) {
                EXPECT_LT(v, n);
            }
        }
    }
    auto all = r.sample(10, 10);
    std::set<size_t> every(all.begin(), all.end());
    EXPECT_EQ(every.size(), 10u);
    // every ordered pair of 2 of 5 as likely (the permutation's path), and
    // every element of 3 of 1000 as likely (Floyd's path)
    std::map<std::pair<size_t, size_t>, double> pairs;
    const int draws = 200000;
    for (int i = 0; i < draws; ++i) {
        auto s = r.sample(5, 2);
        pairs[{s[0], s[1]}] += 1;
    }
    std::vector<double> counts, probs;
    for (auto& [k, v] : pairs) {
        counts.push_back(v);
        probs.push_back(1.0 / 20);
    }
    EXPECT_EQ(pairs.size(), 20u);
    expect_fits(counts, probs, draws, "sample 2 of 5");
    std::vector<double> elem(1000, 0), firsts(1000, 0);
    for (int i = 0; i < 100000; ++i) {
        auto s = r.sample(1000, 3);
        for (size_t v : s) {
            elem[v] += 1;
        }
        firsts[s[0]] += 1;
    }
    expect_fits(elem, std::vector<double>(1000, 1.0 / 1000), 300000, "sample 3 of 1000, elements");
    expect_fits(firsts, std::vector<double>(1000, 1.0 / 1000), 100000, "sample 3 of 1000, the first");
    // of a range: copies of its elements
    sgcl::vector<sgcl::string> hosts = {"a", "b", "c", "d"};
    auto two = r.sample(hosts, 2);
    ASSERT_EQ(two.size(), 2u);
    EXPECT_NE(two[0], two[1]);
    EXPECT_THROW((void)r.sample(hosts, 5), std::domain_error);
    std::vector<int> v = {1, 2, 3};
    auto three = r.sample(v, 3);
    EXPECT_EQ(std::set<int>(three.begin(), three.end()).size(), 3u);
}

// A seed gives the same draws, of every distribution
TEST(Math_RandomDistributions, Repeatable) {
    math::random a(99), b(99);
    sgcl::vector<double> w = {1, 2, 3};
    math::weighted_index t(w);
    math::zipf z(1.3, 1, 100);
    for (int i = 0; i < 1000; ++i) {
        EXPECT_EQ(a.next_poisson(4), b.next_poisson(4));
        EXPECT_EQ(a.next_poisson(40), b.next_poisson(40));
        EXPECT_EQ(a.next_binomial(20, 0.3), b.next_binomial(20, 0.3));
        EXPECT_EQ(a.next_binomial(2000, 0.3), b.next_binomial(2000, 0.3));
        EXPECT_EQ(a.next_weighted(w), b.next_weighted(w));
        EXPECT_EQ(a.next_weighted(t), b.next_weighted(t));
        EXPECT_EQ(a.next_zipf(z), b.next_zipf(z));
        EXPECT_EQ(a.sample(100, 3), b.sample(100, 3));
    }
}
