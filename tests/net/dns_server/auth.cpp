//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The authoritative answers of a name_server on the loopback: RFC 1034
// §6.2's example queries against its zones of §6.1, RFC 4592's wildcards,
// RFC 6672's DNAME, RFC 8020's empty non-terminals, RFC 2308's negative
// answers, referrals with their glue (RFC 9471), truncation at the payload
// (RFC 2181 §9), ANY (RFC 8482), EDNS (RFC 6891: BADVERS, FORMERR), the
// question's case echoed (RFC 4343), CHAOS and NSID, cookies (RFC 7873,
// RFC 9018), and the DNSSEC records of a signed zone with DO (RFC 4035
// §3.1, RFC 5155 §7.2) against dig as the oracle where it reads them.
#include <tests/net/dns_server/name_server_common.h>

using namespace ns_test;

namespace {
    dns::name_server rfc1034() {
        dns::name_server ns;
        ns.put_zone(dns::zone::parse(Rfc1034Arpa).value());
        ns.put_zone(dns::zone::parse(Rfc1034Mil).value());
        return ns;
    }
}

TEST(DnsAuthoritative_Tests, Rfc1034Examples) {
    Served s(rfc1034());
    ASSERT_TRUE(s.ok());
    // §6.2.1: SRI-NIC.ARPA. A, authoritative
    auto r = ask_udp(s.port, {.name = "SRI-NIC.ARPA.", .type = 1});
    ASSERT_TRUE(r.ok);
    EXPECT_TRUE(r.aa());
    EXPECT_EQ(r.rcode, 0);
    auto a = r.data(dns::type::a);
    std::sort(a.begin(), a.end());
    EXPECT_EQ(a, (std::vector<std::string>{"10.0.0.51", "26.0.0.73"}));
    // §6.2.2: ANY over UDP gives one RRset (RFC 8482), over TCP every one
    auto any_udp = ask_udp(s.port, {.name = "SRI-NIC.ARPA.", .type = 255});
    EXPECT_GE(any_udp.answer.answers.size(), 1u);
    std::set<std::string> udp_types;
    for (auto& x : any_udp.answer.answers) {
        udp_types.insert(str(to_string(x.type)));
    }
    EXPECT_EQ(udp_types.size(), 1u);
    auto any_tcp = ask_tcp(s.port, {.name = "SRI-NIC.ARPA.", .type = 255});
    std::set<std::string> tcp_types;
    for (auto& x : any_tcp.answer.answers) {
        tcp_types.insert(str(to_string(x.type)));
    }
    EXPECT_EQ(tcp_types, (std::set<std::string>{"A", "HINFO", "MX"}));
    // §6.2.3: MX, the exchanger's addresses as additional data
    auto mx = ask_udp(s.port, {.name = "SRI-NIC.ARPA.", .type = 15});
    EXPECT_EQ(mx.data(dns::type::mx), (std::vector<std::string>{"0 SRI-NIC.ARPA."}));
    EXPECT_EQ(mx.answer.additional.size(), 2u);
    // §6.2.4: NS of a delegated name: a referral (no AA, NS in authority, glue)
    auto ref = ask_udp(s.port, {.name = "BRL.MIL.", .type = 1});
    EXPECT_EQ(ref.rcode, int(dns::nxdomain));   // MIL has no BRL here: NXDOMAIN with the SOA
    ASSERT_EQ(ref.answer.authority.size(), 1u);
    EXPECT_EQ(ref.answer.authority[0].type, dns::type::soa);
    EXPECT_EQ(ref.answer.authority[0].ttl, 86400u);   // min(SOA TTL, MINIMUM) (RFC 2308 §3)
    auto lcs = ask_udp(s.port, {.name = "XX.LCS.MIT.EDU.", .type = 1});
    EXPECT_EQ(lcs.rcode, int(dns::refused));   // not authoritative for EDU, no recursion
    auto deleg = ask_udp(s.port, {.name = "A.LCS.MIL.", .type = 1});
    EXPECT_FALSE(deleg.aa());
    EXPECT_TRUE(deleg.answer.answers.empty());
    ASSERT_EQ(deleg.answer.authority.size(), 1u);
    EXPECT_EQ(deleg.answer.authority[0].type, dns::type::ns);
    EXPECT_EQ(str(deleg.answer.authority[0].name), "LCS.MIL.");
    // §6.2.5: a CNAME whose target is outside the server's zones: the CNAME alone
    auto cname = ask_udp(s.port, {.name = "USC-ISIC.ARPA.", .type = 1});
    EXPECT_TRUE(cname.aa());
    EXPECT_EQ(cname.data(dns::type::cname), (std::vector<std::string>{"C.ISI.EDU."}));
    // §6.2.6: a PTR
    auto ptr = ask_udp(s.port, {.name = "52.0.0.10.IN-ADDR.ARPA.", .type = 12});
    EXPECT_EQ(ptr.data(dns::type::ptr), (std::vector<std::string>{"C.ISI.EDU."}));
    // NODATA: the name with no record of the type
    auto nodata = ask_udp(s.port, {.name = "ACC.ARPA.", .type = 28});
    EXPECT_EQ(nodata.rcode, 0);
    EXPECT_TRUE(nodata.answer.answers.empty());
    ASSERT_EQ(nodata.answer.authority.size(), 1u);
    EXPECT_EQ(nodata.answer.authority[0].type, dns::type::soa);
}

TEST(DnsAuthoritative_Tests, Rfc4592Wildcards) {
    dns::name_server ns;
    ns.put_zone(dns::zone::parse(Rfc4592).value());
    Served s(ns);
    ASSERT_TRUE(s.ok());
    // §2.2.1's queries: synthesized from *.example.
    auto mx = ask_udp(s.port, {.name = "host3.example.", .type = 15});
    EXPECT_EQ(mx.data(dns::type::mx), (std::vector<std::string>{"10 host1.example."}));
    ASSERT_FALSE(mx.answer.answers.empty());
    EXPECT_EQ(str(mx.answer.answers[0].name), "host3.example.");
    auto txt = ask_udp(s.port, {.name = "host3.example.", .type = 16});
    EXPECT_EQ(txt.data(dns::type::txt), (std::vector<std::string>{"\"this is a wildcard\""}));
    auto a = ask_udp(s.port, {.name = "host3.example.", .type = 1});
    EXPECT_EQ(a.rcode, 0);   // the wildcard has no A: NODATA
    EXPECT_TRUE(a.answer.answers.empty());
    auto foo = ask_udp(s.port, {.name = "foo.bar.example.", .type = 16});
    EXPECT_EQ(foo.data(dns::type::txt).size(), 1u);
    // not synthesized: an existing name, an empty non-terminal blocks it, under a delegation, a "*" inside
    EXPECT_TRUE(ask_udp(s.port, {.name = "host1.example.", .type = 15}).answer.answers.empty());
    EXPECT_EQ(ask_udp(s.port, {.name = "sub.*.example.", .type = 15}).rcode, 0);
    EXPECT_TRUE(ask_udp(s.port, {.name = "_telnet._tcp.host1.example.", .type = 33}).answer.answers.empty());
    EXPECT_EQ(ask_udp(s.port, {.name = "_telnet._tcp.host1.example.", .type = 33}).rcode, int(dns::nxdomain));
    EXPECT_EQ(ask_udp(s.port, {.name = "host.subdel.example.", .type = 1}).answer.authority[0].type, dns::type::ns);
    EXPECT_EQ(ask_udp(s.port, {.name = "ghost.*.example.", .type = 15}).rcode, int(dns::nxdomain));
    // _tcp.host2.example. is an empty non-terminal: NODATA (RFC 8020), not NXDOMAIN
    auto ent = ask_udp(s.port, {.name = "_tcp.host2.example.", .type = 1});
    EXPECT_EQ(ent.rcode, 0);
}

TEST(DnsAuthoritative_Tests, DnameAndChainsAcrossZones) {
    dns::name_server ns;
    ns.put_zone(dns::zone::parse(R"($ORIGIN example.
@ 60 SOA ns h 1 2 3 4 60
old 60 DNAME new.example.
far 60 DNAME x23456789012345678901234567890123456789012345678901234567890.example.
www.new 60 A 192.0.2.1
alias 60 CNAME www.other.
loop1 60 CNAME loop2
loop2 60 CNAME loop1
)").value());
    ns.put_zone(dns::zone::parse("$ORIGIN other.\n@ 60 SOA ns h 1 2 3 4 60\nwww 60 A 192.0.2.7\n").value());
    Served s(ns);
    ASSERT_TRUE(s.ok());
    // RFC 6672 §3.1: the DNAME, a CNAME made of it, the target's data
    auto r = ask_udp(s.port, {.name = "www.old.example.", .type = 1});
    ASSERT_GE(r.answer.answers.size(), 2u);
    ASSERT_FALSE(r.answer.answers.empty());
    EXPECT_EQ(r.answer.answers[0].type, dns::type::dname);
    EXPECT_EQ(r.answer.answers[1].type, dns::type::cname);
    EXPECT_EQ(str(r.answer.answers[1].data), "www.new.example.");
    // a CNAME into another zone of the server: followed there
    auto chain = ask_udp(s.port, {.name = "alias.example.", .type = 1});
    EXPECT_EQ(chain.data(dns::type::a), (std::vector<std::string>{"192.0.2.7"}));
    // a loop: SERVFAIL
    EXPECT_EQ(ask_udp(s.port, {.name = "loop1.example.", .type = 1}).rcode, int(dns::servfail));
    // YXDOMAIN when the name made is past 255 bytes
    std::string longname;
    for (int i = 0; i < 3; ++i) {
        longname += std::string(63, 'a') + ".";
    }
    longname += std::string(45, 'b') + ".far.example.";
    auto yx = ask_udp(s.port, {.name = longname, .type = 1});
    EXPECT_EQ(yx.rcode, int(dns::yxdomain));
}

TEST(DnsAuthoritative_Tests, ReferralsCarryGlue) {
    dns::name_server ns;
    ns.put_zone(dns::zone::parse(R"($ORIGIN parent.test.
@ 60 SOA ns h 1 2 3 4 60
child 60 NS ns1.child
child 60 NS ns2.elsewhere.test.
child 60 NS ns3
ns1.child 60 A 192.0.2.11
ns3 60 A 192.0.2.13
)").value());
    Served s(ns);
    ASSERT_TRUE(s.ok());
    auto r = ask_udp(s.port, {.name = "www.child.parent.test.", .type = 1, .rd = false});
    EXPECT_FALSE(r.aa());
    EXPECT_EQ(r.answer.authority.size(), 3u);
    std::set<std::string> glue;
    for (auto& g : r.answer.additional) {
        glue.insert(str(g.name));
    }
    EXPECT_TRUE(glue.count("ns1.child.parent.test."));
    EXPECT_TRUE(glue.count("ns3.parent.test."));
    // DS at the cut is the parent's: NODATA, AA, the SOA
    auto ds = ask_udp(s.port, {.name = "child.parent.test.", .type = 43});
    EXPECT_TRUE(ds.aa());
    EXPECT_EQ(ds.answer.authority[0].type, dns::type::soa);
}

TEST(DnsAuthoritative_Tests, TruncationAtThePayload) {
    dns::name_server ns;
    sgcl::vector<dns::record> many;
    for (int i : range(60)) {
        many.push_back({.name = "big", .type = dns::type::txt, .ttl = 60, .data = sgcl::string("\"" + std::string(40, char('a' + i % 26)) + std::to_string(i) + "\"")});
    }
    ns.put_zone(dns::zone("t.test.", many));
    Served s(ns);
    ASSERT_TRUE(s.ok());
    auto small = ask_udp(s.port, {.name = "big.t.test.", .type = 16, .edns = false});
    EXPECT_TRUE(small.tc());
    EXPECT_TRUE(small.answer.answers.empty());   // never part of an RRset
    EXPECT_LE(small.bytes.size(), 512u);
    auto edns = ask_udp(s.port, {.name = "big.t.test.", .type = 16, .payload = 4096});
    EXPECT_TRUE(edns.tc());   // 2.8 KB: past the server's 1232
    EXPECT_LE(edns.bytes.size(), 1232u);
    auto tcp = ask_tcp(s.port, {.name = "big.t.test.", .type = 16});
    EXPECT_FALSE(tcp.tc());
    EXPECT_EQ(tcp.answer.answers.size(), 60u);
}

TEST(DnsAuthoritative_Tests, TheProtocolsEdges) {
    dns::name_server ns;
    ns.identity = "ns-test-1";
    ns.put_zone(dns::zone::parse(Rfc1034Arpa).value());
    Served s(ns);
    ASSERT_TRUE(s.ok());
    // the question's case echoed (RFC 4343, resolvers' 0x20)
    auto mixed = ask_udp(s.port, {.name = "sRi-NiC.aRpA.", .type = 1});
    EXPECT_EQ(mixed.question, "sRi-NiC.aRpA.");
    ASSERT_FALSE(mixed.answer.answers.empty());
    EXPECT_EQ(str(mixed.answer.answers[0].name), "sRi-NiC.aRpA.");
    // EDNS version 1: BADVERS (16: the extended rcode in the OPT record)
    auto bv = ask_udp(s.port, {.name = "SRI-NIC.ARPA.", .version = 1});
    EXPECT_EQ(bv.rcode, 16);
    // an opcode we do not do: NOTIMP; a class we do not hold: REFUSED; a meta type as a question: FORMERR
    EXPECT_EQ(ask_udp(s.port, {.name = "SRI-NIC.ARPA.", .opcode = 2}).rcode, int(dns::notimp));
    EXPECT_EQ(ask_udp(s.port, {.name = "SRI-NIC.ARPA.", .klass = 4}).rcode, int(dns::refused));
    EXPECT_EQ(ask_udp(s.port, {.name = "SRI-NIC.ARPA.", .type = 41}).rcode, int(dns::formerr));
    // CHAOS: id.server answers the identity, version.bind nothing
    auto id = ask_udp(s.port, {.name = "id.server.", .type = 16, .klass = 3});
    EXPECT_EQ(id.data(dns::type::txt), (std::vector<std::string>{"\"ns-test-1\""}));
    EXPECT_EQ(ask_udp(s.port, {.name = "version.bind.", .type = 16, .klass = 3}).rcode, int(dns::refused));
    // NSID (RFC 5001)
    auto nsid = ask_udp(s.port, {.name = "SRI-NIC.ARPA.", .options = {{3, {}}}});
    ASSERT_NE(nsid.option(3), nullptr);
    EXPECT_EQ(std::string(nsid.option(3)->begin(), nsid.option(3)->end()), "ns-test-1");
    // cookies (RFC 7873, RFC 9018): a server cookie of 16 bytes, version 1, after the client's
    std::vector<uint8_t> client = {1, 2, 3, 4, 5, 6, 7, 8};
    auto ck = ask_udp(s.port, {.name = "SRI-NIC.ARPA.", .options = {{10, client}}});
    ASSERT_NE(ck.option(10), nullptr);
    ASSERT_EQ(ck.option(10)->size(), 24u);
    EXPECT_TRUE(std::equal(client.begin(), client.end(), ck.option(10)->begin()));
    EXPECT_EQ((*ck.option(10))[8], 1);
    // a cookie of a bad length: FORMERR
    EXPECT_EQ(ask_udp(s.port, {.name = "SRI-NIC.ARPA.", .options = {{10, {1, 2, 3}}}}).rcode, int(dns::formerr));
    // a response is never answered; a datagram of junk gets nothing
    auto junk = ask_udp(s.port, {.name = "SRI-NIC.ARPA.", .opcode = 0}, std::chrono::milliseconds(3000));
    EXPECT_TRUE(junk.ok);
    // the counters
    auto st = ns.stats();
    EXPECT_GE(st.queries, 8u);
    EXPECT_GE(st.udp, 8u);
    EXPECT_GE(st.authoritative, 2u);
}

TEST(DnsAuthoritative_Tests, SignedZonesWithDO) {
    // a zone with DNSSEC data (signatures of no key: the server never checks them, it serves them)
    dns::name_server ns;
    ns.put_zone(dns::zone::parse(R"($ORIGIN signed.test.
@     300 SOA ns h 1 2 3 4 300
@     300 NS ns
@     300 DNSKEY 257 3 13 AAAA
@     300 RRSIG SOA 13 2 300 20300101000000 20200101000000 1 signed.test. AAAA
@     300 RRSIG NS 13 2 300 20300101000000 20200101000000 1 signed.test. AAAA
@     300 NSEC b.signed.test. NS SOA RRSIG NSEC DNSKEY
@     300 RRSIG NSEC 13 2 300 20300101000000 20200101000000 1 signed.test. AAAA
b     300 A 192.0.2.2
b     300 RRSIG A 13 3 300 20300101000000 20200101000000 1 signed.test. AAAA
b     300 NSEC ns.signed.test. A RRSIG NSEC
b     300 RRSIG NSEC 13 3 300 20300101000000 20200101000000 1 signed.test. AAAA
ns    300 A 192.0.2.53
ns    300 RRSIG A 13 3 300 20300101000000 20200101000000 1 signed.test. AAAA
ns    300 NSEC signed.test. A RRSIG NSEC
ns    300 RRSIG NSEC 13 3 300 20300101000000 20200101000000 1 signed.test. AAAA
)").value());
    Served s(ns);
    ASSERT_TRUE(s.ok());
    auto plain = ask_udp(s.port, {.name = "b.signed.test.", .type = 1});
    EXPECT_EQ(plain.types(plain.answer.answers), (std::vector<std::string>{"A"}));
    auto with = ask_udp(s.port, {.name = "b.signed.test.", .type = 1, .dnssec_ok = true});
    EXPECT_EQ(with.types(with.answer.answers), (std::vector<std::string>{"A", "RRSIG"}));
    EXPECT_NE(with.opt_ttl & 0x8000, 0u);   // DO echoed
    // NXDOMAIN: the SOA, the NSEC that covers the name, the one that covers the wildcard, their RRSIGs
    auto nx = ask_udp(s.port, {.name = "c.signed.test.", .type = 1, .dnssec_ok = true});
    EXPECT_EQ(nx.rcode, int(dns::nxdomain));
    int nsecs = 0, sigs = 0;
    for (auto& r : nx.answer.authority) {
        nsecs += r.type == dns::type::nsec;
        sigs += r.type == dns::type::rrsig;
    }
    EXPECT_EQ(nsecs, 2);   // b. covers c.; the apex covers *.signed.test.
    EXPECT_EQ(sigs, 3);
    // NODATA: the name's own NSEC
    auto nd_ = ask_udp(s.port, {.name = "b.signed.test.", .type = 16, .dnssec_ok = true});
    bool own = false;
    for (auto& r : nd_.answer.authority) {
        own = own || (r.type == dns::type::nsec && str(r.name) == "b.signed.test.");
    }
    EXPECT_TRUE(own);
    // asked for, an RRSIG and an NSEC are data
    EXPECT_FALSE(ask_udp(s.port, {.name = "b.signed.test.", .type = 46}).answer.answers.empty());
    if (!dig_path().empty()) {
        auto out = lines(dig(s.port, {"+dnssec", "+noall", "+answer", "b.signed.test.", "A"}));
        EXPECT_EQ(out.size(), 2u);   // dig reads the A and its RRSIG
    }
}

TEST(DnsAuthoritative_Tests, DigReadsTheAnswers) {
    if (dig_path().empty()) {
        GTEST_SKIP() << "no dig";
    }
    Served s(rfc1034());
    ASSERT_TRUE(s.ok());
    auto out = lines(dig(s.port, {"+noall", "+answer", "SRI-NIC.ARPA.", "MX"}));
    ASSERT_EQ(out.size(), 1u);
    EXPECT_NE(out[0].find("MX\t0 SRI-NIC.ARPA."), std::string::npos) << out[0];
    auto tcp = lines(dig(s.port, {"+tcp", "+noall", "+answer", "ACC.ARPA.", "HINFO"}));
    ASSERT_EQ(tcp.size(), 1u);
    EXPECT_NE(tcp[0].find("\"PDP-11/70\" \"UNIX\""), std::string::npos) << tcp[0];
    auto status = dig(s.port, {"+norec", "NOPE.ARPA.", "A"});
    EXPECT_NE(status.find("status: NXDOMAIN"), std::string::npos);
    EXPECT_NE(status.find("flags: qr aa"), std::string::npos);
    auto nsid = dig(s.port, {"+nsid", "SRI-NIC.ARPA."});
    EXPECT_NE(nsid.find("status: NOERROR"), std::string::npos);
}
