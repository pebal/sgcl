// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the unit that writes LaterSharedState::budget, which
// src/later.cxx only reads (X3, package 1084: its {"field_written":...} line drops that unit's row).
#include "later_shared.hxx"

namespace sgcl::fixture {
    void LaterSharedState::tune(size_t n) {
        budget = n;
    }
}
