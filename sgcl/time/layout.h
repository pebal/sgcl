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
#include <sgcl/txt/format.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/error.h>
#include <sgcl/time/zone.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <cstdint>
#include <ratio>
#include <string>
#include <string_view>
#include <type_traits>

// The text of the module's values. Two ways to say how: a pattern of '%'
// specifiers, the language of std::format for <chrono> (and of C's
// strftime before it), which t.format("%d.%m.%Y %H:%M") and
// txt::format("{:%H:%M}", t) both speak; and a layout, one of a closed
// set of formats known by name (RFC 3339, the date of HTTP, the date of
// e-mail, ISO 8601), each written and read by its own code with no
// pattern walked. Written from the standard ([time.format]), RFC 3339,
// RFC 9110 5.6.7, RFC 5322 3.3.
namespace sgcl::inline v1::time {
    namespace detail {
        struct LayoutAccess;
    }

    // A format known by its name: time::rfc3339, time::http and the rest
    // below. One byte; nothing to build, nothing to check where it runs
    class layout {
    public:
        friend constexpr bool operator==(layout, layout) noexcept = default;

    private:
        friend struct detail::LayoutAccess;

        SGCL_INLINE_HOT constexpr explicit layout(uint8_t kind) noexcept
        : _kind(kind) {
        }

        uint8_t _kind;
    };

    namespace detail {
        enum : uint8_t { Rfc3339, Rfc3339Nano, Http, Email, Iso8601 };

        struct LayoutAccess {
            SGCL_INLINE_HOT static constexpr layout make(uint8_t kind) noexcept {
                return layout(kind);
            }

            SGCL_INLINE_HOT static constexpr uint8_t kind(layout l) noexcept {
                return l._kind;
            }
        };
    }

    // RFC 3339 to the second, in the datetime's zone, Z for an offset of
    // zero (Go's time.RFC3339): 2026-09-24T12:41:15+02:00. Read, it takes
    // a fraction of a second too, of any length (the nanoseconds kept),
    // 't' and 'z' in small letters (the RFC allows them), and 23:59:60 only
    // where it is the last second of a day in UTC, a leap second, which
    // is read as the first instant of the next day as timegm reads it
    inline constexpr layout rfc3339 = detail::LayoutAccess::make(detail::Rfc3339);

    // The same with the fraction of a second, its trailing zeros left out
    // and none where it is zero (Go's time.RFC3339Nano):
    // 2026-09-24T12:41:15.122575+02:00; read as rfc3339 is
    inline constexpr layout rfc3339_nano = detail::LayoutAccess::make(detail::Rfc3339Nano);

    // The date of HTTP (RFC 9110 5.6.7), the IMF-fixdate, always in GMT:
    // Thu, 24 Sep 2026 10:41:15 GMT; what Date:, Expires:, Last-Modified:
    // and a cookie's Expires carry. Read, it takes the two obsolete forms
    // as well, as a recipient must: RFC 850's "Thursday, 24-Sep-26
    // 10:41:15 GMT" (a year of two digits is the latest year with those
    // digits that is not more than 50 years ahead of now) and asctime's
    // "Thu Sep 24 10:41:15 2026" (the day padded with a space or a nought).
    // The day of the week is read and not checked against the date, as Go
    // and the recipients RFC 9110 has in mind do; names in any case
    inline constexpr layout http = detail::LayoutAccess::make(detail::Http);

    // The date of e-mail (RFC 5322 3.3), in the datetime's zone:
    // Thu, 24 Sep 2026 12:41:15 +0200. Read, it takes the obsolete forms
    // of the RFC too: no day of the week, no seconds, a year of two digits
    // (1950 to 2049) or three (1900 on), the zone as a name (UT, GMT, EST,
    // EDT, CST, CDT, MST, MDT, PST, PDT; a military letter is -0000, which
    // is UTC), comments in parentheses and folding white space between
    // the parts
    inline constexpr layout email = detail::LayoutAccess::make(detail::Email);

    // ISO 8601: written as rfc3339_nano writes. Read, it takes the broad
    // profile: the three forms of a date (2026-09-24, 2026-W39-4,
    // 2026-267), each basic or extended (20260924, 2026W394, 2026267), a
    // date alone (its midnight), or with 'T' and a time of hours, of hours
    // and minutes or of all three, basic or extended (12, 1241, 124115,
    // 12:41, 12:41:15), a fraction on the last of them with a point or a
    // comma (12:41:15,5; 12.5 is half past twelve), 24:00 for the end of
    // a day, and an offset Z, ±hh, ±hhmm or ±hh:mm, UTC where there is none
    inline constexpr layout iso8601 = detail::LayoutAccess::make(detail::Iso8601);

    namespace detail {
        inline constexpr const char* ShortDays[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
        inline constexpr const char* LongDays[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
        inline constexpr const char* ShortMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        inline constexpr const char* LongMonths[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};

        // What a value hands to a pattern: the fields it has, and which of
        // the three kinds of specifier it can answer
        struct Moment {
            bool has_date = false;
            bool has_time = false;
            bool has_zone = false;
            int64_t year = 1970;
            int month = 1;
            int day = 1;
            int weekday = 4;                // ISO: Monday 1
            int year_day = 1;
            int iso_year = 1970;
            int iso_week = 1;
            int64_t second_of_day = 0;
            int64_t fraction = 0;           // of a second, in `digits` digits
            int digits = 0;
            int32_t offset = 0;
            std::string_view abbreviation;
            // A span of time (std::chrono::duration): its days (%j), its
            // count and unit (%Q, %q), and a sign written once, before the
            // first specifier, as [time.format] has it
            bool is_duration = false;
            bool negative = false;
            int64_t days = 0;
            std::string_view count;
            std::string_view unit;
        };

        SGCL_API void fill_date(Moment& m, const time::date& d) noexcept;

        // Where a specifier is at home: 'd' a date's, 't' a time of day's,
        // 'z' a zone's, 'b' a date and a time's, 'a' anybody's, 0 none (not
        // a specifier); a modifier E or O goes with the specifiers C locale
        // lets it
        constexpr char specifier_kind(char c) noexcept {
            switch (c) {
            case 'a': case 'A': case 'b': case 'B': case 'h': case 'C': case 'd': case 'e': case 'D':
            case 'F': case 'g': case 'G': case 'j': case 'm': case 'U': case 'u': case 'V': case 'w':
            case 'W': case 'x': case 'y': case 'Y':
                return 'd';
            case 'H': case 'I': case 'M': case 'S': case 'p': case 'r': case 'R': case 'T': case 'X':
                return 't';
            case 'z': case 'Z':
                return 'z';
            case 'c':
                return 'b';
            case 'n': case 't': case '%':
                return 'a';
            default:
                return 0;
            }
        }

        SGCL_INLINE_HOT constexpr bool modified_ok(char modifier, char c) noexcept {
            if (modifier == 'E') {
                return c == 'c' || c == 'C' || c == 'x' || c == 'X' || c == 'y' || c == 'Y' || c == 'z';
            }
            return c == 'd' || c == 'e' || c == 'H' || c == 'I' || c == 'm' || c == 'M' || c == 'S'
                || c == 'u' || c == 'U' || c == 'V' || c == 'w' || c == 'W' || c == 'y' || c == 'z';
        }

        // Whether every specifier of a pattern is one a value with those
        // fields answers: what txt::format asks where the program is
        // compiled
        constexpr bool pattern_ok(std::string_view p, bool date, bool time, bool zone, bool span = false) noexcept {
            for (size_t i = 0; i < p.size(); ++i) {
                if (p[i] != '%') {
                    continue;
                }
                if (++i == p.size()) {
                    return false;
                }
                char c = p[i];
                if (c == 'E' || c == 'O') {
                    if (++i == p.size() || !modified_ok(c, p[i])) {
                        return false;
                    }
                    c = p[i];
                }
                if (span && (c == 'j' || c == 'Q' || c == 'q') && p[i - 1] == '%') {
                    continue;
                }
                switch (specifier_kind(c)) {
                case 'd':
                    if (!date) {
                        return false;
                    }
                    break;
                case 't':
                    if (!time) {
                        return false;
                    }
                    break;
                case 'z':
                    if (!zone) {
                        return false;
                    }
                    break;
                case 'b':
                    if (!date || !time) {
                        return false;
                    }
                    break;
                case 'a':
                    break;
                default:
                    return false;
                }
            }
            return true;
        }

        // (inline, as the writers below: a call per field out of line, time.format_rfc3339 +8%)
        SGCL_INLINE_HOT void put_number(txt::format_sink& out, int64_t v, int width, char pad = '0') noexcept {
            char digits[24];
            int n = 0;
            bool negative = v < 0;
            uint64_t u = negative ? uint64_t(0) - uint64_t(v) : uint64_t(v);
            do {
                digits[n++] = char('0' + u % 10);
                u /= 10;
            } while (u != 0);
            if (negative) {
                out.put('-');
            }
            for (int k = n; k < width; ++k) {
                out.put(pad);
            }
            while (n) {
                out.put(digits[--n]);
            }
        }

        // Two digits; a number past them (the hours of a long span) whole
        SGCL_INLINE_HOT void put_two(txt::format_sink& out, int64_t v) noexcept {
            if (v < 0 || v > 99) [[unlikely]] {
                put_number(out, v, 2, '0');
                return;
            }
            char two[2] = {char('0' + v / 10), char('0' + v % 10)};
            out.put(two, 2);
        }

        SGCL_INLINE_HOT void put_seconds(txt::format_sink& out, const Moment& m) noexcept {
            put_two(out, m.second_of_day % 60);
            if (m.digits) {
                out.put('.');
                put_number(out, m.fraction, m.digits);
            }
        }

        SGCL_INLINE_HOT void put_offset(txt::format_sink& out, int32_t offset, bool colon) noexcept {
            out.put(offset < 0 ? '-' : '+');
            int32_t a = offset < 0 ? -offset : offset;
            put_two(out, a / 3600);
            if (colon) {
                out.put(':');
            }
            put_two(out, a / 60 % 60);
        }

        // The weeks of the year counted from its first Sunday (%U) or its
        // first Monday (%W), the days before them week 0
        SGCL_INLINE_HOT int week_of_year(const Moment& m, bool monday) noexcept {
            int wday = monday ? m.weekday - 1 : m.weekday % 7;   // days since the week's first day
            return (m.year_day - 1 + 7 - wday) / 7;
        }

        // A pattern written: every specifier the value answers replaced by
        // its field, anything else as it stands (a writer does not fail:
        // "%Q" of a date is "%Q")
        SGCL_API void write_pattern(txt::format_sink& out, std::string_view p, const Moment& m) noexcept;

        //----------------------------------------------------------------
        // The layouts, written
        //----------------------------------------------------------------
        SGCL_INLINE_HOT void put_date_time(txt::format_sink& out, const time::date& d, int64_t s, char between) noexcept {
            put_number(out, d.year(), 4);
            out.put('-');
            put_two(out, int(d.month()));
            out.put('-');
            put_two(out, d.day());
            out.put(between);
            put_two(out, s / 3600);
            out.put(':');
            put_two(out, s / 60 % 60);
            out.put(':');
            put_two(out, s % 60);
        }
    }

    namespace detail {
        // How the module's values are written by a format, for the writers
        // below and for txt::format
        struct LayoutWriter {
            SGCL_INLINE_HOT static void write(txt::format_sink& out, const datetime& t, layout format) noexcept {
                uint8_t kind = detail::LayoutAccess::kind(format);
                if (kind == detail::Http) {
                    _write(out, t.utc(), kind);   // HTTP's dates are in UTC
                } else {
                    _write(out, t, kind);         // by reference: a datetime holds its zone's tracked_ptr
                }
            }

            SGCL_API static void _write(txt::format_sink& out, const datetime& u, uint8_t kind) noexcept;

            SGCL_API static detail::Moment moment_of(const datetime& t) noexcept;

            // The moment of t handed to f (every zone's abbreviation is in its
            // data, a fixed offset's and UTC's their names)
            template<class F>
            SGCL_INLINE_HOT static void with_moment(const datetime& t, F&& f) noexcept(std::is_nothrow_invocable_v<F&, const detail::Moment&>) {
                f(moment_of(t));
            }

            SGCL_INLINE_HOT static detail::Moment moment_of(const time::date& d) noexcept {
                detail::Moment m;
                detail::fill_date(m, d);
                return m;
            }
        };

        // A string written by `write` into a sink: once into room on the
        // stack, and again into a string of the size that took when it
        // did not fit
        template<class Write>
        string written(Write&& write) noexcept(std::is_nothrow_invocable_v<Write&, txt::format_sink&>) {
            char room[128];
            txt::format_sink first(room, sizeof room);
            write(first);
            if (first.size() <= sizeof room) {
                return string(room, first.size());
            }
            const size_t n = first.size();
            return sgcl::detail::StringAccess::bounded<string>(n, [&](char* chars) noexcept {   // the second pass in place
                txt::format_sink second(chars, n);
                write(second);
                return std::min(second.size(), n);
            });
        }
    }

    SGCL_INLINE_HOT string datetime::format(layout format) const noexcept {
        return detail::written([&](txt::format_sink& out) noexcept { detail::LayoutWriter::write(out, *this, format); });
    }



    SGCL_INLINE_HOT string date::format(string_view pattern) const noexcept {
        detail::Moment m = detail::LayoutWriter::moment_of(*this);
        return detail::written([&](txt::format_sink& sink) noexcept { detail::write_pattern(sink, pattern, m); });
    }
}

//------------------------------------------------------------------------
// txt::format of the module's values: {} is to_string(); a pattern after
// the colon, as std::format has it for <chrono> ({:%H:%M}, {:>12%F}),
// checked where the program is compiled; the field's width pads the
// whole
//------------------------------------------------------------------------
namespace sgcl::inline v1::txt {
    template<>
    struct formatter<time::datetime> {
        SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
            return !type;
        }

        SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
            return false;
        }

        SGCL_INLINE_HOT static constexpr bool takes_layout(std::string_view pattern) noexcept {
            return !pattern.data() || time::detail::pattern_ok(pattern, true, true, true);
        }

        SGCL_INLINE_HOT static void write(format_sink& out, const time::datetime& t, const format_spec& spec, std::string_view pattern) noexcept {
            detail::put_body_in_field(out, spec, [&](format_sink& to) {
                if (!pattern.data()) {
                    time::detail::LayoutWriter::write(to, t, time::rfc3339_nano);
                    return;
                }
                time::detail::LayoutWriter::with_moment(t, [&](const time::detail::Moment& m) noexcept { time::detail::write_pattern(to, pattern, m); });
            });
        }
    };

    template<>
    struct formatter<time::date> {
        SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
            return !type;
        }

        SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
            return false;
        }

        SGCL_INLINE_HOT static constexpr bool takes_layout(std::string_view pattern) noexcept {
            return !pattern.data() || time::detail::pattern_ok(pattern, true, false, false);
        }

        SGCL_INLINE_HOT static void write(format_sink& out, const time::date& d, const format_spec& spec, std::string_view pattern) noexcept {
            time::detail::Moment m = time::detail::LayoutWriter::moment_of(d);
            detail::put_body_in_field(out, spec, [&](format_sink& to) {
                time::detail::write_pattern(to, pattern.data() ? pattern : std::string_view("%F"), m);
            });
        }
    };

    // A day of the week: {} its English name, as to_string writes it
    // ("Monday"); {:%a} "Mon", {:%A} "Monday", {:%u} 1, {:%w} 1
    template<>
    struct formatter<time::weekday> {
        SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
            return !type;
        }

        SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
            return false;
        }

        static constexpr bool takes_layout(std::string_view pattern) noexcept {
            if (!pattern.data()) {
                return true;
            }
            for (size_t i = 0; i < pattern.size(); ++i) {
                if (pattern[i] != '%') {
                    continue;
                }
                if (++i == pattern.size()) {
                    return false;
                }
                char c = pattern[i];
                if (c == 'O' && i + 1 < pattern.size() && (pattern[i + 1] == 'u' || pattern[i + 1] == 'w')) {
                    c = pattern[++i];
                }
                if (c != 'a' && c != 'A' && c != 'u' && c != 'w' && c != 'n' && c != 't' && c != '%') {
                    return false;
                }
            }
            return true;
        }

        SGCL_API static void write(format_sink& out, time::weekday d, const format_spec& spec, std::string_view pattern) noexcept;
    };

    // A month: {} its English name, as to_string writes it ("September"),
    // as a weekday's; {:%b} "Sep", {:%B} "September", {:%m} 09
    template<>
    struct formatter<time::month> {
        SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
            return !type;
        }

        SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
            return false;
        }

        static constexpr bool takes_layout(std::string_view pattern) noexcept {
            if (!pattern.data()) {
                return true;
            }
            for (size_t i = 0; i < pattern.size(); ++i) {
                if (pattern[i] != '%') {
                    continue;
                }
                if (++i == pattern.size()) {
                    return false;
                }
                char c = pattern[i];
                if (c == 'O' && i + 1 < pattern.size() && pattern[i + 1] == 'm') {
                    c = pattern[++i];
                }
                if (c != 'b' && c != 'B' && c != 'h' && c != 'm' && c != 'n' && c != 't' && c != '%') {
                    return false;
                }
            }
            return true;
        }

        SGCL_API static void write(format_sink& out, time::month mo, const format_spec& spec, std::string_view pattern) noexcept;
    };
}

//------------------------------------------------------------------------
// The layouts, read
//------------------------------------------------------------------------
namespace sgcl::inline v1::time {
    namespace detail {
        // A cursor over the text with the reading every layout needs; each
        // failure is a sentence and the byte it stopped at
        struct TextReader {
            std::string_view s;
            size_t i = 0;
            const char* why = nullptr;
            size_t at = 0;

            SGCL_API bool fail(const char* message, size_t where) noexcept;

            SGCL_API bool fail(const char* message) noexcept;

            SGCL_INLINE_HOT bool more() const noexcept {
                return i < s.size();
            }

            SGCL_INLINE_HOT char peek() const noexcept {
                return i < s.size() ? s[i] : '\0';
            }

            SGCL_INLINE_HOT bool eat(char c) noexcept {
                if (i < s.size() && s[i] == c) {
                    ++i;
                    return true;
                }
                return false;
            }

            SGCL_INLINE_HOT static bool digit(char c) noexcept {
                return c >= '0' && c <= '9';
            }

            SGCL_INLINE_HOT static char lower(char c) noexcept {
                return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
            }

            SGCL_INLINE_HOT static bool letter(char c) noexcept {
                return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
            }

            // Exactly n digits; a failure is where they start
            SGCL_API bool number(int n, int& out, const char* message) noexcept;

            // From `least` to `most` digits
            SGCL_API bool number_between(int least, int most, int& out, int& count, const char* message) noexcept;

            // One of the names of a table here, in any case: its index, the
            // cursor past it; or -1, the cursor where it was. The first
            // name of the table the text starts with, so that "SunSep" is
            // Sun and then Sep, as a stream reads it
            SGCL_API int name(const char* const* table, int count, size_t& length) noexcept;

            SGCL_API bool word(std::string_view w, const char* message) noexcept;

            // These characters exactly, as they are
            SGCL_INLINE_HOT bool exact(std::string_view w, const char* message) noexcept {
                if (s.substr(i, w.size()) != w) {
                    return fail(message);
                }
                i += w.size();
                return true;
            }

            SGCL_INLINE_HOT bool expect(char c, const char* message) noexcept {
                return eat(c) || fail(message);
            }
        };

        // The fields read, made an instant: the date checked (the 30th of
        // February is refused, not carried), the time of day checked, a
        // second of 60 taken only where it is 23:59:60 in UTC, a leap
        // second, and read as the first instant after it (as timegm reads
        // it); the instant within the range of a datetime
        struct ReadFields {
            int year = 1970, month = 1, day = 1;
            int hour = 0, minute = 0, second = 0;
            int64_t nanos = 0;
            int32_t offset = 0;
            bool utc = true;            // Z, GMT, UT, +00:00: UTC; any other offset: a fixed zone
        };

        SGCL_API expected<datetime, error> instant_of_fields(const ReadFields& f, size_t date_at, size_t time_at) noexcept;

        // 1*DIGIT after a point: the nanoseconds, digits past the ninth
        // read and dropped
        SGCL_API bool read_fraction(TextReader& r, int64_t& nanos, int most = INT32_MAX) noexcept;

        // RFC 3339 5.6: date-time
        SGCL_API expected<datetime, error> parse_rfc3339(std::string_view text) noexcept;

        // hh:mm:ss, the time of day of HTTP
        SGCL_INLINE_HOT bool read_time_of_day(TextReader& r, ReadFields& f) noexcept {
            return r.number(2, f.hour, "an hour of two digits expected") && r.expect(':', "':' expected")
                && r.number(2, f.minute, "a minute of two digits expected") && r.expect(':', "':' expected")
                && r.number(2, f.second, "a second of two digits expected");
        }

        // A year of two digits as RFC 9110 reads one: the latest year
        // with those digits that is not more than 50 years ahead of now
        SGCL_INLINE_HOT int year_of_two_digits(int yy) noexcept {
            int now = datetime::from_unix_nano(now_nanos(), time::zone::utc()).year();   // the year in UTC: no zone to read for it
            int y = now - now % 100 + yy;
            if (y > now + 50) {
                y -= 100;
            }
            return y;
        }

        // RFC 9110 5.6.7: IMF-fixdate, rfc850-date, asctime-date
        SGCL_API expected<datetime, error> parse_http(std::string_view text) noexcept;

        // RFC 5322 3.3, with the obsolete forms of 4.3. CFWS: white space,
        // folding (CR LF before white space) and comments, which nest and
        // may quote a character with a backslash
        SGCL_API bool skip_cfws(TextReader& r) noexcept;

        SGCL_API expected<datetime, error> parse_email(std::string_view text) noexcept;
        //----------------------------------------------------------------
        // ISO 8601
        //----------------------------------------------------------------
        SGCL_API expected<datetime, error> parse_iso8601(std::string_view text) noexcept;

        //----------------------------------------------------------------
        // Patterns of '%', read (std::chrono::parse, [time.parse])
        //----------------------------------------------------------------
        struct PatternFields {
            optional<int64_t> year;
            optional<int> century, short_year, month, day, year_day;
            optional<int> hour, hour12, minute, second;
            int64_t nanos = 0;
            optional<bool> pm;
            optional<int> weekday;                   // ISO: Monday 1
            optional<int> iso_year, iso_short_year, iso_week, week_sunday, week_monday;
            optional<int32_t> offset;
            std::string_view abbreviation;
            bool has_abbreviation = false;
            size_t date_at = size_t(-1);
            size_t time_at = size_t(-1);
        };

        // A number of at most `width` digits (at least one), a sign first
        // where `sign`; nothing else skipped
        SGCL_API bool read_number(TextReader& r, int width, bool sign, int64_t& out, const char* message) noexcept;

        // A field the pattern names twice must be read the same both times
        // (%m and %b, %a and %u, a second %Y): a text that says two things
        // is refused, as std::chrono::parse refuses it
        template<class T>
        SGCL_INLINE_HOT bool set_once(TextReader& r, optional<T>& slot, T v, size_t at) noexcept {
            if (slot && *slot != v) {
                return r.fail("a field read twice with two values", at);
            }
            slot = v;
            return true;
        }

        template<class T>
        SGCL_INLINE_HOT bool read_field(TextReader& r, int width, int least, int most, optional<T>& out, const char* message, bool sign = false) noexcept {
            size_t from = r.i;
            int64_t v = 0;
            if (!read_number(r, width, sign, v, message)) {
                return false;
            }
            if (v < least || v > most) {
                return r.fail(message, from);
            }
            return set_once(r, out, T(v), from);
        }

        SGCL_INLINE_HOT bool is_space(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
        }

        SGCL_API bool read_pattern(TextReader& r, std::string_view p, PatternFields& f, bool date_only) noexcept;

        // The year of two digits read by %y or %g: POSIX's 69 to 99 in the
        // 1900s, 00 to 68 in the 2000s, or a century read by %C making the
        // digits its. The reverse of write_pattern: %C the floored century,
        // %y and %g the last two digits without the sign (-9899 is
        // "-99 99"), so a negative century counts them back from its end
        // ("-99 01" is -9801, "-1 00" is -100), as Howard Hinnant's date
        // library reads them, for %g too
        SGCL_INLINE_HOT int64_t pattern_year(const optional<int>& century, int digits) noexcept {
            if (!century) {
                return digits < 69 ? 2000 + digits : 1900 + digits;
            }
            if (*century < 0 && digits != 0) {
                return int64_t(*century) * 100 + 100 - digits;
            }
            return int64_t(*century) * 100 + digits;
        }

        // The date the fields name, with every field read agreeing
        SGCL_API expected<time::date, error> date_of_fields(const PatternFields& f, size_t at) noexcept;
    }

    SGCL_INLINE_HOT datetime::datetime(string_view text, layout format)
    : datetime(parse(text, format).value()) {
    }


}

//------------------------------------------------------------------------
// txt::format of the types of <chrono>, written as std::format writes
// them: sys_time and local_time of an integral duration, year_month_day,
// weekday, hh_mm_ss and duration. Code written with <chrono> passes its
// values to txt::format as they are
//------------------------------------------------------------------------
namespace sgcl::inline v1::time::detail {
    // The digits of a fraction of a second a unit asks for, as
    // [time.hms.members] counts them: n where 10^n of the unit is a whole
    // number of seconds' fractions, 6 where none up to 18 is
    template<class Period>
    constexpr int fraction_digits() noexcept {
        if constexpr (Period::den == 1) {
            return 0;
        } else {
            unsigned long long p = 1;
            for (int n = 0; n <= 18; ++n) {
                if ((p * (unsigned long long)Period::num) % (unsigned long long)Period::den == 0) {
                    return n;
                }
                p *= 10;
            }
            return 6;
        }
    }

    constexpr int64_t power_of_ten(int n) noexcept {
        int64_t p = 1;
        while (n-- > 0) {
            p *= 10;
        }
        return p;
    }

    // An instant of <chrono> of an integral duration since 1970, into the
    // fields of a pattern
    template<class Rep, class Period>
    Moment moment_of_since(std::chrono::duration<Rep, Period> d, bool date, bool clock) noexcept {
        using namespace std::chrono;
        Moment m;
        auto whole = floor<seconds>(d);
        int64_t secs = int64_t(whole.count());
        int64_t days = floor_div(secs, 86400);
        if (date) {
            fill_date(m, time::date(sys_days(std::chrono::days(days))));
        }
        m.has_time = clock;
        m.second_of_day = secs - days * 86400;
        constexpr int digits = fraction_digits<Period>();
        m.digits = digits;
        if constexpr (digits > 0) {
            using Fraction = std::chrono::duration<int64_t, std::ratio<1, power_of_ten(digits)>>;
            m.fraction = duration_cast<Fraction>(d - whole).count();
        }
        return m;
    }

    // The unit of a duration as std::format's %q writes it
    template<class Period>
    std::string unit_of() noexcept {
        using namespace std;
        if constexpr (is_same_v<Period, atto>) return "as";
        else if constexpr (is_same_v<Period, femto>) return "fs";
        else if constexpr (is_same_v<Period, pico>) return "ps";
        else if constexpr (is_same_v<Period, nano>) return "ns";
        else if constexpr (is_same_v<Period, micro>) return "µs";
        else if constexpr (is_same_v<Period, milli>) return "ms";
        else if constexpr (is_same_v<Period, centi>) return "cs";
        else if constexpr (is_same_v<Period, deci>) return "ds";
        else if constexpr (is_same_v<Period, ratio<1>>) return "s";
        else if constexpr (is_same_v<Period, deca>) return "das";
        else if constexpr (is_same_v<Period, hecto>) return "hs";
        else if constexpr (is_same_v<Period, kilo>) return "ks";
        else if constexpr (is_same_v<Period, mega>) return "Ms";
        else if constexpr (is_same_v<Period, giga>) return "Gs";
        else if constexpr (is_same_v<Period, tera>) return "Ts";
        else if constexpr (is_same_v<Period, peta>) return "Ps";
        else if constexpr (is_same_v<Period, exa>) return "Es";
        else if constexpr (is_same_v<Period, ratio<60>>) return "min";
        else if constexpr (is_same_v<Period, ratio<3600>>) return "h";
        else if constexpr (is_same_v<Period, ratio<86400>>) return "d";
        else if constexpr (Period::den == 1) return "[" + std::to_string(Period::num) + "]s";
        else return "[" + std::to_string(Period::num) + "/" + std::to_string(Period::den) + "]s";
    }

    // The count of a duration: as %Q writes it (the count's own {}: the
    // shortest decimal that reads back), or as the duration's {} writes
    // it, which is as a stream does (six significant digits, %g:
    // 2.46898e+08)
    template<class Rep>
    std::string count_of(Rep r, bool streamed = false) noexcept {
        char text[64];
        if constexpr (std::is_floating_point_v<Rep>) {
            if (!streamed) {
                auto res = std::to_chars(text, text + sizeof text, r);
                return std::string(text, res.ptr);
            }
            auto res = std::to_chars(text, text + sizeof text, r, std::chars_format::general, 6);
            return std::string(text, res.ptr);
        } else {
            auto res = std::to_chars(text, text + sizeof text, r);
            return std::string(text, res.ptr);
        }
    }

    template<class Rep, class Period>
    Moment moment_of_duration(std::chrono::duration<Rep, Period> d, std::string& count, std::string& unit) noexcept {
        using namespace std::chrono;
        Moment m;
        m.is_duration = true;
        m.negative = d < std::chrono::duration<Rep, Period>::zero();
        unit = unit_of<Period>();
        m.unit = unit;
        // The count's magnitude: the smallest integral one has none of its
        // own type, so it is written from the unsigned one
        if constexpr (std::is_integral_v<Rep> && std::is_signed_v<Rep>) {
            if (d.count() == std::numeric_limits<Rep>::min()) {
                count = std::to_string(uint64_t(0) - uint64_t(int64_t(d.count())));
                m.count = count;
                return m;   // no time of day: written as the specifiers stand
            }
        }
        auto a = m.negative ? -d : d;
        count = count_of(a.count());
        m.count = count;
        // The time of day of the span, where it has one a day and seconds
        // of 64 bits can hold: a NaN, an infinity, or 10^300 seconds has
        // none, and its specifiers are written as they stand
        long double total = duration_cast<std::chrono::duration<long double>>(a).count();
        if (!(total < 9.0e15L)) {
            return m;
        }
        m.has_time = true;
        if constexpr (std::is_floating_point_v<Rep>) {
            auto whole = floor<seconds>(a);
            int64_t secs = int64_t(whole.count());
            constexpr int digits = fraction_digits<Period>();
            m.digits = digits;
            if constexpr (digits > 0) {
                // The part of a second in the unit's digits, rounded to the
                // nearest as std writes it ("%.0f"); a rounding up to a
                // whole second carries into it
                using Fraction = std::chrono::duration<double, std::ratio<1, power_of_ten(digits)>>;
                int64_t f = int64_t(std::nearbyint(duration_cast<Fraction>(a - whole).count()));
                if (f >= power_of_ten(digits)) {
                    f -= power_of_ten(digits);
                    secs += 1;
                }
                m.fraction = f;
            }
            m.days = secs / 86400;
            m.second_of_day = secs - m.days * 86400;
        } else {
            m.days = int64_t(floor<std::chrono::days>(a).count());
            Moment clock = moment_of_since(a - floor<std::chrono::days>(a), false, true);
            m.second_of_day = clock.second_of_day;
            m.digits = clock.digits;
            m.fraction = clock.fraction;
        }
        return m;
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        // The field of a value of <chrono>: its pattern written, or its
        // default one
        SGCL_INLINE_HOT void write_chrono(format_sink& out, const format_spec& spec, std::string_view pattern,
                                 std::string_view fallback, const time::detail::Moment& m, std::string_view tail = {}) noexcept {
            put_body_in_field(out, spec, [&](format_sink& to) {
                time::detail::write_pattern(to, pattern.data() ? pattern : fallback, m);
                if (!pattern.data() && tail.size()) {
                    to.put(tail);
                }
            });
        }
    }

    // sys_time of an integral duration: {} is "%F %T" ("%F" for a duration
    // of a day or more), %Z "UTC", %z "+0000"
    template<class Rep, class Period>
    requires std::is_integral_v<Rep>
    struct formatter<std::chrono::time_point<std::chrono::system_clock, std::chrono::duration<Rep, Period>>> {
        SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
            return !type;
        }

        SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
            return false;
        }

        SGCL_INLINE_HOT static constexpr bool takes_layout(std::string_view pattern) noexcept {
            return !pattern.data() || time::detail::pattern_ok(pattern, true, true, true);
        }

        SGCL_INLINE_HOT static void write(format_sink& out, const std::chrono::time_point<std::chrono::system_clock, std::chrono::duration<Rep, Period>>& t,
                          const format_spec& spec, std::string_view pattern) noexcept {
            time::detail::Moment m = time::detail::moment_of_since(t.time_since_epoch(), true, true);
            m.has_zone = true;
            m.abbreviation = "UTC";
            detail::write_chrono(out, spec, pattern, std::ratio_greater_equal_v<Period, std::ratio<86400>> ? "%F" : "%F %T", m);
        }
    };

    // local_time of an integral duration: the same with no zone
    template<class Rep, class Period>
    requires std::is_integral_v<Rep>
    struct formatter<std::chrono::time_point<std::chrono::local_t, std::chrono::duration<Rep, Period>>> {
        SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
            return !type;
        }

        SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
            return false;
        }

        SGCL_INLINE_HOT static constexpr bool takes_layout(std::string_view pattern) noexcept {
            return !pattern.data() || time::detail::pattern_ok(pattern, true, true, false);
        }

        SGCL_INLINE_HOT static void write(format_sink& out, const std::chrono::time_point<std::chrono::local_t, std::chrono::duration<Rep, Period>>& t,
                          const format_spec& spec, std::string_view pattern) noexcept {
            time::detail::Moment m = time::detail::moment_of_since(t.time_since_epoch(), true, true);
            detail::write_chrono(out, spec, pattern, std::ratio_greater_equal_v<Period, std::ratio<86400>> ? "%F" : "%F %T", m);
        }
    };

    // year_month_day: {} is %F, and " is not a valid date" after one that
    // is not
    template<>
    struct formatter<std::chrono::year_month_day> {
        SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
            return !type;
        }

        SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
            return false;
        }

        SGCL_INLINE_HOT static constexpr bool takes_layout(std::string_view pattern) noexcept {
            return !pattern.data() || time::detail::pattern_ok(pattern, true, false, false);
        }

        SGCL_API static void write(format_sink& out, const std::chrono::year_month_day& d, const format_spec& spec, std::string_view pattern);
    };

    // weekday of <chrono>: {} is %a ("Mon")
    template<>
    struct formatter<std::chrono::weekday> {
        SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
            return !type;
        }

        SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
            return false;
        }

        SGCL_INLINE_HOT static constexpr bool takes_layout(std::string_view pattern) noexcept {
            return formatter<time::weekday>::takes_layout(pattern);
        }

        SGCL_API static void write(format_sink& out, const std::chrono::weekday& d, const format_spec& spec, std::string_view pattern) noexcept;
    };

    // hh_mm_ss: {} is %T, a '-' before a negative one
    template<class D>
    struct formatter<std::chrono::hh_mm_ss<D>> {
        SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
            return !type;
        }

        SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
            return false;
        }

        SGCL_INLINE_HOT static constexpr bool takes_layout(std::string_view pattern) noexcept {
            return !pattern.data() || time::detail::pattern_ok(pattern, false, true, false);
        }

        SGCL_INLINE_HOT static void write(format_sink& out, const std::chrono::hh_mm_ss<D>& h, const format_spec& spec, std::string_view pattern) noexcept {
            time::detail::Moment m = time::detail::moment_of_since(h.to_duration() < D::zero() ? -h.to_duration() : h.to_duration(), false, true);
            m.second_of_day = int64_t(h.hours().count()) * 3600 + int64_t(h.minutes().count()) * 60 + int64_t(h.seconds().count());
            m.negative = h.is_negative();
            detail::write_chrono(out, spec, pattern, "%T", m);
        }
    };

    // duration of <chrono>: {} is the count and the unit ("90min",
    // "1500ms", "2[1/3]s"); a pattern has the time of day of the span and
    // %j (its days), %Q (the count), %q (the unit). A negative span's '-'
    // is written once, before the first specifier, as [time.format] says
    // (libc++ writes one before every specifier). No precision: the
    // standard's text makes it a cut of the characters ({:.3} of 1.23456s
    // is "1.2"), which libc++ does and nobody wants
    template<class Rep, class Period>
    struct formatter<std::chrono::duration<Rep, Period>> {
        SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
            return !type;
        }

        SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
            return false;
        }

        SGCL_INLINE_HOT static constexpr bool takes_layout(std::string_view pattern) noexcept {
            return !pattern.data() || time::detail::pattern_ok(pattern, false, true, false, true);
        }

        static void write(format_sink& out, const std::chrono::duration<Rep, Period>& d, const format_spec& spec, std::string_view pattern) noexcept {
            std::string count;
            std::string unit;
            time::detail::Moment m = time::detail::moment_of_duration(d, count, unit);
            if (!pattern.data()) {
                std::string streamed = std::is_floating_point_v<Rep> ? time::detail::count_of(m.negative ? -d.count() : d.count(), true) : count;
                detail::put_body_in_field(out, spec, [&](format_sink& to) {
                    if (m.negative) {
                        to.put('-');
                    }
                    to.put(streamed);
                    to.put(m.unit);
                });
                return;
            }
            detail::write_chrono(out, spec, pattern, {}, m);
        }
    };
}

namespace sgcl::inline v1::time {
    namespace detail {
        // datetime::parse(text, pattern, z) and date::parse(text, pattern)
        // over the bytes wherever they lie (a fuzz harness reads them from
        // a buffer of exactly their size)
        SGCL_API expected<datetime, error> parse_with_pattern(std::string_view text, std::string_view pattern, const time::zone& z) noexcept;

        SGCL_INLINE_HOT expected<date, error> parse_date_with_pattern(std::string_view text, std::string_view pattern) noexcept {
            TextReader r{text};
            PatternFields f;
            if (!read_pattern(r, pattern, f, true)) {
                return unexpected(error(r.why, r.at));
            }
            if (r.more()) {
                return unexpected(error("the end of the text expected", r.i));
            }
            return date_of_fields(f, f.date_at == size_t(-1) ? 0 : f.date_at);
        }
    }

    inline expected<datetime, error> datetime::parse(string_view text, string_view pattern, const time::zone& z) noexcept {
        return detail::parse_with_pattern(text, pattern, z);
    }

    SGCL_INLINE_HOT expected<date, error> date::parse(string_view text, string_view pattern) noexcept {
        return detail::parse_date_with_pattern(text, pattern);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::time::layout) == 1);
    static_assert(alignof(sgcl::time::layout) == 1);
}
#endif
// ABI layout end
