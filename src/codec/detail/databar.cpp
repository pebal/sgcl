//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/databar.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/barcode.h>
#include <sgcl/codec/error.h>
#include <sgcl/core/expected.h>
#include <src/codec/detail/barcode_linear.h>
#include <src/codec/detail/databar.h>
#include <src/codec/detail/databar_tables.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    DataBarList::DataBarList(int n, int elements, int widest, bool no_narrow)
    : k(elements) {
        std::array<uint8_t, 8> w{};
        auto fill = [&](auto&& self, int at, int left, bool narrow) -> void {
            if (at == k - 1) {
                if (left >= 1 && left <= widest && (no_narrow || narrow || left == 1)) {
                    w[size_t(at)] = uint8_t(left);
                    list.push_back(w);
                }
                return;
            }
            for (int x = 1; x <= widest && x <= left - (k - 1 - at); ++x) {
                w[size_t(at)] = uint8_t(x);
                // a level an element: k - 1 calls under the first, k the
                // elements of each parity of the standard's three charsets
                // (4 in each, the only callers; 8 at most, the width array),
                // whatever the barcode; 128 KB: CodecRecursionRows.DataBarListOnASmallStack
                // rules-lint: ok depth k - 1 <= 3 calls, k = 4 in every charset of the standard (ISO/IEC 24724), no input reaches it
                self(self, at + 1, left - x, narrow || x == 1);
            }
        };
        fill(fill, 0, n, false);
    }

    int DataBarList::rank(const int* w) const noexcept {
        std::array<uint8_t, 8> key{};
        for (int i = 0; i < k; ++i) {
            key[size_t(i)] = uint8_t(w[i]);
        }
        auto it = std::lower_bound(list.begin(), list.end(), key);
        return it != list.end() && *it == key ? int(it - list.begin()) : -1;
    }

    DataBarCharset::DataBarCharset(int elements, int values, std::vector<DataBarGroup> g)
    : k(elements), total(values), groups(std::move(g)) {
        for (const auto& x : groups) {
            odd.emplace_back(x.odd_modules, k, x.odd_widest, x.odd_no_narrow);
            even.emplace_back(x.even_modules, k, x.even_widest, x.even_no_narrow);
        }
    }

    bool DataBarCharset::widths(int value, int* o, int* e) const noexcept {
        if (value < 0 || value >= total) {
            return false;
        }
        for (size_t g = groups.size(); g-- > 0;) {
            if (value < groups[g].first) {
                continue;
            }
            const int v = value - groups[g].first, t = groups[g].t;
            const int major = v / t, minor = v % t;
            const int io = groups[g].odd_major ? major : minor, ie = groups[g].odd_major ? minor : major;
            if (io >= int(odd[g].list.size()) || ie >= int(even[g].list.size())) {
                return false;
            }
            for (int i = 0; i < k; ++i) {
                o[i] = odd[g].list[size_t(io)][size_t(i)];
                e[i] = even[g].list[size_t(ie)][size_t(i)];
            }
            return true;
        }
        return false;
    }

    int DataBarCharset::value(const int* o, const int* e) const noexcept {
        int so = 0, se = 0;
        for (int i = 0; i < k; ++i) {
            so += o[i];
            se += e[i];
        }
        for (size_t g = 0; g < groups.size(); ++g) {
            if (groups[g].odd_modules != so || groups[g].even_modules != se) {
                continue;
            }
            const int ro = odd[g].rank(o), re = even[g].rank(e);
            if (ro < 0 || re < 0) {
                continue;
            }
            const int t = groups[g].t;
            const int minor = groups[g].odd_major ? re : ro, major = groups[g].odd_major ? ro : re;
            if (minor >= t) {
                continue;
            }
            const int v = groups[g].first + major * t + minor;
            if (v < end_of(g)) {
                return v;
            }
        }
        return -1;
    }

    const DataBarCharset& databar_outside() {
        static const DataBarCharset c(4, 2841,
                                      {{0, 1, true, 12, 8, true, 4, 1, false},
                                       {161, 10, true, 10, 6, true, 6, 3, false},
                                       {961, 34, true, 8, 4, true, 8, 5, false},
                                       {2015, 70, true, 6, 3, true, 10, 6, false},
                                       {2715, 126, true, 4, 1, true, 12, 8, false}});
        return c;
    }

    const DataBarCharset& databar_inside() {
        static const DataBarCharset c(4, 1597,
                                      {{0, 4, false, 5, 2, false, 10, 7, true},
                                       {336, 20, false, 7, 4, false, 8, 5, true},
                                       {1036, 48, false, 9, 6, false, 6, 3, true},
                                       {1516, 81, false, 11, 8, false, 4, 1, true}});
        return c;
    }

    const DataBarCharset& databar_expanded_chars() {
        static const DataBarCharset c(4, 4096,
                                      {{0, 4, true, 12, 7, false, 5, 2, true},
                                       {348, 20, true, 10, 5, false, 7, 4, true},
                                       {1388, 52, true, 8, 4, false, 9, 5, true},
                                       {2948, 104, true, 6, 3, false, 11, 6, true},
                                       {3988, 204, true, 4, 1, false, 13, 8, true}});
        return c;
    }

    bool databar_elements(const std::string& gtin13, std::vector<int>& el) {
        uint64_t value = 0;
        for (char c : gtin13) {
            value = value * 10 + uint64_t(c - '0');
        }
        const uint64_t left = value / 4537077, right = value % 4537077;
        const int chars[4] = {int(left / 1597), int(left % 1597), int(right / 1597), int(right % 1597)};
        int w[4][8];
        for (int k = 0; k < 4; ++k) {
            int o[4], e[4];
            const DataBarCharset& set = k % 2 == 0 ? databar_outside() : databar_inside();
            if (!set.widths(chars[k], o, e)) {
                return false;
            }
            databar_interleave(o, e, 4, w[k]);
        }
        int sum = 0;
        for (int k = 0; k < 4; ++k) {
            for (int i = 0; i < 8; ++i) {
                sum += w[k][i] * DataBarOmniWeights[k][i];
            }
        }
        int check = sum % 79;
        if (check >= 8) {
            ++check;
        }
        if (check >= 72) {
            ++check;
        }
        const int lf = check / 9, rf = check % 9;
        el.assign(46, 1);
        for (int i = 0; i < 8; ++i) {
            el[size_t(2 + i)] = w[0][i];
            el[size_t(15 + i)] = w[1][7 - i];
            el[size_t(23 + i)] = w[3][i];
            el[size_t(36 + i)] = w[2][7 - i];
        }
        for (int i = 0; i < 5; ++i) {
            el[size_t(10 + i)] = DataBarFinders[lf][i];
            el[size_t(31 + i)] = DataBarFinders[rf][4 - i];
        }
        return true;
    }

    expected<std::string, error> databar_gtin(std::string_view in) {
        if (in.size() > 4 && in.substr(0, 4) == "(01)") {
            in.remove_prefix(4);
        }
        auto d = with_check(in, 13);
        if (!d) {
            return unexpected(d.error());
        }
        return *d;
    }

    void databar_row(BarcodeSymbol& s, const std::vector<int>& el, size_t from, size_t to, bool dark_first) {
        bool dark = dark_first;
        for (size_t i = from; i < to; ++i, dark = !dark) {
            s.modules.insert(s.modules.end(), size_t(el[i]), uint8_t(dark));
        }
    }

    expected<BarcodeSymbol, error> databar_encode(std::string_view in, const DataBarOptions& o) {
        auto d = databar_gtin(in);
        if (!d) {
            return unexpected(d.error());
        }
        std::vector<int> el;
        if (!databar_elements(d->substr(0, 13), el)) {
            return unexpected(barcode_refused("barcode: a GTIN past DataBar's values"));
        }
        BarcodeSymbol s;
        s.kind = BarcodeKind::databar;
        s.text = "(01)" + *d;
        s.data = "01" + *d;
        s.gs1 = true;
        s.quiet = 1;
        if (!o.stacked) {
            databar_row(s, el, 0, 46, false);
            s.width = 96;
            s.height = 1;
            s.bar_height = o.truncated ? 13 : 33;
            return s;
        }
        // two rows: the left half (with a closing guard) over the right half
        // (with an opening one), a separator between them; Stacked rows 5 and
        // 7 modules tall, Stacked Omnidirectional 33 and 33 with three rows
        // between
        std::vector<int> top(el.begin(), el.begin() + 23);
        top.push_back(1);
        top.push_back(1);
        std::vector<int> bottom = {1, 1};
        bottom.insert(bottom.end(), el.begin() + 23, el.end());
        static constexpr uint32_t width = 50;
        std::vector<uint8_t> row_top, row_bottom;
        {
            BarcodeSymbol t;
            databar_row(t, top, 0, top.size(), false);
            row_top = t.modules;
            BarcodeSymbol b;
            databar_row(b, bottom, 0, bottom.size(), true);
            row_bottom = b.modules;
        }
        row_top.resize(width, 0);
        row_bottom.resize(width, 0);
        // a row's finder: its elements 10..14 (the top row's light first, the
        // bottom row's dark first): its light modules, the separators'
        // exception
        auto finder_light = [](const std::vector<int>& row, bool dark_first) {
            std::vector<uint8_t> light(width, 0);
            uint32_t x = 0;
            for (size_t i = 0; i < row.size() && x < width; ++i) {
                const bool dark = (i % 2 == 0) == dark_first;
                for (int k = 0; k < row[i] && x < width; ++k, ++x) {
                    light[x] = uint8_t(i >= 10 && i < 15 && !dark);
                }
            }
            return light;
        };
        // Stacked Omnidirectional's separator next to a row: its complement,
        // light four modules in from either end, and within the finder's light
        // elements dark and light in turn, dark first (libzint draws most
        // symbols so: tests/codec/barcode_zint.cpp)
        auto separator = [&](const std::vector<uint8_t>& from, const std::vector<uint8_t>& light) {
            std::vector<uint8_t> sep(width, 0);
            for (uint32_t x = 4; x + 4 < width; ++x) {
                const bool run_start = light[x] && !light[x - 1];
                sep[x] = light[x] ? uint8_t(run_start || !sep[x - 1]) : uint8_t(!from[x]);
            }
            return sep;
        };
        // Stacked's one separator between its rows: the complement of both
        // where they agree, and where they differ dark and light in turn (a
        // run of them at the fifth module starting light)
        auto between = [&](const std::vector<uint8_t>& above, const std::vector<uint8_t>& below) {
            std::vector<uint8_t> sep(width, 0);
            for (uint32_t x = 4; x + 4 < width; ++x) {
                const bool before = x == 4 ? true : sep[x - 1] != 0;
                sep[x] = above[x] == below[x] ? uint8_t(!above[x]) : uint8_t(!before);
            }
            return sep;
        };
        const uint32_t top_h = o.truncated ? 5 : 33, bottom_h = o.truncated ? 7 : 33;
        auto put = [&](const std::vector<uint8_t>& row, uint32_t times) {
            for (uint32_t k = 0; k < times; ++k) {
                s.modules.insert(s.modules.end(), row.begin(), row.end());
            }
        };
        put(row_top, top_h);
        if (o.truncated) {
            put(between(row_top, row_bottom), 1);
        } else {
            put(separator(row_top, finder_light(top, false)), 1);
            std::vector<uint8_t> checker(width, 0);
            for (uint32_t x = 4; x + 4 < width; ++x) {
                checker[x] = uint8_t(x % 2);
            }
            put(checker, 1);
            put(separator(row_bottom, finder_light(bottom, true)), 1);
        }
        put(row_bottom, bottom_h);
        s.width = width;
        s.height = uint32_t(s.modules.size() / width);
        s.bar_height = 0;   // drawn as a 2D symbol: its rows are its modules
        return s;
    }

    bool databar_general(const std::vector<int>& in, DataBarBits& b, bool& numeric_at_end) {
        enum { Numeric, Alpha, Iso } mode = Numeric;
        auto is_digit = [](int c) { return c >= '0' && c <= '9'; };
        auto alpha_ok = [&](int c) { return is_digit(c) || (c >= 'A' && c <= 'Z') || c == '*' || c == ',' || c == '-' || c == '.' || c == '/' || c == Fnc1Element; };
        size_t i = 0;
        while (i < in.size()) {
            const int c = in[i];
            const bool pair = i + 1 < in.size() && (is_digit(c) || c == Fnc1Element) && (is_digit(in[i + 1]) || in[i + 1] == Fnc1Element) &&
                              !(c == Fnc1Element && in[i + 1] == Fnc1Element);
            const bool last_digit = i + 1 == in.size() && is_digit(c);
            if (mode != Numeric && (pair || last_digit) && (i + 3 < in.size() ? is_digit(in[i + 2]) || in[i + 2] == Fnc1Element : true)) {
                b.put(0, 3);   // to numeric from alpha or ISO 646: 000
                mode = Numeric;
                continue;
            }
            if (mode == Numeric) {
                if (pair) {
                    const int d1 = c == Fnc1Element ? 10 : c - '0', d2 = in[i + 1] == Fnc1Element ? 10 : in[i + 1] - '0';
                    b.put(uint32_t(8 + d1 * 11 + d2), 7);
                    i += 2;
                    continue;
                }
                if (last_digit) {
                    // a last digit alone: written as the digit and FNC1 (7
                    // bits), which the standard allows wherever the 4-bit
                    // form would do and a reader takes either way
                    b.put(uint32_t(8 + (c - '0') * 11 + 10), 7);
                    i += 1;
                    continue;
                }
                b.put(0, 4);   // numeric to alphanumeric: 0000
                mode = Alpha;
                continue;
            }
            if (mode == Alpha) {
                if (alpha_ok(c)) {
                    if (is_digit(c)) {
                        b.put(uint32_t(c - '0' + 5), 5);
                    } else if (c == Fnc1Element) {
                        b.put(15, 5);
                        mode = Numeric;   // FNC1 returns to numeric
                    } else if (c >= 'A' && c <= 'Z') {
                        b.put(uint32_t(c - 'A' + 32), 6);
                    } else {
                        static constexpr char More[] = "*,-./";
                        for (int k = 0; More[k]; ++k) {
                            if (More[k] == c) {
                                b.put(uint32_t(58 + k), 6);
                            }
                        }
                    }
                    ++i;
                    continue;
                }
                b.put(4, 5);   // alphanumeric to ISO 646: 00100
                mode = Iso;
                continue;
            }
            // ISO 646
            if (is_digit(c)) {
                b.put(uint32_t(c - '0' + 5), 5);
            } else if (c == Fnc1Element) {
                b.put(15, 5);
                mode = Numeric;
            } else if (c >= 'A' && c <= 'Z') {
                b.put(uint32_t(c - 'A' + 64), 7);
            } else if (c >= 'a' && c <= 'z') {
                b.put(uint32_t(c - 'a' + 90), 7);
            } else {
                static constexpr char Punct[] = "!\"%&'()*+,-./:;<=>?_ ";
                int k = 0;
                while (Punct[k] && Punct[k] != c) {
                    ++k;
                }
                if (!Punct[k]) {
                    return false;
                }
                b.put(uint32_t(232 + k), 8);
            }
            ++i;
        }
        numeric_at_end = mode == Numeric;
        return true;
    }

    bool databar_expanded_bits(const std::vector<int>& el, std::vector<unsigned>& words, bool& refused, size_t min_chars) {
        refused = false;
        DataBarBits b;
        b.put(0, 1);   // the linkage flag: no composite
        std::vector<int> rest;
        // method 1: (01) and its fourteen digits first
        bool gtin = el.size() >= 17 && el[1] == '0' && el[2] == '1';
        for (size_t i = 3; gtin && i < 17; ++i) {
            gtin = el[i] >= '0' && el[i] <= '9';
        }
        if (gtin) {
            b.put(1, 1);   // method 1
            b.put(0, 2);   // the variable-length field, filled below
            b.put(uint32_t(el[3] - '0'), 4);
            for (int g = 0; g < 4; ++g) {
                const uint32_t v = uint32_t((el[4 + 3 * g] - '0') * 100 + (el[5 + 3 * g] - '0') * 10 + (el[6 + 3 * g] - '0'));
                b.put(v, 10);
            }
            // the check digit (el[16]) is not written: the reader computes it
            rest.assign(el.begin() + 17, el.end());
        } else {
            b.put(0, 2);   // method 00
            b.put(0, 2);
            rest.assign(el.begin() + 1, el.end());
        }
        bool numeric = true;
        if (!databar_general(rest, b, numeric)) {
            refused = true;
            return false;
        }
        // padding: 00100 repeated to a whole number of 12-bit characters,
        // three at least (four with the check)
        const size_t field_at = 2 + (gtin ? 0 : 1);
        const size_t target = std::max<size_t>({36, (b.bits.size() + 11) / 12 * 12, min_chars > 1 ? (min_chars - 1) * 12 : 0});
        static constexpr uint8_t Pad[5] = {0, 0, 1, 0, 0};
        if (b.bits.size() < target && numeric) {
            // the padding is read in alphanumeric: numeric latches there first
            for (int k = 0; k < 4 && b.bits.size() < target; ++k) {
                b.bits.push_back(0);
            }
        }
        for (size_t p = 0; b.bits.size() < target; ++p) {
            b.bits.push_back(Pad[p % 5]);
        }
        auto chars = [&] { return b.bits.size() / 12; };
        const size_t n = chars() + 1;   // with the check character
        if (n > 22) {
            return false;
        }
        // the variable-length field: the symbol characters' parity and whether more than 14
        b.bits[field_at] = uint8_t(n % 2);
        b.bits[field_at + 1] = uint8_t(n > 14);
        words.clear();
        for (size_t i = 0; i < b.bits.size(); i += 12) {
            unsigned v = 0;
            for (size_t k = 0; k < 12; ++k) {
                v = v << 1 | b.bits[i + k];
            }
            words.push_back(v);
        }
        return true;
    }

    bool databar_expanded_elements(const std::vector<unsigned>& data, std::vector<int>& el, std::vector<size_t>& segment_ends) {
        const size_t chars = data.size() + 1;
        const size_t pairs = (chars + 1) / 2;
        if (pairs < 2 || pairs > 11) {
            return false;
        }
        const uint8_t* seq = DataBarExpandedSequences[pairs - 2];
        // each character's widths, then the checksum over the data characters
        std::vector<std::array<int, 8>> w(chars);
        int checksum = 0;
        for (size_t k = 1; k < chars; ++k) {
            int o[4], e[4];
            if (!databar_expanded_chars().widths(int(data[k - 1]), o, e)) {
                return false;
            }
            int x[8];
            databar_interleave(o, e, 4, x);
            for (int i = 0; i < 8; ++i) {
                w[k][size_t(i)] = x[i];
            }
            // the weight row of the character's place in its sequence (Table
            // 16): data character k - 1, the one right of A1 the first
            const int row = DataBarExpandedWeightRows[pairs - 2][k - 1];
            for (int i = 0; i < 8; ++i) {
                checksum += x[i] * databar_expanded_weight(row, i);
            }
        }
        const int check = 211 * (int(chars) - 4) + checksum % 211;
        {
            int o[4], e[4];
            if (!databar_expanded_chars().widths(check, o, e)) {
                return false;
            }
            int x[8];
            databar_interleave(o, e, 4, x);
            for (int i = 0; i < 8; ++i) {
                w[0][size_t(i)] = x[i];
            }
        }
        el = {1, 1};   // the left guard (space, bar)
        segment_ends.clear();
        for (size_t p = 0; p < pairs; ++p) {
            const size_t l = 2 * p, r = 2 * p + 1;
            for (int i = 0; i < 8; ++i) {
                el.push_back(w[l][size_t(i)]);
            }
            segment_ends.push_back(el.size());
            const int f = (seq[p] - 1) / 2;
            const bool reversed = seq[p] % 2 == 0;
            for (int i = 0; i < 5; ++i) {
                el.push_back(DataBarExpandedFinders[f][size_t(reversed ? 4 - i : i)]);
            }
            segment_ends.push_back(el.size());
            if (r < chars) {
                for (int i = 0; i < 8; ++i) {
                    el.push_back(w[r][size_t(7 - i)]);
                }
                segment_ends.push_back(el.size());
            }
        }
        el.push_back(1);   // the right guard: bar, space
        el.push_back(1);
        return true;
    }

    void databar_expanded_stack(BarcodeSymbol& s, const std::vector<int>& el, const std::vector<size_t>& ends, uint32_t segments) {
        // the pairs' elements, el[2 .. size - 2): each its left character,
        // its finder and its right character (the last pair without one when
        // the characters are odd)
        struct Pair {
            size_t from, to, finder_from, finder_to;
        };
        std::vector<Pair> pairs;
        size_t at = 2;
        for (size_t k = 0; k + 1 < ends.size(); k += 3) {
            const size_t to = k + 2 < ends.size() ? ends[k + 2] : ends[k + 1];
            pairs.push_back({at, to, ends[k], ends[k + 1]});
            at = to;
        }
        const size_t per = segments / 2;   // pairs a row
        const size_t rows = (pairs.size() + per - 1) / per;
        const uint32_t width = uint32_t(2 + 49 * per + 2);
        struct Row {
            std::vector<uint8_t> m;                          // width modules
            std::vector<std::pair<uint32_t, uint32_t>> light; // the finders' light elements: first module, modules
            bool reversed = false;
            uint32_t start = 0, end = 0;                     // the modules the row's elements take
        };
        std::vector<Row> out(rows);
        for (size_t r = 0; r < rows; ++r) {
            const size_t a = r * per, b = std::min(pairs.size(), a + per);
            // each row its guards; a row of an even pair first starts light,
            // of an odd one dark (the pair's colours as in one row)
            std::vector<int> e = {1, 1};
            std::vector<std::pair<size_t, size_t>> finders;   // in e: first element, end
            for (size_t q = a; q < b; ++q) {
                finders.push_back({e.size() + (pairs[q].finder_from - pairs[q].from), e.size() + (pairs[q].finder_to - pairs[q].from)});
                e.insert(e.end(), el.begin() + ptrdiff_t(pairs[q].from), el.begin() + ptrdiff_t(pairs[q].to));
            }
            e.push_back(1);
            e.push_back(1);
            const bool dark_first = a % 2 == 1;
            // rows read right to left: the even ones (the second, the fourth …)
            // when a row holds an even number of pairs; a last row of them of
            // an odd number of pairs is read left to right, a module to the
            // right instead
            Row& w = out[r];
            w.reversed = per % 2 == 0 && r % 2 == 1;
            uint32_t shift = 0;
            if (w.reversed && r + 1 == rows && (b - a) % 2 == 1) {
                w.reversed = false;
                shift = 1;
            }
            std::vector<uint8_t> line;
            std::vector<std::pair<uint32_t, uint32_t>> light;
            bool dark = dark_first;
            size_t f = 0;
            for (size_t i = 0; i < e.size(); ++i, dark = !dark) {
                if (f < finders.size() && i >= finders[f].first && i < finders[f].second && !dark) {
                    light.push_back({uint32_t(line.size()), uint32_t(e[i])});
                }
                if (f < finders.size() && i + 1 == finders[f].second) {
                    ++f;
                }
                line.insert(line.end(), size_t(e[i]), uint8_t(dark));
            }
            const uint32_t used = uint32_t(line.size());
            w.m.assign(width, 0);
            if (w.reversed) {
                // read from the right, left-aligned as every row
                w.start = 0;
                w.end = used;
                for (uint32_t x = 0; x < used; ++x) {
                    w.m[w.end - 1 - x] = line[x];
                }
                for (auto& [first, n] : light) {
                    w.light.push_back({w.end - first - n, n});
                }
            } else {
                w.start = shift;
                w.end = shift + used;
                for (uint32_t x = 0; x < used; ++x) {
                    w.m[shift + x] = line[x];
                }
                for (auto& [first, n] : light) {
                    w.light.push_back({shift + first, n});
                }
            }
        }
        // a separator next to a row: its complement, light four modules in
        // from either end of the row and past them; within a finder's light
        // elements dark and light in turn, dark first in the row's reading
        // direction
        auto separator = [&](const Row& w) {
            std::vector<uint8_t> sep(width, 0);
            for (uint32_t x = w.start + 4; x + 4 < w.end; ++x) {
                sep[x] = uint8_t(!w.m[x]);
            }
            for (auto [first, n] : w.light) {
                for (uint32_t k = 0; k < n; ++k) {
                    const uint32_t x = w.reversed ? first + n - 1 - k : first + k;
                    if (x >= w.start + 4 && x + 4 < w.end) {
                        sep[x] = uint8_t(k % 2 == 0);
                    }
                }
            }
            return sep;
        };
        s.modules.clear();
        for (size_t r = 0; r < rows; ++r) {
            if (r) {
                const std::vector<uint8_t> above = separator(out[r - 1]), below = separator(out[r]);
                std::vector<uint8_t> middle(width, 0);
                for (uint32_t x = 4; x + 4 < width; ++x) {
                    middle[x] = uint8_t(x % 2);
                }
                s.modules.insert(s.modules.end(), above.begin(), above.end());
                s.modules.insert(s.modules.end(), middle.begin(), middle.end());
                s.modules.insert(s.modules.end(), below.begin(), below.end());
            }
            for (int h = 0; h < 34; ++h) {
                s.modules.insert(s.modules.end(), out[r].m.begin(), out[r].m.end());
            }
        }
        s.width = width;
        s.height = uint32_t(s.modules.size() / width);
        s.bar_height = 0;
    }

    expected<BarcodeSymbol, error> databar_expanded_symbol(const std::vector<int>& elements, const DataBarExpandedOptions& o) {
        std::vector<unsigned> words;
        bool refused = false;
        bool made = databar_expanded_bits(elements, words, refused, 0);
        // Expanded Stacked: a last row of one character takes one character
        // of padding more (the last row holds two segments at least)
        if (made && o.segments && words.size() + 1 > o.segments && (words.size() + 1) % o.segments == 1) {
            made = databar_expanded_bits(elements, words, refused, words.size() + 2);
        }
        if (!made) {
            if (refused) {
                return unexpected(barcode_refused("barcode: a character DataBar Expanded does not hold (ISO 646's subset of GS1)"));
            }
            return unexpected(error(errc::too_large, 0, "barcode: more data than DataBar Expanded holds (22 characters)"));
        }
        std::vector<int> el;
        std::vector<size_t> ends;
        if (!databar_expanded_elements(words, el, ends)) {
            return unexpected(error(errc::too_large, 0, "barcode: more data than DataBar Expanded holds (22 characters)"));
        }
        BarcodeSymbol s;
        s.kind = BarcodeKind::databar_expanded;
        s.data = gs1_raw(elements);
        s.gs1 = true;
        s.quiet = 1;
        databar_row(s, el, 0, el.size(), false);
        s.width = uint32_t(s.modules.size());
        s.height = 1;
        s.bar_height = 34;
        if (o.segments && words.size() + 1 > o.segments) {
            databar_expanded_stack(s, el, ends, o.segments);
        }
        return s;
    }

    expected<BarcodeSymbol, error> databar_expanded_encode(std::string_view text, const DataBarExpandedOptions& o) {
        if (o.segments != 0 && (o.segments < 2 || o.segments > 20 || o.segments % 2)) {
            return unexpected(barcode_refused("barcode: DataBar Expanded Stacked's segments a row: 2..20, even"));
        }
        // A bound before the parse (gs1_elements takes its callers'), a
        // little above what fits. The 21 data characters hold 252 bits (the
        // other is the check, the symbol's first). An element after the head
        // costs at least 3.5
        // bits (two digits in 7), and an element string's text is its
        // elements and two parentheses, for an AI of two digits and data of
        // one at least, at most 5 / 3 of them. With the GTIN compressed,
        // (01) and its fourteen digits are 18 characters of text in the
        // head's 48 bits, and the other 204 bits hold 58 elements, 96
        // characters: 114. Without it the head is 5 bits and 247 bits hold
        // 70 elements: 116. No text past 116 characters fits; one past 125
        // is refused here
        if (text.size() > 125) {
            return unexpected(error(errc::too_large, 0, "barcode: more data than DataBar Expanded holds (22 characters)"));
        }
        auto e = gs1_elements(text);
        if (!e) {
            return unexpected(e.error());
        }
        // (01) first is written by method 1, whose reader computes the
        // check digit: gs1_elements refuses a wrong one, which would read as
        // another GTIN
        const std::vector<int>& el = *e;
        auto made = databar_expanded_symbol(el, o);
        if (!made) {
            return made;
        }
        made->text = std::string(text);
        return made;
    }
}
