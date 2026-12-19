//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <sgcl/core/detail/os.h>
#include <sgcl/codec/detail/simd.h>

// The kernels of WebP lossless (VP8L) over rows of ARGB words (0xAARRGGBB):
// the inverse transforms that go over every pixel, and the words turned into
// the bytes of an image. Each has a plain loop, and a loop of 128-bit
// vectors on the codec's vector roads (simd.h: NEON, SSE2, no gate); the two
// give the same bytes, bit for bit.

namespace sgcl::inline v1::codec::detail::vp8l {
    // Each channel of a and b added, modulo 256
    SGCL_INLINE_HOT uint32_t add_pixels(uint32_t a, uint32_t b) noexcept {
        const uint32_t ag = (a & 0xff00ff00u) + (b & 0xff00ff00u);
        const uint32_t rb = (a & 0x00ff00ffu) + (b & 0x00ff00ffu);
        return (ag & 0xff00ff00u) | (rb & 0x00ff00ffu);
    }

    // RFC 9649's Average2 on each channel: (a + b) / 2, rounded down
    SGCL_INLINE_HOT uint32_t average2(uint32_t a, uint32_t b) noexcept {
        return (((a ^ b) & 0xfefefefeu) >> 1) + (a & b);
    }

    // ColorTransformDelta: the 3.5 fixed-point product of two signed bytes
    SGCL_INLINE_HOT int color_delta(int8_t t, int8_t c) noexcept {
        return (int(t) * int(c)) >> 5;
    }

    // The words as RGBA bytes
    SGCL_API void argb_to_rgba(const uint32_t* src, uint8_t* dst, size_t n) noexcept;

    // The words as RGB bytes, alpha dropped
    SGCL_API void argb_to_rgb(const uint32_t* src, uint8_t* dst, size_t n) noexcept;

    // The inverse of subtract green: green added to red and to blue
    SGCL_API void add_green(uint32_t* p, size_t n) noexcept;

    // The inverse color transform of n pixels under one element: the
    // element's green_to_red (its blue byte), green_to_blue (green) and
    // red_to_blue (red)
    SGCL_API void color_transform(uint32_t* p, size_t n, uint32_t element) noexcept;

    // The predictors that do not read the pixel to the left, over n pixels
    // of a row (cur, its residuals turned into pixels in place) under the
    // row above (top: top[-1] is TL, top[1] TR, all inside the image):
    // 0 black, 2 T, 3 TR, 4 TL, 8 Average2(TL, T), 9 Average2(T, TR). A
    // row of these needs no pixel before it, so it goes by vectors.
    SGCL_API void predict_top(unsigned mode, uint32_t* cur, const uint32_t* top, size_t n) noexcept;

    // The predictors that read the pixel to the left (RFC 9649 §4.1): 1 L,
    // 5 Average2(Average2(L, TR), T), 6 Average2(L, TL), 7 Average2(L, T),
    // 10 Average2(Average2(L, TL), Average2(T, TR)), 11 Select, 12
    // ClampAddSubtractFull, 13 ClampAddSubtractHalf. Each channel on its own.
    //
    // Select picks L when Σ|T − TL| < Σ|L − TL| over the channels, else T
    // (p − L is T − TL and p − T is L − TL for p = L + T − TL): the first
    // sum is of the row above alone. ClampAddSubtractFull is clamp(L + T −
    // TL); ClampAddSubtractHalf is clamp(a + (a − TL) / 2) with a =
    // Average2(L, T), the division C's (toward zero).
    SGCL_INLINE_HOT int channel_of(uint32_t v, unsigned shift) noexcept {
        return int((v >> shift) & 0xff);
    }

    SGCL_INLINE_HOT uint32_t clamp_channel(int v) noexcept {
        return uint32_t(v < 0 ? 0 : v > 255 ? 255 : v);
    }

    inline uint32_t select_plain(uint32_t L, uint32_t T, uint32_t TL) noexcept {
        int pl = 0, pt = 0;
        for (unsigned s = 0; s < 32; s += 8) {
            const int p = channel_of(L, s) + channel_of(T, s) - channel_of(TL, s);
            pl += std::abs(p - channel_of(L, s));
            pt += std::abs(p - channel_of(T, s));
        }
        return pl < pt ? L : T;
    }

    inline uint32_t clamp_full_plain(uint32_t a, uint32_t b, uint32_t c) noexcept {
        uint32_t r = 0;
        for (unsigned s = 0; s < 32; s += 8) {
            r |= clamp_channel(channel_of(a, s) + channel_of(b, s) - channel_of(c, s)) << s;
        }
        return r;
    }

    inline uint32_t clamp_half_plain(uint32_t a, uint32_t b) noexcept {
        uint32_t r = 0;
        for (unsigned s = 0; s < 32; s += 8) {
            const int ca = channel_of(a, s);
            r |= clamp_channel(ca + (ca - channel_of(b, s)) / 2) << s;
        }
        return r;
    }

    // One pixel's prediction by mode (the plain road, the modes above)
    SGCL_API uint32_t predict_left_plain(unsigned mode, uint32_t L, uint32_t T, uint32_t TL, uint32_t TR) noexcept;

    // n pixels of a row, cur[-1] the pixel to the left of the first and
    // top[-1 .. n] the row above (TR of the last is top[n], inside the
    // image: the caller leaves the row's last pixel, whose TR is the row's
    // first, to itself)
    inline void predict_left_run_plain(unsigned mode, uint32_t* cur, const uint32_t* top, size_t n) noexcept {
        for (size_t i = 0; i < n; ++i) {
            cur[i] = add_pixels(cur[i], predict_left_plain(mode, cur[ptrdiff_t(i) - 1], top[i], top[ptrdiff_t(i) - 1], top[i + 1]));
        }
    }

    namespace predict_run {
#if defined(SGCL_CODEC_NEON)
        // mode 1: each pixel the sum of the residuals so far and L, per
        // channel modulo 256: a prefix sum over four pixels (shifted by
        // one pixel, then by two) plus the carry from the vector before
        SGCL_API void left(uint32_t* cur, size_t n) noexcept;

        SGCL_INLINE_HOT uint8x8_t px(uint32_t v) noexcept {
            return vreinterpret_u8_u32(vdup_n_u32(v));
        }

        SGCL_INLINE_HOT uint32_t word(uint8x8_t v) noexcept {
            return vget_lane_u32(vreinterpret_u32_u8(v), 0);
        }

        // modes 12 and 13: one pixel at a time in the low four lanes
        template<unsigned Mode>
        inline void vector(uint32_t* cur, const uint32_t* top, size_t n) noexcept {
            uint32_t L = cur[-1];
            for (size_t i = 0; i < n; ++i) {
                const uint8x8_t T = px(top[i]), TL = px(top[ptrdiff_t(i) - 1]), l = px(L);
                uint32_t pred;
                if constexpr (Mode == 12) {
                    // T − TL wraps in 16 bits and reads back as the signed difference
                    const int16x8_t s = vreinterpretq_s16_u16(vsubl_u8(T, TL));
                    pred = word(vqmovun_s16(vaddq_s16(s, vreinterpretq_s16_u16(vmovl_u8(l)))));
                } else {
                    const int16x8_t a = vreinterpretq_s16_u16(vmovl_u8(vhadd_u8(l, T)));
                    const int16x8_t d = vsubq_s16(a, vreinterpretq_s16_u16(vmovl_u8(TL)));
                    // (a − TL) / 2 toward zero: add 1 to a negative d first
                    const int16x8_t half = vshrq_n_s16(vsubq_s16(d, vshrq_n_s16(d, 15)), 1);
                    pred = word(vqmovun_s16(vaddq_s16(a, half)));
                }
                L = add_pixels(cur[i], pred);
                cur[i] = L;
            }
        }
#elif defined(SGCL_CODEC_SSE2)
        SGCL_API void left(uint32_t* cur, size_t n) noexcept;

        template<unsigned Mode>
        inline void vector(uint32_t* cur, const uint32_t* top, size_t n) noexcept {
            const __m128i zero = _mm_setzero_si128();
            uint32_t L = cur[-1];
            for (size_t i = 0; i < n; ++i) {
                const __m128i T = _mm_cvtsi32_si128(int(top[i])), TL = _mm_cvtsi32_si128(int(top[ptrdiff_t(i) - 1]));
                const __m128i l = _mm_cvtsi32_si128(int(L));
                uint32_t pred;
                if constexpr (Mode == 12) {
                    const __m128i s = _mm_sub_epi16(_mm_add_epi16(_mm_unpacklo_epi8(l, zero), _mm_unpacklo_epi8(T, zero)), _mm_unpacklo_epi8(TL, zero));
                    pred = uint32_t(_mm_cvtsi128_si32(_mm_packus_epi16(s, s)));
                } else {
                    // Average2 rounded down: PAVGB rounds up, the odd sums' bit taken back
                    const __m128i avg = _mm_sub_epi8(_mm_avg_epu8(l, T), _mm_and_si128(_mm_xor_si128(l, T), _mm_set1_epi8(1)));
                    const __m128i a = _mm_unpacklo_epi8(avg, zero);
                    const __m128i d = _mm_sub_epi16(a, _mm_unpacklo_epi8(TL, zero));
                    const __m128i half = _mm_srai_epi16(_mm_sub_epi16(d, _mm_srai_epi16(d, 15)), 1);
                    const __m128i v = _mm_add_epi16(a, half);
                    pred = uint32_t(_mm_cvtsi128_si32(_mm_packus_epi16(v, v)));
                }
                L = add_pixels(cur[i], pred);
                cur[i] = L;
            }
        }
#endif
    }

    // The encoder's residuals: n pixels of a row (cur, with cur[-1] and
    // top[-1 .. n] as above) minus their prediction by `mode` (any of the
    // 14), into out; nothing depends on a residual, so every mode goes by
    // vectors of four pixels (NEON, SSE2): the averages by halving adds,
    // Select's sums by pairwise adds of absolute differences, the clamps by
    // saturating narrows
    SGCL_INLINE_HOT uint32_t predict_any(unsigned mode, uint32_t L, uint32_t T, uint32_t TL, uint32_t TR) noexcept {
        switch (mode) {
            case 0: return 0xff000000u;
            case 2: return T;
            case 3: return TR;
            case 4: return TL;
            case 8: return average2(TL, T);
            case 9: return average2(T, TR);
            default: return predict_left_plain(mode, L, T, TL, TR);
        }
    }

    // Each channel of a minus b, modulo 256
    SGCL_INLINE_HOT uint32_t sub_pixels(uint32_t a, uint32_t b) noexcept {
        const uint32_t ag = 0x00ff00ffu + (a & 0xff00ff00u) - (b & 0xff00ff00u);
        const uint32_t rb = 0xff00ff00u + (a & 0x00ff00ffu) - (b & 0x00ff00ffu);
        return (ag & 0xff00ff00u) | (rb & 0x00ff00ffu);
    }

    inline void residuals_plain(unsigned mode, const uint32_t* cur, const uint32_t* top, uint32_t* out, size_t n) noexcept {
        for (size_t i = 0; i < n; ++i) {
            out[i] = sub_pixels(cur[i], predict_any(mode, cur[ptrdiff_t(i) - 1], top[i], top[ptrdiff_t(i) - 1], top[i + 1]));
        }
    }

    SGCL_API void residuals(unsigned mode, const uint32_t* cur, const uint32_t* top, uint32_t* out, size_t n) noexcept;

    // The dispatching entry: the vector runs where they win against the
    // plain one (ab_vp8l_modes on a photo's rows: mode 1 0.32, 12 0.67, 13
    // 0.66); Select (11, 1.16) and the averages (5, 6, 7, 10, 0.98-1.01)
    // stay with the plain run
    SGCL_API void predict_left_run(unsigned mode, uint32_t* cur, const uint32_t* top, size_t n) noexcept;
}
