//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/eventually.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace async = sgcl::async;

    struct Log {
        std::mutex m;
        std::vector<std::string> lines;

        void add(std::string s) {
            std::lock_guard g(m);
            lines.push_back(std::move(s));
        }

        size_t count(const std::string& s) {
            std::lock_guard g(m);
            size_t n = 0;
            for (auto& l : lines) {
                n += l == s;
            }
            return n;
        }
    };

    struct Err {
        sgcl::string message() const {
            return "broken";
        }
    };

    async::supervisor_options quick(async::restart_strategy s, Log* exits = nullptr) {
        async::supervisor_options o;
        o.strategy = s;
        o.max_restarts = 5;
        o.within = 10s;
        o.backoff.initial = sgcl::duration::zero();
        o.name = "test";
        if (exits) {
            o.on_exit = [exits](const async::child_exit& e) {
                exits->add(std::string(e.child.c_str()) + (e.failed ? " failed: " + std::string(e.error.c_str()) : " ended") + (e.restarting ? " +" : " -"));
            };
        }
        return o;
    }

    // A child that waits for its stop, counting its starts and its stops
    async::task<> waiter(async::stop_token t, Log& log, std::string name) {
        log.add(name + " up");
        co_await t.channel().receive();
        log.add(name + " stopped");
    }
}

TEST(Supervisor_Test, AStopEndsEveryChild) {
    Log log;
    async::supervisor s(quick(async::restart_strategy::one_for_one));
    s.add("a", [&](async::stop_token t) { return waiter(t, log, "a"); });
    s.add("b", [&](async::stop_token t) { return waiter(t, log, "b"); });
    EXPECT_EQ(s.children(), 2u);
    async::stop_source src;
    auto run = async::spawn(s.run(src.token()));
    (void)test_wait::eventually([&] { return log.count("b up") != 0; });
    src.request_stop();
    auto r = run.wait();
    EXPECT_TRUE(r.has_value());
    EXPECT_EQ(log.count("a stopped"), 1u);
    EXPECT_EQ(log.count("b stopped"), 1u);
    async::scheduler::stop();
}

TEST(Supervisor_Test, OneForOneRestartsTheFailedChildOnly) {
    Log log, exits;
    std::atomic<int> runs = 0;
    async::supervisor s(quick(async::restart_strategy::one_for_one, &exits));
    s.add("flaky", [&](async::stop_token) -> async::task<> {
        if (++runs < 3) {
            throw std::runtime_error("boom");
        }
        co_return;   // then it ends well: transient, not restarted
    }, async::child_restart::transient);
    s.add("steady", [&](async::stop_token t) { return waiter(t, log, "steady"); });
    async::stop_source src;
    auto run = async::spawn(s.run(src.token()));
    (void)test_wait::eventually([&] { return runs.load() >= 3; });
    std::this_thread::sleep_for(10ms);
    EXPECT_EQ(runs.load(), 3);
    EXPECT_EQ(log.count("steady up"), 1u);   // never restarted
    src.request_stop();
    EXPECT_TRUE(run.wait().has_value());
    EXPECT_EQ(exits.count("flaky failed: boom +"), 2u);
    EXPECT_EQ(exits.count("flaky ended -"), 1u);
    async::scheduler::stop();
}

TEST(Supervisor_Test, OneForAllRestartsEveryChild) {
    Log log;
    std::atomic<int> runs = 0;
    async::supervisor s(quick(async::restart_strategy::one_for_all));
    s.add("w1", [&](async::stop_token t) { return waiter(t, log, "w1"); });
    s.add("bad", [&](async::stop_token t) -> async::task<sgcl::expected<void, Err>> {
        if (++runs == 1) {
            co_return sgcl::unexpected(Err());
        }
        co_await t.channel().receive();
        co_return sgcl::expected<void, Err>();
    });
    s.add("w2", [&](async::stop_token t) { return waiter(t, log, "w2"); });
    async::stop_source src;
    auto run = async::spawn(s.run(src.token()));
    (void)test_wait::eventually([&] { return log.count("w2 up") >= 2; });
    EXPECT_EQ(log.count("w1 up"), 2u);
    EXPECT_EQ(log.count("w1 stopped"), 1u);
    EXPECT_EQ(log.count("w2 up"), 2u);
    src.request_stop();
    EXPECT_TRUE(run.wait().has_value());
    async::scheduler::stop();
}

TEST(Supervisor_Test, RestForOneRestartsTheLaterChildren) {
    Log log;
    std::atomic<int> runs = 0;
    async::supervisor s(quick(async::restart_strategy::rest_for_one));
    s.add("first", [&](async::stop_token t) { return waiter(t, log, "first"); });
    s.add("bad", [&](async::stop_token t) -> async::task<> {
        if (++runs == 1) {
            throw std::runtime_error("x");
        }
        co_await t.channel().receive();
    });
    s.add("last", [&](async::stop_token t) { return waiter(t, log, "last"); });
    async::stop_source src;
    auto run = async::spawn(s.run(src.token()));
    (void)test_wait::eventually([&] { return log.count("last up") >= 2; });
    EXPECT_EQ(log.count("first up"), 1u);
    EXPECT_EQ(log.count("last up"), 2u);
    src.request_stop();
    EXPECT_TRUE(run.wait().has_value());
    async::scheduler::stop();
}

TEST(Supervisor_Test, TooManyRestartsEndTheRun) {
    Log log;
    auto o = quick(async::restart_strategy::one_for_one);
    o.max_restarts = 2;
    async::supervisor s(o);
    std::atomic<int> runs = 0;
    s.add("doomed", [&](async::stop_token) -> async::task<> {
        ++runs;
        throw std::runtime_error("always");
        co_return;
    });
    s.add("other", [&](async::stop_token t) { return waiter(t, log, "other"); });
    auto r = s.run().wait();
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().child(), "doomed");
    EXPECT_EQ(r.error().error(), "always");
    EXPECT_EQ(r.error().message(), "the child doomed ended more than 2 times within 10s: always");
    EXPECT_EQ(runs.load(), 3);
    EXPECT_EQ(log.count("other stopped"), 1u);   // stopped before the run ended
    async::scheduler::stop();
}

TEST(Supervisor_Test, EveryChildEndedForGoodEndsTheRun) {
    async::supervisor s(quick(async::restart_strategy::one_for_one));
    std::atomic<int> runs = 0;
    s.add("once", [&]() -> async::task<> { ++runs; co_return; }, async::child_restart::temporary);
    s.add("ok", [&]() -> async::task<> { ++runs; co_return; }, async::child_restart::transient);
    EXPECT_TRUE(s.run().wait().has_value());
    EXPECT_EQ(runs.load(), 2);
    async::supervisor empty;
    EXPECT_TRUE(empty.run().wait().has_value());
    async::scheduler::stop();
}

TEST(Supervisor_Test, TheBackoffSpacesTheRestarts) {
    async::manual_clock clock;
    clock.install();
    auto o = quick(async::restart_strategy::one_for_one);
    o.backoff.initial = 1s;
    o.backoff.multiplier = 2;
    o.backoff.jitter = async::jitter::none;
    o.max_restarts = 10;
    o.within = 1h;
    async::supervisor s(o);
    std::atomic<int> runs = 0;
    s.add("slow", [&](async::stop_token t) -> async::task<> {
        ++runs;
        if (runs.load() <= 3) {
            throw std::runtime_error("x");
        }
        co_await t.channel().receive();
    });
    async::stop_source src;
    auto run = async::spawn(s.run(src.token()));
    auto settle = [&](int want) {
        (void)test_wait::eventually([&] { return runs.load() >= want; });
        std::this_thread::sleep_for(5ms);
    };
    settle(1);
    EXPECT_EQ(runs.load(), 1);
    clock.advance(999ms);
    settle(2);
    EXPECT_EQ(runs.load(), 1);   // the first wait: 1 s
    clock.advance(1ms);
    settle(2);
    EXPECT_EQ(runs.load(), 2);
    clock.advance(2s);           // the second: 2 s
    settle(3);
    EXPECT_EQ(runs.load(), 3);
    clock.advance(4s);           // the third: 4 s
    settle(4);
    EXPECT_EQ(runs.load(), 4);
    src.request_stop();
    EXPECT_TRUE(run.wait().has_value());
    clock.uninstall();
    async::scheduler::stop();
}

TEST(Supervisor_Test, ATreeOfSupervisors) {
    Log log;
    std::atomic<int> leaf_runs = 0;
    auto inner_o = quick(async::restart_strategy::one_for_one);
    inner_o.max_restarts = 1;
    async::supervisor inner(inner_o);
    inner.add("leaf", [&](async::stop_token t) -> async::task<> {
        ++leaf_runs;
        if (leaf_runs.load() <= 4) {
            throw std::runtime_error("leaf");   // two in a row pass the inner limit: the subtree fails
        }
        co_await t.channel().receive();
    });
    async::supervisor root(quick(async::restart_strategy::one_for_one));
    root.add("inner", [inner](async::stop_token t) { return inner.run(t); });
    root.add("sibling", [&](async::stop_token t) { return waiter(t, log, "sibling"); });
    async::stop_source src;
    auto run = async::spawn(root.run(src.token()));
    (void)test_wait::eventually([&] { return leaf_runs.load() >= 5; });
    EXPECT_EQ(leaf_runs.load(), 5);           // the inner run restarted by the root
    EXPECT_EQ(log.count("sibling up"), 1u);
    src.request_stop();
    EXPECT_TRUE(run.wait().has_value());
    async::scheduler::stop();
}

TEST(Supervisor_Test, AddWhileRunningIsAnError) {
    static std::atomic<bool> up;
    up = false;
    async::supervisor s;
    s.add("w", [](async::stop_token t) -> async::task<> {
        up = true;
        co_await t.channel().receive();
    });
    async::stop_source src;
    auto run = async::spawn(s.run(src.token()));
    // running: its child started, waited for and not slept for (10 ms
    // before, which a run not yet started did not meet)
    ASSERT_TRUE(test_wait::eventually([] { return up.load(); }));
    EXPECT_THROW(s.add("x", [](async::stop_token) -> async::task<> { co_return; }), std::logic_error);
    src.request_stop();
    EXPECT_TRUE(run.wait().has_value());
    async::scheduler::stop();
}
