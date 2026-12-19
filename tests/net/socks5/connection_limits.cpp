//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::socks5::server's limits on the clients served at once (DESIGN 1098):
// max_connections (1000 by default) and max_connections_per_address (100 by
// default), checked once as a client is accepted, the limit first, then
// the client's address; a client past either closed at once, before any
// byte of a reply. A client is the connection's remote address without its
// port: 127.0.0.1 and ::1 are two clients (the loopback of this machine has
// no 127.0.0.2, and a test does not bind one), the server serving a
// listener of each. The handshake is written by hand (RFC 1928 §3): the
// greeting with no authentication; a client served reads the method
// reply 05 00, a refused one the end of the connection.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <tests/net/socks5_server.h>
#include <tests/net/hook_throw.h>
#include <src/net/socks5_server_state.h>
#include <sgcl/io/file.h>
#include <sgcl/io/path.h>
#include <sgcl/async/timeout.h>
#include <sgcl/net/net.h>
#include <sgcl/net/socks5.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <string>

using namespace sgcl;
using namespace std::chrono_literals;
using sgcl_test::EchoServer;

namespace {
    enum class Answer {
        served,    // the method reply, 05 00
        closed,    // the end of the connection (or its reset) before any byte of a reply
        other      // anything else: a reply of another kind, or no answer within the net
    };

    // The greeting written (VER 5, one method: no authentication) and the
    // server's answer read; the deadline of 30 s a net for a server that
    // never answers (RULES, tests under load), not a measure
    Answer greet(const net::connection& c) {
        c.set_deadline(sgcl::clock::now() + 30s);
        (void)c.write(sgcl::string(std::string("\x05\x01\x00", 3)));   // a refused client's write may fail: its answer is read below
        vector<byte> two(2);
        auto r = c.read_full(two.as_slice());
        if (!r) {
            return r.error().is_timeout() ? Answer::other : Answer::closed;
        }
        if (*r == 0) {
            return Answer::closed;
        }
        return *r == 2 && uint8_t(two[0]) == 5 && uint8_t(two[1]) == 0 ? Answer::served : Answer::other;
    }

    net::connection connect_to(const sgcl::string& at) {
        auto c = net::tcp::connect(at);
        EXPECT_TRUE(c) << at.as_string_view();
        return c ? *c : net::connection();
    }

    // A server on 127.0.0.1 and ::1 for as long as the object lives; its
    // fields set by the test before start(). The handshake's timeout is
    // ten minutes, so that a client waiting in it is not ended by the
    // timeout under load while the test counts it
    struct Running {
        net::socks5::server srv;
        net::listener l4;
        net::listener l6;
        async::task<expected<void, io::error>> serving4;
        async::task<expected<void, io::error>> serving6;
        bool started = false;

        Running() {
            srv.allow_anonymous = true;   // open: a test of the places, not of who is served (DESIGN 1465)
            srv.timeout = 10min;
        }

        void start() {
            l4 = net::tcp::listen("127.0.0.1:0").value();
            l6 = net::tcp::listen("[::1]:0").value();
            serving4 = async::spawn(srv.async_serve(l4));
            serving6 = async::spawn(srv.async_serve(l6));
            started = true;
        }

        sgcl::string at4() const {
            return l4.local_endpoint().to_string();
        }

        sgcl::string at6() const {
            return l6.local_endpoint().to_string();
        }

        // Every listener and connection closed, and every client's work
        // ended: the shutdown after the close waits for them (pitfall 17)
        void stop() {
            if (started) {
                started = false;
                srv.close();
                (void)serving4.wait();
                (void)serving6.wait();
                srv.shutdown();
            }
        }

        ~Running() {
            stop();
        }
    };

    // The places an address holds in the server's table, and the table's rows
    size_t places(const net::socks5::server& s, const net::ip_address& a) {
        auto& impl = net::detail::Socks5ServerAccess::impl(s);
        std::lock_guard g(impl->lock);
        auto at = impl->addresses.rows.find(a);
        return at == impl->addresses.rows.end() ? 0 : at->second;
    }

    size_t rows(const net::socks5::server& s) {
        auto& impl = net::detail::Socks5ServerAccess::impl(s);
        std::lock_guard g(impl->lock);
        return impl->addresses.size();
    }
}

// The limits by default: 1000 clients at once, 100 of one address; zero
// is none for both
TEST(Socks5ServerLimits, TheLimitsByDefault) {
    net::socks5::server s;
    EXPECT_EQ(s.max_connections, 1000u);
    EXPECT_EQ(s.max_connections_per_address, 100u);
    EXPECT_FALSE(s.allow_anonymous);   // DESIGN 1465
    const net::socks5::server copy = s;   // a copy has the same fields
    EXPECT_EQ(copy.max_connections, 1000u);
    EXPECT_EQ(copy.max_connections_per_address, 100u);
    EXPECT_EQ(s.connections(), 0u);
    EXPECT_EQ(rows(s), 0u);
}

// At the limit: three served at once, the fourth closed at once and never
// counted; once one of the three ends, its slot is taken again
TEST(Socks5ServerLimits, AClientPastMaxConnectionsIsClosedAtOnce) {
    Running r;
    r.srv.max_connections = 3;
    r.start();
    net::connection a = connect_to(r.at4());
    net::connection b = connect_to(r.at4());
    net::connection c = connect_to(r.at6());
    EXPECT_EQ(greet(a), Answer::served);
    EXPECT_EQ(greet(b), Answer::served);
    EXPECT_EQ(greet(c), Answer::served);
    EXPECT_EQ(r.srv.connections(), 3u);
    net::connection d = connect_to(r.at6());   // another address: the limit is the server's
    EXPECT_EQ(greet(d), Answer::closed);
    EXPECT_EQ(r.srv.connections(), 3u);
    EXPECT_EQ(places(r.srv, net::ip_address::loopback_v4()), 2u);   // the limit first: the refused client took no place
    EXPECT_EQ(places(r.srv, net::ip_address::loopback_v6()), 1u);
    (void)a.close();
    EXPECT_TRUE(test_wait::eventually([&] { return r.srv.connections() == 2; }));
    EXPECT_EQ(places(r.srv, net::ip_address::loopback_v4()), 1u);
    net::connection e = connect_to(r.at4());
    EXPECT_EQ(greet(e), Answer::served);
    EXPECT_EQ(r.srv.connections(), 3u);
    (void)b.close();
    (void)c.close();
    (void)d.close();
    (void)e.close();
    r.stop();
    EXPECT_EQ(r.srv.connections(), 0u);
    EXPECT_EQ(rows(r.srv), 0u);
}

// The share of one address: two of 127.0.0.1 served, the third closed at
// once while the server's count stays two; ::1, another client, served;
// once one of the two ends, its place is given back and the address served
// again
TEST(Socks5ServerLimits, AClientPastItsAddressesShareIsClosedAtOnce) {
    Running r;
    r.srv.max_connections_per_address = 2;
    r.start();
    net::connection a = connect_to(r.at4());
    net::connection b = connect_to(r.at4());
    EXPECT_EQ(greet(a), Answer::served);
    EXPECT_EQ(greet(b), Answer::served);
    net::connection c = connect_to(r.at4());
    EXPECT_EQ(greet(c), Answer::closed);
    EXPECT_EQ(r.srv.connections(), 2u);
    EXPECT_EQ(places(r.srv, net::ip_address::loopback_v4()), 2u);
    net::connection other = connect_to(r.at6());
    EXPECT_EQ(greet(other), Answer::served);
    EXPECT_EQ(r.srv.connections(), 3u);
    EXPECT_EQ(rows(r.srv), 2u);
    (void)a.close();
    // one wait on both: the place is given back before the count (src/net/socks5_server.cpp, socks5_serve_one)
    EXPECT_TRUE(test_wait::eventually([&] { return places(r.srv, net::ip_address::loopback_v4()) == 1 && r.srv.connections() == 2; }));
    net::connection d = connect_to(r.at4());
    EXPECT_EQ(greet(d), Answer::served);
    EXPECT_EQ(places(r.srv, net::ip_address::loopback_v4()), 2u);
    (void)b.close();
    (void)c.close();
    (void)d.close();
    (void)other.close();
    r.stop();
    EXPECT_EQ(rows(r.srv), 0u);
}

// The default share: the 101st client of one address closed at once,
// another address served; zero is no share: 101 of one address served
TEST(Socks5ServerLimits, TheShareByDefaultAndZeroForNone) {
    {
        Running r;
        r.start();
        vector<net::connection> held;
        for (int i = 0; i < 100; ++i) {
            held.push_back(connect_to(r.at4()));
            ASSERT_EQ(greet(held.back()), Answer::served) << i;
        }
        net::connection past = connect_to(r.at4());
        EXPECT_EQ(greet(past), Answer::closed);
        net::connection other = connect_to(r.at6());
        EXPECT_EQ(greet(other), Answer::served);
        EXPECT_EQ(r.srv.connections(), 101u);
        EXPECT_EQ(places(r.srv, net::ip_address::loopback_v4()), 100u);
        for (auto& c : held) {
            (void)c.close();
        }
        (void)past.close();
        (void)other.close();
    }
    {
        Running r;
        r.srv.max_connections_per_address = 0;
        r.start();
        vector<net::connection> held;
        for (int i = 0; i < 101; ++i) {
            held.push_back(connect_to(r.at4()));
            ASSERT_EQ(greet(held.back()), Answer::served) << i;
        }
        EXPECT_EQ(r.srv.connections(), 101u);
        EXPECT_EQ(rows(r.srv), 0u);   // nothing counted with no share
        for (auto& c : held) {
            (void)c.close();
        }
    }
}

// The default limit of the server: with the share lifted, 1000 clients of
// one address served at once and the 1001st closed at once
TEST(Socks5ServerLimits, TheLimitByDefault) {
    Running r;
    r.srv.max_connections_per_address = 0;
    r.start();
    vector<net::connection> held;
    for (int i = 0; i < 1000; ++i) {
        held.push_back(connect_to(r.at4()));
        ASSERT_EQ(greet(held.back()), Answer::served) << i;
    }
    net::connection past = connect_to(r.at6());
    EXPECT_EQ(greet(past), Answer::closed);
    EXPECT_EQ(r.srv.connections(), 1000u);
    for (auto& c : held) {
        (void)c.close();
    }
    (void)past.close();
}

// A place is given back on every way a client ends: a greeting that breaks
// RFC 1928, the end of a relay, close() of the server (with the handshake's
// timeout of ten minutes, which none of them waits for), the handshake's
// timeout (a server of its own, whose timeout is the only end of its
// client). A share of one: each next client of the address is served only
// once the one before has given its place back
TEST(Socks5ServerLimits, APlaceIsGivenBackOnEveryWayOut) {
    auto echo = EchoServer::start();
    Running r;
    r.srv.max_connections_per_address = 1;
    r.start();
    // a greeting of another version: ended by the server
    {
        net::connection c = connect_to(r.at4());
        c.set_deadline(sgcl::clock::now() + 30s);
        ASSERT_TRUE(c.write(sgcl::string(std::string("\x04\x01\x00", 3))));
        vector<byte> one(1);
        auto e = c.read_full(one.as_slice());
        EXPECT_TRUE(!e || *e == 0);   // ended without a reply
        EXPECT_TRUE(test_wait::eventually([&] { return rows(r.srv) == 0 && r.srv.connections() == 0; }));
        (void)c.close();
    }
    // a relay to its end
    {
        auto c = net::socks5::connect(r.at4(), echo->listener.local_endpoint().to_string());
        ASSERT_TRUE(c) << c.error().message().as_string_view();
        EXPECT_EQ(places(r.srv, net::ip_address::loopback_v4()), 1u);
        (void)c->close();
        EXPECT_TRUE(test_wait::eventually([&] { return rows(r.srv) == 0 && r.srv.connections() == 0; }));
    }
    // close() of the server with a client in its handshake
    net::connection last = connect_to(r.at4());
    EXPECT_EQ(greet(last), Answer::served);
    EXPECT_EQ(places(r.srv, net::ip_address::loopback_v4()), 1u);
    r.stop();
    EXPECT_EQ(rows(r.srv), 0u);
    EXPECT_EQ(r.srv.connections(), 0u);
    (void)last.close();
    // a client that sends nothing: ended by the handshake's timeout, its end
    // read by the client (the 30 s deadline a net, not a measure)
    {
        Running t;
        t.srv.max_connections_per_address = 1;
        t.srv.timeout = 300ms;
        t.start();
        net::connection c = connect_to(t.at4());
        c.set_deadline(sgcl::clock::now() + 30s);
        vector<byte> one(1);
        auto e = c.read_full(one.as_slice());
        EXPECT_TRUE(e ? *e == 0 : !e.error().is_timeout());   // the server's end, not the net's
        EXPECT_TRUE(test_wait::eventually([&] { return rows(t.srv) == 0 && t.srv.connections() == 0; }));   // the place back: no client greeted after it, which would race the 300 ms
        (void)c.close();
    }
}

namespace {
    using hook_throw::kind;

    // RFC 1928 §3 with method 2 (username and password) and RFC 1929's
    // request for `user`: the server's status byte, or -1 for the end of
    // the connection before it
    int login(const net::connection& c, const std::string& user) {
        c.set_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
        if (!c.write(sgcl::string(std::string("\x05\x01\x02", 3)))) {
            return -1;
        }
        vector<byte> two(2);
        auto m = c.read_full(two.as_slice());
        if (!m || *m != 2 || uint8_t(two[1]) != 2) {
            return -1;
        }
        std::string req = std::string("\x01", 1) + char(user.size()) + user + std::string("\x01p", 2);
        (void)c.write(sgcl::string(req));
        auto r = c.read_full(two.as_slice());
        if (!r || *r != 2 || uint8_t(two[0]) != 1) {
            return -1;
        }
        return uint8_t(two[1]);
    }

    // After a status the server ends the connection: the end (or a reset)
    // read, not the net's timeout
    bool ended(const net::connection& c) {
        c.set_deadline(sgcl::clock::now() + 30s);
        vector<byte> one(1);
        auto e = c.read_full(one.as_slice());
        return e ? *e == 0 : !e.error().is_timeout();
    }

    // A CONNECT to "host:port" by name (ATYP 3) after the greeting without
    // authentication: the REP byte of the reply, or -1 for the end before it
    int connect_request(const net::connection& c, const std::string& host, uint16_t port) {
        c.set_deadline(sgcl::clock::now() + 30s);
        if (!c.write(sgcl::string(std::string("\x05\x01\x00", 3)))) {
            return -1;
        }
        vector<byte> two(2);
        auto m = c.read_full(two.as_slice());
        if (!m || *m != 2 || uint8_t(two[1]) != 0) {
            return -1;
        }
        std::string req = std::string("\x05\x01\x00\x03", 4) + char(host.size()) + host + char(port >> 8) + char(port & 0xff);
        (void)c.write(sgcl::string(req));
        vector<byte> head(4);
        auto r = c.read_full(head.as_slice());
        if (!r || *r != 4 || uint8_t(head[0]) != 5) {
            return -1;
        }
        const int rep = uint8_t(head[1]);
        const size_t rest = uint8_t(head[3]) == 1 ? 6 : uint8_t(head[3]) == 4 ? 18 : 0;   // BND.ADDR and BND.PORT
        if (rest) {
            vector<byte> tail(rest);
            (void)c.read_full(tail.as_slice());
        }
        c.set_deadline(time_point());
        return rep;
    }

    // Text sent through a relay and read back from the echo server
    std::string relayed(const net::connection& c, const std::string& text) {
        c.set_deadline(sgcl::clock::now() + 30s);
        if (!c.write(sgcl::string(text))) {
            return "";
        }
        vector<byte> got(text.size());
        auto r = c.read_full(got.as_slice());
        return r && *r == text.size() ? std::string(reinterpret_cast<const char*>(got.data()), got.size()) : std::string();
    }
}

// authenticate throwing, both kinds, more clients than the server's limit
// and the address's share (1): each client reads RFC 1929's failure status
// and the end, its places are given back (the next one is served), on_error
// is told once a client, and a client the hook takes is then served;
// on_unhandled hears nothing and shutdown() returns. Before, the exception
// went on to on_unhandled (DESIGN 1098), whose default handler ends the
// process (DESIGN 1244)
TEST(Socks5ServerLimits, AThrowingAuthenticateEndsThatClientAlone) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    net::socks5::server srv;
    srv.timeout = 10min;
    srv.max_connections = 1;
    srv.max_connections_per_address = 1;
    srv.on_error = hook_throw::sink(log);
    srv.authenticate = [](const string& user, string_view) -> bool {
        if (user.as_string_view() == "boom0") {
            hook_throw::raise(kind::standard);
        }
        if (user.as_string_view() == "boom1") {
            hook_throw::raise(kind::other);
        }
        return true;
    };
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto serving = async::spawn(srv.async_serve(l));
    const sgcl::string at = l.local_endpoint().to_string();
    for (int i = 0; i < 4; ++i) {
        net::connection c = connect_to(at);
        EXPECT_EQ(login(c, i % 2 == 0 ? "boom0" : "boom1"), 1) << i;   // the status of a failed authentication
        EXPECT_TRUE(ended(c)) << i;
        (void)c.close();
        ASSERT_TRUE(test_wait::eventually([&] { return log->size() == size_t(i + 1) && rows(srv) == 0 && srv.connections() == 0; })) << i;
        EXPECT_TRUE(hook_throw::told(log->at(size_t(i)), hook_throw::kinds[i % 2])) << log->at(size_t(i));
        EXPECT_NE(log->at(size_t(i)).find(": authenticate threw"), std::string::npos) << log->at(size_t(i));
    }
    {
        net::connection good = connect_to(at);
        EXPECT_EQ(login(good, "u"), 0);   // served: authenticated
        (void)good.close();
    }
    srv.close();
    (void)serving.wait();
    // shutdown() waits for every client's running mark: a net of 30 s
    auto shut = async::with_timeout(srv.async_shutdown(), 30s).wait();
    EXPECT_TRUE(shut.has_value());
    EXPECT_EQ(log->size(), 4u);
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}

// allow, dial and allow_address (asked by the library's dial) throwing on a
// CONNECT, both kinds: that client reads REP 1, a general failure (REP 2 is
// a refusal by the ruleset), on_error is told once, and the next client's
// CONNECT is relayed to an echo server. Before, each exception went on to
// on_unhandled (DESIGN 1098, 1244)
TEST(Socks5ServerLimits, AThrowingRequestHookAnswersAGeneralFailure) {
    hook_throw::CountUnhandled unhandled;
    auto echo = EchoServer::start();
    const uint16_t echo_port = echo->port();
    enum class hook { allow, dial, allow_address };
    for (hook h : {hook::allow, hook::dial, hook::allow_address}) {
        tracked_ptr log = make_tracked<hook_throw::Log>();
        net::socks5::server srv;
        srv.allow_anonymous = true;   // open: a test of the places, not of who is served (DESIGN 1465)
        srv.timeout = 10min;
        srv.max_connections = 1;
        srv.on_error = hook_throw::sink(log);
        // the target "boom0" throws a std::exception, "boom1" an int; a
        // name is resolved by the library's dial only for allow_address,
        // which sees the address: there a port of 9 or 10 says it
        if (h == hook::allow) {
            srv.allow = [](const net::endpoint&, const string& target) -> bool {
                if (target.as_string_view().starts_with("boom0")) {
                    hook_throw::raise(kind::standard);
                }
                if (target.as_string_view().starts_with("boom1")) {
                    hook_throw::raise(kind::other);
                }
                return true;
            };
        } else if (h == hook::dial) {
            srv.dial = [](string target, async::stop_token) -> async::task<expected<net::connection, io::error>> {
                if (target.as_string_view().starts_with("boom0")) {
                    hook_throw::raise(kind::standard);
                }
                if (target.as_string_view().starts_with("boom1")) {
                    hook_throw::raise(kind::other);
                }
                return net::tcp::async_connect(target);
            };
        } else {
            srv.allow_address = [](const net::endpoint& to) -> bool {
                if (to.port() == 9) {
                    hook_throw::raise(kind::standard);
                }
                if (to.port() == 10) {
                    hook_throw::raise(kind::other);
                }
                return true;
            };
        }
        auto l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(srv.async_serve(l));
        const sgcl::string at = l.local_endpoint().to_string();
        for (int i = 0; i < 2; ++i) {
            net::connection c = connect_to(at);
            if (h == hook::allow_address) {
                EXPECT_EQ(connect_request(c, "127.0.0.1", uint16_t(9 + i)), 1) << int(h) << " " << i;
            } else {
                EXPECT_EQ(connect_request(c, i == 0 ? "boom0" : "boom1", 80), 1) << int(h) << " " << i;
            }
            (void)c.close();
            ASSERT_TRUE(test_wait::eventually([&] { return log->size() == size_t(i + 1) && srv.connections() == 0; })) << int(h) << " " << i;
            EXPECT_TRUE(hook_throw::told(log->at(size_t(i)), hook_throw::kinds[i])) << log->at(size_t(i));
        }
        const char* name = h == hook::allow ? ": allow threw" : h == hook::dial ? ": dial threw" : ": allow_address threw";
        EXPECT_NE(log->at(0).find(name), std::string::npos) << log->at(0);
        {
            net::connection good = connect_to(at);
            ASSERT_EQ(connect_request(good, "127.0.0.1", echo_port), 0) << int(h);
            EXPECT_EQ(relayed(good, "after the throws"), "after the throws") << int(h);
            (void)good.close();
        }
        srv.close();
        (void)serving.wait();
        auto shut = async::with_timeout(srv.async_shutdown(), 30s).wait();
        EXPECT_TRUE(shut.has_value());
        EXPECT_EQ(log->size(), 2u) << int(h);
    }
    echo->close();
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}

// A client without an IP address (a unix socket's) counts in no address:
// two of them served with a share of one, the table empty
TEST(Socks5ServerLimits, AUnixSocketCountsInNoAddress) {
    auto dir = io::make_temp_dir("/tmp", "u");   // a socket's path is at most 103 bytes on macOS
    ASSERT_TRUE(dir);
    auto removed = sgcl_test::TempDir::adopt(dir->str());   // on every outcome
    const sgcl::string path = io::path::join(*dir, "s");
    net::socks5::server srv;
    srv.allow_anonymous = true;   // open: a test of the places, not of who is served (DESIGN 1465)
    srv.timeout = 10min;
    srv.max_connections_per_address = 1;
    auto l = net::unix_domain::listen(path);
    ASSERT_TRUE(l) << l.error().message().as_string_view();
    auto serving = async::spawn(srv.async_serve(*l));
    {
        auto ca = net::unix_domain::connect(path);
        auto cb = net::unix_domain::connect(path);
        ASSERT_TRUE(ca);
        ASSERT_TRUE(cb);
        EXPECT_EQ(greet(*ca), Answer::served);
        EXPECT_EQ(greet(*cb), Answer::served);
        EXPECT_EQ(srv.connections(), 2u);
        EXPECT_EQ(rows(srv), 0u);
        (void)ca->close();
        (void)cb->close();
    }
    srv.close();
    (void)serving.wait();
    srv.shutdown();
    EXPECT_EQ(srv.connections(), 0u);
}
