//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::spf: RFC 7208 §7.4's macro examples, every mechanism and modifier
// against a zone on the loopback, the qualifiers, the limits of §4.6.4,
// the records that are no record or more than one, DNS failures, the null
// sender, IPv6; a target that is no domain after expansion, names under
// .local never asked of the link, the check's time bounding each query
// (the audit's net-dns 10, 9, 11); a long expansion cut to 253 characters
// in linear time.
#include <tests/net/mail/common.h>
#include <src/net/spf_state.h>
#include <tests/common/linearity.h>

using namespace mail_test;
using namespace std::chrono_literals;
namespace spf = sgcl::net::spf;

namespace {
    spf::result check(Behaviour& b, const char* ip, const char* sender, const char* helo = "mail.example.test") {
        Server srv(b);
        EXPECT_TRUE(srv.ok());
        spf::options o;
        o.dns = srv.options();
        o.receiver = "mx.receiver.test";
        return spf::check(net::ip_address(ip), sender, helo, o);
    }

    std::string expand(const char* ip, const char* sender, const char* domain, const char* macro, bool exp = false) {
        namespace d = sgcl::net::spf::detail;
        tracked_ptr st = make_tracked<d::SpfState>();
        st->ip = net::ip_address(ip);
        std::string s = sender;
        st->sender = s;
        st->local = s.substr(0, s.find('@'));
        st->sender_domain = s.substr(s.find('@') + 1);
        st->helo = "helo.example.test";
        st->receiver = "mx.receiver.test";
        st->now = 1700000000;
        std::string out;
        bool ok = d::spf_expand(st, domain, macro, exp, &out).wait();
        return ok ? out : std::string("<error>");
    }
}

// RFC 7208 §7.4: the examples of macro expansion
TEST(MailSpf, Rfc7208MacroExamples) {
    const char* s = "strong-bad@email.example.com";
    const char* d = "email.example.com";
    const char* ip = "192.0.2.3";
    EXPECT_EQ(expand(ip, s, d, "%{s}"), "strong-bad@email.example.com");
    EXPECT_EQ(expand(ip, s, d, "%{o}"), "email.example.com");
    EXPECT_EQ(expand(ip, s, d, "%{d}"), "email.example.com");
    EXPECT_EQ(expand(ip, s, d, "%{d4}"), "email.example.com");
    EXPECT_EQ(expand(ip, s, d, "%{d3}"), "email.example.com");
    EXPECT_EQ(expand(ip, s, d, "%{d2}"), "example.com");
    EXPECT_EQ(expand(ip, s, d, "%{d1}"), "com");
    EXPECT_EQ(expand(ip, s, d, "%{dr}"), "com.example.email");
    EXPECT_EQ(expand(ip, s, d, "%{d2r}"), "example.email");
    EXPECT_EQ(expand(ip, s, d, "%{l}"), "strong-bad");
    EXPECT_EQ(expand(ip, s, d, "%{l-}"), "strong.bad");
    EXPECT_EQ(expand(ip, s, d, "%{lr}"), "strong-bad");
    EXPECT_EQ(expand(ip, s, d, "%{lr-}"), "bad.strong");
    EXPECT_EQ(expand(ip, s, d, "%{l1r-}"), "strong");
    EXPECT_EQ(expand(ip, s, d, "%{ir}.%{v}._spf.%{d2}"), "3.2.0.192.in-addr._spf.example.com");
    EXPECT_EQ(expand(ip, s, d, "%{lr-}.lp._spf.%{d2}"), "bad.strong.lp._spf.example.com");
    EXPECT_EQ(expand(ip, s, d, "%{lr-}.lp.%{ir}.%{v}._spf.%{d2}"), "bad.strong.lp.3.2.0.192.in-addr._spf.example.com");
    EXPECT_EQ(expand(ip, s, d, "%{ir}.%{v}.%{l1r-}.lp._spf.%{d2}"), "3.2.0.192.in-addr.strong.lp._spf.example.com");
    EXPECT_EQ(expand(ip, s, d, "%{d2}.trusted-domains.example.net"), "example.com.trusted-domains.example.net");
    EXPECT_EQ(expand("2001:db8::cb01", s, d, "%{ir}.%{v}._spf.%{d2}"),
              "1.0.b.c.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.8.b.d.0.1.0.0.2.ip6._spf.example.com");
    // escapes, upper case URL-escaped, the letters of exp
    EXPECT_EQ(expand(ip, s, d, "%%%_%-"), "% %20");
    EXPECT_EQ(expand(ip, "a+b@example.com", d, "%{L}"), "a%2Bb");
    EXPECT_EQ(expand(ip, s, d, "%{h} %{c} %{r} %{t}", true), "helo.example.test 192.0.2.3 mx.receiver.test 1700000000");
    EXPECT_EQ(expand(ip, s, d, "%{d0}"), "<error>");
}

TEST(MailSpf, MacroSyntax) {
    namespace d = sgcl::net::spf::detail;
    EXPECT_TRUE(d::spf_macro_valid("%{ir}.%{v}._spf.%{d2}", false));
    EXPECT_FALSE(d::spf_macro_valid("%{c}", false));
    EXPECT_TRUE(d::spf_macro_valid("%{c}", true));
    EXPECT_FALSE(d::spf_macro_valid("%{x}", false));
    EXPECT_FALSE(d::spf_macro_valid("%{d", false));
    EXPECT_FALSE(d::spf_macro_valid("%x", false));
    EXPECT_FALSE(d::spf_macro_valid("%", false));
    EXPECT_TRUE(d::spf_domain_spec_valid("example.com"));
    EXPECT_TRUE(d::spf_domain_spec_valid("%{d}"));
    EXPECT_FALSE(d::spf_domain_spec_valid("example"));
    EXPECT_FALSE(d::spf_domain_spec_valid("example.123"));
    EXPECT_FALSE(d::spf_domain_spec_valid("example.-com"));
}

TEST(MailSpf, Mechanisms) {
    Behaviour b;
    b.zone.push_back(txt_rr("ip.test.", "v=spf1 ip4:192.0.2.0/24 ip6:2001:db8::/32 -all"));
    b.zone.push_back(txt_rr("a.test.", "v=spf1 a -all"));
    b.zone.push_back(rr_a("a.test.", 192, 0, 2, 10));
    b.zone.push_back(txt_rr("acidr.test.", "v=spf1 a:a.test/24 -all"));
    b.zone.push_back(txt_rr("mx.test.", "v=spf1 mx -all"));
    b.zone.push_back(rr_mx("mx.test.", 10, "mail.mx.test."));
    b.zone.push_back(rr_a("mail.mx.test.", 192, 0, 2, 20));
    b.zone.push_back(txt_rr("ptr.test.", "v=spf1 ptr -all"));
    b.zone.push_back(rr_named("3.2.0.192.in-addr.arpa.", dns_test::type::ptr, "host.ptr.test."));
    b.zone.push_back(rr_a("host.ptr.test.", 192, 0, 2, 3));
    b.zone.push_back(txt_rr("exists.test.", "v=spf1 exists:%{i}.ex.exists.test -all"));
    b.zone.push_back(rr_a("192.0.2.3.ex.exists.test.", 127, 0, 0, 2));
    b.zone.push_back(txt_rr("inc.test.", "v=spf1 include:inner.inc.test -all"));
    b.zone.push_back(txt_rr("inner.inc.test.", "v=spf1 ip4:192.0.2.3 -all"));
    auto pass = [&](const char* domain, const char* ip = "192.0.2.3") {
        auto r = check(b, ip, (std::string("user@") + domain).c_str());
        EXPECT_EQ(r.status, spf::status::pass) << domain << " " << str(r.reason) << " " << str(r.mechanism);
        return r;
    };
    EXPECT_EQ(str(pass("ip.test").mechanism), "ip4:192.0.2.0/24");
    EXPECT_EQ(str(pass("ip.test", "2001:db8::1").mechanism), "ip6:2001:db8::/32");
    EXPECT_EQ(check(b, "198.51.100.1", "user@ip.test").status, spf::status::fail);
    EXPECT_EQ(str(check(b, "198.51.100.1", "user@ip.test").mechanism), "-all");
    pass("a.test", "192.0.2.10");
    EXPECT_EQ(check(b, "192.0.2.11", "user@a.test").status, spf::status::fail);
    pass("acidr.test", "192.0.2.200");
    pass("mx.test", "192.0.2.20");
    EXPECT_EQ(check(b, "192.0.2.21", "user@mx.test").status, spf::status::fail);
    pass("ptr.test");
    pass("exists.test");
    EXPECT_EQ(check(b, "192.0.2.4", "user@exists.test").status, spf::status::fail);
    auto inc = pass("inc.test");
    EXPECT_EQ(str(inc.mechanism), "include:inner.inc.test");
    EXPECT_EQ(inc.lookups, 1u);
    // an IPv4-mapped client is the IPv4 address
    pass("ip.test", "::ffff:192.0.2.3");
}

TEST(MailSpf, QualifiersAndDefault) {
    Behaviour b;
    b.zone.push_back(txt_rr("soft.test.", "v=spf1 ~all"));
    b.zone.push_back(txt_rr("neutral.test.", "v=spf1 ?all"));
    b.zone.push_back(txt_rr("plus.test.", "v=spf1 +ip4:192.0.2.3"));
    b.zone.push_back(txt_rr("nothing.test.", "v=spf1 ip4:10.0.0.1"));
    b.zone.push_back(txt_rr("upper.test.", "V=SPF1 IP4:192.0.2.3 -ALL"));
    EXPECT_EQ(check(b, "192.0.2.3", "a@soft.test").status, spf::status::softfail);
    EXPECT_EQ(check(b, "192.0.2.3", "a@neutral.test").status, spf::status::neutral);
    EXPECT_EQ(check(b, "192.0.2.3", "a@plus.test").status, spf::status::pass);
    auto def = check(b, "192.0.2.3", "a@nothing.test");
    EXPECT_EQ(def.status, spf::status::neutral);
    EXPECT_EQ(str(def.mechanism), "default");
    EXPECT_EQ(check(b, "192.0.2.3", "a@upper.test").status, spf::status::pass);
}

TEST(MailSpf, RedirectAndExplanation) {
    Behaviour b;
    b.zone.push_back(txt_rr("red.test.", "v=spf1 redirect=target.test"));
    b.zone.push_back(txt_rr("target.test.", "v=spf1 ip4:192.0.2.3 -all exp=why.%{d}"));
    b.zone.push_back(txt_rr("why.target.test.", "%{i} is not one of %{d}'s designated mail servers."));
    b.zone.push_back(txt_rr("all.test.", "v=spf1 ?all redirect=target.test"));
    b.zone.push_back(txt_rr("void.test.", "v=spf1 redirect=nowhere.test"));
    b.zone.push_back(txt_rr("exp.test.", "v=spf1 -all exp=why.target.test"));
    EXPECT_EQ(check(b, "192.0.2.3", "a@red.test").status, spf::status::pass);
    auto f = check(b, "192.0.2.9", "a@red.test");
    EXPECT_EQ(f.status, spf::status::fail);
    EXPECT_EQ(str(f.explanation), "192.0.2.9 is not one of target.test's designated mail servers.");
    EXPECT_EQ(str(f.domain), "red.test");
    // an "all" anywhere: the redirect is ignored
    EXPECT_EQ(check(b, "192.0.2.3", "a@all.test").status, spf::status::neutral);
    EXPECT_EQ(check(b, "192.0.2.3", "a@void.test").status, spf::status::permerror);
    auto e = check(b, "192.0.2.3", "a@exp.test");
    EXPECT_EQ(str(e.explanation), "192.0.2.3 is not one of exp.test's designated mail servers.");
}

TEST(MailSpf, NoRecordAndBadRecords) {
    Behaviour b;
    b.zone.push_back(txt_rr("two.test.", "v=spf1 -all"));
    b.zone.push_back(txt_rr("two.test.", "v=spf1 +all"));
    b.zone.push_back(txt_rr("other.test.", "google-site-verification=abc"));
    b.zone.push_back(txt_rr("spf10.test.", "v=spf10 +all"));
    b.zone.push_back(txt_rr("syntax.test.", "v=spf1 ip4:192.0.2.0/33 -all"));
    b.zone.push_back(txt_rr("unknown.test.", "v=spf1 foo -all"));
    b.zone.push_back(txt_rr("toplabel.test.", "v=spf1 a:example -all"));
    b.zone.push_back(txt_rr("modifier.test.", "v=spf1 ip4:192.0.2.3 x-custom=%{d} -all"));
    b.zone.push_back(txt_rr("dup.test.", "v=spf1 redirect=a.test redirect=b.test"));
    b.rcode["servfail.test."] = 2;
    EXPECT_EQ(check(b, "192.0.2.3", "a@two.test").status, spf::status::permerror);
    EXPECT_EQ(check(b, "192.0.2.3", "a@other.test").status, spf::status::none);
    EXPECT_EQ(check(b, "192.0.2.3", "a@spf10.test").status, spf::status::none);
    EXPECT_EQ(check(b, "192.0.2.3", "a@missing.test").status, spf::status::none);
    EXPECT_EQ(check(b, "192.0.2.3", "a@syntax.test").status, spf::status::permerror);
    EXPECT_EQ(check(b, "192.0.2.3", "a@unknown.test").status, spf::status::permerror);
    EXPECT_EQ(check(b, "192.0.2.3", "a@toplabel.test").status, spf::status::permerror);
    EXPECT_EQ(check(b, "192.0.2.3", "a@modifier.test").status, spf::status::pass);
    EXPECT_EQ(check(b, "192.0.2.3", "a@dup.test").status, spf::status::permerror);
    EXPECT_EQ(check(b, "192.0.2.3", "a@servfail.test").status, spf::status::temperror);
    // no domain to check
    EXPECT_EQ(check(b, "192.0.2.3", "a@single").status, spf::status::none);
    EXPECT_EQ(check(b, "192.0.2.3", "a@bad..test").status, spf::status::none);
    std::string long_label = "a@" + std::string(64, 'x') + ".test";
    EXPECT_EQ(check(b, "192.0.2.3", long_label.c_str()).status, spf::status::none);
}

TEST(MailSpf, Limits) {
    Behaviour b;
    // eleven includes in a chain
    for (int i = 0; i < 11; ++i) {
        b.zone.push_back(txt_rr("l" + std::to_string(i) + ".test.", "v=spf1 include:l" + std::to_string(i + 1) + ".test -all"));
    }
    b.zone.push_back(txt_rr("l11.test.", "v=spf1 +all"));
    auto r = check(b, "192.0.2.3", "a@l0.test");
    EXPECT_EQ(r.status, spf::status::permerror);
    EXPECT_EQ(str(r.reason), "too many DNS lookups");
    EXPECT_EQ(check(b, "192.0.2.3", "a@l2.test").status, spf::status::pass);   // nine: within
    // three void lookups
    b.zone.push_back(txt_rr("voids.test.", "v=spf1 a:v1.test a:v2.test a:v3.test -all"));
    auto v = check(b, "192.0.2.3", "a@voids.test");
    EXPECT_EQ(v.status, spf::status::permerror);
    EXPECT_EQ(str(v.reason), "too many void DNS lookups");
    // eleven MX records
    b.zone.push_back(txt_rr("manymx.test.", "v=spf1 mx -all"));
    for (int i = 0; i < 11; ++i) {
        b.zone.push_back(rr_mx("manymx.test.", uint16_t(i), "m" + std::to_string(i) + ".manymx.test."));
    }
    EXPECT_EQ(check(b, "192.0.2.3", "a@manymx.test").status, spf::status::permerror);
    // the options' own limits
    Server srv(b);
    spf::options o;
    o.dns = srv.options();
    o.max_lookups = 2;
    EXPECT_EQ(spf::check(net::ip_address("192.0.2.3"), "a@l8.test", "h.test", o).status, spf::status::permerror);
}

TEST(MailSpf, NullSenderAndHelo) {
    Behaviour b;
    b.zone.push_back(txt_rr("mail.example.test.", "v=spf1 ip4:192.0.2.3 -all"));
    auto r = check(b, "192.0.2.3", "", "mail.example.test");
    EXPECT_EQ(r.status, spf::status::pass);
    EXPECT_EQ(str(r.domain), "mail.example.test");
    // the HELO identity checked by itself (§2.3)
    EXPECT_EQ(check(b, "192.0.2.9", "mail.example.test", "mail.example.test").status, spf::status::fail);
    // an empty local part is postmaster
    b.zone.push_back(txt_rr("lp.test.", "v=spf1 exists:%{l}.lp.test -all"));
    b.zone.push_back(rr_a("postmaster.lp.test.", 127, 0, 0, 2));
    EXPECT_EQ(check(b, "192.0.2.3", "@lp.test").status, spf::status::pass);
    // no address
    Server srv(b);
    spf::options o;
    o.dns = srv.options();
    EXPECT_EQ(spf::check(net::ip_address(), "a@lp.test", "h", o).status, spf::status::none);
}

TEST(MailSpf, Ipv6AndDualCidr) {
    Behaviour b;
    b.zone.push_back(txt_rr("six.test.", "v=spf1 a:host.six.test//64 -all"));
    b.zone.push_back(rr_aaaa("host.six.test."));   // 2001:db8::...
    b.zone.push_back(txt_rr("dual.test.", "v=spf1 a:host.dual.test/24//48 -all"));
    b.zone.push_back(rr_a("host.dual.test.", 192, 0, 2, 1));
    b.zone.push_back(rr_aaaa("host.dual.test."));
    EXPECT_EQ(check(b, "2001:db8::1234", "a@six.test").status, spf::status::pass);
    EXPECT_EQ(check(b, "2001:db9::1", "a@six.test").status, spf::status::fail);
    EXPECT_EQ(check(b, "192.0.2.99", "a@dual.test").status, spf::status::pass);
    EXPECT_EQ(check(b, "2001:db8:0:ffff::1", "a@dual.test").status, spf::status::pass);
    EXPECT_EQ(check(b, "2001:db9::1", "a@dual.test").status, spf::status::fail);
}

TEST(MailSpf, ToStringAndAsync) {
    EXPECT_EQ(str(spf::to_string(spf::status::softfail)), "softfail");
    EXPECT_EQ(str(spf::to_string(spf::status::temperror)), "temperror");
    Behaviour b;
    b.zone.push_back(txt_rr("ip.test.", "v=spf1 ip4:192.0.2.0/24 -all"));
    Server srv(b);
    spf::options o;
    o.dns = srv.options();
    auto t = spf::async_check(net::ip_address("192.0.2.1"), "x@ip.test", "h.test", o);
    EXPECT_EQ(t.wait().status, spf::status::pass);
}

// spf::query: check and async_check by name give the positional forms'
// results; each field left out its default; braces without names keep the
// order client, sender, helo; a swap of sender and helo is another check
TEST(MailSpf, QueryFields) {
    Behaviour b;
    b.zone.push_back(txt_rr("ip.test.", "v=spf1 ip4:192.0.2.0/24 -all"));
    b.zone.push_back(txt_rr("helo.test.", "v=spf1 -all"));
    Server srv(b);
    ASSERT_TRUE(srv.ok());
    spf::options o;
    o.dns = srv.options();
    auto same = [](const spf::result& a, const spf::result& c) {
        EXPECT_EQ(a.status, c.status);
        EXPECT_EQ(str(a.domain), str(c.domain));
        EXPECT_EQ(str(a.mechanism), str(c.mechanism));
        EXPECT_EQ(str(a.reason), str(c.reason));
    };
    // every field
    auto named = spf::check({.client = net::ip_address("192.0.2.1"), .sender = "x@ip.test", .helo = "helo.test"}, o);
    EXPECT_EQ(named.status, spf::status::pass);
    EXPECT_EQ(str(named.domain), "ip.test");
    same(named, spf::check(net::ip_address("192.0.2.1"), "x@ip.test", "helo.test", o));
    // swapped by name the other way: the HELO's domain decides
    auto swapped = spf::check({.client = net::ip_address("192.0.2.1"), .sender = "x@helo.test", .helo = "ip.test"}, o);
    EXPECT_EQ(swapped.status, spf::status::fail);
    // the null sender left out: postmaster@ the HELO name
    auto bounce = spf::check({.client = net::ip_address("192.0.2.1"), .helo = "helo.test"}, o);
    EXPECT_EQ(bounce.status, spf::status::fail);
    EXPECT_EQ(str(bounce.domain), "helo.test");
    same(bounce, spf::check(net::ip_address("192.0.2.1"), "", "helo.test", o));
    // nothing set: no client address, as the positional form says
    spf::query none;
    auto empty = spf::check(none, o);
    EXPECT_EQ(empty.status, spf::status::none);
    same(empty, spf::check(net::ip_address(), "", "", o));
    // bad input: a sender of a domain that is no name, as the positional form
    auto bad = spf::check({.client = net::ip_address("192.0.2.1"), .sender = "a@bad..example", .helo = "h"}, o);
    EXPECT_EQ(bad.status, spf::status::none);
    same(bad, spf::check(net::ip_address("192.0.2.1"), "a@bad..example", "h", o));
    // braces without names: the positional order
    same(spf::check({net::ip_address("192.0.2.1"), "x@ip.test", "helo.test"}, o), named);
    static_assert(std::is_aggregate_v<spf::query>);
    // set one after another; async
    spf::query q;
    q.client = net::ip_address("192.0.2.200");
    q.sender = "x@ip.test";
    q.helo = "h.test";
    auto t = spf::async_check(q, o);
    q.sender = "changed@helo.test";   // the task took its own copy
    auto r = t.wait();
    EXPECT_EQ(r.status, spf::status::pass);
    same(r, spf::async_check(net::ip_address("192.0.2.200"), "x@ip.test", "h.test", o).wait());
    EXPECT_EQ(spf::async_check({.client = net::ip_address("198.51.100.1"), .sender = "x@ip.test"}, o).wait().status, spf::status::fail);
}

// A target of a, mx or exists that is no domain after its macros are
// expanded (an empty label of %{l}) matches nothing and asks no DNS: not a
// temperror that would defer the mail again and again (the audit's net-dns
// 10, RFC 7208 §4.8)
TEST(MailSpf, AnExpandedTargetThatIsNoDomainMatchesNothing) {
    Behaviour b;
    b.zone.push_back(txt_rr("empty.test.", "v=spf1 exists:%{l}.empty.test a:%{l}.empty.test mx:%{l}.empty.test -all"));
    b.zone.push_back(rr_a("ok.empty.test.", 192, 0, 2, 3));
    Server srv(b);
    ASSERT_TRUE(srv.ok());
    spf::options o;
    o.dns = srv.options();
    auto r = spf::check(net::ip_address("192.0.2.3"), "a..b@empty.test", "h.test", o);
    EXPECT_EQ(r.status, spf::status::fail) << str(r.reason);
    EXPECT_EQ(str(r.mechanism), "-all");
    EXPECT_EQ(r.lookups, 3u);   // the terms still count against the limit of ten
    for (auto& q : srv.b.queries()) {
        EXPECT_EQ(q.find(".."), std::string::npos) << q;
    }
    // a local part that makes a name: the same record matches (ok.empty.test has an A)
    auto ok = spf::check(net::ip_address("192.0.2.3"), "ok@empty.test", "h.test", o);
    EXPECT_EQ(ok.status, spf::status::pass) << str(ok.reason);
    EXPECT_EQ(str(ok.mechanism), "exists:%{l}.empty.test");
    // a quoted local part with a backslash (RFC 5321's quoted-pair): labels
    // of the right lengths, but no name DNS reads (a backslash not followed
    // by three digits): the same, no match and no temperror
    size_t asked = srv.b.queries().size();
    auto quoted = spf::check(net::ip_address("192.0.2.3"), "\"a\\1\"@empty.test", "h.test", o);
    EXPECT_EQ(quoted.status, spf::status::fail) << str(quoted.reason);
    EXPECT_EQ(str(quoted.mechanism), "-all");
    auto all = srv.b.queries();
    for (size_t i = asked; i < all.size(); ++i) {
        EXPECT_EQ(all[i].rfind("empty.test", 0), 0u) << all[i];   // the record alone
    }
}

// A name under .local in a sender's record is not asked of the link by
// multicast DNS (anyone on the link could answer it): it is a void lookup
// at once, and no unicast server is asked either (the audit's net-dns 9)
TEST(MailSpf, NamesUnderLocalAreNotAskedOfTheLink) {
    Behaviour b;
    b.zone.push_back(txt_rr("lan.test.", "v=spf1 a:foo.local mx:bar.local -all"));
    b.zone.push_back(txt_rr("lan3.test.", "v=spf1 a:foo.local mx:bar.local exists:baz.local -all"));
    Server srv(b);
    ASSERT_TRUE(srv.ok());
    spf::options o;
    // a multicast lookup would wait the options' 60 s each (the check's
    // time longer still): the net of 30 s below stands between that wait and
    // an answer at once on any machine (RULES, tests under load; it was
    // 5 s against 15 s)
    o.dns = srv.options(60000ms);
    o.timeout = 120s;
    auto t0 = std::chrono::steady_clock::now();
    auto r = spf::check(net::ip_address("192.0.2.3"), "a@lan.test", "h.test", o);
    auto took = std::chrono::steady_clock::now() - t0;
    EXPECT_EQ(r.status, spf::status::fail) << str(r.reason);   // two void lookups: within the limit of two
    EXPECT_LT(took, 30s);   // a net, not a measure
    for (auto& q : srv.b.queries()) {
        EXPECT_EQ(q.find("local"), std::string::npos) << q;
    }
    // a third such name: past the void limit, as an NXDOMAIN would be
    EXPECT_EQ(spf::check(net::ip_address("192.0.2.3"), "a@lan3.test", "h.test", o).status, spf::status::permerror);
}

// The check's time bounds every query in it: a server that never answers
// takes the time left, not the resolver's timeout times its attempts (the
// audit's net-dns 11)
TEST(MailSpf, TheCheckTimeBoundsEveryQuery) {
    Behaviour b;
    b.drop = 1000000;   // every UDP query unanswered
    Server srv(b);
    ASSERT_TRUE(srv.ok());
    spf::options o;
    // 180 s for one query by the resolver's own settings, 60 s its first
    // attempt alone: the reason says which ended the check ("the check took
    // too long" only when its own time did), and the net of 30 s stands
    // between the check's 0.7 s and the resolver's wait on any machine
    // (RULES, tests under load; it was a bound of 5 s against 10 s)
    o.dns = srv.options(60000ms, 3);
    o.timeout = 700ms;
    auto t0 = std::chrono::steady_clock::now();
    auto r = spf::check(net::ip_address("192.0.2.3"), "a@silent.test", "h.test", o);
    auto took = std::chrono::steady_clock::now() - t0;
    EXPECT_EQ(r.status, spf::status::temperror);
    EXPECT_EQ(str(r.reason), "the check took too long");
    EXPECT_GE(took, 600ms);   // not before its time
    EXPECT_LT(took, 30s);     // a net, not a measure
    // a check time of zero: the default 20 s, the resolver's settings decide
    // (one attempt of 300 ms here): the query's own timeout ends the check,
    // not the check's time (zero taken as no time at all, or the default's
    // 20 s run out, would say "the check took too long")
    o.dns = srv.options(300ms, 1);
    o.timeout = {};
    auto t1 = std::chrono::steady_clock::now();
    auto d = spf::check(net::ip_address("192.0.2.3"), "a@silent.test", "h.test", o);
    EXPECT_EQ(d.status, spf::status::temperror);
    EXPECT_NE(str(d.reason), "the check took too long") << str(d.reason);
    EXPECT_LT(std::chrono::steady_clock::now() - t1, 30s);   // a net, not a measure
}

// A domain past 253 characters loses labels from its left (RFC 7208 §7.3),
// cut once: an expansion of thousands of labels in time linear in it (each
// label cut was a move of the rest, O(n^2): a record of %{d} many times
// over a domain of 126 labels, any sender's to write)
TEST(MailSpf, ALongExpansionIsCutInLinearTime) {
    std::string d = "a";
    for (int i = 0; i < 125; ++i) {
        d += ".a";   // 251 characters, 126 labels
    }
    EXPECT_EQ(expand("192.0.2.3", "x@example.test", d.c_str(), "%{d}.%{d}"), "a." + d);
    // a label longer than 253 stays whole, what is before its dot cut
    std::string label(260, 'x');
    EXPECT_EQ(expand("192.0.2.3", "x@example.test", "b.c", ("%{d}." + label).c_str()), label);
    EXPECT_LINEAR([](size_t n) {
        std::string spec;
        for (size_t i = 0; i < n; ++i) {
            spec += "%{d}.";
        }
        return spec;
    }, [&d](const std::string& spec) {
        return expand("192.0.2.3", "x@example.test", d.c_str(), spec.c_str()).size();
    }, linearity::Options{.n = 16});
}
