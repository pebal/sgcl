// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a header of slog, a module RULES 4's order does not
// name ("Placement"), code I1: neither checked nor counted.
#pragma once
#include "../net/fixture_net.hxx"  // expect: none: slog has no rank

namespace fixture_slog {
    inline int log() {
        return fixture_net::high();
    }
}
