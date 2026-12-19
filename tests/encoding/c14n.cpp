//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// xml::canonical (Canonical XML 1.0 and 1.1, Exclusive XML Canonicalization
// 1.0). Against libxml2 (tools/c14n_oracle.c writes c14n_tests.h): six
// documents of namespaces declared, redeclared, undeclared and unused, xml:
// attributes inherited, xml:base joined, comments, instructions, escapes of
// text and attributes, each in the six methods, whole, as the subtree of an
// element with its ancestors' context, and without an enveloped Signature,
// the exclusive method with an InclusiveNamespaces list too; byte for byte.
// Then the algorithms' URIs, canonicalize of a text, a node of another tree,
// the empty node, and that a canonical form is its own canonical form.
#include <tests/encoding/common.h>
#include <tests/encoding/c14n_tests.h>

#include <string>
#include <vector>

using namespace sgcl::encoding;

namespace {
    xml read(std::string_view text) {
        xml::options o;
        o.keep_comments = true;
        o.keep_whitespace = true;
        return xml::parse(string(text), o).value();
    }

    xml::canonical_method method_of(int libxml2) {
        return libxml2 == 0 ? xml::canonical_method::c14n_1_0 : libxml2 == 1 ? xml::canonical_method::exclusive : xml::canonical_method::c14n_1_1;
    }
}

TEST(C14n_Tests, AsLibxml2WritesIt) {
    size_t n = 0;
    for (const auto& c : c14n_oracle::cases) {
        xml doc = read(c14n_oracle::documents[c.document]);
        xml::canonical_options o;
        o.method = method_of(c.method);
        o.comments = c.comments;
        if (!c.inclusive.empty()) {
            std::string_view l = c.inclusive;
            size_t at = 0;
            while (at < l.size()) {
                size_t sp = l.find(' ', at);
                o.inclusive_prefixes.push_back(string(l.substr(at, sp == std::string_view::npos ? std::string_view::npos : sp - at)));
                at = sp == std::string_view::npos ? l.size() : sp + 1;
            }
        }
        if (c.part == 1) {
            auto s = doc.select("//*[@id='s']");
            ASSERT_TRUE(s && s->size() == 1u);
            o.subtree = (*s)[0];
        } else if (c.part == 2) {
            // the document without its Signature, when it has one
            auto s = doc.select("//*[local-name()='Signature']");
            ASSERT_TRUE(s && s->size() <= 1u);
            if (!s->empty()) {
                o.exclude = (*s)[0];
            }
        }
        const string mine = doc.canonical(o);
        EXPECT_EQ(mine, string(c.canonical)) << "document " << c.document << ", method " << c.method << (c.comments ? " with comments" : "")
                                             << ", part " << c.part << " [" << c.inclusive << "]";
        // a canonical form is its own canonical form
        if (c.part == 0) {
            auto again = xml::canonicalize(mine, o);
            ASSERT_TRUE(again);
            EXPECT_EQ(*again, mine);
        }
        ++n;
    }
    EXPECT_GT(n, 60u);
}

TEST(C14n_Tests, TheAlgorithms) {
    struct Case {
        const char* uri;
        xml::canonical_method method;
        bool comments;
    };
    for (const Case& c : {Case{"http://www.w3.org/TR/2001/REC-xml-c14n-20010315", xml::canonical_method::c14n_1_0, false},
                          Case{"http://www.w3.org/TR/2001/REC-xml-c14n-20010315#WithComments", xml::canonical_method::c14n_1_0, true},
                          Case{"http://www.w3.org/2006/12/xml-c14n11", xml::canonical_method::c14n_1_1, false},
                          Case{"http://www.w3.org/2006/12/xml-c14n11#WithComments", xml::canonical_method::c14n_1_1, true},
                          Case{"http://www.w3.org/2001/10/xml-exc-c14n#", xml::canonical_method::exclusive, false},
                          Case{"http://www.w3.org/2001/10/xml-exc-c14n#WithComments", xml::canonical_method::exclusive, true}}) {
        auto o = xml::canonical_algorithm(c.uri);
        ASSERT_TRUE(o) << c.uri;
        EXPECT_EQ(o->method, c.method);
        EXPECT_EQ(o->comments, c.comments);
        EXPECT_FALSE(o->subtree.exists());
    }
    EXPECT_FALSE(xml::canonical_algorithm("http://www.w3.org/2001/10/xml-exc-c14n"));
    EXPECT_FALSE(xml::canonical_algorithm(""));
}

TEST(C14n_Tests, TheBoundaries) {
    // the empty node, a node of another tree, canonicalize with a node
    EXPECT_EQ(xml().canonical(), "");
    xml a = read("<a><b/></a>");
    xml b = read("<a><b/></a>");
    xml::canonical_options o;
    o.subtree = b.children()[0];
    EXPECT_THROW(a.canonical(o), sgcl::invalid_argument);
    o.subtree = xml();
    o.exclude = b.children()[0];
    EXPECT_THROW(a.canonical(o), sgcl::invalid_argument);
    EXPECT_THROW(xml::canonicalize("<a/>", o), sgcl::invalid_argument);
    // a text that does not read
    EXPECT_EQ(xml::canonicalize("<a>").error().code(), errc::unexpected_end);
    // the escapes
    EXPECT_EQ(*xml::canonicalize("<a b='&lt;&amp;&quot;&#9;&#10;&#13;'>&lt;&amp;&gt;&#13;\"'</a>"),
              "<a b=\"&lt;&amp;&quot;&#x9;&#xA;&#xD;\">&lt;&amp;&gt;&#xD;\"'</a>");
    // white space kept, an empty element as a pair, attributes sorted by namespace then name
    EXPECT_EQ(*xml::canonicalize("<a  z='1'  y='2' xmlns:q='urn:q' q:b='3'  >\n <e />\n</a >"),
              "<a xmlns:q=\"urn:q\" y=\"2\" z=\"1\" q:b=\"3\">\n <e></e>\n</a>");
    // a superfluous declaration left out, an undeclared default kept
    EXPECT_EQ(*xml::canonicalize("<a xmlns='urn:x'><b xmlns='urn:x'><c xmlns=''/></b></a>"),
              "<a xmlns=\"urn:x\"><b><c xmlns=\"\"></c></b></a>");
    // the subtree left out holding the subtree, or being it: nothing; the
    // whole element left out: nothing
    xml nest = read("<r><s><t/></s></r>");
    xml::canonical_options inside;
    inside.subtree = nest.children()[0].children()[0];
    inside.exclude = nest.children()[0];
    EXPECT_EQ(nest.canonical(inside), "");
    inside.exclude = inside.subtree;
    EXPECT_EQ(nest.canonical(inside), "");
    xml::canonical_options all;
    all.exclude = nest;
    EXPECT_EQ(nest.canonical(all), "");
    // a subtree of a moved handle and of a copy names the same node
    xml doc = read("<r xmlns:p='urn:p'><p:x/></r>");
    xml x = doc.children()[0];
    xml copy = x;
    xml::canonical_options s;
    s.subtree = copy;
    EXPECT_EQ(doc.canonical(s), "<p:x xmlns:p=\"urn:p\"></p:x>");
}

// detail::xml_canonical_under: a subtree canonicalized from its ancestors
// given (the context the walk from the root gathers: namespaces, xml:
// attributes), not by a walk of the whole document (XAdES canonicalizes
// many subtrees of one document, the review of c1-g13's C1). The subtree of
// the oracle's element id='s' as libxml2 writes it, byte for byte; and the
// subtree of every element of every document the same as canonical() with
// o.subtree gives it, with the Signature left out where there is one
TEST(C14n_Tests, UnderItsAncestors) {
    size_t compared = 0;
    for (const auto& c : c14n_oracle::cases) {
        if (c.part != 1 || !c.inclusive.empty()) {
            continue;
        }
        xml doc = read(c14n_oracle::documents[c.document]);
        xml::canonical_options o;
        o.method = method_of(c.method);
        o.comments = c.comments;
        // the elements with their ancestors, an explicit stack
        struct Item {
            xml node;
            sgcl::vector<xml> ancestors;
        };
        sgcl::vector<Item> stack{Item{doc, {}}};
        auto sig = doc.select("//*[local-name()='Signature']");
        while (!stack.empty()) {
            Item it = stack.back();
            stack.pop_back();
            auto with_subtree = o;
            with_subtree.subtree = it.ancestors.empty() ? xml() : it.node;
            const string mine = sgcl::encoding::detail::xml_canonical_under(it.ancestors.data(), it.ancestors.size(), it.node, o);
            EXPECT_EQ(mine, doc.canonical(with_subtree)) << "document " << c.document << ", method " << c.method;
            if (it.node.attribute("id") == optional<string>(string("s"))) {
                EXPECT_EQ(mine, string(c.canonical)) << "document " << c.document << ", method " << c.method;
            }
            if (sig && !sig->empty()) {
                auto without = o;
                without.exclude = (*sig)[0];
                auto without_subtree = with_subtree;
                without_subtree.exclude = (*sig)[0];
                EXPECT_EQ(sgcl::encoding::detail::xml_canonical_under(it.ancestors.data(), it.ancestors.size(), it.node, without), doc.canonical(without_subtree))
                    << "document " << c.document << ", method " << c.method << ", the Signature left out";
            }
            ++compared;
            sgcl::vector<xml> below = it.ancestors;
            below.push_back(it.node);
            for (const auto& k : it.node.children()) {
                if (k.is_element()) {
                    stack.push_back(Item{k, below});
                }
            }
        }
    }
    EXPECT_GT(compared, 100u);
}
