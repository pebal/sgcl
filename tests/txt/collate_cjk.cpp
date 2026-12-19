//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::collate since the root became CLDR's (DESIGN 538): the order of
// scripts a language asks for ([reorder]), the tailorings of a script or a
// region (sr-Latn, fr-CA), and the collations of Chinese, Japanese and Korean
// in the optional headers of sgcl/txt/collation/. The oracle is ICU 78
// (tests/txt/collate_icu_tests.h); the conformance file of the root is
// CLDR's, shifted as well as counted.
#include <tests/types.h>
#include <tests/txt/collate_icu_tests.h>
#include <tests/txt/collate_tests.h>

#include <sgcl/txt/collation/all.h>

#include <set>
#include <string>

namespace {
    string text_of(const char* line) {
        std::string out;
        char buf[utf8::max_width];
        uint32_t c = 0;
        bool any = false;
        for (const char* p = line;; ++p) {
            char x = *p;
            if ((x >= '0' && x <= '9') || (x >= 'A' && x <= 'F')) {
                c = c * 16 + uint32_t(x <= '9' ? x - '0' : x - 'A' + 10);
                any = true;
                continue;
            }
            if (any) {
                out.append(buf, utf8::encode(char32_t(c), buf));
            }
            c = 0;
            any = false;
            if (!x) {
                break;
            }
        }
        return string(out.data(), out.size());
    }

    int sign(int d) {
        return d < 0 ? -1 : d > 0 ? 1 : 0;
    }

    int by_bytes(const vector<byte>& a, const vector<byte>& b) {
        size_t n = a.size() < b.size() ? a.size() : b.size();
        for (size_t i = 0; i < n; ++i) {
            if (a[i] != b[i]) {
                return a[i] < b[i] ? -1 : 1;
            }
        }
        return a.size() == b.size() ? 0 : (a.size() < b.size() ? -1 : 1);
    }

    int by_key(const txt::collator& c, const string& a, const string& b) {
        return by_bytes(c.key(a), c.key(b));
    }

    // Where CLDR 46 (these tables) and ICU 78's data (CLDR 48) disagree, by
    // name: locale, then the two texts ICU puts in this order. Each one
    // checked on 2026-10-17 to be a change of CLDR's data, not of the
    // algorithm:
    //  - zh (pinyin, stroke, zhuyin; zh-Hant is stroke): 308 neighbours, rare
    //    ideographs (extensions A and B among them) that this module puts in
    //    the order of CLDR 46's own rules (the generator's ranks), every one
    //    of them, where CLDR 48 moved them
    //  - dz: CLDR 46's collation of Dzongkha is draft="unconfirmed", which
    //    ICU's data does not carry: ICU sorts dz by its root (no [reorder
    //    Tibt], none of the rules); this module keeps the rules
    const std::set<std::string> IcuDifferences = {
        "dz ກ ཀ", "dz ཁ དཀ", "dz མཁ རྐ", "dz སྐ ྈྐ", "zh 玆 𠂢", "zh 𠇷 𠋶", "zh 𠋶 𠍃", "zh 𠘻 㔓", "zh 㔓 㔶", "zh 𪠟 𠯔",
        "zh 𠱐 㖿", "zh 㖿 𡍦", "zh 𰊈 𡣁", "zh 𡣁 𡦊", "zh 𡦊 𡨩", "zh 𡪳 𡮎", "zh 𰎔 㠔", "zh 𡾮 𰏓", "zh 𰏓 𢂆", "zh 𢆂 𢏞", "zh 𢏞 㣒",
        "zh 㥴 𢞗", "zh 𢞗 㧅", "zh 𢫬 𢬀", "zh 𰓟 ⺜", "zh ⺜ 㫳", "zh 㮁 𣓝", "zh 𣖭 𣛽", "zh 𣛽 𣜨", "zh 𣜨 𣧈", "zh 𣪁 𣯤", "zh 㲱 𣵻",
        "zh 㶆 𤛙", "zh 𤠋 𤠝", "zh 𤮰 𮴿", "zh 㾨 㿒", "zh 㿒 㿬", "zh 𥁇 𥇌", "zh 𥌁 𥎔", "zh 𪿊 䂗", "zh 䂗 𥖞", "zh 𥖞 𥞍", "zh 䅇 𥢮",
        "zh 䇥 𱸜", "zh 𥾓 𥿪", "zh 𬘰 䍕", "zh 𦖸 䏩", "zh 䏩 𦪭", "zh 䔂 𦸏", "zh 𦸏 𧉇", "zh 𬠐 䗲", "zh 𧔂 䘊", "zh 𬣦 𧨲", "zh 𧪢 𧬱",
        "zh 𧬱 𧭣", "zh 𲂻 𰷪", "zh 𰷪 𧹣", "zh 𰹷 䡚", "zh 𬨈 𰺐", "zh 𰺐 𨒀", "zh 𨓬 𨘮", "zh 𨠭 𰾢", "zh 𰾢 𨬕", "zh 䥳 𨳁", "zh 𨳗 𰿬",
        "zh 𨵎 𨵗", "zh 𨺮 𨼫", "zh 𨼫 䨅", "zh 𩂢 𩇣", "zh 𩇣 𫖑", "zh 𫖖 𬱗", "zh 𱂢 𩕤", "zh 𩘒 䬞", "zh 䬞 𩞨", "zh 𬳓 𩪁", "zh 䯶 𩱦",
        "zh 𲍉 𱇞", "zh 𱇞 𩹾", "zh 𩹾 𩺼", "zh 𪋉 䵋", "zh 𪗷 𪘆", "zh 𪘆 䶟", "zh-u-co-stroke 𨰝 𱍓", "zh-u-co-stroke 𰁅 𬽥",
        "zh-u-co-stroke 𠒸 𭀽", "zh-u-co-stroke 𪞊 𠗇", "zh-u-co-stroke 𰄆 𭃫", "zh-u-co-stroke 𭃫 𠨓", "zh-u-co-stroke 𱑙 𠳎",
        "zh-u-co-stroke 㘋 𫭡", "zh-u-co-stroke 㙿 𡗙", "zh-u-co-stroke 𡗙 𫰆", "zh-u-co-stroke 𡤮 𡥅", "zh-u-co-stroke 𡦒 𡧽",
        "zh-u-co-stroke 𪧭 𡳑", "zh-u-co-stroke 𡳑 𡴇", "zh-u-co-stroke 㠞 𡿾", "zh-u-co-stroke 𡿾 𰏘", "zh-u-co-stroke 𢆤 𢍁",
        "zh-u-co-stroke 𭜂 𢗆", "zh-u-co-stroke 𢠬 𪭸", "zh-u-co-stroke 𭣑 𫿖", "zh-u-co-stroke 𣀓 𪯠", "zh-u-co-stroke 𫿴 𭥟",
        "zh-u-co-stroke 𪱅 𣒠", "zh-u-co-stroke 𣠻 𣢹", "zh-u-co-stroke 㰺 𣬫", "zh-u-co-stroke 𪵢 𣲢", "zh-u-co-stroke 𣽹 𱪭",
        "zh-u-co-stroke 𤐗 𤔉", "zh-u-co-stroke 𤗇 𤘈", "zh-u-co-stroke 𤠹 𬍭", "zh-u-co-stroke 𭺔 𤬭", "zh-u-co-stroke 𤯋 𤱘",
        "zh-u-co-stroke 𤴎 𭼌", "zh-u-co-stroke 𤻿 𭾆", "zh-u-co-stroke 𭾆 𥃰", "zh-u-co-stroke 𥏸 𪿚", "zh-u-co-stroke 𮁍 𥚢",
        "zh-u-co-stroke 𮂜 䆗", "zh-u-co-stroke 𥪧 䇡", "zh-u-co-stroke 𬕵 𫃑", "zh-u-co-stroke 𥾀 𬘪", "zh-u-co-stroke 𫄍 𫅃",
        "zh-u-co-stroke 𦏢 𦐯", "zh-u-co-stroke 𦖹 𦛑", "zh-u-co-stroke 𱼱 𦨂", "zh-u-co-stroke 𦨂 𦨸", "zh-u-co-stroke 𦩶 𦬡",
        "zh-u-co-stroke 𫈟 𮏓", "zh-u-co-stroke 𦾘 𮑨", "zh-u-co-stroke 𧄢 𧆜", "zh-u-co-stroke 𧓖 𧚘", "zh-u-co-stroke 𲀿 𰴌",
        "zh-u-co-stroke 𰴌 𧠛", "zh-u-co-stroke 𰴥 𲁤", "zh-u-co-stroke 𧮔 𧰄", "zh-u-co-stroke 𧰄 䝮", "zh-u-co-stroke 𮚜 𫎫",
        "zh-u-co-stroke 𫎫 𧺧", "zh-u-co-stroke 𧼑 䟰", "zh-u-co-stroke 𨅦 𨖵", "zh-u-co-stroke 𨘡 𰻶", "zh-u-co-stroke 𨣵 䤝",
        "zh-u-co-stroke 𨬋 𮸢", "zh-u-co-stroke 𨯘 𨲄", "zh-u-co-stroke 𨶭 𱀁", "zh-u-co-stroke 𩃱 𲊥", "zh-u-co-stroke 䬘 𩜝",
        "zh-u-co-stroke 𩟭 𩡚", "zh-u-co-stroke 𩡚 𩢠", "zh-u-co-stroke 𩦏 𩬌", "zh-u-co-stroke 𲌫 𱇐", "zh-u-co-stroke 𩻾 𱈓",
        "zh-u-co-stroke 𱈓 𩾹", "zh-u-co-stroke 𪄥 𱊧", "zh-u-co-stroke 𱊧 𢉖", "zh-u-co-stroke 𱋁 𮭽", "zh-u-co-stroke 𮭽 𫜜",
        "zh-u-co-stroke 𪖇 𱌡", "zh-u-co-stroke 𪚍 𮯛", "zh-Hant 𨰝 𱍓", "zh-Hant 𰁅 𬽥", "zh-Hant 𠒸 𭀽", "zh-Hant 𪞊 𠗇",
        "zh-Hant 𰄆 𭃫", "zh-Hant 𭃫 𠨓", "zh-Hant 𱑙 𠳎", "zh-Hant 㘋 𫭡", "zh-Hant 㙿 𡗙", "zh-Hant 𡗙 𫰆", "zh-Hant 𡤮 𡥅",
        "zh-Hant 𡦒 𡧽", "zh-Hant 𪧭 𡳑", "zh-Hant 𡳑 𡴇", "zh-Hant 㠞 𡿾", "zh-Hant 𡿾 𰏘", "zh-Hant 𢆤 𢍁", "zh-Hant 𭜂 𢗆",
        "zh-Hant 𢠬 𪭸", "zh-Hant 𭣑 𫿖", "zh-Hant 𣀓 𪯠", "zh-Hant 𫿴 𭥟", "zh-Hant 𪱅 𣒠", "zh-Hant 𣠻 𣢹", "zh-Hant 㰺 𣬫",
        "zh-Hant 𪵢 𣲢", "zh-Hant 𣽹 𱪭", "zh-Hant 𤐗 𤔉", "zh-Hant 𤗇 𤘈", "zh-Hant 𤠹 𬍭", "zh-Hant 𭺔 𤬭", "zh-Hant 𤯋 𤱘",
        "zh-Hant 𤴎 𭼌", "zh-Hant 𤻿 𭾆", "zh-Hant 𭾆 𥃰", "zh-Hant 𥏸 𪿚", "zh-Hant 𮁍 𥚢", "zh-Hant 𮂜 䆗", "zh-Hant 𥪧 䇡",
        "zh-Hant 𬕵 𫃑", "zh-Hant 𥾀 𬘪", "zh-Hant 𫄍 𫅃", "zh-Hant 𦏢 𦐯", "zh-Hant 𦖹 𦛑", "zh-Hant 𱼱 𦨂", "zh-Hant 𦨂 𦨸",
        "zh-Hant 𦩶 𦬡", "zh-Hant 𫈟 𮏓", "zh-Hant 𦾘 𮑨", "zh-Hant 𧄢 𧆜", "zh-Hant 𧓖 𧚘", "zh-Hant 𲀿 𰴌", "zh-Hant 𰴌 𧠛",
        "zh-Hant 𰴥 𲁤", "zh-Hant 𧮔 𧰄", "zh-Hant 𧰄 䝮", "zh-Hant 𮚜 𫎫", "zh-Hant 𫎫 𧺧", "zh-Hant 𧼑 䟰", "zh-Hant 𨅦 𨖵",
        "zh-Hant 𨘡 𰻶", "zh-Hant 𨣵 䤝", "zh-Hant 𨬋 𮸢", "zh-Hant 𨯘 𨲄", "zh-Hant 𨶭 𱀁", "zh-Hant 𩃱 𲊥", "zh-Hant 䬘 𩜝",
        "zh-Hant 𩟭 𩡚", "zh-Hant 𩡚 𩢠", "zh-Hant 𩦏 𩬌", "zh-Hant 𲌫 𱇐", "zh-Hant 𩻾 𱈓", "zh-Hant 𱈓 𩾹", "zh-Hant 𪄥 𱊧",
        "zh-Hant 𱊧 𢉖", "zh-Hant 𱋁 𮭽", "zh-Hant 𮭽 𫜜", "zh-Hant 𪖇 𱌡", "zh-Hant 𪚍 𮯛", "zh-u-co-zhuyin 遹 㑊",
        "zh-u-co-zhuyin 㑊 㒃", "zh-u-co-zhuyin 㒃 𠗝", "zh-u-co-zhuyin 𠗝 𠘞", "zh-u-co-zhuyin 𠦏 𠫓", "zh-u-co-zhuyin 㗰 𡉐",
        "zh-u-co-zhuyin 㙘 㙣", "zh-u-co-zhuyin 㙣 𡚗", "zh-u-co-zhuyin 𡪙 𡮙", "zh-u-co-zhuyin 𡯨 𡳭", "zh-u-co-zhuyin 𡳭 𡴆",
        "zh-u-co-zhuyin 𡵉 㟄", "zh-u-co-zhuyin 㟱 𡺫", "zh-u-co-zhuyin 𡺫 𢄏", "zh-u-co-zhuyin 㡯 𢈹", "zh-u-co-zhuyin 㢬 𢐾",
        "zh-u-co-zhuyin 㣽 㥁", "zh-u-co-zhuyin 𢜥 𢦟", "zh-u-co-zhuyin 𢧳 𢪋", "zh-u-co-zhuyin 𣖿 㯛", "zh-u-co-zhuyin 𣜽 𣧜",
        "zh-u-co-zhuyin 㲝 㳶", "zh-u-co-zhuyin 㳶 𣽨", "zh-u-co-zhuyin 㶤 𤓤", "zh-u-co-zhuyin 𤓤 𤘌", "zh-u-co-zhuyin 𤘌 𤘦",
        "zh-u-co-zhuyin 㹉 𤜂", "zh-u-co-zhuyin 𤜂 𤬠", "zh-u-co-zhuyin 𤬠 𤵹", "zh-u-co-zhuyin 𤵹 𤷒", "zh-u-co-zhuyin 𤷤 𤷦",
        "zh-u-co-zhuyin 𤸴 𤻶", "zh-u-co-zhuyin 𥅪 𥈈", "zh-u-co-zhuyin 𥋛 𥌃", "zh-u-co-zhuyin 𥌃 䂶", "zh-u-co-zhuyin 𥓑 𥘁",
        "zh-u-co-zhuyin 𥧚 𥫝", "zh-u-co-zhuyin 𥫝 𥳱", "zh-u-co-zhuyin 𥳱 䉮", "zh-u-co-zhuyin 䉱 𥸢", "zh-u-co-zhuyin 𥸢 䊽",
        "zh-u-co-zhuyin 䋈 𦈋", "zh-u-co-zhuyin 𦈋 䌓", "zh-u-co-zhuyin 𦍹 𦒴", "zh-u-co-zhuyin 𦚏 䏺", "zh-u-co-zhuyin 𦡨 𦨰",
        "zh-u-co-zhuyin 𦨰 𦳟", "zh-u-co-zhuyin 𦳟 𦼎", "zh-u-co-zhuyin 𧀲 𧂡", "zh-u-co-zhuyin 𧃑 𧒂", "zh-u-co-zhuyin 䘩 𧝗",
        "zh-u-co-zhuyin 𧠆 𧢵", "zh-u-co-zhuyin 𧢵 𧮡", "zh-u-co-zhuyin 𧯥 𧯲", "zh-u-co-zhuyin 𧱪 𧻲", "zh-u-co-zhuyin 𧽻 𨇁",
        "zh-u-co-zhuyin 䢕 𨒲", "zh-u-co-zhuyin 䢵 𨞌", "zh-u-co-zhuyin 䧹 𩀞", "zh-u-co-zhuyin 𩀞 𩂄", "zh-u-co-zhuyin 𩊇 𩒾",
        "zh-u-co-zhuyin 𩒾 𩖄", "zh-u-co-zhuyin 𩖄 𩖊", "zh-u-co-zhuyin 𩘒 𩙒", "zh-u-co-zhuyin 𩞩 䭴", "zh-u-co-zhuyin 䭴 𩧲",
        "zh-u-co-zhuyin 𩮑 𩴃", "zh-u-co-zhuyin 𫚕 䱠", "zh-u-co-zhuyin 𩸇 𩺱", "zh-u-co-zhuyin 𩺱 𩾗", "zh-u-co-zhuyin 𩾼 𪄱",
        "zh-u-co-zhuyin 𪊵 𪏺",
    };
}

TEST(CollateCjk_Tests, TheConformanceFileOfCLDRsRootShifted) {
    // CollationTest_CLDR_SHIFTED: the variable elements (spaces and
    // punctuation; no longer the symbols, CLDR's maxVariable) at the
    // fourth level
    txt::collator shifted({.strength = txt::strength::quaternary, .punctuation = txt::punctuation::shifted});
    size_t cases = 0, stumbles = 0;
    string previous;
    vector<byte> previous_key;
    for (auto* line : ucd::CollationShiftedCases) {
        string text = text_of(line);
        auto key = shifted.key(text);
        if (cases && (shifted.compare(previous, text) > 0 || by_bytes(previous_key, key) > 0)) {
            if (++stumbles <= 8) {
                ADD_FAILURE() << line << " sorts before the line above it";
            }
        }
        previous = text;
        previous_key = std::move(key);
        ++cases;
    }
    EXPECT_EQ(stumbles, 0u);
    EXPECT_GT(cases, 70000u);
}

TEST(CollateCjk_Tests, EveryScriptOrderAndCjkCollationAgainstICU) {
    size_t lists = 0, pairs = 0, differences = 0;
    for (const auto& order : ucd::IcuOrders) {
        txt::collator collator{string(order.locale)};
        ASSERT_TRUE(collator.tailored()) << order.locale;
        for (size_t i = 1; i < order.size; ++i) {
            string a(order.texts[i - 1]), b(order.texts[i]);
            int want = order.relations[i - 1] == '=' ? 0 : -1;
            int got = sign(collator.compare(a, b));
            if (got != want) {
                std::string id = std::string(order.locale) + " " + order.texts[i - 1] + " " + order.texts[i];
                if (!IcuDifferences.count(id)) {
                    if (++differences <= 20) {
                        ADD_FAILURE() << order.locale << ": " << a << (want ? " < " : " = ") << b << " in ICU, "
                                      << got << " here";
                    }
                }
            }
            EXPECT_EQ(by_key(collator, a, b), got) << order.locale << ": " << a << " against " << b;
            ++pairs;
        }
        ++lists;
    }
    EXPECT_EQ(differences, 0u);
    EXPECT_EQ(lists, std::size(ucd::IcuOrders));
    EXPECT_GT(pairs, 4000u);
}

TEST(CollateCjk_Tests, ALanguageMovesWholeScripts) {
    auto sorted = [](const char* tag, std::vector<const char*> words) {
        txt::collator c{string(tag)};
        std::sort(words.begin(), words.end(), [&](const char* a, const char* b) {
            return c(string(a), string(b));
        });
        std::string out;
        for (auto* w : words) {
            out += (out.empty() ? "" : " ") + std::string(w);
        }
        return out;
    };
    std::vector<const char*> names = {"Zoe", "Борис", "Adam", "Яна", "Ольга"};
    EXPECT_EQ(sorted("en", names), "Adam Zoe Борис Ольга Яна");
    EXPECT_EQ(sorted("uk", names), "Борис Ольга Яна Adam Zoe");
    EXPECT_EQ(sorted("ru", names), "Борис Ольга Яна Adam Zoe");
    EXPECT_EQ(sorted("sr", names), "Борис Ольга Яна Adam Zoe");
    EXPECT_EQ(sorted("sr-Latn", names), "Adam Zoe Борис Ольга Яна");   // hr: Latin, then Cyrillic
    std::vector<const char*> indic = {"राम", "Zoe", "অমিত", "Adam", "सीता"};
    EXPECT_EQ(sorted("hi", indic), "राम सीता অমিত Adam Zoe");
    EXPECT_EQ(sorted("bn", indic), "অমিত राम सीता Adam Zoe");
    // the special groups stay in front of what a language moves
    EXPECT_EQ(sorted("uk", {"я", "1", "!", "a", "+"}), "! + 1 я a");
    // and a language that asks for nothing keeps the root's order of scripts
    EXPECT_EQ(sorted("pl", names), "Adam Zoe Борис Ольга Яна");
}

TEST(CollateCjk_Tests, TheLanguagesWhoseOnlyRuleIsAnOrderOfScripts) {
    for (const char* tag : {"ru", "bg", "sr", "el", "he", "ka", "am", "chr", "lo", "mn", "ne"}) {
        txt::collator c{string(tag)};
        EXPECT_TRUE(c.tailored()) << tag;
    }
    // Greek before Latin for Greek
    txt::collator el{string("el")};
    EXPECT_LT(el.compare("ω", "a"), 0);
    EXPECT_GT(txt::collator().compare("ω", "a"), 0);
}

TEST(CollateCjk_Tests, PunctuationShiftedNoLongerShiftsSymbols) {
    txt::collator shifted({.punctuation = txt::punctuation::shifted});
    EXPECT_TRUE(shifted.equal("re-sume", "resume"));
    EXPECT_TRUE(shifted.equal("de luxe", "deluxe"));
    EXPECT_FALSE(shifted.equal("a+b", "ab"));
    EXPECT_FALSE(shifted.equal("a©b", "ab"));
    EXPECT_FALSE(shifted.equal("5€", "5"));
    // and a symbol weighs at the first level, before the digits
    EXPECT_LT(shifted.compare("+", "1"), 0);
}

TEST(CollateCjk_Tests, TheLowestAndTheHighestLetters) {
    // CLDR's root: U+FFFE before every letter and digit, U+FFFF after
    // everything but the unassigned
    txt::collator root;
    EXPECT_LT(root.compare("\xEF\xBF\xBE", "!"), 0);
    EXPECT_LT(root.compare("\xEF\xBF\xBE", "a"), 0);
    EXPECT_GT(root.compare("\xEF\xBF\xBF", "中"), 0);
    EXPECT_GT(root.compare("\xEF\xBF\xBF", "z"), 0);
    // U+FFFE is no punctuation: shifted, it still weighs
    txt::collator shifted({.punctuation = txt::punctuation::shifted});
    EXPECT_FALSE(shifted.equal("a\xEF\xBF\xBE" "b", "ab"));
}

TEST(CollateCjk_Tests, ALocaleOfAScriptOrARegion) {
    EXPECT_EQ(txt::collator{string("sr-Latn-RS")}.where().to_string(), "sr-Latn");
    EXPECT_EQ(txt::collator{string("sr-RS")}.where().to_string(), "sr");
    EXPECT_EQ(txt::collator{string("pl-PL")}.where().to_string(), "pl");
    EXPECT_TRUE(txt::collator{string("fr-CA")}.backwards());
    EXPECT_FALSE(txt::collator{string("fr")}.backwards());
    EXPECT_FALSE(txt::collator{string("fr-FR")}.backwards());
    EXPECT_TRUE(txt::collator{string("kk-Arab")}.tailored());
    EXPECT_TRUE(txt::collator{string("fa-AF")}.tailored());
    // a script the language is not usually written in is not the language
    EXPECT_FALSE(txt::collator{string("pa-Arab")}.tailored());
    EXPECT_TRUE(txt::collator{string("pa")}.tailored());
    // a collator of zh-CN is one of zh, and equal to it
    EXPECT_EQ(txt::collator{string("zh-CN")}, txt::collator{string("zh")});
}

TEST(CollateCjk_Tests, TheTypeOfACollation) {
    using txt::collation_type;
    EXPECT_EQ(txt::collator{string("zh")}.type(), collation_type::pinyin);
    EXPECT_EQ(txt::collator{string("zh-Hans")}.type(), collation_type::pinyin);
    EXPECT_EQ(txt::collator{string("zh-SG")}.type(), collation_type::pinyin);
    EXPECT_EQ(txt::collator{string("zh-TW")}.type(), collation_type::stroke);
    EXPECT_EQ(txt::collator{string("zh-HK")}.type(), collation_type::stroke);
    EXPECT_EQ(txt::collator{string("zh-Hant")}.type(), collation_type::stroke);
    EXPECT_EQ(txt::collator{string("zh-u-co-zhuyin")}.type(), collation_type::zhuyin);
    EXPECT_EQ(txt::collator{string("zh-TW-u-co-pinyin")}.type(), collation_type::pinyin);
    EXPECT_EQ(txt::collator{string("zh-u-co-standard")}.type(), collation_type::pinyin);
    EXPECT_EQ(txt::collator{string("ja")}.type(), collation_type::standard);
    EXPECT_EQ(txt::collator{string("ja-u-co-unihan")}.type(), collation_type::unihan);
    EXPECT_EQ(txt::collator{string("ko-KR-u-co-unihan")}.type(), collation_type::unihan);
    // a type the language does not have: its default
    EXPECT_EQ(txt::collator{string("ja-u-co-stroke")}.type(), collation_type::standard);
    EXPECT_EQ(txt::collator{string("pl-u-co-pinyin")}.type(), collation_type::standard);
    // the options' type over the tag's
    txt::collator::options how{.type = collation_type::stroke};
    EXPECT_EQ((txt::collator{string("zh-u-co-zhuyin"), how}.type()), collation_type::stroke);
    EXPECT_EQ((txt::collator{txt::locale(string("zh")), how}.type()), collation_type::stroke);
    // the root has no type but standard
    EXPECT_EQ(txt::collator().type(), collation_type::standard);
    EXPECT_EQ(txt::collator(txt::collator::options{.type = collation_type::stroke}).type(),
              collation_type::standard);
}

TEST(CollateCjk_Tests, TheKeywordOfATag) {
    using txt::collation_type;
    auto type = [](const char* tag) { return txt::collator{string(tag)}.type(); };
    EXPECT_EQ(type("zh-u-ca-chinese-co-stroke"), collation_type::stroke);   // another key first
    EXPECT_EQ(type("zh-u-co-stroke-kn"), collation_type::stroke);
    EXPECT_EQ(type("ZH-U-CO-STROKE"), collation_type::stroke);
    EXPECT_EQ(type("zh_u_co_stroke"), collation_type::stroke);
    EXPECT_EQ(type("zh-u-co"), collation_type::pinyin);                    // a key without its type
    EXPECT_EQ(type("zh-x-co-stroke"), collation_type::pinyin);             // private use is not -u-
    EXPECT_EQ(type("zh-u-kn-co-zhuyin"), collation_type::zhuyin);
    EXPECT_EQ(type("zh-u-co-strokes"), collation_type::pinyin);            // no such type
    EXPECT_EQ(type("zh-u-co-strokestrokestroke"), collation_type::pinyin);
    EXPECT_EQ(type("zh-u-"), collation_type::pinyin);
    EXPECT_EQ(type(""), collation_type::standard);
}

TEST(CollateCjk_Tests, ChineseByReadingByStrokesByZhuyin) {
    auto order = [](const char* tag) {
        std::vector<const char*> names = {"张伟", "王芳", "李娜", "刘洋", "陈静", "Anna"};
        txt::collator c{string(tag)};
        std::sort(names.begin(), names.end(), [&](const char* a, const char* b) { return c(string(a), string(b)); });
        std::string out;
        for (auto* n : names) {
            out += (out.empty() ? "" : " ") + std::string(n);
        }
        return out;
    };
    EXPECT_EQ(order("en"), "Anna 刘洋 张伟 李娜 王芳 陈静");
    EXPECT_EQ(order("zh"), "陈静 李娜 刘洋 王芳 张伟 Anna");
    EXPECT_EQ(order("zh-TW"), "王芳 刘洋 张伟 李娜 陈静 Anna");
    EXPECT_EQ(order("zh-u-co-zhuyin"), "李娜 刘洋 张伟 陈静 王芳 Anna");
    EXPECT_EQ(order("zh-u-co-unihan"), "刘洋 张伟 李娜 王芳 陈静 Anna");
    // pinyin's tones are accents of the Latin letters
    txt::collator zh{string("zh")};
    EXPECT_LT(zh.compare("mā", "má"), 0);
    EXPECT_LT(zh.compare("má", "mǎ"), 0);
    EXPECT_LT(zh.compare("mǎ", "mà"), 0);
    EXPECT_EQ(txt::collator(string("zh"), txt::strength::primary).compare("mā", "ma"), 0);
}

TEST(CollateCjk_Tests, AnIdeographOutsideTheOrderAndAtItsEdges) {
    txt::collator zh{string("zh")};
    // a compatibility ideograph is its unified one (U+F900 is U+8C48)
    EXPECT_EQ(txt::collator(string("zh"), txt::strength::primary).compare("\xEF\xA4\x80", "\xE8\xB1\x88"), 0);
    // an ideograph the order does not hold comes after every one it holds
    // (the unassigned code point U+2FFFF last of all)
    EXPECT_LT(zh.compare("一", "\xF0\xAF\xBF\xBF"), 0);
    // outside the Basic Multilingual Plane
    EXPECT_NE(zh.compare("\xF0\xA0\x80\x80", "一"), 0);
    // a Kangxi radical is no ideograph of the order
    EXPECT_NE(zh.compare("⼀", "一"), 0);
    // the ideographs come before the Latin letters in Chinese, after them in the root
    EXPECT_LT(zh.compare("一", "a"), 0);
    EXPECT_GT(txt::collator().compare("一", "a"), 0);
}

TEST(CollateCjk_Tests, JapaneseKanaAndTheLengthMark) {
    txt::collator ja{string("ja")};
    // the length mark weighs as the vowel it lengthens, a third level apart
    EXPECT_EQ(txt::collator(string("ja"), txt::strength::secondary).compare("かー", "かあ"), 0);
    EXPECT_NE(ja.compare("かー", "かあ"), 0);
    // hiragana and katakana: one text at the third level, two at the fourth
    EXPECT_EQ(ja.compare("かな", "カナ"), 0);
    txt::collator ja4{string("ja"), txt::strength::quaternary};
    EXPECT_LT(ja4.compare("かな", "カナ"), 0);
    EXPECT_EQ(ja4.compare("カナ", "ｶﾅ"), 0);
    // a quaternary key says the same
    EXPECT_LT(by_key(ja4, "かな", "カナ"), 0);
    // the length mark at the start of a text has no vowel to lengthen
    EXPECT_NE(ja.compare("ー", "あ"), 0);
    // Latin, then kana, then the ideographs
    EXPECT_LT(ja.compare("Sato", "さとう"), 0);
    EXPECT_LT(ja.compare("さとう", "佐藤"), 0);
    // the iteration marks repeat the kana before them
    EXPECT_EQ(txt::collator(string("ja"), txt::strength::secondary).compare("あゝ", "ああ"), 0);
    EXPECT_EQ(txt::collator(string("ja"), txt::strength::secondary).compare("きゞ", "きぎ"), 0);
    // a number between the kana and the mark: no context
    EXPECT_NE(ja.compare("か1ー", "か1あ"), 0);
}

TEST(CollateCjk_Tests, KoreanHanjaBesideTheirReading) {
    txt::collator ko{string("ko")};
    // 金 reads 김: after the syllable, a second level apart, before the next syllable
    EXPECT_LT(ko.compare("김", "金"), 0);
    EXPECT_LT(ko.compare("金", "나"), 0);
    EXPECT_EQ(txt::collator(string("ko"), txt::strength::primary).compare("김", "金"), 0);
    // Hangul before the ideographs that no reading holds, and before Latin
    EXPECT_LT(ko.compare("김", "Kim"), 0);
    // a compatibility ideograph is its unified one
    EXPECT_EQ(txt::collator(string("ko"), txt::strength::primary).compare("\xEF\xA4\x80", "\xE8\xB1\x88"), 0);
}

TEST(CollateCjk_Tests, AKeyIsTheComparisonInEveryNewOrder) {
    const char* texts[] = {
        "", "a", "A", "z", "Zoe", "Борис", "я", "ω", "ا", "क", "ক", "ก", "가", "金", "김", "中", "一", "あ", "ア",
        "かー", "かあ", "カー", "ｶﾅ", "かな", "カナ", "あゝ", "ああ", "mā", "ma", "ㄅ", "1", "10", "+", "!", " ",
        "re-sume", "resume", "a+b", "ab", "\xEF\xBF\xBE", "\xEF\xBF\xBF", "\xF0\xA0\x80\x80", "\xEF\xA4\x80",
    };
    const char* tags[] = {"uk", "hi", "el", "zh", "zh-TW", "zh-u-co-zhuyin", "zh-u-co-unihan", "ja", "ko",
                          "ko-u-co-unihan", "fr-CA", "sr-Latn"};
    size_t checked = 0;
    for (auto* tag : tags) {
        for (int bits = 0; bits < 32; ++bits) {
            txt::collator::options how;
            how.strength = txt::strength(bits & 3);
            how.punctuation = (bits & 4) ? txt::punctuation::shifted : txt::punctuation::counted;
            how.case_order = (bits & 8) ? txt::case_order::upper_first : txt::case_order::lower_first;
            how.numeric = (bits & 16) != 0;
            txt::collator collator{string(tag), how};
            for (size_t i = 0; i < std::size(texts); ++i) {
                for (size_t j = i + 1; j < std::size(texts); ++j) {
                    string a(texts[i]), b(texts[j]);
                    ASSERT_EQ(by_key(collator, a, b), sign(collator.compare(a, b)))
                        << tag << " bits " << bits << ": " << a << " against " << b;
                    ++checked;
                }
            }
        }
    }
    EXPECT_GT(checked, 300000u);
}

TEST(CollateCjk_Tests, ASearchIsNotMovedByTheOrderOfScripts) {
    txt::collator uk{string("uk"), txt::strength::primary};
    auto m = uk.find("Борис і Adam", "adam");
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(m->at, 14u);
    txt::collator zh{string("zh"), txt::strength::primary};
    auto n = zh.find("我们是中国人", "中国");
    ASSERT_TRUE(n.has_value());
    EXPECT_EQ(n->at, 9u);
    EXPECT_TRUE(txt::collator(string("ko"), txt::strength::primary).contains("김金나", "金"));
}
