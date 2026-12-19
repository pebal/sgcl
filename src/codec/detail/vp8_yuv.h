//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/codec/detail/simd.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

// Lossy WebP's planes of Y, U and V (4:2:0) as RGB: the chroma brought to
// the luma's resolution by the "fancy" upsampling and the colors of
// ITU-R BT.601 in its limited range, in integers. Each kernel has a plain
// loop and one of 128-bit vectors (NEON, SSE2), the same bytes bit for bit.
//
// The upsampling. A chroma sample lies at the center of its 2x2 luma
// pixels, so a luma pixel has its nearest chroma sample at distance
// (1/4, 1/4), and three more at (3/4, 1/4), (1/4, 3/4), (3/4, 3/4): the
// bilinear weights are (3/4·3/4, 1/4·3/4, 3/4·1/4, 1/4·1/4) = (9, 3, 3, 1)
// / 16, rounded to the nearest: (9a + 3b + 3c + d + 8) >> 4, where a is the
// nearest, b the horizontal neighbor, c the vertical, d the diagonal. At the
// picture's edges the missing neighbor is the edge sample itself. It is
// computed as the vertical blend v = 3·near + far (exact, 16 bits), then
// (3·v + v') >> 4 with v' the horizontal neighbor's blend and 8 added: the
// same number, no rounding between.
//
// The colors. BT.601 with Kr = 0.299, Kb = 0.114, Kg = 1 − Kr − Kb = 0.587;
// limited range: Y 16..235 (219 steps), Cb, Cr 16..240 (224 steps) about 128:
//   R = 255/219 (Y − 16) + 255/112 (1 − Kr) (Cr − 128)
//   G = 255/219 (Y − 16) − 255/112 (1 − Kb) Kb/Kg (Cb − 128) − 255/112 (1 − Kr) Kr/Kg (Cr − 128)
//   B = 255/219 (Y − 16) + 255/112 (1 − Kb) (Cb − 128)
// whose factors are kY = 1.1643836, kRV = 1.5960268, kGU = 0.3917623,
// kGV = 0.8129676, kBU = 2.0172321. In fixed point of 14 bits, rounded:
// 19077, 26149, 6419, 13320, 33050. A term T(x, c) = (x·c) >> 8 is x·k in
// units of 1/64; the constant of each channel is −64·(16 kY + 128 kRV) and
// so on, rounded, plus 32 for rounding the final >> 6 to the nearest:
//   R: −14267 + 32 = −14235,  G: +8677 + 32 = +8709,  B: −17717 + 32 = −17685
// and the channel is (sum >> 6), clamped to 0..255.
//
// Two of the constants are calibrated: R −14234 and G +8708, one unit of
// 1/64 from the derivation. RFC 6386 decodes to YUV and gives no conversion
// to RGB; the reference decoder (libwebp, what browsers show) is the only
// specification of it a user can check, and with the floor of each 14-bit
// term the rounding of the constants is a choice, not a consequence of
// BT.601. These two are that decoder's choice, found by its output (with the
// derived values 0.7% of the bytes of the 88 lossy files of
// libwebp-test-data are one off; with these none is), not its code.
namespace sgcl::inline v1::codec::detail::vp8 {
    inline constexpr int KY = 19077, KRV = 26149, KGU = 6419, KGV = 13320, KBU = 33050;
    inline constexpr int OR = -14234, OG = 8708, OB = -17685;

    SGCL_INLINE_HOT int term(int x, int c) noexcept {
        return (x * c) >> 8;
    }

    SGCL_INLINE_HOT uint8_t channel(int v) noexcept {
        return uint8_t(v < 0 ? 0 : (v >> 6) > 255 ? 255 : v >> 6);
    }

    // One row of chroma at the luma's width w: `near` the chroma row of
    // the luma row, `far` the one on the other side of it (the same row at
    // the picture's top and bottom); blend: scratch of (w + 1) / 2 + 2
    SGCL_API void upsample_row(const uint8_t* near, const uint8_t* far, uint8_t* out, uint32_t w, uint16_t* blend) noexcept;

    // n pixels of Y, U, V (full resolution) and alpha (none: opaque) as
    // ARGB words
    SGCL_API void yuv_to_argb(const uint8_t* y, const uint8_t* u, const uint8_t* v, const uint8_t* a, uint32_t* out, size_t n) noexcept;

    // The same colors written as the image's bytes, without the ARGB word
    // between: R, G, B (rgb8) or R, G, B, A (rgba8) of each pixel. The
    // channels are yuv_to_argb's (the same terms, the same clamps)
    inline void yuv_to_rgb_plain(const uint8_t* y, const uint8_t* u, const uint8_t* v, uint8_t* out, size_t n) noexcept {
        for (size_t i = 0; i < n; ++i) {
            const int ty = term(y[i], KY);
            out[3 * i] = channel(ty + term(v[i], KRV) + OR);
            out[3 * i + 1] = channel(ty - term(u[i], KGU) - term(v[i], KGV) + OG);
            out[3 * i + 2] = channel(ty + term(u[i], KBU) + OB);
        }
    }

    inline void yuv_to_rgba_plain(const uint8_t* y, const uint8_t* u, const uint8_t* v, const uint8_t* a, uint8_t* out, size_t n) noexcept {
        for (size_t i = 0; i < n; ++i) {
            const int ty = term(y[i], KY);
            out[4 * i] = channel(ty + term(v[i], KRV) + OR);
            out[4 * i + 1] = channel(ty - term(u[i], KGU) - term(v[i], KGV) + OG);
            out[4 * i + 2] = channel(ty + term(u[i], KBU) + OB);
            out[4 * i + 3] = a ? a[i] : 255;
        }
    }

#if defined(SGCL_CODEC_NEON)
    namespace yuv {
        // eight pixels' R, G, B as yuv_to_argb computes them
        SGCL_API uint8x8x3_t rgb8(const uint8_t* y, const uint8_t* u, const uint8_t* v) noexcept;
    }

    SGCL_API void yuv_to_rgb(const uint8_t* y, const uint8_t* u, const uint8_t* v, uint8_t* out, size_t n) noexcept;

    SGCL_API void yuv_to_rgba(const uint8_t* y, const uint8_t* u, const uint8_t* v, const uint8_t* a, uint8_t* out, size_t n) noexcept;
#elif defined(SGCL_CODEC_SSE2)
    namespace yuv {
        struct Rgb {
            __m128i r, g, b;   // eight bytes each, in the low halves
        };

        SGCL_API Rgb rgb8(const uint8_t* y, const uint8_t* u, const uint8_t* v) noexcept;
    }

    // Eight pixels a step; each pixel's three bytes written as a 32-bit
    // word R G B 0 at 3i (the fourth byte the next pixel's, written over
    // by it), so the last pixel of the row is left to the plain road
    SGCL_API void yuv_to_rgb(const uint8_t* y, const uint8_t* u, const uint8_t* v, uint8_t* out, size_t n) noexcept;

    SGCL_API void yuv_to_rgba(const uint8_t* y, const uint8_t* u, const uint8_t* v, const uint8_t* a, uint8_t* out, size_t n) noexcept;
#else
    SGCL_INLINE_HOT void yuv_to_rgb(const uint8_t* y, const uint8_t* u, const uint8_t* v, uint8_t* out, size_t n) noexcept {
        yuv_to_rgb_plain(y, u, v, out, n);
    }

    SGCL_INLINE_HOT void yuv_to_rgba(const uint8_t* y, const uint8_t* u, const uint8_t* v, const uint8_t* a, uint8_t* out, size_t n) noexcept {
        yuv_to_rgba_plain(y, u, v, a, out, n);
    }
#endif
}
