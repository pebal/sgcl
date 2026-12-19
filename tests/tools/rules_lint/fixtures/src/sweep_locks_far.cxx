// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): W8 across units (package 1506): the destructor that
// takes Shared::lock lies in src/sweep_locks.cxx, so the row here is the driver's, kept because that unit printed the
// member as a sweep lock; under Other::lock, which no unit's swept destructor takes, the row is dropped. Each line
// with an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include "sweep_locks.hxx"

namespace sgcl::fixture_sweep_locks {
    void far_allocates_under_lock() {
        std::lock_guard g(Shared::lock);
        auto n = make_tracked<Node>();  // expect: W8: another unit's swept destructor takes the lock
        ++Shared::count;
    }
    void far_allocates_under_other() {
        std::lock_guard g(Other::lock);
        auto n = make_tracked<Node>();
        ++Other::count;
    }
}
