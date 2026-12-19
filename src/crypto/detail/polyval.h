//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/cpu.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/ghash.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/detail/words.h>
#include <sgcl/crypto/secure_zero.h>

#include <array>
#include <cstddef>
#include <cstdint>

// POLYVAL (RFC 8452 §3): S = dot(S ^ X, H) for each block X, where a block
// is a field element read little-endian (the coefficient of x^i in bit i of
// the 16 bytes as one number, no reversal of anything) in GF(2^128) modulo
// P = x^128 + x^127 + x^126 + x^121 + 1, and dot(a, b) = a·b·x^-128.
//
// dot is a Montgomery multiplication: the 256-bit carry-less product T,
// and T + Q·P for the Q that clears its low 128 bits, divided by x^128. P
// is 1 in its low 64 bits, so its inverse modulo x^64 is 1 and the low word
// t0 of T is cleared by adding t0·P: t0 at x^0 (clearing it), t0·C at x^64
// with C = x^63 + x^62 + x^57 (0xc200000000000000, P's middle terms over
// x^64) and t0 at x^128. Twice, a word at a time, and the upper half is the
// result: two carry-less products by C a reduction.
//
// arm64: the 64 by 64 products on PMULL, four a block as GHASH has them
// (ghash.h's mul_first, mul_add), eight blocks against the Montgomery
// powers H^8..H (H_k+1 = dot(H_k, H)) summed unreduced and reduced once:
// dot(dot(a, H), H) = a·H^2·x^-256 = dot(a, H_2), and the sum is linear.
// x86-64 the same on PCLMULQDQ. Portable: ghash.h's carry-less product on
// integer multiplications with holes, the products by C as shifts. No
// table and no branch on H or the data.
namespace sgcl::inline v1::crypto::detail {
    SGCL_INLINE_HOT Field polyval_load(const unsigned char* p) noexcept {
        return {load_le64(p), load_le64(p + 8)};
    }

    SGCL_INLINE_HOT void polyval_store(unsigned char* p, const Field& f) noexcept {
        store_le64(p, f.lo);
        store_le64(p + 8, f.hi);
    }

    // t·C as 128 bits, C = x^63 + x^62 + x^57
    SGCL_INLINE_HOT Wide polyval_times_c(uint64_t t) noexcept {
        return {t << 63 ^ t << 62 ^ t << 57, t >> 1 ^ t >> 2 ^ t >> 7};
    }

    inline Field polyval_dot_portable(Field a, Field b) noexcept {
        Wide lo = clmul64(a.lo, b.lo);
        Wide hi = clmul64(a.hi, b.hi);
        Wide mid = clmul64(a.lo ^ a.hi, b.lo ^ b.hi);
        mid.lo ^= lo.lo ^ hi.lo;
        mid.hi ^= lo.hi ^ hi.hi;
        uint64_t t0 = lo.lo, t1 = lo.hi ^ mid.lo, t2 = hi.lo ^ mid.hi, t3 = hi.hi;
        const Wide a0 = polyval_times_c(t0);
        t1 ^= a0.lo;
        t2 ^= a0.hi ^ t0;
        const Wide a1 = polyval_times_c(t1);
        t2 ^= a1.lo;
        t3 ^= a1.hi ^ t1;
        return {t2, t3};
    }

    struct PolyvalPortableKey {
        Field h;
    };

    inline void polyval_blocks_portable(const PolyvalPortableKey& k, Field& s, const unsigned char* p, size_t n) noexcept {
        for (size_t i = 0; i < n; ++i) {
            const Field x = polyval_load(p + 16 * i);
            s = polyval_dot_portable({s.lo ^ x.lo, s.hi ^ x.hi}, k.h);
        }
    }

#if defined(SGCL_CRYPTO_LAYOUT_ARM64)
    struct PolyvalArm64Key {
        std::array<uint64x2_t, 8> h;    // h[i] = H_(i+1), the Montgomery powers
        std::array<uint64x2_t, 8> hs;   // the same with its halves swapped
        unsigned powers;                // how many were computed
    };
#endif

#if defined(SGCL_CRYPTO_ARM64)
    // The Montgomery reduction of an unreduced product (lo, mid at x^64,
    // hi at x^128): T = [t01, t23]; X = [t1, t0] ^ t0·C is [u1, t0 ^ a1];
    // the result t23 ^ [t0 ^ a1, u1] ^ u1·C
    SGCL_TARGET_ARM64_CRYPTO
    inline uint64x2_t polyval_reduce(const Unreduced& acc) noexcept {
        const uint64x2_t zero = vdupq_n_u64(0);
        const uint64x2_t c = vcombine_u64(vcreate_u64(0xc200000000000000ull), vcreate_u64(0));
        const uint64x2_t t01 = veorq_u64(acc.lo, vextq_u64(zero, acc.mid, 1));
        const uint64x2_t t23 = veorq_u64(acc.hi, vextq_u64(acc.mid, zero, 1));
        const uint64x2_t x = veorq_u64(vextq_u64(t01, t01, 1), pmull_lo(t01, c));
        return veorq_u64(veorq_u64(t23, vextq_u64(x, x, 1)), pmull_lo(x, c));
    }

    SGCL_TARGET_ARM64_CRYPTO
    inline uint64x2_t polyval_dot_arm64(uint64x2_t a, uint64x2_t b) noexcept {
        Unreduced acc;
        mul_first(acc, a, b, swap_halves(b));
        return polyval_reduce(acc);
    }

    // H_1..H_powers (1..8): a short message needs fewer than eight
    SGCL_API SGCL_TARGET_ARM64_CRYPTO
    void polyval_init_arm64(PolyvalArm64Key& k, const unsigned char* h, unsigned powers) noexcept;

    // n blocks (1..8), x[0] carrying S: the first times H_n, the last H_1
    SGCL_TARGET_ARM64_CRYPTO
    inline uint64x2_t polyval_many(const PolyvalArm64Key& k, const uint64x2_t* x, unsigned n) noexcept {
        Unreduced acc;
        mul_first(acc, x[0], k.h[n - 1], k.hs[n - 1]);
        for (unsigned i = 1; i < n; ++i) {
            mul_add(acc, x[i], k.h[n - 1 - i], k.hs[n - 1 - i]);
        }
        return polyval_reduce(acc);
    }

    SGCL_TARGET_ARM64_CRYPTO
    inline void polyval_blocks_arm64(const PolyvalArm64Key& k, Field& state, const unsigned char* p, size_t n) noexcept {
        uint64x2_t s = field_vector(state);
        const unsigned w = k.powers;
        uint64x2_t x[8];
        while (n >= w) {
            for (unsigned i = 0; i < w; ++i) {
                x[i] = vreinterpretq_u64_u8(vld1q_u8(p + 16 * i));
            }
            x[0] = veorq_u64(x[0], s);
            s = polyval_many(k, x, w);
            p += 16 * w;
            n -= w;
        }
        if (n > 0) {
            for (size_t i = 0; i < n; ++i) {
                x[i] = vreinterpretq_u64_u8(vld1q_u8(p + 16 * i));
            }
            x[0] = veorq_u64(x[0], s);
            s = polyval_many(k, x, unsigned(n));
        }
        state = field_of(s);
        secure_zero_object(x);   // x[0] holds the keyed accumulator
    }
#endif

#if defined(SGCL_CRYPTO_LAYOUT_X86)
    struct PolyvalX86Key {
        std::array<__m128i, 8> h;
        unsigned powers;
    };
#endif

#if defined(SGCL_CRYPTO_X86)
    SGCL_INLINE_X86_AES
    inline __m128i polyval_reduce_x86(const UnreducedX86& acc) noexcept {
        const __m128i c = _mm_set_epi64x(0, int64_t(0xc200000000000000ull));
        const __m128i t01 = _mm_xor_si128(acc.lo, _mm_slli_si128(acc.mid, 8));
        const __m128i t23 = _mm_xor_si128(acc.hi, _mm_srli_si128(acc.mid, 8));
        const __m128i x = _mm_xor_si128(_mm_shuffle_epi32(t01, 0x4e), _mm_clmulepi64_si128(t01, c, 0x00));
        return _mm_xor_si128(_mm_xor_si128(t23, _mm_shuffle_epi32(x, 0x4e)), _mm_clmulepi64_si128(x, c, 0x00));
    }

    SGCL_API SGCL_TARGET_X86_AES
    void polyval_init_x86(PolyvalX86Key& k, const unsigned char* h, unsigned powers) noexcept;

    SGCL_TARGET_X86_AES
    inline __m128i polyval_many_x86(const PolyvalX86Key& k, const __m128i* x, unsigned n) noexcept {
        UnreducedX86 acc;
        mul_first_x86(acc, x[0], k.h[n - 1]);
        for (unsigned i = 1; i < n; ++i) {
            mul_add_x86(acc, x[i], k.h[n - 1 - i]);
        }
        return polyval_reduce_x86(acc);
    }

    SGCL_TARGET_X86_AES
    inline void polyval_blocks_x86(const PolyvalX86Key& k, Field& state, const unsigned char* p, size_t n) noexcept {
        __m128i s = field_vector_x86(state);
        const unsigned w = k.powers;
        __m128i x[8];
        while (n >= w) {
            for (unsigned i = 0; i < w; ++i) {
                x[i] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 16 * i));
            }
            x[0] = _mm_xor_si128(x[0], s);
            s = polyval_many_x86(k, x, w);
            p += 16 * w;
            n -= w;
        }
        if (n > 0) {
            for (size_t i = 0; i < n; ++i) {
                x[i] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 16 * i));
            }
            x[0] = _mm_xor_si128(x[0], s);
            s = polyval_many_x86(k, x, unsigned(n));
        }
        state = field_of_x86(s);
        secure_zero_object(x);   // x[0] holds the keyed accumulator
    }
#endif

    struct PolyvalKey {
        AesPath path = AesPath::portable;
        union {
            PolyvalPortableKey portable;
#if defined(SGCL_CRYPTO_LAYOUT_ARM64)
            PolyvalArm64Key arm64;
#endif
#if defined(SGCL_CRYPTO_LAYOUT_X86)
            PolyvalX86Key x86;
#endif
        };

        SGCL_INLINE_HOT PolyvalKey() noexcept
        : portable() {
        }
    };

    // The key H on the path of the AES key it came with; powers: the most
    // blocks a call of polyval_blocks takes at once (1..8), what a message
    // of fewer blocks than eight needs no more of
    SGCL_API void polyval_init(PolyvalKey& k, const unsigned char* h, AesPath path, unsigned powers) noexcept;

    SGCL_INLINE_HOT void polyval_blocks(const PolyvalKey& k, Field& s, const unsigned char* p, size_t n) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (k.path == AesPath::arm64) {
            polyval_blocks_arm64(k.arm64, s, p, n);
            return;
        }
#endif
#if defined(SGCL_CRYPTO_X86)
        if (k.path == AesPath::x86) {
            polyval_blocks_x86(k.x86, s, p, n);
            return;
        }
#endif
        polyval_blocks_portable(k.portable, s, p, n);
    }

    // Whole blocks and then the bytes past them padded with zeros
    SGCL_API void polyval_padded(const PolyvalKey& k, Field& s, const unsigned char* p, size_t n) noexcept;
}
