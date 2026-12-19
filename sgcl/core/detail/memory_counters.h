//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>

#include <atomic>
#include <cstddef>

namespace sgcl::inline v1::detail {
    // Pages taken from and returned to the heap, in pages, and the counted
    // plain bytes (below). The mutators add with one relaxed fetch_add per
    // page or range and get back the pages allocated since the cycle began,
    // which is what the wake rule wants (wake_rule); no fences, nothing is
    // published through these numbers. The counters written by many threads
    // have lines of their own; the cycle snapshots the collector writes once
    // per cycle share a read-mostly line.
    class MemoryCounters {
    public:
        SGCL_INLINE_HOT static size_t add_alloc(size_t pages) noexcept {
            auto total = _alloc.fetch_add(pages, std::memory_order_relaxed) + pages;
            return total - _alloc_at_cycle.load(std::memory_order_relaxed);
        }
        SGCL_INLINE_HOT static void add_free(size_t pages) noexcept {
            _free.fetch_add(pages, std::memory_order_relaxed);
        }
        SGCL_INLINE_HOT static size_t alloc_since_cycle() noexcept {
            return _alloc.load(std::memory_order_relaxed) - _alloc_at_cycle.load(std::memory_order_relaxed);
        }
        SGCL_INLINE_HOT static size_t free_since_cycle() noexcept {
            return _free.load(std::memory_order_relaxed) - _free_at_cycle.load(std::memory_order_relaxed);
        }
        // pages allocated during the previous cycle (and the sleep after it)
        SGCL_INLINE_HOT static size_t last_alloc() noexcept {
            return _last_alloc.load(std::memory_order_relaxed);
        }
        SGCL_INLINE_HOT static size_t live_pages() noexcept {
            return _alloc.load(std::memory_order_relaxed) - _free.load(std::memory_order_relaxed);
        }
        SGCL_INLINE_HOT static size_t live_bytes() noexcept {
            return live_pages() * config::page_size;
        }
        // Pages in use when the last cycle ended, with its garbage swept:
        // the base of the wake rule. The pages in use right now include the
        // garbage waiting for the next sweep, and a rule measured against
        // them lets a backlog grow itself.
        SGCL_INLINE_HOT static size_t live_after_cycle() noexcept {
            return _live_after_cycle.load(std::memory_order_relaxed);
        }
        // The end of a cycle, after its sweep and trim: the pages in use and
        // the counted plain bytes held, the bases of the wake rule
        SGCL_INLINE_HOT static void end_cycle() noexcept {
            _live_after_cycle.store(live_pages(), std::memory_order_relaxed);
            _plain_after_cycle.store(_plain.held.load(std::memory_order_relaxed), std::memory_order_relaxed);
        }
        // The begin of a cycle: the pages taken from now on count, and the
        // plain floor is raised to what is held, so that the plain growth
        // starts from nothing. Dekker with sub_plain, which subtracts and
        // then reads the floor: this stores the floor and then reads what is
        // held again, both sequentially consistent, so a free in between
        // either lowers the floor itself or is seen here and lowers it
        SGCL_INLINE_HOT static void begin_cycle() noexcept {
            auto alloc = _alloc.load(std::memory_order_relaxed);
            _last_alloc.store(alloc - _alloc_at_cycle.load(std::memory_order_relaxed), std::memory_order_relaxed);
            _alloc_at_cycle.store(alloc, std::memory_order_relaxed);
            _free_at_cycle.store(_free.load(std::memory_order_relaxed), std::memory_order_relaxed);
            auto held = _plain.held.load(std::memory_order_seq_cst);
            _plain.floor.store(held, std::memory_order_seq_cst);
            auto again = _plain.held.load(std::memory_order_seq_cst);
            if (again < held) {
                _lower_plain_floor(again);
            }
        }

        // Counted plain memory (counted_memory.h, DESIGN 1399): the bytes the
        // library's counted allocator of unmanaged memory has handed out to
        // the holders a sweep may have to free, less what came back. A
        // thread keeps what it took less what it gave back in a word of its
        // own and brings it here when the word passes a step either way,
        // 64 KB, a managed page's size: one atomic operation a step, as a
        // pool pays one a page, never one an allocation (the pair written at
        // every allocation and free cost 4.4 to 4.9 us an operation on 24
        // threads at once, probe 1186). So what is held here is the truth
        // less at most a step a thread, and may be below zero for a while:
        // a block one thread took and has not brought here yet, freed by
        // another that has (a sweep frees what the mutators took), which is
        // why the words are signed. The floor is what was held when the
        // cycle began, lowered by every subtraction that takes the held
        // bytes below it: the growth above it is what the threads took and
        // did not give back since, which a loop of holders let go of makes
        // and a block its holder takes and frees does not.
        static constexpr ptrdiff_t PlainStep = ptrdiff_t(1) << 16;

        SGCL_INLINE_HOT static void add_plain(ptrdiff_t bytes) noexcept {
            _plain.held.fetch_add(bytes, std::memory_order_relaxed);
        }
        SGCL_INLINE_HOT static void sub_plain(ptrdiff_t bytes) noexcept {
            auto now = _plain.held.fetch_sub(bytes, std::memory_order_seq_cst) - bytes;
            if (now < _plain.floor.load(std::memory_order_seq_cst)) {
                _lower_plain_floor(now);
            }
        }
        // the counted plain bytes held now, 0 while the threads' words
        // still owe more than the shared count holds
        SGCL_INLINE_HOT static size_t plain_bytes() noexcept {
            auto held = _plain.held.load(std::memory_order_relaxed);
            return held > 0 ? size_t(held) : 0;
        }
        // the held bytes as the shared word has them, below zero too; the
        // floor and what the last cycle left held: the rule's three words
        SGCL_INLINE_HOT static ptrdiff_t plain_held() noexcept {
            return _plain.held.load(std::memory_order_relaxed);
        }
        SGCL_INLINE_HOT static ptrdiff_t plain_floor() noexcept {
            return _plain.floor.load(std::memory_order_relaxed);
        }
        SGCL_INLINE_HOT static ptrdiff_t plain_after_cycle() noexcept {
            return _plain_after_cycle.load(std::memory_order_relaxed);
        }
        // Managed and counted plain memory in use now, in bytes: what the
        // choice of a full cycle measures its growth by
        SGCL_INLINE_HOT static size_t counted_bytes() noexcept {
            return live_bytes() + plain_bytes();
        }

        // The wake rule, its one text: the pages taken from the heap since
        // the cycle began (`since`) and the counted plain growth, in bytes,
        // are more than a quarter of what the last cycle left in use, its
        // pages and 64 more and its counted plain bytes. growth = held -
        // floor when positive; the plain base is what the last cycle left
        // held (`after`), or the floor when the holders have given back more
        // since: the garbage waiting for the next sweep is in neither, and a
        // base measured with it lets a backlog grow itself (DESIGN 33),
        // which with the floor alone as the base made the probe's loop of
        // compiled regexes peak at 24 and 51 MB against 15 and 19. Without
        // plain bytes it is the pages' rule, since * 4 > live + 64
        static constexpr bool wake_rule(size_t since, size_t live, ptrdiff_t held, ptrdiff_t floor, ptrdiff_t after) noexcept {
            size_t growth = held > floor ? size_t(held - floor) : 0;
            ptrdiff_t least = after < floor ? after : floor;
            size_t base = least > 0 ? size_t(least) : 0;
            return (since * config::page_size + growth) * 4 > (live + 64) * config::page_size + base;
        }
        // The rule as it stands now, at its three places (page_allocator.h,
        // object_allocator.h, Collector::_wake_rule) and after a thread's
        // count was brought here (counted_memory.cpp): three loads more
        // than the pages' rule, all of them relaxed, as its own are
        SGCL_INLINE_HOT static bool wake_due(size_t since) noexcept {
            return wake_rule(since, live_after_cycle(), _plain.held.load(std::memory_order_relaxed),
                             _plain.floor.load(std::memory_order_relaxed), _plain_after_cycle.load(std::memory_order_relaxed));
        }
        SGCL_INLINE_HOT static bool wake_due() noexcept {
            return wake_due(alloc_since_cycle());
        }

        // A sweep that freed much counted plain memory (`before` held when
        // it began, read again at the cycle's end): more than a quarter of
        // what was taken from the heap in the cycle before, and 64 pages, as
        // the pages a sweep gives back are measured (Collector::_detach);
        // the collector then sleeps its short sleep, not its long one
        SGCL_INLINE_HOT static bool plain_freed_much(ptrdiff_t before) noexcept {
            auto freed = before - _plain.held.load(std::memory_order_relaxed);
            return freed > 0 && size_t(freed) * 4 > (last_alloc() + 64) * config::page_size;
        }
    private:
        // the floor down to `now` unless it is lower already
        SGCL_INLINE_HOT static void _lower_plain_floor(ptrdiff_t now) noexcept {
            auto floor = _plain.floor.load(std::memory_order_relaxed);
            while (now < floor && !_plain.floor.compare_exchange_weak(floor, now, std::memory_order_seq_cst, std::memory_order_relaxed)) {
            }
        }

        // the two words every thread's flush writes: a line of their own, the
        // two together (a subtraction writes the one and reads the other)
        struct alignas(config::cache_line_size) PlainCounters {
            std::atomic<ptrdiff_t> held;
            std::atomic<ptrdiff_t> floor;
        };

        alignas(config::cache_line_size) SGCL_API static constinit std::atomic<size_t> _alloc;
        alignas(config::cache_line_size) SGCL_API static constinit std::atomic<size_t> _free;
        alignas(config::cache_line_size) SGCL_API static constinit std::atomic<size_t> _alloc_at_cycle;
        SGCL_API static constinit std::atomic<size_t> _free_at_cycle;
        SGCL_API static constinit std::atomic<size_t> _last_alloc;
        SGCL_API static constinit std::atomic<size_t> _live_after_cycle;
        SGCL_API static constinit std::atomic<ptrdiff_t> _plain_after_cycle;   // the collector's, once a cycle: with the snapshots
        SGCL_API static constinit PlainCounters _plain;
    };

    // Debug builds (DESIGN 556): the managed memory this thread was
    // handed since it started, for the tests' memory meter
    // (tests/common/memory_meter.h): the slot of every pool allocation (an
    // object's slot, a buffer's size class; the redzone included under
    // ASan) and the pages of every range, and how many. Plain words of the
    // thread's own, written by the two allocators (object_pool_allocator_base.h,
    // object_allocator.h) and read by nothing in the library; Release has
    // no writes. The words are there in every build (DESIGN 571: what a
    // program and the library share never depends on NDEBUG).
    struct DebugThreadAllocations {
        size_t bytes;
        size_t count;
    };
    SGCL_API extern thread_local constinit DebugThreadAllocations debug_thread_allocations;
    // Debug builds: the same bytes summed over every thread of the process
    // (relaxed, a line of its own), for the fuzzing's memory mode
    // (tests/fuzz/memory.cpp), which weighs an input's managed memory
    // wherever the library made it: on async workers, on threads the
    // input started (fix-fuzz-memory-meter F2). Written by the two
    // allocators beside the thread's words; there in every build, never
    // written in Release.
    alignas(config::cache_line_size) SGCL_API extern constinit std::atomic<size_t> debug_process_allocated_bytes;
}
