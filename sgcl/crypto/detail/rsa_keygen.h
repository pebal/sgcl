//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/ec_field.h>
#include <sgcl/crypto/detail/rsa_math.h>
#include <sgcl/crypto/random.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

// The primes of a new RSA key and what is derived from them, every value a
// secret handled with the constant-time arithmetic of rsa_math.h.
//
// A prime is drawn as FIPS 186-5 draws it: fresh random bits for
// every candidate, the top two set (so that the product of two has exactly
// the bits asked for) and the lowest; trial division by the odd primes
// below 2048 and by e (a candidate p with p = 1 mod e is refused: e must
// be prime to p - 1); then Miller-Rabin with random bases. What a refused
// candidate shows by the time it took does not matter: it is thrown away.
// The trial division of the one that is kept runs in the same time as any
// other (products and a Barrett reduction, no division instruction, whose
// time depends on its operands on some processors). Miller-Rabin shows how
// many times 2 divides p - 1 (the count of its squarings), a few low bits
// of p on average, as other implementations do.
//
// From p and q: dP = e^-1 mod (p - 1) and dQ = e^-1 mod (q - 1) without an
// extended Euclid over a secret (whose steps depend on it): for the prime
// e and an m that e does not divide, k = -m^-1 mod e is a small number
// (Fermat's inverse modulo e, in words of 64 bits), and 1 + k m is then a
// multiple of e whose quotient (an exact division by multiplication with
// e^-1 mod 2^64) is the inverse; d = e^-1 mod (p - 1)(q - 1) the same way;
// qInv = q^(p - 2) mod p.
namespace sgcl::inline v1::crypto::detail::rsa_keygen {
    using bn::Word;
    using bn::WideWord;

    // The odd primes below 2048
    consteval size_t count_small_primes() {
        size_t c = 0;
        for (unsigned n = 3; n < 2048; n += 2) {
            bool prime = true;
            for (unsigned d = 3; d * d <= n; d += 2) {
                if (n % d == 0) {
                    prime = false;
                    break;
                }
            }
            c += prime;
        }
        return c;
    }

    inline constexpr size_t small_prime_count = count_small_primes();

    consteval std::array<uint32_t, small_prime_count> make_small_primes() {
        std::array<uint32_t, small_prime_count> a{};
        size_t c = 0;
        for (unsigned n = 3; n < 2048; n += 2) {
            bool prime = true;
            for (unsigned d = 3; d * d <= n; d += 2) {
                if (n % d == 0) {
                    prime = false;
                    break;
                }
            }
            if (prime) {
                a[c++] = n;
            }
        }
        return a;
    }

    // computed once, in the library (src/crypto/detail/rsa_keygen.cpp), not in
    // every program's compilation
    SGCL_API extern const std::array<uint32_t, small_prime_count> small_primes;

    // x mod s for a small public s (odd, above 2) and any x of 64 bits:
    // Barrett's quotient from mu = floor(2^64 / s), then one correction
    // through a mask; no division instruction
    struct SmallModulus {
        uint64_t s = 0;
        uint64_t mu = 0;

        SGCL_INLINE_HOT explicit SmallModulus(uint64_t v = 3) noexcept
        : s(v), mu(uint64_t(~uint64_t(0) / v)) {
        }

        SGCL_INLINE_HOT uint64_t reduce(uint64_t x) const noexcept {
            uint64_t q = uint64_t((WideWord(x) * mu) >> 64);
            uint64_t r = x - q * s;
            uint64_t over = ct_bit_mask(uint64_t(((WideWord(r) - s) >> 64) & 1) ^ 1);
            return r - (s & over);
        }
    };

    // The residues of candidates of k words modulo the small primes and e:
    // each candidate's 32-bit pieces times 2^(32 i) mod s, summed (below
    // 2^58 for keys up to 16384 bits) and reduced once
    class Sieve {
    public:
        SGCL_API Sieve(size_t k, uint64_t e) noexcept;

        // Whether the candidate has no small factor and is not 1 mod e;
        // its residue mod e in *mod_e
        SGCL_API bool passes(const Word* x, uint64_t* mod_e) const noexcept;

        SGCL_INLINE_HOT const SmallModulus& e() const noexcept {
            return _mods[small_prime_count];
        }

    private:
        size_t _pieces;
        std::vector<uint32_t> _weights;   // public: powers of two modulo public numbers
        std::array<SmallModulus, small_prime_count + 1> _mods;
    };

    // Miller-Rabin rounds for a candidate that passed the sieve: a
    // composite passes one with probability at most 1/4 whatever it is, a
    // random candidate of a thousand bits and more with far less
    // (Damgård, Landrock and Pomerance, 1993)
    inline constexpr int miller_rabin_rounds = 16;

    // Whether w (odd, k words, its top two bits set) passes Miller-Rabin
    // with random bases. scratch: many words, see the caller
    template<class Release>
    bool probably_prime(const Word* w, size_t k) noexcept {
        using namespace bn;
        SecretWords<Release> s(8 * k + 2 + pow_scratch(k) + reduce_scratch(k));
        Word* rr = s.data();
        Word* rrr = rr + k;
        Word* m = rrr + k;      // (w - 1) / 2^a
        Word* b = m + k;
        Word* z = b + k;
        Word* one = z + k;
        Word* minus_one = one + k;
        Word* zero_w = minus_one + k;
        Word* scratch = zero_w + k + 2;
        Word m0inv = mont_m0inv(w[0]);
        mont_constants(rr, rrr, w, k, m0inv, scratch);
        Modulus mod{w, rr, rrr, m0inv, k};
        // w - 1 = 2^a m
        copy(m, w, k);
        m[0] ^= 1;
        size_t a = 0;
        while (((m[a / 64] >> (a % 64)) & 1) == 0) {
            ++a;
        }
        for (size_t i = 0; i < k; ++i) {
            size_t from = i + a / 64;
            size_t sh = a % 64;
            Word lo = from < k ? m[from] >> sh : 0;
            Word hi = sh != 0 && from + 1 < k ? m[from + 1] << (64 - sh) : 0;
            m[i] = lo | hi;
        }
        // 1 and -1 in the form
        zero(zero_w, k);
        zero(b, k);
        b[0] = 1;
        to_mont(one, b, mod, scratch);
        mod_sub(minus_one, zero_w, one, w, k);
        size_t bits = bit_length(w, k);
        for (int round = 0; round < miller_rabin_rounds; ++round) {
            // a base in [2, w - 2]: random below 2^(bits - 1)
            for (;;) {
                random::fill(span<byte>(reinterpret_cast<byte*>(b), k * sizeof(Word)));
                for (size_t i = 0; i < k; ++i) {
                    size_t lo = 64 * i;
                    if (lo >= bits - 1) {
                        b[i] = 0;
                    } else if (bits - 1 - lo < 64) {
                        b[i] &= (Word(1) << (bits - 1 - lo)) - 1;
                    }
                }
                Word big = 0;
                for (size_t i = 1; i < k; ++i) {
                    big |= b[i];
                }
                if (big != 0 || b[0] >= 2) {
                    break;
                }
            }
            to_mont(z, b, mod, scratch);
            mont_pow(z, z, m, 64 * k, mod, scratch);
            if (equal_mask(z, one, k) != 0 || equal_mask(z, minus_one, k) != 0) {
                continue;
            }
            bool witness = true;
            for (size_t j = 1; j < a; ++j) {
                mont_sqr(z, z, mod, scratch);
                if (equal_mask(z, minus_one, k) != 0) {
                    witness = false;
                    break;
                }
                if (equal_mask(z, one, k) != 0) {
                    break;
                }
            }
            if (witness) {
                return false;
            }
        }
        return true;
    }

    // A random prime of bits bits (k = ceil(bits / 64) words) into p, with
    // p mod e in *mod_e
    template<class Release>
    void random_prime(Word* p, size_t bits, const Sieve& sieve, uint64_t* mod_e) noexcept {
        size_t k = (bits + 63) / 64;
        for (;;) {
            random::fill(span<byte>(reinterpret_cast<byte*>(p), k * sizeof(Word)));
            size_t top = bits - 64 * (k - 1);   // bits in the top word, 1..64
            if (top < 64) {
                p[k - 1] &= (Word(1) << top) - 1;
            }
            // the top two bits and the lowest
            p[k - 1] |= Word(1) << (top - 1);
            if (top >= 2) {
                p[k - 1] |= Word(1) << (top - 2);
            } else {
                p[k - 2] |= Word(1) << 63;
            }
            p[0] |= 1;
            if (!sieve.passes(p, mod_e)) {
                continue;
            }
            if (probably_prime<Release>(p, k)) {
                return;
            }
        }
    }

    // a^b mod e for small numbers (a < e < 2^32), the exponent public
    SGCL_API uint64_t small_pow(uint64_t a, uint64_t b, const SmallModulus& e) noexcept;

    // e^-1 mod m for m of km words, e prime and m mod e = rm (not 0):
    // k = (e - rm)^(e - 2) mod e = -m^-1 mod e, then (1 + k m) / e, which
    // is exact; below m. out: km words. scratch: km + 1 words
    SGCL_API void inverse_of_e(Word* out, const Word* m, size_t km, uint64_t rm, const SmallModulus& e, Word* scratch) noexcept;

    // a shifted right by one bit where mask is all ones, left as it is
    // where it is zero (k words)
    SGCL_API void shift_right_masked(Word* a, size_t k, Word mask) noexcept;

    // gcd(a, b) of two numbers of k words, not both zero, into g (k words),
    // in a time that depends on k alone (Stein's algorithm with every step
    // done under masks, 128 k rounds: each takes a bit off u or v, or
    // both). a and b are secrets (p - 1 and q - 1). scratch: 2k words
    SGCL_API void gcd_consttime(Word* g, const Word* a, const Word* b, size_t k, Word* scratch) noexcept;

    // q = a / d, exactly or not, for a of ka words and d (nonzero) of kd
    // words, bit by bit from the top in 64 ka steps: the remainder shifted
    // in and d taken off under a mask. q: ka words. scratch: 2 (kd + 1)
    SGCL_API void div_consttime(Word* q, const Word* a, size_t ka, const Word* d, size_t kd, Word* scratch) noexcept;

    // a mod e for a of k words (e below 2^32), in 32-bit steps from the top
    SGCL_API uint64_t mod_small(const Word* a, size_t k, const SmallModulus& e) noexcept;
}
