//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns::name_server's share of one peer address in its TCP and TLS
// connections (max_connections_per_address, DESIGN 1102; the mail servers'
// shape of DESIGN 1044): one past it closed at once, as one past
// max_connections. A client is the connection's remote address without its
// port. The loopback of this machine has no 127.0.0.2 bound by default, so
// the test that needs two clients names them through a listener of the
// PROXY protocol (proxy_protocol::listen), whose connections' address is
// the header's source, as the field's comment says the share counts.
#include <tests/net/dns_server/name_server_common.h>
#include <tests/common/temp_dir.h>
#include <sgcl/io/file.h>
#include <sgcl/io/path.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/socket.h>

#include <chrono>
#include <string>
#include <thread>
#include <vector>

using namespace ns_test;
using namespace std::chrono_literals;

namespace {
    dns::name_server answering(size_t max_connections, size_t share) {
        dns::name_server ns;
        ns.max_connections = max_connections;
        ns.max_connections_per_address = share;
        ns.idle_timeout = std::chrono::minutes(10);   // the connections held idle stay open under any load (its 10 s closed the first ones, and the 101st was answered: review T1)
        ns.put_zone(dns::zone("t.test.", {rr("www.t.test. 60 A 192.0.2.1")}));
        return ns;
    }

    // A question on a kept connection (its length first): whether its
    // answer came, the connection left open; a read of 30 s a net for an
    // answer that comes (RULES, tests under load), not a measure
    bool answered(const net::connection& c) {
        auto q = query_bytes({.name = "www.t.test.", .type = 1});
        std::vector<uint8_t> framed(q.size() + 2);
        framed[0] = uint8_t(q.size() >> 8);
        framed[1] = uint8_t(q.size());
        std::copy(q.begin(), q.end(), framed.begin() + 2);
        if (!c.write(span<const byte>(reinterpret_cast<const byte*>(framed.data()), framed.size()))) {
            return false;
        }
        c.set_read_deadline(sgcl::clock::now() + 30s);
        uint8_t head[2];
        auto r = c.read_full(span<byte>(reinterpret_cast<byte*>(head), 2));
        if (!r || *r != 2) {
            return false;
        }
        const size_t len = size_t(head[0]) << 8 | head[1];
        std::vector<uint8_t> in(len);
        r = c.read_full(span<byte>(reinterpret_cast<byte*>(in.data()), len));
        if (!r || *r != len) {
            return false;
        }
        return read_reply(in.data(), len).data(dns::type::a) == std::vector<std::string>{"192.0.2.1"};
    }

    // Closed by the server with nothing read, as past max_connections (the
    // read's 30 s a net for a close that never comes)
    bool refused(const net::connection& c) {
        auto q = query_bytes({.name = "www.t.test.", .type = 1});
        std::vector<uint8_t> framed(q.size() + 2);
        framed[0] = uint8_t(q.size() >> 8);
        framed[1] = uint8_t(q.size());
        std::copy(q.begin(), q.end(), framed.begin() + 2);
        (void)c.write(span<const byte>(reinterpret_cast<const byte*>(framed.data()), framed.size()));
        c.set_read_deadline(sgcl::clock::now() + 30s);
        uint8_t b[2];
        auto r = c.read(span<byte>(reinterpret_cast<byte*>(b), 2));
        return r ? *r == 0 : r.error().code() != std::errc::timed_out;
    }

    // A connection of a new client answered once the server has seen an
    // earlier one's end, in its own time: tried again for a while (30 s a
    // net, RULES, tests under load, not a measure)
    template<class Connect>
    bool answered_in_time(Connect connect) {
        for (const auto until = std::chrono::steady_clock::now() + 30s; std::chrono::steady_clock::now() < until;) {
            net::connection d = connect();
            const bool ok = d && answered(d);
            (void)d.close();
            if (ok) {
                return true;
            }
            std::this_thread::sleep_for(50ms);
        }
        return false;
    }

    // A connection through the PROXY protocol naming the source address
    net::connection from(const net::listener& l, const char* source) {
        net::proxy_protocol::header h;
        h.source = net::endpoint(net::ip_address(source), 51000);
        h.destination = net::endpoint("192.0.2.200:53");
        auto c = net::proxy_protocol::connect(l.local_endpoint().to_string(), h);
        EXPECT_TRUE(c) << c.error().message().as_string_view();
        return c ? *c : net::connection();
    }

    // The server serving the listener for as long as the object lives
    struct Serving {
        dns::name_server ns;
        net::listener l;
        async::task<expected<void, io::error>> serving;

        Serving(const dns::name_server& server, const net::listener& listener)
        : ns(server)
        , l(listener) {
            serving = async::spawn(ns.async_serve(l));
        }

        ~Serving() {
            ns.close();
            (void)serving.wait();
        }
    };
}

// The default: a share of 100 (a resolver reuses its connections, RFC 7766
// §6.2), the limit of before
TEST(DnsPerAddress_Tests, TheDefaults) {
    dns::name_server ns;
    EXPECT_EQ(ns.max_connections_per_address, 100u);
    EXPECT_EQ(ns.max_connections, 1000u);   // DESIGN 1248 (before: 10000)
}

// A share of 2: the third connection of 127.0.0.1 closed at once, nothing
// read, as one past max_connections (before: answered); the two keep
// their answers; once one ends, a new one of the address is answered
TEST(DnsPerAddress_Tests, AtTheShare) {
    Served s(answering(100, 2));
    ASSERT_TRUE(s.ok());
    const sgcl::string at(s.address());
    auto a = net::tcp::connect(at).value();
    auto b = net::tcp::connect(at).value();
    ASSERT_TRUE(answered(a));
    ASSERT_TRUE(answered(b));
    auto c = net::tcp::connect(at).value();
    EXPECT_TRUE(refused(c));
    (void)c.close();
    EXPECT_TRUE(answered(b));
    (void)a.close();
    EXPECT_TRUE(answered_in_time([&] { return net::tcp::connect(at).value(); }));
    (void)b.close();
}

// max_connections first, the share second, and a connection the share
// refuses takes no place of max_connections: with three places and a share
// of 2, the third connection of 192.0.2.1 is closed, one of 192.0.2.2
// takes the third place, one of 192.0.2.3 is closed by max_connections.
// Through a listener of the PROXY protocol the address counted is the
// header's source
TEST(DnsPerAddress_Tests, TheRefusedTakeNoPlaceOfMaxConnections) {
    auto l = net::proxy_protocol::listen("127.0.0.1:0");
    ASSERT_TRUE(l) << l.error().message().as_string_view();
    Serving s(answering(3, 2), *l);
    auto a = from(*l, "192.0.2.1");
    auto b = from(*l, "192.0.2.1");
    ASSERT_TRUE(answered(a));
    ASSERT_TRUE(answered(b));
    auto c = from(*l, "192.0.2.1");
    EXPECT_TRUE(refused(c));   // before: answered
    (void)c.close();
    auto d = from(*l, "192.0.2.2");
    EXPECT_TRUE(answered(d));   // the third place was free
    auto e = from(*l, "192.0.2.3");
    EXPECT_TRUE(refused(e));   // past max_connections
    (void)e.close();
    // a's place given back: one of its address answered again
    (void)a.close();
    EXPECT_TRUE(answered_in_time([&] { return from(*l, "192.0.2.1"); }));
    (void)b.close();
    (void)d.close();
}

// Zero is no share: five connections of one address answered where a share
// of 2 closes the third (AtTheShare)
TEST(DnsPerAddress_Tests, ZeroIsNoShare) {
    Served s(answering(100, 0));
    ASSERT_TRUE(s.ok());
    const sgcl::string at(s.address());
    sgcl::vector<net::connection> held;
    for (int i = 0; i < 5; ++i) {
        held.push_back(net::tcp::connect(at).value());
        EXPECT_TRUE(answered(held.back())) << i;
    }
    for (auto& c : held) {
        (void)c.close();
    }
}

// The default share of 100: the 101st connection of 127.0.0.1 closed at
// once (before: answered, up to max_connections' 10 000)
TEST(DnsPerAddress_Tests, TheDefaultShareOf100) {
    dns::name_server ns;
    ns.idle_timeout = std::chrono::minutes(10);   // as answering(): the 100 held stay open under any load
    ns.put_zone(dns::zone("t.test.", {rr("www.t.test. 60 A 192.0.2.1")}));
    Served s(ns);
    ASSERT_TRUE(s.ok());
    const sgcl::string at(s.address());
    sgcl::vector<net::connection> held;
    for (int i = 0; i < 100; ++i) {
        held.push_back(net::tcp::connect(at).value());
        ASSERT_TRUE(answered(held.back())) << i;
    }
    auto past = net::tcp::connect(at).value();
    EXPECT_TRUE(refused(past));
    (void)past.close();
    for (auto& c : held) {
        (void)c.close();
    }
}

// A connection without an IP address (a Unix socket's) counts in no
// address: two of them answered with a share of 1
TEST(DnsPerAddress_Tests, AUnixSocketCountsInNoAddress) {
    auto dir = io::make_temp_dir("/tmp", "u");   // a socket's path is at most 103 bytes on macOS
    ASSERT_TRUE(dir);
    auto removed = sgcl_test::TempDir::adopt(dir->str());   // on every outcome
    const sgcl::string path = io::path::join(*dir, "s");
    auto l = net::unix_domain::listen(path);
    ASSERT_TRUE(l) << l.error().message().as_string_view();
    Serving s(answering(100, 1), *l);
    auto a = net::unix_domain::connect(path);
    auto b = net::unix_domain::connect(path);
    ASSERT_TRUE(a);
    ASSERT_TRUE(b);
    EXPECT_TRUE(answered(*a));
    EXPECT_TRUE(answered(*b));
    (void)a->close();
    (void)b->close();
}

// max_connections 0 is none, as in every server of net and as the share's
// zero (DESIGN 1144, the coordinator's decision of 2026-11-10): five
// connections of one address answered with both limits zero. Before, the
// name server read 0 as 1: the second connection closed at once
TEST(DnsPerAddress_Tests, ZeroMaxConnectionsIsNone) {
    Served s(answering(0, 0));
    ASSERT_TRUE(s.ok());
    const sgcl::string at(s.address());
    sgcl::vector<net::connection> held;
    for (int i = 0; i < 5; ++i) {
        held.push_back(net::tcp::connect(at).value());
        EXPECT_TRUE(answered(held.back())) << i;
    }
    for (auto& c : held) {
        (void)c.close();
    }
}
