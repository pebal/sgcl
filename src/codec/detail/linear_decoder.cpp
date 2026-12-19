//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/linear_decoder.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/barcode.h>
#include <sgcl/codec/error.h>
#include <sgcl/core/expected.h>
#include <src/codec/detail/barcode_linear.h>
#include <src/codec/detail/barcode_more.h>
#include <src/codec/detail/eci.h>
#include <src/codec/detail/linear_decoder.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>
#include <src/codec/detail/scan_lines.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    LinearPattern linear_pattern_of_bits(const std::string& bits) {
        LinearPattern p;
        for (size_t i = 0; i < bits.size();) {
            size_t j = i;
            while (j < bits.size() && bits[j] == bits[i]) {
                ++j;
            }
            p.w[p.n++] = float(j - i);
            i = j;
        }
        return p;
    }

    EanTables::EanTables() {
        for (int d = 0; d < 10; ++d) {
            l[d] = linear_pattern_of_bits(EanL[d]);
            g[d] = l[d];
            std::reverse(g[d].w, g[d].w + 4);
        }
    }

    int ean_digit_of(const float* w, bool g_allowed, char& set) noexcept {
        const EanTables& t = ean_tables();
        double best = 1e9, second = 1e9;
        int digit = -1;
        for (int d = 0; d < 10; ++d) {
            for (int s = 0; s < (g_allowed ? 2 : 1); ++s) {
                const double e = linear_error(w, s ? t.g[d] : t.l[d], 7);
                if (e < best) {
                    second = best;
                    best = e;
                    digit = d;
                    set = s ? 'G' : 'L';
                } else if (e < second) {
                    second = e;
                }
            }
        }
        return best < 1.5 && best < second ? digit : -1;
    }

    // An EAN/UPC symbol's module from its whole width (`elements` from its
    // start guard, `modules` wide): every element 0.35 to 4.6 modules, and
    // the light before it 5 modules at least (the standard asks 7 to 11; a
    // space inside another symbology is 4 at most)
    float ean_module(const float* w, int elements, int modules) noexcept {
        float total = 0;
        for (int k = 0; k < elements; ++k) {
            total += w[k];
        }
        const float u = total / float(modules);
        for (int k = 0; k < elements; ++k) {
            if (w[k] < 0.35f * u || w[k] > 4.6f * u) {
                return 0;
            }
        }
        return w[-1] >= 5 * u ? u : 0;
    }

    // A digit's four elements: 7 modules within a fifth
    bool ean_digit_width(const float* w, float u) noexcept {
        const float total = w[0] + w[1] + w[2] + w[3];
        return total >= 5.6f * u && total <= 8.4f * u;
    }

    bool ean13_at(const std::vector<float>& w, size_t i, LinearHit& hit, size_t& end) {
        if (i < 1 || i + 60 > w.size()) {
            return false;
        }
        const float u = ean_module(&w[i], 59, 95);
        if (u <= 0 || !linear_unit(&w[i], 3, u)) {
            return false;
        }
        std::string d(13, '0'), parity;
        for (int k = 0; k < 6; ++k) {
            char set;
            const int v = ean_digit_width(&w[i + 3 + size_t(4 * k)], u) ? ean_digit_of(&w[i + 3 + size_t(4 * k)], true, set) : -1;
            if (v < 0) {
                return false;
            }
            d[size_t(1 + k)] = char('0' + v);
            parity += set;
        }
        if (!linear_unit(&w[i + 27], 5, u)) {
            return false;
        }
        for (int k = 0; k < 6; ++k) {
            char set;
            const int v = ean_digit_width(&w[i + 32 + size_t(4 * k)], u) ? ean_digit_of(&w[i + 32 + size_t(4 * k)], false, set) : -1;
            if (v < 0) {
                return false;
            }
            d[size_t(7 + k)] = char('0' + v);
        }
        if (!linear_unit(&w[i + 56], 3, u) || (i + 59 < w.size() && w[i + 59] < 3 * u && i + 60 < w.size())) {
            return false;
        }
        int first = -1;
        for (int k = 0; k < 10; ++k) {
            if (parity == EanParity[k]) {
                first = k;
            }
        }
        if (first < 0) {
            return false;
        }
        d[0] = char('0' + first);
        if (gtin_check(d.substr(0, 12)) != d[12] - '0') {
            return false;
        }
        hit.kind = BarcodeKind::ean13;
        hit.text = hit.data = d;
        hit.module = u;
        end = i + 58;
        return true;
    }

    bool ean8_at(const std::vector<float>& w, size_t i, LinearHit& hit, size_t& end) {
        if (i < 1 || i + 44 > w.size()) {
            return false;
        }
        const float u = ean_module(&w[i], 43, 67);
        if (u <= 0 || !linear_unit(&w[i], 3, u)) {
            return false;
        }
        std::string d(8, '0');
        for (int k = 0; k < 4; ++k) {
            char set;
            const int v = ean_digit_width(&w[i + 3 + size_t(4 * k)], u) ? ean_digit_of(&w[i + 3 + size_t(4 * k)], false, set) : -1;
            if (v < 0) {
                return false;
            }
            d[size_t(k)] = char('0' + v);
        }
        if (!linear_unit(&w[i + 19], 5, u)) {
            return false;
        }
        for (int k = 0; k < 4; ++k) {
            char set;
            const int v = ean_digit_width(&w[i + 24 + size_t(4 * k)], u) ? ean_digit_of(&w[i + 24 + size_t(4 * k)], false, set) : -1;
            if (v < 0) {
                return false;
            }
            d[size_t(4 + k)] = char('0' + v);
        }
        if (!linear_unit(&w[i + 40], 3, u) || (i + 44 < w.size() && w[i + 43] < 3 * u)) {
            return false;
        }
        if (gtin_check(d.substr(0, 7)) != d[7] - '0') {
            return false;
        }
        hit.kind = BarcodeKind::ean8;
        hit.text = hit.data = d;
        hit.module = u;
        end = i + 42;
        return true;
    }

    bool upce_at(const std::vector<float>& w, size_t i, LinearHit& hit, size_t& end) {
        if (i < 1 || i + 34 > w.size()) {
            return false;
        }
        const float u = ean_module(&w[i], 33, 51);
        if (u <= 0 || !linear_unit(&w[i], 3, u)) {
            return false;
        }
        std::string six(6, '0'), parity;
        for (int k = 0; k < 6; ++k) {
            char set;
            const int v = ean_digit_width(&w[i + 3 + size_t(4 * k)], u) ? ean_digit_of(&w[i + 3 + size_t(4 * k)], true, set) : -1;
            if (v < 0) {
                return false;
            }
            six[size_t(k)] = char('0' + v);
            parity += set == 'G' ? 'E' : 'O';
        }
        if (!linear_unit(&w[i + 27], 6, u) || (i + 33 < w.size() && w[i + 33] < 5 * u)) {
            return false;
        }
        for (char ns : {'0', '1'}) {
            const std::string a = upce_expand(ns, six);
            const int check = gtin_check(a);
            std::string want = UpceParity[check];
            if (ns == '1') {
                for (char& c : want) {
                    c = c == 'E' ? 'O' : 'E';
                }
            }
            if (want == parity) {
                hit.kind = BarcodeKind::upce;
                hit.text = hit.data = std::string(1, ns) + six + char('0' + check);
                hit.module = u;
                end = i + 32;
                return true;
            }
        }
        return false;
    }

    int code128_value_of(const float* w) noexcept {
        const Code128Tables& t = code128_tables();
        double best = 1e9, second = 1e9;
        int value = -1;
        for (int v = 0; v < 106; ++v) {
            const double e = linear_error(w, t.p[v], 11);
            if (e < best) {
                second = best;
                best = e;
                value = v;
            } else if (e < second) {
                second = e;
            }
        }
        return best < 2.0 && best < second ? value : -1;
    }

    bool code128_bytes(const std::vector<int>& values, std::string& out, bool& gs1) {
        int set = values[0] - 103;   // 0 A, 1 B, 2 C
        bool shift = false, fnc4_once = false, fnc4_latch = false;
        gs1 = false;
        out.clear();
        // the data: between the start and the check (the last two: check, stop)
        for (size_t k = 1; k + 2 < values.size(); ++k) {
            const int v = values[k];
            const int use = shift ? 1 - set : set;
            shift = false;
            if (use == 2) {
                if (v < 100) {
                    out += char('0' + v / 10);
                    out += char('0' + v % 10);
                } else if (v == 100) {
                    set = 1;
                } else if (v == 101) {
                    set = 0;
                } else if (v == 102) {
                    if (k == 1) {
                        gs1 = true;
                    } else {
                        out += '\x1D';
                    }
                } else {
                    return false;
                }
                continue;
            }
            if (v < 96) {
                int c = use == 0 ? (v < 64 ? v + 32 : v - 64) : v + 32;
                if (fnc4_once != fnc4_latch) {
                    c += 128;
                }
                fnc4_once = false;
                out += char(c);
                continue;
            }
            // FNC4 is 101 in set A and 100 in set B
            const bool fnc4 = (use == 0 && v == 101) || (use == 1 && v == 100);
            if (fnc4) {
                // the next character +128; two in a row latch it
                if (fnc4_once) {
                    fnc4_latch = !fnc4_latch;
                    fnc4_once = false;
                } else {
                    fnc4_once = true;
                }
                continue;
            }
            switch (v) {
                case 96:    // FNC3: reader initialisation, nothing in the data
                case 97:    // FNC2: message append, nothing in the data
                    break;
                case 98:
                    shift = true;
                    break;
                case 99:
                    set = 2;
                    break;
                case 100:   // in A: to B
                    set = 1;
                    break;
                case 101:   // in B: to A
                    set = 0;
                    break;
                case 102:
                    if (k == 1) {
                        gs1 = true;
                    } else {
                        out += '\x1D';
                    }
                    break;
                default:
                    return false;
            }
        }
        return true;
    }

    bool code128_at(const std::vector<float>& w, size_t i, LinearHit& hit, size_t& end) {
        if (i < 1 || i + 6 + 6 + 7 > w.size()) {
            return false;
        }
        // the quiet zone before the start character first: one sum against
        // the start's 106 patterns at every element of a line
        float total = 0;
        for (int k = 0; k < 6; ++k) {
            total += w[i + size_t(k)];
        }
        const float u = total / 11;
        if (w[i - 1] < 5 * u) {
            return false;
        }
        const int start = code128_value_of(&w[i]);
        if (start < 103 || start > 105) {
            return false;
        }
        const LinearPattern& stop = code128_tables().p[106];
        std::vector<int> values = {start};
        size_t k = i + 6;
        while (true) {
            if (k + 7 <= w.size() && linear_error(&w[k], stop, 13) < 2.5) {
                break;
            }
            // the start among values: one more read while fewer than
            // Code128MostValues follow it (the writer's bound, DESIGN 1009)
            if (k + 6 > w.size() || values.size() > Code128MostValues) {
                return false;
            }
            const int v = code128_value_of(&w[k]);
            if (v < 0) {
                return false;
            }
            values.push_back(v);
            k += 6;
        }
        if (values.size() < 3 || (k + 7 < w.size() && w[k + 7] < 5 * u)) {
            return false;
        }
        long sum = values[0];
        for (size_t t = 1; t + 1 < values.size(); ++t) {
            sum += long(t) * values[t];
        }
        if (sum % 103 != values.back()) {
            return false;
        }
        values.push_back(106);
        std::string bytes;
        bool gs1;
        if (!code128_bytes(values, bytes, gs1) || bytes.empty()) {
            return false;
        }
        hit.kind = gs1 ? BarcodeKind::gs1_128 : BarcodeKind::code128;
        hit.data = bytes;
        hit.gs1 = gs1;
        hit.values = values;
        hit.module = u;
        if (gs1) {
            if (!gs1_bracketed(bytes, hit.text)) {
                hit.text = bytes;
            }
        } else {
            // the writer's text: a control character as a space, bytes past
            // 127 as their Latin-1 characters
            hit.text.clear();
            for (char c : bytes) {
                const uint8_t b = uint8_t(c);
                if (b < 32 || b == 127) {
                    hit.text += ' ';
                } else {
                    eci_put(hit.text, b);
                }
            }
        }
        end = k + 6;
        return true;
    }

    bool itf_at(const std::vector<float>& w, size_t i, LinearHit& hit, size_t& end) {
        if (i < 1 || i + 4 + 10 + 10 + 3 > w.size()) {
            return false;
        }
        const float n = (w[i] + w[i + 1] + w[i + 2] + w[i + 3]) / 4;
        if (!linear_unit(&w[i], 4, n) || w[i - 1] < 10 * n) {
            return false;
        }
        std::string digits;
        size_t k = i + 4;
        while (true) {
            // the stop: wide bar, narrow space, narrow bar, then quiet
            if (k + 3 <= w.size() && w[k] > 1.8f * n && w[k + 1] < 1.6f * n && w[k + 2] < 1.6f * n &&
                (k + 3 == w.size() || w[k + 3] >= 10 * n) && digits.size() >= 6) {
                break;
            }
            // a pair more read while it stays within ItfMostDigits (the
            // writer's bound, DESIGN 1009)
            if (k + 10 > w.size() || digits.size() + 2 > ItfMostDigits) {
                return false;
            }
            float lo = 1e9f, hi = 0;
            for (int t = 0; t < 10; ++t) {
                lo = std::min(lo, w[k + size_t(t)]);
                hi = std::max(hi, w[k + size_t(t)]);
            }
            if (hi < 1.8f * lo) {
                return false;
            }
            const float mid = (lo + hi) / 2;
            for (int half = 0; half < 2; ++half) {
                char pattern[6] = {};
                int wide = 0;
                for (int t = 0; t < 5; ++t) {
                    const bool is_wide = w[k + size_t(2 * t + half)] > mid;
                    pattern[t] = is_wide ? 'w' : 'n';
                    wide += is_wide;
                }
                if (wide != 2) {
                    return false;
                }
                int d = -1;
                for (int v = 0; v < 10; ++v) {
                    if (std::string_view(pattern, 5) == ItfDigits[v]) {
                        d = v;
                    }
                }
                if (d < 0) {
                    return false;
                }
                digits += char('0' + d);
            }
            k += 10;
        }
        hit.kind = BarcodeKind::itf;
        hit.text = hit.data = digits;
        hit.module = n;
        end = k + 2;
        return true;
    }

    bool linear_wide(const float* w, int n, int lo_wide, int hi_wide, uint32_t& bits, float& narrow) noexcept {
        float lo = 1e9f, hi = 0;
        for (int i = 0; i < n; ++i) {
            lo = std::min(lo, w[i]);
            hi = std::max(hi, w[i]);
        }
        if (hi < 1.8f * lo) {
            return false;
        }
        const float mid = (lo + hi) / 2;
        bits = 0;
        int wide = 0;
        float sum = 0;
        int count = 0;
        for (int i = 0; i < n; ++i) {
            const bool is_wide = w[i] > mid;
            bits = bits << 1 | uint32_t(is_wide);
            wide += is_wide;
            if (!is_wide) {
                sum += w[i];
                ++count;
            }
        }
        narrow = count ? sum / count : lo;
        return wide >= lo_wide && wide <= hi_wide;
    }

    bool code39_at(const std::vector<float>& w, size_t i, const Code39Options& o, LinearHit& hit, size_t& end) {
        if (i < 1 || i + 9 * 3 + 2 > w.size()) {
            return false;
        }
        uint32_t bits;
        float n;
        if (!linear_wide(&w[i], 9, 3, 3, bits, n) || bits != Code39Wide[43] || w[i - 1] < 5 * n) {
            return false;
        }
        std::string symbols;
        size_t k = i + 10;
        while (true) {
            // the stop read at Code39MostSymbols (the writer's bound, DESIGN 1009)
            if (k + 9 > w.size() || symbols.size() > Code39MostSymbols || w[k - 1] > 5 * n) {
                return false;   // a gap wider than a character's: not one symbol
            }
            float nn;
            if (!linear_wide(&w[k], 9, 3, 3, bits, nn)) {
                return false;
            }
            int value = -1;
            for (int v = 0; v < 44; ++v) {
                if (Code39Wide[v] == bits) {
                    value = v;
                }
            }
            if (value < 0) {
                return false;
            }
            if (value == 43) {
                break;
            }
            symbols += Code39Chars[value];
            k += 10;
        }
        if (symbols.empty() || (k + 9 < w.size() && w[k + 9] < 5 * n)) {
            return false;
        }
        hit.raw = symbols;
        if (o.check) {
            if (symbols.size() < 2) {
                return false;
            }
            int sum = 0;
            for (size_t t = 0; t + 1 < symbols.size(); ++t) {
                sum += code39_value(symbols[t]);
            }
            if (Code39Chars[sum % 43] != symbols.back()) {
                return false;
            }
            symbols.pop_back();
        }
        std::string data;
        if (o.full_ascii) {
            for (size_t t = 0; t < symbols.size(); ++t) {
                const char c = symbols[t];
                if (c == '$' || c == '%' || c == '/' || c == '+') {
                    if (t + 1 >= symbols.size()) {
                        return false;
                    }
                    const int x = code39_pair(c, symbols[++t]);
                    if (x < 0) {
                        return false;
                    }
                    data += char(x);
                } else {
                    data += c;
                }
            }
        } else {
            data = symbols;
        }
        hit.kind = BarcodeKind::code39;
        hit.text = hit.data = data;
        hit.module = n;
        end = k + 8;
        return true;
    }

    bool codabar_at(const std::vector<float>& w, size_t i, LinearHit& hit, size_t& end) {
        if (i < 1 || i + 8 * 6 > w.size()) {
            return false;
        }
        auto char_at = [&](size_t k, float& n) {
            uint32_t bits;
            if (!linear_wide(&w[k], 7, 2, 3, bits, n)) {
                return -1;
            }
            for (int v = 0; v < 20; ++v) {
                if (CodabarWide[v] == bits) {
                    return v;
                }
            }
            return -1;
        };
        float n;
        const int start = char_at(i, n);
        if (start < 16 || w[i - 1] < 5 * n) {
            return false;
        }
        std::string all(1, CodabarChars[start]);
        size_t k = i + 8;
        while (true) {
            // the start and the stop among all: one more read while it holds
            // fewer than CodabarMostSymbols (the writer's bound, DESIGN 1009)
            if (k + 7 > w.size() || all.size() >= CodabarMostSymbols || w[k - 1] > 4 * n) {
                return false;
            }
            float nn;
            const int v = char_at(k, nn);
            if (v < 0) {
                return false;
            }
            all += CodabarChars[v];
            if (v >= 16) {
                break;
            }
            k += 8;
        }
        if (all.size() < 6 || (k + 7 < w.size() && w[k + 7] < 5 * n)) {
            return false;   // four data characters at least: Codabar's false readings are many
        }
        hit.kind = BarcodeKind::codabar;
        hit.text = all.substr(1, all.size() - 2);
        hit.data = all;
        hit.module = n;
        end = k + 6;
        return true;
    }

    Code93Tables::Code93Tables() {
        for (int v = 0; v < 48; ++v) {
            std::string bits;
            for (int k = 8; k >= 0; --k) {
                bits += char('0' + ((Code93Modules[v] >> k) & 1));
            }
            p[v] = linear_pattern_of_bits(bits);
        }
    }

    int code93_value_of(const float* w) noexcept {
        static const Code93Tables t;
        double best = 1e9, second = 1e9;
        int value = -1;
        for (int v = 0; v < 48; ++v) {
            const double e = linear_error(w, t.p[v], 9);
            if (e < best) {
                second = best;
                best = e;
                value = v;
            } else if (e < second) {
                second = e;
            }
        }
        return best < 1.5 && best < second ? value : -1;
    }

    bool code93_at(const std::vector<float>& w, size_t i, LinearHit& hit, size_t& end) {
        if (i < 1 || i + 6 * 4 + 1 > w.size()) {
            return false;
        }
        // the quiet zone first, as Code 128's
        float total = 0;
        for (int k = 0; k < 6; ++k) {
            total += w[i + size_t(k)];
        }
        const float u = total / 9;
        if (w[i - 1] < 5 * u || code93_value_of(&w[i]) != Code93Star) {
            return false;
        }
        std::vector<int> values;
        size_t k = i + 6;
        while (true) {
            // the stop read at Code93MostValues (the writer's bound, DESIGN 1009)
            if (k + 6 > w.size() || values.size() > Code93MostValues) {
                return false;
            }
            const int v = code93_value_of(&w[k]);
            if (v < 0) {
                return false;
            }
            k += 6;
            if (v == Code93Star) {
                break;
            }
            values.push_back(v);
        }
        // the termination bar and the quiet zone
        if (k >= w.size() || w[k] > 2 * u || (k + 1 < w.size() && w[k + 1] < 5 * u) || values.size() < 3) {
            return false;
        }
        const int kc = values.back();
        values.pop_back();
        const int c = values.back();
        values.pop_back();
        if (code93_check(values, 20) != c) {
            return false;
        }
        values.push_back(c);
        if (code93_check(values, 15) != kc) {
            return false;
        }
        values.pop_back();
        std::string data;
        for (size_t t = 0; t < values.size(); ++t) {
            const int v = values[t];
            if (v < 43) {
                data += Code39Chars[v];
                continue;
            }
            if (t + 1 >= values.size() || values[t + 1] < 10 || values[t + 1] > 35) {
                return false;
            }
            static constexpr char Shift[4] = {'$', '%', '/', '+'};
            const int x = code39_pair(Shift[v - 43], char('A' + values[++t] - 10));
            if (x < 0) {
                return false;
            }
            data += char(x);
        }
        hit.kind = BarcodeKind::code93;
        hit.text = hit.data = data;
        hit.module = u;
        end = k;
        return true;
    }

    bool ean_add_on_at(const std::vector<float>& w, size_t end, float u, std::string& out, size_t& last) {
        const size_t g = end + 1;
        // the gap, the guard's three elements and an EAN-2's ten at least
        if (g + 4 + 10 > w.size() || w[g] < 6 * u || w[g] > 13 * u) {
            return false;
        }
        if (!linear_unit(&w[g + 1], 2, u) || w[g + 3] < 1.4f * u || w[g + 3] > 2.8f * u) {
            return false;
        }
        for (int digits : {5, 2}) {
            const size_t need = size_t(4 * digits + 2 * (digits - 1));
            if (g + 4 + need > w.size()) {
                continue;
            }
            std::string d, parity;
            size_t k = g + 4;
            bool ok = true;
            for (int t = 0; t < digits && ok; ++t) {
                if (t) {
                    ok = linear_unit(&w[k], 2, u);
                    k += 2;
                }
                char set;
                const int v = ok ? ean_digit_of(&w[k], true, set) : -1;
                ok = v >= 0;
                if (ok) {
                    d += char('0' + v);
                    parity += set;
                    k += 4;
                }
            }
            if (!ok || (k < w.size() && w[k] < 3 * u && k + 1 < w.size())) {
                continue;
            }
            if (ean_add_on_parity(d) != parity) {
                continue;
            }
            out = d;
            last = k - 1;
            return true;
        }
        return false;
    }

    void linear_line(const ScanElements& e, LinearKinds kinds, const Code39Options& code39, int line, int region,
                            std::vector<LinearHit>& hits) {
        const std::vector<float>& w = e.widths;
        for (size_t i = 1; i < w.size(); i += 2) {
            LinearHit hit;
            size_t end = 0;
            bool ok = false;
            if (!ok && (linear_wants(kinds, BarcodeKind::ean13) || linear_wants(kinds, BarcodeKind::upca))) {
                ok = ean13_at(w, i, hit, end);
            }
            if (!ok && linear_wants(kinds, BarcodeKind::ean8)) {
                ok = ean8_at(w, i, hit, end);
            }
            if (!ok && linear_wants(kinds, BarcodeKind::upce)) {
                ok = upce_at(w, i, hit, end);
            }
            if (!ok && (linear_wants(kinds, BarcodeKind::code128) || linear_wants(kinds, BarcodeKind::gs1_128))) {
                ok = code128_at(w, i, hit, end);
            }
            if (!ok && linear_wants(kinds, BarcodeKind::itf)) {
                ok = itf_at(w, i, hit, end);
            }
            if (!ok && linear_wants(kinds, BarcodeKind::code39)) {
                ok = code39_at(w, i, code39, hit, end);
            }
            if (!ok && linear_wants(kinds, BarcodeKind::code93)) {
                ok = code93_at(w, i, hit, end);
            }
            if (!ok && linear_wants(kinds, BarcodeKind::codabar)) {
                ok = codabar_at(w, i, hit, end);
            }
            if (!ok) {
                continue;
            }
            if (hit.kind == BarcodeKind::ean13 || hit.kind == BarcodeKind::upce) {
                size_t last;
                if (ean_add_on_at(w, end, float(hit.module), hit.add_on, last)) {
                    end = last;
                }
            }
            // an EAN-13 of a leading 0 is the UPC-A it draws
            if (hit.kind == BarcodeKind::ean13 && hit.text[0] == '0' &&
                (linear_wants(kinds, BarcodeKind::upca) || !linear_wants(kinds, BarcodeKind::ean13))) {
                hit.kind = BarcodeKind::upca;
                hit.text = hit.data = hit.text.substr(1);
            }
            if (!linear_wants(kinds, hit.kind)) {
                continue;
            }
            hit.from = e.at(e.starts[i]);
            hit.to = e.at(e.starts[end] + e.widths[end]);
            hit.line = line;
            hit.region = region;
            hits.push_back(std::move(hit));
            i = end;   // past the symbol (end is a bar: the loop's step lands on the next bar)
        }
    }

    bool linear_rebuild(const LinearHit& h, BarcodeSymbol& s) {
        expected<BarcodeSymbol, error> made = unexpected(error());
        switch (h.kind) {
            case BarcodeKind::ean13: made = ean13_encode(h.text); break;
            case BarcodeKind::upca: made = upca_encode(h.text); break;
            case BarcodeKind::ean8: made = ean8_encode(h.text); break;
            case BarcodeKind::upce: made = upce_encode(h.text); break;
            case BarcodeKind::itf: made = itf_encode(h.text); break;
            case BarcodeKind::code39: made = code39_encode(h.raw, {false, false}); break;
            case BarcodeKind::code93: made = code93_encode(h.data); break;
            case BarcodeKind::codabar: made = codabar_encode(h.data); break;
            case BarcodeKind::code128:
            case BarcodeKind::gs1_128: {
                BarcodeSymbol c;
                c.kind = h.kind;
                for (int v : h.values) {
                    c.bars(Code128Patterns[v]);
                }
                c.width = uint32_t(c.modules.size());
                c.quiet = 10;
                c.bar_height = std::max<uint32_t>(32, c.width * 15 / 100);
                made = std::move(c);
                break;
            }
            default: return false;
        }
        if (!made) {
            return false;
        }
        if (!h.add_on.empty() && !ean_add_on(*made, h.add_on)) {
            return false;
        }
        s = std::move(*made);
        s.text = h.text;
        s.data = h.data;
        s.gs1 = h.gs1;
        return true;
    }

    void linear_group(std::vector<LinearHit>& hits, double scale, ScanBudget& budget, std::vector<BarcodeRead>& results) {
        std::vector<uint8_t> taken(hits.size(), 0);
        for (size_t a = 0; a < hits.size(); ++a) {
            if (taken[a]) {
                continue;
            }
            if (!budget.spend(hits.size() - a)) {
                return;
            }
            std::vector<size_t> group = {a};
            taken[a] = 1;
            const ScanPoint ca = (hits[a].from + hits[a].to) * 0.5;
            const double len = scan_distance(hits[a].from, hits[a].to);
            for (size_t b = a + 1; b < hits.size(); ++b) {
                if (taken[b] || hits[b].kind != hits[a].kind || hits[b].text != hits[a].text) {
                    continue;
                }
                const ScanPoint cb = (hits[b].from + hits[b].to) * 0.5;
                if (scan_distance(ca, cb) < len) {
                    group.push_back(b);
                    taken[b] = 1;
                }
            }
            std::vector<int> lines;
            for (size_t g : group) {
                if (std::find(lines.begin(), lines.end(), hits[g].line) == lines.end()) {
                    lines.push_back(hits[g].line);
                }
            }
            if (int(lines.size()) < linear_agreement(hits[a].kind)) {
                continue;
            }
            // the add-on: the one the most lines read (a line that missed it
            // crossed the main symbol alone, and reads no add-on)
            if (!budget.spend(uint64_t(group.size()) * group.size())) {
                return;
            }
            std::string add_on;
            size_t best = 0;
            for (size_t g : group) {
                if (hits[g].add_on.empty()) {
                    continue;
                }
                size_t n = 0;
                for (size_t o : group) {
                    n += hits[o].add_on == hits[g].add_on;
                }
                if (n > best) {
                    best = n;
                    add_on = hits[g].add_on;
                }
            }
            hits[a].add_on = add_on;
            BarcodeRead r;
            if (!linear_rebuild(hits[a], r.symbol)) {
                continue;
            }
            // the corners: the outermost lines across the bars, ordered so
            // that the reading direction is the top edge's
            const ScanPoint dir = hits[a].to - hits[a].from;
            const ScanPoint down{-dir.y, dir.x};
            size_t first = group[0], last = group[0];
            for (size_t g : group) {
                const double o = scan_dot((hits[g].from + hits[g].to) * 0.5, down);
                if (o < scan_dot((hits[first].from + hits[first].to) * 0.5, down)) {
                    first = g;
                }
                if (o > scan_dot((hits[last].from + hits[last].to) * 0.5, down)) {
                    last = g;
                }
            }
            r.found.add(hits[a].data, -1);
            r.found.gs1 = hits[a].gs1;
            r.found.shown = hits[a].text;
            r.found.has_shown = true;
            r.found.corners[0] = hits[first].from * scale;
            r.found.corners[1] = hits[first].to * scale;
            r.found.corners[2] = hits[last].to * scale;
            r.found.corners[3] = hits[last].from * scale;
            if (scan_seen(results, r.found.centre(), r.found.size(), budget)) {
                continue;
            }
            r.symbol.text = hits[a].text;
            r.symbol.add_on = hits[a].add_on;
            results.push_back(std::move(r));
        }
    }

    void linear_scan(const ScanPass& pass, LinearKinds kinds, const Code39Options& code39, bool fast, std::vector<BarcodeRead>& results) {
        const ScanLuma& l = *pass.luma;
        const std::vector<ScanRegion> regions = scan_regions(l);
        const auto lines = scan_line_set(l, regions, fast);
        std::vector<LinearHit> hits;
        ScanElements e;
        int index = 0;
        for (const auto& [a, b] : lines) {
            // the line's edges by the smoothed slope, then, when they read
            // nothing, by the fine one (modules of one or two pixels)
            const size_t before = hits.size();
            for (const bool fine : {false, true}) {
                scan_line_elements(l, a, b, pass.inverted, e, fine);
                if (e.widths.size() < 8) {
                    continue;
                }
                linear_line(e, kinds, code39, index, -1, hits);
                linear_line(e.reversed(), kinds, code39, index, -1, hits);
                if (hits.size() != before) {
                    break;
                }
            }
            ++index;
        }
        linear_group(hits, pass.scale, *pass.budget, results);
    }
}
