//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/codec/detail/simd.h>
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>

#include <src/codec/detail/jpeg_idct.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

// The reduced IDCTs of a scaled decoding (decode_options::max_size): a block
// of 8 × 8 coefficients to nw × nh samples, each 8, 4, 2 or 1. Each sample is
// the mean of the 8 / n × 8 / n samples T.81's A.3.3 gives over its place:
// that mean, a linear form of the 64 coefficients, taken through a table of
// the averaged cosines (13 bits) per axis, the sums exact in 64 bits, rounded
// once. n = 1 is the DC alone (every other cosine averages to zero over the
// block), as libjpeg has it; 2 and 4 the full IDCT's samples box-filtered
// (before they are clamped), within a few levels of libjpeg-turbo's reduced
// IDCTs, whose sums are its own. On arm64 the sizes of 2 and 4 go through
// NEON in floats (exact cosines rather than 13-bit ones: a level apart from
// the integer road in about 1.4% of the samples); a block of its DC alone is
// its one value on every road.
namespace sgcl::inline v1::codec::detail {
    // [n][x][u]: C(u)/2 times the mean of cos((2 x' + 1) u pi / 16) over the
    // m = 8 / n samples x' = m x ... m x + m - 1, times 2^13, for n of 1, 2,
    // 4, 8
    struct ScaledIdctTables {
        int32_t k[4][8][8];
    };

    SGCL_API const ScaledIdctTables& scaled_idct_tables() noexcept;

    SGCL_INLINE_HOT unsigned scaled_index(unsigned n) noexcept {
        return n == 1 ? 0 : n == 2 ? 1 : n == 4 ? 2 : 3;
    }

#if SGCL_CODEC_NEON
    // The same averaged cosines as floats (not rounded to 13 bits): [n][x][u]
    // and turned, [n][u][x] for x < 4 (0 past n), for the vector road
    struct ScaledIdctFloats {
        float k[4][8][8];
        float kt[4][8][4];
    };

    SGCL_API const ScaledIdctFloats& scaled_idct_floats() noexcept;

    // nw × nh of 2 or 4 each on NEON (the minimum of arm64, no gate): the
    // coefficients dequantized to floats a row of eight in two vectors, the
    // nh column sums as eight multiply-adds of rows, each output row the
    // column sums by the turned row table, rounded half up and clamped. The
    // integer road's tables are rounded to 13 bits; a sample here can lie a
    // level apart from it where the sum falls at a half (the tests bound
    // the two against each other and against libjpeg-turbo)
    inline void idct_scaled_neon(const int16_t* coef, const uint16_t* quant, uint8_t* out, size_t stride, unsigned nw, unsigned nh) noexcept {
        const auto& t = scaled_idct_floats();
        const auto& ky = t.k[scaled_index(nh)];
        const auto& kxt = t.kt[scaled_index(nw)];
        float32x4_t dl[8], dh[8];
        for (int v = 0; v < 8; ++v) {
            const int16x8_t c = vld1q_s16(coef + 8 * v);
            const uint16x8_t q = vld1q_u16(quant + 8 * v);
            dl[v] = vcvtq_f32_s32(vmulq_s32(vmovl_s16(vget_low_s16(c)), vreinterpretq_s32_u32(vmovl_u16(vget_low_u16(q)))));
            dh[v] = vcvtq_f32_s32(vmulq_s32(vmovl_s16(vget_high_s16(c)), vreinterpretq_s32_u32(vmovl_u16(vget_high_u16(q)))));
        }
        float32x4_t kx[8];
        for (int u = 0; u < 8; ++u) {
            kx[u] = vld1q_f32(kxt[u]);
        }
        for (unsigned y = 0; y < nh; ++y) {
            float32x4_t cl = vmulq_n_f32(dl[0], ky[y][0]), ch = vmulq_n_f32(dh[0], ky[y][0]);
            for (int v = 1; v < 8; ++v) {
                cl = vfmaq_n_f32(cl, dl[v], ky[y][v]);
                ch = vfmaq_n_f32(ch, dh[v], ky[y][v]);
            }
            float32x4_t acc = vdupq_n_f32(128.5f);
            acc = vfmaq_laneq_f32(acc, kx[0], cl, 0);
            acc = vfmaq_laneq_f32(acc, kx[1], cl, 1);
            acc = vfmaq_laneq_f32(acc, kx[2], cl, 2);
            acc = vfmaq_laneq_f32(acc, kx[3], cl, 3);
            acc = vfmaq_laneq_f32(acc, kx[4], ch, 0);
            acc = vfmaq_laneq_f32(acc, kx[5], ch, 1);
            acc = vfmaq_laneq_f32(acc, kx[6], ch, 2);
            acc = vfmaq_laneq_f32(acc, kx[7], ch, 3);
            const int32x4_t r = vminq_s32(vmaxq_s32(vcvtmq_s32_f32(acc), vdupq_n_s32(0)), vdupq_n_s32(255));
            uint8_t* o = out + size_t(y) * stride;
            o[0] = uint8_t(vgetq_lane_s32(r, 0));
            o[1] = uint8_t(vgetq_lane_s32(r, 1));
            if (nw == 4) {
                o[2] = uint8_t(vgetq_lane_s32(r, 2));
                o[3] = uint8_t(vgetq_lane_s32(r, 3));
            }
        }
    }
#endif

    inline void idct_scaled_plain(const int16_t* coef, const uint16_t* quant, uint8_t* out, size_t stride, unsigned nw, unsigned nh) noexcept;

    // nw × nh samples of a block into out, stride bytes a row (nw, nh of
    // 1, 2, 4, 8; 8 × 8 the full IDCT itself)
    inline void idct_scaled(const int16_t* coef, const uint16_t* quant, uint8_t* out, size_t stride, unsigned nw, unsigned nh) noexcept {
        if (nw == 8 && nh == 8) {
            idct_islow(coef, quant, out, stride);
            return;
        }
        if (nw == 1 && nh == 1) {
            out[0] = idct_dc_only(coef[0], quant[0]);
            return;
        }
        // a block of its DC alone: the one value the DC gives (as a baseline
        // scan's shortcut writes it; the tables' 13 bits would put some
        // blocks of a progressive file's a level off)
        bool ac = false;
        for (int i = 1; i < 64; ++i) {
            ac |= coef[i] != 0;
        }
        if (!ac) {
            const uint8_t v = idct_dc_only(coef[0], quant[0]);
            for (unsigned y = 0; y < nh; ++y) {
                sgcl::detail::fill_bytes(out + size_t(y) * stride, v, nw);
            }
            return;
        }
#if SGCL_CODEC_NEON
        if (nw >= 2 && nw <= 4 && nh >= 2 && nh <= 4) {
            idct_scaled_neon(coef, quant, out, stride, nw, nh);
            return;
        }
#endif
        idct_scaled_plain(coef, quant, out, stride, nw, nh);
    }

    // The integer road: the averaged cosines of 13 bits, the sums exact in
    // 64 bits, rounded once (every size; the only one for 8 against less)
    inline void idct_scaled_plain(const int16_t* coef, const uint16_t* quant, uint8_t* out, size_t stride, unsigned nw, unsigned nh) noexcept {
        const auto& t = scaled_idct_tables();
        const auto& kx = t.k[scaled_index(nw)];
        const auto& ky = t.k[scaled_index(nh)];
        // the columns: nh means of each column of coefficients (a column of
        // zeros left out, as most are)
        int64_t col[8][8] = {};   // [y][u]
        unsigned used = 0;   // the columns with a coefficient
        for (unsigned u = 0; u < 8; ++u) {
            int64_t d[8];
            bool any = false;
            for (unsigned v = 0; v < 8; ++v) {
                d[v] = int64_t(coef[v * 8 + u]) * quant[v * 8 + u];
                any |= d[v] != 0;
            }
            if (!any) {
                continue;
            }
            used |= 1u << u;
            for (unsigned y = 0; y < nh; ++y) {
                int64_t sum = 0;
                for (unsigned v = 0; v < 8; ++v) {
                    sum += int64_t(ky[y][v]) * d[v];
                }
                col[y][u] = sum;
            }
        }
        for (unsigned y = 0; y < nh; ++y) {
            for (unsigned x = 0; x < nw; ++x) {
                int64_t sum = 0;
                for (unsigned u = 0; u < 8; ++u) {
                    if (used >> u & 1) {
                        sum += int64_t(kx[x][u]) * col[y][u];
                    }
                }
                const int64_t v = ((sum + (int64_t(1) << 25)) >> 26) + 128;
                out[size_t(y) * stride + x] = uint8_t(v < 0 ? 0 : v > 255 ? 255 : v);
            }
        }
    }

    // A block of its DC alone: nw × nh of one value
    inline void idct_scaled_dc(int16_t dc, uint16_t quant, uint8_t* out, size_t stride, unsigned nw, unsigned nh) noexcept {
        if (nw == 8 && nh == 8) {
            idct_dc_only_fill(dc, quant, out, stride);
            return;
        }
        const uint8_t v = idct_dc_only(dc, quant);
        for (unsigned y = 0; y < nh; ++y) {
            sgcl::detail::fill_bytes(out + size_t(y) * stride, v, nw);
        }
    }
}
