// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the third unit of U1's join across units (package
// 1481), whose body calls back the one src/bindings_defs.cxx holds: a cycle, undecided. A line with an "expect:"
// comment says what the lint must find on it; a line without one must give nothing.
#include "../sgcl/fixture/bindings.hxx"

namespace sgcl::fixture {
    void Joined::join_cycle_back() {
        join_cycle();
    }
}
