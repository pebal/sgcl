//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The contracts of sgcl::math::decimal as C++ expressions (DESIGN 1297, 1298,
// 1337, 1574): the invariant and every public member's and free function's
// precondition, postcondition and throw clause, read against
// sgcl/math/decimal.h, src/math/decimal.cpp and the pages of
// docs/sgcl/math/decimal/. Part 1 of the class's proof; the domain program of
// tests/math/proof/ checks them over a whole small domain,
// tools/proof_tie.py ties each to its member, its body (in the header and in
// the source) and its page (tests/math/proof/decimal.tie).
//
// checked holds one decimal and has every public member of it with the same
// signature: each takes what it needs before the call, calls the member and
// checks on return the postcondition, on an exception the throw clause, and
// in both the invariant. A clause that does not hold calls
// on_violation(member, clause); a documented throw that happens calls
// on_reached(member, clause), so that the domain can say every documented
// throw was reached. The free functions (the operators, format_value,
// operator<<) are friends over checked.
//
// A contract states what the page states, and decides it apart from the
// member's code: a value as an unscaled whole number and a scale, compared
// and added by big_integer's exact arithmetic (the premise P-big), a rounding
// by the definition of its mode over the exact quotient (divided below, from
// core/rounding.md's sentences, never by the class's round_div), the text by
// the digits of the unscaled part (plain_of, scientific_of), the grammar of
// parse by a reader of its own (read_text), the nearest double by strtod of
// the value's digits (P-std). Where the code does otherwise than a page says,
// the clause states what the code does and its comment names the item of the
// proof file's open list.
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/rounding.h>
#include <sgcl/core/string.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/math/decimal.h>
#include <sgcl/math/parse_error.h>
#include <sgcl/math/rational.h>
#include <sgcl/txt/format.h>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace decimal_contract {
    using sgcl::expected;
    using sgcl::optional;
    using sgcl::pair;
    using sgcl::rounding;
    using sgcl::string;
    using sgcl::string_view;
    using sgcl::math::big_integer;
    using sgcl::math::decimal;
    using sgcl::math::parse_error;
    using sgcl::math::rational;
    using std::int32_t;
    using std::int64_t;
    using std::size_t;
    namespace txt = sgcl::txt;

    // The handlers the domain program sets: a clause that does not hold, a
    // documented throw (or a documented refusal of parse) that happened
    inline void (*on_violation)(const char* member, const char* clause) = nullptr;
    inline void (*on_reached)(const char* member, const char* clause) = nullptr;

    inline void check(bool ok, const char* m, const char* clause) {
        if (!ok && on_violation) {
            on_violation(m, clause);
        }
    }

    inline void reached(const char* m, const char* clause) {
        if (on_reached) {
            on_reached(m, clause);
        }
    }

    // ----- what the contracts compute apart from the class

    inline big_integer ten_to(int64_t k) {
        return big_integer(10).pow(k);
    }

    // The decimal digits of |u|, 1 for zero (big_integer's text, P-big)
    inline std::string digit_text(const big_integer& u) {
        return std::string(u.abs().to_string().as_string_view());
    }

    inline int64_t digits_of(const big_integer& u) {
        return int64_t(digit_text(u).size());
    }

    // Whether d is the finite value u · 10^-s, held as that unscaled part at
    // that scale
    inline bool same(const decimal& d, const big_integer& u, int64_t s) {
        return d.is_finite() && d.unscaled() == u && int64_t(d.scale()) == s;
    }

    inline bool fits_scale(int64_t s) {
        return s >= INT32_MIN && s <= INT32_MAX;
    }

    // The value of a finite decimal as a fraction; its scale within the
    // domain's bounds (the domain gives the members that multiply a value
    // out no scale far from the other's)
    inline rational value_of(const big_integer& u, int64_t s) {
        return s >= 0 ? rational(u, ten_to(s)) : rational(u * ten_to(-s));
    }

    // The place of the first digit of |n / d|, n and d not zero:
    // floor(log10 |n / d|), from the digit counts and one comparison
    inline int64_t place_of(const big_integer& n, const big_integer& d) {
        const int64_t a = digits_of(n) - digits_of(d);
        const big_integer x = n.abs();
        const big_integer y = d.abs();
        const bool below = a >= 0 ? x < y * ten_to(a) : x * ten_to(-a) < y;
        return below ? a - 1 : a;
    }

    // n · 10^-k / d rounded to a whole number by `mode`, each mode's own
    // sentence of core/rounding.md (P-rounding): the quotient exact gives
    // itself; otherwise it lies strictly between floor and floor + 1, and
    // the mode names one of the two. `exact` says whether anything was
    // dropped; for rounding::unnecessary an inexact quotient has no result
    // (the members' throw clause). A quotient below a tenth in magnitude is
    // known without the power of ten: its floor is 0 or -1 and what is
    // dropped is below a half.
    struct Rounded {
        big_integer q;
        bool exact = true;
    };

    inline Rounded divided(const big_integer& n, const big_integer& d, int64_t k, rounding mode) {
        Rounded r;
        const int sx = n.sign() * d.sign();
        if (sx == 0) {
            return r;
        }
        if (k > 0 && digits_of(n) + 2 <= digits_of(d) + k) {
            // |n| < 10^digits(n), |d| >= 10^(digits(d) - 1): |x| < 10^(digits(n) - digits(d) + 1 - k) <= 1/10
            r.exact = false;
            const bool away = mode == rounding::up || (mode == rounding::ceiling && sx > 0) || (mode == rounding::floor && sx < 0);
            r.q = away ? big_integer(sx) : big_integer(0);
            return r;
        }
        big_integer num = k < 0 ? n * ten_to(-k) : n;
        big_integer den = k > 0 ? d * ten_to(k) : d;
        if (den.sign() < 0) {
            num = -num;
            den = -den;
        }
        auto [q, rem] = num.div_rem(den);   // cut towards zero (P-big)
        if (rem.sign() < 0) {
            q -= 1;
            rem += den;
        }
        r.q = q;
        if (rem.sign() == 0) {
            return r;
        }
        r.exact = false;
        const big_integer lo = q;
        const big_integer hi = q + 1;
        const auto c = (rem * 2) <=> den;
        const int half = c < 0 ? -1 : (c > 0 ? 1 : 0);
        const bool positive = sx > 0;
        switch (mode) {
            case rounding::down:
                r.q = positive ? lo : hi;
                break;
            case rounding::up:
                r.q = positive ? hi : lo;
                break;
            case rounding::ceiling:
                r.q = hi;
                break;
            case rounding::floor:
                r.q = lo;
                break;
            case rounding::half_even:
                r.q = half < 0 ? lo : half > 0 ? hi : ((lo % 2).sign() == 0 ? lo : hi);
                break;
            case rounding::half_up:
                r.q = half < 0 ? lo : half > 0 ? hi : (positive ? hi : lo);
                break;
            case rounding::half_down:
                r.q = half < 0 ? lo : half > 0 ? hi : (positive ? lo : hi);
                break;
            case rounding::unnecessary:
                break;
        }
        return r;
    }

    // q's trailing zeros taken off while the scale stays above `lowest`: the
    // ideal scale of an exact quotient or root (Python's ideal exponent)
    inline void without_zeros(big_integer& q, int64_t& s, int64_t lowest) {
        if (q.sign() == 0) {
            return;
        }
        while (s > lowest) {
            auto [t, r] = q.div_rem(big_integer(10));
            if (r.sign() != 0) {
                break;
            }
            q = t;
            --s;
        }
    }

    // The order of two finite values u · 10^-s without multiplying one out
    // past the other's length: the signs, then the places of the first
    // digits, and only at one place the two brought to one scale (their
    // scales then differ by the difference of their lengths)
    inline int compare_finite(const big_integer& ua, int64_t sa, const big_integer& ub, int64_t sb) {
        const int a = ua.sign();
        const int b = ub.sign();
        if (a != b) {
            return a < b ? -1 : 1;
        }
        if (a == 0) {
            return 0;
        }
        const int64_t pa = digits_of(ua) - 1 - sa;
        const int64_t pb = digits_of(ub) - 1 - sb;
        if (pa != pb) {
            return pa < pb ? -a : a;
        }
        big_integer x = ua;
        big_integer y = ub;
        if (sa < sb) {
            x = x * ten_to(sb - sa);
        } else if (sb < sa) {
            y = y * ten_to(sa - sb);
        }
        const auto c = x <=> y;
        return c < 0 ? -1 : (c > 0 ? 1 : 0);
    }

    // The rank in the total order: -inf, a finite value, +inf, NaN (README,
    // operator_cmp.md)
    inline int rank_of(const decimal& d) {
        if (d.is_nan()) {
            return 3;
        }
        if (d.is_infinite()) {
            return d.sign() < 0 ? 0 : 2;
        }
        return 1;
    }

    inline int order_of(const decimal& a, const decimal& b) {
        const int ra = rank_of(a);
        const int rb = rank_of(b);
        if (ra != rb) {
            return ra < rb ? -1 : 1;
        }
        if (ra != 1) {
            return 0;
        }
        return compare_finite(a.unscaled(), a.scale(), b.unscaled(), b.scale());
    }

    // The text of a non-finite decimal (to_string.md)
    inline const char* special_text(const decimal& d) {
        return d.is_nan() ? "NaN" : d.sign() < 0 ? "-Infinity" : "Infinity";
    }

    // to_string.md: every digit of the unscaled part, a point before the last
    // `scale` of them (zeros in front where fewer), zeros after them at a
    // negative scale; a zero at a negative scale is "0" alone (O-zero-text)
    inline std::string plain_of(const big_integer& u, int64_t s) {
        const std::string digits = digit_text(u);
        const auto n = int64_t(digits.size());
        std::string out = u.sign() < 0 ? "-" : "";
        if (s <= 0) {
            out += digits;
            if (u.sign() != 0) {
                out.append(size_t(-s), '0');
            }
        } else if (s >= n) {
            out += "0.";
            out.append(size_t(s - n), '0');
            out += digits;
        } else {
            out += digits.substr(0, size_t(n - s));
            out += '.';
            out += digits.substr(size_t(n - s));
        }
        return out;
    }

    // to_scientific.md: the first digit, a point and the others when there
    // are any, 'e', the sign and the exponent, the place of the first digit
    inline std::string scientific_of(const big_integer& u, int64_t s) {
        const std::string digits = digit_text(u);
        const int64_t exponent = int64_t(digits.size()) - 1 - s;
        std::string out = u.sign() < 0 ? "-" : "";
        out += digits[0];
        if (digits.size() > 1) {
            out += '.';
            out += digits.substr(1);
        }
        out += exponent < 0 ? "e-" : "e+";
        out += std::to_string(exponent < 0 ? 0 - uint64_t(exponent) : uint64_t(exponent));
        return out;
    }

    inline std::string text_of(const decimal& d) {
        return d.is_finite() ? plain_of(d.unscaled(), d.scale()) : special_text(d);
    }

    inline std::string str(const string& s) {
        return std::string(s.as_string_view());
    }

    // The nearest double of u · 10^-s, a tie to the even one, past the
    // largest an infinity and below half the smallest subnormal a zero, each
    // of the value's sign: strtod of the digits with the exponent (P-std,
    // correctly rounded); the exponent held to what a double never reaches
    inline double nearest_double(const big_integer& u, int64_t s) {
        std::string t = u.sign() < 0 ? "-" : "";
        t += digit_text(u);
        const int64_t e = s > 100000 ? -100000 : s < -100000 ? 100000 : -s;
        t += "e" + std::to_string(e);
        return std::strtod(t.c_str(), nullptr);
    }

    inline bool same_double(double a, double b) {
        return std::bit_cast<uint64_t>(a) == std::bit_cast<uint64_t>(b);
    }

    // parse.md's grammar, read apart from the member: an optional sign,
    // digits with an optional point (digits on one side at least), an
    // optional exponent; or NaN, Inf, Infinity in any case, the infinities
    // with a sign. On a refusal the page's reason and the byte where the
    // reading stopped; a value whose first digit's place is past a million
    // either way (or whose scale int32_t does not hold) is refused at the
    // byte after the 'e', or after the sign where there is no 'e' (O-parse-offset)
    struct Reading {
        bool ok = false;
        int kind = 0;   // 0 a number, 1 NaN, 2 +Infinity, 3 -Infinity
        big_integer u;
        int64_t s = 0;
        const char* reason = nullptr;
        size_t at = 0;
    };

    inline bool ascii_digit(char c) {
        return c >= '0' && c <= '9';
    }

    inline bool ascii_letter(char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    }

    inline bool same_word(std::string_view t, const char* w) {
        const std::string_view x(w);
        if (t.size() != x.size()) {
            return false;
        }
        for (size_t i = 0; i < t.size(); ++i) {
            char c = t[i];
            if (c >= 'A' && c <= 'Z') {
                c = char(c - 'A' + 'a');
            }
            if (c != x[i]) {
                return false;
            }
        }
        return true;
    }

    inline constexpr const char* Empty = "empty text";
    inline constexpr const char* NoDigits = "no digits after the sign";
    inline constexpr const char* NotDigit = "not a digit in base 10";
    inline constexpr const char* PastMillion = "an exponent past a million";

    inline Reading read_text(std::string_view t) {
        Reading r;
        auto refuse = [&](const char* why, size_t at) {
            r.reason = why;
            r.at = at;
            return r;
        };
        if (t.empty()) {
            return refuse(Empty, 0);
        }
        size_t i = 0;
        bool minus = false;
        if (t[0] == '+' || t[0] == '-') {
            minus = t[0] == '-';
            i = 1;
        }
        if (i < t.size() && ascii_letter(t[i])) {
            const std::string_view w = t.substr(i);
            if (i == 0 && same_word(w, "nan")) {
                r.ok = true;
                r.kind = 1;
                return r;
            }
            if (same_word(w, "inf") || same_word(w, "infinity")) {
                r.ok = true;
                r.kind = minus ? 3 : 2;
                return r;
            }
            return refuse(NotDigit, i);
        }
        const size_t after_sign = i;
        std::string digits;
        size_t whole = 0;
        while (i < t.size() && ascii_digit(t[i])) {
            digits += t[i++];
            ++whole;
        }
        size_t fraction = 0;
        if (i < t.size() && t[i] == '.') {
            ++i;
            while (i < t.size() && ascii_digit(t[i])) {
                digits += t[i++];
                ++fraction;
            }
        }
        if (digits.empty()) {
            return refuse(i < t.size() ? NotDigit : NoDigits, i);
        }
        int64_t exponent = 0;
        size_t exponent_at = after_sign;
        if (i < t.size() && (t[i] == 'e' || t[i] == 'E')) {
            exponent_at = ++i;
            bool negative = false;
            if (i < t.size() && (t[i] == '+' || t[i] == '-')) {
                negative = t[i] == '-';
                ++i;
            }
            const size_t first = i;
            while (i < t.size() && ascii_digit(t[i])) {
                // held at 10^12, far past any exponent a text that fits in memory makes a place within a million
                exponent = exponent > 100000000000 ? 1000000000000 : exponent * 10 + (t[i] - '0');
                ++i;
            }
            if (i < t.size()) {
                return refuse(NotDigit, i);
            }
            if (i == first) {
                return refuse(NoDigits, i);
            }
            if (negative) {
                exponent = -exponent;
            }
        }
        if (i < t.size()) {
            return refuse(NotDigit, i);
        }
        const int64_t s = int64_t(fraction) - exponent;
        size_t lead = 0;
        while (lead < digits.size() && digits[lead] == '0') {
            ++lead;
        }
        const int64_t significant = lead < digits.size() ? int64_t(digits.size() - lead) : 1;
        const int64_t place = significant - 1 - s;
        if (place > 1000000 || place < -1000000 || !fits_scale(s)) {
            return refuse(PastMillion, exponent_at);
        }
        // the digits as one whole number, by big_integer's reading of base 10 (P-big)
        const big_integer u = *big_integer::parse(string_view(digits.data(), digits.size()));
        r.ok = true;
        r.u = minus ? -u : u;
        r.s = s;
        return r;
    }

    inline bool said(const parse_error& e, const char* reason) {
        return str(e.message()) == std::string(reason) + " at byte " + std::to_string(e.offset());
    }

    // Whether d is what the reading gave
    inline bool is_reading(const decimal& d, const Reading& r) {
        switch (r.kind) {
            case 1:
                return d.is_nan();
            case 2:
                return d.is_infinite() && d.sign() > 0;
            case 3:
                return d.is_infinite() && d.sign() < 0;
            default:
                return same(d, r.u, r.s);
        }
    }

    // The unscaled part held in the big_integer's own word (README, Rules: a
    // value of up to eighteen digits allocates nothing): the magnitude given
    // from the caller's room, never from an object of limbs
    inline bool in_word(const big_integer& u) {
        sgcl::math::detail::Limb room = 0;
        size_t n = 0;
        return sgcl::math::detail::BigIntAccess::magnitude(u, room, n) == &room;
    }

    inline size_t hash_of(const decimal& d) {
        return std::hash<decimal>{}(d);
    }

    // The value of a finite decimal at its smallest scale not below zero,
    // trim_scale.md's definition: (unscaled, scale)
    inline pair<big_integer, int64_t> trimmed(const big_integer& u, int64_t s) {
        if (u.sign() == 0) {
            return {big_integer(), 0};
        }
        if (s < 0) {
            return {u * ten_to(-s), 0};
        }
        big_integer q = u;
        int64_t t = s;
        without_zeros(q, t, 0);
        return {q, t};
    }

    // ----- the type's own promises (README, the pages' signatures and
    // Exceptions sections), checked where checked is made
    template<class D>
    concept made_from_bool = requires { D(true); };
    template<class D>
    concept made_from_null = requires { D(nullptr); };
    template<class D>
    concept made_from_long_double = requires(long double x) { D(x); };
    template<class D>
    concept adds_double = requires(const D& d) { d + 0.5; };

    inline constexpr bool type_contract() {
        bool ok = sizeof(decimal) == 24;   // the layout asserts of the header
        // decimal.md (1)-(6), (12), (13): no exception; (2), (3) implicit; (6) explicit
        ok = ok && std::is_nothrow_default_constructible_v<decimal> && std::is_nothrow_copy_constructible_v<decimal>;
        ok = ok && std::is_nothrow_move_constructible_v<decimal> && std::is_nothrow_copy_assignable_v<decimal>;
        ok = ok && std::is_nothrow_move_assignable_v<decimal>;
        ok = ok && std::is_convertible_v<int, decimal> && std::is_convertible_v<uint64_t, decimal>;
        ok = ok && std::is_convertible_v<big_integer, decimal> && std::is_nothrow_constructible_v<decimal, big_integer, int32_t>;
        ok = ok && std::is_nothrow_constructible_v<decimal, double> && !std::is_convertible_v<double, decimal>;
        // (8), (9), (11) do not compile; (10) explicit; operator_arith.md: d + 0.5 does not compile
        ok = ok && !made_from_bool<decimal> && !made_from_null<decimal> && !made_from_long_double<decimal>;
        ok = ok && std::is_constructible_v<decimal, string_view> && !std::is_convertible_v<string_view, decimal>;
        ok = ok && !adds_double<decimal>;
        // the members whose pages say "Exceptions: None"
        ok = ok && requires(const decimal& d, string_view t, double x) {
            requires noexcept(decimal::parse(t)) && noexcept(decimal::shortest(x)) && noexcept(decimal::nan());
            requires noexcept(decimal::infinity()) && noexcept(d + d) && noexcept(d - d) && noexcept(-d);
            requires noexcept(d.trim_scale()) && noexcept(d.abs()) && noexcept(d.sign()) && noexcept(d.unscaled());
            requires noexcept(d.scale()) && noexcept(d.precision()) && noexcept(d.is_nan()) && noexcept(d.is_infinite());
            requires noexcept(d.is_finite()) && noexcept(d.identical(d)) && noexcept(d == d) && noexcept(d <=> d);
            requires noexcept(d.to_double()) && noexcept(d.to_int64());
        };
        ok = ok && requires(decimal& d, const decimal& b) {
            requires noexcept(d += b) && noexcept(d -= b);
        };
        // operator_cmp.md (2): a weak order
        ok = ok && std::is_same_v<decltype(std::declval<const decimal&>() <=> std::declval<const decimal&>()), std::weak_ordering>;
        // README, Specializations: no type, f or e, and a precision
        ok = ok && txt::formatter<decimal>::takes(0) && txt::formatter<decimal>::takes('f') && txt::formatter<decimal>::takes('e');
        ok = ok && !txt::formatter<decimal>::takes('d') && !txt::formatter<decimal>::takes('x') && !txt::formatter<decimal>::takes('s');
        ok = ok && txt::formatter<decimal>::takes_precision();
        return ok;
    }
    static_assert(type_contract(), "decimal's type contract: 24 bytes, the deleted forms, noexcept where the pages say none, the specifications {} takes");

    // ----- the invariant, at every exit of every member:
    // I1 NaN and the infinities have a zero unscaled part and scale 0
    //    (nan.md, infinity.md, unscaled.md, scale.md).
    // I2 a decimal is one of a number, NaN, an infinity (is_finite.md,
    //    is_nan.md, is_infinite.md), and its sign is the number's, the
    //    infinity's, 0 for NaN (sign.md).
    // I3 an unscaled part of up to eighteen digits lives in the
    //    big_integer's own word (README, Rules).
    // I4 equal values hash alike: the hash of a finite value is the hash of
    //    the same value one place further (README, Specializations).
    inline void invariant(const decimal& v, const char* m) {
        check(v.is_finite() || (v.unscaled().sign() == 0 && v.scale() == 0), m,
              "I1: NaN and the infinities have a zero unscaled part and scale 0");
        const int kinds = int(v.is_finite()) + int(v.is_nan()) + int(v.is_infinite());
        const int sign = v.is_finite() ? v.unscaled().sign() : v.is_nan() ? 0 : v.sign();
        check(kinds == 1 && sign == v.sign() && (!v.is_infinite() || v.sign() != 0), m,
              "I2: one of a number, NaN, an infinity, with its sign");
        check(digits_of(v.unscaled()) > 18 || in_word(v.unscaled()), m,
              "I3: an unscaled part of up to eighteen digits lives in the big_integer's own word");
        if (v.is_finite() && v.scale() < INT32_MAX && digits_of(v.unscaled()) < 4000) {
            check(hash_of(v) == hash_of(decimal(v.unscaled() * 10, v.scale() + 1)), m,
                  "I4: equal values hash alike");
        }
    }

    // A copy is the value copied at its scale, the source unchanged
    // (decimal.md (12), operator_assign.md (1))
    inline void copied(const decimal& from, const decimal& to, const char* m) {
        check(to.identical(from) && to.is_nan() == from.is_nan(), m, "post: a copy is the value copied, its scale with it");
    }

    // The result of an exact operation of two finite values by its pages:
    // the sum at the larger scale (operator_arith.md (1), (2))
    inline pair<big_integer, int64_t> sum_of(const decimal& a, const decimal& b, bool minus) {
        const int64_t s = std::max<int64_t>(a.scale(), b.scale());
        const big_integer x = a.unscaled() * ten_to(s - a.scale());
        const big_integer y = b.unscaled() * ten_to(s - b.scale());
        return {minus ? x - y : x + y, s};
    }

    // NaN and the infinities in a sum (operator_arith.md, as PostgreSQL): NaN
    // with anything NaN; an infinity plus a finite value or itself itself,
    // plus the other NaN. Returns 1 NaN, 2 +inf, 3 -inf, 0 a finite result
    inline int special_sum(const decimal& a, const decimal& b, bool minus) {
        if (a.is_nan() || b.is_nan()) {
            return 1;
        }
        const int ia = a.is_infinite() ? (a.sign() > 0 ? 2 : 3) : 0;
        int ib = b.is_infinite() ? (b.sign() > 0 ? 2 : 3) : 0;
        if (minus && ib) {
            ib = ib == 2 ? 3 : 2;
        }
        if (ia && ib) {
            return ia == ib ? ia : 1;
        }
        return ia ? ia : ib;
    }

    inline bool is_kind(const decimal& d, int kind) {
        switch (kind) {
            case 1:
                return d.is_nan();
            case 2:
                return d.is_infinite() && d.sign() > 0;
            case 3:
                return d.is_infinite() && d.sign() < 0;
            default:
                return d.is_finite();
        }
    }

    inline int infinity_of(int sign) {
        return sign > 0 ? 2 : 3;
    }

    // The quotient a / b to `digits` significant digits by `mode`, a and b
    // finite and not zero, as Python's decimal divides (div_precision.md): the
    // first digit's place p of the exact quotient, the scale t = digits - 1 - p,
    // the quotient at t rounded; a carry to 10^digits keeps `digits` digits
    // one place higher; an exact quotient drops its zeros down to the ideal
    // scale a.scale() - b.scale()
    struct Expected {
        big_integer q;
        int64_t s = 0;
        bool exact = true;
    };

    inline Expected to_digits(const big_integer& n, const big_integer& d, int64_t shift, int64_t digits, rounding mode,
                              int64_t ideal, bool strip) {
        // the value is n / d · 10^-shift
        Expected e;
        const int64_t p = place_of(n, d) - shift;
        e.s = digits - 1 - p;
        Rounded r = divided(n, d, -(e.s - shift), mode);
        e.exact = r.exact;
        e.q = r.q;
        if (digits_of(e.q) > digits) {
            e.q = e.q / 10;   // 10^digits: a zero at its end
            --e.s;
        }
        if (e.exact && strip) {
            without_zeros(e.q, e.s, ideal);
        }
        return e;
    }

    class checked {
    public:
        decimal v;

        // ----- constructors

        // decimal(): zero at scale 0 (decimal.md (1))
        checked() noexcept {
            const char* m = "decimal()";
            check(same(v, big_integer(), 0), m, "post: zero at scale 0");
            invariant(v, m);
        }

        // decimal(value): a whole number at scale 0 (decimal.md (2))
        template<std::integral T>
        requires (!std::is_same_v<std::remove_cv_t<T>, bool>)
        checked(T value) noexcept
        : v(value) {
            const char* m = "decimal(integral)";
            check(same(v, big_integer(value), 0), m, "post: the whole number at scale 0");
            invariant(v, m);
        }

        // decimal(big_integer): at scale 0 (decimal.md (3))
        checked(big_integer value) noexcept
        : v(value) {
            const char* m = "decimal(big_integer)";
            check(same(v, value, 0), m, "post: the big_integer at scale 0");
            invariant(v, m);
        }

        // decimal(unscaled, scale): unscaled · 10^-scale, as given (decimal.md (4))
        checked(big_integer unscaled, int32_t scale) noexcept
        : v(unscaled, scale) {
            const char* m = "decimal(big_integer, scale)";
            check(same(v, unscaled, scale), m, "post: unscaled times ten to minus scale, as given");
            invariant(v, m);
        }

        // decimal(unscaled, scale) of a whole number of the language (decimal.md (5))
        template<std::integral T>
        requires (!std::is_same_v<std::remove_cv_t<T>, bool>)
        checked(T unscaled, int32_t scale) noexcept
        : v(unscaled, scale) {
            const char* m = "decimal(integral, scale)";
            check(same(v, big_integer(unscaled), scale), m, "post: the whole number times ten to minus scale, as given");
            invariant(v, m);
        }

        // decimal(double): the double exactly, at the smallest scale that
        // holds it, 0 for a whole number; NaN and the infinities the
        // decimal's own; -0.0 is 0 (decimal.md (6))
        explicit checked(double value) noexcept
        : v(value) {
            const char* m = "decimal(double)";
            if (value != value) {
                check(v.is_nan(), m, "post: NaN is NaN");
            } else if (value == HUGE_VAL || value == -HUGE_VAL) {
                check(v.is_infinite() && v.sign() == (value > 0 ? 1 : -1), m, "post: an infinity is the infinity of its sign");
            } else {
                // the double as m · 2^e exactly: its 53-bit significand and exponent
                int e = 0;
                const double f = std::frexp(value < 0 ? -value : value, &e);
                const auto mant = int64_t(std::ldexp(f, 53));
                e -= 53;
                const big_integer whole = big_integer(value < 0 ? -mant : mant);
                const rational x = e >= 0 ? rational(whole * big_integer(2).pow(e)) : rational(whole, big_integer(2).pow(-e));
                bool exact = v.is_finite() && v.scale() >= 0 && value_of(v.unscaled(), v.scale()) == x;
                check(exact, m, "post: the double exactly");
                const bool smallest = v.scale() == 0 || (v.unscaled() % 10).sign() != 0;
                check(exact && smallest, m, "post: at the smallest scale not below zero that holds it");
            }
            invariant(v, m);
        }

        template<std::same_as<bool> B>
        checked(B) = delete;
        explicit checked(long double) = delete;

        // decimal(rational, scale, mode): the fraction rounded to scale places
        // by mode; domain_error for rounding::unnecessary when it does not
        // end within them (decimal.md (7))
        checked(const rational& value, int32_t scale, rounding mode = rounding::half_even) {
            const char* m = "decimal(rational, scale, mode)";
            const Rounded r = divided(value.numerator(), value.denominator(), -int64_t(scale), mode);
            try {
                v = decimal(value, scale, mode);
            } catch (const std::domain_error&) {
                check(mode == rounding::unnecessary && !r.exact, m,
                      "throw: domain_error for rounding::unnecessary when the fraction does not end within the places");
                reached(m, "throw: domain_error for rounding::unnecessary when the fraction does not end within the places");
                throw;
            }
            check(mode != rounding::unnecessary || r.exact, m, "pre: an exact fraction for rounding::unnecessary, else the throw");
            check(same(v, r.q, scale), m, "post: the fraction rounded by mode to scale places");
            invariant(v, m);
        }

        // decimal(text): parse's value at the text's scale, or
        // bad_expected_access<parse_error> with parse's error (decimal.md (10))
        explicit checked(string_view text) {
            const char* m = "decimal(text)";
            const auto p = decimal::parse(text);
            try {
                v = decimal(text);
            } catch (const sgcl::bad_expected_access<parse_error>& e) {
                check(!p && e.error() == p.error(), m, "throw: bad_expected_access<parse_error> with parse's error");
                reached(m, "throw: bad_expected_access<parse_error> with parse's error");
                throw;
            }
            check(p.has_value() && v.identical(*p) && v.is_nan() == p->is_nan(), m, "post: parse's value at the text's scale");
            invariant(v, m);
        }

        // decimal(nullptr) does not compile (decimal.md (11)): type_contract above
        checked(std::nullptr_t) = delete;

        // decimal(const decimal&): the value copied (decimal.md (12))
        checked(const checked& other) noexcept
        : v(other.v) {
            const char* m = "decimal(const decimal&)";
            copied(other.v, v, m);
            invariant(v, m);
        }

        // decimal(decimal&&): the value handed on, the source left decimal(),
        // zero at scale 0, whatever it held (decimal.md (13)). The move runs
        // on the source's decimal in the body, where its value before the
        // move is at hand; this checked holds the value as a copy of it
        checked(checked&& other) noexcept
        : v(other.v) {
            const char* m = "decimal(decimal&&)";
            const decimal was = other.v;
            const decimal taken(std::move(other.v));
            check(taken.identical(was) && taken.is_nan() == was.is_nan(), m, "post: the value handed on");
            check(same(other.v, big_integer(), 0), m, "post: the source left decimal()");
            invariant(other.v, m);
            invariant(taken, m);
        }

        // operator=(const decimal&): the value copied, the source as it was
        // (operator_assign.md (1))
        checked& operator=(const checked& other) noexcept {
            const char* m = "operator=(const decimal&)";
            const decimal was = other.v;
            v = other.v;
            copied(was, v, m);
            check(other.v.identical(was), m, "post: the source as it was");
            invariant(v, m);
            return *this;
        }

        // operator=(decimal&&): the value handed on, the source left
        // decimal(); into itself the value kept (operator_assign.md (2))
        checked& operator=(checked&& other) noexcept {
            const char* m = "operator=(decimal&&)";
            const decimal was = other.v;
            const bool self = &other == this;
            v = std::move(other.v);
            check(v.identical(was) && v.is_nan() == was.is_nan(), m, "post: the value handed on");
            if (!self) {
                check(same(other.v, big_integer(), 0), m, "post: the source left decimal()");
                invariant(other.v, m);
            }
            invariant(v, m);
            return *this;
        }

        // shortest(value): the fewest digits that read back as the double, the
        // digits std::to_chars writes (P-std), at the smallest scale not below
        // zero that holds them; NaN and the infinities the decimal's own,
        // -0.0 is 0; its nearest double is value (shortest.md)
        static decimal shortest(double value) noexcept {
            const char* m = "shortest";
            const decimal r = decimal::shortest(value);
            if (value != value) {
                check(r.is_nan(), m, "post: NaN is NaN");
            } else if (value == HUGE_VAL || value == -HUGE_VAL) {
                check(r.is_infinite() && r.sign() == (value > 0 ? 1 : -1), m, "post: an infinity is the infinity of its sign");
            } else if (value == 0) {
                check(same(r, big_integer(), 0), m, "post: a zero, either sign, is 0");
            } else {
                char buf[64];
                const auto res = std::to_chars(buf, buf + sizeof buf, value, std::chars_format::scientific);
                const std::string_view t(buf, size_t(res.ptr - buf));
                const size_t e = t.find('e');
                std::string digits;
                for (char c : t.substr(0, e)) {
                    if (ascii_digit(c)) {
                        digits += c;
                    }
                }
                int64_t exponent = 0;
                const std::string ex(t.substr(e + 1));
                exponent = std::strtoll(ex.c_str(), nullptr, 10);
                big_integer u;
                for (char c : digits) {
                    u = u * 10 + (c - '0');
                }
                if (value < 0) {
                    u = -u;
                }
                int64_t s = int64_t(digits.size()) - 1 - exponent;
                if (s < 0) {
                    u = u * ten_to(-s);
                    s = 0;
                }
                check(same(r, u, s), m, "post: the shortest digits that read back, at the smallest scale not below zero");
                check(same_double(nearest_double(r.unscaled(), r.scale()), value), m, "post: its nearest double is the value");
            }
            invariant(r, m);
            return r;
        }

        // nan(), infinity() (nan.md, infinity.md)
        static decimal nan() noexcept {
            const decimal r = decimal::nan();
            check(r.is_nan() && r.sign() == 0, "nan", "post: NaN, its unscaled part zero, scale 0, sign 0");
            invariant(r, "nan");
            return r;
        }

        static decimal infinity() noexcept {
            const decimal r = decimal::infinity();
            check(r.is_infinite() && r.sign() > 0, "infinity", "post: +Infinity, its unscaled part zero, scale 0");
            invariant(r, "infinity");
            return r;
        }

        // ----- parse.md: the grammar read apart (read_text); a value read is
        // the text's at the text's scale, its scientific form read back the
        // same; a refusal the page's reason at the byte where the reading stopped
        static expected<decimal, parse_error> parse(string_view text) noexcept {
            const char* m = "parse";
            const std::string_view t(text.data(), text.size());
            const auto r = decimal::parse(text);
            const Reading want = read_text(t);
            if (r) {
                invariant(*r, m);
                check(want.ok, m, "post: a value only of a text of the grammar");
                check(want.ok && is_reading(*r, want), m, "post: the text's value at the text's scale; NaN and the infinities in any case");
                if (r->is_finite() && want.ok) {
                    const std::string back = scientific_of(r->unscaled(), r->scale());
                    const auto again = decimal::parse(string_view(back.data(), back.size()));
                    check(again.has_value() && again->identical(*r), m, "post: what to_scientific writes of it reads back at its scale");
                }
                return r;
            }
            const parse_error& e = r.error();
            check(!want.ok && want.reason != nullptr && said(e, want.reason) && e.offset() == want.at, m,
                  "post: a text outside the grammar refused with the page's reason at the byte where the reading stopped");
            if (!want.ok && want.reason) {
                reached(m, want.reason);
            }
            return r;
        }

        // ----- parts (unscaled.md, scale.md, precision.md, sign.md, is_*.md)

        const big_integer& unscaled() const noexcept {
            const big_integer& u = v.unscaled();
            check(&u == &v.unscaled() && (v.is_finite() || u.sign() == 0), "unscaled",
                  "post: the decimal's own unscaled part, zero for NaN and the infinities");
            return u;
        }

        int32_t scale() const noexcept {
            const int32_t s = v.scale();
            check(v.is_finite() || s == 0, "scale", "post: the scale, 0 for NaN and the infinities");
            return s;
        }

        size_t precision() const noexcept {
            const size_t p = v.precision();
            check(int64_t(p) == digits_of(v.unscaled()), "precision", "post: the decimal digits of the unscaled part, 1 for zero");
            return p;
        }

        int sign() const noexcept {
            const int r = v.sign();
            const int want = v.is_nan() ? 0 : v.is_infinite() ? (rank_of(v) == 0 ? -1 : 1) : v.unscaled().sign();
            check(r == want, "sign", "post: -1, 0 or 1; the infinities by their sign, NaN 0");
            return r;
        }

        bool is_nan() const noexcept {
            const bool r = v.is_nan();
            check(r == (rank_of(v) == 3), "is_nan", "post: true for NaN alone");
            return r;
        }

        bool is_infinite() const noexcept {
            const bool r = v.is_infinite();
            check(r == (rank_of(v) == 0 || rank_of(v) == 2), "is_infinite", "post: true for the two infinities alone");
            return r;
        }

        bool is_finite() const noexcept {
            const bool r = v.is_finite();
            check(r == !(v.is_nan() || v.is_infinite()), "is_finite", "post: true for a number, neither NaN nor an infinity");
            return r;
        }

        // ----- arithmetic

        // a + b, a - b: the exact sum at the larger scale; NaN and the
        // infinities as PostgreSQL (operator_arith.md (1), (2))
        static decimal sum_as(const char* m, const decimal& a, const decimal& b, bool minus) {
            const decimal r = minus ? a - b : a + b;
            const int kind = special_sum(a, b, minus);
            if (kind) {
                check(is_kind(r, kind), m, "post: NaN with anything NaN; an infinity plus a finite value or itself itself, plus the other NaN");
            } else {
                const auto [u, s] = sum_of(a, b, minus);
                check(same(r, u, s), m, "post: exact, at the larger of the two scales");
            }
            invariant(r, m);
            return r;
        }

        friend decimal operator+(const checked& a, const checked& b) noexcept {
            return sum_as("operator+", a.v, b.v, false);
        }

        friend decimal operator-(const checked& a, const checked& b) noexcept {
            return sum_as("operator-", a.v, b.v, true);
        }

        // a * b: the exact product at the sum of the scales, length_error past
        // int32_t; NaN with anything NaN, an infinity by zero NaN, by a value
        // of a sign the infinity of the product's sign (operator_arith.md (3))
        static decimal product_as(const char* m, const decimal& a, const decimal& b) {
            const int64_t s = int64_t(a.scale()) + b.scale();
            const bool finite = a.is_finite() && b.is_finite();
            decimal r;
            try {
                r = a * b;
            } catch (const std::length_error&) {
                check(finite && !fits_scale(s), m, "throw: length_error when the sum of the scales is past int32_t");
                reached(m, "throw: length_error when the sum of the scales is past int32_t");
                throw;
            }
            if (a.is_nan() || b.is_nan()) {
                check(r.is_nan(), m, "post: NaN with anything is NaN");
            } else if (!finite) {
                const int sign = a.sign() * b.sign();
                check(sign == 0 ? r.is_nan() : is_kind(r, infinity_of(sign)), m,
                      "post: an infinity times zero NaN, times a value of a sign the infinity of the product's sign");
            } else {
                check(fits_scale(s), m, "pre: a sum of scales int32_t holds, else the throw");
                check(same(r, a.unscaled() * b.unscaled(), s), m, "post: the exact product at the sum of the scales");
            }
            invariant(r, m);
            return r;
        }

        friend decimal operator*(const checked& a, const checked& b) {
            return product_as("operator*", a.v, b.v);
        }

        // a % b: div_rem's remainder (operator_arith.md (4))
        friend decimal operator%(const checked& a, const checked& b) {
            const char* m = "operator%";
            const auto want = remainder_of(a.v, b.v);
            decimal r;
            try {
                r = a.v % b.v;
            } catch (const std::domain_error&) {
                check(want.first == -1, m, "throw: domain_error when b is zero");
                reached(m, "throw: domain_error when b is zero");
                throw;
            }
            check(want.first != -1, m, "pre: a divisor not zero, else the throw");
            check(want.first == 1 ? r.is_nan() : same(r, want.second.first, want.second.second), m,
                  "post: the remainder of the quotient cut towards zero, with a's sign, at the larger scale; NaN for NaN or an infinity divided");
            invariant(r, m);
            return r;
        }

        // -a: the negation; NaN itself, the infinities swapped (operator_arith.md (5))
        decimal operator-() const noexcept {
            const char* m = "operator-()";
            const decimal r = -v;
            if (v.is_finite()) {
                check(same(r, -v.unscaled(), v.scale()), m, "post: the negation at the same scale");
            } else {
                check(v.is_nan() ? r.is_nan() : is_kind(r, infinity_of(-v.sign())), m, "post: NaN itself, an infinity the other");
            }
            invariant(r, m);
            return r;
        }

        // a op= b: *this = *this op b; left as it was by a throw
        // (operator_arith.md (6)-(9)); b may be *this
        checked& compound(const char* m, const checked& b, char op) {
            const decimal was = v;
            const decimal other = b.v;
            decimal want;
            bool threw = false;
            try {
                want = op == '+' ? was + other : op == '-' ? was - other : op == '*' ? was * other : was % other;
            } catch (const std::exception&) {
                threw = true;
            }
            try {
                switch (op) {
                    case '+':
                        v += b.v;
                        break;
                    case '-':
                        v -= b.v;
                        break;
                    case '*':
                        v *= b.v;
                        break;
                    default:
                        v %= b.v;
                        break;
                }
            } catch (const std::length_error&) {
                check(threw && v.identical(was) && v.is_nan() == was.is_nan(), m, "throw: length_error as operator*, *this as it was");
                reached(m, "throw: length_error as operator*, *this as it was");
                throw;
            } catch (const std::domain_error&) {
                check(threw && v.identical(was) && v.is_nan() == was.is_nan(), m, "throw: domain_error as operator%, *this as it was");
                reached(m, "throw: domain_error as operator%, *this as it was");
                throw;
            }
            check(!threw && v.identical(want) && v.is_nan() == want.is_nan(), m, "post: *this = *this op b");
            invariant(v, m);
            return *this;
        }

        checked& operator+=(const checked& b) noexcept {
            return compound("operator+=", b, '+');
        }

        checked& operator-=(const checked& b) noexcept {
            return compound("operator-=", b, '-');
        }

        checked& operator*=(const checked& b) {
            return compound("operator*=", b, '*');
        }

        checked& operator%=(const checked& b) {
            return compound("operator%=", b, '%');
        }

        // div(by, scale, mode): the quotient rounded once by mode to scale
        // places; NaN with anything NaN (before a divisor of zero:
        // O-nan-by-zero); a divisor of zero domain_error; an infinity by a
        // finite value the infinity of the quotient's sign, by an infinity NaN;
        // a finite value by an infinity zero at scale; rounding::unnecessary on
        // a quotient not exact at the places domain_error (div.md)
        decimal div(const checked& by, int32_t scale, rounding mode = rounding::half_even) const {
            const char* m = "div";
            const decimal& a = v;
            const decimal& b = by.v;
            const bool zero = b.is_finite() && b.sign() == 0;
            Rounded want;
            const bool numbers = a.is_finite() && b.is_finite() && !zero;
            if (numbers) {
                // a / b · 10^scale = ua / ub · 10^(scale - sa + sb)
                want = divided(a.unscaled(), b.unscaled(), -(int64_t(scale) - a.scale() + b.scale()), mode);
            }
            decimal r;
            try {
                r = a.div(b, scale, mode);
            } catch (const std::domain_error&) {
                check(!a.is_nan() && (zero || (numbers && mode == rounding::unnecessary && !want.exact)), m,
                      "throw: domain_error when by is zero, and for rounding::unnecessary when the quotient does not end within scale places");
                reached(m, zero ? "throw: domain_error when by is zero"
                                : "throw: domain_error for rounding::unnecessary when the quotient does not end within scale places");
                throw;
            }
            check(a.is_nan() || b.is_nan() || !zero, m, "pre: a divisor not zero, else the throw");
            if (a.is_nan() || b.is_nan()) {
                check(r.is_nan(), m, "post: NaN divided, or divided by NaN, is NaN");
            } else if (a.is_infinite()) {
                check(b.is_infinite() ? r.is_nan() : is_kind(r, infinity_of(a.sign() * b.sign())), m,
                      "post: an infinity by a finite value the infinity of the quotient's sign, by an infinity NaN");
            } else if (b.is_infinite()) {
                check(same(r, big_integer(), scale), m, "post: a finite value by an infinity is zero at scale");
            } else {
                check(mode != rounding::unnecessary || want.exact, m, "pre: an exact quotient for rounding::unnecessary, else the throw");
                check(same(r, want.q, scale), m, "post: the quotient rounded once by mode, at scale");
            }
            invariant(r, m);
            return r;
        }

        // div_precision(by, digits, mode): the quotient rounded by mode to
        // `digits` significant digits; an exact one without the zeros at its
        // end down to the ideal scale (this scale less the divisor's); digits
        // below 1 domain_error first; NaN NaN; by zero domain_error; the
        // infinities as div, a finite value by an infinity decimal(); a zero
        // dividend zero at the ideal scale; a scale past int32_t length_error
        // (div_precision.md)
        decimal div_precision(const checked& by, int32_t digits, rounding mode = rounding::half_even) const {
            const char* m = "div_precision";
            const decimal& a = v;
            const decimal& b = by.v;
            const bool zero = b.is_finite() && b.sign() == 0;
            const bool numbers = digits >= 1 && a.is_finite() && b.is_finite() && !zero;
            const int64_t ideal = int64_t(a.scale()) - b.scale();
            Expected want;
            if (numbers && a.sign() != 0) {
                // a / b = ua / ub · 10^-(sa - sb)
                want = to_digits(a.unscaled(), b.unscaled(), ideal, digits, mode, ideal, true);
            } else if (numbers) {
                want.s = ideal;
            }
            decimal r;
            try {
                r = a.div_precision(b, digits, mode);
            } catch (const std::domain_error&) {
                const bool why = digits < 1 || (!a.is_nan() && !b.is_nan() && zero) ||
                                 (numbers && mode == rounding::unnecessary && !want.exact);
                check(why, m, "throw: domain_error when digits is below 1, by is zero, or for rounding::unnecessary on a quotient of more digits");
                reached(m, digits < 1 ? "throw: domain_error when digits is below 1"
                         : zero       ? "throw: domain_error when by is zero"
                                      : "throw: domain_error for rounding::unnecessary on a quotient of more digits");
                throw;
            } catch (const std::length_error&) {
                check(numbers && !fits_scale(want.s), m, "throw: length_error when the scale of the quotient is past int32_t");
                reached(m, "throw: length_error when the scale of the quotient is past int32_t");
                throw;
            }
            check(digits >= 1, m, "pre: digits at least 1, else the throw");
            if (a.is_nan() || b.is_nan()) {
                check(r.is_nan(), m, "post: NaN divided, or divided by NaN, is NaN");
            } else if (a.is_infinite()) {
                check(b.is_infinite() ? r.is_nan() : is_kind(r, infinity_of(a.sign() * b.sign())), m,
                      "post: an infinity by a finite value the infinity of the quotient's sign, by an infinity NaN");
            } else if (b.is_infinite()) {
                check(same(r, big_integer(), 0), m, "post: a finite value by an infinity is zero");
            } else {
                check(mode != rounding::unnecessary || want.exact, m, "pre: an exact quotient for rounding::unnecessary, else the throw");
                check(fits_scale(want.s), m, "pre: a quotient's scale int32_t holds, else the throw");
                check(same(r, want.q, want.s), m,
                      "post: the quotient rounded by mode to digits significant digits; an exact one down to the ideal scale");
                check(digits_of(r.unscaled()) <= digits, m, "post: digits digits or fewer");
            }
            invariant(r, m);
            return r;
        }

        // The pair div_rem gives, by its page: 1 NaNs, -1 a divisor of zero,
        // 2 {decimal(), a} for a finite a by an infinity, 0 the numbers
        static pair<int, pair<big_integer, int64_t>> remainder_of(const decimal& a, const decimal& b) {
            if (a.is_nan() || b.is_nan()) {
                return {1, {}};
            }
            if (b.is_finite() && b.sign() == 0) {
                return {-1, {}};
            }
            if (a.is_infinite()) {
                return {1, {}};
            }
            if (b.is_infinite()) {
                return {2, {a.unscaled(), a.scale()}};
            }
            const int64_t s = std::max<int64_t>(a.scale(), b.scale());
            const big_integer x = a.unscaled() * ten_to(s - a.scale());
            const big_integer y = b.unscaled() * ten_to(s - b.scale());
            const big_integer q = x / y;   // cut towards zero (P-big)
            return {0, {x - q * y, s}};
        }

        // div_rem(by): the quotient cut towards zero at scale 0 and the
        // remainder with this value's sign at the larger scale; q · by + r is
        // this value; NaN with anything, or an infinity divided, two NaNs; a
        // finite value by an infinity zero and the value itself; a divisor of
        // zero domain_error (div_rem.md)
        pair<decimal, decimal> div_rem(const checked& by) const {
            const char* m = "div_rem";
            const decimal& a = v;
            const decimal& b = by.v;
            const auto want = remainder_of(a, b);
            pair<decimal, decimal> r;
            try {
                r = a.div_rem(b);
            } catch (const std::domain_error&) {
                check(want.first == -1, m, "throw: domain_error when by is zero");
                reached(m, "throw: domain_error when by is zero");
                throw;
            }
            check(want.first != -1, m, "pre: a divisor not zero, else the throw");
            if (want.first == 1) {
                check(r.first.is_nan() && r.second.is_nan(), m, "post: NaN with anything, or an infinity divided, two NaNs");
            } else if (want.first == 2) {
                check(same(r.first, big_integer(), 0) && r.second.identical(a), m, "post: a finite value by an infinity zero and the value itself");
            } else {
                const int64_t s = want.second.second;
                const big_integer x = a.unscaled() * ten_to(s - a.scale());
                const big_integer y = b.unscaled() * ten_to(s - b.scale());
                check(same(r.first, x / y, 0), m, "post: the quotient cut towards zero, a whole number at scale 0");
                check(same(r.second, want.second.first, s), m, "post: the remainder at the larger scale");
                check(r.second.sign() == 0 || r.second.sign() == a.sign(), m, "post: the remainder has this value's sign");
                check(r.first.unscaled() * y + r.second.unscaled() == x, m, "post: the quotient times by plus the remainder is this value");
            }
            invariant(r.first, m);
            invariant(r.second, m);
            return r;
        }

        // rescale(scale, mode): the value at scale places, rounded by mode
        // where that drops digits, exact where it adds zeros; NaN and the
        // infinities themselves; rounding::unnecessary with a dropped digit
        // not zero domain_error (rescale.md)
        decimal rescale(int32_t scale, rounding mode = rounding::half_even) const {
            const char* m = "rescale";
            Rounded want;
            if (v.is_finite()) {
                want = divided(v.unscaled(), big_integer(1), int64_t(v.scale()) - scale, mode);
            }
            decimal r;
            try {
                r = v.rescale(scale, mode);
            } catch (const std::domain_error&) {
                check(v.is_finite() && mode == rounding::unnecessary && !want.exact, m,
                      "throw: domain_error for rounding::unnecessary when a dropped digit is not zero");
                reached(m, "throw: domain_error for rounding::unnecessary when a dropped digit is not zero");
                throw;
            }
            if (!v.is_finite()) {
                check(r.identical(v) && r.is_nan() == v.is_nan(), m, "post: NaN and the infinities themselves");
            } else {
                check(mode != rounding::unnecessary || want.exact, m, "pre: no dropped digit but zeros for rounding::unnecessary, else the throw");
                check(same(r, want.q, scale), m, "post: the value at scale, rounded by mode where digits are dropped");
            }
            invariant(r, m);
            return r;
        }

        // round_precision(digits, mode): rounded by mode to digits significant
        // digits, unchanged with no more; a carry past the first digit takes
        // one more zero off; digits below 1 domain_error; rounding::unnecessary
        // with a dropped digit not zero domain_error; a scale past int32_t
        // length_error; NaN and the infinities themselves (round_precision.md)
        decimal round_precision(int32_t digits, rounding mode = rounding::half_even) const {
            const char* m = "round_precision";
            const int64_t p = digits_of(v.unscaled());
            Expected want;
            const bool drops = digits >= 1 && v.is_finite() && p > digits;
            if (drops) {
                const Rounded q = divided(v.unscaled(), big_integer(1), p - digits, mode);
                want.q = q.q;
                want.exact = q.exact;
                want.s = int64_t(v.scale()) - (p - digits);
                if (digits_of(want.q) > digits) {
                    want.q = want.q / 10;
                    --want.s;
                }
            }
            decimal r;
            try {
                r = v.round_precision(digits, mode);
            } catch (const std::domain_error&) {
                check(digits < 1 || (drops && mode == rounding::unnecessary && !want.exact), m,
                      "throw: domain_error when digits is below 1, and for rounding::unnecessary when a dropped digit is not zero");
                reached(m, digits < 1 ? "throw: domain_error when digits is below 1"
                                      : "throw: domain_error for rounding::unnecessary when a dropped digit is not zero");
                throw;
            } catch (const std::length_error&) {
                check(drops && !fits_scale(want.s), m, "throw: length_error when the scale of the result is past int32_t");
                reached(m, "throw: length_error when the scale of the result is past int32_t");
                throw;
            }
            check(digits >= 1, m, "pre: digits at least 1, else the throw");
            if (!drops) {
                check(r.identical(v) && r.is_nan() == v.is_nan(), m, "post: unchanged with no more digits; NaN and the infinities themselves");
            } else {
                check(mode != rounding::unnecessary || want.exact, m, "pre: no dropped digit but zeros for rounding::unnecessary, else the throw");
                check(same(r, want.q, want.s), m, "post: rounded by mode to digits significant digits, a carry one place higher");
                check(digits_of(r.unscaled()) <= digits, m, "post: digits digits or fewer");
            }
            invariant(r, m);
            return r;
        }

        // trim_scale(): the value at the smallest scale not below zero that
        // holds it; NaN and the infinities themselves (trim_scale.md)
        decimal trim_scale() const noexcept {
            const char* m = "trim_scale";
            const decimal r = v.trim_scale();
            if (!v.is_finite()) {
                check(r.identical(v) && r.is_nan() == v.is_nan(), m, "post: NaN and the infinities themselves");
            } else {
                const auto [u, s] = trimmed(v.unscaled(), v.scale());
                check(same(r, u, s), m, "post: the value at the smallest scale not below zero that holds it");
            }
            invariant(r, m);
            return r;
        }

        // sqrt(digits, mode): the root rounded once by mode to digits
        // significant digits; an exact root without the zeros at its end down
        // to half the scale (rounded up, Python's ideal); digits below 1
        // domain_error first; NaN and +inf themselves; a value below zero
        // domain_error; rounding::unnecessary on a root of more digits
        // domain_error; a scale past int32_t length_error (sqrt.md). A root
        // with more digits than asked may lie exactly half way between two
        // (2.25 to one digit): the mode decides it (O-sqrt-half)
        decimal sqrt(int32_t digits, rounding mode = rounding::half_even) const {
            const char* m = "sqrt";
            const bool number = digits >= 1 && v.is_finite() && v.sign() >= 0;
            const int64_t s = v.scale();
            const int64_t ideal = s >= 0 ? (s + 1) / 2 : -((-s) / 2);
            Expected want;
            want.s = ideal;
            if (number && v.sign() > 0) {
                const int64_t place = digits_of(v.unscaled()) - 1 - s;
                const int64_t root_place = place >= 0 ? place / 2 : -((-place + 1) / 2);
                want.s = digits - 1 - root_place;
                // y = v · 10^(2t), the root at t is floor(sqrt(y)) or one more
                const int64_t e = 2 * want.s - s;
                const rational y = e >= 0 ? rational(v.unscaled() * ten_to(e)) : rational(v.unscaled(), ten_to(-e));
                const big_integer lo = y.floor().sqrt();   // P-big: the whole part of the root
                const rational lo2 = rational(lo * lo);
                want.exact = lo2 == y;
                // sqrt(y) against lo + 1/2: 4y against (2lo + 1)^2
                const rational four = y * rational(4);
                const rational mid = rational((lo * 2 + 1) * (lo * 2 + 1));
                const int half = four < mid ? -1 : four > mid ? 1 : 0;
                want.q = lo;
                if (!want.exact) {
                    switch (mode) {
                        case rounding::up:
                        case rounding::ceiling:
                            want.q = lo + 1;
                            break;
                        case rounding::half_even:
                            want.q = half < 0 ? lo : half > 0 ? lo + 1 : ((lo % 2).sign() == 0 ? lo : lo + 1);
                            break;
                        case rounding::half_up:
                            want.q = half < 0 ? lo : lo + 1;
                            break;
                        case rounding::half_down:
                            want.q = half > 0 ? lo + 1 : lo;
                            break;
                        default:
                            break;
                    }
                }
                if (digits_of(want.q) > digits) {
                    want.q = want.q / 10;
                    --want.s;
                }
                if (want.exact) {
                    without_zeros(want.q, want.s, ideal);
                }
            }
            decimal r;
            try {
                r = v.sqrt(digits, mode);
            } catch (const std::domain_error&) {
                const bool why = digits < 1 || (!v.is_nan() && v.sign() < 0) || (number && mode == rounding::unnecessary && !want.exact);
                check(why, m, "throw: domain_error when the value is below zero, digits below 1, or for rounding::unnecessary on a root of more digits");
                reached(m, digits < 1                     ? "throw: domain_error when digits is below 1"
                         : (!v.is_nan() && v.sign() < 0) ? "throw: domain_error when the value is below zero"
                                                         : "throw: domain_error for rounding::unnecessary on a root of more digits");
                throw;
            } catch (const std::length_error&) {
                check(number && !fits_scale(want.s), m, "throw: length_error when the scale of the root is past int32_t");
                reached(m, "throw: length_error when the scale of the root is past int32_t");
                throw;
            }
            check(digits >= 1 && (v.is_nan() || v.sign() >= 0), m, "pre: digits at least 1 and a value not below zero, else the throw");
            if (!v.is_finite()) {
                check(r.identical(v) && r.is_nan() == v.is_nan(), m, "post: NaN and +Infinity themselves");
            } else {
                check(mode != rounding::unnecessary || want.exact, m, "pre: an exact root for rounding::unnecessary, else the throw");
                check(same(r, want.q, want.s), m, "post: the root rounded once by mode to digits significant digits; an exact one down to half the scale");
            }
            invariant(r, m);
            return r;
        }

        // abs(): the value without its sign at the same scale (abs.md)
        decimal abs() const noexcept {
            const char* m = "abs";
            const decimal r = v.abs();
            if (v.is_finite()) {
                check(same(r, v.unscaled().abs(), v.scale()), m, "post: the value without its sign, at the same scale");
            } else {
                check(v.is_nan() ? r.is_nan() : is_kind(r, 2), m, "post: NaN itself, an infinity +Infinity");
            }
            invariant(r, m);
            return r;
        }

        // ----- comparisons (operator_cmp.md, identical.md)

        friend bool operator==(const checked& a, const checked& b) noexcept {
            const bool r = a.v == b.v;
            check(r == (order_of(a.v, b.v) == 0), "operator==", "post: the values equal, whatever the scales; NaN equals NaN");
            if (r) {
                check(hash_of(a.v) == hash_of(b.v), "operator==", "post: equal values hash alike");
            }
            return r;
        }

        friend std::weak_ordering operator<=>(const checked& a, const checked& b) noexcept {
            const std::weak_ordering r = a.v <=> b.v;
            const int want = order_of(a.v, b.v);
            check(want < 0 ? r == std::weak_ordering::less : want > 0 ? r == std::weak_ordering::greater : r == std::weak_ordering::equivalent,
                  "operator<=>", "post: the order of the values: -Infinity, the numbers, +Infinity, NaN");
            return r;
        }

        bool identical(const checked& other) const noexcept {
            const bool r = v.identical(other.v);
            const bool want = rank_of(v) == rank_of(other.v) &&
                              (!v.is_finite() || (v.scale() == other.v.scale() && v.unscaled() == other.v.unscaled()));
            check(r == want, "identical", "post: the same value at the same scale; NaN to NaN, each infinity to itself");
            return r;
        }

        // ----- conversions

        // to_string(): the plain form (to_string.md); what parse reads back of
        // it where the first digit's place is within parse's million. The
        // text passes string::max_size() (UINT32_MAX) only for an unscaled
        // part of more than 2^31 digits, since a scale is at most 2^31 in
        // magnitude: the throw stands unreached (O-text-length), its clause
        // the length the text would have against that bound
        string to_string() const {
            const char* m = "to_string";
            string r;
            try {
                r = v.to_string();
            } catch (const std::length_error&) {
                const int64_t n = digits_of(v.unscaled());
                const int64_t s = v.scale();
                const int64_t length = (v.sign() < 0) + (s <= 0 ? n + (v.sign() ? -s : 0) : s >= n ? s + 2 : n + 1);
                check(v.is_finite() && uint64_t(length) > string::max_size(), m,
                      "throw: length_error when the text has more characters than a string holds");
                throw;
            }
            check(str(r) == text_of(v), m, "post: every digit, a point before the last scale of them, zeros after at a negative scale");
            // within parse's limit: the first digit's place within a million either way
            const int64_t place = digits_of(v.unscaled()) - 1 - v.scale();
            if (v.is_finite() && place <= 1000000 && place >= -1000000) {
                const auto back = decimal::parse(r.as_string_view());
                check(back.has_value() && same(*back, v.scale() >= 0 ? v.unscaled() : v.unscaled() * ten_to(-int64_t(v.scale())),
                                               std::max<int64_t>(v.scale(), 0)),
                      m, "post: parse reads it back to the value, at its scale where that is not negative");
            }
            return r;
        }

        // to_scientific(): every digit, the place of the first as the
        // exponent; parse reads it back at the same scale where the exponent
        // is within a million (O-sci-readback) (to_scientific.md); length_error
        // where the digits and the longest sign, point and exponent (16 more)
        // pass string::max_size(), unreached as to_string's (O-text-length)
        string to_scientific() const {
            const char* m = "to_scientific";
            string r;
            try {
                r = v.to_scientific();
            } catch (const std::length_error&) {
                check(v.is_finite() && uint64_t(digits_of(v.unscaled())) + 16 > string::max_size(), m,
                      "throw: length_error when the digits and 16 more characters pass what a string holds");
                throw;
            }
            const std::string want = v.is_finite() ? scientific_of(v.unscaled(), v.scale()) : special_text(v);
            check(str(r) == want, m, "post: the first digit, a point and the others, e, the sign and the exponent");
            if (v.is_finite()) {
                const int64_t exponent = digits_of(v.unscaled()) - 1 - v.scale();
                if (exponent <= 1000000 && exponent >= -1000000) {
                    const auto back = decimal::parse(r.as_string_view());
                    check(back.has_value() && back->identical(v), m, "post: parse reads it back to the same value at the same scale");
                }
            }
            return r;
        }

        // to_double(): the nearest double, a tie to the even one; past the
        // largest an infinity, below half the smallest subnormal a zero, each
        // of the sign; NaN and the infinities themselves (to_double.md)
        double to_double() const noexcept {
            const char* m = "to_double";
            const double r = v.to_double();
            if (v.is_nan()) {
                check(r != r, m, "post: NaN is NaN");
            } else if (v.is_infinite()) {
                check(r == (v.sign() > 0 ? HUGE_VAL : -HUGE_VAL), m, "post: an infinity is the infinity of its sign");
            } else if (v.sign() == 0) {
                check(same_double(r, 0.0), m, "post: zero is 0.0");
            } else {
                check(same_double(r, nearest_double(v.unscaled(), v.scale())), m, "post: the nearest double, a tie to the even one, of the value's sign");
            }
            return r;
        }

        // to_int64(): the value when it is whole and int64_t holds it, nullopt
        // otherwise (to_int64.md)
        optional<int64_t> to_int64() const noexcept {
            const char* m = "to_int64";
            const optional<int64_t> r = v.to_int64();
            optional<big_integer> whole;
            if (v.is_finite()) {
                const big_integer& u = v.unscaled();
                const int64_t s = v.scale();
                if (u.sign() == 0) {
                    whole = big_integer();
                } else if (s <= 0) {
                    if (-s <= 19) {
                        whole = u * ten_to(-s);
                    }
                } else if (s < digits_of(u)) {
                    auto [q, rem] = u.div_rem(ten_to(s));
                    if (rem.sign() == 0) {
                        whole = q;
                    }
                }
            }
            const optional<int64_t> want = whole ? whole->to_int64() : optional<int64_t>();
            check(r == want, m, "post: the value when it is whole and int64_t holds it, else nullopt");
            return r;
        }

        // to_big_integer(mode): the value rounded by mode to a whole number,
        // towards zero by default; domain_error for NaN and the infinities and
        // for rounding::unnecessary on a value not whole (to_big_integer.md)
        big_integer to_big_integer(rounding mode = rounding::down) const {
            const char* m = "to_big_integer";
            Rounded want;
            if (v.is_finite()) {
                want = divided(v.unscaled(), big_integer(1), v.scale(), mode);
            }
            big_integer r;
            try {
                r = v.to_big_integer(mode);
            } catch (const std::domain_error&) {
                check(!v.is_finite() || (mode == rounding::unnecessary && !want.exact), m,
                      "throw: domain_error for NaN and the infinities, and for rounding::unnecessary on a value not whole");
                reached(m, !v.is_finite() ? "throw: domain_error for NaN and the infinities"
                                          : "throw: domain_error for rounding::unnecessary on a value not whole");
                throw;
            }
            check(v.is_finite() && (mode != rounding::unnecessary || want.exact), m, "pre: a whole value for rounding::unnecessary, a number, else the throw");
            check(r == want.q, m, "post: the value rounded by mode to a whole number");
            return r;
        }

        // to_rational(): the value as a fraction exactly; domain_error for NaN
        // and the infinities (to_rational.md)
        rational to_rational() const {
            const char* m = "to_rational";
            rational r;
            try {
                r = v.to_rational();
            } catch (const std::domain_error&) {
                check(!v.is_finite(), m, "throw: domain_error for NaN and the infinities");
                reached(m, "throw: domain_error for NaN and the infinities");
                throw;
            }
            check(v.is_finite(), m, "pre: a number, else the throw");
            check(r == value_of(v.unscaled(), v.scale()), m, "post: the value as a fraction, exactly");
            return r;
        }

        // format_value(out, v, spec) (format_value.md): the text by the type
        // and the precision — none or 'f' to_string, a precision the value
        // rescaled half-even to that many places, 'e' to_scientific, 'e' with
        // a precision the value rounded half-even to that many digits after
        // the first and padded with zeros to them (a zero keeps its place:
        // 0.00 to three is 0.000e+1, Python's) — of the value without its
        // sign; NaN and the infinities their text whatever the type; before
        // it '-' for a value below zero, else the '+' or ' ' asked for (NaN
        // takes it: O-format-nan-sign); then the field: the width, the fill
        // before it (right, the default), after it ('<') or half before ('^');
        // a '0' without an alignment puts zeros after the sign (txt's field,
        // P-field). length_error stands unreached (to_string's)
        static std::string spec_text(const decimal& v, const txt::format_spec& spec) {
            const decimal a = v.sign() < 0 ? -v : v;   // the negation's own contract holds it
            if (!v.is_finite()) {
                return special_text(a);
            }
            const big_integer& u = a.unscaled();
            const int64_t s = a.scale();
            if (spec.type == 'e') {
                if (spec.precision < 0) {
                    return scientific_of(u, s);
                }
                const int64_t places = spec.precision;
                if (u.sign() == 0) {
                    const int64_t exponent = places - s;
                    std::string t = places ? "0." + std::string(size_t(places), '0') : "0";
                    t += exponent < 0 ? "e-" : "e+";
                    t += std::to_string(exponent < 0 ? -exponent : exponent);
                    return t;
                }
                const int64_t want = places + 1;
                const int64_t have = digits_of(u);
                if (have <= want) {
                    return scientific_of(u * ten_to(want - have), s + (want - have));
                }
                Rounded q = divided(u, big_integer(1), have - want, rounding::half_even);
                int64_t t = s - (have - want);
                if (digits_of(q.q) > want) {
                    q.q = q.q / 10;
                    --t;
                }
                return scientific_of(q.q, t);
            }
            if (spec.precision >= 0) {
                const Rounded q = divided(u, big_integer(1), s - spec.precision, rounding::half_even);
                return plain_of(q.q, spec.precision);
            }
            return plain_of(u, s);
        }

        static std::string field_of(const std::string& body, const std::string& head, const txt::format_spec& spec) {
            const size_t n = head.size() + body.size();
            const size_t pad = spec.width > n ? spec.width - n : 0;
            if (spec.zero && !spec.align) {
                return head + std::string(pad, '0') + body;
            }
            std::string fill;
            const char32_t c = spec.fill;
            if (c < 0x80) {
                fill += char(c);
            } else if (c < 0x800) {
                fill += char(0xC0 | (c >> 6));
                fill += char(0x80 | (c & 0x3F));
            } else if (c < 0x10000) {
                fill += char(0xE0 | (c >> 12));
                fill += char(0x80 | ((c >> 6) & 0x3F));
                fill += char(0x80 | (c & 0x3F));
            } else {
                fill += char(0xF0 | (c >> 18));
                fill += char(0x80 | ((c >> 12) & 0x3F));
                fill += char(0x80 | ((c >> 6) & 0x3F));
                fill += char(0x80 | (c & 0x3F));
            }
            const char how = spec.align ? spec.align : '>';
            const size_t before = how == '>' ? pad : how == '^' ? pad / 2 : 0;
            std::string out;
            for (size_t i = 0; i < before; ++i) {
                out += fill;
            }
            out += head + body;
            for (size_t i = before; i < pad; ++i) {
                out += fill;
            }
            return out;
        }

        friend void format_value(txt::format_sink& out, const checked& c, const txt::format_spec& spec) {
            const char* m = "format_value";
            char none = 0;
            txt::format_sink count(&none, 0);
            format_value(count, c.v, spec);
            std::string got(count.size(), '\0');
            txt::format_sink again(got.data(), got.size());
            format_value(again, c.v, spec);
            const std::string head = c.v.sign() < 0 ? "-" : (spec.sign == '+' || spec.sign == ' ') ? std::string(1, spec.sign) : "";
            const std::string want = field_of(spec_text(c.v, spec), head, spec);
            check(again.size() == got.size() && got == want, m,
                  "post: the text the type and precision name, the sign, in its field: the width, the fill, the alignment (right by default)");
            out.put(got.data(), got.size());
            invariant(c.v, m);
        }

        // operator<<(os, v): writes to_string() (to_string.md (2))
        friend std::ostream& operator<<(std::ostream& os, const checked& c) {
            std::ostringstream mine;
            mine << c.v;
            check(mine.str() == text_of(c.v), "operator<<", "post: writes to_string() to the stream");
            return os << c.v;
        }
    };
}
