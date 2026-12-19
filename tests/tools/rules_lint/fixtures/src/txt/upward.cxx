// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a unit of txt that reads txt's and slog's fixture
// headers, whose lines say what I1 finds there (RULES 4 "Placement"). A line without an "expect:" comment must give
// nothing.
#include "../../sgcl/txt/fixture_txt.hxx"    // expect: none
#include "../../sgcl/slog/fixture_slog.hxx"  // expect: none: slog has no rank

int text_and_log() {
    return fixture_txt::text() + fixture_slog::log();
}
