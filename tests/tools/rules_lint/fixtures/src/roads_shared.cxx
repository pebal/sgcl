// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), package 1459: the unit that reads
// sgcl/core/box_ptr.h, a file of tools/lint_shared_ptr.py's exception list. Outside the list a std::shared_ptr of a
// type holding a tracked word is C1's. Each line with an "expect:" comment says what the lint must find on it; a
// line without one must give nothing.
#include "../sgcl/core/box_ptr.h"

namespace sgcl::fixture_shared {
    size_t shared_use() {
        auto p = std::make_shared<detail::Held>();  // expect: C1 // std-shared: a fixture of C1 outside the interop's files
        return detail::shared_interop() + (p ? 1 : 0);
    }
}
