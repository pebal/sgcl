//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// task_group with a limit of children at once (errgroup's SetLimit, TryGo)
#include <tests/types.h>
#include <tests/common/eventually.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace async = sgcl::async;

    struct Gauge {
        std::atomic<int> inside = 0;
        std::atomic<int> most = 0;
        std::atomic<int> done = 0;
    };

    async::task<> work(Gauge& g, int yields) {
        int now = ++g.inside;
        int m = g.most.load();
        while (now > m && !g.most.compare_exchange_weak(m, now)) {
        }
        for (int i = 0; i < yields; ++i) {
            co_await async::yield();
        }
        --g.inside;
        ++g.done;
    }

    async::task<> record(std::vector<int>& order, std::atomic<int>& lock, int i) {
        while (lock.exchange(1)) {
        }
        order.push_back(i);
        lock = 0;
        co_await async::yield();
    }
}

TEST(TaskGroupLimit_Test, TheLimit) {
    async::task_group none;
    EXPECT_EQ(none.limit(), 0u);
    async::task_group four(4);
    EXPECT_EQ(four.limit(), 4u);
    async::stop_source src;
    async::task_group under(src.token(), 2);
    EXPECT_EQ(under.limit(), 2u);
    src.request_stop();
    EXPECT_TRUE(under.stop_requested());
    async::task_group zero(size_t(0));
    EXPECT_EQ(zero.limit(), 0u);
}

TEST(TaskGroupLimit_Test, NeverMoreChildrenAtOnceThanTheLimit) {
    for (size_t limit : {1, 3, 8}) {
        Gauge g;
        async::task_group group(limit);
        for (int i = 0; i < 100; ++i) {
            group.go(work(g, 5));
        }
        EXPECT_LE(group.count(), 100u);
        group.wait();
        EXPECT_EQ(g.done.load(), 100);
        EXPECT_LE(g.most.load(), (int)limit);
        EXPECT_EQ(group.count(), 0u);
    }
    async::scheduler::stop();
}

TEST(TaskGroupLimit_Test, ALimitOfOneRunsTheChildrenInOrder) {
    std::vector<int> order;
    std::atomic<int> lock = 0;
    async::task_group group(1);
    for (int i = 0; i < 50; ++i) {
        group.go(record(order, lock, i));
    }
    group.wait();
    ASSERT_EQ(order.size(), 50u);
    for (int i = 0; i < 50; ++i) {
        EXPECT_EQ(order[i], i);
    }
    async::scheduler::stop();
}

TEST(TaskGroupLimit_Test, TryGoStartsOnlyWithAFreeSlot) {
    async::event release;
    std::atomic<int> started = 0;
    auto hold = [&]() -> async::task<> {
        ++started;
        co_await release;
    };
    async::task_group group(2);
    EXPECT_TRUE(group.try_go(hold));
    EXPECT_TRUE(group.try_go(hold()));
    EXPECT_FALSE(group.try_go(hold));     // the factory not called
    EXPECT_FALSE(group.try_go(hold()));   // the task dropped, never started
    // the two started, waited for (a sleep of 10 ms before, which tasks not
    // yet run did not meet), then a moment for a third to show
    EXPECT_TRUE(test_wait::eventually([&] { return started.load() >= 2; }));
    std::this_thread::sleep_for(10ms);
    EXPECT_EQ(started.load(), 2);
    EXPECT_EQ(group.count(), 2u);
    release.set();
    group.wait();
    EXPECT_TRUE(group.try_go(hold));
    group.wait();
    EXPECT_EQ(started.load(), 3);
    // without a limit, always
    async::task_group free;
    for (int i = 0; i < 5; ++i) {
        EXPECT_TRUE(free.try_go(hold));
    }
    free.wait();
    async::scheduler::stop();
}

TEST(TaskGroupLimit_Test, ChildrenWaitingForASlotRunAfterTheStop) {
    std::atomic<int> saw_stop = 0;
    async::task_group group(1);
    async::stop_token t = group.token();
    for (int i = 0; i < 10; ++i) {
        group.go([&saw_stop, t, i]() -> async::task<> {
            if (i == 0) {
                throw std::runtime_error("first");
            }
            if (t.stop_requested()) {
                ++saw_stop;
            }
            co_return;
        });
    }
    EXPECT_THROW(group.wait(), std::runtime_error);
    EXPECT_EQ(saw_stop.load(), 9);
    async::scheduler::stop();
}

TEST(TaskGroupLimit_Test, AwaitedFromATask) {
    Gauge g;
    auto t = async::spawn([](Gauge& g) -> async::task<int> {
        async::task_group group(4);
        for (int i = 0; i < 40; ++i) {
            group.go(work(g, 3));
        }
        co_await group;
        co_return g.done.load();
    }(g));
    EXPECT_EQ(t.wait(), 40);
    EXPECT_LE(g.most.load(), 4);
    async::scheduler::stop();
}

TEST(TaskGroupLimit_Test, AGroupLeftWithChildrenWaitingStopsThem) {
    std::atomic<int> ran = 0;
    async::event gate;
    {
        async::task_group group(1);
        for (int i = 0; i < 5; ++i) {
            group.go([&, gate, t = group.token()]() -> async::task<> {
                if (!t.stop_requested()) {
                    co_await gate;
                }
                ++ran;
            });
        }
    }   // the end of the scope: the stop requested, the children left to finish
    gate.set();
    (void)test_wait::eventually([&] { return ran.load() >= 5; });   // a hang net (1 s before)
    EXPECT_EQ(ran.load(), 5);
    async::scheduler::stop();
}
