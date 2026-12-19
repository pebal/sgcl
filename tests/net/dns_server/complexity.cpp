//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The work of the zone changes grows with what they carry, not with what
// they carry times the zone (EXPECT_LINEAR: instructions counted, n and 4n):
// zone::apply's removals, an IXFR's differences applied by a secondary, a
// DNS UPDATE of many records. Each searched the zone's records once per
// record it named (std::find_if, a scan per prerequisite and per update):
// quadratic when both grow.
#include <tests/net/dns_server/name_server_common.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_per_object.h>
#include <tests/common/eventually.h>
#include <tests/net/dns_server.h>

#include <algorithm>
#include <cstdio>

using namespace ns_test;
using namespace std::chrono_literals;

namespace {
    // in a managed vector: a record holds strings (a std::vector would hide them from the collector)
    sgcl::vector<dns::record> a_records(size_t n, const char* prefix) {
        sgcl::vector<dns::record> out;
        out.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            dns::record r;
            r.name = sgcl::string(std::string(prefix) + std::to_string(i));
            r.type = dns::type::a;
            r.ttl = 300;
            r.data = sgcl::string("10." + std::to_string(i >> 16 & 255) + "." + std::to_string(i >> 8 & 255) + "." + std::to_string(i & 255));
            out.push_back(std::move(r));
        }
        return out;
    }

    dns::zone zone_of(const sgcl::vector<dns::record>& records) {
        return dns::zone("big.test.", records);
    }

    struct Removal {
        dns::zone zone;
        dns::zone::changes changes;
    };
}

TEST(DnsComplexity_Tests, ApplyRemovesInOnePass) {
    EXPECT_LINEAR(
        [](size_t n) {
            auto records = a_records(n, "h");
            Removal r{zone_of(records), {}};
            for (const auto& x : records) {
                r.changes.remove.push_back(x);   // every record of the zone taken out
            }
            return r;
        },
        [](const Removal& r) {
            auto next = r.zone.apply(r.changes);
            ASSERT_TRUE(next);
            EXPECT_EQ(next->size(), r.zone.size() - r.changes.remove.size());   // the SOA a zone of none is given
        },
        linearity::Options{.n = 2000, .max_n = size_t(1) << 17});
}

TEST(DnsComplexity_Tests, IxfrDifferencesInOnePass) {
    struct Diffs {
        std::vector<nd::DnsParsedRecord> records;
        std::vector<std::pair<std::vector<nd::DnsParsedRecord>, std::vector<nd::DnsParsedRecord>>> diffs;
    };
    EXPECT_LINEAR(
        [](size_t n) {
            Diffs d;
            dns::zone z = zone_of(a_records(n, "h"));
            d.records = nd::dns_zone_records(*nd::ZoneAccess::data(z));
            std::vector<nd::DnsParsedRecord> fresh = nd::dns_zone_records(*nd::ZoneAccess::data(zone_of(a_records(n, "g"))));
            size_t k = 0;
            for (const auto& r : d.records) {
                if (r.type != nd::dns_type::a) {
                    continue;
                }
                while (fresh[k].type != nd::dns_type::a) {
                    ++k;
                }
                d.diffs.push_back({{r}, {fresh[k++]}});   // n differences of one record each: h<i> out, g<i> in
            }
            return d;
        },
        [](const Diffs& d) {
            auto diffs = d.diffs;
            auto out = nd::ns_apply_diffs(d.records, diffs);
            EXPECT_EQ(out.size(), d.records.size());
        },
        linearity::Options{.n = 2000, .max_n = size_t(1) << 17});
}

TEST(DnsComplexity_Tests, AnUpdateOfManyRecords) {
    // n records added to a zone of n (one UPDATE over TCP, below 64 KB:
    // n up to 2800), each checked against the zone's CNAMEs, other data and
    // duplicates
    dns::name_server ns;
    ns.update_clients = net::ip_set("127.0.0.1");
    Served s(ns);
    ASSERT_TRUE(s.ok());
    EXPECT_LINEAR(
        [&](size_t n) {
            s.ns.put_zone(zone_of(a_records(n, "h")));
            std::vector<uint8_t> m(65535);
            nd::DnsWriter w(m.data(), m.size());
            nd::DnsName zone;
            nd::dns_name_from_text("big.test.", zone);
            nd::DnsHeader h;
            h.id = 7;
            h.flags = 5 << 11;
            h.questions = 1;
            h.authorities = uint16_t(n);
            w.header(h);
            w.question(zone, 6, 1);
            for (size_t i = 0; i < n; ++i) {
                nd::DnsName name;
                nd::dns_name_from_text("u" + std::to_string(i) + ".big.test.", name);
                w.record_begin(name, 1, 1, 60, true);
                uint8_t a[4] = {10, uint8_t(i >> 16), uint8_t(i >> 8), uint8_t(i)};
                w.bytes(a, 4);
                w.record_end();
            }
            EXPECT_TRUE(w.ok());
            m.resize(w.size());
            return m;
        },
        [&](const std::vector<uint8_t>& m) {
            auto c = net::tcp::connect(sgcl::string(s.address()));
            ASSERT_TRUE(c);
            c->set_deadline(sgcl::clock::now() + 30s);
            std::vector<uint8_t> framed = {uint8_t(m.size() >> 8), uint8_t(m.size())};
            framed.insert(framed.end(), m.begin(), m.end());
            ASSERT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(framed.data()), framed.size())));
            uint8_t head[2];
            ASSERT_TRUE(c->read_full(span<byte>(reinterpret_cast<byte*>(head), 2)));
            std::vector<uint8_t> in(size_t(head[0]) << 8 | head[1]);
            ASSERT_TRUE(c->read_full(span<byte>(reinterpret_cast<byte*>(in.data()), in.size())));
            EXPECT_EQ(read_reply(in.data(), in.size()).rcode, 0);
            (void)c->close();
        },
        linearity::Options{.n = 700, .max_n = 2800});
}

namespace {
    // n lines, each a name of 60 labels under the origin, its top one x<i>
    sgcl::string deep_names(size_t n) {
        std::string text = "$ORIGIN big.test.\n@ 300 SOA ns h 1 2 3 4 60\n";
        for (size_t i = 0; i < n; ++i) {
            for (int k = 0; k < 59; ++k) {
                text += "x.";
            }
            text += "x" + std::to_string(i) + " 300 A 10.0.0.1\n";
        }
        return sgcl::string(text);
    }
}

// Memory per unit of input (DESIGN 554), the unmanaged memory a parse makes:
// since DESIGN 920 a version's tables are managed, and what is plain is the
// build's own, given back before the parse returns. A zone of A records
// "h<i> 300 A 10.x.y.z": each record's parsed form while the zone is built
// (since DESIGN 926 32 B in a vector that doubles, its owner and data ranges
// of the parse's two buffers, the owners' managed and the data's plain (4 B a
// record, doubling); before, the owner's wire form in a
// fixed buffer of 255 bytes: 296 B, and its data's block, 16 B), the sort's
// key of its owner (its labels below the origin, "h<i>" and its zero: 5 to 6
// B), the key's start (8 B), its entry (the key's first 8 bytes, the type's
// rank, the record: 16 B), a name's run (12 B) and the record's place among
// those kept (4 B). The peak is the parse's, its records' vector at its last
// doubling; measured (Release, arm64): 88.4 B of peak and 137.6 B allocated
// a record (456 and 683 on the base, 7f3242fcf; 800 and 1513 on 89c774d75,
// whose version was plain too); the bounds are those plus about a tenth. At most 2000
// records: the cap was set when the meter counted the whole block malloc
// gave, and past a megabyte macOS's allocator may hand a vector a larger
// free block an earlier test left (a $GENERATE of 65536 records: 8.8 MB in
// place of 6.5 at 8000 records after DnsZone_Tests). Since DESIGN 1109 the
// meter cuts a plain new block of 32 KiB or more to its request's size
// class (memory_meter_new.cpp, to_size_class); the cap set under the old
// count is kept until it is measured again
TEST(DnsComplexity_Tests, ZoneMemoryPerRecord) {
    auto gen = [](size_t n) {
        std::string text = "$ORIGIN big.test.\n@ 300 SOA ns h 1 2 3 4 60\n";
        for (size_t i = 0; i < n; ++i) {
            text += "h" + std::to_string(i) + " 300 A 10." + std::to_string(i >> 16 & 255) + "." + std::to_string(i >> 8 & 255) + "." + std::to_string(i & 255) + "\n";
        }
        return sgcl::string(text);
    };
    auto f = [](const sgcl::string& text) { return dns::zone::parse(text).value(); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 500, .peak_per_unit = 97, .allocated_per_unit = 151, .which = memory_linearity::memory::unmanaged});
}

// The managed memory of a version (counted in Debug), a record of the zone
// above being a node, an RRset and a record: the node (the range of its name
// and of its RRsets, its flags: sizeof(DnsNode), 16 B), its name's wire form
// in the version's names ("h<i>.big.test.": 15 to 16 B), the RRset (16 B),
// the record's start (4 B) and data (4 B), the index's slot (4 B in a table
// of 2 to 4 slots a node: 8.2 B between the two sizes measured) and hash (8
// B); every vector made once at its size: 71.9 B a record, 76.0 measured
// (Debug, arm64; the blocks' rounding). Before DESIGN 921 the node held its
// name in a buffer of 255 bytes (272 B a node): 305.4 B a record measured on
// the base, 50add1a81. Beside them the parse's own managed memory: since
// DESIGN 926 its records' owners in a buffer that doubles (15 to 16 B a
// record, about twice that allocated in all: some 32 B, given to the
// collector when the parse returns; the data's buffer is plain), the zone's
// handle. Measured 108.8 B a record (76.0 on the base, 7f3242fcf, whose parse
// was plain). The bound: the figure and a tenth
TEST(DnsComplexity_Tests, ZoneVersionMemoryPerRecord) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug";
    }
    static_assert(sizeof(nd::DnsNode) == 16);
    static_assert(sizeof(nd::DnsRrset) == 16);
    static_assert(std::is_trivially_default_constructible_v<nd::DnsNode> && std::is_trivially_default_constructible_v<nd::DnsRrset> &&
                  std::is_trivially_default_constructible_v<nd::DnsNsec3Link>);
    auto gen = [](size_t n) {
        std::string text = "$ORIGIN big.test.\n@ 300 SOA ns h 1 2 3 4 60\n";
        for (size_t i = 0; i < n; ++i) {
            text += "h" + std::to_string(i) + " 300 A 10." + std::to_string(i >> 16 & 255) + "." + std::to_string(i >> 8 & 255) + "." + std::to_string(i & 255) + "\n";
        }
        return sgcl::string(text);
    };
    auto f = [](const sgcl::string& text) { return dns::zone::parse(text).value(); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 500, .peak_per_unit = 120, .allocated_per_unit = 120, .which = memory_linearity::memory::managed});
}

// A deep name: a node for its owner and one for every ancestor no other name
// made (an empty non-terminal, RFC 4592 §2.2.2). A line's labels each take two
// bytes of text at the least (a character and its dot), so a version holds at
// most one node per two bytes of written text; $GENERATE's names are counted
// by its cap (DESIGN 920). Here a line is a name of 60 labels under the
// origin (x.x. ... x<i>, about 140 B of text): 60 nodes, the owner's name,
// RRset and record. Since DESIGN 921 a node is 16 B and an empty
// non-terminal's name a range of the owner's: managed (Debug), 60 nodes of
// 16 B, their hashes (8 B) and index slots (2 to 4 of 4 B: 655 B a line
// between the two sizes measured, the table 16 K slots at 100 lines and 64 K
// at 400), the owner's wire form once (133 B), the RRset and the record's 24
// B: 2 252 B a line, 16 B a byte of its text; since DESIGN 926 the parse's
// buffer of the owners' bytes beside it (133 B a line, doubling: about 270
// allocated in all). Measured (Debug, arm64): 2 488.3 B a line (2 161 on the
// base, 7f3242fcf, whose parse was plain), the blocks past a page rounded to
// whole pages at both sizes; 17 507 on 50add1a81, whose node held its name in
// a buffer of 255 bytes. The bound is the figure and a tenth
TEST(DnsComplexity_Tests, ZoneVersionMemoryPerDeepName) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug";
    }
    auto f = [](const sgcl::string& text) { return dns::zone::parse(text).value(); };
    EXPECT_MEMORY_LINEAR(deep_names, f, memory_linearity::Options{.n = 100, .peak_per_unit = 2750, .allocated_per_unit = 2750, .which = memory_linearity::memory::managed});
}

// The plain memory of a deep name's build, given back before the parse
// returns: the parsed record (32 B in a vector that doubles since DESIGN 926,
// its owner in the parse's managed buffer, its data, 4 B, in its plain one
// that doubles; before, its owner's
// DnsName of 258 B, its data, the line: 296 B, and its data's block of 16
// B), the sort's key of its owner (its 60 labels below the origin, 59 "x" and
// one "x<i>", each and its zero: 121 to 123 B), the key's start (8 B), its
// entry (16 B), the name's run (12 B), its place among those kept (4 B) and
// the lines' words. The empty non-terminals cost the build nothing since
// DESIGN 921: they are made from the sorted names, each a range of its name's
// own bytes in the version; before, each was a DnsName of 258 B in a vector
// of the missing ancestors and a lowered name in a set of the present ones,
// 38 KB a line. Measured (Release, arm64): 221.4 B of peak, 282.2 B allocated
// a line (597 and 1016 on the base, 7f3242fcf; 38 030 and 52 014 on
// 50add1a81); the bounds are those plus a tenth
TEST(DnsComplexity_Tests, ZoneBuildMemoryPerDeepName) {
    auto f = [](const sgcl::string& text) { return dns::zone::parse(text).value(); };
    EXPECT_MEMORY_LINEAR(deep_names, f, memory_linearity::Options{.n = 100, .peak_per_unit = 244, .allocated_per_unit = 311, .which = memory_linearity::memory::unmanaged});
}

namespace {
    // An origin of 251 bytes, four labels of \001 (63, 63, 63, 57 bytes),
    // written \DDD: 988 characters, every byte of it four
    std::string escaped_origin() {
        std::string o;
        for (int l = 0; l < 4; ++l) {
            for (int k = 0; k < (l < 3 ? 63 : 57); ++k) {
                o += "\\001";
            }
            o += '.';
        }
        return o;
    }

    // A two-character label of a's alphabet, distinct for k < 36 * 36
    std::string label2(size_t k) {
        const char* a = "abcdefghijklmnopqrstuvwxyz0123456789";
        return std::string(1, a[k / 36 % 36]) + a[k % 36];
    }

    // n lines "<ab> NS a" of 8 bytes under the long origin, the zone's own
    // (no SOA: the zone is given the default one)
    sgcl::string short_lines_under_a_long_origin(size_t n) {
        std::string text = "$ORIGIN " + escaped_origin() + "\n";
        for (size_t i = 0; i < n; ++i) {
            text += label2(i) + " NS a\n";
        }
        return sgcl::string(text);
    }
}

// The zone's text under a long origin (DESIGN 926): each name below the origin
// is written relative to its one $ORIGIN line, the origin "@", so that a line
// of 8 bytes "<ab> NS a" writes "<ab>\t3600\tIN\tNS\ta\n", 16 bytes, two a
// byte of its input, where before both its names were written whole: the
// owner and a.<origin>, 991 characters each (\DDD), 2 000 bytes of text a line
// (250 a byte of input, measured on the base 7f3242fcf). A long owner's run
// of records writes it once, the others with a blank owner: a line " NS <ab>"
// of 7 bytes writes 15 (126 x its input on the base). The figures by hand
// from RFC 1035 §5.1's form: the text grows by exactly 16 bytes a line. The
// memory of to_string: the text (managed, counted in Debug) built once in a
// room that doubles, at most 4 x its bytes allocated in all and 3 x at the
// peak of a growth (the old room and the new, src/core/detail/string_builder.h),
// and a line's buffer of the call's (plain, a constant): 64 B allocated a line
// at most, the managed peak counted as all it allocated (memory_meter.h).
// Measured: 53.4 B a line (Debug, the text counted; Release counts the plain
// line's buffer alone, nothing a line); 5 097 B of plain peak a line on the
// base (Release). The bound that of the derivation. The apex named in
// another case changes nothing: the origin is matched without case
TEST(DnsComplexity_Tests, ZoneTextBytesPerByteUnderALongOrigin) {
    auto text_of = [](size_t n) {
        auto z = dns::zone::parse(short_lines_under_a_long_origin(n));
        EXPECT_TRUE(z) << str(z.error().message());
        return z ? z->to_string().size() : size_t(0);
    };
    const size_t n = 300;
    const size_t a = text_of(n), b = text_of(4 * n);
    const size_t in_a = short_lines_under_a_long_origin(n).size(), in_b = short_lines_under_a_long_origin(4 * n).size();
    EXPECT_EQ(b - a, 16 * 3 * n);   // 16 bytes of text a line
    EXPECT_EQ(in_b - in_a, 8 * 3 * n);
    EXPECT_LE(double(b) / double(in_b), 2.2);   // two a byte, and the $ORIGIN line and the default SOA's
    // the same lines under an origin whose first byte is a letter, its apex
    // named first in another case ("A..." where $ORIGIN says "a..."): the
    // text's $ORIGIN takes the apex's case, and the origin is matched without
    // case (RFC 4343), so every line still writes its 16 bytes; matched by
    // its bytes (bfc4a3819) every name was written whole, 199.5 x the input
    auto mixed_case = [](size_t n) {
        const std::string o = "a" + escaped_origin().substr(4);   // the first \001 a letter
        std::string text = "$ORIGIN " + o + "\nA" + o.substr(1) + " NS a\n";
        for (size_t i = 0; i < n; ++i) {
            text += label2(i) + " NS a\n";
        }
        return text;
    };
    auto mixed_of = [&](size_t n) {
        auto z = dns::zone::parse(sgcl::string(mixed_case(n)));
        EXPECT_TRUE(z) << str(z.error().message());
        return z ? z->to_string().size() : size_t(0);
    };
    const size_t e = mixed_of(n), g = mixed_of(4 * n);
    EXPECT_EQ(g - e, 16 * 3 * n);   // 16 bytes of text a line
    EXPECT_LE(double(g) / double(mixed_case(4 * n).size()), 2.2) << double(g) / double(mixed_case(4 * n).size()) << " x the input";
    // what that leaves (DESIGN 926, accepted as the long inner $ORIGIN was):
    // a data name whose case the record keeps (NSEC's next name; SVCB's
    // target, IPSECKEY's gateway alike) is matched by the origin's bytes, so
    // under an apex named in another case it is written whole: one name a
    // line, "<ab>\t3600\tIN\tNSEC\ta." + the origin's 985 characters + " A\n",
    // 1 006 bytes from a line "<ab> NSEC a A" of 12, about 84 x. The bound:
    // exactly that name a line, never more
    auto kept_case = [](size_t n) {
        const std::string o = "a" + escaped_origin().substr(4);
        std::string text = "$ORIGIN " + o + "\nA" + o.substr(1) + " NS a\n";
        for (size_t i = 0; i < n; ++i) {
            text += label2(i) + " NSEC a A\n";
        }
        return text;
    };
    auto kept_of = [&](size_t n) {
        auto z = dns::zone::parse(sgcl::string(kept_case(n)));
        EXPECT_TRUE(z) << str(z.error().message());
        return z ? z->to_string().size() : size_t(0);
    };
    const size_t o_size = 1 + 62 * 4 + 1 + 2 * (63 * 4 + 1) + 57 * 4 + 1;   // the origin's text, \DDD
    ASSERT_EQ(o_size, 985u);
    const size_t h = kept_of(n), k = kept_of(4 * n);
    EXPECT_EQ(k - h, (2 + 14 + 2 + o_size + 3) * 3 * n);   // one whole name a line
    EXPECT_LE(double(k) / double(kept_case(4 * n).size()), 84.0) << double(k) / double(kept_case(4 * n).size()) << " x the input";
    // a long owner below a short origin, then lines " NS <ab>" of 7 bytes of
    // its records: each written with a blank owner, "\t3600\tIN\tNS\t<ab>\n",
    // 15 bytes, where before each repeated the owner (991 characters)
    auto blank_owner_text = [](size_t n) {
        std::string text = "$ORIGIN t.\n" + escaped_origin().substr(0, 4 * 63 * 3 + 3 + 4 * 57) + " NS aa\n";   // 250 bytes below t.
        for (size_t i = 1; i < n; ++i) {
            text += " NS " + label2(i) + "\n";
        }
        return text;
    };
    auto blank_of = [&](size_t n) {
        auto z = dns::zone::parse(sgcl::string(blank_owner_text(n)));
        EXPECT_TRUE(z) << str(z.error().message());
        return z ? z->to_string().size() : size_t(0);
    };
    const size_t c = blank_of(n), d = blank_of(4 * n);
    EXPECT_EQ(d - c, 15 * 3 * n);   // 15 bytes of text a line of 7
    EXPECT_LE(double(d) / double(blank_owner_text(4 * n).size()), 2.3);
    auto gen = [](size_t n) { return dns::zone::parse(short_lines_under_a_long_origin(n)).value(); };
    auto f = [](const dns::zone& z) { return z.to_string(); };
    const auto which = memory_meter::managed_counted ? memory_linearity::memory::total : memory_linearity::memory::unmanaged;
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 300, .peak_per_unit = 64, .allocated_per_unit = 64, .which = which});
}

// A parse of short lines (DESIGN 926): a parsed record is 32 B whatever its
// names, its owner and data ranges of two buffers of the parse (a blank
// owner's the record before's), where it held its owner in a buffer of
// 255 bytes (296 B a record, three times that at its vector's copy). A line
// "<i> NS a" of 7 to 9 bytes under big.test.: at the build's peak the record
// (32 B in a vector that doubles: 96 at its copy), its owner's and its data's
// bytes in the parse's buffers (about 14 B managed and 12 B plain, both
// doubling: the plain one's old block given back at its copy), the
// sort's key (2 to 5 B), its start (8 B), its entry (16 B), the name's run
// (12 B), the record's place among the kept (4 B), and the version's share
// (its node, name, RRset, start, data and index: about 80 B, managed).
// Measured: Release (plain) 105.8 B of peak and 173.4 allocated a line,
// about 12 and 20 B a byte of the lines measured (8 to 9 B, 500 to 2000);
// Debug (both) 227.3 and 294.9; on the base 7f3242fcf 456.0 and 682.3
// (Release); the bounds those plus about a tenth
TEST(DnsComplexity_Tests, ZoneParseMemoryPerShortLine) {
    auto gen = [](size_t n) {
        std::string text = "$ORIGIN big.test.\n@ 300 SOA ns h 1 2 3 4 60\n";
        for (size_t i = 0; i < n; ++i) {
            text += std::to_string(i) + " NS a\n";
        }
        return sgcl::string(text);
    };
    auto f = [](const sgcl::string& text) { return dns::zone::parse(text).value(); };
    const auto which = memory_meter::managed_counted ? memory_linearity::memory::total : memory_linearity::memory::unmanaged;
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 500, .peak_per_unit = memory_meter::managed_counted ? 250.0 : 117.0,
                                                           .allocated_per_unit = memory_meter::managed_counted ? 325.0 : 191.0, .which = which});
}

// A version keeps the data and the starts of the records it keeps (DESIGN
// 926): a record given twice is one (RFC 2181 §5), and its copies cost the
// version nothing, where the build reserved the data and a start for every
// record given, duplicates too, and kept them for the version's life (921's
// review: one NS line and 131 072 duplicates under a long origin, 33 MB of
// managed memory for a zone of two records). The bytes a version keeps: its
// vectors' capacities, the same at n and at 4n duplicate lines " NS a" (6
// bytes) under a long origin; on the base 7f3242fcf 259 B more a line (the
// data a.<origin>, 255 B, and its start, 4 B): 42.6 B a byte of input
TEST(DnsComplexity_Tests, AVersionKeepsNothingOfDuplicateRecords) {
    auto kept = [](size_t n) {
        std::string text = "$ORIGIN " + escaped_origin() + "\n@ NS a\n";
        for (size_t i = 0; i < n; ++i) {
            text += " NS a\n";
        }
        auto z = dns::zone::parse(sgcl::string(text));
        EXPECT_TRUE(z) << str(z.error().message());
        if (!z) {
            return std::pair<size_t, size_t>(0, text.size());
        }
        EXPECT_EQ(z->size(), 2u);   // the NS and the default SOA
        const nd::ZoneData& d = *nd::ZoneAccess::data(*z);
        const size_t bytes = d.names.capacity() + d.nodes.capacity() * sizeof(nd::DnsNode) + d.sets.capacity() * sizeof(nd::DnsRrset) +
                             d.rdata_at.capacity() * 4 + d.rdata.capacity() + d.slots.capacity() * 4 + d.hashes.capacity() * 8;
        return std::pair<size_t, size_t>(bytes, text.size());
    };
    const auto [a, in_a] = kept(20000);
    const auto [b, in_b] = kept(80000);
    EXPECT_LT(a, 2048u);
    EXPECT_EQ(b, a) << double(b - a) / double(in_b - in_a) << " B kept a byte of input";
}

// A version keeps its nodes, RRsets, data and NSEC3 chain in managed memory
// (DESIGN 920), so that a zone let go of is counted by the collector's
// trigger until its sweep: the plain memory a zone of 1000 records keeps,
// held (on the base, 89c774d75, its nodes, RRsets and data std vectors:
// 471 584 B, 236 B a record)
TEST(DnsZoneMemory, AVersionKeepsItsTablesInManagedMemory) {
    std::string text = "$ORIGIN big.test.\n@ 300 SOA ns h 1 2 3 4 60\n@ 300 NS ns\nns 300 A 192.0.2.1\n";
    for (int i = 0; i < 1000; ++i) {
        text += "h" + std::to_string(i) + ".sub 300 A 10.0." + std::to_string(i >> 8) + "." + std::to_string(i & 255) + "\n";
        text += "h" + std::to_string(i) + ".sub 300 TXT \"record " + std::to_string(i) + "\"\n";
    }
    const sgcl::string zone_text{std::string_view(text)};
    EXPECT_LT(plain_bytes_per_object("zone of 2000 records", 20, [&](size_t) { return dns::zone::parse(zone_text).value(); }), 512.0);
}

// A blocklist: an entry is a slot of its table and its name's bytes in one
// arena, its line's in another, kept once whatever the number of names on
// it (no object an entry): a 40-byte entry, its slots (twice the entries at
// the least, 4 B each, 2 to 4 slots an entry with the doublings), the
// name's wire form, the line once, the vectors' doublings. Managed memory
// since DESIGN 886 (the lists are sgcl vectors of the state), counted in a
// build that counts it (Debug); on 34ecd489d this test counted unmanaged
// memory and bounded nothing (the module review's D4). The input mixed:
// a unit is an AdBlock line ("||tracker<i>.example.test^", about 28 B) and
// a name on one hosts line of as many names ("h<i>.hosts.example.test",
// about 23 B), two entries. Derived: two entries 80 B, their slots 16 to
// 32 B, two names 50 B, the AdBlock line 28 B and the hosts line's 23 B,
// about 200-230 B kept; managed memory counts every block allocated, the
// vectors' doublings included (up to 4 times what is kept). Measured
// (Debug, arm64): 578.9 B a unit allocated and at the peak (2.8 times what
// is kept); the bounds are that plus about a tenth
TEST(DnsComplexity_Tests, BlocklistMemoryPerEntry) {
    auto gen = [](size_t n) {
        std::string text;
        for (size_t i = 0; i < n; ++i) {
            text += "||tracker" + std::to_string(i) + ".example.test^\n";
        }
        text += "0.0.0.0";
        for (size_t i = 0; i < n; ++i) {
            text += " h" + std::to_string(i) + ".hosts.example.test";
        }
        text += "\n";
        return sgcl::string(text);
    };
    auto f = [](const sgcl::string& text) { return dns::blocklist::parse(text); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 2000, .peak_per_unit = 640, .allocated_per_unit = 640, .which = memory_linearity::memory::managed});
}

// One hosts line of n names against 4n: its memory a byte of the line, the
// line kept once (the module review's C1: on 34ecd489d every name kept a
// copy of the whole line, cut at 65535 B, 1000 to 8306 times the input).
// A name of the line "h<i>.x" (fixed width: "h" and six digits, ".x", the
// space: 10 B) makes an entry of 40 B, its slots 8 to 16 B, its wire name
// 11 B, its 10 B of the line: about 70-80 B a name kept, 7-8 B a byte of
// the input; every block allocated counted, the doublings up to 4 times
// that. Measured (Debug, arm64): 196.6 B a name, 19.7 B a byte of the line
TEST(DnsComplexity_Tests, BlocklistHostsLineMemoryPerInputByte) {
    auto gen = [](size_t n) {
        std::string text = "0.0.0.0";
        char name[16];
        for (size_t i = 0; i < n; ++i) {
            std::snprintf(name, sizeof name, " h%06zu.x", i);
            text += name;
        }
        text += "\n";
        return sgcl::string(text);
    };
    auto f = [](const sgcl::string& text) { return dns::blocklist::parse(text); };
    // a unit is a name, 10 B of the line: the bounds 22 B a byte (the measure plus about a tenth)
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 500, .peak_per_unit = 220, .allocated_per_unit = 220, .which = memory_linearity::memory::managed});
}

namespace {
    // The managed byte buffers alive after a full cycle: bytes and objects
    std::pair<size_t, size_t> byte_buffers() {
        size_t bytes = 0, objects = 0;
        for (auto& t : collector::get_type_statistics()) {
            if (t.buffers && *t.type == typeid(std::byte[])) {
                bytes += t.live_bytes;
                objects += t.live_objects;
            }
        }
        return {bytes, objects};
    }

    // A condition waited for, a full cycle a check: 30 s at most (a net)
    template<class F>
    bool waited_for(F done) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!done()) {
            if (std::chrono::steady_clock::now() >= end) {
                return done();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return true;
    }

    // The live jobs of servers (NsJob, a full cycle)
    size_t live_jobs() {
        for (auto& t : collector::get_type_statistics()) {
            if (*t.type == typeid(nd::NsJob)) {
                return t.live_objects;
            }
        }
        return 0;
    }

    // No question of a server left, their buffers gone with them (2026-10-17,
    // beside 40 busy processes: the 1000 jobs QuestionsWaitingOnUpstreamsAreCapped
    // left, waiting out their upstream's timeout after the close, made the next
    // test's byte buffers fall from 14393 to 5123 while it waited); a net of 30 s
    bool no_jobs_left() {
        return test_wait::eventually([] { return live_jobs() == 0; });
    }

    // Declared before a server: once it is closed, its jobs ended too, so
    // the next test begins with none (pitfall 19)
    struct NoJobsLeft {
        ~NoJobsLeft() {
            EXPECT_TRUE(no_jobs_left());
        }
    };
}

// A TCP message's length is the peer's number (DoD 4, IngressReserve): n
// connections that declare 65535 bytes and send 3 of them hold what came,
// not what they declared. Each holds the message's first reserve, 512 B, in
// one byte buffer (its size class and header: at most 1 KB); the branch
// before (c1-g9 f39b3791b) made a buffer of the whole 65535 B at once
TEST(DnsComplexity_Tests, AStreamHoldsWhatCameNotWhatItDeclared) {
    dns::name_server ns;
    Served s(ns);
    ASSERT_TRUE(s.ok());
    constexpr size_t n = 32;
    ASSERT_TRUE(no_jobs_left());
    auto [bytes0, objects0] = byte_buffers();
    sgcl::vector<net::connection> held;
    for (size_t i = 0; i < n; ++i) {
        auto c = net::tcp::connect(sgcl::string(s.address()));
        ASSERT_TRUE(c);
        const uint8_t head[5] = {0xFF, 0xFF, 0, 1, 2};
        ASSERT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(head), 5)));
        held.push_back(*c);
    }
    size_t bytes1 = 0, objects1 = 0;
    ASSERT_TRUE(waited_for([&] {
        auto [b, o] = byte_buffers();
        bytes1 = b;
        objects1 = o;
        return o >= objects0 + n;   // every connection's message buffer made
    })) << "byte buffers " << objects0 << " -> " << objects1 << ", " << bytes0 << " B -> " << bytes1 << " B";
    const size_t per = bytes1 > bytes0 ? (bytes1 - bytes0) / n : 0;
    EXPECT_LE(per, 1024u) << "bytes a connection holds for a message declared 65535 B";
    for (auto& c : held) {
        (void)c.close();
    }
}

// C2: the questions waiting on an upstream are capped (NsMaxJobs, a thousand,
// about 4 KB each): past the cap a question is answered SERVFAIL at once, EDE
// 22, and counted as failed, never kept. NsMaxJobs + 50 questions to an
// upstream that answers nothing: 50 such answers. Before (f39b3791b) every
// question became a task of its own until the upstream's timeout
TEST(DnsComplexity_Tests, QuestionsWaitingOnUpstreamsAreCapped) {
    dns_test::Behaviour b;
    b.drop = 1 << 30;   // answers nothing
    dns_test::Server up(b);
    ASSERT_TRUE(up.ok());
    dns::name_server ns;
    forward_all(ns, dns::options{.servers = {sgcl::string(up.address())}, .timeout = 60s, .attempts = 1});
    ns.max_pending_per_address = 0;   // the server's bound alone, from one address (an address's share: DnsClientShares)
    const NoJobsLeft after_the_server;
    Served s(ns);
    ASSERT_TRUE(s.ok());
    auto u = net::udp::connect(sgcl::string(s.address())).value();
    constexpr size_t extra = 50;
    const size_t total = nd::NsMaxJobs + extra;
    for (size_t i = 0; i < total; ++i) {
        auto q = query_bytes({.name = "q" + std::to_string(i) + ".example.test.", .type = 1, .id = uint16_t(i)});
        ASSERT_TRUE(u.send(span<const byte>(reinterpret_cast<const byte*>(q.data()), q.size())));
    }
    size_t busy = 0;
    u.set_read_deadline(sgcl::clock::now() + 30s);   // a net: the answers past the cap come at once
    std::vector<uint8_t> in(2048);
    while (busy < extra) {
        auto n = u.receive(span<byte>(reinterpret_cast<byte*>(in.data()), in.size()));
        if (!n) {
            break;
        }
        Reply r = read_reply(in.data(), *n);
        if (r.rcode == int(dns::servfail) && r.option(15) && r.option(15)->size() >= 2 && (*r.option(15))[1] == 22) {
            ++busy;
        }
    }
    EXPECT_EQ(busy, extra);
    EXPECT_GE(ns.stats().failed, extra);
    (void)u.close();
}

// close() ends the questions waiting on upstreams at once (the server's stop
// cancels their exchanges, NsExchangeHold: their sockets closed), never at
// the upstreams' timeout. Under the manual clock, which never reaches the
// 60 s of the exchanges' deadlines: NsMaxJobs questions waiting on an
// upstream that answers nothing, close(), and no job left (eventually's net
// of 30 s: a bound of no timeout of the upstream). Before (70bff38ca) the
// stop reached nothing that waited: every job waited out its deadline
TEST(DnsComplexity_Tests, CloseEndsTheQuestionsWaitingOnUpstreams) {
    async::manual_clock clock;
    clock.install();
    dns_test::Behaviour b;
    b.drop = 1 << 30;   // answers nothing
    dns_test::Server up(b);
    ASSERT_TRUE(up.ok());
    dns::name_server ns;
    forward_all(ns, dns::options{.servers = {sgcl::string(up.address())}, .timeout = 60s, .attempts = 1});
    ns.max_pending_per_address = 0;   // the server's bound alone, from one address
    {
        Served s(ns);
        ASSERT_TRUE(s.ok());
        auto u = net::udp::connect(sgcl::string(s.address())).value();
        const int total = int(nd::NsMaxJobs);
        for (int i = 0; i < total; ++i) {
            auto q = query_bytes({.name = "c" + std::to_string(i) + ".example.test.", .type = 1, .id = uint16_t(i)});
            ASSERT_TRUE(u.send(span<const byte>(reinterpret_cast<const byte*>(q.data()), q.size())));
        }
        ASSERT_TRUE(test_wait::eventually([&] { return b.udp_queries.load() >= total; }));   // every question waits on the upstream
        EXPECT_GE(live_jobs(), size_t(total));
        s.ns.close();
        EXPECT_TRUE(no_jobs_left()) << live_jobs() << " jobs left after close()";
        (void)u.close();
    }
}

// C2: a question waiting on its upstream over TCP holds its own bytes, not a
// response buffer of 64 KB (the response is written into the worker's
// scratch when it comes, and kept at its own size). 32 questions in flight on
// one connection: the byte buffers grow by the questions' copies (about 50 B
// each in a slot of 64 B with its header) and what the exchange keeps, at
// most 1 KB a question; before (f39b3791b) each job had 65535 + 468 B
TEST(DnsComplexity_Tests, AStreamJobHoldsNoResponseBufferWhileItWaits) {
    dns_test::Behaviour b;
    b.drop = 1 << 30;
    dns_test::Server up(b);
    ASSERT_TRUE(up.ok());
    dns::name_server ns;
    forward_all(ns, dns::options{.servers = {sgcl::string(up.address())}, .timeout = 60s, .attempts = 1});
    const NoJobsLeft after_the_server;
    Served s(ns);
    ASSERT_TRUE(s.ok());
    auto c = net::tcp::connect(sgcl::string(s.address())).value();
    ASSERT_TRUE(no_jobs_left());
    auto [bytes0, objects0] = byte_buffers();
    constexpr int m = 32;
    for (int i = 0; i < m; ++i) {
        auto q = query_bytes({.name = "w" + std::to_string(i) + ".example.test.", .type = 1, .id = uint16_t(i)});
        std::vector<uint8_t> framed = {uint8_t(q.size() >> 8), uint8_t(q.size())};
        framed.insert(framed.end(), q.begin(), q.end());
        ASSERT_TRUE(c.write(span<const byte>(reinterpret_cast<const byte*>(framed.data()), framed.size())));
    }
    ASSERT_TRUE(waited_for([&] { return b.udp_queries.load() >= m; }));   // every job waits on the upstream
    auto [bytes1, objects1] = byte_buffers();
    const size_t per = bytes1 > bytes0 ? (bytes1 - bytes0) / m : 0;
    EXPECT_LE(per, 1024u) << "bytes a question waiting on its upstream holds";
    (void)c.close();
}

// C3: the cache is bounded by bytes (64 MB, NsCacheBytes), not only by
// answers: 1300 answers of about 61 KB each (79 MB), asked through a
// forwarder, leave at most 64 MiB / 61 000 B = 1100 of them cached. Before
// (6b315782b) the cache counted answers alone and kept all 1300 (cache_size
// 100000 of 64 KB: 6.4 GB)
TEST(DnsComplexity_Tests, TheCacheIsBoundedByBytes) {
    std::string text = "$ORIGIN big.test.\n@ 60 SOA ns h 1 2 3 4 60\n";
    for (int r = 0; r < 15; ++r) {   // 15 TXT records of 16 strings of 252 B: about 61 KB an answer
        text += "* 300 TXT";
        for (int k = 0; k < 16; ++k) {
            text += " \"" + std::string(250, char('a' + (r + k) % 26)) + std::to_string(r % 10) + std::to_string(k % 10) + "\"";
        }
        text += "\n";
    }
    dns::name_server authority;
    authority.put_zone(dns::zone::parse(sgcl::string(text)).value());
    Served a(authority);
    ASSERT_TRUE(a.ok());
    dns::name_server ns;
    forward_all(ns, dns::options{.servers = {sgcl::string("tcp://" + a.address())}, .timeout = 10s, .attempts = 1});
    Served s(ns);
    ASSERT_TRUE(s.ok());
    constexpr int n = 1300;
    for (int i = 0; i < n; ++i) {
        auto r = ask_tcp(s.port, {.name = "n" + std::to_string(i) + ".big.test.", .type = 16});
        ASSERT_TRUE(r.ok) << i;
        ASSERT_EQ(r.answer.answers.size(), 15u) << i;
    }
    const size_t entries = ns.stats().cache_entries;
    EXPECT_GT(entries, 0u);
    EXPECT_LE(entries, (size_t(64) << 20) / 61000) << "answers of 61 KB the cache keeps";
}

// C4: response rate limiting keeps a table of fixed size (NsRrlSlots, made at
// its first use): n and 4n spoofed (network, name) pairs leave the same
// memory, nothing grows with the keys a flood makes up (the bound 1 B a pair
// is the least the meter takes). Before (24333324b) every key made a bucket of
// a hash map, swept only past 100000 and only of those idle 60 s
TEST(DnsComplexity_Tests, RateLimitingHoldsAFixedTable) {
    static nd::NsRrl rrl;   // one table across the calls, as a server's (its first use, unmeasured, makes it)
    static size_t made = 0;   // every call's keys new: none a former call left in the table
    auto gen = [](size_t n) {
        std::vector<std::pair<net::ip_address, nd::DnsName>> keys;
        keys.reserve(n);
        for (size_t i = 0; i < n; ++i, ++made) {
            nd::DnsName name;
            nd::dns_name_from_text("r" + std::to_string(made) + ".example.test.", name);
            keys.emplace_back(net::ip_address::v4(10, uint8_t(made >> 16), uint8_t(made >> 8), 1), name);
        }
        return keys;
    };
    auto f = [](const std::vector<std::pair<net::ip_address, nd::DnsName>>& keys) {
        for (const auto& [a, name] : keys) {
            (void)nd::ns_rrl(rrl, 5, a, name, 0);
        }
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 20000, .peak_per_unit = 1, .allocated_per_unit = 1, .which = memory_linearity::memory::unmanaged});
}

// M1: a catalog zone's members (RFC 9432) are deduplicated and compared with
// the ones before through keyed hash sets, and the added ones put into the
// server in one new set of its zones: a catalog of 4n members costs about 4
// times one of n. Before (5b9e6fa55) each member was searched for in vectors
// (std::find, O(n) each) and published alone (a copy of every origin and a
// new index each): quadratic. Members of no primary: each one's first
// refresh fails at once, and its loop ends at once, the server's state
// marked closed before the call. The work a member costs is then one path
// whatever the threads do: with the state open, a member whose task reached
// its loop before ns_stop_secondaries came to it waited in a select (a
// timer, the poke's receive, the stop's callback) and was woken, about 30.5
// thousand instructions, and one the stop came to first ended at once, 17.5
// thousand (counted, 2000 members each way, 2026-11-01). Which a member took
// was the race of the main thread's stop with the workers, so the least work
// of five calls at n could be the cheap path's and at 4n the other's: up to
// 4 x 30.5 / 17.5, 7.0 (measured 6.4 to 7.7), against the 6.66 seen on a busy
// machine (base 50add1a81, 1 run of 10), where a ratio of 4.0 to 4.7 was the
// rule
#include <src/net/dns_server/detail/transfer.h>

TEST(DnsComplexity_Tests, CatalogMembersInOnePass) {
    struct Catalog {
        tracked_ptr<nd::NsState> st;
        tracked_ptr<nd::NsSettings> cfg;
        tracked_ptr<nd::NsSecondary> sec;
        dns::zone z;
        tracked_ptr<std::atomic<size_t>> refreshed = make_tracked<std::atomic<size_t>>(0);   // shared with on_error
    };
    EXPECT_LINEAR(
        [](size_t n) {
            std::string text = "$ORIGIN cat.invalid.\n@ 0 SOA invalid. invalid. 1 3600 600 2147483646 0\n@ 0 NS invalid.\nversion 0 TXT \"2\"\n";
            for (size_t i = 0; i < n; ++i) {
                text += "m" + std::to_string(i) + ".zones 0 PTR z" + std::to_string(i) + ".test.\n";
            }
            Catalog c;
            c.st = make_tracked<nd::NsState>();
            c.cfg = make_tracked<nd::NsSettings>();
            c.cfg->on_error = [refreshed = c.refreshed](const sgcl::string&) { refreshed->fetch_add(1); };   // the members' failed refreshes: counted, no lines
            c.sec = make_tracked<nd::NsSecondary>();   // a catalog of no primary
            nd::dns_name_from_text("cat.invalid.", c.sec->origin);
            c.sec->lower = c.sec->origin;
            c.sec->catalog = true;
            c.sec->meta = make_tracked<nd::NsZoneMeta>();
            c.sec->meta->secondary = c.sec;
            c.z = dns::zone::parse(sgcl::string(text)).value();
            c.st->closed.store(true);   // each member's loop ends at once: one path a member, whatever the scheduling
            return c;
        },
        [](const Catalog& c) {
            nd::ns_catalog_apply(c.st, c.cfg, c.sec, c.z);
            EXPECT_EQ(c.st->zones.load()->origins.size(), c.z.size() - 3);   // a member each (the SOA, NS and version are no members)
            nd::ns_stop_secondaries(*c.st);
            // the members' first refreshes (a task each) all inside the call:
            // ended in or after it as the workers came to them, they made the
            // ratio of two calls a matter of scheduling (8.5 seen once on a
            // loaded machine, 2026-10-17); a net of 30 s
            for (auto end = sgcl::clock::now() + 30s; c.refreshed->load() < c.z.size() - 3 && sgcl::clock::now() < end;) {
                std::this_thread::sleep_for(1ms);
            }
            EXPECT_EQ(c.refreshed->load(), c.z.size() - 3);
        },
        linearity::Options{.n = 1000, .max_n = size_t(1) << 15});
}

// M2: an UPDATE whose prerequisite fails costs what its message asks, not
// the zone: the prerequisites are checked against the version's index before
// anything of the zone is copied. The zone grows (n, 4n records), the message
// stays one prerequisite ("nothere" in use, RFC 2136 §2.4.4, refused with
// NXDOMAIN): the work stays about the same (at most twice; a lookup is
// O(log n)). Before (b09e1e955) the whole zone went into ordered maps first,
// under the server's lock: the work grew with the zone
TEST(DnsComplexity_Tests, ARefusedUpdateCostsNoCopyOfTheZone) {
    struct Update {
        tracked_ptr<nd::NsState> st;
        tracked_ptr<nd::NsSettings> cfg;
        tracked_ptr<nd::NsJob> job;
    };
    EXPECT_LINEAR(
        [](size_t n) {
            Update u;
            u.st = make_tracked<nd::NsState>();
            u.cfg = make_tracked<nd::NsSettings>();
            u.cfg->update_clients = net::ip_set(sgcl::string("127.0.0.0/8"));
            sgcl::vector<dns::record> records = a_records(n, "h");
            dns::zone z("dyn.test.", records);
            nd::DnsName lower;
            nd::dns_name_from_text("dyn.test.", lower);
            {
                std::lock_guard g(u.st->m);
                nd::ns_publish_view(*u.st, lower, net::ip_set(), true, z, make_tracked<nd::NsZoneMeta>());
            }
            std::vector<uint8_t> m(512);
            nd::DnsWriter w(m.data(), m.size());
            nd::DnsHeader h;
            h.id = 1;
            h.flags = 5 << 11;
            h.questions = 1;
            h.answers = 1;   // the prerequisite
            w.header(h);
            w.question(lower, 6, 1);
            nd::DnsName nothere;
            nd::dns_name_from_text("nothere.dyn.test.", nothere);
            w.record_begin(nothere, 255, 255, 0, false);   // class ANY, type ANY: the name is in use
            w.record_end();
            m.resize(w.size());
            nd::NsFaceInfo face;
            face.transport = 1;
            face.client = net::endpoint(net::ip_address::v4(127, 0, 0, 1), 5353);
            std::vector<uint8_t> out(1024);
            size_t got = 0;
            nd::NsQueryContext qc;
            nd::DnsRequest q;
            EXPECT_EQ(nd::ns_handle(u.st, u.cfg, face, m.data(), m.size(), out.data(), out.size(), got, qc, q), nd::NsNext::update);
            u.job = nd::ns_job(u.st, u.cfg, q, qc);
            return u;
        },
        [](const Update& u) {
            // 64 refusals in one task: one handoff to the scheduler a call,
            // so that its cost (a waiter's spin, longer on a loaded machine)
            // is not what the ratio compares (2026-10-17: failed once in a
            // shuffled run on a loaded machine with a single refusal a call)
            const size_t size = [](tracked_ptr<nd::NsJob> j) -> async::task<size_t> {
                size_t n = 0;
                for (int i = 0; i < 64; ++i) {
                    n = co_await nd::ns_update(j);
                }
                co_return n;
            }(u.job).wait();
            ASSERT_GE(size, 12u);
            EXPECT_EQ(int(u.job->out[3]) & 15, int(dns::nxdomain));
        },
        linearity::Options{.n = 1000, .max_ratio = 2, .max_n = size_t(1) << 16});
}

namespace {
    // An UPDATE of dyn.test. (opcode 5, its SOA question, EDNS) changing nothing
    std::vector<uint8_t> empty_update(uint16_t id) {
        return query_bytes({.name = "dyn.test.", .type = 6, .id = id, .rd = false, .opcode = 5});
    }

    // A server's state and settings served over UDP on 127.0.0.1 (white box:
    // the test holds the UPDATE lock as an UPDATE building its version does)
    struct WhiteBoxUdp {
        tracked_ptr<nd::NsState> st = make_tracked<nd::NsState>();
        net::udp::socket u;
        async::task<expected<void, io::error>> task;

        void serve(const tracked_ptr<nd::NsSettings>& cfg) {
            u = net::udp::bind("127.0.0.1:0").value();
            task = async::spawn(nd::ns_serve_udp(st, cfg, u));
        }

        void stop() {
            st->shutting_down.store(true);
            (void)u.close();
            (void)task.wait();
        }
    };

    // Waits (a net of 30 s) until the server holds n jobs
    bool jobs_reach(nd::NsState& st, size_t n) {
        for (auto end = sgcl::clock::now() + 30s; sgcl::clock::now() < end;) {
            if (st.jobs.load() == n) {
                return true;
            }
            std::this_thread::sleep_for(1ms);
        }
        return st.jobs.load() == n;
    }
}

// R1: an UPDATE refused by what needs no zone (its client not in
// update_clients here) is answered as it comes: it takes no job and never
// waits for the UPDATE lock. The lock held (an allowed UPDATE building its
// version, O(zone)), NsMaxJobs + 50 UPDATEs from a client not allowed: each
// REFUSED at once, no job held, and the zone's queries answered. Before
// (8bafe8879) each waited for the lock holding a job: 1000 held, the last 50
// SERVFAIL, and every resolution and transfer after them SERVFAIL until the
// build ended
TEST(DnsComplexity_Tests, RefusedUpdatesNeverWaitForTheUpdateLock) {
    WhiteBoxUdp s;
    dns::zone z = dns::zone::parse("$ORIGIN dyn.test.\n@ 60 SOA ns h 10 1 1 600 60\n@ 60 NS ns\nns 60 A 192.0.2.1\nwww 60 A 192.0.2.80\n").value();
    nd::DnsName lower;
    nd::dns_name_from_text("dyn.test.", lower);
    {
        std::lock_guard g(s.st->m);
        nd::ns_publish_view(*s.st, lower, net::ip_set(), true, z, make_tracked<nd::NsZoneMeta>());
    }
    tracked_ptr<nd::NsSettings> cfg = make_tracked<nd::NsSettings>();
    cfg->update_clients = net::ip_set(sgcl::string("192.0.2.0/24"));   // not the test's 127.0.0.1
    ASSERT_TRUE(s.st->updating.try_lock());
    s.serve(cfg);
    auto c = net::udp::connect(s.u.local_endpoint().to_string()).value();
    const size_t total = nd::NsMaxJobs + 50;
    for (size_t i = 0; i < total; ++i) {
        auto m = empty_update(uint16_t(i));
        ASSERT_TRUE(c.send(span<const byte>(reinterpret_cast<const byte*>(m.data()), m.size())));
    }
    auto q = query_bytes({.name = "www.dyn.test.", .type = 1, .id = 0xFFFF});
    ASSERT_TRUE(c.send(span<const byte>(reinterpret_cast<const byte*>(q.data()), q.size())));
    size_t refused = 0;
    bool answered = false;
    c.set_read_deadline(sgcl::clock::now() + 30s);   // a net: every answer comes at once
    std::vector<uint8_t> in(2048);
    while (refused < total || !answered) {
        auto n = c.receive(span<byte>(reinterpret_cast<byte*>(in.data()), in.size()));
        if (!n) {
            break;
        }
        Reply r = read_reply(in.data(), *n);
        if (r.header.id == 0xFFFF) {
            answered = r.rcode == int(dns::noerror) && r.data(dns::type::a) == std::vector<std::string>{"192.0.2.80"};
        } else if (r.rcode == int(dns::refused)) {
            ++refused;
        }
    }
    EXPECT_EQ(refused, total);
    EXPECT_TRUE(answered);
    EXPECT_TRUE(jobs_reach(*s.st, 0)) << s.st->jobs.load() << " jobs held";   // a resolution has all NsMaxJobs
    s.st->updating.unlock();
    (void)c.close();
    s.stop();
}

// R1: the UPDATEs of allowed clients held at once are capped (NsMaxUpdates,
// the one building and those waiting for it): past the cap SERVFAIL at once,
// EDE 0, so even they cannot take the server's jobs. The lock held, 50
// allowed UPDATEs: 50 - NsMaxUpdates SERVFAIL at once, NsMaxUpdates jobs
// held; the lock given back, those answered and no job left
TEST(DnsComplexity_Tests, AllowedUpdatesWaitingAreCapped) {
    WhiteBoxUdp s;
    dns::zone z = dns::zone::parse("$ORIGIN dyn.test.\n@ 60 SOA ns h 10 1 1 600 60\n@ 60 NS ns\nns 60 A 192.0.2.1\n").value();
    nd::DnsName lower;
    nd::dns_name_from_text("dyn.test.", lower);
    {
        std::lock_guard g(s.st->m);
        nd::ns_publish_view(*s.st, lower, net::ip_set(), true, z, make_tracked<nd::NsZoneMeta>());
    }
    tracked_ptr<nd::NsSettings> cfg = make_tracked<nd::NsSettings>();
    cfg->update_clients = net::ip_set(sgcl::string("127.0.0.0/8"));
    ASSERT_TRUE(s.st->updating.try_lock());
    s.serve(cfg);
    auto c = net::udp::connect(s.u.local_endpoint().to_string()).value();
    constexpr size_t total = 50;
    static_assert(total > nd::NsMaxUpdates);
    for (size_t i = 0; i < total; ++i) {
        auto m = empty_update(uint16_t(i));
        ASSERT_TRUE(c.send(span<const byte>(reinterpret_cast<const byte*>(m.data()), m.size())));
    }
    size_t busy = 0, done = 0;
    c.set_read_deadline(sgcl::clock::now() + 30s);   // a net: the answers past the cap come at once
    std::vector<uint8_t> in(2048);
    auto read = [&] {
        auto n = c.receive(span<byte>(reinterpret_cast<byte*>(in.data()), in.size()));
        if (!n) {
            return false;
        }
        Reply r = read_reply(in.data(), *n);
        if (r.rcode == int(dns::servfail) && r.option(15) && r.option(15)->size() >= 2 && (*r.option(15))[1] == 0) {
            ++busy;
        } else if (r.rcode == int(dns::noerror)) {
            ++done;
        }
        return true;
    };
    while (busy + done < total - nd::NsMaxUpdates && read()) {
    }
    EXPECT_EQ(busy, total - nd::NsMaxUpdates);
    EXPECT_EQ(done, 0u);
    EXPECT_TRUE(jobs_reach(*s.st, nd::NsMaxUpdates)) << s.st->jobs.load() << " jobs held";
    EXPECT_EQ(s.st->updates.load(), nd::NsMaxUpdates);
    s.st->updating.unlock();
    while (busy + done < total && read()) {
    }
    EXPECT_EQ(done, nd::NsMaxUpdates);
    EXPECT_TRUE(jobs_reach(*s.st, 0)) << s.st->jobs.load() << " jobs held";
    EXPECT_EQ(s.st->updates.load(), 0u);
    (void)c.close();
    s.stop();
}

// A list keeps its entries, index, names and lines in managed memory
// (DESIGN 886): the plain memory a blocklist of 500 names keeps, held (on
// the base, ef05910dd, its tables in std containers, some 40 B a name)
TEST(DnsBlocklistMemory, AListKeepsItsTablesInManagedMemory) {
    std::string text;
    for (int k = 0; k < 500; ++k) {
        text += "0.0.0.0 ads" + std::to_string(k) + ".example.test\n";
    }
    const sgcl::string list{std::string_view(text)};
    EXPECT_LT(plain_bytes_per_object("blocklist of 500 names", 50, [&](size_t) { return dns::blocklist::parse(list); }), 512.0);
}

// flush_cache(name) keeps the newest flush of each name, through an index
// by name, and drops a name's subtree when the name is flushed: a cached
// answer looks up its name's ancestors, O(labels log n), whatever the
// number of flushes. On 34ecd489d every flush was appended and every cached
// answer walked all of them for 48 hours under the server's mutex (the
// module review's D7): the work of an answer after 4n flushes of distinct
// names was 4 times that after n. Counted (instructions, the least of five),
// the ratio held below 2: a scan reads 4, the index's lookups add a level
// of the tree or two
namespace {
    nd::DnsName flush_name(const std::string& text) {
        nd::DnsName name;
        EXPECT_TRUE(nd::dns_name_from_text(text, name)) << text;
        nd::dns_name_lower(name);
        return name;
    }

    // The work of 2000 lookups of an answer's name after n flushes of other names
    uint64_t answer_work_after(size_t n) {
        tracked_ptr<nd::NsState> st = make_tracked<nd::NsState>();
        const time_point t0 = sgcl::clock::now();
        for (size_t i = 0; i < n; ++i) {
            st->flush(flush_name("h" + std::to_string(i) + ".flushed.example.test."), t0);
        }
        EXPECT_EQ(st->flushes.load(), n);
        const nd::DnsName asked = flush_name("www.asked.example.test.");
        uint64_t least = UINT64_MAX;
        linearity::InstructionCounter counter;
        for (int round = 0; round < 5; ++round) {
            uint64_t a = 0, b = 0;
            if (!counter.read(a)) {
                return 0;
            }
            size_t hits = 0;
            for (int k = 0; k < 2000; ++k) {
                hits += st->flushed_since(asked, t0) ? 1 : 0;
            }
            (void)counter.read(b);
            EXPECT_EQ(hits, 0u);
            least = std::min(least, b - a);
        }
        return least;
    }
}

TEST(DnsComplexity_Tests, AFlushCostsACachedAnswerItsLabels) {
    const uint64_t at_n = answer_work_after(5000);
    const uint64_t at_4n = answer_work_after(20000);
    if (at_n == 0) {
        GTEST_SKIP() << "no instruction counter on this machine";
    }
    EXPECT_LT(double(at_4n) / double(at_n), 2.0) << at_n << " instructions at n, " << at_4n << " at 4n";
}

// The flushes kept: one a name, the newest; a flush of an ancestor drops its
// subtree's; what each covers is the cached answers stored up to its time
TEST(DnsComplexity_Tests, AFlushKeepsOneEntryAName) {
    tracked_ptr<nd::NsState> st = make_tracked<nd::NsState>();
    const time_point t0 = sgcl::clock::now();
    const time_point t1 = t0 + 1 * second;
    const time_point t2 = t0 + 2 * second;
    for (int i = 0; i < 100; ++i) {
        st->flush(flush_name("a.example.test."), t0);
    }
    EXPECT_EQ(st->flushes.load(), 1u);
    st->flush(flush_name("b.example.test."), t1);
    st->flush(flush_name("c.b.example.test."), t1);
    EXPECT_EQ(st->flushes.load(), 3u);
    EXPECT_TRUE(st->flushed_since(flush_name("x.a.example.test."), t0));     // stored at the flush: covered
    EXPECT_FALSE(st->flushed_since(flush_name("x.a.example.test."), t1));    // stored after it
    EXPECT_TRUE(st->flushed_since(flush_name("d.c.b.example.test."), t1));
    EXPECT_FALSE(st->flushed_since(flush_name("example.test."), t0));        // an ancestor of a flushed name is not
    EXPECT_FALSE(st->flushed_since(flush_name("ab.example.test."), t0));     // nor a name that only ends alike
    // the ancestor's flush: its subtree's entries dropped, the subtree covered by it
    st->flush(flush_name("example.test."), t2);
    EXPECT_EQ(st->flushes.load(), 1u);
    EXPECT_TRUE(st->flushed_since(flush_name("d.c.b.example.test."), t2));
    EXPECT_TRUE(st->flushed_since(flush_name("example.test."), t2));
    EXPECT_FALSE(st->flushed_since(flush_name("other.test."), t0));
    // past 48 hours a flush covers nothing any more and is dropped at the next
    st->flush(flush_name("late.test."), t2 + 49 * hour);
    EXPECT_EQ(st->flushes.load(), 1u);
    // the root covers every name
    st->flush(flush_name("."), t2 + 50 * hour);
    EXPECT_EQ(st->flushes.load(), 1u);
    EXPECT_TRUE(st->flushed_since(flush_name("any.name.test."), t2 + 50 * hour));
}

// A flush dropped after 48 hours still covers the answers stored before it:
// a cache may keep one longer (a max_ttl above 48 hours, serve_stale's
// window), and on 3bf54c056 such an answer came back once its flush was
// dropped. The newest dropped flush's time is kept: an answer stored at or
// before it is asked again, one stored after it is not touched
TEST(DnsComplexity_Tests, AFlushDroppedAfter48HoursStillCoversOlderAnswers) {
    tracked_ptr<nd::NsState> st = make_tracked<nd::NsState>();
    const time_point t0 = sgcl::clock::now();
    EXPECT_FALSE(st->any_flush());
    st->flush(flush_name("www.example.test."), t0);
    EXPECT_TRUE(st->flushed_since(flush_name("www.example.test."), t0 - 1 * second));
    // 49 hours on: another flush drops the first
    st->flush(flush_name("other.test."), t0 + 49 * hour);
    EXPECT_EQ(st->flushes.load(), 1u);
    EXPECT_TRUE(st->any_flush());
    EXPECT_TRUE(st->flushed_since(flush_name("www.example.test."), t0 - 1 * second));   // still covered
    EXPECT_TRUE(st->flushed_since(flush_name("x.example.test."), t0));                  // at the flush's time: asked again
    EXPECT_FALSE(st->flushed_since(flush_name("www.example.test."), t0 + 1 * second));   // stored after it
    EXPECT_TRUE(st->flushed_since(flush_name("a.other.test."), t0 + 49 * hour));
}
