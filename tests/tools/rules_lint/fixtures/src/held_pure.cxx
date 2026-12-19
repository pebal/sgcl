// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py, case 30): a unit that gives the body of a pure
// virtual function sgcl/fixture/held.hxx declares, which the header's held_pure_call calls through the virtual
// dispatch (DESIGN 1290, fix round 1). Clang marks no such call as a use of the function, so under a precompiled
// header holding held.hxx the plugin walks this unit whole for the pure virtual function itself, and E4 at
// held_pure_call's call follows the body given here, as the plain compile does. Each line with an "expect:" comment
// says what the lint must find on it; a line without one must give nothing.
#include "../sgcl/fixture/held.hxx"

int sgcl::fixture_held::HeldPure::run(int x) {
    if (x > 0) throw std::runtime_error("positive");  // expect: none: not noexcept
    return x;
}
