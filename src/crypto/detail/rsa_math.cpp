//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/rsa_math.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/ec_field.h>
#include <sgcl/crypto/detail/rsa_math.h>

#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::crypto::detail::bn {
    Word less_mask(const Word* a, const Word* b, size_t k) noexcept {
        Word borrow = 0;
        for (size_t i = 0; i < k; ++i) {
            WideWord t = WideWord(a[i]) - b[i] - borrow;
            borrow = Word(t >> 64) & 1;
        }
        return ct_bit_mask(borrow);
    }

    Word equal_mask(const Word* a, const Word* b, size_t k) noexcept {
        Word d = 0;
        for (size_t i = 0; i < k; ++i) {
            d |= a[i] ^ b[i];
        }
        return ct_zero_mask(d);
    }

    Word zero_mask(const Word* a, size_t k) noexcept {
        Word d = 0;
        for (size_t i = 0; i < k; ++i) {
            d |= a[i];
        }
        return ct_zero_mask(d);
    }

    Word one_mask(const Word* a, size_t k) noexcept {
        Word d = a[0] ^ 1;
        for (size_t i = 1; i < k; ++i) {
            d |= a[i];
        }
        return ct_zero_mask(d);
    }

    size_t bit_length(const Word* a, size_t k) noexcept {
        for (size_t i = k; i-- > 0;) {
            if (a[i] != 0) {
                return 64 * i + 64 - size_t(__builtin_clzll(a[i]));
            }
        }
        return 0;
    }

    void from_be(Word* r, size_t k, const unsigned char* p, size_t n) noexcept {
        zero(r, k);
        for (size_t i = 0; i < n; ++i) {
            size_t bit = 8 * (n - 1 - i);
            r[bit / 64] |= Word(p[i]) << (bit % 64);
        }
    }

    void mul_word(Word* r, const Word* a, size_t k, Word w) noexcept {
        Word c = 0;
        for (size_t i = 0; i < k; ++i) {
            WideWord x = WideWord(a[i]) * w + c;
            r[i] = Word(x);
            c = Word(x >> 64);
        }
        r[k] = c;
    }

    Word mont_m0inv(Word m0) noexcept {
        Word inv = 1;
        for (int i = 0; i < 7; ++i) {
            inv *= 2 - m0 * inv;
        }
        return 0 - inv;
    }

    void redc(Word* r, Word* t, const Modulus& mod) noexcept {
        const size_t k = mod.k;
        const Word* m = mod.m;
        Word top = 0;
        for (size_t i = 0; i < k; ++i) {
            Word q = t[i] * mod.m0inv;
            Word c = 0;
            for (size_t j = 0; j < k; ++j) {
                WideWord x = WideWord(q) * m[j] + t[i + j] + c;
                t[i + j] = Word(x);
                c = Word(x >> 64);
            }
            WideWord z = WideWord(t[i + k]) + c + top;
            t[i + k] = Word(z);
            top = Word(z >> 64);
        }
        reduce_once(r, t + k, top, m, k, t);
    }

    void mont_sqr(Word* r, const Word* a, const Modulus& mod, Word* t) noexcept {
        const size_t k = mod.k;
        const Word* m = mod.m;
        Word* q = t;
        Word* w = q + k;
        Word* u = w + k + 1;
        Accumulator acc;
        Accumulator cross;
        Accumulator qm;
        for (size_t i = 0; i < 2 * k - 1; ++i) {
            size_t lo = i < k ? 0 : i - k + 1;
            size_t hi = i < k ? i : k;
            // two chains the processor runs side by side: the quotients
            // times m, and the cross products
            for (size_t j = lo; j < hi; ++j) {
                qm.add(q[j], m[i - j]);
            }
            for (size_t j = lo; 2 * j < i; ++j) {
                cross.add(a[j], a[i - j]);
            }
            acc.take(cross, 1);
            acc.take(qm, 0);
            if (i % 2 == 0) {
                acc.add(a[i / 2], a[i / 2]);
            }
            if (i < k) {
                q[i] = acc.a0 * mod.m0inv;
                acc.add(q[i], m[0]);
                acc.shift();
            } else {
                w[i - k] = acc.shift();
            }
        }
        w[k - 1] = acc.shift();
        w[k] = acc.a0;
        reduce_once(r, w, w[k], m, k, u);
    }

    void mod_sub(Word* r, const Word* a, const Word* b, const Word* m, size_t k) noexcept {
        Word borrow = sub(r, a, b, k);
        Word mask = ct_bit_mask(borrow);
        Word carry = 0;
        for (size_t i = 0; i < k; ++i) {
            WideWord t = WideWord(r[i]) + (m[i] & mask) + carry;
            r[i] = Word(t);
            carry = Word(t >> 64);
        }
    }

    void mont_constants(Word* rr, Word* rrr, const Word* m, size_t k, Word m0inv, Word* scratch) noexcept {
        size_t bits = bit_length(m, k);
        Word* x = rr;
        Word* u = scratch;
        zero(x, k);
        x[(bits - 1) / 64] = Word(1) << ((bits - 1) % 64);
        for (size_t i = bits - 1; i < 64 * k; ++i) {
            mod_double(x, m, k, u);
        }
        // at most seven squarings: measured, a squaring costs what about 40
        // doublings do, and 64k / 2^7 doublings are fewer for every size of
        // RSA (2048 bits: 16 doublings and 7 squarings, 10.6 us, where 11
        // squarings and a doubling took 13.8 us; 4096 bits 55 -> 38 us)
        size_t j = 6 + size_t(__builtin_ctzll(k));
        j = j < 7 ? j : 7;
        size_t t = (64 * k) >> j;
        for (size_t i = 0; i < t; ++i) {
            mod_double(x, m, k, u);
        }
        Modulus mod{m, nullptr, nullptr, m0inv, k};
        for (size_t i = 0; i < j; ++i) {
            mont_sqr(x, x, mod, scratch);
        }
        if (rrr) {
            mont_mul(rrr, rr, rr, mod, scratch);
        }
    }

    void reduce_to_mont(Word* r, const Word* x, size_t kx, const Modulus& mod, Word* t) noexcept {
        const size_t k = mod.k;
        copy(t, x, kx);
        zero(t + kx, 2 * k - kx);
        Word* low = t + mul_scratch(k);
        redc(low, t, mod);
        mont_mul(r, low, mod.rrr, mod, t);
    }

    void mont_pow(Word* r, const Word* a, const Word* e, size_t ebits, const Modulus& mod, Word* scratch) noexcept {
        const size_t k = mod.k;
        Word* table = scratch;
        Word* acc = table + 16 * k;
        Word* sel = acc + k;
        Word* t = sel + k;
        // table[0] = R mod m (1 in the form), table[i] = a^i
        Word* one = t + mul_scratch(k);
        zero(one, k);
        one[0] = 1;
        mont_mul(table, one, mod.rr, mod, t);
        copy(table + k, a, k);
        for (size_t i = 2; i < 16; ++i) {
            if (i % 2 == 0) {
                mont_sqr(table + i * k, table + (i / 2) * k, mod, t);
            } else {
                mont_mul(table + i * k, table + (i - 1) * k, a, mod, t);
            }
        }
        size_t windows = (ebits + 3) / 4;
        copy(acc, table, k);
        for (size_t w = windows; w-- > 0;) {
            if (w + 1 != windows) {
                mont_sqr(acc, acc, mod, t);
                mont_sqr(acc, acc, mod, t);
                mont_sqr(acc, acc, mod, t);
                mont_sqr(acc, acc, mod, t);
            }
            Word bits = (e[w / 16] >> (4 * (w % 16))) & 15;
            zero(sel, k);
            for (size_t i = 0; i < 16; ++i) {
                Word mask = ct_eq_mask(i, bits);
                const Word* entry = table + i * k;
                for (size_t j = 0; j < k; ++j) {
                    sel[j] |= entry[j] & mask;
                }
            }
            mont_mul(acc, acc, sel, mod, t);
        }
        copy(r, acc, k);
    }

    void mont_pow_public(Word* r, const Word* a, uint64_t e, const Modulus& mod, Word* scratch) noexcept {
        const size_t k = mod.k;
        Word* acc = scratch;
        Word* t = acc + k;
        copy(acc, a, k);
        int top = 63 - __builtin_clzll(e);
        for (int i = top - 1; i >= 0; --i) {
            mont_sqr(acc, acc, mod, t);
            if ((e >> i) & 1) {
                mont_mul(acc, acc, a, mod, t);
            }
        }
        copy(r, acc, k);
    }

    bool inverse_vartime(Word* r, const Word* y, const Word* n, size_t k, Word* scratch) noexcept {
        constexpr unsigned steps = 31;
        using swide = __int128;
        Word* a = scratch;
        Word* b = a + k + 1;
        Word* u = b + k + 1;
        Word* v = u + k + 1;
        Word* t1 = v + k + 1;
        Word* t2 = t1 + k + 1;
        copy(a, y, k);
        copy(b, n, k);
        a[k] = b[k] = 0;
        zero(u, k + 1);
        zero(v, k + 1);
        u[0] = 1;
        const Word ninv = mont_m0inv(n[0]);   // -n^-1 mod 2^64
        auto is_negative = [&](const Word* x) {
            return int64_t(x[k]) < 0;
        };
        auto negate = [&](Word* x) {
            Word carry = 1;
            for (size_t i = 0; i <= k; ++i) {
                WideWord s = WideWord(~x[i]) + carry;
                x[i] = Word(s);
                carry = Word(s >> 64);
            }
        };
        // x = (p f + q g) / 2^31, exact, signed in k + 1 words
        auto combine = [&](Word* x, const Word* p, int64_t f, const Word* q, int64_t g) {
            swide carry = 0;
            for (size_t i = 0; i < k; ++i) {
                swide t = swide(p[i]) * f + swide(q[i]) * g + carry;
                x[i] = Word(t);
                carry = t >> 64;
            }
            x[k] = Word(carry);
            for (size_t i = 0; i < k; ++i) {
                x[i] = x[i] >> steps | x[i + 1] << (64 - steps);
            }
            x[k] = Word(int64_t(x[k]) >> steps);
        };
        // x = (p f + q g) / 2^31 mod n, in [0, n): the multiple of n that
        // makes the sum divisible by 2^31 added first
        auto combine_mod = [&](Word* x, const Word* p, int64_t f, const Word* q, int64_t g) {
            Word low = p[0] * Word(f) + q[0] * Word(g);
            Word c = (low * ninv) & ((Word(1) << steps) - 1);
            swide carry = 0;
            for (size_t i = 0; i < k; ++i) {
                swide t = swide(p[i]) * f + swide(q[i]) * g + swide(n[i]) * swide(c) + carry;
                x[i] = Word(t);
                carry = t >> 64;
            }
            x[k] = Word(carry);
            for (size_t i = 0; i < k; ++i) {
                x[i] = x[i] >> steps | x[i + 1] << (64 - steps);
            }
            x[k] = Word(int64_t(x[k]) >> steps);
            while (is_negative(x)) {
                Word cy = 0;
                for (size_t i = 0; i < k; ++i) {
                    WideWord s = WideWord(x[i]) + n[i] + cy;
                    x[i] = Word(s);
                    cy = Word(s >> 64);
                }
                x[k] += cy;
            }
            for (;;) {
                // x >= n: subtract
                bool ge = x[k] != 0;
                if (!ge) {
                    ge = true;
                    for (size_t i = k; i-- > 0;) {
                        if (x[i] != n[i]) {
                            ge = x[i] > n[i];
                            break;
                        }
                    }
                }
                if (!ge) {
                    break;
                }
                Word bw = sub(x, x, n, k);
                x[k] -= bw;
            }
        };
        // 64 bits of x of len bits: the top 33 and the low 31
        auto approx = [&](const Word* x, size_t len) {
            size_t pos = len - steps - 2;   // the lowest of the top 33 bits
            size_t w = pos / 64;
            size_t sh = pos % 64;
            Word top = x[w] >> sh;
            if (sh != 0 && w + 1 <= k) {
                top |= x[w + 1] << (64 - sh);
            }
            top &= (Word(1) << (steps + 2)) - 1;
            return top << steps | (x[0] & ((Word(1) << steps) - 1));
        };
        size_t rounds = 2 * (2 * 64 * k / (steps - 1) + 4);
        for (size_t round = 0;; ++round) {
            if (zero_mask(a, k + 1) != 0) {
                break;
            }
            if (round == rounds) {
                return false;
            }
            size_t len = bit_length(a, k + 1);
            size_t lb = bit_length(b, k + 1);
            len = len > lb ? len : lb;
            len = len > 2 * (steps + 1) ? len : 2 * (steps + 1);
            Word ab = approx(a, len);
            Word bb = approx(b, len);
            int64_t f0 = 1, g0 = 0, f1 = 0, g1 = 1;
            for (unsigned j = 0; j < steps; ++j) {
                if (ab & 1) {
                    if (ab < bb) {
                        std::swap(ab, bb);
                        std::swap(f0, f1);
                        std::swap(g0, g1);
                    }
                    ab = (ab - bb) >> 1;
                    f0 -= f1;
                    g0 -= g1;
                } else {
                    ab >>= 1;
                }
                f1 <<= 1;
                g1 <<= 1;
            }
            combine(t1, a, f0, b, g0);
            combine(t2, a, f1, b, g1);
            if (is_negative(t1)) {
                negate(t1);
                f0 = -f0;
                g0 = -g0;
            }
            if (is_negative(t2)) {
                negate(t2);
                f1 = -f1;
                g1 = -g1;
            }
            copy(a, t1, k + 1);
            copy(b, t2, k + 1);
            combine_mod(t1, u, f0, v, g0);
            combine_mod(t2, u, f1, v, g1);
            copy(u, t1, k + 1);
            copy(v, t2, k + 1);
        }
        if (one_mask(b, k + 1) == 0) {
            return false;
        }
        copy(r, v, k);
        return true;
    }
}
