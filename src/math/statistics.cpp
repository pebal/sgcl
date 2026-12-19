//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/statistics.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>

#include <sgcl/math/statistics.h>
#include <unordered_map>
#include <numeric>
#include <sgcl/core/detail/keyed_hash.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace sgcl::inline v1::math {
    double summary::skewness() const noexcept {
        if (!_n || _m2 == 0) {
            return detail::StatsNaN;
        }
        return std::sqrt(double(_n)) * _m3 / std::pow(_m2, 1.5);
    }

    double summary::kurtosis() const noexcept {
        if (!_n || _m2 == 0) {
            return detail::StatsNaN;
        }
        return double(_n) * _m4 / (_m2 * _m2) - 3;
    }

    void paired_summary::add(double x, double y) noexcept {
        if (!_n) {
            _shift_x = std::isfinite(x) ? x : 0;
            _shift_y = std::isfinite(y) ? y : 0;
        }
        x -= _shift_x;
        y -= _shift_y;
        ++_n;
        double n = double(_n);
        double dx = x - _mean_x;
        _mean_x += dx / n;
        double dy = y - _mean_y;
        _mean_y += dy / n;
        _cxy += dx * (y - _mean_y);
        _m2x += dx * (x - _mean_x);
        _m2y += dy * (y - _mean_y);
    }

    double paired_summary::correlation() const noexcept {
        if (_n < 2 || _m2x == 0 || _m2y == 0) {
            return detail::StatsNaN;
        }
        return std::clamp(_cxy / std::sqrt(_m2x * _m2y), -1.0, 1.0);
    }

    t_digest::t_digest(double compression)
    : _compression(compression) {
        if (!(compression >= 10 && compression <= 10000)) {
            throw invalid_argument("sgcl::math::t_digest: a compression outside 10 to 10000");
        }
        _buffer_capacity = size_t(std::ceil(compression * 5));
        _buffer.reserve(_buffer_capacity);
    }

    void t_digest::add(double x) noexcept {
        if (std::isnan(x)) {
            return;
        }
        ++_count;
        if (std::isinf(x)) {
            ++(x < 0 ? _negative_infinities : _positive_infinities);
            return;
        }
        _buffer.push_back({x, 1});
        _min = x < _min ? x : _min;
        _max = x > _max ? x : _max;
        if (_buffer.size() >= _buffer_capacity) {
            _compress();
        }
    }

    double t_digest::quantile(double q) const {
        if (!(q >= 0 && q <= 1)) {
            throw domain_error("sgcl::math::t_digest::quantile: q outside [0, 1]");
        }
        if (!_count) {
            return detail::StatsNaN;
        }
        double t = q * double(_count);
        double negative = double(_negative_infinities);
        double finite = double(_finite());
        if (_negative_infinities && (t < negative || q == 0 || (!finite && t <= negative))) {
            return -std::numeric_limits<double>::infinity();
        }
        if (_positive_infinities && (t > negative + finite || q == 1 || !finite)) {
            return std::numeric_limits<double>::infinity();
        }
        _compress();
        const auto& c = _centroids;
        t = std::clamp(t - negative, 0.0, finite);
        if (c.size() == 1) {
            return _between(0, _min, finite, _max, t);
        }
        // the centres: (weight before + weight/2, mean); a centroid of one
        // value is that value exactly at its centre
        double before = 0;
        double last_position = 0;
        double last_value = _min;
        for (size_t i = 0; i < c.size(); ++i) {
            double position = before + c[i].weight / 2;
            if (t < position) {
                return _between(last_position, last_value, position, c[i].mean, t);
            }
            last_position = position;
            last_value = c[i].mean;
            before += c[i].weight;
        }
        return _between(last_position, last_value, finite, _max, t);
    }

    double t_digest::cdf(double x) const noexcept {
        if (!_count || std::isnan(x)) {
            return detail::StatsNaN;
        }
        double total = double(_count);
        double negative = double(_negative_infinities);   // below every number
        if (x == std::numeric_limits<double>::infinity()) {
            return 1;
        }
        if (x == -std::numeric_limits<double>::infinity()) {
            return 0;
        }
        if (!_finite() || x < _min) {
            return negative / total;
        }
        if (x >= _max) {
            return (negative + double(_finite())) / total;
        }
        _compress();
        const auto& c = _centroids;
        double finite = double(_finite());
        double before = 0;
        double last_position = 0;
        double last_value = _min;
        for (size_t i = 0; i < c.size(); ++i) {
            double position = before + c[i].weight / 2;
            if (x < c[i].mean) {
                return (negative + _position(last_position, last_value, position, c[i].mean, x)) / total;
            }
            last_position = position;
            last_value = c[i].mean;
            before += c[i].weight;
        }
        return (negative + _position(last_position, last_value, finite, _max, x)) / total;
    }

    double t_digest::_between(double p0, double v0, double p1, double v1, double t) noexcept {
        if (p1 <= p0) {
            return v1;
        }
        return std::lerp(v0, v1, std::clamp((t - p0) / (p1 - p0), 0.0, 1.0));
    }

    double t_digest::_position(double p0, double v0, double p1, double v1, double x) noexcept {
        if (v1 <= v0) {
            return p1;
        }
        bool huge = std::fabs(v0) > 1e300 || std::fabs(v1) > 1e300;
        double f = huge ? (x / 2 - v0 / 2) / (v1 / 2 - v0 / 2) : (x - v0) / (v1 - v0);
        if (!(f >= 0)) {
            f = 0;   // NaN: a span the halves made nothing of
        }
        return p0 + (p1 - p0) * std::min(f, 1.0);
    }

    double t_digest::_q_of(double k) const noexcept {
        double a = 2 * 3.14159265358979323846 * k / _compression;
        if (a >= 3.14159265358979323846 / 2) {
            return 1;
        }
        return (std::sin(a) + 1) / 2;
    }

    void t_digest::_compress() const noexcept {
        if (_buffer.empty()) {
            return;
        }
        for (const auto& c : _centroids) {
            _buffer.push_back(c);
        }
        std::sort(_buffer.begin(), _buffer.end(), [](const Centroid& a, const Centroid& b) {
            return a.mean < b.mean;
        });
        double total = 0;
        for (const auto& c : _buffer) {
            total += c.weight;
        }
        _centroids.clear();
        Centroid current = _buffer[0];
        double q0 = 0;
        double limit = _q_of(_k(q0) + 1);
        for (size_t i = 1; i < _buffer.size(); ++i) {
            const Centroid& next = _buffer[i];
            double q = q0 + (current.weight + next.weight) / total;
            if (q <= limit) {
                // the weighted mean as a sum of the two parts, which no
                // difference of means near the ends of the doubles overflows
                double weight = current.weight + next.weight;
                double mean = current.mean * (current.weight / weight) + next.mean * (next.weight / weight);
                current.mean = std::clamp(mean, current.mean, next.mean);   // sorted: current.mean <= next.mean
                current.weight = weight;
            } else {
                _centroids.push_back(current);
                q0 += current.weight / total;
                limit = _q_of(_k(q0) + 1);
                current = next;
            }
        }
        _centroids.push_back(current);
        _buffer.clear();
    }

    histogram::histogram(span<const double> upper_bounds)
    : _bounds(upper_bounds.begin(), upper_bounds.end())
    , _counts(upper_bounds.size() + 1, uint64_t(0)) {
        for (size_t i = 0; i < _bounds.size(); ++i) {
            if (!std::isfinite(_bounds[i]) || (i && !(_bounds[i] > _bounds[i - 1]))) {
                throw invalid_argument("sgcl::math::histogram: bounds not finite and ascending");
            }
        }
    }

    histogram histogram::linear(double start, double width, size_t count) {
        if (!(width > 0) || count < 1) {
            throw invalid_argument("sgcl::math::histogram::linear: a width not above zero or no buckets");
        }
        std::vector<double> bounds(count);
        for (size_t i = 0; i < count; ++i) {
            bounds[i] = start + double(i) * width;
        }
        return histogram(bounds);
    }

    histogram histogram::exponential(double start, double factor, size_t count) {
        if (!(start > 0) || !(factor > 1) || count < 1) {
            throw invalid_argument("sgcl::math::histogram::exponential: a start not above zero, a factor not above one or no buckets");
        }
        std::vector<double> bounds(count);
        double b = start;
        for (size_t i = 0; i < count; ++i) {
            bounds[i] = b;
            b *= factor;
        }
        return histogram(bounds);
    }

    void histogram::add(double x) noexcept {
        if (std::isnan(x)) {
            return;
        }
        size_t i = size_t(std::lower_bound(_bounds.begin(), _bounds.end(), x) - _bounds.begin());
        ++_counts[i];
        ++_count;
        _sum.add(x);
    }

    double histogram::quantile(double q) const {
        if (!(q >= 0 && q <= 1)) {
            throw domain_error("sgcl::math::histogram::quantile: q outside [0, 1]");
        }
        if (!_count) {
            return detail::StatsNaN;
        }
        double rank = q * double(_count);
        uint64_t cumulative = 0;
        size_t b = 0;
        for (; b < _counts.size(); ++b) {
            if (double(cumulative + _counts[b]) >= rank && _counts[b]) {
                break;
            }
            cumulative += _counts[b];
        }
        if (b >= _bounds.size()) {
            return _bounds.empty() ? std::numeric_limits<double>::infinity() : _bounds[_bounds.size() - 1];
        }
        if (b == 0 && _bounds[0] <= 0) {
            return _bounds[0];
        }
        double start = b ? _bounds[b - 1] : 0;
        double end = _bounds[b];
        return start + (end - start) * ((rank - double(cumulative)) / double(_counts[b]));
    }

    namespace detail {
        std::vector<double> stats_copy(span<const double> values, const char* what) {
            stats_check(values, what);
            std::vector<double> v(values.begin(), values.end());
            for (double x : v) {
                if (std::isnan(x)) {
                    throw domain_error(std::string("sgcl::math::") + what + ": a NaN has no place in an order");
                }
            }
            return v;
        }
    }

    double mean(span<const double> values) {
        detail::stats_check(values, "mean");
        detail::CompensatedSum s;
        for (double x : values) {
            s.add(x);
        }
        return s.value() / double(values.size());
    }

    double median(span<const double> values) {
        std::vector<double> v = detail::stats_copy(values, "median");
        size_t n = v.size();
        auto middle = v.begin() + ptrdiff_t(n / 2);
        std::nth_element(v.begin(), middle, v.end());
        double high = *middle;
        if (n % 2) {
            return high;
        }
        double low = *std::max_element(v.begin(), middle);
        if (std::isinf(low) || std::isinf(high)) {
            return (low + high) / 2;   // -∞ with a number is -∞; -∞ with +∞ is NaN, as Python's
        }
        return std::midpoint(low, high);   // (low + high) / 2, Python's, but never past the two
    }

    double quantile(span<const double> values, double q) {
        if (!(q >= 0 && q <= 1)) {
            throw domain_error("sgcl::math::quantile: q outside [0, 1]");
        }
        std::vector<double> v = detail::stats_copy(values, "quantile");
        double h = q * double(v.size() - 1);
        auto i = size_t(h);
        double f = h - double(i);
        std::nth_element(v.begin(), v.begin() + ptrdiff_t(i), v.end());
        double low = v[i];
        if (f == 0 || i + 1 >= v.size()) {
            return low;
        }
        double high = *std::min_element(v.begin() + ptrdiff_t(i + 1), v.end());
        if (std::isinf(low)) {
            return low;   // between an infinity and anything, the infinity
        }
        if (std::isinf(high)) {
            return high;
        }
        return std::lerp(low, high, f);   // within [low, high] where high - low would overflow
    }

    double mode(span<const double> values) {
        std::vector<double> v = detail::stats_copy(values, "mode");
        // keyed: libc++'s std::hash of a double is its bits, and the bits of
        // a whole number end in zeros; for n a power of two reserve(n) keeps
        // n buckets, chosen by the low bits, so n whole numbers fell into
        // one bucket, n^2 comparisons. NaN never gets here (stats_copy
        // refuses it); -0 is 0 for the key
        std::unordered_map<double, size_t, sgcl::detail::KeyedHash> counts;
        counts.reserve(v.size());
        size_t best = 0;
        double value = v[0];
        for (double x : v) {
            size_t c = ++counts[x == 0 ? 0.0 : x];   // -0 and +0 one value
            if (c > best) {
                best = c;
                value = x;
            }
        }
        // the first in the sequence of those as common as the most: the scan
        // above found the one that reached the count first; Python's is the
        // first seen of them, asked again in order
        for (double x : v) {
            if (counts[x == 0 ? 0.0 : x] == best) {
                return x;
            }
        }
        return value;
    }
}

namespace sgcl::inline v1::math {
    summary::summary(span<const double> values) noexcept {
        for (double x : values) {
            add(x);
        }
    }

    double histogram::upper_bound(size_t bucket) const {
        _check(bucket);
        return bucket < _bounds.size() ? _bounds[bucket] : std::numeric_limits<double>::infinity();
    }

    uint64_t histogram::count(size_t bucket) const {
        _check(bucket);
        return _counts[bucket];
    }

    void histogram::_check(size_t bucket) const {
        if (bucket >= _counts.size()) {
            throw out_of_range("sgcl::math::histogram: a bucket past the last");
        }
    }

    namespace detail {
        void stats_check(span<const double> values, const char* what) {
            if (values.empty()) {
                throw domain_error(std::string("sgcl::math::") + what + ": no values");
            }
        }
    }
}

namespace sgcl::inline v1::math {
    void histogram::merge(const histogram& other) {
        if (other._bounds.size() != _bounds.size() || !std::equal(_bounds.begin(), _bounds.end(), other._bounds.begin())) {
            throw invalid_argument("sgcl::math::histogram::merge: other bounds");
        }
        for (size_t i = 0; i < _counts.size(); ++i) {
            _counts[i] += other._counts[i];
        }
        _count += other._count;
        _sum.add(other._sum.sum);
        _sum.add(other._sum.carry);
    }
}

namespace sgcl::inline v1::math {
    void t_digest::merge(const t_digest& other) noexcept {
        if (!other._count) {
            return;
        }
        other._compress();
        for (const auto& c : other._centroids) {
            _buffer.push_back(c);
        }
        _count += other._count;
        _negative_infinities += other._negative_infinities;
        _positive_infinities += other._positive_infinities;
        _min = std::min(_min, other._min);
        _max = std::max(_max, other._max);
        _compress();
    }
}

namespace sgcl::inline v1::math {
    void paired_summary::merge(const paired_summary& other) noexcept {
        if (!other._n) {
            return;
        }
        if (!_n) {
            *this = other;
            return;
        }
        double na = double(_n);
        double nb = double(other._n);
        double n = na + nb;
        double dx = (other._shift_x - _shift_x) + (other._mean_x - _mean_x);
        double dy = (other._shift_y - _shift_y) + (other._mean_y - _mean_y);
        _cxy += other._cxy + dx * dy * na * nb / n;
        _m2x += other._m2x + dx * dx * na * nb / n;
        _m2y += other._m2y + dy * dy * na * nb / n;
        _mean_x += dx * nb / n;
        _mean_y += dy * nb / n;
        _n += other._n;
    }
}

namespace sgcl::inline v1::math {
    void summary::merge(const summary& other) noexcept {
        if (!other._n) {
            return;
        }
        if (!_n) {
            *this = other;
            return;
        }
        double na = double(_n);
        double nb = double(other._n);
        double n = na + nb;
        // the other's mean brought to this one's shift
        double delta = (other._shift - _shift) + (other._mean - _mean);
        double d2 = delta * delta;
        double m2 = _m2 + other._m2 + d2 * na * nb / n;
        double m3 = _m3 + other._m3 + d2 * delta * na * nb * (na - nb) / (n * n) + 3 * delta * (na * other._m2 - nb * _m2) / n;
        double m4 = _m4 + other._m4 + d2 * d2 * na * nb * (na * na - na * nb + nb * nb) / (n * n * n)
                  + 6 * d2 * (na * na * other._m2 + nb * nb * _m2) / (n * n) + 4 * delta * (na * other._m3 - nb * _m3) / n;
        _mean += delta * nb / n;
        _m2 = m2;
        _m3 = m3;
        _m4 = m4;
        _n += other._n;
        _sum.add(other._sum.sum);
        _sum.add(other._sum.carry);
        _min = std::min(_min, other._min);
        _max = std::max(_max, other._max);
    }
}
