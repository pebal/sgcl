//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt: the handles' forms of DESIGN 1028.
// - The empty handle (DESIGN 782): regex, searcher, fuzzy_pattern and
//   css_selector have an empty default constructor and an explicit
//   operator bool; every other operation of an empty one throws
//   std::logic_error at the call, naming the type; a regex_matches made
//   over an empty regex is refused with std::invalid_argument. regex_set
//   and multi_searcher have a sensible default state instead (RULES §4):
//   the set of no patterns, as {} always made. A moved-from handle is the
//   same handle.
// - The atomic protocol: the ten handles that joined it (fuzzy_pattern,
//   css_selector, css_stylesheet, transliterator, catalog, collator,
//   message_format, html_document, markdown_document, tab_writer) satisfy
//   req::handle and load, store and exchange through sgcl::atomic; == is
//   identity, but for collator, whose == stays its settings'.
// - The parameter forms: a function that only reads the elements takes a
//   span (mirrored, fuzzy_pattern::rank, multi_searcher::replace), one that
//   keeps them takes the elements<T> family beside a span (multi_searcher,
//   regex_set::compile, stencil's value and list); every container the old
//   vector form took still compiles (a std::vector of bytes too), each
//   form gives the same answer, at
//   the boundaries: none, one, a text that is one of the elements, and a
//   container changed after the call.
// - The providers' checks (MIXINS §6): a class with what a provider is made
//   of constructs; one without fails at its constructor with the message
//   naming the missing method (tests/txt/compile_fail/, ctest -R
//   compile_fail).
// The expected texts are worked out by hand from each page's rule; none is
// printed by the code under test.
#include <gtest/gtest.h>

#include <tests/types.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/txt/bidi.h>
#include <sgcl/txt/catalog.h>
#include <sgcl/txt/collate.h>
#include <sgcl/txt/css.h>
#include <sgcl/txt/family.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/fuzzy.h>
#include <sgcl/txt/html.h>
#include <sgcl/txt/markdown.h>
#include <sgcl/txt/message_format.h>
#include <sgcl/txt/mixin/matcher.h>
#include <sgcl/txt/mixin/prepared_text.h>
#include <sgcl/txt/mixin/renderer.h>
#include <sgcl/txt/mixin/renderer_set.h>
#include <sgcl/txt/multi_search.h>
#include <sgcl/txt/regex.h>
#include <sgcl/txt/regex_set.h>
#include <sgcl/txt/search.h>
#include <sgcl/txt/stencil.h>
#include <sgcl/txt/stencil_set.h>
#include <sgcl/txt/tab_writer.h>
#include <sgcl/txt/transliterate.h>

#include <array>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
    // The message of DESIGN 782: "sgcl::<module>::<type>: an operation on an
    // empty handle (default-constructed)"; a std::invalid_argument (a
    // logic_error too) is not this throw
    template<class F>
    void expect_empty_use(F&& f, const char* type) {
        const std::string want = std::string("sgcl::") + type + ": an operation on an empty handle (default-constructed)";
        try {
            f();
            ADD_FAILURE() << type << ": no throw";
        } catch (const std::invalid_argument& e) {
            ADD_FAILURE() << type << ": invalid_argument " << e.what();
        } catch (const std::logic_error& e) {
            EXPECT_EQ(std::string(e.what()), want);
        }
    }

    string render(const char* source, const txt::value& data) {
        auto parsed = txt::stencil::parse(string(source));
        EXPECT_TRUE(parsed.has_value());
        return parsed ? parsed->render(data) : string();
    }

    txt::locale loc(const char* tag) {
        return txt::locale(string(tag));
    }
}

// ---------------------------------------------------------------- F1: the empty handle
static_assert(std::is_nothrow_default_constructible_v<txt::regex>);
static_assert(std::is_nothrow_default_constructible_v<txt::searcher>);
static_assert(std::is_nothrow_default_constructible_v<txt::fuzzy_pattern>);
static_assert(std::is_nothrow_default_constructible_v<txt::css_selector>);
// operator bool is explicit: a handle is no bool where one is converted
static_assert(!std::is_convertible_v<txt::regex, bool> && std::is_constructible_v<bool, txt::regex>);
static_assert(!std::is_convertible_v<txt::searcher, bool> && std::is_constructible_v<bool, txt::searcher>);
static_assert(!std::is_convertible_v<txt::fuzzy_pattern, bool> && std::is_constructible_v<bool, txt::fuzzy_pattern>);
static_assert(!std::is_convertible_v<txt::css_selector, bool> && std::is_constructible_v<bool, txt::css_selector>);
// the operations throw on an empty handle: none is noexcept any more
static_assert(!noexcept(std::declval<const txt::regex&>().contains(string_view())));
static_assert(!noexcept(std::declval<const txt::searcher&>().contains(string_view())));
static_assert(!noexcept(std::declval<const txt::fuzzy_pattern&>().score(string_view())));
static_assert(!noexcept(std::declval<const txt::css_selector&>().size()));
static_assert(noexcept(bool(std::declval<const txt::regex&>())) && noexcept(std::declval<const txt::regex&>() == std::declval<const txt::regex&>()));

TEST(TxtHandleForms_Tests, AnEmptyRegexThrowsAtEveryOperation) {
    const txt::regex r;
    EXPECT_FALSE(r);
    EXPECT_TRUE(r == txt::regex());
    const string text("abc");
    const char* type = "txt::regex";
    expect_empty_use([&] { (void)r.pattern(); }, type);
    expect_empty_use([&] { (void)r.group_count(); }, type);
    expect_empty_use([&] { (void)r.group_index("x"); }, type);
    expect_empty_use([&] { (void)r.full_match("abc"); }, type);
    expect_empty_use([&] { (void)r.contains("abc"); }, type);
    expect_empty_use([&] { (void)r.find(text); }, type);
    expect_empty_use([&] { (void)r.find(text.as_slice(), 1); }, type);
    expect_empty_use([&] { (void)r.all(text); }, type);
    expect_empty_use([&] { (void)r.all(text.as_slice()); }, type);
    expect_empty_use([&] { (void)r.count("abc"); }, type);
    expect_empty_use([&] { (void)r.replace("abc", "x"); }, type);
    expect_empty_use([&] { (void)r.replace_first("abc", "x"); }, type);
    expect_empty_use([&] { (void)r.replace(text.as_slice(), [](const txt::match&) { return string("x"); }); }, type);
    expect_empty_use([&] { (void)r.replace_first(text.as_slice(), [](const txt::match&) { return string("x"); }); }, type);
    expect_empty_use([&] { (void)r.split(text); }, type);
    expect_empty_use([&] { (void)r.split(text.as_slice(), 2); }, type);
    expect_empty_use([&] { (void)r.program_size(); }, type);
}

TEST(TxtHandleForms_Tests, ARegexMatchesOfAnEmptyRegexIsRefused) {
    const txt::regex r;
    const string text("abc");
    for (int form = 0; form < 2; ++form) {
        try {
            if (form == 0) {
                txt::regex_matches m(r, text);
            } else {
                txt::regex_matches m(r, text.as_slice());
            }
            ADD_FAILURE() << "no throw";
        } catch (const std::invalid_argument& e) {
            EXPECT_EQ(std::string(e.what()), "sgcl::txt::regex_matches: an empty regex");
        }
    }
}

// regex_set and multi_searcher made with nothing are the set of no
// patterns (DESIGN 1028, RULES §4: a sensible default state), what {} made
// before: nothing matches, nothing is replaced, nothing throws
static_assert(std::is_nothrow_default_constructible_v<txt::regex_set>);
static_assert(std::is_nothrow_default_constructible_v<txt::multi_searcher>);
static_assert(!std::is_constructible_v<bool, txt::regex_set> && !std::is_constructible_v<bool, txt::multi_searcher>);
static_assert(noexcept(std::declval<const txt::regex_set&>().contains(string_view())));
static_assert(noexcept(std::declval<const txt::multi_searcher&>().contains(string_view())));
static_assert(noexcept(std::declval<const txt::multi_searcher&>().find(string_view())));

TEST(TxtHandleForms_Tests, ADefaultSetHasNoPatterns) {
    const txt::regex_set s;
    const txt::regex_set braces{};
    EXPECT_EQ(s.size(), 0u);
    EXPECT_EQ(braces.size(), 0u);
    EXPECT_TRUE(s.matches("abc").empty());
    EXPECT_FALSE(s.contains(""));
    EXPECT_FALSE(s == braces);   // two sets made apart: == is identity
    const txt::regex_set copy = s;
    EXPECT_TRUE(copy == s);

    const txt::multi_searcher m;
    const txt::multi_searcher m_braces{};
    EXPECT_EQ(m.size(), 0u);
    EXPECT_EQ(m_braces.size(), 0u);
    EXPECT_FALSE(m.find("abc").has_value());
    EXPECT_FALSE(m.contains("abc"));
    EXPECT_TRUE(m.all("abc").empty());
    EXPECT_EQ(m.count("abc"), 0u);
    EXPECT_EQ(m.replace("abc", {string("x")}), "abc");
    EXPECT_FALSE(m == m_braces);

    // an atomic of one made with nothing holds such a set
    sgcl::atomic<txt::regex_set> slot;
    EXPECT_EQ(slot.load().size(), 0u);
    sgcl::atomic<txt::multi_searcher> searchers;
    EXPECT_EQ(searchers.load().count("abc"), 0u);
}

TEST(TxtHandleForms_Tests, AnEmptySearcherThrowsAtEveryOperation) {
    const txt::searcher s;
    EXPECT_FALSE(s);
    EXPECT_TRUE(s == txt::searcher());
    const char* type = "txt::searcher";
    expect_empty_use([&] { (void)s.pattern(); }, type);
    expect_empty_use([&] { (void)s.find("abc"); }, type);
    expect_empty_use([&] { (void)s.contains("abc"); }, type);
    expect_empty_use([&] { (void)s.count("abc"); }, type);
}

TEST(TxtHandleForms_Tests, AnEmptyFuzzyPatternThrowsAtEveryOperation) {
    const txt::fuzzy_pattern p;
    EXPECT_FALSE(p);
    EXPECT_TRUE(p == txt::fuzzy_pattern());
    // the empty handle is not the empty pattern, which scores 0 in any text
    const txt::fuzzy_pattern none(string(""));
    EXPECT_TRUE(none);
    EXPECT_EQ(none.score("abc"), optional<int>(0));
    const char* type = "txt::fuzzy_pattern";
    expect_empty_use([&] { (void)p.pattern(); }, type);
    expect_empty_use([&] { (void)p.score("abc"); }, type);
    expect_empty_use([&] { (void)p.match("abc"); }, type);
    expect_empty_use([&] { (void)p.rank({string("abc")}); }, type);
}

TEST(TxtHandleForms_Tests, AnEmptyCssSelectorThrowsAtEveryOperation) {
    const txt::css_selector s;
    EXPECT_FALSE(s);
    EXPECT_TRUE(s == txt::css_selector());
    const auto doc = txt::html_document::parse("<p class=c>x</p>");
    const txt::html_node root = doc.root();
    const char* type = "txt::css_selector";
    expect_empty_use([&] { (void)s.text(); }, type);
    expect_empty_use([&] { (void)s.matches(root); }, type);
    expect_empty_use([&] { (void)s.matches(root, 0); }, type);
    expect_empty_use([&] { (void)s.select(root); }, type);
    expect_empty_use([&] { (void)s.select(doc); }, type);
    expect_empty_use([&] { (void)s.select_first(root); }, type);
    expect_empty_use([&] { (void)s.select_first(doc); }, type);
    expect_empty_use([&] { (void)s.size(); }, type);
    expect_empty_use([&] { (void)s.specificity(0); }, type);
}

// A handle's move copies its word: the handle moved from is the same handle
// and works on; == is the state's identity, a copy equal, a second handle
// made of the same pattern not
TEST(TxtHandleForms_Tests, AMovedFromHandleIsTheSameHandle) {
    txt::regex r("b+");
    const txt::regex r2 = std::move(r);
    EXPECT_TRUE(r && r2 && r == r2);
    EXPECT_EQ(r.count("abbcb"), 2u);
    EXPECT_FALSE(r == txt::regex("b+"));

    auto set = txt::regex_set::compile({string("a"), string("b")});
    ASSERT_TRUE(set.has_value());
    txt::regex_set s = *set;
    const txt::regex_set s2 = std::move(s);
    EXPECT_TRUE(s == s2);
    EXPECT_EQ(s.size(), 2u);

    txt::multi_searcher m({string("ab"), string("c")});
    const txt::multi_searcher m2 = std::move(m);
    EXPECT_TRUE(m == m2);
    EXPECT_EQ(m.count("abcab"), 3u);

    txt::searcher f(string("ab"));
    const txt::searcher f2 = std::move(f);
    EXPECT_TRUE(f && f == f2);
    EXPECT_EQ(f.find("xab"), 1u);

    txt::fuzzy_pattern p(string("ac"));
    const txt::fuzzy_pattern p2 = std::move(p);
    EXPECT_TRUE(p && p == p2);
    EXPECT_TRUE(p.score("abc").has_value());
    EXPECT_FALSE(p == txt::fuzzy_pattern(string("ac")));

    txt::css_selector c(string("p, .c"));
    const txt::css_selector c2 = std::move(c);
    EXPECT_TRUE(c && c == c2);
    EXPECT_EQ(c.size(), 2u);
    EXPECT_FALSE(c == txt::css_selector(string("p, .c")));
}

// ---------------------------------------------------------------- F2: the ten handles of the atomic protocol
static_assert(sgcl::req::handle<txt::fuzzy_pattern> && sgcl::req::handle<txt::css_selector>);
static_assert(sgcl::req::handle<txt::css_stylesheet> && sgcl::req::handle<txt::transliterator>);
static_assert(sgcl::req::handle<txt::catalog> && sgcl::req::handle<txt::collator>);
static_assert(sgcl::req::handle<txt::message_format> && sgcl::req::handle<txt::html_document>);
static_assert(sgcl::req::handle<txt::markdown_document> && sgcl::req::handle<txt::tab_writer>);
// the format pattern given at run time is a value (DESIGN 1028): no handle
static_assert(!sgcl::req::handle<txt::runtime_pattern>);

namespace {
    // load, store, exchange and compare_exchange of an atomic of H, the
    // handles told apart by identity
    template<class H>
    void atomic_round(const H& a, const H& b) {
        ASSERT_FALSE(a == b);
        sgcl::atomic<H> slot(a);
        EXPECT_TRUE(slot.load() == a);
        slot.store(b);
        EXPECT_TRUE(slot.load() == b);
        EXPECT_TRUE(slot.exchange(a) == b);
        EXPECT_TRUE(slot.load() == a);
        H expected = b;
        EXPECT_FALSE(slot.compare_exchange_strong(expected, b));
        EXPECT_TRUE(expected == a);
        EXPECT_TRUE(slot.compare_exchange_strong(expected, b));
        EXPECT_TRUE(slot.load() == b);
    }
}

TEST(TxtHandleForms_Tests, TheTenHandlesLoadStoreAndExchangeAsAtomics) {
    atomic_round(txt::fuzzy_pattern(string("ab")), txt::fuzzy_pattern(string("ab")));
    atomic_round(txt::css_selector(string("p")), txt::css_selector(string("p")));
    atomic_round(txt::css_stylesheet::parse("p{color:red}"), txt::css_stylesheet::parse("p{color:red}"));
    auto upper = txt::transliterator::find(string("Any-Upper"));
    auto lower = txt::transliterator::find(string("Any-Lower"));
    ASSERT_TRUE(upper.has_value());
    ASSERT_TRUE(lower.has_value());
    atomic_round(*upper, *lower);
    auto one = txt::catalog::parse_po("msgid \"a\"\nmsgstr \"b\"\n");
    auto two = txt::catalog::parse_po("msgid \"a\"\nmsgstr \"c\"\n");
    ASSERT_TRUE(one.has_value());
    ASSERT_TRUE(two.has_value());
    atomic_round(*one, *two);
    atomic_round(txt::message_format(string("{n}"), loc("en")), txt::message_format(string("{n}"), loc("en")));
    atomic_round(txt::html_document::parse("<p>x</p>"), txt::html_document::parse("<p>x</p>"));
    atomic_round(txt::markdown_document::parse("# x\n"), txt::markdown_document::parse("# x\n"));
    atomic_round(txt::tab_writer(), txt::tab_writer());

    // what the loaded handle does is what the stored one did
    sgcl::atomic<txt::catalog> books(*one);
    EXPECT_EQ(books.load().translate(string("a")), "b");
    books.store(*two);
    EXPECT_EQ(books.load().translate(string("a")), "c");

    // the collator's == is its settings' (DESIGN 1028, Q3): two of different
    // settings told apart; one of the same settings is the expected value
    sgcl::atomic<txt::collator> by(txt::collator(loc("pl")));
    const txt::collator de(loc("de"));
    EXPECT_TRUE(by.load() == txt::collator(loc("pl")));
    EXPECT_TRUE(by.exchange(de) == txt::collator(loc("pl")));
    EXPECT_TRUE(by.load() == de);
    EXPECT_LT(by.load().compare("a", "b"), 0);

    // the atomic compares the word, == the settings (DESIGN 1028; the
    // collator README): b, made apart from a with the same settings, is
    // equal to a by ==, yet it is not the word the atomic holds, so the
    // compare-exchange fails, the atomic keeps a and expected gets a's word
    const auto same_word = [](const txt::collator& x, const txt::collator& y) {
        return sgcl::detail::HandleWord::word(x) == sgcl::detail::HandleWord::word(y);
    };
    const txt::collator a(loc("pl"));
    const txt::collator b(loc("pl"));
    ASSERT_TRUE(a == b);
    ASSERT_FALSE(same_word(a, b));
    sgcl::atomic<txt::collator> slot(a);
    txt::collator expected = b;
    EXPECT_FALSE(slot.compare_exchange_strong(expected, txt::collator(loc("de"))));
    EXPECT_TRUE(same_word(slot.load(), a));
    EXPECT_TRUE(same_word(expected, a));
    EXPECT_FALSE(same_word(expected, b));
}

// Two collators made apart with the same settings are equal (==, the
// settings', DESIGN 1028 Q3), and a pattern prepared by one is taken by a
// text prepared by the other as its own, found where the text has it
TEST(TxtHandleForms_Tests, CollatorsOfTheSameSettingsAreEqualAndShareTheirPreparedTexts) {
    const txt::collator a(loc("pl"));
    const txt::collator b(loc("pl"));
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a == txt::collator(loc("pl"), txt::strength::primary));
    const txt::collated_text text(a, string("one two three"));
    const txt::collated_searcher pattern(b, string("two"));
    EXPECT_TRUE(pattern.by() == a);
    const auto at = text.find(pattern);
    ASSERT_TRUE(at.has_value());
    EXPECT_EQ(at->at, 4u);
    EXPECT_EQ(at->size, 3u);
    EXPECT_TRUE(text.contains(pattern));
}

// The format pattern given at run time is a value: made with nothing it is
// the empty pattern, formatting to the empty text
TEST(TxtHandleForms_Tests, ADefaultRuntimePatternIsTheEmptyPattern) {
    const txt::runtime_pattern p;
    EXPECT_EQ(p.view(), "");
    EXPECT_EQ(txt::format(p), optional<string>(string()));
    static_assert(noexcept(p.view()));
    static_assert(!std::is_constructible_v<bool, txt::runtime_pattern>);
}

// ---------------------------------------------------------------- F4: the parameter forms
// Read only: a span, so every contiguous container passes and so does a
// list written in the call
static_assert(requires(const string& t, const vector<uint8_t>& v, const std::vector<uint8_t>& sv, const std::array<uint8_t, 2>& a,
                       slice<const uint8_t> s) {
    txt::mirrored(t, v);
    txt::mirrored(t, sv);
    txt::mirrored(t, a);
    txt::mirrored(t, s);
    txt::mirrored(t, txt::direction::right_to_left);
});
static_assert(requires(const txt::fuzzy_pattern& p, const vector<string>& v, const std::array<string, 2>& a, slice<const string> s, const dynamic_array<string>& d) {
    p.rank(v);
    p.rank(a);
    p.rank(s);
    p.rank(d);
    p.rank({string("a"), string("b")});
});
static_assert(requires(const txt::multi_searcher& m, string_view t, const vector<string>& v, const std::array<string, 2>& a, slice<const string> s) {
    m.replace(t, v);
    m.replace(t, a);
    m.replace(t, s);
    m.replace(t, {string("a"), string("b")});
});
// Kept: the elements<string> family (a vector, a slice, a dynamic_array, a
// program's class) beside a span (an array on the stack; a std::vector of
// strings is no place for a tracked word, RULES 3.1)
static_assert(requires(const vector<string>& v, const std::array<string, 2>& a,
                       slice<const string> s, const dynamic_array<string>& d) {
    txt::multi_searcher(v);
    txt::multi_searcher(v, true);
    txt::multi_searcher(a, true);
    txt::multi_searcher(s);
    txt::multi_searcher(d);
    txt::multi_searcher({string("a"), string("b")});
    txt::regex_set::compile(v);
    txt::regex_set::compile(a);
    txt::regex_set::compile(s);
    txt::regex_set::compile(d);
    txt::regex_set::compile({string("a"), string("b")});
});
static_assert(requires(const vector<txt::value>& v, const std::array<txt::value, 2>& a,
                       slice<const txt::value> s) {
    txt::value(v);
    txt::value(a);
    txt::value(s);
    txt::list(v);
    txt::list(s);
});
// a program's class of the family passes where the family is kept, and one
// with the method and no line does not
namespace {
    struct Words {
        using families = sgcl::families<sgcl::family::elements<string>>;

        vector<string> held;

        slice<const string> as_slice() const noexcept {
            return held.as_slice();
        }
    };

    struct WordsLookAlike {
        vector<string> held;

        slice<const string> as_slice() const noexcept {
            return held.as_slice();
        }
    };
}
namespace {
    // dependent, so that a refused call is false and not an error
    template<class W>
    concept KeptAsPatterns = requires(const W& w) {
        txt::multi_searcher(w);
        txt::regex_set::compile(w);
    };
}
static_assert(KeptAsPatterns<Words> && KeptAsPatterns<vector<string>>);
static_assert(!KeptAsPatterns<WordsLookAlike>);
// the family form is explicit where the constructor is: a vector is no
// multi_searcher or list by conversion
static_assert(!std::is_convertible_v<const vector<string>&, txt::multi_searcher>);
static_assert(!std::is_convertible_v<const vector<txt::value>&, txt::list>);
// a value is made of a vector implicitly, as before (an object's field)
static_assert(std::is_convertible_v<const vector<txt::value>&, txt::value>);

TEST(TxtHandleForms_Tests, MirroredReadsTheLevelsOfAnyContiguousBytes) {
    // "(a)" with every code point at level 1: both brackets drawn mirrored
    // (rule L4: odd level, Bidi_Mirrored yes); a code point the levels do
    // not reach stays as it is
    const string text("(a)");
    const vector<uint8_t> all{1, 1, 1};
    const std::vector<uint8_t> std_all{1, 1, 1};
    const std::array<uint8_t, 3> array_all{1, 1, 1};
    EXPECT_EQ(txt::mirrored(text, all), ")a(");
    EXPECT_EQ(txt::mirrored(text, all.as_slice()), ")a(");
    EXPECT_EQ(txt::mirrored(text, std_all), ")a(");
    EXPECT_EQ(txt::mirrored(text, array_all), ")a(");
    const std::array<uint8_t, 1> one{1};
    EXPECT_EQ(txt::mirrored(text, one), ")a)");
    // none: nothing mirrored, the object given back
    const string same = txt::mirrored(text, span<const uint8_t>());
    EXPECT_EQ(same, "(a)");
    EXPECT_EQ(same.as_string_view().data(), text.as_string_view().data());
}

TEST(TxtHandleForms_Tests, RankReadsTheCandidatesOfAnyContiguousStrings) {
    // "ac" occurs in order in "abc" and not in "xyz"
    const txt::fuzzy_pattern p(string("ac"));
    const vector<string> v{string("abc"), string("xyz")};
    const std::array<string, 2> a{string("abc"), string("xyz")};
    const vector<size_t> want{0};
    EXPECT_EQ(p.rank(v), want);
    EXPECT_EQ(p.rank(v.as_slice()), want);
    EXPECT_EQ(p.rank(a), want);
    EXPECT_EQ(p.rank({string("abc"), string("xyz")}), want);
    // none, one that does not match, one that does
    EXPECT_TRUE(p.rank(span<const string>()).empty());
    EXPECT_TRUE(p.rank({string("xyz")}).empty());
    EXPECT_EQ(p.rank({string("ac")}), want);
    // the pattern's own text among the candidates
    EXPECT_EQ(p.rank(span<const string>(&p.pattern(), 1)), want);
}

TEST(TxtHandleForms_Tests, ReplaceReadsTheReplacementsOfAnyContiguousStrings) {
    const txt::multi_searcher m({string("cat"), string("dog")});
    const string text("a cat and a dog");
    const vector<string> v{string("dog"), string("cat")};
    const std::array<string, 2> a{string("dog"), string("cat")};
    EXPECT_EQ(m.replace(text, v), "a dog and a cat");
    EXPECT_EQ(m.replace(text, v.as_slice()), "a dog and a cat");
    EXPECT_EQ(m.replace(text, a), "a dog and a cat");
    EXPECT_EQ(m.replace(text, {string("dog"), string("cat")}), "a dog and a cat");
    // none: every pattern by nothing; one: the second pattern by nothing
    EXPECT_EQ(m.replace(text, span<const string>()), "a  and a ");
    EXPECT_EQ(m.replace(text, {string("x")}), "a x and a ");
    // the text one of the replacements: read whole before any is written
    const vector<string> self{string("cat dog"), string("z")};
    EXPECT_EQ(m.replace(self[0], self), "cat dog z");
}

TEST(TxtHandleForms_Tests, AMultiSearcherCopiesThePatternsOfEveryForm) {
    vector<string> v{string("ab"), string("c")};
    std::array<string, 2> a{string("ab"), string("c")};
    dynamic_array<string> d(2);
    d[0] = string("ab");
    d[1] = string("c");
    const txt::multi_searcher from_v(v);
    const txt::multi_searcher from_slice(v.as_slice());
    const txt::multi_searcher from_array(a);
    const txt::multi_searcher from_d(d);
    const txt::multi_searcher from_list({string("ab"), string("c")});
    const Words words{v};
    const txt::multi_searcher from_words(words);
    // the containers changed afterwards: the searchers kept their own copies
    v[0] = string("zz");
    a[0] = string("zz");
    d[0] = string("zz");
    for (const txt::multi_searcher* m : {&from_v, &from_slice, &from_array, &from_d, &from_list, &from_words}) {
        EXPECT_EQ(m->size(), 2u);
        EXPECT_EQ(m->pattern(0), "ab");
        EXPECT_EQ(m->count("abcab zz"), 3u);
    }
    // none and one
    const txt::multi_searcher none(span<const string>{});
    EXPECT_EQ(none.size(), 0u);
    EXPECT_EQ(none.count("abc"), 0u);
    const txt::multi_searcher one(vector<string>{string("b")});
    EXPECT_EQ(one.count("abcb"), 2u);
}

TEST(TxtHandleForms_Tests, ARegexSetCopiesThePatternsOfEveryForm) {
    vector<string> v{string("a+"), string("b")};
    std::array<string, 2> a{string("a+"), string("b")};
    dynamic_array<string> d(2);
    d[0] = string("a+");
    d[1] = string("b");
    const Words words{v};
    vector<txt::regex_set> sets;
    for (auto r : {txt::regex_set::compile(v), txt::regex_set::compile(v.as_slice()),
                   txt::regex_set::compile(a), txt::regex_set::compile(d), txt::regex_set::compile(words),
                   txt::regex_set::compile({string("a+"), string("b")})}) {
        ASSERT_TRUE(r.has_value());
        sets.push_back(*r);
    }
    v[0] = string("z");
    a[0] = string("z");
    d[0] = string("z");
    const vector<size_t> both{0, 1};
    for (const auto& s : sets) {
        EXPECT_EQ(s.size(), 2u);
        EXPECT_EQ(s.pattern(0), "a+");
        EXPECT_EQ(s.matches("xaab"), both);
        EXPECT_FALSE(s.contains("z"));
    }
    // none and one
    auto none = txt::regex_set::compile(span<const string>{});
    ASSERT_TRUE(none.has_value());
    EXPECT_EQ(none->size(), 0u);
    EXPECT_FALSE(none->contains("abc"));
    auto one = txt::regex_set::compile(vector<string>{string("b")});
    ASSERT_TRUE(one.has_value());
    EXPECT_EQ(one->matches("ab"), vector<size_t>{0});
    // a pattern that does not compile, by every form alike
    EXPECT_FALSE(txt::regex_set::compile({string("a"), string("(")}).has_value());
    const std::array<string, 1> bad{string("(")};
    EXPECT_FALSE(txt::regex_set::compile(bad).has_value());
}

TEST(TxtHandleForms_Tests, AValueListCopiesTheValuesOfEveryForm) {
    vector<txt::value> v{txt::value(1), txt::value("b")};
    std::array<txt::value, 2> a{txt::value(1), txt::value("b")};
    const txt::value from_v(v);
    const txt::value from_slice(v.as_slice());
    const txt::value from_array(a);
    const txt::list list_v(v);
    v[0] = txt::value("z");
    a[0] = txt::value("z");
    for (const txt::value* x : {&from_v, &from_slice, &from_array, static_cast<const txt::value*>(&list_v)}) {
        EXPECT_EQ(x->kind(), txt::value_kind::list);
        EXPECT_EQ(render("{{range .}}{{.}};{{end}}", *x), "1;b;");
    }
    // none and one
    EXPECT_EQ(render("{{range .}}x{{end}}|{{if .}}yes{{else}}no{{end}}", txt::list(span<const txt::value>())), "|no");
    EXPECT_EQ(render("{{range .}}{{.}};{{end}}", txt::list(vector<txt::value>{txt::value(7)})), "7;");
    // a list made of a list holding itself as it was: the element copied
    // before the target is written
    txt::value nested(vector<txt::value>{txt::value(1)});
    nested = txt::value(vector<txt::value>{nested, txt::value(2)});
    EXPECT_EQ(render("{{range .}}[{{.}}]{{end}}", nested), "[[1]][2]");
}

// ---------------------------------------------------------------- F6: the providers' checks, the positive direction
// A class with what each provider is made of constructs (the negative
// direction: tests/txt/compile_fail/, each a class without it, refused by
// the provider's constructor with the method named)
namespace {
    struct FindOnly
    : public txt::mixin::matcher<FindOnly> {
        using families = sgcl::families<txt::family::matcher>;

        optional<size_t> find(string_view text) const noexcept {
            return text.empty() ? optional<size_t>() : optional<size_t>(0);
        }
    };

    struct OwnContains
    : public txt::mixin::matcher<OwnContains> {
        using families = sgcl::families<txt::family::matcher>;

        bool contains(string_view text) const noexcept {
            return !text.empty();
        }
    };

    struct FindThrows
    : public txt::mixin::matcher<FindThrows> {
        using families = sgcl::families<txt::family::matcher>;

        optional<size_t> find(string_view text) const {
            return text.empty() ? optional<size_t>() : optional<size_t>(0);
        }
    };

    struct TextAndFind
    : public txt::mixin::prepared_text<TextAndFind> {
        using families = sgcl::families<txt::family::prepared_text>;

        string held;

        optional<size_t> find(string_view p) const noexcept {
            size_t at = held.as_string_view().find(p);
            return at == string_view::npos ? optional<size_t>() : optional<size_t>(at);
        }

        string_slice text() const noexcept {
            return held.as_slice();
        }
    };

    struct ParseAndRender
    : public txt::mixin::renderer<ParseAndRender> {
        using families = sgcl::families<txt::family::renderer>;

        static expected<ParseAndRender, txt::stencil_error> parse(const string& source) {
            if (source.empty()) {
                return unexpected(txt::stencil_error(0, 1, 1, "empty"));
            }
            return ParseAndRender();
        }

        string render(const txt::value&) const {
            return string("r");
        }
    };

    struct RenderByName
    : public txt::mixin::renderer_set<RenderByName> {
        using families = sgcl::families<txt::family::renderer_set>;

        expected<string, txt::stencil_error> render(string_view name, const txt::value&, const txt::stencil_options& = {}) const {
            return string(name);
        }

        using renderer_set::render;
    };
}
static_assert(std::is_nothrow_default_constructible_v<FindOnly> && std::is_nothrow_default_constructible_v<OwnContains>);
static_assert(std::is_default_constructible_v<TextAndFind> && std::is_nothrow_default_constructible_v<ParseAndRender>);
static_assert(std::is_nothrow_default_constructible_v<RenderByName>);
// contains is noexcept where the class's find is
static_assert(noexcept(std::declval<const FindOnly&>().contains(string_view())));
static_assert(!noexcept(std::declval<const FindThrows&>().contains(string_view())));

TEST(TxtHandleForms_Tests, AClassWithWhatTheProviderIsMadeOfConstructs) {
    const FindOnly f;
    EXPECT_TRUE(f.contains("x"));
    EXPECT_FALSE(f.contains(""));
    const OwnContains o;
    EXPECT_TRUE(o.contains("x"));
    const FindThrows t;
    EXPECT_TRUE(t.contains("x"));
    TextAndFind p;
    p.held = string("abc");
    EXPECT_TRUE(p.contains("bc"));
    EXPECT_FALSE(p.contains("x"));
    EXPECT_TRUE(ParseAndRender::parses(string("a")));
    EXPECT_FALSE(ParseAndRender::parses(string()));
    const RenderByName s;
    EXPECT_EQ(s.render("n", txt::value(1)).value(), "n");
}
