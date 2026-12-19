//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/io/progress.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/io/progress.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>

namespace sgcl::inline v1::io {
    namespace detail {
        struct ProgressState {
            std::atomic<uint64_t> done = {0};
            std::atomic<uint64_t> total = {0};
            std::atomic<int64_t> last_draw = {0};   // ns of the steady clock: 0 draws the first at once
            std::atomic<bool> finished = {false};
            std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
            progress_options options;
            bool terminal = false;
            int columns = 80;
            std::mutex drawing;
        };
    }
}
