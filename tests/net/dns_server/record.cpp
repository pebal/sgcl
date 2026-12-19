//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns::record: the presentation form of every typed RR read into wire
// form and written back (the RFCs' own examples where they give them), RFC
// 3597's generic form for any type, the errors with their reasons, the
// type and rcode names; NSEC3's hash against Python's hashlib.
#include <tests/net/capped_starts.h>
#include <tests/net/dns_server/name_server_common.h>

using namespace ns_test;

namespace {
    // The line's data read and written again: the canonical text
    std::string canon(const char* line) {
        auto r = dns::record::parse(sgcl::string(line));
        if (!r) {
            return "ERROR " + str(r.error().message());
        }
        return str(r->data);
    }

    std::string wire_hex(const char* line) {
        auto r = dns::record::parse(sgcl::string(line));
        if (!r) {
            return "ERROR";
        }
        nd::DnsName owner;
        nd::DnsBytes data;
        std::string why;
        if (!nd::dns_record_wire(*r, nd::DnsName(), owner, data, why)) {
            return "ERROR " + why;
        }
        std::string out;
        nd::dns_hex_encode(data.data(), data.size(), out, false);
        return out;
    }
}

TEST(DnsRecord_Tests, TheFieldsOfALine) {
    auto r = dns::record::parse("www.example.com. 300 IN A 192.0.2.1");
    ASSERT_TRUE(r);
    EXPECT_EQ(str(r->name), "www.example.com.");
    EXPECT_EQ(r->type, dns::type::a);
    EXPECT_EQ(r->ttl, 300u);
    EXPECT_EQ(str(r->data), "192.0.2.1");
    EXPECT_EQ(str(r->to_string()), "www.example.com.\t300\tIN\tA\t192.0.2.1");
    // the class and the TTL in either order, each optional
    EXPECT_EQ(dns::record::parse("a.example. IN 60 A 192.0.2.2")->ttl, 60u);
    EXPECT_EQ(dns::record::parse("a.example. A 192.0.2.2")->ttl, 3600u);
    EXPECT_EQ(dns::record::parse("a.example. 1h30m A 192.0.2.2")->ttl, 5400u);
    EXPECT_EQ(dns::record::parse("a.example. 1W A 192.0.2.2")->ttl, 604800u);
    // a name without its dot is relative to the root here
    EXPECT_EQ(str(dns::record::parse("a.example 60 A 192.0.2.2")->name), "a.example.");
}

TEST(DnsRecord_Tests, TheNamedFormAndToString) {
    dns::record r{.name = "mail.example.com.", .type = dns::type::mx, .ttl = 600, .data = "10   mx1.example.com."};
    EXPECT_EQ(str(r.to_string()), "mail.example.com.\t600\tIN\tMX\t10 mx1.example.com.");
    dns::record bad{.name = "x.", .type = dns::type::a, .ttl = 1, .data = "not an address"};
    EXPECT_EQ(str(bad.to_string()), "x.\t1\tIN\tA\tnot an address");   // as it is: data that does not read
    dns::record same = r;
    EXPECT_TRUE(same == r);
}

TEST(DnsRecord_Tests, EveryTypedForm) {
    EXPECT_EQ(canon("x. A 192.0.2.1"), "192.0.2.1");
    EXPECT_EQ(canon("x. AAAA 2001:DB8:0:0:0:0:0:1"), "2001:db8::1");   // RFC 5952
    EXPECT_EQ(canon("x. NS ns1.example.com."), "ns1.example.com.");
    EXPECT_EQ(canon("x. CNAME a.b."), "a.b.");
    EXPECT_EQ(canon("x. DNAME a.b."), "a.b.");
    EXPECT_EQ(canon("x. PTR a.b."), "a.b.");
    EXPECT_EQ(canon("x. SOA ns. host. 1 1h 10m 1d 5m"), "ns. host. 1 3600 600 86400 300");
    EXPECT_EQ(canon("x. MX 10 mx."), "10 mx.");
    EXPECT_EQ(canon("x. TXT \"a b\" c \"q\\\"uote\""), "\"a b\" \"c\" \"q\\\"uote\"");
    EXPECT_EQ(canon("x. TXT \"\\255\\000\""), "\"\\255\\000\"");
    EXPECT_EQ(canon("x. HINFO \"DEC-2060\" TOPS20"), "\"DEC-2060\" \"TOPS20\"");
    EXPECT_EQ(canon("x. RP mbox.example. txt.example."), "mbox.example. txt.example.");
    EXPECT_EQ(canon("x. SRV 0 5 5060 sip."), "0 5 5060 sip.");
    // RFC 3403 §6.2's NAPTR
    EXPECT_EQ(canon("x. NAPTR 100 10 \"u\" \"E2U+sip\" \"!^.*$!sip:information@foo.se!i\" ."), "100 10 \"u\" \"E2U+sip\" \"!^.*$!sip:information@foo.se!i\" .");
    // RFC 1876's LOC
    EXPECT_EQ(canon("x. LOC 42 21 54 N 71 06 18 W -24m 30m"), "42 21 54.000 N 71 6 18.000 W -24.00m 30.00m 10000.00m 10.00m");
    EXPECT_EQ(canon("x. LOC 52 22 23.000 N 4 53 32.000 E -2.00m 0.00m 10000.00m 10.00m"), "52 22 23.000 N 4 53 32.000 E -2.00m 0.00m 10000.00m 10.00m");
    // a latitude past 90 degrees (596 S here) is no location: written in the generic
    // form, which reads back (it was written as "596 29 38.691 S", which does not;
    // dns_rdata fuzz, 2026-10-17)
    // IPSECKEY's gateway by its type: a name of four bytes (type 3) is a name, not an
    // IPv4 address (dns_rdata fuzz, 2026-10-17: written "2.0.0.0")
    auto gw = dns::record::parse(sgcl::string("x. IPSECKEY \\# 7 00 03 00 02 6162 00"));
    ASSERT_TRUE(gw) << str(gw.error().message());
    EXPECT_EQ(str(gw->data), "0 3 0 ab.");
    // an empty ech value, as the wire form takes it, written "ech=" and read back
    // (dns_rdata fuzz, 2026-10-17: the reader refused it)
    auto echo = dns::record::parse(sgcl::string("x. SVCB \\# 7 d105 00 0005 0000"));
    ASSERT_TRUE(echo) << str(echo.error().message());
    auto echo_again = dns::record::parse(echo->to_string());
    ASSERT_TRUE(echo_again) << str(echo->to_string());
    EXPECT_EQ(str(echo_again->data), str(echo->data));
    auto far = dns::record::parse(sgcl::string("x. LOC \\# 16 00006030000199fd00006fa977720001"));
    ASSERT_TRUE(far) << str(far.error().message());
    auto far_line = far->to_string();
    EXPECT_NE(str(far_line).find("\\# 16"), std::string::npos) << str(far_line);
    auto far_again = dns::record::parse(far_line);
    ASSERT_TRUE(far_again) << str(far_line);
    EXPECT_EQ(str(far_again->to_string()), str(far_line));
    // RFC 8659's CAA
    EXPECT_EQ(canon("x. CAA 0 issue \"ca.example.net\""), "0 issue \"ca.example.net\"");
    EXPECT_EQ(canon("x. CAA 128 tbs \"Unknown\""), "128 tbs \"Unknown\"");
    // a tag of other bytes than letters and digits, in the generic form: refused (it
    // would be written unquoted and not read back; dns_rdata fuzz, 2026-10-17)
    EXPECT_FALSE(dns::record::parse("x. CAA \\# 6 00 03 61206278"));
    EXPECT_TRUE(dns::record::parse("x. CAA \\# 6 00 03 61626378"));
    // names with the bytes a master file gives a meaning to (a comment, a group, a
    // quote, the origin, a directive) are written escaped and read back the same
    // (a ';' was written bare and started a comment: dns_zone and dns_rdata fuzz, 2026-10-17)
    for (const char* owner : {"a\\;b.x.", "\\(c\\).x.", "\\@.x.", "\\$d.x.", "e\\\".x."}) {
        auto r = dns::record::parse(sgcl::string(std::string(owner) + " 300 CNAME " + owner));
        ASSERT_TRUE(r) << owner << ": " << str(r.error().message());
        auto line = r->to_string();
        auto again = dns::record::parse(line);
        ASSERT_TRUE(again) << str(line) << ": " << str(again.error().message());
        EXPECT_EQ(str(again->to_string()), str(line));
        EXPECT_EQ(str(again->data), str(r->data));
    }
    // RFC 6698's TLSA, RFC 4255's SSHFP, RFC 4034's DS
    EXPECT_EQ(canon("x. TLSA 3 1 1 d2abde240d7cd3ee6b4b28c54df034b9 7983a1d16e8a410e4561cb106618e971"), "3 1 1 D2ABDE240D7CD3EE6B4B28C54DF034B97983A1D16E8A410E4561CB106618E971");
    EXPECT_EQ(canon("x. SSHFP 4 2 123456789abcdef67890123456789abcdef67890123456789abcdef123456789"), "4 2 123456789ABCDEF67890123456789ABCDEF67890123456789ABCDEF123456789");
    EXPECT_EQ(canon("dskey.example.com. 86400 IN DS 60485 5 1 2BB183AF5F22588179A53B0A98631FAD1A292118"), "60485 5 1 2BB183AF5F22588179A53B0A98631FAD1A292118");
    EXPECT_EQ(canon("x. DS 60485 RSASHA1 1 2BB183AF5F22588179A53B0A98631FAD1A292118"), "60485 5 1 2BB183AF5F22588179A53B0A98631FAD1A292118");
    EXPECT_EQ(canon("x. DNSKEY 256 3 5 AQPSKmynfzW4kyBv015MUG2DeIQ3 Cbl+BBZH4b/0PY1kxkmvHjcZc8no kfzj31GajIQKY+5CptLr3buXA10h WqTkF7H6RfoRqXQeogmMHfpftf6z Mv1LyBUgia7za6ZEzOJBOztyvhjL 742iU/TpPSEDhm2SNKLijfUppn1U aNvv4w=="),
              "256 3 5 AQPSKmynfzW4kyBv015MUG2DeIQ3Cbl+BBZH4b/0PY1kxkmvHjcZc8nokfzj31GajIQKY+5CptLr3buXA10hWqTkF7H6RfoRqXQeogmMHfpftf6zMv1LyBUgia7za6ZEzOJBOztyvhjL742iU/TpPSEDhm2SNKLijfUppn1UaNvv4w==");
    // RFC 4034 §3.3's RRSIG, its times in both forms
    EXPECT_EQ(canon("host.example.com. 86400 IN RRSIG A 5 3 86400 20030322173103 ( 20030220173103 2642 example.com. oJB1W6WNGv+ldvQ3WDG0MQkg5IEhjRip8WTr PYGv07h108dUKGMeDPKijVCHX3DDKdfb+v6o B9wfuh3DTJXUAfI/M0zmO/zz8bW0Rznl8O3t GNazPwQKkRN20XPXV6nwwfoXmJQbsLNrLfkG J5D6fwFm8nN+6pBzeDQfsS3Ap3o= )"),
              "A 5 3 86400 20030322173103 20030220173103 2642 example.com. oJB1W6WNGv+ldvQ3WDG0MQkg5IEhjRip8WTrPYGv07h108dUKGMeDPKijVCHX3DDKdfb+v6oB9wfuh3DTJXUAfI/M0zmO/zz8bW0Rznl8O3tGNazPwQKkRN20XPXV6nwwfoXmJQbsLNrLfkGJ5D6fwFm8nN+6pBzeDQfsS3Ap3o=");
    // seconds since 1970: 1048000000 = 12129 days (2003-03-18) + 54400 s (15:06:40),
    // 1047000000 = 12118 days (2003-03-07) + 4800 s (01:20:00)
    EXPECT_EQ(canon("x. RRSIG A 13 2 300 1048000000 1047000000 1 x. AAAA"), "A 13 2 300 20030318150640 20030307012000 1 x. AAAA");
    // RFC 4034 §4.3's NSEC
    EXPECT_EQ(canon("alfa.example.com. 86400 IN NSEC host.example.com. A MX RRSIG NSEC TYPE1234"), "host.example.com. A MX RRSIG NSEC TYPE1234");
    // RFC 5155's NSEC3 and NSEC3PARAM
    EXPECT_EQ(canon("x. NSEC3 1 1 12 aabbccdd 2t7b4g4vsa5smi47k61mv5bv1a22bojr MX DNSKEY NS SOA NSEC3PARAM RRSIG"),
              "1 1 12 AABBCCDD 2T7B4G4VSA5SMI47K61MV5BV1A22BOJR NS SOA MX RRSIG DNSKEY NSEC3PARAM");
    EXPECT_EQ(canon("x. NSEC3PARAM 1 0 0 -"), "1 0 0 -");
    EXPECT_EQ(canon("x. NSEC3PARAM 1 0 12 aabbccdd"), "1 0 12 AABBCCDD");
    // RFC 7344, RFC 7929, RFC 7477, RFC 8976, RFC 7043, RFC 7553, RFC 4701, RFC 4398, RFC 4025
    EXPECT_EQ(canon("x. CDS 0 0 0 00"), "0 0 0 00");
    EXPECT_EQ(canon("x. CDNSKEY 0 3 0 AA=="), "0 3 0 AA==");
    EXPECT_EQ(canon("x. OPENPGPKEY AQID"), "AQID");
    EXPECT_EQ(canon("x. CSYNC 66 3 A NS AAAA"), "66 3 A NS AAAA");
    EXPECT_EQ(canon("x. ZONEMD 2018031900 1 1 FEBE3D4CE2EC2FFA4BA99D46CD69D6D29711E55217057BEE7EB1A7B641A47BA7FED2DD5B97AE499FAFA4F22C6BD647DE"),
              "2018031900 1 1 FEBE3D4CE2EC2FFA4BA99D46CD69D6D29711E55217057BEE7EB1A7B641A47BA7FED2DD5B97AE499FAFA4F22C6BD647DE");
    EXPECT_EQ(canon("x. EUI48 00-00-5e-00-53-2a"), "00-00-5e-00-53-2a");
    EXPECT_EQ(canon("x. EUI64 00-00-5E-EF-10-00-00-2A"), "00-00-5e-ef-10-00-00-2a");
    EXPECT_EQ(canon("x. URI 10 1 \"ftp://ftp1.example.com/public\""), "10 1 \"ftp://ftp1.example.com/public\"");
    EXPECT_EQ(canon("x. DHCID AAIBY2/AuCccgoJbsaxcQc9TUapptP69lOjxfNuVAA2kjEA="), "AAIBY2/AuCccgoJbsaxcQc9TUapptP69lOjxfNuVAA2kjEA=");
    EXPECT_EQ(canon("x. CERT PKIX 65535 RSASHA256 AQID"), "PKIX 65535 8 AQID");
    EXPECT_EQ(canon("x. IPSECKEY 10 1 2 192.0.2.38 AQNRU3mG7TVTO2BkR47usntb102uFJtugbo6BSGvgqt4AQ=="), "10 1 2 192.0.2.38 AQNRU3mG7TVTO2BkR47usntb102uFJtugbo6BSGvgqt4AQ==");
    EXPECT_EQ(canon("x. IPSECKEY 10 0 2 . AQNRU3mG7TVTO2BkR47usntb102uFJtugbo6BSGvgqt4AQ=="), "10 0 2 . AQNRU3mG7TVTO2BkR47usntb102uFJtugbo6BSGvgqt4AQ==");
    EXPECT_EQ(canon("x. IPSECKEY 10 2 2 2001:0DB8:0:8002::2000:1 AQNRU3mG7TVTO2BkR47usntb102uFJtugbo6BSGvgqt4AQ=="), "10 2 2 2001:db8:0:8002::2000:1 AQNRU3mG7TVTO2BkR47usntb102uFJtugbo6BSGvgqt4AQ==");
    EXPECT_EQ(canon("x. IPSECKEY 10 3 2 mygateway.example.com. AQNRU3mG7TVTO2BkR47usntb102uFJtugbo6BSGvgqt4AQ=="), "10 3 2 mygateway.example.com. AQNRU3mG7TVTO2BkR47usntb102uFJtugbo6BSGvgqt4AQ==");
    // SPF (99) read as TXT is
    EXPECT_EQ(canon("x. SPF \"v=spf1 -all\""), "\"v=spf1 -all\"");
}

TEST(DnsRecord_Tests, ServiceBindingsOfRfc9460AppendixD) {
    // D.1 AliasMode, D.2 ServiceMode
    EXPECT_EQ(wire_hex("example.com. HTTPS 0 foo.example.com."), "000003666f6f076578616d706c6503636f6d00");
    EXPECT_EQ(wire_hex("example.com. SVCB 1 ."), "000100");
    EXPECT_EQ(wire_hex("example.com. SVCB 16 foo.example.com. port=53"), "001003666f6f076578616d706c6503636f6d000003000200" "35");
    EXPECT_EQ(wire_hex("example.com. SVCB 1 foo.example.com. key667=hello"), "000103666f6f076578616d706c6503636f6d00029b000568656c6c6f");
    EXPECT_EQ(wire_hex("example.com. SVCB 1 foo.example.com. key667=\"hello\\210qoo\""), "000103666f6f076578616d706c6503636f6d00029b000968656c6c6fd271" "6f6f");
    EXPECT_EQ(wire_hex("example.com. SVCB 1 foo.example.com. ipv6hint=\"2001:db8::1,2001:db8::53:1\""),
              "000103666f6f076578616d706c6503636f6d000006002020010db800000000000000000000000120010db8000000000000000000530001");
    EXPECT_EQ(wire_hex("example.com. SVCB 16 foo.example.org. alpn=h2,h3-19 mandatory=ipv4hint,alpn ipv4hint=192.0.2.1"),
              "001003666f6f076578616d706c65036f726700000000040001000400010009026832" "05683" "32d3139000400" "04c0000201");   // RFC 9460 Appendix D.2: SvcPriority 00 10, then the target
    // D.3: a value-list with escaped commas: "f\\\\oo\\,bar,h2" is two ids, "f\oo,bar" and "h2"
    EXPECT_EQ(wire_hex("example.com. SVCB 16 foo.example.org. alpn=\"f\\\\\\\\oo\\\\,bar,h2\""), "001003666f6f076578616d706c65036f726700000100" "0c08665c6f6f2c62617202" "6832");
    // and written back so that it reads the same
    auto r = dns::record::parse(sgcl::string("example.com. SVCB 16 foo.example.org. alpn=\"f\\\\\\\\oo\\\\,bar,h2\""));
    ASSERT_TRUE(r);
    auto again = dns::record::parse(sgcl::string("example.com. SVCB " + str(r->data)));
    ASSERT_TRUE(again);
    EXPECT_EQ(str(again->data), str(r->data));
    // D.4: failures
    EXPECT_FALSE(dns::record::parse("example.com. SVCB 1 foo.example.com. key1=foo key1=bar"));      // a key twice
    EXPECT_FALSE(dns::record::parse("example.com. SVCB 1 foo.example.com. mandatory=mandatory"));    // mandatory lists itself
    EXPECT_FALSE(dns::record::parse("example.com. SVCB 1 foo.example.com. no-default-alpn=abc"));    // a value where none goes
    EXPECT_FALSE(dns::record::parse("example.com. SVCB 1 foo.example.com. port"));                   // no value where one must
}

TEST(DnsRecord_Tests, TheGenericFormOfAnyType) {
    EXPECT_EQ(canon("x. TYPE731 \\# 6 abcd ef 012345"), "\\# 6 ABCDEF012345");
    EXPECT_EQ(canon("x. TYPE62347 \\# 0"), "\\# 0");
    EXPECT_EQ(canon("x. A \\# 4 0A000001"), "10.0.0.1");   // a typed type given generic: read, written typed
    EXPECT_EQ(canon("x. CLASS1 TYPE1 \\# 4 0A000001"), "10.0.0.1");
    EXPECT_TRUE(canon("x. A \\# 3 0A0000").starts_with("ERROR"));   // does not fit an A
    EXPECT_TRUE(canon("x. TYPE5 \\# 2 abcd").starts_with("ERROR"));   // no CNAME: no name
    EXPECT_TRUE(canon("x. TYPE999 \\# 2 abcdef").starts_with("ERROR"));   // the length says 2
    EXPECT_EQ(str(to_string(dns::type(65280))), "TYPE65280");
    EXPECT_EQ(str(to_string(dns::type::nsec3param)), "NSEC3PARAM");
    EXPECT_EQ(str(to_string(dns::nxdomain)), "NXDOMAIN");
    EXPECT_EQ(str(to_string(dns::drop)), "DROP");
    EXPECT_EQ(str(to_string(dns::rcode(11))), "RCODE11");
    EXPECT_EQ(str(to_string(dns::transport::https)), "https");
}

// The type mnemonics both ways (DESIGN 926: a word's type found by a binary
// search of the mnemonics sorted when the library is compiled, where it was a
// scan of them). Known answers from IANA's registry of RR types (and RFC 3597
// §5's TYPEnnn); then the search held equal to a scan of the library's list,
// the test's own (the form it replaced), over every mnemonic in upper, lower
// and mixed case, each with a character changed, added or taken off, and
// every word of one to three characters of the mnemonics' alphabet
TEST(DnsRecord_Tests, EveryTypeNameBothWays) {
    const std::pair<const char*, uint16_t> iana[] = {{"A", 1}, {"NS", 2}, {"CNAME", 5}, {"SOA", 6}, {"PTR", 12}, {"MX", 15}, {"TXT", 16},
                                                     {"AAAA", 28}, {"LOC", 29}, {"SRV", 33}, {"NAPTR", 35}, {"DNAME", 39}, {"DS", 43},
                                                     {"SSHFP", 44}, {"RRSIG", 46}, {"NSEC", 47}, {"DNSKEY", 48}, {"NSEC3", 50},
                                                     {"NSEC3PARAM", 51}, {"TLSA", 52}, {"SMIMEA", 53}, {"CDS", 59}, {"ZONEMD", 63},
                                                     {"SVCB", 64}, {"HTTPS", 65}, {"NSAP-PTR", 23}, {"URI", 256}, {"CAA", 257}};
    for (const auto& [name, type] : iana) {
        EXPECT_EQ(nd::dns_type_from_text(name), sgcl::optional<uint16_t>(type)) << name;
        EXPECT_EQ(nd::dns_type_text(type), name);
    }
    EXPECT_EQ(nd::dns_type_from_text("TYPE123"), sgcl::optional<uint16_t>(123));   // RFC 3597 §5
    EXPECT_EQ(nd::dns_type_from_text("type65535"), sgcl::optional<uint16_t>(65535));
    EXPECT_EQ(nd::dns_type_from_text("TYPE1"), sgcl::optional<uint16_t>(1));
    EXPECT_EQ(nd::dns_type_text(123), "TYPE123");
    for (const char* bad : {"", "TYPE", "TYPE65536", "TYPE-1", "TYPEx", "WHAT", "AA", "NSEC4", "NSEC3PARAMS", "NSEC3PARA", "CNAME ", " A"}) {
        EXPECT_EQ(nd::dns_type_from_text(bad), sgcl::nullopt) << bad;
    }
    EXPECT_EQ(nd::dns_type_from_text(std::string_view("A\0", 2)), sgcl::nullopt);
    EXPECT_EQ(nd::dns_type_from_text(std::string_view("\xc1", 1)), sgcl::nullopt);   // 'A' | 0x80: no case folding beyond ASCII
    auto scan = [](std::string_view s) -> sgcl::optional<uint16_t> {
        for (const auto& t : nd::DnsTypeNames) {
            if (nd::dns_ascii_iequal(s, t.name)) {
                return t.type;
            }
        }
        return sgcl::nullopt;
    };
    auto same = [&](const std::string& w) {
        if (w.size() > 4 && nd::dns_ascii_iequal(std::string_view(w).substr(0, 4), "TYPE")) {
            return true;   // TYPEnnn, read apart from the list
        }
        return nd::dns_type_from_text(w) == scan(w);
    };
    size_t words = 0, mismatches = 0;
    for (const auto& t : nd::DnsTypeNames) {
        std::string upper = t.name, lower = upper, mixed = upper;
        for (size_t i = 0; i < upper.size(); ++i) {
            lower[i] = char(std::tolower(uint8_t(upper[i])));
            mixed[i] = i % 2 ? lower[i] : upper[i];
        }
        EXPECT_EQ(nd::dns_type_text(t.type), upper);
        for (const std::string& w : {upper, lower, mixed, upper + "X", upper.substr(1), upper.substr(0, upper.size() - 1), "X" + upper}) {
            ++words;
            mismatches += !same(w);
            EXPECT_TRUE(same(w)) << w;
        }
        for (size_t i = 0; i < upper.size(); ++i) {
            std::string w = upper;
            w[i] = w[i] == 'Z' ? 'Y' : char(w[i] + 1);
            ++words;
            mismatches += !same(w);
        }
    }
    const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-";
    std::string w;
    for (size_t n = 1; n <= 3; ++n) {
        std::vector<size_t> at(n, 0);
        for (;;) {
            w.resize(n);
            for (size_t i = 0; i < n; ++i) {
                w[i] = alphabet[at[i]];
            }
            ++words;
            mismatches += !same(w);
            size_t i = 0;
            while (i < n && ++at[i] == alphabet.size()) {
                at[i++] = 0;
            }
            if (i == n) {
                break;
            }
        }
    }
    EXPECT_EQ(mismatches, 0u) << words << " words";
    EXPECT_GT(words, 63u * 63 * 63);
}

TEST(DnsRecord_Tests, ErrorsSayWhy) {
    auto e = dns::record::parse("x. MX mx.");
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), net::errc::malformed_zone);
    for (const char* bad : {"", "   ", "x. WHAT 1", "x. A 256.0.0.1", "x. A", "x. AAAA 1.2.3.4", "x. MX 70000 mx.", "x. TXT \"open",
                            "x. 60 60 A 192.0.2.1", "x. CH A 192.0.2.1", "x. OPT 0", "x. AXFR", "x. LOC 91 N 0 E 0m", "x. CAA 0 is-sue \"a\"",
                            "x. EUI48 00-00-5e-00-53", "x. SOA a. b. 1 2 3 4", "x. NSEC3 1 0 0 - !!! A", "x. TXT " "\"" "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa" "\"",
                            "x. A 192.0.2.1\ny. A 192.0.2.2", "$TTL 60"}) {
        EXPECT_FALSE(dns::record::parse(sgcl::string(bad))) << bad;
    }
    // a label of 63 bytes is a name, 64 is not; 255 bytes of wire at most
    std::string l63(63, 'a'), l64(64, 'a');
    EXPECT_TRUE(dns::record::parse(sgcl::string(l63 + ". A 192.0.2.1")));
    EXPECT_FALSE(dns::record::parse(sgcl::string(l64 + ". A 192.0.2.1")));
    std::string n253 = l63 + "." + l63 + "." + l63 + "." + std::string(61, 'b') + ".";
    EXPECT_TRUE(dns::record::parse(sgcl::string(n253 + " A 192.0.2.1")));
    EXPECT_FALSE(dns::record::parse(sgcl::string("c" + n253 + " A 192.0.2.1")));
}

TEST(DnsRecord_Tests, NSEC3HashesAgainstPython) {
    std::string python = which({"/usr/bin/python3", "/opt/homebrew/bin/python3"});
    if (python.empty()) {
        GTEST_SKIP() << "no python3";
    }
    // RFC 5155 §5: H(H(...H(owner | salt)...) | salt), base32hex; computed apart by hashlib
    const char* script =
        "import hashlib,base64,sys\n"
        "def w(n):\n"
        "  out=b''\n"
        "  for l in n.rstrip('.').split('.'):\n"
        "    out+=bytes([len(l)])+l.lower().encode()\n"
        "  return out+b'\\0'\n"
        "for n in sys.argv[1:]:\n"
        "  s=bytes.fromhex('aabbccdd'); h=hashlib.sha1(w(n)+s).digest()\n"
        "  for i in range(12): h=hashlib.sha1(h+s).digest()\n"
        "  t=bytes.maketrans(b'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567',b'0123456789ABCDEFGHIJKLMNOPQRSTUV')\n"   // base32hex by b32encode: Python before 3.10 (Xcode's) has no b32hexencode
        "  print(base64.b32encode(h).translate(t).decode().lower())\n";
    std::vector<std::string> names = {"example.", "a.example.", "ns1.example.", "*.w.example.", "x.y.w.example.", "XX.Example."};
    sgcl::vector<sgcl::string> args;
    args.push_back(sgcl::string("-c"));
    args.push_back(sgcl::string(script));
    for (auto& n : names) {
        args.push_back(sgcl::string(n));
    }
    io::command c = test_helpers::capped(test_helpers::QueryCap, python, args);   // a run the cap ended fails the test
    auto out = test_helpers::output_of(c);
    ASSERT_TRUE(out);
    auto expected = lines(str(*out));
    ASSERT_EQ(expected.size(), names.size());
    for (size_t i = 0; i < names.size(); ++i) {
        nd::DnsName n;
        ASSERT_TRUE(nd::dns_name_from_text(names[i], n));
        uint8_t salt[4] = {0xaa, 0xbb, 0xcc, 0xdd};
        uint8_t h[20];
        nd::dns_nsec3_hash(n, salt, 4, 12, h);
        std::string mine;
        nd::dns_base32hex_encode(h, 20, mine, false);
        EXPECT_EQ(mine, expected[i]) << names[i];
    }
    EXPECT_EQ(expected[0], "0p9mhaveqvm6t7vbl5lop2u3t2rp3tom");   // RFC 5155 Appendix A's "example"
}
