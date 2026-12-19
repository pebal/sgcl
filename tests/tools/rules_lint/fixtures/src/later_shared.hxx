// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a state of src/ that two units read, for X3
// (package 1084). src/later.cxx writes hits and reads budget; src/later_user.cxx writes budget, so the row a unit
// that only reads budget would give is dropped by the driver. Each line with an "expect:" comment says what the
// lint must find on it; a line without one must give nothing.
#pragma once
#include <atomic>
#include <cstddef>

namespace sgcl::fixture {
    struct LaterSharedState {
        std::atomic<int> hits{0};
        size_t budget = 1;
        void hit();
        void tune(size_t n);
    };
}
