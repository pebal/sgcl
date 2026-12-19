//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The kernels of sgcl/math/linalg.h (DESIGN 627): the matrix product,
// dot products, triangular solves of many right-hand sides, Householder
// reflections.
//
// The product (gemm) follows the layered scheme of the literature (Goto and
// van de Geijn, "Anatomy of high-performance matrix multiplication", 2008):
// B is packed KC rows at a time into panels of NR columns, A into panels of
// MR rows, and a micro-kernel keeps an MR × NR block of C in registers
// while it runs over the KC products of a panel pair. On arm64 the kernel
// holds 6 × 8 doubles in 24 NEON registers and multiplies with FMA by lane;
// elsewhere it is the same loops in plain C++ for the compiler to
// vectorize. Tiles at the edges are computed whole over zero padding and
// only their part inside C is written.
#include <src/math/linalg_state.h>

#include <sgcl/async/parallel.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/mdspan.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <string>

#if defined(__aarch64__) && defined(__ARM_NEON) && !defined(SGCL_MATH_PORTABLE)
#include <arm_neon.h>
#define SGCL_LINALG_NEON 1
#endif

namespace sgcl::inline v1::math::detail {
    namespace {
        constexpr size_t MR = 6;      // rows of the register block
        constexpr size_t NR = 8;      // columns of the register block
        constexpr size_t KC = 256;    // products per packed panel pair
        constexpr size_t MC = 96;     // rows of A per block (a multiple of MR)
        constexpr size_t NC = 256;    // columns of B per packed block (a multiple of NR)

        // Below this many multiply-adds the packing costs more than it
        // saves: the plain loops
        constexpr size_t SmallProduct = 4096;

        // From this many multiply-adds on the work is split over the
        // scheduler's workers (DESIGN 627: 128³)
        constexpr size_t ParallelProduct = size_t(1) << 21;

        // The MR × NR block of C: acc = Ap · Bp over kc products; C = alpha ·
        // acc (overwrite) or C += alpha · acc
        SGCL_INLINE_HOT void kernel(size_t kc, const double* __restrict ap, const double* __restrict bp, double* __restrict c,
                                    ptrdiff_t ldc, double alpha, bool overwrite) noexcept {
#if defined(SGCL_LINALG_NEON)
            float64x2_t c00 = vdupq_n_f64(0), c01 = c00, c02 = c00, c03 = c00;
            float64x2_t c10 = c00, c11 = c00, c12 = c00, c13 = c00;
            float64x2_t c20 = c00, c21 = c00, c22 = c00, c23 = c00;
            float64x2_t c30 = c00, c31 = c00, c32 = c00, c33 = c00;
            float64x2_t c40 = c00, c41 = c00, c42 = c00, c43 = c00;
            float64x2_t c50 = c00, c51 = c00, c52 = c00, c53 = c00;
            for (size_t p = 0; p < kc; ++p) {
                const float64x2_t b0 = vld1q_f64(bp);
                const float64x2_t b1 = vld1q_f64(bp + 2);
                const float64x2_t b2 = vld1q_f64(bp + 4);
                const float64x2_t b3 = vld1q_f64(bp + 6);
                const float64x2_t a01 = vld1q_f64(ap);
                const float64x2_t a23 = vld1q_f64(ap + 2);
                const float64x2_t a45 = vld1q_f64(ap + 4);
                c00 = vfmaq_laneq_f64(c00, b0, a01, 0);
                c01 = vfmaq_laneq_f64(c01, b1, a01, 0);
                c02 = vfmaq_laneq_f64(c02, b2, a01, 0);
                c03 = vfmaq_laneq_f64(c03, b3, a01, 0);
                c10 = vfmaq_laneq_f64(c10, b0, a01, 1);
                c11 = vfmaq_laneq_f64(c11, b1, a01, 1);
                c12 = vfmaq_laneq_f64(c12, b2, a01, 1);
                c13 = vfmaq_laneq_f64(c13, b3, a01, 1);
                c20 = vfmaq_laneq_f64(c20, b0, a23, 0);
                c21 = vfmaq_laneq_f64(c21, b1, a23, 0);
                c22 = vfmaq_laneq_f64(c22, b2, a23, 0);
                c23 = vfmaq_laneq_f64(c23, b3, a23, 0);
                c30 = vfmaq_laneq_f64(c30, b0, a23, 1);
                c31 = vfmaq_laneq_f64(c31, b1, a23, 1);
                c32 = vfmaq_laneq_f64(c32, b2, a23, 1);
                c33 = vfmaq_laneq_f64(c33, b3, a23, 1);
                c40 = vfmaq_laneq_f64(c40, b0, a45, 0);
                c41 = vfmaq_laneq_f64(c41, b1, a45, 0);
                c42 = vfmaq_laneq_f64(c42, b2, a45, 0);
                c43 = vfmaq_laneq_f64(c43, b3, a45, 0);
                c50 = vfmaq_laneq_f64(c50, b0, a45, 1);
                c51 = vfmaq_laneq_f64(c51, b1, a45, 1);
                c52 = vfmaq_laneq_f64(c52, b2, a45, 1);
                c53 = vfmaq_laneq_f64(c53, b3, a45, 1);
                ap += MR;
                bp += NR;
            }
            const float64x2_t al = vdupq_n_f64(alpha);
            auto row = [&](double* r, float64x2_t x0, float64x2_t x1, float64x2_t x2, float64x2_t x3) {
                if (overwrite) {
                    vst1q_f64(r, vmulq_f64(x0, al));
                    vst1q_f64(r + 2, vmulq_f64(x1, al));
                    vst1q_f64(r + 4, vmulq_f64(x2, al));
                    vst1q_f64(r + 6, vmulq_f64(x3, al));
                } else {
                    vst1q_f64(r, vfmaq_f64(vld1q_f64(r), x0, al));
                    vst1q_f64(r + 2, vfmaq_f64(vld1q_f64(r + 2), x1, al));
                    vst1q_f64(r + 4, vfmaq_f64(vld1q_f64(r + 4), x2, al));
                    vst1q_f64(r + 6, vfmaq_f64(vld1q_f64(r + 6), x3, al));
                }
            };
            row(c, c00, c01, c02, c03);
            row(c + ldc, c10, c11, c12, c13);
            row(c + 2 * ldc, c20, c21, c22, c23);
            row(c + 3 * ldc, c30, c31, c32, c33);
            row(c + 4 * ldc, c40, c41, c42, c43);
            row(c + 5 * ldc, c50, c51, c52, c53);
#else
            double acc[MR][NR] = {};
            for (size_t p = 0; p < kc; ++p) {
                for (size_t i = 0; i < MR; ++i) {
                    const double a = ap[i];
                    for (size_t j = 0; j < NR; ++j) {
                        acc[i][j] += a * bp[j];
                    }
                }
                ap += MR;
                bp += NR;
            }
            for (size_t i = 0; i < MR; ++i) {
                double* r = c + ptrdiff_t(i) * ldc;
                for (size_t j = 0; j < NR; ++j) {
                    r[j] = overwrite ? alpha * acc[i][j] : r[j] + alpha * acc[i][j];
                }
            }
#endif
        }

        // Rows [i0, i0 + mc) of A, products [p0, p0 + kc), into panels of MR
        // rows: panel q holds, product by product, the MR values of its rows
        // (zeros past m)
        void pack_a(double* out, const double* a, ptrdiff_t rs, ptrdiff_t cs, size_t i0, size_t mc, size_t m, size_t p0, size_t kc) noexcept {
            for (size_t q = 0; q < mc; q += MR) {
                const size_t rows = std::min(MR, m - (i0 + q));
                const double* base = a + ptrdiff_t(i0 + q) * rs + ptrdiff_t(p0) * cs;
                if (rows == MR) {
                    for (size_t p = 0; p < kc; ++p) {
                        const double* col = base + ptrdiff_t(p) * cs;
                        for (size_t r = 0; r < MR; ++r) {
                            out[r] = col[ptrdiff_t(r) * rs];
                        }
                        out += MR;
                    }
                } else {
                    for (size_t p = 0; p < kc; ++p) {
                        const double* col = base + ptrdiff_t(p) * cs;
                        size_t r = 0;
                        for (; r < rows; ++r) {
                            out[r] = col[ptrdiff_t(r) * rs];
                        }
                        for (; r < MR; ++r) {
                            out[r] = 0;
                        }
                        out += MR;
                    }
                }
            }
        }

        // Products [p0, p0 + kc) of columns [j0, j0 + nc) of B into panels
        // of NR columns (zeros past n)
        void pack_b(double* out, const double* b, ptrdiff_t rs, ptrdiff_t cs, size_t p0, size_t kc, size_t j0, size_t nc, size_t n) noexcept {
            for (size_t q = 0; q < nc; q += NR) {
                const size_t cols = std::min(NR, n - (j0 + q));
                const double* base = b + ptrdiff_t(p0) * rs + ptrdiff_t(j0 + q) * cs;
                if (cols == NR && cs == 1) {
                    for (size_t p = 0; p < kc; ++p) {
                        std::memcpy(out, base + ptrdiff_t(p) * rs, NR * sizeof(double));
                        out += NR;
                    }
                } else {
                    for (size_t p = 0; p < kc; ++p) {
                        const double* row = base + ptrdiff_t(p) * rs;
                        size_t j = 0;
                        for (; j < cols; ++j) {
                            out[j] = row[ptrdiff_t(j) * cs];
                        }
                        for (; j < NR; ++j) {
                            out[j] = 0;
                        }
                        out += NR;
                    }
                }
            }
        }

        // The tiles of rows [i0, i0 + mc) and the packed columns [q0, q1) of
        // a packed block (q in panels of NR) of C
        void tiles(size_t kc, const double* ap, size_t i0, size_t mc, size_t m, const double* bp, size_t q0, size_t q1, size_t j0, size_t n,
                   double* c, ptrdiff_t ldc, double alpha, bool overwrite) noexcept {
            alignas(16) double tile[MR * NR];
            for (size_t q = q0; q < q1; ++q) {
                const size_t jj = j0 + q * NR;
                const size_t cols = std::min(NR, n - jj);
                const double* bq = bp + q * NR * kc;
                for (size_t r = 0; r < mc; r += MR) {
                    const size_t ii = i0 + r;
                    const size_t rows = std::min(MR, m - ii);
                    const double* ar = ap + r * kc;
                    double* cc = c + ptrdiff_t(ii) * ldc + ptrdiff_t(jj);
                    if (rows == MR && cols == NR) {
                        kernel(kc, ar, bq, cc, ldc, alpha, overwrite);
                    } else {
                        kernel(kc, ar, bq, tile, NR, 1.0, true);
                        for (size_t i = 0; i < rows; ++i) {
                            double* out = cc + ptrdiff_t(i) * ldc;
                            for (size_t j = 0; j < cols; ++j) {
                                out[j] = overwrite ? alpha * tile[i * NR + j] : out[j] + alpha * tile[i * NR + j];
                            }
                        }
                    }
                }
            }
        }

        void small_gemm(size_t m, size_t n, size_t k, double alpha, const double* a, ptrdiff_t a_rs, ptrdiff_t a_cs, const double* b,
                        ptrdiff_t b_rs, ptrdiff_t b_cs, double* c, ptrdiff_t ldc, bool accumulate) noexcept {
            double row[64];
            for (size_t i = 0; i < m; ++i) {
                double* ci = c + ptrdiff_t(i) * ldc;
                for (size_t j0 = 0; j0 < n; j0 += 64) {
                    const size_t w = std::min<size_t>(64, n - j0);
                    for (size_t j = 0; j < w; ++j) {
                        row[j] = 0;
                    }
                    for (size_t p = 0; p < k; ++p) {
                        const double aip = a[ptrdiff_t(i) * a_rs + ptrdiff_t(p) * a_cs];
                        const double* bp = b + ptrdiff_t(p) * b_rs + ptrdiff_t(j0) * b_cs;
                        if (b_cs == 1) {
                            for (size_t j = 0; j < w; ++j) {
                                row[j] += aip * bp[j];
                            }
                        } else {
                            for (size_t j = 0; j < w; ++j) {
                                row[j] += aip * bp[ptrdiff_t(j) * b_cs];
                            }
                        }
                    }
                    for (size_t j = 0; j < w; ++j) {
                        ci[j0 + j] = accumulate ? ci[j0 + j] + alpha * row[j] : alpha * row[j];
                    }
                }
            }
        }

        size_t round_up(size_t x, size_t to) noexcept {
            return (x + to - 1) / to * to;
        }
    }

    void gemm(size_t m, size_t n, size_t k, double alpha, const double* a, ptrdiff_t a_rs, ptrdiff_t a_cs, const double* b,
              ptrdiff_t b_rs, ptrdiff_t b_cs, double* c, ptrdiff_t ldc, bool accumulate, bool parallel) {
        if (m == 0 || n == 0) {
            return;
        }
        if (k == 0) {
            if (!accumulate) {
                for (size_t i = 0; i < m; ++i) {
                    std::fill_n(c + ptrdiff_t(i) * ldc, n, 0.0);
                }
            }
            return;
        }
        const double work = double(m) * double(n) * double(k);
        if (work < double(SmallProduct)) {
            small_gemm(m, n, k, alpha, a, a_rs, a_cs, b, b_rs, b_cs, c, ldc, accumulate);
            return;
        }
        const bool split = parallel && work >= double(ParallelProduct);
        const size_t nc_max = std::min(NC, round_up(n, NR));
        const size_t kc_max = std::min(KC, k);
        const size_t m_blocks = (m + MC - 1) / MC;
        // A's packed blocks: one at a time unsplit; split over many row
        // blocks (32 or more: a task per row block, over all the panels)
        // each lane packs its own block into its own MC × KC buffer, so the
        // packed A is the lanes' blocks whatever the rows (192 KB a lane);
        // split over fewer row blocks (tasks of a row block and a run of
        // panels, several reading one block) A is packed whole, at most 31
        // blocks
        const bool per_lane = split && m_blocks >= 32;
        const unsigned lanes = per_lane ? unsigned(std::min<size_t>(m_blocks, std::max(1u, async::detail::parallel_lanes({})))) : 1;
        const size_t a_size = (!split ? MC : per_lane ? size_t(lanes) * MC : m_blocks * MC) * kc_max;
        std::unique_ptr<double[]> bp(new double[nc_max * kc_max]);
        std::unique_ptr<double[]> ap(new double[a_size]);
        for (size_t j0 = 0; j0 < n; j0 += NC) {
            const size_t nc = std::min(NC, n - j0);
            const size_t panels = (nc + NR - 1) / NR;
            for (size_t p0 = 0; p0 < k; p0 += KC) {
                const size_t kc = std::min(KC, k - p0);
                const bool overwrite = !accumulate && p0 == 0;
                pack_b(bp.get(), b, b_rs, b_cs, p0, kc, j0, nc, n);
                if (!split) {
                    for (size_t i0 = 0; i0 < m; i0 += MC) {
                        const size_t mc = std::min(MC, m - i0);
                        pack_a(ap.get(), a, a_rs, a_cs, i0, mc, m, p0, kc);
                        tiles(kc, ap.get(), i0, mc, m, bp.get(), 0, panels, j0, n, c, ldc, alpha, overwrite);
                    }
                    continue;
                }
                double* apk = ap.get();
                const double* bpk = bp.get();
                if (per_lane) {
                    async::parallel_for(
                        m_blocks,
                        [&](size_t blk, unsigned lane) noexcept {
                            double* mine = apk + size_t(lane) * MC * kc;
                            const size_t i0 = blk * MC;
                            const size_t mc = std::min(MC, m - i0);
                            pack_a(mine, a, a_rs, a_cs, i0, mc, m, p0, kc);
                            tiles(kc, mine, i0, mc, m, bpk, 0, panels, j0, n, c, ldc, alpha, overwrite);
                        },
                        async::parallel_options{.lanes = lanes});
                    continue;
                }
                async::parallel_for(m_blocks, [&](size_t blk) noexcept {
                    const size_t i0 = blk * MC;
                    pack_a(apk + blk * MC * kc, a, a_rs, a_cs, i0, std::min(MC, m - i0), m, p0, kc);
                });
                // tasks of a row block and a run of panels: enough of them
                // for the workers when A has few rows
                const size_t chunk = std::max<size_t>(1, std::min(panels, (panels * m_blocks + 31) / 32));
                const size_t chunks = (panels + chunk - 1) / chunk;
                async::parallel_for(m_blocks * chunks, [&](size_t t) noexcept {
                    const size_t blk = t / chunks;
                    const size_t q0 = (t % chunks) * chunk;
                    const size_t i0 = blk * MC;
                    tiles(kc, apk + blk * MC * kc, i0, std::min(MC, m - i0), m, bpk, q0, std::min(panels, q0 + chunk), j0, n, c, ldc,
                          alpha, overwrite);
                });
            }
        }
    }

    double dot(const double* a, const double* b, size_t n) noexcept {
        size_t i = 0;
#if defined(SGCL_LINALG_NEON)
        float64x2_t s0 = vdupq_n_f64(0), s1 = s0, s2 = s0, s3 = s0;
        for (; i + 8 <= n; i += 8) {
            s0 = vfmaq_f64(s0, vld1q_f64(a + i), vld1q_f64(b + i));
            s1 = vfmaq_f64(s1, vld1q_f64(a + i + 2), vld1q_f64(b + i + 2));
            s2 = vfmaq_f64(s2, vld1q_f64(a + i + 4), vld1q_f64(b + i + 4));
            s3 = vfmaq_f64(s3, vld1q_f64(a + i + 6), vld1q_f64(b + i + 6));
        }
        for (; i + 2 <= n; i += 2) {
            s0 = vfmaq_f64(s0, vld1q_f64(a + i), vld1q_f64(b + i));
        }
        double s = vaddvq_f64(vaddq_f64(vaddq_f64(s0, s1), vaddq_f64(s2, s3)));
#else
        double s0 = 0, s1 = 0, s2 = 0, s3 = 0;
        for (; i + 4 <= n; i += 4) {
            s0 += a[i] * b[i];
            s1 += a[i + 1] * b[i + 1];
            s2 += a[i + 2] * b[i + 2];
            s3 += a[i + 3] * b[i + 3];
        }
        double s = (s0 + s1) + (s2 + s3);
#endif
        for (; i < n; ++i) {
            s += a[i] * b[i];
        }
        return s;
    }

    void axpy(double* y, const double* x, double s, size_t n) noexcept {
        for (size_t i = 0; i < n; ++i) {
            y[i] += s * x[i];
        }
    }

    double norm2(const double* x, size_t n, ptrdiff_t stride) noexcept {
        // Two passes: the largest magnitude, then the sum of the squares of
        // the values over it (Blue's idea without its thresholds)
        double big = 0;
        bool nan = false;
        for (size_t i = 0; i < n; ++i) {
            const double v = std::fabs(x[ptrdiff_t(i) * stride]);
            nan |= v != v;
            big = v > big ? v : big;
        }
        if (nan) {
            return LinalgNaN;
        }
        if (big == 0 || std::isinf(big)) {
            return big;
        }
        // a power of two near the largest: the scaling exact; in two
        // factors where one would leave the doubles (subnormal values)
        const int e = std::ilogb(big);
        const double s1 = std::ldexp(1.0, -e / 2);
        const double s2 = std::ldexp(1.0, -e + e / 2);
        double s = 0;
        if (e > -1000 && e < 1000) {
            const double scale = s1 * s2;
            for (size_t i = 0; i < n; ++i) {
                const double v = x[ptrdiff_t(i) * stride] * scale;
                s += v * v;
            }
        } else {
            for (size_t i = 0; i < n; ++i) {
                const double v = x[ptrdiff_t(i) * stride] * s1 * s2;
                s += v * v;
            }
        }
        return std::ldexp(std::sqrt(s), e);
    }

    namespace {
        constexpr size_t TrsmBlock = 64;
    }

    void trsm_lower_unit(size_t n, size_t r, const double* l, ptrdiff_t ldl, double* x, ptrdiff_t ldx) {
        for (size_t i0 = 0; i0 < n; i0 += TrsmBlock) {
            const size_t ib = std::min(TrsmBlock, n - i0);
            if (i0 > 0) {
                // X[i0 .. i0 + ib) -= L[i0 .., 0 .. i0) X[0 .. i0)
                gemm(ib, r, i0, -1.0, l + ptrdiff_t(i0) * ldl, ldl, 1, x, ldx, 1, x + ptrdiff_t(i0) * ldx, ldx, true);
            }
            for (size_t i = i0 + 1; i < i0 + ib; ++i) {
                double* xi = x + ptrdiff_t(i) * ldx;
                const double* li = l + ptrdiff_t(i) * ldl;
                for (size_t p = i0; p < i; ++p) {
                    axpy(xi, x + ptrdiff_t(p) * ldx, -li[p], r);
                }
            }
        }
    }

    namespace {
        // x /= d: by the reciprocal while it is a double (|d| >= the least
        // normal), else by division (a subnormal pivot's reciprocal is inf)
        SGCL_INLINE_HOT void divide_row(double* x, size_t r, double d) noexcept {
            if (std::fabs(d) >= std::numeric_limits<double>::min()) {
                const double inv = 1.0 / d;
                for (size_t j = 0; j < r; ++j) {
                    x[j] *= inv;
                }
            } else {
                for (size_t j = 0; j < r; ++j) {
                    x[j] /= d;
                }
            }
        }
    }

    void trsm_lower(size_t n, size_t r, const double* l, ptrdiff_t ldl, double* x, ptrdiff_t ldx) {
        for (size_t i0 = 0; i0 < n; i0 += TrsmBlock) {
            const size_t ib = std::min(TrsmBlock, n - i0);
            if (i0 > 0) {
                gemm(ib, r, i0, -1.0, l + ptrdiff_t(i0) * ldl, ldl, 1, x, ldx, 1, x + ptrdiff_t(i0) * ldx, ldx, true);
            }
            for (size_t i = i0; i < i0 + ib; ++i) {
                double* xi = x + ptrdiff_t(i) * ldx;
                const double* li = l + ptrdiff_t(i) * ldl;
                for (size_t p = i0; p < i; ++p) {
                    axpy(xi, x + ptrdiff_t(p) * ldx, -li[p], r);
                }
                divide_row(xi, r, li[i]);
            }
        }
    }

    void trsm_upper(size_t n, size_t r, const double* u, ptrdiff_t ldu, double* x, ptrdiff_t ldx) {
        // blocks from the bottom up
        size_t end = n;
        while (end > 0) {
            const size_t ib = std::min(TrsmBlock, end);
            const size_t i0 = end - ib;
            if (end < n) {
                // X[i0 .. end) -= U[i0 .. end, end .. n) X[end .. n)
                gemm(ib, r, n - end, -1.0, u + ptrdiff_t(i0) * ldu + ptrdiff_t(end), ldu, 1, x + ptrdiff_t(end) * ldx, ldx, 1,
                     x + ptrdiff_t(i0) * ldx, ldx, true);
            }
            for (size_t i = end; i-- > i0;) {
                double* xi = x + ptrdiff_t(i) * ldx;
                const double* ui = u + ptrdiff_t(i) * ldu;
                for (size_t p = i + 1; p < end; ++p) {
                    axpy(xi, x + ptrdiff_t(p) * ldx, -ui[p], r);
                }
                divide_row(xi, r, ui[i]);
            }
            end = i0;
        }
    }

    void trsm_lower_transposed(size_t n, size_t r, const double* l, ptrdiff_t ldl, double* x, ptrdiff_t ldx) {
        // Lᵀ upper: (Lᵀ)[i][p] = L[p][i]
        size_t end = n;
        while (end > 0) {
            const size_t ib = std::min(TrsmBlock, end);
            const size_t i0 = end - ib;
            if (end < n) {
                // X[i0 .. end) -= Lᵀ[i0 .. end, end .. n) X[end .. n): element (i, p) = L[end + p][i0 + i]
                gemm(ib, r, n - end, -1.0, l + ptrdiff_t(end) * ldl + ptrdiff_t(i0), 1, ldl, x + ptrdiff_t(end) * ldx, ldx, 1,
                     x + ptrdiff_t(i0) * ldx, ldx, true);
            }
            for (size_t i = end; i-- > i0;) {
                double* xi = x + ptrdiff_t(i) * ldx;
                for (size_t p = i + 1; p < end; ++p) {
                    axpy(xi, x + ptrdiff_t(p) * ldx, -l[ptrdiff_t(p) * ldl + ptrdiff_t(i)], r);
                }
                divide_row(xi, r, l[ptrdiff_t(i) * ldl + ptrdiff_t(i)]);
            }
            end = i0;
        }
    }

    double householder(double* x, size_t n, ptrdiff_t stride, double& beta) noexcept {
        const double alpha = x[0];
        if (n <= 1) {
            beta = alpha;
            return 0;
        }
        const double sigma = norm2(x + stride, n - 1, stride);
        if (sigma == 0) {
            beta = alpha;
            return 0;
        }
        // beta = -sign(alpha) · ‖x‖, the hypotenuse scaled
        const double h = std::hypot(alpha, sigma);
        beta = alpha >= 0 ? -h : h;
        const double tau = (beta - alpha) / beta;
        // v = x / (alpha - beta); |alpha - beta| >= every |x_i|, so for a
        // divisor near the subnormals (its reciprocal past the doubles) both
        // are raised by 2^1000 first: exact, and nothing leaves the range
        const double d = alpha - beta;
        if (std::fabs(d) >= 0x1p-960) {
            const double s = 1.0 / d;
            for (size_t i = 1; i < n; ++i) {
                x[ptrdiff_t(i) * stride] *= s;
            }
        } else {
            const double s = 1.0 / (d * 0x1p1000);
            for (size_t i = 1; i < n; ++i) {
                x[ptrdiff_t(i) * stride] = (x[ptrdiff_t(i) * stride] * 0x1p1000) * s;
            }
        }
        x[0] = beta;
        return tau;
    }

    void reflect_rows(double* c, ptrdiff_t ld, size_t rows, size_t cols, const double* v, ptrdiff_t stride, double tau, double* w) noexcept {
        if (tau == 0 || rows == 0 || cols == 0) {
            return;
        }
        // w = vᵀ C (v[0] = 1), then C -= tau v wᵀ
        std::copy_n(c, cols, w);
        for (size_t i = 1; i < rows; ++i) {
            axpy(w, c + ptrdiff_t(i) * ld, v[ptrdiff_t(i) * stride], cols);
        }
        axpy(c, w, -tau, cols);
        for (size_t i = 1; i < rows; ++i) {
            axpy(c + ptrdiff_t(i) * ld, w, -tau * v[ptrdiff_t(i) * stride], cols);
        }
    }

    void reflect_columns(double* c, ptrdiff_t ld, size_t rows, size_t cols, const double* v, double tau) noexcept {
        if (tau == 0 || cols == 0) {
            return;
        }
        for (size_t i = 0; i < rows; ++i) {
            double* row = c + ptrdiff_t(i) * ld;
            const double s = row[0] + dot(row + 1, v + 1, cols - 1);
            row[0] -= tau * s;
            axpy(row + 1, v + 1, -tau * s, cols - 1);
        }
    }

    void throw_shape(const char* what, size_t r1, size_t c1, size_t r2, size_t c2) {
        throw invalid_argument(std::string("sgcl::math::") + what + ": shapes " + std::to_string(r1) + "x" + std::to_string(c1) + " and " +
                               std::to_string(r2) + "x" + std::to_string(c2) + " do not fit");
    }

    void throw_not_square(const char* what, size_t r, size_t c) {
        throw invalid_argument(std::string("sgcl::math::") + what + ": a square matrix needed, not " + std::to_string(r) + "x" +
                               std::to_string(c));
    }

    bool all_finite(const double* x, size_t n) noexcept {
        // x - x is 0 for a finite value and NaN otherwise: one test at the end
        double s = 0;
        for (size_t i = 0; i < n; ++i) {
            s += x[i] - x[i];
        }
        return s == 0;
    }

    bool all_finite(const mdslice<const double, 2>& a) noexcept {
        for (size_t i = 0; i < a.extent(0); ++i) {
            for (size_t j = 0; j < a.extent(1); ++j) {
                if (!std::isfinite(a(i, j))) {
                    return false;
                }
            }
        }
        return true;
    }
}
