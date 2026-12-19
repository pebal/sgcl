//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt: the errors of txt in the family of the errors (DESIGN 655, 794:
// family::error, the `families` line, no base): eleven members, each as it
// was — its == (defaulted, written, or none), its constructors, idna::failure
// an aggregate built with designators and with empty braces, and since
// DESIGN 794 positionally — and the twelfth,
// css_token_error, css_tokens' error in place of a string (DESIGN 674). The
// records of a parse that goes on past what it found (html_parse_error,
// css_parse_error) are no errors of an expected and not members.
#include <tests/types.h>
#include <sgcl/core/req.h>
#include <sgcl/txt/catalog.h>
#include <sgcl/txt/css.h>
#include <sgcl/txt/diff.h>
#include <sgcl/txt/encoding.h>
#include <sgcl/txt/html.h>
#include <sgcl/txt/idna.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/message_format.h>
#include <sgcl/txt/number_parse.h>
#include <sgcl/txt/regex.h>
#include <sgcl/txt/stencil.h>
#include <sgcl/txt/transliterate.h>

#include <concepts>
#include <type_traits>

using namespace sgcl;

namespace {
    // A brace of the fields alone, and one with an empty brace first, which
    // initialized the base while there was one (DESIGN 794)
    template<class E, class... A>
    concept BracedFrom = requires(A... a) { E{a...}; };
    template<class E, class... A>
    concept BracedAfterEmpty = requires(A... a) { E{{}, a...}; };
}

static_assert(req::declares<txt::catalog_error, family::error>);
static_assert(req::declares<txt::stencil_error, family::error>);
static_assert(req::declares<txt::regex_error, family::error>);
static_assert(req::declares<txt::message_error, family::error>);
static_assert(req::declares<txt::transform_error, family::error>);
static_assert(req::declares<txt::patch_error, family::error>);
static_assert(req::declares<txt::code_error, family::error>);
static_assert(req::declares<txt::selector_error, family::error>);
static_assert(req::declares<txt::number_parse_error, family::error>);
static_assert(req::declares<txt::decode_error, family::error>);
static_assert(req::declares<txt::idna::failure, family::error>);
static_assert(req::declares<txt::css_token_error, family::error>);

static_assert(!req::declares<txt::html_parse_error, family::error>);
static_assert(!req::declares<txt::css_parse_error, family::error>);
static_assert(!req::declares<txt::idna::error, family::error>);   // the rule broken, an enumeration
static_assert(!req::declares<txt::stencil, family::error>);
static_assert(!req::declares<txt::regex, family::error>);

// The == of each as before: defaulted (code_error, decode_error), written
// (selector_error, number_parse_error), none (the rest)
static_assert(std::equality_comparable<txt::code_error>);
static_assert(std::equality_comparable<txt::decode_error>);
static_assert(std::equality_comparable<txt::selector_error>);
static_assert(std::equality_comparable<txt::css_token_error>);
static_assert(!std::equality_comparable_with<txt::css_token_error, txt::selector_error>);
static_assert(!std::equality_comparable_with<txt::css_token_error, string>);
static_assert(sizeof(txt::css_token_error) == 16);
static_assert(std::is_trivially_copyable_v<txt::css_token_error>);
static_assert(txt::css_token_error(txt::css_token_error::reason::too_large, 0) == txt::css_token_error(txt::css_token_error::reason::too_large, 0));
static_assert(txt::css_token_error(txt::css_token_error::reason::too_large, 0) != txt::css_token_error(txt::css_token_error::reason::too_many_tokens, 0));
static_assert(txt::css_token_error(txt::css_token_error::reason::too_many_tokens, 7).offset() == 7);
static_assert(!std::equality_comparable_with<txt::css_token_error, txt::css_token_error::reason>);
static_assert(std::is_same_v<decltype(txt::css_tokens(string()))::error_type, txt::css_token_error>);
static_assert(std::equality_comparable<txt::number_parse_error>);
static_assert(!std::equality_comparable<txt::catalog_error>);
static_assert(!std::equality_comparable<txt::stencil_error>);
static_assert(!std::equality_comparable<txt::regex_error>);
static_assert(!std::equality_comparable<txt::message_error>);
static_assert(!std::equality_comparable<txt::transform_error>);
static_assert(!std::equality_comparable<txt::patch_error>);
static_assert(!std::equality_comparable<txt::idna::failure>);
static_assert(!std::equality_comparable_with<txt::regex_error, txt::selector_error>);

// code_error's comparison stays constexpr
static_assert(txt::code_error(txt::code_error::kind::region, 1) == txt::code_error(txt::code_error::kind::region, 1));
static_assert(txt::code_error(txt::code_error::kind::region, 1) != txt::code_error(txt::code_error::kind::script, 1));
static_assert(txt::code_error(txt::code_error::kind::region, 2).offset() == 2);

// idna::failure: an aggregate as before, its fields named by designators;
// without the base (DESIGN 794) also given in order, and no empty brace
// stands before them
static_assert(std::is_aggregate_v<txt::idna::failure>);
static_assert(BracedFrom<txt::idna::failure, txt::idna::error, size_t, size_t, size_t>);
static_assert(!BracedAfterEmpty<txt::idna::failure, txt::idna::error, size_t, size_t, size_t>);
static_assert(sizeof(txt::idna::failure) == 32);
static_assert(std::is_trivially_copyable_v<txt::idna::failure>);

TEST(TxtFamiliesErrors_Tests, AnIdnaFailureBuiltWithBraces) {
    txt::idna::failure none{};
    EXPECT_EQ(none.rule, txt::idna::error::none);
    EXPECT_EQ(none.message(), string("no error"));
    txt::idna::failure f{.rule = txt::idna::error::hyphen, .label = 1, .at = 4, .size = 3};
    EXPECT_EQ(f.rule, txt::idna::error::hyphen);
    EXPECT_EQ(f.label, 1u);
    EXPECT_EQ(f.at, 4u);
    EXPECT_EQ(f.size, 3u);
    EXPECT_EQ(f.message(), string(txt::idna::message_of(txt::idna::error::hyphen)));
    txt::idna::failure in_order{txt::idna::error::bidi, 2, 7, 5};   // DESIGN 794: no base before the fields
    EXPECT_EQ(in_order.rule, txt::idna::error::bidi);
    EXPECT_EQ(in_order.label, 2u);
    EXPECT_EQ(in_order.at, 7u);
    EXPECT_EQ(in_order.size, 5u);
    // Assigned over, as the library's conversion does on a first failure
    none = {.rule = txt::idna::error::empty_label, .label = txt::idna::failure::whole_name, .at = 0, .size = 9};
    EXPECT_EQ(none.rule, txt::idna::error::empty_label);
    EXPECT_EQ(none.label, txt::idna::failure::whole_name);
    EXPECT_EQ(none.size, 9u);
}

// The conversion's failures as before: the first rule broken, its label and
// its bytes in the text given
TEST(TxtFamiliesErrors_Tests, TheIdnaConversionsFailAsBefore) {
    auto dashed = txt::idna::to_ascii("ab--cd.example");
    ASSERT_FALSE(dashed.has_value());
    EXPECT_EQ(dashed.error().rule, txt::idna::error::hyphen);
    EXPECT_EQ(dashed.error().label, 0u);
    EXPECT_EQ(dashed.error().at, 0u);
    EXPECT_EQ(dashed.error().size, 6u);
    auto empty = txt::idna::to_ascii("a..b", {.verify_dns_length = true});
    ASSERT_FALSE(empty.has_value());
    EXPECT_EQ(empty.error().rule, txt::idna::error::empty_label);
    EXPECT_EQ(empty.error().label, 1u);
    auto fine = txt::idna::to_ascii("bücher.example");
    ASSERT_TRUE(fine.has_value());
    EXPECT_EQ(*fine, string("xn--bcher-kva.example"));
}

TEST(TxtFamiliesErrors_Tests, TheMembersSayWhatTheySaid) {
    auto r = txt::regex::compile("a(b");
    ASSERT_FALSE(r.has_value());
    EXPECT_FALSE(r.error().message().empty());
    txt::selector_error s("bad", 3);
    EXPECT_EQ(s.message(), string("bad"));
    EXPECT_EQ(s.offset(), 3u);
    EXPECT_TRUE(s == txt::selector_error("bad", 3));
    EXPECT_FALSE(s == txt::selector_error("bad", 4));
    txt::number_parse_error n("not a number", 0);
    EXPECT_TRUE(n == txt::number_parse_error("not a number", 0));
    EXPECT_FALSE(n == txt::number_parse_error("not a number", 1));
    txt::catalog_error c(5, 2, 1, "no msgid");
    EXPECT_EQ(c.message(), string("no msgid"));
    EXPECT_EQ(c.offset(), 5u);
    EXPECT_EQ(c.line(), 2u);
    EXPECT_EQ(c.column(), 1u);
    txt::stencil_error st(1, 1, 2, "unclosed", "page.html");
    EXPECT_EQ(st.message(), string("unclosed"));
    EXPECT_EQ(st.file(), string("page.html"));
}

// css_tokens' error (DESIGN 674): the limit it met and the byte of the text
// where the reading stopped, the end of the last token it took; a member of
// the family, so a function over any error takes it
namespace {
    string said(const req::declares<family::error> auto& e) {
        return e.message();
    }
}

TEST(TxtFamiliesErrors_Tests, ACssTokensErrorIsAMember) {
    using r = txt::css_token_error::reason;
    // "a b" is three tokens: a [0, 1), the white space [1, 2), b [2, 3)
    auto over = txt::css_tokens(string("a b"), 2);
    ASSERT_FALSE(over.has_value());
    EXPECT_EQ(over.error().why(), r::too_many_tokens);
    EXPECT_EQ(said(over.error()), string("css_tokens: more than max_tokens tokens"));
    EXPECT_EQ(over.error().offset(), 2u);
    auto one = txt::css_tokens(string("a b"), 1);
    ASSERT_FALSE(one.has_value());
    EXPECT_EQ(one.error().offset(), 1u);
    // None taken: the reading stopped at the start
    auto none = txt::css_tokens(string("a"), 0);
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().offset(), 0u);
    EXPECT_EQ(none.error().why(), r::too_many_tokens);
    // Exactly max_tokens, and the empty text with none allowed: the tokens
    auto exact = txt::css_tokens(string("a b"), 3);
    ASSERT_TRUE(exact.has_value());
    EXPECT_EQ(exact->size(), 3u);
    auto empty = txt::css_tokens(string(), 0);
    ASSERT_TRUE(empty.has_value());
    EXPECT_TRUE(empty->empty());
    // The words of the other limit (a text of 4 GiB is not made here: the
    // branch is the one before this change, its error the reason's)
    EXPECT_EQ(said(txt::css_token_error(r::too_large, 0)), string("css_tokens: a text of 4 GiB or more"));
    // The == of the error: the same reason at the same byte
    EXPECT_TRUE(over.error() == txt::css_token_error(r::too_many_tokens, 2));
    EXPECT_FALSE(over.error() == one.error());
    EXPECT_FALSE(over.error() == txt::css_token_error(r::too_large, 2));
    // A copy and a moved-from one: values
    txt::css_token_error kept = over.error();
    txt::css_token_error moved = std::move(kept);
    EXPECT_EQ(moved, over.error());
    EXPECT_EQ(kept, over.error());
    // A long text cut in the middle: the end of the last token taken
    std::string long_text;
    for (int i = 0; i < 1000; ++i) {
        long_text += "a ";
    }
    auto cut = txt::css_tokens(string(long_text), 999);
    ASSERT_FALSE(cut.has_value());
    EXPECT_EQ(cut.error().offset(), 999u);   // 999 tokens: a at 0, " " at 1, ... the 999th (an a) ends at 999
    auto all = txt::css_tokens(string(long_text), 2000);
    ASSERT_TRUE(all.has_value());
    EXPECT_EQ(all->size(), 2000u);
}
