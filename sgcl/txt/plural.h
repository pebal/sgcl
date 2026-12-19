//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/txt/locale.h>

#include <cstdint>
#include <string_view>
#include <type_traits>

// Which form of a word a number takes in a language: "1 plik", "2 pliki",
// "5 plików" — the plural rules of CLDR (TR35 Part 3 §5), cardinal and
// ordinal, for every language CLDR has rules for. A rule asks about the
// number as it is written, not as a value: "1" and "1.0" are different
// numbers to English ("1 file", "1.0 files"), so the forms that take a
// fraction take it as text, or as the shortest digits of a double.
namespace sgcl::inline v1::txt {
    // The six categories CLDR names; a language uses some of them, and
    // "other" always
    enum class plural : uint8_t {
        zero,
        one,
        two,
        few,
        many,
        other,
    };

    namespace detail::cldr {
        // The operands of TR35 §5.1: i the integer digits, v and w the
        // count of the visible fraction digits with and without the
        // trailing zeros, f and t those digits as an integer, e the
        // exponent of a compact form ("1.2c6"), and whether the number
        // has a fraction at all, which n is asked through. An integer of
        // more than eighteen digits keeps its last eighteen and 10^18 on
        // top: every modulus of a rule divides 10^18, and no constant of
        // a rule reaches it.
        struct PluralOperands {
            uint64_t i = 0;
            uint64_t f = 0;
            uint64_t t = 0;
            uint32_t v = 0;
            uint32_t w = 0;
            uint32_t e = 0;
            bool fraction = false;
        };

        using PluralRule = txt::plural (*)(const PluralOperands&) noexcept;

        inline constexpr uint64_t PluralBig = 1000000000000000000ull;

        // The operands of a number written as decimal text: an optional
        // sign, digits, a point and digits, and a compact exponent after
        // 'c' or 'e'. Anything else ends the number where it stands. The
        // integer digits are folded into i as they are read, so i keeps the
        // last eighteen of any number of them (the mod 10, 100, 1000 of the
        // rules), and the fraction digits are read where they stand
        SGCL_API PluralOperands operands_of(std::string_view s) noexcept;

        // The operands of a double, by its shortest decimal digits
        SGCL_API PluralOperands operands_of(double x) noexcept;

        template<class T>
        SGCL_INLINE_HOT PluralOperands operands_of_integer(T n) noexcept {
            PluralOperands o;
            uint64_t a;
            if constexpr (std::is_signed_v<T>) {
                a = n < 0 ? uint64_t(0) - uint64_t(n) : uint64_t(n);
            } else {
                a = uint64_t(n);
            }
            o.i = a >= PluralBig ? a % PluralBig + PluralBig : a;
            return o;
        }

        // The categories of the operands in a locale: its rule sets (the
        // language and region, else the language, else root) asked
        SGCL_API plural cardinal(const PluralOperands& o, const locale& l) noexcept;
        SGCL_API plural ordinal(const PluralOperands& o, const locale& l) noexcept;
    }

    // The cardinal category of an integer: "5 plików" is many in Polish
    template<class T>
    requires std::is_integral_v<T> && (!std::is_same_v<T, bool>)
    SGCL_INLINE_HOT plural plural_of(T n, const locale& l) noexcept {
        return detail::cldr::cardinal(detail::cldr::operands_of_integer(n), l);
    }

    // The cardinal category of a double, by its shortest decimal digits:
    // 1.5 has one fraction digit, 1.0 is the integer 1; an infinity and NaN
    // are other, as ICU has them
    SGCL_API plural plural_of(double n, const locale& l) noexcept;

    // The cardinal category of a number written as decimal text, as it
    // will be shown: "1.50" has two fraction digits, "1.2c6" is a compact
    // 1.2 million
    inline plural plural_of(string_view number, const locale& l) noexcept {
        return detail::cldr::cardinal(detail::cldr::operands_of(number), l);
    }

    // The ordinal category of an integer: 2 is two in English ("2nd")
    template<class T>
    requires std::is_integral_v<T> && (!std::is_same_v<T, bool>)
    SGCL_INLINE_HOT plural ordinal_of(T n, const locale& l) noexcept {
        return detail::cldr::ordinal(detail::cldr::operands_of_integer(n), l);
    }
}
