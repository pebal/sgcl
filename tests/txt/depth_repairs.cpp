//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The repairs of the depth of recursion in txt (DESIGN 540, package P17,
// .agent/review-code-txt-locale-format.md 1, 2, 14): a plural rule of a
// catalog read without recursion and, past libintl's depth, refused (DESIGN
// 585 point 5; a chain of 300 000 operators was a tree as deep, recursed
// through to the end of the stack), format_list of
// 200 000 items written forward (a level of recursion an item), and
// Speller::real stopped at the depth integer() stops at. Each test fails on
// the code before them, the first two by ending the process on a thread of
// 512 KB of stack.
#include <sgcl/txt.h>
#include <sgcl/txt/spell/all.h>
#include <tests/common/small_stack.h>
#include <src/txt/detail/string_out.h>
#include <tests/types.h>

#include <string>

using small_stack::on_stack;

namespace {
    txt::locale loc(const char* tag) {
        return txt::locale(string(tag));
    }

    // A .po of one plural entry whose header's rule is `rule`
    string po_with_rule(const std::string& rule) {
        std::string t = "msgid \"\"\nmsgstr \"\"\n\"Content-Type: text/plain; charset=UTF-8\\n\"\n\"Plural-Forms: nplurals=2; plural=";
        t += rule;
        t += ";\\n\"\n\nmsgid \"one\"\nmsgid_plural \"many\"\nmsgstr[0] \"jeden\"\nmsgstr[1] \"wiele\"\n";
        return string(t);
    }
}

// ---------------------------------------------------------------- plural rules (txt-locale 1)

// n+n+...+n of 300 000 terms: read in a loop into a tree 300 000 deep, which
// the evaluation recursed through on the first translate or plural_index.
// Since DESIGN 585 point 5 a rule deeper than the evaluation (libintl's 100
// levels) is refused when read, not cut to 0: the read, its count of the
// tree's height and the tree's end stay within a small stack
TEST(TxtDepthRepairs, PluralRuleOfALongChainOfOperatorsOnASmallStack) {
    std::string rule = "n";
    for (int i = 0; i < 300000; ++i) {
        rule += "+n";
    }
    const string text = po_with_rule(rule);
    bool refused = false;
    std::string message;
    on_stack([&] {
        auto c = txt::catalog::parse_po(text);
        refused = !c;
        if (!c) {
            message = std::string(c.error().message().as_string_view());
        }
    });
    EXPECT_TRUE(refused);
    EXPECT_EQ(message, "Plural-Forms is not a plural rule");
}

// The depth is libintl's 100 levels (DESIGN 585 point 5): 98 negations of n
// (99 levels) are evaluated whole; 150 (151 levels) were evaluated with the
// innermost 50 cut to 0, a silent wrong form, and are now refused
TEST(TxtDepthRepairs, PluralRuleDeeperThanLibintlIsRefused) {
    auto rule_of = [](int nots) {
        return std::string(size_t(nots), '!') + "n";
    };
    auto shallow = txt::catalog::parse_po(po_with_rule(rule_of(98)));   // 99 levels: whole
    ASSERT_TRUE(shallow) << shallow.error().message();
    EXPECT_EQ(shallow->plural_index(5), 1u);   // !!..!5, an even count: 1
    EXPECT_EQ(shallow->plural_index(0), 0u);
    auto deep = txt::catalog::parse_po(po_with_rule(rule_of(150)));
    ASSERT_FALSE(deep) << "form " << deep->plural_index(5);
    EXPECT_EQ(deep.error().message(), string("Plural-Forms is not a plural rule"));
    // the usual rules, a ternary chain of a few levels: as before
    auto pl = txt::catalog::parse_po(po_with_rule("(n==1 ? 0 : n%10>=2 && n%10<=4 && (n%100<10 || n%100>=20) ? 1 : 2)"));
    ASSERT_TRUE(pl);
    EXPECT_EQ(pl->plural_index(1), 0u);
    EXPECT_EQ(pl->plural_index(4), 1u);
    EXPECT_EQ(pl->plural_index(5), 0u);   // 2: past nplurals=2
}

// ---------------------------------------------------------------- format_list (txt-locale 2)

// Three frames an item with a buffer of 64 bytes in each: a few thousand
// items ended a thread of 512 KB of stack
TEST(TxtDepthRepairs, FormatListOf200000ItemsOnASmallStack) {
    vector<string> items;
    for (int i = 0; i < 200000; ++i) {
        items.push_back(string("a"));
    }
    string en, es, he;
    on_stack([&] {
        en = txt::format_list(items, loc("en"));
        es = txt::format_list(items, loc("es"));
        he = txt::format_list(items, loc("he"), txt::list_type::disjunction);
    });
    EXPECT_EQ(en.size(), 200000u + 2 * 199999u + 4u);   // "a, " each, "and " before the last
    EXPECT_EQ(en.as_string_view().substr(0, 9), std::string_view("a, a, a, "));
    EXPECT_EQ(en.as_string_view().substr(en.size() - 8), std::string_view("a, and a"));
    EXPECT_EQ(es.as_string_view().substr(es.size() - 5), std::string_view("a y a"));
    EXPECT_FALSE(he.empty());
}

// The patterns of every level as before: the start, the middles, the end,
// the connectors of Spanish and Hebrew between items of any place
TEST(TxtDepthRepairs, FormatListPatternsAtEveryLevel) {
    EXPECT_EQ(txt::format_list({"a", "b", "c", "d", "e"}, loc("en")), string("a, b, c, d, and e"));
    EXPECT_EQ(txt::format_list({"a", "b", "c", "d", "e"}, loc("pl")), string("a, b, c, d i e"));
    EXPECT_EQ(txt::format_list({"uno", "dos", "ocho", "otro"}, loc("es"), txt::list_type::disjunction), string("uno, dos, ocho u otro"));
    EXPECT_EQ(txt::format_list({"Juan", "Ana", "Irene"}, loc("es")), string("Juan, Ana e Irene"));
    EXPECT_EQ(txt::format_list({"a", "b", "c", "d"}, loc("en"), txt::list_type::unit, txt::width::narrow), string("a b c d"));
    vector<string> four;
    for (const char* s : {"\xD7\x90", "\xD7\x91", "\xD7\x92", "Bob"}) {
        four.push_back(string(s));
    }
    const string he = txt::format_list(four, loc("he"));
    EXPECT_TRUE(he.as_string_view().ends_with("\xD7\x95-Bob")) << std::string(he.as_string_view());
}

// ---------------------------------------------------------------- Speller::real (txt-locale 14)

// Two rule sets that pass a negative number to each other: integer() stopped
// at depth 64, real() went on to the end of the stack
TEST(TxtDepthRepairs, SpellerRealStopsAtALoopOfRuleSets) {
    using namespace txt::detail::spell;
    Rules rules;
    read_set(rules, std::string_view("%a\x1f" "0\x1d=%b="));
    read_set(rules, std::string_view("%b\x1f" "0\x1d=%a="));
    const RuleSet* a = rules.find("%a");
    ASSERT_NE(a, nullptr);
    std::string out;
    on_stack([&] {
        txt::detail::StringOut real;
        Speller(rules, loc("en")).real(*a, -5.0, real);
        out = std::string(real.view());   // plain data back from the small stack's thread (pitfall 11)
        txt::detail::StringOut whole;
        Speller(rules, loc("en")).integer(*a, -5, whole);   // the integer's way: as before, digits
        EXPECT_FALSE(whole.empty());
    });
    EXPECT_NE(out.find('5'), std::string::npos) << out;
}
