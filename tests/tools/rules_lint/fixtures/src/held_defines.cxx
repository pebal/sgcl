// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py, case 30): a unit that defines a function
// sgcl/fixture/held.hxx declares and its inline held_caller calls (DESIGN 1290). Under a precompiled header holding
// held.hxx, the header's compile read held_caller without this body; the plugin walks this unit whole, so that E4
// at held_caller's call follows the body given here, as the plain compile does. Each line with an "expect:" comment
// says what the lint must find on it; a line without one must give nothing.
#include "../sgcl/fixture/held.hxx"

int sgcl::fixture_held::held_defined(int x) {
    if (x > 100) throw std::runtime_error("large");  // expect: none: not noexcept
    return x;
}
