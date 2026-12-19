//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/jpeg_idct_scaled.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/simd.h>
#include <src/codec/detail/jpeg_idct_scaled.h>

#include <cmath>
#include <cstdint>

namespace sgcl::inline v1::codec::detail {
    const ScaledIdctTables& scaled_idct_tables() noexcept {
        static const ScaledIdctTables t = [] {
            ScaledIdctTables r{};
            const double pi = 3.14159265358979323846;
            for (int i = 0; i < 4; ++i) {
                const int n = 1 << i, m = 8 / n;
                for (int x = 0; x < n; ++x) {
                    for (int u = 0; u < 8; ++u) {
                        double mean = 0;
                        for (int j = 0; j < m; ++j) {
                            mean += std::cos((2 * (m * x + j) + 1) * u * pi / 16);
                        }
                        const double c = (u == 0 ? 1.0 / std::sqrt(2.0) : 1.0) / 2.0 * mean / m;
                        r.k[i][x][u] = int32_t(std::lround(c * 8192.0));
                    }
                }
            }
            return r;
        }();
        return t;
    }

#if (SGCL_CODEC_NEON)
    const ScaledIdctFloats& scaled_idct_floats() noexcept {
        static const ScaledIdctFloats t = [] {
            ScaledIdctFloats r{};
            const double pi = 3.14159265358979323846;
            for (int i = 0; i < 4; ++i) {
                const int n = 1 << i, m = 8 / n;
                for (int x = 0; x < n; ++x) {
                    for (int u = 0; u < 8; ++u) {
                        double mean = 0;
                        for (int j = 0; j < m; ++j) {
                            mean += std::cos((2 * (m * x + j) + 1) * u * pi / 16);
                        }
                        r.k[i][x][u] = float((u == 0 ? 1.0 / std::sqrt(2.0) : 1.0) / 2.0 * mean / m);
                        if (x < 4) {
                            r.kt[i][u][x] = r.k[i][x][u];
                        }
                    }
                }
            }
            return r;
        }();
        return t;
    }
#endif
}
