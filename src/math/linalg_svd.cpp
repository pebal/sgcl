//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The SVD and the symmetric eigenproblem of sgcl/math/linalg.h (DESIGN
// 627), from Golub and Van Loan, Matrix Computations (4th ed.): 5.4.8
// (Householder bidiagonalization), 8.6.2–8.6.3 (the Golub–Kahan SVD step,
// its deflations and the zero-diagonal case), 8.3.1 (Householder
// tridiagonalization), 8.3.3–8.3.5 (the implicit symmetric QR step with
// Wilkinson's shift, a bulge chase of plane rotations). Rotations are applied to
// the rows of Uᵀ and Vᵀ (Zᵀ), so that each touches two contiguous rows.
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
#include <utility>
#include <vector>

namespace sgcl::inline v1::math {
    namespace detail {
        namespace {
            // rows i and j of x (each n long): x_i' = c x_i + s x_j,
            // x_j' = -s x_i + c x_j
            void rotate(double* x, size_t n, size_t i, size_t j, double c, double s) noexcept {
                if (!x) {
                    return;
                }
                double* a = x + i * n;
                double* b = x + j * n;
                for (size_t k = 0; k < n; ++k) {
                    const double u = a[k];
                    const double v = b[k];
                    a[k] = c * u + s * v;
                    b[k] = c * v - s * u;
                }
            }

            void swap_rows(double* x, size_t n, size_t i, size_t j) noexcept {
                if (x) {
                    std::swap_ranges(x + i * n, x + i * n + n, x + j * n);
                }
            }

            // (c, s, r): c a + s b = r, -s a + c b = 0
            void givens(double a, double b, double& c, double& s, double& r) noexcept {
                if (b == 0) {
                    c = a >= 0 ? 1.0 : -1.0;
                    s = 0;
                    r = std::fabs(a);
                    return;
                }
                r = std::hypot(a, b);
                c = a / r;
                s = b / r;
            }
        }

        // The symmetric tridiagonal T (diagonal d, off-diagonal e) by
        // implicit QR steps with Wilkinson's shift (GVL 8.3.3–8.3.5): on the
        // unreduced block [lo, hi], μ is the eigenvalue of the trailing 2 × 2
        // nearer its last entry; a plane rotation in (lo, lo + 1) from the
        // first column of T - μ (d[lo] - μ, e[lo]) starts the step, and its
        // bulge at (k, k + 2) is chased down by rotations in (k + 1, k + 2)
        // until it leaves the block. Each rotation G = [[c, s], [-s, c]]
        // acts on the 2 × 2 [[a, b], [b, f]] at (k, k + 1) as G·Gᵀ:
        //   a' = c²a + 2csb + s²f,  f' = s²a - 2csb + c²f,
        //   b' = cs(f - a) + (c² - s²)b,
        // the next entry e[k + 1] splitting into the bulge s·e[k + 1] and
        // c·e[k + 1]. An off-diagonal entry within ε of its neighbours'
        // magnitudes is set to zero and splits T; the bottom deflates first.
        // T is scaled to a largest entry in [1, 2) by a power of two (exact)
        // so that no square in the shift or the update leaves the doubles.
        bool tridiagonal_qr(double* d, double* e, size_t n, double* zt) noexcept {
            if (n == 0) {
                return true;
            }
            if (!all_finite(d, n) || !all_finite(e, n - 1)) {
                return false;
            }
            double big = 0;
            for (size_t i = 0; i < n; ++i) {
                big = std::max(big, std::fabs(d[i]));
                if (i + 1 < n) {
                    big = std::max(big, std::fabs(e[i]));
                }
            }
            if (big == 0) {
                return true;
            }
            const int scale = std::ilogb(big);
            for (size_t i = 0; i < n; ++i) {
                d[i] = std::ldexp(d[i], -scale);
                if (i + 1 < n) {
                    e[i] = std::ldexp(e[i], -scale);
                }
            }
            const auto negligible = [&](size_t k) noexcept {
                // e[k] couples d[k] and d[k + 1]
                return std::fabs(e[k]) <= LinalgEps * (std::fabs(d[k]) + std::fabs(d[k + 1])) ||
                       std::fabs(e[k]) < std::numeric_limits<double>::min();
            };
            const size_t step_cap = 30 * n;
            size_t steps = 0;
            size_t hi = n - 1;
            while (hi > 0) {
                if (negligible(hi - 1)) {
                    e[hi - 1] = 0;
                    --hi;
                    continue;
                }
                size_t lo = hi - 1;
                while (lo > 0 && !negligible(lo - 1)) {
                    --lo;
                }
                if (lo > 0) {
                    e[lo - 1] = 0;
                }
                if (++steps > step_cap) {
                    return false;
                }
                // Wilkinson's shift: of [[d[hi-1], e[hi-1]], [e[hi-1], d[hi]]]
                // the eigenvalue nearer d[hi], d[hi] - b² / (δ ± √(δ² + b²))
                const double b = e[hi - 1];
                const double delta = (d[hi - 1] - d[hi]) * 0.5;
                const double root = std::hypot(delta, b);
                const double den = delta >= 0 ? delta + root : delta - root;
                const double mu = d[hi] - b * (b / den);
                double x = d[lo] - mu;
                double y = e[lo];
                for (size_t k = lo; k < hi; ++k) {
                    double c, sn, r;
                    givens(x, y, c, sn, r);
                    if (k > lo) {
                        e[k - 1] = r;   // the bulge at (k - 1, k + 1) removed
                    }
                    const double a = d[k], f = d[k + 1], off = e[k];
                    const double cc = c * c, ss = sn * sn, cs = c * sn;
                    d[k] = cc * a + 2.0 * cs * off + ss * f;
                    d[k + 1] = ss * a - 2.0 * cs * off + cc * f;
                    e[k] = cs * (f - a) + (cc - ss) * off;
                    rotate(zt, n, k, k + 1, c, sn);
                    if (k + 1 < hi) {
                        x = e[k];
                        y = sn * e[k + 1];
                        e[k + 1] *= c;
                    }
                }
                if (!std::isfinite(d[hi])) {
                    return false;
                }
            }
            for (size_t i = 0; i < n; ++i) {
                d[i] = std::ldexp(d[i], scale);
            }
            // ascending, the vectors along
            for (size_t i = 0; i + 1 < n; ++i) {
                size_t k = i;
                for (size_t j = i + 1; j < n; ++j) {
                    if (d[j] < d[k]) {
                        k = j;
                    }
                }
                if (k != i) {
                    std::swap(d[i], d[k]);
                    swap_rows(zt, n, i, k);
                }
            }
            return true;
        }

        bool bidiagonal_svd(double* d, double* e, size_t n, double* ut, size_t ucols, double* vt, size_t vcols) noexcept {
            if (n == 0) {
                return true;
            }
            if (!all_finite(d, n) || !all_finite(e, n - 1)) {
                return false;
            }
            // scaled to the largest magnitude, so that no square below overflows
            double scale = 0;
            for (size_t i = 0; i < n; ++i) {
                scale = std::max(scale, std::fabs(d[i]));
                if (i + 1 < n) {
                    scale = std::max(scale, std::fabs(e[i]));
                }
            }
            if (scale == 0) {
                return true;
            }
            // by a power of two near it, by exponent (a subnormal largest
            // magnitude has no finite reciprocal)
            const int sexp = std::ilogb(scale);
            for (size_t i = 0; i < n; ++i) {
                d[i] = std::ldexp(d[i], -sexp);
                if (i + 1 < n) {
                    e[i] = std::ldexp(e[i], -sexp);
                }
            }
            double bnorm = 0;
            for (size_t i = 0; i < n; ++i) {
                bnorm = std::max(bnorm, std::fabs(d[i]) + (i + 1 < n ? std::fabs(e[i]) : 0.0));
            }
            const double small = LinalgEps * bnorm;
            const size_t max_steps = 30 * n;
            size_t steps = 0;
            for (;;) {
                for (size_t i = 0; i + 1 < n; ++i) {
                    if (std::fabs(e[i]) <= LinalgEps * (std::fabs(d[i]) + std::fabs(d[i + 1])) || std::fabs(e[i]) <= LinalgEps * small) {
                        e[i] = 0;
                    }
                }
                // a diagonal entry negligible beside its row's and column's
                // superdiagonal (not beside the whole matrix: small
                // singular values keep their relative accuracy) taken as zero
                for (size_t i = 0; i < n; ++i) {
                    const double around = (i > 0 ? std::fabs(e[i - 1]) : 0.0) + (i + 1 < n ? std::fabs(e[i]) : 0.0);
                    if (d[i] != 0 && std::fabs(d[i]) <= LinalgEps * around * 0.5) {
                        d[i] = 0;
                    }
                }
                size_t q = n - 1;
                while (q > 0 && e[q - 1] == 0) {
                    --q;
                }
                if (q == 0) {
                    break;
                }
                size_t p = q - 1;
                while (p > 0 && e[p - 1] != 0) {
                    --p;
                }
                if (++steps > max_steps) {
                    return false;
                }
                // a zero on the diagonal: its row's superdiagonal chased out
                // to the right by rotations from the left
                size_t zero = q;
                for (size_t i = p; i < q; ++i) {
                    if (d[i] == 0) {
                        zero = i;
                        break;
                    }
                }
                if (zero < q) {
                    double f = e[zero];
                    e[zero] = 0;
                    for (size_t j = zero + 1; j <= q; ++j) {
                        double c, s, r;
                        givens(d[j], f, c, s, r);
                        d[j] = r;
                        rotate(ut, ucols, j, zero, c, s);
                        if (j < q) {
                            f = -s * e[j];
                            e[j] = c * e[j];
                        }
                    }
                    continue;
                }
                if (d[q] == 0) {
                    // the last diagonal zero: its column chased upward by
                    // rotations from the right
                    double f = e[q - 1];
                    e[q - 1] = 0;
                    for (size_t j = q; j-- > p;) {
                        double c, s, r;
                        givens(d[j], f, c, s, r);
                        d[j] = r;
                        rotate(vt, vcols, j, q, c, s);
                        if (j > p) {
                            f = -s * e[j - 1];
                            e[j - 1] = c * e[j - 1];
                        }
                    }
                    continue;
                }
                // the Golub–Kahan step on [p, q]: the shift is the eigenvalue
                // of the trailing 2 × 2 of BᵀB nearer its last entry
                const double dq = d[q], dq1 = d[q - 1], eq1 = e[q - 1];
                const double eq2 = q - 1 > p ? e[q - 2] : 0.0;
                const double t11 = dq1 * dq1 + eq2 * eq2;
                const double t12 = dq1 * eq1;
                const double t22 = dq * dq + eq1 * eq1;
                double mu = t22;
                if (t12 != 0) {
                    const double delta = (t11 - t22) * 0.5;
                    const double h = std::hypot(delta, t12);
                    mu = t22 - t12 * t12 / (delta + (delta >= 0 ? h : -h));
                }
                double y = d[p] * d[p] - mu;
                double z = d[p] * e[p];
                for (size_t k = p; k < q; ++k) {
                    double c, s, r;
                    // from the right on columns k, k + 1
                    givens(y, z, c, s, r);
                    if (k > p) {
                        e[k - 1] = r;
                    }
                    const double dk = d[k], ek = e[k];
                    d[k] = c * dk + s * ek;
                    e[k] = c * ek - s * dk;
                    const double below = s * d[k + 1];
                    d[k + 1] = c * d[k + 1];
                    rotate(vt, vcols, k, k + 1, c, s);
                    // from the left on rows k, k + 1: the bulge below the diagonal out
                    givens(d[k], below, c, s, r);
                    d[k] = r;
                    const double ek2 = e[k], dk1 = d[k + 1];
                    e[k] = c * ek2 + s * dk1;
                    d[k + 1] = c * dk1 - s * ek2;
                    rotate(ut, ucols, k, k + 1, c, s);
                    if (k + 1 < q) {
                        y = e[k];
                        z = s * e[k + 1];
                        e[k + 1] = c * e[k + 1];
                    }
                }
                bool finite = true;
                for (size_t i = p; i <= q; ++i) {
                    finite = finite && std::isfinite(d[i]) && (i == q || std::isfinite(e[i]));
                }
                if (!finite) {
                    return false;
                }
            }
            for (size_t i = 0; i < n; ++i) {
                if (d[i] < 0) {
                    d[i] = -d[i];
                    if (vt) {
                        for (size_t k = 0; k < vcols; ++k) {
                            vt[i * vcols + k] = -vt[i * vcols + k];
                        }
                    }
                }
            }
            for (size_t i = 0; i + 1 < n; ++i) {
                size_t k = i;
                for (size_t j = i + 1; j < n; ++j) {
                    if (d[j] > d[k]) {
                        k = j;
                    }
                }
                if (k != i) {
                    std::swap(d[i], d[k]);
                    swap_rows(ut, ucols, i, k);
                    swap_rows(vt, vcols, i, k);
                }
            }
            for (size_t i = 0; i < n; ++i) {
                d[i] = std::ldexp(d[i], sexp);
            }
            return true;
        }

        void transpose_square(double* x, size_t n) noexcept {
            for (size_t i = 0; i < n; ++i) {
                for (size_t j = i + 1; j < n; ++j) {
                    std::swap(x[i * n + j], x[j * n + i]);
                }
            }
        }
    }

    // ---- svd

    svd::svd(const mdslice<const double, 2>& a, bool full) {
        tracked_ptr<detail::SvdState> s = make_tracked<detail::SvdState>();
        const size_t m = a.extent(0);
        const size_t n = a.extent(1);
        s->m = m;
        s->n = n;
        const bool wide = m < n;
        const size_t M = wide ? n : m;   // W = A or Aᵀ, M ≥ N
        const size_t N = wide ? m : n;
        matrix W = detail::copy_of(wide ? a.transposed() : a);
        if (N == 0) {
            s->ok = true;
            s->sigma = vector<double>();
            const size_t ur = full ? m : m;
            const size_t vr = full ? n : n;
            s->u = full ? matrix::identity(m) : matrix(ur, 0);
            s->v = full ? matrix::identity(n) : matrix(vr, 0);
            _s = s;
            return;
        }
        double* w = W.data();
        std::vector<double> d(N), e(N), tauq(N), taup(N), scratch(std::max(M, N));
        for (size_t k = 0; k < N; ++k) {
            double beta = 0;
            tauq[k] = detail::householder(w + k * N + k, M - k, ptrdiff_t(N), beta);
            d[k] = beta;
            detail::reflect_rows(w + k * N + k + 1, ptrdiff_t(N), M - k, N - k - 1, w + k * N + k, ptrdiff_t(N), tauq[k], scratch.data());
            if (k + 1 < N) {
                taup[k] = detail::householder(w + k * N + k + 1, N - k - 1, 1, beta);
                e[k] = beta;
                detail::reflect_columns(w + (k + 1) * N + k + 1, ptrdiff_t(N), M - k - 1, N - k - 1, w + k * N + k + 1, taup[k]);
            }
        }
        // Uᵀ (ucols × M) = Eᵀ H_{N-1} ⋯ H_0 and Vᵀ = P_{N-2} ⋯ P_0, each
        // reflection applied from the right to the rows of an identity (rows
        // above k are still e_i there, untouched): the rotations of the QR
        // iteration then act on contiguous rows
        const size_t ucols = full ? M : N;
        matrix ut(ucols, M);
        matrix vt(N, N);
        double* utp = ut.data();
        double* vtp = vt.data();
        for (size_t i = 0; i < ucols; ++i) {
            utp[i * M + i] = 1.0;
        }
        for (size_t i = 0; i < N; ++i) {
            vtp[i * N + i] = 1.0;
        }
        for (size_t k = N; k-- > 0;) {
            scratch[0] = 1.0;
            for (size_t i = 1; i < M - k; ++i) {
                scratch[i] = w[(k + i) * N + k];
            }
            detail::reflect_columns(utp + k * M + k, ptrdiff_t(M), ucols - k, M - k, scratch.data(), tauq[k]);
        }
        for (size_t k = N - 1; k-- > 0;) {
            detail::reflect_columns(vtp + (k + 1) * N + k + 1, ptrdiff_t(N), N - k - 1, N - k - 1, w + k * N + k + 1, taup[k]);
        }
        s->ok = detail::bidiagonal_svd(d.data(), e.data(), N, utp, M, vtp, N);
        if (!s->ok) {
            std::fill(d.begin(), d.end(), detail::LinalgNaN);
            // why, on the failure path alone: a NaN or an infinity in the
            // matrix, or else the iteration's cap (finite values whose
            // reduction overflowed included)
            s->not_finite = !detail::all_finite(a);
        }
        s->sigma = vector<double>(d.begin(), d.end());
        // V = (Vᵀ)ᵀ in place; U into W's buffer (thin: M × N, W's shape) or
        // Uᵀ transposed in place (full: square)
        detail::transpose_square(vtp, N);
        matrix uw;
        if (full) {
            detail::transpose_square(utp, M);
            uw = std::move(ut);
        } else {
            for (size_t i = 0; i < M; ++i) {
                for (size_t j = 0; j < N; ++j) {
                    w[i * N + j] = utp[j * M + i];
                }
            }
            uw = std::move(W);
        }
        if (wide) {
            // Aᵀ = U' Σ V'ᵀ: A = V' Σ U'ᵀ
            s->u = std::move(vt);
            s->v = std::move(uw);
        } else {
            s->u = std::move(uw);
            s->v = std::move(vt);
        }
        _s = s;
    }

    bool svd::ok() const noexcept {
        return _s->ok;
    }

    const vector<double>& svd::singular_values() const noexcept {
        return _s->sigma;
    }

    const matrix& svd::u() const noexcept {
        return _s->u;
    }

    const matrix& svd::v() const noexcept {
        return _s->v;
    }

    namespace {
        double rank_tolerance(const detail::SvdState& s, double tol) noexcept {
            if (tol >= 0) {
                return tol;
            }
            return s.sigma.empty() ? 0.0 : double(std::max(s.m, s.n)) * detail::LinalgEps * s.sigma[0];
        }
    }

    size_t svd::rank(double tol) const noexcept {
        if (!_s->ok) {
            return 0;
        }
        const double t = rank_tolerance(*_s, tol);
        size_t r = 0;
        while (r < _s->sigma.size() && _s->sigma[r] > t) {
            ++r;
        }
        return r;
    }

    expected<matrix, error> svd::pinv(double tol) const {
        if (!_s->ok) {
            if (_s->not_finite) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "svd::pinv: a NaN or an infinity in the matrix"));
            }
            return unexpected(detail::ErrorAccess::make(errc::no_convergence, "svd::pinv: the SVD did not converge"));
        }
        const size_t m = _s->m;
        const size_t n = _s->n;
        const size_t r = rank(tol);
        // V_r Σ_r⁻¹ (n × r) times U_rᵀ (r × m)
        matrix vs(n, r);
        const matrix& v = _s->v;
        const matrix& u = _s->u;
        for (size_t i = 0; i < n; ++i) {
            for (size_t l = 0; l < r; ++l) {
                vs(i, l) = v(i, l) / _s->sigma[l];
            }
        }
        matrix out = detail::MatrixAccess::make(n, m);
        detail::gemm(n, m, r, 1.0, vs.data(), ptrdiff_t(r), 1, u.data(), 1, ptrdiff_t(u.columns()), out.data(), ptrdiff_t(m), false);
        return out;
    }

    expected<vector<double>, error> svd::solve(span<const double> b, double tol) const {
        const size_t m = _s->m;
        const size_t n = _s->n;
        if (b.size() != m) {
            detail::throw_shape("svd::solve", m, n, b.size(), 1);
        }
        if (!_s->ok) {
            if (_s->not_finite) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "svd::solve: a NaN or an infinity in the matrix"));
            }
            return unexpected(detail::ErrorAccess::make(errc::no_convergence, "svd::solve: the SVD did not converge"));
        }
        const size_t r = rank(tol);
        const matrix& u = _s->u;
        const matrix& v = _s->v;
        std::vector<double> c(r, 0.0);
        const size_t uc = u.columns();
        for (size_t i = 0; i < m; ++i) {
            const double bi = b[i];
            const double* ui = u.data() + i * uc;
            for (size_t l = 0; l < r; ++l) {
                c[l] += ui[l] * bi;
            }
        }
        for (size_t l = 0; l < r; ++l) {
            c[l] /= _s->sigma[l];
        }
        vector<double> x(n);
        const size_t vc = v.columns();
        for (size_t i = 0; i < n; ++i) {
            x[i] = detail::dot(v.data() + i * vc, c.data(), r);
        }
        return x;
    }

    // ---- eigen_symmetric

    eigen_symmetric::eigen_symmetric(const mdslice<const double, 2>& a, bool vectors) {
        const size_t n = a.extent(0);
        if (a.extent(1) != n) {
            detail::throw_not_square("eigen_symmetric", a.extent(0), a.extent(1));
        }
        tracked_ptr<detail::EigenSymmetricState> s = make_tracked<detail::EigenSymmetricState>();
        matrix A = detail::copy_of(a);
        double* x = A.data();
        // the lower triangle mirrored
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = i + 1; j < n; ++j) {
                x[i * n + j] = x[j * n + i];
            }
        }
        std::vector<double> d(n), e(n, 0.0), tau(n, 0.0), v(n), p(n), w(n);
        if (n > 0 && !detail::all_finite(x, n * n)) {
            s->values = vector<double>(n);
            std::fill(s->values.begin(), s->values.end(), detail::LinalgNaN);
            s->vectors = vectors ? matrix(n, n, detail::LinalgNaN) : matrix();
            s->ok = false;
            _s = s;
            return;
        }
        for (size_t k = 0; k + 2 < n; ++k) {
            const size_t m = n - k - 1;
            double beta = 0;
            // the column below the diagonal is the row right of it
            double* row = x + k * n + k + 1;
            tau[k] = detail::householder(row, m, 1, beta);
            d[k] = x[k * n + k];
            e[k] = beta;
            // the column mirrored from the row
            for (size_t i = 0; i < m; ++i) {
                x[(k + 1 + i) * n + k] = i == 0 ? beta : 0.0;
            }
            if (tau[k] == 0) {
                continue;
            }
            v[0] = 1.0;
            for (size_t i = 1; i < m; ++i) {
                v[i] = row[i];
            }
            double* S = x + (k + 1) * n + k + 1;
            // p = tau S v, w = p - (tau/2)(pᵀv) v, S -= v wᵀ + w vᵀ
            double pv = 0;
            for (size_t i = 0; i < m; ++i) {
                p[i] = tau[k] * detail::dot(S + i * n, v.data(), m);
                pv += p[i] * v[i];
            }
            const double kk = 0.5 * tau[k] * pv;
            for (size_t i = 0; i < m; ++i) {
                w[i] = p[i] - kk * v[i];
            }
            for (size_t i = 0; i < m; ++i) {
                double* si = S + i * n;
                detail::axpy(si, w.data(), -v[i], m);
                detail::axpy(si, v.data(), -w[i], m);
            }
        }
        if (n >= 2) {
            d[n - 2] = x[(n - 2) * n + n - 2];
            e[n - 2] = x[(n - 1) * n + n - 2];
        }
        if (n >= 1) {
            d[n - 1] = x[(n - 1) * n + n - 1];
        }
        if (vectors && n > 0) {
            // Q = H_0 ⋯ H_{n-3} formed in place of A, backward: step k
            // writes rows and columns past k, where the reflectors of the
            // steps after it lay, already applied; row k (its own reflector)
            // is not touched. Then Zᵀ = Qᵀ, in place
            x[(n - 1) * n + n - 1] = 1.0;
            for (size_t k = n >= 2 ? n - 2 : 0; k-- > 0;) {
                const size_t c = k + 1;
                const size_t m = n - c;
                x[c * n + c] = 1.0;
                for (size_t j = c + 1; j < n; ++j) {
                    x[c * n + j] = 0.0;
                    x[j * n + c] = 0.0;
                }
                detail::reflect_rows(x + c * n + c, ptrdiff_t(n), m, m, x + k * n + k + 1, 1, tau[k], w.data());
            }
            x[0] = 1.0;
            for (size_t j = 1; j < n; ++j) {
                x[j] = 0.0;
                x[j * n] = 0.0;
            }
            detail::transpose_square(x, n);
        }
        s->ok = detail::tridiagonal_qr(d.data(), e.data(), n, vectors && n > 0 ? x : nullptr);
        if (!s->ok) {
            std::fill(d.begin(), d.end(), detail::LinalgNaN);
        }
        s->values = vector<double>(d.begin(), d.end());
        if (vectors) {
            detail::transpose_square(x, n);
            s->vectors = std::move(A);
        }
        _s = s;
    }

    bool eigen_symmetric::ok() const noexcept {
        return _s->ok;
    }

    const vector<double>& eigen_symmetric::values() const noexcept {
        return _s->values;
    }

    const matrix& eigen_symmetric::vectors() const noexcept {
        return _s->vectors;
    }
}
