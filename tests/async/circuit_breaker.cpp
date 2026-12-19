//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace async = sgcl::async;

    struct Fail {
        sgcl::string message() const {
            return "down";
        }
    };

    sgcl::expected<int, Fail> ok(int v) {
        return v;
    }

    sgcl::expected<int, Fail> bad() {
        return sgcl::unexpected(Fail());
    }

    async::circuit_options small() {
        async::circuit_options o;
        o.window = 4;
        o.minimum_calls = 4;
        o.failure_rate = 0.5;
        o.open_for = 10s;
        o.half_open_calls = 2;
        return o;
    }
}

TEST(CircuitBreaker_Test, ClosedCallsGoThrough) {
    async::circuit_breaker b;
    EXPECT_EQ(b.state(), async::circuit_state::closed);
    EXPECT_TRUE(b.allows());
    auto r = b.call([] { return ok(7); });
    ASSERT_TRUE(r.has_value());
    ASSERT_TRUE(r->has_value());
    EXPECT_EQ(**r, 7);
    auto plain = b.call([] { return 3; });   // not an expected: a success
    ASSERT_TRUE(plain.has_value());
    EXPECT_EQ(*plain, 3);
    EXPECT_EQ(b.options().window, 100u);
}

TEST(CircuitBreaker_Test, BadOptions) {
    async::circuit_options o;
    o.window = 0;
    EXPECT_THROW(async::circuit_breaker{o}, std::invalid_argument);
    o.window = 1;
    o.half_open_calls = 0;
    EXPECT_THROW(async::circuit_breaker{o}, std::invalid_argument);
}

TEST(CircuitBreaker_Test, FailuresOpenItAfterTheMinimum) {
    async::manual_clock clock;
    clock.install();
    std::vector<async::circuit_state> changes;
    auto o = small();
    o.on_change = [&](async::circuit_state s) { changes.push_back(s); };
    async::circuit_breaker b(o);
    (void)b.call(bad);
    (void)b.call(bad);
    (void)b.call(bad);
    EXPECT_EQ(b.state(), async::circuit_state::closed);   // three calls: below the minimum
    (void)b.call([] { return ok(1); });
    EXPECT_EQ(b.state(), async::circuit_state::open);     // 3 of 4 failed
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes[0], async::circuit_state::open);
    // refused without a call
    int called = 0;
    auto r = b.call([&] { ++called; return ok(1); });
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error(), async::circuit_open());
    EXPECT_EQ(r.error().message(), "the circuit is open");
    EXPECT_EQ(called, 0);
    EXPECT_FALSE(b.allows());
    clock.uninstall();
}

TEST(CircuitBreaker_Test, TheWindowSlides) {
    async::manual_clock clock;
    clock.install();
    auto o = small();
    o.window = 4;
    o.failure_rate = 0.75;
    async::circuit_breaker b(o);
    (void)b.call(bad);
    (void)b.call(bad);
    (void)b.call([] { return ok(1); });
    (void)b.call([] { return ok(1); });   // 2 of 4
    EXPECT_EQ(b.state(), async::circuit_state::closed);
    (void)b.call(bad);                     // the first failure leaves the window: 2 of 4 still
    EXPECT_EQ(b.state(), async::circuit_state::closed);
    (void)b.call(bad);                     // the second leaves it: 2 of 4
    EXPECT_EQ(b.state(), async::circuit_state::closed);
    (void)b.call(bad);                     // 3 of 4: open
    EXPECT_EQ(b.state(), async::circuit_state::open);
    clock.uninstall();
}

TEST(CircuitBreaker_Test, HalfOpenTrialsCloseOrReopenIt) {
    async::manual_clock clock;
    clock.install();
    std::vector<async::circuit_state> changes;
    auto o = small();
    o.on_change = [&](async::circuit_state s) { changes.push_back(s); };
    async::circuit_breaker b(o);
    b.trip();
    EXPECT_EQ(b.state(), async::circuit_state::open);
    clock.advance(9s);
    EXPECT_FALSE(b.call([] { return ok(1); }).has_value());
    clock.advance(1s);
    EXPECT_TRUE(b.allows());
    // two trials: the first, then a third refused while they run
    auto first = b.call([&] {
        EXPECT_EQ(b.state(), async::circuit_state::half_open);
        auto inner = b.call([&] {
            auto refused = b.call([] { return ok(0); });   // a third: both trials taken
            EXPECT_FALSE(refused.has_value());
            return ok(2);
        });
        EXPECT_TRUE(inner.has_value());
        return ok(1);
    });
    EXPECT_TRUE(first.has_value());
    EXPECT_EQ(b.state(), async::circuit_state::closed);
    // open again, then a trial that fails
    b.trip();
    clock.advance(10s);
    (void)b.call(bad);
    EXPECT_EQ(b.state(), async::circuit_state::open);
    EXPECT_FALSE(b.allows());
    std::vector<async::circuit_state> want = {async::circuit_state::open, async::circuit_state::half_open, async::circuit_state::closed,
                                              async::circuit_state::open, async::circuit_state::half_open, async::circuit_state::open};
    EXPECT_EQ(changes, want);
    clock.uninstall();
}

TEST(CircuitBreaker_Test, SlowCallsOpenIt) {
    async::manual_clock clock;
    clock.install();
    auto o = small();
    o.failure_rate = 1.0;
    o.slow_call = 100ms;
    o.slow_rate = 0.5;
    async::circuit_breaker b(o);
    for (int i = 0; i < 2; ++i) {
        (void)b.call([&] { clock.advance(200ms); return ok(1); });
    }
    (void)b.call([] { return ok(1); });
    EXPECT_EQ(b.state(), async::circuit_state::closed);
    (void)b.call([] { return ok(1); });   // 2 slow of 4
    EXPECT_EQ(b.state(), async::circuit_state::open);
    clock.uninstall();
}

TEST(CircuitBreaker_Test, AnExceptionIsAFailureAndComesOut) {
    async::manual_clock clock;
    clock.install();
    auto o = small();
    o.minimum_calls = 2;
    o.window = 2;
    async::circuit_breaker b(o);
    EXPECT_THROW((void)b.call([]() -> int { throw std::runtime_error("x"); }), std::runtime_error);
    EXPECT_THROW((void)b.call([]() -> int { throw std::runtime_error("x"); }), std::runtime_error);
    EXPECT_EQ(b.state(), async::circuit_state::open);
    clock.uninstall();
}

TEST(CircuitBreaker_Test, APredicateSaysWhatFails) {
    async::manual_clock clock;
    clock.install();
    auto o = small();
    o.minimum_calls = 2;
    o.window = 2;
    async::circuit_breaker b(o);
    auto is_5xx = [](int status) { return status >= 500; };
    (void)b.call([] { return 503; }, is_5xx);
    (void)b.call([] { return 200; }, is_5xx);
    EXPECT_EQ(b.state(), async::circuit_state::open);   // 1 of 2 = the rate
    clock.uninstall();
}

TEST(CircuitBreaker_Test, ACoroutineCall) {
    async::circuit_breaker b(small());
    auto t = b.call([]() -> async::task<sgcl::expected<int, Fail>> {
        co_await async::yield();
        co_return 5;
    });
    auto r = t.wait();
    ASSERT_TRUE(r.has_value());
    ASSERT_TRUE(r->has_value());
    EXPECT_EQ(**r, 5);
    b.trip();
    auto refused = b.call([]() -> async::task<int> { co_return 1; }).wait();
    EXPECT_FALSE(refused.has_value());
    async::scheduler::stop();
}

TEST(CircuitBreaker_Test, AnOutcomeOfAnEarlierStateIsNotCounted) {
    async::manual_clock clock;
    clock.install();
    auto o = small();
    o.minimum_calls = 1;
    o.window = 1;
    async::circuit_breaker b(o);
    // a call let through while closed ends after a reset: its failure is not counted
    (void)b.call([&] {
        b.reset();
        return bad();
    });
    EXPECT_EQ(b.state(), async::circuit_state::closed);
    clock.uninstall();
}

TEST(CircuitBreaker_Test, WithRetry) {
    async::manual_clock clock;
    clock.install();
    auto o = small();
    o.minimum_calls = 2;
    o.window = 2;
    async::circuit_breaker b(o);
    async::retry_policy p;
    p.attempts = 10;
    p.initial = sgcl::duration::zero();
    int calls = 0;
    // retried while the service fails, given up at once when the circuit opens
    auto r = async::retry([&] { return b.call([&] { ++calls; return bad(); }); }, p,
                          [](const auto& r) { return r && !*r; }).wait();
    EXPECT_FALSE(r.has_value());   // refused
    EXPECT_EQ(calls, 2);
    clock.uninstall();
}

TEST(CircuitBreaker_Test, ManyThreadsAtOnce) {
    auto o = small();
    o.window = 50;
    o.minimum_calls = 50;
    o.failure_rate = 0.9;
    async::circuit_breaker b(o);
    std::atomic<int> refused = 0;
    std::vector<std::thread> ts;
    for (int i = 0; i < 8; ++i) {
        ts.emplace_back([&, i] {
            async::circuit_breaker mine = b;
            for (int k = 0; k < 2000; ++k) {
                auto r = mine.call([&] { return (k + i) % 4 == 0 ? bad() : ok(k); });
                if (!r) {
                    ++refused;
                }
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(b.state(), async::circuit_state::closed);   // a quarter fails: below 0.9
    EXPECT_EQ(refused.load(), 0);
}

namespace {
    // What the hook of a trial's taking does once, under the look of the
    // call that reached the half-open state first: another trial fails and
    // opens the circuit, the clock passes open_for, and a third call moves
    // it to half-open again and takes one of the new period's two trials
    async::circuit_breaker* meddled = nullptr;
    async::manual_clock* meddled_clock = nullptr;
    std::atomic<bool> meddling = false;

    void meddle() {
        if (meddling.exchange(true)) {
            return;   // the hook of the meddling calls themselves
        }
        (void)meddled->call(bad);
        meddled_clock->advance(10s);
        (void)meddled->call([] { return ok(3); });
    }
}

// A call that read the half-open state, then took its trial after the
// period it read had ended and a new one begun: its trial counts in the
// new period, where it runs, or it looks again. A count apart from the
// generation took the new period's trial and refused the call: the new
// period left with its trials full and none in flight, every call refused
// for good (audit async 6)
TEST(CircuitBreaker_Test, ATrialTakenLateCountsInItsOwnPeriod) {
    async::manual_clock clock;
    clock.install();
    async::circuit_breaker b(small());   // two trials
    b.trip();
    clock.advance(10s);
    meddled = &b;
    meddled_clock = &clock;
    meddling = false;
    sgcl::async::detail::breaker_trial_test_hook.store(&meddle);
    auto r = b.call([] { return ok(2); });
    sgcl::async::detail::breaker_trial_test_hook.store(nullptr);
    meddled = nullptr;
    meddled_clock = nullptr;
    EXPECT_TRUE(meddling.load());
    ASSERT_TRUE(r.has_value());   // let through: the new period's second trial
    EXPECT_EQ(b.state(), async::circuit_state::closed);   // both trials of the new period succeeded
    EXPECT_TRUE(b.allows());
    clock.uninstall();
}

// A predicate that throws in a coroutine call: a failure, counted, as in
// the plain call. Uncounted, the half-open state's trial stayed taken with
// nothing to record it, and every call was refused for good
TEST(CircuitBreaker_Test, APredicateThatThrowsInACoroutineCallIsAFailure) {
    async::manual_clock clock;
    clock.install();
    auto o = small();
    o.half_open_calls = 1;
    async::circuit_breaker b(o);
    b.trip();
    clock.advance(10s);
    auto t = b.call([]() -> async::task<int> { co_return 1; }, [](int) -> bool { throw std::runtime_error("judge"); });
    EXPECT_THROW((void)t.wait(), std::runtime_error);
    EXPECT_EQ(b.state(), async::circuit_state::open);   // the trial failed: open again
    clock.advance(10s);
    EXPECT_TRUE(b.allows());
    auto again = b.call([] { return ok(4); });
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(b.state(), async::circuit_state::closed);
    clock.uninstall();
    async::scheduler::stop();
}

// The trials of the half-open state: at most 16777215 (they share a word
// with the generation)
TEST(CircuitBreaker_Test, TheTrialsHaveALimit) {
    async::circuit_options o;
    o.half_open_calls = 16777215;
    async::circuit_breaker b(o);
    EXPECT_EQ(b.options().half_open_calls, 16777215u);
    o.half_open_calls = 16777216;
    EXPECT_THROW(async::circuit_breaker{o}, std::invalid_argument);
    o.half_open_calls = SIZE_MAX;
    EXPECT_THROW(async::circuit_breaker{o}, std::invalid_argument);
}

// on_change throws when a call changes the state: it comes out of the call,
// and the breaker goes on. Not a test of audit async 12: the old catch's
// second count of the call fell in the generation the change had ended and
// was dropped, so it showed nowhere; this covers the throw and what follows
TEST(CircuitBreaker_Test, AnOnChangeThatThrowsComesOutOfTheCall) {
    async::manual_clock clock;
    clock.install();
    auto o = small();
    o.window = 1;
    o.minimum_calls = 1;
    o.on_change = [](async::circuit_state s) {
        if (s == async::circuit_state::open) {
            throw std::runtime_error("told");
        }
    };
    async::circuit_breaker b(o);
    EXPECT_THROW((void)b.call(bad), std::runtime_error);
    EXPECT_EQ(b.state(), async::circuit_state::open);
    clock.advance(10s);
    auto r = b.call([] { return ok(5); });   // the trials: one of two
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(b.state(), async::circuit_state::half_open);
    clock.uninstall();
}
