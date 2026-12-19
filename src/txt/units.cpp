//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/units.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/cldr.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/number.h>
#include <sgcl/txt/plural.h>
#include <sgcl/txt/units.h>
#include <sgcl/core/detail/bytes.h>
#include <src/txt/detail/cldr_units.h>
#include <sgcl/txt/list_format.h>

#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

namespace sgcl::inline v1::txt {
    namespace detail::cldr {
        std::string_view unit_pattern(uint16_t index, txt::unit u, txt::width w, plural p) noexcept {
            uint32_t block = UnitLocales[UnitLocale[index] * UnitLocalesWidth + uint32_t(w) * UnitCount + uint32_t(u)];
            std::string_view s = UnitTexts[sparse(UnitBlocks, UnitBlocksStart, block, uint32_t(p))];
            if (s.empty()) {
                s = UnitTexts[sparse(UnitBlocks, UnitBlocksStart, block, uint32_t(plural::other))];
            }
            return s;
        }

        bool unit_form_of_text(const number_format& f, std::string_view text, const locale& l, plural& out) noexcept {
            std::string_view point = NumberAccess::symbol(f, SysDecimal);
            std::string_view digits = NumberAccess::symbol(f, SysDigits);
            size_t w = digits.size() / 10;
            char plain[96];
            size_t n = 0;
            for (size_t i = 0; i < text.size();) {
                if (n + 1 >= sizeof plain) {
                    return false;
                }
                unsigned char c = uint8_t(text[i]);
                if (c >= '0' && c <= '9') {
                    plain[n++] = char(c);
                    ++i;
                    continue;
                }
                if (!point.empty() && text.substr(i, point.size()) == point) {
                    plain[n++] = '.';
                    i += point.size();
                    continue;
                }
                if (w > 1 && c >= 0x80) {
                    int v = -1;
                    for (int k = 0; k < 10 && v < 0; ++k) {
                        if (text.substr(i, w) == digits.substr(size_t(k) * w, w)) {
                            v = k;
                        }
                    }
                    if (v >= 0) {
                        plain[n++] = char('0' + v);
                        i += w;
                        continue;
                    }
                }
                // a separator of groups, a sign or a mark of direction: no digit
                // of the number; a letter (an exponent, a word) is something else
                if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
                    return false;
                }
                i += c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
            }
            out = cardinal(operands_of(std::string_view(plain, n)), l);
            return true;
        }

        string unit_fill(std::string_view pattern, std::string_view number) {
            size_t at = pattern.find("{0}");
            if (at == std::string_view::npos) {
                return string(pattern);
            }
            size_t n = pattern.size() - 3 + number.size();
            char room[256];
            if (n <= sizeof room) {
                char* o = room;
                for (std::string_view piece : {pattern.substr(0, at), number, pattern.substr(at + 3)}) {
                    sgcl::detail::copy_bytes(o, piece.data(), piece.size());
                    o += piece.size();
                }
                return string(std::string_view(room, n));
            }
            std::string out;
            out.reserve(n);
            out.append(pattern.substr(0, at));
            out.append(number);
            out.append(pattern.substr(at + 3));
            return string(std::string_view(out));
        }
    }

    string format_bytes(uint64_t bytes, const locale& l, const unit_options& o) {
        static constexpr unit Units[] = {unit::byte, unit::kilobyte, unit::megabyte, unit::gigabyte, unit::terabyte,
                                         unit::petabyte};
        size_t k = 0;
        double value = double(bytes);
        while (k + 1 < std::size(Units) && value >= 999.95) {
            value /= 1000.0;
            ++k;
        }
        unit_options with = o;
        if (k == 0) {
            if (with.number.max_fraction < 0) {
                with.number.max_fraction = 0;
            }
            return format_unit(bytes, unit::byte, l, with);
        }
        if (with.number.max_fraction < 0) {
            with.number.max_fraction = value < 9.95 ? 1 : 0;
        }
        if (with.number.min_fraction < 0) {
            with.number.min_fraction = 0;
        }
        return format_unit(value, Units[k], l, with);
    }

    string format_duration(const duration_fields& f, const locale& l, const duration_options& o) {
#ifndef NDEBUG
        {
            bool positive = false, negative = false;
            for (int64_t v : {f.years, f.months, f.weeks, f.days, f.hours, f.minutes, f.seconds, f.milliseconds,
                              f.microseconds, f.nanoseconds}) {
                positive |= v > 0;
                negative |= v < 0;
            }
            assert(!(positive && negative) && "sgcl::txt::format_duration: fields of mixed signs");
        }
#endif
        struct Part {
            int64_t value;
            unit u;
        };
        const Part calendar[] = {{f.years, unit::year}, {f.months, unit::month}, {f.weeks, unit::week}, {f.days, unit::day}};
        const Part clock[] = {{f.hours, unit::hour}, {f.minutes, unit::minute}, {f.seconds, unit::second},
                              {f.milliseconds, unit::millisecond}, {f.microseconds, unit::microsecond},
                              {f.nanoseconds, unit::nanosecond}};
        unit_options uo;
        uo.width = o.width;
        vector<string> parts;
        // the sign of a negative duration on its first field only
        auto put = [&](int64_t v, unit u) {
            if (!parts.empty() && v < 0) {
                parts.push_back(format_unit(uint64_t(0) - uint64_t(v), u, l, uo));
                return;
            }
            parts.push_back(format_unit(v, u, l, uo));
        };
        for (const Part& p : calendar) {
            if (p.value) {
                put(p.value, p.u);
            }
        }
        if (o.digital) {
            // the clock's fields in one number of nanoseconds, the sign once
            __int128 ns = (__int128(f.hours) * 3600 + __int128(f.minutes) * 60 + f.seconds) * 1000000000
                        + __int128(f.milliseconds) * 1000000 + __int128(f.microseconds) * 1000 + f.nanoseconds;
            bool negative = ns < 0;
            unsigned __int128 a = negative ? (unsigned __int128)(-ns) : (unsigned __int128)ns;
            uint64_t hours = uint64_t(a / ((unsigned __int128)3600 * 1000000000));
            uint64_t minutes = uint64_t(a / ((unsigned __int128)60 * 1000000000) % 60);
            uint64_t seconds = uint64_t(a / 1000000000 % 60);
            uint64_t fraction = uint64_t(a % 1000000000);
            uint16_t index = detail::cldr::locale_index(l);
            std::string_view pattern = detail::cldr::UnitTexts[detail::cldr::UnitDigital[detail::cldr::UnitDigitalLocale[index]
                                                                                       * detail::cldr::UnitDigitalWidth + 1]];
            if (pattern.empty()) {
                pattern = "h:mm:ss";
            }
            number_options two;
            two.min_integer = 2;
            two.grouping = false;
            number_options plain;
            plain.grouping = false;
            number_options secs = two;
            if (fraction) {
                int digits = 9;
                for (uint64_t r = fraction; r % 10 == 0; r /= 10) {
                    --digits;
                }
                secs.min_fraction = digits;
                secs.max_fraction = digits;
            }
            std::string out;
            if (negative && parts.empty()) {
                out += '-';
            }
            for (size_t i = 0; i < pattern.size();) {
                char c = pattern[i];
                size_t run = 1;
                while (i + run < pattern.size() && pattern[i + run] == c) {
                    ++run;
                }
                if (c == 'h' || c == 'H') {
                    out.append(number_format(l, run > 1 ? two : plain).format(hours).as_string_view());
                } else if (c == 'm') {
                    out.append(number_format(l, run > 1 ? two : plain).format(minutes).as_string_view());
                } else if (c == 's') {
                    if (fraction) {
                        out.append(number_format(l, secs).format(double(seconds) + double(fraction) / 1e9).as_string_view());
                    } else {
                        out.append(number_format(l, run > 1 ? two : plain).format(seconds).as_string_view());
                    }
                } else if (c == '\'') {
                    // a quoted literal: up to the next quote
                    size_t end = pattern.find('\'', i + 1);
                    end = end == std::string_view::npos ? pattern.size() : end;
                    out.append(pattern.substr(i + 1, end - i - 1));
                    i = end + 1;
                    continue;
                } else {
                    out.append(pattern.substr(i, run));
                }
                i += run;
            }
            parts.push_back(string(std::string_view(out)));
        } else {
            for (const Part& p : clock) {
                if (p.value) {
                    put(p.value, p.u);
                }
            }
            if (parts.empty()) {
                parts.push_back(format_unit(0, unit::second, l, uo));
            }
        }
        if (parts.size() == 1) {
            return parts[0];
        }
        return format_list(parts.as_slice(), l, list_type::unit, o.width);
    }

    string format_duration(const duration& d, const locale& l, const duration_options& o) {
        int64_t ns = std::chrono::nanoseconds(d).count();
        int64_t sign = ns < 0 ? -1 : 1;
        uint64_t a = ns < 0 ? uint64_t(0) - uint64_t(ns) : uint64_t(ns);
        duration_fields f;
        f.days = sign * int64_t(a / 86400000000000ull);
        f.hours = sign * int64_t(a / 3600000000000ull % 24);
        f.minutes = sign * int64_t(a / 60000000000ull % 60);
        f.seconds = sign * int64_t(a / 1000000000ull % 60);
        f.milliseconds = sign * int64_t(a / 1000000 % 1000);
        f.microseconds = sign * int64_t(a / 1000 % 1000);
        f.nanoseconds = sign * int64_t(a % 1000);
        return format_duration(f, l, o);
    }
}
