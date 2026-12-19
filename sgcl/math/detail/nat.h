//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/math/detail/limb.h>

#include <bit>
#include <cstring>
#include <memory>

// The algorithms on magnitudes: runs of limbs, least significant first,
// given as a pointer and a length, with no sign and no ownership. A
// big_integer (big_integer.h) hands its limbs here as raw pointers for the
// length of one operation, which is safe because the operands are held
// by the caller for that whole time, and writes the result into a
// buffer it has just allocated and nobody else sees yet. "Normalized"
// means the top limb is not zero; a length of zero is the number zero.
// Nothing here allocates on the managed heap, and nothing throws.
namespace sgcl::inline v1::math::detail {
    // The length once the zero limbs at the top are dropped
    SGCL_INLINE_HOT size_t normalized(const Limb* a, size_t n) noexcept {
        while (n && !a[n - 1]) {
            --n;
        }
        return n;
    }

    // -1, 0, 1 as |a| is below, equal to or above |b|; both normalized
    SGCL_INLINE_HOT int compare(const Limb* a, size_t an, const Limb* b, size_t bn) noexcept {
        if (an != bn) {
            return an < bn ? -1 : 1;
        }
        for (size_t i = an; i-- > 0;) {
            if (a[i] != b[i]) {
                return a[i] < b[i] ? -1 : 1;
            }
        }
        return 0;
    }

    // r = a + b for an >= bn; r has room for an + 1 limbs, which are all
    // written (the last is the carry). r may be a or b.
    inline Limb add_n(Limb* r, const Limb* a, const Limb* b, size_t n) noexcept;
    inline Limb sub_n(Limb* r, const Limb* a, const Limb* b, size_t n) noexcept;

    SGCL_INLINE_HOT void add(Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn) noexcept {
        Limb carry = add_n(r, a, b, bn);
        size_t i = bn;
        for (; i < an; ++i) {
            Limb s = a[i] + carry;
            carry = s < carry;
            r[i] = s;
        }
        r[an] = carry;
    }

    // r = a - b for |a| >= |b| (an >= bn); r has room for an limbs. r
    // may be a or b.
    SGCL_INLINE_HOT void sub(Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn) noexcept {
        Limb borrow = sub_n(r, a, b, bn);
        size_t i = bn;
        for (; i < an; ++i) {
            Limb d = a[i] - borrow;
            borrow = a[i] < borrow;
            r[i] = d;
        }
    }

    // r = a + 1; r has room for n + 1 limbs, all written
    inline void add_one(Limb* r, const Limb* a, size_t n) noexcept {
        Limb carry = 1;
        for (size_t i = 0; i < n; ++i) {
            Limb s = a[i] + carry;
            carry = s < carry;
            r[i] = s;
        }
        r[n] = carry;
    }

    // r = a - 1 for a nonzero a; r has room for n limbs
    SGCL_API void sub_one(Limb* r, const Limb* a, size_t n) noexcept;

    // The loops of a number by one limb go eight limbs a step: the eight
    // products first, each on its own, then the sums in one chain of
    // add-with-carry (two for mul_add_1 and mul_sub_1, one taking the
    // products' high halves in, one adding into r), the carries folded into
    // one limb at the end of the step. A limb at a time, every sum waits
    // for the carry of the one before it through the multiplication: over
    // 100 limbs mul_1 58 -> 32 ns, mul_add_1 95 -> 48. The fold never
    // overflows: r + a * m + carry < 2^128 for limbs below 2^64.
    constexpr size_t LimbStep = 8;

    // r = a * m, the limb carried out returned; r may be a
    SGCL_API Limb mul_1(Limb* r, const Limb* a, size_t n, Limb m) noexcept;

    // r += a * m over n limbs of r, the limb carried out returned
    SGCL_API Limb mul_add_1(Limb* r, const Limb* a, size_t n, Limb m) noexcept;

    // r -= a * m over n limbs of r, the limb borrowed out returned
    SGCL_API Limb mul_sub_1(Limb* r, const Limb* a, size_t n, Limb m) noexcept;

    // r = a * b, the schoolbook way; r has room for an + bn limbs, all
    // written, and is neither a nor b. The fast multiplications (mul.h)
    // come down to this below their thresholds.
    SGCL_API void mul_basecase(Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn) noexcept;

    // r = a * a, the schoolbook way but each product of two different
    // limbs taken once and doubled: about half the multiplications of
    // mul_basecase. r has room for 2n limbs, all written, and is not a.
    SGCL_API void sqr_basecase(Limb* r, const Limb* a, size_t n) noexcept;

    // r[0..n) = a + b over n limbs each, the carry out returned; r may be
    // a or b. Nothing is written past n.
    // Sixteen limbs a step, then eight: the carry stays in the flags
    // through the step and goes into a register once per step, not once
    // per limb (a loop over 100 limbs 63 ns one at a time, 46 eight at a
    // time, 41 sixteen at a time)
    inline Limb add_n(Limb* r, const Limb* a, const Limb* b, size_t n) noexcept {
        Limb carry = 0;
        size_t i = 0;
        for (; i + 16 <= n; i += 16) {
            for (size_t k = 0; k < 16; ++k) {
                r[i + k] = add_carry(a[i + k], b[i + k], carry);
            }
        }
        for (; i + 8 <= n; i += 8) {
            for (size_t k = 0; k < 8; ++k) {
                r[i + k] = add_carry(a[i + k], b[i + k], carry);
            }
        }
        for (; i < n; ++i) {
            r[i] = add_carry(a[i], b[i], carry);
        }
        return carry;
    }

    // r[0..n) = a - b over n limbs each, the borrow out returned; r may
    // be a or b
    inline Limb sub_n(Limb* r, const Limb* a, const Limb* b, size_t n) noexcept {
        Limb borrow = 0;
        size_t i = 0;
        for (; i + 16 <= n; i += 16) {
            for (size_t k = 0; k < 16; ++k) {
                r[i + k] = sub_borrow(a[i + k], b[i + k], borrow);
            }
        }
        for (; i + 8 <= n; i += 8) {
            for (size_t k = 0; k < 8; ++k) {
                r[i + k] = sub_borrow(a[i + k], b[i + k], borrow);
            }
        }
        for (; i < n; ++i) {
            r[i] = sub_borrow(a[i], b[i], borrow);
        }
        return borrow;
    }

    // r[0..rn) += x, the carry out of limb rn - 1 returned
    SGCL_API Limb add_1_in(Limb* r, size_t rn, Limb x) noexcept;

    // r[0..rn) -= x, the borrow out returned
    SGCL_API Limb sub_1_in(Limb* r, size_t rn, Limb x) noexcept;

    // r[0..rn) += a[0..an) for an <= rn, the carry going on through r; the
    // carry out of the top returned
    SGCL_INLINE_HOT Limb add_in(Limb* r, size_t rn, const Limb* a, size_t an) noexcept {
        Limb carry = add_n(r, r, a, an);
        return add_1_in(r + an, rn - an, carry);
    }

    // r[0..rn) -= a[0..an) for an <= rn, the borrow going on through r;
    // the borrow out of the top returned
    SGCL_INLINE_HOT Limb sub_in(Limb* r, size_t rn, const Limb* a, size_t an) noexcept {
        Limb borrow = sub_n(r, r, a, an);
        return sub_1_in(r + an, rn - an, borrow);
    }

    // -1, 0, 1 as a[0..n) is below, equal to or above b[0..n), both of n
    // limbs and either with zeros at the top
    SGCL_API int compare_n(const Limb* a, const Limb* b, size_t n) noexcept;

    // r = a << s for 0 < s < 64, the bits shifted out of the top returned;
    // r may be a
    inline Limb shift_left(Limb* r, const Limb* a, size_t n, unsigned s) noexcept {
        Limb out = 0;
        for (size_t i = n; i-- > 0;) {
            Limb x = a[i];
            if (i + 1 == n) {
                out = x >> (64 - s);
            }
            r[i] = (x << s) | (i ? a[i - 1] >> (64 - s) : 0);
        }
        return out;
    }

    // r = a >> s for 0 < s < 64; r may be a
    inline void shift_right(Limb* r, const Limb* a, size_t n, unsigned s) noexcept {
        for (size_t i = 0; i < n; ++i) {
            r[i] = (a[i] >> s) | (i + 1 < n ? a[i + 1] << (64 - s) : 0);
        }
    }

    // q = a / d for a single limb d != 0, the remainder returned; q may
    // be a. The dividend is shifted by the divisor's normalization as it
    // is read, one limb at a time, so neither is copied.
    SGCL_API Limb div_1(Limb* q, const Limb* a, size_t n, const Divisor& dv) noexcept;

    // The remainder of a / d alone
    SGCL_API Limb mod_1(const Limb* a, size_t n, const Divisor& dv) noexcept;

    // How many zero bits are below the lowest one; n must be above zero
    // and the number nonzero
    inline size_t trailing_zeros(const Limb* a, size_t n) noexcept {
        size_t i = 0;
        while (i + 1 < n && !a[i]) {
            ++i;
        }
        return i * 64 + size_t(std::countr_zero(a[i]));
    }

    // Working memory that holds no pointer: on the stack while it is
    // small, from the ordinary heap past that. The collector never sees
    // it and has no reason to — limbs are numbers — and it dies with the
    // operation that wanted it, where a managed block would live on
    // until a sweep.
    class Scratch {
    public:
        SGCL_INLINE_HOT explicit Scratch(size_t n) noexcept
        : _p(n <= Inline ? _inline : (_heap = std::make_unique_for_overwrite<Limb[]>(n)).get()) {
        }

        Scratch(const Scratch&) = delete;
        Scratch& operator=(const Scratch&) = delete;

        SGCL_INLINE_HOT Limb* get() noexcept {
            return _p;
        }

    private:
        static constexpr size_t Inline = 64;
        Limb _inline[Inline];
        std::unique_ptr<Limb[]> _heap;
        Limb* _p;
    };
}
