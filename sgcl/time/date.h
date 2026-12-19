//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/time/error.h>

#include <algorithm>
#include <chrono>
#include <compare>
#include <cstdint>
#include <iosfwd>
#include <string_view>

namespace sgcl::inline v1::txt {
    class locale;
}

namespace sgcl::inline v1::time {
    class datetime;
    class layout;
    class period;
    class zone;

    namespace detail {
        struct LayoutWriter;
        struct DateReader;
    }

    // The four lengths of CLDR's patterns of a date or a time (CLDR's
    // short, medium, long and full), and none: localized.h writes them,
    // t.format(txt::locale("pl"), time::style::full)
    enum class style : uint8_t {
        none,
        brief,      // CLDR short: 24.09.2026, 14:05
        medium,     // CLDR medium: 24 wrz 2026, 14:05:09
        detailed,   // CLDR long: 24 września 2026 14:05:09 CEST
        full,       // CLDR full: czwartek, 24 września 2026 14:05:09 czas środkowoeuropejski letni
    };

    // How a time of the clock that a change of the clock makes happen
    // twice (the hour repeated in autumn) is read: the earlier of the two
    // instants, or the later; datetime.h says what each does with a time
    // the change skipped
    inline constexpr struct earlier_t {
        explicit earlier_t() = default;
    } earlier{};

    inline constexpr struct later_t {
        explicit later_t() = default;
    } later{};

    // A month of the year, January 1 to December 12, as Go's time.Month:
    // a name for the number, int(m) for the number itself
    enum class month : uint8_t {
        january = 1,
        february,
        march,
        april,
        may,
        june,
        july,
        august,
        september,
        october,
        november,
        december,
    };

    // The month's English name, as Go's Month.String() writes it: "January"
    SGCL_API string to_string(month m) noexcept;

    template<class CharT, class Traits>
    SGCL_INLINE_HOT std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, month m) {
        return os << to_string(m);
    }

    // A day of the week, numbered as ISO 8601 numbers it: Monday 1 to
    // Sunday 7 (not C's and Go's Sunday 0)
    enum class weekday : uint8_t {
        monday = 1,
        tuesday,
        wednesday,
        thursday,
        friday,
        saturday,
        sunday,
    };

    // The day's English name, as Go's Weekday.String() writes it: "Monday"
    SGCL_API string to_string(weekday d) noexcept;

    template<class CharT, class Traits>
    SGCL_INLINE_HOT std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, weekday d) {
        return os << to_string(d);
    }

    // A week of ISO 8601: the weeks start on Monday, and week 1 is the
    // one with the year's first Thursday, so the few days around New
    // Year may belong to a week of the year next to theirs: 2024-12-30
    // is in week 1 of 2025
    struct iso_week {
        int year = 0;   // the year the week belongs to
        int week = 0;   // 1 to 52 or 53

        friend constexpr bool operator==(const iso_week&, const iso_week&) noexcept = default;
    };

    namespace detail {
        // Floor division and the remainder that goes with it, for the
        // arithmetic of years and months that crosses zero
        SGCL_INLINE_HOT constexpr int64_t floor_div(int64_t a, int64_t b) noexcept {
            int64_t q = a / b;
            return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
        }

        // The days from 1970-01-01 to the first of a month (1 to 12) of
        // any year: the year counted from March, so that the leap day is
        // its last, brought into [0, 400) by whole cycles of 146097 days
        // (the Gregorian calendar repeats every 400 years); in the cycle,
        // 365 days a year and a leap day every fourth but the centuries',
        // and the months from March by 153 days to five of them (31, 30,
        // 31, 30, 31). Every month of years -40000 to 40000 is checked
        // against <chrono> in the tests.
        SGCL_INLINE_HOT constexpr int64_t days_from_civil(int64_t year, unsigned month) noexcept {
            int64_t y = year - (month <= 2 ? 1 : 0);
            int64_t cycles = floor_div(y, 400);
            int64_t year_of_cycle = y - cycles * 400;
            int64_t from_march = month > 2 ? int64_t(month) - 3 : int64_t(month) + 9;
            int64_t day_of_cycle = year_of_cycle * 365 + year_of_cycle / 4 - year_of_cycle / 100 + (153 * from_march + 2) / 5;
            return cycles * 146097 + day_of_cycle - 719468;   // 1970-01-01 is day 719468 from March of year 0
        }

        // The year, month and day of a count of days since 1970-01-01, by
        // the Euclidean affine functions of Neri and Schneider ("Euclidean
        // affine functions and their application to calendar algorithms",
        // 2021): the days shifted by whole 400-year cycles so that every
        // date of the type's range is positive, the calendar counted from
        // March (the leap day last), then a century, a year and a month
        // each by one multiplication and a shift; no division by anything
        // but a power of two or a constant the compiler turns into one.
        // Every day of the range is checked against <chrono> in the tests.
        struct Civil {
            int32_t year;
            uint32_t month;   // 1 to 12
            uint32_t day;     // 1 to 31
        };

        constexpr Civil civil_from_days(int32_t days) noexcept {
            constexpr uint32_t shift = 82;                          // 400-year cycles added: year -32 800 at the least
            constexpr uint32_t offset = 719468 + 146097 * shift;    // 1970-01-01 is day 719468 of the March calendar from year 0
            const uint32_t n = uint32_t(int64_t(days) + offset);
            const uint32_t n1 = 4 * n + 3;
            const uint32_t century = n1 / 146097;
            const uint32_t day_of_century = n1 % 146097 / 4;
            const uint32_t n2 = 4 * day_of_century + 3;
            const uint64_t p2 = uint64_t(2939745) * n2;
            const uint32_t year_of_century = uint32_t(p2 >> 32);
            const uint32_t day_of_year = uint32_t(p2 & 0xFFFFFFFFu) / 2939745 / 4;
            const uint32_t n3 = 2141 * day_of_year + 197913;
            const uint32_t month = n3 >> 16;
            const uint32_t day = (n3 & 0xFFFFu) / 2141;
            const uint32_t january_or_later = day_of_year >= 306;
            return Civil{
                int32_t(100 * century + year_of_century) - int32_t(400 * shift) + int32_t(january_or_later),
                january_or_later ? month - 12 : month,
                day + 1
            };
        }

        // The weeks of an ISO year: 53 when it starts on a Thursday, or
        // on a Wednesday in a leap year, 52 otherwise; p(y) is the day of
        // the week of the year's last day (0 for Sunday)
        SGCL_INLINE_HOT constexpr int iso_weeks_in(int64_t year) noexcept {
            auto p = [](int64_t y) {
                int64_t v = y + floor_div(y, 4) - floor_div(y, 100) + floor_div(y, 400);
                return v - floor_div(v, 7) * 7;
            };
            return (p(year) == 4 || p(year - 1) == 3) ? 53 : 52;
        }
    }

    // A date of the Gregorian calendar (proleptic: the same rules before
    // 1582), with no time of day and no time zone: a birthday, a holiday,
    // the day a payment is due. Years -32767 to 32767, as the calendar of
    // <chrono>, which the fields are computed with; the value is the
    // number of days from 1970-01-01 in 32 bits, so a comparison and a
    // difference are one instruction.
    //
    // Nothing here fails. A day or a month out of its range carries into
    // the next, as Go's time.Date does: date(2026, 2, 30) is 2026-03-02,
    // date(2026, 13, 1) is 2027-01-01, date(2026, 3, 0) the last of
    // February; is_valid tells a date that needs no carrying, for data
    // from a person. A result beyond either end of the range is the end.
    class date {
    public:
        // 1970-01-01
        constexpr date() noexcept = default;

        // Carried as above; the time of day, where there is one, is a
        // datetime's (at() below)
        SGCL_INLINE_HOT constexpr date(int year, int month, int day) noexcept
        : _days(_clamped(_first_of(int64_t(year), int64_t(month)) + int64_t(day) - 1)) {
        }

        SGCL_INLINE_HOT constexpr date(int year, time::month month, int day) noexcept
        : date(year, int(month), day) {
        }

        // From the calendar of <chrono> implicitly, so that code written
        // with year_month_day or sys_days (which is what a date is: days
        // from 1970-01-01) passes one on as it is, and a date compares with
        // either; back to them only explicitly, so that a comparison of a
        // date with one of them has a single way to go. A day beyond its
        // month is carried as above, a point beyond the calendar saturated
        SGCL_INLINE_HOT constexpr date(std::chrono::year_month_day ymd) noexcept
        : date(static_cast<int>(ymd.year()), static_cast<int>(static_cast<unsigned>(ymd.month())), static_cast<int>(static_cast<unsigned>(ymd.day()))) {
        }

        SGCL_INLINE_HOT constexpr date(std::chrono::sys_days days) noexcept
        : _days(_clamped(int64_t(days.time_since_epoch().count()))) {
        }

        SGCL_INLINE_HOT constexpr explicit operator std::chrono::year_month_day() const noexcept {
            return _fields();
        }

        SGCL_INLINE_HOT constexpr explicit operator std::chrono::sys_days() const noexcept {
            return _sys();
        }

        // Whether the date exists as written: a year in -32767..32767, a
        // month 1..12, a day within the month
        SGCL_INLINE_HOT static constexpr bool is_valid(int year, int month, int day) noexcept {
            if (year < MinYear || year > MaxYear || month < 1 || month > 12 || day < 1) {
                return false;
            }
            auto last = std::chrono::year(year) / std::chrono::month(static_cast<unsigned>(month)) / std::chrono::last;
            return static_cast<unsigned>(day) <= static_cast<unsigned>(last.day());
        }

        SGCL_INLINE_HOT static constexpr bool is_valid(int year, time::month month, int day) noexcept {
            return is_valid(year, int(month), day);
        }

        // ISO 8601, the three forms of a date, each extended or basic:
        // the calendar date "2026-09-24" or "20260924", the week date
        // "2026-W39-4" or "2026W394", the ordinal date "2026-267" or
        // "2026267". A year of four digits, or of five with the extended
        // forms, with a sign or none ("-0044-03-15", "+10000-01-01"). The
        // date must exist (not "2026-02-30") and be the whole text.
        static expected<date, error> parse(string_view text) noexcept;

        // A date in a pattern of std::format's specifiers for <chrono>,
        // read as std::chrono::parse reads one (layout.h): "%d.%m.%Y",
        // "%B %e, %Y", "%G-W%V-%u". The date must exist and the pattern
        // take the whole text; a specifier of a time of day or of a zone
        // is refused, a date having neither
        static expected<date, error> parse(string_view text, string_view pattern) noexcept;

        // The date a literal in the program spells, in either of parse's
        // forms: parse's value, or bad_expected_access<time::error> with
        // parse's message. Input is parsed; a text the program itself
        // wrote is constructed (DESIGN 234)
        SGCL_INLINE_HOT explicit date(string_view text)
        : date(parse(text).value()) {
        }

        SGCL_INLINE_HOT explicit date(string_view text, string_view pattern)
        : date(parse(text, pattern).value()) {
        }

        // A null pointer or a literal 0 is no text, neither the date's nor
        // the pattern's (a string_view would take either in C++20, DESIGN
        // 962)
        date(std::nullptr_t) = delete;
        date(std::nullptr_t, string_view) = delete;
        date(string_view, std::nullptr_t) = delete;

        SGCL_INLINE_HOT constexpr int year() const noexcept {
            return detail::civil_from_days(_days).year;
        }

        // January to December (int(d.month()) is 1 to 12)
        SGCL_INLINE_HOT constexpr time::month month() const noexcept {
            return time::month(detail::civil_from_days(_days).month);
        }

        // 1 to 31
        SGCL_INLINE_HOT constexpr int day() const noexcept {
            return int(detail::civil_from_days(_days).day);
        }

        SGCL_INLINE_HOT constexpr time::weekday weekday() const noexcept {
            return static_cast<time::weekday>(std::chrono::weekday(_sys()).iso_encoding());
        }

        // 1 to 366
        SGCL_INLINE_HOT constexpr int year_day() const noexcept {
            return static_cast<int>(_days - detail::days_from_civil(year(), 1)) + 1;
        }

        SGCL_INLINE_HOT constexpr time::iso_week iso_week() const noexcept {
            int y = year();
            int week = (year_day() - static_cast<int>(weekday()) + 10) / 7;
            if (week < 1) {
                return {y - 1, detail::iso_weeks_in(y - 1)};
            }
            if (week > detail::iso_weeks_in(y)) {
                return {y + 1, 1};
            }
            return {y, week};
        }

        // 28 to 31
        SGCL_INLINE_HOT constexpr int days_in_month() const noexcept {
            auto f = _fields();
            return static_cast<int>(static_cast<unsigned>((f.year() / f.month() / std::chrono::last).day()));
        }

        SGCL_INLINE_HOT constexpr bool is_leap_year() const noexcept {
            return _fields().year().is_leap();
        }

        // n days later (earlier for a negative n)
        SGCL_INLINE_HOT constexpr date add_days(int n) const noexcept {
            return _of(_clamped(int64_t(_days) + n));
        }

        // The same day n months later, or the month's last day when it is
        // shorter: 2026-01-31 plus one month is 2026-02-28, as "a month
        // from now" is read by Java, .NET, PostgreSQL and a person (Go
        // carries into March instead)
        SGCL_INLINE_HOT constexpr date add_months(int n) const noexcept {
            return _months_later(int64_t(n));
        }

        // The same, by years: 2024-02-29 plus one year is 2025-02-28
        SGCL_INLINE_HOT constexpr date add_years(int n) const noexcept {
            return _months_later(int64_t(n) * 12);
        }

        // other minus this, in days
        SGCL_INLINE_HOT constexpr int days_until(date other) const noexcept {
            return other._days - _days;
        }

        // This date at that time of the clock in a zone. A time the zone's
        // clock skipped (the hour lost to a change in spring) is moved on
        // by the length of the skip — 02:30 on the night Warsaw goes from
        // 02:00 to 03:00 is 03:30 — and a time it showed twice (the hour
        // repeated in autumn) is the first of the two: the rule Java,
        // JavaScript's Temporal and iCalendar (RFC 5545) call compatible.
        // Hours, minutes and seconds out of their ranges carry, as the
        // date's own fields do: at(24, 0, z) is midnight of the next day
        datetime at(int hour, int minute, const zone& z) const noexcept;
        datetime at(int hour, int minute, int second, const zone& z) const noexcept;

        // The same, the choice made otherwise: earlier takes the first of
        // a time shown twice and, for a time skipped, the instant of the
        // change (03:00 in the example above: the first time of the clock
        // after the skip); later takes the second of a time shown twice
        // and moves a skipped one on as above
        datetime at(int hour, int minute, const zone& z, earlier_t) const noexcept;
        datetime at(int hour, int minute, int second, const zone& z, earlier_t) const noexcept;
        datetime at(int hour, int minute, const zone& z, later_t) const noexcept;
        datetime at(int hour, int minute, int second, const zone& z, later_t) const noexcept;

        // The same when the time is there exactly once, nothing when it
        // was skipped or shown twice
        optional<datetime> try_at(int hour, int minute, int second, const zone& z) const noexcept;

        // The first instant of this date in a zone: midnight, or where
        // midnight was skipped (America/Santiago, Asia/Beirut in some
        // years) the change that skipped it
        datetime start_of_day(const zone& z) const noexcept;

        // The date written by a pattern of std::format's specifiers for
        // <chrono> (layout.h): "%A, %d %B %Y" is "Thursday, 24 September
        // 2026"; a specifier of a time of day or of a zone is written as
        // it stands
        string format(string_view pattern) const noexcept;

        // The date as a locale writes it (localized.h): in one of its four
        // patterns, or in its pattern for the fields of a skeleton ("yMMMd")
        SGCL_API string format(const txt::locale& l, style date = style::medium) const;
        SGCL_API string format(const txt::locale& l, string_view skeleton) const;

        // ISO 8601's extended calendar date, as std::format's %F writes
        // it: "2026-09-24", "-0044-03-15", "10000-01-01"
        SGCL_API string to_string() const noexcept;

        // Written as to_string() writes it
        template<class CharT, class Traits>
        SGCL_INLINE_HOT friend std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, date d) {
            return os << d.to_string();
        }

        // The day arithmetic in operators, as datetime has it: d + n is
        // add_days, d - n the date n days earlier (in 64 bits: -INT_MIN is
        // no int), a - b the days from b to a (b.days_until(a))
        SGCL_INLINE_HOT friend constexpr date operator+(date d, int n) noexcept {
            return d.add_days(n);
        }

        SGCL_INLINE_HOT friend constexpr date operator+(int n, date d) noexcept {
            return d.add_days(n);
        }

        SGCL_INLINE_HOT friend constexpr date operator-(date d, int n) noexcept {
            return _of(_clamped(int64_t(d._days) - n));
        }

        SGCL_INLINE_HOT friend constexpr int operator-(date a, date b) noexcept {
            return b.days_until(a);
        }

        SGCL_INLINE_HOT constexpr date& operator+=(int n) noexcept {
            return *this = add_days(n);
        }

        SGCL_INLINE_HOT constexpr date& operator-=(int n) noexcept {
            return *this = *this - n;
        }

        friend constexpr bool operator==(const date&, const date&) noexcept = default;
        friend constexpr std::strong_ordering operator<=>(const date&, const date&) noexcept = default;

    private:
        friend struct detail::DateReader;

        static constexpr int MinYear = -32767;
        static constexpr int MaxYear = 32767;
        static constexpr int64_t MinDays = -12687428;   // -32767-01-01
        static constexpr int64_t MaxDays = 11248737;    // 32767-12-31

        SGCL_INLINE_HOT static constexpr date _of(int32_t days) noexcept {
            date d;
            d._days = days;
            return d;
        }

        SGCL_INLINE_HOT static constexpr int32_t _clamped(int64_t days) noexcept {
            return static_cast<int32_t>(std::clamp(days, MinDays, MaxDays));
        }

        // The days to the first of a month, the month carried into the
        // year: exact for every year an int and the carry make (some
        // 800 billion days at most, well inside 64 bits), so that a day
        // carried back into the range lands where it should
        SGCL_INLINE_HOT static constexpr int64_t _first_of(int64_t year, int64_t month) noexcept {
            int64_t m = month - 1;
            int64_t y = year + detail::floor_div(m, 12);
            m -= detail::floor_div(m, 12) * 12;
            return detail::days_from_civil(y, static_cast<unsigned>(m + 1));
        }

        constexpr date _months_later(int64_t n) const noexcept {
            auto f = _fields();
            int64_t total = int64_t(static_cast<int>(f.year())) * 12 + (static_cast<unsigned>(f.month()) - 1) + n;
            int64_t y = detail::floor_div(total, 12);
            unsigned m = static_cast<unsigned>(total - y * 12) + 1;
            if (y < MinYear) {
                return _of(MinDays);
            }
            if (y > MaxYear) {
                return _of(MaxDays);
            }
            auto last = std::chrono::year(static_cast<int>(y)) / std::chrono::month(m) / std::chrono::last;
            unsigned d = std::min(static_cast<unsigned>(f.day()), static_cast<unsigned>(last.day()));
            return _of(static_cast<int32_t>(detail::days_from_civil(y, m) + d - 1));
        }

        // The length of the run of digits at i
        SGCL_API static size_t _digits_at(const char* s, size_t n, size_t i) noexcept;

        SGCL_INLINE_HOT constexpr std::chrono::sys_days _sys() const noexcept {
            return std::chrono::sys_days(std::chrono::days(_days));
        }

        SGCL_INLINE_HOT constexpr std::chrono::year_month_day _fields() const noexcept {
            auto c = detail::civil_from_days(_days);
            return std::chrono::year_month_day(std::chrono::year(c.year), std::chrono::month(c.month), std::chrono::day(c.day));
        }

        int32_t _days = 0;
    };

    namespace detail {
        // date::parse(text) over the bytes of a text wherever they lie
        // (a fuzz harness reads them from a buffer of exactly their size)
        struct DateReader {
            SGCL_API static expected<date, error> parse(std::string_view text) noexcept;
        };
    }

    inline expected<date, error> date::parse(string_view text) noexcept {
        return detail::DateReader::parse(text);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::time::date) == 4);
    static_assert(alignof(sgcl::time::date) == 4);
    static_assert(sizeof(sgcl::time::iso_week) == 8);
    static_assert(alignof(sgcl::time::iso_week) == 4);
    static_assert(offsetof(sgcl::time::iso_week, year) == 0);
    static_assert(offsetof(sgcl::time::iso_week, week) == 4);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
