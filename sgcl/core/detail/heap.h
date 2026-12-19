//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/types.h>

#include <atomic>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <mutex>    // Heap::_mutex, taken by the inline free_range
#include <vector>   // Heap's free chunks, has-free words and bins (members)

namespace sgcl::inline v1::detail {
    // The managed heap is one virtual range reserved at first use and backed
    // lazily. It is handed out in 64 KB pages taken from 2 MB chunks aligned
    // to 2 MB: a chunk is committed when first used and decommitted when every
    // page in it is free. A side table maps each page to its header, so
    // page_of() never touches the page and the collector never writes into
    // data pages while marking (headers live outside; fork/COW keeps working).
    //
    // Locating anything is shifts on (p - base): page index p >> 16, chunk
    // index p >> 21, page within chunk (p >> 16) & 31.
    // What the barrier and the allocators read at every store and every
    // slot, on a line of their own: the heap's range and tables, written
    // once, and the epoch, written by the collector at every flip. As
    // separate statics the linker laid them next to a mutex taken once per
    // page and the page counters written once per cycle, whose writes took
    // the line from every mutator (Heap::globals).
    // The range and the tables are atomics, read relaxed (the same loads
    // as plain fields): the heap is made at the first allocation, on any
    // thread, and a thread that never went through Heap::instance() may
    // test an address against the range meanwhile (a tracked_ptr's
    // Debug assert, Page::is_object, io's owner_of). The constructor
    // stores size last, with release; those tests load it with acquire
    // (contains_acquire, page_of_checked_acquire), so that a size read as
    // non-zero comes with the base and the tables, and a 0 reads as
    // outside the heap. With plain fields a thread could read the size
    // before the base (ARM) and take a stack address for one inside the
    // range, through a null table. The collector's thread starts after the
    // heap is made and the barrier gets managed pointers only: both stay
    // relaxed.
    struct alignas(config::cache_line_size) HeapGlobals {
        // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
        static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
            static_assert(sizeof(HeapGlobals) == 128);
            static_assert(alignof(HeapGlobals) == 128);
            static_assert(offsetof(HeapGlobals, base) == 0);
            static_assert(offsetof(HeapGlobals, size) == 8);
            static_assert(offsetof(HeapGlobals, table) == 16);
            static_assert(offsetof(HeapGlobals, biased_table) == 24);
            static_assert(offsetof(HeapGlobals, cards) == 32);
            static_assert(offsetof(HeapGlobals, epoch) == 40);
            static_assert(offsetof(HeapGlobals, epoch_byte) == 44);
            static_assert(offsetof(HeapGlobals, current_reachable) == 45);
            static_assert(offsetof(HeapGlobals, stack_epoch) == 48);
#pragma GCC diagnostic pop
        }
#endif
        // ABI layout end
        std::atomic<uintptr_t> base = {0};
        std::atomic<size_t> size = {0};
        std::atomic<std::atomic<Page*>*> table = {nullptr};
        std::atomic<std::atomic<Page*>*> biased_table = {nullptr};   // table - (base >> PageShift)
        std::atomic<std::atomic<uint8_t>*> cards = {nullptr};         // CardCount cards, one per 64 KB of address space (card_of)
        std::atomic<uint32_t> epoch = {1};             // the cycle number, advanced at the start of every cycle (page.h: flip_epoch)
        std::atomic<uint8_t> epoch_byte = {1};         // its low byte, for the cards
        // Reachable with the parity of the epoch, stored by the collector at
        // every flip: one byte load for the barrier (page.h: reachable_state)
        std::atomic<State> current_reachable = {State(State::Reachable | State::Parity)};
        // The cycle number in 64 bits, stored by the collector at every flip
        // after current_reachable (release): a thread that reads the new
        // value (acquire) reads the new current_reachable in every barrier
        // after it. The tag of a thread's stack record (record_stack): 64
        // bits so that a record never reads as current again (a 4-bit or a
        // 32-bit tag comes round while a thread waits, deep in its stack,
        // through enough cycles of the others).
        std::atomic<uint64_t> stack_epoch = {0};
    };

    class Heap {
    public:
        static constexpr size_t PageSize = config::page_size;
        static constexpr size_t ChunkSize = config::chunk_size;
        static constexpr unsigned PageShift = std::countr_zero(PageSize);
        static constexpr unsigned ChunkShift = std::countr_zero(ChunkSize);
        static constexpr unsigned PagesPerChunk = ChunkSize / PageSize;
        static_assert(PagesPerChunk == 32, "a chunk's free mask is a 32-bit word");

        // Never destroyed: the GC thread may still be returning pages while
        // the process runs its static destructors, and the range is meant to
        // live as long as the process anyway.
        SGCL_API static Heap& instance();

        // Write-barrier path: the pointer is known to be managed. The table
        // pointer is pre-biased by base >> PageShift, so this is one global
        // load, a shift and one load from a hot table.
        SGCL_INLINE_HOT static Page* page_of(const void* p) noexcept {
            return globals.biased_table.load(std::memory_order_relaxed)[(uintptr_t)p >> PageShift].load(std::memory_order_relaxed);
        }

        // For pointers of unknown origin (stack scanning): null when the
        // address is outside the heap or the page holds no object. Acquire
        // pairs with the release in set_pages: the header is complete.
        // The form for the collector (the heap was made before its thread)
        // and for the threads that synchronized with the heap's making (an
        // allocator, through Heap::instance(); a query under the pause).
        SGCL_INLINE_HOT static Page* page_of_checked(const void* p) noexcept {
            return _page_of_checked(p, globals.size.load(std::memory_order_relaxed));
        }

        // The same from a mutator that may not have made the heap, nor
        // synchronized with the thread that did (Page::is_object, io's
        // owner_of): the size with acquire (HeapGlobals)
        SGCL_INLINE_HOT static Page* page_of_checked_acquire(const void* p) noexcept {
            return _page_of_checked(p, globals.size.load(std::memory_order_acquire));
        }

        SGCL_INLINE_HOT static bool contains(const void* p) noexcept {
            return (uintptr_t)p - globals.base.load(std::memory_order_relaxed) < globals.size.load(std::memory_order_relaxed);
        }

        // contains() from a mutator, as page_of_checked_acquire (the Debug
        // asserts of tracked_ptr and of concurrent::queue)
        SGCL_INLINE_HOT static bool contains_acquire(const void* p) noexcept {
            auto size = globals.size.load(std::memory_order_acquire);
            return (uintptr_t)p - globals.base.load(std::memory_order_relaxed) < size;
        }

        SGCL_INLINE_HOT static uintptr_t base() noexcept {
            return globals.base.load(std::memory_order_relaxed);
        }

        SGCL_INLINE_HOT static size_t size() noexcept {
            return globals.size.load(std::memory_order_relaxed);
        }

        // Card marking for the young cycles (page.h: mark_card): one byte
        // per 64 KB of address space, in a table covering the whole user
        // address space (2 GB of virtual memory, backed by the system for
        // the pages a program touches: the cards of its heap and a page
        // or two for its stacks), so that the barrier's stamp is one
        // shift, one indexed load and, on a change, one store: no range
        // check, no page table, no page header. A store into a location
        // outside the heap (a stack: the rules allow no other place for a
        // tracked_ptr) stamps a card nothing reads. The index is masked to
        // the table, so an address beyond 47 bits aliases a card of
        // another region: a spurious stamp at worst, never a missed one.
        // The byte is the low byte of the epoch; the collector reads a
        // page (or a range of pages) as dirty when a card of it was stamped
        // in the current epoch or the one before, modulo 256: a card 256 or
        // 257 cycles old reads as dirty too, which costs a trace and never
        // a miss.
        static constexpr size_t CardCount = size_t(1) << (47 - PageShift);

        SGCL_INLINE_HOT static std::atomic<uint8_t>& card_of(const void* location) noexcept {
            return globals.cards.load(std::memory_order_relaxed)[((uintptr_t)location >> PageShift) & (CardCount - 1)];
        }

        SGCL_INLINE_HOT static void stamp_card(const void* location, uint32_t epoch) noexcept {
            if constexpr(!config::generational) {
                return;
            }
            auto& card = card_of(location);
            auto e = (uint8_t)epoch;
            if (card.load(std::memory_order_relaxed) != e) {
                card.store(e, std::memory_order_release);
            }
        }

        // The barrier's card stamp, with the epoch byte kept in the same
        // line of statics as the table's address
        SGCL_INLINE_HOT static void mark_card(const void* location) noexcept {
            auto& card = card_of(location);
            auto e = globals.epoch_byte.load(std::memory_order_relaxed);
            if (card.load(std::memory_order_relaxed) != e) [[unlikely]] {
                _stamp_slow(card);
            }
        }

        SGCL_INLINE_HOT static bool card_current(const void* location) noexcept {
            return card_of(location).load(std::memory_order_relaxed) == globals.epoch_byte.load(std::memory_order_relaxed);
        }

        // The stamp, out of line: in a region, the epoch read again behind
        // its fence (types.h: BarrierRegion), since a thread preempted here
        // across the flip stamped the old epoch after the next cycle's
        // dirty pass, and the cycle after that took the page for clean
        SGCL_API SGCL_NOINLINE static void _stamp_slow(std::atomic<uint8_t>& card) noexcept;

        SGCL_INLINE_HOT static void set_epoch(uint32_t epoch) noexcept {
            globals.epoch_byte.store((uint8_t)epoch, std::memory_order_relaxed);
        }

        SGCL_API static bool dirty_since_last(const void* data, size_t pages, uint32_t epoch) noexcept;

        // Publishes the header of one page, or of every page of a range.
        SGCL_API static void set_pages(const void* data, size_t pages, Page* page) noexcept;

        // Single pages for the pool allocators; fills up to `count` entries.
        SGCL_API unsigned alloc_pages(void** out, unsigned count);

        SGCL_API void free_pages(void* const* pages, unsigned count) noexcept;

        // Contiguous pages for objects larger than a page. The chunks the
        // trim advised reusable that the range covers whole take their
        // advice after the lock is released, before the range is returned
        // (heap.cpp: _alloc_range_locked)
        SGCL_API void* alloc_range(size_t pages);

        SGCL_INLINE_HOT void free_range(const void* data, size_t pages) noexcept {
            std::lock_guard<std::mutex> lock(_mutex);
            _free_range_locked(((uintptr_t)data - base()) >> PageShift, pages);
        }

        // Diagnostics: free page ranges outside the pool chunks.
        SGCL_API size_t free_range_count() noexcept;

        SGCL_INLINE_HOT size_t committed_bytes() const noexcept {
            return _committed_chunks.load(std::memory_order_relaxed) * ChunkSize;
        }

        // Hard cap on committed memory (0 = none); see config::heap_limit_percent.
        SGCL_INLINE_HOT size_t memory_limit() const noexcept {
            return _limit.load(std::memory_order_relaxed);
        }

        SGCL_INLINE_HOT void set_memory_limit(size_t bytes) noexcept {
            _limit.store(bytes, std::memory_order_relaxed);
        }

        // Above config::heap_pressure_percent of the limit.
        SGCL_INLINE_HOT bool under_pressure() const noexcept {
            auto limit = memory_limit();
            return limit && committed_bytes() * 100 >= limit * config::heap_pressure_percent;
        }

        SGCL_INLINE_HOT size_t reserved_bytes() const noexcept {
            return size();
        }

    private:
        struct Chunk {
            uint32_t free_mask;   // meaningful while in_pool: bit set = page free
            bool committed;
            bool in_pool;         // hands out single pages
            bool free_committed;  // entirely free, still committed
            bool reusable;        // decommitted with an advice that takes os::reuse() at the commit (Darwin)
            uint32_t free_epoch;  // trim() epoch in which it became free; trim() returns it config::heap_trim_idle_cycles epochs later
        };

        // A chunk taken for pages again: no longer idle for trim()
        SGCL_INLINE_HOT void _mark_in_use(size_t c) noexcept;

        // The runs of chunks a range takes back from the trim's advice,
        // noted under the lock and advised after it (heap.cpp)
        struct ReuseRuns;

        SGCL_API void _reuse_runs(const ReuseRuns& runs) noexcept;

        struct Range {            // free pages outside the pool chunks
            size_t first;
            size_t count;
        };

        SGCL_API Heap();

        ~Heap() = default;   // the range lives as long as the process

        SGCL_INLINE_HOT uintptr_t _chunk_address(size_t c) const noexcept {
            return base() + (c << ChunkShift);
        }

        SGCL_API bool _commit_chunk(size_t c) noexcept;

        SGCL_INLINE_HOT void _decommit_chunk(size_t c) noexcept;

        SGCL_INLINE_HOT void _set_has_free(size_t c, bool value) noexcept;

        SGCL_INLINE_HOT void* _take_page_from_chunk(size_t c) noexcept;

        // One page for a pool: from a pool chunk with a free page, else a
        // free chunk kept for the pools, else a fresh chunk from the bottom
        // of the range (the arrays' ranges come from the top), committed
        // on the way if the system needs it.
        SGCL_API void* _alloc_page_locked();

        // A pool page back to its chunk; a chunk with every page free leaves
        // the pool and waits, committed, for trim()
        SGCL_API void _free_page_locked(void* p) noexcept;

        // A range from the free ranges, first fit, else fresh chunks from
        // the top; the advised chunks it covers whole noted in `runs`
        SGCL_API void* _alloc_range_locked(size_t pages, ReuseRuns& runs);

        // A range of an array back to the bins, merged with its free
        // neighbours; the whole chunks inside the merged range wait for
        // trim()
        SGCL_API void _free_range_locked(size_t first, size_t count) noexcept;

    public:
        // What a trim leaves and did, for the collector's statistics
        // (collector::statistics: kept_bytes, returned_bytes; DESIGN 1161)
        struct TrimCounts {
            size_t kept_chunks;       // entirely free and still committed, after the trim
            size_t returned_chunks;   // decommitted by this trim
        };

        // GC thread, once per cycle: decommits chunks that have been free for
        // config::heap_trim_idle_cycles calls, keeping
        // config::heap_free_chunk_reserve of them; under memory pressure
        // every free chunk at once.
        SGCL_API TrimCounts trim() noexcept;

    private:
        SGCL_INLINE_HOT static Page* _page_of_checked(const void* p, size_t size) noexcept {
            auto offset = (uintptr_t)p - globals.base.load(std::memory_order_relaxed);
            return offset < size ? globals.table.load(std::memory_order_relaxed)[offset >> PageShift].load(std::memory_order_acquire) : nullptr;
        }

        SGCL_INLINE_HOT static unsigned _bin_of(size_t count) noexcept {
            return std::bit_width(count) - 1;
        }

        SGCL_INLINE_HOT void _tag(const Range& r, uint32_t pos) noexcept;

        SGCL_INLINE_HOT void _push(const Range& r) noexcept;

        SGCL_API void _remove(const Range& r) noexcept;

        // Adds a free range, coalesced with a free neighbour on either
        // side; returns the range the new one became part of.
        SGCL_API Range _insert_range(size_t first, size_t count) noexcept;

    public:
        SGCL_API static constinit HeapGlobals globals;
    private:

        os::Reservation _reservation;
        bool _needs_commit = false;
        size_t _page_count = 0;
        size_t _chunk_count = 0;
        size_t _next_chunk = 0;      // the pools' chunks grow up from here
        size_t _top_chunk = 0;       // the arrays' chunks grow down from here
        std::vector<size_t> _free_pool_chunks;   // entirely free, kept for the pools
        size_t _hint = 0;
        size_t _free_committed = 0;
        uint32_t _epoch = 1;
        Chunk* _chunks = nullptr;
        std::vector<uint64_t> _has_free;
        // Free page ranges outside the pool chunks, binned by size: bin b
        // holds the ranges of 2^b .. 2^(b+1)-1 pages, _bin_mask has a bit
        // per non-empty bin. Every free range tags its first and last page
        // (count and position in its bin), so that a neighbour of a range
        // being freed is found and taken out of its bin in O(1): the bins
        // are unordered, a removal swaps the last range in.
        struct Tag {
            uint32_t count;   // 0: not the boundary of a free range
            uint32_t pos;
        };
        static constexpr unsigned BinCount = 32;
        std::vector<Range> _bins[BinCount];
        uint32_t _bin_mask = 0;
        Tag* _tags = nullptr;
        // read by every page allocation (under_pressure), away from the mutex
        alignas(config::cache_line_size) std::atomic<size_t> _committed_chunks = {0};
        std::atomic<size_t> _limit = {0};
        alignas(config::cache_line_size) std::mutex _mutex;
    };

    // Prototype (proto-stack-sp, config.h: SGCL_STACK_SP). The thread's
    // stack pointer, sampled after an acquire load of the epoch that reads
    // the cycle's flip: every frame alive then and still alive when the
    // collector scans lies above the sample, and every frame made after it
    // is written by stores whose barriers read the new epoch (the acquire
    // synchronizes with the flip, which stored current_reachable first), so
    // what such a frame holds is reachable by state. Out of line, so that
    // the pointer is this function's own, below every frame of its callers,
    // each of which is calling and so holds nothing below its own pointer:
    // the collector scans from exactly this pointer, no red zone.
    // The pointer first, relaxed, then the epoch with release: a collector
    // that reads the epoch (acquire) reads this pointer or a later one,
    // each sampled after the same flip.
    SGCL_API SGCL_NOINLINE uint64_t record_stack_slow(StackRecord& r) noexcept;

    // The test of the allocators: one relaxed load of the epoch (the line
    // of the heap's statics every allocation reads) against the epoch this
    // allocator recorded last
    SGCL_INLINE_HOT void record_stack(StackRecord& r, uint64_t& seen) noexcept {
        if (Heap::globals.stack_epoch.load(std::memory_order_relaxed) != seen) [[unlikely]] {
            seen = record_stack_slow(r);
        }
    }

    // A test hook: called with every range of chunks the heap advises
    // os::reuse(), before the advice, on the allocating thread: after the
    // heap's mutex for the runs of whole chunks a range takes back, under
    // it for a pool chunk, a chunk a range covers in part and a run past
    // the eight a range notes (tests/core/heap.cpp: a page allocated while
    // a range's advice is held). Declared, defined and called in every
    // build (DESIGN 1089): the call stands beside the advice, never on a
    // hot path
    using DebugReuseHook = void (*)(void* p, size_t bytes) noexcept;
    SGCL_API extern constinit std::atomic<DebugReuseHook> debug_reuse_hook;

    // A managed allocation refused after the full collection: the program
    // ends. Nothing can be done with the error (the memory a handler would
    // need is the memory that ran out), so it is not thrown; one line on
    // stderr says why. Out of line and cold: the allocators' slow paths
    // keep only the call.
    [[noreturn]] SGCL_API SGCL_COLD void out_of_managed_memory() noexcept;
}
