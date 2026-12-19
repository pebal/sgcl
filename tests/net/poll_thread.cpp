//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net: a plain thread's wait for a descriptor in a kernel queue of its own
// (src/async/thread_wait.h; DESIGN 1443, 1452), on kqueue. The thread joins
// the slot's list of the direction's threads, holds the descriptor for the
// whole wait and blocks in its queue; two threads of a list at most have the
// number registered there, by edges, each keeping the registration between
// its waits; the last registered thread that leaves hands the registration
// to the next, or wakes it to register itself (the nudge), and the thread
// handed it keeps it; close, deadline and stop end the wait through the
// slot's interrupt. Each path of the design (DESIGN 1443, 1452: the edge
// between the try and the wait, a close, a deadline, a stop, a thread beside
// a task, several threads, an event another reader took, a trigger after
// the wake) and each step the design's model names
// (tests/net/poll_thread_model.py: the look, the settling read, the
// handover made only by the last registered thread, the adoption of a
// registration handed on, the trigger under the lock, the hold, the
// publication, the take-out of a kept registration behind the two
// registered) by a test that ends otherwise without that step; where a window must be made to
// happen, the library's test hook (poll_thread_test_hook) stops or counts
// the waiter at the step. Each wait that could hang is under a watchdog that
// closes the descriptor, so a lost wake fails the test rather than stopping
// the suite; a socket pair's ends answer a write after their peer's close
// with EPIPE, not SIGPIPE (SO_NOSIGPIPE), so a test whose descriptor the
// watchdog closed goes on to its own verdict and the tests after it run.
#include <tests/types.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/reactor.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/io/detail/descriptor.h>
#include <sgcl/io/exec.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/pty.h>
#include <tests/common/eventually.h>
#include <tests/common/memory_meter.h>
#include <tests/net/terminal_child.h>

#if SGCL_REACTOR_KQUEUE

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <functional>
#include <memory>
#include <mutex>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace io = sgcl::io;
    using Descriptor = sgcl::io::detail::Descriptor;
    using Operation = sgcl::io::detail::Operation;
    using WaitResult = sgcl::io::detail::WaitResult;
    using PollSlot = sgcl::async::detail::PollSlot;
    using Step = sgcl::async::detail::ThreadWaitStep;
    constexpr int StepCount = int(Step::settled) + 1;
    constexpr int Read = Descriptor::Read;
    constexpr int Write = Descriptor::Write;

    // The watchdogs' time: a wait that hangs (a lost wake) is ended by the
    // watchdog's close and fails its test; 30 s, a net (RULES, tests under
    // load), not a measure of how soon the wake came
    constexpr std::chrono::milliseconds WakeNet = 30s;

    // Calls f once `after` has passed, unless disarmed first (the destructor)
    struct Watchdog {
        Watchdog(std::chrono::milliseconds after, std::function<void()> f)
        : _t([this, after, f = std::move(f)] {
            std::unique_lock lock(_m);
            if (!_cv.wait_for(lock, after, [this] { return _off; })) {
                fired = true;
                f();
            }
        }) {
        }

        ~Watchdog() {
            {
                std::lock_guard lock(_m);
                _off = true;
            }
            _cv.notify_one();
            _t.join();
        }

        std::atomic<bool> fired = {false};

    private:
        std::mutex _m;
        std::condition_variable _cv;
        bool _off = false;
        std::thread _t;
    };

    struct Holder {
        explicit Holder(int fd)
        : d(fd) {
        }

        Descriptor d;
    };

    void nonblocking(int fd) {
        ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
    }

    PollSlot& slot_of(int fd) {
        return *sgcl::async::detail::reactor_instance().slot(fd);
    }

    // A socket pair, both ends non-blocking and without SIGPIPE (a write
    // after the peer's close, as after a watchdog's close, answers EPIPE);
    // the second end is the descriptor's (it closes it), the first the
    // test's
    struct Pair {
        int peer = -1;
        tracked_ptr<Holder> h;

        explicit Pair(int type = SOCK_STREAM) {
            int p[2];
            [[maybe_unused]] int r = ::socketpair(AF_UNIX, type, 0, p);
            assert(r == 0);
            nonblocking(p[0]);
            nonblocking(p[1]);
            const int on = 1;
            ::setsockopt(p[0], SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
            ::setsockopt(p[1], SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
            peer = p[0];
            h = make_tracked<Holder>(p[1]);
        }

        Pair(const Pair&) = delete;
        Pair& operator=(const Pair&) = delete;

        ~Pair() {
            h->d.close();
            ::close(peer);
        }

        int fd() const {
            return h->d.fd();
        }

        Descriptor& d() const {
            return h->d;
        }

        PollSlot& slot() const {
            return slot_of(fd());
        }
    };

    ssize_t recv1(int fd) {
        char c;
        return ::recv(fd, &c, 1, 0);
    }

    // Whether a byte lies unread on fd (a look that takes nothing)
    bool byte_unread(int fd) {
        char c;
        return ::recv(fd, &c, 1, MSG_PEEK | MSG_DONTWAIT) == 1;
    }

    void send1(int fd) {
        char c = 'x';
        [[maybe_unused]] auto n = ::send(fd, &c, 1, 0);
    }

    // The send buffer of fd filled: a write on it now answers EAGAIN
    void fill(int fd) {
        std::vector<char> block(65536, 'f');
        while (::send(fd, block.data(), block.size(), 0) > 0) {
        }
        while (::send(fd, block.data(), 1, 0) > 0) {
        }
    }

    void drain(int fd) {
        std::vector<char> block(65536);
        while (::recv(fd, block.data(), block.size(), 0) > 0) {
        }
    }

    // The hook's counts of the steps of the waits on the watched slot
    struct Tally {
        std::atomic<long> n[StepCount] = {};

        long operator[](Step s) const {
            return n[int(s)].load();
        }
    };

    // The test's side of the hook: the watched slot, the test's tally and
    // each waiting thread's own (`mine`), the handovers to refuse, the
    // queues to refuse (per thread, at its first wait), and the test's
    // action at the steps outside the slot's lock (`on_step`, a plain
    // function over the globals of its test)
    std::atomic<PollSlot*> watched = {nullptr};
    std::atomic<PollSlot*> also_watched = {nullptr};   // a second slot a test's threads wait on, counted alike
    std::atomic<Tally*> counted = {nullptr};
    thread_local Tally* mine = nullptr;
    thread_local bool refuse_my_queue = false;
    std::atomic<int> refusals = {0};
    std::atomic<void (*)(Step)> on_step = {nullptr};
    std::atomic<int> in_hook = {0};   // calls in progress: the watch's end waits for them

    bool under_lock(Step s) {
        return s == Step::handing || s == Step::triggered;
    }

    bool step_hook(PollSlot& s, int, Step step) {
        in_hook.fetch_add(1);
        bool answer = false;
        if (&s == watched.load() || &s == also_watched.load()) {
            if (Tally* t = counted.load()) {
                t->n[int(step)].fetch_add(1);
            }
            if (mine) {
                mine->n[int(step)].fetch_add(1);
            }
            if (step == Step::handing) {
                int r = refusals.load();
                while (r > 0 && !refusals.compare_exchange_weak(r, r - 1)) {
                }
                answer = r > 0;   // refused: the next thread nudged
            } else if (!under_lock(step)) {
                if (auto f = on_step.load()) {
                    f(step);
                }
            }
        }
        if (step == Step::queue) {
            answer = refuse_my_queue;
        }
        in_hook.fetch_sub(1);
        return answer;
    }

    // The hook on one slot for a scope, and off on every way out of it (a
    // failed ASSERT included): the action, the refusals and the slot
    // cleared, and no call left running on the test's tallies
    struct Watch {
        Tally all;

        explicit Watch(PollSlot& s) {
            watched.store(&s);
            counted.store(&all);
            sgcl::async::detail::poll_thread_test_hook.store(&step_hook);
        }

        Watch(const Watch&) = delete;
        Watch& operator=(const Watch&) = delete;

        ~Watch() {
            sgcl::async::detail::poll_thread_test_hook.store(nullptr);
            on_step.store(nullptr);
            refusals.store(0);
            watched.store(nullptr);
            also_watched.store(nullptr);
            counted.store(nullptr);
            while (in_hook.load() != 0) {
                std::this_thread::yield();
            }
        }

        long operator[](Step s) const {
            return all[s];
        }
    };

    // This thread's own tally for a scope
    struct Mine {
        Tally t;

        Mine() {
            mine = &t;
        }

        Mine(const Mine&) = delete;
        Mine& operator=(const Mine&) = delete;

        ~Mine() {
            mine = nullptr;
        }

        long operator[](Step s) const {
            return t[s];
        }
    };

    // A reader on a plain thread, as net's sockets read: inside an
    // operation, the try, and a wait on EAGAIN; until it has read `want`
    // bytes or a wait answers other than ready
    struct Reader {
        Tally t;
        std::atomic<int> got = {0};
        std::atomic<int> waits = {0};   // waits that answered ready
        std::atomic<int> tries = {0};   // tries that answered EAGAIN
        std::atomic<WaitResult> last = {WaitResult::failed};
        std::atomic<bool> done = {false};
        std::thread th;
        Descriptor* on = nullptr;   // closed by the destructor of a reader still running (an assertion's early return)

        void start(Descriptor& d, int want) {
            on = &d;
            th = std::thread([this, &d, want] {
                mine = &t;
                for (;;) {
                    Operation op(d);
                    if (!op) {
                        last = WaitResult::closed;
                        break;
                    }
                    d.prepare(Read);
                    ssize_t n = recv1(d.fd());
                    if (n == 1) {
                        if (++got == want) {
                            last = WaitResult::ready;
                            break;
                        }
                        continue;
                    }
                    if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                        last = WaitResult::failed;
                        break;
                    }
                    ++tries;
                    WaitResult r = d.wait(Read);
                    last = r;
                    if (r != WaitResult::ready) {
                        break;
                    }
                    ++waits;
                }
                mine = nullptr;
                done = true;
            });
        }

        void join() {
            if (th.joinable()) {
                th.join();
            }
        }

        ~Reader() {
            if (th.joinable() && !done.load()) {
                on->close();   // a test that returned early: its wait ends closed, not never
            }
            join();
        }
    };

    // The globals of the tests' actions (one test at a time)
    std::atomic<int> action_at = {-1};               // the step of a once-action, -1 when spent
    std::atomic<int> action_fd = {-1};               // the number it sends to, reads from or closes through
    std::atomic<Descriptor*> action_d = {nullptr};   // the descriptor it closes or moves the deadline of
    std::atomic<int> close_answer = {-1};            // what the action saw at its close
    std::atomic<int> released_at_close = {-1};
    std::atomic<int> open_at_close = {-1};

    // Whether this is the step of the once-action, and the action spent
    bool once_at(Step s) {
        int at = action_at.load();
        return at == int(s) && action_at.compare_exchange_strong(at, -1);
    }

    void send_at_step(Step s) {
        if (once_at(s)) {
            send1(action_fd.load());
        }
    }

    // Two bytes in one arrival, and one of them read by another reader
    // (here the hook, on the waiter's thread) before the wait goes on
    void two_bytes_one_taken_at_step(Step s) {
        if (once_at(s)) {
            char two[2] = {'a', 'b'};
            [[maybe_unused]] auto n = ::send(action_fd.load(), two, 2, 0);
            (void)recv1(action_d.load()->fd());
        }
    }

    void close_at_step(Step s) {
        if (once_at(s)) {
            Descriptor* d = action_d.load();
            close_answer = d->close();
            released_at_close = d->released() ? 1 : 0;
            open_at_close = ::fcntl(d->fd(), F_GETFD) != -1 ? 1 : 0;
        }
    }

    void move_deadline_at_step(Step s) {
        if (once_at(s)) {
            action_d.load()->set_deadline(Read, sgcl::clock::now() + 1h);   // the generation moved, the waits woken
        }
    }

    void stop_reactor_at_step(Step s) {
        if (once_at(s)) {
            sgcl::async::detail::reactor_instance().stop();
        }
    }
}

// The edge between a call's EAGAIN and the wait, in each place it can come:
// before the wait, after the thread joined the list, right before the call
// that blocks; and an edge of two bytes after the try, one of them taken by
// another reader before the wait goes on (NetPoll_Tests.AnEdgeAnother-
// WaiterTookAfterATryStillEndsTheWait in the word). The kernel's
// registration answers for it: made by that call, it runs the descriptor's
// filter at once (kqueue(2)); kept from the wait before, it was set by the
// edge, and the filter run at the retrieval finds the byte left. The
// thread blocks once a wait, is woken by the kernel once, and the slot's
// word is never touched
TEST(NetPollThread_Tests, AnEdgeBetweenTheTryAndTheWaitIsReportedByTheRegistration) {
    Pair p;
    Watch w(p.slot());
    Mine me;
    action_fd = p.peer;
    action_d = &p.d();
    const int rounds = 300;
    for (int round = 0; round < rounds; ++round) {
        ASSERT_EQ(recv1(p.fd()), -1);   // EAGAIN: the call tried
        const int way = round % 4;
        on_step = way == 3 ? &two_bytes_one_taken_at_step : &send_at_step;
        if (way == 0) {
            send1(p.peer);   // the edge before the wait
        } else {
            action_at = int(way == 2 ? Step::blocking : Step::joined);
        }
        {
            Watchdog dog(WakeNet, [&] { p.d().close(); });
            EXPECT_EQ(p.d().wait(Read), WaitResult::ready) << round;
            ASSERT_FALSE(dog.fired);
        }
        EXPECT_EQ(action_at.load(), -1) << round;   // the hook's edge came
        ASSERT_EQ(recv1(p.fd()), 1) << round;
    }
    EXPECT_EQ(me[Step::blocking], rounds);   // one blocking call a wait, which returned the edge
    EXPECT_EQ(me[Step::fired], rounds);
    EXPECT_EQ(me[Step::stray], 0);
    EXPECT_EQ(p.slot().state[Read].load() & PollSlot::Flags, 0u);
    EXPECT_EQ(p.slot().threads[Read].load(), 0u);
}

// A close in each window of a thread's wait, for both directions: at the
// thread's first wait before its queue is made (the hold is then refused),
// after the join and before the look (the look sees it; the interrupt's
// trigger is read before the wait ends), right before the call that blocks
// (the interrupt's trigger ends it), and from another thread while it is
// blocked. Each ends closed. The wait holds the descriptor: a close made
// while it holds it leaves the ::close to it, answers 0, the number is still
// open and released() still false after the close's return, and true once
// the wait has returned. A wait that did not hold it (the step taken out)
// had the number closed under the call that registers it (DESIGN 930)
TEST(NetPollThread_Tests, ACloseEndsAThreadsWaitInEveryWindow) {
    for (int dir : {Read, Write}) {
        for (int window = 0; window < 4; ++window) {
            Pair p;
            if (dir == Write) {
                fill(p.fd());
            }
            Watch w(p.slot());
            Tally t;
            action_d = &p.d();
            close_answer = released_at_close = open_at_close = -1;
            if (window < 3) {
                action_at = int(window == 0 ? Step::queue : window == 1 ? Step::joined : Step::blocking);
                on_step = &close_at_step;
            }
            std::atomic<WaitResult> r = {WaitResult::failed};
            std::atomic<bool> released_after = {false};
            std::thread th([&] {   // a fresh thread: its first wait makes its queue
                mine = &t;
                r = p.d().wait(dir);
                released_after = p.d().released();
                mine = nullptr;
            });
            int answer = -1;
            if (window == 3) {
                EXPECT_TRUE(test_wait::eventually([&] { return t[Step::blocking] == 1; }));
                answer = p.d().close();
            }
            {
                Watchdog dog(WakeNet, [] { std::abort(); });
                th.join();
            }
            const char* where[] = {"at the queue", "after the join", "before the block", "while blocked"};
            EXPECT_EQ(r.load(), WaitResult::closed) << where[window] << " dir " << dir;
            EXPECT_TRUE(released_after.load()) << where[window];   // the ::close made by the wait's release, at the latest
            if (window < 3) {
                EXPECT_EQ(action_at.load(), -1) << where[window];
                EXPECT_EQ(close_answer.load(), 0) << where[window];
                EXPECT_EQ(released_at_close.load(), window == 0 ? 1 : 0) << where[window];   // held by the wait from its join on
                EXPECT_EQ(open_at_close.load(), window == 0 ? 0 : 1) << where[window];
            } else {
                EXPECT_EQ(answer, 0);
            }
            EXPECT_EQ(t[Step::joined], window == 0 ? 0 : 1) << where[window];
            EXPECT_EQ(t[Step::blocking], window < 2 ? 0 : 1) << where[window];
            EXPECT_EQ(t[Step::taken], window < 2 ? 0 : 1) << where[window];
            EXPECT_EQ(t[Step::settled], window == 1 ? 1 : 0) << where[window];   // the trigger of a wait that never blocked, read before it ended
            EXPECT_EQ(t[Step::stray], 0);
            EXPECT_EQ(p.slot().threads[dir].load(), 0u);
            EXPECT_EQ(p.slot().state[dir].load() & (PollSlot::Claim | PollSlot::Parked), 0u);
            on_step = nullptr;
        }
    }
}

// A deadline in each way it ends a thread's wait: moved while the thread is
// blocked (the interrupt takes it; ready, so that the caller looks at the
// deadline again), passing while it is blocked (the deadline's timer's
// interrupt; timed out), and moved between the thread's start and its join
// (here at its first wait, before its queue is made), when the interrupt
// finds no thread listed: the look after the join sees the generation
// moved and the wait answers ready without blocking. Without the look, that
// wait slept for good (the watchdog's close ended it closed)
TEST(NetPollThread_Tests, ADeadlineEndsAThreadsWait) {
    for (int way = 0; way < 3; ++way) {
        Pair p;
        Watch w(p.slot());
        Tally t;
        action_d = &p.d();
        if (way == 1) {
            p.d().set_deadline(Read, sgcl::clock::now() + 50ms);
        }
        if (way == 2) {
            action_at = int(Step::queue);
            on_step = &move_deadline_at_step;
        }
        std::atomic<WaitResult> r = {WaitResult::failed};
        std::thread th([&] {
            mine = &t;
            r = p.d().wait(Read);
            mine = nullptr;
        });
        if (way == 0) {
            EXPECT_TRUE(test_wait::eventually([&] { return t[Step::blocking] == 1; }));
            p.d().set_deadline(Read, sgcl::clock::now() + 1h);
        }
        {
            Watchdog dog(WakeNet, [&] { p.d().close(); });
            th.join();
            EXPECT_FALSE(dog.fired) << way;
        }
        EXPECT_EQ(r.load(), way == 1 ? WaitResult::timed_out : WaitResult::ready) << way;
        if (way == 0) {
            EXPECT_EQ(t[Step::taken], 1);
        }
        if (way == 2) {
            EXPECT_EQ(action_at.load(), -1);
            EXPECT_EQ(t[Step::joined], 1);
            EXPECT_EQ(t[Step::blocking], 0);   // the look answered
        }
        EXPECT_EQ(t[Step::stray], 0);
        EXPECT_EQ(p.slot().threads[Read].load(), 0u);
        on_step = nullptr;
    }
}

// The reactor's stop ends a thread's wait cancelled: blocked (the stop's
// sweep interrupts every slot), or between the join and the look (the look
// sees the reactor's incarnation gone). The next wait starts the reactor
// again and is woken by its byte
TEST(NetPollThread_Tests, AStopOfTheReactorEndsAThreadsWait) {
    for (int way = 0; way < 2; ++way) {
        Pair p;
        Watch w(p.slot());
        Tally t;
        if (way == 1) {
            action_at = int(Step::joined);
            on_step = &stop_reactor_at_step;
        }
        std::atomic<WaitResult> r = {WaitResult::failed};
        std::thread th([&] {
            mine = &t;
            r = p.d().wait(Read);
            mine = nullptr;
        });
        if (way == 0) {
            EXPECT_TRUE(test_wait::eventually([&] { return t[Step::blocking] == 1; }));
            sgcl::async::detail::reactor_instance().stop();
        }
        {
            Watchdog dog(WakeNet, [&] { p.d().close(); });
            th.join();
            EXPECT_FALSE(dog.fired) << way;
        }
        EXPECT_EQ(r.load(), WaitResult::cancelled) << way;
        EXPECT_EQ(t[Step::blocking], way == 0 ? 1 : 0) << way;
        on_step = nullptr;
        send1(p.peer);
        Watchdog dog(WakeNet, [&] { p.d().close(); });
        EXPECT_EQ(p.d().wait(Read), WaitResult::ready) << way;   // the next wait: the reactor started again
        EXPECT_EQ(recv1(p.fd()), 1);
        EXPECT_FALSE(dog.fired);
    }
    sgcl::async::scheduler::stop();
}

namespace {
    // One wait of a task, under an operation's hold as the modules make it
    sgcl::async::task<WaitResult> wait_in_task(tracked_ptr<Holder> h, int dir) {
        Operation op(h->d);
        if (!op) {
            co_return WaitResult::closed;
        }
        co_return co_await h->d.async_wait(dir);
    }
}

// A thread and a task waiting on one descriptor at once: the task in the
// slot's word, the number registered with the reactor for it, the thread on
// the slot's list in its own queue. A byte wakes both (each tries its call),
// and a close ends both; nothing is left on the slot
TEST(NetPollThread_Tests, AThreadAndATaskOnOneDescriptorAreBothWoken) {
    for (int round = 0; round < 2; ++round) {
        Pair p;
        Watch w(p.slot());
        auto task = sgcl::async::spawn(wait_in_task(p.h, Read));
        ASSERT_TRUE(test_wait::eventually([&] { return (p.slot().state[Read].load() & PollSlot::Parked) != 0; }));
        Tally t;
        std::atomic<WaitResult> r = {WaitResult::failed};
        std::thread th([&] {
            mine = &t;
            r = p.d().wait(Read);
            mine = nullptr;
        });
        ASSERT_TRUE(test_wait::eventually([&] { return t[Step::blocking] == 1; }));
        if (round == 0) {
            send1(p.peer);
        } else {
            p.d().close();
        }
        Watchdog dog(WakeNet, [] { std::abort(); });
        const WaitResult expected = round == 0 ? WaitResult::ready : WaitResult::closed;
        EXPECT_EQ(task.wait(), expected) << round;
        th.join();
        EXPECT_EQ(r.load(), expected) << round;
        EXPECT_EQ(t[round == 0 ? Step::fired : Step::taken], 1) << round;
        EXPECT_EQ(p.slot().threads[Read].load(), 0u);
        EXPECT_EQ(p.slot().state[Read].load() & (PollSlot::Claim | PollSlot::Parked), 0u);
    }
    sgcl::async::scheduler::stop();
}

namespace {
    std::atomic<int> consume_once = {0};   // the first woken thread's fired step reads the byte itself
    std::atomic<int> hold_once = {0};      // the next fired step holds its thread before its leave
    std::atomic<long> fired_while_held = {-1};
    std::atomic<Tally*> held_tally = {nullptr};
    std::atomic<int> window_once = {0};         // the next fired step holds its thread, still listed, until `window_want` wakes were counted and the window's time more
    std::atomic<long> window_want = {0};
    std::atomic<int> window_consume = {0};      // the held thread reads the byte at the window's end, before its leave; else the window waits for another to read it
    std::atomic<int> window_open = {0};         // set with window_once where the held thread does not read the byte: every other fired step holds its thread, still listed, until the counts are read
    std::atomic<Tally*> window_other = {nullptr};   // a thread the window must not see woken
    std::atomic<long> fired_in_window = {-1};
    std::atomic<long> handing_in_window = {-1};
    std::atomic<long> other_fired_in_window = {-1};

    // At the fired step, before the thread leaves the list: the byte read
    // by the woken thread, or the thread held there up to 300 ms while the
    // test looks whether another thread is woken by the same byte meanwhile;
    // or (the window) held there, still listed, until the test's count of
    // woken threads is reached and 100 ms more, the counts then read. With
    // window_open every other woken thread is held at its fired step too,
    // still listed, so the byte lies unread for the whole window: a thread
    // registered beyond the expected ones is then woken by it for sure (the
    // filter run at the retrieval finds the byte, P4), not only when its
    // retrieval comes before the other woken thread's read. A thread woken
    // beyond them 100 ms late escapes the look, so the 100 ms are a net for
    // the defect; the passing run waits on conditions alone. The others then
    // go on and one of them reads the byte, and the held thread leaves only
    // after the byte is gone (however late that reader comes from its leave
    // to its try), the handovers counted then: were it to leave first, the
    // last registered one with the byte unread, the registration it hands on
    // would report the byte at once (P1) and wake a third thread. With
    // window_consume the held thread reads the byte itself before its leave
    void at_fired(Step s) {
        if (s != Step::fired) {
            return;
        }
        if (consume_once.exchange(0)) {
            (void)recv1(action_fd.load());
        } else if (hold_once.exchange(0)) {
            Tally* all = held_tally.load();
            const long mine_now = (*all)[Step::fired];
            (void)test_wait::eventually([&] { return (*all)[Step::fired] > mine_now; }, 300ms);
            fired_while_held = (*all)[Step::fired];
        } else if (window_once.exchange(0)) {
            Tally* all = held_tally.load();
            (void)test_wait::eventually([&] { return (*all)[Step::fired] >= window_want.load(); });
            std::this_thread::sleep_for(100ms);   // the net for a wake beyond the expected ones
            if (Tally* other = window_other.load()) {
                other_fired_in_window = (*other)[Step::fired];
            }
            const long fired = (*all)[Step::fired];
            if (window_consume.exchange(0)) {
                handing_in_window = (*all)[Step::handing];
                (void)recv1(action_fd.load());
            } else {
                window_open = 0;   // the others go on: one of them reads the byte
                (void)test_wait::eventually([] { return !byte_unread(action_fd.load()); });
                handing_in_window = (*all)[Step::handing];
            }
            fired_in_window = fired;
        } else if (window_open.load()) {
            (void)test_wait::eventually([] { return window_open.load() == 0; });
        }
    }

    void window_off() {
        consume_once = 0;
        hold_once = 0;
        window_once = 0;
        window_consume = 0;
        window_open = 0;
        window_other = nullptr;
        fired_while_held = -1;
        fired_in_window = -1;
        handing_in_window = -1;
        other_fired_in_window = -1;
    }
}

// k threads on one direction of one descriptor, two of them registered (the
// first two that joined; the others sleep on their user events): a byte
// that lies unread wakes those two and no third, both held at their wakes
// while the test counts. The second leaves beside the first, which is still
// on the list: no registration is handed on while a registered thread is
// listed. The first then leaves, the last registered one: its leave hands
// the registration to the next thread (the handover, on demand), and no
// registration is ever taken back out of another thread's queue. A close
// ends every thread, one trigger each, sent under the slot's lock
TEST(NetPollThread_Tests, OneByteWakesTwoOfManyThreadsAndTheLastRegisteredOneHandsOn) {
    const unsigned k = std::max(4u, std::thread::hardware_concurrency());
    Pair p;
    Watch w(p.slot());
    action_fd = p.fd();
    held_tally = &w.all;
    window_off();
    on_step = &at_fired;
    std::unique_ptr<Reader[]> readers(new Reader[k]);
    for (unsigned i = 0; i < k; ++i) {
        readers[i].start(p.d(), 1);
    }
    ASSERT_TRUE(test_wait::eventually([&] { return w[Step::blocking] == long(k) && p.slot().threads[Read].load() == k; }));
    EXPECT_EQ(w[Step::handing], 0);   // a join hands nothing on
    window_want = 2;
    window_open = 1;
    window_once = 1;
    send1(p.peer);
    ASSERT_TRUE(test_wait::eventually([&] { return fired_in_window.load() >= 0; }));
    EXPECT_EQ(fired_in_window.load(), 2);     // the two registered threads, and no third, while the byte lay unread
    EXPECT_EQ(handing_in_window.load(), 0);   // the second left beside the first, still listed, and read: nothing handed on
    // the second read the byte and ended; the first, the last registered
    // thread, hands the registration on as it leaves, waits again and is
    // registered again beside the thread it handed to
    ASSERT_TRUE(test_wait::eventually([&] {
        int done = 0;
        for (unsigned i = 0; i < k; ++i) {
            done += readers[i].done.load() ? 1 : 0;
        }
        return done == 1 && p.slot().threads[Read].load() == k - 1 && w[Step::blocking] == long(k) + 1;
    }));
    EXPECT_EQ(w[Step::handing], 1);
    EXPECT_EQ(w[Step::made_head], 0);
    const long triggered = w[Step::triggered];
    p.d().close();
    {
        Watchdog dog(WakeNet, [] { std::abort(); });
        for (unsigned i = 0; i < k; ++i) {
            readers[i].join();
        }
    }
    int got = 0;
    for (unsigned i = 0; i < k; ++i) {
        got += readers[i].got.load();
        EXPECT_EQ(readers[i].last.load(), readers[i].got.load() == 1 ? WaitResult::ready : WaitResult::closed) << i;
    }
    EXPECT_EQ(got, 1);
    EXPECT_EQ(w[Step::triggered] - triggered, long(k) - 1);   // one trigger a thread listed at the close
    EXPECT_EQ(w[Step::stray], 0);
    EXPECT_EQ(p.slot().threads[Read].load(), 0u);
    held_tally = nullptr;
    window_off();
}

namespace {
    // A thread of two waits on one descriptor, held between them at a gate
    // the test opens: what it read, the results of its waits, its tries
    // that answered EAGAIN
    struct Gated {
        Tally t;
        std::atomic<int> gate = {0};   // 1: past its first byte, waiting at the gate; 2: the gate open
        std::atomic<int> got = {0};
        std::atomic<int> tries = {0};
        std::atomic<WaitResult> last = {WaitResult::failed};
        std::thread th;
        Descriptor* on = nullptr;   // closed by the destructor of a thread still running (an assertion's early return)

        void start(Descriptor& d) {
            on = &d;
            th = std::thread([this, &d] {
                mine = &t;
                for (;;) {
                    Operation op(d);
                    if (!op) {
                        last = WaitResult::closed;
                        break;
                    }
                    d.prepare(Read);
                    if (recv1(d.fd()) == 1) {
                        if (++got == 2) {
                            break;
                        }
                        gate = 1;
                        while (gate.load() != 2) {
                            std::this_thread::yield();
                        }
                        continue;
                    }
                    ++tries;
                    WaitResult r = d.wait(Read);
                    last = r;
                    if (r != WaitResult::ready) {
                        break;
                    }
                }
                mine = nullptr;
            });
        }

        void join() {
            if (th.joinable()) {
                th.join();
            }
        }

        ~Gated() {
            if (th.joinable()) {   // a test that returned early: its next try or wait ends closed
                on->close();
                gate = 2;
            }
            join();
        }
    };
}

// A thread that keeps the number registered from its last wait, joining
// behind two registered threads, takes its registration out of its queue:
// a byte that lies unread wakes the two and not the third (both held at
// their wakes while the test counts). Without the take-out three
// had the number registered, and all three woke for one byte
TEST(NetPollThread_Tests, AThreadBehindTwoRegisteredKeepsNoRegistration) {
    Pair p;
    Watch w(p.slot());
    action_fd = p.fd();   // the window waits until the byte is read
    held_tally = &w.all;
    window_off();
    on_step = &at_fired;
    Gated a;
    a.start(p.d());   // its first wait, registered, keeps the registration
    ASSERT_TRUE(test_wait::eventually([&] { return a.t[Step::blocking] == 1; }));
    send1(p.peer);
    ASSERT_TRUE(test_wait::eventually([&] { return a.gate.load() == 1; }));
    Reader b;
    Reader c;
    b.start(p.d(), 1);
    ASSERT_TRUE(test_wait::eventually([&] { return b.t[Step::blocking] == 1 && p.slot().threads[Read].load() == 1; }));
    c.start(p.d(), 1);   // the two registered threads now
    ASSERT_TRUE(test_wait::eventually([&] { return c.t[Step::blocking] == 1 && p.slot().threads[Read].load() == 2; }));
    a.gate = 2;          // a waits again, its registration kept, behind the two
    ASSERT_TRUE(test_wait::eventually([&] { return a.t[Step::blocking] == 2 && p.slot().threads[Read].load() == 3; }));
    const long fired_before = w[Step::fired];
    window_other = &a.t;
    window_want = fired_before + 2;
    window_open = 1;
    window_once = 1;
    send1(p.peer);
    ASSERT_TRUE(test_wait::eventually([&] { return fired_in_window.load() >= 0; }));
    EXPECT_EQ(fired_in_window.load(), fired_before + 2);   // b and c
    EXPECT_EQ(other_fired_in_window.load(), 1);            // a: its first wait's wake alone
    EXPECT_TRUE(test_wait::eventually([&] { return b.got.load() + c.got.load() == 1; }));   // the byte read by one of the two
    p.d().close();   // the others' waits end
    {
        Watchdog dog(WakeNet, [] { std::abort(); });
        b.join();
        c.join();
        a.join();
    }
    EXPECT_EQ(w[Step::stray], 0);
    held_tally = nullptr;
    window_off();
}

// A thread that goes silent after its last act on the slot's list (its
// leave, under the slot's lock, the length stored there) while another
// thread waits behind and a third closes the descriptor: the close reads
// the length without the lock and takes the list under it, the waiting
// thread's record on its own stack; the silent thread's leave is ordered
// before both by the lock alone. The thread sanitizer's run of the package
// (DESIGN 1414: a thread silent after its last act on a record the other
// side reads) runs this test
TEST(NetPollThread_Tests, AThreadSilentAfterItsLeaveIsNotWokenByALaterClose) {
    Pair p;
    Watch w(p.slot());
    Gated a;
    a.start(p.d());   // one wait, then silent at its gate
    ASSERT_TRUE(test_wait::eventually([&] { return a.t[Step::blocking] == 1; }));
    send1(p.peer);
    ASSERT_TRUE(test_wait::eventually([&] { return a.gate.load() == 1; }));
    EXPECT_EQ(p.slot().threads[Read].load(), 0u);   // left: the list empty
    Reader b;
    b.start(p.d(), 1);
    ASSERT_TRUE(test_wait::eventually([&] { return b.t[Step::blocking] == 1 && p.slot().threads[Read].load() == 1; }));
    std::thread closer([&] { p.d().close(); });   // another thread than the waiting ones
    closer.join();
    {
        Watchdog dog(WakeNet, [] { std::abort(); });
        b.join();
    }
    EXPECT_EQ(b.last.load(), WaitResult::closed);
    EXPECT_EQ(w[Step::triggered], 1);   // the waiting thread alone: the silent one is no longer listed
    EXPECT_EQ(a.t[Step::taken], 0);
    a.gate = 2;   // its next try finds the descriptor closed
    a.join();
    EXPECT_EQ(a.last.load(), WaitResult::closed);
    EXPECT_EQ(a.got.load(), 1);
    EXPECT_EQ(w[Step::stray], 0);
}

// A thread handed the registration that leaves before the kernel reports
// it (here taken by a deadline moved while it sleeps, the byte read by the
// thread that handed it on) keeps it as its own from the end of that wait,
// as a registration its own call made: its next wait, on another number,
// takes it out and is not woken by the first number's next byte. Without
// that the registration stayed in its queue unknown and woke the thread for
// nothing (an event of another number)
TEST(NetPollThread_Tests, ARegistrationHandedOnAndNotReportedIsTheThreadsKeptOne) {
    Pair x;
    Pair y;
    Watch w(x.slot());
    also_watched = &y.slot();
    action_fd = x.fd();
    held_tally = &w.all;
    window_off();
    on_step = &at_fired;
    Tally ta;
    Tally tc;
    Tally tb;
    std::atomic<WaitResult> ra = {WaitResult::failed};
    std::atomic<WaitResult> rc = {WaitResult::failed};
    std::atomic<WaitResult> rb[2] = {WaitResult::failed, WaitResult::failed};
    std::thread a([&] {   // registered: one wait
        mine = &ta;
        ra = x.d().wait(Read);
        mine = nullptr;
    });
    ASSERT_TRUE(test_wait::eventually([&] { return ta[Step::blocking] == 1; }));
    std::thread c([&] {   // registered beside it: one wait
        mine = &tc;
        rc = x.d().wait(Read);
        mine = nullptr;
    });
    ASSERT_TRUE(test_wait::eventually([&] { return tc[Step::blocking] == 1 && x.slot().threads[Read].load() == 2; }));
    std::thread b([&] {   // behind the two on x, then a wait on y
        mine = &tb;
        rb[0] = x.d().wait(Read);
        rb[1] = y.d().wait(Read);
        mine = nullptr;
    });
    ASSERT_TRUE(test_wait::eventually([&] { return tb[Step::blocking] == 1 && x.slot().threads[Read].load() == 3; }));
    // a byte: both registered threads woken, the first held on the list
    // until the second has left, then reading the byte and leaving, the last
    // registered: its leave hands the registration to b, which sleeps on
    window_want = 2;
    window_consume = 1;
    window_once = 1;
    send1(x.peer);
    // an EXPECT: without the handover the threads still end (a and c by the
    // byte, or by the close of the net below where c was never woken, b by
    // the deadline below, or that close, and y's byte), so the test fails
    // rather than leaving joinable threads to end the program or a thread
    // asleep; after that close the send to x's peer below answers EPIPE
    // (the pair's SO_NOSIGPIPE), not a signal, and the test reaches its
    // verdict
    EXPECT_TRUE(test_wait::eventually([&] { return w[Step::handing] == 1; }));
    {
        Watchdog dog(WakeNet, [&] { x.d().close(); });
        a.join();
        c.join();
        EXPECT_FALSE(dog.fired);
    }
    EXPECT_EQ(ra.load(), WaitResult::ready);
    EXPECT_EQ(rc.load(), WaitResult::ready);
    EXPECT_EQ(tb[Step::fired], 0);
    x.d().set_deadline(Read, sgcl::clock::now() + 1h);   // b taken off the list, the registration never reported
    ASSERT_TRUE(test_wait::eventually([&] { return tb[Step::blocking] == 2; }));   // b blocked on y
    send1(x.peer);   // x's next byte: b's queue holds x's registration no more
    send1(y.peer);   // b's byte
    {
        Watchdog dog(WakeNet, [&] { y.d().close(); });
        b.join();
        EXPECT_FALSE(dog.fired);
    }
    EXPECT_EQ(rb[0].load(), WaitResult::ready);   // the generation moved
    EXPECT_EQ(rb[1].load(), WaitResult::ready);
    EXPECT_EQ(tb[Step::taken], 1);
    EXPECT_EQ(tb[Step::fired], 1);   // by y's byte alone
    EXPECT_EQ(tb[Step::stray], 0);
    held_tally = nullptr;
    window_off();
}

namespace {
    // Three threads on one descriptor: the first leaves on its look (its
    // generation moved between its start and its join) after the second
    // joined, registered beside it, and the third behind the two; each
    // started by the joined step of the one before, the first going on once
    // the third has joined
    std::atomic<int> phase = {0};
    std::thread second_thread;
    std::thread third_thread;
    Tally second_tally;
    Tally third_tally;
    std::atomic<WaitResult> second_result = {WaitResult::failed};
    std::atomic<WaitResult> third_result = {WaitResult::failed};

    void second_body() {
        mine = &second_tally;
        second_result = action_d.load()->wait(Read);
        mine = nullptr;
    }

    void third_body() {
        mine = &third_tally;
        third_result = action_d.load()->wait(Read);
        mine = nullptr;
    }

    void handover_steps(Step s) {
        if (s == Step::queue && phase.load() == 0) {
            phase = 1;
            action_d.load()->set_deadline(Read, sgcl::clock::now() + 1h);   // the first thread's generation moved: its look will see it
        } else if (s == Step::joined && phase.load() == 1) {
            phase = 2;
            second_thread = std::thread(&second_body);
            (void)test_wait::eventually([] { return phase.load() == 4; });
        } else if (s == Step::joined && phase.load() == 2) {
            phase = 3;   // the second joined, registered beside the first
            third_thread = std::thread(&third_body);
        } else if (s == Step::joined && phase.load() == 3) {
            phase = 4;   // the third joined, behind the two
        }
    }
}

// The handover on demand. A registered thread that leaves (here on its
// look: a deadline moved after its start) while another registered thread
// is on the list hands nothing on: that thread is woken by the byte. When
// that one leaves, the last registered, with a thread behind it, its leave
// hands the registration to that thread, which is woken by the byte still
// there; a handover the kernel refuses (here the hook's refusal) falls back
// to the nudge: the thread's user event, after which it registers the
// number itself. Without the handover the thread behind slept on a byte
// that had come
TEST(NetPollThread_Tests, TheLastRegisteredThreadThatLeavesHandsOnAndARefusedHandoverNudges) {
    for (int refused = 0; refused < 2; ++refused) {
        Pair p;
        Watch w(p.slot());
        action_d = &p.d();
        phase = 0;
        for (auto& n : second_tally.n) {
            n = 0;
        }
        for (auto& n : third_tally.n) {
            n = 0;
        }
        second_result = WaitResult::failed;
        third_result = WaitResult::failed;
        refusals = refused;
        on_step = &handover_steps;
        Tally t;
        std::atomic<WaitResult> r = {WaitResult::failed};
        std::thread first([&] {   // a fresh thread: its first wait has the queue step
            mine = &t;
            r = p.d().wait(Read);
            mine = nullptr;
        });
        {
            Watchdog dog(WakeNet, [&] { p.d().close(); });
            first.join();
            EXPECT_EQ(r.load(), WaitResult::ready) << refused;   // the generation moved: look again
            EXPECT_EQ(t[Step::blocking], 0) << refused;
            EXPECT_EQ(p.slot().threads[Read].load(), 2u) << refused;
            EXPECT_EQ(w[Step::handing], 0) << refused;   // the second is registered and listed: nothing handed on
            send1(p.peer);   // the second woken; its leave, the last registered thread's, hands on to the third
            if (second_thread.joinable()) {
                second_thread.join();
            }
            if (third_thread.joinable()) {
                third_thread.join();
            }
            EXPECT_FALSE(dog.fired) << refused;
        }
        EXPECT_EQ(w[Step::handing], 1) << refused;
        EXPECT_EQ(second_result.load(), WaitResult::ready) << refused;
        EXPECT_EQ(second_tally[Step::fired], 1) << refused;
        EXPECT_EQ(third_result.load(), WaitResult::ready) << refused;
        EXPECT_EQ(third_tally[Step::fired], 1) << refused;
        EXPECT_EQ(third_tally[Step::made_head], refused) << refused;              // nudged: woken to register itself
        EXPECT_EQ(third_tally[Step::blocking], 1 + refused) << refused;
        EXPECT_EQ(w[Step::stray], 0);
        EXPECT_EQ(recv1(p.fd()), 1);
        on_step = nullptr;
    }
}

// An event another reader took before the waiting thread retrieved it,
// made to come while the thread is between its waits (at the gate): its
// kept registration is set by the byte, which another reader then takes.
// The kernel runs the filter again at the retrieval and does not return
// such an event (kqueue(2); IoKqueueProps_Tests), so the thread, whose
// call answers EAGAIN, sleeps on until the next byte. Were it returned, the
// wait would answer ready and the call be tried once more: one try more,
// never a wait that sleeps on a byte that came
TEST(NetPollThread_Tests, AnEventAnotherReaderTookEndsNoWaitForNothing) {
    Pair p;
    Watch w(p.slot());
    Gated a;
    a.start(p.d());
    ASSERT_TRUE(test_wait::eventually([&] { return a.t[Step::blocking] == 1; }));
    send1(p.peer);
    ASSERT_TRUE(test_wait::eventually([&] { return a.gate.load() == 1; }));
    send1(p.peer);                  // the edge of a's kept registration
    ASSERT_EQ(recv1(p.fd()), 1);    // its byte taken by another reader
    a.gate = 2;
    ASSERT_TRUE(test_wait::eventually([&] { return a.t[Step::blocking] >= 2; }));
    send1(p.peer);                  // the byte a waits for
    {
        Watchdog dog(WakeNet, [&] { p.d().close(); });
        a.join();
        EXPECT_FALSE(dog.fired);
    }
    EXPECT_EQ(a.got.load(), 2);
    EXPECT_LE(a.tries.load(), 3);   // one before each wait, and at most one more for an event answered after its byte went
    EXPECT_EQ(w[Step::stray], 0);
    std::printf("[ event  ] a wait after an event another reader took: %d tries, %ld blocking calls, %ld fired\n", a.tries.load(), a.t[Step::blocking], a.t[Step::fired]);
}

// An interrupt that takes a thread off the list after its wake and before
// its leave (here a deadline moved at its fired step) sends a trigger the
// thread has not retrieved: the wait reads it from its queue, without
// waiting, before it ends, and the thread's next wait blocks until its own
// byte. Without that read the next wait was woken by the trigger for
// nothing (a stray user event)
TEST(NetPollThread_Tests, ATriggerAfterAWakeIsReadBeforeTheWaitEnds) {
    Pair p;
    Watch w(p.slot());
    Mine me;
    action_d = &p.d();
    action_at = int(Step::fired);
    on_step = &move_deadline_at_step;
    std::thread sender([&] {
        for (int i = 1; i <= 2; ++i) {
            (void)test_wait::eventually([&] { return me[Step::blocking] == i; });
            send1(p.peer);
        }
    });
    Watchdog dog(WakeNet, [&] { p.d().close(); });
    EXPECT_EQ(p.d().wait(Read), WaitResult::ready);
    EXPECT_EQ(action_at.load(), -1);
    EXPECT_EQ(me[Step::settled], 1);   // the trigger of the take, read before the wait ended
    EXPECT_EQ(recv1(p.fd()), 1);
    EXPECT_EQ(p.d().wait(Read), WaitResult::ready);
    EXPECT_EQ(recv1(p.fd()), 1);
    sender.join();
    EXPECT_FALSE(dog.fired);
    EXPECT_EQ(me[Step::fired], 2);
    EXPECT_EQ(me[Step::blocking], 2);
    EXPECT_EQ(me[Step::stray], 0);
}

// The kept registration ends with the number's life: the number closed
// (the close takes the registration out of every queue, kqueue(2)) and
// given to another descriptor, a wait of the same thread on it registers
// again (the slot's generation moved) and is woken by its own byte. Had the
// thread believed its registration still there, it would have slept for
// good. The earlier life's last try left its mark on the thread (a prepare
// followed by no wait: NetPoll_Tests.AMarkOfAnEarlierDescriptorOfTheNumber-
// IsNotTaken for a task's wait); the thread's wait takes it off the thread
// unused
TEST(NetPollThread_Tests, AKeptRegistrationEndsWithTheNumbersLife) {
    int q[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, q), 0);   // made while the number is taken: on other numbers
    nonblocking(q[0]);
    nonblocking(q[1]);
    int number;
    {
        Pair a;
        number = a.fd();
        Watch w(a.slot());
        Mine me;
        std::thread sender([&] {
            (void)test_wait::eventually([&] { return me[Step::blocking] == 1; });
            send1(a.peer);
        });
        Watchdog dog(WakeNet, [&] { a.d().close(); });
        EXPECT_EQ(a.d().wait(Read), WaitResult::ready);   // registered and kept
        sender.join();
        a.d().prepare(Read);                              // the try's mark, on this thread
        EXPECT_EQ(recv1(a.fd()), 1);                      // the try reads: no wait follows, the mark stays
    }   // closed: the generation moved
    int moved = ::fcntl(q[1], F_DUPFD_CLOEXEC, number);   // the number itself, now free
    ASSERT_GE(moved, 0);
    ::close(q[1]);
    q[1] = moved;
    ASSERT_EQ(q[1], number) << "the number " << number << " was taken by another thread meanwhile";
    tracked_ptr<Holder> h = make_tracked<Holder>(q[1]);
    ASSERT_EQ(sgcl::async::detail::poll_edge_mark.slot, &slot_of(number));   // the earlier life's mark, still on the thread
    {
        Watch w(slot_of(number));
        Mine me;
        std::thread sender([&] {
            (void)test_wait::eventually([&] { return me[Step::blocking] == 1; });
            send1(q[0]);
        });
        Watchdog dog(WakeNet, [&] { h->d.close(); });
        EXPECT_EQ(h->d.wait(Read), WaitResult::ready);
        sender.join();
        EXPECT_FALSE(dog.fired);
        EXPECT_EQ(sgcl::async::detail::poll_edge_mark.slot, nullptr);   // the earlier life's mark taken off the thread, unused
        EXPECT_EQ(recv1(q[1]), 1);   // woken by its own byte
        EXPECT_EQ(me[Step::fired], 1);
        EXPECT_EQ(me[Step::stray], 0);
    }
    h->d.close();
    ::close(q[0]);
}

// A thread keeps one registration: a wait for another number takes the
// kept one out of its queue (under that number's slot lock, its generation
// still the registration's), and a wait for the other direction of the
// same number takes it out too. A byte on the old number or direction then
// wakes nothing; without the take-out it woke the wait for nothing (an
// event of another number or direction: a stray step)
TEST(NetPollThread_Tests, AWaitForAnotherNumberOrDirectionTakesTheKeptRegistrationOut) {
    for (int way = 0; way < 2; ++way) {
        Pair x;
        Pair y;
        {
            Watch w(x.slot());
            Mine me;
            std::thread sender([&] {
                (void)test_wait::eventually([&] { return me[Step::blocking] == 1; });
                send1(x.peer);
            });
            Watchdog dog(WakeNet, [&] { x.d().close(); });
            EXPECT_EQ(x.d().wait(Read), WaitResult::ready);   // x's read registration kept
            sender.join();
            EXPECT_EQ(recv1(x.fd()), 1);
        }
        Pair& other = way == 0 ? y : x;
        const int dir = way == 0 ? Read : Write;
        if (dir == Write) {
            fill(x.fd());
        }
        Watch w(other.slot());
        Mine me;
        std::thread sender([&] {
            (void)test_wait::eventually([&] { return me[Step::blocking] == 1; });
            send1(x.peer);   // an edge of the kept registration's number and direction
            if (dir == Read) {
                send1(y.peer);
            } else {
                drain(x.peer);
            }
        });
        Watchdog dog(WakeNet, [&] { other.d().close(); });
        EXPECT_EQ(other.d().wait(dir), WaitResult::ready) << way;
        sender.join();
        EXPECT_FALSE(dog.fired);
        EXPECT_EQ(me[Step::stray], 0) << way;
        EXPECT_EQ(me[Step::fired], 1) << way;
    }
}

namespace {
    // The process's open descriptors, by a look at each number
    int open_descriptors() {
        struct rlimit l;
        ::getrlimit(RLIMIT_NOFILE, &l);
        const int top = int(std::min<rlim_t>(l.rlim_cur, 1 << 16));
        int n = 0;
        for (int fd = 0; fd < top; ++fd) {
            n += ::fcntl(fd, F_GETFD) != -1 ? 1 : 0;
        }
        return n;
    }
}

// A thread that waited holds one descriptor more, its queue, until it ends:
// the process's open descriptors counted before the thread's first wait,
// while it lives, and after its end
TEST(NetPollThread_Tests, AThreadsQueueIsClosedAtItsEnd) {
    Pair p;
    (void)sgcl::async::detail::reactor_instance().running();   // the reactor's own queue, made before the count
    send1(p.peer);
    const int before = open_descriptors();
    std::atomic<int> step = {0};
    std::atomic<WaitResult> r = {WaitResult::failed};
    std::thread th([&] {
        r = p.d().wait(Read);   // its first wait: its queue made
        step = 1;
        while (step.load() != 2) {
            std::this_thread::yield();
        }
    });
    ASSERT_TRUE(test_wait::eventually([&] { return step.load() == 1; }));
    const int during = open_descriptors();
    step = 2;
    th.join();
    const int after = open_descriptors();
    EXPECT_EQ(r.load(), WaitResult::ready);
    EXPECT_EQ(during, before + 1);   // the thread's queue
    EXPECT_EQ(after, before);        // closed at the thread's end
}

// A thread whose queue cannot be made (here refused by the hook, as when
// kqueue() fails for want of descriptors) waits in the slot's word as a
// task does, for the rest of its life: the queue is not asked for again
TEST(NetPollThread_Tests, AThreadWithoutAQueueWaitsInTheSlotsWord) {
    Pair p;
    Watch w(p.slot());
    Tally t;
    std::atomic<WaitResult> r[2] = {WaitResult::failed, WaitResult::failed};
    std::thread th([&] {
        mine = &t;
        refuse_my_queue = true;
        for (auto& x : r) {
            x = p.d().wait(Read);
            (void)recv1(p.fd());
        }
        mine = nullptr;
    });
    Watchdog dog(WakeNet, [&] { p.d().close(); });
    for (int i = 0; i < 2; ++i) {
        ASSERT_TRUE(test_wait::eventually([&] { return (p.slot().state[Read].load() & PollSlot::Parked) != 0; })) << i;
        EXPECT_EQ(p.slot().threads[Read].load(), 0u);
        send1(p.peer);
        ASSERT_TRUE(test_wait::eventually([&] { return r[i].load() != WaitResult::failed; })) << i;
    }
    th.join();
    EXPECT_FALSE(dog.fired);
    EXPECT_EQ(r[0].load(), WaitResult::ready);
    EXPECT_EQ(r[1].load(), WaitResult::ready);
    EXPECT_EQ(t[Step::queue], 1);   // asked once
    EXPECT_EQ(t[Step::joined], 0);
}

namespace {
    // A thread's loop of tries and waits on one descriptor whose call would
    // block, until another thread closes it after `quiet`: the waits that
    // answered ready (each a wake for nothing: nothing came) and what the
    // tries answered other than EAGAIN
    struct Count {
        int readies = 0;
        int other = 0;   // a try that answered neither EAGAIN nor the call's success
        int done = 0;    // a try that succeeded
        int first_errno = 0;
    };

    Count count_waits(Descriptor& d, int dir, const std::function<ssize_t()>& try_call, std::chrono::milliseconds quiet) {
        Count c;
        std::thread th([&] {
            for (;;) {
                Operation op(d);
                if (!op) {
                    break;
                }
                d.prepare(dir);
                ssize_t n = try_call();
                if (n >= 0) {
                    ++c.done;
                    break;
                }
                if (errno != EAGAIN && errno != EWOULDBLOCK) {
                    ++c.other;
                    c.first_errno = c.first_errno ? c.first_errno : errno;
                    break;
                }
                if (d.wait(dir) != WaitResult::ready) {
                    break;
                }
                ++c.readies;
            }
        });
        std::this_thread::sleep_for(quiet);   // the scenario's length, not a wait for a condition
        d.close();
        Watchdog dog(WakeNet, [] { std::abort(); });
        th.join();
        return c;
    }

    struct Pty {
        int master = -1;
        int slave = -1;

        Pty() {
            master = ::posix_openpt(O_RDWR | O_NOCTTY);
            if (master >= 0 && ::grantpt(master) == 0 && ::unlockpt(master) == 0) {
                if (const char* name = ::ptsname(master)) {
                    slave = ::open(name, O_RDWR | O_NOCTTY);
                }
            }
        }
    };
}

// A descriptor of each kind the library waits on, whose call would block
// and to which nothing comes: a thread's waits for it end only at the close,
// a wake for nothing at most once or twice (the registration's first report
// of a kind the kernel calls ready while its call answers EAGAIN, the
// filter's run at the registration). The pty's master with its terminal
// side closed is such a kind: a registration that reported it for as long
// as it stays so (a level one, kept or made every wait) spun through about
// 14 000 waits in the probe's run of the pty tests (DESIGN 1443); the
// registration by edges reports it once. Sockets (a read, a write into a
// full buffer, a datagram's write), pipes (both ends), a terminal (the
// pty's terminal side, nothing typed)
TEST(NetPollThread_Tests, AQuietDescriptorOfEveryKindCostsAFewWaits) {
    const auto quiet = 200ms;
    char b[1] = {'x'};
    auto run = [&](const char* name, int fd, int dir, auto try_call) {
        tracked_ptr<Holder> h = make_tracked<Holder>(fd);
        Count c = count_waits(h->d, dir, try_call, quiet);
        EXPECT_EQ(c.other, 0) << name << ": a try answered errno " << c.first_errno;
        EXPECT_EQ(c.done, 0) << name << ": a try succeeded";
        EXPECT_LE(c.readies, 2) << name;
        std::printf("[ quiet  ] %-36s %d waits answered ready in %lld ms\n", name, c.readies, (long long)quiet.count());
    };
    {
        int p[2];
        ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
        nonblocking(p[0]);
        nonblocking(p[1]);
        int fd = p[1];
        run("a socket's read", fd, Read, [fd, &b] { return ::recv(fd, b, 1, 0); });
        ::close(p[0]);
    }
    {
        int p[2];
        ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
        nonblocking(p[0]);
        nonblocking(p[1]);
        fill(p[1]);
        int fd = p[1];
        run("a socket's write, its buffer full", fd, Write, [fd, &b] { return ::send(fd, b, 1, 0); });
        ::close(p[0]);
    }
    {
        int p[2];
        ASSERT_EQ(::socketpair(AF_UNIX, SOCK_DGRAM, 0, p), 0);
        nonblocking(p[0]);
        nonblocking(p[1]);
        std::vector<char> d(1024, 'd');
        while (::send(p[1], d.data(), d.size(), 0) > 0) {
        }
        const int e = errno;
        int fd = p[1];
        if (e == EAGAIN || e == EWOULDBLOCK) {
            run("a datagram socket's write, no room", fd, Write, [fd, &d] { return ::send(fd, d.data(), d.size(), 0); });
        } else {
            // the system answers a full datagram socket with ENOBUFS, which the library takes as an error and never
            // waits for (net's udp socket: a wait for room would spin, as in Go)
            EXPECT_EQ(e, ENOBUFS);
            std::printf("[ quiet  ] a datagram socket's write, no room: the send answers errno %d, not waited for\n", e);
            ::close(fd);
        }
        ::close(p[0]);
    }
    {
        int p[2];
        ASSERT_EQ(::pipe(p), 0);
        nonblocking(p[0]);
        nonblocking(p[1]);
        int fd = p[0];
        run("a pipe's read end", fd, Read, [fd, &b] { return ::read(fd, b, 1); });
        ::close(p[1]);
    }
    {
        int p[2];
        ASSERT_EQ(::pipe(p), 0);
        nonblocking(p[0]);
        nonblocking(p[1]);
        std::vector<char> d(65536, 'd');
        while (::write(p[1], d.data(), d.size()) > 0) {
        }
        while (::write(p[1], d.data(), 1) > 0) {
        }
        int fd = p[1];
        run("a pipe's write end, the pipe full", fd, Write, [fd, &b] { return ::write(fd, b, 1); });
        ::close(p[0]);
    }
    {
        Pty t;
        ASSERT_GE(t.slave, 0);
        nonblocking(t.slave);
        int fd = t.slave;
        run("a terminal, nothing typed", fd, Read, [fd, &b] { return ::read(fd, b, 1); });
        ::close(t.master);
    }
    {
        Pty t;
        ASSERT_GE(t.slave, 0);
        nonblocking(t.master);
        int fd = t.master;
        run("a pty's master, nothing written", fd, Read, [fd, &b] { return ::read(fd, b, 1); });
        ::close(t.slave);
    }
}

// The pty's master read while its terminal side is closed between two
// commands (IoPty_Tests.ASecondCommandOpensTheTerminalAgain, run here with
// the thread's waits counted): the kernel calls the master ready while its
// read answers EAGAIN until the second command opens the terminal again. A
// registration that reported it for as long as it stays so (a level one,
// kept or made every wait) spun through about 14 000 waits in the probe's
// run (DESIGN 1443); the registration by edges makes a few, one for each
// piece of output and the close of a session
TEST(NetPollThread_Tests, APtysMasterBetweenTwoCommandsCostsAFewWaits) {
    io::pty p = io::open_pty().value();
    Watch w(slot_of(p.fd()));
    // Each shell outside the time cap of tests/common/capped_run.h: on the
    // terminal it is what the test drives, the library's start of a
    // program on a pty, and the cap's wrapper would put it in a background
    // group of the terminal's session. Its net and its end on every way out
    // are tests/net/terminal_child.h's: past the hang net its session is
    // killed, the terminal closes and a read below ends (DESIGN 1603)
    io::command first("/bin/sh", "-c", "echo one");   // outside the cap: a shell on a pty the test drives, no query to a reference; its net is terminal_child (DESIGN 1603)
    ASSERT_TRUE(p.start(first));
    test_helpers::terminal_child first_net(first, test_wait::hang_net());
    std::string seen;
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (seen.find("one\r\n") == std::string::npos && std::chrono::steady_clock::now() < deadline) {
        sgcl::byte c[512];
        auto n = p.read(sgcl::span<sgcl::byte>(c, sizeof c));
        ASSERT_TRUE(n && *n != 0) << (first_net.fired() ? "the shell killed past its net" : "");
        seen.append(reinterpret_cast<const char*>(c), *n);
    }
    ASSERT_TRUE(first.wait());
    first_net.release();
    EXPECT_FALSE(first_net.fired());   // a shell its net ended fails the test, never passes
    io::command second("/bin/sh", "-c", "echo two; stty size");   // outside the cap: a shell on a pty the test drives, no query to a reference; its net is terminal_child (DESIGN 1603)
    ASSERT_TRUE(p.start(second));
    test_helpers::terminal_child second_net(second, test_wait::hang_net());
    auto all = io::read_all_text(p);
    ASSERT_TRUE(all) << all.error().message();
    std::string out(all->as_string_view());
    EXPECT_NE(out.find("two\r\n"), std::string::npos) << out << (second_net.fired() ? " (the shell killed past its net)" : "");
    ASSERT_TRUE(second.wait());
    second_net.release();
    EXPECT_FALSE(second_net.fired());
    const long waits = w[Step::blocking];
    std::printf("[ pty    ] two commands: %ld waits of the reading thread (%ld fired, %ld queued)\n", waits, w[Step::fired], w[Step::queue]);
    EXPECT_GE(waits, 1);   // the thread's form ran: the output came after the first try
    EXPECT_LE(waits, 16);  // a few for each command's output and its end; the level form's spin is thousands
    EXPECT_EQ(w[Step::stray], 0);
}

// The interrupt takes the whole list under the slot's lock and wakes each
// thread with one call (its user event's trigger): k and 4k threads listed
// (k the cores), each woken once by a close, one trigger each, no call more
TEST(NetPollThread_Tests, AnInterruptWakesEveryListedThreadByOneCallEach) {
    const unsigned k = std::max(2u, std::thread::hardware_concurrency());
    for (unsigned n : {k, 4 * k}) {
        Pair p;
        Watch w(p.slot());
        std::unique_ptr<Reader[]> readers(new Reader[n]);
        for (unsigned i = 0; i < n; ++i) {
            readers[i].start(p.d(), 1);
        }
        ASSERT_TRUE(test_wait::eventually([&] { return p.slot().threads[Read].load() == n && w[Step::blocking] == long(n); })) << n;
        const auto t0 = std::chrono::steady_clock::now();
        p.d().close();
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
        {
            Watchdog dog(WakeNet, [] { std::abort(); });
            for (unsigned i = 0; i < n; ++i) {
                readers[i].join();
            }
        }
        for (unsigned i = 0; i < n; ++i) {
            EXPECT_EQ(readers[i].last.load(), WaitResult::closed) << i;
        }
        EXPECT_EQ(w[Step::triggered], long(n)) << n;   // the calls made under the lock: one a thread
        EXPECT_EQ(w[Step::taken], long(n)) << n;
        EXPECT_EQ(w[Step::handing], 0) << n;
        EXPECT_EQ(w[Step::stray], 0) << n;
        EXPECT_EQ(p.slot().threads[Read].load(), 0u);
        std::printf("[ wake   ] %u threads listed: woken by %ld triggers, the close's call %lld us\n", n, w[Step::triggered], (long long)us);
    }
}

// A thread's wait makes no managed object (the slot's way made one waiter a
// wait): its record and the kernel's structures are plain memory of its
// frame. Managed memory is counted in Debug only
TEST(NetPollThread_Tests, AThreadsWaitMakesNoManagedObject) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug builds only";
    }
    Pair p;
    send1(p.peer);
    ASSERT_EQ(p.d().wait(Read), WaitResult::ready);   // the thread's queue made, the registration kept
    ASSERT_EQ(recv1(p.fd()), 1);
    memory_meter m;
    for (int i = 0; i < 100; ++i) {
        send1(p.peer);
        ASSERT_EQ(p.d().wait(Read), WaitResult::ready);
        ASSERT_EQ(recv1(p.fd()), 1);
    }
    m.stop();
    EXPECT_EQ(m.managed().allocations, 0u) << m.describe();
}

#endif
