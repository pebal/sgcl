//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A task destroyed while it waits: for every waiting primitive, a task that
// waits on it and is let go of in three ways, and the wait's end after
// that. The frame's locals must be destroyed once, whatever the way:
//   - dropped: spawned, its object dropped (a started task let go of runs
//     on to its end, as a detached one: DESIGN 302), then the wait served;
//   - a timeout's loser: with_timeout over it, the deadline first (the race
//     holds the loser, which runs on);
//   - a select's losing case: the primitive's case beside a timeout that
//     comes first (the select cancels the other cases);
//   - destroyed: task::destroy() called on it, which lets go of a started
//     task as the drop does (fix-task-destroy), the wake racing it too.
// A Guard in the frame counts its destructions; a second one is the
// coroutine resumed after it was destroyed, as every dropped case showed
// while a dropped task was destroyed where it waited (DESIGN 300, fixed by
// 302). The primitives: the blocking pool
// (spawn_blocking), a channel's receive and send, a select, an event, a
// timer (sleep), the reactor (readable), the signals; the resolver's wait
// is net's (tests/net: dropped_dns.cpp).
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <sgcl/async/async.h>

#include <atomic>
#include <chrono>
#include <coroutine>
#include <csignal>
#include <functional>
#include <string>
#include <thread>
#include <unistd.h>

using namespace sgcl::async;
using namespace std::chrono_literals;

namespace {
    std::atomic<int> destroyed = 0;   // the Guard's destructions
    std::atomic<int> resumed = 0;     // the code after the wait run
    std::atomic<bool> entered = false;

    struct Guard {
        ~Guard() {
            ++destroyed;
        }
    };

    // Until `done` (the task's end), with the collections that reclaim what
    // was dropped, then a moment for a second destruction to show: waited
    // for and not slept for (100 ms before, which a loaded machine's worker
    // could outlast); the last collection the shared settle_heap() (three
    // cycles, one before DESIGN 1121), forced inline as it is: a frame of
    // its own would keep the stale words of the caller's dead frames
    // (rules_lint W3)
    SGCL_ALWAYS_INLINE void settle_until(bool (*done)()) {
        (void)test_wait::eventually([&] {
            collector::force_collect(true);
            return done();
        });
        std::this_thread::sleep_for(20ms);
        settle_heap();
    }

    void wait_entered() {
        (void)test_wait::eventually([&] { return entered.load(); });
        std::this_thread::sleep_for(20ms);   // past the wait's registration
    }

    // The dropped case: made, spawned, dropped while it waits; then the
    // wait served. The locals destroyed once (at the drop, or at the end of
    // a task that ran on)
    void dropped(const std::function<task<>()>& make, const std::function<void()>& serve) {
        destroyed = 0;
        resumed = 0;
        entered = false;
        {
            auto t = spawn(make());
            wait_entered();
            ASSERT_TRUE(entered);
        }
        serve();
        settle_until([] { return destroyed.load() >= 1; });
        EXPECT_EQ(destroyed.load(), 1) << "the locals destroyed " << destroyed.load() << " times (resumed after the drop: " << resumed.load() << ")";
    }

    // The timeout's loser: the deadline first, then the wait served
    void timeout_loser(const std::function<task<>()>& make, const std::function<void()>& serve) {
        destroyed = 0;
        resumed = 0;
        entered = false;
        auto r = with_timeout(make(), 20ms).wait();
        EXPECT_FALSE(r.has_value());
        serve();
        settle_until([] { return destroyed.load() >= 1 && resumed.load() >= 1; });
        EXPECT_EQ(destroyed.load(), 1);
        EXPECT_EQ(resumed.load(), 1);   // the loser ran on to its end
    }

    // The primitives' waits, each a task with a Guard in its frame
    std::atomic<bool> pool_release = false;

    task<> on_pool() {
        Guard g;
        entered = true;
        (void)co_await spawn_blocking([] {
            while (!pool_release) {
                std::this_thread::sleep_for(1ms);
            }
            return 0;
        });
        ++resumed;
    }

    task<> on_receive(channel<int> ch) {
        Guard g;
        entered = true;
        (void)co_await ch.receive();
        ++resumed;
    }

    task<> on_send(channel<int> ch) {
        Guard g;
        entered = true;
        (void)co_await ch.send(1);
        ++resumed;
    }

    task<> on_select(channel<int> a, channel<int> b) {
        Guard g;
        entered = true;
        (void)co_await select(a.on_receive([](optional<int>) {}), b.on_receive([](optional<int>) {}));
        ++resumed;
    }

    task<> on_event(event e) {
        Guard g;
        entered = true;
        co_await e;
        ++resumed;
    }

    // A second, which its own end serves: far past the timeout's 20 ms, so
    // that the timeout wins on any machine (60 ms before, a race a stalled
    // timer thread could decide either way)
    task<> on_sleep() {
        Guard g;
        entered = true;
        co_await sgcl::async::sleep(1s);
        ++resumed;
    }

    task<> on_readable(int fd) {
        Guard g;
        entered = true;
        co_await readable(fd);
        ++resumed;
    }

    task<> on_signal(channel<int> ch) {
        Guard g;
        entered = true;
        (void)co_await ch.receive();
        ++resumed;
    }

    task<> send_one(channel<int> ch) {
        (void)co_await ch.send(7);
    }

    task<> receive_one(channel<int> ch) {
        (void)co_await ch.receive();
    }

    // Serves a channel's receiver: a send, which may find nobody (the
    // receiver gone) and waits then until the close
    void serve_receiver(channel<int> ch) {
        auto s = spawn(send_one(ch));
        std::this_thread::sleep_for(50ms);
        ch.close();
        s.wait();
    }

    void serve_sender(channel<int> ch) {
        auto r = spawn(receive_one(ch));
        std::this_thread::sleep_for(50ms);
        ch.close();
        r.wait();
    }
}

// --- dropped: the task runs on to its end, its locals destroyed there, once

TEST(DroppedWaits_Tests, Pool) {
    pool_release = false;
    dropped([] { return on_pool(); }, [] { pool_release = true; });
}

TEST(DroppedWaits_Tests, ChannelReceive) {
    channel<int> ch(0);
    dropped([ch] { return on_receive(ch); }, [ch] { serve_receiver(ch); });
}

TEST(DroppedWaits_Tests, ChannelSend) {
    channel<int> ch(0);
    dropped([ch] { return on_send(ch); }, [ch] { serve_sender(ch); });
}

TEST(DroppedWaits_Tests, Select) {
    channel<int> a(0), b(0);
    dropped([a, b] { return on_select(a, b); }, [a, b] {
        serve_receiver(a);
        b.close();
    });
}

TEST(DroppedWaits_Tests, Event) {
    event e;
    dropped([e] { return on_event(e); }, [e] { e.set(); });
}

TEST(DroppedWaits_Tests, Timer) {
    dropped([] { return on_sleep(); }, [] {});
}

TEST(DroppedWaits_Tests, Reactor) {
    int fds[2];
    ASSERT_EQ(::pipe(fds), 0);
    const int w = fds[1];
    dropped([fd = fds[0]] { return on_readable(fd); }, [w] { (void)::write(w, "x", 1); });
    ::close(fds[0]);
    ::close(fds[1]);
}

TEST(DroppedWaits_Tests, Signal) {
    auto ch = signals({SIGUSR2});
    dropped([ch] { return on_signal(ch); }, [] { ::kill(::getpid(), SIGUSR2); });
    reset_signals({SIGUSR2});
}

// --- a timeout's loser: runs on to its end (the race holds it)

TEST(DroppedWaits_Tests, TimeoutLoserPool) {
    pool_release = false;
    timeout_loser([] { return on_pool(); }, [] { pool_release = true; });
}

TEST(DroppedWaits_Tests, TimeoutLoserChannel) {
    channel<int> ch(0);
    timeout_loser([ch] { return on_receive(ch); }, [ch] { serve_receiver(ch); });
}

TEST(DroppedWaits_Tests, TimeoutLoserEvent) {
    event e;
    timeout_loser([e] { return on_event(e); }, [e] { e.set(); });
}

TEST(DroppedWaits_Tests, TimeoutLoserTimer) {
    timeout_loser([] { return on_sleep(); }, [] {});
}

TEST(DroppedWaits_Tests, TimeoutLoserReactor) {
    int fds[2];
    ASSERT_EQ(::pipe(fds), 0);
    const int w = fds[1];
    timeout_loser([fd = fds[0]] { return on_readable(fd); }, [w] { (void)::write(w, "x", 1); });
    ::close(fds[0]);
    ::close(fds[1]);
}

// --- a select's losing case: cancelled by the select, the task goes on

TEST(DroppedWaits_Tests, SelectLoserChannelAndEvent) {
    destroyed = 0;
    resumed = 0;
    channel<int> ch(0);
    event e;
    auto run = [](channel<int> c, event ev) -> task<size_t> {
        Guard g;
        size_t which = co_await select(c.on_receive([](optional<int>) {}), ev.on_set([] {}), timeout(20ms, [] {}));
        ++resumed;
        co_return which;
    };
    EXPECT_EQ(spawn(run(ch, e)).wait(), 2u);   // the timeout served; the channel's and the event's cases cancelled
    serve_receiver(ch);                        // a send that finds the cancelled case: nobody takes it
    e.set();
    settle_until([] { return destroyed.load() >= 1 && resumed.load() >= 1; });
    EXPECT_EQ(destroyed.load(), 1);
    EXPECT_EQ(resumed.load(), 1);
}

// --- destroy() (fix-task-destroy): on a task that started and is not done,
// destroy() lets go of it as detach() does (DESIGN 302): whatever wakes it
// holds a copy of its frame's word, so the coroutine runs on to its end and
// destroys itself there, its locals once. Before, destroy() destroyed it
// where it waited, and the wake resumed the destroyed coroutine (its
// locals destroyed twice, or a crash). A task that never started, or is
// done, is destroyed at once, as before.

namespace {
    task<> on_sleep_for(std::chrono::microseconds d) {
        Guard g;
        entered = true;
        co_await sgcl::async::sleep(d);
        ++resumed;
    }

    // Live copies of a parameter: a frame's copy lives until the coroutine
    // is destroyed (its parameters go with the frame, not at the body's end)
    std::atomic<int> params = 0;

    struct Param {
        Param() noexcept {
            ++params;
        }
        Param(const Param&) noexcept {
            ++params;
        }
        Param(Param&&) noexcept {
            ++params;
        }
        ~Param() {
            --params;
        }
    };

    task<> takes(Param) {
        Guard g;
        co_return;
    }

    task<> steps() {
        Guard g;
        co_await std::suspend_always{};
        ++resumed;
    }

    // Rounds of destroy() racing a wake on another thread: each round's
    // task resumed and its locals destroyed once, whichever comes first
    // (the wake before the destroy(): destroyed done; after: let go of and
    // run on). `wake` serves round r's wait
    void destroy_racing_wake(int rounds, const std::function<task<>(int)>& make, const std::function<void(int)>& wake) {
        destroyed = 0;
        resumed = 0;
        for (int r = 0; r < rounds; ++r) {
            entered = false;
            auto t = spawn(make(r));
            ASSERT_TRUE(test_wait::eventually([] { return entered.load(); }));
            std::thread waker([&] { wake(r); });
            t.destroy();
            EXPECT_TRUE(t.done());
            waker.join();
            ASSERT_TRUE(test_wait::eventually([r] { return resumed.load() > r && destroyed.load() > r; })) << "round " << r;
        }
        std::this_thread::sleep_for(20ms);   // a second destruction, or a resumption of a destroyed coroutine, given time to show
        EXPECT_EQ(destroyed.load(), rounds);
        EXPECT_EQ(resumed.load(), rounds);
    }
}

TEST(DroppedWaits_Tests, DestroyWhileWaitingOnAChannel) {
    destroyed = 0;
    resumed = 0;
    entered = false;
    channel<int> ch(0);
    auto t = spawn(on_receive(ch));
    wait_entered();
    t.destroy();
    EXPECT_TRUE(t.done());
    EXPECT_EQ(destroyed.load(), 0);   // let go of, not destroyed where it waits
    ASSERT_TRUE(test_wait::eventually([&] { return ch.try_send(1); }));   // the wait served: the task runs on
    ASSERT_TRUE(test_wait::eventually([] { return destroyed.load() >= 1 && resumed.load() >= 1; }));
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(destroyed.load(), 1);
    EXPECT_EQ(resumed.load(), 1);
}

TEST(DroppedWaits_Tests, DestroyWhileWaitingOnAChannelRacingTheSend) {
    // A channel of its own per round (made by `make` on this thread; the
    // waker of the round joined before the next one makes another)
    channel<int> ch(0);
    destroy_racing_wake(100, [&](int) {
        ch = channel<int>(0);
        return on_receive(ch);
    }, [&](int) {
        (void)test_wait::eventually([&] { return ch.try_send(1); });
    });
}

// Under the manual clock the sleep cannot end before the test moves the
// time, however long the machine holds this thread: the timer's wake is
// the test's, as the channel's send is above
TEST(DroppedWaits_Tests, DestroyWhileWaitingOnATimer) {
    destroyed = 0;
    resumed = 0;
    entered = false;
    manual_clock clock;
    clock.install();
    auto t = spawn(on_sleep_for(std::chrono::seconds(1)));
    wait_entered();
    t.destroy();
    EXPECT_TRUE(t.done());
    EXPECT_EQ(destroyed.load(), 0);   // let go of: the timer resumes it at its time
    clock.advance(std::chrono::seconds(1));   // the timer fires; the task runs to its end before the advance returns
    ASSERT_TRUE(test_wait::eventually([] { return destroyed.load() >= 1 && resumed.load() >= 1; }));
    clock.uninstall();
    std::this_thread::sleep_for(20ms);
    EXPECT_EQ(destroyed.load(), 1);
    EXPECT_EQ(resumed.load(), 1);
}

TEST(DroppedWaits_Tests, DestroyWhileWaitingOnATimerRacingItsEnd) {
    // Sleeps of 0 to 2 ms: the timer's wake falls before, at or after the
    // destroy() of the round; the waker thread does nothing
    destroy_racing_wake(100, [](int r) { return on_sleep_for(std::chrono::microseconds(r % 3 * 1000)); }, [](int) {});
}

TEST(DroppedWaits_Tests, DestroyANeverStartedTaskAtOnce) {
    destroyed = 0;
    params = 0;
    auto t = takes(Param{});
    EXPECT_EQ(params.load(), 1);      // the frame's copy
    t.destroy();
    EXPECT_TRUE(t.done());
    EXPECT_EQ(params.load(), 0);      // destroyed in the call
    EXPECT_EQ(destroyed.load(), 0);   // the body never ran
}

TEST(DroppedWaits_Tests, DestroyADoneTaskAtOnce) {
    destroyed = 0;
    params = 0;
    auto t = spawn(takes(Param{}));
    t.wait();
    EXPECT_EQ(destroyed.load(), 1);   // the body's local, at its end
    EXPECT_EQ(params.load(), 1);      // the parameter lives with the frame
    t.destroy();
    EXPECT_TRUE(t.done());
    EXPECT_EQ(params.load(), 0);      // destroyed in the call
    EXPECT_EQ(destroyed.load(), 1);
}

// Driven by hand and suspended where nothing will resume it: let go of
// too (whether something holds its frame is not known to the object); the
// frame, which nothing then reaches, is the sweep's, which destroys its
// locals once (tests/core/abandoned_frames.cpp)
TEST(DroppedWaits_Tests, DestroyATaskSuspendedByHandLetsItGo) {
    destroyed = 0;
    resumed = 0;
    off_frame([] {
        auto t = steps();
        t.resume();
        EXPECT_EQ(destroyed.load(), 0);
        t.destroy();
        EXPECT_TRUE(t.done());
    });
    for (int i = 0; i < 20 && destroyed.load() == 0; ++i) {   // full cycles, each waited for; the stack's dead words cleared first
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
    }
    EXPECT_EQ(destroyed.load(), 1);
    collector::force_collect(true);
    EXPECT_EQ(destroyed.load(), 1);   // once
    EXPECT_EQ(resumed.load(), 0);     // never resumed
}

// destroy() in a destructor the sweep runs (README of core, rule 5): a
// managed Owner holds a task waiting on a channel that only Owner and the
// frame reach; dropped, Owner, the channel and the frame die in one sweep,
// in any order, and ~Owner's destroy() must touch nothing of the dying
// frame (no read of its promise, no store of `released`): only let go of,
// the sweep destroys the coroutine once, never resumed. A stray store into
// a frame the sweep destroys is not observable from here (managed memory,
// not poisoned before the sweep's end; the store changes nothing the sweep
// reads): this test guards the contract (once, never resumed, no crash)
// and passes on the unguarded destroy() as well (pitfall 17); the guard
// itself was checked by reading the path (frame_ptr::destroy, _let_go)
namespace {
    struct OwnsAWaitingTask {
        channel<int> ch{0};
        task<> t;

        ~OwnsAWaitingTask() {
            t.destroy();
        }
    };
}

TEST(DroppedWaits_Tests, DestroyInASweepThatFreesTheFrame) {
    collector::clear_stack();
    collector::force_collect(true);
    destroyed = 0;
    resumed = 0;
    entered = false;
    off_frame([] {
        auto owner = make_tracked<OwnsAWaitingTask>();
        owner->t = spawn(on_receive(owner->ch));
        (void)test_wait::eventually([] { return entered.load(); });
    });
    std::this_thread::sleep_for(20ms);   // past the wait's registration
    for (int i = 0; i < 30 && destroyed.load() == 0; ++i) {   // full cycles, each waited for; the stack's dead words cleared first
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
    }
    EXPECT_EQ(destroyed.load(), 1);
    collector::force_collect(true);
    EXPECT_EQ(destroyed.load(), 1);   // once
    EXPECT_EQ(resumed.load(), 0);     // never resumed
}
