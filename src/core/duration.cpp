//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/duration.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace sgcl::inline v1 {
    namespace detail {
        uint64_t duration_unit(const char* s, size_t n) noexcept {
            auto is = [&](const char* unit, size_t length) {
                return n == length && std::char_traits<char>::compare(s, unit, length) == 0;
            };
            if (is("ns", 2)) {
                return 1;
            }
            if (is("us", 2) || is("\xC2\xB5s", 3) || is("\xCE\xBCs", 3)) {   // us, µs (micro sign), μs (Greek mu)
                return 1000;
            }
            if (is("ms", 2)) {
                return 1000000;
            }
            if (is("s", 1)) {
                return 1000000000;
            }
            if (is("m", 1)) {
                return 60000000000;
            }
            if (is("h", 1)) {
                return 3600000000000;
            }
            return 0;
        }
    }

    expected<duration, duration_error> duration::parse(string_view text) noexcept {
        constexpr uint64_t Limit = uint64_t(1) << 63;   // the magnitude of the smallest duration
        const char* s = text.data();
        size_t n = text.size();
        size_t i = 0;
        bool negative = false;
        if (i < n && (s[i] == '-' || s[i] == '+')) {
            negative = s[i] == '-';
            ++i;
        }
        if (i == n) {
            return unexpected(duration_error("a number expected", i));
        }
        if (n - i == 1 && s[i] == '0') {
            return duration();
        }
        auto is_digit = [](char c) { return c >= '0' && c <= '9'; };
        uint64_t total = 0;
        while (i < n) {
            size_t start = i;
            uint64_t whole = 0;
            bool digits = false;
            while (i < n && is_digit(s[i])) {
                uint64_t d = static_cast<uint64_t>(s[i] - '0');
                if (whole > (Limit - d) / 10) {
                    return unexpected(duration_error("out of range: a duration is at most about 292 years", start));
                }
                whole = whole * 10 + d;
                digits = true;
                ++i;
            }
            size_t fraction_begin = i;
            size_t fraction_end = i;
            if (i < n && s[i] == '.') {
                fraction_begin = ++i;
                while (i < n && is_digit(s[i])) {
                    ++i;
                }
                fraction_end = i;
            }
            if (!digits && fraction_begin == fraction_end) {
                return unexpected(duration_error("a number expected", start));
            }
            size_t unit_begin = i;
            while (i < n && s[i] != '.' && !is_digit(s[i])) {
                ++i;
            }
            if (unit_begin == i) {
                return unexpected(duration_error("a unit expected: ns, us, ms, s, m or h", i));
            }
            uint64_t unit = detail::duration_unit(s + unit_begin, i - unit_begin);
            if (unit == 0) {
                return unexpected(duration_error("an unknown unit: ns, us, ms, s, m or h expected", unit_begin));
            }
            if (whole > Limit / unit) {
                return unexpected(duration_error("out of range: a duration is at most about 292 years", start));
            }
            // The fraction exactly, from its last digit to its first: each
            // step is the floor of (digit * unit + what came after) / 10,
            // and a floor of a sum with a floor inside is the floor of the
            // exact sum, so the result is 0.ddd... * unit truncated,
            // whatever the number of digits
            uint64_t part = 0;
            for (size_t j = fraction_end; j != fraction_begin; --j) {
                part = (static_cast<uint64_t>(s[j - 1] - '0') * unit + part) / 10;
            }
            uint64_t value = whole * unit + part;   // at most 2^63 + unit: no wrap
            if (value > Limit || total > Limit - value) {
                return unexpected(duration_error("out of range: a duration is at most about 292 years", start));
            }
            total += value;
        }
        if (!negative && total == Limit) {
            return unexpected(duration_error("out of range: a duration is at most about 292 years", 0));
        }
        return _signed(total, negative);
    }

    char* detail::write_decimal(char* out, uint64_t u, int digits) noexcept {
        uint64_t scale = 1;
        for (int i = 0; i < digits; ++i) {
            scale *= 10;
        }
        uint64_t whole = u / scale;
        uint64_t fraction = u % scale;
        char buffer[20];
        int n = 0;
        do {
            buffer[n++] = static_cast<char>('0' + whole % 10);
            whole /= 10;
        } while (whole != 0);
        while (n != 0) {
            *out++ = buffer[--n];
        }
        if (fraction != 0) {
            while (fraction % 10 == 0) {
                fraction /= 10;
                --digits;
            }
            *out++ = '.';
            for (int i = digits - 1; i >= 0; --i) {
                out[i] = static_cast<char>('0' + fraction % 10);
                fraction /= 10;
            }
            out += digits;
        }
        return out;
    }

    string duration::to_string() const noexcept {
        if (_ns == 0) {
            return "0s";
        }
        char text[32];   // the longest, the smallest duration: "-2562047h47m16.854775808s", 25 bytes
        char* out = text;
        if (_ns < 0) {
            *out++ = '-';
        }
        uint64_t u = _magnitude(_ns);
        if (u < 1000) {
            out = detail::write_decimal(out, u, 0);
            *out++ = 'n';
        } else if (u < 1000000) {
            out = detail::write_decimal(out, u, 3);
            *out++ = '\xC2';   // µ, the micro sign, as Go writes it
            *out++ = '\xB5';
        } else if (u < 1000000000) {
            out = detail::write_decimal(out, u, 6);
            *out++ = 'm';
        } else {
            uint64_t seconds = u / 1000000000;
            uint64_t hours = seconds / 3600;
            uint64_t minutes = seconds / 60 % 60;
            if (hours != 0) {
                out = detail::write_decimal(out, hours, 0);
                *out++ = 'h';
            }
            if (hours != 0 || minutes != 0) {
                out = detail::write_decimal(out, minutes, 0);
                *out++ = 'm';
            }
            out = detail::write_decimal(out, (seconds % 60) * 1000000000 + u % 1000000000, 9);
        }
        *out++ = 's';
        return string(text, static_cast<size_t>(out - text));
    }
}
