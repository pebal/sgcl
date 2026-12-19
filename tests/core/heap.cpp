//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The managed heap: one reserved range, 64 KB pages from 2 MB chunks, a side
// table mapping every page (of a range, too) to its header.
#include <tests/managed_pages.h>
#include <tests/types.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>
#if !defined(_WIN32)
#include <time.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <mach/mach.h>   // task_info: the footprint the system charges the process
#endif

// An array is rooted only by a pointer to its first element: an interior
// pointer, tracked or not, keeps nothing once the owner is gone.
TEST(Heap_Tests, InteriorPointerDoesNotRootAnArray) {
    const size_t before = collector::get_live_object_count();
    {
        int* alias = nullptr;   // a raw word in this frame: a candidate root for the scan
        off_frame([&] {
            sgcl::vector<int> big(100000, 7);          // ~400 KB, 7 pages
            ASSERT_TRUE(sgcl::detail::Heap::contains(big.data()));
            alias = &big[50000];                       // 4th page of the range
            EXPECT_EQ(*alias, 7);
            // every page of the range maps to the same header
            auto page = sgcl::detail::Page::page_of(&big[0]);
            EXPECT_EQ(sgcl::detail::Page::page_of(&big[50000]), page);
            EXPECT_EQ(sgcl::detail::Page::page_of(&big[99999]), page);
            EXPECT_GE(page->page_count, 7u);
        });
        // the vector is gone; the alias into the array does not keep it
        EXPECT_EQ(collector::get_live_object_count(), before);
        EXPECT_EQ(sgcl::detail::Heap::page_of_checked(alias), nullptr);
    }
    // a pointer to the first element does, wherever it is: here a raw word
    // in a frame of its own, which the count after that frame no longer sees
    off_frame([&] {
        int* first = nullptr;
        off_frame([&] {
            sgcl::vector<int> big(100000, 9);
            first = big.data();
        });
        EXPECT_EQ(collector::get_live_object_count(), before + 1);
        EXPECT_EQ(first[99999], 9);
    });
    EXPECT_EQ(collector::get_live_object_count(), before);
}

TEST(Heap_Tests, LargeRangesAreReusedAndDecommitted) {
    const size_t before = collector::get_live_object_count();
    auto& heap = sgcl::detail::Heap::instance();
    const auto committed_before = heap.committed_bytes();
    std::mt19937 rng(7);
    std::uniform_int_distribution<size_t> size(20000, 400000);   // 80 KB .. 1.6 MB
    off_frame([&] {
        for (int round = 0; round < 40; ++round) {
            sgcl::vector<sgcl::vector<int>> batch;
            for (int i = 0; i < 8; ++i) {
                batch.emplace_back(size(rng), round);
            }
            for (auto& v : batch) {
                ASSERT_EQ(v[v.size() / 2], round);
            }
            if (round % 10 == 9) {
                batch.clear();
                collector::force_collect(true);
            }
        }
    });
    EXPECT_EQ(collector::get_live_object_count(), before);
    // Everything was freed. Chunks go back to the system once they have been
    // free for a whole cycle, beyond the committed reserve, so give the
    // collector a few cycles and allow the reserve plus a little slack.
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
    }
    auto slack = (sgcl::config::heap_free_chunk_reserve + 8) * sgcl::detail::Heap::ChunkSize;
    EXPECT_LE(heap.committed_bytes(), committed_before + slack);
}

// The trim (Heap::trim, once a cycle on the collector's thread) called by
// the test one call at a time, the collector standing at a gate of the
// stepper, so that no cycle trims beside it. A range of the reserve's
// count of chunks and eight more, freed: at least seven whole chunks past
// the reserve wait for the trim.
namespace {
    // A limit that puts the heap under pressure (committed * 100 >= limit
    // * config::heap_pressure_percent) and leaves a quarter of it free for
    // what other threads commit meanwhile
    size_t pressure_limit(const sgcl::detail::Heap& heap) {
        return heap.committed_bytes() / sgcl::config::heap_pressure_percent * 100;
    }

    size_t trim_pages() {
        return (sgcl::config::heap_free_chunk_reserve + 8) * sgcl::detail::Heap::PagesPerChunk;
    }

    // Every chunk free before the test returned, the reserve's too (a
    // trim under pressure keeps none), so that the free chunks the trim
    // sees below are the test's range: an older one past its idle cycles
    // would go back first, beside the reserve
    void trim_settled(sgcl::detail::Heap& heap) {
        const auto original = heap.memory_limit();
        heap.set_memory_limit(pressure_limit(heap));
        heap.trim();
        heap.set_memory_limit(original);
    }

    // A range alloc_range returned, made writable as the library's
    // allocator of objects past a page makes the range it takes
    // (object_allocator.h): under the address sanitizer the range's last use
    // may have left it marked freed (the sweep marks the first megabyte of a
    // dead buffer's range, collector.h: _poison_slot), which that allocator
    // lifts and alloc_range does not. Lifted where the range is taken, so
    // that a mark set while the test holds the range is still reported. In
    // a build without the sanitizer nothing is done.
    void* writable(void* p, size_t pages) {
        if (p) {
            SGCL_ASAN_RELEASE(p, pages * sgcl::config::page_size);
        }
        return p;
    }

    // Every 4 KB of the range written: its pages resident and dirty, as a
    // program's buffer is
    void touch(void* p, size_t pages) {
        auto bytes = (volatile char*)p;
        for (size_t off = 0; off < pages * sgcl::config::page_size; off += 4096) {
            bytes[off] = 1;
        }
    }
}

// A free chunk stays committed through config::heap_trim_idle_cycles
// trims (the first one sees it free since its own cycle) and goes back at
// the next: on Apple two whole idle cycles, since a program dropping a
// large buffer each round keeps three rooms in turn (live, dropped and not
// yet swept, free) and a chunk returned after one cycle was the next
// round's, which paid 3.3 to 4.8 ms of system time a 64 MiB room to take it
// again (DESIGN 1072). Fails on 035407a96, where the second trim returns it.
TEST(Heap_Tests, AFreeChunkGoesBackAfterTheIdleCyclesOfTheTrim) {
    auto& heap = sgcl::detail::Heap::instance();
    const size_t idle = sgcl::config::heap_trim_idle_cycles;
    const size_t chunk = sgcl::detail::Heap::ChunkSize;
    collector::stepper s;   // no cycle, so no trim, runs on its own from here
    trim_settled(heap);
    const auto pages = trim_pages();
    void* p = heap.alloc_range(pages);
    ASSERT_NE(p, nullptr);
    heap.free_range(p, pages);
    const auto committed = heap.committed_bytes();
    for (size_t i = 0; i < idle; ++i) {
        heap.trim();
        EXPECT_GE(heap.committed_bytes(), committed) << "returned at trim " << i + 1 << " of " << idle << " idle";
    }
    heap.trim();
    // returned down to the reserve: the range's whole chunks past it, at
    // least seven (a range from a bin may start inside a chunk)
    EXPECT_LE(heap.committed_bytes() + 7 * chunk, committed) << "kept after " << idle + 1 << " trims";
}

// Under memory pressure (committed at config::heap_pressure_percent of the
// limit or more) the trim keeps nothing: every free chunk goes back at
// its first trim, the reserve's too, whatever the idle count.
TEST(Heap_Tests, UnderPressureTheTrimReturnsEveryFreeChunkAtOnce) {
    auto& heap = sgcl::detail::Heap::instance();
    const size_t chunk = sgcl::detail::Heap::ChunkSize;
    const auto original = heap.memory_limit();
    collector::stepper s;
    trim_settled(heap);
    const auto pages = trim_pages();
    void* p = heap.alloc_range(pages);
    ASSERT_NE(p, nullptr);
    heap.free_range(p, pages);
    const auto committed = heap.committed_bytes();
    heap.set_memory_limit(pressure_limit(heap));
    ASSERT_TRUE(heap.under_pressure());
    heap.trim();
    const auto after = heap.committed_bytes();
    heap.set_memory_limit(original);
    // at least the range's whole chunks, the reserve's count and seven
    EXPECT_LE(after + (sgcl::config::heap_free_chunk_reserve + 7) * chunk, committed);
}

#if defined(__APPLE__)
namespace {
    // phys_footprint: what the system charges the process (Activity
    // Monitor's Memory column, the jetsam limit), resident dirty pages
    // that were not advised reusable
    int64_t footprint() {
        task_vm_info_data_t info{};
        mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
        if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &count) != KERN_SUCCESS) {
            return -1;
        }
        return (int64_t)info.phys_footprint;
    }
}

// On Apple the trim decommits with MADV_FREE_REUSABLE: the pages it
// returns leave the footprint at once, and a chunk committed again takes
// MADV_FREE_REUSE (os::reuse), its pages counted again by the REUSE. The
// MADV_DONTNEED of 035407a96 left them in the footprint (the probe of
// DESIGN 1067: 132 to 389 MB at idle against 64 MB committed): fails there.
// The trim under pressure, so that every free chunk goes back and the
// test's written range among them; 4 MB of slack for what the process's
// other threads write meanwhile.
//
// The footprint is the process's, and what the system counts in it
// depends on the process's past as well as on the trim: a heap page that
// was in use when the process forked stays in the footprint after
// MADV_FREE_REUSABLE until the process writes it again, whatever the child
// did (exited, was killed, called exec), and after a child that crashed
// (the fast death tests of Heap_Tests.TheChildOfAForkReadsAndExitsOrFails
// abort, and so do others) even then, together with the pages written
// while that child lived; the call succeeds (macOS 26.5.2: 5 of the
// range's 40 chunks left the footprint with that test run earlier in the
// process, 21 in the stage close's run; the measurements in DESIGN 1110).
// So the cycle runs in a process of its own, the test binary started
// again for this test alone (the threadsafe style of death tests), where
// no earlier test forked; its figures go to stderr, which the failure
// shows (DESIGN 1110).
namespace {
    // The trim and the reuse of a written range, measured; 0 when the
    // footprint followed both, else 1 with the figures on stderr
    int footprint_cycle() {
        auto& heap = sgcl::detail::Heap::instance();
        const int64_t chunk = sgcl::detail::Heap::ChunkSize;
        const int64_t slack = int64_t(4) << 20;
        const auto original = heap.memory_limit();
        collector::stepper s;
        trim_settled(heap);
        const auto pages = trim_pages();
        // the range's whole chunks, written and freed
        const int64_t written = int64_t(pages / sgcl::detail::Heap::PagesPerChunk - 1) * chunk;
        void* p = writable(heap.alloc_range(pages), pages);
        if (!p) {
            std::fprintf(stderr, "no range of %zu pages\n", pages);
            return 1;
        }
        touch(p, pages);
        heap.free_range(p, pages);
        const int64_t committed = (int64_t)heap.committed_bytes();
        const int64_t before = footprint();
        heap.set_memory_limit(pressure_limit(heap));
        const bool pressure = heap.under_pressure();
        heap.trim();
        heap.set_memory_limit(original);
        const int64_t returned = committed - (int64_t)heap.committed_bytes();
        const int64_t after = footprint();
        // committed again and written: in the footprint again
        p = writable(heap.alloc_range(pages), pages);
        if (!p) {
            std::fprintf(stderr, "no range of %zu pages the second time\n", pages);
            return 1;
        }
        touch(p, pages);
        const int64_t again = footprint();
        heap.free_range(p, pages);
        const bool ok = before > 0 && pressure && returned >= written && before - after >= written - slack && again - after >= written - slack;
        if (!ok) {
            std::fprintf(stderr, "pressure %d, returned %lld of %lld written; footprint %lld -> %lld after the trim, -> %lld written again; at least %lld expected each way\n",
                         (int)pressure, (long long)returned, (long long)written, (long long)before, (long long)after, (long long)again,
                         (long long)(written - slack));
        }
        return ok ? 0 : 1;
    }
}

TEST(Heap_Tests, OnAppleTheChunksTheTrimReturnsLeaveTheFootprint) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // the binary started again: no earlier test's fork in its past
    EXPECT_EXIT(::_exit(footprint_cycle()), ::testing::ExitedWithCode(0), "");
}
#endif

// The Apple advice of the chunks a range takes back from the trim
// (MADV_FREE_REUSE, os::reuse) runs after the heap's mutex is released,
// before alloc_range returns (DESIGN 1081): under the mutex, a re-take of
// 64 MiB held it about 4 ms and every thread needing a page waited. Seen
// through the heap's test hook (heap.h: debug_reuse_hook), called in every
// build (DESIGN 1089) before each advice with its address and length.
#if defined(__APPLE__)
namespace {
    using sgcl::detail::Heap;

    // What the hook saw, and the one call it holds until released
    struct ReuseWatch {
        std::mutex m;
        std::condition_variable cv;
        std::vector<std::pair<uintptr_t, size_t>> calls;
        uintptr_t hold = 0;   // a call advising this address is held
        bool held = false;
        bool released = false;
    };
    // static: a call of another thread may still be in the hook when a test
    // ends (WatchReuse resets it for the next)
    ReuseWatch reuse_watch;

    void watch_reuse(void* p, size_t bytes) noexcept {
        std::unique_lock lock(reuse_watch.m);
        reuse_watch.calls.push_back({(uintptr_t)p, bytes});
        if (reuse_watch.hold == (uintptr_t)p && !reuse_watch.held) {
            reuse_watch.held = true;
            reuse_watch.cv.notify_all();
            reuse_watch.cv.wait(lock, [] { return reuse_watch.released; });
        }
    }

    struct WatchReuse {
        WatchReuse() {
            std::lock_guard lock(reuse_watch.m);
            reuse_watch.calls.clear();
            reuse_watch.hold = 0;
            reuse_watch.held = false;
            reuse_watch.released = false;
            sgcl::detail::debug_reuse_hook.store(watch_reuse);
        }
        ~WatchReuse() {
            sgcl::detail::debug_reuse_hook.store(nullptr);
        }
    };

    // Every free chunk advised: the trim under pressure
    void advise_free_chunks(Heap& heap) {
        const auto original = heap.memory_limit();
        heap.set_memory_limit(pressure_limit(heap));
        heap.trim();
        heap.set_memory_limit(original);
    }

    // A free range of whole chunks at a chunk boundary, a chunk for each
    // letter of `pattern`: 'a' advised by the trim (MADV_FREE_REUSABLE),
    // 'c' free and committed. Inside a frame the test holds, so that the
    // range begins after a held page and ends at a held chunk; the trim,
    // under pressure, advises the 'a' chunks before the 'c' ones are freed.
    // Under a stepper: no cycle trims meanwhile.
    struct Room {
        uintptr_t frame;
        size_t frame_pages;
        uintptr_t first;
        size_t chunks;
    };

    Room make_room(Heap& heap, const char* pattern) {
        Room r{};
        r.chunks = std::strlen(pattern);
        r.frame_pages = (r.chunks + 2) * Heap::PagesPerChunk;
        r.frame = (uintptr_t)heap.alloc_range(r.frame_pages);
        if (!r.frame) {
            return r;
        }
        r.first = (r.frame + Heap::PageSize + Heap::ChunkSize - 1) & ~(uintptr_t)(Heap::ChunkSize - 1);
        for (size_t i = 0; i < r.chunks; ++i) {
            if (pattern[i] == 'a') {
                heap.free_range((void*)(r.first + i * Heap::ChunkSize), Heap::PagesPerChunk);
            }
        }
        advise_free_chunks(heap);
        for (size_t i = 0; i < r.chunks; ++i) {
            if (pattern[i] == 'c') {
                heap.free_range((void*)(r.first + i * Heap::ChunkSize), Heap::PagesPerChunk);
            }
        }
        return r;
    }

    // `pages` taken until they land on the room: first fit takes any other
    // free range of that size or more before it, each kept in `others`.
    // The room is read and written (read_and_write): under the address
    // sanitizer it may lie where an earlier test's dead buffers lay
    // (writable)
    void* take_room(Heap& heap, const Room& r, size_t pages, std::vector<void*>& others) {
        for (int i = 0; i < 100000; ++i) {
            void* p = heap.alloc_range(pages);
            if (!p || (uintptr_t)p == r.first) {
                return writable(p, pages);
            }
            others.push_back(p);
        }
        return nullptr;
    }

    void give_back(Heap& heap, const Room& r, void* taken, size_t pages, const std::vector<void*>& others) {
        if (taken) {
            heap.free_range(taken, pages);
        }
        for (auto p : others) {
            heap.free_range(p, pages);
        }
        heap.free_range((void*)r.frame, (r.first - r.frame) / Heap::PageSize);
        auto after = r.first + r.chunks * Heap::ChunkSize;
        heap.free_range((void*)after, r.frame_pages - (after - r.frame) / Heap::PageSize);
    }

    // The calls the hook saw inside the room, in their order: (first
    // chunk, chunks) from the room's start
    std::vector<std::pair<size_t, size_t>> room_calls(const Room& r) {
        std::lock_guard lock(reuse_watch.m);
        std::vector<std::pair<size_t, size_t>> calls;
        for (auto [p, bytes] : reuse_watch.calls) {
            if (p >= r.first && p < r.first + r.chunks * Heap::ChunkSize) {
                calls.push_back({(p - r.first) / Heap::ChunkSize, bytes / Heap::ChunkSize});
            }
        }
        return calls;
    }

    // The room's pages, read and then written and read back
    bool read_and_write(void* p, size_t pages) {
        auto bytes = (volatile unsigned char*)p;
        const size_t size = pages * Heap::PageSize;
        unsigned sum = 0;
        for (size_t off = 0; off < size; off += 4096) {
            sum += bytes[off];
        }
        (void)sum;
        for (size_t off = 0; off < size; off += 4096) {
            bytes[off] = (unsigned char)(off >> 12);
        }
        for (size_t off = 0; off < size; off += 4096) {
            if (bytes[off] != (unsigned char)(off >> 12)) {
                return false;
            }
        }
        return true;
    }
}
#endif

// A range taken back from the trim's advice advises each run of contiguous
// advised chunks it covers whole once, after the lock, and nothing else: a
// range of committed chunks makes no call; a chunk the range covers in part
// (its last) is advised under the lock, before the runs, as its other pages
// are free for another range; past the eight runs a range notes, the rest
// is advised under the lock, every advised chunk still once. Fails on
// 35561fc5b, which advised chunk by chunk under the lock: four calls for
// "aaaa".
TEST(Heap_Tests, ARangeTakenBackAdvisesEachRunOfItsAdvisedChunksOnce) {
#if !defined(__APPLE__)
    GTEST_SKIP() << "the advice pair is Apple's (os.h: decommit)";
#else
    using Calls = std::vector<std::pair<size_t, size_t>>;
    auto& heap = Heap::instance();
    collector::stepper s;
    trim_settled(heap);
    WatchReuse watch;
    struct Case {
        const char* pattern;
        size_t pages;      // 0: the whole room
        Calls calls;       // sorted
    };
    const Case cases[] = {
        {"aaaa", 0, {{0, 4}}},
        {"cccc", 0, {}},
        {"aacaccaaa", 0, {{0, 2}, {3, 1}, {6, 3}}},
        {"aaa", 2 * Heap::PagesPerChunk + 5, {{0, 2}, {2, 1}}},
        {"acacacacacacacacacac", 0, {{0, 1}, {2, 1}, {4, 1}, {6, 1}, {8, 1}, {10, 1}, {12, 1}, {14, 1}, {16, 1}, {18, 1}}},
    };
    for (auto& c : cases) {
        auto room = make_room(heap, c.pattern);
        ASSERT_NE(room.frame, 0u);
        const size_t pages = c.pages ? c.pages : room.chunks * Heap::PagesPerChunk;
        {
            std::lock_guard lock(reuse_watch.m);   // an earlier case's room may have lain here
            reuse_watch.calls.clear();
        }
        std::vector<void*> others;
        void* taken = take_room(heap, room, pages, others);
        ASSERT_EQ((uintptr_t)taken, room.first) << c.pattern;
        auto calls = room_calls(room);
        if (c.pages) {
            // the last chunk, covered in part, under the lock: first
            ASSERT_FALSE(calls.empty()) << c.pattern;
            EXPECT_EQ(calls.front(), std::make_pair(room.chunks - 1, size_t(1))) << c.pattern;
        }
        std::sort(calls.begin(), calls.end());
        EXPECT_EQ(calls, c.calls) << c.pattern;
        EXPECT_TRUE(read_and_write(taken, pages)) << c.pattern;
        give_back(heap, room, taken, pages, others);
    }
#endif
}

// A thread allocating a page is not held while another advises a range it
// takes back: the hook holds the range's advice until the page has been
// allocated, then lets it go, and the range's pages are read and written.
// A direct signal, no time measured; 30 s is the net. Fails on 35561fc5b,
// where the advice ran under the heap's mutex: the page waited for the
// hook's release.
TEST(Heap_Tests, APageIsAllocatedWhileARangeTakenBackIsAdvised) {
#if !defined(__APPLE__)
    GTEST_SKIP() << "the advice pair is Apple's (os.h: decommit)";
#else
    auto& heap = Heap::instance();
    collector::stepper s;
    trim_settled(heap);
    WatchReuse watch;
    auto room = make_room(heap, "aaaa");
    ASSERT_NE(room.frame, 0u);
    const size_t pages = room.chunks * Heap::PagesPerChunk;
    {
        std::lock_guard lock(reuse_watch.m);
        reuse_watch.calls.clear();   // the frame's own take may have advised the room's chunks
        reuse_watch.hold = room.first;
    }
    std::vector<void*> others;
    void* taken = nullptr;
    std::thread taker([&] {
        taken = take_room(heap, room, pages, others);
    });
    bool held;
    {
        std::unique_lock lock(reuse_watch.m);
        held = reuse_watch.cv.wait_for(lock, std::chrono::seconds(30), [] { return reuse_watch.held; });
    }
    EXPECT_TRUE(held) << "the range's advice never reached the hook";
    std::mutex m;
    std::condition_variable cv;
    bool allocated = false;
    std::thread allocator([&] {
        void* page = nullptr;
        auto n = heap.alloc_pages(&page, 1);
        if (n) {
            heap.free_pages(&page, n);
        }
        std::lock_guard lock(m);
        allocated = n == 1;
        cv.notify_all();
    });
    bool done;
    {
        std::unique_lock lock(m);
        done = cv.wait_for(lock, std::chrono::seconds(30), [&] { return allocated; });
    }
    EXPECT_TRUE(done) << "a page waited 30 s for the advice of a range taken back (the heap's mutex held across it)";
    {
        std::lock_guard lock(reuse_watch.m);
        reuse_watch.released = true;
    }
    reuse_watch.cv.notify_all();
    taker.join();
    allocator.join();
    ASSERT_EQ((uintptr_t)taken, room.first);
    EXPECT_EQ(room_calls(room), (std::vector<std::pair<size_t, size_t>>{{0, 4}}));
    EXPECT_TRUE(read_and_write(taken, pages));
    give_back(heap, room, taken, pages, others);
#endif
}

// A range whose commit the memory limit refuses half-way: the limit leaves
// room for two chunks, so of the room "aaaa" chunks 0 and 1 are committed
// and the commit of chunk 2 is refused. alloc_range answers nullptr, the two
// committed chunks get their advice as one run before they go back to the
// free ranges (nothing left committed and unadvised), and chunks 2 and 3
// stay decommitted with their advice pending, the refused one's bit
// restored. Taken again under the old limit, the range advises chunks 2 and
// 3 once, as one run, and chunks 0 and 1 not again.
// First fit may land on another free range before the room (one an earlier
// test left, its chunks decommitted by the trim): each attempt sets the
// limit two chunks above what is committed then and is repeated while
// another range takes it, taken or refused with the room untouched; the
// room's own refusal shows in the hook's calls inside it. The second case
// puts such a range there: a room made before the test's own.
TEST(Heap_Tests, ARangeRefusedAtTheLimitHalfWayAdvisesWhatItCommittedAndKeepsTheRest) {
#if !defined(__APPLE__)
    GTEST_SKIP() << "the advice pair is Apple's (os.h: decommit)";
#else
    using Calls = std::vector<std::pair<size_t, size_t>>;
    auto& heap = Heap::instance();
    collector::stepper s;
    trim_settled(heap);
    WatchReuse watch;
    for (bool ahead : {false, true}) {
        SCOPED_TRACE(ahead ? "another advised range made before the room" : "the heap as the earlier tests left it");
        Room before_room{};
        if (ahead) {
            before_room = make_room(heap, "aaaa");
            ASSERT_NE(before_room.frame, 0u);
        }
        auto room = make_room(heap, "aaaa");
        ASSERT_NE(room.frame, 0u);
        const size_t pages = room.chunks * Heap::PagesPerChunk;
        const auto limit = heap.memory_limit();
        std::vector<void*> others;   // other ranges first fit took before the room
        size_t committed = 0;
        bool refused = false;
        int attempts = 0;
        for (; attempts < 100000 && !refused; ++attempts) {
            {
                std::lock_guard lock(reuse_watch.m);
                reuse_watch.calls.clear();
            }
            committed = heap.committed_bytes();
            heap.set_memory_limit(committed + 2 * Heap::ChunkSize);
            void* p = heap.alloc_range(pages);
            heap.set_memory_limit(limit);
            if (p && (uintptr_t)p == room.first) {
                give_back(heap, room, p, pages, others);
                FAIL() << "the limit did not refuse the room's third chunk";
            }
            if (p) {
                others.push_back(p);
            } else {
                refused = !room_calls(room).empty();   // else another range was refused, its committed chunks back free
            }
        }
        ASSERT_TRUE(refused) << "the room was never reached";
        EXPECT_EQ(heap.committed_bytes(), committed + 2 * Heap::ChunkSize) << "the room's chunks 0 and 1 committed, nothing else";
        EXPECT_EQ(room_calls(room), (Calls{{0, 2}})) << "chunks 0 and 1 advised as one run before the range went back";
        {
            std::lock_guard lock(reuse_watch.m);
            reuse_watch.calls.clear();
        }
        const auto held = others.size();
        const auto committed_before = heap.committed_bytes();
        void* taken = take_room(heap, room, pages, others);
        ASSERT_EQ((uintptr_t)taken, room.first);
        EXPECT_EQ(room_calls(room), (Calls{{2, 2}})) << "chunks 2 and 3 advised once, chunks 0 and 1 not again";
        if (others.size() == held) {   // nothing else taken on the way: the room's chunks 2 and 3 alone
            EXPECT_EQ(heap.committed_bytes(), committed_before + 2 * Heap::ChunkSize);
        } else {                       // the ranges taken on the way commit their own
            EXPECT_GE(heap.committed_bytes(), committed_before + 2 * Heap::ChunkSize);
        }
        std::printf("[   info   ] %s: the room refused at attempt %d, %zu other ranges taken before it, %zu on the second take\n",
                    ahead ? "a range made ahead" : "as left", attempts, held, others.size() - held);
        EXPECT_TRUE(read_and_write(taken, pages));
        give_back(heap, room, taken, pages, others);
        if (ahead) {
            give_back(heap, before_room, nullptr, pages, {});
        }
    }
#endif
}

namespace {
    // n objects of T made and dropped at once, in a frame of their own
    template<class T>
    SGCL_NOINLINE void churn(size_t n) {
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<T> p = make_tracked<T>();
        }
    }

    // A cycle with the caller's dead frames zeroed, three times: the
    // sweep, the release of the pages, the return of the chunks
    SGCL_ALWAYS_INLINE size_t live_bytes_settled() {
        settle_heap();
        return collector::get_statistics().live_bytes;
    }
}

// A page whose objects all die goes back to the heap. The sweep counts the
// slots it frees in the page's unused_counter_gc (page.h: uint16_t), and the
// release takes a page once the count exceeds half its slots: a page of
// 1-byte objects has 65536 slots, and 65536 freed at once wraps the counter
// to 0, so the page is never released. Four pages of uint16_t (32768 a
// page) come back; four pages of char must too.
TEST(Heap_Tests, PagesOfOneByteObjectsAreReleased) {
    const auto before = live_bytes_settled();
    churn<uint16_t>(4 * 32768 + 10);
    const auto after_u16 = live_bytes_settled();
    // the allocator keeps the partly used page it owns: at most one page more
    EXPECT_LE(after_u16, before + config::page_size) << "uint16_t: " << (after_u16 - before) / config::page_size << " pages kept";
    churn<char>(4 * 65536 + 10);
    const auto after_char = live_bytes_settled();
    EXPECT_LE(after_char, after_u16 + config::page_size) << "char: " << (after_char - after_u16) / config::page_size << " pages kept";
}

TEST(Heap_Tests, CheckedLookupRejectsForeignPointers) {
    int local = 0;
    auto foreign = std::make_unique<int>(0);
    EXPECT_FALSE(sgcl::detail::Heap::contains(&local));
    EXPECT_FALSE(sgcl::detail::Heap::contains(foreign.get()));
    EXPECT_EQ(sgcl::detail::Heap::page_of_checked(&local), nullptr);
    EXPECT_EQ(sgcl::detail::Heap::page_of_checked(foreign.get()), nullptr);
    tracked_ptr<int> managed = make_tracked<int>(1);
    EXPECT_TRUE(sgcl::detail::Heap::contains(managed.get()));
    EXPECT_NE(sgcl::detail::Heap::page_of_checked(managed.get()), nullptr);
    // A free page inside the reservation has no header. The page is made
    // free here, a pool page and a range taken from the heap and given
    // back, since no fixed address is free: an earlier test's pages may lie
    // anywhere (the address 64 chunks past this object was a live page
    // after another order of the tests: --gtest_shuffle --gtest_random_seed=29102)
    auto& heap = sgcl::detail::Heap::instance();
    void* page = nullptr;
    ASSERT_EQ(heap.alloc_pages(&page, 1), 1u);
    heap.free_pages(&page, 1);
    EXPECT_TRUE(sgcl::detail::Heap::contains(page));
    EXPECT_EQ(sgcl::detail::Heap::page_of_checked(page), nullptr);
    constexpr size_t RangePages = sgcl::detail::Heap::PagesPerChunk + 1;
    void* range = heap.alloc_range(RangePages);
    ASSERT_NE(range, nullptr);
    heap.free_range(range, RangePages);
    for (size_t i = 0; i < RangePages; ++i) {
        const char* p = (const char*)range + i * sgcl::config::page_size;
        EXPECT_TRUE(sgcl::detail::Heap::contains(p)) << "page " << i;
        EXPECT_EQ(sgcl::detail::Heap::page_of_checked(p), nullptr) << "page " << i;
    }
}

// The mutators' forms of the range test (heap.h: HeapGlobals: the size
// read with acquire) answer as the collector's at every edge of the
// range: null, a stack and a malloc address, the byte before the base,
// the base, the last byte, the byte past the end, the highest address,
// a managed object and its last byte
TEST(Heap_Tests, AcquireFormsOfTheRangeTestAtItsEdges) {
    using sgcl::detail::Heap;
    tracked_ptr<int> managed = make_tracked<int>(1);
    int local = 0;
    auto foreign = std::make_unique<int>(0);
    const uintptr_t base = Heap::base();
    const size_t size = Heap::size();
    ASSERT_NE(base, 0u);
    ASSERT_NE(size, 0u);
    struct Edge {
        const void* p;
        bool inside;
    };
    const Edge edges[] = {
        {nullptr, false},
        {&local, false},
        {foreign.get(), false},
        {(const void*)(base - 1), false},
        {(const void*)base, true},
        {(const void*)(base + size - 1), true},
        {(const void*)(base + size), false},
        {(const void*)UINTPTR_MAX, false},
        {managed.get(), true},
        {(const char*)managed.get() + sizeof(int) - 1, true},
    };
    for (size_t i = 0; i < std::size(edges); ++i) {
        const auto& e = edges[i];
        EXPECT_EQ(Heap::contains(e.p), e.inside) << "edge " << i;
        EXPECT_EQ(Heap::contains_acquire(e.p), e.inside) << "edge " << i;
        EXPECT_EQ(Heap::page_of_checked_acquire(e.p), Heap::page_of_checked(e.p)) << "edge " << i;
        if (!e.inside) {
            EXPECT_EQ(Heap::page_of_checked_acquire(e.p), nullptr) << "edge " << i;
        }
    }
    EXPECT_NE(Heap::page_of_checked_acquire(managed.get()), nullptr);
    EXPECT_EQ(Heap::page_of_checked_acquire(managed.get()), Heap::page_of(managed.get()));
    EXPECT_TRUE(detail::Page::is_object(managed.get()));
    EXPECT_FALSE(detail::Page::is_object(&local));
    EXPECT_FALSE(detail::Page::is_object(foreign.get()));
    EXPECT_EQ(Heap::instance().reserved_bytes(), size);
}

// Per-page retention of large arrays: an alias into an element keeps only the
// pages of that element (and page 0) alive; the other pages lose their
// elements, exactly once, and go back to the heap.
namespace {
    constexpr int ElemCount = 160000;   // 16-byte elements: ~39 pages
    sgcl::atomic<int> elem_destroyed[ElemCount];

    struct Child {
        int v;
    };

    struct Elem {
        ~Elem() {
            if (id >= 0 && id < ElemCount) {
                elem_destroyed[id].fetch_add(1);
            }
        }
        int id = -1;
        tracked_ptr<Child> child;
    };

    void reset_destroyed() {
        for (auto& d : elem_destroyed) {
            d.store(0);
        }
    }

    size_t elements_per_page() {
        return sgcl::config::page_size / sizeof(Elem);
    }
}

TEST(Heap_Tests, LargeArrayFullyRetainedByItsOwner) {
    constexpr int Count = 40;
    constexpr int Elements = 250000;   // 1 MB of int per vector, 17 pages
    sgcl::vector<sgcl::vector<int>> keep;
    for (int i = 0; i < Count; ++i) {
        keep.emplace_back(Elements, i);
    }
    sgcl::vector<int> on_stack[4];
    for (int i = 0; i < 4; ++i) {
        on_stack[i] = sgcl::vector<int>(Elements, -1 - i);
    }
    for (int round = 0; round < 4; ++round) {
        collector::force_collect(true);
        // fresh garbage of the same shape would land in any freed pages
        for (int i = 0; i < Count; ++i) {
            sgcl::vector<int> garbage(Elements, 1000 + i);
            ASSERT_EQ(garbage[Elements - 1], 1000 + i);
        }
        collector::force_collect(true);
        for (int i = 0; i < Count; ++i) {
            auto base = (char*)keep[i].data();
            auto page = sgcl::detail::Page::page_of(base);
            for (size_t p = 0; p < page->page_count; ++p) {
                ASSERT_EQ(sgcl::detail::Heap::page_of_checked(base + p * sgcl::config::page_size), page) << "vector " << i << " page " << p;
            }
            for (int j = 0; j < Elements; j += 4093) {
                ASSERT_EQ(keep[i][j], i) << "vector " << i << " element " << j;
            }
            ASSERT_EQ(keep[i][Elements - 1], i);
        }
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < Elements; j += 4093) {
                ASSERT_EQ(on_stack[i][j], -1 - i);
            }
        }
    }
}

// Commit limit: above the pressure threshold the collector cycles quickly and
// returns every free chunk; at the limit an allocation forces a collection
// and, if that does not free enough, ends the program with one line on
// stderr instead of letting the process grow into the OOM killer.
TEST(Heap_Tests, CommitLimitCollectsThenEnds) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // a forked child may not allocate managed memory (os.h)
    const auto original = collector::get_memory_limit();
    EXPECT_GT(sgcl::detail::os::memory_limit(), 0u);
    EXPECT_LE(sgcl::detail::os::memory_limit(), sgcl::detail::os::physical_memory());
    EXPECT_GT(original, 0u);
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    const auto base = collector::get_committed_memory();
    const auto limit = base + 32 * sgcl::detail::Heap::ChunkSize;   // 64 MB of headroom
    collector::set_memory_limit(limit);

    // 1. short-lived garbage far beyond the limit: the collector keeps up
    for (int i = 0; i < 300; ++i) {
        sgcl::vector<int> v(250000, i);                 // 1 MB each, 300 MB in total
        ASSERT_EQ(v[1000], i);
    }
    EXPECT_LE(collector::get_committed_memory(), limit);

    // 2. live data beyond the limit: the collection frees nothing, and the
    // program ends with the diagnostic, the heap still under the cap
    EXPECT_DEATH({
        sgcl::vector<sgcl::vector<int>> keep;
        for (int i = 0; i < 300; ++i) {
            keep.emplace_back(250000, i);
        }
    }, "sgcl: out of managed memory: [0-9]+ bytes committed, limit [0-9]+");
    EXPECT_LE(collector::get_committed_memory(), limit);

    // 3. a destructor run by the sweep that allocates past the limit: it
    // cannot wait for the cycle it is part of (collector.h:
    // collect_for_allocation), so the program ends at once rather than
    // hanging
    EXPECT_DEATH({
        struct AllocatesWhenDying {
            ~AllocatesWhenDying() {
                sgcl::vector<char> buffer(size_t(256) << 20);   // past the limit, and past any free committed range
                buffer[0] = 1;
            }
        };
        off_frame([] {
            tracked_ptr<AllocatesWhenDying> p = make_tracked<AllocatesWhenDying>();
        });
        collector::clear_stack(SIZE_MAX);
        collector::set_memory_limit(collector::get_committed_memory());   // no chunk may be committed from here on
        for (int i = 0; i < 3; ++i) {
            collector::force_collect(true);
        }
    }, "sgcl: out of managed memory");

    collector::set_memory_limit(original);
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
}

// Plain memory the system refuses (a malloc or realloc of the library's
// own, an object of the system's) ends the program as managed memory
// does: one line on stderr naming what was refused, then std::terminate
TEST(Heap_Tests, RefusedPlainMemoryEnds) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // a forked child may not allocate managed memory (os.h)
    static_assert(noexcept(sgcl::detail::os::memory_refused("a block", 1)));
    EXPECT_DEATH(sgcl::detail::os::memory_refused("a block of the test", 4096),
                 "sgcl: out of memory: a block of the test of 4096 bytes was refused");
    EXPECT_DEATH(sgcl::detail::os::memory_refused("an object of the system"),
                 "sgcl: out of memory: an object of the system was refused");
}

// The free ranges are binned by size; ranges handed out never overlap and
// freed neighbours coalesce back into one range.
TEST(Heap_Tests, FreeRangesAreBinnedAndCoalesce) {
    auto& heap = sgcl::detail::Heap::instance();
    std::mt19937_64 rng(11);
    struct R {
        char* p;
        size_t pages;
    };
    std::vector<R> ranges;
    for (int i = 0; i < 200; ++i) {
        size_t pages = 1 + rng() % 70;
        auto p = (char*)heap.alloc_range(pages);
        ASSERT_NE(p, nullptr);
        for (auto& r : ranges) {   // no overlap with anything still held
            EXPECT_TRUE(p + pages * sgcl::config::page_size <= r.p || r.p + r.pages * sgcl::config::page_size <= p);
        }
        ranges.push_back({p, pages});
        if (i % 3 == 2) {   // churn: free a random one
            auto k = rng() % ranges.size();
            heap.free_range(ranges[k].p, ranges[k].pages);
            ranges.erase(ranges.begin() + k);
        }
    }
    auto held = heap.free_range_count();
    std::shuffle(ranges.begin(), ranges.end(), rng);
    for (auto& r : ranges) {
        heap.free_range(r.p, r.pages);
    }
    // everything freed coalesces: the ranges that were free before, plus at
    // most the spans the test carved from fresh chunks (they touch each
    // other, so they merge into one)
    EXPECT_LE(heap.free_range_count(), held);
    EXPECT_GE(held, 1u);
}

// A range of more pages than the whole heap is refused before anything is
// computed from its count: 2^32 pages and more put the request's bin past
// the 32 bits of the bins' mask (a shift by 32 or more, undefined; UBSan
// reports it). One page past the heap, 2^32 pages and SIZE_MAX / page_size
// pages each give null and leave the free ranges as they were; through a
// buffer's allocator the null ends the program as any refused range does.
TEST(Heap_Tests, ARangeLargerThanTheHeapIsRefused) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // a forked child may not allocate managed memory (os.h)
    auto& heap = sgcl::detail::Heap::instance();
    const size_t heap_pages = sgcl::detail::Heap::size() / sgcl::config::page_size;
    const size_t free_ranges = heap.free_range_count();
    for (size_t pages : {heap_pages + 1, size_t(1) << 32, SIZE_MAX / sgcl::config::page_size}) {
        EXPECT_EQ(heap.alloc_range(pages), nullptr) << pages;
        EXPECT_EQ(heap.free_range_count(), free_ranges) << pages;
    }
    // the heap still hands out a range after the refusals
    auto p = heap.alloc_range(3);
    ASSERT_NE(p, nullptr);
    heap.free_range(p, 3);

    auto past_the_heap = [] {
        auto data = sgcl::detail::Maker<uint64_t[]>::make_tracked_data((size_t(1) << 32) * sgcl::config::page_size / 8);
        (void)data;
    };
    auto largest_buffer = [] {
        auto data = sgcl::detail::Maker<uint64_t[]>::make_tracked_data(sgcl::detail::buffer_max_capacity(8));
        (void)data;
    };
    EXPECT_DEATH(past_the_heap(), "sgcl: out of managed memory");
    EXPECT_DEATH(largest_buffer(), "sgcl: out of managed memory");
}

// collector::get_statistics(): counters stored at the end of a cycle, read
// without stopping the collector.
TEST(Heap_Tests, StatisticsFollowTheCycles) {
    auto before = collector::get_statistics();
    {
        sgcl::tracked_ptr<int> p = sgcl::make_tracked<int>(1);
        sgcl::tracked_ptr<int> q = sgcl::make_tracked<int>(2);
        collector::force_collect(true);
        auto during = collector::get_statistics();
        EXPECT_GT(during.cycles, before.cycles);
        EXPECT_GE(during.cycles, during.full_cycles);
        EXPECT_GE(during.live_objects, 2u);
        EXPECT_GE(during.last_cycle_ms, 0.0);
        EXPECT_GE(during.helper_threads, during.last_helpers_used);
        EXPECT_GT(during.live_bytes, 0u);
        EXPECT_GE(during.committed_bytes, during.live_bytes);
    }
    collector::force_collect(true);
    auto after = collector::get_statistics();
    EXPECT_GT(after.cycles, before.cycles + 1);
    EXPECT_EQ(after.live_objects, collector::get_live_object_count());
}

#if !defined(_WIN32)
// The child of a fork reads the managed heap (a copy-on-write snapshot)
// and exits; a managed allocation that needs a page, or a collection,
// fails there with a message instead of hanging on a copied lock or
// waiting for the collector's thread, which the child does not have.
// gtest's death tests fork exactly so.
TEST(Heap_Tests, TheChildOfAForkReadsAndExitsOrFails) {
    struct Node { int value; tracked_ptr<Node> next; };
    struct Fresh { long a[64]; };
    tracked_ptr node = make_tracked<Node>(1, make_tracked<Node>(2));
    collector::force_collect(true);   // the collector's thread exists: the atfork handler is registered
    EXPECT_EXIT(::_exit(node->value == 1 && node->next->value == 2 ? 0 : 1), ::testing::ExitedWithCode(0), "");   // the snapshot read
    EXPECT_DEATH(collector::force_collect(true), "a collection requested in the child of a fork");
    EXPECT_DEATH((void)make_tracked<Fresh>(), "a managed allocation in the child of a fork");                     // the pages of a fresh type
}
#endif

// The Metadata of a type (metadata.h): what every page of the type shares,
// made once per type on its first use and never freed. Checked field by
// field for each kind the collector treats apart: a pool type with a
// pointer and a destructor, a plain one, one larger than a page, the
// weak cells, the blocks of cells, the holders of a to_shared, a
// conservative type, a size class of the strings and of the buffers, and
// the range of a buffer past a page.
namespace {
    struct MetaNode {
        long value;
        tracked_ptr<MetaNode> next;
    };

    struct MetaPlain {
        int a, b, c;
    };

    struct MetaLarge {
        char bytes[70000];
    };

    struct MetaFresh {
        long a, b, c, d, e;
    };

    struct MetaRaced {
        long a, b, c;
    };

    template<class T>
    void expect_kinds(const detail::Metadata& m, bool weak_cell, bool cell_block, bool root_holder, bool string) {
        EXPECT_FALSE(m.is_array) << typeid(T).name();
        EXPECT_EQ(m.is_weak_cell, weak_cell) << typeid(T).name();
        EXPECT_EQ(m.is_cell_block, cell_block) << typeid(T).name();
        EXPECT_EQ(m.is_root_holder, root_holder) << typeid(T).name();
        EXPECT_EQ(m.is_string, string) << typeid(T).name();
    }

    // The fields every type's Metadata takes from the type itself
    template<class T>
    void expect_type_metadata(size_t object_size, size_t object_count, bool pool, bool destroy) {
        using Info = detail::TypeInfo<T>;
        auto& m = Info::private_metadata();
        EXPECT_EQ(&m, &Info::private_metadata()) << "made once";
#if defined(SGCL_ASAN)
        // the slot holds a redzone past the object (page_info.h: SlotSize)
        EXPECT_EQ(m.user_size, object_size) << typeid(T).name();
        EXPECT_EQ(m.object_size, Info::SlotSize) << typeid(T).name();
        EXPECT_EQ(m.object_count, Info::ObjectCount) << typeid(T).name();
        (void)object_count;
#else
        EXPECT_EQ(m.object_size, object_size) << typeid(T).name();
        EXPECT_EQ(m.object_count, object_count) << typeid(T).name();
#endif
        EXPECT_EQ(m.pool_allocated, pool) << typeid(T).name();
        EXPECT_EQ(m.destroy != nullptr, destroy) << typeid(T).name();
        EXPECT_EQ(m.destroy, Info::get_destroy_function()) << typeid(T).name();
        EXPECT_EQ(m.free, Info::Allocator::free) << typeid(T).name();
        if (pool) {
            EXPECT_EQ(m.free, &detail::ObjectPoolAllocatorBase::free_pool_pages) << typeid(T).name();
        }
        EXPECT_EQ(m.type_info, typeid(T));
        EXPECT_EQ(&m.child_pointers, &Info::child_pointers()) << typeid(T).name();
        EXPECT_EQ(m.child_pointers.type, typeid(T));
        EXPECT_EQ(m.header_slab, &Info::header_slab()) << typeid(T).name();
        EXPECT_NE(m.header_slab, nullptr);
    }
}

TEST(Heap_Tests, TheMetadataOfEachKindOfType) {
    using namespace sgcl::detail;
    // a pool type with a pointer and a destructor
    expect_type_metadata<MetaNode>(16, 4096, true, true);
    expect_kinds<MetaNode>(TypeInfo<MetaNode>::private_metadata(), false, false, false, false);
    EXPECT_EQ(TypeInfo<MetaNode>::child_pointers().map.size(), 1u);
    EXPECT_FALSE(TypeInfo<MetaNode>::child_pointers().conservative);
    // its objects' pages name it
    auto node = make_tracked<MetaNode>();
    EXPECT_EQ(Page::page_of(node.get())->metadata, &TypeInfo<MetaNode>::private_metadata());

    // plain data: no destructor, no pointer map
    expect_type_metadata<MetaPlain>(12, 65536 / 12, true, false);
    expect_kinds<MetaPlain>(TypeInfo<MetaPlain>::private_metadata(), false, false, false, false);
    EXPECT_EQ(TypeInfo<MetaPlain>::child_pointers().map.size(), 0u);
    EXPECT_FALSE(TypeInfo<MetaPlain>::child_pointers().any.load());

    // larger than a page: a range of its own, one object
    expect_type_metadata<MetaLarge>(70000, 1, false, false);
    expect_kinds<MetaLarge>(TypeInfo<MetaLarge>::private_metadata(), false, false, false, false);
    EXPECT_EQ(TypeInfo<MetaLarge>::private_metadata().free, &ObjectAllocator<MetaLarge>::free);

    // the kinds the collector treats apart
    expect_type_metadata<WeakCell>(sizeof(WeakCell), 65536 / sizeof(WeakCell), true, std::is_trivially_destructible_v<WeakCell> == false);
    expect_kinds<WeakCell>(TypeInfo<WeakCell>::private_metadata(), true, false, false, false);
    EXPECT_EQ(TypeInfo<WeakCell>::child_pointers().map.size(), 0u);
    expect_type_metadata<CellBlock>(sizeof(CellBlock), std::max<size_t>(1, 65536 / sizeof(CellBlock)), true, std::is_trivially_destructible_v<CellBlock> == false);
    expect_kinds<CellBlock>(TypeInfo<CellBlock>::private_metadata(), false, true, true, false);
    EXPECT_TRUE(TypeInfo<CellBlock>::child_pointers().any.load());
    expect_type_metadata<SharedHolder>(8, 8192, true, true);
    expect_kinds<SharedHolder>(TypeInfo<SharedHolder>::private_metadata(), false, false, true, false);

    // conservative: the map full and kept so
    expect_type_metadata<FrameWord>(8, 8192, true, false);
    expect_kinds<FrameWord>(TypeInfo<FrameWord>::private_metadata(), false, false, false, false);
    EXPECT_TRUE(TypeInfo<FrameWord>::child_pointers().conservative);
    EXPECT_EQ(TypeInfo<FrameWord>::child_pointers().map.size(), 1u);
    EXPECT_EQ(TypeInfo<FrameWord>::child_pointers().word(0), 1u);

    // a size class of the strings: a pool described by data
    sgcl::string text("abcdefghijklmnopqrstuvwxyz");
    auto& sm = *Page::page_of(text.data())->metadata;
    EXPECT_TRUE(sm.is_string);
    EXPECT_FALSE(sm.is_array);
    EXPECT_FALSE(sm.is_weak_cell || sm.is_cell_block || sm.is_root_holder);
    EXPECT_TRUE(sm.pool_allocated);
    EXPECT_EQ(sm.destroy, nullptr);
#if !defined(SGCL_SHARED)
    EXPECT_EQ(sm.free, &ObjectPoolAllocatorBase::free_pool_pages);   // (a shared build: below)
#endif
    EXPECT_EQ(sm.object_count, 65536 / sm.object_size);
    EXPECT_EQ(sm.type_info, sm.child_pointers.type);
    EXPECT_EQ(sm.child_pointers.map.size(), 0u);
    EXPECT_NE(std::string(sm.type_info.name()).find("StringSlot"), std::string::npos);
#if defined(SGCL_ASAN)
    EXPECT_EQ(&sm, StringPools::metadata[(sm.user_size / 4) - 1].load());   // object_size is the slot, with its redzone (page_info.h: SlotSize)
#else
    EXPECT_EQ(&sm, StringPools::metadata[(sm.object_size / 4) - 1].load());
#endif

    // a size class of the buffers: 10 ints in the class of 48 bytes
#if defined(SGCL_ASAN)
    sgcl::vector<int> small(8);   // 32 bytes and the redzone of 16 the class is chosen with (maker.h)
#else
    sgcl::vector<int> small(10);
#endif
    auto& bm = *Page::page_of(small.data())->metadata;
    EXPECT_TRUE(bm.is_array);
    EXPECT_FALSE(bm.is_string || bm.is_weak_cell || bm.is_cell_block || bm.is_root_holder);
    EXPECT_TRUE(bm.pool_allocated);
    EXPECT_EQ(bm.object_size, 64u);
    EXPECT_EQ(bm.object_count, 1024u);
    EXPECT_EQ(bm.destroy, nullptr);
#if !defined(SGCL_SHARED)
    // the engine's inline function: in a shared build the library's copy
    // or the program's, as the image that made the record (DESIGN 580)
    EXPECT_EQ(bm.free, &ObjectPoolAllocatorBase::free_pool_pages);
#endif
    // the type by its name: the library's engine made the class's record,
    // and in a shared build the engine's own types (detail, hidden) have a
    // typeinfo of their own in the library's image and the program's
    // (DESIGN 580); the name is one
    EXPECT_STREQ(bm.type_info.name(), typeid(Array<48>).name());
    EXPECT_STREQ(bm.child_pointers.type.name(), typeid(Array<48>).name());
    EXPECT_EQ(bm.child_pointers.map.size(), 0u);
    EXPECT_FALSE(bm.child_pointers.conservative);

    // a buffer past a page: a range of its own
    sgcl::vector<int> large(100000);
    auto& rm = *Page::page_of(large.data())->metadata;
    EXPECT_TRUE(rm.is_array);
    EXPECT_FALSE(rm.pool_allocated);
    EXPECT_EQ(rm.object_count, 1u);
    EXPECT_EQ(rm.object_size, sizeof(Array<PageDataSize>));
    EXPECT_EQ(rm.destroy, nullptr);
    // (the range's page layout and Metadata are those of a page's worth,
    // array.h: PageInfo<Array<>>)
    EXPECT_STREQ(rm.type_info.name(), typeid(Array<PageDataSize>).name());
#if !defined(SGCL_SHARED)
    // the record and its function are the library's instantiations: in a
    // shared build the program's are other copies of them (Array is the
    // engine's own type, hidden), so only one image's addresses compare
    EXPECT_EQ(rm.free, &ObjectAllocator<Array<PageDataSize>>::free);
    EXPECT_EQ(&rm, &TypeInfo<Array<>>::private_metadata());
#endif

    // the buffers of an element type share its pointer map
    EXPECT_EQ(&TypeInfo<MetaNode>::array_metadata().child_pointers, &TypeInfo<MetaNode>::child_pointers());
    EXPECT_EQ(TypeInfo<MetaNode>::array_metadata().type_info, typeid(MetaNode[]));
    EXPECT_EQ(TypeInfo<MetaNode>::array_metadata().object_size, 16u);

    // the slab of a type's page headers hands out headers of its size
    // (a fresh slab: two headers in a row from its first block)
    auto& slab = TypeInfo<MetaFresh>::header_slab();
    auto h1 = (char*)slab.alloc();
    auto h2 = (char*)slab.alloc();
    EXPECT_EQ(size_t(h2 - h1), (TypeInfo<MetaFresh>::HeaderSize + config::cache_line_size - 1) & ~(config::cache_line_size - 1));
    slab.free(h2);
    slab.free(h1);
    EXPECT_EQ(TypeInfo<MetaFresh>::private_metadata().header_slab, &slab);

    // threads making the Metadata of a new type at once get one
    std::atomic<int> ready = {0};
    const Metadata* seen[4] = {};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t] {
            ready.fetch_add(1);
            while (ready.load() < 4) {
            }
            seen[t] = &TypeInfo<MetaRaced>::private_metadata();
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    for (auto m : seen) {
        EXPECT_EQ(m, seen[0]);
    }
#if defined(SGCL_ASAN)
    EXPECT_EQ(seen[0]->user_size, 24u);   // object_size is the slot, with its redzone (page_info.h: SlotSize)
#else
    EXPECT_EQ(seen[0]->object_size, 24u);
#endif
}

// What a slot holds before its constructor runs, where the collector may
// already read it (maker.h: _init). A page goes back to the heap as its last
// type left it (object_pool_allocator_base.h: _free); a type whose pointer
// map has an offset zeroes every page it takes from the heap (_next_page),
// a type of plain data takes it as it is. A slot on the type's own pages
// holds what the type's last object there left, its pointer words null.
using slot_probe::PageSet;
using slot_probe::Probed;
using slot_probe::Shape;
using slot_probe::probe_slots;

namespace {
    struct Garbage64 {
        uint64_t w[8];
    };

    struct Plain64 {
        uint64_t w[8];
    };

    struct Pointers64 {
        tracked_ptr<int> p[8];
    };

    struct Linked64 {
        tracked_ptr<int> a;
        uint64_t pad[6];
        tracked_ptr<int> b;
    };

    constexpr size_t PerPage64 = config::page_size / 64;

    // n objects of plain data filled with non-zero bytes and dropped; the
    // pages they took, entirely free, go back to the heap
    SGCL_NOINLINE PageSet fill_pages_with_garbage(size_t n) {
        PageSet pages;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<Garbage64> g = make_tracked<Garbage64>();
            for (auto& w : g->w) {
                w = 0xA5A5A5A5A5A5A5A5ull ^ i;
            }
            pages.add(g.get());
        }
        return pages;
    }
}

TEST(Heap_Tests, APageAPointerTypeTakesFromTheHeapIsZeroed) {
    auto pages = fill_pages_with_garbage(64 * PerPage64);
    settle_heap();
    auto r = probe_slots<Pointers64>(2 * 64 * PerPage64, pages);
    ASSERT_GT(r.reused, 0u) << "no page of the garbage came back";
    EXPECT_EQ(r.nonzero, 0u) << "of " << r.reused << " slots on pages the garbage left";
}

// The page of plain data is not written when it is taken: a type that cannot
// hold pointers gets the bytes the last type left (make_tracked.md)
TEST(Heap_Tests, APageAPlainTypeTakesFromTheHeapIsNotZeroed) {
    auto pages = fill_pages_with_garbage(64 * PerPage64);
    settle_heap();
    auto r = probe_slots<Plain64>(2 * 64 * PerPage64, pages);
    ASSERT_GT(r.reused, 0u) << "no page of the garbage came back";
    EXPECT_GT(r.nonzero, 0u) << "of " << r.reused << " slots on pages the garbage left";
}

// The slots a type takes again on its own pages (more than half freed, kept
// for the type's allocators, not zeroed): every way an object of a type that
// may hold tracked pointers dies leaves its pointer words null, but for a
// forward_list node the mutator erased, whose link keeps the address of the
// slot it lies in (the mark of an erased node, DESIGN 1511), so the
// collector, which may read a slot from its allocation on, never meets a
// pointer to another object there before the constructor runs. A test keeps
// some objects on every page, so that the pages stay the type's.
namespace {
    template<class T, class Make>
    SGCL_NOINLINE PageSet fill_and_keep_some(size_t n, Make&& make, sgcl::vector<tracked_ptr<T>>& kept) {
        PageSet pages;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<T> p = make();
            pages.add(p.get());
            if (i % 256 == 0) {
                kept.push_back(p);
            }
        }
        return pages;
    }
}

TEST(Heap_Tests, ASlotReusedAfterTheSweepDestroyedItsObjectHoldsNullPointers) {
    tracked_ptr<int> target = make_tracked<int>(1);
    sgcl::vector<tracked_ptr<Linked64>> kept;
    auto pages = fill_and_keep_some<Linked64>(4 * PerPage64, [&] {
        tracked_ptr<Linked64> p = make_tracked<Linked64>();
        p->a = target;
        p->b = target;
        for (auto& w : p->pad) {
            w = 0x5A5A5A5A5A5A5A5Aull;
        }
        return p;
    }, kept);
    settle_heap();
    Shape<Linked64> shape;
    auto r = probe_slots<Linked64>(4 * PerPage64, pages, shape.offsets({&shape->a, &shape->b}));
    ASSERT_GT(r.reused, 0u);
    EXPECT_EQ(r.nonzero, 0u) << "of " << r.reused << " reused slots";
}

TEST(Heap_Tests, ASlotReusedAfterAUniquePtrDestroyedItsObjectHoldsNullPointers) {
    tracked_ptr<int> target = make_tracked<int>(1);
    sgcl::vector<tracked_ptr<Linked64>> kept;
    PageSet pages;
    off_frame([&] {
        for (size_t i = 0; i < 4 * PerPage64; ++i) {
            unique_ptr<Linked64> u = make_tracked<Linked64>();
            u->a = target;
            u->b = target;
            pages.add(u.get());
            if (i % 256 == 0) {
                kept.push_back(std::move(u));
            }
        }
    });
    settle_heap();
    Shape<Linked64> shape;
    auto r = probe_slots<Linked64>(4 * PerPage64, pages, shape.offsets({&shape->a, &shape->b}));
    ASSERT_GT(r.reused, 0u);
    EXPECT_EQ(r.nonzero, 0u) << "of " << r.reused << " reused slots";
}

TEST(Heap_Tests, ASlotOfATrackedPtrObjectReusedHoldsNull) {
    tracked_ptr<int> target = make_tracked<int>(1);
    sgcl::vector<tracked_ptr<tracked_ptr<int>>> kept;
    const size_t n = 4 * (config::page_size / sizeof(tracked_ptr<int>));
    auto pages = fill_and_keep_some<tracked_ptr<int>>(n, [&] {
        return tracked_ptr<tracked_ptr<int>>(make_tracked<tracked_ptr<int>>(target));
    }, kept);
    settle_heap();
    auto r = probe_slots<tracked_ptr<int>>(n, pages);
    ASSERT_GT(r.reused, 0u);
    EXPECT_EQ(r.nonzero, 0u) << "of " << r.reused << " reused slots";
}

// The nodes of the containers: a node has no destructor, and the container
// destroys the element before it lets a node go, at an erase, a clear and
// its own destruction alike; the slot keeps the state it has and a later
// sweep frees it running nothing. A list nulls the node's links; a
// forward_list on the mutator links the node to itself (DESIGN 1511) and on
// a sweeping thread, its own destructor run by the sweep of the object that
// holds it, nulls the link.
namespace {
    struct SweptTarget {
        int v = 0;
    };

    using SweptForwardList = sgcl::forward_list<tracked_ptr<SweptTarget>>;

    struct SweptHolder {
        SweptForwardList list;
    };
}

namespace slot_probe {
    struct ListNodeTag {};
    auto exposed(ListNodeTag);
    template struct Expose<ListNodeTag, sgcl::list<tracked_ptr<int>>::Node>;

    struct ForwardListNodeTag {};
    auto exposed(ForwardListNodeTag);
    template struct Expose<ForwardListNodeTag, sgcl::forward_list<tracked_ptr<int>>::Node>;

    struct SweptForwardListNodeTag {};
    auto exposed(SweptForwardListNodeTag);
    template struct Expose<SweptForwardListNodeTag, SweptForwardList::Node>;

    struct DequeBlockTag {};
    auto exposed(DequeBlockTag);
    template struct Expose<DequeBlockTag, sgcl::deque<tracked_ptr<int>>::Block>;
}

namespace {
    using ListNode = decltype(exposed(slot_probe::ListNodeTag{}))::type;
    using ForwardListNode = decltype(exposed(slot_probe::ForwardListNodeTag{}))::type;
    using SweptForwardListNode = decltype(exposed(slot_probe::SweptForwardListNodeTag{}))::type;
    using DequeBlock = decltype(exposed(slot_probe::DequeBlockTag{}))::type;

    std::vector<size_t> list_node_words() {
        Shape<ListNode> shape;
        return shape.offsets({&shape->prev, &shape->next, &shape->slot.value});
    }

    std::vector<size_t> forward_list_node_words() {
        Shape<ForwardListNode> shape;
        return shape.offsets({&shape->next, &shape->slot.value});
    }

    // Two containers filled in turns, so that their nodes share pages:
    // `dying` is emptied by `kill` (or dropped whole), `kept`, a node
    // for every four of the other, keeps the pages its type's
    template<class Node, class C, class Kill>
    Probed probe_nodes(size_t n, std::vector<size_t> words, Kill&& kill, std::vector<size_t> self_words = {}) {
        tracked_ptr<int> target = make_tracked<int>(1);
        C kept;
        PageSet pages;
        off_frame([&] {
            C dying;
            for (size_t i = 0; i < n; ++i) {
                dying.push_front(target);
                pages.add(&dying.front());
                if (i % 4 == 0) {
                    kept.push_front(target);   // a quarter: the pages end more than half free
                }
            }
            kill(dying);
        });
        settle_heap();
        auto r = probe_slots<Node>(2 * n, pages, std::move(words), std::move(self_words));
        EXPECT_EQ(std::distance(kept.begin(), kept.end()), std::ptrdiff_t((n + 3) / 4));
        return r;
    }

    // The forward_lists inside managed objects let go of, so that the sweep
    // runs their destructors: a node type of its own (an element type no
    // other test uses), so that no node a mutator erased lies on its pages,
    // the kept list's included
    SGCL_NOINLINE Probed probe_swept_forward_list_nodes(size_t n) {
        tracked_ptr<SweptTarget> target = make_tracked<SweptTarget>();
        tracked_ptr<SweptHolder> kept = make_tracked<SweptHolder>();
        PageSet pages;
        off_frame([&] {
            tracked_ptr<SweptHolder> dying = make_tracked<SweptHolder>();
            for (size_t i = 0; i < n; ++i) {
                dying->list.push_front(target);
                pages.add(&dying->list.front());
                if (i % 4 == 0) {
                    kept->list.push_front(target);   // a quarter: the pages end more than half free
                }
            }
        });
        settle_heap();
        Shape<SweptForwardListNode> shape;
        auto r = probe_slots<SweptForwardListNode>(2 * n, pages, shape.offsets({&shape->next, &shape->slot.value}));
        EXPECT_EQ(std::distance(kept->list.begin(), kept->list.end()), std::ptrdiff_t((n + 3) / 4));
        return r;
    }
}

TEST(Heap_Tests, AListNodeReusedHoldsNullPointers) {
    using List = sgcl::list<tracked_ptr<int>>;
    const size_t n = 2 * (config::page_size / sizeof(ListNode));
    auto erased = probe_nodes<ListNode, List>(n, list_node_words(), [](List& l) {
        for (auto it = l.begin(); it != l.end();) {
            it = l.erase(it);
        }
    });
    auto popped = probe_nodes<ListNode, List>(n, list_node_words(), [](List& l) {
        while (!l.empty()) {
            l.pop_front();
            if (!l.empty()) {
                l.pop_back();
            }
        }
    });
    auto cleared = probe_nodes<ListNode, List>(n, list_node_words(), [](List& l) {
        l.clear();
    });
    auto dropped = probe_nodes<ListNode, List>(n, list_node_words(), [](List&) {
        // the list dies with its elements: the sweep destroys its nodes
    });
    for (auto [name, r] : {std::pair{"erase", erased}, {"pop", popped}, {"clear", cleared}, {"dropped", dropped}}) {
        EXPECT_GT(r.reused, 0u) << name;
        EXPECT_EQ(r.nonzero, 0u) << name << ": of " << r.reused << " reused slots";
    }
}

// A node the mutator lets go of (erase_after, pop_front, clear, the list
// dropped on the mutator) keeps in its link null or the address of the slot
// it lies in (the self-link of DESIGN 1511, which names only that slot) and
// in its element word null; one the sweep lets go of (the list inside a
// managed object let go of) keeps both null
TEST(Heap_Tests, AForwardListNodeReusedHoldsNullPointers) {
    using List = sgcl::forward_list<tracked_ptr<int>>;
    const size_t n = 2 * (config::page_size / sizeof(ForwardListNode));
    const auto words = forward_list_node_words();   // the link, the element
    const std::vector<size_t> link = {words[0]};
    auto erased = probe_nodes<ForwardListNode, List>(n, words, [](List& l) {
        while (std::next(l.begin()) != l.end()) {
            l.erase_after(l.begin());
        }
        l.pop_front();
    }, link);
    auto popped = probe_nodes<ForwardListNode, List>(n, words, [](List& l) {
        while (!l.empty()) {
            l.pop_front();
        }
    }, link);
    auto cleared = probe_nodes<ForwardListNode, List>(n, words, [](List& l) {
        l.clear();
    }, link);
    auto dropped = probe_nodes<ForwardListNode, List>(n, words, [](List&) {
    }, link);
    auto swept = probe_swept_forward_list_nodes(2 * (config::page_size / sizeof(SweptForwardListNode)));
    for (auto [name, r] : {std::pair{"erase_after", erased}, {"pop_front", popped}, {"clear", cleared}, {"dropped", dropped},
                           {"swept", swept}}) {
        EXPECT_GT(r.reused, 0u) << name;
        EXPECT_EQ(r.nonzero, 0u) << name << ": of " << r.reused << " reused slots (" << r.self << " self-links)";
    }
}

// A block of a deque emptied by pops and let go of, or dropped with the
// deque: its elements were destroyed by the pops or by the deque's
// destructor (a block has no destroy function), so the block's slot holds
// null element words when a block of the type takes it again. A block of
// the other deque after every second one: a third of each page kept, so
// that the pages end more than half free whatever the number of blocks a
// page holds (one in two leaves exactly half of an even number)
namespace {
    template<class Kill>
    Probed probe_deque_blocks(Kill&& kill) {
        using Deque = sgcl::deque<tracked_ptr<int>>;
        constexpr size_t PerBlock = sizeof(DequeBlock::elems) / sizeof(tracked_ptr<int>);
        const size_t blocks = 4 * (config::page_size / sizeof(DequeBlock));
        tracked_ptr<int> target = make_tracked<int>(1);
        Deque kept;
        PageSet pages;
        off_frame([&] {
            Deque dying;
            for (size_t i = 0; i < blocks * PerBlock; ++i) {
                dying.push_back(target);
                if (i % PerBlock == 0) {
                    pages.add(&dying.back());
                }
                if (i % (2 * PerBlock) == 0) {
                    for (size_t k = 0; k < PerBlock; ++k) {   // a block of the other deque
                        kept.push_back(target);
                    }
                }
            }
            kill(dying);
        });
        settle_heap();
        std::vector<size_t> words;
        for (size_t k = 0; k < PerBlock; ++k) {
            words.push_back(k * sizeof(tracked_ptr<int>));
        }
        auto r = probe_slots<DequeBlock>(2 * blocks, pages, words);
        EXPECT_EQ(kept.size(), (blocks + 1) / 2 * PerBlock);
        return r;
    }
}

TEST(Heap_Tests, ADequeBlockReusedHoldsNullPointers) {
    using Deque = sgcl::deque<tracked_ptr<int>>;
    auto popped = probe_deque_blocks([](Deque& d) {
        for (size_t i = 0; !d.empty(); ++i) {
            if (i % 2) {
                d.pop_back();
            } else {
                d.pop_front();
            }
        }
    });
    auto dropped = probe_deque_blocks([](Deque&) {
        // the deque dies with its elements: its destructor destroys them
    });
    for (auto [name, r] : {std::pair{"pop", popped}, {"dropped", dropped}}) {
        EXPECT_GT(r.reused, 0u) << name;
        EXPECT_EQ(r.nonzero, 0u) << name << ": of " << r.reused << " reused blocks";
    }
}

TEST(Heap_Tests, AnErasedTreeNodeReusedHoldsNullPointers) {
    using Map = sgcl::sorted_map<int, tracked_ptr<int>>;
    using Node = sgcl::detail::RbNode<Map::value_type>;
    tracked_ptr<int> target = make_tracked<int>(1);
    Map m;
    PageSet pages;
    const size_t n = 4 * (config::page_size / sizeof(Node));
    off_frame([&] {
        for (size_t i = 0; i < n; ++i) {
            auto it = m.emplace(int(i), target).first;
            pages.add(&*it);
        }
        for (size_t i = 0; i < n; ++i) {
            if (i % 256) {
                m.erase(int(i));
            }
        }
    });
    settle_heap();
    Shape<Node> shape;
    auto r = probe_slots<Node>(n, pages, shape.offsets({&shape->parent, &shape->left, &shape->right, &shape->slot.value.second}));
    ASSERT_GT(r.reused, 0u);
    EXPECT_EQ(r.nonzero, 0u) << "of " << r.reused << " reused slots";
    EXPECT_EQ(m.size(), (n + 255) / 256);
}

TEST(Heap_Tests, AnErasedHashNodeReusedHoldsNullPointers) {
    using Map = sgcl::map<int, tracked_ptr<int>>;
    using Node = sgcl::detail::HashNode<Map::value_type>;
    tracked_ptr<int> target = make_tracked<int>(1);
    Map m;
    PageSet pages;
    const size_t n = 4 * (config::page_size / sizeof(Node));
    off_frame([&] {
        for (size_t i = 0; i < n; ++i) {
            auto it = m.emplace(int(i), target).first;
            pages.add(&*it);
        }
        for (size_t i = 0; i < n; ++i) {
            if (i % 256) {
                m.erase(int(i));
            }
        }
    });
    settle_heap();
    Shape<Node> shape;
    auto r = probe_slots<Node>(n, pages, shape.offsets({&shape->next, &shape->slot.value.second}));
    ASSERT_GT(r.reused, 0u);
    EXPECT_EQ(r.nonzero, 0u) << "of " << r.reused << " reused slots";
}

// A vector abandons its buffer without the destructors of tracked elements
// (vector.h: _destroy_range), so a dead buffer keeps its pointer words; the
// slot is taken again by any buffer of its size class, and a buffer whose
// elements may hold pointers is zeroed when it is issued (maker.h: _zero).
TEST(Heap_Tests, ABufferOfPointersReusingADeadVectorsSlotIsZeroed) {
    tracked_ptr<int> target = make_tracked<int>(1);
    sgcl::vector<sgcl::vector<tracked_ptr<int>>> kept;
    PageSet pages;
    constexpr size_t Capacity = 6;   // the 48-byte class
    const size_t n = 4 * (config::page_size / (48 + sizeof(sgcl::detail::ArrayBase)));
    off_frame([&] {
        for (size_t i = 0; i < n; ++i) {
            sgcl::vector<tracked_ptr<int>> v(Capacity, target);
            pages.add(v.data());
            if (i % 256 == 0) {
                kept.push_back(v);
            }
        }
    });
    settle_heap();
    Probed plain;
    Probed pointers;
    {
        collector::stepper parked(true);
        parked.advance_to(collector::stepper::phase::start);
        // the dead buffers' words, seen through buffers of plain data of
        // the same class (not zeroed)
        for (size_t i = 0; i < n; ++i) {
            auto b = sgcl::detail::Maker<uint64_t[]>::make_tracked_data(Capacity);
            if (pages.has(b.get())) {
                ++plain.reused;
                for (size_t k = 0; k < Capacity; ++k) {
                    plain.nonzero += b.get()[k] == uintptr_t(target.get());
                }
            }
        }
        for (size_t i = 0; i < n; ++i) {
            auto b = sgcl::detail::Maker<tracked_ptr<int>[]>::make_tracked_data(Capacity);
            auto words = (const uintptr_t*)b.get();
            if (pages.has(words)) {
                ++pointers.reused;
                for (size_t k = 0; k < Capacity; ++k) {
                    pointers.nonzero += words[k] != 0;
                }
            }
        }
        parked.finish_cycle();
    }
    ASSERT_GT(pointers.reused, 0u);
    EXPECT_EQ(pointers.nonzero, 0u) << "of " << pointers.reused << " reused buffers";
    std::printf("[   info   ] dead vector buffers seen through plain buffers: %zu of %zu words still point at the target\n", plain.nonzero, plain.reused * Capacity);
}

#if !(defined(__has_feature) && (__has_feature(address_sanitizer) || __has_feature(thread_sanitizer)))
// The memory of many threads allocating plain data stays bounded: the pages
// the collector frees go back to the heap without a write on its thread, so
// it keeps up with the allocators (the zeroing of every freed page on the
// collector's thread let the heap grow without bound under 8 threads: 25.5
// GB in 1 s, 671c77066). What the engine guarantees, on any machine and any
// load (owner 2026-10-13): no leak and no growth without bound. The peak
// itself is not guaranteed: the allocating threads never wait for the
// collector (no assists, no pauses), so the garbage made while a cycle runs
// is the allocation rate times the cycle's time, which load lengthens
// (docs/garbage_collector/overview.md, Memory; 8 threads here make ~25 MB
// a millisecond: 72 MB on a quiet machine, 476 to 1260 MB with 16 to 36
// busy processes on 24 cores, 2026-10-13). So the test checks:
//   - over 3 s, the heap at the end of each cycle (the pages in use once its
//     sweep is done, MemoryCounters::live_after_cycle) does not keep rising:
//     the lowest of the last second is within twice the lowest of the
//     second before, plus 256 MB (growth without bound adds gigabytes a
//     second), and each second ends cycles;
//   - once the threads stop, a full collection brings the pages in use back
//     under 512 MB (nothing leaked);
// and prints the peak of committed memory as information only.
TEST(Heap_Tests, ManyThreadsAllocatingPlainDataStayBounded) {
    struct Small {
        int64_t w[2];
    };
    using clock = std::chrono::steady_clock;
    const size_t page = config::page_size;
    std::atomic<bool> stop = false;
    std::atomic<size_t> made = 0;
    std::vector<std::thread> threads;
    const auto s0 = collector::get_statistics();
    const auto t0 = clock::now();
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&] {
            tracked_ptr<Small> keep;
            size_t n = 0;
            while (!stop.load(std::memory_order_relaxed)) {
                for (int i = 0; i < 4096; ++i) {
                    keep = make_tracked<Small>();
                }
                n += 4096;
            }
            made += n;
        });
    }
    // the lowest heap at a cycle's end and the cycles, per second of the run
    constexpr int Seconds = 3;
    size_t lowest[Seconds];
    size_t cycles[Seconds] = {};
    std::fill(std::begin(lowest), std::end(lowest), SIZE_MAX);
    size_t peak = 0;
    size_t seen = s0.cycles;
    for (;;) {
        const auto at = clock::now() - t0;
        const int second = int(std::chrono::duration_cast<std::chrono::seconds>(at).count());
        if (second >= Seconds) {
            break;
        }
        const auto s = collector::get_statistics();
        peak = std::max(peak, s.committed_bytes);
        if (s.cycles != seen) {   // a cycle ended since the last look: the heap it left
            seen = s.cycles;
            ++cycles[second];
            lowest[second] = std::min(lowest[second], sgcl::detail::MemoryCounters::live_after_cycle() * page);
        }
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    stop = true;
    for (auto& t : threads) {
        t.join();
    }
    const auto s1 = collector::get_statistics();
    const double wall = std::chrono::duration<double>(clock::now() - t0).count();
    collector::force_collect(true);
    const size_t after = collector::get_statistics().live_bytes;
    std::printf("[   info   ] peak committed %zu MB; lowest heap at a cycle's end per second %zu, %zu, %zu MB (%zu, %zu, %zu cycles seen); "
                "%.0f M objects/s, collector %.2f cores, %zu cycles; after a full collection %zu MB in use\n",
                peak >> 20, lowest[0] >> 20, lowest[1] >> 20, lowest[2] >> 20, cycles[0], cycles[1], cycles[2], double(made.load()) / 1e6 / wall,
                (s1.cpu_seconds - s0.cpu_seconds) / wall, size_t(s1.cycles - s0.cycles), after >> 20);
    for (int i = 0; i < Seconds; ++i) {
        EXPECT_GT(cycles[i], 0u) << "no cycle ended in second " << i;
    }
    EXPECT_LE(lowest[2], 2 * lowest[1] + (size_t(256) << 20))
        << "the heap at the cycles' ends kept rising: " << (lowest[1] >> 20) << " MB, then " << (lowest[2] >> 20) << " MB";
    EXPECT_LT(after, size_t(512) << 20) << "after the threads stopped and a full collection";
}
#endif
