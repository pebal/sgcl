//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What memory_meter.cpp, memory_meter_new.cpp and memory_meter.h share: a
// thread's unmanaged counters and the two steps that change them. Nothing
// here allocates (it runs inside operator new and the sanitizer's hooks).
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace memory_meter_detail {
    // What a thread's operator new / malloc gave and took back since its first meter.
    // Atomics, read and written relaxed (DESIGN 1126): the thread that owns
    // them writes them as it allocates, and a meter may read them on another
    // thread meanwhile (a running meter's figures read from another thread,
    // a survey reading a server thread's counters), which as plain
    // integers was a data race (the thread sanitizer ended tests_nats).
    // Relaxed, a read gives each field a value it held, never a torn one;
    // the fields read while their thread still allocates may be of different
    // moments, so a meter's figures are exact only for work that has ended
    // and that the reading thread has synchronized with (a join, an awaited
    // task), as every memory-per-unit test reads them. Only the owner
    // writes them: its allocations and frees, and its meters' resets and
    // restores of `peak`, a meter being started and stopped on the thread it
    // measures (memory_meter::stop; a stop elsewhere writes nothing). So each
    // update is a relaxed load and a store (plain loads and stores, no
    // read-modify-write)
    struct Counters {
        std::atomic<int64_t> live{0};    // bytes held now (below zero after freeing memory allocated before the first meter)
        std::atomic<int64_t> peak{0};    // the most `live` was since the innermost meter began
        std::atomic<uint64_t> bytes{0};  // bytes allocated
        std::atomic<uint64_t> count{0};  // allocations
    };

    // This thread's counters: null on a thread that never made a meter
    Counters* thread_counters() noexcept;
    // ...made on the first call
    Counters& start_thread();
    // Whether operator new (under ASan: every malloc) is counted in this program
    bool unmanaged_counted() noexcept;
    // The allocator's block behind p (malloc_size, malloc_usable_size)
    size_t block_size(void* p) noexcept;
    // The process's malloc heap in use now, every thread (malloc_zone_statistics, mallinfo2)
    size_t process_heap_in_use() noexcept;

    // A function the program's operator delete (memory_meter_new.cpp) calls
    // with each block, on every thread, before it frees it, while one is set
    // (null: none): a test that looks at what a block held as it went
    // (tests/net/http/auth.cpp: no freed block holds a Digest HA1). It runs
    // inside operator delete: it allocates nothing and takes no lock. Not
    // called under ASan and TSan, on Windows, nor in a program with an
    // operator delete of its own: a test checks that it sees a block of its
    // own first
    using FreeProbe = void (*)(const void* block, size_t bytes) noexcept;
    std::atomic<FreeProbe>& free_probe() noexcept;

    // A function the program's operator new (memory_meter_new.cpp) asks
    // with each request, on every thread, while one is set (null: none):
    // true refuses it, as a system out of memory refuses one, so that the
    // new answers std::bad_alloc (tests/async/plain_refused.cpp: the
    // library's plain memory refused goes through os::memory_refused). It
    // runs inside operator new: it allocates nothing and takes no lock.
    // Not asked under ASan and TSan, on Windows, nor in a program with an
    // operator new of its own
    using RefuseProbe = bool (*)(size_t bytes) noexcept;
    std::atomic<RefuseProbe>& refuse_probe() noexcept;

    // The engine's page headers, which the meter does not count. The engine
    // takes the header of every managed page from a slab of its page's type
    // (sgcl/core/detail/header_slab.h), grown by blocks of HeaderSlab::
    // BlockSize (64 KiB) at HeaderSlab::Alignment through the program's
    // aligned operator new on the thread that takes the page, and never given
    // back. A slab grows by a block whenever its type's pages held at once
    // pass the most the process held: it grows with the managed memory a
    // structure holds (a block a few dozen pages of small objects, a block
    // about 125 buffers past a page), and not once. It is managed memory's
    // own bookkeeping, which the meter does not count in a build without
    // assertions and counts only by its slots in one with them; standing in
    // the unmanaged count, it came on the measuring thread at moments the
    // tests before chose (DESIGN 1662): in the full tests' random order (rel,
    // seed 20629) WebDavClientShares.ClientsThatLeftLeaveNothing read a peak
    // of 67 648 B at 4n against 2 112 at n, and in their burners' run (rel)
    // APropertyKeepsNoCopyOfItsClientsKey 963 488 B at 4n against 897 952 in
    // a run without the block, each 65 536 B over. The slab's one line of
    // the aligned new is inlined into its three functions (one header, a
    // batch for a pool, the locked refill), so the meter knows the blocks by
    // their size and alignment together, which nothing else in the library
    // asks of the aligned new (its other callers, scrypt and argon2, align
    // to 64 and size by their parameters); an aligned new of exactly that
    // size and alignment the program makes is left out too, and its aligned
    // delete (memory_meter_new.cpp). Under ASan and TSan the hooks count
    // every block, these included; a program with an operator new of its own
    // counts nothing of the meter's.
    //
    // The two figures are written here, not read from the library's
    // headers: the meter is one static library linked into every test
    // program, the library's variants too (the log levels: sgcl_log3), and
    // a library header names the ABI link marker of the build it was
    // compiled in (settings.h), which a variant does not define
    // (tests_slog_collector_log failed to link so, DESIGN 1662).
    // MemoryMeter.TheEnginesPageHeadersAreNotCounted holds them equal to
    // HeaderSlab::BlockSize and HeaderSlab::Alignment by a static_assert
    inline constexpr size_t EngineHeaderBlock = 0x10000;
    inline constexpr size_t EngineHeaderAlignment = 128;

    inline void count_alloc(Counters& c, size_t bytes) noexcept {
        constexpr auto relaxed = std::memory_order_relaxed;
        c.bytes.store(c.bytes.load(relaxed) + bytes, relaxed);
        c.count.store(c.count.load(relaxed) + 1, relaxed);
        const int64_t live = c.live.load(relaxed) + int64_t(bytes);
        c.live.store(live, relaxed);
        if (live > c.peak.load(relaxed)) {
            c.peak.store(live, relaxed);
        }
    }

    inline void count_free(Counters& c, size_t bytes) noexcept {
        constexpr auto relaxed = std::memory_order_relaxed;
        c.live.store(c.live.load(relaxed) - int64_t(bytes), relaxed);
    }
}
