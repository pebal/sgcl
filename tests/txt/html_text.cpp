//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::html_to_text (DESIGN 615): the words of each page against macOS's
// textutil (tools/html_text_oracle.py, tests/txt/html_text_tests.h), and the
// layout — which no oracle shares — derived by hand from html_text.h's
// contract, each expected text with its rule.
#include <tests/types.h>
#include <tests/txt/html_text_tests.h>

#include <sgcl/txt/html_text.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {
    std::string text_of(const char* html, const txt::html_text_options& o = {}) {
        return std::string(txt::html_to_text(string(html), o).as_string_view());
    }

    // The words of a text: parted by spaces, line feeds and no-break spaces
    // (a no-break space is kept as it is, which textutil's text and the
    // oracle's split read as a space); a heading's underline or #'s, a
    // quote's marker and a list item's ("*", "3.") are layout, not words
    // (the oracle drops textutil's list markers alike)
    bool layout(const std::string& w) {
        if (w.find_first_not_of("=->#*") == std::string::npos) {
            return true;
        }
        size_t digits = w.find_first_not_of("0123456789");
        return digits > 0 && digits != std::string::npos && digits + 1 == w.size() && w.back() == '.';
    }

    std::vector<std::string> words(std::string_view in) {
        std::string spaced;
        for (size_t i = 0; i < in.size(); ++i) {
            if (in.substr(i, 2) == "\xC2\xA0") {
                spaced.push_back(' ');
                ++i;
            } else {
                spaced.push_back(in[i]);
            }
        }
        std::string_view s = spaced;
        std::vector<std::string> out;
        size_t i = 0;
        while (i < s.size()) {
            while (i < s.size() && (s[i] == ' ' || s[i] == '\n')) {
                ++i;
            }
            size_t j = i;
            while (j < s.size() && s[j] != ' ' && s[j] != '\n') {
                ++j;
            }
            if (j > i) {
                std::string w(s.substr(i, j - i));
                if (!layout(w)) {
                    out.push_back(w);
                }
            }
            i = j;
        }
        return out;
    }
}

TEST(HtmlText, WordsAsTextutilReadsThem) {
    for (const auto& c : oracle::TextutilWords) {
        std::string ours = text_of(c.html, {.width = 0, .links = txt::link_style::text_only});
        EXPECT_EQ(words(ours), words(c.words)) << c.html << "\n" << ours;
    }
}

TEST(HtmlText, Paragraphs) {
    // blocks parted by one empty line, white space collapsed, one line feed at the end
    EXPECT_EQ(text_of("<p>a  b\n c</p><div>d</div>"), "a b c\n\nd\n");
    EXPECT_EQ(text_of(""), "\n");
    EXPECT_EQ(text_of("<p>   </p><!-- x -->"), "\n");
    EXPECT_EQ(text_of("plain"), "plain\n");
    EXPECT_EQ(text_of("<p>a<br>b<br><br>c</p>"), "a\nb\n\nc\n");
    EXPECT_EQ(text_of("a<hr>b"), "a\n\n----\n\nb\n");
}

// The words and the white space between them go sixteen bytes at a time
// (c1-g2-fix2): runs of every length from 1 to 80, each run of white space
// one space
TEST(HtmlText, LongRunsAtEveryLength) {
    const std::string ws = " \t\r\n\f";
    for (size_t k = 1; k <= 80; ++k) {
        std::string w;
        for (size_t m = 0; m < k; ++m) {
            w += ws[m % ws.size()];
        }
        const std::string word(k, 'w');
        const std::string html = "<p>" + w + word + w + "v" + w + word + "é" + w + "</p>";
        EXPECT_EQ(text_of(html.c_str(), {.width = 0}), word + " v " + word + "é\n") << k;
    }
}

TEST(HtmlText, Headings) {
    // h1 and h2 underlined to the heading's columns (Markdown's setext), h3
    // to h6 after #s; a CJK heading's underline counts two a character
    EXPECT_EQ(text_of("<h1>Title</h1><h2>Sub</h2><h3>Three</h3><h6>Six</h6>"),
              "Title\n=====\n\nSub\n---\n\n### Three\n\n###### Six\n");
    EXPECT_EQ(text_of("<h1>日本</h1>"), "日本\n====\n");
    EXPECT_EQ(text_of("<h2>a<br>b</h2>"), "a b\n---\n");
    EXPECT_EQ(text_of("<h1> </h1>x"), "x\n");
}

TEST(HtmlText, Lists) {
    EXPECT_EQ(text_of("<p>x</p><ul><li>a</li><li>b<ul><li>c</li></ul></li></ul><p>y</p>"),
              "x\n\n* a\n* b\n  * c\n\ny\n");
    EXPECT_EQ(text_of("<ol><li>a<li>b</ol>"), "1. a\n2. b\n");
    EXPECT_EQ(text_of("<ol start=9><li>a<li>b</ol>"), "9. a\n10. b\n");
    EXPECT_EQ(text_of("<ol reversed><li>a<li>b<li>c</ol>"), "3. a\n2. b\n1. c\n");
    EXPECT_EQ(text_of("<ol reversed start=10><li>a<li>b</ol>"), "10. a\n9. b\n");
    EXPECT_EQ(text_of("<ol><li>a<li value=7>b<li>c</ol>"), "1. a\n7. b\n8. c\n");
    // an item's second paragraph under its marker
    EXPECT_EQ(text_of("<ul><li><p>one</p><p>two</p></li></ul>"), "* one\n  two\n");
    EXPECT_EQ(text_of("<dl><dt>Term</dt><dd>Means</dd></dl>"), "Term\n  Means\n");
}

// An ol's start and an li's value are read by HTML's rules for parsing
// integers (leading white space, a sign, digits, anything after) into a
// reflected long: outside the 32-bit range, or no integer, the attribute
// is ignored. The numbers count in 64 bits from there: 2147483647 and the
// next item 2147483648, never an overflow (start=2^63-1 then a second item
// was signed overflow, -2^63 written)
TEST(HtmlText, ListNumbersAtTheirBounds) {
    EXPECT_EQ(text_of("<ol start=9223372036854775807><li>a<li>b</ol>"), "1. a\n2. b\n");
    EXPECT_EQ(text_of("<ol start=2147483647><li>a<li>b</ol>"), "2147483647. a\n2147483648. b\n");
    EXPECT_EQ(text_of("<ol start=2147483648><li>a</ol>"), "1. a\n");
    EXPECT_EQ(text_of("<ol reversed start=-2147483648><li>a<li>b</ol>"), "-2147483648. a\n-2147483649. b\n");
    EXPECT_EQ(text_of("<ol start=-2147483649><li>a</ol>"), "1. a\n");
    EXPECT_EQ(text_of("<ol start=\" +5x\"><li>a</ol>"), "5. a\n");
    EXPECT_EQ(text_of("<ol start=x5><li>a</ol>"), "1. a\n");
    EXPECT_EQ(text_of("<ol><li value=-9223372036854775808>a<li value=7>b</ol>"), "1. a\n7. b\n");
}

TEST(HtmlText, Quotes) {
    EXPECT_EQ(text_of("<p>a</p><blockquote><p>b</p><p>c</p><blockquote>d</blockquote></blockquote>"),
              "a\n\n> b\n>\n> c\n>\n> > d\n");
}

TEST(HtmlText, PreIsKeptAndNeverWrapped) {
    EXPECT_EQ(text_of("<pre>  a   b\n\n   c  d e f g h i j k</pre>", {.width = 5}), "  a   b\n\n   c  d e f g h i j k\n");
    EXPECT_EQ(text_of("<pre>\nx</pre>"), "x\n");   // the line feed after <pre> is the parser's to drop
}

TEST(HtmlText, Wrapping) {
    EXPECT_EQ(text_of("<p>one two three four five six</p>", {.width = 10}), "one two\nthree four\nfive six\n");
    // 0: no wrapping
    EXPECT_EQ(text_of("<p>one two three four five six</p>", {.width = 0}), "one two three four five six\n");
    // a word wider than the line stays whole on a line of its own
    EXPECT_EQ(text_of("<p>a abcdefghijkl b</p>", {.width = 5}), "a\nabcdefghijkl\nb\n");
    // by columns: an ideograph is two, so five to a line of ten (UAX #14
    // breaks between ideographs)
    EXPECT_EQ(text_of("<p>日本語日本語日本語</p>", {.width = 10}), "日本語日本\n語日本語\n");
    // the prefix counts: two columns of "> " out of eight
    EXPECT_EQ(text_of("<blockquote>aaa bbb ccc</blockquote>", {.width = 8}), "> aaa\n> bbb\n> ccc\n");
}

TEST(HtmlText, Tables) {
    // aligned by align_tabs, two spaces between columns, no space at a line's end
    EXPECT_EQ(text_of("<table><tr><th>Name</th><th>Qty</th></tr><tr><td>kiwi fruit</td><td>12</td></tr></table>"),
              "Name        Qty\nkiwi fruit  12\n");
    // a cell's text on one line, its blocks parted by spaces
    EXPECT_EQ(text_of("<table><tr><td><p>a</p><p>b</p></td><td>c<br>d</td></tr></table>"), "a b  c d\n");
    // a table in a cell: its text in the cell
    EXPECT_EQ(text_of("<table><tr><td><table><tr><td>x</td><td>y</td></tr></table></td><td>z</td></tr></table>"),
              "x y  z\n");
    EXPECT_EQ(text_of("<p>a</p><table><tr><td>1</td></tr></table><p>b</p>"), "a\n\n1\n\nb\n");
    EXPECT_EQ(text_of("<table></table>"), "\n");
}

TEST(HtmlText, AWideTableIsWrittenARowALine) {
    // 300 columns: past 256, each row a line, its cells parted by two spaces
    std::string html = "<table><tr>";
    std::string want;
    for (int i : range(300)) {
        html += "<td>" + std::to_string(i) + "</td>";
        want += (i ? "  " : "") + std::to_string(i);
    }
    html += "</tr><tr><td>x</td></tr></table>";
    want += "\nx\n";
    EXPECT_EQ(text_of(html.c_str()), want);
    // a cell past 4 KiB: the same
    std::string big(5000, 'q');
    EXPECT_EQ(text_of(("<table><tr><td>" + big + "</td><td>z</td></tr><tr><td>a</td></tr></table>").c_str()),
              big + "  z\na\n");
}

TEST(HtmlText, Links) {
    const char* page = R"(<p><a href="https://a.org/x">first</a>, <a href="https://b.org/">second</a> and <a href="https://a.org/x">again</a>.</p>)";
    EXPECT_EQ(text_of(page), "first [1], second [2] and again [1].\n\n[1] https://a.org/x\n[2] https://b.org/\n");
    EXPECT_EQ(text_of(page, {.links = txt::link_style::inline_url}),
              "first <https://a.org/x>, second <https://b.org/> and again <https://a.org/x>.\n");
    EXPECT_EQ(text_of(page, {.links = txt::link_style::text_only}), "first, second and again.\n");
    // no note for a link whose text is its URL, an anchor, a script, no href
    EXPECT_EQ(text_of(R"x(<a href="https://x.y/">https://x.y/</a> <a href="mailto:a@b.c">a@b.c</a> <a href="#top">top</a> <a href="JavaScript:void(0)">js</a> <a>none</a>)x"),
              "https://x.y/ a@b.c top js none\n");
    // a link with no text: the note alone
    EXPECT_EQ(text_of(R"(<p>x <a href="/u"><img src=i></a></p>)"), "x [1]\n\n[1] /u\n");
}

TEST(HtmlText, Images) {
    EXPECT_EQ(text_of(R"(<p>a <img alt="a cat" src=c> b <img src=d></p>)"), "a [a cat] b\n");
    EXPECT_EQ(text_of(R"(<p>a <img alt="a cat" src=c> b</p>)", {.images = false}), "a b\n");
}

TEST(HtmlText, WhatIsLeftOut) {
    EXPECT_EQ(text_of("<head><title>T</title><style>s{}</style></head><body>a<script>x</script><template>t</template>"
                      "<noscript>n</noscript><select><option>o</select><p hidden>h</p><p aria-hidden=\"TRUE\">h</p>"
                      "<p aria-hidden=\"false\">b</p></body>"),
              "a\n\nb\n");
}

TEST(HtmlText, OfAParsedDocument) {
    auto doc = txt::html_document::parse(string("<p>x</p>"));
    EXPECT_EQ(txt::html_to_text(doc), "x\n");
    EXPECT_EQ(txt::html_to_text(txt::html_document()), "\n");
}

TEST(HtmlText, MaxOutputCutsAtAGrapheme) {
    // "…\n" is four bytes: twelve bytes of room keep eight of the text
    EXPECT_EQ(text_of("<p>abcdefghijklmnop</p>", {.max_output = 12}), "abcdefgh\xE2\x80\xA6\n");
    // a family emoji (25 bytes of one grapheme) is never cut inside
    std::string family = "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7\xE2\x80\x8D\xF0\x9F\x91\xA6";
    std::string got = text_of(("<p>ab" + family + "cd</p>").c_str(), {.max_output = 20});
    EXPECT_EQ(got, "ab\xE2\x80\xA6\n");
    EXPECT_TRUE(utf8::valid(got));
    EXPECT_EQ(text_of("<p>abc</p>", {.max_output = 4}), "abc\n");   // fits: as it is
    EXPECT_EQ(text_of("<p>abcd</p>", {.max_output = 0}), "\xE2\x80\xA6\n");
}

// A document nested a hundred thousand deep: the parser keeps the depth it
// builds within its limit, and the walk has no recursion of its own (DESIGN
// 545), so a small stack takes it
TEST(HtmlText, DeepNestingOnASmallStack) {
    std::string html;
    for (int i = 0; i < 100000; ++i) {
        html += "<div><blockquote>";
    }
    html += "deep";
    small_stack::on_stack([&] {
        string t = txt::html_to_text(string(html), {.width = 0});
        EXPECT_NE(t.as_string_view().find("deep"), std::string_view::npos);
        EXPECT_TRUE(t.as_string_view().size() <= (size_t(16) << 20));
    }, size_t(128) << 10);
}

// The work is linear in the page when terms nest: a <dt> opened n times
// (each through a <section>, which a dt may hold) and n paragraphs inside
// them. A dt's prefix is empty, but each was pushed and each line went over
// all of them: 84 / 168 / 336 KB took 0.12 / 0.48 / 1.9 s. Counted here
// (instructions, linearity.h); the text is the paragraphs' x's, a line each
TEST(HtmlText, NestedTermsAreLinear) {
    auto gen = [](size_t n) {
        std::string s = "<dl>";
        for (size_t k = 0; k < n; ++k) {
            s += "<dt><section>";
        }
        for (size_t k = 0; k < n; ++k) {
            s += "<p>x</p>";
        }
        return string(s);
    };
    EXPECT_LINEAR(gen, [](const string& html) { return txt::html_to_text(html).size(); },
                  linearity::Options{.n = 500, .max_n = size_t(1) << 14, .repeats = 3});
    EXPECT_EQ(text_of(std::string(gen(3).as_string_view()).c_str()), "x\nx\nx\n");
}

// A line with no text writes the prefixes it is in without their trailing
// spaces: a definition's "  " nested n deep (each dd through a <section>,
// where a dd does not close the one before) and n blank lines of a <pre>
// in it wrote 2n spaces a line and took them back. The rests of the open
// prefixes are one buffer, each prefix its end and where it ends without
// spaces, so a blank line costs what it writes: counted here
// (instructions, linearity.h), linear in n
TEST(HtmlText, BlankLinesInDeepDefinitionsAreLinear) {
    auto gen = [](size_t n) {
        std::string s = "<dl>";
        for (size_t k = 0; k < n; ++k) {
            s += "<dd><section>";
        }
        s += "<pre>" + std::string(n, '\n') + "x</pre>";
        return string(s);
    };
    EXPECT_LINEAR(gen, [](const string& html) { return txt::html_to_text(html, {.width = 0}).size(); },
                  linearity::Options{.n = 500, .max_n = size_t(1) << 14, .repeats = 3});
    // three deep: two blank lines (the parser drops the line feed right
    // after <pre>, so three are two) with no spaces, and x under six
    EXPECT_EQ(text_of(std::string(gen(3).as_string_view()).c_str()), "\n\n      x\n");
}

// A text cut at max_output costs about twice max_output at its peak, all of
// it managed since the text is written straight into the string returned
// (DESIGN 1028): the text's rooms (doubled as it grows, but never past
// max_output and 4 KiB, and straight there once a doubling passes half of
// it), each room before the last given back as the next is taken, and the
// last room the string returned, no copy; the grapheme of the cut is looked
// for in the text itself. The engine's page counter keeps a room given back
// counted until its pages are taken again, so the managed peak it shows
// holds every room: at most twice the last (a doubling series), measured
// 2.05 times the growth of max_output below. Nothing of the text is plain
// memory any more (before: a std::string room of up to 1.5 times
// max_output, and the managed copy for the result; the process's RSS over
// one call at 1 MiB, Release: 3.6 MB before, 2.6 MB now). A page of 1 000
// quotes nested and paragraphs inside, its lines 2 000 bytes of "> " each,
// cut at 256 KiB and at 1 MiB, the document parsed before: the peaks'
// growth between the two over the growth of max_output, each kind its own:
// the unmanaged a tenth (the walk's own is the same in both), the managed
// 2 and a tenth (the engine's pages and the walk's own are the same in
// both and leave the difference). Managed is counted in Debug; Release
// skips
TEST(HtmlText, ACutTextPeaksNearTwiceMaxOutput) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "the string returned is managed: counted in Debug builds only";
    }
    std::string html;
    for (int i = 0; i < 1000; ++i) {
        html += "<blockquote>";
    }
    for (int i = 0; i < 1000; ++i) {
        html += "<p>x</p>";
    }
    auto doc = txt::html_document::parse(string(html));
    auto peak = [&](size_t most) {
        memory_meter m;
        string text = txt::html_to_text(doc, {.width = 0, .max_output = most});
        m.stop();
        EXPECT_LE(text.size(), most);
        return std::pair<double, double>(double(m.unmanaged().peak_bytes), double(m.managed().peak_bytes));
    };
    const size_t small = size_t(1) << 18, large = size_t(1) << 20;
    peak(large);   // the engine's first pages of each size, once
    const auto a = peak(small), b = peak(large);
    const double grown = double(large - small);
    std::printf("[ ACutTextPeaksNearTwiceMaxOutput ] unmanaged %.0f at 256 KiB, %.0f at 1 MiB; managed %.0f at 256 KiB, %.0f at 1 MiB\n",
                a.first, b.first, a.second, b.second);
    EXPECT_LE(b.first - a.first, 0.1 * grown) << "unmanaged: " << a.first << " at 256 KiB, " << b.first << " at 1 MiB";
    EXPECT_LE(b.second - a.second, 2.1 * grown) << "managed: " << a.second << " at 256 KiB, " << b.second << " at 1 MiB";
}

// A link of 24 bytes with a URL of its own: its nodes (the a, its
// attribute, its text, the space after: about 300 a node, 900), its note
// (the URL in a vector doubled as it grows: 48; the map from the URL to
// its number, a node and its bucket: 80), its text twice ("x [n]" in the
// paragraph and the note's line "[n] /u…": 30, in the text's room and the
// string returned: 90), about 1 120, bounded at 1 408. Allocated: the
// frame's copy of the URL, the numbers written: about 1 700, bounded at
// 2 048. Measured (Debug): 1 175 peak, 1 731 allocated. Managed: Debug
TEST(HtmlText, BytesALink) {
    auto gen = [](size_t n) {
        std::string s;
        for (size_t k = 0; k < n; ++k) {
            s += "<a href=/u" + std::to_string(1000000 + k) + ">x</a> ";
        }
        return string(s);
    };
    auto f = [](const string& html) { return txt::html_to_text(html); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 1408, .allocated_per_unit = 2048});
}

// A row of 36 bytes, two cells: its nodes (the tr, two td and their texts:
// about 300 a node, 1 500), the row gathered (a vector of two strings,
// grown 1 then 2: 72, in the rows' vector doubled: 48), the aligned text
// three times (the tab-separated cells, the aligned lines, the text's room
// and the string returned: about 70), about 1 700; the aligning's own
// rooms on top at its peak: bounded at 2 816. Allocated: about 2 700,
// bounded at 3 840. Measured (Debug): 2 247 peak, 3 085 allocated
// (between 1 000 and 4 000 rows, the doublings' steps make it 4.5 times,
// within the 6 of linear). Managed: Debug
TEST(HtmlText, BytesARow) {
    auto gen = [](size_t n) {
        std::string s = "<table>";
        for (size_t k = 0; k < n; ++k) {
            s += "<tr><td>a" + std::to_string(1000000 + k) + "</td><td>b</td></tr>";
        }
        return string(s + "</table>");
    };
    auto f = [](const string& html) { return txt::html_to_text(html); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 2816, .allocated_per_unit = 3840});
}

// A level of quotes, 12 bytes: its node (about 300), its frame of the walk
// (about 56 in a managed vector doubled: 112), its prefix (48 in a vector
// doubled: 96, and 2 bytes of the rests' buffer), the line's "> " in the
// text's room and the string returned (6): about 520, bounded at 576.
// Allocated: the doublings' old rooms, about 700, bounded at 896.
// Measured (Debug): 463 peak, 699 allocated. Managed: Debug
TEST(HtmlText, BytesALevel) {
    auto gen = [](size_t n) {
        std::string s;
        for (size_t k = 0; k < n; ++k) {
            s += "<blockquote>";
        }
        return string(s + "<p>x</p>");
    };
    auto f = [](const string& html) { return txt::html_to_text(html); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 576, .allocated_per_unit = 896});
}

// The text grows with the page: a paragraph of 64 bytes a unit is the
// parsed nodes (the p and its text: txt::html's own, about 300 bytes a
// node, 600), its text twice (the text's room, up to twice it: 120, and
// the string returned: 60), about 780, bounded at 1 024. Allocated and
// dropped: the paragraph's copy and the wrapping's lines (two, a string
// each, and their vector: about 250), about 1 030, bounded at 1 536.
// Measured (Debug): 855 peak, 1 290 allocated. Managed: counted in Debug;
// Release skips
TEST(HtmlText, BytesAParagraph) {
    auto gen = [](size_t n) {
        std::string s;
        for (size_t k = 0; k < n; ++k) {
            s += "<p>Some words of a paragraph that a wrap at 78 cuts once.</p>";
        }
        return string(s);
    };
    auto f = [](const string& html) { return txt::html_to_text(html); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 1024, .allocated_per_unit = 1536});
}
