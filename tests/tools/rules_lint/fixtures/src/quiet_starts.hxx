// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the five starts of the library's threads (package
// 1506), what src/quiet_starts.cxx and src/quiet_starts_defs.cxx share. A QuietWakes of the fixture's own, whose
// constructor counts in a thread_local as the library's counts in async::detail::quiet_wakes, and the two starts
// whose bodies lie in src/quiet_starts_defs.cxx: the workers' (its handler reads the count) and the blocking pool's
// (it reads none).
#pragma once

#include <list>
#include <system_error>
#include <thread>
#include <vector>

namespace sgcl::fixture_quiet {
    extern thread_local unsigned quiet_count;
    class QuietWakes {
    public:
        QuietWakes() noexcept {
            ++quiet_count;
        }
        ~QuietWakes() {
            --quiet_count;
        }
        QuietWakes(const QuietWakes&) = delete;
        QuietWakes& operator=(const QuietWakes&) = delete;
    };
    struct WorkerThread
    : std::thread {
        using std::thread::thread;
    };
    // the scheduler's form, its _start_for in another unit
    struct FarWorkers {
        std::vector<WorkerThread> all;
        bool start_for(bool quiet);
    };
    // the blocking pool's form, its _start in another unit
    struct FarPool {
        std::list<std::thread> threads;
        bool alone = true;
        void start();
    };
}
