//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <src/async/scheduler_hooks.h>   // scheduler_refused_test_hook

using namespace sgcl::async;

#include <atomic>
#include <chrono>
#include <system_error>
#include <thread>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace {
    using namespace std::chrono_literals;

    struct Pipe {
        int fd[2];
        Pipe() {
            [[maybe_unused]] int r = ::pipe(fd);
            assert(r == 0);
        }
        ~Pipe() {
            ::close(fd[0]);
            ::close(fd[1]);
        }
    };

    // How a wait of the reactor ended: set by the readiness (the ready
    // bit the reactor writes before the close, true) or ended with
    // nothing (a cancel, a stop: the close alone, false). The event says
    // only that it is set; the channel under it keeps the difference,
    // which these tests check. Blocks until the event is set.
    bool signalled(const sgcl::async::event& e) {
        e.wait();
        return sgcl::async::detail::EventAccess::ready(e);
    }
}

TEST(Reactor_Test, ReadableWakesATaskWhenDataComes) {
    Pipe p;
    auto t = sgcl::async::spawn([](int fd) -> sgcl::async::task<int> {
        co_await sgcl::async::readable(fd);                  // suspended, no thread held
        char c = 0;
        [[maybe_unused]] auto n = ::read(fd, &c, 1);
        co_return c;
    }(p.fd[0]));
    std::this_thread::sleep_for(20ms);
    EXPECT_FALSE(t.done());
    [[maybe_unused]] auto n = ::write(p.fd[1], "x", 1);
    EXPECT_EQ(t.wait(), 'x');
    sgcl::async::scheduler::stop();
}

TEST(Reactor_Test, WritableIsAtOnceOnAPipeWithRoom) {
    Pipe p;
    EXPECT_TRUE(signalled(sgcl::async::writable(p.fd[1])));
    // and readable once the end of the stream comes
    ::close(p.fd[1]);
    p.fd[1] = ::dup(p.fd[0]);                                 // the destructor closes two descriptors
    EXPECT_TRUE(signalled(sgcl::async::readable(p.fd[0])));          // readable: the end of the stream
    sgcl::async::scheduler::stop();
}

TEST(Reactor_Test, AWaitBoundedByATimeoutAndCancelledByAToken) {
    Pipe p;
    bool timed = false;
    EXPECT_EQ(sgcl::async::select(sgcl::async::readable(p.fd[0]).on_set([] {}), sgcl::async::timeout(20ms, [&] { timed = true; })).wait(), 1u);
    EXPECT_TRUE(timed);
    sgcl::async::stop_source src;
    auto t = sgcl::async::spawn([](int fd, sgcl::async::stop_token tok) -> sgcl::async::task<int> {
        co_return (int)co_await sgcl::async::select(sgcl::async::readable(fd).on_set([] {}), tok.on_stop([] {}));
    }(p.fd[0], src.token()));
    std::this_thread::sleep_for(10ms);
    src.request_stop();
    EXPECT_EQ(t.wait(), 1);
    [[maybe_unused]] auto n = ::write(p.fd[1], "y", 1);        // the registrations left behind fire and are dropped
    std::this_thread::sleep_for(10ms);
    sgcl::async::scheduler::stop();                                   // or are ended by the stop
}

TEST(Reactor_Test, ManyTasksOnManyPipes) {
    constexpr int N = 32;
    std::vector<Pipe> pipes(N);
    std::vector<sgcl::async::task<int>> tasks;
    for (int i = 0; i < N; ++i) {
        tasks.push_back(sgcl::async::spawn([](int fd) -> sgcl::async::task<int> {
            co_await sgcl::async::readable(fd);
            char c = 0;
            [[maybe_unused]] auto n = ::read(fd, &c, 1);
            co_return c;
        }(pipes[i].fd[0])));
    }
    for (int i = N - 1; i >= 0; --i) {
        char c = char('a' + i % 26);
        [[maybe_unused]] auto n = ::write(pipes[i].fd[1], &c, 1);
    }
    for (int i = 0; i < N; ++i) {
        EXPECT_EQ(tasks[i].wait(), 'a' + i % 26);
    }
    sgcl::async::scheduler::stop();
}

// Two waits on one descriptor in one direction are both signalled by its
// readiness: the kernel keeps one entry per descriptor and filter, and a
// second registration would have replaced the first (never signalled)
TEST(Reactor_Test, TwoWaitsOnOneDescriptorAreBothSignalled) {
    Pipe p;
    auto waiter = [](int fd) -> sgcl::async::task<bool> {
        sgcl::async::event ready = sgcl::async::readable(fd);
        co_await ready;
        bool by_readiness = sgcl::async::detail::EventAccess::ready(ready);   // set by the readiness, not ended with nothing
        co_return by_readiness && ready.is_set();
    };
    auto a = sgcl::async::spawn(waiter(p.fd[0]));
    auto b = sgcl::async::spawn(waiter(p.fd[0]));
    std::this_thread::sleep_for(20ms);
    EXPECT_FALSE(a.done());
    EXPECT_FALSE(b.done());
    [[maybe_unused]] auto n = ::write(p.fd[1], "x", 1);
    EXPECT_TRUE(a.wait());
    EXPECT_TRUE(b.wait());
    sgcl::async::scheduler::stop();
}

// A registration cancelled while its descriptor stays open: the kernel
// still holds it, and hands it back when the descriptor becomes ready.
// The reactor's cancel freed the node the kernel named, so the event read
// freed memory (the address sanitizer's report); now the event carries a
// number that no longer names a registration, and is dropped.
TEST(Reactor_Test, AnEventOfACancelledRegistrationIsDropped) {
    Pipe p;
    auto ch = sgcl::async::readable(p.fd[0]);
    sgcl::async::cancel_waits(p.fd[0]);
    EXPECT_FALSE(signalled(ch));                                      // ended with nothing
    [[maybe_unused]] auto n = ::write(p.fd[1], "x", 1);        // the kernel's entry fires
    std::this_thread::sleep_for(50ms);
    auto again = sgcl::async::readable(p.fd[0]);                      // a new registration on the number: signalled, the stale one not
    EXPECT_TRUE(signalled(again));
    sgcl::async::scheduler::stop();
}

// The order a close keeps (cancel_waits, then ::close) while the reactor's
// thread holds events it has taken from the kernel in one batch: an event
// of a registration cancelled meanwhile must not reach the freed node
TEST(Reactor_Test, CancelRacesTheEventsOfABatch) {
    constexpr int N = 64;
    for (int round = 0; round < 200; ++round) {
        int a[N], b[N];
        for (int i = 0; i < N; ++i) {
            int s[2];
            ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, s), 0);
            a[i] = s[0];
            b[i] = s[1];
            (void)sgcl::async::readable(a[i]);
        }
        for (int i = 0; i < N; ++i) {
            [[maybe_unused]] auto n = ::write(b[i], "x", 1);   // the reactor wakes and fires
        }
        for (int i = N - 1; i >= 0; --i) {
            sgcl::async::cancel_waits(a[i]);
            ::close(a[i]);
        }
        for (int i = 0; i < N; ++i) {
            ::close(b[i]);
        }
    }
    sgcl::async::scheduler::stop();
}

// A wait given up (a deadline passed, and its channel closed by the one
// who waited: net's descriptor does so) is dropped by the reactor, and does
// not stay on the descriptor's registration until the descriptor is
// ready: an idle connection read with a short deadline in a loop kept one
// wait and one channel per read. A wait still open is kept and signalled.
namespace {
    struct GivenUp {
        GivenUp() { ++alive; }
        ~GivenUp() { --alive; }
        sgcl::async::detail::ChannelState<void> ch{1};
        inline static std::atomic<int> alive = {0};
    };

    SGCL_NOINLINE void give_up_waits(int fd, int count) {
        for (int i = 0; i < count; ++i) {
            sgcl::tracked_ptr w = sgcl::make_tracked<GivenUp>();
            sgcl::async::detail::reactor_instance().watch(fd, false, w, &w->ch);
            w->ch.close();
        }
    }
}

TEST(Reactor_Test, WaitsGivenUpAreDropped) {
    Pipe p;
    auto live = sgcl::async::readable(p.fd[0]);
    give_up_waits(p.fd[0], 2000);
    collector::clear_stack();
    for (int i = 0; i < 3; ++i) {
        collector::force_collect(true);
    }
    EXPECT_LE(GivenUp::alive.load(), 64);                      // was 2000: every one held by the registration
    [[maybe_unused]] auto n = ::write(p.fd[1], "x", 1);
    EXPECT_TRUE(signalled(live));                                     // the wait still open: signalled
    sgcl::async::scheduler::stop();
}

// The first wait of a reactor made while the descriptors are exhausted:
// kqueue() fails. The reactor was marked running with no queue, and every
// wait after it was signalled at once, forever (a read on an idle
// connection spun); now the wait ends with nothing, and the next one makes
// the queue again.
TEST(Reactor_Test, AQueueThatCannotBeMadeIsMadeByTheNextWait) {
    Pipe p;
    sgcl::async::detail::Reactor reactor;                             // a fresh one: its queue not made yet
    rlimit old;
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &old), 0);
    rlimit low = old;
    low.rlim_cur = 64;
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &low), 0);
    std::vector<int> held;
    for (int fd; (fd = ::dup(p.fd[0])) >= 0;) {
        held.push_back(fd);
    }
    sgcl::tracked_ptr first = sgcl::make_tracked<sgcl::async::detail::ChannelState<void>>(1);
    reactor.watch(p.fd[0], false, first, first.get());
    for (int fd : held) {
        ::close(fd);
    }
    ::setrlimit(RLIMIT_NOFILE, &old);
    (void)first->receive().wait();
    EXPECT_FALSE(first->closed_ready());                              // ended with nothing: no queue to wait on
    sgcl::tracked_ptr second = sgcl::make_tracked<sgcl::async::detail::ChannelState<void>>(1);
    reactor.watch(p.fd[0], false, second, second.get());
    std::this_thread::sleep_for(30ms);
    EXPECT_FALSE(second->closed());                            // waiting: nothing to read yet
    [[maybe_unused]] auto n = ::write(p.fd[1], "x", 1);
    (void)second->receive().wait();
    EXPECT_TRUE(second->closed_ready());
    reactor.stop();
    sgcl::async::scheduler::stop();
}

// A wait registered between cancel_waits(fd) and ::close(fd) (a reader
// racing the closer): its registration stays in the reactor's table while
// the close drops the kernel's entry. A later wait on the number joined
// that registration and made no entry of its own, so it was never
// signalled, and no wait on the number in that direction ever was again;
// now a wait that joins renews the kernel's entry.
TEST(Reactor_Test, AWaitBetweenCancelAndCloseDoesNotPoisonTheNumber) {
    Pipe p;
    int fd = p.fd[0];
    sgcl::async::cancel_waits(fd);
    auto stale = sgcl::async::readable(fd);                           // the reader, between the closer's two steps
    int q[2];
    ASSERT_EQ(::pipe(q), 0);
    ASSERT_EQ(::dup2(q[0], fd), fd);                           // the close, and the number another pipe's at once
    ::close(q[0]);
    auto fresh = sgcl::async::readable(fd);
    [[maybe_unused]] auto n = ::write(q[1], "x", 1);
    auto waited = [](auto& ch) {
        return test_wait::eventually([&] { return ch.is_set(); });   // a hang net (2 s before)
    };
    EXPECT_TRUE(waited(fresh));                                // signalled: the data is there
    auto later = sgcl::async::readable(fd);
    EXPECT_TRUE(waited(later));
    ::close(q[1]);
    sgcl::async::scheduler::stop();
}

// Two stops at once (two threads calling scheduler::stop(), or the
// reactor's destructor at exit beside a stop): both found the reactor
// running and both joined its thread, and the second join terminated the
// program. Now the second waits for the first and finds it stopped.
TEST(Reactor_Test, TwoStopsAtOnce) {
    Pipe p;
    for (int round = 0; round < 500; ++round) {
        auto w = sgcl::async::readable(p.fd[0]);                      // the reactor started
        std::atomic<int> ready = {0};
        auto stopper = [&] {
            ready.fetch_add(1);
            while (ready.load() < 2) {
            }
            sgcl::async::detail::reactor_instance().stop();
        };
        std::thread a(stopper), b(stopper);
        a.join();
        b.join();
        EXPECT_FALSE(signalled(w));                                   // ended with nothing by the stop
    }
    sgcl::async::scheduler::stop();
}

// The reactor's thread back in its wait holds nothing of what it woke: the
// frame of a task it woke, finished since, is the collector's at once —
// not at the reactor's next event. A guard, not a regression: it passes
// on the code before the blocking pool's and the timers' threads were
// made to clear their dead stacks before they park (DESIGN, the words of
// a library thread before it parks), since no code of the user's runs on
// the reactor's thread and the library's paths there null their tracked
// words as they die; nothing is cleared there, and this says if that
// stops being enough
namespace {
    struct InFrame {
        InFrame() { ++alive; }
        ~InFrame() { --alive; }
        inline static std::atomic<int> alive = {0};
    };
}

TEST(Reactor_Test, TheThreadInItsWaitHoldsNothingOfWhatItWoke) {
    Pipe p;
    static std::atomic<bool> done = {false};
    done = false;
    off_frame([&] {
        sgcl::async::go([](int fd) -> sgcl::async::task<> {
            sgcl::tracked_ptr held = sgcl::make_tracked<InFrame>();   // alive while the frame is
            co_await sgcl::async::readable(fd);
            char c = 0;
            [[maybe_unused]] auto n = ::read(fd, &c, 1);
            done = true;
        }(p.fd[0]));
    });
    std::this_thread::sleep_for(20ms);
    [[maybe_unused]] auto w = ::write(p.fd[1], "x", 1);
    (void)test_wait::eventually([&] { return done.load(); });
    ASSERT_TRUE(done.load());
    // the frame's end and the reactor's wait a moment later: a collection
    // at each look until then, with a hang net (100 looks 5 ms apart
    // before, which a loaded machine's worker could outlast)
    EXPECT_TRUE(test_wait::eventually([] {
        std::this_thread::sleep_for(5ms);
        collector::clear_stack();
        collector::force_collect(true);
        return InFrame::alive.load() == 0;
    }));   // no other event, no stop(): the frame gone
}

namespace {
    // The workers' start refused and counted (async::detail::
    // scheduler_start_test_hook), as std::thread refuses one in a process
    // at its limit of threads (EAGAIN)
    std::atomic<int> refused_starts = {0};

    bool refuse_and_count(unsigned) noexcept {
        refused_starts.fetch_add(1);
        return true;   // refused: the start throws what std::thread throws
    }

    // The first start refused, the later ones let through
    bool refuse_once(unsigned) noexcept {
        return refused_starts.fetch_add(1) == 0;
    }

    // The refused start held between its failure and the push of the frames
    // it woke (scheduler_refused_test_hook) until the test lets it go
    std::atomic<bool> in_window = {false};
    std::atomic<bool> hold_window = {false};

    void held_in_window() noexcept {
        in_window = true;
        const auto net = std::chrono::steady_clock::now() + test_wait::hang_net();
        while (hold_window.load() && std::chrono::steady_clock::now() < net) {
            std::this_thread::yield();
        }
    }

    // The hooks cleared and the hold let go on every way out of a test, a
    // failed ASSERT's included: a hook left installed would refuse the next
    // test's start, a hold left set would keep a library thread spinning
    struct ClearedHooks {
        ClearedHooks() = default;
        ClearedHooks(const ClearedHooks&) = delete;

        ~ClearedHooks() {
            sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
            sgcl::async::detail::scheduler_refused_test_hook.store(nullptr);
            hold_window = false;
        }
    };

    // A task suspended in its co_await of `ready` (a one-shot wait of the
    // reactor), then the workers alone stopped: the scheduler's own stop,
    // not scheduler::stop(), which stops the reactor's thread too and ends
    // its waits. The state the stage close's tests_http reached once a task
    // the stop's end of its waits had woken registered another, which started
    // the reactor's thread again (DESIGN 1116)
    sgcl::async::task<int> await_ready(sgcl::async::event ready, int fd, std::atomic<bool>& awaiting) {
        awaiting = true;
        co_await ready;
        if (!sgcl::async::detail::EventAccess::ready(ready)) {
            co_return -1;   // ended with nothing
        }
        char c = 0;
        [[maybe_unused]] auto n = ::read(fd, &c, 1);
        co_return c;
    }
}

// DESIGN 1116 (the stage close's finding T): the reactor's thread ends a
// one-shot wait (readable, writable, exited, a vnode's note) by closing its
// channel, whose wake makes the waiting task ready. Where the workers are not
// running and their start fails, the wake's std::system_error left
// Reactor::_run and ended the program from the reactor's thread
// ("terminating due to uncaught exception of type std::system_error"); now
// the reactor's thread wakes quietly: the task is queued for the workers'
// next start and runs then
TEST(Reactor_Test, AReadinessWhereTheWorkersCannotStartQueuesItsTask) {
    ClearedHooks cleared;
    Pipe p;
    auto ready = sgcl::async::readable(p.fd[0]);
    std::atomic<bool> awaiting = {false};
    auto t = sgcl::async::spawn(await_ready(ready, p.fd[0], awaiting));
    ASSERT_TRUE(test_wait::eventually([&] { return awaiting.load(); }));
    sgcl::async::detail::scheduler_instance().stop();   // the workers joined once the task's step ends: suspended in its co_await
    ASSERT_GT(sgcl::async::detail::reactor_instance().live(), 0u) << "the reactor's thread runs on: the test's premise";
    refused_starts = 0;
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_and_count);
    [[maybe_unused]] auto w = ::write(p.fd[1], "x", 1);   // the reactor's thread ends the wait; its wake cannot start the workers
    EXPECT_TRUE(test_wait::eventually([&] { return refused_starts.load() > 0 && ready.is_set(); }));
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_FALSE(t.done());
    (void)sgcl::async::scheduler::workers();
    EXPECT_EQ(t.wait(), 'x');
    sgcl::async::scheduler::stop();
}

// DESIGN 1116, round 1 (the review's D1): a start of the workers that fails
// queues the frames it woke; when another thread's start ends between the
// failure and the push, its workers find the queue empty and sleep. The
// push used to wake nobody, so the task waited for an unrelated wake (in an
// idle program, for good) though the workers ran. Now the push is followed
// by a seq_cst fence and, the workers running, the wake of one. The
// reactor's thread fails the start (refused once) and is held between the
// failure and the push while this thread starts the workers and waits until
// none of them looks for work; then the push: the task runs, with no other
// enqueue in the test
TEST(Reactor_Test, AFailedStartsFramesRunWhenAnotherStartEndsFirst) {
    ClearedHooks cleared;
    Pipe p;
    auto ready = sgcl::async::readable(p.fd[0]);
    std::atomic<bool> awaiting = {false};
    auto t = sgcl::async::spawn(await_ready(ready, p.fd[0], awaiting));
    ASSERT_TRUE(test_wait::eventually([&] { return awaiting.load(); }));
    sgcl::async::detail::scheduler_instance().stop();   // the workers alone: the reactor's thread goes on
    ASSERT_GT(sgcl::async::detail::reactor_instance().live(), 0u) << "the reactor's thread runs on: the test's premise";
    refused_starts = 0;
    in_window = false;
    hold_window = true;
    sgcl::async::detail::scheduler_refused_test_hook.store(&held_in_window);
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_once);
    [[maybe_unused]] auto w = ::write(p.fd[1], "x", 1);   // the reactor's thread: its start refused, then held before the push
    ASSERT_TRUE(test_wait::eventually([&] { return in_window.load(); }));
    sgcl::async::detail::scheduler_refused_test_hook.store(nullptr);
    EXPECT_GT(sgcl::async::scheduler::workers(), 0u);   // this thread's start, let through, ends first
    // the workers past their looking, every one asleep or at the reactor's
    // queue: a frame pushed now is found only by a wake
    EXPECT_TRUE(test_wait::eventually([&] {
        const auto st = sgcl::async::scheduler::get_statistics();
        return st.spinning == 0 && st.global_queued == 0;
    }));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));   // past a worker's spin before it sleeps (microseconds), so that none is still looking
    hold_window = false;   // the push
    EXPECT_TRUE(test_wait::eventually([&] { return t.done(); })) << "the task was queued and nobody woken for it";
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    if (!t.done()) {
        (void)sgcl::async::spawn([]() -> sgcl::async::task<> { co_return; }()).wait();   // an unrelated wake, which runs it: the test ends
    }
    EXPECT_EQ(t.wait(), 'x');
    sgcl::async::scheduler::stop();
}

// DESIGN 1119 (the review of DESIGN 1116, O1): cancel_waits ends every
// one-shot wait of a descriptor (Reactor::_end), each by its channel's close,
// whose wake may start the workers; where they cannot start, the first wake's
// std::system_error goes to the caller (rule 5 of the module: the operation
// is done all the same). The walk used to stop at it: the waits after it,
// already taken off the reactor's lists, were never closed, and their tasks
// waited for good. Now every wait is closed and the first error rethrown:
// two waits on one descriptor, one cancel, one throw, both tasks queued and
// run at the workers' next start
TEST(Reactor_Test, ACancelWhereTheWorkersCannotStartEndsEveryWait) {
    ClearedHooks cleared;
    Pipe p;
    auto first = sgcl::async::readable(p.fd[0]);
    auto second = sgcl::async::readable(p.fd[0]);
    std::atomic<bool> awaiting_first = {false};
    std::atomic<bool> awaiting_second = {false};
    auto t1 = sgcl::async::spawn(await_ready(first, p.fd[0], awaiting_first));
    auto t2 = sgcl::async::spawn(await_ready(second, p.fd[0], awaiting_second));
    ASSERT_TRUE(test_wait::eventually([&] { return awaiting_first.load() && awaiting_second.load(); }));
    sgcl::async::detail::scheduler_instance().stop();   // the workers joined once the tasks' steps end: both suspended in their co_await
    refused_starts = 0;
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_and_count);
    int threw = 0;
    try {
        sgcl::async::cancel_waits(p.fd[0]);
    } catch (const std::system_error&) {
        ++threw;
    }
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(threw, 1);
    EXPECT_GE(refused_starts.load(), 1);
    EXPECT_TRUE(first.is_set());
    EXPECT_TRUE(second.is_set()) << "the wait after the throwing close was never ended";
    EXPECT_FALSE(t1.done());
    EXPECT_FALSE(t2.done());
    (void)sgcl::async::scheduler::workers();   // the next start: both queued tasks run
    EXPECT_TRUE(test_wait::eventually([&] { return t1.done() && t2.done(); }));
    if (t1.done()) {
        EXPECT_EQ(t1.wait(), -1);   // ended with nothing
    }
    if (t2.done()) {
        EXPECT_EQ(t2.wait(), -1);
    }
    sgcl::async::scheduler::stop();
}
