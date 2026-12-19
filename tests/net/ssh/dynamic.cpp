//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Dynamic forwarding (ssh -D): client::serve_socks5 against the module's
// own server and OpenSSH's sshd (skipped where there is none), with the
// module's SOCKS5 client and curl's through it.
#include <tests/net/capped_starts.h>
#include <tests/net/ssh/helpers.h>

#include <sgcl/net/socks5.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace sgcl_ssh_test;
using namespace std::chrono_literals;

namespace {
    std::string run_out(const std::string& cmd) {
        return test_helpers::output_of(cmd);
    }

    // An HTTP-ish target: one line answered and the connection closed
    async::task<> hello_loop(net::listener l) {
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                co_return;
            }
            async::go([](net::connection c) -> async::task<> {
                sgcl::vector<byte> buf(1024);   // an async read keeps its buffer: a managed one
                (void)co_await c.async_read(buf.as_slice());
                std::string r = "HTTP/1.1 200 OK\r\nContent-Length: 6\r\nConnection: close\r\n\r\nhello\n";
                (void)co_await c.async_write(sgcl::string(r));
                (void)c.close();
            }(*c));
        }
    }

    // The echo at echo_port holds both loopbacks: the name below is resolved
    // by the SSH server, either address the echo's (DESIGN 1482)
    void check_dynamic(const net::ssh::client& c, uint16_t echo_port) {
        auto l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(c.async_serve_socks5(l));
        auto conn = net::socks5::connect(l.local_endpoint().to_string(), sgcl::string("127.0.0.1:" + std::to_string(echo_port)));
        ASSERT_TRUE(conn) << text(conn.error().message());
        EXPECT_EQ(round_trip(*conn, "through ssh -D"), "through ssh -D");
        (void)conn->close();
        // a name the SSH server resolves
        // lint-rules-grep: ok the name the SSH server resolves is the point; the target holds both loopbacks at its port (DESIGN 1482)
        auto named = net::socks5::connect(l.local_endpoint().to_string(), sgcl::string("localhost:" + std::to_string(echo_port)));
        ASSERT_TRUE(named) << text(named.error().message());
        EXPECT_EQ(round_trip(*named, "by name"), "by name");
        (void)named->close();
        // a target the server cannot reach: the SOCKS reply says so
        auto refused = net::socks5::connect(l.local_endpoint().to_string(), sgcl::string("127.0.0.1:1"));
        EXPECT_FALSE(refused);
        auto site = sgcl_test::listen_both_loopbacks();   // the name the server resolves: either address is the site's (DESIGN 1482)
        if (site.ok && test_helpers::have_tool("curl")) {
            async::go(hello_loop(site.v4));
            if (site.v6) {   // empty on a host without an IPv6 loopback
                async::go(hello_loop(site.v6));
            }
            // lint-rules-grep: ok the name the SSH server resolves is the point; the target holds both loopbacks at its port (DESIGN 1482)
            std::string out = run_out("curl -s --max-time 10 --socks5-hostname 127.0.0.1:" + std::to_string(l.local_endpoint().port()) + " http://localhost:" +
                                      std::to_string(site.port) + "/");
            EXPECT_EQ(out, "hello\n");
        }
        if (site.ok) {
            (void)site.v4.close();
            if (site.v6) {
                (void)site.v6.close();
            }
        }
        // the end of the SSH connection ends the proxy, without an error
        (void)c.close();
        auto r = serving.wait();
        EXPECT_TRUE(r) << text(r.error().message());
    }
}

TEST(SshDynamic, AgainstTheModulesServer) {
    EchoServer echo(EchoServer::BothLoopbacks{});
    if (echo.port == 0) {
        GTEST_SKIP() << "no port held on 127.0.0.1 and [::1]";
    }
    net::ssh::server srv = echo_server();
    srv.allow_direct_tcpip = [](const sgcl::string&, const sgcl::string&, uint16_t port) { return port != 1; };
    LocalServer s(srv);
    auto c = *net::ssh::client::connect(s.address(), client_options());
    check_dynamic(c, echo.port);
}

TEST(SshDynamic, TheProgramsListenerAndCredentials) {
    EchoServer echo;
    net::ssh::server srv = echo_server();
    srv.allow_direct_tcpip = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
    LocalServer s(srv);
    auto c = *net::ssh::client::connect(s.address(), client_options());
    auto l = net::tcp::listen("127.0.0.1:0").value();
    net::socks5::server proxy;
    proxy.authenticate = [](const sgcl::string& u, sgcl::string_view p) { return u == "me" && p == "pw"; };
    auto serving = async::spawn(c.async_serve_socks5(l, proxy));
    net::socks5::options o;
    o.username = "me";
    o.password = "pw";
    auto conn = net::socks5::connect(l.local_endpoint().to_string(), sgcl::string("127.0.0.1:" + std::to_string(echo.port)), o);
    ASSERT_TRUE(conn) << text(conn.error().message());
    EXPECT_EQ(round_trip(*conn, "with credentials"), "with credentials");
    EXPECT_FALSE(net::socks5::connect(l.local_endpoint().to_string(), sgcl::string("127.0.0.1:" + std::to_string(echo.port))));
    // the listener closed by the program: server_closed, the SSH connection goes on
    (void)l.close();
    auto r = serving.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), net::errc::server_closed);
    EXPECT_TRUE(c.dial(sgcl::string("127.0.0.1:" + std::to_string(echo.port))));
    (void)c.close();
}

TEST(SshDynamic, AgainstOpenSshSshd) {
    if (!have("/usr/sbin/sshd")) {
        GTEST_SKIP() << "no sshd";
    }
    Sshd sshd;
    if (!sshd.running) {
        GTEST_SKIP() << "sshd did not start";
    }
    EchoServer echo(EchoServer::BothLoopbacks{});
    if (echo.port == 0) {
        GTEST_SKIP() << "no port held on 127.0.0.1 and [::1]";
    }
    auto o = client_options();
    o.user = sgcl::string(user_name());
    auto c = net::ssh::client::connect(sshd.address(), o);
    ASSERT_TRUE(c) << text(c.error().message());
    check_dynamic(*c, echo.port);
}

namespace {
    // A SOCKS5 greeting offering no authentication (RFC 1928 §3): whether
    // the proxy answered it (05 00), the connection kept for a CONNECT; a
    // read of 30 s a net for an answer that comes (RULES, tests under load)
    bool greeted(const net::connection& c) {
        const uint8_t hello[] = {0x05, 0x01, 0x00};
        if (!c.write(span<const byte>(reinterpret_cast<const byte*>(hello), sizeof hello))) {
            return false;
        }
        c.set_read_deadline(sgcl::clock::now() + 30s);
        uint8_t got[2];
        auto r = c.read_full(span<byte>(reinterpret_cast<byte*>(got), 2));
        return r && *r == 2 && got[0] == 0x05 && got[1] == 0x00;
    }

    // 101 clients of 127.0.0.1 held at once on the proxy of the port, each
    // greeted: past socks5::server's default share of 100
    void hold_101(uint16_t port) {
        sgcl::vector<net::connection> held;
        for (int i = 0; i < 101; ++i) {
            for (const auto until = std::chrono::steady_clock::now() + 30s;;) {   // the address form's proxy listens in its own time
                auto c = net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(port)));
                if (c || std::chrono::steady_clock::now() >= until) {
                    held.push_back(c ? *c : net::connection());
                    break;
                }
                std::this_thread::sleep_for(20ms);
            }
            EXPECT_TRUE(held.back() && greeted(held.back())) << i;
        }
        for (auto& c : held) {
            (void)c.close();
        }
    }
}

// The forms of serve_socks5 that take no server serve every client of the
// local proxy, 127.0.0.1, with no share of one address (DESIGN 1144, the
// coordinator's decision): 101 clients held at once, the address form and
// the listener form. Before, their default socks5::server's share of 100
// was the whole forward's cap: the 101st closed at once. A server the
// program passes is taken as given: its share of 2 closes the third
TEST(SshDynamic, TheDefaultProxyHasNoShareOfOneAddress) {
    EchoServer echo;
    net::ssh::server srv = echo_server();
    srv.allow_direct_tcpip = [](const sgcl::string&, const sgcl::string&, uint16_t) { return true; };
    LocalServer s(srv);
    auto c = *net::ssh::client::connect(s.address(), client_options());
    {
        auto l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(c.async_serve_socks5(l));
        hold_101(l.local_endpoint().port());
        (void)l.close();
        auto r = serving.wait();
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), net::errc::server_closed);
    }
    uint16_t port = 0;
    {
        auto l = net::tcp::listen("127.0.0.1:0").value();   // a free port of a moment, for the address form
        port = l.local_endpoint().port();
        (void)l.close();
    }
    auto by_address = async::spawn(c.async_serve_socks5(sgcl::string("127.0.0.1:" + std::to_string(port))));
    hold_101(port);
    {
        auto l = net::tcp::listen("127.0.0.1:0").value();
        net::socks5::server proxy;
        proxy.allow_anonymous = true;   // open: form 5 takes the program's server as given (DESIGN 1465)
        proxy.max_connections_per_address = 2;
        auto serving = async::spawn(c.async_serve_socks5(l, proxy));
        auto a = net::tcp::connect(l.local_endpoint()).value();
        auto b = net::tcp::connect(l.local_endpoint()).value();
        EXPECT_TRUE(greeted(a));
        EXPECT_TRUE(greeted(b));
        auto third = net::tcp::connect(l.local_endpoint()).value();
        EXPECT_FALSE(greeted(third));   // closed at once, as the program's server says
        (void)a.close();
        (void)b.close();
        (void)third.close();
        (void)l.close();
        (void)serving.wait();
    }
    (void)c.close();   // the SSH connection's end ends the address form's proxy, without an error
    auto r = by_address.wait();
    EXPECT_TRUE(r) << text(r.error().message());
}
