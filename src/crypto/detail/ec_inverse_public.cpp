//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/ec_inverse_public.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/ec_inverse_public.h>

#include <cstdint>

namespace sgcl::inline v1::crypto::detail {
    namespace ec_inverse {
        int64_t divsteps_62(int64_t eta, uint64_t f, uint64_t g, Matrix& t) noexcept {
            uint64_t u = 1, v = 0, q = 0, r = 1;
            int i = 62;
            for (;;) {
                // the zero bits of g, at most the steps left: each halves g
                // and doubles f's row
                const int zeros = __builtin_ctzll(g | (~uint64_t(0) << i));
                g >>= zeros;
                u <<= zeros;
                v <<= zeros;
                eta -= zeros;
                i -= zeros;
                if (i == 0) {
                    break;
                }
                // g odd: with delta > 0 (eta < 0) f and g swap, g negated
                uint64_t w;
                if (eta < 0) {
                    eta = -eta;
                    uint64_t x = f;
                    f = g;
                    g = 0 - x;
                    x = u;
                    u = q;
                    q = 0 - x;
                    x = v;
                    v = r;
                    r = 0 - x;
                    // up to min(eta + 1, i, 6) low bits of g cleared at once
                    const int limit = int(eta) + 1 > i ? i : int(eta) + 1;
                    const uint64_t m = (~uint64_t(0) >> (64 - limit)) & 63;
                    w = (f * g * (f * f - 2)) & m;
                } else {
                    const int limit = int(eta) + 1 > i ? i : int(eta) + 1;
                    const uint64_t m = (~uint64_t(0) >> (64 - limit)) & 15;
                    w = f + (((f + 1) & 4) << 1);   // f^-1 modulo 16
                    w = (0 - w * g) & m;
                }
                g += f * w;
                q += u * w;
                r += v * w;
            }
            t = Matrix{int64_t(u), int64_t(v), int64_t(q), int64_t(r)};
            return eta;
        }
    }
}
