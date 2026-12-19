//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt's Markdown against md4c: the documents of tests/txt/markdown_vectors.h
// (tools/markdown_vectors.py, a corpus over CommonMark 0.31 and GitHub's
// extensions and random documents) with md4c's HTML, the library's compared
// with it in one form; the documents where the two differ, each with its
// reasons; then the places where md4c leaves the specifications, the safe
// defaults, the options, the tree and the boundaries.
#include <tests/types.h>
#include <tests/common/linearity.h>
#include <tests/txt/markdown_vectors.h>
#include <src/txt/detail/markdown.h>   // the library's own: the table rows' counts

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iterator>
#include <regex>
#include <string>
#include <string_view>
#include <utility>

namespace {
    string s(const char* t) {
        return string(t);
    }

    std::string html(const char* text, const txt::markdown_options& o = {}) {
        return std::string(txt::markdown_to_html(string(text), o).as_string_view());
    }

    // Every non-overlapping `from` in h, left to right, written as `to`
    std::string replaced(const std::string& h, const std::string& from, const std::string& to) {
        std::string out;
        size_t last = 0;
        for (size_t at = h.find(from); at != std::string::npos; at = h.find(from, last)) {
            out.append(h, last, at - last);
            out += to;
            last = at + from.size();
        }
        out.append(h, last, std::string::npos);
        return out;
    }

    // A task list item's checkbox, with the white space after it, written as
    // "[x]" where the pattern's group 1 matched, "[ ]" else
    std::string marked(const std::string& h, const std::regex& box) {
        std::string out;
        size_t last = 0;
        for (std::sregex_iterator i(h.begin(), h.end(), box), e; i != e; ++i) {
            out.append(h, last, size_t(i->position()) - last);
            out += (*i)[1].matched ? "[x]" : "[ ]";
            last = size_t(i->position() + i->length());
        }
        out.append(h, last, std::string::npos);
        return out;
    }

    // The block tags whose line feed the form drops, by the name a text's
    // own tag would spell
    struct Block {
        const char* name;
        const char* tag;
    };
    constexpr Block Blocks[] = {{"ul", "<ul>"}, {"ol", "<ol>"}, {"ol", "<ol start=\""}, {"pre", "<pre><code"},
                                {"blockquote", "<blockquote>"}, {"h1", "<h1>"}, {"h2", "<h2>"}, {"h3", "<h3>"},
                                {"h4", "<h4>"}, {"h5", "<h5>"}, {"h6", "<h6>"}, {"hr", "<hr />"}, {"p", "<p>"},
                                {"table", "<table>"}};

    std::string lower(const char* text) {
        std::string t(text);
        for (char& c : t) {
            c = static_cast<unsigned char>(c - 'A') <= 'Z' - 'A' ? char(c - 'A' + 'a') : c;
        }
        return t;
    }

    // Whether the text spells the tag "<name" in any case of its ASCII
    // letters: then an ASCII space, tab, line feed, carriage return, form
    // feed, vertical tab, '/', '>' or the text's end
    bool spells(const std::string& lowered, std::string_view name) {
        const std::string open = "<" + std::string(name);
        for (size_t at = lowered.find(open); at != std::string::npos; at = lowered.find(open, at + 1)) {
            const size_t after = at + open.size();
            if (after == lowered.size() || std::string_view(" \t\n\r\f\v/>").find(lowered[after]) != std::string_view::npos) {
                return true;
            }
        }
        return false;
    }

    // The one form both HTMLs are compared in, tools/markdown_vectors.py's
    // form(), step for step, applied alike to md4c's HTML and the library's.
    // It ignores, and only in markup the library generates: md4c's class on a
    // task list item's <li>; a task list item's checkbox (md4c's class,
    // disabled="true", checked="true"; the library's disabled="",
    // checked="") with the white space after it, both written "[x]" when
    // checked, "[ ]" else; a line feed right after <li>; a line feed right
    // before the start tag of a block the library writes (ul, ol, pre with its
    // code, blockquote, h1 to h6, hr, p, table), unless the document's text
    // spells that tag. It ignores nothing else: no other white space, no
    // attribute, no entity. A tag in a pre's or a code span's text is escaped,
    // so no step reaches their text; raw HTML stands as the text spells it,
    // so the step of a tag the text spells stands aside, and no text spells
    // <li or <input (Md4cVectors asserts it)
    std::string in_form(const std::string& html_text, const char* text) {
        static const std::regex md4c_box(
            "<input type=\"checkbox\" class=\"task-list-item-checkbox\" disabled=\"true\"( checked=\"true\")? />[ \t\n]*");
        static const std::regex our_box("<input type=\"checkbox\"( checked=\"\")? disabled=\"\" />[ \t\n]*");
        const std::string t = lower(text);
        std::string h = replaced(html_text, "<li class=\"task-list-item\">", "<li>");
        h = marked(marked(h, md4c_box), our_box);
        h = replaced(h, "<li>\n", "<li>");
        for (const Block& b : Blocks) {
            if (!spells(t, b.name)) {
                h = replaced(h, std::string("\n") + b.tag, b.tag);
            }
        }
        return h;
    }

    // as md4c writes: raw HTML kept, URLs unfiltered
    txt::markdown_options like_md4c(bool github) {
        return txt::markdown_options{.tables = github, .strikethrough = github, .autolinks = github,
                                     .task_lists = github, .raw_html = true, .tag_filter = false, .safe_urls = false};
    }
}

// Each vector's HTML is md4c's, and the library's equals it in the one form
// (in_form), through markdown_to_html and through the tree; the documents
// the library writes byte for byte as md4c are counted and printed
TEST(Markdown_Tests, Md4cVectors) {
    size_t n = 0, exact = 0;
    for (const auto& v : MarkdownVectors) {
        const std::string t = lower(v.text);
        EXPECT_TRUE(t.find("<li") == std::string::npos && t.find("<input") == std::string::npos) << v.text;
        auto o = like_md4c(v.github);
        const std::string ours = html(v.text, o), want = in_form(v.html, v.text);
        EXPECT_EQ(in_form(ours, v.text), want) << v.text << "\n--- md4c\n" << v.html;
        EXPECT_EQ(in_form(std::string(txt::markdown_document::parse(s(v.text), o).to_html().as_string_view()), v.text), want) << v.text;
        ++n;
        exact += ours == v.html;
    }
    std::printf("[ md4c ] %zu documents alike in the one form, %zu of them byte for byte\n", n, exact);
    EXPECT_GT(n, 2000u);
    EXPECT_GT(exact, n / 2);
}

// The documents the library writes otherwise than md4c, in the same form:
// each still apart, and the count of each reason (a document counted under
// each of its reasons) as tools/markdown_vectors.py judged them. The reasons,
// their verdicts and the specifications' examples are listed at the head of
// tests/txt/markdown_vectors.h. Each row also holds the HTML of GitHub's own
// implementation, cmark-gfm 0.29.0.gfm.14, which decides which side holds:
// where the row names no reason apart from it, the library's HTML is
// cmark-gfm's, byte for byte, through markdown_to_html and through the tree;
// where it names one, the two stay apart, each such reason counted (the
// list at the head of the header; the extended autolinks' among them, where
// the library keeps GFM 0.29's section 6.9, are named on the page of
// markdown_to_html too)
TEST(Markdown_Tests, Md4cDifferences) {
    struct Count {
        const char* reason;
        size_t want;
        size_t got = 0;
    };
    Count counts[] = {
        {"code-span-spaces", 13}, {"tab-in-code-block", 23}, {"tab-in-html-block", 20}, {"blank-line-in-item-code", 5},
        {"line-feed-before-html", 4}, {"angle-autolink", 13}, {"autolink-after-bracket", 3},
        {"email-after-bracket", 9}, {"www-or-email", 1}, {"autolink-before-quote", 7}, {"autolink-extent", 255},
        {"autolink-entity-tail", 1}, {"html-start-indented", 19}, {"empty-item-interrupts", 5},
        {"fence-ends-with-item", 4}, {"html-block-ends-at-blank", 4}, {"blank-line-in-item-html", 1},
        {"loose-with-empty-item", 2}, {"item-after-heading-blank", 1}, {"strikethrough-flanking", 5},
        {"table-cell-count", 6}, {"table-pipe-in-code", 2}, {"task-after-quote-item", 3},
        {"task-marker-paragraph", 7}, {"table-after-paragraph", 27}};
    Count apart[] = {
        {"url-start", 65}, {"semicolon-end", 0}, {"www-domain", 1}, {"pointy-destination", 0}, {"href-apostrophe", 8},
        {"task-in-quote", 38}, {"task-nested-start", 69}, {"task-checked-later", 8}, {"task-line-end", 9},
        {"task-marker-alone", 2}, {"lazy-line-spaces", 9}, {"email-digit-end", 3}, {"reference-definition", 3},
        {"html-lazy-line", 5}, {"table-loose-item", 1}};
    auto count = [](std::string_view rs, auto& table) {
        while (!rs.empty()) {
            const size_t end = std::min(rs.find(' '), rs.size());
            const std::string_view id = rs.substr(0, end);
            auto* c = std::find_if(std::begin(table), std::end(table), [id](const Count& x) { return id == x.reason; });
            if (c == std::end(table)) {
                ADD_FAILURE() << "a reason without its count: " << id;
            } else {
                ++c->got;
            }
            rs.remove_prefix(std::min(end + 1, rs.size()));
        }
    };
    size_t n = 0, pinned = 0;
    for (const auto& d : MarkdownDifferences) {
        auto o = like_md4c(d.github);
        const std::string ours = html(d.text, o);
        EXPECT_NE(in_form(ours, d.text), in_form(d.html, d.text)) << d.reasons << "\n" << d.text;
        if (*d.apart == 0) {
            EXPECT_EQ(ours, d.gfm) << d.reasons << "\n" << d.text;
            EXPECT_EQ(std::string(txt::markdown_document::parse(s(d.text), o).to_html().as_string_view()), d.gfm) << d.text;
            ++pinned;
        } else {
            EXPECT_NE(ours, d.gfm) << d.apart << "\n" << d.text;
        }
        count(d.reasons, counts);
        count(d.apart, apart);
        ++n;
    }
    for (const Count& c : counts) {
        EXPECT_EQ(c.got, c.want) << c.reason;
    }
    for (const Count& c : apart) {
        EXPECT_EQ(c.got, c.want) << c.reason;
    }
    EXPECT_EQ(n, 379u);
    EXPECT_EQ(pinned, 213u);
    std::printf("[ md4c ] %zu documents apart in the one form, under %zu reasons; %zu written as cmark-gfm writes them\n", n,
                std::size(counts), pinned);
}

// Where md4c leaves CommonMark 0.31.2 or GFM 0.29, the specifications' answers
TEST(Markdown_Tests, WhereMd4cDiffers) {
    auto c = like_md4c(false);
    auto g = like_md4c(true);
    // a code span's line ending is a space, the spaces before it kept (spec examples 335, 336)
    EXPECT_EQ(html("``\nfoo\nbar  \nbaz\n``\n", c), "<p><code>foo bar   baz</code></p>\n");
    EXPECT_EQ(html("`foo   bar \nbaz`\n", c), "<p><code>foo   bar  baz</code></p>\n");
    // an item that starts blank cannot interrupt a paragraph, trailing spaces or not
    EXPECT_EQ(html("a\n*  \nb\n", c), "<p>a\n*<br />\nb</p>\n");
    EXPECT_EQ(html("a\n1. \nb\n", c), "<p>a\n1.\nb</p>\n");
    // an HTML block starts after at most three spaces of indentation
    EXPECT_EQ(html("a\n    <div>\n", c), "<p>a\n<div></p>\n");
    EXPECT_EQ(html("a\n\t<!-- c -->\n", c), "<p>a\n<!-- c --></p>\n");
    // a fence at the margin is not inside the item: the item ends, a new fence opens
    EXPECT_EQ(html("- ```\n  b\n```\nc\n", c), "<ul>\n<li>\n<pre><code>b\n</code></pre>\n</li>\n</ul>\n<pre><code>c\n</code></pre>\n");
    // an unclosed fence in an item does not swallow the line after the item
    EXPECT_EQ(html("- ~~~\n~\n", c), "<ul>\n<li>\n<pre><code></code></pre>\n</li>\n</ul>\n<p>~</p>\n");
    // a blank line does not end an item whose heading came first
    EXPECT_EQ(html("- # h\n\n    ###### x\n", c), "<ul>\n<li>\n<h1>h</h1>\n<h6>x</h6>\n</li>\n</ul>\n");
    // an autolink's scheme starts with a letter
    EXPECT_EQ(html("<<http://a.b>\n", c), "<p>&lt;<a href=\"http://a.b\">http://a.b</a></p>\n");
    // tables: the header and the delimiter row agree in cells, a pipe in a code span splits
    EXPECT_EQ(html("| abc | def |\n| --- |\n| bar |\n", g), "<p>| abc | def |\n| --- |\n| bar |</p>\n");
    EXPECT_EQ(html("| a |\n| - |\n| `x|y` |\n", g),
              "<table>\n<thead>\n<tr>\n<th>a</th>\n</tr>\n</thead>\n<tbody>\n<tr>\n<td>`x</td>\n</tr>\n</tbody>\n</table>\n");
    EXPECT_EQ(html("| f\\|oo |\n| --- |\n| b `\\|` az |\n", g),
              "<table>\n<thead>\n<tr>\n<th>f|oo</th>\n</tr>\n</thead>\n<tbody>\n<tr>\n<td>b <code>|</code> az</td>\n"
              "</tr>\n</tbody>\n</table>\n");
    // a block start ends a table
    EXPECT_EQ(html("| a |\n| - |\n<!-- c -->\n", g),
              "<table>\n<thead>\n<tr>\n<th>a</th>\n</tr>\n</thead>\n</table>\n<!-- c -->\n");
    // GFM's extended autolinks (examples 625, 626, 627)
    EXPECT_EQ(html("www.google.com/search?q=(business))+ok\n", g),
              "<p><a href=\"http://www.google.com/search?q=(business))+ok\">www.google.com/search?q=(business))+ok</a></p>\n");
    EXPECT_EQ(html("www.google.com/search?q=commonmark&hl;\n", g),
              "<p><a href=\"http://www.google.com/search?q=commonmark\">www.google.com/search?q=commonmark</a>&amp;hl;</p>\n");
    EXPECT_EQ(html("www.commonmark.org/he<lp\n", g),
              "<p><a href=\"http://www.commonmark.org/he\">www.commonmark.org/he</a>&lt;lp</p>\n");
}

// The examples of GFM 0.29's section 6.9 (622 to 635: www., URL, e-mail,
// mailto: and xmpp:), each written as the specification's own HTML, byte for
// byte, through markdown_to_html and through the tree
TEST(Markdown_Tests, GfmAutolinkExamples) {
    auto g = like_md4c(true);
    int number = 622;
    for (const auto& e : GfmAutolinkExamples) {
        EXPECT_EQ(e.number, number++);
        EXPECT_EQ(html(e.text, g), e.html) << "example " << e.number << "\n" << e.text;
        EXPECT_EQ(std::string(txt::markdown_document::parse(s(e.text), g).to_html().as_string_view()), e.html) << e.number;
        // the defaults too: the examples hold no raw HTML and no URL the safe form empties
        EXPECT_EQ(html(e.text), e.html) << e.number;
    }
    EXPECT_EQ(number, 636);
}

// Where an extended www or URL autolink ends (GFM 0.29, 6.9), each rule of
// the section read against the text as written, the answers cmark-gfm
// 0.29.0.gfm.14 gives (`cmark-gfm --unsafe -e autolink`, run on each
// document). Where the section's text and cmark-gfm part, the library keeps
// what it wrote before, which one of them writes, and the difference is
// named: a trailing ' or " is left out (cmark-gfm), which 6.9's list of
// trailing punctuation does not hold; a ';' after no entity-like name stays
// in the link, and ends it (the section), where cmark-gfm leaves out every
// trailing ';'
TEST(Markdown_Tests, ExtendedAutolinkEnds) {
    auto g = like_md4c(true);
    struct Case {
        const char* text;
        const char* html;
    };
    const Case cases[] = {
        // an entity reference at the end: '&', alphanumerics and ';' left
        // out (example 627), read from the text as written, not decoded first
        {"www.x.org&amp;\n", "<p><a href=\"http://www.x.org\">www.x.org</a>&amp;</p>\n"},
        {"http://a.b/c&amp;\n", "<p><a href=\"http://a.b/c\">http://a.b/c</a>&amp;</p>\n"},
        {"https://a.b/c&copy;\n", "<p><a href=\"https://a.b/c\">https://a.b/c</a>\xC2\xA9</p>\n"},
        {"www.google.com/search?q=commonmark&hl;\n",
         "<p><a href=\"http://www.google.com/search?q=commonmark\">www.google.com/search?q=commonmark</a>&amp;hl;</p>\n"},
        {"www.x.org/a&b;;\n", "<p><a href=\"http://www.x.org/a&amp;b;;\">www.x.org/a&amp;b;;</a></p>\n"},
        // an entity reference inside the link stays as written (cmark-gfm)
        {"www.x.org&amp;y\n", "<p><a href=\"http://www.x.org&amp;amp;y\">www.x.org&amp;amp;y</a></p>\n"},
        // a ';' after no '&' and alphanumerics stays, and nothing before it
        // is left out: a numeric reference is none (6.9 leaves out a ';' only
        // after an entity's '&' and alphanumerics; cmark-gfm leaves out the
        // ';' alone, "www.x.org&amp;#38" and "www.x.org/a" linked, and then
        // the '.' or ')' before it)
        {"www.x.org&#38;\n", "<p><a href=\"http://www.x.org&amp;#38;\">www.x.org&amp;#38;</a></p>\n"},
        {"www.x.org/a;\n", "<p><a href=\"http://www.x.org/a;\">www.x.org/a;</a></p>\n"},
        {"www.x.org/a.;\n", "<p><a href=\"http://www.x.org/a.;\">www.x.org/a.;</a></p>\n"},
        {"www.x.org/a;.\n", "<p><a href=\"http://www.x.org/a;\">www.x.org/a;</a>.</p>\n"},
        {"www.x.org/a;b\n", "<p><a href=\"http://www.x.org/a;b\">www.x.org/a;b</a></p>\n"},
        // trailing punctuation (example 624), ' and " too (cmark-gfm), each
        // kept inside the link
        {"Visit www.commonmark.org.\n", "<p>Visit <a href=\"http://www.commonmark.org\">www.commonmark.org</a>.</p>\n"},
        {"https://a.b/c'.\n", "<p><a href=\"https://a.b/c\">https://a.b/c</a>'.</p>\n"},
        {"a ~www.x.org\"\n", "<p>a ~<a href=\"http://www.x.org\">www.x.org</a>&quot;</p>\n"},
        {"http://a.b/c\"x\n", "<p><a href=\"http://a.b/c%22x\">http://a.b/c&quot;x</a></p>\n"},
        {"www.x.org/a?!.,:*_~\n", "<p><a href=\"http://www.x.org/a\">www.x.org/a</a>?!.,:*_~</p>\n"},
        // a ')' left out while the link holds more ')' than '(' (examples 625, 626)
        {"www.google.com/search?q=Markup+(business)))\n",
         "<p><a href=\"http://www.google.com/search?q=Markup+(business)\">www.google.com/search?q=Markup+(business)</a>))</p>\n"},
        {"www.x.org/a)b)c)\n", "<p><a href=\"http://www.x.org/a)b)c\">www.x.org/a)b)c</a>)</p>\n"},
        {"www.x.org/a);\n", "<p><a href=\"http://www.x.org/a);\">www.x.org/a);</a></p>\n"},
        // '<' ends the link (example 628); an entity reference of '<' is no '<'
        {"www.commonmark.org/he<lp\n", "<p><a href=\"http://www.commonmark.org/he\">www.commonmark.org/he</a>&lt;lp</p>\n"},
        {"www.x.org/a&lt;b\n", "<p><a href=\"http://www.x.org/a&amp;lt;b\">www.x.org/a&amp;lt;b</a></p>\n"},
        // the characters as written: an escape is a backslash and its
        // character, emphasis, a code span or a link inside are characters
        {"www.x.org/a\\_\n", "<p><a href=\"http://www.x.org/a%5C\">www.x.org/a\\</a>_</p>\n"},
        {"www.x.org/\\*a\n", "<p><a href=\"http://www.x.org/%5C*a\">www.x.org/\\*a</a></p>\n"},
        {"www.x.org/*a*\n", "<p><a href=\"http://www.x.org/*a\">www.x.org/*a</a>*</p>\n"},
        {"*www.x.org/a*b\n", "<p>*<a href=\"http://www.x.org/a*b\">www.x.org/a*b</a></p>\n"},
        {"www.x.org/`a`\n", "<p><a href=\"http://www.x.org/%60a%60\">www.x.org/`a`</a></p>\n"},
        {"www.x.org/[a](b)\n", "<p><a href=\"http://www.x.org/%5Ba%5D(b)\">www.x.org/[a](b)</a></p>\n"},
        // none while a bracket is open: a link's text keeps its ']'
        {"[a www.x.org]\n", "<p>[a www.x.org]</p>\n"},
        {"[a www.x.org/b](u)\n", "<p><a href=\"u\">a www.x.org/b</a></p>\n"},
        {"[a] www.x.org\n", "<p>[a] <a href=\"http://www.x.org\">www.x.org</a></p>\n"},
        // the character before is the text's: an escaped '*' is one, an
        // entity reference's is not
        {"x\\*www.x.org\n", "<p>x*<a href=\"http://www.x.org\">www.x.org</a></p>\n"},
        {"x&#42;www.x.org\n", "<p>x*www.x.org</p>\n"},
        // an e-mail address ends at its domain, a trailing '.' left out (example 632)
        {"a@b.cd&amp;\n", "<p><a href=\"mailto:a@b.cd\">a@b.cd</a>&amp;</p>\n"},
        {"a.b-c_d@a.b.\n", "<p><a href=\"mailto:a.b-c_d@a.b\">a.b-c_d@a.b</a>.</p>\n"},
    };
    for (const Case& c : cases) {
        EXPECT_EQ(html(c.text, g), c.html) << c.text;
        EXPECT_EQ(std::string(txt::markdown_document::parse(s(c.text), g).to_html().as_string_view()), c.html) << c.text;
    }
}

// The extended protocol autolinks, mailto: and xmpp: (GFM 0.29, 6.9,
// examples 633 to 635): the rules of an e-mail address after the protocol,
// as the section spells it, and xmpp's resource. Where cmark-gfm
// 0.29.0.gfm.14 parts from the section's examples (it links all of
// "xmpp:foo@bar.baz/txt/bin", and "txt@bin.com" alone in
// "xmpp:foo@bar.baz/txt@bin.com"), the section is kept, and so in the
// cases its text settles where cmark-gfm answers otherwise, each named
TEST(Markdown_Tests, ExtendedProtocolAutolinks) {
    auto g = like_md4c(true);
    struct Case {
        const char* text;
        const char* html;
    };
    const Case cases[] = {
        {"mailto:foo@bar.baz\n", "<p><a href=\"mailto:foo@bar.baz\">mailto:foo@bar.baz</a></p>\n"},
        {"mailto:a.b-c_d@a.b.\n", "<p><a href=\"mailto:a.b-c_d@a.b\">mailto:a.b-c_d@a.b</a>.</p>\n"},
        {"mailto:a.b-c_d@a.b/\n", "<p><a href=\"mailto:a.b-c_d@a.b\">mailto:a.b-c_d@a.b</a>/</p>\n"},
        {"mailto:a.b-c_d@a.b-\n", "<p>mailto:a.b-c_d@a.b-</p>\n"},
        {"xmpp:foo@bar.baz.\n", "<p><a href=\"xmpp:foo@bar.baz\">xmpp:foo@bar.baz</a>.</p>\n"},
        {"xmpp:foo@bar.baz/txt@bin.com\n", "<p><a href=\"xmpp:foo@bar.baz/txt@bin.com\">xmpp:foo@bar.baz/txt@bin.com</a></p>\n"},
        {"xmpp:foo@bar.baz/txt/bin\n", "<p><a href=\"xmpp:foo@bar.baz/txt\">xmpp:foo@bar.baz/txt</a>/bin</p>\n"},
        // a resource's trailing '.' is left out as the address's is (cmark-gfm alike)
        {"xmpp:a@b.cd/r.\n", "<p><a href=\"xmpp:a@b.cd/r\">xmpp:a@b.cd/r</a>.</p>\n"},
        // the protocol where no letter or digit stands before it, its name as
        // the section spells it (cmark-gfm alike); else no protocol, and the
        // address after the ':' an e-mail autolink of its own
        {"(mailto:a@b.cd)\n", "<p>(<a href=\"mailto:a@b.cd\">mailto:a@b.cd</a>)</p>\n"},
        {"[mailto:a@b.cd\n", "<p>[<a href=\"mailto:a@b.cd\">mailto:a@b.cd</a></p>\n"},
        {"a:mailto:a@b.cd\n", "<p>a:<a href=\"mailto:a@b.cd\">mailto:a@b.cd</a></p>\n"},
        {"MAILTO:a@b.cd\n", "<p>MAILTO:<a href=\"mailto:a@b.cd\">a@b.cd</a></p>\n"},
        {"amailto:a@b.cd\n", "<p>amailto:<a href=\"mailto:a@b.cd\">a@b.cd</a></p>\n"},
        // the section's text, where cmark-gfm answers otherwise: a local
        // part of one character or more (cmark-gfm links "mailto:@b.cd"); a
        // resource of letters, digits, '@' and '.' (cmark-gfm takes "-s" in);
        // a '/' without a resource is no resource (cmark-gfm makes no link)
        {"mailto:@b.cd\n", "<p>mailto:@b.cd</p>\n"},
        // the local part's characters as the section lists them: no ':'
        // (cmark-gfm links all of "mailto:mailto:a@b.cd" to that address)
        {"mailto:mailto:a@b.cd\n", "<p>mailto:<a href=\"mailto:a@b.cd\">mailto:a@b.cd</a></p>\n"},
        {"xmpp:a@b.cd/r-s\n", "<p><a href=\"xmpp:a@b.cd/r\">xmpp:a@b.cd/r</a>-s</p>\n"},
        {"xmpp:a@b.cd/\n", "<p><a href=\"xmpp:a@b.cd\">xmpp:a@b.cd</a>/</p>\n"},
    };
    for (const Case& c : cases) {
        EXPECT_EQ(html(c.text, g), c.html) << c.text;
        EXPECT_EQ(std::string(txt::markdown_document::parse(s(c.text), g).to_html().as_string_view()), c.html) << c.text;
    }
    // without the extension, none
    EXPECT_EQ(html("mailto:a@b.cd xmpp:a@b.cd\n", like_md4c(false)), "<p>mailto:a@b.cd xmpp:a@b.cd</p>\n");
}

// Where an extended autolink starts (GFM 0.29, 6.9). A www or URL one at a
// line's start, after white space or after *, _, ~ and (, the text's
// "www." in lower case (cmark-gfm alike; a scheme in any case, as cmark-gfm
// reads it; ftp:// too, which the section does not list); a URL one after
// no other character (cmark-gfm links one after any but a letter); an
// e-mail address wherever its local part begins, an address being
// "recognised within any text node" (cmark-gfm's reading of the two
// sentences), but not one right before another '@' (cmark-gfm). The domain
// by the section's sentence: segments between periods, none empty, none of
// the last two with a '_', read as far as its characters go; cmark-gfm links
// "www..x", "www.x.org_" where nothing follows the '_' (and so
// "_www.x.org_" at a paragraph's end), and "b.cd@x" in "a@b.cd@x", whose
// domain has no period, and links no e-mail address whose domain ends in a
// digit: each named here, the section kept. An escaped '_' in a domain is
// the '_' it stands for, as cmark-gfm reads it
TEST(Markdown_Tests, ExtendedAutolinkStarts) {
    auto g = like_md4c(true);
    struct Case {
        const char* text;
        const char* html;
    };
    const Case cases[] = {
        {"x/a@b.cd\n", "<p>x/<a href=\"mailto:a@b.cd\">a@b.cd</a></p>\n"},
        {"'a@b.cd'\n", "<p>'<a href=\"mailto:a@b.cd\">a@b.cd</a>'</p>\n"},
        {"[a@b.cd\n", "<p>[<a href=\"mailto:a@b.cd\">a@b.cd</a></p>\n"},
        {"a\\x@y.zz\n", "<p>a\\<a href=\"mailto:x@y.zz\">x@y.zz</a></p>\n"},
        {"*a*b@x.org\n", "<p><em>a</em><a href=\"mailto:b@x.org\">b@x.org</a></p>\n"},
        {"x&amp;a@b.cd\n", "<p>x&amp;<a href=\"mailto:a@b.cd\">a@b.cd</a></p>\n"},
        {"a@b.cd@e.f\n", "<p>a@<a href=\"mailto:b.cd@e.f\">b.cd@e.f</a></p>\n"},
        {"a@b.cd@\n", "<p>a@b.cd@</p>\n"},
        {"a@b.cd.@e.f\n", "<p><a href=\"mailto:a@b.cd\">a@b.cd</a><a href=\"mailto:.@e.f\">.@e.f</a></p>\n"},
        {"Www.x.org WWW.x.org\n", "<p>Www.x.org WWW.x.org</p>\n"},
        {"HTTP://a.b\n", "<p><a href=\"HTTP://a.b\">HTTP://a.b</a></p>\n"},
        {"www.x.org_ b\n", "<p>www.x.org_ b</p>\n"},
        {"_www.x.org_ b\n", "<p><em>www.x.org</em> b</p>\n"},
        // the section kept where cmark-gfm answers otherwise
        {"www..x\n", "<p>www..x</p>\n"},
        {"www.x.org_\n", "<p>www.x.org_</p>\n"},
        {"a _www.x.org_\n", "<p>a <em>www.x.org</em></p>\n"},
        {"a@b.cd@x\n", "<p>a@b.cd@x</p>\n"},
        // a URL one where the section's opening paragraph lets every extended
        // autolink start (cmark-gfm links one after any character but a
        // letter: "#https://a.b/c", "1https://a.b/c", "[x](/u)https://a.b/c")
        {"#https://a.b/c\n", "<p>#https://a.b/c</p>\n"},
        {"1https://a.b/c\n", "<p>1https://a.b/c</p>\n"},
        {"[x](/u)https://a.b/c\n", "<p><a href=\"/u\">x</a>https://a.b/c</p>\n"},
        {"(https://a.b/c\n", "<p>(<a href=\"https://a.b/c\">https://a.b/c</a></p>\n"},
        // ftp:// beside http:// and https://, as cmark-gfm links it and the
        // library did before (the section lists the first two alone)
        {"ftp://a.b/c\n", "<p><a href=\"ftp://a.b/c\">ftp://a.b/c</a></p>\n"},
        {"x FTP://a.b\n", "<p>x <a href=\"FTP://a.b\">FTP://a.b</a></p>\n"},
        // a URL's domain without a period, which the section asks of every
        // domain, linked as cmark-gfm links it, but for one that starts with
        // '-', which neither links; with a period, a domain of the section
        // however it starts (cmark-gfm links none after "http://-"), and
        // never one with a '_' in its last segment (cmark-gfm links
        // "http://a" of "http://a_")
        {"http://a http://a-b http://1/x\n",
         "<p><a href=\"http://a\">http://a</a> <a href=\"http://a-b\">http://a-b</a> <a href=\"http://1/x\">http://1/x</a></p>\n"},
        {"http://- http://-a http://-/x\n", "<p>http://- http://-a http://-/x</p>\n"},
        {"http://-.a\n", "<p><a href=\"http://-.a\">http://-.a</a></p>\n"},
        {"http://a_\n", "<p>http://a_</p>\n"},
        // an escaped '_' inside or right after a domain is the '_' it stands
        // for (cmark-gfm and the library before alike: no link where the
        // decoded domain holds a '_' in its last two segments); other
        // escapes end the domain, and the link goes on as written
        {"www.x.org\\_a\n", "<p>www.x.org_a</p>\n"},
        {"http://x.org\\_a\n", "<p>http://x.org_a</p>\n"},
        {"www.x\\_y.org\n", "<p>www.x_y.org</p>\n"},
        {"www.x\\_y.z.org\n", "<p><a href=\"http://www.x%5C_y.z.org\">www.x\\_y.z.org</a></p>\n"},
        {"www.x.org\\-a\n", "<p><a href=\"http://www.x.org%5C-a\">www.x.org\\-a</a></p>\n"},
        // the section kept where cmark-gfm links "www.x.org\" of "www.x.org\_"
        // at a paragraph's end, as it links "www.x.org" of "www.x.org_"
        {"www.x.org\\_\n", "<p>www.x.org_</p>\n"},
        // an e-mail domain whose last character is a digit: the section's
        // alphanumerics (md4c alike); cmark-gfm links none of these
        {"a@b.cd1\n", "<p><a href=\"mailto:a@b.cd1\">a@b.cd1</a></p>\n"},
        {";a@b.cd1\n", "<p>;<a href=\"mailto:a@b.cd1\">a@b.cd1</a></p>\n"},
        {"x/a@b.cd1\n", "<p>x/<a href=\"mailto:a@b.cd1\">a@b.cd1</a></p>\n"},
        {"[a@b.cd1\n", "<p>[<a href=\"mailto:a@b.cd1\">a@b.cd1</a></p>\n"},
        {"x mailto:a@b.cd1\n", "<p>x <a href=\"mailto:a@b.cd1\">mailto:a@b.cd1</a></p>\n"},
    };
    for (const Case& c : cases) {
        EXPECT_EQ(html(c.text, g), c.html) << c.text;
        EXPECT_EQ(std::string(txt::markdown_document::parse(s(c.text), g).to_html().as_string_view()), c.html) << c.text;
    }
}

// An extended autolink's end costs a step a character: the parentheses of a
// run of ')' counted once (each was a count over the whole link, 15.5 times
// the time at 4n on the base), and a "www." after a '_' inside a domain
// scanned before answered from that scan (each was a scan to the domain's
// end: "www.a_" over and over, 15 times the time at 4n), and a line of many
// links read once (the step after each link scanned the rest of its line
// again for the next special byte: 13.7 to 14.4 times the instructions at 4n)
TEST(Markdown_Tests, ExtendedAutolinksAreLinear) {
    struct Shape {
        const char* head;
        const char* piece;
    };
    const Shape shapes[] = {{"www.x.org/", ")"},  {"www.x.org/", "www.a_"}, {"www.x.org/", "x)"},
                            {"www.x.org/", "&a;"}, {"", "www.a.b "},        {"", "http://a.b "},
                            {"", "(www.a.b) "}};
    for (const Shape& shape : shapes) {
        SCOPED_TRACE(shape.piece);
        EXPECT_LINEAR([&shape](size_t n) {
                          std::string doc = shape.head;
                          for (size_t i = 0; i < n; ++i) {
                              doc += shape.piece;
                          }
                          return string{std::string_view(doc)};
                      },
                      [](const string& text) { return txt::markdown_to_html(text).size(); },
                      linearity::Options{.n = 1000, .max_n = size_t(1) << 18});
    }
}

// A task list item and a table after a paragraph line, as GFM 0.29 sections
// 5.3 and 4.10 read and as cmark-gfm 0.29.0.gfm.14 writes them (`cmark-gfm
// --unsafe -e table -e tasklist`, run on each document): the marker needs
// white space after it (a space or a tab, or a line end with more of the
// paragraph after it); the marker alone writes no empty paragraph; a
// delimiter row under a paragraph's last line of as many cells starts the
// table with that line, the lines before it the paragraph (4.10 is silent;
// cmark-gfm and GitHub's renderer let the table interrupt the paragraph)
TEST(Markdown_Tests, TaskItemsAndTablesAfterParagraphs) {
    auto g = like_md4c(true);
    struct Case {
        const char* text;
        const char* html;
    };
    const Case cases[] = {
        {"- [ ]\n", "<ul>\n<li>[ ]</li>\n</ul>\n"},
        {"- [ ]\n\nx\n", "<ul>\n<li>[ ]</li>\n</ul>\n<p>x</p>\n"},
        {"1. [x]\n", "<ol>\n<li>[x]</li>\n</ol>\n"},
        {"- [x]\n- [ ] a\n", "<ul>\n<li>[x]</li>\n<li><input type=\"checkbox\" disabled=\"\" /> a</li>\n</ul>\n"},
        {"- [ ] \n", "<ul>\n<li><input type=\"checkbox\" disabled=\"\" /> </li>\n</ul>\n"},
        {"- [ ]\t\n", "<ul>\n<li><input type=\"checkbox\" disabled=\"\" /> </li>\n</ul>\n"},
        // a line end, then the paragraph's text: white space before content
        // (5.3; cmark-gfm makes no task of it)
        {"- [ ]\nz\n", "<ul>\n<li><input type=\"checkbox\" disabled=\"\" /> z</li>\n</ul>\n"},
        {"-\n\n- [x] \n", "<ul>\n<li></li>\n<li><input type=\"checkbox\" checked=\"\" disabled=\"\" /> </li>\n</ul>\n"},
        {"- a\n\n- [x] \n",
         "<ul>\n<li>\n<p>a</p>\n</li>\n<li><input type=\"checkbox\" checked=\"\" disabled=\"\" /> </li>\n</ul>\n"},
        {"foo\na|b\n-|-\n", "<p>foo</p>\n<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n</table>\n"},
        {"foo\nbar\na|b\n-|-\nc|d\n",
         "<p>foo\nbar</p>\n<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n<tbody>\n<tr>\n<td>c</td>\n"
         "<td>d</td>\n</tr>\n</tbody>\n</table>\n"},
        {"foo\n|a|\n|-|\n", "<p>foo</p>\n<table>\n<thead>\n<tr>\n<th>a</th>\n</tr>\n</thead>\n</table>\n"},
        {"foo  \na|b\n-|-\n", "<p>foo</p>\n<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n</table>\n"},
        {"foo\\\na|b\n-|-\n",
         "<p>foo\\</p>\n<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n</table>\n"},
        {"foo\na|b\n   -|-\n", "<p>foo</p>\n<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n</table>\n"},
        {"> foo\n> a|b\n> -|-\n",
         "<blockquote>\n<p>foo</p>\n<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n</table>\n"
         "</blockquote>\n"},
        {"- foo\n  a|b\n  -|-\n",
         "<ul>\n<li>foo\n<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n</table>\n</li>\n</ul>\n"},
        {"foo\n[x]: /u\na|b\n-|-\n",
         "<p>foo\n[x]: /u</p>\n<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n</table>\n"},
        // a '-' and white space starts a list item, which interrupts the
        // paragraph before any table (the line reads as a delimiter row too)
        {"foo\na|b\n- |-\n", "<p>foo\na|b</p>\n<ul>\n<li>|-</li>\n</ul>\n"},
        {"a|b\n- | -\n", "<p>a|b</p>\n<ul>\n<li>| -</li>\n</ul>\n"},
        {"- x\n  a|b\n  - | -\n", "<ul>\n<li>x\na|b\n<ul>\n<li>| -</li>\n</ul>\n</li>\n</ul>\n"},
        {"foo\na|b\n-| -\n", "<p>foo</p>\n<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n</table>\n"},
        // a delimiter row whose header has another count leaves the paragraph
        // to its end without a table; a first line, under no header, and a
        // line of no delimiter row do not
        {"foo\n-|-\nbar|baz\n-|-\n", "<p>foo\n-|-\nbar|baz\n-|-</p>\n"},
        {"foo\n|-|-|\na|b\n:-|-:\n", "<p>foo\n|-|-|\na|b\n:-|-:</p>\n"},
        {"-|-\nfoo\na|b\n-|-\n",
         "<p>-|-\nfoo</p>\n<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n</table>\n"},
        {"foo\na|b|c\nd|e\n-|-\n",
         "<p>foo\na|b|c</p>\n<table>\n<thead>\n<tr>\n<th>d</th>\n<th>e</th>\n</tr>\n</thead>\n</table>\n"},
        // a header of a pipe alone holds no cell under a paragraph's line:
        // the paragraph is refused (cmark-gfm, md4c); as the paragraph's
        // only line it stays a header of one empty cell (cmark-gfm writes
        // the paragraph, md4c the table)
        {"a\n|\n|-\n", "<p>a\n|\n|-</p>\n"},
        {"foo\n|\n|-\nx\n", "<p>foo\n|\n|-\nx</p>\n"},
        {"a\n|\n|-\nb|c\n-|-\n", "<p>a\n|\n|-\nb|c\n-|-</p>\n"},
        {"a\n |\n|-|\n", "<p>a\n|\n|-|</p>\n"},
        {"a\n|  \n:-|\n", "<p>a\n|<br />\n:-|</p>\n"},
        {"a\n | \n|--:|\n", "<p>a\n|\n|--:|</p>\n"},
        {"> a\n> |\n> |:-:|\n", "<blockquote>\n<p>a\n|\n|:-:|</p>\n</blockquote>\n"},
        {"- a\n  |\n  | - |\n", "<ul>\n<li>a\n|\n| - |</li>\n</ul>\n"},
        {"|\n|-\n", "<table>\n<thead>\n<tr>\n<th></th>\n</tr>\n</thead>\n</table>\n"},
        // after the pipe a vertical tab or a form feed is white space too,
        // before it neither (cmark-gfm both)
        {"a\n|\x0b\n|-\n", "<p>a\n|\x0b\n|-</p>\n"},
        {"a\n|\x0c\n|-\n", "<p>a\n|\x0c\n|-</p>\n"},
        {"a\n\x0b|\n|-\n", "<p>a</p>\n<table>\n<thead>\n<tr>\n<th>\x0b</th>\n</tr>\n</thead>\n</table>\n"},
        // a list whose item holds a paragraph and a table without body rows
        // stays tight, no blank line standing between its blocks (CommonMark
        // 5.3); cmark-gfm makes it loose
        {"- a\n  b|c\n  -|-\n- d\n",
         "<ul>\n<li>a\n<table>\n<thead>\n<tr>\n<th>b</th>\n<th>c</th>\n</tr>\n</thead>\n</table>\n</li>\n<li>d</li>\n</ul>\n"},
        // no table: the cells disagree, or the line is a lazy one
        {"foo\na|b\n-|-|-\n", "<p>foo\na|b\n-|-|-</p>\n"},
        {"> foo\na|b\n-|-\n", "<blockquote>\n<p>foo\na|b\n-|-</p>\n</blockquote>\n"},
        // a link reference definition before the header is one (CommonMark
        // 4.7), where cmark-gfm writes it as a paragraph's text
        {"[x]: /u\na|b\n-|-\n[x]\n",
         "<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n<tbody>\n<tr>\n<td><a href=\"/u\">x</a></td>\n"
         "<td></td>\n</tr>\n</tbody>\n</table>\n"},
    };
    for (const Case& c : cases) {
        EXPECT_EQ(html(c.text, g), c.html) << c.text;
        EXPECT_EQ(std::string(txt::markdown_document::parse(s(c.text), g).to_html().as_string_view()), c.html) << c.text;
    }
    // the work stays a step a byte: each line read as a row once and as a
    // header once, a paragraph's lines never read again per delimiter row;
    // the last: a paragraph refused at its second line, every later
    // delimiter row passed over without a read
    const std::pair<const char*, const char*> pieces[] = {
        {"p\n", "a|b\n-|-|-\n"}, {"p\n", "| a |\n|-|-|\n"}, {"p\n", "x\n-|-\n"}, {"p\n-|-|-\n", "a|b\n-|-\n"}};
    for (const auto& [head, piece] : pieces) {
        SCOPED_TRACE(piece);
        EXPECT_LINEAR([head, piece](size_t n) {
                          std::string doc = head;
                          for (size_t i = 0; i < n; ++i) {
                              doc += piece;
                          }
                          return string{std::string_view(doc)};
                      },
                      [](const string& text) { return txt::markdown_to_html(text).size(); },
                      linearity::Options{.n = 1000, .max_n = size_t(1) << 17});
    }
}

// The counts a paragraph's line is tested by before a table may start equal
// the cells table_cells makes and the alignments delimiter_row reads, over
// every row of up to seven characters of the bytes that decide them
TEST(Markdown_Tests, TableRowCountsAgree) {
    namespace md = txt::detail::md;
    const char alphabet[] = {'|', '-', ':', ' ', '\t', '\\', 'a'};
    size_t rows = 0;
    std::string row;
    for (size_t len = 0; len <= 7; ++len) {
        size_t total = 1;
        for (size_t k = 0; k < len; ++k) {
            total *= std::size(alphabet);
        }
        for (size_t code = 0; code < total; ++code) {
            row.clear();
            for (size_t k = 0, c = code; k < len; ++k, c /= std::size(alphabet)) {
                row.push_back(alphabet[c % std::size(alphabet)]);
            }
            ASSERT_EQ(md::table_cell_count(row), md::table_cells(row).size()) << row;
            ASSERT_EQ(md::delimiter_columns(row), md::delimiter_row(row).size()) << row;
            ++rows;
        }
    }
    EXPECT_EQ(rows, 960800u);   // 7^0 + 7^1 + ... + 7^7
}

TEST(Markdown_Tests, SafeByDefault) {
    // raw HTML left out, as cmark leaves it
    EXPECT_EQ(html("<b>x</b>\n\n<div>\nz\n</div>\n"),
              "<p><!-- raw HTML omitted -->x<!-- raw HTML omitted --></p>\n<!-- raw HTML omitted -->\n");
    // dangerous URLs lose their destination; data: images keep theirs
    EXPECT_EQ(html("[a](javascript:alert(1)) [b](JavaScript:x) [c](vbscript:x) [d](file:///etc/passwd)\n"),
              "<p><a href=\"\">a</a> <a href=\"\">b</a> <a href=\"\">c</a> <a href=\"\">d</a></p>\n");
    EXPECT_EQ(html("![i](data:image/png;base64,AA) [t](data:text/html,x)\n"),
              "<p><img src=\"data:image/png;base64,AA\" alt=\"i\" /> <a href=\"\">t</a></p>\n");
    // with raw HTML, GitHub's tag filter
    txt::markdown_options raw{.raw_html = true};
    EXPECT_EQ(html("<b>x</b> <script>y</script>\n\n<xmp>\nz\n</xmp>\n", raw),
              "<p><b>x</b> &lt;script>y&lt;/script></p>\n&lt;xmp>\nz\n&lt;/xmp>\n");
    raw.tag_filter = false;
    EXPECT_EQ(html("<iframe src=x></iframe>\n", raw), "<iframe src=x></iframe>\n");
    // URLs percent-encoded, '&' an entity
    EXPECT_EQ(html("[a](/my%20uri?x=1&y=ą\"')\n"), "<p><a href=\"/my%20uri?x=1&amp;y=%C4%85%22%27\">a</a></p>\n");
}

TEST(Markdown_Tests, Options) {
    txt::markdown_options none{.tables = false, .strikethrough = false, .autolinks = false, .task_lists = false};
    EXPECT_EQ(html("| a |\n| - |\n\n~~x~~ www.x.org\n\n- [ ] t\n", none),
              "<p>| a |\n| - |</p>\n<p>~~x~~ www.x.org</p>\n<ul>\n<li>[ ] t</li>\n</ul>\n");
    EXPECT_EQ(html("| a |\n| - |\n\n~~x~~ www.x.org\n\n- [ ] t\n"),
              "<table>\n<thead>\n<tr>\n<th>a</th>\n</tr>\n</thead>\n</table>\n<p><del>x</del> "
              "<a href=\"http://www.x.org\">www.x.org</a></p>\n<ul>\n<li><input type=\"checkbox\" disabled=\"\" /> t</li>\n</ul>\n");
    EXPECT_EQ(html("a\nb\n", {.hard_breaks = true}), "<p>a<br />\nb</p>\n");
    EXPECT_EQ(html("- [x] done\n"), "<ul>\n<li><input type=\"checkbox\" checked=\"\" disabled=\"\" /> done</li>\n</ul>\n");
    EXPECT_EQ(html("~one~ ~~two~~ ~~~three~~~\n"), "<p><del>one</del> <del>two</del> ~~~three~~~</p>\n");
    EXPECT_EQ(html("mail me@example.com or see https://x.org/a_b.\n"),
              "<p>mail <a href=\"mailto:me@example.com\">me@example.com</a> or see "
              "<a href=\"https://x.org/a_b\">https://x.org/a_b</a>.</p>\n");
}

TEST(Markdown_Tests, Tree) {
    auto doc = txt::markdown_document::parse(s("# Title\n\n1. one\n2. *two*\n\n- [x] done\n\n"
                                               "```cpp\nint x;\n```\n\n| a | b |\n|:-|-:|\n| 1 | 2 |\n\n"
                                               "[link](/u \"T\") ![img](/i.png)\n"));
    txt::markdown_node root = doc.root();
    ASSERT_TRUE(bool(root));
    EXPECT_EQ(root.kind(), txt::markdown_kind::document);
    ASSERT_EQ(root.size(), 6u);
    EXPECT_EQ(root[0].kind(), txt::markdown_kind::heading);
    EXPECT_EQ(root[0].level(), 1);
    EXPECT_EQ(std::string(root[0].text().as_string_view()), "Title");
    txt::markdown_node list = root[1];
    EXPECT_EQ(list.kind(), txt::markdown_kind::list);
    EXPECT_TRUE(list.ordered());
    EXPECT_EQ(list.start(), 1);
    EXPECT_TRUE(list.tight());
    EXPECT_EQ(list.size(), 2u);
    EXPECT_EQ(list[1][0][0].kind(), txt::markdown_kind::emphasis);
    EXPECT_TRUE(list[1].parent() == list);
    EXPECT_FALSE(list[0].checked().has_value());
    txt::markdown_node task = root[2][0];
    ASSERT_TRUE(task.checked().has_value());
    EXPECT_TRUE(*task.checked());
    EXPECT_EQ(root[3].kind(), txt::markdown_kind::code_block);
    EXPECT_EQ(std::string(root[3].info().as_string_view()), "cpp");
    EXPECT_EQ(std::string(root[3].literal().as_string_view()), "int x;\n");
    txt::markdown_node table = root[4];
    EXPECT_EQ(table.kind(), txt::markdown_kind::table);
    ASSERT_EQ(table.size(), 2u);
    EXPECT_TRUE(table[0].header());
    EXPECT_FALSE(table[1].header());
    EXPECT_EQ(table[0][0].align(), txt::markdown_align::left);
    EXPECT_EQ(table[1][1].align(), txt::markdown_align::right);
    EXPECT_EQ(std::string(table[1][1].text().as_string_view()), "2");
    txt::markdown_node para = root[5];
    EXPECT_EQ(para[0].kind(), txt::markdown_kind::link);
    EXPECT_EQ(std::string(para[0].url().as_string_view()), "/u");
    EXPECT_EQ(std::string(para[0].title().as_string_view()), "T");
    EXPECT_EQ(para[2].kind(), txt::markdown_kind::image);
    // a subtree's HTML, and the document's with its options
    EXPECT_EQ(std::string(list.to_html().as_string_view()), "<ol>\n<li>one</li>\n<li><em>two</em></li>\n</ol>\n");
    EXPECT_EQ(std::string(doc.to_html().as_string_view()), html("# Title\n\n1. one\n2. *two*\n\n- [x] done\n\n"
                                                      "```cpp\nint x;\n```\n\n| a | b |\n|:-|-:|\n| 1 | 2 |\n\n"
                                                      "[link](/u \"T\") ![img](/i.png)\n"));
    // out of range and no node
    EXPECT_FALSE(bool(root[99]));
    EXPECT_FALSE(bool(root.parent()));
    txt::markdown_node none;
    EXPECT_FALSE(bool(none));
    EXPECT_EQ(none.size(), 0u);
    EXPECT_TRUE(none.text().empty());
    EXPECT_TRUE(none.to_html().empty());
    txt::markdown_document empty;
    EXPECT_FALSE(bool(empty.root()));
    EXPECT_TRUE(empty.to_html().empty());
}

TEST(Markdown_Tests, Text) {
    auto doc = txt::markdown_document::parse(s("a *b* `c`\nd  \ne\n"));
    EXPECT_EQ(std::string(doc.root().text().as_string_view()), "a b c\nd\ne");
    // an image's alt is its description's text
    EXPECT_EQ(html("![a *b* `c`\nd](/x)\n"), "<p><img src=\"/x\" alt=\"a b c d\" /></p>\n");
}

TEST(Markdown_Tests, Boundaries) {
    EXPECT_EQ(html(""), "");
    EXPECT_EQ(html("\n\n  \n"), "");
    // CR LF and CR end lines; NUL is U+FFFD
    EXPECT_EQ(html("a\r\nb\r\n\r\nc\rd"), "<p>a\nb</p>\n<p>c\nd</p>\n");
    EXPECT_EQ(std::string(txt::markdown_to_html(string(std::string_view("x\0y", 3))).as_string_view()), "<p>x\xEF\xBF\xBDy</p>\n");
    // invalid UTF-8 passes through
    EXPECT_EQ(html("\xFF\xC3\n"), "<p>\xFF\xC3</p>\n");
    // deep documents: nothing recurses, nothing is quadratic in the depth
    std::string quotes(20000, '>'), list, emph, brackets;
    quotes += " a\n";
    for (int i = 0; i < 20000; ++i) {
        list += "- ";
        emph += "*a ";
        brackets += "[";
    }
    list += "x\n";
    emph += std::string(20000, '*');
    brackets += std::string(20000, ']');
    for (const std::string& doc : {quotes, list, emph, brackets}) {
        string text{std::string_view(doc)};
        EXPECT_FALSE(txt::markdown_to_html(text).empty());
        EXPECT_TRUE(bool(txt::markdown_document::parse(text).root()));
    }
    // and not quadratic in the depth: counted as growth, each shape at a
    // depth and four times it (the four documents above against 10 s of
    // the wall clock before, which told nothing on a fast machine and
    // failed nothing on a slow one)
    auto deep = [](int kind) {
        return [kind](size_t n) {
            std::string doc;
            if (kind == 0) {
                doc = std::string(n, '>') + " a\n";
            } else {
                for (size_t i = 0; i < n; ++i) {
                    doc += kind == 1 ? "- " : kind == 2 ? "*a " : "[";
                }
                doc += kind == 1 ? std::string("x\n") : std::string(n, kind == 2 ? '*' : ']');
            }
            return string{std::string_view(doc)};
        };
    };
    for (int kind = 0; kind < 4; ++kind) {
        SCOPED_TRACE(kind);
        EXPECT_LINEAR(deep(kind), [](const string& text) { return txt::markdown_to_html(text).size(); },
                      linearity::Options{.n = 1000, .max_n = size_t(1) << 18});
    }
}
