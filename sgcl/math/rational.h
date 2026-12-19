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
#include <sgcl/core/string.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/math/parse_error.h>
#include <sgcl/txt/format.h>

#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iosfwd>     // operator<< (std::ostream), defined in the library
#include <tuple>
#include <type_traits>
#include <utility>

// A fraction of two whole numbers of any size, always in lowest terms:
// what Go's math/big.Rat is, with the manners of a number. The operators
// are the arithmetic's own and nothing is ever rounded — 1/3 + 1/3 + 1/3
// is 1 — and a big_integer or any whole number of the language goes where a
// rational is wanted, so r * 2, r < 1 and r == big_integer(5) are written
// as they read.
//
// Two big_integers, the numerator with the sign and the denominator above
// zero with no factor in common with it, so each value has one form and
// equality compares the parts. Like big_integer it is a value built of
// immutable objects: a copy is four words, the objects are shared, and it
// lives where a tracked_ptr may. The sums and products take the common
// factors out as Knuth does (TAOCP vol. 2, 4.5.1), so the gcds are of the
// smaller numbers.
//
// A denominator of zero, the inverse of zero, NaN and the infinities made
// into a fraction are errors of the program (domain_error); text that is
// not a fraction is an expected with the reason.
namespace sgcl::inline v1::math {
    class big_float;

    namespace detail {
        // n (not zero) divided by f as many times as f divides it, at most
        // `limit` times; the count returned. The powers f, f², f⁴, … while
        // they divide, then back down, as GMP's mpz_remove: about 2·log2 k
        // divisions for a count k, where one division by f at a time would
        // be k passes over a number of the text's length (quadratic: the
        // zeros of a decimal with a million of them)
        SGCL_API uint64_t remove_power(big_integer& n, const big_integer& f, uint64_t limit) noexcept;

        struct RationalAccess;   // src/math/number_access.h (the library's alone)
    }

    class rational {
    public:
        // Zero
        SGCL_INLINE_HOT rational() noexcept
        : _denominator(1) {
        }

        // n/1, implicitly, from any whole number but bool (allocates
        // nothing for a value int64_t holds, as big_integer)
        template<std::integral T>
        requires (!std::is_same_v<std::remove_cv_t<T>, bool>)
        SGCL_INLINE_HOT rational(T value) noexcept
        : _numerator(value)
        , _denominator(1) {
        }

        // n/1, implicitly
        SGCL_INLINE_HOT rational(big_integer value) noexcept
        : _numerator(std::move(value))
        , _denominator(1) {
        }

        // numerator/denominator in lowest terms, the sign on the numerator;
        // a denominator of zero is domain_error
        SGCL_INLINE_HOT rational(big_integer numerator, big_integer denominator)
        : _numerator(std::move(numerator))
        , _denominator(std::move(denominator)) {
            if (_denominator.sign() == 0) {
                throw domain_error("sgcl::math::rational: a denominator of zero");
            }
            _reduce();
        }

        // The double exactly — every finite double is a fraction whose
        // denominator is a power of two, and that is the one given: so
        // rational(0.1) is 3602879701896397/36028797018963968 and not 1/10.
        // NaN and the infinities are domain_error.
        SGCL_API explicit rational(double value);

        // Not from a bool (which would arrive as a whole number), nor from
        // a long double (which would arrive rounded to a double); the bool
        // one a template taking a bool alone, not a pointer ("3/4" goes to
        // the constructor from text: a const char* to bool is a standard
        // conversion, which beats the user-defined one to string), as big_integer's
        template<std::same_as<bool> B>
        rational(B) = delete;
        SGCL_API explicit rational(long double) = delete;

        // A fraction "3/4", "-5", "+0/7", or a decimal "-0.125", "1.5e-3",
        // ".5", "7.", "2E10": an optional sign, then digits and a slash
        // and digits (no sign in the denominator), or a decimal with an
        // optional exponent; nothing else, no space. A denominator of zero
        // and an exponent past a million either way are errors of the data
        // — the second because a few bytes would ask for megabytes — at the
        // offset of the denominator or the exponent.
        SGCL_API static expected<rational, parse_error> parse(string_view text) noexcept;

        // The number a literal in the program writes: parse's value, or
        // bad_expected_access<parse_error> with parse's message. Input is
        // parsed; a text the program itself wrote is constructed
        // (DESIGN 234)
        SGCL_INLINE_HOT explicit rational(string_view text)
        : rational(parse(text).value()) {
        }

        // A null pointer is no number (a string_view would take it in
        // C++20, DESIGN 962); a literal 0 is the integer's
        rational(std::nullptr_t) = delete;

        // A move is the copy: the parts' limbs are shared words, so the
        // copy costs what the move would, less the clearing of the source,
        // and the source keeps its value (a big_integer moved from is
        // zero, and 0/0 or n/0 is no rational)
        SGCL_API rational(const rational&) noexcept = default;
        rational& operator=(const rational&) noexcept = default;

        SGCL_INLINE_HOT rational(rational&& other) noexcept
        : rational(static_cast<const rational&>(other)) {
        }

        SGCL_INLINE_HOT rational& operator=(rational&& other) noexcept {
            return *this = static_cast<const rational&>(other);
        }

        // The numerator, with the sign, and the denominator, above zero
        // and with no factor in common with it
        SGCL_INLINE_HOT const big_integer& numerator() const noexcept {
            return _numerator;
        }

        SGCL_INLINE_HOT const big_integer& denominator() const noexcept {
            return _denominator;
        }

        SGCL_INLINE_HOT friend rational operator+(const rational& a, const rational& b) noexcept {
            return _add(a, b, false);
        }

        SGCL_INLINE_HOT friend rational operator-(const rational& a, const rational& b) noexcept {
            return _add(a, b, true);
        }

        // (a/b)·(c/d) with gcd(a, d) and gcd(c, b) taken out first, so the
        // product is in lowest terms without a gcd of the products
        SGCL_INLINE_HOT friend rational operator*(const rational& a, const rational& b) noexcept {
            if (a._denominator == 1 && b._denominator == 1) {
                return rational(a._numerator * b._numerator, Reduced{});
            }
            big_integer g1 = a._numerator.gcd(b._denominator);
            big_integer g2 = b._numerator.gcd(a._denominator);
            return rational(Reduced{}, (a._numerator / g1) * (b._numerator / g2),
                            (a._denominator / g2) * (b._denominator / g1));
        }

        // A division by zero is domain_error
        SGCL_INLINE_HOT friend rational operator/(const rational& a, const rational& b) {
            return a * b.inverse();
        }

        SGCL_INLINE_HOT rational operator-() const noexcept {
            return rational(Reduced{}, -_numerator, _denominator);
        }

        SGCL_INLINE_HOT rational& operator+=(const rational& b) noexcept {
            return *this = *this + b;
        }

        SGCL_INLINE_HOT rational& operator-=(const rational& b) noexcept {
            return *this = *this - b;
        }

        SGCL_INLINE_HOT rational& operator*=(const rational& b) noexcept {
            return *this = *this * b;
        }

        SGCL_INLINE_HOT rational& operator/=(const rational& b) {
            return *this = *this / b;
        }

        // Lowest terms make equality a comparison of the parts
        SGCL_INLINE_HOT friend bool operator==(const rational& a, const rational& b) noexcept {
            return a._numerator == b._numerator && a._denominator == b._denominator;
        }

        // a/b against c/d as a·d against c·b (the denominators above zero)
        SGCL_INLINE_HOT friend std::strong_ordering operator<=>(const rational& a, const rational& b) noexcept {
            int sa = a._numerator.sign();
            int sb = b._numerator.sign();
            if (sa != sb) {
                return sa <=> sb;
            }
            if (a._denominator == b._denominator) {
                return a._numerator <=> b._numerator;
            }
            return a._numerator * b._denominator <=> b._numerator * a._denominator;
        }

        SGCL_INLINE_HOT rational abs() const noexcept {
            return _numerator.sign() < 0 ? -*this : *this;
        }

        // 1/x; the inverse of zero is domain_error
        SGCL_INLINE_HOT rational inverse() const {
            if (_numerator.sign() == 0) {
                throw domain_error("sgcl::math::rational::inverse: the inverse of zero");
            }
            if (_numerator.sign() < 0) {
                return rational(Reduced{}, -_denominator, -_numerator);
            }
            return rational(Reduced{}, _denominator, _numerator);
        }

        // x^exponent, a negative exponent the power of the inverse: (2/3)^-2
        // is 9/4; zero to a negative power is domain_error, and 0^0 is 1.
        // The parts are raised each (a power of a fraction in lowest terms
        // is in lowest terms).
        SGCL_API rational pow(int64_t exponent) const;

        // The largest whole number not above, and the smallest not below
        SGCL_INLINE_HOT big_integer floor() const noexcept {
            auto [q, r] = _numerator.div_rem(_denominator);
            return r.sign() < 0 ? q - 1 : q;
        }

        SGCL_INLINE_HOT big_integer ceil() const noexcept {
            auto [q, r] = _numerator.div_rem(_denominator);
            return r.sign() > 0 ? q + 1 : q;
        }

        // "3/4", "-5" for a whole number
        SGCL_API string to_string() const;

        // The value with `places` digits after the point, rounded to the
        // nearest and a half away from zero, as Go's FloatString and the
        // rounding taught at school: 2/3 is "0.667", -1/8 to two places
        // "-0.13", 1/2 to none "1". A negative value keeps its minus when
        // it rounds to zero ("-0.00"), as printf does; no places, no point.
        // More places than a string holds is length_error, before anything
        // is computed.
        SGCL_API string to_decimal(size_t places) const;

        // The nearest double, a tie to the even one — rounded once, from the
        // exact value (so not the quotient of the two parts' doubles, which
        // rounds three times); past the largest double an infinity of the
        // sign, below the smallest a zero of the sign
        SGCL_API double to_double() const noexcept;

    private:
        struct Reduced {};

        // A text as parse reads it, before any reduction: the value is
        // numerator / denominator / 10^scale, the sign on the numerator. A
        // fraction ("3/4") has its denominator as written and a scale of 0;
        // a decimal a denominator of 1 and the length of its fraction less
        // the exponent as the scale, never below 0 (a whole number's tens
        // are in the numerator), the zeros at the end of its digits already
        // taken off the scale while it lasts
        struct Parts {
            big_integer numerator;
            big_integer denominator;
            int64_t scale = 0;
        };

        SGCL_API static expected<Parts, parse_error> _read(string_view text) noexcept;

        // parse's body over the characters where they lie (DESIGN 952)
        SGCL_API static expected<rational, parse_error> _parse(string_view text) noexcept;

        // The parts already in lowest terms, the denominator above zero
        SGCL_INLINE_HOT rational(Reduced, big_integer numerator, big_integer denominator) noexcept
        : _numerator(std::move(numerator))
        , _denominator(std::move(denominator)) {
        }

        SGCL_INLINE_HOT rational(big_integer whole, Reduced) noexcept
        : _numerator(std::move(whole))
        , _denominator(1) {
        }

        SGCL_API void _reduce() noexcept;

        // a/b ± c/d, Knuth's way: with g = gcd(b, d), the numerator
        // t = a·(d/g) ± c·(b/g) and the denominator (b/g)·d, of which only
        // a factor of g can be common with t — so the second gcd is of t
        // and g, not of t and the whole product
        SGCL_API static rational _add(const rational& x, const rational& y, bool subtract) noexcept;

        SGCL_INLINE_HOT size_t _hash() const noexcept {
            std::hash<big_integer> h;
            size_t x = h(_numerator);
            return x ^ (h(_denominator) + 0x9e3779b97f4a7c15ull + (x << 6) + (x >> 2));
        }

        big_integer _numerator;
        big_integer _denominator;

        friend struct std::hash<rational>;
        friend struct detail::RationalAccess;
        friend class big_float;   // parse reads a decimal through _read, without the reduction
    };

    // The exponent E of the value (2^E <= |x| < 2^(E+1)) decides how many
    // bits the double keeps: 53, or fewer for a subnormal; the quotient of
    // |n|·2^k by d to that many bits, its remainder against half the
    // divisor for the rounding, and a scaling that is exact

    // txt::format: {} is to_string ("3/4"), {:f} and {:.Nf} (and {:.N})
    // to_decimal with N places, six when none is given, as for a double;
    // + and a space for the sign of a value not negative, the width, the
    // fill and the alignment (right by default, as for any number), the
    // zeros of {:010.3f} after the sign
    SGCL_API void format_value(txt::format_sink& out, const rational& v, const txt::format_spec& spec);

    SGCL_API std::ostream& operator<<(std::ostream& os, const rational& v);
}

// Which specifications a rational takes, for the pattern checked where it
// is compiled; the writing is format_value's, above
template<>
struct sgcl::txt::formatter<sgcl::math::rational> {
    SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
        return !type || type == 'f';
    }

    SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
        return true;
    }
};

template<>
struct std::hash<sgcl::math::rational> {
    SGCL_INLINE_HOT size_t operator()(const sgcl::math::rational& v) const noexcept {
        return v._hash();
    }
};

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::rational) == 32);
    static_assert(alignof(sgcl::math::rational) == 8);
}
#endif
// ABI layout end
