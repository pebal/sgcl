//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's lock of a short hold (sgcl/core/detail/park_lock.h) and the
// concurrent module's structures under it, with more threads than cores
// (RULES 7 "Concurrent algorithms", DESIGN 1122, 1123): the lock is held, now
// and then, by a thread the system took off its processor. A waiter that
// only pauses burns whole quanta then; this lock's waiters spin a bounded
// while and park. The defect's signal is the waiters' processor time while
// the holder is away, measured on a lock held on purpose; the structures'
// scenarios are of correctness (every operation done, the invariants kept),
// their CPU per operation printed with SGCL_LINEARITY_VERBOSE and compared
// with the old code by the package's A/B (bench_concurrent cacheweighted,
// pqueue), not asserted: with locks held for a few instructions the ratio
// of many threads to one is the line's contention and moves with the load
// of the machine (the weighted cache: 97 to 173 for the old form and the
// new at load 30, 16 to 35 at load 100)
#include <sgcl/concurrent/cache.h>
#include <sgcl/concurrent/map.h>
#include <sgcl/concurrent/priority_queue.h>
#include <sgcl/concurrent/set.h>
#include <sgcl/concurrent/sorted_map.h>
#include <sgcl/concurrent/sorted_set.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/detail/park_lock.h>
#include <tests/types.h>
#include <tests/common/linearity.h>   // process_cpu_seconds, report

#include <algorithm>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

namespace {
    // Twice the cores: the many side of every scenario
    unsigned many_threads() {
        return 2 * std::max(1u, std::thread::hardware_concurrency());
    }

    using Weighted = sgcl::concurrent::cache<long, long>;

    // k threads, `puts` / k puts each of one key of a weighted cache: every
    // put a replacement of the value and its weight under the entry's lock
    void weighted_puts(Weighted& c, unsigned k, long puts) {
        std::vector<std::thread> ts;
        for (unsigned t = 0; t < k; ++t) {
            ts.emplace_back([&c, k, puts] {
                for (long i = 0; i < puts / long(k); ++i) {
                    c.put(0, i);
                }
            });
        }
        for (auto& t : ts) {
            t.join();
        }
    }

    // k threads, `rounds` / k push and pop pairs each on one priority queue
    long queue_pairs(sgcl::concurrent::priority_queue<long>& q, unsigned k, long rounds) {
        std::atomic<long> popped = {0};
        std::vector<std::thread> ts;
        for (unsigned t = 0; t < k; ++t) {
            ts.emplace_back([&q, &popped, k, rounds] {
                long mine = 0;
                for (long i = 0; i < rounds / long(k); ++i) {
                    q.push(i);
                    mine += q.try_pop().has_value();
                }
                popped.fetch_add(mine);
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        return popped.load();
    }
}

// A lock held for half a second, twice as many threads as cores taking it:
// each spins its bounded while (64 rounds of the backoff, about 2 ms of a
// core at config::backoff_max's default) and parks, so the waiters' CPU
// time while the holder is away is about 2 ms each, whatever the hold. A
// waiter that only paused, as the weighted cache's entry and singleflight's
// shard did, spent the whole hold on a core: the old code's run of this
// test (the lock's body replaced by that exchange loop, DESIGN 1123) took
// 9.08 and 9.48 s of CPU for 48 waiters, this lock 0.107 and 0.108 s (load
// 27 to 30). The bound, 10 ms a waiter, is five times the spin and 19 times
// below the exchange loop's figure; the threads' start and their park are
// in it
TEST(ManyThreads_Test, WaitersOfALockHeldByAnAbsentHolderStopTakingProcessorTime) {
    const unsigned k = many_threads();
    const double bound = 0.010 * k * double(sanitizer::slowdown);
    sgcl::detail::ParkLock lock;
    lock.lock();
    std::atomic<unsigned> started = {0};
    std::atomic<unsigned> got = {0};
    const double c0 = linearity::process_cpu_seconds();
    std::vector<std::thread> ts;
    for (unsigned t = 0; t < k; ++t) {
        ts.emplace_back([&lock, &started, &got] {
            started.fetch_add(1);
            lock.lock();
            got.fetch_add(1);
            lock.unlock();
        });
    }
    while (started.load() < k) {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));   // the holder away: the scenario's length, not a wait for a condition
    const double c1 = linearity::process_cpu_seconds();
    EXPECT_EQ(got.load(), 0u);
    lock.unlock();
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(got.load(), k);
    linearity::report(std::to_string(k) + " waiters, 0.5 s held: " + std::to_string(c1 - c0) + " s of CPU, bound " + std::to_string(bound));
    EXPECT_LE(c1 - c0, bound);
}

// Twice as many threads as cores putting one key of a weighted cache: every
// put a replacement of the value and its weight under the entry's lock.
// The cache keeps one entry, its weight counted once
TEST(ManyThreads_Test, ManyThreadsPuttingOneWeightedKeyKeepOneEntryOfItsWeight) {
    const unsigned k = many_threads();
    const long puts = long(k) * 20000 / long(sanitizer::work_factor);
    Weighted c(1000, Weighted::options{.weight = [](const long&, const long& v) { return size_t(1 + (v & 3)); }});
    weighted_puts(c, k, long(k) * 100);   // the threads' first calls, the entry made
    const double c0 = linearity::process_cpu_seconds();
    weighted_puts(c, 1, puts);
    const double c1 = linearity::process_cpu_seconds();
    weighted_puts(c, k, puts);
    const double c2 = linearity::process_cpu_seconds();
    linearity::report("one thread " + std::to_string(c1 - c0) + " s of CPU, " + std::to_string(k) + " threads " + std::to_string(c2 - c1) +
                      " s: ratio " + std::to_string((c2 - c1) / std::max(c1 - c0, 1e-3)));
    EXPECT_EQ(c.size(), 1u);
    EXPECT_GE(c.weight(), 1u);   // the one entry's weight, 1 to 4, the total counted once
    EXPECT_LE(c.weight(), 4u);
    EXPECT_TRUE(c.get(0).has_value());
}

// The same lock under the priority queue's heap: every pair a push and a
// pop, every element pushed popped once
TEST(ManyThreads_Test, ManyThreadsOnOnePriorityQueuePopEveryElementPushed) {
    const unsigned k = many_threads();
    const long rounds = long(k) * 20000 / long(sanitizer::work_factor);
    sgcl::concurrent::priority_queue<long> q;
    queue_pairs(q, k, long(k) * 100);
    const double c0 = linearity::process_cpu_seconds();
    EXPECT_EQ(queue_pairs(q, 1, rounds), rounds);
    const double c1 = linearity::process_cpu_seconds();
    EXPECT_EQ(queue_pairs(q, k, rounds), rounds - rounds % long(k));
    const double c2 = linearity::process_cpu_seconds();
    linearity::report("one thread " + std::to_string(c1 - c0) + " s of CPU, " + std::to_string(k) + " threads " + std::to_string(c2 - c1) +
                      " s: ratio " + std::to_string((c2 - c1) / std::max(c1 - c0, 1e-3)));
    EXPECT_TRUE(q.empty());
    EXPECT_EQ(q.size(), 0u);
}

namespace {
    // The keys 0, 3, 6, ... of n elements, shuffled, each value 7 k + 1
    std::vector<std::pair<int, int>> shuffled_pairs(int n, unsigned seed) {
        std::vector<std::pair<int, int>> in;
        for (int i = 0; i < n; ++i) {
            in.emplace_back(3 * i, 21 * i + 1);
        }
        for (int i = n - 1; i > 0; --i) {   // Fisher-Yates over a xorshift of the thread's own
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            std::swap(in[size_t(i)], in[seed % unsigned(i + 1)]);
        }
        return in;
    }

    // The elements a map or set built from a range holds, walked: each key
    // of the input once, with its value; a node the collector took while
    // the build linked it reads as another key, a lost one or a slot of
    // another object (counted, never asserted per element)
    template<class M>
    long walk_misses(const M& m, int n) {
        long misses = 0;
        long seen = 0;
        for (auto& e : m) {
            int k;
            if constexpr (requires { e.first; }) {
                k = e.first;
                misses += e.second != 7 * k + 1;
            } else {
                k = e;
            }
            misses += k < 0 || k >= 3 * n || k % 3 != 0;
            ++seen;
        }
        return misses + (seen > n ? seen - n : n - seen);
    }
}

// A build from a range links each new node by relaxed stores, its other
// holders (the local, the last node of a level the walk keeps) going at the
// next node: without a fence after a node's stores, the links may reach the
// collector after them, and a collection between finds the node in neither
// (DESIGN 1377). Twice as many threads as cores build the four structures
// from ranges, over and over, while a thread runs one collection after
// another; every build is walked against its input. The window is a store
// buffer's, a few instructions long: the test guards the build's result
// under collections, and the fence itself is checked in the built code
TEST(ManyThreads_Test, ManyThreadsBuildFromRangesBesideCollectionsKeepEveryNode) {
    const unsigned k = many_threads();
    const int n = 4096;
    const int rounds = std::max(1, 24 / int(sanitizer::work_factor));
    std::atomic<bool> done = {false};
    std::atomic<long> collections = {0};
    std::thread collecting([&] {
        while (!done.load(std::memory_order_acquire)) {
            sgcl::collector::force_collect(true);
            collections.fetch_add(1, std::memory_order_relaxed);
        }
    });
    std::atomic<long> misses = {0};
    std::atomic<long> builds = {0};
    std::vector<std::thread> ts;
    for (unsigned t = 0; t < k; ++t) {
        ts.emplace_back([&, t] {
            const auto in = shuffled_pairs(n, 0x9E3779B9u * (t + 1));
            std::vector<int> keys;
            for (auto& [key, value] : in) {
                keys.push_back(key);
            }
            long mine = 0;
            for (int r = 0; r < rounds; ++r) {
                {
                    sgcl::concurrent::sorted_map<int, int> m(in.begin(), in.end());
                    mine += walk_misses(m, n);
                }
                {
                    sgcl::concurrent::sorted_set<int> s(keys.begin(), keys.end());
                    mine += walk_misses(s, n);
                }
                {
                    sgcl::concurrent::map<int, int> m(in.begin(), in.end());
                    mine += walk_misses(m, n);
                }
                {
                    sgcl::concurrent::set<int> s(keys.begin(), keys.end());
                    mine += walk_misses(s, n);
                }
                builds.fetch_add(4, std::memory_order_relaxed);
            }
            misses.fetch_add(mine);
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    done.store(true, std::memory_order_release);
    collecting.join();
    EXPECT_EQ(builds.load(), 4L * rounds * long(k));
    EXPECT_GT(collections.load(), 0);
    EXPECT_EQ(misses.load(), 0);
}
