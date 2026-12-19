//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The recursions of txt the rules lint's G2 listed (package 1212, DESIGN 545,
// 546, 549), each bounded by a constant of the format, the module or the
// library's own data whatever the input, at its deepest on a thread of
// exactly 128 KB (tests/common/small_stack.h): the decompositions of the
// Unicode tables, the CSS matcher at MaxChain, the HTML tree builder's
// insertion modes, MessageFormat at 64 levels, the values of a template at
// 64 levels, the number speller over every locale's rules, and the
// transliterator's patterns, outputs and sets at 64 levels. The plural rule's
// reading and the regex compile, a descent of calls a level before, are
// loops now: their deepest pattern on the same thread. The regex parse, the
// stencil's walks of a value, the speller and the CSS match look at the
// stack left at each level (DESIGN 1622, 1625): their depth tests tell an
// optimized build, which holds every level, from one whose frames do not
// fit and is cut by the net (the CSS match: by its throw), and a test of each places a deep input near
// the end of the stack in every build. Each case carries plain data back
// from the small thread (pitfall 11).
#include <sgcl/core/expected.h>
#include <sgcl/txt/catalog.h>
#include <sgcl/txt/css.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/html.h>
#include <sgcl/txt/html_stencil.h>
#include <sgcl/txt/message_format.h>
#include <sgcl/txt/normalize.h>
#include <sgcl/txt/regex.h>
#include <sgcl/txt/regex_set.h>
#include <sgcl/txt/spell.h>
#include <sgcl/txt/spell/all.h>
#include <sgcl/txt/stencil.h>
#include <sgcl/txt/transliterate.h>
#include <tests/common/small_stack.h>
#include <tests/common/stack_left.h>
#include <tests/types.h>

#include <cstdint>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace {
    constexpr size_t Small = 128 * 1024;

    // Built optimized and without a sanitizer: where the depth tests'
    // levels fit 128 KB (the reason the tests of the net tell builds apart
    // as Avro.SmallStackRecursiveTypes does)
#if defined(NDEBUG)
    constexpr bool Optimized = small_stack::SanitizerFactor == 1;
#else
    constexpr bool Optimized = false;
#endif

    // Whether `cut` is the text `whole` cut by a net of the stack left
    // (DESIGN 1625) where a value is written: the same text up to a place,
    // there one of `marks` (what the writer puts past its depth) in place of
    // the rest of that level, then the end of `whole` from where only
    // `closers` stand (each level open above the place closed). Never the
    // whole text itself
    bool cut_form(const std::string& cut, const std::string& whole, std::initializer_list<std::string_view> marks,
                  std::string_view closers) {
        if (cut == whole) {
            return false;
        }
        for (std::string_view mark : marks) {
            for (size_t i = 0; i + mark.size() <= cut.size() && i <= whole.size(); ++i) {
                if (cut.compare(0, i, whole, 0, i) != 0) {
                    break;
                }
                if (cut.compare(i, mark.size(), mark) != 0) {
                    continue;
                }
                const size_t rest = cut.size() - i - mark.size();
                if (rest > whole.size() - i || cut.compare(i + mark.size(), rest, whole, whole.size() - rest, rest) != 0) {
                    continue;
                }
                if (cut.find_first_not_of(closers, i + mark.size()) == std::string::npos) {
                    return true;
                }
            }
        }
        return false;
    }

    std::string rep(const std::string& s, size_t n) {
        std::string o;
        for (size_t i = 0; i < n; ++i) {
            o += s;
        }
        return o;
    }

    std::string utf8_of(char32_t c) {
        std::string o;
        if (c < 0x80) {
            o += char(c);
        } else if (c < 0x800) {
            o += char(0xC0 | (c >> 6));
            o += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            o += char(0xE0 | (c >> 12));
            o += char(0x80 | ((c >> 6) & 0x3F));
            o += char(0x80 | (c & 0x3F));
        } else {
            o += char(0xF0 | (c >> 18));
            o += char(0x80 | ((c >> 12) & 0x3F));
            o += char(0x80 | ((c >> 6) & 0x3F));
            o += char(0x80 | (c & 0x3F));
        }
        return o;
    }
}

// ---------------------------------------------------------------- normalize.h

namespace {
    namespace td = sgcl::txt::detail;

    // The levels decompose_into goes down for c: one for a code point it
    // writes as it is (or a Hangul syllable, taken apart by arithmetic), one
    // more than the deepest of the code points its decomposition holds
    template<bool Compatibility>
    int decomposition_levels(char32_t c, std::vector<int>& known) {
        if (known[c]) {
            return known[c];
        }
        int levels = 1;
        const bool canonical = td::in_set(c, td::normalize_tables::HasCanonical);
        if (!td::is_hangul_syllable(c) && (canonical || (Compatibility && td::in_set(c, td::normalize_tables::HasCompat)))) {
            auto d = canonical ? td::decomposition_of(c, td::normalize_tables::CanonicalDecomposition)
                               : td::decomposition_of(c, td::normalize_tables::CompatDecomposition);
            if (d) {
                int most = 0;
                for (size_t i = 0; i < d.size; ++i) {
                    char32_t x = d.units[i];
                    if (x >= 0xD800 && x < 0xDC00 && i + 1 < d.size) {
                        x = 0x10000 + ((x - 0xD800) << 10) + (d.units[i + 1] - 0xDC00);
                        ++i;
                    }
                    most = std::max(most, decomposition_levels<Compatibility>(x, known));
                }
                levels = 1 + most;
            }
        }
        known[c] = levels;
        return levels;
    }
}

// decompose_into follows a decomposition to the bottom by a call a level:
// how deep is the tables' own (UnicodeData.txt's mappings, each code point
// mapped once), whatever the text. Over every code point: chains of at most
// 4 levels, canonical and compatible alike (the mark at the call says so).
// Python's unicodedata (17.0.0; the tables are 16.0.0), followed the same
// way, gives 4 for both, first at U+1F82 (1F82, 1F02, 1F00, 03B1). The
// deepest code point of each normalized on 128 KB to what the main thread
// gives
TEST(TxtRecursionRows, DecompositionChainsOfTheTables) {
    std::vector<int> canonical(0x110000), compatible(0x110000);
    int deepest_canonical = 0, deepest_compatible = 0;
    char32_t at_canonical = 0, at_compatible = 0;
    for (char32_t c = 0; c < 0x110000; ++c) {
        if (c >= 0xD800 && c < 0xE000) {
            continue;
        }
        if (int n = decomposition_levels<false>(c, canonical); n > deepest_canonical) {
            deepest_canonical = n;
            at_canonical = c;
        }
        if (int n = decomposition_levels<true>(c, compatible); n > deepest_compatible) {
            deepest_compatible = n;
            at_compatible = c;
        }
    }
    EXPECT_EQ(deepest_canonical, 4) << std::hex << uint32_t(at_canonical);
    EXPECT_EQ(deepest_compatible, 4) << std::hex << uint32_t(at_compatible);
    EXPECT_EQ(uint32_t(at_canonical), 0x1F82u);
    const std::string a = utf8_of(at_canonical), b = utf8_of(at_compatible);
    const std::string nfd_main(txt::normalize(string(a), txt::nfd).as_string_view());
    const std::string nfkd_main(txt::normalize(string(b), txt::nfkd).as_string_view());
    std::string nfd_small, nfkd_small;
    small_stack::on_stack([&] {
        nfd_small = std::string(txt::normalize(string(a), txt::nfd).as_string_view());
        nfkd_small = std::string(txt::normalize(string(b), txt::nfkd).as_string_view());
    }, Small);
    EXPECT_EQ(nfd_small, nfd_main);
    EXPECT_EQ(nfkd_small, nfkd_main);
    EXPECT_NE(nfd_main, a);
    EXPECT_NE(nfkd_main, b);
}

// ---------------------------------------------------------------- html_tree.cpp

// The insertion modes hand a token to one another by calls (13.2.6.4's
// "process the token using the rules for"), and the seven rows each go two
// levels: the mode handed to takes that token itself. A text built to make
// them call each other most — head and body tokens in the wrong modes,
// templates opened in tables, rows, selects and foreign content, image and
// br tokens rewritten, and the end of the file inside 5 000 templates (each
// given again by run(), not by a call) — parsed on 128 KB, its text the same
// as on the main thread
TEST(TxtRecursionRows, HtmlTreeOnASmallStack) {
    const std::vector<std::string> docs = {
        rep("<template>", 5000) + "x",
        rep("<template><tr>", 2000) + "x",
        rep("<table><template><td>", 1000) + "x",
        rep("<select><template><option>", 1000) + "x",
        rep("<head><body><template><script></script><frameset>", 1000) + "x",
        rep("<html><body><title>t</title><style></style><meta><template></template></template>", 1000),
        rep("<image></br><b><i><a>", 1000) + "<p>x</p>",
        rep("<svg><foreignObject><math><mi><template>", 1000) + "x",
        rep("<div>", 5000) + "x",
        // the longest hand-overs of one token, five modes: the <td> through
        // select in table, caption, table, table body and row; the <caption>
        // through select in table, cell, row, table body and table
        rep("<table><caption><select><td>", 1000) + "x",
        rep("<table><td><select><caption>", 1000) + "x",
        rep("<table><tr><td><select><td>", 1000) + "x",
        rep("<table>x<td>", 1000) + "x",
    };
    std::vector<std::string> on_main, on_small;
    for (const std::string& d : docs) {
        on_main.push_back(std::string(txt::html_document::parse(d).root().text().as_string_view()));
    }
    small_stack::on_stack([&] {
        for (const std::string& d : docs) {
            on_small.push_back(std::string(txt::html_document::parse(d).root().text().as_string_view()));
        }
    }, Small);
    EXPECT_EQ(on_small, on_main);
}

// ---------------------------------------------------------------- message_format_state.h

// A message nested 64 levels (MaxDepth) through select and plural is written
// whole on 128 KB (MessageWriter::write, a loop over the cases open since
// package 1212: a call a level took 70 KB at 64 in Release); 65 are refused
// by the reader. A # in a plural's own case stands for that plural's number,
// taken up again where a case inside it ends, four plurals deep past the two
// numbers the writer keeps on its frame
TEST(TxtRecursionRows, MessageFormatNestedOnASmallStack) {
    const txt::locale en(string("en"));
    const string select = string(rep("{a, select, other {", 64) + "x" + rep("}}", 64));
    const string plural = string(rep("{n, plural, other {", 64) + "#" + rep("}}", 64));
    std::string got_select, got_plural;
    bool refused_select = false, refused_plural = false;
    small_stack::on_stack([&] {
        auto s = txt::message_format::parse(select, en);
        auto p = txt::message_format::parse(plural, en);
        if (s && p) {
            got_select = std::string(s->format(txt::object{{"a", "q"}}).as_string_view());
            got_plural = std::string(p->format(txt::object{{"n", 5}}).as_string_view());
        }
        refused_select = !txt::message_format::parse(string(rep("{a, select, other {", 65) + "x" + rep("}}", 65)), en);
        refused_plural = !txt::message_format::parse(string(rep("{n, plural, other {", 65) + "#" + rep("}}", 65)), en);
    }, Small);
    EXPECT_EQ(got_select, "x");
    EXPECT_EQ(got_plural, "5");
    EXPECT_TRUE(refused_select);
    EXPECT_TRUE(refused_plural);
    // a # belongs to the nearest plural, not to a select inside it (format.md;
    // MessageFormat_Tests' "# # 2"): here each stands in a plural's own case,
    // the outer one's again after a select that holds a plural of its own
    auto mixed = txt::message_format::parse(
        string("{n, plural, other {# {a, select, other {{m, plural, other {#}} #}} #}}"), en);
    ASSERT_TRUE(mixed);
    EXPECT_EQ(mixed->format(txt::object{{"n", 5}, {"a", "q"}, {"m", 7}}), string("5 7 # 5"));
    auto four = txt::message_format::parse(
        string("{a, plural, other {#{b, plural, other {#{c, plural, other {#{d, plural, other {#}}#}}#}}#}}"), en);
    ASSERT_TRUE(four);
    EXPECT_EQ(four->format(txt::object{{"a", 1}, {"b", 2}, {"c", 3}, {"d", 4}}), string("1234321"));
}

// ---------------------------------------------------------------- stencil.cpp, html_stencil.cpp

namespace {
    // A type of the program that holds itself: its depth is the data's
    struct chain_node {
        sgcl::vector<chain_node> kids;

        void describe(sgcl::field_list& f) {
            f.add("kids", kids);
        }
    };
}

namespace {
    // A chain of n records, each the only element of the one above's list
    chain_node chain_of(int n) {
        chain_node root;
        chain_node* at = &root;
        for (int i = 0; i < n; ++i) {
            at->kids.push_back(chain_node{});
            at = &at->kids[0];
        }
        return root;
    }

    // A list nested n deep
    txt::value lists_of(int n) {
        txt::value v = txt::list{};
        for (int i = 0; i < n; ++i) {
            v = txt::list{v};
        }
        return v;
    }

    // What the writers put past their depth, in the debug form of the
    // elements of a list or a mapping: the walk of a program's value a null,
    // written "", value::write "..."; in JSON (html_stencil's script) null.
    // What closes the levels open above: lists and mappings
    constexpr std::initializer_list<std::string_view> TextMarks = {"\"\"", "\"...\""};
    constexpr std::string_view TextClosers = "]}";
}

// A value of the program is made a value of the template a level a call
// (viewed), cut at 64 levels: a chain of 100 records, two levels each (a
// record, its list), rendered on 128 KB as on the main thread. A list
// nested 100 deep written as text and as JSON in a script (json_value),
// ValueStep cutting both at MaxValueDepth (64), on 128 KB too. A level of
// the walk takes about 0.4 KB of the stack optimized and 1.8 KB without
// optimisation, the writer's 0.35 and 1.4 KB, so without optimisation the
// 64 levels ran off the end of the 128 KB (the walk: SIGBUS, the full tests
// of 2026-12-07). Under the net of the stack left (DESIGN 1625) such a build
// cuts each text where the stack runs short, as past the 64 levels, and the
// test tells the two by the build (Optimized): an optimized build without a
// sanitizer that cuts fails it, any other build sees each text whole or so
// cut, nothing else
TEST(TxtRecursionRows, StencilValuesOnASmallStack) {
    const chain_node root = chain_of(100);
    const txt::value deep = lists_of(100);
    auto text = txt::stencil::parse(string("{{ . }}"));
    auto script = txt::html_stencil::parse(string("<script>var x = {{ . }};</script>"));
    ASSERT_TRUE(text && script);
    const std::string viewed_main(text->render(root, sgcl::mapper_view<chain_node>()).as_string_view());
    const std::string text_main(text->render(deep).as_string_view());
    const std::string json_main(script->render(deep).as_string_view());
    std::string viewed_small, text_small, json_small;
    small_stack::on_stack([&] {
        viewed_small = std::string(text->render(root, sgcl::mapper_view<chain_node>()).as_string_view());
        text_small = std::string(text->render(deep).as_string_view());
        json_small = std::string(script->render(deep).as_string_view());
    }, Small);
    // cut: 64 lists open, the 65th null in JSON
    EXPECT_NE(json_main.find(rep("[", 64) + "null" + rep("]", 64)), std::string::npos) << json_main;
    EXPECT_EQ(json_main.find(rep("[", 65)), std::string::npos);
    const std::string json_head = "<script>var x = ", json_tail = ";</script>";
    ASSERT_EQ(json_main.substr(0, json_head.size()), json_head);
    ASSERT_GT(json_main.size(), json_head.size() + json_tail.size());
    auto json_of = [&](const std::string& page) {
        return page.size() >= json_head.size() + json_tail.size() && page.compare(0, json_head.size(), json_head) == 0 &&
                       page.compare(page.size() - json_tail.size(), json_tail.size(), json_tail) == 0
                   ? page.substr(json_head.size(), page.size() - json_head.size() - json_tail.size())
                   : page;
    };
    int cut = 0;
    if (Optimized) {
        EXPECT_EQ(viewed_small, viewed_main);
        EXPECT_EQ(text_small, text_main);
        EXPECT_EQ(json_small, json_main);
    } else {
        EXPECT_TRUE(viewed_small == viewed_main || cut_form(viewed_small, viewed_main, TextMarks, TextClosers)) << viewed_small;
        EXPECT_TRUE(text_small == text_main || cut_form(text_small, text_main, TextMarks, TextClosers)) << text_small;
        EXPECT_TRUE(json_small == json_main || cut_form(json_of(json_small), json_of(json_main), {"null"}, TextClosers)) << json_small;
        cut = (viewed_small != viewed_main) + (text_small != text_main) + (json_small != json_main);
    }
    std::printf("STENCIL-SMALL 128 KB: %d of 3 texts cut by the net (viewed %zu of %zu bytes, text %zu of %zu, JSON %zu of %zu)\n", cut,
                viewed_small.size(), viewed_main.size(), text_small.size(), text_main.size(), json_small.size(), json_main.size());
}

// The nets of the stencil in every build (DESIGN 1625): on a thread whose
// stack is nearly used up, placed above the library's reserve by the least
// margin at which the shallow value of each form is written whole and 1 KB
// more (stack_left.h; a margin each: a level of JSON takes about 100 B
// optimized, so its 64 levels, 6 KB, may fit twice the margin, the
// placement of the other tests of a net), a program's value 100 records deep, a
// list 100 deep as text and as JSON are each cut there as past their 64
// levels (the walk's null, the writer's "..." and null), while the shallow
// ones are written as on the main thread. Before 1625 neither walk looked
// at the stack left and each ran off the end of the stack there (SIGBUS)
TEST(TxtRecursionRows, StencilValuesNearTheEndOfTheStack) {
    const chain_node shallow_root = chain_of(2), deep_root = chain_of(100);
    const txt::value shallow = lists_of(2), deep = lists_of(100);
    auto text = txt::stencil::parse(string("{{ . }}"));
    auto script = txt::html_stencil::parse(string("<script>var x = {{ . }};</script>"));
    ASSERT_TRUE(text && script);
    // the three forms: 0 the walk of a program's value, 1 a value as text,
    // 2 a value as JSON in a script; each written shallow or deep
    auto write = [&](int k, bool deeply) {
        if (k == 0) {
            return std::string(text->render(deeply ? deep_root : shallow_root, sgcl::mapper_view<chain_node>()).as_string_view());
        }
        if (k == 1) {
            return std::string(text->render(deeply ? deep : shallow).as_string_view());
        }
        return std::string(script->render(deeply ? deep : shallow).as_string_view());
    };
    constexpr int Forms = 3;
    std::string shallow_main[Forms], deep_main[Forms];
    for (int k = 0; k < Forms; ++k) {
        shallow_main[k] = write(k, false);
        deep_main[k] = write(k, true);
    }
    size_t least[Forms] = {};
    int done = 0;
    std::string deep_small[Forms], shallow_small[Forms];
    small_stack::on_stack([&] {
        for (int k = 0; k < Forms; ++k) {
            least[k] = stack_left_test::least_margin([&] { return write(k, false) == shallow_main[k]; });
            if (least[k] == 0) {
                return;
            }
            stack_left_test::at_left(sgcl::detail::StackReserve + least[k] + 1024, [&] {
                deep_small[k] = write(k, true);
                shallow_small[k] = write(k, false);
                ++done;
            });
        }
    }, Small);
    for (int k = 0; k < Forms; ++k) {
        ASSERT_NE(least[k], 0u) << k;
    }
    std::printf("stencil net: shallow values written %zu, %zu, %zu B above the reserve of %zu B; deep ones placed 1 KB above that: %zu, %zu, %zu "
                "of %zu, %zu, %zu bytes\n",
                least[0], least[1], least[2], sgcl::detail::StackReserve, deep_small[0].size(), deep_small[1].size(), deep_small[2].size(),
                deep_main[0].size(), deep_main[1].size(), deep_main[2].size());
    EXPECT_EQ(done, Forms);
    EXPECT_TRUE(cut_form(deep_small[0], deep_main[0], TextMarks, TextClosers)) << deep_small[0];
    EXPECT_TRUE(cut_form(deep_small[1], deep_main[1], TextMarks, TextClosers)) << deep_small[1];
    const std::string head = "<script>var x = ", tail = ";</script>";
    ASSERT_GT(deep_small[2].size(), head.size() + tail.size());
    EXPECT_TRUE(cut_form(deep_small[2].substr(head.size(), deep_small[2].size() - head.size() - tail.size()),
                         deep_main[2].substr(head.size(), deep_main[2].size() - head.size() - tail.size()), {"null"}, TextClosers))
        << deep_small[2];
    for (int k = 0; k < Forms; ++k) {
        EXPECT_EQ(shallow_small[k], shallow_main[k]) << k;
    }
}

namespace {
    // Whether `cut` is `whole`, a text of nested lists, with some of its
    // lists written as the mark past a level ("..."): the same characters,
    // a mark standing for a whole list of `whole` (its brackets and all
    // inside). A text cut in its middle is not
    bool lists_with_marks(const std::string& cut, const std::string& whole) {
        constexpr std::string_view Mark = "\"...\"";
        size_t i = 0, j = 0;
        while (i < cut.size() && j < whole.size()) {
            if (cut.compare(i, Mark.size(), Mark) == 0 && whole[j] == '[') {
                long open = 0;
                do {
                    open += whole[j] == '[' ? 1 : whole[j] == ']' ? -1 : 0;
                    ++j;
                } while (open > 0 && j < whole.size());
                i += Mark.size();
                continue;
            }
            if (cut[i] != whole[j]) {
                return false;
            }
            ++i;
            ++j;
        }
        return i == cut.size() && j == whole.size();
    }

    // f below `pad` more bytes of this frame: a finer step than at_left's
    SGCL_NOINLINE void below_pad(size_t pad, const std::function<void()>& f) {
        char* p = static_cast<char*>(__builtin_alloca(pad + 16));
        p[0] = 1;
        stack_left_test::escaped_frame = p;
        f();
        stack_left_test::escaped_frame = p;
    }
}

// The writers that write a long text twice, the first pass counting it in
// the call's frame and the second writing it into the string a call deeper
// (txt::format with a literal and with a run-time pattern,
// value::to_string), where the net of the stack (DESIGN 1625) cuts a level
// by where its frame lies: a value of 80 empty lists ([] is shorter than
// the mark "...") at the bottom of a chain of 6, 12 or 20 single lists,
// written at every 128 bytes from the reserve to 48 KB above it, each under
// 0 to 120 more bytes in steps of 8. Every result is one pass's whole text:
// the value with some lists written as the mark, never a text cut in its
// middle; format_to, one pass, the same. At aa5036f10 (round 0 of 1625) a
// second pass that cut a level the first had not kept only the first pass's
// count of its longer text: brackets left open (the review of round 0: 51
// to 52 of 6160 placements from to_string, 35 to 48 from format without
// optimisation, 15 to 23 from format optimized)
TEST(TxtRecursionRows, StencilTwoPassWritersNearTheEndOfTheStack) {
    for (int chain : {6, 12, 20}) {
        vector<txt::value> leaves;
        for (int i = 0; i < 80; ++i) {
            leaves.push_back(txt::list{});
        }
        txt::value v = txt::list(leaves);
        for (int i = 0; i < chain; ++i) {
            v = txt::list{v};
        }
        const std::string whole(v.to_string().as_string_view());
        ASSERT_GT(whole.size(), 256u);   // past the first pass's room: written twice
        ASSERT_EQ(std::string(txt::format("{}", v).as_string_view()), whole);
        std::vector<char> room(size_t(1) << 16);   // past any of its texts: a mark is longer than a list it stands for
        int runs = 0, marked = 0, bad[4] = {};
        small_stack::on_stack([&] {
            for (size_t m = 0; m <= 48 * 1024; m += 128) {
                stack_left_test::at_left(sgcl::detail::StackReserve + m, [&] {
                    for (size_t pad = 0; pad < 128; pad += 8) {
                        below_pad(pad, [&] {
                            const std::string a(v.to_string().as_string_view());
                            const std::string b(txt::format("{}", v).as_string_view());
                            const auto r = txt::format(txt::runtime(string("{}")), v);
                            const std::string c = r ? std::string(r->as_string_view()) : std::string();
                            const size_t n = txt::format_to(span<char>(room.data(), room.size()), "{}", v);
                            const std::string d(room.data(), std::min(n, room.size()));
                            ++runs;
                            marked += a != whole;
                            bad[0] += !lists_with_marks(a, whole);
                            bad[1] += !lists_with_marks(b, whole);
                            bad[2] += !lists_with_marks(c, whole);
                            bad[3] += n > room.size() || !lists_with_marks(d, whole);
                        });
                    }
                });
            }
        }, Small);
        std::printf("two-pass writers, chain %d: %d placements, %d with marks; not one pass's whole text: to_string %d, "
                    "format %d, format runtime %d, format_to %d\n",
                    chain, runs, marked, bad[0], bad[1], bad[2], bad[3]);
        EXPECT_EQ(runs, 385 * 16);
        EXPECT_EQ(bad[0], 0) << chain;
        EXPECT_EQ(bad[1], 0) << chain;
        EXPECT_EQ(bad[2], 0) << chain;
        EXPECT_EQ(bad[3], 0) << chain;
    }
}

// ---------------------------------------------------------------- spell.cpp

namespace {
    // A byte of a number in digits as the speller's cut writes one: an ASCII
    // digit, a sign, a decimal or grouping mark, or a byte of U+00A0 or
    // U+202F (format_number's group separators)
    bool digit_byte(char c) {
        return uint8_t(c - '0') <= 9 || c == '-' || c == ',' || c == '.' || c == '\'' || uint8_t(c) == 0xC2 || uint8_t(c) == 0xA0 ||
               uint8_t(c) == 0xE2 || uint8_t(c) == 0x80 || uint8_t(c) == 0xAF;
    }

    // Whether `cut` is the words `whole` cut by the speller's net of the
    // stack left (DESIGN 1625): a level's part written as its number in
    // digits, as past its 64 levels ("a loop in the rules: digits"), what
    // the levels above write around it as in `whole`; the net may cut
    // several branches. So each run of digits in `cut` (at least one ASCII
    // digit among the bytes of a number) stands for any part of `whole`, the
    // rest of `cut` is `whole`'s text, and `cut` is not `whole`
    bool spelled_cut(const std::string& cut, const std::string& whole) {
        if (cut == whole) {
            return false;
        }
        std::vector<int> pattern;   // a byte, or -1: a run of digits
        for (size_t i = 0; i < cut.size();) {
            size_t j = i;
            bool digit = false;
            while (j < cut.size() && digit_byte(cut[j])) {
                digit = digit || uint8_t(cut[j] - '0') <= 9;
                ++j;
            }
            if (digit) {
                pattern.push_back(-1);
                i = j;
            } else {
                pattern.push_back(uint8_t(cut[i]));
                ++i;
            }
        }
        // a wildcard match, each run any text (the greedy walk back to the
        // last run is exact for runs alone)
        size_t p = 0, w = 0, star = SIZE_MAX, from = 0;
        while (w < whole.size()) {
            if (p < pattern.size() && pattern[p] == int(uint8_t(whole[w]))) {
                ++p;
                ++w;
            } else if (p < pattern.size() && pattern[p] == -1) {
                star = p++;
                from = w;
            } else if (star != SIZE_MAX) {
                p = star + 1;
                w = ++from;
            } else {
                return false;
            }
        }
        while (p < pattern.size() && pattern[p] == -1) {
            ++p;
        }
        return p == pattern.size();
    }

    const char* const SpellTags[] = {"af", "ak", "am", "ar", "az", "be", "bg", "bs", "ca", "ccp", "chr", "cs", "cy", "da", "de-CH", "de",
                                     "ee", "el", "en-001", "en-IN", "en", "eo", "es-419", "es", "et", "fa-AF", "fa", "ff", "fi", "fil",
                                     "fo", "fr-BE", "fr-CH", "fr", "ga", "he", "hi", "hr", "hu", "hy", "id", "is", "it", "ja", "ka", "kk",
                                     "kl", "km", "ko", "ky", "lb", "lo", "lrc", "lt", "lv", "mk", "ms", "mt", "my", "nb", "ne", "nl", "nn",
                                     "no", "pl", "pt-PT", "pt", "qu", "ro", "ru", "se", "sk", "sl", "sq", "sr-Latn", "sr", "su", "sv", "sw",
                                     "ta", "th", "tr", "uk", "vec", "vi", "yue-Hans", "yue", "zh-Hant", "zh"};
}

// The rules of the speller are the library's (CLDR's), so how deep apply,
// substitute, integer and real go is a constant of that data: every rule
// set of every locale, over numbers at both ends of their range, on 128 KB.
// The deepest go 24 levels, but Maltese's numbering-year loops to the 64
// levels after which a number is written in digits (999999999999999999),
// a level of three frames taking about 0.5 KB of the stack optimized and
// 2.1 KB without optimisation: such a build ran off the end of the 128 KB
// (SIGBUS, the full tests of 2026-12-07). Under the net of the stack left
// (DESIGN 1625) such a build writes the rest of a level in digits where the
// stack runs short, as past the 64 levels, and the test tells the two by
// the build (Optimized): an optimized build without a sanitizer must give
// the main thread's words, any other each of them or so cut, nothing else
TEST(TxtRecursionRows, SpellEveryLocaleOnASmallStack) {
    const int64_t ints[] = {0, 1, -1, 21, 101, 1234567, INT64_MAX, INT64_MIN, INT64_MIN + 1, 999999999999999999LL, -1000000000000LL};
    const double reals[] = {0.0, -0.0, 0.5, -0.25, 3.14159, 1e18, -1e18, 1e300, -1e300, 123456.789, 1.0 / 3};
    auto spell_all = [&](std::vector<std::string>& out) {
        for (const char* tag : SpellTags) {
            const txt::locale l{string(tag)};
            for (const string& set : txt::spell_rule_sets(l)) {
                txt::spell_options o;
                o.rule_set = set;
                for (int64_t n : ints) {
                    out.push_back(std::string(txt::spell_out(n, l, o).as_string_view()));
                }
                for (double x : reals) {
                    out.push_back(std::string(txt::spell_out(x, l, o).as_string_view()));
                }
            }
        }
    };
    std::vector<std::string> on_main, on_small;
    spell_all(on_main);
    small_stack::on_stack([&] { spell_all(on_small); }, Small);
    EXPECT_GT(on_main.size(), 1000u);
    ASSERT_EQ(on_small.size(), on_main.size());
    size_t cut = 0;
    for (size_t i = 0; i < on_main.size(); ++i) {
        if (Optimized) {
            EXPECT_EQ(on_small[i], on_main[i]) << i;
        } else {
            EXPECT_TRUE(on_small[i] == on_main[i] || spelled_cut(on_small[i], on_main[i])) << i << ": " << on_small[i] << " / " << on_main[i];
        }
        cut += on_small[i] != on_main[i];
    }
    std::printf("SPELL-SMALL 128 KB: %zu of %zu numbers cut by the net\n", cut, on_main.size());
}

// The speller's net in every build (DESIGN 1625): on a thread whose stack
// is nearly used up, placed above the library's reserve by twice the least
// margin at which a shallow number is spelled whole (stack_left.h), the
// numbers whose rules go deepest (Maltese's numbering-year loop to its 64
// levels, an integer and a real) are written in digits from the level the
// stack runs short at, while the shallow ones are spelled as on the main
// thread. Before 1625 the speller ran off the end of the stack there
// (SIGBUS)
TEST(TxtRecursionRows, SpellNearTheEndOfTheStack) {
    const txt::locale mt{string("mt")}, en{string("en")};
    txt::spell_options year;
    year.rule_set = string("spellout-numbering-year");
    auto deep = [&](int k) {
        return std::string(k == 0 ? txt::spell_out(int64_t(999999999999999999LL), mt, year).as_string_view()
                                  : txt::spell_out(1e18 - 1e3, mt, year).as_string_view());
    };
    auto shallow = [&](int k) {
        return std::string(k == 0 ? txt::spell_out(21, en).as_string_view() : txt::spell_out(1.5, en).as_string_view());
    };
    const std::string deep_main[2] = {deep(0), deep(1)};
    const std::string shallow_main[2] = {shallow(0), shallow(1)};
    size_t least = 0;
    int done = 0;
    std::string deep_small[2], shallow_small[2];
    small_stack::on_stack([&] {
        least = stack_left_test::least_margin([&] { return shallow(0) == shallow_main[0] && shallow(1) == shallow_main[1]; });
        if (least == 0) {
            return;
        }
        stack_left_test::at_left(sgcl::detail::StackReserve + 2 * least, [&] {
            for (int k = 0; k < 2; ++k) {
                deep_small[k] = deep(k);
                shallow_small[k] = shallow(k);
            }
            ++done;
        });
    }, Small);
    ASSERT_NE(least, 0u);
    std::printf("spell net: shallow numbers spelled %zu B above the reserve of %zu B; the deepest placed %zu B above it\n", least,
                sgcl::detail::StackReserve, 2 * least);
    EXPECT_EQ(done, 1);
    for (int k = 0; k < 2; ++k) {
        EXPECT_TRUE(spelled_cut(deep_small[k], deep_main[k])) << k << ": " << deep_small[k] << " / " << deep_main[k];
        EXPECT_EQ(shallow_small[k], shallow_main[k]) << k;
    }
}

// ---------------------------------------------------------------- catalog.cpp

// The plural rule read by a loop over two stacks (DESIGN 1212): 200
// parentheses, MaxDepth, took 184 KB of the stack as a descent of eight
// calls a level, past this thread; one more is refused, as before
TEST(TxtRecursionRows, PluralRuleOf200ParenthesesOnASmallStack) {
    auto po = [](size_t n) {
        std::string t = "msgid \"\"\nmsgstr \"\"\n\"Content-Type: text/plain; charset=UTF-8\\n\"\n\"Plural-Forms: nplurals=2; plural=";
        t += rep("(", n) + "n!=1" + rep(")", n);
        t += ";\\n\"\n\nmsgid \"one\"\nmsgid_plural \"many\"\nmsgstr[0] \"jeden\"\nmsgstr[1] \"wiele\"\n";
        return string(t);
    };
    const string deepest = po(200), past = po(201);
    int read = -1, refused = -1;
    uint32_t one = 9, five = 9;
    small_stack::on_stack([&] {
        auto c = txt::catalog::parse_po(deepest);
        read = c ? 1 : 0;
        if (c) {
            one = c->plural_index(1);
            five = c->plural_index(5);
        }
        refused = txt::catalog::parse_po(past) ? 0 : 1;
    }, Small);
    EXPECT_EQ(read, 1);
    EXPECT_EQ(one, 0u);
    EXPECT_EQ(five, 1u);
    EXPECT_EQ(refused, 1);
}

// ---------------------------------------------------------------- regex_program.h, regex_ast.h

namespace {
    // The ways a pattern of the depth tests ends on a thread: compiled and
    // matched as Python's re.fullmatch answers, refused by the net of the
    // stack left (regex_ast.h, regex_stack_low; DESIGN 1622) with its
    // message, or anything else (a wrong answer, another refusal)
    enum Ended : int {
        not_run = 0,
        matched,
        netted,
        other,
    };

    bool netted_message(const txt::regex_error& e) {
        return e.message().as_string_view().find("deeper than the thread's stack holds") != std::string_view::npos;
    }
}

// The compile's three walks over the tree (the program, the anchor, the
// required run) on explicit stacks (DESIGN 1212), and the parse's descent
// (regex_ast.h) under the net of the stack left (DESIGN 1622): 200 levels,
// MaxRegexDepth, compiled and matched on 128 KB as on the main thread where
// the build is optimized and has no sanitizer, the parse taking about 110 KB
// there and the walks about 2 KB. A level of the parse took 1.6 KB without
// optimisation and about 4.3 KB under ASan before DESIGN 1622, so such a
// build ran off the end of the 128 KB (81 levels without optimisation:
// SIGBUS, the full tests of 2026-12-07); it takes about 420 B without
// optimisation now (150 levels compile on 128 KB with assertions, the
// reserve 64 KB), and there each pattern is either compiled and matched as on
// the main thread or refused by the net with its message, nothing else. The
// test tells the two by the build (Optimized above): an optimized build
// without a sanitizer that refuses fails it
TEST(TxtRecursionRows, RegexOf200LevelsOnASmallStack) {
    std::string groups = rep("(", 200) + "a" + rep(")", 200);
    std::string alternates = "a";
    std::string counted = "a";
    for (int i = 0; i < 200; ++i) {
        alternates = "(?:x" + alternates + "|y)+";
        counted = "(?:b" + counted + "){1}";
    }
    const std::string anchored = rep("(?:", 200) + "^a" + rep(")", 200) + "b";
    // whether each text matches whole, as Python's re.fullmatch answers: the
    // alternations take an x a level before the a (200 of them), or a y
    constexpr int Cases = 6;
    const std::string texts[Cases] = {"a", rep("x", 200) + "a", "y", "xxay", rep("b", 200) + "a", "ab"};
    const std::string patterns[Cases] = {groups, alternates, alternates, alternates, counted, anchored};
    const bool python[Cases] = {true, true, true, false, true, true};
    bool main_side[Cases] = {};
    int small_side[Cases] = {};
    for (int k = 0; k < Cases; ++k) {
        auto r = txt::regex::compile(string(patterns[k]));
        ASSERT_TRUE(r) << k;
        main_side[k] = r->full_match(texts[k]);
    }
    small_stack::on_stack([&] {
        for (int k = 0; k < Cases; ++k) {
            auto r = txt::regex::compile(string(patterns[k]));
            if (r) {
                small_side[k] = r->full_match(texts[k]) == python[k] ? matched : other;
            } else {
                small_side[k] = netted_message(r.error()) ? netted : other;
            }
        }
    }, Small);
    // the deepest nesting of groups the thread compiles, for the page's
    // figure (compile.md, Limits): 200 where the build fits
    size_t deepest = 0;
    small_stack::on_stack([&] {
        size_t lo = 0, hi = 200;
        while (lo < hi) {
            const size_t mid = (lo + hi + 1) / 2;
            if (txt::regex::compile(string(rep("(", mid) + "a" + rep(")", mid)))) {
                lo = mid;
            } else {
                hi = mid - 1;
            }
        }
        deepest = lo;
    }, Small);
    int netted_count = 0;
    for (int k = 0; k < Cases; ++k) {
        EXPECT_EQ(main_side[k], python[k]) << k;
        if (Optimized) {
            EXPECT_EQ(small_side[k], matched) << k;
        } else {
            EXPECT_TRUE(small_side[k] == matched || small_side[k] == netted) << k << ": " << small_side[k];
        }
        netted_count += small_side[k] == netted;
    }
    std::printf("REGEX-SMALL 128 KB: %d of %d patterns of 200 levels refused by the net; groups nested %zu deep compile\n", netted_count, Cases,
                deepest);
    if (Optimized) {
        EXPECT_EQ(deepest, 200u);
    }
    auto past = txt::regex::compile(string(rep("(", 201) + "a" + rep(")", 201)));
    ASSERT_FALSE(past);
    EXPECT_FALSE(netted_message(past.error()));
    EXPECT_NE(past.error().message().as_string_view().find("deeper than the engine allows"), std::string_view::npos);
}

// The net of the parse in every build (DESIGN 1622): on a thread whose stack
// is nearly used up, placed above the library's reserve by twice the least
// margin at which a shallow pattern compiles (stack_left.h), a pattern 200
// levels deep is refused by regex::compile and by regex_set::compile with
// the net's message, at the place of a group, while the shallow pattern
// still compiles and matches as on the main thread. Before 1622 the parse
// had no net and ran off the end of the stack there (SIGBUS)
TEST(TxtRecursionRows, RegexParseNearTheEndOfTheStack) {
    const std::string shallow = "(a)(?:b|c)+";
    const std::string deep = rep("(", 200) + "a" + rep(")", 200);
    const std::string deep_alternates = [] {
        std::string a = "a";
        for (int i = 0; i < 200; ++i) {
            a = "(?:x" + a + "|y)+";
        }
        return a;
    }();
    const bool on_main = txt::regex::compile(string(shallow))->full_match("abcb");
    EXPECT_TRUE(on_main);   // Python: re.fullmatch("(a)(?:b|c)+", "abcb") matches
    size_t least = 0;
    int done = 0;
    int deep_ended[3] = {};
    size_t deep_at[3] = {};
    int shallow_ended = not_run;
    small_stack::on_stack([&] {
        least = stack_left_test::least_margin([&] {
            auto r = txt::regex::compile(string(shallow));
            return r && r->full_match("abcb") == on_main;
        });
        if (least == 0) {
            return;
        }
        stack_left_test::at_left(sgcl::detail::StackReserve + 2 * least, [&] {
            auto a = txt::regex::compile(string(deep));
            deep_ended[0] = a ? other : netted_message(a.error()) ? netted : other;
            deep_at[0] = a ? 0 : a.error().offset();
            auto b = txt::regex::compile(string(deep_alternates));
            deep_ended[1] = b ? other : netted_message(b.error()) ? netted : other;
            deep_at[1] = b ? 0 : b.error().offset();
            auto c = txt::regex_set::compile({string(shallow), string(deep)});
            deep_ended[2] = c ? other : netted_message(c.error()) ? netted : other;
            deep_at[2] = c ? 0 : c.error().offset();
            auto s = txt::regex::compile(string(shallow));
            shallow_ended = s && s->full_match("abcb") == on_main ? matched : other;
            ++done;
        });
    }, Small);
    ASSERT_NE(least, 0u);
    std::printf("regex net: a shallow pattern compiles %zu B above the reserve of %zu B; 200 levels placed %zu B above it\n", least,
                sgcl::detail::StackReserve, 2 * least);
    EXPECT_EQ(done, 1);
    for (int k = 0; k < 3; ++k) {
        EXPECT_EQ(deep_ended[k], netted) << k;
    }
    // the place of a group: the net is asked where a group's body begins,
    // after its '(' (and after "(?:" in the alternations), never at 0
    for (int k = 0; k < 3; ++k) {
        ASSERT_GT(deep_at[k], 0u) << k;
    }
    EXPECT_EQ(deep[deep_at[0] - 1], '(');
    EXPECT_EQ(deep_alternates[deep_at[1] - 1], ':');
    EXPECT_EQ(deep[deep_at[2] - 1], '(');
    EXPECT_EQ(shallow_ended, matched);
}

// A literal pattern is read where the program is compiled and again where
// it runs; on a thread whose stack the second reading does not fit, the
// net stops it there and, a literal's constructor having no error to give,
// the process ends with the reason (regex_literal_past_stack). Before 1622
// it ran off the end of the stack with no word (a signal)
TEST(TxtRecursionRows, RegexLiteralPastTheStackEndsWithItsReason) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // the process has the collector's threads
    EXPECT_DEATH(
        {
            small_stack::on_stack([] {
                stack_left_test::at_left(sgcl::detail::StackReserve + 256, [] {
                    // 40 levels: within what the compiler evaluates as a constant
                    txt::regex r("((((((((((((((((((((((((((((((((((((((((a))))))))))))))))))))))))))))))))))))))))");
                    (void)r.full_match("a");
                });
            }, Small);
        },
        "a literal pattern nested deeper than the thread's stack holds");
}

// ---------------------------------------------------------------- css.cpp, css_state.h

namespace {
    std::string nested_divs(size_t n) {
        return "<!doctype html><html><body>" + rep("<div>", n) + "x" + rep("</div>", n) + "</body></html>";
    }

    std::string chained(std::string_view combinator, size_t compounds) {
        std::string s = "div";
        for (size_t i = 1; i < compounds; ++i) {
            s += combinator;
            s += "div";
        }
        return s;
    }

    // How a call ended on a thread: as on the main thread, by the net of the
    // stack left (DESIGN 1625, the owner's decision: the selector's error at
    // no place, its message naming the thread's stack, nothing of the
    // result), or anything else: another answer or another exception
    enum CssEnded : int {
        end_not_run = 0,
        end_whole,
        end_thrown,
        end_other,
    };

    template<class T, class F>
    CssEnded css_ended(const T& main, F&& f) {
        try {
            return f() == main ? end_whole : end_other;
        } catch (const sgcl::bad_expected_access<txt::selector_error>& e) {
            const bool net = e.error().offset() == 0 &&
                             e.error().message().as_string_view() ==
                                 "sgcl::txt::css_selector: selectors nested deeper than this thread's stack holds";
            return net ? end_thrown : end_other;
        } catch (...) {
            return end_other;
        }
    }
}

// A chain of MaxChain (256) compounds matched over a tree 300 deep, the walk
// a level a compound; selectors nested in pseudo-classes 31 deep, the
// parse's MaxDepth (32) counting the outer one; one more of either refused
// (:not, whose list forgives nothing). A compound of a descendant or a
// subsequent combinator takes about 190 B of the stack optimized and 540 B
// without optimisation, a nesting of :is of eight compounds 1.5 and 5.7 KB,
// so without optimisation the chains and the nests ran off the end of the
// 128 KB (SIGBUS, the full tests of 2026-12-07). Under the net of the stack
// left (DESIGN 1625) such a build's selection throws the selector's error
// instead, and the test tells the two by the build (Optimized): an optimized
// build without a sanitizer must select as the main thread, any other as it
// or by that throw, nothing else
TEST(TxtRecursionRows, CssChainsOnASmallStack) {
    const auto d = txt::html_document::parse(nested_divs(300));
    const auto f = txt::html_document::parse("<!doctype html><html><body>" + rep("<div></div>", 300) + "</body></html>");
    std::string is = "div", nth = "div";
    for (int i = 0; i < 31; ++i) {
        is = ":is(" + is + " div div div div div div div)";
        nth = ":nth-child(2n+1 of " + nth + " div)";
    }
    constexpr int Cases = 5;
    const std::string selectors[Cases] = {chained(" > ", 256), chained(" ", 256), chained(" ~ ", 256), is, nth};
    vector<txt::html_node> main_side[Cases];
    for (int k = 0; k < Cases; ++k) {
        main_side[k] = (k == 2 ? f : d).select(selectors[k]);
    }
    int small_side[Cases] = {};
    int past = 0;
    small_stack::on_stack([&] {
        for (int k = 0; k < Cases; ++k) {
            small_side[k] = css_ended(main_side[k], [&] { return (k == 2 ? f : d).select(selectors[k]); });
        }
        past += txt::css_selector::parse(string(chained(" ", 257))) ? 0 : 1;
        past += txt::css_selector::parse(string(rep(":not(", 32) + "div" + rep(")", 32))) ? 0 : 1;
    }, Small);
    // 300 nested divs: a chain of 256 matches the 45 deepest (255 div
    // ancestors and more); of 300 siblings, the 45 last; the nests, the same
    // count on both stacks
    EXPECT_EQ(main_side[0].size(), 45u);
    EXPECT_EQ(main_side[1].size(), 45u);
    EXPECT_EQ(main_side[2].size(), 45u);
    int thrown = 0;
    for (int k = 0; k < Cases; ++k) {
        EXPECT_GT(main_side[k].size(), 0u) << k;
        if (Optimized) {
            EXPECT_EQ(small_side[k], end_whole) << k;
        } else {
            EXPECT_TRUE(small_side[k] == end_whole || small_side[k] == end_thrown) << k << ": " << small_side[k];
        }
        thrown += small_side[k] == end_thrown;
    }
    std::printf("CSS-SMALL 128 KB: %d of %d selections thrown by the net (%d %d %d %d %d)\n", thrown, Cases, small_side[0],
                small_side[1], small_side[2], small_side[3], small_side[4]);
    EXPECT_EQ(past, 2);
}

// The match's net in every build (DESIGN 1625): on a thread whose stack is
// nearly used up, placed above the library's reserve by twice the least
// margin at which a shallow selector selects, matches and is inlined as on
// the main thread (stack_left.h), a chain of 256 descendant compounds and a
// nest of 31 :is are cut there: each of the nine calls over the matcher
// (css_selector's select, select_first and both matches; html_node's
// select, select_first and matches; html_document's select and
// select_first) throws the selector's error and returns nothing of its
// result; inline_css keeps the rule in the <style>, as past its work bound.
// The shallow ones answer as on the main thread. Before 1625 the match ran
// off the end of the stack there (SIGBUS)
TEST(TxtRecursionRows, CssMatchNearTheEndOfTheStack) {
    const std::string page = nested_divs(300);
    const auto d = txt::html_document::parse(page);
    const txt::html_node root = d.root();
    std::string is = "div";
    for (int i = 0; i < 31; ++i) {
        is = ":is(" + is + " div div div div div div div)";
    }
    const std::string deep[2] = {chained(" ", 256), is};
    const std::string shallow = "body > div > div div";
    constexpr int Calls = 9;
    // the nine calls of one selector's text, on the element it matches in
    // the main thread's answer: each a value compared with that answer
    struct Answers {
        vector<txt::html_node> by_selector, by_node, by_document;
        txt::html_node first_by_selector, first_by_node, first_by_document;
        bool matches = false, matches_first = false, node_matches = false;
    };
    const auto answer = [&](const txt::css_selector& sel, const std::string& text, const txt::html_node& e, int call) -> Answers {
        Answers a;
        switch (call) {
        case 0: a.by_selector = sel.select(d); break;
        case 1: a.first_by_selector = sel.select_first(root); break;
        case 2: a.matches = sel.matches(e); break;
        case 3: a.matches_first = sel.matches(e, 0); break;
        case 4: a.by_node = root.select(text); break;
        case 5: a.first_by_node = root.select_first(text); break;
        case 6: a.node_matches = e.matches(text); break;
        case 7: a.by_document = d.select(text); break;
        default: a.first_by_document = d.select_first(text); break;
        }
        return a;
    };
    const auto same = [](const Answers& a, const Answers& b) {
        return a.by_selector == b.by_selector && a.by_node == b.by_node && a.by_document == b.by_document &&
               a.first_by_selector == b.first_by_selector && a.first_by_node == b.first_by_node &&
               a.first_by_document == b.first_by_document && a.matches == b.matches &&
               a.matches_first == b.matches_first && a.node_matches == b.node_matches;
    };
    struct Main {
        txt::css_selector sel;
        txt::html_node element;
        Answers on_main[Calls];
    };
    const auto main_of = [&](const std::string& text) {
        Main m{txt::css_selector(string(text)), {}, {}};
        m.element = d.select(text).back();
        for (int c = 0; c < Calls; ++c) {
            m.on_main[c] = answer(m.sel, text, m.element, c);
        }
        return m;
    };
    const Main deep_main[2] = {main_of(deep[0]), main_of(deep[1])};
    const Main shallow_main = main_of(shallow);
    // of 300 nested divs: the chain of 256 needs 255 div ancestors (the 45
    // deepest), the nest 1 + 31 * 7 compounds, 217 ancestors (the 83
    // deepest), the shallow one a div under body's div's div (298); each
    // matches the deepest
    const size_t main_counts[3] = {45, 83, 298};
    for (const Main* m : {&deep_main[0], &deep_main[1], &shallow_main}) {
        const size_t want = main_counts[m == &shallow_main ? 2 : m - deep_main];
        ASSERT_EQ(m->on_main[0].by_selector.size(), want);
        ASSERT_TRUE(m->on_main[2].matches && m->on_main[3].matches_first && m->on_main[6].node_matches);
    }
    const std::string sheet_deep = deep[0] + " { color: red }", sheet_shallow = shallow + " { color: red }";
    const std::string inlined_deep(txt::inline_css(page, sheet_deep).as_string_view());
    const std::string inlined_shallow(txt::inline_css(page, sheet_shallow).as_string_view());
    ASSERT_NE(inlined_deep.find("style=\""), std::string::npos) << inlined_deep.substr(0, 200);
    // every call of the shallow selector as on the main thread, none thrown
    const auto shallow_whole = [&] {
        return css_ended(true, [&] {
            for (int c = 0; c < Calls; ++c) {
                if (!same(answer(shallow_main.sel, shallow, shallow_main.element, c), shallow_main.on_main[c])) {
                    return false;
                }
            }
            return std::string(txt::inline_css(page, sheet_shallow).as_string_view()) == inlined_shallow;
        }) == end_whole;
    };
    size_t least = 0;
    int done = 0;
    int deep_side[2][Calls] = {}, shallow_side[Calls] = {};
    bool inline_kept = false, inline_shallow_same = false;
    small_stack::on_stack([&] {
        least = stack_left_test::least_margin(shallow_whole);
        if (least == 0) {
            return;
        }
        stack_left_test::at_left(sgcl::detail::StackReserve + 2 * least, [&] {
            for (int k = 0; k < 2; ++k) {
                for (int c = 0; c < Calls; ++c) {
                    const Main& m = deep_main[k];
                    deep_side[k][c] = css_ended(true, [&] {
                        return same(answer(m.sel, deep[k], m.element, c), m.on_main[c]);
                    });
                }
            }
            const std::string kept(txt::inline_css(page, sheet_deep).as_string_view());
            inline_kept = kept.find("style=\"") == std::string::npos && kept.find("<style>") != std::string::npos &&
                          kept.find(deep[0]) != std::string::npos;
            for (int c = 0; c < Calls; ++c) {
                shallow_side[c] = css_ended(true, [&] {
                    return same(answer(shallow_main.sel, shallow, shallow_main.element, c), shallow_main.on_main[c]);
                });
            }
            inline_shallow_same = std::string(txt::inline_css(page, sheet_shallow).as_string_view()) == inlined_shallow;
            ++done;
        });
    }, Small);
    ASSERT_NE(least, 0u);
    std::printf("css net: a shallow selector answers %zu B above the reserve of %zu B; the deep ones placed %zu B above it\n",
                least, sgcl::detail::StackReserve, 2 * least);
    EXPECT_EQ(done, 1);
    for (int c = 0; c < Calls; ++c) {
        EXPECT_EQ(deep_side[0][c], end_thrown) << "chain, call " << c;
        EXPECT_EQ(deep_side[1][c], end_thrown) << ":is, call " << c;
        EXPECT_EQ(shallow_side[c], end_whole) << "shallow, call " << c;
    }
    EXPECT_TRUE(inline_kept);
    EXPECT_TRUE(inline_shallow_same);
}

// ---------------------------------------------------------------- transliterate.cpp

// The deepest pattern a rule may have: 64 variables each read quantified
// in the next, nine quantified segments around the last, a group and a
// quantifier a level, 147 levels of the matcher's node and seq; the
// deepest output, 63 calls; the deepest set, 64 brackets
TEST(TxtRecursionRows, TransliterateOnASmallStack) {
    std::string pattern = "$v0 = a+;";
    for (int k = 1; k < 64; ++k) {
        pattern += "$v" + std::to_string(k) + " = $v" + std::to_string(k - 1) + "+;";
    }
    pattern += rep("(", 9) + "$v63" + rep(")+", 9) + " > y;";
    const std::string calls = "a > " + rep("&Any-Upper(", 63) + "x" + rep(")", 63) + ";";
    const std::string sets = rep("[", 64) + "a" + rep("]", 64) + " > x;";
    const std::string rules[] = {pattern, calls, sets};
    std::string got[3];
    small_stack::on_stack([&] {
        for (int k = 0; k < 3; ++k) {
            auto t = txt::transliterator::from_rules(string(rules[k]));
            if (!t) {
                got[k] = "refused: " + std::string(t.error().message().as_string_view());
                continue;
            }
            auto o = t->transform(string("aaa b"));
            got[k] = o ? std::string(o->as_string_view()) : "transform error";
        }
    }, Small);
    EXPECT_EQ(got[0], "y b");
    EXPECT_EQ(got[1], "XXX b");
    EXPECT_EQ(got[2], "xxx b");
    EXPECT_FALSE(txt::transliterator::from_rules(string(rep("[", 65) + "a" + rep("]", 65) + " > x;")));
}
