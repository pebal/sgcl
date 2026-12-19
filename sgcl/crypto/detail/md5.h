//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>

// The compression function of MD5 (RFC 1321 §3.4): four rounds of sixteen
// steps over four words, the block's sixteen little-endian words read once.
// No processor has an instruction for it, so there is one path: the 64 steps
// unrolled at compile time, each step's function, constant, rotation and
// word index constants of the step, nothing read from a table and no branch.
// The functions are written so that the step's critical path is short: F
// as ((c ^ d) & b) ^ d, G as (b & d) + (c & ~d) (the two terms have no bit in
// common, so the sum is their OR and the two halves do not wait for each
// other), H as b ^ c ^ d and I as c ^ (b | ~d).
namespace sgcl::inline v1::crypto::detail {
    inline constexpr uint32_t md5_iv[4] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};

    // T[i] = floor(2^32 * |sin(i + 1)|) and the shifts of §3.4
    inline constexpr uint32_t md5_t[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};

    inline constexpr int md5_s[16] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};

    // The word step i reads: i, 5i + 1, 3i + 5, 7i (mod 16) by round
    constexpr int md5_word(int i) noexcept {
        return i < 16 ? i : i < 32 ? (5 * i + 1) & 15 : i < 48 ? (3 * i + 5) & 15 : (7 * i) & 15;
    }

    SGCL_API void md5_compress(uint32_t* h, const unsigned char* p, size_t blocks) noexcept;

    struct Md5Traits {
        using word = uint32_t;
        static constexpr size_t words = 4;
        static constexpr size_t block = 64;
        static constexpr size_t length_bytes = 8;
        static constexpr bool little_endian = true;   // the length and the digest, as RFC 1321 §3.2 and §3.5 have them

        SGCL_INLINE_HOT static void compress(uint32_t* h, const unsigned char* p, size_t blocks) noexcept {
            md5_compress(h, p, blocks);
        }
    };
}
