// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): W8 (package 1506), what src/sweep_locks.cxx and
// src/sweep_locks_far.cxx share: a lock a destructor the collector runs takes (Shared::lock, taken by ~Item in
// src/sweep_locks.cxx, where Item is made managed) and one no such destructor takes (Other::lock).
#pragma once

#include <sgcl/core/core.h>

#include <mutex>

namespace sgcl::fixture_sweep_locks {
    struct Shared {
        static std::mutex lock;
        static int count;
    };
    struct Other {
        static std::mutex lock;
        static int count;
    };
    struct Node {
        int v = 0;
    };
}
