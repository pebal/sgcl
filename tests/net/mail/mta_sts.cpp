//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::mta_sts: RFC 8461's record and policy grammars both ways (§3.1,
// §3.2), §4.1's matching of exchangers, a policy's lifetime; the cache's
// own boundaries; lookups through the loopback's DNS and an HTTPS server
// of the policy host (a certificate made for mta-sts.example.test, the
// client's dial to the loopback): 200, a redirect not followed, another
// type, past 64 KB, a certificate of another name; the cache's §5.1
// decisions (the id kept, changed, a DNS or a fetch failing); the
// publishing handler; and smtp::deliver under a policy (enforce: the host
// of no pattern passed over, STARTTLS required, an untrusted certificate
// refused; testing: delivered, the failures recorded for TLS-RPT; off);
// a domain under .local not asked of the link (the audit's net-dns 9).
#include <tests/expected_access.h>
#include <tests/net/mail/common.h>
#include <src/net/smtp/client_state.h>
#include <tests/net/smtp_common.h>
#include <sgcl/net/http.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>

#include <atomic>
#include <chrono>

using namespace mail_test;
using namespace std::chrono_literals;
namespace mta_sts = sgcl::net::mta_sts;
namespace tls_rpt = sgcl::net::tls_rpt;
namespace http = sgcl::net::http;
namespace smtp = sgcl::net::smtp;

namespace {
    const char* enforce_policy = "version: STSv1\r\nmode: enforce\r\nmx: localhost\r\nmx: *.mail.example.test\r\nmax_age: 86400\r\n";

    std::string pem_of(const crypto::x509::certificate& c) {
        std::string b64(encoding::base64::standard.encode(c.raw()).as_string_view());
        std::string out = "-----BEGIN CERTIFICATE-----\n";
        for (size_t at = 0; at < b64.size(); at += 64) {
            out += b64.substr(at, 64) + "\n";
        }
        return out + "-----END CERTIFICATE-----\n";
    }

    // What the policy host answers, set by the test
    struct HostState {
        std::mutex m;
        int status = 200;
        std::string type = "text/plain";
        std::string body = enforce_policy;
        std::string location;
        std::atomic<int> requests = {0};
    };

    // The HTTPS server of mta-sts.<domain> on the loopback: a certificate of
    // that name (self-signed, trusted by the client given), the policy's
    // path answered as the state says
    struct PolicyHost {
        sgcl::tracked_ptr<HostState> state = sgcl::make_tracked<HostState>();
        http::server srv;
        net::listener l;
        async::task<expected<void, io::error>> serving;
        std::string address;
        crypto::p256::private_key key = crypto::p256::private_key::generate();
        crypto::x509::certificate cert;

        static crypto::x509::certificate certificate_of(const char* name, const crypto::p256::private_key& key) {
            crypto::x509::certificate_template t;
            t.common_name = name;
            t.dns_names = {sgcl::string(name)};
            return value_of(crypto::x509::create_certificate(t, key));
        }

        explicit PolicyHost(const char* name = "mta-sts.example.test")
        : cert(certificate_of(name, key)) {
            net::tls::config c;
            c.identities.push_back(*net::tls::identity::from_pem(sgcl::string(pem_of(cert)), key.to_pem().as_span()));
            sgcl::tracked_ptr<HostState> st = state;
            srv.route("/", [st](http::request r, http::response_writer w) {
                std::lock_guard g(st->m);
                ++st->requests;
                if (r.url().path().as_string_view() != "/.well-known/mta-sts.txt") {
                    w.error(404);
                    return;
                }
                if (!st->location.empty()) {
                    w.redirect(sgcl::string(st->location), 301);
                    return;
                }
                w.set_status(st->status);
                w.set_header("Content-Type", sgcl::string(st->type));
                w.write(sgcl::string(st->body));
            });
            l = *net::tls::listen("127.0.0.1:0", c);
            address = "127.0.0.1:" + std::to_string(l.local_endpoint().port());
            serving = async::spawn(srv.async_serve(l));
        }

        ~PolicyHost() {
            srv.close();
            (void)serving.wait();
        }

        // A client whose every dial reaches this host and trusts its certificate
        http::client client() const {
            http::client c;
            c.proxy = http::proxy();
            crypto::x509::certificate_pool pool;
            pool.add(cert);
            c.tls.roots = pool;
            std::string a = address;
            c.dial = [a](const net::url&, async::stop_token) -> async::task<expected<net::connection, io::error>> {
                return net::tcp::async_connect(sgcl::string(a));
            };
            return c;
        }

        void set(int status, std::string type, std::string body, std::string location = {}) {
            std::lock_guard g(state->m);
            state->status = status;
            state->type = std::move(type);
            state->body = std::move(body);
            state->location = std::move(location);
        }
    };

    mta_sts::options options_of(const Server& dns, const PolicyHost& host) {
        mta_sts::options o;
        o.dns = dns.options();
        o.http = host.client();
        o.timeout = 30s;   // a net (RULES, tests under load), not a measure
        return o;
    }

    mta_sts::policy kept(const char* text, const char* domain, const char* id) {
        mta_sts::policy p{sgcl::string(text)};
        p.domain = domain;
        p.id = id;
        p.fetched = time::now();
        return p;
    }
}

TEST(MailMtaSts, RecordParse) {
    auto r = mta_sts::record::parse("v=STSv1; id=20160831085700Z;");
    ASSERT_TRUE(r) << str(r.error().message());
    EXPECT_EQ(str(r->id), "20160831085700Z");
    EXPECT_EQ(str(r->to_string()), "v=STSv1; id=20160831085700Z;");
    EXPECT_EQ(mta_sts::record::parse(r->to_string()).value(), *r);
    // spaces, no final ';', extension fields, the first id
    EXPECT_EQ(str(mta_sts::record::parse("v=STSv1;id=abc").value().id), "abc");
    EXPECT_EQ(str(mta_sts::record::parse("v=STSv1 ;  id=abc ; ext.v-1=x").value().id), "abc");
    EXPECT_EQ(str(mta_sts::record::parse("v=STSv1; id=a1; id=b2").value().id), "a1");
    EXPECT_EQ(str(mta_sts::record::parse(sgcl::string(std::string("v=STSv1; id=") + std::string(32, 'z'))).value().id).size(), 32u);
    for (const char* bad : {"", "v=STSv2; id=1", "v=stsv1; id=1", "id=1; v=STSv1", "v=STSv1", "v=STSv1;", "v=STSv1; id=", "v=STSv1; id=a-b", "v=STSv1; id=a_b",
                            "v=STSv1 id=1", "v=STSv1; id=1; =x", "v=STSv1; id=1; x", "v=STSv1; id=1; bad name=1", "v=STSv1; id=1; x=a=b"}) {
        auto e = mta_sts::record::parse(bad);
        ASSERT_FALSE(e) << bad;
        EXPECT_EQ(e.error().code(), net::errc::malformed_mta_sts) << bad;
    }
    EXPECT_FALSE(mta_sts::record::parse(sgcl::string(std::string("v=STSv1; id=") + std::string(33, 'z'))));
    EXPECT_THROW(mta_sts::record("nope"), sgcl::bad_expected_access<io::error>);
    EXPECT_TRUE(mta_sts::record().id.empty());
}

TEST(MailMtaSts, PolicyParse) {
    auto p = mta_sts::policy::parse(enforce_policy);
    ASSERT_TRUE(p) << str(p.error().message());
    EXPECT_EQ(p->mode, mta_sts::mode::enforce);
    ASSERT_EQ(p->mx.size(), 2u);
    EXPECT_EQ(str(p->mx[1]), "*.mail.example.test");
    EXPECT_EQ(p->max_age, 86400 * second);
    EXPECT_TRUE(p->domain.empty());
    EXPECT_FALSE(p->fetched);
    EXPECT_EQ(str(p->to_string()), enforce_policy);
    EXPECT_EQ(mta_sts::policy::parse(p->to_string()).value(), *p);
    // LF lines, no final line break, spaces after the colon and at the end, unknown fields, the first of a field
    auto lf = mta_sts::policy::parse("version:STSv1\nmode:   testing  \nmx: a.example\nfoo-bar: anything at all\nmax_age: 0\nmode: enforce");
    ASSERT_TRUE(lf) << str(lf.error().message());
    EXPECT_EQ(lf->mode, mta_sts::mode::testing);
    EXPECT_EQ(lf->max_age, duration::zero());
    // mode none needs no mx
    EXPECT_TRUE(mta_sts::policy::parse("version: STSv1\nmode: none\nmax_age: 1\n"));
    EXPECT_TRUE(mta_sts::policy::parse("version: STSv1\nmode: enforce\nmx: m\nmax_age: 31557600\n"));
    for (const char* bad : {"", "\n", "version: STSv2\nmode: none\nmax_age: 1\n", "mode: none\nmax_age: 1\n", "version: STSv1\nmax_age: 1\n",
                            "version: STSv1\nmode: none\n", "version: STSv1\nmode: Enforce\nmx: m\nmax_age: 1\n", "version: STSv1\nmode: enforce\nmax_age: 1\n",
                            "version: STSv1\nmode: none\nmax_age: -1\n", "version: STSv1\nmode: none\nmax_age: 31557601\n", "version: STSv1\nmode: none\nmax_age: 12345678901\n",
                            "version: STSv1\nmode: none\nmax_age: 1x\n", "version: STSv1\nmode: none\nmax_age: 1\njunk line\n",
                            "version: STSv1\nmode: enforce\nmx: *.\nmax_age: 1\n", "version: STSv1\nmode: enforce\nmx: a..b\nmax_age: 1\n",
                            "version: STSv1\nmode: none\nmax_age: 1\n: empty name\n", "Version: STSv1\nmode: none\nmax_age: 1\n"}) {
        auto e = mta_sts::policy::parse(bad);
        ASSERT_FALSE(e) << bad;
        EXPECT_EQ(e.error().code(), net::errc::malformed_mta_sts) << bad;
    }
    EXPECT_THROW(mta_sts::policy("nope"), sgcl::bad_expected_access<io::error>);
    EXPECT_EQ(str(mta_sts::to_string(mta_sts::mode::testing)), "testing");
}

// §4.1: a name, or "*." with exactly one label in its place; no case, a final dot
TEST(MailMtaSts, PolicyMatches) {
    mta_sts::policy p(enforce_policy);
    EXPECT_TRUE(p.matches("localhost"));
    EXPECT_TRUE(p.matches("LOCALHOST."));
    EXPECT_TRUE(p.matches("mx1.mail.example.test"));
    EXPECT_TRUE(p.matches("MX1.Mail.Example.Test."));
    EXPECT_FALSE(p.matches("mail.example.test"));
    EXPECT_FALSE(p.matches("a.b.mail.example.test"));
    EXPECT_FALSE(p.matches(".mail.example.test"));
    EXPECT_FALSE(p.matches("xmail.example.test"));
    EXPECT_FALSE(p.matches(""));
    EXPECT_FALSE(p.matches("."));
    EXPECT_FALSE(p.matches("localhost.example"));
    EXPECT_FALSE(mta_sts::policy().matches("localhost"));
}

TEST(MailMtaSts, PolicyExpires) {
    mta_sts::policy p(enforce_policy);
    EXPECT_FALSE(p.expired());
    p.fetched = time::datetime::from_unix(1000, time::zone::utc());
    EXPECT_FALSE(p.expired(time::datetime::from_unix(1000 + 86400, time::zone::utc())));
    EXPECT_TRUE(p.expired(time::datetime::from_unix(1000 + 86401, time::zone::utc())));
    EXPECT_TRUE(p.expired());
}

TEST(MailMtaSts, CacheBoundaries) {
    mta_sts::cache c(2);
    EXPECT_EQ(c.capacity(), 2u);
    EXPECT_EQ(c.size(), 0u);
    EXPECT_FALSE(c.find("example.test"));
    c.insert(kept(enforce_policy, "Example.Test.", "1"));
    EXPECT_EQ(c.size(), 1u);
    ASSERT_TRUE(c.find("EXAMPLE.test"));
    EXPECT_EQ(str(c.find("example.test.")->domain), "example.test");
    // replaced under the same domain
    c.insert(kept("version: STSv1\nmode: testing\nmx: m\nmax_age: 600\n", "example.test", "2"));
    EXPECT_EQ(c.size(), 1u);
    EXPECT_EQ(c.find("example.test")->mode, mta_sts::mode::testing);
    // past the capacity the soonest to expire goes
    c.insert(kept("version: STSv1\nmode: none\nmax_age: 100000\n", "b.test", "1"));
    c.insert(kept("version: STSv1\nmode: none\nmax_age: 100000\n", "c.test", "1"));
    EXPECT_EQ(c.size(), 2u);
    EXPECT_FALSE(c.find("example.test"));
    // no domain, a domain that is no name: not kept
    c.insert(mta_sts::policy(enforce_policy));
    mta_sts::policy bad(enforce_policy);
    bad.domain = std::string(300, 'a');
    c.insert(bad);
    EXPECT_EQ(c.size(), 2u);
    // expired: not found, not given to save
    auto old = kept(enforce_policy, "old.test", "1");
    old.fetched = time::datetime::from_unix(1000, time::zone::utc());
    c.insert(old);
    EXPECT_FALSE(c.find("old.test"));
    for (auto& p : c.policies()) {
        EXPECT_NE(str(p.domain), "old.test");
    }
    c.erase("b.test");
    EXPECT_FALSE(c.find("b.test"));
    // copies share; clear empties
    mta_sts::cache same = c;
    EXPECT_TRUE(same == c);
    EXPECT_FALSE(same == mta_sts::cache());
    same.clear();
    EXPECT_EQ(c.size(), 0u);
    // zero capacity keeps nothing
    mta_sts::cache none(0);
    none.insert(kept(enforce_policy, "example.test", "1"));
    EXPECT_EQ(none.size(), 0u);
}

// The cache finds, inserts and evicts through an index by domain and an
// order by expiry: O(log n) an operation. On 34ecd489d each was a scan of
// every policy kept under the cache's lock, and an insert at capacity a
// second scan for the soonest to expire (the module review's D6): filling a
// cache of n domains and asking each cost n^2. Here a cache of capacity n
// takes 2n domains (n evictions) and is asked for each: counted work, n
// against 4n
TEST(MailMtaSts, CacheWorkIsLogarithmic) {
    auto gen = [](size_t n) {
        sgcl::vector<mta_sts::policy> v;
        v.reserve(2 * n);
        for (size_t i = 0; i < 2 * n; ++i) {
            const std::string d = "d" + std::to_string(i) + ".example.test";
            v.push_back(kept("version: STSv1\nmode: none\nmax_age: 100000\n", d.c_str(), "1"));
            v.back().max_age = (100000 + int64_t(i % 977)) * second;   // expiries apart, the soonest not the first kept
        }
        return v;
    };
    EXPECT_LINEAR(gen, [](const sgcl::vector<mta_sts::policy>& v) {
        mta_sts::cache c(v.size() / 2);
        for (const auto& p : v) {
            c.insert(p);
        }
        size_t found = 0;
        for (const auto& p : v) {
            found += c.find(p.domain) ? 1 : 0;
        }
        return found + c.size();
    }, linearity::Options{.n = 2000});
}

// The memory a kept policy costs (RULES 7 "Memory per unit"): n against 4n
// policies inserted into a cache of capacity 4n (the size of the run),
// none evicted, none expired, the managed bytes counted (Debug builds).
// Each costs one node of the map by domain, one of the set by expiry and
// the domain's string, which insert makes anew from the domain normalized;
// the policy's other members are the input's, shared by the copy the cache
// keeps (a string's copy is its word, an empty mx no block). The bound
// derived: a tree node's links, 3 tracked words and the colour, 32 B; the
// map's element the domain's word (8 B) and the entry (the policy 80 B, the
// expiry and the order 16 B), 104 B, its node 136 B; the set's element the
// expiry and the domain's word, 16 B, its node 48 B; the domain's string
// its length and hash (8 B), the 18 characters of the domains the larger
// run adds ("d1000.example.test" to "d3999.example.test") and the
// terminator, 27 B in a block of 28; 212 B a policy, in three blocks. A
// run measured 212.0 B a policy at n = 1000, peak and allocated (Debug,
// 3003 against 12003 blocks); the bound is about a tenth more: 232 B
TEST(MailMtaSts, CacheMemoryPerPolicy) {
    auto gen = [](size_t n) {
        sgcl::vector<mta_sts::policy> v;
        v.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            const std::string d = "d" + std::to_string(i) + ".example.test";
            v.push_back(kept("version: STSv1\nmode: none\nmax_age: 100000\n", d.c_str(), "1"));
            v.back().max_age = (100000 + int64_t(i % 977)) * second;   // expiries apart
        }
        return v;
    };
    EXPECT_MEMORY_LINEAR(gen, [](const sgcl::vector<mta_sts::policy>& v) {
        mta_sts::cache c(v.size());
        for (const auto& p : v) {
            c.insert(p);
        }
        EXPECT_EQ(c.size(), v.size());
        return c;
    }, memory_linearity::Options{.peak_per_unit = 232, .allocated_per_unit = 232, .which = memory_linearity::memory::managed});
}

// size() counts the live policies: an expired one is dropped, never
// counted (on 34ecd489d it counted expired policies until a find of their
// domain); the eviction takes the soonest to expire and nothing holds the
// evicted policy; policies() keeps the order they were kept in
TEST(MailMtaSts, CacheSizeCountsLivePolicies) {
    mta_sts::cache c(3);
    auto soon = kept(enforce_policy, "soon.test", "1");
    soon.fetched = time::datetime::from_unix(time::now().unix_seconds() - 86400 + 2, time::zone::utc());   // max_age 86400: 2 s left
    c.insert(soon);
    c.insert(kept(enforce_policy, "a.test", "1"));
    auto old = kept(enforce_policy, "old.test", "1");
    old.fetched = time::datetime::from_unix(1000, time::zone::utc());
    c.insert(old);
    EXPECT_EQ(c.size(), 2u);   // old.test expired: not counted, not kept
    EXPECT_FALSE(c.find("old.test"));
    c.insert(kept(enforce_policy, "b.test", "1"));
    c.insert(kept(enforce_policy, "c.test", "1"));   // past the capacity: soon.test, the soonest, goes
    EXPECT_EQ(c.size(), 3u);
    EXPECT_FALSE(c.find("soon.test"));
    std::vector<std::string> order;
    for (auto& p : c.policies()) {
        order.push_back(str(p.domain));
    }
    EXPECT_EQ(order, (std::vector<std::string>{"a.test", "b.test", "c.test"}));
    // a policy whose max_age passes the clock's range never expires (no overflow)
    auto far = kept(enforce_policy, "far.test", "1");
    far.max_age = duration::max();
    c.insert(far);
    EXPECT_TRUE(c.find("far.test"));
    // one never fetched is kept until replaced, and evicted last
    mta_sts::policy never(enforce_policy);
    never.domain = "never.test";
    c.insert(never);
    EXPECT_TRUE(c.find("never.test"));
    EXPECT_EQ(c.size(), 3u);
}

TEST(MailMtaSts, LookupOverHttps) {
    PolicyHost host;
    Behaviour b;
    b.zone = {txt_rr("_mta-sts.example.test.", "v=STSv1; id=20260901;"), txt_rr("_mta-sts.example.test.", "v=spf1 -all")};
    Server dns(b);
    ASSERT_TRUE(dns.ok());
    auto o = options_of(dns, host);
    auto p = mta_sts::lookup("Example.Test", o);
    ASSERT_TRUE(p) << str(p.error().message());
    EXPECT_EQ(p->mode, mta_sts::mode::enforce);
    EXPECT_EQ(str(p->domain), "example.test");
    EXPECT_EQ(str(p->id), "20260901");
    ASSERT_TRUE(p->fetched);
    EXPECT_FALSE(p->expired());
    // the type with a charset
    host.set(200, "text/plain; charset=utf-8", enforce_policy);
    EXPECT_TRUE(mta_sts::async_lookup("example.test", o).wait());
    // another status, a redirect (never followed), another type, past 64 KB, garbage
    host.set(404, "text/plain", "gone");
    EXPECT_EQ(mta_sts::lookup("example.test", o).error().code(), net::errc::http_status);
    host.set(200, "text/plain", enforce_policy, "https://mta-sts.example.test/elsewhere");
    EXPECT_EQ(mta_sts::lookup("example.test", o).error().code(), net::errc::http_status);
    host.set(200, "text/html", enforce_policy);
    EXPECT_EQ(mta_sts::lookup("example.test", o).error().code(), net::errc::malformed_mta_sts);
    host.set(200, "text/plain", std::string(enforce_policy) + std::string(70000, '#'));
    EXPECT_EQ(mta_sts::lookup("example.test", o).error().code(), net::errc::body_too_large);
    host.set(200, "text/plain", "not a policy");
    EXPECT_EQ(mta_sts::lookup("example.test", o).error().code(), net::errc::malformed_mta_sts);
    // no record, two STSv1 records, a record that does not parse, no name
    EXPECT_EQ(mta_sts::lookup("other.test", o).error().code(), net::errc::no_data);
    b.zone.push_back(txt_rr("_mta-sts.two.test.", "v=STSv1; id=1"));
    b.zone.push_back(txt_rr("_mta-sts.two.test.", "v=STSv1; id=2"));
    EXPECT_EQ(mta_sts::lookup("two.test", o).error().code(), net::errc::no_data);
    b.zone.push_back(txt_rr("_mta-sts.bad.test.", "v=STSv1; id=a-b"));
    EXPECT_EQ(mta_sts::lookup("bad.test", o).error().code(), net::errc::malformed_mta_sts);
    EXPECT_EQ(mta_sts::lookup("", o).error().code(), net::errc::invalid_address);
}

TEST(MailMtaSts, LookupRefusesACertificateOfAnotherName) {
    PolicyHost host("mta-sts.other.test");
    Behaviour b;
    b.zone = {txt_rr("_mta-sts.example.test.", "v=STSv1; id=1;")};
    Server dns(b);
    ASSERT_TRUE(dns.ok());
    auto p = mta_sts::lookup("example.test", options_of(dns, host));
    ASSERT_FALSE(p);
    EXPECT_TRUE(net::tls::certificate_reason(p.error())) << str(p.error().message());
}

// §5.1: the policy kept while its record names its id; fetched again when the
// id changes; kept when the record or the fetch fails; none without either
TEST(MailMtaSts, CacheGetDecides) {
    PolicyHost host;
    Behaviour b;
    b.zone = {txt_rr("_mta-sts.example.test.", "v=STSv1; id=1;")};
    Server dns(b);
    ASSERT_TRUE(dns.ok());
    auto o = options_of(dns, host);
    mta_sts::cache c;
    auto first = c.get("example.test", o);
    ASSERT_TRUE(first && *first) << (first ? "none" : str(first.error().message()));
    EXPECT_EQ(str((*first)->id), "1");
    EXPECT_EQ(host.state->requests.load(), 1);
    // the same id: from the cache, no fetch
    auto again = c.async_get("example.test", o).wait();
    ASSERT_TRUE(again && *again);
    EXPECT_EQ(host.state->requests.load(), 1);
    // a new id: fetched again, the new policy kept
    b.zone = {txt_rr("_mta-sts.example.test.", "v=STSv1; id=2;")};
    host.set(200, "text/plain", "version: STSv1\nmode: testing\nmx: localhost\nmax_age: 600\n");
    auto changed = c.get("example.test", o);
    ASSERT_TRUE(changed && *changed);
    EXPECT_EQ((*changed)->mode, mta_sts::mode::testing);
    EXPECT_EQ(host.state->requests.load(), 2);
    // a new id whose fetch fails: the kept policy applies
    b.zone = {txt_rr("_mta-sts.example.test.", "v=STSv1; id=3;")};
    host.set(500, "text/plain", "");
    auto failing = c.get("example.test", o);
    ASSERT_TRUE(failing && *failing);
    EXPECT_EQ(str((*failing)->id), "2");
    // the record gone (an attacker's DNS): the kept policy applies
    b.zone.clear();
    auto stripped = c.get("example.test", o);
    ASSERT_TRUE(stripped && *stripped);
    EXPECT_EQ((*stripped)->mode, mta_sts::mode::testing);
    // nothing kept, no record: no policy
    auto none = c.get("nothing.test", o);
    ASSERT_TRUE(none);
    EXPECT_FALSE(*none);
    EXPECT_EQ(c.get("", o).error().code(), net::errc::invalid_address);
}

TEST(MailMtaSts, ServePublishesThePolicy) {
    mta_sts::policy p(enforce_policy);
    http::server srv;
    srv.route("/", mta_sts::serve(p));
    http::response_recorder ok;
    ok.serve(srv, http::test_request("GET", "/.well-known/mta-sts.txt"));
    EXPECT_EQ(ok.status(), 200);
    EXPECT_EQ(str(ok.header("Content-Type")), "text/plain");
    EXPECT_EQ(str(ok.body()), enforce_policy);
    EXPECT_EQ(mta_sts::policy::parse(ok.body()).value(), p);
    http::response_recorder head;
    head.serve(srv, http::test_request("HEAD", "/.well-known/mta-sts.txt"));
    EXPECT_EQ(head.status(), 200);
    http::response_recorder other;
    other.serve(srv, http::test_request("GET", "/"));
    EXPECT_EQ(other.status(), 404);
    http::response_recorder post;
    post.serve(srv, http::test_request("POST", "/.well-known/mta-sts.txt", "x"));
    EXPECT_EQ(post.status(), 405);
}

namespace {
    // A delivery to example.test, whose exchanger is localhost, under a policy
    // kept in the cache (its record names the same id: no fetch)
    struct Delivery {
        smtp_test::Running r;
        Behaviour b;
        optional<Server> dns;
        mta_sts::cache cache;
        tls_rpt::recorder report;
        smtp::options o;

        Delivery(bool starttls, const char* policy, const char* mode_note = "", sgcl::tracked_ptr<std::atomic<int>> auth_asked = {}) {
            (void)mode_note;
            if (starttls) {
                r.srv.starttls = smtp_test::serving();
            }
            if (auth_asked) {
                // a server offering AUTH, counting the logins it was asked
                r.srv.auth = [auth_asked](const sgcl::string&, sgcl::string_view) {
                    auth_asked->fetch_add(1);
                    return true;
                };
            }
            r.start(true, false, true);   // the exchanger localhost.: both loopbacks (DESIGN 1482)
            b.zone = {rr_mx("example.test.", 10, "localhost."), txt_rr("_mta-sts.example.test.", "v=STSv1; id=7;")};
            dns.emplace(b);
            if (policy) {
                cache.insert(kept(policy, "example.test", "7"));
            }
            o.dns = dns->options();
            o.port = r.port;
            o.tls.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(smtp_test::slurp(smtp_test::testdata() + "ca.pem")));
            o.mta_sts_cache = cache;
            o.tls_report = report;
            o.connect_timeout = 30s;   // a net (RULES, tests under load), not a measure
        }

        expected<smtp::receipt, io::error> send() {
            encoding::email m("a@sender.test", {"x@example.test"}, "MTA-STS", "hi");
            return smtp::deliver(m, o);
        }

        tls_rpt::report::policy reported() {
            auto all = report.take("sender.test", "tlsrpt@sender.test");
            EXPECT_EQ(all.size(), 1u);
            return all.empty() || all[0].policies.empty() ? tls_rpt::report::policy() : all[0].policies[0];
        }
    };
}

TEST(MailMtaSts, DeliverEnforceOverVerifiedTls) {
    Delivery d(true, enforce_policy);
    auto got = d.send();
    ASSERT_TRUE(got) << str(got.error().message());
    EXPECT_EQ(d.r.taken->size(), 1u);
    EXPECT_TRUE(d.r.taken->envelope(0).tls);
    auto p = d.reported();
    EXPECT_EQ(p.type, tls_rpt::policy_type::sts);
    EXPECT_EQ(str(p.domain), "example.test");
    EXPECT_EQ(p.successful, 1u);
    EXPECT_EQ(p.failed, 0u);
    ASSERT_EQ(p.mx_hosts.size(), 2u);
    EXPECT_EQ(str(p.strings[1]), "mode: enforce");
}

// The final review of P6b, defect 2: deliver carries no credentials of the
// options to an exchanger under an MTA-STS policy of enforce either (its TLS
// verified; c6d921bc cleared them on every path, only the unchecked one was
// tested): delivered over verified TLS, no AUTH asked, no user
TEST(MailMtaSts, DeliverEnforceSendsNoCredentials) {
    sgcl::tracked_ptr<std::atomic<int>> asked = sgcl::make_tracked<std::atomic<int>>(0);
    Delivery d(true, enforce_policy, "", asked);
    d.o.username = "alice";
    d.o.password = "secret";
    auto got = d.send();
    ASSERT_TRUE(got) << str(got.error().message());
    ASSERT_EQ(d.r.taken->size(), 1u);
    EXPECT_TRUE(d.r.taken->envelope(0).tls);
    EXPECT_EQ(str(d.r.taken->envelope(0).user), "");
    EXPECT_EQ(asked->load(), 0);
    EXPECT_EQ(d.reported().successful, 1u);
}

TEST(MailMtaSts, DeliverEnforceRefusesClearText) {
    Delivery d(false, enforce_policy);
    auto got = d.send();
    ASSERT_FALSE(got);
    EXPECT_EQ(got.error().code(), net::errc::smtp_tls_required) << str(got.error().message());
    EXPECT_EQ(d.r.taken->size(), 0u);
    auto p = d.reported();
    EXPECT_EQ(p.failed, 1u);
    ASSERT_EQ(p.failures.size(), 1u);
    EXPECT_EQ(str(p.failures[0].result), "starttls-not-supported");
    EXPECT_EQ(str(p.failures[0].receiving_mx_hostname), "localhost");
    ASSERT_TRUE(p.failures[0].receiving_ip);
    EXPECT_TRUE(p.failures[0].receiving_ip->is_loopback());
}

TEST(MailMtaSts, DeliverEnforcePassesOverAHostOfNoPattern) {
    Delivery d(true, "version: STSv1\nmode: enforce\nmx: *.mail.example.test\nmax_age: 86400\n");
    auto got = d.send();
    ASSERT_FALSE(got);
    EXPECT_EQ(got.error().code(), net::errc::smtp_tls_required);
    EXPECT_EQ(d.r.taken->size(), 0u);
    auto p = d.reported();
    ASSERT_EQ(p.failures.size(), 1u);
    EXPECT_EQ(str(p.failures[0].result), "validation-failure");
    EXPECT_EQ(str(p.failures[0].failure_reason_code), "mx host not in the MTA-STS policy");
}

TEST(MailMtaSts, DeliverEnforceRefusesAnUntrustedCertificate) {
    Delivery d(true, enforce_policy);
    d.o.tls.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(smtp_test::slurp(smtp_test::testdata() + "other_ca.pem")));
    auto got = d.send();
    ASSERT_FALSE(got);
    EXPECT_EQ(got.error().code(), net::errc::smtp_tls_required);
    auto p = d.reported();
    ASSERT_EQ(p.failures.size(), 1u);
    EXPECT_EQ(str(p.failures[0].result), "certificate-not-trusted");
}

TEST(MailMtaSts, DeliverTestingDeliversAndReports) {
    Delivery d(false, "version: STSv1\nmode: testing\nmx: *.mail.example.test\nmax_age: 86400\n");
    auto got = d.send();
    ASSERT_TRUE(got) << str(got.error().message());
    EXPECT_EQ(d.r.taken->size(), 1u);
    auto p = d.reported();
    EXPECT_EQ(p.failed, 2u);   // the host of no pattern, then its clear text
    ASSERT_EQ(p.failures.size(), 2u);
    EXPECT_EQ(str(p.failures[0].result), "validation-failure");
    EXPECT_EQ(str(p.failures[1].result), "starttls-not-supported");
}

TEST(MailMtaSts, DeliverWithoutAPolicyOrTurnedOff) {
    {
        Delivery d(false, nullptr);
        d.b.zone = {rr_mx("example.test.", 10, "localhost.")};
        auto got = d.send();
        ASSERT_TRUE(got) << str(got.error().message());
        auto p = d.reported();
        EXPECT_EQ(p.type, tls_rpt::policy_type::no_policy_found);
        EXPECT_EQ(p.failed, 1u);
    }
    {
        Delivery d(false, enforce_policy);
        d.o.mta_sts = false;
        auto got = d.send();
        ASSERT_TRUE(got) << str(got.error().message());
        EXPECT_EQ(d.r.taken->size(), 1u);
    }
    {
        // a policy of mode none is none
        Delivery d(false, "version: STSv1\nmode: none\nmax_age: 86400\n");
        auto got = d.send();
        ASSERT_TRUE(got) << str(got.error().message());
    }
}

// A domain under .local: its record is not asked of the link by multicast
// DNS (the domain is the recipient's, and anyone on the link could
// answer), nor of a unicast server: no record, at once, and no policy
// fetched (the audit's net-dns 9)
TEST(MailMtaSts, ADomainUnderLocalIsNotAskedOfTheLink) {
    Behaviour b;
    b.zone = {txt_rr("_mta-sts.printer.local.", "v=STSv1; id=1;")};
    Server dns(b);
    ASSERT_TRUE(dns.ok());
    mta_sts::options o;
    // a multicast lookup would wait the options' 60 s (the lookup's time
    // longer still): the net of 30 s below stands between that wait and an
    // answer at once on any machine (RULES, tests under load)
    o.dns = dns.options(60000ms);
    o.timeout = 120s;
    auto t0 = std::chrono::steady_clock::now();
    auto p = mta_sts::lookup("printer.local", o);
    ASSERT_FALSE(p);
    EXPECT_EQ(p.error().code(), net::errc::no_data);
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 30s);   // a net, not a measure
    EXPECT_TRUE(dns.b.queries().empty());
}

// The audit's finding net-mail-cloud 10 (DESIGN 540, the owner's decision 7a):
// without a policy to enforce, TLS between MTAs is opportunistic and
// unauthenticated (RFC 7435): an exchanger whose certificate does not verify
// takes the message over TLS, and TLS-RPT is told why the chain failed (the
// delivery failed); under enforce the chain stays a condition
TEST(MailMtaSts, DeliverOpportunisticTlsWhateverTheCertificate) {
    auto other_ca = [] {
        return crypto::x509::certificate_pool::from_pem(sgcl::string(smtp_test::slurp(smtp_test::testdata() + "other_ca.pem")));
    };
    {
        // no policy at all
        Delivery d(true, nullptr);
        d.b.zone = {rr_mx("example.test.", 10, "localhost.")};
        d.o.tls.roots = other_ca();
        auto got = d.send();
        ASSERT_TRUE(got) << str(got.error().message());
        ASSERT_EQ(d.r.taken->size(), 1u);
        EXPECT_TRUE(d.r.taken->envelope(0).tls);
        auto p = d.reported();
        EXPECT_EQ(p.type, tls_rpt::policy_type::no_policy_found);
        EXPECT_EQ(p.failed, 1u);
        ASSERT_EQ(p.failures.size(), 1u);
        EXPECT_EQ(str(p.failures[0].result), "certificate-not-trusted");
        EXPECT_EQ(str(p.failures[0].receiving_mx_hostname), "localhost");
    }
    {
        // a policy of testing: delivered the same, the failure reported
        Delivery d(true, "version: STSv1\nmode: testing\nmx: localhost\nmax_age: 86400\n");
        d.o.tls.roots = other_ca();
        auto got = d.send();
        ASSERT_TRUE(got) << str(got.error().message());
        ASSERT_EQ(d.r.taken->size(), 1u);
        EXPECT_TRUE(d.r.taken->envelope(0).tls);
        auto p = d.reported();
        EXPECT_EQ(p.type, tls_rpt::policy_type::sts);
        ASSERT_EQ(p.failures.size(), 1u);
        EXPECT_EQ(str(p.failures[0].result), "certificate-not-trusted");
    }
    {
        // a chain that verifies: a success, no failure
        Delivery d(true, nullptr);
        d.b.zone = {rr_mx("example.test.", 10, "localhost.")};
        auto got = d.send();
        ASSERT_TRUE(got) << str(got.error().message());
        EXPECT_TRUE(d.r.taken->envelope(0).tls);
        auto p = d.reported();
        EXPECT_EQ(p.successful, 1u);
        EXPECT_EQ(p.failed, 0u);
    }
    // the reasons a chain fails for, as TLS-RPT names them (RFC 8460 §4.3.2.1)
    EXPECT_EQ(smtp::detail::tls_failure_of(crypto::x509::reason::expired), tls_rpt::result_type::certificate_expired);
    EXPECT_EQ(smtp::detail::tls_failure_of(crypto::x509::reason::not_yet_valid), tls_rpt::result_type::certificate_expired);
    EXPECT_EQ(smtp::detail::tls_failure_of(crypto::x509::reason::hostname_mismatch), tls_rpt::result_type::certificate_host_mismatch);
    EXPECT_EQ(smtp::detail::tls_failure_of(crypto::x509::reason::unknown_authority), tls_rpt::result_type::certificate_not_trusted);
    EXPECT_EQ(smtp::detail::tls_failure_of(crypto::x509::reason::invalid_signature), tls_rpt::result_type::validation_failure);
    {
        // the program's own insecure_skip_verify: taken, nothing checked after
        Delivery d(true, nullptr);
        d.b.zone = {rr_mx("example.test.", 10, "localhost.")};
        d.o.tls.roots = other_ca();
        d.o.tls.insecure_skip_verify = true;
        auto got = d.send();
        ASSERT_TRUE(got) << str(got.error().message());
        EXPECT_EQ(d.reported().failed, 0u);
    }
}
