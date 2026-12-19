//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The plain memory a loop of holders let go of mid-work keeps for the
// collector's sweep (RULES 3.6 e, pitfall 34; DESIGN 1399, 1419), for the
// tests of the holders whose growing members take their blocks from the
// counted allocator (src/core/detail/counted_memory.h): a writer, a sorter,
// a log file the program drops while it still holds what it gathered.
//
// The loop: one(i) makes a holder, gives it its input and lets go of it,
// n times, in a frame of its own (off_frame), with the collector parked at
// the start of a cycle (collector::stepper), so that nothing the loop let
// go of is swept before the second reading. A first loop, before the
// collector is parked and collected after, takes what a kind makes once (a
// locale's tables, the engine's page headers for the kinds the holders
// use). Three figures a holder: what the malloc heap holds more after the
// loop than before it (memory_meter::process_heap_in_use: counted or not,
// the counted allocator takes its blocks from malloc); what the
// collector's trigger counted of it (collector::statistics::plain_bytes,
// tests/common/plain_bytes.h: the bytes the blocks asked for); and the
// managed pages the loop took (sgcl::detail::MemoryCounters).
//
// The holders work on the calling thread, so its word is brought to the
// count at each reading and the counted figure is exact. The heap is the
// process's: another thread's malloc meanwhile moves it.
//
// The bounds, each term derived (none fitted to a run):
//
// - A counted block of `b` bytes takes counted_block(b) of the heap
//   (tests/common/plain_bytes.h): the system allocator's size class
//   (macOS: malloc_good_size) of what the counted allocator asked malloc
//   for, `b` in a library without assertions and `b` and a head of 16
//   bytes in one with them (where the library keeps the block's size).
//   38 912 B take 49 152 in both (a class of 16 KiB steps there); 8 192 B
//   take 8 192 without assertions and 10 240 with them. The count takes
//   `b` in both. An ordinary allocation (a std::string a job captures)
//   takes allocator_block(b), with no head. A test names its holder's
//   counted blocks, each block's request predicted from the input by a
//   twin (a std container doing what the member does, or the library's own
//   std::vector form of the same class); the counted figure must equal
//   their sum, so that a member that should be counted and is not shows to
//   the byte; held is bounded by their allocated sizes.
//
// - A test measures its loop against a control loop of the same holders
//   that makes the same values but leaves out the input that grows the
//   members (or that ends each holder: close(), the failure), so that what
//   a holder keeps of its own beside the growing members (its path, its
//   descriptor's records, its key) cancels. What two such loops may still
//   differ by, a holder (engine_slack): the engine's page headers, kept in
//   malloc (sgcl/core/detail/header_slab.h), for the managed pages one loop
//   took more than the other, at most a page's own HeaderShare (the header
//   of a page of 8-byte objects, the smallest these tests' holders make; a
//   page of smaller objects has a larger header: sgcl/core/detail/page_info.h
//   HeaderSize); a slab block of 64 KiB
//   (HeaderSlab::BlockSize) that each loop may take or reuse, two in all;
//   and 4 KiB of other threads' mallocs over a loop (LoopNoise). The last
//   two divide by n: a figure is per holder.
//
// - A holder without a control (a loop whose input sets the managed pages
//   too: the sorter's counts) bounds held absolutely: its blocks' allocated
//   sizes, HeaderShare of all its managed pages, and the slab blocks and
//   noise as above.
//
// The figures are per holder, at the n a test chooses; a test runs the loop
// at n and at 4n, and a figure that grows with n (a cache filled per holder
// from shared data) shows as a larger figure at 4n.
#pragma once

#include <sgcl/core/collector.h>
#include <sgcl/core/detail/header_slab.h>
#include <sgcl/core/detail/memory_counters.h>
#include <sgcl/core/detail/page_info.h>
#include <sgcl/core/detail/settings.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_bytes.h>
#include <tests/types.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>

struct LetGoPlain {
    size_t n = 0;
    double held = 0;      // plain bytes a holder let go of keeps, counted or not
    double counted = 0;   // of them, those the collector's trigger counts (the bytes asked for)
    double managed = 0;   // the managed pages' bytes a holder took

    // what a holder let go of keeps that the trigger does not see
    double uncounted() const noexcept {
        return held > counted ? held - counted : 0.0;
    }
};

namespace let_go_plain_detail {
    // the header of a page of 8-byte objects (the smallest these tests' holders make), against the page
    inline constexpr double HeaderShare = double(sgcl::detail::PageInfo<std::uint64_t>::HeaderSize) / double(sgcl::config::page_size);
    // the slab blocks two loops may take or reuse apart, and the other
    // threads' mallocs over a loop
    inline constexpr double SlabBytes = 2.0 * double(sgcl::detail::HeaderSlab::BlockSize);
    inline constexpr double LoopNoise = 4096.0;
}

// The heap bytes of a holder's counted blocks, each named by what it asked
// for (counted_block, tests/common/plain_bytes.h: the head included in a
// library with assertions)
inline double allocated(std::initializer_list<size_t> blocks) noexcept {
    double s = 0;
    for (size_t b : blocks) {
        s += counted_block(b);
    }
    return s;
}

// What a loop and its control may differ by in held bytes a holder beyond
// the blocks that set them apart (the head comment)
inline double engine_slack(const LetGoPlain& a, const LetGoPlain& b) noexcept {
    using namespace let_go_plain_detail;
    const double pages = a.managed > b.managed ? a.managed - b.managed : b.managed - a.managed;
    return pages * HeaderShare + (SlabBytes + LoopNoise) / double(a.n);
}

// The same for a loop without a control: all its managed pages' headers
inline double engine_slack(const LetGoPlain& a) noexcept {
    using namespace let_go_plain_detail;
    return a.managed * HeaderShare + (SlabBytes + LoopNoise) / double(a.n);
}

template<class One>
LetGoPlain let_go_plain(const char* what, size_t n, One&& one) {
    auto loop = [&] {
        off_frame([&] {
            for (size_t i = 0; i < n; ++i) {
                one(i);
            }
        });
        sgcl::collector::clear_stack();
    };
    loop();
    sgcl::collector::force_collect(true);
    sgcl::collector::force_collect(true);
    LetGoPlain r;
    r.n = n;
    {
        sgcl::collector::stepper s(true);
        s.advance_to(sgcl::collector::stepper::phase::start);
        const size_t counted0 = counted_plain_bytes();
        const size_t pages0 = sgcl::detail::MemoryCounters::alloc_since_cycle();
        const size_t heap0 = memory_meter::process_heap_in_use();
        loop();
        const size_t heap1 = memory_meter::process_heap_in_use();
        const size_t pages1 = sgcl::detail::MemoryCounters::alloc_since_cycle();
        const size_t counted1 = counted_plain_bytes();
        r.held = heap1 > heap0 ? double(heap1 - heap0) / double(n) : 0.0;
        r.counted = counted1 > counted0 ? double(counted1 - counted0) / double(n) : 0.0;
        r.managed = double(pages1 - pages0) * double(sgcl::config::page_size) / double(n);
        s.finish_cycle();
        s.finish_cycle();
    }
    sgcl::collector::clear_stack();
    sgcl::collector::force_collect(true);
    std::printf("let-go: case=%s n=%zu held_per_holder=%.0f counted_per_holder=%.0f uncounted_per_holder=%.0f managed_per_holder=%.0f\n",
                what, n, r.held, r.counted, r.uncounted(), r.managed);
    return r;
}
