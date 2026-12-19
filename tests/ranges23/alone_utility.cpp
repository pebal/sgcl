//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sgcl/core/utility.h compiles alone (DoD 8), first in its translation unit and
// without the precompiled headers (tests/CMakeLists.txt), in each of the three
// programs: C++20, C++23 with the standard's items, C++23 with the own ones
#include <sgcl/core/utility.h>

#include <gtest/gtest.h>

TEST(Ranges23Alone, utility_h) {
    SUCCEED();
}
