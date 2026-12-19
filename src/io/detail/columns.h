//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstddef>
#include <string>
#include <string_view>

// The columns a text takes on a terminal, by a small table of the wide and
// the combining code points: the line editor's cursor and the progress
// bar's width (txt::columns has the whole of Unicode's tables, above io)
namespace sgcl::inline v1::io::detail {
        // The columns of a code point by a small table: 0 for the combining
        // marks and the zero-width characters, 2 for East Asian Wide and
        // Fullwidth and the emoji of the pictographic planes, 1 otherwise
        SGCL_API int char_columns(char32_t c) noexcept;

        // The columns of a UTF-8 text, char_columns a code point (a byte
        // that is no UTF-8 one column, as U+FFFD)
        SGCL_API int text_columns(std::string_view s) noexcept;

        // A UTF-8 text cut to at most `most` columns, at the end of a code
        // point, never inside one (a combining mark after the last kept
        // takes no column and stays with it)
        SGCL_API void cut_to_columns(std::string& s, int most) noexcept;
}
