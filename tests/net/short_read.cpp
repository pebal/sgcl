//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net: the read after a short read (DESIGN 1436). With the connection's
// switch on (ConnImpl::set_wait_after_short_read, which amqp's and nats's
// clients turn on), a TCP read that returned less than it asked took all
// the socket held, so the next read goes to the readiness wait with no try:
// one recv a request-and-answer exchange where there were two. The tests
// count the recv calls through the library's hook (tests/net/recv_count.h)
// and hold that nothing else changes: bytes that come between the short
// read and the wait, the end, a reset, a half-close, a close of the peer
// inside the wait's registration, a deadline, a close from another task, a
// second reader, a read of zero bytes, a read of exactly what waits, every
// read form (the frameless try and readiness, the task's read, the
// thread's read), TLS's own plaintext and records first. With the switch
// off (the default) every read tries. The switch's limit, a peer's urgent
// mark, is asserted as it is; unix sockets never mark. Every wait waits on
// its condition (RULES §7 "Under load"); the hang net is eventually's.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <tests/net/recv_count.h>
#include <tests/source_root.h>
#include <sgcl/io/file.h>
#include <sgcl/net/net.h>
#include <sgcl/net/tls.h>
#include <sgcl/async/reactor.h>
#include <sgcl/core/detail/park.h>   // the test hook's hold, parked
#include <sgcl/io/detail/descriptor.h>
#include <src/async/timer_state.h>   // timers_pushed_test_hook
#include <src/net/connection_state.h>

#include <arpa/inet.h>
#include <algorithm>
#include <atomic>
#include <utility>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sstream>
#include <string>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;
using test_wait::eventually;

namespace {
    using ConnImpl = net::detail::ConnImpl;

    ConnImpl& impl_of(const net::connection& c) {
        return net::detail::ConnectionAccess::impl(c);
    }

    // The library's end of a TCP connection (accepted) and a plain
    // blocking socket of the test at the other end
    struct TcpPair {
        net::connection conn;
        int peer = -1;

        explicit TcpPair(bool on = true) {
            auto l = net::tcp::listen("127.0.0.1:0");
            EXPECT_TRUE(l);
            peer = ::socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in a = {};
            a.sin_family = AF_INET;
            a.sin_port = htons(l->local_endpoint().port());
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            EXPECT_EQ(::connect(peer, reinterpret_cast<sockaddr*>(&a), sizeof a), 0);
            int one = 1;
            ::setsockopt(peer, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
            auto c = l->accept();
            EXPECT_TRUE(c);
            conn = *c;
            (void)l->close();
            if (on) {
                impl_of(conn).set_wait_after_short_read(true);
            }
        }

        ~TcpPair() {
            if (conn) {
                (void)conn.close();
            }
            if (peer >= 0) {
                ::close(peer);
            }
        }

        void send(const std::string& s, int flags = 0) const {
            ASSERT_EQ(::send(peer, s.data(), s.size(), flags), ssize_t(s.size()));
        }

        // A read that waits first, then a byte: the number registered with
        // the kernel, as a connection in use is (a registration answers for
        // bytes already there, so a later test of an edge needs this first)
        void prime() const;

        // Waits until the library's socket holds n bytes or more
        bool holds(int n) const {
            return eventually([&] {
                int have = 0;
                return ::ioctl(conn.fd(), FIONREAD, &have) == 0 && have >= n;
            });
        }
    };

    std::string text(span<const byte> b, size_t n) {
        return std::string(reinterpret_cast<const char*>(b.data()), n);
    }

    // The frameless read of the library's protocols (amqp's, nats's reader
    // loop): a try, and the readiness only when it gave nothing
    async::task<expected<size_t, io::error>> frameless_read(net::connection c, slice<byte> buf) {
        auto& impl = impl_of(c);
        for (;;) {
            bool slow = false;
            auto t = impl.try_read(span<byte>(buf), slow);
            if (slow) {
                co_return co_await c.async_read(buf);
            }
            if (!t) {
                co_return net::detail::fail(t);
            }
            if (*t) {
                co_return **t;
            }
            if (auto ready = co_await impl.raw_readable(); !ready) {
                co_return net::detail::fail(ready);
            }
        }
    }

    void TcpPair::prime() const {
        sgcl::vector<byte> one(1);
        auto first = async::spawn(frameless_read(conn, one.as_slice()));
        send("0");
        auto r = first.wait();
        ASSERT_TRUE(r);
        ASSERT_EQ(*r, 1u);
    }

    enum class Form { frameless, task, thread };

    const char* name(Form f) {
        return f == Form::frameless ? "frameless" : f == Form::task ? "task" : "thread";
    }

    // One read of the form into buf
    expected<size_t, io::error> read_by(Form f, const net::connection& c, sgcl::vector<byte>& buf) {
        if (f == Form::frameless) {
            return frameless_read(c, buf.as_slice()).wait();
        }
        if (f == Form::task) {
            return async::spawn([](net::connection c, slice<byte> b) -> async::task<expected<size_t, io::error>> {
                       co_return co_await c.async_read(b);
                   }(c, buf.as_slice()))
                .wait();
        }
        return c.read(span<byte>(buf.data(), buf.size()));
    }

    constexpr Form forms[] = {Form::frameless, Form::task, Form::thread};
}

// The switch is off by default: a read after a short one tries (a recv
// that finds nothing), as every read did before
TEST(NetShortRead_Tests, TheSwitchIsOffByDefaultAndEveryReadTries) {
    TcpPair p(false);
    EXPECT_FALSE(impl_of(p.conn).wait_after_short_read());
    sgcl_test::RecvCount count(&impl_of(p.conn));
    ASSERT_TRUE(count.hooked());
    p.send("abc");
    ASSERT_TRUE(p.holds(3));
    sgcl::vector<byte> buf(64);
    auto r = read_by(Form::frameless, p.conn, buf);
    ASSERT_TRUE(r);
    EXPECT_EQ(*r, 3u);
    const long before = count.calls();
    bool slow = false;
    auto t = impl_of(p.conn).try_read(span<byte>(buf.data(), buf.size()), slow);
    ASSERT_TRUE(t);
    EXPECT_FALSE(slow);
    EXPECT_FALSE(*t);
    EXPECT_EQ(count.calls(), before + 1);   // tried: the socket would wait
    EXPECT_EQ(count.would_wait(), 1);
}

// The change: with the switch on, nullopt after a short read with no recv,
// and a request-and-answer exchange costs one recv where it cost two (the
// try that found nothing, then the read after the wait). Fails on the base:
// it has no hook to count with (and no switch)
TEST(NetShortRead_Tests, AnExchangeCostsOneRecvWithTheSwitchOn) {
    for (Form f : forms) {
        SCOPED_TRACE(name(f));
        for (bool on : {false, true}) {
            SCOPED_TRACE(on ? "on" : "off");
            TcpPair p(on);
            sgcl_test::RecvCount count(&impl_of(p.conn));
            ASSERT_TRUE(count.hooked());
            constexpr int N = 200;
            std::thread echo([fd = p.peer] {
                char b[8];
                for (int i = 0; i < N; ++i) {
                    size_t got = 0;
                    while (got < sizeof b) {
                        ssize_t n = ::recv(fd, b + got, sizeof b - got, 0);
                        if (n <= 0) {
                            return;
                        }
                        got += size_t(n);
                    }
                    (void)::send(fd, b, sizeof b, 0);
                }
            });
            sgcl::vector<byte> buf(64);
            int right = 0;
            for (int i = 0; i < N; ++i) {
                char req[9];
                std::snprintf(req, sizeof req, "q%07d", i);
                ASSERT_TRUE(p.conn.write(span<const byte>(reinterpret_cast<const byte*>(req), 8)));
                size_t got = 0;
                std::string answer;
                while (got < 8) {
                    auto r = read_by(f, p.conn, buf);
                    ASSERT_TRUE(r);
                    ASSERT_GT(*r, 0u);
                    answer += text(span<const byte>(buf.data(), buf.size()), *r);
                    got += *r;
                }
                right += answer == std::string(req, 8);
            }
            echo.join();
            EXPECT_EQ(right, N);
            if (on) {
                // the first exchange's try may find nothing; every later read waits first
                EXPECT_LE(count.would_wait(), 1);
                EXPECT_LE(count.calls(), long(count.reads()) + 1);
            } else {
                EXPECT_GE(count.calls(), long(N));
            }
        }
    }
}

// Bytes that come between the short read and the wait are read: their edge
// is the slot's (its Ready, set since the short read's prepare), so the wait
// the skip goes to answers at once
TEST(NetShortRead_Tests, BytesBetweenTheShortReadAndTheWaitAreRead) {
    for (Form f : forms) {
        SCOPED_TRACE(name(f));
        TcpPair p;
        p.prime();
        sgcl::vector<byte> buf(64);
        p.send("first");
        auto r = read_by(f, p.conn, buf);
        ASSERT_TRUE(r);
        ASSERT_EQ(*r, 5u);   // short: the mark set
        p.send("second");
        ASSERT_TRUE(p.holds(6));
        r = read_by(f, p.conn, buf);
        ASSERT_TRUE(r);
        EXPECT_EQ(text(span<const byte>(buf.data(), buf.size()), *r), "second");
    }
}

// The end of the stream, a half-close and a reset after a short read: the
// next read answers them, as it does without the switch
TEST(NetShortRead_Tests, TheEndAHalfCloseAndAResetAfterAShortRead) {
    for (Form f : forms) {
        SCOPED_TRACE(name(f));
        for (int how = 0; how < 3; ++how) {
            SCOPED_TRACE(how);
            TcpPair p;
            sgcl::vector<byte> buf(64);
            p.send("abc");
            auto r = read_by(f, p.conn, buf);
            ASSERT_TRUE(r);
            ASSERT_EQ(*r, 3u);
            if (how == 0) {
                ::close(p.peer);
                p.peer = -1;
            } else if (how == 1) {
                ::shutdown(p.peer, SHUT_WR);
            } else {
                struct linger reset = {1, 0};
                ::setsockopt(p.peer, SOL_SOCKET, SO_LINGER, &reset, sizeof reset);
                ::close(p.peer);
                p.peer = -1;
            }
            r = read_by(f, p.conn, buf);
            if (how < 2) {
                ASSERT_TRUE(r);
                EXPECT_EQ(*r, 0u);
            } else {
                // a reset: its error (macOS answers ECONNRESET); some systems give the end
                EXPECT_TRUE(!r || *r == 0u);
            }
        }
    }
}

namespace {
    std::atomic<int> arm_fd = {-1};
    std::atomic<int> arm_peer = {-1};
    std::atomic<int> arm_closed = {0};

    void close_peer_inside_registration(int fd) {
        if (fd == arm_fd.load()) {
            int peer = arm_peer.exchange(-1);
            if (peer >= 0) {
                ::shutdown(peer, SHUT_RDWR);
                arm_closed.fetch_add(1);
            }
        }
    }

    struct ArmHookOff {
        ~ArmHookOff() {
            async::detail::poll_arm_test_hook.store(nullptr);
            arm_fd = -1;
            arm_peer = -1;
        }
    };
}

// The peer's close inside the wait's registration: a new connection's first
// read is a short try (the bytes came with the connection), so the skip's
// wait is the number's first and registers it with the kernel, and the
// peer ends the stream under the registration (poll_arm_test_hook): the
// registration sees it, the read answers the end
TEST(NetShortRead_Tests, ThePeersCloseInsideTheWaitsRegistration) {
    for (Form f : {Form::frameless, Form::task}) {
        SCOPED_TRACE(name(f));
        TcpPair p;
        ArmHookOff off;
        sgcl::vector<byte> buf(64);
        p.send("abc");
        ASSERT_TRUE(p.holds(3));
        auto r = read_by(f, p.conn, buf);
        ASSERT_TRUE(r);
        ASSERT_EQ(*r, 3u);
        arm_closed = 0;
        arm_fd = p.conn.fd();
        arm_peer = p.peer;
        async::detail::poll_arm_test_hook.store(&close_peer_inside_registration);
        r = read_by(f, p.conn, buf);
        ASSERT_TRUE(r);
        EXPECT_EQ(*r, 0u);
        EXPECT_EQ(arm_closed.load(), 1);   // the wait was the number's first: registered under it
    }
}

// A deadline that passes after a short read ends the next read with the
// error a read that tried gives (the same text)
TEST(NetShortRead_Tests, ADeadlineAfterAShortReadEndsTheReadAsWithoutTheSwitch) {
    for (Form f : forms) {
        SCOPED_TRACE(name(f));
        std::string messages[2];
        for (bool on : {false, true}) {
            TcpPair p(on);
            sgcl::vector<byte> buf(64);
            p.send("abc");
            auto r = read_by(f, p.conn, buf);
            ASSERT_TRUE(r);
            ASSERT_EQ(*r, 3u);
            p.conn.set_read_deadline(sgcl::clock::now() + std::chrono::milliseconds(20));
            r = read_by(f, p.conn, buf);
            ASSERT_FALSE(r);
            EXPECT_TRUE(r.error().is_timeout());
            messages[on] = std::string(r.error().message().as_string_view());
        }
        // the endpoints differ between the two pairs: the text's start, the operation's name
        EXPECT_EQ(messages[0].substr(0, messages[0].find(' ')), messages[1].substr(0, messages[1].find(' ')));
    }
}

// close() from another task while the read after a short read waits, or
// before it starts: the read ends closed
TEST(NetShortRead_Tests, ACloseFromAnotherTaskEndsTheReadAfterAShortRead) {
    for (int round = 0; round < 20; ++round) {
        for (Form f : {Form::frameless, Form::task}) {
            TcpPair p;
            sgcl::vector<byte> buf(64);
            p.send("abc");
            auto r = read_by(f, p.conn, buf);
            ASSERT_TRUE(r);
            ASSERT_EQ(*r, 3u);
            auto reading = f == Form::frameless ? async::spawn(frameless_read(p.conn, buf.as_slice()))
                                                : async::spawn([](net::connection c, slice<byte> b) -> async::task<expected<size_t, io::error>> {
                                                      co_return co_await c.async_read(b);
                                                  }(p.conn, buf.as_slice()));
            std::this_thread::sleep_for(std::chrono::microseconds(round % 4 * 300));
            auto closing = async::spawn([](net::connection c) -> async::task<expected<void, io::error>> {
                co_return co_await c.async_close();
            }(p.conn));
            (void)closing.wait();
            auto got = reading.wait();
            ASSERT_FALSE(got);
            EXPECT_TRUE(got.error().is_closed()) << std::string(got.error().message().as_string_view());
        }
    }
}

namespace {
    // The order of the hang of DESIGN 1675, forced by the hooks. The read
    // after a short read goes to its wait; the wait claims the direction
    // and, the read's deadline set, arms the deadline's timer before it
    // publishes itself (timers_pushed_test_hook: step 1). The close sets its
    // cause and wakes the waits in progress, nobody parked yet
    // (descriptor_close_test_hook: step 2). The wait publishes itself
    // (poll_look_test_hook, before its look at the causes: step 3), and
    // only then does the close let go of its own hold (step 4 when close()
    // has returned). A wait that holds nothing leaves the close the last
    // hold: the slot cleared under the park, the look's take-back finds
    // another generation, and the read sleeps for ever
    struct CloseOrder {
        std::atomic<int> fd = {-1};
        std::atomic<int> step = {0};
        std::atomic<int> missed = {0};   // a step waited for past its net
        std::atomic<int> ended = {0};    // the read: 1 ended closed, 2 ended otherwise
    };

    CloseOrder close_order;

    // A hook's wait for the other side's step, its net well past any load
    bool reach_step(int s) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (close_order.step.load() < s) {
            if (std::chrono::steady_clock::now() > until) {
                close_order.missed.fetch_add(1);
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }

    // On the reader's worker, inside the wait's timer arming: the step only
    // while the read's direction is claimed and not yet parked
    void claimed_then_hold() {
        const int fd = close_order.fd.load();
        if (fd < 0 || close_order.step.load() != 0) {
            return;
        }
        auto* s = async::detail::reactor_instance().find(fd);
        if (!s) {
            return;
        }
        const uint64_t st = s->state[io::detail::Descriptor::Read].load();
        if (!(st & async::detail::PollSlot::Claim) || (st & async::detail::PollSlot::Parked)) {
            return;
        }
        int expected = 0;
        if (close_order.step.compare_exchange_strong(expected, 1)) {
            (void)reach_step(2);
        }
    }

    // On the closing thread, inside close(): the wake made
    void woken_then_hold(int fd) {
        int expected = 1;
        if (fd == close_order.fd.load() && close_order.step.compare_exchange_strong(expected, 2)) {
            (void)reach_step(3);
        }
    }

    // On the reader's worker: published, the look not yet made
    void published_then_hold(async::detail::PollSlot& s, int dir, bool after, bool) {
        if (after || dir != io::detail::Descriptor::Read || &s != async::detail::reactor_instance().find(close_order.fd.load())) {
            return;
        }
        int expected = 2;
        if (close_order.step.compare_exchange_strong(expected, 3)) {
            (void)reach_step(4);
        }
    }

    struct CloseOrderOff {
        ~CloseOrderOff() {
            async::detail::timers_pushed_test_hook.store(nullptr);
            io::detail::descriptor_close_test_hook.store(nullptr);
            async::detail::poll_look_test_hook.store(nullptr);
            close_order.fd = -1;
        }
    };

    async::task<void> read_and_tell(Form f, net::connection c, slice<byte> b) {
        expected<size_t, io::error> r = size_t(0);
        if (f == Form::frameless) {
            r = co_await frameless_read(c, b);
        } else {
            r = co_await c.async_read(b);
        }
        close_order.ended.store(!r && r.error().is_closed() ? 1 : 2);
    }
}

// A close whose wake comes between the wait's claim and its publication,
// and whose hold is let go of between the publication and the wait's look
// (the order in which the test above hung under the undefined-behaviour
// sanitizer, forced): the read ends closed. Failed on the old code by the
// frameless form (the read never ended), whose readiness held no
// descriptor, so the close's hold was the last and cleared the slot under
// the park (DESIGN 1675); the task's read holds it all along
TEST(NetShortRead_Tests, ACloseWokenBeforeTheWaitsPublicationEndsTheRead) {
    for (Form f : {Form::frameless, Form::task}) {
        SCOPED_TRACE(name(f));
        TcpPair p;
        CloseOrderOff off;
        sgcl::vector<byte> buf(64);
        p.send("abc");
        auto r = read_by(f, p.conn, buf);
        ASSERT_TRUE(r);
        ASSERT_EQ(*r, 3u);
        p.conn.set_read_deadline(sgcl::clock::now() + std::chrono::hours(1));   // the wait arms its timer between its claim and its publication
        close_order.step = 0;
        close_order.missed = 0;
        close_order.ended = 0;
        close_order.fd = p.conn.fd();
        async::detail::timers_pushed_test_hook.store(&claimed_then_hold);
        io::detail::descriptor_close_test_hook.store(&woken_then_hold);
        async::detail::poll_look_test_hook.store(&published_then_hold);
        auto reading = async::spawn(read_and_tell(f, p.conn, buf.as_slice()));
        net::connection c = p.conn;
        std::thread closer([&] {
            (void)reach_step(1);
            (void)c.close();   // whatever the steps did: a read never left waiting
            close_order.step.store(4);
        });
        closer.join();
        const bool ended = eventually([] { return close_order.ended.load() != 0; });
        EXPECT_EQ(close_order.missed.load(), 0);   // every step came, in its order
        if (!ended) {
            reading.detach();   // asleep in the slot for good: the defect
            FAIL() << "the read did not end: its wait slept through the close";
        }
        EXPECT_EQ(close_order.ended.load(), 1);   // closed
        reading.wait();
    }
}

// The same from a plain thread while the main thread's read waits
TEST(NetShortRead_Tests, ACloseFromAnotherThreadEndsTheThreadsReadAfterAShortRead) {
    for (int round = 0; round < 10; ++round) {
        TcpPair p;
        sgcl::vector<byte> buf(64);
        p.send("abc");
        auto r = read_by(Form::thread, p.conn, buf);
        ASSERT_TRUE(r);
        ASSERT_EQ(*r, 3u);
        net::connection c = p.conn;
        std::atomic<bool> go = false;
        std::thread t([&] {
            while (!go.load()) {
                std::this_thread::yield();
            }
            std::this_thread::sleep_for(std::chrono::microseconds(round % 4 * 300));
            (void)c.close();
        });
        go = true;
        r = read_by(Form::thread, p.conn, buf);
        t.join();
        ASSERT_FALSE(r);
        EXPECT_TRUE(r.error().is_closed());
    }
}

// Two readers on one connection (outside io's contract, but nothing may
// hang or be lost): every byte reaches one of them, both end at the end
TEST(NetShortRead_Tests, TwoReadersGetEveryByteAndBothEnd) {
    for (int round = 0; round < 10; ++round) {
        TcpPair p;
        std::atomic<long> total = 0;
        auto reader = [](net::connection c, std::atomic<long>* total) -> async::task<bool> {
            sgcl::vector<byte> buf(16);
            for (;;) {
                auto r = co_await frameless_read(c, buf.as_slice());
                if (!r) {
                    co_return false;
                }
                if (*r == 0) {
                    co_return true;
                }
                total->fetch_add(long(*r));
            }
        };
        auto a = async::spawn(reader(p.conn, &total));
        auto b = async::spawn(reader(p.conn, &total));
        for (int i = 0; i < 200; ++i) {
            p.send("x");
            if (i % 7 == round % 7) {
                std::this_thread::sleep_for(std::chrono::microseconds(50));
            }
        }
        ASSERT_TRUE(eventually([&] { return total.load() == 200; }));
        ::shutdown(p.peer, SHUT_WR);
        EXPECT_TRUE(a.wait());
        EXPECT_TRUE(b.wait());
        EXPECT_EQ(total.load(), 200);
    }
}

// A read of zero bytes after a short read answers 0 at once, as without the
// switch, and leaves the mark to the next read
TEST(NetShortRead_Tests, AReadOfZeroBytesAfterAShortRead) {
    TcpPair p;
    sgcl_test::RecvCount count(&impl_of(p.conn));
    ASSERT_TRUE(count.hooked());
    sgcl::vector<byte> buf(64);
    p.send("abc");
    auto r = read_by(Form::frameless, p.conn, buf);
    ASSERT_TRUE(r);
    ASSERT_EQ(*r, 3u);
    bool slow = false;
    auto none = impl_of(p.conn).try_read(span<byte>(), slow);
    ASSERT_TRUE(none);
    ASSERT_TRUE(*none);
    EXPECT_EQ(**none, 0u);
    auto zero = p.conn.read(span<byte>());
    ASSERT_TRUE(zero);
    EXPECT_EQ(*zero, 0u);
    const long before = count.calls();
    auto t = impl_of(p.conn).try_read(span<byte>(buf.data(), buf.size()), slow);   // the mark still there: no recv
    ASSERT_TRUE(t);
    EXPECT_FALSE(*t);
    EXPECT_EQ(count.calls(), before);
    p.send("de");
    r = read_by(Form::frameless, p.conn, buf);
    ASSERT_TRUE(r);
    EXPECT_EQ(text(span<const byte>(buf.data(), buf.size()), *r), "de");
}

// A read into a buffer exactly as large as what waits is not short: the
// next read tries (one recv that finds nothing), and gets what comes later
TEST(NetShortRead_Tests, AReadOfExactlyWhatWaitsIsNotShort) {
    for (Form f : forms) {
        SCOPED_TRACE(name(f));
        TcpPair p;
        sgcl_test::RecvCount count(&impl_of(p.conn));
        ASSERT_TRUE(count.hooked());
        sgcl::vector<byte> buf(16);
        p.send("0123456789abcdef");
        ASSERT_TRUE(p.holds(16));
        auto r = read_by(f, p.conn, buf);
        ASSERT_TRUE(r);
        ASSERT_EQ(*r, 16u);
        bool slow = false;
        auto t = impl_of(p.conn).try_read(span<byte>(buf.data(), buf.size()), slow);
        ASSERT_TRUE(t);
        EXPECT_FALSE(*t);
        EXPECT_EQ(count.would_wait(), 1);   // tried
        p.send("more");
        r = read_by(f, p.conn, buf);
        ASSERT_TRUE(r);
        EXPECT_EQ(text(span<const byte>(buf.data(), buf.size()), *r), "more");
    }
}

// The limit (the switch's comment, net/connection_state.h): a read stops
// short at a peer's urgent mark with bytes after it and no new edge. With
// the switch on, the read after the mark is one frameless read whose recv
// calls are counted, and it ends one of two ways: the reactor stepped the
// kernel's events of these bytes before the first read's prepare, so its
// readiness wait finds no edge and ends at its deadline with no recv, and a
// try then reads the bytes after the mark (or the peer's next bytes or its
// close end the wait); or a step came after that prepare, so the slot's
// Ready answers the wait at once and its one recv reads them. Which comes
// is the reactor's timing: either is asserted and the one seen printed
// (RULES pitfall 18), and each is made certain by a test of its own below.
// With the switch off a recv comes first and reads them at once, as on the
// base
TEST(NetShortRead_Tests, APeersUrgentMarkWithTheSwitchOnAndOff) {
    for (int after = 0; after < 3; ++after) {
        SCOPED_TRACE(after);
        for (bool on : {false, true}) {
            SCOPED_TRACE(on ? "on" : "off");
            TcpPair p(on);
            sgcl::vector<byte> buf(64);
            p.prime();   // the limit is a registered number's: a registration answers for bytes already there
            p.send("abc");
            p.send("X", MSG_OOB);
            p.send("def");
            ASSERT_TRUE(p.holds(6));
            auto r = read_by(Form::frameless, p.conn, buf);
            ASSERT_TRUE(r);
            ASSERT_EQ(text(span<const byte>(buf.data(), buf.size()), *r), "abc");   // stopped at the mark
            if (!on) {
                sgcl_test::RecvCount count(&impl_of(p.conn));
                ASSERT_TRUE(count.hooked());
                r = read_by(Form::frameless, p.conn, buf);
                ASSERT_TRUE(r);
                EXPECT_EQ(text(span<const byte>(buf.data(), buf.size()), *r), "def");   // at once
                EXPECT_EQ(count.would_wait(), 0);   // a recv first, which found them
                continue;
            }
            if (after == 0) {
                // one frameless read, its skipped try and its readiness wait together, the recv calls counted
                sgcl_test::RecvCount count(&impl_of(p.conn));
                ASSERT_TRUE(count.hooked());
                p.conn.set_read_deadline(sgcl::clock::now() + std::chrono::milliseconds(50));
                r = read_by(Form::frameless, p.conn, buf);
                p.conn.set_read_deadline(time_point());
                const bool waited = !r && r.error().is_timeout() && count.calls() == 0;
                const bool answered = r && text(span<const byte>(buf.data(), buf.size()), *r) == "def" && count.calls() == 1;
                std::printf("urgent mark, switch on: the read after the mark %s\n",
                            waited ? "waited to its deadline with no recv (the reactor's step came before the short read's prepare)"
                            : answered ? "was answered at once and its one recv read the bytes (the step came after the prepare)"
                                       : "did neither");
                ASSERT_TRUE(waited || answered) << "recv calls " << count.calls() << (r ? ", read " + text(span<const byte>(buf.data(), buf.size()), *r) : std::string(", an error"));
                if (waited) {
                    r = read_by(Form::frameless, p.conn, buf);   // a try now
                    ASSERT_TRUE(r);
                    EXPECT_EQ(text(span<const byte>(buf.data(), buf.size()), *r), "def");
                    EXPECT_EQ(count.calls(), 1);
                }
            } else {
                auto reading = async::spawn(frameless_read(p.conn, buf.as_slice()));
                if (after == 1) {
                    p.send("gh");
                } else {
                    ::shutdown(p.peer, SHUT_WR);
                }
                r = reading.wait();
                ASSERT_TRUE(r);
                const std::string got = text(span<const byte>(buf.data(), buf.size()), *r);
                EXPECT_TRUE(got == "def" || got == "defgh") << got;
            }
        }
    }
}

// The two orders of the urgent mark's sequence, each made certain. The
// reactor's steps of one slot's read events are seen through
// poll_fire_test_hook (called at a step's start, before the step sets the
// slot's word): counted, and held at their start while `hold_fires` is set,
// as a worker or the reactor's thread preempted under load between taking
// the kernel's event and stepping it would hold them (the review's probe of
// round 0). The hold is a wait of a library thread, parked, with a net of
// 30 s
namespace {
    using PollSlot = sgcl::async::detail::PollSlot;

    std::atomic<PollSlot*> watched_slot = {nullptr};
    std::atomic<int> watched_steps = {0};
    std::atomic<bool> hold_fires = {false};

    void watch_fire(PollSlot& s, int dir) {
        if (dir != io::detail::Descriptor::Read || &s != watched_slot.load()) {
            return;
        }
        watched_steps.fetch_add(1);
        if (!hold_fires.load()) {
            return;
        }
        sgcl::detail::parked([] {
            const auto until = std::chrono::steady_clock::now() + 30s;
            while (hold_fires.load() && std::chrono::steady_clock::now() < until) {
                std::this_thread::sleep_for(1ms);
            }
        });
    }

    // The hook set for the test's span, taken away on every way out (RULES pitfall 17)
    struct WatchFires {
        WatchFires(PollSlot* s, bool hold) {
            watched_slot = s;
            watched_steps = 0;
            hold_fires = hold;
            sgcl::async::detail::poll_fire_test_hook.store(&watch_fire);
        }

        WatchFires(const WatchFires&) = delete;
        WatchFires& operator=(const WatchFires&) = delete;

        ~WatchFires() {
            hold_fires = false;
            sgcl::async::detail::poll_fire_test_hook.store(nullptr);
            watched_slot = nullptr;
        }
    };

    // The reactor's slot of the connection's number: a try that finds
    // nothing to read leaves it in the thread's mark (its prepare), taken
    // from there so that no later wait on this thread takes it
    PollSlot* slot_of(const net::connection& c) {
        sgcl::vector<byte> one(1);
        bool slow = false;
        auto t = impl_of(c).try_read(span<byte>(one.data(), one.size()), slow);
        if (!t || slow || *t) {
            return nullptr;
        }
        auto& mark = sgcl::async::detail::poll_edge_mark;
        PollSlot* s = mark.dir == io::detail::Descriptor::Read ? mark.slot : nullptr;
        mark.slot = nullptr;
        return s;
    }

    // A readiness wait alone, with no try before it
    async::task<expected<void, io::error>> readable(net::connection c) {
        co_return co_await impl_of(c).raw_readable();
    }
}

// The first order: every step of the bytes' events comes before the first
// read's prepare. The number is registered only after the bytes are all
// there, by a readiness wait alone: the registration answers for them by
// one event, and no byte or end comes after it, so the wait's answer is the
// step of the only event there will be. The read after the mark then finds
// no edge: its wait ends at its deadline with no recv, and a try reads the
// bytes after the mark. The count of steps holds that there was one
TEST(NetShortRead_Tests, APeersUrgentMarkAfterTheReactorsStep) {
    TcpPair p(true);   // not primed: the number is registered below, after the bytes
    sgcl::vector<byte> buf(64);
    PollSlot* slot = slot_of(p.conn);
    ASSERT_NE(slot, nullptr);
    WatchFires watch(slot, false);
    p.send("abc");
    p.send("X", MSG_OOB);
    p.send("def");
    ASSERT_TRUE(p.holds(6));
    p.conn.set_read_deadline(sgcl::clock::now() + 30s);   // the hang net only
    auto ready = readable(p.conn).wait();
    p.conn.set_read_deadline(time_point());
    ASSERT_TRUE(ready);
    EXPECT_EQ(watched_steps.load(), 1);
    auto r = read_by(Form::frameless, p.conn, buf);
    ASSERT_TRUE(r);
    ASSERT_EQ(text(span<const byte>(buf.data(), buf.size()), *r), "abc");   // stopped at the mark
    sgcl_test::RecvCount count(&impl_of(p.conn));
    ASSERT_TRUE(count.hooked());
    p.conn.set_read_deadline(sgcl::clock::now() + std::chrono::milliseconds(50));
    r = read_by(Form::frameless, p.conn, buf);   // one read: its skipped try and its readiness wait
    p.conn.set_read_deadline(time_point());
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_timeout());
    EXPECT_EQ(count.calls(), 0);
    std::printf("urgent mark, the reactor's step before the prepare: the read after the mark waited to its deadline with %ld recv calls\n", count.calls());
    r = read_by(Form::frameless, p.conn, buf);   // a try now
    ASSERT_TRUE(r);
    EXPECT_EQ(text(span<const byte>(buf.data(), buf.size()), *r), "def");
    EXPECT_EQ(count.calls(), 1);
    EXPECT_EQ(watched_steps.load(), 1);   // no step after the registration's
}

// The second order: every step of the bytes' events comes after the first
// read's prepare. The number is registered (primed) before the bytes, and
// every step of their events is held at its start until the first read has
// read up to the mark, so its prepare drops nothing and the steps set the
// slot's Ready after it (at least one: the bytes came to a registered
// number). The read after the mark is then answered at once, and its one
// recv reads the bytes after the mark
TEST(NetShortRead_Tests, APeersUrgentMarkUnderALateEventStep) {
    TcpPair p(true);
    sgcl::vector<byte> buf(64);
    p.prime();
    PollSlot* slot = slot_of(p.conn);
    ASSERT_NE(slot, nullptr);
    WatchFires watch(slot, true);
    p.send("abc");
    p.send("X", MSG_OOB);
    p.send("def");
    ASSERT_TRUE(p.holds(6));
    auto r = read_by(Form::frameless, p.conn, buf);
    ASSERT_TRUE(r);
    ASSERT_EQ(text(span<const byte>(buf.data(), buf.size()), *r), "abc");   // stopped at the mark
    hold_fires = false;   // the steps go on, after the prepare
    sgcl_test::RecvCount count(&impl_of(p.conn));
    ASSERT_TRUE(count.hooked());
    p.conn.set_read_deadline(sgcl::clock::now() + 30s);   // the hang net only
    r = read_by(Form::frameless, p.conn, buf);   // one read: its skipped try and its readiness wait
    p.conn.set_read_deadline(time_point());
    ASSERT_TRUE(r) << std::string(r.error().message().as_string_view());
    EXPECT_EQ(text(span<const byte>(buf.data(), buf.size()), *r), "def");
    EXPECT_EQ(count.calls(), 1);
    EXPECT_GE(watched_steps.load(), 1);
    std::printf("urgent mark, the reactor's step after the prepare: the read after the mark was answered at once, %ld recv call, %d step(s) held\n", count.calls(), watched_steps.load());
}

// A unix socket never marks: its read stops short at a record of
// descriptors too (unix(7)), so with the switch on the read after a short
// one still tries
TEST(NetShortRead_Tests, AUnixSocketNeverMarks) {
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sr-").value().str();
    {
        auto l = net::unix_domain::listen(sgcl::string(dir + "/s")).value();
        auto a = net::unix_domain::connect(sgcl::string(dir + "/s")).value();
        auto b = l.accept().value();
        impl_of(b).set_wait_after_short_read(true);
        sgcl_test::RecvCount count(&impl_of(b));
        ASSERT_TRUE(count.hooked());
        ASSERT_TRUE(a.write(sgcl::string("abc")));
        sgcl::vector<byte> buf(64);
        auto r = read_by(Form::frameless, b, buf);
        ASSERT_TRUE(r);
        ASSERT_EQ(*r, 3u);
        const long before = count.calls();
        bool slow = false;
        auto t = impl_of(b).try_read(span<byte>(buf.data(), buf.size()), slow);
        ASSERT_TRUE(t);
        EXPECT_FALSE(*t);
        EXPECT_EQ(count.calls(), before + 1);   // tried
        (void)a.close();
        (void)b.close();
        (void)l.close();
    }
    std::filesystem::remove_all(dir);
}

namespace {
    std::string slurp(const std::string& path) {
        std::ifstream f(path, std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        return ss.str();
    }

    std::string testdata(const char* name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    struct TlsPair {
        net::connection client;
        net::connection server;
        int server_fd = -1;   // the server's socket under its TLS
    };

    TlsPair tls_pair() {
        auto l = net::tcp::listen("127.0.0.1:0");
        EXPECT_TRUE(l.has_value());
        net::tls::config scfg;
        scfg.identities = {net::tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
        net::connection accepted;
        int fd = -1;
        std::thread t([&] {
            auto a = l->accept();
            if (!a) {
                return;
            }
            fd = a->fd();
            auto s = net::tls::server(*a, scfg);
            if (s) {
                accepted = *s;
            }
        });
        net::tls::config ccfg;
        ccfg.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        ccfg.server_name = sgcl::string("localhost");
        auto c = net::tls::connect(sgcl::string("127.0.0.1:" + std::to_string(l->local_endpoint().port())), ccfg);
        t.join();
        (void)l->close();
        EXPECT_TRUE(c.has_value());
        return TlsPair{c ? *c : net::connection(), accepted, fd};
    }
}

// TLS: the switch reaches the transport; the plaintext a record left and a
// whole record already read are given first, whatever the transport's mark
// says; an exchange costs one recv of the transport
TEST(NetShortRead_Tests, TlsGivesWhatItHoldsFirstAndAnExchangeCostsOneRecv) {
    auto p = tls_pair();
    ASSERT_TRUE(p.client && p.server);
    auto& impl = impl_of(p.server);
    impl.set_wait_after_short_read(true);
    EXPECT_TRUE(impl.wait_after_short_read());
    const int fd = p.server_fd;
    auto holds = [&](int n) {
        return eventually([&] {
            int have = 0;
            return ::ioctl(fd, FIONREAD, &have) == 0 && have >= n;
        });
    };
    // one record of 8 bytes, read 4 at a time: the transport's read was short, the rest is TLS's
    ASSERT_TRUE(p.client.write(sgcl::string("abcdefgh")));
    sgcl::vector<byte> four(4);
    std::string got;
    while (got.size() < 8) {
        auto r = read_by(Form::frameless, p.server, four);
        ASSERT_TRUE(r);
        ASSERT_GT(*r, 0u);
        got += text(span<const byte>(four.data(), four.size()), *r);
    }
    EXPECT_EQ(got, "abcdefgh");
    // two records in the socket before the read: the second one whole in the framer after the first is given
    ASSERT_TRUE(p.client.write(sgcl::string("1111")));
    ASSERT_TRUE(p.client.write(sgcl::string("2222")));
    ASSERT_TRUE(holds(2 * (5 + 4 + 1 + 16)));   // two TLS 1.3 records of four bytes (header, text, type, tag)
    sgcl::vector<byte> buf(64);
    got.clear();
    while (got.size() < 8) {
        auto r = read_by(Form::frameless, p.server, buf);
        ASSERT_TRUE(r);
        ASSERT_GT(*r, 0u);
        got += text(span<const byte>(buf.data(), buf.size()), *r);
    }
    EXPECT_EQ(got, "11112222");
    // exchanges: one recv of the transport each (the server's transport is the connection from the client's port)
    sgcl_test::RecvCount count(p.client.local_endpoint().port());
    ASSERT_TRUE(count.hooked());
    constexpr int N = 100;
    std::atomic<int> right = 0;
    std::thread asking([&] {
        const net::connection& c = p.client;
        sgcl::vector<byte> b(8);
        for (int i = 0; i < N; ++i) {
            char req[9];
            std::snprintf(req, sizeof req, "t%07d", i);
            if (!c.write(span<const byte>(reinterpret_cast<const byte*>(req), 8))) {
                return;
            }
            auto r = c.read_full(span<byte>(b.data(), b.size()));
            if (!r || *r != 8) {
                return;
            }
            right += std::string(reinterpret_cast<const char*>(b.data()), 8) == std::string(req, 8);
        }
    });
    for (int i = 0; i < N; ++i) {
        size_t have = 0;
        while (have < 8) {
            auto r = read_by(Form::frameless, p.server, buf);
            ASSERT_TRUE(r);
            ASSERT_GT(*r, 0u);
            ASSERT_TRUE(p.server.write(span<const byte>(buf.data(), *r)));
            have += *r;
        }
    }
    asking.join();
    EXPECT_EQ(right.load(), N);
    EXPECT_LE(count.would_wait(), 2);   // the first exchange's try, and one a ticket's read may leave
    EXPECT_LE(count.calls(), count.reads() + 2);
    (void)p.client.close();
    (void)p.server.close();
}

// Many at once (DESIGN 1122): twice the cores' connections with the switch
// on, a task each asking and reading its answers the frameless way, as
// many plain threads answering; every fourth connection closed by another
// task part way. Every answer back and right, every closed one ends closed,
// the others at the peer's end
TEST(NetShortRead_Tests, ManyConnectionsReadAndCloseAtOnce) {
    const int K = int(std::max(16u, 2 * std::thread::hardware_concurrency()));
    constexpr int M = 200;
    // the library's ends in a library vector (a connection lives on a stack or in managed memory, RULES 3.1),
    // the peers' plain sockets beside them
    sgcl::vector<net::connection> conns;
    std::vector<int> fds;
    for (int i = 0; i < K; ++i) {
        TcpPair p;
        conns.push_back(p.conn);
        fds.push_back(std::exchange(p.peer, -1));
        p.conn = net::connection();   // the pair's destructor closes nothing of it
    }
    std::vector<std::thread> peers;
    for (int i = 0; i < K; ++i) {
        peers.emplace_back([fd = fds[i]] {
            char b[8];
            for (;;) {
                size_t got = 0;
                while (got < sizeof b) {
                    ssize_t n = ::recv(fd, b + got, sizeof b - got, 0);
                    if (n <= 0) {
                        ::shutdown(fd, SHUT_WR);
                        return;
                    }
                    got += size_t(n);
                }
                if (::send(fd, b, sizeof b, 0) != ssize_t(sizeof b)) {
                    return;
                }
            }
        });
    }
    std::atomic<long> answered = 0;
    auto asker = [](net::connection c, bool closed_part_way, std::atomic<long>* answered) -> async::task<int> {
        sgcl::vector<byte> buf(64);
        for (int i = 0; i < M; ++i) {
            char req[9];
            std::snprintf(req, sizeof req, "m%07d", i);
            if (!co_await c.async_write(sgcl::string(std::string(req, 8)))) {
                co_return closed_part_way ? 1 : -1;
            }
            std::string answer;
            while (answer.size() < 8) {
                auto r = co_await frameless_read(c, buf.as_slice());
                if (!r) {
                    co_return closed_part_way && r.error().is_closed() ? 1 : -2;
                }
                if (*r == 0) {
                    co_return -3;
                }
                answer += std::string(reinterpret_cast<const char*>(buf.data()), *r);
            }
            if (answer != std::string(req, 8)) {
                co_return -4;
            }
            answered->fetch_add(1);
        }
        co_return closed_part_way ? 2 : 0;   // a closed one may have ended its exchanges first
    };
    std::vector<async::task<int>> tasks;
    for (int i = 0; i < K; ++i) {
        tasks.push_back(async::spawn(asker(conns[i], i % 4 == 0, &answered)));
    }
    ASSERT_TRUE(eventually([&] { return answered.load() >= long(K) * M / 8; }));
    std::vector<async::task<expected<void, io::error>>> closing;
    for (int i = 0; i < K; i += 4) {
        closing.push_back(async::spawn([](net::connection c) -> async::task<expected<void, io::error>> {
            co_return co_await c.async_close();
        }(conns[i])));
    }
    for (auto& t : closing) {
        (void)t.wait();
    }
    for (int i = 0; i < K; ++i) {
        int r = tasks[i].wait();
        if (i % 4 == 0) {
            EXPECT_TRUE(r == 1 || r == 2) << i << ": " << r;
        } else {
            EXPECT_EQ(r, 0) << i;
        }
    }
    for (int i = 0; i < K; ++i) {
        (void)conns[i].close();
        ::shutdown(fds[i], SHUT_RDWR);
    }
    for (auto& t : peers) {
        t.join();
    }
    for (int fd : fds) {
        ::close(fd);
    }
}
