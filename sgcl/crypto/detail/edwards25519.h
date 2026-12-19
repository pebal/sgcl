//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/field25519.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>

// The group of Ed25519 (RFC 8032 §5.1): the twisted Edwards curve
// -x² + y² = 1 + d·x²·y² over the field of field25519.h, d = -121665/121666,
// with the base point B of order L = 2^252 + 27742317777372353535851937790883648493,
// and the integers modulo L the scalars live in.
//
// Points are kept in the coordinates of Hisil, Wong, Carter and Dawson
// ("Twisted Edwards curves revisited", 2008), whose addition for a = -1 is
// complete on this curve (d is not a square): one formula for every pair
// of points, the neutral element and a point with itself included, so no
// case is ever told apart by a branch.
//
//   GeP2      (X : Y : Z), x = X/Z, y = Y/Z — what a doubling starts from
//   GeP3      (X : Y : Z : T), plus T = XY/Z — what an addition takes
//   GeP1P1    ((X : Z), (Y : T)), x = X/Z, y = Y/T — what a doubling or
//             an addition gives, before it is turned into one of the two
//             above (three or four multiplications)
//   GeCached  (Y + X, Y - X, Z, 2d·T) — a point prepared to be added
//   GeNiels   (y + x, y - x, 2d·x·y) — an affine point prepared to be
//             added, as the tables of multiples of B hold it
//
// What is secret. The scalar of a private key and the nonce of a
// signature are: ge_scalarmult_base and the scalar functions sc_reduce and
// sc_muladd take the same time and touch the same memory whatever they
// are, the table of multiples of B read whole with masks. A public key, a
// signature and a message are not: ge_decode (the decompression of a
// point from its bytes), ge_double_scalarmult_vartime (the verification's
// [k]A + [S]B, its windows chosen by the public scalars) and
// sc_is_canonical take branches on their data, as every implementation's
// verification does.
namespace sgcl::inline v1::crypto::detail {
    // d, 2d, sqrt(-1) and the base point, as field elements; the limbs
    // are the values' own, computed from their definitions
    inline constexpr Fe ed_d = {{0x34dca135978a3, 0x1a8283b156ebd, 0x5e7a26001c029, 0x739c663a03cbb, 0x52036cee2b6ff}};
    inline constexpr Fe ed_d2 = {{0x69b9426b2f159, 0x35050762add7a, 0x3cf44c0038052, 0x6738cc7407977, 0x2406d9dc56dff}};
    inline constexpr Fe ed_sqrtm1 = {{0x61b274a0ea0b0, 0x0d5a5fc8f189d, 0x7ef5e9cbd0c60, 0x78595a6804c9e, 0x2b8324804fc1d}};
    inline constexpr Fe ed_base_x = {{0x62d608f25d51a, 0x412a4b4f6592a, 0x75b7171a4b31d, 0x1ff60527118fe, 0x216936d3cd6e5}};
    inline constexpr Fe ed_base_y = {{0x6666666666658, 0x4cccccccccccc, 0x1999999999999, 0x3333333333333, 0x6666666666666}};

    struct GeP2 {
        Fe X, Y, Z;
    };

    struct GeP3 {
        Fe X, Y, Z, T;
    };

    struct GeP1P1 {
        Fe X, Y, Z, T;
    };

    struct GeCached {
        Fe YplusX, YminusX, Z, T2d;
    };

    struct GeNiels {
        Fe yplusx, yminusx, xy2d;
    };

    SGCL_INLINE_HOT GeP3 ge_identity() noexcept {
        return GeP3{fe_zero(), fe_one(), fe_one(), fe_zero()};
    }

    SGCL_INLINE_HOT GeP3 ge_base() noexcept {
        return GeP3{ed_base_x, ed_base_y, fe_one(), fe_mul(ed_base_x, ed_base_y)};
    }

    SGCL_INLINE_HOT GeP2 ge_to_p2(const GeP1P1& p) noexcept {
        return GeP2{fe_mul(p.X, p.T), fe_mul(p.Y, p.Z), fe_mul(p.Z, p.T)};
    }

    SGCL_INLINE_HOT GeP3 ge_to_p3(const GeP1P1& p) noexcept {
        return GeP3{fe_mul(p.X, p.T), fe_mul(p.Y, p.Z), fe_mul(p.Z, p.T), fe_mul(p.X, p.Y)};
    }

    SGCL_INLINE_HOT GeP2 ge_to_p2(const GeP3& p) noexcept {
        return GeP2{p.X, p.Y, p.Z};
    }

    SGCL_INLINE_HOT GeCached ge_to_cached(const GeP3& p) noexcept {
        return GeCached{fe_add(p.Y, p.X), fe_sub(p.Y, p.X), p.Z, fe_mul(p.T, ed_d2)};
    }

    // 2P (dbl-2008-hwcd with a = -1)
    inline GeP1P1 ge_double(const GeP2& p) noexcept {
        Fe xx = fe_sq(p.X);
        Fe yy = fe_sq(p.Y);
        Fe zz2 = fe_add(fe_sq(p.Z), fe_sq(p.Z));
        Fe xy2 = fe_sq(fe_add(p.X, p.Y));
        GeP1P1 r;
        r.Y = fe_add(yy, xx);
        r.Z = fe_sub(yy, xx);
        r.X = fe_sub(xy2, r.Y);
        r.T = fe_sub(zz2, r.Z);
        return r;
    }

    SGCL_INLINE_HOT GeP1P1 ge_double(const GeP3& p) noexcept {
        return ge_double(ge_to_p2(p));
    }

    // P + Q (add-2008-hwcd-3 with k = 2d)
    SGCL_API GeP1P1 ge_add(const GeP3& p, const GeCached& q) noexcept;

    // P - Q: Q's negation (-x, y) swaps Y + X and Y - X and negates T
    SGCL_API GeP1P1 ge_sub(const GeP3& p, const GeCached& q) noexcept;

    // P + Q for an affine Q (Z = 1)
    SGCL_INLINE_HOT GeP1P1 ge_madd(const GeP3& p, const GeNiels& q) noexcept {
        Fe a = fe_mul(fe_sub(p.Y, p.X), q.yminusx);
        Fe b = fe_mul(fe_add(p.Y, p.X), q.yplusx);
        Fe c = fe_mul(p.T, q.xy2d);
        Fe d = fe_add(p.Z, p.Z);
        return GeP1P1{fe_sub(b, a), fe_add(b, a), fe_add(d, c), fe_sub(d, c)};
    }

    SGCL_INLINE_HOT GeP1P1 ge_msub(const GeP3& p, const GeNiels& q) noexcept {
        Fe a = fe_mul(fe_sub(p.Y, p.X), q.yplusx);
        Fe b = fe_mul(fe_add(p.Y, p.X), q.yminusx);
        Fe c = fe_mul(p.T, q.xy2d);
        Fe d = fe_add(p.Z, p.Z);
        return GeP1P1{fe_sub(b, a), fe_add(b, a), fe_sub(d, c), fe_add(d, c)};
    }

    SGCL_INLINE_HOT GeP3 ge_neg(const GeP3& p) noexcept {
        return GeP3{fe_neg(p.X), p.Y, p.Z, fe_neg(p.T)};
    }

    // The 32 bytes of RFC 8032 §5.1.2: y little-endian, the low bit of x
    // in bit 255. One inversion, constant time
    SGCL_INLINE_HOT void ge_encode(unsigned char* s, const GeP2& p) noexcept {
        Fe zi = fe_invert(p.Z);
        Fe x = fe_mul(p.X, zi);
        Fe y = fe_mul(p.Y, zi);
        fe_to_bytes(s, y);
        s[31] ^= static_cast<unsigned char>(fe_is_negative(x) << 7);
    }

    SGCL_INLINE_HOT void ge_encode(unsigned char* s, const GeP3& p) noexcept {
        ge_encode(s, ge_to_p2(p));
    }

    // The point of 32 bytes, RFC 8032 §5.1.3 strictly: y must be below p
    // (a non-canonical y is refused, where Go's edwards25519 takes it
    // reduced), x = 0 with the sign bit set is refused, and so is a y with
    // no x on the curve. Variable time: the bytes are a public key or a
    // signature's R, public by definition.
    SGCL_API bool ge_decode(GeP3& out, const unsigned char* s) noexcept;

    // --- the tables of multiples of B --------------------------------------

    // base[j][k] = (k + 1)·16^(2j)·B for the windows of the constant-time
    // multiplication, odd[i] = (2i + 1)·B for the verification's: 320
    // affine points, 38 KB, made once on first use (a static of a
    // function, which C++ makes once across threads) with one inversion
    // for all of them. Public data: B's multiples.
    struct GeBaseTables {
        GeNiels base[32][8];
        GeNiels odd[64];

        // noexcept: the one allocation of 64 KB, made once in a process,
        // failing ends the program (as the functions that need the table
        // cannot report it)
        SGCL_API GeBaseTables() noexcept;
    };

    SGCL_API const GeBaseTables& ge_tables() noexcept;

    // t = b·16^(2j)·B for a digit b in -8..8, read from the whole row with
    // masks: every entry is touched, whichever the digit
    SGCL_API void ge_select(GeNiels& t, const GeNiels (&row)[8], int8_t b) noexcept;

    // a·B for a secret scalar a of 32 bytes below 2^255, in constant time:
    // a written in 64 signed digits of 4 bits (-8..7, the top one up to
    // 8), a = Σ e_i·16^i; the odd digits summed first from the rows, the sum
    // times 16, then the even ones added.
    SGCL_API GeP3 ge_scalarmult_base(const unsigned char* a) noexcept;

    // --- variable time: verification only ----------------------------------

    // A scalar below 2^253 in signed digits of width w: every nonzero
    // digit odd, |digit| < 2^(w-1), at least w - 1 zeros after each. The
    // scalar is public (a signature's S, the hash k), so the digits and
    // the positions are found by branches
    SGCL_API void sc_signed_window(int8_t (&naf)[256], const unsigned char* s, int w) noexcept;

    // a·A + b·B for public a and b below 2^253 (Straus: one run of
    // doublings, both scalars' windows added along it), A's odd multiples
    // up to 15A made here, B's up to 127B from the table. Variable time:
    // for the verification of a signature, where every input is public
    SGCL_API GeP2 ge_double_scalarmult_vartime(const unsigned char* a, const GeP3& A, const unsigned char* b) noexcept;

    // --- scalars modulo L -------------------------------------------------

    // L and floor(2^512 / L) in 64-bit limbs, little-endian, for Barrett's
    // reduction (Handbook of Applied Cryptography, 14.42, with b = 2^64
    // and k = 4)
    inline constexpr uint64_t sc_l[4] = {0x5812631a5cf5d3edull, 0x14def9dea2f79cd6ull, 0, 0x1000000000000000ull};
    inline constexpr uint64_t sc_mu[5] = {0xed9ce5a30a2c131bull, 0x2106215d086329a7ull, 0xffffffffffffffebull,
                                          0xffffffffffffffffull, 0x000000000000000full};

    // r = r - L where r >= L, in constant time (r has five limbs)
    SGCL_API void sc_reduce_once(uint64_t (&r)[5]) noexcept;

    // x mod L for x of eight 64-bit limbs (below 2^512), in constant time
    SGCL_API void sc_reduce_limbs(uint64_t (&out)[4], const uint64_t (&x)[8]) noexcept;

    // 64 bytes little-endian (a SHA-512 digest) reduced mod L to 32 bytes
    SGCL_API void sc_reduce(unsigned char* out, const unsigned char* in) noexcept;

    // (a·b + c) mod L for scalars of 32 bytes (a and b below 2^256, c below
    // 2^255 and a·b + c below 2^512), in constant time: a signature's S
    SGCL_API void sc_muladd(unsigned char* out, const unsigned char* a, const unsigned char* b, const unsigned char* c) noexcept;

    // Whether 32 bytes little-endian are below L: a signature's S (RFC
    // 8032 §5.1.7 requires 0 <= S < L). S is public; variable time
    SGCL_API bool sc_is_canonical(const unsigned char* s) noexcept;
}
