//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/image.h>
#include <sgcl/core/detail/os.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

// What every reader of symbols starts from: the image's luminance, the
// luminance thresholded into a matrix of dark and light bits, and the order
// of passes a reading takes (the local threshold, the global one, the image
// at half size; each in both polarities) until one finds something.
namespace sgcl::inline v1::codec::detail {
    // The luminance of an image, a byte a pixel, in malloc memory of exactly
    // width × height (so that a sanitizer sees a read past it)
    struct ScanLuma {
        uint32_t width = 0, height = 0;
        std::vector<uint8_t> pixels;

        SGCL_INLINE_HOT uint8_t at(uint32_t x, uint32_t y) const noexcept {
            return pixels[size_t(y) * width + x];
        }

        // Bilinear, at a point of the plane (pixel centres at x + 0.5);
        // clamped at the edges
        SGCL_INLINE_HOT double sample(double x, double y) const noexcept {
            x -= 0.5;
            y -= 0.5;
            x = std::clamp(x, 0.0, double(width - 1));
            y = std::clamp(y, 0.0, double(height - 1));
            const uint32_t x0 = uint32_t(x), y0 = uint32_t(y);
            const uint32_t x1 = std::min(x0 + 1, width - 1), y1 = std::min(y0 + 1, height - 1);
            const double fx = x - x0, fy = y - y0;
            const double a = at(x0, y0) + (at(x1, y0) - double(at(x0, y0))) * fx;
            const double b = at(x0, y1) + (at(x1, y1) - double(at(x0, y1))) * fx;
            return a + (b - a) * fy;
        }
    };

    // Rec. 601 luma in integers, a transparent pixel light: alpha over white
    SGCL_INLINE_HOT uint8_t scan_luma_of(unsigned r, unsigned g, unsigned b) noexcept {
        return uint8_t((77 * r + 150 * g + 29 * b + 128) >> 8);
    }

    SGCL_INLINE_HOT uint8_t scan_over_white(unsigned y, unsigned a) noexcept {
        return uint8_t((y * a + 255 * (255 - a) + 127) / 255);
    }

    SGCL_API ScanLuma scan_luma(const image& img);

    // The image at half size, each pixel the mean of four
    SGCL_API ScanLuma scan_half(const ScanLuma& in);

    // Dark and light, a bit a pixel (1 dark), rows of 64-bit words with
    // pixel x at bit x % 64 of word x / 64; a row's last word padded light
    class ScanBits {
    public:
        uint32_t width = 0, height = 0, words = 0;
        std::vector<uint64_t> bits;

        ScanBits() = default;

        ScanBits(uint32_t w, uint32_t h)
        : width(w), height(h), words((w + 63) / 64), bits(size_t(words) * h, 0) {
        }

        // A pixel past the image is light
        SGCL_INLINE_HOT bool get(int x, int y) const noexcept {
            if (x < 0 || y < 0 || uint32_t(x) >= width || uint32_t(y) >= height) {
                return false;
            }
            return (bits[size_t(y) * words + (uint32_t(x) >> 6)] >> (uint32_t(x) & 63)) & 1;
        }

        // The other polarity: light symbols on dark
        SGCL_API void invert() noexcept;

        // The runs of row y, alternating, the first light (of length 0 when
        // the row starts dark), the last ending at the row's end: found by
        // the transitions' bits, not a test a pixel
        SGCL_API void row_runs(uint32_t y, std::vector<uint32_t>& runs) const;

        // The same for column x (a test a pixel: columns are crossed less)
        SGCL_API void column_runs(uint32_t x, std::vector<uint32_t>& runs) const;
    };

    // The local threshold: blocks of 8 × 8 pixels, each one's mean (over it
    // and a pixel round it) where it has contrast (24 levels between its
    // darkest and lightest), the
    // thresholds of its neighbours where it is flat (inside a large module,
    // on a blank margin), a pixel dark below the mean of the 5 × 5 blocks
    // round its own: uneven light is what it is for
    SGCL_API ScanBits scan_binarize_local(const ScanLuma& l);

    // The global threshold: Otsu's, the level that best splits the
    // histogram in two; for low contrast at large modules
    SGCL_API ScanBits scan_binarize_global(const ScanLuma& l);

    // The work a reading may do beyond its passes' own (which are linear in
    // the pixels): the candidates an image makes — finder patterns, bullseyes,
    // components, start patterns, halves — tried, paired and sampled, each
    // charged in units of about one sampled module or one comparison. The
    // budget is a multiple of the pixels, so that an image crafted to be all
    // candidates costs time in proportion to its size, never to the square
    // of its candidates; real images spend a small part of it. Once spent,
    // every reader stops where it is and the reading returns what it found.
    // The symbols a reading has found, by centre and size, for the question
    // whether a symbol just read is one of them (found again by another
    // finder triple, scan line or pass): a grid a size class, the class of
    // sizes 2^k to 2^(k+1) in cells of 2^k pixels, made when its first
    // symbol comes. A question looks at the classes of sizes past a quarter
    // of its own (a symbol a quarter the size or less is another symbol) and,
    // in each, at the cells within half the larger of the two sizes: a few
    // cells a class, whatever the number of symbols found
    class ScanSeen {
    public:
        ScanSeen(uint32_t width, uint32_t height) noexcept
        : _width(width), _height(height) {
        }

        SGCL_API void add(double x, double y, double size);

        // Whether a symbol of centre (x, y) and size `size` lies on one
        // found: a centre nearer than half the larger size; `work` counts
        // the cells and symbols looked at
        SGCL_API bool near(double x, double y, double size, uint64_t& work) const;

        // How many of a reading's results are in the grid (the results only
        // grow: each question adds those after this first)
        size_t synced = 0;

    private:
        static constexpr int Classes = 32;
        static constexpr int Least = 3;   // sizes under 16 pixels share the class of 8 to 16

        struct Grid {
            uint32_t cols = 0, rows = 0;
            std::vector<uint32_t> head;   // a cell's last symbol + 1, 0 none
        };

        struct Entry {
            double x, y, size;
            uint32_t next;   // the cell's earlier symbol + 1, 0 none
        };

        static int _class_of(double size) noexcept;
        static uint32_t _cell(double v, int k, uint32_t n) noexcept;

        uint32_t _width, _height;
        Grid _grids[Classes];
        std::vector<Entry> _entries;
    };

    class ScanBudget {
    public:
        // `width` and `height`: the image's, for the grid of symbols found
        explicit ScanBudget(uint64_t units, uint32_t width = 0, uint32_t height = 0) noexcept
        : seen(width, height), _left(units) {
        }

        // The symbols found so far (scan_seen in scan_found.h asks it)
        ScanSeen seen;

        // Whether `units` more fit (taken when they do; once refused, the
        // budget is spent for every reader after)
        SGCL_INLINE_HOT bool spend(uint64_t units) noexcept {
            if (units > _left) {
                _left = 0;
                return false;
            }
            _left -= units;
            return true;
        }

        SGCL_INLINE_HOT bool spent() const noexcept {
            return _left == 0;
        }

    private:
        uint64_t _left;
    };

    // The budget of a reading of an image: 16 units a pixel and 2^24 more,
    // which keeps every read of the tests and of the distortion
    // corpus (measured 2026-10-17: 16 and 2^23 lost 43 runes of a test's
    // sheet of 1024, 8 a pixel for QR alone 25 codes of a sheet of 80; a unit
    // is about a sample of the bit matrix, an element compared or a cell
    // looked at). The constant is a small image's whole reading
    SGCL_INLINE_HOT uint64_t scan_budget_of(const ScanLuma& l) noexcept {
        return 16 * uint64_t(l.width) * l.height + (uint64_t(1) << 24);
    }

    // One pass of the cascade: the luminance it reads (the image or its half),
    // the bits, the scale back to the image's pixels, the polarity, the
    // reading's budget
    struct ScanPass {
        int index = 0;   // 0 local, 1 global, 2 local at half size
        bool inverted = false;
        const ScanLuma* luma = nullptr;
        const ScanBits* bits = nullptr;
        double scale = 1;
        ScanBudget* budget = nullptr;
    };

    // The passes in order until `attempt` says it found something (or the
    // budget is spent): the local threshold (both polarities), then, unless
    // fast, the global one and the half-size image (at least 640 pixels a
    // side)
    template<class F>
    void scan_cascade(const ScanLuma& luma, bool fast, ScanBudget& budget, F&& attempt) {
        auto both = [&](int index, const ScanLuma& l, ScanBits& bits, double scale) {
            if (budget.spent()) {
                return true;
            }
            ScanPass p{index, false, &l, &bits, scale, &budget};
            if (attempt(p) || budget.spent()) {
                return true;
            }
            bits.invert();
            p.inverted = true;
            return bool(attempt(p));
        };
        if (luma.width == 0 || luma.height == 0) {
            return;
        }
        {
            ScanBits bits = scan_binarize_local(luma);
            if (both(0, luma, bits, 1)) {
                return;
            }
        }
        if (fast) {
            return;
        }
        {
            ScanBits bits = scan_binarize_global(luma);
            if (both(1, luma, bits, 1)) {
                return;
            }
        }
        if (std::min(luma.width, luma.height) >= 640) {
            const ScanLuma half = scan_half(luma);
            ScanBits bits = scan_binarize_local(half);
            both(2, half, bits, 2);
        }
    }
}
