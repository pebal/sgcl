//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sgcl/core/float16.h compiles alone (DoD 8), first in its translation unit and
// without the precompiled headers (tests/CMakeLists.txt), in each of the
// three programs
#include <sgcl/core/float16.h>

#include <gtest/gtest.h>

TEST(NumericAlone, float16_h) {
    SUCCEED();
}
