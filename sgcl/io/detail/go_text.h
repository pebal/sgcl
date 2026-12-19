//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

// The text of values as Go's strconv reads and writes it, for io::flags,
// whose command line and messages are Go's flag package's: integers with
// a base prefix and underscores (ParseInt and ParseUint with base 0),
// booleans (ParseBool), floating-point numbers (ParseFloat: decimal and
// hexadecimal, "inf", "nan", underscores), the shortest form of a float
// (FormatFloat 'g', -1) and a quoted string (Quote). The float reader and
// the rule of digit separators (go_parse_float, go_digit_separators_valid)
// are written from the Go specification's sections on integer and
// floating-point literals and from `go doc strconv` (ParseFloat, ParseInt);
// what those leave open was settled by running Go (ParseFloat takes a
// decimal mantissa with neither point nor exponent, "123"). All of it is
// tested against Go itself, run as a program (tests/io/flags.cpp).
namespace sgcl::inline v1::io::detail {
    // What a reading of a number came to: Go's ErrSyntax and ErrRange
    enum class GoNumber : uint8_t {
        ok,
        syntax,
        range
    };

    SGCL_INLINE_HOT constexpr char go_lower(char c) noexcept {
        return char(c | 0x20);
    }

    // Whether every digit separator '_' of a number's text stands between
    // two digits, or between a base prefix (0b, 0o, 0x) and a digit; a
    // sign may come first, a-f are digits only in a mantissa after 0x
    SGCL_API bool go_digit_separators_valid(std::string_view s) noexcept;

    // ParseUint(s, 0, bits): the base from the prefix (0b, 0o, 0x, or a
    // leading 0 for octal), underscores allowed per Go's syntax; out is
    // the largest value on a range error, as Go's
    SGCL_API GoNumber go_parse_uint(std::string_view s, unsigned bits, uint64_t& out) noexcept;

    // ParseInt(s, 0, bits): a sign, then ParseUint, then the signed range
    SGCL_API GoNumber go_parse_int(std::string_view s, unsigned bits, int64_t& out) noexcept;

    // ParseBool: 1, t, T, TRUE, true, True and their false
    SGCL_API GoNumber go_parse_bool(std::string_view s, bool& out) noexcept;

    // ParseFloat(s, 64): the whole words "inf", "infinity" (a sign
    // allowed) and "nan" (none) in any case; decimal and hexadecimal
    // numbers (0x, a 'p' exponent required) with separators as the
    // specification places them; the whole text or a syntax error; an
    // overflow is a range error (out ±infinity), an underflow is not (out
    // ±0); no locale takes part
    SGCL_API GoNumber go_parse_float(std::string_view s, double& out) noexcept;

    // FormatFloat(f, 'g', -1, 64): the shortest digits that read back as
    // f, in the exponent form when the exponent is under -4 or 21 and
    // over (6 and over for the shortest form, Go's rule); "+Inf", "-Inf",
    // "NaN"
    SGCL_API std::string go_format_float(double f) noexcept;

    // Go's unicode.IsPrint: the letters, marks, numbers, punctuation and
    // symbols, and the ASCII space
    SGCL_API bool go_is_print(char32_t r) noexcept;

    // strconv.Quote: in double quotes, a byte of no valid sequence as
    // \xhh, what IsPrint refuses escaped (\a \b \f \n \r \t \v, \xhh
    // under the space and for DEL, \uhhhh, \Uhhhhhhhh)
    SGCL_API void go_quote(std::string& out, std::string_view s) noexcept;
}
