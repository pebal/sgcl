//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/family.h>

#include <chrono>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <limits>
#include <ratio>
#include <type_traits>

namespace sgcl::inline v1 {
    // Why a text is not a duration: a sentence and the byte of the text
    // the reading stopped on. The sentence is a literal, so the error is
    // two words and costs nothing to make or to copy.
    class SGCL_TYPE_VISIBLE duration_error {
    public:
        using families = sgcl::families<family::error>;
        SGCL_INLINE_HOT constexpr duration_error(const char* reason, size_t offset) noexcept
        : _reason(reason)
        , _offset(offset) {
        }

        SGCL_INLINE_HOT string message() const noexcept {
            return string(_reason);
        }

        SGCL_INLINE_HOT size_t offset() const noexcept {
            return _offset;
        }

    private:
        const char* _reason;
        size_t _offset;
    };

    // A span of time, what Go's time.Duration is: a signed count of
    // nanoseconds in 64 bits, about 292 years either way. The methods
    // read it in the units a person thinks in (seconds() is 1.5, not
    // 1500000000), to_string() and parse() are Go's text ("1h30m",
    // "1.5µs", "-2m0.5s"), and the constants nanosecond ... hour make
    // one (90 * second).
    //
    // It is the library's one duration: every std::chrono::duration of
    // an integral count in a whole number of nanoseconds converts into it
    // implicitly, exactly (1h, 30min, 500ms), and it converts implicitly
    // into std::chrono::nanoseconds, so a function that takes that type
    // takes a duration as it is. A duration of a floating count converts
    // only explicitly (truncated toward zero, as duration_cast does); one
    // of a unit finer than a nanosecond does not convert at all (a
    // duration_cast to nanoseconds first). A function template of the
    // standard that deduces its duration (duration_cast, floor,
    // condition_variable::wait_for, hh_mm_ss, std::format) does not see
    // through a class: it takes std::chrono::nanoseconds(d). The mixed
    // operators a class needs to sit among the standard's types are
    // hidden friends: a time_point plus or minus a duration, a duration
    // compared with, added to or subtracted from a std::chrono one.
    //
    // Arithmetic saturates at the ends of the range instead of wrapping:
    // a sum, a product, a negation or a conversion that would not fit is
    // the largest or the smallest duration (Go wraps silently). A
    // division by zero is a division by zero, as for an int.
    class duration {
    public:
        constexpr duration() noexcept = default;

        // From a std::chrono::duration of an integral count whose unit is
        // a whole number of nanoseconds: 1h, 30min, 500ms, 7ns
        template<class Rep, class Period>
        requires std::is_integral_v<Rep> && (std::ratio_divide<Period, std::nano>::den == 1)
        SGCL_INLINE_HOT constexpr duration(std::chrono::duration<Rep, Period> d) noexcept
        : _ns(_scaled(d.count(), std::ratio_divide<Period, std::nano>::num)) {
        }

        // From a std::chrono::duration of a floating count, which may
        // carry a part of a nanosecond: truncated toward zero, a NaN zero
        template<class Rep, class Period>
        requires std::is_floating_point_v<Rep>
        SGCL_INLINE_HOT explicit constexpr duration(std::chrono::duration<Rep, Period> d) noexcept
        : _ns(_truncated(std::chrono::duration<long double, std::nano>(d).count())) {
        }

        // Into the standard's nanoseconds: what a std::chrono function
        // taking a duration of that type receives without a cast
        SGCL_INLINE_HOT constexpr operator std::chrono::nanoseconds() const noexcept {
            return std::chrono::nanoseconds(_ns);
        }

        // The zero duration, as std::chrono has it (the same as duration())
        SGCL_INLINE_HOT static constexpr duration zero() noexcept {
            return duration();
        }

        // The largest and the smallest duration, some 292 years either
        // way: "never" for a timer (a point this far ahead saturates at
        // its clock's max(), which the timers of async never fire)
        SGCL_INLINE_HOT static constexpr duration max() noexcept {
            return _max();
        }

        SGCL_INLINE_HOT static constexpr duration min() noexcept {
            return _min();
        }

        // Go's text: a sign, then one or more numbers each with a unit,
        // the number a decimal with an optional fraction ("1.5h", ".5s",
        // "1.s"), the unit one of ns, us, µs (U+00B5 or U+03BC), ms, s,
        // m, h; "0" alone is zero. "1h30m", "-1.5h", "300ms", "2h45m0.5s".
        // A fraction is taken exactly and truncated to the nanosecond.
        // Nothing else is accepted: no spaces, no days (a day of a
        // calendar is 23, 24 or 25 hours: that is a date's add_days).
        SGCL_API static expected<duration, duration_error> parse(string_view text) noexcept;

        // The duration a literal in the program spells: parse's value, or
        // bad_expected_access<duration_error> with parse's message. Input
        // is parsed; a text the program itself wrote is constructed
        // (DESIGN 234)
        SGCL_INLINE_HOT explicit duration(string_view text)
        : duration(parse(text).value()) {
        }

        // The literal 0 is a null pointer constant, which would reach the
        // text's view through const char*: refused (a number is no duration)
        duration(std::nullptr_t) = delete;

        // The whole nanoseconds, microseconds and milliseconds, the last
        // two truncated toward zero
        SGCL_INLINE_HOT constexpr int64_t nanoseconds() const noexcept {
            return _ns;
        }

        SGCL_INLINE_HOT constexpr int64_t microseconds() const noexcept {
            return _ns / 1000;
        }

        SGCL_INLINE_HOT constexpr int64_t milliseconds() const noexcept {
            return _ns / 1000000;
        }

        // The seconds, minutes and hours with a fraction: 1.5, 0.025. The
        // whole units and the rest are converted apart, so that a long
        // duration keeps its nanoseconds as far as a double can
        SGCL_INLINE_HOT constexpr double seconds() const noexcept {
            return _in(Second);
        }

        SGCL_INLINE_HOT constexpr double minutes() const noexcept {
            return _in(Minute);
        }

        SGCL_INLINE_HOT constexpr double hours() const noexcept {
            return _in(Hour);
        }

        // The absolute value; the smallest duration, which has no
        // positive counterpart, gives the largest
        SGCL_INLINE_HOT constexpr duration abs() const noexcept {
            return _ns < 0 ? -*this : *this;
        }

        // Toward zero to a multiple of step; a step of zero or less
        // leaves the duration as it is
        SGCL_INLINE_HOT constexpr duration truncate(duration step) const noexcept {
            if (step._ns <= 0) {
                return *this;
            }
            return _raw(_ns - _ns % step._ns);
        }

        // To the nearest multiple of step, a half away from zero, the
        // result saturated at the ends of the range; a step of zero or
        // less leaves the duration as it is
        constexpr duration round(duration step) const noexcept {
            if (step._ns <= 0) {
                return *this;
            }
            uint64_t m = static_cast<uint64_t>(step._ns);
            uint64_t u = _magnitude(_ns);
            uint64_t r = u % m;
            uint64_t down = u - r;
            if (r < m - r) {
                return _signed(down, _ns < 0);
            }
            return _signed(down + m, _ns < 0);   // below 2^64 (u is at most 2^63, m below it), saturated by _signed
        }

        // Go's text: "1h30m0.5s", "1.5µs", "300ms", "0s", "-2m". The
        // units down from the hour, the leading ones that are zero left
        // out, the seconds with their fraction; a duration under a second
        // in the largest unit that makes its first digit non-zero
        SGCL_API string to_string() const noexcept;

        // The arithmetic, saturated at the ends of the range
        SGCL_INLINE_HOT friend constexpr duration operator+(duration a, duration b) noexcept {
            int64_t r = static_cast<int64_t>(static_cast<uint64_t>(a._ns) + static_cast<uint64_t>(b._ns));
            if ((a._ns >= 0) == (b._ns >= 0) && (r >= 0) != (a._ns >= 0)) {
                return a._ns >= 0 ? _max() : _min();
            }
            return _raw(r);
        }

        SGCL_INLINE_HOT friend constexpr duration operator-(duration a, duration b) noexcept {
            int64_t r = static_cast<int64_t>(static_cast<uint64_t>(a._ns) - static_cast<uint64_t>(b._ns));
            if ((a._ns >= 0) != (b._ns >= 0) && (r >= 0) != (a._ns >= 0)) {
                return a._ns >= 0 ? _max() : _min();
            }
            return _raw(r);
        }

        SGCL_INLINE_HOT friend constexpr duration operator-(duration a) noexcept {
            return a._ns == std::numeric_limits<int64_t>::min() ? _max() : _raw(-a._ns);
        }

        SGCL_INLINE_HOT friend constexpr duration operator+(duration a) noexcept {
            return a;
        }

        template<std::integral I>
        requires (!std::is_same_v<I, bool>)
        SGCL_INLINE_HOT friend constexpr duration operator*(duration d, I n) noexcept {
            return _raw(_scaled(n, d._ns));
        }

        template<std::integral I>
        requires (!std::is_same_v<I, bool>)
        SGCL_INLINE_HOT friend constexpr duration operator*(I n, duration d) noexcept {
            return _raw(_scaled(n, d._ns));
        }

        // Toward zero, as an int's division
        template<std::integral I>
        requires (!std::is_same_v<I, bool>)
        SGCL_INLINE_HOT friend constexpr duration operator/(duration d, I n) noexcept {
            bool negative = (d._ns < 0) != _negative(n);
            return _signed(_magnitude(d._ns) / _magnitude(n), negative);
        }

        // How many whole times b fits in a, toward zero
        SGCL_INLINE_HOT friend constexpr int64_t operator/(duration a, duration b) noexcept {
            if (b._ns == -1 && a._ns == std::numeric_limits<int64_t>::min()) {
                return std::numeric_limits<int64_t>::max();
            }
            return a._ns / b._ns;
        }

        // What is left of a after the whole bs, with the sign of a
        SGCL_INLINE_HOT friend constexpr duration operator%(duration a, duration b) noexcept {
            return b._ns == -1 ? duration() : _raw(a._ns % b._ns);
        }

        SGCL_INLINE_HOT constexpr duration& operator+=(duration d) noexcept {
            return *this = *this + d;
        }

        SGCL_INLINE_HOT constexpr duration& operator-=(duration d) noexcept {
            return *this = *this - d;
        }

        template<std::integral I>
        requires (!std::is_same_v<I, bool>)
        SGCL_INLINE_HOT constexpr duration& operator*=(I n) noexcept {
            return *this = *this * n;
        }

        template<std::integral I>
        requires (!std::is_same_v<I, bool>)
        SGCL_INLINE_HOT constexpr duration& operator/=(I n) noexcept {
            return *this = *this / n;
        }

        SGCL_INLINE_HOT constexpr duration& operator%=(duration d) noexcept {
            return *this = *this % d;
        }

        friend constexpr bool operator==(const duration&, const duration&) noexcept = default;
        friend constexpr std::strong_ordering operator<=>(const duration&, const duration&) noexcept = default;

        // A point of any clock moved by a duration: steady_clock::now() + d,
        // a deadline minus a margin. The point is of the clock's type as
        // chrono makes it (the finer of the two units), and saturated at
        // that type's max() and min() as the duration's arithmetic is:
        // now() + duration::max() is time_point::max(), which the timers
        // of async read as never, where chrono's own + would overflow
        // into the past and fire at once
        template<class Clock, class D>
        SGCL_INLINE_HOT friend constexpr auto operator+(const std::chrono::time_point<Clock, D>& t, duration d) noexcept(std::is_arithmetic_v<typename D::rep>) {
            return _moved(t, d, false);
        }

        template<class Clock, class D>
        SGCL_INLINE_HOT friend constexpr auto operator+(duration d, const std::chrono::time_point<Clock, D>& t) noexcept(std::is_arithmetic_v<typename D::rep>) {
            return _moved(t, d, false);
        }

        template<class Clock, class D>
        SGCL_INLINE_HOT friend constexpr auto operator-(const std::chrono::time_point<Clock, D>& t, duration d) noexcept(std::is_arithmetic_v<typename D::rep>) {
            return _moved(t, d, true);
        }

        // Written as to_string() writes it
        template<class CharT, class Traits>
        SGCL_INLINE_HOT friend std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, duration d) {
            return os << d.to_string();
        }

    private:
        static constexpr int64_t Microsecond = 1000;
        static constexpr int64_t Millisecond = 1000 * Microsecond;
        static constexpr int64_t Second = 1000 * Millisecond;
        static constexpr int64_t Minute = 60 * Second;
        static constexpr int64_t Hour = 60 * Minute;

        SGCL_INLINE_HOT static constexpr duration _raw(int64_t ns) noexcept {
            duration d;
            d._ns = ns;
            return d;
        }

        SGCL_INLINE_HOT static constexpr duration _max() noexcept {
            return _raw(std::numeric_limits<int64_t>::max());
        }

        SGCL_INLINE_HOT static constexpr duration _min() noexcept {
            return _raw(std::numeric_limits<int64_t>::min());
        }

        template<std::integral I>
        SGCL_INLINE_HOT static constexpr bool _negative(I v) noexcept {
            if constexpr (std::is_signed_v<I>) {
                return v < 0;
            } else {
                return false;
            }
        }

        // |v| in 64 bits: exact for every value of every integral type up
        // to 64 bits, the smallest int64 included
        template<std::integral I>
        SGCL_INLINE_HOT static constexpr uint64_t _magnitude(I v) noexcept {
            if constexpr (std::is_signed_v<I>) {
                return v < 0 ? 0 - static_cast<uint64_t>(v) : static_cast<uint64_t>(v);
            } else {
                return static_cast<uint64_t>(v);
            }
        }

        // A magnitude with a sign as an int64, saturated: up to 2^63 - 1
        // positive, up to 2^63 negative
        SGCL_INLINE_HOT static constexpr duration _signed(uint64_t u, bool negative) noexcept {
            constexpr uint64_t Limit = uint64_t(1) << 63;
            if (negative) {
                return u >= Limit ? _min() : _raw(-static_cast<int64_t>(u));
            }
            return u >= Limit ? _max() : _raw(static_cast<int64_t>(u));
        }

        // a * b as an int64, saturated
        template<std::integral A, std::integral B>
        SGCL_INLINE_HOT static constexpr int64_t _scaled(A a, B b) noexcept {
            uint64_t ua = _magnitude(a);
            uint64_t ub = _magnitude(b);
            bool negative = _negative(a) != _negative(b);
            if (ua != 0 && ub > std::numeric_limits<uint64_t>::max() / ua) {
                return (negative ? _min() : _max())._ns;
            }
            return _signed(ua * ub, negative)._ns;
        }

        // t + d or t - d in the finer of the two units, saturated at the
        // ends of that unit's 64-bit count; a point of a floating or an
        // unsigned count is moved by chrono's own arithmetic
        template<class Clock, class D>
        static constexpr auto _moved(const std::chrono::time_point<Clock, D>& t, duration d, bool subtract) noexcept(std::is_arithmetic_v<typename D::rep>) {
            using Common = std::common_type_t<D, std::chrono::nanoseconds>;
            using Rep = typename Common::rep;
            using Result = std::chrono::time_point<Clock, Common>;
            if constexpr (std::is_integral_v<Rep> && std::is_signed_v<Rep> && sizeof(Rep) == sizeof(int64_t) && std::is_integral_v<typename D::rep>) {
                constexpr auto point_scale = std::ratio_divide<typename D::period, typename Common::period>::num;   // the common unit divides both
                constexpr auto span_scale = std::ratio_divide<std::nano, typename Common::period>::num;
                duration a = _raw(_scaled(t.time_since_epoch().count(), point_scale));
                duration b = _raw(_scaled(d._ns, span_scale));
                return Result(Common(static_cast<Rep>((subtract ? a - b : a + b)._ns)));
            } else {
                return subtract ? Result(t) - Common(std::chrono::nanoseconds(d._ns)) : Result(t) + Common(std::chrono::nanoseconds(d._ns));
            }
        }

        SGCL_INLINE_HOT static constexpr int64_t _truncated(long double ns) noexcept {
            if (ns != ns) {
                return 0;
            }
            if (ns >= 0x1p63L) {
                return std::numeric_limits<int64_t>::max();
            }
            if (ns <= -0x1p63L) {
                return std::numeric_limits<int64_t>::min();
            }
            return static_cast<int64_t>(ns);
        }

        SGCL_INLINE_HOT constexpr double _in(int64_t unit) const noexcept {
            return static_cast<double>(_ns / unit) + static_cast<double>(_ns % unit) / static_cast<double>(unit);
        }

        int64_t _ns = 0;
    };

    inline constexpr duration nanosecond = std::chrono::nanoseconds(1);
    inline constexpr duration microsecond = std::chrono::microseconds(1);
    inline constexpr duration millisecond = std::chrono::milliseconds(1);
    inline constexpr duration second = std::chrono::seconds(1);
    inline constexpr duration minute = std::chrono::minutes(1);
    inline constexpr duration hour = std::chrono::hours(1);

    namespace detail {
        // The number of nanoseconds in a unit of Go's text, or 0 for a
        // text that is not one
        SGCL_API uint64_t duration_unit(const char* s, size_t n) noexcept;

        // Writes u / 10^digits with its fraction of `digits` places, the
        // trailing zeros of the fraction dropped (and the point with them
        // when nothing is left of it); returns the end
        SGCL_API char* write_decimal(char* out, uint64_t u, int digits) noexcept;
    }

    


}
