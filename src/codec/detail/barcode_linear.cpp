//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/barcode_linear.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/barcode.h>
#include <sgcl/codec/error.h>
#include <sgcl/core/expected.h>
#include <src/codec/detail/barcode_linear.h>
#include <src/codec/detail/gs1_ais.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    namespace {
        error code128_too_large() noexcept {
            return linear_too_large("barcode: Code 128 holds at most 199 data symbol characters (199 letters, 398 digits), what barcode::read reads back");
        }
    }

    void BarcodeSymbol::bars(const char* widths, bool dark_first) {
        bool dark = dark_first;
        for (const char* p = widths; *p; ++p, dark = !dark) {
            modules.insert(modules.end(), size_t(*p - '0'), uint8_t(dark));
        }
    }

    std::vector<int> code128_values(const std::vector<int>& in) {
        const size_t n = in.size();
        constexpr int64_t Inf = int64_t(1) << 60;
        constexpr int64_t Char = int64_t(1) << 20;   // a symbol character; 1 more for each element in A
        // cost[i][s]: the least characters for the first i elements, in set s after them
        std::vector<std::array<int64_t, 3>> cost(n + 1, {Inf, Inf, Inf});
        struct Step {
            int8_t from = -1;   // the set before
            uint8_t take = 0;   // elements taken
            bool shift = false;
            bool switched = false;
        };
        std::vector<std::array<Step, 3>> how(n + 1);
        auto in_a = [](int c) { return c == Fnc1Element || (c >= 0 && c < 96); };
        auto in_b = [](int c) { return c == Fnc1Element || (c >= 32 && c < 128); };
        auto digit = [&](size_t i) { return i < n && in[i] >= '0' && in[i] <= '9'; };
        for (int s = 0; s < 3; ++s) {
            cost[0][s] = Char;   // the start character of the set
        }
        for (size_t i = 0; i < n; ++i) {
            for (int s = 0; s < 3; ++s) {
                if (cost[i][s] >= Inf) {
                    continue;
                }
                for (int t = 0; t < 3; ++t) {
                    const int64_t base = cost[i][s] + (t != s ? Char : 0) + (t == 0 ? 1 : 0);
                    size_t take = 0;
                    if (t == 0 && in_a(in[i])) {
                        take = 1;
                    } else if (t == 1 && in_b(in[i])) {
                        take = 1;
                    } else if (t == 2 && in[i] == Fnc1Element) {
                        take = 1;
                    } else if (t == 2 && digit(i) && digit(i + 1)) {
                        take = 2;
                    }
                    if (take && base + Char < cost[i + take][t]) {
                        cost[i + take][t] = base + Char;
                        how[i + take][t] = Step{int8_t(s), uint8_t(take), false, t != s};
                    }
                }
                // a shift: one character of the other of A and B, staying in s
                if (s < 2) {
                    const int o = 1 - s;
                    const int64_t shifted = cost[i][s] + 2 * Char + (o == 0 ? 1 : 0);
                    if ((o == 0 ? in_a(in[i]) : in_b(in[i])) && in[i] != Fnc1Element && shifted < cost[i + 1][s]) {
                        cost[i + 1][s] = shifted;
                        how[i + 1][s] = Step{int8_t(s), 1, true, false};
                    }
                }
            }
        }
        int best = 0;
        for (int s = 1; s < 3; ++s) {
            if (cost[n][s] < cost[n][best]) {
                best = s;
            }
        }
        // back from the end: the steps in reverse, then their values
        struct Taken {
            size_t at;
            int set;
            Step step;
        };
        std::vector<Taken> path;
        size_t i = n;
        int s = best;
        while (i > 0) {
            const Step st = how[i][s];
            path.push_back({i - st.take, s, st});
            i -= st.take;
            s = st.shift ? s : st.from;
        }
        std::reverse(path.begin(), path.end());
        std::vector<int> v;
        const int first = path.empty() ? best : (path[0].step.shift ? path[0].set : path[0].step.from);
        v.push_back(Code128StartA + first);
        auto value_in = [](int set, int c) {
            if (c == Fnc1Element) {
                return Code128Fnc1;
            }
            return set == 0 ? (c < 32 ? c + 64 : c - 32) : c - 32;
        };
        for (const Taken& t : path) {
            if (t.step.shift) {
                v.push_back(Code128Shift);
                v.push_back(value_in(1 - t.set, in[t.at]));
                continue;
            }
            if (t.step.switched) {
                v.push_back(t.set == 2 ? Code128ToC : t.set == 1 ? 100 : 101);
            }
            if (t.set == 2 && in[t.at] != Fnc1Element) {
                v.push_back((in[t.at] - '0') * 10 + (in[t.at + 1] - '0'));
            } else {
                v.push_back(value_in(t.set, in[t.at]));
            }
        }
        // the check: the start's value and each value times its position,
        // modulo 103, reduced at each step (a position reduced first, so no
        // product passes 102 x 106 whatever the length)
        uint32_t sum = uint32_t(v[0]) % 103;
        for (size_t k = 1; k < v.size(); ++k) {
            sum = (sum + uint32_t(k % 103) * uint32_t(v[k])) % 103;
        }
        v.push_back(int(sum));
        v.push_back(Code128Stop);
        return v;
    }

    BarcodeSymbol code128_symbol(const std::vector<int>& values, BarcodeKind kind, std::string text) {
        BarcodeSymbol s;
        s.kind = kind;
        s.modules.reserve(11 * values.size() + 2);
        for (int value : values) {
            s.bars(Code128Patterns[value]);
        }
        s.width = uint32_t(s.modules.size());
        s.text = std::move(text);
        s.quiet = 10;
        s.bar_height = std::max<uint32_t>(32, s.width * 15 / 100);   // at least 15% of the length (ISO/IEC 15417 5.3.3)
        return s;
    }

    expected<BarcodeSymbol, error> code128_encode(std::string_view text) {
        // two digits a symbol character at most: a longer text cannot fit
        if (text.size() > 2 * (Code128MostValues - 1)) {
            return unexpected(code128_too_large());
        }
        std::vector<int> e;
        for (unsigned char c : text) {
            if (c > 127) {
                return unexpected(barcode_refused("barcode: Code 128 holds ASCII 0..127"));
            }
            e.push_back(c);
        }
        if (e.empty()) {
            return unexpected(barcode_refused("barcode: no data"));
        }
        std::string shown;
        for (unsigned char c : text) {
            shown += c >= 32 && c < 127 ? char(c) : ' ';
        }
        const std::vector<int> values = code128_values(e);
        if (values.size() - 2 > Code128MostValues) {   // the start and the stop aside
            return unexpected(code128_too_large());
        }
        BarcodeSymbol s = code128_symbol(values, BarcodeKind::code128, shown);
        s.data = std::string(text);
        return s;
    }

    int gs1_predefined_length(const std::string& ai) noexcept {
        static constexpr struct {
            char a, b;
            int length;
        } Table[] = {{'0', '0', 20}, {'0', '1', 16}, {'0', '2', 16}, {'0', '3', 16}, {'0', '4', 18}, {'1', '1', 8}, {'1', '2', 8},
                     {'1', '3', 8},  {'1', '4', 8},  {'1', '5', 8},  {'1', '6', 8},  {'1', '7', 8},  {'1', '8', 8}, {'1', '9', 8},
                     {'2', '0', 4},  {'3', '1', 10}, {'3', '2', 10}, {'3', '3', 10}, {'3', '4', 10}, {'3', '5', 10}, {'3', '6', 10},
                     {'4', '1', 16}};
        for (const auto& t : Table) {
            if (ai[0] == t.a && ai[1] == t.b) {
                return t.length;
            }
        }
        return 0;
    }

    const Gs1Ai* gs1_ai(std::string_view ai) noexcept {
        auto find = [](std::string_view key) -> const Gs1Ai* {
            const Gs1Ai* end = Gs1Ais + std::size(Gs1Ais);
            const Gs1Ai* at = std::lower_bound(Gs1Ais, end, key, [](const Gs1Ai& r, std::string_view k) { return std::string_view(r.ai) < k; });
            return at != end && std::string_view(at->ai) == key ? at : nullptr;
        };
        if (const Gs1Ai* exact = find(ai)) {
            return exact;
        }
        // the AIs whose fourth digit is a decimal point's position or a
        // sequence number ("310n", "703s")
        if (ai.size() == 4) {
            char key[4] = {ai[0], ai[1], ai[2], 'n'};
            if (const Gs1Ai* r = find(std::string_view(key, 4))) {
                return r;
            }
            key[3] = 's';
            return find(std::string_view(key, 4));
        }
        return nullptr;
    }

    static bool gs1_in_set(char set, unsigned char c) noexcept {
        const uint64_t* bits = set == 'X' ? Gs1Set82 : set == 'Y' ? Gs1Set39 : Gs1Set64;
        switch (set) {
            case 'N': return c >= '0' && c <= '9';
            case '-': return c == '-';
            default: return c < 128 && ((bits[c >> 6] >> (c & 63)) & 1) != 0;
        }
    }

    // Why an AI's data is refused, or null: each part of its format of its
    // length and character set, the decimal point's position within the data
    static const char* gs1_data_refused(const Gs1Ai& r, std::string_view ai, std::string_view data) noexcept {
        size_t at = 0;
        size_t last_length = 0;
        for (uint8_t k = 0; k < r.parts; ++k) {
            const Gs1Part& p = r.part[k];
            const bool last = k + 1 == r.parts;
            // only the last part varies or may be left out (the generator
            // asserts it): the others take exactly their length
            const size_t length = last ? data.size() - at : p.max;
            if (!last && data.size() - at < length) {
                return "barcode: GS1 data shorter than its AI's format";
            }
            if (!(p.optional && length == 0) && (length < p.min || length > p.max)) {
                return "barcode: GS1 data of another length than its AI's format";
            }
            for (size_t i = at; i < at + length; ++i) {
                if (!gs1_in_set(p.set, uint8_t(data[i]))) {
                    return p.set == 'N' ? "barcode: GS1 data of a non-digit where its AI's format asks for digits"
                                        : "barcode: GS1 data of a character outside its AI's character set";
                }
            }
            at += length;
            last_length = length;
        }
        // a decimal point's position: at most the digits of the last part
        // less one (GS1 General Specifications 7.8.7)
        if (r.ai[3] == 'n' && size_t(ai[3] - '0') + 1 > last_length) {
            return "barcode: a GS1 AI whose decimal point lies past its data";
        }
        return nullptr;
    }

    expected<std::vector<int>, error> gs1_elements(std::string_view text) {
        if (text.empty()) {
            return unexpected(barcode_refused("barcode: no data"));
        }
        std::vector<int> e;
        e.reserve(text.size() + 1);
        e.push_back(Fnc1Element);
        size_t i = 0;
        while (i < text.size()) {
            if (text[i] != '(') {
                return unexpected(barcode_refused("barcode: GS1 data as (AI)data, each AI in parentheses"));
            }
            const size_t close = text.find(')', i);
            if (close == std::string_view::npos) {
                return unexpected(barcode_refused("barcode: an AI without its ')'"));
            }
            const std::string_view ai = text.substr(i + 1, close - i - 1);
            if (ai.size() < 2 || ai.size() > 4 || !std::all_of(ai.begin(), ai.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                return unexpected(barcode_refused("barcode: an AI of other than two to four digits"));
            }
            const size_t next = text.find('(', close);
            const std::string_view data = text.substr(close + 1, (next == std::string_view::npos ? text.size() : next) - close - 1);
            if (data.empty()) {
                return unexpected(barcode_refused("barcode: an AI without data"));
            }
            const Gs1Ai* r = gs1_ai(ai);
            if (!r) {
                return unexpected(barcode_refused("barcode: an AI the GS1 General Specifications do not assign"));
            }
            if (const char* why = gs1_data_refused(*r, ai, data)) {
                return unexpected(barcode_refused(why));
            }
            // the keys of a check digit: SSCC (00) of 18 digits, GTIN (01)
            // and the GTIN of the contents (02) of 14, the last the mod-10
            // check of those before it (weights 3, 1, 3 ... from the right)
            if (ai == "00" || ai == "01" || ai == "02") {
                const std::string digits(data);
                if (gtin_check(digits.substr(0, digits.size() - 1)) != digits.back() - '0') {
                    return unexpected(barcode_refused("barcode: an SSCC (00) or GTIN (01, 02) whose check digit does not match"));
                }
            }
            // FNC1 after an element string of no predefined length (Table
            // 7-6, by the AI's first two digits) but the last
            const int fixed = gs1_predefined_length(std::string(ai));
            e.insert(e.end(), ai.begin(), ai.end());
            e.insert(e.end(), data.begin(), data.end());
            i = next == std::string_view::npos ? text.size() : next;
            if (!fixed && i < text.size()) {
                e.push_back(Fnc1Element);
            }
        }
        return e;
    }

    std::string gs1_raw(const std::vector<int>& e) {
        std::string out;
        for (size_t i = 1; i < e.size(); ++i) {
            out += e[i] == Fnc1Element ? '\x1D' : char(e[i]);
        }
        return out;
    }

    expected<BarcodeSymbol, error> gs1_128_encode(std::string_view text) {
        // at most 48 data characters, the AIs and the FNC1 separators
        // counted (GS1 General Specifications 5.4.4.3): an element string's
        // text is its data characters and two parentheses, at least five
        // characters for three of data, so a text past 48 x 5 / 3 holds
        // more than 48 whatever it is
        if (text.size() > Gs1_128MostCharacters * 5 / 3) {
            return unexpected(gs1_128_too_large());
        }
        auto e = gs1_elements(text);
        if (!e) {
            return unexpected(e.error());
        }
        if (e->size() - 1 > Gs1_128MostCharacters) {
            return unexpected(gs1_128_too_large());
        }
        BarcodeSymbol s = code128_symbol(code128_values(*e), BarcodeKind::gs1_128, std::string(text));
        s.data = gs1_raw(*e);
        s.gs1 = true;
        return s;
    }

    std::string ean_digit(int d, char set) {
        std::string s = EanL[d];
        if (set == 'L') {
            return s;
        }
        for (char& c : s) {
            c = c == '1' ? '0' : '1';
        }
        if (set == 'G') {
            std::reverse(s.begin(), s.end());
        }
        return s;
    }

    int gtin_check(const std::string& d) noexcept {
        int sum = 0;
        for (size_t i = 0; i < d.size(); ++i) {
            const int w = (d.size() - i) % 2 == 1 ? 3 : 1;
            sum += (d[i] - '0') * w;
        }
        return (10 - sum % 10) % 10;
    }

    expected<std::string, error> with_check(std::string_view in, size_t body) {
        if (!std::all_of(in.begin(), in.end(), [](char c) { return c >= '0' && c <= '9'; }) || (in.size() != body && in.size() != body + 1)) {
            return unexpected(barcode_refused("barcode: a number of digits the symbology does not take"));
        }
        std::string d(in.substr(0, body));
        const char check = char('0' + gtin_check(d));
        if (in.size() == body + 1 && in[body] != check) {
            return unexpected(barcode_refused("barcode: a check digit that does not match"));
        }
        return d + check;
    }

    BarcodeSymbol ean13_of(const std::string& d, BarcodeKind kind, std::string text) {
        BarcodeSymbol s;
        s.kind = kind;
        s.pattern("101");
        const char* parity = EanParity[d[0] - '0'];
        for (int i = 1; i <= 6; ++i) {
            s.pattern(ean_digit(d[size_t(i)] - '0', parity[i - 1]).c_str());
        }
        s.pattern("01010");
        for (int i = 7; i <= 12; ++i) {
            s.pattern(ean_digit(d[size_t(i)] - '0', 'R').c_str());
        }
        s.pattern("101");
        s.width = uint32_t(s.modules.size());
        s.text = std::move(text);
        s.quiet = 11;            // EAN-13's left one (the right is 7)
        s.bar_height = 69;       // 22.85 mm at the nominal 0.33 mm module
        return s;
    }

    expected<BarcodeSymbol, error> ean13_encode(std::string_view in) {
        auto d = with_check(in, 12);
        if (!d) {
            return unexpected(d.error());
        }
        return ean13_of(*d, BarcodeKind::ean13, *d);
    }

    expected<BarcodeSymbol, error> upca_encode(std::string_view in) {
        auto d = with_check(in, 11);
        if (!d) {
            return unexpected(d.error());
        }
        BarcodeSymbol s = ean13_of("0" + *d, BarcodeKind::upca, *d);
        s.quiet = 9;
        return s;
    }

    expected<BarcodeSymbol, error> ean8_encode(std::string_view in) {
        auto d = with_check(in, 7);
        if (!d) {
            return unexpected(d.error());
        }
        BarcodeSymbol s;
        s.kind = BarcodeKind::ean8;
        s.pattern("101");
        for (int i = 0; i < 4; ++i) {
            s.pattern(ean_digit((*d)[size_t(i)] - '0', 'L').c_str());
        }
        s.pattern("01010");
        for (int i = 4; i < 8; ++i) {
            s.pattern(ean_digit((*d)[size_t(i)] - '0', 'R').c_str());
        }
        s.pattern("101");
        s.width = uint32_t(s.modules.size());
        s.text = *d;
        s.quiet = 7;
        s.bar_height = 55;   // 18.23 mm at 0.33 mm
        return s;
    }

    std::string upce_expand(char ns, const std::string& e) {
        const char last = e[5];
        std::string a(1, ns);
        if (last <= '2') {
            a += e.substr(0, 2) + last + "0000" + e.substr(2, 3);
        } else if (last == '3') {
            a += e.substr(0, 3) + "00000" + e.substr(3, 2);
        } else if (last == '4') {
            a += e.substr(0, 4) + "00000" + e[4];
        } else {
            a += e.substr(0, 5) + "0000" + last;
        }
        return a;   // 11 digits, the check to come
    }

    expected<BarcodeSymbol, error> upce_encode(std::string_view in) {
        if (!std::all_of(in.begin(), in.end(), [](char c) { return c >= '0' && c <= '9'; }) || in.size() < 6 || in.size() > 8) {
            return unexpected(barcode_refused("barcode: UPC-E of 6, 7 or 8 digits"));
        }
        const char ns = in.size() >= 7 ? in[0] : '0';
        if (ns != '0' && ns != '1') {
            return unexpected(barcode_refused("barcode: UPC-E of a number system other than 0 or 1"));
        }
        const std::string six(in.substr(in.size() >= 7 ? 1 : 0, 6));
        const std::string upca = upce_expand(ns, six);
        const char check = char('0' + gtin_check(upca));
        if (in.size() == 8 && in[7] != check) {
            return unexpected(barcode_refused("barcode: a check digit that does not match"));
        }
        BarcodeSymbol s;
        s.kind = BarcodeKind::upce;
        s.pattern("101");
        const char* parity = UpceParity[check - '0'];
        for (int i = 0; i < 6; ++i) {
            const bool even = (parity[i] == 'E') != (ns == '1');
            s.pattern(ean_digit(six[size_t(i)] - '0', even ? 'G' : 'L').c_str());
        }
        s.pattern("010101");
        s.width = uint32_t(s.modules.size());
        s.text = std::string(1, ns) + six + check;
        s.quiet = 9;
        s.bar_height = 69;
        return s;
    }

    expected<BarcodeSymbol, error> itf_encode(std::string_view in) {
        if (in.size() > ItfMostDigits) {
            return unexpected(linear_too_large("barcode: ITF holds at most 82 digits, what barcode::read reads back"));
        }
        if (in.empty() || in.size() % 2 || !std::all_of(in.begin(), in.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            return unexpected(barcode_refused("barcode: ITF of an even number of digits"));
        }
        BarcodeSymbol s;
        s.kind = BarcodeKind::itf;
        s.modules.reserve(4 + 9 * in.size() + 5);   // the start, 9 modules a digit, the stop
        s.bars("1111");   // the start: narrow bar, space, bar, space
        for (size_t i = 0; i < in.size(); i += 2) {
            const char* a = ItfDigits[in[i] - '0'];
            const char* b = ItfDigits[in[i + 1] - '0'];
            for (int k = 0; k < 5; ++k) {
                s.modules.insert(s.modules.end(), a[k] == 'w' ? 3 : 1, uint8_t(1));   // a bar of the first digit
                s.modules.insert(s.modules.end(), b[k] == 'w' ? 3 : 1, uint8_t(0));   // a space of the second
            }
        }
        s.bars("311");   // the stop: wide bar, narrow space, narrow bar
        s.width = uint32_t(s.modules.size());
        s.text = std::string(in);
        s.quiet = 10;
        s.bar_height = std::max<uint32_t>(32, s.width * 15 / 100);
        return s;
    }
}
