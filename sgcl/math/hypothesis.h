//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/function.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/math/matrix.h>   // IWYU pragma: export (API: the operators of a view of doubles, DESIGN 1015)

#include <cstdint>

// Statistical tests (DESIGN 627): Student's t tests (one sample, two
// samples — Welch's by default — and paired), Pearson's χ² test of fit and
// of independence, the Kolmogorov–Smirnov tests and the Mann–Whitney U
// test, as scipy.stats gives them.
//
// A sample too small for the test (fewer than two values for a t test, an
// empty sample, a table without two rows and two columns) gives NaN for
// the statistic and the p-value, as scipy does; samples that must pair up
// (t_test_paired) or counts that must match (chi_squared_test with
// expected counts) of different sizes are the program's mistake
// (std::invalid_argument). Each test reads its samples once or sorts a copy
// of them: the work is O(n) (t, χ²) or O(n log n) (Kolmogorov–Smirnov,
// Mann–Whitney), the memory O(n).
namespace sgcl::inline v1::math {
    // The hypothesis against the null: different (two-sided), the first
    // smaller (less) or larger (greater)
    enum class alternative : uint8_t {
        two_sided,
        less,
        greater
    };

    struct test_result {
        double statistic = 0;
        double p_value = 1;
        double df = 0;          // the degrees of freedom where the test has them, else 0
    };

    // One sample against the mean mu: t = (x̄ - mu) / (s / √n), n - 1 degrees
    SGCL_API test_result t_test(span<const double> a, double mu = 0, alternative h = alternative::two_sided);

    // Two samples: Welch's test (variances not assumed equal; the
    // Welch–Satterthwaite degrees; 1 when both samples are constant, as
    // scipy), or Student's with the variance pooled
    SGCL_API test_result t_test(span<const double> a, span<const double> b, bool equal_variance = false,
                                alternative h = alternative::two_sided);

    // The one-sample test of the differences a[i] - b[i]
    SGCL_API test_result t_test_paired(span<const double> a, span<const double> b, alternative h = alternative::two_sided);

    // Goodness of fit: Σ (o - e)² / e with k - 1 degrees; no expected
    // counts: each the observed total over k. The expected counts as given
    // (their total should be the observed one's)
    SGCL_API test_result chi_squared_test(span<const double> observed, span<const double> expected = {});

    // Independence of the rows and the columns of a contingency table:
    // the expected count of a cell its row's total times its column's over
    // the whole; (r - 1)(c - 1) degrees; no continuity correction (scipy's
    // correction=False)
    SGCL_API test_result chi_squared_independence(const mdslice<const double, 2>& table);

    // One sample against a distribution function: D = sup |F_n - F|, the
    // p-value of the exact distribution of D (Marsaglia, Tsang and Wang's
    // matrix form; below 1e-8 the doubled one-sided tail of Smirnov) for
    // n ≤ 140; past it Kolmogorov's limit at (√n + 0.12 + 0.11/√n) D
    // (Stephens: within 2.2 % of the exact p-value, measured over n = 141 …
    // 10^6) while that is at least 1e-3, below it the doubled Smirnov tail
    // (exact from D = ½, else high by a fraction about p; O(n) terms)
    SGCL_API test_result ks_test(span<const double> a, const function<double(double)>& cdf);

    // Two samples: D = sup |F_a - F_b|; the exact p-value (the lattice
    // paths that leave the band, Hodges) while n·m ≤ 10^6, past it the
    // one-sample p-value above at nm/(n+m) values (rounded); ties are
    // taken together in D, the p-value as of no ties (conservative)
    SGCL_API test_result ks_test(span<const double> a, span<const double> b);

    // U = the pairs (x of a, y of b) with x > y, ties counting ½ (the
    // statistic of a); the exact distribution of U when there are no ties
    // and neither sample has more than 30 values, the normal approximation
    // with the tie correction and a continuity correction of ½ otherwise
    SGCL_API test_result mann_whitney(span<const double> a, span<const double> b, alternative h = alternative::two_sided);
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::test_result) == 24);
    static_assert(alignof(sgcl::math::test_result) == 8);
    static_assert(offsetof(sgcl::math::test_result, statistic) == 0);
    static_assert(offsetof(sgcl::math::test_result, p_value) == 8);
    static_assert(offsetof(sgcl::math::test_result, df) == 16);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
