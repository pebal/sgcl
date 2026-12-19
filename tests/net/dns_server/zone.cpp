//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns::zone: master files (every directive, owners left out, units,
// parentheses, escapes, $INCLUDE and $GENERATE), the checks a zone is made
// with, the records' order and their master file read back the same, the
// versions apply makes.
#include <tests/net/dns_server/name_server_common.h>
#include <tests/common/small_stack.h>

#include <cctype>
#include <cstring>
#include <fstream>
#include <set>

using namespace ns_test;

namespace {
    std::vector<std::string> record_lines(const dns::zone& z) {
        std::vector<std::string> out;
        for (auto& r : z.records()) {
            out.push_back(str(r.to_string()));
        }
        return out;
    }

    std::filesystem::path temp_dir(const char* name) {
        auto d = std::filesystem::temp_directory_path() / (std::string("sgcl_dns_zone_") + name + "_" + std::to_string(::getpid()));
        std::filesystem::create_directories(d);
        return d;
    }
}

TEST(DnsZone_Tests, AMasterFileWhole) {
    auto z = dns::zone::parse(R"(
; a comment
$ORIGIN example.test.
$TTL 1h
@       IN SOA ns1 hostmaster (
                2026100901 ; serial
                3600 600 86400
                300 )
        NS      ns1
        NS      ns2.other.test.
        MX      10 mail
ns1     A       192.0.2.1
mail    300 IN  A 192.0.2.2
        IN 60   AAAA 2001:db8::2
www     CNAME   @
txt     TXT     "quoted ; not a comment" unquoted "esc\"aped" \065
a\.b    A       192.0.2.3
)");
    ASSERT_TRUE(z) << str(z.error().message());
    EXPECT_EQ(str(z->origin()), "example.test.");
    EXPECT_EQ(z->serial(), 2026100901u);
    EXPECT_EQ(z->size(), 10u);
    auto mail = z->find("mail", dns::type::aaaa);
    ASSERT_EQ(mail.size(), 1u);
    EXPECT_EQ(mail[0].ttl, 60u);
    EXPECT_EQ(str(mail[0].name), "mail.example.test.");
    EXPECT_EQ(z->find("mail.example.test.", dns::type::a)[0].ttl, 300u);
    EXPECT_EQ(z->find("ns1", dns::type::a)[0].ttl, 3600u);   // $TTL
    EXPECT_EQ(str(z->find("www", dns::type::cname)[0].data), "example.test.");
    EXPECT_EQ(str(z->find("txt", dns::type::txt)[0].data), "\"quoted ; not a comment\" \"unquoted\" \"esc\\\"aped\" \"A\"");
    EXPECT_EQ(z->find("a\\.b", dns::type::a).size(), 1u);
    EXPECT_TRUE(z->find("nothing", dns::type::a).empty());
    // its master file reads back as the same records
    auto again = dns::zone::parse(z->to_string());
    ASSERT_TRUE(again) << str(again.error().message());
    EXPECT_EQ(record_lines(*again), record_lines(*z));
}

TEST(DnsZone_Tests, CanonicalOrder) {
    // RFC 4034 §6.1's example of canonical order
    auto z = dns::zone("example.", {rr("example. 60 A 192.0.2.1"), rr("a.example. 60 A 192.0.2.1"), rr("yljkjljk.a.example. 60 A 192.0.2.1"),
                                    rr("Z.a.example. 60 A 192.0.2.1"), rr("zABC.a.EXAMPLE. 60 A 192.0.2.1"), rr("z.example. 60 A 192.0.2.1"),
                                    rr("\\001.z.example. 60 A 192.0.2.1"), rr("*.z.example. 60 A 192.0.2.1"), rr("\\200.z.example. 60 A 192.0.2.1")});
    std::vector<std::string> owners;
    for (auto& r : z.records()) {
        if (r.type == dns::type::a) {
            owners.push_back(str(r.name));
        }
    }
    std::vector<std::string> expected = {"example.", "a.example.", "yljkjljk.a.example.", "Z.a.example.", "zABC.a.EXAMPLE.", "z.example.",
                                         "\\001.z.example.", "*.z.example.", "\\200.z.example."};
    EXPECT_EQ(owners, expected);
}

TEST(DnsZone_Tests, TheDefaultSOAAndTheTTLRules) {
    auto z = dns::zone("home.arpa.", {{.name = "nas", .type = dns::type::a, .ttl = 60, .data = "192.168.1.20"}});
    auto soa = z.find("home.arpa.", dns::type::soa);
    ASSERT_EQ(soa.size(), 1u);
    EXPECT_EQ(str(soa[0].data), "home.arpa. hostmaster.home.arpa. 1 3600 600 86400 3600");
    EXPECT_EQ(z.serial(), 1u);
    // an RRset's records of different TTLs: the lowest (RFC 2181 §5.2); duplicates once
    auto t = dns::zone("x.", {rr("a.x. 300 A 192.0.2.1"), rr("a.x. 60 A 192.0.2.2"), rr("a.x. 60 A 192.0.2.2")});
    auto a = t.find("a.x.", dns::type::a);
    ASSERT_EQ(a.size(), 2u);
    EXPECT_EQ(a[0].ttl, 60u);
    EXPECT_EQ(a[1].ttl, 60u);
    // a file without $TTL: the SOA's MINIMUM for the SOA, then the previous record's
    auto m = dns::zone::parse("$ORIGIN y.\n@ SOA ns. h. 1 2 3 4 77\nns A 192.0.2.9\n");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->find("ns", dns::type::a)[0].ttl, 77u);
    // without an origin: the first owner, absolute
    auto f = dns::zone::parse("first.test. 60 SOA ns. h. 1 2 3 4 5\nwww 60 A 192.0.2.1\n");
    ASSERT_TRUE(f);
    EXPECT_EQ(str(f->origin()), "first.test.");
    EXPECT_EQ(f->find("www.first.test.", dns::type::a).size(), 1u);
}

TEST(DnsZone_Tests, TheChecksOfAZone) {
    auto fails = [](const char* text) {
        auto z = dns::zone::parse(sgcl::string(text));
        return z ? std::string() : str(z.error().message());
    };
    EXPECT_NE(fails("$ORIGIN x.\n@ SOA a. b. 1 2 3 4 5\nother.y. A 192.0.2.1\n"), "");                 // out of the zone
    EXPECT_NE(fails("$ORIGIN x.\n@ SOA a. b. 1 2 3 4 5\n@ SOA a. b. 2 2 3 4 5\n"), "");                // a second SOA
    EXPECT_NE(fails("$ORIGIN x.\n@ SOA a. b. 1 2 3 4 5\nw SOA a. b. 1 2 3 4 5\n"), "");                // an SOA below the apex
    EXPECT_NE(fails("$ORIGIN x.\n@ SOA a. b. 1 2 3 4 5\nw CNAME a.\nw A 192.0.2.1\n"), "");            // CNAME and other data
    EXPECT_NE(fails("$ORIGIN x.\n@ SOA a. b. 1 2 3 4 5\n@ CNAME a.\n"), "");                           // a CNAME at the apex
    EXPECT_NE(fails("$ORIGIN x.\n@ SOA a. b. 1 2 3 4 5\nd DNAME y.\nu.d A 192.0.2.1\n"), "");          // under a DNAME
    EXPECT_NE(fails("$ORIGIN x.\n@ SOA a. b. 1 2 3 4 5\nsub NS ns.sub\nsub MX 1 m.\n"), "");           // MX at a delegation
    EXPECT_NE(fails("$ORIGIN x.\n@ SOA a. b. 1 2 3 4 5\nsub NS ns.sub\nw.sub TXT \"x\"\n"), "");        // not glue under a cut
    EXPECT_EQ(fails("$ORIGIN x.\n@ SOA a. b. 1 2 3 4 5\nsub NS ns.sub\nns.sub A 192.0.2.1\n"), "");    // glue
    EXPECT_NE(fails("$ORIGIN x.\n@ SOA a. b. 1 2 3 4 5\nw A 192.0.2.1 ( \n"), "");                     // an open parenthesis
    EXPECT_NE(fails("$ORIGIN x.\n@ SOA a. b. 1 2 3 4 5\n) w A 192.0.2.1\n"), "");
    EXPECT_NE(fails("$ORIGIN x.\n@ SOA a. b. 1 2 3 4 5\n$INCLUDE other.zone\n"), "");                  // $INCLUDE in a text
    EXPECT_NE(fails("$ORIGIN x.\n@ SOA a. b. 1 2 3 4 5\n$WHAT\n"), "");
    EXPECT_NE(fails("www A 192.0.2.1\n"), "");                                                          // relative without an origin
    EXPECT_NE(fails("  A 192.0.2.1\n"), "");                                                            // no owner at all
    // the line and the reason in the message
    std::string m = fails("$ORIGIN x.\n@ SOA a. b. 1 2 3 4 5\n\nw MX mx.\n");
    EXPECT_NE(m.find("line 4"), std::string::npos) << m;
    EXPECT_NE(m.find("MX"), std::string::npos) << m;
    // the constructor throws for a bad record, naming it
    EXPECT_THROW(dns::zone("x.", {{.name = "a", .type = dns::type::a, .data = "nope"}}), std::invalid_argument);
    try {
        dns::zone("x.", {rr("a.x. A 192.0.2.1"), {.name = "b", .type = dns::type::mx, .data = "1"}});
    } catch (const std::invalid_argument& e) {
        EXPECT_NE(std::string(e.what()).find("record 1"), std::string::npos) << e.what();
    }
}

TEST(DnsZone_Tests, EmptyNonTerminalsExist) {
    auto z = dns::zone("x.", {rr("a.b.c.x. 60 A 192.0.2.1")});
    // b.c.x. and c.x. are names with nothing but names under them (RFC 8020): no records, but there
    EXPECT_TRUE(z.find("b.c.x.", dns::type::a).empty());
    EXPECT_EQ(z.size(), 2u);   // the SOA and the A
}

// A version's nodes (DESIGN 921): the build sorts the records by a key of
// canonical order made once a record (the labels below the origin from the
// right, compared as bytes) and makes the empty non-terminals from the sorted
// names, each a range of the name below it that made it. The nodes against
// the definitions: in RFC 4034 §6.1's order as dns_name_compare has it (label
// by label from the right, lowercased, a shorter label first: "a" before
// "a\000" before "ab", "\000" before "\001"), exactly the owners and every
// ancestor of theirs under the origin (a set of the test's own), an empty
// non-terminal's bytes, case and all, the end of the next name's in order (the
// first name below it, which made it), and the version's names the owners'
// bytes alone
TEST(DnsZone_Tests, TheNodesAreTheOwnersAndTheirAncestorsInCanonicalOrder) {
    const char* owners[] = {"Z.a.example.", "ab.b.example.", "\\001.b.example.", "a\\000.b.example.", "a.b.example.", "\\000.b.example.",
                            "x.y.Deep.c.example.", "q.Y.deep.c.example.", "c.example.", "B.example.", "*.z.example.", "\\200.z.example.",
                            "m.n.o.p.z.example.", "M.N.example.", "n.example."};
    sgcl::vector<dns::record> records;
    for (const char* o : owners) {
        records.push_back(rr((std::string(o) + " 60 A 192.0.2.1").c_str()));
    }
    dns::zone z("example.", records);
    const nd::ZoneData& d = *nd::ZoneAccess::data(z);
    // the expected names: the owners, their ancestors down to the origin, the origin
    nd::DnsName origin;
    ASSERT_TRUE(nd::dns_name_from_text("example.", origin));
    auto before = [](const nd::DnsName& a, const nd::DnsName& b) { return nd::dns_name_compare(a, b) < 0; };
    std::set<nd::DnsName, decltype(before)> expected(before);
    expected.insert(origin);
    for (const char* o : owners) {
        nd::DnsName n, parent;
        ASSERT_TRUE(nd::dns_name_from_text(o, n)) << o;
        for (; !(n == origin); n = parent) {
            expected.insert(n);
            ASSERT_TRUE(nd::dns_name_parent(n, parent));
        }
    }
    ASSERT_EQ(d.nodes.size(), expected.size());
    size_t k = 0, owned = 0;
    for (const auto& want : expected) {
        const nd::DnsName got = d.name(d.nodes[k]);
        EXPECT_TRUE(got == want) << "node " << k << ": " << str(nd::dns_name_string(got)) << ", expected " << str(nd::dns_name_string(want));
        EXPECT_EQ(d.nodes[k].apex, k == 0) << k;
        if (d.nodes[k].empty()) {
            ASSERT_LT(k + 1, d.nodes.size());
            const nd::DnsName next = d.name(d.nodes[k + 1]);   // the name below it that made it, or a deeper empty non-terminal of that name
            ASSERT_TRUE(nd::dns_name_under(next, got));
            EXPECT_EQ(std::memcmp(next.bytes + next.size - got.size, got.bytes, got.size), 0) << "the case of " << str(nd::dns_name_string(got));
        } else {
            owned += got.size;
        }
        ++k;
    }
    EXPECT_EQ(d.names.size(), owned);   // an empty non-terminal adds no bytes
    // b.example.'s names as RFC 4034 §6.1 orders them, by hand
    std::vector<std::string> b;
    for (const auto& n : d.nodes) {
        const nd::DnsName name = d.name(n);
        nd::DnsName parent, b_example;
        nd::dns_name_from_text("b.example.", b_example);
        if (nd::dns_name_parent(name, parent) && parent == b_example) {
            b.push_back(str(nd::dns_name_string(name)));
        }
    }
    EXPECT_EQ(b, (std::vector<std::string>{"\\000.b.example.", "\\001.b.example.", "a.b.example.", "a\\000.b.example.", "ab.b.example."}));
    // the empty non-terminals answer NODATA, a name in another case is found
    EXPECT_TRUE(z.find("y.deep.c.example.", dns::type::a).empty());
    EXPECT_EQ(z.find("X.Y.DEEP.C.EXAMPLE.", dns::type::a).size(), 1u);
    EXPECT_EQ(z.find("m.n.example.", dns::type::a).size(), 1u);
    EXPECT_EQ(z.size(), std::size(owners) + 1);   // the SOA a zone of none is given
}

// The build on a thread of 128 KB of stack (RULES §5, small stack): 64 deep
// names under the origin x. (125 labels below it, 254 bytes a name, 251 of
// them below the origin; the most under x. is 126 labels of one character),
// the label that tells them apart the one next to the origin, so each name's
// 124 ancestors are empty non-terminals of its own (7 936 in all), built,
// written, found and listed; the build keeps a name's label starts (up to
// 128) and no recursion. The results back as plain data (pitfall 11)
TEST(DnsZone_Tests, DeepNamesOnASmallStack) {
    std::string text = "$ORIGIN x.\n@ 60 SOA ns h 1 2 3 4 5\n";
    for (int i = 0; i < 64; ++i) {
        for (int k = 0; k < 124; ++k) {
            text += "a.";
        }
        text += char('a' + i % 26);
        text += char('a' + i / 26);
        text += " 60 A 192.0.2.1\n";
    }
    size_t records = 0, listed = 0, found = 0, text_size = 0;
    small_stack::on_stack([&] {
        auto z = dns::zone::parse(sgcl::string(text));
        if (!z) {
            return;
        }
        records = z->size();
        listed = z->records().size();
        text_size = z->to_string().size();
        std::string name;
        for (int k = 0; k < 124; ++k) {
            name += "a.";
        }
        found = z->find(sgcl::string(name + "ba"), dns::type::a).size() + z->find(sgcl::string(name.substr(100) + "ba"), dns::type::a).size();   // an empty non-terminal: NODATA
    }, 128 * 1024 * small_stack::SanitizerFactor);
    EXPECT_EQ(records, 65u);
    EXPECT_EQ(listed, 65u);
    EXPECT_GT(text_size, 64u * 252);
    EXPECT_EQ(found, 1u);   // the name's record, none at the empty non-terminal
}

// A name keeps the bytes and case of its first record in the text, whatever
// the order of types the build sorts by (DESIGN 921): "Foo" MX before "foo"
// A writes Foo for both (relative to $ORIGIN t., the second record's owner
// blank: DESIGN 926), and the reverse foo; at an apex the text gives no SOA for, the case of its first record
// there, not the origin's
TEST(DnsZone_Tests, ANameKeepsTheCaseOfItsFirstRecord) {
    auto has = [](const sgcl::string& text, std::string_view line) { return std::string_view(text.data(), text.size()).find(line) != std::string_view::npos; };
    auto mx_first = dns::zone::parse(sgcl::string("$ORIGIN t.\n@ 60 SOA ns h 1 2 3 4 5\nFoo 60 MX 10 x\nfoo 60 A 192.0.2.1\n"));
    ASSERT_TRUE(mx_first) << str(mx_first.error().message());
    const sgcl::string a = mx_first->to_string();
    EXPECT_TRUE(has(a, "\nFoo\t60\tIN\tA\t192.0.2.1\n\t60\tIN\tMX\t10 x\n")) << str(a);
    EXPECT_FALSE(has(a, "\nfoo\t")) << str(a);
    auto a_first = dns::zone::parse(sgcl::string("$ORIGIN t.\n@ 60 SOA ns h 1 2 3 4 5\nfoo 60 A 192.0.2.1\nFoo 60 MX 10 x\n"));
    ASSERT_TRUE(a_first);
    const sgcl::string b = a_first->to_string();
    EXPECT_TRUE(has(b, "\nfoo\t60\tIN\tA\t192.0.2.1\n\t60\tIN\tMX\t10 x\n")) << str(b);
    EXPECT_FALSE(has(b, "\nFoo\t")) << str(b);
    auto no_soa = dns::zone::parse(sgcl::string("$ORIGIN T.\nt. 60 NS ns.T.\n"));
    ASSERT_TRUE(no_soa);
    const sgcl::string c = no_soa->to_string();
    EXPECT_TRUE(has(c, "$ORIGIN t.\n")) << str(c);
    EXPECT_FALSE(has(c, "\nT.\t")) << str(c);
    EXPECT_EQ(dns::zone::parse(c)->to_string(), c);   // the text a fixed point
}

TEST(DnsZone_Tests, IncludeAndGenerate) {
    auto d = temp_dir("include");
    {
        std::ofstream(d / "main.zone") << "$ORIGIN inc.test.\n@ SOA ns h 1 2 3 4 5\n$INCLUDE sub/hosts.zone hosts\nafter A 192.0.2.99\n";
        std::filesystem::create_directories(d / "sub");
        std::ofstream(d / "sub/hosts.zone") << "one A 192.0.2.1\n$INCLUDE more.zone\n";
        std::ofstream(d / "sub/more.zone") << "two A 192.0.2.2\n";
    }
    auto z = dns::zone::load(sgcl::string((d / "main.zone").string()));
    ASSERT_TRUE(z) << str(z.error().message());
    EXPECT_EQ(z->find("one.hosts.inc.test.", dns::type::a).size(), 1u);
    EXPECT_EQ(z->find("two.hosts.inc.test.", dns::type::a).size(), 1u);
    EXPECT_EQ(z->find("after.inc.test.", dns::type::a).size(), 1u);   // the origin restored after the file
    auto async_z = dns::zone::async_load(sgcl::string((d / "main.zone").string())).wait();
    ASSERT_TRUE(async_z);
    EXPECT_EQ(async_z->size(), z->size());
    // a missing file, a loop of $INCLUDEs
    EXPECT_FALSE(dns::zone::load(sgcl::string((d / "none.zone").string())));
    std::ofstream(d / "loop.zone") << "$ORIGIN l.test.\n@ SOA ns h 1 2 3 4 5\n$INCLUDE loop.zone\n";
    EXPECT_FALSE(dns::zone::load(sgcl::string((d / "loop.zone").string())));
    // a fan of $INCLUDEs: 4 lines a file, 8 files deep, 4 + 16 + ... + 4^7 = 21844 reads
    // in all; refused past 1024 (it read them all before, the last file 16384 times)
    std::ofstream(d / "fan.zone") << "$ORIGIN fan.test.\n@ SOA ns h 1 2 3 4 5\n$INCLUDE f0.zone\n";
    for (int i = 0; i < 7; ++i) {
        std::ofstream f(d / ("f" + std::to_string(i) + ".zone"));
        for (int k = 0; k < 4; ++k) {
            f << "$INCLUDE f" << (i + 1) << ".zone\n";
        }
    }
    std::ofstream(d / "f7.zone") << "x A 192.0.2.1\n";
    auto fan = dns::zone::load(sgcl::string((d / "fan.zone").string()));
    ASSERT_FALSE(fan);
    EXPECT_NE(str(fan.error().message()).find("more than 1024 $INCLUDEs"), std::string::npos) << str(fan.error().message());
    std::filesystem::remove_all(d);

    // BIND's $GENERATE: the range, the step, ${offset,width,base}
    auto g = dns::zone::parse(R"($ORIGIN 2.0.192.in-addr.arpa.
@ SOA ns.example. h.example. 1 2 3 4 5
$GENERATE 1-4 $ PTR host$.example.
$GENERATE 10-20/5 h${0,3,d} A 192.0.2.$
$GENERATE 255-255 x${-250,2,x} TXT "\$"
)");
    ASSERT_TRUE(g) << str(g.error().message());
    EXPECT_EQ(str(g->find("3", dns::type::ptr)[0].data), "host3.example.");
    EXPECT_EQ(g->find("h010", dns::type::a).size(), 1u);
    EXPECT_EQ(g->find("h015", dns::type::a).size(), 1u);
    EXPECT_EQ(g->find("h020", dns::type::a).size(), 1u);
    EXPECT_EQ(g->find("h011", dns::type::a).size(), 0u);
    EXPECT_EQ(g->find("x05", dns::type::txt).size(), 1u);
    EXPECT_FALSE(dns::zone::parse("$ORIGIN g.\n@ SOA a. b. 1 2 3 4 5\n$GENERATE 1-100000 h$ A 192.0.2.1\n"));   // past 65536
}

// $GENERATE's cap: 65536 records in a file and its $INCLUDEs together by
// default (BIND's), however many lines; zone::options lowers it for a text
// from outside, each line of 30 bytes making some 50 MB at a build's peak else
TEST(DnsZone_Tests, GenerateCap) {
    const std::string head = "$ORIGIN g.\n@ SOA a. b. 1 2 3 4 5\n";
    auto all = dns::zone::parse(sgcl::string(head + "$GENERATE 0-65535 h$ A 192.0.2.1\n"));   // a /16's PTRs
    ASSERT_TRUE(all) << str(all.error().message());
    EXPECT_EQ(all->size(), 65537u);   // and the SOA
    auto over = dns::zone::parse(sgcl::string(head + "$GENERATE 0-65536 h$ A 192.0.2.1\n"));
    ASSERT_FALSE(over);
    EXPECT_NE(str(over.error().message()).find("at most 65536 records"), std::string::npos) << str(over.error().message());
    // in all: 65536 in two lines, one more on a third
    EXPECT_TRUE(dns::zone::parse(sgcl::string(head + "$GENERATE 1-40000 h$ A 192.0.2.1\n$GENERATE 1-25536 k$ A 192.0.2.1\n")));
    auto two = dns::zone::parse(sgcl::string(head + "$GENERATE 1-40000 h$ A 192.0.2.1\n$GENERATE 1-25536 k$ A 192.0.2.1\n$GENERATE 7-7 m$ A 192.0.2.1\n"));
    ASSERT_FALSE(two);
    EXPECT_NE(str(two.error().message()).find("line 5"), std::string::npos) << str(two.error().message());
    // the option lowers it: 100 accepted, 101 refused, in one line or in all
    dns::zone::options small{.max_generated = 100};
    auto hundred = dns::zone::parse(sgcl::string(head + "$GENERATE 1-100 h$ A 192.0.2.1\n"), "", small);
    ASSERT_TRUE(hundred) << str(hundred.error().message());
    EXPECT_EQ(hundred->size(), 101u);
    auto more = dns::zone::parse(sgcl::string(head + "$GENERATE 1-101 h$ A 192.0.2.1\n"), "", small);
    ASSERT_FALSE(more);
    EXPECT_NE(str(more.error().message()).find("at most 100 records"), std::string::npos) << str(more.error().message());
    EXPECT_FALSE(dns::zone::parse(sgcl::string(head + "$GENERATE 1-60 h$ A 192.0.2.1\n$GENERATE 1-41 k$ A 192.0.2.1\n"), "", small));
    EXPECT_FALSE(dns::zone::parse(sgcl::string(head + "$GENERATE 1-1 h$ A 192.0.2.1\n"), "", {.max_generated = 0}));
    // and through load and async_load, across an $INCLUDE
    auto d = temp_dir("generate");
    std::ofstream(d / "gen.zone") << head << "$GENERATE 1-60 h$ A 192.0.2.1\n$INCLUDE more.inc\n";
    std::ofstream(d / "more.inc") << "$GENERATE 1-41 k$ A 192.0.2.1\n";
    sgcl::string path((d / "gen.zone").string());
    EXPECT_TRUE(dns::zone::load(path));
    auto loaded = dns::zone::load(path, "", small);
    ASSERT_FALSE(loaded);
    EXPECT_NE(str(loaded.error().message()).find("more than 100 records"), std::string::npos) << str(loaded.error().message());
    EXPECT_FALSE(dns::zone::async_load(path, "", small).wait());
    EXPECT_TRUE(dns::zone::async_load(path, "", {.max_generated = 101}).wait());
    std::filesystem::remove_all(d);
}

// $GENERATE's cap counts the names a record makes above its owner too, each
// new ancestor one (DESIGN 920): the zone's build gives each a node of about
// 800 B at its peak, and a deep owner whose varying label stands next to the
// origin makes all of its ancestors new in every record, which nothing of the
// line's length bounds. Here a.b.c.x<v>.g. makes three (x<v>.g., c.x<v>.g.,
// b.c.x<v>.g.) and x<v>.a.b.c.g. three for its line's first record alone. On the
// base (89c774d75) the deep line below, 1000 records of 119 labels (339 B
// of text with an SOA), was a zone whose parse peaked at 115.5 MB of plain
// memory (117 KB a record; at the default 65536, 6.5 to 7.7 GB); here it is
// refused at its 547th record, a peak of 484 KB
TEST(DnsZone_Tests, GenerateCapCountsTheNamesAboveTheOwners) {
    const std::string head = "$ORIGIN g.\n@ SOA a. b. 1 2 3 4 5\n";
    auto top = [&](size_t cap) { return dns::zone::parse(sgcl::string(head + "$GENERATE 1-100 a.b.c.x$ A 192.0.2.1\n"), "", {.max_generated = cap}); };
    auto at = top(400);   // 100 records, 300 names above them
    ASSERT_TRUE(at) << str(at.error().message());
    EXPECT_EQ(at->size(), 101u);
    auto past = top(399);
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), net::errc::malformed_zone);
    EXPECT_NE(str(past.error().message()).find("more than 399 records and names above their owners"), std::string::npos) << str(past.error().message());
    // the ancestors a line's records share count once a line, the origin's
    // (in any case of its letters) never
    auto low = [&](size_t cap) { return dns::zone::parse(sgcl::string(head + "$GENERATE 1-100 x$.A.b.c A 192.0.2.1\n$GENERATE 1-5 y$.a.B.c A 192.0.2.1\n"), "", {.max_generated = cap}); };
    EXPECT_TRUE(low(111));   // 105 records, a.b.c.g., b.c.g., c.g. by each line's first
    EXPECT_FALSE(low(110));
    EXPECT_TRUE(dns::zone::parse(sgcl::string(head + "$GENERATE 1-100 @ TXT \"t$\"\n"), "", {.max_generated = 100}));   // one owner: no name above
    EXPECT_TRUE(dns::zone::parse(sgcl::string(head + "$GENERATE 1-100 h$.G. A 192.0.2.1\n"), "", {.max_generated = 100}));   // absolute, right under the origin
    // a deep owner (119 labels under g., the 118 above it new in every
    // record): 1000 records pass the record cap and fail on the names,
    // 119 000 > 65536
    std::string deep = "a.";
    for (int i = 0; i < 117; ++i) {
        deep += "a.";
    }
    auto refused = dns::zone::parse(sgcl::string(head + "$GENERATE 1-1000 " + deep + "x$ 300 A 10.0.0.1\n"));
    ASSERT_FALSE(refused);
    EXPECT_NE(str(refused.error().message()).find("more than 65536 records and names"), std::string::npos) << str(refused.error().message());
    // and 550 of them pass: 550 * 119 = 65450, 551 * 119 = 65569
    auto deep_ok = dns::zone::parse(sgcl::string(head + "$GENERATE 1-550 " + deep + "x$ 300 A 10.0.0.1\n"));
    ASSERT_TRUE(deep_ok) << str(deep_ok.error().message());
    EXPECT_EQ(deep_ok->size(), 551u);
    EXPECT_FALSE(dns::zone::parse(sgcl::string(head + "$GENERATE 1-551 " + deep + "x$ 300 A 10.0.0.1\n")));
}

// The text of a zone read and written again is the same text: its $ORIGIN
// the apex's name as its SOA spells it, not as the origin was given apart
// (dns_zone fuzz, 2026-10-17: origin "fuzz.test." given, the records'
// "fuzz.tEst.": the second text said $ORIGIN fuzz.tEst.)
TEST(DnsZone_Tests, ItsTextIsAFixedPoint) {
    auto z = dns::zone::parse("$ORIGIN fuzz.tEst.\n@ SOA a. b. 1 2 3 4 5\nx DS 60485 5 1 4BB183AF5F22588179A53B0A98631FAD1FAD1A292118\n",
                              "fuzz.test.");
    ASSERT_TRUE(z) << str(z.error().message());
    auto text = z->to_string();
    auto again = dns::zone::parse(text);
    ASSERT_TRUE(again) << str(again.error().message());
    EXPECT_EQ(str(again->to_string()), str(text));
    EXPECT_EQ(str(text).substr(0, 19), "$ORIGIN fuzz.tEst.\n");
}

// The text writes every name as RFC 1035 §5.1 allows under its one $ORIGIN
// (DESIGN 926): "@" for the origin, a name below it relative (its labels
// without the final dot), a name outside it absolute with its dot; the names
// of the data so too (an MX's exchange, a CNAME's target, SRV's target,
// NSEC's next name, IPSECKEY's gateway, SOA's two names, RRSIG's signer), the
// escapes as before (a space \032); the origin matched at a label boundary
// (xexample.test. stays absolute), without case (DESIGN 926, RFC 4343) for
// owners and the data names of the types whose canonical form lowercases
// them (RFC 4034 §6.2): such a name in another case is written relative too
// and reads back with its origin part in the apex's case, its own labels in
// theirs; by its bytes for the data names whose case the record keeps
// (SVCB's target, NSEC's next name, IPSECKEY's gateway: RFC 6840 §5.1), so a
// pair differing only in case stays two records, each byte kept. A record of the owner before it has a blank owner
// (its line starts with the tab), a record of another owner names its own: a
// run of mail's records, www's, then mail's again in the file are written as
// mail's two lines together, then the next name in canonical order named. parse reads it back into the same
// records. The lines expected written by hand from the RFC
TEST(DnsZone_Tests, TheTextWritesNamesRelativeToTheOrigin) {
    auto z = dns::zone::parse(R"($ORIGIN example.test.
$TTL 300
@          SOA       ns1 hostmaster 1 3600 600 86400 300
           NS        ns1
           NS        ns.other.
           MX        10 @
mail       A         192.0.2.2
www        CNAME     mail
mail       AAAA      2001:db8::2
www2       CNAME     other.example.
a\.b       A         192.0.2.3
a\.b       NSEC      www A NSEC
\@         A         192.0.2.4
\$x        A         192.0.2.5
\000.sub   A         192.0.2.6
_sip._tcp  SRV       10 60 5060 mail.example.test.
gw         IPSECKEY  10 3 2 gw.example.test. AQNRU3mG7TVTO2BkR47usntb102uFJtugbo6BSGvgqt4AQ==
up         NS        ns1.Example.Test.
alias      CNAME     EXAMPLE.TEST.
far        CNAME     xexample.test.
a\ b       A         192.0.2.7
sp         CNAME     a\ b
gw         RRSIG     IPSECKEY 8 3 300 20261201000000 20261101000000 1 Example.TEST. AQNRU3mG7TVTO2BkR47usntb102uFJtugbo6BSGvgqt4AQ==
s          SVCB      1 a.EXAMPLE.TEST.
s          SVCB      1 a.example.test.
n          NSEC      b.EXAMPLE.test. A
n          NSEC      b.example.test. A
gw2        IPSECKEY  10 3 2 gw.EXAMPLE.TEST. AQNRU3mG7TVTO2BkR47usntb102uFJtugbo6BSGvgqt4AQ==
)");
    ASSERT_TRUE(z) << str(z.error().message());
    const std::string text = str(z->to_string());
    auto has = [&](std::string_view line) { return text.find(line) != std::string::npos; };
    EXPECT_EQ(text.substr(0, 22), "$ORIGIN example.test.\n");
    EXPECT_TRUE(has("\n@\t300\tIN\tSOA\tns1 hostmaster 1 3600 600 86400 300\n")) << text;
    EXPECT_TRUE(has("\n\t300\tIN\tNS\tns1\n")) << text;            // the apex's, its owner blank
    EXPECT_TRUE(has("\n\t300\tIN\tNS\tns.other.\n")) << text;       // outside the origin: absolute
    EXPECT_TRUE(has("\n\t300\tIN\tMX\t10 @\n")) << text;            // the origin itself
    EXPECT_TRUE(has("\nmail\t300\tIN\tA\t192.0.2.2\n\t300\tIN\tAAAA\t2001:db8::2\nn\t")) << text;   // mail's run, then the next name named (n in canonical order)
    EXPECT_TRUE(has("\nwww\t300\tIN\tCNAME\tmail\n")) << text;
    EXPECT_TRUE(has("\nwww2\t300\tIN\tCNAME\tother.example.\n")) << text;
    EXPECT_TRUE(has("\na\\.b\t300\tIN\tA\t192.0.2.3\n\t300\tIN\tNSEC\twww A NSEC\n")) << text;
    EXPECT_TRUE(has("\n\\@\t300\tIN\tA\t192.0.2.4\n")) << text;
    EXPECT_TRUE(has("\n\\$x\t300\tIN\tA\t192.0.2.5\n")) << text;
    EXPECT_TRUE(has("\n\\000.sub\t300\tIN\tA\t192.0.2.6\n")) << text;
    EXPECT_TRUE(has("\n_sip._tcp\t300\tIN\tSRV\t10 60 5060 mail\n")) << text;
    EXPECT_TRUE(has("\ngw\t300\tIN\tIPSECKEY\t10 3 2 gw AQNRU3mG7TVTO2BkR47usntb102uFJtugbo6BSGvgqt4AQ==\n")) << text;
    EXPECT_TRUE(has("\nup\t300\tIN\tNS\tns1\n")) << text;            // the origin's labels in another case: relative
    EXPECT_TRUE(has("\nalias\t300\tIN\tCNAME\t@\n")) << text;       // the origin itself in another case
    EXPECT_TRUE(has("\nfar\t300\tIN\tCNAME\txexample.test.\n")) << text;   // the origin's bytes off a label boundary: absolute
    EXPECT_TRUE(has("\na\\032b\t300\tIN\tA\t192.0.2.7\n")) << text;   // an escaped space, owner and data
    EXPECT_TRUE(has("\nsp\t300\tIN\tCNAME\ta\\032b\n")) << text;
    EXPECT_TRUE(has("\n\t300\tIN\tRRSIG\tIPSECKEY 8 3 300 20261201000000 20261101000000 1 @ AQNRU3mG7TVTO2BkR47usntb102uFJtugbo6BSGvgqt4AQ==\n")) << text;   // the signer, in another case
    // a data name whose case the record keeps (types outside RFC 4034 §6.2's
    // list, RFC 6840 §5.1): two records when only the case differs, the
    // origin matched by its bytes, so the other case written whole
    EXPECT_TRUE(has("\ns\t300\tIN\tSVCB\t1 a.EXAMPLE.TEST.\n\t300\tIN\tSVCB\t1 a\n")) << text;
    EXPECT_TRUE(has("\nn\t300\tIN\tNSEC\tb.EXAMPLE.test. A\n\t300\tIN\tNSEC\tb A\n")) << text;
    EXPECT_TRUE(has("\ngw2\t300\tIN\tIPSECKEY\t10 3 2 gw.EXAMPLE.TEST. AQNRU3mG7TVTO2BkR47usntb102uFJtugbo6BSGvgqt4AQ==\n")) << text;
    size_t origins = 0;
    for (size_t at = text.find("example.test."); at != std::string::npos; at = text.find("example.test.", at + 1)) {
        ++origins;
    }
    EXPECT_EQ(origins, 2u) << text;   // the $ORIGIN line's and far's xexample.test., the origin's bytes off a label boundary
    auto again = dns::zone::parse(sgcl::string(text));
    ASSERT_TRUE(again) << str(again.error().message());
    // the same records, each written absolute by record::to_string; the names
    // that named the origin in another case now in the apex's, but for the
    // types whose data names keep their case (SVCB, NSEC, IPSECKEY): every
    // byte of theirs kept, none of the pairs one record
    EXPECT_EQ(again->size(), z->size());
    std::vector<std::string> expected = record_lines(*z);
    for (auto& line : expected) {
        if (line.find("\tSVCB\t") != std::string::npos || line.find("\tNSEC\t") != std::string::npos || line.find("\tIPSECKEY\t") != std::string::npos) {
            continue;
        }
        for (std::string_view other : {"ns1.Example.Test.", "EXAMPLE.TEST.", "Example.TEST."}) {
            if (const size_t at = line.find(other); at != std::string::npos) {
                std::string lower(other);
                for (char& c : lower) {
                    c = char(std::tolower(static_cast<unsigned char>(c)));
                }
                line.replace(at, other.size(), lower);
            }
        }
    }
    EXPECT_NE(expected, record_lines(*z));
    EXPECT_EQ(record_lines(*again), expected);
    EXPECT_EQ(str(again->to_string()), text);   // the fixed point: the text read back writes the same text
    // SOA's two names the origin: both @
    auto at = dns::zone::parse("$ORIGIN example.test.\n@ 60 SOA @ EXAMPLE.test. 1 2 3 4 5\n");
    ASSERT_TRUE(at) << str(at.error().message());
    EXPECT_EQ(str(at->to_string()), "$ORIGIN example.test.\n@\t60\tIN\tSOA\t@ @ 1 2 3 4 5\n");
    // under the root every name is below the origin
    auto root = dns::zone::parse("$ORIGIN .\n@ 60 SOA a. b. 1 2 3 4 5\n@ 60 NS a.\nb 60 MX 1 .\n");
    ASSERT_TRUE(root) << str(root.error().message());
    const std::string r = str(root->to_string());
    EXPECT_EQ(r, "$ORIGIN .\n@\t60\tIN\tSOA\ta b 1 2 3 4 5\n\t60\tIN\tNS\ta\nb\t60\tIN\tMX\t1 @\n");
    auto root_again = dns::zone::parse(sgcl::string(r));
    ASSERT_TRUE(root_again) << str(root_again.error().message());
    EXPECT_EQ(record_lines(*root_again), record_lines(*root));
}

TEST(DnsZone_Tests, ApplyMakesANewVersion) {
    auto z = dns::zone::parse("$ORIGIN example.test.\n@ 3600 SOA ns1 hostmaster 2026100901 3600 600 86400 300\nwww 300 A 192.0.2.10\n").value();
    auto next = z.apply({.remove = {{.name = "www", .type = dns::type::a, .data = "192.0.2.10"}},
                         .add = {{.name = "www", .type = dns::type::a, .ttl = 300, .data = "192.0.2.11"}}});
    ASSERT_TRUE(next) << str(next.error().message());
    EXPECT_EQ(z.serial(), 2026100901u);
    EXPECT_EQ(next->serial(), 2026100902u);
    EXPECT_EQ(str(z.find("www", dns::type::a)[0].data), "192.0.2.10");   // the old version unchanged
    EXPECT_EQ(str(next->find("www", dns::type::a)[0].data), "192.0.2.11");
    EXPECT_FALSE(z == *next);
    dns::zone copy = z;
    EXPECT_TRUE(copy == z);
    // the serial given; serial arithmetic across 2^32
    EXPECT_EQ(z.apply({.serial = 7})->serial(), 7u);
    auto top = z.apply({.serial = 0xFFFFFFFFu}).value();
    EXPECT_EQ(top.apply({})->serial(), 0u);
    // a remove of what is not there, an add out of the zone, CNAME beside data: errors, this version kept
    EXPECT_FALSE(z.apply({.remove = {{.name = "nothing", .type = dns::type::a, .data = "192.0.2.1"}}}));
    EXPECT_FALSE(z.apply({.add = {{.name = "a.other.", .type = dns::type::a, .data = "192.0.2.1"}}}));
    EXPECT_FALSE(z.apply({.add = {{.name = "www", .type = dns::type::cname, .data = "x."}}}));
    EXPECT_FALSE(z.apply({.remove = {z.find("@", dns::type::soa)[0]}}));   // the SOA removed, none added
    // an SOA added replaces the old one and keeps its own serial
    auto soa = z.apply({.add = {{.name = "@", .type = dns::type::soa, .ttl = 60, .data = "ns1 hostmaster 5 1 1 1 1"}}});
    ASSERT_TRUE(soa);
    EXPECT_EQ(soa->serial(), 5u);
}

TEST(DnsZone_Tests, TheEmptyZoneAndTheRoot) {
    dns::zone none;
    EXPECT_FALSE(none);
    auto root = dns::zone::parse(". 86400 SOA a.root-servers.net. nstld.verisign-grs.com. 2026100900 1800 900 604800 86400\n. 518400 NS a.root-servers.net.\ncom. 172800 NS a.gtld-servers.net.\na.gtld-servers.net. 172800 A 192.5.6.30\n");
    ASSERT_TRUE(root) << str(root.error().message());
    EXPECT_EQ(str(root->origin()), ".");
    EXPECT_EQ(root->size(), 4u);
}
