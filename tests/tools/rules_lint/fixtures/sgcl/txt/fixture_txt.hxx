// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a header of txt, of the second rank of RULES 4's
// order ("Placement"), code I1. Each line with an "expect:" comment says what the lint must find on it; a line without
// one must give nothing.
#pragma once
#include "../async/fixture_async.hxx"        // expect: none: the same rank
#include "../encoding/fixture_encoding.hxx"  // expect: I1: encoding is higher
#if 0
#include "../ui/fixture_ui.hxx"  // a branch the preprocessor skips: not seen
#endif

namespace fixture_txt {
    inline int text() {
        return fixture_async::same() + fixture_encoding::middle();
    }
}
