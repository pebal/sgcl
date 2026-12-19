// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a header of encoding (RULES 4 "Placement"), code I1:
// a lower module may be included.
#pragma once
#include "../core/fixture_core.hxx"  // expect: none: core is lower

namespace fixture_encoding {
    inline int middle() {
        return fixture_core::lowest() + 4;
    }
}
