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
#include <sgcl/core/family.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/family.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

// Statistics: accumulators that take numbers one at a time and are merged
// (one to a thread, then combined), and the statistics of a whole sequence.
// summary — count, mean, variance, skewness, kurtosis, min, max (Welford's
// update and Terriberry's for the third and fourth moments, Chan's formulas
// for a merge); paired_summary — covariance, correlation and the
// least-squares line of pairs; t_digest — streaming quantiles (Dunning's
// merging t-digest); histogram — counts over fixed buckets (Prometheus's).
// mean, median, quantile and mode of a sequence as Python's statistics module
// gives them.
//
// An accumulator's statistic that is undefined for what it holds — the mean
// of nothing, the variance of one value — is NaN, since a dashboard asks
// before the first value comes; the functions of a whole sequence refuse an
// empty one (domain_error), as Python's do. An accumulator is a value (a
// copy is a snapshot) and not for sharing between threads.
namespace sgcl::inline v1::math {
    namespace detail {
        constexpr double StatsNaN = std::numeric_limits<double>::quiet_NaN();

        // A sum with Neumaier's compensation: the lost low bits of each step
        // kept apart and added at the end
        struct CompensatedSum {
            double sum = 0;
            double carry = 0;

            SGCL_INLINE_HOT void add(double x) noexcept {
                double t = sum + x;
                if (std::fabs(sum) >= std::fabs(x)) {
                    carry += (sum - t) + x;
                } else {
                    carry += (x - t) + sum;
                }
                sum = t;
            }

            SGCL_INLINE_HOT double value() const noexcept {
                return sum + carry;
            }
        };
    }

    // The moments of numbers added one at a time: count, sum, mean, variance,
    // skewness, kurtosis, min and max, in a few doubles. The moments are kept
    // of the values less the first one, so that values far from zero and near
    // each other (a timestamp, 1e9 and a fraction) lose none of their spread
    class summary {
    public:
        using families = sgcl::families<family::accumulator>;

        summary() noexcept = default;

        // Every value of the sequence added
        SGCL_API explicit summary(span<const double> values) noexcept;

        // One value more: the moments updated by Welford's and Terriberry's
        // formulas, with no sum of squares to lose its digits. Inline: a call
        // per value keeps the moments in memory between the values, and the
        // chain of the mean waits on a store and a load each time (bench_math
        // ssummary 1000000: 11.3 ns a value out of line, 5.5 inline)
        SGCL_INLINE_HOT void add(double x) noexcept {
            // the moments of x less the first value: values far from zero and
            // near each other (1e9 + a fraction) keep their digits
            if (!_n) {
                _shift = std::isfinite(x) ? x : 0;
            }
            double n1 = double(_n);
            ++_n;
            double n = double(_n);
            double delta = (x - _shift) - _mean;
            double delta_n = delta / n;
            double delta_n2 = delta_n * delta_n;
            double term = delta * delta_n * n1;
            _mean += delta_n;
            _m4 += term * delta_n2 * (n * n - 3 * n + 3) + 6 * delta_n2 * _m2 - 4 * delta_n * _m3;
            _m3 += term * delta_n * (n - 2) - 3 * delta_n * _m2;
            _m2 += term;
            _sum.add(x);
            _min = x < _min ? x : _min;
            _max = x > _max ? x : _max;
        }

        // The values of another added, as if one at a time (Chan's, Pébay's
        // formulas for the moments of a union)
        SGCL_API void merge(const summary& other) noexcept;

        SGCL_INLINE_HOT uint64_t count() const noexcept {
            return _n;
        }

        // The sum, compensated (Neumaier)
        SGCL_INLINE_HOT double sum() const noexcept {
            return _sum.value();
        }

        // NaN when empty
        SGCL_INLINE_HOT double mean() const noexcept {
            return _n ? _shift + _mean : detail::StatsNaN;
        }

        // The sample's variance, over n - 1; NaN below two values
        SGCL_INLINE_HOT double variance() const noexcept {
            return _n > 1 ? _m2 / double(_n - 1) : detail::StatsNaN;
        }

        // The population's, over n; NaN when empty
        SGCL_INLINE_HOT double population_variance() const noexcept {
            return _n ? _m2 / double(_n) : detail::StatsNaN;
        }

        SGCL_INLINE_HOT double stddev() const noexcept {
            return std::sqrt(variance());
        }

        SGCL_INLINE_HOT double population_stddev() const noexcept {
            return std::sqrt(population_variance());
        }

        // g1 = m3 / m2^(3/2) of the central moments (the population's,
        // scipy's default); NaN when empty or constant
        SGCL_API double skewness() const noexcept;

        // The excess kurtosis g2 = m4 / m2² - 3 (the population's, scipy's
        // default: 0 for a normal distribution); NaN when empty or constant
        SGCL_API double kurtosis() const noexcept;

        // +∞ and -∞ when empty; a NaN added is never the least or the most
        SGCL_INLINE_HOT double min() const noexcept {
            return _min;
        }

        SGCL_INLINE_HOT double max() const noexcept {
            return _max;
        }

    private:
        uint64_t _n = 0;
        double _shift = 0;   // the first value: the moments are of x - _shift
        double _mean = 0;
        double _m2 = 0;
        double _m3 = 0;
        double _m4 = 0;
        detail::CompensatedSum _sum;
        double _min = std::numeric_limits<double>::infinity();
        double _max = -std::numeric_limits<double>::infinity();
    };

    // The joint moments of pairs added one at a time: the means, the
    // covariance, Pearson's correlation, the least-squares line
    class paired_summary {
    public:
        using families = sgcl::families<family::accumulator>;

        paired_summary() noexcept = default;

        SGCL_API void add(double x, double y) noexcept;

        SGCL_API void merge(const paired_summary& other) noexcept;

        SGCL_INLINE_HOT uint64_t count() const noexcept {
            return _n;
        }

        SGCL_INLINE_HOT double mean_x() const noexcept {
            return _n ? _shift_x + _mean_x : detail::StatsNaN;
        }

        SGCL_INLINE_HOT double mean_y() const noexcept {
            return _n ? _shift_y + _mean_y : detail::StatsNaN;
        }

        // The sample's covariance, over n - 1; NaN below two pairs
        SGCL_INLINE_HOT double covariance() const noexcept {
            return _n > 1 ? _cxy / double(_n - 1) : detail::StatsNaN;
        }

        SGCL_INLINE_HOT double population_covariance() const noexcept {
            return _n ? _cxy / double(_n) : detail::StatsNaN;
        }

        // Pearson's correlation, in [-1, 1]; NaN when either is constant
        SGCL_API double correlation() const noexcept;

        // The least-squares line y = slope·x + intercept (Python's
        // linear_regression); NaN when x is constant
        SGCL_INLINE_HOT double slope() const noexcept {
            return _n > 1 && _m2x != 0 ? _cxy / _m2x : detail::StatsNaN;
        }

        SGCL_INLINE_HOT double intercept() const noexcept {
            return mean_y() - slope() * mean_x();
        }

    private:
        uint64_t _n = 0;
        double _shift_x = 0;   // the first pair: the moments are of the pairs less it
        double _shift_y = 0;
        double _mean_x = 0;
        double _mean_y = 0;
        double _m2x = 0;
        double _m2y = 0;
        double _cxy = 0;
    };

    // Streaming quantiles by Dunning's merging t-digest (add, merge and cdf
    // noexcept: their only failure is a managed allocation refused, which
    // ends the program): the values kept as
    // centroids (a mean and a weight) sorted by mean, small at the tails and
    // larger in the middle as the scale function k(q) = δ/2π · asin(2q - 1)
    // allows — a centroid spans at most one unit of k — so that the error of
    // a quantile is about 1/δ of the rank in the middle and far less at the
    // ends; new values gather in a buffer and are merged in one pass when it
    // fills or a question is asked. About 2δ centroids; two digests merge.
    // The least and the largest value are kept exactly.
    class t_digest {
    public:
        using families = sgcl::families<family::accumulator>;

        // compression δ, 10 to 10000: 100 gives about 1% of rank error in the
        // middle; outside the range is invalid_argument
        SGCL_API explicit t_digest(double compression = 100);

        // One value more; NaN is ignored (it has no place in an order), an
        // infinity counted apart (it has a place at an end, but no centroid
        // can take its mean)
        SGCL_API void add(double x) noexcept;

        // The values of another added (its centroids, rounded to this one's
        // compression by the merge)
        SGCL_API void merge(const t_digest& other) noexcept;

        SGCL_INLINE_HOT uint64_t count() const noexcept {
            return _count;
        }

        // The least and the largest value (an infinity when one was added);
        // +∞ and -∞ when empty
        SGCL_INLINE_HOT double min() const noexcept {
            return _negative_infinities ? -std::numeric_limits<double>::infinity()
                                        : _finite() ? _min : _positive_infinities ? std::numeric_limits<double>::infinity()
                                                                                  : _min;
        }

        SGCL_INLINE_HOT double max() const noexcept {
            return _positive_infinities ? std::numeric_limits<double>::infinity()
                                        : _finite() ? _max : _negative_infinities ? -std::numeric_limits<double>::infinity()
                                                                                  : _max;
        }

        // The value with the fraction q of the values below it, q in [0, 1]
        // (domain_error outside): linear between the centres of the centroids,
        // the least and the largest value at the ends; NaN when empty
        SGCL_API double quantile(double q) const;

        // The fraction of the values below x, the inverse of quantile: 0
        // below the least value, 1 from the largest on (an infinity added
        // counts below or above every number); NaN when empty
        SGCL_API double cdf(double x) const noexcept;

        // The compression it was made with
        SGCL_INLINE_HOT double compression() const noexcept {
            return _compression;
        }

    private:
        struct Centroid {
            double mean;
            double weight;
        };

        // value at t on the line through (p0, v0) and (p1, v1): std::lerp,
        // monotonic and with no difference of the values to overflow
        SGCL_API static double _between(double p0, double v0, double p1, double v1, double t) noexcept;

        // its inverse: for values near either end of the doubles their halves
        // subtracted, so that the difference does not overflow
        SGCL_API static double _position(double p0, double v0, double p1, double v1, double x) noexcept;

        double _k(double q) const noexcept {
            return _compression / (2 * 3.14159265358979323846) * std::asin(2 * q - 1);
        }

        SGCL_API double _q_of(double k) const noexcept;

        // The buffer and the centroids sorted together and merged in one pass:
        // a centroid grows while it stays within one unit of k of where it began
        SGCL_API void _compress() const noexcept;

        // the values that are neither NaN nor infinite
        SGCL_INLINE_HOT uint64_t _finite() const noexcept {
            return _count - _negative_infinities - _positive_infinities;
        }

        double _compression;
        size_t _buffer_capacity;
        uint64_t _count = 0;
        uint64_t _negative_infinities = 0;
        uint64_t _positive_infinities = 0;
        double _min = std::numeric_limits<double>::infinity();
        double _max = -std::numeric_limits<double>::infinity();
        mutable vector<Centroid> _centroids;
        mutable vector<Centroid> _buffer;
    };

    // Counts over fixed buckets, Prometheus's histogram: bucket i counts the
    // values above upper_bound(i - 1) and up to and including upper_bound(i),
    // the last one everything above the last bound (+∞); the count and the
    // sum of every value besides
    class histogram {
    public:
        using families = sgcl::families<family::accumulator>;

        // The upper bounds of the buckets, ascending and finite (else
        // invalid_argument); a bucket of +∞ follows them. No bounds: one
        // bucket of everything
        SGCL_API explicit histogram(span<const double> upper_bounds);

        // count buckets start, start + width, … (Prometheus's LinearBuckets);
        // width above zero and count at least one, else invalid_argument
        SGCL_API static histogram linear(double start, double width, size_t count);

        // count buckets start, start·factor, start·factor², … (Prometheus's
        // ExponentialBuckets, each the one before times the factor); start
        // above zero, factor above one, count at least one
        SGCL_API static histogram exponential(double start, double factor, size_t count);

        // One value into its bucket, the first whose bound is not below it;
        // NaN is ignored
        SGCL_API void add(double x) noexcept;

        // The counts of another of the same bounds added (invalid_argument
        // for other bounds)
        SGCL_API void merge(const histogram& other);

        // The buckets, the bounds and the one of +∞
        SGCL_INLINE_HOT size_t bucket_count() const noexcept {
            return _counts.size();
        }

        // The bound of a bucket, +∞ for the last; out_of_range past it
        SGCL_API double upper_bound(size_t bucket) const;

        // The values in a bucket, not counting the ones below (Prometheus's
        // counts are cumulative: the sum of these up to the bucket)
        SGCL_API uint64_t count(size_t bucket) const;

        // Every value counted
        SGCL_INLINE_HOT uint64_t count() const noexcept {
            return _count;
        }

        // Their sum, compensated
        SGCL_INLINE_HOT double sum() const noexcept {
            return _sum.value();
        }

        // Prometheus's histogram_quantile: the bucket the rank q·count falls
        // in, and linear within it from the bound below (0 for the first
        // bucket of a positive bound) to its own; the largest finite bound
        // for the bucket of +∞; NaN when empty. q outside [0, 1] is
        // domain_error
        SGCL_API double quantile(double q) const;

    private:
        SGCL_API void _check(size_t bucket) const;

        vector<double> _bounds;
        vector<uint64_t> _counts;
        uint64_t _count = 0;
        detail::CompensatedSum _sum;
    };

    namespace detail {
        SGCL_API void stats_check(span<const double> values, const char* what);

        // The values copied for ordering, refusing NaN (one pass)
        SGCL_API std::vector<double> stats_copy(span<const double> values, const char* what);
    }

    // The arithmetic mean, from a compensated sum (Neumaier): within a unit
    // or two of the last place of the exact mean, as Python's fmean; no
    // values is domain_error
    SGCL_API double mean(span<const double> values);

    // The middle value, or the mean of the two in the middle of an even count
    // (Python's median); no values or a NaN among them is domain_error
    SGCL_API double median(span<const double> values);

    // The q-quantile, linear between the order statistics: with the values
    // sorted x_0 ≤ … ≤ x_(n-1), h = q·(n - 1), x_⌊h⌋ + (h - ⌊h⌋)·(x_⌊h⌋+1 -
    // x_⌊h⌋) — Python's quantiles(method='inclusive'), numpy's default, R's
    // type 7, Excel's PERCENTILE.INC. q outside [0, 1], no values or a NaN
    // among them is domain_error
    SGCL_API double quantile(span<const double> values, double q);

    // The most common value; of several equally common, the first in the
    // sequence (Python's mode); no values or a NaN among them is domain_error
    SGCL_API double mode(span<const double> values);
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::summary) == 80);
    static_assert(alignof(sgcl::math::summary) == 8);
    static_assert(sizeof(sgcl::math::paired_summary) == 64);
    static_assert(alignof(sgcl::math::paired_summary) == 8);
    static_assert(sizeof(sgcl::math::t_digest) == 104);
    static_assert(alignof(sgcl::math::t_digest) == 8);
    static_assert(sizeof(sgcl::math::histogram) == 72);
    static_assert(alignof(sgcl::math::histogram) == 8);
}
#endif
// ABI layout end
