//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The blocks of Adler-32 (sgcl/hash/adler32.h says the arithmetic)
#include <sgcl/hash/adler32.h>

#include <cstddef>
#include <cstdint>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace sgcl::inline v1::hash::detail {
    namespace {
        // The weights of a block's bytes in b: 32 for the first, 1 for the last
        alignas(16) constexpr uint16_t AdlerWeights[32] = {32, 31, 30, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17,
                                                           16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1};

#if defined(__SSE2__) && !defined(__ARM_NEON)
        // A column of a run in a signed 16-bit lane: 128 blocks of 255
        inline constexpr size_t AdlerSse2RunBlocks = 128;
        static_assert(AdlerSse2RunBlocks * 255 <= 32767 && AdlerSse2RunBlocks <= AdlerRunBlocks);

        inline uint32_t sum_lanes(__m128i v) noexcept {
            v = _mm_add_epi32(v, _mm_shuffle_epi32(v, 0x4E));
            v = _mm_add_epi32(v, _mm_shuffle_epi32(v, 0xB1));
            return uint32_t(_mm_cvtsi128_si32(v));
        }
#endif
    }

    uint32_t adler_blocks(uint32_t a, uint32_t b, const unsigned char* p, size_t n) noexcept {
#if defined(__ARM_NEON)
        constexpr size_t run_blocks = AdlerRunBlocks;
#elif defined(__SSE2__)
        constexpr size_t run_blocks = AdlerSse2RunBlocks;
#else
        constexpr size_t run_blocks = AdlerRunBlocks;
#endif
        while (n >= AdlerBlock) {
            const size_t blocks = (n < run_blocks * AdlerBlock ? n : run_blocks * AdlerBlock) / AdlerBlock;
            n -= blocks * AdlerBlock;
            uint32_t sum;        // the bytes of the run
            uint32_t earlier;    // Σ over its blocks of the bytes before each
            uint32_t weighted;   // Σ over its blocks of Σ (32 − i)·xi
#if defined(__ARM_NEON)
            uint32x4_t s = vdupq_n_u32(0);
            uint32x4_t e = vdupq_n_u32(0);
            uint16x8_t c0 = vdupq_n_u16(0), c1 = c0, c2 = c0, c3 = c0;   // the 32 columns
            for (size_t k = 0; k < blocks; ++k, p += AdlerBlock) {
                const uint8x16_t lo = vld1q_u8(p);
                const uint8x16_t hi = vld1q_u8(p + 16);
                e = vaddq_u32(e, s);
                s = vpadalq_u16(s, vpadalq_u8(vpaddlq_u8(lo), hi));
                c0 = vaddw_u8(c0, vget_low_u8(lo));
                c1 = vaddw_high_u8(c1, lo);
                c2 = vaddw_u8(c2, vget_low_u8(hi));
                c3 = vaddw_high_u8(c3, hi);
            }
            uint32x4_t w = vmull_u16(vget_low_u16(c0), vld1_u16(AdlerWeights));
            w = vmlal_high_u16(w, c0, vld1q_u16(AdlerWeights));
            w = vmlal_u16(w, vget_low_u16(c1), vld1_u16(AdlerWeights + 8));
            w = vmlal_high_u16(w, c1, vld1q_u16(AdlerWeights + 8));
            w = vmlal_u16(w, vget_low_u16(c2), vld1_u16(AdlerWeights + 16));
            w = vmlal_high_u16(w, c2, vld1q_u16(AdlerWeights + 16));
            w = vmlal_u16(w, vget_low_u16(c3), vld1_u16(AdlerWeights + 24));
            w = vmlal_high_u16(w, c3, vld1q_u16(AdlerWeights + 24));
            sum = vaddvq_u32(s);
            earlier = vaddvq_u32(e);
            weighted = vaddvq_u32(w);
#elif defined(__SSE2__)
            const __m128i zero = _mm_setzero_si128();
            __m128i s = zero, e = zero;
            __m128i c0 = zero, c1 = zero, c2 = zero, c3 = zero;
            for (size_t k = 0; k < blocks; ++k, p += AdlerBlock) {
                const __m128i lo = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
                const __m128i hi = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 16));
                e = _mm_add_epi32(e, s);
                s = _mm_add_epi32(s, _mm_add_epi32(_mm_sad_epu8(lo, zero), _mm_sad_epu8(hi, zero)));
                c0 = _mm_add_epi16(c0, _mm_unpacklo_epi8(lo, zero));
                c1 = _mm_add_epi16(c1, _mm_unpackhi_epi8(lo, zero));
                c2 = _mm_add_epi16(c2, _mm_unpacklo_epi8(hi, zero));
                c3 = _mm_add_epi16(c3, _mm_unpackhi_epi8(hi, zero));
            }
            auto weights = [](size_t at) { return _mm_load_si128(reinterpret_cast<const __m128i*>(AdlerWeights + at)); };
            const __m128i w = _mm_add_epi32(_mm_add_epi32(_mm_madd_epi16(c0, weights(0)), _mm_madd_epi16(c1, weights(8))),
                                            _mm_add_epi32(_mm_madd_epi16(c2, weights(16)), _mm_madd_epi16(c3, weights(24))));
            sum = sum_lanes(s);
            earlier = sum_lanes(e);
            weighted = sum_lanes(w);
#else
            sum = earlier = weighted = 0;
            for (size_t k = 0; k < blocks; ++k, p += AdlerBlock) {
                uint32_t block_sum = 0;
                uint32_t block_weighted = 0;
                for (size_t i = 0; i < AdlerBlock; ++i) {
                    block_sum += p[i];
                    block_weighted += uint32_t(AdlerBlock - i) * p[i];
                }
                earlier += sum;
                sum += block_sum;
                weighted += block_weighted;
            }
#endif
            b += uint32_t(AdlerBlock) * (a * uint32_t(blocks) + earlier) + weighted;
            a += sum;
            a %= AdlerModulus;
            b %= AdlerModulus;
        }
        for (size_t i = 0; i < n; ++i) {
            a += p[i];
            b += a;
        }
        a %= AdlerModulus;
        b %= AdlerModulus;
        return (b << 16) | a;
    }
}
