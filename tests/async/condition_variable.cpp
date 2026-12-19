//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/eventually.h>

using namespace sgcl::async;

#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;

    // The workers' start refused (async::detail::scheduler_start_test_hook),
    // as std::thread refuses one in a process at its limit of threads, and
    // the hook cleared on every way out of the test
    bool refuse_start(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }

    struct ClearedStartHook {
        ClearedStartHook() = default;
        ClearedStartHook(const ClearedStartHook&) = delete;

        ~ClearedStartHook() {
            sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
        }
    };
}

TEST(ConditionVariable_Test, AWaitWithAPredicate) {
    sgcl::async::mutex m;
    sgcl::async::condition_variable cv;
    bool ready = false;                    // guarded by m
    auto waiter = sgcl::async::spawn([](sgcl::async::mutex& m, sgcl::async::condition_variable& cv, bool& ready) -> sgcl::async::task<int> {
        auto guard = co_await m.scoped_lock();
        co_await cv.wait(guard, [&] { return ready; });
        co_return ready ? 1 : 0;           // the mutex is held again here
    }(m, cv, ready));
    std::this_thread::sleep_for(10ms);
    EXPECT_FALSE(waiter.done());
    {
        std::lock_guard lock(m);
        ready = true;
    }
    cv.notify_one();
    EXPECT_EQ(waiter.wait(), 1);
    // a thread's wait, with std::unique_lock
    ready = false;
    std::thread th([&] {
        std::unique_lock lock(m);
        cv.wait(lock, [&] { return ready; });
    });
    std::this_thread::sleep_for(10ms);
    {
        std::lock_guard lock(m);
        ready = true;
    }
    cv.notify_all();
    th.join();
    sgcl::async::scheduler::stop();
}

TEST(ConditionVariable_Test, NotifyOneWakesExactlyOne) {
    sgcl::async::mutex m;
    sgcl::async::condition_variable cv;
    std::atomic<int> waiting = {0}, woken = {0};
    std::vector<sgcl::async::task<>> tasks;
    for (int i = 0; i < 5; ++i) {
        tasks.push_back(sgcl::async::spawn([](sgcl::async::mutex& m, sgcl::async::condition_variable& cv, std::atomic<int>& waiting, std::atomic<int>& woken) -> sgcl::async::task<> {
            auto guard = co_await m.scoped_lock();
            ++waiting;
            co_await cv.wait(guard);
            ++woken;
        }(m, cv, waiting, woken)));
    }
    // every one of the five on the queue: each counts itself with the
    // mutex held and lets go of it only on the queue, so the mutex taken
    // once all five are counted says so (a sleep of 10 ms before, and no
    // bound on the count)
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 5; }));
    {
        std::lock_guard lock(m);
    }
    // each wake waited for, then a moment for a second one to show (sleeps
    // of 20 ms before, which a woken task not yet run did not meet)
    cv.notify_one();
    EXPECT_TRUE(test_wait::eventually([&] { return woken.load() >= 1; }));
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(woken, 1);
    cv.notify_one();
    EXPECT_TRUE(test_wait::eventually([&] { return woken.load() >= 2; }));
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(woken, 2);
    cv.notify_all();
    for (auto& t : tasks) {
        t.wait();
    }
    EXPECT_EQ(woken, 5);
    cv.notify_one();                       // nobody waits: nothing happens
    cv.notify_all();
    sgcl::async::scheduler::stop();
}

TEST(ConditionVariable_Test, ANotifyBeforeTheWaitIsLostSoThePredicateIsChecked) {
    sgcl::async::mutex m;
    sgcl::async::condition_variable cv;
    bool ready = false;                    // guarded by m
    // the notify comes first: the predicate, checked under the mutex
    // before the wait, is what saves the waiter
    {
        std::lock_guard lock(m);
        ready = true;
    }
    cv.notify_all();
    auto t = sgcl::async::spawn([](sgcl::async::mutex& m, sgcl::async::condition_variable& cv, bool& ready) -> sgcl::async::task<int> {
        auto guard = co_await m.scoped_lock();
        co_await cv.wait(guard, [&] { return ready; });   // true at once: no wait
        co_return 1;
    }(m, cv, ready));
    EXPECT_EQ(t.wait(), 1);
    // and a wait that began under the mutex before the notify is not lost,
    // however the notifier races it: the waiter is on the queue before the
    // mutex is let go of
    ready = false;
    std::atomic<int> woke = {0};
    for (int round = 0; round < 50; ++round) {
        auto w = sgcl::async::spawn([](sgcl::async::mutex& m, sgcl::async::condition_variable& cv, bool& ready, std::atomic<int>& woke) -> sgcl::async::task<> {
            auto guard = co_await m.scoped_lock();
            while (!ready) {
                co_await cv.wait(guard);
            }
            ready = false;
            ++woke;
        }(m, cv, ready, woke));
        {
            std::lock_guard lock(m);       // either before the waiter's look at `ready` or after its registration
            ready = true;
        }
        cv.notify_one();
        w.wait();
    }
    EXPECT_EQ(woke, 50);
    sgcl::async::scheduler::stop();
}

TEST(ConditionVariable_Test, ProducersAndConsumers) {
    sgcl::async::mutex m;
    sgcl::async::condition_variable not_empty;
    std::deque<int> queue;                 // guarded by m
    bool done = false;                     // guarded by m
    std::atomic<long> consumed = {0}, sum = {0};
    std::vector<sgcl::async::task<>> consumers;
    for (int i = 0; i < 4; ++i) {
        consumers.push_back(sgcl::async::spawn([](sgcl::async::mutex& m, sgcl::async::condition_variable& cv, std::deque<int>& queue, bool& done, std::atomic<long>& consumed, std::atomic<long>& sum) -> sgcl::async::task<> {
            for (;;) {
                auto guard = co_await m.scoped_lock();
                co_await cv.wait(guard, [&] { return !queue.empty() || done; });
                if (queue.empty()) {
                    co_return;
                }
                sum += queue.front();
                queue.pop_front();
                ++consumed;
            }
        }(m, not_empty, queue, done, consumed, sum)));
    }
    std::vector<std::thread> producers;
    for (int p = 0; p < 4; ++p) {
        producers.emplace_back([&, p] {
            for (int k = 0; k < 1000; ++k) {
                {
                    std::lock_guard lock(m);
                    queue.push_back(p * 1000 + k);
                }
                not_empty.notify_one();
            }
        });
    }
    for (auto& t : producers) {
        t.join();
    }
    {
        std::lock_guard lock(m);
        done = true;
    }
    not_empty.notify_all();
    for (auto& t : consumers) {
        t.wait();
    }
    EXPECT_EQ(consumed, 4000);
    EXPECT_EQ(sum, 4L * (0 + 999) * 1000 / 2 + 1000L * (0 + 1 + 2 + 3) * 1000);
    EXPECT_TRUE(queue.empty());
    sgcl::async::scheduler::stop();
}

// A wait costs its waiter alone (fix-async-m M5): a word of state and a
// task's frame, 16 bytes, the slot of a 16-byte object; it was a channel
// of one signal, a channel's whole state (720 bytes) and its ring. A
// thread's wait, woken by a notifier that keeps notifying; counted in pages
// (managed_bytes_of), n large enough that a page's rounding is a few bytes
// a wait. The concurrent queue's node of a waiter is counted in both.
// Printed (Release, arm64): 49 bytes a wait (the waiter's 16 and the
// queue's node), the bound 64; the old code 835. Under the address
// sanitizer each of the two slots holds a redzone of 16 (page_info.h:
// SlotSize): 81 bytes a wait printed, the bound 96
TEST(ConditionVariable_Test, Memory_AWaitCostsItsWaiterAlone) {
    constexpr size_t n = 20000;
#if defined(SGCL_ASAN)
    constexpr size_t WaitBytes = 64 + 2 * 16;
#else
    constexpr size_t WaitBytes = 64;
#endif
    sgcl::async::mutex m;
    sgcl::async::condition_variable cv;
    std::atomic<bool> stop = false;
    std::thread notifier([&] {
        while (!stop.load(std::memory_order_relaxed)) {
            cv.notify_one();
        }
    });
    size_t bytes = managed_bytes_of(n, [&] {
        std::unique_lock lock(m);
        cv.wait(lock);
    });
    stop = true;
    notifier.join();
    EXPECT_LE(bytes, n * WaitBytes + config::page_size) << bytes / n << " bytes a wait";
}


// DESIGN 1119: notify_all gathers the woken tasks in a batch
// (scheduler.h: WakeBatch) of 32, handed over whole when full. Where the
// workers cannot start, the hand-over of a full batch threw out of the walk:
// the frame being added was dropped (its task never ran) and the waiters
// still on the queue were never woken. Now the batch keeps the first error
// for its flush: the walk wakes every waiter, notify_all throws once, and
// every task runs at the workers' next start. Forty waiters: a full batch
// and eight more
TEST(ConditionVariable_Test, ANotifyAllWhereTheWorkersCannotStartWakesEveryWaiter) {
    ClearedStartHook cleared;
    constexpr int Waiters = 40;
    sgcl::async::mutex m;
    sgcl::async::condition_variable cv;
    std::atomic<int> waiting = {0}, woken = {0};
    std::vector<sgcl::async::task<>> tasks;
    for (int i = 0; i < Waiters; ++i) {
        tasks.push_back(sgcl::async::spawn([](sgcl::async::mutex& m, sgcl::async::condition_variable& cv, std::atomic<int>& waiting, std::atomic<int>& woken) -> sgcl::async::task<> {
            auto guard = co_await m.scoped_lock();
            ++waiting;
            co_await cv.wait(guard);
            ++woken;
        }(m, cv, waiting, woken)));
    }
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == Waiters; }));
    {
        std::lock_guard lock(m);   // every one on the queue (NotifyOneWakesExactlyOne)
    }
    sgcl::async::detail::scheduler_instance().stop();   // the workers alone: every task suspended in its wait
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_start);
    int threw = 0;
    try {
        cv.notify_all();
    } catch (const std::system_error&) {
        ++threw;
    }
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(threw, 1);
    EXPECT_EQ(woken.load(), 0);
    (void)sgcl::async::scheduler::workers();   // the next start: every queued task runs
    EXPECT_TRUE(test_wait::eventually([&] { return woken.load() == Waiters; })) << woken.load() << " of " << Waiters << " woken";
    if (woken.load() == Waiters) {
        for (auto& t : tasks) {
            t.wait();
        }
    }
    sgcl::async::scheduler::stop();
}
