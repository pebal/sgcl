//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/detail/nat.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/math/detail/limb.h>
#include <sgcl/math/detail/nat.h>

#include <cstddef>
#include <utility>

namespace sgcl::inline v1::math::detail {

    void sub_one(Limb* r, const Limb* a, size_t n) noexcept {
        Limb borrow = 1;
        for (size_t i = 0; i < n; ++i) {
            Limb d = a[i] - borrow;
            borrow = a[i] < borrow;
            r[i] = d;
        }
    }

    Limb mul_1(Limb* r, const Limb* a, size_t n, Limb m) noexcept {
        Limb carry = 0;
        size_t i = 0;
        for (; i + LimbStep <= n; i += LimbStep) {
            Limb lo[LimbStep];
            Limb hi[LimbStep];
            for (size_t k = 0; k < LimbStep; ++k) {
                hi[k] = mul_wide(a[i + k], m, lo[k]);
            }
            Limb c = 0;
            for (size_t k = 0; k < LimbStep; ++k) {
                r[i + k] = add_carry(lo[k], carry, c);
                carry = hi[k];
            }
            carry += c;
        }
        for (; i < n; ++i) {
            Limb lo;
            Limb hi = mul_wide(a[i], m, lo);
            lo += carry;
            carry = hi + (lo < carry);
            r[i] = lo;
        }
        return carry;
    }

    Limb mul_add_1(Limb* r, const Limb* a, size_t n, Limb m) noexcept {
        Limb carry = 0;
        size_t i = 0;
        for (; i + LimbStep <= n; i += LimbStep) {
            Limb lo[LimbStep];
            Limb hi[LimbStep];
            for (size_t k = 0; k < LimbStep; ++k) {
                hi[k] = mul_wide(a[i + k], m, lo[k]);
            }
            Limb ca = 0;
            Limb cb = 0;
            for (size_t k = 0; k < LimbStep; ++k) {
                Limb p = add_carry(lo[k], carry, ca);
                carry = hi[k];
                r[i + k] = add_carry(r[i + k], p, cb);
            }
            carry += ca + cb;
        }
        for (; i < n; ++i) {
            Wide p = Wide(a[i]) * m + r[i] + carry;
            r[i] = Limb(p);
            carry = Limb(p >> 64);
        }
        return carry;
    }

    Limb mul_sub_1(Limb* r, const Limb* a, size_t n, Limb m) noexcept {
        Limb borrow = 0;
        size_t i = 0;
        for (; i + LimbStep <= n; i += LimbStep) {
            Limb lo[LimbStep];
            Limb hi[LimbStep];
            for (size_t k = 0; k < LimbStep; ++k) {
                hi[k] = mul_wide(a[i + k], m, lo[k]);
            }
            Limb ca = 0;
            Limb cb = 0;
            for (size_t k = 0; k < LimbStep; ++k) {
                Limb p = add_carry(lo[k], borrow, ca);
                borrow = hi[k];
                r[i + k] = sub_borrow(r[i + k], p, cb);
            }
            borrow += ca + cb;
        }
        for (; i < n; ++i) {
            Limb lo;
            Limb hi = mul_wide(a[i], m, lo);
            lo += borrow;
            hi += lo < borrow;
            Limb d = r[i] - lo;
            hi += d > r[i];
            r[i] = d;
            borrow = hi;
        }
        return borrow;
    }

    void mul_basecase(Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn) noexcept {
        if (an < bn) {
            std::swap(a, b);
            std::swap(an, bn);
        }
        if (!bn) {
            sgcl::detail::fill_bytes(r, 0, an * sizeof(Limb));
            return;
        }
        r[an] = mul_1(r, a, an, b[0]);
        for (size_t j = 1; j < bn; ++j) {
            r[an + j] = mul_add_1(r + j, a, an, b[j]);
        }
    }

    void sqr_basecase(Limb* r, const Limb* a, size_t n) noexcept {
        if (!n) {
            return;
        }
        if (n == 1) {
            r[1] = mul_wide(a[0], a[0], r[0]);
            return;
        }
        // The products below the diagonal, a[i]·a[j] for i < j, row by row:
        // row i starts at limb 2i + 1 and carries out into limb n + i
        r[0] = 0;
        r[n] = mul_1(r + 1, a + 1, n - 1, a[0]);
        for (size_t i = 1; i + 1 < n; ++i) {
            r[n + i] = mul_add_1(r + 2 * i + 1, a + i + 1, n - i - 1, a[i]);
        }
        r[2 * n - 1] = 0;
        // Twice that (it is below a²/2, so nothing leaves the top), and the
        // squares of the diagonal
        Limb top = 0;
        Limb carry = 0;
        for (size_t i = 0; i < n; ++i) {
            Limb lo;
            Limb hi = mul_wide(a[i], a[i], lo);
            Limb x0 = r[2 * i];
            Limb x1 = r[2 * i + 1];
            Limb d0 = (x0 << 1) | top;
            Limb d1 = (x1 << 1) | (x0 >> 63);
            top = x1 >> 63;
            r[2 * i] = add_carry(d0, lo, carry);
            r[2 * i + 1] = add_carry(d1, hi, carry);
        }
    }



    Limb add_1_in(Limb* r, size_t rn, Limb x) noexcept {
        for (size_t i = 0; x && i < rn; ++i) {
            Limb s = r[i] + x;
            x = s < x;
            r[i] = s;
        }
        return x;
    }

    Limb sub_1_in(Limb* r, size_t rn, Limb x) noexcept {
        for (size_t i = 0; x && i < rn; ++i) {
            Limb d = r[i] - x;
            x = r[i] < x;
            r[i] = d;
        }
        return x;
    }

    int compare_n(const Limb* a, const Limb* b, size_t n) noexcept {
        for (size_t i = n; i-- > 0;) {
            if (a[i] != b[i]) {
                return a[i] < b[i] ? -1 : 1;
            }
        }
        return 0;
    }


    Limb div_1(Limb* q, const Limb* a, size_t n, const Divisor& dv) noexcept {
        if (!n) {
            return 0;
        }
        unsigned s = dv.shift;
        Limb r;
        if (!s) {
            r = 0;
            for (size_t i = n; i-- > 0;) {
                q[i] = dv.divide(r, a[i], r);
            }
            return r;
        }
        r = a[n - 1] >> (64 - s);
        for (size_t i = n; i-- > 0;) {
            Limb u0 = (a[i] << s) | (i ? a[i - 1] >> (64 - s) : 0);
            q[i] = dv.divide(r, u0, r);
        }
        return r >> s;
    }

    Limb mod_1(const Limb* a, size_t n, const Divisor& dv) noexcept {
        if (!n) {
            return 0;
        }
        unsigned s = dv.shift;
        Limb r = s ? a[n - 1] >> (64 - s) : 0;
        for (size_t i = n; i-- > 0;) {
            Limb u0 = s ? (a[i] << s) | (i ? a[i - 1] >> (64 - s) : 0) : a[i];
            dv.divide(r, u0, r);
        }
        return r >> s;
    }

}

namespace sgcl::inline v1::math::detail {
}
