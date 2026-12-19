//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/chacha_core.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/chacha_core.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto::detail {
#if SGCL_CRYPTO_NEON
    namespace {
        // Four blocks from counter XORed into the first len bytes of in (len
        // at most 256), as chacha_xor_groups<1> with its stores cut at len:
        // the whole 16-byte pieces before len stored as they are, the one
        // across it through 16 bytes on the stack (zeroed after), nothing
        // past it read or written
        void chacha_xor_groups_part(const ChachaState& s, uint32_t counter, const unsigned char* in, unsigned char* out, size_t len) noexcept {
            uint32_t init[16];
            chacha_initial(s, counter, init);
            const uint32_t lanes[4] = {0, 1, 2, 3};
            const uint32x4_t counters = vaddq_u32(vdupq_n_u32(counter), vld1q_u32(lanes));
            uint32x4_t x[16];
            for (int i = 0; i < 16; ++i) {
                x[i] = vdupq_n_u32(init[i]);
            }
            x[12] = counters;
            secure_zero(init, sizeof init);
            for (int i = 0; i < 10; ++i) {
                chacha_double_round_v(x);
            }
            chacha_add_initial(x, s, counters);
            unsigned char piece[16];
            bool cut = false;
            for (int q = 0; q < 4; ++q) {
                uint32x4_t a = x[4 * q], b = x[4 * q + 1], c = x[4 * q + 2], d = x[4 * q + 3];
                uint32x4_t t0 = vtrn1q_u32(a, b), t1 = vtrn2q_u32(a, b), t2 = vtrn1q_u32(c, d), t3 = vtrn2q_u32(c, d);
                const uint32x4_t r[4] = {
                    vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(t0), vreinterpretq_u64_u32(t2))),
                    vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(t1), vreinterpretq_u64_u32(t3))),
                    vreinterpretq_u32_u64(vtrn2q_u64(vreinterpretq_u64_u32(t0), vreinterpretq_u64_u32(t2))),
                    vreinterpretq_u32_u64(vtrn2q_u64(vreinterpretq_u64_u32(t1), vreinterpretq_u64_u32(t3))),
                };
                for (int j = 0; j < 4; ++j) {
                    const size_t at = 64 * size_t(j) + 16 * size_t(q);
                    if (at + 16 <= len) {
                        vst1q_u8(out + at, veorq_u8(vld1q_u8(in + at), vreinterpretq_u8_u32(r[j])));
                    } else if (at < len) {
                        vst1q_u8(piece, vreinterpretq_u8_u32(r[j]));
                        for (size_t k = 0; k < len - at; ++k) {
                            out[at + k] = (unsigned char)(in[at + k] ^ piece[k]);
                        }
                        cut = true;
                    }
                }
            }
            if (cut) {
                secure_zero(piece, sizeof piece);
            }
        }
    }
#endif

    void hchacha20(const unsigned char* key, const unsigned char* nonce16, uint32_t (&subkey)[8]) noexcept {
        uint32_t x[16];
        for (int i = 0; i < 4; ++i) {
            x[i] = chacha_constants[i];
        }
        for (int i = 0; i < 8; ++i) {
            x[4 + i] = load_le32(key + 4 * i);
        }
        for (int i = 0; i < 4; ++i) {
            x[12 + i] = load_le32(nonce16 + 4 * i);
        }
        chacha_rounds(x);
        for (int i = 0; i < 4; ++i) {
            subkey[i] = x[i];
            subkey[4 + i] = x[12 + i];
        }
        secure_zero(x, sizeof x);
    }

#if (defined(SGCL_CRYPTO_X86))
    SGCL_TARGET_X86_WIDE void chacha_xor_eight_x86(const ChachaState& s, uint32_t counter, const unsigned char* in, unsigned char* out) noexcept {
        uint32_t init[16];
        chacha_initial(s, counter, init);
        const __m256i counters = _mm256_add_epi32(_mm256_set1_epi32(int(counter)), _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7));
        __m256i x[16];
        for (int i = 0; i < 16; ++i) {
            x[i] = _mm256_set1_epi32(int(init[i]));
        }
        x[12] = counters;
        for (int i = 0; i < 10; ++i) {
            chacha_quarter_y(x[0], x[4], x[8], x[12]);
            chacha_quarter_y(x[1], x[5], x[9], x[13]);
            chacha_quarter_y(x[2], x[6], x[10], x[14]);
            chacha_quarter_y(x[3], x[7], x[11], x[15]);
            chacha_quarter_y(x[0], x[5], x[10], x[15]);
            chacha_quarter_y(x[1], x[6], x[11], x[12]);
            chacha_quarter_y(x[2], x[7], x[8], x[13]);
            chacha_quarter_y(x[3], x[4], x[9], x[14]);
        }
        for (int i = 0; i < 16; ++i) {
            x[i] = _mm256_add_epi32(x[i], i == 12 ? counters : _mm256_set1_epi32(int(init[i])));
        }
        // within each 128-bit lane as in the four-block path: the low lane
        // holds blocks 0..3, the high lane blocks 4..7
        for (int q = 0; q < 4; ++q) {
            const __m256i t0 = _mm256_unpacklo_epi32(x[4 * q], x[4 * q + 1]), t1 = _mm256_unpackhi_epi32(x[4 * q], x[4 * q + 1]);
            const __m256i t2 = _mm256_unpacklo_epi32(x[4 * q + 2], x[4 * q + 3]), t3 = _mm256_unpackhi_epi32(x[4 * q + 2], x[4 * q + 3]);
            const __m256i r[4] = {_mm256_unpacklo_epi64(t0, t2), _mm256_unpackhi_epi64(t0, t2), _mm256_unpacklo_epi64(t1, t3), _mm256_unpackhi_epi64(t1, t3)};
            for (int j = 0; j < 4; ++j) {
                for (int half = 0; half < 2; ++half) {
                    const size_t at = 64 * size_t(j + 4 * half) + 16 * size_t(q);
                    const __m128i k = half ? _mm256_extracti128_si256(r[j], 1) : _mm256_castsi256_si128(r[j]);
                    const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + at));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(out + at), _mm_xor_si128(v, k));
                }
            }
        }
        secure_zero_object(x);
        secure_zero(init, sizeof init);
    }
#endif

    void chacha_xor(const ChachaState& s, uint32_t counter, const unsigned char* in, unsigned char* out, size_t n) noexcept {
#if SGCL_CRYPTO_NEON
        while (n >= 576) {
            chacha_xor_nine(s, counter, in, out);
            counter += 9;
            in += 576;
            out += 576;
            n -= 576;
        }
        if (n >= 512) {
            chacha_xor_groups<2>(s, counter, in, out);
            counter += 8;
            in += 512;
            out += 512;
            n -= 512;
        }
        if (n > 256) {
            // The bytes past n are XORed too and thrown away: zeros, so
            // that nothing reads memory never written
            unsigned char buffer[512] = {};
            sgcl::detail::copy_bytes(buffer, in, n);
            chacha_xor_groups<2>(s, counter, buffer, buffer);
            sgcl::detail::copy_bytes(out, buffer, n);
            secure_zero(buffer, sizeof buffer);
            return;
        }
        if (n > 128) {
            // one group, its stores cut at n (measured against the copy:
            // 192 bytes 210 -> 190 ns, 256 bytes 211 -> 194 ns; two groups
            // so cut were slower than the copy, 320 bytes 257 -> 298 ns)
            chacha_xor_groups_part(s, counter, in, out, n);
            return;
        }
#elif defined(SGCL_CRYPTO_X86)
        if (n >= 512 && sgcl::detail::cpu::wide()) {
            do {
                chacha_xor_eight_x86(s, counter, in, out);
                counter += 8;
                in += 512;
                out += 512;
                n -= 512;
            } while (n >= 512);
        }
        while (n >= 256) {
            chacha_xor_four_x86(s, counter, in, out);
            counter += 4;
            in += 256;
            out += 256;
            n -= 256;
        }
        if (n > 128) {
            // as on NEON: the bytes past n XORed too, zeros, thrown away
            unsigned char buffer[256] = {};
            sgcl::detail::copy_bytes(buffer, in, n);
            chacha_xor_four_x86(s, counter, buffer, buffer);
            sgcl::detail::copy_bytes(out, buffer, n);
            secure_zero(buffer, sizeof buffer);
            return;
        }
#endif
        unsigned char block[64];
        while (n > 0) {
            chacha_block(s, counter++, block);
            const size_t m = n < 64 ? n : 64;
            for (size_t i = 0; i < m; ++i) {
                out[i] = (unsigned char)(in[i] ^ block[i]);
            }
            in += m;
            out += m;
            n -= m;
        }
        secure_zero(block, sizeof block);
    }
}
