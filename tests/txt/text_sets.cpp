//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// One text form a set (RULES section 4 "Text in", DESIGN 662, 672): every
// overload set of txt that took a text in four forms (a string, a char array,
// a char pointer, a slice) takes it in one, and every kind of text a caller
// has reaches it with no ambiguity: a literal, a char array (const and not), a
// char pointer (const and not), a std::string, a string, a piece of a string
// (a slice with its owner), a slice without one, and for the sets that only
// read the text a std::string_view. Each test calls its set with all of them,
// which is the compile probe, and holds every answer to the string's, the form
// the set always had. The sets that only read the text and answer with
// nothing of it take a string_view (DESIGN 672): no owner, no barrier at the
// call; their boundaries are the empty text, a view of nothing (its data a
// null pointer) and a NUL inside, which a std::string, a string and a view
// read as a character and a literal or an array stops at, as std's
// string_view constructor does. The sets whose answer keeps the text (a
// match, a range, pieces) take a slice with its owner and hold it as it is;
// every other kind is copied into a string by the caller first
// (each_kept_text; DESIGN 682, 825): the answer outlives a temporary
// std::string.
#include <tests/types.h>
#include <tests/common/text_kinds.h>

#include <sgcl/core.h>
#include <sgcl/txt.h>

#include <string>
#include <vector>

using namespace sgcl;

namespace {
    using sgcl_test::each_kept_text;
    using sgcl_test::each_text;
    using sgcl_test::each_text_and_view;
    using sgcl_test::null_text;
    using sgcl_test::same_as_string;
    using sgcl_test::same_as_string_and_view;

    // A std::string of the characters with their NULs, for the boundary of a
    // NUL inside: std::string(literal) would stop at the first one
    template<size_t N>
    std::string with_nuls(const char (&lit)[N]) {
        return std::string(lit, N - 1);
    }

    // A slice's characters, for answers that are slices of the text
    std::string chars(const string_slice& s) {
        return std::string(s.data(), s.size());
    }

    std::string chars(const vector<string_slice>& pieces) {
        std::string out;
        for (const auto& p : pieces) {
            out += chars(p);
            out += '|';
        }
        return out;
    }
}

TEST(TxtTextSets_Tests, SearcherFind) {
    txt::searcher s(string("na"));
    same_as_string_and_view(each_text_and_view("banana", [&](const auto& t) { return s.find(t, 3); }));
    EXPECT_EQ(s.find("banana", 3), 4u);
    // the boundaries, held to std::string_view::find, the oracle
    const std::string nul = with_nuls("ba\0na");
    EXPECT_EQ(s.find(""), std::string_view().find("na"));
    EXPECT_EQ(s.find(string_view()), npos);
    EXPECT_EQ(s.find(nul), std::string_view(nul).find("na"));               // 3: the NUL a character
    EXPECT_EQ(s.find(string(nul)), 3u);
    EXPECT_EQ(s.find(string(nul).as_slice()), 3u);
    EXPECT_EQ(s.find("ba\0na"), std::string_view("ba\0na").find("na"));   // npos: a literal stops at its NUL
    char early[6] = {'b', 'a', '\0', 'n', 'a', '\0'};
    EXPECT_EQ(s.find(early), npos);                                           // an array too
    EXPECT_EQ(txt::searcher(string()).find(string_view()), std::string_view().find(""));   // 0: the empty in the empty
}

TEST(TxtTextSets_Tests, SearcherContains) {
    txt::searcher s(string("an"));
    same_as_string_and_view(each_text_and_view("banana", [&](const auto& t) { return s.contains(t); }));
    EXPECT_TRUE(s.contains("banana"));
    EXPECT_FALSE(s.contains(""));
    EXPECT_FALSE(s.contains(string_view()));
    EXPECT_TRUE(s.contains(with_nuls("b\0an")));
    EXPECT_FALSE(s.contains("b\0an"));
    EXPECT_TRUE(txt::searcher(string()).contains(string_view()));
}

TEST(TxtTextSets_Tests, SearcherCount) {
    txt::searcher s(string("an"));
    same_as_string_and_view(each_text_and_view("banana", [&](const auto& t) { return s.count(t); }));
    EXPECT_EQ(s.count("banana"), 2u);
    txt::searcher a(string("a"));
    EXPECT_EQ(a.count(""), 0u);
    EXPECT_EQ(a.count(string_view()), 0u);
    EXPECT_EQ(a.count(with_nuls("ba\0na")), 2u);
    EXPECT_EQ(a.count("ba\0na"), 1u);
}

TEST(TxtTextSets_Tests, FoldSearcherFindContainsCount) {
    txt::fold_searcher s(string("STRASSE"));
    same_as_string_and_view(each_text_and_view("die Straße", [&](const auto& t) { return s.find(t); }));
    same_as_string_and_view(each_text_and_view("die Straße", [&](const auto& t) { return s.contains(t); }));
    same_as_string_and_view(each_text_and_view("Straße straße", [&](const auto& t) { return s.count(t); }));
    EXPECT_EQ(s.count("Straße straße"), 2u);
    txt::normalized_searcher n(string("café"));
    same_as_string_and_view(each_text_and_view("café", [&](const auto& t) { return n.find(t); }));
    EXPECT_TRUE(n.contains("café"));
    // the boundaries: "Straße" is seven bytes after the NUL at 0
    EXPECT_FALSE(s.find("").has_value());
    EXPECT_FALSE(s.find(string_view()).has_value());
    EXPECT_EQ(s.count(string_view()), 0u);
    EXPECT_FALSE(n.contains(string_view()));
    EXPECT_EQ(s.find(with_nuls("\0Straße")), (optional<txt::occurrence>(txt::occurrence{1, 7})));
    EXPECT_FALSE(s.find("\0Straße").has_value());
}

TEST(TxtTextSets_Tests, OneShotFoldAndNormalized) {
    same_as_string_and_view(each_text_and_view("die Straße", [](const auto& t) { return txt::find_fold(t, "STRASSE"); }));
    same_as_string_and_view(each_text_and_view("STRASSE", [](const auto& p) { return txt::find_fold(string("die Straße"), p); }));
    same_as_string_and_view(each_text_and_view("die Straße", [](const auto& t) { return txt::contains_fold(t, std::string("strasse")); }));
    same_as_string_and_view(each_text_and_view("café", [](const auto& t) { return txt::find_normalized(t, "café"); }));
    same_as_string_and_view(each_text_and_view("café", [](const auto& t) { return txt::contains_normalized(t, "café"); }));
    same_as_string_and_view(each_text_and_view("cafe\xCC\x81", [](const auto& p) { return txt::find_normalized(string("un caf\xC3\xA9"), p); }));
    // the boundaries, of either side
    EXPECT_FALSE(txt::contains_fold(string_view(), "a"));
    EXPECT_FALSE(txt::contains_fold("", "a"));
    EXPECT_FALSE(txt::find_normalized(string_view(), "a").has_value());
    EXPECT_FALSE(txt::contains_normalized("", string_view("a")));
    EXPECT_EQ(txt::find_fold(with_nuls("a\0B"), "b"), (optional<txt::occurrence>(txt::occurrence{2, 1})));
    EXPECT_EQ(txt::find_fold("xb", with_nuls("\0b")), (optional<txt::occurrence>()));   // the pattern's NUL is a character
    EXPECT_FALSE(txt::contains_fold("a\0B", "b"));
}

TEST(TxtTextSets_Tests, PreparedTextConstructor) {
    auto answers = each_kept_text("die Straße", [](const auto& t) {
        txt::folded_text f(t);
        return std::pair(f.find(string("STRASSE")), chars(f.text()));
    });
    same_as_string(answers);
    // the text is held: a slice with an owner as it is
    string owner("die Straße");
    txt::folded_text of_string(owner);
    EXPECT_EQ(of_string.text().owner(), owner.as_slice().owner());
    txt::folded_text of_temporary(string("die Straße"));
    collector::force_collect(true);
    EXPECT_TRUE(of_temporary.text().owner());
    EXPECT_EQ(chars(of_temporary.text()), "die Straße");
    EXPECT_TRUE(of_temporary.contains(string("strasse")));
    EXPECT_TRUE(txt::normalized_text(string(null_text())).empty());
}

TEST(TxtTextSets_Tests, MatchesConstructor) {
    auto answers = each_text("ß and SS and ss", [](const auto& t) {
        txt::fold_matches m(t, "ss");
        return std::pair(m.count(), chars(m.text()));
    });
    same_as_string(answers);
    EXPECT_EQ(answers[6].first, 3u);
    txt::fold_matches of_temporary(std::string("Straße"), std::string("STRASSE"));
    collector::force_collect(true);
    EXPECT_EQ(of_temporary.count(), 1u);
    EXPECT_EQ(txt::normalized_matches(null_text(), "a").count(), 0u);
}

TEST(TxtTextSets_Tests, MultiSearcherFindAllCountContains) {
    txt::multi_searcher m{"he", "she", "his"};
    auto find = [&](const auto& t) {
        auto r = m.find(t);
        return r ? std::tuple(r->pattern, r->begin, r->end) : std::tuple(npos, npos, npos);
    };
    same_as_string_and_view(each_text_and_view("ushers his", find));
    same_as_string_and_view(each_text_and_view("ushers his", [&](const auto& t) { return m.all(t).size(); }));
    same_as_string_and_view(each_text_and_view("ushers his", [&](const auto& t) { return m.count(t); }));
    same_as_string_and_view(each_text_and_view("ushers his", [&](const auto& t) { return m.contains(t); }));
    EXPECT_EQ(m.count("ushers his"), 2u);
    EXPECT_FALSE(m.contains(string_view()));
    EXPECT_FALSE(m.contains(""));
    EXPECT_TRUE(m.all(string_view()).empty());
    EXPECT_FALSE(m.find(string_view()).has_value());
    EXPECT_EQ(m.count(with_nuls("he\0his")), 2u);   // "he" at 0, "his" at 3
    EXPECT_EQ(m.count("he\0his"), 1u);
}

TEST(TxtTextSets_Tests, MultiSearcherAndReplacerReplace) {
    txt::multi_searcher m{"a", "b"};
    vector<string> with{string("1"), string("2")};
    same_as_string_and_view(each_text_and_view("abc", [&](const auto& t) { return m.replace(t, with); }));
    txt::replacer r{{"a", "b"}, {"b", "a"}};
    same_as_string_and_view(each_text_and_view("abc", [&](const auto& t) { return r.replace(t); }));
    EXPECT_EQ(r.replace("abc"), string("bac"));
    EXPECT_TRUE(m.replace(string_view(), with).empty());
    EXPECT_TRUE(r.replace("").empty());
    EXPECT_EQ(r.replace(with_nuls("a\0b")), string(with_nuls("b\0a")));
    EXPECT_EQ(r.replace("a\0b"), string("b"));
}

TEST(TxtTextSets_Tests, RegexCompile) {
    auto answers = each_text("(\\w+)@(\\w+)", [](const auto& p) {
        auto re = txt::regex::compile(p);
        return re ? std::pair(re->pattern(), re->group_count()) : std::pair(string(), size_t(0));
    });
    same_as_string(answers);
    EXPECT_EQ(answers[6].second, 2u);
    auto empty = txt::regex::compile(null_text());
    ASSERT_TRUE(empty.has_value());
    EXPECT_TRUE(empty->pattern().empty());
}

TEST(TxtTextSets_Tests, RegexGroupByNameAndIndex) {
    auto re = txt::regex::compile(string("(?<year>\\d{4})-(?<month>\\d{2})"));
    ASSERT_TRUE(re.has_value());
    auto m = re->find(string("on 2026-10"));
    ASSERT_TRUE(m.has_value());
    same_as_string_and_view(each_text_and_view("month", [&](const auto& name) {
        auto g = m->group(name);
        return g ? chars(*g) : std::string("-");
    }));
    same_as_string_and_view(each_text_and_view("year", [&](const auto& name) { return re->group_index(name); }));
    EXPECT_EQ(re->group_index("month"), optional<size_t>(2));
    EXPECT_FALSE(m->group(string_view()).has_value());
    EXPECT_FALSE(m->group("").has_value());
    EXPECT_FALSE(re->group_index(string_view()).has_value());
    EXPECT_FALSE(re->group_index(with_nuls("year\0")).has_value());   // the NUL is a character of the name
    EXPECT_EQ(re->group_index("year\0"), optional<size_t>(1));          // a literal stops at it
    // a group number is no name: 0 is the whole match, not a null pointer
    EXPECT_EQ(chars(*m->group(0)), "2026-10");
}

TEST(TxtTextSets_Tests, RegexFullMatchAndContains) {
    txt::regex re("\\d+");
    same_as_string_and_view(each_text_and_view("2026", [&](const auto& t) { return re.full_match(t); }));
    same_as_string_and_view(each_text_and_view("in 2026", [&](const auto& t) { return re.contains(t); }));
    EXPECT_TRUE(re.full_match("2026"));
    EXPECT_FALSE(re.contains(string_view()));
    EXPECT_FALSE(re.full_match(""));
    EXPECT_TRUE(txt::regex("a*").full_match(string_view()));
    EXPECT_TRUE(re.contains(with_nuls("x\0" "1")));
    EXPECT_FALSE(re.contains("x\0" "1"));
    EXPECT_FALSE(re.full_match(with_nuls("1\0" "2")));
}

TEST(TxtTextSets_Tests, RegexFind) {
    txt::regex re("(\\w+)@(\\w+)");
    same_as_string(each_kept_text("mail: ala@kot now", [&](const auto& t) {
        auto m = re.find(t, 2);
        return m ? std::pair(chars((*m)[0]), m->begin_at()) : std::pair(std::string(), npos);
    }));
    // the match holds its text: an owned slice as it is
    string owner("ala@kot");
    auto of_string = re.find(owner);
    ASSERT_TRUE(of_string.has_value());
    EXPECT_EQ(of_string->subject().owner(), owner.as_slice().owner());
    auto of_temporary = re.find(string("ala@kot"));
    collector::force_collect(true);
    ASSERT_TRUE(of_temporary.has_value());
    EXPECT_TRUE(of_temporary->subject().owner());
    EXPECT_EQ(chars(*of_temporary->group(2)), "kot");
    EXPECT_FALSE(re.find(string("no address")).has_value());
}

TEST(TxtTextSets_Tests, RegexAllAndMatchesConstructor) {
    txt::regex re("[a-z]+");
    same_as_string(each_kept_text("ab 12 cd", [&](const auto& t) {
        std::string out;
        for (const auto& m : re.all(t)) {
            out += chars(m[0]) + "|";
        }
        return out;
    }));
    same_as_string(each_kept_text("ab 12 cd", [&](const auto& t) { return txt::regex_matches(re, t).count(); }));
    auto of_temporary = re.all(string("xy zw"));
    collector::force_collect(true);
    EXPECT_TRUE(of_temporary.text().owner());
    EXPECT_EQ(of_temporary.count(), 2u);
}

TEST(TxtTextSets_Tests, RegexCount) {
    txt::regex re("a");
    same_as_string_and_view(each_text_and_view("banana", [&](const auto& t) { return re.count(t); }));
    EXPECT_EQ(re.count("banana"), 3u);
    EXPECT_EQ(re.count(string_view()), 0u);
    EXPECT_EQ(re.count(""), 0u);
    EXPECT_EQ(re.count(with_nuls("a\0a")), 2u);
    EXPECT_EQ(re.count("a\0a"), 1u);
    EXPECT_EQ(txt::regex("").count(string_view()), 1u);   // the empty match of the empty text
}

TEST(TxtTextSets_Tests, RegexReplaceWithText) {
    txt::regex re("(\\d)");
    same_as_string_and_view(each_text_and_view("a1b2", [&](const auto& t) { return re.replace(t, "<$1>"); }));
    same_as_string_and_view(each_text_and_view("<$1>", [&](const auto& w) { return re.replace(string("a1b2"), w); }));
    same_as_string_and_view(each_text_and_view("a1b2", [&](const auto& t) { return re.replace_first(t, std::string("#")); }));
    EXPECT_EQ(re.replace("a1b2", "<$1>"), string("a<1>b<2>"));
    const char* with = "#";
    EXPECT_EQ(re.replace_first("a1b2", with), string("a#b2"));
    same_as_string_and_view(each_text_and_view("#", [&](const auto& w) { return re.replace_first(string("a1b2"), w); }));
    EXPECT_TRUE(re.replace(string_view(), "x").empty());
    EXPECT_EQ(re.replace("a1", string_view()), string("a"));
    EXPECT_EQ(re.replace("a1", ""), string("a"));
    EXPECT_EQ(re.replace(with_nuls("1\0" "2"), "<$1>"), string(with_nuls("<1>\0<2>")));
    EXPECT_EQ(re.replace("1\0" "2", "<$1>"), string("<1>"));
    EXPECT_EQ(re.replace_first("a1", with_nuls("[\0]")), string(with_nuls("a[\0]")));
}

TEST(TxtTextSets_Tests, RegexReplaceWithFunction) {
    txt::regex re("\\d");
    auto twice = [](const txt::match& m) { return string::concat(m[0], m[0]); };
    same_as_string(each_kept_text("a1b2", [&](const auto& t) { return re.replace(t, twice); }));
    same_as_string(each_kept_text("a1b2", [&](const auto& t) { return re.replace_first(t, twice); }));
    EXPECT_EQ(re.replace(string("a1b2"), twice), string("a11b22"));
    // a match f keeps holds its text, a temporary std::string's too
    optional<txt::match> kept;
    re.replace(string("x7"), [&](const txt::match& m) {
        kept = m;
        return string("-");
    });
    collector::force_collect(true);
    ASSERT_TRUE(kept.has_value());
    EXPECT_EQ(chars((*kept)[0]), "7");
}

TEST(TxtTextSets_Tests, RegexSplit) {
    txt::regex re(",\\s*");
    same_as_string(each_kept_text("a, b,c", [&](const auto& t) { return chars(re.split(t)); }));
    auto of_temporary = re.split(string("x, y"));
    collector::force_collect(true);
    ASSERT_EQ(of_temporary.size(), 2u);
    EXPECT_TRUE(of_temporary[0].owner());
    EXPECT_EQ(chars(of_temporary), "x|y|");
    EXPECT_EQ(re.split(string(null_text())).size(), 1u);
}

TEST(TxtTextSets_Tests, RegexSetMatchesAndContains) {
    txt::regex_set set{"^/users/\\d+$", "^/orders/", "x"};
    same_as_string_and_view(each_text_and_view("/orders/7", [&](const auto& t) { return set.matches(t); }));
    same_as_string_and_view(each_text_and_view("/users/12", [&](const auto& t) { return set.contains(t); }));
    EXPECT_EQ(set.matches("/orders/x"), (vector<size_t>{1, 2}));
    EXPECT_FALSE(set.contains(string_view()));
    EXPECT_TRUE(set.matches("").empty());
    EXPECT_TRUE(set.contains(with_nuls("\0x")));
    EXPECT_FALSE(set.contains("\0x"));
}

TEST(TxtTextSets_Tests, FuzzyScoreAndMatch) {
    txt::fuzzy_pattern p(string("fb"));
    same_as_string_and_view(each_text_and_view("foo_bar", [&](const auto& t) { return p.score(t); }));
    same_as_string_and_view(each_text_and_view("foo_bar", [&](const auto& t) {
        auto m = p.match(t);
        return m ? std::vector<size_t>(m->positions.begin(), m->positions.end()) : std::vector<size_t>();
    }));
    same_as_string_and_view(each_text_and_view("foo_bar", [](const auto& t) { return txt::fuzzy_score(string("fb"), t); }));
    same_as_string_and_view(each_text_and_view("foo_bar", [](const auto& t) { return txt::fuzzy_find(string("fb"), t).has_value(); }));
    EXPECT_FALSE(p.score(string_view()).has_value());
    EXPECT_FALSE(p.match("").has_value());
    EXPECT_FALSE(txt::fuzzy_score(string("fb"), string_view()).has_value());
    auto across = p.match(with_nuls("f\0b"));                   // f at 0, b at 2: the NUL a character between
    ASSERT_TRUE(across.has_value());
    EXPECT_EQ(std::vector<size_t>(across->positions.begin(), across->positions.end()), (std::vector<size_t>{0, 2}));
    EXPECT_FALSE(p.score("f\0b").has_value());
}

TEST(TxtTextSets_Tests, SegmentRangesConstructor) {
    same_as_string(each_kept_text("Ala ma kota. To kot.", [](const auto& t) { return txt::words(t).count(); }));
    same_as_string(each_kept_text("Ala ma kota. To kot.", [](const auto& t) { return txt::sentences(t).count(); }));
    same_as_string(each_kept_text("éa", [](const auto& t) { return txt::graphemes(t).count(); }));
    same_as_string(each_kept_text("a b", [](const auto& t) { return txt::word_breaks(t).count(); }));
    // the segments hold the text: a temporary std::string's copied
    txt::words of_temporary(string("one two"));
    collector::force_collect(true);
    EXPECT_TRUE(of_temporary.text().owner());
    EXPECT_EQ(chars(*of_temporary.begin()), "one");
    string owner("one two");
    EXPECT_EQ(txt::words(owner).text().owner(), owner.as_slice().owner());
}

TEST(TxtTextSets_Tests, LineBreaksConstructorAndWrap) {
    same_as_string(each_kept_text("a bb ccc dddd", [](const auto& t) { return txt::line_breaks(t).count(); }));
    same_as_string(each_kept_text("a bb ccc dddd", [](const auto& t) { return chars(txt::wrap(t, 5)); }));
    auto of_temporary = txt::wrap(string("aa bb cc"), 5);
    collector::force_collect(true);
    ASSERT_EQ(of_temporary.size(), 2u);
    EXPECT_TRUE(of_temporary[0].owner());
    EXPECT_EQ(chars(of_temporary), "aa bb|cc|");
    EXPECT_TRUE(txt::wrap(string(null_text()), 3).empty());
}

TEST(TxtTextSets_Tests, GraphemeCountAndCursor) {
    same_as_string_and_view(each_text_and_view("é🇵🇱x", [](const auto& t) { return txt::grapheme_count(t); }));
    same_as_string_and_view(each_text_and_view("é🇵🇱x", [](const auto& t) { return txt::grapheme_start(t, 2); }));
    same_as_string_and_view(each_text_and_view("é🇵🇱x", [](const auto& t) { return txt::grapheme_next(t, 0); }));
    same_as_string_and_view(each_text_and_view("é🇵🇱x", [](const auto& t) { return txt::grapheme_prev(t, 11); }));
    EXPECT_EQ(txt::grapheme_count("é🇵🇱x"), 3u);
    EXPECT_EQ(txt::grapheme_count(string_view()), 0u);
    EXPECT_EQ(txt::grapheme_count(""), 0u);
    EXPECT_EQ(txt::grapheme_start(string_view(), 3), 0u);
    EXPECT_EQ(txt::grapheme_next(string_view(), 0), 0u);
    EXPECT_EQ(txt::grapheme_prev(string_view(), 3), 0u);
    // a NUL is a control, a grapheme of its own (UAX #29 GB4, GB5)
    EXPECT_EQ(txt::grapheme_count(with_nuls("a\0b")), 3u);
    EXPECT_EQ(txt::grapheme_next(with_nuls("a\0b"), 1), 2u);
    EXPECT_EQ(txt::grapheme_count("a\0b"), 1u);
}

TEST(TxtTextSets_Tests, BidiRunsConstructor) {
    auto runs = [](const auto& t) {
        std::string out;
        for (const auto& r : txt::bidi_runs(t)) {
            out += chars(r.text) + "/" + std::to_string(r.level) + "|";
        }
        return out;
    };
    same_as_string(each_kept_text("abc אב def", runs));
    txt::bidi_runs of_temporary(string("ab"));
    collector::force_collect(true);
    ASSERT_EQ(of_temporary.count(), 1u);
    EXPECT_EQ(chars(of_temporary.begin()->text), "ab");
    EXPECT_TRUE(of_temporary.text().owner());
    EXPECT_TRUE(txt::bidi_runs(string(null_text())).empty());
}

TEST(TxtTextSets_Tests, CollatedTextConstructor) {
    txt::collator by(txt::strength::primary);
    same_as_string(each_text("Résumé", [&](const auto& t) {
        txt::collated_text c(by, t);
        auto m = c.find(string("resume"));
        return std::pair(chars(c.text()), m ? m->size : npos);
    }));
    // a string is kept as it is, a piece as that piece
    string owner("Résumé");
    EXPECT_EQ(txt::collated_text(by, owner).bytes().object(), owner.object());
    string wrapped("<<Résumé>>");
    EXPECT_EQ(txt::collated_text(by, wrapped.substr(2, 8)).bytes(), owner);
    EXPECT_TRUE(txt::collated_text(by, null_text()).bytes().empty());
}

TEST(TxtTextSets_Tests, CollatedMatchesConstructor) {
    txt::collator by(txt::strength::primary);
    same_as_string(each_text("Résumé resume", [&](const auto& t) { return txt::collated_matches(by, t, "RESUME").count(); }));
    txt::collated_matches m(by, "a", "a");
    EXPECT_EQ(m.count(), 1u);
}

TEST(TxtTextSets_Tests, StencilValueConstructor) {
    same_as_string(each_text("Ala", [](const auto& t) {
        txt::value v(t);
        return std::pair(int(v.kind()), v.to_string());
    }));
    // copy-initialized, as a mapping's members are: a literal, a pointer, a
    // string, a slice and a std::string, each one step
    std::string std_text("s");
    const char* pointer = "p";
    string text("t");
    txt::object o{{"literal", "l"}, {"pointer", pointer}, {"string", text}, {"slice", text.as_slice()}, {"std", std_text}};
    EXPECT_EQ(o.find(string("literal"))->to_string(), string("l"));
    EXPECT_EQ(o.find(string("pointer"))->to_string(), string("p"));
    EXPECT_EQ(o.find(string("slice"))->to_string(), string("t"));
    EXPECT_EQ(o.find(string("std"))->to_string(), string("s"));
    // a string is kept as it is; a bool is a truth and nothing else is
    EXPECT_EQ(txt::value(text).text()->object(), text.object());
    EXPECT_EQ(txt::value(true).kind(), txt::value_kind::boolean);
    EXPECT_EQ(txt::value("").kind(), txt::value_kind::text);
    EXPECT_EQ(txt::value(null_text()).to_string(), string());
}

TEST(TxtTextSets_Tests, Columns) {
    same_as_string_and_view(each_text_and_view("a漢b", [](const auto& t) { return txt::columns(t); }));
    EXPECT_EQ(txt::columns(std::string_view("a漢b")), 4u);
    static_assert(txt::columns("ab") == 2);                      // the C text's forms stay constexpr
    EXPECT_EQ(txt::columns(null_text()), 0u);
    static_assert(txt::columns(string_view("ab")) == 2);         // the view's form is constexpr too
    EXPECT_EQ(txt::columns(string_view()), 0u);
    EXPECT_EQ(txt::columns(with_nuls("a\0b")), 2u);              // a NUL is a control, no column
    char full[2] = {'a', 'b'};
    EXPECT_EQ(txt::columns(full), 2u);                           // the array's form: to its end, never past it
}

TEST(TxtTextSets_Tests, NullPointerIsTheEmptyString) {
    // string(P) reads a null pointer as the empty text, as slice(P) does:
    // the sets that keep a text as a string take a C text through it
    const char* null = nullptr;
    EXPECT_TRUE(string(null).empty());
    char* mutable_null = nullptr;
    EXPECT_TRUE(string(mutable_null).empty());
    EXPECT_EQ(string(static_cast<const char*>("ab")), string("ab"));
}
