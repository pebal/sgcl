//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/imap/detail/syntax.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/net/imap/detail/syntax.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::imap::detail {
    bool parse_date_time(std::string_view s, DateTime& out) noexcept {
        auto digits = [&](size_t at, size_t n, int& v) {
            if (at + n > s.size()) {
                return false;
            }
            v = 0;
            for (size_t i = 0; i < n; ++i) {
                const char c = s[at + i];
                if (c < '0' || c > '9') {
                    return false;
                }
                v = v * 10 + (c - '0');
            }
            return true;
        };
        size_t p = 0;
        int day = 0;
        if (s.size() >= 2 && s[0] == ' ') {
            if (!digits(1, 1, day)) {
                return false;
            }
            p = 2;
        } else if (s.size() >= 2 && s[1] == '-') {
            if (!digits(0, 1, day)) {
                return false;
            }
            p = 1;
        } else {
            if (!digits(0, 2, day)) {
                return false;
            }
            p = 2;
        }
        if (p + 5 > s.size() || s[p] != '-' || s[p + 4] != '-') {
            return false;
        }
        const int month = month_of(s.substr(p + 1, 3));
        p += 5;
        int year, hh, mm, ss, zh, zm;
        if (!month || !digits(p, 4, year) || p + 4 >= s.size() || s[p + 4] != ' ') {
            return false;
        }
        p += 5;
        if (!digits(p, 2, hh) || s.size() < p + 8 || s[p + 2] != ':' || !digits(p + 3, 2, mm) || s[p + 5] != ':' || !digits(p + 6, 2, ss)) {
            return false;
        }
        p += 8;
        if (s.size() != p + 6 || s[p] != ' ' || (s[p + 1] != '+' && s[p + 1] != '-') || !digits(p + 2, 2, zh) || !digits(p + 4, 2, zm)) {
            return false;
        }
        if (day < 1 || day > 31 || hh > 23 || mm > 59 || ss > 60 || zh > 23 || zm > 59) {
            return false;   // a zone of a day or more is no zone (time::zone::fixed refuses it)
        }
        const int offset = (zh * 60 + zm) * (s[p + 1] == '-' ? -1 : 1);
        out.offset = offset;
        out.unix_seconds = days_from_civil(year, unsigned(month), unsigned(day)) * 86400 + hh * 3600 + mm * 60 + (ss > 59 ? 59 : ss) - int64_t(offset) * 60;
        return true;
    }

    void put_nstring(std::string& out, const std::string* s, bool utf8) {
        if (!s) {
            out += "NIL";
        } else {
            put_string(out, *s, utf8);
        }
    }

    bool Lexer::number32(uint32_t& n) noexcept {
        uint64_t v;
        if (!number(v, UINT32_MAX)) {
            return false;
        }
        n = uint32_t(v);
        return true;
    }

    LiteralHead literal_at_end(std::string_view line) noexcept {
        LiteralHead h;
        if (line.empty() || line.back() != '}') {
            return h;
        }
        size_t i = line.size() - 1;
        if (i == 0) {
            return h;
        }
        --i;
        if (line[i] == '+') {
            h.sync = false;
            if (i == 0) {
                return h;
            }
            --i;
        }
        const size_t end = i + 1;
        while (i > 0 && line[i] >= '0' && line[i] <= '9') {
            --i;
        }
        if (line[i] != '{' || i + 1 == end) {
            return h;
        }
        uint64_t n = 0;
        for (size_t k = i + 1; k < end; ++k) {
            if (n > (UINT64_MAX - 9) / 10) {
                h.overflow = true;
                h.found = true;
                return h;
            }
            n = n * 10 + uint64_t(line[k] - '0');
        }
        h.size = n;
        h.found = true;
        h.eight = i > 0 && line[i - 1] == '~';
        return h;
    }
}
