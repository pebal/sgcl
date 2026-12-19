//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/detail/convert.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/math/detail/convert.h>
#include <sgcl/math/detail/limb.h>
#include <sgcl/math/detail/nat.h>
#include <src/math/detail/div.h>
#include <src/math/detail/mul.h>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::math::detail {
    void grow_powers(Powers& powers, Chunk c, size_t count) noexcept {
        if (powers.empty()) {
            powers.push_back({c.power});
        }
        while (powers.size() < count) {
            const auto& p = powers.back();
            std::vector<Limb> sq(2 * p.size());
            mul(sq.data(), p.data(), p.size(), p.data(), p.size());
            sq.resize(normalized(sq.data(), sq.size()));
            powers.push_back(std::move(sq));
        }
    }

    void write_small(char* end, size_t width, const Limb* x, size_t xn, Chunk c, const Divisor& dv, unsigned base) noexcept {
        Scratch s(xn);
        Limb* w = s.get();
        sgcl::detail::copy_bytes(w, x, xn * sizeof(Limb));
        size_t m = normalized(w, xn);
        char* at = end;
        char* first = end - width;
        while (m) {
            Limb rem = div_1(w, w, m, dv);
            m = normalized(w, m);
            if (base == 10) {
                // the divisor a constant, which the compiler turns into a
                // multiplication: a division by a base known only at run
                // time is the processor's divide, nineteen of them a chunk
                for (unsigned d = 0; d < 19 && at > first; ++d) {
                    *--at = char('0' + rem % 10);
                    rem /= 10;
                }
                continue;
            }
            for (unsigned d = 0; d < c.digits && at > first; ++d) {
                *--at = Digits[rem % base];
                rem /= base;
            }
        }
        while (at > first) {
            *--at = '0';
        }
    }

    void write_small_pair(char* end1, size_t width1, const Limb* x1, size_t xn1, char* end2, size_t width2, const Limb* x2,
                                 size_t xn2, Chunk c, const Divisor& dv, unsigned base) noexcept {
        Scratch s1(xn1);
        Scratch s2(xn2);
        Limb* w1 = s1.get();
        Limb* w2 = s2.get();
        sgcl::detail::copy_bytes(w1, x1, xn1 * sizeof(Limb));
        sgcl::detail::copy_bytes(w2, x2, xn2 * sizeof(Limb));
        size_t m1 = normalized(w1, xn1);
        size_t m2 = normalized(w2, xn2);
        char* at1 = end1;
        char* at2 = end2;
        char* first1 = end1 - width1;
        char* first2 = end2 - width2;
        auto put = [&](char*& at, char* first, Limb rem) {
            for (unsigned d = 0; d < c.digits && at > first; ++d) {
                *--at = Digits[rem % base];
                rem /= base;
            }
        };
        while (m1 && m2) {
            // the longer's top limbs alone, then both chains in step
            Limb* a = w1;
            Limb* b = w2;
            size_t an = m1;
            size_t bn = m2;
            bool swapped = an < bn;
            if (swapped) {
                std::swap(a, b);
                std::swap(an, bn);
            }
            Limb ra = 0;
            Limb rb = 0;
            for (size_t i = an; i > bn;) {
                --i;
                a[i] = dv.divide(ra, a[i], ra);
            }
            for (size_t i = bn; i-- > 0;) {
                a[i] = dv.divide(ra, a[i], ra);
                b[i] = dv.divide(rb, b[i], rb);
            }
            Limb r1 = swapped ? rb : ra;
            Limb r2 = swapped ? ra : rb;
            m1 = normalized(w1, m1);
            m2 = normalized(w2, m2);
            if (base == 10) {
                for (unsigned d = 0; d < 19; ++d) {
                    if (at1 > first1) {
                        *--at1 = char('0' + r1 % 10);
                    }
                    if (at2 > first2) {
                        *--at2 = char('0' + r2 % 10);
                    }
                    r1 /= 10;
                    r2 /= 10;
                }
            } else {
                put(at1, first1, r1);
                put(at2, first2, r2);
            }
        }
        // the shorter is done: the rest of the other alone
        write_small(at1, size_t(at1 - first1), w1, m1, c, dv, base);
        write_small(at2, size_t(at2 - first2), w2, m2, c, dv, base);
    }

    void write_digits(char* end, const Limb* x, size_t xn, size_t level, const Powers& powers, Chunk c, const Divisor& dv, unsigned base) noexcept {
        xn = normalized(x, xn);
        size_t width = size_t(c.digits) << level;
        if (!level || xn < std::max<size_t>(thresholds.to_string, 2)) {
            write_small(end, width, x, xn, c, dv, base);
            return;
        }
        const auto& p = powers[level - 1];
        size_t pn = p.size();
        size_t half = width / 2;
        if (compare(x, xn, p.data(), pn) < 0) {
            write_digits(end, x, xn, level - 1, powers, c, dv, base);
            sgcl::detail::fill_bytes(end - width, '0', half);
            return;
        }
        size_t qn = xn - pn + 1;
        Scratch qs(qn);
        Scratch rs(pn);
        if (pn == 1) {
            rs.get()[0] = div_1(qs.get(), x, xn, Divisor(p[0]));
        } else {
            divide(qs.get(), rs.get(), x, xn, p.data(), pn);
        }
        size_t t = std::max<size_t>(thresholds.to_string, 2);
        if (!dv.shift && (level == 1 || (normalized(rs.get(), pn) < t && normalized(qs.get(), qn) < t))) {
            write_small_pair(end, half, rs.get(), pn, end - half, half, qs.get(), qn, c, dv, base);
            return;
        }
        write_digits(end, rs.get(), pn, level - 1, powers, c, dv, base);
        write_digits(end - half, qs.get(), qn, level - 1, powers, c, dv, base);
    }

    void append_digits(std::string& out, const Limb* a, size_t n, unsigned base) noexcept {
        if (!n) {
            out += '0';
            return;
        }
        size_t start = out.size();
        if (unsigned k = power_of_two_bits(base)) {
            size_t bits = n * 64 - size_t(std::countl_zero(a[n - 1]));
            out.resize(start + max_digits(bits, base));
            char* to = out.data() + start;
            char* at = to;   // the digits least significant first, reversed at the end
            Limb mask = (Limb(1) << k) - 1;
            for (size_t bit = 0; bit < bits; bit += k) {
                size_t i = bit / 64;
                unsigned o = unsigned(bit % 64);
                Limb d = a[i] >> o;
                if (o + k > 64 && i + 1 < n) {
                    d |= a[i + 1] << (64 - o);
                }
                *at++ = Digits[d & mask];
            }
            std::reverse(to, at);
            out.resize(size_t(at - out.data()));
            return;
        }
        Chunk c = chunk_of(base);
        Divisor dv(c.power);
        size_t width;
        char* to;
        if (n < std::max<size_t>(thresholds.to_string, 2)) {
            size_t bits = n * 64 - size_t(std::countl_zero(a[n - 1]));
            width = (max_digits(bits, base) + c.digits - 1) / c.digits * c.digits;
            out.resize(start + width);
            to = out.data() + start;
            write_small(to + width, width, a, n, c, dv, base);
        } else {
            // The level whose power is above the number: P_level has at
            // least 2·|P_(level-1)| - 1 limbs
            Powers powers;
            grow_powers(powers, c, 1);
            while (2 * powers.back().size() < n + 2) {
                grow_powers(powers, c, powers.size() + 1);
            }
            size_t level = powers.size();
            width = size_t(c.digits) << level;
            out.resize(start + width);
            to = out.data() + start;
            write_digits(to + width, a, n, level, powers, c, dv, base);
        }
        size_t zeros = 0;
        while (zeros + 1 < width && to[zeros] == '0') {
            ++zeros;
        }
        out.erase(start, zeros);
    }

    size_t read_small(Limb* r, const char* p, size_t n, Chunk c, unsigned base) noexcept {
        size_t len = 0;
        size_t first = n % c.digits ? n % c.digits : c.digits;
        size_t at = 0;
        for (size_t take = first; at < n; at += take, take = c.digits) {
            Limb chunk = 0;
            Limb scale = 1;
            for (size_t j = at; j < at + take; ++j) {
                chunk = chunk * base + digit_value(p[j]);
                scale *= base;
            }
            // r = r * scale + chunk
            Limb carry = mul_1(r, r, len, scale);
            if (carry) {
                r[len++] = carry;
            }
            for (size_t i = 0; chunk && i < len; ++i) {
                Limb s = r[i] + chunk;
                chunk = s < chunk;
                r[i] = s;
            }
            if (chunk) {
                r[len++] = chunk;
            }
        }
        return len;
    }

    size_t read_part(Limb* r, const char* p, size_t n, size_t level, const Powers& powers, Chunk c, unsigned base) noexcept {
        if (n < std::max<size_t>(thresholds.parse, 2) * c.digits) {
            return read_small(r, p, n, c, base);
        }
        size_t low = size_t(c.digits) << level;
        if (n <= low) {
            return read_part(r, p, n, level - 1, powers, c, base);
        }
        size_t high = n - low;
        Scratch hs(max_limbs(high, base));
        Scratch ls(max_limbs(low, base));
        size_t hn = read_part(hs.get(), p, high, level - 1, powers, c, base);
        size_t ln = read_part(ls.get(), p + high, low, level - 1, powers, c, base);
        if (!hn) {
            sgcl::detail::copy_bytes(r, ls.get(), ln * sizeof(Limb));
            return ln;
        }
        const auto& power = powers[level];
        size_t tn = hn + power.size();
        Scratch ts(tn);
        Limb* t = ts.get();
        mul(t, hs.get(), hn, power.data(), power.size());
        Limb carry = add_in(t, tn, ls.get(), ln);
        assert(!carry);
        (void)carry;
        tn = normalized(t, tn);
        sgcl::detail::copy_bytes(r, t, tn * sizeof(Limb));
        return tn;
    }

    size_t read_digits(Limb* r, const char* p, size_t n, unsigned base) noexcept {
        if (unsigned k = power_of_two_bits(base)) {
            size_t limbs = (n * k + 63) / 64;
            sgcl::detail::fill_bytes(r, 0, limbs * sizeof(Limb));
            size_t bit = 0;
            for (size_t j = n; j-- > 0; bit += k) {
                Limb d = digit_value(p[j]);
                size_t i = bit / 64;
                unsigned o = unsigned(bit % 64);
                r[i] |= d << o;
                if (o + k > 64) {
                    r[i + 1] |= d >> (64 - o);
                }
            }
            return normalized(r, limbs);
        }
        Chunk c = chunk_of(base);
        if (n < std::max<size_t>(thresholds.parse, 2) * c.digits) {
            return read_small(r, p, n, c, base);
        }
        size_t level = 0;
        while ((size_t(c.digits) << (level + 1)) < n) {
            ++level;
        }
        Powers powers;
        grow_powers(powers, c, level + 1);
        return read_part(r, p, n, level, powers, c, base);
    }
}
