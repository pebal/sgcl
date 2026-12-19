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
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/error.h>
#include <sgcl/txt/format.h>

#include <cstddef>
#include <cstdint>
#include <iosfwd>   // IWYU pragma: keep (std::basic_ostream of operator<<, declared there: <ostream> is the program's)
#include <limits>
#include <string_view>
// IWYU pragma: no_include <ostream> (operator<< is a template: the declaration in <iosfwd> serves it)

// The periods and the intervals of ISO 8601 (ISO 8601-1:2019 5.5, the
// durations of XML Schema 1.1 and of RFC 3339's appendix A): a period is a
// span of the calendar, years, months and days, with a span of the clock,
// the time; an interval is the stretch between two instants, written
// start/end, start/period or period/end. Written from the standard's text
// and XML Schema 1.1 Part 2, appendix E (adding a duration to a time).
namespace sgcl::inline v1::time {
    namespace detail {
        // The days since 1970 of the date `months` on from the one of these
        // fields, the day cut to the month's last as date::add_months cuts
        // it, kept within a date's range, and then `days` on, kept again
        SGCL_API int64_t calendar_on(const Civil& f, int64_t months, int64_t days) noexcept;
    }

    // A span of the calendar and the clock: "P1Y2M10DT2H30M" — one year,
    // two months, ten days, two hours and a half. Years, months and days
    // are counted by the calendar (a month is 28 to 31 days, a day of a
    // zone 23 to 25 hours), the time is elapsed time, a duration. Java's
    // Period and Duration in one value, XML Schema's xs:duration; Go has
    // none. A plain value of 24 bytes, held anywhere.
    //
    // The fields are kept as they are given: P12M is not P1Y (normalized()
    // makes it one), and two periods are equal when their fields are. A
    // field may be negative; a sign before the P negates them all.
    class period {
    public:
        // P0D
        constexpr period() noexcept = default;

        SGCL_INLINE_HOT constexpr period(int years, int months, int days, duration time = {}) noexcept
        : _years(years)
        , _months(months)
        , _days(days)
        , _time(time) {
        }

        // The text of ISO 8601: [+|-]P[nY][nM][nW][nD][T[nH][nM][n[.f]S]],
        // at least one field, in this order, each number with a sign of
        // its own if it has one ("P-1Y2M"), a fraction (a point or a comma)
        // on the last field of the time only; weeks are seven days each
        // (P2W is P14D); letters in either case. "P1Y2M10DT2H30M", "PT0.5S",
        // "-P1D", "P2W", "PT36H". A field out of 32 bits, or a time past
        // some 292 years, is an error
        static expected<period, error> parse(string_view text) noexcept;

        // The period a literal in the program spells: parse's value, or
        // bad_expected_access<time::error> with parse's message (DESIGN 234)
        SGCL_INLINE_HOT explicit period(string_view text)
        : period(parse(text).value()) {
        }

        // A null pointer or a literal 0 is no text (a string_view would
        // take either in C++20, DESIGN 962)
        period(std::nullptr_t) = delete;

        SGCL_INLINE_HOT constexpr int years() const noexcept {
            return _years;
        }

        SGCL_INLINE_HOT constexpr int months() const noexcept {
            return _months;
        }

        SGCL_INLINE_HOT constexpr int days() const noexcept {
            return _days;
        }

        // The part of the clock: hours, minutes, seconds and their fraction
        SGCL_INLINE_HOT constexpr duration time() const noexcept {
            return _time;
        }

        SGCL_INLINE_HOT constexpr bool is_zero() const noexcept {
            return _years == 0 && _months == 0 && _days == 0 && _time == duration();
        }

        // The months brought into years, twelve to a year, both of one sign:
        // P1Y14M is P2Y2M, P1Y-2M is P10M; the days and the time as they are
        // (a month has no fixed number of days, nor a day of hours)
        SGCL_INLINE_HOT constexpr period normalized() const noexcept {
            int64_t total = int64_t(_years) * 12 + _months;
            return period(_narrow(total / 12), int(total % 12), _days, _time);
        }

        // ISO 8601's text: "P1Y2M10DT2H30M", "P0D" for nothing, "-P1D" when
        // no field is above zero, each field's own sign otherwise ("P1Y-2M");
        // the time's hours, minutes and seconds with their fraction to the
        // nanosecond, trailing zeros dropped ("PT1.5S")
        SGCL_API string to_string() const noexcept;

        template<class CharT, class Traits>
        friend std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const period& p) {
            return os << p.to_string();
        }

        // Field by field, saturated at the ends of 32 bits and of a duration
        SGCL_INLINE_HOT friend constexpr period operator+(const period& a, const period& b) noexcept {
            return period(_narrow(int64_t(a._years) + b._years), _narrow(int64_t(a._months) + b._months),
                          _narrow(int64_t(a._days) + b._days), a._time + b._time);
        }

        SGCL_INLINE_HOT friend constexpr period operator-(const period& a, const period& b) noexcept {
            return a + -b;
        }

        SGCL_INLINE_HOT friend constexpr period operator-(const period& p) noexcept {
            return period(_narrow(-int64_t(p._years)), _narrow(-int64_t(p._months)), _narrow(-int64_t(p._days)), -p._time);
        }

        SGCL_INLINE_HOT friend constexpr period operator*(const period& p, int n) noexcept {
            return period(_narrow(int64_t(p._years) * n), _narrow(int64_t(p._months) * n), _narrow(int64_t(p._days) * n), p._time * n);
        }

        SGCL_INLINE_HOT friend constexpr period operator*(int n, const period& p) noexcept {
            return p * n;
        }

        SGCL_INLINE_HOT constexpr period& operator+=(const period& p) noexcept {
            return *this = *this + p;
        }

        SGCL_INLINE_HOT constexpr period& operator-=(const period& p) noexcept {
            return *this = *this - p;
        }

        // The same fields: P1Y is not P12M, nor P1D PT24H
        SGCL_INLINE_HOT friend constexpr bool operator==(const period& a, const period& b) noexcept {
            return a._years == b._years && a._months == b._months && a._days == b._days && a._time == b._time;
        }

        // The date the period on: the years and months first (the month's
        // last day where the day is past it: 2026-01-31 plus P1M is
        // 2026-02-28), then the days, then the time from the date's
        // midnight, of which the date is kept (XML Schema's rule: PT36H is
        // a day on, PT-1S a day back)
        SGCL_API friend date operator+(const date& d, const period& p) noexcept;

        SGCL_INLINE_HOT friend date operator-(const date& d, const period& p) noexcept {
            return d + -p;
        }

        // The datetime the period on, in its zone: the years, months and days
        // on its clock (the same time of the clock on the new date, read as
        // date::at reads a time a change skipped or showed twice), then the
        // time as elapsed time: P1D across a change of the clock is 23 or 25
        // hours, PT24H is 24
        friend datetime operator+(const datetime& t, const period& p) noexcept {
            return _on_clock(t, int64_t(p._years) * 12 + p._months, p._days) + p._time;
        }

        SGCL_INLINE_HOT friend datetime operator-(const datetime& t, const period& p) noexcept {
            return t + -p;
        }

        // The period from a to b: whole months (as years and months), a
        // month whole where b's day of the month reaches a's, then the days
        // left, so that a + between(a, b) == b; java.time's Period.between
        // where b is not before a, and the same rule backwards where it is
        // (P-1M from 2026-03-31 to 2026-02-28, where java.time's P-1M-3D
        // does not lead back to it)
        friend period between(const date& a, const date& b) noexcept;

        // The same for two instants, on a's clock and in its zone (a month
        // whole where b's day and time of the clock reach a's), the most
        // days that do not pass b, and the time left as elapsed time (under
        // a day, or 25 hours on the day of a change): a + between(a, b) == b
        friend period between(const datetime& a, const datetime& b) noexcept;

    private:
        // A count of months or days as the date's own arithmetic takes it,
        // in an int
        SGCL_INLINE_HOT static constexpr int64_t _clamp(int64_t v) noexcept {
            return _narrow(v);
        }

        SGCL_INLINE_HOT static constexpr int _narrow(int64_t v) noexcept {
            return v > std::numeric_limits<int>::max() ? std::numeric_limits<int>::max()
                 : v < std::numeric_limits<int>::min() ? std::numeric_limits<int>::min() : int(v);
        }

        // The same time of the clock, `months` and `days` on, in one step:
        // the clock read once, the new date at its time read as date::at
        // reads it, the part of a second kept
        SGCL_API static datetime _on_clock(const datetime& t, int64_t months, int64_t days) noexcept;

        int _years = 0;
        int _months = 0;
        int _days = 0;
        duration _time;
    };

    // A stretch of time between two instants: [start, end), the start in
    // it and the end not. ISO 8601's text in its three forms with a
    // period: "2026-01-01T00:00Z/2026-02-01T00:00Z", "2026-01-01T00:00Z/P1M",
    // "P1M/2026-02-01T00:00Z". A value of two datetimes, which hold their
    // zones: it lives where a datetime does.
    class interval {
    public:
        // The empty interval at 1970-01-01T00:00:00Z
        interval() noexcept = default;

        // An end before the start is an empty interval at the start
        SGCL_INLINE_HOT interval(const datetime& start, const datetime& end) noexcept
        : _start(start)
        , _end(end - start < duration() ? start : end) {
        }

        // From the start the period on (start + p), and to the end the
        // period back (end - p); a period that goes back is an empty
        // interval at its start
        SGCL_INLINE_HOT interval(const datetime& start, const period& p) noexcept
        : interval(start, start + p) {
        }

        SGCL_INLINE_HOT interval(const period& p, const datetime& end) noexcept
        : interval(end - p, end) {
        }

        // start/end, start/period or period/end, the times as the iso8601
        // layout reads them (UTC where a time has no offset), the period
        // as period::parse reads it; the solidus or a double hyphen ("--")
        // between them; an end before the start is an error
        static expected<interval, error> parse(string_view text) noexcept;

        // The interval a literal in the program spells: parse's value, or
        // bad_expected_access<time::error> with parse's message (DESIGN 234)
        SGCL_INLINE_HOT explicit interval(string_view text)
        : interval(parse(text).value()) {
        }

        // A null pointer or a literal 0 is no text (a string_view would
        // take either in C++20, DESIGN 962)
        interval(std::nullptr_t) = delete;

        SGCL_INLINE_HOT datetime start() const noexcept {
            return _start;
        }

        SGCL_INLINE_HOT datetime end() const noexcept {
            return _end;
        }

        // end - start
        SGCL_INLINE_HOT duration length() const noexcept {
            return _end - _start;
        }

        SGCL_INLINE_HOT bool is_empty() const noexcept {
            return !(_start - _end < duration());
        }

        // Whether start <= t < end
        SGCL_INLINE_HOT bool contains(const datetime& t) const noexcept {
            return !(t - _start < duration()) && t - _end < duration();
        }

        // Whether the two share an instant (an empty one shares none)
        SGCL_INLINE_HOT bool overlaps(const interval& other) const noexcept {
            return _start - other._end < duration() && other._start - _end < duration() && !is_empty() && !other.is_empty();
        }

        // "start/end", each written as to_string() of a datetime writes it
        SGCL_API string to_string() const noexcept;

        template<class CharT, class Traits>
        friend std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const interval& i) {
            return os << i.to_string();
        }

        // The same instants (the zones they are seen in may differ)
        SGCL_INLINE_HOT friend bool operator==(const interval& a, const interval& b) noexcept {
            return a._start - b._start == duration() && a._end - b._end == duration();
        }

    private:
        datetime _start;
        datetime _end;
    };

    namespace detail {
        // The reader of a period's text, from its first byte; `at` is the
        // offset of the text in a larger one, for the errors
        class PeriodReader {
        public:
            SGCL_INLINE_HOT PeriodReader(std::string_view s, size_t at) noexcept
            : _s(s)
            , _at(at) {
            }

            SGCL_API expected<period, error> read() noexcept;

        private:
            struct Number {
                bool negative = false;
                int64_t whole = 0;
                int64_t fraction = 0;
                int fraction_digits = 0;
            };

            SGCL_INLINE_HOT static char _upper(char c) noexcept {
                return c >= 'a' && c <= 'z' ? char(c - 32) : c;
            }

            // [+|-]digits[(.|,)digits]: eighteen digits at most in each part
            SGCL_API bool _number(Number& n) noexcept;

            expected<period, error> _fail(const char* why, size_t at) const noexcept {
                return unexpected(error(string(why), _at + at));
            }

            std::string_view _s;
            size_t _at;
            size_t _i = 0;
        };

    }

    inline expected<period, error> period::parse(string_view text) noexcept {
        return detail::PeriodReader(text, 0).read();
    }

    namespace detail {
        // n in decimal at p, the sign first; p moved past it
        SGCL_INLINE_HOT char* put_decimal(char* p, int64_t n) noexcept {
            uint64_t a = n < 0 ? uint64_t(0) - uint64_t(n) : uint64_t(n);
            if (n < 0) {
                *p++ = '-';
            }
            char digits[20];
            int k = 0;
            do {
                digits[k++] = char('0' + a % 10);
                a /= 10;
            } while (a);
            while (k) {
                *p++ = digits[--k];
            }
            return p;
        }
    }

    SGCL_API period between(const date& a, const date& b) noexcept;

    SGCL_API period between(const datetime& a, const datetime& b) noexcept;

    namespace detail {
        SGCL_API expected<interval, error> read_interval(std::string_view s) noexcept;
    }

    inline expected<interval, error> interval::parse(string_view text) noexcept {
        return detail::read_interval(text);
    }

}

namespace sgcl::inline v1::txt {
    // {} of a period or an interval is its to_string()
    template<>
    struct formatter<time::period> {
        SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
            return !type;
        }

        SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
            return false;
        }

        SGCL_API static void write(format_sink& out, const time::period& p, const format_spec& spec) noexcept;
    };

    template<>
    struct formatter<time::interval> {
        SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
            return !type;
        }

        SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
            return false;
        }

        SGCL_API static void write(format_sink& out, const time::interval& i, const format_spec& spec) noexcept;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::time::period) == 24);
    static_assert(alignof(sgcl::time::period) == 8);
    static_assert(sizeof(sgcl::time::interval) == 32);
    static_assert(alignof(sgcl::time::interval) == 8);
}
#endif
// ABI layout end
