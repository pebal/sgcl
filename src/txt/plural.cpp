//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/plural.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/txt/detail/cldr.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/plural.h>
#include <src/txt/detail/cldr_plurals.h>

#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>

namespace sgcl::inline v1::txt {
    plural plural_of(double n, const locale& l) noexcept {
        if (!std::isfinite(n)) {
            return plural::other;
        }
        return detail::cldr::cardinal(detail::cldr::operands_of(n), l);
    }
}

namespace sgcl::inline v1::txt {
    namespace detail::cldr {
        PluralOperands operands_of(std::string_view s) noexcept {
            PluralOperands o;
            auto digit = [](char c) noexcept { return c >= '0' && c <= '9'; };
            size_t p = 0;
            if (p < s.size() && (s[p] == '-' || s[p] == '+')) {
                ++p;
            }
            // the integer digits [whole, point), the fraction digits [frac, end)
            size_t whole = p;
            while (p < s.size() && digit(s[p])) {
                ++p;
            }
            size_t point = p, frac = p, end = p;
            if (p < s.size() && s[p] == '.') {
                frac = ++p;
                while (p < s.size() && digit(s[p])) {
                    ++p;
                }
                end = p;
            }
            uint32_t exponent = 0;
            if (p < s.size() && (s[p] == 'c' || s[p] == 'e' || s[p] == 'C' || s[p] == 'E')) {
                for (++p; p < s.size() && digit(s[p]); ++p) {
                    exponent = exponent < 1000 ? exponent * 10 + uint32_t(s[p] - '0') : exponent;
                }
            }
            o.e = exponent;
            // the compact exponent moves the point: 1.2c3 is 1200
            size_t moved = exponent < end - frac ? size_t(exponent) : end - frac;
            uint64_t i = 0;
            bool big = false;
            auto push = [&](uint64_t d) noexcept {
                i = i * 10 + d;
                if (i >= PluralBig) {
                    big = true;
                    i %= PluralBig;
                }
            };
            for (size_t k = whole; k < point; ++k) {
                push(uint64_t(s[k] - '0'));
            }
            for (size_t k = frac; k < frac + moved; ++k) {
                push(uint64_t(s[k] - '0'));
            }
            for (size_t k = moved; k < exponent; ++k) {
                push(0);
            }
            o.i = big ? i + PluralBig : i;
            size_t from = frac + moved;
            if (from < end) {
                size_t count = end - from;
                o.v = count < UINT32_MAX ? uint32_t(count) : UINT32_MAX;
                uint64_t f = 0;
                size_t last = from;
                for (size_t k = from; k < end; ++k) {
                    f = f < PluralBig ? f * 10 + uint64_t(s[k] - '0') : f;
                    if (s[k] != '0') {
                        last = k + 1;
                    }
                }
                o.f = f;
                o.w = uint32_t(last - from < UINT32_MAX ? last - from : UINT32_MAX);
                // f without its trailing zeros: past 18 or so digits f holds
                // only the first ones, so the zeros are stripped from what it
                // holds, as ICU does ("0.5" and 30 zeros: t is 5, not 0)
                uint64_t t = f;
                while (t != 0 && t % 10 == 0) {
                    t /= 10;
                }
                o.t = t;
                o.fraction = o.f != 0;
            }
            return o;
        }

        PluralOperands operands_of(double x) noexcept {
            if (!std::isfinite(x)) {
                PluralOperands o;
                o.i = PluralBig;
                return o;
            }
            char text[40];
            auto r = std::to_chars(text, text + sizeof text, std::fabs(x));
            std::string_view s(text, size_t(r.ptr - text));
            // the shortest form may be written with an exponent: 1e+20
            size_t at = s.find('e');
            if (at == std::string_view::npos) {
                return operands_of(s);
            }
            int exp = 0;
            std::from_chars(s.data() + at + 1 + (s[at + 1] == '+'), s.data() + s.size(), exp);
            std::string_view mantissa = s.substr(0, at);
            char shifted[400];
            size_t n = 0;
            if (exp >= 0) {
                // digits with the point moved right
                size_t point = mantissa.find('.');
                std::string_view whole = mantissa.substr(0, point);
                std::string_view frac = point == std::string_view::npos ? std::string_view() : mantissa.substr(point + 1);
                for (char c : whole) {
                    shifted[n++] = c;
                }
                for (int k = 0; k < exp; ++k) {
                    shifted[n++] = size_t(k) < frac.size() ? frac[size_t(k)] : '0';
                }
                if (size_t(exp) < frac.size()) {
                    shifted[n++] = '.';
                    for (size_t k = size_t(exp); k < frac.size(); ++k) {
                        shifted[n++] = frac[k];
                    }
                }
            } else {
                shifted[n++] = '0';
                shifted[n++] = '.';
                for (int k = 1; k < -exp && n < sizeof shifted - 32; ++k) {
                    shifted[n++] = '0';
                }
                for (char c : mantissa) {
                    if (c != '.' && n < sizeof shifted) {
                        shifted[n++] = c;
                    }
                }
            }
            return operands_of(std::string_view(shifted, n));
        }

        // The rule sets of a locale: cardinal << 8 | ordinal, by the
        // language and region, else the language, else root
        static uint16_t plural_sets(const locale& l) noexcept {
            uint64_t key = LocaleAccess::key(l);
            uint32_t language = LocaleAccess::language(key);
            if (uint32_t region = LocaleAccess::region(key)) {
                size_t i = find(PluralKeys, LocaleAccess::compose(language, 0, region));
                if (i != std::size(PluralKeys)) {
                    return PluralSets[i];
                }
            }
            size_t i = find(PluralKeys, LocaleAccess::compose(language, 0, 0));
            if (i == std::size(PluralKeys)) {
                i = find(PluralKeys, uint64_t(0));
            }
            return PluralSets[i];
        }

        plural cardinal(const PluralOperands& o, const locale& l) noexcept {
            return Cardinals[plural_sets(l) >> 8](o);
        }

        plural ordinal(const PluralOperands& o, const locale& l) noexcept {
            return Ordinals[plural_sets(l) & 0xFF](o);
        }
    }
}
