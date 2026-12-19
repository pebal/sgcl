//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

// The ring of ML-KEM (FIPS 203 §2.3, §4.3): polynomials of 256
// coefficients in Z_q, q = 3329, modulo X^256 + 1, and their number-
// theoretic transform. A coefficient is a uint16_t in [0, q), always
// reduced: every operation takes reduced values and gives one. What is
// secret goes through all of this (the private vector s, the errors, the
// message), so nothing here branches on a value or divides one: a
// product is reduced by Barrett's multiplication, a conditional
// subtraction is a mask, Compress is a multiplication and a shift rather
// than the division by q of its definition (a division takes a time that
// depends on its operand on some processors: KyberSlash, 2024). The
// constants ζ^BitRev7(i) and ζ^(2·BitRev7(i)+1) are computed here from ζ =
// 17, not typed in (FIPS 203 Appendix A lists them; the tests compare).
namespace sgcl::inline v1::crypto::detail::mlkem {
    inline constexpr uint16_t Q = 3329;
    inline constexpr size_t N = 256;

    using Poly = std::array<uint16_t, N>;

    // A word the optimizer may not reason about, as the EC and 25519 code
    // has it (ec_field.h's ct_barrier): the condition bit of every masked
    // subtraction goes through it, so that the compiler cannot turn the
    // mask back into a branch (clang did that to Kyber's reference
    // poly_frommsg, "Clangover", 2024). Not at compile time: the tables are
    // made there
    SGCL_INLINE_HOT constexpr uint32_t barrier(uint32_t v) noexcept {
#if defined(__GNUC__) || defined(__clang__)
        if (!std::is_constant_evaluated()) {
            __asm__("" : "+r"(v));
        }
#endif
        return v;
    }

    // a mod q for a < 2^24 (a product of two reduced values is below
    // 3329² < 2^24): Barrett with m = ⌊2^36 / q⌋, the quotient off by at
    // most one below, which the masked subtraction corrects
    SGCL_INLINE_HOT constexpr uint16_t reduce(uint32_t a) noexcept {
        constexpr uint64_t M = (uint64_t(1) << 36) / Q;
        uint32_t t = uint32_t((uint64_t(a) * M) >> 36);
        uint32_t r = a - t * Q;                              // [0, 2q)
        r -= Q & (0u - barrier(uint32_t((int32_t(Q - 1) - int32_t(r)) >> 31 & 1)));   // r >= q: minus q
        return uint16_t(r);
    }

    // a + b, a − b and a·b mod q, of reduced values
    SGCL_INLINE_HOT constexpr uint16_t add(uint16_t a, uint16_t b) noexcept {
        uint32_t r = uint32_t(a) + b;                        // [0, 2q)
        r -= Q & (0u - barrier(uint32_t((int32_t(Q - 1) - int32_t(r)) >> 31 & 1)));
        return uint16_t(r);
    }

    SGCL_INLINE_HOT constexpr uint16_t sub(uint16_t a, uint16_t b) noexcept {
        uint32_t r = uint32_t(a) + Q - b;                    // [1, 2q)
        r -= Q & (0u - barrier(uint32_t((int32_t(Q - 1) - int32_t(r)) >> 31 & 1)));
        return uint16_t(r);
    }

    SGCL_INLINE_HOT constexpr uint16_t mul(uint16_t a, uint16_t b) noexcept {
        return reduce(uint32_t(a) * b);
    }

    // BitRev7 of FIPS 203 §2.3: the seven bits of i reversed
    constexpr unsigned bitrev7(unsigned i) noexcept {
        unsigned r = 0;
        for (unsigned k = 0; k < 7; ++k) {
            r |= ((i >> k) & 1) << (6 - k);
        }
        return r;
    }

    constexpr uint16_t power(uint16_t base, unsigned e) noexcept {
        uint16_t r = 1;
        for (unsigned k = 0; k < e; ++k) {
            r = mul(r, base);
        }
        return r;
    }

    // ζ^BitRev7(i) for the transform (i < 128), ζ^(2·BitRev7(i)+1) for the
    // products of degree-one pieces (i < 128)
    struct Tables {
        uint16_t zetas[128] = {};
        uint16_t gammas[128] = {};

        constexpr Tables() noexcept {
            for (unsigned i = 0; i < 128; ++i) {
                zetas[i] = power(17, bitrev7(i));
                gammas[i] = power(17, 2 * bitrev7(i) + 1);
            }
        }
    };

    inline constexpr Tables tables;

    // 128^−1 mod q: the factor Algorithm 10 ends with
    inline constexpr uint16_t InverseOf128 = 3303;

    // Algorithm 9: the transform in place
    SGCL_API void ntt(Poly& f) noexcept;

    // Algorithm 10: its inverse in place
    SGCL_API void ntt_inverse(Poly& f) noexcept;

    // Algorithms 11 and 12: the product of two transforms, a product of
    // 128 polynomials of degree one modulo X² − γ each
    SGCL_API void multiply_ntts(Poly& h, const Poly& f, const Poly& g) noexcept;

    // h += the product of two transforms: the inner products of the vectors
    SGCL_API void multiply_ntts_add(Poly& h, const Poly& f, const Poly& g) noexcept;

    // The same four in plain C++: the vector code's reference (the tests
    // compare them on random polynomials)
    SGCL_API void ntt_portable(Poly& f) noexcept;
    SGCL_API void ntt_inverse_portable(Poly& f) noexcept;
    SGCL_API void multiply_ntts_portable(Poly& h, const Poly& f, const Poly& g) noexcept;
    SGCL_API void multiply_ntts_add_portable(Poly& h, const Poly& f, const Poly& g) noexcept;

    inline void poly_add(Poly& h, const Poly& f) noexcept {
        for (size_t i = 0; i < N; ++i) {
            h[i] = add(h[i], f[i]);
        }
    }

    inline void poly_sub(Poly& h, const Poly& f) noexcept {
        for (size_t i = 0; i < N; ++i) {
            h[i] = sub(h[i], f[i]);
        }
    }

    // Compress_d (§4.2.1, 4.7): ⌈(2^d / q)·x⌋ mod 2^d, for 1 ≤ d ≤ 11. The
    // quotient of x·2^d by q by Barrett's multiplication, set right by a
    // masked correction, and rounded half up by the remainder's size: no
    // division, no branch
    constexpr uint16_t compress(uint16_t x, unsigned d) noexcept {
        constexpr uint64_t M = (uint64_t(1) << 36) / Q;
        uint32_t dividend = uint32_t(x) << d;                // < 2^23
        uint32_t quotient = uint32_t((uint64_t(dividend) * M) >> 36);
        uint32_t r = dividend - quotient * Q;                // [0, 2q)
        uint32_t over = barrier(uint32_t((int32_t(Q - 1) - int32_t(r)) >> 31) & 1);   // r >= q
        quotient += over;
        r -= Q & (0u - over);
        quotient += barrier(uint32_t((int32_t(Q / 2) - int32_t(r)) >> 31) & 1);         // r > q/2 (q odd: r ≥ 1665): up
        return uint16_t(quotient & ((1u << d) - 1));
    }

    // Decompress_d (4.8): ⌈(q / 2^d)·y⌋, for y < 2^d
    SGCL_INLINE_HOT constexpr uint16_t decompress(uint16_t y, unsigned d) noexcept {
        return uint16_t((uint32_t(y) * Q + (uint32_t(1) << (d - 1))) >> d);
    }

    // ByteEncode_d (Algorithm 5): 256 values of d bits, little-endian bit
    // after bit, into 32·d bytes. For d < 12 the values are below 2^d, for
    // d = 12 below q
    SGCL_API void byte_encode(uint8_t* out, const Poly& f, unsigned d) noexcept;

    // ByteDecode_d (Algorithm 6): 32·d bytes into 256 values of d bits;
    // for d = 12 each value taken mod q (the encapsulation key's check,
    // §7.2, compares its encoding again with the bytes)
    SGCL_API void byte_decode(Poly& f, const uint8_t* in, unsigned d) noexcept;

    inline void poly_compress(Poly& f, unsigned d) noexcept {
        for (auto& c : f) {
            c = compress(c, d);
        }
    }

    inline void poly_decompress(Poly& f, unsigned d) noexcept {
        for (auto& c : f) {
            c = decompress(c, d);
        }
    }
}
