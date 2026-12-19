//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/relative_time.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/detail/cldr.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/number.h>
#include <sgcl/txt/relative_time.h>
#include <src/txt/detail/cldr_relative.h>
#include <sgcl/txt/plural.h>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::txt {
    namespace detail::cldr {
        string relative(double value, time_unit unit, const locale& l, const relative_options& o) {
            uint16_t index = locale_index(l);
            uint32_t block = RelativeLocales[RelativeLocale[index] * RelativeLocalesWidth
                                             + uint32_t(o.width) * 8 + uint32_t(unit)];
            auto slot = [&](uint32_t k) {
                return RelativeTexts[sparse(RelativeBlocks, RelativeBlocksStart, block, k)];
            };
            if (!o.numeric && value > -2.1 && value < 2.1 && !std::isnan(value)) {
                double x100 = value * 100.0;
                int k = int(x100 < 0 ? x100 - 0.5 : x100 + 0.5);
                if (k % 100 == 0) {
                    std::string_view word = slot(uint32_t(k / 100 + 2));
                    if (!word.empty()) {
                        return string(word);
                    }
                }
            }
            bool past = value < 0 || (value == 0 && std::signbit(value));
            double magnitude = std::fabs(value);
            number_format digits(l);
            char room[96];
            size_t written;
            plural category;
            if (magnitude < 1e15 && magnitude == std::floor(magnitude)) {
                // a whole number, as it nearly always is: its form from the
                // integer
                int64_t whole = int64_t(magnitude);
                written = digits.format_to(span<char>(room, sizeof room), whole);
                category = plural_of(whole, l);
            } else if (!std::isfinite(magnitude)) {
                // an infinity and NaN are other, as ICU has them (their text,
                // ∞ or NaN, would read as 0: "dans ∞ jour")
                written = digits.format_to(span<char>(room, sizeof room), magnitude);
                category = plural::other;
            } else {
                // the form of the number as written, three fraction digits
                // at most (1.5 is not 1)
                written = digits.format_to(span<char>(room, sizeof room), magnitude);
                number_options plain;
                plain.grouping = false;
                category = plural_of(number_format(locale(), plain).format(magnitude), l);
            }
            string long_number;
            std::string_view n(room, written < sizeof room ? written : sizeof room);
            if (written > sizeof room) {
                long_number = digits.format(magnitude);   // 1e300 days: written again whole
                n = long_number.as_string_view();
            }
            uint32_t base = 5 + (past ? 6 : 0);
            std::string_view pattern = slot(base + uint32_t(category));
            if (pattern.empty()) {
                pattern = slot(base + 5);
            }
            size_t at = pattern.find("{0}");
            if (at == std::string_view::npos) {
                return string(pattern);
            }
            size_t total = pattern.size() - 3 + n.size();
            return sgcl::detail::StringAccess::bounded<string>(total, [&](char* out) {
                size_t k = 0;
                for (size_t i = 0; i < at; ++i) {
                    out[k++] = pattern[i];
                }
                for (char c : n) {
                    out[k++] = c;
                }
                for (size_t i = at + 3; i < pattern.size(); ++i) {
                    out[k++] = pattern[i];
                }
                return k;
            });
        }
    }

    string format_relative(const duration& d, const locale& l, const relative_options& o) {
        double ns = double(std::chrono::nanoseconds(d).count());
        double a = std::fabs(ns);
        constexpr double S = 1e9, M = 60 * S, H = 60 * M, D = 24 * H;
        time_unit unit;
        double per;
        if (a < M) {
            unit = time_unit::second, per = S;
        } else if (a < H) {
            unit = time_unit::minute, per = M;
        } else if (a < D) {
            unit = time_unit::hour, per = H;
        } else if (a < 7 * D) {
            unit = time_unit::day, per = D;
        } else if (a < 30 * D) {
            unit = time_unit::week, per = 7 * D;
        } else if (a < 365 * D) {
            unit = time_unit::month, per = 30.436875 * D;
        } else {
            unit = time_unit::year, per = 365.2425 * D;
        }
        double v = std::round(a / per);
        return detail::cldr::relative(ns < 0 ? -v : v, unit, l, o);
    }
}
