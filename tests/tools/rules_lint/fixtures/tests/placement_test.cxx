// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a unit of the fixture tree's tests: there the
// placement codes C1-C6 hold, the others are the library's. Each line with an "expect:" comment says what the lint
// must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <cstring>
#include <vector>

using namespace sgcl;

void test_placement(char* to, const char* from, size_t n) {
    std::vector<string> names;  // expect: C1: the placement codes hold in the tests too
    std::memcpy(to, from, n);   // expect: none: B1 is the library's
}
