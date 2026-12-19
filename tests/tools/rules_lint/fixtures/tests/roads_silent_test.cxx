// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), package 1459, a unit of the fixture tree's tests: a
// line of the review's samples that breaks nothing a test would write (design-review-V-N, class N), which the roads
// of package 1459 leave silent. Each line with an "expect:" comment says what the lint must find on it; a line
// without one must give nothing.
#include <sgcl/core/core.h>
#include <sgcl/core/weak_ptr.h>

using namespace sgcl;

namespace {
    struct Watched {
        int n = 0;
    };
    weak_ptr<Watched> watch() {
        tracked_ptr<Watched> p = make_tracked<Watched>();
        return weak_ptr<Watched>(p);
    }
    bool collected_by_a_variable() {
        weak_ptr<Watched> w = watch();
        bool wait = false;
        collector::force_collect(wait);  // expect: none: the argument a variable that is false, contrived (N)
        return w.expired();
    }
}
bool roads_silent_use() { return collected_by_a_variable(); }
