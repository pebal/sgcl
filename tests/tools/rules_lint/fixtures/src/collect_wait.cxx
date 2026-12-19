// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): W1 belongs to the tests alone (RULES pitfall 33,
// DESIGN 848); the library's force_collect followed by a check is no finding. Each line with an "expect:" comment
// says what the lint must find on it; a line without one must give nothing. Read by the lint, never compiled into
// a program.
#include <sgcl/core/core.h>

using namespace sgcl;

struct Item {
    int value = 0;
};

bool library_wake(const weak_ptr<Item>& w) {
    collector::force_collect();  // expect: none: W1 is not read in the library
    return w.expired();
}
