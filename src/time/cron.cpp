//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/time/cron.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/cron.h>
#include <sgcl/async/select.h>
#include <sgcl/async/timer.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/error.h>
#include <sgcl/time/zone.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::time {
    namespace detail {
        bool CronFields::month_day_matches(int day, int length, int weekday) const noexcept {
            if (days >> day & 1) {
                return true;
            }
            if (before_last != 0 && length - day >= 0 && length - day <= 30 && (before_last >> (length - day) & 1)) {
                return true;
            }
            if (nearest != 0) {
                for (uint32_t bits = nearest; bits != 0; bits &= bits - 1) {
                    int n = std::countr_zero(bits);
                    if (n <= length && nearest_weekday(n, length, weekday, day) == day) {
                        return true;
                    }
                }
            }
            if (last_weekday && nearest_weekday(length, length, weekday, day) == day) {
                return true;
            }
            return false;
        }

        bool CronFields::weekday_matches(int day, int length, int weekday) const noexcept {
            if (weekdays >> weekday & 1) {
                return true;
            }
            if ((last_of >> weekday & 1) && day + 7 > length) {
                return true;
            }
            return (nth >> (weekday * 8 + (day - 1) / 7 + 1)) & 1;
        }

        int CronFields::nearest_weekday(int n, int length, int weekday, int day) noexcept {
            int wd = ((weekday + (n - day)) % 7 + 7) % 7;   // the weekday of day n
            if (wd == 6) {                                  // Saturday: the Friday before, or the Monday after the 1st
                return n == 1 ? n + 2 : n - 1;
            }
            if (wd == 0) {                                  // Sunday: the Monday after, or the Friday before the last
                return n == length ? n - 2 : n + 1;
            }
            return n;
        }

        int CronFields::time_of_day_from(int second) const noexcept {
            int h = second / 3600, m = second / 60 % 60, s = second % 60;
            for (; h < 24; ++h, m = 0, s = 0) {
                if (!(hours >> h & 1)) {
                    continue;
                }
                for (; m < 60; ++m, s = 0) {
                    if (!(minutes >> m & 1)) {
                        continue;
                    }
                    uint64_t left = seconds & (~uint64_t(0) << s);
                    if (left != 0) {
                        return h * 3600 + m * 60 + std::countr_zero(left);
                    }
                }
            }
            return -1;
        }

        auto CronFields::next_wall(int64_t wall) const noexcept -> optional<int64_t> {
            constexpr int64_t End = 9223372036LL;   // INT64_MAX ns in seconds
            int64_t days = floor_div(wall, int64_t(86400));
            int second = int(wall - days * 86400);
            while (days * 86400 <= End) {
                Civil c = civil_from_days(int32_t(days));
                if (!(months >> c.month & 1)) {   // to the first of the next month of the field
                    int y = c.year;
                    unsigned m = c.month;
                    do {
                        if (++m == 13) {
                            m = 1;
                            ++y;
                        }
                    } while (!(months >> m & 1));
                    days = days_from_civil(y, m);
                    second = 0;
                    continue;
                }
                int length = int(days_from_civil(c.month == 12 ? c.year + 1 : c.year, c.month == 12 ? 1 : c.month + 1) - days_from_civil(c.year, c.month));
                int weekday = int(((days + 4) % 7 + 7) % 7);
                if (day_matches(int(c.day), length, weekday)) {
                    int t = time_of_day_from(second);
                    if (t >= 0) {
                        int64_t w = days * 86400 + t;
                        return w <= End ? optional<int64_t>(w) : nullopt;
                    }
                }
                ++days;
                second = 0;
            }
            return nullopt;
        }

        auto CronFields::next_instant(const ZoneData& z, int64_t after) const noexcept -> optional<int64_t> {
            int64_t s = after + 1;
            int64_t floor_wall = INT64_MIN;   // fixed times: the times of a repeated hour shown once already
            if (fixed) {
                if (auto p = ZoneAccess::previous_change(z, s + 1)) {
                    // a change at INT64_MIN (a TZif file may have one)
                    // has no second before it: *p - 1 overflowed (UB,
                    // audit time 4). Neither branch below can be taken
                    // there, s being far above it; before = now says so
                    int32_t now = ZoneAccess::offset_at(z, *p);
                    int32_t before = *p == INT64_MIN ? now : ZoneAccess::offset_at(z, *p - 1);
                    if (before > now && s < *p + (before - now)) {   // in the second pass of a repeated hour: its times fired in the first
                        floor_wall = *p + before;
                    }
                    if (before < now && s == *p) {   // at the jump itself: the times it skipped fire now
                        if (auto w = next_wall(*p + before); w && *w < *p + now) {
                            return s;
                        }
                    }
                }
            }
            for (int guard = 0; guard < 4096; ++guard) {
                int32_t offset = ZoneAccess::offset_at(z, s);
                optional<int64_t> change = ZoneAccess::next_change(z, s);
                int64_t wall_from = s + offset > floor_wall ? s + offset : floor_wall;
                optional<int64_t> w = next_wall(wall_from);
                if (!w) {
                    return nullopt;
                }
                int64_t at = *w - offset;
                if (!change || at < *change) {
                    return at;
                }
                int32_t next_offset = ZoneAccess::offset_at(z, *change);
                if (next_offset > offset && *w < *change + next_offset) {   // a time the clock skips
                    if (fixed) {
                        return *change;   // fired at the jump
                    }
                }
                floor_wall = fixed && next_offset < offset ? *change + offset : INT64_MIN;   // a repeated hour: fixed times not again
                s = *change;
            }
            return nullopt;
        }
    }

    auto cron::next(const datetime& after) const noexcept -> optional<datetime> {
        const detail::ZoneData& z = detail::ZoneAccess::data(_zone);
        int64_t s = detail::floor_div(after.unix_nano(), detail::NanosPerSecond);
        if (auto t = _f.next_instant(z, s)) {
            return datetime::from_unix(*t, _zone);
        }
        return nullopt;
    }

    auto cron::next(const datetime& after, size_t count) const noexcept -> vector<datetime> {
        vector<datetime> out;
        out.reserve(sgcl::detail::IngressReserve{.declared = count, .slack = 64}.initial());   // a count from input is not reserved whole: the times may end long before it
        const detail::ZoneData& z = detail::ZoneAccess::data(_zone);
        int64_t s = detail::floor_div(after.unix_nano(), detail::NanosPerSecond);
        for (size_t i = 0; i < count; ++i) {
            auto t = _f.next_instant(z, s);
            if (!t) {
                break;
            }
            out.push_back(datetime::from_unix(*t, _zone));
            s = *t;
        }
        return out;
    }

    bool cron::matches(const datetime& t) const noexcept {
        int64_t s = detail::floor_div(t.unix_nano(), detail::NanosPerSecond);
        const detail::ZoneData& z = detail::ZoneAccess::data(_zone);
        auto n = _f.next_instant(z, s - 1);
        return n && *n == s;
    }

    namespace detail {
        auto CronParser::read(CronFields& f) noexcept -> optional<error> {
            size_t i = _skip(0);
            if (i < _n && _s[i] == '@') {
                return _name(i, f);
            }
            size_t starts[7];
            size_t ends[7];
            int count = 0;
            while (i < _n) {
                if (count == 6) {
                    return error("a cron expression has 5 or 6 fields", i);
                }
                starts[count] = i;
                while (i < _n && !_space(_s[i])) {
                    ++i;
                }
                ends[count++] = i;
                i = _skip(i);
            }
            if (count < 5) {
                return error("a cron expression has 5 or 6 fields", _n);
            }
            int k = 0;
            if (count == 6) {
                if (auto e = _field(starts[0], ends[0], 0, 59, Plain, f.seconds)) {
                    return e;
                }
                k = 1;
            } else {
                f.seconds = 1;
            }
            if (auto e = _field(starts[k], ends[k], 0, 59, Plain, f.minutes)) {
                return e;
            }
            uint64_t bits = 0;
            if (auto e = _field(starts[k + 1], ends[k + 1], 0, 23, Plain, bits)) {
                return e;
            }
            f.hours = uint32_t(bits);
            f.fixed = _s[starts[k]] != '*' && _s[starts[k + 1]] != '*';
            bits = 0;
            if (auto e = _day_field(starts[k + 2], ends[k + 2], f)) {
                return e;
            }
            if (auto e = _field(starts[k + 3], ends[k + 3], 1, 12, Months, bits)) {
                return e;
            }
            f.months = uint16_t(bits);
            if (auto e = _weekday_field(starts[k + 4], ends[k + 4], f)) {
                return e;
            }
            return nullopt;
        }

        size_t CronParser::_skip(size_t i) const noexcept {
            while (i < _n && _space(_s[i])) {
                ++i;
            }
            return i;
        }

        auto CronParser::_name(size_t i, CronFields& f) const noexcept -> optional<error> {
            size_t e = i;
            while (e < _n && !_space(_s[e])) {
                ++e;
            }
            if (_skip(e) != _n) {
                return error("a named cron expression is one word", _skip(e));
            }
            char w[12] = {};
            size_t len = e - i;
            if (len < sizeof w) {
                for (size_t k = 0; k < len; ++k) {
                    w[k] = _lower(_s[i + k]);
                }
            }
            auto is = [&](const char* name) {
                return len < sizeof w && std::string_view(w, len) == name;
            };
            f = CronFields{};
            f.seconds = 1;
            f.minutes = 1;
            f.hours = 1;
            f.days = ~uint32_t(1);
            f.months = uint16_t(0x1FFE);
            f.weekdays = 0x7F;
            f.day_star = true;
            f.weekday_star = true;
            f.fixed = true;
            if (is("@yearly") || is("@annually")) {
                f.days = 1u << 1;
                f.months = 1u << 1;
                f.day_star = false;
            } else if (is("@monthly")) {
                f.days = 1u << 1;
                f.day_star = false;
            } else if (is("@weekly")) {
                f.weekdays = 1;
                f.weekday_star = false;
            } else if (is("@daily") || is("@midnight")) {
            } else if (is("@hourly")) {
                f.hours = 0xFFFFFF;
                f.fixed = false;
            } else {
                return error("an unknown cron name", i);
            }
            return nullopt;
        }

        auto CronParser::_value(size_t& i, size_t end, Names names, int& v) const noexcept -> optional<error> {
            if (i < end && _s[i] >= '0' && _s[i] <= '9') {
                v = 0;
                size_t start = i;
                while (i < end && _s[i] >= '0' && _s[i] <= '9') {
                    if (i - start >= 4) {
                        return error("a number too large for a cron field", start);
                    }
                    v = v * 10 + (_s[i++] - '0');
                }
                return nullopt;
            }
            if (names != Plain && i + 3 <= end) {
                static constexpr const char* MonthNames[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
                static constexpr const char* DayNames[] = {"sun", "mon", "tue", "wed", "thu", "fri", "sat"};
                char w[3] = {_lower(_s[i]), _lower(_s[i + 1]), _lower(_s[i + 2])};
                if (names == Months) {
                    for (int k = 0; k < 12; ++k) {
                        if (std::string_view(w, 3) == MonthNames[k]) {
                            v = k + 1;
                            i += 3;
                            return nullopt;
                        }
                    }
                } else {
                    for (int k = 0; k < 7; ++k) {
                        if (std::string_view(w, 3) == DayNames[k]) {
                            v = k;
                            i += 3;
                            return nullopt;
                        }
                    }
                }
            }
            return error(names == Plain ? "a number expected in a cron field" : "a number or a name expected in a cron field", i);
        }

        auto CronParser::_range(size_t i, size_t end, int lo, int hi, Names names, uint64_t& bits) const noexcept -> optional<error> {
            int a = lo, b = hi, step = 1;
            size_t at = i;
            bool single = false;
            if (i < end && _s[i] == '*') {
                ++i;
            } else {
                if (auto e = _value(i, end, names, a)) {
                    return e;
                }
                b = a;
                single = true;
                if (i < end && _s[i] == '-') {
                    single = false;
                    ++i;
                    if (auto e = _value(i, end, names, b)) {
                        return e;
                    }
                }
                if (a < lo || a > hi || b < lo || b > hi) {
                    return error("a value out of the cron field's range", at);
                }
                if (b < a) {
                    return error("a cron range backwards", at);
                }
            }
            if (i < end && _s[i] == '/') {
                size_t s = ++i;
                if (auto e = _value(i, end, Plain, step)) {
                    return e;
                }
                if (step == 0) {
                    return error("a cron step of zero", s);
                }
                if (single) {   // a/n: from a to the end
                    b = hi;
                }
            }
            if (i != end) {
                return error("an unexpected character in a cron field", i);
            }
            for (int v = a; v <= b; v += step) {
                bits |= uint64_t(1) << v;
            }
            return nullopt;
        }

        auto CronParser::_field(size_t i, size_t end, int lo, int hi, Names names, uint64_t& bits) const noexcept -> optional<error> {
            bits = 0;
            while (i <= end) {
                size_t e = i;
                while (e < end && _s[e] != ',') {
                    ++e;
                }
                if (e == i) {
                    return error("an empty item in a cron field", i);
                }
                if (auto err = _range(i, e, lo, hi, names, bits)) {
                    return err;
                }
                i = e + 1;
            }
            return nullopt;
        }

        auto CronParser::_day_field(size_t i, size_t end, CronFields& f) const noexcept -> optional<error> {
            f.day_star = _s[i] == '*' || (end - i == 1 && _s[i] == '?');
            if (end - i == 1 && _s[i] == '?') {
                f.days = ~uint32_t(1);
                return nullopt;
            }
            uint64_t bits = 0;
            while (i <= end) {
                size_t e = i;
                while (e < end && _s[e] != ',') {
                    ++e;
                }
                if (e == i) {
                    return error("an empty item in a cron field", i);
                }
                char first = _lower(_s[i]);
                char last = _lower(_s[e - 1]);
                if (first == 'l') {   // L, L-n, LW
                    if (e - i == 1) {
                        f.before_last |= 1;
                    } else if (e - i == 2 && last == 'w') {
                        f.last_weekday = true;
                    } else if (_s[i + 1] == '-') {
                        size_t k = i + 2;
                        int n = 0;
                        if (auto err = _value(k, e, Plain, n)) {
                            return err;
                        }
                        if (k != e || n > 30) {
                            return error("L-n takes n from 0 to 30", i);
                        }
                        f.before_last |= 1u << n;
                    } else {
                        return error("an unexpected character in a cron field", i + 1);
                    }
                } else if (last == 'w') {   // nW
                    size_t k = i;
                    int n = 0;
                    if (auto err = _value(k, e, Plain, n)) {
                        return err;
                    }
                    if (k != e - 1 || n < 1 || n > 31) {
                        return error("nW takes a day from 1 to 31", i);
                    }
                    f.nearest |= 1u << n;
                } else if (auto err = _range(i, e, 1, 31, Plain, bits)) {
                    return err;
                }
                i = e + 1;
            }
            f.days = uint32_t(bits);
            return nullopt;
        }

        auto CronParser::_weekday_field(size_t i, size_t end, CronFields& f) const noexcept -> optional<error> {
            f.weekday_star = _s[i] == '*' || (end - i == 1 && _s[i] == '?');
            if (end - i == 1 && _s[i] == '?') {
                f.weekdays = 0x7F;
                return nullopt;
            }
            uint64_t bits = 0;
            while (i <= end) {
                size_t e = i;
                while (e < end && _s[e] != ',') {
                    ++e;
                }
                if (e == i) {
                    return error("an empty item in a cron field", i);
                }
                size_t hash = i;
                while (hash < e && _s[hash] != '#') {
                    ++hash;
                }
                if (hash < e) {   // n#k
                    size_t k = i;
                    int d = 0, nth = 0;
                    if (auto err = _value(k, hash, Weekdays, d)) {
                        return err;
                    }
                    size_t j = hash + 1;
                    if (auto err = _value(j, e, Plain, nth)) {
                        return err;
                    }
                    if (k != hash || j != e || d > 7 || nth < 1 || nth > 5) {
                        return error("n#k takes a day of the week and k from 1 to 5", i);
                    }
                    f.nth |= uint64_t(1) << ((d % 7) * 8 + nth);
                } else if (e - i >= 2 && _lower(_s[e - 1]) == 'l') {   // nL
                    size_t k = i;
                    int d = 0;
                    if (auto err = _value(k, e - 1, Weekdays, d)) {
                        return err;
                    }
                    if (k != e - 1 || d > 7) {
                        return error("nL takes a day of the week", i);
                    }
                    f.last_of |= uint8_t(1u << (d % 7));
                } else if (auto err = _range(i, e, 0, 7, Weekdays, bits)) {
                    return err;
                }
                i = e + 1;
            }
            if (bits >> 7 & 1) {   // 7 is Sunday
                bits |= 1;
            }
            f.weekdays = uint8_t(bits & 0x7F);
            return nullopt;
        }
    }

    expected<cron, error> cron::parse(const string& expression, const time::zone& z) noexcept {
        detail::CronFields f;
        if (auto e = detail::CronParser(expression.as_string_view()).read(f)) {
            return unexpected(*e);
        }
        return detail::CronAccess::make(f, expression, z);
    }

    namespace detail {
        async::task<bool> cron_wait_until(datetime when, async::stop_token stop) {
            for (;;) {
                duration d = when - now();
                if (d <= duration::zero()) {
                    co_return true;
                }
                if (stop.stop_possible()) {
                    if (co_await async::select(async::timeout(d, [] {}), stop.on_stop([] {})) == 1) {
                        co_return false;
                    }
                } else {
                    co_await async::sleep(d);
                }
            }
        }
    }
}
