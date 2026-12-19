//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::regex. Three oracles and one clock.
//
// Python's re answers the questions the two engines are defined to answer
// the same way, over 3000 random patterns for a first match, 800 for every
// match and 600 for a split (regex_tests.h, generated). What re cannot be
// asked — a backreference, a lookaround — this engine refuses, and those
// refusals are checked by name and by message. What the two would answer
// differently by design is translated in the generator and written down
// there rather than compared blind.
//
// The clock is the point of the whole header: a pattern a backtracking
// engine takes longer than a lifetime over has to come back here in
// milliseconds, and the test says so in milliseconds rather than trusting
// the argument about why it should.
#include <sgcl/txt/regex.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/types.h>
#include <tests/common/type_name.h>
#include <tests/txt/regex_tests.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
    string of(std::string_view s) {
        return string(s.data(), s.size());
    }

    txt::regex compiled(std::string_view pattern) {
        auto re = txt::regex::compile(of(pattern));
        EXPECT_TRUE(re.has_value()) << pattern
            << (re ? std::string() : std::string(re.error().message().as_string_view()));
        return re ? *re : *txt::regex::compile(of("(?:)"));
    }

    // The spans of a match, in the shape the oracle writes them:
    // begin:end for the whole of it and then one to a group, 'x' where a
    // group took no part
    std::string spans(const txt::match& m) {
        std::string out = std::to_string(m.begin_at()) + ":" + std::to_string(m.end_at());
        for (size_t i = 1; i <= m.group_count(); ++i) {
            auto g = m.group(i);
            if (!g) {
                out += ";x";
            } else {
                size_t at = size_t(g->data() - m.subject().data());
                out += ";" + std::to_string(at) + ":" + std::to_string(at + g->size());
            }
        }
        return out;
    }

    std::string piece_of(string_slice s) {
        return std::string(s.data(), s.size());
    }

    // The flags of a case, written the way a pattern carries them
    string with_flags(const char* flags, const char* pattern) {
        std::string p;
        if (*flags) {
            p = std::string("(?") + flags + ")";
        }
        p += pattern;
        return of(p);
    }

}

//------------------------------------------------------------------------------
TEST(Regex_Tests, WhatTheSyntaxMeans) {
    auto re = compiled("a+b");
    EXPECT_TRUE(re.contains(of("xxaaab")));
    EXPECT_FALSE(re.contains(of("xxb")));
    EXPECT_TRUE(re.full_match(of("aab")));
    EXPECT_FALSE(re.full_match(of("aabc")));

    auto m = compiled("(\\d+)-(\\w+)").find(of("ab 123-kot cd"));
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(m->begin_at(), 3u);
    EXPECT_EQ(m->end_at(), 10u);
    EXPECT_EQ(piece_of(m->text()), "123-kot");
    EXPECT_EQ(piece_of(*m->group(1)), "123");
    EXPECT_EQ(piece_of(*m->group(2)), "kot");
    EXPECT_EQ(m->group_count(), 2u);

    // A group that took no part is not an empty one
    auto either = compiled("(a)|(b)").find(of("b"));
    ASSERT_TRUE(either.has_value());
    EXPECT_FALSE(either->group(1).has_value());
    ASSERT_TRUE(either->group(2).has_value());
    EXPECT_EQ(piece_of(*either->group(2)), "b");
    auto maybe = compiled("(a?)b").find(of("b"));
    ASSERT_TRUE(maybe->group(1).has_value());
    EXPECT_TRUE(maybe->group(1)->empty());

    // Greedy against lazy, which is the whole of the priority rule
    EXPECT_EQ(piece_of(compiled("<.*>").find(of("<a><b>"))->text()), "<a><b>");
    EXPECT_EQ(piece_of(compiled("<.*?>").find(of("<a><b>"))->text()), "<a>");

    // Counted repetition, spelled out where the program is built
    EXPECT_TRUE(compiled("a{3}").full_match(of("aaa")));
    EXPECT_FALSE(compiled("a{3}").full_match(of("aa")));
    EXPECT_TRUE(compiled("a{2,4}").full_match(of("aaa")));
    EXPECT_FALSE(compiled("a{2,4}").full_match(of("aaaaa")));
    EXPECT_TRUE(compiled("a{2,}").full_match(of("aaaaa")));
    // a brace that is not a count is a character, as it is in RE2
    EXPECT_TRUE(compiled("a{b}").full_match(of("a{b}")));

    // The anchors
    EXPECT_TRUE(compiled("^ab$").full_match(of("ab")));
    EXPECT_FALSE(compiled("^b").contains(of("ab")));
    EXPECT_TRUE(compiled("\\Aab\\z").full_match(of("ab")));
    // '$' here is the end of the text, not the place before a last
    // newline, which is where this parts company with Python's re
    EXPECT_FALSE(compiled("b$").contains(of("ab\n")));
    EXPECT_TRUE(compiled("(?m)b$").contains(of("ab\ncd")));

    // The classes
    EXPECT_TRUE(compiled("[a-c]+").full_match(of("abcba")));
    EXPECT_FALSE(compiled("[a-c]+").full_match(of("abd")));
    EXPECT_TRUE(compiled("[^a-c]+").full_match(of("xyz")));
    EXPECT_FALSE(txt::regex::compile(of("[]]")).has_value());   // ']' must be escaped
    EXPECT_TRUE(compiled("[\\]]").full_match(of("]")));
    EXPECT_TRUE(compiled("[-a]+").full_match(of("-a")));
    EXPECT_TRUE(compiled("[a-]+").full_match(of("-a")));
}

TEST(Regex_Tests, TheWholeTextIsNotTheFirstMatch) {
    // find() stops where a backtracking engine would have stopped, which
    // is the shorter match; matches() asks whether the longer one exists
    auto re = compiled("a|ab");
    EXPECT_EQ(piece_of(re.find(of("ab"))->text()), "a");
    EXPECT_TRUE(re.full_match(of("ab")));
}

TEST(Regex_Tests, TheBoundariesAndTheFlags) {
    EXPECT_EQ(compiled("\\bcat\\b").count(of("cat cats concat cat.")), 2u);
    EXPECT_EQ(compiled("\\Bcat").count(of("cat concat")), 1u);

    // A boundary over code points and not bytes: no boundary falls
    // inside the two bytes of "ż"
    EXPECT_EQ(compiled("\\w+").count(of("ma\u0142e \u017c\u00f3\u0142wie")), 2u);
    EXPECT_EQ(piece_of(compiled("\\b\\w+\\b").find(of(" \u017c\u00f3\u0142w "))->text()),
              "\u017c\u00f3\u0142w");

    EXPECT_TRUE(compiled("(?i)stra\u00dfe").full_match(of("STRA\u00dfE")));
    EXPECT_TRUE(compiled("(?i)abc").full_match(of("AbC")));
    EXPECT_TRUE(compiled("(?i)[a-z]+").full_match(of("AbC")));
    EXPECT_FALSE(compiled("(?i)[^a-z]+").contains(of("A")));
    // the case folding reaches out of ASCII: the Kelvin sign folds to 'k'
    EXPECT_TRUE(compiled("(?i)k").full_match(of("\u212a")));

    // The flag holds to the end of the group it was set in
    EXPECT_TRUE(compiled("a(?i:b)c").full_match(of("aBc")));
    EXPECT_FALSE(compiled("a(?i:b)c").full_match(of("aBC")));
    EXPECT_TRUE(compiled("a(?i)bc").full_match(of("aBC")));
    EXPECT_TRUE(compiled("(?i)a(?-i:b)c").full_match(of("AbC")));
    EXPECT_FALSE(compiled("(?i)a(?-i:b)c").full_match(of("ABC")));

    EXPECT_FALSE(compiled("a.b").full_match(of("a\nb")));
    EXPECT_TRUE(compiled("(?s)a.b").full_match(of("a\nb")));
    EXPECT_EQ(compiled("(?m)^\\w+").count(of("one\ntwo\nthree")), 3u);
    EXPECT_EQ(compiled("^\\w+").count(of("one\ntwo\nthree")), 1u);
}

TEST(Regex_Tests, TheUnicodeProperties) {
    EXPECT_EQ(piece_of(compiled("\\p{Script=Cyrillic}+").find(of("abc \u041f\u0440\u0438\u0432\u0435\u0442 x"))->text()),
              "\u041f\u0440\u0438\u0432\u0435\u0442");
    EXPECT_EQ(piece_of(compiled("\\p{Lu}+").find(of("abcDEFgh"))->text()), "DEF");
    EXPECT_EQ(piece_of(compiled("\\p{L}+").find(of("12\u017c\u00f3\u014242"))->text()), "\u017c\u00f3\u0142");
    EXPECT_EQ(piece_of(compiled("\\pN+").find(of("ab123"))->text()), "123");
    EXPECT_TRUE(compiled("\\P{L}+").full_match(of("123 ")));
    // the name is matched as Unicode matches one: case and the
    // separators do not count
    EXPECT_TRUE(compiled("\\p{script=cyrillic}").full_match(of("\u0431")));
    EXPECT_TRUE(compiled("\\p{Old_Italic}").full_match(of("\U00010300")));
    EXPECT_TRUE(compiled("\\p{olditalic}").full_match(of("\U00010300")));
    EXPECT_FALSE(txt::regex::compile(of("\\p{Nosuch}")).has_value());

    // \d is the decimal digits of every script, not just the ASCII ones
    EXPECT_TRUE(compiled("\\d+").full_match(of("\u0663\u0664")));
    EXPECT_EQ(piece_of(compiled("[\u0430-\u044f]+").find(of("ab\u0431\u0432cd"))->text()),
              "\u0431\u0432");
    // '.' is one code point however many bytes it takes
    EXPECT_TRUE(compiled("^.$").full_match(of("\U0001F600")));
    EXPECT_TRUE(compiled("^.{3}$").full_match(of("\u017c\u00f3\u0142")));
}

TEST(Regex_Tests, TheNamedGroups) {
    auto re = compiled("(?<year>\\d{4})-(?<month>\\d{2})");
    auto m = re.find(of("on 2026-09-23"));
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(piece_of(*m->group("year")), "2026");
    EXPECT_EQ(piece_of(*m->group("month")), "09");
    EXPECT_FALSE(m->group("day").has_value());
    EXPECT_EQ(re.group_index(of("month")), optional<size_t>(2));
    EXPECT_FALSE(re.group_index(of("day")).has_value());
    // Python's spelling of the same thing
    EXPECT_TRUE(compiled("(?P<a>x)").find(of("x"))->group("a").has_value());
    EXPECT_FALSE(txt::regex::compile(of("(?<a>x)(?<a>y)")).has_value());
}

TEST(Regex_Tests, ReplaceAndSplit) {
    auto re = compiled("(\\d+)-(\\w+)");
    EXPECT_EQ(re.replace(of("1-a 22-bb"), of("[$2:$1]")), of("[a:1] [bb:22]"));
    EXPECT_EQ(re.replace(of("1-a 22-bb"), of("<$0>")), of("<1-a> <22-bb>"));
    EXPECT_EQ(re.replace_first(of("1-a 22-bb"), of("x")), of("x 22-bb"));
    EXPECT_EQ(re.replace(of("1-a"), of("$$")), of("$"));
    EXPECT_EQ(re.replace(of("1-a"), of("$9")), of(""));
    EXPECT_EQ(compiled("(?<k>\\w+)=(?<v>\\w+)").replace(of("a=1;b=2"), of("${v}:${k}")),
              of("1:a;2:b"));

    auto comma = compiled("\\s*,\\s*");
    auto parts = comma.split(of("a ,b,  c"));
    ASSERT_EQ(parts.size(), 3u);
    EXPECT_EQ(piece_of(parts[0]), "a");
    EXPECT_EQ(piece_of(parts[1]), "b");
    EXPECT_EQ(piece_of(parts[2]), "c");
    EXPECT_EQ(comma.split(of("a,b,c"), 2).size(), 2u);
    EXPECT_EQ(piece_of(comma.split(of("a,b,c"), 2)[1]), "b,c");
    // a pattern of no width cuts between every code point
    auto every = compiled("x*").split(of("abc"));
    ASSERT_EQ(every.size(), 5u);
    EXPECT_EQ(piece_of(every[1]), "a");
    EXPECT_EQ(piece_of(every[3]), "c");
    EXPECT_EQ(compiled("x*").replace(of("abc"), of("-")), of("-a-b-c-"));
}

// The pieces of split at the boundaries: an empty pattern, matches at the
// text's start and end, a text that is a piece of a longer string, an empty
// text. The pieces' text is Python's re.split's (python3: re.split('',
// 'ŵw') == ['', 'ŵ', 'w', ''], re.split(',', ',a,b,') == ['', 'a', 'b', ''],
// re.split(',', '') == [''], re.split('', '') == ['', ''], re.split('a',
// 'a') == ['', '']). A piece with bytes holds the text's owner and lies in
// its bytes; an empty piece is the empty slice, owner and data() null, as
// every empty piece of a slice is (DESIGN 1025; split.md, Notes). Until
// package 1212 regex_fuzz checked every piece against the first one's owner
// (item 1368)
TEST(Regex_Tests, SplitPiecesAtTheBoundariesHoldTheTextOrNothing) {
    auto texts_of = [](const vector<string_slice>& pieces) {
        std::vector<std::string> out;
        for (const auto& p : pieces) {
            out.push_back(piece_of(p));
        }
        return out;
    };
    auto holds = [](const string_slice& piece, const string_slice& text) {
        if (piece.empty()) {
            return !piece.owner() && piece.data() == nullptr;
        }
        return piece.owner() == text.owner() && piece.data() >= text.data() &&
               piece.data() + piece.size() <= text.data() + text.size();
    };
    using pieces = std::vector<std::string>;

    // an empty pattern: a match before each code point and at the end
    string point = of("\xC5\xB4w");
    auto by_nothing = compiled("").split(point);
    EXPECT_EQ(texts_of(by_nothing), (pieces{"", "\xC5\xB4", "w", ""}));
    for (const auto& p : by_nothing) {
        EXPECT_TRUE(holds(p, point.as_slice()));
    }
    EXPECT_TRUE(by_nothing[1].data() == point.data());
    EXPECT_TRUE(by_nothing[2].data() == point.data() + 2);

    // matches at the start and at the end of a text that is a piece of a
    // longer string: the pieces with bytes hold that string's owner
    string whole = of("zz,a,b,zz");
    string_slice middle = whole.as_slice().subslice(2, 5);
    ASSERT_EQ(std::string_view(middle.data(), middle.size()), ",a,b,");
    auto by_comma = compiled(",").split(middle);
    EXPECT_EQ(texts_of(by_comma), (pieces{"", "a", "b", ""}));
    for (const auto& p : by_comma) {
        EXPECT_TRUE(holds(p, middle));
    }
    EXPECT_TRUE(by_comma[1].owner() == whole.as_slice().owner());
    EXPECT_TRUE(by_comma[1].data() == whole.data() + 3);
    EXPECT_TRUE(by_comma[2].data() == whole.data() + 5);
    EXPECT_EQ(texts_of(compiled("a").split(of("a"))), (pieces{"", ""}));

    // an empty text: one empty piece, or two around an empty match
    string none;
    auto of_none = compiled(",").split(none);
    EXPECT_EQ(texts_of(of_none), (pieces{""}));
    EXPECT_TRUE(holds(of_none[0], none.as_slice()));
    auto nothing_of_none = compiled("").split(none);
    EXPECT_EQ(texts_of(nothing_of_none), (pieces{"", ""}));
    EXPECT_TRUE(holds(nothing_of_none[0], none.as_slice()) && holds(nothing_of_none[1], none.as_slice()));
}

TEST(Regex_Tests, EveryMatchAsARange) {
    auto re = compiled("\\d+");
    vector<string> found;
    for (const auto& m : re.all(of("1 22 333"))) {
        found.push_back(of(std::string(m.text().data(), m.text().size())));
    }
    ASSERT_EQ(found.size(), 3u);
    EXPECT_EQ(found[0], of("1"));
    EXPECT_EQ(found[2], of("333"));
    EXPECT_EQ(re.count(of("1 22 333")), 3u);
    EXPECT_EQ(compiled("\\b").count(of("ab cd")), 4u);
    EXPECT_TRUE(re.all(of("no digits")).empty());
}

TEST(Regex_Tests, AMatchHoldsTheTextItWasFoundIn) {
    // The slice of a match holds the object the characters live in, so
    // the string it was found in may be gone
    optional<txt::match> kept;
    off_frame([&] {
        kept = compiled("\\w+").find(of("znaleziony tekst"));
    });
    collector::clear_stack();
    collector::force_collect(true);
    ASSERT_TRUE(kept.has_value());
    EXPECT_EQ(piece_of(kept->text()), "znaleziony");
}

// An empty group is a slice of the text at the place it matched, as one with
// bytes is: its data() less the subject's is where it stands, the position
// the match page promises for every group. A piece of a slice cut to nothing
// is the empty slice without an owner and with no place (DESIGN 1025), so
// the group is made at its place with the subject's owner (DESIGN 1068).
// The places are Python's: re.search("(a?)b", "xb").span(1) is (1, 1),
// re.search("x*$", "ab").span() is (2, 2), re.search("(x?)c", "abc").span(1)
// is (2, 2), re.search("(a?)", "").span(1) is (0, 0).
TEST(Regex_Tests, AnEmptyGroupStandsWhereItMatched) {
    auto at = [](const txt::match& m, const string_slice& piece) {
        return size_t(piece.data() - m.subject().data());
    };

    auto m = compiled("(a?)b").find(of("xb"));
    ASSERT_TRUE(m.has_value());
    auto g = m->group(1);
    ASSERT_TRUE(g.has_value());
    EXPECT_TRUE(g->empty());
    EXPECT_EQ(at(*m, *g), 1u);
    EXPECT_EQ(at(*m, (*m)[1]), 1u);
    EXPECT_EQ(at(*m, *m->group(0)), 1u);

    // A match of no width: text() and group(0) stand at begin_at()
    auto e = compiled("x*$").find(of("ab"));
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(e->begin_at(), 2u);
    EXPECT_TRUE(e->text().empty());
    EXPECT_EQ(at(*e, e->text()), 2u);
    EXPECT_EQ(at(*e, *e->group(0)), 2u);

    // A subject that is a piece of a string: the place is in the piece
    string whole = of("zzabc");
    string_slice tail = whole.as_slice().subslice(2);
    auto t = compiled("(x?)c").find(tail);
    ASSERT_TRUE(t.has_value());
    EXPECT_EQ(at(*t, *t->group(1)), 2u);
    EXPECT_EQ(size_t(t->group(1)->data() - whole.data()), 4u);

    // An empty text: the group stands at its start
    auto n = compiled("(a?)").find(of(""));
    ASSERT_TRUE(n.has_value());
    EXPECT_EQ(at(*n, *n->group(1)), 0u);

    // The empty group holds the text as the match does, so its place stays
    // a place in a live object after the match and the string are gone
    optional<string_slice> kept;
    uintptr_t base = 0;   // the text's address, hidden from the scan
    off_frame([&] {
        auto k = compiled("q(a?)").find(of("xyzq"));
        base = hide(k->subject().data());
        kept = *k->group(1);
    });
    collector::clear_stack();
    collector::force_collect(true);
    ASSERT_TRUE(kept.has_value());
    EXPECT_TRUE(kept->empty());
    EXPECT_TRUE(kept->owner() != nullptr);
    EXPECT_EQ(size_t(kept->data() - unhide(base)), 4u);
}

//------------------------------------------------------------------------------
// Where this engine and a backtracking one answer differently, and why.
// Both places are the same place: a repetition whose body can match
// nothing. Perl and Python stop such a loop the moment a turn of it
// consumes nothing, because that is how they keep from looping forever;
// a machine that carries every alternative at once has no such danger and
// instead drops the turn that consumed nothing, since another thread has
// already been at that instruction at this position. So the empty turn is
// not taken, and a wider one behind it is.
//
// The consequence is written down here rather than argued about: these are
// the answers this engine gives, they are stable, and they are the reason
// the generated oracle puts no quantifier on a body that can match
// nothing. RE2 and Go part company with Perl in the same place.
TEST(Regex_Tests, WhereThisPartsCompanyWithABacktrackingEngine) {
    // The whole match differs. (?:a*|b)* over "aab": the loop's first
    // branch matches nothing at position 2, so Perl stops there and
    // answers "aa"; here that turn is dropped and the second branch
    // takes the "b"
    EXPECT_EQ(piece_of(compiled("(?:a*|b)*").find(of("aab"))->text()), "aab");
    EXPECT_EQ(piece_of(compiled("(?:|a)*").find(of("aab"))->text()), "aa");

    // The group differs. Both engines match "aa" with (a*)*, but Perl
    // takes one more turn of the loop, matching nothing at 2, and the
    // group is left holding that; here the last turn that happened is
    // the one that matched
    auto m = compiled("(a*)*").find(of("aab"));
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(m->begin_at(), 0u);
    EXPECT_EQ(m->end_at(), 2u);
    EXPECT_EQ(m->group(1)->size(), 2u);

    // And what does not differ, which is the point of saying where it
    // does: a body that must consume something behaves everywhere alike
    EXPECT_EQ(piece_of(compiled("(?:a|b)*").find(of("aab"))->text()), "aab");
    EXPECT_EQ(piece_of(compiled("(a+)+").find(of("aab"))->text()), "aa");
}

//------------------------------------------------------------------------------
TEST(Regex_Tests, WhatIsRefusedAndWhy) {
    struct Case { const char* pattern; const char* says; };
    const Case refused[] = {
        {"(a)\\1",        "backreference"},
        {"(?<a>x)\\k<a>", "backreference"},
        {"(?P=a)",        "backreference"},
        {"foo(?=bar)",    "lookahead"},
        {"foo(?!bar)",    "lookahead"},
        {"(?<=foo)bar",   "lookahead"},
        {"(?<!foo)bar",   "lookahead"},
        {"(?>a+)b",       "atomic"},
        {"a++",           "possessive"},
        {"(?(1)a|b)",     "conditional"},
    };
    for (const auto& c : refused) {
        auto re = txt::regex::compile(of(c.pattern));
        ASSERT_FALSE(re.has_value()) << c.pattern;
        EXPECT_LT(re.error().offset(), std::string_view(c.pattern).size()) << c.pattern;   // a byte of the pattern
        std::string message(re.error().message().as_string_view());
        EXPECT_NE(message.find(c.says), std::string::npos) << c.pattern << " -> " << message;
        // and every one of them says why, in the same words
        EXPECT_TRUE(message.find("backtracking") != std::string::npos
                    || message.find("linear") != std::string::npos) << message;
    }
}

TEST(Regex_Tests, WhatElseIsRefused) {
    const char* bad[] = {
        "(", ")", "a)", "[a", "[]", "a\\", "\\q", "*a", "+a", "?a", "{2}", "a**",
        "a{2}{3}", "[z-a]", "[\\b]", "\\p", "\\p{Nope}", "\\x", "\\xZZ", "\\x{110000}",
        "\\x{D800}", "(?<1a>x)", "(?<a>x)(?<a>y)", "(?z)", "a{1001}", "a{3,2}",
    };
    for (const char* p : bad) {
        auto re = txt::regex::compile(of(p));
        EXPECT_FALSE(re.has_value()) << p;
        if (!re) {
            EXPECT_FALSE(re.error().message().empty()) << p;
        }
    }
    // and the ones that only look bad
    const char* good[] = {"a{b}", "a{", "}", "\\{", "\\.", "[a-]", "[-a]", "()", "(?:)", "|", "a|"};
    for (const char* p : good) {
        EXPECT_TRUE(txt::regex::compile(of(p)).has_value()) << p;
    }
}

TEST(Regex_Tests, ACountWithItsBoundsReversedSaysSo) {
    // {2,1} is a count, written the wrong way round: the message names
    // that, where it used to call the brace "not a count"
    for (const char* p : {"a{2,1}", "a{3,2}", "(ab){1000,999}"}) {
        auto re = txt::regex::compile(of(p));
        ASSERT_FALSE(re.has_value()) << p;
        std::string message(re.error().message().as_string_view());
        EXPECT_NE(message.find("reversed"), std::string::npos) << p << " -> " << message;
        EXPECT_EQ(message.find("not a count"), std::string::npos) << p << " -> " << message;
        EXPECT_EQ(re.error().offset(), std::string_view(p).find('{')) << p;
    }
}

TEST(Regex_Tests, APatternThatIsALiteralIsReadByTheCompiler) {
    // no compile(), no optional: the compiler has already read it
    txt::regex re("(?<n>\\d+)\\s*(?i:kg)");
    auto m = re.find(of("waga 75 KG"));
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(piece_of(*m->group("n")), "75");
    // txt::regex bad("(a)\\1"); would be an error of the compiler, which
    // is the point; there is no way to write that here and still build
}

//------------------------------------------------------------------------------
// The reason the engine is what it is. Each of these is a pattern a
// backtracking engine goes exponential on; here every one of them comes
// back in milliseconds, and the test measures rather than argues.
TEST(Regex_Tests, WhatABacktrackingEngineCannotFinish) {
    struct Case { const char* pattern; size_t n; char fill; const char* tail; };
    const Case cases[] = {
        {"(a+)+b",        30, 'a', "!"},
        {"(a|a)*b",       30, 'a', "!"},
        {"(a*)*b",        30, 'a', "!"},
        {"(x+x+)+y",      30, 'x', "!"},
        {"(a|ab)*c",      30, 'a', "!"},
        {"a?a?a?a{3}b",   30, 'a', "!"},
        {"(.*)*b",        40, 'a', "!"},
        {"((a)*)*b",      40, 'a', "!"},
    };
    // measured as growth in one run, not against the clock (RULES,
    // tests under load): half the text and the whole of it, about twice the
    // time; a backtracking engine takes 2^15 times as long or more. Times
    // under 0.1 ms count as 0.1 ms
    for (const auto& c : cases) {
        auto text_of = [&c](size_t n) {
            std::string text(n, c.fill);
            text += c.tail;
            return of(text);
        };
        auto re = compiled(c.pattern);
        EXPECT_FALSE(re.contains(text_of(c.n))) << c.pattern;
        SCOPED_TRACE(c.pattern);
        EXPECT_LINEAR(text_of, [&re](const string& t) { return re.contains(t); },
                      linearity::Options{.n = c.n / 2, .factor = 2, .max_ratio = 4, .max_n = c.n, .resolution = 1e-4});
    }

    // And the same pattern over a text four times longer costs about four
    // times as much, not a hundredth of the age of the universe
    auto re = compiled("(a+)+b");
    EXPECT_LINEAR([](size_t n) { return of(std::string(n, 'a')); }, [&re](const string& t) { return re.contains(t); },
                  linearity::Options{.n = 1000, .max_n = size_t(1) << 18, .repeats = 3});

    // A counted repetition is spelled out, so the program is bounded and
    // so is the work: the program and the text twice as long, four times
    // the work of the program over the text (n·m); 2^100 times backtracking
    struct counted_case {
        txt::regex re;
        string text;
    };
    auto counted_of = [](size_t n) {
        return counted_case{compiled("(?:a?){" + std::to_string(n) + "}a{" + std::to_string(n) + "}"), of(std::string(n, 'a'))};
    };
    EXPECT_TRUE(counted_of(200).re.full_match(counted_of(200).text));
    EXPECT_LINEAR(counted_of, [](const counted_case& c) { return c.re.full_match(c.text); },
                  linearity::Options{.n = 100, .factor = 2, .max_ratio = 8, .max_n = 200, .resolution = 1e-4});
}

// The same clock, held to the other half of the engine. Everything above
// asks what a text costs; this asks what a PATTERN costs, because the brake
// on spelling {n,m} out stood in the wrong place. MaxRegexInsts is raised
// where an instruction is written, so a body that writes none — (?:), (?i:),
// a group holding nothing but a flag — never reached it, and the turns
// multiplied through the nesting with nothing counting them:
// (?:(?:(?:(?:){1000}){1000}){1000}){1000} is forty bytes and 10^12 turns,
// and compile() did not come back. Three levels took 1.9 s, four took longer
// than anyone waited, and the depth limit of 200 allows 1000^200. That is
// the very denial of service this header refuses backreferences to prevent,
// moved from the match to the compile, and a pattern that arrives from
// outside the program goes through compile().
TEST(Regex_Tests, APatternThatCannotBeSpelledOut) {
    auto nest = [](int levels, const char* inner, const char* count) {
        std::string p = inner;
        for (int i = 0; i < levels; ++i) {
            p = "(?:" + p + count + ")";
        }
        return p + count;
    };
    // a body that emits nothing, which is what walks past the ceiling
    // Each compile against that of the same nest two levels deep (10^9
    // turns, compiled), not against the clock (RULES, tests under
    // load): a level more was 1000 times the turns (1.9 s at three levels),
    // now the brake stops the walk. Times under 0.1 ms count as 0.1 ms
    for (int levels : {2, 3, 4, 6, 10, 20}) {
        for (const char* inner : {"(?:)", "(?i:)", "(?:(?i))"}) {
            std::string p = nest(levels, inner, "{1000}");
            SCOPED_TRACE(p);
            const string base = of(nest(2, inner, "{1000}")), deep = of(p);
            auto re = txt::regex::compile(deep);
            if (levels >= 3) {
                EXPECT_FALSE(re.has_value()) << "a pattern of 1000^" << (levels + 1) << " turns compiled";
            }
            EXPECT_TIME_RATIO([&] { return txt::regex::compile(base).has_value(); }, [&] { return txt::regex::compile(deep).has_value(); },
                              10.0, linearity::Options{.repeats = 3, .resolution = 1e-4});
        }
    }
    // the exact-and-small road _flatten takes when it reads the required
    // run off the tree, which multiplies the same way and by itself: 8^12
    // against 8^4 before
    const string four = of(nest(4, "(?:)", "{8}"));
    for (int levels : {4, 8, 12}) {
        std::string p = nest(levels, "(?:)", "{8}");
        SCOPED_TRACE(p);
        const string deep = of(p);
        EXPECT_TIME_RATIO([&] { return txt::regex::compile(four).has_value(); }, [&] { return txt::regex::compile(deep).has_value(); },
                          10.0, linearity::Options{.repeats = 3, .resolution = 1e-4});
    }
    // and what must still compile, so the brake is not a new refusal: every
    // one of these spells out to exactly the same program it did before the
    // counter existed, which is the point — nothing that fits inside the
    // instruction ceiling can come near the turn budget
    struct Good { const char* pattern; size_t insts; };
    const Good good[] = {
        {"a{1000}", 1003},
        {"(?:ab){1000}", 2003},
        {"(?:abcde){1000}", 5003},
        {"a{0,1000}", 2003},
        {"(?:a?){200}a{200}", 603},
        {"(?:(?:(?:(?:(?:a){8}){8}){8}){2}){2}", 2051},    // 8*8*8*2*2 copies of 'a'
        {"(?:(?:(?:(?:(?:){8}){8}){8}){8}){8}", 3},
    };
    for (const auto& g : good) {
        SCOPED_TRACE(g.pattern);
        auto re = txt::regex::compile(of(g.pattern));
        ASSERT_TRUE(re.has_value()) << "the brake refused a pattern that fits";
        EXPECT_EQ(re->program_size(), g.insts);
    }
}

//------------------------------------------------------------------------------
TEST(Regex_Tests, TheOracleOnTheFirstMatch) {
    size_t cases = 0;
    size_t differ = 0;
    for (const auto& c : ucd::RegexFindCases) {
        auto re = txt::regex::compile(with_flags(c.flags, c.pattern));
        ASSERT_TRUE(re.has_value()) << c.pattern << " / " << c.flags
            << " -> " << std::string(re ? "" : std::string(re.error().message().as_string_view()));
        auto m = re->find(of(c.text));
        std::string got = m ? spans(*m) : "-";
        if (got != std::string(c.expect)) {
            if (++differ < 12) {
                ADD_FAILURE() << "pattern " << c.pattern << " flags '" << c.flags
                              << "' text '" << c.text << "' got " << got
                              << " want " << c.expect;
            }
        }
        ++cases;
    }
    EXPECT_EQ(cases, std::size(ucd::RegexFindCases));
    EXPECT_EQ(differ, 0u);
}

TEST(Regex_Tests, TheOracleOnEveryMatch) {
    for (const auto& c : ucd::RegexAllCases) {
        auto re = txt::regex::compile(with_flags(c.flags, c.pattern));
        ASSERT_TRUE(re.has_value()) << c.pattern;
        std::string got;
        for (const auto& m : re->all(of(c.text))) {
            if (!got.empty()) {
                got += ",";
            }
            got += std::to_string(m.begin_at()) + ":" + std::to_string(m.end_at());
        }
        ASSERT_EQ(got, std::string(c.expect))
            << "pattern " << c.pattern << " flags '" << c.flags << "' text '" << c.text << "'";
    }
}

TEST(Regex_Tests, TheOracleOnSplit) {
    for (const auto& c : ucd::RegexSplitCases) {
        auto re = txt::regex::compile(with_flags(c.flags, c.pattern));
        ASSERT_TRUE(re.has_value()) << c.pattern;
        std::string got;
        bool first = true;
        for (auto p : re->split(of(c.text))) {
            if (!first) {
                got += '\x01';
            }
            first = false;
            got += piece_of(p);
        }
        ASSERT_EQ(got, std::string(c.expect))
            << "pattern " << c.pattern << " flags '" << c.flags << "' text '" << c.text << "'";
    }
}

//------------------------------------------------------------------------------
// Random patterns and random texts through every entry point, to be run
// under the address and undefined-behaviour sanitizers: the cheap way to
// cover a parser, a compiler and a machine at once, which is what note 170
// found for the rest of the module. Nothing is compared here — the oracle
// above does that — only that nothing crashes and nothing is undefined.
TEST(Regex_Tests, Fuzz) {
    std::mt19937 rng(20260923);
    const char* atoms[] = {
        "a", "b", ".", "[ab]", "[^a]", "[a-c]", "\\d", "\\w", "\\s", "\\D", "\\W", "\\S",
        "\\b", "\\B", "^", "$", "\\A", "\\z", "\\p{L}", "\\P{Lu}", "\\p{Script=Greek}",
        "\u017c", "\\x41", "\\x{1F600}", "(", ")", "(?:", "(?<n>", "[", "]", "|", "*", "+",
        "?", "{2}", "{1,3}", "{2,}", "*?", "??", "\\", "(?i)", "(?-s:", "\\1", "(?=", "(?<=",
        "-", "\\n", "\\Q", "{", "}",
    };
    const char* points[] = {
        "a", "Z", "0", " ", "\n", "\u017c", "\u0414", "\u03c2", "\u00df", "\U0001F600",
        "\u0915\u093f", "\xC3", "\x80", "\xF0\x9F", "\u0000x", "\t", ".", "[", "\\",
    };
    size_t compiled_ok = 0;
    for (int round = 0; round < 4000; ++round) {
        std::string pattern;
        for (size_t i = 0, n = rng() % 12; i < n; ++i) {
            pattern += atoms[rng() % std::size(atoms)];
        }
        std::string text;
        for (size_t i = 0, n = rng() % 20; i < n; ++i) {
            text += points[rng() % std::size(points)];
        }
        auto re = txt::regex::compile(of(pattern));
        if (!re) {
            EXPECT_FALSE(re.error().message().empty());
            continue;
        }
        ++compiled_ok;
        string subject = of(text);
        re->contains(subject);
        re->full_match(subject);
        auto m = re->find(subject);
        if (m) {
            for (size_t g = 0; g <= m->group_count() + 1; ++g) {
                (void)m->group(g);
                (void)(*m)[g];
            }
            (void)m->group(of("n"));
        }
        size_t seen = 0;
        for (const auto& one : re->all(subject)) {
            (void)one.text();
            if (++seen > 200) {
                break;
            }
        }
        re->replace(subject, of("<$0|$1|${n}|$$>"));
        re->split(subject);
        re->split(subject, 3);
        if (!text.empty()) {
            re->find(subject, rng() % text.size());
        }
        re->find(subject, text.size() + 5);
    }
    EXPECT_GT(compiled_ok, 400u);
}

// The machine of a walk is a plain engine: it holds a reference to the
// program and a string_view over the characters, which are two raw pointers
// into managed memory, and a managed object is the one place such a pointer
// may not live. The collector said so — it classified the words as data and
// then found the addresses of live objects in them, and printed that on
// stderr in every build with assertions on, which is to say at the user.
//
// It never had to be managed to be safe. What keeps the program and the
// characters alive is the state and the text the iterator already carries
// beside it and copies with it, so the machine cannot outlive what it points
// into however the iterator is passed about. Shared rather than managed, and
// the collector has nothing of it to look at.
TEST(Regex_Tests, TheMachineOfAWalkIsNotAManagedObject) {
    auto re = compiled("l+");
    string text = of("hello hello hello hello");
    auto matches = re.all(text);
    // held open, so that a managed machine would be a LIVE managed object
    // and not merely one that had been collected by the time we looked
    auto it = matches.begin();
    ASSERT_NE(it, matches.end());
    for (const auto& s : collector::get_type_statistics()) {
        if (is_type(s.type, typeid(txt::detail::Matcher))) {   // by name: the library makes the machine (type_name.h)
            ADD_FAILURE() << "the machine is a managed object again: "
                          << s.live_objects << " live";
        }
    }
    // and the lifetime the change rests on: a copy of an iterator walks on
    // after the range it came from is gone, because it holds the text and
    // the state itself
    size_t walked = 0;
    {
        auto copy = matches.begin();
        auto last = matches.end();
        for (auto one = copy; one != last; ++one) {
            ++walked;
        }
    }
    EXPECT_EQ(walked, 4u);
    // a walk over a text that is a temporary, which is what the slice is for
    size_t over_temporary = 0;
    for (const auto& one : re.all(of(std::string("hello hello")))) {
        EXPECT_EQ(piece_of(one.text()), "ll");
        ++over_temporary;
    }
    EXPECT_EQ(over_temporary, 2u);
    collector::clear_stack();
    collector::force_collect();
}

// A group number in a replacement is read a digit at a time into a size_t,
// and a size_t wraps. $9223372036854775808 doubled to nothing and the test
// `2 * group + 1 < ncap` then read 1 < ncap and put the whole match in;
// ${9223372036854775809} landed on 3 and put group one in. Neither is out of
// bounds — if 2*group + 1 is below ncap then so is 2*group — so nothing
// crashed and nothing ever would have: it simply substituted a group nobody
// named, where the documented answer is that a group the pattern does not
// have puts nothing in.
TEST(Regex_Tests, AGroupNumberInAReplacementCannotWrap) {
    auto re = compiled("(b)");
    string text = of("abc");
    struct Case { const char* with; const char* want; };
    const Case cases[] = {
        {"[$0]", "a[b]c"},
        {"[$1]", "a[b]c"},
        {"[$2]", "a[]c"},
        {"[${1}]", "a[b]c"},
        // 2^63: 2*group wrapped to 0, so this used to give the whole match
        {"[$9223372036854775808]", "a[]c"},
        // 2^64: wrapped to 0 outright, the whole match again
        {"[$18446744073709551616]", "a[]c"},
        // 2^63 + 1: 2*group wrapped to 2, which is group one
        {"[${9223372036854775809}]", "a[]c"},
        {"[$99999999999999999999]", "a[]c"},
        {"[$251]", "a[]c"},                       // one past the engine's limit
        {"[${18446744073709551617}]", "a[]c"},
        {"[$000000000000000000001]", "a[b]c"},    // leading zeros are still group one
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.with);
        EXPECT_EQ(piece_of(re.replace(text, of(c.with)).as_slice()), std::string(c.want));
    }
    // and the same through a pattern that really does have many groups, so
    // that holding the number down does not lose one that exists
    std::string many;
    for (int i = 0; i < 250; ++i) many += "(a)";
    auto wide = compiled(many.c_str());
    string as = of(std::string(250, 'a'));
    EXPECT_EQ(piece_of(wide.replace(as, of("$1$250")).as_slice()), "aa");
    EXPECT_EQ(piece_of(wide.replace(as, of("$251")).as_slice()), "");
}

// The matcher carved its two thread lists out of one instruction per row,
// and a row is 2*(groups+1) words of group slots. But _add only ever appends
// an instruction that reads a code point — jump, split, save and check it
// walks through without storing — so the list is as long as Program::listed
// and no longer, and the rows for the rest were allocated, zeroed and never
// touched. A pattern of 250 groups spelled out to 19003 instructions asked
// for 145.6 MB and one find() over a five-byte text took 10.3 ms, nearly all
// of it the memset inside make_unique.
//
// The bound has to be exactly right: a list grows no further than it, and
// the first rows of both lists sit inside the matcher's one block, where a
// list run over its end is not seen by any sanitizer. It holds because list.size
// rises only in that one branch and because a pc already carrying the list's
// stamp is skipped, and the stamp is one per list however many times _add is
// called into it — so each such instruction is counted at most once.
TEST(Regex_Tests, AThreadListIsAsLongAsWhatCanStandInIt) {
    auto program_of = [](const char* pattern) {
        txt::detail::RegexTree tree;
        EXPECT_FALSE(bool(txt::detail::RegexParser(pattern).parse(tree)));
        txt::detail::Program prog;
        EXPECT_FALSE(bool(txt::detail::RegexCompiler(tree, prog).compile()));
        return prog;
    };
    const char* patterns[] = {
        "zyzykot", "\\bzyzykot\\b", "[0-9]+", "kot|pies|ryba",
        "(\\d{4})-(\\d{2})-(\\d{2})", "(\\w+)@(\\w+)\\.(com|pl)",
        "zyz.*kot", "(a+)+b", "((((((a))))))+x", "(?:a|b|c|d|e|f|g|h){20}",
        "(?:)", "a", "(?:a|b)*",
    };
    for (const char* p : patterns) {
        SCOPED_TRACE(p);
        auto prog = program_of(p);
        // counted again here rather than trusted: only these four opcodes
        // ever reach the branch that lengthens a list
        uint32_t counted = 0;
        for (const auto& i : prog.insts) {
            if (i.op == txt::detail::Opcode::literal || i.op == txt::detail::Opcode::klass
                || i.op == txt::detail::Opcode::any || i.op == txt::detail::Opcode::match) {
                ++counted;
            }
        }
        EXPECT_EQ(prog.listed, counted ? counted : 1u);
        EXPECT_LE(prog.listed, prog.insts.size());
        EXPECT_GE(prog.listed, 1u);
    }

    // and a pattern built to fill the list: twenty branches all alive at the
    // same position, over a text that keeps every one of them alive, asked
    // through the anchored road and the unanchored one so that a list run
    // over its end would show as a wrong answer and not only as a crash
    auto re = compiled("(?:a|aa|aaa|aaaa|aaaaa|aaaaaa|aaaaaaa|aaaaaaaa)+b");
    EXPECT_TRUE(re.full_match(of(std::string(64, 'a') + "b")));
    EXPECT_TRUE(re.contains(of("xxx" + std::string(64, 'a') + "byyy")));
    EXPECT_FALSE(re.contains(of(std::string(64, 'a'))));
    auto groups = compiled("(a)(a)(a)(a)(a)(a)(a)(a)(a)(a)|(b)");
    auto m = groups.find(of("aaaaaaaaaa"));
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(m->group_count(), 11u);
    EXPECT_TRUE(m->group(1).has_value());
    EXPECT_FALSE(m->group(11).has_value());
}

// Program::listed is what a thread list COULD reach, and the lists were
// sized by it: rows of 2*(groups+1) words each, so the pattern of the limits —
// 250 groups spelled out to 19003 instructions — asked for 146 MB with every
// find(), five bytes of text or not. A list holds the instructions reachable
// at one position without reading a code point, and for nearly every pattern
// that is a handful, so the lists start at sixteen rows inside the matcher's
// block and move to a block of listed rows the one time they run out.
//
// Three things are held here. That the pattern of the limits takes its
// sixteen rows and no more over a text that keeps nothing alive. That a
// search which does keep hundreds of threads alive gets the rows it needs,
// and no more than listed. And that the group positions come through the
// move whole: a match whose groups were written while the list was sixteen
// rows long and read after it had moved.
TEST(Regex_Tests, AThreadListHoldsWhatASearchReaches) {
    auto program_of = [](const std::string& pattern) {
        txt::detail::RegexTree tree;
        EXPECT_FALSE(bool(txt::detail::RegexParser(pattern).parse(tree)));
        txt::detail::Program prog;
        EXPECT_FALSE(bool(txt::detail::RegexCompiler(tree, prog).compile()));
        txt::detail::KeptProgram kept;   // what a regex keeps and a machine reads
        kept.assign(prog);
        return kept;
    };
    std::string widest;
    for (int i = 0; i < 250; ++i) widest += "(a?)";
    for (int i = 0; i < 18; ++i) widest += "b{1000}";
    auto prog = program_of(widest);
    ASSERT_GT(prog.listed, 18000u);
    const size_t ncap = 2 * 251;
    std::vector<size_t> caps(ncap);

    std::string hello = "hello";
    txt::detail::Matcher idle(prog, std::string_view(hello), ncap);
    EXPECT_FALSE(idle.run(0, caps.data()));
    EXPECT_LE(idle.list_rows(), 16u) << "the lists are sized by the program again";

    // 250 optional a's and one b stand in the list at every position, and
    // every b read keeps one more thread alive: some five hundred rows, far
    // from the eighteen thousand the program could fill
    // Their 502 slots a row would pass the lists' budget (1 MiB here): the
    // search goes in passes (close-txt T11), the lists given back
    std::string bs = "hello" + std::string(300, 'b');
    txt::detail::Matcher busy(prog, std::string_view(bs), ncap);
    EXPECT_FALSE(busy.run(0, caps.data()));
    EXPECT_TRUE(busy.staged());
    EXPECT_LE(busy.list_rows(), 16u);
    EXPECT_FALSE(compiled(widest).find(of(bs)).has_value());

    // thirty groups written at position 2, a counted repetition that keeps
    // one thread for every b it has read, and a match read out at the end
    std::string grouped;
    for (int i = 0; i < 30; ++i) grouped += "(a?)";
    grouped += "(b{1,200})c";
    std::string text = "zz" + std::string(150, 'b') + "c";
    std::string want = "2:153";
    for (int i = 0; i < 30; ++i) want += ";2:2";
    want += ";2:152";
    auto m = compiled(grouped).find(of(text));
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(spans(*m), want);
    auto small = program_of(grouped);
    txt::detail::Matcher grown(small, std::string_view(text), 2 * 32);
    std::vector<size_t> held(2 * 32);
    ASSERT_TRUE(grown.run(0, held.data()));
    EXPECT_GT(grown.list_rows(), 64u) << "the test no longer moves the lists";
    EXPECT_LE(grown.list_rows(), size_t(small.listed));
}

// The visit stamps are a 32-bit counter and a counter runs out.
//
// _gen holds zero for an instruction nobody has stood on yet, and _add drops
// a thread whose instruction already carries this list's stamp. So the moment
// the counter came back round to zero, every instruction NOT yet visited read
// as "already here at this position" and was dropped — and an instruction
// behind a literal the text only reaches late is exactly such an instruction.
// The matcher is kept for a whole walk and the counter climbs once per run()
// and once per position, so all(), replace(), split() and count() over a text
// of a couple of gigabytes reached it, and matches simply stopped being found
// with nothing said.
//
// Two billion positions is not a test, so the matcher takes the stamp it
// starts from and the test starts it sixteen below the wrap. The pattern is
// the one that shows it: `literal b` is first walked two positions after the
// first 'q', so sweeping where the 'q' stands sweeps the wrap across that
// first visit. The walk is the one all() makes — one matcher, run() called
// from one position after another.
TEST(Regex_Tests, TheVisitStampsRunOut) {
    txt::detail::RegexTree tree;
    ASSERT_FALSE(bool(txt::detail::RegexParser("(?s).q.b").parse(tree)));
    txt::detail::Program compiled_prog;
    ASSERT_FALSE(bool(txt::detail::RegexCompiler(tree, compiled_prog).compile()));
    txt::detail::KeptProgram prog;   // what a regex keeps and a machine reads
    prog.assign(compiled_prog);

    auto walk = [&prog](const std::string& text, uint32_t seed) {
        txt::detail::Matcher machine(prog, std::string_view(text), 2, seed);
        size_t caps[2];
        size_t found = 0;
        size_t from = 0;
        while (from <= text.size() && machine.run(from, caps)) {
            ++found;
            from = caps[1] > caps[0] ? caps[1] : caps[1] + 1;
        }
        return found;
    };

    for (int lead = 0; lead < 80; ++lead) {
        std::string text(size_t(lead), 'a');
        text += "aqxb";
        SCOPED_TRACE("lead=" + std::to_string(lead));
        // the counter sixteen below the wrap, so the sweep crosses it
        EXPECT_EQ(walk(text, 0xFFFFFFF0u), 1u) << "the match went missing as the stamps wrapped";
        // and the ordinary counter agrees, so the seed is not doing the work
        EXPECT_EQ(walk(text, 0u), 1u);
    }

    // the wrap itself, asked directly: a counter that comes back to zero
    // must not read as the mark of an instruction nobody has visited
    std::string text = "aaaaaaaaaaaaaaaaaaaaaqxb";
    for (uint32_t seed : {0xFFFFFF00u, 0xFFFFFFF0u, 0xFFFFFFFEu, 0xFFFFFFFFu}) {
        SCOPED_TRACE(seed);
        EXPECT_EQ(walk(text, seed), 1u);
    }
}

// A fold class is not always the code point, its lower and its upper.
// equal_fold asks whether the two lowers agree or the two uppers do, so 'k'
// holds U+212A the Kelvin sign and 's' holds U+017F the long s (U+0130 and
// U+0131 fold to themselves alone since the audit of 2026-10-09, core-
// containers 2) — and the set of bytes a match may begin with was built from three
// members of the class instead of all of them. The symptom was the sharpest
// one a search engine can have: matches() said yes and contains() said no
// about the same text, because only the unanchored road consults that set.
// Every pair goes both ways — the one code point in the pattern and the
// other in the text, then the other way about — and through every entry
// point, since find, count, replace, split and all take the road contains
// takes and matches does not.
TEST(Regex_Tests, AFoldClassLargerThanThreeCodePoints) {
    struct Pair {
        const char* one;
        const char* other;
        const char* name;
    };
    const Pair Pairs[] = {
        {"k", "\xE2\x84\xAA", "k / U+212A KELVIN SIGN"},
        {"s", "\xC5\xBF",     "s / U+017F LONG S"},
        {"\xC3\x9F", "\xE1\xBA\x9E", "U+00DF / U+1E9E SHARP S"},
        {"\xC3\x85", "\xE2\x84\xAB", "U+00C5 / U+212B ANGSTROM SIGN"},
        {"\xCE\xA9", "\xE2\x84\xA6", "U+03A9 / U+2126 OHM SIGN"},
        {"\xCF\x83", "\xCF\x82",     "U+03C3 / U+03C2 FINAL SIGMA"},
    };
    for (const auto& pair : Pairs) {
        for (int turn = 0; turn < 2; ++turn) {
            const char* in_pattern = turn ? pair.other : pair.one;
            const char* in_text = turn ? pair.one : pair.other;
            SCOPED_TRACE(std::string(pair.name) + (turn ? " (reversed)" : ""));
            auto re = txt::regex::compile(with_flags("i", in_pattern));
            ASSERT_TRUE(re.has_value());
            // the anchored road: this always worked, and is what the rest
            // of the class has to agree with
            ASSERT_TRUE(re->full_match(of(in_text))) << "the machine does not fold these at all";
            string subject = of(std::string("a ") + in_text + " b");
            EXPECT_TRUE(re->contains(subject));
            auto m = re->find(subject);
            ASSERT_TRUE(m.has_value());
            EXPECT_EQ(piece_of(m->text()), std::string(in_text));
            EXPECT_EQ(re->count(subject), 1u);
            EXPECT_EQ(piece_of(re->replace(subject, of("#")).as_slice()), "a # b");
            EXPECT_EQ(re->split(subject).size(), 2u);
            size_t walked = 0;
            for (const auto& one : re->all(subject)) {
                EXPECT_EQ(piece_of(one.text()), std::string(in_text));
                ++walked;
            }
            EXPECT_EQ(walked, 1u);
        }
    }
}

// The sweep that makes the ASCII half of a fold class exact stops at
// AsciiFoldLimit rather than walking the million code points of Unicode at
// every translation unit. Nothing above it may fold into ASCII, or the sweep
// would miss a member and the fault above would be back for that code point.
// This is the test that does walk all of them.
TEST(Regex_Tests, NothingAboveTheFoldLimitReachesIntoAscii) {
    size_t below = 0;
    char32_t highest = 0;
    for (char32_t c = 0x80; c <= 0x10FFFF; ++c) {
        if (c >= 0xD800 && c <= 0xDFFF) {
            continue;
        }
        if (unicode::to_lower(c) < 0x80 || unicode::to_upper(c) < 0x80) {
            highest = c;
            EXPECT_LT(c, txt::detail::AsciiFoldLimit)
                << "U+" << std::hex << uint32_t(c) << " folds into ASCII above the limit";
            if (c < txt::detail::AsciiFoldLimit) {
                ++below;
            }
        }
    }
    // U+0130, U+0131, U+017F and U+212A, the highest of them the Kelvin sign
    EXPECT_EQ(below, 4u);
    EXPECT_EQ(uint32_t(highest), 0x212Au);
    // and the four ASCII code points the last two reach under equal_fold,
    // and no others: U+0130 and U+0131 fold to themselves alone
    size_t marked = 0;
    for (char32_t a = 0; a < 128; ++a) {
        bool bit = (txt::detail::AsciiFoldsOutside[a >> 6] >> (a & 63)) & 1;
        bool real = false;
        for (char32_t c = 0x80; c < txt::detail::AsciiFoldLimit; ++c) {
            if (unicode::equal_fold(a, c)) {
                real = true;
                break;
            }
        }
        EXPECT_EQ(bit, real) << "U+" << std::hex << uint32_t(a);
        marked += bit ? 1 : 0;
    }
    EXPECT_EQ(marked, 4u);   // k K s S
}

// The narrow set is the whole reason an unanchored search is quick — a
// pattern whose first byte is rare skips whole runs of the text — so the fix
// must not widen it for a pattern that names none of the six. (?i) over
// plain letters still says two bytes, not every byte above U+007F.
TEST(Regex_Tests, TheFoldFixDoesNotBluntTheOrdinaryPattern) {
    auto program_of = [](const char* pattern) {
        txt::detail::RegexTree tree;
        EXPECT_FALSE(bool(txt::detail::RegexParser(pattern).parse(tree)));
        txt::detail::Program prog;
        EXPECT_FALSE(bool(txt::detail::RegexCompiler(tree, prog).compile()));
        return prog;
    };
    auto lead_bytes = [](const txt::detail::Program& p) {
        size_t n = 0;
        for (size_t b = 0; b < 256; ++b) {
            n += p.may_begin_with(uint8_t(b)) ? 1 : 0;
        }
        return n;
    };
    auto plain = program_of("(?i)zyzykot");
    EXPECT_TRUE(plain.first_known);
    EXPECT_EQ(lead_bytes(plain), 2u);            // 'z' and 'Z', as before the fix
    EXPECT_TRUE(plain.may_begin_with('z'));
    EXPECT_TRUE(plain.may_begin_with('Z'));
    // one of the six, and the set has to open up to every lead byte
    auto wide = program_of("(?i)kot");
    EXPECT_TRUE(wide.first_known);
    EXPECT_TRUE(wide.may_begin_with('k'));
    EXPECT_TRUE(wide.may_begin_with('K'));
    EXPECT_TRUE(wide.may_begin_with(0xE2));      // U+212A begins with this
    // and a pattern with no folding at all is untouched
    EXPECT_EQ(lead_bytes(program_of("zyzykot")), 1u);
}

// Found by tests/txt/fuzz/regex_fuzz.cpp: find from a byte inside a code
// point searched from there, reading the rest of the character as a
// broken one of its own, so an empty pattern matched between the two
// bytes of "\u0174" and '.' took its second byte. The walk is over code
// points and a match never begins inside one: the search starts at the
// next. A byte that is not part of a whole character (ill-formed UTF-8)
// is one of its own, as everywhere in the engine, and a search may start
// on it
TEST(Regex_Tests, ASearchFromInsideACodePointStartsAtTheNext) {
    string text = of("\u0174w\U0001F600x");    // 2 + 1 + 4 + 1 bytes
    auto empty = compiled("");
    auto any = compiled(".");
    struct Case { size_t from; size_t at; };
    for (Case c : {Case{1, 2}, Case{2, 2}, Case{4, 7}, Case{5, 7}, Case{6, 7}, Case{7, 7}}) {
        auto m = empty.find(text, c.from);
        ASSERT_TRUE(m.has_value()) << c.from;
        EXPECT_EQ(m->begin_at(), c.at) << c.from;
        auto one = any.find(text, c.from);
        ASSERT_TRUE(one.has_value()) << c.from;
        EXPECT_EQ(one->begin_at(), c.at) << c.from;
    }
    EXPECT_EQ(any.find(text, 1)->end_at(), 3u);              // 'w', not the half of the letter
    // ill-formed: a lone continuation byte, a lead byte cut short
    string broken = of("a\x80\xC5" "b");
    EXPECT_EQ(empty.find(broken, 1)->begin_at(), 1u);
    EXPECT_EQ(empty.find(broken, 2)->begin_at(), 2u);
    EXPECT_EQ(any.find(broken, 2)->end_at(), 3u);
}

// The boundaries of find from a place (DESIGN 408)
TEST(Regex_Tests, ASearchFromAPlaceAtItsBoundaries) {
    auto empty = compiled("");
    auto any = compiled(".");
    // the empty text: a search from its end finds the empty match, one
    // past it nothing
    EXPECT_EQ(empty.find(string(), 0)->begin_at(), 0u);
    EXPECT_FALSE(empty.find(string(), 1).has_value());
    EXPECT_FALSE(any.find(string(), 0).has_value());
    // one code point of four bytes: every byte inside it starts at its end
    string one = of("\U0001F600");
    for (size_t from : {1u, 2u, 3u, 4u}) {
        EXPECT_EQ(empty.find(one, from)->begin_at(), 4u) << from;
        EXPECT_FALSE(any.find(one, from).has_value()) << from;
    }
    EXPECT_EQ(any.find(one, 0)->end_at(), 4u);
    // the limits of the place
    EXPECT_FALSE(empty.find(one, 5).has_value());
    EXPECT_FALSE(empty.find(one, size_t(-1)).has_value());
    // out of the specification: a sequence cut short at the end, and a
    // lead byte with no continuation, are bytes of their own
    string cut = of("a\xF0\x9F");
    EXPECT_EQ(any.find(cut, 1)->begin_at(), 1u);
    EXPECT_EQ(any.find(cut, 2)->begin_at(), 2u);
    EXPECT_EQ(empty.find(cut, 3)->begin_at(), 3u);
    // a slice that begins inside a code point: the place is the slice's,
    // and nothing before the slice is read to place it
    string whole = of("\u0174w");
    auto tail = whole.as_slice().subslice(1, 2);
    EXPECT_EQ(any.find(tail, 0)->end_at(), 1u);              // the lone continuation byte
    EXPECT_EQ(any.find(tail, 1)->begin_at(), 1u);
    // the text the pattern itself is written in
    auto self = compiled("\u0174|.");                      // C5 B4 | .
    EXPECT_EQ(self.find(self.pattern(), 1)->begin_at(), 2u);
    // a regex moved from is still one to ask, as a copy is
    auto from = compiled("w");
    auto to = std::move(from);
    EXPECT_EQ(to.find(whole, 1)->begin_at(), 2u);
    EXPECT_EQ(from.find(whole, 1)->begin_at(), 2u);   // NOLINT(bugprone-use-after-move)
}

// Found by tests/txt/fuzz/regex_fuzz.cpp: "�|x" over "\xFF" was a full
// match and contained no match. The walk reads a byte of an ill-formed
// sequence as U+FFFD, as Go's regexp does, so a U+FFFD in the pattern
// (written so, or as a byte that is not UTF-8) matches it; the shortcuts
// that skip the text by its bytes — the run every match must contain, the
// bytes a match can begin with — took U+FFFD for its three bytes EF BF BD
// and passed over every ill-formed byte. Every road now agrees
TEST(Regex_Tests, AnIllFormedByteIsTheReplacementCharacterOnEveryRoad) {
    struct Case { const char* pattern; const char* text; size_t count; };
    const Case cases[] = {
        {"�", "\xFF", 1},
        {"�", "a\xFF", 1},
        {"�|x", "\xFF", 1},
        {"\xFF", "\xFF", 1},                       // a pattern byte that is not UTF-8
        {"\xA0|\xFF\xFF", "\xFF\xFF", 2},
        {"\\x{FFFD}", "\xE2\x82", 2},              // a sequence cut short: a byte at a time
        {"a�" "b", "xa\x80" "b", 1},
        {"�+", "\x80\x81�", 1},
        {"�", "�", 1},                   // and the character itself, as before
    };
    for (const auto& c : cases) {
        auto re = compiled(c.pattern);
        string text = of(c.text);
        EXPECT_EQ(re.count(text), c.count) << c.pattern;
        EXPECT_TRUE(re.contains(text)) << c.pattern;
        EXPECT_TRUE(re.find(text).has_value()) << c.pattern;
    }
    EXPECT_TRUE(compiled("�").full_match(of("\xFF")));
    EXPECT_TRUE(compiled("�|x").full_match(of("\xFF")));
    EXPECT_TRUE(compiled("�{2}").full_match(of("\xE2\x82")));
    EXPECT_EQ(compiled("�").replace(of("a\xFF" "b\xC5"), of("?")).as_string_view(), "a?b?");
    EXPECT_EQ(compiled("�").split(of("a\xFF" "b")).size(), 2u);
    // what holds no U+FFFD still passes ill-formed bytes over
    EXPECT_FALSE(compiled("a").contains(of("\xFF")));
    EXPECT_EQ(compiled("ab").count(of("\xFF" "ab\x80" "ab")), 2u);
}

// The boundaries of U+FFFD against ill-formed bytes (DESIGN 408)
TEST(Regex_Tests, TheReplacementCharacterAtItsBoundaries) {
    auto re = compiled("�");
    // nothing, and a pattern that may take nothing
    EXPECT_FALSE(re.contains(string()));
    EXPECT_EQ(compiled("�?").count(of("\xFF")), 2u);   // the byte, then the empty end
    // the longest run: ten thousand ill-formed bytes, each its own match,
    // and one match of them all
    std::string bytes(10000, '\xFF');
    EXPECT_EQ(re.count(of(bytes)), 10000u);
    EXPECT_TRUE(compiled("�+").full_match(of(bytes)));
    // in linear time as growth, not against the clock (RULES, tests under load)
    EXPECT_LINEAR([](size_t n) { return of(std::string(n, '\xFF')); }, [&re](const string& b) { return re.count(b); },
                  linearity::Options{.n = 2500, .max_n = size_t(1) << 18, .repeats = 3});
    // literals on either side keep their run of bytes
    EXPECT_TRUE(compiled("abc�def").contains(of("xxabc\x80" "def")));
    EXPECT_FALSE(compiled("abc�def").contains(of("xxabc\x80" "deg")));
    // the pattern over the text it is written in: a byte that is not UTF-8
    auto self = compiled("\xFF");
    EXPECT_EQ(self.count(self.pattern()), 1u);
    // a slice that cuts a character: the bytes left of it are ill-formed
    string whole = of("żż");
    EXPECT_EQ(re.count(whole.as_slice().subslice(1, 3)), 1u);   // the lone continuation of the first
    EXPECT_EQ(re.count(whole.as_slice().subslice(0, 3)), 1u);   // the lead of the second, cut short
    // a regex moved from still agrees
    auto from = compiled("�|x");
    auto to = std::move(from);
    EXPECT_TRUE(to.contains(of("\xFF")));
    EXPECT_TRUE(from.contains(of("\xFF")));   // NOLINT(bugprone-use-after-move)
}

// DESIGN 408: the engine's limits at their edge and one past it, a default
// match and range, the groups at their count and one past it, the empty
// text through every operation, and the iterator copied and moved from
namespace {
    // a = std::move(a) without the compiler's warning about it
    template<class T>
    void move_into_itself(T& a) {
        T& same = a;
        a = std::move(same);
    }
}

TEST(Regex_Tests, TheEdges) {
    // Limits: {1000} and 250 groups and 200 levels compile, one more does not
    EXPECT_TRUE(txt::regex::compile(of("a{1000}")).has_value());
    EXPECT_TRUE(txt::regex::compile(of("a{0,1000}")).has_value());
    EXPECT_FALSE(txt::regex::compile(of("a{0,1001}")).has_value());
    std::string groups;
    for (int i = 0; i < 250; ++i) {
        groups += "()";
    }
    EXPECT_TRUE(txt::regex::compile(of(groups)).has_value());
    EXPECT_FALSE(txt::regex::compile(of(groups + "()")).has_value());
    // the program's ceiling, 20 000 instructions (MaxRegexInsts) after
    // {n,m} is spelled out: a literal is one, and a pattern three more
    // (a{1000} is 1 003, above), so 19 x 1 000 + 997 a's are 20 000 and
    // one more a is refused, as a limit, at compile (fix-fuzz-five B8:
    // every compile is bounded so; JSONPath bounds a query's sum)
    auto ceiling = txt::regex::compile(of("(?:a{1000}){19}a{997}"));
    ASSERT_TRUE(ceiling.has_value());
    EXPECT_EQ(ceiling->program_size(), 20000u);
    EXPECT_FALSE(txt::regex::compile(of("(?:a{1000}){19}a{998}")).has_value());
    // a caller's ceiling on the compiler's steps (fix-fuzz-five B9; the
    // public compile has none past its own turn and visit limits, so what
    // compiles today still does): a body that writes nothing turns without
    // an instruction, (((?:){46}){46}){46} a program of 3 in 199 001 steps;
    // at that ceiling it compiles; under half of it it is refused as too
    // large, having stopped there (the step past the ceiling its last)
    {
        txt::detail::RegexCost cost;
        auto turning = txt::detail::RegexAccess::compile(of("(?:(?:(?:){46}){46}){46}"), 20000, ~size_t(0), cost);
        ASSERT_TRUE(turning.has_value());
        EXPECT_EQ(turning->program_size(), 3u);
        const size_t all = cost.steps;
        EXPECT_GT(all, 97336u);   // 46^3 turns, and the visits
        EXPECT_TRUE(txt::detail::RegexAccess::compile(of("(?:(?:(?:){46}){46}){46}"), 20000, all, cost).has_value());
        auto short_of = txt::detail::RegexAccess::compile(of("(?:(?:(?:){46}){46}){46}"), 20000, all / 2, cost);
        ASSERT_FALSE(short_of.has_value());
        EXPECT_EQ(short_of.error().fault, txt::detail::RegexFault::too_large);
        EXPECT_LE(cost.steps, all / 2 + 1);
        EXPECT_TRUE(cost.over);   // the caller's ceiling, not the engine's
        EXPECT_TRUE(txt::regex::compile(of("(?:(?:(?:){46}){46}){46}")).has_value());
    }
    EXPECT_TRUE(txt::regex::compile(of(groups + "(?:)")).has_value());     // a group that does not capture is not counted
    auto deep = [](size_t n) { return std::string(n, '(') + "a" + std::string(n, ')'); };
    EXPECT_TRUE(txt::regex::compile(of(deep(200))).has_value());
    EXPECT_FALSE(txt::regex::compile(of(deep(201))).has_value());
    auto refused = txt::regex::compile(of(std::string(100000, '(')));
    ASSERT_FALSE(refused.has_value());
    EXPECT_LT(refused.error().offset(), 100000u);
    auto brackets = txt::regex::compile(of(std::string(100000, '[')));
    EXPECT_FALSE(brackets.has_value());
    // A pattern cut in every place it can be cut is refused or read, never more
    std::string full = "(?<name>a[b-d]{2,3}|\\p{L}+?)\\b(?i:x)";
    for (size_t n = 0; n <= full.size(); ++n) {
        auto re = txt::regex::compile(of(full.substr(0, n)));
        if (!re) {
            EXPECT_LE(re.error().offset(), n) << n;
        }
    }

    // A default match: no text, no groups, no names
    txt::match none;
    EXPECT_TRUE(none.empty());
    EXPECT_EQ(none.begin_at(), 0u);
    EXPECT_EQ(none.text().size(), 0u);
    EXPECT_EQ(none.group_count(), 0u);
    EXPECT_EQ(none.group(0)->size(), 0u);
    EXPECT_FALSE(none.group(1).has_value());
    EXPECT_FALSE(none.group("x").has_value());
    EXPECT_EQ(none[7].size(), 0u);

    // The groups at their count and one past it, one that took no part,
    // and a name nobody gave
    auto re = compiled("(a)|(?<b>b)");
    auto m = re.find(of("a"));
    ASSERT_TRUE(m);
    EXPECT_EQ(m->group_count(), 2u);
    EXPECT_EQ(piece_of(*m->group(1)), "a");
    EXPECT_FALSE(m->group(2).has_value());                   // took no part
    EXPECT_FALSE(m->group(3).has_value());                   // past the count
    EXPECT_FALSE(m->group(npos).has_value());
    EXPECT_FALSE(m->group("c").has_value());
    EXPECT_FALSE(m->group("").has_value());
    EXPECT_EQ((*m)[2].size(), 0u);
    EXPECT_EQ(re.group_index(of("b")), 2u);
    EXPECT_FALSE(re.group_index(of("a")).has_value());
    EXPECT_FALSE(re.group_index(string()).has_value());
    // more groups than the inline room of a match: copied and assigned whole
    std::string twelve;
    for (int i = 0; i < 12; ++i) {
        twelve += "(.)";
    }
    auto wide = compiled(twelve);
    auto hit = wide.find(of("abcdefghijkl"));
    ASSERT_TRUE(hit);
    txt::match copy = *hit;
    txt::match assigned;
    assigned = copy;
    assigned = assigned;                                      // NOLINT: assigned to itself
    EXPECT_EQ(piece_of(*assigned.group(12)), "l");
    EXPECT_EQ(piece_of(*copy.group(1)), "a");
    txt::match moved = std::move(copy);
    EXPECT_EQ(piece_of(*moved.group(12)), "l");

    // The empty text through every operation
    auto any = compiled("x*");
    string empty;
    EXPECT_TRUE(any.full_match(empty));
    EXPECT_TRUE(any.contains(empty));
    EXPECT_EQ(any.count(empty), 1u);
    EXPECT_EQ(piece_of(any.replace(empty, of("-")).as_slice()), "-");
    EXPECT_EQ(piece_of(any.replace_first(empty, of("-")).as_slice()), "-");
    EXPECT_EQ(any.split(empty).size(), 2u);
    EXPECT_FALSE(compiled("x").full_match(empty));
    EXPECT_EQ(compiled("x").split(empty).size(), 1u);
    EXPECT_EQ(compiled("x").count(empty), 0u);
    // split's limit at its ends: 1 is the whole text, 2 one cut
    auto comma = compiled(",");
    EXPECT_EQ(comma.split(of("a,b,c"), 1).size(), 1u);
    EXPECT_EQ(comma.split(of("a,b,c"), 2).size(), 2u);
    EXPECT_EQ(piece_of(comma.split(of("a,b,c"), 2)[1]), "b,c");
    EXPECT_EQ(comma.split(of(",,"), 0).size(), 3u);
    // the replacement's escapes at the end of the text
    auto b = compiled("(b)");
    EXPECT_EQ(piece_of(b.replace(of("b"), of("$")).as_slice()), "$");
    EXPECT_EQ(piece_of(b.replace(of("b"), of("${")).as_slice()), "${");
    EXPECT_EQ(piece_of(b.replace(of("b"), of("${1")).as_slice()), "${1");
    EXPECT_EQ(piece_of(b.replace(of("b"), of("${}")).as_slice()), "");
    EXPECT_EQ(piece_of(b.replace(of("b"), of("$$")).as_slice()), "$");
    EXPECT_EQ(piece_of(b.replace(of("b"), string()).as_slice()), "");

    // The range: default, copied, moved from; its iterator too
    txt::regex_matches nothing;
    EXPECT_TRUE(nothing.empty());
    EXPECT_EQ(nothing.count(), 0u);
    EXPECT_TRUE(nothing.begin() == nothing.end());
    EXPECT_TRUE(txt::regex_matches::iterator() == txt::regex_matches::iterator());
    string text = of("a1b22c333");
    auto digits = compiled("[0-9]+");
    auto all = digits.all(text);
    auto all_copy = all;
    EXPECT_EQ(all_copy.count(), 3u);
    auto it = all.begin();
    auto it_copy = it;
    ++it;
    EXPECT_EQ(piece_of(it_copy->text()), "1");               // a copy walks on its own
    EXPECT_EQ(piece_of(it->text()), "22");
    ++it_copy;
    EXPECT_TRUE(it_copy == it);
    auto it_moved = std::move(it);
    EXPECT_EQ(piece_of(it_moved->text()), "22");
    ++it_moved;
    EXPECT_EQ(piece_of(it_moved->text()), "333");
    ++it;                                                     // NOLINT(bugprone-use-after-move): still one to step
    EXPECT_EQ(piece_of(it->text()), "333");
    ++it;
    EXPECT_TRUE(it == all.end());
    // an iterator assigned from another stands at its match and walks on its
    // own (each makes its machine at its first step, DESIGN 666), and one
    // assigned from itself stays where it is
    auto begun = all.begin();
    auto stepped = all.end();
    stepped = begun;
    EXPECT_EQ(piece_of(stepped->text()), "1");
    ++begun;
    ++begun;
    EXPECT_EQ(piece_of(begun->text()), "333");
    EXPECT_EQ(piece_of(stepped->text()), "1");
    ++stepped;
    EXPECT_EQ(piece_of(stepped->text()), "22");
    move_into_itself(stepped);
    stepped = static_cast<const txt::regex_matches::iterator&>(stepped);
    EXPECT_EQ(piece_of(stepped->text()), "22");
    ++stepped;
    EXPECT_TRUE(stepped == begun);
    stepped = all.end();
    EXPECT_TRUE(stepped == all.end());
    // a regex the range came from may go; the range holds its program
    txt::regex_matches kept;
    {
        auto temporary = compiled("[a-z]");
        kept = temporary.all(text);
    }
    EXPECT_EQ(kept.count(), 3u);
}


// A range of matches moved from is the empty one, as the one made with
// nothing (after DESIGN 429); the regex itself is a handle, and a regex
// moved from is still the pattern
TEST(Regex_Tests, AMovedFromRangeIsTheEmptyOne) {
    auto digits = compiled("[0-9]");
    string text = of("a1b2");
    auto all = digits.all(text);
    auto moved = std::move(all);
    EXPECT_EQ(moved.count(), 2u);
    EXPECT_TRUE(all.empty());                                  // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(all.count(), 0u);
    EXPECT_TRUE(all.text().empty());
    EXPECT_TRUE(all.begin() == all.end());
    all = digits.all(of("123"));
    EXPECT_EQ(all.count(), 3u);
    move_into_itself(all);
    EXPECT_EQ(all.count(), 3u);
    txt::regex_matches assigned;
    assigned = std::move(moved);
    EXPECT_EQ(assigned.count(), 2u);
    EXPECT_TRUE(moved.empty());                                // NOLINT(bugprone-use-after-move)
    auto copy = assigned;
    EXPECT_EQ(copy.count(), 2u);
}

//------------------------------------------------------------------------------
// The audit of 2026-10-09, txt-unicode 11 and core-containers 2: under (?i)
// a class held c, its lower and its upper, where a literal matches every
// code point equal_fold makes equal to it — (?i)σ matched ς and (?i)[σ] did
// not. And U+0130/U+0131 were equal to i/I by their simple mappings, which
// the simple case folding (and Go's EqualFold) does not make them.
//------------------------------------------------------------------------------
namespace {
    std::string utf8_of_point(char32_t c) {
        char buf[utf8::max_width];
        return std::string(buf, utf8::encode(c, buf));
    }

    std::string hex_escape(char32_t c) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "\\x{%X}", unsigned(c));
        return buf;
    }
}

TEST(Regex_Tests, AFoldClassHoldsWhatAFoldLiteralMatches) {
    // the audit's cases
    EXPECT_TRUE(compiled("(?i)[\u03c3]").full_match(of("\u03c2")));          // [σ] and ς
    EXPECT_TRUE(compiled("(?i)[\u03c2]").full_match(of("\u03c3")));          // [ς] and σ
    EXPECT_TRUE(compiled("(?i)[K]").full_match(of("\u212a")));                // [K] and the Kelvin sign
    EXPECT_TRUE(compiled("(?i)[A-Z]").full_match(of("\u212a")));
    EXPECT_TRUE(compiled("(?i)[a-z]").full_match(of("\u017f")));              // [a-z] and the long s
    EXPECT_TRUE(compiled("(?i)[s]").full_match(of("\u017f")));
    EXPECT_TRUE(compiled("(?i)[\u212a]").full_match(of("k")));                // and the other way about
    EXPECT_TRUE(compiled("(?i)[\u017f]").full_match(of("S")));
    EXPECT_FALSE(compiled("(?i)[^\u03c3]").full_match(of("\u03c2")));        // a negated one leaves them out
    EXPECT_FALSE(compiled("(?i)[^k]").full_match(of("\u212a")));
    EXPECT_TRUE(compiled("(?i)[\u03b8]").full_match(of("\u03d1")));          // θ and ϑ, through Θ
    EXPECT_TRUE(compiled("(?i)[\u00b5]").full_match(of("\u039c")));          // µ and Μ
    // the classes that are not ranges fold as well: \p{Lu} under (?i)
    EXPECT_TRUE(compiled("(?i)\\p{Lu}").full_match(of("a")));
    // and the unsearched road, where the bytes a match may begin with decide
    EXPECT_TRUE(compiled("(?i)[\u212a]").contains(of("xx k yy")));
    EXPECT_TRUE(compiled("(?i)[k]").contains(of("xx \u212a yy")));

    // Every code point of the Basic Multilingual Plane that equal_fold joins
    // to another: the literal and the class of one code point answer alike
    // about the code point itself, everything equal_fold joins it to, and
    // a code point it is not joined to
    size_t checked = 0;
    for (char32_t c = 0x41; c < 0x10000; ++c) {
        if (c >= 0xD800 && c <= 0xDFFF) {
            continue;
        }
        char32_t partners[4] = {};
        size_t n = txt::detail::fold_partners(c, partners);
        if (n == 0) {
            continue;
        }
        auto literal = compiled("(?i)" + hex_escape(c));
        auto klass = compiled("(?i)[" + hex_escape(c) + "]");
        std::vector<char32_t> asked(partners, partners + n);
        asked.push_back(c);
        asked.push_back(U'#');
        for (char32_t d : asked) {
            string text = of(utf8_of_point(d));
            ASSERT_EQ(literal.full_match(text), klass.full_match(text))
                << "U+" << std::hex << uint32_t(c) << " against U+" << uint32_t(d);
            ASSERT_EQ(klass.full_match(text), d != U'#') << "U+" << std::hex << uint32_t(c) << " against U+" << uint32_t(d);
        }
        ++checked;
    }
    EXPECT_GT(checked, 2000u);
}

// Under (?i) an item negated by itself is the complement of its closure, as
// RE2 builds it (the review of 2026-10-10): \P{ASCII} holds neither k nor
// the Kelvin sign, which k's closure joins, and \P{Lu} holds no letter that
// has an upper case
TEST(Regex_Tests, ANegatedItemUnderFoldIsTheComplementOfItsClosure) {
    for (const char* text : {"k", "K", "\u212a", "s", "\u017f"}) {
        EXPECT_FALSE(compiled("(?i)\\P{ASCII}").full_match(of(text))) << text;
        EXPECT_TRUE(compiled("(?i)\\p{ASCII}").full_match(of(text))) << text;
        EXPECT_TRUE(compiled("(?i)[^\\P{ASCII}]").full_match(of(text))) << text;
    }
    EXPECT_TRUE(compiled("(?i)\\P{ASCII}").full_match(of("\u00e9")));
    EXPECT_FALSE(compiled("(?i)\\P{Lu}").full_match(of("a")));
    EXPECT_FALSE(compiled("(?i)\\P{Lu}").full_match(of("A")));
    EXPECT_TRUE(compiled("(?i)\\p{Lu}").full_match(of("a")));
    EXPECT_TRUE(compiled("(?i)\\P{Lu}").full_match(of("1")));
    EXPECT_FALSE(compiled("(?i)\\P{Greek}").full_match(of("\u03bc")));   // μ, though µ is Common
    // without (?i) the negation is of the item alone, as before
    EXPECT_TRUE(compiled("\\P{Lu}").full_match(of("a")));
    EXPECT_TRUE(compiled("\\P{ASCII}").full_match(of("\u212a")));
    // \W likewise: the ypogegrammeni U+0345, a mark and no word point, is
    // one letter with ι, Ι and U+1FBE, so (?i)\W holds none of the four
    // (it held them all, ι among them, through U+0345) and (?i)\w all
    for (const char* text : {"\u0345", "\u0399", "\u03b9", "\u1fbe"}) {
        EXPECT_FALSE(compiled("(?i)\\W").full_match(of(text))) << text;
        EXPECT_TRUE(compiled("(?i)\\w").full_match(of(text))) << text;
        EXPECT_TRUE(compiled("(?i)[\\w\\W]").full_match(of(text))) << text;
    }
    EXPECT_TRUE(compiled("\\W").full_match(of("\u0345")));
    EXPECT_FALSE(compiled("\\W").full_match(of("\u03b9")));
}

TEST(Regex_Tests, TheDottedAndDotlessIFoldToThemselvesAlone) {
    // İ U+0130 maps to i and ı U+0131 to I by their simple mappings, but the
    // simple case folding leaves each equal only to itself
    for (const char* pattern : {"(?i)i", "(?i)I", "(?i)[i]", "(?i)[I]", "(?i)[a-z]", "(?i)[A-Z]"}) {
        EXPECT_FALSE(compiled(pattern).full_match(of("\u0130"))) << pattern;
        EXPECT_FALSE(compiled(pattern).full_match(of("\u0131"))) << pattern;
    }
    for (const char* pattern : {"(?i)i", "(?i)I", "(?i)[i]", "(?i)[I]"}) {
        EXPECT_FALSE(compiled(pattern).contains(of("adm\u0131n"))) << pattern;
    }
    // the letters of the class around it match, the ı does not
    EXPECT_FALSE(compiled("(?i)[a-z]+").full_match(of("adm\u0131n")));
    EXPECT_FALSE(compiled("(?i)[A-Z]+").full_match(of("adm\u0131n")));
    EXPECT_TRUE(compiled("(?i)[A-Z]+").full_match(of("admin")));
    EXPECT_FALSE(compiled("(?i)admin").contains(of("adm\u0131n")));
    EXPECT_FALSE(compiled("(?i)ADMIN").contains(of("\u0130DM\u0130N")));
    // each still matches itself, under (?i) and in a class
    EXPECT_TRUE(compiled("(?i)\u0130").full_match(of("\u0130")));
    EXPECT_TRUE(compiled("(?i)[\u0131]").full_match(of("\u0131")));
    EXPECT_FALSE(compiled("(?i)\u0130").full_match(of("i")));
    EXPECT_FALSE(compiled("(?i)[\u0131]").full_match(of("I")));
}

// The table of the partners beyond the lower and the upper is read off the
// case tables of core: every code point walked, the code points with the
// same lower or the same upper gathered (and the four pairs of the folding
// without a shared mapping), and what equal_fold makes equal compared with
// what fold_partners says. A new Unicode that joins another
// code point to a letter fails here until the table has it.
TEST(Regex_Tests, FoldPartnersAreEveryCodePointEqualFoldJoins) {
    std::unordered_map<char32_t, std::vector<char32_t>> by_lower, by_upper;
    for (char32_t c = 0; c <= 0x10FFFF; ++c) {
        if (c >= 0xD800 && c <= 0xDFFF) {
            continue;
        }
        char32_t lower = unicode::to_lower(c), upper = unicode::to_upper(c);
        if (lower != c || upper != c) {
            by_lower[lower].push_back(c);
            by_upper[upper].push_back(c);
        }
    }
    size_t joined = 0;
    for (char32_t c = 0; c <= 0x10FFFF; ++c) {
        if (c >= 0xD800 && c <= 0xDFFF) {
            continue;
        }
        std::set<char32_t> want;
        char32_t lower = unicode::to_lower(c), upper = unicode::to_upper(c);
        std::vector<char32_t> candidates{lower, upper};
        candidates.reserve(16);
        if (auto it = by_lower.find(lower); it != by_lower.end()) {
            candidates.insert(candidates.end(), it->second.begin(), it->second.end());
        }
        if (auto it = by_upper.find(upper); it != by_upper.end()) {
            candidates.insert(candidates.end(), it->second.begin(), it->second.end());
        }
        // and the four pairs of CaseFolding.txt that share neither a lower
        // nor an upper case (U+03D1 and U+03F4, U+0390 and U+1FD3, U+03B0
        // and U+1FE3, U+FB05 and U+FB06), which equal_fold joins since the
        // owner's ruling of 2026-10-10
        candidates.insert(candidates.end(), {0x03D1, 0x03F4, 0x0390, 0x1FD3, 0x03B0, 0x1FE3, 0xFB05, 0xFB06});
        for (char32_t d : candidates) {
            if (d != c && unicode::equal_fold(c, d)) {
                want.insert(d);
            }
        }
        char32_t partners[4] = {};
        size_t n = txt::detail::fold_partners(c, partners);
        std::set<char32_t> got(partners, partners + n);
        ASSERT_EQ(got.size(), n) << "U+" << std::hex << uint32_t(c) << ": a partner twice";
        ASSERT_EQ(got, want) << "U+" << std::hex << uint32_t(c);
        joined += n ? 1 : 0;
    }
    EXPECT_GT(joined, 2800u);
}

// The names of UTS #18 RL1.2 beside the two-letter categories and the long
// script names (txt-unicode 18)
TEST(Regex_Tests, PropertyNamesLongAndShort) {
    // a script's four-letter code, bare and as a value, and the other codes
    EXPECT_TRUE(compiled("\\p{Latn}").full_match(of("a")));
    EXPECT_TRUE(compiled("\\p{sc=Cyrl}").full_match(of("\u0431")));
    EXPECT_TRUE(compiled("\\p{Script=Grek}").full_match(of("\u03b1")));
    EXPECT_TRUE(compiled("\\p{Hira}").full_match(of("\u3042")));
    EXPECT_TRUE(compiled("\\p{Zyyy}").full_match(of("1")));                   // Common
    EXPECT_TRUE(compiled("\\p{Qaai}").full_match(of("\u0301")));             // Inherited's other code
    EXPECT_TRUE(compiled("\\p{Zinh}").full_match(of("\u0301")));
    EXPECT_TRUE(compiled("\\p{Qaac}").full_match(of("\u2c80")));             // Coptic's
    EXPECT_TRUE(compiled("\\p{Gara}").full_match(of("\U00010D4A")));          // Garay, Unicode 16
    EXPECT_FALSE(compiled("\\p{Latn}").full_match(of("\u0431")));
    EXPECT_TRUE(compiled("\\P{Latn}").full_match(of("\u0431")));
    // a category's long name, the groups' long names, the other aliases
    EXPECT_TRUE(compiled("\\p{Uppercase_Letter}").full_match(of("A")));
    EXPECT_TRUE(compiled("\\p{gc=Lowercase_Letter}").full_match(of("a")));
    EXPECT_TRUE(compiled("\\p{Letter}").full_match(of("\u017c")));
    EXPECT_TRUE(compiled("\\p{Cased_Letter}").full_match(of("\u01c5")));      // Lt
    EXPECT_TRUE(compiled("\\p{LC}").full_match(of("a")));
    EXPECT_FALSE(compiled("\\p{LC}").full_match(of("\u00aa")));               // Lo is not cased
    EXPECT_TRUE(compiled("\\p{Mark}").full_match(of("\u0301")));
    EXPECT_TRUE(compiled("\\p{Combining_Mark}").full_match(of("\u0301")));
    EXPECT_TRUE(compiled("\\p{Number}").full_match(of("7")));
    EXPECT_TRUE(compiled("\\p{punct}").full_match(of("!")));
    EXPECT_TRUE(compiled("\\p{Punctuation}").full_match(of("!")));
    EXPECT_TRUE(compiled("\\p{Symbol}").full_match(of("+")));
    EXPECT_TRUE(compiled("\\p{Separator}").full_match(of(" ")));
    EXPECT_TRUE(compiled("\\p{Other}").full_match(of("\x01")));
    EXPECT_TRUE(compiled("\\p{cntrl}").full_match(of("\x01")));
    EXPECT_TRUE(compiled("\\p{digit}").full_match(of("7")));
    EXPECT_TRUE(compiled("\\p{Decimal_Number}").full_match(of("7")));
    EXPECT_TRUE(compiled("\\p{decimal-number}").full_match(of("7")));          // loosely, as the others
    // Any, ASCII and Assigned, and their negations
    for (const char* text : {"a", "\u00e9", "\U0010FFFF", "\uE000", "\u0378"}) {
        EXPECT_TRUE(compiled("\\p{Any}").full_match(of(text))) << text;
        EXPECT_FALSE(compiled("\\P{Any}").full_match(of(text))) << text;
    }
    EXPECT_TRUE(compiled("\\p{ASCII}").full_match(of("\x7f")));
    EXPECT_FALSE(compiled("\\p{ASCII}").full_match(of("\u0080")));
    EXPECT_TRUE(compiled("\\P{ASCII}").full_match(of("\u00e9")));
    EXPECT_FALSE(compiled("\\P{ASCII}").full_match(of("a")));
    EXPECT_TRUE(compiled("[\\P{ASCII}a]+").full_match(of("a\u00e9a")));
    EXPECT_TRUE(compiled("\\p{Assigned}").full_match(of("a")));
    EXPECT_FALSE(compiled("\\p{Assigned}").full_match(of("\u0378")));         // unassigned
    EXPECT_TRUE(compiled("\\P{Assigned}").full_match(of("\u0378")));
    // the codes loosely as the long names (UAX #44 LM3), and L& for LC
    EXPECT_TRUE(compiled("\\p{L_}").full_match(of("a")));
    EXPECT_TRUE(compiled("\\p{l-u}").full_match(of("A")));
    EXPECT_FALSE(compiled("\\p{l-u}").full_match(of("a")));
    EXPECT_TRUE(compiled("\\p{gc=L u}").full_match(of("A")));
    EXPECT_TRUE(compiled("\\p{L&}").full_match(of("\u01c5")));
    EXPECT_FALSE(compiled("\\p{L&}").full_match(of("\u00aa")));
    // and what is still no name
    for (const char* bad : {"\\p{Nope}", "\\p{sc=Any}", "\\p{gc=Latn}", "\\p{Latnx}", "\\p{L_x}", "\\p{sc=Lu}"}) {
        EXPECT_FALSE(txt::regex::compile(of(bad)).has_value()) << bad;
    }
}

// A node that writes nothing and takes no turn — a{0}, (?:) — was walked once
// a turn of every repetition around it, outside both of the compiler's
// ceilings: 2.5·10⁹ walks for a pattern of 100 KB (txt-unicode 7)
TEST(Regex_Tests, CompilingIsBoundedByTheNodesItVisits) {
    std::string inner;
    for (int i = 0; i < 25000; ++i) {
        inner += "a{0}";
    }
    std::string pattern = "(?:(?:" + inner + "){315}){315}";
    EXPECT_FALSE(txt::regex::compile(of(pattern)).has_value());
    // against the same nodes turned twice by each repetition, not against
    // the clock (RULES, tests under load): the walk stops at the
    // nodes it may visit; 315^2 / 4 = 25 000 times the walks before
    const string twice = of("(?:(?:" + inner + "){2}){2}"), many = of(pattern);
    EXPECT_TIME_RATIO([&] { return txt::regex::compile(twice).has_value(); }, [&] { return txt::regex::compile(many).has_value(); },
                      10.0, linearity::Options{.repeats = 3, .resolution = 1e-4});
    auto error = txt::regex::compile(of(pattern)).error();
    EXPECT_EQ(std::string(error.message().as_string_view()).find("more instructions than the engine allows") != std::string::npos, true);
    // the same of empty groups
    std::string groups;
    for (int i = 0; i < 25000; ++i) {
        groups += "(?:)";
    }
    EXPECT_FALSE(txt::regex::compile(of("(?:(?:" + groups + "){315}){315}")).has_value());
    // and patterns of honest size still compile
    EXPECT_TRUE(txt::regex::compile(of("(?:abc){1000}")).has_value());
    EXPECT_TRUE(txt::regex::compile(of("(?:(?:)a{0}b){1000}")).has_value());   // {n} is at most 1000
    EXPECT_TRUE(txt::regex::compile(of(inner)).has_value());      // 25 000 nodes, no repetition
}

// The skips of an unanchored search, sixteen bytes a step (src/core/detail/
// text_simd.h): to the next byte a match may begin with (the start set's
// nibble tables) and to the next occurrence of the run every match holds
// (the block filter, then the skip table for the tail). The texts are a
// filler with no match in it and two matches put in at every pair of
// places around the blocks of 16 and 64 bytes; the expected spans are
// where they were put
TEST(Regex_Tests, TheSkipsFindMatchesAtEveryPlace) {
    struct Case {
        const char* pattern;
        std::string filler;   // repeated; holds no match, and bytes of the start set where it can
        const char* match;
    };
    const Case cases[] = {
        {"[0-9]+", "ab, cd. ", "4711"},
        {"[A-Za-z_][A-Za-z0-9_]*", " ,;(1)+ ", "name_2"},
        {"(?:foo|bar)baz", "fo ba bazba foba ", "barbaz"},
        {"hello world", "hello worl hell", "hello world"},
        {"x[0-9]{3}", "x1 xx9 x12 ", "x123"},
        {"\\p{Greek}+", "abc def ", "\u03b1\u03b2\u03b3"},
        {"ab+c", "ab abb a bc ", "abbbc"},
        {"[<&>]", "plain text ", "&"},
        {"\\d\\d:\\d\\d", "1:2 12: 1 :34 ", "12:34"},
    };
    for (const Case& c : cases) {
        auto re = compiled(c.pattern);
        std::string base;
        while (base.size() < 400) {
            base += c.filler;
        }
        ASSERT_FALSE(re.contains(of(base))) << c.pattern;
        const size_t len = std::strlen(c.match);
        for (size_t a = 0; a < 140; a += (a < 70 ? 1 : 7)) {
            for (size_t gap : {size_t(1), size_t(15), size_t(16), size_t(63), size_t(64), size_t(150)}) {
                // a filler cut at a place that may hold half a match: the
                // match put in after a separator no pattern takes
                std::string t = base.substr(0, a) + "\x01" + c.match + "\x01" + base.substr(0, gap) + "\x01" + c.match + "\x01" + base.substr(0, 100);
                string subject = of(t);
                auto m = re.find(subject);
                ASSERT_TRUE(m.has_value()) << c.pattern << " a " << a;
                EXPECT_EQ(m->begin_at(), a + 1) << c.pattern << " a " << a;
                EXPECT_EQ(m->end_at(), a + 1 + len) << c.pattern << " a " << a;
                size_t second = a + 1 + len + 1 + gap + 1;
                auto n = re.find(subject, m->end_at());
                ASSERT_TRUE(n.has_value()) << c.pattern << " a " << a << " gap " << gap;
                EXPECT_EQ(n->begin_at(), second) << c.pattern << " a " << a << " gap " << gap;
                EXPECT_FALSE(re.find(subject, n->end_at()).has_value()) << c.pattern << " a " << a << " gap " << gap;
            }
        }
    }
}

// A class is sealed (its ASCII bitmap built) a few words an item now
// (txt::detail::item_ascii), where it asked slow_holds of each of the 128 code
// points (fix-regex-class-memory). slow_holds is the definition the bitmap
// stands for — what the class answers above ASCII, the Python oracle's
// tests above check end to end — so every item kind, under both flags and
// both negations, alone and in pairs, must give the bitmap slow_holds
// gives
TEST(Regex_Tests, SealedClassesAnswerAsTheItemsDo) {
    using namespace txt::detail;
    std::vector<ClassItem> kinds;
    auto range = [](char32_t lo, char32_t hi) {
        ClassItem it;
        it.kind = ClassKind::range;
        it.lo = lo;
        it.hi = hi;
        return it;
    };
    // ranges at the words' edges, the letters, the two code points above
    // ASCII that fold into it (the long s, the Kelvin sign) and past them
    const std::pair<char32_t, char32_t> ranges[] = {
        {0, 0}, {0, 127}, {'a', 'z'}, {'A', 'Z'}, {'0', '9'}, {'K', 'K'}, {'k', 'k'}, {'s', 's'}, {'S', 'S'},
        {'@', '['}, {'`', '{'}, {63, 64}, {64, 127}, {127, 127}, {120, 200}, {0x80, 0x10FFFF}, {0x17F, 0x17F},
        {0x212A, 0x212A}, {0x100, 0x2200}, {'a', 0x17F}, {'z', 0x212A}, {'_', '_'}, {0x2126, 0x212B}, {0x130, 0x131},
    };
    for (auto [lo, hi] : ranges) {
        kinds.push_back(range(lo, hi));
    }
    for (size_t i = 0; i < std::size(CategoryNames); ++i) {
        ClassItem it;
        it.kind = ClassKind::categories;
        it.categories = uint32_t(1) << i;
        kinds.push_back(it);
    }
    for (char group : {'L', 'M', 'N', 'P', 'S', 'Z', 'C'}) {
        ClassItem it;
        it.kind = ClassKind::categories;
        it.categories = categories_of_group(group);
        kinds.push_back(it);
    }
    for (size_t i = 0; i < std::size(ScriptNames); ++i) {
        ClassItem it;
        it.kind = ClassKind::script;
        it.script = uint16_t(i);
        kinds.push_back(it);
    }
    for (ClassKind k : {ClassKind::word, ClassKind::space}) {
        ClassItem it;
        it.kind = k;
        kinds.push_back(it);
    }
    auto check = [](const std::vector<ClassItem>& items, bool fold, bool negated) {
        CharClass c;
        c.items = items;
        c.fold = fold;
        c.negated = negated;
        c.seal();
        for (char32_t ch = 0; ch < 128; ++ch) {
            if (c.holds(ch) != c.slow_holds(ch)) {
                ADD_FAILURE() << "item " << int(items[0].kind) << " lo " << uint32_t(items[0].lo) << " hi " << uint32_t(items[0].hi)
                              << " categories " << items[0].categories << " script " << items[0].script << " negate "
                              << items[0].negate << " of " << items.size() << " fold " << fold << " negated " << negated
                              << ": code point " << uint32_t(ch);
                return false;
            }
        }
        return true;
    };
    size_t checked = 0;
    for (const ClassItem& base : kinds) {
        for (bool negate : {false, true}) {
            ClassItem it = base;
            it.negate = negate;
            for (bool fold : {false, true}) {
                for (bool negated : {false, true}) {
                    ASSERT_TRUE(check({it}, fold, negated));
                    ++checked;
                }
            }
        }
    }
    std::mt19937 rng(20261018);
    for (int i = 0; i < 4000; ++i) {
        ClassItem a = kinds[rng() % kinds.size()], b = kinds[rng() % kinds.size()];
        a.negate = rng() & 1;
        b.negate = rng() & 1;
        ASSERT_TRUE(check({a, b}, rng() & 1, rng() & 1));
        ++checked;
    }
    EXPECT_GT(checked, 4000u + 8 * (std::size(CategoryNames) + std::size(ScriptNames)));
}

// A class is kept once for its text under its fold (fix-regex-class-memory):
// every occurrence was a class of its own, 48 bytes and its items' block,
// sealed again, and the tree's classes copied into the program, so a '.' of
// I-Regexp ([^\n\r]) cost about 500 bytes where its instruction is 16. Two
// texts of one class are two classes, and a fold makes another; the
// table past the first eight (ClassScan) gives back the right one
TEST(Regex_Tests, AClassIsKeptOncePerText) {
    using namespace txt::detail;
    auto classes_of = [](const std::string& pattern) {
        RegexTree tree;
        EXPECT_FALSE(bool(RegexParser(pattern).parse(tree))) << pattern;
        std::vector<uint32_t> used;
        for (const Node& n : tree.nodes) {
            if (n.kind == NodeKind::klass) {
                used.push_back(n.index);
            }
        }
        Program prog;
        const size_t kept = tree.classes.size();
        EXPECT_FALSE(bool(RegexCompiler(tree, prog).compile())) << pattern;
        EXPECT_EQ(prog.classes.size(), kept) << pattern;
        return std::pair<size_t, std::vector<uint32_t>>{kept, used};
    };
    // [^\n\r] twice, \d twice, [a] twice, [ab] and [ba], and under (?i) [a]
    // and \d again: 7 classes for 10 occurrences, in the order they come
    auto [kept, used] = classes_of("[^\\n\\r][^\\n\\r]\\d\\d[a][a][ab][ba](?i)[a]\\d");
    EXPECT_EQ(kept, 7u);
    EXPECT_EQ(used, (std::vector<uint32_t>{0, 0, 1, 1, 2, 2, 3, 4, 5, 6}));
    // 20 000 of one class: one kept, its items dropped (ASCII alone, the
    // bitmap answers above it)
    {
        std::string dots;
        for (int i = 0; i < 20000 - 3; ++i) {
            dots += "[^\\n\\r]";
        }
        RegexTree tree;
        ASSERT_FALSE(bool(RegexParser(dots).parse(tree)));
        ASSERT_EQ(tree.classes.size(), 1u);
        EXPECT_TRUE(tree.classes[0].items.empty());
        Program prog;
        ASSERT_FALSE(bool(RegexCompiler(tree, prog).compile()));
        EXPECT_EQ(prog.insts.size(), 20000u);
        EXPECT_EQ(prog.class_bytes, sizeof(CharClass));
        EXPECT_EQ(prog.units(), 20000u + sizeof(CharClass) / 16);
        // a class above ASCII keeps its items, exactly: 16 bytes each
        RegexTree wide;
        ASSERT_FALSE(bool(RegexParser("[a\\x{100}-\\x{1FF}\\p{Greek}][a\\x{100}-\\x{1FF}\\p{Greek}]").parse(wide)));
        ASSERT_EQ(wide.classes.size(), 1u);
        EXPECT_EQ(wide.classes[0].items.size(), 3u);
        EXPECT_EQ(wide.classes[0].items.capacity(), 3u);
        EXPECT_EQ(wide.classes[0].bytes(), sizeof(CharClass) + 3 * sizeof(ClassItem));
    }
    // past the scan, by the table: 26 letters and 10 digits as classes, then
    // each again under (?i), then all of them in the other order; each
    // occurrence's index is its first one's
    std::string pattern, text, folded;
    std::vector<uint32_t> expected;
    for (char c = 'a'; c <= 'z'; ++c) {
        pattern += std::string("[") + c + "]";
        text += c;
        expected.push_back(uint32_t(c - 'a'));
    }
    for (char c = '0'; c <= '9'; ++c) {
        pattern += std::string("[") + c + "]";
        text += c;
        expected.push_back(uint32_t(26 + c - '0'));
    }
    std::string tail = "(?i:";
    for (char c = 'a'; c <= 'z'; ++c) {
        tail += std::string("[") + c + "]";
        folded += char(c - 32);
        expected.push_back(uint32_t(36 + c - 'a'));
    }
    tail += ")";
    std::string back;
    for (size_t k = 36; k-- > 0;) {
        back += k < 26 ? std::string("[") + char('a' + k) + "]" : std::string("[") + char('0' + k - 26) + "]";
        expected.push_back(uint32_t(k));
    }
    auto [many, order] = classes_of(pattern + tail + back);
    EXPECT_EQ(many, 62u);
    EXPECT_EQ(order, expected);
    std::string reversed(text.rbegin(), text.rend());
    auto re = compiled(pattern + tail + back);
    EXPECT_TRUE(re.full_match(of(text + folded + reversed)));
    EXPECT_FALSE(re.full_match(of(text + folded + text)));
    EXPECT_TRUE(re.full_match(of(text + text.substr(0, 26) + reversed)));   // (?i:[a]) takes 'a' too
    // and where the program is compiled: a literal past the scan, its
    // classes hashed without the process's key
    const txt::regex literal("[a][b][c][d][e][f][g][h][i][j][k][a][k](?i:[a])");
    EXPECT_TRUE(literal.full_match(of("abcdefghijkakA")));
    EXPECT_FALSE(literal.full_match(of("abcdefghijkaka!")));
}

// What a pattern of classes holds while it compiles and after (fix-regex-
// class-memory): a class occurrence is one node (32 bytes), one child index
// (4), one instruction (16) and the bytes of its text; the class itself
// once. Measured unmanaged (the program's vectors; the regex's state and
// its copy of the pattern are managed). Before, an occurrence of [^\n\r]
// held about 600 bytes at the peak: seven nodes reserved for its seven
// bytes (224), a class of 48 and a block of 48 for its two items, both
// growing by doubling in the tree and then copied whole into the program.
//
// The bound, per occurrence at the peak: the tree's node and child (36)
// beside the program's room (16 x 3 = 48 at its last doubling before
// fix-jsonpath-repeat; its exact 16 since, the length counted off the tree)
// and a byte of the first-bytes walk: 85, so 96. Allocated: the node (32),
// the concatenation's list of parts by doubling and its child index (12 +
// 4), the instructions (16 x 2 + 16 x 2 = 64 with the doublings and the
// shrink's copy before fix-jsonpath-repeat; 16 since), the walk's byte: 113,
// so 128. Measured 59.4 held and 74.8 allocated an occurrence for each of
// the six shapes below (69.6 and 103.4 with the doublings); before
// fix-regex-class-memory, 264.7 (\d) to 568.6 ([a-z0-9_]) held and 347.6 to
// 731.6 allocated
TEST(Regex_Tests, AClassOccurrenceCostsItsInstruction) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "operator new is not counted in this build";
    }
    for (const char* klass : {"[^\\n\\r]", "[a]", "[^\\n]", "\\d", "[a-z0-9_]", "\\p{Greek}"}) {
        SCOPED_TRACE(klass);
        auto gen = [klass](size_t n) {
            std::string p;
            for (size_t i = 0; i < n; ++i) {
                p += klass;
            }
            return of(p);
        };
        EXPECT_MEMORY_LINEAR(gen, [](const string& p) { return txt::regex::compile(p).has_value(); },
                             memory_linearity::Options{.n = 1000, .peak_per_unit = 96, .allocated_per_unit = 128,
                                                       .which = memory_linearity::memory::unmanaged});
    }
    // distinct classes, each a code point above ASCII ([ā], [ă], ...: 4
    // bytes a class): each is kept, 48 bytes and its one item (16) in a
    // block of 16, its text's place (12) and up to four slots of the table
    // (16), with the vectors of the classes and of their places doubling (3
    // x (48 + 12) at the copy), the table placed again into twice the slots
    // (old and new, 24 more), the class moved into the program and shrunk
    // there (48 more at the copy), and the occurrence's node, child and
    // instruction as above: 16 + 180 + 24 + 48 + 85 = 353 a class, 89 a
    // pattern byte; so 96 a byte. Allocated about the same again: 128.
    // Measured 43.9 held and 83.1 allocated a byte (92.2 allocated with the
    // instructions' doublings, before fix-jsonpath-repeat)
    auto distinct = [](size_t n) {
        std::string p;
        for (size_t i = 0; i < n; ++i) {
            char32_t c = char32_t(0x100 + i);
            p += "[";
            p += char(0xC0 | (c >> 6));
            p += char(0x80 | (c & 0x3F));
            p += "]";
        }
        return of(p);
    };
    EXPECT_MEMORY_LINEAR([&](size_t n) { return distinct(n / 4); }, [](const string& p) { return txt::regex::compile(p).has_value(); },
                         memory_linearity::Options{.n = 1600, .peak_per_unit = 96, .allocated_per_unit = 128,
                                                   .which = memory_linearity::memory::unmanaged});
}

// The time a class occurrence takes to compile (fix-regex-class-memory):
// about what a literal's does, by the work counted in one run, where it
// sealed a class for every occurrence (128 questions of each item, 750 ns a
// [^\n\r], 18 times a literal); and linear in the number of them. Measured:
// 2.46 a [^\n\r] against an x (38.4 before), 0.37 a byte of (?i)[a-z]
// against a byte of (?i)abcde (11.0 before)
TEST(Regex_Tests, AClassOccurrenceCompilesAsFastAsALiteral) {
    auto repeated = [](const char* piece, size_t n) {
        std::string p;
        for (size_t i = 0; i < n; ++i) {
            p += piece;
        }
        return of(p);
    };
    const string literals = repeated("x", 19000), dots = repeated("[^\\n\\r]", 19000);
    EXPECT_TIME_RATIO([&] { return txt::regex::compile(literals).has_value(); }, [&] { return txt::regex::compile(dots).has_value(); }, 4.0,
                      linearity::Options{.repeats = 3});
    // under (?i), a byte of a class against a byte of literals: the fold's
    // partners were asked of all 128 code points for every [a-z]
    const string folded_literals = of("(?i)" + std::string(repeated("abcde", 3000).as_string_view())),
                 folded = of("(?i)" + std::string(repeated("[a-z]", 3000).as_string_view()));
    EXPECT_TIME_RATIO([&] { return txt::regex::compile(folded_literals).has_value(); },
                      [&] { return txt::regex::compile(folded).has_value(); }, 4.0, linearity::Options{.repeats = 3});
    EXPECT_LINEAR([&](size_t n) { return repeated("[^\\n\\r]", n); }, [](const string& p) { return txt::regex::compile(p).has_value(); },
                  linearity::Options{.n = 2000, .max_ratio = 6, .max_n = 20000, .repeats = 3});
}

// A program's length is counted off the pattern's tree before any of it is
// written (fix-jsonpath-repeat, txt::detail::program_length): what the
// compiler writes, for every shape it writes. Derived by hand from the
// compiler's rules: an atom 1; a capture 2 saves more; an alternation of k
// branches a split and a jump for each but the last; {n,m} n bodies and
// m - n guarded by a split each; {n,} n bodies and a split; * a split, the
// body and a jump; and the program's two saves and its match.
TEST(Regex_Tests, AProgramsLengthIsCountedOffItsTree) {
    auto counted = [](const char* p) {
        txt::detail::RegexTree tree;
        EXPECT_FALSE(bool(txt::detail::RegexParser(p).parse(tree))) << p;
        return txt::detail::program_length(tree);
    };
    // by hand
    EXPECT_EQ(counted(""), 3u);
    EXPECT_EQ(counted("abc"), 6u);
    EXPECT_EQ(counted("a|b|c"), 3u + 3 + 2 * 2);
    EXPECT_EQ(counted("(a)"), 3u + 3);
    EXPECT_EQ(counted("a{2,5}"), 3u + 2 + 3 * 2);
    EXPECT_EQ(counted("a{2,}"), 3u + 2 + 1);
    EXPECT_EQ(counted("a*"), 3u + 3);
    EXPECT_EQ(counted("a{0}"), 3u);
    EXPECT_EQ(counted("(?:x{100}){150}"), 15003u);
    EXPECT_EQ(counted("(x{100}){150}"), 15303u);
    // past the ceiling counted all the same, never written: a million
    // instructions, and nesting past 2^32 held there
    EXPECT_EQ(counted("(?:x{1000}){1000}"), 1000003u);
    EXPECT_EQ(counted("(?:(?:(?:(?:x{1000}){1000}){1000}){1000}){1000}"), size_t(0xFFFFFFFFu));
    // and as the compiler writes it, every shape
    for (const char* p : {"", "a", "abc", "a|b|c", "(a)", "(?:a)", "a*", "a+", "a?", "a*?", "a+?", "a??", "a{3}", "a{2,5}",
                          "a{2,}", "a{0,}", "a{0}", "a{0,0}", "(ab){3}", "(?:a|bc){2,4}", "(?:(?:){46}){46}", "^a$", "\\bx\\B",
                          "[a-z]{3}", ".{2}", "(?<n>x)(y)", "(?i)ab", "(?i:a)b", "(?:x{100}){150}", "(x{100}){150}",
                          "((a|b)*c){2,3}?", "(?:a{0,3}){0,2}", "\\p{Greek}+", "(?m)^a$", "a||b", "(|a)+", "(?:)*", "\\d{2,}?",
                          "(?:a|(?:b|c){2}|d*)+e{1,3}", "(?:(?:a)|b){5,}", "\\A(?:x|y)\\z", "(?:a{1000}){19}a{997}"}) {
        auto re = txt::regex::compile(of(p));
        ASSERT_TRUE(re) << p;
        EXPECT_EQ(counted(p), re->program_size()) << p;
    }
}

// What a counted repetition holds while it compiles (fix-jsonpath-repeat):
// its program's exact room, the length counted off the tree first. Unmanaged
// (the instructions' vector; the regex's state is managed), a unit 100
// instructions ((?:x{100}){k}): 1 600 bytes of instructions and a byte each
// of the first-bytes walk, 1 700, so 1 800 held and allocated. Before, the
// room grew by doubling up to the ceiling and was shrunk by a copy: the room
// and the copy at once at the end, (16 384 + 16 003) x 16 bytes for 16 003
// instructions. Measured 1 740.8 held and 1 740.8 allocated a unit (the
// allocator's size classes round the program's block up); before, 3 276.8
// held and 5 017.6 allocated
TEST(Regex_Tests, ACountedRepetitionTakesItsExactRoom) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "operator new is not counted in this build";
    }
    auto gen = [](size_t k) { return of("(?:x{100}){" + std::to_string(k) + "}"); };
    EXPECT_MEMORY_LINEAR(gen, [](const string& p) { return txt::regex::compile(p).has_value(); },
                         memory_linearity::Options{.n = 40, .peak_per_unit = 1800, .allocated_per_unit = 1800,
                                                   .which = memory_linearity::memory::unmanaged});
}

// A pattern past a ceiling is refused before any of its program is written
// (fix-jsonpath-repeat): the engine's own, 20 000 instructions, and a
// caller's (RegexAccess, a JSONPath query's budget), whose units — the
// instructions and the classes' bytes, 16 to one — are counted all the same.
// Before, the program's room grew to the ceiling first: 20 064 instructions,
// 321 KB, and 512 KB at the last doubling, for a pattern then refused.
// Measured 800, 800 and 672 bytes at the peak for the three refusals below
// (the first, before: 590 608)
TEST(Regex_Tests, APatternPastACeilingIsRefusedBeforeItIsWritten) {
    using txt::detail::RegexAccess;
    using txt::detail::RegexCost;
    // the edges: the engine's ceiling (TheEdges: 20 000 compiles, 20 001
    // does not), and a caller's at the units exactly and one under them
    RegexCost cost;
    auto at = RegexAccess::compile(of("(?:x{100}){150}"), 15003, ~size_t(0), cost);
    ASSERT_TRUE(at);
    EXPECT_EQ(cost.units, 15003u);
    EXPECT_EQ(RegexAccess::units(*at), cost.units);
    auto under = RegexAccess::compile(of("(?:x{100}){150}"), 15002, ~size_t(0), cost);
    ASSERT_FALSE(under);
    EXPECT_EQ(under.error().fault, txt::detail::RegexFault::too_large);
    EXPECT_TRUE(cost.over);
    EXPECT_EQ(cost.units, 15003u);
    // a class by its bytes: [^\n\r] is 48 bytes (ASCII alone, no items), 3
    // units, beside its instruction: 1 + 3 + 3
    auto klass = RegexAccess::compile(of("[^\\n\\r]"), 7, ~size_t(0), cost);
    ASSERT_TRUE(klass);
    EXPECT_EQ(cost.units, 7u);
    EXPECT_EQ(RegexAccess::units(*klass), 7u);
    EXPECT_FALSE(RegexAccess::compile(of("[^\\n\\r]"), 6, ~size_t(0), cost));
    EXPECT_TRUE(cost.over);
    // past the engine's own ceiling: refused wherever, not the caller's
    EXPECT_FALSE(RegexAccess::compile(of("(?:a{1000}){19}a{998}"), ~size_t(0), ~size_t(0), cost));
    EXPECT_FALSE(cost.over);
    EXPECT_EQ(cost.units, 20001u);
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "operator new is not counted in this build";
    }
    // the memory of a refusal: the tree of a few nodes, never the program
    auto peak = [](auto&& compile) {
        size_t least = ~size_t(0);
        for (int i = 0; i < 3; ++i) {   // the least of three: what a first call makes once is not the refusal's
            memory_meter m;
            const bool compiled = compile();
            m.stop();
            EXPECT_FALSE(compiled);
            least = std::min(least, m.unmanaged().peak_bytes);
        }
        return least;
    };
    const string million = of("(?:x{1000}){1000}"), heavy = of("(?:x{100}){150}");
    EXPECT_LT(peak([&] { return txt::regex::compile(million).has_value(); }), 4096u);
    EXPECT_LT(peak([&] { return RegexAccess::compile(million, ~size_t(0), ~size_t(0), cost).has_value(); }), 4096u);
    EXPECT_LT(peak([&] { return RegexAccess::compile(heavy, 15002, ~size_t(0), cost).has_value(); }), 4096u);
}

// The run of bytes every match contains, whose scan a budget of runs charges
// (RegexAccess::required_size, DESIGN 955 round 6): the longest stretch of
// literals the pattern spells out, an exact small repetition spelled out
// (ab){2} as "abab", 0 where an alternation, a class or nothing stands
TEST(Regex_Tests, ARegexsRequiredRunIsItsLongestRunOfLiterals) {
    auto size = [](const char* p) { return txt::detail::RegexAccess::required_size(txt::regex::compile(sgcl::string(p)).value()); };
    EXPECT_EQ(size(""), 0u);
    EXPECT_EQ(size("a"), 1u);
    EXPECT_EQ(size("abc"), 3u);
    EXPECT_EQ(size("a|b"), 0u);
    EXPECT_EQ(size("[a-z]+"), 0u);
    EXPECT_EQ(size("x[0-9]"), 1u);
    EXPECT_EQ(size("(ab){2}c"), 5u);
    EXPECT_EQ(size("ab[0-9]cdef"), 4u);
    EXPECT_EQ(size("^https://"), 8u);
    EXPECT_EQ(size("é"), 2u);   // bytes, not code points
}

// The counted search (RegexAccess::contains, DESIGN 955 fix round 5): the
// steps of a run are the instructions the machine stands on (each stamped
// once a list), the threads it steps at each position, and above ASCII a
// class's items asked. Counted by hand on the programs the compiler writes
// (save 0, the pattern's instructions, save 1, match; an alternation a
// split before each branch but the last and a jump after it):
// - abc over "xabc": the run "abc" moves the start to 1; there save 0 and
//   'a' (2), a thread stepped (1) and 'b' added (1); at 2 the start again
//   (2), two threads (2) and 'c' (1); at 3 the start (2), two threads (2),
//   save 1 and match (2); at 4 the start (2) and two threads (2), the first
//   the match: 19
// - ^ab over "ab": save 0, the check and 'a' (3), a thread (1), 'b' (1); at
//   1 (anchored, no new start) a thread (1), save 1 and match (2); at 2 the
//   match's thread (1): 9
// - ^ab over "xab", failed: save 0, the check and 'a' (3), a thread that
//   reads 'x' and dies (1); nothing alive and no start past 0: 4
// - a|b over "b": save 0, the split, 'a' and 'b' (4), two threads (2), save
//   1 and match (2); at 1 the start (4) and three threads (3): 15
// - [α-ω] over "β": save 0 and the class (2), a thread (1) and the class's
//   one item asked above ASCII (1), save 1 and match (2); at 2 the start (2)
//   and two threads (2): 10
// - abc over "xyz": the run "abc" is not in it, no step
// The answer is the uncounted one's on every case of the oracles, its steps
// at most three times work() a position (each position builds at most two
// lists of the program's instructions and steps one, Program::listed)
TEST(Regex_Tests, ACountedSearchCountsTheStepsItTakes) {
    using txt::detail::RegexAccess;
    const uint64_t all = ~uint64_t(0);
    struct Counted {
        const char* pattern;
        const char* text;
        uint64_t steps;
        bool matched;
    };
    const Counted hand[] = {
        {"abc", "xabc", 19, true},       {"^ab", "ab", 9, true}, {"^ab", "xab", 4, false},
        {"a|b", "b", 15, true},          {"[α-ω]", "β", 10, true}, {"abc", "xyz", 0, false},
    };
    for (const auto& c : hand) {
        const auto re = txt::regex::compile(of(c.pattern)).value();
        const auto run = RegexAccess::contains(re, c.text, all);
        EXPECT_EQ(run.steps, c.steps) << c.pattern << " over " << c.text;
        EXPECT_EQ(run.matched, c.matched) << c.pattern;
        EXPECT_EQ(run.matched, re.contains(c.text)) << c.pattern;
        EXPECT_FALSE(run.cut);
    }
    // the cap, checked a position before its threads are stepped: abc over
    // "xabc" has 17 steps before the last position's two threads, so a cap
    // of 18 stops it there (19 taken, no answer), 19 lets it end, 0 stops
    // it at its first position (3)
    const auto abc = txt::regex::compile(of("abc")).value();
    const auto at18 = RegexAccess::contains(abc, "xabc", 18);
    EXPECT_TRUE(at18.cut);
    EXPECT_FALSE(at18.matched);
    EXPECT_EQ(at18.steps, 19u);
    const auto at19 = RegexAccess::contains(abc, "xabc", 19);
    EXPECT_FALSE(at19.cut);
    EXPECT_TRUE(at19.matched);
    const auto at0 = RegexAccess::contains(abc, "xabc", 0);
    EXPECT_TRUE(at0.cut);
    EXPECT_EQ(at0.steps, 3u);
    // a run grows with its text, the same steps a position once its threads
    // are all alive: ([a-c]{5}){5}[d-z] over n, 2n and 4n a's (printed
    // 62 288, 125 288 and 251 288: 63 a position)
    const auto fan = txt::regex::compile(of("([a-c]{5}){5}[d-z]")).value();
    const std::string n(1000, 'a'), n2(2000, 'a'), n4(4000, 'a');
    const uint64_t s1 = RegexAccess::contains(fan, n, all).steps, s2 = RegexAccess::contains(fan, n2, all).steps,
                   s4 = RegexAccess::contains(fan, n4, all).steps;
    std::printf("[ the fan ] %llu %llu %llu\n", (unsigned long long)s1, (unsigned long long)s2, (unsigned long long)s4);
    EXPECT_EQ(s4 - s1, 3 * (s2 - s1));
    EXPECT_GT(s1, 50u * 1000);
    // the uncounted answer on every case of the oracles
    size_t cases = 0;
    auto against = [&](const auto& set) {
        for (const auto& c : set) {
            const auto re = txt::regex::compile(with_flags(c.flags, c.pattern));
            ASSERT_TRUE(re.has_value()) << c.pattern;
            const std::string_view text(c.text);
            const auto run = RegexAccess::contains(*re, text, all);
            EXPECT_EQ(run.matched, re->contains(text)) << c.pattern << " over " << c.text;
            EXPECT_FALSE(run.cut);
            EXPECT_LE(run.steps, 3 * (text.size() + 1) * RegexAccess::work(*re)) << c.pattern << " over " << c.text;
            ++cases;
        }
    };
    against(ucd::RegexFindCases);
    against(ucd::RegexAllCases);
    EXPECT_EQ(cases, std::size(ucd::RegexFindCases) + std::size(ucd::RegexAllCases));
}
