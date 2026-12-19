//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/decimal.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/rounding.h>
#include <sgcl/core/string.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/math/detail/limb.h>
#include <sgcl/math/detail/nat.h>
#include <sgcl/math/parse_error.h>
#include <sgcl/math/rational.h>
#include <sgcl/txt/format.h>

#include <sgcl/math/decimal.h>
#include <charconv>
#include <src/math/detail/div.h>
#include <src/math/number_access.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::math {
    namespace detail {
        big_integer pow10(int64_t k) noexcept {
            if (k <= 18) {
                return Pow10[k];
            }
            if (k <= 38) {
                return big_integer(Pow10Wide[size_t(k)]);
            }
            return big_integer(5).pow(k) << k;
        }

        // floor((bits - 1)·p/q) + 1 with p/q = 1936274/6432163, a fraction
        // just below log10(2) (10^1936274 <= 2^6432163), in whole numbers:
        // never above the digits of 2^(bits - 1), so never above the count of
        // a magnitude of `bits` bits (DESIGN 1574; the theorem
        // estimate_le_ndigits of tests/proof_lean/Sgcl/Decimal/Estimate.lean)
        size_t decimal_digit_estimate(uint64_t bits) noexcept {
            return size_t((unsigned __int128)(bits - 1) * 1936274u / 6432163u) + 1;
        }

        size_t decimal_digits(const big_integer& u) noexcept {
            if (auto v = u.to_int64()) {
                return size_t(decimal_digits(*v < 0 ? uint64_t(0) - uint64_t(*v) : uint64_t(*v)));
            }
            if (Wide m; magnitude_wide(u, m)) {
                return size_t(decimal_digits_wide(m));
            }
            // never above the count; below 2·10^14 bits the count is this,
            // one or two more (p/q lies 3.2·10^-15 below log10(2))
            size_t d = decimal_digit_estimate(u.bit_length());
            big_integer a = u.abs();
            big_integer p = pow10(int64_t(d));
            while (a >= p) {
                ++d;
                p *= 10;
            }
            return d;
        }

        big_integer round_div(const big_integer& n, const big_integer& d, rounding mode, bool sticky) {
            auto sn = n.to_int64();
            auto sd = d.to_int64();
            if (sn && sd) {
                __int128 a = *sn;
                __int128 b = *sd;
                __int128 q = a / b;
                __int128 r = a % b;
                bool negative = (a < 0) != (b < 0);
                auto ar = (unsigned __int128)(r < 0 ? -r : r);
                auto ab = (unsigned __int128)(b < 0 ? -b : b);
                int cmp = 2 * ar < ab ? -1 : 2 * ar == ab ? 0 : 1;
                if (sticky && cmp == 0) {
                    cmp = 1;
                }
                if (round_away(mode, negative, q & 1, cmp, ar != 0 || sticky)) {
                    q += negative ? -1 : 1;
                }
                return big_integer(q);
            }
            auto [q, r] = n.div_rem(d);
            bool negative = (n.sign() < 0) != (d.sign() < 0);
            auto c = (r.abs() << 1) <=> d.abs();
            int cmp = c < 0 ? -1 : c == 0 ? 0 : 1;
            if (sticky && cmp == 0) {
                cmp = 1;
            }
            if (round_away(mode, negative, q.bit(0), cmp, r.sign() != 0 || sticky)) {
                q += negative ? -1 : 1;
            }
            return q;
        }

        big_integer round_div_pow10(const big_integer& n, const big_integer& d, int64_t k, rounding mode) {
            if (k > 18 && int64_t(decimal_digits(n)) + 1 < int64_t(decimal_digits(d)) + k) {
                bool negative = (n.sign() < 0) != (d.sign() < 0);
                bool inexact = n.sign() != 0;
                return round_away(mode, negative, false, -1, inexact) ? big_integer(negative ? -1 : 1) : big_integer();
            }
            if (k == 0) {
                return round_div(n, d, mode);
            }
            return round_div(n, times_pow10(d, k), mode);
        }

        void strip_zeros(big_integer& q, int64_t& scale, int64_t lowest) noexcept {
            if (q.sign() == 0) {
                return;
            }
            if (auto v = q.to_int64()) {
                int64_t m = *v;
                while (scale > lowest && m % 10 == 0) {
                    m /= 10;
                    --scale;
                }
                q = m;
                return;
            }
            if (scale <= lowest) {
                return;
            }
            uint64_t most = std::min<uint64_t>(q.trailing_zeros(), uint64_t(scale - lowest));
            if (!most) {
                return;
            }
            bool negative = q.sign() < 0;
            big_integer m = q.abs();
            uint64_t k = remove_power(m, big_integer(10), most);
            q = negative ? -m : m;
            scale -= int64_t(k);
        }
    }

    decimal decimal::_add(const decimal& a, const decimal& b, bool subtract) noexcept {
        if (a._kind | b._kind) {
            if (a._kind == NaN || b._kind == NaN) {
                return nan();
            }
            Kind bk = b._kind;
            if (subtract && bk != Finite) {
                bk = bk == PositiveInfinity ? NegativeInfinity : PositiveInfinity;
            }
            if (a._kind != Finite && bk != Finite) {
                return a._kind == bk ? decimal(bk) : nan();
            }
            return decimal(a._kind != Finite ? a._kind : bk);
        }
        // The one at the smaller scale brought to the larger
        const decimal* x = &a;
        const decimal* y = &b;
        bool negate_x = false;
        bool negate_y = subtract;
        if (a._scale > b._scale) {
            std::swap(x, y);
            std::swap(negate_x, negate_y);
        }
        int64_t k = int64_t(y->_scale) - x->_scale;
        if (k <= 18) {
            auto xs = x->_unscaled.to_int64();
            auto ys = y->_unscaled.to_int64();
            if (xs && ys) {
                // |x| < 2^63, 10^18 < 2^60: the sum stays within 2^124
                __int128 xv = __int128(*xs) * detail::Pow10[k];
                __int128 yv = *ys;
                return decimal(big_integer(negate_x ? yv - xv : negate_y ? xv - yv : xv + yv), y->_scale);
            }
        }
        big_integer xv = detail::times_pow10(x->_unscaled, k);
        if (negate_x) {
            return decimal(y->_unscaled - xv, y->_scale);
        }
        if (negate_y) {
            return decimal(xv - y->_unscaled, y->_scale);
        }
        return decimal(xv + y->_unscaled, y->_scale);
    }

    decimal decimal::_special_mul(const decimal& a, const decimal& b) noexcept {
        if (a._kind == NaN || b._kind == NaN) {
            return nan();
        }
        // An infinity by zero has no value; by anything else the signs decide
        int sa = a.sign();
        int sb = b.sign();
        if (!sa || !sb) {
            return nan();
        }
        return decimal(sa == sb ? PositiveInfinity : NegativeInfinity);
    }

    int decimal::_compare(const decimal& a, const decimal& b) noexcept {
        int ra = a._rank();
        int rb = b._rank();
        if (ra != rb) {
            return ra < rb ? -1 : 1;
        }
        if (ra != 1) {
            return 0;
        }
        int sa = a._unscaled.sign();
        int sb = b._unscaled.sign();
        if (sa != sb) {
            return sa < sb ? -1 : 1;
        }
        if (!sa) {
            return 0;
        }
        if (a._scale == b._scale) {
            return _order(a._unscaled <=> b._unscaled);
        }
        int64_t k = int64_t(a._scale) - b._scale;   // a's scale above b's: b brought up by k
        if (k >= -18 && k <= 18) {
            auto as = a._unscaled.to_int64();
            auto bs = b._unscaled.to_int64();
            if (as && bs) {
                __int128 x = k < 0 ? __int128(*as) * detail::Pow10[-k] : __int128(*as);
                __int128 y = k > 0 ? __int128(*bs) * detail::Pow10[k] : __int128(*bs);
                return x < y ? -1 : x > y ? 1 : 0;
            }
        }
        double ea = double(a._unscaled.bit_length()) * 0.30102999566398120 - double(a._scale);
        double eb = double(b._unscaled.bit_length()) * 0.30102999566398120 - double(b._scale);
        if (ea - eb > 2) {
            return sa;
        }
        if (eb - ea > 2) {
            return -sa;
        }
        if (k > 0) {
            return _order(a._unscaled <=> detail::times_pow10(b._unscaled, k));
        }
        return _order(detail::times_pow10(a._unscaled, -k) <=> b._unscaled);
    }

    size_t decimal::_hash() const noexcept {
        if (_kind != Finite) {
            return size_t(0x9e3779b97f4a7c15ull * (uint64_t(_kind) + 1));
        }
        constexpr uint64_t P = (uint64_t(1) << 61) - 1;
        auto mul = [](uint64_t x, uint64_t y) noexcept {
            unsigned __int128 p = (unsigned __int128)x * y;
            uint64_t r = uint64_t(p & P) + uint64_t(p >> 61);
            return r >= P ? r - P : r;
        };
        size_t n;
        detail::Limb room;
        const detail::Limb* p = detail::BigIntAccess::magnitude(_unscaled, room, n);
        uint64_t h = n == 1 && p[0] < P ? p[0] : detail::mod_1(p, n, detail::Divisor(P));
        if (h && _scale) {
            // 10^-scale: the inverse of 10 is 10^(P - 2)
            constexpr uint64_t Inverse10 = 2075258708292324556ull;   // 10 · this ≡ 1 (mod P)
            uint64_t base = _scale > 0 ? Inverse10 : 10;
            uint64_t e = _scale > 0 ? uint64_t(_scale) : uint64_t(-int64_t(_scale));
            uint64_t f = 1;
            while (e) {
                if (e & 1) {
                    f = mul(f, base);
                }
                base = mul(base, base);
                e >>= 1;
            }
            h = mul(h, f);
        }
        if (_unscaled.sign() < 0 && h) {
            h = P - h;
        }
        h ^= h >> 32;
        h *= 0xd6e8feb86659fd93ull;
        h ^= h >> 32;
        return size_t(h);
    }

    decimal::decimal(double value) noexcept
    : _scale(0)
    , _kind(Finite) {
        if (std::isnan(value)) {
            _kind = NaN;
            return;
        }
        if (std::isinf(value)) {
            _kind = value > 0 ? PositiveInfinity : NegativeInfinity;
            return;
        }
        if (value == 0) {
            return;
        }
        // value = m · 2^e with m odd: m · 5^-e at scale -e for a negative
        // e, as 2^-k = 5^k / 10^k
        int e;
        double f = std::frexp(std::fabs(value), &e);
        auto m = uint64_t(std::ldexp(f, 53));
        e -= 53;
        int twos = std::countr_zero(m);
        m >>= twos;
        e += twos;
        big_integer u = value < 0 ? -big_integer(m) : big_integer(m);
        if (e >= 0) {
            _unscaled = u << e;
        } else {
            _unscaled = u * big_integer(5).pow(-e);
            _scale = -e;
        }
    }

    decimal::decimal(const rational& value, int32_t scale, rounding mode)
    : _scale(scale)
    , _kind(Finite) {
        if (scale >= 0) {
            _unscaled = detail::round_div(detail::times_pow10(value.numerator(), scale), value.denominator(), mode);
        } else {
            _unscaled = detail::round_div_pow10(value.numerator(), value.denominator(), -int64_t(scale), mode);
        }
    }

    decimal decimal::shortest(double value) noexcept {
        if (!std::isfinite(value)) {
            return decimal(value);
        }
        if (value == 0) {
            return decimal();
        }
        // The shortest digits that read back, d.ddde±x
        char buf[64];
        auto res = std::to_chars(buf, buf + sizeof buf, value, std::chars_format::scientific);
        const char* p = buf;
        bool negative = *p == '-';
        p += negative;
        uint64_t m = 0;
        int fraction = 0;
        bool after_point = false;
        for (; *p != 'e'; ++p) {
            if (*p == '.') {
                after_point = true;
                continue;
            }
            m = m * 10 + uint64_t(*p - '0');
            fraction += after_point;
        }
        int exponent = 0;
        std::from_chars(p + 1 + (p[1] == '+'), res.ptr, exponent);
        int64_t scale = int64_t(fraction) - exponent;
        big_integer u = negative ? -big_integer(m) : big_integer(m);
        if (scale < 0) {
            return decimal(detail::times_pow10(u, -scale), 0);
        }
        // to_chars gives no zero at the end of the digits, so this is the
        // smallest scale already
        return decimal(std::move(u), int32_t(scale));
    }

    expected<decimal, parse_error> decimal::parse(string_view text) noexcept {
        return _parse(text);
    }

    expected<decimal, parse_error> decimal::_parse(string_view text) noexcept {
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
        // NaN, Inf, Infinity in any case; NaN without a sign
        auto word = [&](const char* w) {
            size_t n = std::char_traits<char>::length(w);
            if (size - at != n) {
                return false;
            }
            for (size_t i = 0; i < n; ++i) {
                if ((p[at + i] | 0x20) != w[i]) {
                    return false;
                }
            }
            return true;
        };
        if (at < size && (p[at] | 0x20) >= 'a' && (p[at] | 0x20) <= 'z') {
            if (at == 0 && word("nan")) {
                return nan();
            }
            if (word("inf") || word("infinity")) {
                return decimal(negative ? NegativeInfinity : PositiveInfinity);
            }
            return fail(Reason::invalid_digit, at);
        }
        auto is_digit = [](char c) {
            return c >= '0' && c <= '9';
        };
        size_t whole_first = at;
        while (at < size && is_digit(p[at])) {
            ++at;
        }
        size_t whole_last = at;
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
        size_t exponent_offset = whole_first;
        if (at < size && (p[at] == 'e' || p[at] == 'E')) {
            size_t exponent_at = ++at;
            bool exponent_negative = false;
            if (at < size && (p[at] == '+' || p[at] == '-')) {
                exponent_negative = p[at] == '-';
                ++at;
            }
            size_t digits_first = at;
            while (at < size && is_digit(p[at])) {
                // held far past any length of text, so that it cannot overflow
                exponent = std::min<int64_t>(exponent * 10 + (p[at] - '0'), int64_t(1) << 50);
                ++at;
            }
            if (at < size) {
                return fail(Reason::invalid_digit, at);
            }
            if (digits_first == at) {
                return fail(Reason::no_digits, at);
            }
            if (exponent_negative) {
                exponent = -exponent;
            }
            exponent_offset = exponent_at;
        }
        if (at < size) {
            return fail(Reason::invalid_digit, at);
        }
        // The exponent of the value in scientific form, the place of its
        // first digit, is held to a million either way: what to_scientific
        // writes reads back, and no text asks for more digits than its own
        // length and a million when the value meets another
        int64_t scale = int64_t(fraction_last - fraction_first) - exponent;
        size_t first = whole_first;
        while (first < fraction_last && (p[first] == '0' || p[first] == '.')) {
            ++first;
        }
        int64_t significant = 1;
        if (first < fraction_last) {
            significant = int64_t(fraction_last - first) - (first < whole_last && fraction_first > whole_last);
        }
        int64_t place = significant - 1 - scale;
        if (place > 1'000'000 || place < -1'000'000 || scale > INT32_MAX || scale < INT32_MIN) {
            return fail(Reason::exponent_out_of_range, exponent_offset);
        }
        // The digits of both sides as one whole number: on the processor's
        // own while they fit, else through big_integer's reading
        size_t whole = whole_last - whole_first;
        size_t fraction = fraction_last - fraction_first;
        if (whole + fraction <= 18) {
            int64_t m = 0;
            for (size_t i = whole_first; i < whole_last; ++i) {
                m = m * 10 + (p[i] - '0');
            }
            for (size_t i = fraction_first; i < fraction_last; ++i) {
                m = m * 10 + (p[i] - '0');
            }
            return decimal(negative ? -m : m, int32_t(scale));
        }
        if (whole + fraction <= 38) {
            detail::Wide m = 0;
            for (size_t i = whole_first; i < whole_last; ++i) {
                m = m * 10 + unsigned(p[i] - '0');
            }
            for (size_t i = fraction_first; i < fraction_last; ++i) {
                m = m * 10 + unsigned(p[i] - '0');
            }
            auto v = __int128(m);
            return decimal(big_integer(negative ? -v : v), int32_t(scale));
        }
        std::string digits(p + whole_first, whole);
        digits.append(p + fraction_first, fraction);
        auto value = big_integer::parse(digits);
        return decimal(negative ? -*value : *value, int32_t(scale));
    }

    decimal decimal::div(const decimal& by, int32_t scale, rounding mode) const {
        if (_kind == NaN || by._kind == NaN) {
            return nan();
        }
        if (by._kind == Finite && by._unscaled.sign() == 0) {
            throw domain_error("sgcl::math::decimal::div: division by zero");
        }
        if (_kind != Finite) {
            if (by._kind != Finite) {
                return nan();
            }
            return decimal((sign() < 0) != (by.sign() < 0) ? NegativeInfinity : PositiveInfinity);
        }
        if (by._kind != Finite) {
            return decimal(big_integer(), scale);
        }
        // (a·10^-sa) / (b·10^-sb) at scale s: a·10^(s - sa + sb) / b
        int64_t e = int64_t(scale) - _scale + by._scale;
        if (e >= 0) {
            return decimal(detail::round_div(detail::times_pow10(_unscaled, e), by._unscaled, mode), scale);
        }
        return decimal(detail::round_div_pow10(_unscaled, by._unscaled, -e, mode), scale);
    }

    decimal decimal::div_precision(const decimal& by, int32_t digits, rounding mode) const {
        if (digits < 1) {
            throw domain_error("sgcl::math::decimal::div_precision: fewer than one digit");
        }
        if (_kind == NaN || by._kind == NaN) {
            return nan();
        }
        if (by._kind == Finite && by._unscaled.sign() == 0) {
            throw domain_error("sgcl::math::decimal::div_precision: division by zero");
        }
        if (_kind != Finite) {
            if (by._kind != Finite) {
                return nan();
            }
            return decimal((sign() < 0) != (by.sign() < 0) ? NegativeInfinity : PositiveInfinity);
        }
        if (by._kind != Finite) {
            return decimal();
        }
        int64_t ideal = int64_t(_scale) - by._scale;
        if (_unscaled.sign() == 0) {
            return decimal(big_integer(), detail::checked_scale(ideal));
        }
        if (detail::Wide a, b; digits <= 37 && detail::magnitude_wide(_unscaled, a) && detail::magnitude_wide(by._unscaled, b)) {
            return _div_precision_wide(a, b, (sign() < 0) != (by.sign() < 0), int64_t(_scale), int64_t(by._scale),
                                       digits, mode);
        }
        // The quotient's first digit is at 10^adj, adj the difference of
        // the operands' or one less; the quotient is computed cut to one
        // digit more than asked when it is the difference, so exactly
        // `digits` or digits + 1, and rounded once from that and the
        // remainder
        auto adjusted = [](const decimal& x) {
            return int64_t(x.precision()) - 1 - x._scale;
        };
        int64_t adj = adjusted(*this) - adjusted(by);
        int64_t t = int64_t(digits) - adj;   // the scale of digits + 1 when the quotient's top is at adj
        int64_t e = t - _scale + by._scale;
        big_integer n = e >= 0 ? detail::times_pow10(_unscaled, e) : _unscaled;
        big_integer d = e >= 0 ? by._unscaled : detail::times_pow10(by._unscaled, -e);
        auto [q, r] = n.div_rem(d);
        bool negative = q.sign() < 0 || (q.sign() == 0 && (n.sign() < 0) != (d.sign() < 0));
        int cmp;
        bool inexact;
        if (detail::decimal_digits(q) > size_t(digits)) {
            // one digit over: it goes, and the remainder makes it sticky
            auto [q10, last] = q.div_rem(10);
            int64_t l = *last.abs().to_int64();
            cmp = l < 5 ? -1 : l > 5 ? 1 : r.sign() != 0 ? 1 : 0;
            inexact = l != 0 || r.sign() != 0;
            q = q10;
            --t;
        } else {
            auto c = (r.abs() << 1) <=> d.abs();
            cmp = c < 0 ? -1 : c == 0 ? 0 : 1;
            inexact = r.sign() != 0;
        }
        if (detail::round_away(mode, negative, q.bit(0), cmp, inexact)) {
            q += negative ? -1 : 1;
            if (detail::decimal_digits(q) > size_t(digits)) {
                q = q / 10;   // 10^digits: a zero at the end, exactly
                --t;
            }
        }
        if (!inexact) {
            detail::strip_zeros(q, t, ideal);
        }
        return decimal(std::move(q), detail::checked_scale(t));
    }

    decimal decimal::_div_precision_wide(detail::Wide a, detail::Wide b, bool negative, int64_t sa, int64_t sb,
                                                int32_t digits, rounding mode) {
        using detail::Limb;
        using detail::Wide;
        int da = detail::decimal_digits_wide(a);
        int db = detail::decimal_digits_wide(b);
        // the scale of digits + 1 when the quotient's top digit is at the
        // difference of the operands' and the power that brings to it
        int64_t t = int64_t(digits) - ((da - 1 - sa) - (db - 1 - sb));
        int64_t e = int64_t(digits) - da + db;
        Limb n[8] = {Limb(a), Limb(a >> 64)};
        Limb d[8] = {Limb(b), Limb(b >> 64)};
        size_t nn = 2;
        size_t dn = 2;
        auto scale_up = [](Limb* x, size_t& xn, int64_t k) {
            for (; k > 0; k -= 19) {
                x[xn] = detail::mul_1(x, x, xn, Limb(detail::Pow10Wide[size_t(std::min<int64_t>(k, 19))]));
                ++xn;
            }
            xn = detail::normalized(x, xn);
        };
        if (e >= 0) {
            scale_up(n, nn, e);
            dn = detail::normalized(d, dn);
        } else {
            scale_up(d, dn, -e);
            nn = detail::normalized(n, nn);
        }
        Limb q[8] = {};
        Limb r[8] = {};
        if (detail::compare(n, nn, d, dn) < 0) {
            sgcl::detail::copy_bytes(r, n, nn * sizeof(Limb));
        } else if (dn == 1) {
            r[0] = detail::div_1(q, n, nn, detail::Divisor(d[0]));
        } else {
            detail::div_knuth(q, r, n, nn, d, dn);
        }
        Wide quotient = (Wide(q[1]) << 64) | q[0];
        bool rest = detail::normalized(r, dn) != 0;
        int cmp;
        bool inexact;
        if (detail::decimal_digits_wide(quotient) > digits) {
            // one digit over: it goes, and the remainder makes it sticky
            Limb qq[2] = {Limb(quotient), Limb(quotient >> 64)};
            Limb last = detail::div_1(qq, qq, 2, detail::Divisor(10));
            quotient = (Wide(qq[1]) << 64) | qq[0];
            cmp = last < 5 ? -1 : last > 5 ? 1 : rest ? 1 : 0;
            inexact = last != 0 || rest;
            --t;
        } else {
            // 2r against d
            Limb twice[9] = {};
            twice[dn] = detail::shift_left(twice, r, dn, 1);
            int c = detail::compare(twice, detail::normalized(twice, dn + 1), d, dn);
            cmp = c < 0 ? -1 : c == 0 ? 0 : 1;
            inexact = rest;
        }
        if (detail::round_away(mode, negative, quotient & 1, cmp, inexact)) {
            ++quotient;
            if (quotient == detail::Pow10Wide[size_t(digits)]) {
                quotient = detail::Pow10Wide[size_t(digits) - 1];   // a zero at the end, exactly
                --t;
            }
        }
        if (!inexact) {
            int64_t ideal = sa - sb;
            while (t > ideal && (quotient >> 64)) {
                Limb qq[2] = {Limb(quotient), Limb(quotient >> 64)};
                Limb last = detail::div_1(qq, qq, 2, detail::Divisor(10));
                if (last) {
                    break;
                }
                quotient = (Wide(qq[1]) << 64) | qq[0];
                --t;
            }
            if (!(quotient >> 64)) {
                auto m = uint64_t(quotient);
                while (t > ideal && m % 10 == 0 && m) {
                    m /= 10;
                    --t;
                }
                quotient = m;
            }
        }
        auto v = __int128(quotient);
        return decimal(big_integer(negative ? -v : v), detail::checked_scale(t));
    }

    pair<decimal, decimal> decimal::div_rem(const decimal& by) const {
        if (_kind == NaN || by._kind == NaN) {
            return {nan(), nan()};
        }
        if (by._kind == Finite && by._unscaled.sign() == 0) {
            throw domain_error("sgcl::math::decimal: division by zero");
        }
        if (_kind != Finite) {
            return {nan(), nan()};
        }
        if (by._kind != Finite) {
            return {decimal(), *this};
        }
        // Both at the larger scale: the whole quotient and the remainder
        // of the unscaled parts, the remainder at that scale
        int32_t s = std::max(_scale, by._scale);
        big_integer a = detail::times_pow10(_unscaled, int64_t(s) - _scale);
        big_integer b = detail::times_pow10(by._unscaled, int64_t(s) - by._scale);
        auto [q, r] = a.div_rem(b);
        return {decimal(std::move(q)), decimal(std::move(r), s)};
    }

    decimal decimal::rescale(int32_t scale, rounding mode) const {
        if (_kind != Finite || scale == _scale) {
            return *this;
        }
        if (scale > _scale) {
            return decimal(detail::times_pow10(_unscaled, int64_t(scale) - _scale), scale);
        }
        return decimal(detail::round_div_pow10(_unscaled, 1, int64_t(_scale) - scale, mode), scale);
    }

    decimal decimal::round_precision(int32_t digits, rounding mode) const {
        if (digits < 1) {
            throw domain_error("sgcl::math::decimal::round_precision: fewer than one digit");
        }
        if (_kind != Finite) {
            return *this;
        }
        auto p = int64_t(precision());
        if (p <= digits) {
            return *this;
        }
        int64_t drop = p - digits;
        int64_t t = int64_t(_scale) - drop;
        big_integer q = detail::round_div(_unscaled, detail::pow10(drop), mode);
        if (detail::decimal_digits(q) > size_t(digits)) {
            q = q / 10;
            --t;
        }
        return decimal(std::move(q), detail::checked_scale(t));
    }

    decimal decimal::trim_scale() const noexcept {
        if (_kind != Finite) {
            return *this;
        }
        if (_unscaled.sign() == 0) {
            return decimal();
        }
        if (_scale < 0) {
            return decimal(detail::times_pow10(_unscaled, -int64_t(_scale)), 0);
        }
        big_integer q = _unscaled;
        int64_t t = _scale;
        detail::strip_zeros(q, t, 0);
        return decimal(std::move(q), int32_t(t));
    }

    decimal decimal::sqrt(int32_t digits, rounding mode) const {
        if (digits < 1) {
            throw domain_error("sgcl::math::decimal::sqrt: fewer than one digit");
        }
        if (_kind == NaN || _kind == PositiveInfinity) {
            return *this;
        }
        if (sign() < 0) {
            throw domain_error("sgcl::math::decimal::sqrt: the square root of a negative number");
        }
        // The ideal scale, Python's ideal exponent floor(-s/2) negated
        int64_t ideal = _scale >= 0 ? (int64_t(_scale) + 1) / 2 : -((-int64_t(_scale)) / 2);
        if (_unscaled.sign() == 0) {
            return decimal(big_integer(), int32_t(ideal));
        }
        int64_t adj = int64_t(precision()) - 1 - _scale;
        int64_t root_adj = adj >= 0 ? adj / 2 : -((-adj + 1) / 2);   // floor(adj / 2)
        int64_t t = int64_t(digits) - 1 - root_adj;
        int64_t k = 2 * t - _scale;
        int64_t extra = 0;
        if (k < 0) {
            extra = (-k + 1) / 2;
            k += 2 * extra;
        }
        big_integer n = detail::times_pow10(_unscaled, k);
        big_integer root = n.sqrt();
        big_integer rest = n - root * root;
        bool inexact = rest.sign() != 0;
        big_integer q;
        if (extra) {
            q = detail::round_div(root, detail::pow10(extra), mode, inexact);
            if (!inexact) {
                auto [unused, r] = root.div_rem(detail::pow10(extra));
                inexact = r.sign() != 0;
            }
        } else {
            // the dropped fraction is above a half when rest > root, since
            // n < (root + 1/2)^2 = root^2 + root + 1/4 otherwise
            int cmp = rest > root ? 1 : -1;
            q = root;
            if (detail::round_away(mode, false, q.bit(0), cmp, inexact)) {
                q += 1;
            }
        }
        if (detail::decimal_digits(q) > size_t(digits)) {
            q = q / 10;
            --t;
        }
        if (!inexact) {
            detail::strip_zeros(q, t, ideal);
        }
        return decimal(std::move(q), detail::checked_scale(t));
    }

    namespace detail {
        char* wide_digits(char* end, Wide m) noexcept {
            constexpr Divisor Ten19(10000000000000000000ull);
            char* at = end;
            while (m >> 64) {
                Limb q[2] = {Limb(m), Limb(m >> 64)};
                Limb rem = div_1(q, q, 2, Ten19);
                m = (Wide(q[1]) << 64) | q[0];
                for (int i = 0; i < 19; ++i) {
                    *--at = char('0' + rem % 10);
                    rem /= 10;
                }
            }
            auto v = uint64_t(m);
            do {
                *--at = char('0' + v % 10);
                v /= 10;
            } while (v);
            return at;
        }
    }

    string decimal::to_string() const {
        switch (_kind) {
            case NaN:
                return string("NaN");
            case PositiveInfinity:
                return string("Infinity");
            case NegativeInfinity:
                return string("-Infinity");
            default:
                break;
        }
        char room[40];
        std::string big;
        std::string_view digits = detail::decimal_text(_unscaled, room, big);
        size_t n = digits.size();
        bool negative = _unscaled.sign() < 0;
        bool zero = _unscaled.sign() == 0;
        uint64_t length = negative + (_scale <= 0             ? uint64_t(n) + (zero ? 0 : uint64_t(-int64_t(_scale)))
                                      : size_t(_scale) >= n ? uint64_t(_scale) + 2
                                                            : uint64_t(n) + 1);
        if (length > string::max_size()) {
            throw length_error("sgcl::math::decimal::to_string: more characters than a string holds");
        }
        auto write = [&](auto& out) {
            if (negative) {
                out.append(1, '-');
            }
            if (_scale <= 0) {
                out.append(digits.data(), n);
                if (!zero) {
                    out.append(size_t(-int64_t(_scale)), '0');
                }
            } else if (size_t(_scale) >= n) {
                out.append("0.", 2);
                out.append(size_t(_scale) - n, '0');
                out.append(digits.data(), n);
            } else {
                out.append(digits.data(), n - size_t(_scale));
                out.append(1, '.');
                out.append(digits.data() + n - size_t(_scale), size_t(_scale));
            }
        };
        if (length <= sizeof(detail::ShortText::room)) {
            detail::ShortText out;
            write(out);
            return string(out.room, out.size);
        }
        return sgcl::detail::StringAccess::filled<string>(size_t(length), [&](char* chars) {
            detail::LongText out{chars};
            write(out);
        });
    }

    string decimal::to_scientific() const {
        if (_kind != Finite) {
            return to_string();
        }
        char room[40];
        std::string big;
        std::string_view digits = detail::decimal_text(_unscaled, room, big);
        if (digits.size() + 16 > string::max_size()) {
            throw length_error("sgcl::math::decimal::to_scientific: more characters than a string holds");
        }
        int64_t exponent = int64_t(digits.size()) - 1 - _scale;
        char tail[24];
        char* end = tail + sizeof tail;
        char* at = std::to_chars(tail + 2, end, exponent < 0 ? uint64_t(-exponent) : uint64_t(exponent)).ptr;
        tail[0] = 'e';
        tail[1] = exponent < 0 ? '-' : '+';
        auto write = [&](auto& out) {
            if (_unscaled.sign() < 0) {
                out.append(1, '-');
            }
            out.append(digits.data(), 1);
            if (digits.size() > 1) {
                out.append(1, '.');
                out.append(digits.data() + 1, digits.size() - 1);
            }
            out.append(tail, size_t(at - tail));
        };
        if (digits.size() + 26 <= sizeof(detail::ShortText::room)) {
            detail::ShortText out;
            write(out);
            return string(out.room, out.size);
        }
        const size_t length = (_unscaled.sign() < 0) + digits.size() + (digits.size() > 1) + size_t(at - tail);
        return sgcl::detail::StringAccess::filled<string>(length, [&](char* chars) {
            detail::LongText out{chars};
            write(out);
        });
    }

    double decimal::to_double() const noexcept {
        switch (_kind) {
            case NaN:
                return std::numeric_limits<double>::quiet_NaN();
            case PositiveInfinity:
                return HUGE_VAL;
            case NegativeInfinity:
                return -HUGE_VAL;
            default:
                break;
        }
        int sign = _unscaled.sign();
        if (!sign) {
            return 0.0;
        }
        // Both the digits and the power of ten exact in a double: one
        // operation, rounded once (Clinger's fast path)
        if (auto v = _unscaled.to_int64()) {
            uint64_t m = *v < 0 ? uint64_t(0) - uint64_t(*v) : uint64_t(*v);
            constexpr double Powers[] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,  1e10, 1e11,
                                         1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
            if (m < (uint64_t(1) << 53) && _scale >= -22 && _scale <= 22) {
                double d = _scale >= 0 ? double(m) / Powers[_scale] : double(m) * Powers[-_scale];
                return sign < 0 ? -d : d;
            }
        }
        auto p = int64_t(precision());
        int64_t adj = p - 1 - _scale;
        if (adj > 309) {
            return sign < 0 ? -HUGE_VAL : HUGE_VAL;
        }
        if (adj < -325) {
            return sign < 0 ? -0.0 : 0.0;
        }
        // A midpoint between two doubles has at most 767 significant digits:
        // 800 digits and a sticky one in place of the rest round alike
        big_integer u = _unscaled;
        int64_t s = _scale;
        if (p > 800) {
            int64_t k = p - 800;
            auto [q, r] = u.div_rem(detail::pow10(k));
            u = q;
            s -= k;
            if (r.sign() != 0) {
                u = u * 10 + sign;
                ++s;
            }
        }
        if (s <= 0) {
            return detail::times_pow10(u, -s).to_double();
        }
        // rules-lint: ok E5: the denominator is 10^s with s > 0, never zero
        return rational(u, detail::pow10(s)).to_double();
    }

    optional<int64_t> decimal::to_int64() const noexcept {
        if (_kind != Finite) {
            return nullopt;
        }
        if (_unscaled.sign() == 0) {
            return 0;
        }
        if (_scale <= 0) {
            if (_scale < -18) {
                return nullopt;
            }
            auto v = _unscaled.to_int64();
            if (!v) {
                return nullopt;
            }
            __int128 w = __int128(*v) * detail::Pow10[-_scale];
            if (w < INT64_MIN || w > INT64_MAX) {
                return nullopt;
            }
            return int64_t(w);
        }
        if (auto v = _unscaled.to_int64(); v && _scale <= 18) {
            if (*v % detail::Pow10[_scale]) {
                return nullopt;
            }
            return *v / detail::Pow10[_scale];
        }
        if (size_t(_scale) >= precision()) {
            return nullopt;   // a nonzero value below one
        }
        auto [q, r] = _unscaled.div_rem(detail::pow10(_scale));
        if (r.sign() != 0) {
            return nullopt;
        }
        return q.to_int64();
    }

    big_integer decimal::to_big_integer(rounding mode) const {
        if (_kind != Finite) {
            throw domain_error("sgcl::math::decimal::to_big_integer: a NaN or an infinity is no whole number");
        }
        return rescale(0, mode)._unscaled;
    }

    rational decimal::to_rational() const {
        if (_kind != Finite) {
            throw domain_error("sgcl::math::decimal::to_rational: a NaN or an infinity is no fraction");
        }
        if (_scale <= 0) {
            return rational(detail::times_pow10(_unscaled, -int64_t(_scale)));
        }
        return rational(_unscaled, detail::pow10(_scale));
    }

    void format_value(txt::format_sink& out, const decimal& v, const txt::format_spec& spec) {
        string text;
        decimal a = v.abs();
        if (!v.is_finite()) {
            text = a.to_string();
        } else if (spec.type == 'e') {
            if (spec.precision >= 0 && a.sign() == 0) {
                // a zero keeps its exponent, the places added to it (Python's
                // format: 0.00 to three places is 0.000e+1)
                auto places = size_t(spec.precision);
                int64_t exponent = int64_t(places) - a.scale();
                std::string s = places ? "0." + std::string(places, '0') : "0";
                s += exponent < 0 ? "e-" : "e+";
                s += std::to_string(exponent < 0 ? -exponent : exponent);
                text = string(s);
            } else if (spec.precision >= 0) {
                auto places = size_t(spec.precision);
                decimal r = a.round_precision(int32_t(std::min<size_t>(places + 1, INT32_MAX)));
                size_t have = r.precision();
                if (have < places + 1) {
                    // padded with zeros to the places asked for
                    r = decimal(detail::times_pow10(r.unscaled(), int64_t(places + 1 - have)),
                                detail::checked_scale(int64_t(r.scale()) + int64_t(places + 1 - have)));
                }
                text = r.to_scientific();
            } else {
                text = a.to_scientific();
            }
        } else if (spec.precision >= 0) {
            text = a.rescale(detail::checked_scale(spec.precision)).to_string();
        } else {
            text = a.to_string();
        }
        char head[1];
        size_t head_size = 0;
        if (v.sign() < 0) {
            head[head_size++] = '-';
        } else if (spec.sign == '+' || spec.sign == ' ') {
            head[head_size++] = spec.sign;
        }
        txt::detail::put_padded(out, {text.data(), text.size()}, spec, {head, head_size}, '>');
    }
}

namespace sgcl::inline v1::math {
    std::ostream& operator<<(std::ostream& os, const decimal& v) {
        auto s = v.to_string();
        return os << std::string_view(s.data(), s.size());
    }
}
