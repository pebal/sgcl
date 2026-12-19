//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/quantize.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/codec/pixels.h>
#include <src/codec/detail/quantize.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>

namespace sgcl::inline v1::codec::detail {
    void shown_row(const uint8_t* src, pixel_format f, uint32_t* out, size_t n, uint8_t* scratch) noexcept {
        if (f == pixel_format::rgb8) {
            for (size_t x = 0; x < n; ++x) {
                out[x] = 0xFF000000u | uint32_t(src[3 * x + 2]) << 16 | uint32_t(src[3 * x + 1]) << 8 | src[3 * x];
            }
            return;
        }
        const uint8_t* rgba = src;
        if (f != pixel_format::rgba8) {
            converter(f, pixel_format::rgba8)(reinterpret_cast<const std::byte*>(src), reinterpret_cast<std::byte*>(scratch), n);
            rgba = scratch;
        }
        for (size_t x = 0; x < n; ++x) {
            out[x] = shown(rgba[4 * x], rgba[4 * x + 1], rgba[4 * x + 2], rgba[4 * x + 3]);
        }
    }

    void Quantizer::map_row(const uint32_t* in, uint8_t* out) noexcept {
        const uint32_t w = _width;
        const uint8_t clear = uint8_t(_p.size);
        switch (_mode) {
            case Mode::exact:
                break;
            case Mode::nearest: {
                for (uint32_t x = 0; x < w; ++x) {
                    const uint32_t v = in[x];
                    out[x] = v ? _nearest(uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16)) : clear;
                }
                break;
            }
            case Mode::dither:
                _dither_row(in, out);
                break;
        }
    }

    unsigned Quantizer::_cut(bool transparent, Box (&boxes)[256]) noexcept {
        _p.transparent = transparent;
        const unsigned limit = _colors - (_p.transparent ? 1u : 0u);
        unsigned n = 0;
        Box all{{0, 0, 0}, {31, 31, 31}, 0};
        if (_shrink(all)) {
            boxes[n++] = all;
        }
        const unsigned by_count = std::max(1u, limit * 3 / 4);
        while (n > 0 && n < limit) {
            // the box to split: the most pixels, then the most pixels
            // times volume; boxes of one cell never
            int pick = -1;
            uint64_t best = 0;
            for (unsigned i = 0; i < n; ++i) {
                if (boxes[i].single()) {
                    continue;
                }
                const uint64_t score = n < by_count ? boxes[i].count : boxes[i].count * boxes[i].volume();
                if (pick < 0 || score > best) {
                    pick = int(i);
                    best = score;
                }
            }
            if (pick < 0) {
                break;
            }
            Box c;
            if (_split(boxes[pick], c)) {
                boxes[n++] = c;
            }
        }
        return n;
    }

    // whether a cell lies in a box
    static bool in_box(uint32_t cell, const uint8_t (&lo)[3], const uint8_t (&hi)[3]) noexcept {
        const unsigned r = cell >> 10, g = cell >> 5 & 31, b = cell & 31;
        return r >= lo[0] && r <= hi[0] && g >= lo[1] && g <= hi[1] && b >= lo[2] && b <= hi[2];
    }

    void Quantizer::_average_sparse(const Box* boxes, unsigned n) noexcept {
        for (unsigned i = 0; i < n; ++i) {
            const Box& b = boxes[i];
            uint64_t total[3] = {0, 0, 0};
            for (const Occupied& o : _occupied) {
                if (in_box(o.cell, b.lo, b.hi)) {
                    for (unsigned ch = 0; ch < 3; ++ch) {
                        total[ch] += o.sum[ch];
                    }
                }
            }
            for (unsigned ch = 0; ch < 3; ++ch) {
                _p.rgb[i][ch] = uint8_t((total[ch] + b.count / 2) / b.count);
            }
        }
        _p.size = n;
    }

    bool Quantizer::_shrink(Box& b) const noexcept {
        uint8_t lo[3] = {31, 31, 31}, hi[3] = {0, 0, 0};
        uint64_t count = 0;
        if (_sparse) {
            // the cells met, the same counts as the grid's cells
            for (const Occupied& o : _occupied) {
                if (in_box(o.cell, b.lo, b.hi)) {
                    const uint8_t at[3] = {uint8_t(o.cell >> 10), uint8_t(o.cell >> 5 & 31), uint8_t(o.cell & 31)};
                    count += o.count;
                    for (unsigned k = 0; k < 3; ++k) {
                        lo[k] = std::min(lo[k], at[k]);
                        hi[k] = std::max(hi[k], at[k]);
                    }
                }
            }
            if (count == 0) {
                return false;
            }
            std::memcpy(b.lo, lo, 3);
            std::memcpy(b.hi, hi, 3);
            b.count = count;
            return true;
        }
        for (unsigned r = b.lo[0]; r <= b.hi[0]; ++r) {
            for (unsigned g = b.lo[1]; g <= b.hi[1]; ++g) {
                const uint32_t* c = _hist.get() + _cell(r, g, 0);
                for (unsigned bl = b.lo[2]; bl <= b.hi[2]; ++bl) {
                    if (const uint32_t n = c[bl]) {
                        count += n;
                        lo[0] = std::min<uint8_t>(lo[0], uint8_t(r));
                        hi[0] = std::max<uint8_t>(hi[0], uint8_t(r));
                        lo[1] = std::min<uint8_t>(lo[1], uint8_t(g));
                        hi[1] = std::max<uint8_t>(hi[1], uint8_t(g));
                        lo[2] = std::min<uint8_t>(lo[2], uint8_t(bl));
                        hi[2] = std::max<uint8_t>(hi[2], uint8_t(bl));
                    }
                }
            }
        }
        if (count == 0) {
            return false;
        }
        std::memcpy(b.lo, lo, 3);
        std::memcpy(b.hi, hi, 3);
        b.count = count;
        return true;
    }

    bool Quantizer::_split(Box& b, Box& c) const noexcept {
        if (b.single()) {
            return false;
        }
        unsigned axis = 0;
        for (unsigned a = 1; a < 3; ++a) {
            if (b.hi[a] - b.lo[a] > b.hi[axis] - b.lo[axis]) {
                axis = a;
            }
        }
        // the pixels of each plane across the axis
        uint64_t plane[32] = {};
        if (_sparse) {
            for (const Occupied& o : _occupied) {
                if (in_box(o.cell, b.lo, b.hi)) {
                    plane[axis == 0 ? o.cell >> 10 : axis == 1 ? o.cell >> 5 & 31 : o.cell & 31] += o.count;
                }
            }
        }
        for (unsigned r = b.lo[0]; r <= b.hi[0] && !_sparse; ++r) {
            for (unsigned g = b.lo[1]; g <= b.hi[1]; ++g) {
                const uint32_t* cells = _hist.get() + _cell(r, g, 0);
                for (unsigned bl = b.lo[2]; bl <= b.hi[2]; ++bl) {
                    const unsigned at = axis == 0 ? r : axis == 1 ? g : bl;
                    plane[at] += cells[bl];
                }
            }
        }
        // the last plane of the lower half: where half the pixels are
        // reached, short of the last plane so that both halves hold some
        uint64_t sum = 0;
        unsigned cut = b.lo[axis];
        for (unsigned at = b.lo[axis]; at < b.hi[axis]; ++at) {
            sum += plane[at];
            cut = at;
            if (2 * sum >= b.count) {
                break;
            }
        }
        c = b;
        b.hi[axis] = uint8_t(cut);
        c.lo[axis] = uint8_t(cut + 1);
        const bool lower = _shrink(b);
        const bool upper = _shrink(c);
        if (!lower) {
            b = c;
            return false;
        }
        return upper;
    }

    uint8_t Quantizer::_search(uint8_t r, uint8_t g, uint8_t b) noexcept {
        const uint32_t cell = _cell(r >> 3, g >> 3, b >> 3);
        uint32_t& slot = _cells.at(cell);
        if (slot == Unmet) [[unlikely]] {
            slot = _candidates(cell);   // _candidates leaves _cells as it is
        }
        const uint32_t at = slot;
        const Candidate* c = _pool.get() + (at >> 9);
        const unsigned n = at & 511;
        uint32_t best = UINT32_MAX;
        uint8_t pick = c[0].index;
        for (unsigned i = 0; i < n && c[i].near <= best; ++i) {
            const uint8_t* e = _p.rgb[c[i].index];
            const int dr = int(r) - e[0], dg = int(g) - e[1], db = int(b) - e[2];
            const uint32_t d = uint32_t(dr * dr + dg * dg + db * db);
            if (d < best || (d == best && c[i].index < pick)) {
                best = d;
                pick = c[i].index;
            }
        }
        return pick;
    }

    uint32_t Quantizer::_candidates(uint32_t cell) noexcept {
        const int lo[3] = {int(cell >> 10) << 3, int(cell >> 5 & 31) << 3, int(cell & 31) << 3};
        uint32_t near[256];
        uint32_t bound = UINT32_MAX;
        for (unsigned i = 0; i < _p.size; ++i) {
            uint32_t dn = 0, df = 0;
            for (unsigned ch = 0; ch < 3; ++ch) {
                const int v = _p.rgb[i][ch];
                const int a = lo[ch], b = lo[ch] + 7;
                const int dl = v < a ? a - v : v > b ? v - b : 0;
                const int dh = std::max(v - a, b - v);
                dn += uint32_t(dl * dl);
                df += uint32_t(dh * dh);
            }
            near[i] = dn;
            bound = std::min(bound, df);
        }
        if (_used + 256 > _room) {
            // a new block: the cells met before keep theirs
            _room = std::max<size_t>(_room * 2, 16384);
            std::unique_ptr<Candidate[]> grown(new Candidate[_room]);
            std::copy_n(_pool.get(), _used, grown.get());
            _pool = std::move(grown);
        }
        const size_t start = _used;
        Candidate* c = _pool.get();
        for (unsigned i = 0; i < _p.size; ++i) {
            if (near[i] <= bound) {
                // in the order of the least distance (insertion: a few
                // dozen at most)
                size_t k = _used++;
                while (k > start && c[k - 1].near > near[i]) {
                    c[k] = c[k - 1];
                    --k;
                }
                c[k] = Candidate{near[i], uint8_t(i)};
            }
        }
        return uint32_t(start << 9 | (_used - start));
    }

    void Quantizer::_dither_row(const uint32_t* in, uint8_t* out) noexcept {
        const uint32_t w = _width;
        const uint8_t clear = uint8_t(_p.size);
        const int16_t* cur = _cur;
        int16_t* next = _next;
        int right[3] = {0, 0, 0};    // 7/16 of the error before, in sixteenths
        int p1[3] = {0, 0, 0};       // the error of the pixel before
        int p2[3] = {0, 0, 0};       // and of the one before it
        for (uint32_t x = 0; x < w; ++x) {
            const uint32_t v = in[x];
            const int16_t* e = cur + 3 * (size_t(x) + 1);
            int d[3] = {0, 0, 0};
            if (v != 0) {
                const int r = _clamp(int(v & 0xFF) + ((e[0] + right[0] + 8) >> 4));
                const int g = _clamp(int(v >> 8 & 0xFF) + ((e[1] + right[1] + 8) >> 4));
                const int b = _clamp(int(v >> 16 & 0xFF) + ((e[2] + right[2] + 8) >> 4));
                const uint8_t i = _nearest_cell(uint8_t(r), uint8_t(g), uint8_t(b));
                out[x] = i;
                d[0] = r - _p.rgb[i][0];
                d[1] = g - _p.rgb[i][1];
                d[2] = b - _p.rgb[i][2];
            } else {
                out[x] = clear;
            }
            // below left of this pixel: 1/16 of the one two before, 5/16
            // of the one before, 3/16 of this one
            int16_t* n = next + 3 * size_t(x);
            for (unsigned c = 0; c < 3; ++c) {
                n[c] = int16_t(p2[c] + 5 * p1[c] + 3 * d[c]);
                right[c] = 7 * d[c];
                p2[c] = p1[c];
                p1[c] = d[c];
            }
        }
        // below the last pixel and below right of it
        int16_t* n = next + 3 * size_t(w);
        for (unsigned c = 0; c < 3; ++c) {
            n[c] = int16_t(p2[c] + 5 * p1[c]);
            n[3 + c] = int16_t(p1[c]);
        }
        std::swap(_cur, _next);
    }
}
