//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <src/office/detail/sheet_text.h>

#include <sgcl/core/aliases.h>
#include <sgcl/time/date.h>
#include <src/core/detail/text_simd.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <system_error>

namespace sgcl::inline v1::office::detail {
    namespace {
        // Days from 1970-01-01 of a civil date (time's own calendar)
        int64_t days_of(int64_t y, unsigned m, unsigned d) noexcept {
            return time::detail::days_from_civil(y, m) + int64_t(d) - 1;
        }

        const int64_t Day1899_12_30 = days_of(1899, 12, 30);
        const int64_t Day1904_01_01 = days_of(1904, 1, 1);

        bool is_word(char c) noexcept {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || uint8_t(c) >= 0x80;
        }

        bool is_digit(char c) noexcept {
            return c >= '0' && c <= '9';
        }

        bool is_letter(char c) noexcept {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        }

        // A reference at f[at]: $?letters$?digits, not inside a word and not
        // a function's name; its parts' places
        struct Ref {
            bool abs_column = false;
            bool abs_row = false;
            uint32_t column = 0;
            uint32_t row = 0;
            size_t end = 0;
        };

        bool ref_at(std::string_view f, size_t at, Ref& r) noexcept {
            if (at > 0 && (is_word(f[at - 1]) || f[at - 1] == '$')) {
                return false;
            }
            size_t i = at;
            r.abs_column = i < f.size() && f[i] == '$';
            i += r.abs_column;
            size_t letters = i;
            while (i < f.size() && is_letter(f[i]) && i - letters < 4) {
                ++i;
            }
            if (i == letters || i - letters > 3) {
                return false;
            }
            uint32_t column = 0;
            for (size_t k = letters; k < i; ++k) {
                column = column * 26 + uint32_t((f[k] | 0x20) - 'a' + 1);
            }
            r.abs_row = i < f.size() && f[i] == '$';
            i += r.abs_row;
            size_t digits = i;
            uint64_t row = 0;
            while (i < f.size() && is_digit(f[i]) && i - digits < 8) {
                row = row * 10 + uint64_t(f[i] - '0');
                ++i;
            }
            if (i == digits || row == 0 || row > MaxRows || column > MaxColumns) {
                return false;
            }
            if (i < f.size() && (is_word(f[i]) || f[i] == '(' || f[i] == '!' || f[i] == '$')) {
                return false;
            }
            r.column = column - 1;
            r.row = uint32_t(row - 1);
            r.end = i;
            return true;
        }

        void put_ref_text(std::string& out, const Ref& r) {
            if (r.abs_column) {
                out += '$';
            }
            put_column(out, r.column);
            if (r.abs_row) {
                out += '$';
            }
            out += std::to_string(uint64_t(r.row) + 1);
        }

        // A string literal or a quoted name from f[at] (its quote) to after its end
        size_t quoted_end(std::string_view f, size_t at) noexcept {
            char q = f[at];
            size_t i = at + 1;
            while (i < f.size()) {
                if (f[i] == q) {
                    if (i + 1 < f.size() && f[i + 1] == q) {
                        i += 2;
                        continue;
                    }
                    return i + 1;
                }
                ++i;
            }
            return f.size();
        }

        void put_utf8(std::string& out, uint32_t cp) {
            if (cp < 0x80) {
                out += char(cp);
            } else if (cp < 0x800) {
                out += char(0xC0 | (cp >> 6));
                out += char(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                out += char(0xE0 | (cp >> 12));
                out += char(0x80 | ((cp >> 6) & 0x3F));
                out += char(0x80 | (cp & 0x3F));
            } else {
                out += char(0xF0 | (cp >> 18));
                out += char(0x80 | ((cp >> 12) & 0x3F));
                out += char(0x80 | ((cp >> 6) & 0x3F));
                out += char(0x80 | (cp & 0x3F));
            }
        }

        int hex_value(char c) noexcept {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        }

        // _xHHHH_ at s[i]: its code unit, or -1
        int32_t escape_at(std::string_view s, size_t i) noexcept {
            if (i + 7 > s.size() || s[i] != '_' || s[i + 1] != 'x' || s[i + 6] != '_') {
                return -1;
            }
            int32_t v = 0;
            for (size_t k = 2; k < 6; ++k) {
                int h = hex_value(s[i + k]);
                if (h < 0) {
                    return -1;
                }
                v = v * 16 + h;
            }
            return v;
        }

        // The UTF-8 sequence at s[i]: its length and code point, or 0 for invalid bytes
        size_t utf8_at(std::string_view s, size_t i, uint32_t& cp) noexcept {
            uint8_t c = uint8_t(s[i]);
            size_t len;
            if (c < 0x80) {
                cp = c;
                return 1;
            } else if (c >= 0xC2 && c <= 0xDF) {
                cp = c & 0x1F;
                len = 2;
            } else if (c >= 0xE0 && c <= 0xEF) {
                cp = c & 0x0F;
                len = 3;
            } else if (c >= 0xF0 && c <= 0xF4) {
                cp = c & 0x07;
                len = 4;
            } else {
                return 0;
            }
            if (i + len > s.size()) {
                return 0;
            }
            for (size_t k = 1; k < len; ++k) {
                uint8_t d = uint8_t(s[i + k]);
                if ((d & 0xC0) != 0x80) {
                    return 0;
                }
                cp = (cp << 6) | (d & 0x3F);
            }
            if ((len == 3 && (cp < 0x800 || (cp >= 0xD800 && cp < 0xE000))) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF))) {
                return 0;
            }
            return len;
        }
    }

    bool parse_column(std::string_view s, size_t& at, uint32_t& column) noexcept {
        size_t i = at;
        uint32_t c = 0;
        while (i < s.size() && is_letter(s[i])) {
            if (i - at >= 3) {
                return false;
            }
            c = c * 26 + uint32_t((s[i] | 0x20) - 'a' + 1);
            ++i;
        }
        if (i == at || c > MaxColumns) {
            return false;
        }
        column = c - 1;
        at = i;
        return true;
    }

    bool parse_ref(std::string_view s, uint32_t& row, uint32_t& column) noexcept {
        size_t i = 0;
        if (i < s.size() && s[i] == '$') {
            ++i;
        }
        if (!parse_column(s, i, column)) {
            return false;
        }
        if (i < s.size() && s[i] == '$') {
            ++i;
        }
        if (i == s.size() || s.size() - i > 7) {
            return false;
        }
        uint32_t r = 0;
        for (; i < s.size(); ++i) {
            if (!is_digit(s[i])) {
                return false;
            }
            r = r * 10 + uint32_t(s[i] - '0');
        }
        if (r == 0 || r > MaxRows) {
            return false;
        }
        row = r - 1;
        return true;
    }

    template<class Out>
    void put_column(Out& out, uint32_t column) {
        char buf[4];
        int n = 0;
        uint32_t c = column + 1;
        while (c) {
            uint32_t m = (c - 1) % 26;
            buf[n++] = char('A' + m);
            c = (c - 1) / 26;
        }
        while (n) {
            out += buf[--n];
        }
    }

    template<class Out>
    void put_ref(Out& out, uint32_t row, uint32_t column) {
        put_column(out, column);
        char buf[16];
        auto r = std::to_chars(buf, buf + sizeof(buf), uint64_t(row) + 1);
        out.append(buf, r.ptr);
    }

    std::string ref_text(uint32_t row, uint32_t column) {
        std::string s;
        put_ref(s, row, column);
        return s;
    }

    bool parse_number(std::string_view s, double& v) noexcept {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r')) {
            s.remove_prefix(1);
        }
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r')) {
            s.remove_suffix(1);
        }
        if (!s.empty() && s.front() == '+') {
            s.remove_prefix(1);
        }
        if (s.empty()) {
            return false;
        }
        auto r = std::from_chars(s.data(), s.data() + s.size(), v);
        if (r.ec == std::errc::result_out_of_range) {
            return false;
        }
        return r.ec == std::errc() && r.ptr == s.data() + s.size() && std::isfinite(v);
    }

    template<class Out>
    void put_number(Out& out, double v) {
        if (v == 0) {
            out += '0';
            return;
        }
        char buf[32];
        auto r = std::to_chars(buf, buf + sizeof(buf), v);
        out.append(buf, r.ptr);
    }

    bool serial_days(int64_t day, DateSystem system, int64_t ods_null_days, int64_t& days) noexcept {
        switch (system) {
            case DateSystem::excel1900:
                if (day < 0 || day == 60) {
                    return false;
                }
                days = day < 60 ? Day1899_12_30 + 1 + day : Day1899_12_30 + day;
                break;
            case DateSystem::excel1904:
                days = Day1904_01_01 + day;
                break;
            default:
                days = ods_null_days + day;
                break;
        }
        // 0001-01-01 to 9999-12-31: what the formats' dates are
        return days >= days_of(1, 1, 1) && days <= days_of(9999, 12, 31);
    }

    optional<time::datetime> serial_to_date(double serial, DateSystem system, int64_t ods_null_days) noexcept {
        if (!std::isfinite(serial) || serial < -1e7 || serial > 1e7) {
            return nullopt;
        }
        double whole = std::floor(serial);
        int64_t day = int64_t(whole);
        int64_t ms = int64_t(std::llround((serial - whole) * 86400000.0));
        if (ms >= 86400000) {
            ms -= 86400000;
            ++day;
        }
        int64_t days = 0;
        if (!serial_days(day, system, ods_null_days, days)) {
            return nullopt;
        }
        // a datetime holds nanoseconds from 1970: 1677-09-21 to 2262-04-11
        if (days <= -106751 || days >= 106751) {
            return nullopt;
        }
        return time::datetime::from_unix_milli(days * 86400000 + ms, time::zone::utc());
    }

    double date_to_serial(const time::datetime& d, DateSystem system) noexcept {
        int64_t days = days_of(d.year(), unsigned(d.month()), unsigned(d.day()));
        double fraction = (double(d.hour()) * 3600 + double(d.minute()) * 60 + double(d.second()) + double(d.nanosecond()) / 1e9) / 86400.0;
        double serial;
        switch (system) {
            case DateSystem::excel1900: {
                int64_t s = days - Day1899_12_30;
                if (s < 61) {
                    --s;   // before 1900-03-01: Excel's serials count its 29 February 1900
                }
                serial = double(s);
                break;
            }
            case DateSystem::excel1904:
                serial = double(days - Day1904_01_01);
                break;
            default:
                serial = double(days - Day1899_12_30);
                break;
        }
        return serial + fraction;
    }

    bool parse_iso_datetime(std::string_view s, int64_t& days, double& seconds) noexcept {
        auto num = [&](size_t at, size_t n, int64_t& v) noexcept {
            if (at + n > s.size()) {
                return false;
            }
            v = 0;
            for (size_t i = at; i < at + n; ++i) {
                if (!is_digit(s[i])) {
                    return false;
                }
                v = v * 10 + (s[i] - '0');
            }
            return true;
        };
        size_t i = 0;
        bool negative = !s.empty() && s[0] == '-';
        i += negative;
        size_t year_start = i;
        while (i < s.size() && is_digit(s[i])) {
            ++i;
        }
        if (i - year_start < 4 || i - year_start > 6) {
            return false;
        }
        int64_t y = 0, m = 0, d = 0;
        for (size_t k = year_start; k < i; ++k) {
            y = y * 10 + (s[k] - '0');
        }
        if (negative) {
            y = -y;
        }
        if (i >= s.size() || s[i] != '-' || !num(i + 1, 2, m) || i + 3 >= s.size() || s[i + 3] != '-' || !num(i + 4, 2, d)) {
            return false;
        }
        if (m < 1 || m > 12 || d < 1 || d > 31) {
            return false;
        }
        i += 6;
        days = days_of(y, unsigned(m), unsigned(d));
        seconds = 0;
        if (i < s.size() && (s[i] == 'T' || s[i] == ' ')) {
            int64_t h = 0, mi = 0, se = 0;
            if (!num(i + 1, 2, h) || i + 3 >= s.size() || s[i + 3] != ':' || !num(i + 4, 2, mi)) {
                return false;
            }
            i += 6;
            if (i < s.size() && s[i] == ':') {
                if (!num(i + 1, 2, se)) {
                    return false;
                }
                i += 3;
            }
            double frac = 0;
            if (i < s.size() && (s[i] == '.' || s[i] == ',')) {
                double scale = 0.1;
                ++i;
                while (i < s.size() && is_digit(s[i])) {
                    frac += (s[i] - '0') * scale;
                    scale /= 10;
                    ++i;
                }
            }
            if (h > 24 || mi > 59 || se > 60) {
                return false;
            }
            seconds = double(h * 3600 + mi * 60 + se) + frac;
        }
        // a zone, read and left: the formats' dates are wall clocks
        if (i < s.size() && s[i] == 'Z') {
            ++i;
        } else if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
            int64_t zh = 0, zm = 0;
            if (!num(i + 1, 2, zh)) {
                return false;
            }
            i += 3;
            if (i < s.size() && s[i] == ':') {
                ++i;
            }
            if (i < s.size()) {
                if (!num(i, 2, zm)) {
                    return false;
                }
                i += 2;
            }
        }
        return i == s.size();
    }

    bool parse_iso_duration(std::string_view s, double& seconds) noexcept {
        size_t i = 0;
        bool negative = i < s.size() && s[i] == '-';
        i += negative;
        if (i >= s.size() || s[i] != 'P') {
            return false;
        }
        ++i;
        bool time = false;
        bool any = false;
        double total = 0;
        while (i < s.size()) {
            if (s[i] == 'T') {
                if (time) {
                    return false;
                }
                time = true;
                ++i;
                continue;
            }
            size_t start = i;
            while (i < s.size() && (is_digit(s[i]) || s[i] == '.' || s[i] == ',')) {
                ++i;
            }
            if (i == start || i >= s.size() || i - start > 20) {
                return false;
            }
            double v = 0;
            std::string digits(s.substr(start, i - start));
            for (auto& c : digits) {
                if (c == ',') {
                    c = '.';
                }
            }
            if (!parse_number(digits, v)) {
                return false;
            }
            char unit = s[i++];
            if (!time) {
                if (unit == 'D') total += v * 86400;
                else if (unit == 'W') total += v * 7 * 86400;
                else return false;   // years and months have no fixed length
            } else {
                if (unit == 'H') total += v * 3600;
                else if (unit == 'M') total += v * 60;
                else if (unit == 'S') total += v;
                else return false;
            }
            any = true;
        }
        if (!any) {
            return false;
        }
        seconds = negative ? -total : total;
        return true;
    }

    // The run of plain bytes from `from` (printable ASCII but & < > " _):
    // sixteen bytes a compare (text_simd::find_if), or a byte at a time
    // under SGCL_OFFICE_SCALAR (the A/B of the pair: ab-pairs.md)
    size_t plain_run(std::string_view text, size_t from) noexcept {
        const char* p = text.data() + from;
        const char* end = text.data() + text.size();
        auto special = [](uint8_t c) noexcept {
            return c < 0x20 || c >= 0x7F || c == '&' || c == '<' || c == '>' || c == '"' || c == '_';
        };
#if !defined(SGCL_OFFICE_SCALAR)
        using sgcl::detail::text_simd::Bytes16;
        const char* stop = sgcl::detail::text_simd::find_if(
            p, end,
            [](Bytes16 b) noexcept {
                return b.below(0x20) | b.at_least(0x7F) | b.eq('&') | b.eq('<') | b.eq('>') | b.eq('"') | b.eq('_');
            },
            special);
#else
        const char* stop = p;
        while (stop != end && !special(uint8_t(*stop))) {
            ++stop;
        }
#endif
        return size_t(stop - p);
    }

    template<class Out>
    void put_xml(Out& out, std::string_view text, bool attr, bool ooxml) {
        size_t i = 0;
        while (i < text.size()) {
            if (size_t run = plain_run(text, i)) {
                out.append(text.data() + i, run);
                i += run;
                if (i == text.size()) {
                    break;
                }
            }
            uint8_t c = uint8_t(text[i]);
            if (c >= 0x80) {
                uint32_t cp;
                size_t n = utf8_at(text, i, cp);
                if (n == 0 || cp == 0xFFFE || cp == 0xFFFF) {
                    out += "\xEF\xBF\xBD";
                    i += n ? n : 1;
                    continue;
                }
                out.append(text.data() + i, n);
                i += n;
                continue;
            }
            switch (c) {
                case '&': out += "&amp;"; break;
                case '<': out += "&lt;"; break;
                case '>': out += "&gt;"; break;
                case '"':
                    if (attr) {
                        out += "&quot;";
                    } else {
                        out += '"';
                    }
                    break;
                case '\t':
                    out += attr ? "&#9;" : "\t";
                    break;
                case '\n':
                    out += attr ? "&#10;" : "\n";
                    break;
                case '\r':
                    out += "&#13;";
                    break;
                case '_':
                    if (ooxml && escape_at(text, i) >= 0) {
                        out += "_x005F_";
                    } else {
                        out += '_';
                    }
                    break;
                default:
                    if (c < 0x20) {
                        if (ooxml) {
                            char buf[8];
                            std::snprintf(buf, sizeof(buf), "_x%04X_", unsigned(c));
                            out += buf;
                        }
                    } else {
                        out += char(c);
                    }
                    break;
            }
            ++i;
        }
    }

    std::string decode_ooxml_escapes(std::string_view s) {
        if (s.find("_x") == std::string_view::npos) {
            return std::string(s);
        }
        std::string out;
        out.reserve(s.size());
        size_t i = 0;
        while (i < s.size()) {
            int32_t u = escape_at(s, i);
            if (u < 0) {
                out += s[i++];
                continue;
            }
            i += 7;
            uint32_t cp = uint32_t(u);
            if (cp >= 0xD800 && cp < 0xDC00) {
                int32_t low = escape_at(s, i);
                if (low >= 0xDC00 && low < 0xE000) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (uint32_t(low) - 0xDC00);
                    i += 7;
                } else {
                    cp = 0xFFFD;
                }
            } else if (cp >= 0xDC00 && cp < 0xE000) {
                cp = 0xFFFD;
            }
            put_utf8(out, cp);
        }
        return out;
    }

    bool needs_preserve(std::string_view s) noexcept {
        if (s.empty()) {
            return false;
        }
        auto space = [](char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
        return space(s.front()) || space(s.back()) || s.find_first_of("\t\n\r") != std::string_view::npos || s.find("  ") != std::string_view::npos;
    }

    std::string shift_formula(std::string_view f, int64_t rows, int64_t columns) {
        std::string out;
        out.reserve(f.size() + 8);
        size_t i = 0;
        while (i < f.size()) {
            char c = f[i];
            if (c == '"' || c == '\'') {
                size_t e = quoted_end(f, i);
                out.append(f.substr(i, e - i));
                i = e;
                continue;
            }
            Ref r;
            if ((c == '$' || is_letter(c)) && ref_at(f, i, r)) {
                int64_t row = int64_t(r.row) + (r.abs_row ? 0 : rows);
                int64_t column = int64_t(r.column) + (r.abs_column ? 0 : columns);
                if (row < 0 || row >= MaxRows || column < 0 || column >= MaxColumns) {
                    out += "#REF!";
                } else {
                    r.row = uint32_t(row);
                    r.column = uint32_t(column);
                    put_ref_text(out, r);
                }
                i = r.end;
                continue;
            }
            if (is_word(c)) {
                // a word whole (a name, a function, a number): no reference inside it
                size_t e = i;
                while (e < f.size() && is_word(f[e])) {
                    ++e;
                }
                out.append(f.substr(i, e - i));
                i = e;
                continue;
            }
            out += c;
            ++i;
        }
        return out;
    }

    namespace {
        // One part of an OpenFormula reference ("$Sheet1.$A$1", ".A1",
        // "'My sheet'.A1") as its A1 text ("Sheet1!$A$1", "A1", "'My sheet'!A1")
        void ods_ref_part(std::string_view p, std::string& out) {
            size_t dot = std::string_view::npos;
            for (size_t k = 0; k < p.size();) {
                if (p[k] == '\'') {
                    k = quoted_end(p, k);
                    continue;
                }
                if (p[k] == '.') {
                    dot = k;
                }
                ++k;
            }
            if (dot == std::string_view::npos) {
                out.append(p);
                return;
            }
            std::string_view sheet = p.substr(0, dot);
            if (!sheet.empty() && sheet[0] == '$') {
                sheet.remove_prefix(1);   // an absolute sheet: A1 text has no such mark
            }
            if (!sheet.empty()) {
                out.append(sheet);
                out += '!';
            }
            out.append(p.substr(dot + 1));
        }
    }

    std::string formula_from_ods(std::string_view f) {
        size_t start = 0;
        size_t colon_eq = f.find(":=");
        if (colon_eq != std::string_view::npos && colon_eq < 16 && f.substr(0, colon_eq).find_first_of("\"'([") == std::string_view::npos) {
            start = colon_eq + 2;
        } else if (!f.empty() && f[0] == '=') {
            start = 1;
        }
        std::string out;
        out.reserve(f.size());
        size_t i = start;
        while (i < f.size()) {
            char c = f[i];
            if (c == '"') {
                size_t e = quoted_end(f, i);
                out.append(f.substr(i, e - i));
                i = e;
                continue;
            }
            if (c == '[') {
                size_t e = i + 1;
                while (e < f.size() && f[e] != ']') {
                    if (f[e] == '\'') {
                        e = quoted_end(f, e);
                        continue;
                    }
                    ++e;
                }
                std::string_view inside = f.substr(i + 1, std::min(e, f.size()) - i - 1);
                // the parts of a range: split at ':' outside quotes
                size_t from = 0;
                size_t k = 0;
                while (k <= inside.size()) {
                    if (k < inside.size() && inside[k] == '\'') {
                        k = quoted_end(inside, k);
                        continue;
                    }
                    if (k == inside.size() || inside[k] == ':') {
                        if (from) {
                            out += ':';
                        }
                        ods_ref_part(inside.substr(from, k - from), out);
                        from = k + 1;
                    }
                    ++k;
                }
                i = std::min(e + 1, f.size());
                continue;
            }
            out += c == ';' ? ',' : c;
            ++i;
        }
        return out;
    }

    std::string formula_to_ods(std::string_view f) {
        if (!f.empty() && f[0] == '=') {
            f.remove_prefix(1);
        }
        std::string out = "of:=";
        out.reserve(f.size() + 16);
        size_t i = 0;
        while (i < f.size()) {
            char c = f[i];
            if (c == '"') {
                size_t e = quoted_end(f, i);
                out.append(f.substr(i, e - i));
                i = e;
                continue;
            }
            // a sheet's name before '!': quoted, or a word
            std::string sheet;
            size_t after = i;
            if (c == '\'') {
                size_t e = quoted_end(f, i);
                if (e < f.size() && f[e] == '!') {
                    sheet = std::string(f.substr(i, e - i));
                    after = e + 1;
                }
            } else if (is_word(c) && (i == 0 || !is_word(f[i - 1]))) {
                size_t e = i;
                while (e < f.size() && is_word(f[e])) {
                    ++e;
                }
                if (e < f.size() && f[e] == '!') {
                    sheet = std::string(f.substr(i, e - i));
                    after = e + 1;
                }
            }
            Ref a;
            if (after < f.size() && (f[after] == '$' || is_letter(f[after])) && ref_at(f, after, a)) {
                out += '[';
                if (!sheet.empty()) {
                    out += '$';
                    out += sheet;
                }
                out += '.';
                put_ref_text(out, a);
                size_t e = a.end;
                Ref b;
                if (e + 1 < f.size() && f[e] == ':' && ref_at(f, e + 1, b)) {
                    out += ":.";
                    put_ref_text(out, b);
                    e = b.end;
                }
                out += ']';
                i = e;
                continue;
            }
            if (!sheet.empty()) {
                out += sheet;
                out += '!';
                i = after;
                continue;
            }
            if (is_word(c)) {
                size_t e = i;
                while (e < f.size() && is_word(f[e])) {
                    ++e;
                }
                out.append(f.substr(i, e - i));
                i = e;
                continue;
            }
            out += c == ',' ? ';' : c;
            ++i;
        }
        return out;
    }

    std::string quoted_sheet(std::string_view name) {
        bool plain = !name.empty() && (is_letter(name[0]) || name[0] == '_');
        for (char c : name) {
            if (!(is_letter(c) || is_digit(c) || c == '_' || c == '.')) {
                plain = false;
            }
        }
        Ref r;
        if (plain && ref_at(name, 0, r) && r.end == name.size()) {
            plain = false;   // "AB12" would read as a cell
        }
        if (plain) {
            return std::string(name);
        }
        std::string out = "'";
        for (char c : name) {
            if (c == '\'') {
                out += '\'';
            }
            out += c;
        }
        out += '\'';
        return out;
    }

    // The writers' two outputs (sheet_text.h): a call's own text and a
    // writer's counted one
    template void put_column(std::string& out, uint32_t column);
    template void put_column(sgcl::detail::CountedString& out, uint32_t column);
    template void put_ref(std::string& out, uint32_t row, uint32_t column);
    template void put_ref(sgcl::detail::CountedString& out, uint32_t row, uint32_t column);
    template void put_number(std::string& out, double v);
    template void put_number(sgcl::detail::CountedString& out, double v);
    template void put_xml(std::string& out, std::string_view text, bool attr, bool ooxml);
    template void put_xml(sgcl::detail::CountedString& out, std::string_view text, bool attr, bool ooxml);
}
