//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/time/layout.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/error.h>
#include <sgcl/time/layout.h>
#include <sgcl/time/zone.h>
#include <sgcl/txt/format.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::time {
    namespace detail {
        void fill_date(Moment& m, const time::date& d) noexcept {
            m.has_date = true;
            m.year = d.year();
            m.month = int(d.month());
            m.day = d.day();
            m.weekday = int(d.weekday());
            m.year_day = d.year_day();
            auto w = d.iso_week();
            m.iso_year = w.year;
            m.iso_week = w.week;
        }

        void write_pattern(txt::format_sink& out, std::string_view p, const Moment& m) noexcept {
            size_t i = 0;
            bool sign = m.negative;
            while (i < p.size()) {
                size_t from = i;
                while (i < p.size() && p[i] != '%') {
                    ++i;
                }
                if (i > from) {
                    out.put(p.data() + from, i - from);
                }
                if (i == p.size()) {
                    break;
                }
                size_t spec_at = i++;
                if (i == p.size()) {
                    out.put('%');
                    break;
                }
                char c = p[i++];
                if ((c == 'E' || c == 'O') && i < p.size() && modified_ok(c, p[i])) {
                    c = p[i++];
                }
                char kind = specifier_kind(c);
                bool span = m.is_duration && i - spec_at == 2 && (c == 'j' || c == 'Q' || c == 'q');
                bool ok = span || kind == 'a' || (kind == 'd' && m.has_date) || (kind == 't' && m.has_time)
                       || (kind == 'z' && m.has_zone) || (kind == 'b' && m.has_date && m.has_time);
                if (!ok) {
                    out.put(p.data() + spec_at, i - spec_at);
                    continue;
                }
                if (sign) {
                    out.put('-');
                    sign = false;
                }
                if (span) {
                    if (c == 'j') {
                        put_number(out, m.days, 1);
                    } else {
                        out.put(c == 'Q' ? m.count : m.unit);
                    }
                    continue;
                }
                // A name out of its table (a year_month_day of month 13)
                // is written as the specifier stands
                bool names_month = c == 'b' || c == 'h' || c == 'B';
                bool names_day = c == 'a' || c == 'A' || c == 'c';
                if ((names_month && (m.month < 1 || m.month > 12)) || (names_day && (m.weekday < 1 || m.weekday > 7))
                    || (c == 'c' && (m.month < 1 || m.month > 12))) {
                    out.put(p.data() + spec_at, i - spec_at);
                    continue;
                }
                int64_t s = m.second_of_day;
                switch (c) {
                case 'a': out.put(ShortDays[m.weekday - 1]); break;
                case 'A': out.put(LongDays[m.weekday - 1]); break;
                case 'b': case 'h': out.put(ShortMonths[m.month - 1]); break;
                case 'B': out.put(LongMonths[m.month - 1]); break;
                case 'C': {
                    // Floored, two characters at least with the sign
                    // among them (-1 is "-1"), as std::format writes it
                    int64_t c100 = floor_div(m.year, 100);
                    put_number(out, c100, c100 < 0 ? 1 : 2);
                    break;
                }
                case 'd': put_two(out, m.day); break;
                case 'e': put_number(out, m.day, 2, ' '); break;
                case 'D': case 'x':
                    put_two(out, m.month);
                    out.put('/');
                    put_two(out, m.day);
                    out.put('/');
                    put_two(out, (m.year < 0 ? -m.year : m.year) % 100);
                    break;
                case 'F':
                    put_number(out, m.year, 4);
                    out.put('-');
                    put_two(out, m.month);
                    out.put('-');
                    put_two(out, m.day);
                    break;
                case 'g': put_two(out, (m.iso_year < 0 ? -m.iso_year : m.iso_year) % 100); break;
                case 'G': put_number(out, m.iso_year, 4); break;
                case 'j': put_number(out, m.year_day, 3); break;
                case 'm': put_two(out, m.month); break;
                case 'U': put_two(out, week_of_year(m, false)); break;
                case 'W': put_two(out, week_of_year(m, true)); break;
                case 'u': out.put(char('0' + m.weekday)); break;
                case 'w': out.put(char('0' + m.weekday % 7)); break;
                case 'V': put_two(out, m.iso_week); break;
                case 'y': {
                    int64_t y = m.year < 0 ? -m.year : m.year;
                    put_two(out, y % 100);
                    break;
                }
                case 'Y': put_number(out, m.year, 4); break;
                case 'H': put_two(out, s / 3600); break;
                case 'I': put_two(out, (s / 3600 + 11) % 12 + 1); break;
                case 'M': put_two(out, s / 60 % 60); break;
                case 'S': put_seconds(out, m); break;
                case 'p': out.put(s < 12 * 3600 ? "AM" : "PM"); break;
                case 'R':
                    put_two(out, s / 3600);
                    out.put(':');
                    put_two(out, s / 60 % 60);
                    break;
                case 'T':
                    put_two(out, s / 3600);
                    out.put(':');
                    put_two(out, s / 60 % 60);
                    out.put(':');
                    put_seconds(out, m);
                    break;
                case 'X':
                    put_two(out, s / 3600);
                    out.put(':');
                    put_two(out, s / 60 % 60);
                    out.put(':');
                    put_two(out, s % 60);
                    break;
                case 'r':
                    put_two(out, (s / 3600 + 11) % 12 + 1);
                    out.put(':');
                    put_two(out, s / 60 % 60);
                    out.put(':');
                    put_two(out, s % 60);
                    out.put(s < 12 * 3600 ? " AM" : " PM");
                    break;
                case 'c':
                    out.put(ShortDays[m.weekday - 1]);
                    out.put(' ');
                    out.put(ShortMonths[m.month - 1]);
                    out.put(' ');
                    put_number(out, m.day, 2, ' ');
                    out.put(' ');
                    put_two(out, s / 3600);
                    out.put(':');
                    put_two(out, s / 60 % 60);
                    out.put(':');
                    put_two(out, s % 60);
                    out.put(' ');
                    put_number(out, m.year, 4);
                    break;
                case 'z':
                    put_offset(out, m.offset, p[spec_at + 1] == 'E' || p[spec_at + 1] == 'O');
                    break;
                case 'Z': out.put(m.abbreviation); break;
                case 'n': out.put('\n'); break;
                case 't': out.put('\t'); break;
                case '%': out.put('%'); break;
                }
            }
        }

        void LayoutWriter::_write(txt::format_sink& out, const datetime& u, uint8_t kind) noexcept {
            using namespace detail;
            // The zone asked once: its offset gives the date, the second of
            // the day and the offset written (three lookups before)
            const int64_t seconds = u._seconds();
            const int32_t offset = ZoneAccess::offset_at(u._zone, seconds);
            const int64_t wall = seconds + offset;
            const int64_t days = floor_div(wall, 86400);
            time::date d = time::date(std::chrono::sys_days(std::chrono::days(days)));
            int64_t s = wall - days * 86400;
            if (kind == Http || kind == Email) {
                out.put(ShortDays[int(d.weekday()) - 1]);
                out.put(", ", 2);
                put_two(out, d.day());
                out.put(' ');
                out.put(ShortMonths[int(d.month()) - 1]);
                out.put(' ');
                put_number(out, d.year(), 4);
                out.put(' ');
                put_two(out, s / 3600);
                out.put(':');
                put_two(out, s / 60 % 60);
                out.put(':');
                put_two(out, s % 60);
                if (kind == Http) {
                    out.put(" GMT", 4);
                } else {
                    out.put(' ');
                    put_offset(out, offset, false);
                }
                return;
            }
            put_date_time(out, d, s, 'T');
            int64_t fraction = u._fraction();
            if (kind != Rfc3339 && fraction) {
                int digits = 9;
                while (fraction % 10 == 0) {
                    fraction /= 10;
                    --digits;
                }
                out.put('.');
                put_number(out, fraction, digits);
            }
            if (offset == 0) {
                out.put('Z');
            } else {
                put_offset(out, offset, true);
            }
        }

        auto LayoutWriter::moment_of(const datetime& t) noexcept -> detail::Moment {
            detail::Moment m;
            detail::fill_date(m, t.date());
            m.has_time = true;
            m.has_zone = true;
            // the zone asked once: its state gives the offset, the second of
            // the day and the abbreviation (a fixed offset's and UTC's are
            // their names, which their data holds)
            const auto& z = detail::ZoneAccess::data(t._zone);
            const int64_t seconds = t._seconds();
            auto state = detail::ZoneAccess::state_at(z, seconds);
            const int64_t wall = seconds + state.offset;
            m.second_of_day = wall - detail::floor_div(wall, 86400) * 86400;
            m.fraction = t._fraction();
            m.digits = 9;
            m.offset = state.offset;
            m.abbreviation = std::string_view(state.abbreviation ? *state.abbreviation : z.name);
            return m;
        }
    }

    string datetime::format(string_view pattern) const noexcept {
        string out;
        detail::LayoutWriter::with_moment(*this, [&](const detail::Moment& m) noexcept {
            out = detail::written([&](txt::format_sink& sink) noexcept { detail::write_pattern(sink, pattern, m); });
        });
        return out;
    }

    namespace detail {
        bool TextReader::fail(const char* message, size_t where) noexcept {
            if (!why) {
                why = message;
                at = where;
            }
            return false;
        }

        bool TextReader::fail(const char* message) noexcept {
            return fail(message, i);
        }

        bool TextReader::number(int n, int& out, const char* message) noexcept {
            int v = 0;
            for (int k = 0; k < n; ++k) {
                if (i + k >= s.size() || !digit(s[i + k])) {
                    return fail(message, i);
                }
                v = v * 10 + (s[i + k] - '0');
            }
            i += n;
            out = v;
            return true;
        }

        bool TextReader::number_between(int least, int most, int& out, int& count, const char* message) noexcept {
            int v = 0;
            int n = 0;
            while (n < most && i < s.size() && digit(s[i])) {
                v = v * 10 + (s[i] - '0');
                ++i;
                ++n;
            }
            if (n < least) {
                return fail(message, i);
            }
            out = v;
            count = n;
            return true;
        }

        int TextReader::name(const char* const* table, int count, size_t& length) noexcept {
            for (int k = 0; k < count; ++k) {
                std::string_view n(table[k]);
                if (s.size() - i < n.size()) {
                    continue;
                }
                bool same = true;
                for (size_t c = 0; c < n.size() && same; ++c) {
                    same = lower(s[i + c]) == lower(n[c]);
                }
                if (same) {
                    i += n.size();
                    length = n.size();
                    return k;
                }
            }
            length = 0;
            return -1;
        }

        bool TextReader::word(std::string_view w, const char* message) noexcept {
            if (s.size() - i < w.size()) {
                return fail(message);
            }
            for (size_t c = 0; c < w.size(); ++c) {
                if (lower(s[i + c]) != lower(w[c])) {
                    return fail(message);
                }
            }
            i += w.size();
            return true;
        }

        expected<datetime, error> instant_of_fields(const ReadFields& f, size_t date_at, size_t time_at) noexcept {
            if (!time::date::is_valid(f.year, f.month, f.day)) {
                return unexpected(error("a day that the month has expected", date_at));
            }
            if (f.hour > 23 || f.minute > 59 || f.second > 60) {
                return unexpected(error("a time of day from 00:00:00 to 23:59:59 expected", time_at));
            }
            int64_t wall = wall_seconds(time::date(f.year, f.month, f.day), f.hour, f.minute, f.second == 60 ? 59 : f.second);
            int64_t t = wall - f.offset;
            if (f.second == 60) {
                if (floor_div(t, 86400) * 86400 + 86399 != t) {
                    return unexpected(error("a second of 60 is a leap second, the last of a day in UTC", time_at));
                }
                t += 1;
            }
            // Within 1677-09-21T00:12:43.145224192Z to 2262-04-11T23:47:16.854775807Z
            __int128 v = (__int128)t * NanosPerSecond + f.nanos;
            if (v < INT64_MIN || v > INT64_MAX) {
                return unexpected(error("an instant within the years 1677 to 2262 expected", date_at));
            }
            int64_t ns = int64_t(v);
            return expected<datetime, error>(ZoneAccess::make_datetime<datetime>(ns, f.utc ? utc_data() : fixed_zone(f.offset)));
        }

        bool read_fraction(TextReader& r, int64_t& nanos, int most) noexcept {
            size_t from = r.i;
            int64_t v = 0;
            int n = 0;
            while (n < most && r.more() && TextReader::digit(r.peek())) {
                if (n < 9) {
                    v = v * 10 + (r.peek() - '0');
                }
                ++n;
                ++r.i;
            }
            if (n == 0) {
                return r.fail("a digit of the fraction of a second expected", from);
            }
            for (int k = n; k < 9; ++k) {
                v *= 10;
            }
            nanos = v;
            return true;
        }

        expected<datetime, error> parse_rfc3339(std::string_view text) noexcept {
            TextReader r{text};
            ReadFields f;
            size_t date_at = 0;
            bool ok = r.number(4, f.year, "a year of four digits expected")
                   && r.expect('-', "'-' expected") && r.number(2, f.month, "a month of two digits expected")
                   && r.expect('-', "'-' expected") && r.number(2, f.day, "a day of two digits expected");
            if (ok && !(r.eat('T') || r.eat('t'))) {
                ok = r.fail("'T' between the date and the time expected");
            }
            size_t time_at = r.i;
            ok = ok && r.number(2, f.hour, "an hour of two digits expected")
                    && r.expect(':', "':' expected") && r.number(2, f.minute, "a minute of two digits expected")
                    && r.expect(':', "':' expected") && r.number(2, f.second, "a second of two digits expected");
            if (ok && r.eat('.')) {
                ok = read_fraction(r, f.nanos);
            }
            if (ok) {
                if (r.eat('Z') || r.eat('z')) {
                    f.offset = 0;
                } else if (r.peek() == '+' || r.peek() == '-') {
                    int sign = r.peek() == '-' ? -1 : 1;
                    ++r.i;
                    size_t offset_at = r.i;
                    int h = 0, m = 0;
                    ok = r.number(2, h, "the hours of the offset expected") && r.expect(':', "':' expected")
                      && r.number(2, m, "the minutes of the offset expected");
                    if (ok && (h > 23 || m > 59)) {
                        ok = r.fail("an offset from -23:59 to +23:59 expected", offset_at);
                    }
                    f.offset = sign * (h * 3600 + m * 60);
                    f.utc = f.offset == 0;
                } else {
                    ok = r.fail("'Z' or an offset (+hh:mm, -hh:mm) expected");
                }
            }
            if (ok && r.more()) {
                ok = r.fail("the end of the text expected");
            }
            if (!ok) {
                return unexpected(error(r.why, r.at));
            }
            return instant_of_fields(f, date_at, time_at);
        }

        expected<datetime, error> parse_http(std::string_view text) noexcept {
            TextReader r{text};
            ReadFields f;
            size_t length = 0;
            size_t date_at = 0, time_at = 0;
            bool ok = true;
            int short_day = r.name(ShortDays, 7, length);
            if (short_day >= 0 && r.peek() != ',' && r.peek() != ' ') {
                r.i = 0;          // a long name, as RFC 850 writes it
                short_day = -1;
            }
            if (short_day >= 0 && r.eat(',')) {
                // IMF-fixdate: Sun, 06 Nov 1994 08:49:37 GMT
                date_at = r.i + 1;
                ok = r.expect(' ', "' ' expected") && r.number(2, f.day, "a day of two digits expected")
                  && r.expect(' ', "' ' expected");
                if (ok) {
                    int m = r.name(ShortMonths, 12, length);
                    ok = m >= 0 || r.fail("a month expected: Jan, Feb … Dec");
                    f.month = m + 1;
                }
                ok = ok && r.expect(' ', "' ' expected") && r.number(4, f.year, "a year of four digits expected")
                        && r.expect(' ', "' ' expected");
                time_at = r.i;
                ok = ok && read_time_of_day(r, f) && r.expect(' ', "' ' expected") && r.exact("GMT", "GMT expected");
            } else if (short_day >= 0 && r.eat(' ')) {
                // asctime-date: Sun Nov  6 08:49:37 1994
                date_at = r.i;
                int m = r.name(ShortMonths, 12, length);
                ok = m >= 0 || r.fail("a month expected: Jan, Feb … Dec");
                f.month = m + 1;
                // The day: two digits, or a space and one (RFC 9110), or
                // one digit alone, which Go takes and so does this
                int digits = 0;
                ok = ok && r.expect(' ', "' ' expected");
                if (ok) {
                    r.eat(' ');
                    ok = r.number_between(1, 2, f.day, digits, "a day expected");
                }
                ok = ok && r.expect(' ', "' ' expected");
                time_at = r.i;
                ok = ok && read_time_of_day(r, f) && r.expect(' ', "' ' expected")
                        && r.number(4, f.year, "a year of four digits expected");
            } else {
                // rfc850-date: Sunday, 06-Nov-94 08:49:37 GMT
                int long_day = r.name(LongDays, 7, length);
                ok = (long_day >= 0 && r.eat(',')) || r.fail("a date of HTTP expected: \"Sun, 06 Nov 1994 08:49:37 GMT\"", 0);
                date_at = r.i + 1;
                int yy = 0;
                ok = ok && r.expect(' ', "' ' expected") && r.number(2, f.day, "a day of two digits expected")
                        && r.expect('-', "'-' expected");
                if (ok) {
                    int m = r.name(ShortMonths, 12, length);
                    ok = m >= 0 || r.fail("a month expected: Jan, Feb … Dec");
                    f.month = m + 1;
                }
                ok = ok && r.expect('-', "'-' expected") && r.number(2, yy, "a year of two digits expected")
                        && r.expect(' ', "' ' expected");
                time_at = r.i;
                ok = ok && read_time_of_day(r, f) && r.expect(' ', "' ' expected") && r.exact("GMT", "GMT expected");
                if (ok) {
                    f.year = year_of_two_digits(yy);
                }
            }
            if (ok && r.more()) {
                ok = r.fail("the end of the date expected");
            }
            if (!ok) {
                return unexpected(error(r.why, r.at));
            }
            return instant_of_fields(f, date_at, time_at);
        }

        bool skip_cfws(TextReader& r) noexcept {
            for (;;) {
                char c = r.peek();
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                    ++r.i;
                    continue;
                }
                if (c != '(') {
                    return true;
                }
                size_t from = r.i;
                int depth = 0;
                do {
                    char d = r.peek();
                    if (!r.more()) {
                        return r.fail("a comment that does not end", from);
                    }
                    if (d == '\\') {
                        r.i += 2;
                        continue;
                    }
                    depth += d == '(' ? 1 : d == ')' ? -1 : 0;
                    ++r.i;
                } while (depth > 0);
                if (r.i > r.s.size()) {
                    return r.fail("a comment that does not end", from);
                }
            }
        }

        expected<datetime, error> parse_email(std::string_view text) noexcept {
            static constexpr const char* Zones[] = {"UT", "GMT", "EST", "EDT", "CST", "CDT", "MST", "MDT", "PST", "PDT"};
            static constexpr int ZoneHours[] = {0, 0, -5, -4, -6, -5, -7, -6, -8, -7};
            TextReader r{text};
            ReadFields f;
            size_t length = 0;
            bool ok = skip_cfws(r);
            if (ok && TextReader::letter(r.peek())) {
                int day = r.name(ShortDays, 7, length);
                ok = day >= 0 || r.fail("a day of the week expected: Mon, Tue … Sun");
                ok = ok && skip_cfws(r) && r.expect(',', "',' after the day of the week expected");
            }
            ok = ok && skip_cfws(r);
            size_t date_at = r.i;
            int n = 0;
            ok = ok && r.number_between(1, 2, f.day, n, "a day of one or two digits expected") && skip_cfws(r);
            if (ok) {
                int m = r.name(ShortMonths, 12, length);
                ok = m >= 0 || r.fail("a month expected: Jan, Feb … Dec");
                f.month = m + 1;
            }
            ok = ok && skip_cfws(r);
            if (ok) {
                size_t year_at = r.i;
                int digits = 0;
                ok = r.number_between(2, 9, f.year, digits, "a year expected");
                if (ok && digits == 2) {
                    f.year += f.year < 50 ? 2000 : 1900;   // 4.3: obs-year
                } else if (ok && digits == 3) {
                    f.year += 1900;
                } else if (ok && digits > 4) {
                    ok = r.fail("a year of four digits expected", year_at);
                }
            }
            ok = ok && skip_cfws(r);
            size_t time_at = r.i;
            ok = ok && r.number(2, f.hour, "an hour of two digits expected") && skip_cfws(r) && r.expect(':', "':' expected")
                    && skip_cfws(r) && r.number(2, f.minute, "a minute of two digits expected") && skip_cfws(r);
            if (ok && r.eat(':')) {
                ok = skip_cfws(r) && r.number(2, f.second, "a second of two digits expected") && skip_cfws(r);
            }
            if (ok) {
                if (r.peek() == '+' || r.peek() == '-') {
                    int sign = r.peek() == '-' ? -1 : 1;
                    size_t offset_at = ++r.i;
                    int hhmm = 0;
                    ok = r.number(4, hhmm, "an offset of four digits expected: +hhmm");
                    if (ok && (hhmm / 100 > 23 || hhmm % 100 > 59)) {
                        ok = r.fail("an offset from -2359 to +2359 expected", offset_at);
                    }
                    f.offset = sign * (hhmm / 100 * 3600 + hhmm % 100 * 60);
                    f.utc = f.offset == 0;
                } else if (TextReader::letter(r.peek())) {
                    size_t zone_at = r.i;
                    size_t run = 0;
                    while (zone_at + run < r.s.size() && TextReader::letter(r.s[zone_at + run])) {
                        ++run;
                    }
                    int z = r.name(Zones, 10, length);
                    if (z >= 0 && length == run) {
                        f.offset = ZoneHours[z] * 3600;
                        f.utc = f.offset == 0;
                    } else if (run == 1 && r.peek() != 'J' && r.peek() != 'j') {
                        r.i = zone_at + 1;   // a military zone: -0000, UTC with nothing known (4.3)
                    } else {
                        r.i = zone_at;
                        ok = r.fail("a zone expected: +hhmm, -hhmm, UT, GMT, EST … PDT", zone_at);
                    }
                } else {
                    ok = r.fail("a zone expected: +hhmm, -hhmm, UT, GMT, EST … PDT");
                }
            }
            ok = ok && skip_cfws(r);
            if (ok && r.more()) {
                ok = r.fail("the end of the date expected");
            }
            if (!ok) {
                return unexpected(error(r.why, r.at));
            }
            return instant_of_fields(f, date_at, time_at);
        }

        expected<datetime, error> parse_iso8601(std::string_view text) noexcept {
            // The date up to 'T', read by date::parse, which knows its three
            // forms
            size_t t_at = text.find_first_of("Tt");
            std::string_view date_text = text.substr(0, t_at);
            auto d = DateReader::parse(date_text);   // the piece where it lies, no copy
            if (!d) {
                return unexpected(d.error());
            }
            ReadFields f;
            f.year = d->year();
            f.month = int(d->month());
            f.day = d->day();
            if (t_at == std::string_view::npos) {
                return instant_of_fields(f, 0, 0);
            }
            TextReader r{text};
            r.i = t_at + 1;
            size_t time_at = r.i;
            // hh, then mm and ss, each with a colon or none; a fraction on
            // the last one read, which carries into the ones below it
            int parts[3] = {0, 0, 0};
            int read = 0;
            bool extended = false;
            bool ok = r.number(2, parts[0], "an hour of two digits expected");
            read = ok ? 1 : 0;
            while (ok && read < 3) {
                size_t at = r.i;
                if (r.eat(':')) {
                    if (read == 1) {
                        extended = true;
                    } else if (!extended) {
                        ok = r.fail("a time written one way: 12:41:15 or 124115", at);
                        break;
                    }
                } else if (extended || !TextReader::digit(r.peek())) {
                    break;
                }
                ok = r.number(2, parts[read], read == 1 ? "a minute of two digits expected" : "a second of two digits expected");
                read += ok ? 1 : 0;
            }
            int64_t fraction_ns = 0;   // of the last part read, in nanoseconds of it
            if (ok && (r.peek() == '.' || r.peek() == ',')) {
                ++r.i;
                ok = read_fraction(r, fraction_ns);
            }
            if (ok) {
                if (r.eat('Z') || r.eat('z')) {
                    f.offset = 0;
                } else if (r.peek() == '+' || r.peek() == '-') {
                    int sign = r.peek() == '-' ? -1 : 1;
                    size_t offset_at = ++r.i;
                    int h = 0, m = 0;
                    ok = r.number(2, h, "the hours of the offset expected");
                    if (ok && r.eat(':')) {
                        ok = r.number(2, m, "the minutes of the offset expected");
                    } else if (ok && TextReader::digit(r.peek())) {
                        ok = r.number(2, m, "the minutes of the offset expected");
                    }
                    if (ok && (h > 23 || m > 59)) {
                        ok = r.fail("an offset from -23:59 to +23:59 expected", offset_at);
                    }
                    f.offset = sign * (h * 3600 + m * 60);
                    f.utc = f.offset == 0;
                }
            }
            if (ok && r.more()) {
                ok = r.fail("the end of the time expected");
            }
            if (!ok) {
                return unexpected(error(r.why, r.at));
            }
            f.hour = parts[0];
            f.minute = parts[1];
            f.second = parts[2];
            // 24:00 is the end of the day: the next one's midnight
            bool end_of_day = f.hour == 24 && f.minute == 0 && f.second == 0 && fraction_ns == 0;
            if (end_of_day) {
                f.hour = 0;
            }
            if (f.hour > 23 || f.minute > 59 || f.second > 60) {
                return unexpected(error("a time of day from 00:00:00 to 23:59:59 expected", time_at));
            }
            // The fraction of an hour or a minute, in whole nanoseconds of
            // the seconds below it
            int64_t unit = read == 1 ? 3600 : read == 2 ? 60 : 1;
            __int128 extra = (__int128)fraction_ns * unit;   // nanoseconds
            f.nanos = int64_t(extra % NanosPerSecond);
            int64_t carried = int64_t(extra / NanosPerSecond);
            auto made = instant_of_fields(f, 0, time_at);
            if (!made) {
                return made;
            }
            int64_t shift = (end_of_day ? 86400 : 0) + carried;
            if (!shift) {
                return made;
            }
            __int128 ns = (__int128)made->unix_nano() + (__int128)shift * NanosPerSecond;
            if (ns < INT64_MIN || ns > INT64_MAX) {
                return unexpected(error("an instant within the years 1677 to 2262 expected", 0));
            }
            return datetime::from_unix_nano(int64_t(ns), made->zone());
        }

        bool read_number(TextReader& r, int width, bool sign, int64_t& out, const char* message) noexcept {
            size_t from = r.i;
            bool negative = false;
            if (sign && (r.peek() == '-' || r.peek() == '+')) {
                negative = r.peek() == '-';
                ++r.i;
            }
            int64_t v = 0;
            int n = 0;
            while (n < width && r.more() && TextReader::digit(r.peek())) {
                // A number too long for 64 bits stays the largest, which no
                // field takes
                v = v < 100000000000000000 ? v * 10 + (r.peek() - '0') : INT64_MAX;
                ++r.i;
                ++n;
            }
            if (n == 0) {
                r.i = from;
                return r.fail(message, from);
            }
            out = negative ? -v : v;
            return true;
        }

        bool read_pattern(TextReader& r, std::string_view p, PatternFields& f, bool date_only) noexcept {
            size_t i = 0;
            while (i < p.size()) {
                char c = p[i];
                if (c != '%') {
                    if (is_space(c)) {
                        // White space matches none or more of it
                        while (r.more() && is_space(r.peek())) {
                            ++r.i;
                        }
                    } else if (!r.eat(c)) {
                        return r.fail("the text does not follow the pattern");
                    }
                    ++i;
                    continue;
                }
                ++i;   // the %
                int width = -1;
                while (i < p.size() && TextReader::digit(p[i])) {
                    width = (width < 0 ? 0 : width * 10) + (p[i++] - '0');
                    if (width > 100) {
                        width = 100;
                    }
                }
                char modifier = 0;   // E or O, after the width: %3Ez
                if (i < p.size() && (p[i] == 'E' || p[i] == 'O')) {
                    modifier = p[i++];
                }
                if (i == p.size()) {
                    return r.fail("a pattern that ends with an unfinished specifier", r.i);
                }
                char s = p[i++];
                auto w = [&](int by_default) { return width > 0 ? width : by_default; };
                char kind = specifier_kind(s);
                if (date_only && (kind == 't' || kind == 'z' || kind == 'b')) {
                    return r.fail("a specifier of a time of day or of a zone in the pattern of a date", r.i);
                }
                bool date_spec = kind == 'd' || kind == 'b';
                if (date_spec && f.date_at == size_t(-1)) {
                    f.date_at = r.i;
                }
                if (kind == 't' && f.time_at == size_t(-1)) {
                    f.time_at = r.i;
                }
                size_t length = 0;
                switch (s) {
                case 'a': case 'A': {
                    int k = r.name(LongDays, 7, length);
                    if (k < 0) {
                        k = r.name(ShortDays, 7, length);
                    }
                    if (k < 0) {
                        return r.fail("a day of the week expected: Mon … Sun or Monday … Sunday");
                    }
                    if (!set_once(r, f.weekday, k + 1, r.i - length)) {
                        return false;
                    }
                    break;
                }
                case 'b': case 'B': case 'h': {
                    int k = r.name(LongMonths, 12, length);
                    if (k < 0) {
                        k = r.name(ShortMonths, 12, length);
                    }
                    if (k < 0) {
                        return r.fail("a month expected: Jan … Dec or January … December");
                    }
                    if (!set_once(r, f.month, k + 1, r.i - length)) {
                        return false;
                    }
                    break;
                }
                case 'C':
                    // two digits by default, as std::chrono::parse reads it; the
                    // centuries of the years -32767 to 32767 with a width
                    // (%3C reads "-328", the century of -32767, written so)
                    if (!read_field(r, w(2), -328, 327, f.century, "a century expected", true)) {
                        return false;
                    }
                    break;
                case 'd': case 'e':
                    if (s == 'e' && r.peek() == ' ') {
                        ++r.i;
                    }
                    if (!read_field(r, w(2), 1, 31, f.day, "a day of the month from 1 to 31 expected")) {
                        return false;
                    }
                    break;
                case 'D': case 'x':
                    if (!read_pattern(r, "%m/%d/%y", f, date_only)) {
                        return false;
                    }
                    break;
                case 'F': {
                    // The width is the year's
                    char year[8] = "%4Y";
                    if (width > 0 && width < 10) {
                        year[1] = char('0' + width);
                    }
                    if (!read_pattern(r, year, f, date_only) || !read_pattern(r, "-%m-%d", f, date_only)) {
                        return false;
                    }
                    break;
                }
                case 'g':
                    if (!read_field(r, w(2), 0, 99, f.iso_short_year, "a year of the week of up to two digits expected")) {
                        return false;
                    }
                    break;
                case 'G': {
                    optional<int64_t> y;
                    size_t at = r.i;
                    if (!read_field(r, w(4), -32767, 32767, y, "a year of the week expected", true) || !set_once(r, f.iso_year, int(*y), at)) {
                        return false;
                    }
                    break;
                }
                case 'j':
                    if (!read_field(r, w(3), 1, 366, f.year_day, "a day of the year from 1 to 366 expected")) {
                        return false;
                    }
                    break;
                case 'm':
                    if (!read_field(r, w(2), 1, 12, f.month, "a month from 1 to 12 expected")) {
                        return false;
                    }
                    break;
                case 'U':
                    if (!read_field(r, w(2), 0, 53, f.week_sunday, "a week from 0 to 53 expected")) {
                        return false;
                    }
                    break;
                case 'W':
                    if (!read_field(r, w(2), 0, 53, f.week_monday, "a week from 0 to 53 expected")) {
                        return false;
                    }
                    break;
                case 'V':
                    if (!read_field(r, w(2), 1, 53, f.iso_week, "a week from 1 to 53 expected")) {
                        return false;
                    }
                    break;
                case 'u': {
                    optional<int> v;
                    size_t at = r.i;
                    if (!read_field(r, w(1), 1, 7, v, "a day of the week from 1 to 7 expected") || !set_once(r, f.weekday, *v, at)) {
                        return false;
                    }
                    break;
                }
                case 'w': {
                    optional<int> v;
                    size_t at = r.i;
                    if (!read_field(r, w(1), 0, 6, v, "a day of the week from 0 to 6 expected") || !set_once(r, f.weekday, *v == 0 ? 7 : *v, at)) {
                        return false;
                    }
                    break;
                }
                case 'y':
                    if (!read_field(r, w(2), 0, 99, f.short_year, "a year of up to two digits expected")) {
                        return false;
                    }
                    break;
                case 'Y':
                    if (!read_field(r, w(4), -32767, 32767, f.year, "a year expected", true)) {
                        return false;
                    }
                    break;
                case 'H':
                    if (!read_field(r, w(2), 0, 23, f.hour, "an hour from 0 to 23 expected")) {
                        return false;
                    }
                    break;
                case 'I':
                    if (!read_field(r, w(2), 1, 12, f.hour12, "an hour from 1 to 12 expected")) {
                        return false;
                    }
                    break;
                case 'M':
                    if (!read_field(r, w(2), 0, 59, f.minute, "a minute from 0 to 59 expected")) {
                        return false;
                    }
                    break;
                case 'S': {
                    if (!read_field(r, w(2), 0, 60, f.second, "a second from 0 to 60 expected")) {
                        return false;
                    }
                    // A fraction, if the text has one
                    // A fraction, if the text has one: nine digits at most,
                    // the nanoseconds a datetime holds, as std::chrono::parse
                    // reads as many as the precision it parses into
                    if ((r.peek() == '.' || r.peek() == ',') && r.i + 1 < r.s.size() && TextReader::digit(r.s[r.i + 1])) {
                        ++r.i;
                        if (!read_fraction(r, f.nanos, 9)) {
                            return false;
                        }
                    }
                    break;
                }
                case 'p': {
                    size_t at = r.i;
                    bool pm = false;
                    if (!r.word("AM", "AM or PM expected")) {
                        r.why = nullptr;
                        if (!r.word("PM", "AM or PM expected")) {
                            return false;
                        }
                        pm = true;
                    }
                    if (!set_once(r, f.pm, pm, at)) {
                        return false;
                    }
                    break;
                }
                case 'R':
                    if (!read_pattern(r, "%H:%M", f, date_only)) {
                        return false;
                    }
                    break;
                case 'T': case 'X':
                    if (!read_pattern(r, "%H:%M:%S", f, date_only)) {
                        return false;
                    }
                    break;
                case 'r':
                    if (!read_pattern(r, "%I:%M:%S %p", f, date_only)) {
                        return false;
                    }
                    break;
                case 'c':
                    if (!read_pattern(r, "%a %b %d %H:%M:%S %Y", f, date_only)) {
                        return false;
                    }
                    break;
                case 'z': {
                    // [+|-]hh[mm]; with E or O, [+|-]h[h][:mm]
                    bool colon = modifier != 0;   // the modifier as read, not the byte after %: a width stands there in %1Ez (audit time 14)
                    // [time.parse]: [+|-]hh[mm], the sign optional
                    size_t at = r.i;
                    int sign = r.peek() == '-' ? -1 : 1;
                    if (r.peek() == '+' || r.peek() == '-') {
                        ++r.i;
                    } else if (!TextReader::digit(r.peek())) {
                        return r.fail("an offset expected: +hh, +hhmm or -hhmm");
                    }
                    int h = 0, m = 0, n = 0;
                    if (colon) {
                        if (!r.number_between(1, 2, h, n, "the hours of the offset expected")) {
                            return false;
                        }
                        if (r.eat(':') && !r.number(2, m, "the minutes of the offset expected")) {
                            return false;
                        }
                    } else {
                        if (!r.number(2, h, "the hours of the offset expected")) {
                            return false;
                        }
                        if (r.more() && TextReader::digit(r.peek()) && !r.number(2, m, "the minutes of the offset expected")) {
                            return false;
                        }
                    }
                    if (h > 23 || m > 59) {
                        return r.fail("an offset from -23:59 to +23:59 expected", at);
                    }
                    if (!set_once(r, f.offset, int32_t(sign * (h * 3600 + m * 60)), at)) {
                        return false;
                    }
                    break;
                }
                case 'Z': {
                    size_t from = r.i;
                    while (r.more() && (TextReader::letter(r.peek()) || TextReader::digit(r.peek()) || r.peek() == '+' || r.peek() == '-' || r.peek() == '_' || r.peek() == '/')) {
                        ++r.i;
                    }
                    if (r.i == from) {
                        return r.fail("an abbreviation of a zone expected");
                    }
                    f.abbreviation = r.s.substr(from, r.i - from);
                    f.has_abbreviation = true;
                    break;
                }
                case 'n':
                    if (!r.more() || !is_space(r.peek())) {
                        return r.fail("a white space expected");
                    }
                    ++r.i;
                    break;
                case 't':
                    if (r.more() && is_space(r.peek())) {
                        ++r.i;
                    }
                    break;
                case '%':
                    if (!r.eat('%')) {
                        return r.fail("'%' expected");
                    }
                    break;
                default:
                    return r.fail("a specifier this reader does not know", r.i);
                }
            }
            return true;
        }

        expected<time::date, error> date_of_fields(const PatternFields& f, size_t at) noexcept {
            optional<int64_t> year = f.year;
            if (f.year && f.short_year && (*f.year < 0 ? -*f.year : *f.year) % 100 != *f.short_year) {
                return unexpected(error("a year of two digits that is not the year's", at));
            }
            if (f.year && f.century && floor_div(*f.year, 100) != *f.century) {
                return unexpected(error("a century that is not the year's", at));
            }
            if (!year && f.short_year) {
                year = pattern_year(f.century, *f.short_year);
            } else if (!year && f.century) {
                year = int64_t(*f.century) * 100;
            }
            optional<time::date> d;
            if (year && f.month && f.day) {
                if (!time::date::is_valid(int(*year), *f.month, *f.day)) {
                    return unexpected(error("a day that the month has expected", at));
                }
                d = time::date(int(*year), *f.month, *f.day);
            } else if (year && f.year_day) {
                bool leap = time::date(int(*year), 1, 1).is_leap_year();
                if (*f.year_day > (leap ? 366 : 365)) {
                    return unexpected(error("a day that the year has expected", at));
                }
                d = time::date(int(*year), 1, *f.year_day);
            } else if (year && f.weekday && (f.week_sunday || f.week_monday)) {
                // Week 1 starts on the year's first Sunday (%U) or Monday
                // (%W); the days before it are week 0
                time::date jan1(int(*year), 1, 1);
                int jan1_weekday = int(jan1.weekday());   // Monday 1
                int first = f.week_sunday ? (7 - jan1_weekday % 7) % 7 : (8 - jan1_weekday) % 7;   // days to the first such day
                int week = f.week_sunday ? *f.week_sunday : *f.week_monday;
                int offset_in_week = f.week_sunday ? *f.weekday % 7 : *f.weekday - 1;
                int days = first + (week - 1) * 7 + offset_in_week;
                d = jan1.add_days(days);
                // Past either end of the calendar add_days stops at the end,
                // a day of the year asked for but not the one named
                if (d->year() != *year || jan1.days_until(*d) != days) {
                    return unexpected(error("a week and a day that the year has expected", at));
                }
            } else if ((f.iso_year || f.iso_short_year) && f.iso_week && f.weekday) {
                // %C, the century of the year, taken for the year of weeks
                // too, as Hinnant's library does. The two differ in a few
                // days at a century's edge, where %C %g names two dates
                // (2000-01-01 and 2099-12-26 are both "20 99 W52 6"): read
                // as the one in the year of weeks %C %g make, and refused
                // when that year has no such week (2100-01-01, "21 99 W53
                // 5", 2199 having 52), where Hinnant's reads into the next
                int iy = f.iso_year ? *f.iso_year : int(pattern_year(f.century, *f.iso_short_year));
                if (*f.iso_week > iso_weeks_in(iy)) {
                    return unexpected(error("a week that the year of weeks has expected", at));
                }
                time::date jan4(iy, 1, 4);
                d = jan4.add_days(-(int(jan4.weekday()) - 1) + (*f.iso_week - 1) * 7 + (*f.weekday - 1));
            } else {
                return unexpected(error("a date expected: the pattern names no year, month and day, no day of a year and no week", at));
            }
            if (f.weekday && int(d->weekday()) != *f.weekday) {
                return unexpected(error("a day of the week that is not the date's", at));
            }
            if (f.month && int(d->month()) != *f.month) {
                return unexpected(error("a month that is not the date's", at));
            }
            if (f.year_day && d->year_day() != *f.year_day) {
                return unexpected(error("a day of the year that is not the date's", at));
            }
            // The fields the date was not made of are checked against it
            // too, as std::chrono::parse refuses a text that says two
            // things: the year where the week date made it, the weeks and
            // the year of weeks where %Y %m %d or %j did ("2026-09-24 W01"
            // was the 24th of September, audit time 8). Each is the
            // number write_pattern writes for the date (%y and %C as their
            // digits: %y alone reads 1969 to 2068, a week date of 1850 is
            // still written "50")
            int64_t dy = d->year();
            if ((f.year && dy != *f.year) || (f.short_year && (dy < 0 ? -dy : dy) % 100 != *f.short_year)
                || (f.century && floor_div(dy, 100) != *f.century)) {
                return unexpected(error("a year that is not the date's", at));
            }
            if (f.iso_week || f.iso_year || f.iso_short_year) {
                time::iso_week w = d->iso_week();
                if ((f.iso_week && w.week != *f.iso_week) || (f.iso_year && w.year != *f.iso_year)
                    || (f.iso_short_year && (w.year < 0 ? -w.year : w.year) % 100 != *f.iso_short_year)) {
                    return unexpected(error("a week that is not the date's", at));
                }
            }
            if (f.week_sunday || f.week_monday) {
                int weekday = int(d->weekday());   // Monday 1
                int yday = d->year_day() - 1;
                if ((f.week_sunday && (yday + 7 - weekday % 7) / 7 != *f.week_sunday)
                    || (f.week_monday && (yday + 7 - (weekday - 1)) / 7 != *f.week_monday)) {
                    return unexpected(error("a week that is not the date's", at));
                }
            }
            return *d;
        }
    }

    expected<datetime, error> datetime::parse(string_view s, layout format) noexcept {
        switch (detail::LayoutAccess::kind(format)) {
        case detail::Rfc3339:
        case detail::Rfc3339Nano:
            return detail::parse_rfc3339(s);
        case detail::Http:
            return detail::parse_http(s);
        case detail::Email:
            return detail::parse_email(s);
        default:
            return detail::parse_iso8601(s);
        }
    }

    namespace detail {
        expected<datetime, error> parse_with_pattern(std::string_view text, std::string_view pattern, const time::zone& z) noexcept {
            TextReader r{text};
            PatternFields f;
            if (!read_pattern(r, pattern, f, false)) {
                return unexpected(error(r.why, r.at));
            }
            if (r.more()) {
                return unexpected(error("the end of the text expected", r.i));
            }
            if (f.date_at == size_t(-1)) {
                f.date_at = 0;
            }
            auto d = date_of_fields(f, f.date_at);
            if (!d) {
                return unexpected(d.error());
            }
            size_t time_at = f.time_at == size_t(-1) ? 0 : f.time_at;
            int hour = f.hour ? *f.hour : 0;
            if (f.hour12) {
                if (!f.pm) {
                    return unexpected(error("%p with %I expected: 12 hours need AM or PM", time_at));
                }
                hour = *f.hour12 % 12 + (*f.pm ? 12 : 0);
                if (f.hour && *f.hour != hour) {
                    return unexpected(error("an hour of 12 that is not the hour of 24", time_at));
                }
            }
            if (f.pm && f.hour && !f.hour12 && (*f.hour >= 12) != *f.pm) {
                return unexpected(error("AM or PM that is not the hour's", time_at));
            }
            int minute = f.minute ? *f.minute : 0;
            int second = f.second ? *f.second : 0;
            // An offset in the text: an instant, in a fixed zone
            if (f.offset) {
                ReadFields rf{d->year(), int(d->month()), d->day(), hour, minute, second, f.nanos, *f.offset, *f.offset == 0};
                return instant_of_fields(rf, f.date_at, time_at);
            }
            std::string_view abbreviation = f.abbreviation;
            if (f.has_abbreviation && (abbreviation == "UTC" || abbreviation == "GMT" || abbreviation == "Z" || abbreviation == "UT")) {
                ReadFields rf{d->year(), int(d->month()), d->day(), hour, minute, second, f.nanos, 0, true};
                return instant_of_fields(rf, f.date_at, time_at);
            }
            // A time of the zone's clock; a second of 60 is a leap second only
            // where the zone's clock is UTC's
            if (second == 60) {
                if (z != time::zone::utc()) {
                    return unexpected(error("a second of 60 is a leap second, the last of a day in UTC", time_at));
                }
                ReadFields rf{d->year(), int(d->month()), d->day(), hour, minute, second, f.nanos, 0, true};
                return instant_of_fields(rf, f.date_at, time_at);
            }
            int64_t wall = wall_seconds(*d, hour, minute, second);
            const auto& zd = ZoneAccess::data(z);
            WallInstants w = instants_of(zd, wall);
            int64_t t;
            if (f.has_abbreviation) {
                // The instant whose abbreviation it is
                auto named = [&](int64_t at) {
                    auto state = ZoneAccess::state_at(zd, at);
                    return std::string_view(state.abbreviation ? *state.abbreviation : zd.name) == abbreviation;
                };
                if (w.count >= 1 && named(w.first)) {
                    t = w.first;
                } else if (w.count == 2 && named(w.second)) {
                    t = w.second;
                } else {
                    return unexpected(error("an abbreviation the zone does not have at that time", time_at));
                }
            } else {
                t = instant_of(zd, wall, 0);
            }
            __int128 ns = (__int128)t * NanosPerSecond + f.nanos;
            if (ns < INT64_MIN || ns > INT64_MAX) {
                return unexpected(error("an instant within the years 1677 to 2262 expected", f.date_at));
            }
            return datetime::from_unix_nano(int64_t(ns), z);
        }
    }
}

namespace sgcl::inline v1::txt {
    void formatter<time::weekday>::write(format_sink& out, time::weekday d, const format_spec& spec, std::string_view pattern) noexcept {
        unsigned n = static_cast<unsigned>(d);
        if (n < 1 || n > 7) {
            string text = time::to_string(d);
            detail::put_padded(out, std::string_view(text), spec);
            return;
        }
        time::detail::Moment m;
        m.has_date = true;
        m.weekday = int(n);
        detail::put_body_in_field(out, spec, [&](format_sink& to) {
            time::detail::write_pattern(to, pattern.data() ? pattern : std::string_view("%A"), m);
        });
    }

    void formatter<time::month>::write(format_sink& out, time::month mo, const format_spec& spec, std::string_view pattern) noexcept {
        unsigned n = static_cast<unsigned>(mo);
        if (n < 1 || n > 12) {
            string text = time::to_string(mo);
            detail::put_padded(out, std::string_view(text), spec);
            return;
        }
        time::detail::Moment m;
        m.has_date = true;
        m.month = int(n);
        detail::put_body_in_field(out, spec, [&](format_sink& to) {
            time::detail::write_pattern(to, pattern.data() ? pattern : std::string_view("%B"), m);
        });
    }

    void formatter<std::chrono::year_month_day>::write(format_sink& out, const std::chrono::year_month_day& d, const format_spec& spec, std::string_view pattern) {
        time::detail::Moment m;
        if (d.ok()) {
            time::detail::fill_date(m, time::date(d));
            detail::write_chrono(out, spec, pattern, "%F", m);
            return;
        }
        // Not a date. A pattern asks for what it has not (its day of
        // the week, its day of the year): refused, as std::format
        // refuses it; {} is the fields as they are and the sentence
        // std writes after them
        if (pattern.data()) {
            throw invalid_argument("sgcl::txt::format: a pattern of a year_month_day that is not a valid date");
        }
        m.has_date = true;
        m.year = int(d.year());
        m.month = int(unsigned(d.month()));
        m.day = int(unsigned(d.day()));
        detail::write_chrono(out, spec, pattern, "%F", m, " is not a valid date");
    }

    void formatter<std::chrono::weekday>::write(format_sink& out, const std::chrono::weekday& d, const format_spec& spec, std::string_view pattern) noexcept {
        if (!d.ok()) {
            string text(std::to_string(d.c_encoding()) + " is not a valid weekday");
            detail::put_padded(out, std::string_view(text), spec);
            return;
        }
        time::detail::Moment m;
        m.has_date = true;
        m.weekday = int(d.iso_encoding());
        detail::write_chrono(out, spec, pattern, "%a", m);
    }
}
