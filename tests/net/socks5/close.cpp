//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// socks5::server::close(), as its page says: at once, every listener and
// connection closed, the relays ended, the connections out included
// (DESIGN 1479). A tunnel whose client is done (half-closed, or gone) waits
// on its target alone: its other way's pump reads the target, which closing
// the client does not wake, so before the fix such a relay to a silent
// target outlived close() until idle_timeout, and shutdown() after it waited
// as long (seen in package 1465: 600 s, the default limit). A dial in
// progress ends at close() too. The signal is the relay's own end: the
// clients served (connections()) back to zero, and shutdown() returning.
// shutdown() is not close(): a CONNECT whose dial ends, or a BIND whose
// peer comes, while a shutdown() waits gets its reply and its relay (round
// 1: the round before cut them with no reply). close() throws nothing, also
// where the workers cannot start (its page; DESIGN 1130)
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/refused_start.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/net/socks5.h>
#include <src/net/socks5_server_state.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <string>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    // A server on 127.0.0.1, open to the test's own clients (who is served
    // is not this test's, DESIGN 1465). Its idle limit, 60 s, stands above
    // the hang net of test_wait (30 s): on the code before the fix a relay
    // to a silent target ends at the limit, after the check has failed, and
    // the run still ends within its cap
    struct Proxy {
        net::socks5::server srv;
        net::listener l;
        async::task<expected<void, io::error>> serving;
        bool started = false;

        Proxy() {
            srv.allow_anonymous = true;   // the test's own clients, on the loopback
            srv.idle_timeout = 60s;
        }

        void start() {
            l = net::tcp::listen("127.0.0.1:0").value();
            serving = async::spawn(srv.async_serve(l));
            started = true;
        }

        ~Proxy() {
            if (started) {
                srv.close();
                (void)serving.wait();
                srv.shutdown();
            }
        }
    };

    const std::string NoAuth("\x05\x01\x00", 3);

    // A CONNECT (cmd 1) or a BIND (cmd 2) of 127.0.0.1:port (RFC 1928 §4)
    std::string request(uint8_t cmd, uint16_t port) {
        return std::string{char(5), char(cmd), char(0), char(1), char(127), char(0), char(0), char(1)} + char(port >> 8) + char(port & 0xFF);
    }

    // n bytes of c, or fewer at its end (a read of 30 s a net, RULES)
    std::string read_n(const net::connection& c, size_t n) {
        c.set_read_deadline(sgcl::clock::now() + 30s);
        std::string got;
        vector<byte> buf(64);
        while (got.size() < n) {
            auto r = c.read(span<byte>(buf.data(), std::min(buf.size(), n - got.size())));
            if (!r || *r == 0) {
                break;
            }
            got.append(reinterpret_cast<const char*>(buf.data()), *r);
        }
        return got;
    }

    // Whether c ends (a read answers 0) within the net: what a relay's half
    // close looks like from the side it reaches
    bool reads_its_end(const net::connection& c) {
        c.set_read_deadline(sgcl::clock::now() + 30s);
        vector<byte> b(16);
        auto r = c.read(span<byte>(b.data(), b.size()));
        return r && *r == 0;
    }

    // The client done with the tunnel: half-closed, or closed whole
    void end_client(const net::connection& c, bool whole) {
        if (whole) {
            (void)c.close();
        } else {
            (void)c.close_write();
        }
    }

    // The connections the server holds in its list (a client, a connection
    // out): none once every client has ended
    size_t held(const net::socks5::server& s) {
        const auto& impl = net::detail::Socks5ServerAccess::impl(s);
        std::lock_guard<std::mutex> g(impl->lock);
        return impl->conns.size();
    }

    // After close(): the relay ended (no client served) and shutdown()
    // returns, each within the net
    void expect_ended_at_close(Proxy& p) {
        p.srv.close();
        EXPECT_TRUE(test_wait::eventually([&] { return p.srv.connections() == 0; })) << "the relay to the silent side outlived close()";
        auto down = async::spawn(p.srv.async_shutdown());
        EXPECT_TRUE(test_wait::eventually([&] { return down.done(); })) << "shutdown() after close() waits for the relay";
        down.wait();
    }
}

// CONNECT to a target that takes the connection and says nothing; the client
// done sending (half-closed) or gone (closed): the relay's half close reaches
// the target, the relay then waits on the target alone, and close() ends it.
// Before: it ended at idle_timeout (here 60 s; by default 10 min)
TEST(Socks5Close, EndsAConnectsTunnelToASilentTarget) {
    for (bool whole : {false, true}) {
        SCOPED_TRACE(whole ? "the client closed" : "the client half-closed");
        net::listener target = net::tcp::listen("127.0.0.1:0").value();
        Proxy p;
        p.start();
        auto c = net::tcp::connect(p.l.local_endpoint()).value();
        ASSERT_TRUE(c.write(sgcl::string(NoAuth + request(1, target.local_endpoint().port()))));
        const std::string answer = read_n(c, 12);
        ASSERT_EQ(answer.size(), 12u);
        ASSERT_EQ(answer.substr(0, 4), std::string("\x05\x00\x05\x00", 4));   // the method, then the CONNECT made
        auto t = target.accept();   // the connection out, from the target's side
        ASSERT_TRUE(t);
        end_client(c, whole);
        ASSERT_TRUE(reads_its_end(*t));   // the client's way ended: its half close passed on
        EXPECT_EQ(p.srv.connections(), 1u);   // the target's way waits on the target
        expect_ended_at_close(p);
        (void)t->close();
        (void)target.close();
    }
}

// BIND: the peer that comes (the connection the server took for the client)
// says nothing; the client done or gone; close() ends the relay
TEST(Socks5Close, EndsABindsTunnelToASilentPeer) {
    for (bool whole : {false, true}) {
        SCOPED_TRACE(whole ? "the client closed" : "the client half-closed");
        Proxy p;
        p.start();
        auto c = net::tcp::connect(p.l.local_endpoint()).value();
        ASSERT_TRUE(c.write(sgcl::string(NoAuth + request(2, 0))));
        const std::string first = read_n(c, 12);
        ASSERT_EQ(first.size(), 12u);
        ASSERT_EQ(uint8_t(first[3]), 0x00);   // the listener made
        const auto b = reinterpret_cast<const uint8_t*>(first.data()) + 2;   // the first reply, after the method's two bytes
        const net::endpoint listening(net::ip_address::v4(b[4], b[5], b[6], b[7]), uint16_t(b[8] << 8 | b[9]));
        auto peer = net::tcp::connect(listening.to_string()).value();
        const std::string second = read_n(c, 10);
        ASSERT_EQ(second.size(), 10u);
        ASSERT_EQ(uint8_t(second[1]), 0x00);   // the peer taken
        end_client(c, whole);
        ASSERT_TRUE(reads_its_end(peer));
        EXPECT_EQ(p.srv.connections(), 1u);
        expect_ended_at_close(p);
        (void)peer.close();
    }
}

// A CONNECT whose connection out is still being made: close() stops the
// dial's stop token (the program's dial here, waiting on it), and the client
// is let go of. Before: the dial ran on to its own end, bounded by timeout
// alone (here 10 min); the test then lets it go (`release`)
TEST(Socks5Close, StopsADialInProgress) {
    struct Dial {
        std::atomic<bool> entered{false};
        std::atomic<bool> stopped{false};   // ended by its stop token, not by the test's release
        async::stop_source release;
    };
    tracked_ptr<Dial> d = make_tracked<Dial>();
    Proxy p;
    p.srv.timeout = 10min;   // the handshake's and the dial's bound: past the test
    p.srv.dial = [d](sgcl::string, async::stop_token stop) -> async::task<expected<net::connection, io::error>> {
        d->entered.store(true);
        bool by_stop = false;
        co_await async::select(stop.on_stop([&] { by_stop = true; }), d->release.token().on_stop([] {}));
        d->stopped.store(by_stop);
        co_return unexpected(io::error(io::errc::closed, "dial", sgcl::string()));
    };
    p.start();
    auto c = net::tcp::connect(p.l.local_endpoint()).value();
    ASSERT_TRUE(c.write(sgcl::string(NoAuth + request(1, 9))));
    ASSERT_EQ(read_n(c, 2), std::string("\x05\x00", 2));
    ASSERT_TRUE(test_wait::eventually([&] { return d->entered.load(); }));
    p.srv.close();
    EXPECT_TRUE(test_wait::eventually([&] { return d->stopped.load(); })) << "the dial outlived close()";
    d->release.request_stop();   // the code before the fix: the dial let go of here
    EXPECT_TRUE(test_wait::eventually([&] { return p.srv.connections() == 0; }));
    (void)c.close();
}

// A server closed with nothing in flight ends its serve at once, and a
// second close() is harmless (the stop of the dials requested twice)
TEST(Socks5Close, ACloseWithNothingInFlightAndASecondClose) {
    Proxy p;
    p.start();
    p.srv.close();
    p.srv.close();
    EXPECT_TRUE(test_wait::eventually([&] { return p.serving.done(); }));
    EXPECT_EQ(p.srv.connections(), 0u);
}

// A shutdown() while a CONNECT's dial is in progress (the program's dial,
// let go of by the test): the dial ends after the shutdown began, and the
// client gets its reply and its relay, as a shutdown() lets every client in
// progress end by itself. The target reads: the client gone, the relay's
// half close reaches it, it closes, the relay ends and shutdown() returns,
// nothing left in the list. Before (round 0): no reply, the connection out
// closed at once (the reviewer's probe, P1 of the review)
TEST(Socks5Close, AShutdownDuringADialLetsTheConnectFinish) {
    struct Dial {
        std::atomic<bool> entered{false};
        async::stop_source release;
        std::atomic<uint16_t> port{0};
    };
    tracked_ptr<Dial> d = make_tracked<Dial>();
    net::listener target = net::tcp::listen("127.0.0.1:0").value();
    d->port.store(target.local_endpoint().port());
    Proxy p;
    p.srv.timeout = 10min;
    p.srv.dial = [d](sgcl::string, async::stop_token) -> async::task<expected<net::connection, io::error>> {
        d->entered.store(true);
        co_await async::select(d->release.token().on_stop([] {}));
        co_return co_await net::tcp::async_connect(sgcl::string("127.0.0.1:" + std::to_string(d->port.load())));
    };
    p.start();
    auto c = net::tcp::connect(p.l.local_endpoint()).value();
    ASSERT_TRUE(c.write(sgcl::string(NoAuth + request(1, 9))));
    ASSERT_EQ(read_n(c, 2), std::string("\x05\x00", 2));
    ASSERT_TRUE(test_wait::eventually([&] { return d->entered.load(); }));
    auto down = async::spawn(p.srv.async_shutdown());
    ASSERT_TRUE(test_wait::eventually([&] { return p.serving.done(); }));   // the shutdown under way: its listeners closed
    d->release.request_stop();
    const std::string reply = read_n(c, 10);
    ASSERT_EQ(reply.size(), 10u) << "the CONNECT in progress at shutdown() got no reply";
    EXPECT_EQ(uint8_t(reply[1]), 0x00);   // succeeded
    auto t = target.accept();
    ASSERT_TRUE(t);
    EXPECT_FALSE(down.done());   // the relay holds the shutdown
    (void)c.close();
    EXPECT_TRUE(reads_its_end(*t));
    (void)t->close();
    EXPECT_TRUE(test_wait::eventually([&] { return down.done(); })) << "shutdown() did not end with the relay";
    down.wait();
    EXPECT_EQ(p.srv.connections(), 0u);
    EXPECT_EQ(held(p.srv), 0u);
    (void)target.close();
}

// The BIND twin: a shutdown() while a BIND waits for its peer; the peer
// comes after the shutdown began, the client gets its second reply and the
// relay runs to the client's end. Before (round 0): the peer taken and
// closed, no second reply
TEST(Socks5Close, AShutdownDuringABindsWaitLetsThePeerIn) {
    Proxy p;
    p.start();
    auto c = net::tcp::connect(p.l.local_endpoint()).value();
    ASSERT_TRUE(c.write(sgcl::string(NoAuth + request(2, 0))));
    const std::string first = read_n(c, 12);
    ASSERT_EQ(first.size(), 12u);
    ASSERT_EQ(uint8_t(first[3]), 0x00);   // the listener made
    const auto b = reinterpret_cast<const uint8_t*>(first.data()) + 2;
    const net::endpoint listening(net::ip_address::v4(b[4], b[5], b[6], b[7]), uint16_t(b[8] << 8 | b[9]));
    auto down = async::spawn(p.srv.async_shutdown());
    ASSERT_TRUE(test_wait::eventually([&] { return p.serving.done(); }));
    auto peer = net::tcp::connect(listening.to_string()).value();
    const std::string second = read_n(c, 10);
    ASSERT_EQ(second.size(), 10u) << "the BIND in progress at shutdown() got no second reply";
    EXPECT_EQ(uint8_t(second[1]), 0x00);   // the peer taken
    ASSERT_TRUE(peer.write(sgcl::string("ab")));
    EXPECT_EQ(read_n(c, 2), "ab");   // the relay runs
    EXPECT_FALSE(down.done());
    (void)c.close();
    EXPECT_TRUE(reads_its_end(peer));
    (void)peer.close();
    EXPECT_TRUE(test_wait::eventually([&] { return down.done(); })) << "shutdown() did not end with the relay";
    down.wait();
    EXPECT_EQ(held(p.srv), 0u);
}

// A connection out made after close() (a dial that does not look at its
// stop token, let go of after the close): closed at once, the client with
// it, and its entry let go of: nothing stays in the list
TEST(Socks5Close, AConnectionOutMadeAfterCloseLeavesNoEntry) {
    struct Dial {
        std::atomic<bool> entered{false};
        async::stop_source release;
        std::atomic<uint16_t> port{0};
    };
    tracked_ptr<Dial> d = make_tracked<Dial>();
    net::listener target = net::tcp::listen("127.0.0.1:0").value();
    d->port.store(target.local_endpoint().port());
    Proxy p;
    p.srv.timeout = 10min;
    p.srv.dial = [d](sgcl::string, async::stop_token) -> async::task<expected<net::connection, io::error>> {
        d->entered.store(true);
        co_await async::select(d->release.token().on_stop([] {}));
        co_return co_await net::tcp::async_connect(sgcl::string("127.0.0.1:" + std::to_string(d->port.load())));
    };
    p.start();
    auto c = net::tcp::connect(p.l.local_endpoint()).value();
    ASSERT_TRUE(c.write(sgcl::string(NoAuth + request(1, 9))));
    ASSERT_EQ(read_n(c, 2), std::string("\x05\x00", 2));
    ASSERT_TRUE(test_wait::eventually([&] { return d->entered.load(); }));
    p.srv.close();
    d->release.request_stop();
    auto t = target.accept();   // the connection out, made after the close
    ASSERT_TRUE(t);
    EXPECT_TRUE(reads_its_end(*t)) << "the connection out made after close() stayed open";
    EXPECT_TRUE(test_wait::eventually([&] { return p.srv.connections() == 0; }));
    EXPECT_EQ(held(p.srv), 0u);
    EXPECT_EQ(read_n(c, 10), "");   // the client closed with no reply
    (void)t->close();
    (void)c.close();
    (void)target.close();
}

// close() where the workers cannot start (std::thread refused, the
// scheduler's test hook): the wakes of its closes and of the dials' stop
// are queued for the workers' next start, and close() throws nothing, as
// its page says. Before (round 0): the stop was requested first, without
// the quiet wakes, and its wake of the dial threw std::system_error out of
// close()
TEST(Socks5Close, ACloseWhereTheWorkersCannotStartThrowsNothing) {
    {
        struct Dial {
            std::atomic<bool> entered{false};
            std::atomic<bool> stopped{false};
            async::stop_source release;
        };
        tracked_ptr<Dial> d = make_tracked<Dial>();
        Proxy p;
        p.srv.timeout = 10min;
        p.srv.dial = [d](sgcl::string, async::stop_token stop) -> async::task<expected<net::connection, io::error>> {
            d->entered.store(true);
            bool by_stop = false;
            co_await async::select(stop.on_stop([&] { by_stop = true; }), d->release.token().on_stop([] {}));
            d->stopped.store(by_stop);
            co_return unexpected(io::error(io::errc::closed, "dial", sgcl::string()));
        };
        p.start();
        auto c = net::tcp::connect(p.l.local_endpoint()).value();
        ASSERT_TRUE(c.write(sgcl::string(NoAuth + request(1, 9))));
        ASSERT_EQ(read_n(c, 2), std::string("\x05\x00", 2));
        ASSERT_TRUE(test_wait::eventually([&] { return d->entered.load(); }));
        {
            sgcl_test::RefusedStart refused;   // the workers stopped, the dial waiting on its stop token
            EXPECT_NO_THROW(p.srv.close());
            EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the close woke nobody: the case was not reached";
        }
        (void)async::scheduler::workers();   // the next start: the queued wakes run
        EXPECT_TRUE(test_wait::eventually([&] { return d->stopped.load(); })) << "the dial's wake was lost";
        d->release.request_stop();
        EXPECT_TRUE(test_wait::eventually([&] { return p.srv.connections() == 0; }));
        (void)c.close();
    }
    async::scheduler::stop();
}
