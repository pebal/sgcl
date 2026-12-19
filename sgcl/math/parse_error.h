//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>

#include <cstddef>
#include <cstdint>

// The error of a text that does not read as a number of math, or as a
// matrix: in a header of its own so that matrix.h has it without
// big_integer.h (DESIGN 1015)
namespace sgcl::inline v1::math {
    class big_float;
    class big_integer;
    class decimal;
    class matrix;
    class money;
    class rational;

    // Why text did not read as a number: where the reading stopped (the
    // byte of the input: 0 for empty text, the first byte that is not a
    // digit of the base, the end when there was only a sign; for a
    // rational also the zero of a denominator and the start of an exponent
    // past a million; for a big_float the start of a binary exponent past
    // 3400000, and the end of a text that rounding::unnecessary finds not
    // exact in the precision; for a money the first byte of a code that is
    // not one, and 1024 for text longer than that; for a matrix the byte
    // where a bracket or a comma was wanted, the start of a number that
    // does not read or of a row longer or shorter than the first) and a
    // sentence saying so
    class SGCL_TYPE_VISIBLE parse_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        SGCL_INLINE_HOT size_t offset() const noexcept {
            return _offset;
        }

        SGCL_API string message() const noexcept;

        friend bool operator==(const parse_error&, const parse_error&) noexcept = default;

    private:
        enum class Reason : uint8_t {
            empty,
            no_digits,
            invalid_digit,
            zero_denominator,
            exponent_out_of_range,   // base 2: a big_float's binary exponent
            inexact,
            currency,                // money: no currency code of three letters (appended, c1-g3b)
            too_long,                // money: text past its 1024 bytes
            matrix_syntax,           // a matrix: a bracket or a comma wanted (appended, c1-g16b)
            matrix_number,           // a matrix: a number that does not read (or out of range)
            matrix_ragged,           // a matrix: a row of another length than the first
            too_long_written         // money: a value whose text as to_string writes it passes 1024 bytes (DESIGN 952)
        };

        SGCL_INLINE_HOT parse_error(Reason reason, size_t offset, int base) noexcept
        : _offset(offset)
        , _base(base)
        , _reason(reason) {
        }

        size_t _offset;
        int _base;
        Reason _reason;

        friend class big_float;
        friend class big_integer;
        friend class decimal;
        friend class rational;
        friend class money;
        friend class matrix;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::parse_error) == 16);
    static_assert(alignof(sgcl::math::parse_error) == 8);
}
#endif
// ABI layout end
