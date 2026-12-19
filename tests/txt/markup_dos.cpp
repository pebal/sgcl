//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The pathological inputs of the audit's txt-markup report (DESIGN 540,
// package P18; findings 4–11, 13, 19, 22): Markdown's tables, references,
// brackets, lazy lines and items of definitions; the HTML tree builder's
// stack walks, its list of active formatting elements, the tokenizer's
// duplicate attributes; the CSS selectors' combinators, positions,
// recursion, :has and substring matches. Each is a time linear in the
// input (EXPECT_LINEAR: quadratic before) or a bound on what the input
// makes, with the boundaries of the limits the fixes brought.
#include <sgcl/txt.h>
#include <tests/common/linearity.h>
#include <tests/types.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace {
    string s(std::string_view t) {
        return string(t);
    }

    std::string text(const string& t) {
        return std::string(t.as_string_view());
    }

    std::string times(std::string_view piece, size_t n) {
        std::string out;
        out.reserve(piece.size() * n);
        for (size_t i = 0; i < n; ++i) {
            out.append(piece);
        }
        return out;
    }

    size_t occurrences(std::string_view in, std::string_view what) {
        size_t n = 0;
        for (size_t at = in.find(what); at != std::string_view::npos; at = in.find(what, at + what.size())) {
            ++n;
        }
        return n;
    }

    std::string md(const std::string& t) {
        return text(txt::markdown_to_html(s(t)));
    }

    // A GFM table of `columns` columns over `rows` rows of one cell
    std::string thin_table(size_t columns, size_t rows) {
        std::string t = times("|a", columns) + "|\n" + times("|-", columns) + "|\n";
        return t + times("x\n", rows);
    }

    const linearity::Options Parse{.n = 1000, .max_n = size_t(1) << 20};
    const linearity::Options Css{.n = 200, .max_n = size_t(1) << 18};
}

// ---- Markdown ----

// txt-markup 4: a row shorter than the header is padded with empty cells,
// out of a budget of the text's length / 8 + 2048 cells (close-txt T1: the
// former max(length, 524 288) of cmark-gfm let 4 KB make 94 MB); past it the
// table ends and the row starts a paragraph
TEST(MarkupDos_Tests, MarkdownTablePadding) {
    // the boundary: 1025 columns (4104 bytes of header and delimiter), rows
    // of one cell padded with 1024 each. Two rows: 4108 bytes, a budget of
    // 513 + 2048 = 2561 cells, 2048 spent; three: 4110 bytes, the same
    // budget, the third row's 1024 past the 513 left, so it starts a
    // paragraph
    std::string at = md(thin_table(1025, 2));
    EXPECT_EQ(occurrences(at, "<td"), 2u * 1025u);
    EXPECT_EQ(occurrences(at, "<p>"), 0u);
    std::string past = md(thin_table(1025, 3));
    EXPECT_EQ(occurrences(past, "<td"), 2u * 1025u);
    EXPECT_EQ(occurrences(past, "<p>x</p>"), 1u);
    // a row of its own cells is not padded and costs nothing of the budget,
    // but its bytes raise it: 100 full rows (205 200 bytes) and 28 short
    // ones, 209 360 bytes, a budget of 26 170 + 2048 = 28 218 cells: 27
    // short rows padded (27 648), the 28th a paragraph
    std::string full = md(times("|a", 1025) + "|\n" + times("|-", 1025) + "|\n" + times(times("|y", 1025) + "|\n", 100)
                          + times("x\n", 28));
    EXPECT_EQ(occurrences(full, "<td"), (100u + 27u) * 1025u);
    EXPECT_EQ(occurrences(full, "<p>x</p>"), 1u);
    // the attack: 1000 columns over 5000 lines of one character made 5·10^6
    // cells from 14 KB; now 14 004 / 8 + 2048 = 3798 cells, 3 rows of 999,
    // the rest a paragraph
    std::string attack = md(thin_table(1000, 5000));
    EXPECT_EQ(occurrences(attack, "<td"), 3u * 1000u);
    EXPECT_EQ(occurrences(attack, "<p>"), 1u);
    // padding within the budget is as before
    EXPECT_EQ(md("| a | b |\n|---|---|\n| x |\n"),
              "<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n<tbody>\n<tr>\n<td>x</td>\n"
              "<td></td>\n</tr>\n</tbody>\n</table>\n");
}

// txt-markup 5: the references copy their destinations into links up to
// max(the text's length, 100 000) bytes in all; past it [x] stays text
TEST(MarkupDos_Tests, MarkdownReferenceExpansion) {
    // a destination of 20 000 bytes used 2000 times: five uses spend 100 000
    // bytes exactly, the rest are literal (before: 40 MB of HTML)
    std::string doc = "[x]: /" + std::string(19999, 'a') + "\n\n" + times("[x] ", 2000);
    std::string out = md(doc);
    EXPECT_EQ(occurrences(out, "<a href=\"/"), 5u);
    EXPECT_EQ(occurrences(out, "[x]"), 1995u);
    EXPECT_LT(out.size(), 2 * doc.size() + 100000);
    // one byte more each: four fit
    std::string more = "[x]: /" + std::string(20000, 'a') + "\n\n" + times("[x] ", 2000);
    EXPECT_EQ(occurrences(md(more), "<a href=\"/"), 4u);
    // a text longer than 100 000 bytes has its own length as the budget
    std::string longer = "[y]: /" + std::string(999, 'b') + "\n\n" + times("[y] ", 50000);   // 200 KB
    EXPECT_EQ(occurrences(md(longer), "<a href=\"/"), longer.size() / 1000);
    // references of practice: all found, the title too
    EXPECT_EQ(md("[a]: /u \"t\"\n\n[a] [A] [a][] [b][a]\n"),
              "<p><a href=\"/u\" title=\"t\">a</a> <a href=\"/u\" title=\"t\">A</a> <a href=\"/u\" title=\"t\">a</a> "
              "<a href=\"/u\" title=\"t\">b</a></p>\n");
    // many distinct labels (keyed hash): every one found
    std::string defs, uses;
    for (int i = 0; i < 20000; ++i) {
        defs += "[l" + std::to_string(i) + "]: /" + std::to_string(i) + "\n";
        uses += "[l" + std::to_string(i) + "] ";
    }
    EXPECT_EQ(occurrences(md(defs + "\n" + uses), "<a href=\"/"), 20000u);
}

// txt-markup 6: a link makes the brackets before it inactive by moving a
// mark, with no walk of the stack
TEST(MarkupDos_Tests, MarkdownBracketDeactivation) {
    EXPECT_LINEAR([](size_t n) { return std::string(2 * n, '[') + times("[a](b)", n); },
                  [](const std::string& t) { return txt::markdown_to_html(s(t)); }, Parse);
    // the images' brackets, never made inactive, are not walked either
    EXPECT_LINEAR([](size_t n) { return times("![", 2 * n) + times("[a](b)", n); },
                  [](const std::string& t) { return txt::markdown_to_html(s(t)); }, Parse);
    // the brackets before a link stay text; an image does not make them inactive
    EXPECT_EQ(md("[[a](b)](c)"), "<p>[<a href=\"b\">a</a>](c)</p>\n");
    EXPECT_EQ(md("[![a](b)](c)"), "<p><a href=\"c\"><img src=\"b\" alt=\"a\" /></a></p>\n");
    EXPECT_EQ(md("[[[a](b)](c)](d)"), "<p>[[<a href=\"b\">a</a>](c)](d)</p>\n");
    EXPECT_EQ(md("[![[a](b)](c)](d)"), "<p>[<img src=\"c\" alt=\"a\" />](d)</p>\n");   // an image may hold a link
}

// module review txt, finding 1 (DESIGN 1013): an opening backtick run
// without a closer scanned to the end of the text for each of its lengths,
// k scans for runs of lengths 1..k ("`a``a```a…" of 1 MiB 354 ms, 4 MiB
// 2.52 s); the runs are now read once, after the first opener without a
// closer, and every later opener is answered from them
TEST(MarkupDos_Tests, MarkdownBacktickRunsOfEveryLength) {
    auto runs = [](size_t n) {
        std::string t;
        for (size_t k = 1; t.size() < n; ++k) {
            t.append(k, '`');
            t += 'a';
        }
        return t;
    };
    EXPECT_LINEAR(runs, [](const std::string& t) { return txt::markdown_to_html(s(t)); }, Parse);
    // CommonMark 0.31 6.1, by hand: a run is closed by the next run of
    // exactly its length; one with none is literal text
    EXPECT_EQ(md("`a``a```a"), "<p>`a``a```a</p>\n");
    EXPECT_EQ(md("`a``b``c"), "<p>`a<code>b</code>c</p>\n");                  // after the table is read
    EXPECT_EQ(md("`a``b```c``d"), "<p>`a<code>b```c</code>d</p>\n");          // a longer run inside
    EXPECT_EQ(md("`a``b``c``"), "<p>`a<code>b</code>c``</p>\n");              // the last run without a pair
    // runs longer than the table's indexed lengths (the rest of 22 bytes
    // holds six distinct lengths): a 10-run closed, and not closed by a 9-run
    const std::string ten(10, '`'), nine(9, '`');
    EXPECT_EQ(md("`x" + ten + "y" + ten), "<p>`x<code>y</code></p>\n");
    EXPECT_EQ(md("`x" + ten + "y" + nine), "<p>`x" + ten + "y" + nine + "</p>\n");
    EXPECT_EQ(md("`x" + ten + "y" + ten + "z" + ten), "<p>`x<code>y</code>z" + ten + "</p>\n");
}

// txt-markup 7: a lazy continuation line marks its paragraph, not every
// block up to the document
TEST(MarkupDos_Tests, MarkdownLazyLines) {
    EXPECT_LINEAR([](size_t n) { return std::string(n, '>') + " a\n" + times("a\n", n); },
                  [](const std::string& t) { return txt::markdown_to_html(s(t)); }, Parse);
    EXPECT_LINEAR([](size_t n) { return times("- ", n) + "a\n" + times("a\n", n); },
                  [](const std::string& t) { return txt::markdown_to_html(s(t)); }, Parse);
    // the last lines still decide whether a list is loose
    EXPECT_EQ(md("- a\nb\n- c\n"), "<ul>\n<li>a\nb</li>\n<li>c</li>\n</ul>\n");
    EXPECT_EQ(md("- a\nb\n\n- c\n"), "<ul>\n<li>\n<p>a\nb</p>\n</li>\n<li>\n<p>c</p>\n</li>\n</ul>\n");
    EXPECT_EQ(md("> - a\n> b\n>\n> - c\n"),
              "<blockquote>\n<ul>\n<li>\n<p>a\nb</p>\n</li>\n<li>\n<p>c</p>\n</li>\n</ul>\n</blockquote>\n");
    EXPECT_EQ(md("- a\n  # h\n- b\n"), "<ul>\n<li>a\n<h1>h</h1>\n</li>\n<li>b</li>\n</ul>\n");
    EXPECT_EQ(md("- a\n  b\n  ---\n- c\n"), "<ul>\n<li>\n<h2>a\nb</h2>\n</li>\n<li>c</li>\n</ul>\n");
}

// txt-markup 19: an item's blank lines ask whether it holds a block, a count
// kept as its children come and hide, not a walk of them
TEST(MarkupDos_Tests, MarkdownItemOfDefinitions) {
    EXPECT_LINEAR(
        [](size_t n) {
            std::string t = "- [a0]: b\n";
            for (size_t i = 1; i < n; ++i) {
                t += "\n  [a" + std::to_string(i) + "]: b\n";
            }
            return t;
        },
        [](const std::string& t) { return txt::markdown_to_html(s(t)); }, Parse);
    // an item of only definitions holds nothing; one with a paragraph after them does
    std::string held = md("- [a]: /u\n\n  [b]: /v\n\n  [a] [b]\n");
    EXPECT_EQ(occurrences(held, "<li>"), 1u);
    EXPECT_EQ(occurrences(held, "<a href=\"/u\">a</a> <a href=\"/v\">b</a>"), 1u);
    EXPECT_EQ(md("- [a]: /u\n\nx\n"), "<ul>\n<li></li>\n</ul>\n<p>x</p>\n");
}

// ---- HTML ----

// txt-markup 8: the stack of open elements is indexed; no token walks it
TEST(MarkupDos_Tests, HtmlDeepStackWalks) {
    auto parse = [](const std::string& t) { return txt::html_document::parse(s(t)); };
    // </div> under an object: in scope walked every span to the object
    EXPECT_LINEAR([](size_t n) { return "<div><object>" + times("<span>", n) + times("</div>", n); }, parse, Parse);
    // any other end tag walked to the div
    EXPECT_LINEAR([](size_t n) { return "<body><div>" + times("<span>", n) + times("</x>", n); }, parse, Parse);
    // a foreign end tag walked every g to the HTML element
    EXPECT_LINEAR([](size_t n) { return "<svg>" + times("<g>", n) + times("</x>", n); }, parse, Parse);
    // an li walked the divs (address, div and p do not stop it)
    EXPECT_LINEAR([](size_t n) { return times("<div>", n) + times("<li>x</li>", n); }, parse, Parse);
    // the insertion mode reset after a table walked the divs to the body
    EXPECT_LINEAR([](size_t n) { return times("<div>", n) + times("<table></table>", n); }, parse, Parse);
    // the adoption agency moved a b up the divs one at a time
    EXPECT_LINEAR([](size_t n) { return "<b>" + times("<div>", n) + times("</b>", n); }, parse, Parse);
    // its inner loop took each span between the b and the first div off the
    // stack with an erase in the middle, moving every entry above it
    EXPECT_LINEAR([](size_t n) { return "<b>" + times("<span>", n) + times("<div>", n) + "</b>"; }, parse, Parse);
    // the sanitizer reads through the same parse
    EXPECT_LINEAR([](size_t n) { return "<div><object>" + times("<span>", n) + times("</div>", n); },
                  [](const std::string& t) { return txt::sanitize_html(s(t)); }, Parse);
    // what the index answers is what the walks answered
    EXPECT_EQ(txt::html_document::parse(s("<div><object><span></div>x")).body().inner_html(),
              s("<div><object><span>x</span></object></div>"));
    EXPECT_EQ(txt::html_document::parse(s("<div><span></x>a</div>b")).body().inner_html(),
              s("<div><span>a</span></div>b"));
    EXPECT_EQ(txt::html_document::parse(s("<ul><li>a<div><li>b</div></ul>")).body().inner_html(),
              s("<ul><li>a<div></div></li><li>b</li></ul>"));
    EXPECT_EQ(txt::html_document::parse(s("<svg><g><a></G>x</svg>y")).body().inner_html(),
              s("<svg><g><a></a></g>x</svg>y"));
    EXPECT_EQ(txt::html_document::parse(s("<svg><g></p>x")).body().inner_html(), s("<svg><g></g></svg><p></p>x"));
    EXPECT_EQ(txt::html_document::parse(s("<table><tr><td><select><option>a</select>b")).body().inner_html(),
              s("<table><tbody><tr><td><select><option>a</option></select>b</td></tr></tbody></table>"));
    EXPECT_EQ(txt::html_document::parse(s("<table><select><option>a</table>b")).body().inner_html(),
              s("<select><option>a</option></select><table></table>b"));
    EXPECT_EQ(txt::html_document::parse(s("<p>1<b>2<div>3</b>4</div>5")).body().inner_html(),
              s("<p>1<b>2</b></p><div><b>3</b>4</div>5"));
    EXPECT_EQ(txt::html_document::parse(s("<a>1<p>2</a>3</p>")).body().inner_html(),
              s("<a>1</a><p><a>2</a>3</p>"));
    // the agency's inner loop (a formatting element between fe and the furthest block)
    EXPECT_EQ(txt::html_document::parse(s("<b>1<i>2<div>3</b>4</div>")).body().inner_html(),
              s("<b>1<i>2</i></b><i><div><b>3</b>4</div></i>"));
    // spans taken off between the b and the furthest block, a p above it kept
    EXPECT_EQ(txt::html_document::parse(s("<b>1<span>2<span>3<div>4<p>5</b>6</div>")).body().inner_html(),
              s("<b>1<span>2<span>3</span></span></b><div><b>4</b><p><b>5</b>6</p></div>"));
    // a select whose reset finds a table below it: in select in table
    EXPECT_EQ(txt::html_document::parse(s("<table><tr><td><select><template></template></table>x")).body().inner_html(),
              s("<table><tbody><tr><td><select><template></template></select></td></tr></tbody></table>x"));
    // an annotation-xml asked whether it is an HTML integration point for
    // every token read its attributes again each time
    EXPECT_LINEAR([](size_t n) {
        std::string t = "<math><annotation-xml";
        for (size_t i = 0; i < n; ++i) {
            t += " a" + std::to_string(i);
        }
        return t + ">" + times("x<!---->", n);
    }, parse, Parse);
    EXPECT_EQ(txt::html_document::parse(s("<math><annotation-xml encoding=TEXT/html><p>x</p></annotation-xml></math>"))
                  .body().inner_html(),
              s("<math><annotation-xml encoding=\"TEXT/html\"><p>x</p></annotation-xml></math>"));
}

// txt-markup 9: the list of active formatting elements keeps at most 64
// entries after its last marker, and what reconstruct makes again comes out
// of a budget proportional to the text
TEST(MarkupDos_Tests, HtmlFormattingList) {
    // distinct formatting elements: each push compared with the whole list
    EXPECT_LINEAR([](size_t n) {
        std::string t = "<p>";
        for (size_t i = 0; i < n; ++i) {
            t += "<b x" + std::to_string(i) + ">";
        }
        return t;
    }, [](const std::string& t) { return txt::html_document::parse(s(t)); }, Parse);
    // a formatting element still listed after its marker's end walked the whole
    // list at every end tag of its name
    EXPECT_LINEAR([](size_t n) { return times("<b><table><td><object></table>", n) + times("</b>", n); },
                  [](const std::string& t) { return txt::html_document::parse(s(t)); }, Parse);
    // the adoption agency copied a b of 1000 attributes at each of its steps:
    // 8 copies for every 44 bytes before, now out of the budget of the copies
    std::string heavy = "<b";
    for (int i = 0; i < 1000; ++i) {
        heavy += " a" + std::to_string(i) + "=x";
    }
    heavy += ">" + times(times("<div>", 8) + "</b>", 1000);
    EXPECT_LT(txt::html_document::parse(s(heavy)).root().elements(s("b")).size(), 2000u);
    // past the budget of the stack's changes (each </b> moves the b up the
    // 100 000 divs, 8 passes of about 10^5 entries against 8 per byte), an
    // end tag with no special element above its formatting element still
    // takes it off the list: the text after it is not wrapped in a b again
    std::string spent = "<b>" + times("<div>", 100000) + times("</b>", 60) + "<b>x</b>y";
    auto bs = txt::html_document::parse(s(spent)).root().elements(s("b"));
    ASSERT_FALSE(bs.empty());
    EXPECT_EQ(text(bs[bs.size() - 1].text()), "x");
    // N formatting elements made again in each of M divs: N·M nodes before
    std::string doc = "<div>";
    for (int i = 0; i < 1000; ++i) {
        doc += "<b x" + std::to_string(i) + ">";
    }
    doc += "</div>" + times("<div>a</div>", 1000);
    auto amplified = txt::html_document::parse(s(doc));
    EXPECT_LT(amplified.root().elements().size(), 40000u);
    // the boundary of the list: 64 distinct entries all made again, of 65 the
    // earliest dropped
    for (size_t pushed : {size_t(63), size_t(64), size_t(65)}) {
        std::string t = "<p>";
        for (size_t i = 0; i < pushed; ++i) {
            t += "<b x" + std::to_string(i) + ">";
        }
        t += "</p><p>z";
        auto d = txt::html_document::parse(s(t));
        auto second = d.body()[1];
        EXPECT_EQ(second.elements(s("b")).size(), pushed < 64 ? pushed : 64) << pushed;
        EXPECT_EQ(bool(second.elements(s("b"))[0].attribute(s("x0"))), pushed <= 64) << pushed;
    }
    // Noah's Ark: three of a kind, attributes in any order
    auto ark = txt::html_document::parse(s("<p><b c=1 d=2><b d=2 c=1><b c=1 d=2><b d=2 c=1></p><p>x"));
    EXPECT_EQ(ark.body()[1].elements(s("b")).size(), 3u);
    std::string forty;
    for (int k = 0; k < 40; ++k) {
        forty += " a" + std::to_string(k) + "=v";
    }
    auto ark_many = txt::html_document::parse(s("<p>" + times("<i" + forty + ">", 5) + "</p><p>x"));
    EXPECT_EQ(ark_many.root().elements(s("i")).size(), 5u + 3u);   // 40 attributes each: compared through a table
}

// txt-markup 10: the duplicate check of a tag's attributes looks names up
// past the first 16
TEST(MarkupDos_Tests, HtmlManyAttributes) {
    EXPECT_LINEAR([](size_t n) {
        std::string t = "<span";
        for (size_t i = 0; i < n; ++i) {
            t += " a" + std::to_string(i);
        }
        return t + ">";
    }, [](const std::string& t) { return txt::html_document::parse(s(t)); }, Parse);
    // a second <body> adds the attributes the first lacks: looked up too
    EXPECT_LINEAR([](size_t n) {
        std::string t = "<body";
        for (size_t i = 0; i < n; ++i) {
            t += " a" + std::to_string(i);
        }
        t += "><body";
        for (size_t i = 0; i < n; ++i) {
            t += " b" + std::to_string(i);
        }
        return t + ">";
    }, [](const std::string& t) { return txt::html_document::parse(s(t)); }, Parse);
    // the boundary: duplicates found by the scan (16 before) and by the table
    for (size_t before : {size_t(15), size_t(16), size_t(17), size_t(40)}) {
        std::string t = "<span";
        for (size_t i = 0; i < before; ++i) {
            t += " a" + std::to_string(i) + "=" + std::to_string(i);
        }
        t += " a3=dup a" + std::to_string(before - 1) + "=dup z=1 a0 =dup>";
        auto d = txt::html_document::parse(s(t), txt::html_options{.collect_errors = true});
        auto span = d.body()[0];
        EXPECT_EQ(span.attributes().size(), before + 1) << before;
        EXPECT_EQ(*span.attribute(s("a3")), s("3")) << before;
        EXPECT_EQ(*span.attribute(s("a0")), s("0")) << before;
        EXPECT_EQ(*span.attribute(s("z")), s("1")) << before;
        size_t duplicates = 0;
        for (const auto& e : d.errors()) {
            duplicates += e.code == s("duplicate-attribute");
        }
        EXPECT_EQ(duplicates, 3u) << before;
    }
    auto body = txt::html_document::parse(s("<body a=1 b=2><body b=3 c=4 a=5>"));
    EXPECT_EQ(body.body().attributes().size(), 3u);
    EXPECT_EQ(*body.body().attribute(s("b")), s("2"));
    EXPECT_EQ(*body.body().attribute(s("c")), s("4"));
}

// txt-markup 13: a duplicate attribute followed by white space and '='
// drops its own value, not the one of the attribute before it
TEST(MarkupDos_Tests, HtmlDuplicateAttributeValue) {
    auto first = [](const char* t) { return txt::html_document::parse(s(t)).body()[0]; };
    auto a = first("<a x=1 x =2>");
    EXPECT_EQ(a.attributes().size(), 1u);
    EXPECT_EQ(*a.attribute(s("x")), s("1"));
    auto b = first("<a y=1 x=2 y =3>");
    ASSERT_EQ(b.attributes().size(), 2u);
    EXPECT_EQ(b.attributes()[0].name, s("y"));
    EXPECT_EQ(b.attributes()[0].value, s("1"));
    EXPECT_EQ(b.attributes()[1].name, s("x"));
    EXPECT_EQ(b.attributes()[1].value, s("2"));
    auto c = first("<a title=\"x\" href=\"javascript\" title =\":alert(1)\">");
    EXPECT_EQ(*c.attribute(s("href")), s("javascript"));
    EXPECT_EQ(*c.attribute(s("title")), s("x"));
    auto d = first("<a x=1 x = 'q' y>");
    EXPECT_EQ(d.attributes().size(), 2u);
    EXPECT_EQ(*d.attribute(s("x")), s("1"));
    EXPECT_EQ(*d.attribute(s("y")), s(""));
    auto e = first("<a x=1 x =>");   // a duplicate with no value, at the tag's end
    EXPECT_EQ(e.attributes().size(), 1u);
    EXPECT_EQ(*e.attribute(s("x")), s("1"));
    auto f = first("<a x=1 x =2/>");
    EXPECT_EQ(*f.attribute(s("x")), s("1"));
    // the sanitizer writes what the parse kept
    EXPECT_EQ(txt::sanitize_html(s("<a href=\"https://a.example/\" title=t href =\"javascript:alert(1)\">x</a>")),
              s("<a href=\"https://a.example/\" title=\"t\">x</a>"));
}

// ---- CSS selectors ----

namespace {
    std::string nested_divs(size_t n, const char* klass = nullptr) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += klass ? std::string("<div class=") + klass + ">" : std::string("<div>");
        }
        return t;
    }
}

// txt-markup 11: the walks of the combinators are remembered once a
// selection passes 4096 steps; the positions are kept per parent and
// looked up by type; a chain deeper than the stack allows is refused
TEST(MarkupDos_Tests, CssCombinators) {
    // "p div div" over nested divs: O(depth³) before
    EXPECT_LINEAR([](size_t n) { return txt::html_document::parse(s(nested_divs(n))); },
                  [](const txt::html_document& d) { return txt::css_selector(s("p div div")).select(d).size(); },
                  Css);
    // "x ~ y" over siblings without an x: O(n²) before
    EXPECT_LINEAR([](size_t n) { return txt::html_document::parse(s("<div>" + times("<y></y>", n) + "</div>")); },
                  [](const txt::html_document& d) { return txt::css_selector(s("x ~ y")).select(d).size(); },
                  Css);
    // :lang over nested elements with no lang
    EXPECT_LINEAR([](size_t n) { return txt::html_document::parse(s(nested_divs(n))); },
                  [](const txt::html_document& d) { return txt::css_selector(s(":lang(en)")).select(d).size(); },
                  Css);
    // the remembered walks answer as the walks: a chain of divs of the classes
    // a, b, c in turn; each selection with and without "div.z div" first,
    // whose walks to the root (no div.z) pass the threshold at once
    std::string chain;
    const int depth = 3000;
    for (int i = 0; i < depth; ++i) {
        chain += std::string("<div class=") + "abc"[i % 3] + ">";
    }
    auto d = txt::html_document::parse(s(chain));
    struct Case {
        const char* selector;
        size_t count;
    };
    const Case cases[] = {
        {"div.a div.b div.c", size_t(depth / 3)},          // every c
        {"div.c div.b div.a", size_t(depth / 3 - 2)},      // every a from the third
        {"div.c > div.a div.b", size_t(depth / 3 - 1)},    // every b from the second
        {"div.c div", size_t(depth - 3)},
        {"div.a div", size_t(depth - 1)},
        {"div:not(div.a div)", 1},
        {"div.z div", 0},
    };
    for (const Case& c : cases) {
        EXPECT_EQ(d.select(s(c.selector)).size(), c.count) << c.selector;
        EXPECT_EQ(d.select(s(std::string("div.z div, ") + c.selector)).size(), c.count) << c.selector;
    }
    std::string row = "<div>";
    for (int i = 0; i < 3000; ++i) {
        row += i % 100 == 50 ? "<x></x>" : "<y></y>";
    }
    auto r = txt::html_document::parse(s(row + "</div>"));
    const Case siblings[] = {
        {"x ~ y", size_t(3000 - 51 - 29)},   // the y after the first x
        {"x + y", 30},
        {"y ~ x ~ x", 29},
        {"z ~ y", 0},
    };
    for (const Case& c : siblings) {
        EXPECT_EQ(r.select(s(c.selector)).size(), c.count) << c.selector;
        EXPECT_EQ(r.select(s(std::string("z ~ y, ") + c.selector)).size(), c.count) << c.selector;
    }
    // :lang past the threshold: the nearest lang, remembered
    std::string langs = "<div lang=pl>" + nested_divs(3000) + "<p id=x lang=en-GB><i><b>t</b></i></p>";
    auto l = txt::html_document::parse(s(langs));
    EXPECT_EQ(l.select(s("div:lang(fr), div:lang(pl)")).size(), 3001u);
    EXPECT_EQ(l.select(s("div:lang(fr), :lang(en)")).size(), 3u);
    EXPECT_EQ(l.select(s(":lang(en)")).size(), 3u);
}

TEST(MarkupDos_Tests, CssPositions) {
    // 100 000 sibling custom elements, each its own type
    EXPECT_LINEAR([](size_t n) {
        std::string t = "<div>";
        for (size_t i = 0; i < n; ++i) {
            t += "<x" + std::to_string(i) + "></x" + std::to_string(i) + ">";
        }
        return txt::html_document::parse(s(t + "</div>"));
    }, [](const txt::html_document& d) { return txt::css_selector(s(":first-of-type")).select(d).size(); },
                  Css);
    // the walk goes back to a parent after each child's subtree: the
    // positions kept for every parent
    EXPECT_LINEAR([](size_t n) { return txt::html_document::parse(s("<ul>" + times("<li><i></i></li>", n) + "</ul>")); },
                  [](const txt::html_document& d) { return txt::css_selector(s(":last-of-type")).select(d).size(); },
                  Css);
    // nth-child of S counted once per parent
    EXPECT_LINEAR([](size_t n) { return txt::html_document::parse(s("<ul>" + times("<li class=a></li><li></li>", n) + "</ul>")); },
                  [](const txt::html_document& d) { return txt::css_selector(s(":nth-child(odd of .a)")).select(d).size(); },
                  Css);
    auto d = txt::html_document::parse(s("<ul>" + times("<li class=a><i></i></li><li><b></b><b></b></li>", 50) + "</ul>"));
    EXPECT_EQ(d.select(s("li:nth-child(odd of .a)")).size(), 25u);
    EXPECT_EQ(d.select(s("li:nth-last-child(1 of .a)")).size(), 1u);
    EXPECT_EQ(d.select(s("li:nth-last-child(1 of .a) i")).size(), 1u);
    EXPECT_EQ(d.select(s("li:first-of-type, b:last-of-type")).size(), 51u);
    EXPECT_EQ(d.select(s("b:nth-of-type(2)")).size(), 50u);
    EXPECT_EQ(d.select(s("li:nth-child(2n of :not(.a))")).size(), 25u);
}

TEST(MarkupDos_Tests, CssChainLimit) {
    auto chained = [](size_t compounds) {
        std::string t = "a";
        for (size_t i = 1; i < compounds; ++i) {
            t += " a";
        }
        return t;
    };
    const std::string why =
        "sgcl::txt::css_selector: more than 256 compounds chained in a selector (those of the selectors nested in it "
        "counted) (at byte 0 of the selector)";
    EXPECT_TRUE(txt::css_selector::parse(s(chained(256))));
    auto past = txt::css_selector::parse(s(chained(257)));
    ASSERT_FALSE(past);
    EXPECT_EQ(text(past.error().message()), why);
    EXPECT_EQ(past.error().offset(), 0u);
    EXPECT_FALSE(txt::css_selector::parse(s(chained(100000))));   // read without recursion, then refused
    // a nested selector counts with its compound and the compounds to the
    // right of it (matched before it): 200 + 56 here
    auto nested = [&](size_t outer) {
        return ":is(" + chained(200) + ")" + times(" b", outer - 1);
    };
    EXPECT_TRUE(txt::css_selector::parse(s(nested(56))));
    EXPECT_FALSE(txt::css_selector::parse(s(nested(57))));
    EXPECT_TRUE(txt::css_selector::parse(s(chained(200) + ", " + chained(200))));   // a list is not a chain
    // a selector of 256 compounds matches over a deep document
    auto d = txt::html_document::parse(s(nested_divs(300)));
    std::string divs = "div";
    for (int i = 1; i < 256; ++i) {
        divs += " div";
    }
    EXPECT_EQ(d.select(s(divs)).size(), 300u - 255u);
}

// The review of txt-markup 11: :has inside :has refused (Selectors 4), as
// each level walked the subtree of every element the level above walked;
// a selector dropped by a forgiving list no longer leaves its nesting
// counted
TEST(MarkupDos_Tests, CssHasInsideHas) {
    auto refused = [](const char* selector, size_t at) {
        auto p = txt::css_selector::parse(s(selector));
        ASSERT_FALSE(p) << selector;
        EXPECT_EQ(text(p.error().message()), "sgcl::txt::css_selector: a :has inside a :has (at byte " +
                                                 std::to_string(at) + " of the selector)") << selector;
        EXPECT_EQ(p.error().offset(), at) << selector;
    };
    refused("div:has(a:has(b))", 9);
    refused(":has(:not(:has(a)))", 10);
    refused("div:has(:nth-child(1 of :has(a)))", 24);
    refused("div:has(> a, b :has(c))", 15);
    EXPECT_TRUE(txt::css_selector::parse(s("div:has(a):has(b)")));
    EXPECT_TRUE(txt::css_selector::parse(s(":is(:has(a)), :not(:has(b)), li:nth-child(1 of :has(a))")));
    // a forgiving list drops the :has inside :has, and the next :has is read
    auto d = txt::html_document::parse(s("<b><p></p></b><b></b><a><p></p></a><i><p></p></i>"));
    EXPECT_EQ(d.select(s(":is(:has(:has(a)), b):has(p)")).size(), 1u);
    EXPECT_EQ(d.select(s(":has(:is(:has(a), p))")).size(), 5u);   // html, body, b, a, i: those with a p below
    EXPECT_EQ(d.select(s("i:has(:is(:has(p)))")).size(), 0u);    // the :is of nothing matches nothing
    // 40 dropped ":not()" in forgiving lists: refused before as nested more
    // than 32 deep (each left a level counted)
    std::string dropped;
    for (int i = 0; i < 40; ++i) {
        dropped += ":is(:not(), a)";
    }
    ASSERT_TRUE(txt::css_selector::parse(s(dropped)));
    EXPECT_EQ(txt::html_document::parse(s("<a></a><b></b>")).select(s(dropped)).size(), 1u);
}

// The review of txt-markup 11: :has stops where its relative selector can
// match (below the element, or after it among its siblings), so a compound
// asked of a deep subtree no longer walks to the root (cubic before); a
// leading child or next combinator with nothing below or after does not walk
// the subtree or the siblings after, and one with child combinators only
// walks as many levels (quadratic before); past the threshold the answer of
// :has for an element is kept for every element that asks again, and :has
// of one compound remembers per element whether one below (after) matches
// (quadratic before)
TEST(MarkupDos_Tests, CssHasWalks) {
    auto nested = [](size_t n) { return txt::html_document::parse(s(nested_divs(n))); };
    auto row = [](size_t n) { return txt::html_document::parse(s("<ul>" + times("<li></li>", n) + "</ul>")); };
    auto selecting = [](const char* selector) {
        return [selector](const txt::html_document& d) { return txt::css_selector(s(selector)).select(d).size(); };
    };
    EXPECT_LINEAR(nested, selecting("div:has(div div)"), Css);    // O(depth³) before
    EXPECT_LINEAR(nested, selecting("div:has(> p)"), Css);        // the subtree of each before
    EXPECT_LINEAR(nested, selecting("div:has(p)"), Css);
    EXPECT_LINEAR(row, selecting("li:has(+ li)"), Css);           // the siblings after each before
    EXPECT_LINEAR(row, selecting("li:has(+ x)"), Css);
    EXPECT_LINEAR(row, selecting("li:has(~ x)"), Css);
    EXPECT_LINEAR(row, selecting("ul:has(> b) > li"), Css);      // each li asked the ul's :has before
    EXPECT_LINEAR(row, selecting("li:has(+ x y + z)"), Css);     // the siblings after each and their subtrees before
    EXPECT_LINEAR(nested, selecting("div:has(> x > y)"), Css);   // the subtree of each before: two levels now

    // the same answers with the walks remembered where they pass the
    // threshold (the :has of the first divs walk their chains): two chains
    // of 600 divs under one, a p at the end of the first and an i at the
    // end of the second; each element found also matches by itself (a
    // matcher of its own)
    const size_t n = 600;
    auto d = txt::html_document::parse(s("<div id=r>" + nested_divs(n) + "<p></p>" + times("</div>", n) +
                                         nested_divs(n) + "<i></i>"));
    struct Case {
        const char* selector;
        size_t count;
    };
    const Case deep[] = {
        {"div:has(p)", n + 1},                    // r and the first chain
        {"div:has(i)", n + 1},
        {"div:has(p):has(i)", 1},
        {"div:has(> p)", 1},
        {"div:has(div > p)", n},                  // r and the first chain but its last
        {"div:has(div p)", n},
        {"div:has(> div > div)", 1 + 2 * (n - 2)},   // r and each chain but its two last
        {"div:has(~ div)", 1},                    // the first of the first chain
        {"div:has(+ div > div)", 1},
        {"div:has(> div > p)", 1},                // exactly two levels down
        {"div:has(> div > div > p)", 1},
        {"div:has(+ div i)", 1},                  // the first of the first chain: the next one's subtree
        {"div:has(+ div p)", 0},
        {"div:has(x)", 0},
    };
    for (const Case& c : deep) {
        auto found = d.select(s(c.selector));
        EXPECT_EQ(found.size(), c.count) << c.selector;
        for (const auto& e : found) {
            EXPECT_TRUE(e.matches(s(c.selector))) << c.selector;
        }
    }
    const size_t m = 1000;   // items, a b, one item more
    auto r = txt::html_document::parse(s("<ul>" + times("<li></li>", m) + "<b></b><li></li></ul>"));
    const Case siblings[] = {
        {"li:has(~ b)", m},
        {"li:has(+ b)", 1},
        {"li:has(~ li)", m},
        {"li:has(+ li)", m - 1},
        {"li:has(~ b ~ li)", m},
        {"li:has(+ b + li)", 1},
        {"b:has(+ li)", 1},
        {"ul:has(> b) > li", m + 1},             // the answer of the ul kept for every li
        {"ul:has(> i) > li", 0},                 // a kept false
        {"li:has(+ b) ~ li", 1},
        {"b:has(~ b)", 0},
        {"li:has(~ i)", 0},
    };
    for (const Case& c : siblings) {
        auto found = r.select(s(c.selector));
        EXPECT_EQ(found.size(), c.count) << c.selector;
        for (const auto& e : found) {
            EXPECT_TRUE(e.matches(s(c.selector))) << c.selector;
        }
    }
}

// The review of txt-markup 11: [a*=v] compared v at each byte of the value
// (|value|·|v|); past 16 bytes of v the search is linear
TEST(MarkupDos_Tests, CssSubstringAttribute) {
    struct Probe {
        txt::html_document doc;
        txt::css_selector selector;
    };
    EXPECT_LINEAR([](size_t n) {
        return Probe{txt::html_document::parse(s("<p x=\"" + std::string(n, 'a') + "\">")),
                     txt::css_selector(s("[x*=\"" + std::string(n / 2, 'a') + "b\"]"))};
    }, [](const Probe& p) { return p.selector.select(p.doc).size(); }, Css);
    auto d = txt::html_document::parse(s("<p id=a x=\"" + std::string(20, 'a') + "b" + std::string(20, 'a') +
                                         "\"></p><p id=b x=\"xxABCABCABDABCABCABDx\"></p>"));
    auto count = [&](const std::string& selector) { return d.select(s(selector)).size(); };
    EXPECT_EQ(count("[x*=\"" + std::string(16, 'a') + "b\"]"), 1u);     // 17 bytes: the search
    EXPECT_EQ(count("[x*=\"" + std::string(15, 'a') + "b\"]"), 1u);     // 16: the plain comparison
    EXPECT_EQ(count("[x*=\"" + std::string(20, 'a') + "b\"]"), 1u);
    EXPECT_EQ(count("[x*=\"" + std::string(21, 'a') + "b\"]"), 0u);
    EXPECT_EQ(count("[x*=\"b" + std::string(20, 'a') + "\"]"), 1u);     // at the end
    EXPECT_EQ(count("[x*=\"" + std::string(20, 'a') + "b" + std::string(20, 'a') + "\"]"), 1u);   // the whole value
    EXPECT_EQ(count("[x*=\"" + std::string(42, 'a') + "\"]"), 0u);      // longer than the value
    EXPECT_EQ(count("[x*=\"abcabcabdabcabcabd\" i]"), 1u);
    EXPECT_EQ(count("[x*=\"abcabcabdabcabcabd\"]"), 0u);
    EXPECT_EQ(count("[x*=\"ABCABCABDABCABCABD\"]"), 1u);
    EXPECT_EQ(count("[x*=\"ABCABCABDABCABCABE\" i]"), 0u);
}
