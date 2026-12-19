//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/memory_counters.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/memory_counters.h>
#include <sgcl/core/detail/settings.h>

#include <atomic>
#include <cstddef>

namespace sgcl::inline v1::detail {
    alignas(config::cache_line_size) constinit std::atomic<size_t> MemoryCounters::_alloc = {0};

    alignas(config::cache_line_size) constinit std::atomic<size_t> MemoryCounters::_free = {0};

    alignas(config::cache_line_size) constinit std::atomic<size_t> MemoryCounters::_alloc_at_cycle = {0};

    constinit std::atomic<size_t> MemoryCounters::_free_at_cycle = {0};

    constinit std::atomic<size_t> MemoryCounters::_last_alloc = {0};

    constinit std::atomic<size_t> MemoryCounters::_live_after_cycle = {0};

    constinit std::atomic<ptrdiff_t> MemoryCounters::_plain_after_cycle = {0};

    constinit MemoryCounters::PlainCounters MemoryCounters::_plain = {{0}, {0}};

    constinit thread_local DebugThreadAllocations debug_thread_allocations = {0, 0};

    alignas(config::cache_line_size) constinit std::atomic<size_t> debug_process_allocated_bytes = {0};
}
