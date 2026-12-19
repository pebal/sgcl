//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The XML family after the audit (DESIGN 540, package P16a): the inputs the
// audit found quadratic, each timed at n and 4n (tests/common/linearity.h)
// and, in Release without a sanitizer, at the size the audit named
// against a bound of a second; the canonical form of a document with the nodes around its root;
// white space alone kept where it is an element's whole content or a CDATA
// section; XPath's round() and number() at their edges, its fast steps
// against the step taken node by node; a field named {uri}local written
// and read back.
#include <tests/encoding/xml_common.h>
#include <tests/common/linearity.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace sgcl::encoding;
using namespace xml_test;

// The bounds of a second hold in Release without a sanitizer (a
// sanitizer's Release build defines NDEBUG too)
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define XML_AUDIT_TIMED 0
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define XML_AUDIT_TIMED 0
#endif
#endif
#ifndef XML_AUDIT_TIMED
#ifdef NDEBUG
#define XML_AUDIT_TIMED 1
#else
#define XML_AUDIT_TIMED 0
#endif
#endif

namespace {
    // The seconds a call takes
    template<class F>
    double seconds(F&& f) {
        const auto start = std::chrono::steady_clock::now();
        f();
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }

    // The bytes of ASCII text in UTF-16LE, its mark in front
    std::string utf16le(std::string_view ascii) {
        std::string out = "\xFF\xFE";
        for (char c : ascii) {
            out += c;
            out += '\0';
        }
        return out;
    }

    std::string empty_elements(size_t n) {
        std::string body = "<r>";
        for (size_t i = 0; i < n; ++i) {
            body += "<a/>";
        }
        return body + "</r>";
    }

    const std::string Latin1 = "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>";

    // A root of n namespace declarations (p0="u0" ...) and `children`
    // empty elements under it
    std::string declarations(size_t n, size_t children) {
        std::string doc = "<r";
        for (size_t i = 0; i < n; ++i) {
            doc += " xmlns:p" + std::to_string(i) + "=\"u" + std::to_string(i) + "\"";
        }
        doc += ">";
        for (size_t i = 0; i < children; ++i) {
            doc += "<c/>";
        }
        return doc + "</r>";
    }

    // The canonical form of declarations(n, children) by an inclusive
    // method: the root renders every declaration, sorted by prefix; the
    // children inherit them, rendered already
    std::string declarations_canonical(size_t n, size_t children, bool exclusive) {
        std::vector<std::string> prefixes;
        for (size_t i = 0; i < n; ++i) {
            prefixes.push_back("p" + std::to_string(i));
        }
        std::sort(prefixes.begin(), prefixes.end());
        std::string out = "<r";
        if (!exclusive) {
            for (const auto& p : prefixes) {
                out += " xmlns:" + p + "=\"u" + p.substr(1) + "\"";
            }
        }
        out += ">";
        for (size_t i = 0; i < children; ++i) {
            out += "<c></c>";
        }
        return out + "</r>";
    }

    xml tree_of(const std::string& text, bool comments = false) {
        xml::options o;
        o.keep_comments = comments;
        return xml::parse(string(text), o).value();
    }

    // n siblings <p/> under a root
    xml siblings(size_t n) {
        std::string doc = "<r>";
        for (size_t i = 0; i < n; ++i) {
            doc += "<p/>";
        }
        return tree_of(doc + "</r>");
    }

    // A node of a result as a line: what tells two nodes apart
    std::string line_of(const xpath::node& n) {
        return std::to_string(int(n.kind)) + "|" + std::string(n.name.as_string_view()) + "|" + std::string(n.text.as_string_view()) + "|"
             + std::string(n.value.to_string().as_string_view());
    }

    std::vector<std::string> lines_of(const vector<xpath::node>& nodes) {
        std::vector<std::string> out;
        for (const auto& n : nodes) {
            out.push_back(line_of(n));
        }
        return out;
    }
}

// --- enc-text-rest 1: the offset of a token in a transcoded document --------

// A document in ISO-8859-1 or in UTF-16 is turned into UTF-8 whole; the
// offset of each token was counted from the front of it again, so that a
// document of n tokens cost n² (minutes for 4 MB of <a/>)
TEST(XmlAudit_Tests, ATranscodedDocumentReadsInLinearTime) {
    auto latin1 = linearity::measure([](size_t n) { return string(Latin1 + empty_elements(n)); },
                                     [](const string& doc) { return xml::parse(doc); });
    ASSERT_TRUE(latin1.linear) << "ISO-8859-1: " << latin1.describe();
    auto sixteen = linearity::measure([](size_t n) { return string(utf16le(empty_elements(n))); },
                                      [](const string& doc) { return xml::parse(doc); });
    ASSERT_TRUE(sixteen.linear) << "UTF-16: " << sixteen.describe();
    // the same tree as the document in UTF-8
    const std::string small = empty_elements(1000);
    const xml utf8 = xml::parse(string(small)).value();
    EXPECT_EQ(xml::parse(string(Latin1 + small)).value(), utf8);
    EXPECT_EQ(xml::parse(string(utf16le(small))).value(), utf8);
#if XML_AUDIT_TIMED
    // the audit's sizes: 4 MB of <a/>
    const size_t n = (size_t(4) << 20) / 4;
    for (const std::string& doc : {Latin1 + empty_elements(n), utf16le(empty_elements(n))}) {
        const string text(doc);
        bool ok = false;
        const double s = seconds([&] { ok = xml::parse(text).has_value(); });
        EXPECT_TRUE(ok);
        EXPECT_LT(s, 1.0) << doc.size() << " bytes";
    }
#endif
}

// The offsets stay those of the input's bytes: a token after characters of
// one byte in ISO-8859-1 and two in UTF-8, and a token read after the
// stream's error was counted at the end of the data (the count goes back
// from there)
TEST(XmlAudit_Tests, OffsetsInATranscodedDocument) {
    // é is one byte in ISO-8859-1 and two in UTF-8: the error at '&' is
    // past three bytes of <r>, two of é, four of <b/>
    const std::string latin = Latin1 + "<r>\xE9\xE9<b/>&bad;</r>";
    auto d = dump(latin);
    ASSERT_FALSE(d.ok);
    EXPECT_EQ(d.error->code(), errc::undefined_entity);
    EXPECT_EQ(d.error->offset(), Latin1.size() + 9);
    for (size_t piece : {1, 2, 7}) {
        auto s = dump_stream(latin, piece);
        ASSERT_FALSE(s.ok);
        EXPECT_EQ(s.error->offset(), Latin1.size() + 9) << "in pieces of " << piece;
    }
    // the offsets of the tokens, one after another: <a> at 0, <b> at 3, t
    // at 6, </b> at 7, u at 11, </a> at 12, two bytes a character past
    // the mark
    // (the first past the mark: it was 0, the offset before the first bytes
    // were looked at); from a stream in pieces the same; UTF-8's mark the
    // same, three bytes
    xml::reader r(string(utf16le("<a><b>t</b>u</a>")));
    std::vector<uint64_t> at;
    while (r.peek()) {
        at.push_back(r.offset());
        r.next();
    }
    EXPECT_FALSE(r.last_error().has_value());
    EXPECT_EQ(at, (std::vector<uint64_t>{2, 8, 14, 16, 24, 26}));
    xml::reader pieces(sgcl::make_tracked<enc_test::dribble>(utf16le("<a><b>t</b>u</a>"), 2));
    std::vector<uint64_t> piece_at;
    while (pieces.peek()) {
        piece_at.push_back(pieces.offset());
        pieces.next();
    }
    EXPECT_EQ(piece_at, at);
    xml::reader marked(string("\xEF\xBB\xBF<a/>"));
    ASSERT_TRUE(marked.peek().has_value());
    EXPECT_EQ(marked.offset(), 3u);
    xml::reader plain(string("<a/>"));
    ASSERT_TRUE(plain.peek().has_value());
    EXPECT_EQ(plain.offset(), 0u);
    // UTF-16 from a stream that fails after "<a><b/>te": the stream's error
    // is placed at the end of the data, and the place the reading stopped
    // ("te", which no '<' ends) is counted back from there
    xml::reader f(sgcl::make_tracked<enc_test::failing>(utf16le("<a><b/>te")));
    while (f.peek()) {
        f.next();
    }
    ASSERT_TRUE(f.last_error().has_value());
    EXPECT_EQ(f.last_error()->code(), errc::io);
    EXPECT_EQ(f.last_error()->offset(), 2u + 2 * 9);
    EXPECT_EQ(f.offset(), 2u + 2 * 7);
}

// --- enc-text 1: C14N with many namespaces in scope ---------------------------

// Every element compared every prefix in scope with every other: a root of
// 20 000 declarations and 1 000 children was minutes in each method
TEST(XmlAudit_Tests, CanonicalWithManyNamespacesInScope) {
    struct Method {
        xml::canonical_method method;
        bool comments;
    };
    const Method methods[] = {
        {xml::canonical_method::c14n_1_0, false}, {xml::canonical_method::c14n_1_0, true},
        {xml::canonical_method::c14n_1_1, false}, {xml::canonical_method::c14n_1_1, true},
        {xml::canonical_method::exclusive, false}, {xml::canonical_method::exclusive, true},
    };
    for (const auto& m : methods) {
        xml::canonical_options o;
        o.method = m.method;
        o.comments = m.comments;
        auto r = linearity::measure([](size_t n) { return tree_of(declarations(n, 200)); },
                                    [&o](const xml& t) { return t.canonical(o); });
        ASSERT_TRUE(r.linear) << "method " << int(m.method) << ": " << r.describe();
        const bool exclusive = m.method == xml::canonical_method::exclusive;
        EXPECT_EQ(tree_of(declarations(300, 20)).canonical(o), string(declarations_canonical(300, 20, exclusive)));
    }
#if XML_AUDIT_TIMED
    const xml big = tree_of(declarations(20000, 1000));
    const std::string inclusive = declarations_canonical(20000, 1000, false);
    const std::string exclusive = declarations_canonical(20000, 1000, true);
    for (const auto& m : methods) {
        xml::canonical_options o;
        o.method = m.method;
        o.comments = m.comments;
        string out;
        const double s = seconds([&] { out = big.canonical(o); });
        EXPECT_LT(s, 1.0) << "method " << int(m.method);
        EXPECT_EQ(out, string(m.method == xml::canonical_method::exclusive ? exclusive : inclusive));
    }
#endif
}

// What an element below the apex renders: its own declarations, against
// the ones its written parent rendered
TEST(XmlAudit_Tests, CanonicalRedeclarations) {
    xml::canonical_options inclusive;
    // a prefix bound again to another URI, and back
    EXPECT_EQ(*xml::canonicalize("<a xmlns:p='u1'><b xmlns:p='u2'><c xmlns:p='u1'/></b><d xmlns:p='u1'/></a>", inclusive),
              "<a xmlns:p=\"u1\"><b xmlns:p=\"u2\"><c xmlns:p=\"u1\"></c></b><d></d></a>");
    // the default undeclared and declared again
    EXPECT_EQ(*xml::canonicalize("<a xmlns='u'><b xmlns=''><c xmlns='u'/><e/></b></a>", inclusive),
              "<a xmlns=\"u\"><b xmlns=\"\"><c xmlns=\"u\"></c><e></e></b></a>");
    // an empty default where none was rendered: nothing
    EXPECT_EQ(*xml::canonicalize("<a><b xmlns=''/></a>", inclusive), "<a><b></b></a>");
    // the apex of a subtree renders everything in scope; below it, nothing
    // inherited again
    xml t = tree_of("<r xmlns:q='uq' xmlns='d'><s xmlns:z='uz'><t><u xmlns:q='uq2'/></t></s></r>");
    xml::canonical_options sub;
    sub.subtree = t.children()[0];
    EXPECT_EQ(t.canonical(sub), "<s xmlns=\"d\" xmlns:q=\"uq\" xmlns:z=\"uz\"><t><u xmlns:q=\"uq2\"></u></t></s>");
    // exclusive: what is used, a prefix of many attributes once
    xml::canonical_options exclusive;
    exclusive.method = xml::canonical_method::exclusive;
    EXPECT_EQ(*xml::canonicalize("<a xmlns:p='u' xmlns:q='v'><p:b p:x='1' p:y='2' q:z='3'/></a>", exclusive),
              "<a><p:b xmlns:p=\"u\" xmlns:q=\"v\" p:x=\"1\" p:y=\"2\" q:z=\"3\"></p:b></a>");
    // InclusiveNamespaces: a listed prefix in scope, and one that is not
    exclusive.inclusive_prefixes.push_back(string("q"));
    exclusive.inclusive_prefixes.push_back(string("none"));
    EXPECT_EQ(*xml::canonicalize("<a xmlns:p='u' xmlns:q='v'><b/></a>", exclusive), "<a xmlns:q=\"v\"><b></b></a>");
    // the xml: attributes the apex inherits: the nearest of each name
    xml lang = tree_of("<r xml:lang='en' xml:space='preserve'><s xml:lang='pl'><t id='x'/></s></r>");
    xml::canonical_options apex;
    apex.subtree = lang.children()[0].children()[0];
    apex.method = xml::canonical_method::c14n_1_0;
    EXPECT_EQ(lang.canonical(apex), "<t id=\"x\" xml:lang=\"pl\" xml:space=\"preserve\"></t>");
    apex.method = xml::canonical_method::c14n_1_1;
    EXPECT_EQ(lang.canonical(apex), "<t id=\"x\" xml:lang=\"pl\" xml:space=\"preserve\"></t>");
    // its own xml:lang wins
    xml own = tree_of("<r xml:lang='en'><t xml:lang='de'/></r>");
    xml::canonical_options mine;
    mine.subtree = own.children()[0];
    EXPECT_EQ(own.canonical(mine), "<t xml:lang=\"de\"></t>");
    // xml:id: inherited by 1.0, not by 1.1, nothing by the exclusive method
    xml id = tree_of("<r xml:id='i' xml:lang='en'><t/></r>");
    xml::canonical_options below;
    below.subtree = id.children()[0];
    below.method = xml::canonical_method::c14n_1_0;
    EXPECT_EQ(id.canonical(below), "<t xml:id=\"i\" xml:lang=\"en\"></t>");
    below.method = xml::canonical_method::c14n_1_1;
    EXPECT_EQ(id.canonical(below), "<t xml:lang=\"en\"></t>");
    below.method = xml::canonical_method::exclusive;
    EXPECT_EQ(id.canonical(below), "<t></t>");
}

// The exclusive method with a long InclusiveNamespaces PrefixList (one an
// xmldsig signature carries, unchecked before its digest): every element
// looked up every listed prefix and sorted them, the list's length times
// the elements; now the list is looked at whole on the apex alone, below
// it each declaration of an element against the list
TEST(XmlAudit_Tests, CanonicalWithALongPrefixList) {
    struct Input {
        xml tree;
        xml::canonical_options o;
    };
    auto input = [](size_t n) {
        std::string doc = "<r xmlns:p='u'>";
        for (size_t i = 0; i < n; ++i) {
            doc += "<a/>";
        }
        Input in{tree_of(doc + "</r>"), {}};
        in.o.method = xml::canonical_method::exclusive;
        for (size_t i = 0; i < n; ++i) {
            in.o.inclusive_prefixes.push_back(string(i % 2 ? std::string("p") : "q" + std::to_string(i)));
        }
        return in;
    };
    auto expected = [](size_t n) {
        std::string out = "<r xmlns:p=\"u\">";
        for (size_t i = 0; i < n; ++i) {
            out += "<a></a>";
        }
        return out + "</r>";
    };
    auto r = linearity::measure(input, [](const Input& in) { return in.tree.canonical(in.o); });
    ASSERT_TRUE(r.linear) << r.describe();
    {
        const Input small = input(50);
        EXPECT_EQ(small.tree.canonical(small.o), string(expected(50)));
    }
#if XML_AUDIT_TIMED
    // 250 000 listed prefixes over 10 000 elements
    Input big = input(10000);
    for (size_t i = 0; i < 240000; ++i) {
        big.o.inclusive_prefixes.push_back(string("p"));
    }
    string out;
    const double s = seconds([&] { out = big.tree.canonical(big.o); });
    EXPECT_LT(s, 1.0);
    EXPECT_EQ(out, string(expected(10000)));
#endif
    // below the apex a listed prefix the element declares again, to another
    // URI or to the same one, and the default
    xml::canonical_options listed;
    listed.method = xml::canonical_method::exclusive;
    listed.inclusive_prefixes.push_back(string("p"));
    listed.inclusive_prefixes.push_back(string("p"));
    listed.inclusive_prefixes.push_back(string("#default"));
    EXPECT_EQ(*xml::canonicalize("<r xmlns:p='u'><a xmlns:p='v'><b/></a><c xmlns:p='u'/></r>", listed),
              "<r xmlns:p=\"u\"><a xmlns:p=\"v\"><b></b></a><c></c></r>");
    EXPECT_EQ(*xml::canonicalize("<x:r xmlns:x='ux' xmlns='d'><x:a xmlns=''><x:b/></x:a><x:c/></x:r>", listed),
              "<x:r xmlns=\"d\" xmlns:x=\"ux\"><x:a xmlns=\"\"><x:b></x:b></x:a><x:c></x:c></x:r>");
    // a prefix bound below the apex for the first time: rendered where it is
    // declared, unused or not
    EXPECT_EQ(*xml::canonicalize("<r><a xmlns:p='u'><b/></a></r>", listed), "<r><a xmlns:p=\"u\"><b></b></a></r>");
    // the apex of a subtree: the whole list against what is in scope there
    xml t = tree_of("<r xmlns:p='u' xmlns:q='w'><s><t/></s></r>");
    listed.subtree = t.children()[0];
    EXPECT_EQ(t.canonical(listed), "<s xmlns:p=\"u\"><t></t></s>");
}

// --- enc-text 8: the xml:base fixup of C14N 1.1 -------------------------------

// The dot segments were removed with an erase at the front of the path for
// each segment: 1 MB of xml:base was tens of seconds
TEST(XmlAudit_Tests, XmlBaseFixupInLinearTime) {
    auto base_of = [](size_t n) {
        std::string b;
        for (size_t i = 0; i < n; ++i) {
            b += "a/";
        }
        return b;
    };
    auto doc_of = [&](size_t n) {
        return tree_of("<r xml:base=\"" + base_of(n) + "\"><s xml:base=\"x\" id=\"s\"/></r>");
    };
    xml::canonical_options o;
    o.method = xml::canonical_method::c14n_1_1;
    auto r = linearity::measure(doc_of, [&o](const xml& t) {
        xml::canonical_options sub = o;
        sub.subtree = t.children()[0];
        return t.canonical(sub);
    });
    ASSERT_TRUE(r.linear) << r.describe();
    xml small = doc_of(3);
    xml::canonical_options sub = o;
    sub.subtree = small.children()[0];
    EXPECT_EQ(small.canonical(sub), "<s id=\"s\" xml:base=\"a/a/a/x\"></s>");
    // the dot segments themselves: a segment added and taken back, n times
    auto dots = linearity::measure([](size_t n) {
        std::string p;
        for (size_t i = 0; i < n; ++i) {
            p += "a/../";
        }
        return p + "z";
    }, [](const std::string& p) { return sgcl::encoding::detail::c14n_remove_dots(p); });
    ASSERT_TRUE(dots.linear) << dots.describe();
    EXPECT_EQ(sgcl::encoding::detail::c14n_remove_dots("a/../a/../z"), "z");   // a relative path stays relative (C14N 1.1 §2.4)
#if XML_AUDIT_TIMED
    const size_t n = (size_t(1) << 20) / 2;   // 1 MB of a/
    xml big = doc_of(n);
    xml::canonical_options whole = o;
    whole.subtree = big.children()[0];
    string out;
    const double s = seconds([&] { out = big.canonical(whole); });
    EXPECT_LT(s, 1.0);
    EXPECT_EQ(out, string("<s id=\"s\" xml:base=\"" + base_of(n) + "x\"></s>"));
#endif
}

// The bases of many ancestors: each join went over the path joined so far
// again, 511 ancestors of 2 KB relative bases about 10⁸ steps; now each
// base costs its own length. The joins one after another give what
// c14n_join gives, base by base
TEST(XmlAudit_Tests, XmlBaseOfManyAncestors) {
    auto nested = [](size_t n) {
        std::string doc;
        for (size_t i = 0; i < n; ++i) {
            doc += "<r xml:base=\"ab/cd/\">";
        }
        doc += "<s xml:base=\"x\"/>";
        for (size_t i = 0; i < n; ++i) {
            doc += "</r>";
        }
        xml::options deep;
        deep.max_depth = uint32_t(n + 2);
        return xml::parse(string(doc), deep).value();
    };
    auto apex = [](const xml& t) {
        xml a = t;
        while (a.children().size() == 1 && a.children()[0].name() == "r") {
            a = a.children()[0];
        }
        return a.children()[0];
    };
    xml::canonical_options o;
    o.method = xml::canonical_method::c14n_1_1;
    linearity::Options sizes;
    sizes.n = 64;
    sizes.max_n = size_t(1) << 16;
    auto r = linearity::measure(nested, [&o, &apex](const xml& t) {
        xml::canonical_options sub = o;
        sub.subtree = apex(t);
        return t.canonical(sub);
    }, sizes);
    ASSERT_TRUE(r.linear) << r.describe();
    const xml three = nested(3);
    xml::canonical_options sub = o;
    sub.subtree = apex(three);
    EXPECT_EQ(three.canonical(sub), "<s xml:base=\"ab/cd/ab/cd/ab/cd/x\"></s>");
    // the joiner against c14n_join, every sequence of three references
    const char* refs[] = {"", "a/", "a", "../b/", "./c/../d", "/abs/x", "//host/p/q", "http://h/x/y", "?q", "#f",
                          "g?y#s", "..", "x/./", "a/../..", "../../../g"};
    size_t compared = 0;
    for (const char* x : refs) {
        for (const char* y : refs) {
            for (const char* z : refs) {
                sgcl::encoding::detail::C14nBaseJoin join;
                std::string chained;
                for (const char* ref : {x, y, z}) {
                    join.join(ref);
                    chained = sgcl::encoding::detail::c14n_join(chained, ref);
                    EXPECT_EQ(join.str(), chained) << x << " " << y << " " << z;
                }
                ++compared;
            }
        }
    }
    EXPECT_EQ(compared, std::size(refs) * std::size(refs) * std::size(refs));
}

// Canonical XML 1.1 §2.4's join-URI-References: RFC 3986 §5.2 with a
// relative xml:base joined to a relative one staying relative, the
// reference's fragment left out, a base's trailing ".." made "../". The
// references of RFC 3986 §5.4 against http://a/b/c/d;p?q (an absolute base:
// RFC's results but the fragments), the appendix's table of
// remove_dot_segments, and the joins of §2.4's and §3.8's examples
TEST(XmlAudit_Tests, XmlBaseJoinAsC14n11) {
    const std::string base = "http://a/b/c/d;p?q";
    const std::pair<const char*, const char*> cases[] = {
        {"g", "http://a/b/c/g"}, {"./g", "http://a/b/c/g"}, {"g/", "http://a/b/c/g/"}, {"/g", "http://a/g"},
        {"//g", "http://g"}, {"?y", "http://a/b/c/d;p?y"}, {"g?y", "http://a/b/c/g?y"}, {"#s", "http://a/b/c/d;p?q"},
        {"g#s", "http://a/b/c/g"}, {"g?y#s", "http://a/b/c/g?y"}, {";x", "http://a/b/c/;x"}, {"g;x", "http://a/b/c/g;x"},
        {"", "http://a/b/c/d;p?q"}, {".", "http://a/b/c/"}, {"./", "http://a/b/c/"}, {"..", "http://a/b/"},
        {"../", "http://a/b/"}, {"../g", "http://a/b/g"}, {"../..", "http://a/"}, {"../../", "http://a/"},
        {"../../g", "http://a/g"},
        // abnormal
        {"../../../g", "http://a/g"}, {"../../../../g", "http://a/g"}, {"/./g", "http://a/g"}, {"/../g", "http://a/g"},
        {"g.", "http://a/b/c/g."}, {".g", "http://a/b/c/.g"}, {"g..", "http://a/b/c/g.."}, {"..g", "http://a/b/c/..g"},
        {"./../g", "http://a/b/g"}, {"./g/.", "http://a/b/c/g/"}, {"g/./h", "http://a/b/c/g/h"}, {"g/../h", "http://a/b/c/h"},
        {"g;x=1/./y", "http://a/b/c/g;x=1/y"}, {"g;x=1/../y", "http://a/b/c/y"},
    };
    for (const auto& [ref, want] : cases) {
        EXPECT_EQ(sgcl::encoding::detail::c14n_join(base, ref), want) << ref;
    }
    // the appendix's table
    const std::pair<const char*, const char*> dots[] = {
        {"no/.././/pseudo-netpath/seg/file.ext", "pseudo-netpath/seg/file.ext"},
        {"no/..//.///pseudo-netpath/seg/file.ext", "pseudo-netpath/seg/file.ext"},
        {"yes/no//..//.///pseudo-netpath/seg/file.ext", "yes/pseudo-netpath/seg/file.ext"},
        {"no/../yes", "yes"},
        {"no/../yes/", "yes/"},
        {"no/../yes/no/..", "yes/"},
        {"../../no/../..", "../../../"},
        {"no/../..", "../"},
        {"no/..", ""},
        {"no/../", ""},
        {"/a/b/c/./../../g", "/a/g"},
        {"mid/content=5/../6", "mid/6"},
        {"../../..", "../../../"},
        {"no/../../", "../"},
        {"..yes/..no/..no/..no/../../../..yes", "..yes/..yes"},
        {"..yes/..no/..no/..no/../../../..yes/", "..yes/..yes/"},
        {"../..", "../../"},
        {".", ""},
        {"./", ""},
        {"./.", ""},
        {"//no/..", "/"},
        {"../../no/..", "../../"},
        {"../../no/../", "../../"},
        {"yes/no/../", "yes/"},
        {"yes/no/no/../..", "yes/"},
        {"yes/no/no/no/../../..", "yes/"},
        {"yes/no/../yes/no/no/../..", "yes/yes/"},
        {"yes/no/no/no/../../../yes", "yes/yes"},
        {"yes/no/no/no/../../../yes/", "yes/yes/"},
        {"/no/../", "/"},
        {"/yes/no/../", "/yes/"},
        {"/yes/no/no/../..", "/yes/"},
        {"/yes/no/no/no/../../..", "/yes/"},
        {"../../..no/..", "../../"},
        {"../../..no/../", "../../"},
        {"..yes/..no/../", "..yes/"},
        {"..yes/..no/..no/../..", "..yes/"},
        {"..yes/...no/..no/..no/../../..", "..yes/"},
        {"..yes/..no/../..yes/..no/..no/../..", "..yes/..yes/"},
        {"/..no/../", "/"},
        {"/..yes/..no/../", "/..yes/"},
        {"/..yes/..no/..no/../..", "/..yes/"},
        {"/..yes/..no/..no/..no/../../..", "/..yes/"},
        {"/", "/"},
        {"/.", "/"},
        {"/./", "/"},
        {"/./.", "/"},
        {"/././", "/"},
        {"/..", "/"},
        {"/../..", "/"},
        {"/../../..", "/"},
        {"//..", "/"},
        {"//..//..", "/"},
        {"//..//..//..", "/"},
        {"/./..", "/"},
        {"/./.././..", "/"},
        {"/./.././.././..", "/"},
        {"..", "../"},
        {"../", "../"}
    };
    for (const auto& [in, want] : dots) {
        EXPECT_EQ(sgcl::encoding::detail::c14n_remove_dots(in), want) << in;
    }
    EXPECT_EQ(sgcl::encoding::detail::c14n_remove_dots(""), "");
    // two relative bases join into a relative one; a base's trailing ".."
    EXPECT_EQ(sgcl::encoding::detail::c14n_join("..", ".."), "../../");
    EXPECT_EQ(sgcl::encoding::detail::c14n_join("abc/", "../"), "");
    EXPECT_EQ(sgcl::encoding::detail::c14n_join("../", "../"), "../../");
    EXPECT_EQ(sgcl::encoding::detail::c14n_join("a/..", "x"), "x");
    EXPECT_EQ(sgcl::encoding::detail::c14n_join("a/b#f", "c#g"), "a/c");
    // §2.4's example: a ("foo/bar") kept, b and c ("..") left out above d
    // ("x"): their bases over d's, "../../x"; and d alone, a left out too
    EXPECT_EQ(sgcl::encoding::detail::c14n_join("..", sgcl::encoding::detail::c14n_join("..", "x")), "../../x");
    EXPECT_EQ(sgcl::encoding::detail::c14n_join(sgcl::encoding::detail::c14n_join("..", ".."), "x"), "../../x");
    xml::canonical_options v11;
    v11.method = xml::canonical_method::c14n_1_1;
    const xml d = tree_of("<a xml:base='foo/bar'><b xml:base='..'><c xml:base='..'><d xml:base='x'/></c></b></a>");
    xml::canonical_options only_d = v11;
    only_d.subtree = d.children()[0].children()[0].children()[0];
    EXPECT_EQ(d.canonical(only_d), "<d xml:base=\"../x\"></d>");
    // §3.8's: doc ("something/else") and e2 ("bar/") left out above e3 ("foo")
    const xml e = tree_of("<doc xml:base='something/else'><e1/><e2 xml:base='bar/'><e3 xml:base='foo'/></e2></doc>");
    xml::canonical_options only_e3 = v11;
    only_e3.subtree = e.children()[1].children()[0];
    EXPECT_EQ(e.canonical(only_e3), "<e3 xml:base=\"something/bar/foo\"></e3>");
    xml::canonical_options only_e1 = v11;
    only_e1.subtree = e.children()[0];
    EXPECT_EQ(e.canonical(only_e1), "<e1 xml:base=\"something/else\"></e1>");
}

// --- enc-text 11: the nodes before and after the root ------------------------

// Canonical XML 1.0 §3.1: the instructions and (with comments) the
// comments outside the root element, a line break between each and the
// root; the declaration, the DOCTYPE and the white space outside gone
TEST(XmlAudit_Tests, CanonicalizeKeepsTheNodesAroundTheRoot) {
    xml::canonical_options with;
    with.comments = true;
    xml::canonical_options without;
    EXPECT_EQ(*xml::canonicalize("<?pi x?><a/><!--c-->", with), "<?pi x?>\n<a></a>\n<!--c-->");
    EXPECT_EQ(*xml::canonicalize("<?pi x?><a/><!--c-->", without), "<?pi x?>\n<a></a>");
    EXPECT_EQ(*xml::canonicalize("<!--before--><a/><?after?>", with), "<!--before-->\n<a></a>\n<?after?>");
    EXPECT_EQ(*xml::canonicalize("<!--before--><a/><?after?>", without), "<a></a>\n<?after?>");
    // the specification's example
    const char* spec = "<?xml version=\"1.0\"?>\n\n"
                       "<?xml-stylesheet   href=\"doc.xsl\"\n   type=\"text/xsl\"   ?>\n\n"
                       "<!DOCTYPE doc SYSTEM \"doc.dtd\">\n\n"
                       "<doc>Hello, world!<!-- Comment 1 --></doc>\n\n"
                       "<?pi-without-data     ?>\n\n"
                       "<!-- Comment 2 -->\n\n"
                       "<!-- Comment 3 -->";
    EXPECT_EQ(*xml::canonicalize(spec, without),
              "<?xml-stylesheet href=\"doc.xsl\"\n   type=\"text/xsl\"   ?>\n<doc>Hello, world!</doc>\n<?pi-without-data?>");
    EXPECT_EQ(*xml::canonicalize(spec, with),
              "<?xml-stylesheet href=\"doc.xsl\"\n   type=\"text/xsl\"   ?>\n<doc>Hello, world!<!-- Comment 1 --></doc>\n"
              "<?pi-without-data?>\n<!-- Comment 2 -->\n<!-- Comment 3 -->");
    // the exclusive method the same
    xml::canonical_options exclusive;
    exclusive.method = xml::canonical_method::exclusive;
    EXPECT_EQ(*xml::canonicalize("<?p?>\n<a xmlns:q='u'/>\n<?r?>", exclusive), "<?p?>\n<a></a>\n<?r?>");
    // nothing around the root: the root alone, as before
    EXPECT_EQ(*xml::canonicalize("<?xml version='1.0'?>\n<a/>\n", with), "<a></a>");
    // a document that does not read after its root is that error
    EXPECT_EQ(xml::canonicalize("<?p?><a/><b/>", with).error().code(), errc::syntax);
    // the same over a tree read from the text (XML Signature's URI=""), so
    // that a node of the tree is left out: the instructions and comments
    // around the root as canonicalize writes them, the subtree named gone
    const string text(spec);
    for (const auto* o : {&with, &without}) {
        xml::options read;
        read.keep_whitespace = true;
        read.keep_comments = o->comments;
        const xml tree = xml::parse(text, read).value();
        EXPECT_EQ(*sgcl::encoding::detail::xml_canonical_document(text, tree, *o), *xml::canonicalize(text, *o));
    }
    const string signed_text("<?a x?>\n<!--c-->\n<r><s>1</s><sig><v/></sig></r>\n<?b?>");
    const xml signed_tree = xml::parse(signed_text, {.keep_whitespace = true}).value();
    xml::canonical_options left_out;
    left_out.exclude = signed_tree.children()[1];
    EXPECT_EQ(*sgcl::encoding::detail::xml_canonical_document(signed_text, signed_tree, left_out), "<?a x?>\n<r><s>1</s></r>\n<?b?>");
    EXPECT_EQ(sgcl::encoding::detail::xml_canonical_document(string("<?p?><a/><b/>"), tree_of("<a/>"), without).error().code(), errc::syntax);
}

// --- enc-text-rest 6: white space alone ---------------------------------------

// The text of white space alone that is an element's whole content, and
// any text holding a CDATA section, is the element's text; white space
// between elements is left out as before
TEST(XmlAudit_Tests, WhiteSpaceThatIsContent) {
    EXPECT_EQ(tree_of("<a> </a>").text(), " ");
    EXPECT_EQ(tree_of("<a> </a>").children().size(), 1u);
    EXPECT_EQ(tree_of("<a><![CDATA[ ]]></a>").text(), " ");
    EXPECT_EQ(tree_of("<a>\n\t</a>").text(), "\n\t");
    // between elements: left out
    xml r = tree_of("<r>\n  <a> </a>\n  <b> <c/> </b>\n</r>");
    ASSERT_EQ(r.children().size(), 2u);
    EXPECT_EQ(r.children()[0].text(), " ");
    ASSERT_EQ(r.children()[1].children().size(), 1u);
    EXPECT_TRUE(r.children()[1].children()[0].is_element());
    // a CDATA section among white space between elements: the whole run kept
    xml cdata = tree_of("<a>\n  <![CDATA[ ]]>\n  <b/></a>");
    ASSERT_EQ(cdata.children().size(), 2u);
    EXPECT_EQ(cdata.children()[0].text(), "\n   \n  ");
    // a comment left out joins the white space around it, the whole content
    EXPECT_EQ(tree_of("<a> <!--c--> </a>").text(), "  ");
    // a kept comment or an instruction is a node beside it: left out
    EXPECT_EQ(tree_of("<a> <!--c--> </a>", true).children().size(), 1u);
    EXPECT_EQ(tree_of("<a> <?p?> </a>").children().size(), 1u);
    // the reader's read() and skip() the same
    xml::reader one(string("<a> </a>"));
    one.next();
    auto t = one.read();
    ASSERT_TRUE(t.has_value());
    EXPECT_EQ(t->text(), " ");
    EXPECT_FALSE(one.read().has_value());
    xml::reader two(string("<a> <b/> </a>"));
    two.next();
    EXPECT_EQ(two.read()->name(), "b");
    EXPECT_FALSE(two.read().has_value());
    xml::reader skip(string("<a> </a>"));
    skip.next();
    EXPECT_TRUE(skip.skip());
    EXPECT_FALSE(skip.skip());
    EXPECT_TRUE(skip.next()->is_end("a"));
    xml::reader cd(string("<a><b/><![CDATA[ ]]></a>"));
    cd.next();
    EXPECT_EQ(cd.read()->name(), "b");
    auto kept = cd.read();
    ASSERT_TRUE(kept.has_value());
    EXPECT_EQ(kept->text(), " ");
    // an empty CDATA section is no text, as before; kept with the white space
    EXPECT_TRUE(tree_of("<a><![CDATA[]]></a>").children().empty());
    xml::options keep;
    keep.keep_whitespace = true;
    EXPECT_EQ(xml::parse(string("<a><![CDATA[]]></a>"), keep).value().children().size(), 1u);
    xml::reader none(string("<a><![CDATA[]]></a>"));
    none.next();
    EXPECT_FALSE(none.skip());
    // white space a CDATA section held, beside elements: written as a CDATA
    // section again, so that it reads back (a carriage return, which a
    // section cannot hold, beside it as a reference)
    for (const char* doc : {"<a><b/><![CDATA[ ]]></a>", "<a><b/>&#13;<![CDATA[ ]]></a>", "<a><b/><![CDATA[ ]]>&#13;</a>",
                            "<a><b/>&#13;<![CDATA[]]></a>", "<a>\n  <![CDATA[\t]]>\n  <b/></a>"}) {
        const xml first = tree_of(doc);
        ASSERT_EQ(first.children().size(), 2u) << doc;
        for (const auto* style : {&xml::compact, &xml::pretty}) {
            const string written = first.to_string(*style);
            auto again = xml::parse(written);
            ASSERT_TRUE(again.has_value()) << doc;
            EXPECT_EQ(*again, first) << doc << " -> " << written.as_string_view();
            EXPECT_EQ(again->to_string(*style), written) << doc;
        }
    }
    EXPECT_EQ(tree_of("<a><b/><![CDATA[ ]]></a>").to_string(), "<a><b/><![CDATA[ ]]></a>");
    EXPECT_EQ(tree_of("<a><b/>&#13;<![CDATA[]]></a>").to_string(), "<a><b/>&#xD;<![CDATA[]]></a>");
    // a text node made by hand is text, written as such
    EXPECT_EQ(xml("a").push_back(xml("b")).push_back(xml::text_node(" ")).to_string(), "<a><b/> </a>");
    // a value of white space written and read back
    struct spaced {
        string s;
        string a;
        void describe(field_list& f) {
            f.add("s", s);
            f.add("a", a).attribute();
        }
    };
    spaced v{" ", "  "};
    auto text = xml::stringify("x", v);
    ASSERT_TRUE(text.has_value());
    auto back = xml::parse<spaced>(*text);
    ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
    EXPECT_EQ(back->s, " ");
    EXPECT_EQ(back->a, "  ");
    // a text field of white space alone beside child elements: a CDATA
    // section, which a read keeps; alone in its element, as it is
    struct mixed {
        string t;
        string b = "x";
        void describe(field_list& f) {
            f.add("t", t).text();
            f.add("b", b);
        }
    };
    mixed m{" \n"};
    auto mtext = xml::stringify("e", m);
    ASSERT_TRUE(mtext.has_value());
    EXPECT_EQ(*mtext, "<e><![CDATA[ \n]]><b>x</b></e>");
    auto mback = xml::parse<mixed>(*mtext);
    ASSERT_TRUE(mback.has_value()) << mback.error().message().as_string_view();
    EXPECT_EQ(mback->t, " \n");
    EXPECT_EQ(mback->b, "x");
    struct only {
        string t;
        void describe(field_list& f) {
            f.add("t", t).text();
        }
    };
    auto otext = xml::stringify("e", only{" "});
    ASSERT_TRUE(otext.has_value());
    EXPECT_EQ(*otext, "<e> </e>");
    EXPECT_EQ(xml::parse<only>(*otext).value().t, " ");
}

// read() and skip() take a comment the tree leaves out as the tree does:
// the text on both sides of it is one text, and white space with nothing
// else beside it the element's whole content
TEST(XmlAudit_Tests, ReaderJoinsTextAcrossALeftOutComment) {
    for (const char* doc : {"<p> <!--c--></p>", "<p> <!--c--> </p>", "<p><!--c--> <!--d--></p>"}) {
        const string tree_text = tree_of(doc).text();
        xml::reader r{string(doc)};
        r.next();
        auto t = r.read();
        ASSERT_TRUE(t.has_value()) << doc;
        EXPECT_EQ(t->text(), tree_text) << doc;
        EXPECT_FALSE(r.read().has_value()) << doc;
        EXPECT_TRUE(r.next()->is_end("p")) << doc;
        xml::reader s{string(doc)};
        s.next();
        EXPECT_TRUE(s.skip()) << doc;
        EXPECT_FALSE(s.skip()) << doc;
        EXPECT_TRUE(s.next()->is_end("p")) << doc;
    }
    EXPECT_EQ(tree_of("<p> <!--c--></p>").text(), " ");
    // a text with a comment inside it: one text, as the tree has it
    ASSERT_EQ(tree_of("<r>a<!--c-->b<x/></r>").children().size(), 2u);
    xml::reader r(string("<r>a<!--c-->b<x/></r>"));
    r.next();
    auto ab = r.read();
    ASSERT_TRUE(ab.has_value());
    EXPECT_EQ(ab->text(), "ab");
    EXPECT_EQ(r.read()->name(), "x");
    EXPECT_FALSE(r.read().has_value());
    xml::reader s(string("<r>a<!--c-->b<x/></r>"));
    s.next();
    EXPECT_TRUE(s.skip());
    EXPECT_EQ(s.peek()->name(), "x");
    EXPECT_TRUE(s.skip());
    EXPECT_FALSE(s.skip());
    // the node begins where its text begins: the offset of a text read
    // where an element is asked for, and of an element after white space
    // left out
    struct item {
        int n = 0;
        void describe(field_list& f) {
            f.add("n", n).attribute();
        }
    };
    xml::reader typed(string("<r>a<!--c-->b<x/></r>"));
    typed.next();
    EXPECT_FALSE(typed.read<item>().has_value());
    ASSERT_TRUE(typed.last_error().has_value());
    EXPECT_EQ(typed.last_error()->offset(), 3u);
    xml::reader plain(string("<r>a</r>"));   // the start of the text, not of the end tag after it
    plain.next();
    EXPECT_FALSE(plain.read<item>().has_value());
    ASSERT_TRUE(plain.last_error().has_value());
    EXPECT_EQ(plain.last_error()->offset(), 3u);
    xml::reader spaced(string("<r>\n  <!--c-->\n  <x n='z'/></r>"));
    spaced.next();
    EXPECT_FALSE(spaced.read<item>().has_value());
    ASSERT_TRUE(spaced.last_error().has_value());
    EXPECT_EQ(spaced.last_error()->offset(), 17u);
    // a kept comment is a node between the texts
    xml::options keep;
    keep.keep_comments = true;
    xml::reader k(string("<r>a<!--c-->b</r>"), keep);
    k.next();
    EXPECT_EQ(k.read()->text(), "a");
    EXPECT_EQ(k.read()->type(), xml::kind::comment);
    EXPECT_EQ(k.read()->text(), "b");
    EXPECT_FALSE(k.read().has_value());
}

// The forms in a task the same
TEST(XmlAudit_Tests, AsyncReaderJoinsTextAcrossALeftOutComment) {
    auto t = sgcl::async::spawn([]() -> sgcl::async::task<int> {
        const char* doc = "<r><p> <!--c--></p>a<!--c-->b<x/></r>";
        xml::reader r{string(doc)};
        (void)co_await r.async_next();
        (void)co_await r.async_next();   // <p>
        auto blank = co_await r.async_read();
        if (!blank || blank->text() != " ") {
            co_return -1;
        }
        if (co_await r.async_read()) {
            co_return -2;
        }
        (void)co_await r.async_next();   // </p>
        auto ab = co_await r.async_read();
        if (!ab || ab->text() != "ab") {
            co_return -3;
        }
        if (!co_await r.async_skip() || co_await r.async_skip()) {
            co_return -4;
        }
        xml::reader s{string(doc)};
        (void)co_await s.async_next();
        (void)co_await s.async_next();   // <p>
        if (!co_await s.async_skip() || co_await s.async_skip()) {
            co_return -5;
        }
        (void)co_await s.async_next();   // </p>
        if (!co_await s.async_skip()) {
            co_return -6;
        }
        auto x = co_await s.async_peek();
        if (!x || !x->is_start("x")) {
            co_return -7;
        }
        co_return 1;
    }());
    EXPECT_EQ(t.wait(), 1);
    sgcl::async::scheduler::stop();
}

// --- enc-text 16, enc-text-rest 4, 11 and enc-text 18: XPath -------------------

// A namespace node of each prefix in scope at each element: its newest
// binding, the empty default not one, in the order of those bindings
TEST(XmlAudit_Tests, XPathNamespaceNodes) {
    xml t = tree_of("<a xmlns:p='u1' xmlns='d'><b xmlns:p='u2' xmlns=''/><c/></a>");
    auto names = [&](const char* path) {
        std::vector<std::string> out;
        for (const auto& n : xpath(path).nodes(t)) {
            out.push_back(std::string(n.name.as_string_view()) + "=" + std::string(n.text.as_string_view()));
        }
        return out;
    };
    const std::string x = "xml=http://www.w3.org/XML/1998/namespace";
    // a and c are in the default namespace d, which a name without a prefix
    // does not match (XPath 1.0 §2.3): by local-name()
    EXPECT_EQ(names("/*/namespace::*"), (std::vector<std::string>{x, "p=u1", "=d"}));
    EXPECT_EQ(names("//b/namespace::*"), (std::vector<std::string>{x, "p=u2"}));
    EXPECT_EQ(names("//*[local-name() = 'c']/namespace::*"), (std::vector<std::string>{x, "p=u1", "=d"}));   // the outer bindings again
    EXPECT_TRUE(names("//c/namespace::*").empty());
    EXPECT_EQ(names("//b/namespace::p"), (std::vector<std::string>{"p=u2"}));
    // prefixes declared again at each level, and the outer bindings back,
    // in the order of their declarations, when the inner ones end
    t = tree_of("<a xmlns:p='1' xmlns:q='2'><b xmlns:p='3'><c xmlns:q='4' xmlns:p='5'/><d/></b><e xmlns:r='6'/></a>");
    EXPECT_EQ(names("//c/namespace::*"), (std::vector<std::string>{x, "q=4", "p=5"}));
    EXPECT_EQ(names("//d/namespace::*"), (std::vector<std::string>{x, "q=2", "p=3"}));
    EXPECT_EQ(names("//b/namespace::*"), (std::vector<std::string>{x, "q=2", "p=3"}));
    EXPECT_EQ(names("//e/namespace::*"), (std::vector<std::string>{x, "p=1", "q=2", "r=6"}));
    // the cost: each element's bindings once, not each with every other
    auto r = linearity::measure([](size_t n) { return tree_of(declarations(n, 50)); },
                                [](const xml& d) { return xpath("count(//namespace::*)").number_of(d); });
    ASSERT_TRUE(r.linear) << r.describe();
    EXPECT_EQ(xpath("count(//namespace::*)").number_of(tree_of(declarations(100, 50))), 101.0 * 51);
    // the namespace nodes laid out are bounded: past a million and 64
    // times the other nodes, no result (2001 x 601 would be 1.2·10^6 here;
    // 20 000 declarations over 50 000 elements were 10^9 nodes, 32 GB)
    const xml crowded = tree_of(declarations(2000, 600));
    EXPECT_TRUE(std::isnan(xpath("count(//namespace::*)").number_of(crowded)));
    EXPECT_TRUE(xpath("//c/namespace::*").select(crowded).empty());
    EXPECT_EQ(xpath("count(//c)").number_of(crowded), 600);   // without the namespace axis, as before
}

// Steps over many nodes whose axes overlap: one union, or each axis only
// as far as its position. //p/following::* over 100 000 siblings was
// 5·10⁹ entries
TEST(XmlAudit_Tests, XPathStepsOverManyNodes) {
    const char* paths[] = {
        "//p/following::*", "//p/following::*[1]", "//p/following::q[1]", "//p/preceding::*", "//p/preceding::*[1]",
        "//p/following-sibling::*", "//p/following-sibling::*[1]", "//p/following-sibling::q[1]",
        "//p/preceding-sibling::*", "//p/preceding-sibling::*[1]", "//p/preceding-sibling::q[2]",
        "//p/descendant-or-self::*", "//*/descendant::p[1]",
    };
    for (const char* path : paths) {
        auto r = linearity::measure([](size_t n) { return siblings(n); },
                                    [path](const xml& d) { return xpath(path).select(d).size(); });
        EXPECT_TRUE(r.linear) << path << ": " << r.describe();
    }
    xml few = siblings(5);
    EXPECT_EQ(xpath("//p/following::*").select(few).size(), 4u);
    EXPECT_EQ(xpath("//p/following::*[1]").select(few).size(), 4u);
    EXPECT_EQ(xpath("//p/following::q[1]").select(few).size(), 0u);
    EXPECT_EQ(xpath("//p/preceding-sibling::*[1]").select(few).size(), 4u);
    EXPECT_EQ(xpath("//p/preceding-sibling::*[4]").select(few).size(), 1u);
    EXPECT_EQ(xpath("//p/preceding-sibling::*[5]").select(few).size(), 0u);
    EXPECT_EQ(xpath("//p/following::*[0]").select(few).size(), 0u);
    EXPECT_EQ(xpath("//p/following::*[1.5]").select(few).size(), 0u);
#if XML_AUDIT_TIMED
    xml big = siblings(100000);
    for (const char* path : {"//p/following::*", "//p/following::*[1]"}) {
        size_t count = 0;
        const double s = seconds([&] { count = xpath(path).select(big).size(); });
        EXPECT_LT(s, 1.0) << path;
        EXPECT_EQ(count, 99999u) << path;
    }
#endif
}

// The fast steps give what the step taken node by node gives: a step
// without predicates, or with predicates of the node alone ([true()],
// [not(self::c)]), against the same after [position() > 0], which takes
// each node's axis; a number against [position() = n]; over a tree of
// every kind of node, from every kind
TEST(XmlAudit_Tests, XPathFastStepsAsTheGeneralOnes) {
    xml t = tree_of("<r a='1'>\n<b id='b1'>t1<c x='1'/><!--k--><c x='2'>t2</c><?p d?></b>"
                    "<b id='b2'><d><c x='3'/><c/></d>t3<e><c/></e></b><e/>t4</r>", true);
    const char* contexts[] = {"/", "//*", "//@*", "//text()", "//c", "//comment()", "//processing-instruction()", "//d", "/r"};
    const char* axes[] = {"following", "preceding", "following-sibling", "preceding-sibling", "descendant",
                          "descendant-or-self", "child", "ancestor", "ancestor-or-self", "parent", "self", "attribute"};
    const char* tests[] = {"*", "node()", "c", "text()", "comment()"};
    size_t compared = 0;
    for (const char* c : contexts) {
        for (const char* a : axes) {
            for (const char* n : tests) {
                const std::string step = std::string(c) + (std::string(c) == "/" ? "" : "/") + a + "::" + n;
                const std::string each = step + "[position() > 0]";
                EXPECT_EQ(lines_of(xpath(string(step)).nodes(t)), lines_of(xpath(string(each)).nodes(t))) << step;
                EXPECT_EQ(lines_of(xpath(string(step + "[true()]")).nodes(t)), lines_of(xpath(string(each)).nodes(t))) << step;
                EXPECT_EQ(lines_of(xpath(string(step + "[not(self::c)][. = .]")).nodes(t)),
                          lines_of(xpath(string(each + "[not(self::c)][. = .]")).nodes(t))) << step;
                for (int k = 1; k <= 3; ++k) {
                    const std::string at = step + "[" + std::to_string(k) + "]";
                    const std::string general = step + "[position() = " + std::to_string(k) + "]";
                    EXPECT_EQ(lines_of(xpath(string(at)).nodes(t)), lines_of(xpath(string(general)).nodes(t))) << at;
                }
                // a second predicate after the number
                EXPECT_EQ(lines_of(xpath(string(step + "[2][self::c]")).nodes(t)),
                          lines_of(xpath(string(step + "[position() = 2][self::c]")).nodes(t))) << step;
                ++compared;
            }
        }
    }
    EXPECT_EQ(compared, std::size(contexts) * std::size(axes) * std::size(tests));
    // from more than a few nodes, a positional step searches an index of
    // the test's nodes made once: the same nodes
    std::string many = "<r>";
    for (int i = 0; i < 30; ++i) {
        many += "<b i='" + std::to_string(i) + "'>" + (i % 3 == 0 ? "<c/>" : "") + (i % 2 ? "t" : "") + "<d><c/></d></b>";
    }
    const xml wide = tree_of(many + "</r>");
    for (const char* c : {"//*", "//b", "//d", "//c", "//text()", "//@i"}) {
        for (const char* a : {"following", "preceding", "following-sibling", "preceding-sibling", "descendant", "descendant-or-self"}) {
            for (const char* n : {"*", "c", "node()", "text()"}) {
                const std::string step = std::string(c) + "/" + a + "::" + n;
                const std::string each = step + "[position() > 0]";
                EXPECT_EQ(lines_of(xpath(string(step)).nodes(wide)), lines_of(xpath(string(each)).nodes(wide))) << step;
                EXPECT_EQ(lines_of(xpath(string(step + "[not(self::c)]")).nodes(wide)),
                          lines_of(xpath(string(each + "[not(self::c)]")).nodes(wide))) << step;
                for (int k = 1; k <= 3; ++k) {
                    const std::string at = step + "[" + std::to_string(k) + "]";
                    const std::string general = step + "[position() = " + std::to_string(k) + "]";
                    EXPECT_EQ(lines_of(xpath(string(at)).nodes(wide)), lines_of(xpath(string(general)).nodes(wide))) << at;
                }
            }
        }
    }
    // a few known: the nearest first on a reverse axis
    EXPECT_EQ(xpath("string(//c[@x='2']/preceding::c[1]/@x)").string_of(t), "1");
    EXPECT_EQ(xpath("name(//c[@x='3']/preceding::*[1])").string_of(t), "c");   // c x=2: its ancestors b2, d are not preceding
    EXPECT_EQ(xpath("string(//c[@x='3']/preceding::*[1]/@x)").string_of(t), "2");
    EXPECT_EQ(xpath("count(//c[@x='3']/preceding::*)").number_of(t), 3);   // b1, c x=1, c x=2
    EXPECT_EQ(xpath("count(//c/following::c)").number_of(t), 4);
}

// Predicates of a step from many nodes. One that keeps a node by the node
// alone is evaluated once a node over the union of the axes
// (//p/following::*[@x] over 100 000 siblings was each p's axis filtered
// again); a positional step inside a predicate, run again for each node,
// searches an index made once a run (it was made again for each node), and
// from one node it walks until its walks have passed the document
TEST(XmlAudit_Tests, XPathPredicatesOverManyNodes) {
    auto marked = [](size_t n) {   // n siblings p, every other with x='1'
        std::string doc = "<r>";
        for (size_t i = 0; i < n; ++i) {
            doc += i % 2 ? "<p x='1'/>" : "<p/>";
        }
        return tree_of(doc + "</r>");
    };
    for (const char* path : {"//p/following::*[@x]", "//p/preceding::*[@x]", "//p/following-sibling::*[not(@x)]",
                             "//p/preceding-sibling::p[@x][@x = 1]", "//p/following::*[@x][. = .]",
                             "//p[following::q[1]]", "//p[preceding::q[1]]", "//p[following-sibling::q[1]]",
                             "//p[following::q]", "//p[preceding::q]", "//p[following::p[@x]]", "//p[following::*[@y]]",
                             "//p[following-sibling::*]", "/r/p/parent::*[count(*) > 1]", "//p/ancestor-or-self::*[@x]",
                             "//p[../q]", "//p[../q[1]]", "//p[../*[@y]]", "//p[../p[@y][2]]"}) {
        auto r = linearity::measure(marked, [path](const xml& d) { return xpath(path).select(d).size(); });
        EXPECT_TRUE(r.linear) << path << ": " << r.describe();
    }
    auto groups = [](size_t n) {   // n / 20 elements x of 17 f and a p
        std::string doc = "<r>";
        for (size_t i = 0; i < n / 20 + 1; ++i) {
            doc += "<x>";
            for (int k = 0; k < 17; ++k) {
                doc += "<f/>";
            }
            doc += "<p/></x>";
        }
        return tree_of(doc + "</r>");
    };
    for (const char* path : {"//x[f/following::p[1]]", "//x[f/following-sibling::p[1]]", "//x[f/preceding::f[1]]"}) {
        auto r = linearity::measure(groups, [path](const xml& d) { return xpath(path).select(d).size(); });
        EXPECT_TRUE(r.linear) << path << ": " << r.describe();
        EXPECT_EQ(xpath(path).select(groups(200)).size(), 11u) << path;
    }
    const xml few = marked(6);
    EXPECT_EQ(xpath("count(//p/following::*[@x])").number_of(few), 3);
    EXPECT_EQ(xpath("count(//p/preceding::*[@x])").number_of(few), 2);
    EXPECT_EQ(xpath("count(//p/following-sibling::*[not(@x)])").number_of(few), 2);
    EXPECT_EQ(xpath("count(//p[following::q[1]])").number_of(few), 0);
    EXPECT_EQ(xpath("count(//p[following::p[1]])").number_of(few), 5);
    EXPECT_EQ(xpath("count(//p[following::p[@x][1]])").number_of(few), 5);
    EXPECT_EQ(xpath("count(//p[preceding-sibling::p[@x][2]])").number_of(few), 2);   // the last two: two p x before each
    // a path in a predicate asked whether it has a node: its last step as
    // far as its first node; a step of the other axes filtered once a node
    EXPECT_EQ(xpath("count(//p[following::q])").number_of(few), 0);
    EXPECT_EQ(xpath("count(//p[following::p[@x]])").number_of(few), 5);
    EXPECT_EQ(xpath("count(//p[following-sibling::*[not(@x)]])").number_of(few), 4);
    EXPECT_EQ(xpath("count(//p[preceding::*[@x]])").number_of(few), 4);
    EXPECT_EQ(xpath("count(//p[following::*[@y]])").number_of(few), 0);
    EXPECT_EQ(xpath("count(/r/p/parent::*[count(*) > 1])").number_of(few), 1);
    EXPECT_EQ(xpath("count(//p/ancestor-or-self::*[@x])").number_of(few), 3);
    EXPECT_EQ(xpath("count(//p[../p[@x]])").number_of(few), 6);
    // the child axis through the parent: walked as far as the position,
    // then the sibling index (the parent's every child for each p was
    // O(n^2) over a flat document)
    EXPECT_EQ(xpath("count(//p[../q])").number_of(few), 0);
    EXPECT_EQ(xpath("count(//p[../q[1]])").number_of(few), 0);
    EXPECT_EQ(xpath("count(//p[../*[@y]])").number_of(few), 0);
    EXPECT_EQ(xpath("count(//p[../p[2]])").number_of(few), 6);
    EXPECT_EQ(xpath("count(//p[../p[@x][3]])").number_of(few), 6);
    EXPECT_EQ(xpath("count(//p[../p[@x][4]])").number_of(few), 0);
    EXPECT_EQ(xpath("count(/r/p[2])").number_of(few), 1);
    // predicates of the node alone before the number ([@x][2]): the axis
    // taken as far as the second node that passes them (it was each
    // parent's every child for each p, O(n^2))
    EXPECT_EQ(xpath("count(//p[../p[@x][2]])").number_of(few), 6);
    EXPECT_EQ(xpath("count(/r/p[@x][2]/preceding-sibling::p)").number_of(few), 3);
    EXPECT_EQ(xpath("count(/r/p[not(@x)][3]/preceding-sibling::p)").number_of(few), 4);
    EXPECT_EQ(xpath("count(/r/p[@x][2][@x])").number_of(few), 1);
    EXPECT_EQ(xpath("count(/r/p[@x][4])").number_of(few), 0);
    EXPECT_EQ(xpath("count(/r/p[2][@x])").number_of(few), 1);
    EXPECT_EQ(xpath("count(/r/p[1][@x])").number_of(few), 0);
    EXPECT_EQ(xpath("count(//p/following-sibling::p[@x][1])").number_of(few), 3);
#if XML_AUDIT_TIMED
    const xml big = marked(100000);
    size_t count = 0;
    const double s = seconds([&] { count = xpath("//p/following::*[@x]").select(big).size(); });
    EXPECT_LT(s, 1.0);
    EXPECT_EQ(count, 50000u);
#endif
}

// Node-set against node-set: a value of one among the other's, without
// every pair; //a = //b over 50 000 each was 2.5·10⁹ comparisons
TEST(XmlAudit_Tests, XPathNodeSetComparisons) {
    auto pairs = [](size_t n) {
        std::string doc = "<r>";
        for (size_t i = 0; i < n; ++i) {
            doc += "<a>" + std::to_string(i) + "</a><b>" + std::to_string(n + i) + "</b>";
        }
        return tree_of(doc + "</r>");
    };
    for (const char* e : {"//a = //b", "//a != //a[1]", "//a > //b", "//a >= //b"}) {
        auto r = linearity::measure(pairs, [e](const xml& d) { return xpath(e).boolean_of(d); });
        EXPECT_TRUE(r.linear) << e << ": " << r.describe();
    }
    xml t = tree_of("<r><a>1</a><a>2</a><b>2</b><b>3</b><c>x</c><c>x</c><n>NaN</n></r>");
    struct Case {
        const char* e;
        bool value;
    };
    const Case cases[] = {
        {"//a = //b", true}, {"//a = //c", false}, {"//a != //b", true}, {"//c != //c", false}, {"//c = //c", true},
        {"//a != //a[1]", true}, {"//a[1] != //a[1]", false}, {"//a < //b", true}, {"//b < //a", false},
        {"//a <= //b", true}, {"//b <= //a", true}, {"//b > //a", true}, {"//a > //b", false}, {"//a >= //b", true},
        {"//a < //c", false}, {"//a < //n", false}, {"//nothing = //a", false}, {"//nothing != //a", false},
        {"//a < //nothing", false},
    };
    for (const auto& c : cases) {
        EXPECT_EQ(xpath(c.e).boolean_of(t), c.value) << c.e;
    }
}

// id(): the xml:id values indexed once a run, not every attribute against
// every id at each call
TEST(XmlAudit_Tests, XPathIdIsIndexed) {
    auto refs = [](size_t n) {
        std::string doc = "<r>";
        for (size_t i = 0; i < n; ++i) {
            doc += "<e xml:id='i" + std::to_string(i) + "' ref='i" + std::to_string((i * 7) % n) + "'/>";
        }
        return tree_of(doc + "</r>");
    };
    auto r = linearity::measure(refs, [](const xml& d) { return xpath("count(//e[id(@ref)])").number_of(d); });
    EXPECT_TRUE(r.linear) << r.describe();
    EXPECT_EQ(xpath("count(//e[id(@ref)])").number_of(refs(10)), 10);
    xml t = tree_of("<r><a xml:id='x'/><b xml:id='y'/><c id='z'/><d xml:id='x'/></r>");
    EXPECT_EQ(xpath("count(id('x y z'))").number_of(t), 3);   // a, b and d: id is not xml:id
    EXPECT_EQ(xpath("name(id(' y ')[1])").string_of(t), "b");
    EXPECT_EQ(xpath("count(id('none'))").number_of(t), 0);
    EXPECT_EQ(xpath("count(id(//b/@xml:id))").number_of(t), 1);
}

// round() is the nearest integer, a half up, never a sum that rounds
// (enc-text-rest 11); number() of a fraction too small is 0, of an
// integer too large Infinity (enc-text 18)
TEST(XmlAudit_Tests, XPathRoundAndNumberAtTheirEdges) {
    xml t = tree_of("<r/>");
    EXPECT_EQ(xpath("round(0.49999999999999994)").number_of(t), 0);
    EXPECT_EQ(xpath("round(4503599627370497)").number_of(t), 4503599627370497.0);
    EXPECT_EQ(xpath("round(-4503599627370497)").number_of(t), -4503599627370497.0);
    EXPECT_EQ(xpath("round(2.5)").number_of(t), 3);
    EXPECT_EQ(xpath("round(-2.5)").number_of(t), -2);
    EXPECT_EQ(xpath("round(-0.4)").string_of(t), "0");
    EXPECT_TRUE(std::signbit(xpath("round(-0.4)").number_of(t)));
    EXPECT_EQ(xpath("round(1.4999999999999998)").number_of(t), 1);
    const std::string zeros(400, '0');
    EXPECT_EQ(xpath(string("number('0." + zeros + "1')")).number_of(t), 0);
    EXPECT_TRUE(std::signbit(xpath(string("number('-0." + zeros + "1')")).number_of(t)));
    EXPECT_EQ(xpath(string("number('." + zeros + "1')")).number_of(t), 0);
    EXPECT_EQ(xpath(string("number('1" + zeros + "')")).number_of(t), std::numeric_limits<double>::infinity());
    EXPECT_EQ(xpath(string("number('-1" + zeros + ".5')")).number_of(t), -std::numeric_limits<double>::infinity());
    EXPECT_EQ(xpath(string("number('00" + zeros + "1')")).number_of(t), 1);
}

// --- enc-text-rest 14: a field named {uri}local written --------------------

// Read by namespace and now written too: an element as local declaring
// its namespace, an attribute under a prefix its element declares
TEST(XmlAudit_Tests, ExpandedNamesAreWritten) {
    struct entry {
        string title;
        string lang;
        string id;
        string plain;
        void describe(field_list& f) {
            f.add("{http://www.w3.org/2005/Atom}title", title);
            f.add("{http://www.w3.org/XML/1998/namespace}lang", lang).attribute();
            f.add("{urn:x}id", id).attribute();
            f.add("{}plain", plain).attribute();
        }
    };
    entry e{"T", "pl", "7", "p"};
    auto text = xml::stringify("{http://www.w3.org/2005/Atom}entry", e);
    ASSERT_TRUE(text.has_value()) << text.error().message().as_string_view();
    auto tree = xml::parse(*text);
    ASSERT_TRUE(tree.has_value()) << tree.error().message().as_string_view();
    EXPECT_EQ(tree->local_name(), "entry");
    EXPECT_EQ(tree->namespace_uri(), "http://www.w3.org/2005/Atom");
    EXPECT_EQ(tree->child("{http://www.w3.org/2005/Atom}title").text(), "T");
    EXPECT_EQ(tree->attribute("{urn:x}id").value_or(""), "7");
    EXPECT_EQ(tree->attribute("xml:lang").value_or(""), "pl");
    EXPECT_EQ(tree->attribute("plain").value_or(""), "p");
    auto back = xml::parse<entry>(*text);
    ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
    EXPECT_EQ(back->title, "T");
    EXPECT_EQ(back->lang, "pl");
    EXPECT_EQ(back->id, "7");
    EXPECT_EQ(back->plain, "p");
    // a generated prefix past the ones the type uses itself
    struct taken {
        string declared = "urn:mine";
        string mine;
        string other;
        void describe(field_list& f) {
            f.add("xmlns:ns1", declared).attribute();
            f.add("ns1:a", mine).attribute();
            f.add("{urn:other}b", other).attribute();
        }
    };
    taken k;
    k.mine = "m";
    k.other = "o";
    auto ktext = xml::stringify("k", k);
    ASSERT_TRUE(ktext.has_value()) << ktext.error().message().as_string_view();
    auto ktree = xml::parse(*ktext).value();
    EXPECT_EQ(ktree.attribute("{urn:mine}a").value_or(""), "m");
    EXPECT_EQ(ktree.attribute("{urn:other}b").value_or(""), "o");
    EXPECT_EQ(ktree.attribute("xmlns:ns2").value_or(""), "urn:other");
    // names that are none: refused when written (a constructor: the
    // fields differ object by object, so the type is described per object)
    struct bad {
        string v;
        const char* name;
        bool attribute;
        bad(const char* v_, const char* name_, bool attribute_)
        : v(v_), name(name_), attribute(attribute_) {
        }
        void describe(field_list& f) {
            auto added = f.add(name, v);
            if (attribute) {
                added.attribute();
            }
        }
    };
    for (auto [name, attribute] : {std::pair{"{http://www.w3.org/2000/xmlns/}x", false}, std::pair{"{urn:x}a:b", false},
                                   std::pair{"{http://www.w3.org/XML/1998/namespace}x", false}, std::pair{"{}", false},
                                   std::pair{"{urn:x", false}, std::pair{"{http://www.w3.org/2000/xmlns/}x", true},
                                   std::pair{"{urn:x}a:b", true}, std::pair{"{urn:x}", true}, std::pair{"{}xmlns", true}}) {
        bad b{"v", name, attribute};
        auto w = xml::stringify("r", b);
        ASSERT_FALSE(w.has_value()) << name;
        EXPECT_EQ(w.error().code(), errc::unsupported_value) << name;
    }
    // an element "{uri}local" and an attribute field xmlns: refused when it
    // would put the element in another namespace, written once when the same
    struct declares {
        string ns;
        string v = "x";
        void describe(field_list& f) {
            f.add("xmlns", ns).attribute();
            f.add("v", v);
        }
    };
    declares other{"urn:other"};
    auto refused = xml::stringify("{urn:x}e", other);
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(refused.error().code(), errc::unsupported_value);
    // an element of no namespace, "{}local": xmlns="" written, so that it
    // is in none inside a default namespace too
    declares none{""};
    auto bare = xml::stringify("{}e", none);
    ASSERT_TRUE(bare.has_value()) << bare.error().message().as_string_view();
    EXPECT_EQ(*bare, "<e xmlns=\"\"><v>x</v></e>");
    declares same{"urn:x"};
    auto written = xml::stringify("{urn:x}e", same);
    ASSERT_TRUE(written.has_value()) << written.error().message().as_string_view();
    auto read = xml::parse(*written);
    ASSERT_TRUE(read.has_value()) << written->as_string_view();
    EXPECT_EQ(read->namespace_uri(), "urn:x");
    EXPECT_EQ(read->attributes().size(), 1u);
    EXPECT_EQ(read->child("{urn:x}v").text(), "x");
}
