//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns's UPDATE client (RFC 2136) and TSIG (RFC 8945): the key's text
// forms (tsig-keygen's clause, nsupdate -y's), the update's message (the
// classes and TTLs of RFC 2136 §2.4 and §2.5, by hand from its tables), and
// BIND 9's named as the oracle: every algorithm signs updates named accepts
// and verifies named's signed answers; prerequisites failing with their
// rcodes; unsigned updates refused; an unknown key's unsigned BADKEY waited
// past to the timeout (§5.4); BADTIME from a clock an hour ahead; the zone
// found by its SOA; an update past 512 bytes over TCP; a spoofed unsigned
// answer before named's own waited past; stop. Skipped where named is not
// installed.
#include <tests/types.h>
#include <tests/net/bind_named.h>
#include <sgcl/async/timer.h>
#include <sgcl/crypto/crypto.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net/net.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/dns_update.h>
#include <src/net/detail/tsig.h>

#include <array>
#include <atomic>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {
    using sgcl::net::dns;
    namespace nd = sgcl::net::detail;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    const char* Zone = R"($TTL 300
@ IN SOA ns1.example.test. admin.example.test. 1 3600 600 86400 300
@ IN NS ns1.example.test.
ns1 IN A 127.0.0.1
www IN A 192.0.2.1
www IN A 192.0.2.2
mail IN MX 10 www.example.test.
)";

    // named with example.test., updates allowed to the keys given
    struct Named {
        sgcl::vector<dns::tsig_key> keys;
        std::unique_ptr<bind_test::named> n;

        explicit Named(sgcl::vector<dns::tsig_key> k)
        : keys(std::move(k)) {
            std::string conf;
            std::string allow;
            for (auto& key : keys) {
                conf += std::string(key.to_string().as_string_view());   // our clause, as named reads it
                allow += "key \"" + str(key.name()) + "\"; ";
            }
            conf += "zone \"example.test\" { type primary; file \"db.example.test\"; allow-update { " + allow + "}; };\n";
            n = std::make_unique<bind_test::named>(conf, std::vector<std::pair<std::string, std::string>>{{"db.example.test", Zone}});
        }

        std::string dig(const std::string& name, const char* type) const {
            return bind_test::run("dig @127.0.0.1 -p " + std::to_string(n->port()) + " +short " + name + " " + type + " | sort");
        }
    };

    dns::update_options to(const Named& named, optional<dns::tsig_key> key) {
        dns::update_options o;
        o.server = sgcl::string(named.n->address());
        o.key = key;
        o.timeout = 30 * second;
        return o;
    }

    dns::record rr(const char* name, dns::type t, const char* data = "", uint32_t ttl = 300) {
        return dns::record{sgcl::string(name), t, ttl, sgcl::string(data)};
    }

    bool have_named() {
        static const bool h = bind_test::have("named") && bind_test::have("dig");
        return h;
    }
}

TEST(DnsTsig, KeyTexts) {
    // tsig-keygen's clause (its own output when it is there, else the form it prints)
    std::string text = bind_test::have("tsig-keygen") ? bind_test::run("tsig-keygen -a hmac-sha384 gen-key.example.")
                                                      : "key \"gen-key.example\" {\n\talgorithm hmac-sha384;\n\tsecret \"bWFkZSB1cCBmb3IgdGhlIHRlc3Q=\";\n};\n";
    auto k = dns::tsig_key::parse(sgcl::string(text));
    ASSERT_TRUE(k) << str(k.error().message()) << " " << text;
    EXPECT_EQ(str(k->name()), "gen-key.example");   // as written: tsig-keygen drops the final dot
    EXPECT_EQ(k->algorithm(), dns::tsig_algorithm::hmac_sha384);
    // to_string reads back to the same key: name, algorithm, secret (the MAC of a message agrees)
    auto back = dns::tsig_key::parse(k->to_string().as_string_view());
    ASSERT_TRUE(back);
    EXPECT_EQ(str(back->name()), "gen-key.example");
    EXPECT_EQ(back->algorithm(), dns::tsig_algorithm::hmac_sha384);
    uint8_t m[12] = {1, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    uint8_t a[64], b[64];
    nd::TsigVariables v;
    v.time_signed = 1700000000;
    ASSERT_TRUE(nd::tsig_mac(*nd::DnsAccess::key_state(*k), nullptr, 0, true, m, 12, 0, 0x0102, v, false, a));
    ASSERT_TRUE(nd::tsig_mac(*nd::DnsAccess::key_state(*back), nullptr, 0, true, m, 12, 0, 0x0102, v, false, b));
    EXPECT_EQ(std::memcmp(a, b, 48), 0);
    // nsupdate -y's forms
    auto y = dns::tsig_key::parse("hmac-sha512:y-key:c2VjcmV0IGJ5dGVz");
    ASSERT_TRUE(y);
    EXPECT_EQ(str(y->name()), "y-key");
    EXPECT_EQ(y->algorithm(), dns::tsig_algorithm::hmac_sha512);
    auto plain = dns::tsig_key::parse("y-key.:c2VjcmV0IGJ5dGVz");
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->algorithm(), dns::tsig_algorithm::hmac_sha256);
    EXPECT_TRUE(bool(dns::tsig_key(sgcl::string("HMAC-SHA1:k:c2VjcmV0"))));
    // what is not a key: invalid_tsig_key (a text that names DNS: "invalid TSIG key", never "malformed mail message"),
    // or the constructor's throw
    for (const char* bad : {"", "key", "key \"k\" { algorithm hmac-md5; secret \"c2VjcmV0\"; };", "key \"k\" { algorithm hmac-sha256; };",
                            "key \"k\" { secret \"c2VjcmV0\"; algorithm hmac-sha256; bogus x; };", "key \"k\" { algorithm hmac-sha256; secret \"!!!\"; };",
                            "key \"k\" { algorithm hmac-sha256; secret \"c2VjcmV0\";", "hmac-md5:k:c2VjcmV0", "k:", ":c2VjcmV0", "nocolon",
                            "a\"b:c2VjcmV0", "a b:c2VjcmV0", "a\\032b:c2VjcmV0"}) {   // a name to_string could not quote back
        auto r = dns::tsig_key::parse(sgcl::string(bad));
        ASSERT_FALSE(r) << bad;
        EXPECT_EQ(r.error().code(), sgcl::net::errc::invalid_tsig_key) << bad;
        EXPECT_EQ(r.error().code().message(), "invalid TSIG key") << bad;
    }
    EXPECT_THROW(dns::tsig_key(sgcl::string("nocolon")), std::exception);
    // the fields' contract
    dns::tsig_key::fields f;
    f.name = "k.";
    EXPECT_THROW((dns::tsig_key(std::move(f))), std::invalid_argument);   // an empty secret
    dns::tsig_key::fields g;
    g.secret = crypto::secret_bytes(8);
    EXPECT_THROW((dns::tsig_key(std::move(g))), std::invalid_argument);   // no name
    // generate: 32 random bytes (64 for SHA-384 and SHA-512); two keys differ
    auto g1 = dns::tsig_key::generate("gen.");
    auto g2 = dns::tsig_key::generate("gen.");
    EXPECT_EQ(nd::DnsAccess::key_state(g1)->secret.size(), 32u);
    EXPECT_EQ(nd::DnsAccess::key_state(dns::tsig_key::generate("gen.", dns::tsig_algorithm::hmac_sha512))->secret.size(), 64u);
    EXPECT_NE(nd::DnsAccess::key_state(g1)->secret, nd::DnsAccess::key_state(g2)->secret);
    // a handle: copies are the same key; a default one is none
    dns::tsig_key c = g1;
    EXPECT_TRUE(c == g1);
    EXPECT_FALSE(g1 == g2);
    EXPECT_FALSE(bool(dns::tsig_key()));
    // a key text far too long: refused before any work
    EXPECT_FALSE(dns::tsig_key::parse(sgcl::string(std::string(20000, ' '))));
}

// RFC 2136 §2.4 and §2.5 by hand: the zone section, each prerequisite's and
// each update's class, type, TTL and RDLENGTH
TEST(DnsUpdate, MessageWireForm) {
    dns::update u;
    u.rrsets_exist = {rr("a.example.test.", dns::type::a), rr("b.example.test.", dns::type::a, "192.0.2.7")};
    u.names_in_use = {"c.example.test."};
    u.rrsets_not_exist = {rr("d.example.test.", dns::type::txt)};
    u.names_not_in_use = {"e.example.test."};
    u.remove = {rr("f.example.test.", dns::type::a), rr("g.example.test.", dns::type::any), rr("h.example.test.", dns::type::a, "192.0.2.8")};
    u.add = {rr("i.example.test.", dns::type::a, "192.0.2.9", 60)};
    nd::DnsName zone;
    ASSERT_TRUE(nd::dns_name_from_text("example.test.", zone));
    auto m = nd::update_message(u, zone, 0x1234);
    ASSERT_TRUE(m) << str(m.error().message());
    nd::DnsReader r(m->data(), m->size());
    nd::DnsHeader h;
    ASSERT_TRUE(r.header(h));
    EXPECT_EQ(h.id, 0x1234);
    EXPECT_EQ(h.opcode(), 5);
    EXPECT_EQ(h.questions, 1);      // ZOCOUNT
    EXPECT_EQ(h.answers, 5);        // PRCOUNT
    EXPECT_EQ(h.authorities, 4);    // UPCOUNT
    EXPECT_EQ(h.additionals, 0);
    nd::DnsName zn;
    uint16_t zt = 0, zc = 0;
    ASSERT_TRUE(r.question(zn, zt, zc));
    EXPECT_EQ(zt, 6);   // SOA
    EXPECT_EQ(zc, 1);   // IN
    struct Want {
        const char* name;
        uint16_t type, klass;
        uint32_t ttl;
        size_t length;
    } want[] = {
        {"a.example.test.", 1, 255, 0, 0},    // §2.4.1 RRset exists (value independent): ANY, TTL 0, no data
        {"b.example.test.", 1, 1, 0, 4},      // §2.4.2 value dependent: the zone's class, TTL 0, the data
        {"c.example.test.", 255, 255, 0, 0},  // §2.4.4 name is in use: type ANY, class ANY
        {"d.example.test.", 16, 254, 0, 0},   // §2.4.3 RRset does not exist: NONE
        {"e.example.test.", 255, 254, 0, 0},  // §2.4.5 name is not in use: type ANY, class NONE
        {"f.example.test.", 1, 255, 0, 0},    // §2.5.2 delete an RRset: ANY, TTL 0
        {"g.example.test.", 255, 255, 0, 0},  // §2.5.3 delete all RRsets of a name: type ANY, class ANY
        {"h.example.test.", 1, 254, 0, 4},    // §2.5.4 delete an RR: NONE, TTL 0, the data
        {"i.example.test.", 1, 1, 60, 4},     // §2.5.1 add: IN, its TTL, the data
    };
    for (auto& w : want) {
        nd::DnsReader::Record rec;
        ASSERT_TRUE(r.record(rec)) << w.name;
        EXPECT_EQ(str(nd::dns_name_string(rec.name)), w.name);
        EXPECT_EQ(rec.type, w.type) << w.name;
        EXPECT_EQ(rec.klass, w.klass) << w.name;
        EXPECT_EQ(rec.ttl, w.ttl) << w.name;
        EXPECT_EQ(rec.length, w.length) << w.name;
    }
    EXPECT_EQ(r.position(), m->size());
    // an update of the zone alone: a valid no-op message
    auto empty = nd::update_message(dns::update{}, zone, 1);
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->size(), 12u + zone.size + 4);
    // the contract: a prerequisite both with and without data, a record that does not read, a name outside the zone
    dns::update mixed;
    mixed.rrsets_exist = {rr("a.example.test.", dns::type::a), rr("A.example.test.", dns::type::a, "192.0.2.1")};
    EXPECT_EQ(nd::update_message(mixed, zone, 1).error().code(), std::errc::invalid_argument);
    dns::update unread;
    unread.add = {rr("a.example.test.", dns::type::a, "not an address")};
    EXPECT_EQ(nd::update_message(unread, zone, 1).error().code(), std::errc::invalid_argument);
    dns::update outside;
    outside.add = {rr("a.example.org.", dns::type::a, "192.0.2.1")};
    EXPECT_EQ(nd::update_message(outside, zone, 1).error().code(), std::errc::invalid_argument);
    dns::update no_data;
    no_data.add = {rr("a.example.test.", dns::type::a)};
    EXPECT_EQ(nd::update_message(no_data, zone, 1).error().code(), std::errc::invalid_argument);
    // a name of 255 bytes (the most) under the zone
    std::string longest;
    while (longest.size() + 2 + 14 < 253) {
        longest += "a.";
    }
    longest += "example.test.";
    dns::update big_name;
    big_name.add = {rr(longest.c_str(), dns::type::txt, "\"x\"")};
    EXPECT_TRUE(nd::update_message(big_name, zone, 1)) << longest.size();
    // 64 KB of changes: past a message (refused, EINVAL), never cut
    dns::update huge;
    for (int i = 0; i < 400; ++i) {
        huge.add.push_back(rr("t.example.test.", dns::type::txt, ("\"" + std::string(200, char('a' + i % 26)) + std::to_string(i) + "\"").c_str()));
    }
    auto h64 = nd::update_message(huge, zone, 1);
    ASSERT_FALSE(h64);
    EXPECT_EQ(h64.error().code(), std::errc::invalid_argument);
}

// Every algorithm: an update signed by our key, which named verifies; named's
// signed answer verified by us (a wrong answer MAC would be waited past to
// the timeout, not succeed)
TEST(DnsUpdateNamed, EveryAlgorithm) {
    if (!have_named()) {
        GTEST_SKIP() << "no named";
    }
    sgcl::vector<dns::tsig_key> keys;
    for (auto a : {dns::tsig_algorithm::hmac_sha256, dns::tsig_algorithm::hmac_sha384, dns::tsig_algorithm::hmac_sha512, dns::tsig_algorithm::hmac_sha224,
                   dns::tsig_algorithm::hmac_sha1}) {
        keys.push_back(dns::tsig_key::generate(sgcl::string("key-" + std::to_string(int(a)) + ".example."), a));
    }
    Named named(keys);
    ASSERT_TRUE(*named.n) << named.n->log();
    for (size_t i = 0; i < keys.size(); ++i) {
        dns::update u;
        u.zone = "example.test.";
        u.add = {rr(("alg" + std::to_string(i) + ".example.test.").c_str(), dns::type::a, ("192.0.2." + std::to_string(10 + i)).c_str())};
        auto r = dns::send_update(u, to(named, keys[i]));
        ASSERT_TRUE(r) << i << " " << str(r.error().message()) << " " << str(r.error().path()) << named.n->log();
        EXPECT_EQ(named.dig("alg" + std::to_string(i) + ".example.test.", "A"), "192.0.2." + std::to_string(10 + i) + "\n");
    }
}

TEST(DnsUpdateNamed, ChangesAndPrerequisites) {
    if (!have_named()) {
        GTEST_SKIP() << "no named";
    }
    auto key = dns::tsig_key::generate("upd.example.");
    Named named({key});
    ASSERT_TRUE(*named.n);
    auto send = [&](const dns::update& u) {
        return dns::send_update(u, to(named, key));
    };
    // add two, remove one record, remove the RRset
    dns::update add;
    add.zone = "example.test.";
    add.add = {rr("x.example.test.", dns::type::a, "192.0.2.21"), rr("x.example.test.", dns::type::a, "192.0.2.22"), rr("x.example.test.", dns::type::txt, "\"hello\"")};
    ASSERT_TRUE(send(add));
    EXPECT_EQ(named.dig("x.example.test.", "A"), "192.0.2.21\n192.0.2.22\n");
    dns::update rm_one;
    rm_one.zone = "example.test.";
    rm_one.remove = {rr("x.example.test.", dns::type::a, "192.0.2.21")};
    ASSERT_TRUE(send(rm_one));
    EXPECT_EQ(named.dig("x.example.test.", "A"), "192.0.2.22\n");
    dns::update rm_set;
    rm_set.zone = "example.test.";
    rm_set.remove = {rr("x.example.test.", dns::type::a)};
    ASSERT_TRUE(send(rm_set));
    EXPECT_EQ(named.dig("x.example.test.", "A"), "");
    EXPECT_EQ(named.dig("x.example.test.", "TXT"), "\"hello\"\n");
    dns::update rm_name;
    rm_name.zone = "example.test.";
    rm_name.remove = {rr("x.example.test.", dns::type::any)};
    ASSERT_TRUE(send(rm_name));
    EXPECT_EQ(named.dig("x.example.test.", "TXT"), "");
    // prerequisites that hold, and each that fails with its rcode
    dns::update holds;
    holds.zone = "example.test.";
    holds.rrsets_exist = {rr("www.example.test.", dns::type::a)};
    holds.names_in_use = {"mail.example.test."};
    holds.rrsets_not_exist = {rr("www.example.test.", dns::type::txt)};
    holds.names_not_in_use = {"nothing.example.test."};
    holds.add = {rr("y.example.test.", dns::type::a, "192.0.2.30")};
    ASSERT_TRUE(send(holds));
    EXPECT_EQ(named.dig("y.example.test.", "A"), "192.0.2.30\n");
    struct Case {
        dns::update u;
        const char* rcode;
    };
    auto base = [] {
        dns::update u;
        u.zone = "example.test.";
        u.add = {rr("z.example.test.", dns::type::a, "192.0.2.40")};
        return u;
    };
    sgcl::vector<Case> cases;
    cases.push_back({base(), "YXDOMAIN"});
    cases.back().u.names_not_in_use = {"www.example.test."};
    cases.push_back({base(), "NXDOMAIN"});
    cases.back().u.names_in_use = {"nothing.example.test."};
    cases.push_back({base(), "YXRRSET"});
    cases.back().u.rrsets_not_exist = {rr("www.example.test.", dns::type::a)};
    cases.push_back({base(), "NXRRSET"});
    cases.back().u.rrsets_exist = {rr("www.example.test.", dns::type::a, "192.0.2.1")};   // the RRset has two records: not exactly this one
    for (auto& c : cases) {
        auto r = send(c.u);
        ASSERT_FALSE(r) << c.rcode;
        EXPECT_EQ(r.error().code(), sgcl::net::errc::dns_prerequisite_failed) << c.rcode;
        EXPECT_EQ(str(r.error().path()), c.rcode);
    }
    EXPECT_EQ(named.dig("z.example.test.", "A"), "");   // all or nothing
    // the exact RRset (value dependent, both records) holds
    dns::update exact = base();
    exact.rrsets_exist = {rr("www.example.test.", dns::type::a, "192.0.2.1"), rr("www.example.test.", dns::type::a, "192.0.2.2")};
    ASSERT_TRUE(send(exact));
    // unsigned: named refuses (REFUSED); a zone it does not serve: NOTAUTH
    dns::update unsigned_one = base();
    auto r = dns::send_update(unsigned_one, to(named, nullopt));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), sgcl::net::errc::dns_refused);
    EXPECT_EQ(str(r.error().path()), "REFUSED");
    dns::update other;
    other.zone = "other.test.";
    other.add = {rr("a.other.test.", dns::type::a, "192.0.2.1")};
    r = send(other);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), sgcl::net::errc::dns_refused);
    EXPECT_EQ(str(r.error().path()), "NOTAUTH");
}

// A key named does not know: its NOTAUTH/BADKEY comes unsigned (RFC 8945
// §5.3.2), which the client may not take as the answer (§5.4): waited past
// to the timeout, then tsig_failed naming the unsigned BADKEY
TEST(DnsUpdateNamed, UnsignedErrorsWaitedPast) {
    if (!have_named()) {
        GTEST_SKIP() << "no named";
    }
    auto key = dns::tsig_key::generate("known.example.");
    Named named({key});
    ASSERT_TRUE(*named.n);
    dns::update u;
    u.zone = "example.test.";
    u.add = {rr("w.example.test.", dns::type::a, "192.0.2.50")};
    auto o = to(named, dns::tsig_key::generate("unknown.example."));
    o.timeout = 2 * second;   // the outcome is the timeout itself
    auto r = dns::send_update(u, o);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), sgcl::net::errc::tsig_failed);
    EXPECT_NE(str(r.error().path()).find("BADKEY (unsigned"), std::string::npos) << str(r.error().path());
    // the same key name with another secret: BADSIG, unsigned, waited past the same way
    dns::tsig_key::fields f;
    f.name = "known.example.";
    f.secret = crypto::secret_bytes(32);
    auto r2 = dns::send_update(u, [&] {
        auto x = to(named, dns::tsig_key(std::move(f)));
        x.timeout = 2 * second;
        return x;
    }());
    ASSERT_FALSE(r2);
    EXPECT_EQ(r2.error().code(), sgcl::net::errc::tsig_failed);
    EXPECT_NE(str(r2.error().path()).find("BADSIG (unsigned"), std::string::npos) << str(r2.error().path());
    EXPECT_EQ(named.dig("w.example.test.", "A"), "");
}

// This clock an hour ahead: named answers BADTIME, signed, with its own time
// in Other Data (RFC 8945 §5.2.3); the client verifies it and reports it
TEST(DnsUpdateNamed, BadTime) {
    if (!have_named()) {
        GTEST_SKIP() << "no named";
    }
    auto key = dns::tsig_key::generate("time.example.");
    Named named({key});
    ASSERT_TRUE(*named.n);
    async::manual_clock clock;
    clock.install();
    clock.advance(std::chrono::hours(1));
    dns::update u;
    u.zone = "example.test.";
    u.add = {rr("t.example.test.", dns::type::a, "192.0.2.60")};
    auto o = to(named, key);
    o.timeout = std::chrono::hours(2);   // the manual clock's: the answer comes at once
    auto r = dns::send_update(u, o);
    clock.uninstall();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), sgcl::net::errc::tsig_failed);
    EXPECT_NE(str(r.error().path()).find("BADTIME (the server's time"), std::string::npos) << str(r.error().path());
}

// The zone found by its SOA from the first name (RFC 2136 §4.3); an update
// past 512 bytes sent over TCP
TEST(DnsUpdateNamed, ZoneFoundAndTcp) {
    if (!have_named()) {
        GTEST_SKIP() << "no named";
    }
    auto key = dns::tsig_key::generate("find.example.");
    Named named({key});
    ASSERT_TRUE(*named.n);
    dns::update u;
    u.add = {rr("deep.below.example.test.", dns::type::a, "192.0.2.70")};
    auto o = to(named, key);
    o.dns.servers = {sgcl::string(named.n->address())};
    auto r = dns::send_update(u, o);
    ASSERT_TRUE(r) << str(r.error().message()) << " " << str(r.error().path());
    EXPECT_EQ(named.dig("deep.below.example.test.", "A"), "192.0.2.70\n");
    dns::update big;
    big.zone = "example.test.";
    for (int i = 0; i < 20; ++i) {
        big.add.push_back(rr("big.example.test.", dns::type::txt, ("\"" + std::string(60, char('a' + i)) + "\"").c_str()));
    }
    r = dns::send_update(big, to(named, key));
    ASSERT_TRUE(r) << str(r.error().message());
    const std::string txt = named.dig("big.example.test.", "TXT");
    EXPECT_EQ(std::count(txt.begin(), txt.end(), '\n'), 20);
    // a zone none of whose names has an SOA above it on the server: no_data
    dns::update nowhere;
    nowhere.add = {rr("a.nowhere.invalid.", dns::type::a, "192.0.2.1")};
    auto n = dns::send_update(nowhere, o);
    ASSERT_FALSE(n);
}

// A spoofed unsigned answer (the update's id, NOERROR) arrives before
// named's: waited past; named's signed answer taken
TEST(DnsUpdateNamed, SpoofedAnswerWaitedPast) {
    if (!have_named()) {
        GTEST_SKIP() << "no named";
    }
    auto key = dns::tsig_key::generate("spoof.example.");
    Named named({key});
    ASSERT_TRUE(*named.n);
    // a relay: the update forwarded to named after a forged answer of its own
    auto relay = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
    std::atomic<bool> forged{false};
    std::thread t([&] {
        std::vector<uint8_t> in(4096);
        relay.set_read_deadline(sgcl::clock::now() + 60 * second);
        auto d = relay.receive_from(span<byte>(reinterpret_cast<byte*>(in.data()), in.size()));
        if (!d) {
            return;
        }
        std::vector<uint8_t> fake(in.begin(), in.begin() + 12);
        fake[2] = 0xA8;   // QR, opcode 5
        fake[3] = 0;      // NOERROR
        for (int i = 4; i < 12; ++i) {
            fake[i] = 0;
        }
        (void)relay.send_to(span<const byte>(reinterpret_cast<const byte*>(fake.data()), fake.size()), d->from);
        forged = true;
        auto up = net::udp::connect(sgcl::string(named.n->address())).value();
        (void)up.send(span<const byte>(reinterpret_cast<const byte*>(in.data()), d->size));
        up.set_read_deadline(sgcl::clock::now() + 60 * second);
        std::vector<uint8_t> answer(4096);
        auto a = up.receive(span<byte>(reinterpret_cast<byte*>(answer.data()), answer.size()));
        if (a) {
            (void)relay.send_to(span<const byte>(reinterpret_cast<const byte*>(answer.data()), *a), d->from);
        }
        (void)up.close();
    });
    dns::update u;
    u.zone = "example.test.";
    u.names_not_in_use = {"www.example.test."};   // named fails it: YXDOMAIN, which only named's signed answer says
    u.add = {rr("s.example.test.", dns::type::a, "192.0.2.80")};
    auto o = to(named, key);
    o.server = relay.local_endpoint().to_string();
    auto r = dns::send_update(u, o);
    t.join();
    EXPECT_TRUE(forged.load());
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), sgcl::net::errc::dns_prerequisite_failed);
    (void)relay.close();
}

// A stop that closes the update's socket before its message goes (the closer task, run first on a loaded machine:
// StopAndBoundaries failed so once in a group run) is ECANCELED, never the closed socket's error. The hook holds the
// send until the socket is closed: the order load gave, every time. Before: io::errc::closed
TEST(DnsUpdate, StopBeforeTheSendIsCancelled) {
    nd::update_send_test_hook.store([](const sgcl::net::udp::socket& u) {
        for (int i = 0; i < 60000 && !u.is_closed(); ++i) {   // the stop's close (a minute at most)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    async::stop_source stop;
    stop.request_stop();
    dns::update u;
    u.zone = "example.test.";
    u.add = {rr("a.example.test.", dns::type::a, "192.0.2.1")};
    dns::update_options o;
    o.server = "127.0.0.1:9";   // the discard port: nothing answers
    o.timeout = 30 * second;
    auto r = dns::async_send_update(u, o, stop.token()).wait();
    nd::update_send_test_hook.store(nullptr);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::operation_canceled) << str(r.error().message());
}

namespace {
    async::stop_source* answered_stop = nullptr;   // the stop the hook requests (AnswerBeforeTheStopStands)
}

// A stop that comes after the update's answer was read leaves the answer as the outcome: the server applied the
// update. The hook stops the update once its exchange has ended and waits for the stop's close of the socket.
// Before, the stop turned the success into ECANCELED (review L1)
TEST(DnsUpdate, AnswerBeforeTheStopStands) {
    auto server = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
    std::thread t([&] {
        std::vector<uint8_t> in(4096);
        auto d = server.receive_from(span<byte>(reinterpret_cast<byte*>(in.data()), in.size()));
        if (!d) {
            return;
        }
        // NOERROR to this update: its id, QR, opcode UPDATE (5), nothing else
        const uint8_t answer[12] = {in[0], in[1], uint8_t(0x80 | 5 << 3), 0, 0, 0, 0, 0, 0, 0, 0, 0};
        (void)server.send_to(span<const byte>(reinterpret_cast<const byte*>(answer), sizeof answer), d->from);
    });
    async::stop_source stop;
    answered_stop = &stop;
    nd::update_answered_test_hook.store([](const sgcl::net::udp::socket& u) {
        // from a thread of its own: the stop's closer woken onto the scheduler's shared queue, not behind this
        // worker, which waits here
        std::thread([] { answered_stop->request_stop(); }).join();
        for (int i = 0; i < 60000 && !u.is_closed(); ++i) {   // the stop's close (a minute at most)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    dns::update u;
    u.zone = "example.test.";
    u.add = {rr("a.example.test.", dns::type::a, "192.0.2.1")};
    dns::update_options o;
    o.server = server.local_endpoint().to_string();
    o.timeout = 30 * second;
    auto r = dns::async_send_update(u, o, stop.token()).wait();
    nd::update_answered_test_hook.store(nullptr);
    answered_stop = nullptr;
    t.join();
    (void)server.close();
    EXPECT_TRUE(r) << str(r.error().message());
}

TEST(DnsUpdate, StopAndBoundaries) {
    async::stop_source stop;
    stop.request_stop();
    dns::update u;
    u.zone = "example.test.";
    u.add = {rr("a.example.test.", dns::type::a, "192.0.2.1")};
    dns::update_options o;
    o.server = "127.0.0.1:9";   // the discard port: nothing answers
    o.timeout = 30 * second;
    auto r = dns::async_send_update(u, o, stop.token()).wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::operation_canceled);
    // no zone and no name: EINVAL at once
    auto e = dns::send_update(dns::update{}, o);
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), std::errc::invalid_argument);
    // a zone that does not read, a server over HTTPS
    dns::update bad_zone;
    bad_zone.zone = "a..b";
    EXPECT_EQ(dns::send_update(bad_zone, o).error().code(), std::errc::invalid_argument);
    dns::update_options https;
    https.server = "https://example.test/dns-query";
    EXPECT_EQ(dns::send_update(u, https).error().code(), std::errc::protocol_not_supported);
    // a silent server: the timeout
    dns::update_options silent;
    auto quiet = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
    silent.server = quiet.local_endpoint().to_string();
    silent.timeout = 300 * millisecond;   // the outcome is the timeout
    auto t = dns::send_update(u, silent);
    ASSERT_FALSE(t);
    EXPECT_TRUE(t.error().is_timeout()) << str(t.error().message());
    (void)quiet.close();
}

// An options' key that is an empty tsig_key: std::invalid_argument at the
// call, the async form's before its task is made, nothing sent. On
// 34ecd489d the exchange read the null key's state (key->name) in its task:
// SIGSEGV in Release (the coordinator's decision on package 1014)
TEST(DnsUpdate, AnEmptyKeyIsRefusedAtTheCall) {
    dns::update u;
    u.zone = "example.test.";
    u.add = {rr("a.example.test.", dns::type::a, "192.0.2.1")};
    auto quiet = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
    dns::update_options o;
    o.server = quiet.local_endpoint().to_string();
    o.timeout = 300 * millisecond;
    o.key = dns::tsig_key();
    EXPECT_THROW((void)dns::send_update(u, o), std::invalid_argument);
    EXPECT_THROW((void)dns::async_send_update(u, o), std::invalid_argument);
    try {
        (void)dns::send_update(u, o);
    } catch (const std::invalid_argument& e) {
        EXPECT_STREQ(e.what(), "sgcl::net::dns::send_update: an empty tsig key");
    }
    static_assert(!noexcept(dns::async_send_update(u, o)));
    // nothing reached the server (loopback: whatever was sent is in its buffer by now)
    quiet.set_read_deadline(sgcl::clock::now() + 200 * millisecond);
    std::array<byte, 512> buf;
    EXPECT_FALSE(quiet.receive_from(span<byte>(buf)));
    (void)quiet.close();
}

// tsig_key::close() (DESIGN 1101, RULES 3.17): the end of the key's work,
// for every copy of the handle (a moved-from one is the same handle):
// to_string() throws std::logic_error, an update signed by it answers
// io::errc::closed before any lookup or packet (nothing reaches the
// server), the MAC's functions answer closed; name(), algorithm(),
// operator bool and == answer as before; the secret is zeroed and its
// block given back at once; a second close() and the close() of an empty
// key do nothing. On 347bf2d48 there was no close() (a compile failure)
TEST(DnsTsig, CloseEndsTheKey) {
    auto k = dns::tsig_key::generate("close.example.");
    const dns::tsig_key copy = k;
    dns::tsig_key moved_from = k;
    const dns::tsig_key moved = std::move(moved_from);
    EXPECT_NO_THROW((void)k.to_string());
    const auto& st = *nd::DnsAccess::key_state(k);
    EXPECT_EQ(st.secret.size(), 32u);
    EXPECT_FALSE(st.closed());
    moved_from.close();   // NOLINT(bugprone-use-after-move): the moved-from handle is the same handle
    k.close();            // a second call does nothing
    for (const dns::tsig_key* h : {static_cast<const dns::tsig_key*>(&k), &copy, &moved}) {
        EXPECT_THROW((void)h->to_string(), std::logic_error);
        EXPECT_EQ(str(h->name()), "close.example.");
        EXPECT_EQ(h->algorithm(), dns::tsig_algorithm::hmac_sha256);
        EXPECT_TRUE(bool(*h));
        EXPECT_TRUE(*h == k);
    }
    EXPECT_TRUE(st.closed());
    EXPECT_TRUE(st.secret.empty()) << "the secret given back at close()";
    EXPECT_EQ(st.secret.capacity(), 0u);
    // the MAC's functions: closed, nothing written
    std::array<uint8_t, 512> m{};   // a header of zeros: room for the record
    size_t size = 12;
    nd::TsigVariables v;
    EXPECT_FALSE(nd::tsig_sign(m.data(), size, m.size(), st, 1, v, nullptr, 0, false, nullptr));
    EXPECT_EQ(size, 12u);
    uint8_t mac[nd::TsigMaxMac];
    EXPECT_FALSE(nd::tsig_mac(st, nullptr, 0, true, m.data(), 12, 0, 1, v, false, mac));
    nd::TsigRunningMac running(st, nullptr, 0);
    EXPECT_FALSE(running.finish(m.data(), 12, 0, 1, v, mac));
    // an update signed by it: closed at the call, nothing sent
    dns::update u;
    u.zone = "example.test.";
    u.add = {rr("a.example.test.", dns::type::a, "192.0.2.1")};
    auto quiet = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
    dns::update_options o;
    o.server = quiet.local_endpoint().to_string();
    o.timeout = 300 * millisecond;
    o.key = copy;
    auto r = dns::send_update(u, o);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), sgcl::io::errc::closed);
    EXPECT_NE(str(r.error().message()).find("the TSIG key is closed"), std::string::npos) << str(r.error().message());
    auto ra = dns::async_send_update(u, o).wait();
    ASSERT_FALSE(ra);
    EXPECT_EQ(ra.error().code(), sgcl::io::errc::closed);
    quiet.set_read_deadline(sgcl::clock::now() + 200 * millisecond);
    std::array<byte, 512> buf;
    EXPECT_FALSE(quiet.receive_from(span<byte>(buf)));
    (void)quiet.close();
    // an empty key: close() does nothing
    dns::tsig_key empty;
    empty.close();
    EXPECT_FALSE(bool(empty));
    EXPECT_THROW((void)empty.to_string(), std::logic_error);
    // another key is another state: it is not closed
    auto other = dns::tsig_key::generate("other.example.");
    EXPECT_NO_THROW((void)other.to_string());
}
