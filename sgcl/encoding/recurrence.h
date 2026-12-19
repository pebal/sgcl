//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/encoding/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/work_budget.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/mixin/text.h>   // detail::array_text
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        struct RecurrenceData;
        struct RecurrenceAccess;
    }

    // A recurrence rule of iCalendar (RFC 5545 §3.3.10, an RRULE's value):
    // FREQ=WEEKLY;INTERVAL=2;BYDAY=MO,WE;COUNT=10. Immutable, one word
    // shared by copying. Read by parse, written by to_string; occurrences
    // expands it from a start, in the start's zone.
    class recurrence {
    public:
        using error = encoding::error;

        // FREQ: how far one period of the rule spans
        enum class frequency : uint8_t {
            secondly,
            minutely,
            hourly,
            daily,
            weekly,
            monthly,
            yearly
        };

        // A day of BYDAY: the weekday, and which of them in the month or the
        // year (1 the first, -1 the last), 0 for every one
        struct weekday_rule {
            time::weekday day = time::weekday::monday;
            int ordinal = 0;

            friend bool operator==(const weekday_rule&, const weekday_rule&) noexcept = default;
        };

        // FREQ=DAILY, nothing else
        recurrence() noexcept;

        // The rule of the text; bad_expected_access<encoding::error> for one
        // that is not one (a rule written in the program)
        SGCL_API explicit recurrence(string_view text);

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit recurrence(const char (&text)[N])
        : recurrence(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text (a std::string_view would take it and
        // read address 0): refused at compile time, as a literal 0 is
        recurrence(std::nullptr_t) = delete;

        // A rule's text: FREQ first or not, its parts in any order, each
        // once; the parts RFC 5545 forbids for a frequency (BYWEEKNO but in
        // YEARLY, BYYEARDAY in DAILY, WEEKLY and MONTHLY, BYMONTHDAY in
        // WEEKLY, a numbered BYDAY but in MONTHLY and YEARLY or with
        // BYWEEKNO) refused, COUNT and UNTIL together refused
        SGCL_API static expected<recurrence, error> parse(string_view text) noexcept;

        // The parts in RFC 5545's order: FREQ, UNTIL or COUNT, INTERVAL when
        // not 1, the BYs, WKST when not MO
        SGCL_API string to_string() const;

        frequency freq() const noexcept;
        int interval() const noexcept;
        optional<int64_t> count() const noexcept;
        optional<string> until() const noexcept;     // as written: a DATE or a DATE-TIME
        slice<const int> by_second() const noexcept;
        slice<const int> by_minute() const noexcept;
        slice<const int> by_hour() const noexcept;
        slice<const weekday_rule> by_day() const noexcept;
        slice<const int> by_month_day() const noexcept;
        slice<const int> by_year_day() const noexcept;
        slice<const int> by_week_no() const noexcept;
        slice<const int> by_month() const noexcept;
        slice<const int> by_set_pos() const noexcept;
        time::weekday week_start() const noexcept;

        // The instances from start on, in start's zone: start itself first
        // (the first instance, as DTSTART is, matching the rule or not),
        // then the times the rule makes after it; those at or after from
        // and before to, at most limit (100 000 without it). COUNT counts
        // from start, whatever from is; UNTIL in UTC (a Z) is an instant, a
        // local one the start zone's clock. A time the zone skips moves on
        // by the skip, one it shows twice is the first (RFC 5545 §3.3.5)
        SGCL_API vector<time::datetime> occurrences(const time::datetime& start, const time::datetime& from, const time::datetime& to) const;
        SGCL_API vector<time::datetime> occurrences(const time::datetime& start, const time::datetime& from, const time::datetime& to, size_t limit) const;

        // The same parts with the same values (UNTIL by its text)
        friend bool operator==(const recurrence& a, const recurrence& b) noexcept;

    private:
        friend struct detail::RecurrenceAccess;

        tracked_ptr<const detail::RecurrenceData> _data;

        const detail::RecurrenceData& _d() const noexcept;
    };

    namespace detail {
        struct RecurrenceData {
            recurrence::frequency freq = recurrence::frequency::daily;
            int interval = 1;
            int64_t count = -1;
            string until;
            vector<int> by_second, by_minute, by_hour, by_month_day, by_year_day, by_week_no, by_month, by_set_pos;
            vector<recurrence::weekday_rule> by_day;
            time::weekday wkst = time::weekday::monday;
        };

        // Days since 1970-01-01 and the civil fields of one
        SGCL_INLINE_HOT int64_t rec_days(int y, int m, int d) noexcept {
            return std::chrono::sys_days(std::chrono::year_month_day(std::chrono::year(y), std::chrono::month(unsigned(m)), std::chrono::day(unsigned(d))))
                .time_since_epoch()
                .count();
        }

        struct RecCivil {
            int y, m, d;
        };

        SGCL_INLINE_HOT RecCivil rec_civil(int64_t days) noexcept {
            std::chrono::year_month_day ymd{std::chrono::sys_days(std::chrono::days(days))};
            return {int(ymd.year()), int(unsigned(ymd.month())), int(unsigned(ymd.day()))};
        }

        SGCL_INLINE_HOT bool rec_leap(int y) noexcept {
            return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
        }

        SGCL_INLINE_HOT int rec_month_days(int y, int m) noexcept {
            static constexpr int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
            return days[m - 1] + (m == 2 && rec_leap(y));
        }

        // ISO weekday of a day number: 1 Monday .. 7 Sunday
        SGCL_INLINE_HOT int rec_weekday(int64_t days) noexcept {
            int64_t w = (days + 3) % 7;   // 1970-01-01 was a Thursday
            if (w < 0) {
                w += 7;
            }
            return int(w) + 1;
        }

        SGCL_INLINE_HOT int64_t rec_floor_div(int64_t a, int64_t b) noexcept {
            int64_t q = a / b;
            return q - ((a % b != 0) && ((a < 0) != (b < 0)));
        }

        // The first day of week 1 of a year: the week (starting on wkst)
        // with at least four days of the year (RFC 5545's BYWEEKNO)
        SGCL_API int64_t rec_week1(int y, int wkst) noexcept;

        // A wall clock's instant: the clock's seconds since 1970 to Unix seconds
        using RecResolve = std::function<int64_t(int64_t)>;

        class RecurrenceEngine {
        public:
            SGCL_API RecurrenceEngine(const RecurrenceData& r, int64_t start_wall, bool date_only) noexcept;

            // Whether every period makes one instance (its candidate after
            // start): a rule of SECONDLY to WEEKLY without a BY part, whose
            // instances are counted by the periods alone
            SGCL_API bool uniform() const noexcept;

            // The rule's wall times after start (not start itself), in order:
            // f(wall) false stops. Periods with no candidate in a row past
            // 10^7 stop it too (a rule that makes nothing, FEB 30). Every
            // period and every candidate is a step of budget, and the walk
            // stops when it is spent (a rule of a few bytes walked for hours
            // otherwise). A period's candidates go to f as they are made,
            // in order, none held (a YEARLY rule with every hour, minute and
            // second is 31.6 million of them); with BYSETPOS the first and
            // the last 366 of a period are held, which every position
            // reaches. first_period, when given, is the index of the period
            // the walk began at (0: start's own)
            template<class F>
            void run(int64_t skip_before_wall, int64_t stop_after_wall, F&& f, sgcl::detail::WorkBudget& budget, int64_t* first_period = nullptr) {
                using fr = recurrence::frequency;
                int64_t interval = _r.interval;
                int64_t start_day = rec_floor_div(_start, 86400);
                // the period index of skip_before_wall: periods ending before it passed over
                int64_t k = 0;
                if (skip_before_wall > _start) {
                    int64_t target = 0, base = 0;
                    switch (_r.freq) {
                        case fr::yearly: base = _sy; target = rec_civil(rec_floor_div(skip_before_wall, 86400)).y; break;
                        case fr::monthly: {
                            RecCivil t = rec_civil(rec_floor_div(skip_before_wall, 86400));
                            base = int64_t(_sy) * 12 + _sm - 1;
                            target = int64_t(t.y) * 12 + t.m - 1;
                            break;
                        }
                        case fr::weekly: base = _week_start(start_day); target = rec_floor_div(skip_before_wall, 86400); break;
                        case fr::daily: base = start_day; target = rec_floor_div(skip_before_wall, 86400); break;
                        default: base = _period_floor(_start); target = skip_before_wall; break;
                    }
                    int64_t unit = _r.freq == fr::weekly ? 7 : _r.freq == fr::hourly ? 3600 : _r.freq == fr::minutely ? 60 : 1;
                    k = std::max<int64_t>(0, rec_floor_div(target - base, unit * interval) - 1);
                }
                if (first_period) {
                    *first_period = k;
                }
                // BYSETPOS: the first and the last `keep` candidates of a period
                _budget = &budget;
                _spent = false;
                const bool set_pos = !_set_positions.empty();
                size_t keep = 0;
                for (int pos : _set_positions) {
                    keep = std::max(keep, size_t(pos < 0 ? -int64_t(pos) : int64_t(pos)));
                }
                keep = std::max<size_t>(keep, 1);
                std::vector<int64_t> head, ring(set_pos ? keep : 0), kept;
                size_t total = 0;
                bool stopped = false;
                bool any = false;
                auto emit = [&](int64_t c) -> bool {
                    if (set_pos) {
                        if (head.size() < keep) {
                            head.push_back(c);
                        }
                        ring[total % keep] = c;
                        ++total;
                        return true;
                    }
                    if (c <= _start) {
                        return true;
                    }
                    any = true;
                    if (!f(c)) {
                        stopped = true;
                        return false;
                    }
                    return true;
                };
                int64_t empty = 0;
                for (;; ++k) {
                    if (!budget.spend()) {
                        return;
                    }
                    head.clear();
                    total = 0;
                    any = false;
                    bool past = false;
                    switch (_r.freq) {
                        case fr::yearly: {
                            int64_t y = _sy + k * interval;
                            if (y > 9999 || (y - 1 > -32767 && rec_days(int(y - 1), 12, 20) * 86400 > stop_after_wall)) {
                                return;
                            }
                            _year(int(y), emit);
                            break;
                        }
                        case fr::monthly: {
                            int64_t mi = int64_t(_sy) * 12 + (_sm - 1) + k * interval;
                            int64_t y = mi / 12;
                            if (y > 9999 || rec_days(int(y), int(mi % 12) + 1, 1) * 86400 > stop_after_wall) {
                                return;
                            }
                            _month(int(y), int(mi % 12) + 1, emit);
                            break;
                        }
                        case fr::weekly: {
                            int64_t w = _week_start(start_day) + k * 7 * interval;
                            if (w > rec_days(9999, 12, 31) || w * 86400 > stop_after_wall) {
                                return;
                            }
                            if (!_charge(7)) {   // its days, tested in turn
                                return;
                            }
                            for (int64_t d = w; d < w + 7; ++d) {
                                if (_day_ok(d) && !_times(d, emit)) {
                                    break;
                                }
                            }
                            break;
                        }
                        case fr::daily: {
                            int64_t d = start_day + k * interval;
                            if (d > rec_days(9999, 12, 31) || d * 86400 > stop_after_wall) {
                                return;
                            }
                            if (_day_ok(d)) {
                                _times(d, emit);
                            }
                            break;
                        }
                        default: {
                            int64_t unit = _r.freq == fr::hourly ? 3600 : _r.freq == fr::minutely ? 60 : 1;
                            int64_t p = _period_floor(_start) + k * unit * interval;
                            int64_t d = rec_floor_div(p, 86400);
                            if (d > rec_days(9999, 12, 31) || p > stop_after_wall) {
                                return;
                            }
                            // a period whose day, hour or minute the rule
                            // does not take makes nothing: on to the first
                            // period of the next day, hour or minute it may
                            // take (the same instances; a rule of one minute
                            // a day walked the 1439 others a period each)
                            const int64_t next = _next_allowed(p, d);
                            if (next > p) {
                                int64_t base = _period_floor(_start);
                                int64_t nk = rec_floor_div(next - base + unit * interval - 1, unit * interval);
                                k = std::max(k, nk - 1);
                                past = true;
                                break;
                            }
                            _sub_daily(p, emit);
                            break;
                        }
                    }
                    if (stopped || _spent) {
                        return;
                    }
                    if (set_pos && !past && total) {
                        // the positions of the period's candidates, in order
                        const int64_t n = int64_t(total);
                        const size_t held = std::min(total, keep);
                        kept.clear();
                        for (int pos : _set_positions) {
                            const int64_t i = pos > 0 ? pos - 1 : n + pos;
                            if (i < 0 || i >= n) {
                                continue;
                            }
                            if (size_t(i) < head.size()) {
                                kept.push_back(head[size_t(i)]);
                            } else if (size_t(i) >= total - held) {
                                kept.push_back(ring[size_t(i) % keep]);
                            }
                        }
                        std::sort(kept.begin(), kept.end());
                        kept.erase(std::unique(kept.begin(), kept.end()), kept.end());
                        for (int64_t c : kept) {
                            if (c <= _start) {
                                continue;
                            }
                            any = true;
                            if (!f(c)) {
                                return;
                            }
                        }
                    }
                    if (any) {
                        empty = 0;
                    } else if (++empty > 10000000) {
                        return;
                    }
                }
            }

        private:
            struct Weekday {
                int day;
                int ordinal;
            };

            const RecurrenceData& _r;
            int64_t _start;
            bool _date_only;
            int _sy, _sm, _sd, _sh, _smi, _ss, _wkst;
            std::vector<int> _months, _month_days, _hours, _minutes, _seconds;
            std::vector<int> _year_days, _week_nos, _set_positions;   // the rule's lists, each value once
            std::vector<Weekday> _weekdays;
            uint32_t _hour_mask = 0;      // BYHOUR as bits, 0 for none
            uint64_t _minute_mask = 0;    // BYMINUTE
            uint64_t _second_mask = 0;    // BYSECOND (60 a bit of its own)
            uint16_t _month_mask = 0;     // _months: month m bit m
            uint32_t _month_day_pos = 0, _month_day_neg = 0;      // _month_days: d bit d, -d bit d
            uint64_t _year_day_pos[6] = {}, _year_day_neg[6] = {};   // _year_days: 1 to 366, bit n of the 384
            uint64_t _week_no_pos = 0, _week_no_neg = 0;          // _week_nos: 1 to 53
            uint8_t _weekday_any = 0;                             // _weekdays of ordinal 0: weekday w (1 to 7) bit w
            uint64_t _weekday_pos[8] = {}, _weekday_neg[8] = {};  // _weekdays of an ordinal, by weekday: n bit n
            sgcl::detail::WorkBudget* _budget = nullptr;   // the walk's, while run walks
            mutable bool _spent = false;  // the budget gone: the walk stops

            // n candidates charged at once, before the loop that makes them
            // (the budget charged per batch, not per candidate)
            SGCL_API bool _charge(uint64_t n) const noexcept;

            int64_t _week_start(int64_t day) const noexcept {
                return day - ((rec_weekday(day) - _wkst + 7) % 7);
            }

            SGCL_API int64_t _period_floor(int64_t wall) const noexcept;

            SGCL_INLINE_HOT static bool _bit(const uint64_t (&words)[6], int n) noexcept {
                return (words[n >> 6] >> (n & 63)) & 1;
            }

            // Whether the day passes every BY part of a day (with the
            // defaults); the numbered BYDAY counted in the month (MONTHLY,
            // YEARLY with BYMONTH) or the year
            SGCL_API bool _day_ok(int64_t day) const noexcept;

            // For a period of a sub-daily rule starting at p (of day d): p when
            // its day, hour and minute may make a candidate; else the start of
            // the next day, hour or minute that may (the next day when none of
            // the day is left)
            SGCL_API int64_t _next_allowed(int64_t p, int64_t d) const noexcept;

            // The candidates of a day, of a year, of a month, of a period
            // shorter than a day, in order, to emit; false once emit has
            // stopped the walk
            template<class E>
            bool _times(int64_t day, E& emit) const {
                if (_date_only) {
                    return _charge(1) && emit(day * 86400);
                }
                if (!_charge(uint64_t(_hours.size()) * _minutes.size() * _seconds.size())) {
                    return false;
                }
                for (int h : _hours) {
                    for (int m : _minutes) {
                        for (int s : _seconds) {
                            if (s < 60 && !emit(day * 86400 + h * 3600 + m * 60 + s)) {
                                return false;
                            }
                        }
                    }
                }
                return true;
            }

            template<class E>
            bool _year(int y, E& emit) const {
                if (!_months.empty() && _r.by_week_no.empty() && _r.by_year_day.empty()) {
                    // only the months the rule names: their days in order (sorted, each once)
                    for (int m : _months) {
                        if (!_month(y, m, emit)) {
                            return false;
                        }
                    }
                    return true;
                }
                int64_t first = rec_days(y, 1, 1), last = rec_days(y, 12, 31);
                if (!_r.by_week_no.empty()) {
                    // the week-year y: from its week 1 to the day before the next's
                    first = rec_week1(y, _wkst);
                    last = rec_week1(y + 1, _wkst) - 1;
                }
                if (!_charge(uint64_t(last - first + 1))) {   // its days, tested in turn: a step each
                    return false;
                }
                for (int64_t d = first; d <= last; ++d) {
                    if (_day_ok(d) && !_times(d, emit)) {
                        return false;
                    }
                }
                return true;
            }

            template<class E>
            bool _month(int y, int m, E& emit) const {
                int64_t first = rec_days(y, m, 1);
                int n = rec_month_days(y, m);
                if (!_charge(uint64_t(n))) {   // its days, tested in turn
                    return false;
                }
                for (int64_t d = first; d < first + n; ++d) {
                    if (_day_ok(d) && !_times(d, emit)) {
                        return false;
                    }
                }
                return true;
            }

            template<class E>
            bool _sub_daily(int64_t p, E& emit) const {
                using fr = recurrence::frequency;
                int64_t day = rec_floor_div(p, 86400);
                int64_t sod = p - day * 86400;
                int h = int(sod / 3600), mi = int(sod / 60 % 60), s = int(sod % 60);
                if (_hour_mask && !((_hour_mask >> h) & 1)) {
                    return true;
                }
                if (_r.freq == fr::hourly) {
                    if (!_charge(uint64_t(_minutes.size()) * _seconds.size())) {
                        return false;
                    }
                    for (int m : _minutes) {
                        for (int x : _seconds) {
                            if (x < 60 && !emit(day * 86400 + h * 3600 + m * 60 + x)) {
                                return false;
                            }
                        }
                    }
                    return true;
                }
                if (_minute_mask && !((_minute_mask >> mi) & 1)) {
                    return true;
                }
                if (_r.freq == fr::minutely) {
                    if (!_charge(_seconds.size())) {
                        return false;
                    }
                    for (int x : _seconds) {
                        if (x < 60 && !emit(day * 86400 + h * 3600 + mi * 60 + x)) {
                            return false;
                        }
                    }
                    return true;
                }
                if (_second_mask && !((_second_mask >> s) & 1)) {
                    return true;
                }
                return emit(p);   // one candidate: the period's step pays it
            }
        };

        // A DATE or DATE-TIME of RFC 5545: the clock's seconds since 1970,
        // whether a Z ended it, whether it is a DATE
        struct RecMoment {
            int64_t wall = 0;
            bool utc = false;
            bool date = false;
        };

        SGCL_API bool rec_moment(std::string_view s, RecMoment& m) noexcept;

        // The most instances one call returns, whatever limit asks: a limit
        // of SIZE_MAX ("all in the range") was a budget of 2^64 and every
        // second of the range kept
        inline constexpr size_t RecMostInstances = size_t(1) << 22;

        // The steps a call that expands rules may walk (the periods, the
        // days and the candidates of RecurrenceEngine::run): four million,
        // and sixteen for each instance asked (limit), counted up to
        // RecMostInstances. A rule of a few bytes made a walk of hours
        // without it (FREQ=SECONDLY with BYHOUR from 1900)
        SGCL_API sgcl::detail::WorkBudget rec_budget(size_t limit) noexcept;

        // An instant the caller leaves out (an EXDATE's)
        using RecExcluded = std::function<bool(int64_t)>;

        // The rule over a start's wall clock: the walls of the instances,
        // start first, from <= instant < to, in the walls' order (a skip's
        // walls may give instants out of it: the caller sorts them): the
        // walk goes limit walls and a day on past them (an earlier instant
        // may be among those), and keeps of them only the walls that may
        // give the limit earliest instants, at most twice limit at once (a
        // wall a day on whose instant is later than limit distinct ones
        // kept is walked, not kept: FREQ=SECONDLY kept the 86 400 walls of
        // the day for a limit of 300, 1.7 MB); the walk paid
        // from budget (the instances found until it is spent). before, when
        // given, gets the wall of the last instance the walk passed before
        // from (unchanged when it passed none: the walk starts a period
        // before from less margin when it may skip). margin: how far a wall
        // may lie before its instant, two days for any zone (no offset is a
        // day); a resolver of one fixed offset needs only that offset.
        // excluded, when given: the instants the caller leaves out, counted
        // by the walk as any other (limit and COUNT) and never kept
        SGCL_API std::vector<int64_t> rec_expand(const RecurrenceData& r, int64_t start_wall, bool date_only, const RecResolve& resolve, int64_t from,
                                               int64_t to, size_t limit, sgcl::detail::WorkBudget& budget, int64_t* before = nullptr,
                                               int64_t margin = 2 * 86400, const RecExcluded* excluded = nullptr);

        struct RecurrenceAccess {
            static const RecurrenceData& data(const recurrence& r) noexcept {
                return r._d();
            }
        };
    }

    inline recurrence::recurrence() noexcept
    : _data(make_tracked<detail::RecurrenceData>()) {
    }

    inline const detail::RecurrenceData& recurrence::_d() const noexcept {
        return *_data;
    }

    inline recurrence::frequency recurrence::freq() const noexcept {
        return _d().freq;
    }

    inline int recurrence::interval() const noexcept {
        return _d().interval;
    }

    inline optional<int64_t> recurrence::count() const noexcept {
        return _d().count < 0 ? nullopt : optional<int64_t>(_d().count);
    }

    inline optional<string> recurrence::until() const noexcept {
        return _d().until.empty() ? nullopt : optional<string>(_d().until);
    }

    inline slice<const int> recurrence::by_second() const noexcept {
        return _d().by_second.as_slice();
    }

    inline slice<const int> recurrence::by_minute() const noexcept {
        return _d().by_minute.as_slice();
    }

    inline slice<const int> recurrence::by_hour() const noexcept {
        return _d().by_hour.as_slice();
    }

    inline slice<const recurrence::weekday_rule> recurrence::by_day() const noexcept {
        return _d().by_day.as_slice();
    }

    inline slice<const int> recurrence::by_month_day() const noexcept {
        return _d().by_month_day.as_slice();
    }

    inline slice<const int> recurrence::by_year_day() const noexcept {
        return _d().by_year_day.as_slice();
    }

    inline slice<const int> recurrence::by_week_no() const noexcept {
        return _d().by_week_no.as_slice();
    }

    inline slice<const int> recurrence::by_month() const noexcept {
        return _d().by_month.as_slice();
    }

    inline slice<const int> recurrence::by_set_pos() const noexcept {
        return _d().by_set_pos.as_slice();
    }

    inline time::weekday recurrence::week_start() const noexcept {
        return _d().wkst;
    }

    SGCL_API bool operator==(const recurrence& a, const recurrence& b) noexcept;

    namespace detail {
        inline const char* const RecWeekdays[] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
        inline const char* const RecFreqs[] = {"SECONDLY", "MINUTELY", "HOURLY", "DAILY", "WEEKLY", "MONTHLY", "YEARLY"};

        SGCL_API int rec_weekday_of(std::string_view s) noexcept;

        // A signed integer of 1 to digits digits; the sign only where allowed
        SGCL_API bool rec_int(std::string_view s, bool sign, int& out) noexcept;
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::recurrence) == 8);
    static_assert(alignof(sgcl::encoding::recurrence) == 8);
}
#endif
// ABI layout end
