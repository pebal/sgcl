//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// tests_ranges23 only: the whole library's headers compile under C++23
// (DESIGN 528, open question 15), as a program of the alias path builds them
#include <sgcl/sgcl.h>
#include <sgcl/core/ranges.h>
#include <sgcl/core/utility.h>

#include <gtest/gtest.h>

TEST(Ranges23Headers, TheWholeLibraryUnderCpp23) {
    static_assert(__cplusplus > 202002L);
    sgcl::vector<int> v(sgcl::from_range, std::views::iota(0, 3));
    EXPECT_EQ(v.size(), 3u);
}
