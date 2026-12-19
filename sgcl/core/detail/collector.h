//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// What the headers' inline code needs of the collector. The Collector
// itself (its thread, its helpers, the lists of a cycle, the statistics,
// and the mutexes and condition variables they need) is the library's own:
// src/core/detail/collector.h (DESIGN 571 addendum).
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/types.h>

#include <atomic>
#include <cassert>

namespace sgcl::inline v1::detail {
    // Made on first use and never destroyed, like the heap (heap.h:
    // Heap::instance): a static destructor may still use the library after
    // the main thread's exit (a global unique_ptr's object making objects:
    // unique_ptr.md), and a global constant-initialized before the
    // collector's first use is destroyed after a static collector, whose
    // destroyed mutex the next wake locked (std::terminate:
    // tests/core/engine_exit.cpp)
    SGCL_API Collector& collector_instance() noexcept;

    SGCL_INLINE_HOT void collector_init() noexcept {
        collector_instance();
    }

    SGCL_API void terminate_collector() noexcept;

    // The wake of an allocation that took a page past the wake rule
    // (page_allocator.h, object_allocator.h): Collector::waking_up
    // (src/core/detail/collector.h), the mutex only when the collector sleeps
    SGCL_API void waking_up_collector() noexcept;

    // Before an allocation fails at the memory ceiling: a cycle, waited
    // for, may free enough. Not on a thread that is sweeping: a destructor
    // run by the sweep that allocates would wait for the cycle it is part
    // of (the collector thread, or a helper the collector waits for), and
    // the program ends there at once (heap.h: out_of_managed_memory). Nor
    // on a thread holding a pause_guard: the request locked the mutex the
    // guard holds, and no cycle runs before the guard is let go
    // (tests/core/engine_exit.cpp).
    SGCL_API void collect_for_allocation() noexcept;

    // The object a unique_ptr owns (unique_deleter.h) or a coroutine's
    // frame (coroutine.h) destroyed now, on the owner's thread: its
    // destructor runs (Collector::_destroy: the metadata's destroy
    // function, none for a buffer) and the slot is left to the sweep in
    // state Destroyed
    SGCL_INLINE_HOT void delete_unique(const void* p) noexcept {
        assert(p != nullptr);
        auto page = Page::page_of(p);
        auto index = page->index_of(p);
        if (auto destroy = page->metadata->destroy) {
            destroy(page->pointer_of(index));
        }
        page->states()[index].store(State::Destroyed, std::memory_order_release);
        SGCL_TSAN_RELEASE(page);   // the collector reads the state with a fence before it lets the page go (_release_unused_pages)
    }
}
