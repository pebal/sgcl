//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The word and line boundaries of Thai, Lao, Khmer, Burmese, Chinese and
// Japanese by dictionary (DESIGN 538, [27]). A program of its own: it
// includes the dictionaries, and tests_txt holds the rules of UAX #14 and
// #29 without them. The oracle is ICU 78 (tests/txt_dictionaries/
// segment_icu_tests.h), whose word lists the dictionaries are; the algorithm
// that picks the words is this library's own, so what is required of ICU's
// answers is agreement measured and held above a floor, and what is required
// of every answer is the invariants below.
#include <tests/common/memory_meter.h>
#include <tests/types.h>
#include <tests/txt_dictionaries/segment_icu_tests.h>

#include <sgcl/time/zone.h>
#include <sgcl/txt.h>
#include <sgcl/txt/dictionaries/all.h>
#include <sgcl/txt/message_format.h>

#include <set>
#include <string>
#include <vector>

namespace {
    std::vector<size_t> ends_of(const char* list) {
        std::vector<size_t> out;
        size_t v = 0;
        bool any = false;
        for (const char* p = list;; ++p) {
            if (*p >= '0' && *p <= '9') {
                v = v * 10 + size_t(*p - '0');
                any = true;
                continue;
            }
            if (any) {
                out.push_back(v);
            }
            v = 0;
            any = false;
            if (!*p) {
                break;
            }
        }
        return out;
    }

    template<class Range>
    std::vector<size_t> ends_of_range(const Range& r) {
        std::vector<size_t> out;
        for (auto it = r.begin(); it != r.end(); ++it) {
            out.push_back(it.pos() + it.size());
        }
        return out;
    }

    std::string joined(const string& text, const std::vector<size_t>& ends) {
        std::string out;
        size_t at = 0;
        for (size_t e : ends) {
            out += "[" + std::string(text.as_string_view().substr(at, e - at)) + "]";
            at = e;
        }
        return out;
    }

    // how the boundaries agree with ICU's: recall, the share of ICU's that are
    // ours too, and precision, the share of ours that are ICU's (a cut at
    // every cluster has every boundary of ICU's and fails the second)
    struct agreement {
        size_t common = 0, theirs = 0, ours = 0;

        void add(const std::vector<size_t>& a, const std::vector<size_t>& b) {
            std::set<size_t> x(a.begin(), a.end());
            for (size_t e : b) {
                common += x.count(e);
            }
            theirs += a.size();
            ours += b.size();
        }

        double share() const {
            return theirs ? double(common) / double(theirs) : 1.0;
        }

        double precision() const {
            return ours ? double(common) / double(ours) : 1.0;
        }
    };
}

namespace {
    const char* const Locales[] = {"th", "lo", "km", "my", "zh", "ja"};

    // the agreement of a cut of words and one of lines, per language, over
    // ICU's vectors
    template<class Words, class Lines>
    void measure(agreement (&words)[6], agreement (&lines)[6], Words cut_words, Lines cut_lines) {
        for (const auto& c : ucd::SegmentCases) {
            size_t k = 0;
            while (std::string_view(Locales[k]) != c.locale) {
                ++k;
            }
            string text(c.text);
            words[k].add(ends_of(c.words), cut_words(text));
            lines[k].add(ends_of(c.lines), cut_lines(text));
        }
    }

    // The floors: the first measurement (2026-10-17, ICU 78.3; printed by
    // WordsAndLinesAgainstICU) less one and a half points, so that a change
    // that loses agreement fails, either way: recall (fewer of ICU's
    // boundaries) or precision (more of ours that ICU has not). ICU picks its
    // words by other rules (its own heuristics past the dictionary), so the
    // shares are measures, not requirements of the standard.
    //                                 th      lo      km      my      zh      ja
    const double WordRecall[] =     {0.9035, 0.9404, 0.8922, 0.9233, 0.9850, 0.8426};
    const double WordPrecision[] =  {0.8615, 0.9054, 0.8458, 0.9653, 0.9850, 0.9789};
    const double LineRecall[] =     {0.9035, 0.9404, 0.8922, 0.9257, 0.9850, 0.8877};
    const double LinePrecision[] =  {0.8615, 0.9054, 0.8458, 0.9837, 0.9850, 0.9850};

    // the floors a language's words fail, 0 when they pass
    int failed_word_floors(const agreement& a, size_t k) {
        return int(a.share() < WordRecall[k]) + int(a.precision() < WordPrecision[k]);
    }
}

TEST(SegmentDictionary_Tests, WordsAndLinesAgainstICU) {
    agreement words[6], lines[6];
    measure(words, lines, [](const string& t) { return ends_of_range(txt::word_breaks(t)); },
            [](const string& t) { return ends_of_range(txt::line_breaks(t)); });
    for (size_t k = 0; k < 6; ++k) {
        std::printf("  %s: words recall %.4f precision %.4f, lines recall %.4f precision %.4f\n", Locales[k],
                    words[k].share(), words[k].precision(), lines[k].share(), lines[k].precision());
        EXPECT_EQ(failed_word_floors(words[k], k), 0) << Locales[k];
        EXPECT_GE(lines[k].share(), LineRecall[k]) << Locales[k];
        EXPECT_GE(lines[k].precision(), LinePrecision[k]) << Locales[k];
    }
}

// A cut with no dictionary — at every grapheme cluster, which is what the
// rules alone give a run of Thai — has every boundary of ICU's (recall 1)
// and fails the precision floor in every language
TEST(SegmentDictionary_Tests, ACutAtEveryClusterFailsTheFloors) {
    auto clusters = [](const string& t) {
        std::vector<size_t> out;
        for (auto it = txt::graphemes(t).begin(); it != txt::graphemes(t).end(); ++it) {
            out.push_back(it.pos() + it.size());
        }
        return out;
    };
    agreement words[6], lines[6];
    measure(words, lines, clusters, clusters);
    for (size_t k = 0; k < 6; ++k) {
        EXPECT_GE(words[k].share(), 0.99) << Locales[k];
        EXPECT_LT(words[k].precision(), WordPrecision[k]) << Locales[k];
        EXPECT_GT(failed_word_floors(words[k], k), 0) << Locales[k];
    }
}

TEST(SegmentDictionary_Tests, TheExamplesOfThePage) {
    auto words = [](const char* t) {
        string text(t);
        std::string out;
        for (auto w : txt::words(text)) {
            out += "[" + std::string(w.as_string_view()) + "]";
        }
        return out;
    };
    EXPECT_EQ(words("ภาษาไทยเป็นภาษาที่ไม่มีช่องว่าง"), "[ภาษา][ไทย][เป็น][ภาษา][ที่][ไม่มี][ช่อง][ว่าง]");
    EXPECT_EQ(words("我们是中国人，我们爱和平。"), "[我们][是][中国人][我们][爱][和平]");
    EXPECT_EQ(words("ພາສາລາວເປັນພາສາທີ່ສວຍງາມ"), "[ພາສາ][ລາວ][ເປັນ][ພາສາ][ທີ່][ສວຍງາມ]");
}

TEST(SegmentDictionary_Tests, TheInvariantsOfEveryCut) {
    const char* texts[] = {
        "", "ก", "ภาษาไทย abc ภาษา", "ๆ", "ไทยๆ", "ฯลฯ", "กกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกกก",
        "ภาษาไทย123ภาษา", "abcภาษา", "ภาษา‍ไทย", "เ", "่", "ก่", "東京都", "カタカナカタカナ", "ーー", "日本語のテキスト。",
        "中文和English混合", "ភាសាខ្មែរ", "မြန်မာ", "ລາວ", "ภาษาລາວ", "\xF0\xA0\x80\x80\xF0\xA0\x80\x81",
        "a\xE0\xB8", "\xE0\xB8\x81\xFF\xE0\xB8\x81",
    };
    for (const char* t : texts) {
        string text(t);
        for (int which = 0; which < 2; ++which) {
            auto ends = which ? ends_of_range(txt::line_breaks(text)) : ends_of_range(txt::word_breaks(text));
            size_t at = 0;
            for (size_t e : ends) {
                ASSERT_GT(e, at) << t;                                    // strictly forward
                // a cut falls between two clusters
                EXPECT_EQ(txt::grapheme_start(text, e), e) << t << " at " << e;
                at = e;
            }
            EXPECT_EQ(at, text.size()) << t;                              // to the end
        }
        // the words are segments of word_breaks
        std::set<size_t> segments;
        for (auto it = txt::word_breaks(text).begin(); it != txt::word_breaks(text).end(); ++it) {
            segments.insert(it.pos());
        }
        auto ws = txt::words(text);
        for (auto it = ws.begin(); it != ws.end(); ++it) {
            EXPECT_TRUE(segments.count(it.pos())) << t;
        }
    }
}

TEST(SegmentDictionary_Tests, AThaiRunBreaksIntoLinesAtItsWords) {
    string text("ภาษาไทยเป็นภาษาที่ไม่มีช่องว่าง");
    auto lines = ends_of_range(txt::line_breaks(text));
    EXPECT_EQ(lines, ends_of_range(txt::word_breaks(text))) << joined(text, lines);
    for (auto& line : txt::wrap(text, 12)) {
        EXPECT_LE(txt::columns(line), 12u) << std::string(line.as_string_view());
    }
    // a space before a Thai run is a break as it always was, and a Latin
    // word after one
    string mixed("abc ภาษาไทย def");
    auto m = ends_of_range(txt::line_breaks(mixed));
    EXPECT_EQ(joined(mixed, m), "[abc ][ภาษา][ไทย ][def]");
    // Chinese lines are not the dictionary's: UAX #14 breaks between ideographs
    string zh("我们是中国人");
    EXPECT_EQ(ends_of_range(txt::line_breaks(zh)).size(), 6u);
}

TEST(SegmentDictionary_Tests, ThaiRepetitionAndAbbreviationMarks) {
    string text("ไทยๆ");
    auto ends = ends_of_range(txt::word_breaks(text));
    ASSERT_EQ(ends.size(), 1u) << joined(text, ends);
}

TEST(SegmentDictionary_Tests, KatakanaNoWordHoldsIsOneWord) {
    string text("ズゴゴゴゴン");
    auto ends = ends_of_range(txt::word_breaks(text));
    EXPECT_EQ(ends.size(), 1u) << joined(text, ends);
}

TEST(SegmentDictionary_Tests, EveryDictionaryIsInTheProgram) {
    for (auto s : {txt::script::thai, txt::script::lao, txt::script::khmer, txt::script::myanmar, txt::script::han,
                   txt::script::hiragana, txt::script::katakana}) {
        EXPECT_TRUE(txt::has_dictionary(s));
    }
    EXPECT_FALSE(txt::has_dictionary(txt::script::latin));
    EXPECT_FALSE(txt::has_dictionary(txt::script::hangul));
    EXPECT_FALSE(txt::has_dictionary(txt::script::unknown));
}

TEST(SegmentDictionary_Tests, ALongRunIsCutInWindows) {
    // a run of Thai longer than one window of the dynamic programming: the
    // words of the text repeated cut it the same way each time
    std::string one = "ภาษาไทยเป็นภาษาที่ไม่มีช่องว่าง";
    std::string many;
    for (int i = 0; i < 20; ++i) {
        many += one;
    }
    string text(many);
    auto ends = ends_of_range(txt::word_breaks(text));
    EXPECT_EQ(ends.size(), 8u * 20) << joined(text, ends);
}

// The cut reads a window of code points on the stack: walking the words of a
// text allocates nothing however long the text (measured 0 bytes; 1 is the
// least bound the meter takes)
TEST(SegmentDictionary_Tests, AWalkOverTheWordsAllocatesNothing) {
    auto gen = [](size_t n) {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += i % 3 == 0 ? "ภาษาไทย" : i % 3 == 1 ? "中文的文本" : "日本語のテキスト";
        }
        return string(s);
    };
    auto f = [](const string& text) {
        size_t n = 0;
        for (auto it = txt::word_breaks(text).begin(); it != txt::word_breaks(text).end(); ++it) {
            ++n;
        }
        for (auto it = txt::line_breaks(text).begin(); it != txt::line_breaks(text).end(); ++it) {
            ++n;
        }
        return n;
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 1, .allocated_per_unit = 1});
}

//------------------------------------------------------------------------------
// The optional headers this program does not include (sgcl/txt/encodings/,
// sgcl/txt/collation/, sgcl/time/message_dates.h, sgcl/time/tzdata.h): what
// the library does without them, whether it is static or shared (DESIGN 931:
// the shared library loaded every optional unit and ran its registration)
//------------------------------------------------------------------------------
TEST(TxtWithoutTheirHeaders_Tests, AMultiByteEncodingWithoutItsTables) {
    using txt::encoding;
    for (auto e : {encoding::shift_jis, encoding::euc_jp, encoding::iso_2022_jp, encoding::gbk, encoding::gb18030,
                   encoding::big5, encoding::euc_kr}) {
        EXPECT_FALSE(txt::has_tables(e)) << txt::name_of(e);
        EXPECT_FALSE(txt::encoding_from_name(string(txt::name_of(e))).has_value()) << txt::name_of(e);
    }
    EXPECT_TRUE(txt::has_tables(encoding::utf8));
    EXPECT_TRUE(txt::has_tables(encoding::windows1252));
    EXPECT_TRUE(txt::encoding_from_name(string("utf-8")).has_value());
    // ASCII and U+FFFD a byte above 0x7F; '?' a character outside ASCII
    vector<byte> sjis;
    for (int b : {0x82, 0xA0, int('a')}) {
        sjis.push_back(byte(b));
    }
    EXPECT_EQ(txt::decode(sjis, encoding::shift_jis), "\xEF\xBF\xBD\xEF\xBF\xBD" "a");
    auto strict = txt::decode(sjis, encoding::shift_jis, txt::strict);
    ASSERT_FALSE(strict.has_value());
    EXPECT_EQ(strict.error().offset(), 0u);
    auto encoded = txt::encode("aあb", encoding::gb18030);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(encoded.data()), encoded.size()), "a?b");
    txt::decoder d(encoding::big5);
    EXPECT_EQ(d.decode(sjis), "\xEF\xBF\xBD\xEF\xBF\xBD" "a");
    EXPECT_EQ(d.finish(), "");
    EXPECT_FALSE(txt::decode(sjis, string("shift_jis")).has_value());
}

TEST(TxtWithoutTheirHeaders_Tests, ACollatorWithoutTheCjkHeadersIsTheRoot) {
    for (auto* tag : {"zh", "zh-Hant", "zh-u-co-stroke", "ja", "ko", "ja-u-co-unihan"}) {
        txt::collator c{string(tag)};
        EXPECT_FALSE(c.tailored()) << tag;
        EXPECT_EQ(c.type(), txt::collation_type::standard) << tag;
        EXPECT_EQ(c.compare("中", "一"), txt::collator().compare("中", "一")) << tag;
    }
    // the module's own tailorings stand as they did
    EXPECT_TRUE(txt::collator(string("pl")).tailored());
    EXPECT_EQ(txt::collator(string("pl")).type(), txt::collation_type::standard);
}

TEST(TxtWithoutTheirHeaders_Tests, AMessageDateWithoutTimesHeaderIsTheValuesText) {
    // sgcl/time/message_dates.h not included: no hooks, and a date or time
    // argument is written as the value's text (its page; with the header
    // tests_txt's MessageFormat_Tests.Dates writes "1 stycznia 1970")
    EXPECT_EQ(txt::detail::message_dates().load(), nullptr);
    auto long_date = txt::format_message(string("{d, date, long}"), txt::locale(string("pl")), txt::object{{"d", 0}});
    ASSERT_TRUE(long_date.has_value());
    EXPECT_EQ(*long_date, "0");
    auto skeleton = txt::format_message(string("{d, date, ::yMMMd} {d, time, short}"), txt::locale(string("en")),
                                        txt::object{{"d", 1700000000000ll}});
    ASSERT_TRUE(skeleton.has_value());
    EXPECT_EQ(*skeleton, "1700000000000 1700000000000");
}

TEST(TxtWithoutTheirHeaders_Tests, NoTzDatabaseWithoutItsHeader) {
    // sgcl/time/tzdata.h not included: no database built into the program
    EXPECT_EQ(time::detail::embedded_zones().load(), nullptr);
}
