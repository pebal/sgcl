//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/object_pool_allocator_base.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/cell_block.h>
#include <sgcl/core/detail/collector.h>   // IWYU pragma: keep (collector_init, which the allocators' base calls (object_allocator_base.h))
#include <sgcl/core/detail/heap.h>
#include <sgcl/core/detail/merge_sort.h>
#include <sgcl/core/detail/metadata.h>
#include <sgcl/core/detail/object_allocator_base.h>
#include <sgcl/core/detail/object_pool_allocator_base.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/page_allocator.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/states.h>
#include <sgcl/core/detail/types.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>
#include <vector>

namespace sgcl::inline v1::detail {
    namespace {
        // Guards every per-type page buffer. Taken only when a thread has run
        // out of slots in its current page.
        // Made on first use and never destroyed, like the heap: threads
        // still running when main returns (detached ones, a library's) take
        // pages while the static destructors run, and a static mutex was
        // destroyed under them (mutex lock failed: Invalid argument,
        // std::terminate; tests/core/engine_exit.cpp)
        SGCL_NOINLINE std::mutex& buffers_mutex() noexcept {
            static auto* mutex = new std::mutex;
            return *mutex;
        }
    }

    bool ObjectPoolAllocatorBase::rebuild_free_bitmap(Page* page) noexcept {
        assert(!page->owned.load(std::memory_order_acquire));
        auto states = page->states();
        auto free_bits = page->free_bits();
        auto count = page->flags_count();
        auto objects = page->object_count;
        auto summary = page->summary();
        std::memset(summary, 0, sizeof(uint64_t) * page->summary_count());
        unsigned free_count = 0;
        for (unsigned w = 0; w < count; ++w) {
            Page::Flag free = 0;
            auto base = w * Page::FlagBitCount;
            auto limit = std::min<unsigned>(Page::FlagBitCount, objects - base);
            // eight states per step (states.h); the bytes past the last
            // object lie in the rounded states area and are masked off
            for (unsigned b = 0; b < limit; b += 8) {
                free |= Page::Flag(States8::free(States8::load(states + base + b))) << b;
            }
            if (limit < Page::FlagBitCount) {
                free &= (Page::Flag(1) << limit) - 1;
            }
            free_bits[w] = free;
            if (free) {
                summary[w / 64] |= uint64_t(1) << (w % 64);
                free_count += std::popcount(free);
            }
        }
        page->unused_counter_gc = 0;
        page->unissued.store(0, std::memory_order_relaxed);   // the bitmap says it all now (DESIGN 602)
        page->all_free = free_count == objects;
        return page->all_free;
    }

    SGCL_NOINLINE ObjectPoolAllocatorBase::~ObjectPoolAllocatorBase() noexcept {
        while (_header_count) {
            _metadata.header_slab->free(_headers[--_header_count]);
        }
        if (_current_page) {
            // write the cached word back; the slots still free stay free
            // for the collector to pick up once the page has enough of them
            _free_bits[_cursor] = _free_word;
            // and count them for it (DESIGN 602): the release of a page
            // asks for more than half of its slots unused, and the sweep
            // counts only the slots it freed, so a page let go with most
            // of its slots never handed out (a thread that made one object
            // and ended) was never released and never refilled from: 64 KB
            // lost per such thread. Once per page at the thread's exit;
            // stored before the release below, which the collector's
            // acquire load of `owned` reads before it reads the count
            unsigned free = 0;
            for (unsigned w = 0, words = _current_page->flags_count(); w < words; ++w) {
                free += (unsigned)std::popcount(_free_bits[w]);
            }
            _current_page->unissued.store(free, std::memory_order_relaxed);
            _current_page->owned.store(false, std::memory_order_release);
        }
    }

    SGCL_NOINLINE auto ObjectPoolAllocatorBase::_create_page_parameters(void* data) -> Page* {
        if (!_header_count) {
            _metadata.header_slab->alloc(_headers, HeaderCacheSize);
            _header_count = HeaderCacheSize;
        }
        auto mem = _headers[--_header_count];
        // a page of blocks of cells: every word its own address, the
        // free state of every slot of every block, once (cell_block.h)
        if (_metadata.is_cell_block) {
            CellBlock::fill_page(data, config::page_size);
        }
        return new(mem) Page(&_metadata, (uintptr_t)data);
    }

    bool ObjectPoolAllocatorBase::_next_cursor() noexcept {
        for (unsigned w = 0; w < _summary_count; ++w) {
            if (_summary[w]) {
                _cursor = w * 64 + std::countr_zero(_summary[w]);
                return true;
            }
        }
        return false;
    }

    auto ObjectPoolAllocatorBase::_next_page() noexcept -> Page* {
        if (os::forked_child.load(std::memory_order_relaxed)) [[unlikely]] {
            os::fail_after_fork("a managed allocation");   // before the copied locks (os.h)
        }
        if constexpr(config::stack_sp == 1) {
            record_stack(_stack_record, _stack_seen);
        }
        Page* page = nullptr;
        // The buffer read before its lock, and again under it (DESIGN
        // 1645): the lock is every type's, and a refill took it even when
        // the type's buffer was empty, as it mostly is; contended, the
        // takes of a lock held for tens of nanoseconds convoyed through
        // the kernel (24 threads of 32-byte objects, with the allocators
        // on lines of their own beside it: 10.9 against 10.2 ns an
        // allocation, medians of 40 runs, and 0.29 against 0.22 s of
        // system time). The cost is peak memory: the stalls on the lock
        // held the allocators back while a cycle ran, and without them
        // more garbage waits for the sweep (the same case's peak, medians
        // of 20 runs: 47 MB without the test, 93 MB with it, 55 MB with
        // the lines alone; run by run the peak falls as the time in the
        // kernel on the lock rises). Buying it back by a stall would pace
        // allocation, which the library never does. The test reads
        // nothing of a page, only whether
        // the word is null, and every page is read under the lock alone:
        // a null that is stale sends this refill to the heap for a fresh
        // page, and the page pushed meanwhile stays in the buffer for a
        // later refill, of this thread or another, or for the releaser's
        // rebuild of the buffer (_free: _remove_empty), as any buffered
        // page is; a word that is stale the other way is read again
        // under the lock, which pops it or finds the buffer empty.
        if (_metadata.pages_buffer.load(std::memory_order_relaxed)) {
            // Slow path (once per page): a mutex instead of a lock-free
            // pop, which read page->next_empty of a page another thread
            // may already have popped and filled with objects (ABA).
            std::lock_guard<std::mutex> lock(buffers_mutex());
            page = _metadata.pages_buffer.load(std::memory_order_relaxed);
            if (page) {
                _metadata.pages_buffer.store(page->next_empty, std::memory_order_relaxed);
            }
        }
        if (page) {
            // owned before on_empty_list: the collector reads them in the
            // opposite order, so it never sees a buffered page as loose
            page->owned.store(true, std::memory_order_release);
            page->on_empty_list.store(false, std::memory_order_release);
            return page;
        }
        auto data = _page_allocator.alloc();
#if defined(SGCL_ASAN)
        SGCL_ASAN_UNPOISON(data, config::page_size);   // for the zeroing and the cells below: the page's last use left it poisoned
#endif
        // Zeros where the collector reads them: every page a type whose
        // pointer map still has an offset takes from the heap is zeroed
        // here, on the allocating thread, before the page is published
        // (the heap does not zero a page given back: _free). A type
        // whose map reads empty never needs zeros again (child_pointers.h:
        // the map only loses offsets; a conservative type's stays full).
        // A page fresh from the system pays its first touch here, which
        // the type's objects would pay anyway. A page of cells is filled
        // whole by _create_page_parameters.
        if (!_metadata.is_cell_block && _metadata.child_pointers.any.load(std::memory_order_relaxed)) {
            std::memset(data, 0, config::page_size);
        }
        page = _create_page_parameters(data);   // all slots free
#if defined(SGCL_ASAN)
        SGCL_ASAN_POISON(data, config::page_size);   // every slot free: alloc() unpoisons the one it hands out
#endif
        page->owned.store(true, std::memory_order_relaxed);
        Heap::set_pages(data, 1, page);
        // publish: the collector may exchange the list away at any time.
        // acq_rel (DESIGN 1184): a publication after a cycle's take reads
        // the take's exchange (collector.cpp: _take_new_pages, acq_rel), or
        // a later push in its release sequence, so the cycle's flip of the
        // epoch happens before every later read of this thread, the shade
        // of weak_ptr.h's _make_cell among them; once a page
        page->next = _pages.load(std::memory_order_relaxed);
        while (!_pages.compare_exchange_weak(page->next, page, std::memory_order_acq_rel, std::memory_order_relaxed)) {
        }
        return page;
    }

    void ObjectPoolAllocatorBase::_remove_empty(Page*& pages, Page*& empty_pages) noexcept {
        auto page = pages;
        Page* prev = nullptr;
        while(page) {
            auto next = page->next_empty;
            bool empty = rebuild_free_bitmap(page);
            if (empty) {
                page->next_empty = empty_pages;
                empty_pages = page;
                if (!prev) {
                    pages = next;
                } else {
                    prev->next_empty = next;
                }
            } else {
                prev = page;
            }
            page = next;
        }
    }

    void ObjectPoolAllocatorBase::_free(Page* pages) noexcept {
        std::vector<void*> data;
        for (auto page = pages; page; page = page->next_empty) {
            data.push_back((void*)page->data);
        }
        if (data.size()) {
            Heap::instance().free_pages(data.data(), (unsigned)data.size());
        }
    }

    void ObjectPoolAllocatorBase::_free(Page* pages, std::atomic<Page*>& pages_buffer) noexcept {
        Page* empty_pages = nullptr;
        {
            Page* kept = nullptr;
            for (auto page = pages; page; ) {
                auto next = page->next_empty;
                auto& list = page->is_used ? kept : empty_pages;
                page->next_empty = list;
                list = page;
                page = next;
            }
            pages = kept;
        }
        {
            std::lock_guard<std::mutex> lock(buffers_mutex());
            auto waiting = pages_buffer.load(std::memory_order_relaxed);
            _remove_empty(waiting, late_empty_pages());
            if (pages) {
                auto last = pages;
                while(last->next_empty) {
                    last = last->next_empty;
                }
                last->next_empty = waiting;
            } else {
                pages = waiting;
            }
            pages = merge_sort<&Page::next_empty>(pages);
            pages_buffer.store(pages, std::memory_order_relaxed);
        }
        if (empty_pages) {
            _free(empty_pages);
        }
    }

    ObjectPoolAllocatorBase::ObjectPoolAllocatorBase(PageAllocator& pa, std::atomic<Page*>& pages, StackRecord& stack_record, Metadata& m) noexcept
    : ObjectAllocatorBase(pages, stack_record)
    , _page_allocator(pa)
    , _metadata(m) {
    }
}
