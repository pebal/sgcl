//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The plain memory codec's holders keep, on the counted form (DESIGN 1417,
// RULES 3.6 e): a GIF's frames (the decoder's canvas, its copy for disposal
// 3, the indices and the LZW tables) and a QR symbol's blocks and texts.
// The shared count (tests/common/plain_bytes.h) is read around a holder on
// the test's thread; another thread's word not brought to it yet moves it
// by at most a step, 64 KB, which the bounds leave room for.
#include <sgcl/codec/frames.h>
#include <sgcl/codec/gif.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/qr.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <tests/common/held_window.h>
#include <tests/common/plain_bytes.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>

using namespace sgcl;
using codec::pixel_format;

namespace {
    constexpr size_t CountNoise = size_t(64) << 10;

    // A canvas with a moving block: frames that differ from each other
    codec::image picture(uint32_t w, uint32_t h, int k) {
        codec::image im(w, h, pixel_format::rgba8);
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                const bool block = x >= uint32_t(k) * 16 && x < uint32_t(k) * 16 + 32 && y >= 8 && y < 40;
                im.row(y)[4 * x] = byte(block ? 255 : (x / 8) * 16);
                im.row(y)[4 * x + 1] = byte((y / 8) * 16);
                im.row(y)[4 * x + 2] = byte(block ? 0 : 96);
                im.row(y)[4 * x + 3] = byte(255);
            }
        }
        return im;
    }
}

// A GIF's frames count the decoder's plain memory while they read and give
// it back at their end: the LZW decoder's tables (24.6 KB, its object) at
// least, made at the first image. The canvas, 512 x 128 RGBA (256 KB), is
// past the noise four times: frames whose end kept the decoder fail the
// last bound
TEST(CodecCountedGif, TheFramesDecoderIsCountedUntilTheEnd) {
    vector<codec::frame> clip;
    for (int k = 0; k < 6; ++k) {
        clip.push_back({picture(512, 128, k), duration(std::chrono::milliseconds(40))});
    }
    auto file = codec::gif::encode(span<const codec::frame>(clip.data(), clip.size()));
    ASSERT_TRUE(file);
    collector::force_collect(true);
    auto frames = codec::gif::frames(*file);
    ASSERT_TRUE(frames);
    const size_t base = counted_plain_bytes();
    auto first = frames->next();
    ASSERT_TRUE(first && *first);
    auto second = frames->next();
    ASSERT_TRUE(second && *second);
    EXPECT_GE(counted_plain_bytes() + CountNoise, base + size_t(512) * 128 * 4);
    for (;;) {
        auto n = frames->next();
        ASSERT_TRUE(n);
        if (!*n) {
            break;
        }
    }
    EXPECT_LE(counted_plain_bytes(), base + CountNoise);
}

// A QR symbol's blocks are counted while the symbol is held: at version 40
// 177 x 177 modules (ISO/IEC 18004, 6.3.1: 17 + 4 x 40 a side) and the map
// of its function patterns of as many bytes, at least, and the bytes and
// the text given (the base below leaves out the data modules' order)
TEST(CodecCountedQr, ASymbolsModulesAreCounted) {
    collector::force_collect(true);
    collector::force_collect(true);
    const size_t base = counted_plain_bytes();
    {
        // 2900 bytes in byte mode: past version 39-L's 2809, within 40-L's 2953 (Table 7)
        auto q = codec::qr::encode(std::string(2900, 'a'), {.level = codec::qr::level::low});
        ASSERT_TRUE(q);
        EXPECT_EQ(q->size(), 177u);
        EXPECT_GE(counted_plain_bytes() + CountNoise, base + size_t(177) * 177 * 2 + 2 * 2900);
    }
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_LE(counted_plain_bytes(), base + CountNoise);
}

namespace {
    // A GIF of six frames of 512 x 128 with a moving block
    vector<byte> clip_gif() {
        vector<codec::frame> clip;
        for (int k = 0; k < 6; ++k) {
            clip.push_back({picture(512, 128, k), duration(std::chrono::milliseconds(40))});
        }
        auto file = codec::gif::encode(span<const codec::frame>(clip.data(), clip.size()));
        EXPECT_TRUE(file);
        return file ? *file : vector<byte>();
    }

    // A stream of `bytes`, 4 KB a read and never past `throw_at`, whose
    // read at `throw_at` throws (a program's reader, made with make_tracked)
    struct ThrowingSource {
        using families = sgcl::families<io::family::reader>;

        std::string bytes;
        size_t at = 0;
        size_t throw_at = 0;

        sgcl::expected<size_t, io::error> read(span<byte> out) {
            if (at >= throw_at) {
                throw std::runtime_error("the source failed");
            }
            const size_t n = std::min({out.size(), size_t(4096), throw_at - at});
            std::copy_n(bytes.data() + at, n, reinterpret_cast<char*>(out.data()));
            at += n;
            return n;
        }
    };
}

// While a GIF's frames hold the decoder, the heap it took is what their
// figure says: the canvas, its disposal copy, the indices and the LZW tables
// (the review's probe: 16.3 KB under the figure, a large block's rounding)
TEST(CodecCountedGif, TheFramesHeapIsWhatTheirFigureSaysWhileHeld) {
    const vector<byte> file = clip_gif();
    const HeldWindow w = held_window([&](HeldWindowMeter& m) {
        m.open();
        auto frames = codec::gif::frames(file);
        ASSERT_TRUE(frames);
        auto first = frames->next();
        ASSERT_TRUE(first && *first);
        auto second = frames->next();
        ASSERT_TRUE(second && *second);
        m.read();
    });
    expect_counted_while_held(w, 24576, "gif", "frames");
}

// A QR symbol's blocks, held, are what its figure says (the review's probe:
// 3.2 KB under it)
TEST(CodecCountedQr, ASymbolsHeapIsWhatItsFigureSaysWhileHeld) {
    const std::string text(2900, 'a');
    const HeldWindow w = held_window([&](HeldWindowMeter& m) {
        m.open();
        auto q = codec::qr::encode(text, {.level = codec::qr::level::low});
        ASSERT_TRUE(q);
        m.read();
    });
    expect_counted_while_held(w, 8192, "qr", "symbol");
}

// A GIF's frames over a stream whose read threw give the decoder back at
// the next() that reports it, as at any first failure (DESIGN 1417, round
// 1: the frames kept it until the sweep)
TEST(CodecCountedGif, FramesWhoseStreamThrewGiveTheDecoderBack) {
    const vector<byte> file = clip_gif();
    collector::force_collect(true);
    collector::force_collect(true);
    const size_t base = counted_plain_bytes();
    sgcl::tracked_ptr<ThrowingSource> src(sgcl::make_tracked<ThrowingSource>());
    src->bytes.assign(reinterpret_cast<const char*>(file.data()), file.size());
    src->throw_at = file.size() - 16;   // in the last frame: the frames before it given
    auto frames = codec::gif::frames(io::reader(src));
    ASSERT_TRUE(frames);
    size_t given = 0;
    bool threw = false;
    while (!threw) {
        try {
            auto f = frames->next();
            ASSERT_TRUE(f && *f);
            ++given;
        } catch (const std::runtime_error&) {
            threw = true;
        }
    }
    ASSERT_GE(given, size_t(1));
    auto after = frames->next();
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().code(), codec::errc::io);
    // the canvas alone is 256 KB, four times the noise
    EXPECT_LE(counted_plain_bytes(), base + CountNoise);
}

