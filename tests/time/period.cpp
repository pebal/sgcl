//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// time::period and time::interval: ISO 8601's periods and intervals. Against
// java.time (tools/period_oracle.java: Period.between, LocalDate.plus,
// Period.parse with Duration.parse, ZonedDateTime.plus across the changes of
// the clock), against XML Schema 1.1's appendix E by hand, and the boundaries.
// The texts to_string writes read by Java's Period.parse and Duration.parse,
// live, and an interval's two ends by OffsetDateTime.parse (inventory 1273,
// time.2).
#include <sgcl/time/period.h>
#include <sgcl/time/time.h>
#include <tests/time/period_cases.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>

#if !defined(_WIN32)
#include <tests/common/capped_run.h>
#include <unistd.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    using time::date;
    using time::datetime;
    using time::interval;
    using time::period;
    using time::zone;

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    date day(int64_t days) {
        return date(1970, 1, 1).add_days(int(days));
    }

    constexpr int Max = std::numeric_limits<int>::max();
    constexpr int Min = std::numeric_limits<int>::min();
}

TEST(Period_Tests, DefaultAndFields) {
    period p;
    EXPECT_TRUE(p.is_zero());
    EXPECT_EQ(p.years(), 0);
    EXPECT_EQ(p.months(), 0);
    EXPECT_EQ(p.days(), 0);
    EXPECT_EQ(p.time(), duration());
    EXPECT_EQ(text(p.to_string()), "P0D");
    period q(1, 2, 10, 2h + 30min);
    EXPECT_EQ(q.years(), 1);
    EXPECT_EQ(q.months(), 2);
    EXPECT_EQ(q.days(), 10);
    EXPECT_EQ(q.time(), 2h + 30min);
    EXPECT_FALSE(q.is_zero());
    EXPECT_EQ(text(q.to_string()), "P1Y2M10DT2H30M");
    static_assert(std::is_trivially_copyable_v<period>);
    static_assert(sizeof(period) == 24);
    static_assert(period(1, 0, 0) != period(0, 12, 0));
    static_assert(period(0, 0, 1) != period(0, 0, 0, 24h));
    static_assert(!std::is_convertible_v<const sgcl::string&, period>, "explicit");
}

TEST(Period_Tests, Parse) {
    struct Case {
        const char* in;
        period want;
    };
    const Case cases[] = {
        {"P1Y2M10DT2H30M", period(1, 2, 10, 2h + 30min)},
        {"P1Y", period(1, 0, 0)},
        {"P2W", period(0, 0, 14)},
        {"P1Y2W3D", period(1, 0, 17)},
        {"PT36H", period(0, 0, 0, 36h)},
        {"PT0.5S", period(0, 0, 0, 500ms)},
        {"PT0,5S", period(0, 0, 0, 500ms)},
        {"PT.5S", period(0, 0, 0, 500ms)},
        {"PT1.5H", period(0, 0, 0, 90min)},
        {"PT1M0.000000001S", period(0, 0, 0, 1min + 1ns)},
        {"PT0.0000000019S", period(0, 0, 0, 1ns)},   // truncated to the nanosecond
        {"-P1D", period(0, 0, -1)},
        {"+P1D", period(0, 0, 1)},
        {"P-1Y2M", period(-1, 2, 0)},
        {"-P-1Y2M", period(1, -2, 0)},
        {"PT-2H30M", period(0, 0, 0, -2h + 30min)},
        {"p1y2m3dt4h5m6s", period(1, 2, 3, 4h + 5min + 6s)},
        {"P0D", period()},
        {"PT0S", period()},
        {"P2147483647Y", period(Max, 0, 0)},
        {"P-2147483648D", period(0, 0, Min)},
        {"PT2562047H47M16.854775807S", period(0, 0, 0, duration::max())},
        {"P1M", period(0, 1, 0)},
        {"PT1M", period(0, 0, 0, 1min)},
    };
    for (const auto& c : cases) {
        auto p = period::parse(c.in);
        ASSERT_TRUE(p) << c.in << ": " << text(p.error().message());
        EXPECT_EQ(*p, c.want) << c.in;
    }
    struct Bad {
        const char* in;
        const char* message;
        size_t offset;
    };
    const Bad bad[] = {
        {"", "a period starts with P", 0},
        {"1Y", "a period starts with P", 0},
        {"P", "a period has at least one field", 1},
        {"-P", "a period has at least one field", 2},
        {"PT", "a field of the time expected after T", 2},
        {"P1", "a letter (Y, M, W or D) expected after the number", 2},
        {"P1X", "a letter (Y, M, W or D) expected after the number", 2},
        {"P1D1Y", "the fields out of order (Y, M, W, D, then T)", 4},
        {"P1Y1Y", "the fields out of order (Y, M, W, D, then T)", 4},
        {"P1.5Y", "a fraction only on the last field of the time", 1},
        {"PT1.5H2M", "a fraction only on the last field of the time", 2},
        {"PT1S2M", "the fields of the time out of order (H, M, S)", 5},
        {"PT1D", "a letter (H, M or S) expected after the number", 3},
        {"PTH", "a number expected", 2},
        {"PY", "a number expected", 1},
        {"P--1Y", "a number expected", 1},
        {"P1Y ", "a number expected", 3},
        {"P2147483648Y", "a field out of range", 0},
        {"P-2147483649M", "a field out of range", 1},
        {"P306783379W", "a field out of range", 0},
        {"PT2562048H", "the time of the period past some 292 years", 2},
        {"P1234567890123456789D", "a number expected", 1},
        {"-P-2147483648D", "a field out of range", 0},
        {"PT1.S", "a number expected", 2},
    };
    for (const auto& b : bad) {
        auto p = period::parse(b.in);
        ASSERT_FALSE(p) << b.in;
        EXPECT_EQ(text(p.error().message()), b.message) << b.in;
        EXPECT_EQ(p.error().offset(), b.offset) << b.in;
    }
    // the literal constructor: parse's value or its error thrown
    EXPECT_EQ(period("P1M"), period(0, 1, 0));
    EXPECT_THROW(period("1M"), bad_expected_access<time::error>);
}

TEST(Period_Tests, ParseAsJava) {
    for (const auto& c : oracle::PeriodTexts) {
        auto p = period::parse(c.text);
        ASSERT_TRUE(p) << c.text << ": " << text(p.error().message());
        EXPECT_EQ(p->years(), c.years) << c.text;
        EXPECT_EQ(p->months(), c.months) << c.text;
        EXPECT_EQ(p->days(), c.days) << c.text;
        EXPECT_EQ(p->time().nanoseconds(), c.ns) << c.text;
        // and the text written reads back to the same fields
        auto again = period::parse(p->to_string());
        ASSERT_TRUE(again) << text(p->to_string());
        EXPECT_EQ(*again, *p) << text(p->to_string());
    }
}

TEST(Period_Tests, ToString) {
    EXPECT_EQ(text(period(0, 0, 14).to_string()), "P14D");
    EXPECT_EQ(text(period(0, 0, -1).to_string()), "-P1D");
    EXPECT_EQ(text(period(-1, -2, 0, -3h).to_string()), "-P1Y2MT3H");
    EXPECT_EQ(text(period(1, -2, 0).to_string()), "P1Y-2M");
    EXPECT_EQ(text(period(0, 0, 1, -90min).to_string()), "P1DT-1H-30M");
    EXPECT_EQ(text(period(0, 0, 0, 1500ms).to_string()), "PT1.5S");
    EXPECT_EQ(text(period(0, 0, 0, 1ns).to_string()), "PT0.000000001S");
    EXPECT_EQ(text(period(0, 0, 0, 36h).to_string()), "PT36H");
    EXPECT_EQ(text(period(0, 0, 0, 1h + 1s).to_string()), "PT1H1S");
    EXPECT_EQ(text(period(Min, 0, 0).to_string()), "P-2147483648Y");   // not negated: it has no positive
    EXPECT_EQ(text(period(Max, Max, Max).to_string()), "P2147483647Y2147483647M2147483647D");
    EXPECT_EQ(text(period(0, 0, 0, duration::min()).to_string()), "PT-2562047H-47M-16.854775808S");
    EXPECT_EQ(text(period(0, 0, 0, duration::max()).to_string()), "PT2562047H47M16.854775807S");
    for (auto p : {period(Min, 0, 0), period(0, 0, 0, duration::min()), period(Max, Max, Max), period(-5, 0, 0, -1ns)}) {
        EXPECT_EQ(value_of(period::parse(p.to_string())), p) << text(p.to_string());
    }
    EXPECT_EQ(txt::format("[{:>8}]", period(0, 1, 0)), "[     P1M]");
    std::ostringstream os;
    os << period(1, 0, 0);
    EXPECT_EQ(os.str(), "P1Y");
}

TEST(Period_Tests, Arithmetic) {
    period a(1, 2, 3, 4h), b(0, 11, -3, -4h);
    EXPECT_EQ(a + b, period(1, 13, 0));
    EXPECT_EQ(a - b, period(1, -9, 6, 8h));
    EXPECT_EQ(-a, period(-1, -2, -3, -4h));
    EXPECT_EQ(a * 3, period(3, 6, 9, 12h));
    EXPECT_EQ(-2 * a, period(-2, -4, -6, -8h));
    period c = a;
    c += b;
    EXPECT_EQ(c, a + b);
    c -= b;
    EXPECT_EQ(c, a);
    // saturated
    EXPECT_EQ(period(Max, 0, 0) + period(1, 0, 0), period(Max, 0, 0));
    EXPECT_EQ(-period(Min, 0, 0), period(Max, 0, 0));
    EXPECT_EQ(period(0, Min, 0) * 2, period(0, Min, 0));
    EXPECT_EQ(period(0, 0, 0, duration::max()) * 2, period(0, 0, 0, duration::max()));
    // normalized
    EXPECT_EQ(period(1, 14, 3).normalized(), period(2, 2, 3));
    EXPECT_EQ(period(1, -2, 0).normalized(), period(0, 10, 0));
    EXPECT_EQ(period(-1, 2, 0).normalized(), period(0, -10, 0));
    EXPECT_EQ(period(0, -25, 5, 1h).normalized(), period(-2, -1, 5, 1h));
    EXPECT_EQ(period(Max, 12, 0).normalized(), period(Max, 0, 0));
    EXPECT_EQ(period(Min, -12, 0).normalized(), period(Min, 0, 0));
}

// A date plus a period: the months, then the days (java.time's LocalDate.plus)
TEST(Period_Tests, DatePlusAsJava) {
    for (const auto& c : oracle::PeriodPluses) {
        period p(c.years, c.months, c.days);
        ASSERT_EQ(day(c.from) + p, day(c.to)) << c.from << " " << text(p.to_string());
        ASSERT_EQ(day(c.from) - -p, day(c.to));
    }
    EXPECT_EQ(date(2026, 1, 31) + period(0, 1, 0), date(2026, 2, 28));
    EXPECT_EQ(date(2024, 2, 29) + period(1, 0, 0), date(2025, 2, 28));
    EXPECT_EQ(date(2026, 1, 31) + period(0, 1, 1), date(2026, 3, 1));   // the month cut first, then the day
}

// The time of a period on a date, XML Schema 1.1 appendix E: from the date's
// midnight, the date of the result kept
TEST(Period_Tests, DatePlusTime) {
    date d(2026, 3, 10);
    EXPECT_EQ(d + period(0, 0, 0, 23h), d);
    EXPECT_EQ(d + period(0, 0, 0, 24h), d.add_days(1));
    EXPECT_EQ(d + period(0, 0, 0, 36h), d.add_days(1));
    EXPECT_EQ(d + period(0, 0, 0, -1s), d.add_days(-1));
    EXPECT_EQ(d + period(0, 0, 0, -24h), d.add_days(-1));
    EXPECT_EQ(d + period(0, 0, 0, -24h - 1ns), d.add_days(-2));
    EXPECT_EQ(d + period(0, 0, 1, -1ns), d);
    EXPECT_EQ(d + period(0, 0, 0, duration::max()), d.add_days(106751));
    EXPECT_EQ(d + period(0, 0, 0, duration::min()), d.add_days(-106752));
    // the ends of the range: the end
    EXPECT_EQ(date(32767, 12, 31) + period(1, 0, 0), date(32767, 12, 31));
    EXPECT_EQ(date(-32767, 1, 1) + period(0, 0, Min), date(-32767, 1, 1));
}

// between of two dates: java.time's where b is not before a, and a + p == b
// always
TEST(Period_Tests, BetweenDatesAsJava) {
    for (const auto& c : oracle::PeriodBetweens) {
        period p = time::between(day(c.a), day(c.b));
        ASSERT_EQ(p, period(c.years, c.months, c.days)) << c.a << " " << c.b;
        ASSERT_EQ(day(c.a) + p, day(c.b));
    }
    std::mt19937_64 rng(5);
    for (int i = 0; i < 50000; ++i) {
        date a = day(int64_t(rng() % 400000) - 200000), b = day(int64_t(rng() % 400000) - 200000);
        period p = time::between(a, b);
        ASSERT_EQ(a + p, b) << a << " " << b;
        // of one sign, the months below twelve, the days under a month
        bool down = b < a;
        ASSERT_TRUE(down ? p.years() <= 0 && p.months() <= 0 && p.days() <= 0 : p.years() >= 0 && p.months() >= 0 && p.days() >= 0);
        ASSERT_LT(std::abs(p.months()), 12);
        ASSERT_LT(std::abs(p.days()), 31);
    }
    // where java.time does not give b back, the period does
    EXPECT_EQ(time::between(date(2026, 3, 31), date(2026, 2, 28)), period(0, -1, 0));   // java: P-1M-3D
    EXPECT_EQ(time::between(date(2026, 1, 31), date(2026, 2, 28)), period(0, 0, 28));   // java: the 31st not reached
    EXPECT_EQ(time::between(date(2026, 3, 15), date(2026, 2, 20)), period(0, 0, -23));
    EXPECT_EQ(time::between(date(2026, 1, 1), date(2026, 1, 1)), period());
    EXPECT_EQ(time::between(date(-32767, 1, 1), date(32767, 12, 31)), period(65534, 11, 30));
}

// A datetime plus a period, java.time's ZonedDateTime.plus(Period).plus(Duration):
// the same where the time of the clock reached is not shown twice; there
// java.time keeps the offset the datetime had and the period takes the earlier
TEST(Period_Tests, DatetimePlusAsJava) {
    size_t twice = 0;
    for (const auto& c : oracle::PeriodZoneds) {
        zone z(c.zone);
        datetime t = datetime::from_unix(c.from, z);
        period p(c.years, c.months, c.days, std::chrono::seconds(c.time));
        datetime r = t + p;
        if (c.shown_twice) {
            ++twice;
            // java.time's is either this or the other of the two
            int64_t gap = r.unix_seconds() - c.to;
            ASSERT_TRUE(gap == 0 || std::abs(gap) == 3600 || std::abs(gap) == 1800) << c.zone << " " << c.from;
            continue;
        }
        ASSERT_EQ(r.unix_seconds(), c.to) << c.zone << " " << c.from << " " << text(p.to_string());
        ASSERT_EQ(r.zone(), z);
        ASSERT_EQ((t - -p).unix_seconds(), c.to);
    }
    EXPECT_GT(twice, 0u);
}

TEST(Period_Tests, DatetimeAcrossTheChangeOfTheClock) {
    zone warsaw("Europe/Warsaw");
    datetime t = date(2026, 3, 28).at(12, 0, warsaw);
    EXPECT_EQ((t + period(0, 0, 1)) - t, 23h);                       // a day of the calendar
    EXPECT_EQ((t + period(0, 0, 0, 24h)) - t, 24h);                  // a day of elapsed time
    EXPECT_EQ(text((t + period(0, 0, 0, 24h)).to_string()), "2026-03-29T13:00:00+02:00");
    datetime gap = date(2026, 2, 29).at(2, 30, warsaw);              // 2026-03-01 02:30
    EXPECT_EQ(text((date(2026, 2, 28).at(2, 30, warsaw) + period(0, 1, 1)).to_string()), "2026-03-29T03:30:00+02:00");   // skipped: moved on
    (void)gap;
    datetime fall = date(2026, 10, 24).at(2, 30, warsaw);
    EXPECT_EQ(text((fall + period(0, 0, 1)).to_string()), "2026-10-25T02:30:00+02:00");   // shown twice: the earlier
    // nanoseconds kept
    datetime precise = datetime::from_unix_nano(1767225600123456789, warsaw);
    EXPECT_EQ((precise + period(0, 1, 0)).nanosecond(), 123456789);
    // the ends of the range
    datetime late = datetime::from_unix_nano(std::numeric_limits<int64_t>::max(), zone::utc());
    EXPECT_EQ((late + period(1, 0, 0)).unix_nano(), std::numeric_limits<int64_t>::max());
}

// between of two instants: a + between(a, b) == b, of one sign, the time
// under a day and 25 hours at most
TEST(Period_Tests, BetweenDatetimes) {
    zone warsaw("Europe/Warsaw");
    datetime a = date(2026, 1, 31).at(10, 0, warsaw);
    EXPECT_EQ(time::between(a, date(2026, 3, 1).at(12, 30, warsaw)), period(0, 1, 1, 2h + 30min));
    EXPECT_EQ(time::between(a, date(2026, 2, 28).at(9, 0, warsaw)), period(0, 0, 27, 23h));
    EXPECT_EQ(time::between(a, a), period());
    EXPECT_EQ(time::between(date(2026, 3, 28).at(12, 0, warsaw), date(2026, 3, 29).at(12, 0, warsaw)), period(0, 0, 1));
    // b in another zone: read on a's clock
    EXPECT_EQ(time::between(a, date(2026, 1, 31).at(10, 0, zone::utc())), period(0, 0, 0, 1h));
    std::mt19937_64 rng(7);
    zone zones[] = {warsaw, zone("America/New_York"), zone("Australia/Lord_Howe"), zone::utc(), zone("Asia/Kolkata")};
    for (int i = 0; i < 20000; ++i) {
        zone z = zones[i % 5];
        int64_t base = 946684800 + int64_t(rng() % 1577836800);
        int64_t span = i % 3 == 0 ? int64_t(rng() % 200000) - 100000 : int64_t(rng() % 400000000) - 200000000;
        datetime x = datetime::from_unix(base, z);
        datetime y = datetime::from_unix(base + span, zones[(i / 5) % 5]);
        period p = time::between(x, y);
        ASSERT_EQ((x + p).unix_seconds(), y.unix_seconds()) << x << " " << y << " " << p;
        bool down = y < x;
        ASSERT_TRUE(down ? p.years() <= 0 && p.months() <= 0 && p.days() <= 0 && p.time() <= duration()
                         : p.years() >= 0 && p.months() >= 0 && p.days() >= 0 && p.time() >= duration()) << x << " " << y << " " << p;
        ASSERT_LE(p.time() < duration() ? -p.time() : p.time(), 25h) << x << " " << y << " " << p;
    }
}

TEST(Interval_Tests, Construct) {
    datetime a = datetime::from_unix(1767225600, zone::utc());   // 2026-01-01
    datetime b = a + 31 * 24h;
    interval i(a, b);
    EXPECT_EQ(i.start(), a);
    EXPECT_EQ(i.end(), b);
    EXPECT_EQ(i.length(), 31 * 24h);
    EXPECT_FALSE(i.is_empty());
    EXPECT_EQ(interval(a, period(0, 1, 0)), i);
    EXPECT_EQ(interval(period(0, 1, 0), b), i);
    // an end before the start: empty at the start
    interval back(b, a);
    EXPECT_TRUE(back.is_empty());
    EXPECT_EQ(back.start(), b);
    EXPECT_EQ(back.end(), b);
    EXPECT_TRUE(interval(a, period(0, -1, 0)).is_empty());
    interval none;
    EXPECT_TRUE(none.is_empty());
    EXPECT_EQ(none.start().unix_seconds(), 0);
    EXPECT_EQ(interval(a, a).length(), duration());
    EXPECT_TRUE(interval(a, a).is_empty());
}

TEST(Interval_Tests, ContainsOverlaps) {
    datetime a = datetime::from_unix(1000, zone::utc());
    interval i(a, a + 10s);
    EXPECT_TRUE(i.contains(a));
    EXPECT_TRUE(i.contains(a + 9s + 999999999ns));
    EXPECT_FALSE(i.contains(a + 10s));
    EXPECT_FALSE(i.contains(a - 1ns));
    EXPECT_TRUE(i.overlaps(interval(a + 9s, a + 20s)));
    EXPECT_FALSE(i.overlaps(interval(a + 10s, a + 20s)));   // touching
    EXPECT_FALSE(interval(a + 10s, a + 20s).overlaps(i));
    EXPECT_TRUE(i.overlaps(i));
    EXPECT_TRUE(i.overlaps(interval(a + 2s, a + 3s)));
    EXPECT_TRUE(interval(a + 2s, a + 3s).overlaps(i));
    EXPECT_FALSE(i.overlaps(interval(a + 2s, a + 2s)));     // empty
    EXPECT_FALSE(interval(a, a).contains(a));
}

TEST(Interval_Tests, Parse) {
    auto i = interval::parse("2026-01-01T00:00:00Z/2026-02-01T00:00:00Z");
    ASSERT_TRUE(i) << text(i.error().message());
    EXPECT_EQ(i->length(), 31 * 24h);
    EXPECT_EQ(text(i->to_string()), "2026-01-01T00:00:00Z/2026-02-01T00:00:00Z");
    auto p = interval::parse("2026-01-01T00:00Z/P1M");
    ASSERT_TRUE(p);
    EXPECT_EQ(*p, *i);
    auto q = interval::parse("P1M/2026-02-01");
    ASSERT_TRUE(q);
    EXPECT_EQ(*q, *i);
    auto offset = interval::parse("2026-03-28T12:00+01:00/P1DT1H");
    ASSERT_TRUE(offset);
    EXPECT_EQ(offset->length(), 25h);   // a fixed offset: a day is 24 hours
    EXPECT_EQ(text(offset->to_string()), "2026-03-28T12:00:00+01:00/2026-03-29T13:00:00+01:00");
    auto hyphens = interval::parse("20260101T000000Z--20260102T000000Z");
    ASSERT_TRUE(hyphens);
    EXPECT_EQ(hyphens->length(), 24h);
    EXPECT_EQ(interval("2026-01-01/2026-01-01").length(), duration());
    EXPECT_EQ(interval("P0D/2026-01-01").length(), duration());     // a period of nothing: empty, not an error
    EXPECT_EQ(interval("-P0D/2026-01-01").length(), duration());
    struct Bad {
        const char* in;
        const char* message;
        size_t offset;
    };
    const Bad bad[] = {
        {"", "an interval is two parts with a solidus (/) between them", 0},
        {"2026-01-01", "an interval is two parts with a solidus (/) between them", 0},
        {"P1D/P2D", "an interval has a time on at least one side of the solidus", 0},
        {"2026-02-01/2026-01-01", "the end before the start", 11},
        {"2026-02-01/-P1D", "the period goes back: the end before the start", 11},
        {"-P1D/2026-01-02T00:00:00Z", "the period goes back: the start after the end", 0},   // audit time 6: was an empty interval
        {"-PT1S/2026-01-02", "the period goes back: the start after the end", 0},
        {"2026-02-01/P1X", "a letter (Y, M, W or D) expected after the number", 13},
    };
    for (const auto& b : bad) {
        auto r = interval::parse(b.in);
        ASSERT_FALSE(r) << b.in;
        EXPECT_EQ(text(r.error().message()), b.message) << b.in;
        EXPECT_EQ(r.error().offset(), b.offset) << b.in;
    }
    auto t = interval::parse("2026-01-01/2026-13-01");
    ASSERT_FALSE(t);
    EXPECT_GE(t.error().offset(), 11u);   // the byte in the second time
    auto u = interval::parse("x/2026-01-01");
    ASSERT_FALSE(u);
    EXPECT_EQ(u.error().offset(), 0u);
    EXPECT_THROW(interval("nope"), bad_expected_access<time::error>);
    EXPECT_EQ(txt::format("{}", *i), "2026-01-01T00:00:00Z/2026-02-01T00:00:00Z");
}

// Zones are compared by instant only
TEST(Interval_Tests, EqualityByInstants) {
    datetime a = datetime::from_unix(0, zone::utc());
    datetime b = a.in(zone("Europe/Warsaw"));
    EXPECT_EQ(interval(a, a + 1h), interval(b, b + 1h));
    EXPECT_NE(interval(a, a + 1h), interval(a, a + 2h));
}

#if !defined(_WIN32)
namespace {
    // The JDK's bin directory: SGCL_JAVA_HOME's, else Homebrew's openjdk
    std::string jdk() {
        const char* e = std::getenv("SGCL_JAVA_HOME");
        const std::string home = e ? e : "/opt/homebrew/opt/openjdk";
        return ::access((home + "/bin/java").c_str(), X_OK) == 0 ? home + "/bin/" : "";
    }

    // java.time reads each line: "P <text>" a period's text, split where its
    // time begins, since java.time has no type of both (Period holds years,
    // months and days, Duration the time): the part before T by
    // Period.parse ("P" or "-P" alone: Period.ZERO), "P" or "-P" with the
    // part from T on by Duration.parse; the fields read, and the texts
    // Period and Duration write of them. "I <text>" an interval's text, its
    // two ends by OffsetDateTime.parse, as instants
    constexpr const char* PeriodRead = R"(import java.io.*;
import java.nio.charset.StandardCharsets;
import java.time.*;

public class PeriodRead {
    public static void main(String[] a) throws Exception {
        BufferedReader in = new BufferedReader(new InputStreamReader(new FileInputStream(a[0]), StandardCharsets.UTF_8));
        PrintStream out = new PrintStream(System.out, false, "UTF-8");
        for (String line; (line = in.readLine()) != null; ) {
            try {
                String t = line.substring(2);
                if (line.startsWith("P ")) {
                    boolean negative = t.startsWith("-");
                    int at = t.indexOf('T');
                    String date = at < 0 ? t : t.substring(0, at);
                    Period p = date.equals("P") || date.equals("-P") ? Period.ZERO : Period.parse(date);
                    Duration d = at < 0 ? Duration.ZERO : Duration.parse((negative ? "-P" : "P") + t.substring(at));
                    out.println("ok " + p.getYears() + " " + p.getMonths() + " " + p.getDays() + " " + d.getSeconds() + " " + d.getNano() + " " + p + " " + d);
                } else {
                    int slash = t.indexOf('/');
                    Instant x = OffsetDateTime.parse(t.substring(0, slash)).toInstant();
                    Instant y = OffsetDateTime.parse(t.substring(slash + 1)).toInstant();
                    out.println("ok " + x.getEpochSecond() + " " + x.getNano() + " " + y.getEpochSecond() + " " + y.getNano());
                }
            } catch (Exception e) {
                out.println("refused " + e.getClass().getSimpleName());
            }
        }
        out.flush();
    }
}
)";

    // Nanoseconds as Java's seconds (floored) and nanoseconds of the second
    std::pair<int64_t, int64_t> java_seconds(int64_t ns) {
        int64_t s = ns / 1000000000, n = ns % 1000000000;
        if (n < 0) {
            n += 1000000000;
            --s;
        }
        return {s, n};
    }
}

// What to_string writes, read by java.time (the Homebrew JDK, a program
// compiled here): zero, each field alone and of each sign, the signs
// mixed and all negative (one sign before P), the largest and the least
// fields, a fraction of a second at every width the writer has (1 to 9
// digits), of each sign and below an hour, and random periods; the fields
// Java reads are the period's. The texts Java writes of what it read
// (Period.toString, Duration.toString) are read back here into the same
// period. The difference of form: java.time has no type of a period with
// both a date and a time, so the test cuts the text at T (above); every
// text the writer makes reads so. An interval's text: its two ends read as
// the instants of the interval by OffsetDateTime.parse (RFC 3339; Go's
// time.Parse reads datetime's to_string in tests/time/layout.cpp)
TEST(Period_Tests, ToStringReadByJava) {
    if (jdk().empty()) {
        GTEST_SKIP() << "no JDK (Homebrew openjdk, or SGCL_JAVA_HOME): java.time reads the texts";
    }
    std::vector<period> ps = {
        period(),
        period(1, 0, 0), period(0, 1, 0), period(0, 0, 1), period(0, 0, 0, 1h), period(0, 0, 0, 1min), period(0, 0, 0, 1s),
        period(0, 0, 0, 1ns),
        period(-1, 0, 0), period(0, -1, 0), period(0, 0, -1), period(0, 0, 0, -1h), period(0, 0, 0, -1min), period(0, 0, 0, -1s),
        period(0, 0, 0, -1ns),
        period(1, -2, 3, -4h), period(-1, 2, -3, 4h + 5min), period(-1, -2, 0, -3h), period(-1, -2, -3, -4h - 5min - 6s - 7ns),
        period(0, 0, 1, -90min), period(1, 0, 0, 1h + 1s), period(0, 0, 14), period(0, 0, 0, 36h),
        period(Max, 0, 0), period(0, Max, 0), period(0, 0, Max), period(Min, 0, 0), period(0, Min, 0), period(0, 0, Min),
        period(Max, Max, Max, duration::max()), period(Min, Min, Min, duration::min()), period(0, 0, 0, duration::max()),
        period(0, 0, 0, duration::min()), period(Max, Min, Max, -1ns),
    };
    // a fraction at every width, alone, after whole seconds and after hours, both signs
    for (int64_t f : {100000000, 120000000, 123000000, 123400000, 123450000, 123456000, 123456700, 123456780, 123456789, 1, 10, 500000000}) {
        for (int sign : {1, -1}) {
            const duration d = std::chrono::nanoseconds(sign * f);
            ps.push_back(period(0, 0, 0, d));
            ps.push_back(period(0, 0, 0, d + std::chrono::seconds(sign * 59)));
            ps.push_back(period(0, 0, 0, d + std::chrono::seconds(sign * 3725)));
            ps.push_back(period(sign, 0, 2, d));
        }
    }
    std::mt19937_64 rng(1597);
    for (int i = 0; i < 400; ++i) {
        auto field = [&] { return i % 4 == 0 ? int(int32_t(rng())) : int(rng() % 41) - 20; };
        const int y = field(), m = field(), d = field();
        const int64_t ns = i % 3 == 0 ? int64_t(rng()) : int64_t(rng() % 200000000000000) - 100000000000000;
        ps.push_back(period(i % 5 == 1 ? 0 : y, i % 5 == 2 ? 0 : m, i % 5 == 3 ? 0 : d, std::chrono::nanoseconds(i % 7 == 1 ? 0 : ns)));
    }
    sgcl::vector<interval> is;   // managed: an interval holds its zones' tracked words
    const zone fixed_east = zone::fixed(5h + 30min), fixed_west = zone::fixed(-3h);
    for (const zone& z : {zone::utc(), zone("Europe/Warsaw"), fixed_east, fixed_west}) {
        const datetime a = datetime::from_unix_nano(1767225600123456789, z);
        is.push_back(interval(a, period(0, 1, 0)));
        is.push_back(interval(a, a + 1ns));
        is.push_back(interval(datetime::from_unix(-2208988800, z), a));   // 1900
        is.push_back(interval(datetime::from_unix_nano(std::numeric_limits<int64_t>::min(), z), datetime::from_unix_nano(std::numeric_limits<int64_t>::max(), z)));
        is.push_back(interval(date(2026, 3, 29).at(1, 59, z), date(2026, 3, 29).at(3, 0, z)));   // across Warsaw's change of the clock
    }
    sgcl_test::TempDir dir("period_java");
    {
        std::ofstream(dir.path() / "PeriodRead.java", std::ios::binary) << PeriodRead;
        std::ofstream q(dir.path() / "texts.txt", std::ios::binary);
        for (const auto& p : ps) {
            q << "P " << text(p.to_string()) << "\n";
        }
        for (const auto& i : is) {
            q << "I " << text(i.to_string()) << "\n";
        }
    }
    const std::string d = "'" + dir.path().string() + "'";
    auto c = sgcl_test::run_capped(jdk() + "javac -d " + d + " " + d + "/PeriodRead.java", 120, {.merge_err = true});
    ASSERT_FALSE(c.capped) << "a dropped query: javac past its cap of 120 s";
    ASSERT_EQ(c.status, 0) << c.out;
    auto r = sgcl_test::run_capped(jdk() + "java -cp " + d + " PeriodRead " + d + "/texts.txt", 120);
    ASSERT_FALSE(r.capped) << "a dropped query: java past its cap of 120 s";
    ASSERT_EQ(r.status, 0) << r.err;
    std::istringstream answers(r.out);
    std::string line;
    size_t read = 0, back = 0;
    for (const auto& p : ps) {
        ASSERT_TRUE(std::getline(answers, line)) << "java answered fewer lines than it was asked";
        const std::string t = text(p.to_string());
        std::istringstream a(line);
        std::string ok, jp, jd;
        int64_t y = 0, m = 0, dd = 0, sec = 0, nano = 0;
        a >> ok >> y >> m >> dd >> sec >> nano >> jp >> jd;
        ASSERT_EQ(ok, "ok") << t << ": java.time refused it (" << line << ")";
        EXPECT_EQ(y, p.years()) << t;
        EXPECT_EQ(m, p.months()) << t;
        EXPECT_EQ(dd, p.days()) << t;
        EXPECT_EQ(std::pair(sec, nano), java_seconds(p.time().nanoseconds())) << t;
        ++read;
        // what Java writes of it, read here: the same period
        auto pp = period::parse(jp), pd = period::parse(jd);
        ASSERT_TRUE(pp) << jp << " (of " << t << "): " << text(pp.error().message());
        ASSERT_TRUE(pd) << jd << " (of " << t << "): " << text(pd.error().message());
        EXPECT_EQ(period(pp->years(), pp->months(), pp->days(), pd->time()), p) << t << " -> " << jp << " " << jd;
        EXPECT_EQ(pd->years() | pd->months() | pd->days(), 0) << jd;
        ++back;
    }
    for (const auto& i : is) {
        ASSERT_TRUE(std::getline(answers, line));
        const std::string t = text(i.to_string());
        std::istringstream a(line);
        std::string ok;
        int64_t s1 = 0, n1 = 0, s2 = 0, n2 = 0;
        a >> ok >> s1 >> n1 >> s2 >> n2;
        ASSERT_EQ(ok, "ok") << t << ": java.time refused it (" << line << ")";
        EXPECT_EQ(std::pair(s1, n1), java_seconds(i.start().unix_nano())) << t;
        EXPECT_EQ(std::pair(s2, n2), java_seconds(i.end().unix_nano())) << t;
        ++read;
    }
    std::printf("[ java.time ] %zu texts read by Java (%zu periods, %zu intervals), %zu of Java's texts read back; 0 dropped queries\n",
                read, ps.size(), is.size(), back);
}
#endif
