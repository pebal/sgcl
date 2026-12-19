//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/rsa_keygen.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/ec_field.h>
#include <sgcl/crypto/detail/rsa_keygen.h>
#include <sgcl/crypto/detail/rsa_math.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto::detail::rsa_keygen {
    constinit const std::array<uint32_t, small_prime_count> small_primes = make_small_primes();

    Sieve::Sieve(size_t k, uint64_t e) noexcept
    : _pieces(2 * k), _weights((small_prime_count + 1) * 2 * k) {
        for (size_t j = 0; j <= small_prime_count; ++j) {
            uint64_t s = j < small_prime_count ? small_primes[j] : e;
            _mods[j] = SmallModulus(s);
            uint64_t w = 1;
            for (size_t i = 0; i < _pieces; ++i) {
                _weights[j * _pieces + i] = uint32_t(w);
                w = (w << 32) % s;   // public
            }
        }
    }

    bool Sieve::passes(const Word* x, uint64_t* mod_e) const noexcept {
        bool ok = true;
        for (size_t j = 0; j <= small_prime_count; ++j) {
            const uint32_t* w = _weights.data() + j * _pieces;
            uint64_t sum = 0;
            for (size_t i = 0; i < _pieces; ++i) {
                uint64_t piece = uint32_t(x[i / 2] >> (32 * (i % 2)));
                sum += piece * w[i];
            }
            uint64_t r = _mods[j].reduce(sum);
            if (j < small_prime_count) {
                ok &= r != 0;   // a refusal is public
            } else {
                ok &= r != 1;
                *mod_e = r;
            }
        }
        return ok;
    }

    uint64_t small_pow(uint64_t a, uint64_t b, const SmallModulus& e) noexcept {
        uint64_t r = 1;
        for (int i = 63; i >= 0; --i) {
            r = e.reduce(r * r);
            if ((b >> i) & 1) {
                r = e.reduce(r * a);
            }
        }
        return r;
    }

    void inverse_of_e(Word* out, const Word* m, size_t km, uint64_t rm, const SmallModulus& e, Word* scratch) noexcept {
        uint64_t k = small_pow(e.s - rm, e.s - 2, e);
        Word* t = scratch;   // km + 1 words
        bn::mul_word(t, m, km, k);
        // + 1: k m + 1 < e m, no carry out of the top word
        Word carry = 1;
        for (size_t i = 0; i <= km; ++i) {
            WideWord x = WideWord(t[i]) + carry;
            t[i] = Word(x);
            carry = Word(x >> 64);
        }
        // exact division by the odd e: each quotient word is the word less
        // the borrow times e^-1 mod 2^64, the high half of its product
        // with e the next borrow
        Word inv = 1;
        for (int i = 0; i < 7; ++i) {
            inv *= 2 - e.s * inv;
        }
        Word borrow = 0;
        for (size_t i = 0; i <= km; ++i) {
            Word a = t[i];
            Word below = Word(((WideWord(a) - borrow) >> 64) & 1);
            Word v = a - borrow;
            Word q = v * inv;
            if (i < km) {
                out[i] = q;
            }
            borrow = Word((WideWord(q) * e.s) >> 64) + below;
        }
    }

    void shift_right_masked(Word* a, size_t k, Word mask) noexcept {
        for (size_t i = 0; i < k; ++i) {
            Word hi = i + 1 < k ? a[i + 1] : 0;
            Word shifted = (a[i] >> 1) | (hi << 63);
            a[i] = (shifted & mask) | (a[i] & ~mask);
        }
    }

    void gcd_consttime(Word* g, const Word* a, const Word* b, size_t k, Word* scratch) noexcept {
        Word* u = scratch;
        Word* v = scratch + k;
        bn::copy(u, a, k);
        bn::copy(v, b, k);
        Word shift = 0;
        for (size_t round = 0; round < 128 * k; ++round) {
            // both odd: the larger less the smaller, which is even
            Word both_odd = ct_bit_mask(u[0] & v[0] & 1);
            Word u_less = bn::less_mask(u, v, k);
            // g as the difference, taken from the larger: v - u where u < v
            bn::sub(g, v, u, k);
            bn::select(v, both_odd & u_less, g, v, k);
            bn::sub(g, u, v, k);
            bn::select(u, both_odd & ~u_less, g, u, k);
            // halve what is even; both even: a common factor of 2
            Word u_even = ct_bit_mask((u[0] & 1) ^ 1);
            Word v_even = ct_bit_mask((v[0] & 1) ^ 1);
            Word u_zero = bn::zero_mask(u, k);
            Word v_zero = bn::zero_mask(v, k);
            shift += (u_even & v_even & ~u_zero & ~v_zero) & 1;
            shift_right_masked(u, k, u_even & ~u_zero);
            shift_right_masked(v, k, v_even & ~v_zero);
        }
        // one of the two is zero, the other the odd part of the gcd
        for (size_t i = 0; i < k; ++i) {
            g[i] = u[i] | v[i];
        }
        // times 2^shift, in 64 k steps whatever shift is
        for (size_t i = 0; i < 64 * k; ++i) {
            Word on = ct_bit_mask(Word(i < shift));
            Word carry = 0;
            for (size_t j = 0; j < k; ++j) {
                Word shifted = (g[j] << 1) | carry;
                carry = g[j] >> 63;
                g[j] = (shifted & on) | (g[j] & ~on);
            }
        }
        bn::zero(scratch, 2 * k);
    }

    void div_consttime(Word* q, const Word* a, size_t ka, const Word* d, size_t kd, Word* scratch) noexcept {
        size_t kr = kd + 1;
        Word* r = scratch;
        Word* t = scratch + kr;
        bn::zero(r, kr);
        bn::zero(q, ka);
        bn::SecretWords<> dd(kr);   // zero when made, zeroed when it goes
        bn::copy(dd.data(), d, kd);
        for (size_t i = 64 * ka; i-- > 0;) {
            Word bit = (a[i / 64] >> (i % 64)) & 1;
            Word carry = bit;
            for (size_t j = 0; j < kr; ++j) {
                Word next = r[j] >> 63;
                r[j] = (r[j] << 1) | carry;
                carry = next;
            }
            Word below = bn::less_mask(r, dd.data(), kr);
            bn::sub(t, r, dd.data(), kr);
            bn::select(r, ~below, t, r, kr);
            q[i / 64] |= (~below & 1) << (i % 64);
        }
        bn::zero(scratch, 2 * kr);
    }

    uint64_t mod_small(const Word* a, size_t k, const SmallModulus& e) noexcept {
        uint64_t r = 0;
        for (size_t i = k; i-- > 0;) {
            r = e.reduce((r << 32) | (a[i] >> 32));
            r = e.reduce((r << 32) | (a[i] & 0xffffffffu));
        }
        return r;
    }
}
