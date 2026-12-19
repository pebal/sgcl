//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/rounding.h>
#include <sgcl/core/string.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/math/decimal.h>
#include <sgcl/math/detail/limb.h>
#include <sgcl/math/parse_error.h>
#include <sgcl/math/rational.h>
#include <sgcl/txt/format.h>

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstring>
#include <concepts>
#include <cstdint>
#include <functional>
#include <iosfwd>     // operator<< (std::ostream), defined in the library
#include <memory>
#include <string>
#include <type_traits>

// A binary floating-point number of any precision: what Go's math/big.Float
// is, as a value. A sign, a mantissa of at most `precision` bits, a binary
// exponent, and every result rounded to the precision in one of the modes
// of sgcl::rounding — Go's six (half_even is ToNearestEven, half_up
// ToNearestAway, down ToZero, up AwayFromZero, floor, ceiling) and
// half_down and unnecessary besides.
//
// Precision and mode belong to the value, as Go keeps them on the receiver:
// a result has the larger precision of its two operands and the mode of
// the left one, a precision of 0 (the default value, +0) taking the
// other's. A whole number comes in exactly at 64 bits (more for a longer
// big_integer), a double exactly at 53, as Go's SetInt64, SetInt and
// SetFloat64 do; a fraction, a decimal and text are rounded once to the
// precision asked for.
//
// There is ±0 and ±infinity and no NaN: an operation that would make one
// (∞ - ∞, 0·∞, 0/0, ∞/∞, the square root of a negative number) is an error
// of the program, domain_error, where Go panics with ErrNaN. The exponent
// has Go's range: with the value written 0.m × 2^exp, exp within int32_t;
// past it the result is an infinity or a zero of its sign.
//
// The mantissa is a big_integer without the zeros at its end, so a value
// whose mantissa fits in 63 bits allocates nothing; a big_float holds a
// tracked_ptr through it and lives where one may.
namespace sgcl::inline v1::math {
    namespace detail {
        struct BigFloatAccess;   // src/math/number_access.h (the library's alone)
    }

    class big_float {
        enum Form : uint8_t {
            Zero,
            Finite,
            Infinite
        };

    public:
        // +0 at precision 0: an operand that takes the other's precision
        SGCL_INLINE_HOT big_float() noexcept
        : _exponent(0)
        , _precision(0)
        , _mode(rounding::half_even)
        , _form(Zero)
        , _negative(false) {
        }

        // A whole number exactly, at 64 bits (128 for the compiler's 128-bit
        // types), implicitly: x * 2, x + 1 and x < 0 read as written
        template<std::integral T>
        requires (!std::is_same_v<std::remove_cv_t<T>, bool>)
        big_float(T value) noexcept
        : big_float(big_integer(value), sizeof(T) > 8 ? 128u : 64u, rounding::half_even) {
        }

        // A big_integer exactly, at 64 bits or its length if longer
        SGCL_API big_float(const big_integer& value) noexcept;

        // A double exactly, at 53 bits; ±0 and the infinities as themselves,
        // NaN domain_error
        SGCL_API explicit big_float(double value);

        template<std::same_as<bool> B>
        big_float(B) = delete;
        SGCL_API explicit big_float(long double) = delete;

        // Rounded to `precision` bits by `mode` (1 to 2^32 - 1 bits; 0 is
        // invalid_argument for a value that is not zero). A whole number of
        // the language has a form of its own, exact before the rounding: it
        // would otherwise reach the double's and be rounded to 53 bits first
        // (9007199254740993 at 200 bits would come out …992)
        template<std::integral T>
        requires (!std::is_same_v<std::remove_cv_t<T>, bool>)
        big_float(T value, uint32_t precision, rounding mode = rounding::half_even)
        : big_float(big_integer(value), precision, mode) {
        }

        SGCL_API big_float(const big_integer& value, uint32_t precision, rounding mode = rounding::half_even);
        SGCL_API big_float(double value, uint32_t precision, rounding mode = rounding::half_even);
        SGCL_API big_float(const rational& value, uint32_t precision, rounding mode = rounding::half_even);
        SGCL_API big_float(const decimal& value, uint32_t precision, rounding mode = rounding::half_even);
        SGCL_API big_float(const big_float& value, uint32_t precision, rounding mode);

        // A move is the copy, as rational's: the mantissa's limbs are a shared
        // word, and a big_integer moved from is zero, which a finite value's
        // mantissa never is
        SGCL_API big_float(const big_float&) noexcept = default;
        big_float& operator=(const big_float&) noexcept = default;

        SGCL_INLINE_HOT big_float(big_float&& other) noexcept
        : big_float(static_cast<const big_float&>(other)) {
        }

        SGCL_INLINE_HOT big_float& operator=(big_float&& other) noexcept {
            return *this = static_cast<const big_float&>(other);
        }

        SGCL_INLINE_HOT static big_float infinity(bool negative = false) noexcept {
            big_float f;
            f._form = Infinite;
            f._negative = negative;
            return f;
        }

        // A number in decimal ("-1.5", "2.5e-300", ".5", "7.") or in
        // hexadecimal with a binary exponent ("0x1.8p3", "0x.cp-1"), or
        // "Inf"/"Infinity" with a sign, any case; rounded once to the
        // precision by the mode. A decimal exponent past a million either
        // way is an error of the data, as for rational and decimal, and so
        // is a binary exponent past 3400000 (where a decimal's million
        // reaches): a few bytes would otherwise ask for a value whose text
        // takes hours to write. With rounding::unnecessary a text the
        // precision does not hold exactly is an error of the data too
        // (whether it is exact is the text's to say); a precision of 0 for
        // a text that is not zero is invalid_argument, an error of the
        // program.
        SGCL_API static expected<big_float, parse_error> parse(string_view text, uint32_t precision = 64,
                                                      rounding mode = rounding::half_even);

        // The number a literal in the program writes, at 64 bits: parse's
        // value, or bad_expected_access<parse_error>
        SGCL_INLINE_HOT explicit big_float(string_view text)
        : big_float(parse(text).value()) {
        }

        // A null pointer is no number (a string_view would take it in
        // C++20, DESIGN 962); a literal 0 is the integer's
        big_float(std::nullptr_t) = delete;

        // The arithmetic, each result rounded once to the larger precision
        // of the two by the left one's mode; a result that would be NaN is
        // domain_error; x / 0 is an infinity of the sign, 0 / 0 domain_error
        friend big_float operator+(const big_float& a, const big_float& b) {
            return _add(a, b, false);
        }

        friend big_float operator-(const big_float& a, const big_float& b) {
            return _add(a, b, true);
        }

        friend big_float operator*(const big_float& a, const big_float& b);
        friend big_float operator/(const big_float& a, const big_float& b);

        SGCL_INLINE_HOT big_float operator-() const noexcept {
            big_float f = *this;
            f._negative = !f._negative;
            return f;
        }

        SGCL_INLINE_HOT big_float& operator+=(const big_float& b) {
            return *this = *this + b;
        }

        SGCL_INLINE_HOT big_float& operator-=(const big_float& b) {
            return *this = *this - b;
        }

        SGCL_INLINE_HOT big_float& operator*=(const big_float& b) {
            return *this = *this * b;
        }

        SGCL_INLINE_HOT big_float& operator/=(const big_float& b) {
            return *this = *this / b;
        }

        // The square root at this precision, by this mode; -0 is -0, a
        // value below zero domain_error
        SGCL_API big_float sqrt() const;

        SGCL_INLINE_HOT big_float abs() const noexcept {
            big_float f = *this;
            f._negative = false;
            return f;
        }

        // -1, 0 or 1; -0 is 0
        SGCL_INLINE_HOT int sign() const noexcept {
            return _form == Zero ? 0 : _negative ? -1 : 1;
        }

        // Whether the sign is set: -0 and the negative numbers
        SGCL_INLINE_HOT bool signbit() const noexcept {
            return _negative;
        }

        SGCL_INLINE_HOT uint32_t precision() const noexcept {
            return _precision;
        }

        SGCL_INLINE_HOT rounding mode() const noexcept {
            return _mode;
        }

        SGCL_INLINE_HOT bool is_infinite() const noexcept {
            return _form == Infinite;
        }

        // Whether the value is a whole number (zero included, the infinities not)
        SGCL_INLINE_HOT bool is_integer() const noexcept {
            return _form == Zero || (_form == Finite && _exponent >= 0);
        }

        // The exponent of the value written 0.m × 2^exp with 0.5 <= m < 1,
        // Go's MantExp; 0 for zero and the infinities
        SGCL_INLINE_HOT int64_t exponent() const noexcept {
            return _form == Finite ? _exponent + int64_t(_mantissa.bit_length()) : 0;
        }

        // The values, whatever the precisions: +0 == -0; -∞ below every
        // number, +∞ above
        friend bool operator==(const big_float& a, const big_float& b) noexcept {
            return _compare(a, b) == 0;
        }

        SGCL_API friend std::weak_ordering operator<=>(const big_float& a, const big_float& b) noexcept;

        // The shortest decimal that reads back to this value at this
        // precision: "0.1", "1e+100", "-3.75", "+Inf" — plain, but for an
        // exponent below -4 or of 21 and more (Go's String chooses at 6, which
        // writes a million as 1e+06)
        SGCL_API string to_string() const;

        // The shortest decimal that reads back, in scientific form:
        // "1e-01", "1.5e+02", "-3.75e+00", at least two digits of exponent
        string to_scientific() const;

        // The exact value in hexadecimal, as C's %a writes a double: the first
        // bit before the point, the rest in hexadecimal digits, the binary
        // exponent — "0x1.8p+3", "-0x1p-1074", "0x0p+0"; parse reads it back
        string to_hex() const;

        // The nearest double, a tie to the even one (subnormals with the bits
        // they have, infinities past the largest)
        SGCL_API double to_double() const noexcept;

        // The value rounded to a whole number, towards zero by default (Go's
        // Int); the infinities are domain_error
        SGCL_API big_integer to_big_integer(rounding mode = rounding::down) const;

        // The value as a fraction, exactly; the infinities are domain_error
        SGCL_API rational to_rational() const;

        // The value as a decimal, exactly (every binary fraction ends in
        // decimal): a mantissa of p bits and an exponent of -e are about
        // 0.3p + 0.7e digits; the infinities are decimal's, -0 is 0
        SGCL_API decimal to_decimal() const;

    private:
        static constexpr uint32_t MaxPrecision = 0xffffffffu;

        SGCL_API static big_float _add(const big_float& a, const big_float& b, bool subtract);
        SGCL_API static int _compare(const big_float& a, const big_float& b) noexcept;
        SGCL_API static big_float _round(bool negative, big_integer m, int64_t e, bool sticky, uint32_t precision, rounding mode);
        SGCL_API static big_float _round_limbs(bool negative, const detail::Limb* p, size_t n, int64_t e, bool sticky,
                                      uint32_t precision, rounding mode);
        static uint32_t _precision_of(const big_float& a, const big_float& b) noexcept {
            return std::max(a._precision, b._precision);
        }
        static rounding _mode_of(const big_float& a, const big_float& b) noexcept {
            return a._precision ? a._mode : b._mode;
        }
        SGCL_API decimal _shortest() const;

        // |value| as a decimal that every rounding to a scale up to s
        // rounds as the exact value: its floor at scale s + 1, and when
        // something is left below, a digit 1 past it (no boundary of such
        // a rounding lies strictly between two numbers at scale s + 1).
        // What the formats with a count of digits round, in place of the
        // exact decimal, whose digits are as many as the exponent's
        SGCL_API decimal _decimal_rounding_as(int64_t s) const;

        // |n| / d (d above zero) with n's sign, to precision + 2 bits and
        // the remainder as a sticky bit, rounded once: the constructor from
        // a rational, and parse's decimals, which need no lowest terms (the
        // quotient has at least precision + 2 bits and the sticky bit is
        // exact either way, so the rounded value is the same). With
        // refuse_inexact, nullopt for a value the precision does not hold
        // exactly instead of the rounding (rounding::unnecessary's
        // domain_error)
        SGCL_API static optional<big_float> _of_fraction(const big_integer& n, const big_integer& d, uint32_t precision,
                                                rounding mode, bool refuse_inexact);

        // Go's Text: 'e', 'f', 'g' with `digits` digits after the point ('g':
        // significant), or the fewest that read back for -1; 'p' (-0x.dddp±e,
        // the exact mantissa); 'x' (-0x1.dddp±ee, `digits` hexadecimal digits
        // or as many as the value has for -1). What txt::format writes, and the
        // tests' road to Go's own texts
        SGCL_API string _text(char format, int digits) const;

        // parse's body over the characters where they lie (DESIGN 952)
        SGCL_API static expected<big_float, parse_error> _parse(string_view text, uint32_t precision, rounding mode);

        big_integer _mantissa;   // the magnitude, odd (its zeros at the end dropped) for a finite value
        int64_t _exponent;       // the value is ±mantissa · 2^exponent
        uint32_t _precision;
        rounding _mode;
        Form _form;
        bool _negative;

        friend struct std::hash<big_float>;
        friend struct detail::BigFloatAccess;
        friend void format_value(txt::format_sink& out, const big_float& v, const txt::format_spec& spec);
    };

    namespace detail {
        // Go's MinExp and MaxExp: the range of exp in 0.m × 2^exp
        constexpr int64_t FloatMinExp = INT32_MIN;
        constexpr int64_t FloatMaxExp = INT32_MAX;

        // The largest binary exponent parse reads in a hexadecimal text,
        // either way: past the reach of a decimal exponent of a million
        // (10^1000000 is about 2^3321929), so that what a decimal text
        // reads back from to_hex reads too, while "0x1p-2000000000" — a
        // value whose exact decimal has 1.4 billion digits, and whose
        // shortest text needs a power of ten of 600 million — does not
        constexpr int64_t FloatMaxTextExponent = 3'400'000;
    }

    namespace detail {
        // a << bits into r (an + bits/64 + 1 limbs, all written)
        SGCL_API size_t float_shift_left(Limb* r, const Limb* a, size_t an, uint64_t bits) noexcept;

        SGCL_INLINE_HOT bool float_bit(const Limb* p, size_t n, size_t i) noexcept {
            return i / 64 < n && ((p[i / 64] >> (i % 64)) & 1);
        }

        // Working limbs of an operation: on the stack up to 320 (20480 bits),
        // where the transforms of a few thousand bits want no call to malloc
        class FloatScratch {
        public:
            explicit FloatScratch(size_t n)
            : _p(n <= Inline ? _inline : (_heap = std::make_unique_for_overwrite<Limb[]>(n)).get()) {
            }

            FloatScratch(const FloatScratch&) = delete;
            FloatScratch& operator=(const FloatScratch&) = delete;

            Limb* get() noexcept {
                return _p;
            }

        private:
            static constexpr size_t Inline = 320;
            Limb _inline[Inline];
            std::unique_ptr<Limb[]> _heap;
            Limb* _p;
        };

        // whether a bit below i is set
        SGCL_API bool float_any_below(const Limb* p, size_t i) noexcept;
    }

    // The magnitude in limbs p[0..n) times 2^e rounded to `precision` bits,
    // as _round below, but on the limbs: the kept bits shifted down once into
    // working memory, the one added there, and the mantissa without its zeros
    // at the end made in one object (none for 63 bits or fewer)

    // The magnitude m·2^e (plus something below its last bit when sticky)
    // rounded to `precision` bits: the bits past it dropped, one added by
    // the mode, a carry that makes 2^precision taking one bit off; the zeros
    // at the end dropped; the range of the exponent checked. A caller that
    // sets sticky gives at least precision + 2 bits, so that the bit below
    // the last kept one is known exactly

    // n/d to precision + 2 bits and the remainder as sticky

    SGCL_API big_float operator*(const big_float& a, const big_float& b);

    SGCL_API big_float operator/(const big_float& a, const big_float& b);

    namespace detail {
        // floor(a·2^twos·10^tens) of a above zero, and whether it is exact,
        // with power = 10^|tens| made once by the caller: a product and a
        // shift for tens not below zero, one division (of a short quotient:
        // a pass over the dividend) for tens below it
        SGCL_API big_integer float_scaled_floor(const big_integer& a, int64_t twos, int64_t tens, const big_integer& power,
                                              bool& exact);
    }

    // The shortest decimal within half a unit of the last place either side
    // (a quarter below a power of two, where the next value down is nearer;
    // the ends of the interval in when the mantissa is even, as rounding to
    // nearest-even reads them back): the fewest significant digits k for
    // which a number of k digits lies inside — searched from the digits the
    // two ends share, the question being true for every k past the first —
    // and of those the nearest to the value.
    //
    // The value and the two ends are taken at a decimal scale s that makes
    // 2^E·10^s >= 40 — the interval at least 30 units wide (40, but 30 below
    // a power of two) — as whole parts and whether each is exact: a whole
    // number then always lies strictly inside, so
    // every candidate is a whole number at that scale, and the work is that
    // of the precision's digits and one power of ten of the exponent's — not
    // of the value's every digit, of which 2^-3000000 has two million

    namespace detail {
        // A decimal not below zero as Go's decimal type writes it: the
        // digits without zeros at either end and the place of the point,
        // the value 0.digits × 10^point; no digits for zero
        struct GoDigits {
            std::string digits;
            int64_t point = 0;
        };

        SGCL_API GoDigits go_digits(const decimal& d);

        // %e with `places` digits after the point: d.ddde±dd
        SGCL_API std::string go_format_e(const GoDigits& g, int64_t places);

        // %f with `places` digits after the point
        SGCL_API std::string go_format_f(const GoDigits& g, int64_t places);
    }

    inline string big_float::to_scientific() const {
        return _text('e', -1);
    }

    namespace detail {
        // Go's hexadecimal exponent of at least two digits as C's %a writes
        // it, with as many as it takes
        SGCL_API string c_hex(const string& go);
    }

    inline string big_float::to_hex() const {
        return detail::c_hex(_text('x', -1));
    }

    // txt::format: {} the shortest (to_string()); {:e} {:f} {:g} with the
    // precision as digits after the point (significant ones for g), the
    // shortest that reads back when none is given (Go's formats); {:a} the
    // hexadecimal (to_hex(), or rounded to the precision's hexadecimal
    // digits); + and a space for the sign of a number not negative, width,
    // fill and alignment; the infinities as "+Inf" and "-Inf" whatever is asked
    SGCL_API void format_value(txt::format_sink& out, const big_float& v, const txt::format_spec& spec);

    SGCL_API std::ostream& operator<<(std::ostream& os, const big_float& v);
}

template<>
struct sgcl::txt::formatter<sgcl::math::big_float> {
    SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
        return !type || type == 'e' || type == 'f' || type == 'g' || type == 'a';
    }

    SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
        return true;
    }
};

template<>
struct std::hash<sgcl::math::big_float> {
    SGCL_API size_t operator()(const sgcl::math::big_float& v) const noexcept;
};

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::big_float) == 32);
    static_assert(alignof(sgcl::math::big_float) == 8);
}
#endif
// ABI layout end
