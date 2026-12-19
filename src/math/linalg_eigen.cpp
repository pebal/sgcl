//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The general eigenproblem of sgcl/math/linalg.h (DESIGN 627), from Golub
// and Van Loan, Matrix Computations (4th ed.): 7.4 (Householder reduction
// to Hessenberg form), 7.5 (Francis's implicit double-shift QR step,
// deflation, the real Schur form), 7.6.4 (eigenvectors by back
// substitution on the Schur form), 7.5.7 (balancing, Parlett and Reinsch:
// powers of two that make each row and its column of similar norm).
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/linalg.h>
#include <sgcl/math/matrix.h>
#include <src/math/linalg_state.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <limits>
#include <vector>

namespace sgcl::inline v1::math {
    namespace {
        using cd = std::complex<double>;

        // The reflection of 3 (or 2) values: H x = (beta, 0, 0); v = (1, v1, v2)
        struct Reflector {
            double tau = 0, v1 = 0, v2 = 0;
        };

        Reflector reflector(double x, double y, double z, size_t count, double& beta) noexcept {
            double v[3] = {x, y, z};
            Reflector r;
            r.tau = detail::householder(v, count, 1, beta);
            r.v1 = v[1];
            r.v2 = count == 3 ? v[2] : 0.0;
            return r;
        }

        // rows k .. k + count - 1 of H, columns [c0, c1]
        void reflect_left(double* h, size_t n, size_t k, size_t count, const Reflector& r, size_t c0, size_t c1) noexcept {
            if (r.tau == 0) {
                return;
            }
            double* a = h + k * n;
            double* b = a + n;
            double* c = b + n;
            for (size_t j = c0; j <= c1; ++j) {
                double s = a[j] + r.v1 * b[j];
                if (count == 3) {
                    s += r.v2 * c[j];
                }
                s *= r.tau;
                a[j] -= s;
                b[j] -= s * r.v1;
                if (count == 3) {
                    c[j] -= s * r.v2;
                }
            }
        }

        // columns k .. k + count - 1 of x (row length n), rows [r0, r1]
        void reflect_right(double* x, size_t n, size_t k, size_t count, const Reflector& r, size_t r0, size_t r1) noexcept {
            if (r.tau == 0) {
                return;
            }
            for (size_t i = r0; i <= r1; ++i) {
                double* row = x + i * n + k;
                double s = row[0] + r.v1 * row[1];
                if (count == 3) {
                    s += r.v2 * row[2];
                }
                s *= r.tau;
                row[0] -= s;
                row[1] -= s * r.v1;
                if (count == 3) {
                    row[2] -= s * r.v2;
                }
            }
        }

        // Multiplies `count` values `step` apart by 2^k: exact unless a
        // result leaves the normal range (one rounding then, as ldexp)
        void scale_by_power(double* p, size_t count, size_t step, int k) noexcept {
            if (k == 0) {
                return;
            }
            if (k >= -1000 && k <= 1000) {
                const double f = std::ldexp(1.0, k);
                for (size_t i = 0; i < count; ++i) {
                    p[i * step] *= f;
                }
            } else {
                for (size_t i = 0; i < count; ++i) {
                    p[i * step] = std::ldexp(p[i * step], k);
                }
            }
        }

        // Balancing (Parlett and Reinsch 1969; GVL 7.5.7): a similarity
        // D⁻¹ A D, D = diag(2^k_i), that brings each row's and its column's
        // off-diagonal mass together; the eigenvalues are A's, their error
        // bound scales with the smaller norm. Changing k_i by k multiplies the
        // column's 1-norm c by 2^k and the row's r by 2^-k; c·2^k + r·2^-k
        // is least at 4^k = r/c, so k is that exponent rounded. A change is
        // kept when it removes at least 1/16 of c + r, and only within the
        // exponents' range: no entry of the row or column leaves the normal
        // doubles because of it. A sweep with no change ends it (at most 40).
        void balance(double* a, size_t n, std::vector<int>& exps) noexcept {
            exps.assign(n, 0);
            for (int sweep = 0; sweep < 40; ++sweep) {
                bool changed = false;
                for (size_t i = 0; i < n; ++i) {
                    double col = 0, row = 0, colmax = 0, rowmax = 0;
                    for (size_t j = 0; j < n; ++j) {
                        if (j == i) {
                            continue;
                        }
                        const double cv = std::fabs(a[j * n + i]), rv = std::fabs(a[i * n + j]);
                        col += cv;
                        row += rv;
                        colmax = std::max(colmax, cv);
                        rowmax = std::max(rowmax, rv);
                    }
                    if (!(col > 0) || !(row > 0) || !std::isfinite(col + row)) {
                        continue;   // a zero row or column: nothing to balance against
                    }
                    // log2(row / col) without forming the quotient (it may leave the doubles)
                    const int er = std::ilogb(row), ec = std::ilogb(col);
                    const double frac = std::log2(std::scalbn(row, -er) / std::scalbn(col, -ec));
                    int k = int(std::lround((double(er - ec) + frac) * 0.5));
                    // the range: the column's entries times 2^k, the row's times 2^-k
                    const int cm = std::ilogb(colmax), rm = std::ilogb(rowmax);
                    const int top = std::min(1020 - cm, rm + 1020);
                    const int bottom = std::max(-1020 - cm, rm - 1020);
                    if (bottom > top) {
                        continue;
                    }
                    k = std::clamp(k, bottom, top);
                    if (k == 0) {
                        continue;
                    }
                    const double after = std::ldexp(col, k) + std::ldexp(row, -k);
                    if (!(after <= (col + row) * (15.0 / 16.0))) {
                        continue;
                    }
                    // column i up, row i down; the diagonal entry keeps its
                    // value (and, held aside, never passes through 2^±k)
                    const double diag = a[i * n + i];
                    scale_by_power(a + i, n, n, k);
                    scale_by_power(a + i * n, n, 1, -k);
                    a[i * n + i] = diag;
                    exps[i] += k;
                    changed = true;
                }
                if (!changed) {
                    break;
                }
            }
        }

        // x of (T - λ) x = 0 by back substitution: x[start .. top] set,
        // rows start - 1 down to 0 solved; T quasi upper triangular with
        // 2 × 2 blocks where T[i][i-1] ≠ 0. A pivot below `small` taken as
        // small (the vector of a repeated eigenvalue stays finite); the
        // values scaled down when they grow past 1e280
        void back_substitute(const double* t, size_t n, size_t start, size_t top, cd lambda, cd* x, double small) noexcept {
            const double big = 1e280;
            size_t i = start;
            while (i-- > 0) {
                const bool block = i > 0 && t[i * n + i - 1] != 0;
                if (!block) {
                    cd s = 0;
                    for (size_t j = i + 1; j <= top; ++j) {
                        s += t[i * n + j] * x[j];
                    }
                    cd den = t[i * n + i] - lambda;
                    if (std::abs(den) < small) {
                        den = small;
                    }
                    x[i] = -s / den;
                } else {
                    // rows i - 1 and i together
                    const size_t r0 = i - 1, r1 = i;
                    cd s0 = 0, s1 = 0;
                    for (size_t j = i + 1; j <= top; ++j) {
                        s0 += t[r0 * n + j] * x[j];
                        s1 += t[r1 * n + j] * x[j];
                    }
                    const cd a = t[r0 * n + r0] - lambda, b = t[r0 * n + r1];
                    const cd c = t[r1 * n + r0], d = t[r1 * n + r1] - lambda;
                    cd det = a * d - b * c;
                    if (std::abs(det) < small * small) {
                        det = small * small;
                    }
                    x[r0] = (-s0 * d + b * s1) / det;
                    x[r1] = (-a * s1 + c * s0) / det;
                    i = r0;
                }
                const double m = std::max(std::abs(x[i]), std::abs(x[i + 1 <= top ? i + 1 : i]));
                if (m > big) {
                    const double inv = 1.0 / m;
                    for (size_t j = 0; j <= top; ++j) {
                        x[j] *= inv;
                    }
                }
            }
        }
    }

    eigen::eigen(const mdslice<const double, 2>& a, bool vectors) {
        const size_t n = a.extent(0);
        if (a.extent(1) != n) {
            detail::throw_not_square("eigen", a.extent(0), a.extent(1));
        }
        tracked_ptr<detail::EigenState> st = make_tracked<detail::EigenState>();
        st->n = n;
        st->values = vector<cd>(n);
        if (vectors) {
            st->vectors = vector<cd>(n * n);
        }
        _s = st;
        if (n == 0) {
            st->ok = true;
            return;
        }
        matrix hm = detail::copy_of(a);
        double* h = hm.data();
        if (!detail::all_finite(h, n * n)) {
            std::fill(st->values.begin(), st->values.end(), cd(detail::LinalgNaN, 0));
            std::fill(st->vectors.begin(), st->vectors.end(), cd(detail::LinalgNaN, 0));
            return;
        }
        std::vector<int> exps;
        balance(h, n, exps);
        // scaled to a largest magnitude in [1, 2) by a power of two, so that
        // the shifts' products neither overflow nor underflow; by exponent,
        // since a subnormal largest entry has no finite reciprocal
        double amax = 0;
        for (size_t i = 0; i < n * n; ++i) {
            amax = std::max(amax, std::fabs(h[i]));
        }
        int fe = 0;
        if (amax > 0) {
            fe = std::ilogb(amax);
            scale_by_power(h, n * n, 1, -fe);
        }
        // the values of the scaled H kept for the vectors (unscaling may round them into the subnormals)
        std::vector<cd> tvalues(vectors ? n : 0);
        const auto put = [&](size_t i, double re, double im) noexcept {
            st->values[i] = cd(std::ldexp(re, fe), std::ldexp(im, fe));
            if (vectors) {
                tvalues[i] = cd(re, im);
            }
        };
        // Hessenberg: H = Qᵀ A Q, the reflectors kept below the subdiagonal
        std::vector<double> tau(n, 0.0), v(n), w(n);
        for (size_t k = 0; k + 2 < n; ++k) {
            const size_t m = n - k - 1;
            double beta = 0;
            tau[k] = detail::householder(h + (k + 1) * n + k, m, ptrdiff_t(n), beta);
            if (tau[k] == 0) {
                continue;
            }
            detail::reflect_rows(h + (k + 1) * n + k + 1, ptrdiff_t(n), m, m, h + (k + 1) * n + k, ptrdiff_t(n), tau[k], w.data());
            v[0] = 1.0;
            for (size_t i = 1; i < m; ++i) {
                v[i] = h[(k + 1 + i) * n + k];
            }
            detail::reflect_columns(h + k + 1, ptrdiff_t(n), n, m, v.data(), tau[k]);
        }
        std::vector<double> z;
        if (vectors) {
            z.assign(n * n, 0.0);
            for (size_t i = 0; i < n; ++i) {
                z[i * n + i] = 1.0;
            }
            for (size_t k = n >= 2 ? n - 2 : 0; k-- > 0;) {
                const size_t m = n - k - 1;
                detail::reflect_rows(z.data() + (k + 1) * n + k + 1, ptrdiff_t(n), m, m, h + (k + 1) * n + k, ptrdiff_t(n), tau[k], w.data());
            }
        }
        for (size_t i = 2; i < n; ++i) {
            std::fill(h + i * n, h + i * n + i - 1, 0.0);
        }
        // the QR iteration
        double hnorm = 0;
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = i > 0 ? i - 1 : 0; j < n; ++j) {
                hnorm += std::fabs(h[i * n + j]);
            }
        }
        const double eps = detail::LinalgEps;
        const size_t max_steps = 30 * n;
        size_t steps = 0;
        size_t its = 0;
        ptrdiff_t hi = ptrdiff_t(n) - 1;
        bool ok = true;
        while (hi >= 0) {
            const size_t H = size_t(hi);
            size_t l = H;
            while (l > 0) {
                double s = std::fabs(h[(l - 1) * n + l - 1]) + std::fabs(h[l * n + l]);
                if (s == 0) {
                    s = hnorm;
                }
                if (std::fabs(h[l * n + l - 1]) <= eps * s) {
                    h[l * n + l - 1] = 0;
                    break;
                }
                --l;
            }
            if (l == H) {
                put(H, h[H * n + H], 0);
                --hi;
                its = 0;
                continue;
            }
            const size_t c1 = vectors ? n - 1 : H;   // the columns rows are applied over
            const size_t r0 = vectors ? 0 : l;       // the rows columns are applied over
            if (l + 1 == H) {
                const size_t k = H - 1;
                const double p = (h[k * n + k] - h[H * n + H]) * 0.5;
                const double bc = h[k * n + H] * h[H * n + k];
                const double disc = p * p + bc;
                if (disc >= 0) {
                    // real: a rotation makes the block upper triangular
                    const double sq = std::sqrt(disc);
                    const double zz = p + (p >= 0 ? sq : -sq);
                    double u1 = zz, u2 = h[H * n + k];
                    double r = std::hypot(u1, u2);
                    if (r == 0) {
                        u1 = 1;
                        u2 = 0;
                        r = 1;
                    }
                    const double cs = u1 / r, sn = u2 / r;
                    for (size_t j = k; j <= c1; ++j) {
                        const double x1 = h[k * n + j], x2 = h[H * n + j];
                        h[k * n + j] = cs * x1 + sn * x2;
                        h[H * n + j] = cs * x2 - sn * x1;
                    }
                    for (size_t i = r0; i <= H; ++i) {
                        const double x1 = h[i * n + k], x2 = h[i * n + H];
                        h[i * n + k] = cs * x1 + sn * x2;
                        h[i * n + H] = cs * x2 - sn * x1;
                    }
                    if (vectors) {
                        for (size_t i = 0; i < n; ++i) {
                            const double x1 = z[i * n + k], x2 = z[i * n + H];
                            z[i * n + k] = cs * x1 + sn * x2;
                            z[i * n + H] = cs * x2 - sn * x1;
                        }
                    }
                    h[H * n + k] = 0;
                    put(k, h[k * n + k], 0);
                    put(H, h[H * n + H], 0);
                } else {
                    const double re = (h[k * n + k] + h[H * n + H]) * 0.5;
                    const double im = std::sqrt(-disc);
                    put(k, re, im);
                    put(H, re, -im);
                }
                hi -= 2;
                its = 0;
                continue;
            }
            if (++steps > max_steps) {
                ok = false;
                break;
            }
            // The double shift: λ1, λ2 the eigenvalues of the trailing
            // block [[p, q], [u, w]]; the step starts from the first column
            // of (H - λ1)(H - λ2) = H² - (p + w) H + (pw - qu), which is
            //   h10 · ( ((h00 - p)(h00 - w) - qu) / h10 + h01,
            //           (h00 - p) + (h11 - w),
            //           h21 )
            // (expand and regroup): every term a difference of diagonal
            // entries, so a nearly scalar H still gives a column above the
            // rounding (the sum-and-product form cancels to noise there).
            // Only the direction counts, so the factor h10 is dropped.
            // After 10 and 20 steps without a deflation, an exceptional
            // pair instead: both shifts at w plus the size of the last two
            // subdiagonal entries.
            double p = h[(H - 1) * n + H - 1], w = h[H * n + H];
            double qu = h[(H - 1) * n + H] * h[H * n + H - 1];
            ++its;
            if (its == 10 || its == 20) {
                const double off = std::fabs(h[H * n + H - 1]) + std::fabs(h[(H - 1) * n + H - 2]);
                p = w = w + off;
                qu = 0;
            }
            const double h00 = h[l * n + l], h01 = h[l * n + l + 1];
            const double h10 = h[(l + 1) * n + l], h11 = h[(l + 1) * n + l + 1];
            const double h21 = h[(l + 2) * n + l + 1];
            double x = ((h00 - p) * (h00 - w) - qu) / h10 + h01;
            double y = (h00 - p) + (h11 - w);
            double zz = h21;
            for (size_t k = l; k + 2 <= H; ++k) {
                double beta = 0;
                const Reflector r = reflector(x, y, zz, 3, beta);
                const size_t cstart = k > l ? k - 1 : l;
                reflect_left(h, n, k, 3, r, cstart, c1);
                const size_t rend = std::min(k + 3, H);
                reflect_right(h, n, k, 3, r, r0, rend);
                if (vectors) {
                    reflect_right(z.data(), n, k, 3, r, 0, n - 1);
                }
                if (k > l && r.tau != 0) {
                    h[k * n + k - 1] = beta;
                    h[(k + 1) * n + k - 1] = 0;
                    h[(k + 2) * n + k - 1] = 0;
                }
                x = h[(k + 1) * n + k];
                y = h[(k + 2) * n + k];
                if (k + 3 <= H) {
                    zz = h[(k + 3) * n + k];
                }
            }
            {
                const size_t k = H - 1;
                double beta = 0;
                const Reflector r = reflector(x, y, 0, 2, beta);
                reflect_left(h, n, k, 2, r, k > l ? k - 1 : l, c1);
                reflect_right(h, n, k, 2, r, r0, H);
                if (vectors) {
                    reflect_right(z.data(), n, k, 2, r, 0, n - 1);
                }
                if (k > l && r.tau != 0) {
                    h[k * n + k - 1] = beta;
                    h[(k + 1) * n + k - 1] = 0;
                }
            }
            bool finite = true;
            for (size_t i = l; i <= H; ++i) {
                finite = finite && std::isfinite(h[i * n + i]) && std::isfinite(h[i * n + (i > l ? i - 1 : i)]);
            }
            if (!finite) {
                ok = false;
                break;
            }
        }
        // whatever path deflated them: every value and T finite, or no result
        for (size_t i = 0; ok && i < n; ++i) {
            ok = std::isfinite(st->values[i].real()) && std::isfinite(st->values[i].imag());
        }
        ok = ok && detail::all_finite(h, n * n);
        if (!ok) {
            std::fill(st->values.begin(), st->values.end(), cd(detail::LinalgNaN, 0));
            std::fill(st->vectors.begin(), st->vectors.end(), cd(detail::LinalgNaN, 0));
            return;
        }
        st->ok = true;
        if (!vectors) {
            return;
        }
        // the vectors of T by back substitution, then Z X, then D (the balancing)
        double tnorm = 0;
        for (size_t i = 0; i < n * n; ++i) {
            tnorm = std::max(tnorm, std::fabs(h[i]));
        }
        const double small = std::max(eps * tnorm, std::numeric_limits<double>::min());
        // column by column: x of T, then v = Z x (the rows of Z up to the
        // last nonzero of x), then D v; no n × n array besides the result
        std::vector<cd> col(n);
        std::vector<double> cr(n), ci(n);
        cd* out = st->vectors.data();
        for (size_t j = 0; j < n; ++j) {
            const cd lambda = tvalues[j];
            const bool upper_of_pair = lambda.imag() > 0;   // the first of a block's pair
            const bool lower_of_pair = lambda.imag() < 0;
            if (lower_of_pair) {
                // the conjugate of the previous vector, normalized already
                for (size_t i = 0; i < n; ++i) {
                    out[i * n + j] = std::conj(out[i * n + j - 1]);
                }
                continue;
            }
            std::fill(col.begin(), col.end(), cd(0));
            size_t top = j;
            if (upper_of_pair) {
                // the block's own vector: (B - λ) y = 0 for B of rows j, j + 1
                const double a11 = h[j * n + j], a12 = h[j * n + j + 1];
                const double a21 = h[(j + 1) * n + j], a22 = h[(j + 1) * n + j + 1];
                const cd y1a = a12, y2a = lambda - a11;
                const cd y1b = lambda - a22, y2b = a21;
                if (std::abs(y1a) + std::abs(y2a) >= std::abs(y1b) + std::abs(y2b)) {
                    col[j] = y1a;
                    col[j + 1] = y2a;
                } else {
                    col[j] = y1b;
                    col[j + 1] = y2b;
                }
                top = j + 1;
            } else {
                col[j] = 1.0;
            }
            back_substitute(h, n, j, top, lambda, col.data(), small);
            for (size_t q = 0; q <= top; ++q) {
                cr[q] = col[q].real();
                ci[q] = col[q].imag();
            }
            // v = Z x, then D v: D's exponents may span past the doubles, so
            // the components are brought to the largest one's exponent first
            int emax = std::numeric_limits<int>::min();
            for (size_t i = 0; i < n; ++i) {
                const double* zi = z.data() + i * n;
                const cd c(detail::dot(zi, cr.data(), top + 1), upper_of_pair ? detail::dot(zi, ci.data(), top + 1) : 0.0);
                out[i * n + j] = c;
                const double m = std::max(std::fabs(c.real()), std::fabs(c.imag()));
                if (m > 0) {
                    emax = std::max(emax, std::ilogb(m) + exps[i]);
                }
            }
            if (emax == std::numeric_limits<int>::min()) {
                continue;
            }
            double bigm = 0;
            size_t big = 0;
            for (size_t i = 0; i < n; ++i) {
                const int e = exps[i] - emax;
                const cd c(std::ldexp(out[i * n + j].real(), e), std::ldexp(out[i * n + j].imag(), e));
                out[i * n + j] = c;
                const double m = std::abs(c);
                if (m > bigm) {
                    bigm = m;
                    big = i;
                }
            }
            // unit 2-norm, the largest component real and positive (LAPACK's choice)
            double ss = 0;
            const double ib = 1.0 / bigm;
            for (size_t i = 0; i < n; ++i) {
                ss += std::norm(out[i * n + j] * ib);
            }
            const double nn = bigm * std::sqrt(ss);
            const cd phase = std::conj(out[big * n + j]) * (ib / nn);
            for (size_t i = 0; i < n; ++i) {
                out[i * n + j] *= phase;
            }
            out[big * n + j] = cd(bigm / nn, 0);
        }
    }

    bool eigen::ok() const noexcept {
        return _s->ok;
    }

    const vector<std::complex<double>>& eigen::values() const noexcept {
        return _s->values;
    }

    mdslice<const std::complex<double>, 2> eigen::vectors() const noexcept {
        const size_t n = _s->vectors.empty() ? 0 : _s->n;
        return mdslice<const std::complex<double>, 2>(_s->vectors.as_slice(), {n, n});
    }
}
