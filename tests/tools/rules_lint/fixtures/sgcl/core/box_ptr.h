// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), package 1459: a file of tools/lint_shared_ptr.py's
// exception list (its ALLOWED, the to_shared interop of DESIGN 71), under the path the list names. C1 leaves out a
// std::shared_ptr or std::weak_ptr there, as lint_shared_ptr does (one list: the test holds the tool's equal to
// it); any other std container of tracked elements stays C1's. Read by src/roads_shared.cxx. Each line with an
// "expect:" comment says what the lint must find on it; a line without one must give nothing.
#pragma once
#include <sgcl/core/core.h>
#include <memory>
#include <vector>

namespace sgcl::fixture_shared::detail {
    struct Held {
        string name;
    };
    inline size_t shared_interop() {
        std::shared_ptr<Held> p;  // expect: none: the file of the interop // std-shared: C1 follows lint_shared_ptr's list
        // lint-handles: ok a fixture of the rules lint, named as the interop's file: C1 still reads its other forms
        std::vector<Held> v;      // expect: C1
        return v.size() + (p ? 1 : 0);
    }
}
