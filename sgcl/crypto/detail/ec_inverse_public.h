//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/crypto/detail/ec_field.h>

#include <array>
#include <cstddef>
#include <cstdint>

// The inverse of a PUBLIC number modulo an odd m, in variable time: for
// ECDSA's verification (s^-1 mod n, s a part of the signature) and nothing
// else. Its time depends on the value, so it never sees a secret: signing
// (k^-1), key generation and every point operation on a secret keep
// Mont::inverse, Fermat's exponentiation with no branch on the base. The
// two never meet: this is a free function of its own name, not a mode of
// Mont::inverse, and nothing selects between them at run time.
//
// Bernstein and Yang's divsteps ("Fast constant-time gcd computation and
// modular inversion", 2019, §2 and §8), in batches of 62 on the low word
// of f and g with a 2x2 matrix of 64-bit integers, the variable-time form
// that skips a run of zero bits of g at once (count trailing zeros) and
// clears up to six bits of g with one multiple of f (the inverse of f
// modulo 64 by f (f^2 - 2) = -f^-1). Numbers are signed, in 62-bit limbs;
// each batch applies the matrix to f and g (an exact division by 2^62)
// and to d and e (f = d a, g = e a modulo m; the division by 2^62 made
// exact by adding a multiple of m). At g = 0, f = +-gcd(a, m) = +-1 and
// a^-1 = +-d. About ten batches for 256 bits, twenty for 521: a few
// hundred multiplications of words, where the exponentiation costs
// hundreds of full modular multiplications: modulo P-256's n 1.1 us
// against 7.0, P-384's 1.8 against 16.5, P-521's 3.0 against 39 (M-series,
// 2026-10-09)
namespace sgcl::inline v1::crypto::detail {
    namespace ec_inverse {
        inline constexpr uint64_t mask62 = (uint64_t(1) << 62) - 1;
        using I128 = __int128;

        // A transition matrix of 62 divsteps: 2^62 (f', g') = (u f + v g, q f + r g)
        struct Matrix {
            int64_t u, v, q, r;
        };

        // 62 divsteps on the low bits of f (odd) and g; eta = -delta
        // carried from batch to batch. Variable time
        SGCL_API int64_t divsteps_62(int64_t eta, uint64_t f, uint64_t g, Matrix& t) noexcept;

        // A signed number of L limbs of 62 bits, least significant first,
        // the top limb carrying the sign
        template<size_t L>
        using Signed = std::array<int64_t, L>;

        // (f, g) = (u f + v g, q f + r g) / 2^62, exact
        template<size_t L>
        inline void update_fg(Signed<L>& f, Signed<L>& g, const Matrix& t) noexcept {
            I128 cf = I128(t.u) * f[0] + I128(t.v) * g[0];
            I128 cg = I128(t.q) * f[0] + I128(t.r) * g[0];
            cf >>= 62;
            cg >>= 62;
            for (size_t i = 1; i < L; ++i) {
                cf += I128(t.u) * f[i] + I128(t.v) * g[i];
                cg += I128(t.q) * f[i] + I128(t.r) * g[i];
                f[i - 1] = int64_t(uint64_t(cf) & mask62);
                g[i - 1] = int64_t(uint64_t(cg) & mask62);
                cf >>= 62;
                cg >>= 62;
            }
            f[L - 1] = int64_t(cf);
            g[L - 1] = int64_t(cg);
        }

        // (d, e) = (u d + v e, q d + r e) / 2^62 modulo m, the division
        // made exact by adding md m and me m (minv = m^-1 mod 2^62). Each
        // batch adds less than m to the magnitude; the limb past m's bits
        // holds it
        template<size_t L>
        inline void update_de(Signed<L>& d, Signed<L>& e, const Matrix& t, const Signed<L>& m, uint64_t minv) noexcept {
            I128 cd = I128(t.u) * d[0] + I128(t.v) * e[0];
            I128 ce = I128(t.q) * d[0] + I128(t.r) * e[0];
            const uint64_t md = (0 - uint64_t(cd) * minv) & mask62;
            const uint64_t me = (0 - uint64_t(ce) * minv) & mask62;
            cd += I128(md) * m[0];
            ce += I128(me) * m[0];
            cd >>= 62;
            ce >>= 62;
            for (size_t i = 1; i < L; ++i) {
                cd += I128(t.u) * d[i] + I128(t.v) * e[i] + I128(md) * m[i];
                ce += I128(t.q) * d[i] + I128(t.r) * e[i] + I128(me) * m[i];
                d[i - 1] = int64_t(uint64_t(cd) & mask62);
                e[i - 1] = int64_t(uint64_t(ce) & mask62);
                cd >>= 62;
                ce >>= 62;
            }
            d[L - 1] = int64_t(cd);
            e[L - 1] = int64_t(ce);
        }

        template<size_t L>
        inline bool is_zero(const Signed<L>& x) noexcept {
            int64_t any = 0;
            for (size_t i = 0; i < L; ++i) {
                any |= x[i];
            }
            return any == 0;
        }

        // x + sign m, sign +1 or -1, carried through the 62-bit limbs
        template<size_t L>
        inline void add_signed(Signed<L>& x, const Signed<L>& m, int64_t sign) noexcept {
            I128 c = 0;
            for (size_t i = 0; i < L; ++i) {
                c += I128(x[i]) + I128(sign) * m[i];
                if (i + 1 < L) {
                    x[i] = int64_t(uint64_t(c) & mask62);
                    c >>= 62;
                } else {
                    x[i] = int64_t(c);
                }
            }
        }

        // x >= m, both in the normal form (limbs below the top in [0, 2^62))
        template<size_t L>
        inline bool not_below(const Signed<L>& x, const Signed<L>& m) noexcept {
            for (size_t i = L; i-- > 0;) {
                if (x[i] != m[i]) {
                    return x[i] > m[i];
                }
            }
            return true;
        }

        template<size_t N, size_t L>
        inline Signed<L> to_signed(const Limbs<N>& a) noexcept {
            Signed<L> s{};
            for (size_t i = 0; i < L; ++i) {
                const size_t bit = 62 * i;
                uint64_t w = 0;
                if (bit / 64 < N) {
                    w = a[bit / 64] >> (bit % 64);
                    if (bit % 64 > 2 && bit / 64 + 1 < N) {
                        w |= a[bit / 64 + 1] << (64 - bit % 64);
                    }
                }
                s[i] = int64_t(w & mask62);
            }
            return s;
        }

        template<size_t N, size_t L>
        inline Limbs<N> from_signed(const Signed<L>& s) noexcept {
            Limbs<N> a{};
            for (size_t i = 0; i < L; ++i) {
                const uint64_t w = uint64_t(s[i]);
                const size_t bit = 62 * i;
                if (bit / 64 < N) {
                    a[bit / 64] |= w << (bit % 64);
                    if (bit % 64 > 2 && bit / 64 + 1 < N) {
                        a[bit / 64 + 1] |= w >> (64 - bit % 64);
                    }
                }
            }
            return a;
        }
    }

    // a^-1 mod m for a public a in [1, m - 1] and an odd m of N words
    // (a and m coprime: m prime); 0 for a = 0. Variable time: see the
    // header. Never for a secret
    template<size_t N>
    Limbs<N> inverse_public_vartime(const Limbs<N>& a, const Limbs<N>& m) noexcept {
        using namespace ec_inverse;
        // 64N bits and two more (a sign, and the room d and e grow into)
        constexpr size_t L = (64 * N + 2 + 61) / 62 + 1;
        if (is_zero(to_signed<N, L>(a))) {
            return Limbs<N>{};
        }
        uint64_t minv = 1;   // m^-1 mod 2^64 by Newton's iteration
        for (int i = 0; i < 6; ++i) {
            minv *= 2 - m[0] * minv;
        }
        minv &= mask62;
        const Signed<L> ms = to_signed<N, L>(m);
        Signed<L> f = ms;
        Signed<L> g = to_signed<N, L>(a);
        Signed<L> d{};
        Signed<L> e{};
        e[0] = 1;
        int64_t eta = -1;
        // 2^62 divsteps more than enough for any N here; a bound against a
        // modulus that is not coprime to a (never one of the curves')
        for (int batch = 0; batch < int(64 * N / 20 + 8); ++batch) {
            Matrix t;
            eta = divsteps_62(eta, uint64_t(f[0]), uint64_t(g[0]), t);
            update_de(d, e, t, ms, minv);
            update_fg(f, g, t);
            if (is_zero(g)) {
                break;
            }
        }
        // f = +-1: a^-1 = +-d, brought into [0, m)
        if (f[L - 1] < 0) {
            Signed<L> zero{};
            Signed<L> nd = zero;
            add_signed(nd, d, -1);
            d = nd;
        }
        while (d[L - 1] < 0) {
            add_signed(d, ms, 1);
        }
        while (not_below(d, ms)) {
            add_signed(d, ms, -1);
        }
        return from_signed<N, L>(d);
    }
}
