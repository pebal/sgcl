//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/databar_decoder.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/barcode.h>
#include <src/codec/detail/barcode_linear.h>
#include <src/codec/detail/databar.h>
#include <src/codec/detail/databar_decoder.h>
#include <src/codec/detail/databar_tables.h>
#include <src/codec/detail/linear_decoder.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>
#include <src/codec/detail/scan_lines.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    bool databar_round(const float* w, int n, int modules, int max, int* out) noexcept {
        float total = 0;
        for (int i = 0; i < n; ++i) {
            total += w[i];
        }
        if (total <= 0) {
            return false;
        }
        float frac[16];
        int sum = 0;
        for (int i = 0; i < n; ++i) {
            const float x = w[i] * float(modules) / total;
            out[i] = std::clamp(int(std::lround(x)), 1, max);
            frac[i] = x - float(out[i]);
            sum += out[i];
        }
        while (sum != modules) {
            int best = -1;
            float far = -1e9f;
            for (int i = 0; i < n; ++i) {
                const float f = sum < modules ? frac[i] : -frac[i];
                if (f > far && (sum < modules ? out[i] < max : out[i] > 1)) {
                    far = f;
                    best = i;
                }
            }
            if (best < 0) {
                return false;
            }
            const int step = sum < modules ? 1 : -1;
            out[best] += step;
            frac[best] -= float(step);
            sum += step;
        }
        return true;
    }

    int databar_char(const float* w, int modules, const DataBarCharset& set, int* x) noexcept {
        const int n = 2 * set.k;
        if (!databar_round(w, n, modules, 9, x)) {
            return -1;
        }
        int o[7], e[7];
        for (int i = 0; i < set.k; ++i) {
            o[i] = x[2 * i];
            e[i] = x[2 * i + 1];
        }
        return set.value(o, e);
    }

    void databar_halves(const ScanElements& e, int line, std::vector<DataBarHalf>& out) {
        const std::vector<float>& w = e.widths;
        for (size_t j = 8; j + 13 <= w.size(); ++j) {
            for (int side = 0; side < 2; ++side) {
                const bool left = side == 0;
                // the left finder starts light, the right one dark (an even
                // element of a line is light): a right half read backwards
                // is no left half
                if ((j % 2 == 0) != left) {
                    continue;
                }
                const int f = databar_finder(&w[j], DataBarFinders, !left);
                if (f < 0) {
                    continue;
                }
                float before[8], after[8];
                for (int i = 0; i < 8; ++i) {
                    before[i] = w[j - 8 + size_t(i)];
                    after[i] = w[j + 12 - size_t(i)];   // the character after the finder, reversed
                }
                int xa[8], xb[8];
                DataBarHalf h;
                h.left = left;
                h.finder = f;
                if (left) {
                    const int outside = databar_char(before, 16, databar_outside(), xa);
                    const int inside = databar_char(after, 15, databar_inside(), xb);
                    if (outside < 0 || inside < 0) {
                        continue;
                    }
                    h.value = long(outside) * 1597 + inside;
                    for (int i = 0; i < 8; ++i) {
                        h.checksum += xa[i] * DataBarOmniWeights[0][i] + xb[i] * DataBarOmniWeights[1][i];
                    }
                } else {
                    const int inside = databar_char(before, 15, databar_inside(), xa);
                    const int outside = databar_char(after, 16, databar_outside(), xb);
                    if (outside < 0 || inside < 0) {
                        continue;
                    }
                    h.value = long(outside) * 1597 + inside;
                    for (int i = 0; i < 8; ++i) {
                        h.checksum += xb[i] * DataBarOmniWeights[2][i] + xa[i] * DataBarOmniWeights[3][i];
                    }
                }
                float total = 0;
                for (size_t i = j - 8; i < j + 13; ++i) {
                    total += w[i];
                }
                h.module = total / (left ? 46.0 : 46.0);
                h.from = e.at(e.starts[j - 8]);
                h.to = e.at(e.starts[j + 12] + e.widths[j + 12]);
                h.line = line;
                out.push_back(h);
            }
        }
    }

    void databar_join(const std::vector<DataBarHalf>& halves, std::vector<BarcodeRead>& results, double scale, ScanBudget& budget) {
        std::vector<uint8_t> used(halves.size(), 0);
        struct Candidate {
            BarcodeRead read;
            std::string gtin;
            int left_line, right_line;
        };
        std::vector<Candidate> candidates;
        for (int stacked = 0; stacked < 2; ++stacked) {
            for (size_t li = 0; li < halves.size(); ++li) {
                const DataBarHalf& l = halves[li];
                if (!l.left || used[li]) {
                    continue;
                }
                if (!budget.spend(halves.size())) {
                    return;
                }
                for (size_t ri = 0; ri < halves.size(); ++ri) {
                    const DataBarHalf& r = halves[ri];
                    if (r.left || used[ri] || scan_distance(l.to, r.from) > 60 * l.module + scan_distance(l.from, l.to)) {
                        continue;
                    }
                    const bool one_line = l.line == r.line;
                    if (stacked == 0 && !one_line) {
                        continue;
                    }
                    if (stacked == 1) {
                        // a row below: the right half's start more than three
                        // modules off the left half's line
                        ScanLine across;
                        across.at = l.from;
                        const double len = scan_distance(l.from, l.to);
                        if (len <= 0) {
                            continue;
                        }
                        across.direction = (l.to - l.from) * (1 / len);
                        if (one_line || scan_line_distance(across, r.from) < 3 * l.module) {
                            continue;
                        }
                    }
                    int check = (l.checksum + r.checksum) % 79;
                    if (check >= 8) {
                        ++check;
                    }
                    if (check >= 72) {
                        ++check;
                    }
                    if (check != l.finder * 9 + r.finder) {
                        continue;
                    }
                    const uint64_t value = uint64_t(l.value) * 4537077 + uint64_t(r.value);
                    std::string d = std::to_string(value);
                    if (d.size() > 13) {
                        continue;
                    }
                    d = std::string(13 - d.size(), '0') + d;
                    d += char('0' + gtin_check(d));
                    BarcodeRead out;
                    // a Stacked read is rebuilt as Stacked Omnidirectional:
                    // the rows' heights do not tell the two apart
                    auto made = databar_encode(d, stacked ? DataBarOptions{true, false} : DataBarOptions{});
                    if (!made) {
                        continue;
                    }
                    out.symbol = std::move(*made);
                    out.found.add("01" + d, -1);
                    out.found.gs1 = true;
                    out.found.shown = "(01)" + d;
                    out.found.has_shown = true;
                    // one line (Omnidirectional) or two rows (stacked): the corners round both halves
                    out.found.corners[0] = l.from * scale;
                    out.found.corners[1] = (one_line ? r.to : l.to) * scale;
                    out.found.corners[2] = r.to * scale;
                    out.found.corners[3] = (one_line ? l.from : r.from) * scale;
                    used[li] = used[ri] = 1;
                    candidates.push_back({std::move(out), d, l.line, r.line});
                    break;
                }
            }
        }
        // a symbol two lines read alike (the check is of 79 values: one
        // line of a texture or of text passes it now and then)
        if (!budget.spend(uint64_t(candidates.size()) * candidates.size())) {
            return;
        }
        for (size_t i = 0; i < candidates.size(); ++i) {
            bool agreed = false;
            for (size_t k = 0; k < candidates.size() && !agreed; ++k) {
                agreed = k != i && candidates[k].gtin == candidates[i].gtin &&
                         (candidates[k].left_line != candidates[i].left_line || candidates[k].right_line != candidates[i].right_line) &&
                         scan_distance(candidates[k].read.found.centre(), candidates[i].read.found.centre()) <
                             std::max(candidates[i].read.found.size(), candidates[k].read.found.size());
            }
            if (agreed && !scan_seen(results, candidates[i].read.found.centre(), candidates[i].read.found.size(), budget)) {
                results.push_back(std::move(candidates[i].read));
            }
        }
    }

    bool DataBarReader::read(int n, uint32_t& v) noexcept {
        if (size_t(n) > left()) {
            return false;
        }
        v = 0;
        for (int i = 0; i < n; ++i) {
            v = v << 1 | _bits[_at++];
        }
        return true;
    }

    uint32_t DataBarReader::peek(int n) const noexcept {
        uint32_t v = 0;
        for (int i = 0; i < n; ++i) {
            v = v << 1 | (_at + size_t(i) < _bits.size() ? _bits[_at + size_t(i)] : 0u);
        }
        return v;
    }

    bool databar_general_decode(DataBarReader& r, std::string& out) {
        enum { Numeric, Alpha, Iso } mode = Numeric;
        while (r.left() > 0) {
            if (mode == Numeric) {
                if (r.left() < 7) {
                    // a last digit of four bits, or nothing
                    uint32_t v = r.left() >= 4 ? r.peek(4) : 0;
                    if (v >= 1 && v <= 10) {
                        out += char('0' + v - 1);
                    }
                    break;
                }
                if (r.peek(4) == 0) {
                    r.skip(4);
                    mode = Alpha;
                    continue;
                }
                uint32_t v;
                r.read(7, v);
                if (v < 8) {
                    return false;
                }
                const uint32_t d1 = (v - 8) / 11, d2 = (v - 8) % 11;
                if (d1 > 10) {
                    return false;
                }
                out += d1 == 10 ? '\x1D' : char('0' + d1);
                out += d2 == 10 ? '\x1D' : char('0' + d2);
                continue;
            }
            if (r.left() < 3) {
                break;
            }
            if (r.peek(3) == 0) {
                r.skip(3);
                mode = Numeric;
                continue;
            }
            if (r.left() >= 5 && r.peek(5) == 4) {
                r.skip(5);
                mode = mode == Alpha ? Iso : Alpha;
                continue;
            }
            if (r.left() < 5) {
                break;
            }
            const uint32_t five = r.peek(5);
            if (five >= 5 && five <= 15) {
                r.skip(5);
                if (five == 15) {
                    out += '\x1D';
                    mode = Numeric;
                } else {
                    out += char('0' + five - 5);
                }
                continue;
            }
            if (mode == Alpha) {
                uint32_t v;
                if (!r.read(6, v)) {
                    break;
                }
                if (v >= 32 && v <= 57) {
                    out += char('A' + v - 32);
                } else if (v >= 58 && v <= 62) {
                    out += "*,-./"[v - 58];
                } else {
                    return false;
                }
                continue;
            }
            const uint32_t seven = r.peek(7);
            if (seven >= 64 && seven <= 115) {
                r.skip(7);
                out += seven < 90 ? char('A' + seven - 64) : char('a' + seven - 90);
                continue;
            }
            uint32_t v;
            if (!r.read(8, v)) {
                break;
            }
            static constexpr char Punct[] = "!\"%&'()*+,-./:;<=>?_ ";
            if (v < 232 || v > 252) {
                return false;
            }
            out += Punct[v - 232];
        }
        // a trailing FNC1 is the encoder's filler of an odd digit
        while (!out.empty() && out.back() == '\x1D') {
            out.pop_back();
        }
        return true;
    }

    bool databar_gtin_bits(DataBarReader& r, char indicator, std::string& out, bool with_indicator_bits) {
        std::string d;
        if (with_indicator_bits) {
            uint32_t v;
            if (!r.read(4, v) || v > 9) {
                return false;
            }
            d += char('0' + v);
        } else {
            d += indicator;
        }
        for (int g = 0; g < 4; ++g) {
            uint32_t v;
            if (!r.read(10, v) || v > 999) {
                return false;
            }
            d += char('0' + v / 100);
            d += char('0' + v / 10 % 10);
            d += char('0' + v % 10);
        }
        d += char('0' + gtin_check(d));
        out += "01" + d;
        return true;
    }

    bool databar_expanded_decode(const std::vector<uint8_t>& bits, std::string& out) {
        DataBarReader r(bits);
        uint32_t v;
        if (!r.read(1, v)) {
            return false;   // the linkage flag (a composite component: not read)
        }
        out.clear();
        if (r.peek(1) == 1) {
            r.skip(1);
            r.skip(2);   // the variable-length field
            if (!databar_gtin_bits(r, '0', out, true)) {
                return false;
            }
        } else if (r.peek(2) == 0) {
            r.skip(2);
            r.skip(2);
        } else if (r.peek(4) == 4 || r.peek(4) == 5) {
            const bool kilos = r.peek(4) == 4;
            r.skip(4);
            if (!databar_gtin_bits(r, '9', out, false)) {
                return false;
            }
            uint32_t weight;
            if (!r.read(15, weight)) {
                return false;
            }
            if (kilos) {
                out += "3103" + databar_pad(weight, 6);
            } else if (weight < 10000) {
                out += "3202" + databar_pad(weight, 6);
            } else {
                out += "3203" + databar_pad(weight - 10000, 6);
            }
            return true;
        } else if (r.peek(5) == 12 || r.peek(5) == 13) {
            const bool currency = r.peek(5) == 13;
            r.skip(5);
            r.skip(2);
            if (!databar_gtin_bits(r, '9', out, false)) {
                return false;
            }
            uint32_t x;
            if (!r.read(2, x)) {
                return false;
            }
            out += (currency ? "393" : "392") + std::to_string(x);
            if (currency) {
                uint32_t c;
                if (!r.read(10, c)) {
                    return false;
                }
                out += databar_pad(c, 3);
            }
        } else if (r.peek(4) == 7) {
            uint32_t m;
            r.read(7, m);
            const int which = int(m & 7);
            static constexpr const char* Dates[4] = {"11", "13", "15", "17"};
            if (!databar_gtin_bits(r, '9', out, false)) {
                return false;
            }
            uint32_t weight, date;
            if (!r.read(20, weight) || !r.read(16, date)) {
                return false;
            }
            const bool pounds = which % 2 == 1;
            out += std::string(pounds ? "320" : "310") + char('0' + weight / 100000) + databar_pad(weight % 100000, 6);
            if (date != 38400) {
                const uint32_t yy = date / 384, mm = date / 32 % 12 + 1, dd = date % 32;
                out += std::string(Dates[which / 2]) + databar_pad(yy, 2) + databar_pad(mm, 2) + databar_pad(dd, 2);
            }
            return true;
        } else {
            return false;
        }
        std::string rest;
        if (!databar_general_decode(r, rest)) {
            return false;
        }
        out += rest;
        return true;
    }

    std::vector<DataBarPair> databar_pairs(const ScanElements& e) {
        // Every pair found, each with the index of its finder's first
        // element; then the longest run of them 21 elements apart, as a
        // row's pairs lie (a left character of 8, the finder of 5, a right
        // character of 8, the next pair's left character right after).
        // A finder's five widths may also come up among a character's
        // elements and the next finder's, and a false pair found there
        // must not hide the real one beside it: "(10)F6DDaDACDDEFab0A", six
        // pairs, holds one across its fifth pair's right character and the
        // sixth's left (the fuzzer's, barcode_roundtrip), and was missed
        // while each pair found hid the elements after it
        std::vector<DataBarPair> found;
        std::vector<size_t> at;
        const std::vector<float>& w = e.widths;
        for (size_t j = 8; j + 5 <= w.size(); ++j) {
            for (int rev = 0; rev < 2; ++rev) {
                // a finder of an even pair (A1, B1 …) starts light, of an odd
                // one (A2, B2 …, reversed) dark, every row's guard keeping the
                // colours (an even element of a line is light): a pattern
                // inside a character, or a row read the other way, is no pair
                if ((j % 2 == 0) != (rev == 0)) {
                    continue;
                }
                const int f = databar_finder(&w[j], DataBarExpandedFinders, rev);
                if (f < 0) {
                    continue;
                }
                DataBarPair p;
                p.finder = 2 * f + 1 + rev;
                float before[8];
                for (int i = 0; i < 8; ++i) {
                    before[i] = w[j - 8 + size_t(i)];
                }
                p.left = databar_char(before, 17, databar_expanded_chars(), p.lw);
                if (p.left < 0) {
                    continue;
                }
                size_t last = j + 4;
                if (j + 13 <= w.size()) {
                    float after[8];
                    for (int i = 0; i < 8; ++i) {
                        after[i] = w[j + 12 - size_t(i)];
                    }
                    p.right = databar_char(after, 17, databar_expanded_chars(), p.rw);
                    if (p.right >= 0) {
                        last = j + 12;
                    }
                }
                float total = 0;
                for (size_t i = j - 8; i <= last; ++i) {
                    total += w[i];
                }
                p.module = total / (last == j + 12 ? 49.0 : 32.0);
                p.from = e.at(e.starts[j - 8]);
                p.to = e.at(e.starts[last] + e.widths[last]);
                found.push_back(p);
                at.push_back(j);
                break;   // one finder an element: the parity allows one way
            }
        }
        std::vector<DataBarPair> out;
        if (found.empty()) {
            return out;
        }
        // run[i]: the pairs of the run that starts at found[i]; found is in
        // the order of its elements, so the one 21 further lies after it.
        // A run ends at a pair whose right character was not read
        std::vector<uint32_t> run(found.size(), 1);
        for (size_t i = found.size(); i-- > 0;) {
            if (found[i].right < 0) {
                continue;
            }
            const auto next = std::lower_bound(at.begin() + ptrdiff_t(i) + 1, at.end(), at[i] + 21);
            if (next != at.end() && *next == at[i] + 21) {
                run[i] = 1 + run[size_t(next - at.begin())];
            }
        }
        size_t best = 0;
        for (size_t i = 1; i < found.size(); ++i) {
            if (run[i] > run[best]) {
                best = i;
            }
        }
        out.reserve(run[best]);
        for (size_t i = best;;) {
            out.push_back(found[i]);
            if (out.size() == run[best]) {
                break;
            }
            i = size_t(std::lower_bound(at.begin() + ptrdiff_t(i) + 1, at.end(), at[i] + 21) - at.begin());
        }
        return out;
    }

    bool databar_expanded_assemble(const std::vector<DataBarPair>& pairs, std::string& raw) {
        const size_t n = pairs.size();
        if (n < 2 || n > 11) {
            return false;
        }
        const uint8_t* seq = DataBarExpandedSequences[n - 2];
        for (size_t i = 0; i < n; ++i) {
            if (pairs[i].finder != seq[i]) {
                return false;
            }
        }
        // the characters: the check first, then the data; the last pair's right may be missing
        std::vector<int> values;
        int checksum = 0;
        size_t chars = 0;
        for (size_t i = 0; i < n; ++i) {
            for (int side = 0; side < 2; ++side) {
                const int v = side ? pairs[i].right : pairs[i].left;
                if (v < 0) {
                    if (side == 1 && i == n - 1) {
                        continue;
                    }
                    return false;
                }
                ++chars;
                if (i == 0 && side == 0) {
                    continue;   // the check character
                }
                values.push_back(v);
                // data character 2i + side - 1 (the one right of A1 the first)
                const int row = DataBarExpandedWeightRows[n - 2][2 * i + size_t(side) - 1];
                const int* x = side ? pairs[i].rw : pairs[i].lw;
                for (int k = 0; k < 8; ++k) {
                    checksum += x[k] * databar_expanded_weight(row, k);
                }
            }
        }
        if (211 * (int(chars) - 4) + checksum % 211 != pairs[0].left) {
            return false;
        }
        std::vector<uint8_t> bits;
        for (int v : values) {
            if (v > 4095) {
                return false;
            }
            for (int k = 11; k >= 0; --k) {
                bits.push_back(uint8_t((v >> k) & 1));
            }
        }
        return databar_expanded_decode(bits, raw);
    }

    std::vector<int> databar_elements_of(const std::string& raw) {
        std::vector<int> el = {Fnc1Element};
        for (char c : raw) {
            el.push_back(c == '\x1D' ? Fnc1Element : int(uint8_t(c)));
        }
        return el;
    }

    bool databar_expanded_read(const std::string& raw, ScanPoint c0, ScanPoint c1, ScanPoint c2, ScanPoint c3, double scale,
                                      std::vector<BarcodeRead>& results, ScanBudget& budget) {
        auto made = databar_expanded_symbol(databar_elements_of(raw), {});
        if (!made) {
            return false;
        }
        BarcodeRead out;
        out.symbol = std::move(*made);
        out.found.add(raw, -1);
        out.found.gs1 = true;
        out.found.corners[0] = c0 * scale;
        out.found.corners[1] = c1 * scale;
        out.found.corners[2] = c2 * scale;
        out.found.corners[3] = c3 * scale;
        if (!scan_seen(results, out.found.centre(), std::max(1.0, out.found.size()), budget)) {
            results.push_back(std::move(out));
        }
        return true;
    }

    void databar_scan(const ScanPass& pass, LinearKinds kinds, bool fast, std::vector<BarcodeRead>& results) {
        const ScanLuma& l = *pass.luma;
        ScanBudget& budget = *pass.budget;
        const std::vector<ScanRegion> regions = scan_regions(l);
        const auto lines = scan_line_set(l, regions, fast);
        std::vector<DataBarHalf> halves;
        // a line's Expanded pairs read one way: the way and the unit
        // direction it was read in
        struct Row {
            std::vector<DataBarPair> pairs;
            ScanPoint dir;
        };
        std::vector<Row> rows;
        ScanElements e;
        int index = 0;
        for (const auto& [a, b] : lines) {
            scan_line_elements(l, a, b, pass.inverted, e);
            if (e.widths.size() < 20) {
                ++index;
                continue;
            }
            for (int way = 0; way < 2; ++way) {
                const ScanElements f = way ? e.reversed() : e;
                if (linear_wants(kinds, BarcodeKind::databar)) {
                    databar_halves(f, index, halves);
                }
                if (linear_wants(kinds, BarcodeKind::databar_expanded)) {
                    std::vector<DataBarPair> p = databar_pairs(f);
                    if (!p.empty()) {
                        const ScanPoint d = f.to - f.from;
                        const double len = std::max(1e-9, std::hypot(d.x, d.y));
                        rows.push_back({std::move(p), d * (1 / len)});
                    }
                }
            }
            ++index;
        }
        databar_join(halves, results, pass.scale, budget);
        // Expanded: a line that holds a whole symbol
        std::vector<uint8_t> used(rows.size(), 0);
        for (size_t i = 0; i < rows.size(); ++i) {
            std::string raw;
            if (!databar_expanded_assemble(rows[i].pairs, raw)) {
                continue;
            }
            const auto& p = rows[i].pairs;
            if (databar_expanded_read(raw, p.front().from, p.back().to, p.back().to, p.front().from, pass.scale, results, *pass.budget)) {
                used[i] = 1;
            }
        }
        // Expanded Stacked: rows chained by the finder sequence. Each row is
        // taken in whichever way it was read that continues the sequence (a
        // stacked symbol's rows may run either way), the next row one that
        // starts with the sequence's next finder and lies near the last,
        // read in a direction parallel to it; tried for each length of
        // sequence, the checksum and the bit stream deciding
        // two lines of one row of a symbol, read the same way or the
        // other: the same characters, in the same order or reversed
        auto same_row = [](const Row& a, const Row& b) {
            const size_t n = a.pairs.size();
            if (n != b.pairs.size()) {
                return false;
            }
            bool same = true, reversed = true;
            for (size_t i = 0; i < n; ++i) {
                const DataBarPair &p = a.pairs[i], &q = b.pairs[i], &r = b.pairs[n - 1 - i];
                same &= p.left == q.left && p.right == q.right;
                reversed &= p.left == r.right && p.right == r.left;
            }
            return same || reversed;
        };
        std::vector<uint8_t> taken(rows.size(), 0);
        for (size_t start = 0; start < rows.size(); ++start) {
            // a first row read whole (each pair its two characters)
            bool whole = true;
            for (const auto& pr : rows[start].pairs) {
                whole &= pr.left >= 0 && pr.right >= 0;
            }
            if (used[start] || taken[start] || rows[start].pairs.front().finder != 1 || !whole) {
                continue;
            }
            bool done = false;
            for (size_t n = 2; n <= 11 && !done; ++n) {
                if (!budget.spend(rows.size() * n)) {
                    return;
                }
                const uint8_t* seq = DataBarExpandedSequences[n - 2];
                auto fits = [&](const Row& r, size_t at) {
                    if (at + r.pairs.size() > n) {
                        return false;
                    }
                    for (size_t k = 0; k < r.pairs.size(); ++k) {
                        if (r.pairs[k].finder != seq[at + k]) {
                            return false;
                        }
                    }
                    return true;
                };
                if (!fits(rows[start], 0) || rows[start].pairs.size() == n) {
                    continue;
                }
                std::vector<size_t> chain = {start};
                std::vector<DataBarPair> joined = rows[start].pairs;
                while (joined.size() < n) {
                    const Row& last = rows[chain.back()];
                    const double reach = 3 * scan_distance(last.pairs.front().from, last.pairs.back().to) + 60 * last.pairs.front().module;
                    // of the rows that continue the sequence, the one read whole
                    // (a line that ran off the symbol misses its last character)
                    size_t next = SIZE_MAX;
                    int most = -1;
                    double nearest = 0;
                    for (size_t k = 0; k < rows.size(); ++k) {
                        if (used[k] || std::find(chain.begin(), chain.end(), k) != chain.end() ||
                            std::fabs(scan_cross(rows[k].dir, last.dir)) > 0.1 || !fits(rows[k], joined.size()) ||
                            scan_distance(rows[k].pairs.front().from, last.pairs.front().from) > reach ||
                            // a row below, not the last one read another way
                            std::fabs(scan_cross(last.dir, rows[k].pairs.front().from - last.pairs.front().from)) <
                                3 * last.pairs.front().module ||
                            std::any_of(chain.begin(), chain.end(), [&](size_t c) { return same_row(rows[c], rows[k]); })) {
                            continue;
                        }
                        int read = 0;
                        for (const auto& pr : rows[k].pairs) {
                            read += (pr.left >= 0) + (pr.right >= 0);
                        }
                        // the nearest row of those (a row further down, read
                        // backwards, may start with the finder sought too)
                        const double away = std::fabs(scan_cross(last.dir, rows[k].pairs.front().from - last.pairs.front().from));
                        if (read > most || (read == most && away < nearest)) {
                            most = read;
                            nearest = away;
                            next = k;
                        }
                    }
                    if (next == SIZE_MAX) {
                        break;
                    }
                    chain.push_back(next);
                    joined.insert(joined.end(), rows[next].pairs.begin(), rows[next].pairs.end());
                }
                std::string raw;
                if (joined.size() != n || !databar_expanded_assemble(joined, raw)) {
                    continue;
                }
                const Row& first = rows[chain.front()];
                const Row& end = rows[chain.back()];
                if (databar_expanded_read(raw, first.pairs.front().from, first.pairs.back().to, end.pairs.back().to, end.pairs.front().from,
                                          pass.scale, results, *pass.budget)) {
                    for (size_t k : chain) {
                        taken[k] = 1;
                    }
                    done = true;
                }
            }
        }
    }
}
