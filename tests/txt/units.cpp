//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::format_unit, format_bytes and format_duration: against ICU 78's
// MeasureFormat (tools/spell_units_oracle.cpp units: 12 locales, the 48
// units, three widths, whole numbers and fractions), whose CLDR 48 differs
// from the tree's 46 in a few patterns the test lists, and by hand for what
// ICU4C has no counterpart of (Intl.DurationFormat, the sizes of data).
#include <sgcl/txt.h>
#include <tests/txt/units_cases.h>
#include <tests/types.h>

#include <chrono>
#include <set>
#include <string>

namespace {
    using namespace std::chrono_literals;

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    // ICU writes spaces of its own (U+202F between a number and some units of
    // CLDR 48); the comparison takes every kind of space for one
    std::string spaces(std::string s) {
        std::string out;
        for (size_t i = 0; i < s.size();) {
            auto [c, n] = utf8::decode(s, i);
            out += (c == U' ' || c == U' ' || c == U' ') ? std::string(" ") : s.substr(i, n);
            i += n;
        }
        return out;
    }
}

TEST(Units_Tests, AsIcu) {
    size_t same = 0, differ = 0;
    std::set<std::string> differing;
    for (const auto& c : oracle::UnitCases) {
        txt::unit_options o;
        o.width = txt::width(c.width);
        std::string got = text(txt::format_unit(c.value, txt::unit(c.unit), txt::locale(c.locale), o));
        if (spaces(got) == spaces(c.text)) {
            ++same;
        } else {
            ++differ;
            if (differing.size() < 40) {
                differing.insert(std::string(c.locale) + " " + std::to_string(c.unit) + "/" + std::to_string(c.width)
                                 + ": " + got + " | " + c.text);
            }
        }
    }
    // CLDR 46 against ICU's 48: the differences are in the data, no more than a few in a hundred
    EXPECT_LT(differ * 25, same) << [&] {
        std::string all;
        for (auto& d : differing) {
            all += d + "\n";
        }
        return all;
    }();
    EXPECT_GT(same, 10000u);
}

TEST(Units_Tests, Basics) {
    txt::locale pl("pl"), en("en");
    EXPECT_EQ(txt::format_unit(5.2, txt::unit::kilometer, pl), "5,2 km");
    EXPECT_EQ(txt::format_unit(1, txt::unit::hour, pl, {.width = txt::width::wide}), "1 godzina");
    EXPECT_EQ(txt::format_unit(2, txt::unit::hour, pl, {.width = txt::width::wide}), "2 godziny");
    EXPECT_EQ(txt::format_unit(5, txt::unit::hour, pl, {.width = txt::width::wide}), "5 godzin");
    EXPECT_EQ(txt::format_unit(22, txt::unit::hour, pl, {.width = txt::width::wide}), "22 godziny");
    EXPECT_EQ(txt::format_unit(1.5, txt::unit::hour, pl, {.width = txt::width::wide}), "1,5 godziny");
    // the form of the number as written: 1,0 is not one
    EXPECT_EQ(txt::format_unit(1.0, txt::unit::kilometer, pl, {.width = txt::width::wide, .number = {.min_fraction = 1}}),
              "1,0 kilometra");
    EXPECT_EQ(txt::format_unit(1, txt::unit::kilometer, en, {.width = txt::width::wide}), "1 kilometer");
    EXPECT_EQ(txt::format_unit(1.0, txt::unit::kilometer, en, {.width = txt::width::wide, .number = {.min_fraction = 1}}),
              "1.0 kilometers");
    EXPECT_EQ(txt::format_unit(-3, txt::unit::degree, en), "-3 deg");
    EXPECT_EQ(txt::format_unit(1234567, txt::unit::meter, pl), "1\u00A0234\u00A0567 m");
    EXPECT_EQ(txt::format_unit(int64_t(INT64_MIN), txt::unit::bit, en, {.width = txt::width::wide}).size() > 0, true);
    EXPECT_EQ(txt::format_unit(65, txt::unit::mile_per_hour, en), "65 mph");
    EXPECT_EQ(txt::format_unit(3, txt::unit::byte, txt::locale()), txt::format_unit(3, txt::unit::byte, txt::locale("und")));
}

TEST(Units_Tests, Bytes) {
    txt::locale pl("pl"), en("en");
    EXPECT_EQ(txt::format_bytes(0, pl), "0 B");
    EXPECT_EQ(txt::format_bytes(512, pl), "512 B");
    EXPECT_EQ(txt::format_bytes(999, en), "999 byte");
    EXPECT_EQ(txt::format_bytes(1000, en), "1 kB");
    EXPECT_EQ(txt::format_bytes(1234567, pl), "1,2 MB");
    EXPECT_EQ(txt::format_bytes(15000000, pl), "15 MB");
    EXPECT_EQ(txt::format_bytes(999950, en), "1 MB");     // rounded up into the next unit
    EXPECT_EQ(txt::format_bytes(9950000, en), "10 MB");   // ten and up: no fraction
    EXPECT_EQ(txt::format_bytes(UINT64_MAX, en), "18,447 PB");   // the petabyte the largest unit
    EXPECT_EQ(txt::format_bytes(1234567, en, {.width = txt::width::wide}), "1.2 megabytes");
    EXPECT_EQ(txt::format_bytes(1234567, en, {.number = {.max_fraction = 3}}), "1.235 MB");
}

TEST(Units_Tests, Durations) {
    txt::locale pl("pl"), en("en");
    EXPECT_EQ(txt::format_duration(65min, pl), "1 godz. i 5 min");
    EXPECT_EQ(txt::format_duration(65min + 3s, en, {.width = txt::width::wide}), "1 hour, 5 minutes, 3 seconds");
    EXPECT_EQ(txt::format_duration(65min + 3s, en, {.width = txt::width::narrow}), "1h 5m 3s");
    EXPECT_EQ(txt::format_duration(65min + 3s, en), "1 hr, 5 min, 3 sec");
    EXPECT_EQ(txt::format_duration(duration(), en), "0 sec");
    EXPECT_EQ(txt::format_duration(-90s, en), "-1 min, 30 sec");
    EXPECT_EQ(txt::format_duration(1500ms, en), "1 sec, 500 ms");
    EXPECT_EQ(txt::format_duration(26h, en), "1 day, 2 hr");
    // digits
    EXPECT_EQ(txt::format_duration(65min + 3s, en, {.digital = true}), "1:05:03");
    EXPECT_EQ(txt::format_duration(5min, en, {.digital = true}), "0:05:00");
    EXPECT_EQ(txt::format_duration(3500ms, pl, {.digital = true}), "0:00:03,5");
    EXPECT_EQ(txt::format_duration(26h + 5min, en, {.digital = true}), "1 day, 2:05:00");
    EXPECT_EQ(txt::format_duration(-61s, en, {.digital = true}), "-0:01:01");
    // fields as they are given
    txt::duration_fields f{.years = 1, .months = 6};
    EXPECT_EQ(txt::format_duration(f, en, {.width = txt::width::wide}), "1 year, 6 months");
    EXPECT_EQ(txt::format_duration(txt::duration_fields{.hours = 30}, en), "30 hr");
    EXPECT_EQ(txt::format_duration(txt::duration_fields{.days = -2, .hours = -3}, en), "-2 days, 3 hr");
    // the ends of a duration
    EXPECT_FALSE(txt::format_duration(duration::max(), en).empty());
    EXPECT_FALSE(txt::format_duration(duration::min(), en, {.digital = true}).empty());
}

// Fields of mixed signs are a mistake of the program (Intl.DurationFormat
// throws a RangeError): {days = 1, hours = -1} was written "1 day, 1 hr" for
// 23 hours. A Debug build stops at the assertion; one sign, either, is fine
TEST(Units_Tests, DurationSigns) {
    txt::locale en("en");
    EXPECT_EQ(txt::format_duration(txt::duration_fields{.days = -1, .hours = -1}, en), "-1 day, 1 hr");
    EXPECT_EQ(txt::format_duration(txt::duration_fields{.days = 1, .hours = 0, .minutes = 2}, en), "1 day, 2 min");
    EXPECT_EQ(txt::format_duration(txt::duration_fields{.seconds = -1, .nanoseconds = -5}, en, {.digital = true}),
              "-0:00:01.000000005");
#ifndef NDEBUG
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // the process has the collector's threads
    EXPECT_DEATH(txt::format_duration(txt::duration_fields{.days = 1, .hours = -1}, en), "mixed signs");
    EXPECT_DEATH(txt::format_duration(txt::duration_fields{.hours = -1, .nanoseconds = 1}, en, {.digital = true}),
                 "mixed signs");
#endif
}
