//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/scan_image.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/image.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/slice.h>
#include <src/codec/detail/scan_image.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    ScanLuma scan_luma(const image& img) {
        ScanLuma l;
        l.width = img.width();
        l.height = img.height();
        l.pixels.resize(size_t(l.width) * l.height);
        pixel_format f = img.format();
        image converted = img;
        if (f != pixel_format::gray8 && f != pixel_format::gray_alpha8 && f != pixel_format::rgb8 && f != pixel_format::rgba8) {
            // the deeper and the float formats, and CMYK, through rgba8:
            // rare in what is read, the copy accepted
            converted = img.convert(pixel_format::rgba8);
            f = pixel_format::rgba8;
        }
        for (uint32_t y = 0; y < l.height; ++y) {
            const slice<const byte> row = std::as_const(converted).row(y);
            const auto* p = reinterpret_cast<const uint8_t*>(row.data());
            uint8_t* out = l.pixels.data() + size_t(y) * l.width;
            switch (f) {
                case pixel_format::gray8:
                    for (uint32_t x = 0; x < l.width; ++x) {
                        out[x] = p[x];
                    }
                    break;
                case pixel_format::gray_alpha8:
                    for (uint32_t x = 0; x < l.width; ++x) {
                        out[x] = scan_over_white(p[2 * x], p[2 * x + 1]);
                    }
                    break;
                case pixel_format::rgb8:
                    for (uint32_t x = 0; x < l.width; ++x) {
                        out[x] = scan_luma_of(p[3 * x], p[3 * x + 1], p[3 * x + 2]);
                    }
                    break;
                default:
                    for (uint32_t x = 0; x < l.width; ++x) {
                        out[x] = scan_over_white(scan_luma_of(p[4 * x], p[4 * x + 1], p[4 * x + 2]), p[4 * x + 3]);
                    }
                    break;
            }
        }
        return l;
    }

    ScanLuma scan_half(const ScanLuma& in) {
        ScanLuma l;
        l.width = std::max<uint32_t>(1, in.width / 2);
        l.height = std::max<uint32_t>(1, in.height / 2);
        l.pixels.resize(size_t(l.width) * l.height);
        for (uint32_t y = 0; y < l.height; ++y) {
            const uint32_t y0 = std::min(2 * y, in.height - 1), y1 = std::min(2 * y + 1, in.height - 1);
            for (uint32_t x = 0; x < l.width; ++x) {
                const uint32_t x0 = std::min(2 * x, in.width - 1), x1 = std::min(2 * x + 1, in.width - 1);
                l.pixels[size_t(y) * l.width + x] = uint8_t((unsigned(in.at(x0, y0)) + in.at(x1, y0) + in.at(x0, y1) + in.at(x1, y1) + 2) >> 2);
            }
        }
        return l;
    }

    void ScanBits::invert() noexcept {
        const uint64_t last = width % 64 ? (uint64_t(1) << (width % 64)) - 1 : ~uint64_t(0);
        for (uint32_t y = 0; y < height; ++y) {
            uint64_t* r = bits.data() + size_t(y) * words;
            for (uint32_t i = 0; i < words; ++i) {
                r[i] = ~r[i];
            }
            r[words - 1] &= last;
        }
    }

    void ScanBits::row_runs(uint32_t y, std::vector<uint32_t>& runs) const {
        runs.clear();
        const uint64_t* r = bits.data() + size_t(y) * words;
        uint32_t start = 0;
        uint64_t carry = 0;   // the bit before the word's first: light before the row
        for (uint32_t i = 0; i < words; ++i) {
            const uint64_t w = r[i];
            uint64_t t = w ^ (w << 1 | carry);
            carry = w >> 63;
            if (i == words - 1 && width % 64) {
                t &= (uint64_t(1) << (width % 64)) - 1;
            }
            while (t) {
                const uint32_t x = i * 64 + uint32_t(std::countr_zero(t));
                runs.push_back(x - start);
                start = x;
                t &= t - 1;
            }
        }
        runs.push_back(width - start);
    }

    void ScanBits::column_runs(uint32_t x, std::vector<uint32_t>& runs) const {
        runs.clear();
        bool dark = false;
        uint32_t start = 0;
        for (uint32_t y = 0; y < height; ++y) {
            const bool d = (bits[size_t(y) * words + (x >> 6)] >> (x & 63)) & 1;
            if (d != dark) {
                runs.push_back(y - start);
                start = y;
                dark = d;
            }
        }
        runs.push_back(height - start);
    }

    ScanBits scan_binarize_local(const ScanLuma& l) {
        constexpr uint32_t B = 8;
        const uint32_t bw = (l.width + B - 1) / B, bh = (l.height + B - 1) / B;
        std::vector<int> t(size_t(bw) * bh, -1);
        for (uint32_t by = 0; by < bh; ++by) {
            for (uint32_t bx = 0; bx < bw; ++bx) {
                // the block and a pixel round it: a block that lies inside one
                // module (modules of 8 pixels on the block grid) sees the edge
                // of its neighbour
                unsigned lo = 255, hi = 0, sum = 0, count = 0;
                const uint32_t ya = by * B > 0 ? by * B - 1 : 0, xa = bx * B > 0 ? bx * B - 1 : 0;
                const uint32_t y1 = std::min(l.height, (by + 1) * B + 1), x1 = std::min(l.width, (bx + 1) * B + 1);
                for (uint32_t y = ya; y < y1; ++y) {
                    const uint8_t* p = l.pixels.data() + size_t(y) * l.width;
                    for (uint32_t x = xa; x < x1; ++x) {
                        const unsigned v = p[x];
                        lo = std::min(lo, v);
                        hi = std::max(hi, v);
                        sum += v;
                    }
                    count += x1 - xa;
                }
                if (hi - lo >= 24) {
                    t[size_t(by) * bw + bx] = int((sum + count / 2) / count);
                }
            }
        }
        // flat blocks: the mean of their neighbours that have one, sweep after sweep
        std::vector<int> valid;
        for (int v : t) {
            if (v >= 0) {
                valid.push_back(v);
            }
        }
        if (valid.empty()) {
            return ScanBits(l.width, l.height);   // no contrast anywhere: all light
        }
        for (int sweep = 0; sweep < 16; ++sweep) {
            bool missing = false, changed = false;
            std::vector<int> next = t;
            for (uint32_t by = 0; by < bh; ++by) {
                for (uint32_t bx = 0; bx < bw; ++bx) {
                    if (t[size_t(by) * bw + bx] >= 0) {
                        continue;
                    }
                    int sum = 0, n = 0;
                    for (int dy = -1; dy <= 1; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            const int yy = int(by) + dy, xx = int(bx) + dx;
                            if (yy < 0 || xx < 0 || yy >= int(bh) || xx >= int(bw)) {
                                continue;
                            }
                            const int v = t[size_t(yy) * bw + size_t(xx)];
                            if (v >= 0) {
                                sum += v;
                                ++n;
                            }
                        }
                    }
                    if (n) {
                        next[size_t(by) * bw + bx] = (sum + n / 2) / n;
                        changed = true;
                    } else {
                        missing = true;
                    }
                }
            }
            t.swap(next);
            if (!missing || !changed) {
                break;
            }
        }
        std::nth_element(valid.begin(), valid.begin() + ptrdiff_t(valid.size() / 2), valid.end());
        const int median = valid[valid.size() / 2];
        for (int& v : t) {
            if (v < 0) {
                v = median;
            }
        }
        // the mean of the 5 × 5 blocks round each, by sums of the block grid
        std::vector<int> sums(size_t(bw + 1) * (bh + 1), 0);
        for (uint32_t by = 0; by < bh; ++by) {
            for (uint32_t bx = 0; bx < bw; ++bx) {
                sums[size_t(by + 1) * (bw + 1) + bx + 1] = t[size_t(by) * bw + bx] + sums[size_t(by) * (bw + 1) + bx + 1] +
                                                          sums[size_t(by + 1) * (bw + 1) + bx] - sums[size_t(by) * (bw + 1) + bx];
            }
        }
        ScanBits out(l.width, l.height);
        std::vector<uint8_t> rowt(l.width);
        for (uint32_t by = 0; by < bh; ++by) {
            const uint32_t ya = by >= 2 ? by - 2 : 0, yb = std::min(bh, by + 3);
            for (uint32_t bx = 0; bx < bw; ++bx) {
                const uint32_t xa = bx >= 2 ? bx - 2 : 0, xb = std::min(bw, bx + 3);
                const int s = sums[size_t(yb) * (bw + 1) + xb] - sums[size_t(ya) * (bw + 1) + xb] - sums[size_t(yb) * (bw + 1) + xa] +
                              sums[size_t(ya) * (bw + 1) + xa];
                const int n = int((yb - ya) * (xb - xa));
                const uint8_t thr = uint8_t((s + n / 2) / n);
                const uint32_t x1 = std::min(l.width, (bx + 1) * B);
                for (uint32_t x = bx * B; x < x1; ++x) {
                    rowt[x] = thr;
                }
            }
            const uint32_t y1 = std::min(l.height, (by + 1) * B);
            for (uint32_t y = by * B; y < y1; ++y) {
                const uint8_t* p = l.pixels.data() + size_t(y) * l.width;
                uint64_t* r = out.bits.data() + size_t(y) * out.words;
                for (uint32_t i = 0; i < out.words; ++i) {
                    const uint32_t x0 = i * 64, n = std::min<uint32_t>(64, l.width - x0);
                    uint64_t w = 0;
                    for (uint32_t k = 0; k < n; ++k) {
                        // dark below the threshold, without a branch
                        w |= uint64_t((unsigned(p[x0 + k]) - unsigned(rowt[x0 + k])) >> 31) << k;
                    }
                    r[i] = w;
                }
            }
        }
        return out;
    }

    ScanBits scan_binarize_global(const ScanLuma& l) {
        uint64_t hist[256] = {};
        for (uint8_t v : l.pixels) {
            ++hist[v];
        }
        const double total = double(l.pixels.size());
        double sum = 0;
        for (int i = 0; i < 256; ++i) {
            sum += double(i) * double(hist[i]);
        }
        double sum_b = 0, w_b = 0, best = -1;
        int level = 127;
        for (int i = 0; i < 256; ++i) {
            w_b += double(hist[i]);
            if (w_b == 0) {
                continue;
            }
            const double w_f = total - w_b;
            if (w_f == 0) {
                break;
            }
            sum_b += double(i) * double(hist[i]);
            const double m_b = sum_b / w_b, m_f = (sum - sum_b) / w_f;
            const double between = w_b * w_f * (m_b - m_f) * (m_b - m_f);
            if (between > best) {
                best = between;
                level = i;
            }
        }
        ScanBits out(l.width, l.height);
        for (uint32_t y = 0; y < l.height; ++y) {
            const uint8_t* p = l.pixels.data() + size_t(y) * l.width;
            uint64_t* r = out.bits.data() + size_t(y) * out.words;
            for (uint32_t i = 0; i < out.words; ++i) {
                const uint32_t x0 = i * 64, n = std::min<uint32_t>(64, l.width - x0);
                uint64_t w = 0;
                for (uint32_t k = 0; k < n; ++k) {
                    w |= uint64_t((unsigned(level) - unsigned(p[x0 + k])) >> 31 ^ 1u) << k;   // dark at the level and below
                }
                r[i] = w;
            }
        }
        return out;
    }

    int ScanSeen::_class_of(double size) noexcept {
        if (!(size >= 1)) {
            return Least;
        }
        const int k = std::bit_width(uint64_t(std::min(size, 2e9))) - 1;
        return std::clamp(k, Least, Classes - 1);
    }

    uint32_t ScanSeen::_cell(double v, int k, uint32_t n) noexcept {
        if (!(v > 0)) {
            return 0;   // NaN and the left of the image alike
        }
        const double c = std::floor(v / double(uint64_t(1) << k));
        return c >= double(n - 1) ? n - 1 : uint32_t(c);
    }

    void ScanSeen::add(double x, double y, double size) {
        const int k = _class_of(size);
        Grid& g = _grids[k];
        if (g.head.empty()) {
            g.cols = uint32_t((uint64_t(_width) >> k) + 1);
            g.rows = uint32_t((uint64_t(_height) >> k) + 1);
            g.head.assign(size_t(g.cols) * g.rows, 0);
        }
        const size_t cell = size_t(_cell(y, k, g.rows)) * g.cols + _cell(x, k, g.cols);
        _entries.push_back({x, y, size, g.head[cell]});
        g.head[cell] = uint32_t(_entries.size());
    }

    bool ScanSeen::near(double x, double y, double size, uint64_t& work) const {
        for (int k = Least; k < Classes; ++k) {
            const Grid& g = _grids[k];
            // a class whose sizes are all a quarter of this one or less
            if (g.head.empty() || 4 * double(uint64_t(2) << k) <= size) {
                continue;
            }
            const double r = 0.5 * std::max(size, double(uint64_t(2) << k));
            const uint32_t x0 = _cell(x - r, k, g.cols), x1 = _cell(x + r, k, g.cols);
            const uint32_t y0 = _cell(y - r, k, g.rows), y1 = _cell(y + r, k, g.rows);
            for (uint32_t cy = y0; cy <= y1; ++cy) {
                for (uint32_t cx = x0; cx <= x1; ++cx) {
                    ++work;
                    for (uint32_t i = g.head[size_t(cy) * g.cols + cx]; i; i = _entries[i - 1].next) {
                        const Entry& e = _entries[i - 1];
                        ++work;
                        if (4 * e.size > size && std::hypot(e.x - x, e.y - y) < 0.5 * std::max(size, e.size)) {
                            return true;
                        }
                    }
                }
            }
        }
        return false;
    }
}

