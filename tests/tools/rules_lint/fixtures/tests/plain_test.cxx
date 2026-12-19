// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a unit of the tests that makes a record of the
// library's headers managed; M1 reads only what the library makes (sgcl/fixture/plain.hxx: MadeInTests, none).
#include "../sgcl/fixture/plain.hxx"

using namespace sgcl;
using namespace sgcl::fixture;

void made_in_tests() {
    tracked_ptr<MadeInTests> t = make_tracked<MadeInTests>();
    t->v.push_back(1);
}
