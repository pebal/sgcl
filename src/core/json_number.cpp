//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/json_number.h (DESIGN 570: the compiled library; tools/move_bodies.py;
// here, not in src/core/detail, which is the engine's unit)
#include <sgcl/core/detail/json_number.h>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::detail {
    Decimal decimal_of(std::string_view lit) noexcept {
        Decimal d;
        size_t i = 0;
        if (i < lit.size() && lit[i] == '-') {
            d.negative = true;
            ++i;
        }
        size_t s = i;
        while (i < lit.size() && is_digit(lit[i])) {
            ++i;
        }
        d.integer = lit.substr(s, i - s);
        if (i < lit.size() && lit[i] == '.') {
            s = ++i;
            while (i < lit.size() && is_digit(lit[i])) {
                ++i;
            }
            d.fraction = lit.substr(s, i - s);
        }
        if (i < lit.size() && (lit[i] == 'e' || lit[i] == 'E')) {
            ++i;
            bool minus = false;
            if (lit[i] == '+' || lit[i] == '-') {
                minus = lit[i] == '-';
                ++i;
            }
            int64_t e = 0;
            for (; i < lit.size(); ++i) {
                if (e < (int64_t(1) << 40)) {
                    e = e * 10 + (lit[i] - '0');
                }
            }
            d.exponent = minus ? -e : e;
        }
        return d;
    }

    bool underflows(std::string_view lit) noexcept {
        Decimal d = decimal_of(lit);
        std::string_view a = d.integer;
        while (!a.empty() && a.front() == '0') {
            a.remove_prefix(1);
        }
        int64_t magnitude;
        if (!a.empty()) {
            magnitude = int64_t(a.size()) + d.exponent;
        } else {
            size_t zeros = 0;
            while (zeros < d.fraction.size() && d.fraction[zeros] == '0') {
                ++zeros;
            }
            if (zeros == d.fraction.size()) {
                return true;   // zero itself
            }
            magnitude = d.exponent - int64_t(zeros);
        }
        return magnitude <= 0;
    }

    double float_as_written(float f) noexcept {
        char buf[32];
        // scientific: the plain form writes an integer's every digit
        // (-466428832, where the shortest are -4.6642883e+08)
        auto r = std::to_chars(buf, buf + sizeof buf, f, std::chars_format::scientific);
        return floating_of<double>(std::string_view(buf, size_t(r.ptr - buf))).value_or(double(f));
    }
}
