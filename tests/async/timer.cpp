//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <src/async/timer_state.h>   // timers_instance().shard_sizes(), counts()
#include <sgcl/async/delay_queue.h>
#include <sgcl/async/event.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>

using namespace sgcl::async;

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <system_error>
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
}

TEST(Timer_Test, SleepSuspendsATask) {
    auto t0 = Clock::now();
    auto t = sgcl::async::spawn([]() -> sgcl::async::task<int> {
        co_await sgcl::async::sleep(30ms);
        co_return 1;
    }());
    EXPECT_EQ(t.wait(), 1);
    auto elapsed = Clock::now() - t0;
    EXPECT_GE(elapsed, 30ms);
    EXPECT_LT(elapsed, 30s);   // a net for a sleep never woken (RULES, tests under load), not a measure
    // a sleep of nothing does not suspend
    auto u = sgcl::async::spawn([]() -> sgcl::async::task<int> {
        co_await sgcl::async::sleep(0ms);
        co_return 2;
    }());
    EXPECT_EQ(u.wait(), 2);
    sgcl::async::scheduler::stop();
}

// In the order of their points, not of the scheduling: a manual clock
// moves the time to each point in turn, and advance returns with the tasks
// it woke run to their ends. On the real clock the points were 10 ms apart,
// and a stall of the timer thread fired two of them in one pass, whose
// tasks then ran in either order on two workers (pitfall 20)
TEST(Timer_Test, ManySleepersInOrder) {
    sgcl::async::manual_clock clock;
    clock.install();
    std::atomic<int> order = {0};
    std::vector<sgcl::async::task<int>> tasks;
    for (int i = 4; i >= 0; --i) {
        tasks.push_back(sgcl::async::spawn([](int i, std::atomic<int>& order) -> sgcl::async::task<int> {
            co_await sgcl::async::sleep(std::chrono::milliseconds(10 + 10 * i));
            co_return order++;
        }(i, order)));
    }
    for (int step = 0; step < 5; ++step) {
        clock.advance(10ms);
        for (int i = 4, k = 0; i >= 0; --i, ++k) {
            EXPECT_EQ(tasks[k].done(), i <= step) << "the sleep of " << 10 + 10 * i << " ms at " << 10 + 10 * step << " ms";
        }
    }
    for (int i = 4, k = 0; i >= 0; --i, ++k) {
        EXPECT_EQ(tasks[k].wait(), i);   // the shortest sleep woke first
    }
    sgcl::async::scheduler::stop();
}

TEST(Timer_Test, AfterIsOneSignalThenClosed) {
    auto t0 = Clock::now();
    sgcl::async::event ev = sgcl::async::after(20ms);
    ev.wait();
    EXPECT_TRUE(ev.is_set());
    EXPECT_GE(Clock::now() - t0, 20ms);
    ev.wait();                        // set: a wait after it does not wait
    EXPECT_TRUE(ev.is_set());
    sgcl::async::scheduler::stop();
}

TEST(Timer_Test, TimeoutInASelect) {
    sgcl::async::channel<int> never;
    bool timed = false;
    auto t0 = Clock::now();
    EXPECT_EQ(sgcl::async::select(never.on_receive([](int) {}), sgcl::async::timeout(20ms, [&] { timed = true; })).wait(), 1u);
    EXPECT_TRUE(timed);
    EXPECT_GE(Clock::now() - t0, 20ms);
    // the data wins when it comes first
    sgcl::async::channel<int> data(1);
    data.send(5).wait();
    int got = 0;
    EXPECT_EQ(sgcl::async::select(data.on_receive([&](int v) { got = v; }), sgcl::async::timeout(30ms, [] {})).wait(), 0u);
    EXPECT_EQ(got, 5);
    // in a task
    auto t = sgcl::async::spawn([](sgcl::async::channel<int>& never) -> sgcl::async::task<size_t> {
        co_return co_await sgcl::async::select(never.on_receive([](int) {}), sgcl::async::timeout(10ms, [] {}));
    }(never));
    EXPECT_EQ(t.wait(), 1u);
    std::this_thread::sleep_for(40ms);   // the timer of the timeout that lost fires and lets go of its channel
    sgcl::async::scheduler::stop();
}

TEST(Timer_Test, TickUntilClosed) {
    auto t0 = Clock::now();
    auto tk = sgcl::async::tick(5ms);
    int n = 0;
    while (n < 5) {
        if (tk.receive().wait()) {
            ++n;
        }
    }
    EXPECT_GE(Clock::now() - t0, 25ms);
    // A tick the channel holds at the close is still received, then
    // nothing (channel.h: what was sent is still received). The timer may
    // fire between the fifth receive and the close (under load it did, and
    // a receive false at once failed), so the close is made with a tick
    // held, waited for, not left to the scheduling (pitfall 20)
    const auto net = Clock::now() + 30s;   // a net for a tick never sent, not a measure
    while (tk.empty() && Clock::now() < net) {
        std::this_thread::yield();
    }
    ASSERT_FALSE(tk.empty());
    tk.close();                       // the timer sees the close and lets go
    EXPECT_TRUE(tk.receive().wait());   // the tick held at the close
    std::this_thread::sleep_for(20ms);  // four periods past the close: none sent after it
    EXPECT_FALSE(tk.receive().wait());
    sgcl::async::scheduler::stop();
    sgcl::collector::force_collect(true);
}

TEST(Timer_Test, TheTimersStopWithTheScheduler) {
    sgcl::async::event ev = sgcl::async::after(10ms);
    ev.wait();
    EXPECT_TRUE(ev.is_set());
    sgcl::async::scheduler::stop();           // the timer thread joined
    auto again = sgcl::async::after(10ms);    // and started again by the next timer
    again.wait();
    EXPECT_TRUE(again.is_set());
    sgcl::async::scheduler::stop();
}

// A timeout case gone before its time cancels its timer, and the heap is
// swept of the cancelled: a select with a long timeout served by its
// channel in a loop keeps a bounded heap, not a timer per iteration
// until the deadline (0.75 KB each, measured, for an hour)
TEST(Timer_Test, ATimeoutCaseGoneCancelsItsTimer) {
    const auto before = sgcl::async::detail::timers_instance().shard_sizes();
    sgcl::async::channel<int> ch(1);
    auto t = sgcl::async::spawn([](sgcl::async::channel<int>& ch) -> sgcl::async::task<> {
        for (int i = 0; i < 5000; ++i) {
            co_await sgcl::async::select(ch.on_receive([](int) {}), sgcl::async::timeout(1h, [] {}));
        }
    }(ch));
    for (int i = 0; i < 5000; ++i) {
        ch.send(i).wait();
    }
    t.wait();
    expect_swept(before);
    sgcl::async::scheduler::stop();
}

// The timers live in shards, one per worker and one for every other thread,
// and one thread fires them (timer.h: Timers). An add from a thread that is
// no worker, made exactly between the timer thread's pass over the heaps and
// its sleep (the test hook), with its point earlier than anything the pass
// saw: the thread must not sleep past it. Then a thousand rounds of the same
// without the hook, from a plain thread, while the timer thread goes to
// sleep and wakes on the others; under the thread sanitizer as well.
TEST(Timer_Test, AnAddBetweenThePassAndTheSleepWakesTheThread) {
    auto far = after(1h);                                        // the thread asleep towards an hour
    std::this_thread::sleep_for(5ms);
    static std::atomic<int> fired = {0};
    static std::atomic<bool> woke = {false};
    static std::atomic<bool> armed = {false};
    fired = 0;
    woke = false;
    sgcl::async::detail::timers_test_hook.store([] {
        if (woke.load() && armed.exchange(false)) {              // the pass that fired the wake below: what it left is the hour
            std::thread([] {                                     // a thread that is no worker: the shared shard
                sgcl::async::detail::add_timer(sgcl::clock::now() + 2ms, tracked_ptr<void>(), [](void*) { fired.fetch_add(1); });
            }).join();
        }
    });
    armed = true;
    sgcl::async::detail::add_timer(sgcl::clock::now() + 1ms, tracked_ptr<void>(), [](void*) { woke = true; });
    EXPECT_TRUE(eventually([] { return fired.load() != 0; }));  // a net, not a measure: the defect is an hour
    EXPECT_FALSE(armed.load());                                  // the hook did add, after the pass
    EXPECT_EQ(fired.load(), 1);                                  // not an hour later
    sgcl::async::detail::timers_test_hook.store(nullptr);
    fired = 0;
    const int rounds = 1000;
    for (int i = 0; i < rounds; ++i) {
        std::thread([] {
            sgcl::async::detail::add_timer(sgcl::clock::now() + std::chrono::microseconds(50), tracked_ptr<void>(), [](void*) { fired.fetch_add(1); });
        }).join();
        if (i % 16 == 0) {
            std::this_thread::sleep_for(100us);                  // the timer thread asleep again, now and then
        }
    }
    EXPECT_TRUE(eventually([] { return fired.load() >= rounds; }));   // the defect: a timer thread asleep to Never
    EXPECT_EQ(fired.load(), rounds);
    far.set();
    sgcl::async::scheduler::stop();
}

// A timer from every kind of thread fires: a worker's (its own shard), a
// thread blocked in spawn_blocking's pool, the main thread (the shared
// shard); and a timer added on one thread and cancelled on another does
// not fire
TEST(Timer_Test, TimersFromEveryKindOfThreadAndACancelFromAnother) {
    static std::atomic<int> fired = {0};
    fired = 0;
    auto bump = [](void*) { fired.fetch_add(1); };
    auto from_task = spawn([](void (*f)(void*)) -> task<> {
        sgcl::async::detail::add_timer(sgcl::clock::now() + 5ms, tracked_ptr<void>(), f);
        co_return;
    }(bump));
    from_task.wait();
    spawn_blocking([bump] { sgcl::async::detail::add_timer(sgcl::clock::now() + 5ms, tracked_ptr<void>(), bump); }).wait();
    sgcl::async::detail::add_timer(sgcl::clock::now() + 5ms, tracked_ptr<void>(), bump);
    EXPECT_TRUE(eventually([] { return fired.load() >= 3; }));
    EXPECT_EQ(fired.load(), 3);
    // added on a worker, cancelled from a plain thread
    fired = 0;
    auto armed = spawn([](void (*f)(void*)) -> task<tracked_ptr<sgcl::async::detail::Timer>> {
        co_return sgcl::async::detail::add_timer(sgcl::clock::now() + 20ms, tracked_ptr<void>(), f);
    }(bump));
    tracked_ptr<sgcl::async::detail::Timer> timer = armed.wait();
    std::thread([&] {
        timer->cancelled.store(true, std::memory_order_release);
        sgcl::async::detail::timer_cancelled(*timer);
    }).join();
    std::this_thread::sleep_for(60ms);
    EXPECT_EQ(fired.load(), 0);
    sgcl::async::scheduler::stop();
}

// The timers' thread asleep after a pass holds nothing of what it fired:
// the dead frames of the pass are cleared before the sleep, so the last
// timer fired and what it kept are the collector's at once — not at the
// thread's next pass, which with no other timer due is never (the words
// of a thread of the library before it parks, as the blocking pool's)
namespace {
    struct Kept {
        Kept() { ++alive; }
        ~Kept() { --alive; }
        inline static std::atomic<int> alive = {0};
    };

    // What a timer's call does on the timer's thread, as deep as a stop
    // that closes a channel and wakes its waiters goes: the pointer it was
    // given left in frames a kilobyte and more below the pass, where the
    // thread's own wait does not reach
    SGCL_NOINLINE void deep(void* p, int n) {
        volatile uintptr_t words[16];
        for (auto& w : words) {
            w = (uintptr_t)p;
        }
        if (n > 0) {
            deep(p, n - 1);
        }
        (void)words[0];
    }
}

TEST(Timer_Test, TheThreadAsleepHoldsNothingOfTheLastTimer) {
    static std::atomic<bool> fired = {false};
    fired = false;
    off_frame([] {
        sgcl::tracked_ptr kept = sgcl::make_tracked<Kept>();
        (void)sgcl::async::detail::add_timer(sgcl::clock::now() + 5ms, kept, [](void* p) {
            deep(p, 6);
            fired = true;
        });
    });
    ASSERT_TRUE(eventually([] { return fired.load(); }));
    // the thread reaches its sleep a moment after the call: a collection
    // at each look until then (100 looks 5 ms apart before, which a loaded
    // machine's timer thread could outlast)
    EXPECT_TRUE(eventually([] {
        std::this_thread::sleep_for(5ms);
        collector::clear_stack();
        collector::force_collect(true);
        return Kept::alive.load() == 0;
    }));   // no other timer, no stop(): what the timer kept gone with it
}

// A sleep is late by the thread's wake and the worker's, not by a share of
// its span: the kernel of macOS lets a timed wait fire late to fire timers
// together, which the timer thread's critical timer opts out of (timer.h:
// Timers). Told by two spans in the same run, not against the clock
// (RULES, tests under load): a sleep of 200 ms and one of 2 ms in
// turn, nine times, the median lateness of each. A loaded machine wakes
// both later by the same amount; the kernel's leeway is the long one's
// alone. Measured 2026-10-17 (Apple M, Release, load 21): with the
// critical timer 98 us against 65; without it (the timer armed with
// NOTE_NSECONDS alone) 6482 against 1033 and 4921 against 1046, and 8.5
// ms at spans of a second (the leeway stops growing near 10 ms). The
// difference of the medians is held under 2 ms: the pairs are interleaved,
// so a loaded machine's wake delay is in both medians alike and leaves the
// difference (0.03 ms measured); the defect's difference was 3.9 to 5.4
// ms, and 2 ms is half its least. No wake comes before its point, on any
// system
TEST(Timer_Test, ASleepIsLateByTheWakeNotByAShareOfItsSpan) {
    static std::vector<long long> late_long, late_short;
    late_long.assign(9, 0);
    late_short.assign(9, 0);
    sgcl::async::spawn([]() -> sgcl::async::task<> {
        for (size_t i = 0; i < late_long.size(); ++i) {
            auto deadline = sgcl::clock::now() + 200ms;
            co_await sgcl::async::sleep_until(deadline);
            late_long[i] = std::chrono::duration_cast<std::chrono::microseconds>(sgcl::clock::now() - deadline).count();
            deadline = sgcl::clock::now() + 2ms;
            co_await sgcl::async::sleep_until(deadline);
            late_short[i] = std::chrono::duration_cast<std::chrono::microseconds>(sgcl::clock::now() - deadline).count();
        }
    }()).wait();
    for (size_t i = 0; i < late_long.size(); ++i) {
        EXPECT_GE(late_long[i], 0);
        EXPECT_GE(late_short[i], 0);
    }
#if defined(__APPLE__)
    std::sort(late_long.begin(), late_long.end());
    std::sort(late_short.begin(), late_short.end());
    const long long m_long = late_long[late_long.size() / 2], m_short = late_short[late_short.size() / 2];
    EXPECT_LT(m_long - m_short, 2000) << "median lateness in us: " << m_long << " at 200 ms, " << m_short << " at 2 ms";
#endif
}

// A timer earlier than the one the thread sleeps towards wakes it at its
// own point (the sleep's timer armed again over the later one), and the
// later one still fires at its point after it, not before. "At its own
// point" is told by the timer thread's passes (the test hook runs after
// each), not by the clock: the earlier one fires in a pass before the
// later one's, where without the new arming the thread slept to the later
// point and fired both in one pass. Only a stall of the timer thread from
// the near point to the far one, 970 ms, could put them in one pass (the
// bound was "near before 250 ms" with the far one at 300 ms)
TEST(Timer_Test, AnEarlierTimerOverTheOneArmedFiresFirstAndTheLaterAtItsPoint) {
    static std::atomic<long long> near_at = {0}, far_at = {0};
    static std::atomic<int> passes = {0}, near_pass = {-1}, far_pass = {-1};
    near_at = 0;
    far_at = 0;
    passes = 0;
    near_pass = -1;
    far_pass = -1;
    sgcl::async::detail::timers_test_hook.store([] { passes.fetch_add(1); });
    auto t0 = sgcl::clock::now();
    static sgcl::time_point origin;
    origin = t0;
    static void (*stamp)(std::atomic<long long>&) = [](std::atomic<long long>& at) {
        at = std::chrono::duration_cast<std::chrono::microseconds>(sgcl::clock::now() - origin).count();
    };
    (void)sgcl::async::detail::add_timer(t0 + 1s, tracked_ptr<void>(), [](void*) {
        far_pass = passes.load();
        stamp(far_at);
    });
    std::this_thread::sleep_for(5ms);                            // the thread asleep towards 1 s (or not yet: the test holds either way)
    (void)sgcl::async::detail::add_timer(t0 + 30ms, tracked_ptr<void>(), [](void*) {
        near_pass = passes.load();
        stamp(near_at);
    });
    EXPECT_TRUE(eventually([] { return far_at.load() != 0; }));
    sgcl::async::detail::timers_test_hook.store(nullptr);
    ASSERT_NE(near_at.load(), 0);
    ASSERT_NE(far_at.load(), 0);
    EXPECT_GE(near_at.load(), 30'000);
    EXPECT_LT(near_pass.load(), far_pass.load());               // not with the far one
    EXPECT_GE(far_at.load(), 1'000'000);
}

namespace {
    bool refuse_timer_thread() noexcept {
        return true;   // refused: the start throws what std::thread throws
    }
}

// The start of the timer thread fails (the process at its limit of
// threads): the timer's caller gets the std::system_error, and nothing is
// left marked running, so the next timer starts the thread and fires, and
// the stop finds no thread it cannot join. It used to set the mark first:
// every later sleep, timeout and deadline hung, and the stop's join of no
// thread ended the program (audit async 4)
TEST(Timer_Test, AStartOfTheThreadThatFailsLeavesTheTimersWorking) {
    sgcl::async::scheduler::stop();   // the timer thread joined: the next timer starts it
    sgcl::async::detail::timers_start_test_hook.store(&refuse_timer_thread);
    EXPECT_THROW((void)sgcl::async::after(1ms), std::system_error);
    sgcl::async::detail::timers_start_test_hook.store(nullptr);
    sgcl::async::event ev = sgcl::async::after(1ms);
    bool fired = false;
    for (int i = 0; i < 5000 && !fired; ++i) {
        fired = ev.is_set();
        if (!fired) {
            std::this_thread::sleep_for(1ms);
        }
    }
    EXPECT_TRUE(fired) << "no timer thread runs";
    sgcl::async::scheduler::stop();
    auto again = sgcl::async::after(1ms);   // started again by the next timer
    again.wait();
    EXPECT_TRUE(again.is_set());
    sgcl::async::scheduler::stop();
}

// A task still running on a worker while scheduler::stop() runs adds a
// timer after the stop joined the timer thread: the stop returns with no
// timer thread (the timer waits in its heap), and the workers' next start
// starts the thread again, which fires it. The add started the thread
// again, and the stop returned with it running (the tests called stop()
// twice to get past it)
TEST(Timer_Test, AStopReturnsWithNoTimerThreadAWorkerStartedDuringIt) {
    static std::atomic<int> phase;   // static: a task left behind by a failed check reads no dead stack
    phase = 0;
    auto& timers = sgcl::async::detail::timers_instance();
    sgcl::async::after(1ms).wait();   // the timer thread running
    EXPECT_TRUE(timers.thread_running());
    sgcl::async::event held;
    auto t = sgcl::async::spawn([](sgcl::async::event& held) -> sgcl::async::task<> {
        phase = 1;
        auto& timers = sgcl::async::detail::timers_instance();
        (void)test_wait::eventually([&] { return !timers.thread_running(); });   // on the worker: the stop joins the timer thread first
        held = sgcl::async::after(1ms);   // a timer while the stop waits for this worker
        phase = 2;
        co_return;
    }(held));
    (void)test_wait::eventually([&] { return phase.load() != 0; });
    EXPECT_EQ(phase.load(), 1);
    sgcl::async::scheduler::stop();
    EXPECT_TRUE(t.done());
    EXPECT_EQ(phase.load(), 2);
    EXPECT_FALSE(timers.thread_running()) << "a worker's timer started the timer thread again during the stop";
    EXPECT_FALSE(held.is_set());
    (void)sgcl::async::scheduler::workers();   // the workers' next start: the timer thread with them
    EXPECT_TRUE(timers.thread_running()) << "the timer left in its heap during the stop waits for an unrelated timer";
    (void)test_wait::eventually([&] { return held.is_set(); });
    EXPECT_TRUE(held.is_set());
    sgcl::async::scheduler::stop();
}

namespace {
    // The join window of Timers::stop() (DESIGN 1090): a timer armed by
    // another thread while the stop joins the timers' thread. The woken hook
    // holds the thread, on the wake the stop's notify makes, until the arm
    // has been made (`armed`): the stop's mark comes before the arm, the
    // thread's exit and the end of the join after it. The stop's wake:
    // scheduler::stop()'s hold taken (before it stops the timers) and, on
    // the kqueue, a wake by a notify since the thread went to sleep towards
    // an hour (nothing else in these tests tells the thread). A window the
    // hook misses (the stop's notify finding the thread out of its sleep,
    // woken by a point an earlier test left: it sees the stop at the top of
    // its loop and never calls the hook) is a failure of the test, `hit`
    // false, never a hang: close() lets the arming thread go after the
    // stop, and the hook waits for the arm only within the hang net
    struct JoinWindow {
        static inline std::atomic<bool> open = {false};    // the next stop's wake starts the arm
        static inline std::atomic<bool> hit = {false};     // the hook held the stop's wake
        static inline std::atomic<bool> go = {false};      // the arming thread's start
        static inline std::atomic<bool> armed = {false};   // its arm made
        static inline std::atomic<uint64_t> notifies = {0};

        static void hook() {
            if (!open.load() || sgcl::async::detail::timers_held.load() == 0) {
                return;
            }
#if SGCL_TIMERS_KQUEUE
            if (sgcl::async::detail::timers_instance().counts().by_notify == notifies.load()) {
                return;   // not the stop's wake
            }
#endif
            if (open.exchange(false)) {
                hit = true;
                go = true;
                (void)test_wait::eventually([] { return armed.load(); });
            }
        }

        // Before the arming thread is made: its start and its arm not given
        static void reset() {
            hit = false;
            go = false;
            armed = false;
        }

        // The thread asleep towards `far` (an hour), the hook set: the next
        // scheduler::stop() opens the window
        static void prepare(uint64_t s0) {
            auto& timers = sgcl::async::detail::timers_instance();
            (void)test_wait::eventually([&] { return timers.counts().sleeps != s0; });
            std::this_thread::sleep_for(5ms);
            notifies = timers.counts().by_notify;
            open = true;
            sgcl::async::detail::timers_woken_test_hook.store(&hook);
        }

        static void close() {
            sgcl::async::detail::timers_woken_test_hook.store(nullptr);
            open = false;
            go = true;   // a window the hook missed: the arm after the stop, and the test fails on `hit`
        }
    };
}

// A plain thread arms a timer while scheduler::stop() joins the timers'
// thread: the stop starts the thread again at the end of the join, and the
// timer fires at its point. The arm saw the thread started (the mark was
// stored after the join), so nothing started it: the timer stayed in its
// heap until another timer was armed, forever in a program that arms no
// other (the review of package 1086, D3)
TEST(Timer_Test, ATimerAddedByAThreadDuringTheStopsJoinStartsTheThreadAgain) {
    auto& timers = sgcl::async::detail::timers_instance();
    JoinWindow::reset();
    const auto s0 = timers.counts().sleeps;
    auto far = after(1h);   // the thread running, asleep towards an hour
    static std::atomic<bool> woke = {false};
    static std::atomic<int64_t> late = {-1};
    woke = false;
    late = -1;
    std::thread plain([] {   // no worker: the shared shard
        while (!JoinWindow::go.load()) {
            std::this_thread::yield();
        }
        const auto when = sgcl::clock::now() + 1ms;
        sgcl::async::event ev = sgcl::async::at(when);
        JoinWindow::armed = true;
        ev.wait();
        late = (sgcl::clock::now() - when).count();
        woke = true;
    });
    JoinWindow::prepare(s0);
    sgcl::async::scheduler::stop();
    JoinWindow::close();
    EXPECT_TRUE(JoinWindow::hit.load()) << "the hook missed the stop's wake";
    EXPECT_TRUE(JoinWindow::armed.load());
    const bool running = timers.thread_running();
    EXPECT_TRUE(running) << "the timer armed during the join waits for another timer";
    if (running) {
        EXPECT_TRUE(eventually([] { return woke.load(); }));   // a net: the defect is forever
        EXPECT_GE(late.load(), 0);                             // not before its point
    }
    sgcl::async::sleep(1ms).wait();   // on a failure: another timer, which starts the thread
    plain.join();
    far.set();
    sgcl::async::scheduler::stop();
}

// A plain thread moves a timer earlier while scheduler::stop() joins the
// timers' thread (Timers::move_earlier, the delay queue's re-arm): the
// stop starts the thread again, and the timer fires at its new point, not
// at the far one
TEST(Timer_Test, ATimerMovedByAThreadDuringTheStopsJoinStartsTheThreadAgain) {
    auto& timers = sgcl::async::detail::timers_instance();
    JoinWindow::reset();
    const auto s0 = timers.counts().sleeps;
    auto far = after(1h);   // the thread running, asleep towards an hour
    static std::atomic<int> fired = {0};
    static std::atomic<bool> moved = {false};
    static std::atomic<int64_t> moved_to = {0};
    fired = 0;
    moved = false;
    tracked_ptr<sgcl::async::detail::Timer> t = sgcl::async::detail::add_timer(sgcl::clock::now() + 2h, tracked_ptr<void>(), [](void*) {
        if (sgcl::clock::now().time_since_epoch().count() >= moved_to.load()) {
            fired.fetch_add(1);
        } else {
            fired.fetch_add(100);   // before its point
        }
    });
    std::thread plain([&t] {
        while (!JoinWindow::go.load()) {
            std::this_thread::yield();
        }
        const auto when = sgcl::clock::now() + 1ms;
        moved_to = when.time_since_epoch().count();
        moved = sgcl::async::detail::timers_instance().move_earlier(*t, when);
        JoinWindow::armed = true;
    });
    JoinWindow::prepare(s0);
    sgcl::async::scheduler::stop();
    JoinWindow::close();
    plain.join();
    EXPECT_TRUE(JoinWindow::hit.load()) << "the hook missed the stop's wake";
    EXPECT_TRUE(moved.load());
    const bool running = timers.thread_running();
    EXPECT_TRUE(running) << "the timer moved during the join waits for another timer";
    if (running) {
        EXPECT_TRUE(eventually([] { return fired.load() != 0; }));   // a net: the defect is two hours
    }
    sgcl::async::sleep(1ms).wait();   // on a failure: another timer, which starts the thread
    EXPECT_TRUE(eventually([] { return fired.load() != 0; }));
    EXPECT_EQ(fired.load(), 1);
    EXPECT_TRUE(timers.heaps_valid());
    far.set();
    sgcl::async::scheduler::stop();
}

// A worker's timer armed while scheduler::stop() joins the timers' thread:
// the stop returns with no timer thread (a worker still running must not
// start it again), the timers marked deferred, and the workers' next start
// starts the thread, which fires the timer
TEST(Timer_Test, AWorkersTimerAddedDuringTheStopsJoinWaitsForTheWorkersNextStart) {
    auto& timers = sgcl::async::detail::timers_instance();
    (void)sgcl::async::scheduler::workers();   // a deferred start of an earlier test taken
    JoinWindow::reset();
    const auto s0 = timers.counts().sleeps;
    auto far = after(1h);
    sgcl::async::event held;
    auto t = sgcl::async::spawn([](sgcl::async::event& held) -> sgcl::async::task<> {
        auto& timers = sgcl::async::detail::timers_instance();
        while (!JoinWindow::go.load() && timers.thread_running()) {   // on a worker: the stop joins the timers' thread before the workers (a window the hook missed: on after the join, not forever)
            std::this_thread::yield();
        }
        held = sgcl::async::after(1ms);
        JoinWindow::armed = true;
        co_return;
    }(held));
    JoinWindow::prepare(s0);
    sgcl::async::scheduler::stop();
    JoinWindow::close();
    EXPECT_TRUE(JoinWindow::hit.load()) << "the hook missed the stop's wake";
    EXPECT_TRUE(t.done());
    EXPECT_TRUE(JoinWindow::armed.load());
    EXPECT_FALSE(timers.thread_running()) << "a worker's timer started the timer thread again during the stop";
    EXPECT_TRUE(sgcl::async::detail::timers_deferred.load()) << "nothing will start the thread for the worker's timer";
    EXPECT_FALSE(held.is_set());
    (void)sgcl::async::scheduler::workers();   // the workers' next start: the timer thread with them
    const bool running = timers.thread_running();
    EXPECT_TRUE(running) << "the timer armed during the join waits for another timer";
    if (running) {
        EXPECT_TRUE(eventually([&] { return held.is_set(); }));
    }
    sgcl::async::sleep(1ms).wait();   // on a failure: another timer, which starts the thread
    EXPECT_TRUE(eventually([&] { return held.is_set(); }));
    far.set();
    sgcl::async::scheduler::stop();
}

// The restart at the end of the join refused (std::system_error from the
// thread's start: the process at its limit of threads): scheduler::stop()
// throws nothing, no thread runs, and the next add starts the thread (the
// add reads the timers stopped), which fires both timers once
TEST(Timer_Test, ARestartRefusedAtTheEndOfTheJoinLeavesTheTimerToTheNextAdd) {
    auto& timers = sgcl::async::detail::timers_instance();
    JoinWindow::reset();
    static std::atomic<int> fired_a = {0}, fired_b = {0}, launches = {0};
    fired_a = 0;
    fired_b = 0;
    launches = 0;
    const auto s0 = timers.counts().sleeps;
    auto far = after(1h);
    std::thread plain([] {
        while (!JoinWindow::go.load()) {
            std::this_thread::yield();
        }
        (void)sgcl::async::detail::add_timer(sgcl::clock::now() + 1ms, tracked_ptr<void>(), [](void*) { fired_a.fetch_add(1); });
        JoinWindow::armed = true;
    });
    JoinWindow::prepare(s0);
    sgcl::async::detail::timers_start_test_hook.store([]() noexcept {
        return launches.fetch_add(1) == 0 && refuse_timer_thread();   // the stop's restart
    });
    EXPECT_NO_THROW(sgcl::async::scheduler::stop());
    JoinWindow::close();
    plain.join();
    EXPECT_TRUE(JoinWindow::hit.load()) << "the hook missed the stop's wake";
    EXPECT_EQ(launches.load(), 1);   // the restart, refused
    EXPECT_FALSE(timers.thread_running());
    EXPECT_EQ(fired_a.load(), 0);
    (void)sgcl::async::detail::add_timer(sgcl::clock::now() + 1ms, tracked_ptr<void>(), [](void*) { fired_b.fetch_add(1); });
    sgcl::async::detail::timers_start_test_hook.store(nullptr);
    EXPECT_EQ(launches.load(), 2);   // the next add started the thread
    EXPECT_TRUE(timers.thread_running());
    EXPECT_TRUE(eventually([] { return fired_a.load() != 0 && fired_b.load() != 0; }));
    sgcl::async::sleep(5ms).wait();   // a pass after both: neither again
    EXPECT_EQ(fired_a.load(), 1);
    EXPECT_EQ(fired_b.load(), 1);
    EXPECT_TRUE(timers.heaps_valid());
    far.set();
    sgcl::async::scheduler::stop();
}

// An add whose look after its push finds the stop ended and whose start of
// the thread is refused (std::system_error: the process at its limit of
// threads) throws with its timer cancelled: the error means nothing armed,
// as an add refused before its push. The timer used to stay in its heap and
// fire at the next start (the review of 1090, D1: 6 of 10 such adds fired;
// for a task's sleep a second resume of its frame). The window is forced:
// timers_pushed_test_hook stops the timers between the add's push and that
// look, and the start the look makes is refused, five adds in a row, each
// one throwing with its push counted and no thread running after it. Then
// the thread started cleanly and a timer later than all of theirs: none of
// theirs fired. The time is a manual clock's, moved only after the adds:
// no timer of theirs comes due while an add waits in its window, however
// long the adding thread is held there (the review of 1108, D1: on the
// steady clock an adder held 20 ms before the hook's stop saw its timer
// fired, the add's correct second branch, and the test failed). The test
// used to race a stopping thread against the adds
// and count on a stop landing in those few instructions, with every second
// start refused: the stop's own restarts took the refused starts, and in
// the assertion and sanitizer builds the whole hang net brought at most two
// adds refused after their push, mostly none (DESIGN 1108)
TEST(Timer_Test, AnAddRefusedAfterItsPushLeavesNothingArmed) {
    sgcl::async::manual_clock clk;
    clk.install();
    auto& timers = sgcl::async::detail::timers_instance();
    static std::atomic<std::thread::id> adder;
    static std::atomic<bool> stop_in_window = {false}, refuse = {false};
    static std::atomic<int> refused = {0}, fired = {0};
    adder = std::this_thread::get_id();
    stop_in_window = false;
    refuse = false;
    refused = 0;
    fired = 0;
    sgcl::async::detail::timers_pushed_test_hook.store([] {
        if (std::this_thread::get_id() == adder.load() && stop_in_window.exchange(false)) {
            sgcl::async::detail::timers_instance().stop();   // the thread joined between the push and the look after it
            refuse = true;
        }
    });
    sgcl::async::detail::timers_start_test_hook.store([]() noexcept {
        if (std::this_thread::get_id() == adder.load() && refuse.exchange(false)) {
            refused.fetch_add(1);
            return refuse_timer_thread();
        }
        return false;
    });
    for (int i = 0; i < 5; ++i) {
        const auto a0 = timers.counts().added;
        stop_in_window = true;
        EXPECT_THROW((void)sgcl::async::detail::add_timer(sgcl::clock::now() + 20ms, tracked_ptr<void>(), [](void*) { fired.fetch_add(1); }),
                     std::system_error);
        EXPECT_FALSE(stop_in_window.load()) << "the hook missed the add";
        EXPECT_EQ(refused.load(), i + 1) << "the look after the push started no thread";
        EXPECT_EQ(timers.counts().added, a0 + 1) << "the add threw before its push";
        EXPECT_FALSE(timers.thread_running());
    }
    sgcl::async::detail::timers_pushed_test_hook.store(nullptr);
    sgcl::async::detail::timers_start_test_hook.store(nullptr);
    static std::atomic<bool> last = {false};
    last = false;
    (void)sgcl::async::detail::add_timer(sgcl::clock::now() + 50ms, tracked_ptr<void>(), [](void*) { last = true; });   // later than every timer of the loop: the pass that fires it has fired them
    EXPECT_TRUE(timers.thread_running());
    EXPECT_EQ(fired.load(), 0) << "a timer of the loop fired before the clock moved";
    clk.advance(50ms);   // every timer of the loop due, and the last one
    EXPECT_TRUE(eventually([] { return last.load(); }));
    EXPECT_EQ(fired.load(), 0) << "a timer fired whose add threw";
    EXPECT_TRUE(timers.heaps_valid());
    sgcl::async::scheduler::stop();
}

// The other end of the same refusal: an add whose timer the thread fired
// before the stop between its push and its look (the hook waits for the
// fire), and whose start of the thread at that look is refused, returns
// without the error: its timer out of its heap, the arm was served
// (DESIGN 1090, round 1). It fired once, and not again at the next start
TEST(Timer_Test, AnAddWhoseTimerFiredBeforeItsRefusedStartReturns) {
    auto& timers = sgcl::async::detail::timers_instance();
    static std::atomic<std::thread::id> adder;
    static std::atomic<bool> stop_in_window = {false}, refuse = {false}, waited = {false};
    static std::atomic<int> refused = {0}, fired = {0};
    adder = std::this_thread::get_id();
    stop_in_window = true;
    refuse = false;
    waited = false;
    refused = 0;
    fired = 0;
    auto far = sgcl::async::detail::add_timer(sgcl::clock::now() + 1h, tracked_ptr<void>(), [](void*) {});   // the thread running before the add
    ASSERT_TRUE(timers.thread_running());
    sgcl::async::detail::timers_pushed_test_hook.store([] {
        if (std::this_thread::get_id() == adder.load() && stop_in_window.exchange(false)) {
            waited = eventually([] { return fired.load() != 0; });   // the thread fires the due timer: out of its heap
            sgcl::async::detail::timers_instance().stop();
            refuse = true;
        }
    });
    sgcl::async::detail::timers_start_test_hook.store([]() noexcept {
        if (std::this_thread::get_id() == adder.load() && refuse.exchange(false)) {
            refused.fetch_add(1);
            return refuse_timer_thread();
        }
        return false;
    });
    EXPECT_NO_THROW((void)sgcl::async::detail::add_timer(sgcl::clock::now(), tracked_ptr<void>(), [](void*) { fired.fetch_add(1); }));
    sgcl::async::detail::timers_pushed_test_hook.store(nullptr);
    sgcl::async::detail::timers_start_test_hook.store(nullptr);
    EXPECT_TRUE(waited.load()) << "the thread never fired the due timer";
    EXPECT_EQ(refused.load(), 1) << "the look after the push started no thread";
    EXPECT_FALSE(timers.thread_running());
    static std::atomic<bool> last = {false};
    last = false;
    (void)sgcl::async::detail::add_timer(sgcl::clock::now() + 5ms, tracked_ptr<void>(), [](void*) { last = true; });   // the next start, and a pass after it
    EXPECT_TRUE(eventually([] { return last.load(); }));
    EXPECT_EQ(fired.load(), 1);
    EXPECT_TRUE(timers.heaps_valid());
    far->cancelled.store(true, std::memory_order_release);   // its owner's cancel: not left to later tests
    sgcl::async::detail::timer_cancelled(*far);
    sgcl::async::scheduler::stop();
}

// A move earlier whose start of the thread is refused (std::system_error:
// the process at its limit of threads; the look after the move, DESIGN 1046)
// throws nothing and leaves the timer moved in its heap, armed for the next
// start: its owner armed it by an earlier call that succeeded (a delay
// queue's timer serves the elements inserted before), so the move never
// undoes that arm. The next start fires it once, at its new point. It threw
// before this package (the delay queue's arm with its timer moved and its
// time stale) and was cancelled in round 1 of it (the queue's earlier
// elements never served: the re-review of 1090, R1-D1)
TEST(Timer_Test, AMoveRefusedItsStartStaysArmedForTheNextStart) {
    auto& timers = sgcl::async::detail::timers_instance();
    static std::atomic<int> fired = {0};
    static std::atomic<int64_t> fired_at = {0};
    fired = 0;
    fired_at = 0;
    auto t = sgcl::async::detail::add_timer(sgcl::clock::now() + 1h, tracked_ptr<void>(), [](void*) {
        fired_at = sgcl::clock::now().time_since_epoch().count();
        fired.fetch_add(1);
    });
    sgcl::async::scheduler::stop();   // the thread joined: the move's look starts it
    EXPECT_FALSE(timers.thread_running());
    const auto to = sgcl::clock::now() + 5ms;
    sgcl::async::detail::timers_start_test_hook.store(&refuse_timer_thread);
    bool moved = false;
    EXPECT_NO_THROW(moved = timers.move_earlier(*t, to));
    sgcl::async::detail::timers_start_test_hook.store(nullptr);
    EXPECT_TRUE(moved);
    EXPECT_FALSE(t->cancelled.load());
    EXPECT_FALSE(timers.thread_running());
    EXPECT_EQ(fired.load(), 0);
    sgcl::async::sleep(1ms).wait();   // the next start, by another timer
    EXPECT_TRUE(eventually([] { return fired.load() != 0; }));   // a net: the defect is never (or an hour)
    sgcl::async::sleep(5ms).wait();   // a pass after it: not again
    EXPECT_EQ(fired.load(), 1);
    EXPECT_GE(fired_at.load(), to.time_since_epoch().count());     // not before its new point
    EXPECT_TRUE(timers.heaps_valid());
    sgcl::async::scheduler::stop();
}

// Two scheduler::stop() at once (scheduler.h: two may overlap): the second
// waits for the first's join of the timers' thread and returns, rather than
// joining the same thread again (DESIGN 1090; on the old code
// std::thread::join threw std::system_error, "Invalid argument", out of the
// second stop, 5 of 5 rounds of a probe on macOS; two pthread_joins of one
// thread are undefined). The hook holds the thread in its last wake until
// both stops have taken their hold, and 50 ms more, so that the second
// reaches the timers' stop while the first joins: the margin decides only
// whether the old code is caught, never the new code's result
TEST(Timer_Test, TwoStopsAtOnceJoinTheThreadOnce) {
    auto& timers = sgcl::async::detail::timers_instance();
    static std::atomic<bool> holding = {false};
    holding = false;
    const auto s0 = timers.counts().sleeps;
    auto far = after(1h);
    (void)eventually([&] { return timers.counts().sleeps != s0; });
    sgcl::async::detail::timers_woken_test_hook.store([] {
        if (holding.exchange(false)) {
            while (sgcl::async::detail::timers_held.load() < 2) {
                std::this_thread::yield();
            }
            std::this_thread::sleep_for(50ms);
        }
    });
    holding = true;
    std::atomic<int> threw = {0};
    auto stopper = [&threw] {
        try {
            sgcl::async::scheduler::stop();
        } catch (const std::exception&) {
            threw.fetch_add(1);
        }
    };
    std::thread a(stopper);
    std::thread b(stopper);
    a.join();
    b.join();
    sgcl::async::detail::timers_woken_test_hook.store(nullptr);
    EXPECT_FALSE(holding.load());   // the hook held the thread
    EXPECT_EQ(threw.load(), 0) << "the timers' thread joined twice";
    EXPECT_FALSE(timers.thread_running());
    auto again = sgcl::async::after(1ms);   // started again by the next timer
    again.wait();
    EXPECT_TRUE(again.is_set());
    far.set();
    sgcl::async::scheduler::stop();
}

// An add's bit and the pass's read of the bits are one side each of a
// Dekker pair with _next (DESIGN 560): with a release set and an acquire
// read, an add of a short sleep from a thread could see the thread's old
// point (earlier than its own: nothing to lower) while the pass skipped its
// shard, and the timer thread slept to Never with the timer due. The
// fuzzer's retry_policy input (sleeps of 416 ns on one thread) hung after
// some 15 000 sleeps; 400 000 sleeps of 400 ns (about 0.7 s) stalled in 4
// runs of 6 on the old code (Apple M, Release), in none on the new. A
// watcher counts the stalls (no sleep ended for a second) and ends one by a
// timer of its own, whose add wakes the thread; the loop stops at the
// first: none may happen. Under a sanitizer a quarter of the sleeps. The
// stall the defect makes is for good, so the second is a net and not a
// measure: 10 s here (times the sanitizer's slowdown), where a loaded
// machine's pause of a second was taken for one
TEST(Timer_Test, ShortSleepsFromAThreadNeverStall) {
#if defined(SGCL_ASAN) || defined(SGCL_TSAN)
    constexpr int Sleeps = 100000;
#else
    constexpr int Sleeps = 400000;
#endif
    std::atomic<int> done{0};
    std::atomic<bool> finished{false};
    std::atomic<int> stalls{0};
    const auto stall = std::chrono::duration_cast<Clock::duration>(10s * sanitizer::slowdown);
    std::thread watcher([&] {
        int last = -1;
        auto since = Clock::now();
        while (!finished.load()) {
            std::this_thread::sleep_for(10ms);
            const int now = done.load();
            if (now != last) {
                last = now;
                since = Clock::now();
            } else if (Clock::now() - since > stall) {
                stalls.fetch_add(1);
                sgcl::async::sleep(1ns).wait();   // its add wakes the timer thread, which fires both
                since = Clock::now();
            }
        }
    });
    for (int i = 0; i < Sleeps && stalls.load() == 0; ++i) {
        sgcl::async::sleep(400ns).wait();
        done.fetch_add(1);
    }
    finished.store(true);
    watcher.join();
    EXPECT_EQ(stalls.load(), 0);
}

namespace {
    // n inserts into a delay queue, each a nanosecond earlier than the last,
    // two seconds ahead (benchmarks/async/delay.cpp, delay_insert_earlier:
    // an hour; here near enough that the thread is not asleep towards an
    // earlier timer another test left), the
    // timers' thread asleep towards the first: per insert, the arms of the
    // queue's timer (delay_timer_arms: a move in place counts as one; the
    // Timer objects made are `added`), the adds' triggers of the thread's
    // wake, and the thread's sleeps, waits and what ended them
    struct EarlierCounts {
        double arms, added, moved, triggers, sleeps, waits, by_notify, by_point;
    };

    EarlierCounts insert_earlier(size_t n, bool manual) {
        sgcl::async::manual_clock clk;
        if (manual) {
            clk.install();
        }
        auto& timers = sgcl::async::detail::timers_instance();
        sgcl::async::delay_queue<uint64_t> q;
        static int round = 0;
        const sgcl::time_point at = sgcl::clock::now() + 2s - std::chrono::milliseconds(50 * ++round);   // earlier than every round before (the cancelled timers of the last stay in the heaps until swept) and than what other tests leave armed, mostly
        q.insert(n, at + 1ns);                                         // the thread started, asleep towards it
        EXPECT_TRUE(eventually([&] { return timers.counts().waits != 0 || timers.counts().sleeps != 0; }));
        const auto c0 = timers.counts();
        const uint64_t a0 = sgcl::async::detail::delay_timer_arms.load();
        for (size_t i = 0; i < n; ++i) {
            q.insert(i, at - std::chrono::nanoseconds(i));
        }
        const auto c1 = timers.counts();
        const uint64_t a1 = sgcl::async::detail::delay_timer_arms.load();
        q.close();
        const double d = double(n);
        return EarlierCounts{double(a1 - a0) / d, double(c1.added - c0.added) / d, double(c1.moved - c0.moved) / d, double(c1.triggers - c0.triggers) / d, double(c1.sleeps - c0.sleeps) / d,
                             double(c1.waits - c0.waits) / d, double(c1.by_notify - c0.by_notify) / d, double(c1.by_point - c0.by_point) / d};
    }
}

// The cost of an earlier deadline, counted (DESIGN 1046): n and 4n inserts
// into a delay queue, each earlier than the last, on the steady clock and on
// a manual one. Each insert arms the queue's timer by moving it earlier in
// its heap: no new Timer (before: one each, the old one cancelled). The
// adds tell the thread once per sleep at most (before: 1.5 triggers a sleep,
// 0.41 to 0.51 an insert, the thread woken for every third; now 0.003 to
// 0.02, measured at load 17), a guarantee of the protocol, not of the
// scheduling: a trigger takes the _wake.asleep the thread raised for one sleep
// (Timers::_lower). Nothing is due in two seconds: no wake by a point
TEST(Timer_Test, AnEarlierDeadlineCounted) {
    for (bool manual : {false, true}) {
        for (size_t n : {size_t(10000), size_t(40000)}) {
            const auto c = insert_earlier(n, manual);
            std::printf("earlier %s n=%zu arms=%.4f added=%.4f moved=%.4f triggers=%.4f sleeps=%.4f waits=%.4f by_notify=%.4f by_point=%.4f\n", manual ? "manual" : "steady", n,
                        c.arms, c.added, c.moved, c.triggers, c.sleeps, c.waits, c.by_notify, c.by_point);
            EXPECT_EQ(c.arms, 1.0);
            EXPECT_EQ(c.added, 0.0);
            EXPECT_EQ(c.moved, 1.0);
            EXPECT_EQ(c.by_point, 0.0);
#if SGCL_TIMERS_KQUEUE
            EXPECT_LE(c.triggers, c.sleeps + 1.0 / double(n));   // one sleep's _wake.asleep may have been raised before the count
#endif
        }
    }
}

// A timer moved earlier in its heap (Timers::move_earlier, the delay
// queue's one timer, DESIGN 1046) at its boundaries: a timer in its heap
// moves and fires at its new point, moved from another thread than the one
// that added it (another shard's lock); a point not earlier and a cancelled
// timer are refused, a fired one (out of its heap) and a swept one too, and
// the caller adds a new timer then; the heaps keep their order and every
// timer its place through moves, pops and sweeps (heaps_valid). On the
// manual clock: the moved timer is the earliest of the heaps until the
// clock reaches its point, and fires then, not a nanosecond before. On the
// steady clock the test asserted that the main thread reached the look at
// the heaps within 20 ms of its start; under the thread sanitizer the
// move came 24 to 112 ms after it (unoptimized, load 43; 30 to 61 ms in
// the optimized build's failures at load 100), the thread had fired the
// timer by the look, and the earliest point was the shared shard's hour
// (DESIGN 1124)
TEST(Timer_Test, ATimerMovedEarlierInItsHeap) {
    sgcl::async::manual_clock clk;
    clk.install();
    auto& timers = sgcl::async::detail::timers_instance();
    static std::atomic<int> fired = {0};
    fired = 0;
    void (*bump)(void*) = [](void*) { fired.fetch_add(1); };
    const auto t0 = clk.now();
    auto on_worker = spawn([](void (*f)(void*), sgcl::time_point at) -> task<tracked_ptr<sgcl::async::detail::Timer>> {
        co_return sgcl::async::detail::add_timer(at, tracked_ptr<void>(), f);   // a worker's shard
    }(bump, t0 + 2h));
    tracked_ptr<sgcl::async::detail::Timer> far = on_worker.wait();
    sgcl::vector<tracked_ptr<sgcl::async::detail::Timer>> others;   // the shared shard's, from this thread
    for (int i = 0; i < 200; ++i) {                                // past a sweep's 64, half cancelled: the heap made again between the moves
        others.push_back(sgcl::async::detail::add_timer(t0 + 3h + std::chrono::seconds(i), tracked_ptr<void>(), bump));
        if (i % 2) {
            others.back()->cancelled.store(true, std::memory_order_release);
            sgcl::async::detail::timer_cancelled(*others.back());
        }
    }
    EXPECT_TRUE(timers.heaps_valid());
    const auto before = timers.counts();
    EXPECT_FALSE(timers.move_earlier(*far, t0 + 2h));              // not earlier
    EXPECT_FALSE(timers.move_earlier(*far, t0 + 3h));              // later
    EXPECT_FALSE(timers.move_earlier(*others[1], t0 + 1h));        // cancelled
    EXPECT_TRUE(timers.move_earlier(*others[198], t0 + 1h));       // the last added, to the top of its heap
    EXPECT_TRUE(timers.heaps_valid());
    EXPECT_TRUE(timers.move_earlier(*far, t0 + 20ms));             // the worker's shard, from the main thread
    EXPECT_TRUE(timers.heaps_valid());
    EXPECT_EQ(timers.counts().moved - before.moved, 2u);
    EXPECT_EQ(timers.counts().added - before.added, 0u);
    EXPECT_LE(sgcl::async::detail::timers_earliest(), t0 + 20ms);  // the earliest of the heaps (a timer another test left may be earlier), not the shared shard's hour
    clk.advance_to(t0 + 20ms - 1ns);
    EXPECT_EQ(fired.load(), 0);                                    // never before its point
    clk.advance_to(t0 + 20ms);                                     // returns once the timers due by then have fired
    EXPECT_EQ(fired.load(), 1);
    EXPECT_FALSE(timers.move_earlier(*far, t0 + 10ms));            // fired: out of its heap
    EXPECT_EQ(far->place, UINT32_MAX);
    EXPECT_TRUE(timers.heaps_valid());
    for (auto& t : others) {
        t->cancelled.store(true, std::memory_order_release);
        sgcl::async::detail::timer_cancelled(*t);
    }
    for (int i = 0; i < 600; ++i) {                                // a heap twice its live size is swept at the next add
        auto t = sgcl::async::detail::add_timer(t0 + 4h, tracked_ptr<void>(), bump);
        t->cancelled.store(true, std::memory_order_release);
        sgcl::async::detail::timer_cancelled(*t);
    }
    EXPECT_EQ(others[0]->place, UINT32_MAX);                       // swept: in no heap
    EXPECT_FALSE(timers.move_earlier(*others[0], t0 + 1h));
    EXPECT_TRUE(timers.heaps_valid());
    EXPECT_EQ(fired.load(), 1);
    sgcl::async::scheduler::stop();
}

// A timer moved earlier while the thread is joined (scheduler::stop()):
// the move starts the thread, as an add does, and the timer fires at its
// new point, not at the far one
TEST(Timer_Test, ATimerMovedEarlierWithTheThreadStoppedStartsIt) {
    auto& timers = sgcl::async::detail::timers_instance();
    static std::atomic<int> fired = {0};
    fired = 0;
    auto t = sgcl::async::detail::add_timer(sgcl::clock::now() + 1h, tracked_ptr<void>(), [](void*) { fired.fetch_add(1); });
    sgcl::async::scheduler::stop();
    EXPECT_FALSE(timers.thread_running());
    EXPECT_TRUE(timers.move_earlier(*t, sgcl::clock::now() + 5ms));
    EXPECT_TRUE(timers.thread_running());
    EXPECT_TRUE(eventually([] { return fired.load() != 0; }));      // a net: the defect is an hour
    EXPECT_EQ(fired.load(), 1);
    sgcl::async::scheduler::stop();
}

// An earlier point added while the thread is awake after a wake: the add
// makes no call (the thread is not asleep), and the thread, which reads
// _next before it sleeps again, arms the new point without a pass over the
// heaps (DESIGN 1046). Told by the passes, not the clock (the test hook
// counts them after each): A at 40 ms wakes the thread; B at 10 ms, added
// in the hook of that wake, fires before A and in the first pass after the
// wake, its call seeing the count the hook saw (the thread before made a
// pass at the wake, and B fired in the second); between the wake and B's
// point the thread sleeps towards B, once or twice (below), and makes no
// pass (a sleep towards an earlier target A or the hour ends at once,
// _next being earlier, and the thread would go round without a wait); one
// trigger at most, A's. On the manual
// clock, so that B's point stays more than NearPoint (1 ms) ahead of the
// thread's look whatever the hook's thread costs: on the steady clock a
// hook that returned within 1 ms of B's point (its thread's end and join
// took about 10 ms under the thread sanitizer at load 40 to 100) sent the
// thread into the pass that a point so near takes by design, before B was
// due, and B fired in the second pass (DESIGN 1124)
TEST(Timer_Test, AnEarlierPointAddedWhileTheThreadIsAwakeIsArmedWithoutAPass) {
    sgcl::async::manual_clock clk;
    clk.install();
    auto& timers = sgcl::async::detail::timers_instance();
    const auto s0 = timers.counts().sleeps;
    auto far = after(1h);                                        // the thread asleep towards an hour
    EXPECT_TRUE(eventually([&] { return timers.counts().sleeps != s0; }));
    static std::atomic<int> passes = {0}, a_pass = {-1}, b_pass = {-1}, add_pass = {-1};
    static std::atomic<uint64_t> woken_sleeps = {0};
    static std::atomic<bool> armed = {false}, hooked = {false};
    passes = 0;
    a_pass = -1;
    b_pass = -1;
    add_pass = -1;
    hooked = false;
    struct Unhook {
        ~Unhook() {   // on every way out, a failed ASSERT's included
            sgcl::async::detail::timers_woken_test_hook.store(nullptr);
            sgcl::async::detail::timers_test_hook.store(nullptr);
        }
    } unhook;
    sgcl::async::detail::timers_test_hook.store([] { passes.fetch_add(1); });
    sgcl::async::detail::timers_woken_test_hook.store([] {
        if (armed.exchange(false)) {
            add_pass = passes.load();
            woken_sleeps = sgcl::async::detail::timers_instance().counts().sleeps;
            std::thread([] {   // a thread that is no worker: the shared shard
                (void)sgcl::async::detail::add_timer(sgcl::clock::now() + 10ms, tracked_ptr<void>(), [](void*) { b_pass = passes.load(); });
            }).join();
            hooked = true;
        }
    });
    const auto t0 = clk.now();
    const auto c0 = timers.counts();
    armed = true;
    // A wakes the thread: its add takes down the flag the thread raised for
    // its sleep and triggers. An add that finds the thread not yet in its
    // wait (held since its last wake) makes no call, and on the manual clock
    // nothing else wakes it: the next A, a nanosecond earlier, finds it asleep
    const auto give_up = std::chrono::steady_clock::now() + test_wait::hang_net();
    for (int k = 0;; ++k) {
        (void)sgcl::async::detail::add_timer(t0 + 40ms - std::chrono::nanoseconds(k), tracked_ptr<void>(), [](void*) { a_pass = passes.load(); });
        if (eventually([] { return hooked.load(); }, 5ms)) {
            break;
        }
        ASSERT_LT(std::chrono::steady_clock::now(), give_up) << "no wake of the timers' thread";
    }
    EXPECT_TRUE(eventually([&] { return timers.counts().sleeps != woken_sleeps.load(); }));   // the thread at its next sleep
    std::this_thread::sleep_for(5ms);                            // a thread going round without a wait would have counted more sleeps by now (not the assertion)
    // The sleeps since the wake: one towards B, and at most one more for a
    // stale trigger. Timers::_sleep raises _wake.asleep, counts the sleep,
    // then looks at _next: an A whose add falls between the count and the
    // look is seen by both, the thread returns without its wait and the
    // trigger's user event stays set, so its next wait (towards B, after
    // the hook) returns at once and it sleeps again, without a pass (a
    // trigger seen stale is one spurious wake). One such trigger at most:
    // the triggers are asserted <= 1 below. A wait interrupted by a signal
    // would add one more; nothing in this test or in the timers sends one
    const uint64_t slept = timers.counts().sleeps - woken_sleeps.load();
    EXPECT_GE(slept, 1u);
    EXPECT_LE(slept, 2u);
    EXPECT_EQ(passes.load(), add_pass.load());                   // and no pass
    clk.advance_to(t0 + 10ms);                                   // B's point: the manual time stood at t0 when the hook read it
    EXPECT_GE(b_pass.load(), 0);
    EXPECT_EQ(a_pass.load(), -1);
    clk.advance_to(t0 + 40ms);
    sgcl::async::detail::timers_woken_test_hook.store(nullptr);
    sgcl::async::detail::timers_test_hook.store(nullptr);
    const auto c1 = timers.counts();
    ASSERT_GE(b_pass.load(), 0);
    ASSERT_GE(a_pass.load(), 0);
    EXPECT_LT(b_pass.load(), a_pass.load());                    // B first
    EXPECT_EQ(b_pass.load(), add_pass.load());                  // in the first pass after the wake
#if SGCL_TIMERS_KQUEUE
    EXPECT_LE(c1.triggers - c0.triggers, 1u);                    // an A's: B's add, the thread awake, made no call (an advance's notify is no trigger)
#endif
    far.set();
    sgcl::async::scheduler::stop();
}

namespace {
    // Two adders at once (TwoThreadsAddingEarlierPointsAtOnce): the k-th
    // number taken is a timer at base - k us, so each add's point is
    // earlier than every point taken before it, the other thread's too
    constexpr int TwoAdds = 2000;   // per thread
    std::atomic<int> two_seq = {0};
    std::atomic<int> two_fired_at[2 * TwoAdds];
    std::atomic<int> two_fires[2 * TwoAdds];

    struct TwoRec {
        int k;
    };

    void two_fire(void* p) {
        const int k = static_cast<TwoRec*>(p)->k;
        two_fires[k].fetch_add(1);
        two_fired_at[k].store(two_seq.fetch_add(1));
    }

    // Numbers taken from `next` while they last, a timer added for each; the
    // numbers this adder took, in its order, into `mine`
    void add_earlier(std::atomic<int>& next, std::atomic<bool>& go, sgcl::time_point base, std::vector<int>& mine) {
        while (!go.load()) {
            std::this_thread::yield();
        }
        for (;;) {
            const int k = next.fetch_add(1);
            if (k >= 2 * TwoAdds) {
                return;
            }
            tracked_ptr<TwoRec> r = make_tracked<TwoRec>();
            r->k = k;
            (void)sgcl::async::detail::add_timer(base - std::chrono::microseconds(k), r, &two_fire);
            mine.push_back(k);
        }
    }

    sgcl::async::task<> add_earlier_on_a_worker(std::atomic<int>* next, std::atomic<bool>* go, sgcl::time_point base, std::vector<int>* mine) {
        add_earlier(*next, *go, base, *mine);   // a worker's shard: its own lock
        co_return;
    }
}

// Two threads add timers at once, a plain thread (the shared shard) and a
// worker (a shard of its own), each point earlier than every point taken
// before it, the other thread's included, while the timers' thread sleeps
// towards an hour (the 1046 review's gap (i)). Every timer fires once, all
// in the order of their points (so each thread's in the reverse of its
// adds): they fire in one pass, at a manual clock's step past them all.
// The bound of the protocol on what the adds cost the thread, counted from
// before the adds to after the step: a trigger is made only by the add that
// takes down the flag the thread raises once a sleep (Timers::_lower, the
// kqueue), so the triggers are at most the sleeps counted in the window and
// one raised before it (the counts read after the step, which waits for the
// thread under _m, so that a sleep whose flag was taken is counted); on
// the condition variable each lowering add notifies, at most one an add.
// The waits are at most the sleeps and one (a sleep may end before its
// wait, an add having lowered _next). Each add lowers _next but when the
// other thread's add got lower first; Timers counts no lowering, so the
// bound is on what follows from them, the triggers
TEST(Timer_Test, TwoThreadsAddingEarlierPointsAtOnce) {
    auto& timers = sgcl::async::detail::timers_instance();
    sgcl::async::scheduler::stop();   // the cancelled timers other tests left swept (Timers::stop): none holds _next under the adds' points
    const auto s0 = timers.counts().sleeps;
    auto far = after(1h);
    EXPECT_TRUE(eventually([&] { return timers.counts().sleeps != s0; }));   // the thread asleep, or on its way into the wait
    const sgcl::time_point base = sgcl::clock::now() + 30min;
    two_seq = 0;
    for (int k = 0; k < 2 * TwoAdds; ++k) {
        two_fires[k] = 0;
        two_fired_at[k] = -1;
    }
    std::atomic<int> next = {0};
    std::atomic<bool> go = {false};
    std::vector<int> on_thread, on_worker;
    const auto c0 = timers.counts();
    auto worker = spawn(add_earlier_on_a_worker(&next, &go, base, &on_worker));
    std::thread plain([&] { add_earlier(next, go, base, on_thread); });
    go = true;
    plain.join();
    worker.wait();
    ASSERT_EQ(on_thread.size() + on_worker.size(), size_t(2 * TwoAdds));
    {
        sgcl::async::manual_clock clk;   // the time stopped at the steady clock's now, half an hour before the points
        clk.install();
        EXPECT_EQ(two_seq.load(), 0) << "a timer fired before its point";
        clk.advance_to(base + 1ms);
    }
    // The counts read after the step, whose change of the clock waits for the
    // thread under _m (Timers::clock_changed): every sleep whose flag an add's
    // trigger took has its count in by then (_sleep raises _wake.asleep and
    // then counts the sleep; read before the step, the last of them could be
    // counted after the read). The +1 is the flag raised before c0
    const auto c1 = timers.counts();
    std::printf("two adders: %zu and %zu adds, triggers %llu, sleeps %llu, waits %llu, by_notify %llu, by_point %llu\n", on_thread.size(), on_worker.size(),
                (unsigned long long)(c1.triggers - c0.triggers), (unsigned long long)(c1.sleeps - c0.sleeps), (unsigned long long)(c1.waits - c0.waits),
                (unsigned long long)(c1.by_notify - c0.by_notify), (unsigned long long)(c1.by_point - c0.by_point));
    EXPECT_EQ(c1.added - c0.added, uint64_t(2 * TwoAdds));
#if SGCL_TIMERS_KQUEUE
    EXPECT_LE(c1.triggers - c0.triggers, c1.sleeps - c0.sleeps + 1);
#else
    EXPECT_LE(c1.triggers - c0.triggers, uint64_t(2 * TwoAdds));
#endif
    EXPECT_LE(c1.waits - c0.waits, c1.sleeps - c0.sleeps + 1);
    EXPECT_EQ(two_seq.load(), 2 * TwoAdds);
    for (int k = 0; k < 2 * TwoAdds; ++k) {
        EXPECT_EQ(two_fires[k].load(), 1) << "timer " << k;
        EXPECT_EQ(two_fired_at[k].load(), 2 * TwoAdds - 1 - k) << "timer " << k << ": the points' order is the reverse of the taking";
    }
    for (const std::vector<int>* mine : {&on_thread, &on_worker}) {
        for (size_t i = 1; i < mine->size(); ++i) {
            EXPECT_GT(two_fired_at[(*mine)[i - 1]].load(), two_fired_at[(*mine)[i]].load()) << "a thread's timers out of their points' order";
        }
    }
    far.set();
    sgcl::async::scheduler::stop();
}

namespace {
    // The timers' thread's steps after a move (AMoveWithinNearPointTakesAPass):
    // a return from its sleep (the woken hook), a pass (the pass hook, after
    // the pass), the moved timer's call (inside a pass), each with the steady
    // clock's time; written by that thread alone
    enum : int {
        Woken = 1,
        Passed = 2,
        Fired = 3
    };
    constexpr int NearLog = 1 << 12;
    std::atomic<int> near_n = {0};
    std::atomic<int> near_kind[NearLog];
    std::atomic<sgcl::time_point::rep> near_at[NearLog];
    std::atomic<bool> near_moved = {false};
    std::atomic<int> near_fires = {0};

    void near_log(int kind) {
        const int i = near_n.fetch_add(1);
        if (i < NearLog) {
            near_at[i].store(sgcl::clock::now().time_since_epoch().count());
            near_kind[i].store(kind);
        }
    }
}

// A timer moved to within NearPoint (1 ms) of now (the 1046 review's gap
// (ii); src/async/timer.cpp, Timers::_run: a point that near takes a pass
// rather than a sleep towards it): the thread, asleep towards an hour, woken
// by the move's trigger, reads the moved point and goes through the heaps at
// once, and the timer fires once, not before its point, with no trigger but
// the move's. The woken hook waits until the move has returned, so the
// thread's read of _next after it sees the moved point whatever woke it;
// every such wake before the fire is followed by the pass (or by the call
// inside it), never by another sleep. Told by the thread's own steps, not
// by the clock
TEST(Timer_Test, AMoveWithinNearPointTakesAPass) {
    auto& timers = sgcl::async::detail::timers_instance();
    sgcl::async::scheduler::stop();   // the cancelled timers other tests left swept
    near_fires = 0;
    near_moved = false;
    const auto s0 = timers.counts().sleeps;
    auto t = sgcl::async::detail::add_timer(sgcl::clock::now() + 1h, tracked_ptr<void>(), [](void*) {
        near_log(Fired);   // logged before it is counted: the main thread reads the log once it sees the count
        near_fires.fetch_add(1, std::memory_order_release);
    });
    EXPECT_TRUE(eventually([&] { return timers.counts().sleeps != s0; }));   // in the inner loop, which it leaves only through the woken hook
    near_n = 0;
    sgcl::async::detail::timers_test_hook.store([] { near_log(Passed); });
    sgcl::async::detail::timers_woken_test_hook.store([] {
        (void)test_wait::eventually([] { return near_moved.load(); });   // a wake before the move waits for it
        near_log(Woken);
    });
    const auto c0 = timers.counts();
    const sgcl::time_point to = sgcl::clock::now() + 500us;
    EXPECT_TRUE(timers.move_earlier(*t, to));
    near_moved = true;
    EXPECT_TRUE(eventually([] { return near_fires.load(std::memory_order_acquire) != 0; }));
    sgcl::async::detail::timers_woken_test_hook.store(nullptr);
    sgcl::async::detail::timers_test_hook.store(nullptr);
    const auto c1 = timers.counts();
    const int n = std::min(near_n.load(), NearLog);
    int fired = -1;
    for (int i = 0; i < n && fired < 0; ++i) {
        if (near_kind[i].load() == Fired) {
            fired = i;
        }
    }
    ASSERT_GE(fired, 0);
    EXPECT_GE(near_at[fired].load(), to.time_since_epoch().count()) << "fired before its point";
    int near_wakes = 0;
    for (int i = 0; i < fired; ++i) {
        if (near_kind[i].load() == Woken) {
            EXPECT_LE(to.time_since_epoch().count(), (sgcl::time_point(sgcl::time_point::duration(near_at[i].load())) + 1ms).time_since_epoch().count());   // woken after the move: the point within NearPoint
            ++near_wakes;
            ASSERT_LT(i + 1, n);
            EXPECT_NE(near_kind[i + 1].load(), int(Woken)) << "step " << i << ": asleep again towards a point within NearPoint, no pass";
        }
    }
    EXPECT_GE(near_wakes, 1);
    std::this_thread::sleep_for(5ms);   // a second call would be seen by now (not the assertion)
    EXPECT_EQ(near_fires.load(), 1);
#if SGCL_TIMERS_KQUEUE
    EXPECT_LE(c1.triggers - c0.triggers, 1u);   // the move's; the pass and its timed sleep make none
#endif
    EXPECT_EQ(c1.moved - c0.moved, 1u);
    EXPECT_EQ(c1.added - c0.added, 0u);
    sgcl::async::scheduler::stop();
}

namespace {
    // The sleeper of AStopRacingAMoveOfItsTimerEndsTheSleepOnce: its timer's
    // call sets the event; the stop ends the select by its token
    struct StopRec {
        sgcl::async::event ev;
    };

    std::atomic<int> stop_rec_fires = {0};

    void stop_rec_fire(void* p) {
        stop_rec_fires.fetch_add(1);
        static_cast<StopRec*>(p)->ev.set();
    }

    sgcl::async::task<size_t> stoppable_sleeper(sgcl::async::event ev, sgcl::async::stop_token token, std::atomic<int>* resumed) {
        const size_t i = co_await sgcl::async::select(ev.on_set([] {}), token.on_stop([] {}));
        resumed->fetch_add(1);
        co_return i;
    }

    sgcl::async::task<sgcl::vector<sgcl::async::event>> events_on_a_worker(sgcl::time_point first, int n) {
        sgcl::vector<sgcl::async::event> evs;
        for (int i = 0; i < n; ++i) {
            evs.push_back(sgcl::async::at(first + std::chrono::microseconds(10 * i)));   // a worker's shard
        }
        co_return evs;
    }
}

// The stop of a sleeper (its stop_token) while another thread moves the
// sleeper's timer earlier: the stop wins the select, and the sleeper
// cancels its timer, as a won race does (timeout.h, stop_token.h:
// cancelled, then counted), racing the moves, which read the flag under the
// shard's lock (Timers::move_earlier) while the cancel takes no lock. The
// sleep ends once, by the stop; the timer, moved or refused, never fires,
// not at its last moved point nor later; the heaps keep their order; and the
// other timers of the heaps (between the moved points and after them, from
// the main thread's shard and a worker's) all fire when their time comes:
// no wake lost. On the manual clock, so that no point comes before the
// test moves the time past them all; the moves read the cancel at the
// round's own step of the mover's loop
TEST(Timer_Test, AStopRacingAMoveOfItsTimerEndsTheSleepOnce) {
    sgcl::async::manual_clock clk;
    clk.install();
    auto& timers = sgcl::async::detail::timers_instance();
    constexpr int Rounds = 100;
    constexpr int Moves = 400;
    const sgcl::time_point t0 = clk.now();
    sgcl::vector<sgcl::async::event> others;
    for (int i = 0; i < 32; ++i) {
        others.push_back(sgcl::async::at(t0 + 2h - std::chrono::microseconds(Moves) + std::chrono::microseconds(13 * i)));   // among the moved points and after them
    }
    auto from_worker = spawn(events_on_a_worker(t0 + 2h - std::chrono::microseconds(Moves / 2), 32));
    for (auto& e : from_worker.wait()) {
        others.push_back(e);
    }
    stop_rec_fires = 0;
    const auto c0 = timers.counts();
    uint64_t moved = 0;
    for (int round = 0; round < Rounds; ++round) {
        tracked_ptr<StopRec> rec = make_tracked<StopRec>();
        tracked_ptr<sgcl::async::detail::Timer> t = sgcl::async::detail::add_timer(t0 + 2h, rec, &stop_rec_fire);
        sgcl::async::stop_source source;
        std::atomic<int> resumed = {0};
        auto sleeper = spawn(stoppable_sleeper(rec->ev, source.token(), &resumed));
        clk.advance(0ns);   // the sleeper in its select (the workers idle)
        std::atomic<int> done = {0};
        std::atomic<int> ok = {0};
        std::thread mover([&] {
            for (int i = 0; i < Moves; ++i) {
                ok.fetch_add(timers.move_earlier(*t, t0 + 2h - std::chrono::microseconds(i + 1)) ? 1 : 0);
                done.store(i + 1);
            }
        });
        const int at = (round * 37) % Moves;   // the cancel at a step of the moves the round names
        EXPECT_TRUE(eventually([&] { return done.load() >= at; }));
        source.request_stop();
        t->cancelled.store(true, std::memory_order_release);
        sgcl::async::detail::timer_cancelled(*t);
        mover.join();
        EXPECT_EQ(sleeper.wait(), 1u) << "round " << round << ": ended by the stop";
        EXPECT_EQ(resumed.load(), 1);
        EXPECT_GE(ok.load(), at);
        EXPECT_FALSE(timers.move_earlier(*t, t0 + 1h)) << "a cancelled timer moved";
        moved += uint64_t(ok.load());
        EXPECT_TRUE(timers.heaps_valid());
    }
    const auto c1 = timers.counts();
    EXPECT_EQ(c1.moved - c0.moved, moved);
    clk.advance_to(t0 + 2h - std::chrono::microseconds(Moves + 1));
    for (auto& e : others) {
        EXPECT_FALSE(e.is_set()) << "a timer fired before its point";
    }
    clk.advance_to(t0 + 3h);
    EXPECT_EQ(stop_rec_fires.load(), 0) << "a cancelled timer fired";
    for (auto& e : others) {
        EXPECT_TRUE(e.is_set()) << "a timer of the heaps lost";
    }
    EXPECT_TRUE(timers.heaps_valid());
    sgcl::async::scheduler::stop();
}

namespace {
    std::atomic<int> joined_fires = {0};
    std::atomic<sgcl::time_point::rep> joined_fired_at = {0};
}

// The timers' thread joined (scheduler::stop()) while another thread moves
// a timer earlier, again and again (the 1046 review's gap (iii)). Every
// move is taken (the timer in its heap, not cancelled, each point earlier):
// a move with the thread joined starts it (as an add does), and one during
// the join leaves the timer in its heap, to fire once the next timer starts
// the thread again (Timers::stop). After the race a timer is added (it
// starts the thread when the last stop came after the last move): the moved
// timer fires once, at its last point and not before, and the other at
// its own
TEST(Timer_Test, AStopOfTheThreadRacingAMoveFiresTheTimerAtItsLastPoint) {
    sgcl::async::manual_clock clk;
    clk.install();
    auto& timers = sgcl::async::detail::timers_instance();
    constexpr int Moves = 2000;
    joined_fires = 0;
    joined_fired_at = 0;
    const sgcl::time_point t0 = clk.now();
    auto t = sgcl::async::detail::add_timer(t0 + 1h, tracked_ptr<void>(), [](void*) {
        joined_fires.fetch_add(1);
        joined_fired_at.store(sgcl::clock::now().time_since_epoch().count());
    });
    std::atomic<int> done = {0};
    std::atomic<int> refused = {0};
    std::thread mover([&] {
        for (int i = 0; i < Moves; ++i) {
            refused.fetch_add(timers.move_earlier(*t, t0 + 1h - std::chrono::microseconds(100 * (i + 1))) ? 0 : 1);
            done.store(i + 1);
        }
    });
    int stops = 0;
    while (done.load() < Moves) {
        sgcl::async::scheduler::stop();
        ++stops;
    }
    mover.join();
    EXPECT_EQ(refused.load(), 0);
    const sgcl::time_point last = t0 + 1h - std::chrono::microseconds(100 * Moves);
    std::printf("stops during the moves: %d\n", stops);
    auto other = sgcl::async::at(last + 1ms);   // the thread started, if the last stop came after the last move
    EXPECT_TRUE(timers.thread_running());
    clk.advance_to(last - 1us);
    EXPECT_EQ(joined_fires.load(), 0) << "fired before its point";
    clk.advance_to(last);
    EXPECT_EQ(joined_fires.load(), 1);
    EXPECT_EQ(joined_fired_at.load(), last.time_since_epoch().count());
    EXPECT_FALSE(other.is_set());
    clk.advance(1ms);
    EXPECT_TRUE(other.is_set());
    EXPECT_EQ(joined_fires.load(), 1);
    EXPECT_TRUE(timers.heaps_valid());
    sgcl::async::scheduler::stop();
}

namespace {
    std::atomic<int> refused_worker_starts = {0};

    bool refuse_worker_and_count(unsigned) noexcept {
        refused_worker_starts.fetch_add(1);
        return true;   // refused: the start throws what std::thread throws
    }

    // The timers' thread held after a pass (timers_test_hook) until the test
    // lets it go: a sleep added meanwhile cannot fire before the workers are
    // stopped, whatever the load
    std::atomic<bool> hold_timers = {false};
    std::atomic<bool> timers_held = {false};

    void held_timers() {
        timers_held = true;
        const auto net = std::chrono::steady_clock::now() + test_wait::hang_net();
        while (hold_timers.load() && std::chrono::steady_clock::now() < net) {
            std::this_thread::yield();
        }
    }

    // The hooks cleared and the hold let go on every way out of the test, a
    // failed ASSERT's included: a hold left set would keep the timers' thread
    // spinning, and every later timer and the program's end would wait on it
    struct ClearedTimerHooks {
        ClearedTimerHooks() = default;
        ClearedTimerHooks(const ClearedTimerHooks&) = delete;

        ~ClearedTimerHooks() {
            sgcl::async::detail::timers_test_hook.store(nullptr);
            sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
            hold_timers = false;
        }
    };
}

// DESIGN 1116: the timers' thread makes the task of an expired sleep ready
// (and closes an after()'s channel); where the workers are not running and
// their start fails (a process at its limit of threads, here the test's
// hook), the wake's std::system_error left the timers' thread and ended the
// program. The thread wakes quietly now: the task is queued for the workers'
// next start and runs then. The workers alone are stopped (the scheduler's
// own stop): scheduler::stop() stops the timers' thread too. The test
// starts from a stopped runtime, so that the sleep's add starts the timers'
// thread and its first pass meets the hold: a thread already asleep (an
// earlier test's) goes back to sleep towards the new point without a pass
// (DESIGN 1046) and was not held (the review's D2)
TEST(Timer_Test, AnExpiryWhereTheWorkersCannotStartQueuesItsTask) {
    ClearedTimerHooks cleared;
    sgcl::async::scheduler::stop();
    hold_timers = true;
    timers_held = false;
    sgcl::async::detail::timers_test_hook.store(&held_timers);
    std::atomic<bool> awaiting = {false};
    auto t = spawn([](std::atomic<bool>& awaiting) -> task<int> {
        awaiting = true;
        co_await sgcl::async::sleep(200ms);   // its timer fires on the timers' thread
        co_return 7;
    }(awaiting));
    ASSERT_TRUE(eventually([&] { return awaiting.load() && timers_held.load(); }));
    sgcl::async::detail::scheduler_instance().stop();   // the workers joined, the task suspended in its sleep
    EXPECT_FALSE(t.done()) << "the sleep ended before the workers stopped: the test's premise";
    refused_worker_starts = 0;
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_worker_and_count);
    sgcl::async::detail::timers_test_hook.store(nullptr);
    hold_timers = false;   // the timers' thread goes on to the expiry, whose wake cannot start the workers
    EXPECT_TRUE(eventually([&] { return refused_worker_starts.load() > 0; }));
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_FALSE(t.done());
    (void)sgcl::async::scheduler::workers();
    EXPECT_EQ(t.wait(), 7);
    sgcl::async::scheduler::stop();
}
