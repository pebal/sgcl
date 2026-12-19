//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// eventually(done): a test waits for a condition, not for a time
// (RULES, tests under load). The condition is asked every
// millisecond until it holds or the hang net passes: 30 seconds times the
// sanitizer's slowdown (sanitizer_slowdown.h), a net for a condition that
// never comes and never a measure of how soon it comes. Its last answer is
// returned, so that
//
//     ASSERT_TRUE(eventually([&] { return fired.load() == 3; }));
//
// fails only when the condition did not hold within the net.
#pragma once

#include <tests/common/sanitizer_slowdown.h>

#include <chrono>
#include <thread>

namespace test_wait {
    // The hang net: 30 s, times the sanitizer's slowdown
    inline std::chrono::steady_clock::duration hang_net() {
        return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(30.0 * sanitizer::slowdown));
    }

    template<class F>
    bool eventually(F&& done, std::chrono::steady_clock::duration net = hang_net()) {
        const auto end = std::chrono::steady_clock::now() + net;
        while (!done()) {
            if (std::chrono::steady_clock::now() >= end) {
                return done();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }
}
