//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>

// The field of Curve448 and Ed448, GF(p) with p = 2^448 - 2^224 - 1 (RFC
// 7748 §4.2, RFC 8032 §5.2), written from the prime's shape: eight limbs of
// 56 bits (radix 2^56), so that 2^448 is the ninth limb's place and folds
// back as 2^224 + 1, the fifth limb and the first. A product is three
// products of four limbs (the prime's Karatsuba, see mul), its columns of
// 2^448 and above folded (c_k for k >= 8 into c_(k-8) and c_(k-4)), then
// one carry pass.
//
// Limbs may run above 56 bits between operations: every function here
// returns limbs of at most 2^56 + 2^6 (a carry pass after a sum, a
// difference made as a + 2p - b, a product), and takes limbs under 2^57,
// for which a product's columns stay under 2^118 and the fold's carries
// within 64 bits, so the bound holds for any chain of add, sub and mul. Canonical form (bytes, comparisons) only at
// the end: reduce().
//
// Constant time: no branch and no index on a value; cmov and cswap by masks.
namespace sgcl::inline v1::crypto::detail::f448 {
    using U128 = unsigned __int128;

    struct Fe {
        uint64_t v[8];
    };

    inline constexpr uint64_t mask56 = (uint64_t(1) << 56) - 1;

    SGCL_INLINE_HOT constexpr Fe zero() noexcept {
        return Fe{{0, 0, 0, 0, 0, 0, 0, 0}};
    }

    SGCL_INLINE_HOT constexpr Fe one() noexcept {
        return Fe{{1, 0, 0, 0, 0, 0, 0, 0}};
    }

    SGCL_INLINE_HOT constexpr Fe small(uint64_t x) noexcept {
        return Fe{{x, 0, 0, 0, 0, 0, 0, 0}};
    }

    // One carry pass: each limb's bits above 56 into the next, the last's
    // (at 2^448) into the first and the fifth (2^448 = 2^224 + 1)
    SGCL_INLINE_HOT void carry(Fe& a) noexcept {
        uint64_t c;
        c = a.v[3] >> 56; a.v[3] &= mask56; a.v[4] += c;
        c = a.v[7] >> 56; a.v[7] &= mask56; a.v[0] += c; a.v[4] += c;
        for (int i = 0; i < 7; ++i) {
            c = a.v[i] >> 56;
            a.v[i] &= mask56;
            a.v[i + 1] += c;
        }
        c = a.v[7] >> 56;
        a.v[7] &= mask56;
        a.v[0] += c;
        a.v[4] += c;
    }

    SGCL_INLINE_HOT Fe add(const Fe& a, const Fe& b) noexcept {
        Fe r;
        for (int i = 0; i < 8; ++i) {
            r.v[i] = a.v[i] + b.v[i];
        }
        carry(r);
        return r;
    }

    // a - b as a + 2p - b: 2p's limbs are 2^57 - 2, the fifth 2^57 - 4,
    // above any limb of b (under 2^57)
    SGCL_INLINE_HOT Fe sub(const Fe& a, const Fe& b) noexcept {
        constexpr uint64_t two_p = (uint64_t(1) << 57) - 2, two_p4 = (uint64_t(1) << 57) - 4;
        Fe r;
        for (int i = 0; i < 8; ++i) {
            r.v[i] = a.v[i] + (i == 4 ? two_p4 : two_p) - b.v[i];
        }
        carry(r);
        return r;
    }

    SGCL_INLINE_HOT Fe neg(const Fe& a) noexcept {
        return sub(zero(), a);
    }

    // The columns of a product folded into eight limbs under 2^57: c[0..7]
    // and c[8..10] (multiples of 2^448 = 2^224 + 1: added into c[k - 8]
    // and c[k - 4]), then one carry pass, the top's carry folded again
    SGCL_INLINE_HOT Fe fold11(U128* c) noexcept {
        for (int k = 10; k >= 8; --k) {
            c[k - 8] += c[k];
            c[k - 4] += c[k];
        }
        for (int i = 0; i < 7; ++i) {
            c[i + 1] += c[i] >> 56;
            c[i] &= mask56;
        }
        const U128 top = c[7] >> 56;
        c[7] &= mask56;
        c[0] += top;
        c[4] += top;
        Fe r;
        for (int i = 0; i < 8; ++i) {
            r.v[i] = uint64_t(c[i]);
        }
        // c[0] and c[4] may hold up to 2^56 + 2^68: one more pass
        uint64_t t = r.v[0] >> 56; r.v[0] &= mask56; r.v[1] += t;
        t = r.v[4] >> 56; r.v[4] &= mask56; r.v[5] += t;
        return r;
    }

    // a·b by the prime's own Karatsuba (the "golden ratio" of the
    // Goldilocks prime: with φ = 2^224, p = φ^2 - φ - 1 and φ^2 ≡ φ + 1):
    // a = a0 + a1·φ, b = b0 + b1·φ, a·b ≡ (a0b0 + a1b1) + ((a0+a1)(b0+b1) - a0b0)·φ,
    // three products of four limbs (48 multiplications, not 64), every
    // column of the difference non-negative (each term of a0b0 is one of
    // (a0+a1)(b0+b1)'s)
    SGCL_INLINE_HOT Fe mul(const Fe& a, const Fe& b) noexcept {
        uint64_t as[4], bs[4];
        for (int i = 0; i < 4; ++i) {
            as[i] = a.v[i] + a.v[i + 4];
            bs[i] = b.v[i] + b.v[i + 4];
        }
        U128 p0[7] = {}, p1[7] = {}, p2[7] = {};
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 4; ++j) {
                p0[i + j] += U128(a.v[i]) * b.v[j];
                p1[i + j] += U128(a.v[i + 4]) * b.v[j + 4];
                p2[i + j] += U128(as[i]) * bs[j];
            }
        }
        U128 c[11];
        for (int k = 0; k < 11; ++k) {
            c[k] = 0;
        }
        for (int k = 0; k < 7; ++k) {
            c[k] += p0[k] + p1[k];
            c[k + 4] += p2[k] - p0[k];
        }
        return fold11(c);
    }

    // The square the same way, each cross product once, doubled (30
    // multiplications)
    SGCL_INLINE_HOT Fe sq(const Fe& a) noexcept {
        uint64_t as[4];
        for (int i = 0; i < 4; ++i) {
            as[i] = a.v[i] + a.v[i + 4];
        }
        U128 p0[7] = {}, p1[7] = {}, p2[7] = {};
        for (int i = 0; i < 4; ++i) {
            p0[2 * i] += U128(a.v[i]) * a.v[i];
            p1[2 * i] += U128(a.v[i + 4]) * a.v[i + 4];
            p2[2 * i] += U128(as[i]) * as[i];
            for (int j = i + 1; j < 4; ++j) {
                p0[i + j] += U128(a.v[i] * 2) * a.v[j];
                p1[i + j] += U128(a.v[i + 4] * 2) * a.v[j + 4];
                p2[i + j] += U128(as[i] * 2) * as[j];
            }
        }
        U128 c[11];
        for (int k = 0; k < 11; ++k) {
            c[k] = 0;
        }
        for (int k = 0; k < 7; ++k) {
            c[k] += p0[k] + p1[k];
            c[k + 4] += p2[k] - p0[k];
        }
        return fold11(c);
    }

    // a·k for a small constant k (39081, 39082)
    SGCL_INLINE_HOT Fe mul_small(const Fe& a, uint64_t k) noexcept {
        U128 c[11] = {};
        for (int i = 0; i < 8; ++i) {
            c[i] = U128(a.v[i]) * k;
        }
        return fold11(c);
    }

    SGCL_INLINE_HOT Fe sq_n(Fe a, int n) noexcept {
        for (int i = 0; i < n; ++i) {
            a = sq(a);
        }
        return a;
    }

    // a^((p - 3) / 4) = a^(2^446 - 2^222 - 1) = (a^(2^223 - 1))^(2^223) · a^(2^222 - 1),
    // through the chain of a^(2^k - 1)
    SGCL_API Fe pow_p34(const Fe& a) noexcept;

    // 1/a = a^(p - 2) = (a^((p - 3)/4))^4 · a; 0 for 0
    SGCL_INLINE_HOT Fe invert(const Fe& a) noexcept {
        return mul(sq_n(pow_p34(a), 2), a);
    }

    // The canonical value, every limb under 2^56 and the whole under p
    SGCL_INLINE_HOT Fe reduce(const Fe& a) noexcept {
        Fe r = a;
        carry(r);
        carry(r);
        carry(r);
        // every limb under 2^56 and r < 2^448 now (a third pass settles the
        // one carry a second can leave in the first or the fifth limb); subtract p once if r >= p, by the borrow of r - p
        // (p's limbs: 2^56 - 1, the fifth 2^56 - 2)
        Fe s;
        int64_t borrow = 0;
        for (int i = 0; i < 8; ++i) {
            const int64_t d = int64_t(r.v[i]) - int64_t(i == 4 ? mask56 - 1 : mask56) + borrow;
            s.v[i] = uint64_t(d) & mask56;
            borrow = d >> 56;
        }
        // borrow == -1: r < p, keep r; 0: r >= p, take s
        // the mask through a barrier: the compiler may not make it a branch
        const uint64_t keep = crypto::detail::value_barrier(uint64_t(0) - uint64_t(borrow & 1));
        for (int i = 0; i < 8; ++i) {
            r.v[i] = (r.v[i] & keep) | (s.v[i] & ~keep);
        }
        return r;
    }

    // 56 bytes little-endian; a value of p or more is taken reduced (X448's
    // u coordinate, RFC 7748 §5); the caller checks canonical where it must
    SGCL_INLINE_HOT Fe from_bytes(const unsigned char* b) noexcept {
        Fe r;
        for (int i = 0; i < 8; ++i) {
            uint64_t x = 0;
            for (int j = 6; j >= 0; --j) {
                x = x << 8 | b[7 * i + j];
            }
            r.v[i] = x;
        }
        return r;
    }

    SGCL_INLINE_HOT void to_bytes(unsigned char* b, const Fe& a) noexcept {
        const Fe r = reduce(a);
        for (int i = 0; i < 8; ++i) {
            for (int j = 0; j < 7; ++j) {
                b[7 * i + j] = (unsigned char)(r.v[i] >> (8 * j));
            }
        }
    }

    // Whether 56 bytes hold a value below p (RFC 8032 §5.2.3's check of y)
    SGCL_INLINE_HOT bool canonical(const unsigned char* b) noexcept {
        const Fe a = from_bytes(b);
        const Fe r = reduce(a);
        uint64_t d = 0;
        for (int i = 0; i < 8; ++i) {
            d |= a.v[i] ^ r.v[i];
        }
        return d == 0;
    }

    SGCL_INLINE_HOT bool is_zero(const Fe& a) noexcept {
        const Fe r = reduce(a);
        uint64_t d = 0;
        for (int i = 0; i < 8; ++i) {
            d |= r.v[i];
        }
        return d == 0;
    }

    SGCL_INLINE_HOT bool equal(const Fe& a, const Fe& b) noexcept {
        return is_zero(sub(a, b));
    }

    // The least significant bit of the canonical value (the sign of x)
    SGCL_INLINE_HOT unsigned low_bit(const Fe& a) noexcept {
        return unsigned(reduce(a).v[0] & 1);
    }

    // a = b when flag (0 or 1), by masks
    SGCL_INLINE_HOT void cmov(Fe& a, const Fe& b, uint64_t flag) noexcept {
        const uint64_t m = crypto::detail::value_barrier(uint64_t(0) - flag);
        for (int i = 0; i < 8; ++i) {
            a.v[i] ^= m & (a.v[i] ^ b.v[i]);
        }
    }

    SGCL_INLINE_HOT void cswap(Fe& a, Fe& b, uint64_t flag) noexcept {
        const uint64_t m = crypto::detail::value_barrier(uint64_t(0) - flag);
        for (int i = 0; i < 8; ++i) {
            const uint64_t t = m & (a.v[i] ^ b.v[i]);
            a.v[i] ^= t;
            b.v[i] ^= t;
        }
    }

    SGCL_INLINE_HOT void wipe(Fe& a) noexcept {
        secure_zero(&a, sizeof a);
    }
}
