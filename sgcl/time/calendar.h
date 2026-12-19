//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/time/detail/cldr_calendars.h>   // IWYU pragma: keep (header_budget: no other header of sgcl/ includes it, nothing here uses it)
#include <sgcl/txt/locale.h>
#include <sgcl/time/date.h>
#include <sgcl/time/detail/persian.h>
#include <sgcl/time/detail/umalqura.h>
#include <sgcl/time/error.h>

#include <cstdint>
#include <iterator>
#include <string_view>

// The calendars beside the Gregorian that the time module counts in: a date
// of the module seen as a date of the Buddhist calendar of Thailand, the
// Japanese one with its eras, the Persian (solar Hijri) of Iran and
// Afghanistan, the Islamic one in its tabular civil form and in the Umm
// al-Qura form of Saudi Arabia, and the Hebrew. Written from their
// definitions: the Buddhist years 543 ahead of the Gregorian; the Japanese
// eras from CLDR's table of their starts; the Persian by its arithmetic of
// a 33-year cycle (a year leap when (25y + 11) mod 33 is under 8), with
// the leap day of 78 of its years from 1502 AP on moved a year later as ICU
// moves it (detail/persian.h); the
// tabular Islamic by its 30-year cycle (leap when (14 + 11y) mod 30 is under
// 11) from 16 July 622; the Umm al-Qura by its table of month lengths
// (1300–1600 AH, detail/umalqura.h), the tabular one outside it; the Hebrew
// by the molad and the postponements of Rosh Hashanah (E. M. Reingold and
// N. Dershowitz, Calendrical Calculations, chapter 8).
namespace sgcl::inline v1::time {
    enum class calendar : uint8_t {
        gregorian,
        buddhist,
        japanese,
        persian,
        islamic,            // the tabular civil one, as ICU's "islamic" defaults to here
        islamic_civil,
        islamic_umalqura,
        hebrew,
    };

    // A date of a calendar: the era (the Japanese calendar's are numbered as
    // CLDR numbers them, Reiwa 236; one era 0 for the others but the
    // Gregorian, whose 1 is AD), the year of the era, the month (1 to 12, the
    // Hebrew 1 to 13 counted from Tishri with Adar I the sixth in a leap year
    // and skipped in a common one), the day
    struct calendar_date {
        time::calendar calendar = time::calendar::gregorian;
        int era = 1;
        int year = 1970;
        int month = 1;
        int day = 1;

        friend constexpr bool operator==(const calendar_date&, const calendar_date&) noexcept = default;
    };

    namespace detail::calendars {
        // days since 1970-01-01 of Julian day numbers (the count at noon) and
        // of fixed dates (R.D. 1 is 0001-01-01 of the proleptic Gregorian)
        inline constexpr int64_t JulianOf1970 = 2440588;
        inline constexpr int64_t FixedOf1970 = 719163;

        SGCL_INLINE_HOT constexpr int64_t floor_div(int64_t a, int64_t b) noexcept {
            int64_t q = a / b;
            return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
        }

        SGCL_INLINE_HOT constexpr int64_t mod(int64_t a, int64_t b) noexcept {
            return a - floor_div(a, b) * b;
        }

        //--------------------------------------------------------------------
        // Persian, 33-year arithmetic: Farvardin 1 of year 1 is the Julian day 1948320
        //--------------------------------------------------------------------
        inline constexpr int64_t PersianEpoch = 1948320;

        // whether the leap day of a year of the rule moved to the next
        // (detail/persian.h): one comparison for the years before 1502
        constexpr bool persian_moved(int64_t y) noexcept {
            if (y < PersianLeapMoved[0] || y > PersianLeapMoved[std::size(PersianLeapMoved) - 1]) {
                return false;
            }
            size_t lo = 0, hi = std::size(PersianLeapMoved);
            while (lo < hi) {
                size_t mid = (lo + hi) / 2;
                if (PersianLeapMoved[mid] < y) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }
            return lo < std::size(PersianLeapMoved) && PersianLeapMoved[lo] == y;
        }

        SGCL_INLINE_HOT constexpr bool persian_leap(int64_t y) noexcept {
            return (mod(25 * y + 11, 33) < 8 && !persian_moved(y)) || persian_moved(y - 1);
        }

        SGCL_INLINE_HOT constexpr int64_t persian_new_year(int64_t y) noexcept {
            // the Julian day of 1 Farvardin: 365 days a year and the leap
            // days of the years before, less the one a moved year did not have
            return PersianEpoch + 365 * (y - 1) + floor_div(8 * y + 21, 33) - (persian_moved(y - 1) ? 1 : 0);
        }

        inline constexpr int PersianMonthStart[] = {0, 31, 62, 93, 124, 155, 186, 216, 246, 276, 306, 336};

        constexpr void persian_of(int64_t jd, int64_t& y, int& m, int& d) noexcept {
            int64_t since = jd - PersianEpoch;
            y = 1 + floor_div(33 * since + 3, 12053);
            while (persian_new_year(y) > jd) {
                --y;
            }
            while (persian_new_year(y + 1) <= jd) {
                ++y;
            }
            int64_t day_of_year = jd - persian_new_year(y);
            int k = day_of_year < 186 ? int(day_of_year / 31) : int((day_of_year - 6) / 30);
            k = k > 11 ? 11 : k;
            m = k + 1;
            d = int(day_of_year - PersianMonthStart[k]) + 1;
        }

        SGCL_INLINE_HOT constexpr int64_t persian_jd(int64_t y, int m, int d) noexcept {
            return persian_new_year(y) + PersianMonthStart[m - 1] + d - 1;
        }

        SGCL_INLINE_HOT constexpr int persian_month_days(int64_t y, int m) noexcept {
            return m <= 6 ? 31 : m <= 11 ? 30 : persian_leap(y) ? 30 : 29;
        }

        //--------------------------------------------------------------------
        // the tabular Islamic calendar: 1 Muharram 1 is the Julian day 1948440
        //--------------------------------------------------------------------
        inline constexpr int64_t IslamicEpoch = 1948440;

        SGCL_INLINE_HOT constexpr bool islamic_leap(int64_t y) noexcept {
            return mod(14 + 11 * y, 30) < 11;
        }

        SGCL_INLINE_HOT constexpr int64_t islamic_month_start(int64_t y, int m) noexcept {
            // the days before month m (1-based) of year y: 30 and 29 by turns
            return (59 * int64_t(m - 1) + 1) / 2 + (y - 1) * 354 + floor_div(3 + 11 * y, 30);
        }

        SGCL_INLINE_HOT constexpr int64_t islamic_jd(int64_t y, int m, int d) noexcept {
            return IslamicEpoch - 1 + islamic_month_start(y, m) + d;
        }

        SGCL_INLINE_HOT constexpr int islamic_month_days(int64_t y, int m) noexcept {
            return m == 12 ? (islamic_leap(y) ? 30 : 29) : (m % 2 ? 30 : 29);
        }

        constexpr void islamic_of(int64_t jd, int64_t& y, int& m, int& d) noexcept {
            int64_t days = jd - IslamicEpoch;
            y = floor_div(30 * days + 10646, 10631);
            while (islamic_jd(y, 1, 1) > jd) {
                --y;
            }
            while (islamic_jd(y + 1, 1, 1) <= jd) {
                ++y;
            }
            m = 12;
            while (m > 1 && islamic_jd(y, m, 1) > jd) {
                --m;
            }
            d = int(jd - islamic_jd(y, m, 1)) + 1;
        }

        //--------------------------------------------------------------------
        // Umm al-Qura: the table's years month by month, the tabular outside it
        //--------------------------------------------------------------------
        SGCL_INLINE_HOT constexpr bool umalqura_in_table(int64_t y) noexcept {
            return y >= UmalquraFirstYear && y < UmalquraFirstYear + int64_t(std::size(UmalquraMonths));
        }

        // a year's months: bit k is 1 where month k + 1 has 30 days
        SGCL_INLINE_HOT constexpr int umalqura_month_days(int64_t y, int m) noexcept {
            if (!umalqura_in_table(y)) {
                return islamic_month_days(y, m);
            }
            return (UmalquraMonths[y - UmalquraFirstYear] >> (m - 1)) & 1 ? 30 : 29;
        }

        constexpr int64_t umalqura_new_year(int64_t y) noexcept {
            if (!umalqura_in_table(y)) {
                return islamic_jd(y, 1, 1);
            }
            int64_t jd = UmalquraFirstJulianDay;
            for (int64_t k = UmalquraFirstYear; k < y; ++k) {
                jd += 354 + __builtin_popcount(UmalquraMonths[k - UmalquraFirstYear] & 0xFFF) - 6;
            }
            return jd;
        }

        constexpr int64_t umalqura_jd(int64_t y, int m, int d) noexcept {
            if (!umalqura_in_table(y)) {
                return islamic_jd(y, m, d);
            }
            int64_t jd = umalqura_new_year(y);
            for (int k = 1; k < m; ++k) {
                jd += umalqura_month_days(y, k);
            }
            return jd + d - 1;
        }

        constexpr void umalqura_of(int64_t jd, int64_t& y, int& m, int& d) noexcept {
            int64_t first = UmalquraFirstJulianDay;
            int64_t last = umalqura_new_year(UmalquraFirstYear + int64_t(std::size(UmalquraMonths)));
            if (jd < first || jd >= last) {
                islamic_of(jd, y, m, d);
                return;
            }
            y = UmalquraFirstYear;
            int64_t start = first;
            for (;;) {
                int64_t length = 354 + __builtin_popcount(UmalquraMonths[y - UmalquraFirstYear] & 0xFFF) - 6;
                if (jd < start + length) {
                    break;
                }
                start += length;
                ++y;
            }
            m = 1;
            while (jd >= start + umalqura_month_days(y, m)) {
                start += umalqura_month_days(y, m);
                ++m;
            }
            d = int(jd - start) + 1;
        }

        //--------------------------------------------------------------------
        // Hebrew (Calendrical Calculations, 8.1): fixed dates
        //--------------------------------------------------------------------
        inline constexpr int64_t HebrewEpoch = -1373427;   // R.D. of 1 Tishri AM 1

        SGCL_INLINE_HOT constexpr bool hebrew_leap(int64_t y) noexcept {
            return mod(7 * y + 1, 19) < 7;
        }

        // the days from the epoch to the molad of Tishri of year y, Rosh
        // Hashanah put off a day when the molad falls on Sunday, Wednesday or
        // Friday (the first postponement)
        constexpr int64_t hebrew_elapsed(int64_t y) noexcept {
            int64_t months = floor_div(235 * y - 234, 19);
            int64_t parts = 12084 + 13753 * months;
            int64_t day = 29 * months + floor_div(parts, 25920);
            return mod(3 * (day + 1), 7) < 3 ? day + 1 : day;
        }

        // the postponements that keep a year to 353-355 or 383-385 days, from
        // the elapsed days of the year before, the year and the year after
        SGCL_INLINE_HOT constexpr int64_t hebrew_delay(int64_t before, int64_t year, int64_t after) noexcept {
            return after - year == 356 ? 2 : year - before == 382 ? 1 : 0;
        }

        // Rosh Hashanah of year y and of y + 1 (fixed dates), the four
        // elapsed counts they need worked out once
        constexpr void hebrew_years(int64_t y, int64_t& first, int64_t& next) noexcept {
            int64_t e0 = hebrew_elapsed(y - 1), e1 = hebrew_elapsed(y), e2 = hebrew_elapsed(y + 1), e3 = hebrew_elapsed(y + 2);
            first = HebrewEpoch + e1 + hebrew_delay(e0, e1, e2);
            next = HebrewEpoch + e2 + hebrew_delay(e1, e2, e3);
        }

        // a month counted from Tishri 1 to 13 (6 Adar I, 7 Adar or Adar II),
        // in a year of `length` days
        SGCL_INLINE_HOT constexpr int hebrew_month_days(int64_t length, bool leap, int m) noexcept {
            switch (m) {
            case 1: return 30;                                   // Tishri
            case 2: return length % 10 == 5 ? 30 : 29;           // Heshvan, long in a complete year
            case 3: return length % 10 == 3 ? 29 : 30;           // Kislev, short in a deficient year
            case 4: return 29;                                   // Tevet
            case 5: return 30;                                   // Shevat
            case 6: return leap ? 30 : 0;                        // Adar I, only in a leap year
            case 7: return 29;                                   // Adar, Adar II
            case 8: return 30;                                   // Nisan
            case 9: return 29;                                   // Iyar
            case 10: return 30;                                  // Sivan
            case 11: return 29;                                  // Tammuz
            case 12: return 30;                                  // Av
            default: return 29;                                  // Elul
            }
        }

        // the fixed date of a day of a month, the year's first day and length known
        constexpr int64_t hebrew_fixed(int64_t first, int64_t length, bool leap, int m, int d) noexcept {
            int64_t f = first;
            for (int k = 1; k < m; ++k) {
                f += hebrew_month_days(length, leap, k);
            }
            return f + d - 1;
        }

        constexpr void hebrew_of(int64_t fixed, int64_t& y, int& m, int& d) noexcept {
            // the year: about 365.2468 days a year from the epoch, then the
            // one whose Rosh Hashanah is the last on or before the day
            y = floor_div((fixed - HebrewEpoch) * 98496, 35975351) + 1;
            int64_t first, next;
            for (;;) {
                hebrew_years(y, first, next);
                if (first > fixed) {
                    --y;
                } else if (next <= fixed) {
                    ++y;
                } else {
                    break;
                }
            }
            int64_t length = next - first;
            bool leap = hebrew_leap(y);
            int64_t start = first;
            m = 1;
            while (m < 13 && fixed >= start + hebrew_month_days(length, leap, m)) {
                start += hebrew_month_days(length, leap, m);
                ++m;
            }
            d = int(fixed - start) + 1;
        }

        //--------------------------------------------------------------------
        // Japanese eras
        //--------------------------------------------------------------------
        SGCL_INLINE_HOT constexpr int64_t japanese_start_days(uint32_t packed) noexcept {
            return time::detail::days_from_civil(int64_t(packed >> 9), unsigned((packed >> 5) & 15)) + int64_t(packed & 31) - 1;
        }

        // the era of a day: the last that started on or before it, or none
        // (-1) before the first
        SGCL_API int japanese_era(int64_t days) noexcept;
    }

    // The date in a calendar
    SGCL_API calendar_date to_calendar(const date& d, calendar c) noexcept;

    // The date of a calendar's date, or an error when the calendar has no
    // such day (a 31st of a month of 30, a Hebrew Adar I in a common year)
    SGCL_API expected<date, error> from_calendar(const calendar_date& c) noexcept;

    // The calendar a locale writes dates in: its -u-ca- keyword where it is
    // one of these ("th-TH-u-ca-gregory", "ja-u-ca-japanese",
    // "ar-SA-u-ca-islamic-umalqura"), else the one its region prefers when
    // that is not the Gregorian (Thailand the Buddhist, Iran and Afghanistan
    // the Persian), else the Gregorian
    SGCL_API calendar calendar_of(const txt::locale& l) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::time::calendar_date) == 20);
    static_assert(alignof(sgcl::time::calendar_date) == 4);
    static_assert(offsetof(sgcl::time::calendar_date, calendar) == 0);
    static_assert(offsetof(sgcl::time::calendar_date, era) == 4);
    static_assert(offsetof(sgcl::time::calendar_date, year) == 8);
    static_assert(offsetof(sgcl::time::calendar_date, month) == 12);
    static_assert(offsetof(sgcl::time::calendar_date, day) == 16);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
