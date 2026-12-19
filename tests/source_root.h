//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <cstdlib>
#include <filesystem>

#include <tests/seat_guard.h>

#ifndef SGCL_TEST_SOURCE_ROOT
#error "SGCL_TEST_SOURCE_ROOT is not defined: a test program is made by sgcl_test_program (tests/CMakeLists.txt)"
#endif

// The repository's root, absolute, where the tests' data files are found:
// the environment's SGCL_TEST_SOURCE_DIR when it is set and not empty (a
// program run away from the tree it was built in: the build seat hands a
// test program over with a copy of the tree, tools/build_seat.py, DESIGN
// 1303), else the root the build compiled in (__FILE__ may be relative: a
// build directory inside the tree). A program the seat built does not start
// without the seat's variables away from its build directory
// (tests/seat_guard.h, DESIGN 1343).
inline const char* source_root_text() {
    const char* dir = std::getenv("SGCL_TEST_SOURCE_DIR");
    return dir != nullptr && *dir != '\0' ? dir : SGCL_TEST_SOURCE_ROOT;
}

inline std::filesystem::path source_root() {
    return std::filesystem::path(source_root_text());
}
