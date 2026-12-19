//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What xml writes, read by two references (inventory 1273, encoding.13):
// Python's xml.sax with its lexical handler and pyexpat's declaration
// handler (tests/encoding/xml_references/xml_tree.py), and Go's
// encoding/xml Decoder, strict (xml_references/go_tree.go, built offline
// from the standard library). Each tree is written by to_string (compact,
// pretty, with the declaration), by an xml::writer walking it (compact and
// pretty) and by xml::builder rebuilding it; every text is handed to both,
// one run of each for all the texts of a test, under the cap of
// tests/common/capped_run.h, and the tree each reads is held equal to the
// tree written: the names with their namespaces (resolved here from the
// tree's own xmlns attributes, never by the library), the attributes with
// the namespace declarations left out, the texts (adjacent ones joined,
// empty ones none), the comments and the instructions. A character XML 1.0
// cannot hold (section 2.2, Char), and every byte that is not UTF-8, reads
// as U+FFFD, as to_string's page says and as Go's EscapeText writes it: an
// invalid byte one U+FFFD (Go's utf8.DecodeRune). In the pretty forms the
// white space the writer adds is left out of what the references read, and
// only that: a line break and the indentation before each node of an
// element up to its first text, from which on nothing may be added
// (xml::style's page, to_string's). A reference reads that white space as
// text: in an element that holds text after an element, a comment or an
// instruction (<m><b>x</b>tail</m>), the pretty forms give the element text
// the tree has not, as the pages' rule has it, and the test holds them to
// that rule.
#include <tests/encoding/common.h>

#if !defined(_WIN32)
#include <tests/encoding/reference_runs.h>

#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using sgcl::encoding::xml;

namespace {
    const std::string XmlNamespace = "http://www.w3.org/XML/1998/namespace";

    std::string hex_of(std::string_view s) {
        static constexpr char H[] = "0123456789abcdef";
        std::string out;
        for (unsigned char c : s) {
            out += H[c >> 4];
            out += H[c & 15];
        }
        return out;
    }

    // The characters as an XML writer that keeps to XML 1.0 writes them:
    // a code point Char has not, and each byte of a sequence that is not
    // UTF-8 (an overlong form, a surrogate, past U+10FFFF, cut short), as
    // U+FFFD
    std::string xml_chars(std::string_view s) {
        std::string out;
        size_t i = 0;
        while (i < s.size()) {
            const unsigned char c = uint8_t(s[i]);
            uint32_t cp = 0;
            size_t n = 0;
            if (c < 0x80) {
                cp = c;
                n = 1;
            } else if (c >= 0xC2 && c <= 0xDF) {
                cp = c & 0x1F;
                n = 2;
            } else if (c >= 0xE0 && c <= 0xEF) {
                cp = c & 0x0F;
                n = 3;
            } else if (c >= 0xF0 && c <= 0xF4) {
                cp = c & 0x07;
                n = 4;
            }
            bool ok = n > 0 && i + n <= s.size();
            for (size_t k = 1; ok && k < n; ++k) {
                const unsigned char d = uint8_t(s[i + k]);
                ok = (d & 0xC0) == 0x80;
                cp = cp << 6 | (d & 0x3F);
            }
            ok = ok && !(n == 3 && cp < 0x800) && !(n == 4 && (cp < 0x10000 || cp > 0x10FFFF)) && !(cp >= 0xD800 && cp <= 0xDFFF);
            if (!ok) {
                out += "\xEF\xBF\xBD";
                ++i;
                continue;
            }
            const bool is_char = cp == 0x9 || cp == 0xA || cp == 0xD || (cp >= 0x20 && cp <= 0xD7FF) || (cp >= 0xE000 && cp <= 0xFFFD) ||
                                 (cp >= 0x10000 && cp <= 0x10FFFF);
            if (is_char) {
                out.append(s.substr(i, n));
            } else {
                out += "\xEF\xBF\xBD";
            }
            i += n;
        }
        return out;
    }

    // A node as the references print it
    struct item {
        char kind = 0;   // 'S' an element, 'T' text, 'C' a comment, 'P' an instruction, 'D' the declaration
        std::string a;   // the name, the text's hex, the target, the declaration's words
        std::string b;   // an element's attribute lines; an instruction's data in hex
        std::vector<item> kids;
    };

    void render(const item& it, std::string& out, int depth) {
        out += std::string(size_t(depth) * 2, ' ') + it.kind + " " + it.a + (it.b.empty() ? "" : " | " + it.b) + "\n";
        for (const item& k : it.kids) {
            render(k, out, depth + 1);
        }
    }

    std::string render(const std::vector<item>& items) {
        std::string out;
        for (const item& it : items) {
            render(it, out, 0);
        }
        return out;
    }

    // The tree a reference printed, or nullopt for "error"
    std::optional<std::vector<item>> parse_events(const std::vector<std::string>& lines, std::string& why) {
        std::vector<item> top;
        std::vector<item*> open;
        auto here = [&]() -> std::vector<item>& { return open.empty() ? top : open.back()->kids; };
        for (const std::string& l : lines) {
            if (l.rfind("error", 0) == 0) {
                why = l;
                return std::nullopt;
            }
            const char k = l[0];
            const std::string rest = l.size() > 2 ? l.substr(2) : std::string();
            if (k == 'S') {
                here().push_back(item{'S', rest, {}, {}});
                open.push_back(&here().back());
            } else if (k == 'A') {
                open.back()->b += rest + ";";
            } else if (k == 'E') {
                open.pop_back();
            } else if (k == 'P') {
                const size_t sp = rest.find(' ');
                here().push_back(item{'P', rest.substr(0, sp), sp == std::string::npos ? std::string() : rest.substr(sp + 1), {}});
            } else {
                here().push_back(item{k, rest, {}, {}});
            }
        }
        return top;
    }

    // The tree written, as the references should read it: names resolved
    // by the tree's own declarations (an unprefixed attribute in no
    // namespace, the prefix xml bound for good), texts joined
    struct expected_tree {
        std::vector<std::map<std::string, std::string>> scopes{{{"", ""}, {"xml", XmlNamespace}}};

        std::string resolve(const std::string& qname, bool element) const {
            const size_t colon = qname.find(':');
            const std::string prefix = colon == std::string::npos ? std::string() : qname.substr(0, colon);
            const std::string local = colon == std::string::npos ? qname : qname.substr(colon + 1);
            if (prefix.empty() && !element) {
                return "{}" + local;
            }
            const auto& s = scopes.back();
            const auto it = s.find(prefix);
            return "{" + (it == s.end() ? prefix : it->second) + "}" + local;
        }

        item element(const xml& e) {
            std::map<std::string, std::string> scope = scopes.back();
            for (const xml::attr& a : e.attributes()) {
                const std::string n(a.name.as_string_view());
                if (n == "xmlns") {
                    scope[""] = std::string(a.value.as_string_view());
                } else if (n.rfind("xmlns:", 0) == 0) {
                    scope[n.substr(6)] = std::string(a.value.as_string_view());
                }
            }
            scopes.push_back(scope);
            item it{'S', resolve(std::string(e.name().as_string_view()), true), {}, {}};
            std::vector<std::string> attrs;
            for (const xml::attr& a : e.attributes()) {
                const std::string n(a.name.as_string_view());
                if (n == "xmlns" || n.rfind("xmlns:", 0) == 0) {
                    continue;
                }
                attrs.push_back(resolve(n, false) + " " + hex_of(xml_chars(a.value.as_string_view())));
            }
            std::sort(attrs.begin(), attrs.end());
            for (const std::string& a : attrs) {
                it.b += a + ";";
            }
            std::string text;
            auto flush = [&] {
                if (!text.empty()) {
                    it.kids.push_back(item{'T', hex_of(text), {}, {}});
                    text.clear();
                }
            };
            for (const xml& c : e.children()) {
                switch (c.type()) {
                    case xml::kind::text: text += xml_chars(c.text().as_string_view()); break;
                    case xml::kind::element:
                        flush();
                        it.kids.push_back(element(c));
                        break;
                    case xml::kind::comment:
                        flush();
                        it.kids.push_back(item{'C', hex_of(c.text().as_string_view()), {}, {}});
                        break;
                    case xml::kind::instruction:
                        flush();
                        it.kids.push_back(item{'P', std::string(c.name().as_string_view()), hex_of(c.text().as_string_view()), {}});
                        break;
                    default: break;
                }
            }
            flush();
            scopes.pop_back();
            return it;
        }
    };

    bool blank_hex(const std::string& h) {
        for (size_t i = 0; i + 1 < h.size(); i += 2) {
            const std::string b = h.substr(i, 2);
            if (b != "20" && b != "0a" && b != "09" && b != "0d") {
                return false;
            }
        }
        return true;
    }

    // What a reference read of a pretty form, the white space the writer
    // adds taken out, as xml::style's page and to_string's say it adds it:
    // a line break and the indentation before each node of an element, up
    // to the element's first text, whose content from there on is written
    // as it is (in an element without text, before every node and its end
    // tag). A blank text the tree holds, or any added past the first text,
    // stays and shows as a difference. The elements of the two lists are
    // matched in their order
    std::vector<item> without_indentation(const std::vector<item>& got, const std::vector<item>& want) {
        size_t before_text = 0;   // the nodes of the tree before its first text
        bool has_text = false;
        for (const item& w : want) {
            if (w.kind == 'T') {
                has_text = true;
                break;
            }
            ++before_text;
        }
        std::vector<const item*> elements;
        for (const item& w : want) {
            if (w.kind == 'S') {
                elements.push_back(&w);
            }
        }
        std::vector<item> out;
        size_t nodes = 0, element = 0;
        for (const item& g : got) {
            if (g.kind == 'T' && blank_hex(g.a) && (!has_text || nodes < before_text)) {
                continue;
            }
            item copy = g;
            if (g.kind == 'S') {
                static const std::vector<item> none;
                copy.kids = without_indentation(g.kids, element < elements.size() ? elements[element]->kids : none);
                ++element;
            }
            if (g.kind != 'T') {
                ++nodes;
            }
            out.push_back(std::move(copy));
        }
        return out;
    }

    struct written {
        std::string what;                // the tree and the form, for messages
        std::string text;                // the bytes written
        std::vector<item> want;          // what a reference must read
        bool pretty = false;
    };

    // The writer walking the tree: start, the attributes, the children, end
    void walk(const xml::writer& w, const xml& e, bool cdata) {
        w.start(e.name().as_string_view());
        for (const xml::attr& a : e.attributes()) {
            w.attribute(a.name.as_string_view(), a.value.as_string_view());
        }
        for (const xml& c : e.children()) {
            switch (c.type()) {
                case xml::kind::text:
                    if (cdata) {
                        w.cdata(c.text().as_string_view());
                    } else {
                        w.text(c.text().as_string_view());
                    }
                    break;
                case xml::kind::element: walk(w, c, cdata); break;
                case xml::kind::comment: w.comment(c.text().as_string_view()); break;
                case xml::kind::instruction: w.instruction(c.name().as_string_view(), c.text().as_string_view()); break;
                default: break;
            }
        }
        w.end();
    }

    xml rebuilt(const xml& e) {
        xml::builder b(e.name());
        for (const xml::attr& a : e.attributes()) {
            b.set(a.name, a.value);
        }
        for (const xml& c : e.children()) {
            b.push_back(c.is_element() ? rebuilt(c) : c);
        }
        return b.build();
    }

    std::string through_writer(const xml& e, const xml::style& s, bool cdata = false) {
        sgcl::tracked_ptr<sgcl::io::buffer> out = sgcl::make_tracked<sgcl::io::buffer>();
        xml::writer w(sgcl::io::writer(out), s);
        walk(w, e, cdata);
        EXPECT_TRUE(w.flush().has_value());
        return std::string(out->text().as_string_view());
    }

    // Every form of a tree: to_string compact, pretty, with the
    // declaration; the writer compact and pretty; the builder's tree
    void every_form(const std::string& name, const xml& tree, std::vector<written>& out) {
        expected_tree e;
        const std::vector<item> want{e.element(tree)};
        std::vector<item> with_declaration{item{'D', "1.0 UTF-8", {}, {}}};
        with_declaration.push_back(want[0]);
        out.push_back({name + ", compact", std::string(tree.to_string().as_string_view()), want, false});
        out.push_back({name + ", pretty", std::string(tree.to_string(xml::pretty).as_string_view()), want, true});
        out.push_back({name + ", declaration", std::string(tree.to_string(xml::style{0, true}).as_string_view()), with_declaration, false});
        out.push_back({name + ", pretty with the declaration", std::string(tree.to_string(xml::style{4, true}).as_string_view()), with_declaration, true});
        out.push_back({name + ", writer", through_writer(tree, xml::compact), want, false});
        out.push_back({name + ", writer pretty", through_writer(tree, xml::pretty), want, true});
        out.push_back({name + ", builder", std::string(rebuilt(tree).to_string().as_string_view()), want, false});
    }

    // The documents of a test read by both references; every reading held
    // to what was written
    void read_by_references(const char* test, const std::vector<written>& docs) {
        const std::string python = enc_ref::first_of({"python3"});
        const std::string go = enc_ref::go_helper("go_xml_tree", "tests/encoding/xml_references/go_tree.go");
        if (python.empty() && go.empty()) {
            GTEST_SKIP() << "no python3 and no go";
        }
        sgcl_test::TempDir dir("xml-references");
        std::string files;
        for (size_t i = 0; i < docs.size(); ++i) {
            const std::string f = (dir.path() / ("d" + std::to_string(i) + ".xml")).string();
            enc_ref::put(f, docs[i].text);
            files += " " + enc_ref::q(f);
        }
        enc_ref::runs runs(test);
        struct reference {
            const char* name;
            std::string command;
        };
        std::vector<reference> refs;
        if (!python.empty()) {
            refs.push_back({"python3 xml.sax", python + " -I " + enc_ref::q(enc_ref::source("tests/encoding/xml_references/xml_tree.py")) + files});
        }
        if (!go.empty()) {
            refs.push_back({"Go encoding/xml", enc_ref::q(go) + files});
        }
        for (const reference& r : refs) {
            auto run = runs(r.command, 300);
            ASSERT_EQ(run.status, 0) << r.name << ": " << run.err.substr(0, 400);
            std::istringstream in(run.out);
            std::string line;
            std::vector<std::string> block;
            size_t i = 0;
            while (std::getline(in, line)) {
                if (line != "%%end") {
                    block.push_back(line);
                    continue;
                }
                ASSERT_LT(i, docs.size()) << r.name;
                const written& d = docs[i];
                std::string why;
                auto got = parse_events(block, why);
                if (!got) {
                    ADD_FAILURE() << r.name << " refuses " << d.what << ": " << why << "\n" << d.text;
                } else {
                    const std::vector<item> read = d.pretty ? without_indentation(*got, d.want) : *got;
                    EXPECT_EQ(render(read), render(d.want)) << r.name << " reads " << d.what << " otherwise:\n" << d.text;
                }
                block.clear();
                ++i;
            }
            EXPECT_EQ(i, docs.size()) << r.name;
        }
    }
}

// The escapes, the empty elements, mixed content, the characters XML
// cannot hold, names past ASCII, the namespaces: every form, both
// references. Runs in about 2 s (Go's build, once a process, included).
TEST(XmlReferences_Tests, WrittenTreesReadAsWritten) {
    std::vector<written> docs;
    const xml escapes = xml("doc")
                            .set("v", "<>&\"'\t\n\r end")
                            .set("w", "]]> & \"both\" 'quotes'")
                            .push_back(xml("t", "a < b > c & d \" ' ]]> e"))
                            .push_back(xml("cr", "line\r\nnext\rlast\ttab\n"))
                            .push_back(xml("gt", "]]>"))
                            .push_back(xml("amp", "&amp; &lt; &#x41;"));
    every_form("escapes", escapes, docs);

    const xml empties = xml("r")
                            .push_back(xml("e"))
                            .push_back(xml("t", ""))
                            .push_back(xml("u").push_back(xml::text_node("")))
                            .push_back(xml("a").set("x", ""));
    every_form("empty elements", empties, docs);

    const xml mixed = xml("r")
                          .push_back(xml("p").push_back(xml::text_node("Hello ")).push_back(xml("b", "you")).push_back(xml::text_node("!")))
                          .push_back(xml("q").push_back(xml("z")))
                          .push_back(xml("m").push_back(xml("b", "x")).push_back(xml("i", "y")).push_back(xml::text_node("tail")))
                          .push_back(xml("n", "  "))
                          .push_back(xml("s").push_back(xml::comment(" c ")).push_back(xml::instruction("pi", "data")).push_back(xml("k")))
                          .push_back(xml("w").push_back(xml::text_node("\n  lead")).push_back(xml("in")).push_back(xml::text_node("trail  \n")));
    every_form("mixed content", mixed, docs);

    const std::string forbidden[] = {"\x01", "\x1f", std::string("a\0b", 3), "\x7f", "\xc2\x85", "\xff", "\xed\xa0\x80", "\xef\xbf\xbe",
                                     "\xef\xbf\xbf", "\xf4\x90\x80\x80", "\xc0\xaf", "\xe2\x82", "ok \xf0\x9f\x98\x80"};
    xml chars("chars");
    for (size_t i = 0; i < std::size(forbidden); ++i) {
        chars = chars.push_back(xml("c" + std::to_string(i), sgcl::string(forbidden[i])).set("v", sgcl::string("[" + forbidden[i] + "]")));
    }
    every_form("characters XML cannot hold", chars, docs);

    const xml names = xml("\xc5\xbc\xc3\xb3\xc5\x82w")
                          .set("\xd0\xba\xd0\xbb\xd1\x8e\xd1\x87", "\xd0\xb7\xd0\xbd\xd0\xb0\xd1\x87\xd0\xb5\xd0\xbd\xd0\xb8\xd0\xb5")
                          .push_back(xml("\xe6\x97\xa5\xe6\x9c\xac", "\xe6\x96\x87"))
                          .push_back(xml("x-y.z_1").set("_a", "1"))
                          .push_back(xml("\xd0\xb6:\xd1\x83\xd0\xb7\xd0\xb5\xd0\xbb")
                                         .set("xmlns:\xd0\xb6", "urn:\xd0\xb6")
                                         .set("\xd0\xb6:\xd0\xba", "v"));
    every_form("names past ASCII", names, docs);

    const xml spaces = xml("r")
                           .set("xmlns", "urn:default")
                           .set("xmlns:p", "urn:p")
                           .set("p:a", "1")
                           .set("b", "2")
                           .push_back(xml("p:c").set("xmlns:p", "urn:q").set("p:a", "3"))
                           .push_back(xml("e").set("xmlns", "").push_back(xml("f")))
                           .push_back(xml("g").set("xml:lang", "pl"))
                           .push_back(xml("p:h", "text"))
                           .push_back(xml("k").set("xmlns:q", "urn:q2").set("p:x", "1").set("q:x", "2"))
                           .push_back(xml("d").set("xmlns", "urn:other").push_back(xml("inner")));
    every_form("namespaces", spaces, docs);

    // what a comment and an instruction keep: a line feed, a tab, which a
    // reader reads as they are (a carriage return is refused: the test
    // below)
    const xml lines = xml("r")
                          .push_back(xml::comment("\nfirst\n\nthird\tend\n"))
                          .push_back(xml::instruction("pi", "a\nb\t\nc"))
                          .push_back(xml("k", "t"));
    every_form("comments and instructions of lines", lines, docs);

    // a carriage return in white space alone that a read took from CDATA
    // sections: a tree writes it as a section again, the return between
    // two as &#xD;, which a read keeps (the tree's road of blank CDATA)
    auto read = xml::parse(std::string_view("<doc><u><![CDATA[ ]]>&#xD;<![CDATA[ ]]></u><v><![CDATA[\t]]>&#xD;&#xD;&#xA;</v></doc>"));
    ASSERT_TRUE(read) << read.error().message();
    ASSERT_EQ(read->child("u").text(), " \r ");
    ASSERT_EQ(read->child("v").text(), "\t\r\r\n");
    every_form("blank cdata of carriage returns", *read, docs);

    ASSERT_EQ(docs.size(), 8u * 7u);
    read_by_references("xml trees", docs);
}

// What only the writer makes: the declaration, comments and instructions
// around the root, and CDATA sections, which a reference reads as the text
// given ("]]>" split across two sections, a carriage return written
// between two as &#xD;: before package 1599 it stood in the section and a
// reader made it a line feed). Runs in about 0.2 s.
TEST(XmlReferences_Tests, WriterDocumentsReadAsWritten) {
    std::vector<written> docs;
    for (bool pretty : {false, true}) {
        sgcl::tracked_ptr<sgcl::io::buffer> out = sgcl::make_tracked<sgcl::io::buffer>();
        xml::writer w(sgcl::io::writer(out), pretty ? xml::pretty : xml::compact);
        w.declaration().comment(" before ").instruction("style", "href=\"a.css\"").start("root").attribute("a", "1");
        w.cdata("<a>]]>b").text(" & ").cdata("]]>").cdata("").start("e").cdata("x]]").end().text("tail").end();
        w.comment(" after ").instruction("end");
        ASSERT_TRUE(w.flush().has_value());
        std::vector<item> want{item{'D', "1.0 UTF-8", {}, {}}, item{'C', hex_of(" before "), {}, {}}, item{'P', "style", hex_of("href=\"a.css\""), {}}};
        item root{'S', "{}root", "{}a " + hex_of("1") + ";", {}};
        root.kids.push_back(item{'T', hex_of("<a>]]>b & ]]>"), {}, {}});
        root.kids.push_back(item{'S', "{}e", {}, {item{'T', hex_of("x]]"), {}, {}}}});
        root.kids.push_back(item{'T', hex_of("tail"), {}, {}});
        want.push_back(root);
        want.push_back(item{'C', hex_of(" after "), {}, {}});
        want.push_back(item{'P', "end", "", {}});
        docs.push_back({pretty ? "writer document, pretty" : "writer document", std::string(out->text().as_string_view()), want, pretty});
    }
    // a carriage return in a CDATA section: first, last, alone, doubled,
    // before a line feed, beside "]]>" and inside it; each read back as
    // given (XML 1.0 2.11 makes one inside a section a line feed: the
    // writer writes it between two sections as &#xD;)
    const char* returns[] = {"\rA", "A\r", "\r", "a\r\rb", "a\r\nb", "]]>\r", "\r]]>", "]]\r>", "a]]\r\n]]>b", "\r\n\r\n"};
    for (bool pretty : {false, true}) {
        sgcl::tracked_ptr<sgcl::io::buffer> out = sgcl::make_tracked<sgcl::io::buffer>();
        xml::writer w(sgcl::io::writer(out), pretty ? xml::pretty : xml::compact);
        w.start("doc");
        item root{'S', "{}doc", {}, {}};
        for (size_t i = 0; i < std::size(returns); ++i) {
            const std::string name = "c" + std::to_string(i);
            w.start(name).cdata(returns[i]).end();
            root.kids.push_back(item{'S', "{}" + name, {}, {item{'T', hex_of(returns[i]), {}, {}}}});
        }
        w.end();
        ASSERT_TRUE(w.flush().has_value());
        docs.push_back({pretty ? "cdata of carriage returns, pretty" : "cdata of carriage returns", std::string(out->text().as_string_view()), {root}, pretty});
    }
    // the escapes' tree with every text as CDATA
    const xml cdata_tree = xml("doc").push_back(xml("t", "a < b ]]> c & ]]]]>")).push_back(xml("e", "")).push_back(xml("u", "\r\n"));
    expected_tree e;
    docs.push_back({"cdata tree", through_writer(cdata_tree, xml::compact, true), {e.element(cdata_tree)}, false});
    read_by_references("xml writer documents", docs);
}

// Random trees: names past ASCII, texts and values of every escape and of
// characters XML cannot hold, white space alone, mixed content, comments
// and instructions, eight levels at most; every form, both references.
// Runs in about 3 s.
TEST(XmlReferences_Tests, RandomTreesReadAsWritten) {
    std::mt19937_64 r(15990013);
    const char* names[] = {"a", "b", "item", "\xc5\xbc\xc3\xb3\xc5\x82w", "\xe6\x97\xa5\xe6\x9c\xac", "x-y", "_z", "p.q", "A1"};
    const char* texts[] = {"plain", " ", "\n", "  two  words ", "<tag>", "a&b", "\"q\" 'q'", "]]>", "\r\n", "\t", "\x01", "\xff",
                           "\xef\xbf\xbf", "za\xc5\xbc\xc3\xb3\xc5\x82\xc4\x87", "\xf0\x9f\x98\x80", "", "x"};
    const char* comments[] = {"", " c ", "a - b <x> & ]]>", "line\nnext\ttab "};
    const char* data[] = {"", "data here", "line\nnext\ttab"};
    std::function<xml(int)> make = [&](int depth) {
        xml e(names[r() % std::size(names)]);
        for (int a = int(r() % 3); a > 0; --a) {
            e = e.set(std::string("at") + std::to_string(r() % 4), texts[r() % std::size(texts)]);
        }
        for (int k = int(r() % (depth > 7 ? 1 : 5)); k > 0; --k) {
            switch (r() % 6) {
                case 0:
                case 1: e = e.push_back(xml::text_node(texts[r() % std::size(texts)])); break;
                case 2: e = e.push_back(xml::comment(comments[r() % std::size(comments)])); break;
                case 3: e = e.push_back(xml::instruction("pi" + std::to_string(r() % 3), data[r() % std::size(data)])); break;
                default: e = e.push_back(make(depth + 1)); break;
            }
        }
        return e;
    };
    std::vector<written> docs;
    for (int i = 0; i < 200; ++i) {
        every_form("random tree " + std::to_string(i), make(0), docs);
    }
    read_by_references("xml random trees", docs);
}

// A carriage return in a comment or an instruction's data, which a reader
// makes a line feed (XML 1.0 2.11) and no character reference can keep
// there, is refused on every road (package 1599; before it was written
// as it is and read back as a line feed): the writer's comment() and
// instruction() keep errc::syntax as their first mistake, nothing written
// of it, and xml::comment and xml::instruction throw invalid_argument. A
// tree read from a document never holds one there: the read made it a
// line feed already. Data starting with the return is refused for the
// return, the check standing before that of data starting with white
// space.
TEST(XmlReferences_Tests, ACarriageReturnInACommentOrAnInstructionIsRefused) {
    const char* texts[] = {"\r", "\ra", "a\r", "a\r\nb", "a\rb\r\rc"};
    for (const char* t : texts) {
        SCOPED_TRACE(::testing::PrintToString(std::string(t)));
        for (bool is_comment : {true, false}) {
            sgcl::tracked_ptr<sgcl::io::buffer> out = sgcl::make_tracked<sgcl::io::buffer>();
            xml::writer w{sgcl::io::writer(out)};
            w.start("a");
            if (is_comment) {
                w.comment(t);
            } else {
                w.instruction("pi", t);
            }
            ASSERT_TRUE(w.last_error().has_value());
            EXPECT_EQ(w.last_error()->code(), sgcl::encoding::errc::syntax);
            EXPECT_EQ(std::string(w.last_error()->message().as_string_view()),
                      is_comment ? "a comment cannot hold a carriage return" : "an instruction's data cannot hold a carriage return");
            EXPECT_FALSE(w.flush().has_value());
            EXPECT_EQ(std::string(out->text().as_string_view()).find('\r'), std::string::npos) << "nothing of it written";
        }
        try {
            (void)xml::comment(t);   // nodiscard: only the throw is tested
            ADD_FAILURE() << "xml::comment took a carriage return";
        } catch (const std::invalid_argument& e) {
            EXPECT_STREQ(e.what(), "sgcl::encoding::xml: a comment cannot hold a carriage return");
        }
        try {
            (void)xml::instruction("pi", t);   // nodiscard: only the throw is tested
            ADD_FAILURE() << "xml::instruction took a carriage return";
        } catch (const std::invalid_argument& e) {
            EXPECT_STREQ(e.what(), "sgcl::encoding::xml: an instruction's data cannot hold a carriage return");
        }
    }
    // a line feed and a tab stay what they are
    EXPECT_EQ(xml::comment("a\nb\tc").text(), "a\nb\tc");
    EXPECT_EQ(xml::instruction("pi", "a\nb\tc").text(), "a\nb\tc");
    // a read's comment and instruction hold a line feed where a return stood
    auto read = xml::parse(std::string_view("<a><!--x\r\ny\rz--><?pi d\r\ne\r?></a>"), xml::options{.keep_comments = true});
    ASSERT_TRUE(read) << read.error().message();
    ASSERT_EQ(read->children().size(), 2u);
    EXPECT_EQ(read->children()[0].text(), "x\ny\nz");
    EXPECT_EQ(read->children()[1].text(), "d\ne\n");
    EXPECT_TRUE(read->to_string().as_string_view().find('\r') == std::string_view::npos);
}
#endif
