//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/time/calendar.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/time/calendar.h>
#include <sgcl/time/date.h>
#include <sgcl/time/detail/cldr_calendars.h>
#include <sgcl/time/error.h>
#include <sgcl/txt/locale.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>

namespace sgcl::inline v1::time {
    namespace detail::calendars {
        int japanese_era(int64_t days) noexcept {
            using txt::detail::cldr::JapaneseEraStarts;
            int lo = 0, hi = int(std::size(JapaneseEraStarts));
            while (lo < hi) {
                int mid = (lo + hi) / 2;
                if (japanese_start_days(JapaneseEraStarts[mid]) <= days) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }
            return lo - 1;
        }
    }

    calendar_date to_calendar(const date& d, calendar c) noexcept {
        using namespace detail::calendars;
        int64_t days = d - date();
        calendar_date out;
        out.calendar = c;
        out.era = 0;
        int64_t y = 0;
        int m = 1, dd = 1;
        switch (c) {
        case calendar::gregorian:
        case calendar::buddhist:
        case calendar::japanese: {
            y = d.year();
            m = int(d.month());
            dd = d.day();
            if (c == calendar::gregorian) {
                out.era = y > 0 ? 1 : 0;
                y = y > 0 ? y : 1 - y;
            } else if (c == calendar::buddhist) {
                y += 543;
            } else {
                // before the first era: Taika's years, 0 and below (601 is
                // Taika -43), as ICU counts them
                int era = japanese_era(days);
                era = era < 0 ? 0 : era;
                out.era = era;
                y = y - int64_t(txt::detail::cldr::JapaneseEraStarts[era] >> 9) + 1;
            }
            break;
        }
        case calendar::persian:
            persian_of(days + JulianOf1970, y, m, dd);
            break;
        case calendar::islamic:
        case calendar::islamic_civil:
            islamic_of(days + JulianOf1970, y, m, dd);
            break;
        case calendar::islamic_umalqura:
            umalqura_of(days + JulianOf1970, y, m, dd);
            break;
        case calendar::hebrew:
            hebrew_of(days + FixedOf1970, y, m, dd);
            break;
        }
        out.year = int(y);
        out.month = m;
        out.day = dd;
        return out;
    }

    expected<date, error> from_calendar(const calendar_date& c) noexcept {
        using namespace detail::calendars;
        int64_t y = c.year;
        int m = c.month, dd = c.day;
        auto fail = [](const char* why) { return expected<date, error>(unexpected(error(string(why)))); };
        int64_t days = 0;
        switch (c.calendar) {
        case calendar::gregorian:
        case calendar::buddhist:
        case calendar::japanese: {
            int64_t g = y;
            if (c.calendar == calendar::gregorian) {
                if ((c.era != 0 && c.era != 1) || y < 1) {
                    return fail("a year of the Gregorian calendar is 1 or more in era 0 (BC) or 1 (AD)");
                }
                g = c.era == 0 ? 1 - y : y;
            } else if (c.calendar == calendar::buddhist) {
                g = y - 543;
            } else {
                if (c.era < 0 || size_t(c.era) >= std::size(txt::detail::cldr::JapaneseEraStarts)) {
                    return fail("not an era of the Japanese calendar");
                }
                g = int64_t(txt::detail::cldr::JapaneseEraStarts[c.era] >> 9) + y - 1;
            }
            if (!date::is_valid(int(g), m, dd)) {
                return fail("no such day in the calendar");
            }
            date d(int(g), m, dd);
            if (c.calendar == calendar::japanese && to_calendar(d, calendar::japanese).era != c.era) {
                return fail("the day is not in that era of the Japanese calendar");
            }
            return d;
        }
        case calendar::persian:
            if (m < 1 || m > 12 || dd < 1 || dd > persian_month_days(y, m)) {
                return fail("no such day in the calendar");
            }
            days = persian_jd(y, m, dd) - JulianOf1970;
            break;
        case calendar::islamic:
        case calendar::islamic_civil:
            if (m < 1 || m > 12 || dd < 1 || dd > islamic_month_days(y, m)) {
                return fail("no such day in the calendar");
            }
            days = islamic_jd(y, m, dd) - JulianOf1970;
            break;
        case calendar::islamic_umalqura:
            if (m < 1 || m > 12 || dd < 1 || dd > umalqura_month_days(y, m)) {
                return fail("no such day in the calendar");
            }
            days = umalqura_jd(y, m, dd) - JulianOf1970;
            break;
        case calendar::hebrew: {
            if (m < 1 || m > 13 || dd < 1 || dd > 30) {
                return fail("no such day in the calendar");
            }
            int64_t first, next;
            hebrew_years(y, first, next);
            bool leap = hebrew_leap(y);
            if (dd > hebrew_month_days(next - first, leap, m)) {
                return fail("no such day in the calendar");
            }
            days = hebrew_fixed(first, next - first, leap, m, dd) - FixedOf1970;
            break;
        }
        }
        if (days < -12687428 || days > 11248737) {
            return fail("the day is outside the range of a date");
        }
        return date(1970, 1, 1).add_days(int(days));
    }

    calendar calendar_of(const txt::locale& l) noexcept {
        std::string_view k = l.calendar_keyword();
        if (!k.empty()) {
            if (k == "gregory" || k == "iso8601") return calendar::gregorian;
            if (k == "buddhist") return calendar::buddhist;
            if (k == "japanese") return calendar::japanese;
            if (k == "persian") return calendar::persian;
            if (k == "islamic") return calendar::islamic;
            if (k == "islamic-civil" || k == "islamic-tbla") return calendar::islamic_civil;
            if (k == "islamic-umalqura" || k == "islamic-rgsa") return calendar::islamic_umalqura;
            if (k == "hebrew") return calendar::hebrew;
            return calendar::gregorian;
        }
        using A = txt::detail::cldr::LocaleAccess;
        uint32_t region = A::region(txt::detail::cldr::maximize(A::key(l)));
        for (uint32_t e : txt::detail::cldr::CalendarPreference) {
            if ((e >> 3) == region) {
                return calendar(e & 7);
            }
        }
        return calendar::gregorian;
    }
}
