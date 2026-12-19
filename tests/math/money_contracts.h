//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The contracts of sgcl::math::money as C++ expressions (DESIGN 1297, 1298,
// 1337): the invariant and every public member's and free function's
// precondition, postcondition and throw clause, read against
// sgcl/math/money.h, src/math/money.cpp and the pages of
// docs/sgcl/math/money/. Part 1 of the class's proof; the domain program of
// tests/math/proof/ checks them over a whole small domain,
// tools/proof_tie.py ties each to its member, its body (in the header and in
// the source) and its page (tests/math/proof/money.tie).
//
// checked holds one money and has every public member of it with the same
// signature: each takes what it needs before the call, calls the member and
// checks on return the postcondition, on an exception the throw clause, and
// in both the invariant. A clause that does not hold calls
// on_violation(member, clause); a documented throw that happens calls
// on_reached(member, clause), so that the domain can say every documented
// throw was reached. The free functions (the operators, convert) are friends
// over checked.
//
// A contract states what the page states, no more, and decides it apart from
// the member's code: an amount by the decimal's exact arithmetic and by
// rationals (the premises of the proof file), a rounding by the definition of
// its mode (rounded_as below, not by rescale), the text by the digits of the
// unscaled part (text_at, not by decimal's to_string), the grammar of parse
// by a reader of its own (read_text, not by the member's scan).
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/rounding.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/math/decimal.h>
#include <sgcl/math/money.h>
#include <sgcl/math/parse_error.h>
#include <sgcl/math/rational.h>
#include <sgcl/txt/currency.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/number.h>

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace money_contract {
    using sgcl::expected;
    using sgcl::optional;
    using sgcl::rounding;
    using sgcl::span;
    using sgcl::string;
    using sgcl::string_view;
    using sgcl::vector;
    using sgcl::math::big_integer;
    using sgcl::math::decimal;
    using sgcl::math::money;
    using sgcl::math::parse_error;
    using sgcl::math::rational;
    using std::int32_t;
    using std::int64_t;
    using std::size_t;
    namespace txt = sgcl::txt;

    // The handlers the domain program sets: a clause that does not hold, a
    // documented throw that happened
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

    // floor(n / d) of whole numbers, d > 0
    inline big_integer floor_div(const big_integer& n, const big_integer& d) {
        return rational(n, d).floor();
    }

    inline rational ratio(const decimal& d) {
        return d.to_rational();
    }

    // Whether q, at `digits` places, is x rounded by `mode` (core/rounding.h,
    // each mode's own sentence): x exact at the places gives x; otherwise q is
    // one of the two neighbours lo < x < hi, the one the mode names. The mode
    // unnecessary has no result for such an x (its throw clause).
    inline bool rounded_as(const rational& x, const decimal& q, int32_t digits, rounding mode) {
        const big_integer unit_den = digits >= 0 ? ten_to(digits) : big_integer(1);
        const big_integer unit_num = digits >= 0 ? big_integer(1) : ten_to(-int64_t(digits));
        // x / unit = x.num * unit_den / (x.den * unit_num)
        const big_integer n = x.numerator() * unit_den;
        const big_integer d = x.denominator() * unit_num;
        const big_integer lo = floor_div(n, d);
        const rational qr = ratio(q) * rational(unit_den, unit_num);   // q in units
        if (!(qr.denominator() == big_integer(1))) {
            return false;
        }
        const big_integer k = qr.numerator();
        if ((lo * d) == n) {
            return k == lo;
        }
        const big_integer hi = lo + 1;
        const bool positive = x.numerator().sign() > 0;
        // twice the distance from lo, against one unit
        const big_integer twice = (n - lo * d) * 2;
        const int half = twice < d ? -1 : (twice > d ? 1 : 0);
        switch (mode) {
        case rounding::down:
            return k == (positive ? lo : hi);
        case rounding::up:
            return k == (positive ? hi : lo);
        case rounding::ceiling:
            return k == hi;
        case rounding::floor:
            return k == lo;
        case rounding::half_even:
            return half < 0 ? k == lo : half > 0 ? k == hi : k == ((lo % 2).sign() == 0 ? lo : hi);
        case rounding::half_up:
            return half < 0 ? k == lo : half > 0 ? k == hi : k == (positive ? hi : lo);
        case rounding::half_down:
            return half < 0 ? k == lo : half > 0 ? k == hi : k == (positive ? lo : hi);
        case rounding::unnecessary:
            return false;
        }
        return false;
    }

    // Whether x ends within `digits` places
    inline bool exact_at(const rational& x, int32_t digits) {
        const big_integer n = digits >= 0 ? x.numerator() * ten_to(digits) : x.numerator();
        const big_integer d = digits >= 0 ? x.denominator() : x.denominator() * ten_to(-int64_t(digits));
        return (floor_div(n, d) * d) == n;
    }

    // The value of a written with `places` digits after the point (places >=
    // its scale, >= 0): the digits of the unscaled part, zeros in front where
    // fewer, a point before the last `places`, a '-' for a value below zero
    inline std::string text_at(const decimal& a, int32_t places) {
        big_integer u = a.unscaled() * ten_to(int64_t(places) - a.scale());
        const bool minus = u.sign() < 0;
        std::string digits(u.abs().to_string().as_string_view());
        if (digits.size() < size_t(places) + 1) {
            digits.insert(0, size_t(places) + 1 - digits.size(), '0');
        }
        if (places > 0) {
            digits.insert(digits.size() - size_t(places), 1, '.');
        }
        return (minus ? "-" : "") + digits;
    }

    // The text to_string writes (to_string.md): no currency, the decimal's own
    // text; a currency, the amount at least at its digits, a space, the code
    inline std::string text_of(const money& m) {
        if (!m.currency()) {
            return std::string(m.amount().to_string().as_string_view());
        }
        const int32_t places = std::max<int32_t>(m.amount().scale(), m.currency().digits());
        return text_at(m.amount(), places) + " " + std::string(m.currency().code().as_string_view());
    }

    // A code point as UTF-8 (RFC 3629, section 3): the fill a field is padded with
    inline std::string utf8_of(char32_t c) {
        std::string s;
        if (c < 0x80) {
            s += char(c);
        } else if (c < 0x800) {
            s += char(0xC0 | (c >> 6));
            s += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            s += char(0xE0 | (c >> 12));
            s += char(0x80 | ((c >> 6) & 0x3F));
            s += char(0x80 | (c & 0x3F));
        } else {
            s += char(0xF0 | (c >> 18));
            s += char(0x80 | ((c >> 12) & 0x3F));
            s += char(0x80 | ((c >> 6) & 0x3F));
            s += char(0x80 | (c & 0x3F));
        }
        return s;
    }

    // parse.md's grammar, read apart from the member: "12.50 PLN" or
    // "PLN 12.50", an amount (an optional '-', digits, an optional point with
    // digits after it), one space, three ASCII letters. On a match, the
    // amount's and the code's places in the text
    struct Shape {
        bool ok = false;
        size_t amount_at = 0, amount_end = 0, code_at = 0;
    };

    inline bool ascii_letter(char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    }

    inline bool ascii_digit(char c) {
        return c >= '0' && c <= '9';
    }

    inline bool is_amount(std::string_view a) {
        size_t k = 0;
        if (k < a.size() && a[k] == '-') {
            ++k;
        }
        const size_t whole = k;
        while (k < a.size() && ascii_digit(a[k])) {
            ++k;
        }
        if (k == whole) {
            return false;
        }
        if (k == a.size()) {
            return true;
        }
        if (a[k] != '.') {
            return false;
        }
        const size_t frac = ++k;
        while (k < a.size() && ascii_digit(a[k])) {
            ++k;
        }
        return k > frac && k == a.size();
    }

    inline bool is_code(std::string_view c) {
        return c.size() == 3 && ascii_letter(c[0]) && ascii_letter(c[1]) && ascii_letter(c[2]);
    }

    inline Shape read_text(std::string_view t) {
        Shape s;
        if (t.size() >= 5 && is_code(t.substr(0, 3)) && t[3] == ' ' && is_amount(t.substr(4))) {
            s.ok = true;
            s.code_at = 0;
            s.amount_at = 4;
            s.amount_end = t.size();
        } else if (t.size() >= 5 && is_code(t.substr(t.size() - 3)) && t[t.size() - 4] == ' '
                   && is_amount(t.substr(0, t.size() - 4))) {
            s.ok = true;
            s.amount_at = 0;
            s.amount_end = t.size() - 4;
            s.code_at = t.size() - 3;
        }
        return s;
    }

    // parse.md's "first byte that does not fit", for a text of at most 1024 bytes outside the grammar: the
    // form is chosen by the first byte (a letter begins the code, anything else the amount); the code's reason
    // at the code's first byte, or where the space after it or the code itself should be; in the amount, the
    // first byte that is not a digit, a sign at its start or one point between digits, and where a digit is
    // wanted at the amount's end, "no digits after the sign" (parse.md)
    struct Misfit {
        const char* reason = nullptr;
        size_t at = 0;
    };

    inline Misfit misfit_of_amount(std::string_view t, size_t at, size_t end) {
        size_t i = at;
        if (i < end && t[i] == '-') {
            ++i;
        }
        const size_t digits = i;
        while (i < end && ascii_digit(t[i])) {
            ++i;
        }
        if (i == digits) {
            return {i == end ? "no digits after the sign" : "not a digit in base 10", i};
        }
        if (i < end && t[i] == '.') {
            const size_t fraction = ++i;
            while (i < end && ascii_digit(t[i])) {
                ++i;
            }
            if (i == fraction) {
                return {i == end ? "no digits after the sign" : "not a digit in base 10", i};
            }
        }
        if (i != end) {
            return {"not a digit in base 10", i};
        }
        return {};
    }

    inline Misfit misfit_of(std::string_view t) {
        constexpr const char* code = "not a currency code of three letters";
        if (ascii_letter(t[0])) {
            if (t.size() < 4 || !ascii_letter(t[1]) || !ascii_letter(t[2])) {
                return {code, 0};
            }
            if (t[3] != ' ') {
                return {code, 3};
            }
            return misfit_of_amount(t, 4, t.size());
        }
        const size_t sp = t.find(' ');
        if (sp == std::string_view::npos) {
            return {code, t.size()};
        }
        const Misfit a = misfit_of_amount(t, 0, sp);
        if (a.reason) {
            return a;
        }
        if (!is_code(t.substr(sp + 1))) {
            return {code, sp + 1};
        }
        return {};
    }

    // parse_error's message: the reason, " at byte ", the offset (parse_error/message.md)
    inline bool said(const parse_error& e, const char* reason) {
        return std::string(e.message().as_string_view()) == std::string(reason) + " at byte " + std::to_string(e.offset());
    }

    // The type's own promises (README, the pages' Exceptions sections and
    // signatures), checked where checked is made
    template<class M>
    concept made_from_zero = requires { M(0); };

    template<class M>
    concept made_from_null = requires { M(nullptr); };

    template<class M>
    concept made_from_text = requires(string_view t) { M(t); };

    template<class M>
    concept text_converts = std::is_convertible_v<string_view, M>;

    inline constexpr bool type_contract() {
        bool ok = sizeof(money) == 32;   // README, Rules: a value of 32 bytes
        ok = ok && std::is_nothrow_default_constructible_v<money>;
        // money.md (5): money(nullptr) and money(0) do not compile; (4) a
        // literal text constructs explicitly
        ok = ok && !made_from_null<money> && !made_from_zero<money> && made_from_text<money> && !text_converts<money>;
        // money.md (6): copied as a decimal is, noexcept (decimal (12))
        ok = ok && std::is_nothrow_copy_constructible_v<money> && std::is_nothrow_copy_assignable_v<money>;
        // the members whose page says "Exceptions: None"
        ok = ok && requires(const money& m, string_view t) {
            requires noexcept(money::parse(t)) && noexcept(money::from_text(t));
            requires noexcept(m.amount()) && noexcept(m.currency()) && noexcept(m.zero()) && noexcept(m.negative());
            requires noexcept(m == m) && noexcept(m <=> m);
        };
        // format_value.md: it does not throw; {} takes no type and no precision
        ok = ok && requires(txt::format_sink& out, const money& m, const txt::format_spec& spec) {
            requires noexcept(format_value(out, m, spec));
        };
        ok = ok && txt::formatter<money>::takes(0) && !txt::formatter<money>::takes('s') && !txt::formatter<money>::takes_precision();
        // operator_cmp.md (2): a partial order, unordered across currencies
        ok = ok && std::is_same_v<decltype(std::declval<const money&>() <=> std::declval<const money&>()), std::partial_ordering>;
        return ok;
    }
    static_assert(type_contract(), "money's type contract: 32 bytes, the deleted forms, noexcept where the pages say none, the specifications {} takes");

    // ----- the invariant, at every exit of every member:
    // I1 the amount is finite (money.md (2), operator_arith.md (3), div.md,
    //    convert.md refuse what is not; every result of exact arithmetic of
    //    finite decimals is finite).
    // I2 an amount of no currency is zero (README: money() is the zero of
    //    none; no constructor makes another amount of none, and the
    //    arithmetic of zeros of none gives zero).
    inline void invariant(const money& v, const char* m) {
        check(v.amount().is_finite(), m, "I1: the amount is finite");
        check(bool(v.currency()) || v.amount().sign() == 0, m, "I2: an amount of no currency is zero");
    }

    // A copy shares the amount's value and keeps the currency (money.md (6),
    // README "copied and assigned as a decimal is"); the source unchanged
    inline void copied(const money& from, const money& to, const char* m) {
        check(to.amount().identical(from.amount()) && to.currency() == from.currency(), m, "post: a copy is the value copied");
    }

    class checked {
    public:
        money v;

        // ----- constructors

        // money(): post the zero of no currency, text "0" (money.md (1))
        checked() noexcept {
            const char* m = "money()";
            check(!v.currency() && v.amount().sign() == 0, m, "post: the zero of no currency");
            check(text_of(v) == "0", m, "post: its text is \"0\"");
            invariant(v, m);
        }

        // money(const money&): a copy is the value copied, the source as it
        // was (money.md (6))
        checked(const checked& other) noexcept
        : v(other.v) {
            const char* m = "money(const money&)";
            copied(other.v, v, m);
            invariant(v, m);
        }

        // money(money&&): the value handed on, the source left money(), the
        // zero of no currency at scale 0 (money.md (7)). The move constructor
        // runs on the source's money in the body, where its value before the
        // move is at hand; this checked holds the value as a copy of it
        checked(checked&& other) noexcept
        : v(other.v) {
            const char* m = "money(money&&)";
            const money was = other.v;
            const money taken(std::move(other.v));
            check(taken.amount().identical(was.amount()) && taken.currency() == was.currency(), m, "post: the value handed on");
            check(!other.v.currency() && other.v.amount().identical(decimal()), m, "post: the source left money()");
            invariant(other.v, m);
            invariant(taken, m);
        }

        // operator=(const money&): the value copied, the source as it was;
        // into itself the value kept (operator_assign.md (1))
        checked& operator=(const checked& other) noexcept {
            const char* m = "operator=(const money&)";
            const money was = other.v;
            v = other.v;
            copied(was, v, m);
            check(other.v.amount().identical(was.amount()) && other.v.currency() == was.currency(), m, "post: the source as it was");
            invariant(v, m);
            return *this;
        }

        // operator=(money&&): the value handed on, the source left money();
        // into itself the value kept (operator_assign.md (2))
        checked& operator=(checked&& other) noexcept {
            const char* m = "operator=(money&&)";
            const money was = other.v;
            const bool self = &other == this;
            v = std::move(other.v);
            check(v.amount().identical(was.amount()) && v.currency() == was.currency(), m, "post: the value handed on");
            if (!self) {
                check(!other.v.currency() && other.v.amount().identical(decimal()), m, "post: the source left money()");
                invariant(other.v, m);
            }
            invariant(v, m);
            return *this;
        }

        // money(amount, c): post the amount as it is, of c; throw
        // invalid_argument when c is none or amount not finite (money.md (2))
        checked(const decimal& amount, const txt::currency& c) {
            const char* m = "money(amount, currency)";
            try {
                v = money(amount, c);
            } catch (const std::invalid_argument&) {
                check(!c || !amount.is_finite(), m, "throw: invalid_argument when c is no currency or the amount is not finite");
                reached(m, "throw: invalid_argument when c is no currency or the amount is not finite");
                throw;
            }
            check(c && amount.is_finite(), m, "pre: a currency and a finite amount, else the throw");
            check(v.amount().identical(amount) && v.currency() == c, m, "post: the amount as it is, of c");
            invariant(v, m);
        }

        // money(minor_units, c, in_place): post minor_units at c's digits;
        // throw invalid_argument when c is none (money.md (3))
        checked(int64_t minor_units, const txt::currency& c, std::in_place_t) {
            const char* m = "money(minor_units, currency, in_place)";
            try {
                v = money(minor_units, c, std::in_place);
            } catch (const std::invalid_argument&) {
                check(!c, m, "throw: invalid_argument when c is no currency");
                reached(m, "throw: invalid_argument when c is no currency");
                throw;
            }
            check(bool(c), m, "pre: a currency, else the throw");
            check(v.amount().identical(decimal(minor_units, int32_t(c.digits()))) && v.currency() == c, m,
                  "post: minor_units at the currency's digits");
            invariant(v, m);
        }

        // explicit money(text): post parse's value; throw
        // bad_expected_access<parse_error> with parse's error (money.md (4))
        explicit checked(string_view text) {
            const char* m = "money(text)";
            const auto p = money::parse(text);
            try {
                v = money(text);
            } catch (const sgcl::bad_expected_access<parse_error>& e) {
                check(!p && e.error() == p.error(), m, "throw: bad_expected_access<parse_error> with parse's error");
                reached(m, "throw: bad_expected_access<parse_error> with parse's error");
                throw;
            }
            check(p.has_value() && v == *p && v.amount().identical(p->amount()), m, "post: parse's value");
            invariant(v, m);
        }

        // money(nullptr) does not compile (money.md (5)): type_contract above
        checked(std::nullptr_t) = delete;

        // ----- parse.md: the grammar read apart (read_text), the amount by
        // decimal's parse and the code by currency's (premises); a value whose
        // text as to_string writes it passes 1024 bytes is refused at the
        // amount's end; on a failure, the reason and its byte as the page
        // lists them
        static expected<money, parse_error> parse(string_view text) noexcept {
            const char* m = "parse";
            const std::string_view t(text.data(), text.size());
            const auto r = money::parse(text);
            const Shape s = read_text(t);
            optional<money> want;
            bool code_ok = false;
            if (t.size() <= 1024 && s.ok) {
                auto c = txt::currency::parse(t.substr(s.code_at, 3));
                code_ok = c.has_value();
                if (code_ok) {
                    want = money(decimal(t.substr(s.amount_at, s.amount_end - s.amount_at)), *c);
                }
            }
            if (r) {
                invariant(*r, m);
                check(want.has_value(), m, "post: a value only of the grammar's text, at most 1024 bytes, of a code currency reads");
                check(want.has_value() && *r == *want && r->amount().identical(want->amount()), m,
                      "post: the amount as written (its scale the digits after the point), the code's currency in any case");
                const std::string back = text_of(*r);
                check(back.size() <= 1024, m, "post: what to_string writes of the value is at most 1024 bytes");
                const auto again = money::parse(string_view(back.data(), back.size()));
                check(again.has_value() && *again == *r, m, "post: what to_string writes of the value reads back equal");
                return r;
            }
            const parse_error& e = r.error();
            const size_t at = e.offset();
            if (t.size() > 1024) {
                check(said(e, "text longer than 1024 bytes") && at == 1024, m, "post: a text past 1024 bytes refused at byte 1024");
                reached(m, "post: a text past 1024 bytes refused at byte 1024");
            } else if (t.empty()) {
                check(said(e, "empty text") && at == 0, m, "post: an empty text refused at byte 0");
            } else if (want.has_value()) {
                check(said(e, "text longer than 1024 bytes as to_string writes it") && at == s.amount_end && text_of(*want).size() > 1024,
                      m, "post: a value written past 1024 bytes refused at the amount's end");
                reached(m, "post: a value written past 1024 bytes refused at the amount's end");
            } else {
                // outside the grammar: the reason and the byte parse.md's reading names (misfit_of)
                const Misfit f = misfit_of(t);
                check(f.reason != nullptr && said(e, f.reason) && at == f.at, m,
                      "post: a text outside the grammar refused at its first byte that does not fit, with that byte's reason");
            }
            return r;
        }

        // ----- parts

        // amount(), currency(): the parts as they are (amount.md, currency.md)
        const decimal& amount() const noexcept {
            check(v.amount().is_finite(), "amount", "post: the amount, a finite decimal");
            return v.amount();
        }

        // currency.md: "the currency of the amount ... money() has none, txt::currency(), which converts to false";
        // "a reference to the currency, valid while the money lives": a reference into the money itself, the same on
        // every call; a currency that is one is the currency its code names (its digits and cash rounding are
        // txt::currency's), and one that is none goes with a zero
        const txt::currency& currency() const noexcept {
            const txt::currency& c = v.currency();
            const auto at = reinterpret_cast<std::uintptr_t>(&c), self = reinterpret_cast<std::uintptr_t>(&v);
            check(at >= self && at + sizeof(c) <= self + sizeof(v) && &v.currency() == &c, "currency",
                  "post: a reference into the money, the same on every call");
            if (c) {
                const string code = c.code();
                check(txt::currency(code.as_string_view()) == c, "currency", "post: the currency its code names");
            } else {
                check(c == txt::currency() && v.amount().sign() == 0, "currency", "post: none, txt::currency(), with a zero");
            }
            return c;
        }

        // minor_units(): the amount in minor units at the currency's digits;
        // domain_error when it has more digits or more units than int64_t
        // holds (minor_units.md)
        int64_t minor_units() const {
            const char* m = "minor_units";
            const int32_t d = int32_t(v.currency().digits());
            const bool whole = exact_at(ratio(v.amount()), d);
            int64_t r = 0;
            try {
                r = v.minor_units();
            } catch (const std::domain_error&) {
                bool fits = false;
                if (whole) {
                    const rational u = ratio(v.amount()) * rational(ten_to(d), big_integer(1));
                    fits = u.numerator().to_int64().has_value();
                }
                check(!whole || !fits, m, "throw: domain_error when the amount has more digits than the currency's or more units than int64_t holds");
                reached(m, "throw: domain_error when the amount has more digits than the currency's or more units than int64_t holds");
                invariant(v, m);
                throw;
            }
            check(whole, m, "pre: an amount whole at the digits, else the throw");
            check(decimal(r, d) == v.amount(), m, "post: the minor units are the amount at the currency's digits");
            invariant(v, m);
            return r;
        }

        // zero(), negative(): the amount's sign (zero.md, negative.md)
        bool zero() const noexcept {
            const bool r = v.zero();
            check(r == (v.amount().sign() == 0), "zero", "post: whether the amount is zero");
            return r;
        }

        bool negative() const noexcept {
            const bool r = v.negative();
            check(r == (v.amount().sign() < 0), "negative", "post: whether the amount is below zero");
            return r;
        }

        // ----- rounding

        // round(r): the amount rounded by r to the currency's digits, of the
        // same currency; money() as it is; rounding::unnecessary on an amount
        // not exact at the digits throws domain_error (round.md)
        checked round(rounding r = rounding::half_even) const {
            const char* m = "round";
            checked out;
            try {
                out.v = v.round(r);
            } catch (const std::domain_error&) {
                check(r == rounding::unnecessary && !exact_at(ratio(v.amount()), int32_t(v.currency().digits())), m,
                      "throw: domain_error for rounding::unnecessary on an amount not exact at the digits");
                reached(m, "throw: domain_error for rounding::unnecessary on an amount not exact at the digits");
                throw;
            }
            if (!v.currency()) {
                check(out.v.amount().identical(v.amount()) && !out.v.currency(), m, "post: money() as it is");
            } else {
                const int32_t d = int32_t(v.currency().digits());
                check(out.v.currency() == v.currency(), m, "post: of the same currency");
                check(out.v.amount().scale() == d, m, "post: at the currency's digits");
                check(r == rounding::unnecessary ? out.v.amount() == v.amount() : rounded_as(ratio(v.amount()), out.v.amount(), d, r), m,
                      "post: the amount rounded by r");
            }
            invariant(out.v, m);
            return out;
        }

        // round_cash(r): by the cash digits and step: a step above 1 rounds
        // to whole steps of step x 10^-cash_digits, else to the cash digits;
        // money() as it is (round_cash.md)
        checked round_cash(rounding r = rounding::half_even) const {
            const char* m = "round_cash";
            checked out;
            const int32_t cd = int32_t(v.currency().cash_digits());
            const int step = v.currency().cash_increment();
            try {
                out.v = v.round_cash(r);
            } catch (const std::domain_error&) {
                const bool exact = step <= 1 ? exact_at(ratio(v.amount()), cd)
                                             : exact_at(ratio(v.amount()) / rational(big_integer(step), ten_to(cd)), 0);
                check(r == rounding::unnecessary && !exact, m, "throw: domain_error for rounding::unnecessary on an amount not a whole number of steps");
                reached(m, "throw: domain_error for rounding::unnecessary on an amount not a whole number of steps");
                throw;
            }
            if (!v.currency()) {
                check(out.v.amount().identical(v.amount()) && !out.v.currency(), m, "post: money() as it is");
            } else if (step <= 1) {
                check(out.v.currency() == v.currency() && out.v.amount().scale() == cd, m, "post: at the cash digits, of the same currency");
                check(r == rounding::unnecessary ? out.v.amount() == v.amount() : rounded_as(ratio(v.amount()), out.v.amount(), cd, r), m,
                      "post: the amount rounded by r to the cash digits");
            } else {
                const rational unit(big_integer(step), ten_to(cd));
                const rational steps = ratio(out.v.amount()) / unit;
                check(out.v.currency() == v.currency() && out.v.amount().scale() == cd, m, "post: at the cash digits, of the same currency");
                check(steps.denominator() == big_integer(1), m, "post: a whole number of steps");
                check(r == rounding::unnecessary ? out.v.amount() == v.amount()
                                                 : rounded_as(ratio(v.amount()) / unit, decimal(steps.numerator()), 0, r), m,
                      "post: the number of steps rounded by r");
            }
            invariant(out.v, m);
            return out;
        }

        // ----- arithmetic

        // allocate(ratios): parts proportional to the ratios that sum to the
        // amount at the currency's digits; each the whole minor units of its
        // share, the units left over one each to the largest remainders, the
        // earlier on a tie; a negative amount split as its magnitude, each part
        // negated; invalid_argument for 0 or more than 2^20 ratios, a negative
        // or not finite one, all zero; domain_error for an amount with more
        // digits than the currency's (allocate.md)
        vector<money> allocate(span<const decimal> ratios) const {
            return allocate_as("allocate(span)", ratios, [&] { return v.allocate(ratios); });
        }

        vector<money> allocate(std::initializer_list<decimal> ratios) const {
            const span<const decimal> s(ratios.begin(), ratios.size());
            return allocate_as("allocate(initializer_list)", s, [&] { return v.allocate(ratios); });
        }

        // split(parts): equal parts that sum to the amount, the first ones a
        // minor unit more where it does not divide, a negative amount split as
        // its magnitude; invalid_argument for 0 or more than 2^20 parts;
        // domain_error for an amount with more digits (split.md); the same
        // parts as allocate with equal ratios (split.md)
        vector<money> split(size_t parts) const {
            const char* m = "split";
            const int32_t d = int32_t(v.currency().digits());
            vector<money> out;
            try {
                out = v.split(parts);
            } catch (const std::invalid_argument&) {
                check(parts == 0 || parts > (size_t(1) << 20), m, "throw: invalid_argument for 0 or more than 2^20 parts");
                reached(m, "throw: invalid_argument for 0 or more than 2^20 parts");
                throw;
            } catch (const std::domain_error&) {
                check(parts != 0 && parts <= (size_t(1) << 20) && !exact_at(ratio(v.amount()), d), m,
                      "throw: domain_error for an amount with more digits than the currency's");
                reached(m, "throw: domain_error for an amount with more digits than the currency's");
                throw;
            }
            check(parts != 0 && parts <= (size_t(1) << 20) && exact_at(ratio(v.amount()), d), m, "pre: 1 to 2^20 parts, an amount whole at the digits");
            check(out.size() == parts, m, "post: parts parts");
            const big_integer total = (ratio(v.amount()) * rational(ten_to(d), big_integer(1))).numerator();
            const big_integer mag = total.abs();
            const big_integer each = mag / big_integer(int64_t(parts));
            const big_integer extra = mag % big_integer(int64_t(parts));
            bool ok = true;
            decimal sum;
            for (size_t i = 0; i < out.size(); ++i) {
                invariant(out[i], m);
                const big_integer want = big_integer(int64_t(i)) < extra ? each + 1 : each;
                ok = ok && out[i].currency() == v.currency() && out[i].amount().scale() == d
                     && out[i].amount().unscaled() == (total.sign() < 0 ? -want : want);
                sum += out[i].amount();
            }
            check(ok, m, "post: each part the minor units divided by parts, the first ones a unit more, of the currency at its digits, the sign the amount's");
            check(sum == v.amount(), m, "post: the parts sum to the amount");
            if (parts <= 64) {
                vector<decimal> equal(parts, decimal(1));
                const auto by_ratio = v.allocate(span<const decimal>(equal.data(), equal.size()));
                bool same = by_ratio.size() == out.size();
                for (size_t i = 0; same && i < out.size(); ++i) {
                    same = by_ratio[i].amount().identical(out[i].amount()) && by_ratio[i].currency() == out[i].currency();
                }
                check(same, m, "post: the parts allocate gives with equal ratios");
            }
            return out;
        }

        // div(by, r): the quotient rounded by r to the currency's digits (no
        // currency: the zero of none at scale 0), of the same currency;
        // domain_error when by is zero or for rounding::unnecessary on a
        // quotient not exact at the digits, invalid_argument when by is not
        // finite (div.md)
        checked div(const decimal& by, rounding r = rounding::half_even) const {
            const char* m = "div";
            const int32_t d = v.currency() ? int32_t(v.currency().digits()) : 0;
            checked out;
            try {
                out.v = v.div(by, r);
            } catch (const std::invalid_argument&) {
                check(!by.is_finite(), m, "throw: invalid_argument when by is not finite");
                reached(m, "throw: invalid_argument when by is not finite");
                throw;
            } catch (const std::domain_error&) {
                const bool zero = by.is_finite() && by.sign() == 0;
                check(zero || (r == rounding::unnecessary && !exact_at(ratio(v.amount()) / ratio(by), d)), m,
                      "throw: domain_error when by is zero, or for rounding::unnecessary on a quotient not exact at the digits");
                reached(m, zero ? "throw: domain_error when by is zero"
                                : "throw: domain_error for rounding::unnecessary on a quotient not exact at the digits");
                throw;
            }
            check(by.is_finite() && by.sign() != 0, m, "pre: a finite divisor other than zero, else the throw");
            check(out.v.currency() == v.currency(), m, "post: of the same currency");
            if (v.currency()) {
                const rational x = ratio(v.amount()) / ratio(by);
                check(out.v.amount().scale() == d, m, "post: at the currency's digits");
                check(r == rounding::unnecessary ? ratio(out.v.amount()) == x : rounded_as(x, out.v.amount(), d, r), m,
                      "post: the quotient rounded by r");
            } else {
                // div.md: an amount of no currency, a zero, divides to the zero of none at scale 0
                check(out.v.amount().sign() == 0 && out.v.amount().scale() == 0, m, "post: no currency: the zero at scale 0");
            }
            invariant(out.v, m);
            return out;
        }

        // operator-(): the amount negated, of the same currency (operator_arith.md (4))
        checked operator-() const {
            const char* m = "operator-()";
            checked out;
            out.v = -v;
            check(out.v.amount() == -v.amount() && out.v.amount().scale() == v.amount().scale() && out.v.currency() == v.currency(), m,
                  "post: the amount negated at its scale, of the same currency");
            invariant(out.v, m);
            return out;
        }

        // operator+=, operator-=: *this = *this + b (operator_arith.md (5), (6));
        // on a throw *this unchanged
        checked& operator+=(const checked& b) {
            return compound("operator+=", b, true);
        }

        checked& operator-=(const checked& b) {
            return compound("operator-=", b, false);
        }

        // operator+, operator-: within one currency, exact, the scale the
        // larger of the two; money() is the zero of the other's currency;
        // invalid_argument naming both codes for two currencies
        // (operator_arith.md (1), (2))
        friend checked operator+(const checked& a, const checked& b) {
            return sum_as("operator+", a.v, b.v, true);
        }

        friend checked operator-(const checked& a, const checked& b) {
            return sum_as("operator-", a.v, b.v, false);
        }

        // operator*: exact, the scale the sum of the scales, of a's currency;
        // invalid_argument for a factor not finite (operator_arith.md (3))
        friend checked operator*(const checked& a, const decimal& b) {
            const char* m = "operator*";
            checked out;
            try {
                out.v = a.v * b;
            } catch (const std::invalid_argument&) {
                check(!b.is_finite(), m, "throw: invalid_argument when b is not finite");
                reached(m, "throw: invalid_argument when b is not finite");
                throw;
            }
            check(b.is_finite(), m, "pre: a finite factor, else the throw");
            check(ratio(out.v.amount()) == ratio(a.v.amount()) * ratio(b) && out.v.amount().scale() == a.v.amount().scale() + b.scale()
                  && out.v.currency() == a.v.currency(), m, "post: the exact product, its scale the sum of the scales, of a's currency");
            invariant(out.v, m);
            return out;
        }

        // operator==: one currency and equal values (operator_cmp.md (1))
        friend bool operator==(const checked& a, const checked& b) noexcept {
            const bool r = a.v == b.v;
            check(r == (a.v.currency() == b.v.currency() && ratio(a.v.amount()) == ratio(b.v.amount())), "operator==",
                  "post: one currency and equal values");
            return r;
        }

        // operator<=>: unordered across currencies, else the values' order
        // (operator_cmp.md (2))
        friend std::partial_ordering operator<=>(const checked& a, const checked& b) noexcept {
            const auto r = a.v <=> b.v;
            if (!(a.v.currency() == b.v.currency())) {
                check(r == std::partial_ordering::unordered, "operator<=>", "post: two currencies unordered");
            } else {
                const rational x = ratio(a.v.amount()), y = ratio(b.v.amount());
                const auto want = x < y ? std::partial_ordering::less : y < x ? std::partial_ordering::greater : std::partial_ordering::equivalent;
                check(r == want, "operator<=>", "post: the values' order within one currency");
            }
            return r;
        }

        // ----- conversions

        // to_string(): the amount at least at the currency's digits, a space,
        // the code; "0" for money(); none other the decimal's text (to_string.md)
        string to_string() const {
            const string r = v.to_string();
            check(std::string(r.as_string_view()) == text_of(v), "to_string",
                  "post: the amount at least at the currency's digits, a space, the code");
            return r;
        }

        // format(l, d): for people, txt::number_format of the amount in the
        // currency's style, rounded half-even to the currency's digits;
        // money() "0" (format.md)
        string format(const txt::locale& l = {}, txt::currency_display d = txt::currency_display::symbol) const {
            const char* m = "format";
            const string r = v.format(l, d);
            if (!v.currency()) {
                check(std::string(r.as_string_view()) == "0", m, "post: money() is \"0\"");
            } else {
                txt::number_options o;
                o.style = txt::number_style::currency;
                o.currency = v.currency();
                o.display = d;
                const auto want = txt::number_format(l, o).format(v.amount().to_string());
                check(want.has_value() && r == *want, m, "post: the currency's number format of the amount");
                // a negative amount that rounds to zero keeps its minus, as ICU writes it (txt/sign_display.md,
                // automatic, number_format's default): -0.5 JPY is "-¥0"
                const money even = v.round(rounding::half_even);
                const bool minus_zero = v.negative() && even.zero();
                const auto zero = txt::number_format(l, o).format("-" + std::string(even.amount().to_string().as_string_view()));
                check(minus_zero ? zero.has_value() && r == *zero : r == even.format(l, d), m,
                      "post: rounded half-even to the currency's digits");
            }
            return r;
        }

        // format_value(out, m, spec): to_string's text (to_string.md, the
        // contract's text_of) in the field of spec: the width in bytes, the
        // text being ASCII; the fill, one code point written as UTF-8, before
        // it (right, the default), after it ('<') or both sides, the odd one
        // after ('^'); the sign, '#' and '0' change nothing (format_value.md)
        friend void format_value(txt::format_sink& out, const checked& c, const txt::format_spec& spec) noexcept {
            const char* m = "format_value";
            char none = 0;
            txt::format_sink count(&none, 0);
            format_value(count, c.v, spec);
            std::string got(count.size(), '\0');
            txt::format_sink again(got.data(), got.size());
            format_value(again, c.v, spec);
            const std::string body = text_of(c.v);
            const size_t pad = spec.width > body.size() ? spec.width - body.size() : 0;
            const char align = spec.align ? spec.align : '>';
            const size_t before = align == '>' ? pad : align == '^' ? pad / 2 : 0;
            std::string want;
            for (size_t i = 0; i < before; ++i) {
                want += utf8_of(spec.fill);
            }
            want += body;
            for (size_t i = before; i < pad; ++i) {
                want += utf8_of(spec.fill);
            }
            check(again.size() == got.size() && got == want, m,
                  "post: to_string's text in its field: the width, the fill, the alignment (right by default)");
            out.put(got);
            invariant(c.v, m);
        }

        // to_text(): to_string's text (to_text.md)
        string to_text() const {
            const string r = v.to_text();
            check(r == v.to_string(), "to_text", "post: to_string's text");
            return r;
        }

        // from_text(text): parse's value, or nullopt (from_text.md)
        static optional<money> from_text(string_view text) noexcept {
            const auto r = money::from_text(text);
            const auto p = money::parse(text);
            check(r.has_value() == p.has_value() && (!r || (*r == *p && r->amount().identical(p->amount()))), "from_text",
                  "post: parse's value, or nullopt");
            return r;
        }

        // convert(m, to, rate, r): m's amount times rate rounded by r to to's
        // digits, of to; invalid_argument for a rate not finite or not above
        // zero, or for no currency, checked first; then domain_error for
        // rounding::unnecessary on a product not exact at to's digits
        // (convert.md)
        friend checked convert(const checked& a, const txt::currency& to, const decimal& rate, rounding r = rounding::half_even) {
            const char* m = "convert";
            checked out;
            const bool rate_ok = rate.is_finite() && rate.sign() > 0;
            try {
                out.v = sgcl::math::convert(a.v, to, rate, r);
            } catch (const std::invalid_argument&) {
                check(!rate_ok || !to, m, "throw: invalid_argument for a rate not finite or not above zero, or no currency");
                reached(m, "throw: invalid_argument for a rate not finite or not above zero, or no currency");
                throw;
            } catch (const std::domain_error&) {
                check(rate_ok && bool(to) && r == rounding::unnecessary && !exact_at(ratio(a.v.amount()) * ratio(rate), int32_t(to.digits())), m,
                      "throw: domain_error for rounding::unnecessary on a product not exact at the digits");
                reached(m, "throw: domain_error for rounding::unnecessary on a product not exact at the digits");
                throw;
            }
            check(rate_ok && bool(to), m, "pre: a finite rate above zero and a currency, else the throw");
            const rational x = ratio(a.v.amount()) * ratio(rate);
            const int32_t d = int32_t(to.digits());
            check(out.v.currency() == to && out.v.amount().scale() == d, m, "post: of to, at its digits");
            check(r == rounding::unnecessary ? ratio(out.v.amount()) == x : rounded_as(x, out.v.amount(), d, r), m,
                  "post: the product rounded by r");
            invariant(out.v, m);
            return out;
        }

    private:
        template<class F>
        vector<money> allocate_as(const char* m, span<const decimal> ratios, F&& call) const {
            const int32_t d = int32_t(v.currency().digits());
            bool ratios_ok = !ratios.empty() && ratios.size() <= (size_t(1) << 20);
            rational sum;
            for (const auto& x : ratios) {
                ratios_ok = ratios_ok && x.is_finite() && x.sign() >= 0;
                if (x.is_finite()) {
                    sum = sum + ratio(x);
                }
            }
            ratios_ok = ratios_ok && sum.numerator().sign() != 0;
            vector<money> out;
            try {
                out = call();
            } catch (const std::invalid_argument&) {
                check(!ratios_ok, m, "throw: invalid_argument for 0 or more than 2^20 ratios, one negative or not finite, or all zero");
                reached(m, "throw: invalid_argument for 0 or more than 2^20 ratios, one negative or not finite, or all zero");
                throw;
            } catch (const std::domain_error&) {
                check(ratios_ok && !exact_at(ratio(v.amount()), d), m, "throw: domain_error for an amount with more digits than the currency's");
                reached(m, "throw: domain_error for an amount with more digits than the currency's");
                throw;
            }
            check(ratios_ok && exact_at(ratio(v.amount()), d), m, "pre: 1 to 2^20 ratios, finite, not negative, not all zero; an amount whole at the digits");
            check(out.size() == ratios.size(), m, "post: one part per ratio, in their order");
            // the amount in minor units M, the ratios' sum S: part i is
            // floor(|M| r_i / S) or one more; the units left over go to the
            // largest remainders |M| r_i mod S, the earlier on a tie
            const big_integer total = (ratio(v.amount()) * rational(ten_to(d), big_integer(1))).numerator();
            const rational mag(total.abs());
            vector<big_integer> base(ratios.size());
            vector<rational> rest(ratios.size());
            big_integer given;
            for (size_t i = 0; i < ratios.size(); ++i) {
                const rational share = mag * ratio(ratios[i]) / sum;
                base[i] = floor_div(share.numerator(), share.denominator());
                rest[i] = share - rational(base[i]);
                given += base[i];
            }
            const big_integer left = total.abs() - given;
            check(left.sign() >= 0 && left < big_integer(int64_t(ratios.size())), m, "post: fewer units left over than parts");
            // the order the extra units go in: the largest remainder first,
            // the earlier part on a tie (positions sorted in plain memory)
            std::vector<size_t> order(ratios.size()), rank(ratios.size());
            for (size_t i = 0; i < order.size(); ++i) {
                order[i] = i;
            }
            std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return rest[b] < rest[a] || (rest[a] == rest[b] && a < b); });
            for (size_t k = 0; k < order.size(); ++k) {
                rank[order[k]] = k;
            }
            bool ok = true;
            decimal parts_sum;
            for (size_t i = 0; i < out.size(); ++i) {
                invariant(out[i], m);
                ok = ok && out[i].currency() == v.currency() && out[i].amount().scale() == d;
                parts_sum += out[i].amount();
                const big_integer u = out[i].amount().unscaled();
                const bool sign_ok = total.sign() >= 0 ? u.sign() >= 0 : u.sign() <= 0;
                const bool plus = big_integer(int64_t(rank[i])) < left;
                ok = ok && sign_ok && u.abs() == (plus ? base[i] + 1 : base[i]);
            }
            check(ok, m, "post: each part the whole units of its share or one more, the extra units to the largest remainders, the earlier on a tie, of the currency at its digits, the sign the amount's");
            check(parts_sum == v.amount(), m, "post: the parts sum to the amount");
            invariant(v, m);
            return out;
        }

        static checked sum_as(const char* m, const money& a, const money& b, bool plus) {
            checked out;
            const bool same = a.currency() == b.currency();
            try {
                out.v = plus ? a + b : a - b;
            } catch (const std::invalid_argument& e) {
                const std::string w = e.what();
                const std::string ca(a.currency().code().as_string_view()), cb(b.currency().code().as_string_view());
                check(!same && a.currency() && b.currency(), m, "throw: invalid_argument for two currencies");
                check(w.find(ca + (plus ? " + " : " - ") + cb) != std::string::npos, m, "throw: the message names both codes");
                reached(m, "throw: invalid_argument for two currencies");
                throw;
            }
            check(same || !a.currency() || !b.currency(), m, "pre: one currency or the zero of none, else the throw");
            const txt::currency want = a.currency() ? a.currency() : b.currency();
            const rational x = plus ? ratio(a.amount()) + ratio(b.amount()) : ratio(a.amount()) - ratio(b.amount());
            check(out.v.currency() == want, m, "post: the shared currency, or the other's when one is money()");
            check(ratio(out.v.amount()) == x && out.v.amount().scale() == std::max(a.amount().scale(), b.amount().scale()), m,
                  "post: exact, its scale the larger of the two");
            invariant(out.v, m);
            return out;
        }

        checked& compound(const char* m, const checked& b, bool plus) {
            const money was = v, other = b.v;
            money want;
            bool throws = false;
            try {
                want = plus ? was + other : was - other;
            } catch (const std::invalid_argument&) {
                throws = true;
            }
            try {
                if (plus) {
                    v += b.v;
                } else {
                    v -= b.v;
                }
            } catch (const std::invalid_argument&) {
                check(throws, m, "throw: invalid_argument for two currencies, as *this + b");
                check(v.amount().identical(was.amount()) && v.currency() == was.currency(), m, "throw: *this unchanged");
                reached(m, "throw: invalid_argument for two currencies, as *this + b");
                throw;
            }
            check(!throws && v.amount().identical(want.amount()) && v.currency() == want.currency(), m, "post: *this = *this + b");
            check(&b == this || (b.v.amount().identical(other.amount()) && b.v.currency() == other.currency()), m, "post: b unchanged (itself: as *this)");
            invariant(v, m);
            return *this;
        }
    };
}
