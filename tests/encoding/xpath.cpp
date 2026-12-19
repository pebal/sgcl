//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// xpath (XPath 1.0). Against libxml2 (tools/xpath_oracle.c writes
// xpath_tests.h): the named expressions — every axis, node test and
// function, the conversions and the comparisons of §3.4, namespaces through
// bound prefixes, the refusals — and four thousand generated from pieces of
// the grammar, over three documents, each answer the type and the value (a
// node-set node by node, its kind, name and string-value in document order;
// the bits of a number). Where the two differ by design, the difference is a
// case by name: libxml2 compiles a function of the wrong type of argument and
// fails when it runs; here it is refused when compiled, which the same
// answer ("!") shows. Then the boundaries: the default expression, the empty
// tree, a copied one, the number to string of §4.2, the place of an error,
// the depth, xml::select.
#include <tests/encoding/common.h>
#include <tests/encoding/xpath_tests.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

using namespace sgcl::encoding;
using namespace enc_test;

namespace {
    xml document(std::string_view text) {
        xml::options o;
        o.keep_comments = true;
        o.keep_whitespace = true;
        return xml::parse(string(text), o).value();
    }

    sgcl::map<string, string> bindings() {
        sgcl::map<string, string> ns;
        ns.insert_or_assign(string("a"), string("urn:a"));
        ns.insert_or_assign(string("b"), string("urn:b"));
        return ns;
    }

    const char* kind_name(xpath::kind k) {
        switch (k) {
            case xpath::kind::root: return "root";
            case xpath::kind::element: return "element";
            case xpath::kind::text: return "text";
            case xpath::kind::comment: return "comment";
            case xpath::kind::instruction: return "instruction";
            case xpath::kind::attribute: return "attribute";
            case xpath::kind::namespace_node: return "namespace";
        }
        return "?";
    }

    // The answer as the oracle writes it
    std::string answer(const xpath& x, const xml& tree) {
        char tmp[64];
        switch (x.type()) {
            case xpath::result_type::node_set: {
                std::string s = "n";
                for (const auto& n : x.nodes(tree)) {
                    s += kind_name(n.kind);
                    s += '\x1f';
                    s += std::string(n.name.as_string_view());
                    s += '\x1f';
                    s += std::string(n.text.as_string_view());
                    s += '\x1e';
                }
                return s;
            }
            case xpath::result_type::boolean:
                return x.boolean_of(tree) ? "b1" : "b0";
            case xpath::result_type::number: {
                double d = x.number_of(tree);
                if (std::isnan(d)) {
                    d = __builtin_nan("");
                }
                uint64_t bits;
                std::memcpy(&bits, &d, 8);
                std::snprintf(tmp, sizeof tmp, "d%016llx", (unsigned long long)bits);
                return tmp;
            }
            case xpath::result_type::string:
                return "s" + std::string(x.string_of(tree).as_string_view());
        }
        return "?";
    }

    // The namespace nodes of an element have no order of their own: each
    // run of them sorted
    std::string namespaces_sorted(std::string_view a) {
        std::vector<std::string> entries;
        size_t i = 1;
        while (i < a.size()) {
            size_t e = a.find('\x1e', i);
            entries.push_back(std::string(a.substr(i, e - i)));
            i = e + 1;
        }
        for (size_t k = 0; k < entries.size();) {
            if (entries[k].starts_with("namespace")) {
                size_t j = k;
                while (j < entries.size() && entries[j].starts_with("namespace")) {
                    ++j;
                }
                std::sort(entries.begin() + long(k), entries.begin() + long(j));
                k = j;
            } else {
                ++k;
            }
        }
        std::string s(a.substr(0, 1));
        for (auto& e : entries) {
            s += e + '\x1e';
        }
        return s;
    }
}

TEST(XPath_Tests, AsLibxml2EvaluatesIt) {
    xml docs[3] = {document(xpath_oracle::documents[0]), document(xpath_oracle::documents[1]), document(xpath_oracle::documents[2])};
    const auto ns = bindings();
    size_t same = 0, refused = 0;
    // where libxml2 differs from XPath 1.0: the answer of the Recommendation
    struct Differs {
        std::string_view expression;
        std::string_view answer;
    };
    static constexpr Differs differences[] = {
        {"number('1e3')", "d7ff8000000000000"},     // NaN: §4.4's Number has no exponent
        {"string(1 div 3)", "s0.3333333333333333"},  // §4.2: the digits that tell the double apart
        {"string(1e21)", "!"},                       // §3.7: 1e21 is the number 1 and the name e21
        {"string(0.000001)", "s0.000001"},           // §4.2: a number in decimal form, never an exponent
        // §5: an attribute comes after its element and before the element's
        // children in document order, which are no descendants of it: the
        // following axis of an attribute starts at them (libxml2 starts after
        // the element)
        {"//@*/following::*", "nelement\x1f" "y\x1f" "1\x1e" "element\x1f" "y\x1f" "2\x1e" "element\x1f" "a:y\x1f" "3\x1e" "element\x1f" "x\x1f" "45\x1e"
                              "element\x1f" "y\x1f" "4\x1e" "element\x1f" "z\x1f" "5\x1e" "element\x1f" "y\x1f" "5\x1e" "element\x1f" "x\x1f" "\x1e"},
        {"//parent::*[1]/@id/following::*[1][1]",
         "nelement\x1f" "title\x1f" "Moby Dick\x1e" "element\x1f" "title\x1f" "Pan Tadeusz\x1e" "element\x1f" "title\x1f" "Ulysses\x1e"},
    };
    size_t differ = 0;
    for (const auto& c : xpath_oracle::cases) {
        bool named = false;
        for (const auto& d : differences) {
            if (d.expression == c.expression) {
                auto x = xpath::parse(string(c.expression), ns);
                EXPECT_EQ(x ? answer(*x, docs[c.document]) : std::string("!"), d.answer) << c.expression;
                named = true;
                ++differ;
            }
        }
        if (named) {
            continue;
        }
        auto x = xpath::parse(string(c.expression), ns);
        if (c.answer == "!") {
            EXPECT_FALSE(x) << c.expression << " (document " << c.document << "): libxml2 refuses it, here " << (x ? answer(*x, docs[c.document]) : "");
            refused += !x;
            continue;
        }
        ASSERT_TRUE(x) << c.expression << ": " << x.error().message();
        std::string mine = answer(*x, docs[c.document]);
        std::string want(c.answer);
        if (want.starts_with("n") && want.find("namespace\x1f") != std::string::npos) {
            mine = namespaces_sorted(mine);
            want = namespaces_sorted(want);
        }
        EXPECT_EQ(mine, want) << c.expression << " (document " << c.document << ")";
        same += mine == want;
    }
    EXPECT_GT(same, 4000u);
    EXPECT_GT(refused, 200u);
    EXPECT_EQ(differ, 14u);
}

// §4.2: a number as a string
TEST(XPath_Tests, NumbersAsStrings) {
    xml t = document("<r/>");
    struct Case {
        const char* expr;
        const char* text;
    };
    for (const Case& c : {Case{"1", "1"}, Case{"-1", "-1"}, Case{"0.5", "0.5"}, Case{"1 div 3", "0.3333333333333333"}, Case{"1e3", ""},
                          Case{"100000000000000000000000", "100000000000000000000000"}, Case{"0.000001", "0.000001"},
                          Case{"0.0000001", "0.0000001"}, Case{"-0", "0"}, Case{"0 div 0", "NaN"}, Case{"1 div 0", "Infinity"},
                          Case{"-1 div 0", "-Infinity"}, Case{"2.50", "2.5"}, Case{"123456789012345678", "123456789012345680"}}) {
        auto x = xpath::parse(string(std::string("string(") + c.expr + ")"));
        if (!*c.text) {
            EXPECT_FALSE(x) << c.expr;   // 1e3 is no number of XPath 1.0
            continue;
        }
        ASSERT_TRUE(x) << c.expr;
        EXPECT_EQ(x->string_of(t), c.text) << c.expr;
    }
}

TEST(XPath_Tests, RefusesWithThePlace) {
    struct Case {
        const char* expr;
        errc code;
        uint64_t at;
    };
    for (const Case& c : {Case{"", errc::unexpected_end, 0}, Case{"/a/", errc::unexpected_end, 3}, Case{"a[", errc::unexpected_end, 2},
                          Case{"a[1", errc::unexpected_end, 3}, Case{"count('a')", errc::syntax, 6}, Case{"foo()", errc::syntax, 0},
                          Case{"//c:x", errc::syntax, 2}, Case{"$v", errc::syntax, 0}, Case{"1 2", errc::syntax, 2},
                          Case{"'open", errc::unexpected_end, 5}, Case{"a::b", errc::syntax, 0}, Case{"concat('a')", errc::syntax, 0},
                          Case{"1 | 2", errc::syntax, 0}, Case{"'a'[1]", errc::syntax, 0}, Case{"'a'/b", errc::syntax, 0}, Case{"a!b", errc::syntax, 1},
                          Case{"a:", errc::syntax, 1}, Case{"./[1]", errc::syntax, 2}, Case{"..[1]", errc::syntax, 2}}) {
        auto x = xpath::parse(c.expr);
        ASSERT_FALSE(x) << c.expr;
        EXPECT_EQ(x.error().code(), c.code) << c.expr << ": " << x.error().message();
        EXPECT_EQ(x.error().offset(), c.at) << c.expr << ": " << x.error().message();
    }
    EXPECT_EQ(xpath::parse("//c:x").error().message(), "offset 2: the prefix 'c' is bound to no namespace");
    EXPECT_THROW(xpath("a["), sgcl::bad_expected_access<error>);
    // the prefix xml is bound always
    EXPECT_TRUE(xpath::parse("//@xml:lang"));
    // nesting of any depth (DESIGN 549): code over stacks of its own, not
    // the thread's (expressions 10 000 deep on a small stack: depth_repairs.cpp)
    std::string deep(2000, '(');
    deep += "1";
    deep += std::string(2000, ')');
    ASSERT_TRUE(xpath::parse(string(deep)));
    EXPECT_EQ(xpath::parse(string(deep))->number_of(xml()), 1);
    std::string preds = "a";
    for (int i = 0; i < 1000; ++i) {
        preds += "[a";
    }
    preds += std::string(1000, ']');
    EXPECT_TRUE(xpath::parse(string(preds)));
    std::string minus(5001, '-');
    minus += "1";
    ASSERT_TRUE(xpath::parse(string(minus)));
    EXPECT_EQ(xpath::parse(string(minus))->number_of(xml()), -1);   // an odd number of '-'
    // the place of an error inside them is the same
    EXPECT_EQ(xpath::parse(string(std::string(300, '(') + "1 2")).error().offset(), 302u);
}

TEST(XPath_Tests, TheObjects) {
    xml t = document("<a x='1'><b>one</b><b>two</b></a>");
    xpath root;
    EXPECT_EQ(root.to_string(), "/");
    EXPECT_EQ(root.type(), xpath::result_type::node_set);
    ASSERT_EQ(root.select(t).size(), 1u);
    EXPECT_EQ(root.select(t)[0], t);   // the root as the node given
    ASSERT_EQ(root.nodes(t).size(), 1u);
    EXPECT_EQ(root.nodes(t)[0].kind, xpath::kind::root);
    EXPECT_EQ(root.nodes(t)[0].text, "onetwo");
    xpath bs("/a/b");
    xpath copy = bs;
    xpath moved = std::move(bs);
    EXPECT_EQ(copy.select(t).size(), 2u);
    EXPECT_EQ(moved.select(t).size(), 2u);
    EXPECT_EQ(bs.to_string(), "/a/b");
    // an expression of another type selects nothing; its value converts
    xpath n("count(//b)");
    EXPECT_EQ(n.type(), xpath::result_type::number);
    EXPECT_TRUE(n.select(t).empty());
    EXPECT_TRUE(n.nodes(t).empty());
    EXPECT_EQ(n.number_of(t), 2);
    EXPECT_EQ(n.string_of(t), "2");
    EXPECT_TRUE(n.boolean_of(t));
    EXPECT_EQ(xpath("//b").string_of(t), "one");
    EXPECT_TRUE(std::isnan(xpath("//b").number_of(t)));
    // attributes are nodes of nodes(), not of select()
    EXPECT_TRUE(xpath("//@x").select(t).empty());
    auto attrs = xpath("//@x").nodes(t);
    ASSERT_EQ(attrs.size(), 1u);
    EXPECT_EQ(attrs[0].kind, xpath::kind::attribute);
    EXPECT_EQ(attrs[0].name, "x");
    EXPECT_EQ(attrs[0].text, "1");
    EXPECT_EQ(attrs[0].value, t);
    // the empty tree: a root with nothing under it
    xml none;
    EXPECT_TRUE(xpath("//*").select(none).empty());
    EXPECT_EQ(xpath("count(//node())").number_of(none), 0);
    EXPECT_EQ(xpath("string(/)").string_of(none), "");
    // xml::select
    auto s = t.select("/a/b[2]");
    ASSERT_TRUE(s);
    ASSERT_EQ(s->size(), 1u);
    EXPECT_EQ((*s)[0].text(), "two");
    EXPECT_EQ(t.select("/a/[").error().code(), errc::syntax);
    xml nsdoc = document("<i:inv xmlns:i='urn:inv'><i:line>3</i:line></i:inv>");
    sgcl::map<string, string> ns;
    ns.insert_or_assign(string("x"), string("urn:inv"));
    auto lines = nsdoc.select("/x:inv/x:line", ns);
    ASSERT_TRUE(lines);
    EXPECT_EQ(lines->size(), 1u);
    EXPECT_EQ(nsdoc.select("/i:inv").error().code(), errc::syntax);   // the document's prefix is not the expression's
    // a subtree is a document of its own
    xml sub = t.children()[0];
    EXPECT_EQ(xpath("/b").select(sub).size(), 1u);
    EXPECT_TRUE(xpath("/a").select(sub).empty());
}

namespace {
    // The run's count of an expression over a tree, unbounded
    size_t work_of(const std::string& expression, const xml& tree) {
        auto d = sgcl::make_tracked<sgcl::encoding::detail::XPathData>();
        string text(expression);
        sgcl::encoding::detail::XPathParser parser(text.as_string_view(), nullptr, *d);
        error failed;
        EXPECT_TRUE(parser.parse(failed));
        sgcl::encoding::detail::XPathRun run(*d, tree);
        (void)run.evaluate();
        return run.used();
    }
}

// DESIGN 560 point 1: the overloads with options give what the ones without
// give, for every type of value, as long as the run stays within max_nodes;
// at exactly the run's count the value, one less limit_exceeded
TEST(XPath_Tests, BoundedOverloadsGiveTheSameValues) {
    xml t = document("<r a='1'><p>x<q>1</q></p><p><q>2</q><q>3</q></p><!--c--><s>4</s></r>");
    const char* expressions[] = {
        "/", "//q", "//p[q][last()]", "/r/p[2]/q[1]", "//q/ancestor::*", "//q/following::*",
        "//q/preceding::node()", "//p[following-sibling::s]", "//p[.//q = '3']", "//*[@a]",
        "//@a", "//comment()", "count(//q)", "sum(//q)", "string(//p)", "//q = 2", "name(/*)",
        "//q[position() mod 2 = 1]/text()", "//p/q[1]", "//q[1]/following-sibling::q[1]"};
    for (const char* e : expressions) {
        SCOPED_TRACE(e);
        xpath x(e);
        const xpath::options o{};
        auto s = x.select(t, o);
        auto n = x.nodes(t, o);
        auto str = x.string_of(t, o);
        auto num = x.number_of(t, o);
        auto b = x.boolean_of(t, o);
        ASSERT_TRUE(s && n && str && num && b);
        EXPECT_EQ(*s, x.select(t));
        ASSERT_EQ(n->size(), x.nodes(t).size());
        for (size_t i = 0; i < n->size(); ++i) {
            EXPECT_EQ((*n)[i].kind, x.nodes(t)[i].kind);
            EXPECT_EQ((*n)[i].value, x.nodes(t)[i].value);
            EXPECT_EQ((*n)[i].name, x.nodes(t)[i].name);
            EXPECT_EQ((*n)[i].text, x.nodes(t)[i].text);
        }
        EXPECT_EQ(*str, x.string_of(t));
        const double plain = x.number_of(t);
        EXPECT_TRUE(*num == plain || (std::isnan(*num) && std::isnan(plain)));
        EXPECT_EQ(*b, x.boolean_of(t));
        // the bound is the run's count: at it the value, below it none
        const size_t used = work_of(e, t);
        ASSERT_GT(used, 0u);
        EXPECT_TRUE(x.string_of(t, xpath::options{.max_nodes = used}));
        auto past = x.string_of(t, xpath::options{.max_nodes = used - 1});
        ASSERT_FALSE(past);
        EXPECT_EQ(past.error().code(), errc::limit_exceeded);
        if (x.type() == xpath::result_type::node_set) {
            EXPECT_EQ(x.select(t, xpath::options{.max_nodes = used - 1}).error().code(), errc::limit_exceeded);
            EXPECT_EQ(x.nodes(t, xpath::options{.max_nodes = used - 1}).error().code(), errc::limit_exceeded);
        }
        EXPECT_EQ(x.number_of(t, xpath::options{.max_nodes = used - 1}).error().code(), errc::limit_exceeded);
        EXPECT_EQ(x.boolean_of(t, xpath::options{.max_nodes = used - 1}).error().code(), errc::limit_exceeded);
    }
}

// DESIGN 560 point 1: thirty predicates one in another over descendant axes
// of a chain of 300 elements, the innermost never true, visit about C(300, 30)
// nodes unbounded (the review of B3: over 20 minutes for a smaller one). The
// bounded run stops with limit_exceeded, its count past max_nodes by at most
// one axis (the document's nodes)
TEST(XPath_Tests, NestedPredicatesStopAtTheBound) {
    std::string text;
    for (int i = 0; i < 300; ++i) {
        text += "<e>";
    }
    for (int i = 0; i < 300; ++i) {
        text += "</e>";
    }
    xml t = document(text);
    std::string e = "//*";
    for (int i = 0; i < 30; ++i) {
        e += "[.//*";
    }
    e += "[@none]";
    for (int i = 0; i < 30; ++i) {
        e += "]";
    }
    xpath x{string(e)};
    for (size_t max : {size_t(1000), size_t(1) << 20}) {
        auto r = x.select(t, xpath::options{.max_nodes = max});
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), errc::limit_exceeded);
        EXPECT_FALSE(x.boolean_of(t, xpath::options{.max_nodes = max}));
        auto d = sgcl::make_tracked<sgcl::encoding::detail::XPathData>();
        string et(e);
        sgcl::encoding::detail::XPathParser parser(et.as_string_view(), nullptr, *d);
        error failed;
        ASSERT_TRUE(parser.parse(failed));
        sgcl::encoding::detail::XPathRun run(*d, t, max);
        (void)run.evaluate();
        EXPECT_TRUE(run.over());
        EXPECT_GT(run.used(), max);
        EXPECT_LE(run.used(), max + 302);   // the document: 300 elements, the root, one predicate
    }
}

// The review of DESIGN 560: string-values are work the bound counts. Over a
// wide document (2000 elements of 64 bytes each), //*[string(/)] copies the
// whole text for every element (2000 · 128 000 bytes) while its axes visit
// 2000 nodes: each string-value counts the subtree it walks and a node for
// every 64 bytes, so the run stops past max_nodes within one string-value
TEST(XPath_Tests, StringValuesCountAgainstTheBound) {
    std::string text = "<r>";
    for (int i = 0; i < 2000; ++i) {
        text += "<e>" + std::string(64, 'a') + "</e>";
    }
    text += "</r>";
    xml t = document(text);
    xpath x("//*[string(/)]");
    const size_t max = 100000;
    auto r = x.select(t, xpath::options{.max_nodes = max});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::limit_exceeded);
    auto d = sgcl::make_tracked<sgcl::encoding::detail::XPathData>();
    const string et("//*[string(/)]");
    sgcl::encoding::detail::XPathParser parser(et.as_string_view(), nullptr, *d);
    error failed;
    ASSERT_TRUE(parser.parse(failed));
    sgcl::encoding::detail::XPathRun run(*d, t, max);
    (void)run.evaluate();
    EXPECT_TRUE(run.over());
    // past the bound by at most one string-value of the root: its 4002
    // nodes and 128 000 bytes / 64
    EXPECT_LE(run.used(), max + 4002 + 2000);
    // a document's value as before, through both forms
    xpath s("string(/r/e[2])");
    EXPECT_EQ(s.string_of(t, xpath::options{}).value(), s.string_of(t));
}

// contains, substring-before and substring-after find a long pattern in
// linear time (Knuth-Morris-Pratt past 32 bytes): the same answers as a
// plain search, at the borders of the pattern's failure table
TEST(XPath_Tests, LongPatternsAreFound) {
    xml t = document("<r/>");
    const std::string a(3000, 'a');
    const std::string hay = a + "b" + a + "ab";
    auto lit = [](const std::string& v) { return "'" + v + "'"; };
    EXPECT_TRUE(xpath(string("contains(" + lit(hay) + ", " + lit(a + "b") + ")")).boolean_of(t));
    EXPECT_TRUE(xpath(string("contains(" + lit(hay) + ", " + lit(a.substr(0, 40) + "ab") + ")")).boolean_of(t));
    EXPECT_FALSE(xpath(string("contains(" + lit(hay) + ", " + lit(a + "c") + ")")).boolean_of(t));
    EXPECT_EQ(xpath(string("string-length(substring-before(" + lit(hay) + ", " + lit("b" + a.substr(0, 50)) + "))")).number_of(t), 3000);
    EXPECT_EQ(xpath(string("string-length(substring-after(" + lit(hay) + ", " + lit(a.substr(0, 40) + "ab") + "))")).number_of(t), 3002);   // after the first 41 a and b: the second half
    EXPECT_EQ(xpath(string("substring-after(" + lit("xy" + a.substr(0, 33) + "z") + ", " + lit(a.substr(0, 33)) + ")")).string_of(t), "z");
}

// Positional steps run from many nodes (past 16) index their tests once a
// run, steps of one axis and one test sharing the index; a step whose
// predicates keep a node by itself before its position ([@a][2]) has an
// index of its own. Under 20 <x>, each <y/><y a="1"/><y a="2"/>: y[2] is the
// y of a="1", y[@a][2] the y of a="2"; y[3] shares y[2]'s index
TEST(XPath_Tests, PositionalStepsShareOnlyTheSameIndex) {
    std::string text = "<r>";
    for (int i = 0; i < 20; ++i) {
        text += "<x><y/><y a=\"1\"/><y a=\"2\"/></x>";
    }
    text += "</r>";
    const xml tree = xml::parse(string(text)).value();
    auto x = xpath::parse(string("sum(/r/x/y[2]/@a) + 1000 * sum(/r/x/y[@a][2]/@a) + 1000000 * sum(/r/x/y[3]/@a)"));
    ASSERT_TRUE(x);
    EXPECT_EQ(x->number_of(tree), 20.0 + 1000 * 40.0 + 1000000 * 40.0);
    auto twice = xpath::parse(string("count(/r/x/y[1]/../y[2]/../y[3])"));
    ASSERT_TRUE(twice);
    EXPECT_EQ(twice->number_of(tree), 20.0);
}

// The string-values of elements are views of the document's text laid out
// once: nested elements, a comparison of node-sets and the functions over
// them read the same bytes as a copy would give
TEST(XPath_Tests, StringValuesOfNestedElements) {
    const xml tree = xml::parse(string("<a>x<b>y<c>z</c></b><d>w</d></a>")).value();
    auto eval = [&](const char* e) { return std::string(xpath::parse(string(e))->string_of(tree).as_string_view()); };
    EXPECT_EQ(eval("string(/a)"), "xyzw");
    EXPECT_EQ(eval("string(/a/b)"), "yz");
    EXPECT_EQ(eval("string(/a/b/c)"), "z");
    EXPECT_EQ(eval("string(/a/d)"), "w");
    EXPECT_EQ(eval("substring(/a, 2, 2)"), "yz");
    EXPECT_EQ(eval("translate(/a, 'yw', 'Y')"), "xYz");
    EXPECT_TRUE(xpath::parse(string("//b = //*[. = 'yz']"))->boolean_of(tree));
    EXPECT_FALSE(xpath::parse(string("//c = //d"))->boolean_of(tree));
}

TEST(XPath_Tests, StringValuesByTheTextNodesBelow) {
    // none (empty, no layout), one (a view of that text), two or more
    // (the document's text laid out), comments and instructions skipped
    const xml tree = document("<r><e/><c><!--n--></c><o><i>one</i></o><p>a<!--n-->b</p><q><?pi d?>x<s/>y<t>z</t></q></r>");
    auto eval = [&](const char* e) { return std::string(xpath::parse(string(e))->string_of(tree).as_string_view()); };
    EXPECT_EQ(eval("string(/r/e)"), "");
    EXPECT_EQ(eval("string(/r/c)"), "");
    EXPECT_EQ(eval("string(/r/o)"), "one");
    EXPECT_EQ(eval("string(/r/o/i)"), "one");
    EXPECT_EQ(eval("string(/r/p)"), "ab");
    EXPECT_EQ(eval("string(/r/q)"), "xyz");
    EXPECT_EQ(eval("string(/r)"), "oneabxyz");
    EXPECT_EQ(eval("string(/)"), "oneabxyz");
    EXPECT_EQ(eval("concat(/r/o, /r/p, /r/q/t, /r/e)"), "oneabz");
    EXPECT_TRUE(xpath::parse(string("/r/o = /r/o/i"))->boolean_of(tree));
    EXPECT_TRUE(xpath::parse(string("//*[. = 'ab']"))->boolean_of(tree));
    EXPECT_EQ(xpath::parse(string("count(//*[. = ''])"))->number_of(tree), 3);   // e, c, s
}
