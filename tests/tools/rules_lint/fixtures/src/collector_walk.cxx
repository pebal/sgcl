// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the unit of the engine's fixture
// src/core/detail/collector.h, whose lines say what T5 finds there (package 1401). A line without an "expect:"
// comment must give nothing.
#include "core/detail/collector.h"

void collector_walk_fixture(sgcl::detail::Collector& c, sgcl::detail::Page* page) {
    sgcl::detail::ExpiryList* touched = nullptr;
    c.walk_before_r3(page, touched);
    c.walk_before_r4(page, touched);
    c.walk_fixed(page, touched);
    c.check_before_r3(page);
    c.check_fixed(page);
    c.expire_cells(page);
    c.own_list();
    sgcl::detail::Sweeper s;
    s.sweep(page);
}
