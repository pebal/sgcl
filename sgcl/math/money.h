//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/math/decimal.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/rounding.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/parse_error.h>
#include <sgcl/txt/currency.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/number.h>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <utility>

// An amount of a currency (Fowler's Money, JSR 354's MonetaryAmount): a
// math::decimal and a txt::currency. Arithmetic only within one currency: a
// sum of PLN and EUR is a program error (std::invalid_argument naming both),
// never a silent conversion; money() is the zero of no currency, which adds
// to any currency as zero. +, - and * by a decimal are exact (the scale
// grows); a division and every rounding say how (rounding::half_even by
// default, the banker's rounding of accounting), to the currency's digits
// (CLDR's: 2 for PLN, 0 for JPY, 3 for BHD).
//
// allocate() splits an amount into parts proportional to ratios that sum
// to exactly the amount at the currency's digits — 100 PLN by {1, 1, 1} is
// 33.34, 33.33, 33.33: each part the whole minor units of its share, and
// the units left over given one each to the parts of the largest
// remainders (ties: the earlier part first). How it works: the amount in
// minor units M, the ratios' sum S; part i's units are M·r_i / S cut
// towards zero (one exact decimal multiplication and one division each),
// the remainders M·r_i mod S sorted once (n log n) for the units left over,
// fewer than n of them. Memory: the parts, and two decimals per part while
// it runs. At most 2^20 parts (std::invalid_argument past it).
//
// The text form, to_string() and parse(): "12.50 PLN", the amount at least
// at the currency's digits and the code; parse also reads "PLN 12.50". It
// is the type's text in every format (to_text/from_text: a JSON string, a
// CSV field), so an amount is never a JSON number a reader might take for a
// double, and what {} of txt::format writes (format_value). format() writes
// it for people in a locale ("12,50 zł").
//
// A value of 32 bytes; it holds a decimal (a tracked word), so it lives
// where one may.
namespace sgcl::inline v1::math {
    namespace detail {
        struct MoneyAccess;   // src/math/number_access.h (the library's alone)
    }

    class money {
    public:
        // The zero of no currency: it adds to an amount of any currency as
        // zero and takes that currency
        money() noexcept = default;

        // A copy shares the amount's value, as a decimal's copy; a move
        // hands it on and leaves money() behind, the zero of no currency,
        // as a default-constructed money (RULES 4); a money moved into
        // itself keeps its value
        money(const money&) noexcept = default;
        money& operator=(const money&) noexcept = default;

        SGCL_INLINE_HOT money(money&& other) noexcept
        : _amount(std::move(other._amount))
        , _currency(other._currency) {
            other._moved_from();
        }

        SGCL_INLINE_HOT money& operator=(money&& other) noexcept {
            if (this != &other) {
                _amount = std::move(other._amount);
                _currency = other._currency;
                other._moved_from();
            }
            return *this;
        }

        // amount of c; no currency (std::invalid_argument: money() is the
        // zero of none) or an amount that is not finite (NaN, an infinity:
        // std::invalid_argument) is a broken contract
        SGCL_API money(const decimal& amount, const txt::currency& c);

        // minor_units of c at its digits: money(1250, PLN, std::in_place)
        // is 12.50 PLN, money(1250, JPY, std::in_place) 1250 JPY
        SGCL_API money(int64_t minor_units, const txt::currency& c, std::in_place_t);

        // A literal of the program: parse's value, or
        // bad_expected_access<parse_error> with parse's message (DESIGN 234)
        SGCL_INLINE_HOT explicit money(string_view text)
        : money(parse(text).value()) {
        }

        // A null pointer or a literal 0 is no amount (a string_view would
        // take either in C++20, DESIGN 962)
        money(std::nullptr_t) = delete;

        // "12.50 PLN" or "PLN 12.50": an amount (an optional '-', digits,
        // an optional point with digits after it; no exponent, no
        // separator), one space, and a code of three ASCII letters in any
        // case ("pln" is PLN). Text longer than 1024 bytes, or anything
        // else, is a parse_error at its first byte that does not fit; so is
        // a value whose text as to_string writes it is longer than 1024
        // bytes (the amount at the currency's digits: "1…1 PLN" of 1024
        // bytes is "1…1.00 PLN" of 1027), at the amount's end, so that
        // what to_string writes of a value parse read reads back
        SGCL_API static expected<money, parse_error> parse(string_view text) noexcept;

        SGCL_INLINE_HOT const decimal& amount() const noexcept {
            return _amount;
        }

        SGCL_INLINE_HOT const txt::currency& currency() const noexcept {
            return _currency;
        }

        // The amount in minor units at the currency's digits: 1250 for 12.50
        // PLN; an amount with more digits (12.505) or one int64_t does not
        // hold is std::domain_error (round() first)
        SGCL_API int64_t minor_units() const;

        // Rounded to the currency's digits
        SGCL_API money round(rounding r = rounding::half_even) const;

        // Rounded as cash is paid: the currency's cash digits and step —
        // 0.05 for CHF (12.53 is 12.55), whole forints for HUF
        SGCL_API money round_cash(rounding r = rounding::half_even) const;

        // Parts proportional to the ratios (each finite and >= 0, not all 0,
        // at most 2^20 of them; std::invalid_argument otherwise) that sum to
        // exactly the amount at the currency's digits (an amount with more
        // digits: std::domain_error, round() first). The ratios are read
        SGCL_API vector<money> allocate(span<const decimal> ratios) const;

        // The same, for ratios in braces: m.allocate({decimal(1), decimal(2)})
        SGCL_API vector<money> allocate(std::initializer_list<decimal> ratios) const;

        // parts equal parts (1 to 2^20; std::invalid_argument otherwise),
        // the first ones a minor unit larger where it does not divide
        SGCL_API vector<money> split(size_t parts) const;

        SGCL_API friend money operator+(const money& a, const money& b);
        SGCL_API friend money operator-(const money& a, const money& b);

        // Exact: the scale of the product is the sum of the scales
        SGCL_API friend money operator*(const money& a, const decimal& b);

        // The quotient at the currency's digits (money() of no currency); by
        // zero is std::domain_error, and so is a quotient not exact at the
        // digits under rounding::unnecessary
        SGCL_API money div(const decimal& by, rounding r = rounding::half_even) const;

        SGCL_INLINE_HOT money operator-() const {
            money m;
            m._amount = -_amount;
            m._currency = _currency;
            return m;
        }

        SGCL_INLINE_HOT money& operator+=(const money& b) {
            return *this = *this + b;
        }

        SGCL_INLINE_HOT money& operator-=(const money& b) {
            return *this = *this - b;
        }

        // The same currency and equal amounts: 1.0 PLN == 1.00 PLN
        SGCL_INLINE_HOT friend bool operator==(const money& a, const money& b) noexcept {
            return a._currency == b._currency && a._amount == b._amount;
        }

        // Ordered within one currency; unordered across currencies
        SGCL_INLINE_HOT friend std::partial_ordering operator<=>(const money& a, const money& b) noexcept {
            if (!(a._currency == b._currency)) {
                return std::partial_ordering::unordered;
            }
            return a._amount <=> b._amount;
        }

        SGCL_INLINE_HOT bool zero() const noexcept {
            return _amount.sign() == 0;
        }

        SGCL_INLINE_HOT bool negative() const noexcept {
            return _amount.sign() < 0;
        }

        // "12.50 PLN": the amount at least at the currency's digits (1.5
        // PLN is "1.50 PLN", 1.505 PLN "1.505 PLN"), a space, the code;
        // "0" for money()
        SGCL_API string to_string() const;

        // For people: the amount in the locale's way with the currency's
        // symbol ("12,50 zł" in pl, "PLN 12.50" in en), rounded half-even
        // to the currency's digits
        SGCL_API string format(const txt::locale& l = {}, txt::currency_display d = txt::currency_display::symbol) const;

        // The text form of the formats (field_list's text door)
        SGCL_INLINE_HOT string to_text() const {
            return to_string();
        }

        SGCL_API static optional<money> from_text(string_view text) noexcept;

        // txt::format: {} writes to_string's text in the field, with the
        // width, the fill and the alignment (right by default, as a
        // number's); no type and no precision, and the sign, '#' and '0'
        // change nothing. Nothing is allocated for an amount of up to 38
        // digits
        SGCL_API friend void format_value(txt::format_sink& out, const money& m, const txt::format_spec& spec) noexcept;

    private:
        // What a move leaves in the money moved from, beside decimal's own
        // reset: no currency, so that it is money() (the one place of it)
        SGCL_INLINE_HOT void _moved_from() noexcept {
            _currency = txt::currency();
        }

        // parse's body over the characters where they lie (DESIGN 952)
        SGCL_API static expected<money, parse_error> _parse(string_view text) noexcept;

        decimal _amount;
        txt::currency _currency;

        friend struct detail::MoneyAccess;
    };

    // m in the currency to at rate (units of to per unit of m's currency),
    // rounded to to's digits: the program's own rate and time, explicit. A
    // rate not finite or not above zero, or to of no currency, is
    // std::invalid_argument, checked first; rounding::unnecessary on a
    // product not exact at to's digits is std::domain_error
    SGCL_API money convert(const money& m, const txt::currency& to, const decimal& rate, rounding r = rounding::half_even);
}

// Which specifications a money takes: none but the width, the fill and the
// alignment, for the pattern checked where it is compiled; the writing is
// format_value's, above
template<>
struct sgcl::txt::formatter<sgcl::math::money> {
    SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
        return !type;
    }

    SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
        return false;
    }
};

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::money) == 32);
    static_assert(alignof(sgcl::math::money) == 8);
}
#endif
// ABI layout end
