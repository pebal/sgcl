//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/big_float.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/rounding.h>
#include <sgcl/core/string.h>
#include <sgcl/math/big_float.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/math/decimal.h>
#include <sgcl/math/detail/convert.h>
#include <sgcl/math/detail/limb.h>
#include <sgcl/math/detail/nat.h>
#include <sgcl/math/parse_error.h>
#include <sgcl/math/rational.h>
#include <sgcl/txt/format.h>
#include <src/math/detail/div.h>
#include <src/math/detail/mul.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::math {
    namespace detail {
        size_t float_shift_left(Limb* r, const Limb* a, size_t an, uint64_t bits) noexcept {
            size_t words = size_t(bits / 64);
            auto s = unsigned(bits % 64);
            if (words) {
                sgcl::detail::fill_bytes(r, 0, words * sizeof(Limb));
            }
            if (s) {
                r[words + an] = shift_left(r + words, a, an, s);
            } else {
                if (an) {
                    sgcl::detail::copy_bytes(r + words, a, an * sizeof(Limb));
                }
                r[words + an] = 0;
            }
            return words + an + 1;
        }

        bool float_any_below(const Limb* p, size_t i) noexcept {
            size_t words = i / 64;
            for (size_t k = 0; k < words; ++k) {
                if (p[k]) {
                    return true;
                }
            }
            unsigned s = unsigned(i % 64);
            return s && (p[words] << (64 - s)) != 0;
        }
    }

    big_float big_float::_round_limbs(bool negative, const detail::Limb* p, size_t n, int64_t e, bool sticky,
                                             uint32_t precision, rounding mode) {
        using detail::Limb;
        n = detail::normalized(p, n);
        if (!n || (sticky && size_t(n) * 64 <= precision + 1)) {
            // nothing, or too few bits for the sticky bit's rule: the general road
            big_integer m;
            if (n) {
                detail::Result r(n);
                sgcl::detail::copy_bytes(r.data(), p, n * sizeof(Limb));
                m = r.finish(n, false);
            }
            return _round(negative, std::move(m), e, sticky, precision, mode);
        }
        if (precision == 0) {
            throw invalid_argument("sgcl::math::big_float: a precision of 0 for a value that is not zero");
        }
        size_t bits = n * 64 - size_t(std::countl_zero(p[n - 1]));
        size_t drop = bits > precision ? bits - precision : 0;
        bool increment = false;
        bool inexact = sticky;
        if (drop) {
            bool half = detail::float_bit(p, n, drop - 1);
            bool rest = sticky || detail::float_any_below(p, drop - 1);
            int cmp = half ? (rest ? 1 : 0) : -1;
            inexact = half || rest;
            increment = detail::round_away(mode, negative, detail::float_bit(p, n, drop), cmp, inexact);
        } else if (sticky) {
            increment = detail::round_away(mode, negative, p[0] & 1, -1, true);
        }
        big_float r;
        r._precision = precision;
        r._mode = mode;
        r._negative = negative;
        if (inexact && mode == rounding::unnecessary) {
            throw domain_error("sgcl::math::big_float: rounding::unnecessary, and the result is not exact");
        }
        if (!increment) {
            // the kept bits as they are: past the drop and the zeros above it,
            // shifted once straight into the mantissa's object
            size_t low = drop;
            while (!detail::float_bit(p, n, low)) {
                if (low % 64 == 0 && !p[low / 64]) {
                    low += 64;
                } else {
                    ++low;
                }
            }
            int64_t top = e + int64_t(bits);
            if (top > detail::FloatMaxExp) {
                r._form = Infinite;
                return r;
            }
            if (top < detail::FloatMinExp) {
                return r;
            }
            size_t words = low / 64;
            auto s = unsigned(low % 64);
            size_t mn = (bits - low + 63) / 64;
            detail::Result m(mn);
            if (s) {
                size_t avail = n - words;
                Limb* out = m.data();
                for (size_t i = 0; i < mn; ++i) {
                    out[i] = (p[words + i] >> s) | (i + 1 < avail ? p[words + i + 1] << (64 - s) : 0);
                }
            } else {
                sgcl::detail::copy_bytes(m.data(), p + words, mn * sizeof(Limb));
            }
            r._form = Finite;
            r._mantissa = m.finish(mn, false);
            r._exponent = e + int64_t(low);
            return r;
        }
        // the kept bits, one limb of room for the carry
        size_t kn = (bits - drop + 63) / 64 + 1;
        detail::FloatScratch kept(kn);
        Limb* q = kept.get();
        size_t words = drop / 64;
        auto s = unsigned(drop % 64);
        size_t avail = n - words;
        if (s) {
            detail::shift_right(q, p + words, avail, s);
        } else {
            sgcl::detail::copy_bytes(q, p + words, avail * sizeof(Limb));
        }
        for (size_t i = avail; i < kn; ++i) {
            q[i] = 0;
        }
        e += int64_t(drop);
        size_t qn = detail::normalized(q, kn);
        if (increment) {
            detail::add_one(q, q, qn);
            qn = detail::normalized(q, qn + 1);
            if (qn * 64 - size_t(std::countl_zero(q[qn - 1])) > precision) {
                // 2^precision: one bit off, exactly
                detail::shift_right(q, q, qn, 1);
                qn = detail::normalized(q, qn);
                ++e;
            }
        }
        size_t zeros = detail::trailing_zeros(q, qn);
        int64_t top = e + int64_t(qn * 64 - size_t(std::countl_zero(q[qn - 1])));
        if (top > detail::FloatMaxExp) {
            r._form = Infinite;
            return r;
        }
        if (top < detail::FloatMinExp) {
            return r;
        }
        size_t zw = zeros / 64;
        auto zs = unsigned(zeros % 64);
        size_t mn = qn - zw;
        detail::Result m(mn);
        if (zs) {
            detail::shift_right(m.data(), q + zw, mn, zs);
        } else {
            sgcl::detail::copy_bytes(m.data(), q + zw, mn * sizeof(Limb));
        }
        r._form = Finite;
        r._mantissa = m.finish(mn, false);
        r._exponent = e + int64_t(zeros);
        return r;
    }

    big_float big_float::_round(bool negative, big_integer m, int64_t e, bool sticky, uint32_t precision,
                                       rounding mode) {
        big_float r;
        r._precision = precision;
        r._mode = mode;
        r._negative = negative;
        if (m.sign() == 0) {
            if (sticky && mode == rounding::unnecessary) {
                throw domain_error("sgcl::math::big_float: rounding::unnecessary, and the result is not exact");
            }
            return r;   // a zero of the sign
        }
        if (precision == 0) {
            throw invalid_argument("sgcl::math::big_float: a precision of 0 for a value that is not zero");
        }
        size_t bits = m.bit_length();
        if (bits > precision) {
            size_t drop = bits - precision;
            bool half = m.bit(drop - 1);
            bool rest = sticky || (m.trailing_zeros() < drop - 1);
            m = m >> drop;
            e += int64_t(drop);
            int cmp = half ? (rest ? 1 : 0) : -1;
            if (detail::round_away(mode, negative, m.bit(0), cmp, half || rest)) {
                m += 1;
                if (m.bit_length() > precision) {
                    m = m >> 1;
                    ++e;
                }
            }
        } else if (sticky) {
            // a caller that sets sticky gives precision + 2 bits: never here
            if (detail::round_away(mode, negative, m.bit(0), -1, true)) {
                m += 1;
            }
        }
        size_t zeros = m.trailing_zeros();
        if (zeros) {
            m = m >> zeros;
            e += int64_t(zeros);
        }
        int64_t top = e + int64_t(m.bit_length());
        if (top > detail::FloatMaxExp) {
            r._form = Infinite;
            return r;
        }
        if (top < detail::FloatMinExp) {
            return r;
        }
        r._form = Finite;
        r._mantissa = std::move(m);
        r._exponent = e;
        return r;
    }

    big_float::big_float(double value)
    : big_float() {
        if (std::isnan(value)) {
            throw domain_error("sgcl::math::big_float: a NaN is no number");
        }
        _precision = 53;
        _negative = std::signbit(value);
        if (std::isinf(value)) {
            _form = Infinite;
            return;
        }
        if (value == 0) {
            return;
        }
        int e;
        double f = std::frexp(std::fabs(value), &e);
        auto m = uint64_t(std::ldexp(f, 53));
        *this = _round(_negative, big_integer(m), e - 53, false, 53, rounding::half_even);
    }

    big_float::big_float(const big_float& value, uint32_t precision, rounding mode)
    : big_float() {
        if (value._form != Finite) {
            *this = value;
            _precision = precision;
            _mode = mode;
            return;
        }
        *this = _round(value._negative, value._mantissa, value._exponent, false, precision, mode);
    }

    optional<big_float> big_float::_of_fraction(const big_integer& n, const big_integer& d, uint32_t precision,
                                                      rounding mode, bool refuse_inexact) {
        big_integer a = n.abs();
        int64_t shift = int64_t(precision) + 2 + int64_t(d.bit_length()) - int64_t(a.bit_length());
        if (shift < 0) {
            shift = 0;
        }
        auto [q, r] = (a << shift).div_rem(d);
        // inexact: a remainder, or a set bit below the precision's top bits
        if (refuse_inexact && precision != 0
            && (r.sign() != 0 || q.bit_length() - q.trailing_zeros() > precision)) {
            return nullopt;
        }
        return _round(n.sign() < 0, std::move(q), -shift, r.sign() != 0, precision, mode);
    }

    big_float::big_float(const rational& value, uint32_t precision, rounding mode)
    : big_float() {
        const big_integer& n = value.numerator();
        if (n.sign() == 0) {
            _precision = precision;
            _mode = mode;
            return;
        }
        *this = *_of_fraction(n, value.denominator(), precision, mode, false);
    }

    big_float::big_float(const decimal& value, uint32_t precision, rounding mode)
    : big_float() {
        if (value.is_nan()) {
            throw domain_error("sgcl::math::big_float: a NaN is no number");
        }
        if (value.is_infinite()) {
            *this = infinity(value.sign() < 0);
            _precision = precision;
            _mode = mode;
            return;
        }
        *this = big_float(value.to_rational(), precision, mode);
    }

    big_float big_float::_add(const big_float& a, const big_float& b, bool subtract) {
        uint32_t precision = _precision_of(a, b);
        rounding mode = _mode_of(a, b);
        bool nb = b._negative != subtract;
        if (a._form == Infinite || b._form == Infinite) {
            if (a._form == Infinite && b._form == Infinite && a._negative != nb) {
                throw domain_error("sgcl::math::big_float: an infinity less itself is no number");
            }
            big_float r = infinity(a._form == Infinite ? a._negative : nb);
            r._precision = precision;
            r._mode = mode;
            return r;
        }
        if (b._form == Zero) {
            if (a._form == Zero) {
                // -0 + -0 is -0, every other sum of zeros +0 (Go's rule, in
                // every mode; IEEE makes +0 + -0 negative when rounding down)
                big_float r;
                r._precision = precision;
                r._mode = mode;
                r._negative = a._negative && nb;
                return r;
            }
            return big_float(a, precision, mode);
        }
        if (a._form == Zero) {
            big_float r(b, precision, mode);
            r._negative = nb;
            return r;
        }
        // b far below the last bit of a widened to precision + 2 bits: a
        // and a sticky bit (or a minus one and a sticky bit) round as the sum
        auto far = [&](const big_float& x, bool nx, const big_float& y, bool ny) -> optional<big_float> {
            int64_t xbits = int64_t(x._mantissa.bit_length());
            int64_t widen = std::max<int64_t>(0, int64_t(precision) + 2 - xbits);
            int64_t low = x._exponent - widen;
            int64_t top_y = y._exponent + int64_t(y._mantissa.bit_length());
            if (top_y >= low) {
                return nullopt;
            }
            big_integer m = x._mantissa << widen;
            if (nx != ny) {
                m -= 1;
            }
            return _round(nx, std::move(m), low, true, precision, mode);
        };
        int64_t top_a = a._exponent + int64_t(a._mantissa.bit_length());
        int64_t top_b = b._exponent + int64_t(b._mantissa.bit_length());
        if (top_a > top_b) {
            if (auto r = far(a, a._negative, b, nb)) {
                return *r;
            }
        } else if (auto r = far(b, nb, a, a._negative)) {
            return *r;
        }
        // both brought to the lower exponent on limbs, added or the smaller
        // taken from the larger, rounded once
        using detail::Limb;
        int64_t e = std::min(a._exponent, b._exponent);
        size_t an;
        size_t bn;
        Limb ar;
        Limb br;
        const Limb* ap = detail::BigIntAccess::magnitude(a._mantissa, ar, an);
        const Limb* bp = detail::BigIntAccess::magnitude(b._mantissa, br, bn);
        // only the one of the higher exponent moves; the other is read where it is
        uint64_t sa = uint64_t(a._exponent - e);
        uint64_t sb = uint64_t(b._exponent - e);
        bool a_moves = sa != 0;
        const Limb* still = a_moves ? bp : ap;
        size_t still_n = a_moves ? bn : an;
        detail::FloatScratch moved(a_moves ? an + size_t(sa / 64) + 1 : bn + size_t(sb / 64) + 1);
        size_t moved_n = detail::normalized(moved.get(), a_moves ? detail::float_shift_left(moved.get(), ap, an, sa)
                                                                 : detail::float_shift_left(moved.get(), bp, bn, sb));
        const Limb* x = a_moves ? moved.get() : still;
        size_t xn = a_moves ? moved_n : still_n;
        const Limb* y = a_moves ? still : moved.get();
        size_t yn = a_moves ? still_n : moved_n;
        bool nx = a._negative;
        bool ny = nb;
        if (detail::compare(x, xn, y, yn) < 0) {
            std::swap(x, y);
            std::swap(xn, yn);
            std::swap(nx, ny);
        }
        detail::FloatScratch sum(xn + 1);
        size_t sn;
        if (nx == ny) {
            detail::add(sum.get(), x, xn, y, yn);
            sn = xn + 1;
        } else {
            detail::sub(sum.get(), x, xn, y, yn);
            sn = xn;
        }
        sn = detail::normalized(sum.get(), sn);
        if (!sn) {
            big_float r;
            r._precision = precision;
            r._mode = mode;
            r._negative = mode == rounding::floor;
            return r;
        }
        return _round_limbs(nx, sum.get(), sn, e, false, precision, mode);
    }

    big_float operator*(const big_float& a, const big_float& b) {
        uint32_t precision = big_float::_precision_of(a, b);
        rounding mode = big_float::_mode_of(a, b);
        bool negative = a._negative != b._negative;
        if (a._form == big_float::Infinite || b._form == big_float::Infinite) {
            if (a._form == big_float::Zero || b._form == big_float::Zero) {
                throw domain_error("sgcl::math::big_float: zero times an infinity is no number");
            }
            big_float r = big_float::infinity(negative);
            r._precision = precision;
            r._mode = mode;
            return r;
        }
        if (a._form == big_float::Zero || b._form == big_float::Zero) {
            big_float r;
            r._precision = precision;
            r._mode = mode;
            r._negative = negative;
            return r;
        }
        using detail::Limb;
        size_t an;
        size_t bn;
        Limb ar;
        Limb br;
        const Limb* ap = detail::BigIntAccess::magnitude(a._mantissa, ar, an);
        const Limb* bp = detail::BigIntAccess::magnitude(b._mantissa, br, bn);
        detail::FloatScratch product(an + bn);
        if (an >= bn) {
            if (bn == 1) {
                product.get()[an] = detail::mul_1(product.get(), ap, an, bp[0]);
            } else {
                detail::mul(product.get(), ap, an, bp, bn);
            }
        } else if (an == 1) {
            product.get()[bn] = detail::mul_1(product.get(), bp, bn, ap[0]);
        } else {
            detail::mul(product.get(), bp, bn, ap, an);
        }
        return big_float::_round_limbs(negative, product.get(), an + bn, a._exponent + b._exponent, false, precision, mode);
    }

    big_float operator/(const big_float& a, const big_float& b) {
        uint32_t precision = big_float::_precision_of(a, b);
        rounding mode = big_float::_mode_of(a, b);
        bool negative = a._negative != b._negative;
        auto special = [&](big_float::Form form) {
            big_float r;
            r._form = form;
            r._precision = precision;
            r._mode = mode;
            r._negative = negative;
            return r;
        };
        if (a._form == big_float::Zero && b._form == big_float::Zero) {
            throw domain_error("sgcl::math::big_float: zero over zero is no number");
        }
        if (a._form == big_float::Infinite && b._form == big_float::Infinite) {
            throw domain_error("sgcl::math::big_float: an infinity over an infinity is no number");
        }
        if (a._form == big_float::Infinite || b._form == big_float::Zero) {
            return special(big_float::Infinite);
        }
        if (a._form == big_float::Zero || b._form == big_float::Infinite) {
            return special(big_float::Zero);
        }
        int64_t shift = int64_t(precision) + 2 + int64_t(b._mantissa.bit_length()) - int64_t(a._mantissa.bit_length());
        if (shift < 0) {
            shift = 0;
        }
        using detail::Limb;
        size_t an;
        size_t bn;
        Limb ar;
        Limb br;
        const Limb* ap = detail::BigIntAccess::magnitude(a._mantissa, ar, an);
        const Limb* bp = detail::BigIntAccess::magnitude(b._mantissa, br, bn);
        detail::FloatScratch us(an + size_t(shift) / 64 + 1);
        size_t un = detail::normalized(us.get(), detail::float_shift_left(us.get(), ap, an, uint64_t(shift)));
        size_t qn = un - bn + 1;
        detail::FloatScratch qs(qn + 1);
        bool rest;
        if (bn == 1) {
            rest = detail::div_1(qs.get(), us.get(), un, detail::Divisor(bp[0])) != 0;
        } else {
            detail::FloatScratch rs(bn);
            detail::divide(qs.get(), rs.get(), us.get(), un, bp, bn);
            rest = detail::normalized(rs.get(), bn) != 0;
        }
        return big_float::_round_limbs(negative, qs.get(), qn, a._exponent - shift - b._exponent, rest, precision, mode);
    }

    big_float big_float::sqrt() const {
        if (_form == Zero) {
            return *this;
        }
        if (_negative) {
            throw domain_error("sgcl::math::big_float::sqrt: the square root of a negative number");
        }
        if (_form == Infinite) {
            return *this;
        }
        // m·2^e with e even, and room for precision + 2 bits of root
        big_integer m = _mantissa;
        int64_t e = _exponent;
        if (e & 1) {
            m = m << 1;
            --e;
        }
        int64_t root_bits = (int64_t(m.bit_length()) + 1) / 2;
        int64_t shift = std::max<int64_t>(0, int64_t(_precision) + 2 - root_bits);
        m = m << uint64_t(2 * shift);
        e -= 2 * shift;
        big_integer root = m.sqrt();
        bool sticky = root * root != m;
        return _round(false, std::move(root), e / 2, sticky, _precision, _mode);
    }

    int big_float::_compare(const big_float& a, const big_float& b) noexcept {
        auto rank = [](const big_float& x) {
            if (x._form == Infinite) {
                return x._negative ? -2 : 2;
            }
            if (x._form == Zero) {
                return 0;
            }
            return x._negative ? -1 : 1;
        };
        int ra = rank(a);
        int rb = rank(b);
        if (ra != rb) {
            return ra < rb ? -1 : 1;
        }
        if (ra == 0 || ra == 2 || ra == -2) {
            return 0;
        }
        int64_t ta = a._exponent + int64_t(a._mantissa.bit_length());
        int64_t tb = b._exponent + int64_t(b._mantissa.bit_length());
        int c;
        if (ta != tb) {
            c = ta < tb ? -1 : 1;
        } else {
            int64_t e = std::min(a._exponent, b._exponent);
            auto o = (a._mantissa << uint64_t(a._exponent - e)) <=> (b._mantissa << uint64_t(b._exponent - e));
            c = o < 0 ? -1 : o > 0 ? 1 : 0;
        }
        return ra < 0 ? -c : c;
    }

    double big_float::to_double() const noexcept {
        if (_form == Zero) {
            return _negative ? -0.0 : 0.0;
        }
        if (_form == Infinite) {
            return _negative ? -HUGE_VAL : HUGE_VAL;
        }
        // the value in [2^E, 2^(E+1)): 53 bits, or fewer for a subnormal
        int64_t E = exponent() - 1;
        auto inf = _negative ? -HUGE_VAL : HUGE_VAL;
        if (E > 1023) {
            return inf;
        }
        int64_t precision = E >= -1022 ? 53 : E + 1075;
        if (precision <= 0) {
            // below 2^-1074: the smallest subnormal or zero, the half of it a
            // tie to zero (even) unless something lies above the half
            bool above_half = precision == 0 && !(_mantissa.bit_length() == 1);
            double v = above_half ? 0x1p-1074 : 0.0;
            return _negative ? -v : v;
        }
        // rules-lint: ok E5: half_even and a precision of 1 to 53: _round's domain_error cannot come
        big_float r = _round(_negative, _mantissa, _exponent, false, uint32_t(precision), rounding::half_even);
        if (r._form == Zero) {
            return _negative ? -0.0 : 0.0;
        }
        if (r.exponent() - 1 > 1023) {
            return inf;
        }
        double v = std::ldexp(double(*r._mantissa.to_uint64()), int(r._exponent));
        return _negative ? -v : v;
    }

    big_integer big_float::to_big_integer(rounding mode) const {
        if (_form == Infinite) {
            throw domain_error("sgcl::math::big_float::to_big_integer: an infinity is no whole number");
        }
        if (_form == Zero) {
            return big_integer();
        }
        big_integer v;
        if (_exponent >= 0) {
            v = _mantissa << uint64_t(_exponent);
        } else {
            v = detail::round_div(_negative ? -_mantissa : _mantissa, big_integer(1) << uint64_t(-_exponent), mode);
            return v;
        }
        return _negative ? -v : v;
    }

    rational big_float::to_rational() const {
        if (_form == Infinite) {
            throw domain_error("sgcl::math::big_float::to_rational: an infinity is no fraction");
        }
        if (_form == Zero) {
            return rational();
        }
        big_integer m = _negative ? -_mantissa : _mantissa;
        if (_exponent >= 0) {
            return rational(m << uint64_t(_exponent));
        }
        return rational(m, big_integer(1) << uint64_t(-_exponent));
    }

    decimal big_float::to_decimal() const {
        if (_form == Infinite) {
            return _negative ? -decimal::infinity() : decimal::infinity();
        }
        if (_form == Zero) {
            return decimal();
        }
        big_integer m = _negative ? -_mantissa : _mantissa;
        if (_exponent >= 0) {
            return decimal(m << uint64_t(_exponent));
        }
        // m·2^-k = m·5^k / 10^k
        uint64_t k = uint64_t(-_exponent);
        return decimal(m * big_integer(5).pow(int64_t(k)), detail::checked_scale(int64_t(k)));
    }

    namespace detail {
        big_integer float_scaled_floor(const big_integer& a, int64_t twos, int64_t tens, const big_integer& power,
                                              bool& exact) {
            if (tens >= 0) {
                big_integer n = a * power;
                if (twos >= 0) {
                    exact = true;
                    return n << uint64_t(twos);
                }
                auto k = uint64_t(-twos);
                exact = n.trailing_zeros() >= k;
                return n >> k;
            }
            big_integer n = twos > 0 ? a << uint64_t(twos) : a;
            big_integer d = power;
            if (twos < 0) {
                d <<= uint64_t(-twos);
            }
            auto [q, r] = n.div_rem(d);
            exact = r.sign() == 0;
            return q;
        }
    }

    decimal big_float::_shortest() const {
        // the value as M·2^E with M of exactly `precision` bits
        size_t bits = _mantissa.bit_length();
        int64_t pad = int64_t(_precision) - int64_t(bits);
        big_integer M = pad >= 0 ? _mantissa << uint64_t(pad) : _mantissa;
        int64_t E = _exponent - (pad >= 0 ? pad : 0);
        bool power = M == big_integer(1) << uint64_t(_precision - 1);
        // s >= (2 - E)·log10(2) + 1 with a margin for the double's rounding
        int64_t scale = int64_t(std::floor(double(2 - E) * 0.30102999566398120)) + 2;
        // 2X = M·2^(E+1)·10^s, L = (2M - 1)·2^(E-1)·10^s (a quarter,
        // (4M - 1)·2^(E-2)·10^s, for a power of two), U = (2M + 1)·2^(E-1)·10^s
        big_integer p10 = detail::pow10(scale >= 0 ? scale : -scale);
        bool x_exact;
        bool l_exact;
        bool u_exact;
        big_integer X2 = detail::float_scaled_floor(M, E + 1, scale, p10, x_exact);
        big_integer L = power ? detail::float_scaled_floor((M << 2) - 1, E - 2, scale, p10, l_exact)
                              : detail::float_scaled_floor((M << 1) - 1, E - 1, scale, p10, l_exact);
        big_integer U = detail::float_scaled_floor((M << 1) + 1, E - 1, scale, p10, u_exact);
        big_integer X = X2 >> 1u;
        // the fraction of the value below X against a half (below, a half,
        // above), and whether there is none
        bool half = X2.bit(0);
        int fraction_cmp = !half ? -1 : x_exact ? 0 : 1;
        bool fraction_zero = !half && x_exact;
        bool inclusive = !M.bit(0);
        // a whole number d against the ends, which are whole parts L and U
        // and a fraction when not exact: d > the lower end is d > L either
        // way; d >= it is d >= L only when L is exact; d < the upper end is
        // d < U when U is exact and d <= U when not; d <= it is d <= U
        auto inside = [&](const big_integer& d) {
            if (inclusive) {
                return (l_exact ? L <= d : L < d) && d <= U;
            }
            return L < d && (u_exact ? d < U : d <= U);
        };
        // every number between L and U shares the digits L and U begin with:
        // the shortest keeps at least those, and is found a digit further at
        // a time, the nearest of the candidates first
        std::string lt = std::string(L.to_string().as_string_view());
        std::string ut = std::string(U.to_string().as_string_view());
        size_t length = ut.size();
        lt.insert(0, length - lt.size(), '0');
        size_t common = 0;
        while (common < length && lt[common] == ut[common]) {
            ++common;
        }
        // The digits are counted from the value's first one, not from U's:
        // the two numbers of k significant digits nearest the value either
        // side are X cut to k of its digits and that plus a unit (a power of
        // ten when the cut was all nines), so they are the only candidates
        // at k. When U has a digit more than X (the interval holds a power
        // of ten), counting from U made 10^n one digit and every number
        // below it two: 2^63 at 3 bits wrote 1e+19 where 9e+18, one digit
        // too, is nearer (Go's big.Float writes 9e+18). common is 0 then
        // (L has a digit fewer than U too).
        size_t digits = X < detail::pow10(int64_t(length - 1)) ? length - 1 : length;
        for (size_t keep = std::max<size_t>(common, 1); keep <= digits; ++keep) {
            size_t cut = digits - keep;
            big_integer unit = detail::pow10(int64_t(cut));
            auto [q, r] = X.div_rem(unit);
            big_integer down = q * unit;
            big_integer up = down + unit;
            // 2·(r + the fraction) against the unit: with gap = unit - 2r,
            // below when gap >= 2, the fraction against a half when gap is
            // 1, a tie only for no fraction when gap is 0, above past that
            big_integer gap = unit - (r << 1);
            int c = gap > 1 ? -1 : gap == 1 ? fraction_cmp : gap.sign() == 0 ? (fraction_zero ? 0 : 1) : 1;
            bool nearest_up = c > 0 || (c == 0 && q.bit(0));
            const big_integer& first = nearest_up ? up : down;
            const big_integer& second = nearest_up ? down : up;
            if (inside(first)) {
                return decimal(first, detail::checked_scale(scale));
            }
            if (inside(second)) {
                return decimal(second, detail::checked_scale(scale));
            }
        }
        // never here: at the last digit the nearest whole number is within
        // a half of the value, and the interval is wider than that either side
        return decimal(X, detail::checked_scale(scale));
    }

    decimal big_float::_decimal_rounding_as(int64_t s) const {
        int64_t tens = s + 1;
        bool exact;
        big_integer p10 = detail::pow10(tens >= 0 ? tens : -tens);
        big_integer f = detail::float_scaled_floor(_mantissa, _exponent, tens, p10, exact);
        if (exact) {
            return decimal(std::move(f), detail::checked_scale(tens));
        }
        return decimal(f * 10 + 1, detail::checked_scale(tens + 1));
    }

    namespace detail {
        GoDigits go_digits(const decimal& d) {
            GoDigits g;
            if (d.sign() == 0) {
                return g;
            }
            g.digits = std::string(d.unscaled().abs().to_string().as_string_view());
            g.point = int64_t(g.digits.size()) - d.scale();
            while (!g.digits.empty() && g.digits.back() == '0') {
                g.digits.pop_back();
            }
            return g;
        }

        std::string go_format_e(const GoDigits& g, int64_t places) {
            std::string s(1, g.digits.empty() ? '0' : g.digits[0]);
            if (places > 0) {
                s += '.';
                for (int64_t i = 1; i <= places; ++i) {
                    s += size_t(i) < g.digits.size() ? g.digits[size_t(i)] : '0';
                }
            }
            int64_t exp = g.digits.empty() ? 0 : g.point - 1;
            s += exp < 0 ? "e-" : "e+";
            std::string x = std::to_string(exp < 0 ? -exp : exp);
            return s + (x.size() < 2 ? "0" : "") + x;
        }

        std::string go_format_f(const GoDigits& g, int64_t places) {
            std::string s;
            if (g.point > 0) {
                for (int64_t i = 0; i < g.point; ++i) {
                    s += size_t(i) < g.digits.size() ? g.digits[size_t(i)] : '0';
                }
            } else {
                s = "0";
            }
            if (places > 0) {
                s += '.';
                for (int64_t i = 0; i < places; ++i) {
                    int64_t at = g.point + i;
                    s += at >= 0 && size_t(at) < g.digits.size() ? g.digits[size_t(at)] : '0';
                }
            }
            return s;
        }
    }

    string big_float::_text(char format, int digits) const {
        if (format != 'e' && format != 'f' && format != 'g' && format != 'p' && format != 'x') {
            throw invalid_argument("sgcl::math::big_float: a format other than e, f, g, p or x");
        }
        std::string sign = _negative ? "-" : "";
        if (_form == Infinite) {
            return string(_negative ? "-Inf" : "+Inf");
        }
        if (format == 'p') {
            if (_form == Zero) {
                return string(sign + "0");
            }
            // 0x.<the mantissa in hexadecimal, its zeros at the end dropped>p<exp>
            size_t bits = _mantissa.bit_length();
            size_t pad = (4 - bits % 4) % 4;
            std::string hex = std::string((_mantissa << pad).to_string(16).as_string_view());
            while (hex.size() > 1 && hex.back() == '0') {
                hex.pop_back();
            }
            int64_t exp = exponent();
            return string(sign + "0x." + hex + "p" + (exp >= 0 ? "+" : "") + std::to_string(exp));
        }
        if (format == 'x') {
            int64_t exp = 0;
            std::string hex = "0";
            if (_form == Finite) {
                // 1.<hex>p±ee: the first bit before the point, the rest in
                // hexadecimal digits, rounded half-even to `digits` of them
                big_integer m = _mantissa;
                exp = exponent() - 1;
                size_t frac_bits = m.bit_length() - 1;
                if (digits >= 0 && frac_bits > 4 * size_t(digits)) {
                    big_float r = _round(false, m, 0, false, uint32_t(1 + 4 * digits), rounding::half_even);
                    if (r.exponent() > int64_t(m.bit_length())) {
                        ++exp;   // carried up to the next power of two
                    }
                    m = r._mantissa;
                    frac_bits = m.bit_length() - 1;
                }
                size_t want = digits >= 0 ? size_t(digits) : (frac_bits + 3) / 4;
                hex = std::string((m << uint64_t(4 * want - frac_bits)).to_string(16).as_string_view());
            } else if (digits > 0) {
                hex += std::string(size_t(digits), '0');
            }
            std::string s = sign + "0x" + hex.substr(0, 1);
            if (hex.size() > 1) {
                s += "." + hex.substr(1);
            }
            std::string x = std::to_string(exp < 0 ? -exp : exp);
            return string(s + "p" + (exp < 0 ? "-" : "+") + (x.size() < 2 ? "0" : "") + x);
        }
        // the decimal formats, as Go's Text writes them: the shortest digits
        // that read back for -1, the exact value rounded half-even otherwise
        bool shortest = digits < 0;
        decimal d;
        if (_form != Zero) {
            if (shortest) {
                d = _shortest();
            } else if (format == 'f') {
                d = _decimal_rounding_as(digits);   // rescaled to `digits` places below
            } else {
                // rounded below to k significant digits: to the scale k - 1 -
                // the place of the first digit, which is at least the place of
                // 2^(top - 1) less one (the double's rounding taken up by it)
                int64_t k = format == 'e' ? int64_t(digits) + 1 : std::max<int64_t>(digits, 1);
                int64_t top = _exponent + int64_t(_mantissa.bit_length());
                int64_t first = int64_t(std::floor(double(top - 1) * 0.30102999566398120)) - 1;
                d = _decimal_rounding_as(k - 1 - first);
            }
        }
        detail::GoDigits g;
        if (format == 'e') {
            if (!shortest && d.sign() != 0) {
                d = d.round_precision(digits + 1);
            }
            g = detail::go_digits(d);
            return string(sign + detail::go_format_e(g, shortest ? std::max<int64_t>(int64_t(g.digits.size()) - 1, 0) : digits));
        }
        if (format == 'f') {
            if (!shortest) {
                d = d.rescale(digits);
            }
            g = detail::go_digits(d);
            int64_t places = shortest ? std::max<int64_t>(int64_t(g.digits.size()) - g.point, 0) : digits;
            return string(sign + detail::go_format_f(g, places));
        }
        int64_t precision = digits;
        if (shortest) {
            g = detail::go_digits(d);
            precision = int64_t(g.digits.size());
        } else {
            if (precision == 0) {
                precision = 1;
            }
            if (d.sign() != 0) {
                d = d.round_precision(int32_t(precision));
            }
            g = detail::go_digits(d);
        }
        int64_t count = int64_t(g.digits.size());
        int64_t eprec = precision;
        if (eprec > count && count >= g.point) {
            eprec = count;
        }
        if (shortest) {
            eprec = 6;
        }
        int64_t exp = g.point - 1;
        if (exp < -4 || exp >= eprec) {
            if (precision > count) {
                precision = count;
            }
            return string(sign + detail::go_format_e(g, std::max<int64_t>(precision - 1, 0)));
        }
        if (precision > g.point) {
            precision = count;
        }
        return string(sign + detail::go_format_f(g, std::max<int64_t>(precision - g.point, 0)));
    }

    string big_float::to_string() const {
        if (_form == Infinite) {
            return string(_negative ? "-Inf" : "+Inf");
        }
        if (_form == Zero) {
            return string(_negative ? "-0" : "0");
        }
        // the shortest digits, plain but for an exponent below -4 or of 21
        // and more (Go's String chooses at 6)
        detail::GoDigits g = detail::go_digits(_shortest());
        int64_t count = int64_t(g.digits.size());
        int64_t exp = g.point - 1;
        std::string text = exp < -4 || exp >= 21 ? detail::go_format_e(g, count - 1)
                                                 : detail::go_format_f(g, std::max<int64_t>(count - g.point, 0));
        return string((_negative ? "-" : "") + text);
    }

    namespace detail {
        string c_hex(const string& go) {
            std::string s(go.data(), go.size());
            size_t p = s.rfind('p');
            if (p != std::string::npos && p + 3 < s.size() && s[p + 2] == '0') {
                s.erase(p + 2, 1);
            }
            return string(s);
        }
    }

    expected<big_float, parse_error> big_float::parse(string_view text, uint32_t precision, rounding mode) {
        return _parse(text, precision, mode);
    }

    expected<big_float, parse_error> big_float::_parse(string_view text, uint32_t precision, rounding mode) {
        std::string_view t = text;
        size_t at = 0;
        bool negative = false;
        if (!t.empty() && (t[0] == '+' || t[0] == '-')) {
            negative = t[0] == '-';
            at = 1;
        }
        // Inf and Infinity, any case
        auto word = [&](std::string_view w) {
            if (t.size() - at != w.size()) {
                return false;
            }
            for (size_t i = 0; i < w.size(); ++i) {
                if ((t[at + i] | 0x20) != w[i]) {
                    return false;
                }
            }
            return true;
        };
        if (word("inf") || word("infinity")) {
            big_float f = infinity(negative);
            f._precision = precision;
            f._mode = mode;
            return f;
        }
        // hexadecimal: 0x, hex digits with a point, an optional p exponent
        if (t.size() - at > 2 && t[at] == '0' && (t[at + 1] | 0x20) == 'x') {
            using Reason = parse_error::Reason;
            size_t i = at + 2;
            std::string digits;
            int64_t fraction = 0;
            bool point = false;
            for (; i < t.size(); ++i) {
                char c = t[i];
                if (c == '.' && !point) {
                    point = true;
                    continue;
                }
                if (detail::digit_value(c) >= 16) {
                    break;
                }
                digits += c;
                fraction += point;
            }
            if (digits.empty()) {
                return unexpected<parse_error>(parse_error(Reason::no_digits, i, 16));
            }
            int64_t exponent = 0;
            if (i < t.size() && (t[i] | 0x20) == 'p') {
                size_t first = ++i;
                bool exponent_negative = false;
                if (i < t.size() && (t[i] == '+' || t[i] == '-')) {
                    exponent_negative = t[i] == '-';
                    ++i;
                }
                size_t digit_first = i;
                for (; i < t.size() && t[i] >= '0' && t[i] <= '9'; ++i) {
                    exponent = std::min<int64_t>(exponent * 10 + (t[i] - '0'), int64_t(1) << 40);
                }
                if (digit_first == i) {
                    return unexpected<parse_error>(parse_error(i < t.size() ? Reason::invalid_digit : Reason::no_digits, i, 10));
                }
                if (exponent > detail::FloatMaxTextExponent) {
                    return unexpected<parse_error>(parse_error(Reason::exponent_out_of_range, first, 2));
                }
                if (exponent_negative) {
                    exponent = -exponent;
                }
            }
            if (i < t.size()) {
                return unexpected<parse_error>(parse_error(Reason::invalid_digit, i, 16));
            }
            big_integer m = *big_integer::parse(digits, 16);
            if (m.sign() == 0) {
                big_float f;
                f._precision = precision;
                f._mode = mode;
                f._negative = negative;
                return f;
            }
            if (precision == 0) {
                throw invalid_argument("sgcl::math::big_float: a precision of 0 for a value that is not zero");
            }
            if (mode == rounding::unnecessary && m.bit_length() - m.trailing_zeros() > precision) {
                return unexpected<parse_error>(parse_error(Reason::inexact, t.size(), 16));
            }
            return _round(negative, std::move(m), exponent - 4 * fraction, false, precision, mode);
        }
        // decimal: read exactly as a fraction and rounded once — the
        // fraction as read, without rational's reduction to lowest terms,
        // which the division does not need
        auto parts = rational::_read(text);
        if (!parts) {
            return unexpected<parse_error>(parts.error());
        }
        const big_integer& n = parts->numerator;
        if (n.sign() == 0) {
            big_float f;
            f._precision = precision;
            f._mode = mode;
            f._negative = negative;
            return f;
        }
        big_integer d = parts->scale ? detail::pow10(parts->scale) : parts->denominator;
        auto f = _of_fraction(n, d, precision, mode, mode == rounding::unnecessary);
        if (!f) {
            return unexpected<parse_error>(parse_error(parse_error::Reason::inexact, t.size(), 10));
        }
        return *f;
    }

    void format_value(txt::format_sink& out, const big_float& v, const txt::format_spec& spec) {
        if (v.is_infinite()) {
            string text = v.to_string();   // "+Inf", "-Inf": the sign their own
            txt::detail::put_padded(out, {text.data(), text.size()}, spec, {}, '>');
            return;
        }
        char type = spec.type ? spec.type : 'g';
        string text = !spec.type && spec.precision < 0 ? v.abs().to_string()
                    : type == 'a' ? detail::c_hex(v.abs()._text('x', spec.precision))
                                  : v.abs()._text(type, spec.precision);
        char head[1];
        size_t head_size = 0;
        if (v.signbit()) {
            head[head_size++] = '-';
        } else if (spec.sign == '+' || spec.sign == ' ') {
            head[head_size++] = spec.sign;
        }
        txt::detail::put_padded(out, {text.data(), text.size()}, spec, {head, head_size}, '>');
    }
}

namespace sgcl::inline v1::math {
    big_float::big_float(const big_integer& value) noexcept
    : big_float(value, uint32_t(std::max<size_t>(64, std::min<size_t>(value.bit_length(), MaxPrecision))),
                rounding::half_even) {
    }

    std::weak_ordering operator<=>(const big_float& a, const big_float& b) noexcept {
        int c = big_float::_compare(a, b);
        return c < 0 ? std::weak_ordering::less : c > 0 ? std::weak_ordering::greater : std::weak_ordering::equivalent;
    }

    big_float::big_float(const big_integer& value, uint32_t precision, rounding mode)
    : big_float() {
        *this = _round(value.sign() < 0, value.abs(), 0, false, precision, mode);
    }

    big_float::big_float(double value, uint32_t precision, rounding mode)
    : big_float(big_float(value), precision, mode) {
    }
}

namespace sgcl::inline v1::math {
    std::ostream& operator<<(std::ostream& os, const big_float& v) {
        auto s = v.to_string();
        return os << std::string_view(s.data(), s.size());
    }
}

size_t std::hash<sgcl::math::big_float>::operator()(const sgcl::math::big_float& v) const noexcept {
    if (v._form != sgcl::math::big_float::Finite) {
        return v._form == sgcl::math::big_float::Zero ? 0 : (v._negative ? 1 : 2);
    }
    size_t h = std::hash<sgcl::math::big_integer>()(v._mantissa);
    h ^= size_t(v._exponent) * 0x9e3779b97f4a7c15ull + (v._negative ? 0x5bd1e995 : 0);
    return h;
}
