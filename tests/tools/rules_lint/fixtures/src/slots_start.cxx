// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the start of the workers a channel's wake reaches
// (package 1481), in a unit of its own, as the scheduler's start lies in src/async/scheduler.cpp: a `throw;` of the
// thread's refusal (E7's table of std), the thread a class deriving from std::thread with its constructors, built in
// place by a vector's emplace_back, as the scheduler's WorkerThread is; and the body of Collect (fix round 1, D2), whose
// constructor binds its reference member to the caller's slot. No line gives a row.
#include "slots_shared.hxx"
#include <stdexcept>
#include <system_error>
#include <thread>
#include <vector>

namespace sgcl::fixture_slots {
    struct WorkerThread
    : std::thread {
        using std::thread::thread;
    };
    void start_workers() {
        std::vector<WorkerThread> workers;
        try {
            try {
                workers.emplace_back([] {});
            } catch (...) {
                throw;
            }
        } catch (const std::system_error&) {
            throw;
        }
        for (auto& w : workers) w.detach();
    }

    Collect::Collect(std::exception_ptr& e) noexcept
    : _error(e) {
    }
    void Collect::take() {
        try {
            throw std::runtime_error("collected");
        } catch (...) {
            _error = std::current_exception();
        }
    }
}
