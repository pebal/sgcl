//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sgcl::async::signals: the signals of the process as a channel, received by a
// task, a thread, a select; reset and ignore
#include <tests/types.h>
#include <tests/common/eventually.h>

using namespace sgcl::async;

#include <atomic>
#include <chrono>
#include <csignal>
#include <system_error>
#include <thread>
#include <coroutine>
#include <string_view>
#include <typeinfo>

#include <sys/resource.h>
#include <unistd.h>

namespace {
    using namespace std::chrono_literals;

    void (*disposition(int n))(int) {
        struct sigaction sa = {};
        ::sigaction(n, nullptr, &sa);
        return sa.sa_handler;
    }
}

TEST(Signal_Test, ReceivedByAThread) {
    auto ch = sgcl::async::signals({SIGUSR1});
    EXPECT_NE(disposition(SIGUSR1), SIG_DFL);   // the handler installed
    ::raise(SIGUSR1);
    auto n = ch.receive().wait();
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, SIGUSR1);
    EXPECT_FALSE(ch.try_receive());            // one delivery, one element
    sgcl::async::reset_signals({SIGUSR1});
    EXPECT_EQ(disposition(SIGUSR1), SIG_DFL);   // the disposition given back
}

TEST(Signal_Test, ReceivedByATask) {
    auto ch = sgcl::async::signals({SIGUSR1, SIGUSR2});
    static std::atomic<int> received;
    received = 0;
    auto t = sgcl::async::spawn([](sgcl::async::channel<int> ch) -> sgcl::async::task<int> {
        auto a = co_await ch.receive();   // no thread held while the process waits for the signal
        ++received;
        auto b = co_await ch.receive();
        co_return (a ? *a : 0) * 100 + (b ? *b : 0);
    }(ch));
    std::this_thread::sleep_for(10ms);           // the task at its wait (not needed for the delivery: the channel holds one)
    ::raise(SIGUSR2);
    // the first received before the second is raised, waited for and not
    // slept for (10 ms before): two signals pending at once may be
    // delivered in either order
    ASSERT_TRUE(test_wait::eventually([] { return received.load() == 1; }));
    ::raise(SIGUSR1);
    EXPECT_EQ(t.wait(), SIGUSR2 * 100 + SIGUSR1);
    sgcl::async::reset_signals({SIGUSR1, SIGUSR2});
    sgcl::async::scheduler::stop();
}

TEST(Signal_Test, InASelect) {
    auto sig = sgcl::async::signals({SIGUSR1});
    sgcl::async::channel<int> data(1);
    int got = -1;
    // the data first
    data.send(7).wait();
    EXPECT_EQ(sgcl::async::select(data.on_receive([&](int v) { got = v; }), sig.on_receive([&](int n) { got = -n; })).wait(), 0u);
    EXPECT_EQ(got, 7);
    // the signal, in a task: the shutdown idiom
    auto t = sgcl::async::spawn([](sgcl::async::channel<int> sig, sgcl::async::channel<int>& data) -> sgcl::async::task<int> {
        int seen = 0;
        bool running = true;
        while (running) {
            co_await sgcl::async::select(
                data.on_receive([&](int) { ++seen; }),
                sig.on_receive([&](int) { running = false; })
            );
        }
        co_return seen;
    }(sig, data));
    data.send(1).wait();
    data.send(2).wait();
    // both taken before the signal, waited for and not slept for (10 ms
    // before): with data and the signal both ready the select may serve
    // either
    ASSERT_TRUE(test_wait::eventually([&] { return data.empty(); }));
    ::raise(SIGUSR1);
    EXPECT_EQ(t.wait(), 2);
    sgcl::async::reset_signals({SIGUSR1});
    sgcl::async::scheduler::stop();
}

TEST(Signal_Test, TwoChannelsForOneSignalBothDelivered) {
    auto a = sgcl::async::signals({SIGUSR1});
    auto b = sgcl::async::signals({SIGUSR1, SIGUSR2});
    ::raise(SIGUSR1);
    EXPECT_EQ(a.receive().wait(), sgcl::optional<int>(SIGUSR1));
    EXPECT_EQ(b.receive().wait(), sgcl::optional<int>(SIGUSR1));
    ::raise(SIGUSR2);
    EXPECT_EQ(b.receive().wait(), sgcl::optional<int>(SIGUSR2));
    std::this_thread::sleep_for(10ms);
    EXPECT_FALSE(a.try_receive());              // not registered for SIGUSR2
    sgcl::async::reset_signals();                       // every number
    EXPECT_EQ(disposition(SIGUSR1), SIG_DFL);
    EXPECT_EQ(disposition(SIGUSR2), SIG_DFL);
}

TEST(Signal_Test, ResetGivesTheDispositionBack) {
    ::signal(SIGUSR1, SIG_IGN);                  // the program's own disposition, before the registration
    auto ch = sgcl::async::signals({SIGUSR1});
    EXPECT_NE(disposition(SIGUSR1), SIG_IGN);
    ::raise(SIGUSR1);
    EXPECT_TRUE(ch.receive().wait());
    sgcl::async::reset_signals({SIGUSR1});
    EXPECT_EQ(disposition(SIGUSR1), SIG_IGN);    // what it was
    ::raise(SIGUSR1);                            // ignored: nothing on the channel
    std::this_thread::sleep_for(10ms);
    EXPECT_FALSE(ch.try_receive());
    EXPECT_FALSE(ch.closed());                  // forgotten, not closed
    ::signal(SIGUSR1, SIG_DFL);
    // ignore, then reset: the disposition from before the first registration
    auto again = sgcl::async::signals({SIGUSR1});
    sgcl::async::ignore_signals({SIGUSR1});
    EXPECT_EQ(disposition(SIGUSR1), SIG_IGN);
    ::raise(SIGUSR1);
    std::this_thread::sleep_for(10ms);
    EXPECT_FALSE(again.try_receive());
    sgcl::async::reset_signals({SIGUSR1});
    EXPECT_EQ(disposition(SIGUSR1), SIG_DFL);
}

TEST(Signal_Test, ABurstIsCoalesced) {
    auto one = sgcl::async::signals({SIGUSR1});         // the channel holds one: a burst is one delivery for a receiver that was not there
    auto four = sgcl::async::signals({SIGUSR1}, 4);     // four held
    for (int i : sgcl::range(10)) {
        (void)i;
        ::raise(SIGUSR1);
    }
    // delivered to both, waited for (a sleep of 20 ms alone before), then
    // a moment for the rest of the burst
    EXPECT_TRUE(test_wait::eventually([&] { return !one.empty() && !four.empty(); }));
    std::this_thread::sleep_for(20ms);
    int a = 0, b = 0;
    while (one.try_receive()) {
        ++a;
    }
    while (four.try_receive()) {
        ++b;
    }
    EXPECT_EQ(a, 1);
    EXPECT_GE(b, 1);
    EXPECT_LE(b, 4);
    sgcl::async::reset_signals({SIGUSR1});
}

// The module's pipe cannot be made (the descriptors of the process used
// up): signals() says so with a std::system_error, installs no handler and
// leaves nothing started, and the next call, with descriptors to spare,
// starts the delivery as if nothing had happened
TEST(Signal_Test, APipeThatCannotBeMadeIsAnError) {
    sgcl::async::detail::signals_instance().stop();   // the thread and the pipe gone: the next registration makes them
    struct rlimit old = {};
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &old), 0);
    int lowest = ::dup(0);                            // the lowest free descriptor
    ASSERT_GE(lowest, 0);
    ::close(lowest);
    struct rlimit low = old;
    low.rlim_cur = (rlim_t)lowest;                     // no descriptor from it on
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &low), 0);
    bool threw = false;
    try {
        (void)sgcl::async::signals({SIGUSR2});
    } catch (const std::system_error& e) {
        threw = e.code() == std::errc::too_many_files_open;
    }
    ::setrlimit(RLIMIT_NOFILE, &old);
    EXPECT_TRUE(threw);
    EXPECT_EQ(disposition(SIGUSR2), SIG_DFL);          // no handler left without a pipe behind it
    auto ch = sgcl::async::signals({SIGUSR2});
    ::raise(SIGUSR2);
    auto n = ch.receive().wait();
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, SIGUSR2);
    sgcl::async::reset_signals({SIGUSR2});
}

// The signals' thread keeps nothing it woke (frame-retention): it runs the
// library's wake of a task waiting on the signals' channel, whose frames
// leave the waiter's address in a word of that thread's stack, and then
// waits in read() for the next signal. Waiting outside the library, the
// thread was scanned whole, the frames below its stack pointer included:
// the word kept the waiter until the next signal, and through what it
// points to, whatever reused a freed address it held (AbandonedTasks_Tests
// kept a frame through a waiter's stale handle into a channel state reusing
// the memory: --gtest_shuffle --gtest_random_seed=4, 1 run in 3). The
// waiter is found as what points to the task's frame while it waits; once
// woken nothing but the test's own (hidden) word may lead to it: no word on
// another thread's stack
namespace {
    std::atomic<void*> signal_frame = nullptr;
    std::atomic<int> woken_by_signal = 0;

    struct ItsFrame {
        bool await_ready() noexcept {
            return false;
        }
        bool await_suspend(std::coroutine_handle<> h) noexcept {
            signal_frame = h.address();
            return false;
        }
        void await_resume() noexcept {
        }
    };

    sgcl::async::task<> waits_for_a_signal(sgcl::async::channel<int> sig) {
        co_await ItsFrame{};
        (void)co_await sig.receive();
        ++woken_by_signal;
    }

    // The waiter on the channel: the object of its type (private to the
    // channel, found by its name) whose words point to the task's frame,
    // its address hidden from the scan
    SGCL_NOINLINE uintptr_t the_waiter() {
        auto [pause, refs] = sgcl::collector::get_referrers(signal_frame.load());
        for (auto& r : refs) {
            if (r.from == sgcl::collector::referrer::kind::object && r.type && std::string_view(r.type->name()).find("Waiter") != std::string_view::npos) {   // the channel's waiter, a private type
                return hide(r.holder);
            }
        }
        return 0;
    }

    // Whether a word on a stack other than the calling thread's leads to it
    SGCL_NOINLINE bool held_from_another_stack(uintptr_t hidden) {
        auto [pause, path] = sgcl::collector::get_path_to_root(unhide(hidden));
        return !path.empty() && path.back().from == sgcl::collector::referrer::kind::stack && path.back().thread != std::this_thread::get_id();
    }
}

TEST(Signal_Test, TheSignalsThreadKeepsNothingItWoke) {
    auto sig = sgcl::async::signals({SIGUSR1});
    signal_frame = nullptr;
    woken_by_signal = 0;
    auto t = sgcl::async::spawn(waits_for_a_signal(sig));
    auto& state = *sgcl::async::detail::ChannelAccess::state(sig);
    for (int i = 0; i < 30000 && state.waiter_entries() == 0; ++i) {   // the task at its wait (a 30 s net): the signal wakes it from the signals' thread
        std::this_thread::sleep_for(1ms);
    }
    ASSERT_GT(state.waiter_entries(), 0u);
    const uintptr_t waiter = the_waiter();
    ASSERT_NE(waiter, 0u) << "no waiter found on the task's frame";
    ::raise(SIGUSR1);
    t.wait();
    ASSERT_EQ(woken_by_signal.load(), 1);
    // Until nothing on another stack leads to it: the collections the
    // test waits by, at most 30 (a net); a word left on the signals'
    // thread's stack stays until the next signal, past every one of them
    // (pitfall 20: a condition, not one look)
    bool held = true;
    for (int i = 0; i < 30 && held; ++i) {
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
        held = held_from_another_stack(waiter);
    }
    EXPECT_FALSE(held) << "a word of another thread's stack keeps the woken waiter";
    sgcl::async::reset_signals({SIGUSR1});
    sgcl::async::scheduler::stop();
}

namespace {
    std::atomic<int> refused_worker_starts = {0};

    bool refuse_worker_and_count(unsigned) noexcept {
        refused_worker_starts.fetch_add(1);
        return true;   // refused: the start throws what std::thread throws
    }

    // The hook cleared and the signal's disposition given back on every way
    // out of the test, a failed ASSERT's included
    struct ClearedSignalHook {
        ClearedSignalHook() = default;
        ClearedSignalHook(const ClearedSignalHook&) = delete;

        ~ClearedSignalHook() {
            sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
            sgcl::async::reset_signals({SIGUSR2});
        }
    };
}

// DESIGN 1116: the signals' thread hands a delivered signal to the task
// waiting on the channel, a wake that makes the task ready; where the workers
// are not running and their start fails (a process at its limit of threads,
// here the test's hook), the wake's std::system_error left the signals'
// thread and ended the program. The thread wakes quietly now: the task is
// queued for the workers' next start and gets the signal then. The workers
// alone are stopped (the scheduler's own stop)
TEST(Signal_Test, ADeliveryWhereTheWorkersCannotStartQueuesItsTask) {
    ClearedSignalHook cleared;
    auto ch = sgcl::async::signals({SIGUSR2});
    std::atomic<bool> awaiting = {false};
    auto t = sgcl::async::spawn([](sgcl::async::channel<int> ch, std::atomic<bool>& awaiting) -> sgcl::async::task<int> {
        awaiting = true;
        auto n = co_await ch.receive();
        co_return n ? *n : 0;
    }(ch, awaiting));
    ASSERT_TRUE(test_wait::eventually([&] { return awaiting.load(); }));
    sgcl::async::detail::scheduler_instance().stop();   // the workers joined, the task suspended in its receive
    refused_worker_starts = 0;
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_worker_and_count);
    ::raise(SIGUSR2);   // the signals' thread delivers it; its wake cannot start the workers
    EXPECT_TRUE(test_wait::eventually([&] { return refused_worker_starts.load() > 0; }));
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_FALSE(t.done());
    (void)sgcl::async::scheduler::workers();
    EXPECT_EQ(t.wait(), SIGUSR2);
    sgcl::async::scheduler::stop();
}
