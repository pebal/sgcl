//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Ed448 and X448 (sgcl/crypto/ed448.h, x448.h), written from RFC 8032 §5.2
// and RFC 7748 §5: the field (detail/field448.h), Ed448's points and
// scalars, the ladder.
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/x448.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/der25519.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha3.h>
#include <src/crypto/detail/field448.h>

#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace sgcl::inline v1::crypto::detail::f448 {
    Fe pow_p34(const Fe& a) noexcept {
        // e_k = a^(2^k - 1)
        const Fe e1 = a;
        const Fe e2 = mul(sq(e1), e1);
        const Fe e3 = mul(sq(e2), e1);
        const Fe e6 = mul(sq_n(e3, 3), e3);
        const Fe e12 = mul(sq_n(e6, 6), e6);
        const Fe e24 = mul(sq_n(e12, 12), e12);
        const Fe e48 = mul(sq_n(e24, 24), e24);
        const Fe e96 = mul(sq_n(e48, 48), e48);
        const Fe e192 = mul(sq_n(e96, 96), e96);
        const Fe e216 = mul(sq_n(e192, 24), e24);
        const Fe e222 = mul(sq_n(e216, 6), e6);
        const Fe e223 = mul(sq(e222), e1);
        // (2^223 - 1)·2^223 + (2^222 - 1) = 2^446 - 2^222 - 1
        return mul(sq_n(e223, 223), e222);
    }
}

namespace sgcl::inline v1::crypto::detail::c448 {
    using namespace f448;

    // A point in projective coordinates (X : Y : Z), x = X/Z, y = Y/Z
    struct Point {
        Fe x, y, z;
    };

    struct Affine {
        Fe x, y;
    };

    // j·16^(2k)·B for k = 0..55, j = 1..8, at [8k + j - 1]
    const Affine base_table[56 * 8] = {
#include <src/crypto/detail/ed448_table.inc>
    };

    // (2j + 1)·B for j = 0..7: the verification's wNAF digits of S
    const Affine base_odd[8] = {
#include <src/crypto/detail/ed448_odd.inc>
    };

    constexpr uint64_t d_abs = 39081;   // d = -39081

    Point identity() noexcept {
        return Point{zero(), one(), one()};
    }

    // d·a = -(39081·a)
    Fe times_d(const Fe& a) noexcept {
        return neg(mul_small(a, d_abs));
    }

    // RFC 8032 §5.2.4, the addition (complete: any two points, equal ones too)
    Point add(const Point& p, const Point& q) noexcept {
        const Fe a = mul(p.z, q.z);
        const Fe b = sq(a);
        const Fe c = mul(p.x, q.x);
        const Fe d = mul(p.y, q.y);
        const Fe e = times_d(mul(c, d));
        const Fe f = sub(b, e);
        const Fe g = add(b, e);
        const Fe h = mul(add(p.x, p.y), add(q.x, q.y));
        return Point{mul(mul(a, f), sub(sub(h, c), d)), mul(mul(a, g), sub(d, c)), mul(f, g)};
    }

    // The same with q affine (Z2 = 1): A = Z1
    Point add(const Point& p, const Affine& q) noexcept {
        const Fe b = sq(p.z);
        const Fe c = mul(p.x, q.x);
        const Fe d = mul(p.y, q.y);
        const Fe e = times_d(mul(c, d));
        const Fe f = sub(b, e);
        const Fe g = add(b, e);
        const Fe h = mul(add(p.x, p.y), add(q.x, q.y));
        return Point{mul(mul(p.z, f), sub(sub(h, c), d)), mul(mul(p.z, g), sub(d, c)), mul(f, g)};
    }

    // §5.2.4, the doubling
    Point dbl(const Point& p) noexcept {
        const Fe b = sq(add(p.x, p.y));
        const Fe c = sq(p.x);
        const Fe d = sq(p.y);
        const Fe e = add(c, d);
        const Fe h = sq(p.z);
        const Fe j = sub(e, add(h, h));
        return Point{mul(sub(b, e), j), mul(e, sub(c, d)), mul(e, j)};
    }

    Point negate(const Point& p) noexcept {
        return Point{neg(p.x), p.y, p.z};
    }

    // §5.2.2: y in 56 bytes little-endian, the low bit of x in the top bit
    // of the 57th
    void encode(unsigned char* out, const Point& p) noexcept {
        const Fe zi = invert(p.z);
        const Fe x = mul(p.x, zi), y = mul(p.y, zi);
        to_bytes(out, y);
        out[56] = (unsigned char)(low_bit(x) << 7);
    }

    // §5.2.3; false when the bytes are not a point's canonical encoding
    bool decode(Point& p, const unsigned char* in) noexcept {
        const unsigned x0 = in[56] >> 7;
        if ((in[56] & 0x7f) != 0 || !canonical(in)) {
            return false;
        }
        const Fe y = from_bytes(in);
        const Fe y2 = sq(y);
        const Fe u = sub(y2, one());
        const Fe v = sub(times_d(y2), one());
        // x = u^3 v (u^5 v^3)^((p - 3)/4)
        const Fe u2 = sq(u), v2 = sq(v);
        const Fe u3v = mul(mul(u2, u), v);
        const Fe u5v3 = mul(mul(u3v, u2), v2);
        Fe x = mul(u3v, pow_p34(u5v3));
        if (!equal(mul(v, sq(x)), u)) {
            return false;
        }
        if (is_zero(x) && x0 == 1) {
            return false;
        }
        if (low_bit(x) != x0) {
            x = neg(x);
        }
        p = Point{x, y, one()};
        return true;
    }

    // Whether [4]p is the identity (X = 0, Y = Z)
    bool small_or_zero_after_cofactor(Point p) noexcept {
        p = dbl(dbl(p));
        return is_zero(p.x) && equal(p.y, p.z);
    }

    // --- scalars mod L ---
    constexpr uint64_t ell[7] = {0x2378c292ab5844f3, 0x216cc2728dc58f55, 0xc44edb49aed63690, 0xffffffff7cca23e9,
                                 0xffffffffffffffff, 0xffffffffffffffff, 0x3fffffffffffffff};
    // 2^446 - L, 224 bits
    constexpr uint64_t ell_c[4] = {0xdc873d6d54a7bb0d, 0xde933d8d723a70aa, 0x3bb124b65129c96f, 0x000000008335dc16};

    // x (15 words, below 2^960) mod L into r (7 words): x = hi·2^446 + lo
    // folded as lo + hi·(2^446 - L) four times (a fixed count: below 2^446 +
    // 2^224 after the fourth), then L subtracted once by the borrow's mask
    void reduce15(uint64_t* x, uint64_t* r) noexcept {
        for (int round = 0; round < 4; ++round) {
            uint64_t hi[9];
            for (int i = 0; i < 9; ++i) {
                hi[i] = x[6 + i] >> 62 | (7 + i < 15 ? x[7 + i] << 2 : 0);
            }
            x[6] &= (uint64_t(1) << 62) - 1;
            for (int i = 7; i < 15; ++i) {
                x[i] = 0;
            }
            uint64_t t[15] = {};
            for (int i = 0; i < 9; ++i) {
                U128 carry = 0;
                for (int j = 0; j < 4; ++j) {
                    carry += U128(hi[i]) * ell_c[j] + t[i + j];
                    t[i + j] = uint64_t(carry);
                    carry >>= 64;
                }
                t[i + 4] = uint64_t(carry);
            }
            U128 carry = 0;
            for (int i = 0; i < 15; ++i) {
                carry += U128(x[i]) + t[i];
                x[i] = uint64_t(carry);
                carry >>= 64;
            }
            secure_zero(hi, sizeof hi);
            secure_zero(t, sizeof t);
        }
        uint64_t s[7];
        uint64_t borrow = 0;
        for (int i = 0; i < 7; ++i) {
            const U128 d = U128(x[i]) - ell[i] - borrow;
            s[i] = uint64_t(d);
            borrow = uint64_t(d >> 64) & 1;
        }
        const uint64_t keep = value_barrier(uint64_t(0) - borrow);   // x < L: keep x (a mask the compiler may not branch on)
        for (int i = 0; i < 7; ++i) {
            r[i] = (x[i] & keep) | (s[i] & ~keep);
        }
        secure_zero(s, sizeof s);
    }

    void load_words(uint64_t* w, size_t words, const unsigned char* b, size_t n) noexcept {
        for (size_t i = 0; i < words; ++i) {
            w[i] = 0;
        }
        for (size_t i = 0; i < n; ++i) {
            w[i / 8] |= uint64_t(b[i]) << (8 * (i % 8));
        }
    }

    void store57(unsigned char* b, const uint64_t* w) noexcept {
        for (size_t i = 0; i < 57; ++i) {
            b[i] = i < 56 ? (unsigned char)(w[i / 8] >> (8 * (i % 8))) : 0;
        }
    }

    // n bytes (n <= 120) little-endian mod L, 57 bytes out
    void sc_reduce(unsigned char* out, const unsigned char* in, size_t n) noexcept {
        uint64_t x[15], r[7];
        load_words(x, 15, in, n);
        reduce15(x, r);
        store57(out, r);
        secure_zero(x, sizeof x);
        secure_zero(r, sizeof r);
    }

    // (a·b + c) mod L, each 57 bytes little-endian
    void sc_muladd(unsigned char* out, const unsigned char* a, const unsigned char* b, const unsigned char* c) noexcept {
        uint64_t aw[8], bw[8], x[15] = {}, r[7];
        load_words(aw, 8, a, 57);
        load_words(bw, 8, b, 57);
        for (int i = 0; i < 8; ++i) {
            U128 carry = 0;
            for (int j = 0; j < 8 && i + j < 15; ++j) {
                carry += U128(aw[i]) * bw[j] + x[i + j];
                x[i + j] = uint64_t(carry);
                carry >>= 64;
            }
            if (i + 8 < 15) {
                x[i + 8] = uint64_t(carry);
            }
        }
        uint64_t cw[8];
        load_words(cw, 8, c, 57);
        U128 carry = 0;
        for (int i = 0; i < 15; ++i) {
            carry += U128(x[i]) + (i < 8 ? cw[i] : 0);
            x[i] = uint64_t(carry);
            carry >>= 64;
        }
        reduce15(x, r);
        store57(out, r);
        secure_zero(aw, sizeof aw);
        secure_zero(bw, sizeof bw);
        secure_zero(cw, sizeof cw);
        secure_zero(x, sizeof x);
        secure_zero(r, sizeof r);
    }

    // Whether 57 bytes little-endian hold a value below L (public data)
    bool sc_canonical(const unsigned char* s) noexcept {
        uint64_t w[8];
        load_words(w, 8, s, 57);
        if (w[7] != 0) {
            return false;
        }
        for (int i = 6; i >= 0; --i) {
            if (w[i] != ell[i]) {
                return w[i] < ell[i];
            }
        }
        return false;
    }

    // A scalar below 2^446 as 112 signed base-16 digits in [-8, 8)
    void recode(int8_t* e, const unsigned char* s) noexcept {
        for (int i = 0; i < 56; ++i) {
            e[2 * i] = int8_t(s[i] & 15);
            e[2 * i + 1] = int8_t(s[i] >> 4);
        }
        int carry = 0;
        for (int i = 0; i < 111; ++i) {
            e[i] = int8_t(e[i] + carry);
            carry = (e[i] + 8) >> 4;
            e[i] = int8_t(e[i] - (carry << 4));
        }
        e[111] = int8_t(e[111] + carry);
    }

    // 1 when a == b, by arithmetic
    uint64_t eq_mask(uint64_t a, uint64_t b) noexcept {
        return ((a ^ b) - 1) >> 63;
    }

    // |e|·T for a row T of 1..8 multiples, the sign by a conditional
    // negation; every entry read, chosen by masks
    Affine select_affine(const Affine* row, int8_t e) noexcept {
        const uint64_t negative = value_barrier(uint64_t(uint8_t(e)) >> 7);
        const uint64_t mag = uint64_t((e ^ -int(negative)) + int(negative)) & 15;
        Affine t{zero(), one()};
        for (uint64_t j = 1; j <= 8; ++j) {
            const uint64_t m = value_barrier(eq_mask(mag, j));
            cmov(t.x, row[j - 1].x, m);
            cmov(t.y, row[j - 1].y, m);
        }
        const Fe minus = neg(t.x);   // computed for every digit, kept by the mask
        cmov(t.x, minus, negative);
        return t;
    }

    // s·B for s below L (57 bytes), constant time: the odd digits' entries,
    // times 16, then the even digits' entries
    Point base_mul(const unsigned char* s) noexcept {
        int8_t e[112];
        recode(e, s);
        Point p = identity();
        for (int k = 0; k < 56; ++k) {
            p = add(p, select_affine(base_table + 8 * k, e[2 * k + 1]));
        }
        p = dbl(dbl(dbl(dbl(p))));
        for (int k = 0; k < 56; ++k) {
            p = add(p, select_affine(base_table + 8 * k, e[2 * k]));
        }
        secure_zero(e, sizeof e);
        return p;
    }

    // The width-5 NAF of a scalar below 2^446 (57 bytes): digits odd in
    // [-15, 15] or zero, no two non-zero within five places; its length.
    // For public scalars only (variable time)
    int wnaf5(int8_t* out, const unsigned char* s) noexcept {
        uint64_t x[8];
        load_words(x, 8, s, 57);
        int n = 0;
        for (int i = 0; i < 450; ++i) {
            out[i] = 0;
        }
        for (int i = 0; i < 450; ++i) {
            bool zero = true;
            for (int w = 0; w < 8; ++w) {
                zero = zero && x[w] == 0;
            }
            if (zero) {
                break;
            }
            if (x[0] & 1) {
                int digit = int(x[0] & 31);
                if (digit >= 16) {
                    digit -= 32;
                }
                out[i] = int8_t(digit);
                // x -= digit
                if (digit > 0) {
                    uint64_t borrow = uint64_t(digit);
                    for (int w = 0; w < 8 && borrow; ++w) {
                        const uint64_t before = x[w];
                        x[w] -= borrow;
                        borrow = before < borrow ? 1 : 0;
                    }
                } else {
                    uint64_t carry = uint64_t(-digit);
                    for (int w = 0; w < 8 && carry; ++w) {
                        x[w] += carry;
                        carry = x[w] < carry ? 1 : 0;
                    }
                }
            }
            for (int w = 0; w < 7; ++w) {
                x[w] = x[w] >> 1 | x[w + 1] << 63;
            }
            x[7] >>= 1;
            n = i + 1;
        }
        return n;
    }

    Affine negate(const Affine& a) noexcept {
        return Affine{neg(a.x), a.y};
    }

    // [s]B - [k]A for public s and k (the verification's), variable time:
    // one chain of doublings, the width-5 NAF digits of s adding B's odd
    // multiples (affine, a table) and those of k subtracting A's (Straus)
    Point double_scalar(const unsigned char* s, const Point& a, const unsigned char* k) noexcept {
        int8_t ns[450], nk[450];
        const int ls = wnaf5(ns, s), lk = wnaf5(nk, k);
        Point odd_a[8];
        odd_a[0] = a;
        const Point a2 = dbl(a);
        for (int j = 1; j < 8; ++j) {
            odd_a[j] = add(odd_a[j - 1], a2);
        }
        Point r = identity();
        for (int i = (ls > lk ? ls : lk) - 1; i >= 0; --i) {
            r = dbl(r);
            if (ns[i] > 0) {
                r = add(r, base_odd[(ns[i] - 1) / 2]);
            } else if (ns[i] < 0) {
                r = add(r, negate(base_odd[(-ns[i] - 1) / 2]));
            }
            if (nk[i] > 0) {
                r = add(r, negate(odd_a[(nk[i] - 1) / 2]));
            } else if (nk[i] < 0) {
                r = add(r, odd_a[(-nk[i] - 1) / 2]);
            }
        }
        return r;
    }

    // dom4(F, C) || the parts, into SHAKE256, 114 bytes out
    void hash_dom4(unsigned char* out, bool prehashed, span<const byte> context,
                   span<const byte> a, span<const byte> b, span<const byte> c) noexcept {
        shake256 h;
        unsigned char dom[10] = {'S', 'i', 'g', 'E', 'd', '4', '4', '8', (unsigned char)(prehashed ? 1 : 0), (unsigned char)context.size()};
        h.update(span<const byte>(reinterpret_cast<const byte*>(dom), 10));
        h.update(context);
        h.update(a);
        h.update(b);
        h.update(c);
        h.read_to(span<byte>(reinterpret_cast<byte*>(out), 114));
        // the rate holds the output's first 136 bytes: the nonce's hash
        // in a signature's first call (DESIGN 1484)
        secure_zero(&h, sizeof h);
    }

    span<const byte> view(const unsigned char* p, size_t n) noexcept {
        return span<const byte>(reinterpret_cast<const byte*>(p), n);
    }

    // RFC 8032 §5.2.7, the message already M or PH(M)
    bool verify(const unsigned char* key, span<const byte> message, span<const byte> signature,
                span<const byte> context, bool prehashed) noexcept {
        if (signature.size() != 114 || context.size() > 255) {
            return false;
        }
        const unsigned char* sig = reinterpret_cast<const unsigned char*>(signature.data());
        Point a, r;
        if (!decode(a, key) || !decode(r, sig) || !sc_canonical(sig + 57)) {
            return false;
        }
        unsigned char h[114], k[57];
        hash_dom4(h, prehashed, context, view(sig, 57), view(key, 57), message);
        sc_reduce(k, h, 114);
        // [S]B - [k]A - R, then times the cofactor
        Point p = add(double_scalar(sig + 57, a, k), negate(r));
        return small_or_zero_after_cofactor(p);
    }

    // RFC 7748 §5's ladder, out = X448(k, u)
    void ladder(unsigned char* out, const unsigned char* scalar, const unsigned char* point) noexcept {
        unsigned char k[56];
        std::memcpy(k, scalar, 56);
        k[0] &= 252;
        k[55] |= 128;
        const Fe x1 = from_bytes(point);
        Fe x2 = one(), z2 = zero(), x3 = x1, z3 = one();
        uint64_t swap = 0;
        for (int t = 447; t >= 0; --t) {
            const uint64_t bit = value_barrier(uint64_t((k[t / 8] >> (t % 8)) & 1));
            swap ^= bit;
            cswap(x2, x3, swap);
            cswap(z2, z3, swap);
            swap = bit;
            const Fe a = add(x2, z2), aa = sq(a);
            const Fe b = sub(x2, z2), bb = sq(b);
            const Fe e = sub(aa, bb);
            const Fe c = add(x3, z3), d = sub(x3, z3);
            const Fe da = mul(d, a), cb = mul(c, b);
            x3 = sq(add(da, cb));
            z3 = mul(x1, sq(sub(da, cb)));
            x2 = mul(aa, bb);
            z2 = mul(e, add(aa, mul_small(e, 39081)));
        }
        cswap(x2, x3, swap);
        cswap(z2, z3, swap);
        to_bytes(out, mul(x2, invert(z2)));
        secure_zero(k, sizeof k);
        wipe(x2);
        wipe(z2);
        wipe(x3);
        wipe(z3);
    }

    // The X448 public key of a private key: [k]B on Ed448's curve, u = (Y/X)^2
    // (the map that takes Ed448's B to u = 5), k clamped and reduced mod L
    void x448_base(unsigned char* out, const unsigned char* scalar) noexcept {
        unsigned char k[56], s[57];
        std::memcpy(k, scalar, 56);
        k[0] &= 252;
        k[55] |= 128;
        sc_reduce(s, k, 56);
        Point p = base_mul(s);
        const Fe t = mul(p.y, invert(p.x));
        to_bytes(out, sq(t));
        secure_zero(k, sizeof k);
        secure_zero(s, sizeof s);
        secure_zero(&p, sizeof p);
    }
}

namespace sgcl::inline v1::crypto::ed448 {
    namespace c448 = crypto::detail::c448;

    expected<public_key, error> public_key::from_bytes(span<const byte> bytes) noexcept {
        if (bytes.size() != public_key_size) {
            return unexpected<error>(error(errc::invalid_key, string("an Ed448 public key is 57 bytes")));
        }
        c448::Point p;
        if (!c448::decode(p, reinterpret_cast<const unsigned char*>(bytes.data()))) {
            return unexpected<error>(error(errc::invalid_key, string("not the encoding of a point of Ed448")));
        }
        public_key k;
        std::memcpy(k._bytes.data(), bytes.data(), 57);
        return k;
    }

    expected<public_key, error> public_key::from_pkix_der(span<const byte> der) noexcept {
        unsigned char key[57];
        auto r = crypto::detail::der_read_pkix_sized(der, crypto::detail::oid_ed448, key, 57);
        if (!r) {
            return unexpected<error>(r.error());
        }
        return from_bytes(c448::view(key, 57));
    }

    vector<byte> public_key::to_pkix_der() const noexcept {
        return crypto::detail::der_pkix_sized(crypto::detail::oid_ed448, reinterpret_cast<const unsigned char*>(_bytes.data()), 57);
    }

    bool public_key::verify(span<const byte> message, span<const byte> signature, span<const byte> context) const noexcept {
        return c448::verify(reinterpret_cast<const unsigned char*>(_bytes.data()), message, signature, context, false);
    }

    bool public_key::verify_prehashed(span<const byte> message, span<const byte> signature, span<const byte> context) const noexcept {
        unsigned char ph[64];
        shake256 h;
        h.update(message);
        h.read_to(span<byte>(reinterpret_cast<byte*>(ph), 64));
        return c448::verify(reinterpret_cast<const unsigned char*>(_bytes.data()), c448::view(ph, 64), signature, context, true);
    }

    bool operator==(const public_key& a, const public_key& b) noexcept {
        return std::memcmp(a._bytes.data(), b._bytes.data(), 57) == 0;
    }

    namespace {
        // SHAKE256(seed, 114), the scalar and the prefix, in a frame of its
        // own below _derive's: the squeeze keeps lanes of the output in the
        // frame it is inlined into, which _derive's clearing of the stack
        // under it reaches here (DESIGN 1484)
        SGCL_NOINLINE void expand_seed(unsigned char* h, span<const byte> seed) noexcept {
            shake256 s;
            s.update(seed);
            s.read_to(span<byte>(reinterpret_cast<byte*>(h), 114));
            crypto::detail::secure_zero(&s, sizeof s);   // the scalar and the prefix in its rate
        }
    }

    void private_key::_derive() noexcept {
        unsigned char h[114];
        expand_seed(h, _seed.as_span());
        h[0] &= 252;
        h[55] |= 128;
        h[56] = 0;
        std::memcpy(_scalar.data(), h, 57);
        std::memcpy(_prefix.data(), h + 57, 57);
        unsigned char reduced[57];
        c448::sc_reduce(reduced, h, 57);
        // the projective point of the scalar tells of its digits: zeroed
        // with the scalar (DESIGN 1484)
        c448::Point a = c448::base_mul(reduced);
        c448::encode(reinterpret_cast<unsigned char*>(_public._bytes.data()), a);
        crypto::detail::secure_zero(&a, sizeof a);
        // the frames of expand_seed, base_mul and encode's inversion
        crypto::detail::secure_zero_stack<4096>();
        crypto::detail::secure_zero(h, sizeof h);
        crypto::detail::secure_zero(reduced, sizeof reduced);
    }

    private_key private_key::generate() noexcept {
        private_key k;
        random::fill(k._seed.as_span());
        k._derive();
        return k;
    }

    expected<private_key, error> private_key::from_seed(span<const byte> seed) noexcept {
        if (seed.size() != seed_size) {
            return unexpected<error>(error(errc::invalid_key, string("an Ed448 seed is 57 bytes")));
        }
        private_key k;
        std::memcpy(k._seed.data(), seed.data(), 57);
        k._derive();
        return k;
    }

    expected<private_key, error> private_key::from_pkcs8_der(span<const byte> der) noexcept {
        private_key k;
        bool has_public = false;
        unsigned char given[57];
        auto r = crypto::detail::der_read_pkcs8_sized(der, crypto::detail::oid_ed448, reinterpret_cast<unsigned char*>(k._seed.data()), 57,
                                                      has_public, given, 57);
        if (!r) {
            return unexpected<error>(r.error());
        }
        k._derive();
        if (has_public && std::memcmp(given, k._public._bytes.data(), 57) != 0) {
            return unexpected<error>(error(errc::invalid_key, string("the public key is not the seed's")));
        }
        return k;
    }

    private_key::private_key(private_key&& other) noexcept
    : _seed(other._seed), _scalar(other._scalar), _prefix(other._prefix), _public(other._public) {
        other._wipe();
    }

    private_key& private_key::operator=(private_key&& other) noexcept {
        if (this != &other) {
            _seed = other._seed;
            _scalar = other._scalar;
            _prefix = other._prefix;
            _public = other._public;
            other._wipe();
        }
        return *this;
    }

    private_key::~private_key() {
        _wipe();
    }

    void private_key::_wipe() noexcept {
        crypto::detail::secure_zero_object(_seed);
        crypto::detail::secure_zero_object(_scalar);
        crypto::detail::secure_zero_object(_prefix);
        crypto::detail::secure_zero_object(_public._bytes);
    }

    void private_key::_check() const {
        static constexpr array<byte, 57> none{};
        if (_public._bytes == none) {
            crypto::detail::moved_from("sgcl::crypto::ed448::private_key");
        }
    }

    private_key private_key::clone() const {
        _check();
        private_key k;
        k._seed = _seed;
        k._scalar = _scalar;
        k._prefix = _prefix;
        k._public = _public;
        return k;
    }

    ed448::public_key private_key::public_key() const {
        _check();
        return _public;
    }

    secret<57> private_key::seed() const {
        _check();
        auto s = crypto::detail::SecretAccess::make<57>();
        std::memcpy(crypto::detail::SecretAccess::data(s), _seed.data(), 57);
        return s;
    }

    array<byte, 114> private_key::_sign(span<const byte> message, span<const byte> context, bool prehashed) const {
        _check();
        if (context.size() > max_context_size) {
            throw std::invalid_argument("sgcl::crypto::ed448: a context of more than 255 bytes");
        }
        unsigned char h[114], r[57], k[57];
        const auto* prefix = reinterpret_cast<const unsigned char*>(_prefix.data());
        const auto* a = reinterpret_cast<const unsigned char*>(_public._bytes.data());
        array<byte, 114> out;
        auto* sig = reinterpret_cast<unsigned char*>(out.data());
        c448::hash_dom4(h, prehashed, context, c448::view(prefix, 57), message, slice<const byte>());
        c448::sc_reduce(r, h, 114);
        c448::Point big_r = c448::base_mul(r);   // the nonce's point, projective: zeroed below (DESIGN 1484)
        c448::encode(sig, big_r);
        c448::hash_dom4(h, prehashed, context, c448::view(sig, 57), c448::view(a, 57), message);
        c448::sc_reduce(k, h, 114);
        c448::sc_muladd(sig + 57, k, reinterpret_cast<const unsigned char*>(_scalar.data()), r);
        crypto::detail::secure_zero(h, sizeof h);
        crypto::detail::secure_zero(r, sizeof r);
        crypto::detail::secure_zero(&big_r, sizeof big_r);
        return out;
    }

    array<byte, 114> private_key::sign(span<const byte> message, span<const byte> context) const {
        return _sign(message, context, false);
    }

    array<byte, 114> private_key::sign_prehashed(span<const byte> message, span<const byte> context) const {
        unsigned char ph[64];
        shake256 h;
        h.update(message);
        h.read_to(span<byte>(reinterpret_cast<byte*>(ph), 64));
        return _sign(c448::view(ph, 64), context, true);
    }

    secret_bytes private_key::to_pkcs8_der() const {
        _check();
        return crypto::detail::der_pkcs8_sized(crypto::detail::oid_ed448, reinterpret_cast<const unsigned char*>(_seed.data()), 57);
    }

    bool operator==(const private_key& a, const private_key& b) {
        a._check();
        b._check();
        return constant_time::equal(a._seed, b._seed);
    }
}

namespace sgcl::inline v1::crypto::x448 {
    namespace c448 = crypto::detail::c448;

    void detail::scalarmult(unsigned char* out, const unsigned char* scalar, const unsigned char* point) noexcept {
        c448::ladder(out, scalar, point);
    }

    expected<public_key, error> public_key::from_bytes(span<const byte> bytes) noexcept {
        if (bytes.size() != public_key_size) {
            return unexpected<error>(error(errc::invalid_key, string("an X448 public key is 56 bytes")));
        }
        public_key k;
        std::memcpy(k._bytes.data(), bytes.data(), 56);
        return k;
    }

    expected<public_key, error> public_key::from_pkix_der(span<const byte> der) noexcept {
        public_key k;
        auto r = crypto::detail::der_read_pkix_sized(der, crypto::detail::oid_x448, reinterpret_cast<unsigned char*>(k._bytes.data()), 56);
        if (!r) {
            return unexpected<error>(r.error());
        }
        return k;
    }

    vector<byte> public_key::to_pkix_der() const noexcept {
        return crypto::detail::der_pkix_sized(crypto::detail::oid_x448, reinterpret_cast<const unsigned char*>(_bytes.data()), 56);
    }

    bool operator==(const public_key& a, const public_key& b) noexcept {
        return std::memcmp(a._bytes.data(), b._bytes.data(), 56) == 0;
    }

    void private_key::_derive() noexcept {
        c448::x448_base(reinterpret_cast<unsigned char*>(_public._bytes.data()), reinterpret_cast<const unsigned char*>(_secret.data()));
    }

    private_key private_key::generate() noexcept {
        private_key k;
        random::fill(k._secret.as_span());
        k._derive();
        return k;
    }

    expected<private_key, error> private_key::from_bytes(span<const byte> bytes) noexcept {
        if (bytes.size() != private_key_size) {
            return unexpected<error>(error(errc::invalid_key, string("an X448 private key is 56 bytes")));
        }
        private_key k;
        std::memcpy(k._secret.data(), bytes.data(), 56);
        k._derive();
        return k;
    }

    expected<private_key, error> private_key::from_pkcs8_der(span<const byte> der) noexcept {
        private_key k;
        bool has_public = false;
        unsigned char given[56];
        auto r = crypto::detail::der_read_pkcs8_sized(der, crypto::detail::oid_x448, reinterpret_cast<unsigned char*>(k._secret.data()), 56,
                                                      has_public, given, 56);
        if (!r) {
            return unexpected<error>(r.error());
        }
        k._derive();
        if (has_public && std::memcmp(given, k._public._bytes.data(), 56) != 0) {
            return unexpected<error>(error(errc::invalid_key, string("the public key is not the private key's")));
        }
        return k;
    }

    private_key::private_key(private_key&& other) noexcept
    : _secret(other._secret), _public(other._public) {
        other._wipe();
    }

    private_key& private_key::operator=(private_key&& other) noexcept {
        if (this != &other) {
            _secret = other._secret;
            _public = other._public;
            other._wipe();
        }
        return *this;
    }

    private_key::~private_key() {
        _wipe();
    }

    void private_key::_wipe() noexcept {
        crypto::detail::secure_zero_object(_secret);
        crypto::detail::secure_zero_object(_public._bytes);
    }

    void private_key::_check() const {
        static constexpr array<byte, 56> none{};
        if (_public._bytes == none) {
            crypto::detail::moved_from("sgcl::crypto::x448::private_key");
        }
    }

    private_key private_key::clone() const {
        _check();
        private_key k;
        k._secret = _secret;
        k._public = _public;
        return k;
    }

    x448::public_key private_key::public_key() const {
        _check();
        return _public;
    }

    secret<56> private_key::bytes() const {
        _check();
        auto s = crypto::detail::SecretAccess::make<56>();
        std::memcpy(crypto::detail::SecretAccess::data(s), _secret.data(), 56);
        return s;
    }

    expected<secret<56>, error> private_key::shared_secret(const x448::public_key& peer) const {
        _check();
        auto out = crypto::detail::SecretAccess::make<56>();
        c448::ladder(crypto::detail::SecretAccess::data(out), reinterpret_cast<const unsigned char*>(_secret.data()),
                     reinterpret_cast<const unsigned char*>(peer._bytes.data()));
        const array<byte, 56> zero{};
        if (constant_time::equal(out.bytes(), zero)) {
            return unexpected<error>(error(errc::invalid_key, string("the shared secret is zero: the peer's key is of small order")));
        }
        return out;
    }

    secret_bytes private_key::to_pkcs8_der() const {
        _check();
        return crypto::detail::der_pkcs8_sized(crypto::detail::oid_x448, reinterpret_cast<const unsigned char*>(_secret.data()), 56);
    }

    bool operator==(const private_key& a, const private_key& b) {
        a._check();
        b._check();
        return constant_time::equal(a._secret, b._secret);
    }
}
