//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::http::server's share of one peer address in the connections of a
// serve() (max_connections_per_address, DESIGN 1102; the mail servers'
// shape of DESIGN 1044). A client is the connection's remote address
// without its port. The loopback of this machine has no 127.0.0.2 bound
// by default, so the tests that need two clients name them through a
// listener of the PROXY protocol (proxy_protocol::listen), whose
// connections' address is the header's source, as the field's comment
// says the share counts.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <sgcl/async/timeout.h>
#include <sgcl/io/path.h>
#include <sgcl/io/file.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/socket.h>
#include <sgcl/core/vector.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;

    // A server serving the listener for as long as the object lives
    struct Running {
        http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        Running(const http::server& s, const net::listener& l)
        : server(s)
        , listener(l) {
            serving = async::spawn(server.async_serve(listener));
        }

        ~Running() {
            server.close();
            (void)serving.wait();
        }

        sgcl::string at() const {
            return listener.local_endpoint().to_string();
        }
    };

    http::server answering(size_t max_connections, size_t share) {
        http::server s;
        s.max_connections = max_connections;
        s.max_connections_per_address = share;
        s.route("/", [](http::request, http::response_writer w) { w.write("ok"); });
        return s;
    }

    // One exchange on a kept connection: whether its answer came, the
    // connection left open (a deadline of 30 s a net for an answer that
    // comes, RULES, tests under load, not a measure)
    bool served(const net::connection& c) {
        if (!c.write(sgcl::string("GET / HTTP/1.1\r\nHost: x\r\n\r\n"))) {
            return false;
        }
        c.set_read_deadline(sgcl::clock::now() + 30s);
        std::string got;
        char buf[4096];
        while (got.find("\r\n\r\nok") == std::string::npos) {
            auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
            if (!n || *n == 0) {
                break;
            }
            got.append(buf, *n);
        }
        return got.rfind("HTTP/1.1 200", 0) == 0 && got.find("\r\n\r\nok") != std::string::npos;
    }

    // Closed by the server with nothing sent, as past max_connections (a
    // read of 30 s a net for a close that never comes)
    bool refused(const net::connection& c) {
        (void)c.write(sgcl::string("GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"));
        c.set_read_deadline(sgcl::clock::now() + 30s);
        auto r = c.read_all_text();
        return r ? r->empty() : r.error().code() != std::errc::timed_out;
    }

    // A connection of a new client served once the server has seen an
    // earlier one's end, in its own time: tried again for a while (30 s a
    // net, RULES, tests under load, not a measure)
    template<class Connect>
    bool served_in_time(Connect connect) {
        for (const auto until = std::chrono::steady_clock::now() + 30s; std::chrono::steady_clock::now() < until;) {
            net::connection d = connect();
            const bool ok = d && served(d);
            (void)d.close();
            if (ok) {
                return true;
            }
            std::this_thread::sleep_for(50ms);
        }
        return false;
    }

    // A connection through the PROXY protocol naming the source address
    net::connection from(const sgcl::string& at, const char* source) {
        net::proxy_protocol::header h;
        h.source = net::endpoint(net::ip_address(source), 51000);
        h.destination = net::endpoint("192.0.2.200:80");
        auto c = net::proxy_protocol::connect(at, h);
        EXPECT_TRUE(c) << c.error().message().as_string_view();
        return c ? *c : net::connection();
    }

    std::atomic<int> handed_over = {0};   // the WebSocket handlers that handed their connection to a task of its own

    // A WebSocket served by a task of its own after its handler returned
    // (the connection hijacked, the handler gone): until the peer's close
    async::task<> echo_until_closed(http::websocket ws) {
        for (;;) {
            auto m = co_await ws.async_receive();
            if (!m) {
                break;
            }
        }
        (void)co_await ws.async_close();
    }
}

// The defaults: no share (a server behind a balancer or a reverse proxy sees
// every connection from the proxy's address), the limit of before
TEST(HttpPerAddress_Tests, TheDefaults) {
    EXPECT_EQ(http::server().max_connections_per_address, 0u);
    EXPECT_EQ(http::server().max_connections, 10000u);
}

// A share of 2: the third connection of 127.0.0.1 closed at once with
// nothing sent, as one past max_connections (before: served); the two keep
// their answers; once one ends, a new one of the address is served
TEST(HttpPerAddress_Tests, AtTheShare) {
    Running run(answering(100, 2), net::tcp::listen("127.0.0.1:0").value());
    auto a = net::tcp::connect(run.at()).value();
    auto b = net::tcp::connect(run.at()).value();
    ASSERT_TRUE(served(a));
    ASSERT_TRUE(served(b));
    auto c = net::tcp::connect(run.at()).value();
    EXPECT_TRUE(refused(c));
    (void)c.close();
    EXPECT_TRUE(served(b));   // still open and answered
    (void)a.close();
    EXPECT_TRUE(served_in_time([&] { return net::tcp::connect(run.at()).value(); }));
    (void)b.close();
}

// max_connections first, the share second, and a connection the share
// refuses takes no place of max_connections: with three places and a share
// of 2, the third connection of 192.0.2.1 is refused, one of 192.0.2.2
// takes the third place, one of 192.0.2.3 is refused by max_connections.
// Through a listener of the PROXY protocol the address counted is the
// header's source (the loopback has no second address of its own)
TEST(HttpPerAddress_Tests, TheRefusedTakeNoPlaceOfMaxConnections) {
    auto l = net::proxy_protocol::listen("127.0.0.1:0");
    ASSERT_TRUE(l) << l.error().message().as_string_view();
    Running run(answering(3, 2), *l);
    auto a = from(run.at(), "192.0.2.1");
    auto b = from(run.at(), "192.0.2.1");
    ASSERT_TRUE(served(a));
    ASSERT_TRUE(served(b));
    auto c = from(run.at(), "192.0.2.1");
    EXPECT_TRUE(refused(c));   // before: served
    (void)c.close();
    auto d = from(run.at(), "192.0.2.2");
    EXPECT_TRUE(served(d));   // the third place was free
    auto e = from(run.at(), "192.0.2.3");
    EXPECT_TRUE(refused(e));   // past max_connections
    (void)e.close();
    // a's place given back: one of its address served again
    (void)a.close();
    EXPECT_TRUE(served_in_time([&] { return from(run.at(), "192.0.2.1"); }));
    (void)b.close();
    (void)d.close();
}

// Zero is no share: five connections of one address served where a share of
// 2 refuses the third (AtTheShare)
TEST(HttpPerAddress_Tests, ZeroIsNoShare) {
    Running run(answering(100, 0), net::tcp::listen("127.0.0.1:0").value());
    sgcl::vector<net::connection> held;
    for (int i = 0; i < 5; ++i) {
        held.push_back(net::tcp::connect(run.at()).value());
        EXPECT_TRUE(served(held.back())) << i;
    }
    for (auto& c : held) {
        (void)c.close();
    }
}

// Both limits at 1: the second connection refused, whichever check refuses
// it; the first's end lets the next in
TEST(HttpPerAddress_Tests, BothLimitsAtOne) {
    Running run(answering(1, 1), net::tcp::listen("127.0.0.1:0").value());
    auto a = net::tcp::connect(run.at()).value();
    ASSERT_TRUE(served(a));
    auto b = net::tcp::connect(run.at()).value();
    EXPECT_TRUE(refused(b));
    (void)b.close();
    (void)a.close();
    EXPECT_TRUE(served_in_time([&] { return net::tcp::connect(run.at()).value(); }));
}

// A hijacked connection keeps its address's place until it is closed, with
// no max_connections at all: two WebSockets of 127.0.0.1 open (their
// handlers returned), a third connection refused; once one closes, its
// place goes to the next (with a place given back at the handler's return,
// the third would be served)
TEST(HttpPerAddress_Tests, AHijackedConnectionKeepsItsAddressPlace) {
    handed_over.store(0);
    http::server s = answering(0, 2);
    s.route("/ws", [](http::request r, http::response_writer w) -> async::task<> {
        auto ws = co_await http::websocket::async_accept(r, w);
        if (ws) {
            async::go(echo_until_closed(*ws));
            handed_over.fetch_add(1);   // the handler's last step: it returns now
        }
    });
    Running run(s, net::tcp::listen("127.0.0.1:0").value());
    const sgcl::string url("ws://" + std::string(run.at().as_string_view()) + "/ws");
    auto first = http::websocket::connect(url);
    ASSERT_TRUE(first) << first.error().message().as_string_view();
    auto second = http::websocket::connect(url);
    ASSERT_TRUE(second) << second.error().message().as_string_view();
    ASSERT_TRUE(test_wait::eventually([] { return handed_over.load() == 2; }));   // both handlers at their return (a place given back then would let the third in; review T2: no sleep)
    auto c = net::tcp::connect(run.at()).value();
    EXPECT_TRUE(refused(c));
    (void)c.close();
    (void)first->close();
    EXPECT_TRUE(served_in_time([&] { return net::tcp::connect(run.at()).value(); }));
    (void)second->close();
}

// A connection without an IP address (a Unix socket's) counts in no
// address: two of them served with a share of 1
TEST(HttpPerAddress_Tests, AUnixSocketCountsInNoAddress) {
    auto dir = io::make_temp_dir("/tmp", "u");   // a socket's path is at most 103 bytes on macOS
    ASSERT_TRUE(dir);
    auto removed = sgcl_test::TempDir::adopt(dir->str());   // on every outcome
    const sgcl::string path = io::path::join(*dir, "s");
    auto l = net::unix_domain::listen(path);
    ASSERT_TRUE(l) << l.error().message().as_string_view();
    Running run(answering(100, 1), *l);
    auto a = net::unix_domain::connect(path);
    auto b = net::unix_domain::connect(path);
    ASSERT_TRUE(a);
    ASSERT_TRUE(b);
    EXPECT_TRUE(served(*a));
    EXPECT_TRUE(served(*b));
    (void)a->close();
    (void)b->close();
}

namespace {
    std::atomic<int> unhandled_seen = {0};
    std::atomic<int> errors_reported = {0};

    void count_unhandled(std::exception_ptr) noexcept {
        unhandled_seen.fetch_add(1);
    }
}

// A handler that throws, and an on_error that throws when it is told (review
// D2 of round 0): on_error's throw is swallowed as the dns server's is, the
// connection's places (its address's, its place of max_connections, its list
// entry, its running mark) given back: with a share of 1 the address is served
// again and shutdown() returns, and nothing reaches on_unhandled. Before,
// on_error's throw left serve_connection with every place held: the address
// refused for good, shutdown() waiting forever
TEST(HttpPerAddress_Tests, AThrowingHookGivesThePlacesBack) {
    unhandled_seen.store(0);
    errors_reported.store(0);
    struct Restore { void (*h)(std::exception_ptr); ~Restore() { async::on_unhandled(h); } } restore{async::on_unhandled(&count_unhandled)};   // the program's handler back on every way out of the test
    http::server s = answering(100, 1);
    s.route("/throw", [](http::request, http::response_writer) { throw std::runtime_error("the program's handler threw"); });
    s.on_error = [](const sgcl::string&) {
        errors_reported.fetch_add(1);
        throw std::runtime_error("the program's on_error threw");
    };
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto serving = async::spawn(s.async_serve(l));
    const sgcl::string at = l.local_endpoint().to_string();
    {
        auto c = net::tcp::connect(at).value();
        (void)c.write(sgcl::string("GET /throw HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"));
        c.set_read_deadline(sgcl::clock::now() + 30s);   // a net for an end that never comes
        (void)c.read_all_text();
        (void)c.close();
    }
    EXPECT_TRUE(test_wait::eventually([] { return errors_reported.load() >= 1; }));
    EXPECT_TRUE(served_in_time([&] { return net::tcp::connect(at).value(); }));   // the address's place given back (before: refused for good)
    EXPECT_EQ(unhandled_seen.load(), 0);   // on_error's throw swallowed, nothing let go of
    s.close();
    (void)serving.wait();
    // shutdown() waits for every connection's running mark: bounded here by
    // a net of 30 s, so that the old code, which never gave the mark back,
    // fails instead of hanging
    auto shut = async::with_timeout(s.async_shutdown(), 30s).wait();
    EXPECT_TRUE(shut.has_value());
}
