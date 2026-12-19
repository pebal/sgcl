//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The server the forms of client::serve_socks5 without one run (DESIGN
// 1465): this machine's clients alone, judged per client. Written so that it
// builds on the code before the change too, where it fails (the old-code
// check): the fields and the access it reads are asked for by requires
// expressions.
#include <tests/net/ssh/helpers.h>

#include <sgcl/io/file.h>
#include <sgcl/io/path.h>
#include <sgcl/net/interface.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/socks5.h>
#include <src/net/socks5_server_state.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

using namespace sgcl_ssh_test;
using namespace std::chrono_literals;

namespace {
    // The default server, through the test's access. In round 1 of the
    // package there were two, chosen by the listener (the TCP one stands for
    // it here); before the package none, a plain server
    template<class A = net::ssh::detail::ClientAccess>
    net::socks5::server default_proxy() {
        if constexpr (requires { A::default_socks5(); }) {
            return A::default_socks5();
        } else if constexpr (requires { A::default_socks5(false); }) {
            return A::default_socks5(false);
        } else {
            return net::socks5::server();
        }
    }

    // Whether the server also serves a Unix socket's own clients, the
    // library's setting (false where it does not exist)
    template<class I = net::detail::Socks5ServerImpl>
    bool unix_peers_of(const net::socks5::server& s) {
        if constexpr (requires(const I& i) { bool(i.unix_peers); }) {
            return static_cast<const I&>(*net::detail::Socks5ServerAccess::impl(s)).unix_peers;
        } else {
            return false;
        }
    }

    // A server that serves anyone, where the field exists
    template<class S>
    void open_to_anyone(S& s) {
        if constexpr (requires { s.allow_anonymous = true; }) {
            s.allow_anonymous = true;
        }
    }

    template<class S>
    bool anonymous_of(const S& s) {
        if constexpr (requires { bool(s.allow_anonymous); }) {
            return s.allow_anonymous;
        } else {
            return false;
        }
    }
}
namespace {
    // A greeting and a CONNECT to 127.0.0.1:port in one write (RFC 1928 §3,
    // §4), behind the bytes `before` (a PROXY header), then what the proxy
    // answers: the bytes it wrote before it closed, empty when it closed at
    // once (a read of 30 s a net, RULES)
    std::string greet_and_connect(const net::connection& c, uint16_t port, const std::string& before = std::string()) {
        const uint8_t socks[] = {0x05, 0x01, 0x00, 0x05, 0x01, 0x00, 0x01, 127, 0, 0, 1, uint8_t(port >> 8), uint8_t(port)};
        const std::string ask = before + std::string(reinterpret_cast<const char*>(socks), sizeof socks);
        (void)c.write(span<const byte>(reinterpret_cast<const byte*>(ask.data()), ask.size()));   // may meet the close already
        c.set_read_deadline(sgcl::clock::now() + 30s);
        std::string got;
        uint8_t buf[64];
        for (;;) {
            auto r = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
            if (!r || *r == 0) {
                return got;
            }
            got.append(reinterpret_cast<const char*>(buf), *r);
            if (got.size() >= 12) {
                return got;   // 05 00, then the CONNECT's reply of 10 bytes: served
            }
        }
    }

    // A v4 address of this machine that is no loopback, from an interface
    // that is up: a client connecting to it from it comes from that address
    optional<net::ip_address> outside_address() {
        auto all = net::interfaces();
        if (!all) {
            return nullopt;
        }
        for (const auto& i : *all) {
            if (!i.up || i.loopback) {
                continue;
            }
            for (const auto& n : i.addresses) {
                if (n.address().is_v4() && !n.address().is_loopback()) {
                    return n.address();
                }
            }
        }
        return nullopt;
    }
}

// The forms of serve_socks5 that take no server serve this machine's clients
// alone (DESIGN 1465, option B): their server's clients are the loopback
// networks, 127.0.0.0/8 and ::1, and it has no allow_anonymous. A client of
// the loopback is served by the listener form and the address form; a client
// from this machine's own address outside the loopback, where it has one, is
// closed at the accept with nothing written and no channel asked of the SSH
// server (its allow_direct_tcpip counts); the default server's clients are
// read through the test's access too, so that the check stands on a machine
// without such an address. A Unix socket's own client, which has no address,
// is served too: the default server's library setting (unix_peers), never
// allow_anonymous (round 2; JudgesAProxyListenersClientsByTheirHeader for a
// PROXY listener over a Unix socket). A server the program passes is taken as
// given (form 5)
TEST(SshDefaultProxy, ServesThisMachineAlone) {
    EchoServer echo;
    std::atomic<int> dials{0};
    net::ssh::server srv = echo_server();
    srv.allow_direct_tcpip = [&dials](const sgcl::string&, const sgcl::string&, uint16_t) {
        dials.fetch_add(1);
        return true;
    };
    LocalServer s(srv);
    auto c = *net::ssh::client::connect(s.address(), client_options());
    {
        // the default server, read: the loopback networks, nothing else, and closed to the rest
        auto proxy = default_proxy();
        EXPECT_FALSE(anonymous_of(proxy));
        EXPECT_FALSE(proxy.authenticate);
        EXPECT_TRUE(proxy.clients.contains(net::ip_address::loopback_v4()));
        EXPECT_TRUE(proxy.clients.contains(net::ip_address("127.255.255.254")));
        EXPECT_TRUE(proxy.clients.contains(net::ip_address::loopback_v6()));
        EXPECT_FALSE(proxy.clients.contains(net::ip_address("10.0.0.1")));
        EXPECT_FALSE(proxy.clients.contains(net::ip_address("128.0.0.1")));
        EXPECT_FALSE(proxy.clients.contains(net::ip_address("::2")));
        EXPECT_FALSE(proxy.clients.contains(net::ip_address()));
        EXPECT_EQ(proxy.max_connections_per_address, 0u);
        // and a Unix socket's own clients, by the library's setting
        EXPECT_TRUE(unix_peers_of(proxy));
    }
    // form 3, a listener of every interface: the loopback client served, an outside one closed
    {
        auto l = net::tcp::listen("0.0.0.0:0").value();
        const uint16_t port = l.local_endpoint().port();
        auto serving = async::spawn(c.async_serve_socks5(l));
        auto near = net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(port))).value();
        const std::string answer = greet_and_connect(near, echo.port);
        ASSERT_EQ(answer.size(), 12u);
        EXPECT_EQ(answer.substr(0, 4), std::string("\x05\x00\x05\x00", 4));   // the method, then the CONNECT succeeded
        EXPECT_EQ(round_trip(near, "near"), "near");
        (void)near.close();
        EXPECT_EQ(dials.load(), 1);
        if (auto outside = outside_address()) {
            auto far = net::tcp::connect(sgcl::string(std::string(outside->to_string().as_string_view()) + ":" + std::to_string(port)));
            ASSERT_TRUE(far) << text(far.error().message());
            EXPECT_TRUE(far->remote_endpoint().address() == *outside);
            EXPECT_EQ(greet_and_connect(*far, echo.port), "");   // closed at the accept: nothing written
            (void)far->close();
            EXPECT_EQ(dials.load(), 1);   // and nothing relayed: no channel asked
        } else {
            std::printf("no address outside the loopback here: the default server's clients read above stand for the outside client\n");
        }
        (void)l.close();
        auto r = serving.wait();
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), net::errc::server_closed);
    }
    // form 1, an address: the loopback client served
    {
        const uint16_t port = free_port();
        auto by_address = async::spawn(c.async_serve_socks5(sgcl::string("127.0.0.1:" + std::to_string(port))));
        net::connection near;
        for (const auto until = std::chrono::steady_clock::now() + 30s; !near && std::chrono::steady_clock::now() < until;) {
            auto made = net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(port)));   // the address form listens in its own time
            if (made) {
                near = *made;
            } else {
                std::this_thread::sleep_for(20ms);
            }
        }
        ASSERT_TRUE(near);
        EXPECT_EQ(greet_and_connect(near, echo.port).size(), 12u);
        EXPECT_EQ(round_trip(near, "by address"), "by address");
        (void)near.close();
        EXPECT_EQ(dials.load(), 2);
        // the address form's proxy ends with the SSH connection, below
        // form 3 over a Unix listener: its client served (this machine's alone)
        auto dir = io::make_temp_dir("/tmp", "u");   // a socket's path is at most 103 bytes on macOS
        ASSERT_TRUE(dir);
        auto removed = sgcl_test::TempDir::adopt(dir->str());   // on every outcome
        const sgcl::string path = io::path::join(*dir, "s");
        auto ul = net::unix_domain::listen(path);
        ASSERT_TRUE(ul) << text(ul.error().message());
        auto serving = async::spawn(c.async_serve_socks5(*ul));
        auto local = net::unix_domain::connect(path);
        ASSERT_TRUE(local);
        const std::string answer = greet_and_connect(*local, echo.port);
        ASSERT_EQ(answer.size(), 12u);
        EXPECT_EQ(answer.substr(0, 4), std::string("\x05\x00\x05\x00", 4));
        EXPECT_EQ(round_trip(*local, "over a unix socket"), "over a unix socket");
        (void)local->close();
        EXPECT_EQ(dials.load(), 3);
        (void)ul->close();
        (void)serving.wait();
        // form 5, the program's server as given: an open one serves the Unix client
        auto ul5 = net::unix_domain::listen(io::path::join(*dir, "t"));
        ASSERT_TRUE(ul5);
        net::socks5::server proxy;
        open_to_anyone(proxy);
        auto serving5 = async::spawn(c.async_serve_socks5(*ul5, proxy));
        auto local5 = net::unix_domain::connect(io::path::join(*dir, "t"));
        ASSERT_TRUE(local5);
        EXPECT_EQ(greet_and_connect(*local5, echo.port).size(), 12u);
        (void)local5->close();
        EXPECT_EQ(dials.load(), 4);
        (void)ul5->close();
        (void)serving5.wait();
        (void)c.close();
        auto r = by_address.wait();
        EXPECT_TRUE(r) << text(r.error().message());
    }
}

// A PROXY listener over a Unix socket (proxy_protocol::listen; its path() is
// the socket's) given to the listener form: its clients are judged by the
// address their header gives, never by the listener (DESIGN 1465, round 2,
// the re-review's R1-D1, which round 1 served from any host). A header naming
// 192.0.2.7 (TEST-NET-1, RFC 5737): closed at the accept, nothing written, no
// channel asked of the SSH server (its allow_direct_tcpip counts); one naming
// 127.0.0.1: served; a header with no address, v1's UNKNOWN or v2's LOCAL
// (the PROXY protocol's text: the connection's own endpoints then stand,
// which over a Unix socket are none): closed, since a balancer may send such
// a header for a client of any host; a client of the socket with no header,
// where the listener does not require one: the socket's own, served
TEST(SshDefaultProxy, JudgesAProxyListenersClientsByTheirHeader) {
    EchoServer echo;
    std::atomic<int> dials{0};
    net::ssh::server srv = echo_server();
    srv.allow_direct_tcpip = [&dials](const sgcl::string&, const sgcl::string&, uint16_t) {
        dials.fetch_add(1);
        return true;
    };
    LocalServer s(srv);
    auto c = *net::ssh::client::connect(s.address(), client_options());
    auto dir = io::make_temp_dir("/tmp", "p");   // a socket's path is at most 103 bytes on macOS
    ASSERT_TRUE(dir);
    auto removed = sgcl_test::TempDir::adopt(dir->str());   // on every outcome
    const sgcl::string path = io::path::join(*dir, "s");
    auto ul = net::unix_domain::listen(path);
    ASSERT_TRUE(ul) << text(ul.error().message());
    auto pl = net::proxy_protocol::listen(*ul);
    ASSERT_TRUE(pl) << text(pl.error().message());
    EXPECT_FALSE(pl->path().empty());   // read as a Unix listener by round 1
    auto serving = async::spawn(c.async_serve_socks5(*pl));
    // the v2 signature (12 bytes), then version 2 and LOCAL (0x20), family and
    // transport UNSPEC (0x00), no address block (length 0)
    const std::string v2_local("\r\n\r\n\0\r\nQUIT\n\x20\x00\x00\x00", 16);
    struct Case {
        const char* name;
        std::string header;
        bool served;
    };
    const Case cases[] = {
        {"a header naming 192.0.2.7", "PROXY TCP4 192.0.2.7 10.0.0.1 40000 1080\r\n", false},
        {"a header naming 127.0.0.1", "PROXY TCP4 127.0.0.1 127.0.0.1 40000 1080\r\n", true},
        {"v1 UNKNOWN, no address", "PROXY UNKNOWN\r\n", false},
        {"v2 LOCAL, no address", v2_local, false},
    };
    int served = 0;
    for (const auto& k : cases) {
        SCOPED_TRACE(k.name);
        auto client = net::unix_domain::connect(path);
        ASSERT_TRUE(client);
        const std::string answer = greet_and_connect(*client, echo.port, k.header);
        if (k.served) {
            ASSERT_EQ(answer.size(), 12u);
            EXPECT_EQ(answer.substr(0, 4), std::string("\x05\x00\x05\x00", 4));   // the method, then the CONNECT succeeded
            EXPECT_EQ(round_trip(*client, "through the balancer"), "through the balancer");
            ++served;
        } else {
            EXPECT_EQ(answer, "");   // closed at the accept: nothing written
        }
        (void)client->close();
        EXPECT_EQ(dials.load(), served);   // a channel asked for the served alone
    }
    (void)pl->close();
    auto r = serving.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), net::errc::server_closed);
    // a listener that takes a client without a header (over a Unix socket the
    // listener allows it): that client is the socket's own, served
    const sgcl::string path2 = io::path::join(*dir, "t");
    auto ul2 = net::unix_domain::listen(path2);
    ASSERT_TRUE(ul2);
    auto pl2 = net::proxy_protocol::listen(*ul2, net::proxy_protocol::options{.required = false});
    ASSERT_TRUE(pl2) << text(pl2.error().message());
    auto serving2 = async::spawn(c.async_serve_socks5(*pl2));
    auto plain = net::unix_domain::connect(path2);
    ASSERT_TRUE(plain);
    EXPECT_EQ(greet_and_connect(*plain, echo.port).size(), 12u);
    EXPECT_EQ(round_trip(*plain, "no header"), "no header");
    (void)plain->close();
    EXPECT_EQ(dials.load(), served + 1);
    (void)pl2->close();
    (void)serving2.wait();
    (void)c.close();
}
