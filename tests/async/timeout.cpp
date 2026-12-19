//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <src/async/timer_state.h>   // timers_instance().shard_sizes()

using namespace sgcl::async;

#include <algorithm>
#include <atomic>
#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
    // The won races' timers swept, shard by shard: each shard below
    // max(66, 2 x what it held before + 3). A shard sweeps its cancelled
    // once they outnumber its live timers past 64 (timer.h: _push), and its
    // live ones are what it held before at most (other tests' deadlines an
    // hour away, which a run of the whole program leaves behind: the fixed
    // bound of 64 failed there, at 65 to 100) and the one race in flight
    void expect_swept(const std::vector<size_t>& before) {
        auto after = sgcl::async::detail::timers_instance().shard_sizes();
        for (size_t i = 0; i < after.size(); ++i) {
            EXPECT_LE(after[i], std::max<size_t>(66, 2 * before[i] + 3)) << "shard " << i << ", before " << before[i];
        }
    }
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    using test_wait::eventually;

    // The races of these tests are not decided by the clock (RULES,
    // tests under load): a deadline that must not fire is an hour away
    // (Never), and a task that must lose to a deadline of milliseconds
    // takes a minute (Long), or until its source stops it. A 5 ms task
    // against 200 ms and a 500 ms one against 20 ms were races a stalled
    // timer thread or worker could lose (the thread sanitizer stops the
    // whole process for 65 to 100 ms now and then). A loser that the
    // deadline failed to beat ends the test a minute late on its wrong
    // answer, not never
    constexpr auto Never = 1h;
    constexpr int Long = 60'000;

    task<int> number(int n, int ms) {
        co_await sgcl::async::sleep(std::chrono::milliseconds(ms));
        co_return n;
    }

    task<std::string> text_task(int ms) {
        co_await sgcl::async::sleep(std::chrono::milliseconds(ms));
        co_return "text";
    }

    task<> nothing(int ms, sgcl::atomic<int>& finished) {
        co_await sgcl::async::sleep(std::chrono::milliseconds(ms));
        ++finished;
    }

    task<int> failing() {
        throw std::runtime_error("failing");
        co_return 0;
    }

    // A task that works until told to stop: how it ended is its result
    task<std::string> obedient(sgcl::async::stop_token tok, int ms) {
        size_t which = co_await sgcl::async::select(
            tok.on_stop([] {}),
            sgcl::async::timeout(std::chrono::milliseconds(ms), [] {}));
        co_return which == 0 ? "stopped" : "finished";
    }

    task<std::string> obedient_into(sgcl::async::stop_token tok, int ms, sgcl::atomic<int>& stopped) {
        auto how = co_await obedient(tok, ms);
        if (how == "stopped") {
            ++stopped;
        }
        co_return how;
    }

    // A task of nothing that works until told to stop: counted when it ends, however it ended
    task<> obedient_nothing(sgcl::async::stop_token tok, int ms, sgcl::atomic<int>& finished) {
        co_await obedient(tok, ms);
        ++finished;
    }
}

TEST(Timeout_Tests, ATaskThatFinishesInTime) {
    auto r = sgcl::async::with_timeout(number(7, 5), Never).wait();    // join starts the timeout, which starts the task
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(*r, 7);
    auto s = sgcl::async::with_timeout(sgcl::async::spawn(text_task(5)), Never).wait();   // a task spawned already
    ASSERT_TRUE(s.has_value());
    EXPECT_EQ(*s, "text");
    sgcl::atomic<int> finished = {0};
    EXPECT_TRUE(sgcl::async::with_timeout(nothing(5, finished), Never).wait());   // a task of nothing: whether it finished
    EXPECT_EQ(finished.load(), 1);
    // from a task
    auto t = sgcl::async::spawn([]() -> task<int> {
        auto r = co_await sgcl::async::with_timeout(number(8, 2), Never);
        co_return r ? *r : -1;
    }());
    EXPECT_EQ(t.wait(), 8);
    sgcl::async::scheduler::stop();
}

TEST(Timeout_Tests, ATaskThatDoesNot) {
    // "the deadline, not the task" seen directly, not against the clock
    // (RULES, tests under load; the bound was 150 ms): the task of a
    // second has not finished when the timeout answers. A stall of the
    // machine of most of that second would be needed to see it finished
    auto t0 = Clock::now();
    sgcl::atomic<int> numbered = {0};
    auto r = sgcl::async::with_timeout([](sgcl::atomic<int>& done) -> task<int> {
        co_await sgcl::async::sleep(1000ms);
        ++done;
        co_return 7;
    }(numbered), 20ms).wait();
    EXPECT_FALSE(r.has_value());
    EXPECT_GE(Clock::now() - t0, 20ms);                    // not before the deadline
    EXPECT_EQ(numbered.load(), 0);                         // the deadline, not the task
    sgcl::atomic<int> finished = {0};
    EXPECT_FALSE(sgcl::async::with_timeout(nothing(1000, finished), 20ms).wait());
    EXPECT_EQ(finished.load(), 0);                         // the loser runs on, unseen
    // and finishes on its own: waited for, 30 s a net
    for (auto start = Clock::now(); (finished.load() == 0 || numbered.load() == 0) && Clock::now() - start < 30s;) {
        std::this_thread::sleep_for(5ms);
    }
    EXPECT_EQ(finished.load(), 1);
    EXPECT_EQ(numbered.load(), 1);
    sgcl::async::scheduler::stop();
}

TEST(Timeout_Tests, TheLoserIsStoppedThroughItsSource) {
    sgcl::atomic<int> stopped = {0};
    sgcl::async::stop_source src;
    // the task's own end a minute away: the answer is the timeout's, and
    // the task left by the stop and not by its end (the bound of 400 ms
    // on the answer's time before)
    auto r = sgcl::async::with_timeout(obedient_into(src.token(), Long, stopped), 20ms, src).wait();
    EXPECT_FALSE(r.has_value());
    EXPECT_TRUE(src.stop_requested());                     // the timeout stopped the source
    EXPECT_TRUE(eventually([&] { return stopped.load() == 1; }));   // the task saw it and left
    // in time: the source untouched
    sgcl::async::stop_source src2;
    auto s = sgcl::async::with_timeout(obedient(src2.token(), 5), Never, src2).wait();
    ASSERT_TRUE(s.has_value());
    EXPECT_EQ(*s, "finished");
    EXPECT_FALSE(src2.stop_requested());
    // a child source under the caller's token: the way to write it
    sgcl::async::stop_source parent;
    sgcl::async::stop_source child(parent.token());
    EXPECT_FALSE(sgcl::async::with_timeout(obedient(child.token(), Long), 20ms, child).wait().has_value());
    EXPECT_TRUE(child.stop_requested());
    EXPECT_FALSE(parent.stop_requested());
    sgcl::async::scheduler::stop();
}

TEST(Timeout_Tests, WithTimeoutGivesTimedOut) {
    EXPECT_EQ(sgcl::async::with_timeout(number(3, 5), Never).result(), 3);
    auto lost = sgcl::async::with_timeout(number(3, Long), 20ms).wait();
    ASSERT_FALSE(lost);   // before error(): of a value it throws, and it is noexcept
    EXPECT_EQ(lost.error(), sgcl::async::timed_out());
    auto late = sgcl::async::with_timeout(text_task(Long), 20ms).wait();
    ASSERT_FALSE(late);                                    // an error, not an exception (DESIGN 220)
    EXPECT_EQ(late.error().message(), "timed out");
    // the task's own exception comes through
    EXPECT_THROW(sgcl::async::with_timeout(failing(), Never).wait(), std::runtime_error);
    EXPECT_THROW(sgcl::async::with_timeout(failing(), Never).wait(), std::runtime_error);
    // with the loser stopped
    sgcl::async::stop_source src;
    auto lost2 = sgcl::async::with_timeout(obedient(src.token(), Long), 20ms, src).wait();
    ASSERT_FALSE(lost2);
    EXPECT_EQ(lost2.error(), sgcl::async::timed_out());
    EXPECT_TRUE(src.stop_requested());
    // a task of nothing
    sgcl::atomic<int> finished = {0};
    sgcl::async::with_timeout(nothing(5, finished), Never).wait();
    EXPECT_EQ(finished.load(), 1);
    // the loser stopped through its source and waited for: a task left sleeping past the
    // test would write to `finished`, a word of this stack, from a later test
    sgcl::async::stop_source src2;
    auto lost3 = sgcl::async::with_timeout(obedient_nothing(src2.token(), Long, finished), 20ms, src2).wait();
    ASSERT_FALSE(lost3);
    EXPECT_EQ(lost3.error(), sgcl::async::timed_out());
    EXPECT_TRUE(src2.stop_requested());
    EXPECT_TRUE(eventually([&] { return finished.load() == 2; }));
    sgcl::async::scheduler::stop();
}

// The deadline as a point of the module's clock, as Go's WithDeadline
// takes it, beside with_timeout's time; and a source stopped at a point
TEST(Timeout_Tests, ADeadlineAtAPoint) {
    auto t0 = Clock::now();
    auto lost = sgcl::async::with_deadline(number(3, Long), sgcl::clock::now() + 20ms).wait();
    ASSERT_FALSE(lost);
    EXPECT_EQ(lost.error(), sgcl::async::timed_out());
    EXPECT_GE(Clock::now() - t0, 20ms);
    EXPECT_EQ(sgcl::async::with_deadline(number(4, 5), sgcl::clock::now() + Never).result(), 4);
    sgcl::async::stop_source loser;
    auto lost2 = sgcl::async::with_deadline(obedient(loser.token(), Long), sgcl::clock::now() + 20ms, loser).wait();
    ASSERT_FALSE(lost2);
    EXPECT_EQ(lost2.error(), sgcl::async::timed_out());
    EXPECT_TRUE(loser.token().stop_requested());
    auto lost3 = sgcl::async::with_deadline(number(1, Long), sgcl::clock::now() - 1s).wait();   // a point past: at once
    ASSERT_FALSE(lost3);
    EXPECT_EQ(lost3.error(), sgcl::async::timed_out());
    sgcl::async::stop_source at;
    at.stop_at(sgcl::clock::now() + 20ms);
    auto lost4 = sgcl::async::with_deadline(number(3, Long), at.token()).wait();
    ASSERT_FALSE(lost4);
    EXPECT_EQ(lost4.error(), sgcl::async::stopped());
    EXPECT_TRUE(at.token().stop_requested());
    sgcl::async::scheduler::stop();
}

TEST(Timeout_Tests, ATokenAsTheDeadline) {
    sgcl::async::stop_source src;
    auto t0 = Clock::now();                                // before the deadline is set: it counts from its own call (after t0, it measured 19.99 ms once)
    src.stop_after(20ms);                                  // the deadline on the source
    auto late = sgcl::async::with_deadline(number(3, Long), src.token()).wait();
    ASSERT_FALSE(late);
    EXPECT_EQ(late.error(), sgcl::async::stopped());       // the deadline's answer, the task's a minute away (a bound of 400 ms before)
    EXPECT_GE(Clock::now() - t0, 20ms);
    // the task given the same token stops itself: the stop ends the race
    // and the task at once, so either may come first, the race's stopped
    // or the task's own answer (a value; its error() threw
    // bad_variant_access here about once in a hundred runs)
    sgcl::async::stop_source src2;
    src2.stop_after(20ms);
    auto self = sgcl::async::with_deadline(obedient(src2.token(), Long), src2.token()).wait();
    if (self) {
        EXPECT_EQ(*self, "stopped");
    } else {
        EXPECT_EQ(self.error(), sgcl::async::stopped());
    }
    // in time
    sgcl::async::stop_source src3;
    src3.stop_after(Never);
    auto in_time = sgcl::async::with_deadline(number(4, 5), src3.token()).wait();
    ASSERT_TRUE(in_time) << in_time.error().message();   // before the value: a conversion of an error throws
    EXPECT_EQ(*in_time, 4);
    // a stop by hand, from another thread
    sgcl::async::stop_source src4;
    std::thread stopper([&] { std::this_thread::sleep_for(20ms); src4.request_stop(); });
    auto by_hand = sgcl::async::with_deadline(number(3, Long), src4.token()).wait();
    ASSERT_FALSE(by_hand);
    EXPECT_EQ(by_hand.error().message(), "stopped");        // a stop, not a timeout: the library cannot tell a deadline from a hand
    stopper.join();
    // an empty token: no deadline
    auto no_deadline = sgcl::async::with_deadline(number(5, 5), sgcl::async::stop_token()).wait();
    ASSERT_TRUE(no_deadline);
    EXPECT_EQ(*no_deadline, 5);
    sgcl::async::scheduler::stop();
}

TEST(Timeout_Tests, ATimeoutOfZero) {
    EXPECT_FALSE(sgcl::async::with_timeout(number(1, Long), 0ms).wait().has_value());   // the task needs a minute: the deadline is first
    auto t = sgcl::async::spawn(number(2, 0));
    t.wait();                                                             // done already
    auto r = sgcl::async::with_timeout(std::move(t), 0ms).wait();                     // a result that is there is a result
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(*r, 2);
    auto lost = sgcl::async::with_timeout(number(1, Long), 0ms).wait();
    ASSERT_FALSE(lost);
    EXPECT_EQ(lost.error(), sgcl::async::timed_out());
    sgcl::async::scheduler::stop();
}

TEST(Timeout_Tests, ManyAtOnce) {
    // a thousand timeouts at once, half of them met, half not. Neither
    // half is a race with the clock: the met half's deadline is an hour
    // away (Never), the lost half's task a minute (Long), stopped at its
    // deadline. Under the thread sanitizer the whole process stops for 65
    // to 100 ms now and then (a program with no sgcl in it does too, every
    // two million or so synchronisations): a stop between the timer's
    // arming and the task's first step passed a 50 ms deadline for a task
    // of 1 ms once in thirty runs, and the 300 ms of later only made it
    // rarer
    sgcl::atomic<int> met = {0}, missed = {0}, stopped = {0};
    sgcl::async::task_group g;
    for (int i = 0; i < 1000; ++i) {
        g.go([](int i, sgcl::atomic<int>& met, sgcl::atomic<int>& missed, sgcl::atomic<int>& stopped) -> task<> {
            sgcl::async::stop_source src;
            auto r = co_await sgcl::async::with_timeout(obedient_into(src.token(), i % 2 ? 1 : Long, stopped), i % 2 ? sgcl::duration(Never) : sgcl::duration(20ms), src);
            if (r) {
                ++met;
            } else {
                ++missed;
            }
        }(i, met, missed, stopped));
    }
    g.wait();
    EXPECT_EQ(met.load(), 500);
    EXPECT_EQ(missed.load(), 500);
    EXPECT_TRUE(eventually([&] { return stopped.load() == 500; })) << stopped.load();   // every loser saw its stop
    sgcl::async::scheduler::stop();
    sgcl::collector::force_collect(true);                  // the thousand frames and their timers reclaimed: once dodged an exit hang under TSan, not seen since the tests stopped leaving tasks behind
}


TEST(Timeout_Tests, AWonRaceCancelsItsTimer) {
    const auto before = sgcl::async::detail::timers_instance().shard_sizes();
    // a race the task wins leaves no timer behind: cancelled, and swept
    // out of the heap once the cancelled are half of it
    auto t = sgcl::async::spawn([]() -> task<> {
        for (int i = 0; i < 5000; ++i) {
            auto r = co_await sgcl::async::with_timeout([](int v) -> task<int> { co_return v; }(i), 1h);
            EXPECT_TRUE(r);   // a coroutine: no ASSERT (its return); the value read only when there
            if (r) {
                EXPECT_EQ(*r, i);
            }
        }
    }());
    t.wait();
    expect_swept(before);
    sgcl::async::scheduler::stop();
}

namespace {
    // A task whose result is an expected itself (an io operation's)
    task<expected<int, std::string>> fallible(int n, int ms) {
        co_await sgcl::async::sleep(std::chrono::milliseconds(ms));
        if (n < 0) {
            co_return unexpected(std::string("negative"));
        }
        co_return n;
    }
}

// A race over a task of an expected: the outer expected's value is the
// task's expected whole, its value or its error; timed_out or stopped the
// outer error. It did not compile: the task's expected was taken as a
// conversion of the outer one, which no constructor makes
TEST(Timeout_Tests, ARaceOverATaskOfAnExpected) {
    auto ok = sgcl::async::with_timeout(fallible(5, 2), Never).wait();
    ASSERT_TRUE(ok.has_value());
    ASSERT_TRUE(ok->has_value());
    EXPECT_EQ(**ok, 5);
    auto failed = sgcl::async::with_timeout(fallible(-1, 2), Never).wait();
    ASSERT_TRUE(failed.has_value());     // the race won by the task
    ASSERT_FALSE(failed->has_value());   // whose own result is its error
    EXPECT_EQ(failed->error(), "negative");
    auto late = sgcl::async::with_timeout(fallible(5, Long), 20ms).wait();
    EXPECT_FALSE(late.has_value());      // timed_out
    sgcl::async::stop_source src;
    auto token_ok = sgcl::async::with_deadline(fallible(6, 2), src.token()).wait();
    ASSERT_TRUE(token_ok.has_value() && token_ok->has_value());
    EXPECT_EQ(**token_ok, 6);
    auto no_token = sgcl::async::with_deadline(fallible(7, 2), sgcl::async::stop_token()).wait();
    ASSERT_TRUE(no_token.has_value() && no_token->has_value());
    EXPECT_EQ(**no_token, 7);
    sgcl::async::scheduler::stop();
}

namespace {
    // The start of a worker's thread refused, as std::thread refuses one
    // (the scheduler's test hook)
    bool refuse_thread(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }

}

// A race won by a task that ends on an executor's thread, the workers
// stopped, while the race's own task (run by hand) has no executor: its
// wake cannot start the workers. The race's call into it is noexcept: the
// task is not lost, and runs when the workers next start
TEST(Timeout_Tests, ARaceWonWhereTheWorkersCannotStartLosesNoAwaiter) {
    sgcl::async::scheduler::stop();
    sgcl::async::executor ex;
    auto t = ex.spawn([]() -> task<int> { co_return 6; }());   // queued on ex, run by its poll
    auto race = sgcl::async::with_timeout(std::move(t), 1h);
    race.resume();                                             // by hand: the race armed, its call installed
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_thread);
    EXPECT_EQ(ex.poll(), 1u);                                  // the task runs here, wins, and makes the race ready
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_FALSE(race.done());
    (void)sgcl::async::scheduler::workers();
    ASSERT_TRUE(eventually([&] { return race.done(); }));
    ASSERT_TRUE(race.result().has_value());
    EXPECT_EQ(*race.result(), 6);
    sgcl::async::scheduler::stop();
}
