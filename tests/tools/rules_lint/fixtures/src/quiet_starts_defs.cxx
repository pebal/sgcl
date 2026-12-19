// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the bodies of the two starts src/quiet_starts.cxx
// calls without holding them (package 1506). The workers' start lets the thread's refusal out of a handler that
// reads the QuietWakes count, so its summary is a typed rethrow a quiet scope takes; the pool's lets it out with its
// type. Nothing here is noexcept: no line gives a row.
#include "quiet_starts.hxx"

namespace sgcl::fixture_quiet {
    thread_local unsigned quiet_count = 0;

    bool FarWorkers::start_for(bool quiet) {
        try {
            try {
                all.emplace_back([] {});
            } catch (...) {
                throw;
            }
            return true;
        } catch (const std::system_error&) {
            if (!quiet && quiet_count == 0) {
                throw;
            }
            return false;
        }
    }

    void FarPool::start() {
        try {
            threads.emplace_back([] {});
        } catch (...) {
            if (alone) {
                throw;
            }
        }
    }
}
