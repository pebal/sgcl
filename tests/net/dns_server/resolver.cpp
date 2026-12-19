//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The resolver of a name_server: forwarding to upstreams (the loopback test
// server of tests/net/dns_server.h, with its faults, or a name_server of
// ours), the cache's TTLs under a manual clock (RFC 2308's negative
// answers, RFC 9520's failures, RFC 8767's stale answers), coalescing,
// prefetch, forward zones, the clients allowed recursion, local zones (RFC
// 6761, 6303), DNS64 (RFC 6147, RFC 6052), ECS left out, the DNSSEC seam
// without a validator, and the iterative resolver over a hierarchy of our
// own servers (root, test., example.test.).
#include <tests/net/dns_server/name_server_common.h>
#include <tests/net/dns_server.h>
#include <tests/common/eventually.h>

using namespace ns_test;
using namespace std::chrono_literals;

namespace {
    std::vector<dns_test::Rr> upstream_zone() {
        using namespace dns_test;
        return {
            rr_a("www.example.test.", 192, 0, 2, 1),
            rr_a("v4only.example.test.", 192, 0, 2, 4),
            rr_a("private.example.test.", 10, 1, 2, 3),
            rr_named("alias.example.test.", type::cname, "www.example.test."),
            rr_mx("example.test.", 10, "mx.example.test."),
            rr_aaaa("v6.example.test."),
        };
    }

    dns::name_server forwarder(const dns_test::Server& up) {
        dns::name_server ns;
        forward_all(ns, dns::options{.servers = {sgcl::string(up.address())}, .timeout = 2s, .attempts = 1});
        ns.prefetch = false;
        return ns;
    }

    int upstream_asked(dns_test::Behaviour& b, const std::string& what) {
        int n = 0;
        for (auto& q : b.queries()) {
            n += q == what;
        }
        return n;
    }

    // The workers idle and the timers settled: what a step of the clock waits for
    void settle(async::manual_clock& clock) {
        clock.advance(0ms);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        clock.advance(0ms);
    }
}

TEST(DnsResolver_Tests, ForwardsAndCaches) {
    dns_test::Behaviour b;
    b.zone = upstream_zone();
    dns_test::Server up(b);
    ASSERT_TRUE(up.ok());
    Served s(forwarder(up));
    ASSERT_TRUE(s.ok());
    auto r = ask_udp(s.port, {.name = "www.example.test.", .type = 1});
    EXPECT_EQ(r.data(dns::type::a), (std::vector<std::string>{"192.0.2.1"}));
    EXPECT_TRUE(r.ra());
    EXPECT_FALSE(r.aa());
    auto again = ask_udp(s.port, {.name = "WWW.example.TEST.", .type = 1, .id = 7});
    EXPECT_EQ(again.data(dns::type::a), (std::vector<std::string>{"192.0.2.1"}));
    EXPECT_EQ(again.header.id, 7);
    EXPECT_EQ(again.question, "WWW.example.TEST.");   // the client's case, from the cache
    EXPECT_EQ(upstream_asked(b, "www.example.test. 1"), 1);   // once upstream
    auto st = s.ns.stats();
    EXPECT_EQ(st.forwarded, 1u);
    EXPECT_EQ(st.cache_hits, 1u);
    EXPECT_EQ(st.cache_entries, 1u);
    // NXDOMAIN is cached by its SOA; NODATA too
    auto nx = ask_udp(s.port, {.name = "nothing.example.test.", .type = 1});
    EXPECT_EQ(nx.rcode, int(dns::nxdomain));
    ask_udp(s.port, {.name = "nothing.example.test.", .type = 1});
    EXPECT_EQ(upstream_asked(b, "nothing.example.test. 1"), 1);
    // the client's own module resolver through it
    auto mx = dns::lookup_mx("example.test.", s.options());
    ASSERT_TRUE(mx);
    ASSERT_FALSE(mx->empty());
    EXPECT_EQ(str((*mx)[0].host), "mx.example.test.");
    // flush: asked again
    s.ns.flush_cache("example.test.");
    ask_udp(s.port, {.name = "www.example.test.", .type = 1});
    EXPECT_EQ(upstream_asked(b, "www.example.test. 1"), 2);
    s.ns.flush_cache();
    ask_udp(s.port, {.name = "www.example.test.", .type = 1});
    EXPECT_EQ(upstream_asked(b, "www.example.test. 1"), 3);
}

TEST(DnsResolver_Tests, TheTTLsAgeUnderTheClock) {
    async::manual_clock clock;
    clock.install();
    dns_test::Behaviour b;
    b.zone = upstream_zone();   // TTL 300
    dns_test::Server up(b);
    ASSERT_TRUE(up.ok());
    dns::name_server ns = forwarder(up);
    ns.max_negative_ttl = 120s;
    Served s(ns);
    ASSERT_TRUE(s.ok());
    auto first = ask_udp(s.port, {.name = "www.example.test.", .type = 1});
    ASSERT_EQ(first.answer.answers.size(), 1u);
    ASSERT_FALSE(first.answer.answers.empty());
    EXPECT_EQ(first.answer.answers[0].ttl, 300u);
    clock.advance(100s);
    settle(clock);
    auto aged = ask_udp(s.port, {.name = "www.example.test.", .type = 1});
    ASSERT_EQ(aged.answer.answers.size(), 1u);
    ASSERT_FALSE(aged.answer.answers.empty());
    EXPECT_EQ(aged.answer.answers[0].ttl, 200u);   // the time kept taken off
    clock.advance(201s);
    settle(clock);
    ask_udp(s.port, {.name = "www.example.test.", .type = 1});
    EXPECT_EQ(upstream_asked(b, "www.example.test. 1"), 2);   // expired: asked again
    // the negative TTL capped at max_negative_ttl
    ask_udp(s.port, {.name = "none.example.test.", .type = 1});
    clock.advance(121s);
    settle(clock);
    ask_udp(s.port, {.name = "none.example.test.", .type = 1});
    EXPECT_EQ(upstream_asked(b, "none.example.test. 1"), 2);
}

TEST(DnsResolver_Tests, FailuresStaleAnswersAndTheDeadServer) {
    async::manual_clock clock;
    clock.install();
    dns_test::Behaviour b;
    b.zone = upstream_zone();
    b.rcode["broken.example.test."] = 2;
    dns_test::Server up(b);
    ASSERT_TRUE(up.ok());
    dns::name_server ns = forwarder(up);
    ns.serve_stale = 24h;
    Served s(ns);
    ASSERT_TRUE(s.ok());
    // SERVFAIL kept 5 s (RFC 9520): asked once in that time
    EXPECT_EQ(ask_udp(s.port, {.name = "broken.example.test.", .type = 1}).rcode, int(dns::servfail));
    EXPECT_EQ(ask_udp(s.port, {.name = "broken.example.test.", .type = 1}).rcode, int(dns::servfail));
    EXPECT_EQ(upstream_asked(b, "broken.example.test. 1"), 1);
    clock.advance(6s);
    settle(clock);
    ask_udp(s.port, {.name = "broken.example.test.", .type = 1});
    EXPECT_EQ(upstream_asked(b, "broken.example.test. 1"), 2);
    // serve-stale (RFC 8767): the answer expired, the upstream failing: TTL 30, EDE 3
    ask_udp(s.port, {.name = "www.example.test.", .type = 1});
    clock.advance(400s);
    settle(clock);
    b.rcode["www.example.test."] = 2;
    auto stale = ask_udp(s.port, {.name = "www.example.test.", .type = 1});
    EXPECT_EQ(stale.data(dns::type::a), (std::vector<std::string>{"192.0.2.1"}));
    ASSERT_EQ(stale.answer.answers.size(), 1u);
    ASSERT_FALSE(stale.answer.answers.empty());
    EXPECT_EQ(stale.answer.answers[0].ttl, 30u);
    auto ede = stale.option(15);
    ASSERT_NE(ede, nullptr);
    EXPECT_EQ((*ede)[1], 3);
    EXPECT_GE(s.ns.stats().stale, 1u);
}

// The stale path honours flush_cache as the fresh read does: a flushed
// answer is never given stale when the upstreams fail. On 3bf54c056 the stale
// read took the cache without the flushes, so the flushed answer came back
// with EDE 3 (the docs agent's check of every fact found it)
TEST(DnsResolver_Tests, AFlushedAnswerIsNeverServedStale) {
    async::manual_clock clock;
    clock.install();
    dns_test::Behaviour b;
    b.zone = upstream_zone();   // TTL 300
    dns_test::Server up(b);
    ASSERT_TRUE(up.ok());
    dns::name_server ns = forwarder(up);
    ns.serve_stale = 24h;
    Served s(ns);
    ASSERT_TRUE(s.ok());
    ask_udp(s.port, {.name = "www.example.test.", .type = 1});
    ask_udp(s.port, {.name = "v4only.example.test.", .type = 1});
    clock.advance(400s);
    settle(clock);
    s.ns.flush_cache("www.example.test.");
    b.rcode["www.example.test."] = 2;
    b.rcode["v4only.example.test."] = 2;
    auto flushed = ask_udp(s.port, {.name = "www.example.test.", .type = 1});
    EXPECT_EQ(flushed.rcode, int(dns::servfail));
    EXPECT_TRUE(flushed.data(dns::type::a).empty());
    // a name the flush does not cover is still given stale
    auto other = ask_udp(s.port, {.name = "v4only.example.test.", .type = 1});
    EXPECT_EQ(other.rcode, 0);
    EXPECT_FALSE(other.data(dns::type::a).empty());
    auto ede = other.option(15);
    ASSERT_NE(ede, nullptr);
    EXPECT_EQ((*ede)[1], 3);
}

TEST(DnsResolver_Tests, IdenticalQuestionsShareOneUpstreamQuery) {
    dns_test::Behaviour b;
    b.zone = upstream_zone();
    b.delay = 200ms;
    dns_test::Server up(b);
    ASSERT_TRUE(up.ok());
    Served s(forwarder(up));
    ASSERT_TRUE(s.ok());
    std::vector<std::thread> threads;
    std::atomic<int> answered{0};
    for (int i = 0; i < 20; ++i) {
        threads.emplace_back([&, i] {
            auto r = ask_udp(s.port, {.name = "www.example.test.", .type = 1, .id = uint16_t(100 + i)});
            answered += r.data(dns::type::a).size() == 1;
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(answered.load(), 20);
    EXPECT_EQ(upstream_asked(b, "www.example.test. 1"), 1);
}

TEST(DnsResolver_Tests, PrefetchInTheLastTenth) {
    async::manual_clock clock;
    clock.install();
    dns_test::Behaviour b;
    b.zone = upstream_zone();
    dns_test::Server up(b);
    ASSERT_TRUE(up.ok());
    dns::name_server ns = forwarder(up);
    ns.prefetch = true;
    Served s(ns);
    ASSERT_TRUE(s.ok());
    ask_udp(s.port, {.name = "www.example.test.", .type = 1});
    clock.advance(280s);   // past nine tenths of 300
    settle(clock);
    auto r = ask_udp(s.port, {.name = "www.example.test.", .type = 1});
    ASSERT_FALSE(r.answer.answers.empty());
    EXPECT_EQ(r.answer.answers[0].ttl, 20u);   // the cached answer at once
    for (int i = 0; i < 500 && upstream_asked(b, "www.example.test. 1") < 2; ++i) {   // 5 s at most: a net
        std::this_thread::sleep_for(10ms);
    }
    EXPECT_EQ(upstream_asked(b, "www.example.test. 1"), 2);   // refreshed behind it
    // the upstream's answer reaches the cache after the upstream saw the
    // question: waited for (the answer of the refresh, TTL 300; 5 s at most,
    // a net, not the property), never assumed at once (it failed beside a load)
    uint32_t ttl = 0;
    for (int i = 0; i < 500 && ttl != 300; ++i) {
        auto fresh = ask_udp(s.port, {.name = "www.example.test.", .type = 1});
        ttl = fresh.answer.answers.empty() ? 0 : fresh.answer.answers[0].ttl;
        if (ttl != 300) {
            std::this_thread::sleep_for(10ms);
        }
    }
    EXPECT_EQ(ttl, 300u);
    EXPECT_EQ(upstream_asked(b, "www.example.test. 1"), 2);   // one refresh, however often it was asked meanwhile
}

TEST(DnsResolver_Tests, ForwardZonesAndWhoGetsRecursion) {
    dns_test::Behaviour general, corp;
    general.zone = upstream_zone();
    corp.zone = {dns_test::rr_a("git.corp.internal.", 10, 0, 3, 4)};
    dns_test::Server up(general), corp_up(corp);
    ASSERT_TRUE(up.ok() && corp_up.ok());
    dns::name_server ns = forwarder(up);
    ns.forward_zones["corp.internal."] = {.servers = {sgcl::string(corp_up.address())}};
    ns.forward_zones["10.in-addr.arpa."] = {.servers = {sgcl::string(corp_up.address())}};
    Served s(ns);
    ASSERT_TRUE(s.ok());
    EXPECT_EQ(ask_udp(s.port, {.name = "git.corp.internal.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"10.0.3.4"}));
    EXPECT_EQ(upstream_asked(general, "git.corp.internal. 1"), 0);
    // the forward zone takes 10.in-addr.arpa. from the local zones
    ask_udp(s.port, {.name = "4.3.0.10.in-addr.arpa.", .type = 12});
    EXPECT_EQ(upstream_asked(corp, "4.3.0.10.in-addr.arpa. 12"), 1);
    // RD clear: REFUSED with EDE 20
    auto nord = ask_udp(s.port, {.name = "www.example.test.", .type = 1, .rd = false});
    EXPECT_EQ(nord.rcode, int(dns::refused));
    ASSERT_NE(nord.option(15), nullptr);
    EXPECT_EQ((*nord.option(15))[1], 20);
    // a client outside recursion_clients: REFUSED, EDE 18
    dns::name_server closed = forwarder(up);
    closed.recursion_clients = net::ip_set("10.0.0.0/8");
    Served c(closed);
    auto refused = ask_udp(c.port, {.name = "www.example.test.", .type = 1});
    EXPECT_EQ(refused.rcode, int(dns::refused));
    ASSERT_NE(refused.option(15), nullptr);
    EXPECT_EQ((*refused.option(15))[1], 18);
    EXPECT_FALSE(refused.ra());
}

TEST(DnsResolver_Tests, LocalZonesNeverGoUpstream) {
    dns_test::Behaviour b;
    b.zone = upstream_zone();
    dns_test::Server up(b);
    ASSERT_TRUE(up.ok());
    Served s(forwarder(up));
    ASSERT_TRUE(s.ok());
    EXPECT_EQ(ask_udp(s.port, {.name = "localhost.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"127.0.0.1"}));
    EXPECT_EQ(ask_udp(s.port, {.name = "app.localhost.", .type = 28}).data(dns::type::aaaa), (std::vector<std::string>{"::1"}));
    EXPECT_EQ(ask_udp(s.port, {.name = "anything.invalid.", .type = 1}).rcode, int(dns::nxdomain));
    EXPECT_EQ(ask_udp(s.port, {.name = "x.onion.", .type = 1}).rcode, int(dns::nxdomain));
    EXPECT_EQ(ask_udp(s.port, {.name = "printer.home.arpa.", .type = 1}).rcode, int(dns::nxdomain));
    EXPECT_EQ(ask_udp(s.port, {.name = "1.1.168.192.in-addr.arpa.", .type = 12}).rcode, int(dns::nxdomain));
    EXPECT_EQ(ask_udp(s.port, {.name = "1.0.0.127.in-addr.arpa.", .type = 12}).data(dns::type::ptr), (std::vector<std::string>{"localhost."}));
    EXPECT_TRUE(b.queries().empty());
    // off: they go upstream like any name
    dns::name_server open = forwarder(up);
    open.local_zones = false;
    Served o(open);
    ask_udp(o.port, {.name = "printer.home.arpa.", .type = 1});
    EXPECT_EQ(upstream_asked(b, "printer.home.arpa. 1"), 1);
}

TEST(DnsResolver_Tests, Dns64) {
    dns_test::Behaviour b;
    b.zone = upstream_zone();
    dns_test::Server up(b);
    ASSERT_TRUE(up.ok());
    dns::name_server ns = forwarder(up);
    ns.dns64 = net::ip_network("64:ff9b::/96");
    Served s(ns);
    ASSERT_TRUE(s.ok());
    // no AAAA: made of the A (RFC 6052 §2.4: 192.0.2.4 under 64:ff9b::/96)
    EXPECT_EQ(ask_udp(s.port, {.name = "v4only.example.test.", .type = 28}).data(dns::type::aaaa), (std::vector<std::string>{"64:ff9b::c000:204"}));
    // a real AAAA: as it is
    EXPECT_EQ(ask_udp(s.port, {.name = "v6.example.test.", .type = 28}).data(dns::type::aaaa), (std::vector<std::string>{"2001:db8::1"}));
    // the well-known prefix makes nothing of a private address (RFC 6052 §3.1)
    EXPECT_TRUE(ask_udp(s.port, {.name = "private.example.test.", .type = 28}).answer.answers.empty());
    // the PTR of a made address: a CNAME to the IPv4's in-addr.arpa (§5.3.1)
    auto ptr = ask_udp(s.port, {.name = "4.0.2.0.0.0.0.c.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.b.9.f.f.4.6.0.0.ip6.arpa.", .type = 12});
    EXPECT_EQ(ptr.data(dns::type::cname), (std::vector<std::string>{"4.2.0.192.in-addr.arpa."}));
    // DO and CD together: none (§5.5)
    EXPECT_TRUE(ask_udp(s.port, {.name = "v4only.example.test.", .type = 28, .cd = true, .dnssec_ok = true}).answer.answers.empty());
    // RFC 6052 §2.4's table for the other lengths
    struct Case {
        const char* prefix;
        const char* expect;
    } cases[] = {{"2001:db8::/32", "2001:db8:c000:221::"}, {"2001:db8:100::/40", "2001:db8:1c0:2:21::"}, {"2001:db8:122::/48", "2001:db8:122:c000:2:2100::"},
                 {"2001:db8:122:300::/56", "2001:db8:122:3c0:0:221::"}, {"2001:db8:122:344::/64", "2001:db8:122:344:c0:2:2100:0"},
                 {"2001:db8:122:344::/96", "2001:db8:122:344::c000:221"}};
    uint8_t v4[4] = {192, 0, 2, 33};
    for (auto& c : cases) {
        uint8_t out[16];
        nd::ns_dns64_embed(net::ip_network(sgcl::string(c.prefix)), v4, out);
        array<uint8_t, 16> b6;
        std::copy(out, out + 16, b6.begin());
        EXPECT_EQ(str(net::ip_address::v6(b6).to_string()), c.expect) << c.prefix;
    }
}

TEST(DnsResolver_Tests, NoClientSubnetUpstreamAndDnssecWithoutAValidator) {
    dns_test::Behaviour b;
    b.zone = upstream_zone();
    dns_test::Server up(b);
    ASSERT_TRUE(up.ok());
    Served s(forwarder(up));
    ASSERT_TRUE(s.ok());
    // an ECS of the client's: answered, never sent on (RFC 7871 §11.1)
    std::vector<uint8_t> ecs = {0, 1, 24, 0, 198, 51, 100};
    auto r = ask_udp(s.port, {.name = "www.example.test.", .type = 1, .options = {{8, ecs}}});
    EXPECT_EQ(r.rcode, 0);
    // DO and CD go upstream as asked, cached apart
    ask_udp(s.port, {.name = "www.example.test.", .type = 1, .cd = true, .dnssec_ok = true});
    EXPECT_EQ(upstream_asked(b, "www.example.test. 1"), 2);
}

TEST(DnsResolver_Tests, UpstreamsInTurnAndOverTheirTransports) {
    dns_test::Behaviour dead_b, good_b;
    dead_b.zone = upstream_zone();
    dead_b.drop = 1000;   // answers nothing
    good_b.zone = upstream_zone();
    dns_test::Server dead(dead_b), good(good_b);
    ASSERT_TRUE(dead.ok() && good.ok());
    dns::name_server ns;
    forward_all(ns, dns::options{.servers = {sgcl::string(dead.address()), sgcl::string(good.address())}, .timeout = 300ms, .attempts = 1});
    Served s(ns);
    ASSERT_TRUE(s.ok());
    EXPECT_EQ(ask_udp(s.port, {.name = "www.example.test.", .type = 1}).data(dns::type::a).size(), 1u);
    int dead_before = dead_b.udp_queries.load();
    // the dead one passed over for 30 s while the other answers
    EXPECT_EQ(ask_udp(s.port, {.name = "alias.example.test.", .type = 1}).rcode, 0);
    EXPECT_EQ(dead_b.udp_queries.load(), dead_before);
    // over TCP alone
    dns::name_server tcp_ns;
    forward_all(tcp_ns, dns::options{.servers = {sgcl::string("tcp://" + good.address())}});
    Served t(tcp_ns);
    int tcp_before = good_b.tcp_queries.load();
    EXPECT_EQ(ask_udp(t.port, {.name = "www.example.test.", .type = 1}).data(dns::type::a).size(), 1u);
    EXPECT_GT(good_b.tcp_queries.load(), tcp_before);
}

TEST(DnsResolver_Tests, AForwarderOfAForwarderOfAnAuthority) {
    dns::name_server authority;
    authority.put_zone(dns::zone("example.test.", {rr("www.example.test. 300 A 192.0.2.10")}));
    Served a(authority);
    dns::name_server middle;
    forward_all(middle, dns::options{.servers = {sgcl::string(a.address())}});
    Served m(middle);
    dns::name_server edge;
    forward_all(edge, dns::options{.servers = {sgcl::string(m.address())}});
    Served e(edge);
    ASSERT_TRUE(a.ok() && m.ok() && e.ok());
    auto r = dns::lookup("www.example.test.", e.options());
    ASSERT_TRUE(r);
    ASSERT_FALSE(r->empty());
    EXPECT_EQ(str((*r)[0].to_string()), "192.0.2.10");
    EXPECT_EQ(edge.stats().forwarded, 2u);   // A and AAAA
    EXPECT_EQ(middle.stats().forwarded, 2u);
    EXPECT_EQ(authority.stats().authoritative, 2u);
}

TEST(DnsResolver_Tests, IterativeFromTheRoot) {
    // a root, a TLD and a zone, each a name_server on a host of its own of a simulated network
    async::manual_clock clock;
    clock.install();
    net::simulated_network sim;
    sim.install();
    auto root_host = sim.add_host("root", *net::ip_address::parse("198.41.0.4"));
    auto tld_host = sim.add_host("tld", *net::ip_address::parse("192.0.2.53"));
    auto auth_host = sim.add_host("auth", *net::ip_address::parse("192.0.2.54"));
    auto resolver_host = sim.add_host("resolver", *net::ip_address::parse("192.0.2.1"));
    dns::name_server root, tld, auth, resolver;
    root.put_zone(dns::zone::parse(". 60 SOA a.root-servers.net. h. 1 2 3 4 60\n. 60 NS a.root-servers.net.\n"
                                   "a.root-servers.net. 60 A 198.41.0.4\ntest. 60 NS ns.test.\nns.test. 60 A 192.0.2.53\n").value());
    tld.put_zone(dns::zone::parse("$ORIGIN test.\n@ 60 SOA ns h 1 2 3 4 60\n@ 60 NS ns\nns 60 A 192.0.2.53\n"
                                  "example 60 NS ns.example\nns.example 60 A 192.0.2.54\n").value());
    auth.put_zone(dns::zone::parse("$ORIGIN example.test.\n@ 60 SOA ns h 1 2 3 4 60\n@ 60 NS ns\nns 60 A 192.0.2.54\n"
                                   "www 60 A 192.0.2.80\nalias 60 CNAME www\n").value());
    resolver.recursive = true;
    resolver.local_zones = false;   // test. is resolved from this root, not a local zone (RFC 6761 §6.2)
    resolver.root_hints = {"198.41.0.4"};
    resolver.recursion_clients = net::ip_set("0.0.0.0/0, ::/0");
    auto s1 = async::spawn(root_host.run(root.async_serve(":53")));
    auto s2 = async::spawn(tld_host.run(tld.async_serve(":53")));
    auto s3 = async::spawn(auth_host.run(auth.async_serve(":53")));
    auto s4 = async::spawn(resolver_host.run(resolver.async_serve(":53")));
    dns::options o{.servers = {"192.0.2.1"}, .timeout = 5s, .attempts = 1};
    auto a = clock.run(dns::async_lookup("www.example.test.", o));
    ASSERT_TRUE(a) << str(a.error().message());
    ASSERT_FALSE(a->empty()) << "root " << root.stats().queries << ", tld " << tld.stats().queries << ", auth " << auth.stats().queries << ", resolver "
                             << resolver.stats().queries << " (failed " << resolver.stats().failed << ")";
    EXPECT_EQ(str((*a)[0].to_string()), "192.0.2.80");
    // each level asked; the zone's name asked minimised at the root and the TLD (RFC 9156)
    EXPECT_GE(root.stats().queries, 1u);
    EXPECT_GE(tld.stats().queries, 1u);
    EXPECT_GE(auth.stats().queries, 1u);
    // a second name of the zone: the delegation known, the root not asked again
    uint64_t root_before = root.stats().queries;
    auto alias = clock.run(dns::async_lookup_cname("alias.example.test.", o));
    ASSERT_TRUE(alias);
    EXPECT_EQ(str(*alias), "www.example.test.");
    EXPECT_EQ(root.stats().queries, root_before);
    // NXDOMAIN from the zone
    auto none = clock.run(dns::async_lookup_txt("none.example.test.", o));
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), net::errc::host_not_found);
    for (auto* ns : {&root, &tld, &auth, &resolver}) {
        ns->close();
    }
    (void)clock.run(std::move(s1));
    (void)clock.run(std::move(s2));
    (void)clock.run(std::move(s3));
    (void)clock.run(std::move(s4));
}

// M7: a graceful shutdown writes the answers in flight before it closes a
// stream: a question over TCP waiting on a slow upstream (500 ms) when
// shutdown() comes gets its answer, then the connection ends. Before
// (92a09495f) the reader marked the connection idle before each read,
// whatever was in flight, and the shutdown closed it with the answer unwritten
// (and stopped the upstream question)
TEST(DnsResolver_Tests, ShutdownWritesTheAnswersInFlight) {
    dns_test::Behaviour b;
    b.zone = upstream_zone();
    b.delay = 500ms;
    dns_test::Server up(b);
    ASSERT_TRUE(up.ok());
    Served s(forwarder(up));
    ASSERT_TRUE(s.ok());
    auto c = net::tcp::connect(sgcl::string(s.address())).value();
    c.set_deadline(sgcl::clock::now() + 30s);   // a net
    auto q = query_bytes({.name = "www.example.test.", .type = 1});
    std::vector<uint8_t> framed = {uint8_t(q.size() >> 8), uint8_t(q.size())};
    framed.insert(framed.end(), q.begin(), q.end());
    ASSERT_TRUE(c.write(span<const byte>(reinterpret_cast<const byte*>(framed.data()), framed.size())));
    ASSERT_TRUE(test_wait::eventually([&] { return upstream_asked(b, "www.example.test. 1") >= 1; }));   // the question is upstream
    auto down = async::spawn(s.ns.async_shutdown());
    uint8_t head[2];
    ASSERT_TRUE(c.read_full(span<byte>(reinterpret_cast<byte*>(head), 2)));
    std::vector<uint8_t> in(size_t(head[0]) << 8 | head[1]);
    ASSERT_TRUE(c.read_full(span<byte>(reinterpret_cast<byte*>(in.data()), in.size())));
    EXPECT_EQ(read_reply(in.data(), in.size()).data(dns::type::a), (std::vector<std::string>{"192.0.2.1"}));
    down.wait();
    auto more = c.read(span<byte>(reinterpret_cast<byte*>(head), 1));   // then the connection ends
    EXPECT_TRUE(!more || *more == 0);
    (void)c.close();
}
