//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/datamatrix_decoder.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/codec/detail/datamatrix.h>
#include <src/codec/detail/datamatrix_decoder.h>
#include <src/codec/detail/gf_rs.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    std::vector<std::vector<ScanExtent>> scan_components(const ScanBits& b, uint32_t min_side, ScanBudget& budget) {
        struct Segment {
            uint32_t x0, x1, y;   // a dark run; its label is its index
        };
        std::vector<Segment> segs;
        std::vector<uint32_t> parent;
        auto find = [&](uint32_t a) {
            while (parent[a] != a) {
                parent[a] = parent[parent[a]];
                a = parent[a];
            }
            return a;
        };
        std::vector<uint32_t> runs;
        // the dark runs counted first (a row's runs cost a few instructions
        // a word of the matrix), so that the runs and their labels take
        // exactly what they need: half again for a vector grown by doubling
        // (an image of single-pixel runs has one for every other pixel)
        size_t count = 0;
        for (uint32_t y = 0; y < b.height; ++y) {
            b.row_runs(y, runs);
            count += runs.size() / 2;
        }
        segs.reserve(count);
        parent.reserve(count);
        size_t prev_begin = 0, prev_end = 0;
        for (uint32_t y = 0; y < b.height; ++y) {
            b.row_runs(y, runs);
            const size_t begin = segs.size();
            uint32_t x = 0;
            for (size_t i = 0; i < runs.size(); ++i) {
                if (i % 2 == 1 && runs[i]) {
                    segs.push_back({x, x + runs[i] - 1, y});
                    parent.push_back(uint32_t(parent.size()));
                }
                x += runs[i];
            }
            // join with the overlapping (or diagonally touching) runs of the row above
            size_t j = prev_begin;
            for (size_t k = begin; k < segs.size(); ++k) {
                while (j < prev_end && segs[j].x1 + 1 < segs[k].x0) {
                    ++j;
                }
                for (size_t t = j; t < prev_end && segs[t].x0 <= segs[k].x1 + 1; ++t) {
                    const uint32_t ra = find(uint32_t(k)), rb = find(uint32_t(t));
                    if (ra != rb) {
                        parent[std::max(ra, rb)] = std::min(ra, rb);
                    }
                }
            }
            prev_begin = begin;
            prev_end = segs.size();
        }
        // the roots' boxes (16 bytes a component); parent[] becomes each
        // run's root
        struct Box {
            uint32_t x0 = UINT32_MAX, x1 = 0, y0 = UINT32_MAX, y1 = 0;
        };
        std::vector<uint32_t> box_of(segs.size(), UINT32_MAX);
        std::vector<Box> boxes;
        for (uint32_t k = 0; k < segs.size(); ++k) {
            const uint32_t r = find(k);
            parent[k] = r;
            if (box_of[r] == UINT32_MAX) {
                box_of[r] = uint32_t(boxes.size());
                boxes.emplace_back();
            }
            Box& bx = boxes[box_of[r]];
            bx.x0 = std::min(bx.x0, segs[k].x0);
            bx.x1 = std::max(bx.x1, segs[k].x1);
            bx.y0 = std::min(bx.y0, segs[k].y);
            bx.y1 = std::max(bx.y1, segs[k].y);
        }
        // the components large enough: their points gathered row by row
        // (the runs come in rows: a component's extent on a row is written
        // when its next row starts)
        struct Gather {
            uint32_t row = UINT32_MAX, lo = 0, hi = 0;
        };
        // the large components (both sides min_side at least). A symbol's
        // dark modules are not one component (its clock tracks alternate,
        // its data falls apart), but its solid L spans the whole symbol:
        // every component inside the box of a large one is gathered with it,
        // each large box's group its hull. Which large boxes hold a component
        // is asked of a grid of cells of 16 pixels, each listing the
        // smallest large boxes over it (Keep at most, the smallest first: a
        // symbol's own box is the smallest round its modules): a component
        // is in the groups of those of its top-left cell that hold it whole.
        // The cells a box covers are charged to the budget
        std::vector<uint32_t> large;
        for (uint32_t i = 0; i < boxes.size(); ++i) {
            if (boxes[i].x1 - boxes[i].x0 + 1 >= min_side && boxes[i].y1 - boxes[i].y0 + 1 >= min_side) {
                large.push_back(i);
            }
        }
        auto area = [&](uint32_t i) { return uint64_t(boxes[i].x1 - boxes[i].x0 + 1) * (boxes[i].y1 - boxes[i].y0 + 1); };
        std::stable_sort(large.begin(), large.end(), [&](uint32_t a, uint32_t c) { return area(a) < area(c); });
        constexpr uint32_t Cell = 16;
        constexpr uint32_t Keep = 8;
        const uint32_t cols = b.width / Cell + 1, rows = b.height / Cell + 1;
        std::vector<uint32_t> cell_boxes(size_t(cols) * rows * Keep);   // large indices + 1, 0 none
        std::vector<uint8_t> cell_count(size_t(cols) * rows, 0);
        for (uint32_t g = 0; g < large.size(); ++g) {
            const Box& o = boxes[large[g]];
            const uint32_t cx0 = o.x0 / Cell, cx1 = o.x1 / Cell, cy0 = o.y0 / Cell, cy1 = o.y1 / Cell;
            if (!budget.spend(uint64_t(cx1 - cx0 + 1) * (cy1 - cy0 + 1))) {
                large.resize(g);
                break;
            }
            for (uint32_t cy = cy0; cy <= cy1; ++cy) {
                for (uint32_t cx = cx0; cx <= cx1; ++cx) {
                    const size_t c = size_t(cy) * cols + cx;
                    if (cell_count[c] < Keep) {
                        cell_boxes[c * Keep + cell_count[c]++] = g + 1;
                    }
                }
            }
        }
        // each component's groups (Keep at most), as offsets into one list
        std::vector<uint32_t> group_begin(boxes.size() + 1, 0), group_list;
        for (uint32_t i = 0; i < boxes.size(); ++i) {
            group_begin[i] = uint32_t(group_list.size());
            const Box& c = boxes[i];
            const size_t cell = size_t(c.y0 / Cell) * cols + c.x0 / Cell;
            for (uint32_t n = 0; n < cell_count[cell]; ++n) {
                const uint32_t g = cell_boxes[cell * Keep + n] - 1;
                const Box& o = boxes[large[g]];
                if (c.x0 + 1 >= o.x0 && c.x1 <= o.x1 + 1 && c.y0 + 1 >= o.y0 && c.y1 <= o.y1 + 1) {
                    group_list.push_back(g);
                }
            }
        }
        group_begin[boxes.size()] = uint32_t(group_list.size());
        std::vector<Gather> gathers(large.size());
        std::vector<std::vector<ScanExtent>> out(large.size());
        auto flush = [&](size_t g) {
            const Gather& x = gathers[g];
            if (x.row != UINT32_MAX) {
                out[g].push_back({x.row, x.lo, x.hi});
            }
        };
        for (uint32_t k = 0; k < segs.size(); ++k) {
            const uint32_t bx = box_of[parent[k]];
            for (uint32_t n = group_begin[bx]; n < group_begin[bx + 1]; ++n) {
                const size_t g = group_list[n];
                Gather& x = gathers[g];
                if (x.row != segs[k].y) {
                    flush(g);
                    x.row = segs[k].y;
                    x.lo = segs[k].x0;
                    x.hi = segs[k].x1;
                } else {
                    x.lo = std::min(x.lo, segs[k].x0);
                    x.hi = std::max(x.hi, segs[k].x1);
                }
            }
        }
        for (size_t g = 0; g < gathers.size(); ++g) {
            flush(g);
        }
        return out;
    }

    std::vector<ScanPoint> scan_hull(std::vector<ScanPoint> p) {
        if (p.size() < 3) {
            return p;
        }
        std::sort(p.begin(), p.end(), [](const ScanPoint& a, const ScanPoint& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
        std::vector<ScanPoint> h(2 * p.size());
        size_t k = 0;
        for (size_t i = 0; i < p.size(); ++i) {
            while (k >= 2 && scan_cross(h[k - 1] - h[k - 2], p[i] - h[k - 2]) <= 0) {
                --k;
            }
            h[k++] = p[i];
        }
        for (size_t i = p.size() - 1, t = k + 1; i-- > 0;) {
            while (k >= t && scan_cross(h[k - 1] - h[k - 2], p[i] - h[k - 2]) <= 0) {
                --k;
            }
            h[k++] = p[i];
        }
        h.resize(k > 1 ? k - 1 : k);
        return h;
    }

    bool scan_quad(std::vector<ScanPoint> h, ScanPoint (&q)[4]) {
        if (h.size() < 4) {
            return false;
        }
        while (h.size() > 4) {
            size_t best = 0;
            double area = 1e300;
            for (size_t i = 0; i < h.size(); ++i) {
                const ScanPoint& a = h[(i + h.size() - 1) % h.size()];
                const ScanPoint& c = h[(i + 1) % h.size()];
                const double t = std::fabs(scan_cross(h[i] - a, c - a));
                if (t < area) {
                    area = t;
                    best = i;
                }
            }
            h.erase(h.begin() + ptrdiff_t(best));
        }
        for (int i = 0; i < 4; ++i) {
            q[i] = h[size_t(i)];
        }
        return true;
    }

    int datamatrix_fixed(const DataMatrixSize& z, unsigned x, unsigned y) noexcept {
        const unsigned rh = z.region_rows + 2u, rw = z.region_cols + 2u;
        const unsigned ry = y % rh, rx = x % rw;
        if (rx == 0 || ry == rh - 1) {
            return 1;
        }
        if (ry == 0) {
            return rx % 2 == 0;
        }
        if (rx == rw - 1) {
            return ry % 2 == 1;
        }
        return -1;
    }

    bool datamatrix_parse(const std::vector<unsigned>& cw, ScanFound& found) {
        std::string run;   // bytes of the current interpretation
        int eci = -1;
        bool upper = false;
        std::string trailer;
        auto flush = [&] {
            if (!run.empty()) {
                found.add(run, eci);
                run.clear();
            }
        };
        auto put = [&](unsigned c) {
            if (upper) {
                c += 128;
                upper = false;
            }
            run += char(c & 0xFF);
        };
        const size_t n = cw.size();
        size_t i = 0;
        bool first = true;
        auto c40 = [&](bool text) -> bool {
            // pairs of codewords, three values each; 254 unlatches
            int shift = 0;
            while (i < n) {
                if (cw[i] == 254) {
                    ++i;
                    return true;
                }
                if (i + 1 >= n) {
                    return true;   // a single codeword left: ASCII
                }
                const unsigned v = cw[i] * 256 + cw[i + 1] - 1;
                i += 2;
                const unsigned vals[3] = {v / 1600, (v / 40) % 40, v % 40};
                for (unsigned c : vals) {
                    switch (shift) {
                        case 0:
                            if (c < 3) {
                                shift = int(c) + 1;
                            } else if (c == 3) {
                                put(' ');
                            } else if (c < 14) {
                                put('0' + (c - 4));
                            } else if (c < 40) {
                                put((text ? 'a' : 'A') + (c - 14));
                            } else {
                                return false;
                            }
                            break;
                        case 1:
                            if (c > 31) {
                                return false;   // Shift 1: the 32 control characters alone
                            }
                            put(c);
                            shift = 0;
                            break;
                        case 2:
                            if (c < 15) {
                                put('!' + c);
                            } else if (c < 22) {
                                put(':' + (c - 15));
                            } else if (c < 27) {
                                put('[' + (c - 22));
                            } else if (c == 27) {
                                put(0x1D);   // FNC1 inside: GS
                            } else if (c == 30) {
                                upper = true;
                            } else {
                                return false;
                            }
                            shift = 0;
                            break;
                        default:
                            if (c == 0) {
                                put('`');
                            } else if (c < 27) {
                                put((text ? 'A' : 'a') + (c - 1));
                            } else if (c < 32) {
                                static constexpr unsigned char More[5] = {'{', '|', '}', '~', 127};
                                put(More[c - 27]);
                            } else {
                                return false;
                            }
                            shift = 0;
                            break;
                    }
                }
            }
            return true;
        };
        while (i < n) {
            const unsigned c = cw[i++];
            if (c == 0 || c > 255) {
                return false;
            }
            if (c <= 128) {
                put(c - 1);
            } else if (c == 129) {
                break;   // the first pad: the end of the data
            } else if (c <= 229) {
                const unsigned d = c - 130;
                put('0' + d / 10);
                put('0' + d % 10);
            } else if (c == 230) {
                if (!c40(false)) {
                    return false;
                }
            } else if (c == 239) {
                if (!c40(true)) {
                    return false;
                }
            } else if (c == 238) {
                // X12: CR * > space digits capitals
                while (i < n) {
                    if (cw[i] == 254) {
                        ++i;
                        break;
                    }
                    if (i + 1 >= n) {
                        break;
                    }
                    const unsigned v = cw[i] * 256 + cw[i + 1] - 1;
                    i += 2;
                    const unsigned vals[3] = {v / 1600, (v / 40) % 40, v % 40};
                    for (unsigned x : vals) {
                        if (x == 0) {
                            put('\r');
                        } else if (x == 1) {
                            put('*');
                        } else if (x == 2) {
                            put('>');
                        } else if (x == 3) {
                            put(' ');
                        } else if (x < 14) {
                            put('0' + (x - 4));
                        } else if (x < 40) {
                            put('A' + (x - 14));
                        } else {
                            return false;
                        }
                    }
                }
            } else if (c == 240) {
                // EDIFACT: three codewords, four 6-bit values; 31 unlatches
                bool done = false;
                while (i < n && !done) {
                    if (n - i < 3) {
                        break;   // one or two codewords left: ASCII, unlatched by the standard
                    }
                    uint32_t bits = 0;
                    const size_t k = std::min<size_t>(3, n - i);
                    for (size_t t = 0; t < 3; ++t) {
                        bits = bits << 8 | (t < k ? cw[i + t] : 0);
                    }
                    for (int t = 0; t < 4; ++t) {
                        const unsigned v = (bits >> (18 - 6 * t)) & 0x3F;
                        if (v == 0x1F) {
                            // the unlatch: ASCII from the next whole codeword
                            i += size_t(t * 6 + 6 + 7) / 8;
                            done = true;
                            break;
                        }
                        put((v & 0x20) ? v : v | 0x40);
                    }
                    if (!done) {
                        i += k;
                    }
                }
            } else if (c == 231) {
                // Base256: a length field and the bytes, the 255-state
                // randomization undone (positions from 1 in the data)
                auto unrandom = [&](size_t at) {
                    const int r = int((149 * (at + 1)) % 255) + 1;
                    int v = int(cw[at]) - r;
                    return unsigned(v < 0 ? v + 256 : v);
                };
                if (i >= n) {
                    return false;
                }
                const unsigned d1 = unrandom(i++);
                size_t len;
                if (d1 == 0) {
                    len = n - i;
                } else if (d1 <= 249) {
                    len = d1;
                } else {
                    if (i >= n) {
                        return false;
                    }
                    len = size_t(250) * (d1 - 249) + unrandom(i++);
                }
                if (len > n - i) {
                    return false;
                }
                flush();
                std::string bytes;
                for (size_t t = 0; t < len; ++t) {
                    bytes += char(unrandom(i++));
                }
                found.add(bytes, eci);
            } else if (c == 232) {
                if (first) {
                    found.gs1 = true;
                } else {
                    put(0x1D);
                }
            } else if (c == 233) {
                if (i + 3 > n) {
                    return false;
                }
                // the position in the high nibble, 17 less the count in the
                // low one (2..16 symbols: a low nibble of 0 is none of them)
                const uint32_t index = cw[i] >> 4, count = 17 - (cw[i] & 15);
                if (count < 2 || count > 16 || index >= count) {
                    return false;
                }
                found.has_part = true;
                found.part_index = index;
                found.part_count = count;
                found.part_id = std::to_string(cw[i + 1] * 256 + cw[i + 2]);
                i += 3;
                continue;   // FNC1 may still come first
            } else if (c == 234) {
                // reader programming: the data read as it is
            } else if (c == 235) {
                upper = true;
            } else if (c == 236 || c == 237) {
                if (!first) {
                    return false;
                }
                put('['), put(')'), put('>'), put(0x1E), put('0'), put(c == 236 ? '5' : '6'), put(0x1D);
                trailer = "\x1E\x04";
            } else if (c == 241) {
                if (i >= n) {
                    return false;
                }
                const unsigned c1 = cw[i++];
                int value;
                if (c1 <= 127) {
                    value = int(c1) - 1;
                } else if (c1 <= 191) {
                    if (i >= n) {
                        return false;
                    }
                    value = int((c1 - 128) * 254 + (cw[i++] - 1) + 127);
                } else {
                    if (i + 1 >= n) {
                        return false;
                    }
                    value = int((c1 - 192) * 64516 + (cw[i] - 1) * 254 + (cw[i + 1] - 1) + 16383);
                    i += 2;
                }
                flush();
                eci = value;
            } else {
                return false;   // 242..255: none of the standard's
            }
            first = false;
        }
        run += trailer;
        flush();
        return true;
    }

    bool datamatrix_codewords_of(const std::vector<uint8_t>& m, const DataMatrixSize& z, std::vector<unsigned>& data) {
        const int nrow = z.region_rows * z.regions_down, ncol = z.region_cols * z.regions_across;
        const DataMatrixPlacement place(nrow, ncol);
        const size_t total = size_t(z.data) + z.ecc;
        std::vector<unsigned> all(total, 0);
        const unsigned rh = z.region_rows + 2u, rw = z.region_cols + 2u;
        for (int r = 0; r < nrow; ++r) {
            for (int c = 0; c < ncol; ++c) {
                const uint32_t v = place.at(r, c);
                if (v == 0 || v == DataMatrixPlacement::Dark) {
                    continue;
                }
                const uint32_t chr = v >> 3, bit = v & 7;
                if (chr < 1 || chr > total) {
                    continue;
                }
                const unsigned y = unsigned(r / z.region_rows) * rh + unsigned(r % z.region_rows) + 1;
                const unsigned x = unsigned(c / z.region_cols) * rw + unsigned(c % z.region_cols) + 1;
                if (m[size_t(y) * z.cols + x]) {
                    all[chr - 1] |= 0x80u >> bit;
                }
            }
        }
        const size_t blocks = z.blocks, ecc_each = z.ecc / blocks;
        std::vector<unsigned> out(z.data);
        static const std::vector<size_t> none;
        for (size_t b = 0; b < blocks; ++b) {
            std::vector<unsigned> part;
            std::vector<size_t> at;
            for (size_t i = b; i < z.data; i += blocks) {
                part.push_back(all[i]);
                at.push_back(i);
            }
            for (size_t i = 0; i < ecc_each; ++i) {
                part.push_back(all[datamatrix_check_at(z, b, i)]);
            }
            if (rs_correct(gf_datamatrix(), part, ecc_each, 1, none, ecc_each) < 0) {
                return false;
            }
            for (size_t i = 0; i < at.size(); ++i) {
                out[at[i]] = part[i];
            }
        }
        data = std::move(out);
        return true;
    }

    void scan_segment(const ScanBits& b, ScanPoint p0, ScanPoint p1, double& dark, int& runs) {
        const double len = scan_distance(p0, p1);
        const int k = std::max(8, int(len * 2));
        int count = 0, last = -1;
        runs = 0;
        for (int i = 0; i < k; ++i) {
            const ScanPoint p = p0 + (p1 - p0) * ((i + 0.5) / k);
            const int d = b.get(int(std::floor(p.x)), int(std::floor(p.y)));
            count += d;
            if (d != last) {
                ++runs;
                last = d;
            }
        }
        dark = double(count) / k;
    }

    bool datamatrix_attempt(const ScanBits& b, const ScanPoint (&q)[4], ScanBudget& budget, BarcodeRead& out, bool& located) {
        const ScanPoint centre = (q[0] + q[1] + q[2] + q[3]) * 0.25;
        auto inset = [&](ScanPoint a, ScanPoint c, double d) {
            // the segment a–c moved d pixels toward the centre
            const ScanPoint dir = c - a;
            const double len = std::hypot(dir.x, dir.y);
            ScanPoint nrm{-dir.y / len, dir.x / len};
            const ScanPoint mid = (a + c) * 0.5;
            if (scan_dot(nrm, centre - mid) < 0) {
                nrm = nrm * -1;
            }
            return std::pair<ScanPoint, ScanPoint>(a + nrm * d, c + nrm * d);
        };
        double solid[4];
        for (int i = 0; i < 4; ++i) {
            const ScanPoint a = q[i], c = q[(i + 1) % 4];
            const auto [s0, s1] = inset(a, c, 1.0 + scan_distance(a, c) / 576);
            int runs;
            scan_segment(b, s0, s1, solid[i], runs);
        }
        for (int corner = 0; corner < 4; ++corner) {
            // side `corner` runs from q[corner] to q[corner + 1]; the one before ends at q[corner]
            const int before = (corner + 3) % 4;
            if (solid[corner] < 0.85 || solid[before] < 0.85) {
                continue;
            }
            // the fourth corner: the parallelogram's, not the hull's (the
            // symbol's corner module there is light, the hull's vertex a
            // module off it); the search below places it
            const ScanPoint bl = q[corner], a = q[(corner + 1) % 4], c = q[before], far = a + c - bl;
            for (int mirror = 0; mirror < 2; ++mirror) {
                // the bottom arm to the bottom right, the left arm to the top left
                ScanPoint br = a, tl = c;
                if ((scan_cross(a - bl, c - bl) < 0) == bool(mirror)) {
                    std::swap(br, tl);
                }
                // modules along the tracks, counted twice: the second time half a module in
                int cols = 0, rows = 0;
                double inner = 1.0;
                for (int pass = 0; pass < 2; ++pass) {
                    double d;
                    int top, right;
                    const auto [t0, t1] = inset(tl, far, inner);
                    scan_segment(b, t0, t1, d, top);
                    const auto [r0, r1] = inset(far, br, inner);
                    scan_segment(b, r0, r1, d, right);
                    cols = top;
                    rows = right;
                    if (cols < 2 || rows < 2) {
                        break;
                    }
                    inner = 0.5 * std::min(scan_distance(tl, far) / cols, scan_distance(far, br) / rows);
                }
                if (cols < 6 || rows < 6) {
                    continue;
                }
                // the sizes nearest the counts
                struct Candidate {
                    const DataMatrixSize* z;
                    int distance;
                };
                std::vector<Candidate> sizes;
                auto consider = [&](const DataMatrixSize& z) {
                    const int d = std::abs(int(z.cols) - cols) + std::abs(int(z.rows) - rows);
                    if (d <= 4) {
                        sizes.push_back({&z, d});
                    }
                };
                for (const auto& z : DataMatrixSizes) {
                    consider(z);
                }
                for (const auto& z : DataMatrixRectSizes) {
                    consider(z);
                }
                for (const auto& z : DataMatrixDmreSizes) {
                    consider(z);
                }
                std::stable_sort(sizes.begin(), sizes.end(), [](const Candidate& x, const Candidate& y) { return x.distance < y.distance; });
                if (sizes.size() > 4) {
                    sizes.resize(4);
                }
                for (const Candidate& cand : sizes) {
                    const DataMatrixSize& z = *cand.z;
                    const double w = z.cols, h = z.rows;
                    // the fourth corner's 169 places scored on the border, the
                    // modules sampled, Reed–Solomon's work at most
                    const uint64_t border = 2 * (uint64_t(z.rows) + z.cols);
                    if (!budget.spend(169 * border + uint64_t(z.rows) * z.cols * 5 + (uint64_t(z.data) + z.ecc) * (z.ecc / z.blocks))) {
                        return false;
                    }
                    const ScanPoint from[4] = {{0, 0}, {w, 0}, {w, h}, {0, h}};
                    const double module = std::min(scan_distance(tl, far) / w, scan_distance(far, br) / h);
                    // the fourth corner where the fixed patterns match best
                    auto score = [&](const ScanTransform& t) {
                        int ok = 0, all = 0;
                        for (unsigned y = 0; y < z.rows; ++y) {
                            for (unsigned x = 0; x < z.cols; ++x) {
                                const bool border = x == 0 || y == 0 || x + 1 == z.cols || y + 1 == z.rows;
                                const int f = border ? datamatrix_fixed(z, x, y) : -1;
                                if (f < 0) {
                                    continue;
                                }
                                const ScanPoint p = t.apply(x + 0.5, y + 0.5);
                                ok += b.get(int(std::floor(p.x)), int(std::floor(p.y))) == bool(f);
                                ++all;
                            }
                        }
                        return all ? double(ok) / all : 0.0;
                    };
                    ScanTransform best;
                    double best_score = -1;
                    int nearest = 0;
                    for (int dy = -6; dy <= 6; ++dy) {
                        for (int dx = -6; dx <= 6; ++dx) {
                            const ScanPoint tr = far + ScanPoint{dx * module / 4, dy * module / 4};
                            const ScanPoint to[4] = {tl, tr, br, bl};
                            const ScanTransform t = ScanTransform::quad_to_quad(from, to);
                            if (!t.valid()) {
                                continue;
                            }
                            // of places that score alike, the nearest the
                            // parallelogram's corner
                            const double sc = score(t);
                            const int away = dx * dx + dy * dy;
                            if (sc > best_score || (sc == best_score && away < nearest)) {
                                best_score = sc;
                                nearest = away;
                                best = t;
                            }
                        }
                    }
                    if (best_score < 0.8) {
                        continue;
                    }
                    // the modules
                    std::vector<uint8_t> m(size_t(z.cols) * z.rows);
                    const bool vote = module >= 3;
                    for (unsigned y = 0; y < z.rows; ++y) {
                        for (unsigned x = 0; x < z.cols; ++x) {
                            const ScanPoint p = best.apply(x + 0.5, y + 0.5);
                            int d = b.get(int(std::floor(p.x)), int(std::floor(p.y)));
                            if (vote) {
                                int s = d;
                                for (const auto& o : {ScanPoint{-0.25, -0.25}, ScanPoint{0.25, -0.25}, ScanPoint{-0.25, 0.25}, ScanPoint{0.25, 0.25}}) {
                                    const ScanPoint pp = best.apply(x + 0.5 + o.x, y + 0.5 + o.y);
                                    s += b.get(int(std::floor(pp.x)), int(std::floor(pp.y)));
                                }
                                d = s >= 3;
                            }
                            m[size_t(y) * z.cols + x] = uint8_t(d);
                        }
                    }
                    located = true;
                    std::vector<unsigned> data;
                    if (!datamatrix_codewords_of(m, z, data)) {
                        continue;
                    }
                    ScanFound found;
                    if (!datamatrix_parse(data, found)) {
                        continue;
                    }
                    out.symbol = datamatrix_symbol(datamatrix_codewords(data, z), z);
                    out.found = std::move(found);
                    out.found.corners[0] = best.apply(0, 0);
                    out.found.corners[1] = best.apply(w, 0);
                    out.found.corners[2] = best.apply(w, h);
                    out.found.corners[3] = best.apply(0, h);
                    return true;
                }
            }
        }
        return false;
    }

    void datamatrix_scan(const ScanPass& pass, size_t want, std::vector<BarcodeRead>& results, ScanStatus& status) {
        const ScanBits& b = *pass.bits;
        std::vector<std::vector<ScanExtent>> comps = scan_components(b, 10, *pass.budget);
        std::stable_sort(comps.begin(), comps.end(), [](const auto& x, const auto& y) { return x.size() > y.size(); });
        const ScanPoint image_centre{b.width / 2.0, b.height / 2.0};
        struct Shape {
            ScanPoint q[4];
            double distance;
        };
        std::vector<Shape> shapes;
        std::vector<ScanPoint> points;
        for (const auto& c : comps) {
            Shape s;
            // a group's rows as the corners of their extents, one group at
            // a time (held as extents, 12 bytes a row, till its turn)
            points.clear();
            for (const ScanExtent& e : c) {
                points.push_back({double(e.lo), double(e.row)});
                points.push_back({double(e.hi + 1), double(e.row)});
                points.push_back({double(e.lo), double(e.row + 1)});
                points.push_back({double(e.hi + 1), double(e.row + 1)});
            }
            std::vector<ScanPoint> hull = scan_hull(points);
            if (!pass.budget->spend(uint64_t(hull.size()) * hull.size() + points.size())) {
                return;
            }
            if (!scan_quad(std::move(hull), s.q)) {
                continue;
            }
            const double area = std::fabs(scan_cross(s.q[2] - s.q[0], s.q[3] - s.q[1])) / 2;
            if (area < 100) {
                continue;
            }
            s.distance = scan_distance((s.q[0] + s.q[1] + s.q[2] + s.q[3]) * 0.25, image_centre);
            shapes.push_back(s);
        }
        std::stable_sort(shapes.begin(), shapes.end(), [](const Shape& x, const Shape& y) { return x.distance < y.distance; });
        for (const Shape& s : shapes) {
            BarcodeRead r;
            bool located = false;
            if (!datamatrix_attempt(b, s.q, *pass.budget, r, located)) {
                status.damaged |= located;
                if (pass.budget->spent()) {
                    return;
                }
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
