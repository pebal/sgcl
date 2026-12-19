//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/aztec_decoder.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/codec/detail/aztec.h>
#include <src/codec/detail/aztec_decoder.h>
#include <src/codec/detail/gf_rs.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    bool aztec_cross(const ScanBits& b, int x, int y, int dx, int dy, int limit, int k, std::vector<uint32_t>& runs, double& offset) {
        if (!b.get(x, y) || k > 7) {
            return false;
        }
        // the runs either way, in arrays of the stack: called at every
        // candidate centre of every row (a checkerboard's every pixel)
        auto walk = [&](int sign, uint32_t* out) {
            int cx = x + sign * dx, cy = y + sign * dy;
            bool want = true;
            for (int t = 0; t <= k; ++t) {
                uint32_t n = 0;
                while (b.get(cx, cy) == want && n <= uint32_t(limit)) {
                    ++n;
                    cx += sign * dx;
                    cy += sign * dy;
                    if (cx < -1 || cy < -1 || cx > int(b.width) || cy > int(b.height)) {
                        break;
                    }
                }
                if (n > uint32_t(limit)) {
                    return false;
                }
                out[t] = n;
                want = !want;
            }
            return true;
        };
        uint32_t back[8], fore[8];
        if (!walk(-1, back) || !walk(1, fore)) {
            return false;
        }
        runs.clear();
        for (int t = k; t >= 1; --t) {
            runs.push_back(back[t]);
        }
        runs.push_back(back[0] + fore[0] + 1);
        for (int t = 1; t <= k; ++t) {
            runs.push_back(fore[t]);
        }
        offset = (double(fore[0]) - double(back[0])) / 2.0;
        return true;
    }

    std::vector<AztecCentre> aztec_centres(const ScanBits& b) {
        ScanCentres found(b.width, b.height, 1);
        std::vector<uint32_t> runs, v, h, d;
        for (uint32_t y = 0; y < b.height; ++y) {
            b.row_runs(y, runs);
            uint32_t start = 0;
            for (size_t i = 0; i < runs.size(); ++i) {
                // runs[i] dark centre with three runs either side
                if (i % 2 == 1 && i >= 3 && i + 3 < runs.size()) {
                    double m;
                    if (aztec_core(&runs[i - 3], m)) {
                        double cx = start + runs[i] / 2.0, off;
                        const int limit = int(m * 3) + 2;
                        if (aztec_cross(b, int(cx), int(y), 0, 1, limit, 3, v, off) && aztec_core(v.data(), m)) {
                            const double cy = y + 0.5 + off;
                            if (aztec_cross(b, int(cx), int(cy), 1, 0, limit, 3, h, off) && aztec_core(h.data(), m)) {
                                cx = std::floor(cx) + 0.5 + off;
                                double dm;
                                if (aztec_cross(b, int(cx), int(cy), 1, 1, limit, 3, d, off) && aztec_core(d.data(), dm)) {
                                    const double module = (h[0] + h[1] + h[2] + h[3] + h[4] + h[5] + h[6] + v[0] + v[1] + v[2] + v[3] + v[4] + v[5] + v[6]) / 14.0;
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

    bool aztec_ring_point(const ScanBits& b, double cx, double cy, double dx, double dy, int ring, double module, ScanPoint& out) {
        // the colours change at every ring: count changes outwards
        int changes = 0;
        bool last = true;
        double start = 0;
        const double step = 0.25;
        const double limit = (ring + 2) * module * 2.2;
        for (double t = 0; t < limit; t += step) {
            const bool d = b.get(int(std::floor(cx + dx * t)), int(std::floor(cy + dy * t)));
            if (d != last) {
                ++changes;
                last = d;
                if (changes == ring) {
                    start = t;   // the run of `ring` begins
                } else if (changes == ring + 1) {
                    const double mid = (start + t) / 2;
                    out = {cx + dx * mid, cy + dy * mid};
                    return true;
                }
            }
        }
        return false;
    }

    void aztec_marks(int r, AztecMark (&m)[12]) noexcept {
        const AztecMark marks[12] = {{-r, -r, true},    {-r + 1, -r, true}, {-r, -r + 1, true}, {r, -r, true},
                                     {r, -r + 1, true}, {r - 1, -r, false}, {r, r - 1, true},   {r, r, false},
                                     {r - 1, r, false}, {-r, r, false},     {-r + 1, r, false}, {-r, r - 1, false}};
        for (int i = 0; i < 12; ++i) {
            m[i] = marks[i];
        }
    }

    bool aztec_parse(const std::vector<uint8_t>& bits, ScanFound& found) {
        using namespace aztec;
        size_t at = 0;
        auto read = [&](int n, unsigned& v) {
            if (at + size_t(n) > bits.size()) {
                return false;
            }
            v = 0;
            for (int i = 0; i < n; ++i) {
                v = v << 1 | bits[at++];
            }
            return true;
        };
        // each mode's characters by code (empty: a code that is no
        // character), made once for the process
        struct Table {
            std::string at[5][32];

            Table() {
                for (int mode = Upper; mode <= Digit; ++mode) {
                    for (unsigned c = 0; c < 256; ++c) {
                        const int k = code(mode, c);
                        if (k >= 0 && at[mode][k].empty()) {
                            at[mode][k] = std::string(1, char(c));
                        }
                    }
                }
                at[Punct][2] = "\r\n";
                at[Punct][3] = ". ";
                at[Punct][4] = ", ";
                at[Punct][5] = ": ";
            }
        };
        static const Table tables;
        const auto& table = tables.at;
        int mode = Upper, shift = -1;
        int eci = -1;
        std::string run;
        bool first = true;
        auto flush = [&] {
            if (!run.empty()) {
                found.add(run, eci);
                run.clear();
            }
        };
        // structured append: ML UL at the start, an optional id between
        // spaces, then the position and the count as letters
        bool sa = false;
        {
            const size_t save = at;
            unsigned a, c;
            if (read(5, a) && a == 29 && read(5, c) && c == 29) {
                sa = true;
            } else {
                at = save;
            }
        }
        std::string header;
        while (true) {
            const int m = shift >= 0 ? shift : mode;
            const int n = bits_of(m);
            unsigned v;
            if (!read(n, v)) {
                break;
            }
            shift = -1;
            std::string ch;
            if (m == Digit) {
                if (v == 0) {
                    shift = Punct;
                } else if (v == 14) {
                    mode = Upper;
                } else if (v == 15) {
                    shift = Upper;
                } else {
                    ch = table[Digit][v];
                }
            } else if (m == Punct) {
                if (v == 0) {
                    // FLG(n): FNC1 or an ECI of n digits
                    unsigned k;
                    if (!read(3, k)) {
                        break;   // the padding's ones at the end
                    }
                    if (k == 0) {
                        if (first) {
                            found.gs1 = true;
                        } else {
                            run += '\x1D';
                        }
                    } else if (k == 7) {
                        return false;
                    } else {
                        int value = 0;
                        for (unsigned t = 0; t < k; ++t) {
                            unsigned dgt;
                            if (!read(4, dgt) || dgt < 2 || dgt > 11) {
                                return false;
                            }
                            value = value * 10 + int(dgt - 2);
                        }
                        flush();
                        eci = value;
                    }
                } else if (v == 31) {
                    mode = Upper;
                } else {
                    ch = table[Punct][v];
                }
            } else {
                // Upper, Lower, Mixed
                if (v == 0) {
                    shift = Punct;
                } else if (v == 31) {
                    // binary shift
                    // (a shift cut by the end is the padding's ones: the end)
                    unsigned len;
                    if (!read(5, len)) {
                        break;
                    }
                    if (len == 0) {
                        if (!read(11, len)) {
                            break;
                        }
                        len += 31;
                    }
                    if (at + size_t(len) * 8 > bits.size()) {
                        break;
                    }
                    for (unsigned t = 0; t < len; ++t) {
                        unsigned byte;
                        read(8, byte);
                        run += char(byte);
                    }
                    first = false;
                    continue;
                } else if (m == Upper && v >= 28) {
                    mode = v == 28 ? Lower : v == 29 ? Mixed : Digit;
                } else if (m == Lower && v >= 28) {
                    if (v == 28) {
                        shift = Upper;
                    } else {
                        mode = v == 29 ? Mixed : Digit;
                    }
                } else if (m == Mixed && v >= 28) {
                    mode = v == 28 ? Lower : v == 29 ? Upper : Punct;
                } else {
                    ch = table[m][v];
                }
            }
            if (!ch.empty()) {
                if (sa && header.size() < 64) {
                    header += ch;
                    // " id " then two letters, or the two letters alone
                    const bool spaced = header[0] == ' ';
                    const size_t close = spaced ? header.find(' ', 1) : 0;
                    if ((spaced && close != std::string::npos && header.size() == close + 3) || (!spaced && header.size() == 2)) {
                        const size_t p = spaced ? close + 1 : 0;
                        const char a = header[p], c = header[p + 1];
                        if (a < 'A' || a > 'Z' || c < 'A' || c > 'Z') {
                            return false;
                        }
                        found.has_part = true;
                        found.part_index = unsigned(a - 'A');
                        found.part_count = unsigned(c - 'A' + 1);
                        found.part_id = spaced ? header.substr(1, close - 1) : std::string();
                        sa = false;
                    }
                    continue;
                }
                run += ch;
                first = false;
            }
        }
        if (sa) {
            return false;
        }
        flush();
        return true;
    }

    bool aztec_attempt(const ScanBits& b, const AztecCentre& c, ScanBudget& budget, BarcodeRead& out, bool& located) {
        static constexpr int Diag[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        // the bullseye's core, once for both forms
        ScanPoint core{c.x, c.y};
        {
            // the centre found on rows is a module or two off when the
            // symbol is turned: the bullseye's dark core is where a point
            // is dark and a circle of a module round it light (the light
            // ring holds it whatever the turn); the mean of the places a
            // half module apart within 2.5 modules that are so
            if (!budget.spend(121 * 17)) {
                return false;
            }
            ScanPoint ring16[16];
            for (int k = 0; k < 16; ++k) {
                const double r = k * 3.14159265358979 / 8;
                ring16[k] = {c.module * std::cos(r), c.module * std::sin(r)};
            }
            double sx = 0, sy = 0;
            int n = 0, top = -1;
            for (int pass = 0; pass < 2; ++pass) {
                for (int dy = -5; dy <= 5; ++dy) {
                    for (int dx = -5; dx <= 5; ++dx) {
                        const ScanPoint p{c.x + dx * c.module / 2, c.y + dy * c.module / 2};
                        int score = b.get(int(std::floor(p.x)), int(std::floor(p.y))) ? 1 : -16;
                        for (const ScanPoint& o : ring16) {
                            score += !b.get(int(std::floor(p.x + o.x)), int(std::floor(p.y + o.y)));
                        }
                        if (pass == 0) {
                            top = std::max(top, score);
                        } else if (score == top) {
                            sx += p.x;
                            sy += p.y;
                            ++n;
                        }
                    }
                }
            }
            if (n) {
                core = ScanPoint{sx / n, sy / n};
            }
        }
        // a quick look then: from the core, 16 rays to the third ring out
        // (both forms have it); at least 12 of them reach it (a blur's or a
        // texture's dark spot has no rings round it)
        {
            if (!budget.spend(16 * 64)) {
                return false;
            }
            int reached = 0;
            for (int k = 0; k < 16; ++k) {
                const double r = k * 3.14159265358979 / 8;
                ScanPoint p;
                reached += aztec_ring_point(b, core.x, core.y, std::cos(r), std::sin(r), 3, c.module, p);
            }
            if (reached < 12) {
                return false;
            }
        }
        for (int compact = 1; compact >= 0; --compact) {
            // the ring's corners, the eight frames' marks, the mode message
            if (!budget.spend(512)) {
                return false;
            }
            // the corners of the light ring inside the outermost dark one:
            // the outermost's own run on a diagonal goes on into the
            // orientation marks at two corners (dark at the top left and the
            // top right), and its middle there lies half a module out; the
            // light ring has dark either side at every corner
            const int ring = compact ? 4 : 6;
            // the ring's corners: rays a degree apart round the centre (the
            // symbol turned any way) to the ring's middle; the furthest a
            // corner's direction, the sides lines fitted to the ring's points
            // within 25 degrees of each side's middle (the ring's own corners
            // are a module of antialiasing wide), the corners where they
            // meet; then again from the centre the corners give (where the
            // diagonals cross: the rows' centre found is a module off at a
            // slant)
            ScanPoint corner[4];
            bool ok = true;
            ScanPoint middle = core;
            for (int round = 0; round < 3 && ok; ++round) {
                // the first round coarse (a ray every 5 degrees) and the
                // orientation marks checked through it: a bullseye of no
                // symbol (a texture's, a blur's) is left at a fifth of the
                // cost of the fine rounds. Those take a ray for each half
                // pixel of the ring's length (a degree from a ring of 29
                // pixels' radius out, 5 degrees under 6: a rune of a pixel a
                // module)
                const double radius = (ring - 1) * c.module * 1.41;
                const int fine = std::clamp(int(360 / (4 * 3.14159265358979 * radius)), 1, 5);
                const int step = round == 0 ? 5 : fine, rays = 360 / step;
                if (!budget.spend(uint64_t(rays) * 64)) {
                    return false;
                }
                double reach[360];
                ScanPoint point[360];
                for (int a = 0; a < rays; ++a) {
                    const double r = a * step * 3.14159265358979 / 180;
                    reach[a] = aztec_ring_point(b, middle.x, middle.y, std::cos(r), std::sin(r), ring - 1, c.module, point[a])
                                   ? scan_distance(point[a], middle)
                                   : -1;
                }
                int first = 0;
                for (int a = 1; a < rays; ++a) {
                    if (reach[a] > reach[first]) {
                        first = a;
                    }
                }
                ok = reach[first] > 0;
                ScanLine sides[4];
                std::vector<ScanPoint> pts;
                for (int k = 0; k < 4 && ok; ++k) {
                    pts.clear();
                    for (int s = -25 / step; s <= 25 / step; ++s) {
                        const int a = ((first + (90 * k + 45) / step + s) % rays + rays) % rays;
                        if (reach[a] > 0) {
                            pts.push_back(point[a]);
                        }
                    }
                    ok = int(pts.size()) >= std::max(4, 8 / step) && scan_fit_line(pts, sides[k]);
                }
                for (int k = 0; k < 4 && ok; ++k) {
                    ok = scan_intersect(sides[(k + 3) % 4], sides[k], corner[k]);
                }
                if (ok && round == 0) {
                    // the orientation marks through the coarse corners: 8 of
                    // 12 in place in one of the eight frames
                    const double r = ring - 1;
                    const ScanPoint from[4] = {{-r, -r}, {r, -r}, {r, r}, {-r, r}};
                    const ScanTransform t0 = ScanTransform::quad_to_quad(from, corner);
                    AztecMark marks[12];
                    aztec_marks(ring + 1, marks);
                    int top = 0;
                    for (int mi = 0; mi < 2 && t0.valid(); ++mi) {
                        for (int k = 0; k < 4; ++k) {
                            int score = 0;
                            for (const auto& m : marks) {
                                const ScanPoint q = t0.apply(aztec_orient(m.x, m.y, k, mi));
                                score += b.get(int(std::floor(q.x)), int(std::floor(q.y))) == m.dark;
                            }
                            top = std::max(top, score);
                        }
                    }
                    ok = top >= 8;
                }
                if (ok) {
                    const ScanLine d0{corner[0], corner[2] - corner[0]}, d1{corner[1], corner[3] - corner[1]};
                    ScanPoint next;
                    if (!scan_intersect(d0, d1, next) || (round > 0 && scan_distance(next, middle) < 0.1)) {
                        break;
                    }
                    middle = next;
                }
            }
            if (!ok) {
                continue;
            }
            const double r = ring - 1;
            const ScanPoint from[4] = {{-r, -r}, {r, -r}, {r, r}, {-r, r}};
            ScanTransform t = ScanTransform::quad_to_quad(from, corner);
            if (!t.valid()) {
                continue;
            }
            auto sample = [&](const ScanTransform& map, double x, double y) {
                const ScanPoint p = map.apply(x, y);
                return b.get(int(std::floor(p.x)), int(std::floor(p.y)));
            };
            // the orientation: of the eight frames, the one whose marks match
            const int mr = ring + 1;
            AztecMark marks[12];
            aztec_marks(mr, marks);
            int best = -1, turn = 0;
            bool mirror = false;
            for (int mi = 0; mi < 2; ++mi) {
                for (int k = 0; k < 4; ++k) {
                    int score = 0;
                    for (const auto& m : marks) {
                        const ScanPoint p = aztec_orient(m.x, m.y, k, mi);
                        score += sample(t, p.x, p.y) == m.dark;
                    }
                    if (score > best) {
                        best = score;
                        turn = k;
                        mirror = mi;
                    }
                }
            }
            if (best < 10) {
                continue;
            }
            auto at = [&](const ScanTransform& map, double x, double y) {
                const ScanPoint p = aztec_orient(x, y, turn, mirror);
                return sample(map, p.x, p.y);
            };
            // the mode message
            const int per = compact ? 7 : 10;
            std::vector<uint8_t> mode(size_t(4 * per));
            for (int i = 0; i < per; ++i) {
                const int off = compact ? -3 + i : -5 + i + i / 5;
                mode[size_t(i)] = uint8_t(at(t, off, -mr));
                mode[size_t(i + per)] = uint8_t(at(t, mr, off));
                mode[size_t(3 * per - 1 - i)] = uint8_t(at(t, off, mr));
                mode[size_t(4 * per - 1 - i)] = uint8_t(at(t, -mr, off));
            }
            auto nibbles = [&](const std::vector<uint8_t>& bits, bool rune) {
                std::vector<unsigned> w(bits.size() / 4, 0);
                for (size_t i = 0; i < bits.size(); ++i) {
                    w[i / 4] = w[i / 4] << 1 | unsigned(bits[i] ^ uint8_t(rune && (i & 1) == 0));
                }
                return w;
            };
            static const std::vector<size_t> none;
            const size_t data_nibbles = compact ? 2 : 4, check_nibbles = compact ? 5 : 6;
            std::vector<unsigned> w = nibbles(mode, false);
            bool rune = false;
            if (rs_correct(gf_aztec(4), w, check_nibbles, 1, none, check_nibbles) < 0) {
                if (!compact) {
                    continue;
                }
                // a rune: its mode message exact and every orientation mark
                // in place (a rune is all the check a bullseye shape has: one
                // corrected would read in textures)
                w = nibbles(mode, true);
                if (best < 12 || rs_correct(gf_aztec(4), w, check_nibbles, 1, none, check_nibbles) != 0) {
                    continue;
                }
                rune = true;
            }
            located = true;
            if (rune) {
                const unsigned value = w[0] << 4 | w[1];
                out.symbol = aztec_rune(value);
                // a rune carries no bytes: its value is what it shows
                out.found = ScanFound();
                out.found.shown = std::to_string(value);
                out.found.has_shown = true;
                const double e = 5.5;
                const ScanPoint q[4] = {aztec_orient(-e, -e, turn, mirror), aztec_orient(e, -e, turn, mirror), aztec_orient(e, e, turn, mirror),
                                        aztec_orient(-e, e, turn, mirror)};
                for (int i = 0; i < 4; ++i) {
                    out.found.corners[i] = t.apply(q[i]);
                }
                out.symbol.data.clear();
                return true;
            }
            unsigned v = 0;
            for (size_t i = 0; i < data_nibbles; ++i) {
                v = v << 4 | w[i];
            }
            const int layers = compact ? int(v >> 6) + 1 : int(v >> 11) + 1;
            const size_t words = compact ? (v & 63) + 1 : (v & 0x7FF) + 1;
            const int side = aztec_side(layers, compact);
            const int centre = side / 2;
            // the full form: the map sharpened at the reference grid's
            // crossings, square by square outwards
            if (!compact) {
                const double module = c.module;
                for (int k = 16; k + 4 <= centre; k += 16) {
                    if (!budget.spend(4 * 169 * 18)) {
                        return false;
                    }
                    ScanPoint found[4];
                    bool all = true;
                    for (int i = 0; i < 4 && all; ++i) {
                        const double gx = Diag[i][0] * k, gy = Diag[i][1] * k;
                        // the crossing: line modules dark at even offsets along both lines
                        double best_score = -1;
                        int nearest = 0;
                        ScanPoint best_point;
                        const ScanPoint p0 = aztec_orient(gx, gy, turn, mirror);
                        const ScanPoint centre_img = t.apply(p0);
                        for (int dy = -6; dy <= 6; ++dy) {
                            for (int dx = -6; dx <= 6; ++dx) {
                                const ScanPoint shift{dx * module / 4, dy * module / 4};
                                int score = 0;
                                for (int d = -4; d <= 4; ++d) {
                                    const bool want = (d & 1) == 0;
                                    for (int axis = 0; axis < 2; ++axis) {
                                        const ScanPoint q = aztec_orient(gx + (axis ? 0 : d), gy + (axis ? d : 0), turn, mirror);
                                        const ScanPoint img = t.apply(q) + shift;
                                        score += b.get(int(std::floor(img.x)), int(std::floor(img.y))) == want;
                                    }
                                }
                                // of shifts that score alike, the nearest the prediction
                                const int away = dx * dx + dy * dy;
                                if (score > best_score || (score == best_score && away < nearest)) {
                                    best_score = score;
                                    nearest = away;
                                    best_point = centre_img + shift;
                                }
                            }
                        }
                        if (best_score < 14) {
                            all = false;
                        }
                        found[i] = best_point;
                    }
                    if (!all) {
                        break;
                    }
                    ScanPoint src[4];
                    for (int i = 0; i < 4; ++i) {
                        src[i] = aztec_orient(Diag[i][0] * k, Diag[i][1] * k, turn, mirror);
                    }
                    const ScanTransform sharper = ScanTransform::quad_to_quad(src, found);
                    if (!sharper.valid()) {
                        break;
                    }
                    t = sharper;
                }
            }
            // the layers' bits in the writer's order
            const std::vector<uint32_t> positions = aztec_bit_positions(layers, compact);
            const int size = aztec::word_size(layers);
            const size_t capacity = aztec::capacity_bits(layers, compact);
            const size_t total = capacity / size_t(size), skip = capacity % size_t(size);
            if (words >= total) {
                continue;
            }
            // the layers' samples, then Reed–Solomon's work at most
            if (!budget.spend(uint64_t(total) * size_t(size) + uint64_t(total) * (total - words))) {
                return false;
            }
            std::vector<unsigned> all(total, 0);
            for (size_t i = 0; i < total * size_t(size); ++i) {
                const uint32_t pos = positions[skip + i];
                const int x = int(pos >> 16) - centre, y = int(pos & 0xFFFF) - centre;
                all[i / size_t(size)] = all[i / size_t(size)] << 1 | unsigned(at(t, x, y));
            }
            if (rs_correct(gf_aztec(size), all, total - words, 1, none, total - words) < 0) {
                continue;
            }
            all.resize(words);
            // un-stuffed: a word of size - 1 equal bits then the other gives its first size - 1 only
            std::vector<uint8_t> bits;
            const unsigned top_ones = (1u << (size - 1)) - 1;
            for (unsigned word : all) {
                const unsigned top = word >> 1;
                if (word == 0 || word == (1u << size) - 1) {
                    bits.clear();
                    break;
                }
                const int n = (top == 0 || top == top_ones) ? size - 1 : size;
                for (int i = size - 1; i >= size - n; --i) {
                    bits.push_back(uint8_t((word >> i) & 1));
                }
            }
            if (bits.empty()) {
                continue;
            }
            ScanFound found;
            if (!aztec_parse(bits, found)) {
                continue;
            }
            out.symbol = aztec_symbol(all, layers, compact);
            out.found = std::move(found);
            const double e = centre + 0.5;
            const ScanPoint q[4] = {aztec_orient(-e, -e, turn, mirror), aztec_orient(e, -e, turn, mirror), aztec_orient(e, e, turn, mirror),
                                    aztec_orient(-e, e, turn, mirror)};
            for (int i = 0; i < 4; ++i) {
                out.found.corners[i] = t.apply(q[i]);
            }
            return true;
        }
        return false;
    }

    void aztec_scan(const ScanPass& pass, size_t want, std::vector<BarcodeRead>& results, ScanStatus& status) {
        const ScanBits& b = *pass.bits;
        std::vector<AztecCentre> centres = aztec_centres(b);
        const ScanPoint image_centre{b.width / 2.0, b.height / 2.0};
        std::stable_sort(centres.begin(), centres.end(), [&](const AztecCentre& x, const AztecCentre& y) {
            return scan_distance({x.x, x.y}, image_centre) < scan_distance({y.x, y.y}, image_centre);
        });
        for (const auto& c : centres) {
            BarcodeRead r;
            bool located = false;
            if (!aztec_attempt(b, c, *pass.budget, r, located)) {
                status.damaged |= located;
                if (pass.budget->spent()) {
                    return;
                }
                continue;
            }
            for (auto& p : r.found.corners) {
                p = p * pass.scale;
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
