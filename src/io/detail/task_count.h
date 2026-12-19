//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/settings.h>   // config::cache_line_size

#include <atomic>
#include <cstdint>

// io's count of one kind of the library's tasks, read by the tests (DESIGN
// 1034): written in every build by the thread that starts such a task, the
// worker that ends it and the collector's sweep thread (a frame let go of),
// so it lies on a cache line of its own (RULES 6), the struct aligned and
// padded to config::cache_line_size: nothing a hot path reads or another
// thread writes shares its line. Defined once in the library (`SGCL_API
// extern constinit` in src/io/watch_snapshot.h, the definition `constinit`
// in the task's unit)
namespace sgcl::inline v1::io::detail {
    struct alignas(config::cache_line_size) TaskCount {
        void started() noexcept {
            _running.fetch_add(1, std::memory_order_relaxed);
        }

        void ended() noexcept {
            _running.fetch_sub(1, std::memory_order_relaxed);
        }

        int64_t running() const noexcept {
            return _running.load(std::memory_order_relaxed);
        }

    private:
        std::atomic<int64_t> _running{0};
    };

    static_assert(sizeof(TaskCount) == config::cache_line_size, "a task count fills one line of config::cache_line_size, no more");
    static_assert(alignof(TaskCount) == config::cache_line_size, "a task count starts a line of its own");
}
