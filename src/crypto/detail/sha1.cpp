//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/sha1.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/cpu.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/detail/sha1.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::crypto::detail {
    void sha1_compress_portable(uint32_t* h, const unsigned char* p, size_t blocks) noexcept {
        for (; blocks != 0; --blocks, p += 64) {
            uint32_t w[16];
            for (int i = 0; i < 16; ++i) {
                w[i] = load_be32(p + 4 * i);
            }
            uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
            for (int t = 0; t < 80; ++t) {
                if (t >= 16) {
                    w[t & 15] = std::rotl(w[(t - 3) & 15] ^ w[(t - 8) & 15] ^ w[(t - 14) & 15] ^ w[t & 15], 1);
                }
                uint32_t f, k;
                if (t < 20) {
                    f = (b & c) | (~b & d);            // Ch
                    k = 0x5a827999u;
                } else if (t < 40) {
                    f = b ^ c ^ d;                     // Parity
                    k = 0x6ed9eba1u;
                } else if (t < 60) {
                    f = (b & c) | (b & d) | (c & d);   // Maj
                    k = 0x8f1bbcdcu;
                } else {
                    f = b ^ c ^ d;
                    k = 0xca62c1d6u;
                }
                uint32_t tmp = std::rotl(a, 5) + f + e + k + w[t & 15];
                e = d;
                d = c;
                c = std::rotl(b, 30);
                b = a;
                a = tmp;
            }
            h[0] += a;
            h[1] += b;
            h[2] += c;
            h[3] += d;
            h[4] += e;
        }
    }

#if (defined(SGCL_CRYPTO_ARM64))
    SGCL_TARGET_ARM64_CRYPTO void sha1_compress_arm64(uint32_t* h, const unsigned char* p, size_t blocks) noexcept {
        static constexpr uint32_t k[4] = {0x5a827999u, 0x6ed9eba1u, 0x8f1bbcdcu, 0xca62c1d6u};
        uint32x4_t abcd = vld1q_u32(h);
        uint32_t e = h[4];
        for (; blocks != 0; --blocks, p += 64) {
            const uint32x4_t abcd0 = abcd;
            const uint32_t e0 = e;
            uint32x4_t m[4];
            for (int i = 0; i < 4; ++i) {
                m[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 16 * i)));
            }
            [&]<size_t... Q>(std::index_sequence<Q...>) SGCL_INLINE_ARM64_CRYPTO {
                auto round = [&]<size_t R>(std::integral_constant<size_t, R>) SGCL_INLINE_ARM64_CRYPTO {
                    uint32x4_t t = vaddq_u32(m[R % 4], vdupq_n_u32(k[R / 5]));
                    uint32_t next_e = vsha1h_u32(vgetq_lane_u32(abcd, 0));
                    if constexpr (R < 5) {
                        abcd = vsha1cq_u32(abcd, e, t);
                    } else if constexpr (R < 10 || R >= 15) {
                        abcd = vsha1pq_u32(abcd, e, t);
                    } else {
                        abcd = vsha1mq_u32(abcd, e, t);
                    }
                    e = next_e;
                    if constexpr (R < 16) {
                        m[R % 4] = vsha1su1q_u32(vsha1su0q_u32(m[R % 4], m[(R + 1) % 4], m[(R + 2) % 4]), m[(R + 3) % 4]);
                    }
                };
                (round(std::integral_constant<size_t, Q>()), ...);
            }(std::make_index_sequence<20>());
            abcd = vaddq_u32(abcd, abcd0);
            e += e0;
        }
        vst1q_u32(h, abcd);
        h[4] = e;
    }
#endif

#if (defined(SGCL_CRYPTO_X86))
    SGCL_TARGET_X86_SHA void sha1_compress_x86(uint32_t* h, const unsigned char* p, size_t blocks) noexcept {
        const __m128i swap = _mm_set_epi64x(0x0001020304050607ll, 0x08090a0b0c0d0e0fll);   // the whole block's 16 bytes reversed
        __m128i abcd = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(h)), 0x1B);
        __m128i e0 = _mm_set_epi32(int(h[4]), 0, 0, 0);
        for (; blocks > 0; --blocks, p += 64) {
            const __m128i abcd_save = abcd, e_save = e0;
            __m128i m[4];
            for (int g = 0; g < 4; ++g) {
                m[g] = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 16 * g)), swap);
            }
            __m128i e1 = _mm_setzero_si128();
            // twenty steps of four rounds; E alternates between e0 and e1
            auto step = [&](int i, __m128i& e_in, __m128i& e_out) SGCL_INLINE_X86_SHA {
                const __m128i cur = m[i % 4];
                e_in = i == 0 ? _mm_add_epi32(e_in, cur) : _mm_sha1nexte_epu32(e_in, cur);
                e_out = abcd;
                if (i >= 3 && i <= 18) {
                    m[(i + 1) % 4] = _mm_sha1msg2_epu32(m[(i + 1) % 4], cur);
                }
                switch (i / 5) {
                    case 0: abcd = _mm_sha1rnds4_epu32(abcd, e_in, 0); break;
                    case 1: abcd = _mm_sha1rnds4_epu32(abcd, e_in, 1); break;
                    case 2: abcd = _mm_sha1rnds4_epu32(abcd, e_in, 2); break;
                    default: abcd = _mm_sha1rnds4_epu32(abcd, e_in, 3); break;
                }
                if (i >= 1 && i <= 16) {
                    m[(i + 3) % 4] = _mm_sha1msg1_epu32(m[(i + 3) % 4], cur);
                }
                if (i >= 2 && i <= 17) {
                    m[(i + 2) % 4] = _mm_xor_si128(m[(i + 2) % 4], cur);
                }
            };
            for (int i = 0; i < 20; i += 2) {
                step(i, e0, e1);
                step(i + 1, e1, e0);
            }
            e0 = _mm_sha1nexte_epu32(e0, e_save);
            abcd = _mm_add_epi32(abcd, abcd_save);
        }
        _mm_storeu_si128(reinterpret_cast<__m128i*>(h), _mm_shuffle_epi32(abcd, 0x1B));
        h[4] = uint32_t(_mm_extract_epi32(e0, 3));
    }
#endif

#if defined(SGCL_CRYPTO_X86)
    namespace {
        SGCL_INLINE_X86_WIDE __m128i sha1_rotl1x4(__m128i x) noexcept {
            return _mm_or_si128(_mm_slli_epi32(x, 1), _mm_srli_epi32(x, 31));
        }
    }

    SGCL_TARGET_X86_WIDE void sha1_compress_wide(uint32_t* h, const unsigned char* p, size_t blocks) noexcept {
        const __m128i swap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
        alignas(16) uint32_t wk[80];
        const auto k_of = [](int q) SGCL_INLINE_X86_WIDE {
            return _mm_set1_epi32(int32_t(q < 5 ? 0x5a827999u : q < 10 ? 0x6ed9eba1u : q < 15 ? 0x8f1bbcdcu : 0xca62c1d6u));
        };
        for (; blocks != 0; --blocks, p += 64) {
            __m128i x[4];
            for (int i = 0; i < 4; ++i) {
                x[i] = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 16 * i)), swap);
                _mm_store_si128(reinterpret_cast<__m128i*>(wk + 4 * i), _mm_add_epi32(x[i], k_of(i)));
            }
            for (int q = 4; q < 20; ++q) {
                // W[t..t+3] = rotl1(W[t-3..] ^ W[t-8..] ^ W[t-14..] ^ W[t-16..]),
                // W[t+3]'s W[t] left out (0) and its rotation XORed in after
                __m128i v = _mm_xor_si128(_mm_xor_si128(_mm_srli_si128(x[3], 4), x[2]), _mm_xor_si128(_mm_alignr_epi8(x[1], x[0], 8), x[0]));
                v = sha1_rotl1x4(v);
                v = _mm_xor_si128(v, sha1_rotl1x4(_mm_slli_si128(v, 12)));
                x[0] = x[1];
                x[1] = x[2];
                x[2] = x[3];
                x[3] = v;
                _mm_store_si128(reinterpret_cast<__m128i*>(wk + 4 * q), _mm_add_epi32(v, k_of(q)));
            }
            uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
            const auto step = [&](uint32_t f, int t) SGCL_INLINE_X86_WIDE {
                const uint32_t tmp = std::rotl(a, 5) + f + e + wk[t];
                e = d;
                d = c;
                c = std::rotl(b, 30);
                b = a;
                a = tmp;
            };
            for (int t = 0; t < 20; ++t) {
                step((b & c) | (~b & d), t);
            }
            for (int t = 20; t < 40; ++t) {
                step(b ^ c ^ d, t);
            }
            for (int t = 40; t < 60; ++t) {
                step((b & c) | (b & d) | (c & d), t);
            }
            for (int t = 60; t < 80; ++t) {
                step(b ^ c ^ d, t);
            }
            h[0] += a;
            h[1] += b;
            h[2] += c;
            h[3] += d;
            h[4] += e;
        }
    }
#endif
}
