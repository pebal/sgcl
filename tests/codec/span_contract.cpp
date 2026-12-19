//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec's streams on io's synchronous contract (DESIGN 833, 837): a decoder
// reads an io::reader into a span of its own block, and an encoder writes
// an io::writer from a span. Over a stream with async_read alone each such
// read is io's bounce, a managed block of the request's size (io/reader.h:
// SourceBounce); a decoder that reads ahead asks past its 32 KB block, and
// it asks at most 32 KB a read of a stream that bounces, so the blocks the
// stream is given grow with the file, not with the file times the room it
// reads ahead into. The bytes decoded are the same through every form.
#include <sgcl/async/scheduler.h>
#include <tests/codec/common.h>
#include <sgcl/codec/bmp.h>
#include <sgcl/codec/png.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace sgcl;

namespace {
    // A stream with the asynchronous half alone, `piece` bytes a call at
    // most: what the blocks it was given cost (the room of each at its
    // first call), and whether every one had an owner
    struct AsyncOnlySource {
        using families = sgcl::families<io::family::reader>;

        std::vector<byte> data;
        size_t piece = 4096;
        size_t at = 0;
        bool owned = true;
        uintptr_t last_owner = 0;   // compared, never followed
        size_t block_bytes = 0;

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            owned = owned && (out.empty() || static_cast<bool>(out.owner()));
            const auto owner = reinterpret_cast<uintptr_t>(out.owner().get());
            block_bytes += owner != last_owner ? out.size() : 0;
            last_owner = owner;
            const size_t k = std::min({out.size(), piece, data.size() - at});
            if (k) {
                std::memcpy(out.data(), data.data() + at, k);
            }
            at += k;
            co_return k;
        }
    };

    // A writer with the asynchronous half alone: the bytes it was given
    struct AsyncOnlySink {
        using families = sgcl::families<io::family::writer>;

        std::vector<byte> got;

        async::task<expected<size_t, io::error>> async_write(slice<const byte> in) {
            got.insert(got.end(), in.begin(), in.end());
            co_return in.size();
        }
    };

    codec::image picture(uint32_t w, uint32_t h) {
        codec::image im(w, h, codec::pixel_format::rgb8);
        auto px = im.pixels();
        for (size_t i = 0; i < px.size(); ++i) {
            px[i] = byte(uint8_t(i * 7 + (i >> 9)));
        }
        return im;
    }

    std::vector<byte> bmp_of(const codec::image& im) {
        auto v = codec::bmp::encode(im).value();
        return std::vector<byte>(v.begin(), v.end());
    }

    // A BMP of side `side` decoded through an io::reader over the stream:
    // the blocks the stream was given
    size_t blocks_decoding(uint32_t side) {
        const codec::image im = picture(side, side);
        tracked_ptr<AsyncOnlySource> src(make_tracked<AsyncOnlySource>());
        src->data = bmp_of(im);
        auto back = codec::bmp::decode(io::reader(src));
        EXPECT_TRUE(back) << side;
        if (back) {
            EXPECT_EQ(back->width(), side);
            EXPECT_TRUE(std::equal(back->pixels().begin(), back->pixels().end(), im.pixels().begin(), im.pixels().end())) << side;
        }
        EXPECT_TRUE(src->owned);
        return src->block_bytes;
    }
}

static_assert(req::declares<AsyncOnlySource, io::family::reader> && req::declares<AsyncOnlySink, io::family::writer>);

// The bytes of the blocks a BMP read through the bounce was given: N and
// 4N pixels, a ratio of at most 6 (linear is 4; reads of the whole room
// ahead, a block of up to a sixteenth of the pixels for every 4 KB piece,
// 16) and at most 9 bytes of block a byte of the file (a 32 KB block for
// every 4 KB piece is 8)
TEST(CodecSpanContract_Tests, AStreamDecodeOverABounceTakesBlocksLinearInTheFile) {
    const size_t at_n = blocks_decoding(512), at_4n = blocks_decoding(1024);
    const size_t file_4n = size_t(1024) * 1024 * 3 + 54;
    std::printf("bmp over a bounce: %zu B of blocks at n, %zu B at 4n (%zu B of file)\n", at_n, at_4n, file_4n);
    EXPECT_LE(at_4n, 6 * at_n) << at_n << " B of blocks at n, " << at_4n << " B at 4n";
    EXPECT_LE(at_4n, 9 * file_4n) << at_4n << " B of blocks for " << file_4n << " B";
    async::scheduler::stop();
}

// The same image decoded from memory and from the async-only stream in
// 1000 B pieces is the same; encoded to an async-only writer (each write a
// span copied into a block) it is the bytes of the encoder to memory
TEST(CodecSpanContract_Tests, TheFormsAgreeOverStreamsOfEitherHalf) {
    const codec::image im = picture(300, 200);
    const std::vector<byte> file = bmp_of(im);
    auto mem = codec::bmp::decode(span<const byte>(file));
    ASSERT_TRUE(mem);
    tracked_ptr<AsyncOnlySource> src(make_tracked<AsyncOnlySource>());
    src->data = file;
    src->piece = 1000;
    auto streamed = codec::bmp::decode(io::reader(src));
    ASSERT_TRUE(streamed);
    EXPECT_TRUE(std::equal(mem->pixels().begin(), mem->pixels().end(), streamed->pixels().begin(), streamed->pixels().end()));
    auto png_mem = codec::png::encode(im);
    ASSERT_TRUE(png_mem);
    tracked_ptr<AsyncOnlySink> sink(make_tracked<AsyncOnlySink>());
    ASSERT_TRUE(codec::png::encode(im, io::writer(sink)));
    ASSERT_EQ(sink->got.size(), png_mem->size());
    EXPECT_EQ(std::memcmp(sink->got.data(), png_mem->data(), png_mem->size()), 0);
    async::scheduler::stop();
}
