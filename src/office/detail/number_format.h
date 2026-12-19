//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): number formats' codes
// (ECMA-376 Part 1, 18.8.30 and 18.8.31): the built-in ones by id, whether a
// code shows a date, and a value shown through a code
#include <src/office/detail/sheet_text.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::office::detail {
    // The code of a built-in format (0 General .. 49 @), "" for an id with none
    std::string_view builtin_format(uint32_t id) noexcept;

    // The id of a built-in format of that code, or -1
    int builtin_id(std::string_view code) noexcept;

    // Whether a built-in id is a date or a time (14-22, 45-47)
    bool builtin_is_date(uint32_t id) noexcept;

    // Whether a code shows a date or a time: d, m, y, h or s outside
    // quotes, brackets ([Red], [$-409]; [h], [mm], [ss] are elapsed time,
    // a time too), escapes and the fill and space characters
    bool is_date_format(std::string_view code) noexcept;

    // A number as the code shows it: its section by the sign (positive;
    // negative;zero), digits by 0 # ?, grouping, scaling, %, E+, fractions,
    // literals, dates and times; false for a code it cannot read (the
    // caller shows the plain value)
    bool format_number(double v, std::string_view code, DateSystem system, int64_t ods_null_days, std::string& out);

    // A text through the code's text section (@), as it is when it has none
    void format_text(std::string_view text, std::string_view code, std::string& out);
}
