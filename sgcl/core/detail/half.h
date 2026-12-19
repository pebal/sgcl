//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bits of the 16-bit floats (core/float16.h, DESIGN 611): binary16 and
// bfloat16 to float and back, and any double rounded once to either. Apart
// from float16.h so that a decoder of pixels (codec) takes the conversions
// without the types' text and strings.
#pragma once

#include <sgcl/core/detail/os.h>

#include <bit>
#include <cstdint>
#include <type_traits>

// The processor converts between binary16 and binary32/binary64 itself
// (FCVT, every ARMv8.0 core): GCC and Clang take _Float16 there
#if defined(__aarch64__) && (defined(__clang__) || defined(__GNUC__))
#define SGCL_FLOAT16_HARDWARE 1
#endif

namespace sgcl::inline v1::detail {
    // The two layouts: fraction bits, exponent bits, exponent bias
    struct Binary16Format {
        static constexpr int Fraction = 10;
        static constexpr int Exponent = 5;
        static constexpr int Bias = 15;
    };

    struct BFloat16Format {
        static constexpr int Fraction = 7;
        static constexpr int Exponent = 8;
        static constexpr int Bias = 127;
    };

    template<class Format>
    inline constexpr uint16_t HalfInfinity = uint16_t(((1u << Format::Exponent) - 1) << Format::Fraction);

    // A double rounded to the 16-bit format, to the nearest, ties to
    // even. `beyond` tells where the exact value lies when it is not d
    // itself (a decimal text, a long double read through d): the sign of
    // |exact| - |d|. It matters only when d lies exactly halfway between
    // two 16-bit values; anywhere else d and the exact value round alike,
    // d being the double nearest to it.
    template<class Format>
    constexpr uint16_t half_from_double(double d, int beyond = 0) noexcept {
        constexpr uint16_t Infinity = HalfInfinity<Format>;
        const uint64_t b = std::bit_cast<uint64_t>(d);
        const auto sign = uint16_t((b >> 63) << 15);
        const uint64_t a = b & 0x7fff'ffff'ffff'ffffull;
        if (a >= 0x7ff0'0000'0000'0000ull) {
            if (a == 0x7ff0'0000'0000'0000ull) {
                return uint16_t(sign | Infinity);
            }
            // a NaN stays one, quiet, the top of its payload kept
            const auto payload = uint16_t((a >> (52 - Format::Fraction)) & ((1u << Format::Fraction) - 1));
            return uint16_t(sign | Infinity | (1u << (Format::Fraction - 1)) | payload);
        }
        const int biased = int(a >> 52);
        if (biased == 0) {
            return sign;   // a subnormal double: below half the least 16-bit value
        }
        const uint64_t m = (a & ((uint64_t(1) << 52) - 1)) | (uint64_t(1) << 52);
        const int e = biased - 1023;
        constexpr int Emin = 1 - Format::Bias;
        if (e > Format::Bias) {
            return uint16_t(sign | Infinity);
        }
        // the place of the last fraction bit, the subnormals' below Emin
        const int last = (e < Emin ? Emin : e) - Format::Fraction;
        const int shift = last - (e - 52);   // at least 52 - Fraction
        if (shift >= 64) {
            return sign;   // below a quarter of the least subnormal
        }
        uint64_t n = m >> shift;
        const uint64_t rest = m & ((uint64_t(1) << shift) - 1);
        const uint64_t half = uint64_t(1) << (shift - 1);
        if (rest > half || (rest == half && (beyond > 0 || (beyond == 0 && (n & 1))))) {
            ++n;
        }
        // a normal value's leading 1 adds one to the exponent field, and
        // a carry out of the fraction moves on into it
        uint64_t r = e < Emin ? n : (uint64_t(e - Emin) << Format::Fraction) + n;
        if (r >= Infinity) {
            r = Infinity;
        }
        return uint16_t(sign | r);
    }

    // binary16 to float, exactly (every binary16 is a float): the
    // exponent and fraction moved up 13 places and scaled by 2^112,
    // which puts the bias right and turns a subnormal into the normal
    // float it is; an exponent of 31 (infinity, NaN) gets the float's
    // all-ones exponent, a NaN quieted as the processor quiets it
    SGCL_INLINE_HOT constexpr float binary16_to_float_portable(uint16_t h) noexcept {
        const uint32_t magnitude = uint32_t(h & 0x7fff) << 13;
        const float scaled = std::bit_cast<float>(magnitude) * 0x1p112f;
        uint32_t bits = std::bit_cast<uint32_t>(scaled);
        const bool special = (h & 0x7c00) == 0x7c00;
        const bool nan = special && (h & 0x3ff) != 0;
        bits = special ? (0x7f800000u | magnitude | (nan ? 0x400000u : 0u)) : bits;
        return std::bit_cast<float>(bits | uint32_t(h & 0x8000) << 16);
    }

    // float to binary16, to the nearest, ties to even; past the largest
    // binary16 (65504, and what rounds above it) infinity; a NaN stays a
    // NaN, quiet, the top of its payload kept
    SGCL_INLINE_HOT constexpr uint16_t float_to_binary16_portable(float f) noexcept {
        uint32_t x = std::bit_cast<uint32_t>(f);
        const uint32_t sign = (x >> 16) & 0x8000;
        x &= 0x7fffffff;
        uint32_t out;
        if (x >= 0x7f800000u) {
            out = x > 0x7f800000u ? 0x7e00u | ((x >> 13) & 0x3ff) : 0x7c00u;
        } else if (x >= 0x477ff000u) {
            out = 0x7c00u;   // 65520 and above round to infinity
        } else if (x < 0x38800000u) {
            // a subnormal binary16 (or zero): adding 0.5 lines its last
            // bit up with the float's, and the float's addition rounds
            // to even
            out = std::bit_cast<uint32_t>(std::bit_cast<float>(x) + 0.5f) - 0x3f000000u;
        } else {
            const uint32_t odd = (x >> 13) & 1;
            x += (uint32_t(15 - 127) << 23) + 0xfff + odd;
            out = x >> 13;
        }
        return uint16_t(out | sign);
    }

    SGCL_INLINE_HOT constexpr float binary16_to_float(uint16_t h) noexcept {
#if defined(SGCL_FLOAT16_HARDWARE)
        if (!std::is_constant_evaluated()) {
            return float(std::bit_cast<_Float16>(h));
        }
#endif
        return binary16_to_float_portable(h);
    }

    SGCL_INLINE_HOT constexpr uint16_t float_to_binary16(float f) noexcept {
#if defined(SGCL_FLOAT16_HARDWARE)
        if (!std::is_constant_evaluated()) {
            return std::bit_cast<uint16_t>(static_cast<_Float16>(f));
        }
#endif
        return float_to_binary16_portable(f);
    }

    SGCL_INLINE_HOT constexpr uint16_t double_to_binary16(double d) noexcept {
#if defined(SGCL_FLOAT16_HARDWARE)
        if (!std::is_constant_evaluated()) {
            return std::bit_cast<uint16_t>(static_cast<_Float16>(d));
        }
#endif
        return half_from_double<Binary16Format>(d);
    }

    // bfloat16 to float: the upper half of the float's bits, exactly
    SGCL_INLINE_HOT constexpr float bfloat16_to_float(uint16_t h) noexcept {
        return std::bit_cast<float>(uint32_t(h) << 16);
    }

    // float to bfloat16, to the nearest, ties to even (the lower half
    // added with the kept half's last bit); a NaN quiet, its top kept
    SGCL_INLINE_HOT constexpr uint16_t float_to_bfloat16(float f) noexcept {
        const uint32_t x = std::bit_cast<uint32_t>(f);
        if ((x & 0x7fffffff) > 0x7f800000u) {
            return uint16_t((x >> 16) | 0x40);
        }
        return uint16_t((x + 0x7fff + ((x >> 16) & 1)) >> 16);
    }
}
