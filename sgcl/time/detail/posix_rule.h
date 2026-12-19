//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/time/date.h>
#include <sgcl/time/error.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// The TZ string of POSIX (XBD 8.3), with the two extensions of RFC 9636
// 3.3.1 (the footer of a TZif file of version 3): the hours of a rule's
// time from -167 to 167, and daylight saving time all year round when
// it starts on January 1 at 0:00 and ends at 24:00 plus the difference on
// December 31 ("EST5EDT,0/0,J365/25"). Written from the two texts.
//
//     std offset [dst [offset] [,start[/time],end[/time]]]
//
// A name is three or more letters, or three or more letters, digits,
// '+' and '-' between '<' and '>'; an offset is [+|-]hh[:mm[:ss]] and is
// the one POSIX means, what is added to the local time to give UTC (west
// positive: "CET-1" is one hour east). A date is Jn (1 to 365, February
// 29 never counted), n (0 to 365, counted) or Mm.w.d (day d, Sunday 0, of
// week w of month m, week 5 the last). A time defaults to 02:00:00, a
// DST offset to one hour ahead of the standard one; a DST name with no
// rule takes the rule of the United States, as tzcode does
// (",M3.2.0,M11.1.0").
namespace sgcl::inline v1::time::detail {
    struct PosixDate {
        char kind = 'M';            // 'J': Jn, 'n': n, 'M': Mm.w.d
        int16_t day = 0;            // of Jn and n
        uint8_t month = 1;          // of Mm.w.d
        uint8_t week = 1;
        uint8_t weekday = 0;        // Sunday 0
    };

    struct PosixRule {
        std::string std_name;
        int32_t std_offset = 0;     // seconds east of UTC (the sign of POSIX turned round)
        bool has_dst = false;
        std::string dst_name;
        int32_t dst_offset = 0;
        PosixDate start, end;
        int32_t start_time = 7200;  // seconds of the local time then in force, -167h to 167h
        int32_t end_time = 7200;
    };

    class PosixReader {
    public:
        SGCL_INLINE_HOT explicit PosixReader(std::string_view text) noexcept
        : _s(text) {
        }

        SGCL_API expected<PosixRule, error> read() noexcept;

    private:
        static expected<PosixRule, error> _fail(const char* message, size_t at) noexcept {
            return unexpected(error(message, at));
        }

        SGCL_INLINE_HOT static bool _alpha(char c) noexcept {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        }

        SGCL_INLINE_HOT static bool _digit(char c) noexcept {
            return c >= '0' && c <= '9';
        }

        SGCL_API bool _name(std::string& out) noexcept;

        // A number of one or more digits, at most `max`
        SGCL_API bool _number(int& out, int max) noexcept;

        // [+|-]hh[:mm[:ss]] in seconds, hours up to max_hours
        SGCL_API bool _offset(int32_t& out, int max_hours) noexcept;

        SGCL_API bool _date(PosixDate& d) noexcept;

        // /time, hours -167 to 167 (RFC 9636's extension); none: 02:00
        SGCL_INLINE_HOT bool _time(int32_t& out) noexcept {
            if (_i < _s.size() && _s[_i] == '/') {
                ++_i;
                return _offset(out, 167);
            }
            return true;
        }

        std::string_view _s;
        size_t _i = 0;
    };

    SGCL_INLINE_HOT expected<PosixRule, error> read_posix(std::string_view text) noexcept {
        return PosixReader(text).read();
    }

    SGCL_INLINE_HOT constexpr bool posix_leap(int64_t year) noexcept {
        return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    }

    // The day (days since 1970-01-01) a date of the rule falls on in a
    // year whose January 1 is the day jan1: the month's first day from
    // the days of the months before it, its day of the week from the
    // count's remainder by seven, the fifth week the month's last
    SGCL_API int64_t posix_day(const PosixDate& d, int64_t year, int64_t jan1) noexcept;

    // The same in any year
    SGCL_INLINE_HOT int64_t posix_day(const PosixDate& d, int64_t year) noexcept {
        return posix_day(d, year, days_from_civil(year, 1));
    }

    // The two changes of a year, as seconds since 1970 UTC: to daylight
    // saving time at the start (a time of the standard offset) and back
    // at the end (a time of the daylight one)
    struct PosixYear {
        int64_t start;
        int64_t end;
    };

    // (of a PosixRule, or of anything with its fields of numbers)
    template<class Rule>
    SGCL_INLINE_HOT PosixYear posix_changes(const Rule& r, int64_t year, int64_t jan1) noexcept {
        return {posix_day(r.start, year, jan1) * 86400 + r.start_time - r.std_offset,
                posix_day(r.end, year, jan1) * 86400 + r.end_time - r.dst_offset};
    }

    template<class Rule>
    SGCL_INLINE_HOT PosixYear posix_changes(const Rule& r, int64_t year) noexcept {
        return posix_changes(r, year, days_from_civil(year, 1));
    }

    // The year of the civil calendar a time falls in at an offset: the
    // days brought into the first 400 years from 1970 by whole cycles,
    // the calendar of <chrono> asked there. A time past 2^62 seconds
    // either way (a transition of a TZif file at the end of 64 bits) is
    // taken as 2^62: some 146 billion years, whose changes posix_changes
    // still counts in 64 bits, and the offset added cannot overflow
    SGCL_API int64_t year_of(int64_t seconds, int32_t offset) noexcept;
}
