//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async::manual_clock::run: a task run to its end with the time jumping to
// each next timer while every task waits; its value, its exception; the
// tasks started before it reach their waits first; a job of the blocking
// pool held as work in progress (no jump past it); a task already done.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <sgcl/async/async.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>

namespace {
    using namespace std::chrono_literals;

    async::task<int> three_sleeps() {
        co_await async::sleep(1min);
        co_await async::sleep(1h);
        co_await async::sleep(30s);
        co_return 42;
    }

    async::task<> throws_after(duration d) {
        co_await async::sleep(d);
        throw std::runtime_error("late");
    }

    async::task<int> answer_on(async::channel<int> ch) {
        auto v = co_await ch.receive();
        co_return v ? *v : -1;
    }

    async::task<> send_after(async::channel<int> ch, duration d, int v) {
        co_await async::sleep(d);
        co_await ch.send(v);
    }
}

TEST(ManualClockRun_Tests, TheTimeJumpsToEachTimer) {
    async::manual_clock clock;
    clock.install();
    auto t0 = clock.now();
    auto wall = std::chrono::steady_clock::now();
    EXPECT_EQ(clock.run(three_sleeps()), 42);
    EXPECT_EQ(duration(clock.now() - t0), duration(1h + 1min + 30s));
    EXPECT_LT(std::chrono::steady_clock::now() - wall, test_wait::hang_net());   // no real waiting: a net, the defect being the hour (5 s before)
}

TEST(ManualClockRun_Tests, WhatTheTaskThrowsIsRethrown) {
    async::manual_clock clock;
    clock.install();
    auto t0 = clock.now();
    EXPECT_THROW(clock.run(throws_after(10s)), std::runtime_error);
    EXPECT_EQ(duration(clock.now() - t0), duration(10s));
}

TEST(ManualClockRun_Tests, TasksStartedBeforeReachTheirWaitsFirst) {
    async::manual_clock clock;
    clock.install();
    async::channel<int> ch;
    auto sender = async::spawn(send_after(ch, 5s, 7));
    auto t0 = clock.now();
    EXPECT_EQ(clock.run(answer_on(ch)), 7);
    EXPECT_EQ(duration(clock.now() - t0), duration(5s));
    sender.wait();
}

// The value whole: a type whose move empties its source (a vector, a long
// string) comes back as the task made it, not as the move out of it left it
// (run() awaited the task by its awaiter, which moves the value out, and
// returned the empty source; c1-g9, 2026-10-17)
TEST(ManualClockRun_Tests, TheValueComesBackWhole) {
    async::manual_clock clock;
    clock.install();
    auto numbers = []() -> async::task<vector<int>> {
        co_await async::sleep(1s);
        co_return vector<int>{1, 2, 3};
    };
    EXPECT_EQ(clock.run(numbers()), (vector<int>{1, 2, 3}));
    auto text = []() -> async::task<string> {
        co_await async::sleep(1s);
        co_return string("a text far longer than any short string's inline room");
    };
    EXPECT_EQ(clock.run(text()), "a text far longer than any short string's inline room");
    auto at_once = []() -> async::task<vector<int>> {   // done before run() awaits it
        co_return vector<int>{4};
    };
    EXPECT_EQ(clock.run(at_once()), (vector<int>{4}));
}

TEST(ManualClockRun_Tests, ATimeoutRaceIsDecidedByTheEarlierTimer) {
    async::manual_clock clock;
    clock.install();
    async::channel<int> ch;
    auto sender = async::spawn(send_after(ch, 2min, 1));
    auto raced = [&]() -> async::task<string> {
        string r = "none";
        co_await async::select(ch.on_receive([&](optional<int>) { r = "value"; }),
                               async::timeout(1min, [&] { r = "timeout"; }));
        co_return r;
    };
    EXPECT_EQ(clock.run(raced()), "timeout");
    ch.close();
    clock.run(std::move(sender));
}

TEST(ManualClockRun_Tests, AJobOfTheBlockingPoolIsWaitedFor) {
    async::manual_clock clock;
    clock.install();
    std::atomic<bool> done{false};
    auto job = [&]() -> async::task<string> {
        string r = "job first";
        bool timed = false;
        auto work = async::spawn_blocking([&] {
            std::this_thread::sleep_for(50ms);   // real time, no timer: the clock must not jump past it
            done = true;
            return 1;
        });
        co_await async::select(work.on_done([] {}), async::timeout(1h, [&] { timed = true; }));
        co_return timed ? string("jumped") : r;
    };
    EXPECT_EQ(clock.run(job()), "job first");
    EXPECT_TRUE(done.load());
}

TEST(ManualClockRun_Tests, AVoidTaskAndOneWithoutTimers) {
    async::manual_clock clock;
    clock.install();
    auto nothing = []() -> async::task<> {
        co_return;
    };
    clock.run(nothing());
    auto t0 = clock.now();
    auto instant = []() -> async::task<int> {
        co_return 5;
    };
    EXPECT_EQ(clock.run(instant()), 5);
    EXPECT_EQ(clock.now(), t0);
}
