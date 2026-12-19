//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): what the readers of toml, yaml
// and plist share with sgcl/encoding/mixin/document_ops.h's numbers
#include <sgcl/encoding/mixin/document_ops.h>

#include <cmath>
#include <string_view>

namespace sgcl::inline v1::encoding::detail {
    // A decimal float of a format as mixin::document_ops reads it: digits
    // its text without the sign and the format's own marks (TOML's _,
    // YAML's lone point), in JSON's form of digits, a point and an
    // exponent; negative its sign; d its double. A d with a fraction or
    // above 2^64 is d (no 64-bit integer either way); an integer value a
    // 64-bit integer holds is that integer (2.0, 1e2: as JSON's text,
    // DESIGN 720), a negative one below -2^63 an integer past 64 bits, zero
    // d itself (a -0.0 keeps its sign); any other whole d its text's
    // nearest double, no integer whole (9007199254740993.5, 1e-400). A
    // finite d only (src/encoding/document_ops.cpp)
    DocumentNumber whole_decimal_number(bool negative, std::string_view digits, double d) noexcept;

    inline DocumentNumber decimal_document_number(bool negative, std::string_view digits, double d) noexcept {
        // a double with a fraction, or above 2^64: no 64-bit integer either
        // way, and the casts of d are those of its nearest double; the text
        // is read again where d is a whole number a 64-bit integer may be
        // (2.0, 1e2, and 9007199254740993.5 or 1e-400, which round to one),
        // 2^64 itself among them: every whole number from 2^64 - 1024 up
        // rounds to it, 18446744073709551615.0 the uint64 it writes
        if (d != std::trunc(d) || !(std::fabs(d) <= 0x1p64)) {
            return DocumentNumber::of_double(d);
        }
        return whole_decimal_number(negative, digits, d);
    }
}
