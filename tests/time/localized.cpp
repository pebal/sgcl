//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Dates and times in a locale (localized.h): CLDR's pattern letters, the four
// styles, skeletons, intervals and the names of months and days. The oracle is
// ICU 78 through the vectors of tools/cldr_vectors.py (the cases where its
// CLDR 48 and the library's CLDR 46 agree); the rest is held here by hand from
// the XML of CLDR 46.
#include <tests/types.h>
#include <tests/time/cldr_answer.h>
#include <tests/time/cldr_date_vectors.h>

#include <algorithm>
#include <string>

namespace {
    std::string text(const char8_t* s) {
        return std::string(reinterpret_cast<const char*>(s));
    }

    txt::locale loc(const char* tag) {
        return txt::locale(string(tag));
    }

    time::zone warsaw() {
        return *time::zone::load(string("Europe/Warsaw"));
    }

    // 2026-09-24 14:05:09.250 in Warsaw (CEST, +02:00), a Thursday
    time::datetime when() {
        return time::date(2026, 9, 24).at(14, 5, 9, warsaw()) + duration(std::chrono::milliseconds(250));
    }
}

TEST(Localized_Tests, Vectors) {
    size_t bad = 0;
    for (const auto& v : DateVectors) {
        std::string q = text(v.question);
        std::string got = cldr_answer::date_answer(cldr_answer::fields(q));
        if (got != text(v.answer) && ++bad <= 20) {
            ADD_FAILURE() << q << "\n  got " << got << "\n  want " << text(v.answer);
        }
    }
    EXPECT_EQ(bad, 0u) << "of " << std::size(DateVectors);
}

TEST(Localized_Tests, Styles) {
    auto t = when();
    auto pl = loc("pl");
    EXPECT_EQ(t.format(pl), string("24 wrz 2026, 14:05"));
    EXPECT_EQ(t.format(pl, time::style::full, time::style::brief), string("czwartek, 24 wrze\xC5\x9Bnia 2026 14:05"));
    EXPECT_EQ(t.format(pl, time::style::brief, time::style::none), string("24.09.2026"));
    EXPECT_EQ(t.format(pl, time::style::none, time::style::medium), string("14:05:09"));
    EXPECT_EQ(t.format(pl, time::style::detailed, time::style::detailed),
              string("24 wrze\xC5\x9Bnia 2026 14:05:09 GMT+2"));   // the zone's name: a display name, GMT without one
    EXPECT_EQ(t.format(pl, time::style::none, time::style::none), string());
    EXPECT_EQ(t.format(loc("en"), time::style::full, time::style::brief),
              string("Thursday, September 24, 2026 at 2:05\xE2\x80\xAFPM"));
    EXPECT_EQ(t.format(loc("de"), time::style::medium, time::style::medium), string("24.09.2026, 14:05:09"));
    EXPECT_EQ(t.format(loc("ar-EG"), time::style::brief, time::style::none),
              string("\xD9\xA2\xD9\xA4\xE2\x80\x8F/\xD9\xA9\xE2\x80\x8F/\xD9\xA2\xD9\xA0\xD9\xA2\xD9\xA6"));
    EXPECT_EQ(t.format(txt::locale(), time::style::medium, time::style::brief), string("2026 M09 24 14:05"));   // root: CLDR's root names the months M01..M12
    // a date
    time::date d(2026, 9, 24);
    EXPECT_EQ(d.format(pl), string("24 wrz 2026"));
    EXPECT_EQ(d.format(pl, time::style::full), string("czwartek, 24 wrze\xC5\x9Bnia 2026"));
    EXPECT_EQ(d.format(pl, string("MMMMd")), string("24 wrze\xC5\x9Bnia"));
    EXPECT_EQ(time::date_format::from_pattern(pl, string("HH:mm")).format(d), string("00:00"));   // its midnight
}

TEST(Localized_Tests, Skeletons) {
    auto t = when();
    auto pl = loc("pl");
    EXPECT_EQ(t.format(pl, string("MMMd")), string("24 wrz"));
    EXPECT_EQ(t.format(pl, string("yMMMMd")), string("24 wrze\xC5\x9Bnia 2026"));
    EXPECT_EQ(t.format(pl, string("LLLL")), string("wrzesie\xC5\x84"));      // stand-alone
    EXPECT_EQ(t.format(pl, string("jm")), string("14:05"));
    EXPECT_EQ(t.format(loc("en"), string("jm")), string("2:05\xE2\x80\xAFPM"));
    EXPECT_EQ(t.format(loc("en"), string("yMMMdjm")), string("Sep 24, 2026, 2:05\xE2\x80\xAFPM"));
    EXPECT_EQ(t.format(loc("en"), string("Hmsv")), string("14:05:09 GMT+2"));
    EXPECT_EQ(t.format(loc("en"), string("jmsSSS")), string("2:05:09.250\xE2\x80\xAFPM"));
    EXPECT_EQ(time::date_format::from_skeleton(loc("en"), string("yMMMd")).pattern(), string("MMM d, y"));
    EXPECT_EQ(time::date_format::from_skeleton(loc("de"), string("yMMMMEEEEd")).pattern(), string("EEEE, d. MMMM y"));
    EXPECT_EQ(time::date_format::from_skeleton(loc("en"), string("")).pattern(), string(""));
    EXPECT_EQ(time::date_format::from_skeleton(loc("en"), string("?!")).pattern(), string(""));
    // the same fields in any order
    EXPECT_EQ(time::date_format::from_skeleton(loc("en"), string("dMMMy")).pattern(), string("MMM d, y"));
}

TEST(Localized_Tests, Patterns) {
    auto t = when();
    auto f = [&](const char* tag, const char* pattern) {
        return time::date_format::from_pattern(loc(tag), string(pattern)).format(t);
    };
    EXPECT_EQ(f("pl", "EEEE, d MMMM y"), string("czwartek, 24 wrze\xC5\x9Bnia 2026"));
    EXPECT_EQ(f("pl", "d LLLL"), string("24 wrzesie\xC5\x84"));
    EXPECT_EQ(f("en", "G GGGG GGGGG"), string("AD Anno Domini A"));
    EXPECT_EQ(f("en", "Q QQQ QQQQ"), string("3 Q3 3rd quarter"));
    EXPECT_EQ(f("en", "h:mm a"), string("2:05 PM"));   // the pattern's own space
    EXPECT_EQ(f("en", "K k"), string("2 14"));
    EXPECT_EQ(f("en", "B"), string("in the afternoon"));
    EXPECT_EQ(f("en", "S SS SSSSSS"), string("2 25 250000"));
    EXPECT_EQ(f("en", "Z ZZZZ ZZZZZ X XXX x O OOOO"), string("+0200 GMT+02:00 +02:00 +02 +02:00 +02 GMT+2 GMT+02:00"));
    EXPECT_EQ(f("en", "VV VVV"), string("Europe/Warsaw Warsaw"));
    EXPECT_EQ(f("en", "w W D F e c g"), string("39 4 267 4 5 5 2461308"));
    EXPECT_EQ(f("en", "'o''clock' h"), string("o'clock 2"));
    EXPECT_EQ(f("en", "''"), string("'"));
    EXPECT_EQ(f("en", "'unterminated"), string("unterminated"));
    EXPECT_EQ(f("en", "j R"), string("j R"));         // letters CLDR does not define here stand as they are
    EXPECT_EQ(f("en", ""), string(""));
    EXPECT_EQ(f("en", "yyyyyyyyy"), string("000002026"));
    // noon, and midnight held back as ICU holds it
    auto noon = time::date(2026, 9, 24).at(12, 0, warsaw());
    auto midnight = time::date(2026, 9, 24).at(0, 0, warsaw());
    EXPECT_EQ(time::date_format::from_pattern(loc("en"), string("h:mm b")).format(noon), string("12:00 noon"));
    EXPECT_EQ(time::date_format::from_pattern(loc("en"), string("h:mm b")).format(midnight), string("12:00 AM"));
    // the year before 1, the era and the year of the era; a negative offset
    auto ny = *time::zone::load(string("America/New_York"));
    auto winter = time::date(2026, 1, 5).at(9, 30, ny);
    EXPECT_EQ(time::date_format::from_pattern(loc("en"), string("ZZZZZ O")).format(winter), string("-05:00 GMT-5"));
    EXPECT_EQ(time::date_format::from_pattern(loc("en"), string("ZZZZZ")).format(winter.utc()), string("Z"));
    // a long text past the room on the stack
    string many(std::string(300, 'd').c_str());
    EXPECT_EQ(time::date_format::from_pattern(loc("en"), many).format(t).size(), 300u);
}

// Skeletons and patterns past the fixed buffers the skeleton code had (audit
// time 9): 512 bytes cut a pattern of two fields of 255 letters, and the 64
// bytes of an interval's grown skeleton kept 56 letters of it
TEST(Localized_Tests, LongSkeletons) {
    std::string y255(255, 'y'), d255(255, 'd');
    string resolved = time::date_format::from_skeleton(loc("en"), string((std::string(300, 'y') + "M" + std::string(300, 'd')).c_str())).pattern();
    std::string pattern(resolved.data(), resolved.size());
    EXPECT_EQ(std::count(pattern.begin(), pattern.end(), 'y'), 255) << pattern.size();
    EXPECT_EQ(std::count(pattern.begin(), pattern.end(), 'd'), 255) << pattern.size();
    EXPECT_NE(pattern.find(y255), std::string::npos);
    EXPECT_NE(pattern.find(d255), std::string::npos);
    EXPECT_GT(pattern.size(), 512u);
    // an interval over a change of the month whose skeleton lacks the
    // month: the skeleton grown by M, all its 60 letters d kept
    auto t = when();
    string written = t.format_interval(t + duration(std::chrono::hours(24 * 40)), loc("en"), string(std::string(60, 'd').c_str()));
    std::string i(written.data(), written.size());
    EXPECT_NE(i.find(std::string(58, '0') + "24"), std::string::npos) << i;   // the 24th in 60 digits
    EXPECT_NE(i.find(std::string(59, '0') + "3"), std::string::npos) << i;    // the 3rd
    EXPECT_EQ(i.find(std::string(60, '0')), std::string::npos) << i;
}

// The other buffers of the skeleton code past their old sizes (audit time 9):
// the date and the time joined (1024 bytes), the fraction after the seconds
// (512), the two halves of an interval (1024) and the fallback of an
// interval of a date and a time (1024); each also takes a text past the room
// on the stack whole (PatternText::put of a text)
TEST(Localized_Tests, LongSkeletonsInEveryBuffer) {
    auto count = [](const string& s, char c) {
        std::string_view v = s.as_string_view();
        return std::count(v.begin(), v.end(), c);
    };
    // a date and a time no one pattern has: matched apart and joined. Only
    // fields adjust lengthens are long (the minutes and the seconds keep the
    // pattern's two letters): the year, the weekday and the day of the date,
    // the period and the zone of the time
    string joined = time::date_format::from_skeleton(loc("en"), string((std::string(300, 'y') + "M" + std::string(300, 'E')
                                                                        + std::string(300, 'd') + "hms" + std::string(300, 'a')
                                                                        + std::string(300, 'v')).c_str())).pattern();
    EXPECT_EQ(count(joined, 'y'), 255) << joined.size();
    EXPECT_EQ(count(joined, 'd'), 255) << joined.size();
    EXPECT_GT(joined.size(), 1024u);
    // 255 fractions of a second put after the seconds, then a zone of 255
    // letters: the text past the room. The minutes and the seconds are
    // lengthened only where the pattern matched has the count of its own
    // skeleton (adjust), which "HH:mm:ss" for Hms has not, so the long fields
    // are S and the zone, whose count is always the one asked
    string fraction = time::date_format::from_skeleton(loc("en"), string(("Hms" + std::string(300, 'S')
                                                                          + std::string(300, 'v')).c_str())).pattern();
    EXPECT_EQ(count(fraction, 'S'), 255) << fraction.size();
    EXPECT_EQ(count(fraction, 'v'), 255) << fraction.size();
    EXPECT_GT(fraction.size(), 512u);
    // an interval of 255 digits a day: its two halves past the room
    auto t = when();
    string days = t.format_interval(t + duration(std::chrono::hours(24 * 40)), loc("en"), string(std::string(255, 'd').c_str()));
    std::string i(days.data(), days.size());
    EXPECT_NE(i.find(std::string(253, '0') + "24"), std::string::npos) << i.size();
    EXPECT_NE(i.find(std::string(254, '0') + "3"), std::string::npos) << i.size();
    EXPECT_EQ(i.find(std::string(255, '0')), std::string::npos) << i.size();
    EXPECT_GT(i.size(), 512u);
    // a date and a time over days: the fallback joins two texts past the room
    // (the year and the day lengthened; the minutes as the pattern has them)
    string both = t.format_interval(t + duration(std::chrono::hours(24 * 40)), loc("en"),
                                    string((std::string(255, 'y') + "M" + std::string(255, 'd') + "Hm").c_str()));
    std::string f(both.data(), both.size());
    EXPECT_NE(f.find(std::string(253, '0') + "24"), std::string::npos) << f.size();
    EXPECT_NE(f.find(std::string(254, '0') + "3"), std::string::npos) << f.size();
    EXPECT_NE(f.find(std::string(251, '0') + "2026"), std::string::npos) << f.size();
    EXPECT_GT(f.size(), 1024u);
}

TEST(Localized_Tests, Intervals) {
    auto t = when();
    auto pl = loc("pl");
    EXPECT_EQ(t.format_interval(t + duration(std::chrono::hours(48)), pl, string("yMMMd")), string("24\xE2\x80\x93" "26 wrz 2026"));
    EXPECT_EQ(t.format_interval(t + duration(std::chrono::hours(24 * 40)), pl, string("yMMMd")),
              string("24 wrz\xE2\x80\x93" "3 lis 2026"));
    EXPECT_EQ(t.format_interval(t + duration(std::chrono::hours(2)), pl, string("Hm")), string("14:05\xE2\x80\x93" "16:05"));
    EXPECT_EQ(t.format_interval(t + duration(std::chrono::minutes(1)), pl, string("yMMMd")), string("24 wrz 2026"));
    EXPECT_EQ(t.format_interval(t, pl, string("Hm")), string("14:05"));
    EXPECT_EQ(t.format_interval(t + duration(std::chrono::hours(3)), loc("en"), string("hm")),
              string("2:05\xE2\x80\x89\xE2\x80\x93\xE2\x80\x89" "5:05\xE2\x80\xAFPM"));
    EXPECT_EQ(t.format_interval(t + duration(std::chrono::hours(24 * 400)), loc("en"), string("MMMd")),
              string("Sep 24, 2026\xE2\x80\x89\xE2\x80\x93\xE2\x80\x89Oct 29, 2027"));   // the year added
    EXPECT_EQ(t.format_interval(t + duration(std::chrono::hours(48)), loc("en"), string("Hm")),
              string("9/24/2026, 14:05\xE2\x80\x89\xE2\x80\x93\xE2\x80\x89" "9/26/2026, 14:05"));   // the date added
    // the second time in the first's zone
    auto ny = t.in(*time::zone::load(string("America/New_York")));
    EXPECT_EQ(t.format_interval(ny + duration(std::chrono::hours(1)), pl, string("Hm")), string("14:05\xE2\x80\x93" "15:05"));
}

// date_format is a handle of one word (DESIGN 571 point 2): the calendar and
// the pattern it resolved live in the library (src/time/localized.h, which
// the public header no longer carries: 176 bytes of calendar inline, 184 in
// all, before close-encio); copies share them, a moved-from one stays usable
TEST(Localized_Tests, DateFormatIsAHandle) {
    static_assert(sizeof(time::date_format) == sizeof(void*));
    auto pl = loc("pl");
    auto t = when();
    time::date_format f(pl, time::style::full, time::style::brief);
    const string want("czwartek, 24 wrze\xC5\x9Bnia 2026 14:05");
    time::date_format copy = f;
    EXPECT_EQ(&copy.pattern(), &f.pattern());   // shared, not copied
    time::date_format moved = std::move(f);
    EXPECT_EQ(moved.format(t), want);
    EXPECT_EQ(f.format(t), want);   // NOLINT(bugprone-use-after-move): a moved-from one stays as it was
    f = time::date_format::from_pattern(pl, string("HH:mm"));
    EXPECT_EQ(f.format(t), string("14:05"));
    EXPECT_EQ(copy.format(t), want);
    // the one-line forms resolve as a date_format does
    EXPECT_EQ(t.format(pl, time::style::full, time::style::brief), want);
    EXPECT_EQ(t.date().format(pl, time::style::brief), string("24.09.2026"));
    EXPECT_EQ(t.date().format(pl, string("yMMMd")), string("24 wrz 2026"));
}

TEST(Localized_Tests, Names) {
    EXPECT_EQ(time::to_string(time::month::september, loc("pl")), string("wrze\xC5\x9Bnia"));
    EXPECT_EQ(time::to_string(time::month::september, loc("pl"), txt::width::wide, txt::name_context::standalone), string("wrzesie\xC5\x84"));
    EXPECT_EQ(time::to_string(time::month::september, loc("pl"), txt::width::abbreviated), string("wrz"));
    EXPECT_EQ(time::to_string(time::month::september, loc("pl"), txt::width::narrow), string("w"));
    EXPECT_EQ(time::to_string(time::month::may, loc("ru")), string("\xD0\xBC\xD0\xB0\xD1\x8F"));
    EXPECT_EQ(time::to_string(time::month(13), loc("pl")), string());
    EXPECT_EQ(time::to_string(time::month(0), loc("pl")), string());
    EXPECT_EQ(time::to_string(time::weekday::thursday, loc("pl")), string("czwartek"));
    EXPECT_EQ(time::to_string(time::weekday::thursday, loc("pl"), txt::width::abbreviated), string("czw."));
    EXPECT_EQ(time::to_string(time::weekday::sunday, loc("en"), txt::width::narrow), string("S"));
    EXPECT_EQ(time::to_string(time::weekday(0), loc("en")), string());
    EXPECT_EQ(time::to_string(time::month::september), string("September"));    // the English one stays
}
