//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A map cleared on the mutator while full cycles run (study engine-sp-probe,
// c1-office-enc F6, 2026-10-19). clear() reads each node's successor out
// of the node (the barrier stores the successor's state), then destroys
// the node's element. The old slot also wrote the node's state Destroyed
// over the state the barrier had stored: a pass over the states that read
// the successor's page before that store and the node's page after the
// Destroyed one found nothing new and ended the marking, the successor was
// swept under the mutator and its element destroyed twice (Debug: the
// sweep's assertion that no unmarked object has the current state).
// Measured on the old code (Release, M-series, 10 rounds): about 300 to
// 500 elements destroyed twice a run (283, 455, 537). Now no container
// writes a state (core/detail/slot.h): the state the barrier stored stays
// until the cycle ends. The element's destructor is slowed so that the
// clear spans several cycles, as a string's does in Debug.
#include <tests/types.h>

#include <atomic>
#include <thread>

namespace {
    struct Canary {
        static constexpr uint64_t Live = 0x5ca1ab1e0ddba11u;
        static constexpr uint64_t Dead = 0xdeadbeefdeadbeefu;
        uint64_t word = Live;
        Canary() = default;
        Canary(const Canary&) = default;
        ~Canary() {
            for (volatile int k = 0; k < 200; ++k) {   // a destructor that takes time, as a string's in Debug: the clear spans cycles
            }
            if (word != Live) {
                twice.fetch_add(1, std::memory_order_relaxed);
            }
            word = Dead;
        }
        inline static std::atomic<int> twice = 0;
    };
}

TEST(ClearUnderCycles, NoElementDestroyedTwice) {
    Canary::twice = 0;
    for (int round = 0; round < 10; ++round) {
        map<int, Canary> m;
        for (int i = 0; i < 100000; ++i) {
            m.emplace(i, Canary());
        }
        collector::force_collect(true);   // the nodes old
        std::atomic<bool> stop = false;
        std::thread cycles([&] {
            while (!stop.load(std::memory_order_relaxed)) {
                collector::force_collect(true);
            }
        });
        m = map<int, Canary>();   // clear() on this thread, under the cycles
        stop = true;
        cycles.join();
    }
    collector::force_collect(true);
    EXPECT_EQ(Canary::twice.load(), 0);
}
