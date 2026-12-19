//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Who a socks5::server serves (DESIGN 1465): authenticate or a non-empty
// clients decides; with neither, no one unless the field allow_anonymous says
// so. A refusal answers the greeting 05 FF, no acceptable method (RFC 1928
// §3), and closes: nothing read or started after it, no hook asked, nothing
// dialled. Written so that it builds on the code before the change too,
// where it fails (the old-code check): the field is set and read through
// requires expressions.
#include <tests/types.h>
#include <sgcl/net/ip_set.h>
#include <sgcl/net/socks5.h>

#include <atomic>
#include <chrono>
#include <string>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    template<class S>
    void set_anonymous(S& s, bool v) {
        if constexpr (requires { s.allow_anonymous = v; }) {
            s.allow_anonymous = v;
        }
    }

    template<class S>
    bool anonymous_of(const S& s) {
        if constexpr (requires { bool(s.allow_anonymous); }) {
            return s.allow_anonymous;
        } else {
            return true;   // before the change a server without authenticate served anyone
        }
    }

    // A server on 127.0.0.1 with every hook it may ask before a connection
    // out counted; dial makes the connection out, a target that answers
    struct Proxy {
        std::atomic<int> allowed{0}, dials{0};
        net::socks5::server srv;
        net::listener target;
        net::listener l;
        async::task<expected<void, io::error>> serving;
        bool started = false;

        Proxy() {
            srv.allow = [this](const net::endpoint&, const sgcl::string&) {
                allowed.fetch_add(1);
                return true;
            };
            srv.dial = [this](sgcl::string to, async::stop_token) -> async::task<expected<net::connection, io::error>> {
                dials.fetch_add(1);
                co_return co_await net::tcp::async_connect(to);
            };
            target = net::tcp::listen("127.0.0.1:0").value();   // the connection out only reaches its backlog
            // a relay to that silent target, its client gone, ends at the
            // idle limit: 5 s, not the default 10 min, so that the code
            // before the change, which relays the default test's CONNECT,
            // fails within the run's cap (its shutdown waited the limit)
            srv.idle_timeout = std::chrono::seconds(5);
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
            (void)target.close();
        }

        int asked() const {
            return allowed.load() + dials.load();
        }

        uint16_t target_port() const {
            return target.local_endpoint().port();
        }
    };

    // The bytes written in one write, then what the server answered before
    // it closed, or the first `enough` bytes of it (a read of 30 s a net,
    // RULES): a refusal's two bytes and its close read with enough 3, so that
    // a server that serves (the code before the change) answers in time too
    std::string exchange(const Proxy& p, const std::string& bytes, size_t enough) {
        auto c = net::tcp::connect(p.l.local_endpoint()).value();
        (void)c.write(sgcl::string(bytes));   // a refused client's write may meet the close
        c.set_read_deadline(sgcl::clock::now() + 30s);
        std::string got;
        sgcl::vector<byte> buf(64);
        while (got.size() < enough) {
            auto r = c.read(span<byte>(buf.data(), buf.size()));
            if (!r || *r == 0) {
                break;
            }
            got.append(reinterpret_cast<const char*>(buf.data()), *r);
        }
        (void)c.close();
        return got;
    }

    // A CONNECT to 127.0.0.1:port (RFC 1928 §4)
    std::string connect_request(uint16_t port) {
        return std::string("\x05\x01\x00\x01\x7f\x00\x00\x01", 8) + char(port >> 8) + char(port & 0xFF);
    }

    // RFC 1929: VER 1, the user, the password
    std::string userpass(const std::string& u, const std::string& p) {
        return std::string(1, '\x01') + char(u.size()) + u + char(p.size()) + p;
    }

    const std::string NoAuth("\x05\x01\x00", 3);
    const std::string UserPass("\x05\x01\x02", 3);
    const std::string Refused("\x05\xff", 2);
}

// The default: neither authenticate nor clients, the field false. Every
// greeting, whichever methods it offers, answered 05 FF and the connection
// closed: the CONNECT sent with it never read, no hook asked, nothing dialled.
// The PASSWD the second client sends behind its greeting is not left in the
// server's read buffer: Socks5Server.NoByteOfThePasswordStaysInTheReadBuffer
// checks that road with the handshake's buffer hook, which one test of the
// program holds at a time
TEST(Socks5Anonymous, TheDefaultServesNoOne) {
    Proxy p;
    EXPECT_FALSE(anonymous_of(p.srv));
    p.start();
    EXPECT_EQ(exchange(p, NoAuth + connect_request(p.target_port()), 3), Refused);
    EXPECT_EQ(exchange(p, UserPass + userpass("alice", "secret") + connect_request(p.target_port()), 3), Refused);
    EXPECT_EQ(exchange(p, std::string("\x05\x02\x00\x02", 4), 3), Refused);
    EXPECT_EQ(p.asked(), 0);
    EXPECT_EQ(p.srv.connections(), 0u);
}

// The field true: every client served, as before the change
TEST(Socks5Anonymous, TheFieldServesAnyone) {
    Proxy p;
    set_anonymous(p.srv, true);
    EXPECT_TRUE(anonymous_of(p.srv));
    net::socks5::server copy = p.srv;   // a copy of the server copies its fields
    EXPECT_TRUE(anonymous_of(copy));
    p.start();
    const std::string answer = exchange(p, NoAuth + connect_request(p.target_port()), 12);
    ASSERT_EQ(answer.size(), 12u);
    EXPECT_EQ(answer.substr(0, 4), std::string("\x05\x00\x05\x00", 4));   // the method, then the CONNECT succeeded
    EXPECT_EQ(p.dials.load(), 1);
}

// authenticate set: it alone decides, the field at either value: a client
// without the method refused as before (05 FF), one with the credentials
// served, one with wrong ones refused after RFC 1929's reply
TEST(Socks5Anonymous, AnAuthenticateDecidesWhateverTheField) {
    for (bool field : {false, true}) {
        Proxy p;
        set_anonymous(p.srv, field);
        p.srv.authenticate = [](const sgcl::string& u, string_view pw) { return u == "alice" && pw == "secret"; };
        p.start();
        EXPECT_EQ(exchange(p, NoAuth + connect_request(p.target_port()), 3), Refused) << field;
        EXPECT_EQ(exchange(p, UserPass + userpass("alice", "wrong"), 5), std::string("\x05\x02\x01\x01", 4)) << field;
        EXPECT_EQ(p.asked(), 0) << field;
        const std::string answer = exchange(p, UserPass + userpass("alice", "secret") + connect_request(p.target_port()), 14);
        ASSERT_EQ(answer.size(), 14u) << field;
        EXPECT_EQ(answer.substr(0, 6), std::string("\x05\x02\x01\x00\x05\x00", 6)) << field;
        EXPECT_EQ(p.dials.load(), 1) << field;
    }
}

// clients set: the access by address decides, the field at either value: a
// client of the set served without credentials, one outside it closed at the
// accept with nothing written
TEST(Socks5Anonymous, ClientsDecideWhateverTheField) {
    for (bool field : {false, true}) {
        {
            Proxy p;
            set_anonymous(p.srv, field);
            p.srv.clients = net::ip_set{net::ip_network(net::ip_address::loopback_v4(), 8)};
            p.start();
            EXPECT_EQ(exchange(p, NoAuth + connect_request(p.target_port()), 12).size(), 12u) << field;
            EXPECT_EQ(p.dials.load(), 1) << field;
        }
        Proxy p;
        set_anonymous(p.srv, field);
        p.srv.clients = net::ip_set{net::ip_network(net::ip_address("10.0.0.0"), 8)};
        p.start();
        EXPECT_EQ(exchange(p, NoAuth + connect_request(p.target_port()), 1), "") << field;
        EXPECT_EQ(p.asked(), 0) << field;
    }
}
