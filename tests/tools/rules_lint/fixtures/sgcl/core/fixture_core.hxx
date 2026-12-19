// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a header of core: the lowest module includes no other
// (RULES 4 "Placement"), code I1. A line without an "expect:" comment must give nothing.
#pragma once

namespace fixture_core {
    inline int lowest() {
        return 0;
    }
}
