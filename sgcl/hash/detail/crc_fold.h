//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/hash/detail/crc.h>

#include <cstdint>

// The constants of folding by carry-less multiplication, which the arm64
// (PMULL) and x86-64 (PCLMULQDQ) paths share: crc_arm64.h says the
// arithmetic. For each distance D a lane moves (512 bits in the loop, 384,
// 256 and 128 at the end), x^(D+63) and x^(D-1) mod P, a 32-bit CRC's in the
// top half of the word.
namespace sgcl::inline v1::hash::detail {
    struct FoldKeys {
        uint64_t lo512, hi512;   // a lane four lanes on, in the loop
        uint64_t lo384, hi384;   // the lanes onto the last at the end
        uint64_t lo256, hi256;
        uint64_t lo128, hi128;
    };

    template<class T, T Poly>
    SGCL_INLINE_HOT constexpr uint64_t fold_key(unsigned e) noexcept {
        return uint64_t(crc_xpow<T, Poly>(e)) << (64 - RegisterBits<T>);
    }

    // The constants of a CRC of any model by folding, every length: the
    // model taken as a 64-bit reflected CRC whose polynomial is
    // x^(64-w)·G (G of width w), its register the model's times x^(64-w),
    // so that one engine serves every width and both bit orders (a model
    // whose bytes go in most significant bit first has its bytes' bits
    // reversed on the way in, its register reversed around the call). Past
    // the folds of crc_arm64.h, the 16 bytes left are brought to a register
    // by Barrett's reduction: with T = Th·x^64 + Tl, the quotient by P is
    // Th + ⌊Th·µ / x^64⌋ for µ = ⌊x^128 / P⌋ less x^64 (exact over GF(2),
    // for any P of degree 64), and the remainder Tl + (q·p mod x^64), p
    // being P less x^64. Eleven words a model, which the compiler computes
    // for the catalogue: x^e mod P in one walk up to e = 575 and µ by
    // long division.
    struct CrcFoldConstants {
        FoldKeys keys;
        uint64_t x127;   // x^127 mod P: the first half of the last 16 bytes onto the second
        uint64_t mu;     // ⌊x^128 / P⌋ less x^64, reflected
        uint64_t poly;   // P less x^64, reflected
    };

    // poly: P less x^64, reflected (bit 63 the coefficient of x^0)
    constexpr CrcFoldConstants crc_fold_constants(uint64_t poly) noexcept {
        CrcFoldConstants k {};
        uint64_t v = uint64_t(1) << 63;   // x^0
        for (unsigned e = 0; e <= 575; ++e) {
            switch (e) {
                case 127: k.keys.hi128 = v; k.x127 = v; break;
                case 191: k.keys.lo128 = v; break;
                case 255: k.keys.hi256 = v; break;
                case 319: k.keys.lo256 = v; break;
                case 383: k.keys.hi384 = v; break;
                case 447: k.keys.lo384 = v; break;
                case 511: k.keys.hi512 = v; break;
                case 575: k.keys.lo512 = v; break;
                default: break;
            }
            v = (v >> 1) ^ (poly & (uint64_t(0) - (v & 1)));
        }
        // ⌊x^128 / P⌋ in the normal order: the remainder after x^128 is
        // x^128 + P·x^64 = g·x^64 (g = P less x^64, normal), then each
        // degree from 127 down to 64 cleared by P moved under it
        uint64_t g = 0;
        for (int i = 0; i < 64; ++i) {
            g |= ((poly >> i) & 1) << (63 - i);
        }
        // (only the top 64 bits of the remainder decide the quotient)
        uint64_t hi = g, q = 0;
        for (int d = 127; d >= 64; --d) {
            const int s = d - 64;
            if ((hi >> s) & 1) {
                q |= uint64_t(1) << s;
                hi ^= uint64_t(1) << s;
                if (s) {
                    hi ^= g >> (64 - s);
                }
            }
        }
        for (int i = 0; i < 64; ++i) {
            k.mu |= ((q >> i) & 1) << (63 - i);
        }
        k.poly = poly;
        return k;
    }

    template<uint64_t Poly>
    inline constexpr CrcFoldConstants crc_fold_of = crc_fold_constants(Poly);

    template<class T, T Poly>
    inline constexpr FoldKeys fold_keys = {
        fold_key<T, Poly>(512 + 63), fold_key<T, Poly>(512 - 1),
        fold_key<T, Poly>(384 + 63), fold_key<T, Poly>(384 - 1),
        fold_key<T, Poly>(256 + 63), fold_key<T, Poly>(256 - 1),
        fold_key<T, Poly>(128 + 63), fold_key<T, Poly>(128 - 1),
    };
}
