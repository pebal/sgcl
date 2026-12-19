// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a unit that reads sgcl/fixture/two.hxx without its
// bodies. It instantiates TwoQueueState, whose push hands the maker's own word to TwoCore::arm, a function of
// src/two.cxx: R3's row stands where the driver sees that src/two.cxx printed arm's keep (DESIGN 1076). Its V12 rows
// of the header without bodies yield to the answers of src/two.cxx.
#include "../sgcl/fixture/two.hxx"

namespace sgcl::fixture {
    void two_queue_user() {
        auto q = tracked_ptr<TwoQueueState<int>>(make_tracked<TwoQueueState<int>>());
        q->self = q;
        q->push(1);
        q->push_weak(2);
        q->push_other(q, 3);
    }
}
