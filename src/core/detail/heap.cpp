//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/heap.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/heap.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>   // ensure_thread_registered, which BarrierRegion calls (types.h)
#include <sgcl/core/detail/types.h>
#include <sgcl/core/detail/weak_cell.h>   // IWYU pragma: keep (needed by the build with assertions)
#include <src/core/detail/engine.h>
#include <src/core/detail/library_settings.h>   // heap_free_chunk_reserve, heap_trim_idle_cycles

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <mutex>

namespace sgcl::inline v1::detail {
    constinit std::atomic<DebugReuseHook> debug_reuse_hook = {nullptr};

    namespace {
        // The trim's advice taken back (os.h: decommit, reuse), the test
        // hook first (heap.h: debug_reuse_hook), called in every build: one
        // relaxed load and a branch beside a madvise of 2 MB or more, on a
        // path taken only for a chunk the trim advised (DESIGN 1089)
        void reuse_advised(void* p, size_t bytes) noexcept {
            if (auto hook = debug_reuse_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook(p, bytes);
            }
            os::reuse(p, bytes);
        }
    }

    // At most Capacity runs a range: one is the usual case (a room the
    // trim advised whole); a run past them is advised under the lock
    struct Heap::ReuseRuns {
        static constexpr unsigned Capacity = 8;
        struct Run {
            size_t chunk;
            size_t count;
        };
        unsigned count = 0;
        Run runs[Capacity];
    };

    SGCL_INLINE_HOT void Heap::_mark_in_use(size_t c) noexcept {
        auto& chunk = _chunks[c];
        if (chunk.free_committed) {
            chunk.free_committed = false;
            --_free_committed;
        }
    }

    SGCL_INLINE_HOT void Heap::_decommit_chunk(size_t c) noexcept {
        auto& chunk = _chunks[c];
        if (chunk.committed) {
            chunk.reusable = os::decommit((void*)_chunk_address(c), ChunkSize, _needs_commit);
            chunk.committed = false;
            _committed_chunks.fetch_sub(1, std::memory_order_relaxed);
        }
    }

    SGCL_INLINE_HOT void Heap::_set_has_free(size_t c, bool value) noexcept {
        auto mask = uint64_t(1) << (c % 64);
        if (value) {
            _has_free[c / 64] |= mask;
        } else {
            _has_free[c / 64] &= ~mask;
        }
    }

    SGCL_INLINE_HOT void* Heap::_take_page_from_chunk(size_t c) noexcept {
        auto& chunk = _chunks[c];
        unsigned bit = std::countr_zero(chunk.free_mask);
        chunk.free_mask &= ~(uint32_t(1) << bit);
        if (!chunk.free_mask) {
            _set_has_free(c, false);
        }
        return (void*)(_chunk_address(c) + ((size_t)bit << PageShift));
    }

    SGCL_INLINE_HOT void Heap::_tag(const Range& r, uint32_t pos) noexcept {
        _tags[r.first] = {(uint32_t)r.count, pos};
        _tags[r.first + r.count - 1] = {(uint32_t)r.count, pos};
    }

    SGCL_INLINE_HOT void Heap::_push(const Range& r) noexcept {
        auto& bin = _bins[_bin_of(r.count)];
        bin.push_back(r);
        _bin_mask |= uint32_t(1) << _bin_of(r.count);
        _tag(r, (uint32_t)(bin.size() - 1));
    }

    Heap& Heap::instance() {
        static Heap* heap = new Heap;
        return *heap;
    }

    void Heap::set_pages(const void* data, size_t pages, Page* page) noexcept {
        auto first = ((uintptr_t)data - base()) >> PageShift;
        auto table = globals.table.load(std::memory_order_relaxed);
        // a release store per entry (a release fence and relaxed stores
        // would do, but the thread sanitizer does not follow fences)
        for (size_t i = 0; i < pages; ++i) {
            table[first + i].store(page, std::memory_order_release);
        }
    }

    size_t Heap::free_range_count() noexcept {
        std::lock_guard<std::mutex> lock(_mutex);
        size_t n = 0;
        for (auto& bin : _bins) {
            n += bin.size();
        }
        return n;
    }

#if defined(SGCL_TSAN)
    namespace {
        // types.h: tsan::key. The distance from an object to its key: the
        // heap's size and its end guard, the keys' range follows the guard
        // (Heap::Heap); an atomic read relaxed, so that a thread that never
        // synchronized with the heap's making reads it without a report
        // (the range and its size come with the address the key is asked
        // for: HeapGlobals)
        std::atomic<uintptr_t> tsan_key_offset = {0};
    }

    SGCL_NO_SANITIZE void* tsan::key(const void* base) noexcept {
        return (char*)const_cast<void*>(base) + tsan_key_offset.load(std::memory_order_relaxed);
    }
#endif

    Heap::Heap() {
        // one heap per process: a second copy of the engine (the static
        // library linked into two images) ends the program here, should
        // an allocation of a static initializer come before the claim at
        // the image's load (engine.h)
        engine_claim();
        auto physical = os::physical_memory();
        size_t size = std::max(physical * config::heap_reserve_factor, config::heap_reserve_minimum);
        os::Reservation r;
        // The range gets a guard chunk at both ends (never allocated,
        // never committed): the write barrier takes an address within
        // ChunkSize of the stack pointer for a stack address without
        // looking at the range (page.h: mark_card), which holds only
        // if no object can lie that close to anything outside the range.
        while (size >= config::heap_reserve_floor) {
#if defined(SGCL_TSAN)
            // and the thread sanitizer's keys beyond the end guard, as large
            // as the heap (types.h: tsan::key)
            r = os::reserve(2 * size + 4 * ChunkSize);
#else
            r = os::reserve(size + 3 * ChunkSize);   // slack to align the base to a chunk, two guards
#endif
            if (r.base) {
                break;
            }
            size /= 2;
        }
        if (!r.base) {
            std::fprintf(stderr, "[sgcl] cannot reserve address space for the managed heap\n");
            std::terminate();
        }
        _reservation = r;
        auto base = (((uintptr_t)r.base + ChunkSize - 1) & ~(uintptr_t)(ChunkSize - 1)) + ChunkSize;
        size &= ~(uintptr_t)(ChunkSize - 1);
        // The block of a weak cell's word is bit 63, its expiry bit bit 62
        // (weak_cell.h: WeakBlocked, WeakExpired): no address of the range
        // has either, so a blocked or an expired word is never an address
        // of the heap (DESIGN 1380, 1382)
        assert(!((base + size - 1) & (WeakBlocked | WeakExpired)) && "the managed heap's range lies below bit 62: bits 62 and 63 are the expiry bit and the block of a weak cell's word");
#if defined(SGCL_TSAN)
        tsan_key_offset.store(size + ChunkSize, std::memory_order_relaxed);   // published with the size below
#endif
        _needs_commit = r.needs_commit;
        _page_count = size >> PageShift;
        _chunk_count = size >> ChunkShift;
        _top_chunk = _chunk_count;
        // The tables indexed by page and chunk, mapped as the cards are
        // (os::map_lazy): zero until touched, so only the part of them the
        // heap uses costs memory, whatever the program allocated and freed
        // before. calloc gave that only when the system's allocator took
        // the block from the system; a large block the program had freed
        // before the heap was made (an input read and dropped) was handed
        // to calloc again and zeroed whole, the page table and the tags
        // (32 MiB each on a machine of 64 GB) touched to the end and kept
        // resident, and the heap's start took 1.7 to 2.2 ms against 0.4
        // ms after a freed block of 40 MB (DESIGN 1643). Never released,
        // as the cards are not: the
        // heap lives as long as the process (~Heap)
        auto table = (std::atomic<Page*>*)os::map_lazy(_page_count * sizeof(std::atomic<Page*>));
        // the reusable bit (DESIGN 1072) in the byte the three flags left
        // free before free_epoch: a chunk's record keeps its 12 bytes
        static_assert(sizeof(Chunk) == 3 * sizeof(uint32_t) && offsetof(Chunk, free_epoch) == 2 * sizeof(uint32_t));
        _chunks = (Chunk*)os::map_lazy(_chunk_count * sizeof(Chunk));
        _tags = (Tag*)os::map_lazy(_page_count * sizeof(Tag));
        std::atomic<uint8_t>* cards = nullptr;
        if constexpr(config::generational) {
            cards = (std::atomic<uint8_t>*)os::map_lazy(CardCount);
        }
        if (!table || !_chunks || !_tags || (config::generational && !cards)) {
            std::fprintf(stderr, "[sgcl] cannot allocate the heap tables\n");
            std::terminate();
        }
        _has_free.assign((_chunk_count + 63) / 64, 0);
        os::advise_huge_pages((void*)base, size);
        _limit.store(os::default_memory_limit(), std::memory_order_relaxed);   // SGCL_MEMORY_LIMIT or the default share (os.h), read once here
        // the range published last: the size, with release, after the
        // rest (HeapGlobals)
        globals.base.store(base, std::memory_order_relaxed);
        globals.table.store(table, std::memory_order_relaxed);
        globals.biased_table.store(table - (base >> PageShift), std::memory_order_relaxed);
        globals.cards.store(cards, std::memory_order_relaxed);
        globals.size.store(size, std::memory_order_release);
    }

    auto Heap::trim() noexcept -> TrimCounts {
        std::lock_guard<std::mutex> lock(_mutex);
        auto previous = _epoch++;
        const size_t committed_before = _committed_chunks.load(std::memory_order_relaxed);   // only the trim lowers it, under this mutex
        // A chunk goes back once it has been free for
        // heap_trim_idle_cycles whole cycles: freed in epoch e, it is
        // previous - e cycles old here. Under memory pressure every free
        // chunk goes back at once.
        constexpr uint32_t idle = settings::heap_trim_idle_cycles;
        bool pressure = under_pressure();
        size_t reserve = pressure ? 0 : settings::heap_free_chunk_reserve;
        if (_free_committed <= reserve) {   // the usual case: nothing to return
            return {_free_committed, 0};
        }
        for (auto c : _free_pool_chunks) {
            auto& chunk = _chunks[c];
            if (_free_committed > reserve && chunk.free_committed && (pressure || previous - chunk.free_epoch >= idle)) {
                chunk.free_committed = false;
                --_free_committed;
                _decommit_chunk(c);
            }
        }
        for (auto bits = _bin_mask >> _bin_of(PagesPerChunk) << _bin_of(PagesPerChunk); bits; bits &= bits - 1) {
            for (auto& r : _bins[std::countr_zero(bits)]) {
                auto begin = (r.first + PagesPerChunk - 1) / PagesPerChunk;
                auto end = (r.first + r.count) / PagesPerChunk;
                for (auto c = begin; c < end && _free_committed > reserve; ++c) {
                    auto& chunk = _chunks[c];
                    if (chunk.free_committed && (pressure || previous - chunk.free_epoch >= idle)) {
                        chunk.free_committed = false;
                        --_free_committed;
                        _decommit_chunk(c);
                    }
                }
            }
        }
        return {_free_committed, committed_before - _committed_chunks.load(std::memory_order_relaxed)};
    }

    constinit HeapGlobals Heap::globals;

    SGCL_NOINLINE uint64_t record_stack_slow(StackRecord& r) noexcept {
        auto e = Heap::globals.stack_epoch.load(std::memory_order_acquire);
        uintptr_t sp;
#if defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
        asm volatile("mov %0, sp" : "=r"(sp) :: "memory");
#elif defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
        asm volatile("mov %%rsp, %0" : "=r"(sp) :: "memory");
#else
        return e;   // no record: the full query for this thread
#endif
        r.sp.store(sp, std::memory_order_relaxed);
        r.epoch.store(e, std::memory_order_release);
        return e;
    }

    // DESIGN 598. Out of line: the pointer read here is this frame's, below
    // every caller's (each of them calling holds nothing below its own),
    // and `keep` holds fn's argument in this frame, above it. The pointer
    // first (relaxed), StackParked after it (release), as record_stack_slow
    // stores its record. On the way out the epoch the record had before
    // (the pointer stays: a later sample in the same cycle, valid as any
    // later record of that cycle, heap.h) and a seq_cst fence, before the
    // thread runs anything: a collector that read StackParked after its
    // own seq_cst fences that follow the flip (collector.cpp:
    // _wait_barriers, and the one before _mark_stack_roots) has this
    // thread's fence after them in the single order, so every barrier the
    // thread runs after waking reads the new epoch and what it stores
    // below the published pointer is reachable by state; a collector whose
    // fences come after this one reads the restored epoch, never
    // StackParked ([atomics.fences]: a store sequenced before a fence
    // that precedes the reader's fence in that order is seen).
    SGCL_NOINLINE void park_call(void (*fn)(void*), void* arg) {
#if (defined(__aarch64__) || defined(__x86_64__)) && (defined(__GNUC__) || defined(__clang__))
        if constexpr(config::stack_sp != 0) {
            if (auto t = current_thread_ptr; t && t->barrier_word != &Thread::dead_barrier_word) {
                void* volatile keep = arg;
                auto& r = const_cast<StackRecord&>(static_cast<Thread*>(t)->stack_record());
                const uint64_t was = r.epoch.load(std::memory_order_relaxed);
                assert(was != StackParked && "a block inside a block: the inner one's frames are below the outer record");
                uintptr_t sp;
#if defined(__aarch64__)
                asm volatile("mov %0, sp" : "=r"(sp) :: "memory");
#else
                asm volatile("mov %%rsp, %0" : "=r"(sp) :: "memory");
#endif
                r.sp.store(sp, std::memory_order_relaxed);
                r.epoch.store(StackParked, std::memory_order_release);
                struct Wake {
                    StackRecord& r;
                    uint64_t was;
                    ~Wake() {
                        r.epoch.store(was, std::memory_order_relaxed);
                        std::atomic_thread_fence(std::memory_order_seq_cst);
                    }
                } wake{r, was};
                fn(keep);
                return;
            }
        }
#endif
        fn(arg);
    }

    [[noreturn]] SGCL_COLD void out_of_managed_memory() noexcept {
        auto& heap = Heap::instance();
        auto limit = heap.memory_limit();
        if (limit) {
            std::fprintf(stderr, "sgcl: out of managed memory: %zu bytes committed, limit %zu\n", heap.committed_bytes(), limit);
        } else {
            std::fprintf(stderr, "sgcl: out of managed memory: %zu bytes committed, no limit\n", heap.committed_bytes());
        }
        std::terminate();
    }

    bool Heap::dirty_since_last(const void* data, size_t pages, uint32_t epoch) noexcept {
        if constexpr(!config::generational) {
            return false;
        }
        for (size_t i = 0; i < pages; ++i) {
            auto card = card_of((const char*)data + i * PageSize).load(std::memory_order_acquire);
            if ((uint8_t)(epoch - card) <= 1) {
                return true;
            }
        }
        return false;
    }

    unsigned Heap::alloc_pages(void** out, unsigned count) {
        std::lock_guard<std::mutex> lock(_mutex);
        unsigned n = 0;
        while (n < count) {
            auto p = _alloc_page_locked();
            if (!p) {
                break;
            }
            out[n++] = p;
        }
        return n;
    }

    void Heap::free_pages(void* const* pages, unsigned count) noexcept {
        std::lock_guard<std::mutex> lock(_mutex);
        for (unsigned i = 0; i < count; ++i) {
            _free_page_locked(pages[i]);
        }
    }

    bool Heap::_commit_chunk(size_t c) noexcept {
        auto& chunk = _chunks[c];
        if (!chunk.committed) {
            auto limit = memory_limit();
            if (limit && committed_bytes() + ChunkSize > limit) {
                return false;   // the caller collects and retries, then throws
            }
            if (_needs_commit && !os::commit((void*)_chunk_address(c), ChunkSize)) {
                return false;
            }
            if (chunk.reusable) {   // the trim's advice taken back (os.h: decommit)
                reuse_advised((void*)_chunk_address(c), ChunkSize);
                chunk.reusable = false;
            }
            chunk.committed = true;
            _committed_chunks.fetch_add(1, std::memory_order_relaxed);
        }
        return true;
    }

    void* Heap::alloc_range(size_t pages) {
        ReuseRuns runs;
        void* data;
        {
            std::lock_guard<std::mutex> lock(_mutex);
            data = _alloc_range_locked(pages, runs);
        }
        _reuse_runs(runs);   // the range is the caller's: no lock (_alloc_range_locked)
        return data;
    }

    void Heap::_reuse_runs(const ReuseRuns& runs) noexcept {
        for (unsigned i = 0; i < runs.count; ++i) {
            reuse_advised((void*)_chunk_address(runs.runs[i].chunk), runs.runs[i].count << ChunkShift);
        }
    }

    void* Heap::_alloc_page_locked() {
        // 1. a pool chunk with a free page, scanning from the last hit
        auto words = _has_free.size();
        for (size_t w = 0; w < words; ++w) {
            auto i = _hint + w;
            if (i >= words) {
                i -= words;
            }
            if (auto word = _has_free[i]) {
                _hint = i;
                return _take_page_from_chunk(i * 64 + std::countr_zero(word));
            }
        }
        // 2. a chunk the pools gave back, else a fresh one from the
        // bottom of the range (the arrays take theirs from the top)
        size_t c;
        if (!_free_pool_chunks.empty()) {
            c = _free_pool_chunks.back();
            _free_pool_chunks.pop_back();
            _mark_in_use(c);
        } else {
            if (_next_chunk >= _top_chunk) {
                return nullptr;
            }
            c = _next_chunk++;
        }
        // A chunk the trim advised reusable takes its advice here, under
        // the lock (_commit_chunk), unlike a range's whole chunks: about
        // 100 us a chunk, and its other pages are published at once, so
        // that a second thread needing a page takes one of them instead of
        // advising a chunk of its own (DESIGN 1081, measured)
        if (!_commit_chunk(c)) {
            _free_pool_chunks.push_back(c);
            return nullptr;
        }
        auto& chunk = _chunks[c];
        chunk.in_pool = true;
        chunk.free_mask = ~uint32_t(0);
        _set_has_free(c, true);
        _hint = c / 64;
        return _take_page_from_chunk(c);
    }

    void Heap::_free_page_locked(void* p) noexcept {
        auto index = ((uintptr_t)p - base()) >> PageShift;
        globals.table.load(std::memory_order_relaxed)[index].store(nullptr, std::memory_order_relaxed);
        auto c = index / PagesPerChunk;
        auto& chunk = _chunks[c];
        chunk.free_mask |= uint32_t(1) << (index % PagesPerChunk);
        if (chunk.free_mask == ~uint32_t(0)) {
            // every page free: leave the pool, keep the chunk for the
            // pools (committed until trim() finds it idle for
            // settings::heap_trim_idle_cycles cycles)
            chunk.in_pool = false;
            chunk.free_mask = 0;
            _set_has_free(c, false);
            if (chunk.committed && !chunk.free_committed) {
                chunk.free_committed = true;
                chunk.free_epoch = _epoch;
                ++_free_committed;
            }
            _free_pool_chunks.push_back(c);
        } else {
            _set_has_free(c, true);
        }
    }

    void* Heap::_alloc_range_locked(size_t pages, ReuseRuns& runs) {
        // more pages than the whole heap: refused before anything is
        // computed from the count. Past it pages < 2^32 (the range is
        // under 2^48 bytes of 64 KB pages), so the bin below stays under
        // 32 for the shift of the mask and the counts fit the tags'
        // 32 bits; no sum of the count passes the range's pages
        if (pages > _page_count) [[unlikely]] {
            return nullptr;
        }
        size_t first;
        bool found = false;
        // the smallest bin that can hold the request, first fit inside
        // it; the ranges of every higher bin fit, the first one is taken
        auto bin = _bin_of(pages);
        for (auto bits = _bin_mask >> bin << bin; bits && !found; bits &= bits - 1) {
            auto b = std::countr_zero(bits);
            for (auto r : _bins[b]) {
                if (r.count >= pages) {
                    _remove(r);
                    first = r.first;
                    if (r.count > pages) {
                        _insert_range(first + pages, r.count - pages);
                    }
                    found = true;
                    break;
                }
            }
        }
        if (!found) {
            // fresh chunks from the top of the range, down towards the
            // pools: the two never interleave, so a freed array range
            // coalesces with its neighbours instead of breaking on a
            // pool chunk
            auto chunks = (pages + PagesPerChunk - 1) / PagesPerChunk;
            if (_top_chunk < _next_chunk + chunks) {
                return nullptr;
            }
            _top_chunk -= chunks;
            first = _top_chunk * PagesPerChunk;
            auto leftover = chunks * PagesPerChunk - pages;
            if (leftover) {
                _insert_range(first + pages, leftover);
            }
        }
        // The chunks the trim advised reusable (os.h: decommit) take
        // os::reuse() before any of their pages is written. One that the
        // range covers whole is the caller's alone from here until it frees
        // the range: no other range and no pool takes a page of it, and it
        // is not entirely free, so neither the trim nor its pressure form
        // decommits it (they take only free_committed chunks, which
        // _mark_in_use cleared and only a free of all its pages sets
        // again). Its bit is cleared here and the chunk noted in a run of
        // contiguous ones, which alloc_range advises after the lock, one
        // call a run, before it returns the range: under the lock a re-take
        // of 64 MiB held it about 4 ms, and every thread needing a page
        // waited (DESIGN 1081). A chunk the range covers in part (only its
        // last can be advised: a free range begins after a page that is not
        // free, and fresh chunks are never advised) keeps the advice of
        // _commit_chunk under the lock: its other pages are free, and
        // another range could take and write them once the lock is
        // released, before the advice. So does a run past the capacity.
        const auto end = first + pages;
        for (auto c = first / PagesPerChunk; c <= (end - 1) / PagesPerChunk; ++c) {
            _mark_in_use(c);
            auto& chunk = _chunks[c];
            auto& last = runs.runs[runs.count ? runs.count - 1 : 0];
            bool extends = runs.count && last.chunk + last.count == c;
            bool note = chunk.reusable && c * PagesPerChunk >= first && (c + 1) * PagesPerChunk <= end && (extends || runs.count < ReuseRuns::Capacity);
            if (note) {
                chunk.reusable = false;   // _commit_chunk leaves the advice to alloc_range
            }
            if (!_commit_chunk(c)) {
                // refused at the limit: this chunk stays decommitted with
                // its advice; the ones noted before it are committed and go
                // back to the free ranges, so they take theirs here
                if (note) {
                    chunk.reusable = true;
                }
                _reuse_runs(runs);
                runs.count = 0;
                _free_range_locked(first, pages);
                return nullptr;
            }
            if (extends && note) {
                ++last.count;
            } else if (note) {
                runs.runs[runs.count++] = {c, 1};
            }
        }
        return (void*)(base() + (first << PageShift));
    }

    void Heap::_free_range_locked(size_t first, size_t count) noexcept {
        auto table = globals.table.load(std::memory_order_relaxed);
        for (size_t i = 0; i < count; ++i) {
            table[first + i].store(nullptr, std::memory_order_relaxed);
        }
        auto merged = _insert_range(first, count);
        // Chunks now entirely free stay committed; trim() returns them to
        // the system once they have been free for
        // settings::heap_trim_idle_cycles whole GC cycles (2 on Apple: a
        // program dropping a large buffer each round keeps two free rooms
        // beside the live one, DESIGN 1072), so steady-state churn never
        // pays for decommit and page faults.
        auto begin = (merged.first + PagesPerChunk - 1) / PagesPerChunk;
        auto end = (merged.first + merged.count) / PagesPerChunk;
        for (auto c = begin; c < end; ++c) {
            auto& chunk = _chunks[c];
            if (chunk.committed && !chunk.free_committed) {
                chunk.free_committed = true;
                chunk.free_epoch = _epoch;
                ++_free_committed;
            }
        }
    }

    void Heap::_remove(const Range& r) noexcept {
        auto b = _bin_of(r.count);
        auto& bin = _bins[b];
        auto pos = _tags[r.first].pos;
        assert(pos < bin.size() && bin[pos].first == r.first);
        _tags[r.first] = {0, 0};
        _tags[r.first + r.count - 1] = {0, 0};
        if (pos + 1 != bin.size()) {
            bin[pos] = bin.back();
            _tag(bin[pos], pos);
        }
        bin.pop_back();
        if (bin.empty()) {
            _bin_mask &= ~(uint32_t(1) << b);
        }
    }

    auto Heap::_insert_range(size_t first, size_t count) noexcept -> Range {
        Range merged{first, count};
        if (first > 0 && _tags[first - 1].count) {
            Range prev{first - _tags[first - 1].count, _tags[first - 1].count};
            _remove(prev);
            merged.first = prev.first;
            merged.count += prev.count;
        }
        auto next = first + count;
        if (next < _page_count && _tags[next].count) {
            Range after{next, _tags[next].count};
            _remove(after);
            merged.count += after.count;
        }
        _push(merged);
        return merged;
    }

    void Heap::_stamp_slow(std::atomic<uint8_t>& card) noexcept {
        BarrierRegion region;
        card.store(globals.epoch_byte.load(std::memory_order_seq_cst), std::memory_order_release);   // the load of the Dekker pair with the region's raise
    }
}
