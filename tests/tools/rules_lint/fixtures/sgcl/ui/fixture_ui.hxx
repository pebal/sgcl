// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a header of ui, which nothing includes (RULES 4
// "Placement"), code I1.
#pragma once

namespace fixture_ui {
    inline int top() {
        return 10;
    }
}
