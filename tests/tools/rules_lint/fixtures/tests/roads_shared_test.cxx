// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), package 1459, a unit of the fixture tree's tests: a
// test that checks the library against std marks its use of std's shared ownership on its line with the mark of
// tools/lint_shared_ptr.py and the reason, and C1 leaves out a std::shared_ptr or std::weak_ptr on such a line, as
// lint_shared_ptr does; a line without the mark (a copy whose type is deduced, which lint_shared_ptr does not see)
// stays C1's. Each line with an "expect:" comment says what the lint must find on it; a line without one must give
// nothing.
#include <sgcl/core/core.h>
#include <memory>
#include <vector>

using namespace sgcl;

namespace {
    struct Node {
        tracked_ptr<int> p;
    };
    size_t against_std() {
        std::vector<std::shared_ptr<Node>> unmanaged;  // expect: none: marked // std-shared: C1 follows lint_shared_ptr's marks
        unmanaged.push_back(nullptr);  // expect: C1
        auto copy = unmanaged[0];  // expect: C1
        return unmanaged.size() + (copy ? 1 : 0);
    }
}
size_t roads_shared_use() { return against_std(); }
