//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/codec/pixels.h>
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <bit>
#include <memory>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    // Color quantization for the formats of a palette (GIF; later others):
    // rows of "shown" pixels, each a word 0xFFBBGGRR for an opaque color
    // and 0 for a pixel the palette leaves transparent, reduced to at most
    // `colors` palette entries (the transparent one among them when a
    // pixel needs it) and mapped to indices.
    //
    // An image of no more colors than the palette holds is written as it
    // is: its colors in the order they first come, found through a small
    // hash table in one pass that keeps every pixel's index (a byte a
    // pixel). Any other goes through median cut (Heckbert 1982): a
    // histogram of 5 bits a channel, the box of the most pixels split at
    // its median along its longest side for the first three quarters of
    // the palette, then the box of the most pixels times its volume (the
    // order of Leptonica's modified median cut, which keeps the large
    // smooth areas and then the spread-out colors), each box shrunk to the
    // cells it holds after a split; an entry is the mean of the colors of
    // its box. A pixel maps to the entry nearest to it (squared RGB
    // distance), searched among the few entries that can be nearest in its
    // cell of 5 bits a channel and kept per color met. With dithering,
    // Floyd–Steinberg from left to right, the errors in sixteenths, a
    // transparent pixel taking and passing none; each color with its error
    // goes to the entry nearest to the center of its cell of 6 bits a
    // channel (the error carried on makes up for the distance).

    // The shown form of a pixel: alpha below 128 transparent (0), else
    // opaque with its color
    SGCL_INLINE_HOT uint32_t shown(uint8_t r, uint8_t g, uint8_t b, uint8_t a) noexcept {
        const uint32_t mask = 0u - uint32_t(a >> 7);
        return (0xFF000000u | uint32_t(b) << 16 | uint32_t(g) << 8 | r) & mask;
    }

    // A row of any pixel format in the shown form; scratch holds a row of
    // rgba8 (4 bytes a pixel) for the formats converted through it
    SGCL_API void shown_row(const uint8_t* src, pixel_format f, uint32_t* out, size_t n, uint8_t* scratch) noexcept;

    struct Palette {
        uint8_t rgb[256][3] = {};
        unsigned size = 0;          // the colors, not counting the transparent entry
        bool transparent = false;   // entry `size` is the transparent one

        // Every entry, the transparent one with them
        SGCL_INLINE_HOT unsigned entries() const noexcept {
            return size + (transparent ? 1u : 0u);
        }
    };

    // A value kept per cell of a color grid (cells: 2^bits of them), for
    // the quantizer's lookups: one slot a cell when the image has at least
    // as many pixels as there are cells, each looked up directly; else an
    // open-addressed table of the cells met, twice the pixels' worth of
    // slots (a pixel meets one cell at most), so that a small image's
    // tables are its size, not the grid's (quality-1 Q15: 1.9 MB a frame
    // whatever its pixels). The direct form is the large images' and the
    // one before; the hashed one gives the same values (a cache of what
    // the cell's search finds)
    template<class V, V Empty>
    class CellCache {
    public:
        void make(unsigned cell_bits, uint64_t pixels) {
            const uint64_t cells = uint64_t(1) << cell_bits;
            _direct = pixels >= cells;
            if (_direct) {
                _mask = uint32_t(cells - 1);
                _values.reset(new V[size_t(cells)]);
                std::fill_n(_values.get(), size_t(cells), Empty);
                _keys.reset();
                return;
            }
            const unsigned bits = std::max(10u, unsigned(std::bit_width(2 * pixels - 1)));
            _shift = 32 - bits;
            _mask = (uint32_t(1) << bits) - 1;
            _values.reset(new V[size_t(_mask) + 1]);
            std::fill_n(_values.get(), size_t(_mask) + 1, Empty);
            _keys.reset(new uint32_t[size_t(_mask) + 1]());
        }

        // The value of a cell, Empty until it is set through the reference
        SGCL_INLINE_HOT V& at(uint32_t cell) noexcept {
            if (_direct) {
                return _values[cell];
            }
            const uint32_t key = cell + 1;   // 0: a free slot
            uint32_t s = (key * 0x9E3779B1u) >> _shift;
            while (_keys[s] != key) {
                if (_keys[s] == 0) {
                    _keys[s] = key;
                    break;
                }
                s = (s + 1) & _mask;
            }
            return _values[s];
        }

    private:
        std::unique_ptr<V[]> _values;
        std::unique_ptr<uint32_t[]> _keys;   // the hashed form's cells + 1
        uint32_t _mask = 0;
        unsigned _shift = 0;
        bool _direct = true;
    };

    class Quantizer {
    public:
        // colors: 2..256, the entries of the palette, the transparent one
        // counted
        SGCL_INLINE_HOT Quantizer(unsigned colors, bool dither) noexcept
        : _colors(colors), _dither(dither) {
        }

        // The palette of the rows: rows(y) gives row y of width w in the
        // shown form, read once or twice
        template<class Rows>
        void build(Rows&& rows, uint32_t w, uint32_t h) noexcept {
            _p = Palette();
            _width = w;
            if (_exact(rows, w, h)) {
                _mode = Mode::exact;
                return;
            }
            const uint64_t pixels = uint64_t(w) * h;
            _median_cut(rows, w, h);
            _cells.make(15, pixels);
            _used = 0;
            // the colors met: twice the pixels' slots, 2^17 at most
            _seen_bits = std::clamp(unsigned(std::bit_width(2 * pixels - 1)), 10u, SeenBits);
            _seen_key.reset(new uint32_t[size_t(1) << _seen_bits]());
            _seen_index.reset(new uint8_t[size_t(1) << _seen_bits]);
            if (_dither) {
                _mode = Mode::dither;
                _fine.make(18, pixels);
                _err.reset(new int16_t[2 * 3 * (size_t(w) + 2)]());
                _cur = _err.get();
                _next = _cur + 3 * (size_t(w) + 2);
            } else {
                _mode = Mode::nearest;
            }
        }

        SGCL_INLINE_HOT const Palette& palette() const noexcept {
            return _p;
        }

        // Whether the palette holds every color of the image as it is
        SGCL_INLINE_HOT bool exact() const noexcept {
            return _mode == Mode::exact;
        }

        // The indices of row y of an exact palette, kept from the pass
        // that found its colors
        SGCL_INLINE_HOT const uint8_t* stored(uint32_t y) const noexcept {
            return _indices.get() + size_t(y) * _width;
        }

        // The indices of the next row of a palette not exact (rows in
        // order, from the first)
        SGCL_API void map_row(const uint32_t* in, uint8_t* out) noexcept;

    private:
        enum class Mode : uint8_t { exact, nearest, dither };

        static constexpr uint32_t TableSize = 1024;   // the exact colors' table: 256 at most, a quarter full
        static constexpr uint32_t Cells = 32768;      // the histogram: 5 bits a channel
        static constexpr uint32_t Unmet = UINT32_MAX; // a cell whose candidates are not found yet
        static constexpr unsigned SeenBits = 17;      // the colors met: up to 128 Ki slots, one color each
        static constexpr uint32_t FineCells = 262144; // dithering's cells: 6 bits a channel
        static constexpr uint64_t SparseBelow = 32768; // fewer pixels: the histogram of the cells met, not of all (_median_cut)

        SGCL_INLINE_HOT static uint32_t _slot(uint32_t v) noexcept {
            return (v * 2654435761u) >> 22;
        }

        // The slot of color v in the exact table: where it is, or the
        // empty one where it goes
        SGCL_INLINE_HOT uint32_t _find(uint32_t v) const noexcept {
            uint32_t s = _slot(v);
            while (_table[s] != 0 && _table[s] != v) {
                s = (s + 1) & (TableSize - 1);
            }
            return s;
        }

        // The image's own colors, when they fit the palette, and the index
        // of every pixel, kept (a byte a pixel): the transparent pixels
        // first as 255, which no color is then (256 colors leave no room
        // for transparency), made the index after the colors at the end
        template<class Rows>
        bool _exact(Rows& rows, uint32_t w, uint32_t h) noexcept {
            std::memset(_table, 0, sizeof(_table));
            _indices.reset(new uint8_t[size_t(w) * h]);
            unsigned count = 0;
            bool transparent = false;
            for (uint32_t y = 0; y < h; ++y) {
                const uint32_t* row = rows(y);
                uint8_t* out = _indices.get() + size_t(y) * w;
                for (uint32_t x = 0; x < w; ++x) {
                    // every pixel through the table, no test of a run: the
                    // runs of a dithered image are too short to predict
                    const uint32_t v = row[x];
                    uint32_t s = _slot(v);
                    uint32_t k;
                    while ((k = _table[s]) != v && k != 0) {
                        s = (s + 1) & (TableSize - 1);
                    }
                    if (k == 0) [[unlikely]] {
                        if (v == 0) {
                            transparent = true;
                            out[x] = 255;
                            continue;
                        }
                        if (count == _colors) {
                            _indices.reset();
                            return false;
                        }
                        _table[s] = v;
                        _table_index[s] = uint8_t(count);
                        _p.rgb[count][0] = uint8_t(v);
                        _p.rgb[count][1] = uint8_t(v >> 8);
                        _p.rgb[count][2] = uint8_t(v >> 16);
                        ++count;
                    }
                    out[x] = _table_index[s];
                }
            }
            if (count + (transparent ? 1u : 0u) > _colors) {
                _indices.reset();
                return false;
            }
            _p.size = count;
            _p.transparent = transparent;
            if (transparent && count != 255) {
                const uint8_t clear = uint8_t(count);
                uint8_t* p = _indices.get();
                const size_t n = size_t(w) * h;
                for (size_t i = 0; i < n; ++i) {
                    p[i] = p[i] == 255 ? clear : p[i];
                }
            }
            return true;
        }

        struct Candidate {
            uint32_t near;   // the least squared distance from the entry to the cell
            uint8_t index;
        };

        struct Box {
            uint8_t lo[3];
            uint8_t hi[3];
            uint64_t count;
            uint64_t volume() const noexcept {
                return uint64_t(hi[0] - lo[0] + 1) * (hi[1] - lo[1] + 1) * (hi[2] - lo[2] + 1);
            }
            bool single() const noexcept {
                return lo[0] == hi[0] && lo[1] == hi[1] && lo[2] == hi[2];
            }
        };

        SGCL_INLINE_HOT static uint32_t _cell(unsigned r, unsigned g, unsigned b) noexcept {
            return r << 10 | g << 5 | b;
        }

        // A cell of the histogram met by a small image's pixels: its count
        // and the sums of their colors (under SparseBelow pixels of 255 at
        // most: within 32 bits)
        struct Occupied {
            uint32_t cell;
            uint32_t count;
            uint32_t sum[3];
        };

        // The boxes of median cut over the histogram (the grid's or the
        // cells met), the palette's transparency set; their count
        SGCL_API unsigned _cut(bool transparent, Box (&boxes)[256]) noexcept;

        // The palette's entries, the means of the colors of the boxes, from
        // the cells met
        SGCL_API void _average_sparse(const Box* boxes, unsigned n) noexcept;

        // The box shrunk to the cells of the histogram it holds, its count
        // summed; false for a box of none
        SGCL_API bool _shrink(Box& b) const noexcept;

        // Splits box b at the median of its longest side into b and c;
        // false when it cannot be split (one cell)
        SGCL_API bool _split(Box& b, Box& c) const noexcept;

        template<class Rows>
        void _median_cut(Rows& rows, uint32_t w, uint32_t h) noexcept {
            _sparse = uint64_t(w) * h < SparseBelow;
            if (_sparse) {
                _histogram_sparse(rows, w, h);
                Box boxes[256];
                const unsigned n = _cut(_transparent_pixels != 0, boxes);
                _average_sparse(boxes, n);
                std::vector<Occupied>().swap(_occupied);
            } else {
                _histogram_dense(rows, w, h);
            }
        }

        // A small image's histogram: its opaque pixels sorted by cell (a
        // word a pixel), the cells met with their counts and sums; the
        // same counts and sums as the grid's, for a few bytes a pixel
        // rather than the grid's 512 KB
        template<class Rows>
        void _histogram_sparse(Rows& rows, uint32_t w, uint32_t h) noexcept {
            std::vector<uint64_t> keyed;
            keyed.reserve(size_t(w) * h);
            _transparent_pixels = 0;
            for (uint32_t y = 0; y < h; ++y) {
                const uint32_t* row = rows(y);
                for (uint32_t x = 0; x < w; ++x) {
                    const uint32_t v = row[x];
                    if (!(v >> 31)) {
                        ++_transparent_pixels;
                        continue;
                    }
                    const uint32_t r = v & 0xFF, g = v >> 8 & 0xFF, b = v >> 16 & 0xFF;
                    keyed.push_back(uint64_t(_cell(r >> 3, g >> 3, b >> 3)) << 32 | (v & 0xFFFFFF));
                }
            }
            std::sort(keyed.begin(), keyed.end());
            _occupied.clear();
            for (const uint64_t k : keyed) {
                const uint32_t cell = uint32_t(k >> 32);
                if (_occupied.empty() || _occupied.back().cell != cell) {
                    _occupied.push_back(Occupied{cell, 0, {0, 0, 0}});
                }
                Occupied& o = _occupied.back();
                ++o.count;
                o.sum[0] += uint32_t(k & 0xFF);
                o.sum[1] += uint32_t(k >> 8 & 0xFF);
                o.sum[2] += uint32_t(k >> 16 & 0xFF);
            }
        }

        template<class Rows>
        void _histogram_dense(Rows& rows, uint32_t w, uint32_t h) noexcept {
            // the histogram, one more cell for the transparent pixels, and
            // the sums of each cell's colors
            _hist.reset(new uint32_t[Cells + 1]());
            std::unique_ptr<uint32_t[]> sums(new uint32_t[3 * size_t(Cells + 1)]());
            // a cell's sum may pass 32 bits past 2^24 pixels of one cell:
            // such images fold the sums into 64 bits every 2^23 pixels
            // (2^23 · 255 < 2^31), counted across rows and within one (a
            // row may be wider than that: a strip of 20 million pixels)
            constexpr uint32_t Fold = 1u << 23;
            std::unique_ptr<uint64_t[]> wide;
            const bool big = uint64_t(w) * h > (1u << 24);
            if (big) {
                wide.reset(new uint64_t[3 * size_t(Cells + 1)]());
            }
            uint32_t since = 0;   // pixels summed since the last fold, under Fold
            for (uint32_t y = 0; y < h; ++y) {
                const uint32_t* row = rows(y);
                for (uint32_t x0 = 0; x0 < w;) {
                    // a run of the row up to the next fold (the whole row
                    // for an image not big): no test per pixel
                    const uint32_t x1 = big ? x0 + std::min(w - x0, Fold - since) : w;
                    for (uint32_t x = x0; x < x1; ++x) {
                        const uint32_t v = row[x];
                        const uint32_t r = v & 0xFF, g = v >> 8 & 0xFF, b = v >> 16 & 0xFF;
                        const uint32_t opaque = 0u - (v >> 31);
                        const uint32_t cell = (_cell(r >> 3, g >> 3, b >> 3) & opaque) | (Cells & ~opaque);
                        ++_hist[cell];
                        uint32_t* s = sums.get() + 3 * size_t(cell);
                        s[0] += r;
                        s[1] += g;
                        s[2] += b;
                    }
                    if (big) {
                        since += x1 - x0;
                        if (since == Fold) {
                            for (size_t i = 0; i < 3 * size_t(Cells + 1); ++i) {
                                wide[i] += sums[i];
                            }
                            std::memset(sums.get(), 0, 3 * size_t(Cells + 1) * sizeof(uint32_t));
                            since = 0;
                        }
                    }
                    x0 = x1;
                }
            }
            auto sum_of = [&](uint32_t cell, unsigned ch) {
                return uint64_t(sums[3 * size_t(cell) + ch]) + (big ? wide[3 * size_t(cell) + ch] : 0);
            };
            Box boxes[256];
            const unsigned n = _cut(_hist[Cells] != 0, boxes);
            for (unsigned i = 0; i < n; ++i) {
                const Box& b = boxes[i];
                uint64_t total[3] = {0, 0, 0};
                for (unsigned r = b.lo[0]; r <= b.hi[0]; ++r) {
                    for (unsigned g = b.lo[1]; g <= b.hi[1]; ++g) {
                        for (unsigned bl = b.lo[2]; bl <= b.hi[2]; ++bl) {
                            const uint32_t cell = _cell(r, g, bl);
                            for (unsigned ch = 0; ch < 3; ++ch) {
                                total[ch] += sum_of(cell, ch);
                            }
                        }
                    }
                }
                for (unsigned ch = 0; ch < 3; ++ch) {
                    _p.rgb[i][ch] = uint8_t((total[ch] + b.count / 2) / b.count);
                }
            }
            _p.size = n;
            _hist.reset();
        }

        // The entry nearest to a color (least squared RGB distance, the
        // lowest index of equals): among the candidates of its cell of 5
        // bits a channel, the entries that can be nearest to some color of
        // the cell (an entry is one when its least distance to the cell is
        // within the least of the entries' greatest distances), found the
        // first time the cell is met and kept in the order of that least
        // distance, so that the search stops at the first candidate that
        // cannot come closer than the best so far
        SGCL_INLINE_HOT uint8_t _nearest(uint8_t r, uint8_t g, uint8_t b) noexcept {
            // the colors met before, in a table of their own: a photo has
            // tens of thousands of colors, its pixels millions
            const uint32_t key = 0x01000000u | uint32_t(b) << 16 | uint32_t(g) << 8 | r;
            const uint32_t slot = (key * 0x9E3779B1u) >> (32 - _seen_bits);
            if (_seen_key[slot] == key) {
                return _seen_index[slot];
            }
            const uint8_t pick = _search(r, g, b);
            _seen_key[slot] = key;
            _seen_index[slot] = pick;
            return pick;
        }

        // For dithering, whose colors are the pixels' with errors added,
        // seldom the same twice: the entry nearest to the center of the
        // color's cell of 6 bits a channel, found once per cell (the error
        // carried to the next pixels makes up for the distance to the
        // center)
        SGCL_INLINE_HOT uint8_t _nearest_cell(uint8_t r, uint8_t g, uint8_t b) noexcept {
            const uint32_t cell = uint32_t(r >> 2) << 12 | uint32_t(g >> 2) << 6 | uint32_t(b >> 2);
            uint16_t& m = _fine.at(cell);
            if (m == 0xFFFF) [[unlikely]] {
                m = _search(uint8_t((r & 0xFC) + 2), uint8_t((g & 0xFC) + 2), uint8_t((b & 0xFC) + 2));
            }
            return uint8_t(m);
        }

        SGCL_API uint8_t _search(uint8_t r, uint8_t g, uint8_t b) noexcept;

        // The candidates of a cell into the pool: its offset above 9 bits
        // of their count
        SGCL_API uint32_t _candidates(uint32_t cell) noexcept;

        SGCL_INLINE_HOT static int _clamp(int v) noexcept {
            return v < 0 ? 0 : v > 255 ? 255 : v;
        }

        // Floyd–Steinberg: 7/16 to the right, 3/16, 5/16 and 1/16 below
        // left, below and below right; the errors of the row below in
        // sixteenths, index x + 1 for pixel x. The error to the right and
        // the two last errors are carried in registers, so that each pixel
        // stores the sum below its left neighbor once, whole.
        SGCL_API void _dither_row(const uint32_t* in, uint8_t* out) noexcept;

        unsigned _colors;
        bool _dither;
        Mode _mode = Mode::exact;
        uint32_t _width = 0;
        Palette _p;
        uint32_t _table[TableSize];
        uint8_t _table_index[TableSize];
        std::unique_ptr<uint8_t[]> _indices;      // an exact palette's indices, every row
        std::unique_ptr<uint32_t[]> _hist;
        std::vector<Occupied> _occupied;        // a small image's histogram: the cells met, in their order (_median_cut)
        uint64_t _transparent_pixels = 0;       // and its transparent pixels
        bool _sparse = false;                   // the histogram is _occupied, not _hist
        CellCache<uint32_t, Unmet> _cells;      // each cell's candidates: their offset in the pool, their count
        std::unique_ptr<Candidate[]> _pool;
        std::unique_ptr<uint32_t[]> _seen_key;    // a color met, its bit 24 set; 0 for none
        std::unique_ptr<uint8_t[]> _seen_index;
        unsigned _seen_bits = SeenBits;
        CellCache<uint16_t, uint16_t(0xFFFF)> _fine;   // dithering's cells: the entry nearest to the center, 0xFFFF before

        size_t _used = 0;
        size_t _room = 0;
        std::unique_ptr<int16_t[]> _err;
        int16_t* _cur = nullptr;
        int16_t* _next = nullptr;
    };
}
