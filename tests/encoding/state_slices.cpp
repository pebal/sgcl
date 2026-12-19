//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// DESIGN 1069: a slice an encoding type hands out of its state outlives the
// state. Each slice is taken in a frame of its own from an object nothing
// holds after it, the dead stack cleared and two full collections forced:
// the state is swept, and the slice still reads every element intact.
// Before 1069 the slice held only a vector's or a dynamic_array's buffer,
// whose elements the state's sweep destroyed (blank strings, null handles)
// on the sweeping thread while the slice read them. The expected values are
// the inputs' own names and values, as each format's specification reads
// them (RFC 6350 and 5545 3.1 a content line, RFC 4180 a header, RFC 2045
// 5.1 a type's parameters, MS-CFB 2.6 the directory, XML 1.0 3.1 a tag,
// Apple's property list DTD).
#include <tests/types.h>
#include <tests/expected_access.h>

#include <sgcl/core/detail/collected_array.h>
#include <sgcl/encoding/compound_file.h>
#include <sgcl/encoding/content_line.h>
#include <sgcl/encoding/csv.h>
#include <sgcl/encoding/icalendar.h>
#include <sgcl/encoding/mime.h>
#include <sgcl/encoding/plist.h>
#include <sgcl/encoding/vcard.h>
#include <sgcl/encoding/xml.h>

#include <string>
#include <string_view>

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    void collect_all() {
        collector::clear_stack();
        collector::force_collect(true);
        collector::force_collect(true);
    }

    SGCL_NOINLINE slice<const content_line::parameter> params_of_a_dropped_line() {
        auto l = content_line::parse("X;A=1,2;B=\"q\":v");
        EXPECT_TRUE(l);
        return l ? l->params() : slice<const content_line::parameter>();
    }

    SGCL_NOINLINE slice<const string> header_of_a_dropped_reader() {
        csv::reader r(string("name,age\nann,3\n"));
        EXPECT_TRUE(r.read_header());
        return r.header();
    }

    // the header of a reader that read another header after it: the first
    // header's state is dropped by the reader while it lives
    SGCL_NOINLINE slice<const string> header_replaced(csv::reader& r) {
        EXPECT_TRUE(r.read_header());
        slice<const string> first = r.header();
        EXPECT_TRUE(r.read_header());
        return first;
    }

    SGCL_NOINLINE slice<const vcard::property> properties_of_a_dropped_card() {
        auto c = vcard::parse("BEGIN:VCARD\r\nVERSION:4.0\r\nFN:Ann\r\nEND:VCARD\r\n");
        EXPECT_TRUE(c);
        return c ? c->properties() : slice<const vcard::property>();
    }

    constexpr std::string_view Calendar = "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//x//y//EN\r\n"
                                          "BEGIN:VEVENT\r\nUID:1\r\nDTSTAMP:20260101T000000Z\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";

    SGCL_NOINLINE slice<const icalendar::property> properties_of_a_dropped_calendar() {
        auto c = icalendar::parse(Calendar);
        EXPECT_TRUE(c);
        return c ? c->properties() : slice<const icalendar::property>();
    }

    SGCL_NOINLINE slice<const icalendar> components_of_a_dropped_calendar() {
        auto c = icalendar::parse(Calendar);
        EXPECT_TRUE(c);
        return c ? c->components() : slice<const icalendar>();
    }

    SGCL_NOINLINE slice<const mime::parameter> params_of_a_dropped_type() {
        auto m = mime::parse("text/plain; charset=utf-8; format=flowed");
        EXPECT_TRUE(m);
        return m ? m->params() : slice<const mime::parameter>();
    }

    SGCL_NOINLINE slice<const compound_file::entry> entries_of_a_dropped_file() {
        compound_file_writer w;
        vector<byte> a(3, byte{1});
        vector<byte> b(5, byte{2});
        EXPECT_TRUE(w.add_storage("d"));
        EXPECT_TRUE(w.add_stream("d/b", std::move(b)));
        EXPECT_TRUE(w.add_stream("a", std::move(a)));
        auto bytes = w.to_bytes();
        EXPECT_TRUE(bytes);
        if (!bytes) {
            return {};
        }
        auto f = compound_file::read(*bytes);
        EXPECT_TRUE(f);
        return f ? f->entries() : slice<const compound_file::entry>();
    }

    SGCL_NOINLINE slice<const xml::attr> attributes_of_a_dropped_element() {
        auto x = xml::parse("<r a=\"1\" b=\"2\"><x/><y/></r>");
        EXPECT_TRUE(x);
        return x ? x->attributes() : slice<const xml::attr>();
    }

    SGCL_NOINLINE slice<const xml> children_of_a_dropped_element() {
        auto x = xml::parse("<r a=\"1\" b=\"2\"><x/><y/></r>");
        EXPECT_TRUE(x);
        return x ? x->children() : slice<const xml>();
    }

    SGCL_NOINLINE slice<const xml::attr> attributes_of_a_dropped_token() {
        xml::reader r(string("<r a=\"1\" b=\"2\"/>"));
        auto t = r.next();
        EXPECT_TRUE(t && t->type() == xml::token::kind::start_element);
        return t ? t->attributes() : slice<const xml::attr>();
    }

    constexpr std::string_view PlistText = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict>"
                                           "<key>k</key><array><string>a</string><string>b</string></array>"
                                           "<key>n</key><integer>7</integer></dict></plist>";

    SGCL_NOINLINE slice<const plist::member> members_of_a_dropped_plist(bool binary) {
        auto p = plist::parse(PlistText);
        EXPECT_TRUE(p);
        if (!p) {
            return {};
        }
        if (binary) {
            vector<byte> b = p->to_binary();
            auto q = plist::parse(span<const byte>(b.data(), b.size()));
            EXPECT_TRUE(q);
            return q ? q->members() : slice<const plist::member>();
        }
        return p->members();
    }

    SGCL_NOINLINE slice<const plist> elements_of_a_dropped_plist(bool binary) {
        auto p = plist::parse(PlistText);
        EXPECT_TRUE(p);
        if (!p) {
            return {};
        }
        if (binary) {
            vector<byte> b = p->to_binary();
            auto q = plist::parse(span<const byte>(b.data(), b.size()));
            EXPECT_TRUE(q);
            return q ? (*q)["k"].elements() : slice<const plist>();
        }
        return (*p)["k"].elements();
    }

    SGCL_NOINLINE slice<const plist> elements_of_a_made_array() {
        vector<plist> v{plist(string("a")), plist(string("b"))};
        return plist::array(v).elements();
    }

    SGCL_NOINLINE slice<const plist::member> members_of_a_made_dictionary() {
        vector<plist::member> v{plist::member{string("x"), plist(string("1"))}, plist::member{string("y"), plist(string("2"))}};
        return plist::dictionary(v).members();
    }
}

namespace {
    SGCL_NOINLINE slice<const string> slice_of_a_taken_vector() {
        vector<string> v{string("first"), string("second")};
        return sgcl::detail::CollectedArray<string>::taken(v).as_slice();
    }
}

// The library's detail type of the node sites (html, xml): a vector's
// buffer taken over (the vector left empty and usable), a copy, elements made in place,
// the empty array without an owner, the elements alive after the vector
// and the array are gone
TEST(StateSlices_Tests, CollectedArrayTakesCopiesAndMakes) {
    vector<string> v{string("a"), string("b")};
    const string* at = v.data();
    auto a = sgcl::detail::CollectedArray<string>::taken(v);
    EXPECT_TRUE(v.empty());
    EXPECT_EQ(v.capacity(), 0u);
    ASSERT_EQ(a.size(), 2u);
    EXPECT_EQ(a.data(), at);   // the same buffer, nothing moved
    EXPECT_EQ(a[0], "a");
    EXPECT_EQ(a.back(), "b");
    v.push_back(string("c"));   // the vector goes on with a buffer of its own
    EXPECT_EQ(a.size(), 2u);
    EXPECT_EQ(v.size(), 1u);
    auto c = sgcl::detail::CollectedArray<string>::copied(v.data(), v.size());
    EXPECT_EQ(v.size(), 1u);
    ASSERT_EQ(c.size(), 1u);
    EXPECT_EQ(c[0], "c");
    auto m = sgcl::detail::CollectedArray<string>::made(3, [](size_t i) { return string(std::to_string(i)); });
    ASSERT_EQ(m.size(), 3u);
    EXPECT_EQ(m.front(), "0");
    EXPECT_EQ(m[2], "2");
    vector<string> none;
    auto e = sgcl::detail::CollectedArray<string>::taken(none);
    EXPECT_TRUE(e.empty());
    EXPECT_FALSE(e.as_slice().owner());
    EXPECT_TRUE(sgcl::detail::CollectedArray<string>::made(0, [](size_t) { return string(); }).as_slice().empty());
    auto copy = a;   // a copy shares the elements
    EXPECT_EQ(copy.data(), a.data());
    auto s = slice_of_a_taken_vector();
    collect_all();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0], "first");
    EXPECT_EQ(s[1], "second");
}

TEST(StateSlices_Tests, ContentLineParamsOutliveTheLine) {
    auto s = params_of_a_dropped_line();
    collect_all();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0].name, "A");
    ASSERT_EQ(s[0].values.size(), 2u);
    EXPECT_EQ(s[0].values[0], "1");
    EXPECT_EQ(s[0].values[1], "2");
    EXPECT_EQ(s[1].name, "B");
    ASSERT_EQ(s[1].values.size(), 1u);
    EXPECT_EQ(s[1].values[0], "q");
}

TEST(StateSlices_Tests, CsvHeaderOutlivesTheReader) {
    auto s = header_of_a_dropped_reader();
    collect_all();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0], "name");
    EXPECT_EQ(s[1], "age");
}

TEST(StateSlices_Tests, CsvHeaderOutlivesTheNextHeader) {
    // RFC 4180 2.4: every record of a file has as many fields
    csv::reader r(string("name,age\nid,size\n"));
    auto s = header_replaced(r);
    collect_all();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0], "name");
    EXPECT_EQ(s[1], "age");
    ASSERT_EQ(r.header().size(), 2u);
    EXPECT_EQ(r.header()[0], "id");
    EXPECT_EQ(r.header()[1], "size");
}

TEST(StateSlices_Tests, VcardPropertiesOutliveTheCard) {
    auto s = properties_of_a_dropped_card();
    collect_all();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0].name(), "VERSION");
    EXPECT_EQ(s[0].value(), "4.0");
    EXPECT_EQ(s[1].name(), "FN");
    EXPECT_EQ(s[1].value(), "Ann");
}

TEST(StateSlices_Tests, IcalendarPropertiesOutliveTheCalendar) {
    auto s = properties_of_a_dropped_calendar();
    collect_all();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0].name(), "VERSION");
    EXPECT_EQ(s[0].value(), "2.0");
    EXPECT_EQ(s[1].name(), "PRODID");
    EXPECT_EQ(s[1].value(), "-//x//y//EN");
}

TEST(StateSlices_Tests, IcalendarComponentsOutliveTheCalendar) {
    auto s = components_of_a_dropped_calendar();
    collect_all();
    ASSERT_EQ(s.size(), 1u);
    EXPECT_EQ(s[0].name(), "VEVENT");
    auto ps = s[0].properties();
    ASSERT_EQ(ps.size(), 2u);
    EXPECT_EQ(ps[0].name(), "UID");
    EXPECT_EQ(ps[0].value(), "1");
}

TEST(StateSlices_Tests, MimeParamsOutliveTheType) {
    auto s = params_of_a_dropped_type();
    collect_all();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0].name, "charset");
    EXPECT_EQ(s[0].value, "utf-8");
    EXPECT_EQ(s[1].name, "format");
    EXPECT_EQ(s[1].value, "flowed");
}

TEST(StateSlices_Tests, CompoundFileEntriesOutliveTheFile) {
    // MS-CFB 2.6.4: the entries in the order of their paths, a storage
    // before what it holds; the root storage is not an entry
    auto s = entries_of_a_dropped_file();
    collect_all();
    ASSERT_EQ(s.size(), 3u);
    EXPECT_EQ(s[0].path, "a");
    EXPECT_FALSE(s[0].storage);
    EXPECT_EQ(s[0].size, 3u);
    EXPECT_EQ(s[1].path, "d");
    EXPECT_TRUE(s[1].storage);
    EXPECT_EQ(s[2].path, "d/b");
    EXPECT_EQ(s[2].size, 5u);
}

TEST(StateSlices_Tests, XmlAttributesOutliveTheElement) {
    auto s = attributes_of_a_dropped_element();
    collect_all();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0].name, "a");
    EXPECT_EQ(s[0].value, "1");
    EXPECT_EQ(s[1].name, "b");
    EXPECT_EQ(s[1].value, "2");
}

TEST(StateSlices_Tests, XmlChildrenOutliveTheElement) {
    auto s = children_of_a_dropped_element();
    collect_all();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0].name(), "x");
    EXPECT_EQ(s[1].name(), "y");
}

TEST(StateSlices_Tests, XmlTokenAttributesOutliveTheToken) {
    auto s = attributes_of_a_dropped_token();
    collect_all();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0].name, "a");
    EXPECT_EQ(s[0].value, "1");
    EXPECT_EQ(s[1].name, "b");
    EXPECT_EQ(s[1].value, "2");
}

TEST(StateSlices_Tests, PlistMembersOutliveTheValue) {
    for (bool binary : {false, true}) {
        auto s = members_of_a_dropped_plist(binary);
        collect_all();
        ASSERT_EQ(s.size(), 2u) << binary;
        EXPECT_EQ(s[0].key, "k");
        EXPECT_EQ(s[0].value.type(), plist::kind::array);
        EXPECT_EQ(s[1].key, "n");
        EXPECT_EQ(s[1].value.type(), plist::kind::integer);
    }
}

TEST(StateSlices_Tests, PlistElementsOutliveTheValue) {
    for (bool binary : {false, true}) {
        auto s = elements_of_a_dropped_plist(binary);
        collect_all();
        ASSERT_EQ(s.size(), 2u) << binary;
        EXPECT_EQ(s[0].as_string(), "a");
        EXPECT_EQ(s[1].as_string(), "b");
    }
}

TEST(StateSlices_Tests, PlistsMadeInCodeOutliveTheValue) {
    auto e = elements_of_a_made_array();
    auto m = members_of_a_made_dictionary();
    collect_all();
    ASSERT_EQ(e.size(), 2u);
    EXPECT_EQ(e[0].as_string(), "a");
    EXPECT_EQ(e[1].as_string(), "b");
    ASSERT_EQ(m.size(), 2u);
    EXPECT_EQ(m[0].key, "x");
    EXPECT_EQ(m[0].value.as_string(), "1");
    EXPECT_EQ(m[1].key, "y");
    EXPECT_EQ(m[1].value.as_string(), "2");
}

TEST(StateSlices_Tests, EmptyEncodingPiecesHaveNoOwner) {
    auto l = content_line::parse("X:v");
    ASSERT_TRUE(l);
    EXPECT_TRUE(l->params().empty());
    EXPECT_FALSE(l->params().owner());
    csv::reader r(string(""));
    EXPECT_TRUE(r.header().empty());
    auto x = xml::parse("<r/>");
    ASSERT_TRUE(x);
    EXPECT_TRUE(x->attributes().empty());
    EXPECT_FALSE(x->attributes().owner());
    EXPECT_TRUE(x->children().empty());
    EXPECT_TRUE(mime().params().empty());
    EXPECT_TRUE(plist().members().empty());
}
