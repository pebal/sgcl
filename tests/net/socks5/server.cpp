//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::socks5::server: the module's own client through it (CONNECT, names
// and addresses, credentials, refusals), BIND and UDP ASSOCIATE by hand from
// RFC 1928, and the clients of others: curl's --socks5 and
// --socks5-hostname, Go's net/http through tests/net/go_proxy (skipped
// where there is no curl or go). The rules on every path (allow on each UDP
// datagram, allow_address on the addresses a name leads to, BIND's expected
// peer), the relay ended when a side stops reading, an idle association
// ended, the lookups of an association bounded, RFC 1929's empty username
// and RFC 1928's reply codes for a wrong version and a bad name; the
// unspecified address refused under a rule on addresses, a datagram to a
// name sent in the relay's family, a BIND's wait ended by its client's end.
#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <src/net/detail/system_resolver.h>
#include <tests/source_root.h>
#include <tests/net/loopback_target.h>
#include <tests/net/socks5_server.h>
#include <src/net/socks5_server_state.h>
#include <sgcl/net/http.h>
#include <sgcl/net/net.h>
#include <sgcl/net/socks5.h>
#include <tests/common/text_bytes.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>

using namespace sgcl;
using namespace std::chrono_literals;
using sgcl_test::EchoServer;

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    std::string run(const std::string& cmd) {
        return test_helpers::output_of(cmd);
    }

    bool have(const char* tool) {
        return test_helpers::have_tool(tool);
    }

    std::string round_trip(const net::connection& c, const std::string& line) {
        if (!c.write(sgcl::string(line))) {
            return "write failed";
        }
        vector<byte> buf(line.size());
        auto r = c.read_full(buf.as_slice());
        if (!r) {
            return "read: " + text(r.error().message());
        }
        return std::string(reinterpret_cast<const char*>(buf.data()), *r);
    }

    // A server open to every client: the tests of the relays and the rules
    // are not of who is served (DESIGN 1465)
    net::socks5::server anyone() {
        net::socks5::server s;
        s.allow_anonymous = true;
        return s;
    }

    // A proxy of the module's on the loopback for as long as the object lives
    struct Proxy {
        net::socks5::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        explicit Proxy(net::socks5::server s = anyone()) : srv(s) {
            listener = net::tcp::listen("127.0.0.1:0").value();
            serving = async::spawn(srv.async_serve(listener));
        }

        ~Proxy() {
            srv.close();
            (void)serving.wait();
        }

        sgcl::string address() const {
            return listener.local_endpoint().to_string();
        }

        uint16_t port() const {
            return listener.local_endpoint().port();
        }
    };

    // An HTTP server of one route for the clients of others
    // A web target on 127.0.0.1 and [::1] at one port: the proxy resolves
    // the name localhost a client sends, and whichever address its race
    // takes is the target's, never another test's listener (DESIGN 1482).
    // No listener when no port held both (the test skips on !ok())
    struct Site {
        net::http::server srv;
        net::listener listener;
        net::listener listener6;
        async::task<expected<void, io::error>> serving;
        async::task<expected<void, io::error>> serving6;

        Site() {
            srv.route("GET /hi", [](net::http::request, net::http::response_writer w) { w.write(sgcl::string("hi from the target\n")); });
            auto both = sgcl_test::listen_both_loopbacks();
            if (!both.ok) {
                return;
            }
            listener = both.v4;
            listener6 = both.v6;
            serving = async::spawn(srv.async_serve(listener));
            if (listener6) {   // empty on a host without an IPv6 loopback
                serving6 = async::spawn(srv.async_serve(listener6));
            }
        }

        ~Site() {
            srv.close();
            if (listener) {
                (void)serving.wait();
            }
            if (listener6) {
                (void)serving6.wait();
            }
        }

        bool ok() const {
            return (bool)listener;
        }

        std::string port() const {
            return std::to_string(listener.local_endpoint().port());
        }
    };

    // The raw handshake of RFC 1928 to the proxy: no authentication, then a request; the reply's head
    std::string raw_request(net::connection& c, uint8_t cmd, const std::string& addr_part) {
        std::string hello("\x05\x01\x00", 3);
        if (!c.write(sgcl::string(hello))) {
            return "";
        }
        vector<byte> two(2);
        if (!c.read_full(two.as_slice())) {
            return "";
        }
        std::string req{char(5), char(cmd), char(0)};
        req += addr_part;
        if (!c.write(sgcl::string(req))) {
            return "";
        }
        vector<byte> head(10);   // VER REP RSV ATYP=1 ADDR(4) PORT(2)
        auto r = c.read_full(head.as_slice());
        if (!r) {
            return "";
        }
        return std::string(reinterpret_cast<const char*>(head.data()), head.size());
    }

    std::string ipv4_part(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port) {
        return std::string{char(1), char(a), char(b), char(c), char(d), char(port >> 8), char(port & 0xFF)};
    }

    net::endpoint endpoint_of(const std::string& reply) {
        auto b = reinterpret_cast<const uint8_t*>(reply.data());
        return net::endpoint(net::ip_address::v4(b[4], b[5], b[6], b[7]), uint16_t(b[8] << 8 | b[9]));
    }
}

TEST(Socks5Server, ConnectThroughIt) {
    auto echo = EchoServer::start_on_both_loopbacks();   // the name below resolved by the proxy: either address is the echo's (DESIGN 1482)
    if (!echo->listener) {
        GTEST_SKIP() << "no port held on 127.0.0.1 and [::1]";
    }
    Proxy p;
    auto c = net::socks5::connect(p.address(), echo->listener.local_endpoint().to_string());
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(round_trip(*c, "ping through the proxy"), "ping through the proxy");
    // a name the proxy resolves
    // lint-rules-grep: ok the name the proxy resolves is the point; the target holds both loopbacks at its port (DESIGN 1482)
    auto byname = net::socks5::connect(p.address(), sgcl::string("localhost:" + std::to_string(echo->listener.local_endpoint().port())));
    ASSERT_TRUE(byname) << text(byname.error().message());
    EXPECT_EQ(round_trip(*byname, "by name"), "by name");
    // the end of one side reaches the other: close_write through the proxy, the echo closes, its end comes back
    ASSERT_TRUE(c->write(sgcl::string("last")));
    ASSERT_TRUE(c->close_write());
    EXPECT_EQ(text(*c->read_all_text()), "last");
    // many at once
    vector<async::task<bool>> all;
    for (int i = 0; i < 32; ++i) {
        all.push_back(async::spawn([](sgcl::string proxy, sgcl::string target, int i) -> async::task<bool> {
            auto c = co_await net::socks5::async_connect(proxy, target);
            if (!c) {
                co_return false;
            }
            std::string line = "line " + std::to_string(i);
            if (!co_await c->async_write(sgcl::string(line))) {
                co_return false;
            }
            vector<byte> buf(line.size());
            auto r = co_await c->async_read_full(buf.as_slice());
            (void)c->close();
            co_return r && std::string(reinterpret_cast<const char*>(buf.data()), *r) == line;
        }(p.address(), echo->listener.local_endpoint().to_string(), i)));
    }
    for (auto& t : all) {
        EXPECT_TRUE(t.wait());
    }
}

// close() and shutdown() at once after the serve is started, before its
// accept loop has its listener: the serve still ends (it hung once, found
// by a page's example); a server closed stays closed
TEST(Socks5Server, ClosedBeforeItsLoopStarts) {
    for (int i = 0; i < 200; ++i) {
        net::socks5::server proxy;
        auto l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(proxy.async_serve(l));
        if (i % 2) {
            proxy.close();
        } else {
            proxy.shutdown();
        }
        auto r = serving.wait();
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), net::errc::server_closed);
        EXPECT_FALSE(net::tcp::connect(l.local_endpoint().to_string()));   // the listener closed too
        auto again = proxy.serve(sgcl::string("127.0.0.1:0"));
        ASSERT_FALSE(again);
        EXPECT_EQ(again.error().code(), net::errc::server_closed);
    }
}

TEST(Socks5Server, CredentialsAndRules) {
    auto echo = EchoServer::start();
    net::socks5::server s;
    s.authenticate = [](const sgcl::string& u, sgcl::string_view pw) { return u == "alice" && pw == "secret"; };
    s.allow = [](const net::endpoint&, const sgcl::string& target) { return !target.as_string_view().ends_with(":1"); };
    Proxy p(s);
    net::socks5::options good;
    good.username = "alice";
    good.password = "secret";
    auto c = net::socks5::connect(p.address(), echo->listener.local_endpoint().to_string(), good);
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(round_trip(*c, "authenticated"), "authenticated");
    net::socks5::options bad = good;
    bad.password = "wrong";
    auto refused = net::socks5::connect(p.address(), echo->listener.local_endpoint().to_string(), bad);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), net::errc::proxy_auth_required);
    auto none = net::socks5::connect(p.address(), echo->listener.local_endpoint().to_string());   // no credentials offered
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), net::errc::proxy_auth_required);
    // a rule: every target but port 1 (not allowed: REP 2)
    auto ruled = net::socks5::connect(p.address(), sgcl::string("127.0.0.1:1"), good);
    ASSERT_FALSE(ruled);
    EXPECT_EQ(ruled.error().code(), net::errc::proxy_refused);
}

TEST(Socks5Server, TargetsThatCannotBeReached) {
    Proxy p;
    auto refused = net::socks5::connect(p.address(), sgcl::string("127.0.0.1:1"));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), std::errc::connection_refused);
    auto unknown = net::socks5::connect(p.address(), sgcl::string("no-such-host.invalid:80"));
    ASSERT_FALSE(unknown);
    EXPECT_EQ(unknown.error().code(), std::errc::host_unreachable);
    // a command it does not have, an address type of no meaning
    auto c = net::tcp::connect(p.address()).value();
    std::string reply = raw_request(c, 9, ipv4_part(127, 0, 0, 1, 80));
    ASSERT_EQ(reply.size(), 10u);
    EXPECT_EQ(uint8_t(reply[1]), 0x07);
    auto d = net::tcp::connect(p.address()).value();
    std::string atyp = raw_request(d, 1, std::string("\x09\x00\x00", 3));
    ASSERT_EQ(atyp.size(), 10u);
    EXPECT_EQ(uint8_t(atyp[1]), 0x08);
    // not SOCKS5 at all: closed
    auto e = net::tcp::connect(p.address()).value();
    ASSERT_TRUE(e.write(sgcl::string("GET / HTTP/1.1\r\n\r\n")));
    vector<byte> one(1);
    auto r = e.read(one.as_slice());
    EXPECT_TRUE(!r || *r == 0);
}

TEST(Socks5Server, Bind) {
    Proxy p;
    auto c = net::tcp::connect(p.address()).value();
    std::string first = raw_request(c, 2, ipv4_part(127, 0, 0, 1, 0));
    ASSERT_EQ(first.size(), 10u);
    ASSERT_EQ(uint8_t(first[1]), 0x00);
    net::endpoint listening = endpoint_of(first);
    EXPECT_NE(listening.port(), 0);
    // the other side connects to the address the proxy gave
    auto other = net::tcp::connect(listening.to_string()).value();
    vector<byte> second(10);
    ASSERT_TRUE(c.read_full(second.as_slice()));
    EXPECT_EQ(uint8_t(second[1]), 0x00);
    std::string sec(reinterpret_cast<const char*>(second.data()), 10);
    EXPECT_EQ(endpoint_of(sec).port(), other.local_endpoint().port());   // the peer that came
    EXPECT_TRUE(other.write(sgcl::string("from the far side")));
    vector<byte> buf(17);
    ASSERT_TRUE(c.read_full(buf.as_slice()));
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(buf.data()), 17), "from the far side");
    EXPECT_TRUE(c.write(sgcl::string("back")));
    vector<byte> b2(4);
    ASSERT_TRUE(other.read_full(b2.as_slice()));
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(b2.data()), 4), "back");
}

TEST(Socks5Server, UdpAssociate) {
    // a UDP echo on the loopback
    auto echo = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
    auto echoing = async::spawn([](net::udp::socket u) -> async::task<> {
        vector<byte> buf(2048);
        for (;;) {
            auto d = co_await u.async_receive_from(buf.as_slice());
            if (!d) {
                co_return;
            }
            (void)co_await u.async_send_to(kept_bytes(span<const byte>(buf.data(), d->size)), d->from);
        }
    }(echo));
    Proxy p;
    auto c = net::tcp::connect(p.address()).value();
    std::string reply = raw_request(c, 3, ipv4_part(0, 0, 0, 0, 0));
    ASSERT_EQ(reply.size(), 10u);
    ASSERT_EQ(uint8_t(reply[1]), 0x00);
    net::endpoint relay = endpoint_of(reply);
    auto u = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
    uint16_t port = echo.local_endpoint().port();
    std::string dgram = std::string("\x00\x00\x00", 3) + ipv4_part(127, 0, 0, 1, port) + "datagram through the relay";
    ASSERT_TRUE(u.send_to(span<const byte>(reinterpret_cast<const byte*>(dgram.data()), dgram.size()), relay));
    vector<byte> in(2048);
    u.set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));   // a net (RULES, tests under load), not a measure
    auto d = u.receive_from(in.as_slice());
    ASSERT_TRUE(d) << text(d.error().message());
    std::string got(reinterpret_cast<const char*>(in.data()), d->size);
    ASSERT_GE(got.size(), 10u);
    EXPECT_EQ(got.substr(0, 3), std::string("\x00\x00\x00", 3));
    EXPECT_EQ(uint8_t(got[3]), 1);   // the sender's address, IPv4
    EXPECT_EQ(uint16_t(uint8_t(got[8]) << 8 | uint8_t(got[9])), port);
    EXPECT_EQ(got.substr(10), "datagram through the relay");
    // a fragment is dropped (§7)
    std::string frag = std::string("\x00\x00\x01", 3) + ipv4_part(127, 0, 0, 1, port) + "x";
    ASSERT_TRUE(u.send_to(span<const byte>(reinterpret_cast<const byte*>(frag.data()), frag.size()), relay));
    u.set_read_deadline(sgcl::clock::now() + std::chrono::milliseconds(200));
    EXPECT_FALSE(u.receive_from(in.as_slice()));
    // the association ends with its TCP connection
    (void)c.close();
    (void)echo.close();
    echoing.wait();
}

TEST(Socks5Server, CurlThroughIt) {
    if (!have("curl")) {
        GTEST_SKIP() << "no curl";
    }
    Site site;
    if (!site.ok()) {
        GTEST_SKIP() << "no port held on 127.0.0.1 and [::1]";
    }
    Proxy p;
    std::string port = std::to_string(p.port());
    // curl's --max-time a net (RULES, tests under load), not a measure
    EXPECT_EQ(run("curl -s --max-time 30 --socks5 127.0.0.1:" + port + " http://127.0.0.1:" + site.port() + "/hi"), "hi from the target\n");
    // lint-rules-grep: ok the name the proxy resolves is the point; the target holds both loopbacks at its port (DESIGN 1482)
    EXPECT_EQ(run("curl -s --max-time 30 --socks5-hostname 127.0.0.1:" + port + " http://localhost:" + site.port() + "/hi"), "hi from the target\n");
    net::socks5::server s;
    s.authenticate = [](const sgcl::string& u, sgcl::string_view pw) { return u == "carol" && pw == "pw"; };
    Proxy a(s);
    std::string ap = std::to_string(a.port());
    // lint-rules-grep: ok the name the proxy resolves is the point; the target holds both loopbacks at its port (DESIGN 1482)
    EXPECT_EQ(run("curl -s --max-time 30 --socks5-hostname 127.0.0.1:" + ap + " --proxy-user carol:pw http://localhost:" + site.port() + "/hi"),
              "hi from the target\n");
    // lint-rules-grep: ok the name the proxy resolves is the point; the target holds both loopbacks at its port (DESIGN 1482)
    EXPECT_NE(run("curl -s --max-time 30 --socks5-hostname 127.0.0.1:" + ap + " --proxy-user carol:no http://localhost:" + site.port() + "/hi"),
              "hi from the target\n");
}

TEST(Socks5Server, GoClientThroughIt) {
    if (!have("go")) {
        GTEST_SKIP() << "no go";
    }
    auto src = source_root() / "tests/net/go_proxy/main.go";
    auto bin = sgcl_test::temp_root() / "sgcl_go_proxy_server_test";
    if (test_helpers::status_of("go build -o '" + bin.string() + "' '" + src.string() + "' > /dev/null 2>&1", test_helpers::BuildCap) != 0) {
        GTEST_SKIP() << "go_proxy did not build";
    }
    Site site;
    if (!site.ok()) {
        GTEST_SKIP() << "no port held on 127.0.0.1 and [::1]";
    }
    net::socks5::server s;
    s.authenticate = [](const sgcl::string& u, sgcl::string_view pw) { return u == "gopher" && pw == "pw"; };
    Proxy p(s);
    // lint-rules-grep: ok the name the proxy resolves is the point; the target holds both loopbacks at its port (DESIGN 1482)
    auto out = run("'" + bin.string() + "' get socks5://gopher:pw@127.0.0.1:" + std::to_string(p.port()) + " http://localhost:" + site.port() + "/hi");
    EXPECT_EQ(out, "200 hi from the target\n");
}

namespace {
    // A UDP socket that keeps what comes to it (the target of a relay's datagrams)
    struct UdpSink {
        net::udp::socket socket;

        UdpSink() : socket(net::udp::bind(sgcl::string("127.0.0.1:0")).value()) {
        }

        ~UdpSink() {
            (void)socket.close();
        }

        uint16_t port() const {
            return socket.local_endpoint().port();
        }

        // What came within the time, or "" when nothing did
        std::string next(std::chrono::milliseconds within) {
            vector<byte> in(2048);
            socket.set_read_deadline(sgcl::clock::now() + within);
            auto d = socket.receive_from(in.as_slice());
            if (!d) {
                return "";
            }
            return std::string(reinterpret_cast<const char*>(in.data()), d->size);
        }
    };

    // UDP ASSOCIATE by hand: the control connection and the relay's endpoint
    struct Association {
        net::connection control;
        net::endpoint relay;
        net::udp::socket client = net::udp::bind(sgcl::string("127.0.0.1:0")).value();

        explicit Association(const sgcl::string& proxy) {
            control = net::tcp::connect(proxy).value();
            std::string reply = raw_request(control, 3, ipv4_part(0, 0, 0, 0, 0));
            EXPECT_EQ(reply.size(), 10u);
            EXPECT_EQ(reply.size() == 10 ? uint8_t(reply[1]) : 0xFF, 0x00);
            if (reply.size() == 10) {
                relay = endpoint_of(reply);
            }
        }

        ~Association() {
            (void)client.close();
            (void)control.close();
        }

        // A datagram to "address part" (ATYP, address, port) through the relay
        void send(const std::string& addr_part, const std::string& payload) {
            std::string d = std::string("\x00\x00\x00", 3) + addr_part + payload;
            EXPECT_TRUE(client.send_to(span<const byte>(reinterpret_cast<const byte*>(d.data()), d.size()), relay));
        }
    };

    std::string name_part(const std::string& host, uint16_t port) {
        std::string out{char(3), char(host.size())};
        out += host;
        out += char(port >> 8);
        out += char(port & 0xFF);
        return out;
    }
}

// net-conn 1: UDP ASSOCIATE's datagrams go through allow as a request does.
// The request names the client's own hint (0.0.0.0:0), which the rule lets
// through; each datagram's target is asked again, and one refused never
// reaches its target (it did before: allow was asked of the hint alone)
TEST(Socks5Server, EachDatagramAsksAllow) {
    UdpSink refused, allowed;
    net::socks5::server s;
    s.allow_anonymous = true;   // open: a test of the rules and the relays, not of who is served (DESIGN 1465)
    const std::string closed = "127.0.0.1:" + std::to_string(refused.port());
    s.allow = [closed](const net::endpoint&, const sgcl::string& target) { return target.as_string_view() != closed; };
    Proxy p(s);
    Association a(p.address());
    a.send(ipv4_part(127, 0, 0, 1, refused.port()), "to the refused one");
    a.send(ipv4_part(127, 0, 0, 1, allowed.port()), "to the allowed one");
    EXPECT_EQ(allowed.next(30000ms), "to the allowed one");   // a net (RULES, tests under load), not a measure
    EXPECT_EQ(refused.next(300ms), "");
}

// net-conn 1 and 3: allow_address is asked of the address a datagram goes
// to, a name's after its lookup: "localhost" leads to a refused address
TEST(Socks5Server, EachDatagramAsksAllowAddress) {
    UdpSink sink;
    net::socks5::server s;
    s.allow_anonymous = true;   // open: a test of the rules and the relays, not of who is served (DESIGN 1465)
    std::atomic<int> asked = 0;
    s.allow_address = [&asked](const net::endpoint& to) {
        ++asked;
        return !to.address().is_loopback();
    };
    Proxy p(s);
    Association a(p.address());
    a.send(name_part("localhost", sink.port()), "by name");
    a.send(ipv4_part(127, 0, 0, 1, sink.port()), "by number");
    // the name's lookup first: it may take a while (a net, RULES, tests under load)
    EXPECT_TRUE(test_wait::eventually([&] { return asked.load() >= 2; }));
    EXPECT_GE(asked.load(), 2);
    EXPECT_EQ(sink.next(300ms), "");
}

// A datagram to a name goes to an address of the relay socket's family: the
// relay of an association made over IPv4 sends "localhost"'s to 127.0.0.1
// (macOS lists ::1 first: it was sent there from an IPv4 socket, and lost)
TEST(Socks5Server, ADatagramToANameGoesInTheRelaysFamily) {
    UdpSink sink;
    Proxy p;
    Association a(p.address());
    a.send(name_part("localhost", sink.port()), "by name");
    EXPECT_EQ(sink.next(30000ms), "by name");   // a net (RULES, tests under load), not a measure
}

// The unspecified address reaches this machine: a rule that refuses the
// loopback refuses it too, for CONNECT and for a datagram (0.0.0.0 passed
// is_loopback and reached the loopback's listener)
TEST(Socks5Server, TheUnspecifiedAddressIsNoWayRoundARule) {
    auto echo = EchoServer::start();
    const uint16_t port = echo->listener.local_endpoint().port();
    UdpSink sink;
    net::socks5::server s;
    s.allow_anonymous = true;   // open: a test of the rules and the relays, not of who is served (DESIGN 1465)
    s.allow_address = [](const net::endpoint& to) { return !to.address().is_loopback(); };
    Proxy p(s);
    auto c = net::tcp::connect(p.address()).value();
    std::string reply = raw_request(c, 1, ipv4_part(0, 0, 0, 0, port));
    ASSERT_EQ(reply.size(), 10u);
    EXPECT_EQ(uint8_t(reply[1]), 0x02);
    Association a(p.address());
    a.send(ipv4_part(0, 0, 0, 0, sink.port()), "through nothing");
    EXPECT_EQ(sink.next(300ms), "");
    echo->listener.close();
}

// net-conn 3: CONNECT to a name: allow_address sees the address the name
// leads to, and the connection is refused with REP 2 (proxy_refused) before
// one is made; a number the same
TEST(Socks5Server, ConnectAsksAllowAddressAfterTheLookup) {
    auto echo = EchoServer::start_on_both_loopbacks();   // the open rule's dial of the name: either address is the echo's (DESIGN 1482)
    if (!echo->listener) {
        GTEST_SKIP() << "no port held on 127.0.0.1 and [::1]";
    }
    const uint16_t port = echo->listener.local_endpoint().port();
    net::socks5::server s;
    s.allow_anonymous = true;   // open: a test of the rules and the relays, not of who is served (DESIGN 1465)
    std::atomic<int> asked = 0;
    s.allow_address = [&asked](const net::endpoint& to) {
        ++asked;
        return !to.address().is_loopback();
    };
    Proxy p(s);
    // lint-rules-grep: ok the rule over the name's addresses is the point; every loopback refused by it before any attempt (DESIGN 1482)
    auto by_name = net::socks5::connect(p.address(), sgcl::string("localhost:" + std::to_string(port)));
    ASSERT_FALSE(by_name);
    EXPECT_EQ(by_name.error().code(), net::errc::proxy_refused);
    auto by_number = net::socks5::connect(p.address(), sgcl::string("127.0.0.1:" + std::to_string(port)));
    ASSERT_FALSE(by_number);
    EXPECT_EQ(by_number.error().code(), net::errc::proxy_refused);
    EXPECT_GE(asked.load(), 2);
    // the same server's rule letting the loopback through: connected
    net::socks5::server open;
    open.allow_anonymous = true;   // open: a test of the rules and the relays, not of who is served (DESIGN 1465)
    open.allow_address = [](const net::endpoint& to) { return to.address().is_loopback(); };
    Proxy q(open);
    // lint-rules-grep: ok the name the proxy resolves is the point; the target holds both loopbacks at its port (DESIGN 1482)
    auto c = net::socks5::connect(q.address(), sgcl::string("localhost:" + std::to_string(port)));
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(round_trip(*c, "allowed"), "allowed");
}

// net-conn 4: a client that never reads what the target sends: the relay's
// write to it stalls; past idle_timeout the relay ends, both connections
// closed and the client's slot given back (it stayed for good: only the
// read side had a deadline, and the stalled write was never woken). The
// idle timeout of 1 s keeps the relay counted past the connect on a loaded
// machine (200 ms could pass before the count was read); the end is waited
// for within the hang net
TEST(Socks5Server, ARelayToAClientThatDoesNotReadEnds) {
    auto target = net::tcp::listen("127.0.0.1:0").value();
    auto flooding = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return;
        }
        vector<byte> block(1 << 20, byte('x'));
        for (int i = 0; i < 256; ++i) {   // far more than the buffers on the way hold
            if (!co_await c->async_write(block.as_slice())) {
                break;
            }
        }
        (void)c->close();
    }(target));
    net::socks5::server s;
    s.allow_anonymous = true;   // open: a test of the rules and the relays, not of who is served (DESIGN 1465)
    s.idle_timeout = 1s;
    Proxy p(s);
    auto c = net::socks5::connect(p.address(), target.local_endpoint().to_string());
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(p.srv.connections(), 1u);
    EXPECT_TRUE(test_wait::eventually([&] { return p.srv.connections() == 0; }));
    EXPECT_EQ(p.srv.connections(), 0u);
    (void)c->close();
    (void)target.close();
    flooding.wait();
}

namespace {
    // A target that sends far more than the buffers on the way hold and
    // reads everything sent to it, until either fails
    async::task<> flood_and_drain(net::connection c) {
        auto draining = async::spawn([](net::connection from) -> async::task<> {
            vector<byte> room(1 << 16);
            for (;;) {
                auto r = co_await from.async_read(room.as_slice());
                if (!r || *r == 0) {
                    break;
                }
            }
        }(c));
        vector<byte> block(1 << 20, byte('x'));
        for (int i = 0; i < 256; ++i) {
            if (!co_await c.async_write(block.as_slice())) {
                break;
            }
        }
        (void)c.close();
        co_await draining;
    }

    // The client keeps sending, a block every 20 ms, and never reads: true
    // when a write fails or `ended` holds within the hang net (RULES,
    // tests under load)
    bool sending_until_ended(const net::connection& c, const std::function<bool()>& ended) {
        vector<byte> up(1024, byte('u'));
        auto until = std::chrono::steady_clock::now() + test_wait::hang_net();
        while (std::chrono::steady_clock::now() < until) {
            if (ended() || !c.write(up.as_slice())) {
                return true;
            }
            std::this_thread::sleep_for(20ms);
        }
        return false;
    }
}

// The twin with the other way busy: the client keeps sending (the target
// reads it all) and never reads what the target sends. Activity stays
// fresh, so only the stalled write's own deadline ends the relay (without
// it the relay lasted as long as the client sent)
TEST(Socks5Server, ARelayToAClientThatSendsButDoesNotReadEnds) {
    auto target = net::tcp::listen("127.0.0.1:0").value();
    auto serving = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (c) {
            co_await flood_and_drain(*c);
        }
    }(target));
    net::socks5::server s;
    s.allow_anonymous = true;   // open: a test of the rules and the relays, not of who is served (DESIGN 1465)
    s.idle_timeout = 200ms;
    Proxy p(s);
    auto c = net::socks5::connect(p.address(), target.local_endpoint().to_string());
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_TRUE(sending_until_ended(*c, [&] { return p.srv.connections() == 0; }));
    (void)c->close();
    (void)target.close();
    serving.wait();
}

// A relay busy one way and silent the other is not idle: a download that
// lasts longer than idle_timeout, with nothing sent up, ends with its own end
TEST(Socks5Server, ARelayBusyOneWayIsNotIdle) {
    auto target = net::tcp::listen("127.0.0.1:0").value();
    auto trickle = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return;
        }
        for (int i = 0; i < 20; ++i) {   // a byte every 50 ms for a second
            if (!co_await c->async_write(sgcl::string("."))) {
                break;
            }
            co_await async::sleep(50ms);
        }
        (void)c->close();
    }(target));
    net::socks5::server s;
    s.allow_anonymous = true;   // open: a test of the rules and the relays, not of who is served (DESIGN 1465)
    s.idle_timeout = 400ms;   // 350 ms of margin: a sanitizer's stalls stay under it
    Proxy p(s);
    auto c = net::socks5::connect(p.address(), target.local_endpoint().to_string());
    ASSERT_TRUE(c) << text(c.error().message());
    c->set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
    auto all = c->read_all_text();
    ASSERT_TRUE(all) << text(all.error().message());
    EXPECT_EQ(text(*all), "....................");
    (void)target.close();
    trickle.wait();
}

// net-conn 4: a UDP association silent for idle_timeout ends, its control
// connection closed by the server (it waited for the client's close alone)
TEST(Socks5Server, AnIdleAssociationEnds) {
    net::socks5::server s;
    s.allow_anonymous = true;   // open: a test of the rules and the relays, not of who is served (DESIGN 1465)
    s.idle_timeout = 200ms;
    Proxy p(s);
    Association a(p.address());
    byte b[1];
    a.control.set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
    auto r = a.control.read(b);
    EXPECT_TRUE(!r ? !r.error().is_timeout() : *r == 0);
}

namespace {
    std::atomic<int> lookups_seen = 0;

    // The resolver's place taken for a test (the simulated network's hook):
    // every name is the loopback, each lookup counted
    expected<vector<net::ip_address>, io::error> counting_lookup(const sgcl::string&) {
        ++lookups_seen;
        vector<net::ip_address> one;
        one.push_back(net::ip_address::loopback_v4());
        return one;
    }

    struct CountedLookups {
        CountedLookups() {
            lookups_seen = 0;
            net::detail::sim_lookup.store(&counting_lookup, std::memory_order_release);
        }

        ~CountedLookups() {
            net::detail::sim_lookup.store(nullptr, std::memory_order_release);
        }
    };
}

// net-conn 15: an association's names looked up once each, and new names
// a bounded number a second: 50 datagrams to one name and 200 to names of
// their own make a few dozen lookups at most (they made one each)
TEST(Socks5Server, AnAssociationsLookupsAreBounded) {
    UdpSink sink;
    net::socks5::server s;
    s.allow_anonymous = true;   // open: a test of the rules and the relays, not of who is served (DESIGN 1465)
    Proxy p(s);
    Association a(p.address());
    CountedLookups counted;
    const auto start = sgcl::clock::now();
    for (int i = 0; i < 50; ++i) {
        a.send(name_part("one.example", sink.port()), "x");
    }
    for (int i = 0; i < 200; ++i) {
        a.send(name_part("n" + std::to_string(i) + ".example", sink.port()), "y");
    }
    EXPECT_EQ(sink.next(30000ms), "x");   // the first went through (a net, RULES, tests under load)
    std::this_thread::sleep_for(300ms);   // the rest handled meanwhile: a late one only lowers the count
    const int seen = lookups_seen.load();
    // the budget is a second's: what came in the seconds the datagrams took
    // (measured after the count, so every lookup counted lies within them),
    // a window more for the one they began in, and never under the bound of
    // 40 a quick machine meets (a loaded one spread the handling over more
    // windows and passed 40 without a defect)
    const int64_t windows = std::chrono::duration_cast<std::chrono::seconds>(sgcl::clock::now() - start).count() + 2;
    EXPECT_LE(seen, std::max<int64_t>(40, net::detail::Socks5UdpNames::LookupsPerSecond * windows));
    EXPECT_GE(seen, 1);
}

// net-conn 8: BIND takes only the peer DST.ADDR names (RFC 1928 §4): a
// connection from another address is closed and the wait goes on
TEST(Socks5Server, BindTakesTheExpectedPeerOnly) {
    net::socks5::server s;
    s.allow_anonymous = true;   // open: a test of the rules and the relays, not of who is served (DESIGN 1465)
    s.timeout = 60s;   // the BIND's wait past the window of none below however slow the machine (2 s could end it, REP 6, within the window)
    Proxy p(s);
    auto c = net::tcp::connect(p.address()).value();
    std::string first = raw_request(c, 2, ipv4_part(10, 0, 0, 9, 0));
    ASSERT_EQ(first.size(), 10u);
    ASSERT_EQ(uint8_t(first[1]), 0x00);
    net::endpoint listening = endpoint_of(first);
    auto stranger = net::tcp::connect(listening.to_string()).value();
    byte b[1];
    stranger.set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
    auto r = stranger.read(b);
    EXPECT_TRUE(!r ? !r.error().is_timeout() : *r == 0);   // closed by the proxy
    vector<byte> second(10);
    c.set_read_deadline(sgcl::clock::now() + 300ms);
    auto none = c.read(second.as_slice());
    ASSERT_FALSE(none);
    EXPECT_TRUE(none.error().is_timeout());   // still waiting for its peer
    // allow_address refuses the peer that comes: closed as well
    net::socks5::server ruled;
    ruled.allow_anonymous = true;   // open: a test of the rules and the relays, not of who is served (DESIGN 1465)
    ruled.timeout = 2s;
    ruled.allow_address = [](const net::endpoint& peer) { return !peer.address().is_loopback(); };
    Proxy q(ruled);
    auto d = net::tcp::connect(q.address()).value();
    std::string f2 = raw_request(d, 2, ipv4_part(0, 0, 0, 0, 0));
    ASSERT_EQ(f2.size(), 10u);
    auto other = net::tcp::connect(endpoint_of(f2).to_string()).value();
    other.set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
    auto r2 = other.read(b);
    EXPECT_TRUE(!r2 ? !r2.error().is_timeout() : *r2 == 0);
}

// A BIND to the unspecified address in its IPv4-mapped form
// (::ffff:0.0.0.0) takes any peer, as 0.0.0.0 does (it waited for a peer
// from 0.0.0.0, closing every other, until its timeout: REP 6)
TEST(Socks5Server, ABindToTheMappedUnspecifiedAddressTakesAnyPeer) {
    net::socks5::server s;
    s.allow_anonymous = true;   // open: a test of the rules and the relays, not of who is served (DESIGN 1465)
    s.timeout = 30s;   // a net for the peer that comes (RULES, tests under load): 2 s could end the wait (REP 6) first
    Proxy p(s);
    auto c = net::tcp::connect(p.address()).value();
    std::string mapped{char(4), 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, char(0xFF), char(0xFF), 0, 0, 0, 0, 0, 0};
    std::string first = raw_request(c, 2, mapped);
    ASSERT_EQ(first.size(), 10u);
    ASSERT_EQ(uint8_t(first[1]), 0x00);
    auto peer = net::tcp::connect(endpoint_of(first).to_string()).value();
    vector<byte> second(10);
    c.set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
    ASSERT_TRUE(c.read_full(second.as_slice()));
    EXPECT_EQ(uint8_t(second[1]), 0x00);
    (void)peer.close();
    (void)c.close();
}

// A BIND without a timeout waits as long as its client does: the client's
// end ends the wait, its slot given back (it waited for good, the listener
// held); the bytes sent with the request and during the wait go to the peer
// first (those sent with the request were dropped)
TEST(Socks5Server, ABindWaitEndsWithItsClient) {
    net::socks5::server s;
    s.allow_anonymous = true;   // open: a test of the rules and the relays, not of who is served (DESIGN 1465)
    s.timeout = duration::zero();
    Proxy p(s);
    {
        auto c = net::tcp::connect(p.address()).value();
        std::string first = raw_request(c, 2, ipv4_part(0, 0, 0, 0, 0));
        ASSERT_EQ(first.size(), 10u);
        ASSERT_EQ(uint8_t(first[1]), 0x00);
        EXPECT_EQ(p.srv.connections(), 1u);
        (void)c.close();
        EXPECT_TRUE(test_wait::eventually([&] { return p.srv.connections() == 0; }));
        EXPECT_EQ(p.srv.connections(), 0u);
    }
    auto c = net::tcp::connect(p.address()).value();
    ASSERT_TRUE(c.write(sgcl::string(std::string("\x05\x01\x00", 3))));
    vector<byte> two(2);
    ASSERT_TRUE(c.read_full(two.as_slice()));
    ASSERT_TRUE(c.write(sgcl::string(std::string("\x05\x02\x00", 3) + ipv4_part(0, 0, 0, 0, 0) + "with it;")));
    vector<byte> head(10);
    ASSERT_TRUE(c.read_full(head.as_slice()));
    ASSERT_EQ(uint8_t(head[1]), 0x00);
    ASSERT_TRUE(c.write(sgcl::string("meanwhile;")));
    std::this_thread::sleep_for(100ms);   // the bytes at the proxy before the peer comes
    auto peer = net::tcp::connect(endpoint_of(std::string(reinterpret_cast<const char*>(head.data()), head.size())).to_string()).value();
    vector<byte> second(10);
    c.set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
    ASSERT_TRUE(c.read_full(second.as_slice()));
    EXPECT_EQ(uint8_t(second[1]), 0x00);
    const std::string expected = "with it;meanwhile;";
    vector<byte> got(expected.size());
    peer.set_read_deadline(sgcl::clock::now() + 30s);
    auto r = peer.read_full(got.as_slice());
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(got.data()), got.size()), expected);
    ASSERT_TRUE(peer.write(sgcl::string("and on")));   // the relay the other way
    vector<byte> back(6);
    ASSERT_TRUE(c.read_full(back.as_slice()));
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(back.data()), back.size()), "and on");
    (void)peer.close();
    (void)c.close();
}

// net-conn 10: RFC 1929's ULEN is 1 to 255: an empty username is refused
// before authenticate is asked, the connection closed without a reply
TEST(Socks5Server, AnEmptyUsernameIsRefused) {
    std::atomic<int> asked = 0;
    net::socks5::server s;
    s.authenticate = [&asked](const sgcl::string& u, sgcl::string_view) {
        ++asked;
        return u.empty();   // a program comparing with an empty configured user
    };
    Proxy p(s);
    auto c = net::tcp::connect(p.address()).value();
    ASSERT_TRUE(c.write(sgcl::string(std::string("\x05\x01\x02", 3))));
    vector<byte> two(2);
    ASSERT_TRUE(c.read_full(two.as_slice()));
    EXPECT_EQ(uint8_t(two[1]), 0x02);
    ASSERT_TRUE(c.write(sgcl::string(std::string("\x01\x00\x00", 3))));   // ULEN 0, PLEN 0
    byte b[1];
    c.set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
    auto r = c.read(b);
    EXPECT_TRUE(!r ? !r.error().is_timeout() : *r == 0);
    EXPECT_EQ(asked.load(), 0);
}

// net-conn 10: a request of another version, and a name that is no host,
// are a general failure (REP 1, RFC 1928 §6); an unknown ATYP alone is 8
TEST(Socks5Server, TheReplyCodesOfBadRequests) {
    Proxy p;
    auto reply_to = [&](const std::string& request) {
        auto c = net::tcp::connect(p.address()).value();
        EXPECT_TRUE(c.write(sgcl::string(std::string("\x05\x01\x00", 3))));
        vector<byte> two(2);
        EXPECT_TRUE(c.read_full(two.as_slice()));
        EXPECT_TRUE(c.write(sgcl::string(request)));
        vector<byte> head(10);
        c.set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
        auto r = c.read_full(head.as_slice());
        return r && *r == 10 ? int(uint8_t(head[1])) : -1;
    };
    EXPECT_EQ(reply_to(std::string("\x04\x01\x00", 3) + ipv4_part(127, 0, 0, 1, 80)), 0x01);
    EXPECT_EQ(reply_to(std::string("\x05\x01\x00", 3) + name_part("a:b", 80)), 0x01);
    EXPECT_EQ(reply_to(std::string("\x05\x01\x00\x09\x00\x00", 6)), 0x08);
}

// Socks5UdpNames: a name kept is found until it is stale, the oldest
// replaced when all are taken, the lookups of a second bounded
TEST(Socks5Server, TheNamesOfAnAssociation) {
    net::detail::Socks5UdpNames names;
    const time_point t0 = sgcl::clock::now();
    EXPECT_FALSE(names.find("a", t0));
    names.keep("a", net::ip_address::loopback_v4(), t0);
    ASSERT_TRUE(names.find("a", t0));
    EXPECT_EQ(*names.find("a", t0), net::ip_address::loopback_v4());
    EXPECT_FALSE(names.find("a", t0 + std::chrono::seconds(31)));   // stale
    for (size_t i = 0; i < net::detail::Socks5UdpNames::Max; ++i) {
        names.keep("n" + std::to_string(i), net::ip_address::loopback_v6(), t0 + std::chrono::seconds(1));
    }
    EXPECT_EQ(names.entries.size(), net::detail::Socks5UdpNames::Max);
    EXPECT_FALSE(names.find("a", t0));   // the oldest gone
    int taken = 0;
    for (int i = 0; i < 100; ++i) {
        taken += names.may_look_up(t0) ? 1 : 0;
    }
    EXPECT_EQ(taken, net::detail::Socks5UdpNames::LookupsPerSecond);
    EXPECT_TRUE(names.may_look_up(t0 + std::chrono::seconds(1)));   // the next second
}

// DESIGN 772: the hook takes the password as the client sent it, a view of
// the request's bytes (RFC 1929: PLEN PASSWD, ':' and bytes outside ASCII
// as they are, PLEN 0 an empty one), which the server zeroes once the hook
// answered; the module's client and a request written by hand
TEST(Socks5Server, TheHookSeesThePasswordAsSent) {
    struct Seen {
        std::mutex m;
        std::vector<std::string> passwords;
    };
    tracked_ptr seen = make_tracked<Seen>();   // the hook's state: a managed object the server's copies hold
    const std::string odd_password("pa:ss\xC3\xB6rd", 9);
    auto echo = EchoServer::start();
    net::socks5::server s;
    s.authenticate = [seen, odd_password](const sgcl::string& u, sgcl::string_view pw) {
        std::lock_guard g(seen->m);
        seen->passwords.push_back(text(u) + "/" + std::string(pw));
        return u == "alice" && pw == odd_password;
    };
    Proxy p(s);
    net::socks5::options good;
    good.username = "alice";
    good.password = crypto::secret_text(sgcl::string_view(odd_password));
    auto c = net::socks5::connect(p.address(), echo->listener.local_endpoint().to_string(), good);
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(round_trip(*c, "odd"), "odd");
    // by hand: VER=1 ULEN "alice" PLEN=0 — an empty password reaches the hook empty
    auto raw = net::tcp::connect(p.address()).value();
    ASSERT_TRUE(raw.write(sgcl::string(std::string("\x05\x01\x02", 3))));
    vector<byte> two(2);
    ASSERT_TRUE(raw.read_full(two.as_slice()));
    EXPECT_EQ(uint8_t(two[1]), 0x02);
    ASSERT_TRUE(raw.write(sgcl::string(std::string("\x01\x05" "alice" "\x00", 8))));
    raw.set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
    ASSERT_TRUE(raw.read_full(two.as_slice()));
    EXPECT_EQ(uint8_t(two[0]), 0x01);
    EXPECT_EQ(uint8_t(two[1]), 0x01);   // refused by this hook: the empty password is not alice's
    std::lock_guard g(seen->m);
    EXPECT_EQ(seen->passwords, (std::vector<std::string>{"alice/" + odd_password, "alice/"}));
}

// The parser's own form: the password into a secret_text, PLEN 0 an empty one
TEST(Socks5Server, TheParserGivesThePasswordIntoASecret) {
    std::string user;
    crypto::secret_text password;
    size_t used = 0;
    const std::string req = std::string("\x01\x03" "bob" "\x04" "p:\xC3\xB6", 10);
    EXPECT_EQ(net::detail::socks5_take_userpass(req, used, user, password), 1);
    EXPECT_EQ(used, 10u);
    EXPECT_EQ(user, "bob");
    EXPECT_TRUE(password.equals(std::string_view("p:\xC3\xB6", 4)));
    EXPECT_EQ(net::detail::socks5_take_userpass(std::string("\x01\x03" "bob" "\x00", 6), used, user, password), 1);
    EXPECT_TRUE(password.empty());   // PLEN 0: the one kept before replaced
    EXPECT_EQ(net::detail::socks5_take_userpass(std::string("\x01\x03" "bob" "\x02" "p", 7), used, user, password), 0);   // not whole yet
    EXPECT_EQ(net::detail::socks5_take_userpass(std::string("\x02\x03" "bob" "\x00", 6), used, user, password), -1);   // not RFC 1929's version
}

namespace {
    // The read buffers the handshake left, as its test hook gives them:
    // plain data (the hook is a function without captures)
    struct HandshakeBuffers {
        std::mutex m;
        std::vector<std::string> left;
    };
    HandshakeBuffers handshake_buffers;

    void record_handshake_buffer(std::string_view buf) {
        std::lock_guard g(handshake_buffers.m);
        handshake_buffers.left.emplace_back(buf);
    }

    size_t handshakes_recorded() {
        std::lock_guard g(handshake_buffers.m);
        return handshake_buffers.left.size();
    }

    // Whether any 3 bytes in a row of the password stand in the buffer: an
    // erase leaves only the tail of what it moved ("ter2"), never the whole
    // (the buffer's other bytes: zeros, the protocol's bytes, "alice" and
    // methods of 0x80 and above, none of them 3 bytes of the password)
    bool holds_part_of(std::string_view buf, std::string_view secret) {
        for (size_t at = 0; at + 3 <= secret.size(); ++at) {
            if (buf.find(secret.substr(at, 3)) != std::string_view::npos) {
                return true;
            }
        }
        return false;
    }
}

// RULES 3.17: no byte of RFC 1929's PASSWD stays in the handshake's read
// buffer, its room past size() included (the hook gives the whole
// capacity), however the handshake ends — accepted, refused by the hook,
// and refused before it: a sub-negotiation of another version, a greeting
// of another version with the sub-negotiation behind it, the connection
// ended inside the password; and a greeting of several methods with the
// PASSWD behind it in the same write, accepted and refused (the greeting's
// erase leaves the PASSWD's tail in the room; with 255 methods the whole
// of it). Each is written in one write (one segment on the loopback), so
// the server reads the password with what is refused. And the roads on which
// the server never asks for a password but a client sends one behind its
// greeting (DESIGN 1465, round 1): a server with neither authenticate nor
// clients, whose greeting offers USER/PASS, answered 05 FF; a server with
// authenticate, whose greeting offers no authentication alone, answered 05
// FF; an open server, whose greeting offers no authentication, answered 05
// 00, the PASSWD then read as a request that does not read
TEST(Socks5Server, NoByteOfThePasswordStaysInTheReadBuffer) {
    {
        std::lock_guard g(handshake_buffers.m);
        handshake_buffers.left.clear();
    }
    net::detail::socks5_handshake_test_hook.store(&record_handshake_buffer);
    struct Unhook {
        ~Unhook() {
            net::detail::socks5_handshake_test_hook.store(nullptr);
        }
    } const unhook;
    net::socks5::server s;
    s.authenticate = [](const sgcl::string& u, sgcl::string_view pw) { return u == "alice" && pw == "hunter2"; };
    Proxy p(s);
    Proxy closed(net::socks5::server{});   // neither authenticate nor clients, allow_anonymous false: no one served
    Proxy open;                            // allow_anonymous: no authentication chosen
    const std::string greeting("\x05\x01\x02", 3);
    const std::string userpass = std::string("\x01\x05" "alice" "\x07", 8) + "hunter2";
    const std::string other_version = std::string("\x02\x05" "alice" "\x07", 8) + "hunter2";
    const std::string three_methods("\x05\x03\x00\x01\x02", 5);
    std::string many_methods("\x05\xff", 2);   // 255 methods: USER/PASS among bytes of 0x80 and above
    for (int i = 0; i < 255; ++i) {
        many_methods += char(i == 7 ? 0x02 : 0x80 + i % 64);
    }
    struct Case {
        const char* what;
        bool greet;                 // the greeting first, its answer read
        std::string bytes;          // then these, in one write
        const char* secret;
        size_t answer;              // the bytes of the answers then read
        const Proxy* at = nullptr;  // the server: p, the one with authenticate, where none is named
        uint8_t method = 0x02;      // the method the greeting of the bytes is answered with
    };
    const std::vector<Case> cases = {
        {"accepted", true, userpass, "hunter2", 2},
        {"refused by the hook", true, std::string("\x01\x05" "alice" "\x07", 8) + "hunter3", "hunter3", 2},
        {"a sub-negotiation of another version", true, other_version, "hunter2", 0},
        {"a greeting of another version", false, std::string("\x04\x01\x02", 3) + userpass, "hunter2", 0},
        {"the connection ended inside the password", true, std::string("\x01\x05" "alice" "\x07", 8) + "hunte", "hunte", 0},
        {"three methods and the PASSWD in one write, accepted", false, three_methods + userpass, "hunter2", 4},
        {"three methods and the PASSWD in one write, refused", false, three_methods + other_version, "hunter2", 2},
        {"255 methods and the PASSWD in one write, refused", false, many_methods + other_version, "hunter2", 2},
        {"no one served: USER/PASS offered and the PASSWD in one write, 05 FF", false, greeting + userpass, "hunter2", 2, &closed, 0xFF},
        {"authenticate: no authentication offered and the PASSWD in one write, 05 FF", false, std::string("\x05\x01\x00", 3) + userpass, "hunter2", 2, &p, 0xFF},
        {"open: no authentication chosen and the PASSWD in one write, read as a request", false, std::string("\x05\x01\x00", 3) + userpass, "hunter2", 2, &open, 0x00},
    };
    for (const auto& c : cases) {
        const size_t before = handshakes_recorded();
        {
            auto raw = net::tcp::connect((c.at ? *c.at : p).address()).value();
            raw.set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
            if (c.greet) {
                ASSERT_TRUE(raw.write(sgcl::string(greeting)));
                vector<byte> two(2);
                ASSERT_TRUE(raw.read_full(two.as_slice()));
                EXPECT_EQ(uint8_t(two[1]), 0x02) << c.what;
            }
            ASSERT_TRUE(raw.write(sgcl::string(c.bytes)));
            if (c.answer) {
                vector<byte> got(c.answer);
                ASSERT_TRUE(raw.read_full(got.as_slice())) << c.what;   // the greeting's answer, the sub-negotiation's
                if (!c.greet) {
                    EXPECT_EQ(uint8_t(got[1]), c.method) << c.what;   // USER/PASS chosen of the methods offered, or the case's answer
                }
                if (c.answer == 4) {
                    EXPECT_EQ(uint8_t(got[3]), 0x00) << c.what;   // the password accepted
                }
            }
            (void)raw.close();
        }
        ASSERT_TRUE(test_wait::eventually([&] { return handshakes_recorded() > before; })) << c.what;
        std::lock_guard g(handshake_buffers.m);
        EXPECT_FALSE(holds_part_of(handshake_buffers.left.back(), c.secret)) << c.what << ": the password stayed in the read buffer";
    }
}
