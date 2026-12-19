// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), package 1459, a public header of the fixture tree
// that src/roads_silent.cxx reads: a line of the review's samples that breaks nothing a program of the library would
// write (design-review-V-N, class N), which the roads of package 1459 leave silent. Each line with an "expect:"
// comment says what the lint must find on it; a line without one must give nothing.
#pragma once
#include <sgcl/core/core.h>
#include <utility>
#include <vector>

namespace sgcl::fixture_roads_silent {
    decltype(std::declval<std::vector<int>>()) spelled_by_decltype();  // expect: none: a decltype of declval, contrived (N)
}
