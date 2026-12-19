//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/codec/detail/simd.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

// The accurate integer inverse DCT of the JPEG decoder (clean-room rewrite
// from ITU-T T.81 A.3.3 and Loeffler, Ligtenberg, Moschytz, "Practical fast
// 1-D DCT algorithms with 11 multiplications", ICASSP 1989).
//
// T.81 A.3.3 defines the 8×8 IDCT as
//   s(y, x) = 1/4 Σu Σv C(u) C(v) S(v, u) cos((2x + 1)uπ/16) cos((2y + 1)vπ/16),
// C(0) = 1/√2, C(k) = 1 otherwise. It is separable: one 1-D pass down the
// columns, one along the rows. The 1-D transform used here is √2 times the
// row of the definition,
//   f(x) = S(0) + √2 Σ(u = 1..7) S(u) cos((2x + 1)uπ/16),
// so that the DC term needs no multiplication; two passes give 8·s(y, x).
//
// The 8-point transform splits into an even half (u = 0, 2, 4, 6), whose
// outputs are e(x) = e(7 − x), and an odd half (u = 1, 3, 5, 7), whose
// outputs are o(x) = −o(7 − x); f(x) = e(x) + o(x), f(7 − x) = e(x) − o(x).
// With ck = cos(kπ/16):
//   even: S(4) enters as ±1 (√2·cos(π/4) = 1), so a0 = S0 + S4 and
//     a1 = S0 − S4; S(2), S(6) form the rotation p = √2 (c2 S2 + c6 S6),
//     q = √2 (c6 S2 − c2 S6), computed as LLM's three-multiplication
//     rotation around the shared product √2 c6 (S2 + S6):
//       p = √2 c6 (S2 + S6) + √2 (c2 − c6) S2,
//       q = √2 c6 (S2 + S6) − √2 (c2 + c6) S6;
//     e(0) = a0 + p, e(3) = a0 − p, e(1) = a1 + q, e(2) = a1 − q.
//   odd: o(x) = √2 Σ S(u) cos((2x + 1)uπ/16) over u = 1, 3, 5, 7, a 4×4
//     matrix whose entries are ±√2 c1, c3, c5, c7. LLM's factorisation
//     shares the products of the pair sums S1 + S7, S3 + S5, S3 + S7,
//     S1 + S5 and of the sum of all four; each output is one product of
//     its own input, two pair products and the common one:
//       Σ   = √2 c3 (S1 + S3 + S5 + S7)
//       o(0) = √2 ( c1 + c3 − c5 − c7) S1 + √2 (c7 − c3)(S1 + S7) + √2 (c5 − c3)(S1 + S5) + Σ
//       o(1) = √2 ( c1 + c3 + c5 − c7) S3 − √2 (c1 + c3)(S3 + S5) − √2 (c3 + c5)(S3 + S7) + Σ
//       o(2) = √2 ( c1 + c3 − c5 + c7) S5 − √2 (c1 + c3)(S3 + S5) + √2 (c5 − c3)(S1 + S5) + Σ
//       o(3) = √2 (−c1 + c3 + c5 − c7) S7 + √2 (c7 − c3)(S1 + S7) − √2 (c3 + c5)(S3 + S7) + Σ
//     (each line expands back to the matrix row: e.g. o(3)'s S5 weight is
//     √2 c3 alone, its S1 weight √2 (c7 − c3) + √2 c3 = √2 c7).
// Twelve multiplications per 8 points. Fixed point: every constant is
// rounded to 13 fractional bits (ConstBits); the first pass keeps 2 bits
// more than the integer result (Pass1Bits), the second removes them and
// the 3 bits of the factor 8. Every descaling rounds to the nearest, a
// half up: (x + 2^(n−1)) >> n. Integer products are exact, so any
// arrangement of the same products gives the same pixels; the vector roads
// below fold the factorisation into one weight per input and output.
namespace sgcl::inline v1::codec::detail {
    namespace idct {
        inline constexpr int ConstBits = 13;
        inline constexpr int Pass1Bits = 2;
        // the second pass's shift: the constants' bits, the first pass's
        // extra bits and the 8 of the two √2-scaled passes
        inline constexpr int Pass2Bits = ConstBits + Pass1Bits + 3;

        // A real constant on 13 fractional bits, rounded to the nearest
        constexpr int32_t fixed13(double x) noexcept {
            return x < 0 ? -int32_t(-x * (1 << ConstBits) + 0.5) : int32_t(x * (1 << ConstBits) + 0.5);
        }

        // The factorisation's constants (values of √2·(combination of ck),
        // ck = cos(kπ/16), to nine places)
        inline constexpr int32_t Rot6 = fixed13(0.541196100);      // √2 c6
        inline constexpr int32_t Rot2m6 = fixed13(0.765366865);    // √2 (c2 − c6)
        inline constexpr int32_t Rot2p6 = fixed13(1.847759065);    // √2 (c2 + c6)
        inline constexpr int32_t Common = fixed13(1.175875602);    // √2 c3
        inline constexpr int32_t Pair17 = fixed13(-0.899976223);   // √2 (c7 − c3)
        inline constexpr int32_t Pair35 = fixed13(-2.562915448);   // −√2 (c1 + c3)
        inline constexpr int32_t Pair37 = fixed13(-1.961570561);   // −√2 (c3 + c5)
        inline constexpr int32_t Pair15 = fixed13(-0.390180644);   // √2 (c5 − c3)
        inline constexpr int32_t Own1 = fixed13(1.501321110);      // √2 (c1 + c3 − c5 − c7)
        inline constexpr int32_t Own3 = fixed13(3.072711027);      // √2 (c1 + c3 + c5 − c7)
        inline constexpr int32_t Own5 = fixed13(2.053119869);      // √2 (c1 + c3 − c5 + c7)
        inline constexpr int32_t Own7 = fixed13(0.298631336);      // √2 (−c1 + c3 + c5 − c7)
        static_assert(Rot6 == 4433 && Rot2m6 == 6270 && Rot2p6 == 15137 && Common == 9633);
        static_assert(Pair17 == -7373 && Pair35 == -20995 && Pair37 == -16069 && Pair15 == -3196);
        static_assert(Own1 == 12299 && Own3 == 25172 && Own5 == 16819 && Own7 == 2446);

        // The odd half as one weight per input: Odd[x][k] is the weight of
        // S(2k + 1) in o(x), the sum of the factorisation's products that
        // hold it (exact in integers, so the same results)
        struct OddWeights {
            int32_t w[4][4];
        };

        constexpr OddWeights odd_weights() noexcept {
            return {{{Own1 + Pair17 + Pair15 + Common, Common, Pair15 + Common, Pair17 + Common},
                     {Common, Own3 + Pair35 + Pair37 + Common, Pair35 + Common, Pair37 + Common},
                     {Pair15 + Common, Pair35 + Common, Own5 + Pair35 + Pair15 + Common, Common},
                     {Pair17 + Common, Pair37 + Common, Common, Own7 + Pair17 + Pair37 + Common}}};
        }

        inline constexpr OddWeights Odd = odd_weights();
        // the even rotation the same way: p = EvenP2 S2 + EvenP6 S6, q = EvenQ2 S2 + EvenQ6 S6
        inline constexpr int32_t EvenP2 = Rot6 + Rot2m6, EvenP6 = Rot6, EvenQ2 = Rot6, EvenQ6 = Rot6 - Rot2p6;

        // every folded weight fits 16 bits signed (the vector roads' products)
        constexpr bool weights_fit_16() noexcept {
            for (const auto& row : Odd.w) {
                for (int32_t k : row) {
                    if (k < -32768 || k > 32767) {
                        return false;
                    }
                }
            }
            return EvenP2 <= 32767 && EvenQ6 >= -32768;
        }
        static_assert(weights_fit_16());

        // x / 2^n rounded to the nearest, a half up
        SGCL_INLINE_HOT constexpr int64_t descale(int64_t x, int n) noexcept {
            return (x + (int64_t(1) << (n - 1))) >> n;
        }

        // A result to a sample: +128 (the level shift of T.81 A.3.1), 0..255.
        // Results beyond any valid block's (outside [−512, 511]) wrap modulo
        // 1024 into that range first, as libjpeg-turbo's pixels show for such
        // blocks; inside it this is the plain clamp.
        SGCL_INLINE_HOT uint8_t sample(int64_t x) noexcept {
            const int64_t wrapped = int64_t(uint64_t(x + 512) & 1023) - 512 + 128;
            return uint8_t(wrapped < 0 ? 0 : wrapped > 255 ? 255 : wrapped);
        }

        // The 1-D transform f of 8 inputs, undescaled (2^ConstBits times f)
        SGCL_INLINE_HOT void inverse_8(const int64_t (&s)[8], int64_t (&f)[8]) noexcept {
            const int64_t a0 = (s[0] + s[4]) * (int64_t(1) << ConstBits);
            const int64_t a1 = (s[0] - s[4]) * (int64_t(1) << ConstBits);
            const int64_t shared = (s[2] + s[6]) * Rot6;
            const int64_t p = shared + s[2] * Rot2m6;
            const int64_t q = shared - s[6] * Rot2p6;
            const int64_t e0 = a0 + p, e3 = a0 - p, e1 = a1 + q, e2 = a1 - q;
            const int64_t all = (s[1] + s[3] + s[5] + s[7]) * Common;
            const int64_t z17 = (s[1] + s[7]) * Pair17, z35 = (s[3] + s[5]) * Pair35;
            const int64_t z37 = (s[3] + s[7]) * Pair37 + all, z15 = (s[1] + s[5]) * Pair15 + all;
            const int64_t o0 = s[1] * Own1 + z17 + z15;
            const int64_t o1 = s[3] * Own3 + z35 + z37;
            const int64_t o2 = s[5] * Own5 + z35 + z15;
            const int64_t o3 = s[7] * Own7 + z17 + z37;
            f[0] = e0 + o0;
            f[7] = e0 - o0;
            f[1] = e1 + o1;
            f[6] = e1 - o1;
            f[2] = e2 + o2;
            f[5] = e2 - o2;
            f[3] = e3 + o3;
            f[4] = e3 - o3;
        }
    }

    // The IDCT of an 8×8 block in integers, the LLM factorization, constants
    // in 13-bit fixed point, two passes (columns, then rows) with 2 bits of
    // extra precision between them, each result rounded to the nearest; the
    // pixels are libjpeg-turbo's with `-dct int` bit for bit (T.81 itself
    // allows any IDCT within IEEE 1180). coef: natural (row-major) order,
    // quantized; quant: same order; out: 8 rows of 8 samples, `stride` apart.
    // The plain road, on 64-bit integers: exact on any coefficients (every
    // int16 coefficient times every uint16 quantizer), the fallback of
    // idct_islow for any block the vector road refuses.
    inline void idct_islow_plain(const int16_t* coef, const uint16_t* quant, uint8_t* out, size_t stride) noexcept {
        using namespace idct;
        int64_t ws[64];
        for (int x = 0; x < 8; ++x) {
            int64_t s[8];
            bool ac = false;
            for (int v = 0; v < 8; ++v) {
                s[v] = int64_t(coef[8 * v + x]) * quant[8 * v + x];
                ac |= v != 0 && s[v] != 0;
            }
            if (!ac) {
                // a column of its DC alone: every output the DC, exactly what
                // the full pass gives (s0·2^13 descaled by 2^11)
                for (int y = 0; y < 8; ++y) {
                    ws[8 * y + x] = s[0] * (1 << Pass1Bits);
                }
                continue;
            }
            int64_t f[8];
            inverse_8(s, f);
            for (int y = 0; y < 8; ++y) {
                ws[8 * y + x] = descale(f[y], ConstBits - Pass1Bits);
            }
        }
        for (int y = 0; y < 8; ++y) {
            int64_t s[8], f[8];
            for (int u = 0; u < 8; ++u) {
                s[u] = ws[8 * y + u];
            }
            inverse_8(s, f);
            uint8_t* row = out + size_t(y) * stride;
            for (int x = 0; x < 8; ++x) {
                row[x] = sample(descale(f[x], Pass2Bits));
            }
        }
    }

    // A block of its DC alone: every pixel the same. The first pass gives
    // dc·q·2^Pass1Bits in every place, the second that times 2^ConstBits
    // descaled by Pass2Bits, i.e. dc·q·2^Pass1Bits descaled by Pass1Bits + 3
    SGCL_INLINE_HOT uint8_t idct_dc_only(int16_t dc, uint16_t quant) noexcept {
        using namespace idct;
        return sample(descale(int64_t(dc) * quant * (1 << Pass1Bits), Pass1Bits + 3));
    }

    inline void idct_dc_only_fill(int16_t dc, uint16_t quant, uint8_t* out, size_t stride) noexcept {
        const uint8_t v = idct_dc_only(dc, quant);
        for (int y = 0; y < 8; ++y) {
            std::memset(out + size_t(y) * stride, v, 8);
        }
    }

    // The vector roads: eight columns (then rows) a step in 16-bit lanes,
    // the products on 32 bits. They take a block when its dequantized
    // coefficients and the first pass's results fit 16 bits signed (every
    // block of a file of 8-bit samples does, but for corrupt or contrived
    // ones); then every sum is exact on 32 bits (the largest, eight inputs
    // of 2^15 with the weights' signs, is 0.94·2^31), so the pixels are the
    // plain road's. Otherwise they write nothing and return false.
#if defined(SGCL_CODEC_NEON)
    namespace idct {
        // eight lanes on 32 bits, as two halves
        struct Wide {
            int32x4_t lo, hi;
        };

        SGCL_INLINE_HOT Wide operator+(Wide a, Wide b) noexcept {
            return {vaddq_s32(a.lo, b.lo), vaddq_s32(a.hi, b.hi)};
        }

        SGCL_INLINE_HOT Wide operator-(Wide a, Wide b) noexcept {
            return {vsubq_s32(a.lo, b.lo), vsubq_s32(a.hi, b.hi)};
        }

        // a·ka + b·kb + c·kc + d·kd on 32 bits
        SGCL_INLINE_HOT Wide dot4(int16x8_t a, int16_t ka, int16x8_t b, int16_t kb, int16x8_t c, int16_t kc, int16x8_t d, int16_t kd) noexcept {
            int32x4_t lo = vmull_n_s16(vget_low_s16(a), ka);
            int32x4_t hi = vmull_high_n_s16(a, ka);
            lo = vmlal_n_s16(lo, vget_low_s16(b), kb);
            hi = vmlal_high_n_s16(hi, b, kb);
            lo = vmlal_n_s16(lo, vget_low_s16(c), kc);
            hi = vmlal_high_n_s16(hi, c, kc);
            lo = vmlal_n_s16(lo, vget_low_s16(d), kd);
            hi = vmlal_high_n_s16(hi, d, kd);
            return {lo, hi};
        }

        SGCL_INLINE_HOT Wide dot2(int16x8_t a, int16_t ka, int16x8_t b, int16_t kb) noexcept {
            return {vmlal_n_s16(vmull_n_s16(vget_low_s16(a), ka), vget_low_s16(b), kb), vmlal_high_n_s16(vmull_high_n_s16(a, ka), b, kb)};
        }

        // The 1-D transform on eight lanes: s[k] the k-th input of every lane
        SGCL_INLINE_HOT void inverse_neon(const int16x8_t (&s)[8], Wide (&f)[8]) noexcept {
            const Wide a0 = {vshlq_n_s32(vaddl_s16(vget_low_s16(s[0]), vget_low_s16(s[4])), ConstBits), vshlq_n_s32(vaddl_high_s16(s[0], s[4]), ConstBits)};
            const Wide a1 = {vshlq_n_s32(vsubl_s16(vget_low_s16(s[0]), vget_low_s16(s[4])), ConstBits), vshlq_n_s32(vsubl_high_s16(s[0], s[4]), ConstBits)};
            const Wide p = dot2(s[2], int16_t(EvenP2), s[6], int16_t(EvenP6));
            const Wide q = dot2(s[2], int16_t(EvenQ2), s[6], int16_t(EvenQ6));
            const Wide e[4] = {a0 + p, a1 + q, a1 - q, a0 - p};
            for (int x = 0; x < 4; ++x) {
                const auto& w = Odd.w[x];
                const Wide o = dot4(s[1], int16_t(w[0]), s[3], int16_t(w[1]), s[5], int16_t(w[2]), s[7], int16_t(w[3]));
                f[x] = e[x] + o;
                f[7 - x] = e[x] - o;
            }
        }

        // 8×8 lanes of 16 bits transposed: m[i] lane j becomes m[j] lane i
        SGCL_INLINE_HOT void transpose_neon(int16x8_t (&m)[8]) noexcept {
            int16x8_t t[8];
            for (int i = 0; i < 8; i += 2) {
                t[i] = vtrn1q_s16(m[i], m[i + 1]);
                t[i + 1] = vtrn2q_s16(m[i], m[i + 1]);
            }
            int32x4_t u[8];
            for (int i = 0; i < 8; i += 4) {
                for (int k = 0; k < 2; ++k) {
                    const int32x4_t a = vreinterpretq_s32_s16(t[i + k]), b = vreinterpretq_s32_s16(t[i + k + 2]);
                    u[i + k] = vtrn1q_s32(a, b);
                    u[i + k + 2] = vtrn2q_s32(a, b);
                }
            }
            for (int k = 0; k < 4; ++k) {
                const int64x2_t a = vreinterpretq_s64_s32(u[k]), b = vreinterpretq_s64_s32(u[k + 4]);
                m[k] = vreinterpretq_s16_s64(vtrn1q_s64(a, b));
                m[k + 4] = vreinterpretq_s16_s64(vtrn2q_s64(a, b));
            }
        }
    }

    inline bool idct_islow_vector(const int16_t* coef, const uint16_t* quant, uint8_t* out, size_t stride) noexcept {
        using namespace idct;
        int16x8_t s[8];
        uint16x8_t quant_bits = vdupq_n_u16(0);
        // a 32-bit x fits 16 bits signed when x + 2^15 has nothing above
        // bit 15: the high halves of those sums, ORed, are 0. (The
        // saturated narrowing compared with the wrapped one is not that
        // test: it passes x = ±2^15 + k·2^16, e.g. −98304, which wraps to
        // −32768 as it saturates; fuzz 2026-10-15)
        const int32x4_t half16 = vdupq_n_s32(0x8000);
        int16x8_t outside = vdupq_n_s16(0);
        for (int v = 0; v < 8; ++v) {
            const uint16x8_t q = vld1q_u16(quant + 8 * v);
            const int16x8_t c = vld1q_s16(coef + 8 * v);
            quant_bits = vorrq_u16(quant_bits, q);
            const int16x8_t qs = vreinterpretq_s16_u16(q);
            const int32x4_t lo = vmull_s16(vget_low_s16(c), vget_low_s16(qs)), hi = vmull_high_s16(c, qs);
            outside = vorrq_s16(outside, vaddhn_high_s32(vaddhn_s32(lo, half16), hi, half16));
            s[v] = vuzp1q_s16(vreinterpretq_s16_s32(lo), vreinterpretq_s16_s32(hi));   // the low halves
        }
        // a quantizer past 2^15 is not a signed 16-bit factor
        if ((vmaxvq_u16(vorrq_u16(vandq_u16(quant_bits, vdupq_n_u16(0x8000)), vreinterpretq_u16_s16(outside)))) != 0) {
            return false;
        }
        Wide f[8];
        inverse_neon(s, f);
        for (int y = 0; y < 8; ++y) {
            // rounded on 32 bits (exact), then the same test
            const int32x4_t lo = vrshrq_n_s32(f[y].lo, ConstBits - Pass1Bits), hi = vrshrq_n_s32(f[y].hi, ConstBits - Pass1Bits);
            outside = vorrq_s16(outside, vaddhn_high_s32(vaddhn_s32(lo, half16), hi, half16));
            s[y] = vuzp1q_s16(vreinterpretq_s16_s32(lo), vreinterpretq_s16_s32(hi));
        }
        if (vmaxvq_u16(vreinterpretq_u16_s16(outside)) != 0) {
            return false;
        }
        transpose_neon(s);
        inverse_neon(s, f);
        int16x8_t r[8];
        const int16x8_t centre = vdupq_n_s16(128);
        for (int x = 0; x < 8; ++x) {
            // |result| < 2^13 after the shift; wrapped modulo 1024 into
            // [−512, 511] by the shifts up and back, +128, clamped by the pack
            const int16x8_t v = vcombine_s16(vmovn_s32(vrshrq_n_s32(f[x].lo, Pass2Bits)), vmovn_s32(vrshrq_n_s32(f[x].hi, Pass2Bits)));
            r[x] = vaddq_s16(vshrq_n_s16(vshlq_n_s16(v, 6), 6), centre);
        }
        transpose_neon(r);
        for (int y = 0; y < 8; ++y) {
            vst1_u8(out + size_t(y) * stride, vqmovun_s16(r[y]));
        }
        return true;
    }
#elif defined(SGCL_CODEC_SSE2)
    namespace idct {
        // eight lanes on 32 bits, as two halves
        struct Wide {
            __m128i lo, hi;
        };

        SGCL_INLINE_HOT Wide operator+(Wide a, Wide b) noexcept {
            return {_mm_add_epi32(a.lo, b.lo), _mm_add_epi32(a.hi, b.hi)};
        }

        SGCL_INLINE_HOT Wide operator-(Wide a, Wide b) noexcept {
            return {_mm_sub_epi32(a.lo, b.lo), _mm_sub_epi32(a.hi, b.hi)};
        }

        // the 16-bit weight pair (a, b) in every 32-bit lane
        SGCL_INLINE_HOT __m128i weights(int32_t a, int32_t b) noexcept {
            return _mm_set1_epi32(int32_t(uint32_t(uint16_t(a)) | uint32_t(uint16_t(b)) << 16));
        }

        // the lanes of x and y interleaved (x0 y0 x1 y1 …), both halves
        struct Pairs {
            __m128i lo, hi;
        };

        SGCL_INLINE_HOT Pairs pairs(__m128i x, __m128i y) noexcept {
            return {_mm_unpacklo_epi16(x, y), _mm_unpackhi_epi16(x, y)};
        }

        // x·a + y·b on 32 bits, PMADDWD on the interleaved pairs
        SGCL_INLINE_HOT Wide dot(const Pairs& xy, int32_t a, int32_t b) noexcept {
            const __m128i k = weights(a, b);
            return {_mm_madd_epi16(xy.lo, k), _mm_madd_epi16(xy.hi, k)};
        }

        // The 1-D transform on eight lanes: s[k] the k-th input of every lane
        SGCL_INLINE_HOT void inverse_sse2(const __m128i (&s)[8], Wide (&f)[8]) noexcept {
            const Pairs s04 = pairs(s[0], s[4]), s26 = pairs(s[2], s[6]);
            const Pairs s17 = pairs(s[1], s[7]), s35 = pairs(s[3], s[5]);
            constexpr int32_t unit = 1 << ConstBits;
            const Wide a0 = dot(s04, unit, unit), a1 = dot(s04, unit, -unit);
            const Wide p = dot(s26, EvenP2, EvenP6), q = dot(s26, EvenQ2, EvenQ6);
            const Wide e[4] = {a0 + p, a1 + q, a1 - q, a0 - p};
            for (int x = 0; x < 4; ++x) {
                const auto& w = Odd.w[x];
                const Wide o = dot(s17, w[0], w[3]) + dot(s35, w[1], w[2]);
                f[x] = e[x] + o;
                f[7 - x] = e[x] - o;
            }
        }

        // 8×8 lanes of 16 bits transposed: m[i] lane j becomes m[j] lane i
        SGCL_INLINE_HOT void transpose_sse2(__m128i (&m)[8]) noexcept {
            __m128i a[8], b[8];
            for (int i = 0; i < 4; ++i) {
                a[i] = _mm_unpacklo_epi16(m[2 * i], m[2 * i + 1]);
                a[i + 4] = _mm_unpackhi_epi16(m[2 * i], m[2 * i + 1]);
            }
            for (int h = 0; h < 8; h += 4) {
                b[h] = _mm_unpacklo_epi32(a[h], a[h + 1]);
                b[h + 1] = _mm_unpackhi_epi32(a[h], a[h + 1]);
                b[h + 2] = _mm_unpacklo_epi32(a[h + 2], a[h + 3]);
                b[h + 3] = _mm_unpackhi_epi32(a[h + 2], a[h + 3]);
            }
            for (int h = 0; h < 8; h += 4) {
                m[h] = _mm_unpacklo_epi64(b[h], b[h + 2]);
                m[h + 1] = _mm_unpackhi_epi64(b[h], b[h + 2]);
                m[h + 2] = _mm_unpacklo_epi64(b[h + 1], b[h + 3]);
                m[h + 3] = _mm_unpackhi_epi64(b[h + 1], b[h + 3]);
            }
        }

        // (x + 2^(n−1)) >> n on 32 bits
        template<int N>
        SGCL_INLINE_HOT __m128i round_shift(__m128i x) noexcept {
            return _mm_srai_epi32(_mm_add_epi32(x, _mm_set1_epi32(1 << (N - 1))), N);
        }
    }

    inline bool idct_islow_vector(const int16_t* coef, const uint16_t* quant, uint8_t* out, size_t stride) noexcept {
        using namespace idct;
        __m128i s[8];
        __m128i quant_bits = _mm_setzero_si128();
        __m128i fits = _mm_set1_epi16(-1);
        for (int v = 0; v < 8; ++v) {
            const __m128i q = _mm_loadu_si128(reinterpret_cast<const __m128i*>(quant + 8 * v));
            const __m128i c = _mm_loadu_si128(reinterpret_cast<const __m128i*>(coef + 8 * v));
            quant_bits = _mm_or_si128(quant_bits, q);
            // the product fits 16 bits when its high half is the low half's sign
            const __m128i lo = _mm_mullo_epi16(c, q), hi = _mm_mulhi_epi16(c, q);
            fits = _mm_and_si128(fits, _mm_cmpeq_epi16(hi, _mm_srai_epi16(lo, 15)));
            s[v] = lo;
        }
        // a quantizer past 2^15 is not a signed 16-bit factor
        if ((_mm_movemask_epi8(quant_bits) & 0xAAAA) != 0 || _mm_movemask_epi8(fits) != 0xFFFF) {
            return false;
        }
        Wide f[8];
        inverse_sse2(s, f);
        __m128i outside = _mm_setzero_si128();
        const __m128i half16 = _mm_set1_epi32(0x8000);
        for (int y = 0; y < 8; ++y) {
            const __m128i lo = round_shift<ConstBits - Pass1Bits>(f[y].lo), hi = round_shift<ConstBits - Pass1Bits>(f[y].hi);
            // within 16 bits signed when x + 2^15 has nothing above bit 15
            outside = _mm_or_si128(outside, _mm_or_si128(_mm_srai_epi32(_mm_add_epi32(lo, half16), 16), _mm_srai_epi32(_mm_add_epi32(hi, half16), 16)));
            s[y] = _mm_packs_epi32(lo, hi);
        }
        if (_mm_movemask_epi8(_mm_cmpeq_epi32(outside, _mm_setzero_si128())) != 0xFFFF) {
            return false;
        }
        transpose_sse2(s);
        inverse_sse2(s, f);
        const __m128i centre = _mm_set1_epi16(128);
        for (int x = 0; x < 8; ++x) {
            // |result| < 2^13 after the shift; wrapped modulo 1024 into
            // [−512, 511] by the shifts up and back, +128, clamped by the pack
            const __m128i v = _mm_packs_epi32(round_shift<Pass2Bits>(f[x].lo), round_shift<Pass2Bits>(f[x].hi));
            s[x] = _mm_add_epi16(_mm_srai_epi16(_mm_slli_epi16(v, 6), 6), centre);
        }
        transpose_sse2(s);
        for (int y = 0; y < 8; ++y) {
            _mm_storel_epi64(reinterpret_cast<__m128i*>(out + size_t(y) * stride), _mm_packus_epi16(s[y], s[y]));
        }
        return true;
    }
#endif

    // The IDCT of one block: the vector road where it takes the block, the
    // plain one otherwise
    SGCL_INLINE_HOT void idct_islow(const int16_t* coef, const uint16_t* quant, uint8_t* out, size_t stride) noexcept {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
        if (idct_islow_vector(coef, quant, out, stride)) {
            return;
        }
#endif
        idct_islow_plain(coef, quant, out, stride);
    }
}
