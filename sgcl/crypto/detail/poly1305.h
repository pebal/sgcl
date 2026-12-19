//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/crypto/detail/paths.h>   // IWYU pragma: keep (the layout macros)

#include <cstddef>
#include <cstdint>

// Poly1305 (RFC 8439 §2.5): a one-time authenticator. The key's first half
// r, clamped, is a point; the message, in 16-byte blocks each with a 1
// appended (2^128, or 2^(8·len) for a short last block), is a polynomial
// evaluated at r modulo p = 2^130 - 5 by Horner's rule (h = (h + m)·r), and
// the tag is h + s (the key's second half) modulo 2^128.
//
// A block at a time (every machine, and the few blocks around a vector
// path's groups): h in two 64-bit words and a small third (h0 + h1·2^64 +
// h2·2^128, h2 below 8), r in two words. The clamping leaves r's words
// below 2^60 and the upper one a multiple of 4, so that h1·r1·2^128 =
// h1·(r1/4)·2^130 ≡ h1·(r1/4)·5 = h1·(r1 + r1/4) modulo p: the products at
// 2^128 and above fold down by s1 = r1 + r1/4, and a step is four 64 x 64
// -> 128 products (a mul and an umulh each on arm64, one mul on x86-64) and
// two single multiplications by h2. Carries go by adds with carry; the
// final reduction below p selects with a mask computed from the sign of h -
// p: nothing branches on the key, the accumulator or the message.
//
// Many blocks (src/crypto/detail/poly1305.cpp): on arm64 NEON, eight
// blocks a step in four lanes of 26-bit limbs; on x86-64 AVX2 (behind
// cpu::wide()), four blocks a step. Both start from the powers of r in
// 26-bit limbs, made at the first group of a message and kept here (the
// room of the vector paths is in the layout wherever the processor has one,
// SGCL_CRYPTO_PORTABLE or not, as for the keys of paths.h). Without a
// vector path, four blocks a step in limbs of 44, 44 and 42 bits against
// r^4 ... r, the powers made for the call and its frame wiped after it.
namespace sgcl::inline v1::crypto::detail {
    struct Poly1305 {
        // The 2^128 of a whole block (§2.5: each 16 bytes with a 1
        // appended); 0 for the padded last block of finish
        static constexpr uint64_t whole = 1;

        uint64_t r0, r1, s1;     // r clamped, and s1 = r1 + r1/4
        uint64_t h0, h1, h2;     // the accumulator
        uint64_t pad0, pad1;     // s, the key's second half
        unsigned char buffer[16];
        size_t buffered;
#if defined(SGCL_CRYPTO_LAYOUT_ARM64) || defined(SGCL_CRYPTO_LAYOUT_X86)
        // The powers in 26-bit limbs for the vector paths, lane by lane:
        // [0] r^8, r^7, r^6, r^5 and [1] r^4, r^3, r^2, r (lane j r^(8 - j)
        // and r^(4 - j)), limb by limb; made at the first group of a
        // message (powers_made)
        uint32_t lanes[2][5][4];
        uint64_t powers_made;
#endif

        // §2.5: r &= 0x0ffffffc0ffffffc0ffffffc0fffffff
        SGCL_API void init(const unsigned char* key) noexcept;

        // n whole blocks of p, each with `high` times 2^128 added (whole,
        // or 0 for a padded last block)
        SGCL_API void blocks(const unsigned char* p, size_t n, uint64_t high) noexcept;

        // The same a block at a time on every machine: the portable path,
        // which blocks takes for a few blocks and the tests hold the vector
        // paths to
        SGCL_API void blocks_scalar(const unsigned char* p, size_t n, uint64_t high) noexcept;

        SGCL_API void update(const unsigned char* p, size_t n) noexcept;

        // The tag; the state is wiped
        SGCL_API void finish(unsigned char* tag) noexcept;
    };
}
