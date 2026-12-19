//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/hash/detail/crc_x86.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/cpu.h>   // IWYU pragma: keep (needed by x86-64: the macros its #if lines test there)
#include <sgcl/hash/detail/crc_x86.h>   // IWYU pragma: keep (needed by x86-64: the macros its #if lines test there)
#include <sgcl/core/detail/bytes.h>   // IWYU pragma: keep (needed by x86-64)

#if (defined(SGCL_CPU_X86) && !defined(SGCL_HASH_PORTABLE))
#include <immintrin.h>

namespace sgcl::inline v1::hash::detail {
    namespace {
        // Up + 16 - s moves a block s bytes up, zeros in; Down + t moves it t
        // bytes down; High + t keeps the last t bytes (index 0x80: zero)
        alignas(16) constexpr unsigned char Up[32] = {0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
                                                      0x80, 0x80, 0x80, 0x80, 0x80, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
        alignas(16) constexpr unsigned char Down[32] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0x80, 0x80,
                                                        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80};
        alignas(16) constexpr unsigned char High[32] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF,
                                                        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

        SGCL_INLINE_X86_AES __m128i bytes_at(const unsigned char* p) noexcept {
            return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
        }

        SGCL_INLINE_X86_AES __m128i clmul(uint64_t a, uint64_t b) noexcept {
            return _mm_clmulepi64_si128(_mm_cvtsi64_si128(int64_t(a)), _mm_cvtsi64_si128(int64_t(b)), 0x00);
        }

        SGCL_INLINE_X86_AES uint64_t lane0(__m128i v) noexcept {
            return uint64_t(_mm_cvtsi128_si64(v));
        }

        SGCL_INLINE_X86_AES uint64_t lane1(__m128i v) noexcept {
            return uint64_t(_mm_extract_epi64(v, 1));
        }

        SGCL_INLINE_X86_AES __m128i fold_lane(__m128i v, uint64_t lo, uint64_t hi) noexcept {
            const __m128i k = _mm_set_epi64x(int64_t(hi), int64_t(lo));
            return _mm_xor_si128(_mm_clmulepi64_si128(v, k, 0x00), _mm_clmulepi64_si128(v, k, 0x11));
        }

        // The register of the 16 bytes v from a zero register (crc_arm64.cpp's crc_reduce)
        SGCL_INLINE_X86_AES uint64_t crc_reduce(const CrcFoldConstants& k, __m128i v) noexcept {
            const __m128i t = _mm_xor_si128(clmul(lane0(v), k.x127), _mm_cvtsi64_si128(int64_t(lane1(v))));
            const uint64_t hi = lane0(t);
            const uint64_t q = hi ^ (lane0(clmul(hi, k.mu)) << 1);
            const __m128i qp = clmul(q, k.poly);
            return lane1(t) ^ ((lane1(qp) << 1) | (lane0(qp) >> 63));
        }

        // Each byte's bits reversed: two lookups of 16 by nibble
        SGCL_INLINE_X86_AES __m128i reverse_bits(__m128i v) noexcept {
            const __m128i low = _mm_setr_epi8(0x00, char(0x80), 0x40, char(0xC0), 0x20, char(0xA0), 0x60, char(0xE0), 0x10, char(0x90),
                                              0x50, char(0xD0), 0x30, char(0xB0), 0x70, char(0xF0));
            const __m128i high = _mm_setr_epi8(0x0, 0x8, 0x4, 0xC, 0x2, 0xA, 0x6, 0xE, 0x1, 0x9, 0x5, 0xD, 0x3, 0xB, 0x7, 0xF);
            const __m128i nibble = _mm_set1_epi8(0x0F);
            return _mm_or_si128(_mm_shuffle_epi8(low, _mm_and_si128(v, nibble)),
                                _mm_shuffle_epi8(high, _mm_and_si128(_mm_srli_epi16(v, 4), nibble)));
        }

        template<bool MsbFirst>
        SGCL_INLINE_X86_AES __m128i load(const unsigned char* p) noexcept {
            if constexpr (MsbFirst) {
                return reverse_bits(bytes_at(p));
            } else {
                return bytes_at(p);
            }
        }

        template<bool MsbFirst>
        SGCL_INLINE_X86_AES uint64_t crc_fold_any_of(const CrcFoldConstants& c, uint64_t reg, const unsigned char* p, size_t n) noexcept {
            const FoldKeys& k = c.keys;
            const __m128i r = _mm_cvtsi64_si128(int64_t(reg));
            if (n < 16) {
                unsigned char block[16] = {};
                sgcl::detail::copy_bytes(block + 16 - n, p, n);
                const __m128i v = _mm_xor_si128(load<MsbFirst>(block), _mm_shuffle_epi8(r, bytes_at(Up + n)));
                return crc_reduce(c, v) ^ (n < 8 ? reg >> (8 * n) : 0);
            }
            __m128i v;
            if (n >= 64) {
                __m128i x0 = _mm_xor_si128(load<MsbFirst>(p), r);
                __m128i x1 = load<MsbFirst>(p + 16);
                __m128i x2 = load<MsbFirst>(p + 32);
                __m128i x3 = load<MsbFirst>(p + 48);
                p += 64;
                n -= 64;
                for (; n >= 64; p += 64, n -= 64) {
                    x0 = _mm_xor_si128(fold_lane(x0, k.lo512, k.hi512), load<MsbFirst>(p));
                    x1 = _mm_xor_si128(fold_lane(x1, k.lo512, k.hi512), load<MsbFirst>(p + 16));
                    x2 = _mm_xor_si128(fold_lane(x2, k.lo512, k.hi512), load<MsbFirst>(p + 32));
                    x3 = _mm_xor_si128(fold_lane(x3, k.lo512, k.hi512), load<MsbFirst>(p + 48));
                }
                v = _mm_xor_si128(_mm_xor_si128(fold_lane(x0, k.lo384, k.hi384), fold_lane(x1, k.lo256, k.hi256)),
                                  _mm_xor_si128(fold_lane(x2, k.lo128, k.hi128), x3));
            } else {
                v = _mm_xor_si128(load<MsbFirst>(p), r);
                p += 16;
                n -= 16;
            }
            for (; n >= 16; p += 16, n -= 16) {
                v = _mm_xor_si128(fold_lane(v, k.lo128, k.hi128), load<MsbFirst>(p));
            }
            if (n) {
                const __m128i last = load<MsbFirst>(p + n - 16);
                const __m128i ahead = _mm_shuffle_epi8(v, bytes_at(Up + n));
                const __m128i rest = _mm_xor_si128(_mm_shuffle_epi8(v, bytes_at(Down + n)), _mm_and_si128(last, bytes_at(High + n)));
                v = _mm_xor_si128(fold_lane(ahead, k.lo128, k.hi128), rest);
            }
            return crc_reduce(c, v);
        }
    }

    SGCL_TARGET_X86_AES uint64_t crc_fold_any(const CrcFoldConstants& k, uint64_t reg, const unsigned char* p, size_t n, bool msb_first) noexcept {
        return msb_first ? crc_fold_any_of<true>(k, reg, p, n) : crc_fold_any_of<false>(k, reg, p, n);
    }

    SGCL_TARGET_X86_WIDE uint32_t crc32c_sse42(uint32_t reg, const unsigned char* p, size_t n) noexcept {
        uint64_t r = reg;
        for (; n >= 8; p += 8, n -= 8) {
            uint64_t w;
            std::memcpy(&w, p, 8);
            r = _mm_crc32_u64(r, w);
        }
        uint32_t r32 = uint32_t(r);
        if (n & 4) {
            uint32_t w;
            std::memcpy(&w, p, 4);
            r32 = _mm_crc32_u32(r32, w);
            p += 4;
        }
        if (n & 2) {
            uint16_t w;
            std::memcpy(&w, p, 2);
            r32 = _mm_crc32_u16(r32, w);
            p += 2;
        }
        if (n & 1) {
            r32 = _mm_crc32_u8(r32, *p);
        }
        return r32;
    }
}
#endif
