//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the two loops of an Arrow
// batch's validation that run over every value of a column (arrow_read.cpp:
// validate) — offsets that must never decrease, dictionary indices that
// must lie inside their dictionary — four values at a time (NEON on arm64,
// SSE2 on x86-64; 64-bit lanes on NEON alone, SSE2 has no 64-bit compare),
// each beside its plain loop. SGCL_ARROW_SCALAR defined at compile time
// selects the plain loops everywhere (the A/B of the pair: ab-pairs.md).
#include <cstdint>
#include <cstring>
#include <type_traits>

#if !defined(SGCL_ARROW_SCALAR)
#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define SGCL_ARROW_NEON 1
#elif defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define SGCL_ARROW_SSE2 1
#endif
#endif

namespace sgcl::inline v1::office::detail::arrow_simd {
    template<class T>
    inline T value(const uint8_t* p, uint64_t i) noexcept {
        T v;
        std::memcpy(&v, p + i * sizeof(T), sizeof(T));   // a fixed size: the format's little-endian values
        return v;
    }

    // The first i in [from, n) with p[i] > p[i + 1] (n + 1 values of T at p), or n
    template<class T>
    inline uint64_t first_descent_scalar(const uint8_t* p, uint64_t from, uint64_t n) noexcept {
        for (uint64_t i = from; i < n; ++i) {
            if (value<T>(p, i) > value<T>(p, i + 1)) {
                return i;
            }
        }
        return n;
    }

    template<class T>
    inline uint64_t first_descent(const uint8_t* p, uint64_t n) noexcept {
        static_assert(std::is_same_v<T, int32_t> || std::is_same_v<T, int64_t>);
        uint64_t i = 0;
#if defined(SGCL_ARROW_NEON)
        if constexpr (std::is_same_v<T, int32_t>) {
            for (; i + 4 <= n; i += 4) {
                // loaded as bytes: a buffer of the input need not be aligned
                int32x4_t a = vreinterpretq_s32_u8(vld1q_u8(p + i * 4));
                int32x4_t b = vreinterpretq_s32_u8(vld1q_u8(p + (i + 1) * 4));
                if (vmaxvq_u32(vcgtq_s32(a, b))) {
                    return first_descent_scalar<T>(p, i, i + 4);
                }
            }
        } else {
            for (; i + 2 <= n; i += 2) {
                int64x2_t a = vreinterpretq_s64_u8(vld1q_u8(p + i * 8));
                int64x2_t b = vreinterpretq_s64_u8(vld1q_u8(p + (i + 1) * 8));
                uint64x2_t gt = vcgtq_s64(a, b);
                if (vgetq_lane_u64(gt, 0) | vgetq_lane_u64(gt, 1)) {
                    return first_descent_scalar<T>(p, i, i + 2);
                }
            }
        }
#elif defined(SGCL_ARROW_SSE2)
        if constexpr (std::is_same_v<T, int32_t>) {
            for (; i + 4 <= n; i += 4) {
                __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i * 4));
                __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + (i + 1) * 4));
                if (_mm_movemask_epi8(_mm_cmpgt_epi32(a, b))) {
                    return first_descent_scalar<T>(p, i, i + 4);
                }
            }
        }
#endif
        return first_descent_scalar<T>(p, i, n);
    }

    // The first i in [from, n) whose value of T lies outside [0, size), or
    // n (the caller skips the null slots, whose values mean nothing)
    template<class T>
    inline uint64_t first_outside_scalar(const uint8_t* p, uint64_t from, uint64_t n, uint64_t size) noexcept {
        for (uint64_t i = from; i < n; ++i) {
            T v = value<T>(p, i);
            if (v < 0 || uint64_t(v) >= size) {
                return i;
            }
        }
        return n;
    }

    template<class T>
    inline uint64_t first_outside(const uint8_t* p, uint64_t from, uint64_t n, uint64_t size) noexcept {
        static_assert(std::is_same_v<T, int32_t> || std::is_same_v<T, int64_t>);
        uint64_t i = from;
#if defined(SGCL_ARROW_NEON)
        // as unsigned, a negative value is past any bound up to 2^(bits-1): one compare
        if constexpr (std::is_same_v<T, int32_t>) {
            uint32x4_t bound = vdupq_n_u32(uint32_t(size < (uint64_t(1) << 31) ? size : (uint64_t(1) << 31)));
            for (; i + 4 <= n; i += 4) {
                uint32x4_t v = vreinterpretq_u32_u8(vld1q_u8(p + i * 4));
                if (vmaxvq_u32(vcgeq_u32(v, bound))) {
                    return first_outside_scalar<T>(p, i, i + 4, size);
                }
            }
        } else {
            uint64x2_t bound = vdupq_n_u64(size < (uint64_t(1) << 63) ? size : (uint64_t(1) << 63));
            for (; i + 2 <= n; i += 2) {
                uint64x2_t ge = vcgeq_u64(vreinterpretq_u64_u8(vld1q_u8(p + i * 8)), bound);
                if (vgetq_lane_u64(ge, 0) | vgetq_lane_u64(ge, 1)) {
                    return first_outside_scalar<T>(p, i, i + 2, size);
                }
            }
        }
#elif defined(SGCL_ARROW_SSE2)
        if constexpr (std::is_same_v<T, int32_t>) {
            // the unsigned compare made signed by the sign bit flipped on both sides
            uint32_t b = uint32_t(size < (uint64_t(1) << 31) ? size : (uint64_t(1) << 31));
            __m128i flip = _mm_set1_epi32(int32_t(0x80000000u));
            __m128i last = _mm_xor_si128(_mm_set1_epi32(int32_t(b - 1)), flip);   // size 0: every value outside
            for (; i + 4 <= n && b; i += 4) {
                __m128i v = _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i * 4)), flip);
                if (_mm_movemask_epi8(_mm_cmpgt_epi32(v, last))) {
                    return first_outside_scalar<T>(p, i, i + 4, size);
                }
            }
        }
#endif
        return first_outside_scalar<T>(p, i, n, size);
    }
}
