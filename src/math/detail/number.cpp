//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/math/detail/number.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/math/detail/limb.h>
#include <sgcl/math/detail/nat.h>
#include <src/math/detail/mul.h>
#include <src/math/detail/number.h>
#include <src/math/detail/div.h>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace sgcl::inline v1::math::detail {
    Limb bits_at(const Limb* x, size_t n, size_t h) noexcept {
        size_t i = h / 64;
        unsigned s = unsigned(h % 64);
        if (i >= n) {
            return 0;
        }
        Limb lo = x[i] >> s;
        if (s && i + 1 < n) {
            lo |= x[i + 1] << (64 - s);
        }
        return lo;
    }

    Cosequence lehmer_simulate(Limb uh, Limb vh) noexcept {
        int64_t a = 1;
        int64_t b = 0;
        int64_t c = 0;
        int64_t d = 1;
        auto x = int64_t(uh);
        auto y = int64_t(vh);
        size_t steps = 0;
        for (;;) {
            int64_t yc = y + c;
            int64_t yd = y + d;
            if (yc <= 0 || yd <= 0) {
                break;
            }
            int64_t q = (x + a) / yc;
            if (q != (x + b) / yd) {
                break;
            }
            int64_t t = a - q * c;
            a = c;
            c = t;
            t = b - q * d;
            b = d;
            d = t;
            t = x - q * y;
            x = y;
            y = t;
            ++steps;
        }
        return {a, b, c, d, steps};
    }

    void lehmer_update(Limb* t, size_t& tn, Limb* w, size_t& wn, const Limb* u, const Limb* v, size_t n, const Cosequence& cs) noexcept {
        // Which of each pair is added: the positive one (or the other
        // when it is zero)
        bool t_adds_u = cs.a > cs.b;
        bool w_adds_u = cs.c > cs.d;
        auto magnitude = [](int64_t x) {
            return x < 0 ? Limb(0) - Limb(x) : Limb(x);
        };
        Limb ta = magnitude(t_adds_u ? cs.a : cs.b);
        Limb ts = magnitude(t_adds_u ? cs.b : cs.a);
        Limb wa = magnitude(w_adds_u ? cs.c : cs.d);
        Limb ws = magnitude(w_adds_u ? cs.d : cs.c);
        Limb tca = 0;
        Limb tcs = 0;
        Limb tb = 0;
        Limb wca = 0;
        Limb wcs = 0;
        Limb wb = 0;
        for (size_t i = 0; i < n; ++i) {
            Limb ui = u[i];
            Limb vi = v[i];
            Wide pa = Wide(ta) * (t_adds_u ? ui : vi) + tca;
            Wide ps = Wide(ts) * (t_adds_u ? vi : ui) + tcs;
            tca = Limb(pa >> 64);
            tcs = Limb(ps >> 64);
            t[i] = sub_borrow_in_register(Limb(pa), Limb(ps), tb);
            Wide qa = Wide(wa) * (w_adds_u ? ui : vi) + wca;
            Wide qs = Wide(ws) * (w_adds_u ? vi : ui) + wcs;
            wca = Limb(qa >> 64);
            wcs = Limb(qs >> 64);
            w[i] = sub_borrow_in_register(Limb(qa), Limb(qs), wb);
        }
        assert(tca - tcs - tb == 0 && wca - wcs - wb == 0);
        tn = normalized(t, n);
        wn = normalized(w, n);
    }

    void lehmer_update_sums(Limb* st, size_t& stn, Limb* sw, size_t& swn, const Limb* su, const Limb* sv, size_t n, const Cosequence& cs) noexcept {
        auto magnitude = [](int64_t x) {
            return x < 0 ? Limb(0) - Limb(x) : Limb(x);
        };
        Limb a = magnitude(cs.a);
        Limb b = magnitude(cs.b);
        Limb c = magnitude(cs.c);
        Limb d = magnitude(cs.d);
        Limb tc = 0;
        Limb wc = 0;
        for (size_t i = 0; i < n; ++i) {
            // |a|·x + |b|·y + carry < 2^128: each product is below 2^126
            Wide pt = Wide(a) * su[i] + Wide(b) * sv[i] + tc;
            Wide pw = Wide(c) * su[i] + Wide(d) * sv[i] + wc;
            st[i] = Limb(pt);
            sw[i] = Limb(pw);
            tc = Limb(pt >> 64);
            wc = Limb(pw >> 64);
        }
        st[n] = tc;
        sw[n] = wc;
        stn = normalized(st, n + 1);
        swn = normalized(sw, n + 1);
    }

    size_t gcd_lehmer(Limb* r, const Limb* a, size_t an, const Limb* b, size_t bn) noexcept {
        size_t n = std::max(an, bn) + 1;
        Scratch s(4 * n);
        Limb* u = s.get();
        Limb* v = u + n;
        Limb* t = v + n;
        Limb* w = t + n;
        if (compare(a, an, b, bn) < 0) {
            std::swap(a, b);
            std::swap(an, bn);
        }
        sgcl::detail::copy_bytes(u, a, an * sizeof(Limb));
        sgcl::detail::copy_bytes(v, b, bn * sizeof(Limb));
        size_t un = an;
        size_t vn = bn;
        for (;;) {
            if (!vn) {
                sgcl::detail::copy_bytes(r, u, un * sizeof(Limb));
                return un;
            }
            if (vn == 1) {
                Limb x = un == 1 ? u[0] % v[0] : mod_1(u, un, Divisor(v[0]));
                r[0] = gcd_word(v[0], x);
                return 1;
            }
            Cosequence cs{1, 0, 0, 1, 0};
            if (un <= vn + 1) {
                Limb uh;
                Limb vh;
                lehmer_tops(u, un, v, vn, uh, vh);
                cs = lehmer_simulate(uh, vh);
            }
            if (!cs.b) {
                // One step of Euclid: u mod v, the quotient into w
                divide(w, t, u, un, v, vn);
                std::swap(u, v);
                std::swap(v, t);
                un = vn;
                vn = normalized(v, vn);
            } else {
                sgcl::detail::fill_bytes(v + vn, 0, (un - vn) * sizeof(Limb));
                size_t tn;
                size_t wn;
                lehmer_update(t, tn, w, wn, u, v, un, cs);
                std::swap(u, t);
                std::swap(v, w);
                un = tn;
                vn = wn;
            }
        }
    }

    size_t inverse_lehmer(Limb* r, const Limb* a, size_t an, const Limb* m, size_t mn) noexcept {
        size_t n = mn + 1;
        size_t sn = mn + 2;
        Scratch s(4 * n + 4 * sn + 2 * n + 2);
        Limb* u = s.get();
        Limb* v = u + n;
        Limb* t = v + n;
        Limb* w = t + n;
        Limb* su = w + n;
        Limb* sv = su + sn;
        Limb* st = sv + sn;
        Limb* sw = st + sn;
        Limb* q = sw + sn;                  // a quotient, n limbs
        sgcl::detail::copy_bytes(u, m, mn * sizeof(Limb));
        sgcl::detail::copy_bytes(v, a, an * sizeof(Limb));
        size_t un = mn;
        size_t vn = an;
        size_t sun = 0;      // su = 0
        bool su_negative = false;
        sv[0] = 1;
        size_t svn = 1;      // sv = 1
        bool sv_negative = false;
        for (;;) {
            if (!vn) {
                if (un != 1 || u[0] != 1) {
                    return 0;
                }
                if (su_negative) {
                    // m - |su|, |su| < m
                    sub(r, m, mn, su, sun);
                    return normalized(r, mn);
                }
                sgcl::detail::copy_bytes(r, su, sun * sizeof(Limb));
                return sun;
            }
            Cosequence cs{1, 0, 0, 1, 0};
            if (un <= vn + 1) {
                Limb uh;
                Limb vh;
                lehmer_tops(u, un, v, vn, uh, vh);
                cs = lehmer_simulate(uh, vh);
            }
            if (!cs.b) {
                // Euclid's step with a quotient of any length: t = u - q·v,
                // st = su - q·sv, which is |su| + q·|sv| with su's sign
                size_t qn;
                if (vn == 1) {
                    Limb rem = div_1(q, u, un, Divisor(v[0]));
                    qn = normalized(q, un);
                    t[0] = rem;
                    sgcl::detail::fill_bytes(t + 1, 0, (n - 1) * sizeof(Limb));
                } else {
                    divide(q, t, u, un, v, vn);
                    qn = normalized(q, un - vn + 1);
                }
                size_t tn = normalized(t, vn);
                // st = |su| + q·|sv|
                size_t pn = qn + svn;
                Scratch ps(pn + 1);
                Limb* p = ps.get();
                if (qn && svn) {
                    mul(p, q, qn, sv, svn);
                } else {
                    pn = 0;
                }
                pn = normalized(p, pn);
                sgcl::detail::fill_bytes(st, 0, sn * sizeof(Limb));
                if (pn >= sun) {
                    sgcl::detail::copy_bytes(st, p, pn * sizeof(Limb));
                    Limb carry = add_in(st, sn, su, sun);
                    assert(!carry);
                    (void)carry;
                } else {
                    sgcl::detail::copy_bytes(st, su, sun * sizeof(Limb));
                    Limb carry = add_in(st, sn, p, pn);
                    assert(!carry);
                    (void)carry;
                }
                size_t stn = normalized(st, sn);
                bool st_negative = sun ? su_negative : !sv_negative;
                std::swap(u, v);
                std::swap(v, t);
                un = vn;
                vn = tn;
                std::swap(su, sv);
                std::swap(sv, st);
                su_negative = sv_negative;
                sun = svn;
                sv_negative = st_negative;
                svn = stn;
            } else {
                sgcl::detail::fill_bytes(v + vn, 0, (un - vn) * sizeof(Limb));
                size_t tn;
                size_t wn;
                lehmer_update(t, tn, w, wn, u, v, un, cs);
                // The new coefficients: a·su + b·sv and c·su + d·sv, each
                // a sum of magnitudes with the sign of either term
                auto sign_of = [&](int64_t cu, int64_t cv) {
                    if (sun && cu) {
                        return (cu < 0) != su_negative;
                    }
                    return (cv < 0) != sv_negative;
                };
                bool nt = sign_of(cs.a, cs.b);
                bool nw = sign_of(cs.c, cs.d);
                size_t cn = std::max(sun, svn);
                sgcl::detail::fill_bytes(su + sun, 0, (cn - sun) * sizeof(Limb));
                sgcl::detail::fill_bytes(sv + svn, 0, (cn - svn) * sizeof(Limb));
                size_t stn;
                size_t swn;
                lehmer_update_sums(st, stn, sw, swn, su, sv, cn, cs);
                std::swap(u, t);
                std::swap(v, w);
                un = tn;
                vn = wn;
                std::swap(su, st);
                std::swap(sv, sw);
                sun = stn;
                svn = swn;
                su_negative = stn && nt;
                sv_negative = swn && nw;
            }
        }
    }

    Montgomery::Montgomery(const Limb* m, size_t n) noexcept
    : _n(n)
    , _m(m, m + n)
    , _t(2 * n + 1)
    , _scratch(mul_scratch(n)) {
        // m^-1 mod 2^64 by Newton's iteration, three bits right to
        // start (m·m ≡ 1 mod 8 for an odd m), twice as many each step
        Limb inverse = m[0];
        for (int i = 0; i < 5; ++i) {
            inverse *= 2 - m[0] * inverse;
        }
        _minus_inverse = Limb(0) - inverse;
        _one.assign(n, 0);
        _minus_one.assign(n, 0);
        // R mod m, and m minus it (which stands for -1)
        to(_one.data(), nullptr, 0, true);
        detail::sub(_minus_one.data(), _m.data(), n, _one.data(), n);
    }

    void Montgomery::half(Limb* r, const Limb* x) noexcept {
        Limb top = 0;
        if (x[0] & 1) {
            top = add_n(r, x, _m.data(), _n);
        } else if (r != x) {
            sgcl::detail::copy_bytes(r, x, _n * sizeof(Limb));
        }
        for (size_t i = 0; i < _n; ++i) {
            r[i] = (r[i] >> 1) | (i + 1 < _n ? r[i + 1] << 63 : top << 63);
        }
    }

    void Montgomery::to(Limb* r, const Limb* x, size_t xn, bool unity) noexcept {
        size_t an = unity ? _n + 1 : _n + xn;
        Scratch as(an);
        Limb* a = as.get();
        sgcl::detail::fill_bytes(a, 0, _n * sizeof(Limb));
        if (unity) {
            a[_n] = 1;
        } else {
            sgcl::detail::copy_bytes(a + _n, x, xn * sizeof(Limb));
        }
        an = normalized(a, an);
        if (compare(a, an, _m.data(), _n) < 0) {
            sgcl::detail::copy_bytes(r, a, an * sizeof(Limb));
            sgcl::detail::fill_bytes(r + an, 0, (_n - an) * sizeof(Limb));
            return;
        }
        if (_n == 1) {
            Scratch qs(an);
            r[0] = div_1(qs.get(), a, an, Divisor(_m[0]));
            return;
        }
        Scratch qs(an - _n + 1);
        divide(qs.get(), r, a, an, _m.data(), _n);
    }

    void Montgomery::reduce(Limb* r) noexcept {
        Limb* t = _t.data();
        const Limb* m = _m.data();
        for (size_t i = 0; i < _n; ++i) {
            Limb u = t[i] * _minus_inverse;
            t[i] = mul_add_1(t + i, m, _n, u);
        }
        Limb carry = add_n(r, t + _n, t, _n);
        if (carry || compare_n(r, m, _n) >= 0) {
            sub_n(r, r, m, _n);
        }
    }

    void mod_pow_windows(Montgomery& mg, Limb* r, const Limb* x, const Limb* e, size_t en) noexcept {
        size_t n = mg.size();
        size_t bits = en * 64 - size_t(std::countl_zero(e[en - 1]));
        unsigned k = bits < 24 ? 1 : bits < 96 ? 3 : bits < 384 ? 4 : bits < 1536 ? 5 : 6;
        size_t count = size_t(1) << (k - 1);
        std::vector<Limb> table(count * n);
        sgcl::detail::copy_bytes(table.data(), x, n * sizeof(Limb));
        if (count > 1) {
            std::vector<Limb> square(n);
            mg.mul(square.data(), x, x);
            for (size_t i = 1; i < count; ++i) {
                mg.mul(table.data() + i * n, table.data() + (i - 1) * n, square.data());
            }
        }
        auto bit = [&](size_t i) {
            return (e[i / 64] >> (i % 64)) & 1;
        };
        bool started = false;
        size_t i = bits;
        while (i-- > 0) {
            if (!bit(i)) {
                if (started) {
                    mg.mul(r, r, r);
                }
                continue;
            }
            // The longest window from bit i down, at most k bits, ending in
            // a one
            size_t low = i + 1 > k ? i + 1 - k : 0;
            while (!bit(low)) {
                ++low;
            }
            Limb value = 0;
            for (size_t j = i + 1; j-- > low;) {
                value = value << 1 | bit(j);
            }
            if (started) {
                for (size_t j = low; j <= i; ++j) {
                    mg.mul(r, r, r);
                }
                mg.mul(r, r, table.data() + (value >> 1) * n);
            } else {
                sgcl::detail::copy_bytes(r, table.data() + (value >> 1) * n, n * sizeof(Limb));
                started = true;
            }
            i = low;
        }
    }

    bool strong_probable_prime(Montgomery& mg, const Limb* base, const Limb* d, size_t dn, size_t s) noexcept {
        size_t n = mg.size();
        std::vector<Limb> x(n);
        mod_pow_windows(mg, x.data(), base, d, dn);
        if (mg.equal(x.data(), mg.one()) || mg.equal(x.data(), mg.minus_one())) {
            return true;
        }
        for (size_t i = 1; i < s; ++i) {
            mg.mul(x.data(), x.data(), x.data());
            if (mg.equal(x.data(), mg.minus_one())) {
                return true;
            }
            if (mg.equal(x.data(), mg.one())) {
                return false;
            }
        }
        return false;
    }

    int jacobi_small(int64_t d, const Limb* n, size_t nn) noexcept {
        int result = 1;
        Limb ad = d < 0 ? Limb(0) - Limb(d) : Limb(d);
        if (d < 0 && n[0] % 4 == 3) {
            result = -result;
        }
        if (ad == 1) {
            return result;
        }
        Limb rem = nn == 1 ? n[0] % ad : mod_1(n, nn, Divisor(ad));
        if (ad % 4 == 3 && n[0] % 4 == 3) {
            result = -result;
        }
        return result * jacobi_word(rem, ad);
    }

    bool strong_lucas_probable_prime(Montgomery& mg, const Limb* np, size_t nn) noexcept {
        int64_t d = 5;
        for (;; d = d > 0 ? -(d + 2) : -d + 2) {
            int j = jacobi_small(d, np, nn);
            if (j == -1) {
                break;
            }
            if (j == 0) {
                Limb ad = d < 0 ? Limb(-d) : Limb(d);
                return nn == 1 && np[0] == ad;
            }
        }
        int64_t q = (1 - d) / 4;
        size_t n = mg.size();
        // n + 1 = k·2^s
        std::vector<Limb> k(nn + 1);
        sgcl::detail::copy_bytes(k.data(), np, nn * sizeof(Limb));
        k[nn] = add_1_in(k.data(), nn, 1);
        size_t kn = normalized(k.data(), nn + 1);
        size_t s = trailing_zeros(k.data(), kn);
        {
            size_t words = s / 64;
            unsigned bits = unsigned(s % 64);
            // Down within k itself, the two runs overlapping: move_bytes
            sgcl::detail::move_bytes(k.data(), k.data() + words, (kn - words) * sizeof(Limb));
            kn -= words;
            if (bits) {
                shift_right(k.data(), k.data(), kn, bits);
            }
            kn = normalized(k.data(), kn);
        }
        auto residue = [&](int64_t v, Limb* out) {
            Limb m = v < 0 ? Limb(0) - Limb(v) : Limb(v);
            mg.to(out, &m, 1);
            if (v < 0) {
                std::vector<Limb> zero(n, 0);
                mg.sub(out, zero.data(), out);
            }
        };
        std::vector<Limb> dm(n), qm(n), u(n), v(n), qk(n), t(n), w(n);
        residue(d, dm.data());
        residue(q, qm.data());
        // k = 1: U_1 = 1, V_1 = P = 1, Q^1 = Q
        sgcl::detail::copy_bytes(u.data(), mg.one(), n * sizeof(Limb));
        sgcl::detail::copy_bytes(v.data(), mg.one(), n * sizeof(Limb));
        sgcl::detail::copy_bytes(qk.data(), qm.data(), n * sizeof(Limb));
        size_t bits = kn * 64 - size_t(std::countl_zero(k[kn - 1]));
        for (size_t i = bits - 1; i-- > 0;) {
            // Doubling
            mg.mul(u.data(), u.data(), v.data());
            mg.mul(v.data(), v.data(), v.data());
            mg.add(t.data(), qk.data(), qk.data());
            mg.sub(v.data(), v.data(), t.data());
            mg.mul(qk.data(), qk.data(), qk.data());
            if ((k[i / 64] >> (i % 64)) & 1) {
                // A step up: U' = (U + V)/2, V' = (D·U + V)/2
                mg.add(t.data(), u.data(), v.data());
                mg.mul(w.data(), dm.data(), u.data());
                mg.add(w.data(), w.data(), v.data());
                mg.half(u.data(), t.data());
                mg.half(v.data(), w.data());
                mg.mul(qk.data(), qk.data(), qm.data());
            }
        }
        if (mg.is_zero(u.data()) || mg.is_zero(v.data())) {
            return true;
        }
        for (size_t r = 1; r < s; ++r) {
            // V_2k = V_k² - 2Q^k
            mg.mul(v.data(), v.data(), v.data());
            mg.add(t.data(), qk.data(), qk.data());
            mg.sub(v.data(), v.data(), t.data());
            if (mg.is_zero(v.data())) {
                return true;
            }
            mg.mul(qk.data(), qk.data(), qk.data());
        }
        return false;
    }
}
