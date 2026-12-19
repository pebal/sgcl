//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed; DESIGN 571 point 2): the private
// parts of math's numbers, for the library's code and its tests. The parse
// entries are each type's parse over the text's characters alone, read
// where they lie: a fuzz harness hands them a buffer of exactly the input's
// size (tests/fuzz/input.h), where a read past the end is ASan's to see, and
// money's parse hands decimal's the amount where it lies in the text
// (DESIGN 952, as matrix's in src/math/linalg_state.h, DESIGN 943). The
// public parse takes a string and forwards its characters to the same body.
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/rounding.h>
#include <sgcl/core/string.h>
#include <sgcl/math/big_float.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/math/decimal.h>
#include <sgcl/math/money.h>
#include <sgcl/math/parse_error.h>
#include <sgcl/math/rational.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::math::detail {
    // big_integer's text; BigIntAccess (sgcl/math/big_integer.h) is the
    // limbs, for the library's inline code
    struct BigIntTextAccess {
        static expected<big_integer, parse_error> parse(string_view text, int base = 10) {
            return big_integer::_parse(text, base);
        }
    };

    struct RationalAccess {
        static expected<rational, parse_error> parse(string_view text) noexcept {
            return rational::_parse(text);
        }
    };

    struct DecimalAccess {
        static expected<decimal, parse_error> parse(string_view text) noexcept {
            return decimal::_parse(text);
        }
    };

    struct BigFloatAccess {
        static expected<big_float, parse_error> parse(string_view text, uint32_t precision = 64,
                                                      rounding mode = rounding::half_even) {
            return big_float::_parse(text, precision, mode);
        }

        // Go's Text of a value, for the tests that hold it against Go
        static string text(const big_float& v, char format, int digits) {
            return v._text(format, digits);
        }
    };

    // decimal_digits' estimate past 128 bits (src/math/decimal.cpp): at
    // least one and never above the decimal digits of a magnitude of `bits`
    // bits, bits >= 1; here for its test at bit lengths no value of a test
    // could have
    SGCL_API size_t decimal_digit_estimate(uint64_t bits) noexcept;

    struct MoneyAccess {
        static expected<money, parse_error> parse(string_view text) noexcept {
            return money::_parse(text);
        }
    };
}
