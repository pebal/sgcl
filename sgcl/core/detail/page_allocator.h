//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/heap.h>
#include <sgcl/core/detail/memory_counters.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/types.h>

#include <cstddef>

namespace sgcl::inline v1::detail {
    // Per-thread cache of pages taken from the heap 8 at a time (one heap
    // mutex per 512 KB). Not a whole 2 MB chunk: a thread that takes all 32
    // pages drains the pool, so its next refill reaches for a fresh chunk
    // from the bump pointer and pays the page faults, while with a fraction
    // of a chunk the pages the collector frees come back to the pool in time
    // and the thread keeps cycling inside already-touched memory (measured:
    // +1 ns per 32-byte allocation for 32 pages; 4, 8 and 16 are equal).
    class PageAllocator {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(PageAllocator) == 72);
            static_assert(alignof(PageAllocator) == 8);
            static_assert(offsetof(PageAllocator, _cache) == 0);
            static_assert(offsetof(PageAllocator, _count) == 64);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
    public:
        static constexpr unsigned CacheSize = 8;

        SGCL_INLINE_HOT ~PageAllocator() noexcept {
            if (_count) {
                Heap::instance().free_pages(_cache, _count);
            }
        }

        // One page from the cache, the cache refilled from the heap when
        // empty. When the heap refuses (the commit limit, or out of address
        // space), a full collection and one more try; the program ends when
        // that fails too (heap.h: out_of_managed_memory, DESIGN 356): one of
        // the two places memory can run out, so that nothing above checks.
        // The collector is woken by the allocation that crosses the wake rule:
        // a cycle once the pages allocated since the last one, with the
        // counted plain bytes taken and not given back since, pass a quarter
        // of what the last one left in use, pages and counted plain bytes,
        // plus 16 pages (1 MB), or when the heap is near its ceiling.
        void* alloc() noexcept {
            auto& heap = Heap::instance();
            if (!_count) {
                _count = heap.alloc_pages(_cache, CacheSize);
                if (!_count) [[unlikely]] {
                    _count = _alloc_after_collection();
                }
            }
            auto since = MemoryCounters::add_alloc(1);
            bool wake = MemoryCounters::wake_due(since) || heap.under_pressure();   // memory_counters.h: wake_rule
            auto page = _cache[--_count];
            if (wake) {
                waking_up_collector();
            }
            return page;
        }

    private:
        SGCL_API SGCL_COLD unsigned _alloc_after_collection() noexcept;

        void* _cache[CacheSize];
        unsigned _count = 0;
    };
}
