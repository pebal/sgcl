//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/rational.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/math/parse_error.h>
#include <sgcl/math/rational.h>
#include <sgcl/txt/format.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ostream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace sgcl::inline v1::math {
    namespace detail {
        uint64_t remove_power(big_integer& n, const big_integer& f, uint64_t limit) noexcept {
            if (limit == 0) {
                return 0;
            }
            auto [q, r] = n.div_rem(f);
            if (r.sign() != 0) {
                return 0;
            }
            n = std::move(q);
            uint64_t k = 1;
            // f² while it may divide what is left (it has at least
            // 2·bits(f) - 1 bits) and the limit leaves room for one
            if (limit - 1 >= 2 && 2 * f.bit_length() - 1 <= n.bit_length()) {
                k += 2 * remove_power(n, f * f, (limit - 1) / 2);
            }
            // what f² left: at most one f more
            if (k < limit) {
                auto [q1, r1] = n.div_rem(f);
                if (r1.sign() == 0) {
                    n = std::move(q1);
                    ++k;
                }
            }
            return k;
        }
    }

    rational rational::pow(int64_t exponent) const {
        if (exponent < 0) {
            rational r = inverse();
            // -INT64_MIN does not fit; the magnitude as unsigned is split
            // into a power of 2^62 and the rest
            uint64_t m = uint64_t(0) - uint64_t(exponent);
            if (m > uint64_t(INT64_MAX)) {
                rational half = r.pow(int64_t(m / 2));
                return half * half;
            }
            return r.pow(int64_t(m));
        }
        return rational(Reduced{}, _numerator.pow(exponent), _denominator.pow(exponent));
    }

    auto rational::to_string() const -> string {
        if (_denominator == 1) {
            return _numerator.to_string();
        }
        std::string s;
        auto n = _numerator.to_string();
        auto d = _denominator.to_string();
        s.reserve(n.size() + 1 + d.size());
        s.append(n.data(), n.size());
        s += '/';
        s.append(d.data(), d.size());
        return string(s);
    }

    void rational::_reduce() noexcept {
        if (_denominator.sign() < 0) {
            _numerator = -_numerator;
            _denominator = -_denominator;
        }
        if (_numerator.sign() == 0) {
            _denominator = 1;
            return;
        }
        if (_denominator == 1) {
            return;
        }
        big_integer g = _numerator.gcd(_denominator);
        if (g != 1) {
            _numerator /= g;
            _denominator /= g;
        }
    }

    rational::rational(double value) {
        if (!std::isfinite(value)) {
            throw domain_error("sgcl::math::rational: a NaN or an infinity is no fraction");
        }
        if (value == 0) {
            _denominator = 1;
            return;
        }
        // value = m · 2^(e - 53) with m a whole number of 53 bits
        int e;
        double m = std::frexp(std::fabs(value), &e);
        auto mantissa = int64_t(std::ldexp(m, 53));
        int shift = e - 53;
        // The twos of the mantissa come off the power of two first
        int twos = std::countr_zero(uint64_t(mantissa));
        mantissa >>= twos;
        shift += twos;
        big_integer n = value < 0 ? -mantissa : mantissa;
        if (shift >= 0) {
            _numerator = n << shift;
            _denominator = 1;
        } else {
            _numerator = std::move(n);
            _denominator = big_integer(1) << -shift;
        }
    }

    string rational::to_decimal(size_t places) const {
        if (places >= string::max_size()) {   // the point and the digits would not fit
            throw length_error("sgcl::math::rational::to_decimal: more places than a string holds");
        }
        // |x|·10^places, rounded half away from zero
        big_integer scale = big_integer(10).pow(int64_t(places));
        auto [q, r] = (_numerator.abs() * scale).div_rem(_denominator);
        if (2 * r >= _denominator) {
            q += 1;
        }
        auto digits = q.to_string();
        std::string s;
        if (_numerator.sign() < 0) {
            s += '-';
        }
        if (!places) {
            s.append(digits.data(), digits.size());
            return string(s);
        }
        if (digits.size() <= places) {
            s += "0.";
            s.append(places - digits.size(), '0');
            s.append(digits.data(), digits.size());
        } else {
            s.append(digits.data(), digits.size() - places);
            s += '.';
            s.append(digits.data() + digits.size() - places, places);
        }
        return string(s);
    }

    double rational::to_double() const noexcept {
        if (_numerator.sign() == 0) {
            return 0.0;
        }
        if (_denominator == 1) {
            return _numerator.to_double();
        }
        bool negative = _numerator.sign() < 0;
        big_integer n = _numerator.abs();
        const big_integer& d = _denominator;
        auto e = int64_t(n.bit_length()) - int64_t(d.bit_length());
        // n/d < 2^e is the one case of the two lengths where E = e - 1
        // rules-lint: ok E5: every shift count is non-negative by its branch: the domain_error of a negative count cannot come
        if (e >= 0 ? n < (d << e) : (n << -e) < d) {
            --e;
        }
        auto signed_zero = [negative] {
            return negative ? -0.0 : 0.0;
        };
        auto infinity = [negative] {
            return negative ? -HUGE_VAL : HUGE_VAL;
        };
        if (e > 1023) {
            return infinity();
        }
        int64_t precision = e >= -1022 ? 53 : e + 1075;
        if (precision < 0) {
            return signed_zero();   // below half the smallest subnormal
        }
        if (precision == 0) {
            // [2^-1075, 2^-1074): the smallest subnormal, but for the tie
            // at 2^-1075 itself, which goes to the even zero
            // rules-lint: ok E5: every shift count is non-negative by its branch: the domain_error of a negative count cannot come
            bool tie = (n << 1075) == d;
            return tie ? signed_zero() : (negative ? -0x1p-1074 : 0x1p-1074);
        }
        int64_t shift = precision - 1 - e;
        big_integer q;
        big_integer r;
        big_integer divisor = d;
        if (shift >= 0) {
            // rules-lint: ok E5: every shift count is non-negative by its branch: the domain_error of a negative count cannot come
            std::tie(q, r) = (n << shift).div_rem(d);
        } else {
            // rules-lint: ok E5: every shift count is non-negative by its branch: the domain_error of a negative count cannot come
            divisor = d << -shift;
            std::tie(q, r) = n.div_rem(divisor);
        }
        // rules-lint: ok E5: every shift count is non-negative by its branch: the domain_error of a negative count cannot come
        auto c = (r << 1) <=> divisor;
        auto m = *q.to_uint64();
        if (c > 0 || (c == 0 && (m & 1))) {
            ++m;
            if (m == uint64_t(1) << precision) {
                m >>= 1;
                ++e;
                if (e > 1023) {
                    return infinity();
                }
            }
        }
        double v = std::ldexp(double(m), int(e - precision + 1));
        return negative ? -v : v;
    }

    expected<rational::Parts, parse_error> rational::_read(string_view text) noexcept {
        using Reason = parse_error::Reason;
        auto fail = [](Reason reason, size_t at) {
            return unexpected<parse_error>(parse_error(reason, at, 10));
        };
        const char* p = text.data();
        size_t size = text.size();
        if (!size) {
            return fail(Reason::empty, 0);
        }
        size_t at = 0;
        bool negative = false;
        if (p[0] == '+' || p[0] == '-') {
            negative = p[0] == '-';
            at = 1;
        }
        auto is_digit = [](char c) {
            return c >= '0' && c <= '9';
        };
        size_t whole_first = at;
        while (at < size && is_digit(p[at])) {
            ++at;
        }
        size_t whole_last = at;
        // A fraction: digits, a slash, digits
        if (at < size && p[at] == '/') {
            if (whole_first == whole_last) {
                return fail(Reason::no_digits, at);
            }
            size_t denominator_first = ++at;
            while (at < size && is_digit(p[at])) {
                ++at;
            }
            if (at < size) {
                return fail(Reason::invalid_digit, at);
            }
            if (denominator_first == size) {
                return fail(Reason::no_digits, size);
            }
            std::string numerator(p + whole_first, whole_last - whole_first);
            std::string denominator(p + denominator_first, size - denominator_first);
            auto n = big_integer::parse(numerator);
            auto d = big_integer::parse(denominator);
            if (d->sign() == 0) {
                return fail(Reason::zero_denominator, denominator_first);
            }
            return Parts{negative ? -*n : *n, *d, 0};
        }
        // A decimal: digits, a point and digits (either side may be empty,
        // not both), an exponent
        size_t fraction_first = at;
        size_t fraction_last = at;
        if (at < size && p[at] == '.') {
            fraction_first = ++at;
            while (at < size && is_digit(p[at])) {
                ++at;
            }
            fraction_last = at;
        }
        if (whole_first == whole_last && fraction_first == fraction_last) {
            return fail(at < size ? Reason::invalid_digit : Reason::no_digits, at);
        }
        int64_t exponent = 0;
        if (at < size && (p[at] == 'e' || p[at] == 'E')) {
            size_t exponent_at = ++at;
            bool exponent_negative = false;
            if (at < size && (p[at] == '+' || p[at] == '-')) {
                exponent_negative = p[at] == '-';
                ++at;
            }
            size_t digits_first = at;
            constexpr int64_t Limit = 1'000'000;
            bool past = false;
            while (at < size && is_digit(p[at])) {
                exponent = exponent * 10 + (p[at] - '0');
                if (exponent > Limit) {
                    past = true;
                    exponent = Limit + 1;   // held, so that it cannot overflow
                }
                ++at;
            }
            if (at < size) {
                return fail(Reason::invalid_digit, at);
            }
            if (digits_first == at) {
                return fail(Reason::no_digits, at);
            }
            if (past) {
                return fail(Reason::exponent_out_of_range, exponent_at);
            }
            if (exponent_negative) {
                exponent = -exponent;
            }
        }
        if (at < size) {
            return fail(Reason::invalid_digit, at);
        }
        // The digits of both sides as one whole number, over 10 to the
        // length of the fraction less the exponent; the zeros at the end of
        // the digits come off that power of ten as text, while it lasts
        std::string digits(p + whole_first, whole_last - whole_first);
        digits.append(p + fraction_first, fraction_last - fraction_first);
        int64_t scale = int64_t(fraction_last - fraction_first) - exponent;
        size_t zeros = 0;
        while (zeros < digits.size() && digits[digits.size() - 1 - zeros] == '0') {
            ++zeros;
        }
        if (zeros == digits.size()) {
            return Parts{big_integer(), big_integer(1), 0};
        }
        if (scale > 0) {
            auto drop = size_t(std::min<int64_t>(int64_t(zeros), scale));
            digits.resize(digits.size() - drop);
            scale -= int64_t(drop);
        }
        auto value = big_integer::parse(digits);
        big_integer n = negative ? -*value : *value;
        if (scale <= 0) {
            return Parts{n * big_integer(10).pow(-scale), big_integer(1), 0};
        }
        return Parts{std::move(n), big_integer(1), scale};
    }

    expected<rational, parse_error> rational::parse(string_view text) noexcept {
        return _parse(text);
    }

    expected<rational, parse_error> rational::_parse(string_view text) noexcept {
        auto parts = _read(text);
        if (!parts) {
            return unexpected<parse_error>(parts.error());
        }
        Parts& p = *parts;
        if (p.denominator != 1) {
            return rational(std::move(p.numerator), std::move(p.denominator));   // "a/b": the gcd
        }
        if (p.scale == 0 || p.numerator.sign() == 0) {
            return rational(std::move(p.numerator), Reduced{});
        }
        // n / 10^s, n not ending in a zero: a factor in common is a power of
        // 2 (n even) or of 5 (n odd), never both — a shift, or divisions by
        // squared powers of 5, instead of a gcd of the two lengths, which is
        // quadratic (a megabyte of digits took seconds)
        auto s = uint64_t(p.scale);
        bool negative = p.numerator.sign() < 0;
        big_integer n = p.numerator.abs();
        uint64_t twos = std::min<uint64_t>(n.trailing_zeros(), s);
        uint64_t fives = 0;
        if (twos) {
            n >>= twos;
        } else {
            fives = detail::remove_power(n, big_integer(5), s);
        }
        big_integer d = big_integer(5).pow(int64_t(s - fives)) << (s - twos);
        return rational(Reduced{}, negative ? -n : n, std::move(d));
    }

    void format_value(txt::format_sink& out, const rational& v, const txt::format_spec& spec) {
        string text = spec.type == 'f' || spec.precision >= 0
                          ? v.abs().to_decimal(spec.precision >= 0 ? size_t(spec.precision) : 6)
                          : v.abs().to_string();
        char head[1];
        size_t head_size = 0;
        if (v.numerator().sign() < 0) {
            head[head_size++] = '-';
        } else if (spec.sign == '+' || spec.sign == ' ') {
            head[head_size++] = spec.sign;
        }
        txt::detail::put_padded(out, {text.data(), text.size()}, spec, {head, head_size}, '>');
    }
}

namespace sgcl::inline v1::math {
    auto rational::_add(const rational& x, const rational& y, bool subtract) noexcept -> rational {
        const big_integer& a = x._numerator;
        const big_integer& b = x._denominator;
        const big_integer& d = y._denominator;
        big_integer c = subtract ? -y._numerator : y._numerator;
        if (b == 1 && d == 1) {
            return rational(a + c, Reduced{});
        }
        big_integer g = b.gcd(d);
        if (g == 1) {
            return rational(Reduced{}, a * d + c * b, b * d);
        }
        big_integer bg = b / g;
        big_integer t = a * (d / g) + c * bg;
        if (t.sign() == 0) {
            return rational();
        }
        big_integer h = t.gcd(g);
        if (h == 1) {
            return rational(Reduced{}, std::move(t), bg * d);
        }
        return rational(Reduced{}, t / h, bg * (d / h));
    }
}

namespace sgcl::inline v1::math {
    std::ostream& operator<<(std::ostream& os, const rational& v) {
        auto s = v.to_string();
        return os << std::string_view(s.data(), s.size());
    }
}
