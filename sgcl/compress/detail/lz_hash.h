//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>

#include <cstdint>

// The hash of the first few bytes at a position, for the tables of the LZ
// encoders of Zstandard and LZ4: multiplicative hashing (Knuth, TAOCP vol.
// 3, 6.4), the key's bytes read as a little-endian integer times an odd
// constant, the top bits of the product kept.
//
// Four bytes: the 32-bit product with 2654435761, the prime next to 2^32
// divided by the golden ratio (Knuth's published constant), the top bits of
// the 32-bit word. Three and five to eight bytes: the key masked to its
// bytes in a 64-bit word, times K_L, the top bits of the 64-bit product
// (every key bit reaches them: a product's high bits gather the carries of
// all the bits below). K_L is the first 64 bits of the fraction of the cube
// root of the L-th prime (5, 11, 13, 17, 19 for L = 3, 5, 6, 7, 8), made odd
// — the derivation FIPS 180-4 uses for SHA-512's round constants, chosen so
// that nothing in the numbers is tuned. Their spread, measured on the first
// 2 MiB of five inputs (text, C++ source, a program, gzip output, runs; the
// distinct keys' buckets in tables of 2^12, 2^17, 2^20 and 2^22 against a
// uniform hash's expectation): 0.995 to 1.04 of it, worst per length
// 0.9995 (L = 3), 0.9950 (5), 0.9994 (6), 0.9989 (7), 0.9972 (8), where the
// fraction of the golden ratio, as a control, gives 0.9998, 0.9921,
// 0.9989, 0.9975, 0.9987 (2026-11-11). Four bytes in the 64-bit form, for
// a hash whose key length is a run-time value (the rows of zstd_match.h):
// K_4 from the cube root of 7, the fourth prime: worst 0.9989 on the same
// inputs, the golden ratio's 0.9856.
namespace sgcl::inline v1::compress::detail {
    inline constexpr uint32_t LzHash4 = 2654435761u;
    inline constexpr uint64_t LzHash4Wide = 0xE9B5DBA58189DBBDull;   // cube root of 7
    inline constexpr uint64_t LzHash3 = 0xB5C0FBCFEC4D3B2Full;   // cube root of 5
    inline constexpr uint64_t LzHash5 = 0x3956C25BF348B539ull;   // of 11
    inline constexpr uint64_t LzHash6 = 0x59F111F1B605D019ull;   // of 13
    inline constexpr uint64_t LzHash7 = 0x923F82A4AF194F9Bull;   // of 17
    inline constexpr uint64_t LzHash8 = 0xAB1C5ED5DA6D8119ull;   // of 19

    // The hash into `bits` bits (1..32) of the first `length` bytes (3 to
    // 8) of the little-endian word v
    SGCL_INLINE_HOT uint32_t lz_hash(uint64_t v, unsigned length, unsigned bits) noexcept {
        switch (length) {
            case 3: return uint32_t(((v & 0xFFFFFFull) * LzHash3) >> (64 - bits));
            case 4: return (uint32_t(v) * LzHash4) >> (32 - bits);
            case 5: return uint32_t(((v & 0xFFFFFFFFFFull) * LzHash5) >> (64 - bits));
            case 6: return uint32_t(((v & 0xFFFFFFFFFFFFull) * LzHash6) >> (64 - bits));
            case 7: return uint32_t(((v & 0xFFFFFFFFFFFFFFull) * LzHash7) >> (64 - bits));
            default: return uint32_t((v * LzHash8) >> (64 - bits));
        }
    }

    // The 64-bit multiplier of a key of `length` bytes (4 to 8), for a hash
    // taken as ((v & lz_key_mask(length)) * lz_multiplier(length)) >> (64 - bits)
    constexpr uint64_t lz_multiplier(unsigned length) noexcept {
        return length <= 4 ? LzHash4Wide : length == 5 ? LzHash5 : length == 6 ? LzHash6 : length == 7 ? LzHash7 : LzHash8;
    }

    constexpr uint64_t lz_key_mask(unsigned length) noexcept {
        return length >= 8 ? ~uint64_t(0) : (uint64_t(1) << (8 * length)) - 1;
    }
}
