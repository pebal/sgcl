//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A thread blocked in the library is read by the collector from the stack
// pointer it published before the block to the top (DESIGN 598, park.h):
// a word an earlier deep call left far below is dead and keeps nothing. A
// worker asleep, a thread of the blocking pool idle, a plain thread in
// task::wait: each makes a deep call that leaves the only pointer to an
// object 64 KB below, returns, blocks; the object goes at the next
// collections (on the old code every touched page of the stack was read,
// and the word kept it until the thread ran that deep again). The control:
// an object held by a live local of the blocked frame stays. A thread woken
// over and over while another collects: what it holds, above the published
// pointer and in the frames it makes below it after the wake, is never
// freed. Each test waits for the collector by collections and for the
// threads by counters, never by time (the time only ends a hung run).
#include <tests/types.h>
#include <sgcl/async/async.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

using namespace sgcl::async;
using namespace std::chrono_literals;

namespace {
    struct Deep {
        explicit Deep(int v) noexcept
        : value(v) {
        }
        ~Deep() {
            gone[value].store(true);
        }
        int value;   // the test's own number: a Deep left by another test is not this one
        inline static std::atomic<bool> gone[8] = {};
    };

    // The deepest of 64 frames of 1 KB each makes the object and keeps its
    // address in a word of its own frame; the tracked_ptr goes, the word
    // stays, 64 KB below the caller, and nothing above holds the address
    // (it is made down there, never handed up)
    SGCL_NOINLINE void leave_deep(int level, int tag) {
        volatile unsigned char room[1024];
        room[0] = (unsigned char)level;
        if (level > 0) {
            leave_deep(level - 1, tag);
        } else {
            tracked_ptr<Deep> p = make_tracked<Deep>(tag);
            volatile uintptr_t word = reinterpret_cast<uintptr_t>(p.get());
            (void)word;
        }
        (void)room[0];
    }

    // Full collections until pred holds, each waited for (the sweep and
    // its destructors done by its return); 30 s only ends a hung run
    template<class P>
    bool collect_until(P pred) {
        const auto net = std::chrono::steady_clock::now() + 30s;
        while (!pred() && std::chrono::steady_clock::now() < net) {
            collector::clear_stack();
            collector::force_collect(true);
        }
        return pred();
    }

    void wait_for(const std::atomic<int>& counter, int n) {
        const auto net = std::chrono::steady_clock::now() + 30s;
        while (counter.load() < n && std::chrono::steady_clock::now() < net) {
            std::this_thread::sleep_for(1ms);
        }
        ASSERT_GE(counter.load(), n) << "the thread never got there";
    }

    task<int> first(channel<int> ch) {
        auto v = co_await ch.receive();
        co_return v ? *v : -1;
    }
}

// A plain thread: the deep call, then task::wait on a task that ends only
// when the test sends; while it waits the object goes
TEST(ParkedStack_Tests, AThreadInTaskWaitKeepsNothingFromBelowItsBlock) {
    Deep::gone[1] = false;
    channel<int> ch;
    auto t = spawn(first(ch));
    std::atomic<int> reached = 0;
    std::atomic<int> got = 0;
    std::thread th([&] {
        leave_deep(64, 1);
        ++reached;
        got = t.wait();
    });
    wait_for(reached, 1);
    EXPECT_TRUE(collect_until([] { return Deep::gone[1].load(); })) << "the word below the block kept the object";
    (void)ch.send(7).wait();
    th.join();
    EXPECT_EQ(got.load(), 7);
}

// A worker: the deep call in a task, the task ends, the worker goes idle
TEST(ParkedStack_Tests, AnIdleWorkerKeepsNothingFromBelowItsSleep) {
    Deep::gone[2] = false;
    spawn([]() -> task<> {
        leave_deep(64, 2);
        co_return;
    }).wait();
    EXPECT_TRUE(collect_until([] { return Deep::gone[2].load(); })) << "the word below the worker's sleep kept the object";
}

// A thread of the blocking pool: the deep call in its job, then its idle
// wait. The test waits until every thread of the pool is idle, read under
// the pool's lock (a thread counts itself idle under it and lets it go
// only inside its parked wait, so idle == threads means each one has
// published its stack pointer), then collects. The pool's idle time is
// raised to a minute for the test: a thread idle for the default 10 s
// ends, and its stack with it, which frees the object on the old code too
TEST(ParkedStack_Tests, AnIdleBlockingThreadKeepsNothingFromBelowItsWait) {
    Deep::gone[3] = false;
    const auto idle_time = blocking_pool::idle_time();
    blocking_pool::set_idle_time(std::chrono::minutes(1));
    auto r = spawn([]() -> task<int> {
        co_return co_await spawn_blocking([] {
            leave_deep(64, 3);
            return 1;
        });
    }).wait();
    EXPECT_EQ(r, 1);
    const auto net = std::chrono::steady_clock::now() + 30s;
    for (;;) {
        auto st = blocking_pool::get_statistics();
        if ((st.threads > 0 && st.idle == st.threads) || std::chrono::steady_clock::now() > net) {
            break;
        }
        std::this_thread::sleep_for(1ms);
    }
    EXPECT_TRUE(collect_until([] { return Deep::gone[3].load(); })) << "the word below the pool thread's wait kept the object";
    blocking_pool::set_idle_time(idle_time);
}

// The control: held by a live local of the blocked thread's frame, above
// the published pointer, the object stays through the collections and is
// whole when the thread wakes
TEST(ParkedStack_Tests, ALiveLocalOfTheBlockedFrameStays) {
    Deep::gone[4] = false;
    channel<int> ch;
    auto t = spawn(first(ch));
    std::atomic<int> reached = 0;
    std::atomic<int> seen = 0;
    std::thread th([&] {
        tracked_ptr<Deep> kept = make_tracked<Deep>(4);
        ++reached;
        (void)t.wait();
        seen = kept->value;
    });
    wait_for(reached, 1);
    for (int i = 0; i < 4; ++i) {
        collector::clear_stack();
        collector::force_collect(true);
    }
    EXPECT_FALSE(Deep::gone[4].load());
    (void)ch.send(1).wait();
    th.join();
    EXPECT_EQ(seen.load(), 4);
    // gone with its thread, before the test ends (a later run's control
    // must not see this one's object die)
    EXPECT_TRUE(collect_until([] { return Deep::gone[4].load(); }));
}

namespace {
    // A sentinel per round: its destructor marks its number dead. The marks
    // are static: a sentinel's destructor runs when a later collection
    // finds it, which may be after the test has returned (a mark in the
    // test's own vector was written through a dangling pointer then, into
    // whatever the memory had become: the reactor's table, 2026-10-16)
    // A mark is the run's number, so that a sentinel of an earlier run
    // (--gtest_repeat) found late marks nothing of this one
    constexpr size_t Rounds = 2000;
    std::atomic<int> sentinel_dead[2 * Rounds];
    std::atomic<int> sentinel_run = 0;

    struct Sentinel {
        explicit Sentinel(size_t n) noexcept
        : id(n), run(sentinel_run.load()) {
        }
        ~Sentinel() {
            sentinel_dead[id].store(run);
        }
        bool dead() const noexcept {
            return sentinel_dead[id].load() == run;
        }
        size_t id;
        int run;
    };

    // After the wake: a frame below the published pointer makes a second
    // sentinel and holds both while collections run on the other thread
    SGCL_NOINLINE bool below_after_wake(const tracked_ptr<Sentinel>& s, size_t id2) {
        volatile unsigned char room[2048];
        room[0] = 1;
        tracked_ptr<Sentinel> s2 = make_tracked<Sentinel>(id2);
        bool ok = true;
        for (int i = 0; i < 64; ++i) {
            ok = ok && !s->dead() && !s2->dead();
            std::this_thread::yield();
        }
        (void)room[0];
        return ok;
    }
}

// A thread woken in a loop (a channel's thread wait, which publishes the
// pointer) while the test collects without pause: no sentinel it holds, in
// the blocked frame or in one made below the old pointer after the wake,
// is ever freed under it
TEST(ParkedStack_Tests, AThreadWokenUnderTheCollectionsLosesNothing) {
    ++sentinel_run;
    channel<int> ch;
    std::atomic<int> done = 0;
    std::atomic<int> lost = 0;
    std::thread waiter([&] {
        for (size_t i = 0; i < Rounds; ++i) {
            tracked_ptr<Sentinel> s = make_tracked<Sentinel>(i);
            auto v = ch.receive().wait();
            if (!v) {
                break;
            }
            if (s->dead() || !below_after_wake(s, Rounds + i)) {
                ++lost;
            }
        }
        done = 1;
    });
    std::thread sender([&] {
        for (size_t i = 0; i < Rounds; ++i) {
            (void)ch.send((int)i).wait();
        }
    });
    while (!done.load()) {
        collector::force_collect(true);
    }
    sender.join();
    waiter.join();
    EXPECT_EQ(lost.load(), 0);
}
