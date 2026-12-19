//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/time/date.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/time/date.h>
#include <sgcl/time/error.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::time {
    string to_string(month m) noexcept {
        static constexpr const char* Names[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
        unsigned i = static_cast<unsigned>(m) - 1;
        return i < 12 ? string(Names[i]) : string("%!Month(" + std::to_string(static_cast<unsigned>(m)) + ")");
    }

    string to_string(weekday d) noexcept {
        static constexpr const char* Names[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
        unsigned i = static_cast<unsigned>(d) - 1;
        return i < 7 ? string(Names[i]) : string("%!Weekday(" + std::to_string(static_cast<unsigned>(d)) + ")");
    }

    size_t date::_digits_at(const char* s, size_t n, size_t i) noexcept {
        size_t j = i;
        while (j < n && s[j] >= '0' && s[j] <= '9') {
            ++j;
        }
        return j - i;
    }

    string date::to_string() const noexcept {
        auto f = _fields();
        int y = static_cast<int>(f.year());
        unsigned m = static_cast<unsigned>(f.month());
        unsigned d = static_cast<unsigned>(f.day());
        char text[16];   // "-32767-12-31", 12 bytes
        char* out = text;
        if (y < 0) {
            *out++ = '-';
            y = -y;
        }
        char digits[8];
        int n = 0;
        do {
            digits[n++] = static_cast<char>('0' + y % 10);
            y /= 10;
        } while (y != 0);
        for (int pad = n; pad < 4; ++pad) {
            *out++ = '0';
        }
        while (n != 0) {
            *out++ = digits[--n];
        }
        *out++ = '-';
        *out++ = static_cast<char>('0' + m / 10);
        *out++ = static_cast<char>('0' + m % 10);
        *out++ = '-';
        *out++ = static_cast<char>('0' + d / 10);
        *out++ = static_cast<char>('0' + d % 10);
        return string(text, static_cast<size_t>(out - text));
    }

    namespace detail {
        auto DateReader::parse(std::string_view text) noexcept -> expected<date, error> {
            const char* s = text.data();
            size_t n = text.size();
            size_t i = 0;
            auto is_digit = [&](size_t at) { return at < n && s[at] >= '0' && s[at] <= '9'; };
            auto fail = [](const char* message, size_t at) { return expected<date, error>(unexpect, error(message, at)); };
            // The number of `count` digits at `at`, or -1 when they are not all digits
            auto number = [&](size_t at, size_t count) {
                int v = 0;
                for (size_t k = 0; k < count; ++k) {
                    if (!is_digit(at + k)) {
                        return -1;
                    }
                    v = v * 10 + (s[at + k] - '0');
                }
                return v;
            };

            // The year: a sign or none, then the digits up to the first
            // character that is not one
            bool negative = false;
            if (i < n && (s[i] == '+' || s[i] == '-')) {
                negative = s[i] == '-';
                ++i;
            }
            size_t year_at = i;
            size_t run = year_at;
            while (is_digit(run)) {
                ++run;
            }
            size_t digits = run - year_at;
            bool extended = run < n && s[run] == '-';
            bool basic_week = run == year_at + 4 && run < n && s[run] == 'W';
            size_t year_digits = 4;
            if (extended) {
                if (digits != 4 && digits != 5) {
                    return fail("a year of four or five digits expected", year_at);
                }
                year_digits = digits;
            } else if (!basic_week && digits != 8 && digits != 7) {
                return fail(digits < 4 ? "a year of four digits expected" : "a date expected: 2026-09-24, 2026-W39-4 or 2026-267", year_at);
            }
            int year = number(year_at, year_digits);
            if (negative && year == 0) {
                return fail("a year of zero has no minus sign", year_at - 1);   // ISO 8601 forbids -0000
            }
            if (negative) {
                year = -year;
            }
            if (year < date::MinYear || year > date::MaxYear) {
                return fail("a year from -32767 to 32767 expected", year_at);
            }
            i = year_at + year_digits;
            if (extended) {
                ++i;   // the hyphen
            }

            int64_t days = 0;
            if (i < n && s[i] == 'W') {
                // The week date: the Monday of week 1 is the Monday on or
                // before the 4th of January, which is always in week 1
                size_t week_at = ++i;
                int week = number(week_at, 2);
                if (week < 1 || week > iso_weeks_in(year)) {
                    return fail("a week from 01 to 52, or 53 in a long year, expected", week_at);
                }
                i += 2;
                if (extended) {
                    if (i >= n || s[i] != '-') {
                        return fail("a hyphen and a day of the week expected", i);
                    }
                    ++i;
                }
                size_t weekday_at = i;
                int wd = number(weekday_at, 1);
                if (wd < 1 || wd > 7) {
                    return fail("a day of the week from 1 to 7 expected", weekday_at);
                }
                i += 1;
                int64_t jan4 = days_from_civil(year, 1) + 3;
                int64_t jan4_weekday = static_cast<int64_t>(std::chrono::weekday(std::chrono::sys_days(std::chrono::days(jan4))).iso_encoding());
                days = jan4 - (jan4_weekday - 1) + int64_t(week - 1) * 7 + (wd - 1);
                if (days < date::MinDays || days > date::MaxDays) {
                    return fail("a date from -32767-01-01 to 32767-12-31 expected", year_at);
                }
            } else if (date::_digits_at(s, n, i) == 3) {
                // The ordinal date: the day of the year, three digits where a
                // calendar date has two and two
                size_t ordinal_at = i;
                int ordinal = number(ordinal_at, 3);
                int length = std::chrono::year(year).is_leap() ? 366 : 365;
                if (ordinal < 1 || ordinal > length) {
                    return fail(length == 366 ? "a day of the year from 001 to 366 expected" : "a day of the year from 001 to 365 expected", ordinal_at);
                }
                i += 3;
                days = days_from_civil(year, 1) + ordinal - 1;
            } else {
                // The calendar date
                size_t month_at = i;
                int month = number(month_at, 2);
                if (month < 1 || month > 12) {
                    return fail("a month from 01 to 12 expected", month_at);
                }
                i += 2;
                if (extended) {
                    if (i >= n || s[i] != '-') {
                        return fail("a hyphen and a day of the month expected", i);
                    }
                    ++i;
                }
                size_t day_at = i;
                int day = number(day_at, 2);
                if (day < 1 || !date::is_valid(year, month, day)) {
                    return fail("a day that the month has expected", day_at);
                }
                i += 2;
                days = days_from_civil(year, static_cast<unsigned>(month)) + day - 1;
            }
            if (i != n) {
                return fail("the end of the date expected", i);
            }
            return date::_of(static_cast<int32_t>(days));
        }
    }
}
