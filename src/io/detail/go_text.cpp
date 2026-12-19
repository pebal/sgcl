//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/detail/go_text.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/os.h>
#include <sgcl/core/utf8.h>
#include <sgcl/io/detail/go_text.h>
#include <sgcl/txt/properties.h>

#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>

namespace sgcl::inline v1::io::detail {
    namespace {
        // A digit of the run being read: 0-9, and a-f in either case in a
        // hexadecimal mantissa (in an exponent the digits are decimal)
        constexpr bool is_go_digit(char c, bool hexadecimal) noexcept {
            return uint8_t(c - '0') <= 9 || (hexadecimal && uint8_t(go_lower(c) - 'a') <= 'f' - 'a');
        }

        // Where the run of digits starting at `from` ends (`from` itself
        // when no digit stands there): the specification's
        // digit { [ "_" ] digit }, a separator taken only together with the
        // digit after it, so that one before anything else, or a second one
        // in a row, ends the run in front of it; `separated` is set when the
        // run holds a separator
        size_t digit_run_end(std::string_view s, size_t from, bool hexadecimal, bool& separated) noexcept {
            if (from >= s.size() || !is_go_digit(s[from], hexadecimal)) {
                return from;
            }
            size_t end = from + 1;
            while (end < s.size()) {
                if (is_go_digit(s[end], hexadecimal)) {
                    end += 1;
                } else if (s[end] == '_' && end + 1 < s.size() && is_go_digit(s[end + 1], hexadecimal)) {
                    end += 2;
                    separated = true;
                } else {
                    break;
                }
            }
            return end;
        }

        // The length of a base prefix at `at`: 2 for 0b, 0o and 0x in
        // either case, 0 for anything else (a bare leading 0 is a digit)
        size_t base_prefix_length(std::string_view s, size_t at) noexcept {
            if (at + 1 >= s.size() || s[at] != '0') {
                return 0;
            }
            const char letter = go_lower(s[at + 1]);
            return letter == 'b' || letter == 'o' || letter == 'x' ? 2 : 0;
        }

        // Whether s is `word`, given in lower case, with the case of s's
        // letters ignored: the same length, letter by letter
        bool same_word_any_case(std::string_view s, std::string_view word) noexcept {
            if (s.size() != word.size()) {
                return false;
            }
            for (size_t k = 0; k < s.size(); ++k) {
                if (go_lower(s[k]) != word[k]) {
                    return false;
                }
            }
            return true;
        }

        // What the scan of a floating-point number's text found: its sign,
        // its base, whether it holds a separator, and where the mantissa
        // begins (after the sign and 0x)
        struct GoFloatParts {
            bool negative = false;
            bool hexadecimal = false;
            bool separated = false;
            size_t mantissa_at = 0;
        };

        // ParseFloat's syntax for a number: an optional sign, then the
        // specification's float_lit, or a decimal mantissa with neither a
        // point nor an exponent, which Go takes too ("123", "0_1"). Read
        // part by part: the integer part and the fraction as runs of
        // digits (one of them not empty), then the exponent, required after
        // 0x; the text must end there
        bool scan_go_float(std::string_view s, GoFloatParts& parts) noexcept {
            size_t at = 0;
            if (!s.empty() && (s[0] == '+' || s[0] == '-')) {
                parts.negative = s[0] == '-';
                at = 1;
            }
            const bool hex = at + 1 < s.size() && s[at] == '0' && go_lower(s[at + 1]) == 'x';
            if (hex) {
                at += 2;
            }
            parts.hexadecimal = hex;
            parts.mantissa_at = at;
            // hex_mantissa: one separator may follow 0x, before an integer part
            if (hex && at + 1 < s.size() && s[at] == '_' && is_go_digit(s[at + 1], true)) {
                at += 1;
                parts.separated = true;
            }
            const size_t integer_end = digit_run_end(s, at, hex, parts.separated);
            bool any_digit = integer_end != at;
            at = integer_end;
            if (at < s.size() && s[at] == '.') {
                const size_t fraction_end = digit_run_end(s, at + 1, hex, parts.separated);
                any_digit = any_digit || fraction_end != at + 1;
                at = fraction_end;
            }
            if (!any_digit) {
                return false;
            }
            if (at < s.size() && go_lower(s[at]) == (hex ? 'p' : 'e')) {
                at += 1;
                if (at < s.size() && (s[at] == '+' || s[at] == '-')) {
                    at += 1;
                }
                const size_t exponent_end = digit_run_end(s, at, false, parts.separated);
                if (exponent_end == at) {
                    return false;
                }
                at = exponent_end;
            } else if (hex) {
                return false;
            }
            return at == s.size();
        }

        // Whether a number std::from_chars found out of range is a large one
        // (an overflow) and not a small one (an underflow), read from its
        // text without sign, prefix and separators: the place of its first
        // non-zero digit against the point (`place`: the value is below
        // base^place and at least base^(place - 1)) and its exponent give
        // its order of magnitude, and every value out of range lies far from
        // 1 (above 1e308 or below 1e-324). No library conversion is called,
        // so no locale takes part
        bool out_of_range_is_large(std::string_view t, bool hex) noexcept {
            constexpr int64_t Saturated = int64_t(1) << 50;   // far beyond any exponent that matters, far from overflow
            const char marker = hex ? 'p' : 'e';
            int64_t place = 0;
            bool significant = false;
            bool after_point = false;
            size_t k = 0;
            for (; k < t.size() && go_lower(t[k]) != marker; ++k) {
                if (t[k] == '.') {
                    after_point = true;
                } else if (significant) {
                    place += after_point ? 0 : 1;
                } else if (t[k] != '0') {
                    significant = true;
                    place += after_point ? 0 : 1;
                } else if (after_point) {
                    place -= 1;
                }
            }
            if (!significant) {
                return false;
            }
            int64_t exponent = 0;
            bool exponent_negative = false;
            if (k < t.size()) {
                k += 1;
                if (k < t.size() && (t[k] == '+' || t[k] == '-')) {
                    exponent_negative = t[k] == '-';
                    k += 1;
                }
                for (; k < t.size(); ++k) {
                    exponent = exponent < Saturated ? exponent * 10 + (t[k] - '0') : Saturated;
                }
            }
            if (exponent_negative) {
                exponent = -exponent;
            }
            const int64_t magnitude = (hex ? 4 * place : place) + exponent;
            return magnitude > 0;
        }

        // The conversion of a number's text without sign, prefix and
        // separators, by std::from_chars; out of range, an overflow is a
        // range error with the signed infinity and an underflow the signed
        // zero, as `go doc strconv.ParseFloat` states it
        GoNumber convert_go_float(std::string_view t, bool hex, bool negative, double& out) noexcept {
            double v = 0;
            auto [end, ec] = std::from_chars(t.data(), t.data() + t.size(), v, hex ? std::chars_format::hex : std::chars_format::general);
            if (ec == std::errc::result_out_of_range) {
                if (out_of_range_is_large(t, hex)) {
                    out = negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
                    return GoNumber::range;
                }
                out = negative ? -0.0 : 0.0;
                return GoNumber::ok;
            }
            if (ec != std::errc() || end != t.data() + t.size()) {
                return GoNumber::syntax;
            }
            out = negative ? -v : v;
            return GoNumber::ok;
        }

        // The same of a text holding separators: a copy without them first,
        // on the stack up to 128 bytes, else in a string
        SGCL_NOINLINE GoNumber convert_separated_go_float(std::string_view t, bool hex, bool negative, double& out) noexcept {
            char on_stack[128];
            std::string on_heap;
            char* to = on_stack;
            if (t.size() > sizeof on_stack) {
                on_heap.resize(t.size());
                to = on_heap.data();
            }
            size_t n = 0;
            for (char c : t) {
                to[n] = c;
                n += c != '_';
            }
            return convert_go_float(std::string_view(to, n), hex, negative, out);
        }

        // The special words, each whole and in any case: "inf" and
        // "infinity" after an optional sign, "nan" without one
        GoNumber go_special_float(std::string_view s, double& out) noexcept {
            const bool has_sign = !s.empty() && (s[0] == '+' || s[0] == '-');
            const std::string_view word = has_sign ? s.substr(1) : s;
            if (same_word_any_case(word, "inf") || same_word_any_case(word, "infinity")) {
                out = has_sign && s[0] == '-' ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
                return GoNumber::ok;
            }
            if (same_word_any_case(s, "nan")) {
                out = std::numeric_limits<double>::quiet_NaN();
                return GoNumber::ok;
            }
            return GoNumber::syntax;
        }
    }

    // Every separator stands inside a run of digits, between two of them,
    // or right after a base prefix and before a digit. The text is read
    // left to right: a run of digits is passed whole, a separator met
    // outside one refuses the text, any other character is passed (the
    // digits are hexadecimal after 0x up to its exponent's 'p', decimal
    // everywhere else)
    bool go_digit_separators_valid(std::string_view s) noexcept {
        bool separated = false;
        size_t at = !s.empty() && (s[0] == '+' || s[0] == '-') ? 1 : 0;
        const size_t prefix = base_prefix_length(s, at);
        bool hexadecimal = prefix != 0 && go_lower(s[at + 1]) == 'x';
        at += prefix;
        if (prefix != 0 && at < s.size() && s[at] == '_') {
            if (at + 1 == s.size() || !is_go_digit(s[at + 1], hexadecimal)) {
                return false;
            }
            at += 1;
        }
        while (at < s.size()) {
            const char c = s[at];
            if (is_go_digit(c, hexadecimal)) {
                at = digit_run_end(s, at, hexadecimal, separated);
                continue;
            }
            if (c == '_') {
                return false;
            }
            if (hexadecimal && go_lower(c) == 'p') {
                hexadecimal = false;
            }
            at += 1;
        }
        return true;
    }

    // ParseUint with base 0: "0b"/"0B" binary, "0o"/"0O" or a bare leading
    // "0" octal, "0x"/"0X" hexadecimal, decimal otherwise; underscores per
    // the literal syntax. The digits are read left to right: a character
    // that is no digit of the base is a syntax error, a value past the
    // largest of `bits` a range error at once (what follows it unread, as
    // Go reports "256x" for 8 bits), the underscores checked at the end
    GoNumber go_parse_uint(std::string_view s, unsigned bits, uint64_t& out) noexcept {
        out = 0;
        if (bits == 0 || bits > 64) {
            bits = 64;
        }
        unsigned base = 10;
        size_t i = 0;
        if (!s.empty() && s[0] == '0') {
            base = 8;   // the "0" itself is an octal digit
            if (s.size() >= 2) {
                switch (go_lower(s[1])) {
                    case 'b': base = 2; i = 2; break;
                    case 'o': base = 8; i = 2; break;
                    case 'x': base = 16; i = 2; break;
                    default: break;
                }
            }
        }
        const uint64_t largest = bits == 64 ? UINT64_MAX : (uint64_t(1) << bits) - 1;
        uint64_t value = 0;
        bool digits = false;
        bool underscores = false;
        for (; i < s.size(); ++i) {
            const char c = s[i];
            unsigned d;
            if (c >= '0' && c <= '9') {
                d = unsigned(c - '0');
            } else if (go_lower(c) >= 'a' && go_lower(c) <= 'z') {
                d = unsigned(go_lower(c) - 'a') + 10;
            } else if (c == '_') {
                underscores = true;
                continue;
            } else {
                return GoNumber::syntax;
            }
            if (d >= base) {
                return GoNumber::syntax;
            }
            digits = true;
            if (d > largest || value > (largest - d) / base) {
                out = largest;
                return GoNumber::range;
            }
            value = value * base + d;
        }
        if (!digits || (underscores && !go_digit_separators_valid(s))) {
            return GoNumber::syntax;
        }
        out = value;
        return GoNumber::ok;
    }

    // ParseInt with base 0: an optional sign, the magnitude as ParseUint
    // reads it for the same `bits` (its range error is this one's, on the
    // sign's side), then the range of the signed type
    GoNumber go_parse_int(std::string_view s, unsigned bits, int64_t& out) noexcept {
        out = 0;
        if (bits == 0 || bits > 64) {
            bits = 64;
        }
        bool negative = false;
        if (!s.empty() && (s[0] == '+' || s[0] == '-')) {
            negative = s[0] == '-';
            s.remove_prefix(1);
        }
        uint64_t magnitude;
        const GoNumber r = go_parse_uint(s, bits, magnitude);
        if (r == GoNumber::syntax) {
            return r;
        }
        const uint64_t bound = uint64_t(1) << (bits - 1);   // the magnitude of the negative limit
        if (r == GoNumber::range || (negative ? magnitude > bound : magnitude >= bound)) {
            out = negative ? int64_t(0 - bound) : int64_t(bound - 1);
            return GoNumber::range;
        }
        out = negative ? int64_t(0 - magnitude) : int64_t(magnitude);
        return GoNumber::ok;
    }

    // ParseFloat(s, 64): the number's syntax (scan_go_float), the special
    // words where it is none (they start with a letter, which no number
    // does), then the conversion of the text without sign and prefix, in
    // place, or through a copy without separators when it holds any
    GoNumber go_parse_float(std::string_view s, double& out) noexcept {
        out = 0;
        GoFloatParts parts;
        if (!scan_go_float(s, parts)) {
            return go_special_float(s, out);
        }
        const std::string_view digits = s.substr(parts.mantissa_at);
        if (parts.separated) {
            return convert_separated_go_float(digits, parts.hexadecimal, parts.negative, out);
        }
        return convert_go_float(digits, parts.hexadecimal, parts.negative, out);
    }

    std::string go_format_float(double f) noexcept {
        if (std::isnan(f)) {
            return "NaN";
        }
        if (std::isinf(f)) {
            return f > 0 ? "+Inf" : "-Inf";
        }
        char sci[64];
        auto r = std::to_chars(sci, sci + sizeof sci, f, std::chars_format::scientific);
        std::string_view e(sci, size_t(r.ptr - sci));
        int exp = 0;
        {
            auto at = e.find('e');
            std::from_chars(e.data() + at + 1 + (e[at + 1] == '+' ? 1 : 0), e.data() + e.size(), exp);
        }
        if (exp < -4 || exp >= 6) {
            return std::string(e);
        }
        char fixed[64];
        auto q = std::to_chars(fixed, fixed + sizeof fixed, f, std::chars_format::fixed);
        return std::string(fixed, size_t(q.ptr - fixed));
    }
}

namespace sgcl::inline v1::io::detail {
    void go_quote(std::string& out, std::string_view s) noexcept {
        static constexpr char Hex[] = "0123456789abcdef";
        out += '"';
        size_t i = 0;
        while (i < s.size()) {
            auto [r, n] = utf8::decode(s, i);
            if (n == 1 && static_cast<unsigned char>(s[i]) >= 0x80) {
                unsigned char b = static_cast<unsigned char>(s[i]);
                out += "\\x";
                out += Hex[b >> 4];
                out += Hex[b & 0xF];
                ++i;
                continue;
            }
            if (r == U'"' || r == U'\\') {
                out += '\\';
                out += char(r);
            } else if (go_is_print(r)) {
                out.append(s.substr(i, n));
            } else {
                switch (r) {
                    case U'\a': out += "\\a"; break;
                    case U'\b': out += "\\b"; break;
                    case U'\f': out += "\\f"; break;
                    case U'\n': out += "\\n"; break;
                    case U'\r': out += "\\r"; break;
                    case U'\t': out += "\\t"; break;
                    case U'\v': out += "\\v"; break;
                    default:
                        if (r < U' ' || r == 0x7f) {
                            out += "\\x";
                            out += Hex[(r >> 4) & 0xF];
                            out += Hex[r & 0xF];
                        } else if (r < 0x10000) {
                            out += "\\u";
                            for (int sh = 12; sh >= 0; sh -= 4) {
                                out += Hex[(r >> sh) & 0xF];
                            }
                        } else {
                            out += "\\U";
                            for (int sh = 28; sh >= 0; sh -= 4) {
                                out += Hex[(r >> sh) & 0xF];
                            }
                        }
                }
            }
            i += n;
        }
        out += '"';
    }
}

namespace sgcl::inline v1::io::detail {
    GoNumber go_parse_bool(std::string_view s, bool& out) noexcept {
        if (s == "1" || s == "t" || s == "T" || s == "TRUE" || s == "true" || s == "True") {
            out = true;
            return GoNumber::ok;
        }
        if (s == "0" || s == "f" || s == "F" || s == "FALSE" || s == "false" || s == "False") {
            out = false;
            return GoNumber::ok;
        }
        return GoNumber::syntax;
    }

    bool go_is_print(char32_t r) noexcept {
        if (r == U' ') {
            return true;
        }
        if (r < 0x80) {
            return r > 0x20 && r < 0x7f;
        }
        auto c = txt::detail::category_of_fn(r);
        return c >= txt::category::uppercase_letter && c <= txt::category::other_symbol;
    }
}
