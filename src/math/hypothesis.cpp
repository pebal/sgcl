//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tests of sgcl/math/hypothesis.h (DESIGN 627). The exact distribution
// of the one-sample Kolmogorov–Smirnov statistic by Marsaglia, Tsang and
// Wang ("Evaluating Kolmogorov's distribution", 2003: P(D < d) = n!/n^n ·
// (H^n)_kk of a matrix of 2k - 1 rows), the upper tail by Smirnov's
// one-sided sum (1944) doubled where it is below 1e-8 (there the two
// differ by less than its square); the two-sample one by counting the
// lattice paths that leave the band |i/n - j/m| < D (Hodges 1958), as
// probabilities, so that no count overflows and the small p-values keep
// their digits; the Mann–Whitney U distribution by the recurrence of the
// probability that the largest of n + m values belongs to either sample.
#include <src/math/special_detail.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/function.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/math/distributions.h>
#include <sgcl/math/hypothesis.h>
#include <sgcl/math/matrix.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sgcl::inline v1::math {
    namespace {
        using detail::SpecialNaN;

        test_result none(double df = SpecialNaN) noexcept {
            return {SpecialNaN, SpecialNaN, df};
        }

        // mean and the sample variance, a shifted two-pass sum
        struct Moments {
            double mean = 0, var = 0;
        };

        Moments moments(const double* x, size_t n) noexcept {
            double s = 0;
            for (size_t i = 0; i < n; ++i) {
                s += x[i];
            }
            const double m = s / double(n);
            double ss = 0, c = 0;
            for (size_t i = 0; i < n; ++i) {
                const double d = x[i] - m;
                ss += d * d;
                c += d;
            }
            // the second pass's correction of the mean's rounding (Chan, Golub, LeVeque)
            const double var = n > 1 ? (ss - c * c / double(n)) / double(n - 1) : SpecialNaN;
            return {m + c / double(n), var};
        }

        // the p-value of t with df degrees
        double t_p(double t, double df, alternative h) noexcept {
            if (std::isnan(t) || std::isnan(df)) {
                return SpecialNaN;
            }
            const student_t d(df);
            switch (h) {
                case alternative::less:
                    return d.cdf(t);
                case alternative::greater:
                    return d.sf(t);
                default:
                    return std::min(1.0, 2.0 * d.sf(std::fabs(t)));
            }
        }

        bool degrees_ok(double df) noexcept {
            return df > 0 && std::isfinite(df);
        }
    }

    test_result t_test(span<const double> a, double mu, alternative h) {
        const size_t n = a.size();
        if (n < 2) {
            return none(n ? double(n - 1) : SpecialNaN);
        }
        const Moments m = moments(a.data(), n);
        const double df = double(n - 1);
        const double t = (m.mean - mu) / std::sqrt(m.var / double(n));
        return {t, degrees_ok(df) ? t_p(t, df, h) : SpecialNaN, df};
    }

    test_result t_test(span<const double> a, span<const double> b, bool equal_variance, alternative h) {
        const size_t n1 = a.size(), n2 = b.size();
        if (n1 < 2 || n2 < 2) {
            return none();
        }
        const Moments x = moments(a.data(), n1), y = moments(b.data(), n2);
        double t, df;
        if (equal_variance) {
            df = double(n1 + n2 - 2);
            const double sp2 = (double(n1 - 1) * x.var + double(n2 - 1) * y.var) / df;
            t = (x.mean - y.mean) / std::sqrt(sp2 * (1.0 / double(n1) + 1.0 / double(n2)));
        } else {
            const double u = x.var / double(n1), v = y.var / double(n2);
            t = (x.mean - y.mean) / std::sqrt(u + v);
            // Welch–Satterthwaite; both samples constant (0/0): 1, as scipy
            // gives it (t is then ±∞ and p 0 or 1, or NaN for equal means)
            df = u + v > 0 ? (u + v) * (u + v) / (u * u / double(n1 - 1) + v * v / double(n2 - 1)) : 1.0;
        }
        return {t, degrees_ok(df) ? t_p(t, df, h) : SpecialNaN, df};
    }

    test_result t_test_paired(span<const double> a, span<const double> b, alternative h) {
        if (a.size() != b.size()) {
            throw invalid_argument("sgcl::math::t_test_paired: samples of different sizes");
        }
        std::vector<double> d(a.size());
        for (size_t i = 0; i < d.size(); ++i) {
            d[i] = a[i] - b[i];
        }
        return t_test(span<const double>(d.data(), d.size()), 0.0, h);
    }

    test_result chi_squared_test(span<const double> observed, span<const double> expected) {
        const size_t k = observed.size();
        if (!expected.empty() && expected.size() != k) {
            throw invalid_argument("sgcl::math::chi_squared_test: observed and expected counts of different sizes");
        }
        if (k < 2) {
            return none(k ? 0.0 : SpecialNaN);
        }
        double total = 0;
        for (size_t i = 0; i < k; ++i) {
            total += observed[i];
        }
        double stat = 0;
        for (size_t i = 0; i < k; ++i) {
            const double e = expected.empty() ? total / double(k) : expected[i];
            const double d = observed[i] - e;
            stat += d * d / e;
        }
        const double df = double(k - 1);
        return {stat, std::isnan(stat) ? SpecialNaN : chi_squared(df).sf(stat), df};
    }

    test_result chi_squared_independence(const mdslice<const double, 2>& table) {
        const size_t r = table.extent(0), c = table.extent(1);
        if (r < 2 || c < 2) {
            return none();
        }
        std::vector<double> rows(r, 0.0), cols(c, 0.0);
        double total = 0;
        for (size_t i = 0; i < r; ++i) {
            for (size_t j = 0; j < c; ++j) {
                const double o = table(i, j);
                rows[i] += o;
                cols[j] += o;
                total += o;
            }
        }
        double stat = 0;
        for (size_t i = 0; i < r; ++i) {
            for (size_t j = 0; j < c; ++j) {
                const double e = rows[i] * cols[j] / total;
                const double d = table(i, j) - e;
                stat += d * d / e;
            }
        }
        const double df = double(r - 1) * double(c - 1);
        return {stat, std::isnan(stat) ? SpecialNaN : chi_squared(df).sf(stat), df};
    }

    namespace {
        // P(D⁺_n ≥ d) by Smirnov's sum: d Σ_(j ≤ n(1-d)) C(n, j) (1 - d - j/n)^(n-j) (d + j/n)^(j-1)
        double smirnov_upper(size_t n, double d) noexcept {
            if (d <= 0) {
                return 1.0;
            }
            if (d >= 1) {
                return 0.0;
            }
            const double nd = double(n);
            const size_t last = size_t(std::floor(nd * (1.0 - d) + 1e-12));
            // ln C(n, j) carried from term to term (one logarithm a term)
            double lc = 0;
            double s = 0;
            for (size_t j = 0; j <= last && j <= n; ++j) {
                const double jd = double(j);
                const double v = d + jd / nd;   // 1 - u
                if (v >= 1) {
                    break;
                }
                s += std::exp(lc + (nd - jd) * std::log1p(-v) + (jd - 1.0) * std::log(v));
                lc += std::log((nd - jd) / (jd + 1.0));
            }
            return std::min(1.0, d * s);
        }

        // P(D_n < d) by Marsaglia, Tsang and Wang: n!/n^n (H^n)_(k-1, k-1)
        double kolmogorov_exact(size_t n, double d) noexcept {
            const double nd = double(n) * d;
            const size_t k = size_t(nd) + 1;
            const size_t m = 2 * k - 1;
            const double h = double(k) - nd;
            std::vector<double> fact(m + 2, 1.0);
            for (size_t i = 1; i < fact.size(); ++i) {
                fact[i] = fact[i - 1] * double(i);
            }
            math::matrix H(m, m);
            for (size_t i = 0; i < m; ++i) {
                for (size_t j = 0; j < m; ++j) {
                    if (i + 1 >= j) {
                        H(i, j) = 1.0 / fact[i + 1 - j];
                    }
                }
            }
            for (size_t i = 0; i < m; ++i) {
                H(i, 0) -= std::pow(h, double(i + 1)) / fact[i + 1];
                H(m - 1, i) -= std::pow(h, double(m - i)) / fact[m - i];
            }
            if (2 * h - 1 > 0) {
                H(m - 1, 0) += std::pow(2 * h - 1, double(m)) / fact[m];
            }
            // H^n by squaring, each product rescaled by a power of 2 kept apart
            math::matrix result = math::matrix::identity(m);
            int result_exp = 0;
            math::matrix base = H;
            int base_exp = 0;
            auto rescale = [&](math::matrix& x, int& e) {
                double big = 0;
                for (size_t i = 0; i < x.size(); ++i) {
                    big = std::max(big, std::fabs(x.data()[i]));
                }
                if (big > 0 && (big > 1e100 || big < 1e-100)) {
                    const int s = std::ilogb(big);
                    const double f = std::ldexp(1.0, -s);
                    x *= f;
                    e += s;
                }
            };
            for (size_t p = n; p > 0; p >>= 1) {
                if (p & 1) {
                    result = result * base;
                    result_exp += base_exp;
                    rescale(result, result_exp);
                }
                if (p > 1) {
                    base = base * base;
                    base_exp *= 2;
                    rescale(base, base_exp);
                }
            }
            // times n!/n^n, the binary exponent kept apart
            double s = result(k - 1, k - 1);
            int e = result_exp;
            for (size_t i = 1; i <= n; ++i) {
                s *= double(i) / double(n);
                if (s < 0x1p-500) {
                    s *= 0x1p500;
                    e -= 500;
                }
            }
            return std::ldexp(s, e);
        }

        // Kolmogorov's limit: P(√n D > λ) = 2 Σ (-1)^(k-1) e^(-2k²λ²); for
        // small λ its other series, 1 - √(2π)/λ Σ e^(-(2k-1)²π²/(8λ²))
        double kolmogorov_limit_sf(double lambda) noexcept {
            if (lambda <= 0) {
                return 1.0;
            }
            if (lambda < 1.0) {
                constexpr double Pi = 3.141592653589793;
                const double c = -Pi * Pi / (8 * lambda * lambda);
                double s = 0;
                for (int k = 1; k < 20; k += 2) {
                    s += std::exp(c * k * k);
                }
                return 1.0 - 2.5066282746310007 / lambda * s;   // √(2π)
            }
            double s = 0;
            for (int k = 1; k < 100; ++k) {
                const double t = std::exp(-2.0 * k * k * lambda * lambda);
                s += (k & 1) ? t : -t;
                if (t < 1e-300) {
                    break;
                }
            }
            return std::min(1.0, std::max(0.0, 2.0 * s));
        }

        double ks_one_sample_p(size_t n, double d) noexcept {
            if (std::isnan(d)) {
                return SpecialNaN;
            }
            if (d >= 1) {
                return 0.0;
            }
            if (d <= 0) {
                return 1.0;
            }
            if (n > 140) {
                // Stephens' modified limit (within 2.2 % of the exact
                // p-value from 1e-3 up); below 1e-3 the doubled Smirnov sum,
                // O(n) terms (exact from d = ½ on, below it high by the
                // chance of both one-sided tails, a fraction about p of p)
                const double rn = std::sqrt(double(n));
                const double limit = kolmogorov_limit_sf((rn + 0.12 + 0.11 / rn) * d);
                if (d < 0.5 && limit >= 1e-3) {
                    return limit;
                }
                const double tail = 2.0 * smirnov_upper(n, d);
                return d >= 0.5 || tail < 1e-3 ? std::min(1.0, tail) : limit;
            }
            const double tail = 2.0 * smirnov_upper(n, d);
            if (tail < 1e-8 || d >= 0.5) {
                return std::min(1.0, tail);   // exact from d = ½ on
            }
            return std::min(1.0, std::max(0.0, 1.0 - kolmogorov_exact(n, d)));
        }
    }

    test_result ks_test(span<const double> a, const function<double(double)>& cdf) {
        const size_t n = a.size();
        if (n == 0) {
            return none();
        }
        // NaN breaks the sort's order: refused in one pass first
        for (double v : a) {
            if (std::isnan(v)) {
                return none();
            }
        }
        std::vector<double> x(a.begin(), a.end());
        std::sort(x.begin(), x.end());
        double d = 0;
        for (size_t i = 0; i < n; ++i) {
            const double f = cdf(x[i]);
            if (std::isnan(f)) {
                return none();
            }
            d = std::max(d, std::max(double(i + 1) / double(n) - f, f - double(i) / double(n)));
        }
        return {d, ks_one_sample_p(n, d), 0.0};
    }

    namespace {
        // P(the path of a random arrangement leaves |i m - j n| < c), c the
        // statistic's numerator: the probability of having left by (i, j),
        // rows of j kept one at a time
        double ks_two_exact(size_t n, size_t m, uint64_t c) noexcept {
            std::vector<double> row(m + 1, 0.0);
            auto out = [&](size_t i, size_t j) {
                const int64_t v = int64_t(uint64_t(i) * m) - int64_t(uint64_t(j) * n);
                return uint64_t(v < 0 ? -v : v) >= c;
            };
            for (size_t j = 0; j <= m; ++j) {
                row[j] = out(0, j) ? 1.0 : (j > 0 ? row[j - 1] : 0.0);
            }
            for (size_t i = 1; i <= n; ++i) {
                row[0] = out(i, 0) ? 1.0 : row[0];
                for (size_t j = 1; j <= m; ++j) {
                    if (out(i, j)) {
                        row[j] = 1.0;
                    } else {
                        // from (i - 1, j) with probability i/(i + j), from (i, j - 1) with j/(i + j)
                        row[j] = (row[j] * double(i) + row[j - 1] * double(j)) / double(i + j);
                    }
                }
            }
            return row[m];
        }
    }

    test_result ks_test(span<const double> a, span<const double> b) {
        const size_t n = a.size(), m = b.size();
        if (n == 0 || m == 0) {
            return none();
        }
        // NaN anywhere breaks the sort's order (and the merge below would stall
        // on it): refused in one pass over both first
        for (double v : a) {
            if (std::isnan(v)) {
                return none();
            }
        }
        for (double v : b) {
            if (std::isnan(v)) {
                return none();
            }
        }
        std::vector<double> x(a.begin(), a.end()), y(b.begin(), b.end());
        std::sort(x.begin(), x.end());
        std::sort(y.begin(), y.end());
        // the largest |i m - j n| over the steps of the two empirical functions, tied values taken together
        size_t i = 0, j = 0;
        uint64_t c = 0;
        while (i < n || j < m) {
            const double v = j == m || (i < n && x[i] <= y[j]) ? x[i] : y[j];
            while (i < n && x[i] == v) {
                ++i;
            }
            while (j < m && y[j] == v) {
                ++j;
            }
            const int64_t diff = int64_t(uint64_t(i) * m) - int64_t(uint64_t(j) * n);
            c = std::max(c, uint64_t(diff < 0 ? -diff : diff));
        }
        const double d = double(c) / (double(n) * double(m));
        double p;
        if (double(n) * double(m) <= 1e6) {
            p = ks_two_exact(n, m, c);
        } else {
            // the one-sample distribution at nm/(n+m) values (scipy's asymptotic form)
            const double en = double(n) * double(m) / double(n + m);
            p = ks_one_sample_p(size_t(std::llround(en)), d);
        }
        return {d, std::min(1.0, p), 0.0};
    }

    namespace {
        // P(U ≤ u) of samples of n and m values without ties: p_(i,j)(u) =
        // i/(i+j) p_(i-1,j)(u - j) + j/(i+j) p_(i,j-1)(u)
        std::vector<double> u_distribution(size_t n, size_t m) {
            const size_t top = n * m;
            // prev[i][u] for j - 1, cur for j
            std::vector<double> prev((n + 1) * (top + 1), 0.0), cur((n + 1) * (top + 1), 0.0);
            for (size_t i = 0; i <= n; ++i) {
                prev[i * (top + 1)] = 1.0;   // j = 0: U = 0
            }
            for (size_t j = 1; j <= m; ++j) {
                std::fill(cur.begin(), cur.end(), 0.0);
                cur[0] = 1.0;   // i = 0: U = 0
                for (size_t i = 1; i <= n; ++i) {
                    const double wx = double(i) / double(i + j), wy = double(j) / double(i + j);
                    double* c = cur.data() + i * (top + 1);
                    const double* below = cur.data() + (i - 1) * (top + 1);
                    const double* left = prev.data() + i * (top + 1);
                    for (size_t u = 0; u <= i * j; ++u) {
                        c[u] = wy * left[u] + (u >= j ? wx * below[u - j] : 0.0);
                    }
                }
                std::swap(prev, cur);
            }
            std::vector<double> pmf(prev.begin() + ptrdiff_t(n * (top + 1)), prev.begin() + ptrdiff_t(n * (top + 1) + top + 1));
            return pmf;
        }
    }

    test_result mann_whitney(span<const double> a, span<const double> b, alternative h) {
        const size_t n1 = a.size(), n2 = b.size();
        if (n1 == 0 || n2 == 0) {
            return none();
        }
        // ranks of the pooled values, ties given their average
        struct Item {
            double v;
            bool first;
        };
        std::vector<Item> all;
        all.reserve(n1 + n2);
        for (double v : a) {
            all.push_back({v, true});
        }
        for (double v : b) {
            all.push_back({v, false});
        }
        for (const auto& it : all) {
            if (std::isnan(it.v)) {
                return none();
            }
        }
        std::sort(all.begin(), all.end(), [](const Item& x, const Item& y) { return x.v < y.v; });
        const size_t n = n1 + n2;
        double r1 = 0, ties = 0;
        bool tied = false;
        for (size_t i = 0; i < n;) {
            size_t j = i;
            while (j < n && all[j].v == all[i].v) {
                ++j;
            }
            const double rank = 0.5 * double(i + 1 + j);   // the average of ranks i + 1 … j
            const double t = double(j - i);
            if (t > 1) {
                tied = true;
                ties += t * t * t - t;
            }
            for (size_t k = i; k < j; ++k) {
                if (all[k].first) {
                    r1 += rank;
                }
            }
            i = j;
        }
        const double nm = double(n1) * double(n2);
        const double u1 = r1 - double(n1) * double(n1 + 1) / 2.0;
        const double u2 = nm - u1;
        double p;
        if (!tied && n1 <= 30 && n2 <= 30) {
            const std::vector<double> pmf = u_distribution(n1, n2);
            auto at_most = [&](double u) {
                double s = 0;
                for (size_t k = 0; k <= size_t(u) && k < pmf.size(); ++k) {
                    s += pmf[k];
                }
                return std::min(1.0, s);
            };
            // P(U ≥ u) = P(U ≤ nm - u) by symmetry
            switch (h) {
                case alternative::less:
                    p = at_most(u1);
                    break;
                case alternative::greater:
                    p = at_most(u2);
                    break;
                default:
                    p = std::min(1.0, 2.0 * at_most(std::min(u1, u2)));
            }
        } else {
            const double mu = nm / 2.0;
            const double sigma = std::sqrt(nm / 12.0 * ((double(n) + 1.0) - ties / (double(n) * (double(n) - 1.0))));
            auto upper = [&](double u) {
                // P(U ≥ u) with the continuity correction
                return detail::normal_sf((u - mu - 0.5) / sigma);
            };
            switch (h) {
                case alternative::less:
                    p = upper(u2);
                    break;
                case alternative::greater:
                    p = upper(u1);
                    break;
                default:
                    p = std::min(1.0, 2.0 * upper(std::max(u1, u2)));
            }
            if (sigma == 0) {
                p = SpecialNaN;
            }
        }
        return {u1, p, 0.0};
    }
}
