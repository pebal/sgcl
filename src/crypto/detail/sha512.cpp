//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/sha512.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/cpu.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/detail/sha512.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::crypto::detail {
    void sha512_compress_portable(uint64_t* h, const unsigned char* p, size_t blocks) noexcept {
        for (; blocks != 0; --blocks, p += 128) {
            uint64_t w[16];
            for (int i = 0; i < 16; ++i) {
                w[i] = load_be64(p + 8 * i);
            }
            uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
            for (int t = 0; t < 80; ++t) {
                if (t >= 16) {
                    uint64_t w15 = w[(t - 15) & 15], w2 = w[(t - 2) & 15];
                    uint64_t s0 = std::rotr(w15, 1) ^ std::rotr(w15, 8) ^ (w15 >> 7);
                    uint64_t s1 = std::rotr(w2, 19) ^ std::rotr(w2, 61) ^ (w2 >> 6);
                    w[t & 15] += s0 + w[(t - 7) & 15] + s1;
                }
                uint64_t t1 = hh + (std::rotr(e, 14) ^ std::rotr(e, 18) ^ std::rotr(e, 41)) + ((e & f) ^ (~e & g))
                            + sha512_k[t] + w[t & 15];
                uint64_t t2 = (std::rotr(a, 28) ^ std::rotr(a, 34) ^ std::rotr(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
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
    SGCL_TARGET_ARM64_SHA3 void sha512_compress_arm64(uint64_t* h, const unsigned char* p, size_t blocks) noexcept {
        // which of the five registers is ab, cd, ef, gh and the free one, round by round
        static constexpr int order[5][5] = {{0, 1, 2, 3, 4}, {3, 0, 4, 2, 1}, {2, 3, 1, 4, 0}, {4, 2, 0, 1, 3}, {1, 4, 3, 0, 2}};
        uint64x2_t s[5];
        s[0] = vld1q_u64(h);
        s[1] = vld1q_u64(h + 2);
        s[2] = vld1q_u64(h + 4);
        s[3] = vld1q_u64(h + 6);
        for (; blocks != 0; --blocks, p += 128) {
            const uint64x2_t ab0 = s[0], cd0 = s[1], ef0 = s[2], gh0 = s[3];
            uint64x2_t m[8];
            for (int i = 0; i < 8; ++i) {
                m[i] = vreinterpretq_u64_u8(vrev64q_u8(vld1q_u8(p + 16 * i)));
            }
            [&]<size_t... J>(std::index_sequence<J...>) SGCL_INLINE_ARM64_SHA3 {
                auto round = [&]<size_t R>(std::integral_constant<size_t, R>) SGCL_INLINE_ARM64_SHA3 {
                    constexpr int ab = order[R % 5][0], cd = order[R % 5][1], ef = order[R % 5][2];
                    constexpr int gh = order[R % 5][3], next = order[R % 5][4];
                    uint64x2_t kw = vaddq_u64(m[R % 8], vld1q_u64(sha512_k + 2 * R));
                    kw = vextq_u64(kw, kw, 1);
                    uint64x2_t fg = vextq_u64(s[ef], s[gh], 1);
                    uint64x2_t de = vextq_u64(s[cd], s[ef], 1);
                    s[gh] = vaddq_u64(s[gh], kw);
                    s[gh] = vsha512hq_u64(s[gh], fg, de);
                    s[next] = vaddq_u64(s[cd], s[gh]);
                    s[gh] = vsha512h2q_u64(s[gh], s[cd], s[ab]);
                    if constexpr (R < 32) {
                        m[R % 8] = vsha512su1q_u64(vsha512su0q_u64(m[R % 8], m[(R + 1) % 8]), m[(R + 7) % 8],
                                                   vextq_u64(m[(R + 4) % 8], m[(R + 5) % 8], 1));
                    }
                };
                (round(std::integral_constant<size_t, J>()), ...);
            }(std::make_index_sequence<40>());
            // forty rounds are eight turns of five: every name is back in its register
            s[0] = vaddq_u64(s[0], ab0);
            s[1] = vaddq_u64(s[1], cd0);
            s[2] = vaddq_u64(s[2], ef0);
            s[3] = vaddq_u64(s[3], gh0);
        }
        vst1q_u64(h, s[0]);
        vst1q_u64(h + 2, s[1]);
        vst1q_u64(h + 4, s[2]);
        vst1q_u64(h + 6, s[3]);
    }
#endif

#if defined(SGCL_CRYPTO_X86)
    namespace {
        template<int R>
        SGCL_INLINE_X86_WIDE __m256i sha512_rotr4(__m256i x) noexcept {
            return _mm256_or_si256(_mm256_srli_epi64(x, R), _mm256_slli_epi64(x, 64 - R));
        }

        // σ0: rotr 1 ^ rotr 8 ^ shr 7; σ1: rotr 19 ^ rotr 61 ^ shr 6
        SGCL_INLINE_X86_WIDE __m256i sha512_sigma0x4(__m256i x) noexcept {
            return _mm256_xor_si256(_mm256_xor_si256(sha512_rotr4<1>(x), sha512_rotr4<8>(x)), _mm256_srli_epi64(x, 7));
        }

        SGCL_INLINE_X86_WIDE __m256i sha512_sigma1x4(__m256i x) noexcept {
            return _mm256_xor_si256(_mm256_xor_si256(sha512_rotr4<19>(x), sha512_rotr4<61>(x)), _mm256_srli_epi64(x, 6));
        }

        // words 1..4 of the eight in a, b (a's three upper and b's first)
        SGCL_INLINE_X86_WIDE __m256i sha512_next4(__m256i a, __m256i b) noexcept {
            return _mm256_alignr_epi8(_mm256_permute2x128_si256(a, b, 0x21), a, 8);
        }
    }

    SGCL_TARGET_X86_WIDE void sha512_compress_wide(uint64_t* h, const unsigned char* p, size_t blocks) noexcept {
        const __m256i swap = _mm256_setr_epi8(7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8,
                                              7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8);
        alignas(32) uint64_t wk[80];
        for (; blocks != 0; --blocks, p += 128) {
            __m256i x[4];
            for (int i = 0; i < 4; ++i) {
                x[i] = _mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + 32 * i)), swap);
                _mm256_store_si256(reinterpret_cast<__m256i*>(wk + 4 * i),
                                   _mm256_add_epi64(x[i], _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sha512_k + 4 * i))));
            }
            for (int q = 4; q < 20; ++q) {
                // W[t..t+3] = W[t-16..] + σ0(W[t-15..]) + W[t-7..] + σ1(W[t-2..])
                __m256i t = _mm256_add_epi64(_mm256_add_epi64(x[0], sha512_sigma0x4(sha512_next4(x[0], x[1]))), sha512_next4(x[2], x[3]));
                // lanes 0, 1: σ1 of W[t-2], W[t-1] (x[3]'s lanes 2, 3)
                t = _mm256_add_epi64(t, _mm256_permute2x128_si256(sha512_sigma1x4(x[3]), x[3], 0x81));
                // lanes 2, 3: σ1 of the two words just made
                t = _mm256_add_epi64(t, _mm256_permute2x128_si256(sha512_sigma1x4(t), t, 0x08));
                x[0] = x[1];
                x[1] = x[2];
                x[2] = x[3];
                x[3] = t;
                _mm256_store_si256(reinterpret_cast<__m256i*>(wk + 4 * q),
                                   _mm256_add_epi64(t, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sha512_k + 4 * q))));
            }
            uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
            for (int t = 0; t < 80; ++t) {
                const uint64_t t1 = hh + (std::rotr(e, 14) ^ std::rotr(e, 18) ^ std::rotr(e, 41)) + ((e & f) ^ (~e & g)) + wk[t];
                const uint64_t t2 = (std::rotr(a, 28) ^ std::rotr(a, 34) ^ std::rotr(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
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
