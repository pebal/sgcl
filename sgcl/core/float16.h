//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// float16 and bfloat16 (DESIGN 611): 16-bit floating-point values, always
// the library's own types (the owner's decision of 2026-10-18: a class of
// 16 bits keeps one calling convention in the compiled library, where
// std::float16_t would change it with the program's -std). float16 is IEEE
// 754 binary16 (1 sign bit, 5 exponent bits, 10 fraction bits); bfloat16 is
// the upper half of a binary32 (1, 8, 7). Storage only: arithmetic is done
// in float and rounded back to the nearest, ties to even, which for + - * /
// is the correctly rounded result of the 16-bit operation (float holds more
// than twice the digits plus two). Widening to float (and on to double) is
// implicit, narrowing explicit, as C++23 ranks the standard's types.
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/detail/float16_fwd.h>
#include <sgcl/core/detail/half.h>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string_view>
#include <type_traits>

#if defined(__STDCPP_FLOAT16_T__) || defined(__STDCPP_BFLOAT16_T__)
#include <stdfloat>
#endif

namespace sgcl::inline v1 {
    class float16;
    class bfloat16;

    namespace detail {
        // A value of any arithmetic type rounded once to the format: an
        // integer through double, exact up to 2^53; a wider one that double
        // rounded has its side of that double given, which decides a
        // halfway case of bfloat16 (whose range holds every integer of 128
        // bits); a long double wider than double the same way
        template<class Format, class T>
        constexpr uint16_t half_from(T v) noexcept {
            if constexpr (std::is_same_v<T, float>) {
                if constexpr (std::is_same_v<Format, Binary16Format>) {
                    return float_to_binary16(v);
                } else {
                    return float_to_bfloat16(v);
                }
            } else if constexpr (std::is_same_v<T, double>) {
                if constexpr (std::is_same_v<Format, Binary16Format>) {
                    return double_to_binary16(v);
                } else {
                    return half_from_double<Format>(v);
                }
            } else if constexpr (std::is_same_v<T, bool>) {
                return half_from_double<Format>(v ? 1.0 : 0.0);
            } else if constexpr (std::is_integral_v<T>) {
                const auto d = static_cast<double>(v);
                int beyond = 0;
                if constexpr (std::numeric_limits<T>::digits > 53) {
                    // 2^digits: the least power of two past T's maximum;
                    // a T that double rounded up to it is below it
                    constexpr double Limit = [] {
                        double l = 1;
                        for (int i = 0; i < std::numeric_limits<T>::digits; ++i) {
                            l *= 2;
                        }
                        return l;
                    }();
                    if (d >= Limit) {
                        beyond = -1;
                    } else {
                        const auto back = static_cast<T>(d);   // in T's range: T's minimum is -Limit
                        const bool larger = v < 0 ? v < back : v > back;
                        const bool smaller = v < 0 ? v > back : v < back;
                        beyond = larger ? 1 : smaller ? -1 : 0;
                    }
                }
                return half_from_double<Format>(d, beyond);
            } else {
                static_assert(std::is_floating_point_v<T>, "a 16-bit float is made from an arithmetic value");
                const auto d = static_cast<double>(v);
                const T back = static_cast<T>(d);
                const int beyond = (v < 0 ? v < back : v > back) ? 1 : (v < 0 ? v > back : v < back) ? -1 : 0;
                return half_from_double<Format>(d, beyond);
            }
        }

        // A value read from its text as parse<double> reads one, rounded
        // once from the exact decimal
        SGCL_API expected<uint16_t, number_error> binary16_parse(std::string_view text) noexcept;
        SGCL_API expected<uint16_t, number_error> bfloat16_parse(std::string_view text) noexcept;

        // The operators of both types (hidden friends, found through the
        // type): + - * / in float, rounded back; an integer operand is
        // first made a 16-bit value, as C++ converts it for std::float16_t
        template<class H>
        struct HalfOperators {
            friend constexpr H operator+(H a) noexcept {
                return a;
            }

            friend constexpr H operator-(H a) noexcept {
                return H::from_bits(uint16_t(a.bits() ^ 0x8000));
            }

            friend constexpr H operator+(H a, H b) noexcept {
                return H(float(a) + float(b));
            }

            friend constexpr H operator-(H a, H b) noexcept {
                return H(float(a) - float(b));
            }

            friend constexpr H operator*(H a, H b) noexcept {
                return H(float(a) * float(b));
            }

            friend constexpr H operator/(H a, H b) noexcept {
                return H(float(a) / float(b));
            }

            template<class I>
            requires std::is_integral_v<I>
            friend constexpr H operator+(H a, I b) noexcept {
                return a + H(b);
            }

            template<class I>
            requires std::is_integral_v<I>
            friend constexpr H operator+(I a, H b) noexcept {
                return H(a) + b;
            }

            template<class I>
            requires std::is_integral_v<I>
            friend constexpr H operator-(H a, I b) noexcept {
                return a - H(b);
            }

            template<class I>
            requires std::is_integral_v<I>
            friend constexpr H operator-(I a, H b) noexcept {
                return H(a) - b;
            }

            template<class I>
            requires std::is_integral_v<I>
            friend constexpr H operator*(H a, I b) noexcept {
                return a * H(b);
            }

            template<class I>
            requires std::is_integral_v<I>
            friend constexpr H operator*(I a, H b) noexcept {
                return H(a) * b;
            }

            template<class I>
            requires std::is_integral_v<I>
            friend constexpr H operator/(H a, I b) noexcept {
                return a / H(b);
            }

            template<class I>
            requires std::is_integral_v<I>
            friend constexpr H operator/(I a, H b) noexcept {
                return H(a) / b;
            }

            // a += x is a = a + x with x's type: a float or a double
            // operand computes in it, an integer as the operator above
            template<class T>
            requires std::is_arithmetic_v<T> || std::is_same_v<T, H>
            friend constexpr H& operator+=(H& a, T b) noexcept {
                return a = H(a + b);
            }

            template<class T>
            requires std::is_arithmetic_v<T> || std::is_same_v<T, H>
            friend constexpr H& operator-=(H& a, T b) noexcept {
                return a = H(a - b);
            }

            template<class T>
            requires std::is_arithmetic_v<T> || std::is_same_v<T, H>
            friend constexpr H& operator*=(H& a, T b) noexcept {
                return a = H(a * b);
            }

            template<class T>
            requires std::is_arithmetic_v<T> || std::is_same_v<T, H>
            friend constexpr H& operator/=(H& a, T b) noexcept {
                return a = H(a / b);
            }

            friend constexpr H& operator++(H& a) noexcept {
                return a += 1;
            }

            friend constexpr H operator++(H& a, int) noexcept {
                H old = a;
                a += 1;
                return old;
            }

            friend constexpr H& operator--(H& a) noexcept {
                return a -= 1;
            }

            friend constexpr H operator--(H& a, int) noexcept {
                H old = a;
                a -= 1;
                return old;
            }

            // as floating-point values compare: -0 == +0, a NaN equal to
            // nothing and unordered with everything
            friend constexpr bool operator==(H a, H b) noexcept {
                return float(a) == float(b);
            }

            friend constexpr std::partial_ordering operator<=>(H a, H b) noexcept {
                return float(a) <=> float(b);
            }
        };
    }

    // IEEE 754 binary16: 11 significant bits (3 decimal digits), from
    // 6.0e-8 (subnormal; 6.1e-5 normal) to 65504; infinities and NaNs
    class float16 : public detail::HalfOperators<float16> {
    public:
        // Uninitialized, as a float; float16{} is zero
        float16() noexcept = default;

        // The value rounded to the nearest binary16, ties to even (once,
        // from the exact value: a double is not read through float); past
        // 65504 (from 65520) infinity
        template<class T>
        requires std::is_arithmetic_v<T>
        SGCL_INLINE_HOT constexpr explicit float16(T value) noexcept
        : _bits(detail::half_from<detail::Binary16Format>(value)) {
        }

        // From its text (DESIGN 234): bad_expected_access<number_error>
        // when parse<float16> refuses it
        explicit float16(string_view text)
        : float16(_parsed(text)) {
        }

        float16(std::nullptr_t) = delete;   // a null pointer would reach the text's view

#if defined(__STDCPP_FLOAT16_T__)
        SGCL_INLINE_HOT constexpr float16(std::float16_t value) noexcept
        : _bits(std::bit_cast<uint16_t>(value)) {
        }

        SGCL_INLINE_HOT constexpr explicit operator std::float16_t() const noexcept {
            return std::bit_cast<std::float16_t>(_bits);
        }
#endif

        // The value with these bits (sign, exponent, fraction)
        SGCL_INLINE_HOT static constexpr float16 from_bits(uint16_t bits) noexcept {
            float16 h;
            h._bits = bits;
            return h;
        }

        SGCL_INLINE_HOT constexpr uint16_t bits() const noexcept {
            return _bits;
        }

        // Exact: every binary16 is a float (and so a double)
        SGCL_INLINE_HOT constexpr operator float() const noexcept {
            return detail::binary16_to_float(_bits);
        }

    private:
        uint16_t _bits;

        static float16 _parsed(string_view text);
    };

    // bfloat16: the upper 16 bits of a binary32, 8 significant bits (2
    // decimal digits) over float's whole range, 9.2e-41 (subnormal; 1.2e-38
    // normal) to 3.39e38; infinities and NaNs
    class bfloat16 : public detail::HalfOperators<bfloat16> {
    public:
        bfloat16() noexcept = default;

        template<class T>
        requires std::is_arithmetic_v<T>
        SGCL_INLINE_HOT constexpr explicit bfloat16(T value) noexcept
        : _bits(detail::half_from<detail::BFloat16Format>(value)) {
        }

        explicit bfloat16(string_view text)
        : bfloat16(_parsed(text)) {
        }

        bfloat16(std::nullptr_t) = delete;   // a null pointer would reach the text's view

#if defined(__STDCPP_BFLOAT16_T__)
        SGCL_INLINE_HOT constexpr bfloat16(std::bfloat16_t value) noexcept
        : _bits(std::bit_cast<uint16_t>(value)) {
        }

        SGCL_INLINE_HOT constexpr explicit operator std::bfloat16_t() const noexcept {
            return std::bit_cast<std::bfloat16_t>(_bits);
        }
#endif

        SGCL_INLINE_HOT static constexpr bfloat16 from_bits(uint16_t bits) noexcept {
            bfloat16 h;
            h._bits = bits;
            return h;
        }

        SGCL_INLINE_HOT constexpr uint16_t bits() const noexcept {
            return _bits;
        }

        SGCL_INLINE_HOT constexpr operator float() const noexcept {
            return detail::bfloat16_to_float(_bits);
        }

    private:
        uint16_t _bits;

        static bfloat16 _parsed(string_view text);
    };

    // The shortest text that reads back as the value, as {} writes it:
    // "0.1", "65504", "6e-08", "-inf", "nan". Out of line (DESIGN 823):
    // inline, with its buffer on the caller's stack, clang kept the buffer's
    // address in a coroutine's frame and made the string from the first
    // run's stack after a resume elsewhere (LLVM issue 236815); the
    // call is about 1 ns of the 500 the digits take
    SGCL_API string to_string(float16 value) noexcept;
    SGCL_API string to_string(bfloat16 value) noexcept;

    // A value from its text, as parse<double> reads one (no white space,
    // no '+', nothing after it), rounded once from the exact decimal;
    // out_of_range for a finite text past the type's range or a nonzero
    // one that rounds to zero
    template<class T>
    requires std::is_same_v<T, float16>
    SGCL_INLINE_HOT expected<T, number_error> parse(std::string_view text) noexcept {
        auto r = detail::binary16_parse(text);
        if (!r) {
            return unexpected(r.error());
        }
        return float16::from_bits(*r);
    }

    template<class T>
    requires std::is_same_v<T, bfloat16>
    SGCL_INLINE_HOT expected<T, number_error> parse(std::string_view text) noexcept {
        auto r = detail::bfloat16_parse(text);
        if (!r) {
            return unexpected(r.error());
        }
        return bfloat16::from_bits(*r);
    }

    inline float16 float16::_parsed(string_view text) {
        return parse<float16>(text).value();
    }

    inline bfloat16 bfloat16::_parsed(string_view text) {
        return parse<bfloat16>(text).value();
    }

    // Many values at once, `from` into `to` of the same size (length_error
    // otherwise): the processor's vector conversions where it has them
    // (NEON on arm64), each value as the scalar conversion makes it
    SGCL_API void convert(const slice<const float16>& from, const slice<float>& to);
    SGCL_API void convert(const slice<const float>& from, const slice<float16>& to);
    SGCL_API void convert(const slice<const bfloat16>& from, const slice<float>& to);
    SGCL_API void convert(const slice<const float>& from, const slice<bfloat16>& to);
}

namespace std {
    // Equal values hash alike: -0 as +0. Not keyed (DESIGN 658): a table
    // holds at most 65536 distinct values, and std::hash<uint16_t> (the
    // identity in libc++ and libstdc++) puts at most 65536 / P of them in
    // one of P buckets, P at least the table's size at the default load
    // factor: n lookups cost at most 65536 + n comparisons whatever the
    // values
    template<>
    struct hash<sgcl::float16> {
        size_t operator()(sgcl::float16 v) const noexcept {
            return std::hash<uint16_t>()((v.bits() & 0x7fff) ? v.bits() : uint16_t(0));   // lint-std-hash: ok 16 bits (above)
        }
    };

    // As float16's: 16 bits
    template<>
    struct hash<sgcl::bfloat16> {
        size_t operator()(sgcl::bfloat16 v) const noexcept {
            return std::hash<uint16_t>()((v.bits() & 0x7fff) ? v.bits() : uint16_t(0));   // lint-std-hash: ok 16 bits (above)
        }
    };

    // has_denorm and has_denorm_loss, deprecated by C++23, are kept as
    // float's (programs written for C++20 ask them)
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
    template<>
    class numeric_limits<sgcl::float16> {
    public:
        static constexpr float_denorm_style has_denorm = denorm_present;
        static constexpr bool has_denorm_loss = false;
        static constexpr bool is_specialized = true;
        static constexpr bool is_signed = true;
        static constexpr bool is_integer = false;
        static constexpr bool is_exact = false;
        static constexpr bool has_infinity = true;
        static constexpr bool has_quiet_NaN = true;
        static constexpr bool has_signaling_NaN = true;
        static constexpr bool is_iec559 = true;
        static constexpr bool is_bounded = true;
        static constexpr bool is_modulo = false;
        static constexpr bool traps = false;
        static constexpr bool tinyness_before = false;
        static constexpr float_round_style round_style = round_to_nearest;
        static constexpr int digits = 11;
        static constexpr int digits10 = 3;
        static constexpr int max_digits10 = 5;
        static constexpr int radix = 2;
        static constexpr int min_exponent = -13;
        static constexpr int min_exponent10 = -4;
        static constexpr int max_exponent = 16;
        static constexpr int max_exponent10 = 4;

        static constexpr sgcl::float16 min() noexcept { return sgcl::float16::from_bits(0x0400); }
        static constexpr sgcl::float16 max() noexcept { return sgcl::float16::from_bits(0x7bff); }
        static constexpr sgcl::float16 lowest() noexcept { return sgcl::float16::from_bits(0xfbff); }
        static constexpr sgcl::float16 epsilon() noexcept { return sgcl::float16::from_bits(0x1400); }
        static constexpr sgcl::float16 round_error() noexcept { return sgcl::float16::from_bits(0x3800); }
        static constexpr sgcl::float16 infinity() noexcept { return sgcl::float16::from_bits(0x7c00); }
        static constexpr sgcl::float16 quiet_NaN() noexcept { return sgcl::float16::from_bits(0x7e00); }
        static constexpr sgcl::float16 signaling_NaN() noexcept { return sgcl::float16::from_bits(0x7d00); }
        static constexpr sgcl::float16 denorm_min() noexcept { return sgcl::float16::from_bits(0x0001); }
    };

    template<>
    class numeric_limits<sgcl::bfloat16> {
    public:
        static constexpr float_denorm_style has_denorm = denorm_present;
        static constexpr bool has_denorm_loss = false;
        static constexpr bool is_specialized = true;
        static constexpr bool is_signed = true;
        static constexpr bool is_integer = false;
        static constexpr bool is_exact = false;
        static constexpr bool has_infinity = true;
        static constexpr bool has_quiet_NaN = true;
        static constexpr bool has_signaling_NaN = true;
        static constexpr bool is_iec559 = false;   // not one of IEEE 754's formats
        static constexpr bool is_bounded = true;
        static constexpr bool is_modulo = false;
        static constexpr bool traps = false;
        static constexpr bool tinyness_before = false;
        static constexpr float_round_style round_style = round_to_nearest;
        static constexpr int digits = 8;
        static constexpr int digits10 = 2;
        static constexpr int max_digits10 = 4;
        static constexpr int radix = 2;
        static constexpr int min_exponent = -125;
        static constexpr int min_exponent10 = -37;
        static constexpr int max_exponent = 128;
        static constexpr int max_exponent10 = 38;

        static constexpr sgcl::bfloat16 min() noexcept { return sgcl::bfloat16::from_bits(0x0080); }
        static constexpr sgcl::bfloat16 max() noexcept { return sgcl::bfloat16::from_bits(0x7f7f); }
        static constexpr sgcl::bfloat16 lowest() noexcept { return sgcl::bfloat16::from_bits(0xff7f); }
        static constexpr sgcl::bfloat16 epsilon() noexcept { return sgcl::bfloat16::from_bits(0x3c00); }
        static constexpr sgcl::bfloat16 round_error() noexcept { return sgcl::bfloat16::from_bits(0x3f00); }
        static constexpr sgcl::bfloat16 infinity() noexcept { return sgcl::bfloat16::from_bits(0x7f80); }
        static constexpr sgcl::bfloat16 quiet_NaN() noexcept { return sgcl::bfloat16::from_bits(0x7fc0); }
        static constexpr sgcl::bfloat16 signaling_NaN() noexcept { return sgcl::bfloat16::from_bits(0x7fa0); }
        static constexpr sgcl::bfloat16 denorm_min() noexcept { return sgcl::bfloat16::from_bits(0x0001); }
    };
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::float16) == 2);
    static_assert(alignof(sgcl::float16) == 2);
    static_assert(sizeof(sgcl::bfloat16) == 2);
    static_assert(alignof(sgcl::bfloat16) == 2);
}
#endif
// ABI layout end
