//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/math/detail/limb.h>
#include <sgcl/math/detail/nat.h>

#include <algorithm>
#include <cassert>
#include <cstddef>

// The fast multiplications of magnitudes: Karatsuba's (three products of
// half the length for four) and Toom's in three parts (five products of a
// third of the length for nine), each with a square of its own that needs
// fewer products still, over the schoolbook ones of nat.h below their
// thresholds. Written from Knuth, TAOCP vol. 2, 4.3.3, and for the
// interpolation of Toom-3 from Bodrato and Zanoni, "Integer and
// polynomial multiplication: towards optimal Toom-Cook matrices" (2007):
// the points 0, 1, -1, -2 and infinity, and the sequence of exact
// divisions by 2 and 3 it gives.
namespace sgcl::inline v1::math::detail {
    // Where each algorithm takes over, in limbs of the shorter operand
    // (of the one operand for a square, of the divisor and the quotient
    // for a division, of the number for the conversions). Set by
    // measurement against the algorithm below each (bench_math); the
    // tests lower them to a few limbs so that every road is taken on
    // small numbers and checked against the schoolbook one. Nothing but a
    // test writes them.
    struct Thresholds {
        size_t karatsuba = 22;
        size_t toom3 = 160;
        size_t square_karatsuba = 40;
        size_t square_toom3 = 220;
        size_t burnikel_ziegler = 20;
        size_t to_string = 32;
        size_t parse = 100;
    };

    SGCL_API extern constinit Thresholds thresholds;

    // Working memory handed down a recursion: each call takes what it
    // needs from the front before it calls deeper, and a call deeper
    // takes from what is left, so the calls one after another at the same
    // depth use the same limbs. The size is worked out beforehand
    // (mul_scratch); a debug build checks it is enough.
    class Arena {
    public:
        SGCL_INLINE_HOT Arena(Limb* p, size_t n) noexcept
        : _p(p)
        , _left(n) {
        }

        SGCL_INLINE_HOT Limb* take(size_t n) noexcept {
            assert(n <= _left);
            Limb* r = _p;
            _p += n;
            _left -= n;
            return r;
        }

    private:
        Limb* _p;
        size_t _left;
    };

    // Enough working memory for a product whose longer operand has n
    // limbs: a level of Karatsuba takes at most 4n + 5 limbs and one of
    // Toom-3 4n + 20, and hands on at most n/2 + 1 to the level below;
    // the split of an unbalanced product takes 2m for a shorter operand
    // of m <= (n + 1)/2 and hands on m
    SGCL_API size_t mul_scratch(size_t n) noexcept;

    // The length once the zeros at the top are dropped, and the operands
    // of the recursions below compared and subtracted at their true
    // lengths: |x - y| into r of n limbs (x, y of at most n), whether y
    // was the larger returned
    SGCL_API bool abs_diff(Limb* r, size_t n, const Limb* x, size_t xn, const Limb* y, size_t yn) noexcept;

    // r = x + y for numbers with signs (a magnitude and whether it is
    // negative), into r of n limbs, which must hold the result; the sign
    // of the result returned (never negative for zero). r may be x or y.
    SGCL_API bool signed_add(Limb* r, size_t n, const Limb* x, size_t xn, bool xneg, const Limb* y, size_t yn, bool yneg) noexcept;

    // a / 3 in place for an a that 3 divides: each limb of the quotient is
    // the limb of what is left times the inverse of 3 modulo 2^64, and
    // what that product takes above the limb is borrowed from the next
    // (exact division, Jebelean 1993)
    SGCL_API void divexact_3(Limb* a, size_t n) noexcept;

    // a >>= 1 in place, over n limbs
    SGCL_API void halve(Limb* a, size_t n) noexcept;

    inline void mul_rec(Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn, Arena arena) noexcept;
    inline void sqr_rec(Limb* r, const Limb* a, size_t n, Arena arena) noexcept;

    // An operand much longer than the other: cut into pieces of the
    // shorter one's length, each piece's product added in at its place
    SGCL_API void mul_unbalanced(Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn, Arena arena) noexcept;

    // Karatsuba for an >= bn > (an + 1)/2: a = a1·β^m + a0 and b likewise
    // with m = ceil(an/2), and the middle term from one product of
    // differences — a0·b1 + a1·b0 = a0·b0 + a1·b1 + (a0 - a1)(b1 - b0) —
    // whose operands stay within m limbs, where their sums would not
    SGCL_API void mul_karatsuba(Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn, Arena arena) noexcept;

    SGCL_API void sqr_karatsuba(Limb* r, const Limb* a, size_t n, Arena arena) noexcept;

    // The values of a = a2·x² + a1·x + a0 (x = β^k) at 1, -1 and -2, each
    // into k + 1 limbs with its sign: a(1) = (a0 + a2) + a1, a(-1) =
    // (a0 + a2) - a1, a(-2) = 2(a(-1) + a2) - a0
    struct Toom3Points {
        Limb* at1;
        Limb* at_minus1;
        Limb* at_minus2;
        bool minus1_negative;
        bool minus2_negative;
    };

    SGCL_API Toom3Points toom3_evaluate(const Limb* a, size_t an, size_t k, Arena& arena) noexcept;

    // From the products at 1, -1 and -2 (in w1, wm1, wm2, of w limbs each,
    // with the signs of the last two) and the ones at 0 and infinity
    // already in place in r, the three middle coefficients, added in at
    // their places: r holds c0 in [0, 2k), c4 in [4k, n), and zeros between
    SGCL_API void toom3_interpolate(Limb* r, size_t n, size_t k, Limb* w1, Limb* wm1, bool nm1, Limb* wm2, bool nm2, size_t w) noexcept;

    // Toom-3 for an >= bn > 2·ceil(an/3): both in three parts of k =
    // ceil(an/3) limbs (the top ones shorter), five products instead of
    // nine
    SGCL_API void mul_toom3(Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn, Arena arena) noexcept;

    SGCL_API void sqr_toom3(Limb* r, const Limb* a, size_t an, Arena arena) noexcept;

    // r = a · b for an >= bn, r of an + bn limbs, all written, neither a
    // nor b; the road chosen by the shorter length
    SGCL_INLINE_HOT void mul_rec(Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn, Arena arena) noexcept {
        assert(an >= bn);
        if (bn < std::max<size_t>(thresholds.karatsuba, 2)) {
            mul_basecase(r, a, an, b, bn);
        } else if (bn <= (an + 1) / 2) {
            mul_unbalanced(r, a, an, b, bn, arena);
        } else if (bn < std::max<size_t>(thresholds.toom3, 3) || bn <= 2 * ((an + 2) / 3)) {
            mul_karatsuba(r, a, an, b, bn, arena);
        } else {
            mul_toom3(r, a, an, b, bn, arena);
        }
    }

    SGCL_INLINE_HOT void sqr_rec(Limb* r, const Limb* a, size_t n, Arena arena) noexcept {
        if (n < std::max<size_t>(thresholds.square_karatsuba, 2)) {
            sqr_basecase(r, a, n);
        } else if (n < std::max<size_t>(thresholds.square_toom3, 3)) {
            sqr_karatsuba(r, a, n, arena);
        } else {
            sqr_toom3(r, a, n, arena);
        }
    }

    // r = a · b in either order, r of an + bn limbs, all written, neither
    // a nor b; working memory from the arena given, which holds at least
    // mul_scratch(min(max(an, bn), 2·min(an, bn)))
    SGCL_API void mul(Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn, Arena arena) noexcept;

    // The working memory mul above wants for operands of these lengths
    SGCL_INLINE_HOT size_t mul_scratch(size_t an, size_t bn) noexcept {
        size_t longer = std::max(an, bn);
        size_t shorter = std::min(an, bn);
        return mul_scratch(std::min(longer, 2 * shorter));
    }

    // The same with its own working memory; the same operand twice is
    // squared
    SGCL_API void mul(Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn) noexcept;
}
