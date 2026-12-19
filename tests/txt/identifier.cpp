//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::identifier: UAX #31, NFKC_Casefold and UTS #39. Three of the four
// oracles are whole files — XID_Start and XID_Continue over every one of
// the 1114112 code points (from Python's own tables, which the generator
// has already checked against DerivedCoreProperties.txt), the NFKC_CF
// mapping of DerivedNormalizationProps.txt entry by entry, and the
// confusables, Identifier_Status and Identifier_Type of UTS #39 whole.
// The fourth is by hand: the attacks people actually write.
#include <sgcl/txt/identifier.h>
#include <tests/types.h>
#include <tests/txt/identifier_tests.h>

#include <random>
#include <string>

namespace {
    // A call to a deleted function in a requires-expression outside a
    // template is a hard error, so the refusal is seen through a concept
    template<class T> concept Starts = requires(T c) { txt::is_identifier_start(c); };
    template<class T> concept Continues = requires(T c) { txt::is_identifier_continue(c); };
    template<class T> concept Statuses = requires(T c) { txt::identifier_status_of(c); };

    string utf8_of(char32_t c) {
        char buf[utf8::max_width];
        return string(buf, utf8::encode(c, buf));
    }

    string utf8_of(const char32_t* points) {
        std::string out;
        char buf[utf8::max_width];
        for (size_t i = 0; points[i]; ++i) {
            out.append(buf, utf8::encode(points[i], buf));
        }
        return string(out.data(), out.size());
    }

    // The two generated tables are sorted by their first field, so both
    // are searched rather than walked
    bool in_ranges(char32_t c, const ucd::Range* table, size_t n) {
        size_t lo = 0, hi = n;
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            if (c < table[mid].lo) {
                hi = mid;
            } else if (c > table[mid].hi) {
                lo = mid + 1;
            } else {
                return true;
            }
        }
        return false;
    }

    const char32_t* mapped(char32_t c, const ucd::Mapping* table, size_t n) {
        size_t lo = 0, hi = n;
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            if (c < table[mid].cp) {
                hi = mid;
            } else if (c > table[mid].cp) {
                lo = mid + 1;
            } else {
                return table[mid].to;
            }
        }
        return nullptr;
    }

    template<class T, size_t N>
    constexpr size_t count(const T (&)[N]) {
        return N;
    }

    bool is_surrogate(char32_t c) {
        return c >= 0xD800 && c <= 0xDFFF;
    }

    // The skeleton of UTS #39 written a second time, out of the table of
    // the specification and the normalization the module is already held
    // to: NFD, the prototype of each code point, NFD again
    string reference_skeleton(const string& text) {
        std::string out;
        char buf[utf8::max_width];
        auto decomposed = txt::normalize(text, txt::nfd);
        for (auto c : decomposed.runes()) {
            if (auto to = mapped(c, ucd::Confusables, count(ucd::Confusables))) {
                for (size_t i = 0; to[i]; ++i) {
                    out.append(buf, utf8::encode(to[i], buf));
                }
            } else {
                out.append(buf, utf8::encode(c, buf));
            }
        }
        return txt::normalize(string(out.data(), out.size()), txt::nfd);
    }
}

//------------------------------------------------------------------------------
// UAX #31
//------------------------------------------------------------------------------
TEST(Identifier_Tests, XidStartOverEveryCodePoint) {
    size_t held = 0;
    for (char32_t c = 0; c < 0x110000; ++c) {
        bool want = in_ranges(c, ucd::XidStart, count(ucd::XidStart));
        ASSERT_EQ(txt::is_identifier_start(c), want) << "U+" << std::hex << uint32_t(c);
        held += want;
    }
    EXPECT_EQ(held, 141246u);

    // and the profile adds exactly two code points to it
    for (char32_t c = 0; c < 0x110000; ++c) {
        bool want = in_ranges(c, ucd::XidStart, count(ucd::XidStart)) || c == U'_' || c == U'$';
        ASSERT_EQ(txt::is_identifier_start(c, txt::program_syntax), want) << "U+" << std::hex << uint32_t(c);
    }
}

TEST(Identifier_Tests, XidContinueOverEveryCodePoint) {
    size_t held = 0;
    for (char32_t c = 0; c < 0x110000; ++c) {
        bool want = in_ranges(c, ucd::XidContinue, count(ucd::XidContinue));
        ASSERT_EQ(txt::is_identifier_continue(c), want) << "U+" << std::hex << uint32_t(c);
        held += want;
    }
    EXPECT_EQ(held, 144522u);

    // the underscore is a continue already; the dollar is what is added
    for (char32_t c = 0; c < 0x110000; ++c) {
        bool want = in_ranges(c, ucd::XidContinue, count(ucd::XidContinue)) || c == U'$';
        ASSERT_EQ(txt::is_identifier_continue(c, txt::program_syntax), want) << "U+" << std::hex << uint32_t(c);
    }
    EXPECT_TRUE(txt::is_identifier_continue(U'_'));
    EXPECT_FALSE(txt::is_identifier_start(U'_'));
}

TEST(Identifier_Tests, TheAnswersAreKnownWhereTheProgramIsCompiled) {
    static_assert(txt::is_identifier_start(U'a') && txt::is_identifier_start(U'Z'));
    static_assert(!txt::is_identifier_start(U'0') && !txt::is_identifier_start(U'_'));
    static_assert(txt::is_identifier_start(U'_', txt::program_syntax));
    static_assert(txt::is_identifier_start(U'$', txt::program_syntax));
    static_assert(txt::is_identifier_continue(U'0') && txt::is_identifier_continue(U'_'));
    static_assert(!txt::is_identifier_continue(U'$') && txt::is_identifier_continue(U'$', txt::program_syntax));
    static_assert(txt::is_identifier_start(U'ż') && txt::is_identifier_start(U'漢'));
    static_assert(!txt::is_identifier_start(U' ') && !txt::is_identifier_start(U'-'));

    // The code points the X forms are for: ID_Start has them, XID_Start
    // does not, and each normalizes to something that is not an
    // identifier where it stands — a space and an iota, a space and a
    // sound mark, a mark and a vowel
    static_assert(!txt::is_identifier_start(char32_t(0x037A)));
    static_assert(!txt::is_identifier_start(char32_t(0x309B)));
    static_assert(!txt::is_identifier_start(char32_t(0x0E33)));
    static_assert(!txt::is_identifier_continue(char32_t(0x037A)));
    for (auto c : {char32_t(0x037A), char32_t(0x309B), char32_t(0x0E33)}) {
        auto normalized = txt::normalize(utf8_of(c), txt::nfkc);
        EXPECT_FALSE(txt::is_identifier(normalized)) << std::hex << uint32_t(c);
    }

    // whatever XID_Start says of a code point, NFKC of it is still made
    // of code points an identifier may be made of: that is the closure
    // the X buys, and it is what lets a compiler normalize a name
    for (char32_t c = 0; c < 0x110000; ++c) {
        if (is_surrogate(c) || !txt::is_identifier_continue(c)) {
            continue;
        }
        auto folded = txt::normalize(utf8_of(c), txt::nfkc);
        for (auto x : folded.runes()) {
            ASSERT_TRUE(txt::is_identifier_continue(x)) << "U+" << std::hex << uint32_t(c);
        }
    }
}

TEST(Identifier_Tests, TheNamesRefuseACharAndAnInt) {
    static_assert(Starts<char32_t> && !Starts<char> && !Starts<int> && !Starts<unsigned>);
    static_assert(Continues<char32_t> && !Continues<char> && !Continues<int>);
    static_assert(Statuses<char32_t> && !Statuses<char> && !Statuses<int>);

    // and each is still an object, so it passes where a predicate is asked
    string name("wartość_2");
    EXPECT_EQ(name.runes().count_of(txt::is_identifier_continue), 9u);
}

TEST(Identifier_Tests, WholeIdentifiersFollowRuleR1) {
    EXPECT_TRUE(txt::is_identifier(string("name")));
    EXPECT_TRUE(txt::is_identifier(string("nazwa2")));
    EXPECT_TRUE(txt::is_identifier(string("wartość")));
    EXPECT_TRUE(txt::is_identifier(string("переменная")));
    EXPECT_TRUE(txt::is_identifier(string("変数")));
    EXPECT_TRUE(txt::is_identifier(string("café")));
    EXPECT_FALSE(txt::is_identifier(string("")));
    EXPECT_FALSE(txt::is_identifier(string("2name")));
    EXPECT_FALSE(txt::is_identifier(string("_name")));          // not without the profile
    EXPECT_FALSE(txt::is_identifier(string("na me")));
    EXPECT_FALSE(txt::is_identifier(string("na-me")));
    EXPECT_FALSE(txt::is_identifier(string("name!")));
    EXPECT_FALSE(txt::is_identifier(string("\xFF\xFE")));       // not even text

    // a mark may continue a name and may not begin one
    EXPECT_TRUE(txt::is_identifier(txt::normalize(string("café"), txt::nfd)));
    EXPECT_FALSE(txt::is_identifier(utf8_of(char32_t(0x0301))));
}

TEST(Identifier_Tests, TheJoinersOfRuleR1a) {
    // क् + ZWJ + ष: a virama before, which is where a joiner belongs
    const char32_t with_zwj[] = {0x0915, 0x094D, 0x200D, 0x0937, 0};
    const char32_t with_zwnj[] = {0x0915, 0x094D, 0x200C, 0x0937, 0};
    EXPECT_TRUE(txt::is_identifier(utf8_of(with_zwj)));
    EXPECT_TRUE(txt::is_identifier(utf8_of(with_zwnj)));

    // meem + ZWNJ + dal: no virama, but the non-joiner breaks a join
    // that would otherwise happen, which is the other half of the rule
    const char32_t arabic[] = {0x0645, 0x200C, 0x062F, 0};
    EXPECT_TRUE(txt::is_identifier(utf8_of(arabic)));

    // and a joiner that does neither is not allowed anywhere
    const char32_t latin_zwj[] = {U'a', 0x200D, U'b', 0};
    const char32_t latin_zwnj[] = {U'a', 0x200C, U'b', 0};
    const char32_t leading[] = {0x200D, U'a', 0};
    const char32_t trailing[] = {0x0645, 0x200C, 0};
    const char32_t zwj_alone[] = {0x0645, 0x200D, 0x062F, 0};
    EXPECT_FALSE(txt::is_identifier(utf8_of(latin_zwj)));
    EXPECT_FALSE(txt::is_identifier(utf8_of(latin_zwnj)));
    EXPECT_FALSE(txt::is_identifier(utf8_of(leading)));
    EXPECT_FALSE(txt::is_identifier(utf8_of(trailing)));
    EXPECT_FALSE(txt::is_identifier(utf8_of(zwj_alone)));       // a joiner needs a virama, a non-joiner does not
}

TEST(Identifier_Tests, TheProgrammersProfile) {
    EXPECT_TRUE(txt::is_identifier(string("_name"), txt::program_syntax));
    EXPECT_TRUE(txt::is_identifier(string("$name"), txt::program_syntax));
    EXPECT_TRUE(txt::is_identifier(string("__init__"), txt::program_syntax));
    EXPECT_TRUE(txt::is_identifier(string("a$b_c2"), txt::program_syntax));
    EXPECT_TRUE(txt::is_identifier(string("_"), txt::program_syntax));
    EXPECT_FALSE(txt::is_identifier(string("2a"), txt::program_syntax));
    EXPECT_FALSE(txt::is_identifier(string("a-b"), txt::program_syntax));
    EXPECT_FALSE(txt::is_identifier(string(""), txt::program_syntax));

    // Python's own rule is XID_Start with the underscore and XID_Continue,
    // so every name it accepts this one accepts with the profile
    for (auto name : {"x", "_x", "x1", "ż", "_ż1", "變數"}) {
        EXPECT_TRUE(txt::is_identifier(string(name), txt::program_syntax)) << name;
    }
}

//------------------------------------------------------------------------------
// NFKC_Casefold
//------------------------------------------------------------------------------
TEST(Identifier_Tests, NfkcCasefoldOverEveryCodePoint) {
    size_t changed = 0;
    for (char32_t c = 0; c < 0x110000; ++c) {
        if (is_surrogate(c)) {
            continue;
        }
        auto to = mapped(c, ucd::NfkcCasefold, count(ucd::NfkcCasefold));
        string want = to ? utf8_of(to) : utf8_of(c);
        string one = utf8_of(c);
        ASSERT_EQ(txt::nfkc_casefold(one), want) << "U+" << std::hex << uint32_t(c);
        ASSERT_EQ(txt::is_nfkc_casefolded(one), one == want) << "U+" << std::hex << uint32_t(c);
        changed += to != nullptr;
    }
    EXPECT_EQ(changed, count(ucd::NfkcCasefold));
}

TEST(Identifier_Tests, NfkcCasefoldOverText) {
    EXPECT_EQ(txt::nfkc_casefold(string("ABC")), string("abc"));
    EXPECT_EQ(txt::nfkc_casefold(string("ＦＵＬＬ")), string("full"));   // the fullwidth letters
    EXPECT_EQ(txt::nfkc_casefold(string("ﬁle")), string("file"));        // the ligature
    EXPECT_EQ(txt::nfkc_casefold(string("Straße")), string("strasse"));
    EXPECT_EQ(txt::nfkc_casefold(string("①②③")), string("123"));
    EXPECT_EQ(txt::nfkc_casefold(txt::normalize(string("café"), txt::nfd)), string("café"));

    // a soft hyphen is a default ignorable code point and the mapping
    // takes it out, which is the half of NFKC_CF that is not a folding
    const char32_t hidden[] = {U'p', U'a', U'y', 0x00AD, U'p', U'a', U'l', 0};
    EXPECT_EQ(txt::nfkc_casefold(utf8_of(hidden)), string("paypal"));

    // U+0345 is the one code point whose order must not be settled
    // before it is folded: it has combining class 240 and folds to an
    // iota, which has none
    const char32_t ypogegrammeni[] = {U'a', 0x0345, 0x035D, U'b', 0};
    auto folded = txt::nfkc_casefold(utf8_of(ypogegrammeni));
    const char32_t expected[] = {U'a', 0x03B9, 0x035D, U'b', 0};
    EXPECT_EQ(folded, utf8_of(expected));

    // the form is a fixed point of itself, and a text already in it
    // comes back as the very same object
    string already("paypal");
    EXPECT_TRUE(txt::is_nfkc_casefolded(already));
    EXPECT_EQ(txt::nfkc_casefold(already).data(), already.data());
    EXPECT_EQ(txt::nfkc_casefold(folded), folded);
}

TEST(Identifier_Tests, IsNfkcCasefoldedAgreesWithTheFolding) {
    for (auto text : {"abc", "ABC", "café", "ＦＵＬＬ", "ﬁle", "straße", "Straße",
                      "перевод", "変数", "á", "á", "", "x­y"}) {
        string s(text);
        EXPECT_EQ(txt::is_nfkc_casefolded(s), txt::nfkc_casefold(s) == s) << text;
    }
}

//------------------------------------------------------------------------------
// UTS #39
//------------------------------------------------------------------------------
TEST(Identifier_Tests, IdentifierStatusOverEveryCodePoint) {
    size_t allowed = 0;
    for (char32_t c = 0; c < 0x110000; ++c) {
        bool want = in_ranges(c, ucd::IdentifierAllowed, count(ucd::IdentifierAllowed));
        ASSERT_EQ(txt::identifier_status_of(c) == txt::identifier_status::allowed, want)
            << "U+" << std::hex << uint32_t(c);
        allowed += want;
    }
    EXPECT_EQ(allowed, 112778u);
}

TEST(Identifier_Tests, IdentifierTypeOverEveryCodePoint) {
    size_t at = 0;
    for (char32_t c = 0; c < 0x110000; ++c) {
        while (at < count(ucd::IdentifierTypes) && ucd::IdentifierTypes[at].hi < c) {
            ++at;
        }
        uint16_t want = 0;
        if (at < count(ucd::IdentifierTypes) && ucd::IdentifierTypes[at].lo <= c) {
            want = ucd::IdentifierTypes[at].types;
        }
        ASSERT_EQ(uint16_t(txt::identifier_type_of(c)), want) << "U+" << std::hex << uint32_t(c);
    }

    using enum txt::identifier_type;
    // Table 1 of the specification: allowed is recommended or inclusion
    for (char32_t c = 0; c < 0x110000; ++c) {
        bool want = (txt::identifier_type_of(c) & (recommended | inclusion)) != not_character;
        ASSERT_EQ(txt::identifier_status_of(c) == txt::identifier_status::allowed, want)
            << "U+" << std::hex << uint32_t(c);
    }
    EXPECT_EQ(txt::identifier_type_of(U'a'), recommended);
    EXPECT_EQ(txt::identifier_type_of(char32_t(0x0378)), not_character);      // a hole in the Greek block
    EXPECT_NE(txt::identifier_type_of(char32_t(0xFF21)) & not_nfkc, not_character);
}

TEST(Identifier_Tests, TheSkeletonOfEveryConfusable) {
    for (size_t i = 0; i < count(ucd::Confusables); ++i) {
        auto c = ucd::Confusables[i].cp;
        if (is_surrogate(c)) {
            continue;
        }
        string one = utf8_of(c);
        ASSERT_EQ(txt::skeleton(one), reference_skeleton(one)) << "U+" << std::hex << uint32_t(c);
    }

    // and over every code point, the table or no table
    for (char32_t c = 0; c < 0x110000; ++c) {
        if (is_surrogate(c)) {
            continue;
        }
        string one = utf8_of(c);
        ASSERT_EQ(txt::skeleton(one), reference_skeleton(one)) << "U+" << std::hex << uint32_t(c);
    }
}

TEST(Identifier_Tests, RealAttacksOnNames) {
    // "раypal" with a Cyrillic а and р, the one everybody has seen
    EXPECT_TRUE(txt::is_confusable(string("раypal"), string("paypal")));
    // a Greek omicron for the Latin o
    EXPECT_TRUE(txt::is_confusable(string("goοgle"), string("google")));
    // a digit one for an l, and a capital i for it too
    EXPECT_TRUE(txt::is_confusable(string("paypa1"), string("paypal")));
    EXPECT_TRUE(txt::is_confusable(string("paypaI"), string("paypal")));
    // the Roman numeral one, which is a letter of its own
    EXPECT_TRUE(txt::is_confusable(string("ⅼ"), string("l")));
    // and a name that is merely similar is not the same name written
    // differently, which is the limit of what the table knows
    EXPECT_FALSE(txt::is_confusable(string("paypal-inc"), string("paypal")));
    EXPECT_FALSE(txt::is_confusable(string("paypaI"), string("paypai")));
    EXPECT_TRUE(txt::is_confusable(string("paypal"), string("paypal")));

    // a skeleton is not text and is not for showing: the Cyrillic name
    // and the Latin one come to the same bytes
    EXPECT_EQ(txt::skeleton(string("раypal")), txt::skeleton(string("paypal")));
    EXPECT_NE(string("раypal"), string("paypal"));
}

TEST(Identifier_Tests, MixedScriptsAndTheRestrictionLevels) {
    using enum txt::restriction_level;
    EXPECT_EQ(txt::restriction_level_of(string("paypal")), ascii_only);
    EXPECT_EQ(txt::restriction_level_of(string("wartość")), single_script);
    EXPECT_EQ(txt::restriction_level_of(string("переменная")), single_script);
    EXPECT_EQ(txt::restriction_level_of(string("name2_x")), ascii_only);
    // the digits and the punctuation are Common and make no second script
    EXPECT_EQ(txt::restriction_level_of(string("ważne2")), single_script);
    // Japanese: Han, Hiragana and Katakana resolve to one script through
    // the augmented sets of §5.1, and with Latin beside them they are one
    // writing system of Table 2
    EXPECT_EQ(txt::restriction_level_of(string("変数のカタカナ")), single_script);
    EXPECT_EQ(txt::restriction_level_of(string("変数のカタカナx")), highly_restrictive);
    EXPECT_EQ(txt::restriction_level_of(string("한글x")), highly_restrictive);
    // Latin beside one other recommended script, and not one of the three
    EXPECT_EQ(txt::restriction_level_of(string("xم")), moderately_restrictive);
    EXPECT_EQ(txt::restriction_level_of(string("xא")), moderately_restrictive);
    // and the three whose letters Latin is mistaken for stop a rung below
    EXPECT_EQ(txt::restriction_level_of(string("xр")), minimally_restrictive);
    EXPECT_EQ(txt::restriction_level_of(string("xλ")), minimally_restrictive);
    // a code point nobody allows in a name at all
    EXPECT_EQ(txt::restriction_level_of(string("na me")), unrestricted);
    EXPECT_EQ(txt::restriction_level_of(string("")), unrestricted);

    EXPECT_TRUE(txt::is_single_script(string("paypal")));
    EXPECT_FALSE(txt::is_single_script(string("раypal")));   // half Cyrillic, half Latin
    EXPECT_TRUE(txt::is_single_script(string("2026-09-23")));
    EXPECT_TRUE(txt::is_highly_restrictive(string("変数")));
    EXPECT_FALSE(txt::is_highly_restrictive(string("xр")));
    EXPECT_TRUE(txt::is_moderately_restrictive(string("xم")));
    EXPECT_FALSE(txt::is_moderately_restrictive(string("xλ")));

    EXPECT_TRUE(txt::is_allowed_identifier(string("wartość")));
    EXPECT_FALSE(txt::is_allowed_identifier(string("na me")));
    EXPECT_FALSE(txt::is_allowed_identifier(string("")));
}

// The scripts of a text are counted into eight words of stack, and a
// ninth distinct script stops the walk rather than being dropped. What
// the two callers do with that is the point of this test: nine scripts
// is not one script and is not any of the three sets of Table 2, so
// every rung below the last one is already settled and nothing is
// truncated — the answers must be the same as if the set were whole.
TEST(Identifier_Tests, MoreScriptsThanTheStackHolds) {
    using enum txt::restriction_level;
    // one letter of each, all of them Recommended and so Allowed
    string two("aа");                                        // Latin, Cyrillic
    string four("aаαא");                                     // and Greek, Hebrew
    string eight("aаαאمաაก");                                // and Arabic, Armenian, Georgian, Thai
    string nine("aаαאمաაกअ");                                // and Devanagari: one past the room
    string twelve("aаαאمաაกअ한あ漢அ");                       // well past it

    EXPECT_FALSE(txt::is_single_script(two));
    EXPECT_FALSE(txt::is_single_script(eight));
    EXPECT_FALSE(txt::is_single_script(nine));
    EXPECT_FALSE(txt::is_single_script(twelve));

    // every code point is allowed, so the scripts are what decides, and
    // past the room the answer is the rung where they mix freely
    EXPECT_TRUE(txt::is_allowed_identifier(twelve));
    EXPECT_EQ(txt::restriction_level_of(four), minimally_restrictive);
    EXPECT_EQ(txt::restriction_level_of(eight), minimally_restrictive);
    EXPECT_EQ(txt::restriction_level_of(nine), minimally_restrictive);
    EXPECT_EQ(txt::restriction_level_of(twelve), minimally_restrictive);
    EXPECT_FALSE(txt::is_highly_restrictive(nine));
    EXPECT_FALSE(txt::is_moderately_restrictive(twelve));

    // and a text that overflows the room with a code point nobody
    // allows in it is still unrestricted: the status is asked over the
    // whole text before the scripts are counted at all
    EXPECT_EQ(txt::restriction_level_of(twelve + string(" ")), unrestricted);

    // the room is not a limit on the text: a long text of two scripts
    // answers what two scripts answer, however long it is
    std::string many;
    for (int i = 0; i < 500; ++i) {
        many += "aа";
    }
    string long_two(many.data(), many.size());
    EXPECT_FALSE(txt::is_single_script(long_two));
    EXPECT_EQ(txt::restriction_level_of(long_two), minimally_restrictive);
}

// The inline paths (regress-txt2): an ASCII text answered without a walk,
// an ASCII head before the first byte over 127 read as Latin when it has a
// letter. Against the whole walk of the definition (scripts_of_text over
// the text, one_writing_system; the status of every decoded code point)
TEST(Identifier_Tests, TheAsciiHeadAnswersAsTheWholeWalk) {
    EXPECT_TRUE(txt::is_single_script(string("")));
    EXPECT_TRUE(txt::is_single_script(string("user_name-2")));
    EXPECT_FALSE(txt::is_single_script(string("pаypal")));      // Latin p, then a Cyrillic а
    EXPECT_TRUE(txt::is_single_script(string("12東京")));       // a head of digits: Common, no Latin
    EXPECT_FALSE(txt::is_single_script(string("x東京")));       // Latin and Han
    EXPECT_TRUE(txt::is_single_script(string("café")));
    EXPECT_FALSE(txt::is_single_script(string("aаαאمաაกअ")));   // the head's Latin the ninth script
    EXPECT_TRUE(txt::is_allowed_identifier(string("abc")));
    EXPECT_FALSE(txt::is_allowed_identifier(string("ab c")));
    EXPECT_FALSE(txt::is_allowed_identifier(string("ab c€")));   // refused in the head, before the byte over 127
    EXPECT_FALSE(txt::is_allowed_identifier(string("ab€")));
    EXPECT_TRUE(txt::is_allowed_identifier(string("abż")));
    const char* pieces[] = {"a", "Z", "_", "-", "1", " ", ".", "ż", "а", "α", "東", "あ", "한", "€", "\x80", "é"};
    std::mt19937 rng(17);
    for (int round = 0; round < 20000; ++round) {
        std::string t;
        for (int k = 0, n = int(rng() % 7); k < n; ++k) {
            t += pieces[rng() % 16];
        }
        string text(t.data(), t.size());
        txt::script scripts[txt::detail::scripts_held];
        bool more = false;
        size_t count = txt::detail::scripts_of_text(t, scripts, txt::detail::scripts_held, more);
        ASSERT_EQ(txt::is_single_script(text), !more && txt::detail::one_writing_system(scripts, count)) << t;
        bool allowed = !t.empty();
        for (size_t i = 0; i < t.size();) {
            auto [c, n] = utf8::decode(t, i);
            i += n;
            allowed = allowed && txt::identifier_status_of(c) == txt::identifier_status::allowed;
        }
        ASSERT_EQ(txt::is_allowed_identifier(text), allowed) << t;
    }
}

// restriction_level_of reads an ASCII head from the 128 bits of the allowed
// set and walks the scripts from the first byte over 127, the head's
// letters Latin (perf-txt 2026-10-18): the rung is the one the whole walk
// gives, the ladder of UTS #39 §5.2 over every code point decoded and
// scripts_of_text over the whole text
TEST(Identifier_Tests, TheLevelPastAnAsciiHeadIsTheWholeWalks) {
    auto whole = [](const std::string& t) {
        bool ascii = true;
        for (size_t i = 0; i < t.size();) {
            auto [c, n] = utf8::decode(t, i);
            i += n;
            if (txt::identifier_status_of(c) != txt::identifier_status::allowed) {
                return txt::restriction_level::unrestricted;
            }
            ascii = ascii && c < 0x80;
        }
        if (t.empty()) {
            return txt::restriction_level::unrestricted;
        }
        if (ascii) {
            return txt::restriction_level::ascii_only;
        }
        txt::script scripts[txt::detail::scripts_held];
        bool more = false;
        size_t count = txt::detail::scripts_of_text(t, scripts, txt::detail::scripts_held, more);
        if (more) {
            return txt::restriction_level::minimally_restrictive;
        }
        if (txt::detail::one_writing_system(scripts, count)) {
            return txt::restriction_level::single_script;
        }
        if (txt::detail::covered_by_a_writing_system(scripts, count)) {
            return txt::restriction_level::highly_restrictive;
        }
        if (count == 2) {
            bool latin = scripts[0] == txt::script::latin || scripts[1] == txt::script::latin;
            auto other = scripts[0] == txt::script::latin ? scripts[1] : scripts[0];
            if (latin && other != txt::script::latin && other != txt::script::cyrillic
                && other != txt::script::greek && other != txt::script::cherokee) {
                return txt::restriction_level::moderately_restrictive;
            }
        }
        return txt::restriction_level::minimally_restrictive;
    };
    EXPECT_EQ(txt::restriction_level_of(string("")), txt::restriction_level::unrestricted);
    EXPECT_EQ(txt::restriction_level_of(string("user_name2")), txt::restriction_level::ascii_only);
    EXPECT_EQ(txt::restriction_level_of(string("ab c")), txt::restriction_level::unrestricted);    // refused in the head
    EXPECT_EQ(txt::restriction_level_of(string("ab\x80")), txt::restriction_level::unrestricted);  // U+FFFD past it
    EXPECT_EQ(txt::restriction_level_of(string("café")), txt::restriction_level::single_script);
    EXPECT_EQ(txt::restriction_level_of(string("12東京")), txt::restriction_level::single_script);   // digits: Common
    EXPECT_EQ(txt::restriction_level_of(string("x東京")), txt::restriction_level::highly_restrictive);
    EXPECT_EQ(txt::restriction_level_of(string("pаypal")), txt::restriction_level::minimally_restrictive);
    EXPECT_EQ(txt::restriction_level_of(string("aаαאمաაกअ")), txt::restriction_level::minimally_restrictive);   // the head's Latin the ninth
    const char* pieces[] = {"a", "Z", "_", "-", "1", " ", "ż", "а", "α", "東", "あ", "한", "€", "\x80", "é",
                            "א", "م", "ա", "ა", "ก", "अ", "Ꮳ"};
    std::mt19937 rng(18);
    for (int round = 0; round < 40000; ++round) {
        std::string t;
        for (int k = 0, n = int(rng() % 11); k < n; ++k) {
            t += pieces[rng() % std::size(pieces)];
        }
        ASSERT_EQ(txt::restriction_level_of(string(t.data(), t.size())), whole(t)) << t;
    }
}

// The ASCII head in blocks of sixteen, of a first and a last eight, and
// byte by byte under eight or past a byte over 127 among the first eight
// (detail::allowed_ascii_head, perf-txt 2026-10-18, DESIGN 813): every
// byte value at every place of a text of 1 to 70
// allowed bytes, then long random texts of every byte value and of
// mixed pieces, each against the definition — the first byte that is
// over 127 or whose Identifier_Status is not allowed — and the two
// questions built on it against theirs
TEST(Identifier_Tests, TheAsciiHeadInBlocksIsTheByteByByteOne) {
    auto head_of = [](const std::string& t) {
        size_t i = 0;
        while (i < t.size() && uint8_t(t[i]) < 0x80
               && txt::identifier_status_of(char32_t(uint8_t(t[i]))) == txt::identifier_status::allowed) {
            ++i;
        }
        return i;
    };
    auto allowed_of = [](const std::string& t) {
        bool allowed = !t.empty();
        for (size_t i = 0; i < t.size();) {
            auto [c, n] = utf8::decode(t, i);
            i += n;
            allowed = allowed && txt::identifier_status_of(c) == txt::identifier_status::allowed;
        }
        return allowed;
    };
    for (unsigned c = 0; c < 256; ++c) {
        for (size_t length = 1; length <= 70; ++length) {
            for (size_t at = 0; at < length; ++at) {
                std::string t(length, 'k');
                t[at] = char(c);
                string text(t.data(), t.size());
                ASSERT_EQ(txt::detail::allowed_ascii_head(t), head_of(t)) << c << " " << length << " " << at;
                // one byte over 127 alone is a broken sequence, U+FFFD, refused
                bool all = head_of(t) == length;
                ASSERT_EQ(txt::is_allowed_identifier(text), all) << c << " " << length << " " << at;
                ASSERT_EQ(txt::restriction_level_of(text),
                          all ? txt::restriction_level::ascii_only : txt::restriction_level::unrestricted)
                    << c << " " << length << " " << at;
            }
        }
    }
    const char* pieces[] = {"a", "Z", "0", "_", "-", ".", ":", "'", "user_name", "someVariable", "/", " ", "@",
                            "\x7f", "ż", "а", "東", "€", "\x80", "\xff", "\xc3"};
    std::mt19937 rng(19);
    for (int round = 0; round < 40000; ++round) {
        std::string t;
        bool bytes = round % 2 == 0;
        for (int k = 0, n = int(rng() % 90); k < n; ++k) {
            if (bytes) {
                t += char(rng());
            } else {
                // mostly allowed ASCII, so the head reaches the later blocks
                t += pieces[rng() % 4 == 0 ? rng() % std::size(pieces) : rng() % 10];
            }
        }
        ASSERT_EQ(txt::detail::allowed_ascii_head(t), head_of(t)) << t;
        ASSERT_EQ(txt::is_allowed_identifier(string(t.data(), t.size())), allowed_of(t)) << t;
    }
}

//------------------------------------------------------------------------------
// what is fed in from outside
//------------------------------------------------------------------------------
TEST(Identifier_Tests, TheFuzzerOverSkeletonAndTheIdentifierCheck) {
    std::mt19937 rng(20260923);
    std::uniform_int_distribution<int> byte(0, 255);
    std::uniform_int_distribution<int> length(0, 40);
    for (int round = 0; round < 20000; ++round) {
        std::string raw;
        int n = length(rng);
        for (int i = 0; i < n; ++i) {
            raw.push_back(char(byte(rng)));
        }
        string text(raw.data(), raw.size());
        // nothing throws, nothing reads past the end, and the two forms
        // that are meant to be fixed points are ones
        auto bones = txt::skeleton(text);
        EXPECT_EQ(txt::skeleton(bones), txt::skeleton(bones));
        auto folded = txt::nfkc_casefold(text);
        EXPECT_TRUE(txt::is_nfkc_casefolded(folded));
        EXPECT_EQ(txt::nfkc_casefold(folded), folded);
        (void)txt::is_identifier(text);
        (void)txt::is_identifier(text, txt::program_syntax);
        (void)txt::restriction_level_of(text);
        (void)txt::is_confusable(text, bones);
    }

    // and the same over well formed text made of arbitrary code points
    std::uniform_int_distribution<uint32_t> point(0, 0x10FFFF);
    for (int round = 0; round < 20000; ++round) {
        std::string raw;
        char buf[utf8::max_width];
        int n = length(rng) / 4 + 1;
        for (int i = 0; i < n; ++i) {
            char32_t c = char32_t(point(rng));
            if (is_surrogate(c)) {
                continue;
            }
            raw.append(buf, utf8::encode(c, buf));
        }
        string text(raw.data(), raw.size());
        auto folded = txt::nfkc_casefold(text);
        EXPECT_TRUE(txt::is_nfkc_casefolded(folded)) << raw.size();
        EXPECT_EQ(txt::skeleton(text), reference_skeleton(text));
        (void)txt::is_identifier(text);
        (void)txt::restriction_level_of(text);
    }
}

// DESIGN 408: past the code space, the empty text, one code point, the
// joiners at the very ends, and a text folded or skeletonized into itself
TEST(Identifier_Tests, TheEdges) {
    using enum txt::identifier_status;
    for (char32_t c : {char32_t(0x10FFFF), char32_t(0x110000), char32_t(0xFFFFFFFF), char32_t(0xD800)}) {
        EXPECT_FALSE(txt::is_identifier_start(c)) << std::hex << uint32_t(c);
        EXPECT_FALSE(txt::is_identifier_continue(c));
        EXPECT_FALSE(txt::is_identifier_start(c, txt::program_syntax));
        EXPECT_EQ(txt::identifier_status_of(c), restricted);
    }
    EXPECT_EQ(txt::identifier_type_of(char32_t(0x110000)), txt::identifier_type::not_character);
    EXPECT_EQ(txt::identifier_type_of(char32_t(0xFFFFFFFF)), txt::identifier_type::not_character);
    static_assert(!txt::is_identifier_start(U'\0') && !txt::is_identifier_continue(U'\0'));
    static_assert(!txt::is_identifier_continue(U'$') && !txt::is_identifier_start(U'$'));

    // One code point
    EXPECT_TRUE(txt::is_identifier(string("a")));
    EXPECT_FALSE(txt::is_identifier(string("_")));
    EXPECT_FALSE(txt::is_identifier(string("$")));
    EXPECT_TRUE(txt::is_identifier(string("$"), txt::program_syntax));
    EXPECT_FALSE(txt::is_identifier(string("1"), txt::program_syntax));
    EXPECT_FALSE(txt::is_identifier(string("a\0b", 3)));                 // a NUL is not a part of a name
    EXPECT_TRUE(txt::is_allowed_identifier(string("a")));
    EXPECT_EQ(txt::restriction_level_of(string("a")), txt::restriction_level::ascii_only);
    EXPECT_FALSE(txt::is_highly_restrictive(string()));
    EXPECT_FALSE(txt::is_moderately_restrictive(string()));
    EXPECT_TRUE(txt::is_single_script(string()));

    // A joiner as the whole text, and a joiner last after a virama ($V ZWJ)
    EXPECT_FALSE(txt::is_identifier(utf8_of(char32_t(0x200D))));
    EXPECT_FALSE(txt::is_identifier(utf8_of(char32_t(0x200C)), txt::program_syntax));
    const char32_t virama_last[] = {0x0915, 0x094D, 0x200D, 0};
    EXPECT_TRUE(txt::is_identifier(utf8_of(virama_last)));
    // An invalid byte before a joiner is no virama and no joining letter
    EXPECT_FALSE(txt::is_identifier(string("a\xFF") + utf8_of(char32_t(0x200C)) + string("b")));

    // Empty in, empty out, and the empty skeleton is the empty text's alone
    EXPECT_EQ(txt::nfkc_casefold(string()), string());
    EXPECT_EQ(txt::skeleton(string()), string());
    EXPECT_TRUE(txt::is_nfkc_casefolded(string()));
    EXPECT_TRUE(txt::is_confusable(string(), string()));
    EXPECT_FALSE(txt::is_confusable(string(), string("a")));
    // A text of default ignorables alone folds to nothing
    EXPECT_EQ(txt::nfkc_casefold(utf8_of(char32_t(0x00AD)) + utf8_of(char32_t(0x200B))), string());
    EXPECT_FALSE(txt::is_nfkc_casefolded(utf8_of(char32_t(0x00AD))));

    // In the form already: the same object back
    string folded("wartość");
    EXPECT_EQ(txt::nfkc_casefold(folded).data(), folded.data());
    string ascii("abc_1");
    EXPECT_EQ(txt::nfkc_casefold(ascii).data(), ascii.data());
    string bones("abc");                                          // its own skeleton ('1' is not: it looks like 'l')
    EXPECT_EQ(txt::skeleton(bones).data(), bones.data());

    // One code point that grows: U+FDFA folds to 18 of them
    auto grown = txt::nfkc_casefold(utf8_of(char32_t(0xFDFA)));
    EXPECT_EQ(grown.runes().count(), 18u);
    EXPECT_TRUE(txt::is_nfkc_casefolded(grown));

    // Into itself
    string self("ÉCOLE");
    self = txt::nfkc_casefold(self);
    EXPECT_EQ(self, string("école"));
    self = txt::skeleton(self);
    EXPECT_EQ(txt::skeleton(self), self);
    string same("раypal");
    EXPECT_TRUE(txt::is_confusable(same, same));

    // Broken UTF-8: each bad byte is a U+FFFD, kept by both mappings
    EXPECT_EQ(txt::nfkc_casefold(string("A\xFF")), string("a�"));
    EXPECT_EQ(txt::skeleton(string("\xFF")), string("�"));
    EXPECT_FALSE(txt::is_allowed_identifier(string("a\xFF")));
}

// The audit of 2026-10-09, txt-unicode 15: UTS #39 §5.1 resolves a text
// through augmented script sets — Han stands for Japanese, Korean and Han
// with Bopomofo as well, Hiragana and Katakana for Japanese, Hangul for
// Korean, Bopomofo for Han with Bopomofo — so Japanese, Korean with Han and
// Chinese with Bopomofo are single script, which they were not here
TEST(Identifier_Tests, AugmentedScriptSets) {
    using enum txt::restriction_level;
    EXPECT_TRUE(txt::is_single_script(string("日本語のテキスト")));          // Han, Hiragana, Katakana
    EXPECT_TRUE(txt::is_single_script(string("ひらがなカタカナ")));          // Hiragana, Katakana
    EXPECT_TRUE(txt::is_single_script(string("한국어漢字")));                // Hangul, Han
    EXPECT_TRUE(txt::is_single_script(string("中文ㄅㄆㄇ")));                // Han, Bopomofo
    EXPECT_EQ(txt::restriction_level_of(string("日本語のテキスト")), single_script);
    EXPECT_EQ(txt::restriction_level_of(string("한국어漢字")), single_script);
    EXPECT_EQ(txt::restriction_level_of(string("中文ㄅㄆㄇ")), single_script);
    // sets that do not meet stay two scripts
    EXPECT_FALSE(txt::is_single_script(string("ひらがな한국어")));          // Hiragana and Hangul: Japanese ∩ Korean
    EXPECT_FALSE(txt::is_single_script(string("ㄅㄆㄇカタカナ")));          // Bopomofo and Katakana
    EXPECT_FALSE(txt::is_single_script(string("中文ㄅ한")));                // Han, Bopomofo, Hangul
    EXPECT_FALSE(txt::is_single_script(string("漢字x")));                   // Latin is in none of the sets
    EXPECT_EQ(txt::restriction_level_of(string("漢字x")), highly_restrictive);
    EXPECT_EQ(txt::restriction_level_of(string("ひらがな한국어")), minimally_restrictive);
}
