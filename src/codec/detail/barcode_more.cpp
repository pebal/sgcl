//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/barcode_more.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/barcode.h>
#include <sgcl/codec/error.h>
#include <sgcl/core/expected.h>
#include <src/codec/detail/barcode_linear.h>
#include <src/codec/detail/barcode_more.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    std::string code39_full_ascii(unsigned char c) {
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || c == ' ' || c == '-' || c == '.') {
            return std::string(1, char(c));
        }
        if (c == 0) {
            return "%U";
        }
        if (c <= 26) {
            return std::string("$") + char('A' + c - 1);
        }
        if (c <= 31) {
            return std::string("%") + char('A' + c - 27);
        }
        if (c >= '!' && c <= ',') {
            return std::string("/") + char('A' + c - '!');
        }
        if (c == '/') {
            return "/O";
        }
        if (c == ':') {
            return "/Z";
        }
        if (c >= ';' && c <= '?') {
            return std::string("%") + char('F' + c - ';');
        }
        if (c == '@') {
            return "%V";
        }
        if (c >= '[' && c <= '_') {
            return std::string("%") + char('K' + c - '[');
        }
        if (c == '`') {
            return "%W";
        }
        if (c >= 'a' && c <= 'z') {
            return std::string("+") + char('A' + c - 'a');
        }
        return std::string("%") + char('P' + c - '{');   // { | } ~ DEL
    }

    int code39_pair(char shift, char c) noexcept {
        if (c < 'A' || c > 'Z') {
            return -1;
        }
        const int k = c - 'A';
        switch (shift) {
            case '$': return k + 1;   // $A..$Z: 1..26
            case '+': return 'a' + k;
            case '/':
                if (c <= 'L') {
                    return '!' + k;
                }
                // /M and /N: - and ., which full ASCII writes as themselves
                // and some writers as pairs
                return c == 'M' ? '-' : c == 'N' ? '.' : c == 'O' ? '/' : c == 'Z' ? ':' : -1;
            default:   // %
                if (c <= 'E') {
                    return 27 + k;
                }
                if (c <= 'J') {
                    return ';' + (c - 'F');
                }
                if (c <= 'O') {
                    return '[' + (c - 'K');
                }
                if (c <= 'T') {
                    return '{' + (c - 'P');
                }
                if (c == 'U') {
                    return 0;
                }
                if (c == 'V') {
                    return '@';
                }
                if (c == 'W') {
                    return '`';
                }
                return 127;   // %X, %Y, %Z
        }
    }

    namespace {
        error code39_too_large() noexcept {
            return linear_too_large("barcode: Code 39 holds at most 100 symbol characters (the check and full ASCII's pairs among them), what barcode::read reads back");
        }

        error code93_too_large() noexcept {
            return linear_too_large("barcode: Code 93 holds at most 118 values of data (full ASCII's pairs among them), what barcode::read reads back");
        }

        error codabar_too_large() noexcept {
            return linear_too_large("barcode: Codabar holds at most 101 characters, its start and stop among them, what barcode::read reads back");
        }
    }

    expected<BarcodeSymbol, error> code39_encode(std::string_view text, const Code39Options& o) {
        // a symbol character a character at least: a longer text cannot fit
        if (text.size() > Code39MostSymbols) {
            return unexpected(code39_too_large());
        }
        if (text.empty()) {
            return unexpected(barcode_refused("barcode: no data"));
        }
        std::string symbols;
        for (unsigned char c : text) {
            if (o.full_ascii) {
                if (c > 127) {
                    return unexpected(barcode_refused("barcode: Code 39 full ASCII holds 0..127"));
                }
                symbols += code39_full_ascii(c);   // $ % + / as pairs too: they are shifts here
            } else {
                if (code39_value(char(c)) < 0) {
                    return unexpected(barcode_refused("barcode: a character Code 39 does not hold (full_ascii holds any ASCII)"));
                }
                symbols += char(c);
            }
        }
        if (symbols.size() + (o.check ? 1 : 0) > Code39MostSymbols) {
            return unexpected(code39_too_large());
        }
        BarcodeSymbol s;
        s.kind = BarcodeKind::code39;
        // 15 modules a character and 1 a gap: the start, each symbol
        // character and the check with its gap, the stop with its gap
        s.modules.reserve(15 + 16 * (symbols.size() + (o.check ? 1 : 0) + 1));
        code39_char(s, 43);
        // the check: the values' sum modulo 43, summed in 64 bits and reduced
        // once (a value is at most 42: no length memory holds overflows it;
        // a reduction at each step put a division on the loop's chain)
        uint64_t sum = 0;
        for (char c : symbols) {
            s.modules.push_back(0);   // the gap between characters
            const int v = code39_value(c);
            sum += uint64_t(v);
            code39_char(s, v);
        }
        if (o.check) {
            s.modules.push_back(0);
            code39_char(s, int(sum % 43));
        }
        s.modules.push_back(0);
        code39_char(s, 43);
        s.width = uint32_t(s.modules.size());
        s.text = std::string(text);
        s.data = std::string(text);
        s.quiet = 10;
        s.bar_height = std::max<uint32_t>(32, s.width * 15 / 100);
        return s;
    }

    void code93_values(unsigned char c, std::vector<int>& out) {
        const int direct = code39_value(char(c));
        if (direct >= 0) {
            out.push_back(direct);
            return;
        }
        // the full ASCII pairs of Code 39, the shift a character of its own
        const std::string pair = code39_full_ascii(c);
        const int shift = pair[0] == '$' ? Code93Dollar : pair[0] == '%' ? Code93Percent : pair[0] == '/' ? Code93Slash : Code93Plus;
        out.push_back(shift);
        out.push_back(code39_value(pair[1]));
    }

    int code93_check(const std::vector<int>& v, int max) noexcept {
        // The weights run 1 … max from the last value back, so the values go
        // in runs of max, each run's sum in 32 bits (at most 20 values of at
        // most 46 times 20) added to a 64-bit sum reduced once: no length
        // memory holds overflows it. A reduction at each step put a division
        // on the loop's chain (5 x the time at 2000 values); the runs take
        // half the time of the old loop (DESIGN 1009)
        const size_t m = size_t(max);
        uint64_t sum = 0;
        size_t i = v.size();
        for (; i >= m; i -= m) {
            uint32_t run = 0;
            for (size_t w = 1; w <= m; ++w) {
                run += uint32_t(v[i - w]) * uint32_t(w);
            }
            sum += run;
        }
        for (uint64_t w = 1; i > 0; ++w) {
            --i;
            sum += uint64_t(uint32_t(v[i])) * w;
        }
        return int(sum % 47);
    }

    expected<BarcodeSymbol, error> code93_encode(std::string_view text) {
        // a value a character at least and the two checks: a longer text
        // cannot fit
        if (text.size() > Code93MostValues - 2) {
            return unexpected(code93_too_large());
        }
        if (text.empty()) {
            return unexpected(barcode_refused("barcode: no data"));
        }
        std::vector<int> v;
        for (unsigned char c : text) {
            if (c > 127) {
                return unexpected(barcode_refused("barcode: Code 93 holds ASCII 0..127"));
            }
            code93_values(c, v);
        }
        if (v.size() + 2 > Code93MostValues) {
            return unexpected(code93_too_large());
        }
        v.push_back(code93_check(v, 20));
        v.push_back(code93_check(v, 15));
        BarcodeSymbol s;
        s.kind = BarcodeKind::code93;
        s.modules.reserve(9 * (v.size() + 2) + 1);   // 9 modules a value, the start and the stop, the termination bar
        code93_char(s, Code93Star);
        for (int x : v) {
            code93_char(s, x);
        }
        code93_char(s, Code93Star);
        s.modules.push_back(1);   // the termination bar
        s.width = uint32_t(s.modules.size());
        s.text = std::string(text);
        s.data = std::string(text);
        s.quiet = 10;
        s.bar_height = std::max<uint32_t>(32, s.width * 15 / 100);
        return s;
    }

    expected<BarcodeSymbol, error> codabar_encode(std::string_view text) {
        if (text.size() > CodabarMostSymbols) {
            return unexpected(codabar_too_large());
        }
        std::string full(text);
        auto is_end = [](char c) { return c >= 'A' && c <= 'D'; };
        if (!full.empty() && is_end(full.front()) != is_end(full.back())) {
            return unexpected(barcode_refused("barcode: Codabar's start and stop letters A..D at both ends or at neither"));
        }
        if (full.empty() || !is_end(full.front()) || full.size() < 2) {
            full = "A" + full + "A";
        }
        if (full.size() < 3) {
            return unexpected(barcode_refused("barcode: no data"));
        }
        if (full.size() > CodabarMostSymbols) {   // the start and stop added
            return unexpected(codabar_too_large());
        }
        BarcodeSymbol s;
        s.kind = BarcodeKind::codabar;
        // 7 elements a character, 3 modules a wide one, 1 a gap between
        // characters
        size_t width = full.size() - 1;
        for (char c : full) {
            const int v = codabar_value(c);
            width += v < 0 ? 0 : size_t(7 + 2 * std::popcount(unsigned(CodabarWide[v])));
        }
        s.modules.reserve(width);
        for (size_t i = 0; i < full.size(); ++i) {
            const int v = codabar_value(full[i]);
            const bool end = i == 0 || i + 1 == full.size();
            if (v < 0 || (v >= 16) != end) {
                return unexpected(barcode_refused("barcode: a character Codabar does not hold, or A..D inside"));
            }
            if (i) {
                s.modules.push_back(0);
            }
            for (int k = 6; k >= 0; --k) {
                const bool wide = (CodabarWide[v] >> k) & 1;
                s.modules.insert(s.modules.end(), wide ? 3 : 1, uint8_t((6 - k) % 2 == 0));
            }
        }
        s.width = uint32_t(s.modules.size());
        s.text = full.substr(1, full.size() - 2);
        s.data = full;
        s.quiet = 10;
        s.bar_height = std::max<uint32_t>(32, s.width * 15 / 100);
        return s;
    }

    std::string ean_add_on_parity(const std::string& d) {
        if (d.size() == 2) {
            static constexpr const char* Two[4] = {"LL", "LG", "GL", "GG"};
            return Two[((d[0] - '0') * 10 + (d[1] - '0')) % 4];
        }
        return Ean5Parity[ean5_checksum(d)];
    }

    expected<void, error> ean_add_on(BarcodeSymbol& s, std::string_view add_on) {
        if ((add_on.size() != 2 && add_on.size() != 5) || !std::all_of(add_on.begin(), add_on.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            return unexpected(barcode_refused("barcode: an add-on of 2 or 5 digits"));
        }
        const std::string d(add_on);
        const std::string parity = ean_add_on_parity(d);
        s.modules.insert(s.modules.end(), 9, uint8_t(0));
        s.pattern("1011");
        for (size_t i = 0; i < d.size(); ++i) {
            if (i) {
                s.pattern("01");
            }
            s.pattern(ean_digit(d[i] - '0', parity[i]).c_str());
        }
        s.width = uint32_t(s.modules.size());
        s.add_on = d;
        return {};
    }
}
