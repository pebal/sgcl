//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/ec_field.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/core/detail/bytes.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

// The arithmetic of RSA: numbers of any size as arrays of 64-bit words,
// least significant first, their width (the count of words) fixed by the
// modulus they belong to and never by their value. Montgomery
// multiplication modulo an odd number of k words, the modulus known only at
// run time (the n, p and q of a key), with R = 2^(64k).
//
// Constant time. Every function here but the ones named _vartime runs the
// same instructions and touches the same memory whatever the words hold:
// the one conditional step of an operation (the final subtraction of the
// modulus, a doubling's reduction) is a select through a mask made from a
// carry and passed through ct_barrier. What may depend on a number is its
// width, and the bit length of a modulus, which a key's encoding shows
// anyway. Exponentiation by a secret exponent goes four bits at a time,
// each window's power read from a table by reading every entry and keeping
// the one whose index matches through a mask. The _vartime functions are
// for values that are public (a public exponent, a signature, a
// ciphertext) or random and blinded (the inverse of the blinding factor).
namespace sgcl::inline v1::crypto::detail::bn {
    using Word = uint64_t;
    using WideWord = unsigned __int128;

    // --- storage -----------------------------------------------------------

    // How the words of a secret go back to the system after they were
    // zeroed: operator delete. A policy, so that a test can put a probe in
    // between (tests/crypto/rsa.cpp checks that every block a key frees is
    // zero)
    struct OperatorDelete {
        SGCL_INLINE_HOT static void release(void* p, size_t) noexcept {
            ::operator delete(p);
        }
    };

    // n words on the heap, zero when made, zeroed with stores the compiler
    // cannot drop when they go; move-only, a move leaves the source empty.
    // Every word of a private key and every scratch word of an operation on
    // one lives in one of these
    template<class Release = OperatorDelete>
    class SecretWords {
    public:
        SecretWords() noexcept = default;

        SGCL_INLINE_HOT explicit SecretWords(size_t n) noexcept
        : _p(n != 0 ? static_cast<Word*>(::operator new(n * sizeof(Word))) : nullptr), _n(n) {
            if (_p) {
                sgcl::detail::fill_bytes(_p, 0, n * sizeof(Word));
            }
        }

        SecretWords(const SecretWords&) = delete;
        SecretWords& operator=(const SecretWords&) = delete;

        SGCL_INLINE_HOT SecretWords(SecretWords&& o) noexcept
        : _p(std::exchange(o._p, nullptr)), _n(std::exchange(o._n, 0)) {
        }

        SGCL_INLINE_HOT SecretWords& operator=(SecretWords&& o) noexcept {
            if (this != &o) {
                _free();
                _p = std::exchange(o._p, nullptr);
                _n = std::exchange(o._n, 0);
            }
            return *this;
        }

        SGCL_INLINE_HOT ~SecretWords() {
            _free();
        }

        SGCL_INLINE_HOT Word* data() noexcept {
            return _p;
        }

        SGCL_INLINE_HOT const Word* data() const noexcept {
            return _p;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _n;
        }

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _p != nullptr;
        }

    private:
        Word* _p = nullptr;
        size_t _n = 0;

        SGCL_INLINE_HOT void _free() noexcept {
            if (_p) {
                secure_zero(_p, _n * sizeof(Word));
                Release::release(_p, _n * sizeof(Word));
                _p = nullptr;
                _n = 0;
            }
        }
    };

    // --- words -------------------------------------------------------------

    SGCL_INLINE_HOT size_t words_for_bytes(size_t n) noexcept {
        return (n + 7) / 8;
    }

    inline void zero(Word* r, size_t k) noexcept {
        for (size_t i = 0; i < k; ++i) {
            r[i] = 0;
        }
    }

    inline void copy(Word* r, const Word* a, size_t k) noexcept {
        for (size_t i = 0; i < k; ++i) {
            r[i] = a[i];
        }
    }

    // r = a + b over k words; the carry out
    inline Word add(Word* r, const Word* a, const Word* b, size_t k) noexcept {
        Word carry = 0;
        for (size_t i = 0; i < k; ++i) {
            WideWord t = WideWord(a[i]) + b[i] + carry;
            r[i] = Word(t);
            carry = Word(t >> 64);
        }
        return carry;
    }

    // r = a - b over k words; the borrow out
    inline Word sub(Word* r, const Word* a, const Word* b, size_t k) noexcept {
        Word borrow = 0;
        for (size_t i = 0; i < k; ++i) {
            WideWord t = WideWord(a[i]) - b[i] - borrow;
            r[i] = Word(t);
            borrow = Word(t >> 64) & 1;
        }
        return borrow;
    }

    // r = mask ? a : b, word by word (mask all ones or zero)
    inline void select(Word* r, Word mask, const Word* a, const Word* b, size_t k) noexcept {
        for (size_t i = 0; i < k; ++i) {
            r[i] = (a[i] & mask) | (b[i] & ~mask);
        }
    }

    // All ones when a < b
    SGCL_API Word less_mask(const Word* a, const Word* b, size_t k) noexcept;

    // All ones when a == b
    SGCL_API Word equal_mask(const Word* a, const Word* b, size_t k) noexcept;

    // All ones when a is 0
    SGCL_API Word zero_mask(const Word* a, size_t k) noexcept;

    // All ones when a is 1
    SGCL_API Word one_mask(const Word* a, size_t k) noexcept;

    // The bit length of a public number (a modulus, an exponent)
    SGCL_API size_t bit_length(const Word* a, size_t k) noexcept;

    // n big-endian bytes into k words (n <= 8k), zeros above them
    SGCL_API void from_be(Word* r, size_t k, const unsigned char* p, size_t n) noexcept;

    // The low n bytes of k words, big-endian (zeros in front when n > 8k)
    inline void to_be(unsigned char* p, size_t n, const Word* a, size_t k) noexcept {
        for (size_t i = 0; i < n; ++i) {
            size_t bit = 8 * (n - 1 - i);
            p[i] = bit / 64 < k ? static_cast<unsigned char>(a[bit / 64] >> (bit % 64)) : 0;
        }
    }

    // r = a * b, ka + kb words; r aliases neither
    inline void mul(Word* r, const Word* a, size_t ka, const Word* b, size_t kb) noexcept {
        zero(r, ka + kb);
        for (size_t i = 0; i < kb; ++i) {
            Word c = 0;
            Word bi = b[i];
            for (size_t j = 0; j < ka; ++j) {
                WideWord x = WideWord(a[j]) * bi + r[i + j] + c;
                r[i + j] = Word(x);
                c = Word(x >> 64);
            }
            r[i + ka] = c;
        }
    }

    // r = a * w for one word w, k + 1 words
    SGCL_API void mul_word(Word* r, const Word* a, size_t k, Word w) noexcept;

    // x mod m for any m > 0 of k words, x of kx words: one bit of x at a
    // time from the top, r doubled with the bit and reduced once (r < m
    // keeps 2r + 1 < 2m). For the checks of a key, whose moduli p - 1 and
    // q - 1 are even and have no Montgomery form: 64 kx steps of one pass
    // over k words each. The doubled r and the doubled r minus m are both
    // kept, in r and t, and the next step reads the one the last step chose
    // through a mask, so a step is a single pass with no copy (a third of
    // the time of a shift, a subtraction and a select done apart)
    inline void reduce(Word* r, const Word* x, size_t kx, const Word* m, size_t k, Word* t) noexcept {
        zero(r, k);
        zero(t, k);
        Word use_t = 0;   // all ones when the value is t's
        for (size_t i = 64 * kx; i-- > 0;) {
            Word in = (x[i / 64] >> (i % 64)) & 1;
            Word borrow = 0;
            for (size_t j = 0; j < k; ++j) {
                const Word w = (r[j] & ~use_t) | (t[j] & use_t);
                const Word doubled = w << 1 | in;
                in = w >> 63;
                const WideWord d = WideWord(doubled) - m[j] - borrow;
                r[j] = doubled;
                t[j] = Word(d);
                borrow = Word(d >> 64) & 1;
            }
            // the doubled value (with its carry) not below m: the difference
            use_t = ct_bit_mask((borrow & ~in & 1) ^ 1);
        }
        select(r, use_t, t, r, k);
    }

    // --- Montgomery ----------------------------------------------------------

    // A modulus m, odd, of k words, with what Montgomery multiplication
    // needs: -m^-1 mod 2^64, R^2 mod m (what takes a number into the form)
    // and R^3 mod m (what takes a number of 2k words, below m R, into the
    // form through one reduction). A view: the words live in the key
    struct Modulus {
        const Word* m = nullptr;
        const Word* rr = nullptr;
        const Word* rrr = nullptr;
        Word m0inv = 0;
        size_t k = 0;
    };

    // -m0^-1 mod 2^64 for an odd m0, by Newton's iteration (each step
    // doubles the bits that are right)
    SGCL_API Word mont_m0inv(Word m0) noexcept;

    // Words of scratch the functions below take, for a modulus of k words
    SGCL_INLINE_HOT size_t mul_scratch(size_t k) noexcept {
        return 3 * k + 2;
    }

    // r = t - m when t (k words and a top word hi, t < 2m) is at least m,
    // r = t otherwise; r may be t
    SGCL_INLINE_HOT void reduce_once(Word* r, const Word* t, Word hi, const Word* m, size_t k, Word* u) noexcept {
        Word borrow = sub(u, t, m, k);
        Word keep = ct_bit_mask(borrow & ~hi & 1);
        select(r, keep, t, u, k);
    }

    // A sum of products of words in three words, what the product scanning
    // below adds each column into
    struct Accumulator {
        Word a0 = 0;
        Word a1 = 0;
        Word a2 = 0;

        SGCL_INLINE_HOT void add(Word x, Word y) noexcept {
            WideWord p = WideWord(x) * y;
            WideWord s = (WideWord(a1) << 64 | a0) + p;
            a2 += Word(s < p);
            a0 = Word(s);
            a1 = Word(s >> 64);
        }

        // 2^i times o added (i = 0 or 1), o emptied
        void take(Accumulator& o, unsigned i) noexcept {
            Word b0 = o.a0 << i;
            Word b1 = o.a1 << i | (i != 0 ? o.a0 >> 63 : 0);
            Word b2 = o.a2 << i | (i != 0 ? o.a1 >> 63 : 0);
            WideWord b = WideWord(b1) << 64 | b0;
            WideWord s = (WideWord(a1) << 64 | a0) + b;
            a2 += b2 + Word(s < b);
            a0 = Word(s);
            a1 = Word(s >> 64);
            o = Accumulator();
        }

        // The lowest word out, the rest moved down
        SGCL_INLINE_HOT Word shift() noexcept {
            Word w = a0;
            a0 = a1;
            a1 = a2;
            a2 = 0;
            return w;
        }
    };

    // r = a b / R mod m, a and b below m: Montgomery's product in product
    // scanning, a column of the product at a time, the reduction's quotient
    // word of the column found as soon as its low word is known (the finely
    // integrated form of Koç, Acar and Kaliski, 1996). The products of a
    // and b and those of the quotients and m go into two accumulators, two
    // chains of carries the processor runs side by side (measured on an
    // Apple M2: a sixth faster than one chain, a third faster than the
    // operand-scanning CIOS at 16 words). r may be a or b. t:
    // mul_scratch(k) words
    inline void mont_mul(Word* r, const Word* a, const Word* b, const Modulus& mod, Word* t) noexcept {
        const size_t k = mod.k;
        const Word* m = mod.m;
        Word* q = t;          // k: the quotient words
        Word* w = q + k;      // k + 1: the result before its last reduction
        Word* u = w + k + 1;  // k
        Accumulator ab;
        Accumulator qm;
        for (size_t i = 0; i < k; ++i) {
            for (size_t j = 0; j < i; ++j) {
                ab.add(a[j], b[i - j]);
                qm.add(q[j], m[i - j]);
            }
            ab.take(qm, 0);
            ab.add(a[i], b[0]);
            q[i] = ab.a0 * mod.m0inv;
            ab.add(q[i], m[0]);
            ab.shift();
        }
        for (size_t i = k; i < 2 * k - 1; ++i) {
            for (size_t j = i - k + 1; j < k; ++j) {
                ab.add(a[j], b[i - j]);
                qm.add(q[j], m[i - j]);
            }
            ab.take(qm, 0);
            w[i - k] = ab.shift();
        }
        w[k - 1] = ab.shift();
        w[k] = ab.a0;
        reduce_once(r, w, w[k], m, k, u);
    }

    // r = t / R mod m for t of 2k words below m R (Montgomery's reduction,
    // a word at a time); t is used up. r: k words, not in t
    SGCL_API void redc(Word* r, Word* t, const Modulus& mod) noexcept;

    // r = a^2 / R mod m, as mont_mul but each cross product a[j] a[i - j]
    // of a column made once and doubled, the square of the middle word
    // added: k (k + 1) / 2 products of a against mont_mul's k^2. t:
    // mul_scratch(k) words
    SGCL_API void mont_sqr(Word* r, const Word* a, const Modulus& mod, Word* t) noexcept;

    // r = (a - b) mod m for a, b below m
    SGCL_API void mod_sub(Word* r, const Word* a, const Word* b, const Word* m, size_t k) noexcept;

    // x doubled modulo m (x below m); u: k words of scratch
    SGCL_INLINE_HOT void mod_double(Word* x, const Word* m, size_t k, Word* u) noexcept {
        Word carry = add(x, x, x, k);
        reduce_once(x, x, carry, m, k, u);
    }

    // R^2 and R^3 mod m for the modulus m of k words (odd, above 1). R mod
    // m by doubling the top power of two below m up to 2^(64k); then, with
    // 64k = t 2^j (t odd), t more doublings give 2^t R, the Montgomery form
    // of 2^t, and j Montgomery squarings give the form of 2^(t 2^j) = R,
    // which is R^2. Constant time but for the count of the first
    // doublings, which is the bit length of m. rrr may be null (a public
    // key, which never needs R^3). scratch: 3k + 2 words
    SGCL_API void mont_constants(Word* rr, Word* rrr, const Word* m, size_t k, Word m0inv, Word* scratch) noexcept;

    // a (below m) into the Montgomery form a R mod m, and back
    SGCL_INLINE_HOT void to_mont(Word* r, const Word* a, const Modulus& mod, Word* t) noexcept {
        mont_mul(r, a, mod.rr, mod, t);
    }

    SGCL_INLINE_HOT void from_mont(Word* r, const Word* a, const Modulus& mod, Word* t) noexcept {
        Word* one = t + mul_scratch(mod.k);
        zero(one, mod.k);
        one[0] = 1;
        mont_mul(r, a, one, mod, t);
    }

    // x of kx words (kx <= 2k, x below m R) into the Montgomery form of
    // x mod m: one reduction (x / R) and a product with R^3. How a number
    // of the size of n reaches the primes p and q of CRT. r may be x.
    // t: reduce_scratch(k) words
    SGCL_API void reduce_to_mont(Word* r, const Word* x, size_t kx, const Modulus& mod, Word* t) noexcept;

    // Words of scratch for reduce_to_mont
    SGCL_INLINE_HOT size_t reduce_scratch(size_t k) noexcept {
        return mul_scratch(k) + k;
    }

    // Words of scratch for mont_pow
    SGCL_INLINE_HOT size_t pow_scratch(size_t k) noexcept {
        return 18 * k + mul_scratch(k) + k;
    }

    // r = a^e mod m in Montgomery form (a and r too), e of ebits bits in
    // words, a secret: a window of four bits, 16 powers of a in a table,
    // each window's power read by scanning the whole table through masks.
    // The count of squarings and products depends on ebits alone. r may be
    // a. scratch: pow_scratch(k) words
    SGCL_API void mont_pow(Word* r, const Word* a, const Word* e, size_t ebits, const Modulus& mod, Word* scratch) noexcept;

    // r = a^e mod m in Montgomery form for a public exponent e (e >= 1):
    // square and multiply over e's bits, which may be seen. r may be a.
    // scratch: mul_scratch(k) + k words
    SGCL_API void mont_pow_public(Word* r, const Word* a, uint64_t e, const Modulus& mod, Word* scratch) noexcept;

    // --- the one variable-time inverse --------------------------------------

    // Words of scratch for inverse_vartime
    SGCL_INLINE_HOT size_t inverse_scratch(size_t k) noexcept {
        return 6 * (k + 1);
    }

    // r = a^-1 mod n for an odd n of k words and a in [1, n); false when a
    // and n share a factor. Its time depends on a and n: it is called only
    // on a product of the blinding factor with another random number (the
    // inverse of that product, times the other number, is the inverse of
    // the factor), so what it shows is a random number no one else knows.
    //
    // The binary extended GCD, 31 of its steps at a time on 64-bit
    // approximations of the two numbers (their top 33 bits and low 31
    // bits), as Pornin's "Optimized Binary GCD for Modular Inversion"
    // (2020) has it: the steps give a matrix of small factors f, g applied
    // to the whole numbers once per round, the coefficients kept modulo n
    // with the division by 2^31 of each round done as a Montgomery
    // reduction of 31 bits (so that a = u y and b = v y mod n hold
    // throughout). About 2 log2(n) / 31 rounds of a few passes over k
    // words, against the bit-at-a-time algorithm's 2 log2(n) passes
    SGCL_API bool inverse_vartime(Word* r, const Word* y, const Word* n, size_t k, Word* scratch) noexcept;
}
