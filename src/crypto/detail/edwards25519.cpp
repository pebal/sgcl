//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/edwards25519.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/edwards25519.h>
#include <sgcl/crypto/detail/field25519.h>
#include <sgcl/crypto/secure_zero.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

namespace sgcl::inline v1::crypto::detail {
    GeP1P1 ge_add(const GeP3& p, const GeCached& q) noexcept {
        Fe a = fe_mul(fe_sub(p.Y, p.X), q.YminusX);
        Fe b = fe_mul(fe_add(p.Y, p.X), q.YplusX);
        Fe c = fe_mul(p.T, q.T2d);
        Fe zz = fe_mul(p.Z, q.Z);
        Fe d = fe_add(zz, zz);
        return GeP1P1{fe_sub(b, a), fe_add(b, a), fe_add(d, c), fe_sub(d, c)};
    }

    GeP1P1 ge_sub(const GeP3& p, const GeCached& q) noexcept {
        Fe a = fe_mul(fe_sub(p.Y, p.X), q.YplusX);
        Fe b = fe_mul(fe_add(p.Y, p.X), q.YminusX);
        Fe c = fe_mul(p.T, q.T2d);
        Fe zz = fe_mul(p.Z, q.Z);
        Fe d = fe_add(zz, zz);
        return GeP1P1{fe_sub(b, a), fe_add(b, a), fe_sub(d, c), fe_add(d, c)};
    }

    bool ge_decode(GeP3& out, const unsigned char* s) noexcept {
        Fe y = fe_from_bytes(s);
        unsigned char again[32];
        fe_to_bytes(again, y);
        unsigned char top = s[31] & 0x7f;
        if (std::memcmp(again, s, 31) != 0 || again[31] != top) {
            return false;   // y >= p
        }
        uint64_t sign = s[31] >> 7;
        // x² = (y² - 1) / (d·y² + 1) = u / v
        Fe yy = fe_sq(y);
        Fe u = fe_sub(yy, fe_one());
        Fe v = fe_add(fe_mul(yy, ed_d), fe_one());
        // x = u·v³·(u·v⁷)^((p - 5)/8)
        Fe v3 = fe_mul(fe_sq(v), v);
        Fe v7 = fe_mul(fe_sq(v3), v);
        Fe x = fe_mul(fe_mul(u, v3), fe_pow22523(fe_mul(u, v7)));
        Fe vxx = fe_mul(v, fe_sq(x));
        if (!fe_equal(vxx, u)) {
            if (!fe_equal(vxx, fe_neg(u))) {
                return false;   // no square root: y is not on the curve
            }
            x = fe_mul(x, ed_sqrtm1);
        }
        if (fe_is_zero(x) && sign == 1) {
            return false;   // -0
        }
        if (fe_is_negative(x) != sign) {
            x = fe_neg(x);
        }
        out = GeP3{x, y, fe_one(), fe_mul(x, y)};
        return true;
    }

    GeBaseTables::GeBaseTables() noexcept {
        constexpr size_t count = 32 * 8 + 64;
        // the points in projective form and the prefix products, off
        // the stack (64 KB) and freed when the table is made
        std::unique_ptr<GeP3[]> points(new GeP3[count]);
        std::unique_ptr<Fe[]> prefix(new Fe[count]);
        GeP3 p = ge_base();
        size_t n = 0;
        for (int j = 0; j < 32; ++j) {
            GeCached pc = ge_to_cached(p);
            GeP3 q = p;
            for (int k = 0; k < 8; ++k) {
                points[n++] = q;
                q = ge_to_p3(ge_add(q, pc));
            }
            for (int i = 0; i < 8; ++i) {
                p = ge_to_p3(ge_double(p));
            }
        }
        GeP3 b = ge_base();
        GeCached b2 = ge_to_cached(ge_to_p3(ge_double(b)));
        GeP3 q = b;
        for (int i = 0; i < 64; ++i) {
            points[n++] = q;
            q = ge_to_p3(ge_add(q, b2));
        }
        // one inversion for all the Zs (Montgomery's trick): prefix
        // products forward, then the inverse walked back
        Fe acc = fe_one();
        for (size_t i = 0; i < count; ++i) {
            prefix[i] = acc;
            acc = fe_mul(acc, points[i].Z);
        }
        Fe inv = fe_invert(acc);
        for (size_t i = count; i-- > 0;) {
            Fe zi = fe_mul(inv, prefix[i]);
            inv = fe_mul(inv, points[i].Z);
            Fe x = fe_mul(points[i].X, zi);
            Fe y = fe_mul(points[i].Y, zi);
            GeNiels g{fe_add(y, x), fe_sub(y, x), fe_mul(fe_mul(x, y), ed_d2)};
            if (i < 32 * 8) {
                base[i / 8][i % 8] = g;
            } else {
                odd[i - 32 * 8] = g;
            }
        }
    }

    void ge_select(GeNiels& t, const GeNiels (&row)[8], int8_t b) noexcept {
        uint64_t negative = uint64_t(uint8_t(b) >> 7);
        // |b| with no branch: b - 2b where b is negative
        uint64_t babs = uint64_t(uint8_t(int(b) - ((0 - int(negative)) & int(b)) * 2));
        t = GeNiels{fe_one(), fe_one(), fe_zero()};
        for (int k = 0; k < 8; ++k) {
            uint64_t m = mask_equal(babs, uint64_t(k + 1));
            fe_cmov(t.yplusx, row[k].yplusx, m);
            fe_cmov(t.yminusx, row[k].yminusx, m);
            fe_cmov(t.xy2d, row[k].xy2d, m);
        }
        // -t: y + x and y - x exchanged, 2dxy negated
        uint64_t m = mask_of(negative);
        fe_cswap(t.yplusx, t.yminusx, m);
        fe_cmov(t.xy2d, fe_neg(t.xy2d), m);
    }

    GeP3 ge_scalarmult_base(const unsigned char* a) noexcept {
        assert((a[31] & 0x80) == 0 && "ge_scalarmult_base: a scalar of 2^255 or more");
        const GeBaseTables& tables = ge_tables();
        int8_t e[64];
        for (int i = 0; i < 32; ++i) {
            e[2 * i] = int8_t(a[i] & 15);
            e[2 * i + 1] = int8_t(a[i] >> 4);
        }
        int8_t carry = 0;
        for (int i = 0; i < 63; ++i) {
            e[i] = int8_t(e[i] + carry);
            carry = int8_t((e[i] + 8) >> 4);
            e[i] = int8_t(e[i] - carry * 16);
        }
        e[63] = int8_t(e[63] + carry);

        GeP3 h = ge_identity();
        GeNiels t;
        for (int i = 1; i < 64; i += 2) {
            ge_select(t, tables.base[i / 2], e[i]);
            h = ge_to_p3(ge_madd(h, t));
        }
        GeP2 s = ge_to_p2(ge_double(h));
        s = ge_to_p2(ge_double(s));
        s = ge_to_p2(ge_double(s));
        h = ge_to_p3(ge_double(s));
        for (int i = 0; i < 64; i += 2) {
            ge_select(t, tables.base[i / 2], e[i]);
            h = ge_to_p3(ge_madd(h, t));
        }
        secure_zero(e, sizeof e);
        secure_zero_object(t);
        return h;
    }

    void sc_signed_window(int8_t (&naf)[256], const unsigned char* s, int w) noexcept {
        assert((s[31] & 0xe0) == 0 && "sc_signed_window: a scalar of 2^253 or more");
        auto bit = [s](int i) -> int {
            return i < 256 ? (s[i >> 3] >> (i & 7)) & 1 : 0;
        };
        std::memset(naf, 0, sizeof naf);
        int carry = 0;
        int width = 1 << w;
        for (int pos = 0; pos < 256;) {
            if (bit(pos) == carry) {
                ++pos;
                continue;
            }
            int window = carry;
            for (int k = 0; k < w; ++k) {
                window += bit(pos + k) << k;
            }
            if (window & (width >> 1)) {
                naf[pos] = int8_t(window - width);
                carry = 1;
            } else {
                naf[pos] = int8_t(window);
                carry = 0;
            }
            pos += w;
        }
    }

    GeP2 ge_double_scalarmult_vartime(const unsigned char* a, const GeP3& A, const unsigned char* b) noexcept {
        const GeBaseTables& tables = ge_tables();
        int8_t na[256], nb[256];
        sc_signed_window(na, a, 5);
        sc_signed_window(nb, b, 8);

        GeCached ai[8];   // A, 3A, ..., 15A: each the one before plus 2A
        ai[0] = ge_to_cached(A);
        GeCached a2 = ge_to_cached(ge_to_p3(ge_double(A)));
        GeP3 prev = A;
        for (int i = 1; i < 8; ++i) {
            prev = ge_to_p3(ge_add(prev, a2));
            ai[i] = ge_to_cached(prev);
        }

        int i = 255;
        while (i >= 0 && na[i] == 0 && nb[i] == 0) {
            --i;
        }
        GeP2 r{fe_zero(), fe_one(), fe_one()};
        for (; i >= 0; --i) {
            GeP1P1 t = ge_double(r);
            if (na[i] > 0) {
                t = ge_add(ge_to_p3(t), ai[na[i] / 2]);
            } else if (na[i] < 0) {
                t = ge_sub(ge_to_p3(t), ai[(-na[i]) / 2]);
            }
            if (nb[i] > 0) {
                t = ge_madd(ge_to_p3(t), tables.odd[nb[i] / 2]);
            } else if (nb[i] < 0) {
                t = ge_msub(ge_to_p3(t), tables.odd[(-nb[i]) / 2]);
            }
            r = ge_to_p2(t);
        }
        return r;
    }

    void sc_reduce_once(uint64_t (&r)[5]) noexcept {
        uint64_t t[5];
        uint64_t borrow = 0;
        for (int i = 0; i < 5; ++i) {
            U128 d = U128(r[i]) - (i < 4 ? sc_l[i] : 0) - borrow;
            t[i] = uint64_t(d);
            borrow = uint64_t(d >> 64) & 1;
        }
        // no borrow: r was L or more, take r - L
        uint64_t keep = mask_of(borrow);
        for (int i = 0; i < 5; ++i) {
            r[i] = (r[i] & keep) | (t[i] & ~keep);
        }
    }

    void sc_reduce_limbs(uint64_t (&out)[4], const uint64_t (&x)[8]) noexcept {
        // q1 = x / 2^192, q3 = q1·mu / 2^320
        uint64_t prod[10] = {};
        for (int i = 0; i < 5; ++i) {
            uint64_t carry = 0;
            for (int j = 0; j < 5; ++j) {
                U128 t = U128(x[3 + i]) * sc_mu[j] + prod[i + j] + carry;
                prod[i + j] = uint64_t(t);
                carry = uint64_t(t >> 64);
            }
            prod[i + 5] = carry;
        }
        const uint64_t* q3 = prod + 5;
        // r2 = q3·L mod 2^320
        uint64_t r2[5] = {};
        for (int i = 0; i < 5; ++i) {
            uint64_t carry = 0;
            for (int j = 0; i + j < 5; ++j) {
                U128 t = U128(q3[i]) * (j < 4 ? sc_l[j] : 0) + r2[i + j] + carry;
                r2[i + j] = uint64_t(t);
                carry = uint64_t(t >> 64);
            }
        }
        // r = x mod 2^320 - r2 (mod 2^320): below 3L by the Handbook's
        // bound. For this L it is below 2L (the estimate q3 is at most one
        // short: its error is below frac(2^512 / L) ≈ 0.22 plus 2^-60), so
        // the second correction never subtracts; it stays, a few cycles,
        // so that the code is the Handbook's and not an argument about L
        uint64_t r[5];
        uint64_t borrow = 0;
        for (int i = 0; i < 5; ++i) {
            U128 d = U128(x[i]) - r2[i] - borrow;
            r[i] = uint64_t(d);
            borrow = uint64_t(d >> 64) & 1;
        }
        sc_reduce_once(r);
        sc_reduce_once(r);
        for (int i = 0; i < 4; ++i) {
            out[i] = r[i];
        }
        secure_zero(prod, sizeof prod);
        secure_zero(r2, sizeof r2);
        secure_zero(r, sizeof r);
    }

    void sc_reduce(unsigned char* out, const unsigned char* in) noexcept {
        uint64_t x[8];
        for (int i = 0; i < 8; ++i) {
            x[i] = load_le64(in + 8 * i);
        }
        uint64_t r[4];
        sc_reduce_limbs(r, x);
        for (int i = 0; i < 4; ++i) {
            store_le64(out + 8 * i, r[i]);
        }
        secure_zero(x, sizeof x);
        secure_zero(r, sizeof r);
    }

    void sc_muladd(unsigned char* out, const unsigned char* a, const unsigned char* b, const unsigned char* c) noexcept {
        uint64_t al[4], bl[4];
        for (int i = 0; i < 4; ++i) {
            al[i] = load_le64(a + 8 * i);
            bl[i] = load_le64(b + 8 * i);
        }
        uint64_t x[8] = {};
        for (int i = 0; i < 4; ++i) {
            x[i] = load_le64(c + 8 * i);
        }
        for (int i = 0; i < 4; ++i) {
            uint64_t carry = 0;
            for (int j = 0; j < 4; ++j) {
                U128 t = U128(al[i]) * bl[j] + x[i + j] + carry;
                x[i + j] = uint64_t(t);
                carry = uint64_t(t >> 64);
            }
            // propagate into the limbs above: at most to x[7]
            for (int k = i + 4; k < 8; ++k) {
                U128 t = U128(x[k]) + carry;
                x[k] = uint64_t(t);
                carry = uint64_t(t >> 64);
            }
        }
        uint64_t r[4];
        sc_reduce_limbs(r, x);
        for (int i = 0; i < 4; ++i) {
            store_le64(out + 8 * i, r[i]);
        }
        secure_zero(al, sizeof al);
        secure_zero(bl, sizeof bl);
        secure_zero(x, sizeof x);
        secure_zero(r, sizeof r);
    }

    bool sc_is_canonical(const unsigned char* s) noexcept {
        for (int i = 3; i >= 0; --i) {
            uint64_t w = load_le64(s + 8 * i);
            if (w != sc_l[i]) {
                return w < sc_l[i];
            }
        }
        return false;   // equal to L
    }
}

namespace sgcl::inline v1::crypto::detail {
    const GeBaseTables& ge_tables() noexcept {
        static const GeBaseTables tables;
        return tables;
    }
}
