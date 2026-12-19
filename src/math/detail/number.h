//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/math/detail/limb.h>
#include <sgcl/math/detail/nat.h>
#include <src/math/detail/mul.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

// The number theory of magnitudes: the greatest common divisor by
// Lehmer's method and the inverse modulo a number by the same method with
// the cofactor carried along (Knuth, TAOCP vol. 2, 4.5.2, algorithm L),
// Montgomery's multiplication (Montgomery, "Modular multiplication
// without trial division", 1985) and the exponentiation over it with
// sliding windows, and the two halves of the Baillie–PSW test: the strong
// probable-prime test of Miller and Rabin and the strong Lucas test with
// Selfridge's parameters (Baillie and Wagstaff, "Lucas pseudoprimes",
// 1980). The algorithms that are sums of whole-number operations — the
// power, the square root, the factorial — are in big_integer.h, written in
// the operators of the class.
namespace sgcl::inline v1::math::detail {
    // The greatest common divisor of two words, by the binary method
    constexpr Limb gcd_word(Limb a, Limb b) noexcept {
        if (!a) {
            return b;
        }
        if (!b) {
            return a;
        }
        int shift = std::countr_zero(a | b);
        a >>= std::countr_zero(a);
        while (b) {
            b >>= std::countr_zero(b);
            if (a > b) {
                std::swap(a, b);
            }
            b -= a;
        }
        return a << shift;
    }

    // The 64 bits of x[0..n) that start at bit h (zeros past the top)
    SGCL_API Limb bits_at(const Limb* x, size_t n, size_t h) noexcept;

    // The steps of Euclid's algorithm that the top 62 bits of u and v
    // decide on their own, as the matrix (a b; c d) that takes (u, v) to
    // the pair those steps reach: u' = a·u + b·v, v' = c·u + d·v. The
    // simulation stops at the first quotient the two bounds of Knuth's
    // algorithm L do not agree on; b == 0 means no step was certain, and
    // the caller divides.
    struct Cosequence {
        int64_t a;
        int64_t b;
        int64_t c;
        int64_t d;
        size_t steps;
    };

    SGCL_API Cosequence lehmer_simulate(Limb uh, Limb vh) noexcept;

    // Both halves of a step of Lehmer's method in one pass over u and v:
    // t = a·u + b·v and w = c·u + d·v, where a and b have opposite signs
    // (or one is zero), and so have c and d, and both results are known
    // not to be negative (u' and v' of the pair the cosequence reached).
    // u and v are read once for the four products; each result is a
    // product added and one subtracted, carried in two chains and a
    // borrow. t and w have room for n limbs, u and v are of n limbs (v
    // with zeros at the top); the normalized lengths into tn and wn.
    SGCL_API void lehmer_update(Limb* t, size_t& tn, Limb* w, size_t& wn, const Limb* u, const Limb* v, size_t n, const Cosequence& cs) noexcept;

    // The cofactors' half of the same step: st = |a|·su + |b|·sv and
    // sw = |c|·su + |d|·sv in one pass, sums of magnitudes (the terms of
    // each have one sign); su and sv of n limbs, st and sw of n + 1, the
    // normalized lengths into stn and swn
    SGCL_API void lehmer_update_sums(Limb* st, size_t& stn, Limb* sw, size_t& swn, const Limb* su, const Limb* sv, size_t n, const Cosequence& cs) noexcept;

    // The top 62 bits of u and the bits of v at the same place, for the
    // simulation: a u of 62 bits or fewer is taken whole
    SGCL_INLINE_HOT void lehmer_tops(const Limb* u, size_t un, const Limb* v, size_t vn, Limb& uh, Limb& vh) noexcept {
        size_t bits = un * 64 - size_t(std::countl_zero(u[un - 1]));
        size_t h = bits > 62 ? bits - 62 : 0;
        uh = bits_at(u, un, h);
        vh = bits_at(v, vn, h);
    }

    // The greatest common divisor of a and b, both normalized and not
    // zero, into r (room for the shorter's length); its length returned
    SGCL_API size_t gcd_lehmer(Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn) noexcept;

    // The inverse of a modulo m (1 <= a < m, both normalized) into r
    // (room for mn limbs): its length, or 0 when gcd(a, m) is not 1. The
    // same steps as gcd_lehmer on (m, a), with the coefficient s of each
    // remainder (remainder ≡ s·a mod m) carried along. The coefficients of
    // two consecutive remainders have opposite signs, and so have a and b
    // (and c and d) of every cosequence, so each new coefficient is a sum
    // of magnitudes and the sign follows.
    SGCL_API size_t inverse_lehmer(Limb* r, const Limb* a, size_t an, const Limb* m, size_t mn) noexcept;

    // Arithmetic modulo an odd m of n limbs in Montgomery's form: a
    // residue x stands for x·R mod m (R = 2^(64n)), so that a product needs
    // no division — x·y·R^-1 is the product and a reduction (REDC) of n
    // multiplications of m by a limb. The working memory is the object's
    // own, so a long exponentiation allocates nothing after it is made;
    // an object is used by one thread at a time.
    class Montgomery {
    public:
        SGCL_API Montgomery(const Limb* m, size_t n) noexcept;

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _n;
        }

        SGCL_INLINE_HOT const Limb* modulus() const noexcept {
            return _m.data();
        }

        SGCL_INLINE_HOT const Limb* one() const noexcept {
            return _one.data();
        }

        SGCL_INLINE_HOT const Limb* minus_one() const noexcept {
            return _minus_one.data();
        }

        // r = x·R mod m for any x of xn limbs (r of n limbs)
        SGCL_INLINE_HOT void to(Limb* r, const Limb* x, size_t xn) noexcept {
            to(r, x, xn, false);
        }

        // r = x·R^-1 mod m: the ordinary number of a residue
        SGCL_INLINE_HOT void from(Limb* r, const Limb* x) noexcept {
            sgcl::detail::copy_bytes(_t.data(), x, _n * sizeof(Limb));
            sgcl::detail::fill_bytes(_t.data() + _n, 0, _n * sizeof(Limb));
            reduce(r);
        }

        // r = x·y·R^-1 mod m; r may be x or y
        SGCL_INLINE_HOT void mul(Limb* r, const Limb* x, const Limb* y) noexcept {
            detail::mul(_t.data(), x, _n, y, _n, Arena(_scratch.data(), _scratch.size()));
            reduce(r);
        }

        // r = x ± y mod m; r may be x or y
        SGCL_INLINE_HOT void add(Limb* r, const Limb* x, const Limb* y) noexcept {
            Limb carry = add_n(r, x, y, _n);
            if (carry || compare_n(r, _m.data(), _n) >= 0) {
                sub_n(r, r, _m.data(), _n);
            }
        }

        SGCL_INLINE_HOT void sub(Limb* r, const Limb* x, const Limb* y) noexcept {
            if (sub_n(r, x, y, _n)) {
                add_n(r, r, _m.data(), _n);
            }
        }

        // r = x / 2 mod m: an odd x has m added first (m is odd), and the
        // halving holds for residues as for numbers
        SGCL_API void half(Limb* r, const Limb* x) noexcept;

        SGCL_INLINE_HOT bool equal(const Limb* x, const Limb* y) const noexcept {
            return !compare_n(x, y, _n);
        }

        SGCL_INLINE_HOT bool is_zero(const Limb* x) const noexcept {
            return !normalized(x, _n);
        }

    private:
        // (x·β^n) mod m, or R mod m itself
        SGCL_API void to(Limb* r, const Limb* x, size_t xn, bool unity) noexcept;

        // r = t·R^-1 mod m for the 2n limbs of t below m·R: each row adds
        // the multiple of m that clears the lowest limb, whose place then
        // keeps the row's carry for the sum at the end
        SGCL_API void reduce(Limb* r) noexcept;

        size_t _n;
        std::vector<Limb> _m;
        std::vector<Limb> _t;
        std::vector<Limb> _scratch;
        std::vector<Limb> _one;
        std::vector<Limb> _minus_one;
        Limb _minus_inverse = 0;
    };

    // r = x^e for a residue x (Montgomery's form) and an exponent e[0..en)
    // not zero, by sliding windows: the odd powers x, x^3, … x^(2^k - 1)
    // made once, then per window of the exponent's bits k squares and one
    // product, a run of zeros costing a square a bit
    SGCL_API void mod_pow_windows(Montgomery& mg, Limb* r, const Limb* x, const Limb* e, size_t en) noexcept;

    // The strong probable-prime test to a base b (a residue in Montgomery's
    // form) of the odd n = d·2^s + 1 the Montgomery object is for: b^d is 1
    // or -1, or one of its squarings before the s-th is -1
    SGCL_API bool strong_probable_prime(Montgomery& mg, const Limb* base, const Limb* d, size_t dn, size_t s) noexcept;

    // The Jacobi symbol (a/b) of two words, b odd
    constexpr int jacobi_word(Limb a, Limb b) noexcept {
        int result = 1;
        a %= b;
        while (a) {
            int z = std::countr_zero(a);
            a >>= z;
            if ((z & 1) && (b % 8 == 3 || b % 8 == 5)) {
                result = -result;
            }
            // (a/b) = (b/a), but for a and b both 3 modulo 4
            if (a % 4 == 3 && b % 4 == 3) {
                result = -result;
            }
            Limb t = b % a;
            b = a;
            a = t;
        }
        return b == 1 ? result : 0;
    }

    // (D/n) for a small odd D of either sign and an odd n of many limbs:
    // (-1/n) by n modulo 4, and (|D|/n) by reciprocity from n mod |D|
    SGCL_API int jacobi_small(int64_t d, const Limb* n, size_t nn) noexcept;

    // The strong Lucas probable-prime test of an odd n that is not a
    // square, with Selfridge's parameters: D the first of 5, -7, 9, -11, …
    // with (D/n) = -1, P = 1, Q = (1 - D)/4. With n + 1 = d·2^s, n passes
    // when U_d ≡ 0 or V_(d·2^r) ≡ 0 for some r < s. The sequences are
    // walked over the bits of d by doubling — U_2k = U_k·V_k, V_2k =
    // V_k² - 2Q^k — and a step up — U_(k+1) = (U_k + V_k)/2, V_(k+1) =
    // (D·U_k + V_k)/2 — all in Montgomery's form. A D with (D/n) = 0 is a
    // factor, and n is not prime unless it is |D|.
    SGCL_API bool strong_lucas_probable_prime(Montgomery& mg, const Limb* np, size_t nn) noexcept;
}
