//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: what reading an image costs as the image grows (DESIGN 554, 566 pt
// 4). The unit is the pixel: qr::read_all and barcode::read_all of images of
// n and 4n pixels, the unmanaged bytes of the difference per pixel bounded
// (this program has an operator new of its own, alloc_probe.cpp: its counts
// are own_new_probe's, in every build), and the work of an image made of
// nothing but candidates — finder patterns tiled edge to edge, which every
// row of the image detects again — held to the pixels by the ratio of the
// thread's CPU time at the two sizes, measured in the same run (the merging
// of a detection into the patterns found before was a scan of all of them:
// quadratic in the patterns, a ratio of about 16 for 4 times the pixels).
#include <tests/codec/common.h>
#include <tests/common/linearity.h>
#include <tests/common/own_new_probe.h>

#include <src/codec/detail/aztec.h>        // aztec_rune
#include <src/codec/detail/scan_found.h>   // scan_seen, BarcodeRead

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <random>

using namespace sgcl;

namespace {
    // The bytes a call held at most and allocated in all (unmanaged)
    struct Use {
        size_t peak, allocated;
    };

    template<class F>
    Use use_of(F&& f) {
        own_new_probe::meter u;
        f();
        u.stop();
        return {u.peak_bytes(), u.allocated_bytes()};
    }

    // A gray image of noise: dark and light runs of a few pixels, the most
    // components a bit matrix makes (Data Matrix's search labels each)
    codec::image noise(uint32_t w, uint32_t h, uint32_t seed) {
        std::mt19937 rng(seed);
        codec::image im(w, h, codec::pixel_format::gray8);
        for (uint32_t y = 0; y < h; ++y) {
            for (byte& b : im.row(y)) {
                b = byte(uint8_t(rng() & 1 ? 20 : 235));
            }
        }
        return im;
    }

    // Finder patterns of QR (7 × 7 modules of one pixel, 1:1:3:1:1 every way)
    // tiled with a light pixel between them: about w · h / 64 of them
    codec::image finders(uint32_t w, uint32_t h) {
        codec::image im(w, h, codec::pixel_format::gray8);
        for (uint32_t y = 0; y < h; ++y) {
            auto row = im.row(y);
            for (uint32_t x = 0; x < w; ++x) {
                const int fx = int(x % 8), fy = int(y % 8);
                bool dark = false;
                if (fx < 7 && fy < 7) {
                    const int d = std::max(std::abs(fx - 3), std::abs(fy - 3));
                    dark = d != 2;
                }
                row[x] = byte(dark ? 0 : 255);
            }
        }
        return im;
    }

    double thread_cpu_seconds() {
        timespec t{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return double(t.tv_sec) + double(t.tv_nsec) * 1e-9;
    }
}

// Bytes a pixel, the difference of 1024 × 1024 and 512 × 512 over its
// 786 432 pixels. The bounds, derived: the luminance 1 B, the bit matrix
// 1/8 B, the half-size image and its bits 5/32 B; Data Matrix's search keeps
// 12 B for each dark run, 4 B its label and 4 B its component's place, and
// 20 B for each component: noise of runs of two pixels on average has a
// dark run every 4 pixels and nearly as many components, about 10 B a pixel,
// its vectors grown by doubling (up to twice that held at a moment): 24 B a
// pixel held at most. Allocated in all: the passes each make their bit
// matrix and labels again (six passes, both polarities on one matrix),
// the lines' profiles a few bytes a pixel of the lines: 160 B a pixel.
TEST(CodecBarcodeReadMemory, BytesAPixel) {
    const codec::image small = noise(512, 512, 1), large = noise(1024, 1024, 2);
    (void)codec::barcode::read_all(noise(64, 64, 3));   // the tables a process makes once
    (void)codec::qr::read_all(noise(64, 64, 3));
    for (int which = 0; which < 2; ++which) {
        auto read = [&](const codec::image& im) {
            return which == 0 ? codec::barcode::read_all(im).size() : codec::qr::read_all(im).size();
        };
        const Use a = use_of([&] { (void)read(small); });
        const Use b = use_of([&] { (void)read(large); });
        const double pixels = 1024.0 * 1024 - 512.0 * 512;
        const double peak = (double(b.peak) - double(a.peak)) / pixels, allocated = (double(b.allocated) - double(a.allocated)) / pixels;
        std::printf("read memory %s: peak %zu and %zu B, %.2f B a pixel; allocated %zu and %zu B, %.2f B a pixel\n",
                    which == 0 ? "barcode" : "qr", a.peak, b.peak, peak, a.allocated, b.allocated, allocated);
        EXPECT_LE(peak, 24.0) << (which == 0 ? "barcode::read_all" : "qr::read_all");
        EXPECT_LE(allocated, 160.0) << (which == 0 ? "barcode::read_all" : "qr::read_all");
    }
}

// The work of an image of finder patterns only, as the image grows 4 times:
// linear is 4, the merging of each detection with every pattern found before
// 16. The bound 8 lies between them (and well above the noise of the same
// thread's CPU time measured back to back); the least of three runs a side.
TEST(CodecBarcodeReadMemory, TiledFinderPatternsCostTheirPixels) {
    const codec::image small = finders(512, 512), large = finders(1024, 1024);
    (void)codec::qr::read_all(small, {.fast = true});   // warm: the tables, the allocator's pages
    auto cpu = [](const codec::image& im) {
        double best = 1e300;
        for (int k = 0; k < 3; ++k) {
            const double t0 = thread_cpu_seconds();
            (void)codec::qr::read_all(im, {.fast = true});
            best = std::min(best, thread_cpu_seconds() - t0);
        }
        return best;
    };
    const double a = cpu(small), b = cpu(large);
    std::printf("tiled finders: %.4f s at 512 x 512, %.4f s at 1024 x 1024, ratio %.2f\n", a, b, b / a);
    EXPECT_LT(b / a, 8.0);
}

// An image of Aztec runes (11 modules of a pixel, tiled at 16 pixels), the
// image of review C1: each is read, and each is checked against the symbols
// found before it (a duplicate from another finder, line or pass)
namespace {
    codec::image rune_sheet(size_t n) {
        const uint32_t side = uint32_t(std::ceil(std::sqrt(double(n)))), pitch = 16;
        codec::image im(side * pitch, side * pitch, codec::pixel_format::gray8);
        for (uint32_t y = 0; y < im.height(); ++y) {
            for (byte& b : im.row(y)) {
                b = byte(255);
            }
        }
        for (size_t i = 0; i < size_t(side) * side; ++i) {
            const auto r = codec::detail::aztec_rune(unsigned(i % 256));
            const uint32_t x0 = uint32_t(i % side) * pitch + 2, y0 = uint32_t(i / side) * pitch + 2;
            for (uint32_t y = 0; y < r.height; ++y) {
                auto row = im.row(y0 + y);
                for (uint32_t x = 0; x < r.width; ++x) {
                    if (r.modules[size_t(y) * r.width + x]) {
                        row[x0 + x] = byte(0);
                    }
                }
            }
        }
        return im;
    }

    // n symbols found, side by side on a grid of 20 pixels, each 16 wide
    std::vector<codec::detail::BarcodeRead> found_grid(size_t n) {
        std::vector<codec::detail::BarcodeRead> out(n);
        const size_t side = size_t(std::ceil(std::sqrt(double(n))));
        for (size_t i = 0; i < n; ++i) {
            const double x = double(i % side) * 20, y = double(i / side) * 20;
            auto& c = out[i].found.corners;
            c[0] = {x, y};
            c[1] = {x + 16, y};
            c[2] = {x + 16, y + 16};
            c[3] = {x, y + 16};
        }
        return out;
    }
}

TEST(CodecBarcodeReadMemory, RuneSheetReadsEveryRune) {
    EXPECT_EQ(codec::barcode::read_all(rune_sheet(1024), {.kinds = {codec::barcode::kind::aztec}}).size(), 1024u);
}

// The duplicate check of n symbols read, each against those found before it,
// as n grows 4 times: it compared each with every one found (quadratic, 16,
// outside the budget: 11.3 s for the 34 723 runes of a 4096 x 4096 sheet,
// review C1); the grid of symbols found (ScanSeen) looks at a few cells a
// symbol (4). The work is counted (linearity.h), EXPECT_LINEAR's bound 6.
TEST(CodecBarcodeReadMemory, DuplicateCheckIsLinearInTheSymbols) {
    EXPECT_LINEAR(found_grid, [](const std::vector<codec::detail::BarcodeRead>& found) {
        codec::detail::ScanBudget budget(uint64_t(1) << 40, 1 << 16, 1 << 16);
        std::vector<codec::detail::BarcodeRead> results;
        size_t seen = 0;
        for (const auto& f : found) {
            // each symbol twice: the second is a duplicate
            for (int twice = 0; twice < 2; ++twice) {
                if (codec::detail::scan_seen(results, f.found.centre(), f.found.size(), budget)) {
                    ++seen;
                } else {
                    results.push_back(f);
                }
            }
        }
        EXPECT_EQ(results.size(), found.size());
        return seen;
    }, linearity::Options{.n = 4096});
}

// Images made to cost the most, as they grow 4 times (counted work,
// EXPECT_LINEAR's bound 6): a checkerboard of one-pixel squares, whose every
// dark pixel is a candidate bullseye of Aztec (6.1 s at 2048 x 2048 against
// a budget of 64 units a pixel and a vector allocated for each cross of each
// candidate, review M1), and bullseyes tiled edge to edge
TEST(CodecBarcodeReadMemory, CraftedImagesCostTheirPixels) {
    auto checker = [](size_t n) {
        const uint32_t side = uint32_t(std::sqrt(double(n)));
        codec::image im(side, side, codec::pixel_format::gray8);
        for (uint32_t y = 0; y < side; ++y) {
            auto row = im.row(y);
            for (uint32_t x = 0; x < side; ++x) {
                row[x] = byte((x + y) % 2 ? 0 : 255);
            }
        }
        return im;
    };
    auto bullseyes = [](size_t n) {
        const uint32_t side = uint32_t(std::sqrt(double(n)));
        codec::image im(side, side, codec::pixel_format::gray8);
        for (uint32_t y = 0; y < side; ++y) {
            auto row = im.row(y);
            for (uint32_t x = 0; x < side; ++x) {
                const int ring = std::max(std::abs(int(x % 13) - 6), std::abs(int(y % 13) - 6));
                row[x] = byte(ring % 2 == 0 ? 0 : 255);
            }
        }
        return im;
    };
    auto read = [](const codec::image& im) { return codec::barcode::read_all(im).size() + codec::qr::read_all(im).size(); };
    EXPECT_LINEAR(checker, read, linearity::Options{.n = 1 << 16, .max_n = size_t(1) << 22, .repeats = 2});
    EXPECT_LINEAR(bullseyes, read, linearity::Options{.n = 1 << 16, .max_n = size_t(1) << 22, .repeats = 2});
}

