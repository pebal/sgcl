//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XML Schema 1.0 Part 2 (Datatypes): the lexical spaces of the primitives
// read into values (decimal exact as its digits, float and double rounded
// once, dates and times with their time zone, durations as months and
// seconds), the partial orders of 3.2, white space, the facets of 4.3, and
// the 44 built-in types with the facets their definitions give.
#include <src/encoding/detail/xsd_types.h>

#include <sgcl/core/string.h>
#include <src/encoding/detail/xsd_model.h>
#include <src/encoding/detail/xsd_regex.h>

#include <algorithm>
#include <bit>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::encoding::detail {
    namespace {
        bool is_space(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\n' || c == '\r';
        }

        bool digits(std::string_view s) noexcept {
            if (s.empty()) {
                return false;
            }
            for (char c : s) {
                if (c < '0' || c > '9') {
                    return false;
                }
            }
            return true;
        }

        // A code point of UTF-8 text (the parser gave it well formed)
        size_t decode(std::string_view s, size_t i, char32_t& cp) noexcept {
            uint8_t b = uint8_t(s[i]);
            if (b < 0x80) {
                cp = b;
                return 1;
            }
            size_t n = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : 2;
            if (i + n > s.size()) {
                cp = 0xFFFD;
                return s.size() - i;
            }
            char32_t v = b & (0x7F >> n);
            for (size_t k = 1; k < n; ++k) {
                v = (v << 6) | (uint8_t(s[i + k]) & 0x3F);
            }
            cp = v;
            return n;
        }

        bool name_like(std::string_view s, bool first_start, bool colon) {
            if (s.empty()) {
                return false;
            }
            const XsdCharSet& start = xsd_name_start_chars();
            const XsdCharSet& rest = xsd_name_chars();
            size_t i = 0;
            bool first = true;
            while (i < s.size()) {
                char32_t cp;
                size_t n = decode(s, i, cp);
                if (cp == ':' && !colon) {
                    return false;
                }
                if (!(first && first_start ? start.contains(cp) : rest.contains(cp))) {
                    return false;
                }
                first = false;
                i += n;
            }
            return true;
        }

        bool is_language(std::string_view s) noexcept {
            // [a-zA-Z]{1,8}(-[a-zA-Z0-9]{1,8})*
            size_t i = 0;
            bool first = true;
            while (true) {
                size_t start = i;
                while (i < s.size() && (std::isalpha(uint8_t(s[i])) || (!first && std::isdigit(uint8_t(s[i]))))) {
                    if (uint8_t(s[i]) >= 0x80) {
                        return false;
                    }
                    ++i;
                }
                if (i == start || i - start > 8) {
                    return false;
                }
                if (i == s.size()) {
                    return true;
                }
                if (s[i] != '-') {
                    return false;
                }
                ++i;
                first = false;
            }
        }

        // ---- decimal: the digits of the value, sign apart

        // views into the text read (no copy: a decimal is read at every
        // value and compared at every bound)
        struct Decimal {
            bool negative = false;
            std::string_view whole;   // no leading zeros ("" for 0)
            std::string_view frac;    // no trailing zeros
        };

        bool parse_decimal(std::string_view s, Decimal& d, bool integer) {
            size_t i = 0;
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
                d.negative = s[i] == '-';
                ++i;
            }
            size_t a = i;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                ++i;
            }
            std::string_view whole = s.substr(a, i - a);
            std::string_view frac;
            bool point = false;
            if (i < s.size() && s[i] == '.') {
                if (integer) {
                    return false;
                }
                point = true;
                ++i;
                size_t b = i;
                while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                    ++i;
                }
                frac = s.substr(b, i - b);
            }
            if (i != s.size() || (whole.empty() && frac.empty()) || (point && whole.empty() && frac.empty())) {
                return false;
            }
            size_t z = 0;
            while (z < whole.size() && whole[z] == '0') {
                ++z;
            }
            d.whole = whole.substr(z);
            size_t e = frac.size();
            while (e > 0 && frac[e - 1] == '0') {
                --e;
            }
            d.frac = frac.substr(0, e);
            if (d.whole.empty() && d.frac.empty()) {
                d.negative = false;
            }
            return true;
        }

        std::string decimal_text(const Decimal& d) {
            std::string t;
            t.reserve(d.whole.size() + d.frac.size() + 3);
            if (d.negative) t += '-';
            if (d.whole.empty()) {
                t += '0';
            } else {
                t += d.whole;
            }
            if (!d.frac.empty()) {
                t += '.';
                t += d.frac;
            }
            return t;
        }

        // views into `text`, which outlives the result
        Decimal decimal_of(const std::string& text) {
            Decimal d;
            parse_decimal(text, d, false);
            return d;
        }

        int compare_magnitude(const Decimal& a, const Decimal& b) {
            if (a.whole.size() != b.whole.size()) {
                return a.whole.size() < b.whole.size() ? -1 : 1;
            }
            if (int c = a.whole.compare(b.whole)) {
                return c < 0 ? -1 : 1;
            }
            size_t n = std::max(a.frac.size(), b.frac.size());
            for (size_t i = 0; i < n; ++i) {
                char x = i < a.frac.size() ? a.frac[i] : '0';
                char y = i < b.frac.size() ? b.frac[i] : '0';
                if (x != y) {
                    return x < y ? -1 : 1;
                }
            }
            return 0;
        }

        int compare_decimal(const Decimal& a, const Decimal& b) {
            if (a.negative != b.negative) {
                return a.negative ? -1 : 1;
            }
            int m = compare_magnitude(a, b);
            return a.negative ? -m : m;
        }

        // ---- float and double

        bool parse_float(std::string_view s, double& v, bool single) {
            if (s == "INF") {
                v = std::numeric_limits<double>::infinity();
                return true;
            }
            if (s == "-INF") {
                v = -std::numeric_limits<double>::infinity();
                return true;
            }
            if (s == "NaN") {
                v = std::numeric_limits<double>::quiet_NaN();
                return true;
            }
            // (\+|-)?([0-9]+(\.[0-9]*)?|\.[0-9]+)([Ee](\+|-)?[0-9]+)?
            size_t i = 0;
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
                ++i;
            }
            size_t m = i;
            while (i < s.size() && std::isdigit(uint8_t(s[i]))) {
                ++i;
            }
            bool whole = i > m;
            bool frac = false;
            if (i < s.size() && s[i] == '.') {
                ++i;
                size_t f = i;
                while (i < s.size() && std::isdigit(uint8_t(s[i]))) {
                    ++i;
                }
                frac = i > f;
            }
            if (!whole && !frac) {
                return false;
            }
            if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
                ++i;
                if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
                    ++i;
                }
                size_t e = i;
                while (i < s.size() && std::isdigit(uint8_t(s[i]))) {
                    ++i;
                }
                if (i == e) {
                    return false;
                }
            }
            if (i != s.size()) {
                return false;
            }
            std::string_view body = s[0] == '+' ? s.substr(1) : s;
            if (single) {
                float f = 0;
                auto r = std::from_chars(body.data(), body.data() + body.size(), f);
                if (r.ec == std::errc::result_out_of_range) {
                    // past the largest: infinity; under the least: zero (Part 2, 3.2.4: rounded)
                    double d = 0;
                    auto r2 = std::from_chars(body.data(), body.data() + body.size(), d);
                    if (r2.ec == std::errc::result_out_of_range) {
                        bool neg = body[0] == '-';
                        size_t e = body.find_first_of("eE");
                        bool big = e != std::string_view::npos && body.size() > e + 1 && body[e + 1] != '-';
                        d = big ? std::numeric_limits<double>::infinity() : 0.0;
                        d = neg ? -d : d;
                    }
                    f = float(d);
                } else if (r.ec != std::errc()) {
                    return false;
                }
                v = double(f);
            } else {
                double d = 0;
                auto r = std::from_chars(body.data(), body.data() + body.size(), d);
                if (r.ec == std::errc::result_out_of_range) {
                    bool neg = body[0] == '-';
                    size_t e = body.find_first_of("eE");
                    bool big = e != std::string_view::npos && body.size() > e + 1 && body[e + 1] != '-';
                    d = big ? std::numeric_limits<double>::infinity() : 0.0;
                    d = neg ? -d : d;
                } else if (r.ec != std::errc()) {
                    return false;
                }
                v = d;
            }
            return true;
        }

        // ---- dates and times

        bool leap(int64_t year) noexcept {
            int64_t y = year < 0 ? year + 1 : year;   // 1 BCE (-1) is the astronomical year 0
            return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
        }

        int days_in(int64_t year, int month) noexcept {
            static const int D[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
            return month == 2 && leap(year) ? 29 : D[month - 1];
        }

        // Days from 1970-01-01 of a proleptic Gregorian date (astronomical year)
        __int128 days_from_civil(__int128 y, int m, int d) noexcept {
            y -= m <= 2;
            __int128 era = (y >= 0 ? y : y - 399) / 400;
            __int128 yoe = y - era * 400;
            __int128 doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
            __int128 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
            return era * 146097 + doe - 719468;
        }

        bool two(std::string_view s, size_t i, int32_t& v) noexcept {
            if (i + 2 > s.size() || !std::isdigit(uint8_t(s[i])) || !std::isdigit(uint8_t(s[i + 1]))) {
                return false;
            }
            v = (s[i] - '0') * 10 + (s[i + 1] - '0');
            return true;
        }

        // -?yyyy+ : four digits or more, no leading zero past four, not 0000
        bool year(std::string_view s, size_t& i, int64_t& y) noexcept {
            bool neg = false;
            if (i < s.size() && s[i] == '-') {
                neg = true;
                ++i;
            }
            size_t a = i;
            while (i < s.size() && std::isdigit(uint8_t(s[i]))) {
                ++i;
            }
            size_t n = i - a;
            if (n < 4 || (n > 4 && s[a] == '0') || n > 15) {
                return false;
            }
            int64_t v = 0;
            for (size_t k = a; k < i; ++k) {
                v = v * 10 + (s[k] - '0');
            }
            if (v == 0) {
                return false;
            }
            y = neg ? -v : v;
            return true;
        }

        bool timezone(std::string_view s, size_t& i, XsdDateTime& t) noexcept {
            if (i == s.size()) {
                return true;
            }
            if (s[i] == 'Z') {
                ++i;
                t.has_tz = true;
                t.tz = 0;
                return i == s.size();
            }
            if (s[i] != '+' && s[i] != '-') {
                return false;
            }
            bool neg = s[i] == '-';
            int32_t h, m;
            if (!two(s, i + 1, h) || i + 3 >= s.size() || s[i + 3] != ':' || !two(s, i + 4, m)) {
                return false;
            }
            i += 6;
            if (h > 14 || m > 59 || (h == 14 && m != 0)) {
                return false;
            }
            t.has_tz = true;
            t.tz = (neg ? -1 : 1) * (h * 60 + m);
            return i == s.size();
        }

        bool time_part(std::string_view s, size_t& i, XsdDateTime& t) noexcept {
            if (!two(s, i, t.hour) || i + 2 >= s.size() || s[i + 2] != ':' || !two(s, i + 3, t.minute) || i + 5 >= s.size() || s[i + 5] != ':' ||
                !two(s, i + 6, t.second)) {
                return false;
            }
            i += 8;
            if (i < s.size() && s[i] == '.') {
                size_t a = ++i;
                while (i < s.size() && std::isdigit(uint8_t(s[i]))) {
                    ++i;
                }
                if (i == a) {
                    return false;
                }
                std::string_view f = s.substr(a, i - a);
                while (!f.empty() && f.back() == '0') {
                    f.remove_suffix(1);
                }
                t.fraction.assign(f);
            }
            if (t.hour == 24) {
                // 24:00:00 is the next day's start (XML Schema 1.0 Second Edition)
                if (t.minute || t.second || !t.fraction.empty()) {
                    return false;
                }
            } else if (t.hour > 23) {
                return false;
            }
            return t.minute <= 59 && t.second <= 59;
        }

        bool date_part(std::string_view s, size_t& i, XsdDateTime& t) noexcept {
            if (!year(s, i, t.year) || i >= s.size() || s[i] != '-' || !two(s, i + 1, t.month) || i + 3 >= s.size() || s[i + 3] != '-' ||
                !two(s, i + 4, t.day)) {
                return false;
            }
            i += 6;
            return t.month >= 1 && t.month <= 12 && t.day >= 1 && t.day <= days_in(t.year, t.month);
        }

        bool parse_date_kind(XsdPrim p, std::string_view s, XsdDateTime& t) {
            size_t i = 0;
            switch (p) {
                case XsdPrim::date_time:
                    if (!date_part(s, i, t) || i >= s.size() || s[i] != 'T') return false;
                    ++i;
                    if (!time_part(s, i, t)) return false;
                    break;
                case XsdPrim::time:
                    if (!time_part(s, i, t)) return false;
                    break;
                case XsdPrim::date:
                    if (!date_part(s, i, t)) return false;
                    break;
                case XsdPrim::g_year_month:
                    if (!year(s, i, t.year) || i >= s.size() || s[i] != '-' || !two(s, i + 1, t.month)) return false;
                    i += 3;
                    if (t.month < 1 || t.month > 12) return false;
                    break;
                case XsdPrim::g_year:
                    if (!year(s, i, t.year)) return false;
                    break;
                case XsdPrim::g_month_day:
                    if (s.substr(0, 2) != "--" || !two(s, 2, t.month) || s.size() < 7 || s[4] != '-' || !two(s, 5, t.day)) return false;
                    i = 7;
                    if (t.month < 1 || t.month > 12 || t.day < 1 || t.day > days_in(2000, t.month)) return false;
                    break;
                case XsdPrim::g_day:
                    if (s.substr(0, 3) != "---" || !two(s, 3, t.day)) return false;
                    i = 5;
                    if (t.day < 1 || t.day > 31) return false;
                    break;
                case XsdPrim::g_month:
                    if (s.substr(0, 2) != "--" || !two(s, 2, t.month)) return false;
                    i = 4;   // --MM (Second Edition, 3.2.14.1; the first's --MM-- was an error)
                    if (t.month < 1 || t.month > 12) return false;
                    break;
                default:
                    return false;
            }
            return timezone(s, i, t);
        }

        // A date kind on the time line: seconds (UTC when it has a zone) and the fraction
        struct Instant {
            __int128 seconds = 0;
            std::string fraction;
        };

        Instant instant(XsdPrim p, const XsdDateTime& t) {
            int64_t y = t.year;
            int m = t.month, d = t.day;
            switch (p) {
                case XsdPrim::time: y = 1972; m = 12; d = 31; break;
                case XsdPrim::g_year_month: d = 1; break;
                case XsdPrim::g_year: m = 1; d = 1; break;
                case XsdPrim::g_month_day: y = 1972; break;
                case XsdPrim::g_day: y = 1972; m = 12; break;
                case XsdPrim::g_month: y = 1972; d = 1; break;
                default: break;
            }
            __int128 ay = y < 0 ? __int128(y) + 1 : __int128(y);
            Instant r;
            r.seconds = days_from_civil(ay, m, d) * 86400 + __int128(t.hour) * 3600 + t.minute * 60 + t.second - __int128(t.tz) * 60;
            r.fraction = t.fraction;
            return r;
        }

        int compare_fraction(const std::string& a, const std::string& b) {
            size_t n = std::max(a.size(), b.size());
            for (size_t i = 0; i < n; ++i) {
                char x = i < a.size() ? a[i] : '0';
                char y = i < b.size() ? b[i] : '0';
                if (x != y) {
                    return x < y ? -1 : 1;
                }
            }
            return 0;
        }

        int compare_instant(const Instant& a, const Instant& b) {
            if (a.seconds != b.seconds) {
                return a.seconds < b.seconds ? -1 : 1;
            }
            return compare_fraction(a.fraction, b.fraction);
        }

        int compare_dates(XsdPrim p, const XsdDateTime& a, const XsdDateTime& b) {
            Instant x = instant(p, a), y = instant(p, b);
            if (a.has_tz == b.has_tz) {
                return compare_instant(x, y);
            }
            // one with a zone, one without: determinate only past fourteen hours (3.2.7.4)
            bool flip = !a.has_tz;
            const Instant& z = flip ? y : x;   // the zoned one
            Instant lo = flip ? x : y, hi = lo;
            lo.seconds -= 14 * 3600;
            hi.seconds += 14 * 3600;
            int r;
            if (compare_instant(z, lo) < 0) {
                r = -1;
            } else if (compare_instant(z, hi) > 0) {
                r = 1;
            } else {
                return 2;
            }
            return flip ? -r : r;
        }

        // ---- durations

        bool parse_duration(std::string_view s, XsdDuration& d) {
            size_t i = 0;
            if (i < s.size() && s[i] == '-') {
                d.negative = true;
                ++i;
            }
            if (i >= s.size() || s[i] != 'P') {
                return false;
            }
            ++i;
            __int128 months = 0, seconds = 0;
            bool any = false, in_time = false;
            const char* order = "YMDTHMS";
            size_t at = 0;   // where in `order` the next designator may be
            while (i < s.size()) {
                if (s[i] == 'T') {
                    if (in_time || at > 3) return false;
                    in_time = true;
                    at = 4;
                    ++i;
                    if (i == s.size()) return false;   // T with nothing after it
                    continue;
                }
                size_t a = i;
                while (i < s.size() && std::isdigit(uint8_t(s[i]))) {
                    ++i;
                }
                if (i == a || i - a > 18) {
                    return false;
                }
                __int128 n = 0;
                for (size_t k = a; k < i; ++k) {
                    n = n * 10 + (s[k] - '0');
                }
                std::string frac;
                if (i < s.size() && s[i] == '.') {
                    if (!in_time) return false;
                    size_t f = ++i;
                    while (i < s.size() && std::isdigit(uint8_t(s[i]))) {
                        ++i;
                    }
                    if (i == f || i >= s.size() || s[i] != 'S') return false;
                    frac.assign(s.substr(f, i - f));
                    while (!frac.empty() && frac.back() == '0') frac.pop_back();
                }
                if (i >= s.size()) return false;
                char u = s[i++];
                size_t pos = 0;
                if (!in_time) {
                    pos = u == 'Y' ? 0 : u == 'M' ? 1 : u == 'D' ? 2 : 99;
                } else {
                    pos = u == 'H' ? 4 : u == 'M' ? 5 : u == 'S' ? 6 : 99;
                }
                if (pos == 99 || pos < at) return false;
                at = pos + 1;
                (void)order;
                switch (pos) {
                    case 0: months += n * 12; break;
                    case 1: months += n; break;
                    case 2: seconds += n * 86400; break;
                    case 4: seconds += n * 3600; break;
                    case 5: seconds += n * 60; break;
                    case 6: seconds += n; d.fraction = frac; break;
                }
                any = true;
                if (months > INT64_MAX || seconds > INT64_MAX) {
                    return false;
                }
            }
            if (!any) {
                return false;
            }
            d.months = int64_t(months);
            d.seconds = int64_t(seconds);
            if (d.months == 0 && d.seconds == 0 && d.fraction.empty()) {
                d.negative = false;
            }
            return true;
        }

        // A duration added to a dateTime of a day 1 (the reference points of 3.2.6.2): its instant
        Instant add_duration(int64_t y, int m, const XsdDuration& d) {
            __int128 months = d.negative ? -__int128(d.months) : __int128(d.months);
            __int128 total = __int128(y) * 12 + (m - 1) + months;
            __int128 ny = total >= 0 ? total / 12 : -((-total + 11) / 12);
            int nm = int(total - ny * 12) + 1;
            Instant r;
            r.seconds = days_from_civil(ny, nm, 1) * 86400;
            __int128 s = d.negative ? -__int128(d.seconds) : __int128(d.seconds);
            r.seconds += s;
            if (!d.fraction.empty()) {
                if (d.negative) {
                    // -(s + 0.f) = -(s + 1) + (1 - 0.f)
                    r.seconds -= 1;
                    std::string comp;
                    int borrow = 0;
                    std::string f = d.fraction;
                    comp.resize(f.size());
                    for (size_t k = f.size(); k-- > 0;) {
                        int v = (k + 1 == f.size() ? 10 : 9) - (f[k] - '0') - borrow;
                        borrow = 0;
                        if (v >= 10) { v -= 10; }
                        comp[k] = char('0' + v);
                    }
                    while (!comp.empty() && comp.back() == '0') comp.pop_back();
                    r.fraction = comp;
                } else {
                    r.fraction = d.fraction;
                }
            }
            return r;
        }

        int compare_durations(const XsdDuration& a, const XsdDuration& b) {
            static const int64_t Ref[4][2] = {{1696, 9}, {1697, 2}, {1903, 3}, {1903, 7}};
            int result = 3;
            for (auto& r : Ref) {
                int c = compare_instant(add_duration(r[0], int(r[1]), a), add_duration(r[0], int(r[1]), b));
                if (result == 3) {
                    result = c;
                } else if (result != c) {
                    return 2;
                }
            }
            return result;
        }

        // ---- binary

        int hex_digit(char c) noexcept {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        }

        bool parse_hex(std::string_view s, std::string& out) {
            if (s.size() % 2) {
                return false;
            }
            out.clear();
            out.reserve(s.size() / 2);
            for (size_t i = 0; i < s.size(); i += 2) {
                int a = hex_digit(s[i]), b = hex_digit(s[i + 1]);
                if (a < 0 || b < 0) return false;
                out += char(a * 16 + b);
            }
            return true;
        }

        int b64(char c) noexcept {
            if (c >= 'A' && c <= 'Z') return c - 'A';
            if (c >= 'a' && c <= 'z') return c - 'a' + 26;
            if (c >= '0' && c <= '9') return c - '0' + 52;
            if (c == '+') return 62;
            if (c == '/') return 63;
            return -1;
        }

        // Part 2, 3.2.16: quads of the alphabet (single spaces allowed
        // between characters), the last one padded with the unused bits zero
        bool parse_base64(std::string_view s, std::string& out) {
            std::string chars;
            chars.reserve(s.size());
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] == ' ') {
                    if (i == 0 || i + 1 == s.size() || s[i + 1] == ' ') return false;
                    continue;
                }
                chars += s[i];
            }
            if (chars.size() % 4) {
                return false;
            }
            out.clear();
            for (size_t i = 0; i < chars.size(); i += 4) {
                bool last = i + 4 == chars.size();
                int a = b64(chars[i]), b = b64(chars[i + 1]);
                if (a < 0 || b < 0) return false;
                if (last && chars[i + 2] == '=') {
                    if (chars[i + 3] != '=' || (b & 15)) return false;
                    out += char((a << 2) | (b >> 4));
                    break;
                }
                int c = b64(chars[i + 2]);
                if (c < 0) return false;
                if (last && chars[i + 3] == '=') {
                    if (c & 3) return false;
                    out += char((a << 2) | (b >> 4));
                    out += char(((b & 15) << 4) | (c >> 2));
                    break;
                }
                int d = b64(chars[i + 3]);
                if (d < 0) return false;
                out += char((a << 2) | (b >> 4));
                out += char(((b & 15) << 4) | (c >> 2));
                out += char(((c & 3) << 6) | d);
            }
            return true;
        }

        std::string quote(std::string_view v) {
            std::string out = "'";
            if (xsd_char_count(v) > 64) {
                size_t i = 0, n = 0;
                while (i < v.size() && n < 64) {
                    char32_t cp;
                    i += decode(v, i, cp);
                    ++n;
                }
                out.append(v.substr(0, i));
                out += "...";
            } else {
                out.append(v);
            }
            return out + "'";
        }

        const char* prim_name(XsdPrim p) noexcept {
            switch (p) {
                case XsdPrim::any_simple: return "xs:anySimpleType";
                case XsdPrim::string: return "xs:string";
                case XsdPrim::boolean: return "xs:boolean";
                case XsdPrim::decimal: return "xs:decimal";
                case XsdPrim::float_: return "xs:float";
                case XsdPrim::double_: return "xs:double";
                case XsdPrim::duration: return "xs:duration";
                case XsdPrim::date_time: return "xs:dateTime";
                case XsdPrim::time: return "xs:time";
                case XsdPrim::date: return "xs:date";
                case XsdPrim::g_year_month: return "xs:gYearMonth";
                case XsdPrim::g_year: return "xs:gYear";
                case XsdPrim::g_month_day: return "xs:gMonthDay";
                case XsdPrim::g_day: return "xs:gDay";
                case XsdPrim::g_month: return "xs:gMonth";
                case XsdPrim::hex_binary: return "xs:hexBinary";
                case XsdPrim::base64_binary: return "xs:base64Binary";
                case XsdPrim::any_uri: return "xs:anyURI";
                case XsdPrim::qname: return "xs:QName";
                case XsdPrim::notation: return "xs:NOTATION";
            }
            return "?";
        }

        bool string_family(XsdPrim p) noexcept {
            return p == XsdPrim::string || p == XsdPrim::any_uri || p == XsdPrim::any_simple;
        }
    }

    // ---- public

    bool xsd_is_ncname(std::string_view s) {
        return name_like(s, true, false);
    }

    bool xsd_is_qname(std::string_view s) {
        size_t c = s.find(':');
        if (c == std::string_view::npos) {
            return xsd_is_ncname(s);
        }
        return xsd_is_ncname(s.substr(0, c)) && xsd_is_ncname(s.substr(c + 1));
    }

    uint64_t xsd_char_count(std::string_view s) noexcept {
        uint64_t n = 0;
        for (char c : s) {
            n += (uint8_t(c) & 0xC0) != 0x80;
        }
        return n;
    }

    // Whether white space handling leaves the text as it is
    bool ws_clean(std::string_view text, XsdWs ws) noexcept {
        if (ws == XsdWs::preserve) {
            return true;
        }
        char prev = ' ';
        for (char c : text) {
            if (c == '\t' || c == '\n' || c == '\r') {
                return false;
            }
            if (ws == XsdWs::collapse && c == ' ' && prev == ' ') {
                return false;   // at the front, or a second one
            }
            prev = c;
        }
        return ws != XsdWs::collapse || text.empty() || text.back() != ' ';
    }

    std::string xsd_white_space(std::string_view text, XsdWs ws) {
        if (ws == XsdWs::preserve) {
            return std::string(text);
        }
        std::string out;
        out.reserve(text.size());
        if (ws == XsdWs::replace) {
            for (char c : text) {
                out += is_space(c) ? ' ' : c;
            }
            return out;
        }
        bool pending = false;
        for (char c : text) {
            if (is_space(c)) {
                pending = !out.empty();
                continue;
            }
            if (pending) {
                out += ' ';
                pending = false;
            }
            out += c;
        }
        return out;
    }

    namespace {
        // `loose`: xsd_equality_key's (the string family one primitive, a
        // zero duration unsigned), else identity's key (XML Schema 1.0: the
        // same primitive)
        std::string key_of(const XsdValue& v, bool loose) {
            const XsdPrim prim = v.prim;
            std::string k(1, loose && string_family(prim) ? 'S' : char('a' + int(prim)));
            if (v.list) {
                k += 'L';
                for (auto& item : v.items) {
                    // rules-lint: ok two levels: a list's items are values of its item type, whose basic members the compiler holds to no list (xsd_compile.cpp, the list's item), so an item is never a list
                    std::string ik = key_of(item, loose);
                    k += std::to_string(ik.size());
                    k += ':';
                    k += ik;
                }
                return k;
            }
            switch (prim) {
                case XsdPrim::boolean: k += v.flag ? '1' : '0'; break;
                case XsdPrim::float_:
                case XsdPrim::double_: {
                    if (std::isnan(v.number)) {
                        k += "NaN";
                    } else {
                        double d = v.number == 0 ? 0.0 : v.number;
                        char buf[32];
                        auto r = std::to_chars(buf, buf + sizeof buf, d);
                        k.append(buf, r.ptr);
                    }
                    break;
                }
                case XsdPrim::duration: {
                    const XsdDuration& du = v.du;
                    bool zero = du.months == 0 && du.seconds == 0 && du.fraction.empty();
                    k += (du.negative && !(loose && zero) ? "-" : "+") + std::to_string(du.months) + "M" + std::to_string(du.seconds) + "." + du.fraction;
                    break;
                }
                case XsdPrim::date_time: case XsdPrim::time: case XsdPrim::date: case XsdPrim::g_year_month: case XsdPrim::g_year:
                case XsdPrim::g_month_day: case XsdPrim::g_day: case XsdPrim::g_month: {
                    const XsdDateTime& dt = v.dt;
                    Instant i = instant(prim, dt);
                    __int128 s = i.seconds;
                    bool neg = s < 0;
                    unsigned __int128 u = neg ? (unsigned __int128)(-s) : (unsigned __int128)s;
                    std::string digits_;
                    do {
                        digits_ += char('0' + int(u % 10));
                        u /= 10;
                    } while (u);
                    std::reverse(digits_.begin(), digits_.end());
                    k += dt.has_tz ? 'Z' : 'L';
                    k += neg ? "-" : "+";
                    k += digits_ + "." + i.fraction;
                    break;
                }
                case XsdPrim::qname:
                case XsdPrim::notation:
                    k += v.ns + "}" + v.local;
                    break;
                default:
                    k += v.text;
                    break;
            }
            return k;
        }
    }

    std::string XsdValue::key() const {
        return key_of(*this, false);
    }

    std::string xsd_equality_key(const XsdValue& v) {
        return key_of(v, true);
    }

    int xsd_compare(const XsdValue& a, const XsdValue& b) {
        if (a.list || b.list) {
            if (a.list != b.list || a.items.size() != b.items.size()) {
                return 2;
            }
            for (size_t i = 0; i < a.items.size(); ++i) {
                // rules-lint: ok two levels: a list's items are values of its item type, whose basic members the compiler holds to no list (xsd_compile.cpp, the list's item), so an item is never a list
                if (xsd_compare(a.items[i], b.items[i]) != 0) {
                    return 2;
                }
            }
            return 0;
        }
        XsdPrim pa = a.prim, pb = b.prim;
        if (pa != pb) {
            // anySimpleType values compare with the string family by their text
            if (string_family(pa) && string_family(pb)) {
                return a.text == b.text ? 0 : 2;
            }
            return 2;
        }
        switch (pa) {
            case XsdPrim::decimal: return compare_decimal(decimal_of(a.text), decimal_of(b.text));
            case XsdPrim::float_:
            case XsdPrim::double_:
                if (std::isnan(a.number) || std::isnan(b.number)) {
                    return std::isnan(a.number) && std::isnan(b.number) ? 0 : 2;
                }
                return a.number < b.number ? -1 : a.number > b.number ? 1 : 0;
            case XsdPrim::boolean: return a.flag == b.flag ? 0 : 2;
            case XsdPrim::duration: {
                if (a.du.negative == b.du.negative && a.du.months == b.du.months && a.du.seconds == b.du.seconds) {
                    int f = compare_fraction(a.du.fraction, b.du.fraction);
                    return a.du.negative ? -f : f;
                }
                return compare_durations(a.du, b.du);
            }
            case XsdPrim::date_time: case XsdPrim::time: case XsdPrim::date: case XsdPrim::g_year_month: case XsdPrim::g_year:
            case XsdPrim::g_month_day: case XsdPrim::g_day: case XsdPrim::g_month:
                return compare_dates(pa, a.dt, b.dt);
            case XsdPrim::qname:
            case XsdPrim::notation:
                return a.ns == b.ns && a.local == b.local ? 0 : 2;
            default:
                return a.text == b.text ? 0 : 2;
        }
    }

    std::string xsd_parse_primitive(XsdPrim prim, std::string_view s, const XsdContext& c, XsdValue& v) {
        v = XsdValue();
        v.prim = prim;
        switch (prim) {
            case XsdPrim::any_simple:
            case XsdPrim::string:
            case XsdPrim::any_uri:
                v.text.assign(s);
                v.length = xsd_char_count(s);
                return {};
            case XsdPrim::boolean:
                if (s == "true" || s == "1") {
                    v.flag = true;
                } else if (s == "false" || s == "0") {
                    v.flag = false;
                } else {
                    break;
                }
                return {};
            case XsdPrim::decimal: {
                Decimal d;
                if (!parse_decimal(s, d, false)) break;
                v.text = decimal_text(d);
                return {};
            }
            case XsdPrim::float_:
            case XsdPrim::double_:
                if (!parse_float(s, v.number, prim == XsdPrim::float_)) break;
                return {};
            case XsdPrim::duration:
                if (!parse_duration(s, v.du)) break;
                return {};
            case XsdPrim::date_time: case XsdPrim::time: case XsdPrim::date: case XsdPrim::g_year_month: case XsdPrim::g_year:
            case XsdPrim::g_month_day: case XsdPrim::g_day: case XsdPrim::g_month:
                if (!parse_date_kind(prim, s, v.dt)) break;
                return {};
            case XsdPrim::hex_binary:
                if (!parse_hex(s, v.text)) break;
                v.length = v.text.size();
                return {};
            case XsdPrim::base64_binary:
                if (!parse_base64(s, v.text)) break;
                v.length = v.text.size();
                return {};
            case XsdPrim::qname:
            case XsdPrim::notation: {
                if (!xsd_is_qname(s)) break;
                size_t colon = s.find(':');
                std::string prefix = colon == std::string_view::npos ? std::string() : std::string(s.substr(0, colon));
                v.local.assign(colon == std::string_view::npos ? s : s.substr(colon + 1));
                if (!c.lookup || !c.lookup(c.scope, prefix, v.ns)) {
                    if (!prefix.empty()) {
                        return quote(s) + ": the prefix '" + prefix + "' is bound to no namespace";
                    }
                    v.ns.clear();
                }
                v.text.assign(s);
                return {};
            }
        }
        return quote(s) + " is not a valid " + prim_name(prim);
    }

    namespace {
        // The value checked against the type's facets (after its variety's
        // checks): every derivation step's patterns, the enumeration by a
        // binary search among its keys, the lengths, the bounds, the digits
        std::string check_facets(const XsdSchema& s, int32_t type, std::string_view lexical, const XsdValue& v, const XsdContext& c) {
            const XsdType& t = s.types[size_t(type)];
            if (t.facets < 0) {
                return {};
            }
            const XsdFacets& f = s.facets[size_t(t.facets)];
            for (int32_t st = f.patterns; st >= 0; st = s.pattern_steps[size_t(st)].parent) {
                const XsdPatternStep& step = s.pattern_steps[size_t(st)];
                bool any = step.patterns.empty();
                for (int32_t p : step.patterns) {
                    if (c.work) *c.work += lexical.size() + 1;
                    if (c.match && c.match(c.patterns, p, lexical)) {
                        any = true;
                        break;
                    }
                }
                if (!any) {
                    return quote(lexical) + " does not match the pattern of " + xsd_type_name(s, type);
                }
            }
            if (f.enumeration >= 0) {
                const XsdEnumeration& en = s.enumerations[size_t(f.enumeration)];
                if (c.work) *c.work += uint64_t(std::bit_width(en.keys.size())) + 1;
                if (!std::binary_search(en.keys.begin(), en.keys.end(), xsd_equality_key(v))) {
                    std::string list;
                    for (size_t k = 0; k < en.texts.size() && k < 8; ++k) {
                        list += (k ? ", " : "") + quote(en.texts[k]);
                    }
                    if (en.texts.size() > 8) list += ", ...";
                    return quote(lexical) + " is none of the values of " + xsd_type_name(s, type) + " (" + list + ")";
                }
            }
            bool lengths = t.variety == XsdVariety::list || (t.prim != XsdPrim::qname && t.prim != XsdPrim::notation);
            if (lengths) {
                uint64_t n = t.variety == XsdVariety::list ? v.items.size() : v.length;
                if (f.length && n != *f.length) return quote(lexical) + " has length " + std::to_string(n) + ", not " + std::to_string(*f.length);
                if (f.min_length && n < *f.min_length) return quote(lexical) + " has length " + std::to_string(n) + ", under " + std::to_string(*f.min_length);
                if (f.max_length && n > *f.max_length) return quote(lexical) + " has length " + std::to_string(n) + ", over " + std::to_string(*f.max_length);
            }
            auto bound = [&](int k) -> const XsdBound* {
                return f.bounds[k] >= 0 ? &s.bounds[size_t(f.bounds[k])] : nullptr;
            };
            if (auto b = bound(0)) {
                int r = xsd_compare(v, b->value);
                if (r != 0 && r != 1) return quote(lexical) + " is under the minimum " + quote(b->text) + " (inclusive)";
            }
            if (auto b = bound(1); b && xsd_compare(v, b->value) != 1) return quote(lexical) + " is not over the exclusive minimum " + quote(b->text);
            if (auto b = bound(2)) {
                int r = xsd_compare(v, b->value);
                if (r != 0 && r != -1) return quote(lexical) + " is over the maximum " + quote(b->text) + " (inclusive)";
            }
            if (auto b = bound(3); b && xsd_compare(v, b->value) != -1) return quote(lexical) + " is not under the exclusive maximum " + quote(b->text);
            if ((f.total_digits || f.fraction_digits) && v.prim == XsdPrim::decimal) {
                Decimal d = decimal_of(v.text);
                uint64_t total = std::max<uint64_t>(1, d.whole.size() + d.frac.size());
                if (f.total_digits && total > *f.total_digits) return quote(lexical) + " has " + std::to_string(total) + " digits, over totalDigits " + std::to_string(*f.total_digits);
                if (f.fraction_digits && d.frac.size() > *f.fraction_digits) {
                    return quote(lexical) + " has " + std::to_string(d.frac.size()) + " fraction digits, over fractionDigits " + std::to_string(*f.fraction_digits);
                }
            }
            return {};
        }
    }

    int32_t xsd_own_facets(XsdSchema& s, int32_t type) {
        XsdType& t = s.types[size_t(type)];
        XsdFacets f = t.facets >= 0 ? s.facets[size_t(t.facets)] : XsdFacets();
        s.facets.push_back(f);
        t.facets = int32_t(s.facets.size() - 1);
        return t.facets;
    }

    std::string xsd_validate(const XsdSchema& s, int32_t type, std::string_view text, const XsdContext& c, XsdValue& out) {
        const XsdType& t = s.types[size_t(type)];
        if (!t.simple) {
            out = XsdValue();
            return "a complex type where a simple one is wanted";
        }
        // the white space handled: a copy only where it changes the text
        std::string normalized;
        std::string_view lexical = text;
        if (!ws_clean(text, t.ws)) {
            normalized = xsd_white_space(text, t.ws);
            lexical = normalized;
        }
        switch (t.variety) {
            case XsdVariety::atomic: {
                if (auto e = xsd_parse_primitive(t.prim, lexical, c, out); !e.empty()) {
                    return e;
                }
                switch (t.lexical) {
                    case XsdLexical::none: break;
                    case XsdLexical::integer:
                        if (lexical.find('.') != std::string_view::npos) return quote(lexical) + " is not a valid " + xsd_type_name(s, type) + " (an integer)";
                        break;
                    case XsdLexical::language:
                        if (!is_language(lexical)) return quote(lexical) + " is not a valid xs:language";
                        break;
                    case XsdLexical::nmtoken:
                        if (!name_like(lexical, false, true)) return quote(lexical) + " is not a valid xs:NMTOKEN";
                        break;
                    case XsdLexical::name:
                        if (!name_like(lexical, true, true)) return quote(lexical) + " is not a valid xs:Name";
                        break;
                    case XsdLexical::ncname:
                        if (!xsd_is_ncname(lexical)) return quote(lexical) + " is not a valid xs:NCName";
                        break;
                }
                if (t.prim == XsdPrim::notation && !s.notations.count(XsdName{out.ns, out.local}.key())) {
                    return quote(lexical) + " names no notation of the schema";
                }
                break;
            }
            case XsdVariety::list: {
                out = XsdValue();
                out.list = true;
                const XsdType& item = s.types[size_t(t.item)];
                out.prim = item.prim;
                size_t i = 0;
                while (i < lexical.size()) {
                    size_t e = lexical.find(' ', i);
                    if (e == std::string_view::npos) e = lexical.size();
                    XsdValue iv;
                    // rules-lint: ok at most MaxUnionDepth (32) unions, a list, 32 unions again and the atomic type: the compiler bounds unions inside unions and holds a list's item to no list among its basic members (xsd_compile.cpp); EncodingRecursionRows.XsdUnionsAndListsAtTheirDepthOnASmallStack
                    if (auto err = xsd_validate(s, t.item, lexical.substr(i, e - i), c, iv); !err.empty()) {
                        return "an item of the list: " + err;
                    }
                    out.items.push_back(std::move(iv));
                    i = e + 1;
                }
                out.length = out.items.size();
                break;
            }
            case XsdVariety::union_: {
                // the members flattened at compile: a member union of no
                // facets of its own opened into its members, each type
                // once, in the order they are tried; what a value costs is
                // held at compile (xsd_compile.cpp, the unions' cost)
                bool ok = false;
                for (int32_t m : s.unions[size_t(t.flat)]) {
                    if (c.work) ++*c.work;
                    XsdValue mv;
                    // rules-lint: ok at most MaxUnionDepth (32) unions, a list, 32 unions again and the atomic type: the compiler bounds unions inside unions and holds a list's item to no list among its basic members (xsd_compile.cpp); EncodingRecursionRows.XsdUnionsAndListsAtTheirDepthOnASmallStack
                    if (xsd_validate(s, m, text, c, mv).empty()) {
                        out = std::move(mv);
                        ok = true;
                        break;
                    }
                }
                if (!ok) {
                    return quote(lexical) + " is valid for no member of " + xsd_type_name(s, type);
                }
                break;
            }
        }
        // the facets: the type's own and those it kept of its bases (a
        // restriction's entry starts as its base's; patterns are kept per
        // step)
        return check_facets(s, type, lexical, out, c);
    }

    uint32_t xsd_facets_of(XsdPrim prim, XsdVariety variety) {
        uint32_t lengths = FacetLength | FacetMinLength | FacetMaxLength;
        uint32_t bounds = FacetMinInclusive | FacetMinExclusive | FacetMaxInclusive | FacetMaxExclusive;
        if (variety == XsdVariety::list) {
            return lengths | FacetWhiteSpace;
        }
        if (variety == XsdVariety::union_) {
            return 0;
        }
        switch (prim) {
            case XsdPrim::string: case XsdPrim::any_uri: case XsdPrim::hex_binary: case XsdPrim::base64_binary:
            case XsdPrim::qname: case XsdPrim::notation:
                return lengths | FacetWhiteSpace;
            case XsdPrim::boolean:
                return FacetWhiteSpace;
            case XsdPrim::decimal:
                return bounds | FacetTotalDigits | FacetFractionDigits | FacetWhiteSpace;
            case XsdPrim::any_simple:
                return 0;
            default:
                return bounds | FacetWhiteSpace;
        }
    }

    std::string xsd_type_name(const XsdSchema& s, int32_t type) {
        if (type < 0 || size_t(type) >= s.types.size()) {
            return "(none)";
        }
        const XsdType& t = s.types[size_t(type)];
        if (t.name.local.empty()) {
            return "(anonymous)";
        }
        if (t.builtin) {
            return "xs:" + t.name.local.str();
        }
        return t.name.key();
    }

    // ---- the built-in types

    void xsd_add_builtins(XsdSchema& s) {
        const string xs(XsNamespace);   // one string the builtins' names share
        auto add = [&](const char* name, bool simple, int32_t base) {
            XsdType t;
            t.name = XsdName{xs, name};
            t.simple = simple;
            t.builtin = true;
            t.base = base;
            t.resolved = true;
            s.types.push_back(std::move(t));
            int32_t id = int32_t(s.types.size() - 1);
            s.global_types[s.types.back().name.key()] = id;
            s.builtin_ids.push_back(id);
            return id;
        };
        // anyType: mixed, any element (lax), any attribute (lax)
        int32_t any = add("anyType", false, -1);
        s.any_type = any;
        s.types[size_t(any)].base = any;
        s.types[size_t(any)].content = XsdContent::mixed;
        {
            XsdWildcard w;
            w.process = XsdWildcard::Process::lax;
            s.wildcards.push_back(w);
            XsdParticle p;
            p.kind = XsdParticle::Kind::any;
            p.min = 0;
            p.max = XsdUnbounded;
            p.wildcard = int32_t(s.wildcards.size() - 1);
            s.particles.push_back(p);
            XsdParticle seq;
            seq.kind = XsdParticle::Kind::sequence;
            seq.children.push_back(int32_t(s.particles.size() - 1));
            s.particles.push_back(seq);
            s.types[size_t(any)].particle = int32_t(s.particles.size() - 1);
            s.types[size_t(any)].attribute_wildcard = int32_t(s.wildcards.size() - 1);
        }
        int32_t simple = add("anySimpleType", true, any);
        s.any_simple_type = simple;
        auto prim = [&](const char* name, XsdPrim p) {
            int32_t id = add(name, true, simple);
            XsdType& t = s.types[size_t(id)];
            t.prim = p;
            t.ws = p == XsdPrim::string ? XsdWs::preserve : XsdWs::collapse;
            if (p != XsdPrim::string) t.fixed |= FacetWhiteSpace;
            return id;
        };
        auto derive = [&](const char* name, int32_t base) {
            XsdType copy = s.types[size_t(base)];
            int32_t id = add(name, true, base);
            XsdType& t = s.types[size_t(id)];
            t.prim = copy.prim;
            t.variety = copy.variety;
            t.facets = copy.facets;   // shared until the type adds its own
            t.ws = copy.ws;
            t.fixed = copy.fixed;
            t.lexical = copy.lexical;
            t.special = copy.special;
            t.item = copy.item;
            return id;
        };
        auto bound = [&](int32_t id, const char* lo, const char* hi) {
            int32_t fi = xsd_own_facets(s, id);
            XsdContext none;
            if (lo) {
                XsdBound b;
                xsd_parse_primitive(XsdPrim::decimal, lo, none, b.value);
                b.text = lo;
                s.bounds.push_back(std::move(b));
                s.facets[size_t(fi)].bounds[0] = int32_t(s.bounds.size() - 1);
            }
            if (hi) {
                XsdBound b;
                xsd_parse_primitive(XsdPrim::decimal, hi, none, b.value);
                b.text = hi;
                s.bounds.push_back(std::move(b));
                s.facets[size_t(fi)].bounds[2] = int32_t(s.bounds.size() - 1);
            }
        };
        auto list_of = [&](const char* name, int32_t item) {
            int32_t id = add(name, true, simple);
            XsdType& t = s.types[size_t(id)];
            t.variety = XsdVariety::list;
            t.item = item;
            t.prim = s.types[size_t(item)].prim;
            t.special = s.types[size_t(item)].special;
            t.ws = XsdWs::collapse;
            t.fixed |= FacetWhiteSpace;
            t.derivation = DeriveList;
            s.facets[size_t(xsd_own_facets(s, id))].min_length = 1;
            return id;
        };

        int32_t string = prim("string", XsdPrim::string);
        prim("boolean", XsdPrim::boolean);
        int32_t decimal = prim("decimal", XsdPrim::decimal);
        prim("float", XsdPrim::float_);
        prim("double", XsdPrim::double_);
        prim("duration", XsdPrim::duration);
        prim("dateTime", XsdPrim::date_time);
        prim("time", XsdPrim::time);
        prim("date", XsdPrim::date);
        prim("gYearMonth", XsdPrim::g_year_month);
        prim("gYear", XsdPrim::g_year);
        prim("gMonthDay", XsdPrim::g_month_day);
        prim("gDay", XsdPrim::g_day);
        prim("gMonth", XsdPrim::g_month);
        prim("hexBinary", XsdPrim::hex_binary);
        prim("base64Binary", XsdPrim::base64_binary);
        prim("anyURI", XsdPrim::any_uri);
        prim("QName", XsdPrim::qname);
        prim("NOTATION", XsdPrim::notation);

        int32_t normalized = derive("normalizedString", string);
        s.types[size_t(normalized)].ws = XsdWs::replace;
        int32_t token = derive("token", normalized);
        s.types[size_t(token)].ws = XsdWs::collapse;
        int32_t language = derive("language", token);
        s.types[size_t(language)].lexical = XsdLexical::language;
        int32_t nmtoken = derive("NMTOKEN", token);
        s.types[size_t(nmtoken)].lexical = XsdLexical::nmtoken;
        list_of("NMTOKENS", nmtoken);
        int32_t name = derive("Name", token);
        s.types[size_t(name)].lexical = XsdLexical::name;
        int32_t ncname = derive("NCName", name);
        s.types[size_t(ncname)].lexical = XsdLexical::ncname;
        int32_t id = derive("ID", ncname);
        s.types[size_t(id)].special = XsdSpecial::id;
        int32_t idref = derive("IDREF", ncname);
        s.types[size_t(idref)].special = XsdSpecial::idref;
        list_of("IDREFS", idref);
        int32_t entity = derive("ENTITY", ncname);
        s.types[size_t(entity)].special = XsdSpecial::entity;
        list_of("ENTITIES", entity);

        int32_t integer = derive("integer", decimal);
        s.types[size_t(integer)].lexical = XsdLexical::integer;
        s.facets[size_t(xsd_own_facets(s, integer))].fraction_digits = 0;
        s.types[size_t(integer)].fixed |= FacetFractionDigits;
        int32_t npi = derive("nonPositiveInteger", integer);
        bound(npi, nullptr, "0");
        int32_t ni = derive("negativeInteger", npi);
        bound(ni, nullptr, "-1");
        int32_t lng = derive("long", integer);
        bound(lng, "-9223372036854775808", "9223372036854775807");
        int32_t in = derive("int", lng);
        bound(in, "-2147483648", "2147483647");
        int32_t sh = derive("short", in);
        bound(sh, "-32768", "32767");
        int32_t by = derive("byte", sh);
        bound(by, "-128", "127");
        int32_t nni = derive("nonNegativeInteger", integer);
        bound(nni, "0", nullptr);
        int32_t ul = derive("unsignedLong", nni);
        bound(ul, "0", "18446744073709551615");
        int32_t ui = derive("unsignedInt", ul);
        bound(ui, "0", "4294967295");
        int32_t us = derive("unsignedShort", ui);
        bound(us, "0", "65535");
        int32_t ub = derive("unsignedByte", us);
        bound(ub, "0", "255");
        int32_t pi = derive("positiveInteger", nni);
        bound(pi, "1", nullptr);
    }

    std::string XsdWildcard::describe() const {
        switch (kind) {
            case Kind::any: return "##any";
            case Kind::other: return "##other";
            case Kind::list: {
                std::string out;
                for (auto& n : namespaces) {
                    out += (out.empty() ? "" : " ") + (n.empty() ? std::string("##local") : n);
                }
                return out;
            }
        }
        return {};
    }
}
