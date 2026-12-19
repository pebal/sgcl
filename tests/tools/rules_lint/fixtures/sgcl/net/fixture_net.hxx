// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a header of net, the top of RULES 4's order with codec
// ("Placement"), code I1: it includes what lies below it, and never ui. Each line with an "expect:" comment says what
// the lint must find on it; a line without one must give nothing.
#pragma once
#include "../core/fixture_core.hxx"          // expect: none
#include "../encoding/fixture_encoding.hxx"  // expect: none
#include "../ui/fixture_ui.hxx"              // expect: I1: nothing includes ui

namespace fixture_net {
    inline int high() {
        return fixture_encoding::middle() + fixture_ui::top();
    }
}
