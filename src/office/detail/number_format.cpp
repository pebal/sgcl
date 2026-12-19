//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <src/office/detail/number_format.h>

#include <sgcl/core/detail/checked.h>
#include <sgcl/time/date.h>
#include <src/office/detail/sheet_text.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace sgcl::inline v1::office::detail {
    namespace {
        struct Builtin {
            uint32_t id;
            const char* code;
        };

        // ECMA-376 Part 1, 18.8.30: the built-in formats of every locale
        // (5-8, 23-36 and 50-81 are a locale's own and have no code here)
        constexpr Builtin Builtins[] = {
            {0, "General"}, {1, "0"}, {2, "0.00"}, {3, "#,##0"}, {4, "#,##0.00"}, {9, "0%"}, {10, "0.00%"},
            {11, "0.00E+00"}, {12, "# ?/?"}, {13, "# ?\?/?\?"}, {14, "mm-dd-yy"}, {15, "d-mmm-yy"}, {16, "d-mmm"},
            {17, "mmm-yy"}, {18, "h:mm AM/PM"}, {19, "h:mm:ss AM/PM"}, {20, "h:mm"}, {21, "h:mm:ss"},
            {22, "m/d/yy h:mm"}, {37, "#,##0 ;(#,##0)"}, {38, "#,##0 ;[Red](#,##0)"}, {39, "#,##0.00;(#,##0.00)"},
            {40, "#,##0.00;[Red](#,##0.00)"}, {45, "mm:ss"}, {46, "[h]:mm:ss"}, {47, "mmss.0"}, {48, "##0.0E+0"},
            {49, "@"},
        };

        char lower(char c) noexcept {
            return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
        }

        bool iequal(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                if (lower(a[i]) != lower(b[i])) {
                    return false;
                }
            }
            return true;
        }

        // The sections of a code, split at ';' outside quotes, escapes and brackets
        std::vector<std::string_view> sections_of(std::string_view code) {
            std::vector<std::string_view> out;
            size_t start = 0;
            for (size_t i = 0; i < code.size(); ++i) {
                char c = code[i];
                if (c == '"') {
                    size_t e = code.find('"', i + 1);
                    i = e == std::string_view::npos ? code.size() : e;
                } else if (c == '\\' || c == '_' || c == '*') {
                    ++i;
                } else if (c == '[') {
                    size_t e = code.find(']', i + 1);
                    i = e == std::string_view::npos ? code.size() : e;
                } else if (c == ';') {
                    out.push_back(code.substr(start, i - start));
                    start = i + 1;
                }
            }
            out.push_back(code.substr(start));
            return out;
        }

        enum class Tok : uint8_t {
            literal, zero, hash, question, point, comma, percent, exponent, slash, at,
            year, month, minute, day, hour, second, ampm, elapsed_hours, elapsed_minutes, elapsed_seconds, fraction_seconds, general
        };

        struct Token {
            Tok kind;
            uint8_t count = 1;       // a date token's letters, an exponent's sign (1: '+'), a fraction of seconds' digits
            std::string text;        // a literal's
        };

        bool is_digit_tok(Tok t) noexcept {
            return t == Tok::zero || t == Tok::hash || t == Tok::question;
        }

        bool is_time_tok(Tok t) noexcept {
            return t == Tok::year || t == Tok::month || t == Tok::minute || t == Tok::day || t == Tok::hour || t == Tok::second
                || t == Tok::ampm || t == Tok::elapsed_hours || t == Tok::elapsed_minutes || t == Tok::elapsed_seconds;
        }

        // The tokens of a section; false for one it cannot read
        bool tokens_of(std::string_view s, std::vector<Token>& out) {
            auto literal = [&](std::string_view t) {
                if (!out.empty() && out.back().kind == Tok::literal) {
                    out.back().text.append(t);
                } else {
                    out.push_back({Tok::literal, 1, std::string(t)});
                }
            };
            if (iequal(s, "General")) {
                out.push_back({Tok::general});
                return true;
            }
            size_t i = 0;
            while (i < s.size()) {
                char c = s[i];
                char l = lower(c);
                if (c == '"') {
                    size_t e = s.find('"', i + 1);
                    if (e == std::string_view::npos) {
                        return false;
                    }
                    literal(s.substr(i + 1, e - i - 1));
                    i = e + 1;
                } else if (c == '\\') {
                    if (i + 1 < s.size()) {
                        literal(s.substr(i + 1, 1));
                    }
                    i += 2;
                } else if (c == '_') {
                    literal(" ");
                    i += 2;
                } else if (c == '*') {
                    i += 2;
                } else if (c == '[') {
                    size_t e = s.find(']', i + 1);
                    if (e == std::string_view::npos) {
                        return false;
                    }
                    std::string_view in = s.substr(i + 1, e - i - 1);
                    if (!in.empty() && in[0] == '$') {
                        size_t dash = in.find('-');
                        literal(in.substr(1, dash == std::string_view::npos ? std::string_view::npos : dash - 1));
                    } else if (!in.empty() && (lower(in[0]) == 'h' || lower(in[0]) == 'm' || lower(in[0]) == 's')) {
                        bool same = true;
                        for (char k : in) {
                            same = same && lower(k) == lower(in[0]);
                        }
                        if (same) {
                            Tok t = lower(in[0]) == 'h' ? Tok::elapsed_hours : lower(in[0]) == 'm' ? Tok::elapsed_minutes : Tok::elapsed_seconds;
                            out.push_back({t, uint8_t(std::min<size_t>(in.size(), 9))});
                        }
                    }
                    i = e + 1;
                } else if (c == '0' || c == '#' || c == '?') {
                    out.push_back({c == '0' ? Tok::zero : c == '#' ? Tok::hash : Tok::question});
                    ++i;
                } else if (c == '.') {
                    // seconds' fraction: ".0", ".00" after a second
                    Tok prev = Tok::literal;
                    for (size_t k = out.size(); k-- > 0;) {
                        if (out[k].kind != Tok::literal) {
                            prev = out[k].kind;
                            break;
                        }
                    }
                    if ((prev == Tok::second || prev == Tok::elapsed_seconds) && i + 1 < s.size() && s[i + 1] == '0') {
                        size_t e = i + 1;
                        while (e < s.size() && s[e] == '0') {
                            ++e;
                        }
                        out.push_back({Tok::fraction_seconds, uint8_t(std::min<size_t>(e - i - 1, 3))});
                        i = e;
                    } else {
                        out.push_back({Tok::point});
                        ++i;
                    }
                } else if (c == ',') {
                    out.push_back({Tok::comma});
                    ++i;
                } else if (c == '%') {
                    out.push_back({Tok::percent});
                    ++i;
                } else if (l == 'e' && i + 1 < s.size() && (s[i + 1] == '+' || s[i + 1] == '-')) {
                    out.push_back({Tok::exponent, uint8_t(s[i + 1] == '+')});
                    i += 2;
                } else if (c == '/') {
                    out.push_back({Tok::slash});
                    ++i;
                } else if (c == '@') {
                    out.push_back({Tok::at});
                    ++i;
                } else if (l == 'a' && (iequal(s.substr(i, 5), "am/pm") || iequal(s.substr(i, 3), "a/p"))) {
                    bool full = iequal(s.substr(i, 5), "am/pm");
                    out.push_back({Tok::ampm, uint8_t(full ? 2 : 1)});
                    i += full ? 5 : 3;
                } else if (l == 'y' || l == 'm' || l == 'd' || l == 'h' || l == 's') {
                    size_t e = i;
                    while (e < s.size() && lower(s[e]) == l) {
                        ++e;
                    }
                    uint8_t n = uint8_t(std::min<size_t>(e - i, 9));
                    Tok t = l == 'y' ? Tok::year : l == 'm' ? Tok::month : l == 'd' ? Tok::day : l == 'h' ? Tok::hour : Tok::second;
                    out.push_back({t, n});
                    i = e;
                } else {
                    literal(s.substr(i, 1));
                    ++i;
                }
            }
            // m or mm after an hour or before a second is minutes
            for (size_t k = 0; k < out.size(); ++k) {
                if (out[k].kind != Tok::month || out[k].count > 2) {
                    continue;
                }
                bool minutes = false;
                for (size_t j = k; j-- > 0;) {
                    if (is_time_tok(out[j].kind)) {
                        minutes = out[j].kind == Tok::hour || out[j].kind == Tok::elapsed_hours;
                        break;
                    }
                }
                for (size_t j = k + 1; !minutes && j < out.size(); ++j) {
                    if (is_time_tok(out[j].kind)) {
                        minutes = out[j].kind == Tok::second || out[j].kind == Tok::elapsed_seconds;
                        break;
                    }
                }
                if (minutes) {
                    out[k].kind = Tok::minute;
                }
            }
            return true;
        }

        bool has_time_tokens(const std::vector<Token>& t) noexcept {
            for (auto& k : t) {
                if (is_time_tok(k.kind)) {
                    return true;
                }
            }
            return false;
        }

        const char* const Months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
        const char* const Days[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

        void put_padded(std::string& out, int64_t v, int width) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%0*lld", width, (long long)v);
            out += buf;
        }

        bool format_date(double v, const std::vector<Token>& toks, DateSystem system, int64_t ods_null_days, std::string& out) {
            int fraction_digits = 0;
            for (auto& t : toks) {
                if (t.kind == Tok::fraction_seconds) {
                    fraction_digits = t.count;
                }
            }
            int64_t unit = fraction_digits == 0 ? 1000 : fraction_digits == 1 ? 100 : fraction_digits == 2 ? 10 : 1;
            double ms_total = v * 86400000.0;
            if (!std::isfinite(ms_total) || std::fabs(ms_total) > 9e17) {
                return false;
            }
            int64_t ms = int64_t(std::llround(ms_total / double(unit))) * unit;
            int64_t day = ms >= 0 ? ms / 86400000 : -((-ms + 86399999) / 86400000);
            int64_t in_day = ms - day * 86400000;
            int64_t y = 0;
            unsigned mo = 1, d = 1;
            int weekday = 0;
            if (system == DateSystem::excel1900 && day == 60) {
                y = 1900;
                mo = 2;
                d = 29;
                weekday = 3;   // Excel's 29 February 1900: serial 1 a Sunday, so a Wednesday
            } else if (system == DateSystem::excel1900 && day == 0) {
                y = 1900;
                mo = 1;
                d = 0;         // Excel shows serial 0 as 1900-01-00
                weekday = 6;
            } else {
                int64_t days = 0;
                if (!serial_days(day, system, ods_null_days, days)) {
                    bool date_part = false;
                    for (auto& t : toks) {
                        date_part = date_part || t.kind == Tok::year || t.kind == Tok::month || t.kind == Tok::day;
                    }
                    if (date_part) {
                        return false;
                    }
                } else {
                    auto civil = time::detail::civil_from_days(int32_t(days));
                    y = civil.year;
                    mo = civil.month;
                    d = civil.day;
                    weekday = int(((days + 4) % 7 + 7) % 7);   // 1970-01-01 was a Thursday; Sunday 0
                    if (system == DateSystem::excel1900 && day < 61) {
                        weekday = int((day + 6) % 7);   // Excel's weekdays before its 29 February: serial 1 a Sunday
                    }
                }
            }
            int64_t hour = in_day / 3600000;
            int64_t minute = in_day / 60000 % 60;
            int64_t second = in_day / 1000 % 60;
            int64_t millis = in_day % 1000;
            bool twelve = false;
            for (auto& t : toks) {
                twelve = twelve || t.kind == Tok::ampm;
            }
            for (auto& t : toks) {
                switch (t.kind) {
                    case Tok::literal: out += t.text; break;
                    case Tok::year:
                        if (t.count <= 2) {
                            put_padded(out, ((y % 100) + 100) % 100, 2);
                        } else {
                            put_padded(out, y, 4);
                        }
                        break;
                    case Tok::month:
                        if (t.count <= 2) {
                            put_padded(out, mo, t.count);
                        } else if (t.count == 3) {
                            out.append(Months[mo - 1], 3);
                        } else if (t.count == 4) {
                            out += Months[mo - 1];
                        } else {
                            out += Months[mo - 1][0];
                        }
                        break;
                    case Tok::day:
                        if (t.count <= 2) {
                            put_padded(out, d, t.count);
                        } else if (t.count == 3) {
                            out.append(Days[weekday], 3);
                        } else {
                            out += Days[weekday];
                        }
                        break;
                    case Tok::hour: {
                        int64_t h = hour;
                        if (twelve) {
                            h = h % 12 == 0 ? 12 : h % 12;
                        }
                        put_padded(out, h, std::min<int>(t.count, 2));
                        break;
                    }
                    case Tok::minute: put_padded(out, minute, std::min<int>(t.count, 2)); break;
                    case Tok::second: put_padded(out, second, std::min<int>(t.count, 2)); break;
                    case Tok::ampm:
                        if (t.count == 2) {
                            out += hour < 12 ? "AM" : "PM";
                        } else {
                            out += hour < 12 ? "A" : "P";
                        }
                        break;
                    case Tok::elapsed_hours: put_padded(out, ms / 3600000, t.count); break;
                    case Tok::elapsed_minutes: put_padded(out, ms / 60000, t.count); break;
                    case Tok::elapsed_seconds: put_padded(out, ms / 1000, t.count); break;
                    case Tok::fraction_seconds: {
                        out += '.';
                        int64_t f = millis / unit;
                        put_padded(out, f, t.count);
                        break;
                    }
                    case Tok::zero:
                        out += '0';
                        break;
                    case Tok::slash: out += '/'; break;     // in a date a separator, not a fraction's
                    case Tok::point: out += '.'; break;
                    case Tok::comma: out += ','; break;
                    case Tok::percent: out += '%'; break;
                    default:
                        break;
                }
            }
            return true;
        }

        // The best fraction of x (0 <= x < 1) with a denominator up to max_q
        // (1 to 10^18 - 1): the nearest, a larger denominator taken only when
        // it is nearer by more than 1e-12. The nearest fractions are among
        // the convergents of x's continued fraction (h/k, each next one
        // a·h + h' over a·k + k') and the semiconvergent below the first
        // convergent past max_q, so those alone are weighed: O(log max_q)
        // steps whatever the denominator's digits (every denominator up to
        // max_q was tried before, 10^18 steps for 18 digits; a scratch
        // comparison found the same fractions as that search for
        // denominators of 1 to 4 digits over 820 000 values and of 6 digits
        // over 1 500). Every
        // h and k is at most max_q (h <= k as x < 1): no sum or product
        // overflows
        void best_fraction(double x, int64_t max_q, int64_t& p, int64_t& q) {
            p = 0;
            q = 1;
            double best = x;
            auto take = [&](int64_t h, int64_t k) {
                double err = std::fabs(x - double(h) / double(k));
                if (err < best - 1e-12) {
                    best = err;
                    p = h;
                    q = k;
                }
            };
            int64_t h0 = 1, k0 = 0;   // the convergent before the last (1/0 to start)
            int64_t h1 = 0, k1 = 1;   // the last (x's integer part, 0)
            double r = x;
            for (int step = 0; step < 128; ++step) {   // k grows at least as Fibonacci's numbers: < 90 steps to 10^18
                double frac = r - std::floor(r);
                if (!(frac > 0)) {
                    break;   // x's fraction ends here
                }
                r = 1 / frac;
                if (!std::isfinite(r)) {
                    break;
                }
                double a = std::floor(r);
                int64_t most = (max_q - k0) / k1;   // the largest a whose convergent's k fits max_q
                if (a > double(most)) {
                    if (most > 0) {
                        take(h0 + most * h1, k0 + most * k1);
                    }
                    break;
                }
                int64_t ai = int64_t(a);
                int64_t h2 = ai * h1 + h0, k2 = ai * k1 + k0;
                h0 = h1;
                k0 = k1;
                h1 = h2;
                k1 = k2;
                take(h1, k1);
            }
        }

        std::string grouped(const std::string& digits) {
            std::string out;
            size_t n = digits.size();
            for (size_t i = 0; i < n; ++i) {
                out += digits[i];
                size_t left = n - i - 1;
                if (left && left % 3 == 0) {
                    out += ',';
                }
            }
            return out;
        }

        bool format_plain_number(double v, const std::vector<Token>& toks, bool sign, std::string& out) {
            // the parts: integer placeholders, the point, decimals, an exponent, a fraction
            size_t point = toks.size(), exponent = toks.size(), slash = toks.size();
            int percents = 0;
            for (size_t k = 0; k < toks.size(); ++k) {
                if (toks[k].kind == Tok::point && point == toks.size() && exponent == toks.size()) point = k;
                if (toks[k].kind == Tok::exponent && exponent == toks.size()) exponent = k;
                if (toks[k].kind == Tok::slash && slash == toks.size()) slash = k;
                if (toks[k].kind == Tok::percent) ++percents;
            }
            size_t int_end = std::min({point, exponent, slash});
            // commas: between integer digits a grouping; after the last integer digit a scaling
            bool grouping = false;
            int scaling = 0;
            std::vector<bool> comma_literal(toks.size(), false);
            for (size_t k = 0; k < toks.size(); ++k) {
                if (toks[k].kind != Tok::comma) {
                    continue;
                }
                bool before = false, after = false;
                for (size_t j = 0; j < k; ++j) before = before || is_digit_tok(toks[j].kind);
                for (size_t j = k + 1; j < int_end; ++j) after = after || is_digit_tok(toks[j].kind);
                if (k < int_end && before && after) {
                    grouping = true;
                } else if (before && !after && (k + 1 >= toks.size() || !is_digit_tok(toks[k + 1].kind))) {
                    ++scaling;
                } else {
                    comma_literal[k] = true;
                }
            }
            double x = std::fabs(v);
            for (int i = 0; i < percents; ++i) x *= 100;
            for (int i = 0; i < scaling; ++i) x /= 1000;
            if (slash < toks.size()) {
                // a fraction: [integer part] numerator / denominator
                size_t num_start = slash;
                while (num_start > 0 && is_digit_tok(toks[num_start - 1].kind)) --num_start;
                bool whole_part = false;
                for (size_t k = 0; k < num_start; ++k) whole_part = whole_part || is_digit_tok(toks[k].kind);
                size_t den_end = slash + 1;
                std::string fixed;
                while (den_end < toks.size() && (is_digit_tok(toks[den_end].kind) || (toks[den_end].kind == Tok::literal && !toks[den_end].text.empty() && toks[den_end].text[0] >= '1' && toks[den_end].text[0] <= '9'))) {
                    if (toks[den_end].kind == Tok::literal) fixed += toks[den_end].text;
                    ++den_end;
                }
                size_t den_digits = den_end - slash - 1;
                // the integers below from a value and a code anyone can write: a value past 2^63, a
                // fixed denominator past it, or a numerator past it is shown as a plain number (the
                // conversions and products would not fit an int64_t)
                if (!sgcl::detail::fits<int64_t>(x)) {
                    return false;
                }
                int64_t whole = whole_part ? int64_t(std::floor(x)) : 0;
                double rest = whole_part ? x - double(whole) : x;
                int64_t p, q;
                if (!fixed.empty()) {
                    // its leading digits (fixed starts with one of 1-9)
                    int64_t d = 0;
                    if (std::from_chars(fixed.data(), fixed.data() + fixed.size(), d).ec != std::errc()) {
                        return false;
                    }
                    q = std::max<int64_t>(1, d);
                    double n = std::round(rest * double(q));
                    if (!sgcl::detail::fits<int64_t>(n)) {
                        return false;
                    }
                    p = int64_t(n);
                } else {
                    // a denominator searched up to 18 digits (10^18 - 1), whatever more places the code has
                    int64_t max_q = 1;
                    for (size_t i = 0; i < std::clamp<size_t>(den_digits, 1, 18); ++i) max_q *= 10;
                    max_q -= 1;
                    double frac = rest - std::floor(rest);
                    int64_t base = int64_t(std::floor(rest));
                    best_fraction(frac, max_q, p, q);
                    int64_t times;
                    if (!sgcl::detail::checked_mul(base, q, times) || !sgcl::detail::checked_add(p, times, p)) {
                        return false;
                    }
                }
                if (whole_part && p >= q) {
                    whole += p / q;
                    p %= q;
                }
                if (sign && v < 0 && (whole || p)) out += '-';
                for (size_t k = 0; k < toks.size(); ++k) {
                    const auto& t = toks[k];
                    if (k < num_start) {
                        if (t.kind == Tok::literal) out += t.text;
                        else if (is_digit_tok(t.kind)) {
                            bool first = true;
                            for (size_t j = 0; j < k; ++j) first = first && !is_digit_tok(toks[j].kind);
                            if (first) {
                                if (whole || !p) out += std::to_string(whole);
                            }
                        }
                    } else if (k < slash) {
                        if (is_digit_tok(t.kind) && (k + 1 == slash || !is_digit_tok(toks[k + 1].kind))) {
                            if (p || !whole_part) out += std::to_string(p);
                        }
                    } else if (k == slash) {
                        if (p || !whole_part) out += '/';
                    } else if (k < den_end) {
                        if (k + 1 == den_end && (p || !whole_part)) out += std::to_string(q);
                    } else if (t.kind == Tok::literal) {
                        out += t.text;
                    } else if (t.kind == Tok::percent) {
                        out += '%';
                    }
                }
                return true;
            }
            int decimals = 0;
            for (size_t k = point + 1; k < std::min(exponent, toks.size()); ++k) {
                if (point < toks.size() && is_digit_tok(toks[k].kind)) ++decimals;
            }
            int exp_value = 0;
            int int_digits = 0, int_zeros = 0;
            for (size_t k = 0; k < int_end; ++k) {
                if (is_digit_tok(toks[k].kind)) {
                    ++int_digits;
                    if (toks[k].kind == Tok::zero) ++int_zeros;
                }
            }
            if (exponent < toks.size()) {
                if (x != 0) {
                    int step = std::max(1, int_digits);
                    int e = int(std::floor(std::log10(x)));
                    // engineering (##0.0E+0): the exponent a multiple of the integer places
                    bool hashes = false;
                    for (size_t k = 0; k < int_end; ++k) hashes = hashes || toks[k].kind == Tok::hash;
                    if (hashes && step > 1) {
                        e = int(std::floor(double(e) / step)) * step;
                    } else {
                        e -= std::max(1, int_zeros) - 1;
                    }
                    double m = x / std::pow(10.0, e);
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "%.*f", decimals, m);
                    if (std::atof(buf) >= std::pow(10.0, hashes && step > 1 ? step : std::max(1, int_zeros))) {
                        e += hashes && step > 1 ? step : 1;
                        m = x / std::pow(10.0, e);
                    }
                    x = m;
                    exp_value = e;
                }
            }
            char buf[400];
            if (x >= 1e300) {
                return false;
            }
            std::snprintf(buf, sizeof(buf), "%.*f", decimals, x);
            std::string text(buf);
            size_t dot = text.find('.');
            std::string int_text = text.substr(0, dot);
            std::string dec_text = dot == std::string::npos ? "" : text.substr(dot + 1);
            bool all_zero = true;
            for (char c : text) all_zero = all_zero && (c == '0' || c == '.');
            if (sign && v < 0 && !all_zero) out += '-';
            if (int_text == "0" && int_zeros == 0) int_text.clear();
            while (int(int_text.size()) < int_zeros) int_text.insert(int_text.begin(), '0');
            // the integer placeholders filled from the right; grouping: the whole text at the first
            std::vector<size_t> int_places;
            for (size_t k = 0; k < int_end; ++k) if (is_digit_tok(toks[k].kind)) int_places.push_back(k);
            std::vector<std::string> place_text(toks.size());
            if (!int_places.empty()) {
                if (grouping) {
                    place_text[int_places.front()] = grouped(int_text);
                } else {
                    size_t remaining = int_text.size();
                    for (size_t j = int_places.size(); j-- > 0;) {
                        size_t k = int_places[j];
                        if (j == 0) {
                            place_text[k] = int_text.substr(0, remaining);
                            if (place_text[k].empty() && toks[k].kind == Tok::question) place_text[k] = " ";
                        } else if (remaining) {
                            place_text[k] = std::string(1, int_text[remaining - 1]);
                            --remaining;
                        } else if (toks[k].kind == Tok::question) {
                            place_text[k] = " ";
                        }
                    }
                }
            } else if (!int_text.empty() && int_text != "0") {
                out += int_text;   // no integer placeholder: the digits before the point anyway
            }
            // decimals: '#' drops trailing zeros, '?' turns them to spaces
            std::vector<size_t> dec_places;
            for (size_t k = point + 1; point < toks.size() && k < std::min(exponent, toks.size()); ++k) if (is_digit_tok(toks[k].kind)) dec_places.push_back(k);
            size_t keep = dec_text.size();
            while (keep > 0 && dec_text[keep - 1] == '0' && toks[dec_places[keep - 1]].kind != Tok::zero) --keep;
            for (size_t j = 0; j < dec_places.size(); ++j) {
                size_t k = dec_places[j];
                if (j < keep) place_text[k] = std::string(1, dec_text[j]);
                else if (toks[k].kind == Tok::question) place_text[k] = " ";
            }
            for (size_t k = 0; k < toks.size(); ++k) {
                const auto& t = toks[k];
                switch (t.kind) {
                    case Tok::literal: out += t.text; break;
                    case Tok::zero: case Tok::hash: case Tok::question: out += place_text[k]; break;
                    case Tok::point: out += '.'; break;
                    case Tok::comma: if (comma_literal[k]) out += ','; break;
                    case Tok::percent: out += '%'; break;
                    case Tok::exponent: {
                        out += 'E';
                        if (exp_value < 0) out += '-';
                        else if (t.count) out += '+';
                        int digits = 0;
                        for (size_t j = k + 1; j < toks.size() && is_digit_tok(toks[j].kind); ++j) ++digits;
                        put_padded(out, std::abs(exp_value), std::max(1, digits));
                        size_t j = k + 1;
                        while (j < toks.size() && is_digit_tok(toks[j].kind)) ++j;
                        k = j - 1;
                        break;
                    }
                    case Tok::at: break;
                    default: break;
                }
            }
            return true;
        }
    }

    std::string_view builtin_format(uint32_t id) noexcept {
        for (auto& b : Builtins) {
            if (b.id == id) {
                return b.code;
            }
        }
        return {};
    }

    int builtin_id(std::string_view code) noexcept {
        for (auto& b : Builtins) {
            if (code == b.code) {
                return int(b.id);
            }
        }
        return -1;
    }

    bool builtin_is_date(uint32_t id) noexcept {
        return (id >= 14 && id <= 22) || (id >= 45 && id <= 47);
    }

    bool is_date_format(std::string_view code) noexcept {
        for (size_t i = 0; i < code.size(); ++i) {
            char c = code[i];
            if (c == '"') {
                size_t e = code.find('"', i + 1);
                if (e == std::string_view::npos) {
                    return false;
                }
                i = e;
            } else if (c == '\\' || c == '_' || c == '*') {
                ++i;
            } else if (c == '[') {
                size_t e = code.find(']', i + 1);
                if (e == std::string_view::npos) {
                    return false;
                }
                std::string_view in = code.substr(i + 1, e - i - 1);
                if (!in.empty() && (lower(in[0]) == 'h' || lower(in[0]) == 'm' || lower(in[0]) == 's')) {
                    bool same = true;
                    for (char k : in) {
                        same = same && lower(k) == lower(in[0]);
                    }
                    if (same) {
                        return true;
                    }
                }
                i = e;
            } else {
                char l = lower(c);
                if (l == 'd' || l == 'm' || l == 'y' || l == 'h' || l == 's') {
                    // "General" holds no date letter but its 'e'; any other word does
                    return true;
                }
                if (l == 'g' && iequal(code.substr(i, 7), "general")) {
                    i += 6;
                }
            }
        }
        return false;
    }

    bool format_number(double v, std::string_view code, DateSystem system, int64_t ods_null_days, std::string& out) {
        if (!std::isfinite(v)) {
            return false;
        }
        auto sections = sections_of(code);
        std::string_view s = sections[0];
        bool sign = true;
        if (sections.size() >= 2 && v < 0) {
            s = sections[1];
            sign = false;
        } else if (sections.size() >= 3 && v == 0) {
            s = sections[2];
        }
        // a section with a condition ([<100]) is read as the plain ones
        std::vector<Token> toks;
        if (!tokens_of(s, toks)) {
            return false;
        }
        if (toks.size() == 1 && toks[0].kind == Tok::general) {
            if (sign && v < 0) {
                out += '-';
                put_number(out, -v);
            } else {
                put_number(out, std::fabs(v));
            }
            return true;
        }
        if (has_time_tokens(toks)) {
            if (v < 0) {
                return false;
            }
            return format_date(v, toks, system, ods_null_days, out);
        }
        bool digits = false;
        for (auto& t : toks) {
            digits = digits || is_digit_tok(t.kind);
        }
        if (!digits) {
            // literals alone ("-"), or text only: the literals stand for the number
            for (auto& t : toks) {
                if (t.kind == Tok::literal) {
                    out += t.text;
                } else if (t.kind == Tok::percent) {
                    out += '%';
                }
            }
            return true;
        }
        return format_plain_number(v, toks, sign, out);
    }

    void format_text(std::string_view text, std::string_view code, std::string& out) {
        auto sections = sections_of(code);
        std::string_view s;
        if (sections.size() >= 4) {
            s = sections[3];
        } else if (sections.size() == 1 && sections[0].find('@') != std::string_view::npos) {
            s = sections[0];
        } else {
            out.append(text);
            return;
        }
        std::vector<Token> toks;
        if (!tokens_of(s, toks)) {
            out.append(text);
            return;
        }
        for (auto& t : toks) {
            if (t.kind == Tok::literal) {
                out += t.text;
            } else if (t.kind == Tok::at) {
                out.append(text);
            }
        }
    }
}
