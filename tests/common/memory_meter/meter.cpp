//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory meter itself (tests/common/memory_meter.h): a known pattern of
// allocations gives known amounts, threads do not mix, nothing outside the
// scope is counted, meters nest, a stop on another thread than the
// meter's writes nothing there, and EXPECT_MEMORY_LINEAR tells a linear
// call from a quadratic one and a cost per unit above its bound.
//
// The sizes are 4096 bytes: a block of exactly that on macOS (its small
// zone hands out multiples of 512 bytes from 1009 bytes up) and under ASan
// and TSan (which count what was asked); glibc's malloc_usable_size adds up to a
// word or two, so the byte counts allow 32 bytes per block above the request.
#include <tests/common/memory_meter.h>
#include <tests/common/memory_meter_internal.h>
#include <tests/types.h>

#include <sgcl/core/detail/header_slab.h>
#include <sgcl/core/vector.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#endif

namespace {
    constexpr size_t block = 4096;
    constexpr size_t slack = 32;   // glibc's rounding of a block (see above); 0 on macOS and under ASan and TSan

    // operator new and delete through pointers the compiler cannot see
    // through: a call it may not drop as an unused allocation
    void* (*volatile allocate)(size_t) = &::operator new;
    void (*volatile deallocate)(void*) noexcept = &::operator delete;

}

// Every test program but tests_core, tests_codec and tests_crypto counts
// operator new (under ASan and TSan through the sanitizer's malloc hooks)
#define require_counted() ASSERT_TRUE(memory_meter::unmanaged_counted()) << "every test program but tests_core, tests_codec and tests_crypto counts operator new"

TEST(MemoryMeter, AKnownPatternGivesKnownAmounts) {
    require_counted();
    memory_meter m;
    void* a = allocate(block);
    void* b = allocate(block);   // two held: 8192
    deallocate(a);
    void* c = allocate(block);   // two held again
    m.stop();
    deallocate(b);
    deallocate(c);
    auto u = m.unmanaged();
    EXPECT_EQ(u.allocations, 3u);
    EXPECT_GE(u.allocated_bytes, 3 * block);
    EXPECT_LE(u.allocated_bytes, 3 * (block + slack));
    EXPECT_GE(u.peak_bytes, 2 * block);
    EXPECT_LE(u.peak_bytes, 2 * (block + slack));
    // the sums: nothing managed was allocated
    EXPECT_EQ(m.managed().allocations, 0u);
    EXPECT_EQ(m.allocations(), 3u);
    EXPECT_EQ(m.peak_bytes(), u.peak_bytes);
    EXPECT_EQ(m.allocated_bytes(), u.allocated_bytes);
}

TEST(MemoryMeter, ReadsWhileRunning) {
    require_counted();
    memory_meter m;
    void* a = allocate(block);
    EXPECT_EQ(m.unmanaged().allocations, 1u);
    void* b = allocate(block);
    EXPECT_EQ(m.unmanaged().allocations, 2u);
    deallocate(a);
    deallocate(b);
    EXPECT_GE(m.unmanaged().peak_bytes, 2 * block);
}

TEST(MemoryMeter, NothingOutsideTheScope) {
    require_counted();
    void* before = allocate(block);
    memory_meter m;
    deallocate(before);   // memory of before the scope given back: no negative peak, nothing allocated
    m.stop();
    void* after = allocate(block);   // after the scope
    deallocate(after);
    EXPECT_EQ(m.unmanaged().allocations, 0u);
    EXPECT_EQ(m.unmanaged().allocated_bytes, 0u);
    EXPECT_EQ(m.unmanaged().peak_bytes, 0u);
    EXPECT_EQ(m.peak_bytes(), 0u);
}

TEST(MemoryMeter, MetersNest) {
    require_counted();
    memory_meter outer;
    void* a = allocate(block);
    size_t inner_peak = 0, inner_allocations = 0;
    {
        memory_meter inner;
        void* b = allocate(block);
        deallocate(b);
        inner.stop();
        inner_peak = inner.unmanaged().peak_bytes;
        inner_allocations = inner.unmanaged().allocations;
    }
    void* c = allocate(16);
    deallocate(c);
    outer.stop();
    deallocate(a);
    EXPECT_EQ(inner_allocations, 1u);
    EXPECT_GE(inner_peak, block);
    EXPECT_LE(inner_peak, block + slack);
    // the outer saw a and the inner's b held at once
    EXPECT_EQ(outer.unmanaged().allocations, 3u);
    EXPECT_GE(outer.unmanaged().peak_bytes, 2 * block);
    EXPECT_LE(outer.unmanaged().peak_bytes, 2 * (block + slack));
}

// Each thread counts its own: a thread's megabyte is not the test thread's,
// and the test thread's blocks are not the other's
TEST(MemoryMeter, ThreadsDoNotMix) {
    require_counted();
    constexpr size_t big = size_t(1) << 20;
    size_t other_allocated = 0, other_allocations = 0, other_managed = 0;
    memory_meter m;
    void* mine = allocate(block);
    std::thread t([&] {
        memory_meter o;
        void* p = allocate(big);
        deallocate(p);
        o.stop();
        other_allocated = o.unmanaged().allocated_bytes;
        other_allocations = o.unmanaged().allocations;
        other_managed = o.managed().allocations;
    });
    t.join();
    deallocate(mine);
    m.stop();
    EXPECT_EQ(other_allocations, 1u);
    EXPECT_GE(other_allocated, big);
    EXPECT_LE(other_allocated, big + 4096);   // a large block: whole pages
    EXPECT_EQ(other_managed, 0u);
    // the test thread: its block and what std::thread allocated to start the thread, never the megabyte
    EXPECT_GE(m.unmanaged().allocated_bytes, block);
    EXPECT_LT(m.unmanaged().allocated_bytes, big);
}

namespace {
    // On a thread of its own: a meter over an 8 MiB block (the thread's
    // high-water), then `first` started and left running, then `later`;
    // elsewhere(first) runs on the calling thread while both run, then the
    // thread stops `later` and gives its unmanaged peak. The shape of a
    // survey feed's meter left running and stopped by the collector's sweep
    // on a collector thread while a later test's meter ran on that worker
    // (DESIGN 1126)
    template<class Elsewhere>
    size_t later_peak_after(Elsewhere elsewhere) {
        constexpr size_t big = size_t(8) << 20;
        std::atomic<int> step{0};
        std::unique_ptr<memory_meter> first;   // a meter holds no tracked word
        size_t later_peak = SIZE_MAX;
        std::thread t([&] {
            {
                memory_meter warm;
                void* p = allocate(big);
                deallocate(p);
            }
            first = std::make_unique<memory_meter>();
            memory_meter later;
            step.store(1);
            step.notify_all();
            while (step.load() != 2) {
                step.wait(1);
            }
            later.stop();
            later_peak = later.unmanaged().peak_bytes;
        });
        while (step.load() != 1) {
            step.wait(0);
        }
        elsewhere(*first);
        step.store(2);
        step.notify_all();
        t.join();
        return later_peak;
    }
}

// A meter stopped on another thread than the one it measures leaves that
// thread's counters alone: the later meter there, which allocated nothing,
// keeps a peak of 0 (8388480 B on 58320bac6, whose stop stored the first
// meter's saved high-water into them), and the stopped meter's figures read
// zero. A build with assertions ends the program at such a stop, a mistake
// of the test; abandon() is the form for any thread
TEST(MemoryMeter, AStopOnAnotherThreadLeavesThatThreadsLaterMeterAlone) {
    require_counted();
#if !defined(NDEBUG)
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH(later_peak_after([](memory_meter& first) { first.stop(); }), "stopped on another thread");
#else
    size_t first_peak = SIZE_MAX, first_allocations = SIZE_MAX;
    const size_t peak = later_peak_after([&](memory_meter& first) {
        first.stop();
        first_peak = first.unmanaged().peak_bytes;
        first_allocations = first.unmanaged().allocations;
    });
    EXPECT_EQ(peak, 0u);
    EXPECT_EQ(first_peak, 0u);
    EXPECT_EQ(first_allocations, 0u);
#endif
}

TEST(MemoryMeter, AnAbandonedMeterLeavesItsThreadAlone) {
    require_counted();
    size_t first_peak = SIZE_MAX, first_allocations = SIZE_MAX;
    const size_t peak = later_peak_after([&](memory_meter& first) {
        first.abandon();
        first_peak = first.unmanaged().peak_bytes;
        first_allocations = first.unmanaged().allocations;
    });
    EXPECT_EQ(peak, 0u);
    EXPECT_EQ(first_peak, 0u);
    EXPECT_EQ(first_allocations, 0u);
}

namespace {
    struct Small {
        long long words[8];
    };
}

// The engine's Debug counter: a slot per object, the pages of a buffer past a page
TEST(MemoryMeter, ManagedSlotsAndPages) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed allocations are counted in Debug builds only (sgcl/core/detail/memory_counters.h)";
    }
    memory_meter m;
    auto small = make_tracked<Small>();
    sgcl::vector<char> large;
    large.reserve(100000);
    m.stop();
    EXPECT_EQ(m.managed().allocations, 2u);
    // 100000 bytes and the buffer's header past a page of 65536: a range of
    // two pages (object_allocator.h; ASan's 16-byte redzone fits in them too)
    const size_t large_bytes = 2 * config::page_size;
    EXPECT_GE(m.managed().allocated_bytes, large_bytes + sizeof(Small));
    EXPECT_LE(m.managed().allocated_bytes, large_bytes + 2 * sizeof(Small) + 64);   // the small slot with a redzone at most
    // managed memory is freed by the collector only: the footprint is the total
    EXPECT_EQ(m.managed().peak_bytes, m.managed().allocated_bytes);
    EXPECT_EQ(m.unmanaged().allocations + m.managed().allocations, m.allocations());
}

TEST(MemoryMeter, ManagedThreadsDoNotMix) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed allocations are counted in Debug builds only (sgcl/core/detail/memory_counters.h)";
    }
    size_t other = 0;
    memory_meter m;
    std::thread t([&] {
        memory_meter o;
        {
            auto v = make_tracked<Small>();
        }
        o.stop();
        other = o.managed().allocations;
    });
    t.join();
    m.stop();
    EXPECT_EQ(other, 1u);
    EXPECT_EQ(m.managed().allocations, 0u);
}

// The linearity check: a call whose blocks grow with n passes; one that
// allocates 1 + 2 + ... + n bytes (n²/2 in all, n at most at once) fails
// on the total and not on the peak; a cost per unit above its bound fails;
// bounds left out fail
TEST(MemoryMeter, LinearPasses) {
    require_counted();
    auto gen = [](size_t n) { return n; };
    auto linear = [](size_t n) {
        std::vector<char> v(n);
        memory_linearity::keep(v.data());   // Release may drop an allocation nothing reads
        return v.size();
    };
    EXPECT_MEMORY_LINEAR(gen, linear, memory_linearity::Options{.peak_per_unit = 2, .allocated_per_unit = 2, .which = memory_linearity::memory::unmanaged});
    auto r = memory_linearity::measure(gen, linear, memory_linearity::Options{.peak_per_unit = 2, .allocated_per_unit = 2, .which = memory_linearity::memory::unmanaged});
    EXPECT_TRUE(r.ok) << r.describe();
    // a block of n (macOS: rounded up to 16 below 1009 bytes, to 512 above): about a byte per unit
    EXPECT_GE(r.at_kn.allocated_bytes, 4000u);
    EXPECT_NEAR(r.allocated_per_unit, 1.0, 0.2) << r.describe();
}

TEST(MemoryMeter, QuadraticTotalFails) {
    require_counted();
    auto gen = [](size_t n) { return n; };
    auto quadratic = [](size_t n) {
        size_t sum = 0;
        for (size_t i = 1; i <= n; ++i) {
            std::vector<char> v(i);
            memory_linearity::keep(v.data());
            sum += v.size();
        }
        return sum;
    };
    auto r = memory_linearity::measure(gen, quadratic, memory_linearity::Options{.n = 500, .peak_per_unit = 1e9, .allocated_per_unit = 1e9, .which = memory_linearity::memory::unmanaged});
    EXPECT_FALSE(r.ok);
    EXPECT_GT(r.allocated_ratio, 12) << r.describe();   // 16 for n² at the factor 4
    EXPECT_LT(r.peak_ratio, 6) << r.describe();          // at most one block of i at a time
    EXPECT_NE(r.describe().find("the total allocated grows faster than linearly"), std::string::npos) << r.describe();
}

TEST(MemoryMeter, BoundPerUnitFails) {
    require_counted();
    auto gen = [](size_t n) { return n; };
    auto wide = [](size_t n) {
        std::vector<char> v(100 * n);
        memory_linearity::keep(v.data());
        return v.size();
    };
    auto r = memory_linearity::measure(gen, wide, memory_linearity::Options{.peak_per_unit = 50, .allocated_per_unit = 50, .which = memory_linearity::memory::unmanaged});
    EXPECT_NEAR(r.peak_per_unit, 100, 5) << r.describe();
    if (r.bounds_checked) {
        EXPECT_FALSE(r.ok);
        EXPECT_NE(r.describe().find("the peak per unit is above its bound"), std::string::npos) << r.describe();
    }
    auto unbounded = memory_linearity::measure(gen, wide, memory_linearity::Options{.which = memory_linearity::memory::unmanaged});
    EXPECT_FALSE(unbounded.ok);
    EXPECT_NE(unbounded.describe().find("are required"), std::string::npos) << unbounded.describe();
}

// The managed side through the macro's measure: a vector of n ints, its
// buffers doubling (4 bytes an element at the end, about 8 allocated in all)
TEST(MemoryMeter, ManagedLinear) {
    auto gen = [](size_t n) { return n; };
    auto fill = [](size_t n) {
        sgcl::vector<int> v;
        for (size_t i = 0; i < n; ++i) {
            v.push_back(int(i));
        }
        return v.size();
    };
    auto r = memory_linearity::measure(gen, fill, memory_linearity::Options{.peak_per_unit = 16, .allocated_per_unit = 16, .which = memory_linearity::memory::managed});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
    EXPECT_GE(r.allocated_per_unit, 4) << r.describe();
}

// What libc++ allocates in its own compiled code (std::string's growth is
// instantiated in the dylib, not in this program) comes through the
// program's operator new too: the replacement is exported even where the
// Release flags hide the program's symbols
TEST(MemoryMeter, TheStandardLibrarysOwnCodeIsCounted) {
    require_counted();
    std::string s;
    memory_meter m;
    s.append(5000, 'x');
    m.stop();
    EXPECT_GE(m.unmanaged().allocations, 1u);
    EXPECT_GE(m.unmanaged().allocated_bytes, 5000u);
}

// A block of more than 1 MiB counts its size class, whatever was freed
// before it (memory_meter_new.cpp, to_size_class): macOS's malloc gives such
// a request a larger free region by the heap's history, and malloc_size
// reports the whole region, so a memory test passed or failed by the order
// of the tests before it. Requests of 1 to 8 MiB through operator new, in
// turn with frees over 16 blocks; before each, the same request through
// malloc, freed again at once, shows whether the heap gives a larger region
// at that moment, and the test asserts it did (the case is reached; macOS
// 26.5.2 arm64: 1323 of 2004 requests). A malloc that never gives a larger
// region fails the reach check: re-measure there, and if the platform no
// longer hands out larger regions, drop the reach check (and the cut it
// guards) on purpose, never skip or weaken it silently. The blocks are
// never written: address space, not memory.
TEST(MemoryMeter, ALargeBlockCountsItsSizeClassWhateverWasFreedBefore) {
    require_counted();
#if !defined(__APPLE__)
    GTEST_SKIP() << "macOS's malloc only: glibc's splits a free chunk, its malloc_usable_size at most a few words above the request";
#else
    if (!memory_meter::bounds_checked) {
        GTEST_SKIP() << "under a sanitizer the meter counts the bytes asked, not the block";
    }
    void* held[16] = {};
    uint32_t x = 7;
    auto next = [&x] {
        x = x * 1103515245u + 12345u;
        return x >> 8;
    };
    size_t larger = 0, requests = 0, miscounted = 0, first_n = 0, first_counted = 0;
    for (int i = 0; i < 4000; ++i) {
        const size_t k = next() % 16;
        if (held[k]) {
            deallocate(held[k]);
            held[k] = nullptr;
            continue;
        }
        const size_t n = (size_t(1) << 20) + 1 + next() % (size_t(7) << 20);
        void* p = std::malloc(n);
        larger += malloc_size(p) > malloc_good_size(n);
        std::free(p);
        memory_meter m;
        held[k] = allocate(n);
        m.stop();
        ++requests;
        if (m.unmanaged().allocated_bytes != malloc_good_size(n) || m.unmanaged().peak_bytes != malloc_good_size(n)) {
            if (!miscounted++) {
                first_n = n;
                first_counted = m.unmanaged().allocated_bytes;
            }
        }
    }
    for (void* p : held) {
        if (p) {
            deallocate(p);
        }
    }
    EXPECT_GT(larger, 0u) << "the heap never gave a larger region: the case is not reached";
    EXPECT_EQ(miscounted, 0u) << "of " << requests << " requests (" << larger << " that malloc gave a larger region), "
                              << miscounted << " counted other than their size class; the first: " << first_n << " B counted "
                              << first_counted << " B, its size class " << malloc_good_size(first_n);
    std::printf("large blocks: %zu requests, %zu given a larger region by malloc, %zu counted other than their size class\n", requests, larger,
                miscounted);
#endif
}

namespace {
    // Objects of a type of the test's own, 16 to a page: a pool's pages,
    // whose headers the slab gives by a batch
    struct PagedObject {
        unsigned char bytes[4000] = {};
    };

    struct HeaderReach {
        size_t steps = 0;          // the objects or buffers made until a block came
        bool reached = false;      // the process's heap grew by a slab's block
        size_t counted = 0;        // what the meter counted meanwhile
        size_t allocations = 0;
    };

    // Makes and holds `make(i)` under a meter until the process's malloc
    // heap grew by a block of the page headers (managed pages are not the
    // malloc heap) or `cap` were made: the most pages of a kind the process
    // held is its history (an earlier test, a repeated pass), so the count
    // that takes a new block is found, not fixed
    template<class Make>
    HeaderReach until_a_header_block(size_t cap, Make make) {
        HeaderReach r;
        const size_t h0 = memory_meter::process_heap_in_use();
        memory_meter m;
        for (; r.steps < cap && !r.reached; ++r.steps) {
            make(r.steps);
            r.reached = memory_meter::process_heap_in_use() >= h0 + 65536;
        }
        m.stop();
        r.counted = m.unmanaged().peak_bytes;
        r.allocations = m.unmanaged().allocations;
        return r;
    }
}

// The engine's page headers are not counted (memory_meter_internal.h:
// EngineHeaderBlock): a type's slab takes a block of 64 KiB for them on the
// thread that takes a page whenever the type's pages held at once pass the
// most the process held, never given back, and the meter counted it: package
// 1662 found WebDavClientShares.ClientsThatLeftLeaveNothing 65 536 B over its
// bound at 4n by the order of the tests before it. The slab takes its
// blocks in three functions; the two cases reach two of them: objects of a
// pool (a page's headers by a batch) and buffers past a page (a range of
// pages, its header one at a time, which the round-0 meter counted: 12
// blocks for 1 500 such buffers in the review of round 0). Each case holds
// what it makes until a block came (its reach check) and the meter may
// count none of it: what it made is managed, and the containers holding it
// were made before the meter
// the meter's figures of the slab's block, written in the meter (which links
// into the library's variants too), are the library's
static_assert(memory_meter_detail::EngineHeaderBlock == sgcl::detail::HeaderSlab::BlockSize);
static_assert(memory_meter_detail::EngineHeaderAlignment == sgcl::detail::HeaderSlab::Alignment);

TEST(MemoryMeter, TheEnginesPageHeadersAreNotCounted) {
    require_counted();
    if (!memory_meter::bounds_checked) {
        GTEST_SKIP() << "under a sanitizer the meter counts through the sanitizer's hooks, which see the slab's block as any other";
    }
    constexpr size_t Objects = 200000;   // 50 000 pages at most (800 MB of address space): a block serves far fewer
    sgcl::vector<tracked_ptr<PagedObject>> objects;
    objects.reserve(Objects);
    const HeaderReach pool = until_a_header_block(Objects, [&](size_t) { objects.push_back(tracked_ptr<PagedObject>(make_tracked<PagedObject>())); });
    EXPECT_TRUE(pool.reached) << Objects << " objects of 4 000 B took no block of the page headers: the case is not reached";
    EXPECT_LT(pool.counted, 65536u) << pool.steps << " objects of 4 000 B: " << pool.counted << " B counted in " << pool.allocations << " allocations";
    std::printf("pool objects: a block of the page headers after %zu, %zu B counted\n", pool.steps, pool.counted);
    objects.clear();

    constexpr size_t Buffers = 4000;   // 8 000 pages at most (500 MB of address space): a block serves about 125
    constexpr size_t Bytes = 70000;    // past a page of 65 536 B: a range of pages, its header from the slab one at a time
    sgcl::vector<sgcl::vector<unsigned char>> buffers;
    buffers.reserve(Buffers);
    const HeaderReach large = until_a_header_block(Buffers, [&](size_t) {
        buffers.emplace_back();
        buffers.back().reserve(Bytes);
    });
    EXPECT_TRUE(large.reached) << Buffers << " buffers of " << Bytes << " B took no block of the page headers: the case is not reached";
    EXPECT_LT(large.counted, 65536u) << large.steps << " buffers of " << Bytes << " B: " << large.counted << " B counted in " << large.allocations << " allocations";
    std::printf("buffers past a page: a block of the page headers after %zu, %zu B counted\n", large.steps, large.counted);
}
