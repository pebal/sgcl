//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::spell_out, spell_amount and spell_rule_sets: against ICU 78's
// RuleBasedNumberFormat (tools/spell_units_oracle.cpp spell: 28 languages,
// every public rule set, 46 numbers), whose CLDR 48 rules differ from the
// tree's CLDR 46 in a few rule sets the test counts, and by hand.
#include <sgcl/txt.h>
#include <sgcl/txt/names/en.h>
#include <sgcl/txt/names/pl.h>
#include <sgcl/txt/spell/all.h>
#include <tests/txt/spell_cases.h>
#include <tests/types.h>

#include <cmath>
#include <cstdio>
#include <map>
#include <string>

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }
}

TEST(Spell_Tests, AsIcu) {
    size_t same = 0, differ = 0;
    std::map<std::string, int> sets;   // the rule sets that differ, and how often
    for (const auto& c : oracle::SpellCases) {
        txt::spell_options o;
        o.rule_set = string(c.rule_set);
        txt::locale l(c.locale);
        // the rule sets ICU's newer CLDR added (Polish ordinals, German digits-ordinal...)
        // are not in CLDR 46: the style's set answers them, not compared
        bool present = false;
        for (const auto& name : txt::spell_rule_sets(l)) {
            present = present || std::string_view(name) == c.rule_set;
        }
        if (!present) {
            continue;
        }
        double v = c.number;
        std::string got = v == double(int64_t(v)) ? text(txt::spell_out(int64_t(v), l, o)) : text(txt::spell_out(v, l, o));
        if (got == c.text) {
            ++same;
        } else {
            ++differ;
            sets[std::string(c.locale) + " " + c.rule_set + " " + std::to_string(int64_t(v)) + ": " + got + " | " + c.text]++;
        }
    }
    std::string report;
    for (auto& [k, n] : sets) {
        if (report.size() < 6000) {
            report += k + "\n";
        }
    }
    // CLDR 46 against ICU's CLDR 48: the differences are in the rules (Romanian
    // ş for ș, Catalan hundreds, Polish years as ordinals, Ukrainian and Hindi
    // digit ordinals), and ICU drops the sign of a negative number in Korean and
    // Vietnamese ordinals; few
    EXPECT_LT(differ * 20, same) << report;
    EXPECT_GT(same, 10000u);
}

TEST(Spell_Tests, Polish) {
    txt::locale pl("pl");
    EXPECT_EQ(txt::spell_out(0, pl), "zero");
    EXPECT_EQ(txt::spell_out(123, pl), "sto dwadzieścia trzy");
    EXPECT_EQ(txt::spell_out(2026, pl), "dwa tysiące dwadzieścia sześć");
    EXPECT_EQ(txt::spell_out(5000, pl), "pięć tysięcy");
    EXPECT_EQ(txt::spell_out(-2000005, pl), "minus dwa miliony pięć");
    EXPECT_EQ(txt::spell_out(2, pl, {.rule_set = string("spellout-cardinal-feminine")}), "dwie");
    EXPECT_EQ(txt::spell_out(1.5, pl), "jeden przecinek pięć");
    EXPECT_EQ(txt::spell_amount(123.45, txt::currency(string("PLN")), pl), "sto dwadzieścia trzy złote polskie 45/100");
    EXPECT_EQ(txt::spell_amount(2, txt::currency(string("PLN")), pl), "dwa złote polskie 00/100");
    EXPECT_EQ(txt::spell_amount(5.5, txt::currency(string("PLN")), pl), "pięć złotych polskich 50/100");
    EXPECT_EQ(txt::spell_amount(1, txt::currency(string("PLN")), pl), "jeden złoty polski 00/100");
    EXPECT_EQ(txt::spell_amount(0.999, txt::currency(string("PLN")), pl), "jeden złoty polski 00/100");   // rounded to the grosz
    EXPECT_EQ(txt::spell_amount(-12.3, txt::currency(string("PLN")), pl), "minus dwanaście złotych polskich 30/100");
    EXPECT_EQ(txt::spell_amount(1000, txt::currency(string("JPY")), pl), "tysiąc jenów japońskich");
}

TEST(Spell_Tests, English) {
    txt::locale en("en");
    EXPECT_EQ(txt::spell_out(123, en), "one hundred twenty-three");
    EXPECT_EQ(txt::spell_out(123, en, {.style = txt::spell_style::ordinal}), "one hundred twenty-third");
    EXPECT_EQ(txt::spell_out(123, en, {.style = txt::spell_style::digits_ordinal}), "123rd");
    EXPECT_EQ(txt::spell_out(11, en, {.style = txt::spell_style::digits_ordinal}), "11th");
    EXPECT_EQ(txt::spell_out(1984, en, {.style = txt::spell_style::year}), "nineteen eighty-four");
    EXPECT_EQ(txt::spell_out(-42, en), "minus forty-two");
    EXPECT_EQ(txt::spell_out(1.25, en), "one point two five");
    EXPECT_EQ(txt::spell_out(INT64_MAX, en).size() > 20, true);
    EXPECT_EQ(txt::spell_out(INT64_MIN, en).size() > 20, true);
    // past int64_t where a rule writes the magnitude in digits (fuzz: Finnish, INT64_MIN)
    for (const char* tag : {"fi", "pl", "de", "ja", "he"}) {
        txt::locale l{string(tag)};
        for (const auto& set : txt::spell_rule_sets(l)) {
            EXPECT_FALSE(txt::spell_out(INT64_MIN, l, {.rule_set = set}).empty()) << tag << " " << std::string(set.as_string_view());
        }
    }
    EXPECT_EQ(txt::spell_amount(12.5, txt::currency(string("USD")), en), "twelve US dollars 50/100");
}

TEST(Spell_Tests, RuleSets) {
    auto en = txt::spell_rule_sets(txt::locale("en"));
    ASSERT_FALSE(en.empty());
    bool cardinal = false;
    for (auto& n : en) {
        cardinal |= n == "spellout-cardinal";
        EXPECT_NE(text(n)[0], '%');
    }
    EXPECT_TRUE(cardinal);
    // a variant reads its parent's rule sets
    EXPECT_EQ(txt::spell_out(21, txt::locale("en-GB")), "twenty-one");
    EXPECT_EQ(txt::spell_out(21, txt::locale("de-CH")), txt::spell_out(21, txt::locale("de-CH")));
    // a locale with no rules: digits; a rule set the language lacks: the style's
    EXPECT_EQ(txt::spell_out(1234, txt::locale("xx")), txt::format_number(1234, txt::locale("xx")));
    EXPECT_EQ(txt::spell_out(7, txt::locale("en"), {.rule_set = string("nonsense")}), "seven");
    EXPECT_TRUE(txt::spell_rule_sets(txt::locale("xx")).empty());
    // Polish has no ordinals in CLDR: digits
    EXPECT_EQ(txt::spell_out(3, txt::locale("pl"), {.style = txt::spell_style::ordinal}), "3");
}

TEST(Spell_Tests, Threads) {
    std::atomic<int> wrong{0};
    sgcl::thread a([&] {
        for (int i = 0; i < 2000; ++i) {
            if (txt::spell_out(123, txt::locale("pl")) != "sto dwadzieścia trzy") {
                ++wrong;
            }
        }
    });
    sgcl::thread b([&] {
        for (int i = 0; i < 2000; ++i) {
            if (txt::spell_out(123, txt::locale("en")) != "one hundred twenty-three") {
                ++wrong;
            }
        }
    });
    a.join();
    b.join();
    EXPECT_EQ(wrong.load(), 0);
}

// The fraction of a double spelled by the digits of its shortest text: 123.45
// was "... point four five zero zero ... two eight four" (the digits of
// 123.45 - 123 in binary, 0.45000000000000284)
TEST(Spell_Tests, FractionDigits) {
    txt::locale en("en"), pl("pl");
    EXPECT_EQ(txt::spell_out(123.45, en), "one hundred twenty-three point four five");
    EXPECT_EQ(txt::spell_out(1.1, pl), "jeden przecinek jeden");
    EXPECT_EQ(txt::spell_out(0.1, en), "zero point one");
    EXPECT_EQ(txt::spell_out(-2.3, en), "minus two point three");
    EXPECT_EQ(txt::spell_out(1.25, en), "one point two five");
    // the shortest fixed form of 1e-70 is past 64 bytes: the digits were read
    // from a buffer to_chars refused to write
    std::string tiny = "zero point";
    for (int i = 0; i < 69; ++i) {
        tiny += " zero";
    }
    tiny += " one";
    EXPECT_EQ(text(txt::spell_out(1e-70, en)), tiny);
    // the smallest double: 323 zeros, then its digits
    std::string least = text(txt::spell_out(5e-324, en));
    EXPECT_EQ(least.rfind("zero point zero", 0), 0u);
    EXPECT_EQ(least.substr(least.size() - 5), " five");
}

// An amount past int64_t in minor units, an infinity and NaN: the units
// spelled as a double, no minor units, never a conversion to int64_t (1e20
// was INT64_MAX on arm64 and INT64_MIN on x86)
TEST(Spell_Tests, AmountOutOfRange) {
    txt::locale pl("pl");
    txt::currency pln(string("PLN"));
    auto expected = [&](double whole, const char* sign) {
        return std::string(sign) + text(txt::spell_out(whole, pl)) + " "
             + text(pln.display_name(pl, txt::plural_of(whole, pl))) + " 00/100";
    };
    EXPECT_EQ(text(txt::spell_amount(1e20, pln, pl)), expected(1e20, ""));
    EXPECT_EQ(text(txt::spell_amount(-1e20, pln, pl)), expected(1e20, "minus "));
    EXPECT_EQ(text(txt::spell_amount(INFINITY, pln, pl)), expected(INFINITY, ""));
    EXPECT_EQ(text(txt::spell_amount(-INFINITY, pln, pl)), expected(INFINITY, "minus "));
    EXPECT_EQ(text(txt::spell_amount(NAN, pln, pl)), expected(NAN, ""));
    // the last amount in range keeps its minor units
    EXPECT_EQ(text(txt::spell_amount(90000000000000000.0, pln, pl)).find(" 00/100") != std::string::npos, true);
    EXPECT_EQ(txt::spell_amount(123.45, pln, pl), "sto dwadzieścia trzy złote polskie 45/100");
}

// The rules read on a thread are kept one entry a file, however many locales
// the file serves: en-000 ... en-999 were a thousand entries, each a copy of
// English's rule sets, and every call walked them all
TEST(Spell_Tests, CacheByFile) {
    size_t files = 0;
    for (auto* n = txt::detail::spell::head().load(); n; n = n->next) {
        ++files;
    }
    EXPECT_EQ(txt::spell_out(1, txt::locale("en")), "one");
    EXPECT_EQ(txt::spell_out(1, txt::locale("en-001")), "one");
    size_t before = txt::detail::spell::rules_cache().size();
    for (int r = 0; r < 1000; ++r) {
        char tag[8];
        std::snprintf(tag, sizeof tag, "en-%03d", r);
        EXPECT_EQ(txt::spell_out(1, txt::locale(string(tag))), "one") << tag;
    }
    for (const char* tag : {"en-AA", "en-ZZ", "en-Latn-US", "en-Latn-GB", "en-u-nu-latn", "en-u-ca-gregory"}) {
        EXPECT_EQ(txt::spell_out(1, txt::locale(string(tag))), "one") << tag;
    }
    EXPECT_EQ(txt::detail::spell::rules_cache().size(), before);
    EXPECT_LE(txt::detail::spell::rules_cache().size(), files);
    // ten locales through the eight remembered ones, round after round: each
    // answers with its own rules however the memo has wrapped
    const char* const tags[] = {"pl", "en", "de", "fr", "es", "it", "cs", "ru", "uk", "ja"};
    const char* const two[] = {"dwa", "two", "zwei", "deux", "dos", "due", "dva", "два", "два", "二"};
    for (int round = 0; round < 3; ++round) {
        for (size_t i = 0; i < std::size(tags); ++i) {
            EXPECT_EQ(text(txt::spell_out(2, txt::locale(string(tags[i])))), two[i]) << tags[i] << " round " << round;
        }
    }
    EXPECT_EQ(txt::spell_out(2, txt::locale("pl")), "dwa");
    EXPECT_EQ(txt::spell_out(2, txt::locale("de")), "zwei");
    EXPECT_EQ(txt::spell_out(2, txt::locale("xx")), "2");
}
