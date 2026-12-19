//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/time/datetime.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::time {
    datetime datetime::round(duration step) const noexcept {
        int64_t d = step.nanoseconds();
        if (d <= 0) {
            return *this;
        }
        int64_t r = _remainder(d);
        if (uint64_t(r) + uint64_t(r) < uint64_t(d)) {
            int64_t down;
            if (__builtin_sub_overflow(_ns, r, &down)) {
                down = INT64_MIN;
            }
            return _of(down, _zone);
        }
        int64_t up;
        if (__builtin_add_overflow(_ns, d - r, &up)) {
            up = INT64_MAX;   // the next step is past the range: its end
        }
        return _of(up, _zone);
    }

    optional<datetime> zone::previous_transition(const datetime& t) const noexcept {
        // Strictly before t: a change at t's own second counts when t is
        // past its start
        int64_t s = t._seconds();
        int64_t from = t._ns == detail::to_nanos(s, 0) ? s : s + 1;
        auto c = detail::ZoneAccess::previous_change(detail::ZoneAccess::data(*this), from);
        if (!c) {
            return nullopt;
        }
        int64_t ns = detail::to_nanos(*c, 0);
        if (ns == INT64_MAX || ns == INT64_MIN) {
            return nullopt;
        }
        return datetime::_of(ns, *this);
    }

    namespace detail {
        char* put_digits(char* out, int64_t v, int width) noexcept {
            for (int i = width - 1; i >= 0; --i) {
                out[i] = char('0' + v % 10);
                v /= 10;
            }
            return out + width;
        }
    }

    string datetime::to_string() const noexcept {
        char text[40];
        char* out = text;
        time::date d = date();
        int y = d.year();
        if (y < 0) {
            *out++ = '-';
            y = -y;
        }
        out = detail::put_digits(out, y, 4);
        *out++ = '-';
        out = detail::put_digits(out, int(d.month()), 2);
        *out++ = '-';
        out = detail::put_digits(out, d.day(), 2);
        *out++ = 'T';
        int64_t s = _second_of_day();
        out = detail::put_digits(out, s / 3600, 2);
        *out++ = ':';
        out = detail::put_digits(out, s / 60 % 60, 2);
        *out++ = ':';
        out = detail::put_digits(out, s % 60, 2);
        int64_t fraction = _fraction();
        if (fraction) {
            int digits = 9;
            while (fraction % 10 == 0) {
                fraction /= 10;
                --digits;
            }
            *out++ = '.';
            out = detail::put_digits(out, fraction, digits);
        }
        int32_t offset = _offset();
        if (offset == 0) {
            *out++ = 'Z';
        } else {
            *out++ = offset < 0 ? '-' : '+';
            int32_t a = offset < 0 ? -offset : offset;
            out = detail::put_digits(out, a / 3600, 2);
            *out++ = ':';
            out = detail::put_digits(out, a / 60 % 60, 2);
        }
        return string(text, size_t(out - text));
    }
}
