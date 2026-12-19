//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/hash/detail/crc_arm64.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/cpu.h>
#include <sgcl/hash/detail/crc_arm64.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/hash/detail/crc_fold.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::hash::detail {
#if (defined(SGCL_CPU_ARM64) && !defined(SGCL_HASH_PORTABLE))
    SGCL_TARGET_ARM64_CRYPTO uint8x16_t fold_lane(uint8x16_t v, uint64_t lo, uint64_t hi) noexcept {
        poly64x2_t w = vreinterpretq_p64_u8(v);
        poly128_t a = vmull_p64(vgetq_lane_p64(w, 0), poly64_t(lo));
        poly128_t b = vmull_p64(vgetq_lane_p64(w, 1), poly64_t(hi));
        return veorq_u8(vreinterpretq_u8_p128(a), vreinterpretq_u8_p128(b));
    }

    SGCL_TARGET_ARM64_CRYPTO uint8x16_t crc_fold(uint64_t reg, const unsigned char*& p, size_t& n, const FoldKeys& k) noexcept {
        uint8x16_t x0 = veorq_u8(vld1q_u8(p), vreinterpretq_u8_u64(vcombine_u64(vcreate_u64(reg), vcreate_u64(0))));
        uint8x16_t x1 = vld1q_u8(p + 16);
        uint8x16_t x2 = vld1q_u8(p + 32);
        uint8x16_t x3 = vld1q_u8(p + 48);
        p += 64;
        n -= 64;
        for (; n >= 64; p += 64, n -= 64) {
            x0 = veorq_u8(fold_lane(x0, k.lo512, k.hi512), vld1q_u8(p));
            x1 = veorq_u8(fold_lane(x1, k.lo512, k.hi512), vld1q_u8(p + 16));
            x2 = veorq_u8(fold_lane(x2, k.lo512, k.hi512), vld1q_u8(p + 32));
            x3 = veorq_u8(fold_lane(x3, k.lo512, k.hi512), vld1q_u8(p + 48));
        }
        return veorq_u8(veorq_u8(fold_lane(x0, k.lo384, k.hi384), fold_lane(x1, k.lo256, k.hi256)),
                        veorq_u8(fold_lane(x2, k.lo128, k.hi128), x3));
    }

    namespace {
        // Up + 16 - s moves a block s bytes up, zeros in; Down + t moves it t
        // bytes down; High + t keeps the last t bytes (index 0x80: zero)
        alignas(16) constexpr unsigned char Up[32] = {0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
                                                      0x80, 0x80, 0x80, 0x80, 0x80, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
        alignas(16) constexpr unsigned char Down[32] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0x80, 0x80,
                                                        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80};
        alignas(16) constexpr unsigned char High[32] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF,
                                                        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

        SGCL_INLINE_ARM64_CRYPTO uint8x16_t clmul(uint64_t a, uint64_t b) noexcept {
            return vreinterpretq_u8_p128(vmull_p64(poly64_t(a), poly64_t(b)));
        }

        SGCL_INLINE_ARM64_CRYPTO uint64_t lane0(uint8x16_t v) noexcept {
            return vgetq_lane_u64(vreinterpretq_u64_u8(v), 0);
        }

        SGCL_INLINE_ARM64_CRYPTO uint64_t lane1(uint8x16_t v) noexcept {
            return vgetq_lane_u64(vreinterpretq_u64_u8(v), 1);
        }

        SGCL_INLINE_ARM64_CRYPTO uint8x16_t words(uint64_t a, uint64_t b) noexcept {
            return vreinterpretq_u8_u64(vcombine_u64(vcreate_u64(a), vcreate_u64(b)));
        }

        // The register of the 16 bytes v from a zero register: v's first
        // half (degrees 127..64) moved 64 bits on by x^127 mod P onto the
        // second, then Barrett's reduction (crc_fold.h); a product of two
        // reflected words comes out one place low, hence the shifts
        SGCL_INLINE_ARM64_CRYPTO uint64_t crc_reduce(const CrcFoldConstants& k, uint8x16_t v) noexcept {
            const uint8x16_t t = veorq_u8(clmul(lane0(v), k.x127), words(lane1(v), 0));
            const uint64_t hi = lane0(t);
            const uint64_t q = hi ^ (lane0(clmul(hi, k.mu)) << 1);
            const uint8x16_t qp = clmul(q, k.poly);
            return lane1(t) ^ ((lane1(qp) << 1) | (lane0(qp) >> 63));
        }

        template<bool MsbFirst>
        SGCL_INLINE_ARM64_CRYPTO uint8x16_t load(const unsigned char* p) noexcept {
            const uint8x16_t v = vld1q_u8(p);
            if constexpr (MsbFirst) {
                return vrbitq_u8(v);
            } else {
                return v;
            }
        }

        template<bool MsbFirst>
        SGCL_INLINE_ARM64_CRYPTO uint64_t crc_fold_any_of(const CrcFoldConstants& c, uint64_t reg, const unsigned char* p, size_t n) noexcept {
            const FoldKeys& k = c.keys;
            if (n < 16) {
                unsigned char block[16] = {};
                sgcl::detail::copy_bytes(block + 16 - n, p, n);
                // the register into the first bytes (its first n when fewer
                // than eight; the rest of it moved past the n bytes)
                const uint8x16_t v = veorq_u8(load<MsbFirst>(block), vqtbl1q_u8(words(reg, 0), vld1q_u8(Up + n)));
                return crc_reduce(c, v) ^ (n < 8 ? reg >> (8 * n) : 0);
            }
            uint8x16_t v;
            if (n >= 64) {
                uint8x16_t x0 = veorq_u8(load<MsbFirst>(p), words(reg, 0));
                uint8x16_t x1 = load<MsbFirst>(p + 16);
                uint8x16_t x2 = load<MsbFirst>(p + 32);
                uint8x16_t x3 = load<MsbFirst>(p + 48);
                p += 64;
                n -= 64;
                for (; n >= 64; p += 64, n -= 64) {
                    x0 = veorq_u8(fold_lane(x0, k.lo512, k.hi512), load<MsbFirst>(p));
                    x1 = veorq_u8(fold_lane(x1, k.lo512, k.hi512), load<MsbFirst>(p + 16));
                    x2 = veorq_u8(fold_lane(x2, k.lo512, k.hi512), load<MsbFirst>(p + 32));
                    x3 = veorq_u8(fold_lane(x3, k.lo512, k.hi512), load<MsbFirst>(p + 48));
                }
                v = veorq_u8(veorq_u8(fold_lane(x0, k.lo384, k.hi384), fold_lane(x1, k.lo256, k.hi256)),
                             veorq_u8(fold_lane(x2, k.lo128, k.hi128), x3));
            } else {
                v = veorq_u8(load<MsbFirst>(p), words(reg, 0));
                p += 16;
                n -= 16;
            }
            for (; n >= 16; p += 16, n -= 16) {
                v = veorq_u8(fold_lane(v, k.lo128, k.hi128), load<MsbFirst>(p));
            }
            if (n) {
                // v followed by n bytes is v's first n bytes 128 bits on,
                // plus its other 16 - n bytes followed by the n: the last 16
                // bytes of the input, read again
                const uint8x16_t last = load<MsbFirst>(p + n - 16);
                const uint8x16_t ahead = vqtbl1q_u8(v, vld1q_u8(Up + n));
                const uint8x16_t rest = veorq_u8(vqtbl1q_u8(v, vld1q_u8(Down + n)), vandq_u8(last, vld1q_u8(High + n)));
                v = veorq_u8(fold_lane(ahead, k.lo128, k.hi128), rest);
            }
            return crc_reduce(c, v);
        }
    }

    SGCL_TARGET_ARM64_CRYPTO uint64_t crc_fold_any(const CrcFoldConstants& k, uint64_t reg, const unsigned char* p, size_t n, bool msb_first) noexcept {
        return msb_first ? crc_fold_any_of<true>(k, reg, p, n) : crc_fold_any_of<false>(k, reg, p, n);
    }
#endif
}
