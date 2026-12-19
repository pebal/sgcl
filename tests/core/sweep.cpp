//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <src/core/detail/collector_debug.h>   // sweep_first: the sweep's order in Debug builds, the library's own header

#include <atomic>

// Enough garbage for the sweep to run on the helper threads
// (config::sweep_page_threshold pages): every object is destroyed exactly once,
// a destructor sees its pointer to a peer dying in the same sweep as null and
// its pointer to a survivor intact, whichever thread sweeps which page.
namespace {
    struct Survivor {
        int v = 7;
    };

    // The destructor reads its tracked_ptr members through if_alive() only:
    // the peer dies in the same sweep, on any thread, so it reads as null;
    // the survivor is live and readable.
    struct Peer {
        tracked_ptr<Peer> peer;
        tracked_ptr<Survivor> survivor;
        char pad[40];
        inline static sgcl::atomic<long> destroyed = {0};
        inline static sgcl::atomic<long> peer_not_null = {0};
        inline static sgcl::atomic<long> survivor_bad = {0};
        ~Peer() {
            destroyed.fetch_add(1, std::memory_order_relaxed);
            if (peer.if_alive()) {
                peer_not_null.fetch_add(1, std::memory_order_relaxed);
            }
            auto s = survivor.if_alive();
            if (!s || s->v != 7) {
                survivor_bad.fetch_add(1, std::memory_order_relaxed);
            }
        }
    };
}

TEST(Sweep_Tests, ParallelSweepDestroysEachObjectOnce) {
    constexpr long Count = 2'000'000;   // 64-byte objects: ~2000 pages
    Peer::destroyed = Peer::peer_not_null = Peer::survivor_bad = 0;
    tracked_ptr<Survivor> survivor = make_tracked<Survivor>();
    off_frame([&] {
        sgcl::vector<tracked_ptr<Peer>> all;
        all.reserve(Count);
        for (long i = 0; i < Count; ++i) {
            all.push_back(make_tracked<Peer>());
            all.back()->survivor = survivor;
        }
        for (long i = 0; i < Count; ++i) {
            all[i]->peer = all[(i * 7919 + 13) % Count];   // peers across pages
        }
    });
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    EXPECT_EQ(Peer::destroyed.load(), Count);
    EXPECT_EQ(Peer::peer_not_null.load(), 0);
    EXPECT_EQ(Peer::survivor_bad.load(), 0);
    EXPECT_EQ(survivor->v, 7);
}

// The same with a destructor that allocates and copies pointers on the
// sweeping thread: helper threads register themselves and the allocations
// they make are ordinary managed objects. The pointer goes into a holder
// that outlives the sweep (RULES 3.8: never into an object that dies in
// it; the diagnostic builds' check, tracked_ptr.h debug_check_copy, refuses
// a store into the dying object itself, which the test did before: the
// probe of 2026-10-25, DESIGN 752), read through if_alive() as every
// tracked_ptr member of a destructor the sweep runs, and written by the
// destructors in parallel: an atomic word.
namespace {
    struct Kept {
        sgcl::atomic<tracked_ptr<Survivor>> last;
    };

    struct Allocating {
        tracked_ptr<Kept> kept;
        inline static sgcl::atomic<long> destroyed = {0};
        ~Allocating() {
            tracked_ptr<Survivor> local = make_tracked<Survivor>();
            if (auto k = kept.if_alive()) {
                k->last.store(local);
            }
            destroyed.fetch_add(local->v == 7, std::memory_order_relaxed);
        }
    };
}

TEST(Sweep_Tests, DestructorsMayAllocateOnHelperThreads) {
    constexpr long Count = 1'000'000;
    Allocating::destroyed = 0;
    tracked_ptr<Kept> kept = make_tracked<Kept>();
    off_frame([&] {
        sgcl::vector<tracked_ptr<Allocating>> all(Count);
        for (auto& a : all) {
            a = make_tracked<Allocating>();
            a->kept = kept;
        }
    });
    for (int i = 0; i < 4; ++i) {
        collector::force_collect(true);
    }
    EXPECT_EQ(Allocating::destroyed.load(), Count);
    tracked_ptr<Survivor> last = kept->last.load();   // the last one stored, alive through the holder
    ASSERT_TRUE(last);
    EXPECT_EQ(last->v, 7);
}

// The count of the sweeps running destructors (DESIGN 599): every
// destructor the sweep runs, on the collector's thread or a helper, finds
// it raised on its thread, and the library's dying check true for a peer
// that dies in the same sweep, false for a survivor. Enough garbage for
// the helpers (config::sweep_page_threshold pages), peers across pages
namespace {
    struct Checks {
        tracked_ptr<Checks> peer;
        tracked_ptr<Survivor> survivor;
        char pad[40];
        inline static std::atomic<long> destroyed = {0};
        inline static std::atomic<long> count_low = {0};
        inline static std::atomic<long> peer_not_dying = {0};
        inline static std::atomic<long> survivor_dying = {0};
        ~Checks() {
            destroyed.fetch_add(1, std::memory_order_relaxed);
            if (sgcl::detail::sweeps_destroying.load(std::memory_order_relaxed) == 0) {
                count_low.fetch_add(1, std::memory_order_relaxed);
            }
            if (!sgcl::detail::dies_in_sweep(peer.get())) {
                peer_not_dying.fetch_add(1, std::memory_order_relaxed);
            }
            if (sgcl::detail::dies_in_sweep(survivor.get())) {
                survivor_dying.fetch_add(1, std::memory_order_relaxed);
            }
        }
    };
}

TEST(Sweep_Tests, EveryDestructorOfASweepRunsWithTheCountRaised) {
    constexpr long Count = 500'000;   // 64-byte objects: ~500 pages
    Checks::destroyed = Checks::count_low = Checks::peer_not_dying = Checks::survivor_dying = 0;
    tracked_ptr<Survivor> survivor = make_tracked<Survivor>();
    off_frame([&] {
        sgcl::vector<tracked_ptr<Checks>> all;
        all.reserve(Count);
        for (long i = 0; i < Count; ++i) {
            all.push_back(make_tracked<Checks>());
            all.back()->survivor = survivor;
        }
        for (long i = 0; i < Count; ++i) {
            all[i]->peer = all[(i * 7919 + 13) % Count];
        }
    });
    for (int i = 0; i < 30 && Checks::destroyed.load() < Count; ++i) {
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
    }
    EXPECT_EQ(Checks::destroyed.load(), Count);
    EXPECT_EQ(Checks::count_low.load(), 0) << "a destructor ran with the count of the sweeps at 0";
    EXPECT_EQ(Checks::peer_not_dying.load(), 0) << "a peer dying in the same sweep was taken for live";
    EXPECT_EQ(Checks::survivor_dying.load(), 0) << "a survivor was taken for dying";
    EXPECT_EQ(survivor->v, 7);
}

// The sweep's order chosen (DESIGN 599; Debug builds only, where
// collector_debug.h has sweep_first): the object named is destroyed before
// every peer that dies in the same sweep, whatever page or thread the
// sweep gives them, and the request is taken once. The one named is one of
// the last made, on a page the sweep would come to late
namespace {
    struct Ordered {
        tracked_ptr<Ordered> next;
        long id = 0;
        char pad[40];
        inline static std::atomic<long> order = {0};
        inline static std::atomic<long> named = {-1};
        inline static std::atomic<long> named_at = {-1};
        ~Ordered() {
            auto n = order.fetch_add(1, std::memory_order_relaxed);
            if (id == named.load(std::memory_order_relaxed)) {
                named_at.store(n, std::memory_order_relaxed);
            }
        }
    };
}

TEST(Sweep_Tests, TheObjectNamedFirstIsDestroyedBeforeItsPeers) {
#if defined(NDEBUG)
    GTEST_SKIP() << "the sweep's order is chosen in Debug builds only (collector_debug.h: sweep_first)";
#else
    constexpr long Count = 200'000;
    for (long round = 0; round < 3; ++round) {
        for (int i = 0; i < 3; ++i) {
            collector::clear_stack(SIZE_MAX);
            collector::force_collect(true);
        }
        Ordered::order = 0;
        Ordered::named_at = -1;
        Ordered::named = Count - 1 - round * 1000;
        off_frame([&] {
            sgcl::vector<tracked_ptr<Ordered>> all;
            all.reserve(Count);
            for (long i = 0; i < Count; ++i) {
                all.push_back(make_tracked<Ordered>());
                all.back()->id = i;
            }
            for (long i = 0; i < Count; ++i) {
                all[i]->next = all[(i + 1) % Count];   // one ring: all of it dies in one sweep
            }
            sgcl::detail::sweep_first(all[Ordered::named.load()].get());
        });
        for (int i = 0; i < 30 && Ordered::order.load() < Count; ++i) {
            collector::clear_stack(SIZE_MAX);
            collector::force_collect(true);
        }
        ASSERT_EQ(Ordered::order.load(), Count) << "round " << round;
        EXPECT_TRUE(sgcl::detail::swept_first()) << "round " << round;
        EXPECT_EQ(Ordered::named_at.load(), 0) << "round " << round << ": the named object was not destroyed first";
    }
    sgcl::detail::sweep_first(nullptr);
#endif
}
