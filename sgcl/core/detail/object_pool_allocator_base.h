//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/heap.h>
#include <sgcl/core/detail/memory_counters.h>   // IWYU pragma: keep (needed by the build with assertions)
#include <sgcl/core/detail/merge_sort.h>   // IWYU pragma: keep (header_budget: no other header of sgcl/ includes it, nothing here uses it)
#include <sgcl/core/detail/metadata.h>
#include <sgcl/core/detail/object_allocator_base.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/page_allocator.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/states.h>   // IWYU pragma: keep (header_budget: no other header of sgcl/ includes it, nothing here uses it)
#include <sgcl/core/detail/types.h>

#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::detail {
    // Objects of one type up to a page in size. Slots come from the free
    // bitmap in the page header: while a thread owns a page (page->owned) it
    // is the only writer of that bitmap, so allocation is two countr_zero and
    // a bit clear with no atomic operation. The collector records freed slots
    // in the states and rebuilds the bitmap only for pages nobody owns, right
    // before putting them into the per-type buffer.
    // Lines of its own (RULES 6, DESIGN 1645): every allocation writes
    // _free_word and the slot's state through this object, and the
    // allocators of different threads, made by plain new beside other
    // blocks, shared lines with each other's or with other threads' data:
    // 24 threads of 32-byte objects ran 5 runs of 40 at 1.2 to 1.4 times
    // the median time, none of 40 aligned (with the page buffer tested
    // before its lock, object_pool_allocator_base.cpp: _next_page). The
    // offsets are unchanged; the size rounds up to whole lines of
    // config::cache_line_size, 184 bytes to 256, one such object per thread
    // and type (thread.cpp: _make_pool_allocator).
    class alignas(config::cache_line_size) ObjectPoolAllocatorBase
    : public ObjectAllocatorBase {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(ObjectPoolAllocatorBase) == 256);
            static_assert(alignof(ObjectPoolAllocatorBase) == 128);
            static_assert(offsetof(ObjectPoolAllocatorBase, _free_word) == 24);
            static_assert(offsetof(ObjectPoolAllocatorBase, _word_base) == 32);
            static_assert(offsetof(ObjectPoolAllocatorBase, _word_states) == 40);
            static_assert(offsetof(ObjectPoolAllocatorBase, _object_size) == 48);
            static_assert(offsetof(ObjectPoolAllocatorBase, _current_page) == 56);
            static_assert(offsetof(ObjectPoolAllocatorBase, _stack_seen) == 64);
            static_assert(offsetof(ObjectPoolAllocatorBase, _free_bits) == 72);
            static_assert(offsetof(ObjectPoolAllocatorBase, _summary) == 80);
            static_assert(offsetof(ObjectPoolAllocatorBase, _summary_count) == 88);
            static_assert(offsetof(ObjectPoolAllocatorBase, _cursor) == 92);
            static_assert(offsetof(ObjectPoolAllocatorBase, _headers) == 112);
            static_assert(offsetof(ObjectPoolAllocatorBase, _header_count) == 176);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
    public:
        // Rebuilds the free bitmap and the summary of a page from its states;
        // true when every slot is free. On a page no mutator owns: by the
        // collector (parallel over pages in _release_unused_pages) and by
        // the releaser (a buffer's waiting pages, under its lock: _free).
        SGCL_API static bool rebuild_free_bitmap(Page* page) noexcept;

        // The allocator of one pool on one thread, described by the pool's
        // Metadata: its header slab, its buffer of emptied pages, its kind.
        // The code is the same for every type (it was per type: the header
        // cache, the page header and the destructor, ~540 bytes each);
        // every type keeps its own pool.
        SGCL_API ObjectPoolAllocatorBase(PageAllocator& pa, std::atomic<Page*>& pages, StackRecord& stack_record, Metadata& m) noexcept;

        // The releaser's thread (Metadata::free of a pool type, collector.h:
        // PageReleaser, which passes a non-empty list of one pool's pages
        // of a batch): the detached ones (is_used lowered by the collector:
        // every slot free) to the heap, the others (bitmaps rebuilt by the
        // collector) into the buffer the allocators of every thread refill
        // from
        SGCL_NOINLINE static void free_pool_pages(Page* pages) noexcept {
            _free(pages, pages->metadata->pages_buffer);
        }

        // The pages of the buffers found entirely free by the releases so
        // far, out of their buffers and on no list (on_empty_list still
        // raised, so no sweep takes them again): the collector detaches
        // them from its arrays at its next release and gives them back to
        // the heap then (collector.h: _release_unused_pages). The
        // releaser's thread and the collector's take turns at it (the
        // collector waits for the releaser first).
        SGCL_VISIBLE SGCL_INLINE_HOT static Page*& late_empty_pages() noexcept {
            static Page* pages = nullptr;
            return pages;
        }

        SGCL_API SGCL_NOINLINE ~ObjectPoolAllocatorBase() noexcept override;

        // Hot path: the current bitmap word and the address of its first slot
        // live in this object (the owning thread is the only writer of the
        // page's bitmap, so the page copy is refreshed only when the word is
        // exhausted or the page is given up).
        // The slot comes out in state UniqueLock, with the epoch's parity
        // (page.h: unique_state), and with the page's object_created flag
        // raised: the maker need not look the page up. The flag is stored
        // on every allocation, after the state, not only when it reads as
        // down: the registration lowers it with an exchange (acq_rel) and
        // reads the states right after, so a store of the flag skipped on
        // a read that saw it still up could leave the collector without
        // the state (still in this thread's store buffer) and without the
        // flag, the slot unregistered until another allocation on the
        // page and its targets, held by it alone, lost at the next sweep.
        // Stored unconditionally, the exchange either reads this store
        // (synchronizing with it: the state is visible to the reads that
        // follow) or precedes it, leaving the flag up for the next
        // registration. The line is this thread's while it allocates: a
        // byte store, no atomic operation, and the load with its branch
        // gone from the loop (measured, benchmarks/core/allocation.cpp: 5.0 to
        // 3.4 ns per allocation on one thread, 9.3 to 7.2 on 24).
        // `init` runs on the slot before the state is stored: the slot is
        // still free then, invisible to the collector (a free slot is
        // unregistered, and no scan, hazard or map reaches one), so the
        // maker writes a buffer's header with plain stores (an object's
        // slot needs nothing: maker.h, _init).
        // The store of the flag is the release that publishes the init and
        // the state, of this allocation and of every one before it on
        // this thread: the registration's exchange (and the acquire load
        // of _register_late) synchronizes with it before the states are
        // read, so the state itself is stored relaxed, as the state of a
        // large object is (page.h: set_state<UniqueLock>). What the
        // constructor writes after this call is what the collector may
        // still see half done: zero or the final value.
        template<class Init>
        void* alloc(size_t, Init&& init) noexcept {
            if constexpr(config::stack_sp == 2) {
                record_stack(_stack_record, _stack_seen);
            }
            auto free = _free_word;
            if (!free) {
                _refill();
                free = _free_word;
            }
            auto bit = std::countr_zero(free);
            _free_word = free & (free - 1);
            auto p = (void*)(_word_base + bit * _object_size);
#if !defined(NDEBUG)
            debug_thread_allocations.bytes += _object_size;   // memory_counters.h: Debug only
            ++debug_thread_allocations.count;
            debug_process_allocated_bytes.fetch_add(_object_size, std::memory_order_relaxed);
#endif
#if defined(SGCL_ASAN)
            SGCL_ASAN_UNPOISON(p, _metadata.user_size);   // the object's bytes; the redzone stays poisoned (os.h: SGCL_ASAN)
#endif
            init(p);
            _word_states[bit].store(Page::unique_state(), std::memory_order_relaxed);
            _current_page->object_created.store(true, std::memory_order_release);
            return p;
        }

    private:
        // what alloc() touches first, on one line
        Page::Flag _free_word = 0;
        uintptr_t _word_base = 0;
        std::atomic<State>* _word_states = nullptr;   // the states of the current word's slots
        size_t _object_size = 0;
        Page* _current_page = {nullptr};
        uint64_t _stack_seen = 0;   // the epoch of this allocator's last stack record (heap.h: record_stack)
        Page::Flag* _free_bits = {nullptr};
        uint64_t* _summary = {nullptr};
        unsigned _summary_count = 0;
        unsigned _cursor = 0;
        PageAllocator& _page_allocator;
        Metadata& _metadata;   // the pool's; its pages_buffer is the pool's buffer of emptied pages

        // Headers cached per thread and pool, refilled from the pool's slab
        // in batches so that page turnover on many threads does not
        // serialize on the slab mutex.
        static constexpr unsigned HeaderCacheSize = 8;
        void* _headers[HeaderCacheSize];
        unsigned _header_count = 0;

        // The mutex of every per-type page buffer: buffers_mutex in
        // object_pool_allocator_base.cpp, where it is taken

        // The header of a fresh page, from a cache of headers taken from
        // the pool's slab a few at a time (one lock per batch). Once per
        // page.
        SGCL_API SGCL_NOINLINE Page* _create_page_parameters(void* data);

        // Loads a word with a free slot: the next one of the current page,
        // or the first of the next page.
        void _refill() noexcept {
            if constexpr(config::stack_sp == 3) {
                record_stack(_stack_record, _stack_seen);
            }
            if (_current_page) {
                // the cached word is exhausted: reflect it in the page
                _free_bits[_cursor] = 0;
                _summary[_cursor / 64] &= ~(uint64_t(1) << (_cursor % 64));
                if (_next_cursor()) {
                    _load_word();
                    return;
                }
                _current_page->owned.store(false, std::memory_order_release);
                // let go of it before the allocation below, which may run a
                // collection (the memory ceiling: page_allocator.h): with the page still
                // named here, the next refill wrote the bitmap of a page the
                // collector had taken back and handed out a slot past its end
                _current_page = nullptr;
            }
            auto page = _next_page();
            _current_page = page;
            _free_bits = page->free_bits();
            _summary = page->summary();
            _summary_count = page->summary_count();
            _object_size = page->metadata->object_size;
            _cursor = 0;
            _next_cursor();
            _load_word();
        }

        // Moves the cursor to the next Flags word with a free slot (the
        // summary has a bit per word, kept exact by both writers).
        SGCL_API bool _next_cursor() noexcept;

        // The word at the cursor into the hot fields: its bits, the address
        // of its first slot, its states
        SGCL_INLINE_HOT void _load_word() noexcept {
            _free_word = _free_bits[_cursor];
            _word_base = _current_page->data + (uintptr_t)_cursor * Page::FlagBitCount * _object_size;
            _word_states = _current_page->states() + (size_t)_cursor * Page::FlagBitCount;
        }

        // The next page to allocate from: one the collector emptied, from
        // the type's buffer (the lowest address first), else a fresh one
        // from the thread's page cache, its header made and published on
        // the thread's list for the collector
        SGCL_API Page* _next_page() noexcept;

    protected:
        // The releaser's thread, under the lock of the buffers: rebuilds
        // the free bitmap of every page on the list (no mutator owns one)
        // from its states; the entirely free ones move to `empty_pages`,
        // the others stay on `pages` for the buffer.
        SGCL_API static void _remove_empty(Page*& pages, Page*& empty_pages) noexcept;

        // The releaser's thread: returns the pages of a list, detached by
        // the collector, to the heap. The headers stay valid until the
        // collector deletes them, at its next release. Not zeroed: the next
        // type the page is issued to zeroes it if its pointer map needs
        // zeros (_next_page). Counted free by the collector, when it
        // detached them (collector.h: _release_unused_pages).
        SGCL_API static void _free(Page* pages) noexcept;

        // The releaser's thread: of `pages`, the detached ones (every slot
        // free) go to the heap, the others, their bitmaps rebuilt by the
        // collector, into the buffer; the buffer's own pages are rebuilt
        // here under the lock, since the collector freed more of their slots
        // while they waited, and the ones found entirely free leave the
        // buffer for late_empty_pages(). The collector's sweep, which
        // counts the freed slots this rebuild resets, waits for the
        // releaser before it starts.
        SGCL_API static void _free(Page* pages, std::atomic<Page*>& pages_buffer) noexcept;
    };
}
