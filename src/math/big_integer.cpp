//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/big_integer.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/detail/convert.h>
#include <sgcl/math/detail/limb.h>
#include <sgcl/math/detail/nat.h>
#include <sgcl/math/parse_error.h>
#include <sgcl/txt/format.h>

#include <sgcl/math/big_integer.h>
#include <charconv>
#include <src/math/detail/div.h>
#include <src/math/detail/mul.h>
#include <src/math/detail/number.h>
#include <sgcl/math/random.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <ios>
#include <ostream>
#include <string>
#include <utility>

namespace sgcl::inline v1::math {
    auto parse_error::message() const noexcept -> string {
        std::string m;
        switch (_reason) {
            case Reason::empty:
                m = "empty text";
                break;
            case Reason::no_digits:
                m = "no digits after the sign";
                break;
            case Reason::invalid_digit:
                m = "not a digit in base " + std::to_string(_base);
                break;
            case Reason::zero_denominator:
                m = "a denominator of zero";
                break;
            case Reason::exponent_out_of_range:
                m = _base == 2 ? "a binary exponent past 3400000" : "an exponent past a million";
                break;
            case Reason::inexact:
                m = "not exact in the precision";
                break;
            case Reason::currency:
                m = "not a currency code of three letters";
                break;
            case Reason::too_long:
                m = "text longer than 1024 bytes";
                break;
            case Reason::matrix_syntax:
                m = "a bracket or a comma wanted";
                break;
            case Reason::matrix_number:
                m = "not a number of a double's range";
                break;
            case Reason::matrix_ragged:
                m = "a row of another length than the first";
                break;
            case Reason::too_long_written:
                m = "text longer than 1024 bytes as to_string writes it";
                break;
        }
        m += " at byte " + std::to_string(_offset);
        return string(m);
    }

    std::strong_ordering operator<=>(const big_integer& a, const big_integer& b) noexcept {
        if (!a._limbs && !b._limbs) {
            return a._value <=> b._value;
        }
        int sa = a.sign();
        int sb = b.sign();
        if (sa != sb) {
            return sa <=> sb;
        }
        // One sign; the longer magnitude is the larger
        size_t an;
        size_t bn;
        detail::Limb ar;
        detail::Limb br;
        const detail::Limb* ap = a._magnitude(ar, an);
        const detail::Limb* bp = b._magnitude(br, bn);
        int c = detail::compare(ap, an, bp, bn);
        if (sa < 0) {
            c = -c;
        }
        return c <=> 0;
    }

    bool big_integer::bit(size_t index) const noexcept {
        if (!_limbs) {
            return index >= 63 ? _value < 0 : ((_value >> index) & 1) != 0;
        }
        size_t n = _size();
        const Limb* p = _data();
        auto magnitude_bit = [&](size_t i) {
            return i / 64 < n && ((p[i / 64] >> (i % 64)) & 1) != 0;
        };
        if (_value > 0) {
            return magnitude_bit(index);
        }
        // ~(|a| - 1): below the lowest one of |a| the borrow turned
        // zeros into ones, which the complement turns back; the
        // lowest one itself stays; above it every bit is inverted
        size_t t = detail::trailing_zeros(p, n);
        if (index < t) {
            return false;
        }
        if (index == t) {
            return true;
        }
        return !magnitude_bit(index);
    }

    auto big_integer::to_bytes(size_t length) const -> vector<byte> {
        size_t need = (bit_length() + 7) / 8;
        if (need > length) {
            throw length_error("sgcl::math::big_integer::to_bytes: the value takes more bytes than given");
        }
        vector<byte> out(length, byte{0});
        size_t n;
        Limb room;
        const Limb* p = _magnitude(room, n);
        byte* at = out.data() + length;
        for (size_t i = 0; i < need; ++i) {
            *--at = byte(p[i / 8] >> (i % 8 * 8));
        }
        return out;
    }

    void big_integer::_settle(size_t n, bool negative) noexcept {
        n = detail::normalized(_data(), n);
        if (n <= 1) {
            Limb m = n ? _limb(0) : 0;
            if (m <= Limb(INT64_MAX)) {
                _limbs = nullptr;
                _value = negative ? -int64_t(m) : int64_t(m);
                return;
            }
            if (negative && m == Limb(1) << 63) {
                _limbs = nullptr;
                _value = INT64_MIN;
                return;
            }
        }
        _value = negative ? -int64_t(n) : int64_t(n);
    }

    namespace detail {
        void BigIntAccess::append_magnitude(std::string& out, const big_integer& a, int base) noexcept {
            if (!a._limbs) {
                uint64_t m = a._value < 0 ? uint64_t(0) - uint64_t(a._value) : uint64_t(a._value);
                char buf[72];
                auto res = std::to_chars(buf, buf + sizeof buf, m, base);
                out.append(buf, res.ptr);
                return;
            }
            append_digits(out, a._data(), a._size(), unsigned(base));
        }
    }

    big_integer big_integer::_add(const big_integer& a, const big_integer& b, bool negate_b) noexcept {
        size_t an;
        size_t bn;
        Limb ar;
        Limb br;
        const Limb* ap = a._magnitude(ar, an);
        const Limb* bp = b._magnitude(br, bn);
        bool na = a.sign() < 0;
        bool nb = (b.sign() < 0) != negate_b;
        if (!bn) {
            return a;
        }
        if (!an) {
            return negate_b ? -b : b;
        }
        if (na == nb) {
            if (an < bn) {
                std::swap(ap, bp);
                std::swap(an, bn);
            }
            detail::Result r(an + 1);
            detail::add(r.data(), ap, an, bp, bn);
            return r.finish(an + 1, na);
        }
        int c = detail::compare(ap, an, bp, bn);
        if (!c) {
            return big_integer();
        }
        if (c < 0) {
            std::swap(ap, bp);
            std::swap(an, bn);
            na = nb;
        }
        detail::Result r(an);
        detail::sub(r.data(), ap, an, bp, bn);
        return r.finish(an, na);
    }

    bool big_integer::_add_in_place(const big_integer& b, bool negate_b) noexcept {
        Limb* ap = _own_data();
        if (!ap) {
            return false;
        }
        size_t bn;
        Limb br;
        const Limb* bp = b._magnitude(br, bn);
        if (!bn) {
            return true;
        }
        size_t an = _size();
        const bool na = _value < 0;
        const bool nb = (b.sign() < 0) != negate_b;
        if (na == nb) {
            if (an >= bn) {
                if (Limb carry = detail::add_in(ap, an, bp, bn)) {
                    if (an == _capacity()) {   // the carry past the room: an object of the next class
                        detail::Result r(an + 1);
                        sgcl::detail::copy_bytes(r.data(), ap, an * sizeof(Limb));
                        r.data()[an] = carry;
                        *this = r.finish(an + 1, na);
                        return true;
                    }
                    ap[an] = carry;
                    _value = na ? -int64_t(an + 1) : int64_t(an + 1);
                }
                return true;
            }
            if (bn + 1 > _capacity()) {
                return false;
            }
            detail::add(ap, bp, bn, ap, an);
            _settle(bn + 1, na);
            return true;
        }
        if (detail::compare(ap, an, bp, bn) >= 0) {
            detail::sub_in(ap, an, bp, bn);
            _settle(an, na);
            return true;
        }
        if (bn > _capacity()) {
            return false;
        }
        detail::sub(ap, bp, bn, ap, an);
        _settle(bn, nb);
        return true;
    }

    bool big_integer::_mul_in_place(const big_integer& b) noexcept {
        if (b._limbs) {
            return false;
        }
        Limb* ap = _own_data();
        if (!ap) {
            return false;
        }
        if (!b._value) {
            *this = big_integer();
            return true;
        }
        const Limb m = b._value < 0 ? ~uint64_t(b._value) + 1 : uint64_t(b._value);
        const bool negative = (_value < 0) != (b._value < 0);
        const size_t an = _size();
        if (Limb carry = detail::mul_1(ap, ap, an, m)) {
            if (an == _capacity()) {
                detail::Result r(an + 1);
                sgcl::detail::copy_bytes(r.data(), ap, an * sizeof(Limb));
                r.data()[an] = carry;
                *this = r.finish(an + 1, negative);
                return true;
            }
            ap[an] = carry;
            _value = negative ? -int64_t(an + 1) : int64_t(an + 1);
            return true;
        }
        if (an == 1) {
            // one limb times one: 2^63 times -1 is INT64_MIN, which is small
            _settle(1, negative);
            return true;
        }
        _value = negative ? -int64_t(an) : int64_t(an);
        return true;
    }

    big_integer big_integer::_mul(const big_integer& a, const big_integer& b) noexcept {
        size_t an;
        size_t bn;
        Limb ar;
        Limb br;
        const Limb* ap = a._magnitude(ar, an);
        const Limb* bp = b._magnitude(br, bn);
        if (!an || !bn) {
            return big_integer();
        }
        detail::Result r(an + bn);
        if (bn == 1) {
            r.data()[an] = detail::mul_1(r.data(), ap, an, bp[0]);
        } else if (an == 1) {
            r.data()[bn] = detail::mul_1(r.data(), bp, bn, ap[0]);
        } else {
            detail::mul(r.data(), ap, an, bp, bn);
        }
        return r.finish(an + bn, (a.sign() < 0) != (b.sign() < 0));
    }

    void big_integer::_divide(const big_integer& a, const big_integer& b, big_integer* q, big_integer* r) {
        if (b.sign() == 0) {
            throw domain_error("sgcl::math::big_integer: division by zero");
        }
        if (!a._limbs && !b._limbs) {
            if (b._value == -1) {
                // INT64_MIN / -1 does not fit, and is undefined for int64_t
                if (q) {
                    *q = -a;
                }
                if (r) {
                    *r = big_integer();
                }
                return;
            }
            if (q) {
                *q = big_integer(a._value / b._value);
            }
            if (r) {
                *r = big_integer(a._value % b._value);
            }
            return;
        }
        size_t an;
        size_t bn;
        Limb ar;
        Limb br;
        const Limb* ap = a._magnitude(ar, an);
        const Limb* bp = b._magnitude(br, bn);
        bool na = a.sign() < 0;
        bool nq = na != (b.sign() < 0);
        if (detail::compare(ap, an, bp, bn) < 0) {
            if (q) {
                *q = big_integer();
            }
            if (r) {
                *r = a;
            }
            return;
        }
        if (bn == 1) {
            detail::Divisor dv(bp[0]);
            if (q) {
                detail::Result qr(an);
                Limb rem = detail::div_1(qr.data(), ap, an, dv);
                *q = qr.finish(an, nq);
                if (r) {
                    *r = _of_unsigned(rem, na);
                }
            } else {
                *r = _of_unsigned(detail::mod_1(ap, an, dv), na);
            }
            return;
        }
        size_t qn = an - bn + 1;
        if (q && r) {
            detail::Result qr(qn);
            detail::Result rr(bn);
            detail::divide(qr.data(), rr.data(), ap, an, bp, bn);
            *q = qr.finish(qn, nq);
            *r = rr.finish(bn, na);
        } else if (q) {
            detail::Result qr(qn);
            detail::divide(qr.data(), nullptr, ap, an, bp, bn);
            *q = qr.finish(qn, nq);
        } else {
            detail::Scratch qs(qn);
            detail::Result rr(bn);
            detail::divide(qs.get(), rr.data(), ap, an, bp, bn);
            *r = rr.finish(bn, na);
        }
    }

    big_integer big_integer::_shift_left(const big_integer& a, uint64_t bits) {
        if (a.sign() == 0 || bits == 0) {
            return a;
        }
        if (!a._limbs && bits < 64) {
            // |a| < 2^63 and a factor below 2^64: the product fits in 128
            // bits, and allocates nothing when it fits in 64
            return _of_signed_wide(__int128(a._value) * (__int128(1) << bits));
        }
        size_t an;
        Limb ar;
        const Limb* ap = a._magnitude(ar, an);
        uint64_t words = bits / 64;
        unsigned s = unsigned(bits % 64);
        if (words >= detail::MaxLimbs || an + words >= detail::MaxLimbs) {
            throw length_error("sgcl::math::big_integer: a shift past the longest number");
        }
        size_t n = an + words + 1;
        detail::Result r(n);
        Limb* z = r.data();
        sgcl::detail::fill_bytes(z, 0, words * sizeof(Limb));
        if (s) {
            z[n - 1] = detail::shift_left(z + words, ap, an, s);
        } else {
            sgcl::detail::copy_bytes(z + words, ap, an * sizeof(Limb));
            z[n - 1] = 0;
        }
        return r.finish(n, a.sign() < 0);
    }

    big_integer big_integer::_shift_right(const big_integer& a, uint64_t bits) noexcept {
        if (bits == 0) {
            return a;
        }
        if (!a._limbs) {
            return big_integer(bits >= 63 ? (a._value < 0 ? -1 : 0) : a._value >> bits);
        }
        size_t an;
        Limb ar;
        const Limb* ap = a._magnitude(ar, an);
        bool negative = a.sign() < 0;
        uint64_t words = bits / 64;
        unsigned s = unsigned(bits % 64);
        if (words >= an) {
            return big_integer(negative ? -1 : 0);
        }
        // For a negative value the magnitude is rounded up where a bit
        // was shifted out: -(ceil(|a| / 2^bits)) is the floor of a / 2^bits
        bool lost = false;
        if (negative) {
            for (size_t i = 0; i < words && !lost; ++i) {
                lost = ap[i] != 0;
            }
            lost = lost || (s && (ap[words] << (64 - s)) != 0);
        }
        size_t n = an - words;
        detail::Result r(n + 1);
        Limb* z = r.data();
        if (s) {
            detail::shift_right(z, ap + words, n, s);
        } else {
            sgcl::detail::copy_bytes(z, ap + words, n * sizeof(Limb));
        }
        z[n] = 0;
        if (lost) {
            detail::add_one(z, z, n);
        }
        return r.finish(n + 1, negative);
    }

    void big_integer::_append(std::string& out, int base) const noexcept {
        if (!_limbs) {
            char buf[72];
            auto res = std::to_chars(buf, buf + sizeof buf, _value, base);
            out.append(buf, res.ptr);
            return;
        }
        if (_value < 0) {
            out += '-';
        }
        detail::append_digits(out, _data(), _size(), unsigned(base));
    }

    expected<big_integer, parse_error> big_integer::parse(string_view text, int base) {
        return _parse(text, base);
    }

    expected<big_integer, parse_error> big_integer::_parse(string_view text, int base) {
        _check_base(base);
        const char* p = text.data();
        size_t size = text.size();
        if (!size) {
            return unexpected<parse_error>(parse_error(parse_error::Reason::empty, 0, base));
        }
        size_t at = 0;
        bool negative = false;
        if (p[0] == '+' || p[0] == '-') {
            negative = p[0] == '-';
            at = 1;
        }
        if (at == size) {
            return unexpected<parse_error>(parse_error(parse_error::Reason::no_digits, at, base));
        }
        for (size_t i = at; i < size; ++i) {
            if (detail::digit_value(p[i]) >= unsigned(base)) {
                return unexpected<parse_error>(parse_error(parse_error::Reason::invalid_digit, i, base));
            }
        }
        while (at + 1 < size && p[at] == '0') {
            ++at;
        }
        size_t n = size - at;
        if (n <= detail::chunk_of(unsigned(base)).digits) {
            uint64_t m = 0;
            for (size_t i = at; i < size; ++i) {
                m = m * unsigned(base) + detail::digit_value(p[i]);
            }
            return _of_unsigned(m, negative);
        }
        size_t room = detail::max_limbs(n, unsigned(base));
        detail::Result r(room);
        size_t len = detail::read_digits(r.data(), p + at, n, unsigned(base));
        return r.finish(len, negative);
    }

    big_integer big_integer::from_bytes(span<const byte> big_endian) noexcept {
        const byte* p = big_endian.data();
        size_t size = big_endian.size();
        size_t at = 0;
        while (at < size && p[at] == byte{0}) {
            ++at;
        }
        size_t bytes = size - at;
        if (bytes <= 8) {
            uint64_t m = 0;
            for (size_t i = at; i < size; ++i) {
                m = m << 8 | uint8_t(p[i]);
            }
            return _of_unsigned(m, false);
        }
        // A limb from each eight bytes from the end, the bytes before them
        // the top limb: each limb written once, nothing zeroed first. 8000
        // bytes 0.49 us, Go's SetBytes 1.6; a byte ORed at a time into
        // zeroed limbs took 16.1 (DESIGN 643)
        size_t n = (bytes + 7) / 8;
        detail::Result r(n);
        Limb* z = r.data();
        auto q = reinterpret_cast<const unsigned char*>(p) + size;
        size_t whole = bytes / 8;
        for (size_t i = 0; i < whole; ++i) {
            q -= 8;
            z[i] = Limb(q[0]) << 56 | Limb(q[1]) << 48 | Limb(q[2]) << 40 | Limb(q[3]) << 32 | Limb(q[4]) << 24
                 | Limb(q[5]) << 16 | Limb(q[6]) << 8 | Limb(q[7]);
        }
        if (whole < n) {
            Limb m = 0;
            for (size_t i = at; i < size - 8 * whole; ++i) {
                m = m << 8 | uint8_t(p[i]);
            }
            z[whole] = m;
        }
        return r.finish(n, false);
    }

    big_integer::big_integer(double value)
    : _value(0) {
        if (!std::isfinite(value)) {
            throw domain_error("sgcl::math::big_integer: a NaN or an infinity is no whole number");
        }
        double whole = std::trunc(value);
        if (std::fabs(whole) < 0x1p63) {
            _value = int64_t(whole);
            return;
        }
        // |whole| >= 2^63: its 53 bits of mantissa shifted up by what the
        // exponent says, exactly
        int e;
        double m = std::frexp(std::fabs(whole), &e);   // |whole| = m · 2^e, 0.5 <= m < 1
        uint64_t mantissa = uint64_t(std::ldexp(m, 53));
        *this = big_integer(mantissa) << (e - 53);
        if (value < 0) {
            *this = -*this;
        }
    }

    double big_integer::to_double() const noexcept {
        if (!_limbs) {
            return double(_value);
        }
        size_t n = _size();
        const Limb* p = _data();
        double m;
        int scale;
        if (n == 1) {
            m = double(p[0]);
            scale = 0;
        } else {
            unsigned z = unsigned(std::countl_zero(p[n - 1]));
            Limb top = z ? (p[n - 1] << z) | (p[n - 2] >> (64 - z)) : p[n - 1];
            Limb rest = z ? p[n - 2] << z : p[n - 2];
            for (size_t i = 0; i + 2 < n && !rest; ++i) {
                rest |= p[i];
            }
            top |= rest != 0;
            m = double(top);
            size_t bits = n * 64 - z - 64;
            scale = bits > 4096 ? 4096 : int(bits);
        }
        double d = std::ldexp(m, scale);
        return _value < 0 ? -d : d;
    }

    big_integer big_integer::pow(int64_t exponent) const {
        if (exponent < 0) {
            throw domain_error("sgcl::math::big_integer::pow: a negative exponent");
        }
        if (exponent == 0) {
            return 1;
        }
        bool negative = sign() < 0 && (exponent & 1);
        size_t bits = bit_length();
        if (bits <= 1) {
            // 0, 1 and -1
            return negative ? big_integer(-1) : abs();
        }
        if (uint64_t(bits - 1) > uint64_t(64 * detail::MaxLimbs) / uint64_t(exponent)) {
            throw length_error("sgcl::math::big_integer::pow: a result past the longest number");
        }
        if (trailing_zeros() == bits - 1) {
            big_integer r = big_integer(1) << (uint64_t(bits - 1) * uint64_t(exponent));
            return negative ? -r : r;
        }
        big_integer base = abs();
        big_integer r = base;
        for (int i = 62 - std::countl_zero(uint64_t(exponent)); i >= 0; --i) {
            r = r * r;
            if ((exponent >> i) & 1) {
                r = r * base;
            }
        }
        return negative ? -r : r;
    }

    big_integer big_integer::_isqrt(const big_integer& n) noexcept {
        size_t bits = n.bit_length();
        if (bits <= 126) {
            size_t count;
            Limb room;
            const Limb* p = n._magnitude(room, count);
            unsigned __int128 v = count ? p[0] : 0;
            if (count > 1) {
                v |= (unsigned __int128)p[1] << 64;
            }
            auto x = (unsigned __int128)std::sqrt(double(v));
            if (x > ~uint64_t(0)) {
                x = ~uint64_t(0);
            }
            while (x * x > v) {
                --x;
            }
            while ((x + 1) * (x + 1) <= v) {
                ++x;
            }
            return big_integer(x);
        }
        size_t k = bits / 4;
        big_integer x = _isqrt(n >> (2 * k)) << k;
        x = (x + n / x) >> 1;
        big_integer rest = n - x * x;
        while (rest.sign() < 0) {
            rest += 2 * x - 1;
            --x;
        }
        return x;
    }

    big_integer big_integer::gcd(const big_integer& other) const noexcept {
        size_t an;
        size_t bn;
        Limb ar;
        Limb br;
        const Limb* ap = _magnitude(ar, an);
        const Limb* bp = other._magnitude(br, bn);
        if (!an) {
            return other.abs();
        }
        if (!bn) {
            return abs();
        }
        if (an == 1 && bn == 1) {
            return _of_unsigned(detail::gcd_word(ap[0], bp[0]), false);
        }
        detail::Result r(std::min(an, bn));
        size_t n = detail::gcd_lehmer(r.data(), ap, an, bp, bn);
        return r.finish(n, false);
    }

    big_integer big_integer::mod_pow(const big_integer& exponent, const big_integer& m) const {
        if (m.sign() <= 0) {
            throw domain_error("sgcl::math::big_integer::mod_pow: a modulus of zero or below");
        }
        if (exponent.sign() < 0) {
            throw domain_error("sgcl::math::big_integer::mod_pow: a negative exponent");
        }
        if (m == 1) {
            return 0;
        }
        if (exponent == 0) {
            return 1;
        }
        big_integer base = mod(m);
        if (base.sign() == 0 || base == 1) {
            return base;
        }
        if (m.bit(0)) {
            size_t mn;
            size_t bn;
            size_t en;
            Limb mr;
            Limb br;
            Limb er;
            const Limb* mp = m._magnitude(mr, mn);
            const Limb* bp = base._magnitude(br, bn);
            const Limb* ep = exponent._magnitude(er, en);
            detail::Montgomery mg(mp, mn);
            detail::Scratch xs(mn);
            detail::Scratch rs(mn);
            mg.to(xs.get(), bp, bn);
            detail::mod_pow_windows(mg, rs.get(), xs.get(), ep, en);
            detail::Result out(mn);
            mg.from(out.data(), rs.get());
            return out.finish(mn, false);
        }
        // An even modulus: a square, a product and a remainder per bit
        big_integer r = base;
        for (size_t i = exponent.bit_length() - 1; i-- > 0;) {
            r = (r * r) % m;
            if (exponent.bit(i)) {
                r = (r * base) % m;
            }
        }
        return r;
    }

    optional<big_integer> big_integer::mod_inverse(const big_integer& m) const {
        if (m.sign() == 0) {
            throw domain_error("sgcl::math::big_integer::mod_inverse: a modulus of zero");
        }
        big_integer modulus = m.abs();
        if (modulus == 1) {
            return big_integer();
        }
        big_integer a = mod(modulus);
        if (a.sign() == 0) {
            return nullopt;
        }
        size_t an;
        size_t mn;
        Limb ar;
        Limb mr;
        const Limb* ap = a._magnitude(ar, an);
        const Limb* mp = modulus._magnitude(mr, mn);
        detail::Result r(mn);
        size_t n = detail::inverse_lehmer(r.data(), ap, an, mp, mn);
        if (!n) {
            return nullopt;
        }
        return r.finish(n, false);
    }

    bool big_integer::is_probable_prime(int rounds) const {
        if (rounds < 0) {
            throw domain_error("sgcl::math::big_integer::is_probable_prime: fewer than zero rounds");
        }
        if (sign() <= 0) {
            return false;
        }
        // The primes below 64 as bits of a word, and the odd ones up to 211
        // in products that fit a word, for the trial division
        constexpr uint64_t SmallPrimes = 0x28208a20a08a28acull;
        constexpr uint64_t Products[] = {
            3ull * 5 * 7 * 11 * 13 * 17 * 19 * 23 * 29 * 31 * 37 * 41 * 43 * 47 * 53,
            59ull * 61 * 67 * 71 * 73 * 79 * 83 * 89 * 97 * 101,
            103ull * 107 * 109 * 113 * 127 * 131 * 137 * 139 * 149,
            151ull * 157 * 163 * 167 * 173 * 179 * 181 * 191,
            193ull * 197 * 199 * 211,
        };
        constexpr uint8_t Primes[] = {3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47, 53, 0,
                                      59, 61, 67, 71, 73, 79, 83, 89, 97, 101, 0,
                                      103, 107, 109, 113, 127, 131, 137, 139, 149, 0,
                                      151, 157, 163, 167, 173, 179, 181, 191, 0,
                                      193, 197, 199, 211, 0};
        size_t n;
        Limb room;
        const Limb* p = _magnitude(room, n);
        if (n == 1 && p[0] < 64) {
            return (SmallPrimes >> p[0]) & 1;
        }
        if (!(p[0] & 1)) {
            return false;
        }
        size_t at = 0;
        for (uint64_t product : Products) {
            Limb r = n == 1 ? p[0] % product : detail::mod_1(p, n, detail::Divisor(product));
            for (; Primes[at]; ++at) {
                if (r % Primes[at] == 0) {
                    return n == 1 && p[0] == Primes[at];
                }
            }
            ++at;
        }
        if (n == 1 && p[0] < 223 * 223) {
            return true;   // no factor up to 211, and 223 is the next prime
        }
        // Lucas's test wants a D with (D/n) = -1, which a square does not
        // have
        big_integer root = sqrt();
        if (root * root == *this) {
            return false;
        }
        detail::Montgomery mg(p, n);
        // n - 1 = d·2^s
        big_integer minus_one = *this - 1;
        size_t s = minus_one.trailing_zeros();
        big_integer d = minus_one >> s;
        size_t dn;
        Limb dr;
        const Limb* dp = d._magnitude(dr, dn);
        detail::Scratch base(n);
        Limb two = 2;
        mg.to(base.get(), &two, 1);
        if (!detail::strong_probable_prime(mg, base.get(), dp, dn, s)) {
            return false;
        }
        if (!detail::strong_lucas_probable_prime(mg, p, n)) {
            return false;
        }
        if (n == 1 || !rounds) {
            return true;
        }
        random draw(p[0] ^ (uint64_t(n) * 0x9e3779b97f4a7c15ull));
        big_integer span = *this - 3;
        for (int i = 0; i < rounds; ++i) {
            big_integer b = draw.next_int(span) + 2;   // [2, n - 2]
            size_t bn;
            Limb br;
            const Limb* bp = b._magnitude(br, bn);
            mg.to(base.get(), bp, bn);
            if (!detail::strong_probable_prime(mg, base.get(), dp, dn, s)) {
                return false;
            }
        }
        return true;
    }

    big_integer big_integer::_range_product(int64_t first, int64_t last, bool odd_parts) noexcept {
        if (first > last) {
            return 1;
        }
        if (last - first < 32) {
            big_integer r = 1;
            uint64_t word = 1;
            // Counted from first, so that a last of INT64_MAX ends the loop
            for (int64_t k = 0; k <= last - first; ++k) {
                auto v = uint64_t(first + k);
                if (odd_parts) {
                    v >>= std::countr_zero(v);
                }
                uint64_t product;
                if (__builtin_mul_overflow(word, v, &product)) {
                    r = r * big_integer(word);
                    word = v;
                } else {
                    word = product;
                }
            }
            return r * big_integer(word);
        }
        int64_t middle = first + (last - first) / 2;
        return _range_product(first, middle, odd_parts) * _range_product(middle + 1, last, odd_parts);
    }

    big_integer big_integer::binomial(int64_t n, int64_t k) {
        if (n < 0 || k < 0) {
            throw domain_error("sgcl::math::big_integer::binomial: a negative argument");
        }
        if (k > n) {
            return 0;
        }
        k = std::min(k, n - k);
        if (k == 0) {
            return 1;
        }
        // C(n, k) >= (n/k)^k
        if (detail::past_longest(double(k) * std::log2(double(n) / double(k)))) {
            throw length_error("sgcl::math::big_integer::binomial: a result past the longest number");
        }
        return _range_product(n - k + 1, n, false) / _range_product(2, k, false);
    }

    big_integer random::next_int(const big_integer& bound) {
        if (bound.sign() <= 0) {
            throw domain_error("sgcl::math::random::next_int: a bound of zero or below");
        }
        if (auto small = bound.to_int64()) {
            return next_int(*small);
        }
        size_t bits = bound.bit_length();
        size_t n = (bits + 63) / 64;
        uint64_t mask = bits % 64 ? (uint64_t(1) << (bits % 64)) - 1 : ~uint64_t(0);
        for (;;) {
            detail::Result r(n);
            for (size_t i = 0; i < n; ++i) {
                r.data()[i] = _state.take();
            }
            r.data()[n - 1] &= mask;
            big_integer v = r.finish(n, false);
            if (v < bound) {
                return v;
            }
        }
    }

    void format_value(txt::format_sink& out, const big_integer& v, const txt::format_spec& spec) noexcept {
        int base = txt::detail::base_of(spec.type);
        std::string digits;
        detail::BigIntAccess::append_magnitude(digits, v, base);
        if (spec.type == 'X') {
            for (char& c : digits) {
                if (c >= 'a' && c <= 'z') {
                    c = char(c - 32);
                }
            }
        }
        char head[4];
        size_t head_size = 0;
        if (v.sign() < 0) {
            head[head_size++] = '-';
        } else if (spec.sign == '+' || spec.sign == ' ') {
            head[head_size++] = spec.sign;
        }
        if (spec.alternate && base != 10) {
            if (spec.type == 'o') {
                if (v.sign() != 0) {
                    head[head_size++] = '0';
                }
            } else {
                head[head_size++] = '0';
                head[head_size++] = spec.type;
            }
        }
        txt::detail::put_padded(out, digits, spec, {head, head_size}, '>');
    }

    std::ostream& operator<<(std::ostream& os, const big_integer& v) {
        auto flags = os.flags();
        auto field = flags & std::ios_base::basefield;
        int base = field == std::ios_base::hex ? 16 : field == std::ios_base::oct ? 8 : 10;
        std::string digits;
        detail::BigIntAccess::append_magnitude(digits, v, base);
        if (base == 16 && (flags & std::ios_base::uppercase)) {
            for (char& c : digits) {
                if (c >= 'a' && c <= 'f') {
                    c = char(c - 32);
                }
            }
        }
        std::string head;
        if (v.sign() < 0) {
            head += '-';
        } else if (base == 10 && (flags & std::ios_base::showpos)) {
            head += '+';
        }
        if ((flags & std::ios_base::showbase) && v.sign() != 0) {
            if (base == 16) {
                head += (flags & std::ios_base::uppercase) ? "0X" : "0x";
            } else if (base == 8) {
                digits.insert(digits.begin(), '0');   // a digit, not a prefix: internal pads before it
            }
        }
        size_t length = head.size() + digits.size();
        size_t width = os.width() > 0 ? size_t(os.width()) : 0;
        std::string out;
        if (width > length) {
            std::string pad(width - length, os.fill());
            auto adjust = flags & std::ios_base::adjustfield;
            if (adjust == std::ios_base::left) {
                out = head + digits + pad;
            } else if (adjust == std::ios_base::internal) {
                out = head + pad + digits;
            } else {
                out = pad + head + digits;
            }
        } else {
            out = head + digits;
        }
        os.width(0);
        return os << out;
    }
}
