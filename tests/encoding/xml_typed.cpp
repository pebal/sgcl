//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A program's own types in XML through describe(field_list&): written and
// read back, read from documents that order and repeat their elements as
// they please, the errors with their paths, the kinds XML has no form for,
// the reader a value at a time, the writer, and Go's xml.Marshal as the
// oracle of what is written. The walks by frames below the calls' first
// levels: the same as the calls, the objects the program lets go of held,
// their memory a level.
#include <tests/common/memory_meter.h>
#include <tests/encoding/held_while_written.h>
#include <tests/encoding/xml_common.h>
#include <tests/encoding/xml_go_tests.h>
#include <tests/expected_access.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/set.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/xml.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>

using namespace sgcl::encoding;
using namespace xml_test;

namespace {
    enum class genre { novel, poetry, essay };

    struct author {
        string first;
        string last;

        void describe(field_list& f) {
            f.add("first", first).attribute();
            f.add("last", last).attribute();
        }

        friend bool operator==(const author&, const author&) = default;
    };

    struct price {
        string currency = "PLN";
        double amount = 0;

        void describe(field_list& f) {
            f.add("currency", currency).attribute();
            f.add("amount", amount).text();
        }

        friend bool operator==(const price&, const price&) = default;
    };

    struct book {
        string id;
        bool available = false;
        string title;
        vector<author> authors;
        optional<price> cost;
        vector<string> tags;
        genre kind = genre::novel;
        int8_t rating = 0;
        uint64_t isbn = 0;
        float weight = 0;
        array<int, 3> dimensions{};
        optional<int> pages;
        optional<string> note;

        void describe(field_list& f) {
            f.add("id", id).attribute().required();
            f.add("available", available).attribute();
            f.add("title", title).required();
            f.add("author", authors);
            f.add("price", cost);
            f.add("tag", tags);
            f.add("genre", kind).names({"novel", "poetry", "essay"});
            f.add("rating", rating);
            f.add("isbn", isbn).omit_empty();
            f.add("weight", weight);
            f.add("dimension", dimensions);
            f.add("pages", pages).attribute();
            f.add("note", note);
        }

        friend bool operator==(const book& a, const book& b) {
            return a.id == b.id && a.available == b.available && a.title == b.title && std::equal(a.authors.begin(), a.authors.end(), b.authors.begin(), b.authors.end())
                && a.cost == b.cost && std::equal(a.tags.begin(), a.tags.end(), b.tags.begin(), b.tags.end()) && a.kind == b.kind && a.rating == b.rating
                && a.isbn == b.isbn && a.weight == b.weight && a.dimensions[0] == b.dimensions[0] && a.dimensions[1] == b.dimensions[1]
                && a.dimensions[2] == b.dimensions[2] && a.pages == b.pages && a.note == b.note;
        }
    };

    struct catalog {
        string name;
        vector<book> books;
        tracked_ptr<catalog> next;

        void describe(field_list& f) {
            f.add("name", name).attribute();
            f.add("book", books);
            f.add("next", next);
        }
    };

    book lalka() {
        book b;
        b.id = "b1";
        b.available = true;
        b.title = "Lalka & <more>";
        b.authors.push_back(author{"Boles\xC5\x82" "aw", "Prus"});
        b.authors.push_back(author{"Jan", "\"Editor\""});
        b.cost = price{"EUR", 9.5};
        b.tags.push_back("classic");
        b.tags.push_back("warsaw");
        b.kind = genre::poetry;
        b.rating = -5;
        b.isbn = 9788373271890ull;
        b.weight = 0.1f;
        b.dimensions = {20, 13, 4};
        b.pages = 700;
        return b;
    }
}

TEST(XmlTyped_Tests, WrittenAndReadBack) {
    book b = lalka();
    auto text = xml::stringify("book", b, xml::pretty);
    ASSERT_TRUE(text.has_value()) << text.error().message().as_string_view();
    EXPECT_EQ(std::string(text->as_string_view()),
        "<book id=\"b1\" available=\"true\" pages=\"700\">\n"
        "  <title>Lalka &amp; &lt;more&gt;</title>\n"
        "  <author first=\"Boles\xC5\x82" "aw\" last=\"Prus\"/>\n"
        "  <author first=\"Jan\" last=\"&quot;Editor&quot;\"/>\n"
        "  <price currency=\"EUR\">9.5</price>\n"
        "  <tag>classic</tag>\n"
        "  <tag>warsaw</tag>\n"
        "  <genre>poetry</genre>\n"
        "  <rating>-5</rating>\n"
        "  <isbn>9788373271890</isbn>\n"
        "  <weight>0.1</weight>\n"
        "  <dimension>20</dimension>\n"
        "  <dimension>13</dimension>\n"
        "  <dimension>4</dimension>\n"
        "</book>");
    auto back = xml::parse<book>(*text);
    ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
    EXPECT_TRUE(*back == b);
    // empty ones: omit_empty, no optional, no elements of a sequence
    book empty;
    empty.id = "e";
    empty.title = "t";
    auto e = xml::stringify("book", empty);
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(std::string(e->as_string_view()), "<book id=\"e\" available=\"false\"><title>t</title><genre>novel</genre><rating>0</rating><weight>0</weight>"
                  "<dimension>0</dimension><dimension>0</dimension><dimension>0</dimension></book>");
    EXPECT_TRUE(value_of(xml::parse<book>(*e)) == empty);
}

// A document orders and repeats its elements as it pleases: the elements
// of a sequence among others, unknown elements and attributes passed over,
// white space around numbers and booleans, CDATA, references
TEST(XmlTyped_Tests, ReadFromWhatDocumentsWrite) {
    auto b = xml::parse<book>(R"(<?xml version="1.0"?>
<!-- a book -->
<book pages=" 12 " id="x" extra="ignored" available="1">
  <tag>a</tag>
  <unknown><deep>ignored</deep></unknown>
  <title><![CDATA[<T>]]> &amp; co</title>
  <tag>b</tag>
  <rating>
    7
  </rating>
  <author first="A" last="B"/>
  <genre> essay </genre>
  <tag>c</tag>
  <weight>1e-3</weight>
  <dimension>1</dimension><dimension>2</dimension><dimension>3</dimension>
  <note></note>
</book>)");
    ASSERT_TRUE(b.has_value()) << b.error().message().as_string_view();
    EXPECT_EQ(b->id, "x");
    EXPECT_TRUE(b->available);
    EXPECT_EQ(b->title, "<T> & co");
    EXPECT_EQ(b->tags.size(), 3u);
    EXPECT_EQ(b->tags[2], "c");
    EXPECT_EQ(b->rating, 7);
    EXPECT_EQ(b->kind, genre::essay);
    EXPECT_EQ(b->weight, 0.001f);
    EXPECT_EQ(b->pages, 12);
    EXPECT_EQ(b->authors.size(), 1u);
    EXPECT_FALSE(b->cost.has_value());
    ASSERT_TRUE(b->note.has_value());
    EXPECT_EQ(*b->note, "");
    // a node read from a tree
    auto tree = xml::parse(string("<author first='F' last='L'/>")).value();
    EXPECT_EQ(value_of(tree.as<author>()), (author{"F", "L"}));
    // namespaces: a field named {uri}local matches whatever the prefix
    struct entry {
        string title;
        string id;
        void describe(field_list& f) {
            f.add("{http://www.w3.org/2005/Atom}title", title);
            f.add("{}id", id).attribute();
        }
    };
    auto a = xml::parse<entry>(string("<a:entry xmlns:a='http://www.w3.org/2005/Atom' id='7'><a:title>T</a:title></a:entry>"));
    ASSERT_TRUE(a.has_value()) << a.error().message().as_string_view();
    EXPECT_EQ(a->title, "T");
    EXPECT_EQ(a->id, "7");
}

TEST(XmlTyped_Tests, Errors) {
    struct Case {
        const char* doc;
        errc code;
        const char* path;
    };
    const Case cases[] = {
        {"<book><title>t</title></book>", errc::missing_field, "/book/@id"},
        {"<book id='1'/>", errc::missing_field, "/book/title"},
        {"<book id='1'><title>t</title><rating>128</rating></book>", errc::out_of_range, "/book/rating"},
        {"<book id='1'><title>t</title><rating>1.5</rating></book>", errc::type_mismatch, "/book/rating"},
        {"<book id='1'><title>t</title><rating>x</rating></book>", errc::type_mismatch, "/book/rating"},
        {"<book id='1' available='yes'><title>t</title></book>", errc::type_mismatch, "/book/@available"},
        {"<book id='1'><title>t</title><genre>drama</genre></book>", errc::type_mismatch, "/book/genre"},
        {"<book id='1'><title><b>t</b></title></book>", errc::type_mismatch, "/book/title"},
        {"<book id='1'><title>t</title><author first='a' last='b'/><author first='c' last='d'/><price currency='X'>cheap</price></book>", errc::type_mismatch, "/book/price/text()"},
        {"<book id='1'><title>t</title><dimension>1</dimension><dimension>2</dimension></book>", errc::type_mismatch, "/book/dimension"},
        {"<book id='1'><title>t</title><dimension>1</dimension><dimension>2</dimension><dimension>x</dimension></book>", errc::type_mismatch, "/book/dimension[3]"},
        {"<book id='1' pages='many'><title>t</title></book>", errc::type_mismatch, "/book/@pages"},
        {"<book id='1'><title>t</title><isbn>-1</isbn></book>", errc::out_of_range, "/book/isbn"},
    };
    for (auto& c : cases) {
        auto r = xml::parse<book>(string(c.doc));
        ASSERT_FALSE(r.has_value()) << c.doc;
        EXPECT_EQ(r.error().code(), c.code) << c.doc << ": " << r.error().message().as_string_view();
        EXPECT_EQ(r.error().path(), c.path) << c.doc << ": " << r.error().message().as_string_view();
        EXPECT_EQ(r.error().offset(), 0u) << c.doc;
        EXPECT_EQ(r.error().line(), 1u) << c.doc;
    }
    // an index into a sequence of records, and the place of the root
    auto nested = xml::parse<catalog>(string("<?xml version='1.0'?>\n<catalog>\n<book id='1'><title>a</title></book>\n<book id='2'><title>b</title><rating>x</rating></book>\n</catalog>"));
    ASSERT_FALSE(nested.has_value());
    EXPECT_EQ(nested.error().path(), "/catalog/book[2]/rating");
    EXPECT_EQ(nested.error().offset(), 22u);
    EXPECT_EQ(nested.error().line(), 2u);
    EXPECT_EQ(nested.error().message(), "2:1 /catalog/book[2]/rating: expected an integer, found \"x\"");
    // a document that is not well formed is that error, not the mapping's
    EXPECT_EQ(error_of(xml::parse<book>(string("<book>"))).code(), errc::unexpected_end);
    // a tree read into a type and a value written have no input text: the
    // path and the words, no place
    auto tree = xml::parse(string("<book id='1'><title>t</title><rating>x</rating></book>")).value();
    EXPECT_EQ(error_of(tree.as<book>()).message(), "/book/rating: expected an integer, found \"x\"");
    EXPECT_EQ(error_of(xml().as<book>()).message(), "no element to read");
    EXPECT_EQ(error_of(xml::stringify("1x", book{})).message(), "/1x: '1x' is not the name of an element");
    EXPECT_EQ(error_of(xml::from("b", tracked_ptr<book>())).message(), "a null value has no element");
}

// What XML has no form for: a map, a tuple, a variant, a list of lists, a
// structure in an attribute; and a cycle through tracked pointers
TEST(XmlTyped_Tests, WhatHasNoForm) {
    struct with_map {
        map<string, int> m;
        void describe(field_list& f) {
            f.add("m", m);
        }
    };
    with_map wm;
    wm.m.insert_or_assign("a", 1);
    auto w = xml::stringify("x", wm);
    ASSERT_FALSE(w.has_value());
    EXPECT_EQ(w.error().code(), errc::unsupported_value);
    EXPECT_EQ(w.error().path(), "/x/m");
    EXPECT_EQ(error_of(xml::parse<with_map>(string("<x><m/></x>"))).code(), errc::type_mismatch);

    struct nested_lists {
        vector<vector<int>> v;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };
    nested_lists nl;
    nl.v.push_back(vector<int>{1});
    EXPECT_EQ(error_of(xml::stringify("x", nl)).code(), errc::unsupported_value);
    // a list is a field's element repeated: as the root it has no element
    auto root_list = xml::stringify("v", vector<int>{1, 2});
    ASSERT_FALSE(root_list.has_value());
    EXPECT_EQ(root_list.error().code(), errc::unsupported_value);
    EXPECT_EQ(root_list.error().message(), "/v: a list has no element of its own in XML: it is a field's element repeated");
    EXPECT_EQ(error_of(xml::parse<vector<int>>(string("<v>1</v>"))).message(),
              "1:1 /v: a list has no element of its own in XML: it is a field's element repeated");

    struct record_attribute {
        author a;
        void describe(field_list& f) {
            f.add("a", a).attribute();
        }
    };
    EXPECT_EQ(error_of(xml::stringify("x", record_attribute{})).code(), errc::unsupported_value);
    EXPECT_EQ(error_of(xml::stringify("1x", author{})).code(), errc::unsupported_value);

    tracked_ptr<catalog> loop = make_tracked<catalog>();
    loop->next = loop;
    auto c = xml::stringify("catalog", *loop);
    ASSERT_FALSE(c.has_value());
    EXPECT_EQ(c.error().code(), errc::unsupported_value);
    // a chain as deep as the limit is fine; its reading too
    tracked_ptr<catalog> chain = make_tracked<catalog>();
    tracked_ptr<catalog> at = chain;
    for (int i = 0; i < 500; ++i) {
        at->next = make_tracked<catalog>();
        at = at->next;
    }
    auto deep = xml::stringify("catalog", *chain);
    ASSERT_TRUE(deep.has_value());
    auto read = xml::parse<catalog>(*deep);
    ASSERT_TRUE(read.has_value()) << read.error().message().as_string_view();
    int n = 0;
    for (auto p = read->next; p; p = p->next) {
        ++n;
    }
    EXPECT_EQ(n, 500);
    // floats that JSON has no text for
    struct special {
        double d = 0;
        void describe(field_list& f) {
            f.add("d", d);
        }
    };
    special s;
    s.d = -INFINITY;
    EXPECT_EQ(value_of(xml::stringify("s", s)), "<s><d>-INF</d></s>");
    EXPECT_TRUE(std::isnan(value_of(xml::parse<special>(string("<s><d>NaN</d></s>"))).d));
    EXPECT_EQ(value_of(xml::parse<special>(string("<s><d>INF</d></s>"))).d, INFINITY);
}

// The reader a value at a time: a document of any length read in the
// memory of one element; an element that is not a T stops the reading
// with its path and the offset of its start
TEST(XmlTyped_Tests, ReaderAndWriter) {
    std::string doc = "<catalog>";
    for (int i = 0; i < 200; ++i) {
        doc += "<book id='b" + std::to_string(i) + "'><title>T" + std::to_string(i) + "</title><rating>" + std::to_string(i % 100) + "</rating></book>";
    }
    std::string bad_at = "<book id='bad'><title>x</title><rating>300</rating></book>";
    size_t bad_offset = doc.size();
    doc += bad_at + "</catalog>";
    xml::reader r(make_tracked<enc_test::dribble>(doc, 7));
    r.next();
    int n = 0;
    while (auto b = r.read<book>()) {
        EXPECT_EQ(b->id, "b" + std::to_string(n));
        ++n;
    }
    EXPECT_EQ(n, 200);
    ASSERT_TRUE(r.last_error().has_value());
    EXPECT_EQ(r.last_error()->code(), errc::out_of_range);
    EXPECT_EQ(r.last_error()->path(), "/book/rating");
    EXPECT_EQ(r.last_error()->offset(), bad_offset);
    EXPECT_FALSE(r.read<book>().has_value());
    EXPECT_FALSE(r.next().has_value());

    sgcl::tracked_ptr out = make_tracked<enc_test::sink>();
    xml::writer w(out);
    book second;
    second.id = "b2";
    second.title = "Second";
    w.start("catalog").value("book", lalka()).value("book", second).end();
    ASSERT_TRUE(w.flush().has_value());
    auto back = xml::parse<catalog>(string(out->text));
    ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
    EXPECT_EQ(back->books.size(), 2u);
    EXPECT_TRUE(back->books[0] == lalka());
    // a map has no form: the mistake is kept, as the writer keeps its others
    struct with_map {
        map<string, int> m;
        void describe(field_list& f) {
            f.add("m", m);
        }
    };
    xml::writer bad(out);
    bad.start("a").value("x", with_map{}).end();
    ASSERT_TRUE(bad.last_error().has_value());
    EXPECT_EQ(bad.last_error()->code(), errc::unsupported_value);
    EXPECT_FALSE(bad.flush().has_value());
}

// The typed async_parse the same: made with its options a temporary,
// started after the full expression that made it
TEST(XmlTyped_Tests, AsyncParseHoldsItsOptions) {
    std::string doc = "<catalog name='c'><book id='1'><title>a</title></book></catalog>";
    auto plain = xml::async_parse<catalog>(make_tracked<enc_test::dribble>(doc, 3));
    auto shallow = xml::async_parse<catalog>(make_tracked<enc_test::dribble>(doc, 3), xml::options{2});
    auto c = sgcl::async::spawn(std::move(plain)).wait();
    ASSERT_TRUE(c);
    EXPECT_EQ(c->books.size(), 1u);
    auto refused = sgcl::async::spawn(std::move(shallow)).wait();
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), errc::depth_limit);
    sgcl::async::scheduler::stop();
}

TEST(XmlTyped_Tests, AsyncForms) {
    auto t = sgcl::async::spawn([]() -> async::task<int> {
        std::string doc = "<catalog name='c'><book id='1'><title>a</title></book><book id='2'><title>b</title></book></catalog>";
        auto c = co_await xml::async_parse<catalog>(make_tracked<enc_test::dribble>(doc, 3));
        if (!c || c->books.size() != 2 || c->name != "c") {
            co_return -1;
        }
        xml::reader r(make_tracked<enc_test::dribble>(doc, 2));
        co_await r.async_next();
        auto b = co_await r.async_read<book>();
        if (!b || b->title != "a") {
            co_return -2;
        }
        co_return 1;
    }());
    EXPECT_EQ(t.wait(), 1);
    sgcl::async::scheduler::stop();
}

// Go's xml.Marshal of the same structures (tools/xml_oracle.go, GoTyped):
// attributes, chardata, nested and repeated elements, escaping, the text
// of booleans and integers
TEST(XmlTyped_Tests, WrittenAsGoWritesIt) {
    struct item {
        string sku;
        int count = 0;
        bool gift = false;
        string text;
        void describe(field_list& f) {
            f.add("sku", sku).attribute();
            f.add("count", count).attribute();
            f.add("gift", gift).attribute();
            f.add("text", text).text();
        }
    };
    struct order {
        int64_t id = 0;
        string customer;
        vector<item> items;
        vector<string> notes;
        uint32_t total = 0;
        void describe(field_list& f) {
            f.add("id", id).attribute();
            f.add("customer", customer);
            f.add("item", items);
            f.add("note", notes);
            f.add("total", total);
        }
    };
    order o;
    o.id = -9007199254740993;
    o.customer = "Kowalski & S\xC3\xB3n <sp. z o.o.>";
    o.items.push_back(item{"A-1", 2, true, "red \"big\" one"});
    o.items.push_back(item{"B'2", 0, false, ""});
    o.notes.push_back("fragile");
    o.notes.push_back("");
    o.total = 4294967295u;
    ASSERT_GE(std::size(GoTyped), 1u);
    auto mine = xml::stringify("order", o);
    ASSERT_TRUE(mine.has_value());
    // Go writes an empty element as a start and an end, escapes '"' and '\''
    // in text as &#34; and &#39;, and an attribute's '\'' as &#39;: the same
    // XML, compared as the tokens a reader gives
    EXPECT_EQ(dump(mine->as_string_view()).tokens, dump(GoTyped[0]).tokens) << mine->as_string_view() << "\n" << GoTyped[0];
    auto back = xml::parse<order>(string(GoTyped[0]));
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->id, o.id);
    EXPECT_EQ(back->customer, o.customer);
    EXPECT_EQ(back->items.size(), 2u);
    EXPECT_EQ(back->items[0].text, o.items[0].text);
    EXPECT_EQ(back->total, o.total);
}

// ---------------------------------------------------------------- the walks by frames (package 1501)

namespace xml_frames {
    using namespace sgcl;
    using namespace sgcl::encoding;

    // The hook of encoding/detail/typed_walks.h for a scope: the typed
    // walks begun in it by frames from their first level (true), or by
    // calls for their first 32 levels (false)
    struct walks_by_frames {
        bool was;
        explicit walks_by_frames(bool on) : was(encoding::detail::typed_walks_by_frames) {
            encoding::detail::typed_walks_by_frames = on;
        }
        ~walks_by_frames() {
            encoding::detail::typed_walks_by_frames = was;
        }
        walks_by_frames(const walks_by_frames&) = delete;
        walks_by_frames& operator=(const walks_by_frames&) = delete;
    };

    enum class shade { red, green, blue };

    struct xtree;

    // A record a mapper writes and reads as the xtree it points to (a
    // value form), described plainly as the element of that pointer
    struct xref {
        tracked_ptr<xtree> t;
        void describe(field_list& f);
    };

    // A level of every kind the frames have: a record with an attribute
    // and a text, a vector kept in place (found by its index), a list kept
    // in place (found by its places), a sequence made apart (dynamic_array)
    // and a set, a fixed array, an optional, a pointer, an enum by its
    // names; a record a mapper's value form reads, a number its
    // representations read
    struct xtree {
        int32_t v = 0;
        string note;
        vector<tracked_ptr<xtree>> kids;
        list<tracked_ptr<xtree>> items;
        dynamic_array<tracked_ptr<xtree>> made;
        set<string> tags;
        std::array<int32_t, 2> two{};
        optional<int32_t> maybe;
        tracked_ptr<xtree> next;
        xref ref;
        double len = 0;
        shade tone = shade::red;

        void describe(field_list& f) {
            f.add("v", v).attribute();
            f.add("note", note).text();
            f.add("kid", kids);
            f.add("item", items);
            f.add("made", made);
            f.add("tag", tags);
            f.add("two", two);
            f.add("maybe", maybe);
            f.add("next", next);
            f.add("ref", ref);
            f.add("len", len);
            f.add("tone", tone).names({"red", "green", "blue"});
        }
    };

    void xref::describe(field_list& f) {
        f.add("t", t);
    }

    // xtree through a mapper, every entry read and written: next through a
    // setter (which refuses a record of v 996) and a getter giving its
    // value, ref through its value form (the xtree it points to), len
    // through a representation (<pt>x</pt> written, <pt>x</pt> or
    // <in>x</in> read)
    mapper<xtree> xtree_mapper() {
        auto as_ref = mapper<xref>([](xref& r, const tracked_ptr<xtree>& t) { r.t = t; }, [](const xref& r) { return r.t; });
        auto length = mapper<double>({{"pt", [](double& v, double x) { v = x; }, [](double v) { return v; }}, {"in", [](double& v, double x) { v = x * 72; }}});
        return mapper<xtree>({
            {"v", &xtree::v, &xtree::v, {.attribute = true}},
            {"note", &xtree::note, &xtree::note, {.text = true}},
            {"kid", &xtree::kids, &xtree::kids},
            {"item", &xtree::items, &xtree::items},
            {"made", &xtree::made, &xtree::made},
            {"tag", &xtree::tags, &xtree::tags},
            {"two", &xtree::two, &xtree::two},
            {"maybe", &xtree::maybe, &xtree::maybe},
            {"next",
             [](xtree& t, const tracked_ptr<xtree>& v) -> expected<void, string> {
                 if (v && v->v == 996) {
                     return unexpected(string("a next of 996"));
                 }
                 t.next = v;
                 return {};
             },
             [](const xtree& t) { return t.next; }},
            {"ref", &xtree::ref, &xtree::ref, as_ref},
            {"len", &xtree::len, &xtree::len, length},
            {"tone", &xtree::tone, &xtree::tone, {.names = {"red", "green", "blue"}}},
        });
    }

    struct xrandom {
        uint64_t s;
        uint32_t next() {
            s ^= s << 13;
            s ^= s >> 7;
            s ^= s << 17;
            return uint32_t(s >> 11);
        }
        uint32_t below(uint32_t n) {
            return next() % n;
        }
    };

    // A tree of at most `budget` nodes going `depth` levels down along one
    // of its slots, the others filled at random as it goes (a test's
    // generator: at most 70 calls deep)
    tracked_ptr<xtree> xtree_of(xrandom& r, uint32_t depth, size_t& budget) {
        tracked_ptr<xtree> t = make_tracked<xtree>();
        --budget;
        t->v = int32_t(r.below(1000));
        if (r.below(3) == 0) {
            t->note = string("n" + std::to_string(r.below(9)));
        }
        t->two = {int32_t(r.below(9)), int32_t(r.below(9))};
        if (r.below(2)) {
            t->maybe = int32_t(r.below(50));
        }
        if (r.below(3) == 0) {
            t->tags.insert(string("t" + std::to_string(r.below(5))));
            t->tags.insert(string("u"));
        }
        if (r.below(4) == 0) {
            t->len = double(r.below(8)) / 2;
        }
        t->tone = shade(r.below(3));
        if (depth == 0 || budget == 0) {
            return t;
        }
        auto child = [&](uint32_t d) { return budget ? xtree_of(r, d, budget) : make_tracked<xtree>(); };
        // the slot the depth goes on, and a shallow sibling now and then
        switch (r.below(6)) {
            case 0:
                t->kids.push_back(child(depth - 1));
                break;
            case 1:
                t->items.push_back(child(depth - 1));
                break;
            case 2:
                t->made = dynamic_array<tracked_ptr<xtree>>(1);
                t->made[0] = child(depth - 1);
                break;
            case 3:
                t->ref.t = child(depth - 1);
                break;
            default:
                t->next = child(depth - 1);
                break;
        }
        if (r.below(4) == 0) {
            t->kids.push_back(child(r.below(3)));
        }
        return t;
    }

    // What a read gives: its value written again, or its failure whole
    std::string xread_outcome(const expected<xtree, xml::error>& r) {
        if (!r) {
            return "error " + std::to_string(int(r.error().code())) + " at " + std::to_string(r.error().offset()) + " " + std::string(r.error().path().as_string_view())
                 + ": " + std::string(r.error().message().as_string_view());
        }
        auto w = xml::stringify("t", *r);
        return w ? std::string(w->as_string_view()) : "unwritable";
    }

    std::string xwrite_outcome(const expected<string, xml::error>& w) {
        if (!w) {
            return "error " + std::to_string(int(w.error().code())) + " " + std::string(w.error().path().as_string_view()) + ": "
                 + std::string(w.error().message().as_string_view());
        }
        return std::string(w->as_string_view());
    }

    // n records, one inside the other through next: the deepest at depth n - 1
    struct xchain {
        int32_t v = 0;
        tracked_ptr<xchain> next;
        void describe(field_list& f) {
            f.add("v", v);
            f.add("next", next);
        }
    };

    tracked_ptr<xchain> xchain_of(size_t n) {
        tracked_ptr<xchain> head;
        for (size_t i = n; i-- > 0;) {
            tracked_ptr<xchain> c = make_tracked<xchain>();
            c->v = int32_t(i);
            c->next = head;
            head = c;
        }
        return head;
    }

    std::string xchain_text(size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += (i ? "<next><v>" : "<c><v>") + std::to_string(i) + "</v>";
        }
        for (size_t i = n; i-- > 0;) {
            t += i ? "</next>" : "</c>";
        }
        return t;
    }

    size_t xchain_length(const xchain& c) {
        size_t n = 1;
        for (const xchain* p = c.next.get(); p; p = p->next.get()) {
            ++n;
        }
        return n;
    }
}

// The frames write and read what the calls write and read, and fail where
// and as the calls fail (the code, the place, the path, the words): trees
// of every kind of level, 1 to 70 levels deep (across the 32 the calls
// serve), whole, cut short and with a byte changed; read from the text and
// from the tree; by their description and through a mapper of a setter
// that refuses, a getter, a value form and representations. The calls are
// the oracle here; the xml typed tests run against the frames by the
// environment's hook (SGCL_TYPED_WALKS_BY_FRAMES=1) hold both to the
// expected values of their own
TEST(XmlTyped_Tests, FramesWriteAndReadAsTheCalls) {
    using namespace xml_frames;
    xrandom r{0x9E3779B97F4A7C15ull};
    const mapper<xtree> m = xtree_mapper();
    size_t texts = 0;
    size_t mapped_failures[2] = {0, 0};
    size_t deep = 0;
    const char changes[] = "x19- ";
    for (uint32_t round = 0; round < 200; ++round) {
        size_t budget = 150;
        const uint32_t depth = 1 + r.below(70);
        tracked_ptr<xtree> t = xtree_of(r, depth, budget);
        deep += depth > 32;
        if (round % 7 == 0) {
            t->v = 996;   // a record the mapper's setter of next refuses, where it is a next
            if (t->next) {
                t->next->v = 996;
            }
        }
        // by the description (way 0) and through the mapper (way 1)
        for (int way = 0; way < 2; ++way) {
            std::string by_calls_w, by_frames_w;
            {
                walks_by_frames hook(false);
                by_calls_w = xwrite_outcome(way ? xml::stringify("t", *t, m) : xml::stringify("t", *t));
            }
            {
                walks_by_frames hook(true);
                by_frames_w = xwrite_outcome(way ? xml::stringify("t", *t, m) : xml::stringify("t", *t));
            }
            ASSERT_EQ(by_frames_w, by_calls_w) << "round " << round << " way " << way;
            ASSERT_EQ(by_calls_w.rfind("error", 0), std::string::npos) << by_calls_w;
            const std::string whole = by_calls_w;
            std::vector<std::string> inputs{whole};
            for (int k = 0; k < 10; ++k) {
                const size_t at = r.below(uint32_t(whole.size()));
                inputs.push_back(whole.substr(0, at));
                std::string changed = whole;
                changed[at] = changes[r.below(sizeof changes - 1)];
                inputs.push_back(changed);
            }
            for (const std::string& in : inputs) {
                ++texts;
                std::string calls, frames, as_calls, as_frames;
                const auto dom = xml::parse(sgcl::string_view(in));
                {
                    walks_by_frames hook(false);
                    calls = xread_outcome(way ? xml::parse(sgcl::string_view(in), m) : xml::parse<xtree>(sgcl::string_view(in)));
                    if (dom) {
                        auto x = way ? dom->as(m) : dom->as<xtree>();
                        mapped_failures[way] += !x;
                        as_calls = xread_outcome(x);
                    }
                }
                {
                    walks_by_frames hook(true);
                    frames = xread_outcome(way ? xml::parse(sgcl::string_view(in), m) : xml::parse<xtree>(sgcl::string_view(in)));
                    if (dom) {
                        as_frames = xread_outcome(way ? dom->as(m) : dom->as<xtree>());
                    }
                }
                ASSERT_EQ(frames, calls) << "round " << round << " way " << way << ": " << in;
                ASSERT_EQ(as_frames, as_calls) << "round " << round << " way " << way << ": " << in;
            }
        }
    }
    // the deep paths reached, and the mapping's failures as well as its
    // reads, both ways
    EXPECT_GT(deep, 100u);
    EXPECT_GT(mapped_failures[0], texts / 100);
    EXPECT_GT(mapped_failures[1], texts / 100);
    std::printf("xml frames against the calls: %zu texts, %zu and %zu refused by the mapping\n", texts, mapped_failures[0], mapped_failures[1]);
}

namespace xml_frames {
    // The view of held_while_written's links for XML: its id by a getter,
    // its stamp by the stamp's value form (a mark's to_json has no form in
    // XML: it is left out)
    mapper_view<held_while_written::held_link> xml_link_view() {
        using held_while_written::held_link;
        using held_while_written::stamp;
        using held_while_written::trigger;
        auto stamp_view = mapper_view<stamp>([](const stamp& s) {
            const auto read_first = s.id;   // read first: the code below may destroy it (DESIGN 1667)
            held_while_written::fire(trigger::value_form, s.id);
            return read_first;
        });
        return mapper_view<held_link>({
            {"id", [](const held_link& l) {
                 const auto read_first = l.id;   // read first: the code below may destroy it (DESIGN 1667)
                 held_while_written::fire(trigger::getter, l.id);
                 return read_first;
             }},
            {"st", &held_link::st, stamp_view},
            {"next", &held_link::next},
            {"tail", &held_link::tail},
        });
    }
}

// The writer by frames, the program's code run inside the writing: a
// getter, then a value form, of a link under the victim lets go of the
// program's last pointer to the victim, whose element the writer still
// owes, and collects. By frames from the first level (the hook) and below
// the calls' 32 levels, the victim's frame past the eight a walk keeps on
// its stack. Nothing of the victim dies while its element is made, the text
// is the chain's as it stood when the writing began, and the victim dies
// once the writing ends. Without the holds the frames kept the object by
// its place alone, in memory the collector does not read, and it died under
// the writing
TEST(XmlTyped_Tests, FramesHoldAnObjectTheProgramLetsGoOf) {
    using namespace xml_frames;
    using namespace held_while_written;
    const mapper_view<held_link> view = xml_link_view();
    auto write = [&](const held_link& l) -> std::string {
        auto w = xml::stringify("link", l, view);
        return w ? std::string(w->as_string_view()) : "error " + std::string(w.error().message().as_string_view());
    };
    for (bool from_first : {true, false}) {
        walks_by_frames hook(from_first);
        for (trigger k : {trigger::getter, trigger::value_form}) {
            const outcome o = run(k, write);
            ASSERT_TRUE(o.fired) << from_first << " " << int(k);
            EXPECT_EQ(o.seen_dead, 0) << from_first << " " << int(k) << ": the victim died while the writer owed its element";
            EXPECT_EQ(o.written, o.unchanged) << from_first << " " << int(k);
            EXPECT_NE(o.unchanged.find("<tail>1052</tail>"), std::string::npos) << o.unchanged.substr(0, 200);
            EXPECT_EQ(o.dead_after, 1) << from_first << " " << int(k);
        }
    }
}

namespace xml_held_while_read {
    using namespace sgcl;
    using namespace sgcl::encoding;
    using held_while_written::held_link;
    using held_while_written::Links;
    using held_while_written::Trigger;
    using held_while_written::Victim;
    using held_while_written::victims_dead;

    // What the program's setters do while the chain is read: a setter of a
    // link's next drops the value it was given (the victim, read whole) and
    // collects; or a setter below the victim lets go of the pointer that
    // leads to it (open: its tail still to read) through the place of its
    // parent, which an earlier setter was given and the program kept
    enum class setter_does : uint8_t { drops_given, lets_go_of_parent };

    struct read_state {
        setter_does what = setter_does::drops_given;
        bool armed = false;
        held_link* parent = nullptr;   // the victim's parent, as its id's setter was given it
        int dead_before = 0;
        int seen_dead = -1;
    };
    read_state rs;

    void collected() {
        collector::force_collect(true);
        rs.seen_dead = victims_dead.load() - rs.dead_before;
    }

    // The id through a setter; next through one (drops_given) or in its
    // member's place, where the reader makes the link (lets_go_of_parent)
    mapper<held_link> link_mapper(setter_does what) {
        auto set_id = [](held_link& l, int64_t v) {
            l.id = v;
            l.watched = v == Victim;
            if (v == Victim - 1) {
                rs.parent = &l;
            }
            if (v == Trigger && rs.armed && rs.what == setter_does::lets_go_of_parent) {
                rs.armed = false;
                rs.parent->next.reset();
                collected();
            }
        };
        auto get_id = [](const held_link& l) { return l.id; };
        if (what == setter_does::lets_go_of_parent) {
            return mapper<held_link>({
                {"id", set_id, get_id},
                {"next", &held_link::next, &held_link::next},
                {"tail", &held_link::tail, &held_link::tail},
            });
        }
        return mapper<held_link>({
            {"id", set_id, get_id},
            {"next",
             [](held_link& l, const tracked_ptr<held_link>& v) {
                 if (l.id == Victim - 1 && rs.armed) {
                     rs.armed = false;
                     collected();
                     return;
                 }
                 l.next = v;
             },
             [](const held_link& l) { return l.next; }},
            {"tail", &held_link::tail, &held_link::tail},
        });
    }

    // The chain's text, links 0 to Links - 1, each tail 1000 + its id
    std::string link_text() {
        std::string t;
        for (int64_t i = 0; i < Links; ++i) {
            t += (i ? "<next><id>" : "<link><id>") + std::to_string(i) + "</id>";
        }
        for (int64_t i = Links; i-- > 0;) {
            t += "<tail>" + std::to_string(1000 + i) + "</tail>" + (i ? "</next>" : "</link>");
        }
        return t;
    }

    // The links read and their tails, as text: "0:1000 1:1001 ..."
    std::string shape(const held_link& l) {
        std::string s;
        for (const held_link* p = &l; p; p = p->next.get()) {
            s += std::to_string(p->id) + ":" + std::to_string(p->tail) + " ";
        }
        return s;
    }

    struct read_outcome {
        std::string shape;       // or the error's words
        int seen_dead = -1;
        int dead_after = -1;
    };

    template<class Read>
    SGCL_NOINLINE read_outcome run(setter_does what, Read read) {
        read_outcome o;
        off_frame([&] {
            rs = read_state{what, true, nullptr, victims_dead.load(), -1};
            o.shape = read();
            o.seen_dead = rs.seen_dead;
            rs.armed = false;
            rs.parent = nullptr;
        });
        collector::force_collect(true);
        o.dead_after = victims_dead.load() - rs.dead_before;
        return o;
    }
}

// The readers by frames, the program's setters run while they read: a
// setter that drops the value it was given (read whole) and collects, and
// one that lets go of the pointer leading to a link whose fields are still
// to read, through its parent's place, which the program kept from an
// earlier setter. By frames from the first level (the hook) and below the
// calls' 32 levels, from the text (parse<T>) and from the tree (as<T>): the
// open link is held until its fields are read, a dropped one is let go of
// once its setter returns
TEST(XmlTyped_Tests, FramesReadersHoldWhatTheProgramLetsGoOf) {
    using namespace xml_frames;
    using namespace xml_held_while_read;
    const std::string text = link_text();
    std::string cut;   // the links before the victim, the chain the program left
    for (int64_t i = 0; i < Victim; ++i) {
        cut += std::to_string(i) + ":" + std::to_string(1000 + i) + " ";
    }
    auto outcome_of = [](const expected<held_link, xml::error>& r) {
        return r ? shape(*r) : "error " + std::string(r.error().message().as_string_view());
    };
    for (bool from_first : {true, false}) {
        walks_by_frames hook(from_first);
        for (bool from_text : {true, false}) {
            auto read_with = [&](const mapper<held_link>& m) {
                return [&text, &m, from_text, &outcome_of]() -> std::string {
                    if (from_text) {
                        return outcome_of(xml::parse(sgcl::string_view(text), m));
                    }
                    const auto doc = xml::parse(sgcl::string_view(text));
                    return doc ? outcome_of(doc->as(m)) : "error";
                };
            };
            const mapper<held_link> drops = link_mapper(setter_does::drops_given);
            const mapper<held_link> lets_go = link_mapper(setter_does::lets_go_of_parent);
            const read_outcome dropped = run(setter_does::drops_given, read_with(drops));
            EXPECT_EQ(dropped.shape, cut) << from_first << " " << from_text;
            EXPECT_EQ(dropped.seen_dead, 0) << from_first << " " << from_text << ": the value died while its setter ran";
            EXPECT_EQ(dropped.dead_after, 1) << from_first << " " << from_text;
            const read_outcome parent = run(setter_does::lets_go_of_parent, read_with(lets_go));
            EXPECT_EQ(parent.seen_dead, 0) << from_first << " " << from_text << ": the link died while its fields were read";
            EXPECT_EQ(parent.shape, cut) << from_first << " " << from_text;
            EXPECT_EQ(parent.dead_after, 1) << from_first << " " << from_text;
        }
    }
}

// A damaged element in a list is refused with its own error, at its own
// place, by the calls and by the frames alike; no callback of the
// container's reading answers "no more" for it and lets the reader go on:
// the elements after it are never read, through a member and through a
// setter (DESIGN 1501, the brief's third point)
namespace xml_changed_while_read {
    // A setter of the program that changes the container being read (the
    // review's probe of package 1501, made the tree's own): a record holds
    // 64 elements of a vector, a deque or a list; its tag's setter keeps the
    // record's place (the program's choice); element 0's id setter (id 1000)
    // erases the later elements (or itself, or grows the vector) and
    // collects. "dead" counts the setter calls given an element that is not
    // alive (a registry of the live addresses: the constructors insert, the
    // destructor, run by its container or the sweep, erases)
    std::mutex live_lock;
    std::set<const void*>& live() {
        static std::set<const void*> s;   // plain data of the test, under live_lock
        return s;
    }
    void lives(const void* p, bool alive) {
        std::lock_guard<std::mutex> g(live_lock);
        if (alive) {
            live().insert(p);
        } else {
            live().erase(p);
        }
    }
    bool is_alive(const void* p) {
        std::lock_guard<std::mutex> g(live_lock);
        return live().count(p) != 0;
    }
    struct el {
        int32_t id = 0;
        int32_t tail = 0;
        el() {
            lives(this, true);
        }
        el(const el& o) : id(o.id), tail(o.tail) {
            lives(this, true);
        }
        el& operator=(const el& o) {
            id = o.id;
            tail = o.tail;
            return *this;
        }
        ~el() {
            lives(this, false);
        }
    };
    struct state_t {
        void* parent = nullptr;
        void (*act)() = nullptr;
        bool armed = false;
        int seen_dead = 0;
        int calls = 0;
    };
    state_t st;
    void check(const el& e) {
        ++st.calls;
        if (!is_alive(&e)) {
            ++st.seen_dead;
        }
    }

    const el& item_of(const el& e) {
        return e;
    }
    const el& item_of(const tracked_ptr<el>& e) {
        return *e;
    }

    template<class C>
    struct bag {
        int32_t tag = 0;
        tracked_ptr<bag> sub;
        C items;
    };

    template<class C>
    void erase_later() {
        auto& items = static_cast<bag<C>*>(st.parent)->items;
        while (items.size() > 1) {
            items.pop_back();
        }
    }
    template<class C>
    void erase_self() {
        auto& items = static_cast<bag<C>*>(st.parent)->items;
        if (items.empty()) {
            return;
        }
        if constexpr (requires(C& c) { c.pop_front(); }) {
            items.pop_front();
        } else {
            items.erase(items.begin());
        }
    }
    template<class C>
    void grow() {
        auto& items = static_cast<bag<C>*>(st.parent)->items;
        items.reserve(items.capacity() * 4 + 16);
    }

    mapper<el> el_mapper() {
        return mapper<el>({
            {"id",
             [](el& e, int32_t v) {
                 check(e);
                 e.id = v;
                 if (v == 1000 && st.armed) {
                     st.armed = false;
                     st.act();
                     collector::force_collect(true);
                     collector::force_collect(true);
                 }
             },
             [](const el& e) { return e.id; }},
            {"tail",
             [](el& e, int32_t v) {
                 check(e);
                 e.tail = v;
             },
             [](const el& e) { return e.tail; }},
        });
    }

    template<class C>
    mapper<bag<C>> bag_mapper() {
        return mapper<bag<C>>({
            {"tag",
             [](bag<C>& b, int32_t v) {
                 st.parent = &b;
                 b.tag = v;
             },
             [](const bag<C>& b) { return b.tag; }},
            {"sub", &bag<C>::sub, &bag<C>::sub},
            {"item", &bag<C>::items, &bag<C>::items, el_mapper()},
        });
    }

    // the bag at depth (records nested through sub), its 64 elements, the
    // K-th of id 1000
    std::string bag_text(int depth, int K = 0) {
        std::string t = "<b><tag>1</tag>";
        for (int i = 0; i < depth; ++i) {
            t += "<sub><tag>1</tag>";
        }
        for (int k = 0; k < 64; ++k) {
            t += "<item><id>" + std::to_string(k == K ? 1000 : k) + "</id><tail>" + std::to_string(k) + "</tail></item>";
        }
        for (int i = 0; i < depth; ++i) {
            t += "</sub>";
        }
        return t + "</b>";
    }

    // the elements read, the setter calls given a dead element, the calls,
    // and the ids and tails in order (or the error)
    template<class C>
    std::string run(bool frames_from_first, int depth, void (*act)(), int K = 0) {
        xml_frames::walks_by_frames hook(frames_from_first);
        const mapper<bag<C>> m = bag_mapper<C>();
        const std::string text = bag_text(depth, K);
        st = state_t{nullptr, act, true, 0, 0};
        std::string out;
        {
            auto r = xml::parse(sgcl::string_view(text), m);
            if (r) {
                const bag<C>* b = &*r;
                while (b->sub) {
                    b = b->sub.get();
                }
                out = "count " + std::to_string(b->items.size());
                for (const auto& i : b->items) {
                    const el& e = item_of(i);
                    out += " " + std::to_string(e.id) + ":" + std::to_string(e.tail);
                }
            } else {
                out = "error " + std::string(r.error().message().as_string_view());
            }
        }
        st.armed = false;
        st.parent = nullptr;
        return "dead " + std::to_string(st.seen_dead) + " calls " + std::to_string(st.calls) + " " + out;
    }

    // by calls (the hook off, the bag at depth 2), by frames from the first
    // level (the hook), and the bag at depth 40 (past the calls' 32 levels):
    // the same outcome, and the calls' own: 64 elements, 128 setter calls,
    // none given a dead element
    template<class C>
    void as_the_calls(const char* what, const char* how, void (*act)()) {
        const std::string calls = run<C>(false, 2, act);
        const std::string first = run<C>(true, 2, act);
        const std::string deep = run<C>(false, 40, act);
        EXPECT_EQ(calls.substr(0, calls.find(" count ") + 9), "dead 0 calls 128 count 64") << what << " " << how << ": " << calls.substr(0, 200);
        EXPECT_EQ(first, calls) << what << " " << how;
        EXPECT_EQ(deep, calls) << what << " " << how;
    }

    template<class C>
    void erase_first() {
        auto& items = static_cast<bag<C>*>(st.parent)->items;
        if (!items.empty()) {
            items.erase(items.begin());
        }
    }
    template<class C>
    void clear_all() {
        static_cast<bag<C>*>(st.parent)->items.clear();
    }
    template<class C>
    void add_one() {
        tracked_ptr<el> p = make_tracked<el>();
        p->id = 7777;
        static_cast<bag<C>*>(st.parent)->items.push_back(p);
    }

    // the ids and tails 0..63 with 1000 at K, and an element 7777:0 at
    // `added` (-1: none) with the elements below `from` left out
    std::string items_read(int K, int from, int added) {
        std::string out;
        int count = 0;
        for (int k = 0; k < 64; ++k) {
            if (k == added) {
                out += " 7777:0";
                ++count;
            }
            if (k >= from) {
                out += " " + std::to_string(k == K ? 1000 : k) + ":" + std::to_string(k);
                ++count;
            }
        }
        return "dead 0 calls 128 count " + std::to_string(count) + out;
    }
}

// The reader by frames reads a vector's, a deque's and a list's records by
// value as the calls do, each made apart and added once whole, so that a
// setter of the program that erases the later elements, erases its own
// element or grows the vector while an element is read sees only live
// elements and gives what the calls give, at the first level and past the
// calls' 32 (DESIGN 1501). The frames of the round before kept the
// elements' places across the setters: 1 element where the calls read 64,
// and 126 of 128 setter calls given destroyed elements
TEST(XmlTyped_Tests, FramesReadAListAsTheCallsWhileASetterChangesIt) {
    using namespace xml_changed_while_read;
    as_the_calls<list<el>>("list", "erasing the later", &erase_later<list<el>>);
    as_the_calls<list<el>>("list", "erasing itself", &erase_self<list<el>>);
    as_the_calls<vector<el>>("vector", "erasing the later", &erase_later<vector<el>>);
    as_the_calls<vector<el>>("vector", "erasing itself", &erase_self<vector<el>>);
    as_the_calls<vector<el>>("vector", "growing it", &grow<vector<el>>);
    as_the_calls<deque<el>>("deque", "erasing the later", &erase_later<deque<el>>);
    as_the_calls<deque<el>>("deque", "erasing itself", &erase_self<deque<el>>);
}

// A vector's, a deque's and a list's pointers are read by frames: their
// objects made apart and held by the walk, filled, and handed to the
// container at the end in order (the container holds the n new pointers
// while they are read; what a setter did to it meanwhile is replaced by the
// hand-in, as.md says). A setter of element 0 (the calls' container still
// empty then) sees only live objects, and the outcome is the calls' (which
// add each object once whole, after its setters ran): 64 elements, 128
// setter calls, at the first level and past the calls' 32. A setter of a
// later element: FramesReadPointersReplaceWhatASetterDidToTheirList
TEST(XmlTyped_Tests, FramesReadPointersAsTheCallsWhileASetterChangesTheirList) {
    using namespace xml_changed_while_read;
    using lp = list<tracked_ptr<el>>;
    using vp = vector<tracked_ptr<el>>;
    using dp = deque<tracked_ptr<el>>;
    as_the_calls<lp>("list of pointers", "erasing the later", &erase_later<lp>);
    as_the_calls<lp>("list of pointers", "erasing itself", &erase_self<lp>);
    as_the_calls<vp>("vector of pointers", "erasing the later", &erase_later<vp>);
    as_the_calls<vp>("vector of pointers", "erasing itself", &erase_self<vp>);
    as_the_calls<vp>("vector of pointers", "growing it", &grow<vp>);
    as_the_calls<dp>("deque of pointers", "erasing the later", &erase_later<dp>);
    as_the_calls<dp>("deque of pointers", "erasing itself", &erase_self<dp>);
}

// A setter of element 5 that erases the first element, clears the
// container or adds one: by frames (from the first level, and past the
// calls' 32) the container is given the 64 objects read, in order, what the
// setter did replaced by the hand-in; by calls it holds the elements read so
// far, so the setter's change stays (the first lost, 0..4 lost, 7777 kept
// at index 5): the result depends on whether the level is read by frames,
// as as.md says. No setter call is given a dead element in either
TEST(XmlTyped_Tests, FramesReadPointersReplaceWhatASetterDidToTheirList) {
    using namespace xml_changed_while_read;
    using lp = list<tracked_ptr<el>>;
    using vp = vector<tracked_ptr<el>>;
    using dp = deque<tracked_ptr<el>>;
    const std::string whole = items_read(5, 0, -1);
    auto check_at_5 = [&](const char* what, const std::string& calls, const std::string& first, const std::string& deep, const std::string& by_calls) {
        EXPECT_EQ(first, whole) << what;
        EXPECT_EQ(deep, whole) << what;
        EXPECT_EQ(calls, by_calls) << what;
    };
    check_at_5("vector of pointers, erasing the first", run<vp>(false, 2, &erase_first<vp>, 5), run<vp>(true, 2, &erase_first<vp>, 5),
               run<vp>(false, 40, &erase_first<vp>, 5), items_read(5, 1, -1));
    check_at_5("vector of pointers, clearing", run<vp>(false, 2, &clear_all<vp>, 5), run<vp>(true, 2, &clear_all<vp>, 5), run<vp>(false, 40, &clear_all<vp>, 5),
               items_read(5, 5, -1));
    check_at_5("vector of pointers, adding one", run<vp>(false, 2, &add_one<vp>, 5), run<vp>(true, 2, &add_one<vp>, 5), run<vp>(false, 40, &add_one<vp>, 5),
               items_read(5, 0, 5));
    check_at_5("list of pointers, erasing the first", run<lp>(false, 2, &erase_first<lp>, 5), run<lp>(true, 2, &erase_first<lp>, 5),
               run<lp>(false, 40, &erase_first<lp>, 5), items_read(5, 1, -1));
    check_at_5("list of pointers, clearing", run<lp>(false, 2, &clear_all<lp>, 5), run<lp>(true, 2, &clear_all<lp>, 5), run<lp>(false, 40, &clear_all<lp>, 5),
               items_read(5, 5, -1));
    check_at_5("deque of pointers, erasing the first", run<dp>(false, 2, &erase_first<dp>, 5), run<dp>(true, 2, &erase_first<dp>, 5),
               run<dp>(false, 40, &erase_first<dp>, 5), items_read(5, 1, -1));
}

// The writer while a getter of the element being written changes its
// vector or deque (the review's W1, made the tree's own): the getter of the
// K-th element's id (1000) grows the container (its buffer moves, the old
// elements are destroyed) or erases an element before it, then collects.
// Neither walk keeps the element's place, nor a record's lying by value
// inside it, across the getter: the place is found again from the
// container and the index. What is written: after a growth the rest of the
// element from where it now lies (the same text as without the getter's
// change); after an erase before it, the rest from what the container holds
// at that index then and the elements after it to the count; an index past
// the count ends the element with what it has. "dead" counts the getter
// calls given an element that is not alive (the registry of the readers'
// test)
namespace xml_changed_while_written {
    using namespace xml_changed_while_read;

    struct rec {
        int32_t id = 0;
        el in;
        std::array<el, 2> two{};
    };

    // the act runs once, from the getter of an id 1000, which does not
    // touch its element after it
    int32_t acted(int32_t id) {
        if (id == 1000 && st.armed) {
            st.armed = false;
            st.act();
            collector::force_collect(true);
            collector::force_collect(true);
        }
        return id;
    }

    mapper<el> wel_mapper() {
        return mapper<el>({
            {"id", [](el& e, int32_t v) { e.id = v; },
             [](const el& e) {
                 check(e);
                 return acted(e.id);
             }},
            {"tail", [](el& e, int32_t v) { e.tail = v; },
             [](const el& e) {
                 check(e);
                 return e.tail;
             }},
        });
    }

    mapper<rec> wrec_mapper() {
        return mapper<rec>({
            {"id", [](rec& r, int32_t v) { r.id = v; }, [](const rec& r) { return acted(r.id); }},
            // a setter of the program's beside a member a pointer names:
            // the place its getter gives, found again from the record
            {"in", [](rec& r, const el& v) { r.in = v; }, &rec::in, wel_mapper()},
            {"two", &rec::two, &rec::two, wel_mapper()},
        });
    }

    template<class C>
    mapper<bag<C>> wbag_mapper() {
        auto items = [] {
            if constexpr (std::is_same_v<typename C::value_type, rec>) {
                return wrec_mapper();
            } else {
                return wel_mapper();
            }
        };
        return mapper<bag<C>>({
            {"tag", [](bag<C>& b, int32_t v) { b.tag = v; },
             [](const bag<C>& b) {
                 st.parent = const_cast<bag<C>*>(&b);
                 return b.tag;
             }},
            {"sub", &bag<C>::sub, &bag<C>::sub},
            {"item", &bag<C>::items, &bag<C>::items, items()},
        });
    }

    el an_el(int32_t id, int32_t tail) {
        el e;
        e.id = id;
        e.tail = tail;
        return e;
    }

    // item k: el {k, k}; rec {k, in {k, k}, two {{k, 0}, {k, 1}}}
    template<class E>
    E item(int k) {
        if constexpr (std::is_same_v<E, rec>) {
            rec r;
            r.id = k;
            r.in = an_el(k, k);
            r.two[0] = an_el(k, 0);
            r.two[1] = an_el(k, 1);
            return r;
        } else {
            return an_el(k, k);
        }
    }

    // items from..to-1 of item(k)
    template<class C>
    void add_items(C& c, int from, int to) {
        for (int k = from; k < to; ++k) {
            c.push_back(item<typename C::value_type>(k));
        }
    }

    // the bag at depth, its items these, written by calls (the hook off,
    // depth 2), by frames from the first level (the hook, depth 2) or past
    // the calls' 32 (depth 40): "dead N " and the text
    template<class C>
    std::string write(const C& items, bool frames_from_first, int depth, void (*act)(), bool armed) {
        xml_frames::walks_by_frames hook(frames_from_first);
        const mapper<bag<C>> m = wbag_mapper<C>();
        std::string out;
        {
            bag<C> root;
            root.tag = 1;
            bag<C>* b = &root;
            for (int i = 0; i < depth; ++i) {
                tracked_ptr<bag<C>> sub = make_tracked<bag<C>>();
                sub->tag = 1;
                b->sub = sub;
                b = sub.get();
            }
            for (const auto& x : items) {
                b->items.push_back(x);
            }
            st = state_t{nullptr, act, armed, 0, 0};
            auto r = xml::stringify("b", root, m);
            out = r ? std::string(r->as_string_view()) : "error " + std::string(r.error().message().as_string_view());
        }
        st.armed = false;
        st.parent = nullptr;
        return "dead " + std::to_string(st.seen_dead) + " " + out;
    }

    template<class C>
    void erase_second() {
        auto& items = static_cast<bag<C>*>(st.parent)->items;
        items.erase(items.begin() + 1);
    }

    // written while the act runs, against the text of `expected` written
    // unchanged at the same depth
    template<class C>
    void as_expected(const char* what, const C& items, void (*act)(), const C& expected) {
        for (int depth : {2, 40}) {
            const std::string want = write(expected, false, depth, act, false);
            const std::string calls = write(items, false, depth, act, true);
            EXPECT_EQ(calls, want) << what << ", depth " << depth << (depth == 2 ? " (by calls)" : " (by frames past the calls' 32)");
            if (depth == 2) {
                EXPECT_EQ(write(items, true, depth, act, true), want) << what << " (by frames from the first level)";
            }
        }
    }

    // written while the act runs, by calls, by frames from the first level
    // and past the calls' 32: the element under way past the count is gone,
    // and the writing ends in std::logic_error ("gone"; another exception's
    // text as it is)
    template<class C>
    void gone_when(const char* what, const C& items, void (*act)()) {
        auto run = [&](bool frames_from_first, int depth) {
            try {
                return write(items, frames_from_first, depth, act, true);
            } catch (const std::logic_error& e) {
                st.armed = false;
                st.parent = nullptr;
                const std::string_view m = e.what();
                return m.starts_with("xml::stringify, xml::from: ") && m.find("gone") != std::string_view::npos ? std::string("gone") : std::string(m);
            }
        };
        EXPECT_EQ(run(false, 2), "gone") << what << " (by calls)";
        EXPECT_EQ(run(true, 2), "gone") << what << " (by frames from the first level)";
        EXPECT_EQ(run(false, 40), "gone") << what << " (by frames past the calls' 32)";
    }
}

TEST(XmlTyped_Tests, WritersFindTheElementAgainWhenAGetterChangesItsContainer) {
    using namespace xml_changed_while_written;
    using ve = vector<el>;
    using de = deque<el>;
    using vr = vector<rec>;
    // the trigger: item K's id (el), its in's id (rec, inner) or its own id (rec)
    auto els = [](auto c, int K) {
        add_items(c, 0, 64);
        c[size_t(K)].id = 1000;
        return c;
    };
    auto recs = [](int K, bool inner) {
        vr c;
        add_items(c, 0, 64);
        (inner ? c[size_t(K)].in.id : c[size_t(K)].id) = 1000;
        return c;
    };
    // growth: the same text as unchanged
    as_expected("vector<el> grown at 5", els(ve(), 5), &grow<ve>, els(ve(), 5));
    as_expected("vector<rec> grown at 5 from its in", recs(5, true), &grow<vr>, recs(5, true));
    as_expected("vector<rec> grown at 5 from its own id", recs(5, false), &grow<vr>, recs(5, false));
    // an erase before the element: the rest of it from what the
    // container then holds at its index, the rest of the elements to the
    // count
    {
        ve want;
        add_items(want, 0, 5);
        want.push_back(an_el(1000, 6));
        add_items(want, 7, 64);
        as_expected("vector<el> erased before 5", els(ve(), 5), &erase_first<ve>, want);
    }
    {
        de want;
        add_items(want, 0, 5);
        want.push_back(an_el(1000, 6));
        add_items(want, 7, 64);
        as_expected("deque<el> erased in the middle before 5", els(de(), 5), &erase_second<de>, want);
    }
    {
        vr want;
        add_items(want, 0, 5);
        rec r = item<rec>(6);
        r.id = 5;
        r.in.id = 1000;
        want.push_back(r);
        add_items(want, 7, 64);
        as_expected("vector<rec> erased before 5 from its in", recs(5, true), &erase_first<vr>, want);
    }
    {
        vr want;
        add_items(want, 0, 5);
        rec r = item<rec>(6);
        r.id = 1000;
        want.push_back(r);
        add_items(want, 7, 64);
        as_expected("vector<rec> erased before 5 from its own id", recs(5, false), &erase_first<vr>, want);
    }
    // the last element's index past the count: it is gone, and the writing
    // ends in std::logic_error (DESIGN 1515; before it the element ended
    // after its id)
    gone_when("vector<el> erased before 63", els(ve(), 63), &erase_first<ve>);
    gone_when("deque<el> erased in the middle before 63", els(de(), 63), &erase_second<de>);
}

namespace xml_places_across_code {
    using namespace xml_changed_while_written;

    // A text type (to_text: the program's code) that checks it is alive
    // when written, and whose text 1000 acts once (acted): a member that
    // runs the program's code below a record and sees a destroyed place
    struct ptext {
        int32_t v = 0;
        ptext() {
            lives(this, true);
        }
        explicit ptext(int32_t x) : v(x) {
            lives(this, true);
        }
        ptext(const ptext& o) : v(o.v) {
            lives(this, true);
        }
        ptext& operator=(const ptext& o) {
            v = o.v;
            return *this;
        }
        ~ptext() {
            lives(this, false);
        }
        string to_text() const {
            ++st.calls;
            if (!is_alive(this)) {
                ++st.seen_dead;
            }
            return string(std::to_string(acted(v)));
        }
        static optional<ptext> from_text(const string& s) {
            return ptext(int32_t(std::stoi(std::string(s.as_string_view()))));
        }
    };

    // two such members, by describe
    struct pin {
        ptext a;
        ptext b;
        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };

    // the same, that cannot be copied (moved, as its vector grows)
    struct mpin {
        ptext a;
        ptext b;
        mpin() = default;
        mpin(mpin&& o) noexcept : a(o.a), b(o.b) {}
        mpin& operator=(mpin&& o) noexcept {
            a = o.a;
            b = o.b;
            return *this;
        }
        mpin(const mpin&) = delete;
        mpin& operator=(const mpin&) = delete;
        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };

    // the review's probe of round 2: a record copied, never moved, when its
    // vector grows (the old one destroyed), whose items a getter gives by
    // reference
    struct orec {
        int32_t id = 0;
        vector<el> items;
        int32_t last = 0;
        orec() = default;
        orec(const orec&) = default;
        orec& operator=(const orec&) = default;
    };
    // a record a view writes as one value given by reference: its member
    struct prec {
        int32_t id = 0;
        pin in;
    };
    // a record with a member that cannot be copied, given by reference
    struct mrec {
        int32_t id = 0;
        mpin in;
        int32_t last = 0;
    };
    struct mvrec {
        int32_t id = 0;
        mpin in;
    };
    // a member whose type answers omit_empty() by its own empty(): the
    // program's code (the record 1000's acts), through a view and by
    // describe
    struct ebox {
        ptext v;
        ptext w;
        bool empty() const {
            (void)acted(v.v);
            return false;
        }
        void describe(field_list& f) {
            f.add("v", v);
            f.add("w", w);
        }
    };
    struct erec {
        int32_t id = 0;
        ebox m;
        int32_t last = 0;
    };
    struct drec {
        int32_t id = 0;
        ebox m;
        ebox n;
        void describe(field_list& f) {
            f.add("id", id);
            f.add("m", m).omit_empty();
            f.add("n", n);
        }
    };
    // a type described object by object (virtual functions): its describe
    // is the program's code, the record 1000's acts after naming its fields
    struct vrecd {
        int32_t id = 0;
        ptext a;
        ptext b;
        virtual ~vrecd() = default;
        void describe(field_list& f) {
            f.add("id", id);
            f.add("a", a);
            f.add("b", b);
            (void)acted(id);
        }
    };
    // a record whose members are found again below it: an element whose
    // id's getter acts and whose tail is a member a pointer names (no code
    // of the program's after the act), then a fixed array of such elements
    struct rec2 {
        int32_t id = 0;
        el in;
        std::array<el, 2> two{};
    };

    // an element's getters check it is alive, its id's acts
    mapper_view<el> gel_view() {
        return mapper_view<el>({
            {"id",
             [](const el& e) {
                 check(e);
                 return acted(e.id);
             }},
            {"tail",
             [](const el& e) {
                 check(e);
                 return e.tail;
             }},
        });
    }
    // the same, its tail a member a pointer names
    mapper_view<el> lel_view() {
        return mapper_view<el>({
            {"id",
             [](const el& e) {
                 check(e);
                 return acted(e.id);
             }},
            {"tail", &el::tail},
        });
    }
    mapper_view<ebox> ebox_view() {
        return mapper_view<ebox>({{"v", &ebox::v}, {"w", &ebox::w}});
    }

    // the bag's view: its tag's getter keeps the bag's place (the act's
    // container), its items through `item` (a view, or their describe)
    template<class C, class... V>
    mapper_view<bag<C>> pbag_view(const V&... item) {
        return mapper_view<bag<C>>({
            {"tag",
             [](const bag<C>& b) {
                 st.parent = const_cast<bag<C>*>(&b);
                 return b.tag;
             }},
            {"sub", &bag<C>::sub},
            {"item", &bag<C>::items, item...},
        });
    }

    // the bag at depth (2: by calls, or by frames from the first level
    // under the hook; 40: past the calls' 32), its items made by fill:
    // "dead N " and the text
    template<class C, class Fill>
    std::string pwrite(Fill fill, const mapper_view<bag<C>>& view, bool frames_from_first, int depth, void (*act)(), bool armed) {
        xml_frames::walks_by_frames hook(frames_from_first);
        std::string out;
        {
            bag<C> root;
            root.tag = 1;
            bag<C>* b = &root;
            for (int i = 0; i < depth; ++i) {
                tracked_ptr<bag<C>> sub = make_tracked<bag<C>>();
                sub->tag = 1;
                b->sub = sub;
                b = sub.get();
            }
            fill(b->items);
            st = state_t{nullptr, act, armed, 0, 0};
            auto r = xml::stringify("b", root, view);
            out = r ? std::string(r->as_string_view()) : "error " + std::string(r.error().message().as_string_view());
        }
        st.armed = false;
        st.parent = nullptr;
        return "dead " + std::to_string(st.seen_dead) + " " + out;
    }

    // written while the act runs, by calls, by frames from the first level
    // and past the calls' 32, against the text written unchanged at the
    // same depth
    template<class C, class Fill>
    void written_as(const char* what, Fill fill, const mapper_view<bag<C>>& view) {
        for (int depth : {2, 40}) {
            const std::string want = pwrite<C>(fill, view, false, depth, &grow<C>, false);
            const std::string calls = pwrite<C>(fill, view, false, depth, &grow<C>, true);
            EXPECT_EQ(calls, want) << what << ", depth " << depth << (depth == 2 ? " (by calls)" : " (by frames past the calls' 32)");
            if (depth == 2) {
                EXPECT_EQ(pwrite<C>(fill, view, true, depth, &grow<C>, true), want) << what << " (by frames from the first level)";
            }
        }
    }

    // written while the act runs, by calls, by frames from the first level
    // and past the calls' 32: the writing ends in std::logic_error, the value
    // under way gone ("gone"; another exception's text as it is)
    template<class C, class Fill>
    void gone_as(const char* what, void (*act)(), Fill fill, const mapper_view<bag<C>>& view) {
        auto run = [&](bool frames_from_first, int depth) {
            try {
                return pwrite<C>(fill, view, frames_from_first, depth, act, true);
            } catch (const std::logic_error& e) {
                st.armed = false;
                st.parent = nullptr;
                const std::string_view m = e.what();
                return m.starts_with("xml::stringify, xml::from: ") && m.find("gone") != std::string_view::npos ? std::string("gone") : std::string(m);
            }
        };
        EXPECT_EQ(run(false, 2), "gone") << what << " (by calls)";
        EXPECT_EQ(run(true, 2), "gone") << what << " (by frames from the first level)";
        EXPECT_EQ(run(false, 40), "gone") << what << " (by frames past the calls' 32)";
    }

    // 8 records, item k's numbers k, the trigger's 1000 at item 5
    template<class E, class Set>
    auto records(Set set) {
        return [set](vector<E>& c) {
            for (int k = 0; k < 8; ++k) {
                E e;
                set(e, int32_t(k));
                c.push_back(std::move(e));
            }
        };
    }
    void set_pin(ptext& a, ptext& b, int32_t k) {
        a.v = k == 5 ? 1000 : k;
        b.v = k;
    }

    // the re-review's Y1 of round 3: a value that cannot be copied which the
    // record owns through a pointer (unmanaged: two numbers, no tracked
    // word), given by reference; an erase of the record itself assigns the
    // next record over it, its address kept, and frees the value (an erase
    // before it moves the pointer, and the value, with its owner to the
    // place before: nothing freed, the count changed)
    struct ustats {
        ptext a;
        ptext b;
        ustats() = default;
        ustats(ustats&& o) noexcept : a(o.a), b(o.b) {}
        ustats& operator=(ustats&& o) noexcept {
            a = o.a;
            b = o.b;
            return *this;
        }
        ustats(const ustats&) = delete;
        ustats& operator=(const ustats&) = delete;
        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };
    struct urec {
        int32_t id = 0;
        std::unique_ptr<ustats> stats = std::make_unique<ustats>();
        int32_t last = 0;
    };
    struct uvrec {
        std::unique_ptr<ustats> stats = std::make_unique<ustats>();
    };

    // the act: the record under way (item 5) erased
    template<class C>
    void erase_fifth() {
        auto& items = static_cast<bag<C>*>(st.parent)->items;
        if (items.size() > 5) {
            items.erase(items.begin() + 5);
        }
    }

}

// The review's X1 of round 2: a getter that returns a reference to a member
// of the record it is given, the record by value in a vector, gave the
// calls a place inside the element that a getter below it then left
// dangling (signal 11 by calls). Its value is copied, as the frames copy
// it: the same text as written unchanged
TEST(XmlTyped_Tests, WritersCopyAGettersValueThatLiesInTheElement) {
    using namespace xml_places_across_code;
    using C = vector<orec>;
    const mapper_view<orec> ov({
        {"id", &orec::id},
        {"items", [](const orec& r) -> const vector<el>& { return r.items; }, gel_view()},
        {"last", &orec::last},
    });
    auto fill = [](C& c) {
        for (int r = 0; r < 4; ++r) {
            orec o;
            o.id = r;
            o.last = r;
            for (int k = 0; k < 16; ++k) {
                o.items.push_back(an_el(r == 1 && k == 3 ? 1000 : k, k));
            }
            c.push_back(o);
        }
    };
    written_as<C>("a getter's vector by reference into a record copied as its vector grows", fill, pbag_view<C>(ov));
}

// A value form's getter that returns a reference into the record it is
// given (point 4 of round 3): its value copied, the same text as unchanged
TEST(XmlTyped_Tests, WritersCopyAValueFormThatLiesInTheElement) {
    using namespace xml_places_across_code;
    using C = vector<prec>;
    const mapper_view<prec> pv([](const prec& r) -> const pin& { return r.in; });
    written_as<C>("a value form's member by reference", records<prec>([](prec& p, int32_t k) {
                      p.id = k;
                      set_pin(p.in.a, p.in.b, k);
                  }),
                  pbag_view<C>(pv));
}

// A getter's or a value form's value that cannot be copied, given by
// reference into the record (point 4: by frames written inside the call, by
// calls below it): kept while the record keeps its place; once the
// program's code moved the record, the value is gone: never a destroyed
// place read, and the writing ends in std::logic_error (DESIGN 1515; before
// it the element ended with what it had)
TEST(XmlTyped_Tests, WritersThrowWhenAValueThatCannotBeCopiedLostItsRecord) {
    using namespace xml_places_across_code;
    using M = vector<mrec>;
    const mapper_view<mrec> mv({
        {"id", &mrec::id},
        {"in", [](const mrec& r) -> const mpin& { return r.in; }},
        {"last", &mrec::last},
    });
    gone_as<M>("a getter's value that cannot be copied", &grow<M>, records<mrec>([](mrec& m, int32_t k) {
                   m.id = k;
                   set_pin(m.in.a, m.in.b, k);
                   m.last = k;
               }),
               pbag_view<M>(mv));
    using V = vector<mvrec>;
    const mapper_view<mvrec> vv([](const mvrec& r) -> const mpin& { return r.in; });
    gone_as<V>("a value form's value that cannot be copied", &grow<V>, records<mvrec>([](mvrec& m, int32_t k) {
                   m.id = k;
                   set_pin(m.in.a, m.in.b, k);
               }),
               pbag_view<V>(vv));
}

// The review's X2 of round 2: an omit_empty member whose type answers by its
// own empty(), the program's code, which grew the vector holding the record:
// the member's place taken before it was read after it (dead 1 in both
// walks). The record is found again and the member taken from it, through
// a view (a member a pointer names) and by describe
TEST(XmlTyped_Tests, WritersFindTheRecordAgainAfterItsMembersEmpty) {
    using namespace xml_places_across_code;
    using E = vector<erec>;
    const mapper_view<erec> ev({
        {"id", &erec::id},
        {"m", &erec::m, ebox_view(), field_options{.omit_empty = true}},
        {"last", &erec::last},
    });
    written_as<E>("an omit_empty member through a view", records<erec>([](erec& e, int32_t k) {
                      e.id = k;
                      set_pin(e.m.v, e.m.w, k);
                      e.last = k;
                  }),
                  pbag_view<E>(ev));
    using D = vector<drec>;
    written_as<D>("an omit_empty member by describe", records<drec>([](drec& d, int32_t k) {
                      d.id = k;
                      set_pin(d.m.v, d.m.w, k);
                      d.n.v.v = k;
                      d.n.w.v = k;
                  }),
                  pbag_view<D>());
}

// A type described object by object (point 4): its describe is the
// program's code, which grew the vector holding it; the record is found
// again before its first entry, by frames too
TEST(XmlTyped_Tests, WritersFindTheRecordAgainAfterItsDescribe) {
    using namespace xml_places_across_code;
    using V = vector<vrecd>;
    written_as<V>("a type described object by object", records<vrecd>([](vrecd& r, int32_t k) {
                      r.id = k == 5 ? 1000 : k;
                      r.a.v = k;
                      r.b.v = k;
                  }),
                  pbag_view<V>());
}

// A record found again by a walk below it (point 4: the whole writer read):
// a member's walk found the record again after a getter of the element
// inside it acted, and the walk of the record itself went on from the place
// it held before (its own and its fixed array's), the spot marked fresh by
// the walk below
TEST(XmlTyped_Tests, WritersFindTheRecordAgainAfterAWalkBelowFoundIt) {
    using namespace xml_places_across_code;
    using R = vector<rec2>;
    const mapper_view<rec2> rv({
        {"id", &rec2::id},
        {"in", &rec2::in, lel_view()},
        {"two", &rec2::two, lel_view()},
    });
    auto fill = [](bool in_acts) {
        return [in_acts](R& c) {
            for (int k = 0; k < 8; ++k) {
                rec2 r;
                r.id = k;
                r.in = an_el(k == 5 && in_acts ? 1000 : k, k);
                r.two[0] = an_el(k == 5 && !in_acts ? 1000 : k, 0);
                r.two[1] = an_el(k, 1);
                c.push_back(r);
            }
        };
    };
    written_as<R>("the record's walk after its member's", fill(true), pbag_view<R>(rv));
    written_as<R>("a fixed array's walk after its element's", fill(false), pbag_view<R>(rv));
}

// The re-review's Y1 of round 3: a value that cannot be copied, given by a
// getter (and by a value form) by reference to what its record owns through
// a pointer, while the program's code below it erases the record itself:
// the record's address stays (the later records assigned down), the value
// is freed and was read (dead 1 by calls and by frames on round 3's code).
// Once the count of the vector around the record changed, after an erase
// before the record too (there the value moved with its owner, nothing
// freed: a case the count cannot tell from the other), the value is gone
// and the writing ends in std::logic_error (DESIGN 1515; before it the
// element ended with what it had)
TEST(XmlTyped_Tests, WritersThrowWhenTheVectorAroundTheRecordOfAValueThatCannotBeCopiedChanged) {
    using namespace xml_places_across_code;
    using U = vector<urec>;
    const mapper_view<urec> uv({
        {"id", &urec::id},
        {"stats", [](const urec& r) -> const ustats& { return *r.stats; }},
        {"last", &urec::last},
    });
    auto urecs = records<urec>([](urec& u, int32_t k) {
        u.id = k;
        set_pin(u.stats->a, u.stats->b, k);
        u.last = k;
    });
    gone_as<U>("a getter's value the record owns through a pointer, the record erased", &erase_fifth<U>, urecs, pbag_view<U>(uv));
    gone_as<U>("a getter's value the record owns through a pointer, the first record erased", &erase_first<U>, urecs, pbag_view<U>(uv));
    using V = vector<uvrec>;
    const mapper_view<uvrec> vv([](const uvrec& r) -> const ustats& { return *r.stats; });
    auto uvrecs = records<uvrec>([](uvrec& u, int32_t k) { set_pin(u.stats->a, u.stats->b, k); });
    gone_as<V>("a value form's value the record owns through a pointer, the record erased", &erase_fifth<V>, uvrecs, pbag_view<V>(vv));
    gone_as<V>("a value form's value the record owns through a pointer, the first record erased", &erase_first<V>, uvrecs, pbag_view<V>(vv));
}

TEST(XmlTyped_Tests, ADamagedListElementIsRefusedWhereItIs) {
    using namespace xml_frames;
    struct counted {
        vector<int32_t> v;
        list<int32_t> l;
        set<int32_t> s;
        std::array<int32_t, 3> a{};
        vector<tracked_ptr<int32_t>> p;
        void describe(field_list& f) {
            f.add("v", v);
            f.add("l", l);
            f.add("s", s);
            f.add("a", a);
            f.add("p", p);
        }
    };
    struct holder {
        counted c;
        void describe(field_list& f) {
            f.add("c", c);
        }
    };
    const mapper<counted> through({
        {"v", [](counted& c, const vector<int32_t>& v) { c.v = v; }, [](const counted& c) { return c.v; }},
        {"l", &counted::l, &counted::l},
        {"s", &counted::s, &counted::s},
        {"a", &counted::a, &counted::a},
        {"p", &counted::p, &counted::p},
    });
    struct Case {
        const char* inner;
        const char* path;
    };
    const Case cases[] = {
        {"<v>1</v><v>x</v><v>3</v>", "/h/c/v[2]"},
        {"<l>1</l><l>2</l><l>y</l><l>4</l>", "/h/c/l[3]"},
        {"<s>1</s><s>z</s>", "/h/c/s[2]"},
        {"<a>1</a><a>w</a><a>3</a>", "/h/c/a[2]"},
        {"<p>1</p><p>2</p><p>q</p><p>4</p>", "/h/c/p[3]"},   // pointers: their objects made apart (DESIGN 1501)
    };
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        for (const Case& k : cases) {
            const std::string doc = "<h><c>" + std::string(k.inner) + "</c></h>";
            auto r = xml::parse<holder>(sgcl::string_view(doc));
            ASSERT_FALSE(r.has_value()) << frames << " " << doc;
            EXPECT_EQ(r.error().code(), errc::type_mismatch) << frames << " " << doc;
            EXPECT_EQ(r.error().path(), k.path) << frames << " " << doc;
            EXPECT_NE(r.error().message().as_string_view().find("expected an integer"), std::string_view::npos) << r.error().message().as_string_view();
            const std::string inner = "<c>" + std::string(k.inner) + "</c>";
            auto t = xml::parse(sgcl::string_view(inner), through);
            ASSERT_FALSE(t.has_value()) << frames << " " << inner;
            EXPECT_EQ(t.error().code(), errc::type_mismatch) << frames << " " << inner;
            EXPECT_EQ(t.error().path(), std::string(k.path).substr(2)) << frames << " " << inner;
        }
    }
}

// The memory of a level of a chain by frames from its first level (the
// hook), measured in a build with assertions (managed memory counted), n 120
// against 480; the bounds about a third above the figures of the test's
// record. Read from the tree (as<T>), 158 B peak and 174 B allocated a level:
// the object made for the level's pointer (a 16 B slot), the walk's frame
// (Fields, 104 B, in blocks that double), the element held for it (nodes, a
// word) and the object held (held, a word), the last three doubling.
// Written (stringify), 577 B peak and 628 B allocated a level: the frame
// (Element) in doubling blocks, the builder of the element open (builders),
// the attribute prefixes' empty list, the object held, and what the level
// writes: two elements (next and v), their nodes and children's blocks, and
// the text (about 40 B a level, in a string that doubles)
TEST(XmlTyped_Tests, FramesMemoryIsLinearInTheDepth) {
    using namespace xml_frames;
    walks_by_frames hook(true);
    xml::options deeper;
    deeper.max_depth = 1 << 20;
    auto linear_in = [](const char* what, auto gen, auto call, const memory_linearity::Options& o) {
        const memory_linearity::Result r = memory_linearity::measure(gen, call, o);
        if (r.skipped) {
            GTEST_SKIP() << r.reason;
        }
        ::testing::Test::RecordProperty(what, r.describe());
        EXPECT_TRUE(r.ok) << what << ": " << r.describe();
    };
    linear_in("memory_as", [&](size_t n) {
            const std::string text = xchain_text(n);
            auto x = xml::parse(sgcl::string_view(text), deeper);
            return x ? *x : xml();
        },
        [](const xml& x) { return x.as<xchain>().has_value(); },
        memory_linearity::Options{.n = 120, .peak_per_unit = 240, .allocated_per_unit = 240});
    linear_in("memory_stringify", [](size_t n) { return xchain_of(n); },
        [](const tracked_ptr<xchain>& c) { return xml::stringify("c", *c).has_value(); },
        memory_linearity::Options{.n = 120, .peak_per_unit = 840, .allocated_per_unit = 840});
}

// The memory of an element of a vector of pointers read by frames (the
// hook): its object made apart (a 16 B slot), its word in the vector and its
// word in the walk's holds (both doubling), and the element of the tree it
// is read from does not count (made by the generator); measured in a build
// with assertions, n 1000 against 4000: 36.8 B peak and 52.8 B allocated an
// element (the vector's and the holds' growth left to the collector), the
// bounds about a third above
TEST(XmlTyped_Tests, FramesMemoryOfPointersIsLinearInTheirCount) {
    using namespace xml_frames;
    struct item {
        int32_t v = 0;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };
    struct items {
        vector<tracked_ptr<item>> i;
        void describe(field_list& f) {
            f.add("i", i);
        }
    };
    walks_by_frames hook(true);
    const memory_linearity::Result r = memory_linearity::measure(
        [](size_t n) {
            std::string text = "<s>";
            for (size_t k = 0; k < n; ++k) {
                text += "<i><v>1</v></i>";
            }
            text += "</s>";
            auto x = xml::parse(sgcl::string_view(text));
            return x ? *x : xml();
        },
        [](const xml& x) {
            auto r = x.as<items>();
            return r && r->i.size() > 0;
        },
        memory_linearity::Options{.n = 1000, .peak_per_unit = 50, .allocated_per_unit = 70});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("xml as<T> of a vector of pointers by frames: %s\n", r.describe().c_str());
    EXPECT_TRUE(r.ok) << r.describe();
}

// xml::as and xml::from at their boundaries, by calls and by frames from
// the first level (the hook): an empty element, one child, attributes
// alone, a list of one, a value at the depth limit and one past it, and an
// exception from a getter and from a setter half-way (below the calls' 32
// levels): it reaches the caller, and the next call maps as before
TEST(XmlTyped_Tests, FramesAtTheBoundaries) {
    using namespace xml_frames;
    struct only_attributes {
        int32_t a = 0;
        string b;
        void describe(field_list& f) {
            f.add("a", a).attribute();
            f.add("b", b).attribute();
        }
    };
    const mapper_view<xchain> throwing_getter({
        {"v", [](const xchain& c) {
             if (c.v == 40) {
                 throw std::runtime_error("getter of 40");
             }
             return c.v;
         }},
        {"next", &xchain::next},
    });
    const mapper<xchain> throwing_setter({
        {"v", [](xchain& c, int32_t v) {
             if (v == 40) {
                 throw std::runtime_error("setter of 40");
             }
             c.v = v;
         },
         [](const xchain& c) { return c.v; }},
        {"next", &xchain::next, &xchain::next},
    });
    xml::options deeper;
    deeper.max_depth = 1024;
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        // an empty element: the record as it was made
        auto empty = xml::parse<xchain>(sgcl::string_view("<c/>"));
        ASSERT_TRUE(empty.has_value()) << frames;
        EXPECT_EQ(empty->v, 0) << frames;
        EXPECT_FALSE(empty->next) << frames;
        EXPECT_EQ(value_of(xml::stringify("c", xchain{})), "<c><v>0</v></c>") << frames;
        // one child
        auto one = xml::parse<xchain>(sgcl::string_view("<c><next><v>7</v></next></c>"));
        ASSERT_TRUE(one.has_value()) << frames;
        ASSERT_TRUE(one->next) << frames;
        EXPECT_EQ(one->next->v, 7) << frames;
        // attributes alone
        auto attrs = xml::parse<only_attributes>(sgcl::string_view("<x a='5' b='&lt;'/>"));
        ASSERT_TRUE(attrs.has_value()) << frames;
        EXPECT_EQ(attrs->a, 5) << frames;
        EXPECT_EQ(attrs->b, "<") << frames;
        EXPECT_EQ(value_of(xml::stringify("x", *attrs)), "<x a=\"5\" b=\"&lt;\"/>") << frames;
        // a list of one
        auto listed = xml::parse<xtree>(sgcl::string_view("<t v='1'><kid v='2'/><item v='3'/><made v='4'/><tag>a</tag></t>"));
        ASSERT_TRUE(listed.has_value()) << frames << " " << listed.error().message().as_string_view();
        ASSERT_EQ(listed->kids.size(), 1u) << frames;
        EXPECT_EQ(listed->kids[0]->v, 2) << frames;
        ASSERT_EQ(listed->items.size(), 1u) << frames;
        EXPECT_EQ(listed->items.front()->v, 3) << frames;
        ASSERT_EQ(listed->made.size(), 1u) << frames;
        EXPECT_EQ(listed->made[0]->v, 4) << frames;
        EXPECT_EQ(listed->tags.size(), 1u) << frames;
        // at the depth limit (512 records: the deepest at depth 511, its v
        // element at 512, the limit; every element counts) and past it
        const tracked_ptr<xchain> at = xchain_of(512);
        const tracked_ptr<xchain> past = xchain_of(513);
        auto w_at = xml::stringify("c", *at);
        ASSERT_TRUE(w_at.has_value()) << frames;
        EXPECT_EQ(error_of(xml::stringify("c", *past)).code(), errc::unsupported_value) << frames;
        auto r_at = xml::parse<xchain>(*w_at, deeper);
        ASSERT_TRUE(r_at.has_value()) << frames;
        EXPECT_EQ(xchain_length(*r_at), 512u) << frames;
        const std::string past_text = xchain_text(513);
        EXPECT_EQ(error_of(xml::parse<xchain>(sgcl::string_view(past_text), deeper)).code(), errc::depth_limit) << frames;
        // an exception half-way, below the first 32 levels
        const tracked_ptr<xchain> c = xchain_of(60);
        EXPECT_THROW((void)xml::stringify("c", *c, throwing_getter), std::runtime_error) << frames;
        const std::string text = xchain_text(60);
        EXPECT_THROW((void)xml::parse(sgcl::string_view(text), throwing_setter), std::runtime_error) << frames;
        auto again = xml::parse<xchain>(sgcl::string_view(text));
        ASSERT_TRUE(again.has_value()) << frames;
        EXPECT_EQ(xchain_length(*again), 60u) << frames;
        EXPECT_EQ(value_of(xml::stringify("c", *again)), text) << frames;
    }
}
