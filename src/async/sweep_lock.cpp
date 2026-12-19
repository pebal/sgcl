//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The report of a section under a lock a destructor of the sweep takes that
// allocated managed memory (src/async/sweep_lock.h; RULES 3.8, DESIGN 1233)
#include <src/async/sweep_lock.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace sgcl::inline v1::async::detail {
    constinit std::atomic<void (*)(const char*, const char*, unsigned, size_t)> sweep_lock_test_hook = {nullptr};

    void sweep_lock_found(const char* name, const char* file, unsigned line, size_t allocations) noexcept {
        if (auto hook = sweep_lock_test_hook.load(std::memory_order_acquire)) {
            hook(name, file, line, allocations);
            return;
        }
        std::fprintf(stderr, "sgcl: %zu managed allocation(s) under %s, which a destructor of the sweep takes (taken at %s:%u; RULES 3.8)\n", allocations, name, file, line);
        std::abort();
    }
}
