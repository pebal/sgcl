//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// plist. Against Python's plistlib (tools/plist_oracle.py writes
// plist_tests.h): four hundred random property lists of every kind, in the XML
// form and the binary one, read here into what plistlib reads; and both forms
// the library writes of them read back by plistlib itself (the oracle run with
// --canon over a file), the same values. Then the binary form's checks — the
// trailer, the table, the references, a container holding itself, a cut —
// the XML form's refusals, the values, new versions, files.
#include <tests/encoding/common.h>
#include <tests/common/temp_dir.h>
#include <tests/encoding/plist_tests.h>
#include <tests/source_root.h>
#include <tests/encoding/document_values.h>

#include <cstdio>
#include <cstring>
#include <string>

using namespace sgcl::encoding;

namespace {
    std::string canon(const plist& p) {
        char buf[32];
        switch (p.type()) {
            case plist::kind::dictionary: {
                std::string s = "{";
                bool first = true;
                for (const auto& [k, v] : p.members()) {
                    s += first ? "" : ",";
                    first = false;
                    // the key as json.dumps writes it
                    s += std::string(json(k).to_string().as_string_view());
                    s += ":" + canon(v);
                }
                return s + "}";
            }
            case plist::kind::array: {
                std::string s = "[";
                bool first = true;
                for (const auto& e : p.elements()) {
                    s += first ? "" : ",";
                    first = false;
                    s += canon(e);
                }
                return s + "]";
            }
            case plist::kind::string:
                return "s" + std::string(json(*exact_string(p)).to_string().as_string_view());
            case plist::kind::integer:
                return exact_int(p) ? "i" + std::to_string(*exact_int(p)) : "i" + std::to_string(*exact_uint(p));
            case plist::kind::real: {
                double d = *exact_double(p);
                uint64_t b;
                std::memcpy(&b, &d, 8);
                std::snprintf(buf, sizeof buf, "r%016llx", (unsigned long long)b);
                return buf;
            }
            case plist::kind::boolean:
                return *exact_bool(p) ? "b1" : "b0";
            case plist::kind::data:
                return "d" + std::string(hex::encode(*p.as_data()).as_string_view());
            case plist::kind::date: {
                const int64_t ns = p.as_date()->unix_nano();
                return "t" + std::to_string(ns >= 0 ? ns / 1000000000 : -((-ns + 999999999) / 1000000000));
            }
            case plist::kind::uid:
                return "u" + std::to_string(*p.as_uid());
        }
        return "?";
    }

    sgcl::vector<byte> bytes(std::string_view s) {
        return sgcl::vector<byte>(sgcl::from_range, sgcl::span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
    }

    // plistlib's reading of a file, by the oracle
    std::string python_canon(const std::string& path) {
        std::string cmd = "python3 \"" + source_root().string() + "/tools/plist_oracle.py\" --canon \"" + path + "\"";
        FILE* f = popen(cmd.c_str(), "r");
        if (!f) {
            return "!";
        }
        std::string out;
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
            out.append(buf, n);
        }
        pclose(f);
        while (!out.empty() && out.back() == '\n') {
            out.pop_back();
        }
        return out;
    }
}

TEST(Plist_Tests, AsPlistlibReadsIt) {
    size_t n = 0;
    for (const auto& c : plist_oracle::cases) {
        if (!c.xml.empty()) {
            auto x = plist::parse(bytes(c.xml));
            ASSERT_TRUE(x) << c.xml << ": " << x.error().message();
            EXPECT_EQ(canon(*x), c.canon) << c.xml;
        }
        auto b = plist::parse(bytes(c.binary));
        ASSERT_TRUE(b) << c.canon << ": " << b.error().message();
        EXPECT_EQ(canon(*b), c.canon);
        // the two forms the library writes read back here as the same
        EXPECT_EQ(canon(*plist::parse(b->to_binary())), c.canon);
        if (!c.xml.empty()) {
            // (a UID, binary alone, is a dictionary of CF$UID in XML: read
            // back as that dictionary, as plistlib reads it)
            EXPECT_EQ(canon(*plist::parse(string(b->to_xml()))), c.canon) << b->to_xml();
        }
        ++n;
    }
    EXPECT_EQ(n, 405u);
}

TEST(Plist_Tests, PlistlibReadsWhatIsWritten) {
    // a sample of the cases, each form through a file plistlib loads
    const sgcl_test::TempDir temp("sgcl-plist");
    const std::string dir = temp.str();
    size_t k = 0;
    for (const auto& c : plist_oracle::cases) {
        if (k++ % 20) {
            continue;
        }
        auto v = plist::parse(bytes(c.binary)).value();
        const std::string xml_path = dir + "/sgcl_plist_test.xml";
        const std::string bin_path = dir + "/sgcl_plist_test.bin";
        ASSERT_TRUE(v.save(string(xml_path)));
        ASSERT_TRUE(v.save(string(bin_path), plist::format::binary));
        if (c.canon.find("u") == 0 || c.canon.find("\"$top\"") != std::string_view::npos) {
            // a UID has no XML form plistlib reads back as a UID
            EXPECT_EQ(python_canon(bin_path), c.canon);
            continue;
        }
        EXPECT_EQ(python_canon(xml_path), c.canon);
        EXPECT_EQ(python_canon(bin_path), c.canon);
        auto back = plist::load(string(bin_path));
        ASSERT_TRUE(back);
        EXPECT_EQ(*back, v);
    }
}

TEST(Plist_Tests, TheBinaryFormsChecks) {
    const std::string good = std::string(plist_oracle::cases[1].binary);
    // cut anywhere: refused, never read past the bytes
    for (size_t n = 0; n < good.size(); ++n) {
        auto r = plist::parse(bytes(std::string_view(good).substr(0, n)));
        if (n < 8 || std::memcmp(good.data(), "bplist00", 8) != 0) {
            continue;
        }
        EXPECT_FALSE(r) << n;
    }
    auto trailer = [](uint8_t osize, uint8_t rsize, uint64_t count, uint64_t top, uint64_t table) {
        std::string t(6, '\0');
        t += char(osize);
        t += char(rsize);
        for (uint64_t v : {count, top, table}) {
            for (int s = 56; s >= 0; s -= 8) {
                t += char(v >> s);
            }
        }
        return t;
    };
    // an array that holds itself
    std::string self = "bplist00";
    self += "\xa1\x00";                   // object 0: an array of one, object 0
    self += char(8);                      // the offset table: object 0 at 8
    self += trailer(1, 1, 1, 0, 10);
    auto r = plist::parse(bytes(self));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::syntax);
    // a reference to no object
    std::string ref = "bplist00\xa1\x05" + std::string(1, char(8)) + trailer(1, 1, 1, 0, 10);
    EXPECT_FALSE(plist::parse(bytes(ref)));
    // a table past the end, a size past 8, a top past the count, an offset into the trailer
    EXPECT_FALSE(plist::parse(bytes("bplist00\x09" + std::string(1, char(8)) + trailer(1, 1, 1, 0, 1000))));
    EXPECT_FALSE(plist::parse(bytes("bplist00\x09" + std::string(1, char(8)) + trailer(9, 1, 1, 0, 9))));
    EXPECT_FALSE(plist::parse(bytes("bplist00\x09" + std::string(1, char(8)) + trailer(1, 1, 1, 1, 9))));
    EXPECT_FALSE(plist::parse(bytes("bplist00\x09" + std::string(1, char(20)) + trailer(1, 1, 1, 0, 9))));
    // the smallest one: a true
    auto t = plist::parse(bytes("bplist00\x09" + std::string(1, char(8)) + trailer(1, 1, 1, 0, 9)));
    ASSERT_TRUE(t) << t.error().message();
    EXPECT_EQ(exact_bool(*t), true);
    // a string's length past the objects
    EXPECT_FALSE(plist::parse(bytes("bplist00\x5f\x13\x7f\xff\xff\xff\xff\xff\xff\xff" + std::string(1, char(8)) + trailer(1, 1, 1, 0, 18))));
    // nesting past 512: arrays of one, each holding the next
    std::string deep = "bplist00";
    std::string offsets;
    const int levels = 600;
    for (int i = 0; i < levels; ++i) {
        offsets += char(uint8_t((deep.size() >> 8) & 0xff));
        offsets += char(uint8_t(deep.size() & 0xff));
        if (i + 1 < levels) {
            deep += "\xa1";
            deep += char(uint8_t((i + 1) >> 8));
            deep += char(uint8_t((i + 1) & 0xff));
        } else {
            deep += "\x09";
        }
    }
    const uint64_t table = deep.size();
    deep += offsets;
    deep += trailer(2, 2, levels, 0, table);
    auto d = plist::parse(bytes(deep));
    ASSERT_FALSE(d);
    EXPECT_EQ(d.error().code(), errc::depth_limit);
}

TEST(Plist_Tests, TheXmlFormsRefusals) {
    for (const char* bad : {"<notplist/>", "<plist><dict><key>a</key></dict></plist>", "<plist><dict><string>x</string></dict></plist>",
                            "<plist><integer>x</integer></plist>", "<plist><real>1.5.5</real></plist>", "<plist><date>2026-13-01T00:00:00Z</date></plist>",
                            "<plist><data>!!</data></plist>", "<plist><foo/></plist>", "<plist><dict><key>a</key><true/><key>a</key><false/></dict></plist>",
                            "<plist><true/><false/></plist>", "<plist><array>text<true/></array></plist>"}) {
        EXPECT_FALSE(plist::parse(string(bad))) << bad;
    }
    // what plistlib reads that is not what it writes
    auto p = plist::parse(string("<plist><array><integer> 0x1F </integer><real>nan</real><date>2026Z</date><data>YW\n Jj</data><string/></array></plist>")).value();
    EXPECT_EQ(exact_int(p[0]), 31);
    EXPECT_TRUE(std::isnan(*exact_double(p[1])));
    EXPECT_EQ(p[2].as_date()->unix_seconds(), 1767225600);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(p[3].as_data()->data()), 3), "abc");
    EXPECT_EQ(exact_string(p[4]), string(""));
    EXPECT_EQ(plist::parse(string("<plist/>"))->type(), plist::kind::dictionary);
}

TEST(Plist_Tests, ValuesAndVersions) {
    plist none;
    EXPECT_EQ(none.type(), plist::kind::dictionary);
    EXPECT_EQ(none.size(), 0u);
    EXPECT_FALSE(exact_string(none));
    EXPECT_EQ(none["x"].size(), 0u);
    EXPECT_EQ(none[size_t(3)].size(), 0u);
    plist big(uint64_t(1) << 63);
    EXPECT_FALSE(exact_int(big));
    EXPECT_EQ(*exact_uint(big), uint64_t(1) << 63);
    EXPECT_EQ(*exact_double(plist(int64_t(-1))), -1.0);
    EXPECT_FALSE(exact_uint(plist(int64_t(-1))));
    auto d = plist::dictionary({{"a", 1}, {"b", 2}, {"a", 3}});
    EXPECT_EQ(d.size(), 2u);
    EXPECT_EQ(d.members()[0].key, "a");
    EXPECT_EQ(*exact_int(d["a"]), 3);
    auto e = d.set("c", true).erase("a").push_back(1);   // push_back of a dictionary: an array of one
    EXPECT_EQ(e.type(), plist::kind::array);
    EXPECT_EQ(e.size(), 1u);
    EXPECT_EQ(exact_string(d.set("b", "x")["b"]), string("x"));
    EXPECT_EQ(d.set("b", "x").members()[1].key, "b");
    EXPECT_EQ(plist::array({1, 2}) , plist::array({1, 2}));
    EXPECT_NE(plist::array({1, 2}), plist::array({2, 1}));
    EXPECT_EQ(plist::dictionary({{"x", 1}, {"y", 2}}), plist::dictionary({{"y", 2}, {"x", 1}}));
    EXPECT_NE(plist(1.0), plist(1));
    // a moved one is a copy of the handle
    plist m = d;
    plist moved = std::move(m);
    EXPECT_EQ(moved, d);
    EXPECT_EQ(m, d);
    // a UID in XML: CF$UID
    EXPECT_NE(plist::uid(5).to_xml().as_string_view().find("<key>CF$UID</key>"), std::string_view::npos);
    // dates to the second in XML, the microsecond in binary
    auto t = sgcl::time::datetime::from_unix_nano(1700000000123456789, sgcl::time::zone::utc());
    EXPECT_EQ(plist::parse(string(plist(t).to_xml()))->as_date()->unix_nano(), 1700000000000000000);
    EXPECT_EQ(plist::parse(plist(t).to_binary())->as_date()->unix_nano(), 1700000000123457000);
    // a carriage return written as a reference: read back as itself
    EXPECT_NE(plist("a\rb").to_xml().as_string_view().find("a&#13;b"), std::string_view::npos);
    EXPECT_EQ(exact_string(*plist::parse(plist("a\r\nb").to_xml())), string("a\r\nb"));
    // the binary form writes an equal scalar once: an array, "x" and 1 (a
    // key "x" too), five objects counted in the trailer as plistlib counts
    {
        auto many = plist::array({"x", "x", 1, 1, plist::dictionary({{"x", "x"}}), 1.0});
        auto b = many.to_binary();
        ASSERT_GE(b.size(), 32u);
        uint64_t objects = 0;
        for (size_t k = b.size() - 24; k < b.size() - 16; ++k) {
            objects = objects << 8 | uint8_t(b[k]);
        }
        EXPECT_EQ(objects, 5u);   // the array, "x", 1, the dictionary, 1.0
        EXPECT_EQ(*plist::parse(b), many);
    }
    // the XML form's markup: a BOM, comments and instructions anywhere, an
    // internal subset, CDATA, references, line ends
    auto marked = plist::parse(string("\xEF\xBB\xBF<?xml version='1.0'?><!-- c --><!DOCTYPE plist [ <!ENTITY e 'x'> ]>"
                                      "<plist version='1.0'><!-- c --><dict><?pi x?><key>a&amp;&#x17C;&#65;</key>"
                                      "<string>1\r\n2\r3<![CDATA[<&\r\n>]]></string></dict></plist><!-- after -->\n"));
    ASSERT_TRUE(marked) << marked.error().message();
    EXPECT_EQ(exact_string((*marked)[string("a&\xC5\xBC" "A")]), string("1\n2\n3<&\n>"));
    for (const char* bad : {"<plist><string>&nope;</string></plist>", "<plist><string>&#0;</string></plist>", "<plist><string>\x01</string></plist>",
                            "<plist><string>a</strin></plist>", "<plist><array></plist>", "<plist><string>a</string></plist>x", "<plist><string>a",
                            "<plist a=b/>", "<plist><string>\xff</string></plist>", "<!-- x"}) {
        EXPECT_FALSE(plist::parse(string(bad))) << bad;
    }
    EXPECT_EQ(plist::parse(string("<plist><string>\xff</string></plist>")).error().code(), errc::invalid_utf8);
    EXPECT_EQ(plist::parse(string("<plist><string>a")).error().code(), errc::unexpected_end);
    EXPECT_EQ(plist::parse(string("<plist><integer>x</integer></plist>")).error().offset(), 7u);
    // a dictionary of many keys, one given twice past the sixteenth
    {
        std::string d = "<plist><dict>";
        for (int i = 0; i < 40; ++i) {
            d += "<key>k" + std::to_string(i) + "</key><true/>";
        }
        EXPECT_EQ(plist::parse(string(d + "</dict></plist>"))->size(), 40u);
        EXPECT_EQ(plist::parse(string(d + "<key>k30</key><true/></dict></plist>")).error().code(), errc::duplicate_key);
    }
    // dates past a datetime's nanoseconds: refused in both forms
    EXPECT_EQ(plist::parse(string("<plist><date>2262-04-12T00:00:00Z</date></plist>")).error().code(), errc::syntax);
    EXPECT_EQ(plist::parse(string("<plist><date>1677-09-21T00:00:00Z</date></plist>")).error().code(), errc::syntax);
    EXPECT_EQ(plist::parse(string("<plist><date>2262-04-11T00:00:00Z</date></plist>"))->as_date()->unix_seconds(), 9223286400);
    {
        // a binary date: 0x33 and a big-endian double of seconds since 2001
        auto with = [](double s) {
            std::string b = "bplist00\x33";
            uint64_t v;
            std::memcpy(&v, &s, 8);
            for (int k = 56; k >= 0; k -= 8) {
                b += char(v >> k);
            }
            b += char(8);
            std::string t(6, '\0');
            t += char(1);
            t += char(1);
            for (uint64_t x : {uint64_t(1), uint64_t(0), uint64_t(17)}) {
                for (int k = 56; k >= 0; k -= 8) {
                    t += char(x >> k);
                }
            }
            return b + t;
        };
        EXPECT_TRUE(plist::parse(bytes(with(0.0))));
        EXPECT_EQ(plist::parse(bytes(with(1e10))).error().code(), errc::out_of_range);
        EXPECT_EQ(plist::parse(bytes(with(-1.1e10))).error().code(), errc::out_of_range);
    }
    // a file that does not open
    EXPECT_EQ(plist::load("/nonexistent/x.plist").error().code(), errc::io);
}

// A binary date read and written again gives the same bytes (plist_fuzz's
// check): the microseconds read are the ones whose division by 1e6 gives the
// double back, where s * 1e6 rounded was a microsecond off far from 2001 (two
// dates of 1861 the fuzzer found, kept in its seeds, and a sweep of the
// doubles a writer of microseconds makes: near 2001, near 1861, near both
// limits; a model of the reading before, s * 1e6 rounded, wrote other bytes
// for 1190 of the 1861 ones and 2500 of the 2260 ones)
TEST(Plist_Tests, BinaryDatesWrittenAgainByteForByte) {
    auto same_again = [](const sgcl::slice<const byte>& b) {
        auto again = plist::parse(b);
        if (!again) {
            return false;
        }
        const vector<byte> c = again->to_binary();
        return c.size() == b.size() && std::memcmp(c.data(), b.data(), b.size()) == 0;
    };
    for (const char* name : {"regression-date-1861-a", "regression-date-1861-b"}) {
        const std::string path = (source_root() / "tests/encoding/fuzz/seeds/plist" / name).string();
        auto p = plist::load(string(path.c_str()));
        ASSERT_TRUE(p) << name;
        EXPECT_TRUE(same_again(p->to_binary())) << name;
    }
    // a binary property list of one date: 0x33 and a big-endian double of
    // seconds since 2001
    auto with = [](double s) {
        std::string b = "bplist00\x33";
        uint64_t v;
        std::memcpy(&v, &s, 8);
        for (int k = 56; k >= 0; k -= 8) {
            b += char(v >> k);
        }
        b += char(8);
        std::string t(6, '\0');
        t += char(1);
        t += char(1);
        for (uint64_t x : {uint64_t(1), uint64_t(0), uint64_t(17)}) {
            for (int k = 56; k >= 0; k -= 8) {
                t += char(x >> k);
            }
        }
        return b + t;
    };
    size_t bad = 0;
    for (double from : {-1.02e10, -4.427e9, 0.0, 3.2e8, 8.2e9}) {
        for (int64_t k = 0; k < 5000; ++k) {
            const double s = double(int64_t(from * 1e6) + k * 7919) / 1e6;
            const std::string in = with(s);
            if (!same_again(bytes(in))) {
                ++bad;
            }
            // the first reading keeps the written double too
            auto p = plist::parse(bytes(in));
            ASSERT_TRUE(p) << s;
            const vector<byte> b = p->to_binary();
            EXPECT_EQ(std::memcmp(b.data(), in.data(), in.size()), 0) << s;
        }
    }
    EXPECT_EQ(bad, 0u);
}
