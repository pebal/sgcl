// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the algorithms of std that take a buffer from
// operator new, over elements that hold a tracked word (RULES 3.11), code A1. Each line with an "expect:" comment
// says what the lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <algorithm>

using namespace sgcl;

void algorithms(vector<string>& names, vector<int>& numbers) {
    std::stable_sort(names.begin(), names.end());  // expect: A1
    std::stable_partition(names.begin(), names.end(), [](const string& s) { return s.empty(); });  // expect: A1
    std::inplace_merge(names.begin(), names.begin() + 1, names.end());  // expect: A1
    std::ranges::stable_sort(names);                                    // expect: A1
    std::stable_sort(numbers.begin(), numbers.end());  // expect: none: no tracked word in an int
    std::sort(names.begin(), names.end());             // expect: none: no buffer
    names.stable_sort();                               // expect: none: the library's own
}
