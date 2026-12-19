//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/blake3.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/blake3.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/detail/sha256.h>
#include <sgcl/crypto/secure_zero.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::crypto::detail {
    void blake3_hash_many_portable(const unsigned char* const* inputs, size_t count, size_t blocks, const uint32_t* key,
                                          uint64_t counter, bool increment, uint32_t flags, uint32_t flags_start,
                                          uint32_t flags_end, unsigned char* out) noexcept {
        for (size_t i = 0; i < count; ++i) {
            uint32_t cv[8];
            std::memcpy(cv, key, sizeof cv);
            for (size_t b = 0; b < blocks; ++b) {
                uint32_t m[16];
                blake3_load_block(m, inputs[i] + b * blake3_block);
                uint32_t f = flags | (b == 0 ? flags_start : 0) | (b + 1 == blocks ? flags_end : 0);
                blake3_compress_in_place(cv, m, counter, uint32_t(blake3_block), f);
            }
            for (int w = 0; w < 8; ++w) {
                store_le32(out + 32 * i + 4 * w, cv[w]);
            }
            counter += increment;
        }
    }

#if (defined(SGCL_CRYPTO_NEON))
    void blake3_hash4_neon(const unsigned char* const* in, size_t blocks, const uint32_t* key, uint64_t counter,
                                  bool increment, uint32_t flags, uint32_t flags_start, uint32_t flags_end,
                                  unsigned char* out) noexcept {
        uint32x4_t h[8];
        for (int i = 0; i < 8; ++i) {
            h[i] = vdupq_n_u32(key[i]);
        }
        const uint64_t inc = increment ? 1 : 0;
        const uint32_t lo[4] = {uint32_t(counter), uint32_t(counter + inc), uint32_t(counter + 2 * inc), uint32_t(counter + 3 * inc)};
        const uint32_t hi[4] = {uint32_t(counter >> 32), uint32_t((counter + inc) >> 32), uint32_t((counter + 2 * inc) >> 32),
                                uint32_t((counter + 3 * inc) >> 32)};
        const uint32x4_t counter_lo = vld1q_u32(lo), counter_hi = vld1q_u32(hi);
        for (size_t b = 0; b < blocks; ++b) {
            uint32x4_t m[16];
            const size_t at = b * blake3_block;
            for (int q = 0; q < 4; ++q) {
                m[4 * q] = vreinterpretq_u32_u8(vld1q_u8(in[0] + at + 16 * q));
                m[4 * q + 1] = vreinterpretq_u32_u8(vld1q_u8(in[1] + at + 16 * q));
                m[4 * q + 2] = vreinterpretq_u32_u8(vld1q_u8(in[2] + at + 16 * q));
                m[4 * q + 3] = vreinterpretq_u32_u8(vld1q_u8(in[3] + at + 16 * q));
                blake3_transpose4(m[4 * q], m[4 * q + 1], m[4 * q + 2], m[4 * q + 3]);
            }
            uint32_t f = flags | (b == 0 ? flags_start : 0) | (b + 1 == blocks ? flags_end : 0);
            uint32x4_t v[16] = {h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7],
                                vdupq_n_u32(sha256_iv[0]), vdupq_n_u32(sha256_iv[1]), vdupq_n_u32(sha256_iv[2]), vdupq_n_u32(sha256_iv[3]),
                                counter_lo, counter_hi, vdupq_n_u32(uint32_t(blake3_block)), vdupq_n_u32(f)};
            blake3_rounds4(v, m);
            for (int i = 0; i < 8; ++i) {
                h[i] = veorq_u32(v[i], v[i + 8]);
            }
        }
        // back to a chaining value a lane: words 0-3 and 4-7 of each, transposed
        blake3_transpose4(h[0], h[1], h[2], h[3]);
        blake3_transpose4(h[4], h[5], h[6], h[7]);
        for (int lane = 0; lane < 4; ++lane) {
            vst1q_u8(out + 32 * lane, vreinterpretq_u8_u32(h[lane]));
            vst1q_u8(out + 32 * lane + 16, vreinterpretq_u8_u32(h[lane + 4]));
        }
    }

    void blake3_xof4_neon(const uint32_t* cv, const uint32_t* block, uint32_t block_len, uint32_t flags, uint64_t t,
                                 unsigned char* out) noexcept {
        uint32x4_t m[16];
        for (int i = 0; i < 16; ++i) {
            m[i] = vdupq_n_u32(block[i]);
        }
        const uint32_t lo[4] = {uint32_t(t), uint32_t(t + 1), uint32_t(t + 2), uint32_t(t + 3)};
        const uint32_t hi[4] = {uint32_t(t >> 32), uint32_t((t + 1) >> 32), uint32_t((t + 2) >> 32), uint32_t((t + 3) >> 32)};
        uint32x4_t v[16] = {vdupq_n_u32(cv[0]), vdupq_n_u32(cv[1]), vdupq_n_u32(cv[2]), vdupq_n_u32(cv[3]),
                            vdupq_n_u32(cv[4]), vdupq_n_u32(cv[5]), vdupq_n_u32(cv[6]), vdupq_n_u32(cv[7]),
                            vdupq_n_u32(sha256_iv[0]), vdupq_n_u32(sha256_iv[1]), vdupq_n_u32(sha256_iv[2]), vdupq_n_u32(sha256_iv[3]),
                            vld1q_u32(lo), vld1q_u32(hi), vdupq_n_u32(block_len), vdupq_n_u32(flags)};
        blake3_rounds4(v, m);
        uint32x4_t w[16];
        for (int i = 0; i < 8; ++i) {
            w[i] = veorq_u32(v[i], v[i + 8]);
            w[i + 8] = veorq_u32(v[i + 8], vdupq_n_u32(cv[i]));
        }
        for (int q = 0; q < 4; ++q) {
            blake3_transpose4(w[4 * q], w[4 * q + 1], w[4 * q + 2], w[4 * q + 3]);
        }
        // w[4q + lane] holds words 4q..4q+3 of output block `lane`
        for (int lane = 0; lane < 4; ++lane) {
            for (int q = 0; q < 4; ++q) {
                vst1q_u8(out + 64 * lane + 16 * q, vreinterpretq_u8_u32(w[4 * q + lane]));
            }
        }
    }
#endif

#if (defined(SGCL_CRYPTO_X86))
    void blake3_hash4_sse2(const unsigned char* const* in, size_t blocks, const uint32_t* key, uint64_t counter,
                                  bool increment, uint32_t flags, uint32_t flags_start, uint32_t flags_end,
                                  unsigned char* out) noexcept {
        __m128i h[8];
        for (int i = 0; i < 8; ++i) {
            h[i] = _mm_set1_epi32(int(key[i]));
        }
        const uint64_t inc = increment ? 1 : 0;
        const __m128i counter_lo = _mm_setr_epi32(int(uint32_t(counter)), int(uint32_t(counter + inc)), int(uint32_t(counter + 2 * inc)),
                                                  int(uint32_t(counter + 3 * inc)));
        const __m128i counter_hi = _mm_setr_epi32(int(uint32_t(counter >> 32)), int(uint32_t((counter + inc) >> 32)),
                                                  int(uint32_t((counter + 2 * inc) >> 32)), int(uint32_t((counter + 3 * inc) >> 32)));
        for (size_t b = 0; b < blocks; ++b) {
            __m128i m[16];
            const size_t at = b * blake3_block;
            for (int q = 0; q < 4; ++q) {
                for (int lane = 0; lane < 4; ++lane) {
                    m[4 * q + lane] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in[lane] + at + 16 * q));
                }
                blake3_transpose4_sse2(m[4 * q], m[4 * q + 1], m[4 * q + 2], m[4 * q + 3]);
            }
            uint32_t f = flags | (b == 0 ? flags_start : 0) | (b + 1 == blocks ? flags_end : 0);
            __m128i v[16] = {h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7],
                             _mm_set1_epi32(int(sha256_iv[0])), _mm_set1_epi32(int(sha256_iv[1])),
                             _mm_set1_epi32(int(sha256_iv[2])), _mm_set1_epi32(int(sha256_iv[3])),
                             counter_lo, counter_hi, _mm_set1_epi32(int(blake3_block)), _mm_set1_epi32(int(f))};
            blake3_rounds4_sse2(v, m);
            for (int i = 0; i < 8; ++i) {
                h[i] = _mm_xor_si128(v[i], v[i + 8]);
            }
        }
        blake3_transpose4_sse2(h[0], h[1], h[2], h[3]);
        blake3_transpose4_sse2(h[4], h[5], h[6], h[7]);
        for (int lane = 0; lane < 4; ++lane) {
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 32 * lane), h[lane]);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 32 * lane + 16), h[lane + 4]);
        }
    }
#endif

#if (defined(SGCL_CRYPTO_X86))
    void blake3_xof4_sse2(const uint32_t* cv, const uint32_t* block, uint32_t block_len, uint32_t flags, uint64_t t,
                          unsigned char* out) noexcept {
        __m128i m[16];
        for (int i = 0; i < 16; ++i) {
            m[i] = _mm_set1_epi32(int(block[i]));
        }
        __m128i v[16];
        for (int i = 0; i < 8; ++i) {
            v[i] = _mm_set1_epi32(int(cv[i]));
        }
        for (int i = 0; i < 4; ++i) {
            v[8 + i] = _mm_set1_epi32(int(sha256_iv[i]));
        }
        v[12] = _mm_setr_epi32(int(uint32_t(t)), int(uint32_t(t + 1)), int(uint32_t(t + 2)), int(uint32_t(t + 3)));
        v[13] = _mm_setr_epi32(int(uint32_t(t >> 32)), int(uint32_t((t + 1) >> 32)), int(uint32_t((t + 2) >> 32)), int(uint32_t((t + 3) >> 32)));
        v[14] = _mm_set1_epi32(int(block_len));
        v[15] = _mm_set1_epi32(int(flags));
        blake3_rounds4_sse2(v, m);
        __m128i w[16];
        for (int i = 0; i < 8; ++i) {
            w[i] = _mm_xor_si128(v[i], v[i + 8]);
            w[i + 8] = _mm_xor_si128(v[i + 8], _mm_set1_epi32(int(cv[i])));
        }
        for (int q = 0; q < 4; ++q) {
            blake3_transpose4_sse2(w[4 * q], w[4 * q + 1], w[4 * q + 2], w[4 * q + 3]);
        }
        // w[4q + lane] holds words 4q..4q+3 of output block `lane`
        for (int lane = 0; lane < 4; ++lane) {
            for (int q = 0; q < 4; ++q) {
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 64 * lane + 16 * q), w[4 * q + lane]);
            }
        }
    }

    namespace {
        // Eight registers of eight words each turned: word j of register i
        // to word i of register j
        SGCL_INLINE_X86_WIDE void blake3_transpose8(__m256i* r) noexcept {
            __m256i a[8], b[8];
            for (int i = 0; i < 8; i += 2) {
                a[i] = _mm256_unpacklo_epi32(r[i], r[i + 1]);
                a[i + 1] = _mm256_unpackhi_epi32(r[i], r[i + 1]);
            }
            // a[0] = r0.0 r1.0 r0.1 r1.1 | r0.4 r1.4 r0.5 r1.5; a[1] = .2 .3 | .6 .7
            for (int i = 0; i < 8; i += 4) {
                b[i] = _mm256_unpacklo_epi64(a[i], a[i + 2]);       // words 0 | 4 of r[i..i+3]
                b[i + 1] = _mm256_unpackhi_epi64(a[i], a[i + 2]);   // 1 | 5
                b[i + 2] = _mm256_unpacklo_epi64(a[i + 1], a[i + 3]);   // 2 | 6
                b[i + 3] = _mm256_unpackhi_epi64(a[i + 1], a[i + 3]);   // 3 | 7
            }
            for (int j = 0; j < 4; ++j) {
                r[j] = _mm256_permute2x128_si256(b[j], b[j + 4], 0x20);
                r[j + 4] = _mm256_permute2x128_si256(b[j], b[j + 4], 0x31);
            }
        }

        SGCL_INLINE_X86_WIDE void blake3_rounds8(__m256i* v, const __m256i* m) noexcept {
            const __m256i rot16 = _mm256_setr_epi8(2, 3, 0, 1, 6, 7, 4, 5, 10, 11, 8, 9, 14, 15, 12, 13,
                                                   2, 3, 0, 1, 6, 7, 4, 5, 10, 11, 8, 9, 14, 15, 12, 13);
            const __m256i rot8 = _mm256_setr_epi8(1, 2, 3, 0, 5, 6, 7, 4, 9, 10, 11, 8, 13, 14, 15, 12,
                                                  1, 2, 3, 0, 5, 6, 7, 4, 9, 10, 11, 8, 13, 14, 15, 12);
            auto rot = [](__m256i x, int r) SGCL_INLINE_X86_WIDE {
                return _mm256_or_si256(_mm256_srli_epi32(x, r), _mm256_slli_epi32(x, 32 - r));
            };
            auto g = [&](int a, int b, int c, int d, __m256i x, __m256i y) SGCL_INLINE_X86_WIDE {
                v[a] = _mm256_add_epi32(_mm256_add_epi32(v[a], v[b]), x);
                v[d] = _mm256_shuffle_epi8(_mm256_xor_si256(v[d], v[a]), rot16);
                v[c] = _mm256_add_epi32(v[c], v[d]);
                v[b] = rot(_mm256_xor_si256(v[b], v[c]), 12);
                v[a] = _mm256_add_epi32(_mm256_add_epi32(v[a], v[b]), y);
                v[d] = _mm256_shuffle_epi8(_mm256_xor_si256(v[d], v[a]), rot8);
                v[c] = _mm256_add_epi32(v[c], v[d]);
                v[b] = rot(_mm256_xor_si256(v[b], v[c]), 7);
            };
            [&]<size_t... R>(std::index_sequence<R...>) SGCL_INLINE_X86_WIDE {
                auto round = [&]<size_t Q>(std::integral_constant<size_t, Q>) SGCL_INLINE_X86_WIDE {
                    constexpr const uint8_t* s = blake3_schedule.s[Q];
                    g(0, 4, 8, 12, m[s[0]], m[s[1]]);
                    g(1, 5, 9, 13, m[s[2]], m[s[3]]);
                    g(2, 6, 10, 14, m[s[4]], m[s[5]]);
                    g(3, 7, 11, 15, m[s[6]], m[s[7]]);
                    g(0, 5, 10, 15, m[s[8]], m[s[9]]);
                    g(1, 6, 11, 12, m[s[10]], m[s[11]]);
                    g(2, 7, 8, 13, m[s[12]], m[s[13]]);
                    g(3, 4, 9, 14, m[s[14]], m[s[15]]);
                };
                (round(std::integral_constant<size_t, R>()), ...);
            }(std::make_index_sequence<7>());
        }

        // The counters t, t + inc, ... t + 7·inc: their low and high words
        SGCL_INLINE_X86_WIDE void blake3_counters8(uint64_t t, uint64_t inc, __m256i& lo, __m256i& hi) noexcept {
            alignas(32) uint32_t l[8], h[8];
            for (int i = 0; i < 8; ++i) {
                l[i] = uint32_t(t + i * inc);
                h[i] = uint32_t((t + i * inc) >> 32);
            }
            lo = _mm256_load_si256(reinterpret_cast<const __m256i*>(l));
            hi = _mm256_load_si256(reinterpret_cast<const __m256i*>(h));
        }
    }

    SGCL_TARGET_X86_WIDE
    void blake3_hash8_avx2(const unsigned char* const* in, size_t blocks, const uint32_t* key, uint64_t counter, bool increment,
                           uint32_t flags, uint32_t flags_start, uint32_t flags_end, unsigned char* out) noexcept {
        __m256i h[8];
        for (int i = 0; i < 8; ++i) {
            h[i] = _mm256_set1_epi32(int(key[i]));
        }
        __m256i counter_lo, counter_hi;
        blake3_counters8(counter, increment ? 1 : 0, counter_lo, counter_hi);
        for (size_t b = 0; b < blocks; ++b) {
            __m256i m[16];
            const size_t at = b * blake3_block;
            for (int lane = 0; lane < 8; ++lane) {
                m[lane] = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(in[lane] + at));
                m[lane + 8] = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(in[lane] + at + 32));
            }
            blake3_transpose8(m);
            blake3_transpose8(m + 8);
            const uint32_t f = flags | (b == 0 ? flags_start : 0) | (b + 1 == blocks ? flags_end : 0);
            __m256i v[16] = {h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7],
                             _mm256_set1_epi32(int(sha256_iv[0])), _mm256_set1_epi32(int(sha256_iv[1])),
                             _mm256_set1_epi32(int(sha256_iv[2])), _mm256_set1_epi32(int(sha256_iv[3])),
                             counter_lo, counter_hi, _mm256_set1_epi32(int(blake3_block)), _mm256_set1_epi32(int(f))};
            blake3_rounds8(v, m);
            for (int i = 0; i < 8; ++i) {
                h[i] = _mm256_xor_si256(v[i], v[i + 8]);
            }
        }
        blake3_transpose8(h);
        for (int lane = 0; lane < 8; ++lane) {
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + 32 * lane), h[lane]);
        }
    }

    SGCL_TARGET_X86_WIDE
    void blake3_xof8_avx2(const uint32_t* cv, const uint32_t* block, uint32_t block_len, uint32_t flags, uint64_t t,
                          unsigned char* out) noexcept {
        __m256i m[16], v[16];
        for (int i = 0; i < 16; ++i) {
            m[i] = _mm256_set1_epi32(int(block[i]));
        }
        for (int i = 0; i < 8; ++i) {
            v[i] = _mm256_set1_epi32(int(cv[i]));
        }
        for (int i = 0; i < 4; ++i) {
            v[8 + i] = _mm256_set1_epi32(int(sha256_iv[i]));
        }
        blake3_counters8(t, 1, v[12], v[13]);
        v[14] = _mm256_set1_epi32(int(block_len));
        v[15] = _mm256_set1_epi32(int(flags));
        blake3_rounds8(v, m);
        __m256i w[16];
        for (int i = 0; i < 8; ++i) {
            w[i] = _mm256_xor_si256(v[i], v[i + 8]);
            w[i + 8] = _mm256_xor_si256(v[i + 8], _mm256_set1_epi32(int(cv[i])));
        }
        blake3_transpose8(w);
        blake3_transpose8(w + 8);
        // w[lane]: words 0-7 of output block `lane`, w[8 + lane]: words 8-15
        for (int lane = 0; lane < 8; ++lane) {
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + 64 * lane), w[lane]);
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + 64 * lane + 32), w[8 + lane]);
        }
    }
#endif

    void blake3_hash_many(const unsigned char* const* inputs, size_t count, size_t blocks, const uint32_t* key,
                                 uint64_t counter, bool increment, uint32_t flags, uint32_t flags_start, uint32_t flags_end,
                                 unsigned char* out) noexcept {
#if defined(SGCL_CRYPTO_NEON) || defined(SGCL_CRYPTO_X86)
        auto four = [&](const unsigned char* const* in, unsigned char* to) {
#if defined(SGCL_CRYPTO_NEON)
            blake3_hash4_neon(in, blocks, key, counter, increment, flags, flags_start, flags_end, to);
#else
            blake3_hash4_sse2(in, blocks, key, counter, increment, flags, flags_start, flags_end, to);
#endif
        };
#if defined(SGCL_CRYPTO_X86)
        if (count >= 8 && sgcl::detail::cpu::wide()) {
            do {
                blake3_hash8_avx2(inputs, blocks, key, counter, increment, flags, flags_start, flags_end, out);
                inputs += 8;
                count -= 8;
                out += 8 * 32;
                counter += increment ? 8 : 0;
            } while (count >= 8);
        }
#endif
        while (count >= 4) {
            four(inputs, out);
            inputs += 4;
            count -= 4;
            out += 4 * 32;
            counter += increment ? 4 : 0;
        }
        if (count >= 2) {
            const unsigned char* in[4] = {inputs[0], inputs[1], inputs[count - 1], inputs[count - 1]};
            unsigned char cvs[4 * 32];
            four(in, cvs);
            sgcl::detail::copy_bytes(out, cvs, count * 32);
            secure_zero(cvs, sizeof cvs);
            return;
        }
#endif
        blake3_hash_many_portable(inputs, count, blocks, key, counter, increment, flags, flags_start, flags_end, out);
    }

    void blake3_subtree(const unsigned char* p, size_t chunks, const uint32_t* key, uint64_t counter, uint32_t flags,
                               unsigned char* cv_out) noexcept {
        unsigned char cvs[blake3_max_subtree * 32];
        const unsigned char* inputs[blake3_max_subtree];
        for (size_t i = 0; i < chunks; ++i) {
            inputs[i] = p + i * blake3_chunk;
        }
        blake3_hash_many(inputs, chunks, blake3_chunk / blake3_block, key, counter, true, flags, blake3_chunk_start,
                         blake3_chunk_end, cvs);
        // each level: the pairs of chaining values are the parents' blocks, in place
        for (size_t n = chunks; n > 2; n /= 2) {
            for (size_t i = 0; i < n / 2; ++i) {
                inputs[i] = cvs + 64 * i;
            }
            blake3_hash_many(inputs, n / 2, 1, key, 0, false, flags | blake3_parent, 0, 0, cvs);
        }
        sgcl::detail::copy_bytes(cv_out, cvs, chunks == 1 ? 32 : 64);
        secure_zero(cvs, chunks * 32);
    }

    void Blake3State::chunk_update(const unsigned char* p, size_t n) noexcept {
        while (n != 0) {
            if (block_len == blake3_block) {
                uint32_t m[16];
                blake3_load_block(m, block);
                blake3_compress_in_place(cv, m, chunk_counter, uint32_t(blake3_block), flags | start_flag());
                ++blocks_compressed;
                block_len = 0;
            }
            // whole blocks straight from p while more follows them
            while (block_len == 0 && n > blake3_block) {
                uint32_t m[16];
                blake3_load_block(m, p);
                blake3_compress_in_place(cv, m, chunk_counter, uint32_t(blake3_block), flags | start_flag());
                ++blocks_compressed;
                p += blake3_block;
                n -= blake3_block;
            }
            size_t take = std::min(n, blake3_block - block_len);
            sgcl::detail::copy_bytes(block + block_len, p, take);
            block_len = uint8_t(block_len + take);
            p += take;
            n -= take;
        }
    }

    void Blake3State::finish_chunk() noexcept {
        uint32_t m[16];
        blake3_load_block(m, block);
        blake3_compress_in_place(cv, m, chunk_counter, block_len, flags | start_flag() | blake3_chunk_end);
        unsigned char bytes_cv[32];
        for (int i = 0; i < 8; ++i) {
            store_le32(bytes_cv + 4 * i, cv[i]);
        }
        merge(chunk_counter);
        push(bytes_cv);
        ++chunk_counter;
        std::memcpy(cv, key, sizeof cv);
        block_len = 0;
        blocks_compressed = 0;
    }

    void Blake3State::update(const unsigned char* p, size_t n) noexcept {
        if (n == 0) {
            return;
        }
        if (chunk_len() != 0) {
            size_t take = std::min(n, blake3_chunk - chunk_len());
            chunk_update(p, take);
            p += take;
            n -= take;
            if (n == 0) {
                return;
            }
            finish_chunk();
        }
        // whole subtrees straight from p while more than a chunk is
        // left: the largest power of two of chunks that fits, that the
        // counter is a multiple of, at most blake3_max_subtree; a
        // subtree may take the input to its end (it is two chunks at
        // least then, and its top node stays uncompressed on the stack)
        while (n > blake3_chunk) {
            size_t chunks = std::min(std::bit_floor(n / blake3_chunk), blake3_max_subtree);
            while ((chunk_counter & (chunks - 1)) != 0) {
                chunks /= 2;
            }
            unsigned char cv_bytes[64];
            blake3_subtree(p, chunks, key, chunk_counter, flags, cv_bytes);
            merge(chunk_counter);
            push(cv_bytes);
            if (chunks > 1) {
                push(cv_bytes + 32);
            }
            chunk_counter += chunks;
            p += chunks * blake3_chunk;
            n -= chunks * blake3_chunk;
        }
        if (n != 0) {
            merge(chunk_counter);
            chunk_update(p, n);
        }
    }

    void Blake3State::root(Root& r) const noexcept {
        size_t i = stack_len;
        if (chunk_len() != 0 || stack_len == 0) {
            // the chunk being filled (the whole input, when the stack is empty)
            unsigned char last[blake3_block] = {};
            sgcl::detail::copy_bytes(last, block, block_len);
            std::memcpy(r.cv, cv, sizeof r.cv);
            blake3_load_block(r.m, last);
            r.block_len = block_len;
            r.flags = flags | start_flag() | blake3_chunk_end;
            r.counter = chunk_counter;
            secure_zero(last, sizeof last);
        } else {
            // the input ended with a subtree: its top node over the last two entries
            std::memcpy(r.cv, key, sizeof r.cv);
            std::memcpy(r.m, stack[i - 2], 32);
            std::memcpy(r.m + 8, stack[i - 1], 32);
            r.block_len = uint32_t(blake3_block);
            r.flags = flags | blake3_parent;
            r.counter = 0;
            i -= 2;
        }
        while (i-- != 0) {
            // the node so far as a non-root chaining value, the right child
            uint32_t right[8];
            std::memcpy(right, r.cv, sizeof right);
            blake3_compress_in_place(right, r.m, r.counter, r.block_len, r.flags);
            std::memcpy(r.cv, key, sizeof r.cv);
            std::memcpy(r.m, stack[i], 32);
            std::memcpy(r.m + 8, right, 32);
            r.block_len = uint32_t(blake3_block);
            r.flags = flags | blake3_parent;
            r.counter = 0;
        }
    }

    void Blake3State::output(unsigned char* out, size_t n, uint64_t position) const noexcept {
        if (n == 0) {
            return;
        }
        Root r;
        root(r);
        uint64_t t = position / blake3_block;
        size_t skip = size_t(position % blake3_block);
        unsigned char buf[4 * blake3_block];
        const uint32_t f = r.flags | blake3_root;
        if (skip != 0) {
            blake3_compress_xof(r.cv, r.m, t, r.block_len, f, buf);
            size_t take = std::min(n, blake3_block - skip);
            sgcl::detail::copy_bytes(out, buf + skip, take);
            out += take;
            n -= take;
            ++t;
        }
#if defined(SGCL_CRYPTO_X86)
        if (n >= 8 * blake3_block && sgcl::detail::cpu::wide()) {
            do {
                blake3_xof8_avx2(r.cv, r.m, r.block_len, f, t, out);
                out += 8 * blake3_block;
                n -= 8 * blake3_block;
                t += 8;
            } while (n >= 8 * blake3_block);
        }
#endif
#if defined(SGCL_CRYPTO_NEON) || defined(SGCL_CRYPTO_X86)
        while (n >= 4 * blake3_block) {
#if defined(SGCL_CRYPTO_NEON)
            blake3_xof4_neon(r.cv, r.m, r.block_len, f, t, out);
#else
            blake3_xof4_sse2(r.cv, r.m, r.block_len, f, t, out);
#endif
            out += 4 * blake3_block;
            n -= 4 * blake3_block;
            t += 4;
        }
#endif
        while (n >= blake3_block) {
            blake3_compress_xof(r.cv, r.m, t, r.block_len, f, out);
            out += blake3_block;
            n -= blake3_block;
            ++t;
        }
        if (n != 0) {
            blake3_compress_xof(r.cv, r.m, t, r.block_len, f, buf);
            sgcl::detail::copy_bytes(out, buf, n);
        }
        secure_zero(buf, sizeof buf);
        secure_zero(&r, sizeof r);
    }
}
