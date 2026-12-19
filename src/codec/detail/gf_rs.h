//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

// Reed–Solomon check words over GF(2^m), for the 2D symbologies other than
// QR (DataMatrix: GF(256) of x^8 + x^5 + x^3 + x^2 + 1; Aztec: GF(16),
// GF(64), GF(256), GF(1024), GF(4096)): the generator the product of
// (x - a^i) for i = 1..n, the check words the remainder of the data times
// x^n by it, highest first.
//
// And the decoding of every symbology's words, QR's and PDF417's too
// (rs_correct): the syndromes, the erasures' locator, Berlekamp–Massey on
// it, Chien's search for the roots and Forney's formula for the values,
// over any field with the members below (GaloisField; PrimeField929 for
// PDF417's GF(929)).
namespace sgcl::inline v1::codec::detail {
    class GaloisField {
    public:
        SGCL_API GaloisField(unsigned bits, unsigned polynomial);

        SGCL_INLINE_HOT unsigned multiply(unsigned a, unsigned b) const noexcept {
            return a && b ? _exp[_log[a] + _log[b]] : 0;
        }

        SGCL_INLINE_HOT unsigned power(unsigned i) const noexcept {
            return _exp[i % (_size - 1)];
        }

        // What reading needs beside: the field's arithmetic for the decoder
        // (rs_correct), addition and subtraction both XOR
        SGCL_INLINE_HOT unsigned add(unsigned a, unsigned b) const noexcept {
            return a ^ b;
        }

        SGCL_INLINE_HOT unsigned subtract(unsigned a, unsigned b) const noexcept {
            return a ^ b;
        }

        // a^-1, a non-zero
        SGCL_INLINE_HOT unsigned inverse(unsigned a) const noexcept {
            return _exp[(_size - 1) - _log[a]];
        }

        // n · a, the sum of n copies: a when n is odd, 0 when even
        SGCL_INLINE_HOT unsigned times(unsigned n, unsigned a) const noexcept {
            return (n & 1) ? a : 0;
        }

        // The elements less one: the order of the generator
        SGCL_INLINE_HOT unsigned order() const noexcept {
            return _size - 1;
        }

        // n check words of data
        SGCL_API std::vector<unsigned> check(const std::vector<unsigned>& data, size_t n) const;

    private:
        unsigned _size;
        std::vector<unsigned> _exp;
        std::vector<unsigned> _log;
    };

    // GF(929): PDF417's field, the integers mod 929, generator 3
    class PrimeField929 {
    public:
        static constexpr unsigned Prime = 929;

        SGCL_API PrimeField929();

        SGCL_INLINE_HOT unsigned add(unsigned a, unsigned b) const noexcept {
            return (a + b) % Prime;
        }

        SGCL_INLINE_HOT unsigned subtract(unsigned a, unsigned b) const noexcept {
            return (a + Prime - b) % Prime;
        }

        SGCL_INLINE_HOT unsigned multiply(unsigned a, unsigned b) const noexcept {
            return a && b ? _exp[_log[a] + _log[b]] : 0;
        }

        SGCL_INLINE_HOT unsigned inverse(unsigned a) const noexcept {
            return _exp[(Prime - 1) - _log[a]];
        }

        SGCL_INLINE_HOT unsigned power(unsigned i) const noexcept {
            return _exp[i % (Prime - 1)];
        }

        SGCL_INLINE_HOT unsigned times(unsigned n, unsigned a) const noexcept {
            return unsigned(uint64_t(n % Prime) * a % Prime);
        }

        SGCL_INLINE_HOT unsigned order() const noexcept {
            return Prime - 1;
        }

    private:
        std::vector<unsigned> _exp;
        std::vector<unsigned> _log;
    };

    // The fields reading uses, made at the first use and kept for the
    // process (tables, never freed)
    SGCL_API const GaloisField& gf_qr();

    SGCL_API const GaloisField& gf_datamatrix();

    // Aztec's field of words of `bits` (4 for the mode message, 6, 8, 10, 12)
    SGCL_API const GaloisField& gf_aztec(int bits);

    SGCL_API const PrimeField929& gf_pdf417();

    // Corrects a block in place: `words` the codewords highest power first,
    // the last `checks` of them the check words of a code whose generator
    // has the roots a^first .. a^(first + checks - 1); `erasures` the
    // positions (indexes into words) known to be wrong. At most `limit`
    // check words spent (2 errors + erasures <= limit; limit <= checks,
    // what a symbology keeps back for detection left out). The number of
    // words changed, or -1 when the block is past correction (or the result
    // would not be a codeword); a refused block is left as it was (the
    // corrections are tried on a copy). An unchanged block costs its
    // syndromes; the work is O(words × checks) at most.
    template<class Field>
    int rs_correct(const Field& f, std::vector<unsigned>& words, size_t checks, unsigned first, const std::vector<size_t>& erasures,
                   size_t limit) {
        const size_t n = words.size();
        if (checks == 0 || n == 0 || checks > n || n > f.order()) {
            return checks == 0 ? 0 : -1;
        }
        auto syndromes = [&](const std::vector<unsigned>& w, std::vector<unsigned>& s) {
            bool zero = true;
            for (size_t j = 0; j < checks; ++j) {
                const unsigned x = f.power(unsigned(first + j));
                unsigned v = 0;
                for (size_t i = 0; i < n; ++i) {
                    v = f.add(f.multiply(v, x), w[i]);
                }
                s[j] = v;
                zero &= v == 0;
            }
            return zero;
        };
        std::vector<unsigned> s(checks);
        if (syndromes(words, s)) {
            return 0;
        }
        if (erasures.size() > limit) {
            return -1;
        }
        // a position's locator: a^(n - 1 - position)
        auto locator = [&](size_t position) { return f.power(unsigned(n - 1 - position)); };
        // the erasures' locator, Gamma(x) = prod (1 - X x), lowest power first
        std::vector<unsigned> gamma(1, 1);
        for (size_t p : erasures) {
            if (p >= n) {
                return -1;
            }
            const unsigned x = locator(p);
            gamma.push_back(0);
            for (size_t i = gamma.size() - 1; i > 0; --i) {
                gamma[i] = f.subtract(gamma[i], f.multiply(gamma[i - 1], x));
            }
        }
        // Berlekamp–Massey from the erasures' locator
        const size_t e = erasures.size();
        std::vector<unsigned> lambda = gamma, b = gamma;
        size_t l = e;
        for (size_t k = e; k < checks; ++k) {
            unsigned delta = 0;
            for (size_t i = 0; i < lambda.size() && i <= k; ++i) {
                delta = f.add(delta, f.multiply(lambda[i], s[k - i]));
            }
            b.insert(b.begin(), 0u);   // b *= x
            if (delta == 0) {
                continue;
            }
            std::vector<unsigned> t = lambda;
            if (t.size() < b.size()) {
                t.resize(b.size(), 0);
            }
            for (size_t i = 0; i < b.size(); ++i) {
                t[i] = f.subtract(t[i], f.multiply(delta, b[i]));
            }
            if (2 * l <= k + e) {
                l = k + e + 1 - l;
                const unsigned inv = f.inverse(delta);
                b = lambda;
                for (auto& c : b) {
                    c = f.multiply(c, inv);
                }
            }
            lambda = std::move(t);
        }
        while (lambda.size() > 1 && lambda.back() == 0) {
            lambda.pop_back();
        }
        const size_t degree = lambda.size() - 1;
        if (degree != l || 2 * l - e > limit || degree == 0) {
            return -1;
        }
        // Chien: the positions whose locator's inverse is a root
        std::vector<size_t> positions;
        std::vector<unsigned> roots;
        for (size_t p = 0; p < n && positions.size() < degree; ++p) {
            const unsigned xinv = f.inverse(locator(p));
            unsigned v = 0;
            for (size_t i = degree + 1; i-- > 0;) {
                v = f.add(f.multiply(v, xinv), lambda[i]);
            }
            if (v == 0) {
                positions.push_back(p);
                roots.push_back(xinv);
            }
        }
        if (positions.size() != degree) {
            return -1;
        }
        // Omega(x) = S(x) Lambda(x) mod x^checks; Forney's values
        std::vector<unsigned> omega(checks, 0);
        for (size_t i = 0; i < checks; ++i) {
            for (size_t j = 0; j <= degree && j <= i; ++j) {
                omega[i] = f.add(omega[i], f.multiply(s[i - j], lambda[j]));
            }
        }
        std::vector<unsigned> trial = words;
        for (size_t k = 0; k < positions.size(); ++k) {
            const unsigned xinv = roots[k];
            unsigned num = 0;
            for (size_t i = checks; i-- > 0;) {
                num = f.add(f.multiply(num, xinv), omega[i]);
            }
            unsigned den = 0;   // Lambda'(xinv)
            for (size_t i = degree; i >= 1; --i) {
                den = f.add(f.multiply(den, xinv), f.times(unsigned(i), lambda[i]));
            }
            if (den == 0) {
                return -1;
            }
            // e = -X^(1 - first) Omega(X^-1) / Lambda'(X^-1), X = 1 / xinv
            const unsigned x = f.inverse(xinv);
            unsigned scale = 1;
            if (first == 0) {
                scale = x;
            } else {
                for (unsigned i = 1; i < first; ++i) {
                    scale = f.multiply(scale, xinv);
                }
            }
            const unsigned value = f.multiply(f.multiply(num, f.inverse(den)), scale);
            trial[positions[k]] = f.add(trial[positions[k]], value);   // r - (-e)
        }
        if (!syndromes(trial, s)) {
            return -1;
        }
        words.swap(trial);
        return int(positions.size());
    }
}
