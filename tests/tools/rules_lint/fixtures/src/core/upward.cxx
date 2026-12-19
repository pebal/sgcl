// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a unit of core: a lower module never includes a higher
// one (RULES 4 "Placement"), code I1. A header outside the tree (the real library's) is not the fixture's. Each line
// with an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include "../../sgcl/core/fixture_core.hxx"  // expect: none
#include "../../sgcl/net/fixture_net.hxx"    // expect: I1: core includes net
#include "../../sgcl/time.hxx"               // expect: I1: an umbrella of a higher module
#include <sgcl/core/core.h>                  // expect: none: outside the fixtures' tree

int upward() {
    return fixture_net::high();
}
