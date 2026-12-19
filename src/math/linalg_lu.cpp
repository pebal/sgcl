//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// LU, Cholesky and QR of sgcl/math/linalg.h (DESIGN 627), from Golub and
// Van Loan, Matrix Computations (4th ed.): 3.2 and 3.4 (Gaussian
// elimination with partial pivoting, blocked right-looking), 4.2 (Cholesky,
// blocked), 5.1–5.4 (Householder reflections, QR, column pivoting); the
// condition estimate from Higham, Accuracy and Stability of Numerical
// Algorithms, 15.3 (Hager's method with Higham's refinements), the norm
// downdating of the pivoted QR from Drmač and Bujanović (2008).
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/error.h>
#include <sgcl/math/linalg.h>
#include <sgcl/math/matrix.h>
#include <src/math/linalg_state.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>
#include <vector>

namespace sgcl::inline v1::math {
    namespace {
        constexpr size_t Block = 64;

        // b as a row-major column: b.size() == n checked
        void check_rhs(const char* what, size_t n, size_t got) {
            if (got != n) {
                detail::throw_shape(what, n, n, got, 1);
            }
        }
    }

    // ---- lu

    lu::lu(const mdslice<const double, 2>& a) {
        const size_t n = a.extent(0);
        if (a.extent(1) != n) {
            detail::throw_not_square("lu", a.extent(0), a.extent(1));
        }
        tracked_ptr<detail::LuState> s = make_tracked<detail::LuState>();
        s->f = detail::copy_of(a);
        s->norm1 = norm(a, matrix_norm::one);
        s->swaps = vector<size_t>(n);
        double* A = s->f.data();
        bool singular = false;
        bool odd = false;
        for (size_t j0 = 0; j0 < n; j0 += Block) {
            const size_t jb = std::min(Block, n - j0);
            const size_t jend = j0 + jb;
            for (size_t j = j0; j < jend; ++j) {
                size_t p = j;
                double best = std::fabs(A[j * n + j]);
                for (size_t i = j + 1; i < n; ++i) {
                    const double v = std::fabs(A[i * n + j]);
                    if (v > best) {
                        best = v;
                        p = i;
                    }
                }
                s->swaps[j] = p;
                if (p != j) {
                    std::swap_ranges(A + j * n, A + j * n + n, A + p * n);
                    odd = !odd;
                }
                const double pivot = A[j * n + j];
                if (pivot == 0) {
                    singular = true;
                    continue;
                }
                if (std::fabs(pivot) >= std::numeric_limits<double>::min()) {
                    const double r = 1.0 / pivot;
                    for (size_t i = j + 1; i < n; ++i) {
                        A[i * n + j] *= r;
                    }
                } else {
                    for (size_t i = j + 1; i < n; ++i) {
                        A[i * n + j] /= pivot;
                    }
                }
                // the rest of the panel
                const size_t w = jend - j - 1;
                if (w) {
                    const double* uj = A + j * n + j + 1;
                    for (size_t i = j + 1; i < n; ++i) {
                        const double l = A[i * n + j];
                        if (l != 0) {
                            detail::axpy(A + i * n + j + 1, uj, -l, w);
                        }
                    }
                }
            }
            if (jend < n) {
                // U12 = L11⁻¹ A12, then A22 -= L21 U12
                detail::trsm_lower_unit(jb, n - jend, A + j0 * n + j0, ptrdiff_t(n), A + j0 * n + jend, ptrdiff_t(n));
                detail::gemm(n - jend, n - jend, jb, -1.0, A + jend * n + j0, ptrdiff_t(n), 1, A + j0 * n + jend, ptrdiff_t(n), 1,
                             A + jend * n + jend, ptrdiff_t(n), true);
            }
        }
        s->pivots = vector<size_t>(n);
        std::iota(s->pivots.begin(), s->pivots.end(), size_t(0));
        for (size_t j = 0; j < n; ++j) {
            std::swap(s->pivots[j], s->pivots[s->swaps[j]]);
        }
        s->singular = singular;
        s->odd = odd;
        _s = s;
    }

    size_t lu::size() const noexcept {
        return _s->f.rows();
    }

    bool lu::singular() const noexcept {
        return _s->singular;
    }

    namespace {
        // x = U⁻¹ L⁻¹ P x in place
        void lu_solve(const detail::LuState& s, double* x) noexcept {
            const size_t n = s.f.rows();
            const double* A = s.f.data();
            for (size_t j = 0; j < n; ++j) {
                std::swap(x[j], x[s.swaps[j]]);
            }
            for (size_t i = 1; i < n; ++i) {
                x[i] -= detail::dot(A + i * n, x, i);
            }
            for (size_t i = n; i-- > 0;) {
                x[i] = (x[i] - detail::dot(A + i * n + i + 1, x + i + 1, n - i - 1)) / A[i * n + i];
            }
        }

        // x = A⁻ᵀ x = Pᵀ L⁻ᵀ U⁻ᵀ x in place
        void lu_solve_transposed(const detail::LuState& s, double* x) noexcept {
            const size_t n = s.f.rows();
            const double* A = s.f.data();
            // Uᵀ w = x: forward, U's rows as the columns of Uᵀ
            for (size_t p = 0; p < n; ++p) {
                x[p] /= A[p * n + p];
                detail::axpy(x + p + 1, A + p * n + p + 1, -x[p], n - p - 1);
            }
            // Lᵀ v = w: backward, L's rows
            for (size_t p = n; p-- > 0;) {
                detail::axpy(x, A + p * n, -x[p], p);
            }
            for (size_t j = n; j-- > 0;) {
                std::swap(x[j], x[s.swaps[j]]);
            }
        }
    }

    expected<vector<double>, error> lu::solve(span<const double> b) const {
        check_rhs("lu::solve", size(), b.size());
        if (_s->singular) {
            return unexpected(detail::ErrorAccess::make(errc::singular, "lu::solve: the matrix is singular"));
        }
        vector<double> x(b.begin(), b.end());
        lu_solve(*_s, x.data());
        return x;
    }

    expected<matrix, error> lu::solve(const mdslice<const double, 2>& b) const {
        const size_t n = size();
        if (b.extent(0) != n) {
            detail::throw_shape("lu::solve", n, n, b.extent(0), b.extent(1));
        }
        if (_s->singular) {
            return unexpected(detail::ErrorAccess::make(errc::singular, "lu::solve: the matrix is singular"));
        }
        matrix x = detail::copy_of(b);
        const size_t r = x.columns();
        double* X = x.data();
        for (size_t j = 0; j < n; ++j) {
            if (_s->swaps[j] != j) {
                std::swap_ranges(X + j * r, X + j * r + r, X + _s->swaps[j] * r);
            }
        }
        detail::trsm_lower_unit(n, r, _s->f.data(), ptrdiff_t(n), X, ptrdiff_t(r));
        detail::trsm_upper(n, r, _s->f.data(), ptrdiff_t(n), X, ptrdiff_t(r));
        return x;
    }

    double lu::determinant() const noexcept {
        if (_s->singular) {
            return 0;
        }
        const size_t n = size();
        const double* A = _s->f.data();
        double d = _s->odd ? -1.0 : 1.0;
        for (size_t i = 0; i < n; ++i) {
            d *= A[i * n + i];
        }
        return d;
    }

    expected<matrix, error> lu::inverse() const {
        if (_s->singular) {
            return unexpected(detail::ErrorAccess::make(errc::singular, "lu::inverse: the matrix is singular"));
        }
        // P I made directly (row i of it is e of pivots()[i]), then solved in place
        const size_t n = size();
        matrix x(n, n);
        double* X = x.data();
        for (size_t i = 0; i < n; ++i) {
            X[i * n + _s->pivots[i]] = 1.0;
        }
        detail::trsm_lower_unit(n, n, _s->f.data(), ptrdiff_t(n), X, ptrdiff_t(n));
        detail::trsm_upper(n, n, _s->f.data(), ptrdiff_t(n), X, ptrdiff_t(n));
        return x;
    }

    double lu::rcond() const {
        const size_t n = size();
        if (n == 0) {
            return std::numeric_limits<double>::infinity();
        }
        if (_s->singular || _s->norm1 == 0) {
            return 0;
        }
        if (!(_s->norm1 < std::numeric_limits<double>::infinity())) {
            return detail::LinalgNaN;
        }
        std::vector<double> x(n, 1.0 / double(n));
        std::vector<double> y(n);
        std::vector<double> z(n);
        double est = 0;
        auto norm1 = [](const std::vector<double>& v) {
            double s = 0;
            for (double e : v) {
                s += std::fabs(e);
            }
            return s;
        };
        size_t last = n;
        for (int k = 0; k < 5; ++k) {
            y = x;
            lu_solve(*_s, y.data());
            const double next = norm1(y);
            if (k > 0 && next <= est) {
                break;
            }
            est = next;
            for (size_t i = 0; i < n; ++i) {
                z[i] = y[i] >= 0 ? 1.0 : -1.0;
            }
            lu_solve_transposed(*_s, z.data());
            size_t j = 0;
            double ztx = 0;
            for (size_t i = 0; i < n; ++i) {
                ztx += z[i] * x[i];
                if (std::fabs(z[i]) > std::fabs(z[j])) {
                    j = i;
                }
            }
            // Hager's stop: no unit vector gains on the current x
            if ((k > 0 && std::fabs(z[j]) <= ztx) || j == last) {
                break;
            }
            last = j;
            std::fill(x.begin(), x.end(), 0.0);
            x[j] = 1.0;
        }
        // Higham's alternative vector: guards against the cases where the
        // iteration settles on a poor estimate
        for (size_t i = 0; i < n; ++i) {
            const double sign = (i % 2) ? -1.0 : 1.0;
            x[i] = sign * (1.0 + (n > 1 ? double(i) / double(n - 1) : 0.0));
        }
        lu_solve(*_s, x.data());
        est = std::max(est, 2.0 * norm1(x) / (3.0 * double(n)));
        if (!(est == est)) {
            return detail::LinalgNaN;
        }
        return 1.0 / (_s->norm1 * est);
    }

    const matrix& lu::factors() const noexcept {
        return _s->f;
    }

    const vector<size_t>& lu::pivots() const noexcept {
        return _s->pivots;
    }

    // ---- cholesky

    cholesky::cholesky(const mdslice<const double, 2>& a) {
        const size_t n = a.extent(0);
        if (a.extent(1) != n) {
            detail::throw_not_square("cholesky", a.extent(0), a.extent(1));
        }
        tracked_ptr<detail::CholeskyState> s = make_tracked<detail::CholeskyState>();
        s->l = detail::copy_of(a);
        double* L = s->l.data();
        size_t failed = n;
        for (size_t k0 = 0; k0 < n && failed == n; k0 += Block) {
            const size_t kb = std::min(Block, n - k0);
            const size_t kend = k0 + kb;
            for (size_t j = k0; j < kend; ++j) {
                const double* lj = L + j * n + k0;
                const double d = L[j * n + j] - detail::dot(lj, lj, j - k0);
                if (!(d > 0)) {
                    failed = j;
                    break;
                }
                const double r = std::sqrt(d);
                L[j * n + j] = r;
                for (size_t i = j + 1; i < kend; ++i) {
                    L[i * n + j] = (L[i * n + j] - detail::dot(L + i * n + k0, lj, j - k0)) / r;
                }
            }
            // the rows below the block, for its columns (those before the failed
            // pivot when one failed: l() holds every column before it whole)
            const size_t cend = failed != n ? failed : kend;
            for (size_t i = kend; i < n; ++i) {
                double* li = L + i * n + k0;
                for (size_t j = k0; j < cend; ++j) {
                    li[j - k0] = (li[j - k0] - detail::dot(li, L + j * n + k0, j - k0)) / L[j * n + j];
                }
            }
            if (failed != n) {
                break;
            }
            // A22 -= L21 L21ᵀ, the lower part by blocks of rows
            for (size_t r0 = kend; r0 < n; r0 += Block) {
                const size_t rb = std::min(Block, n - r0);
                detail::gemm(rb, r0 + rb - kend, kb, -1.0, L + r0 * n + k0, ptrdiff_t(n), 1, L + kend * n + k0, 1, ptrdiff_t(n),
                             L + r0 * n + kend, ptrdiff_t(n), true);
            }
        }
        // zeros above the diagonal, and from the failed column on
        for (size_t i = 0; i < n; ++i) {
            const size_t from = std::min(i + 1, failed);
            std::fill(L + i * n + from, L + i * n + n, 0.0);
        }
        s->ok = failed == n;
        _s = s;
    }

    size_t cholesky::size() const noexcept {
        return _s->l.rows();
    }

    bool cholesky::ok() const noexcept {
        return _s->ok;
    }

    expected<vector<double>, error> cholesky::solve(span<const double> b) const {
        const size_t n = size();
        check_rhs("cholesky::solve", n, b.size());
        if (!_s->ok) {
            return unexpected(detail::ErrorAccess::make(errc::not_positive_definite, "cholesky::solve: the matrix is not positive definite"));
        }
        vector<double> x(b.begin(), b.end());
        const double* L = _s->l.data();
        double* y = x.data();
        for (size_t i = 0; i < n; ++i) {
            y[i] = (y[i] - detail::dot(L + i * n, y, i)) / L[i * n + i];
        }
        for (size_t p = n; p-- > 0;) {
            y[p] /= L[p * n + p];
            detail::axpy(y, L + p * n, -y[p], p);
        }
        return x;
    }

    expected<matrix, error> cholesky::solve(const mdslice<const double, 2>& b) const {
        const size_t n = size();
        if (b.extent(0) != n) {
            detail::throw_shape("cholesky::solve", n, n, b.extent(0), b.extent(1));
        }
        if (!_s->ok) {
            return unexpected(detail::ErrorAccess::make(errc::not_positive_definite, "cholesky::solve: the matrix is not positive definite"));
        }
        matrix x = detail::copy_of(b);
        detail::trsm_lower(n, x.columns(), _s->l.data(), ptrdiff_t(n), x.data(), ptrdiff_t(x.columns()));
        detail::trsm_lower_transposed(n, x.columns(), _s->l.data(), ptrdiff_t(n), x.data(), ptrdiff_t(x.columns()));
        return x;
    }

    double cholesky::determinant() const noexcept {
        if (!_s->ok) {
            return detail::LinalgNaN;
        }
        const size_t n = size();
        const double* L = _s->l.data();
        double d = 1;
        for (size_t i = 0; i < n; ++i) {
            d *= L[i * n + i];
        }
        return d * d;
    }

    const matrix& cholesky::l() const noexcept {
        return _s->l;
    }

    // ---- qr

    qr::qr(const mdslice<const double, 2>& a, bool pivoting) {
        tracked_ptr<detail::QrState> s = make_tracked<detail::QrState>();
        const size_t m = a.extent(0);
        const size_t n = a.extent(1);
        const size_t k = std::min(m, n);
        s->f = detail::copy_of(a);
        s->m = m;
        s->n = n;
        s->pivoting = pivoting;
        s->tau = vector<double>(k);
        s->permutation = vector<size_t>(n);
        std::iota(s->permutation.begin(), s->permutation.end(), size_t(0));
        double* F = s->f.data();
        std::vector<double> w(n);
        std::vector<double> vn1, vn2;
        if (pivoting) {
            vn1.resize(n);
            vn2.resize(n);
            // no rows: every column's norm 0 as resized, nothing stepped
            // from the elements' address, null (DESIGN 943)
            const size_t measured = m > 0 ? n : 0;
            for (size_t j = 0; j < measured; ++j) {
                vn1[j] = vn2[j] = detail::norm2(F + j, m, ptrdiff_t(n));
            }
        }
        const double tol3 = std::sqrt(detail::LinalgEps);
        for (size_t j = 0; j < k; ++j) {
            if (pivoting) {
                size_t p = j;
                for (size_t l = j + 1; l < n; ++l) {
                    if (vn1[l] > vn1[p]) {
                        p = l;
                    }
                }
                if (p != j) {
                    for (size_t i = 0; i < m; ++i) {
                        std::swap(F[i * n + j], F[i * n + p]);
                    }
                    std::swap(s->permutation[j], s->permutation[p]);
                    std::swap(vn1[j], vn1[p]);
                    std::swap(vn2[j], vn2[p]);
                }
            }
            double beta = 0;
            const double tau = detail::householder(F + j * n + j, m - j, ptrdiff_t(n), beta);
            s->tau[j] = tau;
            detail::reflect_rows(F + j * n + j + 1, ptrdiff_t(n), m - j, n - j - 1, F + j * n + j, ptrdiff_t(n), tau, w.data());
            if (pivoting) {
                for (size_t l = j + 1; l < n; ++l) {
                    if (vn1[l] == 0) {
                        continue;
                    }
                    double t = std::fabs(F[j * n + l]) / vn1[l];
                    t = std::max(0.0, (1.0 + t) * (1.0 - t));
                    const double ratio = vn1[l] / vn2[l];
                    if (t * ratio * ratio <= tol3) {
                        // too much cancelled: computed again
                        vn1[l] = j + 1 < m ? detail::norm2(F + (j + 1) * n + l, m - j - 1, ptrdiff_t(n)) : 0.0;
                        vn2[l] = vn1[l];
                    } else {
                        vn1[l] *= std::sqrt(t);
                    }
                }
            }
        }
        _s = s;
    }

    size_t qr::rows() const noexcept {
        return _s->m;
    }

    size_t qr::columns() const noexcept {
        return _s->n;
    }

    matrix qr::q() const {
        const size_t m = _s->m;
        const size_t n = _s->n;
        const size_t k = std::min(m, n);
        matrix q(m, k);
        for (size_t i = 0; i < k; ++i) {
            q(i, i) = 1.0;
        }
        std::vector<double> w(k);
        const double* F = _s->f.data();
        for (size_t j = k; j-- > 0;) {
            detail::reflect_rows(q.data() + j * k + j, ptrdiff_t(k), m - j, k - j, F + j * n + j, ptrdiff_t(n), _s->tau[j], w.data());
        }
        return q;
    }

    matrix qr::r() const {
        const size_t m = _s->m;
        const size_t n = _s->n;
        const size_t k = std::min(m, n);
        matrix r(k, n);
        const double* F = _s->f.data();
        for (size_t i = 0; i < k; ++i) {
            std::copy(F + i * n + i, F + i * n + n, r.data() + i * n + i);
        }
        return r;
    }

    const vector<size_t>& qr::permutation() const noexcept {
        return _s->permutation;
    }

    size_t qr::rank(double tol) const noexcept {
        const size_t m = _s->m;
        const size_t n = _s->n;
        const size_t k = std::min(m, n);
        if (k == 0) {
            return 0;
        }
        const double* F = _s->f.data();
        if (tol < 0) {
            tol = double(std::max(m, n)) * detail::LinalgEps * std::fabs(F[0]);
        }
        size_t r = 0;
        for (size_t i = 0; i < k; ++i) {
            if (std::fabs(F[i * n + i]) > tol) {
                ++r;
            } else if (_s->pivoting) {
                break;   // falling: none after it is larger
            }
        }
        return r;
    }

    expected<vector<double>, error> qr::solve(span<const double> b) const {
        const size_t m = _s->m;
        const size_t n = _s->n;
        if (m < n) {
            throw invalid_argument("sgcl::math::qr::solve: fewer rows than columns (least_squares or svd::solve give the minimum-norm solution)");
        }
        if (b.size() != m) {
            detail::throw_shape("qr::solve", m, n, b.size(), 1);
        }
        const double* F = _s->f.data();
        std::vector<double> y(b.begin(), b.end());
        for (size_t j = 0; j < n; ++j) {
            const double tau = _s->tau[j];
            if (tau == 0) {
                continue;
            }
            double sum = y[j];
            for (size_t i = j + 1; i < m; ++i) {
                sum += F[i * n + j] * y[i];
            }
            sum *= tau;
            y[j] -= sum;
            for (size_t i = j + 1; i < m; ++i) {
                y[i] -= sum * F[i * n + j];
            }
        }
        const size_t r = rank();
        if (r < n && !_s->pivoting) {
            return unexpected(detail::ErrorAccess::make(errc::rank_deficient, "qr::solve: the matrix is rank-deficient (qr with pivoting, or svd, solve it)"));
        }
        std::vector<double> z(r);
        for (size_t i = r; i-- > 0;) {
            double sum = y[i];
            for (size_t j = i + 1; j < r; ++j) {
                sum -= F[i * n + j] * z[j];
            }
            z[i] = sum / F[i * n + i];
        }
        vector<double> x(n);
        for (size_t i = 0; i < r; ++i) {
            x[_s->permutation[i]] = z[i];
        }
        return x;
    }
}
