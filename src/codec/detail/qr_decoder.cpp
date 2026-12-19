//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/qr_decoder.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/qr.h>
#include <src/codec/detail/eci.h>
#include <src/codec/detail/gf_rs.h>
#include <src/codec/detail/qr_decoder.h>
#include <src/codec/detail/qr_encoder.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    bool qr_cross_runs(const ScanBits& b, int x, int y, int dx, int dy, int limit, uint32_t (&runs)[5], double& offset) noexcept {
        if (!b.get(x, y)) {
            return false;
        }
        // walk one way: centre's rest, light, dark
        auto walk = [&](int sign, uint32_t (&out)[3]) {
            int cx = x + sign * dx, cy = y + sign * dy;
            const bool want[3] = {true, false, true};
            for (int k = 0; k < 3; ++k) {
                uint32_t n = 0;
                while (b.get(cx, cy) == want[k] && n <= uint32_t(limit)) {
                    ++n;
                    cx += sign * dx;
                    cy += sign * dy;
                    if (cx < -1 || cy < -1 || cx > int(b.width) || cy > int(b.height)) {
                        break;
                    }
                }
                out[k] = n;
                if (n > uint32_t(limit)) {
                    return false;
                }
            }
            return true;
        };
        uint32_t back[3], fore[3];
        if (!walk(-1, back) || !walk(1, fore)) {
            return false;
        }
        runs[0] = back[2];
        runs[1] = back[1];
        runs[2] = back[0] + fore[0] + 1;
        runs[3] = fore[1];
        runs[4] = fore[2];
        offset = (double(fore[0]) - double(back[0])) / 2.0;
        return runs[0] && runs[1] && runs[3] && runs[4];
    }

    std::vector<QrFinder> qr_finders(const ScanBits& b) {
        ScanCentres found(b.width, b.height, 2);
        std::vector<uint32_t> runs;
        const uint32_t step = b.height >= 1000 ? 2 : 1;
        for (uint32_t y = 0; y < b.height; y += step) {
            b.row_runs(y, runs);
            uint32_t start = 0;   // where runs[i] starts
            for (size_t i = 0; i < runs.size(); ++i) {
                if (i % 2 == 1 && i + 4 < runs.size()) {
                    double m;
                    if (qr_finder_ratio(&runs[i], m)) {
                        const uint32_t centre_start = start + runs[i] + runs[i + 1];
                        double cx = centre_start + runs[i + 2] / 2.0;
                        const int limit = int(m * 4.5) + 2;
                        uint32_t v[5], h[5], d[5];
                        double off, vm, hm;
                        if (qr_cross_runs(b, int(cx), int(y), 0, 1, limit, v, off) && qr_finder_ratio(v, vm)) {
                            const double cy = y + 0.5 + off;
                            const double hor = runs[i] + runs[i + 1] + runs[i + 2] + runs[i + 3] + runs[i + 4];
                            const double ver = v[0] + v[1] + v[2] + v[3] + v[4];
                            if (ver > 0.6 * hor && ver < 1.6 * hor &&
                                qr_cross_runs(b, int(cx), int(cy), 1, 0, limit, h, off) && qr_finder_ratio(h, hm)) {
                                cx = std::floor(cx) + 0.5 + off;
                                double dm;
                                // the diagonal's steps are √2 pixels: its module is the
                                // vertical one (the symbol square to the image) down to
                                // half of it (the symbol turned 45°, the diagonal along
                                // its side)
                                if (qr_cross_runs(b, int(cx), int(cy), 1, 1, int(limit * 1.5), d, off) && qr_finder_ratio(d, dm) &&
                                    dm > 0.4 * vm && dm < 1.6 * vm) {
                                    const double module = (h[0] + h[1] + h[2] + h[3] + h[4] + ver) / 14.0;
                                    found.add(cx, cy, module);
                                }
                            }
                        }
                    }
                }
                start += runs[i];
            }
        }
        return std::move(found.centres);
    }

    bool qr_alignment(const ScanBits& b, ScanPoint at, double module, double radius, ScanPoint ax, ScanPoint ay, ScanBudget& budget,
                      ScanPoint& out) {
        if (!(radius > 0) || !std::isfinite(at.x) || !std::isfinite(at.y)) {
            return false;
        }
        const double w = std::min(double(b.width), at.x + radius) - std::max(0.0, at.x - radius);
        const double h = std::min(double(b.height), at.y + radius) - std::max(0.0, at.y - radius);
        if (w <= 1 || h <= 1 || !budget.spend(uint64_t(w) * uint64_t(h))) {
            return false;
        }
        const int x0 = std::max(0, int(at.x - radius)), x1 = std::min(int(b.width) - 1, int(at.x + radius));
        const int y0 = std::max(0, int(at.y - radius)), y1 = std::min(int(b.height) - 1, int(at.y + radius));
        if (x0 >= x1 || y0 >= y1) {
            return false;
        }
        const double t = module * 0.6;
        double best = 1e300;
        int best_score = 0;
        bool found = false;
        const int limit = int(module * 3) + 2;
        std::vector<int> r, starts;
        for (int y = y0; y <= y1; ++y) {
            // runs of the row inside the window
            r.clear();
            starts.clear();
            bool dark = b.get(x0, y);
            int start = x0;
            for (int x = x0 + 1; x <= x1 + 1; ++x) {
                const bool d = x <= x1 ? b.get(x, y) : !dark;
                if (d != dark) {
                    r.push_back((x - start) * (dark ? 1 : -1));
                    starts.push_back(start);
                    start = x;
                    dark = d;
                }
            }
            for (size_t i = 1; i + 1 < r.size(); ++i) {
                // light, dark centre, light, each about a module, dark either side
                if (r[i] <= 0 || r[i - 1] >= 0 || r[i + 1] >= 0) {
                    continue;
                }
                if (std::fabs(-r[i - 1] - module) > t || std::fabs(r[i] - module) > t || std::fabs(-r[i + 1] - module) > t) {
                    continue;
                }
                if (i < 2 || i + 2 >= r.size() || r[i - 2] <= 0 || r[i + 2] <= 0) {
                    continue;
                }
                // down the column: the dark centre, the light ring either side,
                // then the dark ring's first pixel (what lies past the ring is
                // the symbol's data, of any length: not measured)
                const int cx = starts[i] + r[i] / 2;
                auto run = [&](int from, int step, bool want) {
                    int n = 0;
                    for (int yy = from; n <= limit && b.get(cx, yy) == want; yy += step) {
                        ++n;
                    }
                    return n;
                };
                const int up = run(y - 1, -1, true), down = run(y + 1, 1, true);
                const int centre = up + down + 1;
                const int light_up = run(y - up - 1, -1, false), light_down = run(y + down + 1, 1, false);
                if (centre > limit || light_up > limit || light_down > limit || !b.get(cx, y - up - 1 - light_up) ||
                    !b.get(cx, y + down + 1 + light_down)) {
                    continue;
                }
                if (std::fabs(light_up - module) > t || std::fabs(centre - module) > t * 1.2 || std::fabs(light_down - module) > t) {
                    continue;
                }
                const double off = (double(down) - double(up)) / 2.0;
                const ScanPoint p{starts[i] + r[i] / 2.0, y + 0.5 + off};
                // the whole pattern on the symbol's axes: its 25 modules, the
                // ring of light round the centre and the dark ring round it
                // (what a run of the data that looks like one seldom has)
                int score = 0;
                for (int my = -2; my <= 2; ++my) {
                    for (int mx = -2; mx <= 2; ++mx) {
                        const ScanPoint q = p + ax * mx + ay * my;
                        score += b.get(int(std::floor(q.x)), int(std::floor(q.y))) == (std::max(std::abs(mx), std::abs(my)) != 1);
                    }
                }
                const double d = scan_distance(p, at);
                if (score >= 20 && (score > best_score || (score == best_score && d < best))) {
                    best = d;
                    best_score = score;
                    out = p;
                    found = true;
                }
            }
        }
        return found;
    }

    int qr_format_decode(uint32_t bits, int& distance) noexcept {
        int best = -1;
        distance = 16;
        for (uint32_t data = 0; data < 32; ++data) {
            uint32_t rem = data;
            for (int i = 0; i < 10; ++i) {
                rem = (rem << 1) ^ ((rem >> 9) * 0x537);
            }
            const uint32_t word = ((data << 10) | rem) ^ 0x5412;
            const int d = std::popcount(word ^ bits);
            if (d < distance) {
                distance = d;
                best = int(data);
            }
        }
        return distance <= 3 ? best : -1;
    }

    int qr_version_decode(uint32_t bits) noexcept {
        int best = 0, distance = 19;
        for (uint32_t v = 7; v <= 40; ++v) {
            uint32_t rem = v;
            for (int i = 0; i < 12; ++i) {
                rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
            }
            const uint32_t word = v << 12 | rem;
            const int d = std::popcount(word ^ bits);
            if (d < distance) {
                distance = d;
                best = int(v);
            }
        }
        return distance <= 3 ? best : 0;
    }

    auto QrGrid::map(double mx, double my) const noexcept -> ScanPoint {
        if (cells.empty()) {
            return global.apply(mx, my);
        }
        const size_t n = axis.size() - 1;
        size_t i = 0, j = 0;
        while (i + 1 < n && mx >= axis[i + 1]) {
            ++i;
        }
        while (j + 1 < n && my >= axis[j + 1]) {
            ++j;
        }
        return cells[j * n + i].apply(mx, my);
    }

    std::vector<uint8_t> qr_sample(const ScanBits& b, const QrGrid& g, int dim, double module) {
        std::vector<uint8_t> m(size_t(dim) * dim);
        const bool vote = module >= 3;
        const double q = 0.25;
        for (int y = 0; y < dim; ++y) {
            for (int x = 0; x < dim; ++x) {
                const ScanPoint p = g.map(x + 0.5, y + 0.5);
                int dark = b.get(int(std::floor(p.x)), int(std::floor(p.y)));
                if (vote) {
                    int n = dark;
                    for (const auto& o : {ScanPoint{-q, -q}, ScanPoint{q, -q}, ScanPoint{-q, q}, ScanPoint{q, q}}) {
                        const ScanPoint s = g.map(x + 0.5 + o.x, y + 0.5 + o.y);
                        n += b.get(int(std::floor(s.x)), int(std::floor(s.y)));
                    }
                    dark = n >= 3;
                }
                m[size_t(y) * dim + x] = uint8_t(dark);
            }
        }
        return m;
    }

    bool qr_parse(const std::vector<uint8_t>& data, int version, ScanFound& found, bool& unsupported) {
        ScanBitReader r(data);
        const int g = version <= 9 ? 0 : version <= 26 ? 1 : 2;
        int eci = -1;
        bool fnc1 = false;
        static constexpr char Alnum[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
        auto percent = [&](std::string& s) {
            // in FNC1 modes, % is GS and %% is %
            std::string o;
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] == '%') {
                    if (i + 1 < s.size() && s[i + 1] == '%') {
                        o += '%';
                        ++i;
                    } else {
                        o += '\x1D';
                    }
                } else {
                    o += s[i];
                }
            }
            s.swap(o);
        };
        bool first = true;
        while (r.left() >= 4) {
            uint32_t mode;
            r.read(4, mode);
            if (mode == 0) {
                break;
            }
            uint32_t count;
            std::string s;
            switch (mode) {
                case 1: {   // numeric
                    if (!r.read(10 + 2 * g, count)) {
                        return false;
                    }
                    for (uint32_t k = 0; k < count; k += 3) {
                        const uint32_t n = std::min<uint32_t>(3, count - k);
                        uint32_t v;
                        if (!r.read(int(n * 3 + 1), v) || v >= (n == 3 ? 1000u : n == 2 ? 100u : 10u)) {
                            return false;
                        }
                        char d[3];
                        for (int t = int(n) - 1; t >= 0; --t) {
                            d[t] = char('0' + v % 10);
                            v /= 10;
                        }
                        s.append(d, n);
                    }
                    found.add(s, -1);
                    break;
                }
                case 2: {   // alphanumeric
                    if (!r.read(9 + 2 * g, count)) {
                        return false;
                    }
                    for (uint32_t k = 0; k < count; k += 2) {
                        uint32_t v;
                        if (k + 1 < count) {
                            if (!r.read(11, v) || v >= 45 * 45) {
                                return false;
                            }
                            s += Alnum[v / 45];
                            s += Alnum[v % 45];
                        } else {
                            if (!r.read(6, v) || v >= 45) {
                                return false;
                            }
                            s += Alnum[v];
                        }
                    }
                    if (fnc1) {
                        percent(s);
                    }
                    found.add(s, -1);
                    break;
                }
                case 4: {   // byte
                    if (!r.read(g == 0 ? 8 : 16, count) || r.left() < size_t(count) * 8) {
                        return false;
                    }
                    s.resize(count);
                    for (uint32_t k = 0; k < count; ++k) {
                        uint32_t v;
                        r.read(8, v);
                        s[k] = char(v);
                    }
                    found.add(s, eci);
                    break;
                }
                case 8: {   // Kanji: 13-bit values, Shift JIS pairs
                    if (!r.read(8 + 2 * g, count) || r.left() < size_t(count) * 13) {
                        return false;
                    }
                    for (uint32_t k = 0; k < count; ++k) {
                        uint32_t v;
                        r.read(13, v);
                        const uint32_t c = qr_kanji_sjis(v);
                        s += char(c >> 8);
                        s += char(c & 0xFF);
                    }
                    found.add(s, 20);
                    break;
                }
                case 7: {   // ECI: 8, 16 or 24 bits by its first bits
                    uint32_t v;
                    if (!r.read(8, v)) {
                        return false;
                    }
                    if ((v & 0x80) == 0) {
                        eci = int(v);
                    } else if ((v & 0xC0) == 0x80) {
                        uint32_t w;
                        if (!r.read(8, w)) {
                            return false;
                        }
                        eci = int((v & 0x3F) << 8 | w);
                    } else if ((v & 0xE0) == 0xC0) {
                        uint32_t w;
                        if (!r.read(16, w)) {
                            return false;
                        }
                        eci = int((v & 0x1F) << 16 | w);
                    } else {
                        return false;
                    }
                    break;
                }
                case 3: {   // structured append: position, total - 1, parity
                    uint32_t index, total, parity;
                    if (!r.read(4, index) || !r.read(4, total) || !r.read(8, parity)) {
                        return false;
                    }
                    found.has_part = true;
                    found.part_index = index;
                    found.part_count = total + 1;
                    found.part_id = std::to_string(parity);
                    break;
                }
                case 5:   // FNC1 in the first position: GS1
                    fnc1 = true;
                    found.gs1 = first || found.gs1;
                    break;
                case 9: {   // FNC1 in the second position: the application indicator in front
                    uint32_t v;
                    if (!r.read(8, v)) {
                        return false;
                    }
                    fnc1 = true;
                    if (v < 100) {
                        const char d[2] = {char('0' + v / 10), char('0' + v % 10)};
                        found.add(std::string_view(d, 2), -1);
                    } else if ((v >= 165 && v <= 190) || (v >= 197 && v <= 222)) {
                        const char c = char(v - 100);
                        found.add(std::string_view(&c, 1), -1);
                    } else {
                        return false;
                    }
                    break;
                }
                case 13:   // Hanzi (GB/T 18284): GB 2312, which the module does not decode yet
                    unsupported = true;
                    return false;
                default:
                    return false;
            }
            if (mode != 3 && mode != 7) {
                first = false;
            }
        }
        return true;
    }

    bool qr_decode_grid(const std::vector<uint8_t>& m, int v, QrRead& out, bool& located, bool& unsupported) {
        const int dim = 17 + 4 * v;
        auto at = [&](int x, int y) { return uint32_t(m[size_t(y) * dim + x]); };
        uint32_t f1 = 0, f2 = 0;
        for (int i = 0; i <= 5; ++i) {
            f1 |= at(8, i) << i;
        }
        f1 |= at(8, 7) << 6 | at(8, 8) << 7 | at(7, 8) << 8;
        for (int i = 9; i < 15; ++i) {
            f1 |= at(14 - i, 8) << i;
        }
        for (int i = 0; i < 8; ++i) {
            f2 |= at(dim - 1 - i, 8) << i;
        }
        for (int i = 8; i < 15; ++i) {
            f2 |= at(8, dim - 15 + i) << i;
        }
        int d1, d2;
        const int a = qr_format_decode(f1, d1), b = qr_format_decode(f2, d2);
        const int format = d1 <= d2 ? (a >= 0 ? a : b) : (b >= 0 ? b : a);
        if (format < 0) {
            return false;
        }
        // a symbol located (whose codewords failing is damage, not chance):
        // its two format copies agree, or one is exact. Any 15 bits lie
        // within 3 of one of the 32 format words more often than not, so one
        // copy within its correction is no evidence (a triple of finders of
        // three symbols on a sheet reads one)
        located |= (a >= 0 && a == b) || std::min(d1, d2) == 0;
        static constexpr QrLevel levels[4] = {QrLevel::medium, QrLevel::low, QrLevel::high, QrLevel::quartile};
        const QrLevel level = levels[format >> 3];
        const int mask = format & 7;
        QrSymbol layout;
        layout.level = level;
        layout.layout(v);
        const std::vector<uint32_t> positions = layout.data_positions();
        const int raw = qr_raw_modules(v) / 8;
        std::vector<uint8_t> codewords(size_t(raw), 0);
        for (size_t i = 0; i < size_t(raw) * 8 && i < positions.size(); ++i) {
            const uint32_t p = positions[i];
            const int x = int(p % uint32_t(dim)), y = int(p / uint32_t(dim));
            const uint32_t bit = at(x, y) ^ uint32_t(QrSymbol::flips(mask, x, y));
            codewords[i >> 3] = uint8_t(codewords[i >> 3] | bit << (7 - (i & 7)));
        }
        // the blocks, de-interleaved
        const int blocks = QrTables::blocks[int(level)][v], ecc = QrTables::ecc_per_block[int(level)][v];
        const int short_blocks = blocks - raw % blocks, short_len = raw / blocks;
        std::vector<std::vector<unsigned>> parts(static_cast<size_t>(blocks));
        std::vector<int> data_len(static_cast<size_t>(blocks));
        for (int j = 0; j < blocks; ++j) {
            data_len[size_t(j)] = short_len - ecc + (j < short_blocks ? 0 : 1);
        }
        size_t k = 0;
        for (int i = 0; i <= short_len - ecc; ++i) {
            for (int j = 0; j < blocks; ++j) {
                if (i < data_len[size_t(j)]) {
                    parts[size_t(j)].push_back(codewords[k++]);
                }
            }
        }
        for (int i = 0; i < ecc; ++i) {
            for (int j = 0; j < blocks; ++j) {
                parts[size_t(j)].push_back(codewords[k++]);
            }
        }
        const size_t limit = size_t(ecc - qr_misdecode(v, level));
        std::vector<uint8_t> data;
        static const std::vector<size_t> none;
        for (int j = 0; j < blocks; ++j) {
            auto& p = parts[size_t(j)];
            if (rs_correct(gf_qr(), p, size_t(ecc), 0, none, limit) < 0) {
                return false;
            }
            for (int i = 0; i < data_len[size_t(j)]; ++i) {
                data.push_back(uint8_t(p[size_t(i)]));
            }
        }
        ScanFound found;
        if (!qr_parse(data, v, found, unsupported)) {
            return false;
        }
        out.symbol.build(data, v, level, mask);
        out.found = std::move(found);
        return true;
    }

    bool qr_attempt(const ScanBits& b, const QrFinder& tl, const QrFinder& tr, const QrFinder& bl, ScanBudget& budget, QrRead& out,
                           bool& located, bool& unsupported) {
        const ScanPoint ptl{tl.x, tl.y}, ptr{tr.x, tr.y}, pbl{bl.x, bl.y};
        const double module = (tl.module + tr.module + bl.module) / 3;
        const double across = scan_distance(ptl, ptr) / ((tl.module + tr.module) / 2);
        const double down = scan_distance(ptl, pbl) / ((tl.module + bl.module) / 2);
        const double side = (across + down) / 2 + 7;
        const int estimate = std::clamp(int(std::lround((side - 17) / 4)), 1, 40);
        // before any window is searched (an alignment pattern, the version
        // information): the timing patterns, row 6 and column 6 between the
        // finders, alternate on the three finders' own grid (the edges they
        // lie on are the finders', whatever the fourth corner) for a version
        // within 2 of the estimate. Three finders of three symbols (a sheet
        // of labels: most triples of a finder's neighbours) match half their
        // samples, as data does, and cost a few samples, not a search
        {
            double best = 0;
            for (int d = -2; d <= 2; ++d) {
                const int v = estimate + d;
                if (v < 1 || v > 40) {
                    continue;
                }
                const int dim = 17 + 4 * v;
                const ScanPoint ux = (ptr - ptl) * (1.0 / (dim - 7)), uy = (pbl - ptl) * (1.0 / (dim - 7));
                // along each edge the modules grow from one finder's size to
                // the other's (a symbol seen at a slant): the map of the line
                // t -> t / (t + k (1 - t)), whose slope is 1/k at one end and
                // k at the other, k the root of the two sizes' ratio
                auto along = [](double t, double k) { return t / (t + k * (1 - t)); };
                const double kx = std::sqrt(tr.module / tl.module), ky = std::sqrt(bl.module / tl.module);
                int match = 0, total = 0;
                for (int i = 8; i < dim - 8; ++i) {
                    const bool want = i % 2 == 0;
                    const double t = (i + 0.5 - 3.5) / (dim - 7);
                    const ScanPoint p = ptl + (ptr - ptl) * along(t, kx) + uy * (6.5 - 3.5);
                    const ScanPoint q = ptl + ux * (6.5 - 3.5) + (pbl - ptl) * along(t, ky);
                    match += b.get(int(std::floor(p.x)), int(std::floor(p.y))) == want;
                    match += b.get(int(std::floor(q.x)), int(std::floor(q.y))) == want;
                    total += 2;
                }
                if (!budget.spend(uint64_t(total))) {
                    return false;
                }
                best = std::max(best, double(match) / std::max(1, total));
            }
            if (best < 0.6) {
                return false;
            }
        }
        // the map of version v's grid; the fourth corner the alignment pattern
        // found (`aligned`), or the affine completion moved by `shift`
        auto transform_for = [&](int v, QrGrid& g, ScanPoint shift, bool& aligned) {
            aligned = false;
            const int dim = 17 + 4 * v;
            // the finders' centres and the fourth corner: the alignment pattern
            // found, or the affine completion
            ScanPoint src[4] = {{3.5, 3.5}, {dim - 3.5, 3.5}, {dim - 3.5, dim - 3.5}, {3.5, dim - 3.5}};
            ScanPoint to[4] = {ptl, ptr, ptr + pbl - ptl + shift, pbl};
            if (v >= 2) {
                const double f = (dim - 10.0) / (dim - 7.0);
                const ScanPoint predicted = ptl + (ptr - ptl) * f + (pbl - ptl) * f;
                ScanPoint found;
                const ScanPoint ax = (ptr - ptl) * (1.0 / (dim - 7)), ay = (pbl - ptl) * (1.0 / (dim - 7));
                if (qr_alignment(b, predicted, module, module * (4 + v / 4.0), ax, ay, budget, found)) {
                    src[2] = {dim - 6.5, dim - 6.5};
                    to[2] = found;
                    aligned = true;
                }
            }
            g.global = ScanTransform::quad_to_quad(src, to);
            g.cells.clear();
            g.axis.clear();
            if (!g.global.valid()) {
                return false;
            }
            if (v >= 7) {
                // every alignment pattern from its prediction, cell by cell between them
                QrSymbol layout;
                layout.version = v;
                layout.size = dim;
                const std::vector<int> pos = layout.alignment_positions();
                const size_t n = pos.size();
                std::vector<ScanPoint> grid(n * n);
                for (size_t j = 0; j < n; ++j) {
                    for (size_t i = 0; i < n; ++i) {
                        const ScanPoint pm{pos[i] + 0.5, pos[j] + 0.5};
                        ScanPoint p = g.global.apply(pm);
                        const bool finder = (i == 0 && j == 0) || (i == n - 1 && j == 0) || (i == 0 && j == n - 1);
                        ScanPoint found;
                        const ScanPoint ax = g.global.apply(pm.x + 1, pm.y) - p, ay = g.global.apply(pm.x, pm.y + 1) - p;
                        if (!finder && qr_alignment(b, p, module, module * 3, ax, ay, budget, found)) {
                            p = found;
                        }
                        grid[j * n + i] = p;
                    }
                }
                for (size_t i = 0; i < n; ++i) {
                    g.axis.push_back(pos[i] + 0.5);
                }
                g.cells.resize((n - 1) * (n - 1));
                for (size_t j = 0; j + 1 < n; ++j) {
                    for (size_t i = 0; i + 1 < n; ++i) {
                        const ScanPoint mf[4] = {{pos[i] + 0.5, pos[j] + 0.5},
                                                 {pos[i + 1] + 0.5, pos[j] + 0.5},
                                                 {pos[i + 1] + 0.5, pos[j + 1] + 0.5},
                                                 {pos[i] + 0.5, pos[j + 1] + 0.5}};
                        const ScanPoint mt[4] = {grid[j * n + i], grid[j * n + i + 1], grid[(j + 1) * n + i + 1], grid[(j + 1) * n + i]};
                        g.cells[j * (n - 1) + i] = ScanTransform::quad_to_quad(mf, mt);
                        if (!g.cells[j * (n - 1) + i].valid()) {
                            g.cells.clear();
                            g.axis.clear();
                            return true;
                        }
                    }
                }
            }
            return true;
        };
        std::vector<int> versions;
        if (estimate >= 6) {
            // the version information next to the top-right and bottom-left finders
            QrGrid g;
            bool aligned;
            if (transform_for(std::max(estimate, 7), g, ScanPoint{}, aligned)) {
                const int dim = 17 + 4 * std::max(estimate, 7);
                uint32_t v1 = 0, v2 = 0;
                for (int i = 0; i < 18; ++i) {
                    const int a = dim - 11 + i % 3, c = i / 3;
                    ScanPoint p = g.global.apply(a + 0.5, c + 0.5);
                    v1 |= uint32_t(b.get(int(std::floor(p.x)), int(std::floor(p.y)))) << i;
                    p = g.global.apply(c + 0.5, a + 0.5);
                    v2 |= uint32_t(b.get(int(std::floor(p.x)), int(std::floor(p.y)))) << i;
                }
                const int va = qr_version_decode(v1), vb = qr_version_decode(v2);
                if (va) {
                    versions.push_back(va);
                }
                if (vb && vb != va) {
                    versions.push_back(vb);
                }
            }
        }
        for (int d : {0, -1, 1, -2, 2}) {
            const int v = estimate + d;
            if (v >= 1 && v <= 40 && std::find(versions.begin(), versions.end(), v) == versions.end() && (v < 7 || versions.empty())) {
                versions.push_back(v);
            }
        }
        // a version's grid sampled and decoded: false when it is no symbol's
        // (its timing patterns do not alternate) or does not decode
        double timing = 0;   // the share of the last grid's timing samples that alternated
        auto decode = [&](int v, const QrGrid& g) -> int {
            const int dim = 17 + 4 * v;
            // the timing patterns first, row 6 and column 6 alternating
            // between the finders: three finders that are no symbol's (of
            // two symbols, or of a symbol's data) fail here, at the cost of
            // a few samples, before the grid is sampled
            int match = 0, total = 0;
            for (int i = 8; i < dim - 8; ++i) {
                const bool want = i % 2 == 0;
                const ScanPoint p = g.map(i + 0.5, 6.5), q = g.map(6.5, i + 0.5);
                match += b.get(int(std::floor(p.x)), int(std::floor(p.y))) == want;
                match += b.get(int(std::floor(q.x)), int(std::floor(q.y))) == want;
                total += 2;
            }
            if (!budget.spend(uint64_t(total))) {
                return -1;
            }
            timing = double(match) / std::max(1, total);
            if (match * 10 < total * 7) {
                return 0;
            }
            // the samples, then Reed–Solomon's work at most: the codewords
            // times their checks
            if (!budget.spend(uint64_t(dim) * dim * (module >= 3 ? 5 : 1) + uint64_t(qr_raw_modules(v) / 8) * 30)) {
                return -1;
            }
            const std::vector<uint8_t> m = qr_sample(b, g, dim, module);
            if (!qr_decode_grid(m, v, out, located, unsupported)) {
                return 0;
            }
            out.found.corners[0] = g.map(0, 0);
            out.found.corners[1] = g.map(dim, 0);
            out.found.corners[2] = g.map(dim, dim);
            out.found.corners[3] = g.map(0, dim);
            return 1;
        };
        // a symbol decoded through an affine fourth corner (no alignment
        // pattern): the corner placed where the modules sampled agree best
        // with the symbol rebuilt, a quarter of a module apart within a
        // module of where it decoded, so that its corners are the symbol's
        // and not the completion's (a symbol at a slant)
        auto refine = [&](int v, ScanPoint at) {
            const int dim = 17 + 4 * v;
            if (!budget.spend(uint64_t(81) * dim * dim)) {
                return;
            }
            int best = -1, nearest = 0;
            for (int dy = -4; dy <= 4; ++dy) {
                for (int dx = -4; dx <= 4; ++dx) {
                    QrGrid h;
                    bool aligned;
                    const ScanPoint shift = at + ScanPoint{dx * module / 4, dy * module / 4};
                    if (!transform_for(v, h, shift, aligned) || aligned) {
                        continue;
                    }
                    int score = 0;
                    for (int y = 0; y < dim; ++y) {
                        for (int x = 0; x < dim; ++x) {
                            const ScanPoint p = h.map(x + 0.5, y + 0.5);
                            score += b.get(int(std::floor(p.x)), int(std::floor(p.y))) == (out.symbol.at(x, y) != 0);
                        }
                    }
                    // of places that agree as well, the nearest the decoded one
                    const int away = dx * dx + dy * dy;
                    if (score > best || (score == best && away < nearest)) {
                        best = score;
                        nearest = away;
                        out.found.corners[0] = h.map(0, 0);
                        out.found.corners[1] = h.map(dim, 0);
                        out.found.corners[2] = h.map(dim, dim);
                        out.found.corners[3] = h.map(0, dim);
                    }
                }
            }
        };
        for (int v : versions) {
            QrGrid g;
            bool aligned;
            if (!transform_for(v, g, ScanPoint{}, aligned)) {
                continue;
            }
            const int r = decode(v, g);
            if (r > 0 && !aligned) {
                refine(v, ScanPoint{});
            }
            if (r != 0) {
                return r > 0;
            }
            // no alignment pattern to place the fourth corner (version 1, or
            // one not found): a symbol seen at a slant has it off the affine
            // completion; the places round it, half a module apart, to a
            // module and a half, nearest first
            // ... when its timing patterns nearly alternate there: three
            // finders of no one symbol (of three symbols of a sheet) match
            // half the samples, as data does, and are left at once
            if (aligned || v > 6 || unsupported || timing < 0.6) {
                continue;
            }
            for (int ring = 1; ring <= 3; ++ring) {
                for (int dy = -ring; dy <= ring; ++dy) {
                    for (int dx = -ring; dx <= ring; ++dx) {
                        if (std::max(std::abs(dx), std::abs(dy)) != ring) {
                            continue;
                        }
                        QrGrid h;
                        if (!transform_for(v, h, ScanPoint{dx * module / 2, dy * module / 2}, aligned)) {
                            continue;
                        }
                        const int k = decode(v, h);
                        if (k > 0) {
                            refine(v, ScanPoint{dx * module / 2, dy * module / 2});
                        }
                        if (k != 0) {
                            return k > 0;
                        }
                    }
                }
            }
        }
        return false;
    }

    void qr_scan(const ScanPass& pass, size_t want, std::vector<QrRead>& results, ScanStatus& status, std::vector<QrFinder>& alone) {
        const ScanBits& b = *pass.bits;
        std::vector<QrFinder> finders = qr_finders(b);
        alone.clear();
        if (finders.size() < 3) {
            alone = finders;   // Micro QR's single finders, perhaps
            return;
        }
        const size_t n = finders.size();
        // each finder's nearest finders of a like module and as many lines
        // seen (Near at most, from a grid of the finders, rings of cells
        // outwards until Near are found and the next ring lies past the
        // farthest, or past a symbol's reach: 300 modules; a finder seen on
        // fewer than 0.6 of the lines, a pattern of the data, counts as
        // farther than all of them): a symbol's two other finders are among
        // its corner finder's nearest, whatever the number of symbols in the
        // image. The finders are taken in turn (below), each as the corner of
        // the triples of its nearest, those tried squarest first; the cells,
        // finders and triples looked at are charged to the budget
        constexpr size_t Near = 12;
        const double cell = std::max(16.0, std::sqrt(double(b.width) * b.height / double(n)));
        const uint32_t cols = uint32_t(b.width / cell) + 1, rows = uint32_t(b.height / cell) + 1;
        std::vector<uint32_t> head(size_t(cols) * rows, 0), next(n, 0);
        auto cell_of = [&](double v, uint32_t count) { return v <= 0 ? 0u : std::min(count - 1, uint32_t(v / cell)); };
        for (size_t i = 0; i < n; ++i) {
            const size_t c = size_t(cell_of(finders[i].y, rows)) * cols + cell_of(finders[i].x, cols);
            next[i] = head[c];
            head[c] = uint32_t(i + 1);
        }
        const ScanPoint image_centre{b.width / 2.0, b.height / 2.0};
        std::vector<uint32_t> order(n);
        for (size_t i = 0; i < n; ++i) {
            order[i] = uint32_t(i);
        }
        // the finders seen on most lines first (a pattern of the data is seen
        // on fewer than 0.6 of the most: a large symbol's data holds many),
        // each kind nearest the image's centre first
        int most = 0;
        for (const QrFinder& f : finders) {
            most = std::max(most, f.count);
        }
        auto weak = [&](uint32_t x) { return finders[x].count * 5 < most * 3; };
        std::stable_sort(order.begin(), order.end(), [&](uint32_t x, uint32_t y) {
            if (weak(x) != weak(y)) {
                return weak(y);
            }
            return scan_distance({finders[x].x, finders[x].y}, image_centre) < scan_distance({finders[y].x, finders[y].y}, image_centre);
        });
        struct Triple {
            uint32_t tr, bl;
            double score;
        };
        std::vector<Triple> triples;
        std::vector<std::pair<double, uint32_t>> near;
        std::vector<uint8_t> used(n, 0);
        for (const uint32_t i : order) {
            if (used[i]) {
                continue;
            }
            const QrFinder& a = finders[i];
            const int cx = int(cell_of(a.x, cols)), cy = int(cell_of(a.y, rows));
            const double reach = 300 * a.module;
            near.clear();
            uint64_t work = 0;
            for (int ring = 0; ring <= int(std::max(cols, rows)); ++ring) {
                if (double(ring - 1) * cell > reach || (near.size() >= Near && double(ring - 1) * cell > near[Near - 1].first)) {
                    break;
                }
                // the ring's cells alone, each a step of the work charged
                work += qr_ring(cx, cy, ring, int(cols), int(rows), [&](int x, int y) {
                    for (uint32_t j = head[size_t(y) * cols + size_t(x)]; j; j = next[j - 1]) {
                        const QrFinder& c = finders[j - 1];
                        ++work;
                        const double lo = std::min(a.module, c.module), hi = std::max(a.module, c.module);
                        const double d = std::hypot(c.x - a.x, c.y - a.y);
                        if (j - 1 == i || used[j - 1] || hi > 1.6 * lo || d < 7 * lo || d > reach) {
                            continue;
                        }
                        // a finder seen on fewer than 0.6 of this one's lines
                        // (a pattern of the data) after every one seen on as many
                        near.push_back({(c.count * 5 < a.count * 3 ? 1e12 : 0) + d, j - 1});
                    }
                });
                if (near.size() > Near) {
                    std::partial_sort(near.begin(), near.begin() + Near, near.end());
                    near.resize(Near);
                } else {
                    std::sort(near.begin(), near.end());
                }
            }
            if (!pass.budget->spend(work + near.size() * near.size())) {
                return;
            }
            // the triples this finder is the corner of: the other two of a
            // like module, legs of like length at nearly a right angle
            triples.clear();
            for (size_t p1 = 0; p1 < near.size(); ++p1) {
                for (size_t p2 = p1 + 1; p2 < near.size(); ++p2) {
                    const QrFinder& p = finders[near[p1].second];
                    const QrFinder& q = finders[near[p2].second];
                    const double lo = std::min({a.module, p.module, q.module});
                    const double hi = std::max({a.module, p.module, q.module});
                    if (hi > 1.6 * lo) {
                        continue;
                    }
                    const ScanPoint u{p.x - a.x, p.y - a.y}, w{q.x - a.x, q.y - a.y};
                    const double lu = std::hypot(u.x, u.y), lw = std::hypot(w.x, w.y);
                    // the corner is opposite the longest side
                    if (std::hypot(p.x - q.x, p.y - q.y) < std::max(lu, lw)) {
                        continue;
                    }
                    if (lu < 7 * lo || lw < 7 * lo || std::max(lu, lw) > 1.8 * std::min(lu, lw)) {
                        continue;
                    }
                    const double cosine = scan_dot(u, w) / (lu * lw);
                    if (std::fabs(cosine) > 0.6) {
                        continue;
                    }
                    const double modules = (lu + lw) / 2 / ((a.module + p.module + q.module) / 3) + 7;
                    if (modules < 17 || modules > 190) {
                        continue;
                    }
                    Triple t;
                    if (scan_cross(u, w) > 0) {
                        t.tr = near[p1].second;
                        t.bl = near[p2].second;
                    } else {
                        t.tr = near[p2].second;
                        t.bl = near[p1].second;
                    }
                    t.score = std::fabs(cosine) + std::max(lu, lw) / std::min(lu, lw) - 1;
                    triples.push_back(t);
                }
            }
            std::stable_sort(triples.begin(), triples.end(), [](const Triple& x, const Triple& y) { return x.score < y.score; });
            for (const Triple& t : triples) {
                if (used[t.tr] || used[t.bl]) {
                    continue;
                }
                QrRead r;
                bool located = false, unsupported = false;
                bool ok = qr_attempt(b, a, finders[t.tr], finders[t.bl], *pass.budget, r, located, unsupported);
                if (!ok && !unsupported && !pass.budget->spent()) {
                    ok = qr_attempt(b, a, finders[t.bl], finders[t.tr], *pass.budget, r, located, unsupported);   // mirrored
                }
                if (!ok) {
                    status.damaged |= located && !unsupported;
                    status.unsupported |= unsupported;
                    if (pass.budget->spent()) {
                        return;
                    }
                    continue;
                }
                for (auto& c : r.found.corners) {
                    c = c * pass.scale;
                }
                used[i] = used[t.tr] = used[t.bl] = 1;
                if (!scan_seen(results, r.found.centre(), r.found.size(), *pass.budget)) {
                    results.push_back(std::move(r));
                    if (want && results.size() >= want) {
                        return;
                    }
                }
                break;
            }
        }
        for (size_t i = 0; i < n; ++i) {
            if (!used[i]) {
                alone.push_back(finders[i]);
            }
        }
    }
}
