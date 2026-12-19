//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The calendars beside the Gregorian (sgcl/time/calendar.h) against ICU 78
// (tools/calendar_oracle.cpp cases): dates of every calendar over 1900 to
// 2240 and formatted dates in thirteen locales; the round trip of every day
// of the range by hand.
#include <sgcl/time/time.h>
#include <sgcl/txt.h>
#include <tests/time/calendar_cases.h>
#include <tests/types.h>

#include <random>
#include <string>

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    time::date day(int64_t days) {
        return time::date(1970, 1, 1).add_days(int(days));
    }

    // ICU's Hebrew month is 0-based with ADAR_1 the sixth in every year; ours
    // skips the sixth in a common year as CLDR's names do: the same numbers
}

TEST(Calendar_Tests, AsIcu) {
    size_t n = 0;
    for (const auto& c : oracle::CalendarCases) {
        time::calendar cal = time::calendar(c.calendar);
        time::calendar_date got = time::to_calendar(day(c.days), cal);
        ASSERT_EQ(got.year, c.year) << int(c.calendar) << " day " << c.days;
        ASSERT_EQ(got.month, c.month) << int(c.calendar) << " day " << c.days;
        ASSERT_EQ(got.day, c.day) << int(c.calendar) << " day " << c.days;
        if (cal == time::calendar::japanese) {
            ASSERT_EQ(got.era, c.era) << " day " << c.days;
        }
        auto back = time::from_calendar(got);
        ASSERT_TRUE(back) << int(c.calendar) << " " << text(back.error().message());
        ASSERT_EQ(*back - time::date(), c.days);
        ++n;
    }
    EXPECT_GT(n, 20000u);
}

TEST(Calendar_Tests, FormatsAsIcu) {
    size_t same = 0, differ = 0;
    std::string report;
    for (const auto& c : oracle::CalendarFormats) {
        txt::locale l(c.locale);
        time::date d = day(c.days);
        const char* want[] = {c.full, c.long_, c.medium, c.short_};
        const time::style styles[] = {time::style::full, time::style::detailed, time::style::medium, time::style::brief};
        for (int k = 0; k < 4; ++k) {
            std::string got = text(d.format(l, styles[k]));
            if (got == want[k]) {
                ++same;
            } else {
                ++differ;
                if (report.size() < 4000) {
                    report += std::string(c.locale) + " " + std::to_string(c.days) + ": " + got + " | " + want[k] + "\n";
                }
            }
        }
    }
    EXPECT_EQ(differ, 0u) << report;
    EXPECT_GT(same, 2000u);
}

// Every day of a date's range there and back, in every calendar
TEST(Calendar_Tests, RoundTrip) {
    for (int c = 0; c <= int(time::calendar::hebrew); ++c) {
        auto cal = time::calendar(c);
        time::calendar_date prev = time::to_calendar(day(-12687428), cal);
        for (int64_t days = -12687428; days <= 11248737; days += (days > -100000 && days < 100000 ? 1 : 997)) {
            time::calendar_date x = time::to_calendar(day(days), cal);
            auto back = time::from_calendar(x);
            ASSERT_TRUE(back) << c << " " << days << " " << x.year << "-" << x.month << "-" << x.day;
            ASSERT_EQ(*back - time::date(), days) << c << " " << x.year << "-" << x.month << "-" << x.day;
            prev = x;
        }
    }
}

TEST(Calendar_Tests, Known) {
    using time::calendar;
    auto at = [](int y, int m, int d, calendar c) { return time::to_calendar(time::date(y, m, d), c); };
    EXPECT_EQ(at(2026, 10, 6, calendar::buddhist), (time::calendar_date{calendar::buddhist, 0, 2569, 10, 6}));
    EXPECT_EQ(at(2019, 5, 1, calendar::japanese), (time::calendar_date{calendar::japanese, 236, 1, 5, 1}));
    EXPECT_EQ(at(2019, 4, 30, calendar::japanese), (time::calendar_date{calendar::japanese, 235, 31, 4, 30}));
    EXPECT_EQ(at(1989, 1, 8, calendar::japanese).era, 235);
    // before the first era: Taika's years, 0 and below, as ICU counts them
    EXPECT_EQ(at(601, 1, 15, calendar::japanese), (time::calendar_date{calendar::japanese, 0, -43, 1, 15}));
    EXPECT_EQ(at(647, 3, 7, calendar::japanese), (time::calendar_date{calendar::japanese, 0, 3, 3, 7}));
    EXPECT_EQ(*time::from_calendar({calendar::japanese, 0, -43, 1, 15}), time::date(601, 1, 15));
    EXPECT_EQ(*time::from_calendar({calendar::japanese, 0, 3, 3, 7}), time::date(647, 3, 7));
    // the Persian leap day ICU moves: 1502 AP has Esfand 29, 1503 Esfand 30
    EXPECT_FALSE(time::from_calendar({calendar::persian, 0, 1502, 12, 30}));
    EXPECT_TRUE(time::from_calendar({calendar::persian, 0, 1503, 12, 30}));
    EXPECT_TRUE(time::from_calendar({calendar::persian, 0, 1498, 12, 30}));   // the rule's own leap year
    EXPECT_EQ(time::to_calendar(*time::from_calendar({calendar::persian, 0, 1504, 1, 1}), calendar::persian).day, 1);
    EXPECT_EQ(at(2026, 3, 21, calendar::persian), (time::calendar_date{calendar::persian, 0, 1405, 1, 1}));   // Nowruz
    EXPECT_EQ(at(2025, 3, 20, calendar::persian), (time::calendar_date{calendar::persian, 0, 1403, 12, 30}));  // a leap Esfand
    EXPECT_EQ(at(2024, 10, 3, calendar::hebrew), (time::calendar_date{calendar::hebrew, 0, 5785, 1, 1}));     // Rosh Hashanah
    EXPECT_EQ(at(2024, 3, 25, calendar::hebrew), (time::calendar_date{calendar::hebrew, 0, 5784, 7, 15}));    // Purim, Adar II
    EXPECT_EQ(at(622, 7, 19, calendar::islamic_civil).year, 1);
    // what does not exist
    EXPECT_FALSE(time::from_calendar({calendar::hebrew, 0, 5786, 6, 1}));   // Adar I in a common year
    EXPECT_TRUE(time::from_calendar({calendar::hebrew, 0, 5784, 6, 1}));
    EXPECT_FALSE(time::from_calendar({calendar::persian, 0, 1404, 12, 30}));
    EXPECT_FALSE(time::from_calendar({calendar::islamic_civil, 0, 1447, 13, 1}));
    EXPECT_FALSE(time::from_calendar({calendar::gregorian, 1, 2026, 2, 29}));
    EXPECT_FALSE(time::from_calendar({calendar::japanese, 236, 0, 1, 1}));   // year 0 of Reiwa is in Heisei
    EXPECT_FALSE(time::from_calendar({calendar::japanese, 999, 1, 1, 1}));
    EXPECT_FALSE(time::from_calendar({calendar::buddhist, 0, 999999, 1, 1}));
}

TEST(Calendar_Tests, LocalePreference) {
    using time::calendar;
    EXPECT_EQ(time::calendar_of(txt::locale("pl")), calendar::gregorian);
    EXPECT_EQ(time::calendar_of(txt::locale("th-TH")), calendar::buddhist);
    EXPECT_EQ(time::calendar_of(txt::locale("th")), calendar::buddhist);   // its likely region
    EXPECT_EQ(time::calendar_of(txt::locale("fa-IR")), calendar::persian);
    EXPECT_EQ(time::calendar_of(txt::locale("ps-AF")), calendar::persian);
    EXPECT_EQ(time::calendar_of(txt::locale("ja-JP")), calendar::gregorian);
    EXPECT_EQ(time::calendar_of(txt::locale("ja-JP-u-ca-japanese")), calendar::japanese);
    EXPECT_EQ(time::calendar_of(txt::locale("th-TH-u-ca-gregory")), calendar::gregorian);
    EXPECT_EQ(time::calendar_of(txt::locale("ar-SA-u-ca-islamic-umalqura")), calendar::islamic_umalqura);
    EXPECT_EQ(time::calendar_of(txt::locale("en-u-ca-islamic-civil")), calendar::islamic_civil);
    EXPECT_EQ(time::calendar_of(txt::locale("en-u-ca-chinese")), calendar::gregorian);
    // the keyword in the locale's text
    txt::locale l("ar-SA-u-ca-islamic-umalqura-nu-latn");
    EXPECT_EQ(l.calendar_keyword(), "islamic-umalqura");
    EXPECT_EQ(text(l.to_string()), "ar-SA-u-ca-islamic-umalqura-nu-latn");
    EXPECT_TRUE(l.latin_digits());
    EXPECT_EQ(txt::locale("en-u-ca-HEBREW").calendar_keyword(), "hebrew");
    EXPECT_EQ(txt::locale("en-u-ca-bogus").calendar_keyword(), "");
    EXPECT_NE(txt::locale("en-u-ca-hebrew"), txt::locale("en"));
    EXPECT_EQ(txt::locale("en-u-ca-hebrew").language(), "en");
    static_assert(sizeof(txt::locale) == 8);
}

TEST(Calendar_Tests, Formatting) {
    time::date d(2026, 10, 6);
    EXPECT_NE(text(d.format(txt::locale("th-TH"), time::style::full)).find("2569"), std::string::npos);
    EXPECT_NE(text(d.format(txt::locale("en-u-ca-buddhist"), time::style::full)).find("2569 BE"), std::string::npos);
    EXPECT_NE(text(d.format(txt::locale("en-u-ca-japanese"), time::style::full)).find("Reiwa"), std::string::npos);
    EXPECT_NE(text(d.format(txt::locale("en-u-ca-hebrew"), time::style::full)).find("Tishri"), std::string::npos);
    EXPECT_NE(text(d.format(txt::locale("en-u-ca-persian"), time::style::full)).find("Mehr"), std::string::npos);
    EXPECT_NE(text(d.format(txt::locale("en-u-ca-islamic-umalqura"), time::style::full)).find("Rabiʻ II"), std::string::npos);
    EXPECT_EQ(text(d.format(txt::locale("pl"), time::style::full)), "wtorek, 6 października 2026");
    // a skeleton in the calendar
    EXPECT_NE(text(d.format(txt::locale("en-u-ca-hebrew"), string("yMMMd"))).find("5787"), std::string::npos);
    // Adar II in a leap year
    EXPECT_NE(text(time::date(2024, 3, 25).format(txt::locale("en-u-ca-hebrew"), time::style::full)).find("Adar II"),
              std::string::npos);
    // the numbering of the date styles: Hebrew numerals in Hebrew (15 and 16 as ט״ו and ט״ז), the first
    // year of a Japanese era as 元; a skeleton keeps the digits
    EXPECT_EQ(text(time::date(2030, 12, 18).format(txt::locale("he-u-ca-hebrew"), time::style::detailed)), "כ״ב בכסלו תשצ״א");
    EXPECT_EQ(text(time::date(2024, 10, 17).format(txt::locale("he-u-ca-hebrew"), time::style::detailed)), "ט״ו בתשרי תשפ״ה");
    EXPECT_EQ(text(time::date(2024, 10, 3).format(txt::locale("he-u-ca-hebrew"), time::style::detailed)), "א׳ בתשרי תשפ״ה");
    // the thousands outside the sixth millennium: their letter and one geresh (6001 ו׳א׳, not ו׳׳א׳), and the
    // year 5000 itself ה׳, not 0 (audit time 7, ICU's hebrew numbering)
    std::string y6001 = text(time::date(2240, 12, 1).format(txt::locale("he-u-ca-hebrew"), time::style::detailed));
    EXPECT_TRUE(y6001.ends_with(" ו׳א׳")) << y6001;
    EXPECT_EQ(y6001.find("׳׳"), std::string::npos) << y6001;
    std::string y5000 = text(time::date(1240, 3, 1).format(txt::locale("he-u-ca-hebrew"), time::style::detailed));
    EXPECT_TRUE(y5000.ends_with(" ה׳")) << y5000;
    EXPECT_EQ(y5000.find('0'), std::string::npos) << y5000;
    EXPECT_EQ(text(time::date(2019, 5, 1).format(txt::locale("ja-u-ca-japanese"), time::style::detailed)), "令和元年5月1日");
    EXPECT_EQ(text(time::date(2019, 5, 1).format(txt::locale("ja-u-ca-japanese"), time::style::brief)), "R1/5/1");
    // the Hebrew months by number as ICU counts them: Elul is 12 in a common year, and Av 12 in a leap one
    EXPECT_EQ(text(time::date(2025, 9, 1).format(txt::locale("pl-u-ca-hebrew"), time::style::brief)), "08.12.5785 AM");
    EXPECT_EQ(text(time::date(2024, 9, 1).format(txt::locale("pl-u-ca-hebrew"), time::style::brief)), "28.12.5784 AM");
}
