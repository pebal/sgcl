//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/eventually.h>

#include <atomic>
#include <chrono>
#include <exception>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace async = sgcl::async;

    // The scheduler's tasks run what the clock's advance made due: a few
    // turns of the real clock for them to get there
    void settle() {
        std::this_thread::sleep_for(5ms);
    }

    template<class P>
    void until(P p) {
        (void)test_wait::eventually([&] { return p(); });
    }

    // A handler of on_unhandled that counts and returns: the program goes on
    std::atomic<int> unhandled_count = 0;

    void count_unhandled(std::exception_ptr) {
        ++unhandled_count;
    }
}

TEST(Debounce_Test, ABurstIsOneCallAfterTheLast) {
    async::manual_clock clock;
    clock.install();
    std::atomic<int> runs = 0;
    async::debounce save(100ms, [&] { ++runs; });
    EXPECT_FALSE(save.pending());
    for (int i = 0; i < 10; ++i) {
        save();
        clock.advance(50ms);   // each call within the wait of the one before
        settle();
    }
    EXPECT_TRUE(save.pending());
    EXPECT_EQ(runs.load(), 0);
    clock.advance(50ms);       // 100 ms after the last
    until([&] { return runs.load() == 1; });
    EXPECT_EQ(runs.load(), 1);
    EXPECT_FALSE(save.pending());
    clock.advance(1s);
    settle();
    EXPECT_EQ(runs.load(), 1);
    // a second burst, a second call
    save();
    clock.advance(100ms);
    until([&] { return runs.load() == 2; });
    EXPECT_EQ(runs.load(), 2);
    clock.uninstall();
    async::scheduler::stop();
}

TEST(Debounce_Test, CancelDropsThePendingCall) {
    async::manual_clock clock;
    clock.install();
    std::atomic<int> runs = 0;
    async::debounce d(100ms, [&] { ++runs; });
    d();
    d.cancel();
    EXPECT_FALSE(d.pending());
    clock.advance(200ms);
    settle();
    EXPECT_EQ(runs.load(), 0);
    d();
    clock.advance(100ms);
    until([&] { return runs.load() == 1; });
    EXPECT_EQ(runs.load(), 1);
    clock.uninstall();
    async::scheduler::stop();
}

TEST(Debounce_Test, AStopDropsItForGood) {
    async::manual_clock clock;
    clock.install();
    std::atomic<int> runs = 0;
    async::stop_source src;
    async::debounce d(100ms, [&] { ++runs; }, src.token());
    d();
    settle();
    src.request_stop();
    clock.advance(1s);
    settle();
    EXPECT_EQ(runs.load(), 0);
    d();   // after the stop: nothing
    clock.advance(1s);
    settle();
    EXPECT_EQ(runs.load(), 0);
    clock.uninstall();
    async::scheduler::stop();
}

TEST(Debounce_Test, ACoroutineFunction) {
    async::manual_clock clock;
    clock.install();
    std::atomic<int> runs = 0;
    async::debounce d(10ms, [&]() -> async::task<> {
        co_await async::yield();
        ++runs;
    });
    async::debounce copy = d;
    EXPECT_TRUE(copy == d);
    copy();
    clock.advance(10ms);
    until([&] { return runs.load() == 1; });
    EXPECT_EQ(runs.load(), 1);
    clock.uninstall();
    async::scheduler::stop();
}

// Under a manual clock: no time passes during the burst, however slow the
// threads (on the real clock a thread preempted for 20 ms let the wait pass
// in the middle of the burst, and "at most 3" was the scheduling's)
TEST(Debounce_Test, CallsFromManyThreads) {
    async::manual_clock clock;
    clock.install();
    std::atomic<int> runs = 0;
    async::debounce d(20ms, [&] { ++runs; });
    std::vector<std::thread> ts;
    for (int i = 0; i < 4; ++i) {
        ts.emplace_back([&] {
            async::debounce mine = d;
            for (int k = 0; k < 10000; ++k) {
                mine();
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(runs.load(), 0);
    clock.advance(20ms);
    until([&] { return runs.load() >= 1 && !d.pending(); });
    EXPECT_EQ(runs.load(), 1);   // the burst, once
    EXPECT_FALSE(d.pending());
    clock.uninstall();
    async::scheduler::stop();
}

TEST(Throttle_Test, LeadingThenOneTrailingPerPeriod) {
    async::manual_clock clock;
    clock.install();
    std::atomic<int> runs = 0;
    async::throttle t(100ms, [&] { ++runs; });
    t();   // leading: at once
    until([&] { return runs.load() == 1; });
    EXPECT_EQ(runs.load(), 1);
    for (int i = 0; i < 5; ++i) {
        t();   // inside the period: one trailing call
    }
    EXPECT_TRUE(t.pending());
    settle();
    EXPECT_EQ(runs.load(), 1);
    clock.advance(100ms);
    until([&] { return runs.load() == 2; });
    EXPECT_EQ(runs.load(), 2);
    EXPECT_FALSE(t.pending());
    clock.advance(1s);   // nothing more
    settle();
    EXPECT_EQ(runs.load(), 2);
    t();                 // the period free again: leading
    until([&] { return runs.load() == 3; });
    EXPECT_EQ(runs.load(), 3);
    clock.uninstall();
    async::scheduler::stop();
}

TEST(Throttle_Test, CancelDropsTheTrailingCall) {
    async::manual_clock clock;
    clock.install();
    std::atomic<int> runs = 0;
    async::throttle t(100ms, [&] { ++runs; });
    t();
    t();
    t.cancel();
    clock.advance(200ms);
    settle();
    EXPECT_EQ(runs.load(), 1);
    clock.uninstall();
    async::scheduler::stop();
}

TEST(Throttle_Test, AStopEndsIt) {
    async::manual_clock clock;
    clock.install();
    std::atomic<int> runs = 0;
    async::stop_source src;
    async::throttle t(100ms, [&] { ++runs; }, src.token());
    t();
    t();
    until([&] { return runs.load() == 1; });
    src.request_stop();
    clock.advance(1s);
    settle();
    t();
    settle();
    EXPECT_EQ(runs.load(), 1);
    clock.uninstall();
    async::scheduler::stop();
}

TEST(Throttle_Test, CallsFromManyThreadsAtMostOnceAPeriodAndTheLast) {
    std::atomic<int> runs = 0;
    async::throttle t(50ms, [&] { ++runs; });
    auto t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> ts;
    for (int i = 0; i < 4; ++i) {
        ts.emplace_back([&] {
            async::throttle mine = t;
            for (int k = 0; k < 20000; ++k) {
                mine();
            }
        });
    }
    for (auto& th : ts) {
        th.join();
    }
    auto took = std::chrono::steady_clock::now() - t0;
    until([&] { return !t.pending(); });
    std::this_thread::sleep_for(80ms);
    int periods = (int)(std::chrono::duration_cast<std::chrono::milliseconds>(took).count() / 50) + 2;
    EXPECT_GE(runs.load(), 1);
    EXPECT_LE(runs.load(), periods + 1);
    EXPECT_FALSE(t.pending());
    async::scheduler::stop();
}

// The function throws in the timer's task: what it threw goes to
// on_unhandled, and the debounce goes on. The timer's task used to end on the
// throw with its mark of running still set, and no call started a timer
// again: under a handler that returns, the debounce was silent for good
// (audit async 9)
TEST(Debounce_Test, AThrowOfTheFunctionLeavesItWorking) {
    unhandled_count = 0;
    auto previous = async::on_unhandled(&count_unhandled);
    async::manual_clock clock;
    clock.install();
    std::atomic<int> runs = 0;
    async::debounce d(100ms, [&] {
        if (++runs == 1) {
            throw std::runtime_error("the first run");
        }
    });
    d();
    settle();
    clock.advance(200ms);
    until([&] { return runs.load() == 1 && unhandled_count.load() == 1; });
    EXPECT_EQ(runs.load(), 1);
    EXPECT_EQ(unhandled_count.load(), 1);
    settle();
    d();
    settle();
    clock.advance(200ms);
    until([&] { return runs.load() == 2; });
    EXPECT_EQ(runs.load(), 2);
    EXPECT_EQ(unhandled_count.load(), 1);
    clock.uninstall();
    async::scheduler::stop();
    async::on_unhandled(previous);
}

// The same for a throttle's trailing run, made by its timer's task
TEST(Throttle_Test, AThrowOfATrailingRunLeavesItWorking) {
    unhandled_count = 0;
    auto previous = async::on_unhandled(&count_unhandled);
    async::manual_clock clock;
    clock.install();
    std::atomic<int> runs = 0;
    async::throttle t(100ms, [&] {
        if (++runs == 2) {
            throw std::runtime_error("the first trailing run");
        }
    });
    t();   // leading: at once
    until([&] { return runs.load() == 1; });
    t();   // inside the period: the trailing run, by the timer
    settle();
    clock.advance(100ms);
    until([&] { return runs.load() == 2 && unhandled_count.load() == 1; });
    EXPECT_EQ(runs.load(), 2);
    EXPECT_EQ(unhandled_count.load(), 1);
    clock.advance(1s);   // the period after the throw passes with no call
    settle();
    t();   // the period free: leading
    until([&] { return runs.load() == 3; });
    EXPECT_EQ(runs.load(), 3);
    t();   // inside it: a trailing run, by a timer started again
    settle();
    clock.advance(100ms);
    until([&] { return runs.load() == 4; });
    EXPECT_EQ(runs.load(), 4);
    EXPECT_EQ(unhandled_count.load(), 1);
    clock.uninstall();
    async::scheduler::stop();
    async::on_unhandled(previous);
}

namespace {
    bool refuse_timer_thread() noexcept {
        return true;   // refused: the start throws what std::thread throws
    }
}

// The timer task's sleep throws (the timers' thread cannot be started):
// the task ends with the mark of running taken back, its throw goes to
// on_unhandled, and the next call starts a timer again. The mark stayed
// set, and no call started a timer again: the debounce silent for good.
// Under a manual clock, so that the sleep's time never passes before the
// timer is added (the hook is reached however slow the worker's start)
TEST(Debounce_Test, ATimerThatCannotSleepLeavesItWorking) {
    unhandled_count = 0;
    auto previous = async::on_unhandled(&count_unhandled);
    async::scheduler::stop();   // the timers' thread joined: the next timer starts it
    async::manual_clock clock;
    clock.install();
    std::atomic<int> runs = 0;
    async::debounce d(100ms, [&] {
        ++runs;
    });
    sgcl::async::detail::timers_start_test_hook.store(&refuse_timer_thread);
    d();
    until([&] { return unhandled_count.load() == 1; });
    sgcl::async::detail::timers_start_test_hook.store(nullptr);
    ASSERT_EQ(unhandled_count.load(), 1);
    EXPECT_EQ(runs.load(), 0);
    d();   // a timer again
    settle();
    clock.advance(200ms);
    until([&] { return runs.load() == 1; });
    EXPECT_EQ(runs.load(), 1);
    EXPECT_EQ(unhandled_count.load(), 1);
    clock.uninstall();
    async::scheduler::stop();
    async::on_unhandled(previous);
}

// The same for a throttle's timer, started by a call inside the period
TEST(Throttle_Test, ATimerThatCannotSleepLeavesItWorking) {
    unhandled_count = 0;
    auto previous = async::on_unhandled(&count_unhandled);
    async::scheduler::stop();
    async::manual_clock clock;
    clock.install();
    std::atomic<int> runs = 0;
    async::throttle t(100ms, [&] {
        ++runs;
    });
    t();   // leading: at once, no timer
    until([&] { return runs.load() == 1; });
    ASSERT_EQ(runs.load(), 1);
    sgcl::async::detail::timers_start_test_hook.store(&refuse_timer_thread);
    t();   // inside the period (the time stands still): the timer, whose sleep throws
    until([&] { return unhandled_count.load() == 1; });
    sgcl::async::detail::timers_start_test_hook.store(nullptr);
    ASSERT_EQ(unhandled_count.load(), 1);
    EXPECT_EQ(runs.load(), 1);
    clock.advance(1s);   // the period over: the next call is a leading one
    settle();
    t();
    until([&] { return runs.load() == 2; });
    ASSERT_EQ(runs.load(), 2);
    t();   // inside the new period: the trailing run, by a timer started again
    settle();
    clock.advance(100ms);
    until([&] { return runs.load() == 3; });
    EXPECT_EQ(runs.load(), 3);
    EXPECT_EQ(unhandled_count.load(), 1);
    clock.uninstall();
    async::scheduler::stop();
    async::on_unhandled(previous);
}
