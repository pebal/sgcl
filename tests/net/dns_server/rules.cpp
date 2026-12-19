//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The answers that depend on the client: on_query and on_answer returning
// decision<dns::answer> (allow, deny with each code, replace, a hook that
// throws, a bad record), views of a zone by the client's network, the EDNS
// Client Subnet with use_client_subnet (RFC 7871), the blocklist in each of
// its forms and actions (EDE 15, RFC 8914), response policy zones (RPZ:
// QNAME, client IP, response IP triggers and every action).
#include <tests/net/dns_server/name_server_common.h>
#include <tests/net/dns_server.h>

#include <fstream>

using namespace ns_test;
using namespace std::chrono_literals;

namespace {
    dns::zone example() {
        return dns::zone::parse(R"($ORIGIN example.test.
@ 60 SOA ns h 1 2 3 4 60
app 60 A 192.0.2.10
www 60 A 192.0.2.20
ok.tracker 60 A 192.0.2.30
cdn.tracker 60 A 192.0.2.31
ads 60 A 192.0.2.40
)").value();
    }

    uint16_t ede_of(const Reply& r) {
        auto o = r.option(15);
        return o && o->size() >= 2 ? uint16_t((*o)[0] << 8 | (*o)[1]) : 0xFFFF;
    }

    std::string ede_text(const Reply& r) {
        auto o = r.option(15);
        return o && o->size() > 2 ? std::string(o->begin() + 2, o->end()) : std::string();
    }
}

TEST(DnsServerHooks_Tests, OnQueryDecides) {
    dns::name_server ns;
    ns.put_zone(example());
    std::atomic<int> seen{0};
    ns.on_query = [&seen](const dns::query& q) {
        ++seen;
        if (q.name == "app.example.test." && q.type == dns::type::a) {
            return decision<dns::answer>::replace({.answers = {{"app.example.test.", dns::type::a, 30, "192.0.2.99"}}});
        }
        if (q.name.ends_with(".tracking.example.test.")) {
            return decision<dns::answer>::deny("tracking", dns::nxdomain);
        }
        if (q.name == "refuse.example.test.") {
            return decision<dns::answer>::deny("go away");
        }
        if (q.name == "drop.example.test.") {
            return decision<dns::answer>::deny("", dns::drop);
        }
        if (q.name == "throw.example.test.") {
            throw std::runtime_error("boom");
        }
        if (q.name == "bad.example.test.") {
            return decision<dns::answer>::replace({.answers = {{"bad.example.test.", dns::type::a, 30, "not an address"}}});
        }
        return decision<dns::answer>::allow();
    };
    std::vector<std::string> errors;
    std::mutex em;
    ns.on_error = [&](const sgcl::string& e) {
        std::lock_guard g(em);
        errors.push_back(str(e));
    };
    Served s(ns);
    ASSERT_TRUE(s.ok());
    auto canary = ask_udp(s.port, {.name = "APP.example.test.", .type = 1});   // the fact's name is lowercased
    EXPECT_EQ(canary.data(dns::type::a), (std::vector<std::string>{"192.0.2.99"}));
    EXPECT_FALSE(canary.aa());
    EXPECT_EQ(ask_udp(s.port, {.name = "www.example.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.20"}));
    auto nx = ask_udp(s.port, {.name = "pixel.tracking.example.test.", .type = 1});
    EXPECT_EQ(nx.rcode, int(dns::nxdomain));
    EXPECT_EQ(ede_of(nx), 15);
    EXPECT_EQ(ede_text(nx), "tracking");
    auto refused = ask_udp(s.port, {.name = "refuse.example.test.", .type = 1});
    EXPECT_EQ(refused.rcode, int(dns::refused));
    EXPECT_EQ(ede_of(refused), 18);
    EXPECT_FALSE(ask_udp(s.port, {.name = "drop.example.test.", .type = 1}, 300ms).ok);   // no answer at all
    EXPECT_EQ(ask_udp(s.port, {.name = "throw.example.test.", .type = 1}).rcode, int(dns::servfail));
    EXPECT_EQ(ask_udp(s.port, {.name = "bad.example.test.", .type = 1}).rcode, int(dns::servfail));
    // over TCP the same; a dropped query gets nothing and the connection stays
    EXPECT_EQ(ask_tcp(s.port, {.name = "app.example.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.99"}));
    {
        std::lock_guard g(em);
        EXPECT_EQ(errors.size(), 2u);
    }
    auto st = s.ns.stats();
    EXPECT_GE(st.replaced, 2u);
    EXPECT_GE(st.denied, 3u);
}

TEST(DnsServerHooks_Tests, OnAnswerSeesEveryAnswer) {
    dns::name_server ns;
    ns.put_zone(example());
    std::vector<std::string> log;
    std::mutex lm;
    ns.on_answer = [&](const dns::query& q, const dns::answer& a) {
        {
            std::lock_guard g(lm);
            log.push_back(str(q.name) + " " + str(to_string(q.type)) + " " + str(to_string(a.rcode)) + " " + std::to_string(a.answers.size()) + " " +
                          str(to_string(q.transport)));
        }
        if (q.name == "www.example.test." && !a.answers.empty()) {
            dns::answer changed = a;
            changed.answers[0].data = "192.0.2.21";
            return decision<dns::answer>::replace(changed);
        }
        return decision<dns::answer>::allow();
    };
    Served s(ns);
    ASSERT_TRUE(s.ok());
    EXPECT_EQ(ask_udp(s.port, {.name = "www.example.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.21"}));
    ask_tcp(s.port, {.name = "nope.example.test.", .type = 16});
    std::lock_guard g(lm);
    EXPECT_EQ(log, (std::vector<std::string>{"www.example.test. A NOERROR 1 udp", "nope.example.test. TXT NXDOMAIN 0 tcp"}));
}

TEST(DnsServerHooks_Tests, OnAnswerDoesNotReachTheCache) {
    dns_test::Behaviour b;
    b.zone = {dns_test::rr_a("www.example.test.", 192, 0, 2, 1)};
    dns_test::Server up(b);
    ASSERT_TRUE(up.ok());
    dns::name_server ns;
    forward_all(ns, dns::options{.servers = {sgcl::string(up.address())}});
    std::atomic<int> calls{0};
    ns.on_answer = [&](const dns::query&, const dns::answer& a) {
        if (calls++ == 0 && !a.answers.empty()) {
            dns::answer x = a;
            x.answers[0].data = "203.0.113.1";
            return decision<dns::answer>::replace(x);   // the first client's alone
        }
        return decision<dns::answer>::allow();
    };
    Served s(ns);
    EXPECT_EQ(ask_udp(s.port, {.name = "www.example.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"203.0.113.1"}));
    EXPECT_EQ(ask_udp(s.port, {.name = "www.example.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.1"}));
}

TEST(DnsServerViews_Tests, SplitHorizon) {
    dns::name_server ns;
    ns.put_zone(dns::zone("example.test.", {rr("git.example.test. 300 A 10.0.3.4")}), {.clients = net::ip_set("127.0.0.0/8, 10.0.0.0/8")});
    ns.put_zone(dns::zone("example.test.", {rr("git.example.test. 300 A 203.0.113.4")}));
    Served s(ns);
    ASSERT_TRUE(s.ok());
    EXPECT_EQ(ask_udp(s.port, {.name = "git.example.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"10.0.3.4"}));
    EXPECT_EQ(s.ns.zones().size(), 2u);
    // the view for everyone is find_zone's
    EXPECT_EQ(str(s.ns.find_zone("example.test.")->find("git", dns::type::a)[0].data), "203.0.113.4");
    // put again with the same clients: that view replaced
    s.ns.put_zone(dns::zone("example.test.", {rr("git.example.test. 300 A 10.0.3.5")}), {.clients = net::ip_set("127.0.0.0/8, 10.0.0.0/8")});
    EXPECT_EQ(s.ns.zones().size(), 2u);
    EXPECT_EQ(ask_udp(s.port, {.name = "git.example.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"10.0.3.5"}));
    // a view only for others: the loopback falls to a shorter origin (none: REFUSED)
    dns::name_server only;
    only.put_zone(dns::zone("example.test.", {rr("git.example.test. 300 A 10.0.3.4")}), {.clients = net::ip_set("10.0.0.0/8")});
    Served o(only);
    EXPECT_EQ(ask_udp(o.port, {.name = "git.example.test.", .type = 1}).rcode, int(dns::refused));
    EXPECT_TRUE(s.ns.erase_zone("example.test."));
    EXPECT_FALSE(s.ns.erase_zone("example.test."));
    EXPECT_TRUE(s.ns.zones().empty());
}

TEST(DnsServerViews_Tests, ClientSubnet) {
    dns::name_server ns;
    ns.use_client_subnet = true;
    ns.put_zone(dns::zone("geo.test.", {rr("www.geo.test. 60 A 198.51.100.1")}), {.clients = net::ip_set("198.51.100.0/24")});
    ns.put_zone(dns::zone("geo.test.", {rr("www.geo.test. 60 A 192.0.2.1")}));
    std::string seen_client;
    ns.on_query = [&](const dns::query& q) {
        seen_client = str(q.client.to_string());
        return decision<dns::answer>::allow();
    };
    Served s(ns);
    ASSERT_TRUE(s.ok());
    std::vector<uint8_t> ecs = {0, 1, 24, 0, 198, 51, 100};
    auto r = ask_udp(s.port, {.name = "www.geo.test.", .type = 1, .options = {{8, ecs}}});
    EXPECT_EQ(r.data(dns::type::a), (std::vector<std::string>{"198.51.100.1"}));
    EXPECT_EQ(seen_client, "198.51.100.0");
    ASSERT_NE(r.option(8), nullptr);
    EXPECT_EQ((*r.option(8))[3], 24);   // the scope: the view took the subnet into account
    auto plain = ask_udp(s.port, {.name = "www.geo.test.", .type = 1});
    EXPECT_EQ(plain.data(dns::type::a), (std::vector<std::string>{"192.0.2.1"}));
    // a malformed ECS: FORMERR (RFC 7871 §7.1.2: bits past the source length)
    std::vector<uint8_t> bad = {0, 1, 24, 0, 198, 51, 100, 7};
    EXPECT_EQ(ask_udp(s.port, {.name = "www.geo.test.", .type = 1, .options = {{8, bad}}}).rcode, int(dns::formerr));
}

TEST(DnsBlocklist_Tests, TheFormsOfAList) {
    auto b = dns::blocklist::parse(R"([Adblock Plus 2.0]
! a comment
# another
127.0.0.1 localhost
0.0.0.0 ads.example.test tracker2.example.test # trailing
::1 ip6-localhost
||tracker.example.test^
@@||ok.tracker.example.test^
*.wild.example.test
plain.example.test
@@plain.example.test
||withmodifier.example.test^$important
/regex/
not a name at all
bücher.example.test
)");
    EXPECT_TRUE(b.contains("ads.example.test."));
    EXPECT_TRUE(b.contains("ADS.example.test"));
    EXPECT_FALSE(b.contains("sub.ads.example.test."));   // hosts lines: the name exactly
    EXPECT_TRUE(b.contains("tracker2.example.test."));
    EXPECT_TRUE(b.contains("tracker.example.test."));
    EXPECT_TRUE(b.contains("cdn.tracker.example.test."));
    EXPECT_FALSE(b.contains("ok.tracker.example.test."));   // the exception wins
    EXPECT_FALSE(b.contains("deep.ok.tracker.example.test."));
    EXPECT_TRUE(b.contains("a.wild.example.test."));
    EXPECT_FALSE(b.contains("wild.example.test."));   // *. only under it
    EXPECT_FALSE(b.contains("plain.example.test."));   // excepted exactly
    EXPECT_FALSE(b.contains("localhost."));
    EXPECT_TRUE(b.contains("xn--bcher-kva.example.test."));   // IDNA
    EXPECT_EQ(str(*b.match("cdn.tracker.example.test.")), "||tracker.example.test^");
    EXPECT_FALSE(b.match("www.example.test."));
    EXPECT_EQ(b.size(), 6u);
    EXPECT_EQ(b.exceptions(), 2u);
    EXPECT_EQ(b.invalid(), 3u);
    // the constructor of entries; an empty list; the same list
    dns::blocklist e({"||x.test^", "nonsense here"});
    EXPECT_TRUE(e.contains("a.x.test."));
    EXPECT_EQ(e.invalid(), 1u);
    dns::blocklist none;
    EXPECT_FALSE(none.contains("anything."));
    EXPECT_EQ(none.size(), 0u);
    dns::blocklist copy = b;
    EXPECT_TRUE(copy == b);
    EXPECT_FALSE(copy == none);
}

TEST(DnsBlocklist_Tests, TheActionsInAServer) {
    dns::name_server ns;
    ns.put_zone(example());
    ns.set_blocklist(dns::blocklist::parse("0.0.0.0 ads.example.test\n||tracker.example.test^\n@@||ok.tracker.example.test^\n"));
    Served s(ns);
    ASSERT_TRUE(s.ok());
    auto a = ask_udp(s.port, {.name = "ads.example.test.", .type = 1});
    EXPECT_EQ(a.data(dns::type::a), (std::vector<std::string>{"0.0.0.0"}));
    ASSERT_FALSE(a.answer.answers.empty());
    EXPECT_EQ(a.answer.answers[0].ttl, 10u);
    EXPECT_EQ(ede_of(a), 15);
    EXPECT_EQ(ede_text(a), "0.0.0.0 ads.example.test");
    EXPECT_EQ(ask_udp(s.port, {.name = "cdn.tracker.example.test.", .type = 28}).data(dns::type::aaaa), (std::vector<std::string>{"::"}));
    auto mx = ask_udp(s.port, {.name = "cdn.tracker.example.test.", .type = 15});
    EXPECT_EQ(mx.rcode, 0);
    EXPECT_TRUE(mx.answer.answers.empty());   // NODATA for the other types
    EXPECT_EQ(ask_udp(s.port, {.name = "ok.tracker.example.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.30"}));
    // reloaded with the other actions
    s.ns.set_blocklist(dns::blocklist::parse("ads.example.test\n", {.blocked = dns::blocklist::action::nxdomain, .ttl = 5}));
    EXPECT_EQ(ask_udp(s.port, {.name = "ads.example.test.", .type = 1}).rcode, int(dns::nxdomain));
    EXPECT_EQ(ask_udp(s.port, {.name = "cdn.tracker.example.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.31"}));
    s.ns.set_blocklist(dns::blocklist::parse("ads.example.test\n", {.blocked = dns::blocklist::action::refused}));
    EXPECT_EQ(ask_udp(s.port, {.name = "ads.example.test.", .type = 1}).rcode, int(dns::refused));
    s.ns.set_blocklist(dns::blocklist());
    EXPECT_EQ(ask_udp(s.port, {.name = "ads.example.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.40"}));
    EXPECT_GE(s.ns.stats().blocked, 4u);
}

// A hosts line of many names is kept once and given whole by match(): on
// 34ecd489d each name kept its own copy of the line, cut at 65535 bytes
// without a word (the module review's C1), so match() of a name on a line
// of 8000 names (about 120 KB) gave 65535 bytes of it
TEST(DnsBlocklist_Tests, AHostsLineOfManyNamesIsGivenWhole) {
    std::string line = "0.0.0.0";
    for (int i = 0; i < 8000; ++i) {
        line += " name" + std::to_string(i) + ".long.example.test";
    }
    ASSERT_GT(line.size(), 65535u * 2);
    auto b = dns::blocklist::parse(sgcl::string(line + "\n||other.example.test^\n"));
    EXPECT_EQ(b.size(), 8001u);
    EXPECT_EQ(b.invalid(), 0u);
    auto m = b.match("name7999.long.example.test.");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->size(), line.size());
    EXPECT_EQ(str(*m), line);
    auto first = b.match("NAME0.long.example.test");
    ASSERT_TRUE(first);
    EXPECT_EQ(str(*first), line);
    EXPECT_EQ(str(*b.match("x.other.example.test.")), "||other.example.test^");
    // the blocklist(entries) form keeps such a line as well
    dns::blocklist e({sgcl::string(line)});
    ASSERT_TRUE(e.match("name4000.long.example.test."));
    EXPECT_EQ(e.match("name4000.long.example.test.")->size(), line.size());
}

// The arenas of names and lines are bounded by the width of their offsets
// (nd::blocklist_arena_max, 4 GiB - 1): a line whose entries would pass it is
// refused and counted in invalid(), never cut nor wrapped. The bound lowered
// here to reach it (a test hook of the library, restored)
TEST(DnsBlocklist_Tests, ALinePastTheArenaIsRefusedAndCounted) {
    struct Restore {
        uint64_t was = nd::blocklist_arena_max;
        ~Restore() {
            nd::blocklist_arena_max = was;
        }
    } restore;
    nd::blocklist_arena_max = 64;
    // the lines' arena: the first line keeps 30 bytes, the second 34 (64 in
    // all, the bound itself: kept); the third and the fourth would pass it
    // and are refused, nothing of them added
    auto b = dns::blocklist::parse(sgcl::string(std::string("||one.example.test^ # 30 bytes\n") +
                                                "||two.example.test^ # thirty three\n" +
                                                "||three.example.test^\n" +
                                                "@@||ok.example.test^\n"));
    EXPECT_TRUE(b.contains("a.one.example.test."));
    EXPECT_TRUE(b.contains("a.two.example.test."));
    EXPECT_FALSE(b.contains("a.three.example.test."));
    EXPECT_EQ(b.size(), 2u);
    EXPECT_EQ(b.exceptions(), 0u);
    EXPECT_EQ(b.invalid(), 2u);
    EXPECT_EQ(str(*b.match("a.two.example.test.")), "||two.example.test^ # thirty three");
    // the names' arena: a hosts line of ten names of 17 wire bytes each, its
    // text 167 bytes; at 168 the text fits and the tenth name (170 bytes of
    // names) does not: nine kept, the line counted
    nd::blocklist_arena_max = 168;
    std::string ten = "0.0.0.0";
    for (int i = 0; i < 10; ++i) {
        ten += " a" + std::to_string(i) + ".example.test";
    }
    ASSERT_EQ(ten.size(), 167u);
    auto h = dns::blocklist::parse(sgcl::string(ten + "\n"));
    EXPECT_TRUE(h.contains("a8.example.test."));
    EXPECT_FALSE(h.contains("a9.example.test."));
    EXPECT_EQ(h.size(), 9u);
    EXPECT_EQ(h.invalid(), 1u);
}

// The extra text of a blocked answer is the entry's line cut at 200 bytes
// where a character starts (RFC 8914 §2: EXTRA-TEXT is UTF-8): on
// 34ecd489d the cut fell inside "ż" (C5 BC), its first byte sent alone, and
// the server copied the whole line per blocked query
TEST(DnsBlocklist_Tests, TheExtraTextOfABlockedAnswerEndsOnACharacter) {
    dns::name_server ns;
    ns.put_zone(example());
    std::string line = "0.0.0.0 ads.example.test # ";
    line += std::string(199 - line.size(), 'x');
    line += "żółw";   // byte 199 starts "ż", byte 200 continues it
    ASSERT_EQ(uint8_t(line[199]), 0xC5u);
    ASSERT_EQ(uint8_t(line[200]), 0xBCu);
    ns.set_blocklist(dns::blocklist::parse(sgcl::string(line + "\n")));
    Served s(ns);
    ASSERT_TRUE(s.ok());
    auto a = ask_udp(s.port, {.name = "ads.example.test.", .type = 1});
    EXPECT_EQ(ede_of(a), 15);
    const std::string t = ede_text(a);
    EXPECT_EQ(t.size(), 199u);
    EXPECT_EQ(t, line.substr(0, 199));
    // a text of 200 bytes or less goes whole; one of exactly 200 ending in a
    // character of two bytes too
    std::string whole = "0.0.0.0 ads.example.test # ";
    whole += std::string(198 - whole.size(), 'y');
    whole += "ż";
    ASSERT_EQ(whole.size(), 200u);
    s.ns.set_blocklist(dns::blocklist::parse(sgcl::string(whole + "\n")));
    EXPECT_EQ(ede_text(ask_udp(s.port, {.name = "ads.example.test.", .type = 1})), whole);
    // the cut by itself: at most three bytes back, never inside a character
    EXPECT_EQ(nd::dns_ede_text_size(std::string(250, 'a')), 200u);
    EXPECT_EQ(nd::dns_ede_text_size(std::string(198, 'a') + "\xF0\x9F\x98\x80"), 198u);   // U+1F600 over 198..201
    EXPECT_EQ(nd::dns_ede_text_size(std::string(197, 'a') + "\xF0\x9F\x98\x80" + "b"), 197u);
    EXPECT_EQ(nd::dns_ede_text_size(std::string(196, 'a') + "\xF0\x9F\x98\x80" + "b"), 200u);
    EXPECT_EQ(nd::dns_ede_text_size(""), 0u);
}

TEST(DnsBlocklist_Tests, AMillionEntries) {
    std::string text;
    text.reserve(30 << 20);
    for (int i = 0; i < 1000000; ++i) {
        text += "0.0.0.0 host" + std::to_string(i) + ".ads.example\n";
    }
    auto b = dns::blocklist::parse(sgcl::string(text));
    EXPECT_EQ(b.size(), 1000000u);
    EXPECT_TRUE(b.contains("host999999.ads.example."));
    EXPECT_FALSE(b.contains("host1000000.ads.example."));
    EXPECT_FALSE(b.contains("ads.example."));
}

TEST(DnsBlocklist_Tests, LoadFromFiles) {
    auto d = std::filesystem::temp_directory_path() / ("sgcl_blocklist_" + std::to_string(::getpid()));
    std::filesystem::create_directories(d);
    {
        std::ofstream(d / "a.txt") << "0.0.0.0 one.test\n";
        std::ofstream(d / "b.txt") << "||two.test^\n";
    }
    sgcl::vector<sgcl::string> paths = {sgcl::string((d / "a.txt").string()), sgcl::string((d / "b.txt").string())};
    auto b = dns::blocklist::load(paths);
    ASSERT_TRUE(b);
    EXPECT_TRUE(b->contains("one.test."));
    EXPECT_TRUE(b->contains("x.two.test."));
    auto one = dns::blocklist::async_load(sgcl::string((d / "a.txt").string())).wait();
    ASSERT_TRUE(one);
    EXPECT_EQ(one->size(), 1u);
    EXPECT_FALSE(dns::blocklist::load(sgcl::string((d / "missing.txt").string())));
    std::filesystem::remove_all(d);
}

TEST(DnsServerRpz_Tests, TriggersAndActions) {
    dns::name_server ns;
    ns.put_zone(example());
    ns.put_zone(dns::zone::parse(R"($ORIGIN rpz.local.
@ 60 SOA localhost. h.localhost. 1 3600 600 86400 60
@ 60 NS localhost.
www.example.test 60 CNAME .
*.cdn.example.test 60 CNAME *.
pass.example.test 60 CNAME rpz-passthru.
drop.example.test 60 CNAME rpz-drop.
tcp.example.test 60 CNAME rpz-tcp-only.
local.example.test 60 A 192.0.2.250
local.example.test 60 TXT "local data"
redirect.example.test 60 CNAME walled.garden.test.
24.0.2.0.192.rpz-ip 60 CNAME .
)").value());
    ns.policy_zones = {"rpz.local."};
    Served s(ns);
    ASSERT_TRUE(s.ok());
    auto nx = ask_udp(s.port, {.name = "www.example.test.", .type = 1});
    EXPECT_EQ(nx.rcode, int(dns::nxdomain));
    EXPECT_EQ(ede_of(nx), 15);
    auto nodata = ask_udp(s.port, {.name = "img.cdn.example.test.", .type = 1});
    EXPECT_EQ(nodata.rcode, 0);
    EXPECT_TRUE(nodata.answer.answers.empty());
    EXPECT_FALSE(ask_udp(s.port, {.name = "drop.example.test.", .type = 1}, 300ms).ok);
    EXPECT_TRUE(ask_udp(s.port, {.name = "tcp.example.test.", .type = 1}).tc());
    EXPECT_EQ(ask_udp(s.port, {.name = "local.example.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.250"}));
    EXPECT_EQ(ask_udp(s.port, {.name = "local.example.test.", .type = 16}).data(dns::type::txt), (std::vector<std::string>{"\"local data\""}));
    EXPECT_EQ(ask_udp(s.port, {.name = "redirect.example.test.", .type = 1}).data(dns::type::cname), (std::vector<std::string>{"walled.garden.test."}));
    // response IP: app.example.test. answers 192.0.2.10, inside 192.0.2.0/24
    EXPECT_EQ(ask_udp(s.port, {.name = "app.example.test.", .type = 1}).rcode, int(dns::nxdomain));
    // passthru: the name's real answer even though its address is in 192.0.2.0/24
    dns::name_server pass;
    pass.put_zone(dns::zone::parse("$ORIGIN example.test.\n@ 60 SOA ns h 1 2 3 4 60\npass 60 A 192.0.2.77\n").value());
    pass.put_zone(dns::zone::parse("$ORIGIN rpz.local.\n@ 60 SOA ns h 1 2 3 4 60\npass.example.test 60 CNAME rpz-passthru.\n24.0.2.0.192.rpz-ip 60 CNAME .\n").value());
    pass.policy_zones = {"rpz.local."};
    Served p(pass);
    EXPECT_EQ(ask_udp(p.port, {.name = "pass.example.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.77"}));
    // the policy zone itself is no data
    EXPECT_EQ(ask_udp(s.port, {.name = "local.example.test.rpz.local.", .type = 1}).rcode, int(dns::refused));
}

TEST(DnsServerRpz_Tests, ClientIpTrigger) {
    dns::name_server ns;
    ns.put_zone(example());
    ns.put_zone(dns::zone::parse("$ORIGIN rpz.local.\n@ 60 SOA ns h 1 2 3 4 60\n32.1.0.0.127.rpz-client-ip 60 CNAME .\n").value());
    ns.policy_zones = {"rpz.local."};
    Served s(ns);
    ASSERT_TRUE(s.ok());
    EXPECT_EQ(ask_udp(s.port, {.name = "www.example.test.", .type = 1}).rcode, int(dns::nxdomain));   // every name, for 127.0.0.1
    // the trigger names of IPv6
    nd::DnsName owner, below;
    nd::dns_name_from_text("128.1.zz.db8.2001.rpz-ip.rpz.", owner);
    nd::dns_name_from_text("rpz-ip.rpz.", below);
    auto n6 = nd::ns_rpz_network(owner, below);
    ASSERT_TRUE(n6);
    EXPECT_EQ(str(n6->to_string()), "2001:db8::1/128");
    nd::dns_name_from_text("48.zz.db8.2001.rpz-ip.rpz.", owner);
    auto prefix = nd::ns_rpz_network(owner, below);
    ASSERT_TRUE(prefix);
    EXPECT_EQ(str(prefix->to_string()), "2001:db8::/48");
}
