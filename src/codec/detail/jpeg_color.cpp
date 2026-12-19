//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/jpeg_color.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/simd.h>
#include <src/codec/detail/jpeg_color.h>

#include <cstdint>
#include <cstdlib>

namespace sgcl::inline v1::codec::detail {
    namespace upsample {
        void h2v2(const uint8_t* row, const uint8_t* near, uint8_t* out, size_t n) noexcept {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
            // the first input's left neighbour is itself: the plain road; the
            // vector one from the second while a whole step fits
            if (n >= 10) {
                h2v2_span(row, near, out, n, 0, 1);
                const size_t done = h2v2_vector(row, near, out, n);
                h2v2_span(row, near, out, n, done, n);
                return;
            }
#endif
            h2v2_plain(row, near, out, n);
        }

        void box(const uint8_t* in, uint8_t* out, size_t n, unsigned h) noexcept {
            for (size_t i = 0; i < n; ++i) {
                for (unsigned k = 0; k < h; ++k) {
                    out[i * h + k] = in[i];
                }
            }
        }
    }

    namespace {
        // A real weight on 16 fractional bits, rounded to the nearest
        constexpr int32_t fixed16(double x) noexcept {
            return int32_t(x * 65536 + 0.5);
        }

        // JFIF 1.02 (T.871): R = Y + 1.402 (Cr − 128),
        // G = Y − 0.34414 (Cb − 128) − 0.71414 (Cr − 128), B = Y + 1.772 (Cb − 128)
        constexpr int32_t RedCr = fixed16(1.40200), BlueCb = fixed16(1.77200);
        constexpr int32_t GreenCb = fixed16(0.34414), GreenCr = fixed16(0.71414);
        constexpr int32_t HalfUnit = 1 << 15;
        static_assert(RedCr == 91881 && BlueCb == 116130 && GreenCb == 22554 && GreenCr == 46802);
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
        // the vector road's 16-bit forms of the same weights (less 1 or 2 whole units)
        static_assert(ycc::Red == RedCr - 65536 && ycc::Blue == BlueCb - 2 * 65536 && ycc::GreenB == -GreenCb && ycc::GreenR == 65536 - GreenCr);
#endif
    }

    // The terms of each Cb and Cr: red and blue rounded on their own (to the
    // nearest, a half up: floor after adding a half); green's two terms kept
    // whole, the half in the Cb one, so that their sum is rounded once by the
    // caller's >> 16
    YccTables::YccTables() noexcept {
        for (int i = 0; i < 256; ++i) {
            const int32_t c = i - 128;
            cr_r[size_t(i)] = (RedCr * c + HalfUnit) >> 16;
            cb_b[size_t(i)] = (BlueCb * c + HalfUnit) >> 16;
            cb_g[size_t(i)] = HalfUnit - GreenCb * c;
            cr_g[size_t(i)] = -GreenCr * c;
        }
    }
}
