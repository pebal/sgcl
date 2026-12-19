//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/pdf417_decoder.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/codec/detail/gf_rs.h>
#include <src/codec/detail/linear_decoder.h>
#include <src/codec/detail/pdf417.h>
#include <src/codec/detail/pdf417_decoder.h>
#include <src/codec/detail/pdf417_patterns.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>
#include <src/codec/detail/scan_lines.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    Pdf417Inverse::Pdf417Inverse() {
        for (int c = 0; c < 3; ++c) {
            for (unsigned v = 0; v < 929; ++v) {
                by[c].push_back({Pdf417Patterns[c][v], uint16_t(v)});
            }
            std::sort(by[c].begin(), by[c].end());
        }
    }

    bool pdf417_codeword(const float* w, int& cluster, int& value) {
        float total = 0;
        for (int i = 0; i < 8; ++i) {
            total += w[i];
        }
        if (total <= 0) {
            return false;
        }
        int m[8];
        float frac[8];
        int sum = 0;
        for (int i = 0; i < 8; ++i) {
            const float x = w[i] * 17 / total;
            m[i] = std::clamp(int(std::lround(x)), 1, 6);
            frac[i] = x - float(m[i]);
            sum += m[i];
        }
        // the widths made to sum to 17: the elements furthest from their
        // rounding moved first
        while (sum != 17) {
            int best = -1;
            float far = -1;
            for (int i = 0; i < 8; ++i) {
                const float f = sum < 17 ? frac[i] : -frac[i];
                if (f > far && (sum < 17 ? m[i] < 6 : m[i] > 1)) {
                    far = f;
                    best = i;
                }
            }
            if (best < 0) {
                return false;
            }
            m[best] += sum < 17 ? 1 : -1;
            frac[best] += sum < 17 ? -1.0f : 1.0f;
            sum += sum < 17 ? 1 : -1;
        }
        uint32_t bits = 0;
        for (int i = 0; i < 8; ++i) {
            for (int k = 0; k < m[i]; ++k) {
                bits = bits << 1 | uint32_t(i % 2 == 0);
            }
        }
        const int k = ((m[0] - m[2] + m[4] - m[6]) % 9 + 9) % 9;
        if (k % 3) {
            return false;
        }
        cluster = k / 3;
        value = pdf417_inverse().find(cluster, uint16_t(bits & 0xFFFF));
        return value >= 0;
    }

    bool pdf417_line(const ScanElements& e, size_t i, Pdf417Line& out) {
        const std::vector<float>& w = e.widths;
        static const LinearPattern start = linear_pattern_of_digits("81111113");
        static const LinearPattern stop = linear_pattern_of_digits("711311121");
        if (i < 1 || i + 8 + 8 > w.size() || linear_error(&w[i], start, 17) > 3.0) {
            return false;
        }
        float total = 0;
        for (int k = 0; k < 8; ++k) {
            total += w[i + size_t(k)];
        }
        const float u = total / 17;
        if (w[i - 1] < 1.5f * u) {
            return false;
        }
        out = Pdf417Line();
        out.module = u;
        out.from = e.at(e.starts[i]);
        size_t k = i + 8;
        std::vector<std::pair<int, int>> got;   // (cluster, value), -1 unread
        int misses = 0;
        size_t last = i + 7;
        while (k + 8 <= w.size()) {
            if (k + 9 <= w.size() && linear_error(&w[k], stop, 18) < 3.0) {
                out.stop = true;
                last = k + 8;
                break;
            }
            // a codeword of the row's cluster; failing that, compact
            // PDF417's terminator (one bar of a module and the margin after
            // it) ends the row: tested only then, as a codeword may well
            // start with a bar of a module and a wide space
            int cluster, value;
            const bool read = pdf417_codeword(&w[k], cluster, value) && (got.empty() || got[0].first < 0 || cluster == got[0].first);
            if (!read && got.size() >= 2 && k + 1 < w.size() && w[k] < 1.6f * u && w[k + 1] > 1.5f * u) {
                last = k;
                break;
            }
            if (read) {
                got.push_back({cluster, value});
                misses = 0;
            } else {
                got.push_back({-1, -1});
                if (++misses > 2) {
                    break;
                }
            }
            last = k + 7;
            k += 8;
        }
        if (got.size() < 2 || got[0].first < 0) {
            return false;
        }
        // the row's cluster: the left indicator's, which the others must share
        const int cluster = got[0].first;
        out.left = got[0].second;
        out.row = 3 * (out.left / 30) + cluster;
        size_t data_end = got.size();
        if (out.stop && got.size() >= 2) {
            out.right = got.back().first == cluster ? got.back().second : -1;
            data_end = got.size() - 1;
        }
        for (size_t t = 1; t < data_end; ++t) {
            out.words.push_back(got[t].first == cluster ? got[t].second : -1);
        }
        out.to = e.at(e.starts[last] + e.widths[last]);
        return true;
    }

    bool pdf417_numeric(const std::vector<unsigned>& group, std::string& out) {
        std::vector<uint32_t> n(1, 0);   // base 10^9, least significant first
        for (unsigned g : group) {
            uint64_t carry = g;
            for (auto& limb : n) {
                const uint64_t v = uint64_t(limb) * 900 + carry;
                limb = uint32_t(v % 1000000000);
                carry = v / 1000000000;
            }
            if (carry) {
                n.push_back(uint32_t(carry));
            }
        }
        std::string s = std::to_string(n.back());
        for (size_t i = n.size() - 1; i-- > 0;) {
            std::string part = std::to_string(n[i]);
            s += std::string(9 - part.size(), '0') + part;
        }
        if (s.size() < 2 || s[0] != '1') {
            return false;
        }
        out += s.substr(1);
        return true;
    }

    bool pdf417_parse(const std::vector<unsigned>& cw, ScanFound& found) {
        using namespace pdf417;
        static constexpr char PunctTable[] = ";<>@[\\]_`~!\r\t,:\n-.$/\"|*()?{}'";
        static constexpr char MixedTable[] = "0123456789&\r\t,:#-.$/+%*=^";
        std::string run;
        int eci = -1;
        auto flush = [&] {
            if (!run.empty()) {
                found.add(run, eci);
                run.clear();
            }
        };
        int sub = Alpha, shift = -1;
        auto text_value = [&](unsigned v) {
            const int m = shift >= 0 ? shift : sub;
            shift = -1;
            switch (m) {
                case Alpha:
                    if (v < 26) {
                        run += char('A' + v);
                    } else if (v == 26) {
                        run += ' ';
                    } else if (v == 27) {
                        sub = Lower;
                    } else if (v == 28) {
                        sub = Mixed;
                    } else {
                        shift = Punct;
                    }
                    break;
                case Lower:
                    if (v < 26) {
                        run += char('a' + v);
                    } else if (v == 26) {
                        run += ' ';
                    } else if (v == 27) {
                        shift = Alpha;
                    } else if (v == 28) {
                        sub = Mixed;
                    } else {
                        shift = Punct;
                    }
                    break;
                case Mixed:
                    if (v < 25) {
                        run += MixedTable[v];
                    } else if (v == 25) {
                        sub = Punct;
                    } else if (v == 26) {
                        run += ' ';
                    } else if (v == 27) {
                        sub = Lower;
                    } else if (v == 28) {
                        sub = Alpha;
                    } else {
                        shift = Punct;
                    }
                    break;
                default:
                    if (v < 29) {
                        run += PunctTable[v];
                    } else {
                        sub = Alpha;
                    }
                    break;
            }
        };
        enum { Text, Byte, Byte6, Numeric } mode = Text;
        std::vector<unsigned> buffer;
        auto end_bytes = [&](bool more) {
            // a group of five codewords is six bytes; at the end of 901's run
            // the rest are a byte each
            if (buffer.size() == 5 && (more || mode == Byte6)) {
                uint64_t v = 0;
                for (unsigned c : buffer) {
                    v = v * 900 + c;
                }
                for (int b = 5; b >= 0; --b) {
                    run += char((v >> (8 * b)) & 0xFF);
                }
                buffer.clear();
            } else if (!more) {
                for (unsigned c : buffer) {
                    run += char(c & 0xFF);
                }
                buffer.clear();
            }
        };
        auto end_numeric = [&]() {
            if (!buffer.empty()) {
                if (!pdf417_numeric(buffer, run)) {
                    return false;
                }
                buffer.clear();
            }
            return true;
        };
        auto leave = [&]() {
            if (mode == Byte || mode == Byte6) {
                end_bytes(false);
            } else if (mode == Numeric) {
                return end_numeric();
            }
            return true;
        };
        size_t i = 0;
        const size_t n = cw.size();
        while (i < n) {
            const unsigned c = cw[i++];
            if (c < 900) {
                switch (mode) {
                    case Text:
                        text_value(c / 30);
                        text_value(c % 30);
                        break;
                    case Byte:
                    case Byte6:
                        buffer.push_back(c);
                        if (buffer.size() == 5) {
                            const bool more = i < n && cw[i] < 900;
                            if (more || mode == Byte6) {
                                end_bytes(true);
                            }
                        } else if (buffer.size() > 5) {
                            return false;
                        }
                        break;
                    default:
                        buffer.push_back(c);
                        if (buffer.size() == 15) {
                            if (!end_numeric()) {
                                return false;
                            }
                        }
                        break;
                }
                continue;
            }
            // an ECI changes the interpretation of the bytes that follow, not
            // the compaction: Byte compaction goes on across it
            const bool eci_designator = c == 925 || c == 926 || c == 927;
            if (!(eci_designator && (mode == Byte || mode == Byte6)) && !leave()) {
                return false;
            }
            switch (c) {
                case 900:
                    mode = Text;
                    sub = Alpha;
                    shift = -1;
                    break;
                case 901:
                    mode = Byte;
                    break;
                case 924:
                    mode = Byte6;
                    break;
                case 902:
                    mode = Numeric;
                    break;
                case 913:
                    // one byte, then text again as it was
                    if (i >= n) {
                        return false;
                    }
                    run += char(cw[i++] & 0xFF);
                    mode = Text;
                    break;
                case 927:
                case 926:
                case 925: {
                    int value;
                    if (c == 927) {
                        if (i >= n) {
                            return false;
                        }
                        value = int(cw[i++]);
                    } else if (c == 926) {
                        if (i + 1 >= n) {
                            return false;
                        }
                        value = int(900 * (cw[i] + 1) + cw[i + 1]);
                        i += 2;
                    } else {
                        if (i >= n) {
                            return false;
                        }
                        value = int(810900 + cw[i++]);
                    }
                    if (mode == Byte || mode == Byte6) {
                        // the bytes of whole groups so far under the old
                        // interpretation; a group cut by the ECI goes on
                        // (its bytes come out under the new one)
                        flush();
                    } else {
                        flush();
                        mode = mode == Numeric ? Text : mode;
                    }
                    eci = value;
                    break;
                }
                case 921:   // reader initialisation: nothing in the data
                    break;
                case 928: {
                    // Macro PDF417: the segment index, the file id, the optional fields
                    flush();
                    std::vector<unsigned> group;
                    if (i + 2 > n) {
                        return false;
                    }
                    group = {cw[i], cw[i + 1]};
                    i += 2;
                    std::string index;
                    if (!pdf417_numeric(group, index)) {
                        return false;
                    }
                    found.has_part = true;
                    found.part_index = uint32_t(std::strtoul(index.c_str(), nullptr, 10));   // two codewords: at most 99999
                    std::string id;
                    while (i < n && cw[i] < 900) {
                        const std::string d = std::to_string(cw[i++]);
                        id += std::string(3 - d.size(), '0') + d;
                    }
                    found.part_id = id;
                    bool last = false;
                    while (i < n) {
                        const unsigned m = cw[i++];
                        if (m == 922) {
                            last = true;
                            continue;
                        }
                        if (m != 923 || i >= n) {
                            continue;
                        }
                        const unsigned field = cw[i++];
                        std::vector<unsigned> value;
                        while (i < n && cw[i] < 900) {
                            value.push_back(cw[i++]);
                        }
                        // the segment count (at most 99999: two codewords); a
                        // longer field is no count the standard allows
                        if (field == 1 && value.size() <= 2) {
                            std::string count;
                            if (pdf417_numeric(value, count)) {
                                found.part_count = uint32_t(std::strtoul(count.c_str(), nullptr, 10));
                            }
                        }
                    }
                    if (last && !found.part_count) {
                        found.part_count = found.part_index + 1;
                    }
                    flush();
                    return true;
                }
                case 922:
                case 923:
                    break;
                default:
                    return false;
            }
        }
        if (!leave()) {
            return false;
        }
        flush();
        return true;
    }

    bool pdf417_assemble(const std::vector<Pdf417Line>& lines, BarcodeRead& out, bool& located) {
        // the row indicators' votes: (rows - 1) / 3, level, (rows - 1) % 3, columns - 1
        std::map<int, int> v_rows3, v_level, v_rows_mod, v_cols;
        for (const auto& l : lines) {
            const int c = l.row % 3;
            auto indicator = [&](int value, int kind) {
                if (value < 0) {
                    return;
                }
                const int x = value % 30;
                if (kind == 0) {
                    ++v_rows3[x];
                } else if (kind == 1) {
                    ++v_level[x / 3];
                    ++v_rows_mod[x % 3];
                } else {
                    ++v_cols[x];
                }
            };
            indicator(l.left, c);              // left: 0 rows, 1 level, 2 columns
            indicator(l.right, (c + 2) % 3);   // right: 0 columns, 1 rows, 2 level
        }
        auto most = [](const std::map<int, int>& m) {
            int best = -1, count = 0;
            for (const auto& [k, n] : m) {
                if (n > count) {
                    count = n;
                    best = k;
                }
            }
            return best;
        };
        const int r3 = most(v_rows3), lv = most(v_level), rm = most(v_rows_mod), cm = most(v_cols);
        if (r3 < 0 || lv < 0 || rm < 0 || cm < 0) {
            return false;
        }
        const int rows = 3 * r3 + rm + 1, cols = cm + 1;
        if (rows < 3 || rows > 90 || cols < 1 || cols > 30 || lv > 8) {
            return false;
        }
        located = true;
        // the codewords by vote
        std::vector<std::map<int, int>> votes(size_t(rows) * cols);
        bool any_stop = false;
        for (const auto& l : lines) {
            if (l.row < 0 || l.row >= rows) {
                continue;
            }
            any_stop |= l.stop;
            for (size_t j = 0; j < l.words.size() && j < size_t(cols); ++j) {
                if (l.words[j] >= 0) {
                    ++votes[size_t(l.row) * cols + j][l.words[j]];
                }
            }
        }
        std::vector<unsigned> all(size_t(rows) * cols, 0);
        std::vector<size_t> erasures;
        for (size_t k = 0; k < all.size(); ++k) {
            const int v = most(votes[k]);
            if (v < 0) {
                erasures.push_back(k);
            } else {
                all[k] = unsigned(v);
            }
        }
        const size_t checks = size_t(2) << lv;
        if (checks + 1 > all.size() || rs_correct(gf_pdf417(), all, checks, 1, erasures, checks - 2) < 0) {
            return false;
        }
        const size_t length = all[0];
        if (length < 1 || length > all.size() - checks) {
            return false;
        }
        ScanFound found;
        if (!pdf417_parse(std::vector<unsigned>(all.begin() + 1, all.begin() + ptrdiff_t(length)), found)) {
            return false;
        }
        out.symbol = pdf417_symbol(all, uint32_t(rows), uint32_t(cols), lv, !any_stop);
        out.found = std::move(found);
        // the corners: the first and last rows' lines
        const Pdf417Line* top = nullptr;
        const Pdf417Line* bottom = nullptr;
        for (const auto& l : lines) {
            if (!top || l.row < top->row) {
                top = &l;
            }
            if (!bottom || l.row > bottom->row) {
                bottom = &l;
            }
        }
        out.found.corners[0] = top->from;
        out.found.corners[1] = top->to;
        out.found.corners[2] = bottom->to;
        out.found.corners[3] = bottom->from;
        return true;
    }

    void pdf417_scan(const ScanPass& pass, bool fast, size_t want, std::vector<BarcodeRead>& results, ScanStatus& status) {
        const ScanLuma& l = *pass.luma;
        const std::vector<ScanRegion> regions = scan_regions(l);
        const auto lines = scan_line_set(l, regions, fast);
        struct Hit {
            ScanPoint at, dir;
            double module;
        };
        std::vector<Hit> hits;
        ScanElements e;
        for (const auto& [a, b] : lines) {
            scan_line_elements(l, a, b, pass.inverted, e);
            if (e.widths.size() < 18) {
                continue;
            }
            for (int way = 0; way < 2; ++way) {
                const ScanElements copy = way ? e.reversed() : e;
                for (size_t i = 1; i + 16 < copy.widths.size(); i += 2) {
                    Pdf417Line line;
                    if (pdf417_line(copy, i, line)) {
                        const ScanPoint d = copy.to - copy.from;
                        const double len = std::hypot(d.x, d.y);
                        hits.push_back({line.from, {d.x / len, d.y / len}, line.module});
                    }
                }
            }
        }
        // the hits of one symbol: one direction, one module, on one left
        // edge; each comparison charged to the budget
        const double parallel = std::cos(10 * 3.14159265358979 / 180);
        std::vector<uint8_t> taken(hits.size(), 0);
        for (size_t a = 0; a < hits.size(); ++a) {
            if (taken[a]) {
                continue;
            }
            if (!pass.budget->spend(hits.size() - a)) {
                return;
            }
            std::vector<size_t> group = {a};
            taken[a] = 1;
            for (size_t b = a + 1; b < hits.size(); ++b) {
                if (taken[b] || scan_dot(hits[a].dir, hits[b].dir) < parallel ||
                    hits[b].module > 1.5 * hits[a].module || hits[a].module > 1.5 * hits[b].module) {
                    continue;
                }
                const ScanPoint diff = hits[b].at - hits[a].at;
                if (std::fabs(scan_dot(diff, hits[a].dir)) < 6 * hits[a].module && std::fabs(scan_cross(diff, hits[a].dir)) < 400 * hits[a].module) {
                    group.push_back(b);
                    taken[b] = 1;
                }
            }
            // the left edge's extent, then lines a module apart along it
            ScanPoint d = hits[a].dir;
            ScanPoint edge{-d.y, d.x};
            double lo = 1e300, hi = -1e300, module = 0;
            ScanPoint origin = hits[a].at;
            for (size_t g : group) {
                const double t = scan_dot(hits[g].at - origin, edge);
                lo = std::min(lo, t);
                hi = std::max(hi, t);
                module += hits[g].module;
            }
            module /= double(group.size());
            // one line from the edge at p along dir: its row read (false when
            // it starts no row there, or the budget is spent)
            bool spent = false;
            auto row_at = [&](ScanPoint p, ScanPoint dir, Pdf417Line& line) {
                ScanPoint a0, b0;
                if (!scan_clip(l, p + dir * (700 * module), dir, 700 * module + 10 * module, a0, b0)) {
                    return false;
                }
                // the line's samples, and its start patterns' reading at most
                // the elements again each
                if (!pass.budget->spend(uint64_t(scan_distance(a0, b0)) * 4)) {
                    spent = true;
                    return false;
                }
                scan_line_elements(l, a0, b0, pass.inverted, e);
                for (size_t i = 1; i + 16 < e.widths.size(); i += 2) {
                    if (pdf417_line(e, i, line) && scan_distance(line.from, p) < 12 * module) {
                        return true;
                    }
                }
                return false;
            };
            // the direction across the rows: a line read across a wide symbol
            // a degree off its rows ends in the next row (rows are three
            // modules tall), its words then of another cluster. The hits'
            // direction turned by up to 1.5 degrees, a quarter of one apart:
            // the one whose lines through the edge read the most words of
            // their rows, and the stop
            {
                int best = -1;
                ScanPoint best_d = d;
                for (int k = 0; k <= 12; ++k) {
                    const int step = (k + 1) / 2 * (k % 2 ? 1 : -1);   // 0, 1, -1, 2, -2 …
                    const double angle = step * 0.25 * 3.14159265358979 / 180;
                    const ScanPoint dir{d.x * std::cos(angle) - d.y * std::sin(angle), d.x * std::sin(angle) + d.y * std::cos(angle)};
                    int score = 0;
                    for (double f : {0.25, 0.5, 0.75}) {
                        Pdf417Line line;
                        if (row_at(origin + edge * (lo + (hi - lo) * f), dir, line)) {
                            for (int w : line.words) {
                                score += w >= 0;
                            }
                            score += line.stop ? 5 : 0;
                        }
                    }
                    if (spent) {
                        return;
                    }
                    if (score > best) {
                        best = score;
                        best_d = dir;
                    }
                }
                d = best_d;
                edge = ScanPoint{-d.y, d.x};
            }
            const double step = std::max(1.0, module * 0.75);
            std::vector<Pdf417Line> read;
            for (double t = lo - 12 * module; t <= hi + 12 * module; t += step) {
                Pdf417Line line;
                if (row_at(origin + edge * t, d, line)) {
                    read.push_back(std::move(line));
                }
                if (spent) {
                    return;
                }
            }
            if (read.size() < 3) {
                continue;
            }
            BarcodeRead r;
            bool located = false;
            if (!pdf417_assemble(read, r, located)) {
                status.damaged |= located;
                continue;
            }
            for (auto& c : r.found.corners) {
                c = c * pass.scale;
            }
            if (scan_seen(results, r.found.centre(), r.found.size(), *pass.budget)) {
                continue;
            }
            results.push_back(std::move(r));
            if (want && results.size() >= want) {
                return;
            }
        }
    }
}
