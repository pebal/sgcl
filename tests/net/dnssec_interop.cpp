//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns's DNSSEC validation against BIND's (delv) over the signed
// hierarchy of tests/net/dnssec_hierarchy.h, served by named: for every
// question the verdict of dns::ask with options::dnssec equals delv's
// (secure, insecure, bogus) — positive answers of every algorithm,
// NXDOMAIN and NODATA over NSEC and NSEC3, an empty non-terminal, wildcard
// answers and wildcard NODATA, CNAME chains within and across zones (into a
// signed and into an unsigned one), DNAME, an unsigned delegation, an NSEC3
// opt-out span over one, expired and changed signatures, DS and DNSKEY
// questions. Then the same answers through lookup_* and lookup_tlsa, and a
// resolver that strips DNSSEC. Skipped where BIND is not installed. Two
// answers proved by an NSEC3 opt-out span over the next closer name (an
// NXDOMAIN, an unsigned delegation's DS) delv calls secure; RFC 5155 §9.2
// says insecure at most, and so does unbound (unbound-host, checked here
// when it is installed): ours follow the RFC and unbound. A run of delv
// that got no answer to judge is no verdict, shown with delv's words, never
// read as "bogus" (tests/net/dnssec_hierarchy.h, delv_verdict).
#include <tests/types.h>
#include <tests/net/dnssec_hierarchy.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net/net.h>

#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {
    using sgcl::net::dns;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    // The hierarchy, built once a process (its files only; each test starts its own named)
    const std::filesystem::path& hierarchy() {
        static const std::filesystem::path dir = [] {
            auto d = sgcl_test::scratch_dir("dnssec-hierarchy");
            return dnssec_test::build(d) ? d : std::filesystem::path();
        }();
        return dir;
    }

    dns::validator anchored(const std::filesystem::path& dir, size_t cache = 4096) {
        dns::validator::options o;
        o.trust_anchors = {dns::record::parse(sgcl::string(dnssec_test::root_ds(dir))).value()};
        o.cache_size = cache;
        return dns::validator(o);
    }

    dns::options through(const bind_test::named& n, const dns::validator& v) {
        dns::options o;
        o.servers = {sgcl::string(n.address())};
        o.timeout = 10 * second;
        o.dnssec = true;
        o.validator = v;
        return o;
    }

    std::string verdict_of(const expected<dns::answer, io::error>& a) {
        if (!a) {
            return a.error().code() == sgcl::net::errc::dnssec_bogus ? "bogus" : "error: " + str(a.error().message());
        }
        switch (a->security) {
            case dns::security::secure: return "secure";
            case dns::security::insecure: return "insecure";
            case dns::security::bogus: return "bogus";
            case dns::security::indeterminate: return "indeterminate";
            case dns::security::unchecked: return "unchecked";
        }
        return "?";
    }

    struct Question {
        const char* name;
        dns::type type;
        const char* type_text;
    };

    const Question Questions[] = {
        {"www.a.test.", dns::type::a, "A"},          {"www.a.test.", dns::type::aaaa, "AAAA"},       {"chain.a.test.", dns::type::a, "A"},
        {"alias.a.test.", dns::type::a, "A"},        {"out.a.test.", dns::type::a, "A"},             {"unsigned.a.test.", dns::type::a, "A"},
        {"x.w.a.test.", dns::type::a, "A"},          {"x.w.a.test.", dns::type::txt, "TXT"},         {"x.w.a.test.", dns::type::mx, "MX"},
        {"y.z.w.a.test.", dns::type::a, "A"},        {"nothere.a.test.", dns::type::a, "A"},         {"www.a.test.", dns::type::mx, "MX"},
        {"www.sub.a.test.", dns::type::a, "A"},      {"nothere.sub.a.test.", dns::type::a, "A"},     {"txt.a.test.", dns::type::txt, "TXT"},
        {"a.test.", dns::type::dnskey, "DNSKEY"},    {"a.test.", dns::type::ds, "DS"},               {"a.test.", dns::type::soa, "SOA"},
        {"www.b.test.", dns::type::a, "A"},          {"nothere.b.test.", dns::type::a, "A"},         {"b.test.", dns::type::ds, "DS"},
        {"www.c.test.", dns::type::a, "A"},          {"nothere.c.test.", dns::type::a, "A"},         {"www.c.test.", dns::type::txt, "TXT"},
        {"er.x.c.test.", dns::type::a, "A"},         {"deep.er.x.c.test.", dns::type::a, "A"},       {"q.w.c.test.", dns::type::a, "A"},
        {"c.test.", dns::type::ds, "DS"},            {"www.e.test.", dns::type::a, "A"},             {"nothere.e.test.", dns::type::a, "A"},
        {"www.f.test.", dns::type::a, "A"},          {"www.g.test.", dns::type::a, "A"},             {"www.h.test.", dns::type::a, "A"},
        {"www.ins.h.test.", dns::type::a, "A"},      {"ins.h.test.", dns::type::ds, "DS"},           {"nothere.h.test.", dns::type::a, "A"},
        {"www.t.test.", dns::type::a, "A"},          {"www.test.", dns::type::a, "A"},               {"nothere.test.", dns::type::a, "A"},
        {"test.", dns::type::dnskey, "DNSKEY"},      {".", dns::type::dnskey, "DNSKEY"},             {"nothere.", dns::type::a, "A"},
    };
}

TEST(DnssecInterop, VerdictsEqualDelvs) {
    const auto& dir = hierarchy();
    if (dir.empty()) {
        GTEST_SKIP() << "no BIND tools";
    }
    auto named = dnssec_test::serve(dir);
    ASSERT_TRUE(*named) << named->log();
    auto v = anchored(dir);
    size_t compared = 0;
    // the answers of an opt-out span over the next closer name: unbound's verdict (RFC 5155 §9.2), not delv's
    const std::map<std::string, std::string> opt_out = {{"nothere.h.test. A", "insecure"}, {"ins.h.test. DS", "insecure"}};
    for (auto& q : Questions) {
        std::string theirs = dnssec_test::delv(*named, dir, q.name, q.type_text);
        if (auto o = opt_out.find(std::string(q.name) + " " + q.type_text); o != opt_out.end()) {
            EXPECT_EQ(theirs, "secure") << q.name << " (delv's verdict changed: look again)";
            theirs = o->second;
            if (bind_test::have("unbound-host")) {
                // unbound sends from eight ports found free, not from random ones another process may hold (as delv
                // does, tests/net/dnssec_hierarchy.h); fewer than its queries in flight drop some ("failed to find an
                // open port")
                const std::vector<int> ports = dnssec_test::free_ports(8);
                ASSERT_EQ(ports.size(), 8u);
                {
                    std::ofstream conf(dir / "unbound.conf");
                    conf << "server:\n  do-not-query-localhost: no\n  local-zone: \"test.\" nodefault\n  trust-anchor: \"" << dnssec_test::root_ds(dir)
                         << "\"\n  outgoing-interface: 127.0.0.1\n  outgoing-port-avoid: 0-65535\n";
                    for (int p : ports) {
                        conf << "  outgoing-port-permit: " << p << "\n";
                    }
                    conf << "forward-zone:\n  name: \".\"\n  forward-addr: 127.0.0.1@" << named->port() << "\n";
                }
                const std::string out = bind_test::run("unbound-host -C '" + (dir / "unbound.conf").string() + "' -4 -v -t " + q.type_text + " " + q.name + " 2>&1");
                EXPECT_NE(out.find("(insecure)"), std::string::npos) << q.name << " " << q.type_text << ": unbound: " << out;
            }
        }
        auto answer = dns::ask(sgcl::string(q.name), q.type, through(*named, v));
        const std::string ours = verdict_of(answer);
        EXPECT_EQ(ours, theirs) << q.name << " " << q.type_text << ": " << (answer ? str(answer->security_reason) : str(answer.error().path()));
        ++compared;
    }
    EXPECT_EQ(compared, sizeof Questions / sizeof Questions[0]);
    // a fresh validator (a cold cache) agrees on a few the warm one answered
    auto cold = anchored(dir);
    for (const char* name : {"www.a.test.", "www.c.test.", "www.b.test.", "www.t.test."}) {
        EXPECT_EQ(verdict_of(dns::ask(sgcl::string(name), dns::type::a, through(*named, cold))), dnssec_test::delv(*named, dir, name, "A")) << name;
    }
}

// A run of delv that gets no answer to judge gives no verdict, never "bogus":
// named over a root zone whose file is missing answers SERVFAIL for every
// name, and delv says "resolution failed: failure". Such words read as
// "bogus" made VerdictsEqualDelvs differ from net::dns's "secure" while
// another process held most ephemeral UDP ports (DESIGN 1666)
TEST(DnssecInterop, ADelvRunWithoutAnAnswerIsNoVerdict) {
    const auto& dir = hierarchy();
    if (dir.empty()) {
        GTEST_SKIP() << "no BIND tools";
    }
    auto named = dnssec_test::serve(dir, "zone \".\" { type primary; file \"db.missing\"; };\n");
    ASSERT_TRUE(*named) << named->log();
    const std::string theirs = dnssec_test::delv(*named, dir, "www.a.test.", "A");
    EXPECT_NE(theirs, "bogus");
    EXPECT_EQ(theirs.rfind("no verdict: ", 0), 0u) << theirs;
    EXPECT_NE(theirs.find("resolution failed: failure"), std::string::npos) << theirs;
}

// The words of DESIGN 1666's runs: delv whose source port another socket
// holds says "resolution failed: address in use", no verdict. The
// questions' delv sends from a port found free, so what other processes
// hold reaches none of its runs
TEST(DnssecInterop, ADelvRunWhoseSourcePortIsTakenIsNoVerdict) {
    const auto& dir = hierarchy();
    if (dir.empty()) {
        GTEST_SKIP() << "no BIND tools";
    }
    auto named = dnssec_test::serve(dir);
    ASSERT_TRUE(*named) << named->log();
    auto held = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
    ASSERT_TRUE(held) << str(held.error().message());
    const std::string theirs = dnssec_test::delv(*named, dir, "www.a.test.", "A", held->local_endpoint().port());
    EXPECT_EQ(theirs.rfind("no verdict: ", 0), 0u) << theirs;
    EXPECT_NE(theirs.find("resolution failed: address in use"), std::string::npos) << theirs;
    (void)held->close();
    EXPECT_EQ(dnssec_test::delv(*named, dir, "www.a.test.", "A"), "secure");
}

// What ask gives besides the verdict: the rcode, the records (RRSIG and NSEC
// left out), the reason of a bogus answer in the error's path, the TTL cap
TEST(DnssecInterop, AskAnswers) {
    const auto& dir = hierarchy();
    if (dir.empty()) {
        GTEST_SKIP() << "no BIND tools";
    }
    auto named = dnssec_test::serve(dir);
    ASSERT_TRUE(*named);
    auto v = anchored(dir);
    auto a = dns::ask("chain.a.test.", dns::type::a, through(*named, v));
    ASSERT_TRUE(a) << str(a.error().message());
    EXPECT_EQ(a->rcode, dns::noerror);
    EXPECT_EQ(a->security, dns::security::secure);
    ASSERT_EQ(a->answers.size(), 3u);   // chain -> alias -> www A
    for (auto& r : a->answers) {
        EXPECT_NE(r.type, dns::type::rrsig);
    }
    EXPECT_EQ(a->answers[2].data, "192.0.2.1");
    auto nx = dns::ask("nothere.a.test.", dns::type::a, through(*named, v));
    ASSERT_TRUE(nx);
    EXPECT_EQ(nx->rcode, dns::nxdomain);
    EXPECT_EQ(nx->security, dns::security::secure);
    EXPECT_TRUE(nx->answers.empty());
    for (auto& r : nx->authority) {
        EXPECT_TRUE(r.type != dns::type::nsec && r.type != dns::type::rrsig);
    }
    // asked for, the DNSSEC records are in
    auto keys = dns::ask("a.test.", dns::type::dnskey, through(*named, v));
    ASSERT_TRUE(keys);
    EXPECT_EQ(keys->answers.size(), 2u);
    // an RRSIG question: signatures are not themselves signed (RFC 4035 §5.3): the records, insecure
    auto sigs = dns::ask("www.a.test.", dns::type::rrsig, through(*named, v));
    ASSERT_TRUE(sigs) << str(sigs.error().message()) << " " << str(sigs.error().path());
    EXPECT_EQ(sigs->security, dns::security::insecure);
    EXPECT_FALSE(sigs->answers.empty());
    // bogus: dnssec_bogus with the reason
    auto t = dns::ask("www.t.test.", dns::type::a, through(*named, v));
    ASSERT_FALSE(t);
    EXPECT_EQ(t.error().code(), sgcl::net::errc::dnssec_bogus);
    EXPECT_NE(str(t.error().path()).find("does not verify"), std::string::npos) << str(t.error().path());
    auto f = dns::ask("www.f.test.", dns::type::a, through(*named, v));
    ASSERT_FALSE(f);
    EXPECT_NE(str(f.error().path()).find("expired"), std::string::npos) << str(f.error().path());
    // without dnssec: unchecked, the same records
    dns::options plain;
    plain.servers = {sgcl::string(named->address())};
    auto u = dns::ask("www.t.test.", dns::type::a, plain);
    ASSERT_TRUE(u);
    EXPECT_EQ(u->security, dns::security::unchecked);
    // the validator's own result: the TTL cap is the least of the RRSIGs' original TTLs and the time to expiry
    auto direct = v.validate(slice<const byte>());
    EXPECT_EQ(direct.security, dns::security::bogus);   // nothing to read
}

// The lookups with options::dnssec: the records when secure or insecure,
// dnssec_bogus otherwise; lookup_tlsa's three outcomes
TEST(DnssecInterop, LookupsAndTlsa) {
    const auto& dir = hierarchy();
    if (dir.empty()) {
        GTEST_SKIP() << "no BIND tools";
    }
    auto named = dnssec_test::serve(dir);
    ASSERT_TRUE(*named);
    auto v = anchored(dir);
    auto o = through(*named, v);
    auto txt = dns::lookup_txt("txt.a.test.", o);
    ASSERT_TRUE(txt) << str(txt.error().message());
    EXPECT_EQ(txt->size(), 1u);
    auto addrs = dns::lookup("www.b.test.", o);   // insecure: the records
    ASSERT_TRUE(addrs) << str(addrs.error().message());
    auto bad = dns::lookup("www.t.test.", o);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), sgcl::net::errc::dnssec_bogus);
    auto cname = dns::lookup_cname("chain.a.test.", o);
    ASSERT_TRUE(cname);
    EXPECT_EQ(str(*cname), "www.a.test.");
    // TLSA: secure records (the unknown usage dropped), none provably, insecure: none, bogus: an error
    auto tlsa = dns::lookup_tlsa("www.a.test", 443, o);
    ASSERT_TRUE(tlsa) << str(tlsa.error().message());
    ASSERT_EQ(tlsa->size(), 1u);
    EXPECT_EQ((*tlsa)[0].usage, dns::tlsa_usage::dane_ee);
    EXPECT_EQ((*tlsa)[0].data.size(), 32u);
    auto unknown = dns::lookup_tlsa("www.a.test", 25, o);
    ASSERT_TRUE(unknown);
    EXPECT_TRUE(unknown->empty());
    auto none = dns::lookup_tlsa("www.a.test", 993, o);
    ASSERT_TRUE(none);
    EXPECT_TRUE(none->empty());
    auto insecure = dns::lookup_tlsa("www.b.test", 443, o);
    ASSERT_TRUE(insecure);
    EXPECT_TRUE(insecure->empty());
    auto bogus = dns::lookup_tlsa("www.f.test", 443, o);   // every signature of f.test expired
    ASSERT_FALSE(bogus);
    EXPECT_EQ(bogus.error().code(), sgcl::net::errc::dnssec_bogus);
}

// A resolver that passes no DNSSEC records (the hierarchy's zones served
// with their RRSIG, NSEC and NSEC3 records taken out): insecure through it,
// never bogus (decision 6), and only for the module's resolver, not for a
// validator of the program's
TEST(DnssecInterop, StrippingResolver) {
    const auto& dir = hierarchy();
    if (dir.empty()) {
        GTEST_SKIP() << "no BIND tools";
    }
    sgcl_test::TempDir stripped("stripped");
    for (auto& f : std::filesystem::directory_iterator(dir)) {
        if (f.path().filename().string().rfind("db.", 0) == 0) {
            std::ifstream in(f.path());
            std::ofstream out(stripped.path() / f.path().filename());
            std::string line;
            while (std::getline(in, line)) {
                if (line.find("RRSIG") == std::string::npos && line.find("NSEC") == std::string::npos) {
                    out << line << "\n";
                }
            }
        }
    }
    auto named = dnssec_test::serve(stripped.path());
    ASSERT_TRUE(*named) << named->log();
    // the signed files hold RRSIGs spread over lines without the word: a strip that missed some leaves
    // named refusing a zone; its log then says so
    auto v = anchored(dir);
    auto a = dns::ask("www.a.test.", dns::type::a, through(*named, v));
    ASSERT_TRUE(a) << str(a.error().message()) << " " << str(a.error().path());
    EXPECT_EQ(a->security, dns::security::insecure);
    EXPECT_EQ(str(a->security_reason), "the resolver passes no DNSSEC records");
    // remembered: the next answer through it at once
    auto b = dns::ask("www.e.test.", dns::type::a, through(*named, v));
    ASSERT_TRUE(b);
    EXPECT_EQ(b->security, dns::security::insecure);
}
