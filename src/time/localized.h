//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the formatting of
// sgcl/time/localized.h (LDML Part 4), its calendar, fields, patterns,
// skeletons and intervals, and the state of time::date_format, which the
// programs see declared only (DESIGN 571 point 2 and its second addendum)
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/detail/cldr.h>
#include <sgcl/txt/locale.h>
#include <sgcl/time/calendar.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/txt/names/detail/lookup.h>
#include <src/time/detail/cldr_dates.h>
#include <sgcl/time/zone.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::time {
    namespace detail::cldr {
        using namespace sgcl::txt::detail::cldr;

        enum : uint32_t {
            DlMonths = 0, DlDays = 6, DlQuarters = 14, DlEras = 20, DlPeriods = 21, DlDate = 27, DlTime = 31,
            DlGlue = 35, DlAtTime = 39, DlIntervalFallback = 43, DlZone = 44, DlDigits = 45, DlDecimal = 46,
            DlAppend = 47,
        };

        // What a locale's calendar is, read once
        struct Calendar {
            uint16_t index = 0;               // cldr_locales.h
            uint16_t row[DateLocalesWidth];   // the locale's DateLocales row
            uint8_t first_day = 1;            // ISO: Monday 1
            uint8_t min_days = 1;
            char hour = 'H';                  // the preferred hour letter (j)
            char allowed[2] = {'H', 0};       // the first allowed form (C)
            uint64_t key = 0;                 // the locale, packed
            time::calendar system = time::calendar::gregorian;
            // the system's record (cldr_calendars.h): the rows of the months (6), of the
            // eras, the texts of the date patterns (4), the run of CalItems, the numbering
            // of each date pattern
            uint32_t cal[13] = {};
            // the numbering of the date pattern in use (<pattern numbers=...>): 0 the
            // locale's digits, 1 the day and the year in Hebrew numerals, 2 the first
            // year of a Japanese era as 元
            uint8_t numbering = 0;
        };

        // The record of a locale in a calendar beside the Gregorian
        SGCL_API void calendar_record(Calendar& c) noexcept;

        // the era names of the system: a row of three widths, its eras each
        SGCL_API std::string_view era_name(const Calendar& c, int width, int era) noexcept;

        SGCL_API Calendar calendar_of(const txt::locale& l) noexcept;

        SGCL_INLINE_HOT std::string_view date_text(uint32_t i) noexcept {
            return DateTexts[i];
        }

        // The fields of what is written: a datetime's, or a date's at its
        // midnight in UTC
        struct Fields {
            int64_t year = 1970;
            int month = 1;
            int day = 1;
            int weekday = 4;   // ISO
            int year_day = 1;
            int hour = 0;
            int minute = 0;
            int second = 0;
            int64_t nanos = 0;
            int32_t offset = 0;           // seconds east of UTC
            std::string_view zone_name;   // "Europe/Warsaw"
            bool has_zone = false;
            bool dst = false;             // daylight saving time at the instant
            bool dst_near = false;        // a change of daylight saving time within half a year of it
            bool pattern_minutes = false; // whether the pattern shows them (for noon)
            bool pattern_seconds = false;
            int era = -1;                 // in a calendar beside the Gregorian: its era
            int month_name = 0;           // and the index of its month's name (Adar II 13)
        };

        // The fields in the calendar's own counting: the year of its era,
        // its month and day, its day of the year
        // inline: once per formatted value (regression analysis 2026-10-14, cldr date/skeleton)
        SGCL_INLINE_HOT void in_calendar(const Calendar& c, Fields& f) noexcept {
            if (c.system == time::calendar::gregorian || f.year < -32767 || f.year > 32767) {
                return;
            }
            time::date d(int(f.year), f.month, f.day);
            calendar_date cd = to_calendar(d, c.system);
            calendar_date first = cd;
            first.month = 1;
            first.day = 1;
            auto start = from_calendar(first);
            f.era = cd.era;
            f.year = cd.year;
            f.month = cd.month;
            f.day = cd.day;
            f.month_name = cd.month - 1;
            if (c.system == time::calendar::hebrew && cd.month == 7 && detail::calendars::hebrew_leap(cd.year)) {
                f.month_name = 13;   // Adar II
            }
            if (start) {
                f.year_day = int(d - *start) + 1;
            }
        }

        // Where the text goes: what fits, and a count of the whole
        struct Out {
            char* at;
            char* end;
            size_t size = 0;

            SGCL_INLINE_HOT void put(std::string_view s) noexcept {
                size_t room = size_t(end - at);
                size_t n = s.size() < room ? s.size() : room;
                for (size_t i = 0; i < n; ++i) {
                    at[i] = s[i];
                }
                at += n;
                size += s.size();
            }

            SGCL_INLINE_HOT void put(char c) noexcept {
                if (at < end) {
                    *at++ = c;
                }
                ++size;
            }
        };

        // A pattern built a character at a time: on the stack while it
        // fits, in a std::string past that. A skeleton's counts reach 255
        // a field, so a pattern has no length a fixed buffer could
        // promise: the buffers of 512 and 1024 bytes cut long ones short,
        // inside a quoted literal too (audit time 9)
        struct PatternText {
            char room[512];
            size_t n = 0;
            std::string spill;   // the whole text once it outgrew the room

            SGCL_INLINE_HOT void put(char ch) {
                if (spill.empty()) [[likely]] {
                    if (n < sizeof room) {
                        room[n++] = ch;
                        return;
                    }
                    spill.reserve(2 * sizeof room);
                    spill.assign(room, n);
                }
                spill += ch;
            }

            // A whole text, its room checked once
            SGCL_API void put(std::string_view s);

            SGCL_INLINE_HOT std::string_view view() const noexcept {
                return spill.empty() ? std::string_view(room, n) : std::string_view(spill);
            }

            SGCL_INLINE_HOT void clear() noexcept {
                n = 0;
                spill.clear();
            }
        };

        // The letters of 1..999 in Hebrew numerals, no marks: the hundreds
        // (ת for 400, taken again for 800 and 900), the tens and the units,
        // 15 and 16 as טו and טז (not יה, יו); their count, at most 5
        SGCL_API int hebrew_letters(int64_t v, std::string_view (&letters)[8]) noexcept;

        // A number in Hebrew numerals (CLDR's hebr numbering, as ICU writes
        // the day and the year of the Hebrew calendar): the letters of
        // hebrew_letters, a geresh after one letter, a gershayim before the
        // last of more; a year of the sixth millennium without its
        // thousands (5791 is תשצ״א), other thousands as their letters and
        // one geresh in front (6001 is ו׳א׳, 5000 ה׳: the thousands were
        // written as a number of their own, with a geresh of theirs and a
        // second one after it, audit time 7)
        SGCL_API void put_hebrew_number(Out& out, int64_t v) noexcept;

        // A number in the locale's digits, padded with zeros to width
        SGCL_API void put_number(Out& out, const Calendar& c, int64_t v, int width) noexcept;

        SGCL_INLINE_HOT std::string_view name(const Packed& table, uint32_t width, uint32_t row, int k) noexcept {
            return date_text(table[row * width + uint32_t(k)]);
        }

        // The day of the week as the locale counts it: 1 for its first day
        SGCL_INLINE_HOT int local_day(const Calendar& c, int weekday) noexcept {
            return (weekday - c.first_day + 7) % 7 + 1;
        }

        constexpr int64_t days_from_civil(int64_t y, int m, int d) noexcept {
            y -= m <= 2;
            int64_t era = (y >= 0 ? y : y - 399) / 400;
            int64_t yoe = y - era * 400;
            int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
            int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
            return era * 146097 + doe - 719468;
        }

        constexpr int weekday_of_days(int64_t days) noexcept {
            // 1970-01-01 was a Thursday (ISO 4)
            return int(((days % 7) + 7 + 3) % 7) + 1;
        }

        // The week of the year and the year it belongs to, by the
        // locale's first day and the least days of a first week
        SGCL_API void week_of_year(const Calendar& c, int64_t year, int year_day, int weekday, int64_t& week_year,
                                 int& week) noexcept;

        SGCL_API int week_of_month(const Calendar& c, const Fields& f) noexcept;

        // The localized GMT format: "GMT+2" short, "GMT+02:00" long
        SGCL_API void put_gmt(Out& out, const Calendar& c, int32_t offset, bool long_form) noexcept;

        // ISO 8601 offsets: X (Z for zero) and x, of 1 to 5 letters
        SGCL_API void put_iso_offset(Out& out, int32_t offset, int n, bool z) noexcept;

        // The flexible period of the day (B) of a time, as an index of
        // the periods (midnight, noon, morning1...), or -1
        SGCL_API int day_period(const Calendar& c, int hour, int minute, int second) noexcept;

        // The zones' display names, from the registered names of the
        // locale (sgcl/txt/names/<locale>.h): a metazone's or a zone's name,
        // the location format with the exemplar city, else the localized
        // GMT format, as TR35 Part 4 §7 falls back
        SGCL_API txt::detail::names::Chain zone_chain(const Calendar& c) noexcept;

        SGCL_API std::string_view zone_city(const txt::detail::names::Chain& chain, uint32_t zone) noexcept;

        SGCL_API void put_city(Out& out, const Calendar& c, const Fields& f) noexcept;

        // the location format: "czas: Warszawa", "{0} (czas letni)";
        // which: 0 generic, 1 standard, 2 daylight
        SGCL_API void put_location(Out& out, const Calendar& c, const Fields& f, uint32_t which) noexcept;

        SGCL_API void put_zone_name(Out& out, const Calendar& c, const Fields& f, char ch, bool long_form) noexcept;

        // One field of a pattern: letter ch repeated n times
        SGCL_API void put_field(Out& out, const Calendar& c, const Fields& f, char ch, int n) noexcept;

        SGCL_INLINE_HOT bool pattern_letter(char ch) noexcept {
            return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
        }

        // A pattern of CLDR's letters: a run of one letter is a field,
        // text between apostrophes is literal ('' an apostrophe), and the
        // rest stands as it is
        SGCL_API void put_pattern(Out& out, const Calendar& c, const Fields& fields, std::string_view p) noexcept;

        //----------------------------------------------------------------
        // skeletons (TR35 Part 4 §2.6.2)
        //----------------------------------------------------------------
        // The field a letter belongs to; its kind: numeric (1..2 letters
        // where the letter allows text) or text
        enum Field : int {
            FEra, FYear, FQuarter, FMonth, FWeekOfYear, FWeekOfMonth, FWeekday, FDay, FDayOfYear, FDayOfWeekInMonth,
            FPeriod, FHour, FMinute, FSecond, FFraction, FZone, FCount,
        };

        SGCL_API int field_of(char ch) noexcept;

        // A skeleton read: for each field its letter and count
        struct Skeleton {
            char letter[FCount] = {};
            uint8_t count[FCount] = {};

            bool has(int f) const noexcept {
                return letter[f] != 0;
            }

            SGCL_API bool any_date() const noexcept;

            SGCL_API bool any_time() const noexcept;
        };

        // A text's kind for a field's count: numeric fields' numbers are
        // their counts, text forms count from 0x100
        SGCL_API int field_value(char letter, int count) noexcept;

        SGCL_API Skeleton read_skeleton(std::string_view s, const Calendar& c) noexcept;

        constexpr int MissingField = 0x1000;
        constexpr int ExtraField = 0x10000;

        SGCL_API int skeleton_distance(const Skeleton& want, const Skeleton& have, int& missing) noexcept;

        // The pattern adjusted to the skeleton asked for: a field whose
        // count in the pattern is the one of the matched skeleton takes
        // the asked count, numeric to numeric and text to text (a pattern
        // that pads, dd.MM.y for yMd, keeps its padding)
        SGCL_API void adjust(string& out, std::string_view pattern, const Skeleton& want, const Skeleton& matched);

        // The locale's patterns of skeletons, its own run and then its
        // base's, the best of them for a skeleton
        struct Match {
            std::string_view pattern;
            Skeleton matched;
            int distance = 1 << 30;
            int missing = 0;
        };

        SGCL_API void best_in_run(Match& best, const Skeleton& want, const Calendar& c, uint32_t run) noexcept;

        // The skeleton of a pattern: its fields as they stand
        SGCL_API Skeleton skeleton_of_pattern(std::string_view p) noexcept;

        // The best of the locale's patterns for a skeleton: its four date
        // and four time patterns, each under the skeleton of its own
        // fields, and its availableFormats, which win a tie (ICU's
        // DateTimePatternGenerator takes both, the second over the first)
        // the same over a run of CalItems, a calendar's beside the Gregorian
        SGCL_API void best_in_calendar_run(Match& best, const Skeleton& want, const Calendar& c, uint32_t run) noexcept;

        SGCL_API Match best_pattern(const Skeleton& want, const Calendar& c) noexcept;

        // The pattern joining a date and a time of a date's length (full
        // 0 .. short 3): the atTime form for full and long where the
        // locale has one ("… 'at' …"), the plain one otherwise, as ICU
        SGCL_API std::string_view glue_of(const Calendar& c, uint32_t length) noexcept;

        // The skeleton's fields of the date alone, or of the time alone
        SGCL_API Skeleton part(const Skeleton& s, bool date) noexcept;

        SGCL_API void join(string& out, std::string_view glue, const string& date, const string& time);

        // The pattern for a skeleton: the best of the locale's, adjusted;
        // a date and a time matched apart and joined when no one pattern
        // has both; a field still missing appended as appendItems does
        SGCL_API string pattern_of_skeleton(std::string_view skeleton, const Calendar& c);

        // inline: once per formatted value (regression analysis 2026-10-14, cldr date/skeleton)
        SGCL_INLINE_HOT Fields fields_of(const datetime& t, const string& zone_name) noexcept {
            Fields f;
            time::date d = t.date();
            f.year = d.year();
            f.month = int(d.month());
            f.day = d.day();
            f.weekday = int(d.weekday());
            f.year_day = d.year_day();
            f.hour = t.hour();
            f.minute = t.minute();
            f.second = t.second();
            f.nanos = t.nanosecond();
            f.offset = int32_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::nanoseconds(t.offset())).count());
            f.zone_name = zone_name.as_string_view();
            f.has_zone = true;
            f.dst = t.is_dst();
            // a zone that keeps daylight saving time near the instant has a
            // generic name of its own; one that does not is named by its
            // standard name (TR35 Part 4 §7)
            time::zone z = t.zone();
            constexpr int64_t half_year = int64_t(184) * 86400;
            for (auto change : {z.next_transition(t), z.previous_transition(t)}) {
                if (change && (change->unix_seconds() - t.unix_seconds() < half_year && t.unix_seconds() - change->unix_seconds() < half_year)) {
                    f.dst_near = f.dst_near || change->is_dst() != f.dst || f.dst;
                }
            }
            f.dst_near = f.dst_near || f.dst;
            return f;
        }

        // inline: once per formatted value (regression analysis 2026-10-14, cldr date/skeleton)
        SGCL_INLINE_HOT Fields fields_of(const time::date& d) noexcept {
            Fields f;
            f.year = d.year();
            f.month = int(d.month());
            f.day = d.day();
            f.weekday = int(d.weekday());
            f.year_day = d.year_day();
            return f;
        }

        SGCL_API string render(const Calendar& c, const Fields& gregorian, std::string_view pattern);

        // The pattern of the styles: the date's, the time's, or both
        // joined by the date length's pattern (its atTime form when there
        // is one, as ICU writes "… at 2:05 PM")
        SGCL_API string pattern_of_styles(const Calendar& c, style date, style time);
    }

    namespace detail::cldr {
        //----------------------------------------------------------------
        // intervals (TR35 Part 4 §2.6.3)
        //----------------------------------------------------------------
        // The greatest field two times differ in: G y M d a h m s, or -1
        // when they are the same to the second
        enum : int { GEra, GYear, GMonth, GDay, GPeriod, GHour, GMinute, GSecond };

        SGCL_API int greatest_difference(const Fields& a, const Fields& b) noexcept;

        // The pattern written with the first time up to the first field
        // that repeats one already written, and the rest with the second
        SGCL_API size_t interval_split(std::string_view p) noexcept;

        struct IntervalMatch {
            Skeleton matched;
            int distance = 1 << 30;
            uint32_t skeleton = UINT32_MAX;
        };

        SGCL_API void best_interval_in_run(IntervalMatch& best, const Skeleton& want, const Calendar& c, uint32_t run) noexcept;

        // The interval pattern of a skeleton for a greatest difference:
        // the locale's own run first, then its base's
        SGCL_API std::string_view interval_pattern(const Calendar& c, uint32_t skeleton, int greatest) noexcept;

        SGCL_API string interval_fallback(const Calendar& c, const string& a, const string& b);

        SGCL_API string interval(const Calendar& c, const Fields& a, const Fields& b, std::string_view skeleton_text);
    }

    namespace detail {
        // What a date_format resolved: the locale's calendar and the
        // pattern, shared by the copies (neither changes after the
        // constructor)
        struct DateFormatState {
            cldr::Calendar calendar;
            string pattern;
        };
    }

    namespace detail::cldr {
        // The calendar of a locale and the pattern of the styles, as a
        // date_format resolves them: the numbering of the date pattern in
        // use set from the date's length in a calendar beside the
        // Gregorian
        SGCL_API void resolve_styles(Calendar& c, string& pattern, const txt::locale& l, style date, style time);
    }
}
