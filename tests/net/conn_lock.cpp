//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The lock of a connection's direction (src/net/detail/conn_lock.h, DESIGN
// 814): a count of the holder and its waiters and a semaphore of one permit
// the waiters wait on, in the connection's object. One holder at a time
// among tasks (co_await scoped_lock()), threads (std::lock_guard) and
// try_lock with an adopting guard, every increment kept; the permit handed
// to a thread parked behind a task; a guard in an abandoned frame, run by
// the sweep, lets go of a lock that survives (and its waiter gets it) and
// leaves alone a lock that dies in the same sweep (a Debug build names the
// lock's object to the sweep first: collector_debug.h, sweep_first).
#include <tests/types.h>
#include <sgcl/async/async.h>
#include <sgcl/core/thread.h>
#include <src/core/detail/collector_debug.h>   // sweep_first: the sweep's order in Debug builds, the library's own header
#include <src/net/detail/conn_lock.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

using namespace sgcl::async;
using namespace std::chrono_literals;

namespace {
    using ConnLock = sgcl::net::detail::ConnLock;

    // Every test ends with the scheduler stopped, its workers joined: a
    // test after it in any order finds it as the program started
    struct StopsTheScheduler {
        ~StopsTheScheduler() {
            sgcl::async::scheduler::stop();
        }
    };

    // The lock and what it guards, in a managed object as in a connection
    struct Guarded {
        ConnLock lock;
        long value = 0;
        long inside = 0;   // holders at once: 1 under the lock
        long overlaps = 0;

        void add() noexcept {
            if (inside++ != 0) {
                ++overlaps;
            }
            value = value + 1;
            --inside;
        }
    };

    // Until the counter is n (a generous net of 30 s: the wait is on the
    // counter, the time only ends a hung run)
    template<class C, class V>
    void reach(const C& counter, V n) {
        for (int i = 0; i < 30000 && counter() < n; ++i) {
            std::this_thread::sleep_for(1ms);
        }
        ASSERT_GE(counter(), n) << "never got there";
    }

    // Full collections until pred holds, at most 30, each waited for (the
    // sweep and the destructors it runs are done by its return)
    template<class P>
    SGCL_ALWAYS_INLINE bool collect_until(P pred) {
        for (int i = 0; i < 30 && !pred(); ++i) {
            collector::clear_stack(SIZE_MAX);
            collector::force_collect(true);
        }
        return pred();
    }

    task<> adds_in_turns(tracked_ptr<Guarded> g, long n) {
        for (long i = 0; i < n; ++i) {
            auto held = co_await g->lock.scoped_lock();
            if (i % 64 == 0) {
                // the holder suspended under the lock: the others queue
                // behind it, tasks and threads
                if (g->inside++ != 0) {
                    ++g->overlaps;
                }
                co_await yield();
                g->value = g->value + 1;
                --g->inside;
            } else {
                g->add();
            }
        }
    }
}

// Eight tasks, each `co_await scoped_lock()`, and four threads, two of
// three times `std::lock_guard` and once try_lock with an adopting guard,
// add to one value under one lock: every increment is kept and no two
// holders overlap. The tasks suspend under the lock now and then, so the
// threads park behind them and the tasks queue behind the threads
TEST(ConnLock_Tests, TasksThreadsAndTryLockTakeTurns) {
    StopsTheScheduler stops;
    tracked_ptr<Guarded> g = make_tracked<Guarded>();
    const long n = 20000;
    std::vector<task<>> tasks;
    for (int i = 0; i < 8; ++i) {
        tasks.push_back(spawn(adds_in_turns(g, n)));
    }
    std::vector<sgcl::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([g, n] {
            for (long k = 0; k < n; ++k) {
                if (k % 3 == 0) {
                    while (!g->lock.try_lock()) {
                        std::this_thread::yield();
                    }
                    ConnLock::guard held(g->lock);
                    g->add();
                } else {
                    std::lock_guard<ConnLock> held(g->lock);
                    g->add();
                }
            }
        });
    }
    for (auto& t : tasks) {
        t.wait();
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(g->value, 12 * n);
    EXPECT_EQ(g->overlaps, 0);
    EXPECT_EQ(g->lock.counted(), 0u);
    EXPECT_TRUE(g->lock.try_lock());
    g->lock.unlock();
}

namespace {
    task<> takes_once(tracked_ptr<Guarded> g, std::atomic<int>* order, std::atomic<int>* turn, const std::atomic<bool>* released) {
        auto held = co_await g->lock.scoped_lock();
        if (!released->load()) {
            ++g->overlaps;   // in before the holder let go
        }
        *turn = ++*order;
        g->add();
    }
}

// The holder (this thread), then a task counted and waiting, then a thread
// counted after it: the holder's unlock hands the permit on, and the
// task's hands it to the thread parked on the semaphore. The thread comes
// once the task is counted; that the task is queued first is the usual
// case, not a promise (it is counted before it queues), so the order is
// printed and not asserted: what is asserted is the hand-over to each in
// turn, one holder at a time, nobody in before the holder let go
TEST(ConnLock_Tests, AThreadParkedBehindATaskGetsThePermit) {
    StopsTheScheduler stops;
    tracked_ptr<Guarded> g = make_tracked<Guarded>();
    std::atomic<int> order = 0, task_turn = 0, thread_turn = 0;
    std::atomic<bool> released = false;
    g->lock.lock();
    task<> waiter = spawn(takes_once(g, &order, &task_turn, &released));
    reach([&] { return g->lock.counted(); }, 2u);
    sgcl::thread parked([g, &order, &thread_turn, &released] {
        std::lock_guard<ConnLock> held(g->lock);
        if (!released.load()) {
            ++g->overlaps;
        }
        thread_turn = ++order;
        g->add();
    });
    reach([&] { return g->lock.counted(); }, 3u);
    released = true;
    g->lock.unlock();
    waiter.wait();
    parked.join();
    EXPECT_EQ(g->value, 2);
    EXPECT_EQ(g->overlaps, 0);
    EXPECT_EQ(task_turn.load() + thread_turn.load(), 3);   // one each, 1 and 2
    EXPECT_EQ(g->lock.counted(), 0u);
    std::printf("the task took it %s\n", task_turn.load() == 1 ? "first, the thread after it" : "second, the thread first");
}

namespace {
    // Takes the lock and waits on a channel nobody sends to: dropped with
    // the channel, the frame is abandoned with the guard in it
    task<> holds_and_waits(tracked_ptr<Guarded> g, channel<int> never, std::atomic<int>* reached) {
        auto held = co_await g->lock.scoped_lock();
        ++*reached;
        (void)co_await never.receive();
    }

    // The test's own handle of the channel dropped in a frame of its own
    // (its word gone from the stack the collector scans)
    SGCL_NOINLINE void abandon_holding(const tracked_ptr<Guarded>& g, std::atomic<int>* reached) {
        channel<int> never;
        go(holds_and_waits(g, never, reached));
        reach([&] { return reached->load(); }, 1);
    }

    task<int> waits_for(tracked_ptr<Guarded> g) {
        auto held = co_await g->lock.scoped_lock();
        g->add();
        co_return 7;
    }

    struct Probe {
        Probe() noexcept {
            ++alive;
        }
        ~Probe() {
            --alive;
        }
        inline static std::atomic<int> alive = 0;
    };

    // A lock in an object the frame alone holds: both die in one sweep
    struct Dying {
        ConnLock lock;
        Probe probe;
    };

    task<> holds_dying(tracked_ptr<Dying> d, channel<int> never, std::atomic<int>* reached) {
        auto held = co_await d->lock.scoped_lock();
        ++*reached;
        (void)co_await never.receive();
    }

    // The lock's object named to the sweep (a Debug build), from a frame of
    // its own: the address leaves no word on the test's stack
    SGCL_NOINLINE void abandon_dying(std::atomic<int>* reached) {
        channel<int> never;
        tracked_ptr<Dying> d = make_tracked<Dying>();
        go(holds_dying(d, never, reached));
        reach([&] { return reached->load(); }, 1);
#if !defined(NDEBUG)
        sgcl::detail::sweep_first(d.get());
#endif
    }

    bool destroyed_first() {
#if !defined(NDEBUG)
        return sgcl::detail::swept_first();
#else
        return true;
#endif
    }
}

// A guard in an abandoned frame, on a lock that survives (the test holds
// its object): the sweep runs the guard's destructor, which lets go of the
// lock and hands the permit to the task counted behind it, woken from the
// sweep's thread; the lock is free afterwards
TEST(ConnLock_Tests, AnAbandonedGuardLetsGoOfALockThatSurvives) {
    StopsTheScheduler stops;
    tracked_ptr<Guarded> g = make_tracked<Guarded>();
    std::atomic<int> reached = 0;
    abandon_holding(g, &reached);
    ASSERT_FALSE(g->lock.try_lock()) << "held by the abandoned frame";
    task<int> next = spawn(waits_for(g));
    reach([&] { return g->lock.counted(); }, 2u);
    ASSERT_TRUE(collect_until([&] { return next.done(); })) << "the abandoned frame's guard never let go";
    EXPECT_EQ(next.wait(), 7);
    EXPECT_EQ(g->value, 1);
    EXPECT_EQ(g->lock.counted(), 0u);
    EXPECT_TRUE(g->lock.try_lock());
    g->lock.unlock();
}

// A guard in an abandoned frame on a lock whose object dies in the same
// sweep, the object destroyed first (Debug): the sweep finishes and both
// are collected. What this does not observe: with the lock held once, an
// unlock() without its dying test only decrements memory the sweep has not
// yet freed, so the test passes either way (review rv2 R1)
TEST(ConnLock_Tests, AnAbandonedGuardOnALockDyingWithItLetsTheSweepFinish) {
    StopsTheScheduler stops;
    for (int round = 0; round < 3; ++round) {
        collector::clear_stack();
        collector::force_collect(true);
        const int alive = Probe::alive.load();
        std::atomic<int> reached = 0;
        abandon_dying(&reached);
        EXPECT_EQ(Probe::alive.load(), alive + 1);
        EXPECT_TRUE(collect_until([&] { return Probe::alive.load() == alive; })) << "round " << round;
        EXPECT_TRUE(destroyed_first()) << "round " << round << ": the sweep never took the request";
    }
}
