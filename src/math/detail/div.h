//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/math/detail/limb.h>
#include <src/math/detail/mul.h>

#include <algorithm>
#include <cstddef>

// The division of magnitudes by a divisor of two limbs or more (one limb
// goes to div_1, nat.h): Knuth's algorithm D (The Art of Computer
// Programming, vol. 2, 4.3.1), quadratic, and above its threshold the
// recursive division of Burnikel and Ziegler ("Fast recursive division",
// 1998, in the form of Brent and Zimmermann, Modern Computer Arithmetic,
// 1.4.3), which costs two recursive divisions of half the size and two
// products of that size — as much as a few multiplications.
namespace sgcl::inline v1::math::detail {
    // The loop of algorithm D over u[0..un) by a normalized v[0..vn) (the
    // top bit of its top limb set, vn >= 2), for u whose top vn limbs are
    // below v: the quotient into q[0 .. un - vn), the remainder left in
    // u[0..vn). q is not u.
    //
    // The estimate of each quotient limb from the top two limbs of the
    // remainder and the top limb of the divisor is at most two too large,
    // and the test against the divisor's second limb (D3) leaves it at
    // most one too large — the case that the multiplication and
    // subtraction (D4) find by going negative, and put right by adding
    // the divisor back once (D6). The add-back comes up about twice in
    // 2^64 digits and is tested by a case built for it
    // (tests/math/big_int.cpp, DivisionAddBack).
    SGCL_API void div_knuth_core(Limb* q, Limb* u, size_t un, const Limb* v, size_t vn) noexcept;

    // q = a / b and r = a % b, for a and b normalized, bn >= 2 and
    // an >= bn. q has room for an - bn + 1 limbs and r for bn, all
    // written; r may be null when only the quotient is wanted. Neither
    // may be a or b.
    //
    // Both are shifted first until the divisor's top bit is set (step
    // D1), in working memory of the call's own, the dividend with one
    // limb more, which the shift leaves below the divisor
    SGCL_API void div_knuth(Limb* q, Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn) noexcept;

    // r[0..rn) -= (x + top·β^xn)·y, where the product has at most rn + 1
    // limbs; what the subtraction borrowed past the top of r returned (0
    // when the result is not negative). t has room for xn + yn + 1 limbs.
    SGCL_API Limb sub_product(Limb* r, size_t rn, const Limb* x, size_t xn, Limb top, const Limb* y, size_t yn, Limb* t, Arena arena) noexcept;

    // a[0 .. n+m) divided by the normalized b[0..n), m <= n: the quotient
    // into q[0..m) with its limb above (0 or 1) returned, the remainder
    // into a[0..n). Brent and Zimmermann's RecursiveDivRem: the top half
    // of the quotient from the top of the dividend over the top of the
    // divisor, corrected for the divisor's low half (at most a few times,
    // since the divisor is normalized); the bottom half the same way from
    // what that leaves.
    SGCL_API Limb div_bz_rec(Limb* q, Limb* a, const Limb* b, size_t n, size_t m, Arena arena) noexcept;

    // The working memory of div_bz_rec for a divisor of n limbs and a
    // quotient of at most n: the products' buffers of every level (n + 1
    // at the top, a level that shortens the divisor to the quotient's
    // length and then levels that halve), and the multiplication's own
    SGCL_INLINE_HOT size_t div_bz_scratch(size_t n) noexcept {
        return 4 * n + 256 + mul_scratch(n);
    }

    // The same contract as div_knuth, by Burnikel–Ziegler: the dividend,
    // shifted as in D1, is divided a block of the divisor's length of
    // quotient at a time from the top, each block by div_bz_rec — the
    // first one shorter when the quotient's length is not a multiple
    SGCL_API void div_bz(Limb* q, Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn) noexcept;

    // The division of the same contract by the road the lengths call for
    SGCL_INLINE_HOT void divide(Limb* q, Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn) noexcept {
        size_t t = std::max<size_t>(thresholds.burnikel_ziegler, 4);
        if (bn < t || an - bn + 1 < t) {
            div_knuth(q, r, a, an, b, bn);
        } else {
            div_bz(q, r, a, an, b, bn);
        }
    }
}
