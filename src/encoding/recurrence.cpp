//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/recurrence.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/work_budget.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/recurrence.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    recurrence::recurrence(string_view text)
    : recurrence(parse(text).value()) {
    }

    namespace detail {
        RecurrenceEngine::RecurrenceEngine(const RecurrenceData& r, int64_t start_wall, bool date_only) noexcept
        : _r(r), _start(start_wall), _date_only(date_only) {
            RecCivil c = rec_civil(rec_floor_div(start_wall, 86400));
            int64_t sod = start_wall - rec_floor_div(start_wall, 86400) * 86400;
            _sy = c.y;
            _sm = c.m;
            _sd = c.d;
            _sh = int(sod / 3600);
            _smi = int(sod / 60 % 60);
            _ss = int(sod % 60);
            _wkst = int(r.wkst);
            // the defaults of the day (RFC 5545 §3.3.10: what DTSTART gives
            // when no BY part says)
            bool day_parts = !r.by_week_no.empty() || !r.by_year_day.empty() || !r.by_month_day.empty() || !r.by_day.empty();
            if (!day_parts) {
                if (r.freq == recurrence::frequency::yearly) {
                    if (r.by_month.empty()) {
                        _months.push_back(_sm);
                    }
                    _month_days.push_back(_sd);
                } else if (r.freq == recurrence::frequency::monthly) {
                    _month_days.push_back(_sd);
                } else if (r.freq == recurrence::frequency::weekly) {
                    _weekdays.push_back({rec_weekday(rec_days(_sy, _sm, _sd)), 0});
                }
            }
            for (int m : r.by_month) {
                _months.push_back(m);
            }
            for (int d : r.by_month_day) {
                _month_days.push_back(d);
            }
            for (auto& w : r.by_day) {
                _weekdays.push_back({int(w.day), w.ordinal});
            }
            _hours = r.by_hour.empty() ? std::vector<int>{_sh} : std::vector<int>(r.by_hour.begin(), r.by_hour.end());
            _minutes = r.by_minute.empty() ? std::vector<int>{_smi} : std::vector<int>(r.by_minute.begin(), r.by_minute.end());
            _seconds = r.by_second.empty() ? std::vector<int>{_ss} : std::vector<int>(r.by_second.begin(), r.by_second.end());
            std::sort(_hours.begin(), _hours.end());
            std::sort(_minutes.begin(), _minutes.end());
            std::sort(_seconds.begin(), _seconds.end());
            _hours.erase(std::unique(_hours.begin(), _hours.end()), _hours.end());
            _minutes.erase(std::unique(_minutes.begin(), _minutes.end()), _minutes.end());
            _seconds.erase(std::unique(_seconds.begin(), _seconds.end()), _seconds.end());
            // every list once, each value once: a rule's text may repeat a
            // value without end (BYHOUR=0,0,0,...), and each day or period
            // tested against the raw list cost its length every time. The
            // lists of the day each hold a few hundred values at most then;
            // hours, minutes and seconds are bit masks
            auto unique = [](std::vector<int>& v) {
                std::sort(v.begin(), v.end());
                v.erase(std::unique(v.begin(), v.end()), v.end());
            };
            unique(_months);
            unique(_month_days);
            _year_days.assign(r.by_year_day.begin(), r.by_year_day.end());
            unique(_year_days);
            _week_nos.assign(r.by_week_no.begin(), r.by_week_no.end());
            unique(_week_nos);
            _set_positions.assign(r.by_set_pos.begin(), r.by_set_pos.end());
            unique(_set_positions);
            std::sort(_weekdays.begin(), _weekdays.end(), [](const Weekday& a, const Weekday& b) {
                return a.day != b.day ? a.day < b.day : a.ordinal < b.ordinal;
            });
            _weekdays.erase(std::unique(_weekdays.begin(), _weekdays.end(), [](const Weekday& a, const Weekday& b) {
                                return a.day == b.day && a.ordinal == b.ordinal;
                            }),
                            _weekdays.end());
            // the lists of the day as bit masks too: a day tested in O(1),
            // not against up to 732 year days, 106 week numbers and 62
            // month days in turn (a YEARLY period tests 366 days)
            for (int m : _months) {
                _month_mask |= uint16_t(1u << (m & 15));
            }
            for (int d : _month_days) {
                (d > 0 ? _month_day_pos : _month_day_neg) |= uint32_t(1) << ((d > 0 ? d : -d) & 31);
            }
            for (int d : _year_days) {
                const int a = (d > 0 ? d : -d) & 511;
                if (a < 384) {
                    (d > 0 ? _year_day_pos : _year_day_neg)[a >> 6] |= uint64_t(1) << (a & 63);
                }
            }
            for (int w : _week_nos) {
                (w > 0 ? _week_no_pos : _week_no_neg) |= uint64_t(1) << ((w > 0 ? w : -w) & 63);
            }
            for (const Weekday& w : _weekdays) {
                const int day = w.day & 7;
                if (w.ordinal == 0) {
                    _weekday_any |= uint8_t(1u << day);
                } else {
                    (w.ordinal > 0 ? _weekday_pos : _weekday_neg)[day] |= uint64_t(1) << ((w.ordinal > 0 ? w.ordinal : -w.ordinal) & 63);
                }
            }
            for (int h : r.by_hour) {
                _hour_mask |= uint32_t(1) << (h & 31);
            }
            for (int m : r.by_minute) {
                _minute_mask |= uint64_t(1) << (m & 63);
            }
            for (int x : r.by_second) {
                _second_mask |= uint64_t(1) << (x & 63);
            }
        }

        bool RecurrenceEngine::uniform() const noexcept {
            using fr = recurrence::frequency;
            return (_r.freq == fr::secondly || _r.freq == fr::minutely || _r.freq == fr::hourly || _r.freq == fr::daily || _r.freq == fr::weekly) &&
                   _r.by_second.empty() && _r.by_minute.empty() && _r.by_hour.empty() && _r.by_day.empty() && _r.by_month_day.empty() &&
                   _r.by_year_day.empty() && _r.by_week_no.empty() && _r.by_month.empty() && _r.by_set_pos.empty();
        }

        bool RecurrenceEngine::_charge(uint64_t n) const noexcept {
            if (_budget && !_budget->spend(n)) {
                _spent = true;
                return false;
            }
            return true;
        }

        bool RecurrenceEngine::_day_ok(int64_t day) const noexcept {
            RecCivil c = rec_civil(day);
            if (!_months.empty() && !((_month_mask >> c.m) & 1)) {
                return false;
            }
            if (!_month_days.empty()) {
                const int md = rec_month_days(c.y, c.m);
                if (!((_month_day_pos >> c.d) & 1) && !((_month_day_neg >> (md - c.d + 1)) & 1)) {
                    return false;
                }
            }
            if (!_year_days.empty()) {
                const int yd = int(day - rec_days(c.y, 1, 1)) + 1;
                const int yl = rec_leap(c.y) ? 366 : 365;
                if (!_bit(_year_day_pos, yd) && !_bit(_year_day_neg, yl - yd + 1)) {
                    return false;
                }
            }
            if (!_week_nos.empty()) {
                int wy = c.y;
                int64_t w1 = rec_week1(wy, _wkst);
                if (day < w1) {
                    w1 = rec_week1(--wy, _wkst);
                } else if (day >= rec_week1(wy + 1, _wkst)) {
                    w1 = rec_week1(++wy, _wkst);
                }
                const int wn = int((day - w1) / 7) + 1;
                const int weeks = int((rec_week1(wy + 1, _wkst) - w1) / 7);
                // the period of a YEARLY rule is the week-year
                if (!((_week_no_pos >> wn) & 1) && !((_week_no_neg >> (weeks - wn + 1)) & 1)) {
                    return false;
                }
            }
            if (!_weekdays.empty()) {
                const int wd = rec_weekday(day);
                if ((_weekday_any >> wd) & 1) {
                    return true;
                }
                if (!_weekday_pos[wd] && !_weekday_neg[wd]) {
                    return false;
                }
                const bool in_month = _r.freq == recurrence::frequency::monthly || (_r.freq == recurrence::frequency::yearly && !_r.by_month.empty());
                int n, last;
                if (in_month) {
                    n = (c.d - 1) / 7 + 1;
                    last = (rec_month_days(c.y, c.m) - c.d) / 7 + 1;
                } else {
                    const int yd = int(day - rec_days(c.y, 1, 1)) + 1;
                    const int yl = rec_leap(c.y) ? 366 : 365;
                    n = (yd - 1) / 7 + 1;
                    last = (yl - yd) / 7 + 1;
                }
                if (!((_weekday_pos[wd] >> n) & 1) && !((_weekday_neg[wd] >> last) & 1)) {
                    return false;
                }
            }
            return true;
        }

        int64_t RecurrenceEngine::_next_allowed(int64_t p, int64_t d) const noexcept {
            using fr = recurrence::frequency;
            if (!_day_ok(d)) {
                return (d + 1) * 86400;
            }
            const int64_t sod = p - d * 86400;
            const int h = int(sod / 3600), mi = int(sod / 60 % 60);
            if (_hour_mask && !((_hour_mask >> h) & 1)) {
                const uint32_t later = h + 1 < 32 ? _hour_mask >> (h + 1) << (h + 1) : 0;
                return later ? d * 86400 + int64_t(std::countr_zero(later)) * 3600 : (d + 1) * 86400;
            }
            if (_r.freq != fr::hourly && _minute_mask && !((_minute_mask >> mi) & 1)) {
                const uint64_t later = mi + 1 < 64 ? _minute_mask >> (mi + 1) << (mi + 1) : 0;
                const int64_t hour = d * 86400 + int64_t(h) * 3600;
                return later && std::countr_zero(later) < 60 ? hour + int64_t(std::countr_zero(later)) * 60 : hour + 3600;
            }
            return p;
        }

        bool rec_moment(std::string_view s, RecMoment& m) noexcept {
            auto digits = [&](size_t at, size_t n) {
                if (at + n > s.size()) {
                    return -1;
                }
                int v = 0;
                for (size_t i = 0; i < n; ++i) {
                    char c = s[at + i];
                    if (c < '0' || c > '9') {
                        return -1;
                    }
                    v = v * 10 + (c - '0');
                }
                return v;
            };
            int y = digits(0, 4), mo = digits(4, 2), d = digits(6, 2);
            if (y < 0 || mo < 1 || mo > 12 || d < 1 || d > rec_month_days(y, mo)) {
                return false;
            }
            int64_t days = rec_days(y, mo, d);
            if (s.size() == 8) {
                m = {days * 86400, false, true};
                return true;
            }
            if (s.size() < 15 || s[8] != 'T') {
                return false;
            }
            int h = digits(9, 2), mi = digits(11, 2), sec = digits(13, 2);
            if (h < 0 || h > 23 || mi < 0 || mi > 59 || sec < 0 || sec > 60) {
                return false;
            }
            bool z = s.size() == 16 && s[15] == 'Z';
            if (s.size() != 15 && !z) {
                return false;
            }
            m = {days * 86400 + h * 3600 + mi * 60 + std::min(sec, 59), z, false};
            return true;
        }

        // Of the walls kept, those of the limit earliest distinct instants,
        // in the walls' order: the count of their instants and the latest
        // (rec_expand, when the walls a skip brings back make twice limit)
        static SGCL_COLD void rec_keep_earliest(std::vector<int64_t>& out, size_t limit, const RecResolve& resolve, size_t& rising,
                                                             int64_t& latest) {
            std::vector<std::pair<int64_t, int64_t>> by_instant;   // (instant, wall)
            by_instant.reserve(out.size());
            for (int64_t w : out) {
                by_instant.push_back({resolve(w), w});
            }
            std::sort(by_instant.begin(), by_instant.end());
            by_instant.erase(std::unique(by_instant.begin(), by_instant.end(), [](const auto& a, const auto& b) { return a.first == b.first; }),
                             by_instant.end());
            if (by_instant.size() > limit) {
                by_instant.resize(limit);
            }
            out.clear();
            for (const auto& [at, w] : by_instant) {
                out.push_back(w);
            }
            std::sort(out.begin(), out.end());
            rising = by_instant.size();
            latest = by_instant.empty() ? INT64_MIN : by_instant.back().first;
        }

        std::vector<int64_t> rec_expand(const RecurrenceData& r, int64_t start_wall, bool date_only, const RecResolve& resolve, int64_t from,
                                               int64_t to, size_t limit, sgcl::detail::WorkBudget& budget, int64_t* before,
                                               int64_t margin, const RecExcluded* excluded) {
            std::vector<int64_t> out;
            if (limit == 0) {
                return out;
            }
            // What is kept of the walls in the range: once `rising` of them
            // (each an instant later than every one kept before it, so all
            // distinct) number limit, a wall whose instant is later than
            // the latest of them cannot be among the limit earliest, and is
            // walked, not kept; the walls whose instants come back (a
            // skip's) are kept, and when they make out twice limit, the
            // walls of the limit earliest distinct instants are kept of it
            size_t in_range = 0;   // the walls in the range, kept or not: limit of them start the day on
            size_t rising = 0;
            int64_t latest = INT64_MIN;
            const size_t compact_at = limit > SIZE_MAX / 2 ? SIZE_MAX : 2 * limit;
            RecMoment until;
            bool has_until = !r.until.empty() && rec_moment(r.until.as_string_view(), until);
            // a wall margin and more before an instant is before it: such a
            // wall needs no instant to be compared, and the zone's clock is
            // not asked for it
            const int64_t from_wall = from > INT64_MIN / 2 ? from - margin : INT64_MIN;
            const int64_t until_wall = has_until && until.utc ? until.wall - 2 * 86400 : INT64_MIN;
            // walls are made in order, their instants not: a wall a zone's
            // spring skips moves on by the skip, past the instants of the
            // walls after it (Warsaw 1979: 01:44 is 00:44 UTC, 02:18 is
            // 00:18), and lands on another's. Past to, or past limit walls,
            // the walk goes on for the walls that may still give an earlier
            // instant: those up to a day on (no skip is longer; margin for a
            // resolver of one offset); the caller sorts them
            const int64_t after = std::min<int64_t>(margin, 86400 + 1);
            int64_t stop_wall = INT64_MAX;
            int64_t n = 0;
            auto take = [&](int64_t wall) {
                if (wall > stop_wall) {
                    return false;
                }
                if (has_until) {
                    if (until.utc && !date_only) {
                        if (wall >= until_wall && resolve(wall) > until.wall) {
                            return false;
                        }
                    } else if (until.date) {
                        if (rec_floor_div(wall, 86400) > rec_floor_div(until.wall, 86400)) {
                            return false;
                        }
                    } else if (wall > until.wall) {
                        return false;
                    }
                }
                ++n;
                if (r.count >= 0 && n > r.count) {
                    return false;
                }
                if (wall < from_wall) {
                    if (before) {
                        *before = wall;
                    }
                    return true;   // before from: counted, not kept
                }
                int64_t at = resolve(wall);
                if (at >= to) {
                    stop_wall = std::min(stop_wall, wall + after);   // passed over; a few walls more
                    return true;
                }
                if (at >= from) {
                    if (++in_range >= limit) {
                        stop_wall = std::min(stop_wall, wall + after);
                    }
                    if (excluded && (*excluded)(at)) {
                        return true;   // left out by the caller
                    }
                    if (at > latest) {
                        if (rising >= limit) {
                            return true;   // later than limit instants kept
                        }
                        latest = at;
                        ++rising;
                        out.push_back(wall);
                    } else {
                        out.push_back(wall);   // a skip's instant, earlier than the latest
                        if (out.size() >= compact_at) {
                            rec_keep_earliest(out, limit, resolve, rising, latest);
                        }
                    }
                } else if (before) {
                    *before = wall;
                }
                return true;
            };
            if (!take(start_wall)) {
                return out;
            }
            RecurrenceEngine e(r, start_wall, date_only);
            // the periods before from need not be made: the wall a day and
            // more before the instant (no offset is a day). Without COUNT
            // nothing before from counts; with COUNT, a rule whose every
            // period makes one instance (uniform) counts them by the
            // periods passed over, so FREQ=SECONDLY;COUNT=999999999 from
            // 1900 is not a walk of every second to the present
            const bool skip_ok = (r.count < 0 || e.uniform()) && from > INT64_MIN / 2;
            const int64_t skip = skip_ok ? from_wall : INT64_MIN;
            int64_t first_period = 0;
            // the periods past to make nothing in it: the wall a day and more after the instant
            e.run(skip, to < INT64_MAX / 2 ? to + 2 * 86400 : INT64_MAX, [&](int64_t wall) {
                if (first_period > 1) {
                    n += first_period - 1;   // the instances of the periods passed over, one each, start's own counted already
                    first_period = 0;
                }
                return take(wall);
            }, budget, &first_period);
            return out;
        }
    }

    bool operator==(const recurrence& a, const recurrence& b) noexcept {
        const auto& x = a._d();
        const auto& y = b._d();
        auto same = [](const vector<int>& p, const vector<int>& q) { return p.size() == q.size() && std::equal(p.begin(), p.end(), q.begin()); };
        return x.freq == y.freq && x.interval == y.interval && x.count == y.count && x.until == y.until && same(x.by_second, y.by_second) &&
               same(x.by_minute, y.by_minute) && same(x.by_hour, y.by_hour) && same(x.by_month_day, y.by_month_day) &&
               same(x.by_year_day, y.by_year_day) && same(x.by_week_no, y.by_week_no) && same(x.by_month, y.by_month) &&
               same(x.by_set_pos, y.by_set_pos) && x.by_day.size() == y.by_day.size() && std::equal(x.by_day.begin(), x.by_day.end(), y.by_day.begin()) &&
               x.wkst == y.wkst;
    }

    namespace detail {
        int rec_weekday_of(std::string_view s) noexcept {
            for (int i = 0; i < 7; ++i) {
                if (s == RecWeekdays[i]) {
                    return i + 1;
                }
            }
            return 0;
        }

        bool rec_int(std::string_view s, bool sign, int& out) noexcept {
            size_t i = 0;
            bool neg = false;
            if (sign && !s.empty() && (s[0] == '+' || s[0] == '-')) {
                neg = s[0] == '-';
                i = 1;
            }
            if (i == s.size() || s.size() - i > 9) {
                return false;
            }
            int v = 0;
            for (; i < s.size(); ++i) {
                if (s[i] < '0' || s[i] > '9') {
                    return false;
                }
                v = v * 10 + (s[i] - '0');
            }
            out = neg ? -v : v;
            return true;
        }
    }

    namespace {
        // A COUNT's or an INTERVAL's value, RFC 5545's 1*DIGIT: any number of
        // digits, leading zeros skipped, the value at most bound (the field's
        // type's largest). Digits, Past the bound, or NoNumber
        enum class RecCount : uint8_t { Digits, Past, NoNumber };

        RecCount rec_count(std::string_view s, uint64_t bound, uint64_t& out) noexcept {
            if (s.empty()) {
                return RecCount::NoNumber;
            }
            uint64_t v = 0;
            bool past = false;
            for (char c : s) {
                if (uint8_t(c - '0') > 9) {
                    return RecCount::NoNumber;
                }
                const uint64_t digit = uint64_t(c - '0');
                if (!past && v > (bound - digit) / 10) {
                    past = true;   // read on: a later character that is no digit makes it no number
                }
                v = past ? v : v * 10 + digit;
            }
            if (past) {
                return RecCount::Past;
            }
            out = v;
            return RecCount::Digits;
        }
    }

    expected<recurrence, recurrence::error> recurrence::parse(string_view text) noexcept {
        using detail::rec_int;
        auto fail_as = [&](errc code, size_t at, const std::string& why) {
            error e(code, at, string(why));
            return expected<recurrence, error>(unexpected<error>(std::move(e.locate(text))));
        };
        auto fail = [&](size_t at, const std::string& why) {
            return fail_as(errc::syntax, at, why);
        };
        auto d = make_tracked<detail::RecurrenceData>();
        std::string_view s = text;
        bool seen[14] = {};
        bool freq_seen = false;
        size_t at = 0;
        while (at <= s.size()) {
            size_t end = s.find(';', at);
            if (end == std::string_view::npos) {
                end = s.size();
            }
            std::string_view part = s.substr(at, end - at);
            size_t eq = part.find('=');
            if (eq == std::string_view::npos || eq == 0) {
                return fail(at, "a rule part that is no NAME=value");
            }
            std::string key(part.substr(0, eq));
            for (char& c : key) {
                c = c >= 'a' && c <= 'z' ? char(c - 32) : c;
            }
            std::string_view value = part.substr(eq + 1);
            std::string up(value);
            for (char& c : up) {
                c = c >= 'a' && c <= 'z' ? char(c - 32) : c;
            }
            static const char* const names[] = {"FREQ", "UNTIL", "COUNT", "INTERVAL", "BYSECOND", "BYMINUTE", "BYHOUR", "BYDAY",
                                                "BYMONTHDAY", "BYYEARDAY", "BYWEEKNO", "BYMONTH", "BYSETPOS", "WKST"};
            int which = -1;
            for (int i = 0; i < 14; ++i) {
                if (key == names[i]) {
                    which = i;
                }
            }
            size_t vat = at + eq + 1;
            if (which < 0) {
                if (key.size() > 2 && key[0] == 'X' && key[1] == '-') {
                    at = end + 1;   // an extension: passed over
                    continue;
                }
                return fail(at, "an unknown rule part " + key);
            }
            if (seen[which]) {
                return fail(at, "the rule part " + key + " given twice");
            }
            seen[which] = true;
            auto list = [&](vector<int>& out, int lo, int hi, bool sign) -> bool {
                size_t p = 0;
                while (p <= value.size()) {
                    size_t c = value.find(',', p);
                    if (c == std::string_view::npos) {
                        c = value.size();
                    }
                    int v;
                    if (!rec_int(value.substr(p, c - p), sign, v) || (v < 0 ? -v : v) < lo || (v < 0 ? -v : v) > hi || (!sign && v < 0)) {
                        return false;
                    }
                    out.push_back(v);
                    p = c + 1;
                }
                return true;
            };
            switch (which) {
                case 0: {
                    int f = -1;
                    for (int i = 0; i < 7; ++i) {
                        if (up == detail::RecFreqs[i]) {
                            f = i;
                        }
                    }
                    if (f < 0) {
                        return fail(vat, "an unknown FREQ");
                    }
                    d->freq = frequency(f);
                    freq_seen = true;
                    break;
                }
                case 1: {
                    detail::RecMoment m;
                    if (!detail::rec_moment(up, m)) {
                        return fail(vat, "an UNTIL that is no DATE or DATE-TIME");
                    }
                    d->until = string(up);
                    break;
                }
                case 2: {
                    // COUNT=0 is the grammar's (1*DIGIT; INTERVAL's text
                    // asks a positive integer, COUNT's does not): a rule
                    // of no instance
                    uint64_t v = 0;
                    switch (rec_count(value, uint64_t(INT64_MAX), v)) {
                        case RecCount::NoNumber:
                            return fail(vat, "a COUNT that is no number");
                        case RecCount::Past:
                            return fail_as(errc::limit_exceeded, vat, "a COUNT past 9223372036854775807");
                        case RecCount::Digits:
                            break;
                    }
                    d->count = int64_t(v);
                    break;
                }
                case 3: {
                    uint64_t v = 0;
                    switch (rec_count(value, uint64_t(INT32_MAX), v)) {
                        case RecCount::NoNumber:
                            return fail(vat, "an INTERVAL that is no positive number");
                        case RecCount::Past:
                            return fail_as(errc::limit_exceeded, vat, "an INTERVAL past 2147483647");
                        case RecCount::Digits:
                            break;
                    }
                    if (v < 1) {
                        return fail(vat, "an INTERVAL that is no positive number");
                    }
                    d->interval = int(v);
                    break;
                }
                case 4:
                    if (!list(d->by_second, 0, 60, false)) {
                        return fail(vat, "a BYSECOND past 0 to 60");
                    }
                    break;
                case 5:
                    if (!list(d->by_minute, 0, 59, false)) {
                        return fail(vat, "a BYMINUTE past 0 to 59");
                    }
                    break;
                case 6:
                    if (!list(d->by_hour, 0, 23, false)) {
                        return fail(vat, "a BYHOUR past 0 to 23");
                    }
                    break;
                case 7: {
                    size_t p = 0;
                    std::string_view u(up);
                    while (p <= u.size()) {
                        size_t c = u.find(',', p);
                        if (c == std::string_view::npos) {
                            c = u.size();
                        }
                        std::string_view item = u.substr(p, c - p);
                        if (item.size() < 2) {
                            return fail(vat + p, "a BYDAY that is no weekday");
                        }
                        int wd = detail::rec_weekday_of(item.substr(item.size() - 2));
                        int ord = 0;
                        if (!wd || (item.size() > 2 && (!rec_int(item.substr(0, item.size() - 2), true, ord) || ord == 0 || ord > 53 || ord < -53))) {
                            return fail(vat + p, "a BYDAY that is no [+-n]weekday");
                        }
                        d->by_day.push_back(weekday_rule{time::weekday(wd), ord});
                        p = c + 1;
                    }
                    break;
                }
                case 8:
                    if (!list(d->by_month_day, 1, 31, true)) {
                        return fail(vat, "a BYMONTHDAY past -31 to 31 or 0");
                    }
                    break;
                case 9:
                    if (!list(d->by_year_day, 1, 366, true)) {
                        return fail(vat, "a BYYEARDAY past -366 to 366 or 0");
                    }
                    break;
                case 10:
                    if (!list(d->by_week_no, 1, 53, true)) {
                        return fail(vat, "a BYWEEKNO past -53 to 53 or 0");
                    }
                    break;
                case 11:
                    if (!list(d->by_month, 1, 12, false)) {
                        return fail(vat, "a BYMONTH past 1 to 12");
                    }
                    break;
                case 12:
                    if (!list(d->by_set_pos, 1, 366, true)) {
                        return fail(vat, "a BYSETPOS past -366 to 366 or 0");
                    }
                    break;
                default: {
                    int wd = detail::rec_weekday_of(up);
                    if (!wd) {
                        return fail(vat, "a WKST that is no weekday");
                    }
                    d->wkst = time::weekday(wd);
                    break;
                }
            }
            at = end + 1;
        }
        if (!freq_seen) {
            return fail(0, "a rule without FREQ");
        }
        if (seen[1] && seen[2]) {
            return fail(0, "a rule of both UNTIL and COUNT");
        }
        using fr = frequency;
        if (!d->by_week_no.empty() && d->freq != fr::yearly) {
            return fail(0, "BYWEEKNO in a rule but YEARLY");
        }
        if (!d->by_year_day.empty() && (d->freq == fr::daily || d->freq == fr::weekly || d->freq == fr::monthly)) {
            return fail(0, "BYYEARDAY in a DAILY, WEEKLY or MONTHLY rule");
        }
        if (!d->by_month_day.empty() && d->freq == fr::weekly) {
            return fail(0, "BYMONTHDAY in a WEEKLY rule");
        }
        for (auto& w : d->by_day) {
            if (w.ordinal != 0 && ((d->freq != fr::monthly && d->freq != fr::yearly) || !d->by_week_no.empty())) {
                return fail(0, "a numbered BYDAY in a rule but MONTHLY and YEARLY, or with BYWEEKNO");
            }
        }
        if (!d->by_set_pos.empty() && !(seen[4] || seen[5] || seen[6] || seen[7] || seen[8] || seen[9] || seen[10] || seen[11])) {
            return fail(0, "BYSETPOS without another BY part");
        }
        recurrence r;
        r._data = std::move(d);
        return r;
    }

    string recurrence::to_string() const {
        const auto& d = _d();
        std::string out = "FREQ=";
        out += detail::RecFreqs[int(d.freq)];
        if (!d.until.empty()) {
            out += ";UNTIL=";
            out.append(d.until.as_string_view());
        }
        if (d.count >= 0) {
            out += ";COUNT=" + std::to_string(d.count);
        }
        if (d.interval != 1) {
            out += ";INTERVAL=" + std::to_string(d.interval);
        }
        auto list = [&](const char* name, const vector<int>& v) {
            if (v.empty()) {
                return;
            }
            out += ';';
            out += name;
            out += '=';
            for (size_t i = 0; i < v.size(); ++i) {
                out += (i ? "," : "") + std::to_string(v[i]);
            }
        };
        list("BYSECOND", d.by_second);
        list("BYMINUTE", d.by_minute);
        list("BYHOUR", d.by_hour);
        if (!d.by_day.empty()) {
            out += ";BYDAY=";
            for (size_t i = 0; i < d.by_day.size(); ++i) {
                if (i) {
                    out += ',';
                }
                if (d.by_day[i].ordinal) {
                    out += std::to_string(d.by_day[i].ordinal);
                }
                out += detail::RecWeekdays[int(d.by_day[i].day) - 1];
            }
        }
        list("BYMONTHDAY", d.by_month_day);
        list("BYYEARDAY", d.by_year_day);
        list("BYWEEKNO", d.by_week_no);
        list("BYMONTH", d.by_month);
        list("BYSETPOS", d.by_set_pos);
        if (d.wkst != time::weekday::monday) {
            out += ";WKST=";
            out += detail::RecWeekdays[int(d.wkst) - 1];
        }
        return string(out);
    }

    vector<time::datetime> recurrence::occurrences(const time::datetime& start, const time::datetime& from, const time::datetime& to, size_t limit) const {
        time::zone z = start.zone();
        int64_t wall = start.unix_seconds() + start.offset().nanoseconds() / 1000000000;
        int64_t frac = start.nanosecond();
        int64_t start_unix = start.unix_seconds();
        detail::RecResolve resolve = [&z, wall, start_unix](int64_t w) {
            if (w == wall) {
                return start_unix;   // the start as it is: the second of a time shown twice too
            }
            int64_t day = detail::rec_floor_div(w, 86400);
            int64_t sod = w - day * 86400;
            return time::date(std::chrono::sys_days(std::chrono::days(day))).at(int(sod / 3600), int(sod / 60 % 60), int(sod % 60), z).unix_seconds();
        };
        // whole seconds a second wider on each side, the exact bounds after
        sgcl::detail::WorkBudget budget = detail::rec_budget(limit);
        const size_t most = std::min(limit, detail::RecMostInstances);
        auto walls = detail::rec_expand(_d(), wall, false, resolve, from.unix_seconds() - 1, to.unix_seconds() + 1, most + 4, budget);
        // the instants in their order, each once: a wall a zone's spring
        // skips moves on by the skip, past the next walls' instants (in 1979
        // Warsaw skipped 01:00-02:00: BYHOUR=1,2 gave 01:50 as 00:50 UTC
        // before 02:24 as 00:24), and lands on another's
        std::vector<int64_t> ats;
        ats.reserve(walls.size());
        for (int64_t w : walls) {
            ats.push_back(resolve(w));
        }
        std::sort(ats.begin(), ats.end());
        ats.erase(std::unique(ats.begin(), ats.end()), ats.end());
        vector<time::datetime> out;
        for (int64_t at : ats) {
            time::datetime t = time::datetime::from_unix_nano(at * 1000000000 + frac, z);
            if (t >= from && t < to && out.size() < most) {
                out.push_back(t);
            }
        }
        return out;
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        int64_t rec_week1(int y, int wkst) noexcept {
            int64_t jan4 = rec_days(y, 1, 4);
            return jan4 - ((rec_weekday(jan4) - wkst + 7) % 7);
        }

        int64_t RecurrenceEngine::_period_floor(int64_t wall) const noexcept {
            using fr = recurrence::frequency;
            int64_t unit = _r.freq == fr::hourly ? 3600 : _r.freq == fr::minutely ? 60 : 1;
            return rec_floor_div(wall, unit) * unit;
        }

        sgcl::detail::WorkBudget rec_budget(size_t limit) noexcept {
            constexpr uint64_t Base = 4000000;
            return sgcl::detail::WorkBudget(Base + 16 * uint64_t(std::min(limit, RecMostInstances)));
        }
    }
}

namespace sgcl::inline v1::encoding {
    vector<time::datetime> recurrence::occurrences(const time::datetime& start, const time::datetime& from, const time::datetime& to) const {
        return occurrences(start, from, to, 100000);
    }
}
