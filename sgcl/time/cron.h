//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/error.h>
#include <sgcl/time/zone.h>

#include <concepts>
#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::time {
    // A cron expression and the zone its times are read in. Five fields
    // (minute, hour, day of the month, month, day of the week) or six (the
    // second first), or a name (@yearly, @annually, @monthly, @weekly,
    // @daily, @midnight, @hourly); in every field `*`, numbers, ranges
    // `a-b`, steps `*/n`, `a-b/n` and `a/n`, lists; the months and the
    // days of the week by their English names too (JAN, MON), the days of
    // the week 0 to 7 (0 and 7 Sunday); Quartz's `?` for `*` in the day
    // fields, and its L, W and #: the last day of the month (`L`), n days
    // before it (`L-n`), the weekday nearest a day (`15W`), the last
    // weekday (`LW`), the last Friday (`5L`), the second Monday (`1#2`).
    // Both day fields restricted, a day matches either (Vixie cron's OR);
    // when one of them begins with `*` or is `?`, a day matches both
    // (Vixie's AND): a plain `*` leaves the other field alone to choose,
    // `*/2` still restricts (`0 0 */2 * *` every other day).
    //
    // The times are those the zone's clock shows. A time the clock skips
    // or shows twice (a change for daylight saving time) follows ISC
    // cron's rule: an expression of fixed times (neither the minute nor
    // the hour a wildcard) fires once at the instant the clock jumps over
    // a skipped time and once, the first time, for a time shown twice; an
    // expression of wildcards fires at every instant whose time matches,
    // none in a skipped hour, twice in a repeated one. The search walks
    // the zone's periods of one offset each, inside which the clock and
    // the instant go together, from the instant asked to the next change
    // of the zone and on. To the second; a datetime's range ends in 2262,
    // and so does the search.
    class cron;

    namespace detail {
        struct CronFields {
            uint64_t seconds = 0;           // bits 0..59
            uint64_t minutes = 0;           // bits 0..59
            uint32_t hours = 0;             // bits 0..23
            uint32_t days = 0;              // bits 1..31
            uint32_t before_last = 0;       // L-n: bit n, 0..30 (L is bit 0)
            uint32_t nearest = 0;           // nW: bit n, 1..31
            uint16_t months = 0;            // bits 1..12
            uint8_t weekdays = 0;           // bits 0..6, 0 Sunday
            uint8_t last_of = 0;            // nL: bit of the weekday
            uint64_t nth = 0;               // n#k: bit weekday * 8 + k, k 1..5
            bool last_weekday = false;      // LW
            bool day_star = false;          // the day of the month begins with * or is ? (Vixie's DOM_STAR)
            bool weekday_star = false;      // the day of the week begins with * or is ? (Vixie's DOW_STAR)
            bool fixed = false;             // neither the minute nor the hour a wildcard (ISC's rule)

            friend bool operator==(const CronFields&, const CronFields&) noexcept = default;

            // Whether a day of a month matches the two day fields, as Vixie
            // cron reads them: both when either begins with * or is ?, else
            // either. A plain * or ? sets every bit, so it leaves the other
            // field alone to choose; */2 keeps its bits and still chooses
            // (0 0 */2 * * every other day, not every day: audit time 1)
            SGCL_INLINE_HOT bool day_matches(int day, int length, int weekday) const noexcept {
                bool dom = month_day_matches(day, length, weekday);
                bool dow = weekday_matches(day, length, weekday);
                return day_star || weekday_star ? dom && dow : dom || dow;
            }

            SGCL_API bool month_day_matches(int day, int length, int weekday) const noexcept;

            SGCL_API bool weekday_matches(int day, int length, int weekday) const noexcept;

            // The weekday nearest day n of the month, not leaving it
            // (Quartz's W), given the weekday of `day` (0 Sunday)
            SGCL_API static int nearest_weekday(int n, int length, int weekday, int day) noexcept;

            // The first time of day >= second (seconds from midnight) that
            // matches, or -1
            SGCL_API int time_of_day_from(int second) const noexcept;

            // The first time of the clock >= wall (seconds since 1970 of
            // the clock read as if UTC) that matches, or nothing before the
            // end of a datetime's range (2262)
            SGCL_API optional<int64_t> next_wall(int64_t wall) const noexcept;

            // The first instant > after (seconds since 1970) whose time of
            // the zone's clock matches, by ISC's rule at the zone's changes
            SGCL_API optional<int64_t> next_instant(const ZoneData& z, int64_t after) const noexcept;
        };

        struct CronAccess;
    }

    class cron {
    public:
        // The expression read in the zone; an error with the byte it
        // stopped on
        SGCL_API static expected<cron, error> parse(const string& expression, const time::zone& z = time::zone::local()) noexcept;

        // The cron an expression written in the program names, or
        // bad_expected_access<time::error> with parse's message (DESIGN
        // 234): a literal is constructed, a text from outside parsed
        SGCL_INLINE_HOT explicit cron(const string& expression, const time::zone& z = time::zone::local())
        : cron(parse(expression, z).value()) {
        }

        // The first time strictly after `after`, in the cron's zone;
        // nothing when there is none before 2262 (February 30th)
        SGCL_API optional<datetime> next(const datetime& after) const noexcept;

        // The next count times after `after`, fewer when the times end
        SGCL_API vector<datetime> next(const datetime& after, size_t count) const noexcept;

        // Whether t, to the second, is one of the cron's times
        SGCL_API bool matches(const datetime& t) const noexcept;

        SGCL_INLINE_HOT time::zone zone() const noexcept {
            return _zone;
        }

        // The expression as it was given
        SGCL_INLINE_HOT string to_string() const noexcept {
            return _text;
        }

        // The same times: the same fields and the same zone, however
        // written (`0 0 * * *` and `@daily`)
        SGCL_INLINE_HOT friend bool operator==(const cron& a, const cron& b) noexcept {
            return a._f == b._f && a._zone == b._zone;
        }

    private:
        friend struct detail::CronAccess;

        SGCL_INLINE_HOT cron(const detail::CronFields& f, const string& text, const time::zone& z) noexcept
        : _f(f)
        , _text(text)
        , _zone(z) {
        }

        detail::CronFields _f;
        string _text;
        time::zone _zone;
    };

    namespace detail {
        // The reader of an expression: fields split at white space, items
        // at commas, each a number, a name, a range, a step or a special
        class CronParser {
        public:
            // the bytes wherever they lie (a fuzz harness reads them from a
            // buffer of exactly their size)
            SGCL_INLINE_HOT explicit CronParser(std::string_view text) noexcept
            : _s(text.data())
            , _n(text.size()) {
            }

            SGCL_API optional<error> read(CronFields& f) noexcept;

        private:
            enum Names { Plain, Months, Weekdays };

            static bool _space(char c) noexcept {
                return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
            }

            SGCL_API size_t _skip(size_t i) const noexcept;

            static char _lower(char c) noexcept {
                return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
            }

            SGCL_API optional<error> _name(size_t i, CronFields& f) const noexcept;

            // A number, or a name of the field's: its value and the end
            SGCL_API optional<error> _value(size_t& i, size_t end, Names names, int& v) const noexcept;

            // An item `*`, `a`, `a-b`, with `/n`, into bits
            SGCL_API optional<error> _range(size_t i, size_t end, int lo, int hi, Names names, uint64_t& bits) const noexcept;

            SGCL_API optional<error> _field(size_t i, size_t end, int lo, int hi, Names names, uint64_t& bits) const noexcept;

            SGCL_API optional<error> _day_field(size_t i, size_t end, CronFields& f) const noexcept;

            SGCL_API optional<error> _weekday_field(size_t i, size_t end, CronFields& f) const noexcept;

            const char* _s;
            size_t _n;
        };

        struct CronAccess {
            SGCL_INLINE_HOT static cron make(const CronFields& f, const string& text, const time::zone& z) noexcept {
                return cron(f, text, z);
            }

            // The fields read, for the tests and the fuzz harness
            SGCL_INLINE_HOT static const CronFields& fields(const cron& c) noexcept {
                return c._f;
            }
        };
    }

    namespace detail {
        // The wait until an instant of the wall clock: the timers sleep
        // on the steady clock, so the wall clock is read again on waking,
        // a clock set back meaning another sleep. False: the stop came
        SGCL_API async::task<bool> cron_wait_until(datetime when, async::stop_token stop);

        // The loop of every: the next time, its wait, f; a time that passed
        // while f ran is held, one, and the others dropped (as a tick's)
        template<class F>
        async::task<> cron_loop(cron c, F f, async::stop_token stop) {
            datetime prev = now();
            bool catching_up = false;
            for (;;) {
                optional<datetime> t = c.next(prev);
                if (!t || stop.stop_requested()) {
                    co_return;
                }
                if (!co_await cron_wait_until(*t, stop) || stop.stop_requested()) {
                    co_return;
                }
                if constexpr (async::detail::TaskFactory<F>) {
                    co_await f();
                } else {
                    f();
                }
                datetime after = now();
                if (catching_up) {
                    prev = after;
                    catching_up = false;
                    continue;
                }
                optional<datetime> again = c.next(*t);
                catching_up = again && *again <= after;
                prev = *t;
            }
        }
    }

    // f called at every time of the cron until the source returned is
    // stopped: `auto s = time::every(time::cron("0 9 * * MON-FRI"), f);`.
    // async::every's shape: f a function called on a worker, or a
    // coroutine function whose task is awaited; a time that comes while
    // f still runs is held (one), the others dropped. The wall clock is
    // read through the core's clock, so a test's manual_clock moves it
    template<class F>
    requires std::invocable<F&>
    SGCL_INLINE_HOT async::stop_source every(const cron& c, F f) {
        async::stop_source s;
        async::go(detail::cron_loop(c, std::move(f), s.token()));
        return s;
    }

    // The same, stopped also when parent is
    template<class F>
    requires std::invocable<F&>
    SGCL_INLINE_HOT async::stop_source every(const cron& c, F f, const async::stop_token& parent) {
        async::stop_source s(parent);
        async::go(detail::cron_loop(c, std::move(f), s.token()));
        return s;
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::time::cron) == 72);
    static_assert(alignof(sgcl::time::cron) == 8);
    static_assert(sizeof(sgcl::time::detail::CronFields) == 56);
    static_assert(alignof(sgcl::time::detail::CronFields) == 8);
    static_assert(offsetof(sgcl::time::detail::CronFields, seconds) == 0);
    static_assert(offsetof(sgcl::time::detail::CronFields, minutes) == 8);
    static_assert(offsetof(sgcl::time::detail::CronFields, hours) == 16);
    static_assert(offsetof(sgcl::time::detail::CronFields, days) == 20);
    static_assert(offsetof(sgcl::time::detail::CronFields, before_last) == 24);
    static_assert(offsetof(sgcl::time::detail::CronFields, nearest) == 28);
    static_assert(offsetof(sgcl::time::detail::CronFields, months) == 32);
    static_assert(offsetof(sgcl::time::detail::CronFields, weekdays) == 34);
    static_assert(offsetof(sgcl::time::detail::CronFields, last_of) == 35);
    static_assert(offsetof(sgcl::time::detail::CronFields, nth) == 40);
    static_assert(offsetof(sgcl::time::detail::CronFields, last_weekday) == 48);
    static_assert(offsetof(sgcl::time::detail::CronFields, day_star) == 49);
    static_assert(offsetof(sgcl::time::detail::CronFields, weekday_star) == 50);
    static_assert(offsetof(sgcl::time::detail::CronFields, fixed) == 51);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
