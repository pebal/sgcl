//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <src/async/timer_state.h>   // timers_instance().shard_sizes()

using namespace sgcl::async;

#include <atomic>
#include <chrono>
#include <system_error>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;

    template<class C>
    concept closable = requires(const C& c) { c.close(); };

    template<class C>
    concept sendable = requires(const C& c) { c.try_send(); c.send(); };

    // A function that only listens takes the receiving end
    bool stopped_now(sgcl::async::receive_channel<void> stop) {
        return stop.closed();
    }
}

// The token's channel is the receiving end of the stop's channel: the
// program may wait on it and select on it, but not close it or send on
// it, which would read as a stop that stopped nothing (the children, the
// deadline)
TEST(StopToken_Test, TheTokensChannelOnlyReceives) {
    sgcl::async::stop_source src;
    auto stop = src.token().channel();
    static_assert(std::is_same_v<decltype(stop), sgcl::async::stop_channel>);
    static_assert(!closable<decltype(stop)>);
    static_assert(!sendable<decltype(stop)>);
    static_assert(sgcl::req::handle<sgcl::async::stop_channel>);
    static_assert(!std::is_convertible_v<sgcl::async::stop_channel, sgcl::async::receive_channel<void>>);   // the unheld handle only by name
    static_assert(!closable<sgcl::async::receive_channel<void>> && !sendable<sgcl::async::receive_channel<void>>);
    static_assert(closable<sgcl::async::channel<void>> && sendable<sgcl::async::channel<void>>);
    static_assert(sgcl::req::handle<sgcl::async::receive_channel<int>> && sgcl::req::handle<sgcl::async::receive_channel<void>>);
    sgcl::async::stop_source child(src.token());
    EXPECT_FALSE(stop.closed());
    EXPECT_FALSE(stop.try_receive());
    EXPECT_FALSE(stopped_now(static_cast<sgcl::async::receive_channel<void>>(stop)));
    EXPECT_TRUE(stop == src.token().channel());   // the same channel, the stop's
    src.request_stop();
    EXPECT_TRUE(stop.closed());
    EXPECT_TRUE(stopped_now(static_cast<sgcl::async::receive_channel<void>>(stop)));
    EXPECT_FALSE(stop.receive().wait());           // closed: at once, nothing
    EXPECT_TRUE(child.stop_requested());
    sgcl::async::channel<void> own(1);             // a channel converts to its receiving end
    EXPECT_FALSE(stopped_now(own));
    sgcl::async::receive_channel<void> end = own;
    EXPECT_TRUE(end == own);
    EXPECT_TRUE(own.try_send());
    EXPECT_TRUE(end.try_receive());
    sgcl::async::channel<int> numbers(2);
    sgcl::async::receive_channel<int> in = numbers;
    numbers.try_send(1);
    numbers.try_send(2);
    numbers.close();
    int sum = 0;
    for (int v : in) {
        sum += v;
    }
    EXPECT_EQ(sum, 3);
    EXPECT_EQ(in.capacity(), 2u);
    EXPECT_TRUE(in.empty());
}

TEST(StopToken_Test, ATokenIsACaseOfASelect) {
    sgcl::async::stop_source src;
    sgcl::async::stop_token tok = src.token();
    EXPECT_TRUE(tok.stop_possible());
    EXPECT_FALSE(tok.stop_requested());
    sgcl::async::channel<int> jobs(4);
    auto t = sgcl::async::spawn([](sgcl::async::channel<int>& jobs, sgcl::async::stop_token tok) -> sgcl::async::task<int> {
        int n = 0;
        bool running = true;
        while (running) {
            co_await sgcl::async::select(jobs.on_receive([&](int) { ++n; }), tok.on_stop([&] { running = false; }));
        }
        co_return n;
    }(jobs, tok));
    jobs.send(1).wait();
    jobs.send(2).wait();
    // both taken before the stop, waited for and not slept for (20 ms
    // before): with a job and the stop both ready the select may serve
    // either
    ASSERT_TRUE(test_wait::eventually([&] { return jobs.empty(); }));
    src.request_stop();
    EXPECT_EQ(t.wait(), 2);
    EXPECT_TRUE(tok.stop_requested());
    EXPECT_TRUE(src.stop_requested());
    // a thread's select on the token, already stopped: served at once
    bool stopped = false;
    EXPECT_EQ(sgcl::async::select(jobs.on_receive([](int) {}), tok.on_stop([&] { stopped = true; })).wait(), 1u);
    EXPECT_TRUE(stopped);
    sgcl::async::scheduler::stop();
}

TEST(StopToken_Test, ADeadlineIsATimerThatStops) {
    sgcl::async::stop_source src;
    auto t0 = Clock::now();                                // before the timer is armed: its deadline counts from a later moment
    src.stop_after(20ms);
    sgcl::async::stop_source child(src.token());                  // stopped by the parent's deadline too
    sgcl::async::select(src.token().on_stop([] {})).wait();
    EXPECT_GE(Clock::now() - t0, 20ms);
    EXPECT_TRUE(src.stop_requested());                     // requested before the case was served, not after
    EXPECT_TRUE(test_wait::eventually([&] { return child.stop_requested(); }));   // the children after the parent (Go's order): a moment later on the timer's thread
    sgcl::async::scheduler::stop();
}

TEST(StopToken_Test, AwaitingTheStop) {
    sgcl::async::stop_source src;
    auto w = sgcl::async::spawn([](sgcl::async::stop_token tok) -> sgcl::async::task<int> {
        co_await tok.stopped();
        co_return 7;
    }(src.token()));
    std::this_thread::sleep_for(10ms);
    src.request_stop();
    EXPECT_EQ(w.wait(), 7);
    sgcl::async::scheduler::stop();
}

TEST(StopToken_Test, ChildrenStopWithTheParent) {
    sgcl::async::stop_source parent;
    sgcl::async::stop_source child(parent.token());
    sgcl::async::stop_source grandchild(child.token());
    sgcl::async::stop_source sibling(parent.token());
    sibling.request_stop();                          // a child on its own: the parent unaffected
    EXPECT_TRUE(sibling.stop_requested());
    EXPECT_FALSE(parent.stop_requested());
    EXPECT_FALSE(child.stop_requested());
    parent.request_stop();
    EXPECT_TRUE(child.stop_requested());
    EXPECT_TRUE(grandchild.stop_requested());
    sgcl::async::stop_source late(parent.token());          // made after the stop: stopped at once
    EXPECT_TRUE(late.stop_requested());
    sgcl::async::stop_token none;
    EXPECT_FALSE(none.stop_possible());
    EXPECT_FALSE(none.stop_requested());
}

namespace {
    // The start of a worker's thread refused, as std::thread refuses one
    // (the scheduler's test hook)
    bool refuse_thread(unsigned) noexcept {
        return true;   // refused: the start throws what std::thread throws
    }

    sgcl::async::task<> count_the_stop(sgcl::async::stop_token t, std::atomic<int>* ended) {
        co_await t.stopped();
        ended->fetch_add(1);
    }
}

// DESIGN 1070 D1: a stop whose wakes cannot start the workers (the workers
// stopped, their start refused) still stops every child: a task waits on
// the parent and one on each of three children; the request throws once,
// every child reads stopped, and once the workers run every task ends. On
// the old code the first throw (the parent's own signal) ended the stop
// before any child: the children read not stopped and their tasks never
// ended
TEST(StopToken_Test, AStopWhoseWakesCannotStartTheWorkersStopsEveryChild) {
    sgcl::async::stop_source parent;
    sgcl::async::stop_source c1(parent.token());
    sgcl::async::stop_source c2(parent.token());
    sgcl::async::stop_source c3(parent.token());
    std::atomic<int> ended = {0};
    sgcl::async::go(count_the_stop(parent.token(), &ended));
    sgcl::async::go(count_the_stop(c1.token(), &ended));
    sgcl::async::go(count_the_stop(c2.token(), &ended));
    sgcl::async::go(count_the_stop(c3.token(), &ended));
    sgcl::async::detail::wait_for_idle_workers();            // the four tasks waiting
    sgcl::async::scheduler::stop();
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_thread);
    int threw = 0;
    try {
        parent.request_stop();
    } catch (const std::system_error&) {
        ++threw;
    }
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(threw, 1);                                     // the first error, rethrown once
    EXPECT_TRUE(parent.stop_requested());
    EXPECT_TRUE(c1.stop_requested());
    EXPECT_TRUE(c2.stop_requested());
    EXPECT_TRUE(c3.stop_requested());
    EXPECT_EQ(ended.load(), 0);                              // the workers still stopped
    (void)sgcl::async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return ended.load() == 4; })) << ended.load() << " of 4 tasks ended";
    c1.request_stop();   // on the old code: the tasks let go of before the test's end
    c2.request_stop();
    c3.request_stop();
    EXPECT_TRUE(test_wait::eventually([&] { return ended.load() == 4; }));
    sgcl::async::scheduler::stop();
}

TEST(StopToken_Test, ChildrenGoneAreNoBurden) {
    sgcl::async::stop_source parent;
    for (int i = 0; i < 1000; ++i) {
        sgcl::async::stop_source child(parent.token());     // each registered, each gone
    }
    sgcl::collector::force_collect(true);
    parent.request_stop();                           // the weak entries: nothing to stop
    EXPECT_TRUE(parent.stop_requested());
}

// A stop by hand cancels the deadline (Go's cancel() stops the timer of a
// WithDeadline): the timer swept out of its heap with the other cancelled
// ones, and the source's state no longer held by it, where it used to stay
// until the deadline (an hour here; for ever with stop_after(forever))
TEST(StopToken_Test, AStopByHandCancelsTheDeadline) {
    const auto before = sgcl::async::detail::timers_instance().shard_sizes();
    for (int i = 0; i < 5000; ++i) {
        sgcl::async::stop_source src;
        src.stop_after(1h);
        src.request_stop();
    }
    auto after = sgcl::async::detail::timers_instance().shard_sizes();
    for (size_t i = 0; i < after.size(); ++i) {   // a shard sweeps its cancelled once they outnumber its live timers past 64 (timeout.cpp: expect_swept)
        EXPECT_LE(after[i], std::max<size_t>(66, 2 * before[i] + 3)) << "shard " << i << ", before " << before[i];
    }
    const size_t live = live_objects_named("StopState");
    off_frame([] {
        sgcl::async::stop_source src;
        src.stop_after(1h);
        src.stop_at(sgcl::clock::now() + 2h);   // a later deadline beside it: cancelled too, or never armed
        sgcl::async::stop_source child(src.token());
        child.stop_after(3h);                   // a child's deadline, cancelled by the parent's stop
        src.request_stop();
        EXPECT_TRUE(child.stop_requested());
    });
    sgcl::collector::clear_stack();
    EXPECT_EQ(live_objects_named("StopState"), live);   // the states of both gone: no timer holds them
}

// A deadline armed after the stop, or racing it: never left armed
TEST(StopToken_Test, ADeadlineAfterTheStopIsNotArmed) {
    const size_t live = live_objects_named("StopState");
    off_frame([] {
        sgcl::async::stop_source src;
        src.request_stop();
        src.stop_after(1h);
    });
    std::atomic<int> go = {0};
    off_frame([&] {
        for (int i = 0; i < 200; ++i) {
            sgcl::async::stop_source src;
            go.store(0);
            std::thread t([&] {
                go.fetch_add(1);
                while (go.load() < 2) {
                }
                src.request_stop();
            });
            go.fetch_add(1);
            while (go.load() < 2) {
            }
            src.stop_after(1h);
            t.join();
            EXPECT_TRUE(src.stop_requested());
        }
    });
    sgcl::collector::clear_stack();
    EXPECT_EQ(live_objects_named("StopState"), live);
}

TEST(StopToken_Test, ManyTasksStoppedAtOnce) {
    sgcl::async::stop_source src;
    std::vector<sgcl::async::task<int>> tasks;
    for (int i = 0; i < 100; ++i) {
        tasks.push_back(sgcl::async::spawn([](sgcl::async::stop_token tok, int i) -> sgcl::async::task<int> {
            co_await tok.stopped();
            co_return i;
        }(src.token(), i)));
    }
    std::this_thread::sleep_for(20ms);
    src.request_stop();
    long sum = 0;
    for (auto& t : tasks) {
        sum += t.wait();
    }
    EXPECT_EQ(sum, 99L * 100 / 2);
    sgcl::async::scheduler::stop();
}

// stopped() waits for the stop and gives nothing, in both forms
TEST(StopToken_Test, StoppedGivesNothing) {
    sgcl::async::stop_source src;
    auto tok = src.token();
    static_assert(std::is_void_v<decltype(tok.stopped().wait())>);
    std::thread stopper([&] { std::this_thread::sleep_for(10ms); src.request_stop(); });
    tok.stopped().wait();                                  // a thread: returns once the stop came
    stopper.join();
    EXPECT_TRUE(tok.stop_requested());
    auto t = sgcl::async::spawn([](sgcl::async::stop_token tok) -> sgcl::async::task<> {
        co_await tok.stopped();                            // stopped already: at once
    }(tok));
    t.wait();
    sgcl::async::scheduler::stop();
}

// A child source held by nothing but the tasks that wait for its stop,
// and they by nothing but its channel: the parent's stop is the only way
// they are woken, so the parent keeps the child alive while they wait (a
// child it held weakly was collected with its waiters, and the stop that
// came after was lost: their side effects never ran). Collections run
// while every task waits; each iteration a fresh parent and child
TEST(StopToken_Test, AChildWaitedOnOutlivesACollection) {
    for (int round = 0; round < 20; ++round) {
        sgcl::async::stop_source parent;
        sgcl::atomic<int> waiting = {0}, finished = {0};
        sgcl::async::go([](sgcl::async::stop_token tok, sgcl::atomic<int>& waiting, sgcl::atomic<int>& finished) -> sgcl::async::task<> {
            sgcl::async::stop_source child(tok);           // in this frame only
            for (int i = 0; i < 4; ++i) {
                sgcl::async::go([](sgcl::async::stop_token t, sgcl::atomic<int>& waiting, sgcl::atomic<int>& finished) -> sgcl::async::task<> {
                    ++waiting;
                    co_await t.stopped();
                    ++finished;
                }(child.token(), waiting, finished));
            }
            co_await child.token().stopped();              // the frame held by the child's channel alone from here
            ++finished;
        }(parent.token(), waiting, finished));
        ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 4; }));
        sgcl::collector::clear_stack();
        for (int i = 0; i < 3; ++i) {
            sgcl::collector::force_collect(true);          // every task waiting: the child reachable from the parent alone
        }
        parent.request_stop();
        ASSERT_TRUE(test_wait::eventually([&] { return finished.load() == 5; })) << "round " << round << ": " << finished.load() << " of 5 woken";
    }
    sgcl::async::scheduler::stop();
}

// The same through the stop's case of a select: a task in a select on
// the child's stop alone, and one beside a channel nobody sends on, held by
// nothing but the child's channel; the case holds the child in its parent
// while the select waits
TEST(StopToken_Test, ASelectOnAChildsStopOutlivesACollection) {
    for (int round = 0; round < 20; ++round) {
        sgcl::async::stop_source parent;
        sgcl::atomic<int> waiting = {0}, finished = {0};
        sgcl::async::go([](sgcl::async::stop_token tok, sgcl::atomic<int>& waiting, sgcl::atomic<int>& finished) -> sgcl::async::task<> {
            sgcl::async::stop_source child(tok);           // in this frame only
            sgcl::async::go([](sgcl::async::stop_token t, sgcl::atomic<int>& waiting, sgcl::atomic<int>& finished) -> sgcl::async::task<> {
                sgcl::async::channel<int> never;
                bool stopped = false;
                ++waiting;
                co_await sgcl::async::select(never.on_receive([](int) {}), t.on_stop([&] { stopped = true; }));
                if (stopped) {
                    ++finished;
                }
            }(child.token(), waiting, finished));
            ++waiting;
            co_await sgcl::async::select(child.token().on_stop([] {}));   // the frame held by the child's channel alone from here
            ++finished;
        }(parent.token(), waiting, finished));
        ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 2; }));
        sgcl::collector::clear_stack();
        for (int i = 0; i < 3; ++i) {
            sgcl::collector::force_collect(true);          // both selects waiting: the child reachable from the parent alone
        }
        parent.request_stop();
        ASSERT_TRUE(test_wait::eventually([&] { return finished.load() == 2; })) << "round " << round << ": " << finished.load() << " of 2 woken";
    }
    sgcl::async::scheduler::stop();
}

// A wait's hold ends however the wait ends: a task woken by the stop, a
// select whose stop case lost to a channel. A thousand children of one
// source, each waited on both ways and left: every child's count back at
// zero and its entry's strong word clear: the parent holds none of them.
// The states themselves wait for the source's weak entries to be passed by
// a registration after their collection, as before the holds (the old
// library leaves 250-690 of the thousand after the same loop)
TEST(StopToken_Test, WaitersGoneLeaveNoHolds) {
    sgcl::async::stop_source server;
    off_frame([&] {
        for (int i = 0; i < 1000; ++i) {
            sgcl::async::stop_source child(server.token());
            const auto& state = sgcl::async::detail::StopAccess::state(child);
            auto woken = sgcl::async::spawn([](sgcl::async::stop_token t) -> sgcl::async::task<> {
                co_await t.stopped();
            }(child.token()));
            ASSERT_TRUE(test_wait::eventually([&] { return state->holds.load() == 1; }));   // the wait registered, its hold taken
            sgcl::async::channel<int> ch(1);
            auto lost = sgcl::async::spawn([](sgcl::async::stop_token t, sgcl::async::channel<int> ch) -> sgcl::async::task<int> {
                int got = 0;
                co_await sgcl::async::select(ch.on_receive([&](int v) { got = v; }), t.on_stop([] {}));
                co_return got;
            }(child.token(), ch));
            ch.send(7).wait();
            ASSERT_EQ(lost.wait(), 7);                     // the channel's case served: the stop's case lost
            ASSERT_EQ(state->holds.load(), 1) << "child " << i;   // the lost case's hold let go of with its select
            child.request_stop();
            woken.wait();
            ASSERT_EQ(state->holds.load(), 0) << "child " << i;   // the woken wait's let go of before its task ended
            ASSERT_FALSE(state->entry->strong.load()) << "child " << i;   // the parent holds the child no more
        }
    });
    sgcl::async::scheduler::stop();
}

// A tree dropped while tasks wait on a child's stop: the root, the child
// held in it and the waiting frames are garbage together, and the sweep
// that destroys the frames lets go of nothing (the holds' states die with
// them): every state of the tree collected
TEST(StopToken_Test, ATreeDroppedWithItsWaitersIsCollected) {
    sgcl::collector::clear_stack();
    sgcl::collector::force_collect(true);
    const size_t live = live_objects_named("StopState");
    sgcl::atomic<int> waiting = {0};
    off_frame([&] {
        for (int i = 0; i < 10; ++i) {
            sgcl::async::stop_source root;
            sgcl::async::stop_source child(root.token());
            sgcl::async::go([](sgcl::async::stop_token t, sgcl::atomic<int>& waiting) -> sgcl::async::task<> {
                ++waiting;
                co_await t.stopped();
            }(child.token(), waiting));
            sgcl::async::go([](sgcl::async::stop_token t, sgcl::atomic<int>& waiting) -> sgcl::async::task<> {
                ++waiting;
                co_await sgcl::async::select(t.on_stop([] {}));
            }(child.token(), waiting));
        }
    });
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 20; }));
    sgcl::async::scheduler::stop();                        // the rings' slots let go of
    EXPECT_TRUE(test_wait::eventually([&] {
        sgcl::collector::clear_stack();
        sgcl::collector::force_collect(true);
        return live_objects_named("StopState") == live;
    })) << live_objects_named("StopState") - live << " states left";
}

// The token's channel as a generic channel of signals: a select on its
// receive case beside another channel, and a co_await of its receive, in
// tasks held by nothing but the channel of a child source that only they
// hold. Its waits hold the child in its parent as stopped() and on_stop()
// do; a channel the stop did not reach (the old receive_channel<void>,
// which held nothing) lost both tasks to the collector
TEST(StopToken_Test, TheChannelsWaitsOutliveACollection) {
    for (int round = 0; round < 20; ++round) {
        sgcl::async::stop_source parent;
        sgcl::atomic<int> waiting = {0}, finished = {0};
        sgcl::async::go([](sgcl::async::stop_token tok, sgcl::atomic<int>& waiting, sgcl::atomic<int>& finished) -> sgcl::async::task<> {
            sgcl::async::stop_source child(tok);           // in this frame only
            sgcl::async::go([](sgcl::async::stop_token t, sgcl::atomic<int>& waiting, sgcl::atomic<int>& finished) -> sgcl::async::task<> {
                sgcl::async::channel<int> never;
                bool stopped = false;
                auto stop = t.channel();
                ++waiting;
                co_await sgcl::async::select(never.on_receive([](int) {}), stop.on_receive([&] { stopped = true; }));
                if (stopped) {
                    ++finished;
                }
            }(child.token(), waiting, finished));
            auto stop = child.token().channel();
            ++waiting;
            const bool signal = co_await stop.receive();   // the frame held by the child's channel alone from here
            if (!signal && stop.closed()) {
                ++finished;
            }
        }(parent.token(), waiting, finished));
        ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 2; }));
        sgcl::collector::clear_stack();
        for (int i = 0; i < 3; ++i) {
            sgcl::collector::force_collect(true);          // both waits on: the child reachable from the parent alone
        }
        parent.request_stop();
        ASSERT_TRUE(test_wait::eventually([&] { return finished.load() == 2; })) << "round " << round << ": " << finished.load() << " of 2 woken";
    }
    sgcl::async::scheduler::stop();
}

// The channel's boundaries (DESIGN 408): copies are the same channel and
// see the same stop; a handle moved from is assigned again; the explicit
// conversion gives the generic handle of the same channel; a receive on a
// thread (which holds nothing: the thread keeps the state) and a
// try_receive before and after the stop; the constant
// capacity, size and emptiness of a channel of signals nobody sends on
TEST(StopToken_Test, TheChannelsBoundaries) {
    sgcl::async::stop_source parent;
    sgcl::async::stop_source src(parent.token());
    const auto& state = sgcl::async::detail::StopAccess::state(src);
    auto a = src.token().channel();
    auto b = a;                                            // a copy: the same channel
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a == parent.token().channel());
    EXPECT_EQ(a.capacity(), 0u);
    EXPECT_EQ(a.size(), 0u);
    EXPECT_TRUE(a.empty());
    EXPECT_FALSE(a.closed());
    EXPECT_FALSE(a.try_receive());                         // no stop yet, and nothing ever sent
    auto c = std::move(b);
    b = a;                                                 // moved from, then assigned: usable again
    EXPECT_TRUE(b == c);
    auto generic = static_cast<sgcl::async::receive_channel<void>>(a);
    EXPECT_FALSE(generic.closed());
    std::thread waiter([&] {
        EXPECT_FALSE(c.receive().wait());                  // a thread's wait, ended by the stop: no signal; it holds nothing (the thread's stack keeps the state)
    });
    src.request_stop();
    waiter.join();
    EXPECT_EQ(state->holds.load(), 0);
    EXPECT_TRUE(a.closed() && b.closed() && c.closed() && generic.closed());
    EXPECT_FALSE(a.try_receive());
    EXPECT_FALSE(parent.stop_requested());                 // a child's channel stops nothing above
    bool served = false;
    EXPECT_EQ(sgcl::async::select(a.on_receive([&] { served = true; })).wait(), 0u);   // after the stop: at once
    EXPECT_TRUE(served);
    EXPECT_EQ(state->holds.load(), 0);                     // a stopped source holds nothing
    sgcl::async::scheduler::stop();
}

// An empty token has no channel: a precondition the debug build asserts
TEST(StopToken_Test, AnEmptyTokenHasNoChannel) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    sgcl::async::stop_token none;
    EXPECT_FALSE(none.stop_possible());
    EXPECT_DEBUG_DEATH((void)none.channel(), "stop_possible");
}

// The channel's waits let go of their holds however they end: a select
// whose channel case lost, a receive woken by the stop. A thousand
// children, each waited on both ways and left: each count back at zero,
// each entry's strong word clear
TEST(StopToken_Test, TheChannelsWaitersGoneLeaveNoHolds) {
    sgcl::async::stop_source server;
    off_frame([&] {
        for (int i = 0; i < 1000; ++i) {
            sgcl::async::stop_source child(server.token());
            const auto& state = sgcl::async::detail::StopAccess::state(child);
            auto woken = sgcl::async::spawn([](sgcl::async::stop_channel stop) -> sgcl::async::task<bool> {
                co_return co_await stop.receive();
            }(child.token().channel()));
            ASSERT_TRUE(test_wait::eventually([&] { return state->holds.load() == 1; }));   // the receive registered, its hold taken
            sgcl::async::channel<int> ch(1);
            auto lost = sgcl::async::spawn([](sgcl::async::stop_channel stop, sgcl::async::channel<int> ch) -> sgcl::async::task<int> {
                int got = 0;
                co_await sgcl::async::select(ch.on_receive([&](int v) { got = v; }), stop.on_receive([] {}));
                co_return got;
            }(child.token().channel(), ch));
            ch.send(7).wait();
            ASSERT_EQ(lost.wait(), 7);                     // the channel's case served: the stop's lost
            ASSERT_EQ(state->holds.load(), 1) << "child " << i;   // the lost case's hold let go of with its select
            child.request_stop();
            ASSERT_FALSE(woken.wait());                    // no signal: the stop
            ASSERT_EQ(state->holds.load(), 0) << "child " << i;
            ASSERT_FALSE(state->entry->strong.load()) << "child " << i;
        }
    });
    sgcl::async::scheduler::stop();
}

// Children waited on in a loop allocate nothing for their waits while
// other children come and go (review M1). K children of one source each
// have a select in a loop, and between two rounds of them a new child is
// made and selected on once. A wait marks its child in the parent by a
// store into the child's own entry: no node of the parent's list, no
// prune. The old strong list dropped the loop children's entries at the
// churned child's first wait (each was at zero between its selects), so
// that every loop select pushed a node again: K nodes a round, 48 000 here,
// tens of pages. Counted by the managed pages taken while the loops' selects
// run, the collector parked (nothing swept, no slot handed out twice), the
// churn between them not counted: a page is taken only by an allocation
// that needs one, so loops that allocate nothing take none, wherever the
// churn's objects fall. Before, the churn alone and the churn with the loops
// were two counts compared within 2 pages: each starts from the free slots
// earlier tests' sweeps left in the thread's pools, and a probe that left
// such slots before the test saw the churn alone take 2 to 33 pages and the
// two counts differ by 2 pages either way, with a warm-up run before them
// too; a randomised run under a sanitizer saw 3 (DESIGN 954). The bound, 2
// pages, is the old one, for another thread's allocation meanwhile; the
// defect it guards takes tens, and a probe keeping one object of 48 bytes a
// round took 4 (6 000 rounds: 288 000 bytes), one a select 36
TEST(StopToken_Test, ChildrenWaitedOnInALoopAllocateNothing) {
    using sgcl::detail::MemoryCounters;
    constexpr int K = 8;
    constexpr size_t Rounds = 6000;
    sgcl::async::stop_source root;
    sgcl::vector<sgcl::async::stop_source> loops;
    for (int j = 0; j < K; ++j) {
        loops.push_back(sgcl::async::stop_source(root.token()));
    }
    sgcl::async::channel<int> ready(1);
    const auto select_on = [&](const sgcl::async::stop_token& t) {
        ready.try_send(1);
        (void)sgcl::async::select(ready.on_receive([](int) {}), t.on_stop([] {})).wait();   // the channel's case served at once: the stop's case made, waited through, let go of
    };
    const auto churn = [&] {
        sgcl::async::stop_source child(root.token());
        select_on(child.token());
    };
    const auto loops_once = [&] {
        for (auto& l : loops) {
            select_on(l.token());
        }
    };
    collector::force_collect(true);
    collector::stepper parked(true);
    parked.advance_to(collector::stepper::phase::start);
    for (size_t i = 0; i < Rounds; ++i) {   // a warm-up: every path taken once and its objects made
        churn();
        loops_once();
    }
    size_t pages = 0;
    for (size_t i = 0; i < Rounds; ++i) {
        churn();
        const size_t before = MemoryCounters::alloc_since_cycle();
        loops_once();
        pages += MemoryCounters::alloc_since_cycle() - before;
    }
    parked.finish_cycle();
    EXPECT_LE(pages, 2u) << "the loops' " << long(K) * long(Rounds) << " selects took " << pages << " pages ("
                         << pages * sgcl::config::page_size << " bytes)";
    sgcl::async::scheduler::stop();
}

// The last wait's clear against a release that sets the word back (review
// M2): a releaser that saw a newer wait counted sets the strong word, and
// may do so after that wait has ended and cleared it, leaving the child
// held with no wait on. Threads do a few holds and releases on one child
// per round, the way waits come and go, and when every thread is done the
// round must end with the word clear; the same one level up (a grandchild
// waited on: the middle source's word follows its count). Counted, no
// clock: rounds that end with the count at zero and a word set
TEST(StopToken_Test, TheLastWaitLeavesNoWordSet) {
    constexpr int Threads = 4;
    constexpr int Rounds = 20000;
    sgcl::async::stop_source root;
    sgcl::async::stop_source child(root.token());
    sgcl::async::stop_source grandchild(child.token());
    const auto& c = sgcl::async::detail::StopAccess::state(child);
    const auto& g = sgcl::async::detail::StopAccess::state(grandchild);
    std::atomic<int> arrived = {0}, round = {0};
    std::atomic<long> stale_child = {0}, stale_grandchild = {0};
    std::vector<std::thread> threads;   // plain threads, no handle copied into them: the states are read through the test's references
    for (int t = 0; t < Threads; ++t) {
        threads.emplace_back([&, t] {
            for (int r = 1; r <= Rounds; ++r) {
                for (int spin = 0; round.load(std::memory_order_acquire) < r; ++spin) {
                    if (spin > 1000) {
                        std::this_thread::yield();   // a loaded machine: the main thread may be off its core
                    }
                }
                const auto& s = (r & 1) ? c : g;           // odd rounds the child itself, even ones a grandchild below it
                for (int k = 0; k < 2 + (t + r) % 2; ++k) {
                    s->hold(s);
                    s->release();
                }
                arrived.fetch_add(1, std::memory_order_acq_rel);
            }
        });
    }
    for (int r = 1; r <= Rounds; ++r) {
        round.store(r, std::memory_order_release);
        for (int spin = 0; arrived.load(std::memory_order_acquire) < Threads * r; ++spin) {
            if (spin > 1000) {
                std::this_thread::yield();
            }
        }
        if (c->holds.load() == 0 && c->entry->strong.load()) {
            ++stale_child;
            c->entry->strong.store(nullptr);               // counted once: the next round starts clean
        }
        if (g->holds.load() == 0 && g->entry->strong.load()) {
            ++stale_grandchild;
            g->entry->strong.store(nullptr);
        }
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(stale_child.load(), 0) << "rounds of " << Rounds << " that left the child's word set with no wait on (its own waits, or the grandchild's carried up)";
    EXPECT_EQ(stale_grandchild.load(), 0) << "rounds of " << Rounds << " that left the grandchild's word set with no wait on";
}
