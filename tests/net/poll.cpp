//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net: the descriptors' waits on the reactor (async/reactor.h: PollSlot;
// io/detail/descriptor.h). A descriptor is registered once, edge-triggered,
// and a wait parks in its slot's word: an edge that comes between a call's
// EAGAIN and the park must be kept and taken by the park, a close must end
// every waiter of both directions, a read and a write wait on one number
// at once, several waiters in one direction (tasks accepting on one
// listener) all get their turn, and a stop of the reactor ends a parked
// wait and a later one registers again. Each wait that could hang is under
// a watchdog that closes the descriptor, so that a lost wake fails the
// test rather than stopping the suite. Run under the thread and address
// sanitizers as well.
#include <tests/types.h>
#include <sgcl/net/net.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <sgcl/io/file.h>
#include <src/net/connection_state.h>
#include <src/async/timer_state.h>   // timers_instance().size()
#include <tests/common/eventually.h>
#include <tests/common/memory_meter.h>

using namespace sgcl::net;
using namespace sgcl::async;

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <fcntl.h>
#include <functional>
#include <mutex>
#include <poll.h>
#include <stdexcept>
#include <sys/resource.h>
#include <system_error>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    using Descriptor = net::detail::Descriptor;
    using WaitResult = net::detail::WaitResult;
    using PollSlot = sgcl::async::detail::PollSlot;

    struct Holder {
        explicit Holder(int fd)
        : d(fd) {
        }

        Descriptor d;
    };

    // A socket pair, both ends non-blocking; the second end is the
    // descriptor's (it closes it), the first the test's
    struct Pair {
        int peer = -1;
        tracked_ptr<Holder> h;

        Pair() {
            int p[2];
            [[maybe_unused]] int r = ::socketpair(AF_UNIX, SOCK_STREAM, 0, p);
            assert(r == 0);
            net::detail::prepare_socket(p[0]);
            net::detail::prepare_socket(p[1]);
            peer = p[0];
            h = make_tracked<Holder>(p[1]);
        }

        ~Pair() {
            h->d.close();
            ::close(peer);
        }

        int fd() const {
            return h->d.fd();
        }
    };

    PollSlot& slot_of(int fd) {
        return *sgcl::async::detail::reactor_instance().slot(fd);
    }

    // Spins until the direction's word has every bit of `bits`; false after
    // 30 s (a net, RULES tests under load, not a measure)
    bool until(int fd, int dir, uint64_t bits) {
        auto end = std::chrono::steady_clock::now() + 30s;
        while ((slot_of(fd).state[dir].load() & bits) != bits) {
            if (std::chrono::steady_clock::now() > end) {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }

    // Until a wait of the direction is registered, its deadline's timer armed:
    // a task's parked in the slot's word, a plain thread's listed beside it
    // (its own kernel queue, DESIGN 1443)
    bool waiting(int fd, int dir) {
        auto end = std::chrono::steady_clock::now() + 30s;
        PollSlot& s = slot_of(fd);
        while ((s.state[dir].load() & PollSlot::Parked) == 0 && s.threads[dir].load() == 0) {
            if (std::chrono::steady_clock::now() > end) {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }

    // The watchdogs' time below: a wait that hangs (a lost wake) is ended by
    // the watchdog's close and fails its test; 30 s, a net (RULES,
    // tests under load), not a measure of how soon the wake came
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

    ssize_t recv1(int fd) {
        char c;
        return ::recv(fd, &c, 1, 0);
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

    // One wait of a task, under an operation's hold as the modules make it
    task<WaitResult> wait_in_task(tracked_ptr<Holder> h, int dir) {
        net::detail::Operation op(h->d);
        if (!op) {
            co_return WaitResult::closed;
        }
        co_return co_await h->d.async_wait(dir);
    }

    // Whether the direction is ready by the kernel's level now (poll, no
    // wait): what a caller's try of its call would find
    bool level_ready(int fd, int dir) {
        pollfd q = {fd, short(dir == Descriptor::Read ? POLLIN : POLLOUT), 0};
        return ::poll(&q, 1, 0) == 1 && (q.revents & (q.events | POLLHUP | POLLERR));
    }

    // A ready for nothing: a wait that answers ready while the kernel's
    // level says not ready. The kernel's event of an earlier descriptor with
    // the same number, taken from the queue before that one's close and
    // handled after it, makes none: PollSlot::fire drops it by its
    // generation, the look and the step one compare-exchange (reactor.h:
    // PollChunk, fire), and an edge mark of the earlier life is no mark
    // (PollEdgeMark). What remains is in the descriptor's own life, the one
    // try more an edge-triggered wait allows: two events of the descriptor
    // handled at once by two threads (the second leaves Ready), a readiness
    // the library makes itself (fire for the generation now: a registration
    // the kernel refused), a mark of the same life taken by a later wait
    // without prepare. The tests below make one at will with the second form,
    // fire for the generation now (Stale).
    // A waiter fired so answers ready: before its park (the Ready left on
    // the slot, taken by its claim), or woken from it. A caller then tries
    // its call, finds EAGAIN and waits again; a wait of these tests has no
    // call, so it does the same itself: a ready answered while the kernel's
    // level says not ready and the descriptor is not closing is waited
    // again, at most StaleLimit times (a wait answering ready for nothing
    // over and over is a defect, and fails its test). A ready answered with
    // the descriptor closing is given as it is: a close ends a wait closed
    // (ACloseEndsEveryWaiterOfBothDirections), never with a try more.
    // `stale` counts the readies waited again.
    constexpr int StaleLimit = 4;

    task<WaitResult> park_in_task(tracked_ptr<Holder> h, int dir, std::atomic<int>* stale = nullptr) {
        net::detail::Operation op(h->d);
        if (!op) {
            co_return WaitResult::closed;
        }
        for (int again = 0;; ++again) {
            auto r = co_await h->d.async_wait(dir);
            if (r != WaitResult::ready || h->d.closing() || level_ready(h->d.fd(), dir) || again == StaleLimit) {
                co_return r;
            }
            if (stale) {
                stale->fetch_add(1);
            }
        }
    }
}

// The window between a call's EAGAIN and the park, both halves of it,
// made to happen rather than hoped for: the edge comes (and the reactor
// has handled it, the word says Ready) before the wait claims the
// direction, and the wait answers at once; the edge comes after the claim
// and before the publication, and the publication takes it and gives the
// claim up. An edge-triggered registration signals once: a lost Ready
// would leave the wait asleep for good (the watchdog's close ends it, as
// closed). A task's waits: a plain thread waits in a kernel queue of its
// own, where the number's registration answers for the edge
// (tests/net/poll_thread.cpp,
// AnEdgeBetweenTheTryAndTheWaitIsReportedByTheRegistration).
TEST(NetPoll_Tests, AnEdgeBetweenTheTryAndTheParkIsKept) {
    Pair p;
    int fd = p.fd();
    send1(p.peer);
    ASSERT_EQ(spawn(wait_in_task(p.h, Descriptor::Read)).wait(), WaitResult::ready);   // the first wait registers the descriptor
    ASSERT_EQ(recv1(fd), 1);
    for (int round = 0; round < 200; ++round) {
        ASSERT_EQ(recv1(fd), -1);                                  // EAGAIN: the call tried
        send1(p.peer);                                             // the edge, before the wait
        ASSERT_TRUE(until(fd, Descriptor::Read, PollSlot::Ready));
        {
            Watchdog dog(WakeNet, [&] { p.h->d.close(); });
            EXPECT_EQ(spawn(wait_in_task(p.h, Descriptor::Read)).wait(), WaitResult::ready);
            ASSERT_FALSE(dog.fired);
        }
        EXPECT_EQ(slot_of(fd).state[Descriptor::Read].load() & PollSlot::Flags, 0u);   // taken by the wait
        ASSERT_EQ(recv1(fd), 1);
    }
    for (int round = 0; round < 200; ++round) {
        ASSERT_EQ(recv1(fd), -1);
        auto& s = slot_of(fd);
        ASSERT_EQ(s.claim(Descriptor::Read), PollSlot::Claimed::ours);
        send1(p.peer);                                             // the edge, between the claim and the publication
        ASSERT_TRUE(until(fd, Descriptor::Read, PollSlot::Ready | PollSlot::Claim));
        uint64_t token = 0;
        EXPECT_FALSE(s.publish(Descriptor::Read, token));          // not parked: the readiness taken, the call tried again
        EXPECT_EQ(s.state[Descriptor::Read].load() & PollSlot::Flags, 0u);
        ASSERT_EQ(recv1(fd), 1);
    }
}

// The same window hit at random: a byte there and back a hundred
// thousand times between two tasks, and between a task and a thread,
// every read after an EAGAIN; one lost edge stops the exchange, and the
// watchdog's close ends it with an error. 30 s, 90 s under the thread
// sanitizer: 100 000 round trips take ~25 s there on an idle machine, and
// its stops of the whole process push a loaded run past 30 s
namespace {
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
    constexpr auto RoundTripWatchdog = std::chrono::seconds(90);
#else
    constexpr auto RoundTripWatchdog = std::chrono::seconds(30);
#endif
#else
    constexpr auto RoundTripWatchdog = std::chrono::seconds(30);
#endif
}

TEST(NetPoll_Tests, SingleBytesThereAndBackLoseNoWake) {
    for (int mode = 0; mode < 2; ++mode) {
        const long rounds = mode == 0 ? 100000 : 20000;
        int p[2];
        ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
        net::detail::prepare_socket(p[0]);
        net::detail::prepare_socket(p[1]);
        auto wrap = [](int fd) {
            return net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<net::detail::SocketConn>(fd, false, net::endpoint(), net::endpoint(), sgcl::string("pair"))));
        };
        net::connection a = wrap(p[0]), b = wrap(p[1]);
        auto echo = [](net::connection c, long n) -> task<long> {
            sgcl::vector<byte> x(1);   // an async read keeps its buffer: a managed one
            long done = 0;
            for (; done < n; ++done) {
                auto r = co_await c.async_read(x.as_slice());
                if (!r || *r != 1 || !co_await c.async_write(slice<const byte>(x))) {
                    break;
                }
            }
            co_return done;
        };
        auto echoing = spawn(echo(b, rounds));
        Watchdog dog(RoundTripWatchdog, [&] { a.close(); b.close(); });
        long done = 0;
        byte x[1] = {byte('p')};
        if (mode == 0) {
            auto ping = [](net::connection c, long n) -> task<long> {
                sgcl::vector<byte> x = {byte('p')};   // an async read keeps its buffer: a managed one
                long done = 0;
                for (; done < n; ++done) {
                    if (!co_await c.async_write(slice<const byte>(x))) {
                        break;
                    }
                    auto r = co_await c.async_read(x.as_slice());
                    if (!r || *r != 1) {
                        break;
                    }
                }
                co_return done;
            };
            done = spawn(ping(a, rounds)).wait();
        } else {
            for (; done < rounds; ++done) {   // the blocking form, a thread parked in the slot
                if (!a.write(span<const byte>(x, 1))) {
                    break;
                }
                auto r = a.read(x);
                if (!r || *r != 1) {
                    break;
                }
            }
        }
        EXPECT_EQ(done, rounds);
        EXPECT_EQ(echoing.wait(), rounds);
        EXPECT_FALSE(dog.fired);
        a.close();
        b.close();
    }
}

namespace {
    // Where a round of the close test below has a ready for nothing come
    // (PollSlot::fire for the generation now, as the library fires a
    // readiness it makes itself; a kernel's event of an earlier descriptor
    // on the number is dropped by its generation and makes none)
    enum class Stale {
        none,
        before_the_waits,   // a Ready left on both directions, taken by the first waiter's claim
        on_the_parked       // the parked waiters of both directions woken ready, before the close
    };

    // One round: waiters parked in both directions, one in each record and
    // two behind it on the overflow list for the read (the second writer
    // parked, or still on its way), a close from another thread; every
    // waiter ends closed and the slot is left cleared. Then the number given
    // to a new socket pair: its descriptor registers again (a new
    // generation) and its wait is woken by its own data. Returns the
    // readies waited again (park_in_task)
    int close_round(int round, Stale stale) {
        std::atomic<int> waited_again = {0};
        int reused;
        {
            Pair p;
            int fd = p.fd();
            reused = fd;
            fill(fd);
            if (stale == Stale::before_the_waits) {
                slot_of(fd).fire(Descriptor::Read, nullptr);
                slot_of(fd).fire(Descriptor::Write, nullptr);
            }
            std::vector<task<WaitResult>> readers, writers;
            readers.push_back(spawn(park_in_task(p.h, Descriptor::Read, &waited_again)));
            EXPECT_TRUE(until(fd, Descriptor::Read, PollSlot::Parked));
            readers.push_back(spawn(park_in_task(p.h, Descriptor::Read, &waited_again)));
            readers.push_back(spawn(park_in_task(p.h, Descriptor::Read, &waited_again)));
            EXPECT_TRUE(until(fd, Descriptor::Read, PollSlot::Parked | PollSlot::Overflow));
            writers.push_back(spawn(park_in_task(p.h, Descriptor::Write, &waited_again)));
            EXPECT_TRUE(until(fd, Descriptor::Write, PollSlot::Parked));
            writers.push_back(spawn(park_in_task(p.h, Descriptor::Write, &waited_again)));
            if (stale == Stale::on_the_parked) {
                // the parked record of each direction (the until()s above saw
                // them) is woken ready by the event, takes it for nothing and
                // waits again, before the close; a waiter behind, or one still
                // on its way, is woken too or meets the event as it comes
                int before = waited_again.load();
                slot_of(fd).fire(Descriptor::Read, nullptr);
                slot_of(fd).fire(Descriptor::Write, nullptr);
                auto end = std::chrono::steady_clock::now() + WakeNet;   // a net, not a measure
                while (waited_again.load() < before + 2 && std::chrono::steady_clock::now() < end) {
                    std::this_thread::yield();
                }
                EXPECT_GE(waited_again.load(), before + 2);
            } else {
                std::this_thread::sleep_for(round % 4 == 0 ? 5ms : 0ms);   // the second writer parked, or still on its way
            }
            std::thread([&] { p.h->d.close(); }).join();
            Watchdog dog(WakeNet, [] { std::abort(); });                    // a waiter the close missed would hang here
            for (auto& t : readers) {
                EXPECT_EQ(t.wait(), WaitResult::closed);
            }
            for (auto& t : writers) {
                EXPECT_EQ(t.wait(), WaitResult::closed);
            }
            EXPECT_EQ(slot_of(fd).state[Descriptor::Read].load() & PollSlot::Flags, 0u);
            EXPECT_EQ(slot_of(fd).state[Descriptor::Write].load() & PollSlot::Flags, 0u);
        }
        collector::force_collect(true);   // optional: the closed descriptors and the waiters collected under the next round
        int q[2];
        EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, q), 0);
        net::detail::prepare_socket(q[0]);
        net::detail::prepare_socket(q[1]);
        int mine = q[1] == reused ? 1 : q[0] == reused ? 0 : 1;   // the end that took the number, if one did
        tracked_ptr<Holder> h = make_tracked<Holder>(q[mine]);
        auto w = spawn(park_in_task(h, Descriptor::Read, &waited_again));
        std::this_thread::sleep_for(1ms);
        send1(q[1 - mine]);
        {
            Watchdog dog(WakeNet, [&] { h->d.close(); });
            EXPECT_EQ(w.wait(), WaitResult::ready);
        }
        h->d.close();
        ::close(q[1 - mine]);
        return waited_again.load();
    }
}

// A close from another thread with waiters parked in both directions: all
// five end closed, nothing hangs, and the number serves the next
// descriptor (close_round)
TEST(NetPoll_Tests, ACloseEndsEveryWaiterOfBothDirections) {
    for (int round = 0; round < 50; ++round) {
        close_round(round, Stale::none);
        if (HasFailure()) {
            return;
        }
    }
}

namespace {
    // The hook of ACloseDuringAWaitsRegistrationClosesTheNumberAfterIt:
    // the round's descriptor closed at the registration of its number, and
    // whether the number was still open when the kernel was asked to
    // register it (1), or not (0); -1 while the hook has not run
    std::atomic<Descriptor*> close_at_arm = {nullptr};
    std::atomic<int> close_at_arm_fd = {-1};
    std::atomic<int> open_at_registration = {-1};

    void close_at_registration(int fd) {
        if (fd != close_at_arm_fd.load()) {
            return;
        }
        if (Descriptor* d = close_at_arm.exchange(nullptr)) {
            d->close();
            open_at_registration.store(::fcntl(fd, F_GETFD) != -1 ? 1 : 0);
        }
    }

    // A task's wait that holds nothing of the descriptor, as
    // net::detail::Readiness's (the idle wait of a server's connection)
    task<WaitResult> wait_holding_nothing(tracked_ptr<Holder> h, int dir) {
        co_return co_await h->d.async_wait(dir);
    }
}

// A wait holds nothing of its descriptor while it parks (Readiness), so a
// close may come while the wait registers the number with the kernel: the
// close then leaves the ::close to the registration's hold, made after it,
// the number still the descriptor's when the kernel registers it, and the
// wait ends closed. The close is made inside the registration
// (poll_arm_test_hook), on the waiter's thread, for both directions, from
// a task's wait under an operation's hold and from one that holds nothing
// (a plain thread's wait registers the number in a queue of its own, under
// its own hold of the descriptor: tests/net/poll_thread.cpp,
// ACloseEndsAThreadsWaitInEveryWindow). On 34ddae04a the close's ::close ran at
// once, before the registration: the kernel was asked to register a
// closed number (EBADF: the wait failed) or one given to another
// descriptor meanwhile; made from another thread, as http::test_server's
// destructor made it, macOS left that close() asleep in the kernel for
// good (DESIGN 930). A read's round waits on an empty pair: a wait the
// hook's close never reaches (the registration moved away from the hook's
// point, the hook not run) would park for good, so the watchdog's close
// ends it after the net (30 s, not a measure) and the round fails, saying
// so and whether the hook ran
TEST(NetPoll_Tests, ACloseDuringAWaitsRegistrationClosesTheNumberAfterIt) {
    for (int round = 0; round < 4; ++round) {
        Pair p;
        const int dir = round % 2 ? Descriptor::Write : Descriptor::Read;
        close_at_arm_fd.store(p.fd());
        open_at_registration.store(-1);
        close_at_arm.store(&p.h->d);
        sgcl::async::detail::poll_arm_test_hook.store(&close_at_registration);
        WaitResult r;
        {
            Watchdog dog(WakeNet, [&] { p.h->d.close(); });
            r = round < 2 ? spawn(wait_in_task(p.h, dir)).wait() : spawn(wait_holding_nothing(p.h, dir)).wait();
            EXPECT_FALSE(dog.fired) << "round " << round << ": the wait did not end within the net, ended by the watchdog's close; the hook's close "
                                    << (open_at_registration.load() == -1 ? "never ran" : "ran");
        }
        sgcl::async::detail::poll_arm_test_hook.store(nullptr);
        close_at_arm_fd.store(-1);
        close_at_arm.store(nullptr);
        EXPECT_EQ(open_at_registration.load(), 1) << round;   // the hook ran, and the number was open under the registration
        EXPECT_EQ(r, WaitResult::closed) << round;
        EXPECT_TRUE(p.h->d.released()) << round;   // and given back after it
    }
}

namespace {
    std::atomic<PollSlot*> throw_at_fire = {nullptr};

    void throw_in_the_refusals_fire(PollSlot& s, int) {
        if (&s == throw_at_fire.load()) {
            throw std::runtime_error("the refused registration's wake");
        }
    }
}

// A registration the kernel refuses wakes the direction (Reactor::arm:
// fire), which may throw (an enqueue, a worker's start): the wait's hold
// of the registration is let go of then too, and a close of the
// descriptor after it gives the number back (released). The number is a
// high one, free, given to the descriptor and closed under it, as in
// AWaitTheReactorCannotMakeFailsRatherThanLoops; the throw is the fire's
// test hook. Failed on d0d7f9c8d, whose hold was an acquire and a release
// around the call: the throw skipped the release, and the close left the
// number to a hold nobody let go of (released() false)
TEST(NetPoll_Tests, AWaitsHoldOfARefusedRegistrationEndsWhenItsWakeThrows) {
    int p[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
    struct rlimit open_files;
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &open_files), 0);
    const int high = int(std::min<rlim_t>(open_files.rlim_cur, 4096) - 2);   // below the limit, far above what the program has open
    ASSERT_GT(high, p[1]);
    ASSERT_EQ(::fcntl(high, F_GETFD), -1) << "number " << high << " is open";
    ASSERT_EQ(::dup2(p[1], high), high);
    ::close(p[0]);
    ::close(p[1]);
    struct Unowned {
        explicit Unowned(int fd)
        : d(fd, false) {
        }

        Descriptor d;
    };
    tracked_ptr<Unowned> u = make_tracked<Unowned>(high);
    ::close(high);   // closed under the descriptor: the kernel refuses to register it
    throw_at_fire.store(sgcl::async::detail::reactor_instance().slot(high));
    sgcl::async::detail::poll_fire_test_hook.store(&throw_in_the_refusals_fire);
    bool threw = false;
    try {
        (void)u->d.wait(Descriptor::Read);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    sgcl::async::detail::poll_fire_test_hook.store(nullptr);
    throw_at_fire.store(nullptr);
    EXPECT_TRUE(threw);
    u->d.close();
    EXPECT_TRUE(u->d.released());   // the hold let go of: the close was the last
}

// The same rounds with a ready for nothing made to come (Stale): before the
// waits, which once made the first waiter answer ready at once and the
// test's look for it parked spin to its 30 s net; and on the parked
// waiters before the close. Each waiter takes the ready for nothing, waits
// again, and the close still ends all five closed: the round goes on at
// once and nothing waits for a net
TEST(NetPoll_Tests, AStaleEventOnTheNumberLeavesTheCloseRoundIntact) {
    for (int round = 0; round < 10; ++round) {
        EXPECT_EQ(close_round(round, Stale::before_the_waits), 2);   // the first reader and the first writer
        EXPECT_GE(close_round(round, Stale::on_the_parked), 2);      // at least the parked reader and writer
        if (HasFailure()) {
            return;
        }
    }
}

namespace {
    // The case of AMarkOfAnEarlierDescriptorOfTheNumberIsNotTaken on one
    // worker: from the earlier descriptor's prepare to the new one's claim
    // the task does not suspend, so the mark the prepare left on the worker
    // is the one the wait finds there. `number` and `ready_to_send` tell the
    // test's sender the number and when the wait has begun; the wait's
    // result, and whether the byte was there when it ended
    struct MarkCase {
        std::atomic<int> number = {-1};
        std::atomic<bool> marked = {false};      // the mark seen on the worker, naming the slot, before the wait
        std::atomic<bool> level = {false};
        std::atomic<bool> ended = {false};
        tracked_ptr<Holder> h;                   // the new descriptor, read by the test once the task has ended
        std::atomic<Descriptor*> d = {nullptr};  // the same, for the sender and the watchdog meanwhile (kept by `h`)
    };

    // The test's descriptors closed on every way out of it, a failed ASSERT
    // included (RULES pitfall 17): the next descriptor's pair and the number's
    // descriptor, once the task has made it
    struct MarkCaseEnds {
        int q[2] = {-1, -1};
        tracked_ptr<MarkCase> c;

        ~MarkCaseEnds() {
            if (c && c->h) {
                c->h->d.close();
            }
            for (int fd : q) {
                if (fd >= 0) {
                    ::close(fd);
                }
            }
        }
    };

    task<WaitResult> wait_after_an_earlier_lifes_mark(tracked_ptr<MarkCase> c, int fresh) {
        {
            Pair a;
            c->number = a.fd();
            send1(a.peer);
            if (co_await wait_in_task(a.h, Descriptor::Read) != WaitResult::ready) {   // registers; the kernel's event counted
                co_return WaitResult::failed;
            }
            a.h->d.prepare(Descriptor::Read);   // the try's mark, on this worker
            if ((sgcl::async::detail::poll_edge_mark.edge & PollSlot::EdgeMask) == 0 || recv1(a.fd()) != 1) {
                co_return WaitResult::failed;   // no count the new life's word lacks, or the try did not read
            }
        }   // the number closed: its generation moves, the count starts again
        // one end put on the number: F_DUPFD gives the lowest free number at
        // or above it, the number itself now that it is free, whatever another
        // thread of the program opens or closes below it meanwhile (a sweep
        // closing a connection an earlier test left to collection); the open
        // file, its O_NONBLOCK and the socket's options, shared. Only another
        // thread taking exactly this number in the window leaves the test
        // without its case
        const int number = c->number.load();
        int moved = ::fcntl(fresh, F_DUPFD_CLOEXEC, number);
        if (moved != number) {
            if (moved >= 0) {
                ::close(moved);
            }
            co_return WaitResult::failed;
        }
        c->h = make_tracked<Holder>(moved);
        c->d = &c->h->d;
        c->marked = sgcl::async::detail::poll_edge_mark.slot == &slot_of(number);   // the mark is still there, naming the slot
        net::detail::Operation op(c->h->d);
        auto r = co_await c->h->d.async_wait(Descriptor::Read);   // no prepare: the mark is another life's
        c->level = level_ready(number, Descriptor::Read);
        c->ended = true;
        co_return r;
    }
}

// The count a prepare keeps on its thread (PollEdgeMark) belongs to the
// descriptor whose try it came before. A try that read what it asked for
// is followed by no wait, and its mark stays on the thread; the number may
// then be closed and given to another descriptor, whose wait on that
// thread, made with no prepare of its own (a connect's, a readiness's, a
// test's), named the same slot and direction and took the mark: the count
// of the earlier descriptor's life against the new one's, moved by the
// close, made the wait answer ready at once for nothing. In a whole
// program a worker that ran another test's reads on a number keeps such a
// mark, and the close round above, whose waits make no prepare, counted a
// third ready for nothing in a shuffled run (3 for 2). The mark carries the
// number's generation now, and a wait under another generation takes it
// as no count: it parks, and is woken by its own data. A task's wait, on
// the worker that ran the earlier descriptor's try (a plain thread's wait
// in its own kernel queue takes no mark: tests/net/poll_thread.cpp,
// AKeptRegistrationEndsWithTheNumbersLife, the same case for a thread)
TEST(NetPoll_Tests, AMarkOfAnEarlierDescriptorOfTheNumberIsNotTaken) {
    // the next descriptor's pair, made while the number is still taken, so
    // that it lies on other numbers
    MarkCaseEnds ends;
    int pair[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, pair), 0);
    ends.q[0] = pair[0];
    ends.q[1] = pair[1];
    const int (&q)[2] = ends.q;
    net::detail::prepare_socket(q[0]);
    net::detail::prepare_socket(q[1]);
    tracked_ptr<MarkCase> c = make_tracked<MarkCase>();
    ends.c = c;
    auto t = spawn(wait_after_an_earlier_lifes_mark(c, q[1]));
    std::thread sender([&] {
        // the byte once the wait has parked, or nothing when it ended first
        auto end = std::chrono::steady_clock::now() + WakeNet;   // a net, not a measure
        while (!c->ended.load() && (!c->d.load() || !(slot_of(c->number.load()).state[Descriptor::Read].load() & PollSlot::Parked)) &&
               std::chrono::steady_clock::now() < end) {
            std::this_thread::yield();
        }
        if (!c->ended.load()) {
            send1(q[0]);
        }
    });
    WaitResult r;
    {
        Watchdog dog(WakeNet, [&] {
            if (Descriptor* d = c->d.load()) {
                d->close();
            }
        });
        r = t.wait();
    }
    sender.join();
    ASSERT_TRUE(c->h) << "the number " << c->number.load() << " was taken by another thread meanwhile, or the earlier descriptor's case did not come";
    EXPECT_TRUE(c->marked.load());
    EXPECT_EQ(r, WaitResult::ready);
    EXPECT_TRUE(c->level.load());   // woken by its own byte, not answered ready for nothing (the old code: at once, nothing to read)
}   // `ends` closes the number's descriptor and both ends of the pair (the number's descriptor holds its own copy of q[1])

namespace {
    // The descriptor the push hook closes, once (a plain pointer: the
    // Holder is held by the test's stack)
    std::atomic<Descriptor*> close_at_push = {nullptr};

    // The descriptor the fire hook closes, once, when the event is its slot's
    std::atomic<Descriptor*> close_at_fire = {nullptr};
    std::atomic<PollSlot*> close_at_fire_slot = {nullptr};

    void close_before_push(int) {
        if (auto d = close_at_push.exchange(nullptr)) {
            d->close();
        }
    }

    // The test hooks and their targets cleared on every way out of a
    // scope, a failed ASSERT included: a hook left set would close the
    // destroyed descriptor of this test in the next one
    struct LookWindow;
    std::atomic<LookWindow*> look_window = {nullptr};   // the look hook's window (below), read by the waiters' threads; one test at a time, cleared with the hooks
    std::atomic<int> look_calls = {0};                  // look_hook calls in progress: raised before the window's load, lowered at every return

    // The window let go of: no look_hook call starts on it after the null
    // store, and none still running holds it once the count is 0 (the
    // store and the count's load seq_cst, as the call's raise and its load
    // of the window: a call that raised after this load reads null). A
    // waiter whose wake resumed it elsewhere may still be in its look when
    // the test's window, on the test's stack, goes. False after 30 s, a net
    bool let_go_of_look_window() {
        look_window.store(nullptr);
        auto end = std::chrono::steady_clock::now() + 30s;
        while (look_calls.load() != 0) {
            if (std::chrono::steady_clock::now() > end) {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }

    struct HooksOff {
        HooksOff() = default;
        HooksOff(const HooksOff&) = delete;
        HooksOff& operator=(const HooksOff&) = delete;

        ~HooksOff() {
            sgcl::async::detail::poll_push_test_hook.store(nullptr);
            sgcl::async::detail::poll_fire_test_hook.store(nullptr);
            sgcl::async::detail::poll_look_test_hook.store(nullptr);
            (void)let_go_of_look_window();
            close_at_push.store(nullptr);
            close_at_fire.store(nullptr);
            close_at_fire_slot.store(nullptr);
        }
    };
}

// The window of ACloseEndsEveryWaiterOfBothDirections made to happen (its
// second writer still on its way): a waiter whose claim found
// the direction held, closed before its push. The close wakes the one
// ahead (closed) and frees the direction, so the push finds nobody ahead
// and the waiter does not stay on the list; it then looks at the causes,
// as a waiter woken from the list does, and ends closed, not ready (a
// ready made the caller try its call again after the close had returned:
// a read or a write on a closed connection). Each way of waiting in the
// word behind another: a task, a channel (begin_wait); a plain thread waits
// in a kernel queue of its own beside them, its close in each window in
// tests/net/poll_thread.cpp (ACloseEndsAThreadsWaitInEveryWindow,
// AThreadAndATaskOnOneDescriptorAreBothWoken).
TEST(NetPoll_Tests, AWaiterBehindClosedBeforeItsPushEndsClosed) {
    for (int way : {0, 2}) {
        Pair p;
        int fd = p.fd();
        auto ahead = spawn(park_in_task(p.h, Descriptor::Read));
        ASSERT_TRUE(until(fd, Descriptor::Read, PollSlot::Parked));
        HooksOff off;
        close_at_push.store(&p.h->d);
        sgcl::async::detail::poll_push_test_hook.store(&close_before_push);
        WaitResult behind;
        if (way == 0) {
            behind = spawn(wait_in_task(p.h, Descriptor::Read)).wait();
        } else {
            net::detail::Operation op(p.h->d);
            ASSERT_TRUE(op);
            auto w = p.h->d.begin_wait(Descriptor::Read);
            behind = w.done ? w.result : p.h->d.end_wait(w);
        }
        sgcl::async::detail::poll_push_test_hook.store(nullptr);
        EXPECT_EQ(close_at_push.load(), nullptr) << way;   // the hook ran: the close came between the claim and the push
        EXPECT_EQ(behind, WaitResult::closed) << way;
        {
            Watchdog dog(WakeNet, [] { std::abort(); });
            EXPECT_EQ(ahead.wait(), WaitResult::closed) << way;
        }
        EXPECT_TRUE(p.h->d.released()) << way;
        EXPECT_EQ(slot_of(fd).state[Descriptor::Read].load() & PollSlot::Flags, 0u) << way;
    }
}

namespace {
    void close_before_the_step(PollSlot& s, int) {
        if (&s == close_at_fire_slot.load()) {
            if (auto d = close_at_fire.exchange(nullptr)) {
                d->close();
            }
        }
    }
}

// The kernel's event of a registered descriptor, taken from the queue (its
// udata says the slot and the generation) and stepped after the
// descriptor's close: the event handled as the reactor's thread handles
// it (Reactor::dispatch), with the close put between the take and the
// step by the test hook. The close moved the generation, and the step,
// one compare-exchange with the look at it, does nothing: the slot is
// left as the close cleared it, with no Ready that the next descriptor
// with the number would take for its own readiness (before the
// generation was in the word, a look at it came first and the step after:
// a Ready was left on the cleared slot). Both directions.
TEST(NetPoll_Tests, AStaleEventSteppedAsTheCloseRunsLeavesTheSlotCleared) {
    for (int dir : {Descriptor::Read, Descriptor::Write}) {
        Pair p;
        int fd = p.fd();
        if (dir == Descriptor::Read) {
            send1(p.peer);
        }
        {
            Watchdog dog(WakeNet, [&] { p.h->d.close(); });
            ASSERT_EQ(p.h->d.wait(dir), WaitResult::ready) << dir;   // registered: the first wait in the direction
        }
        if (dir == Descriptor::Read) {
            ASSERT_EQ(recv1(fd), 1);
        }
        PollSlot& s = slot_of(fd);
        auto& reactor = sgcl::async::detail::reactor_instance();
        uint64_t u = sgcl::async::detail::Reactor::udata(fd, s);   // what the kernel gives back with the event
        uint32_t before = s.generation();
        HooksOff off;
        close_at_fire_slot.store(&s);
        close_at_fire.store(&p.h->d);
        sgcl::async::detail::poll_fire_test_hook.store(&close_before_the_step);
        {
            sgcl::async::detail::WakeBatch batch;
            reactor.dispatch(u, dir, batch);
        }
        sgcl::async::detail::poll_fire_test_hook.store(nullptr);
        close_at_fire_slot.store(nullptr);
        EXPECT_EQ(close_at_fire.load(), nullptr) << dir;    // the hook ran: the close came between the take and the step
        EXPECT_TRUE(p.h->d.released()) << dir;
        EXPECT_EQ(s.generation(), (before + 1) & PollSlot::GenMask) << dir;
        EXPECT_EQ(s.state[Descriptor::Read].load() & PollSlot::Flags, 0u) << dir;
        EXPECT_EQ(s.state[Descriptor::Write].load() & PollSlot::Flags, 0u) << dir;
    }
}

namespace {
    // The window of a waiter between its publication and its look at the
    // causes, made to happen (a worker preempted there under load, for
    // longer than a wake and the next park take: DESIGN 776). The hook
    // runs on the waiter's thread right after its publication: it has the
    // edge come, waits until the wake has taken the park, runs the test's
    // step between (the generation moved, a second waiter started), waits
    // until the direction is parked again, and lets the waiter look. The
    // second call, after the look, says whether the waiter took a park
    // back: it must not, since its own was taken by the wake and the park
    // there now is another's.
    struct LookWindow {
        int peer = -1;
        std::atomic<bool> armed = {false};          // the first publication seen opens the window, once
        std::atomic<bool> opened = {false};
        std::atomic<bool> looked = {false};         // the look after the window is done
        std::atomic<bool> taken = {false};          // what that look took back (the defect: another's park)
        std::atomic<bool> parked_again = {false};   // the window saw the next park before it closed
        std::function<void()> between;              // the test's step between the wake and the next park
        std::thread::id thread;                     // the waiter's thread, whose look is the one reported
    };

    // Spins until the direction's count of wakes (PollSlot::EdgeMask) has
    // moved from `count`; false after 30 s. The count, not the Parked bit:
    // a wake clears Parked for microseconds only, until the task woken
    // re-parks on another worker, and a spin that yields under load misses
    // that (seen: the word Parked|Claim with the count stepped once, the
    // task resumed once, after 30 s of waiting for Parked to clear); the
    // count only grows
    bool until_count_moved(PollSlot& s, int dir, uint64_t count) {
        auto end = std::chrono::steady_clock::now() + 30s;
        while ((s.state[dir].load() & PollSlot::EdgeMask) == count) {
            if (std::chrono::steady_clock::now() > end) {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }

    bool until(PollSlot& s, int dir, uint64_t bits) {
        auto end = std::chrono::steady_clock::now() + 30s;
        while ((s.state[dir].load() & bits) != bits) {
            if (std::chrono::steady_clock::now() > end) {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }

    // Counts a look_hook call in progress, for let_go_of_look_window
    struct LookCall {
        LookCall() {
            look_calls.fetch_add(1);
        }

        LookCall(const LookCall&) = delete;
        LookCall& operator=(const LookCall&) = delete;

        ~LookCall() {
            look_calls.fetch_sub(1);
        }
    };

    void look_hook(PollSlot& s, int dir, bool after, bool taken) {
        LookCall in_progress;   // before the window's load: let_go_of_look_window waits for it
        auto* w = look_window.load();
        if (!w) {
            return;
        }
        if (!after) {
            if (!w->armed.exchange(false)) {
                return;   // another waiter's publication (the next park): not the window's
            }
            w->thread = std::this_thread::get_id();
            const uint64_t count = s.state[dir].load() & PollSlot::EdgeMask;
            send1(w->peer);                                           // the edge: the wake takes this park (and steps the count) and resumes the waiter elsewhere
            bool woken = until_count_moved(s, dir, count);
            if (w->between) {
                w->between();
            }
            w->parked_again = woken && until(s, dir, PollSlot::Parked);   // the next park (the task's next wait on another worker, or the second thread's)
            w->opened = true;
            return;
        }
        if (w->opened.load() && !w->looked.load() && std::this_thread::get_id() == w->thread) {
            w->taken = taken;
            w->looked = true;
        }
    }

    // A task that waits for two bytes, one wait each, and moves the
    // descriptor's deadline between them, as a module's set_read_deadline
    // does before each reply (the generation moved: the look after a
    // publication then finds a cause); counts its resumes
    task<int> two_bytes(tracked_ptr<Holder> h, std::atomic<int>* resumes) {
        net::detail::Operation op(h->d);
        if (!op) {
            co_return -1;
        }
        int bytes = 0;
        for (;;) {
            auto r = co_await h->d.async_wait(Descriptor::Read);
            if (r != WaitResult::ready) {
                co_return -2;
            }
            resumes->fetch_add(1);
            if (recv1(h->d.fd()) == 1) {
                ++bytes;
            }
            if (bytes == 2) {
                co_return bytes;
            }
            h->d.set_deadline(Descriptor::Read, sgcl::clock::now() + 1h);
        }
    }
}

// A waiter's look after its publication takes back its own park and no
// other (PollSlot::take_back, the token). The window made to happen: a
// task parks for its first byte; before its look, the byte comes and the
// wake resumes the task on another worker, where it reads the byte, moves
// the deadline (the generation: a cause for the look) and parks for the
// second; then the first worker looks. The look must find its park gone
// and leave the second one alone: the second byte then wakes the task,
// which has been resumed once per byte. Before the token the look took
// the second park (the task would never have been woken from it) and went
// on with the coroutine from the first wait, on top of the worker that had
// run it on: here a third resume without a byte; in the pop3 client, whose
// parent had destroyed the frame meanwhile, a resume of a destroyed frame
// (SIGSEGV under load: fix-pop3-reader).
TEST(NetPoll_Tests, ALookAfterAWakeTakesBackNoLaterPark) {
    Pair p;
    int fd = p.fd();
    LookWindow window;
    HooksOff off;   // after the window: its end (the hooks off, the window let go of) comes before the window's
    window.peer = p.peer;
    window.armed = true;
    look_window.store(&window);
    sgcl::async::detail::poll_look_test_hook.store(&look_hook);
    std::atomic<int> resumes = {0};
    auto t = spawn(two_bytes(p.h, &resumes));
    Watchdog dog(WakeNet, [&] { p.h->d.close(); });
    auto end = std::chrono::steady_clock::now() + WakeNet;
    while (!window.looked.load() && std::chrono::steady_clock::now() < end) {
        std::this_thread::yield();
    }
    sgcl::async::detail::poll_look_test_hook.store(nullptr);
    EXPECT_TRUE(let_go_of_look_window());   // no look of a waiter still running on the window when the test's frame goes
    EXPECT_TRUE(window.looked.load());
    EXPECT_TRUE(window.parked_again.load());   // the window did what it says: the wake took the first park, the task parked again
    EXPECT_FALSE(window.taken.load());         // the look found its own park gone and took nothing back
    EXPECT_TRUE(until(fd, Descriptor::Read, PollSlot::Parked));   // the task waits for its second byte
    send1(p.peer);
    EXPECT_EQ(t.wait(), 2);                    // the watchdog's close, were a wake lost, ends it with -2
    EXPECT_FALSE(dog.fired);
    EXPECT_EQ(resumes.load(), 2);              // one resume per byte: none from a look that took another's park
}

// The same window with the later park another waiter's: task A parks, the
// byte comes and wakes it (resumed on another worker, where it ends), the
// test moves the deadline and starts task B, which parks; then A's first
// worker looks. A takes nothing back and answers ready; B is woken by the
// second byte. Before the token A took B's park and B slept for good
// (here until the watchdog's close). A plain thread's wait made the same
// window in the word before it waited in a kernel queue of its own; its
// wake and a cause before its leave in tests/net/poll_thread.cpp
// (ATriggerAfterAWakeIsReadBeforeTheWaitEnds).
TEST(NetPoll_Tests, ALookAfterAWakeTakesBackNoLaterParkOfAnother) {
    Pair p;
    int fd = p.fd();
    LookWindow window;
    HooksOff off;   // after the window: its end (the hooks off, the window let go of) comes before the window's
    window.peer = p.peer;
    window.armed = true;
    struct Later {
        task<WaitResult> b;   // set on A's worker, in a managed object (RULES 3.1)
    };
    tracked_ptr<Later> later = make_tracked<Later>();
    window.between = [&] {
        p.h->d.set_deadline(Descriptor::Read, sgcl::clock::now() + 1h);   // the generation moved: a cause for A's look
        later->b = spawn(wait_in_task(p.h, Descriptor::Read));
    };
    look_window.store(&window);
    sgcl::async::detail::poll_look_test_hook.store(&look_hook);
    Watchdog dog(WakeNet, [&] { p.h->d.close(); });
    auto a = spawn(wait_in_task(p.h, Descriptor::Read));
    const WaitResult ra = a.wait();
    auto end = std::chrono::steady_clock::now() + WakeNet;
    while (!window.looked.load() && std::chrono::steady_clock::now() < end) {
        std::this_thread::yield();   // A's first worker still in its look after A ended elsewhere
    }
    sgcl::async::detail::poll_look_test_hook.store(nullptr);
    EXPECT_TRUE(let_go_of_look_window());   // no look of a waiter still running on the window when the test's frame goes
    EXPECT_EQ(ra, WaitResult::ready);
    EXPECT_TRUE(window.looked.load());
    EXPECT_TRUE(window.parked_again.load());
    EXPECT_FALSE(window.taken.load());         // B's park left to B
    EXPECT_EQ(recv1(fd), 1);                   // A's byte, still there (a wait reads nothing)
    send1(p.peer);                             // B's byte
    ASSERT_TRUE(window.opened.load());         // B started
    EXPECT_EQ(later->b.wait(), WaitResult::ready);   // B ends: woken by its byte, or, were its wake lost, by the watchdog's close
    EXPECT_FALSE(dog.fired);
    EXPECT_EQ(recv1(fd), 1);
}

// An edge that finds waiters behind and nobody ahead (Overflow alone: here
// the bit a push left that found the direction free, with nobody on the
// list), with a waiter between its try and its claim: the edge wakes the
// ones listed and is kept (Ready) for the one on its way, whose try came
// before it. Without it that waiter parked on a byte that had come and
// slept for good (EveryWaiterInOneDirectionGetsItsTurn's readers, bytes
// sent back to back, hung under load). The waiter on its way a task's wait
// (a plain thread's is woken by its own queue's registration: an edge with
// threads waiting reaches the thread on its way through the head's
// handover, tests/net/poll_thread.cpp,
// AHeadThatLeavesHandsOnAndARefusedHandoverNudges).
TEST(NetPoll_Tests, AnEdgeWithOnlyWaitersBehindIsKeptForTheWaiterOnItsWay) {
    Pair p;
    int fd = p.fd();
    send1(p.peer);
    ASSERT_EQ(spawn(wait_in_task(p.h, Descriptor::Read)).wait(), WaitResult::ready);   // registered
    ASSERT_EQ(recv1(fd), 1);
    PollSlot& s = slot_of(fd);
    tracked_ptr<sgcl::async::detail::PollWaiter> behind = make_tracked<sgcl::async::detail::PollWaiter>();
    ASSERT_FALSE(s.push(Descriptor::Read, behind));                // the direction free: not listed, the bit left
    ASSERT_EQ(s.state[Descriptor::Read].load() & PollSlot::Flags, PollSlot::Overflow);
    ASSERT_EQ(recv1(fd), -1);                                      // the try of the waiter on its way: EAGAIN
    send1(p.peer);                                                 // the edge, before its claim
    auto end = std::chrono::steady_clock::now() + WakeNet;         // a net: the reactor's step of the event
    while ((s.state[Descriptor::Read].load() & PollSlot::Overflow) && std::chrono::steady_clock::now() < end) {
        std::this_thread::yield();
    }
    ASSERT_EQ(s.state[Descriptor::Read].load() & PollSlot::Flags, PollSlot::Ready);   // kept
    {
        Watchdog dog(WakeNet, [&] { p.h->d.close(); });
        EXPECT_EQ(spawn(wait_in_task(p.h, Descriptor::Read)).wait(), WaitResult::ready);   // taken by the claim: the call tried again
        EXPECT_FALSE(dog.fired);
    }
    EXPECT_EQ(recv1(fd), 1);
}

// Two readers of one descriptor: one tries (EAGAIN), two bytes come in
// one edge, and the other reader takes the edge (the Ready, its wake) and
// one byte before the first has claimed the direction. The first must not
// sleep on the byte left: the count of events it read before its try
// (prepare) has moved, and its wait answers ready, so its call is tried
// again and reads the byte. Before the count it parked and slept for good
// (EveryWaiterInOneDirectionGetsItsTurn's readers hung under load). Each
// way of waiting in the word: a task, a channel (begin_wait); a plain
// thread's wait registers the number in its own queue, which reports the
// byte left (tests/net/poll_thread.cpp,
// AnEdgeBetweenTheTryAndTheWaitIsReportedByTheRegistration).
TEST(NetPoll_Tests, AnEdgeAnotherWaiterTookAfterATryStillEndsTheWait) {
    for (int way : {1, 2}) {
        Pair p;
        int fd = p.fd();
        send1(p.peer);
        ASSERT_EQ(spawn(wait_in_task(p.h, Descriptor::Read)).wait(), WaitResult::ready) << way;   // registered
        ASSERT_EQ(recv1(fd), 1);
        PollSlot& s = slot_of(fd);
        auto the_edge_taken_by_another = [&] {
            char two[2] = {'a', 'b'};
            ASSERT_EQ(::send(p.peer, two, 2, 0), 2);              // one arrival: one edge
            ASSERT_TRUE(until(fd, Descriptor::Read, PollSlot::Ready));
            std::thread([&] {                                      // the other reader: takes the Ready and a byte
                EXPECT_EQ(s.claim(Descriptor::Read), PollSlot::Claimed::ready);
                EXPECT_EQ(recv1(fd), 1);
            }).join();
            ASSERT_EQ(s.state[Descriptor::Read].load() & PollSlot::Flags, 0u);   // nothing left on the word for the first
        };
        Watchdog dog(WakeNet, [&] { p.h->d.close(); });
        WaitResult r;
        if (way == 2) {
            std::atomic<int> step = {0};
            auto reader = spawn([](tracked_ptr<Holder> h, std::atomic<int>* step) -> task<WaitResult> {
                net::detail::Operation op(h->d);
                h->d.prepare(Descriptor::Read);                    // the try, on the worker
                char c;
                if (::recv(h->d.fd(), &c, 1, 0) != -1) {
                    co_return WaitResult::failed;
                }
                step->store(1);
                while (step->load() != 2) {                        // the worker held between the try and the wait
                    std::this_thread::yield();
                }
                co_return co_await h->d.async_wait(Descriptor::Read);
            }(p.h, &step));
            while (step.load() != 1 && !dog.fired) {
                std::this_thread::yield();
            }
            the_edge_taken_by_another();
            step.store(2);
            r = reader.wait();
        } else {
            net::detail::Operation op(p.h->d);
            p.h->d.prepare(Descriptor::Read);                      // the try, here
            ASSERT_EQ(recv1(fd), -1);
            the_edge_taken_by_another();
            auto w = p.h->d.begin_wait(Descriptor::Read);
            EXPECT_TRUE(w.done) << way;                            // answered at once, not parked
            if (w.done) {
                r = w.result;
            } else {
                (void)p.h->d.end_wait(w);                          // taken back: the wait would have slept
                r = WaitResult::failed;
            }
        }
        EXPECT_EQ(r, WaitResult::ready) << way;
        EXPECT_FALSE(dog.fired) << way;
        EXPECT_EQ(recv1(fd), 1) << way;                            // the byte left: the call tried again reads it
    }
}

// A read and a write waiting on one descriptor at once: the peer's byte
// wakes the read and leaves the write waiting; the peer draining the
// buffer wakes the write
TEST(NetPoll_Tests, AReadAndAWriteWaitOnOneDescriptor) {
    for (int round = 0; round < 50; ++round) {
        Pair p;
        int fd = p.fd();
        fill(fd);
        Watchdog dog(WakeNet, [&] { p.h->d.close(); });
        auto reader = spawn(park_in_task(p.h, Descriptor::Read));
        auto writer = spawn(park_in_task(p.h, Descriptor::Write));
        ASSERT_TRUE(until(fd, Descriptor::Read, PollSlot::Parked));
        ASSERT_TRUE(until(fd, Descriptor::Write, PollSlot::Parked));
        send1(p.peer);
        EXPECT_EQ(reader.wait(), WaitResult::ready);
        std::this_thread::sleep_for(2ms);
        EXPECT_FALSE(writer.done());
        drain(p.peer);
        EXPECT_EQ(writer.wait(), WaitResult::ready);
        EXPECT_FALSE(dog.fired);
    }
}

// Several tasks waiting in one direction: eight accepting on one listener
// (the second and later on the slot's overflow list), eight connections
// dialled; every accept completes. And eight tasks reading one byte each
// from one descriptor, the bytes sent one at a time, each read tried as
// the library's calls try theirs (prepare before the try: an edge that
// comes after a reader's try and is taken by another reader still keeps
// that reader from sleeping on what it brought). The accepted ends are
// closed first with a zero linger (a reset, no TIME_WAIT on either side),
// then the dialled ones: no round leaves a port held, so the rounds (and
// copies of the program run at once) never use up the loopback's
// ephemeral ports.
TEST(NetPoll_Tests, EveryWaiterInOneDirectionGetsItsTurn) {
    for (int round = 0; round < 20; ++round) {
        auto l = tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(l);
        net::listener listener = *l;
        std::vector<task<expected<net::connection, io::error>>> accepting;
        for (int i = 0; i < 8; ++i) {
            accepting.push_back(spawn([](net::listener l) -> task<expected<net::connection, io::error>> {
                co_return co_await l.async_accept();
            }(listener)));
        }
        std::this_thread::sleep_for(round % 2 ? 2ms : 0ms);
        Watchdog dog(WakeNet, [&] { listener.close(); });
        sgcl::vector<net::connection> clients;
        for (int i = 0; i < 8; ++i) {
            auto c = tcp::connect(listener.local_endpoint());
            ASSERT_TRUE(c);
            clients.push_back(*c);
        }
        for (auto& t : accepting) {
            auto c = t.wait();
            EXPECT_TRUE(c);
            if (c) {
                struct linger reset = {1, 0};
                EXPECT_EQ(::setsockopt(c->fd(), SOL_SOCKET, SO_LINGER, &reset, sizeof reset), 0);
                c->close();
            }
        }
        EXPECT_FALSE(dog.fired);
        for (auto& c : clients) {
            c.close();
        }
        listener.close();
    }
    for (int round = 0; round < 20; ++round) {
        Pair p;
        int fd = p.fd();
        auto read_one = [](tracked_ptr<Holder> h) -> task<bool> {
            net::detail::Operation op(h->d);
            for (;;) {
                char c;
                h->d.prepare(Descriptor::Read);
                if (::recv(h->d.fd(), &c, 1, 0) == 1) {
                    co_return true;
                }
                if (errno != EAGAIN) {
                    co_return false;
                }
                if (co_await h->d.async_wait(Descriptor::Read) != WaitResult::ready) {
                    co_return false;
                }
            }
        };
        std::vector<task<bool>> readers;
        for (int i = 0; i < 8; ++i) {
            readers.push_back(spawn(read_one(p.h)));
        }
        Watchdog dog(WakeNet, [&] { p.h->d.close(); });
        for (int i = 0; i < 8; ++i) {
            send1(p.peer);
            if (round % 2) {
                std::this_thread::sleep_for(100us);
            }
        }
        for (auto& t : readers) {
            EXPECT_TRUE(t.wait());
        }
        EXPECT_FALSE(dog.fired);
        EXPECT_EQ(recv1(fd), -1);   // every byte read by one of them
    }
}

// The reactor stopped under a parked wait: the wait ends, cancelled; the
// next wait starts the reactor again, registers the descriptor again in
// the new queue, and is woken by the data
TEST(NetPoll_Tests, AStopOfTheReactorEndsAParkedWaitAndTheNextRegistersAgain) {
    for (int round = 0; round < 20; ++round) {
        Pair p;
        int fd = p.fd();
        auto w = spawn(park_in_task(p.h, Descriptor::Read));
        ASSERT_TRUE(until(fd, Descriptor::Read, PollSlot::Parked));
        sgcl::async::detail::reactor_instance().stop();
        {
            Watchdog dog(WakeNet, [&] { p.h->d.close(); });
            EXPECT_EQ(w.wait(), WaitResult::cancelled);
        }
        auto again = spawn(park_in_task(p.h, Descriptor::Read));
        ASSERT_TRUE(until(fd, Descriptor::Read, PollSlot::Parked));
        send1(p.peer);
        Watchdog dog(WakeNet, [&] { p.h->d.close(); });
        EXPECT_EQ(again.wait(), WaitResult::ready);
    }
}

// A descriptor the reactor cannot watch: a wait on it fails with the
// reason, never answers ready, which would have the operation try its
// call again forever (EAGAIN, a wait answered at once, EAGAIN...). A
// registration the kernel refuses (here a number closed under the
// descriptor: EBADF), in both forms of the wait. The number is a high
// one, free and left free: the kernel gives the lowest free number to
// what opens next, and a socket's number closed here was taken by the
// reactor's own queue, started by this very wait when no test before it
// in the process had started it (the test alone, or first after a stop
// of the reactor in a shuffled order), and the registration of the
// queue in itself is refused with EINVAL, the kernel's reason for that
// number. And a number past the
// reactor's table, which no test can open (four million), made so by the
// test hook that lowers the table's limit: a read of a connection, in
// both forms, and of a pipe io::pipe made, fail with io::errc::unsupported. A watchdog
// closes them after two seconds: a loop would end as closed instead.
TEST(NetPoll_Tests, AWaitTheReactorCannotMakeFailsRatherThanLoops) {
    {
        int p[2];
        ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
        struct rlimit open_files;
        ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &open_files), 0);
        const int high = int(std::min<rlim_t>(open_files.rlim_cur, 4096) - 1);   // below the limit dup2 takes, far above what the program has open
        ASSERT_GT(high, p[1]);
        ASSERT_EQ(::fcntl(high, F_GETFD), -1) << "number " << high << " is open";
        ASSERT_EQ(::dup2(p[1], high), high);
        ::close(p[1]);
        struct Unowned {
            explicit Unowned(int fd)
            : d(fd, false) {
            }

            Descriptor d;
        };
        tracked_ptr<Unowned> u = make_tracked<Unowned>(high);
        ::close(high);                                             // closed under the descriptor: the kernel refuses to register it
        EXPECT_EQ(u->d.wait(Descriptor::Read), WaitResult::failed);
        EXPECT_EQ(u->d.wait_failure(), std::error_code(EBADF, std::system_category()));
        auto t = spawn([](tracked_ptr<Unowned> u) -> task<WaitResult> {
            co_return co_await u->d.async_wait(Descriptor::Write);
        }(u));
        EXPECT_EQ(t.wait(), WaitResult::failed);
        EXPECT_EQ(u->d.wait_failure(), std::error_code(EBADF, std::system_category()));
        ::close(p[0]);
    }
    struct Limit {   // the table's limit lowered to the number, and given back
        explicit Limit(int fd) {
            sgcl::async::detail::poll_number_limit.store(unsigned(fd));
        }

        ~Limit() {
            sgcl::async::detail::poll_number_limit.store(sgcl::async::detail::PollChunkSize * sgcl::async::detail::PollChunkCount);
        }
    };
    {
        int p[2];
        ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
        net::detail::prepare_socket(p[0]);
        net::detail::prepare_socket(p[1]);
        net::connection c = net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<net::detail::SocketConn>(p[1], false, net::endpoint(), net::endpoint(), sgcl::string("pair"))));
        Limit limit(p[1]);
        Watchdog dog(WakeNet, [&] { c.close(); });
        sgcl::vector<byte> b(1);   // an async read keeps its buffer: a managed one
        auto blocking = c.read(b);                                 // nothing to read: the call answers EAGAIN, the wait fails
        ASSERT_FALSE(blocking);
        EXPECT_EQ(blocking.error().code(), io::errc::unsupported);
        EXPECT_NE(std::string(blocking.error().message().c_str()).find("past the reactor's table"), std::string::npos);
        auto awaited = spawn(c.async_read(b.as_slice())).wait();
        ASSERT_FALSE(awaited);
        EXPECT_EQ(awaited.error().code(), io::errc::unsupported);
        EXPECT_FALSE(dog.fired);
        c.close();
        ::close(p[0]);
    }
    {
        // io::pipe's ends: the reactor's on every system, also on macOS,
        // where a pipe(2) made non-blocking elsewhere and given to from_fd
        // is served by the pool (DESIGN 922) and so never reaches the
        // reactor's table
        auto ends = io::pipe();
        ASSERT_TRUE(ends);
        io::file f = ends->read;
        ASSERT_TRUE(f.is_nonblocking());
        Limit limit(f.fd());
        Watchdog dog(WakeNet, [&] { (void)f.close(); });
        sgcl::vector<byte> b(1);   // an async read keeps its buffer: a managed one
        auto r = spawn(f.async_read(b.as_slice())).wait();
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), io::errc::unsupported);
        EXPECT_FALSE(dog.fired);
        (void)f.close();
        (void)ends->write.close();
    }
}

namespace {
    // Both ends of a socket pair as connections (the second's number in
    // *fd, when asked)
    std::pair<net::connection, net::connection> conn_pair(int* fd = nullptr) {
        int p[2];
        [[maybe_unused]] int r = ::socketpair(AF_UNIX, SOCK_STREAM, 0, p);
        assert(r == 0);
        auto wrap = [](int fd) {
            net::detail::prepare_socket(fd);
            return net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<net::detail::SocketConn>(fd, false, net::endpoint(), net::endpoint(), sgcl::string("pair"))));
        };
        if (fd) {
            *fd = p[1];
        }
        return {wrap(p[0]), wrap(p[1])};
    }
}

// A descriptor keeps one timer per direction (descriptor.h: _arm): a
// deadline moved later is served by the armed timer, which arms the rest
// when it fires early; one moved earlier gets a timer of its own at the
// next wait. A deadline moved earlier while a read waits: the read times
// out at the new one. Moved later while it waits: the read outlives the
// old one, the early fire of the armed timer arming the rest, and takes the
// data that comes after.
//
// The move later counts only when it came before the old point: a machine
// slow enough to reach the point first saw the read time out there,
// rightly, and that round proves nothing; rounds go on until ten counted
// (a thousand at most, each with 15 ms of room).
TEST(NetPoll_Tests, ADeadlineMovedWhileAReadWaits) {
    int counted = 0;
    for (int round = 0; round < 1000 && counted < 10; ++round) {
        auto [a, b] = conn_pair();
        b.set_read_deadline(sgcl::clock::now() + 1h);
        auto t0 = std::chrono::steady_clock::now();
        auto reading = spawn([](net::connection c) -> task<expected<size_t, io::error>> {
            sgcl::vector<byte> x(1);   // an async read keeps its buffer: a managed one
            co_return co_await c.async_read(x.as_slice());
        }(b));
        std::this_thread::sleep_for(5ms);
        b.set_read_deadline(sgcl::clock::now() + 20ms);           // earlier than the armed timer
        auto r = reading.wait();
        auto took = std::chrono::steady_clock::now() - t0;
        ASSERT_FALSE(r);
        EXPECT_TRUE(r.error().is_timeout());
        EXPECT_GE(took, 20ms);
        EXPECT_LT(took, 60s);   // the armed timer is an hour: a net (RULES, tests under load), not a measure

        const auto old_point = sgcl::clock::now() + 20ms;
        b.set_read_deadline(old_point);
        auto later = spawn([](net::connection c) -> task<expected<size_t, io::error>> {
            sgcl::vector<byte> x(1);   // an async read keeps its buffer: a managed one
            co_return co_await c.async_read(x.as_slice());
        }(b));
        std::this_thread::sleep_for(5ms);
        b.set_read_deadline(sgcl::clock::now() + 1h);             // later than the armed timer: it fires at 20 ms and arms the rest
        const bool in_time = sgcl::clock::now() < old_point;      // the move done before the old point
        std::this_thread::sleep_for(50ms);
        byte one[1] = {byte('x')};
        if (!in_time) {                                           // not counted: either end is right
            ASSERT_TRUE(a.write(span<const byte>(one, 1)));
            auto either = later.wait();
            EXPECT_TRUE(either || either.error().is_timeout());
            a.close();
            b.close();
            continue;
        }
        ++counted;
        EXPECT_FALSE(later.done());
        ASSERT_TRUE(a.write(span<const byte>(one, 1)));
        auto got = later.wait();
        ASSERT_TRUE(got);
        EXPECT_EQ(*got, 1u);
        a.close();
        b.close();
    }
    EXPECT_GT(counted, 0) << "every move later came after the old point (a machine stalled 15 ms in each of a thousand rounds)";
}

// The deadline and the data racing: a deadline a few hundred microseconds
// away and a byte sent about then, a thousand times, each read ending in
// the byte or in a timeout, never anything else and never a hang; and after
// each, a read under a deadline moved an hour away, the byte sent a moment
// later: whatever the timer of the race did as it fired, it must not end
// that read (a stale fire takes the deadline it finds, not the one it was
// armed for). One timer serves the thousand rounds' deadlines moved later,
// not a timer per wait: the heaps grow by a handful, not a thousand.
// The deadline leads the byte by up to 200 us of the plain build's steps,
// which the sender's thread must start and write in for a byte to win: a
// sanitizer stretches that start (TSan on a loaded machine lost every one
// of the thousand rounds), so its steps are scaled, the race kept on both
// sides (pitfall 3)
TEST(NetPoll_Tests, ATimerFiringAsAWaitEndsLeavesTheNextWaitAlone) {
#if defined(SGCL_TSAN)
    constexpr int Step = 50 * 20;
#elif defined(SGCL_ASAN)
    constexpr int Step = 50 * 4;
#else
    constexpr int Step = 50;
#endif
    // Which side wins a round is the machine's to decide (pitfall 20): a
    // round of gap 0 always times out, and when no byte won in a thousand
    // rounds (a loaded machine, whose new thread starts late) the steps
    // double for the next thousand, up to five thousand rounds, so that
    // the race is run on both sides on any machine rather than asserted to be
    auto [a, b] = conn_pair();
    size_t before = sgcl::async::detail::timers_instance().size();
    int timeouts = 0, rounds = 0, step = Step;
    byte one[1] = {byte('x')};
    for (int round = 0; round < 1000 || (timeouts == rounds && round < 5000); ++round) {
        if (round > 0 && round % 1000 == 0) {
            step *= 2;
        }
        ++rounds;
        auto gap = std::chrono::microseconds(step * (round % 8));
        b.set_read_deadline(sgcl::clock::now() + gap);
        std::thread sender([&] {
            std::this_thread::sleep_for(std::chrono::microseconds(step * ((round * 3) % 8)));
            (void)a.write(span<const byte>(one, 1));
        });
        byte x[1];
        auto r = b.read(x);
        if (!r) {
            ASSERT_TRUE(r.error().is_timeout()) << r.error().message().c_str();
            ++timeouts;
        }
        sender.join();
        b.set_read_deadline(sgcl::clock::now() + 1h);
        if (!r) {
            auto again = b.read(x);                               // the byte of the round, there or on its way
            ASSERT_TRUE(again);
        }
        std::thread late([&] {
            std::this_thread::sleep_for(200us);
            (void)a.write(span<const byte>(one, 1));
        });
        auto next = b.read(x);
        late.join();
        ASSERT_TRUE(next) << next.error().message().c_str();
    }
    EXPECT_GT(timeouts, 0);                                        // the race was run, on both sides of it
    EXPECT_LT(timeouts, rounds) << "no byte won a round in " << rounds << " rounds of steps up to " << step << " us";
    EXPECT_LT(sgcl::async::detail::timers_instance().size(), before + 64);   // a timer per wait would have added a thousand, less the sweeps
    a.close();
    b.close();
}

// DESIGN 1085 (C, the follow-up of 1046): a deadline moved earlier than the
// armed timer moves that timer in its heap at the next wait
// (Timers::move_earlier), where it made a new Timer and cancelled the old.
// N blocking reads, each under a deadline earlier than the last, the byte of
// each written once the read waits (its wait registered): the first arms one
// timer, the other N - 1 move it, none adds another. On abe5693bd N timers
// were added and none moved. Counted by the timers' own counts
// (Timers::counts, DESIGN 1046), never by time; the manual clock keeps every
// point ahead, so no timer fires meanwhile. The counts are the process's: a
// timer of another object (a delay queue an earlier test left alive) may move
// or add one meanwhile, so the moves are bounded from below (N - 1 of this
// test's, more of another's) and the adds from above with 62 to spare (one of
// this test's); the reader is joined on every path, an assertion's early
// return included (its read ended by the peer's close) (DESIGN 1091)
TEST(NetPoll_Tests, ADeadlineMovedEarlierMovesItsTimer) {
    sgcl::async::manual_clock clock;
    clock.install();
    constexpr int N = 64;
    int fd = -1;
    auto pair = conn_pair(&fd);
    net::connection a = pair.first;
    net::connection b = pair.second;
    auto& timers = sgcl::async::detail::timers_instance();
    const auto before = timers.counts();
    const auto t0 = sgcl::clock::now();
    std::atomic<int> done = {0};
    std::atomic<int> failed = {0};
    std::thread reader([&] {
        for (int i = 0; i < N; ++i) {
            b.set_read_deadline(t0 + 1h - std::chrono::seconds(i));   // earlier than the one before
            byte x[1];
            if (!b.read(x)) {
                ++failed;
            }
            ++done;
        }
    });
    struct Joined {
        std::thread& reader;
        net::connection& peer;
        ~Joined() {
            if (reader.joinable()) {   // an assertion returned early: the peer's close ends the reads (end of stream)
                (void)peer.close();
                reader.join();
            }
        }
    } joined{reader, a};
    for (int i = 0; i < N; ++i) {
        ASSERT_TRUE(waiting(fd, Descriptor::Read));   // waiting: its deadline's timer armed or moved
        byte one[1] = {byte('x')};
        ASSERT_TRUE(a.write(span<const byte>(one, 1)));
        const auto end = std::chrono::steady_clock::now() + 30s;      // a net (RULES, tests under load), not a measure
        while (done.load() <= i && std::chrono::steady_clock::now() < end) {
            std::this_thread::yield();
        }
        ASSERT_GT(done.load(), i);
    }
    reader.join();
    const auto after = timers.counts();
    const uint64_t added = after.added - before.added, moved = after.moved - before.moved;
    std::printf("%d reads under deadlines moved earlier: %llu timers added, %llu moved\n", N, (unsigned long long)added, (unsigned long long)moved);
    EXPECT_EQ(failed.load(), 0);
    EXPECT_GE(moved, uint64_t(N - 1));   // this test's N - 1; another object's moves only add to them
    EXPECT_LT(added, uint64_t(N));       // this test's first arm (another's adds within the slack); on abe5693bd one per read
    a.close();
    b.close();
}

// A deadline moved later at every wait, as a kept connection's idle
// deadline is: the armed timer serves them all, and a wait under it
// allocates no more than a wait under none (a timer per wait was a managed
// Timer and a root per wait). Blocking reads on this thread, the byte of
// each sent by a helper thread 200 us after the read began waiting.
TEST(NetPoll_Tests, ADeadlineMovedLaterReusesItsTimer) {
    auto [a, b] = conn_pair();
    std::atomic<int> go = {0};
    std::atomic<bool> stop = {false};
    std::thread sender([&] {
        int sent = 0;
        while (!stop.load()) {
            if (go.load() > sent) {
                std::this_thread::sleep_for(200us);
                byte one[1] = {byte('x')};
                (void)a.write(span<const byte>(one, 1));
                ++sent;
            } else {
                std::this_thread::yield();
            }
        }
    });
    auto round = [&](bool deadline) {
        if (deadline) {
            b.set_read_deadline(sgcl::clock::now() + 1h);
        }
        go.fetch_add(1);
        byte x[1];
        auto r = b.read(x);
        ASSERT_TRUE(r);
    };
    size_t with = managed_bytes_of(3000, [&] { round(true); });
    b.set_read_deadline(time_point());                            // no deadline for the reads that compare
    size_t without = managed_bytes_of(3000, [&] { round(false); });
    EXPECT_LE(with, without + 65536) << "with " << with << " without " << without;   // a page: the granularity of the count
    stop = true;
    sender.join();
    a.close();
    b.close();
}

// A connection abandoned without a close, its idle deadline's timer armed
// (a read under a deadline of two minutes, ended by its data): the timer
// holds the descriptor weakly, so the connection is collected at the next
// cycle and its number closed by the descriptor's destructor, as with no
// timer at all; the timer's point passing (the manual clock moved past it)
// then runs out into nothing
TEST(NetPoll_Tests, AnAbandonedConnectionIsCollectedWithItsTimerArmed) {
    sgcl::async::manual_clock clock;
    clock.install();
    int fd = -1;
    weak_ptr<net::detail::SocketConn> gone;                         // the abandoned end, watched without keeping it
    off_frame([&] {
        int p[2];
        ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
        net::detail::prepare_socket(p[0]);
        net::detail::prepare_socket(p[1]);
        fd = p[1];
        tracked_ptr<net::detail::SocketConn> end = make_tracked<net::detail::SocketConn>(p[1], false, net::endpoint(), net::endpoint(), sgcl::string("pair"));
        gone = end;
        net::connection b = net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(end));
        net::connection a = net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<net::detail::SocketConn>(p[0], false, net::endpoint(), net::endpoint(), sgcl::string("pair"))));
        end = nullptr;
        b.set_read_deadline(sgcl::clock::now() + 120s);
        bool got = false;
        std::thread reader([&] {                                    // a thread's read: no task frame for the scheduler's queues to keep
            byte x[1];
            got = (bool)b.read(x);
        });
        ASSERT_TRUE(waiting(fd, Descriptor::Read));                 // waiting: the timer armed
        byte one[1] = {byte('x')};
        ASSERT_TRUE(a.write(span<const byte>(one, 1)));
        reader.join();
        ASSERT_TRUE(got);
        a.close();                                                  // the peer closed; b abandoned, its timer armed
    });
    for (int i = 0; i < 3 && !gone.expired(); ++i) {
        collector::clear_stack();
        collector::force_collect(true);
        sgcl::async::scheduler::stop();                             // the workers' dead stacks too
    }
    EXPECT_TRUE(gone.expired());                                    // collected at the cycle, the timer's hold weak
    errno = 0;
    EXPECT_EQ(::fcntl(fd, F_GETFD), -1);                           // closed by the destructor
    EXPECT_EQ(errno, EBADF);
    clock.advance(121s);                                            // past the timer's point: nothing to call
}

// The same abandoned connection read from a task rather than a thread,
// without a deadline and with one: once the task has finished and the
// connection is let go of, it is collected and its number closed. The
// task's frame, finished, names the connection in words no destructor
// nulls; the frame was held by the slot of the worker's ring it had been
// queued on (note 250's aside: collected only from a thread)
TEST(NetPoll_Tests, AnAbandonedConnectionReadFromATaskIsCollected) {
    sgcl::async::manual_clock clock;
    clock.install();
    for (bool deadline : {false, true}) {
        int fd = -1;
        weak_ptr<net::detail::SocketConn> gone;
        off_frame([&] {
            int p[2];
            ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
            net::detail::prepare_socket(p[0]);
            net::detail::prepare_socket(p[1]);
            fd = p[1];
            tracked_ptr<net::detail::SocketConn> end = make_tracked<net::detail::SocketConn>(p[1], false, net::endpoint(), net::endpoint(), sgcl::string("pair"));
            gone = end;
            net::connection b = net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(end));
            net::connection a = net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<net::detail::SocketConn>(p[0], false, net::endpoint(), net::endpoint(), sgcl::string("pair"))));
            end = nullptr;
            if (deadline) {
                b.set_read_deadline(sgcl::clock::now() + 120s);
            }
            auto reading = spawn([](net::connection c) -> task<bool> {
                sgcl::vector<byte> x(1);   // an async read keeps its buffer: a managed one
                co_return (bool)co_await c.async_read(x.as_slice());
            }(b));
            ASSERT_TRUE(until(fd, Descriptor::Read, PollSlot::Parked));
            byte one[1] = {byte('x')};
            ASSERT_TRUE(a.write(span<const byte>(one, 1)));
            ASSERT_TRUE(reading.wait());
            a.close();                                              // the peer closed; b abandoned
        });
        for (int i = 0; i < 3 && !gone.expired(); ++i) {
            collector::clear_stack();
            collector::force_collect(true);
            sgcl::async::scheduler::stop();                         // the workers idle: their stacks and rings cleared
        }
        EXPECT_TRUE(gone.expired()) << (deadline ? "with a deadline" : "without a deadline");
        errno = 0;
        EXPECT_EQ(::fcntl(fd, F_GETFD), -1);
        EXPECT_EQ(errno, EBADF);
    }
    clock.advance(121s);
}

// A close with the direction's timer armed: the read ends closed, the timer
// is cancelled, and its point passing (the manual clock moved past it)
// wakes nothing and touches nothing
TEST(NetPoll_Tests, ACloseWithTheTimerArmed) {
    sgcl::async::manual_clock clock;
    clock.install();
    for (int round = 0; round < 20; ++round) {
        int fd = -1;
        auto [a, b] = conn_pair(&fd);
        b.set_read_deadline(sgcl::clock::now() + 1s);
        auto reading = spawn([](net::connection c) -> task<expected<size_t, io::error>> {
            sgcl::vector<byte> x(1);   // an async read keeps its buffer: a managed one
            co_return co_await c.async_read(x.as_slice());
        }(b));
        ASSERT_TRUE(until(fd, Descriptor::Read, PollSlot::Parked));
        std::thread([&] { b.close(); }).join();
        auto r = reading.wait();
        ASSERT_FALSE(r);
        EXPECT_TRUE(r.error().is_closed());
        clock.advance(2s);                                         // past the cancelled timer's point
        a.close();
    }
}

// What a held connection keeps (DESIGN 814): its two direction locks lie in
// the connection's own object (net::detail::ConnLock, a count and a
// semaphore of one permit, each on cache lines of its own), not in two
// states of an async::mutex of their own, 720 B each, allocated with every
// connection. The unit: a socket pair made into two connections, held,
// closed at the end. All of it (the managed heap counted in Debug only):
// printed by this code (Debug), 1631 B a pair held (two objects of 776 B,
// the pads of the locks' lines in them, the name, the vector's slots); the
// bound at 2048 B, under the 2 x 1440 B of the two mutexes' states a pair
// kept before besides its objects
TEST(NetPoll_Tests, AHeldConnectionKeepsItsLocksInItsObject) {
    struct Held {
        sgcl::vector<net::connection> conns;
    };
    auto gen = [](size_t n) { return n; };
    auto run = [](size_t n) {
        tracked_ptr<Held> h = make_tracked<Held>();
        for (size_t i = 0; i < n; ++i) {
            int p[2];
            EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
            net::detail::prepare_socket(p[0]);
            net::detail::prepare_socket(p[1]);
            for (int fd : p) {
                h->conns.push_back(net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<net::detail::SocketConn>(fd, false, net::endpoint(), net::endpoint(), sgcl::string("pair")))));
            }
        }
        for (const net::connection& c : h->conns) {
            (void)c.close();
        }
        return h;
    };
    EXPECT_MEMORY_LINEAR(gen, run, memory_linearity::Options{.n = 20, .peak_per_unit = 2048, .allocated_per_unit = 2048});
}

namespace {
    // The workers' start refused and counted (async::detail::
    // scheduler_start_test_hook), as std::thread refuses one in a process at
    // its limit of threads, and the hook cleared on every way out of a test.
    // The hook answers true to refuse; the start then throws what std::thread
    // throws (DESIGN 1500)
    std::atomic<int> refused_starts = {0};

    bool refuse_start(unsigned) noexcept {
        refused_starts.fetch_add(1);
        return true;
    }

    struct ClearedStartHook {
        ClearedStartHook() = default;
        ClearedStartHook(const ClearedStartHook&) = delete;

        ~ClearedStartHook() {
            sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
        }
    };
}

// DESIGN 1119: a slot's interrupt wakes the parked waiter, then the ones
// behind it on the overflow list. Where the workers cannot start, the parked
// one's wake throws to the caller (rule 5 of async; cancel_waits on epoll
// calls it so); the walk used to stop there, with Overflow already taken off
// the word, so the waiters behind were left on a list no wake would read
// again, and waited for good. Now they are woken and the first error
// rethrown
TEST(NetPoll_Tests, AnInterruptWhereTheWorkersCannotStartWakesTheWaitersBehind) {
    ClearedStartHook cleared;
    Pair p;
    int fd = p.fd();
    std::atomic<int> waited_again = {0};
    auto first = spawn(park_in_task(p.h, Descriptor::Read, &waited_again));
    ASSERT_TRUE(until(fd, Descriptor::Read, PollSlot::Parked));
    auto behind = spawn(park_in_task(p.h, Descriptor::Read, &waited_again));
    ASSERT_TRUE(until(fd, Descriptor::Read, PollSlot::Parked | PollSlot::Overflow));
    sgcl::async::detail::scheduler_instance().stop();   // the workers alone: both tasks suspended in their waits
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_start);
    int threw = 0;
    try {
        slot_of(fd).interrupt(Descriptor::Read);
    } catch (const std::system_error&) {
        ++threw;
    }
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(threw, 1);
    EXPECT_FALSE(slot_of(fd).overflow(Descriptor::Read)) << "the waiter behind the parked one was left on the list";
    (void)sgcl::async::scheduler::workers();
    p.h->d.close();   // the cause: every wait ends
    EXPECT_TRUE(test_wait::eventually([&] { return first.done() && behind.done(); })) << "a waiter was never woken";
    if (first.done() && behind.done()) {
        EXPECT_EQ(first.wait(), WaitResult::closed);
        EXPECT_EQ(behind.wait(), WaitResult::closed);
    }
    sgcl::async::scheduler::stop();
}

// DESIGN 1119: a descriptor's close() and set_deadline() are noexcept and
// wake the waits in progress; where the workers cannot start, the wake's
// std::system_error passed through the noexcept and ended the program
// (std::terminate). Now the wakes are quiet: the tasks are queued for the
// workers' next start and the close throws nothing
TEST(NetPoll_Tests, ACloseWhereTheWorkersCannotStartQueuesTheWaits) {
    ClearedStartHook cleared;
    Pair p;
    int fd = p.fd();
    fill(fd);
    auto reader = spawn(wait_in_task(p.h, Descriptor::Read));
    ASSERT_TRUE(until(fd, Descriptor::Read, PollSlot::Parked));
    auto writer = spawn(wait_in_task(p.h, Descriptor::Write));
    ASSERT_TRUE(until(fd, Descriptor::Write, PollSlot::Parked));
    sgcl::async::detail::scheduler_instance().stop();   // the workers alone: both tasks suspended in their waits
    refused_starts = 0;
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_start);
    p.h->d.close();
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_GE(refused_starts.load(), 1);
    EXPECT_EQ(slot_of(fd).state[Descriptor::Read].load() & PollSlot::Parked, 0u);
    EXPECT_EQ(slot_of(fd).state[Descriptor::Write].load() & PollSlot::Parked, 0u);
    EXPECT_FALSE(reader.done());
    EXPECT_FALSE(writer.done());
    (void)sgcl::async::scheduler::workers();   // the next start: both queued tasks run
    EXPECT_EQ(reader.wait(), WaitResult::closed);
    EXPECT_EQ(writer.wait(), WaitResult::closed);
    sgcl::async::scheduler::stop();
}

// DESIGN 1151: a wait made beside a select (begin_wait) and ended by the
// select's other case takes its park back in end_wait, which is noexcept,
// and wakes the waiters behind it to try again. Where the workers cannot
// start, that wake's std::system_error passed through the noexcept and ended
// the program (std::terminate). Now it is quiet: the waiter behind is queued
// for the workers' next start, the park is taken back and nothing is thrown
TEST(NetPoll_Tests, AWaitTakenBackWhereTheWorkersCannotStartQueuesTheWaitersBehind) {
    ClearedStartHook cleared;
    Pair p;
    int fd = p.fd();
    net::detail::Operation op(p.h->d);
    auto w = p.h->d.begin_wait(Descriptor::Read);
    ASSERT_FALSE(w.done);   // parked: nothing to read
    ASSERT_TRUE(w.main);
    std::atomic<int> waited_again = {0};
    auto behind = spawn(park_in_task(p.h, Descriptor::Read, &waited_again));
    ASSERT_TRUE(until(fd, Descriptor::Read, PollSlot::Parked | PollSlot::Overflow));
    sgcl::async::detail::scheduler_instance().stop();   // the workers alone: the task behind suspended in its wait
    refused_starts = 0;
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_start);
    (void)p.h->d.end_wait(w);   // the select's other case won: the park taken back, the one behind woken
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_GE(refused_starts.load(), 1) << "the wake behind never had to start the workers";
    EXPECT_EQ(slot_of(fd).state[Descriptor::Read].load() & (PollSlot::Parked | PollSlot::Overflow), 0u);
    EXPECT_FALSE(slot_of(fd).overflow(Descriptor::Read)) << "the waiter behind was left on the list";
    EXPECT_FALSE(behind.done());
    (void)sgcl::async::scheduler::workers();   // the next start: the queued task tries again and parks
    p.h->d.close();                            // the cause: its wait ends
    EXPECT_TRUE(test_wait::eventually([&] { return behind.done(); })) << "the waiter behind was never woken";
    if (behind.done()) {
        EXPECT_EQ(behind.wait(), WaitResult::closed);
    }
    sgcl::async::scheduler::stop();
}

// DESIGN 1119: the reactor's stop ends its one-shot waits, then wakes every
// slot's waiters (the sweep). Where the workers cannot start, the end's
// first wake throws to the caller (scheduler::stop()); the throw used to skip
// the sweep, and a waiter parked on a slot stayed parked on a queue that was
// gone. Now both run and the first error is rethrown
TEST(NetPoll_Tests, AStopWhereTheWorkersCannotStartWakesTheSlotsToo) {
    ClearedStartHook cleared;
    Pair p;
    int fd = p.fd();
    int pp[2];
    ASSERT_EQ(::pipe(pp), 0);
    auto ended = sgcl::async::readable(pp[0]);
    std::atomic<bool> awaiting = {false};
    auto one_shot = spawn([](sgcl::async::event e, std::atomic<bool>& awaiting) -> task<int> {
        awaiting = true;
        co_await e;
        co_return 1;
    }(ended, awaiting));
    auto reader = spawn(wait_in_task(p.h, Descriptor::Read));
    ASSERT_TRUE(until(fd, Descriptor::Read, PollSlot::Parked));
    ASSERT_TRUE(test_wait::eventually([&] { return awaiting.load(); }));
    sgcl::async::detail::scheduler_instance().stop();   // the workers alone: both tasks suspended in their waits
    sgcl::async::detail::scheduler_start_test_hook.store(&refuse_start);
    int threw = 0;
    try {
        sgcl::async::detail::reactor_instance().stop();
    } catch (const std::system_error&) {
        ++threw;
    }
    sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
    EXPECT_EQ(threw, 1);
    EXPECT_TRUE(ended.is_set());
    EXPECT_EQ(slot_of(fd).state[Descriptor::Read].load() & PollSlot::Parked, 0u) << "the stop's sweep never ran";
    (void)sgcl::async::scheduler::workers();
    EXPECT_EQ(one_shot.wait(), 1);
    p.h->d.close();   // the reader's wait, woken by the sweep with no cause, ends now if it waited again
    EXPECT_TRUE(test_wait::eventually([&] { return reader.done(); }));
    ::close(pp[0]);
    ::close(pp[1]);
    sgcl::async::scheduler::stop();
}
