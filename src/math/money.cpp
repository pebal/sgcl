//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/money.h
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/rounding.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/math/decimal.h>
#include <sgcl/math/money.h>
#include <sgcl/math/parse_error.h>
#include <sgcl/txt/currency.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/number.h>
#include <src/math/number_access.h>   // decimal's parse of the amount where it lies

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::math {
    namespace {
        constexpr size_t max_text = 1024;
        constexpr size_t max_parts = size_t(1) << 20;

        std::string code_of(const txt::currency& c) {
            return c ? std::string(c.code().as_string_view()) : std::string("no currency");
        }

        [[noreturn]] void mismatch(const char* op, const txt::currency& a, const txt::currency& b) {
            throw std::invalid_argument("sgcl::math::money: " + code_of(a) + " " + op + " " + code_of(b) + ": amounts of two currencies");
        }

        // The currency of a + b: the one they share, or the other's when
        // one is money(), the zero of none
        const txt::currency& common(const char* op, const money& a, const money& b) {
            if (a.currency() == b.currency() || !b.currency()) {
                return a.currency();
            }
            if (!a.currency()) {
                return b.currency();
            }
            mismatch(op, a.currency(), b.currency());
        }

        // The amount in minor units at digits, exact (std::domain_error
        // for an amount with more digits)
        big_integer units_of(const decimal& amount, int digits, const char* who) {
            decimal a = amount.rescale(int32_t(digits), rounding::down);
            if (!(a == amount)) {
                throw std::domain_error(std::string("sgcl::math::money::") + who + ": an amount with more digits than the currency's (round() first)");
            }
            return a.unscaled();
        }
    }

    money::money(const decimal& amount, const txt::currency& c)
    : _amount(amount)
    , _currency(c) {
        if (!c) {
            throw std::invalid_argument("sgcl::math::money: an amount of no currency (money() is the zero of none)");
        }
        if (!amount.is_finite()) {
            throw std::invalid_argument("sgcl::math::money: an amount that is not finite");
        }
    }

    money::money(int64_t minor_units, const txt::currency& c, std::in_place_t)
    : money(decimal(minor_units, int32_t(c.digits())), c) {
    }

    expected<money, parse_error> money::parse(string_view text) noexcept {
        return _parse(text);
    }

    expected<money, parse_error> money::_parse(string_view t) noexcept {
        using R = parse_error::Reason;
        auto fail = [](R r, size_t at) {
            return unexpected<parse_error>(parse_error(r, at, 10));
        };
        if (t.size() > max_text) {
            return fail(R::too_long, max_text);
        }
        if (t.empty()) {
            return fail(R::empty, 0);
        }
        auto letter = [](char c) {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        };
        // the two forms: "CCC amount" and "amount CCC"
        size_t amount_at, amount_end, code_at;
        if (letter(t[0])) {
            code_at = 0;
            amount_at = 4;
            amount_end = t.size();
            if (t.size() < 4 || !letter(t[1]) || !letter(t[2])) {
                return fail(R::currency, 0);
            }
            if (t[3] != ' ') {
                return fail(R::currency, 3);
            }
        } else {
            const size_t sp = t.find(' ');
            if (sp == std::string_view::npos) {
                return fail(R::currency, t.size());
            }
            amount_at = 0;
            amount_end = sp;
            code_at = sp + 1;
        }
        // the amount: -?digits(.digits)?
        size_t i = amount_at;
        if (i < amount_end && t[i] == '-') {
            ++i;
        }
        const size_t digits_at = i;
        while (i < amount_end && t[i] >= '0' && t[i] <= '9') {
            ++i;
        }
        if (i == digits_at) {
            return fail(i == amount_end ? R::no_digits : R::invalid_digit, i);
        }
        const size_t whole_end = i;
        size_t fraction = 0;   // the digits after the point: the amount's scale
        if (i < amount_end && t[i] == '.') {
            const size_t fraction_at = ++i;
            while (i < amount_end && t[i] >= '0' && t[i] <= '9') {
                ++i;
            }
            if (i == fraction_at) {
                return fail(i == amount_end ? R::no_digits : R::invalid_digit, i);
            }
            fraction = i - fraction_at;
        }
        if (i != amount_end) {
            return fail(R::invalid_digit, i);
        }
        // the code after the amount: three letters to the end
        if (code_at != 0 && (t.size() - code_at != 3 || !letter(t[code_at]) || !letter(t[code_at + 1]) || !letter(t[code_at + 2]))) {
            return fail(R::currency, code_at);
        }
        auto c = txt::detail::cldr::CurrencyAccess::parse(t.substr(code_at, 3));
        if (!c) {
            return fail(R::currency, code_at);
        }
        // What to_string writes of the value parse reads back: the amount
        // at the currency's digits where it has fewer adds a point and the
        // zeros (up to 1 + digits bytes; the zeros in front and the sign of
        // a zero go), so a value whose text as written passes the limit is
        // refused at the amount's end (DESIGN 952). Counted only when the
        // text and what may be added pass it.
        const size_t currency_digits = size_t(c->digits());
        const size_t added = fraction >= currency_digits ? 0 : fraction ? currency_digits - fraction : currency_digits + 1;
        if (t.size() + added > max_text) {
            size_t first = digits_at;   // the first digit written of the whole part
            while (first + 1 < whole_end && t[first] == '0') {
                ++first;
            }
            bool nonzero = t[first] != '0';
            for (size_t k = whole_end + 1; !nonzero && k < amount_end; ++k) {
                nonzero = t[k] != '0';
            }
            const size_t scale = fraction > currency_digits ? fraction : currency_digits;
            const size_t written = size_t(nonzero && digits_at > amount_at) + (whole_end - first) + (scale ? 1 + scale : 0) + 4;
            if (written > max_text) {
                return fail(R::too_long_written, amount_end);
            }
        }
        auto a = detail::DecimalAccess::parse(t.substr(amount_at, amount_end - amount_at));
        if (!a) {
            return fail(R::invalid_digit, amount_at + a.error().offset());
        }
        money m;
        m._amount = std::move(*a);
        m._currency = *c;
        return m;
    }

    optional<money> money::from_text(string_view text) noexcept {
        auto m = parse(text);
        if (!m) {
            return nullopt;
        }
        return std::move(*m);
    }

    int64_t money::minor_units() const {
        auto u = units_of(_amount, _currency.digits(), "minor_units");
        auto v = u.to_int64();
        if (!v) {
            throw std::domain_error("sgcl::math::money::minor_units: more minor units than int64_t holds");
        }
        return *v;
    }

    money money::round(rounding r) const {
        money m;
        m._amount = _currency ? _amount.rescale(int32_t(_currency.digits()), r) : _amount;
        m._currency = _currency;
        return m;
    }

    money money::round_cash(rounding r) const {
        if (!_currency) {
            return *this;
        }
        const int digits = _currency.cash_digits();
        const int step = _currency.cash_increment();
        money m;
        m._currency = _currency;
        if (step <= 1) {
            m._amount = _amount.rescale(int32_t(digits), r);
        } else {
            // a whole number of steps of step × 10^-digits
            const decimal unit(step, int32_t(digits));
            m._amount = _amount.div(unit, 0, r) * unit;
        }
        return m;
    }

    vector<money> money::allocate(std::initializer_list<decimal> ratios) const {
        return allocate(span<const decimal>(ratios.begin(), ratios.size()));
    }

    vector<money> money::allocate(span<const decimal> ratios) const {
        const size_t n = ratios.size();
        if (n == 0 || n > max_parts) {
            throw std::invalid_argument("sgcl::math::money::allocate: from 1 to 2^20 ratios");
        }
        decimal sum;
        for (const auto& r : ratios) {
            if (!r.is_finite() || r.sign() < 0) {
                throw std::invalid_argument("sgcl::math::money::allocate: a ratio that is negative or not finite");
            }
            sum += r;
        }
        if (sum.sign() == 0) {
            throw std::invalid_argument("sgcl::math::money::allocate: ratios that are all zero");
        }
        const int digits = _currency.digits();
        big_integer total = units_of(_amount, digits, "allocate");
        const bool negative = total.sign() < 0;
        if (negative) {
            total = -total;
        }
        // part i: total·r_i / sum cut towards zero; its remainder
        // total·r_i mod sum ranks it for the units left over
        vector<big_integer> units(n);
        vector<decimal> remainders(n);
        big_integer given;
        const decimal whole(total);
        for (size_t i = 0; i < n; ++i) {
            const decimal share = whole * ratios[i];
            const decimal q = share.div(sum, 0, rounding::down);
            remainders[i] = share - q * sum;
            units[i] = q.unscaled();
            given += units[i];
        }
        const auto left = (total - given).to_int64();   // fewer than n
        std::vector<uint32_t> order(n);
        for (size_t i = 0; i < n; ++i) {
            order[i] = uint32_t(i);
        }
        std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
            return remainders[a] > remainders[b];
        });
        for (int64_t k = 0; k < left.value_or(0) && size_t(k) < n; ++k) {
            units[order[size_t(k)]] += 1;
        }
        vector<money> out;
        out.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            money m;
            m._amount = decimal(negative ? -units[i] : units[i], int32_t(digits));
            m._currency = _currency;
            out.push_back(std::move(m));
        }
        return out;
    }

    vector<money> money::split(size_t parts) const {
        if (parts == 0 || parts > max_parts) {
            throw std::invalid_argument("sgcl::math::money::split: from 1 to 2^20 parts");
        }
        const int digits = _currency.digits();
        big_integer total = units_of(_amount, digits, "split");
        const bool negative = total.sign() < 0;
        if (negative) {
            total = -total;
        }
        const big_integer count{int64_t(parts)};
        const big_integer each = total / count;
        const int64_t left = (total % count).to_int64().value_or(0);
        vector<money> out;
        out.reserve(parts);
        for (size_t i = 0; i < parts; ++i) {
            big_integer u = int64_t(i) < left ? each + 1 : each;
            money m;
            m._amount = decimal(negative ? -u : u, int32_t(digits));
            m._currency = _currency;
            out.push_back(std::move(m));
        }
        return out;
    }

    money operator+(const money& a, const money& b) {
        money m;
        m._currency = common("+", a, b);
        m._amount = a._amount + b._amount;
        return m;
    }

    money operator-(const money& a, const money& b) {
        money m;
        m._currency = common("-", a, b);
        m._amount = a._amount - b._amount;
        return m;
    }

    money operator*(const money& a, const decimal& b) {
        if (!b.is_finite()) {
            throw std::invalid_argument("sgcl::math::money: a factor that is not finite");
        }
        money m;
        m._currency = a._currency;
        m._amount = a._amount * b;
        return m;
    }

    money money::div(const decimal& by, rounding r) const {
        if (!by.is_finite()) {
            throw std::invalid_argument("sgcl::math::money::div: a divisor that is not finite");
        }
        money m;
        m._currency = _currency;
        m._amount = _amount.div(by, int32_t(_currency ? _currency.digits() : 0), r);
        return m;
    }

    string money::to_string() const {
        if (!_currency) {
            return _amount.to_string();
        }
        const int32_t digits = int32_t(_currency.digits());
        const decimal shown = _amount.scale() < digits ? _amount.rescale(digits) : _amount;
        std::string s(shown.to_string().as_string_view());
        s += ' ';
        s += _currency.code().as_string_view();
        return string(s);
    }

    string money::format(const txt::locale& l, txt::currency_display d) const {
        txt::number_options o;
        if (_currency) {
            o.style = txt::number_style::currency;
            o.currency = _currency;
            o.display = d;
        }
        auto s = txt::number_format(l, o).format(_amount.to_string());
        return s ? *s : to_string();
    }

    // The arguments are checked before the product is rounded, so that a
    // program's error is the invalid_argument the page names and never the
    // rounding's domain_error of rounding::unnecessary
    money convert(const money& m, const txt::currency& to, const decimal& rate, rounding r) {
        if (!rate.is_finite() || rate.sign() <= 0) {
            throw std::invalid_argument("sgcl::math::convert: a rate that is not finite and above zero");
        }
        if (!to) {
            throw std::invalid_argument("sgcl::math::convert: into no currency (money() is the zero of none)");
        }
        return money((m.amount() * rate).rescale(int32_t(to.digits()), r), to);
    }

    // to_string's text written where it goes: the digits of the unscaled
    // part (on the stack up to 38 of them), the zeros the rescale to the
    // currency's digits would add after them, the point, the code
    void format_value(txt::format_sink& out, const money& m, const txt::format_spec& spec) noexcept {
        const decimal& a = m._amount;
        char room[40];
        std::string big;   // plain: the digits of an amount past 128 bits, freed at the return
        const std::string_view digits = detail::decimal_text(a.unscaled(), room, big);
        const bool zero = a.sign() == 0;
        // the amount at least at the currency's digits, as to_string writes
        // it: a rescale up adds zeros after the digits (none to a zero)
        int64_t scale = a.scale();
        size_t zeros = 0;
        if (m._currency && scale < m._currency.digits()) {
            zeros = zero ? 0 : size_t(int64_t(m._currency.digits()) - scale);
            scale = m._currency.digits();
        }
        // the digits written, those of the unscaled part and the zeros
        // after them; decimal's to_string's three shapes
        const size_t n = digits.size() + zeros;
        const size_t places = scale > 0 ? size_t(scale) : 0;
        const size_t body = scale <= 0 ? n + (zero ? 0 : size_t(-scale)) : places >= n ? places + 2 : n + 1;
        const size_t length = size_t(a.sign() < 0) + body + (m._currency ? 4 : 0);
        // the digits from..to of the written ones
        auto run = [&](size_t from, size_t to) {
            if (from < digits.size()) {
                out.put(digits.substr(from, to - from));
            }
            if (to > digits.size()) {
                out.fill('0', to - std::max(from, digits.size()));
            }
        };
        const size_t pad = spec.width > length ? spec.width - length : 0;
        const char how = spec.align ? spec.align : '>';
        const size_t before = how == '>' ? pad : how == '^' ? pad / 2 : 0;
        txt::detail::pad_with(out, spec.fill, before);
        if (a.sign() < 0) {
            out.put('-');
        }
        if (scale <= 0) {
            run(0, n);
            if (!zero) {
                out.fill('0', size_t(-scale));
            }
        } else if (places >= n) {
            out.put("0.", 2);
            out.fill('0', places - n);
            run(0, n);
        } else {
            run(0, n - places);
            out.put('.');
            run(n - places, n);
        }
        if (m._currency) {
            char code[3];
            const size_t c = txt::detail::cldr::CurrencyAccess::text(m._currency, code);
            out.put(' ');
            out.put(code, c);
        }
        txt::detail::pad_with(out, spec.fill, pad - before);
    }
}
