//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::detail {}

namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
    // A line and a column, both from 1
    struct TextPosition {
        uint32_t line = 1;
        uint32_t column = 1;
    };

    // The line and the column of a byte of the text, counted after the
    // fact: a parser keeps the offset, which it has anyway, and this is
    // asked only when something failed, so the good path never counts a
    // line ending. A line ends at '\n' (a '\r' before it is the last
    // character of its line); the column counts code points, the bytes
    // that do not continue a UTF-8 sequence, since a reader counts the
    // characters on the screen. An offset past the end is the end.
    SGCL_API TextPosition position_of(std::string_view text, uint64_t offset) noexcept;
}
