//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::css_selector over the tree of txt::html: the examples of Selectors
// Level 3 and Level 4 and cases in the manner of the web platform's tests
// (no CSS engine is on this machine to hold it to: Python's standard library
// and Go's have none), every selection compared by the ids of the elements.
#include <sgcl/txt.h>
#include <tests/common/memory_meter.h>
#include <tests/types.h>

#include <string>
#include <vector>

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    // The ids (or names) of the elements a selector selects, in document order
    std::string ids(const txt::html_document& doc, const char* selector) {
        auto s = txt::css_selector::parse(selector);
        if (!s) {
            return "error: " + text(s.error().message());
        }
        std::string out;
        for (auto e : s->select(doc)) {
            if (!out.empty()) {
                out += " ";
            }
            auto id = e.attribute("id");
            out += id ? text(*id) : text(e.name());
        }
        return out;
    }

    const char* Page = R"(<!DOCTYPE html>
<html id=html lang=en><head id=head><title id=title>t</title></head>
<body id=body>
<div id=d1 class="item first" title="hello world" data-x="a-b">
  <p id=p1 class=lead>One <a id=a1 href="/one" hreflang=en-US>one</a></p>
  <p id=p2>Two <span id=s1></span><a id=a2>two</a></p>
  <p id=p3 class="lead last"><em id=e1>three</em></p>
</div>
<div id=d2 class=item lang=pl-PL>
  <ul id=u1><li id=l1>1</li><li id=l2 class=odd>2</li><li id=l3>3</li><li id=l4>4</li><li id=l5>5</li></ul>
  <input id=i1 type=checkbox checked><input id=i2 type=TEXT disabled required><input id=i3 type=radio>
  <select id=sel><option id=o1 selected>a</option><option id=o2>b</option></select>
  <textarea id=t1 readonly></textarea>
  <span id=empty></span><span id=space> </span><span id=comment><!-- c --></span>
</div>
<section id=sec><h1 id=h1>H</h1><img id=img1 src=x.png><p id=p4>after</p><p id=p5>later</p></section>
<svg id=svg><foreignObject id=fo></foreignObject><rect id=rect></rect></svg>
<template id=tpl><p id=inside>no</p></template>
</body></html>)";
}

TEST(Css_Tests, SimpleSelectors) {
    auto doc = txt::html_document::parse(Page);
    EXPECT_EQ(ids(doc, "#p2"), "p2");
    EXPECT_EQ(ids(doc, "p.lead"), "p1 p3");
    EXPECT_EQ(ids(doc, ".lead.last"), "p3");
    EXPECT_EQ(ids(doc, "div"), "d1 d2");
    EXPECT_EQ(ids(doc, "DIV"), "d1 d2");   // HTML's names without case
    EXPECT_EQ(ids(doc, "*.item"), "d1 d2");
    EXPECT_EQ(ids(doc, "foreignObject"), "fo");   // SVG's with it
    EXPECT_EQ(ids(doc, "foreignobject"), "");
    EXPECT_EQ(ids(doc, "#nothing"), "");
    EXPECT_EQ(ids(doc, ".Item"), "");          // classes with case
}

TEST(Css_Tests, Attributes) {
    auto doc = txt::html_document::parse(Page);
    EXPECT_EQ(ids(doc, "[href]"), "a1");
    EXPECT_EQ(ids(doc, "a[href='/one']"), "a1");
    EXPECT_EQ(ids(doc, "[title~=world]"), "d1");
    EXPECT_EQ(ids(doc, "[title~=wor]"), "");
    EXPECT_EQ(ids(doc, "[title~='']"), "");
    EXPECT_EQ(ids(doc, "[hreflang|=en]"), "a1");
    EXPECT_EQ(ids(doc, "[lang|=pl]"), "d2");
    EXPECT_EQ(ids(doc, "[title^=hell]"), "d1");
    EXPECT_EQ(ids(doc, "[title$=rld]"), "d1");
    EXPECT_EQ(ids(doc, "[title*='o w']"), "d1");
    EXPECT_EQ(ids(doc, "[title^='']"), "");
    EXPECT_EQ(ids(doc, "[data-x=\"a-b\"]"), "d1");
    // the type of an input compared without case (HTML's list), the title with it
    EXPECT_EQ(ids(doc, "input[type=text]"), "i2");
    EXPECT_EQ(ids(doc, "[title='Hello world']"), "");
    EXPECT_EQ(ids(doc, "[title='Hello world' i]"), "d1");
    EXPECT_EQ(ids(doc, "input[type=text s]"), "");
    EXPECT_EQ(ids(doc, "[TITLE]"), "d1");   // names of attributes without case
}

TEST(Css_Tests, Combinators) {
    auto doc = txt::html_document::parse(Page);
    EXPECT_EQ(ids(doc, "div p"), "p1 p2 p3");
    EXPECT_EQ(ids(doc, "div > p > a"), "a1 a2");
    EXPECT_EQ(ids(doc, "div>p>a"), "a1 a2");
    EXPECT_EQ(ids(doc, "body > p"), "");
    EXPECT_EQ(ids(doc, "h1 + img"), "img1");
    EXPECT_EQ(ids(doc, "h1 ~ p"), "p4 p5");
    EXPECT_EQ(ids(doc, "img + p"), "p4");
    EXPECT_EQ(ids(doc, "#p1 ~ p"), "p2 p3");
    EXPECT_EQ(ids(doc, "div p span + a"), "a2");
    EXPECT_EQ(ids(doc, "#d1 , #sec h1"), "d1 h1");   // a list, in document order
    EXPECT_EQ(ids(doc, "p, p.lead"), "p1 p2 p3 p4 p5");   // each element once
    EXPECT_EQ(ids(doc, "html body div#d2 ul li.odd"), "l2");
    EXPECT_EQ(ids(doc, "template p"), "");   // a template's contents are not searched
}

TEST(Css_Tests, StructuralPseudoClasses) {
    auto doc = txt::html_document::parse(Page);
    EXPECT_EQ(ids(doc, ":root"), "html");
    EXPECT_EQ(ids(doc, "li:first-child"), "l1");
    EXPECT_EQ(ids(doc, "li:last-child"), "l5");
    EXPECT_EQ(ids(doc, "li:nth-child(2n+1)"), "l1 l3 l5");
    EXPECT_EQ(ids(doc, "li:nth-child(odd)"), "l1 l3 l5");
    EXPECT_EQ(ids(doc, "li:nth-child(even)"), "l2 l4");
    EXPECT_EQ(ids(doc, "li:nth-child(3)"), "l3");
    EXPECT_EQ(ids(doc, "li:nth-child(-n+2)"), "l1 l2");
    EXPECT_EQ(ids(doc, "li:nth-child(n+4)"), "l4 l5");
    EXPECT_EQ(ids(doc, "li:nth-child( 2n + 0 )"), "l2 l4");
    EXPECT_EQ(ids(doc, "li:nth-last-child(1)"), "l5");
    EXPECT_EQ(ids(doc, "li:nth-last-child(2n)"), "l2 l4");
    EXPECT_EQ(ids(doc, "#d1 p:nth-of-type(2)"), "p2");
    EXPECT_EQ(ids(doc, "#sec p:first-of-type"), "p4");
    EXPECT_EQ(ids(doc, "#sec p:last-of-type"), "p5");
    EXPECT_EQ(ids(doc, "#sec p:nth-last-of-type(2)"), "p4");
    EXPECT_EQ(ids(doc, "#sec h1:only-of-type"), "h1");
    EXPECT_EQ(ids(doc, "#p3 em:only-child"), "e1");
    EXPECT_EQ(ids(doc, "span:empty"), "s1 empty comment");   // a comment is not content, a space is
    EXPECT_EQ(ids(doc, "li:nth-child(2 of .odd)"), "");
    EXPECT_EQ(ids(doc, "li:nth-child(1 of .odd)"), "l2");
}

TEST(Css_Tests, LogicalPseudoClasses) {
    auto doc = txt::html_document::parse(Page);
    EXPECT_EQ(ids(doc, "p:not(.lead)"), "p2 p4 p5");
    EXPECT_EQ(ids(doc, "p:not(.lead, #p4)"), "p2 p5");
    EXPECT_EQ(ids(doc, ":is(h1, em)"), "e1 h1");
    EXPECT_EQ(ids(doc, ":where(#d1, #sec) > p"), "p1 p2 p3 p4 p5");
    EXPECT_EQ(ids(doc, ":is(h1, :bogus(), em)"), "e1 h1");   // forgiving: what it cannot read dropped
    EXPECT_EQ(ids(doc, ":not(h1, :bogus())"), "error: sgcl::txt::css_selector: a pseudo-class this does not know (at byte 9 of the selector)");
    EXPECT_EQ(ids(doc, ":is(h1, ##, em)"), "e1 h1");   // forgiving: what it cannot read dropped
    EXPECT_EQ(ids(doc, "div:has(> ul)"), "d2");
    EXPECT_EQ(ids(doc, "p:has(a[href])"), "p1");
    EXPECT_EQ(ids(doc, "h1:has(+ img)"), "h1");
    EXPECT_EQ(ids(doc, "h1:has(~ p)"), "h1");
    EXPECT_EQ(ids(doc, "div:has(em, input)"), "d1 d2");
    EXPECT_EQ(ids(doc, "div:not(:has(a))"), "d2");
    EXPECT_EQ(ids(doc, "body > :has(> p:nth-child(3))"), "d1 sec");
}

TEST(Css_Tests, StatePseudoClasses) {
    auto doc = txt::html_document::parse(Page);
    EXPECT_EQ(ids(doc, ":checked"), "i1 o1");
    EXPECT_EQ(ids(doc, ":disabled"), "i2");
    EXPECT_EQ(ids(doc, "input:enabled"), "i1 i3");
    EXPECT_EQ(ids(doc, ":required"), "i2");
    EXPECT_EQ(ids(doc, "input:optional"), "i1 i3");
    EXPECT_EQ(ids(doc, ":read-only#t1"), "t1");
    EXPECT_EQ(ids(doc, "input:read-write"), "i1 i3");
    EXPECT_EQ(ids(doc, ":any-link"), "a1");
    EXPECT_EQ(ids(doc, ":link"), "a1");
    EXPECT_EQ(ids(doc, "li:lang(pl)"), "l1 l2 l3 l4 l5");
    EXPECT_EQ(ids(doc, "a:lang(en)"), "a1 a2");
    EXPECT_EQ(ids(doc, "p:lang(e)"), "");
    EXPECT_EQ(ids(doc, ":hover, :focus, :visited, :target"), "");
}

TEST(Css_Tests, Scope) {
    auto doc = txt::html_document::parse(Page);
    auto d1 = doc.select_first("#d1");
    ASSERT_TRUE(d1);
    txt::css_selector children(":scope > p");
    std::string got;
    for (auto e : children.select(d1)) {
        got += text(*e.attribute("id")) + " ";
    }
    EXPECT_EQ(got, "p1 p2 p3 ");
    // a selector matched by the whole document: div p below #d1 finds its p's
    EXPECT_EQ(txt::css_selector("div p").select(d1).size(), 3u);
    EXPECT_EQ(txt::css_selector("body div p a").select(d1).size(), 2u);
    // :scope of the document: its root element
    EXPECT_EQ(ids(doc, ":scope"), "html");
    EXPECT_TRUE(txt::css_selector(":scope").matches(doc.root().select_first("html")));
}

TEST(Css_Tests, Members) {
    auto doc = txt::html_document::parse(Page);
    auto p1 = doc.select_first("#p1");
    EXPECT_TRUE(p1.matches("div > p.lead"));
    EXPECT_FALSE(p1.matches("section p"));
    EXPECT_FALSE(doc.root().matches("*"));   // the document node is no element
    EXPECT_FALSE(txt::css_selector("*").matches(txt::html_node()));
    EXPECT_FALSE(doc.select_first("table"));
    EXPECT_EQ(doc.select("li").size(), 5u);
    EXPECT_EQ(doc.root().select("li").size(), 5u);
    EXPECT_TRUE(txt::css_selector("li").select(txt::html_node()).empty());
    EXPECT_FALSE(txt::css_selector("li").select_first(txt::html_node()));
    EXPECT_THROW(doc.select("p::before"), bad_expected_access<txt::selector_error>);
    EXPECT_THROW(txt::css_selector("a["), bad_expected_access<txt::selector_error>);
    txt::css_selector s("li.odd");
    txt::css_selector copy = s;
    EXPECT_EQ(text(copy.text()), "li.odd");
    EXPECT_EQ(copy.select(doc).size(), 1u);
    // a fragment's root element is the html element holding it
    auto frag = txt::html_document::parse_fragment("<p class=a>x</p><p>y</p>");
    EXPECT_EQ(frag.select("p.a").size(), 1u);
    EXPECT_EQ(frag.select(":root > p").size(), 2u);
}

TEST(Css_Tests, Syntax) {
    auto doc = txt::html_document::parse(Page);
    EXPECT_EQ(ids(doc, "#\\70 1"), "p1");                 // an escape of a code point
    EXPECT_EQ(ids(doc, "[title=\"hello\\ world\"]"), "d1");
    EXPECT_EQ(ids(doc, "/* a comment */ #p1 /* and */"), "p1");
    EXPECT_EQ(ids(doc, "  #p1  "), "p1");
    struct Bad {
        const char* selector;
        const char* why;
        size_t at;
    };
    const Bad bad[] = {
        {"", "a selector expected at the end", 0},
        {",", "a selector expected", 0},
        {"p,", "a selector expected at the end", 2},
        {"p >", "a selector expected at the end", 3},
        {"p > > a", "a selector expected", 4},
        {"p::before", "a pseudo-element selects no element", 1},
        {"p:before", "a pseudo-element selects no element", 1},
        {"svg|rect", "namespaces in selectors are not supported", 3},
        {"[svg|x]", "namespaces in selectors are not supported", 4},
        {"a[href", "']' or an operator (=, ~=, |=, ^=, $=, *=) expected", 6},
        {"a[href=]", "a value expected: an identifier or a quoted string", 7},
        {"a[href='x]", "a quoted value with no closing quote", 10},
        {"a[href=x y]", "']' expected", 9},
        {"p:nope", "a pseudo-class this does not know", 1},
        {"p:nth-child(x)", "odd, even or An+B expected", 12},
        {"p:nth-child(2n+)", "a number expected after the sign of An+B", 15},
        {"p:not(", "a selector expected at the end", 6},
        {"p:not(a", "')' expected", 7},
        {"p)", "a ')' with no '(' before it", 1},
        {"#", "a name expected after '#'", 1},
        {".", "a class name expected after '.'", 1},
        {"p:lang()", "a language expected in :lang()", 7},
    };
    for (const auto& b : bad) {
        auto s = txt::css_selector::parse(b.selector);
        ASSERT_FALSE(s) << b.selector;
        EXPECT_EQ(text(s.error().message()),
                  std::string("sgcl::txt::css_selector: ") + b.why + " (at byte " + std::to_string(b.at) + " of the selector)")
            << b.selector;
        EXPECT_EQ(s.error().offset(), b.at) << b.selector;
    }
    // nesting has a limit and does not exhaust the stack
    std::string deep;
    for (int i = 0; i < 40; ++i) {
        deep += ":not(";
    }
    deep += "p";
    for (int i = 0; i < 40; ++i) {
        deep += ")";
    }
    EXPECT_FALSE(txt::css_selector::parse(string(deep)));
    std::string ok;
    for (int i = 0; i < 20; ++i) {
        ok += ":is(";
    }
    ok += "p";
    for (int i = 0; i < 20; ++i) {
        ok += ")";
    }
    EXPECT_EQ(txt::css_selector(string(ok)).select(doc).size(), 5u);
}

// Many elements, deep and wide: the selection walks without recursion
TEST(Css_Tests, LargeDocument) {
    std::string html = "<div id=root>";
    for (int i = 0; i < 2000; ++i) {
        html += "<div class=n>";
    }
    html += "<span id=deep></span>";
    for (int i = 0; i < 2000; ++i) {
        html += "</div>";
    }
    for (int i = 0; i < 3000; ++i) {
        html += "<p class=w>" + std::to_string(i) + "</p>";
    }
    html += "</div>";
    auto doc = txt::html_document::parse(string(html));
    EXPECT_EQ(doc.select("p.w").size(), 3000u);
    EXPECT_EQ(doc.select("#root span#deep").size(), 1u);
    EXPECT_EQ(doc.select("p.w:nth-child(1)").size(), 0u);   // the first child is the deep div
    EXPECT_EQ(doc.select("p.w:nth-child(1000)").size(), 1u);
    EXPECT_EQ(doc.select("p.w:nth-of-type(1000)").size(), 1u);
}

TEST(Css_Tests, Threads) {
    auto doc = txt::html_document::parse(Page);
    txt::css_selector s("li:nth-child(odd)");
    std::atomic<int> wrong{0};
    sgcl::thread a([&] {
        for (int i = 0; i < 2000; ++i) {
            if (s.select(doc).size() != 3) {
                ++wrong;
            }
        }
    });
    sgcl::thread b([&] {
        for (int i = 0; i < 2000; ++i) {
            if (!s.select_first(doc)) {
                ++wrong;
            }
        }
    });
    a.join();
    b.join();
    EXPECT_EQ(wrong.load(), 0);
}

//------------------------------------------------------------------------------
// perf-txt 2026-10-18: the parsed tree is laid out in one block of managed
// memory (css_lay_out), its vectors built in a scratch block of the thread's
// own (4 KB) that a long selector outgrows into the heap
//------------------------------------------------------------------------------
TEST(Css_Tests, ASelectorPastTheParsersScratch) {
    auto doc = txt::html_document::parse(string(
        "<div id=a class=k><p id=b class=m>x</p></div>"
        "<span id=c class=\"k a-class-name-longer-than-a-short-string\"></span>"));
    // 300 selectors of a list, each with a list of its own: a tree past the
    // scratch from its first few selectors on
    std::string many;
    for (int i = 0; i < 300; ++i) {
        many += (i ? ", " : "") + std::string(":is(.q") + std::to_string(i) + ", nothing) span";
    }
    many += ", div > p.m";
    EXPECT_EQ(ids(doc, many.c_str()), "b");
    // nested 32 deep (the most the parser takes), a name past the short
    // string's room, an escaped one (\\61 is a)
    std::string deep;
    for (int i = 0; i < 31; ++i) {
        deep += ":is(";
    }
    deep += ".a-class-name-longer-than-a-short-string";
    for (int i = 0; i < 31; ++i) {
        deep += ")";
    }
    EXPECT_EQ(ids(doc, deep.c_str()), "c");
    EXPECT_EQ(ids(doc, "#\\61 , [class~=m]:not(:has(*))"), "a b");
    // the same selector parsed twice, the second from the scratch the first
    // gave back, and its text kept
    auto first = txt::css_selector::parse(string(many.data(), many.size()));
    auto second = txt::css_selector::parse(string(many.data(), many.size()));
    ASSERT_TRUE(first && second);
    EXPECT_EQ(text(second->text()), many);
    EXPECT_EQ(first->select(doc).size(), 1u);
    EXPECT_EQ(second->select(doc).size(), 1u);
}

// The memory of a parse, a unit one more selector of a list (", a.k", 5
// bytes). What is kept is the block: a complex (32 bytes), a compound (16),
// two simple selectors (64 each), a combinator and the two letters, 179
// bytes. While it is laid out the parsed tree is there too, past the 4 KB
// scratch in the heap: a complex (48 in the list's vector, 48 to 96 a unit
// at its doubling), its compound and combinator vectors (24 and 1 bytes:
// blocks of 32 and 16) and the compound's two simple selectors (176): 272
// to 320, with the block 451 to 499. Allocated: the list's grown blocks
// summed (2 x 48), the vectors (32, 16, and 96 + 176 for the simple
// selectors grown from one), the block and the selector's text (5): 600.
// Measured (Debug, 2026-10-18): peak 469.1, allocated 614.3 bytes a unit;
// the bounds are those and a size class's rounding
TEST(Css_Tests, ASelectorsMemoryIsLinearInItsText) {
    auto gen = [](size_t n) {
        std::string s = "a.k";
        for (size_t i = 1; i < n; ++i) {
            s += ", a.k";
        }
        return string(s.data(), s.size());
    };
    auto f = [](const string& s) { return txt::css_selector::parse(s); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 560, .allocated_per_unit = 700});
}
