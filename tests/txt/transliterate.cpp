//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::transliterator (DESIGN 615). The built-in transforms against ICU 78
// (tools/translit_vectors.py, tests/txt/translit_tests.h): every answer but
// the cases below whose difference is of the data — ICU 78 carries CLDR 48's
// transforms, the library CLDR 46's — or of ICU's own dictionary of Thai
// words. The rule syntax by hand from UTS #35 Part 2, section 10, each
// expected text derived from the rule's meaning. The words and sentences of
// each script (the vectors' last 366) reach the rules' contexts between
// syllables and signs; ICU 78's uconv -x writes two of them otherwise (국어
// gugeo, カー a + U+0304) where ICU 78's library writes what the library here
// does (gug-eo, ā): the vectors are the library's (utrans_transUChars).
#include <tests/expected_access.h>
#include <tests/types.h>
#include <tests/txt/translit_tests.h>

#include <sgcl/txt/transliterate.h>
#include <src/txt/detail/translit_bounds.h>
#if !defined(_WIN32)
#include <tests/common/capped_run.h>   // POSIX only
#endif
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>
#include <tests/common/temp_dir.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {
    std::string tr(const char* id, const char* text) {
        auto t = txt::transliterator::find(string(id));
        EXPECT_TRUE(t.has_value()) << id << ": " << (t ? "" : t.error().message().c_str());
        return t ? std::string(t->transform(string(text)).value().as_string_view()) : std::string();
    }

    // the text a rule set makes of a text; a bound passed reads "limit:" and
    // the sentence (DESIGN 1013: never the rest as it is)
    std::string rules(const char* r, const char* text) {
        auto t = txt::transliterator::from_rules(string(r));
        EXPECT_TRUE(t.has_value()) << r << ": " << (t ? "" : t.error().message().c_str());
        if (!t) {
            return std::string();
        }
        auto out = t->transform(string(text));
        if (!out) {
            EXPECT_EQ(out.error().why(), txt::transform_error::reason::limit_exceeded);
            return "limit: " + std::string(out.error().message().as_string_view());
        }
        return std::string(out->as_string_view());
    }

    // whether a transform passed a bound: limit_exceeded, never a text
    template<class Result>
    bool limited(const Result& out) {
        return !out.has_value() && out.error().why() == txt::transform_error::reason::limit_exceeded;
    }

    std::string refused(const char* r) {
        auto t = txt::transliterator::from_rules(string(r));
        EXPECT_FALSE(t.has_value()) << r;
        return t ? std::string() : std::string(t.error().message().as_string_view());
    }

    std::string without_spaces(std::string_view s) {
        std::string out;
        for (char c : s) {
            if (c != ' ') {
                out.push_back(c);
            }
        }
        return out;
    }

    bool has(std::string_view s, std::string_view part) {
        return s.find(part) != std::string_view::npos;
    }
}

//------------------------------------------------------------------------
// The built-in transforms, against ICU 78
//------------------------------------------------------------------------
TEST(Transliterate, IcuOracle) {
    size_t compared = 0;
    for (const auto& c : oracle::IcuTranslit) {
        std::string_view id = c.id;
        std::string_view text = c.text;
        std::string ours = tr(c.id, c.text);
        // CLDR 48 added GUJARATI ABBREVIATION SIGN (U+0AF0) to Gujarati-Latin;
        // CLDR 46's filter leaves it as it is
        if (id == "Gujarati-Latin" && has(text, "\xE0\xAB\xB0")) {
            continue;
        }
        // Ethiopic: ICU 78's Any-Latin takes CLDR 48's newer Ethiopic-Latin;
        // CLDR 46 has the Williamson romanization alone (checked by itself above)
        if (has(text, "\xE1\x8C\xA4")) {   // ጤ: the Ethiopic sentence
            continue;
        }
        // Thai: ICU parts words with its dictionary (Any-BreakInternal), the
        // library with txt's where the program has it — this program has none
        if (id == "Thai-Latin") {
            EXPECT_EQ(without_spaces(ours), without_spaces(c.icu)) << id << " " << text;
            ++compared;
            continue;
        }
        EXPECT_EQ(ours, c.icu) << id << " " << text;
        ++compared;
    }
    EXPECT_GT(compared, 9000u);
}

TEST(Transliterate, AnyLatinAndToAscii) {
    EXPECT_EQ(value_of(txt::transliterate(string("Привет мир"))), "Privet mir");
    EXPECT_EQ(value_of(txt::transliterate(string("Ελληνικά"), string("Greek-Latin"))), "Ellēniká");
    EXPECT_EQ(value_of(txt::transliterate(string(""))), "");
    EXPECT_EQ(value_of(txt::transliterate(string("plain ASCII 123"))), "plain ASCII 123");
    // to_ascii: Any-Latin, Latin-ASCII, lower case, runs of the rest one -
    EXPECT_EQ(value_of(txt::to_ascii(string("Zażółć gęślą jaźń"))), "zazolc-gesla-jazn");
    EXPECT_EQ(value_of(txt::to_ascii(string("  Привет, мир!  "))), "privet-mir");
    EXPECT_EQ(value_of(txt::to_ascii(string("北京"))), "bei-jing");
    EXPECT_EQ(value_of(txt::to_ascii(string("---"))), "");
    EXPECT_EQ(value_of(txt::to_ascii(string(""))), "");
    // a text not valid UTF-8: each bad byte U+FFFD, then not ASCII: a -
    EXPECT_EQ(value_of(txt::to_ascii(string(std::string_view("a\xFF" "b")))), "a-b");
}

// A built-in transform's text of any length is transformed whole (DESIGN
// 1060): U+FDFA (ARABIC LIGATURE SALLALLAHOU ALAYHE WASALLAM) is 18 code
// points by its compatibility decomposition (15 Arabic letters of 2 bytes and
// 3 spaces, 33 bytes: python3 unicodedata, UCD 16), and 21 at a step inside
// Any-Latin. Under the growth bound of 16 times the text of DESIGN 615,
// to_ascii refused 209 716 copies of it and Any-NFKD 524 289; under 32 times
// every built-in stays below the bound, here at both those sizes and at 1 Mi
// copies. The texts expected are ICU 78's for one copy (uconv -x Any-Latin:
// "ṣly̱ ạllh ʿlyh wslm"; -x "Any-Latin; Latin-ASCII": "sly allh ʿlyh wslm"),
// repeated: ICU writes three copies as the three of one
TEST(Transliterate, BuiltInsTakeAnyLengthOfTheLongestExpansion) {
    auto ligatures = [](size_t n) {
        std::string s;
        s.reserve(3 * n);
        for (size_t i = 0; i < n; ++i) {
            s += "\xEF\xB7\xBA";
        }
        return string(s);
    };
    auto repeated = [](std::string_view one, size_t n) {
        std::string s;
        s.reserve(one.size() * n);
        for (size_t i = 0; i < n; ++i) {
            s += one;
        }
        return s;
    };
    const auto nfkd = txt::transliterator::find(string("Any-NFKD")).value();
    const auto latin = txt::transliterator::find(string("Any-Latin")).value();
    const std::string latin_one = "\xE1\xB9\xA3ly\xCC\xB1 \xE1\xBA\xA1llh \xCA\xBFlyh wslm";   // ṣly̱ ạllh ʿlyh wslm
    for (size_t n : {size_t(209716), size_t(524289), size_t(1) << 20}) {
        const string text = ligatures(n);
        auto d = nfkd.transform(text);
        ASSERT_TRUE(d.has_value()) << n;
        EXPECT_EQ(d->size(), size_t(33) * n);
        auto l = latin.transform(text);
        ASSERT_TRUE(l.has_value()) << n;
        EXPECT_EQ(l->as_string_view(), repeated(latin_one, n)) << n;
        EXPECT_EQ(value_of(txt::transliterate(text)), *l);
        EXPECT_EQ(value_of(txt::to_ascii(text)).as_string_view(), repeated("sly-allh-lyh-wslm", n)) << n;
    }
}

// The growth bound itself, at its edge, by rules of the test's own that hand
// what they wrote back to themselves: each a writes 32 x and a b after the
// cursor, read again and written as 32 y, 64 code points of one. The bound
// lets a text of n code points grow by 31 n + 1 Mi: 63 n <= 31 n + 2^20 up
// to n = 32 768, one more is past it
TEST(Transliterate, TheGrowthBoundAtItsEdge) {
    const std::string xs(32, 'x'), ys(32, 'y');
    auto t = txt::transliterator::from_rules(string("a > " + xs + " | b; b > " + ys + ";")).value();
    auto at = t.transform(string(std::string(32768, 'a')));
    ASSERT_TRUE(at.has_value());
    EXPECT_EQ(at->size(), size_t(64) * 32768);
    EXPECT_EQ(at->as_string_view().substr(0, 64), xs + ys);
    auto past = t.transform(string(std::string(32769, 'a')));
    ASSERT_FALSE(past.has_value());
    EXPECT_EQ(past.error().why(), txt::transform_error::reason::limit_exceeded);
    EXPECT_EQ(past.error().message(), "transform: the text would grow past 32 times its length and 1 Mi code points");
    // 32 times and no more, past the floor: never the bound
    auto even = txt::transliterator::from_rules(string("a > " + xs + ";")).value();
    auto big = even.transform(string(std::string(size_t(3) << 20, 'a')));
    ASSERT_TRUE(big.has_value());
    EXPECT_EQ(big->size(), size_t(32) * (size_t(3) << 20));
}

// A rule that deletes (writes nothing) consumes its text: 64 deletions in a
// row are not 64 applications that leave the cursor where it was (DESIGN
// 1013). The guard against rules that loop counted them so: on the base a
// run of 65 combining marks under [:Mn:] > ; kept one of them, 300 kept four
// (each 64th left as it was, nothing said); before this fix the package's
// own form answered limit_exceeded. ICU 78 (uconv -x "[:Mn:] > ;"): "ab"
TEST(TransliterateRules, ADeletionRunIsNoLoop) {
    for (size_t n : {size_t(64), size_t(65), size_t(300), size_t(100000)}) {
        std::string marks;
        for (size_t i = 0; i < n; ++i) {
            marks += "\xCC\x81";   // U+0301
        }
        EXPECT_EQ(rules("[:Mn:] > ;", ("a" + marks + "b").c_str()), "ab") << n;
    }
    // a rule that writes nothing and does not move on is still one
    const std::string stall = "limit: transform: the rules apply without moving on (64 times at one place, or 16 times a "
                              "code point in a pass)";
    EXPECT_EQ(rules("a > | a;", "aa"), stall);
    // a deletion of text the rules handed back through the cursor is no
    // progress: text of the pass read before (the review of DESIGN 1013,
    // D4: 64 b written back and deleted one at a time stop at one place;
    // 63 do not). ICU 78 stops it too ("xby")
    EXPECT_EQ(rules(("a > |" + std::string(64, 'b') + "; b > ;").c_str(), "xay"), stall);
    EXPECT_EQ(rules(("a > |" + std::string(63, 'b') + "; b > ;").c_str(), "xay"), "xy");
}

// The review of DESIGN 1013, D1: a rule's match that the work bound cut
// short at the last code point of a pass, or of a filter's run with no step
// after it, was taken for "no rule matched", the code point passed and the
// text answered ("} a > b;" over "a": 1 048 574 b and the a, a value). A
// match cut by the work is the error at every exit
TEST(TransliterateRules, WorkRunningOutAtTheLastCodePointIsAnError) {
    const std::string work = "limit: transform: past the work of 1 024 steps a code point of the text and 1 Mi";
    EXPECT_EQ(rules("} a > b;", "a"), work);
    EXPECT_EQ(rules("} a > b;", "ba"), work);
    EXPECT_EQ(rules("} a > b;", "ab"), work);                   // mid-text, as before
    EXPECT_EQ(rules(":: [a] ; } a > b;", "xxax"), work);        // the end of a filter's run
    EXPECT_EQ(rules(":: [a] ; } a > b; :: Null ;", "xxax"), work);
    // the offset: where the filter's run began, the a's byte
    auto t = txt::transliterator::from_rules(string(":: [a] ; } a > b;")).value();
    auto out = t.transform(string("xxax"));
    ASSERT_FALSE(out.has_value());
    EXPECT_EQ(out.error().offset(), 2u);
}

// The review of DESIGN 1013, D4: a called transform that ran out of the
// call's work answers the work's sentence, not the growth bound's. The
// call's argument is the rest of the text at each code point, so the work
// is the square of the text: 300 code points pass the floor of 1 Mi
TEST(TransliterateRules, ACallOutOfWorkNamesTheWork) {
    std::string text;
    for (int i = 0; i < 300; ++i) {
        text += "ä";
    }
    EXPECT_EQ(rules("(ä) } ([ä]*) > $1 &Any-Remove(&Latin-ASCII($2));", text.c_str()),
              "limit: transform: past the work of 1 024 steps a code point of the text and 1 Mi");
    EXPECT_EQ(rules("(ä) } ([ä]*) > $1 &Any-Remove(&Latin-ASCII($2));", "ääää"), "ääää");
}

// The review of DESIGN 1013, D2: the memos of a pass's quantifier runs were
// made, zeroed and charged by every quantifier of the rule set at each
// pass: 20 000 quantifiers and a filter making a pass of each a of "ab" x
// 16 000 ran out of the work at byte 13 096, where the base answered in 2
// ms. They are made once a call, each pass stamping what it writes
TEST(TransliterateRules, MemosOfRunsMadeOnceACall) {
    auto with = [](size_t quantifiers) {
        std::string r = ":: [a] ;\na b* > c;\nq";
        for (size_t k = 0; k < quantifiers; ++k) {
            r += "x*";
        }
        return txt::transliterator::from_rules(string(r + " > y;\n")).value();
    };
    std::string ab;
    for (int k = 0; k < 16000; ++k) {
        ab += "ab";
    }
    std::string cb;
    for (int k = 0; k < 16000; ++k) {
        cb += "cb";   // each a its own run, the b outside it: the base's answer
    }
    const string text(ab);
    auto q = with(20000);
    auto made = q.transform(text);
    ASSERT_TRUE(made.has_value());
    EXPECT_EQ(std::string(made->as_string_view()), cb);
    // a pass costs what it reads, not the rule set's quantifiers: 4 000 and
    // 16 000 of them over the same text (16 000 passes) within 1.5 times
    // (the memos made each pass: about 4 times)
    auto q1 = with(4000), q4 = with(16000);
    const auto c = linearity::compare([&] { return q1.transform(text).value(); }, [&] { return q4.transform(text).value(); },
                                      1.5, linearity::Options{.repeats = 3});
    EXPECT_TRUE(c.within) << c.describe();
}

// The review of round 1 (R1): the memos' room of a rule set was found by a
// scan of the call's rooms, a step charged for each, and made for each rule
// set at the size of every quantifier of its text of rules: a filter's run
// of S :: steps cost S^2 steps, and ":: [a] ;" with S x "a b* > a; ::Null;"
// over "ab" x 2 000 was refused from S = 58 (round 0, a910fea4c, from 80:
// it charged a quarter of the text's quantifiers a pass, S^2 / 4 a run);
// over "ab" alone, 2 000 rule sets held 180 MB of rooms. One room a text of
// rules, found by a keyed table at no charge
namespace {
    txt::transliterator steps_of(int quantified) {
        std::string r = ":: [a] ;\n";
        for (int k = 0; k < quantified; ++k) {
            r += "a b* > a;\n::Null;\n";
        }
        return txt::transliterator::from_rules(string(r)).value();
    }
}

TEST(TransliterateRules, MemoRoomsFoundAtNoCharge) {
    std::string ab;
    for (int k = 0; k < 2000; ++k) {
        ab += "ab";
    }
    // the text as it was (a b* > a writes what it reads); round 0 answered
    // limit_exceeded at 80 (offset 3 792) and 100 (2 560) where its charge of
    // the room a pass passed the work: these are no stricter than it
    for (int n : {64, 80, 100}) {
        auto out = steps_of(n).transform(string(ab));
        ASSERT_TRUE(out.has_value()) << n;
        EXPECT_EQ(std::string(out->as_string_view()), ab) << n;
    }
    // the work one filter's run spends, counted by the call: linear in the
    // rule sets (4 times them: about 4 times the work; S^2 was 16)
    auto work_of = [](int n) {
        auto out = steps_of(n).transform(string("ab"));
        EXPECT_TRUE(out.has_value()) << n;
        return txt::detail::transform_work_spent.load();
    };
    const uint64_t w1 = work_of(256), w4 = work_of(1024);
    EXPECT_GT(w1, 256u);
    EXPECT_LE(double(w4) / double(w1), 4.5) << w1 << " " << w4;
    // 8 000 rule sets over one filter's run: within the work, one room
    EXPECT_TRUE(steps_of(8000).transform(string("ab")).has_value());
}

// A segment is copied when its rule is written, not at each place the rule
// is tried: a ([ab]*) c over (ab)^n copied the rest of the text at each a
// (n = 64 000: 9.4 s, uncounted by the work). And a segment the match did
// not take is empty (ICU 78's utrans on these rules: "[a][]", "cx[][a]");
// it was the text an earlier match took
TEST(TransliterateRules, SegmentsAreCopiedWhenWritten) {
    auto t = txt::transliterator::from_rules(string("a ([ab]*) c > x;")).value();
    auto ab = [](size_t n) {
        std::string s;
        for (size_t k = 0; k < n; ++k) {
            s += "ab";
        }
        return string(s);
    };
    EXPECT_LINEAR(ab, [&](const string& s) { return t.transform(s).value(); }, linearity::Options{.n = 4096, .repeats = 1});
    EXPECT_EQ(rules("a ([ab]*) c > x;", "abababc"), "x");
    EXPECT_EQ(rules("(a)? b > \\[ $1 \\];", "abb"), "[a][]");
    EXPECT_EQ(rules("(a)? b > \\[ $1 \\]; (c) d > $1;", "cxbab"), "cx[][a]");
    EXPECT_EQ(rules("(ä) } ([ä]*) > $1 \\[ $2 \\];", "äää"), "ä[ää]ä[ä]ä[]");   // ICU 78 alike
}

// The most code points one code point becomes by the steps through the
// string API, over every code point (python3 unicodedata, UCD 16, and its
// str.lower/upper/title: NFD 4, NFC 3, NFKD and NFKC 18, lower 2, upper and
// title 3): the largest a built-in's step through them makes, 18 (U+FDFA),
// under the growth bound of 32 (DESIGN 1060)
TEST(Transliterate, StringStepExpansionsOverTheWholeOfUnicode) {
    unsigned nfd = 0, nfc = 0, nfkd = 0, nfkc = 0, lower = 0, upper = 0, title = 0;
    auto points = [](const string& s) { return unsigned(s.rune_count()); };
    char room[4];
    for (char32_t c = 0; c <= 0x10FFFF; ++c) {
        if (c >= 0xD800 && c <= 0xDFFF) {
            continue;
        }
        const string one(std::string_view(room, utf8::encode(c, room)));
        nfd = std::max(nfd, points(txt::normalize(one, txt::nfd)));
        nfc = std::max(nfc, points(txt::normalize(one, txt::nfc)));
        nfkd = std::max(nfkd, points(txt::normalize(one, txt::nfkd)));
        nfkc = std::max(nfkc, points(txt::normalize(one, txt::nfkc)));
        lower = std::max(lower, points(txt::to_lower_full(one)));
        upper = std::max(upper, points(txt::to_upper_full(one)));
        title = std::max(title, points(txt::to_title(one)));
    }
    EXPECT_EQ(nfd, 4u);
    EXPECT_EQ(nfc, 3u);
    EXPECT_EQ(nfkd, 18u);
    EXPECT_EQ(nfkc, 18u);
    EXPECT_EQ(lower, 2u);
    EXPECT_EQ(upper, 3u);
    EXPECT_EQ(title, 3u);
    EXPECT_LT(nfkd, unsigned(txt::detail::GrowthPerCodePoint));
}

// Every built-in over the whole of Unicode at once, its code points in order
// (each between its neighbours, the contexts of every rule met): the whole
// text, never limit_exceeded
TEST(Transliterate, BuiltInsOverTheWholeOfUnicode) {
    std::string all;
    char room[4];
    for (char32_t c = 0; c <= 0x10FFFF; ++c) {
        if (c < 0xD800 || c > 0xDFFF) {
            all.append(room, utf8::encode(c, room));
        }
    }
    const string text(all);
    vector<string> ids = txt::transliterator::ids();
    ids.push_back(string("Any-Latin; Latin-ASCII"));
    for (const string& id : ids) {
        auto made = txt::transliterator::find(id).value().transform(text);
        EXPECT_TRUE(made.has_value()) << id.as_string_view() << ": " << (made ? "" : made.error().message().c_str());
    }
    EXPECT_FALSE(value_of(txt::to_ascii(text)).empty());
}

//------------------------------------------------------------------------
// find: IDs, compounds, filters, aliases, inverses
//------------------------------------------------------------------------
TEST(Transliterate, Find) {
    // case aside; a BCP 47 form; a target alone is Any-…
    EXPECT_EQ(tr("cyrillic-latin", "да"), "da");
    EXPECT_EQ(tr("und-Latn-t-und-cyrl", "да"), "da");
    EXPECT_EQ(tr("Lower", "ABC"), "abc");
    EXPECT_EQ(tr("Any-Upper", "straße"), "STRASSE");
    EXPECT_EQ(tr("NFD", "é"), "e\xCC\x81");
    EXPECT_EQ(tr("Null", "x"), "x");
    EXPECT_EQ(tr("Remove", "x"), "");
    // a compound; a filter of a step; a filter of the whole
    EXPECT_EQ(tr("Any-Latin; Latin-ASCII", "Жё"), "Ze");   // Ž ë, then ASCII (ICU 78: "Ze")
    EXPECT_EQ(tr("[:Greek:] Greek-Latin", "αβ да"), "ab да");
    EXPECT_EQ(tr("[a-c]; Upper", "abcdef"), "ABCdef");
    EXPECT_EQ(tr("NFD; [:Nonspacing Mark:] Remove; NFC", "Crème brûlée"), "Creme brulee");
    for (const char* bad : {"No-Such", "", ";", "[a", "Latin-ASCII junk", "NFD (", "Any-Klingon"}) {
        auto t = txt::transliterator::find(string(bad));
        EXPECT_FALSE(t.has_value()) << bad;
        if (!t) {
            EXPECT_EQ(t.error().offset(), 0u);
            EXPECT_FALSE(t.error().message().empty());
        }
    }
    EXPECT_THROW(txt::transliterator(string("No-Such")), bad_expected_access<txt::transform_error>);
    EXPECT_THROW(txt::transliterate(string("x"), string("No-Such")), bad_expected_access<txt::transform_error>);
}

TEST(Transliterate, Inverses) {
    auto c = txt::transliterator::find(string("Cyrillic-Latin")).value();
    EXPECT_TRUE(c.has_inverse());
    auto back = c.inverse();
    EXPECT_EQ(back.id(), "Latin-Cyrillic");
    EXPECT_EQ(back.transform(string("Privet")), "Привет");
    EXPECT_EQ(back.inverse().id(), "Cyrillic-Latin");
    // a compound: its steps backward, each by its inverse
    auto nfd = txt::transliterator::find(string("NFD; Lower")).value();
    EXPECT_EQ(nfd.inverse().id(), "Any-Upper; Any-NFC");
    EXPECT_EQ(nfd.inverse().transform(string("e\xCC\x81")), "É");
    // one way only: the identity, has_inverse false
    auto han = txt::transliterator::find(string("Han-Latin")).value();
    EXPECT_FALSE(han.has_inverse());
    EXPECT_EQ(han.inverse().transform(string("中")), "中");
    auto any = txt::transliterator::find(string("Any-Latin")).value();
    EXPECT_FALSE(any.has_inverse());
    // the identity
    txt::transliterator none;
    EXPECT_EQ(none.transform(string("abc")), "abc");
    EXPECT_TRUE(none.has_inverse());
    EXPECT_EQ(none.id(), "Any-Null");
    // copies share
    auto copy = c;
    EXPECT_TRUE(copy == c);
    EXPECT_FALSE(copy == back);
}

TEST(Transliterate, Ids) {
    auto ids = txt::transliterator::ids();
    auto in = [&](const char* id) {
        for (const auto& x : ids) {
            if (x == id) {
                return true;
            }
        }
        return false;
    };
    for (const char* id : {"Cyrillic-Latin", "Latin-Cyrillic", "Han-Latin", "Latin-ASCII", "Any-Latin", "Any-NFD",
                           "Katakana-Latin", "Any-Accents", "Fullwidth-Halfwidth"}) {
        EXPECT_TRUE(in(id)) << id;
    }
    EXPECT_FALSE(in("InterIndic-Latin"));   // CLDR's internal steps are not listed
    for (size_t k = 1; k < ids.size(); ++k) {
        EXPECT_LT(ids[k - 1], ids[k]);
    }
    for (const auto& id : ids) {
        EXPECT_TRUE(txt::transliterator::find(id).has_value()) << id;
    }
}

//------------------------------------------------------------------------
// Rules (UTS #35 Part 2, 10.3)
//------------------------------------------------------------------------
TEST(TransliterateRules, ConversionRules) {
    // the first rule in order that matches at the cursor; then on after what it wrote
    EXPECT_EQ(rules("ab > x; a > y; b > z;", "abab ba"), "xx zy");
    // the arrows: > → < ← <> ↔ ; a backward rule is not used forward
    EXPECT_EQ(rules("a → b; c ← d; e ↔ f; g <> h; i < j;", "acegi"), "bcfhi");
    // what a rule wrote is not read again by it: the cursor is after it
    EXPECT_EQ(rules("a > aa;", "aaa"), "aaaaaa");
    // nothing matches: the code point passes as it is
    EXPECT_EQ(rules("x > y;", "abc"), "abc");
    // an empty output deletes
    EXPECT_EQ(rules("a > ;", "banana"), "bnn");
}

TEST(TransliterateRules, Contexts) {
    // a { b } c: b where a is before and c after; the contexts are not changed
    EXPECT_EQ(rules("a { b } c > X;", "abc ab bc"), "aXc ab bc");
    // the context before sees what earlier rules wrote
    EXPECT_EQ(rules("a > b; b { c > X;", "ac"), "bX");
    // ^ the text's start, $ its end
    EXPECT_EQ(rules("^ a > X; a } $ > Y;", "aaa"), "XaY");
    // a set with $ holds the text's ends (the first a; the last after its
    // space); a complement holds them too (the first a, not the one after b)
    EXPECT_EQ(rules("[$\\ ] { a > X;", "a ba a"), "X ba X");
    EXPECT_EQ(rules("[^b] { a > X;", "aba"), "Xba");
}

TEST(TransliterateRules, Cursor) {
    // | where the cursor goes: what is after it is read again
    EXPECT_EQ(rules("a > b | c; c > d;", "a"), "bd");
    // @ before | at the start: the cursor back into the text before
    EXPECT_EQ(rules("b > @| c; a c > X;", "ab"), "X");
    // @ after |: the cursor past text after the output, which is not read
    EXPECT_EQ(rules("a > x | @; b > Y;", "ab b"), "xb Y");
}

TEST(TransliterateRules, SegmentsAndQuantifiers) {
    // ( ) a segment, $1 what it matched
    EXPECT_EQ(rules("(a+) b > $1 $1;", "aab b"), "aaaa b");
    EXPECT_EQ(rules("([a-c]) ([0-9]) > $2 $1;", "a1 b2 d3"), "1a 2b d3");
    // * + ? as far as they go, never given back
    EXPECT_EQ(rules("x a* > Y;", "xaaab x"), "Yb Y");
    EXPECT_EQ(rules("a+ > Z;", "baaab"), "bZb");
    EXPECT_EQ(rules("x? y > Q;", "xy y"), "Q Q");
    EXPECT_EQ(rules("a* a > Z;", "aaa"), "aaa");   // the * takes every a, none is left for the next
}

// A quantifier over a group that may match nothing, (X*)+ and (X?)+: the
// empty match counts once, as ICU 78 takes it (DESIGN 1028; the re-review
// of 1013: "a(b*)+ > x;" over "ad" gave "ad", ICU 78's uconv -x gives "xd").
// Expected texts are uconv's (Homebrew icu4c 78, run 2026-11-06)
TEST(TransliterateRules, AQuantifiedGroupThatMatchesNothingCountsOnce) {
    EXPECT_EQ(rules("a(b*)+ > x;", "ad"), "xd");
    EXPECT_EQ(rules("a(b?)+ > x;", "ad"), "xd");
    EXPECT_EQ(rules("a(b*)+ > x;", "abbd"), "xd");
    EXPECT_EQ(rules("a(b*)+ > \\[$1\\];", "ad"), "[]d");
    EXPECT_EQ(rules("a(b?)+ c > x;", "ac"), "x");
    EXPECT_EQ(rules("a(b*)* > x;", "ad"), "xd");   // * took it before, as now
}

namespace {
    // A random rule of segments and quantifiers over a, b, c, d (DESIGN
    // 1028): a key of one to four elements, each a letter, a set or a
    // segment, quantified or not, nested up to two deep; the output a letter
    // and, when the key has segments, $1. `nothing`: the key can match no
    // code point at all (every element of it can)
    struct SegmentRules {
        std::mt19937 rng;
        int segments = 0;
        bool nothing = false;

        explicit SegmentRules(uint32_t seed)
        : rng(seed) {
        }

        int pick(int n) {
            return int(rng() % uint32_t(n));
        }

        std::string element(int depth, bool& empty) {
            std::string e;
            empty = false;
            int kind = pick(depth < 2 && segments < 9 ? 3 : 2);
            if (kind == 0) {
                e = std::string(1, char('a' + pick(4)));
            } else if (kind == 1) {
                e = pick(2) ? "[ab]" : "[cd]";
            } else {
                ++segments;   // parentheses are a segment in UTS #35's syntax, at most nine
                e = "(";
                empty = true;
                for (int k = 0, n = 1 + pick(2); k < n; ++k) {
                    bool inner = false;
                    e += element(depth + 1, inner);
                    empty &= inner;
                }
                e += ")";
            }
            static const char* const quants[] = {"", "", "*", "+", "?"};
            const int q = pick(5);
            empty |= q == 2 || q == 4;
            return e + quants[q];
        }

        std::string rule() {
            segments = 0;
            nothing = true;
            std::string key;
            for (int k = 0, n = 1 + pick(4); k < n; ++k) {
                bool empty = false;
                key += element(0, empty);
                nothing &= empty;
            }
            std::string out = std::string(1, char('w' + pick(3)));
            if (segments) {
                out += "\\[$1\\]";
            }
            return key + " > " + out + ";";
        }

        std::string text() {
            std::string t;
            for (int k = 0, n = pick(9); k < n; ++k) {
                t.push_back(char('a' + pick(5)));   // 'e' a letter no rule names
            }
            return t;
        }
    };

#if !defined(_WIN32)
    // uconv -x of the rules over the lines of a file, each line its own text
    // (no rule reads a line feed), under a time cap of 10 s a call
    // (tests/common/capped_run.h): what it printed, whether it succeeded and
    // whether the cap ended it, a dropped query the test counts
    sgcl_test::capped_run icu_lines(const std::string& uconv, const std::string& rule, const std::string& file) {
        return sgcl_test::run_capped("'" + uconv + "' -f utf-8 -t utf-8 -x '" + rule + "' '" + file + "'", 10);
    }
#endif
}

// Random rules of segments and quantifiers against ICU 78's uconv (the
// oracle, run; skipped where it is absent): every text answered as ICU does.
// SGCL_TRANSLIT_RULES sets how many rules (400 by default; the package ran
// 20 000); a rule ICU refuses, and one it does not answer within its cap
// (a dropped query), is counted apart, never compared. The one deliberate difference: a key
// that can match nothing (a* > y;) matches nothing at every place forever;
// ICU 78 writes its output again and again until a cap of its own ("a* >
// y;" over "cce" is 65 y's and cce), the library ends at its bound of work
// with limit_exceeded (RULES §5 "Nothing silent"): such a rule is counted
// apart and checked to end so, never compared
TEST(TransliterateRules, RandomSegmentRulesAgainstIcu) {
#if defined(_WIN32)
    GTEST_SKIP() << "the capped run of a reference program is POSIX-only (tests/common/capped_run.h)";
#else
    const std::string uconv = "/opt/homebrew/opt/icu4c/bin/uconv";
    if (std::FILE* f = std::fopen(uconv.c_str(), "r")) {
        std::fclose(f);
    } else {
        GTEST_SKIP() << "no uconv at " << uconv;
    }
    size_t count = 400;
    if (const char* e = std::getenv("SGCL_TRANSLIT_RULES"); e && *e) {
        count = size_t(std::strtoull(e, nullptr, 10));
    }
    sgcl_test::TempDir dir("sgcl-translit");
    const std::string file = dir.str() + "/texts.txt";
    SegmentRules gen(1028);
    size_t compared = 0, dropped = 0, icu_refused = 0, ours_refused = 0, differ = 0, matching_nothing = 0;
    for (size_t i = 0; i < count; ++i) {
        std::string rule = gen.rule();
        if (gen.nothing) {
            ++matching_nothing;
            auto t = txt::transliterator::from_rules(string(rule));
            ASSERT_TRUE(t.has_value()) << rule;
            auto r = t->transform(string("cce"));
            ASSERT_FALSE(r.has_value()) << rule;
            EXPECT_EQ(r.error().why(), txt::transform_error::reason::limit_exceeded) << rule;
            for (int k = 0; k < 8; ++k) {
                (void)gen.text();   // the texts the rule would have had: the sequence as before
            }
            continue;
        }
        std::vector<std::string> texts;
        std::string lines;
        for (int k = 0; k < 8; ++k) {
            texts.push_back(gen.text());
            lines += texts.back() + "\n";
        }
        {
            std::FILE* f = std::fopen(file.c_str(), "wb");
            ASSERT_NE(f, nullptr);
            std::fwrite(lines.data(), 1, lines.size(), f);
            std::fclose(f);
        }
        const sgcl_test::capped_run answer = icu_lines(uconv, rule, file);
        if (answer.capped) {
            ++dropped;
            continue;
        }
        if (answer.status != 0) {
            ++icu_refused;
            continue;
        }
        const std::string& icu = answer.out;
        auto t = txt::transliterator::from_rules(string(rule));
        if (!t) {
            ++ours_refused;
            ADD_FAILURE() << "refused where ICU reads it: " << rule << ": " << t.error().message().c_str();
            continue;
        }
        std::string ours;
        for (const std::string& x : texts) {
            auto r = t->transform(string(x));
            ASSERT_TRUE(r.has_value()) << rule << " over " << x;
            ours += std::string(r->as_string_view()) + "\n";
        }
        if (ours != icu) {
            ++differ;
            if (differ <= 20) {
                ADD_FAILURE() << rule << "\n texts:\n" << lines << " ours:\n" << ours << " ICU:\n" << icu;
            }
        }
        ++compared;
    }
    std::printf("[ RandomSegmentRulesAgainstIcu ] %zu rules compared, %zu differ, %zu dropped (ICU past its cap), %zu refused by ICU, "
                "%zu refused by us, %zu keys matching nothing (ended at the bound)\n",
                compared, differ, dropped, icu_refused, ours_refused, matching_nothing);
    EXPECT_EQ(differ, 0u);
    EXPECT_GT(compared, count / 2);
#endif
}

// A key that can match nothing (DESIGN 1028; the review's D3): the page's
// rule (transliterator/from_rules.md, Notes) is that such a key matches
// nothing at every place before the end of the text, a transform reaching
// such a place ending at its bound of work, while at the end of the text the
// key is not tried. Derived from it, for "a* > y;" and "(a?)+ > y;":
//   ""    the end at once, the key never tried: ""
//   "aaa" the key takes "aaa" (a quantifier gives nothing back), writes y,
//         and the cursor stands at the end: "y"
//   "cce" the key matches nothing before "c": limit_exceeded
//   "b"   the key matches nothing before "b": limit_exceeded
// ICU 78 (Homebrew icu4c 78, uconv -x, run 2026-11-07), for the record and
// the same for both rules: "" gives 17 y's, "aaa" 65 y's, "cce" 65 y's and
// cce, "b" 33 y's and b; the test asserts the library's answers only
TEST(TransliterateRules, AKeyMatchingNothingIsNotTriedAtTheEnd) {
    for (const char* rule : {"a* > y;", "(a?)+ > y;"}) {
        auto t = txt::transliterator::from_rules(string(rule));
        ASSERT_TRUE(t.has_value()) << rule;
        auto empty = t->transform(string(""));
        ASSERT_TRUE(empty.has_value()) << rule;
        EXPECT_EQ(empty->as_string_view(), "") << rule;
        auto consumed = t->transform(string("aaa"));
        ASSERT_TRUE(consumed.has_value()) << rule;
        EXPECT_EQ(consumed->as_string_view(), "y") << rule;
        EXPECT_TRUE(limited(t->transform(string("cce")))) << rule;
        EXPECT_TRUE(limited(t->transform(string("b")))) << rule;
    }
}

TEST(TransliterateRules, SetsVariablesQuotesEscapes) {
    EXPECT_EQ(rules("[a-z & [^aeiou]] > C;", "hello"), "CeCCo");
    EXPECT_EQ(rules("[[a-z] - [aeiou]] > C;", "hello"), "CeCCo");
    EXPECT_EQ(rules("[:Lu:] > U;", "aBcD"), "aUcU");
    EXPECT_EQ(rules("\\p{script=Greek} > G;", "aβγ"), "aGG");
    EXPECT_EQ(rules("[[:Latin:]&[:Ll:]] > l;", "aÄb"), "lÄl");
    EXPECT_EQ(rules("[{ch}c] > K;", "chc"), "KK");
    EXPECT_EQ(rules("$v = [aeiou]; $v > V; $w = xy; $w > W;", "axyo"), "VWV");
    EXPECT_EQ(rules("'a>b' > '{x}'; \\u0041 > \\x{1F600}; '' > q;", "a>bA'"), "{x}😀q");
    EXPECT_EQ(rules("a > '\\';", "a"), "\\");
    // # a comment to the line's end; white space between elements does not count
    EXPECT_EQ(rules("a b > c d; # a b > x\nq > r ;", "ab q"), "cd r");
    // . any code point but a line end
    EXPECT_EQ(rules("x . > Y;", "xa x\n"), "Y x\n");
}

TEST(TransliterateRules, TransformsAndFilters) {
    // ::Id a step of its own between passes of rules
    EXPECT_EQ(rules("a > A; :: Lower; A > b;", "a"), "a");
    EXPECT_EQ(rules(":: NFD; e > E; :: NFC;", "é"), "É");
    // a filter of the whole: what is outside it is not changed, and parts the runs
    EXPECT_EQ(rules(":: [ab]; a > c; b > d;", "abxab"), "cdxcd");
    // a step's filter
    EXPECT_EQ(rules(":: [a] Upper; b > c;", "ab"), "Ac");
    // a function: &Id( … ) of what is written inside
    EXPECT_EQ(rules("(x+) > &Any-Upper($1) '!';", "xx y"), "XX! y");
}

// The filter's runs are found sixteen code points at a time (c1-g2-fix2):
// runs in and out of it of every length from 0 to 40, of ASCII and of code
// points past it, the result as a code point at a time gives it (each in the
// filter upper-cased, the rest as it is)
TEST(TransliterateRules, FilterRunsAtEveryLength) {
    auto t = txt::transliterator::from_rules(string(":: [a-mą-ż] Upper;")).value();
    for (size_t k = 0; k <= 40; ++k) {
        std::string in, expected;
        for (size_t m = 0; m < k; ++m) {
            in += "ab";   // in
            expected += "AB";
        }
        for (size_t m = 0; m < k; ++m) {
            in += "nz";   // out
            expected += "nz";
        }
        for (size_t m = 0; m < k; ++m) {
            in += "ćx";   // in, out
            expected += "Ćx";
        }
        for (size_t m = 0; m < k; ++m) {
            in += "żń";   // in (ż U+017C, ń U+0144: both within ą-ż, U+0105-U+017C)
            expected += "ŻŃ";
        }
        for (size_t m = 0; m < k; ++m) {
            in += "ßa";   // out (past ASCII), in
            expected += "ßA";
        }
        EXPECT_EQ(std::string(t.transform(string(in)).value().as_string_view()), expected) << k;
    }
}

TEST(TransliterateRules, InverseOfRules) {
    auto t = txt::transliterator::from_rules(string(":: [a-z]; :: NFD (NFC); a ↔ b; c > d; e < f; :: ([b-z]);"))
                 .value();
    EXPECT_EQ(t.transform(string("acef")), "bdef");
    EXPECT_TRUE(t.has_inverse());
    auto back = t.inverse();
    // backward: ↔ and < rules from their right side, the inverse filter
    EXPECT_EQ(back.transform(string("bdf a")), "ade a");
    EXPECT_EQ(back.id(), "Custom");
}

TEST(TransliterateRules, BoundsAndGuards) {
    // every bound passed is limit_exceeded, the place where the run began
    // (DESIGN 1013; it was the rest of the text as it is, with nothing said).
    // A rule that never moves the cursor on: 64 applications at one place
    const std::string stall = "limit: transform: the rules apply without moving on (64 times at one place, or 16 times a "
                              "code point in a pass)";
    EXPECT_EQ(rules("a > | a;", "aa"), stall);
    // applications that leave the cursor short of where it was are a pass's
    // 16 a code point of its text and 64 (a loop that writes as it goes stops
    // there, not at the output's bound of 1 MiB; a fuzzed rule set took 64
    // applications a code point of a MiB, 1.6 s)
    EXPECT_EQ(rules("c > | cc;", "c"), stall);
    EXPECT_EQ(rules("c > | cc; x > y;", std::string(1000, 'x').c_str()), std::string(1000, 'y'));
    // output past 32 times the input and a MiB (DESIGN 1060; 16 before):
    // 100 000 a written as 100 x each would be 10 M code points against
    // 4 248 576
    std::string many(100000, 'a');
    auto grow = txt::transliterator::from_rules(string("a > xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
                                                       "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx;")).value();
    auto out = grow.transform(string(many));
    ASSERT_TRUE(limited(out));
    EXPECT_EQ(out.error().message(), "transform: the text would grow past 32 times its length and 1 Mi code points");
    EXPECT_EQ(out.error().offset(), 0u);   // no filter: one run, from the first byte
    // at the bound: six a may grow by 31 x 6 + 2^20 = 1 048 762 code
    // points, so a rule of 174 794 x (each a grown by 174 793: 1 048 758 in
    // all) is made, 1 048 764 code points, and one of 174 795 (1 048 764 of
    // growth) is past it
    std::string r = "a > ";
    r.append(size_t(174794), 'x');
    r += ";";
    auto at_bound = txt::transliterator::from_rules(string(r)).value().transform(string("aaaaaa"));
    ASSERT_TRUE(at_bound.has_value());
    EXPECT_EQ(at_bound->size(), 1048764u);
    std::string past = "a > ";
    past.append(size_t(174795), 'x');
    past += ";";
    EXPECT_TRUE(limited(txt::transliterator::from_rules(string(past)).value().transform(string("aaaaaa"))));
    // the bound is the whole call's: passes one after another, and runs of a
    // filter one after another, do not multiply it (each pass here makes 20 of
    // one, five passes 3.2 M of one without the shared bound)
    std::string pass = "a > aaaaaaaaaaaaaaaaaaaa; :: Null;";
    std::string passes;
    for (int i = 0; i < 5; ++i) {
        passes += pass;
    }
    std::string few(1000, 'a');
    EXPECT_TRUE(limited(txt::transliterator::from_rules(string(passes)).value().transform(string(few))));
    // runs of a filter: 20 000 a each made 99 beside 20 000 b, 2 000 000 code
    // points within 32 x 40 000 + 1 Mi; 100 000 of them (10 M) past it
    std::string apart;
    for (int i = 0; i < 20000; ++i) {
        apart += "ab";
    }
    auto filter_rules = txt::transliterator::from_rules(string(":: [a]; a > " + std::string(99, 'a') + ";")).value();
    auto filtered = filter_rules.transform(string(apart));
    ASSERT_TRUE(filtered.has_value());
    EXPECT_EQ(filtered->size(), 2000000u);
    std::string apart_more;
    for (int i = 0; i < 100000; ++i) {
        apart_more += "ab";
    }
    auto filtered_past = filter_rules.transform(string(apart_more));
    ASSERT_TRUE(limited(filtered_past));
    // the runs before the one where the bound was passed were done: it is a
    // run of one a, at an even byte past the first
    EXPECT_GT(filtered_past.error().offset(), 0u);
    EXPECT_EQ(filtered_past.error().offset() % 2, 0u);
    EXPECT_LT(filtered_past.error().offset(), apart_more.size());
    // a step other than rules that would pass the bound is not made: rules grow
    // the text to 15 times its length, then NFKD would make 18 code points of
    // each U+FDFA (27 M code points before, 49.5 MB of UTF-8; the bound 4.25 M)
    std::string fdfa;
    for (int i = 0; i < 15; ++i) {
        fdfa += "\uFDFA";
    }
    auto to_nfkd = txt::transliterator::from_rules(string("a > " + fdfa + "; ::NFKD;")).value();
    EXPECT_TRUE(limited(to_nfkd.transform(string(many))));
    // rules of more than 1 MiB
    std::string big(size_t(1) << 20, ' ');
    big += "a > b;";
    EXPECT_EQ(refused(big.c_str()), "rules of more than 1 MiB");
}

TEST(TransliterateRules, Refusals) {
    EXPECT_EQ(refused("a b"), "a rule without an arrow");
    EXPECT_EQ(refused("$x > y;"), "a variable used before it is defined");
    EXPECT_EQ(refused("a { b { c > d;"), "a second {");
    EXPECT_EQ(refused("(a > b;"), "a ( that does not close");
    EXPECT_EQ(refused("a) > b;"), "a ) with no ( before it");
    // the side written, its parentheses too (ICU 78 refuses both)
    EXPECT_EQ(refused("a > (b;"), "a ( that does not close");
    EXPECT_EQ(refused("a > b);"), "a ) with no ( before it");
    EXPECT_EQ(refused("a <> (b;"), "a ( that does not close");
    EXPECT_TRUE(txt::transliterator::from_rules(string("a > (b);")).has_value());
    EXPECT_EQ(refused("[a > b;"), "a set that does not close");
    EXPECT_EQ(refused("[z-a] > b;"), "a range of a set backwards");
    EXPECT_EQ(refused("* > b;"), "a quantifier after nothing");
    EXPECT_EQ(refused("a > [b];"), "a set where text is written");
    EXPECT_EQ(refused("a > $1;"), "a $n of a segment the rule does not have");
    EXPECT_EQ(refused("'a > b;"), "a quote that does not close");
    EXPECT_EQ(refused(":: No-Such ;"), "no transform of the name No-Such");
    EXPECT_EQ(refused("a > b; :: [a] ;"), "a filter of the whole rules after other rules");
    EXPECT_EQ(refused("(a)(b)(c)(d)(e)(f)(g)(h)(i)(j) > x;"), "more than nine segments");
    std::string deep(65, '[');
    deep += "a";
    deep += std::string(65, ']');
    deep += " > b;";
    EXPECT_EQ(refused(deep.c_str()), "sets nested more than 64 deep");
    EXPECT_TRUE(refused("[:NoSuchProperty:] > x;").find("a property no script") == 0);
    // the error's place: the byte of the rules where the reading stopped
    auto e = txt::transliterator::from_rules(string("a > b;\nc > $9;"));
    ASSERT_FALSE(e.has_value());
    EXPECT_EQ(e.error().offset(), 11u);
    // empty rules: the identity
    EXPECT_EQ(rules("", "abc"), "abc");
    EXPECT_EQ(rules("# only a comment", "abc"), "abc");
}

TEST(TransliterateRules, ManyRules) {
    // 65 536 rules: read; one more: refused
    std::string r;
    for (int i = 0; i < 65536; ++i) {
        r += "x > y;";
    }
    EXPECT_TRUE(txt::transliterator::from_rules(string(r)).has_value());
    r += "x > y;";
    EXPECT_EQ(refused(r.c_str()), "more than 65 536 rules");
}

// A quantifier of a quantifier is one (C1 of the review of 2026-10-18): each
// * + ? used to wrap the element before it again, and the matcher and the
// index went down the stack recursively, so 100 000 stars after an a (100 KB
// of rules) overflowed the stack in from_rules (SIGSEGV), and 40 000 took
// 8.3 s on "aaa". As they are matched (as far as they go, never given
// back), X** X*? X+* X?* X*+ X+? X?+ are X*, X?? is X?, X++ is X+; ICU 78
// reads a** and a*+ b too (a*+ b on "b": "x", the empty match of a*).
// On a thread of 128 KB.
TEST(TransliterateRules, QuantifiersOfQuantifiers) {
    std::string star = "a" + std::string(100000, '*') + " b > x;";
    std::string mixed = "a";
    for (int i = 0; i < 25000; ++i) {
        mixed += "+?*+";
    }
    mixed += " b > x;";
    std::string question = "c a" + std::string(100000, '?') + " > x;";
    std::string got_star, got_mixed, got_question;
    small_stack::on_stack([&] {
        got_star = rules(star.c_str(), "aaab ab b");
        got_mixed = rules(mixed.c_str(), "b aab");
        got_question = rules(question.c_str(), "caa cb");
    }, 128 * 1024);
    EXPECT_EQ(got_star, "x x x");      // a* b
    EXPECT_EQ(got_mixed, "x x");       // a* b too
    EXPECT_EQ(got_question, "xa xb");  // c a?: one a at most
    // the folds, each against its meaning (ICU 78 writes the same of each)
    EXPECT_EQ(rules("a*+ b > x;", "b ab"), "x x");
    EXPECT_EQ(rules("a?? > x;", "aa"), "xx");
    EXPECT_EQ(rules("a++ > x;", "aab"), "xb");
    EXPECT_EQ(rules("a+? b > x;", "b aab"), "x x");
}

// The rules a code point may begin are found by a binary search of sorted
// pairs (M3 of the review of 2026-10-18): they were a std::unordered_map
// keyed by the code points the rules name, which std::hash takes as they
// are, so code points the rules chose a multiple of its bucket count apart
// all shared one bucket and every code point of the text looked through
// them (790 of them: 27.6 times the instructions of as many plain ones on
// 20 000 code points; 1.01 now). The table's bucket count is libc++'s for
// that many keys, the map below grown alike.
TEST(TransliterateRules, CodePointsOfOneBucket) {
    constexpr size_t Keys = 790;
    std::unordered_map<char32_t, std::vector<uint32_t>> probe;
    for (size_t k = 0; k < Keys; ++k) {
        probe[char32_t(0x4E00 + k)].push_back(0);
    }
    const size_t buckets = probe.bucket_count();
    auto escaped = [](char32_t c) {
        char b[16];
        std::snprintf(b, sizeof b, "\\U%08X", unsigned(c));
        return std::string(b);
    };
    auto make = [&](bool crafted) {
        std::string r;
        for (size_t k = 1; k <= Keys; ++k) {
            const char32_t c = crafted ? char32_t(k * buckets) : char32_t(0x4E00 + k);
            if (c < 0xD800 || c > 0xDFFF) {   // a surrogate is no code point of text
                r += escaped(c) + " > y;";
            }
        }
        return txt::transliterator::from_rules(string(r)).value();
    };
    ASSERT_LE((Keys + 1) * buckets, size_t(0x10FFFF));
    auto text_of = [](char32_t c) {
        std::string s;
        char room[4];
        for (int i = 0; i < 20000; ++i) {
            s.append(room, utf8::encode(c, room));
        }
        return string(s);
    };
    auto crafted = make(true);
    auto plain = make(false);
    const string crafted_text = text_of(char32_t((Keys + 1) * buckets));   // in the crowded bucket, no key
    const string plain_text = text_of(char32_t(0x3042));
    EXPECT_EQ(crafted.transform(crafted_text), crafted_text);
    EXPECT_TIME_RATIO([&] { return plain.transform(plain_text); }, [&] { return crafted.transform(crafted_text); }, 3.0);
}

// The variables' names are the rules': their table hashes them with the
// process's key (KeyedHash), not std::hash, whose buckets a text of rules can
// fill (M3 of the review of 2026-10-18). Names std::hash puts in one bucket
// of a table of that many (libc++'s bucket count, the map below grown
// alike), against as many plain names of the same length: each definition
// and each use walked the whole bucket before (2 500 names: 3.62 times the
// instructions of the plain ones; 1.00 now).
TEST(TransliterateRules, VariableNamesOfOneBucket) {
    constexpr size_t Names = 2500;
    std::unordered_map<std::u32string, std::pair<size_t, size_t>> probe;
    for (size_t k = 0; k < Names; ++k) {
        const std::string digits = std::to_string(k);
        probe[U"p" + std::u32string(digits.begin(), digits.end())] = {0, 0};
    }
    const size_t buckets = probe.bucket_count();
    auto name_of = [](size_t k) {
        std::string n = "v";
        for (int d = 0; d < 6; ++d, k /= 26) {
            n.push_back(char('a' + k % 26));
        }
        return n;
    };
    std::vector<std::string> crafted, plain;
    for (size_t k = 0; crafted.size() < Names; ++k) {
        const std::string n = name_of(k);
        if (std::hash<std::u32string>{}(std::u32string(n.begin(), n.end())) % buckets == 0) {
            crafted.push_back(n);
        }
    }
    for (size_t k = 0; plain.size() < Names; ++k) {
        plain.push_back(name_of(k * 7919));
    }
    auto rules_of = [](const std::vector<std::string>& names) {
        std::string r;
        for (const auto& n : names) {
            r += "$" + n + " = a;";
        }
        for (const auto& n : names) {
            r += "$" + n + " > x;";
        }
        return string(r);
    };
    const string crafted_rules = rules_of(crafted);
    const string plain_rules = rules_of(plain);
    ASSERT_TRUE(txt::transliterator::from_rules(crafted_rules).has_value());
    EXPECT_TIME_RATIO([&] { return txt::transliterator::from_rules(plain_rules).has_value(); },
                      [&] { return txt::transliterator::from_rules(crafted_rules).has_value(); }, 2.0);
}

// A variable where text is written is read once, and each use writes its
// pieces (C2 of the review of 2026-10-18): each use copied the pieces of the
// variable, so a variable of two of the one before, 24 deep (422 bytes of
// rules), was 16 Mi code points written at one application on a text of one
// code point (3.6 s, 384 MB), past the call's bound of 16 times the text and
// 1 MiB, which was checked only between applications. Now one application
// that would pass what is left of the bound is not made: the rest of the pass
// stays as it is. The compile of 24 levels counts 1.77 times the
// instructions of 12 (4 078 times before).
TEST(TransliterateRules, OutputVariablesReadOnce) {
    auto doubling = [](int levels) {
        std::string r = "$v0 = x;";
        for (int k = 1; k <= levels; ++k) {
            r += "$v" + std::to_string(k) + " = $v" + std::to_string(k - 1) + " $v" + std::to_string(k - 1) + ";";
        }
        r += "a > $v" + std::to_string(levels) + ";";
        return string(r);
    };
    const string twelve = doubling(12), twenty_four = doubling(24);
    EXPECT_TIME_RATIO([&] { return txt::transliterator::from_rules(twelve).has_value(); },
                      [&] { return txt::transliterator::from_rules(twenty_four).has_value(); }, 4.0);
    // 2^20 x of one a: within 31 x 1 + 1 Mi; 2^21: past it, limit_exceeded
    EXPECT_EQ(txt::transliterator::from_rules(doubling(20)).value().transform(string("a"))->size(), size_t(1) << 20);
    EXPECT_TRUE(limited(txt::transliterator::from_rules(doubling(21)).value().transform(string("ab"))));
    EXPECT_TRUE(limited(txt::transliterator::from_rules(twenty_four).value().transform(string("a"))));
    // and not written up to the bound and dropped: measured first (the fuzzing's
    // memory mode found 28 levels on "a" holding 9.45 MB of a write given up;
    // 7 864 320 bytes here without the measure)
    auto twenty_eight = txt::transliterator::from_rules(doubling(28)).value();
    size_t peak = 0;
    {
        memory_meter meter;
        EXPECT_TRUE(limited(twenty_eight.transform(string("a"))));
        meter.stop();
        peak = meter.unmanaged().peak_bytes;
    }
    if (memory_meter::unmanaged_counted()) {
        EXPECT_LT(peak, size_t(64) << 10);
    }
    // what the variables write (ICU 78: the same)
    EXPECT_EQ(rules("$v0 = x; $v1 = $v0 $v0; $v2 = $v1 '-' $v1; a > $v2;", "ab"), "xx-xxb");
    // a $n in a variable: the rule where it is used has the segment, or is refused
    EXPECT_EQ(rules("$v = $1 '!'; (a) > $v;", "ab"), "a!b");
    EXPECT_EQ(refused("$v = $1 '!'; a > $v;"), "a $n of a segment the rule does not have");
    // a variable is defined once, before it is used (ICU 78 refuses both too)
    EXPECT_EQ(refused("$a = x; $a = y; a > $a;"), "a variable defined twice");
    EXPECT_EQ(refused("$b = $a; $a = x; $b > y;"), "a variable used before it is defined");
}

// A rule's calls stay within the output bound (R1 of the re-review of
// 2026-10-18): write()'s parameter, the output left, hid the Runner's work
// left, and a call set it to the work left (1 024 a code point), so the calls
// after the first and every piece after one were checked against the work:
// 40 calls of 1.5 Mi code points on a + 65 536 b's wrote 62 980 097 code points
// (30 x the bound, 1.29 GB peak RSS). The bound: 32 x the text + 1 Mi code points;
// past it the rule is not applied and the text is left as it is.
TEST(TransliterateRules, CallsStayWithinTheOutputBound) {
    // $v20: 2^20 x; $w: 1.5 Mi x
    std::string vars = "$v0 = x;";
    for (int k = 1; k <= 20; ++k) {
        vars += "$v" + std::to_string(k) + " = $v" + std::to_string(k - 1) + " $v" + std::to_string(k - 1) + ";";
    }
    vars += "$w = $v20 $v19;";
    const std::string text = "a" + std::string(65536, 'b');
    const size_t bound = 32 * text.size() + (size_t(1) << 20);   // 3 145 760
    auto run = [&](const std::string& rule) {
        return txt::transliterator::from_rules(string(vars + rule)).value().transform(string(text));
    };
    std::string many = "a > ";
    for (int k = 0; k < 40; ++k) {
        many += "&Null($w) ";
    }
    many += "x;";
    (void)bound;
    EXPECT_TRUE(limited(run(many)));   // 62 980 097 code points before
    // one call and the variable after it: 3 Mi and the 65 536 b, 3 211 264,
    // past the bound
    EXPECT_TRUE(limited(run("a > &Null($w) $w;")));
    // calls whose output fits are made: two of 512 Ki
    const auto two = run("a > &Null($v19) &Null($v19);");
    ASSERT_TRUE(two.has_value());
    EXPECT_EQ(two->size(), (size_t(1) << 20) + 65536);
    // a call within a call, its growth out of the same bound (3 211 264 before)
    EXPECT_TRUE(limited(run("a > &Null(&Null($w) &Null($w));")));
}

// A variable used in a set is read once (C3 of the review of 2026-10-18):
// it was read again at each use, so a set of two of the one before was read
// 2^k times (24 levels 7.4 s, 31 levels of 612 bytes past 30 s). The
// compile of 16 levels against 8: 1.77 times the instructions (245 times
// on the old code).
TEST(TransliterateRules, SetVariablesReadOnce) {
    auto doubling = [](int levels) {
        std::string r = "$s0 = [a];";
        for (int k = 1; k <= levels; ++k) {
            r += "$s" + std::to_string(k) + " = [$s" + std::to_string(k - 1) + " $s" + std::to_string(k - 1) + "];";
        }
        r += "$s" + std::to_string(levels) + " > x;";
        return string(r);
    };
    const string eight = doubling(8), sixteen = doubling(16);
    EXPECT_TIME_RATIO([&] { return txt::transliterator::from_rules(eight).has_value(); },
                      [&] { return txt::transliterator::from_rules(sixteen).has_value(); }, 4.0);
    EXPECT_EQ(txt::transliterator::from_rules(doubling(31)).value().transform(string("ab")).value(), "xb");
    // what the sets hold: a set, a text of one code point, a text of more (a string)
    EXPECT_EQ(rules("$v = [a-c]; $t = d; $u = ef; [$v $t $u] > X;", "abdefg"), "XXXXg");
    EXPECT_EQ(rules("$v = [a-z]; $w = [$v - [aeiou]]; [$w] > C;", "hello"), "CeCCo");
}

// The work of the sets of a text of rules (DESIGN 1310), counted by the
// library (rules_set_work_spent: the ranges and strings the sets' operations
// pass, both ways of from_rules together). The shapes that were quadratic
// (tests/txt/transliterate_sets.cpp times them, on the old code too): 4
// times the members, about 4 times the work (n log n: 4.5 at most; the
// strings' names grow longer, 4.51)
namespace {
    uint64_t set_work_of(const std::string& r) {
        EXPECT_TRUE(txt::transliterator::from_rules(string(r)).has_value()) << r.substr(0, 80);
        return txt::detail::rules_set_work_spent.load();
    }

    std::string hex_of(size_t c) {
        char b[24];
        std::snprintf(b, sizeof b, "\\x{%zx}", c);
        return b;
    }

    // a variable of n code points apart, from U+0100 on
    std::string points_set(const char* name, size_t n) {
        std::string r = std::string("$") + name + " = [";
        for (size_t i = 0; i < n; ++i) {
            r += hex_of(0x100 + 2 * i);
        }
        return r + "];";
    }
}

TEST(TransliterateRules, SetWorkGrowsWithTheRules) {
    using Gen = std::string (*)(size_t);
    const Gen shapes[] = {
        // one set of n strings, of n nested sets
        [](size_t n) {
            std::string r = "$v = [";
            for (size_t i = 0; i < n; ++i) {
                r += "{q" + std::to_string(i) + "}";
            }
            return r + "]; $v > x;";
        },
        [](size_t n) {
            std::string r = "$v = [";
            for (size_t i = 0; i < n; ++i) {
                r += "[" + hex_of(0x100 + 2 * i) + "]";
            }
            return r + "]; $v > x;";
        },
        // a left side of 4n code points, n operands of -, of &, of both
        [](size_t n) {
            std::string r = points_set("big", 4 * n) + "$v = [$big";
            for (size_t i = 0; i < n; ++i) {
                r += "-[" + hex_of(0x100 + 8 * i) + "]";
            }
            return r + "]; $v > x;";
        },
        [](size_t n) {
            std::string r = points_set("big", 4 * n) + "$v = [$big";
            for (size_t i = 0; i < n; ++i) {
                r += "&[\\x{0}-\\x{10FFFF}]-[" + hex_of(0x100 + 8 * i) + "]";
            }
            return r + "]; $v > x;";
        },
        // properties and complements combined
        [](size_t n) {
            std::string r = "$v = [";
            for (size_t i = 0; i < n; ++i) {
                r += i % 2 ? "[:L:]" : "\\P{N}";
            }
            return r + "]; $v > x;";
        },
    };
    for (Gen g : shapes) {
        const uint64_t w1 = set_work_of(g(1000)), w4 = set_work_of(g(4000));
        EXPECT_GT(w1, 1000u) << g(4);
        EXPECT_LE(double(w4) / double(w1), 5.0) << g(4) << ": " << w1 << " " << w4;
    }
    // a set referred to is not walked where a use does not change it: a
    // variable's set of 4 096 code points in 1 000 and in 4 000 rules, as
    // their set, nested, and as the filter of a step; a property's
    for (const char* use : {"[$big] > x;", "[[[$big]]] > x;", ":: [$big] Null;", "[:L:] > x;", "\\P{L} > x;"}) {
        auto rules_of = [&](size_t n) {
            std::string r = points_set("big", 4096);
            for (size_t i = 0; i < n; ++i) {
                r += use;
            }
            return r;
        };
        EXPECT_EQ(set_work_of(rules_of(1000)), set_work_of(rules_of(4000))) << use;
    }
}

// What the work does not bound by its own shape stops at the bound, 64 steps
// a code point of the rules and 16 Mi, refused with its reason at the set
// that passed it: a set of many members combined anew at each use (a
// variable's 4 096 code points and one more, in each of k rules), and a
// member of the union between runs of & and - over a large set (each run is
// applied to all before it). Below it the rules are read; the built-in rules
// spend 22.8 steps a code point at most (Latin-Thai) and 105 538 in all
// (Hiragana-Katakana's 7 691 is 6.6 a code point)
TEST(TransliterateRules, SetWorkAtItsBound) {
    const std::string bound = "rules whose sets take more than 64 steps a code point of them and 16 Mi "
                              "(sets of variables and properties combined)";
    auto rules_of = [](size_t k) {
        std::string r = points_set("big", 4096);
        for (size_t i = 0; i < k; ++i) {
            r += "[$big a] > x;";
        }
        return r;
    };
    // the most rules read: found by halving, then checked on both sides of it
    size_t lo = 1, hi = 8192;
    while (lo + 1 < hi) {
        const size_t mid = (lo + hi) / 2;
        (txt::transliterator::from_rules(string(rules_of(mid))).has_value() ? lo : hi) = mid;
    }
    auto code_points = [](const std::string& r) { return r.size(); };   // ASCII
    const std::string last = rules_of(lo), over = rules_of(lo + 1);
    const uint64_t spent = set_work_of(last);
    EXPECT_LE(spent, 64 * code_points(last) + (uint64_t(1) << 24));
    auto t = txt::transliterator::from_rules(string(over));
    ASSERT_FALSE(t.has_value());
    EXPECT_EQ(std::string(t.error().message().as_string_view()), bound);
    EXPECT_EQ(t.error().why(), txt::transform_error::reason::rules);   // as the other bounds of a compile
    EXPECT_EQ(t.error().offset(), over.size() - std::string("[$big a] > x;").size());   // the set that passed it
    EXPECT_GT(txt::detail::rules_set_work_spent.load(), 64 * code_points(over) + (uint64_t(1) << 24));
    const uint64_t one = set_work_of(rules_of(2)) - set_work_of(rules_of(1));
    std::printf("[ SetWorkAtItsBound ] %zu rules read, %llu steps (%llu a rule)\n", lo, (unsigned long long)spent,
                (unsigned long long)one);
    EXPECT_GT(lo, 1000u);   // measured: 2 545 rules read, 8 194 steps a rule of 13 bytes, 20 866 074 in all
    // runs of & and - between members of the union, over 65 536 code points
    auto turns = [](size_t k) {
        std::string r = points_set("big", 65536) + "$v = [$big";
        for (size_t i = 0; i < k; ++i) {
            r += "-[" + hex_of(0x100 + 4 * i) + "] [" + hex_of(0x100 + 4 * i) + "]";
        }
        return r + "]; $v > x;";
    };
    EXPECT_TRUE(txt::transliterator::from_rules(string(turns(64))).has_value());
    EXPECT_EQ(refused(turns(4096).c_str()), bound);
}

// What a compile keeps of the sets of its variables and filters counts in
// what it makes (48 bytes a byte of rules and 1 MiB, DESIGN 1310): each
// variable's set of 4 096 code points and one more, used by a rule, is a
// set of its own (32 KiB from 30 bytes of rules), and so is each filter that
// differs; a variable that is another's set, unchanged, and a filter used
// again keep nothing more
TEST(TransliterateRules, VariablesAndFiltersCountInWhatACompileMakes) {
    auto chain = [](size_t k) {
        std::string r = points_set("v0", 4096);
        for (size_t i = 1; i <= k; ++i) {
            r += "$v" + std::to_string(i) + " = [$v" + std::to_string(i - 1) + " " + hex_of(0x20000 + 2 * i) + "]; [$v"
               + std::to_string(i) + "] > x;";
        }
        return r;
    };
    EXPECT_TRUE(txt::transliterator::from_rules(string(chain(8))).has_value());
    EXPECT_EQ(refused(chain(200).c_str()).find("rules that compile to more than 48 bytes a byte of them"), 0u);
    auto filters = [](size_t k, bool differ) {
        std::string r = points_set("big", 4096);
        for (size_t i = 0; i < k; ++i) {
            r += ":: [$big " + (differ ? hex_of(0x20000 + 2 * i) : std::string("a")) + "] Null;";
        }
        return r;
    };
    EXPECT_TRUE(txt::transliterator::from_rules(string(filters(8, true))).has_value());
    EXPECT_EQ(refused(filters(200, true).c_str()).find("rules that compile to more than 48 bytes a byte of them"), 0u);
    EXPECT_TRUE(txt::transliterator::from_rules(string(filters(200, false))).has_value());
    // a variable that is another's set: no set of its own
    std::string same = points_set("v0", 4096);
    for (int i = 1; i <= 2000; ++i) {
        same += "$v" + std::to_string(i) + " = [$v" + std::to_string(i - 1) + "]; [$v" + std::to_string(i) + "] > x;";
    }
    EXPECT_TRUE(txt::transliterator::from_rules(string(same)).has_value());
}

// The index of rules by the first code point of their keys (M2 of the review
// of 2026-10-18): a rule whose key may begin with any low byte (".", a set
// of the whole of a script) is in the list tried everywhere, one entry, not
// 256; the entries a rule set's index holds come out of 8 bytes a code point
// of its rules and 64 KiB, so a variable's set used by many short rules, or
// sets of 64 code points each, cannot make it heavier; one copy of each
// distinct set (the . of every rule). The bound: txt/transform_rules's row
// of the fuzzing, 64 bytes a byte of rules. Measured: .>x; 206.4 bytes a rule
// of 4 (1 399.5 before), [\U…-\U…]>x; 690.4 a rule of 25 (5 714.3 before).
// Unmanaged (the compile is plain memory), so measured in Release too.
TEST(TransliterateRules, IndexBytesARule) {
    auto measure = [](std::string (*rule)(size_t), double per_rule) {
        auto gen = [rule](size_t n) {
            std::string r;
            for (size_t k = 0; k < n; ++k) {
                r += rule(k);
            }
            return string(r);
        };
        auto f = [](const string& r) { return txt::transliterator::from_rules(r).has_value(); };
        EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 2000, .peak_per_unit = per_rule,
                                                               .allocated_per_unit = 4 * per_rule,
                                                               .which = memory_linearity::memory::unmanaged});
    };
    measure([](size_t) { return std::string(".>x;"); }, 4 * 64);
    measure([](size_t k) {
        char b[64];
        const unsigned lo = 0x20000 + unsigned(k % 16000) * 64;
        std::snprintf(b, sizeof b, "[\\U%08X-\\U%08X]>x;", lo, lo + 63);
        return std::string(b);
    }, 25 * 64);
}

// fix-txt-fuzz-bounds (DESIGN 946): the steps of a compiled transform, and
// the filter rare on each. A compile read 64 000 bytes of "::Lower;" (8 000
// nested-transform steps) into 6.77 MB of managed memory, 846 bytes a step:
// each Step held its filter inline (an optional<USet>, two vectors, usually
// empty), and the compile built its steps in a vector of Items first, moved
// into the transform's steps afterwards — the step twice, and from_rules reads
// the transform forward AND backward. Now a step's filter is a managed record
// of its own (one word, null for the usual none) and the steps are built in
// place, so a step is 32 bytes and lives once a way: about a fifth of the
// managed memory. Managed is counted in Debug only (skipped in Release); the
// unit is the source byte (8 a step), n against 4n.
TEST(TransliterateRules, IdStepsHoldTheirFilterApart) {
    auto gen = [](size_t n) {
        std::string r;
        r.reserve(8 * n);
        for (size_t k = 0; k < n; ++k) {
            r += "::Lower;";
        }
        return string(r);
    };
    auto f = [](const string& r) { return txt::transliterator::from_rules(r).has_value(); };
    // the unit is one "::Lower;" step (8 source bytes). New: ~140 managed a
    // step (17.5 a source byte); old: ~1057 a step (132 a byte), its filter
    // inline and its steps built twice. A bound of 384 a step fails on the old
    // code and passes the new (the figures printed by the final run)
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 2000, .peak_per_unit = 384,
                                                           .allocated_per_unit = 768,
                                                           .which = memory_linearity::memory::managed});
}

// A variable where text is matched is made once (for each number of segments
// before it, where it has segments of its own) and each use is a group of
// those elements (M1 of the review of 2026-10-18): each use made its elements
// again, so a variable of two of the one before was 2^k elements, refused
// past 4 Mi of them (a fixed bound) after 363 MB for 368 bytes of rules. The
// index's walk of what a key may begin with keeps what each group may begin
// with: a variable that may match nothing (a*), doubled, was 2^k walks.
TEST(TransliterateRules, PatternVariablesMadeOnce) {
    auto doubling = [](int levels, const char* base) {
        std::string v = std::string("$v0 = ") + base + ";";
        for (int i = 1; i <= levels; ++i) {
            v += "$v" + std::to_string(i) + " = $v" + std::to_string(i - 1) + " $v" + std::to_string(i - 1) + ";";
        }
        v += "$v" + std::to_string(levels) + " > x;";
        return string(v);
    };
    // bytes a level of 16 to 20 bytes of rules ("$v100 = $v99 $v99;"): the row of
    // the fuzzing's 64 a byte, 1 024; measured 542.0 (a variable, its group, its
    // elements, what the index's walk keeps); unmanaged: the compile is plain memory
    EXPECT_MEMORY_LINEAR([&](size_t n) { return doubling(int(n), "a"); },
                         [](const string& r) { return txt::transliterator::from_rules(r).has_value(); },
                         memory_linearity::Options{.n = 64, .peak_per_unit = 1024, .allocated_per_unit = 2048,
                                                   .which = memory_linearity::memory::unmanaged});
    // 30 levels (472 bytes, both ways compiled): 144 944 bytes at most held,
    // most of it what any compile holds (381.7 MB before, then refused)
    const string thirty_rules = doubling(30, "a");
    size_t peak = 0;
    {
        memory_meter meter;
        EXPECT_TRUE(txt::transliterator::from_rules(thirty_rules).has_value());
        meter.stop();
        peak = meter.unmanaged().peak_bytes;
    }
    if (memory_meter::unmanaged_counted()) {
        EXPECT_LT(peak, size_t(1) << 20);
    }
    auto thirty = txt::transliterator::from_rules(thirty_rules);
    ASSERT_TRUE(thirty.has_value());
    EXPECT_EQ(thirty->transform(string("aab")), "aab");   // 2^30 a: none here
    const string fifteen_empty = doubling(15, "a*"), thirty_empty = doubling(30, "a*");
    EXPECT_TIME_RATIO([&] { return txt::transliterator::from_rules(fifteen_empty).has_value(); },
                      [&] { return txt::transliterator::from_rules(thirty_empty).has_value(); }, 4.0);
    // what a compile makes is bounded by the rules' length: sets of a script
    // combined, each distinct (some 650 ranges of [:L:] from 16 bytes)
    std::string heavy;
    for (int k = 1; k < 3000; ++k) {
        char b[48];
        std::snprintf(b, sizeof b, "[[:L:]\\u%04X] > x;", unsigned(0x2000 + k));
        heavy += b;
    }
    EXPECT_EQ(refused(heavy.c_str()).find("rules that compile to more than"), 0u);
    // segments in a variable: numbered after those before each use
    EXPECT_EQ(rules("$v = ([a-c]); $v $v > $2 $1;", "abc"), "bac");
    EXPECT_EQ(rules("$v = ([a-c]); $w = $v x; $w $v $w > $3 $2 $1;", "axbcx"), "cba");
    EXPECT_EQ(refused("$v = (a)(b)(c)(d)(e); $v $v > x;"), "more than nine segments");
}

// The sets of properties are cached for the process by the property, not by
// its spelling (C4 of the review of 2026-10-18): case, spaces, - and _ make
// endless spellings of one property, each a set of its own kept for the life
// of the process (4 000 spellings of unassigned, 106 KB of rules: 7.7 s and
// 138 MB never freed). What a compile of 2 000 new spellings leaves held
// after its handle is gone: the compiled rules until the collector frees the
// handle (315 760 bytes, 158 a rule), nothing of the spellings (31 463 744
// bytes on the old code, 15.7 KB a spelling): at most 512 a rule.
TEST(TransliterateRules, PropertySpellingsShareOneSet) {
    auto spell = [](long k) {
        static const char seps[4] = {'\0', '_', '-', ' '};
        const std::string base = "unassigned";
        std::string out;
        for (size_t i = 0; i < base.size(); ++i) {
            out += base[i];
            if (i + 1 < base.size() && seps[k % 4]) {
                out += seps[k % 4];
            }
            k /= 4;
        }
        return out;
    };
    auto rules_of = [&](long from, long n) {
        std::string r;
        for (long k = from; k < from + n; ++k) {
            r += "[:" + spell(k) + ":] > x;\n";
        }
        return string(r);
    };
    ASSERT_TRUE(txt::transliterator::from_rules(rules_of(0, 1)).has_value());   // the property's set made
    const string fresh = rules_of(1, 2000);
    int64_t held = 0;
    {
        memory_meter meter;
        {
            auto t = txt::transliterator::from_rules(fresh);
            ASSERT_TRUE(t.has_value());
            EXPECT_EQ(t->transform(string("\xF0\x9F\x98\x80" "a")), "\xF0\x9F\x98\x80" "a");   // U+1F600 and a: assigned
        }
        held = meter.live_bytes();
    }
    if (memory_meter::unmanaged_counted()) {
        EXPECT_LT(held, int64_t(2000) * 512);
    }
    // the spellings read alike; other names of a property are the same set too
    EXPECT_EQ(rules("[:Un_Assigned:] > x; [:CN:] > y;", "\xEF\xBF\xBE" "a"), "xa");   // U+FFFE: unassigned
    EXPECT_EQ(rules("[:General Category = Lu:] > U; \\p{gc=upper-case letter} > V;", "aBc"), "aUc");
    EXPECT_EQ(rules("[:sc=Grek:] > G; [:Script Extensions=greek:] > H;", "\xCE\xB1"), "G");
}

// The work of a transform call is bounded: 1 024 units a code point of its
// text and 1 Mi (the built-in transforms do 260 at most), past which the call
// answers limit_exceeded (DESIGN 1013). C5 of the review of 2026-10-18: an
// element tried counts one (a quantifier's or a context's scan matched afresh
// at each place: a* b on 20/40/80 KB of a took 1.1/4.5/17.2 s, about 48
// minutes on 1 MiB). Module review txt, finding 2 (DESIGN 1013): that bound
// then left the rest of the text untransformed, so a quantifier of one code
// point or one set is read once over its run, however many places it is
// tried at, and ordinary rules never reach the bound.
TEST(TransliterateRules, WorkOfMatching) {
    auto quant = txt::transliterator::from_rules(string("a* b > x;")).value();
    auto post = txt::transliterator::from_rules(string("a } [a]* b > x;")).value();
    auto ante = txt::transliterator::from_rules(string("b [a]* { a > x;")).value();
    auto as = [](size_t n) { return string(std::string(n, 'a')); };
    // linear, and within the work: the text as it was (no b)
    EXPECT_LINEAR(as, [&](const string& t) { return quant.transform(t).value(); }, linearity::Options{.n = 4096, .repeats = 1});
    EXPECT_LINEAR(as, [&](const string& t) { return post.transform(t).value(); }, linearity::Options{.n = 4096, .repeats = 1});
    EXPECT_LINEAR(as, [&](const string& t) { return ante.transform(t).value(); }, linearity::Options{.n = 4096, .repeats = 1});
    // the review's case, by hand from the rule (ICU's answer as the review
    // reports it): at every a the run of a stops at the c, no b follows; at
    // the last a "ab" is the key: 5 000 a, c, x. It was the text as given
    EXPECT_EQ(rules("a* b > x;", (std::string(5000, 'a') + "cab").c_str()), std::string(5000, 'a') + "cx");
    // a run reaches past a place where an earlier rule applied: the a's
    // after it are read anew (a > y moves the cursor on, b > z rewrites)
    EXPECT_EQ(rules("a* b > x; a > y;", (std::string(8192, 'a')).c_str()), std::string(8192, 'y'));
    EXPECT_EQ(rules("a* b > x; a > y;", "aab aa"), "x yy");
    EXPECT_EQ(rules("a+ c > x; b > a;", "abac"), "aax");   // the b written as a joins the run read before it
    EXPECT_EQ(rules("[ab]+ c > x; b > a;", "abbbc"), "x");
    // the context's run, forward and backward, read once and still right
    EXPECT_EQ(rules("a } [a]* b > x;", "aaab"), "xxxb");
    EXPECT_EQ(rules("b [a]* { a > x;", "baaa"), "bxaa");      // the x written stands before the next a
    EXPECT_EQ(rules("b [ax]* { a > x;", "baaa"), "bxxx");     // the run over what was written, read on from it
    EXPECT_EQ(rules("b [ax]* { a > x;", "aaa"), "aaa");
    // a run the cursor backs up over is read again
    EXPECT_EQ(rules("x > | y; y a* > z;", "xaa"), "z");
    EXPECT_EQ(rules("b > @ | c; a+ c > d;", "aab"), "ad");
}

// C6 of the review of 2026-10-18: the code points the cursor goes back over
// count (they are read again): a rule that moved it back n places at each b
// of a^n b^n took 2.8 s at n = 20 000 and 11.1 s at 40 000.
TEST(TransliterateRules, WorkOfGoingBack) {
    auto gen = [](size_t n) {
        return std::pair<string, string>(string("b > c " + std::string(n, '@') + "|;"),
                                         string(std::string(n, 'a') + std::string(n, 'b')));
    };
    EXPECT_LINEAR(gen, [](const std::pair<string, string>& p) {
        return txt::transliterator::from_rules(p.first).value().transform(p.second).has_value();
    }, linearity::Options{.n = 4096, .repeats = 1});
    // past the work (n^2 code points gone back over against 2 048 n + 1 Mi):
    // limit_exceeded, at n = 4 096 (16.8 M against 9.4 M); within it at 512
    EXPECT_TRUE(limited(txt::transliterator::from_rules(gen(4096).first).value().transform(gen(4096).second)));
    EXPECT_TRUE(txt::transliterator::from_rules(gen(512).first).value().transform(gen(512).second).has_value());
}

// C7 of the review of 2026-10-18: each rule tried counts, and each step's
// text: 65 536 rules beginning with a, none matching, on 16 000 a took 13 s;
// ::Lower; 8 000 times on 64 KB 3.9 s. A step is a rule of the bound of
// 65 536 too.
TEST(TransliterateRules, WorkOfRulesAndSteps) {
    std::string many;
    for (int k = 0; k < 16384; ++k) {
        char b[32];
        std::snprintf(b, sizeof b, "a\\u%04X > y;", unsigned(0x4E00 + k));
        many += b;
    }
    many += "a > z;";
    // 16 385 rules tried at each a: past 1 024 a code point
    EXPECT_TRUE(limited(txt::transliterator::from_rules(string(many)).value().transform(string(std::string(4096, 'a')))));
    std::string steps = "::Upper;";
    for (int k = 0; k < 7998; ++k) {
        steps += "::Null;";
    }
    steps += "::Lower;";
    // 8 000 steps of 65 536 code points: past the work
    EXPECT_TRUE(limited(txt::transliterator::from_rules(string(steps)).value().transform(string(std::string(65536, 'a')))));
    EXPECT_EQ(rules("::Upper; ::Null; ::Lower;", "aB"), "ab");
    // a step through the string API (a case mapping, a normalization) weighs 8 a
    // code point: it makes two managed copies of its text, which the collector
    // frees later, so 8 000 ::Lower; on a short text are not 8 000 pairs of
    // copies (5.7 MB under the fuzzing's harness) but as many as the work
    // holds: 4 000 and 8 000 of them on 45 code points cost alike (twice before)
    std::string four, eight;
    for (int k = 0; k < 8000; ++k) {
        (k < 4000 ? four : eight) += "::Lower;";
    }
    eight = four + eight;
    auto four_steps = txt::transliterator::from_rules(string(four)).value();
    auto eight_steps = txt::transliterator::from_rules(string(eight)).value();
    const string sample("Hello, \xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82, abc 123 aaa, 0123456789.");
    EXPECT_TIME_RATIO([&] { return four_steps.transform(sample); }, [&] { return eight_steps.transform(sample); }, 1.3);
    std::string r;
    for (int i = 0; i < 65535; ++i) {
        r += "x > y;";
    }
    r += "::Null;";
    EXPECT_TRUE(txt::transliterator::from_rules(string(r)).has_value());
    r += "x > y;";
    EXPECT_EQ(refused(r.c_str()), "more than 65 536 rules");
}

// What nests in rules nests 64 deep at most, and each level's frame is
// small: sets in sets, variables in variables (where text is matched, where it
// is written, in sets), calls in calls (&Id( … ) inside another's text). The
// deepest of each on a thread of 128 KB (M5 of the review of 2026-10-18).
TEST(TransliterateRules, DeepestNestingOnASmallStack) {
    std::string sets = std::string(64, '[') + "a" + std::string(64, ']') + " > b;";
    std::string patterns = "$v0 = a;";
    std::string outputs = "$w0 = x;";
    std::string in_sets = "$s0 = [a];";
    for (int k = 1; k < 64; ++k) {
        const std::string n = std::to_string(k), p = std::to_string(k - 1);
        patterns += "$v" + n + " = $v" + p + "?;";
        outputs += "$w" + n + " = $w" + p + ";";
    }
    for (int k = 1; k < 32; ++k) {   // a variable in a set and its set: two levels each
        in_sets += "$s" + std::to_string(k) + " = [$s" + std::to_string(k - 1) + "];";
    }
    patterns += "$v63 b > X;";
    outputs += "a > $w63;";
    in_sets += "$s31 > Y;";
    std::string calls = "a > ";
    for (int k = 0; k < 63; ++k) {
        calls += "&Any-Upper(";
    }
    calls += "x" + std::string(63, ')') + ";";
    std::string got_sets, got_patterns, got_outputs, got_in_sets, got_calls;
    small_stack::on_stack([&] {
        got_sets = rules(sets.c_str(), "ab");
        got_patterns = rules(patterns.c_str(), "ab b");
        got_outputs = rules(outputs.c_str(), "ab");
        got_in_sets = rules(in_sets.c_str(), "ab");
        got_calls = rules(calls.c_str(), "ab");
    }, 128 * 1024);
    EXPECT_EQ(got_sets, "bb");
    EXPECT_EQ(got_patterns, "X X");
    EXPECT_EQ(got_outputs, "xb");
    EXPECT_EQ(got_in_sets, "Yb");
    EXPECT_EQ(got_calls, "Xb");
    // one level more of each: refused
    EXPECT_EQ(refused((std::string(65, '[') + "a" + std::string(65, ']') + " > b;").c_str()), "sets nested more than 64 deep");
    std::string deeper_calls = "a > ";
    for (int k = 0; k < 65; ++k) {
        deeper_calls += "&Any-Upper(";
    }
    deeper_calls += "x" + std::string(65, ')') + ";";
    EXPECT_EQ(refused(deeper_calls.c_str()), "functions nested more than 64 deep");
}

// A variable read once is used where a later one is read: a chain of
// definitions each used by a rule in its order was read one level a variable,
// and the reading's depth never saw the chain, which the matcher (Runner::node
// and seq) and the writer (Runner::write, length_of) then walked as deep as
// it was long (the rows of rules_lint G2, package 1212): 5 000 variables of
// rules from outside ended a thread of 128 KB in the match (SIGSEGV). The
// levels a variable nests are counted from the variables made before it, so
// "64 deep" holds of such a chain too: 64 levels where text is matched and
// where it is written, the deepest of each on a thread of 128 KB, the 65th
// refused, and the chain of 5 000 refused before anything is matched
namespace {
    // $v0 = a; $vk = $v(k-1) a; each made by a rule of its own that never
    // matches (its context after the key, q, is not in the text), then the
    // last one's rule: n + 1 a's are y
    std::string pattern_chain(int n) {
        std::string r = "$v0 = a; $v0 } q > x;";
        for (int k = 1; k < n; ++k) {
            const std::string at = std::to_string(k), before = std::to_string(k - 1);
            r += "$v" + at + " = $v" + before + " a; $v" + at + " } q > x;";
        }
        return r + "$v" + std::to_string(n - 1) + " > y;";
    }

    // $w0 = x; $wk = $w(k-1) x; each read by a rule of its own that never
    // matches (z), then a > the last: n x's
    std::string output_chain(int n) {
        std::string r = "$w0 = x; z > $w0;";
        for (int k = 1; k < n; ++k) {
            const std::string at = std::to_string(k), before = std::to_string(k - 1);
            r += "$w" + at + " = $w" + before + " x; z > $w" + at + ";";
        }
        return r + "a > $w" + std::to_string(n - 1) + ";";
    }
}

TEST(TransliterateRules, VariablesChainedInTheirOrderNest64Deep) {
    const std::string patterns = pattern_chain(64), outputs = output_chain(64);
    const std::string long_patterns = pattern_chain(5000), long_outputs = output_chain(5000);
    std::string got_patterns, got_short, got_outputs, refused_patterns, refused_outputs;
    small_stack::on_stack([&] {
        got_patterns = rules(patterns.c_str(), std::string(64, 'a').c_str());
        got_short = rules(patterns.c_str(), std::string(63, 'a').c_str());
        got_outputs = rules(outputs.c_str(), "ab");
        refused_patterns = refused(long_patterns.c_str());
        refused_outputs = refused(long_outputs.c_str());
    }, 128 * 1024);
    EXPECT_EQ(got_patterns, "y");
    EXPECT_EQ(got_short, std::string(63, 'a'));   // one a short of the key: nothing matches
    EXPECT_EQ(got_outputs, std::string(64, 'x') + "b");
    EXPECT_EQ(refused_patterns, "variables nested more than 64 deep");
    EXPECT_EQ(refused_outputs, "variables nested more than 64 deep");
    // one level more: refused where it is used
    EXPECT_EQ(refused(pattern_chain(65).c_str()), "variables nested more than 64 deep");
    EXPECT_EQ(refused(output_chain(65).c_str()), "variables nested more than 64 deep");
    // a variable of a chain inside a call: its levels counted under the call's
    std::string in_call = output_chain(63);
    in_call.resize(in_call.size() - std::string("a > $w62;").size());
    EXPECT_EQ(rules((in_call + "a > &Any-Upper($w62);").c_str(), "ab"), std::string(63, 'X') + "b");
    EXPECT_EQ(refused((in_call + "a > &Any-Upper(&Any-Upper($w62));").c_str()), "variables nested more than 64 deep");
}

// The memory of a compile grows with its rules no faster than the fuzzing's
// row allows, 64 bytes a byte of rules (M5 of the review of 2026-10-18): a
// unit of a variable of a set, a rule with contexts, a segment, a quantifier,
// a property, a cursor, a call, and a backward rule, about 110 bytes, each
// with code points of its own (both ways compiled, as from_rules does).
// The property's set referred to at each use and kept once (copied at each
// use before DESIGN 1310). The plain part (the patterns, the sets, the
// indexes, the code points) measured here, in Release too: 1 107.3 bytes
// held and 3 091.7 allocated a unit of 114 bytes (9.7 held a byte; 1 932.0
// and 10 985.3 with the property's set copied, 2 561.4 and 12 411.7 when the
// whole compile was plain memory, before DESIGN 666); the whole, the managed pieces with it
// (the transforms, the passes, the rules' and the variables' lists), in
// the test below: 4 594.1 and 6 578.4 a unit (40 held a byte; with the
// property's set copied at each use, before DESIGN 1310, the same held and
// about twice allocated, measured on one tree), the growth's garbage held
// till a cycle
namespace {
    std::string compile_unit(size_t k) {
        char b[256];
        const unsigned c = 0x4E00 + unsigned(k % 20000);
        std::snprintf(b, sizeof b,
                      "$c%zu = [bcdfg\\u%04X];\n"
                      "$c%zu { a (b+) } [:Lu:] > $1 \\u%04X;\n"
                      "\\u%04X [^aeiou] > &Any-Upper(q) | y;\n"
                      "x\\u%04X < z;\n",
                      k, c, k, c, c, c);
        return std::string(b);
    }

    string compile_units(size_t n) {
        std::string r;
        for (size_t k = 0; k < n; ++k) {
            r += compile_unit(k);
        }
        return string(r);
    }
}

TEST(TransliterateRules, CompileBytesARuleByte) {
    const double bytes = double(compile_unit(10000).size());
    auto f = [](const string& r) { return txt::transliterator::from_rules(r).has_value(); };
    const auto r = memory_linearity::measure(compile_units, f, memory_linearity::Options{.n = 1000, .peak_per_unit = 64 * bytes,
                                                                                         .allocated_per_unit = 4 * 64 * bytes,
                                                                                         .which = memory_linearity::memory::unmanaged});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("translit compile, plain: unit=%.0f peak_per_unit=%.1f allocated_per_unit=%.1f\n", bytes, r.peak_per_unit, r.allocated_per_unit);
    EXPECT_TRUE(r.ok) << r.describe();
}

// The same compile, plain and managed memory together (DESIGN 666: the
// transforms, the passes and the lists of the rules and the variables are
// managed objects), held to the same row of the fuzzing, 64 bytes a byte
// of rules held and four times that allocated. Managed memory: counted in
// Debug
TEST(TransliterateRules, CompileBytesARuleByteInAll) {
    const double bytes = double(compile_unit(10000).size());
    auto f = [](const string& r) { return txt::transliterator::from_rules(r).has_value(); };
    const auto r = memory_linearity::measure(compile_units, f, memory_linearity::Options{.n = 1000, .peak_per_unit = 64 * bytes,
                                                                                         .allocated_per_unit = 4 * 64 * bytes,
                                                                                         .which = memory_linearity::memory::total});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("translit compile, plain and managed: unit=%.0f peak_per_unit=%.1f allocated_per_unit=%.1f\n", bytes, r.peak_per_unit, r.allocated_per_unit);
    EXPECT_TRUE(r.ok) << r.describe();
}

// What a compile makes and a transform nobody holds any more is collected:
// the managed pieces (detail::translit's Transform, RuleSet, Patterns,
// OutList: DESIGN 666) of transforms from rules with variables, a call and
// steps, and of IDs that name built-ins, made and dropped, leave no object
// of those types behind after a full cycle but what the process's table of
// built-ins keeps (counted after a first round, which compiles them; the
// types by their mangled names, which hold "8translit"). The
// texts are those of OutputVariablesReadOnce and TransformsAndFilters (ICU
// 78 writes the same)
TEST(TransliterateRules, ATransformNobodyHoldsIsCollected) {
    auto round = [] {
        for (int i = 0; i < 50; ++i) {
            EXPECT_EQ(rules("$v0 = x; $v1 = $v0 $v0; $v2 = $v1 '-' $v1; :: NFD; a > $v2; :: Lower;", "ab"), "xx-xxb");
            EXPECT_EQ(rules("(x+) > &Any-Upper($1) '!';", "xx y"), "XX! y");
            auto t = txt::transliterator::find(string("NFD; [:Greek:] Greek-Latin; Latin-ASCII"));
            ASSERT_TRUE(t);
            EXPECT_FALSE(t->transform(string("\u0391\u03B8\u03AE\u03BD\u03B1")).value().empty());
        }
    };
    off_frame(round);
    collector::force_collect(true);
    const size_t kept = live_objects_named("8translit");
    EXPECT_GT(kept, 0u) << "the built-ins' pieces are counted by that name";
    off_frame(round);
    collector::force_collect(true);
    EXPECT_EQ(live_objects_named("8translit"), kept) << "a dropped transform's pieces are still alive";
}

// The text read as code points 16 ASCII bytes at a time and written back 16
// ASCII code points at a time (M6 of the review of 2026-10-18): runs of ASCII
// of every length around a block, other code points of 2, 3 and 4 bytes at
// its edges, bad bytes (U+FFFD each), through Null and through a rule
TEST(Transliterate, TextInAndOutByBlocks) {
    const std::string others[] = {"\xC3\xA9", "\xE2\x82\xAC", "\xF0\x9F\x98\x80", "\xFF"};
    for (size_t run = 0; run <= 40; ++run) {
        for (const std::string& other : others) {
            const std::string ascii(run, 'a');
            const std::string text = ascii + other + ascii + "b" + other + std::string(run % 17, 'c');
            std::string expected = text;
            for (size_t at; (at = expected.find('\xFF')) != std::string::npos;) {
                expected.replace(at, 1, "\xEF\xBF\xBD");
            }
            EXPECT_EQ(tr("Null", text.c_str()), expected) << run;
            std::string upper = expected;
            for (char& ch : upper) {
                ch = ch == 'a' ? 'A' : ch;
            }
            EXPECT_EQ(rules("a > A;", text.c_str()), upper) << run;
        }
    }
}

//------------------------------------------------------------------------
// Threads, memory
//------------------------------------------------------------------------
TEST(Transliterate, ThreadsShareOne) {
    auto t = txt::transliterator::find(string("Any-Latin")).value();
    std::atomic<int> wrong{0};
    std::vector<std::thread> threads;
    for (int k = 0; k < 4; ++k) {
        threads.emplace_back([&wrong, k] {
            auto mine = txt::transliterator::find(string(k % 2 ? "Greek-Latin" : "Cyrillic-Latin")).value();
            for (int i = 0; i < 200; ++i) {
                std::string got(mine.transform(string(k % 2 ? "Αθήνα" : "Москва")).value().as_string_view());
                if (got != (k % 2 ? "Athḗna" : "Moskva")) {
                    ++wrong;
                }
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    EXPECT_EQ(wrong.load(), 0);
    EXPECT_EQ(t.transform(string("Ελληνικά")), "Ellēniká");
}

// The text grows with its input (M5 of the review of 2026-10-18: the bounds
// derived). A unit is "Москва " (7 code points, 13 bytes of UTF-8), 7 code
// points of Latin out. Held at most: a pass keeps its text as code points
// before and after its cursor (8 bytes a code point: 56), the step's input
// (the step before's output, 28) and the result it makes (28): 112, and the
// pieces of the runs of its filters (a word a run) besides: 192 a word.
// Allocated: each step's text made two or three times over and each run's
// pieces (11 allocations a word): 1 024. Measured 136.5 held and 550.9
// allocated a word. Unmanaged (the passes' code points; the UTF-8 strings
// in and out, 20 bytes a word, are the caller's), so measured in Release too.
TEST(Transliterate, BytesAWord) {
    auto gen = [](size_t n) {
        std::string s;
        for (size_t k = 0; k < n; ++k) {
            s += "Москва ";
        }
        return string(s);
    };
    auto f = [](const string& s) { return txt::transliterate(s, string("Cyrillic-Latin")); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 192, .allocated_per_unit = 1024,
                                                           .which = memory_linearity::memory::unmanaged});
}
