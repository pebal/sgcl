//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The statistical tests (hypothesis.h) against scipy.stats on the same
// samples (stats_vectors.h, from tools/stats_oracle.py): the statistics
// within a few ulps of their sums, the p-values within the accuracy each
// method states (relative 1e-12 where both compute the same exact value,
// the documented approximation's error past n = 140 for the one-sample
// Kolmogorov–Smirnov test). Then the boundaries: empty and one-value
// samples, sizes that do not pair, NaN in the data, and the work and memory
// of the sorting tests growing as n log n and n.
#include <tests/types.h>
#include <sgcl/math/math.h>
#include <tests/math/stats_vectors.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>

#include <cmath>
#include <random>
#include <vector>

namespace {
    using namespace stats_vectors;

    math::alternative alt(Alt a) {
        return a == Alt::less ? math::alternative::less : a == Alt::greater ? math::alternative::greater : math::alternative::two_sided;
    }

    double rel(double got, double want) {
        if (got == want || (std::isnan(got) && std::isnan(want))) {
            return 0;
        }
        return std::fabs(got - want) / std::max(std::fabs(want), 1e-300);
    }

    span<const double> s(const std::vector<double>& v) {
        return span<const double>(v.data(), v.size());
    }
}

TEST(HypothesisTests, TTestsAgainstScipy) {
    for (const auto& t : t_one) {
        auto r = math::t_test(s(t.a), t.mu, alt(t.h));
        EXPECT_LE(rel(r.statistic, t.t), 1e-13) << t.a.size();
        EXPECT_LE(rel(r.p_value, t.p), 1e-12) << t.a.size() << " " << r.p_value << " " << t.p;
        EXPECT_EQ(r.df, t.df);
    }
    for (const auto& t : t_two) {
        auto r = math::t_test(s(t.a), s(t.b), t.equal, alt(t.h));
        EXPECT_LE(rel(r.statistic, t.t), 1e-13) << t.a.size() << " " << t.equal;
        EXPECT_LE(rel(r.p_value, t.p), 1e-12) << t.a.size() << " " << t.equal << " " << r.p_value << " " << t.p;
        EXPECT_LE(rel(r.df, t.df), 1e-13);
    }
    for (const auto& t : t_paired) {
        auto r = math::t_test_paired(s(t.a), s(t.b), alt(t.h));
        EXPECT_LE(rel(r.statistic, t.t), 1e-12);
        EXPECT_LE(rel(r.p_value, t.p), 1e-12) << r.p_value << " " << t.p;
        EXPECT_EQ(r.df, t.df);
    }
}

TEST(HypothesisTests, ChiSquaredAgainstScipy) {
    for (const auto& t : chi_fit) {
        auto r = math::chi_squared_test(s(t.observed), s(t.expected));
        EXPECT_LE(rel(r.statistic, t.stat), 1e-13);
        EXPECT_LE(rel(r.p_value, t.p), 1e-12) << r.p_value << " " << t.p;
        EXPECT_EQ(r.df, t.df);
    }
    for (const auto& t : chi_tables) {
        math::matrix m(t.rows, t.cols);
        for (size_t i = 0; i < t.cells.size(); ++i) {
            m.data()[i] = t.cells[i];
        }
        auto r = math::chi_squared_independence(m);
        EXPECT_LE(rel(r.statistic, t.stat), 1e-13);
        EXPECT_LE(rel(r.p_value, t.p), 1e-12) << r.p_value << " " << t.p;
        EXPECT_EQ(r.df, t.df);
    }
}

TEST(HypothesisTests, KolmogorovSmirnovAgainstScipy) {
    math::normal z;
    auto cdf = [&](double x) { return z.cdf(x); };
    for (const auto& t : ks_one) {
        auto r = math::ks_test(s(t.a), cdf);
        EXPECT_LE(rel(r.statistic, t.d), 1e-14) << t.a.size();
        // the exact distribution: both compute it, p relative 1e-7 (MTW's 1 - K below 1e-2 loses that much)
        EXPECT_LE(rel(r.p_value, t.p), 1e-7) << t.a.size() << " " << r.p_value << " " << t.p;
    }
    for (const auto& t : ks_one_large) {
        auto r = math::ks_test(s(t.a), cdf);
        EXPECT_LE(rel(r.statistic, t.d), 1e-14) << t.a.size();
        // Stephens' approximation of the exact p-value: within 2 % of it here (n ≥ 200, p of 1e-4 … 1)
        EXPECT_LE(rel(r.p_value, t.p), 0.02) << t.a.size() << " " << r.p_value << " " << t.p;
    }
    for (const auto& t : ks_two) {
        auto r = math::ks_test(s(t.a), s(t.b));
        EXPECT_LE(rel(r.statistic, t.d), 1e-14) << t.a.size() << " " << t.b.size();
        EXPECT_LE(rel(r.p_value, t.p), 1e-10) << t.a.size() << " " << t.b.size() << " " << r.p_value << " " << t.p;
    }
    for (const auto& t : ks_two_large) {
        auto r = math::ks_test(s(t.a), s(t.b));
        EXPECT_LE(rel(r.statistic, t.d), 1e-14);
        // scipy: its exact one-sample distribution at nm/(n+m); ours Stephens' form of it past 140
        EXPECT_LE(rel(r.p_value, t.p), 0.02) << r.p_value << " " << t.p;
    }
}

TEST(HypothesisTests, KsTwoSampleNaNAnywhereIsNaN) {
    // a NaN breaks the sort's order: one at the front or in the middle sorted
    // nowhere near the end and the merge never finished (review C1: a hang;
    // the per-test watchdog ends such a run). Every place, either sample
    std::vector<double> a(40), b(37);
    for (size_t i = 0; i < a.size(); ++i) {
        a[i] = std::sin(double(i));
    }
    for (size_t i = 0; i < b.size(); ++i) {
        b[i] = std::cos(double(i)) + 0.1;
    }
    for (size_t at : {size_t(0), size_t(1), size_t(18), size_t(36)}) {
        for (bool first : {true, false}) {
            std::vector<double> x = a, y = b;
            (first ? x : y)[at] = std::nan("");
            const auto r = math::ks_test(s(x), s(y));
            EXPECT_TRUE(std::isnan(r.statistic)) << at << " " << first;
            EXPECT_TRUE(std::isnan(r.p_value)) << at << " " << first;
        }
        std::vector<double> x = a;
        x[at] = std::nan("");
        EXPECT_TRUE(std::isnan(math::ks_test(s(x), [](double v) { return 0.5 + 0.5 * std::tanh(v); }).p_value)) << at;
    }
}

TEST(HypothesisTests, KsOneSampleTailsPast140) {
    // past n = 140 Stephens' form was taken for every D: ×41 at n = 141, D =
    // 0.51347 and ×3.5e6 at n = 500 (review M4). scipy.stats.kstwo.sf (its
    // exact distribution): from D = ½ the doubled Smirnov tail is exact,
    // below 1e-3 within a fraction about p of it
    struct Row {
        size_t n;
        double d, p, tolerance;
    };
    const Row rows[] = {{141, 0.51347, 4.895598948571725e-35, 1e-9},
                        {500, 0.51098, 1.2491815428132863e-121, 1e-9},
                        {5000, 0.09634, 7.633345966507872e-41, 1e-9},
                        {500, 0.09724, 0.00014435704055309171, 2e-4}};
    for (const Row& t : rows) {
        // n values whose D against the uniform cdf is t.d: the first one at t.d, the rest spread evenly above it
        std::vector<double> v(t.n);
        for (size_t i = 0; i < t.n; ++i) {
            v[i] = t.d + (1.0 - t.d) * double(i) / double(t.n);
        }
        const auto r = math::ks_test(s(v), [](double x) { return std::min(1.0, std::max(0.0, x)); });
        EXPECT_NEAR(r.statistic, t.d, 1e-12) << t.n;
        EXPECT_LE(rel(r.p_value, t.p), t.tolerance) << t.n << " " << t.d << " " << r.p_value << " " << t.p;
    }
}

TEST(HypothesisTests, TTestOfConstantSamples) {
    // scipy.stats.ttest_ind of constant samples (review L5: Welch's df was
    // 0/0, so p NaN where scipy gives 0 or 1 at df 1)
    const std::vector<double> ones{1, 1, 1}, twos{2, 2, 2}, threes{3, 3, 3};
    for (bool equal : {true, false}) {
        const auto r = math::t_test(s(ones), s(twos), equal);
        EXPECT_EQ(r.statistic, -HUGE_VAL) << equal;
        EXPECT_EQ(r.p_value, 0.0) << equal;
        EXPECT_EQ(r.df, equal ? 4.0 : 1.0);
        EXPECT_EQ(math::t_test(s(ones), s(twos), equal, math::alternative::less).p_value, 0.0) << equal;
        EXPECT_EQ(math::t_test(s(ones), s(twos), equal, math::alternative::greater).p_value, 1.0) << equal;
        // equal constants: t 0/0, p NaN, df as above (scipy: nan, nan, 4 or 1)
        const auto e = math::t_test(s(threes), s(threes), equal);
        EXPECT_TRUE(std::isnan(e.statistic) && std::isnan(e.p_value)) << equal;
        EXPECT_EQ(e.df, equal ? 4.0 : 1.0);
    }
    // one constant sample beside a varying one: scipy t -1.7320508075688774,
    // p 0.22540333075851665 at df 2 (Welch), 0.15830242337545788 at df 4
    const std::vector<double> ramp{1, 2, 3};
    const auto w = math::t_test(s(ones), s(ramp), false);
    EXPECT_NEAR(w.statistic, -1.7320508075688774, 1e-15);
    EXPECT_NEAR(w.p_value, 0.22540333075851665, 1e-14);
    EXPECT_EQ(w.df, 2.0);
    EXPECT_NEAR(math::t_test(s(ones), s(ramp), true).p_value, 0.15830242337545788, 1e-14);
}

TEST(HypothesisTests, MannWhitneyAgainstScipy) {
    for (const auto& t : mw_exact) {
        auto r = math::mann_whitney(s(t.a), s(t.b), alt(t.h));
        EXPECT_EQ(r.statistic, t.u);
        EXPECT_LE(rel(r.p_value, t.p), 1e-12) << t.a.size() << " " << r.p_value << " " << t.p;
    }
    for (const auto& t : mw_asymptotic) {
        auto r = math::mann_whitney(s(t.a), s(t.b), alt(t.h));
        EXPECT_EQ(r.statistic, t.u);
        EXPECT_LE(rel(r.p_value, t.p), 1e-12) << t.a.size() << " " << r.p_value << " " << t.p;
    }
}

TEST(HypothesisTests, Boundaries) {
    const std::vector<double> none, one{1.0}, two{1.0, 2.0};
    EXPECT_TRUE(std::isnan(math::t_test(s(none)).p_value));
    EXPECT_TRUE(std::isnan(math::t_test(s(one)).statistic));
    EXPECT_TRUE(std::isnan(math::t_test(s(one), s(two)).p_value));
    EXPECT_THROW(math::t_test_paired(s(one), s(two)), std::invalid_argument);
    EXPECT_THROW(math::chi_squared_test(s(two), s(one)), std::invalid_argument);
    EXPECT_TRUE(std::isnan(math::chi_squared_test(s(one)).p_value));
    EXPECT_TRUE(std::isnan(math::chi_squared_independence(math::matrix(1, 3)).p_value));
    EXPECT_TRUE(std::isnan(math::ks_test(s(none), [](double) { return 0.5; }).p_value));
    EXPECT_TRUE(std::isnan(math::ks_test(s(none), s(two)).p_value));
    EXPECT_TRUE(std::isnan(math::mann_whitney(s(two), s(none)).p_value));
    // a constant sample: t is 0/0 at its own mean, infinite elsewhere (scipy: nan and inf)
    const std::vector<double> flat{3, 3, 3};
    EXPECT_TRUE(std::isnan(math::t_test(s(flat), 3).statistic));
    EXPECT_EQ(math::t_test(s(flat), 2).p_value, 0.0);
    // NaN in a sample: NaN results
    const std::vector<double> bad{1, std::nan(""), 2};
    EXPECT_TRUE(std::isnan(math::t_test(s(bad)).p_value));
    EXPECT_TRUE(std::isnan(math::ks_test(s(bad), s(two)).p_value));
    EXPECT_TRUE(std::isnan(math::mann_whitney(s(bad), s(two)).p_value));
    EXPECT_TRUE(std::isnan(math::ks_test(s(bad), [](double x) { return x; }).p_value));
    // a cdf outside [0, 1] or a statistic of 1: p 0
    const std::vector<double> far{100, 101, 102};
    EXPECT_EQ(math::ks_test(s(far), [](double) { return 0.0; }).p_value, 0.0);
    // identical samples: D = 0, p = 1; all values tied, U's variance 0: NaN (scipy: 4.5, nan)
    EXPECT_EQ(math::ks_test(s(two), s(two)).p_value, 1.0);
    EXPECT_EQ(math::mann_whitney(s(flat), s(flat)).statistic, 4.5);
    EXPECT_TRUE(std::isnan(math::mann_whitney(s(flat), s(flat)).p_value));
}

TEST(HypothesisTests, SortingTestsCostNLogNAndLinearMemory) {
    // the work of n and 4n values: about 4.3 times for n log n, not 16
    auto gen = [](size_t n) {
        std::mt19937_64 g(n);
        std::normal_distribution<double> d;
        std::pair<std::vector<double>, std::vector<double>> v;
        for (size_t i = 0; i < n; ++i) {
            v.first.push_back(d(g));
            v.second.push_back(d(g) + 0.1);
        }
        return v;
    };
    // past the exact paths (n·m > 10^6, more than 30 values): the asymptotic ones, O(n log n)
    EXPECT_LINEAR(gen, [](const auto& v) { return math::ks_test(s(v.first), s(v.second)).p_value; }, linearity::Options{.n = 4000});
    EXPECT_LINEAR(gen, [](const auto& v) { return math::mann_whitney(s(v.first), s(v.second)).p_value; }, linearity::Options{.n = 4000});
}

TEST(HypothesisMemory, SortingTestsCostTheirCopies) {
    // the copies of the samples: 2·8 bytes a value for ks_test, 16 + 8 for
    // mann_whitney's pooled values, plus the allocator's rounding
    auto gen = [](size_t n) {
        std::vector<double> a(n), b(n);
        for (size_t i = 0; i < n; ++i) {
            a[i] = double(i % 97) * 0.5;
            b[i] = double(i % 89) * 0.5 + 0.25;
        }
        return std::make_pair(a, b);
    };
    EXPECT_MEMORY_LINEAR(gen, [](const auto& v) { return math::ks_test(s(v.first), s(v.second)).p_value; },
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 40, .allocated_per_unit = 48});
    EXPECT_MEMORY_LINEAR(gen, [](const auto& v) { return math::mann_whitney(s(v.first), s(v.second)).p_value; },
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 48, .allocated_per_unit = 64});
}
