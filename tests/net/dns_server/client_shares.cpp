//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns::name_server: one peer address's share of the questions waiting
// on the upstreams (max_pending_per_address, 100 of the server's 1000,
// DESIGN 1248; RULES §5 "The group rules", DESIGN 1040), and
// max_connections at its default of 1000 (DESIGN 1243 item 11). One address
// past its share is answered SERVFAIL at once (EDE 22), as past the server's
// 1000, while another address's question that needs an upstream is answered.
// The slow questions go to an upstream that answers nothing (forward zone
// slow.test.), the others to one that answers (fast.test.).
#include <tests/net/dns_server/name_server_common.h>
#include <tests/net/dns_server.h>
#include <tests/common/eventually.h>
#include <src/net/dns_server/detail/resolver.h>
#include <src/net/dns_server/detail/server.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/socket.h>

#include <chrono>
#include <string>
#include <vector>

using namespace ns_test;
using namespace std::chrono_literals;

namespace {
    // A reply's EDE (RFC 8914) info code; -1 for none
    int ede_of(const Reply& r) {
        auto o = r.option(15);
        return o && o->size() >= 2 ? int((*o)[0]) << 8 | (*o)[1] : -1;
    }

    bool busy(const Reply& r) {
        return r.rcode == int(dns::servfail) && ede_of(r) == 22;
    }

    // The two upstreams, and a name server forwarding slow.test. to the
    // silent one and fast.test. to the answering one
    struct Upstreams {
        dns_test::Behaviour silent_b;
        dns_test::Behaviour fast_b;
        dns_test::Server silent;
        dns_test::Server fast;

        Upstreams()
        : silent(init_silent(silent_b))
        , fast(init_fast(fast_b)) {
        }

        static dns_test::Behaviour& init_silent(dns_test::Behaviour& b) {
            b.drop = 1 << 30;   // answers nothing
            return b;
        }

        static dns_test::Behaviour& init_fast(dns_test::Behaviour& b) {
            b.zone = {dns_test::rr_a("a.fast.test.", 192, 0, 2, 7)};
            return b;
        }

        dns::name_server server() const {
            dns::name_server ns;
            ns.forward_zones["slow.test."] = dns::options{.servers = {sgcl::string(silent.address())}, .timeout = 60s, .attempts = 1};
            ns.forward_zones["fast.test."] = dns::options{.servers = {sgcl::string(fast.address())}, .timeout = 10s, .attempts = 1};
            ns.prefetch = false;
            ns.cache_size = 0;   // every question of fast.test. asks its upstream
            return ns;
        }
    };

    // A name server on UDP 127.0.0.1 and ::1 (two addresses of this machine)
    // and TCP through a listener of the PROXY protocol (any address)
    struct Served2 {
        dns::name_server ns;
        net::udp::socket u4, u6;
        net::listener proxied;
        async::task<expected<void, io::error>> t4, t6, tp;

        explicit Served2(const dns::name_server& server)
        : ns(server) {
            u4 = net::udp::bind("127.0.0.1:0").value();
            u6 = net::udp::bind("[::1]:0").value();
            proxied = net::proxy_protocol::listen("127.0.0.1:0").value();
            t4 = async::spawn(ns.async_serve(u4));
            t6 = async::spawn(ns.async_serve(u6));
            tp = async::spawn(ns.async_serve(proxied));
        }

        ~Served2() {
            ns.close();
            (void)t4.wait();
            (void)t6.wait();
            (void)tp.wait();
        }
    };

    // A question over UDP from a socket of the client's, its reply within
    // the wait (an empty Reply after it)
    Reply ask(const net::udp::socket& u, const std::string& name, uint16_t id, std::chrono::milliseconds wait = 30000ms) {
        auto q = query_bytes({.name = name, .type = 1, .id = id});
        if (!u.send(span<const byte>(reinterpret_cast<const byte*>(q.data()), q.size()))) {
            return Reply();
        }
        u.set_read_deadline(sgcl::clock::now() + wait);
        std::vector<uint8_t> in(4096);
        for (;;) {
            auto n = u.receive(span<byte>(reinterpret_cast<byte*>(in.data()), in.size()));
            if (!n) {
                return Reply();
            }
            Reply r = read_reply(in.data(), *n);
            if (r.header.id == id) {
                return r;
            }
        }
    }

    void send_only(const net::udp::socket& u, const std::string& name, uint16_t id) {
        auto q = query_bytes({.name = name, .type = 1, .id = id});
        ASSERT_TRUE(u.send(span<const byte>(reinterpret_cast<const byte*>(q.data()), q.size())));
    }

    // A connection through the PROXY protocol naming the source address
    net::connection from(const net::listener& l, const char* source) {
        net::proxy_protocol::header h;
        h.source = net::endpoint(net::ip_address(source), 51000);
        h.destination = net::endpoint(net::ip_address(source).is_v4() ? "192.0.2.200:53" : "[2001:db8::200]:53");
        auto c = net::proxy_protocol::connect(l.local_endpoint().to_string(), h);
        EXPECT_TRUE(c) << c.error().message().as_string_view();
        return c ? *c : net::connection();
    }

    void tcp_send(const net::connection& c, const std::string& name, uint16_t id) {
        auto q = query_bytes({.name = name, .type = 1, .id = id});
        std::vector<uint8_t> framed = {uint8_t(q.size() >> 8), uint8_t(q.size())};
        framed.insert(framed.end(), q.begin(), q.end());
        ASSERT_TRUE(c.write(span<const byte>(reinterpret_cast<const byte*>(framed.data()), framed.size())));
    }

    Reply tcp_reply(const net::connection& c) {
        c.set_read_deadline(sgcl::clock::now() + 30s);
        uint8_t head[2];
        auto r = c.read_full(span<byte>(reinterpret_cast<byte*>(head), 2));
        if (!r || *r != 2) {
            return Reply();
        }
        const size_t len = size_t(head[0]) << 8 | head[1];
        std::vector<uint8_t> in(len);
        r = c.read_full(span<byte>(reinterpret_cast<byte*>(in.data()), len));
        if (!r || *r != len) {
            return Reply();
        }
        return read_reply(in.data(), len);
    }
}

// The defaults: a share of 100 of the server's 1000 questions in flight, and
// max_connections 1000 (before: 10 000)
TEST(DnsClientShares, TheDefaults) {
    dns::name_server ns;
    EXPECT_EQ(ns.max_pending_per_address, 100u);
    EXPECT_EQ(ns.max_connections, 1000u);
    EXPECT_EQ(ns.max_connections_per_address, 100u);
    EXPECT_EQ(nd::NsMaxJobs, 1000u);
}

// 100 slow questions of 127.0.0.1 held on the silent upstream: its 101st
// answered SERVFAIL at once, EDE 22 (before: kept waiting), and so is its
// question of an answering zone, while the same question of ::1 is answered
TEST(DnsClientShares, OneAddressAtItsShareAnotherAnswered) {
    Upstreams up;
    ASSERT_TRUE(up.silent.ok() && up.fast.ok());
    Served2 s(up.server());
    auto a = net::udp::connect(s.u4.local_endpoint().to_string()).value();
    for (int i = 0; i < 100; ++i) {
        send_only(a, "q" + std::to_string(i) + ".slow.test.", uint16_t(i));
    }
    ASSERT_TRUE(test_wait::eventually([&] { return up.silent_b.udp_queries.load() >= 100; }));   // the 100 held, each waiting
    EXPECT_TRUE(busy(ask(a, "past.slow.test.", 1000)));   // the 101st: answered at once (ask's net of 30 s; a question held instead would be answered at the upstream's timeout, 60 s)
    EXPECT_TRUE(busy(ask(a, "a.fast.test.", 1001)));       // the address's share full, whatever the zone
    auto b = net::udp::connect(s.u6.local_endpoint().to_string()).value();
    Reply r = ask(b, "a.fast.test.", 2000);
    EXPECT_EQ(r.rcode, int(dns::noerror));
    EXPECT_EQ(r.data(dns::type::a), std::vector<std::string>{"192.0.2.7"});   // another address answered
    (void)a.close();
    (void)b.close();
}

// The share at its boundary on a share of 3: the third question taken (its
// upstream asked), the fourth refused; one answered gives its place back
TEST(DnsClientShares, TheShareAtItsBoundary) {
    Upstreams up;
    ASSERT_TRUE(up.silent.ok() && up.fast.ok());
    dns::name_server ns = up.server();
    ns.max_pending_per_address = 3;
    Served2 s(ns);
    auto a = net::udp::connect(s.u4.local_endpoint().to_string()).value();
    send_only(a, "q1.slow.test.", 1);
    send_only(a, "q2.slow.test.", 2);
    ASSERT_TRUE(test_wait::eventually([&] { return up.silent_b.udp_queries.load() >= 2; }));
    // the third place: a question of the answering zone, answered, and its place back
    for (int round = 0; round < 3; ++round) {
        Reply r = ask(a, "a.fast.test.", uint16_t(10 + round));
        EXPECT_EQ(r.rcode, int(dns::noerror)) << round;
    }
    send_only(a, "q3.slow.test.", 3);
    ASSERT_TRUE(test_wait::eventually([&] { return up.silent_b.udp_queries.load() >= 3; }));   // the last place taken
    EXPECT_TRUE(busy(ask(a, "a.fast.test.", 20)));                                             // the next refused
    (void)a.close();
}

// Zero is no share: 150 slow questions of one address all wait on the
// upstream (the server's 1000 alone)
TEST(DnsClientShares, ZeroIsNoShare) {
    Upstreams up;
    ASSERT_TRUE(up.silent.ok() && up.fast.ok());
    dns::name_server ns = up.server();
    ns.max_pending_per_address = 0;
    Served2 s(ns);
    auto a = net::udp::connect(s.u4.local_endpoint().to_string()).value();
    for (int i = 0; i < 150; ++i) {
        send_only(a, "z" + std::to_string(i) + ".slow.test.", uint16_t(i));
    }
    EXPECT_TRUE(test_wait::eventually([&] { return up.silent_b.udp_queries.load() >= 150; }));
    Reply r = ask(a, "a.fast.test.", 500);
    EXPECT_EQ(r.rcode, int(dns::noerror));
    (void)a.close();
}

// The address's forms over TCP through the PROXY protocol: an IPv4-mapped
// address is its IPv4 address (one share), another address its own; a
// stream's questions count in its address's share as a datagram's do. The
// addresses private ones, which recursion_clients lets in by default
TEST(DnsClientShares, AnIpv4MappedAddressIsItsIpv4Address) {
    Upstreams up;
    ASSERT_TRUE(up.silent.ok() && up.fast.ok());
    dns::name_server ns = up.server();
    ns.max_pending_per_address = 2;
    Served2 s(ns);
    auto c1 = from(s.proxied, "10.0.0.1");
    tcp_send(c1, "t1.slow.test.", 1);
    tcp_send(c1, "t2.slow.test.", 2);
    ASSERT_TRUE(test_wait::eventually([&] { return up.silent_b.udp_queries.load() >= 2; }));
    auto mapped = from(s.proxied, "::ffff:10.0.0.1");
    tcp_send(mapped, "a.fast.test.", 3);
    EXPECT_TRUE(busy(tcp_reply(mapped)));   // the same address's share
    auto other = from(s.proxied, "10.0.0.2");
    tcp_send(other, "a.fast.test.", 4);
    Reply r = tcp_reply(other);
    EXPECT_EQ(r.rcode, int(dns::noerror));
    (void)c1.close();
    (void)mapped.close();
    (void)other.close();
}

// The table of the addresses holds a row only while an address holds a job
// (RULES §14 point 20): 2000 addresses take a place and give it back, and the
// table is empty; a Unix socket's peer (no IP address) takes no row
TEST(DnsClientShares, TheTableDoesNotGrowWithAddressesThatLeft) {
    tracked_ptr st = make_tracked<nd::NsState>();
    nd::NsSettings cfg;
    for (int i = 0; i < 2000; ++i) {
        const net::endpoint from(net::ip_address::v4(10, 0, uint8_t(i / 250), uint8_t(i % 250 + 1)), 53);
        net::ip_address held;
        ASSERT_TRUE(nd::ns_take_job(*st, cfg, from, held)) << i;
        ASSERT_TRUE(held.is_valid());
        EXPECT_EQ(st->job_addresses.size(), 1u);
        nd::ns_give_job(*st, held);
    }
    EXPECT_EQ(st->job_addresses.size(), 0u);
    EXPECT_EQ(st->jobs.load(), 0u);
    net::ip_address none;
    ASSERT_TRUE(nd::ns_take_job(*st, cfg, net::endpoint(), none));   // no IP address: no share
    EXPECT_FALSE(none.is_valid());
    EXPECT_EQ(st->job_addresses.size(), 0u);
    nd::ns_give_job(*st, none);
    // the share's last place and the next one
    const net::endpoint one(net::ip_address::v4(10, 9, 9, 9), 53);
    std::vector<net::ip_address> held(cfg.max_pending_per_address);
    for (auto& h : held) {
        ASSERT_TRUE(nd::ns_take_job(*st, cfg, one, h));
    }
    net::ip_address past;
    EXPECT_FALSE(nd::ns_take_job(*st, cfg, one, past));
    EXPECT_EQ(st->jobs.load(), cfg.max_pending_per_address);   // the refused one took nothing
    for (auto& h : held) {
        nd::ns_give_job(*st, h);
    }
    EXPECT_EQ(st->job_addresses.size(), 0u);
}

// max_connections at its default: 1000 TCP connections held (the share of
// an address lifted), the 1001st closed at once, nothing read
TEST(DnsClientShares, MaxConnectionsAtItsDefault) {
    dns::name_server ns;
    ns.max_connections_per_address = 0;
    ns.idle_timeout = std::chrono::minutes(10);   // the held connections stay open under any load
    ns.put_zone(dns::zone("t.test.", {rr("www.t.test. 60 A 192.0.2.1")}));
    Served s(ns);
    ASSERT_TRUE(s.ok());
    sgcl::vector<net::connection> held;
    for (int i = 0; i < 1000; ++i) {
        auto c = net::tcp::connect(sgcl::string(s.address()));
        ASSERT_TRUE(c) << i;
        held.push_back(*c);
    }
    // every one served: the last answered
    tcp_send(held.back(), "www.t.test.", 7);
    EXPECT_EQ(tcp_reply(held.back()).data(dns::type::a), std::vector<std::string>{"192.0.2.1"});
    auto past = net::tcp::connect(sgcl::string(s.address()));
    ASSERT_TRUE(past);
    tcp_send(*past, "www.t.test.", 8);
    EXPECT_FALSE(tcp_reply(*past).ok);   // closed, no answer (before: answered)
    (void)past->close();
    for (auto& c : held) {
        (void)c.close();
    }
}
