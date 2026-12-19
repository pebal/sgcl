// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a public header read as C++23 (its unit's name ends
// in 23): std::from_range_t, a tag RULES 4 names beside the in_place tags, is no S1 finding. Each line with an
// "expect:" comment says what the lint must find on it; a line without one must give nothing.
#pragma once
#include <ranges>
#include <vector>

namespace sgcl::fixture {
    void build(std::from_range_t tag);                // expect: none: a tag RULES 4 names
    std::vector<int> collect(std::from_range_t tag);  // expect: S1: the tag passes, std::vector does not
}
