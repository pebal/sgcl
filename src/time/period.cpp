//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/time/period.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/error.h>
#include <sgcl/time/layout.h>

#include <sgcl/time/period.h>
#include <sgcl/txt/format.h>
#include <chrono>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::time {
    namespace detail {
        int64_t calendar_on(const Civil& f, int64_t months, int64_t days) noexcept {
            constexpr int64_t First = -12687428, Last = 11248737;   // -32767-01-01, 32767-12-31: a date's range
            int64_t total = int64_t(f.year) * 12 + (int64_t(f.month) - 1) + months;
            int64_t y = floor_div(total, 12);
            unsigned m = unsigned(total - y * 12) + 1;
            int64_t moved;
            if (y < -32767) {
                moved = First;
            } else if (y > 32767) {
                moved = Last;
            } else {
                constexpr uint8_t Length[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
                bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
                unsigned last = Length[m - 1] + (m == 2 && leap ? 1u : 0u);
                moved = days_from_civil(y, m) + int64_t(f.day < last ? f.day : last) - 1;
            }
            int64_t on = moved + days;
            return on < First ? First : on > Last ? Last : on;
        }
    }

    date operator+(const date& d, const period& p) noexcept {
        constexpr int64_t Day = int64_t(86400) * 1000000000;
        int64_t ns = p._time.nanoseconds();
        int64_t whole = ns / Day - (ns % Day < 0 ? 1 : 0);
        int64_t since = d - date();
        int64_t on = detail::calendar_on(detail::civil_from_days(int32_t(since)), period::_clamp(int64_t(p._years) * 12 + p._months), p._days);
        return date(1970, 1, 1).add_days(int(on)).add_days(period::_narrow(whole));
    }

    auto period::_on_clock(const datetime& t, int64_t months, int64_t days) noexcept -> datetime {
        int64_t wall = t._wall();
        int64_t day = detail::floor_div(wall, 86400);
        int64_t on = detail::calendar_on(detail::civil_from_days(int32_t(day)), _clamp(months), _clamp(days));
        return t._at_wall(on * 86400 + (wall - day * 86400));
    }

    namespace detail {
        auto PeriodReader::read() noexcept -> expected<period, error> {
            bool negative = false;
            if (_i < _s.size() && (_s[_i] == '+' || _s[_i] == '-')) {
                negative = _s[_i] == '-';
                ++_i;
            }
            if (_i >= _s.size() || (_s[_i] != 'P' && _s[_i] != 'p')) {
                return _fail("a period starts with P", _i);
            }
            ++_i;
            // The fields of the date, in the order of the letters
            const char date_letters[] = {'Y', 'M', 'W', 'D'};
            int64_t date_fields[4] = {0, 0, 0, 0};
            int next = 0;
            bool any = false;
            while (_i < _s.size() && _s[_i] != 'T' && _s[_i] != 't') {
                size_t from = _i;
                Number n;
                if (!_number(n)) {
                    return _fail("a number expected", from);
                }
                if (n.fraction_digits) {
                    return _fail("a fraction only on the last field of the time", from);
                }
                if (_i >= _s.size()) {
                    return _fail("a letter (Y, M, W or D) expected after the number", _i);
                }
                char letter = _upper(_s[_i]);
                int k = next;
                while (k < 4 && date_letters[k] != letter) {
                    ++k;
                }
                if (k == 4) {
                    bool known = letter == 'Y' || letter == 'M' || letter == 'W' || letter == 'D';
                    return _fail(known ? "the fields out of order (Y, M, W, D, then T)" : "a letter (Y, M, W or D) expected after the number", _i);
                }
                if (n.whole > int64_t(std::numeric_limits<int>::max()) + 1) {
                    return _fail("a field out of range", from);
                }
                date_fields[k] = n.negative ? -n.whole : n.whole;
                next = k + 1;
                any = true;
                ++_i;
            }
            duration time;
            if (_i < _s.size()) {
                size_t t_at = _i;
                ++_i;   // T
                const char time_letters[] = {'H', 'M', 'S'};
                constexpr int64_t Unit[] = {int64_t(3600) * 1000000000, int64_t(60) * 1000000000, 1000000000};
                int k_next = 0;
                bool any_time = false;
                __int128 total = 0;
                while (_i < _s.size()) {
                    size_t from = _i;
                    Number n;
                    if (!_number(n)) {
                        return _fail("a number expected", from);
                    }
                    if (_i >= _s.size()) {
                        return _fail("a letter (H, M or S) expected after the number", _i);
                    }
                    char letter = _upper(_s[_i]);
                    int k = k_next;
                    while (k < 3 && time_letters[k] != letter) {
                        ++k;
                    }
                    if (k == 3) {
                        bool known = letter == 'H' || letter == 'M' || letter == 'S';
                        return _fail(known ? "the fields of the time out of order (H, M, S)" : "a letter (H, M or S) expected after the number", _i);
                    }
                    ++_i;
                    if (n.fraction_digits && _i != _s.size()) {
                        return _fail("a fraction only on the last field of the time", from);
                    }
                    // the field in nanoseconds: the whole times the unit,
                    // the fraction's digits times the unit over their
                    // power of ten, truncated
                    __int128 v = __int128(n.whole) * Unit[k];
                    if (n.fraction_digits) {
                        __int128 scale = 1;
                        for (int d = 0; d < n.fraction_digits; ++d) {
                            scale *= 10;
                        }
                        v += __int128(n.fraction) * Unit[k] / scale;
                    }
                    total += n.negative ? -v : v;
                    if (total > __int128(std::numeric_limits<int64_t>::max()) || total < __int128(std::numeric_limits<int64_t>::min())) {
                        return _fail("the time of the period past some 292 years", from);
                    }
                    k_next = k + 1;
                    any_time = true;
                }
                if (!any_time) {
                    return _fail("a field of the time expected after T", t_at + 1);
                }
                time = duration(std::chrono::nanoseconds(int64_t(total)));
                any = true;
            }
            if (!any) {
                return _fail("a period has at least one field", _i);
            }
            int64_t days = date_fields[3] + date_fields[2] * 7;
            int64_t limit = std::numeric_limits<int>::max();
            for (int64_t v : {date_fields[0], date_fields[1], days}) {
                if (v > limit || v < -limit - 1) {
                    return _fail("a field out of range", 0);
                }
            }
            period p(int(date_fields[0]), int(date_fields[1]), int(days), time);
            if (negative) {
                if (date_fields[0] == -limit - 1 || date_fields[1] == -limit - 1 || days == -limit - 1
                    || time == duration::min()) {
                    return _fail("a field out of range", 0);
                }
                p = -p;
            }
            return p;
        }

        bool PeriodReader::_number(Number& n) noexcept {
            if (_i < _s.size() && (_s[_i] == '+' || _s[_i] == '-')) {
                n.negative = _s[_i] == '-';
                ++_i;
            }
            size_t from = _i;
            while (_i < _s.size() && _s[_i] >= '0' && _s[_i] <= '9') {
                if (_i - from == 18) {
                    return false;
                }
                n.whole = n.whole * 10 + (_s[_i] - '0');
                ++_i;
            }
            bool whole = _i > from;
            if (_i < _s.size() && (_s[_i] == '.' || _s[_i] == ',')) {
                ++_i;
                size_t f = _i;
                while (_i < _s.size() && _s[_i] >= '0' && _s[_i] <= '9') {
                    if (_i - f < 18) {
                        n.fraction = n.fraction * 10 + (_s[_i] - '0');
                        ++n.fraction_digits;
                    }
                    ++_i;
                }
                if (_i == f) {
                    return false;
                }
                return true;   // ".5" and "0.5" alike
            }
            return whole;
        }
    }

    string period::to_string() const noexcept {
        if (is_zero()) {
            return string("P0D");
        }
        constexpr int Min = std::numeric_limits<int>::min();
        // At most a sign, P, three fields of 11 characters, T and three
        // of the time (20 digits of hours, a sign each, 9 of a fraction)
        char text[96];
        char* p = text;
        period q = *this;
        bool none_above = _years <= 0 && _months <= 0 && _days <= 0 && _time <= duration();
        if (none_above && _years != Min && _months != Min && _days != Min && _time != duration::min()) {
            *p++ = '-';
            q = -*this;
        }
        *p++ = 'P';
        if (q._years) {
            p = detail::put_decimal(p, q._years);
            *p++ = 'Y';
        }
        if (q._months) {
            p = detail::put_decimal(p, q._months);
            *p++ = 'M';
        }
        if (q._days) {
            p = detail::put_decimal(p, q._days);
            *p++ = 'D';
        }
        int64_t ns = q._time.nanoseconds();
        if (ns) {
            *p++ = 'T';
            bool negative = ns < 0;
            uint64_t a = negative ? uint64_t(0) - uint64_t(ns) : uint64_t(ns);
            uint64_t hours = a / 3600000000000ull;
            uint64_t minutes = a / 60000000000ull % 60;
            uint64_t seconds = a / 1000000000ull % 60;
            uint64_t fraction = a % 1000000000ull;
            auto field = [&](uint64_t v, char letter) noexcept {
                if (negative) {
                    *p++ = '-';
                }
                p = detail::put_decimal(p, int64_t(v));
                if (letter == 'S' && fraction) {
                    *p++ = '.';
                    char f[9];
                    uint64_t r = fraction;
                    for (int k = 8; k >= 0; --k) {
                        f[k] = char('0' + r % 10);
                        r /= 10;
                    }
                    int n = 9;
                    while (f[n - 1] == '0') {
                        --n;
                    }
                    for (int k = 0; k < n; ++k) {
                        *p++ = f[k];
                    }
                }
                *p++ = letter;
            };
            if (hours) {
                field(hours, 'H');
            }
            if (minutes) {
                field(minutes, 'M');
            }
            if (seconds || fraction) {
                field(seconds, 'S');
            }
        }
        return string(std::string_view(text, size_t(p - text)));
    }

    period between(const date& a, const date& b) noexcept {
        // The months from a's to b's, less one where b's day of the month
        // is short of a's (more one going back, where it is past it): whole
        // months only, as java.time counts them; then the days left
        auto fa = detail::civil_from_days(int32_t(a - date()));
        auto fb = detail::civil_from_days(int32_t(b - date()));
        int64_t months = (int64_t(fb.year) * 12 + fb.month) - (int64_t(fa.year) * 12 + fa.month);
        if (!(b < a)) {
            months -= months > 0 && fb.day < fa.day ? 1 : 0;
        } else {
            months += months < 0 && fb.day > fa.day ? 1 : 0;
        }
        int64_t days = int64_t(b - date()) - detail::calendar_on(fa, months, 0);
        return period(period::_narrow(months / 12), int(months % 12), int(days));
    }

    period between(const datetime& a, const datetime& b) noexcept {
        // As between of dates, on a's clock: a month is whole where b's day
        // of the month and time of the clock reach a's; then the most days
        // that do not pass b, and the time left
        datetime there = b.in(a.zone());
        int64_t months = (int64_t(there.year()) * 12 + int(there.month())) - (int64_t(a.year()) * 12 + int(a.month()));
        auto before = [](const datetime& x, const datetime& y) { return x - y < duration(); };
        auto clock = [](const datetime& t) {
            return std::pair(t.day(), int64_t(t.hour() * 3600 + t.minute() * 60 + t.second()) * 1000000000 + t.nanosecond());
        };
        auto at = [&](int64_t m, int64_t d) { return period::_on_clock(a, m, d); };
        int64_t days;
        if (!before(b, a)) {
            months -= months > 0 && clock(there) < clock(a) ? 1 : 0;
            while (months > 0 && before(b, at(months, 0))) {   // a time a change of the clock moved
                --months;
            }
            days = at(months, 0).date().days_until(there.date());
            while (days > 0 && before(b, at(months, days))) {
                --days;
            }
            while (before(at(months, days), at(months, days + 1)) && !before(b, at(months, days + 1))) {
                ++days;
            }
        } else {
            months += months < 0 && clock(a) < clock(there) ? 1 : 0;
            while (months < 0 && before(at(months, 0), b)) {
                ++months;
            }
            days = at(months, 0).date().days_until(there.date());
            while (days < 0 && before(at(months, days), b)) {
                ++days;
            }
            while (before(at(months, days - 1), at(months, days)) && !before(at(months, days - 1), b)) {
                --days;
            }
        }
        duration left = b - at(months, days);
        return period(period::_narrow(months / 12), int(months % 12), period::_narrow(days), left);
    }

    expected<interval, error> detail::read_interval(std::string_view s) noexcept {
        size_t cut = s.find('/');
        size_t width = 1;
        if (cut == std::string_view::npos) {
            cut = s.find("--");
            width = 2;
        }
        if (cut == std::string_view::npos) {
            return unexpected(error(string("an interval is two parts with a solidus (/) between them"), 0));
        }
        std::string_view first = s.substr(0, cut);
        std::string_view second = s.substr(cut + width);
        auto is_period = [](std::string_view p) {
            size_t i = !p.empty() && (p[0] == '+' || p[0] == '-') ? 1 : 0;
            return i < p.size() && (p[i] == 'P' || p[i] == 'p');
        };
        auto read_time = [&](std::string_view p, size_t at) -> expected<datetime, error> {
            auto t = parse_iso8601(p);   // the part where it lies, no copy
            if (!t) {
                return unexpected(error(t.error().message(), at + t.error().offset()));
            }
            return *t;
        };
        if (is_period(first) && is_period(second)) {
            return unexpected(error(string("an interval has a time on at least one side of the solidus"), 0));
        }
        if (is_period(first)) {
            auto p = detail::PeriodReader(first, 0).read();
            if (!p) {
                return unexpected(p.error());
            }
            auto end = read_time(second, cut + width);
            if (!end) {
                return unexpected(end.error());
            }
            // a period that goes back (-P1D) puts the start after the end,
            // which the constructor would make an empty interval: an error
            // here, as in the other two forms (audit time 6)
            datetime start = *end - *p;
            if (*end - start < duration()) {
                return unexpected(error(string("the period goes back: the start after the end"), 0));
            }
            return interval(start, *end);
        }
        auto start = read_time(first, 0);
        if (!start) {
            return unexpected(start.error());
        }
        if (is_period(second)) {
            auto p = detail::PeriodReader(second, cut + width).read();
            if (!p) {
                return unexpected(p.error());
            }
            datetime end = *start + *p;
            if (end - *start < duration()) {
                return unexpected(error(string("the period goes back: the end before the start"), cut + width));
            }
            return interval(*start, end);
        }
        auto end = read_time(second, cut + width);
        if (!end) {
            return unexpected(end.error());
        }
        if (*end - *start < duration()) {
            return unexpected(error(string("the end before the start"), cut + width));
        }
        return interval(*start, *end);
    }

    string interval::to_string() const noexcept {
        return string(std::string(std::string_view(_start.to_string())) + "/" + std::string(std::string_view(_end.to_string())));
    }
}

namespace sgcl::inline v1::txt {
    void formatter<time::period>::write(format_sink& out, const time::period& p, const format_spec& spec) noexcept {
        string text = p.to_string();
        detail::put_padded(out, std::string_view(text), spec);
    }

    void formatter<time::interval>::write(format_sink& out, const time::interval& i, const format_spec& spec) noexcept {
        string text = i.to_string();
        detail::put_padded(out, std::string_view(text), spec);
    }
}
