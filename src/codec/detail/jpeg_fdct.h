//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <src/codec/detail/jpeg_huffman.h>
#include <src/codec/detail/jpeg_idct.h>
#include <sgcl/codec/detail/simd.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace sgcl::inline v1::codec::detail {
    // The accurate integer forward DCT of the JPEG encoder (clean-room
    // rewrite from ITU-T T.81 A.3.3 and Loeffler, Ligtenberg, Moschytz 1989;
    // the factorisation and its constants are jpeg_idct.h's, run forwards).
    //
    // T.81 A.3.3: S(v, u) = 1/4 C(u) C(v) Σx Σy s(y, x) cos((2x + 1)uπ/16)
    // cos((2y + 1)vπ/16). The 1-D transform here is
    //   F(u) = √2 C(u) Σx s(x) cos((2x + 1)uπ/16),
    // so F(0) is the plain sum and two passes give 8·S(v, u). It is the
    // transpose of jpeg_idct.h's inverse: with a(x) = s(x) + s(7 − x) and
    // b(x) = s(x) − s(7 − x), x = 0..3,
    //   even: F(0) = (a0 + a3) + (a1 + a2), F(4) = (a0 + a3) − (a1 + a2);
    //     with t = a0 − a3, w = a1 − a2 the rotation
    //       F(2) = √2 c6 (t + w) + √2 (c2 − c6) t,
    //       F(6) = √2 c6 (t + w) − √2 (c2 + c6) w;
    //   odd: the inverse's matrix transposed, so its factorisation with the
    //     inputs and outputs exchanged (b0 ↔ S1, b1 ↔ S3, b2 ↔ S5, b3 ↔ S7):
    //       Σ    = √2 c3 (b0 + b1 + b2 + b3)
    //       F(1) = Own1 b0 + Pair17 (b0 + b3) + Pair15 (b0 + b2) + Σ
    //       F(3) = Own3 b1 + Pair35 (b1 + b2) + Pair37 (b1 + b3) + Σ
    //       F(5) = Own5 b2 + Pair35 (b1 + b2) + Pair15 (b0 + b2) + Σ
    //       F(7) = Own7 b3 + Pair17 (b0 + b3) + Pair37 (b1 + b3) + Σ.
    // Fixed point as the inverse's: the rows first, their results kept with
    // Pass1Bits extra bits (F(0) and F(4) need no rounding: shifted up), then
    // the columns, which take those bits away; each descaling rounded to the
    // nearest, a half up.
    namespace fdct {
        // The 1-D transform of 8 inputs: F(0) and F(4) as the plain sums, the
        // others 2^ConstBits times F (descaled by the caller)
        SGCL_INLINE_HOT void forward_8(const int32_t (&s)[8], int32_t (&f)[8]) noexcept {
            using namespace idct;
            const int32_t a0 = s[0] + s[7], a1 = s[1] + s[6], a2 = s[2] + s[5], a3 = s[3] + s[4];
            const int32_t b0 = s[0] - s[7], b1 = s[1] - s[6], b2 = s[2] - s[5], b3 = s[3] - s[4];
            const int32_t a03 = a0 + a3, a12 = a1 + a2, t = a0 - a3, w = a1 - a2;
            f[0] = a03 + a12;
            f[4] = a03 - a12;
            const int32_t shared = (t + w) * Rot6;
            f[2] = shared + t * Rot2m6;
            f[6] = shared - w * Rot2p6;
            const int32_t all = (b0 + b1 + b2 + b3) * Common;
            const int32_t z03 = (b0 + b3) * Pair17, z12 = (b1 + b2) * Pair35;
            const int32_t z13 = (b1 + b3) * Pair37 + all, z02 = (b0 + b2) * Pair15 + all;
            f[1] = b0 * Own1 + z03 + z02;
            f[3] = b1 * Own3 + z12 + z13;
            f[5] = b2 * Own5 + z12 + z02;
            f[7] = b3 * Own7 + z03 + z13;
        }

        // x / 2^n rounded to the nearest, a half up, on 32 bits
        SGCL_INLINE_HOT constexpr int32_t descale32(int32_t x, int n) noexcept {
            return (x + (int32_t(1) << (n - 1))) >> n;
        }
    }

    // The FDCT of an 8×8 block in integers, the LLM factorization run
    // forwards, constants in 13-bit fixed point, 2 bits of extra precision
    // between the passes (rows, then columns), each result rounded to the
    // nearest; the output is 8 times the DCT of T.81 (the quantizer divides
    // by 8 more); the coefficients are cjpeg's with `-dct int` bit for bit.
    // in: 8 rows of 8 samples, `stride` apart; out: 64 coefficients, natural
    // order, each within ±8192 (DC = sum of the 64 samples less 128 each).
    // Every value fits 32 bits: the rows' results are within ±2^12, the
    // largest product sum 2^28.
    inline void fdct_islow_plain(const uint8_t* in, size_t stride, int32_t* out) noexcept {
        using namespace idct;
        using namespace fdct;
        int32_t ws[64];
        for (int y = 0; y < 8; ++y) {
            int32_t s[8], f[8];
            for (int x = 0; x < 8; ++x) {
                s[x] = int32_t(in[size_t(y) * stride + x]) - 128;
            }
            forward_8(s, f);
            int32_t* row = ws + 8 * y;
            row[0] = f[0] * (1 << Pass1Bits);
            row[4] = f[4] * (1 << Pass1Bits);
            for (int u : {1, 2, 3, 5, 6, 7}) {
                row[u] = descale32(f[u], ConstBits - Pass1Bits);
            }
        }
        for (int u = 0; u < 8; ++u) {
            int32_t s[8], f[8];
            for (int y = 0; y < 8; ++y) {
                s[y] = ws[8 * y + u];
            }
            forward_8(s, f);
            out[u] = descale32(f[0], Pass1Bits);
            out[32 + u] = descale32(f[4], Pass1Bits);
            for (int v : {1, 2, 3, 5, 6, 7}) {
                out[8 * v + u] = descale32(f[v], ConstBits + Pass1Bits);
            }
        }
    }

    // The vector roads: eight rows (then columns) a step in 16-bit lanes,
    // products and the second pass's sums on 32 bits; every value fits (the
    // first pass's results within ±2^12, their sums of four within ±2^14),
    // so the coefficients are the plain road's for every block.
#if defined(SGCL_CODEC_NEON)
    namespace fdct {
        using idct::Wide;

        // The 1-D transform on eight lanes, the first pass: s[k] the k-th
        // sample of every lane (centred); g[u] the results, 16 bits
        SGCL_INLINE_HOT void forward_rows_neon(const int16x8_t (&s)[8], int16x8_t (&g)[8]) noexcept {
            using namespace idct;
            const int16x8_t a0 = vaddq_s16(s[0], s[7]), a1 = vaddq_s16(s[1], s[6]), a2 = vaddq_s16(s[2], s[5]), a3 = vaddq_s16(s[3], s[4]);
            const int16x8_t b[4] = {vsubq_s16(s[0], s[7]), vsubq_s16(s[1], s[6]), vsubq_s16(s[2], s[5]), vsubq_s16(s[3], s[4])};
            const int16x8_t a03 = vaddq_s16(a0, a3), a12 = vaddq_s16(a1, a2), t = vsubq_s16(a0, a3), w = vsubq_s16(a1, a2);
            g[0] = vshlq_n_s16(vaddq_s16(a03, a12), Pass1Bits);
            g[4] = vshlq_n_s16(vsubq_s16(a03, a12), Pass1Bits);
            const Wide f2 = dot2(t, int16_t(EvenP2), w, int16_t(EvenP6)), f6 = dot2(t, int16_t(EvenQ2), w, int16_t(EvenQ6));
            g[2] = vcombine_s16(vrshrn_n_s32(f2.lo, ConstBits - Pass1Bits), vrshrn_n_s32(f2.hi, ConstBits - Pass1Bits));
            g[6] = vcombine_s16(vrshrn_n_s32(f6.lo, ConstBits - Pass1Bits), vrshrn_n_s32(f6.hi, ConstBits - Pass1Bits));
            for (int k = 0; k < 4; ++k) {
                // F(2k + 1): the inverse's weights of S(2k + 1), one per output row
                const Wide f = dot4(b[0], int16_t(Odd.w[0][k]), b[1], int16_t(Odd.w[1][k]), b[2], int16_t(Odd.w[2][k]), b[3], int16_t(Odd.w[3][k]));
                g[2 * k + 1] = vcombine_s16(vrshrn_n_s32(f.lo, ConstBits - Pass1Bits), vrshrn_n_s32(f.hi, ConstBits - Pass1Bits));
            }
        }

        SGCL_INLINE_HOT void store(int32_t* out, Wide f) noexcept {
            vst1q_s32(out, f.lo);
            vst1q_s32(out + 4, f.hi);
        }

        // The second pass: s[k] the k-th first-pass result of every lane;
        // out row v the coefficients F(v, ·)
        SGCL_INLINE_HOT void forward_columns_neon(const int16x8_t (&s)[8], int32_t* out) noexcept {
            using namespace idct;
            const int16x8_t a0 = vaddq_s16(s[0], s[7]), a1 = vaddq_s16(s[1], s[6]), a2 = vaddq_s16(s[2], s[5]), a3 = vaddq_s16(s[3], s[4]);
            const int16x8_t b[4] = {vsubq_s16(s[0], s[7]), vsubq_s16(s[1], s[6]), vsubq_s16(s[2], s[5]), vsubq_s16(s[3], s[4])};
            const int16x8_t a03 = vaddq_s16(a0, a3), a12 = vaddq_s16(a1, a2), t = vsubq_s16(a0, a3), w = vsubq_s16(a1, a2);
            const Wide f0 = {vaddl_s16(vget_low_s16(a03), vget_low_s16(a12)), vaddl_high_s16(a03, a12)};
            const Wide f4 = {vsubl_s16(vget_low_s16(a03), vget_low_s16(a12)), vsubl_high_s16(a03, a12)};
            store(out, {vrshrq_n_s32(f0.lo, Pass1Bits), vrshrq_n_s32(f0.hi, Pass1Bits)});
            store(out + 32, {vrshrq_n_s32(f4.lo, Pass1Bits), vrshrq_n_s32(f4.hi, Pass1Bits)});
            constexpr int Shift = ConstBits + Pass1Bits;
            const Wide f2 = dot2(t, int16_t(EvenP2), w, int16_t(EvenP6)), f6 = dot2(t, int16_t(EvenQ2), w, int16_t(EvenQ6));
            store(out + 16, {vrshrq_n_s32(f2.lo, Shift), vrshrq_n_s32(f2.hi, Shift)});
            store(out + 48, {vrshrq_n_s32(f6.lo, Shift), vrshrq_n_s32(f6.hi, Shift)});
            for (int k = 0; k < 4; ++k) {
                const Wide f = dot4(b[0], int16_t(Odd.w[0][k]), b[1], int16_t(Odd.w[1][k]), b[2], int16_t(Odd.w[2][k]), b[3], int16_t(Odd.w[3][k]));
                store(out + 8 * (2 * k + 1), {vrshrq_n_s32(f.lo, Shift), vrshrq_n_s32(f.hi, Shift)});
            }
        }
    }

    inline void fdct_islow_vector(const uint8_t* in, size_t stride, int32_t* out) noexcept {
        using namespace fdct;
        int16x8_t s[8], g[8];
        const uint8x8_t centre = vdup_n_u8(128);
        for (int y = 0; y < 8; ++y) {
            s[y] = vreinterpretq_s16_u16(vsubl_u8(vld1_u8(in + size_t(y) * stride), centre));
        }
        idct::transpose_neon(s);
        forward_rows_neon(s, g);
        idct::transpose_neon(g);
        forward_columns_neon(g, out);
    }
#elif defined(SGCL_CODEC_SSE2)
    namespace fdct {
        using idct::Pairs;
        using idct::Wide;

        // The 1-D transform's odd and rotated outputs on 32 bits: F(1), F(2),
        // F(3), F(5), F(6), F(7) of eight lanes
        SGCL_INLINE_HOT void forward_products_sse2(const __m128i (&b)[4], __m128i t, __m128i w, Wide (&f)[8]) noexcept {
            using namespace idct;
            const Pairs tw = pairs(t, w), b03 = pairs(b[0], b[3]), b12 = pairs(b[1], b[2]);
            f[2] = dot(tw, EvenP2, EvenP6);
            f[6] = dot(tw, EvenQ2, EvenQ6);
            for (int k = 0; k < 4; ++k) {
                f[2 * k + 1] = dot(b03, Odd.w[0][k], Odd.w[3][k]) + dot(b12, Odd.w[1][k], Odd.w[2][k]);
            }
        }

        // The first pass: s[k] the k-th sample of every lane (centred); g[u]
        // the results, 16 bits
        SGCL_INLINE_HOT void forward_rows_sse2(const __m128i (&s)[8], __m128i (&g)[8]) noexcept {
            using namespace idct;
            const __m128i a0 = _mm_add_epi16(s[0], s[7]), a1 = _mm_add_epi16(s[1], s[6]), a2 = _mm_add_epi16(s[2], s[5]), a3 = _mm_add_epi16(s[3], s[4]);
            const __m128i b[4] = {_mm_sub_epi16(s[0], s[7]), _mm_sub_epi16(s[1], s[6]), _mm_sub_epi16(s[2], s[5]), _mm_sub_epi16(s[3], s[4])};
            const __m128i a03 = _mm_add_epi16(a0, a3), a12 = _mm_add_epi16(a1, a2);
            g[0] = _mm_slli_epi16(_mm_add_epi16(a03, a12), Pass1Bits);
            g[4] = _mm_slli_epi16(_mm_sub_epi16(a03, a12), Pass1Bits);
            Wide f[8];
            forward_products_sse2(b, _mm_sub_epi16(a0, a3), _mm_sub_epi16(a1, a2), f);
            for (int u : {1, 2, 3, 5, 6, 7}) {
                g[u] = _mm_packs_epi32(round_shift<ConstBits - Pass1Bits>(f[u].lo), round_shift<ConstBits - Pass1Bits>(f[u].hi));
            }
        }

        SGCL_INLINE_HOT void store(int32_t* out, __m128i lo, __m128i hi) noexcept {
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out), lo);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 4), hi);
        }

        // The second pass: s[k] the k-th first-pass result of every lane;
        // out row v the coefficients F(v, ·)
        SGCL_INLINE_HOT void forward_columns_sse2(const __m128i (&s)[8], int32_t* out) noexcept {
            using namespace idct;
            const __m128i a0 = _mm_add_epi16(s[0], s[7]), a1 = _mm_add_epi16(s[1], s[6]), a2 = _mm_add_epi16(s[2], s[5]), a3 = _mm_add_epi16(s[3], s[4]);
            const __m128i b[4] = {_mm_sub_epi16(s[0], s[7]), _mm_sub_epi16(s[1], s[6]), _mm_sub_epi16(s[2], s[5]), _mm_sub_epi16(s[3], s[4])};
            // F(0) and F(4) on 32 bits: their sums of eight pass 16 bits
            const Pairs a = pairs(_mm_add_epi16(a0, a3), _mm_add_epi16(a1, a2));
            const Wide f0 = dot(a, 1, 1), f4 = dot(a, 1, -1);
            store(out, round_shift<Pass1Bits>(f0.lo), round_shift<Pass1Bits>(f0.hi));
            store(out + 32, round_shift<Pass1Bits>(f4.lo), round_shift<Pass1Bits>(f4.hi));
            Wide f[8];
            forward_products_sse2(b, _mm_sub_epi16(a0, a3), _mm_sub_epi16(a1, a2), f);
            for (int v : {1, 2, 3, 5, 6, 7}) {
                store(out + 8 * v, round_shift<ConstBits + Pass1Bits>(f[v].lo), round_shift<ConstBits + Pass1Bits>(f[v].hi));
            }
        }
    }

    inline void fdct_islow_vector(const uint8_t* in, size_t stride, int32_t* out) noexcept {
        using namespace fdct;
        __m128i s[8], g[8];
        const __m128i zero = _mm_setzero_si128(), centre = _mm_set1_epi16(128);
        for (int y = 0; y < 8; ++y) {
            const __m128i row = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(in + size_t(y) * stride));
            s[y] = _mm_sub_epi16(_mm_unpacklo_epi8(row, zero), centre);
        }
        idct::transpose_sse2(s);
        forward_rows_sse2(s, g);
        idct::transpose_sse2(g);
        forward_columns_sse2(g, out);
    }
#endif

    // The FDCT of one block: the vector road where there is one
    SGCL_INLINE_HOT void fdct_islow(const uint8_t* in, size_t stride, int32_t* out) noexcept {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
        fdct_islow_vector(in, stride, out);
#else
        fdct_islow_plain(in, stride, out);
#endif
    }

    // A block's coefficients quantized: to the nearest, halves away from
    // zero (the DCT's output is 8 times T.81's: the step is 8q). The plain
    // road divides.
    inline void quantize_plain(const int32_t* dct, const uint16_t* q, int16_t* out) noexcept {
        for (int i = 0; i < 64; ++i) {
            const int32_t step = int32_t(q[i]) * 8;
            const int32_t x = dct[i];
            out[i] = int16_t(x < 0 ? -((-x + step / 2) / step) : (x + step / 2) / step);
        }
    }

    // The vector road multiplies instead: with v = |x| + 4q, v / 8q is
    // (v · m) >> (16 + s), s = floor(log2 8q) and m = ceil(2^(16+s) / 8q)
    // (for a power of two m = 2^15 and s one less), taken as the high
    // halves of two 16-bit products, ((v · m) >> 16) · 2^(16-s) >> 16, which
    // both instruction sets have. It equals the division for every q of
    // 1..255 (a baseline table) and every v under 2^15, each tried
    // (tests/codec/simd_paths.cpp); the FDCT's ±8192 plus 4q stays under
    // that. A table with a step outside 1..255 keeps the division.
    struct QuantSteps {
        uint16_t q[64] = {}, half[64] = {}, m[64] = {}, scale[64] = {};
        bool reciprocal = false;

        QuantSteps() noexcept = default;

        SGCL_API explicit QuantSteps(const uint16_t* table) noexcept;
    };

#if defined(SGCL_CODEC_NEON)
    inline void quantize_vector(const int32_t* dct, const QuantSteps& steps, int16_t* out) noexcept {
        for (int i = 0; i < 64; i += 8) {
            const int16x8_t x = vcombine_s16(vmovn_s32(vld1q_s32(dct + i)), vmovn_s32(vld1q_s32(dct + i + 4)));
            const int16x8_t sign = vshrq_n_s16(x, 15);
            const uint16x8_t v = vaddq_u16(vreinterpretq_u16_s16(vabsq_s16(x)), vld1q_u16(steps.half + i));
            const uint16x8_t m = vld1q_u16(steps.m + i), scale = vld1q_u16(steps.scale + i);
            const uint16x8_t p = vcombine_u16(vshrn_n_u32(vmull_u16(vget_low_u16(v), vget_low_u16(m)), 16),
                                              vshrn_n_u32(vmull_u16(vget_high_u16(v), vget_high_u16(m)), 16));
            const uint16x8_t d = vcombine_u16(vshrn_n_u32(vmull_u16(vget_low_u16(p), vget_low_u16(scale)), 16),
                                              vshrn_n_u32(vmull_u16(vget_high_u16(p), vget_high_u16(scale)), 16));
            vst1q_s16(out + i, vsubq_s16(veorq_s16(vreinterpretq_s16_u16(d), sign), sign));
        }
    }
#elif defined(SGCL_CODEC_SSE2)
    inline void quantize_vector(const int32_t* dct, const QuantSteps& steps, int16_t* out) noexcept {
        for (int i = 0; i < 64; i += 8) {
            const __m128i x = _mm_packs_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(dct + i)),
                                              _mm_loadu_si128(reinterpret_cast<const __m128i*>(dct + i + 4)));
            const __m128i sign = _mm_srai_epi16(x, 15);
            const __m128i a = _mm_sub_epi16(_mm_xor_si128(x, sign), sign);
            const __m128i v = _mm_add_epi16(a, _mm_loadu_si128(reinterpret_cast<const __m128i*>(steps.half + i)));
            const __m128i p = _mm_mulhi_epu16(v, _mm_loadu_si128(reinterpret_cast<const __m128i*>(steps.m + i)));
            const __m128i d = _mm_mulhi_epu16(p, _mm_loadu_si128(reinterpret_cast<const __m128i*>(steps.scale + i)));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i), _mm_sub_epi16(_mm_xor_si128(d, sign), sign));
        }
    }
#endif

    // dct: the output of fdct_islow() (each within ±8192)
    SGCL_INLINE_HOT void quantize(const int32_t* dct, const QuantSteps& steps, int16_t* out) noexcept {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
        if (steps.reciprocal) {
            quantize_vector(dct, steps, out);
            return;
        }
#endif
        quantize_plain(dct, steps.q, out);
    }

    // The block in zigzag order (F.1.2.2's order of the AC coefficients)
    // and a mask of its nonzero ones: bit i for coefficient i of that order.
    // The coder walks the mask, a run of zeros the distance between two set
    // bits, instead of looking at all 63.
    inline uint64_t nonzero_mask_plain(const int16_t* z) noexcept {
        uint64_t m = 0;
        for (int i = 0; i < 64; ++i) {
            m |= uint64_t(z[i] != 0) << i;
        }
        return m;
    }

#if defined(SGCL_CODEC_NEON)
    // Lanes of 0 or 0xFF weighted 1, 2, 4 … 128 in each group of eight and
    // summed pairwise three times: byte j the bits of lanes 8j … 8j + 7
    inline uint64_t nonzero_mask_vector(const int16_t* z) noexcept {
        static constexpr uint8_t Weights[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
        const uint8x16_t w = vld1q_u8(Weights);
        uint8x16_t q[4];
        for (int k = 0; k < 4; ++k) {
            const uint16x8_t lo = vtstq_s16(vld1q_s16(z + 16 * k), vld1q_s16(z + 16 * k));
            const uint16x8_t hi = vtstq_s16(vld1q_s16(z + 16 * k + 8), vld1q_s16(z + 16 * k + 8));
            q[k] = vandq_u8(vcombine_u8(vmovn_u16(lo), vmovn_u16(hi)), w);
        }
        const uint8x16_t s = vpaddq_u8(vpaddq_u8(q[0], q[1]), vpaddq_u8(q[2], q[3]));
        return vgetq_lane_u64(vreinterpretq_u64_u8(vpaddq_u8(s, s)), 0);
    }
#elif defined(SGCL_CODEC_SSE2)
    // Sixteen coefficients to bytes (saturated: zero stays zero), compared
    // with zero, their signs gathered
    inline uint64_t nonzero_mask_vector(const int16_t* z) noexcept {
        const __m128i zero = _mm_setzero_si128();
        uint64_t m = 0;
        for (int k = 0; k < 4; ++k) {
            const __m128i b = _mm_packs_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(z + 16 * k)),
                                              _mm_loadu_si128(reinterpret_cast<const __m128i*>(z + 16 * k + 8)));
            m |= uint64_t(uint16_t(~_mm_movemask_epi8(_mm_cmpeq_epi8(b, zero)))) << (16 * k);
        }
        return m;
    }
#endif

    SGCL_INLINE_HOT uint64_t nonzero_mask(const int16_t* z) noexcept {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
        return nonzero_mask_vector(z);
#else
        return nonzero_mask_plain(z);
#endif
    }

    // A block made ready for the entropy coder (F.1.2): the coefficients in
    // zigzag order, each one's category (the length of its magnitude) and
    // its value bits (the value if positive, less one if negative, in the
    // category's low bits; F.1.2.1), and the mask of the nonzero ones. The
    // coder then only reads: a run is the distance between two set bits.
    struct CodedBlock {
        int16_t z[64];
        uint16_t bits[64];
        uint8_t size[64];
        uint64_t mask;
    };

    inline void coded_block_plain(const int16_t* b, CodedBlock& c) noexcept {
        for (int i = 0; i < 64; ++i) {
            const int v = b[ZigZag[i]];
            const int sign = v >> 31;
            const unsigned size = unsigned(std::bit_width(unsigned((v ^ sign) - sign)));
            c.z[i] = int16_t(v);
            c.size[i] = uint8_t(size);
            c.bits[i] = uint16_t(uint32_t(v + sign) & ((1u << size) - 1));
        }
        c.mask = nonzero_mask_plain(c.z);
    }

#if defined(SGCL_CODEC_NEON)
    namespace coded {
        // The byte indices of TBL for each output vector j of the zigzag
        // order: from the block's first 64 bytes (lo) or its last 64 (hi),
        // 0xFF (a zero from TBL) where the byte is in the other half
        struct ZigZagBytes {
            uint8_t lo[128];
            uint8_t hi[128];
        };

        constexpr ZigZagBytes zigzag_bytes() noexcept {
            ZigZagBytes t{};
            for (unsigned k = 0; k < 64; ++k) {
                for (unsigned byte = 0; byte < 2; ++byte) {
                    const unsigned src = 2u * ZigZag[k] + byte, dst = 2 * k + byte;
                    t.lo[dst] = src < 64 ? uint8_t(src) : uint8_t(0xFF);
                    t.hi[dst] = src < 64 ? uint8_t(0xFF) : uint8_t(src - 64);
                }
            }
            return t;
        }

        inline constexpr ZigZagBytes Bytes = zigzag_bytes();
    }

    // Eight coefficients a vector: TBL over the block's two halves for the
    // order, then |v| (as unsigned: -32768 is 32768), 16 less its leading
    // zeros for the category, v + sign masked for the bits, as the plain road
    inline void coded_block_vector(const int16_t* b, CodedBlock& c) noexcept {
        const uint8_t* bytes = reinterpret_cast<const uint8_t*>(b);
        const uint8x16x4_t lo = {{vld1q_u8(bytes), vld1q_u8(bytes + 16), vld1q_u8(bytes + 32), vld1q_u8(bytes + 48)}};
        const uint8x16x4_t hi = {{vld1q_u8(bytes + 64), vld1q_u8(bytes + 80), vld1q_u8(bytes + 96), vld1q_u8(bytes + 112)}};
        const uint16x8_t one = vdupq_n_u16(1), sixteen = vdupq_n_u16(16);
        for (int j = 0; j < 8; ++j) {
            const uint8x16_t v8 = vorrq_u8(vqtbl4q_u8(lo, vld1q_u8(coded::Bytes.lo + 16 * j)), vqtbl4q_u8(hi, vld1q_u8(coded::Bytes.hi + 16 * j)));
            const int16x8_t z = vreinterpretq_s16_u8(v8);
            const int16x8_t sign = vshrq_n_s16(z, 15);
            const uint16x8_t magnitude = vreinterpretq_u16_s16(vabsq_s16(z));
            const uint16x8_t size = vsubq_u16(sixteen, vclzq_u16(magnitude));
            const uint16x8_t low = vsubq_u16(vshlq_u16(one, vreinterpretq_s16_u16(size)), one);
            vst1q_s16(c.z + 8 * j, z);
            vst1q_u16(c.bits + 8 * j, vandq_u16(vreinterpretq_u16_s16(vaddq_s16(z, sign)), low));
            vst1_u8(c.size + 8 * j, vmovn_u16(size));
        }
        c.mask = nonzero_mask_vector(c.z);
    }
#elif defined(SGCL_CODEC_SSE2)
    // SSE2 has no byte shuffle or leading-zero count: the plain order and
    // categories, the mask by the vector road
    inline void coded_block_vector(const int16_t* b, CodedBlock& c) noexcept {
        for (int i = 0; i < 64; ++i) {
            const int v = b[ZigZag[i]];
            const int sign = v >> 31;
            const unsigned size = unsigned(std::bit_width(unsigned((v ^ sign) - sign)));
            c.z[i] = int16_t(v);
            c.size[i] = uint8_t(size);
            c.bits[i] = uint16_t(uint32_t(v + sign) & ((1u << size) - 1));
        }
        c.mask = nonzero_mask_vector(c.z);
    }
#endif

    SGCL_INLINE_HOT void coded_block(const int16_t* b, CodedBlock& c) noexcept {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
        coded_block_vector(b, c);
#else
        coded_block_plain(b, c);
#endif
    }
}
