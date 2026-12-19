//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// Poly1305 a block at a time in general registers (sgcl/crypto/detail/
// poly1305.h, the derivation): the authenticator's own scalar path and the
// steps the AEAD's seal runs between ChaCha20's rounds on arm64
// (src/crypto/chacha20_poly1305.cpp), inline in both
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/poly1305.h>
#include <sgcl/crypto/detail/words.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto::detail::poly_step {
    // a + b + carry; the carry out (0 or 1) into carry
    SGCL_INLINE_HOT uint64_t add_carry(uint64_t a, uint64_t b, uint64_t& carry) noexcept {
#if defined(__SIZEOF_INT128__)
        const unsigned __int128 t = (unsigned __int128)a + b + carry;
        carry = uint64_t(t >> 64);
        return uint64_t(t);
#else
        const uint64_t s = a + b;
        const uint64_t t = s + carry;
        carry = uint64_t(s < a) | uint64_t(t < s);
        return t;
#endif
    }

    // (h0, h1, h2) += c, the carry through the three words
    SGCL_INLINE_HOT void add_low(uint64_t& h0, uint64_t& h1, uint64_t& h2, uint64_t c) noexcept {
        uint64_t carry = 0;
        h0 = add_carry(h0, c, carry);
        h1 = add_carry(h1, 0, carry);
        h2 += carry;
    }

    // h·r modulo p, h's third word below 8 (the header's derivation):
    //   t0 = h0·r0 + h1·s1            at 2^0
    //   t1 = h0·r1 + h1·r0 + h2·s1    at 2^64
    //   t2 = h2·r0                    at 2^128
    // each product below 2^125 (r's words below 2^60, s1 below 2^61),
    // then the bits from 2^130 up folded down times 5: the result's third
    // word is at most 4
    SGCL_INLINE_HOT void multiply(uint64_t& h0, uint64_t& h1, uint64_t& h2, uint64_t r0, uint64_t r1, uint64_t s1) noexcept {
        Wide t0 = mul64(h0, r0);
        add_wide(t0, mul64(h1, s1));
        Wide t1 = mul64(h0, r1);
        add_wide(t1, mul64(h1, r0));
        add_wide(t1, {h2 * s1, 0});
        const uint64_t t2 = h2 * r0;
        add_wide(t1, {t0.hi, 0});
        uint64_t d0 = t0.lo, d1 = t1.lo, d2 = t1.hi + t2;
        // d2's bits from 2 up are multiples of 2^130: (d2 >> 2)·5 back at the bottom
        const uint64_t c = (d2 & ~uint64_t(3)) + (d2 >> 2);
        d2 &= 3;
        add_low(d0, d1, d2, c);
        h0 = d0;
        h1 = d1;
        h2 = d2;
    }

    // One block of p: h = (h + m + high·2^128)·r
    SGCL_INLINE_HOT void block(uint64_t& h0, uint64_t& h1, uint64_t& h2, const unsigned char* p, uint64_t high, uint64_t r0, uint64_t r1, uint64_t s1) noexcept {
        uint64_t carry = 0;
        h0 = add_carry(h0, load_le64(p), carry);
        h1 = add_carry(h1, load_le64(p + 8), carry);
        h2 += carry + high;
        multiply(h0, h1, h2, r0, r1, s1);
    }

    // n blocks, a block at a time
    SGCL_INLINE_HOT void scalar_blocks(Poly1305& s, const unsigned char* p, size_t n, uint64_t high) noexcept {
        uint64_t h0 = s.h0, h1 = s.h1, h2 = s.h2;
        const uint64_t r0 = s.r0, r1 = s.r1, s1 = s.s1;
        for (; n > 0; --n, p += 16) {
            block(h0, h1, h2, p, high, r0, r1, s1);
        }
        s.h0 = h0;
        s.h1 = h1;
        s.h2 = h2;
    }

    // h's third word down to 3 or less: (h2 >> 2)·5 added at the bottom
    // (h then below 2^130 + 5)
    SGCL_INLINE_HOT void fold(uint64_t& h0, uint64_t& h1, uint64_t& h2) noexcept {
        const uint64_t c = (h2 & ~uint64_t(3)) + (h2 >> 2);
        h2 &= 3;
        add_low(h0, h1, h2, c);
    }
}
