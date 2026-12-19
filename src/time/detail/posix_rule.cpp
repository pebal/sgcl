//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/time/detail/posix_rule.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/expected.h>
#include <sgcl/time/date.h>
#include <sgcl/time/detail/posix_rule.h>
#include <sgcl/time/error.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>

namespace sgcl::inline v1::time::detail {
    auto PosixReader::read() noexcept -> expected<PosixRule, error> {
        PosixRule r;
        if (_s.empty()) {
            return _fail("a POSIX TZ string expected", 0);
        }
        if (!_name(r.std_name)) {
            return _fail("a name of three or more letters, or one in <>, expected", _i);
        }
        int32_t west;
        size_t at = _i;
        if (!_offset(west, 24)) {
            return _fail("an offset expected: [+|-]hh[:mm[:ss]], hours 0 to 24", at);
        }
        r.std_offset = -west;
        if (_i == _s.size()) {
            return r;
        }
        if (!_name(r.dst_name)) {
            return _fail("a name of daylight saving time expected", _i);
        }
        r.has_dst = true;
        r.dst_offset = r.std_offset + 3600;
        if (_i < _s.size() && _s[_i] != ',') {
            at = _i;
            if (!_offset(west, 24)) {
                return _fail("an offset expected: [+|-]hh[:mm[:ss]], hours 0 to 24", at);
            }
            r.dst_offset = -west;
        }
        if (_i == _s.size()) {
            // tzcode's default: the rule of the United States since 2007
            r.start = {'M', 0, 3, 2, 0};
            r.end = {'M', 0, 11, 1, 0};
            return r;
        }
        if (_s[_i] != ',') {
            return _fail("a comma and the rule expected", _i);
        }
        ++_i;
        at = _i;
        if (!_date(r.start) || !_time(r.start_time)) {
            return _fail("the date the daylight saving time starts expected: Jn, n or Mm.w.d, then /time", at);
        }
        if (_i >= _s.size() || _s[_i] != ',') {
            return _fail("a comma and the date it ends expected", _i);
        }
        ++_i;
        at = _i;
        if (!_date(r.end) || !_time(r.end_time)) {
            return _fail("the date the daylight saving time ends expected: Jn, n or Mm.w.d, then /time", at);
        }
        if (_i != _s.size()) {
            return _fail("the end of the TZ string expected", _i);
        }
        return r;
    }

    bool PosixReader::_name(std::string& out) noexcept {
        size_t from = _i;
        if (_i < _s.size() && _s[_i] == '<') {
            ++_i;
            size_t start = _i;
            while (_i < _s.size() && (_alpha(_s[_i]) || _digit(_s[_i]) || _s[_i] == '+' || _s[_i] == '-')) {
                ++_i;
            }
            if (_i >= _s.size() || _s[_i] != '>' || _i - start < 3) {
                _i = from;
                return false;
            }
            out.assign(_s.substr(start, _i - start));
            ++_i;
            return true;
        }
        while (_i < _s.size() && _alpha(_s[_i])) {
            ++_i;
        }
        if (_i - from < 3) {
            _i = from;
            return false;
        }
        out.assign(_s.substr(from, _i - from));
        return true;
    }

    bool PosixReader::_number(int& out, int max) noexcept {
        if (_i >= _s.size() || !_digit(_s[_i])) {
            return false;
        }
        int v = 0;
        while (_i < _s.size() && _digit(_s[_i])) {
            v = v * 10 + (_s[_i] - '0');
            if (v > max) {
                return false;
            }
            ++_i;
        }
        out = v;
        return true;
    }

    bool PosixReader::_offset(int32_t& out, int max_hours) noexcept {
        int sign = 1;
        if (_i < _s.size() && (_s[_i] == '+' || _s[_i] == '-')) {
            sign = _s[_i] == '-' ? -1 : 1;
            ++_i;
        }
        int h = 0, m = 0, sec = 0;
        if (!_number(h, max_hours)) {
            return false;
        }
        if (_i < _s.size() && _s[_i] == ':') {
            ++_i;
            if (!_number(m, 59)) {
                return false;
            }
            if (_i < _s.size() && _s[_i] == ':') {
                ++_i;
                if (!_number(sec, 59)) {
                    return false;
                }
            }
        }
        out = sign * (h * 3600 + m * 60 + sec);
        return true;
    }

    bool PosixReader::_date(PosixDate& d) noexcept {
        int v = 0;
        if (_i < _s.size() && _s[_i] == 'J') {
            ++_i;
            if (!_number(v, 365) || v < 1) {
                return false;
            }
            d.kind = 'J';
            d.day = int16_t(v);
            return true;
        }
        if (_i < _s.size() && _s[_i] == 'M') {
            ++_i;
            int m, w, wd;
            if (!_number(m, 12) || m < 1 || _i >= _s.size() || _s[_i] != '.') {
                return false;
            }
            ++_i;
            if (!_number(w, 5) || w < 1 || _i >= _s.size() || _s[_i] != '.') {
                return false;
            }
            ++_i;
            if (!_number(wd, 6)) {
                return false;
            }
            d.kind = 'M';
            d.month = uint8_t(m);
            d.week = uint8_t(w);
            d.weekday = uint8_t(wd);
            return true;
        }
        if (!_number(v, 365)) {
            return false;
        }
        d.kind = 'n';
        d.day = int16_t(v);
        return true;
    }

    int64_t posix_day(const PosixDate& d, int64_t year, int64_t jan1) noexcept {
        constexpr int16_t Before[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
        constexpr uint8_t Length[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        bool leap = posix_leap(year);
        if (d.kind == 'J') {
            return jan1 + d.day - 1 + (leap && d.day >= 60 ? 1 : 0);
        }
        if (d.kind == 'n') {
            return jan1 + d.day;
        }
        unsigned m = d.month - 1u;   // 0 to 11: the reader takes 1 to 12
        int64_t first = jan1 + Before[m] + (leap && m >= 2 ? 1 : 0);
        int64_t first_weekday = ((first + 4) % 7 + 7) % 7;   // 1970-01-01 was a Thursday; Sunday 0
        int64_t day = first + ((d.weekday - first_weekday + 7) % 7) + int64_t(d.week - 1) * 7;
        if (d.week == 5) {
            int64_t next = first + Length[m] + (leap && m == 1 ? 1 : 0);
            while (day >= next) {
                day -= 7;
            }
        }
        return day;
    }

    int64_t year_of(int64_t seconds, int32_t offset) noexcept {
        constexpr int64_t Far = int64_t(1) << 62;
        seconds = seconds < -Far ? -Far : seconds > Far ? Far : seconds;
        int64_t days = floor_div(seconds + offset, 86400);
        if (days > -10000000 && days < 10000000) {   // some 27000 years either way: the date's own arithmetic
            return civil_from_days(int32_t(days)).year;
        }
        int64_t cycles = floor_div(days, 146097);
        std::chrono::year_month_day ymd(std::chrono::sys_days(std::chrono::days(days - cycles * 146097)));
        return int64_t(static_cast<int>(ymd.year())) + cycles * 400;
    }
}
