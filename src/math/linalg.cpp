//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/linalg.h (DESIGN 627): the matrix, its arithmetic,
// norms, text, and the one-line forms
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/error.h>
#include <sgcl/math/linalg.h>
#include <sgcl/math/matrix.h>
#include <sgcl/math/parse_error.h>
#include <src/math/linalg_state.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::math {
    namespace detail {
        matrix MatrixAccess::make(size_t rows, size_t columns) {
            size_t n = 0;
            if (__builtin_mul_overflow(rows, columns, &n) || n > SIZE_MAX / sizeof(double)) {
                throw length_error("sgcl::math::matrix: rows x columns past the address space");
            }
            matrix m;
            m._elements = vector<double>(n);
            m._rows = rows;
            m._columns = columns;
            return m;
        }

        matrix copy_of(const mdslice<const double, 2>& a) {
            const size_t r = a.extent(0);
            const size_t c = a.extent(1);
            matrix m = MatrixAccess::make(r, c);
            if (r == 0 || c == 0) {
                // no elements, their address perhaps null: nothing steps
                // from it by a stride (DESIGN 943)
                return m;
            }
            double* out = m.data();
            if (a.contiguous()) {
                std::copy_n(a.elements().data(), r * c, out);
                return m;
            }
            const double* in = a.elements().data();
            const ptrdiff_t rs = a.stride(0);
            const ptrdiff_t cs = a.stride(1);
            for (size_t i = 0; i < r; ++i) {
                const double* row = in + ptrdiff_t(i) * rs;
                for (size_t j = 0; j < c; ++j) {
                    out[i * c + j] = row[ptrdiff_t(j) * cs];
                }
            }
            return m;
        }

        namespace {
            void check_same(const char* what, const mdslice<const double, 2>& a, const mdslice<const double, 2>& b) {
                if (a.extent(0) != b.extent(0) || a.extent(1) != b.extent(1)) {
                    throw_shape(what, a.extent(0), a.extent(1), b.extent(0), b.extent(1));
                }
            }

            // out[i][j] = f(a[i][j], b[i][j])
            template<class F>
            matrix elementwise(const mdslice<const double, 2>& a, const mdslice<const double, 2>* b, F f) {
                const size_t r = a.extent(0);
                const size_t c = a.extent(1);
                matrix m = MatrixAccess::make(r, c);
                double* out = m.data();
                const double* pa = a.elements().data();
                const double* pb = b ? b->elements().data() : nullptr;
                if (a.contiguous() && (!b || b->contiguous())) {
                    const size_t n = r * c;
                    for (size_t i = 0; i < n; ++i) {
                        out[i] = f(pa[i], pb ? pb[i] : 0.0);
                    }
                    return m;
                }
                for (size_t i = 0; i < r; ++i) {
                    for (size_t j = 0; j < c; ++j) {
                        const double x = pa[ptrdiff_t(i) * a.stride(0) + ptrdiff_t(j) * a.stride(1)];
                        const double y = pb ? pb[ptrdiff_t(i) * b->stride(0) + ptrdiff_t(j) * b->stride(1)] : 0.0;
                        out[i * c + j] = f(x, y);
                    }
                }
                return m;
            }
        }
    }

    matrix::matrix(size_t rows, size_t columns, double fill)
    : matrix(detail::MatrixAccess::make(rows, columns)) {
        if (fill != 0.0 || std::signbit(fill)) {
            std::fill_n(_elements.data(), _elements.size(), fill);
        }
    }

    matrix::matrix(std::initializer_list<std::initializer_list<double>> rows) {
        const size_t r = rows.size();
        const size_t c = r ? rows.begin()->size() : 0;
        for (const auto& row : rows) {
            if (row.size() != c) {
                throw invalid_argument("sgcl::math::matrix: rows of different lengths");
            }
        }
        *this = detail::MatrixAccess::make(r, c);
        double* out = _elements.data();
        for (const auto& row : rows) {
            out = std::copy(row.begin(), row.end(), out);
        }
    }

    matrix::matrix(const mdslice<const double, 2>& m)
    : matrix(detail::copy_of(m)) {
    }

    matrix::matrix(string_view text)
    : matrix(parse(text).value()) {
    }

    matrix matrix::identity(size_t n) {
        matrix m(n, n);
        for (size_t i = 0; i < n; ++i) {
            m(i, i) = 1.0;
        }
        return m;
    }

    mdslice<double, 2> matrix::view() noexcept {
        return mdslice<double, 2>(_elements.as_slice(), {_rows, _columns});
    }

    mdslice<const double, 2> matrix::view() const noexcept {
        return mdslice<const double, 2>(_elements.as_slice(), {_rows, _columns});
    }

    matrix matrix::transposed() const {
        matrix t = detail::MatrixAccess::make(_columns, _rows);
        const double* in = _elements.data();
        double* out = t._elements.data();
        // blocks of 32 × 32: both sides stay in the cache
        constexpr size_t B = 32;
        for (size_t i0 = 0; i0 < _rows; i0 += B) {
            for (size_t j0 = 0; j0 < _columns; j0 += B) {
                const size_t i1 = std::min(_rows, i0 + B);
                const size_t j1 = std::min(_columns, j0 + B);
                for (size_t i = i0; i < i1; ++i) {
                    for (size_t j = j0; j < j1; ++j) {
                        out[j * _rows + i] = in[i * _columns + j];
                    }
                }
            }
        }
        return t;
    }

    matrix& matrix::operator+=(const mdslice<const double, 2>& b) {
        *this = view() + b;
        return *this;
    }

    matrix& matrix::operator-=(const mdslice<const double, 2>& b) {
        *this = view() - b;
        return *this;
    }

    matrix& matrix::operator*=(double s) noexcept {
        double* p = _elements.data();
        for (size_t i = 0, n = _elements.size(); i < n; ++i) {
            p[i] *= s;
        }
        return *this;
    }

    matrix& matrix::operator/=(double s) noexcept {
        double* p = _elements.data();
        for (size_t i = 0, n = _elements.size(); i < n; ++i) {
            p[i] /= s;
        }
        return *this;
    }

    bool operator==(const matrix& a, const matrix& b) noexcept {
        if (a._rows != b._rows || a._columns != b._columns) {
            return false;
        }
        const double* x = a._elements.data();
        const double* y = b._elements.data();
        for (size_t i = 0, n = a._elements.size(); i < n; ++i) {
            if (!(x[i] == y[i])) {
                return false;
            }
        }
        return true;
    }

    string matrix::to_string() const {
        // written in place into one string (DESIGN 561): at most 24 characters a
        // number (std::to_chars's shortest form of a double), 2 between numbers,
        // 4 a row and 2 around; NaN as "nan" or "-nan" by its sign, so that the
        // text reads back bit for bit
        const size_t bound = 2 + _rows * 4 + _elements.size() * 26;
        return ::sgcl::detail::StringAccess::bounded<string>(bound, [&](char* out) {
            char* at = out;
            *at++ = '[';
            for (size_t i = 0; i < _rows; ++i) {
                if (i) {
                    *at++ = ',';
                    *at++ = ' ';
                }
                *at++ = '[';
                for (size_t j = 0; j < _columns; ++j) {
                    if (j) {
                        *at++ = ',';
                        *at++ = ' ';
                    }
                    const double x = (*this)(i, j);
                    if (std::isnan(x)) {
                        if (std::signbit(x)) {
                            *at++ = '-';
                        }
                        *at++ = 'n';
                        *at++ = 'a';
                        *at++ = 'n';
                    } else {
                        at = std::to_chars(at, at + 24, x).ptr;
                    }
                }
                *at++ = ']';
            }
            *at++ = ']';
            return size_t(at - out);
        });
    }

    auto matrix::parse(string_view text) noexcept -> expected<matrix, parse_error> {
        return _parse(text);
    }

    auto detail::MatrixAccess::parse(string_view text) noexcept -> expected<matrix, parse_error> {
        return matrix::_parse(text);
    }

    auto matrix::_parse(string_view text) noexcept -> expected<matrix, parse_error> {
        const char* s = text.data();
        const size_t n = text.size();
        size_t p = 0;
        auto skip = [&] {
            while (p < n && (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' || s[p] == '\r')) {
                ++p;
            }
        };
        auto fail = [&](parse_error::Reason r, size_t at) {
            return unexpected(parse_error(r, at, 0));
        };
        skip();
        if (p == n) {
            return fail(parse_error::Reason::empty, 0);
        }
        if (s[p] != '[') {
            return fail(parse_error::Reason::matrix_syntax, p);
        }
        ++p;
        skip();
        vector<double> values;
        size_t rows = 0;
        size_t columns = 0;
        if (p < n && s[p] == ']') {
            ++p;
        } else {
            for (;;) {
                skip();
                if (p == n || s[p] != '[') {
                    return fail(parse_error::Reason::matrix_syntax, p);
                }
                const size_t row_start = p;
                ++p;
                skip();
                size_t count = 0;
                if (p < n && s[p] == ']') {
                    ++p;
                } else {
                    for (;;) {
                        skip();
                        const size_t at = p;
                        double v = 0;
                        // from_chars takes no '+': a sign of either kind read here
                        bool negative = false;
                        if (p < n && (s[p] == '+' || s[p] == '-')) {
                            negative = s[p] == '-';
                            ++p;
                        }
                        auto r = std::from_chars(s + p, s + n, v);
                        if (r.ec != std::errc() || (p < n && (s[p] == '+' || s[p] == '-'))) {
                            return fail(parse_error::Reason::matrix_number, at);
                        }
                        p = size_t(r.ptr - s);
                        values.push_back(negative ? -v : v);
                        ++count;
                        skip();
                        if (p < n && s[p] == ',') {
                            ++p;
                            continue;
                        }
                        if (p < n && s[p] == ']') {
                            ++p;
                            break;
                        }
                        return fail(parse_error::Reason::matrix_syntax, p);
                    }
                }
                if (rows == 0) {
                    columns = count;
                } else if (count != columns) {
                    return fail(parse_error::Reason::matrix_ragged, row_start);
                }
                ++rows;
                skip();
                if (p < n && s[p] == ',') {
                    ++p;
                    continue;
                }
                if (p < n && s[p] == ']') {
                    ++p;
                    break;
                }
                return fail(parse_error::Reason::matrix_syntax, p);
            }
        }
        skip();
        if (p != n) {
            return fail(parse_error::Reason::matrix_syntax, p);
        }
        matrix m;
        values.shrink_to_fit();
        m._elements = std::move(values);
        m._rows = rows;
        m._columns = columns;
        return m;
    }

    matrix detail::multiply(const mdslice<const double, 2>& a, const mdslice<const double, 2>& b) {
        if (a.extent(1) != b.extent(0)) {
            detail::throw_shape("operator*", a.extent(0), a.extent(1), b.extent(0), b.extent(1));
        }
        const size_t m = a.extent(0);
        const size_t n = b.extent(1);
        const size_t k = a.extent(1);
        matrix c = detail::MatrixAccess::make(m, n);
        detail::gemm(m, n, k, 1.0, a.elements().data(), a.stride(0), a.stride(1), b.elements().data(), b.stride(0), b.stride(1), c.data(),
                     ptrdiff_t(n), false);
        return c;
    }

    vector<double> detail::multiply(const mdslice<const double, 2>& a, span<const double> x) {
        const size_t m = a.extent(0);
        const size_t n = a.extent(1);
        if (x.size() != n) {
            detail::throw_shape("operator*", m, n, x.size(), 1);
        }
        vector<double> y(m);
        if (m == 0 || n == 0) {
            // each row a sum of no terms (0), or no rows: the elements'
            // address, perhaps null, is stepped from by nothing (DESIGN 943)
            return y;
        }
        const double* pa = a.elements().data();
        const ptrdiff_t rs = a.stride(0);
        const ptrdiff_t cs = a.stride(1);
        if (cs == 1 || n <= 1) {
            for (size_t i = 0; i < m; ++i) {
                y[i] = detail::dot(pa + ptrdiff_t(i) * rs, x.data(), n);
            }
        } else if (rs == 1 || m <= 1) {
            // columns contiguous: y += x[j] · column j
            for (size_t j = 0; j < n; ++j) {
                detail::axpy(y.data(), pa + ptrdiff_t(j) * cs, x[j], m);
            }
        } else {
            for (size_t i = 0; i < m; ++i) {
                double s = 0;
                for (size_t j = 0; j < n; ++j) {
                    s += pa[ptrdiff_t(i) * rs + ptrdiff_t(j) * cs] * x[j];
                }
                y[i] = s;
            }
        }
        return y;
    }

    matrix detail::multiply(const mdslice<const double, 2>& a, double s) {
        return detail::elementwise(a, nullptr, [s](double x, double) { return x * s; });
    }

    matrix detail::multiply(double s, const mdslice<const double, 2>& a) {
        return detail::elementwise(a, nullptr, [s](double x, double) { return s * x; });
    }

    matrix detail::divide(const mdslice<const double, 2>& a, double s) {
        return detail::elementwise(a, nullptr, [s](double x, double) { return x / s; });
    }

    matrix detail::add(const mdslice<const double, 2>& a, const mdslice<const double, 2>& b) {
        detail::check_same("operator+", a, b);
        return detail::elementwise(a, &b, [](double x, double y) { return x + y; });
    }

    matrix detail::subtract(const mdslice<const double, 2>& a, const mdslice<const double, 2>& b) {
        detail::check_same("operator-", a, b);
        return detail::elementwise(a, &b, [](double x, double y) { return x - y; });
    }

    matrix detail::negate(const mdslice<const double, 2>& a) {
        return detail::elementwise(a, nullptr, [](double x, double) { return -x; });
    }

    double dot(span<const double> a, span<const double> b) {
        if (a.size() != b.size()) {
            detail::throw_shape("dot", a.size(), 1, b.size(), 1);
        }
        return detail::dot(a.data(), b.data(), a.size());
    }

    double norm(span<const double> x) noexcept {
        return detail::norm2(x.data(), x.size(), 1);
    }

    double norm(const mdslice<const double, 2>& a, matrix_norm kind) {
        const size_t r = a.extent(0);
        const size_t c = a.extent(1);
        const double* p = a.elements().data();
        const ptrdiff_t rs = a.stride(0);
        const ptrdiff_t cs = a.stride(1);
        switch (kind) {
            case matrix_norm::frobenius: {
                if (a.contiguous() || r == 0 || c == 0) {
                    // (no elements: 0, nothing stepped from their address,
                    // perhaps null; DESIGN 943)
                    return detail::norm2(p, r * c, 1);
                }
                // row by row, the scaled partial norms combined by hypot; a
                // NaN kept apart, since hypot(NaN, inf) is inf (DESIGN 943)
                double s = 0;
                bool nan = false;
                for (size_t i = 0; i < r; ++i) {
                    const double row = detail::norm2(p + ptrdiff_t(i) * rs, c, cs);
                    nan = nan || row != row;
                    s = std::hypot(s, row);
                }
                return nan ? detail::LinalgNaN : s;
            }
            case matrix_norm::one:
            case matrix_norm::infinity: {
                const bool columns = kind == matrix_norm::one;
                const size_t outer = columns ? c : r;
                const size_t inner = columns ? r : c;
                const ptrdiff_t os = columns ? cs : rs;
                const ptrdiff_t is = columns ? rs : cs;
                double best = 0;
                for (size_t o = 0; o < outer; ++o) {
                    double s = 0;
                    for (size_t i = 0; i < inner; ++i) {
                        s += std::fabs(p[ptrdiff_t(o) * os + ptrdiff_t(i) * is]);
                    }
                    if (s != s) {
                        return s;   // NaN
                    }
                    best = s > best ? s : best;
                }
                return best;
            }
            case matrix_norm::spectral: {
                if (r == 0 || c == 0) {
                    return 0;
                }
                svd s(a);
                if (s.ok()) {
                    return s.singular_values()[0];
                }
                // not ok: a NaN gives NaN, an infinity infinity (as the
                // other kinds); finite values that did not converge NaN
                bool inf = false;
                for (size_t i = 0; i < r; ++i) {
                    for (size_t j = 0; j < c; ++j) {
                        const double v = p[ptrdiff_t(i) * rs + ptrdiff_t(j) * cs];
                        if (v != v) {
                            return detail::LinalgNaN;
                        }
                        inf = inf || std::isinf(v);
                    }
                }
                return inf ? std::numeric_limits<double>::infinity() : detail::LinalgNaN;
            }
        }
        throw invalid_argument("sgcl::math::norm: not a kind of norm");
    }

    expected<vector<double>, error> solve(const mdslice<const double, 2>& a, span<const double> b) {
        if (a.extent(0) != a.extent(1)) {
            detail::throw_not_square("solve", a.extent(0), a.extent(1));
        }
        if (b.size() != a.extent(0)) {
            detail::throw_shape("solve", a.extent(0), a.extent(1), b.size(), 1);
        }
        return lu(a).solve(b);
    }

    expected<vector<double>, error> least_squares(const mdslice<const double, 2>& a, span<const double> b) {
        if (b.size() != a.extent(0)) {
            detail::throw_shape("least_squares", a.extent(0), a.extent(1), b.size(), 1);
        }
        if (a.extent(0) >= a.extent(1)) {
            qr f(a, true);
            if (f.rank() == a.extent(1)) {
                return f.solve(b);
            }
        }
        return svd(a).solve(b);
    }

    expected<matrix, error> inverse(const mdslice<const double, 2>& a) {
        return lu(a).inverse();
    }

    double determinant(const mdslice<const double, 2>& a) {
        return lu(a).determinant();
    }

    expected<size_t, error> rank(const mdslice<const double, 2>& a, double tol) {
        if (a.extent(0) == 0 || a.extent(1) == 0) {
            return size_t(0);
        }
        svd s(a);
        if (!s.ok()) {
            if (!detail::all_finite(a)) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "rank: the SVD is not ok (a NaN or an infinity in the matrix)"));
            }
            return unexpected(detail::ErrorAccess::make(errc::no_convergence, "rank: the SVD did not converge"));
        }
        return s.rank(tol);
    }
}
