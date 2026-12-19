//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/codec/detail/simd.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <cstdint>

namespace sgcl::inline v1::codec::detail {
    // Upsampling of a component stored at half the image's resolution, one
    // output row at a time (clean-room rewrite; T.81 leaves upsampling to
    // the application). The filter is the triangle (linear interpolation)
    // the JFIF practice uses for co-sited-between samples: each output
    // sample lies a quarter of an input step from its nearest input and
    // three quarters from the next, so it takes 3/4 of the nearest and 1/4
    // of the other. Across and down at once it is the product of the two:
    // 9/16, 3/16, 3/16, 1/16. The integer forms, chosen so that the
    // pixels are djpeg's bit for bit (checked as a black box by the tests):
    //   2× across: out[2i] = (3 in[i] + in[i − 1] + 1) >> 2,
    //              out[2i + 1] = (3 in[i] + in[i + 1] + 2) >> 2
    //     (the two sides rounded one down, one up, so that no direction is
    //     favoured on the average);
    //   2× down: out[i] = (3 row[i] + near[i] + 1) >> 2 for the upper row
    //     of the pair (near: the row above), + 2 for the lower (near: below);
    //   2× both: the column sums c[i] = 3 row[i] + near[i] kept whole, then
    //     out[2i] = (3 c[i] + c[i − 1] + 8) >> 4,
    //     out[2i + 1] = (3 c[i] + c[i + 1] + 7) >> 4.
    // At the edges the missing neighbour is the sample itself (the first
    // and last outputs of 2× across are then the edge inputs exactly); the
    // caller passes the edge row again as the row beyond the first or the
    // last. Other factors, and components 2 samples wide or less, are
    // repeated (box).
    namespace upsample {
        // 2× across: in (n samples) to out (2n). The plain road, which the
        // compiler vectorises (h2() is this)
        inline void h2_plain(const uint8_t* in, uint8_t* out, size_t n) noexcept {
            if (n == 0) {
                return;
            }
            out[0] = in[0];
            for (size_t i = 0; i + 1 < n; ++i) {
                // the two outputs between inputs i and i + 1
                const unsigned left = in[i], right = in[i + 1];
                out[2 * i + 1] = uint8_t((3 * left + right + 2) >> 2);
                out[2 * i + 2] = uint8_t((3 * right + left + 1) >> 2);
            }
            out[2 * n - 1] = in[n - 1];
        }

        // 2× down: the row and its neighbour (above for the upper output
        // row, below for the lower) to one output row of n samples
        inline void v2_plain(const uint8_t* row, const uint8_t* near, bool lower, uint8_t* out, size_t n) noexcept {
            const unsigned bias = lower ? 2 : 1;
            for (size_t i = 0; i < n; ++i) {
                out[i] = uint8_t((3u * row[i] + near[i] + bias) >> 2);
            }
        }

        // 2× both, the outputs of inputs [from, to) of a row of n: out[2i]
        // and out[2i + 1] for each i there
        inline void h2v2_span(const uint8_t* row, const uint8_t* near, uint8_t* out, size_t n, size_t from, size_t to) noexcept {
            if (from >= to) {
                return;
            }
            auto column = [&](size_t i) noexcept { return 3u * row[i] + near[i]; };
            unsigned before = column(from == 0 ? 0 : from - 1), here = column(from);
            for (size_t i = from; i < to; ++i) {
                const unsigned after = i + 1 < n ? column(i + 1) : here;
                out[2 * i] = uint8_t((3 * here + before + 8) >> 4);
                out[2 * i + 1] = uint8_t((3 * here + after + 7) >> 4);
                before = here;
                here = after;
            }
        }

        // 2× both: one output row of the pair (2n samples) from the row and
        // its neighbour, as v2_plain takes them
        inline void h2v2_plain(const uint8_t* row, const uint8_t* near, uint8_t* out, size_t n) noexcept {
            h2v2_span(row, near, out, n, 0, n);
        }

        // The vector road of 2× both: the inputs from 1 on, eight a step,
        // while the step's right neighbour (input i + 8) is in the row; it
        // returns the first input it did not take. Column sums on 16 bits
        // (the largest sum, 3·1020 + 1020 + 8, is 4088).
#if defined(SGCL_CODEC_NEON)
        inline size_t h2v2_vector(const uint8_t* row, const uint8_t* near, uint8_t* out, size_t n) noexcept {
            const uint8x8_t three = vdup_n_u8(3);
            const uint16x8_t seven = vdupq_n_u16(7);
            size_t i = 1;
            for (; i + 9 <= n; i += 8) {
                const uint16x8_t before = vmlal_u8(vmovl_u8(vld1_u8(near + i - 1)), vld1_u8(row + i - 1), three);
                const uint16x8_t here = vmlal_u8(vmovl_u8(vld1_u8(near + i)), vld1_u8(row + i), three);
                const uint16x8_t after = vmlal_u8(vmovl_u8(vld1_u8(near + i + 1)), vld1_u8(row + i + 1), three);
                const uint16x8_t here3 = vmulq_n_u16(here, 3);
                uint8x8x2_t pair;
                pair.val[0] = vrshrn_n_u16(vaddq_u16(here3, before), 4);   // + 8, >> 4
                pair.val[1] = vshrn_n_u16(vaddq_u16(vaddq_u16(here3, after), seven), 4);
                vst2_u8(out + 2 * i, pair);
            }
            return i;
        }
#elif defined(SGCL_CODEC_SSE2)
        // eight samples widened to 16-bit lanes
        SGCL_INLINE_HOT __m128i widen8(const uint8_t* p) noexcept {
            return _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(p)), _mm_setzero_si128());
        }

        inline size_t h2v2_vector(const uint8_t* row, const uint8_t* near, uint8_t* out, size_t n) noexcept {
            const __m128i eight = _mm_set1_epi16(8), seven = _mm_set1_epi16(7);
            auto column = [&](size_t at) noexcept {
                const __m128i r = widen8(row + at);
                return _mm_add_epi16(_mm_add_epi16(r, _mm_add_epi16(r, r)), widen8(near + at));
            };
            size_t i = 1;
            for (; i + 9 <= n; i += 8) {
                const __m128i before = column(i - 1), here = column(i), after = column(i + 1);
                const __m128i here3 = _mm_add_epi16(here, _mm_add_epi16(here, here));
                const __m128i even = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(here3, before), eight), 4);
                const __m128i odd = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(here3, after), seven), 4);
                // each 16-bit lane the output pair, the even sample first in memory
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 2 * i), _mm_or_si128(even, _mm_slli_epi16(odd, 8)));
            }
            return i;
        }
#endif

        SGCL_INLINE_HOT void h2(const uint8_t* in, uint8_t* out, size_t n) noexcept {
            h2_plain(in, out, n);
        }

        SGCL_INLINE_HOT void v2(const uint8_t* row, const uint8_t* near, bool lower, uint8_t* out, size_t n) noexcept {
            v2_plain(row, near, lower, out, n);
        }

        // 2× both: the vector road inside, the plain one at the edges
        SGCL_API void h2v2(const uint8_t* row, const uint8_t* near, uint8_t* out, size_t n) noexcept;
        // Each sample repeated h times
        SGCL_API void box(const uint8_t* in, uint8_t* out, size_t n, unsigned h) noexcept;
    }

    // YCbCr to RGB (JFIF 1.02, T.871): R = Y + 1.402 (Cr - 128), G = Y -
    // 0.34414 (Cb - 128) - 0.71414 (Cr - 128), B = Y + 1.772 (Cb - 128),
    // each clamped to 0..255; in 16-bit fixed point, the red and blue terms
    // rounded on their own and green's two summed before its one rounding
    // (floor after adding a half), as libjpeg computes them, so that the
    // pixels are its
    struct YccTables {
        std::array<int, 256> cr_r, cb_b, cr_g, cb_g;

        SGCL_API YccTables() noexcept;
    };

    inline const YccTables& ycc_tables() noexcept {
        static const YccTables t;
        return t;
    }

    SGCL_INLINE_HOT uint8_t clamp255(int v) noexcept {
        return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v);
    }

    // The plain road, through the tables
    inline void ycc_to_rgb_plain(const uint8_t* y, const uint8_t* cb, const uint8_t* cr, uint8_t* out, size_t n) noexcept {
        const auto& t = ycc_tables();
        for (size_t i = 0; i < n; ++i) {
            const int Y = y[i];
            out[3 * i] = clamp255(Y + t.cr_r[cr[i]]);
            out[3 * i + 1] = clamp255(Y + ((t.cb_g[cb[i]] + t.cr_g[cr[i]]) >> 16));
            out[3 * i + 2] = clamp255(Y + t.cb_b[cb[i]]);
        }
    }

#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    // The vector road: the tables' terms computed, with constants that fit
    // 16 bits. With x = Cr - 128 or Cb - 128 (-128..127) and the whole
    // multiple of 65536 taken out of each constant, the floor of a sum
    // with it is unchanged:
    //   red   (91881 x + 32768) >> 16            = x + ((26345 x + 32768) >> 16)
    //   blue  (116130 x + 32768) >> 16           = 2x + ((-14942 x + 32768) >> 16)
    //   green (-22554 xb - 46802 xr + 32768) >> 16 = -xr + ((-22554 xb + 18734 xr + 32768) >> 16)
    // (91881 = fix(1.402), 116130 = fix(1.772), 22554 = fix(0.34414),
    // 46802 = fix(0.71414)); the sums with Y clamped to 0..255 by the
    // narrowing
    namespace ycc {
        inline constexpr int16_t Red = 26345, Blue = -14942, GreenB = -22554, GreenR = 18734;
    }
#endif

#if defined(SGCL_CODEC_NEON)
    inline size_t ycc_to_rgb_vector(const uint8_t* y, const uint8_t* cb, const uint8_t* cr, uint8_t* out, size_t n) noexcept {
        const int32x4_t half = vdupq_n_s32(32768);
        const int16x8_t centre = vdupq_n_s16(128);
        size_t i = 0;
        for (; i + 8 <= n; i += 8) {
            const int16x8_t Y = vreinterpretq_s16_u16(vmovl_u8(vld1_u8(y + i)));
            const int16x8_t xb = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vld1_u8(cb + i))), centre);
            const int16x8_t xr = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vld1_u8(cr + i))), centre);
            auto term = [&](int32x4_t lo, int32x4_t hi) {
                return vcombine_s16(vshrn_n_s32(vaddq_s32(lo, half), 16), vshrn_n_s32(vaddq_s32(hi, half), 16));
            };
            const int16x8_t red = vaddq_s16(xr, term(vmull_n_s16(vget_low_s16(xr), ycc::Red), vmull_n_s16(vget_high_s16(xr), ycc::Red)));
            const int16x8_t blue = vaddq_s16(vaddq_s16(xb, xb), term(vmull_n_s16(vget_low_s16(xb), ycc::Blue), vmull_n_s16(vget_high_s16(xb), ycc::Blue)));
            const int16x8_t green = vsubq_s16(term(vmlal_n_s16(vmull_n_s16(vget_low_s16(xb), ycc::GreenB), vget_low_s16(xr), ycc::GreenR),
                                                   vmlal_n_s16(vmull_n_s16(vget_high_s16(xb), ycc::GreenB), vget_high_s16(xr), ycc::GreenR)),
                                              xr);
            uint8x8x3_t rgb;
            rgb.val[0] = vqmovun_s16(vaddq_s16(Y, red));
            rgb.val[1] = vqmovun_s16(vaddq_s16(Y, green));
            rgb.val[2] = vqmovun_s16(vaddq_s16(Y, blue));
            vst3_u8(out + 3 * i, rgb);
        }
        return i;
    }
#elif defined(SGCL_CODEC_SSE2)
    namespace ycc {
        // x (16 bits) times k, plus 32768, shifted down 16: the 32-bit
        // products from the low and high halves of the 16-bit ones
        inline __m128i term(__m128i x, int16_t k) noexcept {
            const __m128i m = _mm_set1_epi16(k);
            const __m128i lo16 = _mm_mullo_epi16(x, m), hi16 = _mm_mulhi_epi16(x, m);
            const __m128i half = _mm_set1_epi32(32768);
            const __m128i lo = _mm_srai_epi32(_mm_add_epi32(_mm_unpacklo_epi16(lo16, hi16), half), 16);
            const __m128i hi = _mm_srai_epi32(_mm_add_epi32(_mm_unpackhi_epi16(lo16, hi16), half), 16);
            return _mm_packs_epi32(lo, hi);
        }

        // xb·kb + xr·kr, plus 32768, shifted down 16: PMADDWD on the pairs
        SGCL_INLINE_HOT __m128i term2(__m128i xb, int16_t kb, __m128i xr, int16_t kr) noexcept {
            const __m128i k = _mm_set1_epi32(int(uint16_t(kb)) | int(uint32_t(uint16_t(kr)) << 16));
            const __m128i half = _mm_set1_epi32(32768);
            const __m128i lo = _mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(_mm_unpacklo_epi16(xb, xr), k), half), 16);
            const __m128i hi = _mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(_mm_unpackhi_epi16(xb, xr), k), half), 16);
            return _mm_packs_epi32(lo, hi);
        }
    }

    // Eight pixels a step; the three bytes of each written as a 32-bit word
    // at 3i, its fourth byte the next pixel's first (written over by it), so
    // the last pixel of the row is left to the plain road
    inline size_t ycc_to_rgb_vector(const uint8_t* y, const uint8_t* cb, const uint8_t* cr, uint8_t* out, size_t n) noexcept {
        const __m128i zero = _mm_setzero_si128();
        const __m128i centre = _mm_set1_epi16(128);
        size_t i = 0;
        for (; i + 9 <= n; i += 8) {
            const __m128i Y = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(y + i)), zero);
            const __m128i xb = _mm_sub_epi16(_mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(cb + i)), zero), centre);
            const __m128i xr = _mm_sub_epi16(_mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(cr + i)), zero), centre);
            const __m128i red = _mm_add_epi16(xr, ycc::term(xr, ycc::Red));
            const __m128i blue = _mm_add_epi16(_mm_add_epi16(xb, xb), ycc::term(xb, ycc::Blue));
            const __m128i green = _mm_sub_epi16(ycc::term2(xb, ycc::GreenB, xr, ycc::GreenR), xr);
            const __m128i r = _mm_packus_epi16(_mm_add_epi16(Y, red), zero);
            const __m128i g = _mm_packus_epi16(_mm_add_epi16(Y, green), zero);
            const __m128i b = _mm_packus_epi16(_mm_add_epi16(Y, blue), zero);
            // words R G B 0 for the eight pixels
            const __m128i rg = _mm_unpacklo_epi8(r, g), b0 = _mm_unpacklo_epi8(b, zero);
            const __m128i w0 = _mm_unpacklo_epi16(rg, b0), w1 = _mm_unpackhi_epi16(rg, b0);
            uint32_t words[8];
            _mm_storeu_si128(reinterpret_cast<__m128i*>(words), w0);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(words + 4), w1);
            for (int k = 0; k < 8; ++k) {
                std::memcpy(out + 3 * (i + size_t(k)), &words[k], 4);
            }
        }
        return i;
    }
#endif

    SGCL_INLINE_HOT void ycc_to_rgb(const uint8_t* y, const uint8_t* cb, const uint8_t* cr, uint8_t* out, size_t n) noexcept {
        size_t done = 0;
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
        done = ycc_to_rgb_vector(y, cb, cr, out, n);
#endif
        ycc_to_rgb_plain(y + done, cb + done, cr + done, out + 3 * done, n - done);
    }

    // RGB to YCbCr, the encoder's (clean-room rewrite from JFIF 1.02 /
    // ITU-T T.871): Y = 0.299 R + 0.587 G + 0.114 B,
    // Cb = (B − Y)/1.772 + 128, Cr = (R − Y)/1.402 + 128, in 16-bit fixed
    // point. The weights are taken to five places (0.29900, 0.58700,
    // 0.11400; 0.16874, 0.33126, 0.5; 0.5, 0.41869, 0.08131) and rounded to
    // 2^-16: each row then sums exactly to 1 (Y) or to 0 (Cb, Cr), so a
    // gray pixel is (v, 128, 128) exactly, and these are the integers that
    // give cjpeg's files bit for bit (the tests' black-box check).
    // Rounding: Y to the nearest, a half up (its largest sum, 255·2^16 +
    // 2^15, still gives 255); Cb and Cr with a bias a hair below the half,
    // 2^15 − 1, because their largest sum is exactly 255.5·2^16 (B = 255,
    // R = G = 0 for Cb) and must give 255 without a clamp:
    //   Y  = (19595 R + 38470 G +  7471 B + 2^15) >> 16
    //   Cb = (32768 B − 11059 R − 21709 G + 128·2^16 + 2^15 − 1) >> 16
    //   Cr = (32768 R − 27439 G −  5329 B + 128·2^16 + 2^15 − 1) >> 16
    // Every sum lies within 0 .. 2^24 − 1.
    namespace to_ycc {
        constexpr int32_t fixed16(double x) noexcept {
            return int32_t(x * 65536 + 0.5);
        }

        inline constexpr int32_t LumaR = fixed16(0.29900), LumaG = fixed16(0.58700), LumaB = fixed16(0.11400);
        inline constexpr int32_t BlueR = fixed16(0.16874), BlueG = fixed16(0.33126);
        inline constexpr int32_t RedG = fixed16(0.41869), RedB = fixed16(0.08131);
        inline constexpr int32_t Half = 1 << 15;
        inline constexpr int32_t ChromaBias = (128 << 16) + Half - 1;
        static_assert(LumaR + LumaG + LumaB == 65536 && BlueR + BlueG == Half && RedG + RedB == Half);
        static_assert(LumaR == 19595 && LumaG == 38470 && LumaB == 7471 && BlueR == 11059 && BlueG == 21709 && RedG == 27439 && RedB == 5329);
    }

    // The plain road
    inline void rgb_to_ycc_plain(const uint8_t* rgb, uint8_t* y, uint8_t* cb, uint8_t* cr, size_t n) noexcept {
        using namespace to_ycc;
        for (size_t i = 0; i < n; ++i) {
            const int32_t r = rgb[3 * i], g = rgb[3 * i + 1], b = rgb[3 * i + 2];
            y[i] = uint8_t((LumaR * r + LumaG * g + LumaB * b + Half) >> 16);
            cb[i] = uint8_t((Half * b - BlueR * r - BlueG * g + ChromaBias) >> 16);
            cr[i] = uint8_t((Half * r - RedG * g - RedB * b + ChromaBias) >> 16);
        }
    }

    // The vector roads: the same sums, exact on 32 bits; they return the
    // number of pixels done, the plain road taking the rest.
#if defined(SGCL_CODEC_NEON)
    namespace to_ycc {
        // Four pixels' samples on 32 bits unsigned (the chroma's negative
        // terms wrap around and back: the result is within range)
        SGCL_INLINE_HOT uint16x4_t luma4(uint16x4_t r, uint16x4_t g, uint16x4_t b) noexcept {
            uint32x4_t s = vmull_n_u16(r, uint16_t(LumaR));
            s = vmlal_n_u16(s, g, uint16_t(LumaG));
            s = vmlal_n_u16(s, b, uint16_t(LumaB));
            return vrshrn_n_u32(s, 16);   // + 2^15, >> 16
        }

        SGCL_INLINE_HOT uint16x4_t chroma4(uint16x4_t whole, uint16x4_t x, uint16_t kx, uint16x4_t z, uint16_t kz) noexcept {
            uint32x4_t s = vmlal_n_u16(vdupq_n_u32(uint32_t(ChromaBias)), whole, uint16_t(Half));
            s = vmlsl_n_u16(s, x, kx);
            s = vmlsl_n_u16(s, z, kz);
            return vshrn_n_u32(s, 16);
        }

        struct Planes8 {
            uint8x8_t y, cb, cr;
        };

        // eight pixels, their channels widened to 16 bits
        SGCL_INLINE_HOT Planes8 convert8(uint16x8_t r, uint16x8_t g, uint16x8_t b) noexcept {
            const uint16x4_t rl = vget_low_u16(r), gl = vget_low_u16(g), bl = vget_low_u16(b);
            const uint16x4_t rh = vget_high_u16(r), gh = vget_high_u16(g), bh = vget_high_u16(b);
            return {vmovn_u16(vcombine_u16(luma4(rl, gl, bl), luma4(rh, gh, bh))),
                    vmovn_u16(vcombine_u16(chroma4(bl, rl, uint16_t(BlueR), gl, uint16_t(BlueG)), chroma4(bh, rh, uint16_t(BlueR), gh, uint16_t(BlueG)))),
                    vmovn_u16(vcombine_u16(chroma4(rl, gl, uint16_t(RedG), bl, uint16_t(RedB)), chroma4(rh, gh, uint16_t(RedG), bh, uint16_t(RedB))))};
        }
    }

    inline size_t rgb_to_ycc_vector(const uint8_t* rgb, uint8_t* y, uint8_t* cb, uint8_t* cr, size_t n) noexcept {
        using namespace to_ycc;
        size_t i = 0;
        for (; i + 16 <= n; i += 16) {
            const uint8x16x3_t p = vld3q_u8(rgb + 3 * i);
            const Planes8 lo = convert8(vmovl_u8(vget_low_u8(p.val[0])), vmovl_u8(vget_low_u8(p.val[1])), vmovl_u8(vget_low_u8(p.val[2])));
            const Planes8 hi = convert8(vmovl_high_u8(p.val[0]), vmovl_high_u8(p.val[1]), vmovl_high_u8(p.val[2]));
            vst1q_u8(y + i, vcombine_u8(lo.y, hi.y));
            vst1q_u8(cb + i, vcombine_u8(lo.cb, hi.cb));
            vst1q_u8(cr + i, vcombine_u8(lo.cr, hi.cr));
        }
        if (i + 8 <= n) {
            const uint8x8x3_t p = vld3_u8(rgb + 3 * i);
            const Planes8 e = convert8(vmovl_u8(p.val[0]), vmovl_u8(p.val[1]), vmovl_u8(p.val[2]));
            vst1_u8(y + i, e.y);
            vst1_u8(cb + i, e.cb);
            vst1_u8(cr + i, e.cr);
            i += 8;
        }
        return i;
    }
#elif defined(SGCL_CODEC_SSE2)
    namespace to_ycc {
        // Four pixels as 32-bit lanes R | G << 8 | B << 16 (the top byte the
        // next pixel's red, masked off): four 4-byte loads, so the caller
        // keeps one byte of the row past the last pixel
        SGCL_INLINE_HOT __m128i four(const uint8_t* p) noexcept {
            uint32_t w[4];
            for (int k = 0; k < 4; ++k) {
                std::memcpy(&w[k], p + 3 * k, 4);
            }
            return _mm_setr_epi32(int32_t(w[0]), int32_t(w[1]), int32_t(w[2]), int32_t(w[3]));
        }

        // the 16-bit weight pair (a, b) in every 32-bit lane
        SGCL_INLINE_HOT __m128i weight_pair(int32_t a, int32_t b) noexcept {
            return _mm_set1_epi32(int32_t(uint32_t(uint16_t(a)) | uint32_t(uint16_t(b)) << 16));
        }

        struct Four {
            __m128i y, cb, cr;
        };

        // Y, Cb, Cr of four pixels on 32 bits. PMADDWD on lanes holding two
        // channels (one in each 16-bit half); the 0.5 weights and the part
        // of G's luma weight past 2^15 as shifts
        SGCL_INLINE_HOT Four convert4(__m128i v) noexcept {
            const __m128i low8 = _mm_set1_epi32(0xFF);
            const __m128i r = _mm_and_si128(v, low8);
            const __m128i g = _mm_and_si128(_mm_srli_epi32(v, 8), low8);
            const __m128i b16 = _mm_and_si128(v, _mm_set1_epi32(0x00FF0000));   // B << 16
            const __m128i rb = _mm_or_si128(r, b16);
            const __m128i rg = _mm_or_si128(r, _mm_slli_epi32(g, 16));
            const __m128i gb = _mm_or_si128(g, b16);
            const __m128i bias = _mm_set1_epi32(ChromaBias);
            Four f;
            f.y = _mm_add_epi32(_mm_add_epi32(_mm_madd_epi16(rb, weight_pair(LumaR, LumaB)), _mm_madd_epi16(g, weight_pair(LumaG - Half, 0))),
                                _mm_add_epi32(_mm_slli_epi32(g, 15), _mm_set1_epi32(Half)));
            f.cb = _mm_add_epi32(_mm_add_epi32(_mm_madd_epi16(rg, weight_pair(-BlueR, -BlueG)), _mm_srli_epi32(b16, 1)), bias);
            f.cr = _mm_add_epi32(_mm_add_epi32(_mm_madd_epi16(gb, weight_pair(-RedG, -RedB)), _mm_slli_epi32(r, 15)), bias);
            f.y = _mm_srli_epi32(f.y, 16);
            f.cb = _mm_srli_epi32(f.cb, 16);
            f.cr = _mm_srli_epi32(f.cr, 16);
            return f;
        }

        // two fours' samples (each 0..255 on 32 bits) to eight bytes
        SGCL_INLINE_HOT void store8(uint8_t* out, __m128i a, __m128i b) noexcept {
            const __m128i w = _mm_packs_epi32(a, b);
            _mm_storel_epi64(reinterpret_cast<__m128i*>(out), _mm_packus_epi16(w, w));
        }
    }

    inline size_t rgb_to_ycc_vector(const uint8_t* rgb, uint8_t* y, uint8_t* cb, uint8_t* cr, size_t n) noexcept {
        using namespace to_ycc;
        size_t i = 0;
        // the last load of a step reads one byte past its eighth pixel
        for (; i + 9 <= n; i += 8) {
            const Four a = convert4(four(rgb + 3 * i)), b = convert4(four(rgb + 3 * i + 12));
            store8(y + i, a.y, b.y);
            store8(cb + i, a.cb, b.cb);
            store8(cr + i, a.cr, b.cr);
        }
        return i;
    }
#endif

    // rgb: n pixels of three bytes; y, cb, cr: n samples each
    SGCL_INLINE_HOT void rgb_to_ycc(const uint8_t* rgb, uint8_t* y, uint8_t* cb, uint8_t* cr, size_t n) noexcept {
        size_t done = 0;
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
        done = rgb_to_ycc_vector(rgb, y, cb, cr, n);
#endif
        rgb_to_ycc_plain(rgb + 3 * done, y + done, cb + done, cr + done, n - done);
    }

    // Subsampling of a component for the encoder, as libjpeg's: the
    // average of two samples across (4:2:2), rounded 0, 1, 0, 1… along the
    // row, or of four (4:2:0), rounded 1, 2, 1, 2…; out[x] from in[2x] and
    // in[2x + 1] (and the row below's), n outputs.
    namespace downsample {
        inline void h2v1_plain(const uint8_t* a, uint8_t* out, size_t n) noexcept {
            int bias = 0;
            for (size_t x = 0; x < n; ++x) {
                out[x] = uint8_t((a[2 * x] + a[2 * x + 1] + bias) >> 1);
                bias ^= 1;
            }
        }

        inline void h2v2_plain(const uint8_t* a, const uint8_t* b, uint8_t* out, size_t n) noexcept {
            int bias = 1;
            for (size_t x = 0; x < n; ++x) {
                out[x] = uint8_t((a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + bias) >> 2);
                bias ^= 3;
            }
        }

        // Eight outputs a step, from an even one: the biases alternate
        // within the vector as along the row
#if defined(SGCL_CODEC_NEON)
        inline size_t h2v1_vector(const uint8_t* a, uint8_t* out, size_t n) noexcept {
            const uint16x8_t bias = vreinterpretq_u16_u32(vdupq_n_u32(0x00010000));
            size_t x = 0;
            for (; x + 8 <= n; x += 8) {
                vst1_u8(out + x, vshrn_n_u16(vaddq_u16(vpaddlq_u8(vld1q_u8(a + 2 * x)), bias), 1));
            }
            return x;
        }

        inline size_t h2v2_vector(const uint8_t* a, const uint8_t* b, uint8_t* out, size_t n) noexcept {
            const uint16x8_t bias = vreinterpretq_u16_u32(vdupq_n_u32(0x00020001));
            size_t x = 0;
            for (; x + 8 <= n; x += 8) {
                const uint16x8_t s = vpadalq_u8(vpaddlq_u8(vld1q_u8(a + 2 * x)), vld1q_u8(b + 2 * x));
                vst1_u8(out + x, vshrn_n_u16(vaddq_u16(s, bias), 2));
            }
            return x;
        }
#elif defined(SGCL_CODEC_SSE2)
        // the sums of the byte pairs of 16 bytes, eight lanes of 16 bits
        SGCL_INLINE_HOT __m128i pairs(const uint8_t* p) noexcept {
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
            return _mm_add_epi16(_mm_and_si128(v, _mm_set1_epi16(0xFF)), _mm_srli_epi16(v, 8));
        }

        inline size_t h2v1_vector(const uint8_t* a, uint8_t* out, size_t n) noexcept {
            const __m128i bias = _mm_set1_epi32(0x00010000);
            size_t x = 0;
            for (; x + 8 <= n; x += 8) {
                const __m128i s = _mm_srli_epi16(_mm_add_epi16(pairs(a + 2 * x), bias), 1);
                _mm_storel_epi64(reinterpret_cast<__m128i*>(out + x), _mm_packus_epi16(s, s));
            }
            return x;
        }

        inline size_t h2v2_vector(const uint8_t* a, const uint8_t* b, uint8_t* out, size_t n) noexcept {
            const __m128i bias = _mm_set1_epi32(0x00020001);
            size_t x = 0;
            for (; x + 8 <= n; x += 8) {
                const __m128i s = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(pairs(a + 2 * x), pairs(b + 2 * x)), bias), 2);
                _mm_storel_epi64(reinterpret_cast<__m128i*>(out + x), _mm_packus_epi16(s, s));
            }
            return x;
        }
#endif

        SGCL_INLINE_HOT void h2v1(const uint8_t* a, uint8_t* out, size_t n) noexcept {
            size_t done = 0;
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
            done = h2v1_vector(a, out, n);
#endif
            // an even count done: the bias starts again at 0
            h2v1_plain(a + 2 * done, out + done, n - done);
        }

        SGCL_INLINE_HOT void h2v2(const uint8_t* a, const uint8_t* b, uint8_t* out, size_t n) noexcept {
            size_t done = 0;
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
            done = h2v2_vector(a, b, out, n);
#endif
            h2v2_plain(a + 2 * done, b + 2 * done, out + done, n - done);
        }
    }
}
