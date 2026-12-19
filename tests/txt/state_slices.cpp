//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// DESIGN 1069: a slice a txt type hands out of its state outlives the state.
// Each slice is taken in a frame of its own from an object nothing holds
// after it, the dead stack cleared and two full collections forced: the
// state is swept, and the slice still reads every element intact. Before
// 1069 the slice held only a vector's or a dynamic_array's buffer, whose
// elements the state's sweep destroyed (blank strings) on the sweeping
// thread while the slice read them. The expected values are the inputs'
// own names and texts, as CSS Syntax 3 (5.4) and the HTML tokenizer
// (13.2.5) read them.
#include <tests/types.h>

#include <sgcl/txt/css.h>
#include <sgcl/txt/html.h>

#include <string>
#include <string_view>
#include <vector>

using namespace sgcl;
using namespace sgcl::txt;

namespace {
    void collect_all() {
        collector::clear_stack();
        collector::force_collect(true);
        collector::force_collect(true);
    }

    SGCL_NOINLINE slice<const css_rule> rules_of_a_dropped_sheet() {
        return css_stylesheet::parse("a{color:red}\n@media print{b{margin:0}}").rules();
    }

    SGCL_NOINLINE slice<const html_attribute> attributes_of_a_dropped_document() {
        html_document d = html_document::parse("<a href=x title=y>t</a>");
        return d.body().first_child().attributes();
    }

    // the errors as plain text too, read while the document lives
    SGCL_NOINLINE slice<const html_parse_error> errors_of_a_dropped_document(std::vector<std::string>& seen) {
        html_options o;
        o.collect_errors = true;
        auto s = html_document::parse(std::string_view("<!DOCTYPE html><p>a\0b</p>", 25), o).errors();
        for (const html_parse_error& e : s) {
            seen.push_back(std::string(e.code.as_string_view()) + "@" + std::to_string(e.offset));
        }
        return s;
    }
}

TEST(StateSlices_Tests, CssRulesOutliveTheSheet) {
    auto s = rules_of_a_dropped_sheet();
    collect_all();
    ASSERT_EQ(s.size(), 3u);
    EXPECT_EQ(s[0].kind, css_rule_kind::style);
    EXPECT_EQ(s[0].prelude, "a");
    ASSERT_EQ(s[0].declarations.size(), 1u);
    EXPECT_EQ(s[0].declarations[0].name, "color");
    EXPECT_EQ(s[0].declarations[0].value, "red");
    EXPECT_EQ(s[1].kind, css_rule_kind::at);
    EXPECT_EQ(s[1].name, "media");
    EXPECT_EQ(s[1].prelude, "print");
    EXPECT_EQ(s[1].descendants, 1u);
    EXPECT_EQ(s[2].prelude, "b");
    EXPECT_EQ(s[2].parent, 1u);
    ASSERT_EQ(s[2].declarations.size(), 1u);
    EXPECT_EQ(s[2].declarations[0].name, "margin");
    EXPECT_EQ(s[2].declarations[0].value, "0");
}

TEST(StateSlices_Tests, HtmlAttributesOutliveTheDocument) {
    auto s = attributes_of_a_dropped_document();
    collect_all();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0].name, "href");
    EXPECT_EQ(s[0].value, "x");
    EXPECT_EQ(s[1].name, "title");
    EXPECT_EQ(s[1].value, "y");
}

TEST(StateSlices_Tests, HtmlErrorsOutliveTheDocument) {
    // 13.2.5.1, the data state: U+0000 is an unexpected-null-character
    // parse error; what the slice reads after the collection is what it
    // read while the document lived, no code blank
    std::vector<std::string> seen;
    auto s = errors_of_a_dropped_document(seen);
    collect_all();
    ASSERT_EQ(s.size(), seen.size());
    ASSERT_GE(s.size(), 1u);
    EXPECT_EQ(seen[0].substr(0, seen[0].find('@')), "unexpected-null-character");
    for (size_t i = 0; i < s.size(); ++i) {
        EXPECT_FALSE(s[i].code.empty());
        EXPECT_EQ(std::string(s[i].code.as_string_view()) + "@" + std::to_string(s[i].offset), seen[i]);
    }
}

TEST(StateSlices_Tests, EmptyPiecesHaveNoOwner) {
    // a sheet without rules and a node without attributes: the empty slice
    css_stylesheet sheet = css_stylesheet::parse("");
    EXPECT_TRUE(sheet.rules().empty());
    EXPECT_FALSE(sheet.rules().owner());
    html_document d = html_document::parse("<p>t</p>");
    EXPECT_TRUE(d.body().first_child().attributes().empty());
    EXPECT_FALSE(d.body().first_child().attributes().owner());
    EXPECT_TRUE(d.errors().empty());
}
