//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/gf_rs.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/codec/detail/gf_rs.h>

#include <cstddef>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    GaloisField::GaloisField(unsigned bits, unsigned polynomial)
    : _size(1u << bits), _exp(2 * (1u << bits)), _log(1u << bits) {
        unsigned x = 1;
        for (unsigned i = 0; i < _size - 1; ++i) {
            _exp[i] = x;
            _log[x] = i;
            x <<= 1;
            if (x & _size) {
                x ^= polynomial;
            }
        }
        for (unsigned i = _size - 1; i < 2 * _size; ++i) {
            _exp[i] = _exp[i - (_size - 1)];
        }
    }

    auto GaloisField::check(const std::vector<unsigned>& data, size_t n) const -> std::vector<unsigned> {
        // the generator, its coefficients highest first, the leading 1 implied
        std::vector<unsigned> g(n + 1, 0);
        g[0] = 1;
        for (size_t i = 1; i <= n; ++i) {
            // g *= (x - a^i), - and + the same in characteristic 2
            const unsigned r = power(unsigned(i));
            for (size_t j = i; j > 0; --j) {
                g[j] = g[j] ^ multiply(g[j - 1], r);
            }
        }
        std::vector<unsigned> rem(n, 0);
        for (unsigned d : data) {
            const unsigned f = d ^ (n ? rem[0] : 0);
            for (size_t j = 0; j + 1 < n; ++j) {
                rem[j] = rem[j + 1] ^ multiply(f, g[j + 1]);
            }
            if (n) {
                rem[n - 1] = multiply(f, g[n]);
            }
        }
        return rem;
    }

    PrimeField929::PrimeField929()
    : _exp(2 * Prime), _log(Prime) {
        unsigned x = 1;
        for (unsigned i = 0; i < Prime - 1; ++i) {
            _exp[i] = x;
            _log[x] = i;
            x = x * 3 % Prime;
        }
        for (unsigned i = Prime - 1; i < 2 * Prime; ++i) {
            _exp[i] = _exp[i - (Prime - 1)];
        }
    }

    const GaloisField& gf_qr() {
        static const GaloisField f(8, 0x11D);
        return f;
    }

    const GaloisField& gf_datamatrix() {
        static const GaloisField f(8, 0x12D);
        return f;
    }

    const GaloisField& gf_aztec(int bits) {
        static const GaloisField f4(4, 0x13), f6(6, 0x43), f8(8, 0x12D), f10(10, 0x409), f12(12, 0x1069);
        switch (bits) {
            case 4: return f4;
            case 6: return f6;
            case 8: return f8;
            case 10: return f10;
            default: return f12;
        }
    }

    const PrimeField929& gf_pdf417() {
        static const PrimeField929 f;
        return f;
    }
}
