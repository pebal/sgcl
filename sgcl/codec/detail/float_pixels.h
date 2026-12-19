//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/detail/simd.h>
#include <sgcl/core/detail/half.h>
#include <sgcl/core/detail/os.h>

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

// The float formats' pieces: IEEE 754 binary16 to binary32 and back, and the
// sRGB curve of IEC 61966-2-1 between the integer formats' encoded values
// and the float formats' linear light.
namespace sgcl::inline v1::codec::detail {
    // binary16 to float and back: core's conversions (core/float16.h,
    // DESIGN 611), the processor's FCVT on arm64 and the bits elsewhere;
    // the portable forms kept by name for the tests and the SSE2 paths
    SGCL_INLINE_HOT float half_to_float_portable(uint16_t h) noexcept {
        return sgcl::detail::binary16_to_float_portable(h);
    }

    SGCL_INLINE_HOT uint16_t float_to_half_portable(float f) noexcept {
        return sgcl::detail::float_to_binary16_portable(f);
    }

#if SGCL_CODEC_NEON
    SGCL_INLINE_HOT float half_to_float(uint16_t h) noexcept {
        return sgcl::detail::binary16_to_float(h);
    }

    SGCL_INLINE_HOT uint16_t float_to_half(float f) noexcept {
        return sgcl::detail::float_to_binary16(f);
    }
#else
    SGCL_INLINE_HOT float half_to_float(uint16_t h) noexcept {
        return half_to_float_portable(h);
    }

    SGCL_INLINE_HOT uint16_t float_to_half(float f) noexcept {
        return float_to_half_portable(f);
    }
#endif

    // The sRGB curve in double: encoded value (0..1) to linear light and back
    SGCL_INLINE_HOT double srgb_to_linear(double v) noexcept {
        return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    }

    SGCL_INLINE_HOT double linear_to_srgb(double v) noexcept {
        return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
    }

    // The tables of 8-bit sRGB: each value's light, and the way back. The
    // way back is exact: the 8-bit value of a light v is the one whose
    // interval of the curve holds it, the count of the 255 thresholds
    // (the light of k − ½, k = 1..255) at or below v. `coarse` gives the
    // count at the bottom of v's bucket — the float's exponent and the top
    // 8 bits of its mantissa, from 2^-13 (below it, 0: the first threshold
    // is 1.5e-4) to 1 — and one comparison adds the threshold that may lie
    // inside: no bucket is wider than the narrowest interval of the curve
    // (the tests check it).
    struct Srgb8Tables {
        static constexpr uint32_t Base = 114u << 23;   // the bits of 2^-13
        static constexpr size_t Buckets = (((127u << 23) - Base) >> 15) + 2;

        float to_linear[256];
        float thresholds[257];   // [k]: the least light that is k (k = 1..255); [256] past every light
        uint8_t coarse[Buckets];
    };

    // The least float whose light is at or past x (x computed in double)
    SGCL_API float float_at_least(double x) noexcept;

    SGCL_API Srgb8Tables* make_srgb8_tables() noexcept;

    // Made at the first use and kept for the process (a table, never freed)
    SGCL_API const Srgb8Tables& srgb8_tables() noexcept;

    // The light of every 16-bit sRGB value: 256 KB, made at the first
    // conversion of a 16-bit image to a float one
    SGCL_API const float* make_srgb16_table() noexcept;

    SGCL_API const float* srgb16_table() noexcept;

    // A light clamped to [0, 1], NaN to 0
    SGCL_INLINE_HOT float clamp_light(float v) noexcept {
        v = v > 0.0f ? v : 0.0f;
        return v < 1.0f ? v : 1.0f;
    }

    // The 8-bit sRGB value of a light, by the tables
    SGCL_INLINE_HOT uint8_t light_to_srgb8(float v, const Srgb8Tables& t) noexcept {
        v = clamp_light(v);
        const uint32_t bits = std::bit_cast<uint32_t>(v);
        const size_t i = bits >= Srgb8Tables::Base ? size_t((bits - Srgb8Tables::Base) >> 15) + 1 : 0;
        unsigned k = t.coarse[i];
        k += v >= t.thresholds[k + 1];
        return uint8_t(k);
    }

    // The 16-bit sRGB value of a light, by the curve, to the nearest
    SGCL_INLINE_HOT uint16_t light_to_srgb16(float v) noexcept {
        return uint16_t(linear_to_srgb(clamp_light(v)) * 65535.0 + 0.5);
    }

    // A linear channel, clamped and rounded to the nearest
    SGCL_INLINE_HOT uint8_t light_to_linear8(float v) noexcept {
        return uint8_t(clamp_light(v) * 255.0f + 0.5f);
    }

    SGCL_INLINE_HOT uint16_t light_to_linear16(float v) noexcept {
        return uint16_t(clamp_light(v) * 65535.0f + 0.5f);
    }
}
