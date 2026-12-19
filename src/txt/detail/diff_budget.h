//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the work budget of a diff
// (detail::diff::Myers, DESIGN 1013)
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <atomic>
#include <cstddef>

namespace sgcl::inline v1::txt::detail::diff {
    // The work one call's searches may do, every part together: the
    // diagonals stepped on and the units the snakes pass, diff_work_floor
    // and diff_work_per_byte for each byte of the two texts, whatever the
    // unit (a line, a word, a code point): the work stays linear in what
    // the input holds, and a diff of lines or words gets the room its bytes
    // pay for (RULES 5, a budget from the bytes present). Past it every
    // part left is cut at its first step. The floor keeps every diff of
    // texts of up to some thousands of units as it was; the figures and
    // what they cover are DESIGN 1013's. Variables of
    // the library so that a test can make them small and reach the budget on
    // a small text (tests/txt/diff.cpp); the library never changes it
    inline constexpr size_t DiffWorkFloor = size_t(1) << 20;
    inline constexpr size_t DiffWorkPerByte = 64;
    SGCL_API extern constinit std::atomic<size_t> diff_work_floor;
    SGCL_API extern constinit std::atomic<size_t> diff_work_per_byte;
}
