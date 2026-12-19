//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/hash/detail/xxh3.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/hash/detail/bytes.h>
#include <sgcl/hash/detail/wide.h>
#include <sgcl/hash/detail/xxh3.h>
#include <sgcl/hash/detail/xxhash.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::hash::detail {
    void xxh3_derive_secret(unsigned char (&out)[Xxh3SecretSize], uint64_t seed) noexcept {
        for (size_t i = 0; i < Xxh3SecretSize; i += 16) {
            const uint64_t even = load_le64(Xxh3Secret + i) + seed;
            const uint64_t odd = load_le64(Xxh3Secret + i + 8) - seed;
            for (size_t k = 0; k < 8; ++k) {
                out[i + k] = (unsigned char)(even >> (8 * k));
                out[i + 8 + k] = (unsigned char)(odd >> (8 * k));
            }
        }
    }

#if (defined(SGCL_HASH_XXH3_X86))
    void xxh3_scramble_lanes(uint64_t* acc, const unsigned char* s) noexcept {
        for (size_t i = 0; i < 8; ++i) {
            uint64_t a = acc[i];
            a ^= a >> 47;
            a ^= load_le64(s + 8 * i);
            acc[i] = a * Xxh32Prime1;
        }
    }

    size_t xxh3_stripes_sse2(uint64_t* acc, const unsigned char* p, size_t count, size_t first, const unsigned char* secret) noexcept {
        __m128i a[4];
        for (size_t j = 0; j < 4; ++j) {
            a[j] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(acc + 2 * j));
        }
        for (size_t k = 0; k < count; ++k) {
            const unsigned char* d = p + Xxh3StripeSize * k;
            const unsigned char* sec = secret + 8 * first;
            for (size_t j = 0; j < 4; ++j) {
                const __m128i data = _mm_loadu_si128(reinterpret_cast<const __m128i*>(d + 16 * j));
                const __m128i keyed = _mm_xor_si128(data, _mm_loadu_si128(reinterpret_cast<const __m128i*>(sec + 16 * j)));
                const __m128i product = _mm_mul_epu32(keyed, _mm_srli_epi64(keyed, 32));
                a[j] = _mm_add_epi64(_mm_add_epi64(a[j], _mm_shuffle_epi32(data, 0x4E)), product);
            }
            if (++first == Xxh3StripesPerBlock) {
                for (size_t j = 0; j < 4; ++j) {
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(acc + 2 * j), a[j]);
                }
                xxh3_scramble_lanes(acc, secret + Xxh3ScrambleAt);
                for (size_t j = 0; j < 4; ++j) {
                    a[j] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(acc + 2 * j));
                }
                first = 0;
            }
        }
        for (size_t j = 0; j < 4; ++j) {
            _mm_storeu_si128(reinterpret_cast<__m128i*>(acc + 2 * j), a[j]);
        }
        return first;
    }

    SGCL_TARGET_X86_WIDE size_t xxh3_stripes_avx2(uint64_t* acc, const unsigned char* p, size_t count, size_t first, const unsigned char* secret) noexcept {
        __m256i a[2];
        for (size_t j = 0; j < 2; ++j) {
            a[j] = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(acc + 4 * j));
        }
        for (size_t k = 0; k < count; ++k) {
            const unsigned char* d = p + Xxh3StripeSize * k;
            const unsigned char* sec = secret + 8 * first;
            for (size_t j = 0; j < 2; ++j) {
                const __m256i data = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(d + 32 * j));
                const __m256i keyed = _mm256_xor_si256(data, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sec + 32 * j)));
                const __m256i product = _mm256_mul_epu32(keyed, _mm256_srli_epi64(keyed, 32));
                a[j] = _mm256_add_epi64(_mm256_add_epi64(a[j], _mm256_shuffle_epi32(data, 0x4E)), product);
            }
            if (++first == Xxh3StripesPerBlock) {
                for (size_t j = 0; j < 2; ++j) {
                    _mm256_storeu_si256(reinterpret_cast<__m256i*>(acc + 4 * j), a[j]);
                }
                xxh3_scramble_lanes(acc, secret + Xxh3ScrambleAt);
                for (size_t j = 0; j < 2; ++j) {
                    a[j] = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(acc + 4 * j));
                }
                first = 0;
            }
        }
        for (size_t j = 0; j < 2; ++j) {
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(acc + 4 * j), a[j]);
        }
        return first;
    }
#endif

    void Xxh3Lanes::stripe(const unsigned char* p, const unsigned char* s) noexcept {
        for (size_t i = 0; i < 8; ++i) {
            const uint64_t data = load_le64(p + 8 * i);
            const uint64_t keyed = data ^ load_le64(s + 8 * i);
            acc[i ^ 1] += data;
            acc[i] += (keyed & 0xffffffffu) * (keyed >> 32);
        }
    }

    void Xxh3Lanes::scramble(const unsigned char* s) noexcept {
        for (size_t i = 0; i < 8; ++i) {
            uint64_t a = acc[i];
            a ^= a >> 47;
            a ^= load_le64(s + 8 * i);
            acc[i] = a * Xxh32Prime1;
        }
    }

    size_t Xxh3Lanes::stripes(const unsigned char* p, size_t count, size_t first, const unsigned char* secret) noexcept {
#if defined(SGCL_HASH_XXH3_NEON)
        // The lanes in four vectors of two, the whole run of stripes:
        // a stripe is four loads, four XORs, four narrowings of each
        // half and four widening products, and the words swapped
        // within each pair for the neighbour's sum. The compiler does
        // not find this in the loop of stripe() (it keeps eight scalar
        // multiply-adds)
        uint64x2_t a[4];
        for (size_t j = 0; j < 4; ++j) {
            a[j] = vld1q_u64(acc + 2 * j);
        }
        for (size_t k = 0; k < count; ++k) {
            const unsigned char* d = p + Xxh3StripeSize * k;
            const unsigned char* s = secret + 8 * first;
            for (size_t j = 0; j < 4; ++j) {
                const uint64x2_t data = vreinterpretq_u64_u8(vld1q_u8(d + 16 * j));
                const uint64x2_t keyed = veorq_u64(data, vreinterpretq_u64_u8(vld1q_u8(s + 16 * j)));
                const uint64x2_t product = vmull_u32(vmovn_u64(keyed), vshrn_n_u64(keyed, 32));
                a[j] = vaddq_u64(vaddq_u64(a[j], vextq_u64(data, data, 1)), product);
            }
            if (++first == Xxh3StripesPerBlock) {
                for (size_t j = 0; j < 4; ++j) {
                    vst1q_u64(acc + 2 * j, a[j]);
                }
                scramble(secret + Xxh3ScrambleAt);
                for (size_t j = 0; j < 4; ++j) {
                    a[j] = vld1q_u64(acc + 2 * j);
                }
                first = 0;
            }
        }
        for (size_t j = 0; j < 4; ++j) {
            vst1q_u64(acc + 2 * j, a[j]);
        }
#elif defined(SGCL_HASH_XXH3_X86)
        if (count >= 4 && sgcl::detail::cpu::wide()) {
            return xxh3_stripes_avx2(acc, p, count, first, secret);
        }
        return xxh3_stripes_sse2(acc, p, count, first, secret);
#else
        for (size_t k = 0; k < count; ++k) {
            stripe(p + Xxh3StripeSize * k, secret + 8 * first);
            if (++first == Xxh3StripesPerBlock) {
                scramble(secret + Xxh3ScrambleAt);
                first = 0;
            }
        }
#endif
        return first;
    }

    uint64_t Xxh3Lanes::merge(const unsigned char* s, uint64_t start) const noexcept {
        uint64_t h = start;
        for (size_t i = 0; i < 4; ++i) {
            h += fold_product(acc[2 * i] ^ load_le64(s + 16 * i), acc[2 * i + 1] ^ load_le64(s + 16 * i + 8));
        }
        return xxh3_avalanche(h);
    }
}
