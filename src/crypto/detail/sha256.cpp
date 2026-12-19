//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/sha256.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/cpu.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/detail/sha256.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::crypto::detail {
    void sha256_compress_portable(uint32_t* h, const unsigned char* p, size_t blocks) noexcept {
        for (; blocks != 0; --blocks, p += 64) {
            uint32_t w[16];
            for (int i = 0; i < 16; ++i) {
                w[i] = load_be32(p + 4 * i);
            }
            uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
            for (int t = 0; t < 64; ++t) {
                if (t >= 16) {
                    uint32_t w15 = w[(t - 15) & 15], w2 = w[(t - 2) & 15];
                    uint32_t s0 = std::rotr(w15, 7) ^ std::rotr(w15, 18) ^ (w15 >> 3);
                    uint32_t s1 = std::rotr(w2, 17) ^ std::rotr(w2, 19) ^ (w2 >> 10);
                    w[t & 15] += s0 + w[(t - 7) & 15] + s1;
                }
                uint32_t t1 = hh + (std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25)) + ((e & f) ^ (~e & g))
                            + sha256_k[t] + w[t & 15];
                uint32_t t2 = (std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
                hh = g;
                g = f;
                f = e;
                e = d + t1;
                d = c;
                c = b;
                b = a;
                a = t1 + t2;
            }
            h[0] += a;
            h[1] += b;
            h[2] += c;
            h[3] += d;
            h[4] += e;
            h[5] += f;
            h[6] += g;
            h[7] += hh;
        }
    }

#if (defined(SGCL_CRYPTO_ARM64))
    SGCL_TARGET_ARM64_CRYPTO void sha256_compress_arm64(uint32_t* h, const unsigned char* p, size_t blocks) noexcept {
        uint32x4_t abcd = vld1q_u32(h);
        uint32x4_t efgh = vld1q_u32(h + 4);
        for (; blocks != 0; --blocks, p += 64) {
            const uint32x4_t abcd0 = abcd;
            const uint32x4_t efgh0 = efgh;
            uint32x4_t m[4];
            for (int i = 0; i < 4; ++i) {
                m[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 16 * i)));
            }
            [&]<size_t... Q>(std::index_sequence<Q...>) SGCL_INLINE_ARM64_CRYPTO {
                auto round = [&]<size_t R>(std::integral_constant<size_t, R>) SGCL_INLINE_ARM64_CRYPTO {
                    uint32x4_t t = vaddq_u32(m[R % 4], vld1q_u32(sha256_k + 4 * R));
                    uint32x4_t old = abcd;
                    abcd = vsha256hq_u32(abcd, efgh, t);
                    efgh = vsha256h2q_u32(efgh, old, t);
                    if constexpr (R < 12) {
                        m[R % 4] = vsha256su1q_u32(vsha256su0q_u32(m[R % 4], m[(R + 1) % 4]), m[(R + 2) % 4], m[(R + 3) % 4]);
                    }
                };
                (round(std::integral_constant<size_t, Q>()), ...);
            }(std::make_index_sequence<16>());
            abcd = vaddq_u32(abcd, abcd0);
            efgh = vaddq_u32(efgh, efgh0);
        }
        vst1q_u32(h, abcd);
        vst1q_u32(h + 4, efgh);
    }
#endif

#if (defined(SGCL_CRYPTO_X86))
    SGCL_TARGET_X86_SHA void sha256_compress_x86(uint32_t* h, const unsigned char* p, size_t blocks) noexcept {
        const __m128i swap = _mm_set_epi64x(0x0c0d0e0f08090a0bll, 0x0405060700010203ll);   // each word's bytes reversed
        __m128i t = _mm_loadu_si128(reinterpret_cast<const __m128i*>(h));                   // DCBA
        __m128i state1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(h + 4));          // HGFE
        t = _mm_shuffle_epi32(t, 0xB1);                                                     // CDAB
        state1 = _mm_shuffle_epi32(state1, 0x1B);                                           // EFGH
        __m128i state0 = _mm_alignr_epi8(t, state1, 8);                                     // ABEF
        state1 = _mm_blend_epi16(state1, t, 0xF0);                                          // CDGH
        for (; blocks > 0; --blocks, p += 64) {
            const __m128i save0 = state0, save1 = state1;
            __m128i m[4];
            for (int g = 0; g < 16; ++g) {
                __m128i& x = m[g % 4];
                if (g < 4) {
                    x = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 16 * g)), swap);
                } else {
                    x = _mm_sha256msg1_epu32(x, m[(g + 1) % 4]);
                    x = _mm_add_epi32(x, _mm_alignr_epi8(m[(g + 3) % 4], m[(g + 2) % 4], 4));
                    x = _mm_sha256msg2_epu32(x, m[(g + 3) % 4]);
                }
                __m128i wk = _mm_add_epi32(x, _mm_load_si128(reinterpret_cast<const __m128i*>(sha256_k + 4 * g)));
                state1 = _mm_sha256rnds2_epu32(state1, state0, wk);
                wk = _mm_shuffle_epi32(wk, 0x0E);
                state0 = _mm_sha256rnds2_epu32(state0, state1, wk);
            }
            state0 = _mm_add_epi32(state0, save0);
            state1 = _mm_add_epi32(state1, save1);
        }
        t = _mm_shuffle_epi32(state0, 0x1B);                                                // FEBA
        state1 = _mm_shuffle_epi32(state1, 0xB1);                                           // DCHG
        state0 = _mm_blend_epi16(t, state1, 0xF0);                                          // DCBA
        state1 = _mm_alignr_epi8(state1, t, 8);                                             // HGFE
        _mm_storeu_si128(reinterpret_cast<__m128i*>(h), state0);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(h + 4), state1);
    }
#endif

#if defined(SGCL_CRYPTO_X86)
    namespace {
        // σ0 of four words: rotr 7 ^ rotr 18 ^ shr 3
        SGCL_INLINE_X86_WIDE __m128i sha256_sigma0x4(__m128i x) noexcept {
            const __m128i r7 = _mm_or_si128(_mm_srli_epi32(x, 7), _mm_slli_epi32(x, 25));
            const __m128i r18 = _mm_or_si128(_mm_srli_epi32(x, 18), _mm_slli_epi32(x, 14));
            return _mm_xor_si128(_mm_xor_si128(r7, r18), _mm_srli_epi32(x, 3));
        }

        // σ1 (rotr 17 ^ rotr 19 ^ shr 10) of the words in lanes 0 and 2,
        // each copied into its 64-bit lane's high half so that a 64-bit
        // shift right is a 32-bit rotation of the low half; the values in
        // lanes 0 and 2
        SGCL_INLINE_X86_WIDE __m128i sha256_sigma1_even(__m128i doubled) noexcept {
            return _mm_xor_si128(_mm_xor_si128(_mm_srli_epi64(doubled, 17), _mm_srli_epi64(doubled, 19)), _mm_srli_epi32(doubled, 10));
        }
    }

    SGCL_TARGET_X86_WIDE void sha256_compress_wide(uint32_t* h, const unsigned char* p, size_t blocks) noexcept {
        const __m128i swap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
        const __m128i low_half = _mm_setr_epi32(-1, -1, 0, 0);
        alignas(16) uint32_t wk[64];
        for (; blocks != 0; --blocks, p += 64) {
            __m128i x[4];
            for (int i = 0; i < 4; ++i) {
                x[i] = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 16 * i)), swap);
                _mm_store_si128(reinterpret_cast<__m128i*>(wk + 4 * i),
                                _mm_add_epi32(x[i], _mm_load_si128(reinterpret_cast<const __m128i*>(sha256_k + 4 * i))));
            }
            for (int q = 4; q < 16; ++q) {
                // W[t..t+3] = W[t-16..] + σ0(W[t-15..]) + W[t-7..] + σ1(W[t-2..])
                __m128i t = _mm_add_epi32(_mm_add_epi32(x[0], sha256_sigma0x4(_mm_alignr_epi8(x[1], x[0], 4))), _mm_alignr_epi8(x[3], x[2], 4));
                // lanes 0, 1: σ1 of W[t-2], W[t-1] (x[3]'s lanes 2, 3)
                __m128i s1 = sha256_sigma1_even(_mm_shuffle_epi32(x[3], _MM_SHUFFLE(3, 3, 2, 2)));
                t = _mm_add_epi32(t, _mm_and_si128(_mm_shuffle_epi32(s1, _MM_SHUFFLE(3, 3, 2, 0)), low_half));
                // lanes 2, 3: σ1 of the two words just made
                s1 = sha256_sigma1_even(_mm_shuffle_epi32(t, _MM_SHUFFLE(1, 1, 0, 0)));
                t = _mm_add_epi32(t, _mm_andnot_si128(low_half, _mm_shuffle_epi32(s1, _MM_SHUFFLE(2, 0, 3, 3))));
                x[0] = x[1];
                x[1] = x[2];
                x[2] = x[3];
                x[3] = t;
                _mm_store_si128(reinterpret_cast<__m128i*>(wk + 4 * q),
                                _mm_add_epi32(t, _mm_load_si128(reinterpret_cast<const __m128i*>(sha256_k + 4 * q))));
            }
            uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
            for (int t = 0; t < 64; ++t) {
                const uint32_t t1 = hh + (std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25)) + ((e & f) ^ (~e & g)) + wk[t];
                const uint32_t t2 = (std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
                hh = g;
                g = f;
                f = e;
                e = d + t1;
                d = c;
                c = b;
                b = a;
                a = t1 + t2;
            }
            h[0] += a;
            h[1] += b;
            h[2] += c;
            h[3] += d;
            h[4] += e;
            h[5] += f;
            h[6] += g;
            h[7] += hh;
        }
    }
#endif
}
