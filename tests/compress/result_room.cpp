//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The room a decompression in memory leaves in its result (DESIGN 1016, the
// module review's C2): every format's decompress, an LZ4 block with a
// max_size far above its output, and the archives' reads return a vector
// whose capacity is at most twice its size (the doubling's bound: the
// result bounds the growth), 8 times the input the call was given (a
// decoder's guess from it: the input bounds the guess) or 4 KiB, whichever
// is largest, with a sixteenth on top for the allocator's size classes.
// On 34ecd489d an LZ4 block decompressed with max_size 1 GiB kept the room
// of 256 times its input (257 times its size for noise), a short result of
// brotli, xz, zstd, lz4 or the snappy stream the 128 KB or 192 KB its first
// guess took. An LZ4 block's managed memory per byte of its input is
// bounded by what a block can make (255 bytes a byte), never by the
// max_size given (the Debug memory test).
#include <tests/compress/common.h>
#include <tests/common/memory_meter.h>

#include <algorithm>
#include <cstdio>
#include <random>
#include <string>

using namespace compress_test;
namespace zip = compress::zip;
namespace sevenzip = compress::sevenzip;

namespace {
    // The capacity a result may keep, as DESIGN 1016 states it: the largest
    // of twice its size, 8 times the input and 4 KiB, a sixteenth on top
    // for the allocator's size classes
    size_t bound(size_t size, size_t input) {
        const size_t most = std::max({2 * size, 8 * input, size_t(4096)});
        return most + most / 16;
    }

    std::string noise(size_t n, unsigned seed = 1) {
        std::mt19937 g(seed);
        std::string s(n, '\0');
        for (auto& c : s) {
            c = char(g());
        }
        return s;
    }

    // Text of a high ratio: the guesses' doubling ends far from the size
    std::string words(size_t n) {
        static const char* w[] = {"alpha ", "beta ", "gamma ", "delta ", "epsilon\n"};
        std::string s;
        s.reserve(n + 16);
        for (size_t i = 0; s.size() < n; ++i) {
            s += w[i % 5];
        }
        s.resize(n);
        return s;
    }

    sgcl::span<const std::byte> view(const std::string& s) {
        return sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(s.data()), s.size());
    }

    // The result is the data, and its capacity within the bound
    void fits(const sgcl::expected<sgcl::vector<std::byte>, compress::error>& r, const std::string& data, size_t input, const char* what) {
        ASSERT_TRUE(r) << what << ": " << std::string_view(r.error().message());
        EXPECT_EQ(r->size(), data.size()) << what;
        EXPECT_TRUE(text(*r) == data) << what;
        EXPECT_LE(r->capacity(), bound(r->size(), input)) << what << ": size " << r->size() << ", input " << input << ", capacity " << r->capacity();
    }

    // An LZ4 frame made by the writer: no content size in its header
    // (lz4::compress writes one)
    sgcl::vector<std::byte> lz4_streamed(sgcl::span<const std::byte> d) {
        sgcl::io::buffer b;
        {
            compress::lz4::writer w{sgcl::io::writer(b)};
            EXPECT_TRUE(w.write(d));
            EXPECT_TRUE(w.close());
        }
        return sgcl::vector<std::byte>(sgcl::from_range, b.data());
    }

    // The format's packed bytes decompressed, its capacity held to the bound
    template<class Decompress>
    void check(const sgcl::vector<std::byte>& packed, const std::string& data, const char* what, Decompress decompress) {
        fits(decompress(packed), data, packed.size(), what);
    }

    void every_format(const std::string& data) {
        const auto d = view(data);
        check(compress::flate::compress(d), data, "flate", [](const auto& p) { return compress::flate::decompress(p); });
        check(compress::zlib::compress(d), data, "zlib", [](const auto& p) { return compress::zlib::decompress(p); });
        check(compress::gzip::compress(d), data, "gzip", [](const auto& p) { return compress::gzip::decompress(p); });
        check(compress::brotli::compress(d), data, "brotli", [](const auto& p) { return compress::brotli::decompress(p); });
        check(compress::xz::compress(d), data, "xz", [](const auto& p) { return compress::xz::decompress(p); });
        check(compress::lzma::compress(d), data, "lzma", [](const auto& p) { return compress::lzma::decompress(p); });
        check(compress::bzip2::compress(d), data, "bzip2", [](const auto& p) { return compress::bzip2::decompress(p); });
        check(compress::zstd::compress(d), data, "zstd", [](const auto& p) { return compress::zstd::decompress(p); });
        check(compress::zstd::compress(d, {.content_size = false}), data, "zstd, no content size", [](const auto& p) { return compress::zstd::decompress(p); });
        check(compress::lz4::compress(d), data, "lz4 frame, content size", [](const auto& p) { return compress::lz4::decompress(p); });
        check(lz4_streamed(d), data, "lz4 frame, no content size", [](const auto& p) { return compress::lz4::decompress(p); });
        check(compress::snappy::compress(d), data, "snappy stream", [](const auto& p) { return compress::snappy::decompress(p); });
        check(compress::snappy::compress_block(d), data, "snappy block", [](const auto& p) { return compress::snappy::decompress_block(p); });
        check(compress::lzw::compress(d, compress::lzw::order::lsb, 8), data, "lzw", [](const auto& p) { return compress::lzw::decompress(p, compress::lzw::order::lsb, 8); });
        const auto block = compress::lz4::compress_block(d);
        check(block, data, "lz4 block, max_size the size", [&](const auto& p) { return compress::lz4::decompress_block(p, data.size()); });
        check(block, data, "lz4 block, max_size 1 GiB", [](const auto& p) { return compress::lz4::decompress_block(p, size_t(1) << 30); });
    }
}

// 1 MiB of noise: the inputs are about as large as the output, so the
// guesses that scale with the input (flate, zlib and brotli 4 times, xz 8
// times) stay, within 8 times the input; an LZ4 block's room of max_size
// 1 GiB (256 times its input, 257 times its size on 34ecd489d) goes
TEST(CompressResultRoom_Tests, IncompressibleData) {
    every_format(noise(size_t(1) << 20));
}

// 1 MiB of text a few kilobytes compress: the doubling's room stays,
// within twice the size
TEST(CompressResultRoom_Tests, CompressibleData) {
    every_format(words(size_t(1) << 20));
}

// A short result keeps its room up to the floor of 4 KiB and 8 times its
// input: the first guesses of 128 KB and 192 KB go
TEST(CompressResultRoom_Tests, ShortAndEmptyResults) {
    every_format(std::string("a short text, a few dozen bytes"));
    every_format(noise(5000, 7));
    const auto empty = compress::flate::decompress(compress::flate::compress(view(std::string())));
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->size(), 0u);
    EXPECT_LE(empty->capacity(), bound(0, 0));
}

// The archives' reads size their result by the entry's stated size, grown
// by doubling up to it: within twice the size (the input is not counted:
// the room comes from the header, not from it), stored and compressed alike
TEST(CompressResultRoom_Tests, TheArchivesReads) {
    const std::string data = noise(size_t(3) << 19, 3), text_data = words(size_t(3) << 19);
    sgcl::io::buffer zb;
    {
        zip::writer w{sgcl::io::writer(zb)};
        ASSERT_TRUE(w.add(sgcl::string("noise"), view(data)));
        ASSERT_TRUE(w.add(sgcl::string("text"), view(text_data)));
        ASSERT_TRUE(w.close());
    }
    auto z = zip::archive::from(zb.data());
    ASSERT_TRUE(z);
    fits(z->read("noise"), data, 0, "zip, deflated noise");
    fits(z->read("text"), text_data, 0, "zip, deflated text");
    sgcl::io::buffer sb;
    {
        sevenzip::writer w(sb);
        w.add("noise", view(data));
        w.add("text", view(text_data));
        ASSERT_TRUE(w.close());
    }
    auto s = sevenzip::archive::from(sb.data());
    ASSERT_TRUE(s);
    fits(s->read("noise"), data, 0, "7z, noise");
    fits(s->read("text"), text_data, 0, "7z, text");
}

// An LZ4 block decompressed with a max_size of 1 GiB takes managed memory
// by what its input can make (255 bytes a byte, the room 256n + 64 with the
// decoder's slack), never by the max_size: per byte of data (n, the noise
// the block holds, its block a little longer), the room of 256 times the
// block and the result's own buffer once it is cut to its size, measured
// 258.0 bytes at n = 64 KiB and at 4n; the bound leaves 2 bytes for the
// vectors' size classes (Debug: managed memory is counted there)
TEST(CompressResultRoom_Tests, AnLz4BlockTakesMemoryByItsInput) {
    auto gen = [](size_t n) {
        return compress::lz4::compress_block(view(noise(n, unsigned(n))));
    };
    auto f = [](const sgcl::vector<std::byte>& block) {
        return compress::lz4::decompress_block(block, size_t(1) << 30).value();
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = size_t(64) << 10, .peak_per_unit = 260, .allocated_per_unit = 260, .which = memory_linearity::memory::managed});
}

// A one-shot zstd decompress with no limits passed gives a frame whose
// header's content size is believed (every size up to IngressReserve's
// slack of 64 KiB; past it, as far as 16 times the input's bytes from the
// frame on make it)
// a room of that size exactly, and a frame without a size the 64 KiB a
// growth takes at least while the output is not known (package 1313).
// Before, every frame took the 64 KiB room at least, a frame of 64 bytes
// as one of 60 000.
// The managed bytes a call allocates (Debug: counted there), a frame of k
// bytes: one array of the room of k and the decoder's 32 of slack, in the
// block of its size class (pitfall 21: measured 33 -> 48, 96 -> 96, 1 032
// -> 1 344, 5 032 -> 5 440, 60 032 -> 65 520 bytes; a third above
// the request and 32 bytes at most here) and 16 bytes of the array's
// header; the result's capacity after the call is that block. On the code
// before: 131 104 bytes allocated for a frame of 1 byte, 131 152 for 64.
// An unsized frame keeps the 64 KiB room, given back after the call to the
// bound of the tests above (DESIGN 1016)
TEST(CompressResultRoom_Tests, ASizedZstdFrameTakesItsSize) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug builds only";
    }
    for (size_t k : {size_t(1), size_t(64), size_t(1000), size_t(5000), size_t(60000)}) {
        for (const std::string& data : {words(k), noise(k, unsigned(k))}) {
            const auto frame = compress::zstd::compress(view(data));
            ASSERT_TRUE(compress::zstd::decompress(frame));   // the thread's scratch made
            sgcl::expected<sgcl::vector<std::byte>, compress::error> r;
            memory_meter m;
            r = compress::zstd::decompress(frame);
            m.stop();
            fits(r, data, frame.size(), "zstd, a sized frame");
            std::printf("zstd, a sized frame of %zu bytes (%zu packed): capacity %zu, managed allocated %zu\n", k, frame.size(),
                        size_t(r->capacity()), size_t(m.managed().allocated_bytes));
            const size_t block = (k + 32) + (k + 32) / 3 + 32;   // the room and the slack, in their size class
            EXPECT_LE(r->capacity(), block) << k;
            EXPECT_LE(m.managed().allocated_bytes, block + 16) << k << " bytes from a frame of " << frame.size();
        }
    }
    // a frame without its size: the 64 KiB room at least, given back after the call to the bound
    const std::string data = words(64);
    const auto unsized = compress::zstd::compress(view(data), {.content_size = false});
    memory_meter m;
    auto r = compress::zstd::decompress(unsized);
    m.stop();
    fits(r, data, unsized.size(), "zstd, no content size");
    EXPECT_GE(m.managed().allocated_bytes, size_t(64) << 10);
}
