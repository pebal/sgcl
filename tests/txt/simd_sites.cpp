//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The txt sites that scan sixteen bytes a step (src/core/detail/text_simd.h)
// over texts long enough to reach the blocks: a special byte at every place
// from 0 to 70 (around the blocks of 16 and 64 bytes and the tail that
// rereads the last sixteen), between plain runs. The vectors of each
// format are short and never leave the byte loop. The expected outputs
// are each format's rule for one special in plain text (CommonMark §2.4 and
// §6, the HTML serialization algorithm, Go's html/template escapers); the
// tab writer is checked against itself fed a byte at a time (the byte loop).
#include <tests/types.h>

#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace {
    string s(std::string_view t) {
        return string(t.data(), t.size());
    }

    std::string str(const string& t) {
        return std::string(t.as_string_view());
    }
}

TEST(TxtSimdSites_Tests, MarkdownPlainRunsAndEscapes) {
    struct Special {
        const char* in;
        const char* out;
    };
    // a special between letters and digits: no emphasis, no tag, no entity
    const Special specials[] = {
        {"&", "&amp;"}, {"<", "&lt;"}, {">", "&gt;"}, {"\"", "&quot;"}, {"_", "_"}, {"!", "!"},
        {"[", "["},     {"]", "]"},    {"\\", "\\"}, {"*", "*"},
    };
    for (size_t k = 0; k <= 70; ++k) {
        for (const Special& sp : specials) {
            std::string md = std::string(k + 1, 'a') + sp.in + std::string(40, '1');
            std::string want = "<p>" + std::string(k + 1, 'a') + sp.out + std::string(40, '1') + "</p>\n";
            ASSERT_EQ(str(txt::markdown_to_html(s(md))), want) << k << " " << sp.in;
        }
        // an emphasis and a code span after a long run
        std::string md = std::string(k + 1, 'a') + " *x* `c&d` " + std::string(k, 'b') + "z";
        std::string want = "<p>" + std::string(k + 1, 'a') + " <em>x</em> <code>c&amp;d</code> " + std::string(k, 'b') + "z</p>\n";
        ASSERT_EQ(str(txt::markdown_to_html(s(md))), want) << k;
    }
}

TEST(TxtSimdSites_Tests, MarkdownLinesOfEveryLength) {
    std::mt19937 rng(5);
    for (int round = 0; round < 300; ++round) {
        bool crlf = round % 3 == 0;
        size_t count = 1 + rng() % 8;
        std::string md, want = "<p>";
        for (size_t i = 0; i < count; ++i) {
            std::string line(1 + rng() % 150, 'w');
            md += line;
            want += line;
            if (i + 1 < count) {
                md += crlf ? "\r\n" : "\n";
                want += "\n";
            }
        }
        want += "</p>\n";
        ASSERT_EQ(str(txt::markdown_to_html(s(md))), want) << round;
        // a blank line between two paragraphs
        std::string two = md + (crlf ? "\r\n\r\n" : "\n\n") + "end";
        ASSERT_EQ(str(txt::markdown_to_html(s(two))), want + "<p>end</p>\n") << round;
    }
}

TEST(TxtSimdSites_Tests, HtmlTextAndAttributesAtEveryPlace) {
    struct Special {
        const char* source;
        const char* serialized;
    };
    // a character reference or a byte in text, and how the serialization writes it back
    const Special text[] = {
        {"&amp;", "&amp;"}, {"&lt;", "&lt;"}, {"&gt;", "&gt;"}, {"\"", "\""}, {"&nbsp;", "&nbsp;"}, {"\xC2\xA0", "&nbsp;"},
        {"  \n ", "  \n "}, {"\xC3\xB3", "\xC3\xB3"},
    };
    for (size_t k = 0; k <= 70; ++k) {
        std::string a(k + 1, 'a'), b(40, 'b');
        for (const Special& sp : text) {
            auto d = txt::html_document::parse(s("<p>" + a + sp.source + b + "</p>"));
            ASSERT_EQ(str(d.body().inner_html()), "<p>" + a + sp.serialized + b + "</p>") << k << " " << sp.source;
            auto t = txt::html_document::parse(s("<textarea>" + a + sp.source + b + "</textarea>"));
            ASSERT_EQ(str(t.body().inner_html()), "<textarea>" + a + sp.serialized + b + "</textarea>") << k << " " << sp.source;
        }
        // attribute values in both quotes, a quote and & inside
        auto d = txt::html_document::parse(s("<p title=\"" + a + "&amp;'" + b + "\" lang='" + a + "\"&lt;" + b + "'></p>"));
        ASSERT_EQ(str(d.body().inner_html()), "<p title=\"" + a + "&amp;'" + b + "\" lang=\"" + a + "&quot;&lt;" + b + "\"></p>") << k;
    }
}

TEST(TxtSimdSites_Tests, HtmlStencilEscapesAtEveryPlace) {
    struct Special {
        const char* value;
        const char* text;      // in text (Go's htmlEscaper)
        const char* unquoted;  // in an unquoted attribute value (Go's htmlNospaceEscaper)
    };
    const Special specials[] = {
        {"<", "&lt;", "&lt;"}, {">", "&gt;", "&gt;"}, {"&", "&amp;", "&amp;"}, {"\"", "&#34;", "&#34;"},
        {"'", "&#39;", "&#39;"}, {"+", "&#43;", "&#43;"}, {" ", " ", "&#32;"}, {"=", "=", "&#61;"},
        {"`", "`", "&#96;"}, {"\t", "\t", "&#9;"},
    };
    auto t = txt::html_stencil::parse(s("<b>{{ v }}</b><p title={{ v }}>"));
    ASSERT_TRUE(t.has_value());
    for (size_t k = 0; k <= 70; ++k) {
        std::string a(k + 1, 'a'), b(40, 'b');
        for (const Special& sp : specials) {
            txt::object d{{"v", s(a + sp.value + b)}};
            std::string want = "<b>" + a + sp.text + b + "</b><p title=" + a + sp.unquoted + b + ">";
            ASSERT_EQ(str(t->render(d)), want) << k << " " << sp.value;
        }
    }
}

TEST(TxtSimdSites_Tests, TabWriterWholeAsByteByByte) {
    std::mt19937 rng(9);
    for (int round = 0; round < 300; ++round) {
        std::string text;
        size_t lines = 1 + rng() % 6;
        for (size_t l = 0; l < lines; ++l) {
            size_t cells = 1 + rng() % 4;
            for (size_t c = 0; c < cells; ++c) {
                std::string cell(rng() % 90, 'c');
                if (!cell.empty() && rng() % 3 == 0) {
                    cell[rng() % cell.size()] = "<&>"[rng() % 3];
                }
                text += cell;
                text += c + 1 < cells ? '\t' : '\n';
            }
        }
        for (bool html : {false, true}) {
            txt::tab_options o{.min_width = 2, .padding = 1, .filter_html = html};
            txt::tab_writer whole(o), bytes(o);
            std::string a = str(whole.write(s(text))) + str(whole.flush());
            std::string b;
            for (char c : text) {
                b += str(bytes.write(s(std::string_view(&c, 1))));
            }
            b += str(bytes.flush());
            ASSERT_EQ(a, b) << round << " " << html;
        }
    }
}

TEST(TxtSimdSites_Tests, DiffLongLines) {
    std::mt19937 rng(3);
    auto text = [&](size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += std::string(rng() % 150, char('a' + rng() % 3));
            t += '\n';
        }
        if (!t.empty() && rng() % 3 == 0) {
            t.pop_back();
        }
        return t;
    };
    for (int round = 0; round < 200; ++round) {
        std::string a = text(rng() % 20), b = round % 3 == 0 ? text(rng() % 20) : a;
        if (round % 3 && !b.empty()) {
            b.insert(rng() % b.size(), "x\n");
        }
        auto edits = txt::diff_lines(s(a), s(b));
        size_t pa = 0, pb = 0;
        std::string rebuilt;
        for (const auto& e : edits) {
            ASSERT_EQ(e.old_begin, pa);
            ASSERT_EQ(e.new_begin, pb);
            // every edit begins at a line, or at the end of a text whose last line has no line feed
            ASSERT_TRUE(e.old_begin == 0 || e.old_begin == a.size() || a[e.old_begin - 1] == '\n') << round << " " << e.old_begin;
            ASSERT_TRUE(e.new_begin == 0 || e.new_begin == b.size() || b[e.new_begin - 1] == '\n') << round << " " << e.new_begin;
            if (e.kind != txt::diff_kind::remove) {
                rebuilt += b.substr(e.new_begin, e.new_end - e.new_begin);
            }
            pa = e.old_end;
            pb = e.new_end;
        }
        ASSERT_EQ(rebuilt, b) << round;
        ASSERT_EQ(pa, a.size());
        if (a != b) {
            auto patch = txt::unified_diff(s(a), s(b));
            auto back = txt::apply_patch(s(a), patch, {.fuzz = 0});
            ASSERT_TRUE(back.has_value()) << round;
            ASSERT_EQ(str(*back), b) << round;
        }
    }
}
