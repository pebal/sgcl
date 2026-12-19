//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/rounding.h>
#include <sgcl/core/string.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/math/detail/limb.h>
#include <sgcl/math/parse_error.h>
#include <sgcl/math/rational.h>
#include <sgcl/txt/format.h>

#include <array>
#include <bit>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iosfwd>     // operator<< (std::ostream), defined in the library
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

// A decimal number of any precision: a whole number of any size, the
// unscaled part, and a scale, the value being unscaled × 10^-scale — what
// java.math.BigDecimal is, and PostgreSQL's NUMERIC, which a program
// reading money, measures and database columns needs exactly as written:
// 0.1 + 0.2 is 0.3, and 1.50 keeps its two places.
//
// The unscaled part is a big_integer, so a value of up to eighteen digits
// lives in its word and allocates nothing; the scale is an int32_t,
// positive for digits after the point, negative for zeros before it
// (1.5e3 read from text is 15 at scale -2). +, - and * are exact, as for
// big_integer and rational; a quotient, a square root and a rounding to
// fewer places take the scale or the number of digits wanted and the
// rounding, explicitly (rounding::half_even when not given).
//
// NaN and the two infinities are values of the type, because PostgreSQL's
// NUMERIC has them (NaN always, the infinities since version 14) and a
// column holding them must read back whole. They follow PostgreSQL:
// arithmetic on finite values never makes one (a division by zero is
// domain_error, as for rational), NaN goes through every operation,
// inf - inf and 0 × inf are NaN, and NaN equals NaN and orders above
// every other value, so that ==, <=> and the hash are one total order:
// -inf < every finite value < +inf < NaN. There is no -0 and no
// signalling NaN, which PostgreSQL does not have either.
//
// Equality is of the values: 1.0 == 1.00, and the two hash alike;
// identical() asks for the same scale as well. A decimal holds a
// tracked_ptr (the big_integer's), so it lives where one may.
namespace sgcl::inline v1::math {
    namespace detail {
        // 10^0 … 10^18, every power of ten an int64_t holds
        inline constexpr int64_t Pow10[19] = {1,
                                              10,
                                              100,
                                              1000,
                                              10000,
                                              100000,
                                              1000000,
                                              10000000,
                                              100000000,
                                              1000000000,
                                              10000000000,
                                              100000000000,
                                              1000000000000,
                                              10000000000000,
                                              100000000000000,
                                              1000000000000000,
                                              10000000000000000,
                                              100000000000000000,
                                              1000000000000000000};

        // The decimal digits of m, 1 for zero
        SGCL_INLINE_HOT int decimal_digits(uint64_t m) noexcept {
            // floor(log10(m)) from the bit length, corrected by one look
            // at the table: 1233/4096 lies just below log10(2)
            int bits = 64 - std::countl_zero(m | 1);
            int d = (bits * 1233) >> 12;
            if (d < 19 && m >= uint64_t(Pow10[d])) {
                ++d;
            } else if (d == 19 && m >= 10000000000000000000ull) {
                ++d;
            }
            return d ? d : 1;
        }

        using Wide = unsigned __int128;

        // 10^0 … 10^38, every power of ten 128 bits hold
        inline constexpr auto Pow10Wide = [] {
            std::array<Wide, 39> p{};
            p[0] = 1;
            for (size_t i = 1; i < p.size(); ++i) {
                p[i] = p[i - 1] * 10;
            }
            return p;
        }();

        // The decimal digits of m, 1 for zero
        SGCL_INLINE_HOT int decimal_digits_wide(Wide m) noexcept {
            if (!(m >> 64)) {
                return decimal_digits(uint64_t(m));
            }
            int bits = 128 - std::countl_zero(uint64_t(m >> 64));
            int d = (bits * 1233) >> 12;
            return m >= Pow10Wide[size_t(d)] ? d + 1 : d;
        }

        // The magnitude of u when it fits 128 bits
        SGCL_INLINE_HOT bool magnitude_wide(const big_integer& u, Wide& m) noexcept {
            size_t n;
            Limb room;
            const Limb* p = BigIntAccess::magnitude(u, room, n);
            if (n > 2) {
                return false;
            }
            m = n == 2 ? (Wide(p[1]) << 64) | p[0] : n ? p[0] : 0;
            return true;
        }

        // 10^k, k >= 0: from the table up to 10^38, past it 5^k shifted by
        // k, a third fewer bits to raise
        SGCL_API big_integer pow10(int64_t k) noexcept;

        // u · 10^k, k >= 0; within int64_t on the processor's own numbers
        SGCL_INLINE_HOT big_integer times_pow10(const big_integer& u, int64_t k) noexcept {
            if (k <= 18) {
                if (auto v = u.to_int64()) {
                    return big_integer(__int128(*v) * Pow10[k]);
                }
                return u * Pow10[k];
            }
            return u * pow10(k);
        }

        // The decimal digits of |u|, 1 for zero
        SGCL_API size_t decimal_digits(const big_integer& u) noexcept;

        // Whether |q| goes one further from zero: the dropped part against
        // a half (cmp: below, a tie, above), whether anything was dropped,
        // the sign of the exact value and the parity of q
        SGCL_INLINE_HOT bool round_away(rounding mode, bool negative, bool odd, int cmp, bool inexact) {
            switch (mode) {
                case rounding::half_even:
                    return cmp > 0 || (cmp == 0 && odd);
                case rounding::half_up:
                    return cmp >= 0 && inexact;
                case rounding::half_down:
                    return cmp > 0;
                case rounding::up:
                    return inexact;
                case rounding::down:
                    return false;
                case rounding::ceiling:
                    return inexact && !negative;
                case rounding::floor:
                    return inexact && negative;
                case rounding::unnecessary:
                    if (inexact) {
                        throw domain_error("sgcl::math::decimal: rounding::unnecessary, and the result is not exact");
                    }
                    return false;
            }
            return false;
        }

        // n / d rounded to a whole number, d != 0; sticky says the true
        // dividend is a little more than n in magnitude (something below
        // it was cut off), so a remainder of zero is not exact and a tie
        // is above the half
        SGCL_API big_integer round_div(const big_integer& n, const big_integer& d, rounding mode, bool sticky = false);

        // n / (d · 10^k) rounded, d != 0, k >= 0: when n is too short to
        // reach a tenth of the divisor the quotient is zero and what is
        // dropped is below a half, without making 10^k
        SGCL_API big_integer round_div_pow10(const big_integer& n, const big_integer& d, int64_t k, rounding mode);

        // A scale computed in 64 bits, refused past int32_t
        SGCL_INLINE_HOT int32_t checked_scale(int64_t scale) {
            if (scale < INT32_MIN || scale > INT32_MAX) {
                throw length_error("sgcl::math::decimal: a scale past int32_t");
            }
            return int32_t(scale);
        }

        // q without its trailing zeros while the scale stays above
        // `lowest`: the scale goes down by one for each. A zero at the end
        // in decimal is one in binary too, so there are no more of them
        // than q's trailing zero bits; they are counted by squared powers of
        // ten (remove_power), about 2·log2 k divisions for k zeros — one
        // division for every 18 was a pass over q each, quadratic in a text
        // of a million zeros
        SGCL_API void strip_zeros(big_integer& q, int64_t& scale, int64_t lowest) noexcept;

        // The digits of |u| appended to out
        inline void append_digits(std::string& out, const big_integer& u) noexcept {
            BigIntAccess::append_magnitude(out, u, 10);
        }

        struct DecimalAccess;   // src/math/number_access.h (the library's alone)
    }

    class decimal {
        enum Kind : uint8_t {
            Finite,
            NaN,
            PositiveInfinity,
            NegativeInfinity
        };

    public:
        // Zero, at scale 0
        SGCL_INLINE_HOT decimal() noexcept
        : _scale(0)
        , _kind(Finite) {
        }

        // A whole number, at scale 0, implicitly — so that d * 3, d + 1
        // and d == 0 read as written; from any whole number of the
        // language but bool, allocating nothing for a value int64_t holds
        template<std::integral T>
        requires (!std::is_same_v<std::remove_cv_t<T>, bool>)
        SGCL_INLINE_HOT decimal(T value) noexcept
        : _unscaled(value)
        , _scale(0)
        , _kind(Finite) {
        }

        SGCL_INLINE_HOT decimal(big_integer value) noexcept
        : _unscaled(std::move(value))
        , _scale(0)
        , _kind(Finite) {
        }

        // unscaled × 10^-scale: decimal(150, 2) is 1.50, decimal(15, -2)
        // is 1500 written as 1.5e+3. The whole number of the language has
        // a form of its own, so that it goes here and not to the rational
        // below, which takes one too
        SGCL_INLINE_HOT decimal(big_integer unscaled, int32_t scale) noexcept
        : _unscaled(std::move(unscaled))
        , _scale(scale)
        , _kind(Finite) {
        }

        template<std::integral T>
        requires (!std::is_same_v<std::remove_cv_t<T>, bool>)
        SGCL_INLINE_HOT decimal(T unscaled, int32_t scale) noexcept
        : _unscaled(unscaled)
        , _scale(scale)
        , _kind(Finite) {
        }

        // The double exactly, as every finite double is a decimal of at
        // most 767 significant digits: decimal(0.1) is
        // 0.1000000000000000055511151231257827021181583404541015625, at the
        // smallest scale that holds it (0 for a whole number). NaN and the
        // infinities are this type's own.
        SGCL_API explicit decimal(double value) noexcept;

        // Not from a bool, which would arrive as a whole number, nor from a
        // long double, which would arrive rounded to a double; the bool one
        // a template taking a bool alone, as big_integer's
        template<std::same_as<bool> B>
        decimal(B) = delete;
        SGCL_API explicit decimal(long double) = delete;

        // The fraction rounded to `scale` places: decimal(rational(2, 3), 4)
        // is 0.6667
        SGCL_API decimal(const rational& value, int32_t scale, rounding mode = rounding::half_even);

        // The shortest decimal that reads back as the double (0.1 is 0.1,
        // what std::to_chars writes), at the smallest scale not below zero
        // that holds it; NaN and the infinities as themselves, -0.0 as 0
        SGCL_API static decimal shortest(double value) noexcept;

        SGCL_INLINE_HOT static decimal nan() noexcept {
            return decimal(NaN);
        }

        // +infinity; -decimal::infinity() is the other
        SGCL_INLINE_HOT static decimal infinity() noexcept {
            return decimal(PositiveInfinity);
        }

        // A decimal "-12.50", "1.5e3", ".5", "7.", "-0.0012E-4": an optional
        // sign, digits with an optional point (digits on one side of it at
        // least), an optional exponent; or "NaN", "Infinity" or "Inf" in any
        // case, the infinities with an optional sign. The scale is the
        // text's: "1.50" is at scale 2, "1.5e3" at scale -2. No space, no
        // separator. A value whose exponent in scientific form (the place of
        // its first digit, what to_scientific writes) is past a million
        // either way is an error of the data, as a few bytes would otherwise
        // ask for megabytes when the value meets another.
        SGCL_API static expected<decimal, parse_error> parse(string_view text) noexcept;

        // The number a literal in the program writes: parse's value, or
        // bad_expected_access<parse_error> with parse's message. Input is
        // parsed; a text the program itself wrote is constructed (DESIGN 234)
        SGCL_INLINE_HOT explicit decimal(string_view text)
        : decimal(parse(text).value()) {
        }

        // A null pointer is no number (a string_view would take it in
        // C++20, DESIGN 962); a literal 0 is the integer's
        decimal(std::nullptr_t) = delete;

        // A copy shares the unscaled part's object; a move hands it on and
        // leaves decimal() behind, zero at scale 0, whatever was moved from
        // (a NaN, an infinity, any scale), as a default-constructed decimal
        // (RULES 4); a decimal moved into itself keeps its value
        decimal(const decimal&) noexcept = default;
        decimal& operator=(const decimal&) noexcept = default;

        SGCL_INLINE_HOT decimal(decimal&& other) noexcept
        : _unscaled(std::move(other._unscaled))
        , _scale(other._scale)
        , _kind(other._kind) {
            other._moved_from();
        }

        SGCL_INLINE_HOT decimal& operator=(decimal&& other) noexcept {
            if (this != &other) {
                _unscaled = std::move(other._unscaled);
                _scale = other._scale;
                _kind = other._kind;
                other._moved_from();
            }
            return *this;
        }

        // Exact: the scale of a sum is the larger of the two, of a product
        // their sum (a product's past int32_t is length_error)
        SGCL_INLINE_HOT friend decimal operator+(const decimal& a, const decimal& b) noexcept {
            if (!(a._kind | b._kind) && a._scale == b._scale) {
                return decimal(a._unscaled + b._unscaled, a._scale);
            }
            return _add(a, b, false);
        }

        SGCL_INLINE_HOT friend decimal operator-(const decimal& a, const decimal& b) noexcept {
            if (!(a._kind | b._kind) && a._scale == b._scale) {
                return decimal(a._unscaled - b._unscaled, a._scale);
            }
            return _add(a, b, true);
        }

        SGCL_INLINE_HOT friend decimal operator*(const decimal& a, const decimal& b) {
            if (!(a._kind | b._kind)) {
                return decimal(a._unscaled * b._unscaled, detail::checked_scale(int64_t(a._scale) + b._scale));
            }
            return _special_mul(a, b);
        }

        // The remainder of the quotient cut towards zero, with the
        // dividend's sign (C++'s % and Python's for Decimal), at the larger
        // scale; by zero is domain_error
        friend decimal operator%(const decimal& a, const decimal& b) {
            return a.div_rem(b).second;
        }

        SGCL_INLINE_HOT decimal operator-() const noexcept {
            switch (_kind) {
                case PositiveInfinity:
                    return decimal(NegativeInfinity);
                case NegativeInfinity:
                    return decimal(PositiveInfinity);
                case NaN:
                    return *this;
                default:
                    return decimal(-_unscaled, _scale);
            }
        }

        SGCL_INLINE_HOT decimal& operator+=(const decimal& b) noexcept {
            return *this = *this + b;
        }

        SGCL_INLINE_HOT decimal& operator-=(const decimal& b) noexcept {
            return *this = *this - b;
        }

        SGCL_INLINE_HOT decimal& operator*=(const decimal& b) {
            return *this = *this * b;
        }

        SGCL_INLINE_HOT decimal& operator%=(const decimal& b) {
            return *this = *this % b;
        }

        // The quotient rounded to `scale` places: decimal(1).div(3, 4) is
        // 0.3333, decimal(2).div(3, 0, rounding::down) is 0. By zero is
        // domain_error; NaN divided by anything is NaN.
        SGCL_API decimal div(const decimal& by, int32_t scale, rounding mode = rounding::half_even) const;

        // The quotient rounded to `digits` significant digits, as Python's
        // decimal divides in a context of that precision: an exact quotient
        // drops the zeros at its end down to the scale of this less the
        // divisor's (1/4 is 0.25, 1/0.01 is 1e+2), an inexact one has all
        // the digits. digits below 1 is domain_error.
        SGCL_API decimal div_precision(const decimal& by, int32_t digits, rounding mode = rounding::half_even) const;

        // The quotient cut towards zero, at scale 0, and the remainder (as
        // %): {7.5 / 2 → 3, 1.5}
        SGCL_API pair<decimal, decimal> div_rem(const decimal& by) const;

        // The value at `scale` places, rounded when that drops digits:
        // 2.675 to 2 places is 2.68 (half-even), 2.5 to 0 is 2, 1.5 to 3 is
        // 1.500. Java's setScale, Python's quantize.
        SGCL_API decimal rescale(int32_t scale, rounding mode = rounding::half_even) const;

        // The value rounded to `digits` significant digits, unchanged when
        // it has no more: 123.456 to 4 is 123.5, 999.96 to 4 is 1000;
        // digits below 1 is domain_error
        SGCL_API decimal round_precision(int32_t digits, rounding mode = rounding::half_even) const;

        // The value at the smallest scale not below zero that holds it
        // (PostgreSQL's trim_scale): 1.500 is 1.5, 2.00 is 2, 1.5e+3 is 1500
        SGCL_API decimal trim_scale() const noexcept;

        // The square root rounded to `digits` significant digits; an exact
        // root keeps the zeros at its end down to half the scale (as
        // Python's sqrt: the root of 4 is 2, of 0.0625 is 0.25). A negative
        // value and digits below 1 are domain_error.
        SGCL_API decimal sqrt(int32_t digits, rounding mode = rounding::half_even) const;

        SGCL_INLINE_HOT decimal abs() const noexcept {
            return sign() < 0 ? -*this : *this;
        }

        // -1, 0 or 1; the infinities by their sign, NaN 0
        SGCL_INLINE_HOT int sign() const noexcept {
            switch (_kind) {
                case Finite:
                    return _unscaled.sign();
                case PositiveInfinity:
                    return 1;
                case NegativeInfinity:
                    return -1;
                default:
                    return 0;
            }
        }

        // The unscaled part, the value being unscaled × 10^-scale; zero
        // for NaN and the infinities, at scale 0
        SGCL_INLINE_HOT const big_integer& unscaled() const noexcept {
            return _unscaled;
        }

        SGCL_INLINE_HOT int32_t scale() const noexcept {
            return _scale;
        }

        // The digits of the unscaled part: 3 for 1.50, 1 for 0
        SGCL_INLINE_HOT size_t precision() const noexcept {
            return detail::decimal_digits(_unscaled);
        }

        SGCL_INLINE_HOT bool is_nan() const noexcept {
            return _kind == NaN;
        }

        SGCL_INLINE_HOT bool is_infinite() const noexcept {
            return _kind == PositiveInfinity || _kind == NegativeInfinity;
        }

        SGCL_INLINE_HOT bool is_finite() const noexcept {
            return _kind == Finite;
        }

        // The values, whatever the scales: 1.0 == 1.00. NaN equals NaN
        SGCL_INLINE_HOT friend bool operator==(const decimal& a, const decimal& b) noexcept {
            if (!(a._kind | b._kind) && a._scale == b._scale) {
                return a._unscaled == b._unscaled;
            }
            return _compare(a, b) == 0;
        }

        // The order of the values: -inf < every finite value < +inf < NaN;
        // weak, since 1.0 and 1.00 are equivalent but not the same
        SGCL_INLINE_HOT friend std::weak_ordering operator<=>(const decimal& a, const decimal& b) noexcept {
            int c = !(a._kind | b._kind) && a._scale == b._scale ? _order(a._unscaled <=> b._unscaled) : _compare(a, b);
            return c < 0 ? std::weak_ordering::less : c > 0 ? std::weak_ordering::greater : std::weak_ordering::equivalent;
        }

        // The same value at the same scale: 1.0 and 1.00 are equal and not
        // identical
        SGCL_INLINE_HOT bool identical(const decimal& other) const noexcept {
            return _kind == other._kind && _scale == other._scale && _unscaled == other._unscaled;
        }

        // Plain, never an exponent: "1500", "-0.0012", "1.50"; "NaN",
        // "Infinity", "-Infinity". More characters than a string holds is
        // length_error.
        SGCL_API string to_string() const;

        // Every digit of the unscaled part in scientific form: "1.5e+3",
        // "-1.2e-3", "1.50e+0", "5e+0" (Python's format(d, 'e')); more
        // characters than a string holds is length_error
        SGCL_API string to_scientific() const;

        // The nearest double, a tie to the even one, rounded once from the
        // exact value; an infinity past the largest double, a zero below the
        // smallest; NaN and the infinities as themselves
        SGCL_API double to_double() const noexcept;

        // The value when it is whole and int64_t holds it: 2.00 is 2, 2.50
        // nothing
        SGCL_API optional<int64_t> to_int64() const noexcept;

        // The value rounded to a whole number, towards zero by default (a
        // cast's way); NaN and the infinities are domain_error
        SGCL_API big_integer to_big_integer(rounding mode = rounding::down) const;

        // The value as a fraction, exactly: 1.50 is 3/2; NaN and the
        // infinities are domain_error
        SGCL_API rational to_rational() const;

    private:
        struct Raw {};

        // What a move leaves in the decimal moved from, beside the unscaled
        // part's own reset: scale 0 and a finite value, so that it is
        // decimal() (the one place of it)
        SGCL_INLINE_HOT void _moved_from() noexcept {
            _scale = 0;
            _kind = Finite;
        }

        SGCL_INLINE_HOT explicit decimal(Kind kind) noexcept
        : _scale(0)
        , _kind(kind) {
        }

        SGCL_INLINE_HOT static int _order(std::strong_ordering c) noexcept {
            return c < 0 ? -1 : c > 0 ? 1 : 0;
        }

        // The rank of a value in the total order: -inf, finite, +inf, NaN
        SGCL_INLINE_HOT int _rank() const noexcept {
            switch (_kind) {
                case NegativeInfinity:
                    return 0;
                case Finite:
                    return 1;
                case PositiveInfinity:
                    return 2;
                default:
                    return 3;
            }
        }

        SGCL_API static decimal _add(const decimal& a, const decimal& b, bool subtract) noexcept;
        SGCL_API static decimal _div_precision_wide(detail::Wide a, detail::Wide b, bool negative, int64_t sa, int64_t sb,
                                           int32_t digits, rounding mode);
        SGCL_API static decimal _special_mul(const decimal& a, const decimal& b) noexcept;
        SGCL_API static int _compare(const decimal& a, const decimal& b) noexcept;
        SGCL_API size_t _hash() const noexcept;

        // parse's body over the characters where they lie (DESIGN 952)
        SGCL_API static expected<decimal, parse_error> _parse(string_view text) noexcept;

        big_integer _unscaled;
        int32_t _scale;
        Kind _kind;

        friend struct std::hash<decimal>;
        friend struct detail::DecimalAccess;
    };

    // Finite values of different scales: by sign, then by the estimates
    // of their magnitudes (log10 within a third of a digit), and only when
    // those are close by the values brought to one scale — a difference of
    // scales then bounded by the lengths of the two, so a value at scale
    // 2·10^9 is not multiplied out to be told from 1

    // The value modulo the prime 2^61 - 1, the scale applied as a power of
    // the inverse of ten: one number for every scale of a value, so 1.0
    // and 1.00 hash alike without either being reduced

    // div_precision of two unscaled parts within 128 bits and a quotient of
    // at most 37 digits (so 38 with the one to round from, within 128 bits
    // too): the dividend or the divisor brought up by the power of ten on
    // limbs of the stack, one division, and the rounding and the zeros on
    // the processor's own numbers — nothing allocated but the result, when it
    // leaves int64_t

    // The root at the scale t that gives `digits` digits: the whole part
    // of the square root of u·10^(2t - s), when 2t - s is not negative;
    // when it is, t is raised to make it so and the extra digits rounded
    // off after, with what the whole root left behind as a sticky bit. A
    // square root is never exactly at a half of its last digit.

    namespace detail {
        // The digits of m written backwards from `end` (at most 39), the
        // first returned: 10^19 off the top by the invariant divisor, the
        // chunks by constant divisions
        SGCL_API char* wide_digits(char* end, Wide m) noexcept;

        // The digits of |u|: in `room` when 128 bits hold it, in `big`
        // otherwise
        SGCL_INLINE_HOT std::string_view decimal_text(const big_integer& u, char (&room)[40], std::string& big) noexcept {
            if (Wide m; magnitude_wide(u, m)) {
                char* first = wide_digits(room + 40, m);
                return {first, size_t(room + 40 - first)};
            }
            append_digits(big, u);
            return big;
        }

        // Text built on the stack while it is short
        struct ShortText {
            char room[96];
            size_t size = 0;

            SGCL_INLINE_HOT void append(const char* p, size_t n) noexcept {
                sgcl::detail::copy_bytes(room + size, p, n);
                size += n;
            }

            SGCL_INLINE_HOT void append(size_t n, char c) noexcept {
                sgcl::detail::fill_bytes(room + size, c, n);
                size += n;
            }
        };

        // A long text written in place into a string sized before it
        // (StringAccess::filled): no copy of the characters
        struct LongText {
            char* at;

            SGCL_INLINE_HOT void append(const char* p, size_t n) noexcept {
                sgcl::detail::copy_bytes(at, p, n);
                at += n;
            }

            SGCL_INLINE_HOT void append(size_t n, char c) noexcept {
                sgcl::detail::fill_bytes(at, c, n);
                at += n;
            }
        };
    }

    // txt::format: {} is to_string; {:f} and {:.Nf} (and {:.N}) the value
    // at N places, rounded half-even ({:f} alone as it is); {:e} and {:.Ne}
    // scientific, with every digit or rounded half-even to N after the
    // point and padded with zeros to them; + and a space for the sign of a
    // value not negative, the width, the fill and the alignment (right by
    // default), the zeros of {:010.2f} after the sign
    SGCL_API void format_value(txt::format_sink& out, const decimal& v, const txt::format_spec& spec);

    SGCL_API std::ostream& operator<<(std::ostream& os, const decimal& v);
}

// Which specifications a decimal takes, for the pattern checked where it is
// compiled; the writing is format_value's, above
template<>
struct sgcl::txt::formatter<sgcl::math::decimal> {
    SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
        return !type || type == 'f' || type == 'e';
    }

    SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
        return true;
    }
};

template<>
struct std::hash<sgcl::math::decimal> {
    SGCL_INLINE_HOT size_t operator()(const sgcl::math::decimal& v) const noexcept {
        return v._hash();
    }
};

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::decimal) == 24);
    static_assert(alignof(sgcl::math::decimal) == 8);
}
#endif
// ABI layout end
