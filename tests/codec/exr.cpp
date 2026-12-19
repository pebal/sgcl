//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: OpenEXR (exr.h). Every compression the module writes, scanlines
// and tiles, half and float, through the module and back (the lossless ones
// exact, the lossy ones as OpenEXR itself reads them); OpenEXR's own tools
// as the oracle: exrmetrics rewrites a file of the module in every
// compression and uncompressed (its own reading of the file), exrmaketiled
// tiles it (one level, mipmaps, ripmaps), exrmultipart puts it in a part,
// exrheader reads the header of the module's tiles;
// ImageIO (the float oracle) and ffmpeg read the module's files as the
// module does; the codecs' pieces (the predictor, RLE, the Huffman code of
// PIZ, its wavelet, B44's blocks, PXR24's rounding) on their own; malformed
// files at every byte, streams, sniffing, load and save.
#include <tests/codec/oracle.h>
#include <src/codec/detail/exr_codec.h>   // the layout of OpenEXR read (the library's, DESIGN 571)

#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace sgcl;
using codec::pixel_format;
using namespace codec_test;
using comp = codec::exr::compression;

namespace {
    std::string scratch(const std::string& name) {
        return (scratch_path("sgcl_codec_exr_tests") / name).string();
    }

    std::string save_bytes(const std::string& name, const vector<byte>& data) {
        const std::string path = scratch(name);
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        return path;
    }

    std::optional<vector<byte>> read_bytes(const std::string& path) {
        std::ifstream is(path, std::ios::binary);
        if (!is) {
            return std::nullopt;
        }
        std::string s((std::istreambuf_iterator<char>(is)), {});
        vector<byte> v(s.size());
        std::memcpy(v.data(), s.data(), s.size());
        return v;
    }

    std::string pixels_of(const codec::image& im) {
        return std::string(reinterpret_cast<const char*>(im.pixels().data()), im.pixels().size());
    }

    // a picture of light: smooth gradients, a few flat areas, noise, a value past white
    codec::image light(uint32_t w, uint32_t h, pixel_format f, uint32_t seed) {
        codec::image im(w, h, pixel_format::rgba_f32);
        std::mt19937 rng(seed);
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                float v[4];
                v[0] = float(x) / float(w) * 2.0f;
                v[1] = (y / 8) % 2 ? 0.25f : float(y) / float(h);
                v[2] = float(rng() % 1000) / 500.0f;
                v[3] = (x + y) % 5 == 0 ? 1.0f : float(rng() % 256) / 255.0f;
                if (x == 3 && y == 2) {
                    v[0] = 1000.0f;
                }
                std::memcpy(im.pixels().data() + (size_t(y) * w + x) * 16, v, 16);
            }
        }
        return im.convert(f);
    }

    bool have(const char* tool) {
        return have_program(tool);
    }

    // OpenEXR's own reading of a file: rewritten by exrmetrics uncompressed
    std::optional<vector<byte>> openexr_plain(const std::string& path, const std::string& name) {
        const std::string out = scratch(name + "_plain.exr");
        if (run_status("exrmetrics --convert -z none '" + path + "' -o '" + out + "'", convert_cap) != 0) {
            return std::nullopt;
        }
        return read_bytes(out);
    }

    std::optional<vector<byte>> openexr_convert(const std::string& path, const std::string& name, const char* compression) {
        const std::string out = scratch(name + "_" + compression + ".exr");
        if (run_status("exrmetrics --convert -z " + std::string(compression) + " '" + path + "' -o '" + out + "'", convert_cap) != 0) {
            return std::nullopt;
        }
        return read_bytes(out);
    }

    struct pieces {
        using families = sgcl::families<io::family::reader>;

        const vector<byte>* data;
        size_t step;
        size_t at = 0;

        expected<size_t, io::error> read(span<std::byte> b) {
            const size_t n = std::min({step, b.size(), data->size() - at});
            std::memcpy(b.data(), data->data() + at, n);
            at += n;
            return n;
        }
    };

    struct collect {
        using families = sgcl::families<io::family::writer>;

        std::string* out;

        expected<size_t, io::error> write(span<const std::byte> b) {
            out->append(reinterpret_cast<const char*>(b.data()), b.size());
            return b.size();
        }
    };

    constexpr comp Lossless[] = {comp::none, comp::rle, comp::zips, comp::zip, comp::piz};
    constexpr comp Written[] = {comp::none, comp::rle, comp::zips, comp::zip, comp::piz, comp::pxr24, comp::b44, comp::b44a};
    const char* name_of(comp c) {
        static const char* names[] = {"none", "rle", "zips", "zip", "piz", "pxr24", "b44", "b44a", "dwaa", "dwab"};
        return names[int(c)];
    }
}

TEST(CodecExrPieces, PredictorAndRle) {
    std::mt19937 rng(1);
    for (size_t n : {0u, 1u, 2u, 3u, 127u, 128u, 129u, 1000u}) {
        std::vector<uint8_t> raw(n), tmp(n), back(n), packed(n + n / 127 + 2);
        for (size_t i = 0; i < n; ++i) {
            raw[i] = rng() % 3 ? uint8_t(i / 50) : uint8_t(rng());
        }
        codec::detail::openexr::predict_and_split(raw.data(), n, tmp.data());
        std::vector<uint8_t> t2 = tmp;
        codec::detail::openexr::unpredict_and_join(t2.data(), n, back.data());
        ASSERT_EQ(back, raw) << n;
        const size_t m = codec::detail::openexr::rle_encode(tmp.data(), n, packed.data());
        std::vector<uint8_t> out(n);
        ASSERT_TRUE(codec::detail::openexr::rle_decode(packed.data(), m, out.data(), n)) << n;
        ASSERT_EQ(out, tmp) << n;
    }
    // a run of 300 equal bytes: runs of 128 at most
    std::vector<uint8_t> same(300, 7), packed(400), out(300);
    const size_t m = codec::detail::openexr::rle_encode(same.data(), 300, packed.data());
    EXPECT_EQ(m, 6u);
    EXPECT_TRUE(codec::detail::openexr::rle_decode(packed.data(), m, out.data(), 300));
    EXPECT_FALSE(codec::detail::openexr::rle_decode(packed.data(), m, out.data(), 299));   // past the room
    EXPECT_FALSE(codec::detail::openexr::rle_decode(packed.data(), m - 1, out.data(), 300));   // short
}

TEST(CodecExrPieces, HuffmanBothWays) {
    std::mt19937 rng(2);
    for (int round = 0; round < 40; ++round) {
        const size_t n = round == 0 ? 1 : size_t(rng() % 20000);
        std::vector<uint16_t> raw(n);
        const int kind = round % 4;
        for (size_t i = 0; i < n; ++i) {
            raw[i] = kind == 0 ? uint16_t(rng()) : kind == 1 ? uint16_t(rng() % 7) : kind == 2 ? uint16_t(i / 300) : uint16_t(65535 - rng() % 3);
        }
        std::vector<uint8_t> packed;
        codec::detail::openexr::huf_compress(raw.data(), n, packed);
        std::vector<uint16_t> back(n);
        ASSERT_TRUE(codec::detail::openexr::huf_uncompress(packed.data(), packed.size(), back.data(), n)) << round;
        ASSERT_EQ(back, raw) << round;
        if (n > 0) {
            std::vector<uint16_t> fewer(n - 1);
            EXPECT_FALSE(codec::detail::openexr::huf_uncompress(packed.data(), packed.size(), fewer.data(), n - 1)) << round;
        }
    }
    // bad headers
    std::vector<uint8_t> bad(24, 0);
    std::vector<uint16_t> out(4);
    bad[4] = 0xff;
    bad[5] = 0xff;
    bad[6] = 0x02;   // iM past 65536
    EXPECT_FALSE(codec::detail::openexr::huf_uncompress(bad.data(), bad.size(), out.data(), 4));
    EXPECT_FALSE(codec::detail::openexr::huf_uncompress(bad.data(), 10, out.data(), 4));
}

// hufCompress's nBits is 32 bits: a code of more bits was written with its
// count cut. Past st.most_bits (2^32 - 1, less here) huf_compress and
// piz_encode refuse, out as it was, and the encoder keeps the block raw
TEST(CodecExrPieces, HuffmanPastItsBitCount) {
    std::mt19937 rng(8);
    std::vector<uint16_t> raw(3000);
    for (auto& v : raw) {
        v = uint16_t(rng() % 300);
    }
    codec::detail::openexr::HufEncodeState st;
    EXPECT_EQ(st.most_bits, uint64_t(UINT32_MAX));
    std::vector<uint8_t> whole;
    ASSERT_TRUE(codec::detail::openexr::huf_compress(raw.data(), raw.size(), whole, st));
    const uint64_t nbits = uint64_t(whole[12]) | uint64_t(whole[13]) << 8 | uint64_t(whole[14]) << 16 | uint64_t(whole[15]) << 24;
    ASSERT_GT(nbits, 0u);
    // exactly the bits allowed: written, the same bytes
    st.most_bits = nbits;
    std::vector<uint8_t> exact = {1, 2, 3};
    ASSERT_TRUE(codec::detail::openexr::huf_compress(raw.data(), raw.size(), exact, st));
    EXPECT_EQ(std::vector<uint8_t>(exact.begin() + 3, exact.end()), whole);
    // a bit fewer: refused, out as it was, the state fit for the next block
    st.most_bits = nbits - 1;
    std::vector<uint8_t> refused = {1, 2, 3};
    EXPECT_FALSE(codec::detail::openexr::huf_compress(raw.data(), raw.size(), refused, st));
    EXPECT_EQ(refused, (std::vector<uint8_t>{1, 2, 3}));
    st.most_bits = UINT32_MAX;
    std::vector<uint8_t> again;
    ASSERT_TRUE(codec::detail::openexr::huf_compress(raw.data(), raw.size(), again, st));
    EXPECT_EQ(again, whole);
    std::vector<uint16_t> back(raw.size());
    ASSERT_TRUE(codec::detail::openexr::huf_uncompress(again.data(), again.size(), back.data(), back.size()));
    EXPECT_EQ(back, raw);
    // PIZ over it: refused whole, out as it was
    const std::vector<codec::detail::openexr::BlockChannel> ch = {{1, false, 1, 1, 100, 30}};
    std::vector<uint16_t> words = raw;
    std::vector<uint8_t> piz = {9};
    st.most_bits = 10;
    EXPECT_FALSE(codec::detail::openexr::piz_encode(words.data(), words.size(), ch, piz, st));
    EXPECT_EQ(piz, (std::vector<uint8_t>{9}));
}

TEST(CodecExrPieces, WaveletBothWays) {
    std::mt19937 rng(3);
    for (auto [nx, ny] : {std::pair<size_t, size_t>{1, 1}, {2, 2}, {3, 5}, {64, 32}, {65, 33}, {100, 7}, {7, 100}}) {
        for (uint16_t mx : {uint16_t(1000), uint16_t(60000)}) {
            std::vector<uint16_t> v(nx * ny * 2);
            for (auto& x : v) {
                x = uint16_t(rng() % (uint32_t(mx) + 1));
            }
            std::vector<uint16_t> w = v;
            for (size_t j = 0; j < 2; ++j) {
                codec::detail::openexr::wav2_encode(w.data() + j, nx, 2, ny, nx * 2, mx);
            }
            for (size_t j = 0; j < 2; ++j) {
                codec::detail::openexr::wav2_decode(w.data() + j, nx, 2, ny, nx * 2, mx);
            }
            ASSERT_EQ(w, v) << nx << "x" << ny << " " << mx;
        }
    }
}

TEST(CodecExrPieces, B44Blocks) {
    // a flat block in 3 bytes (B44A), the 14-byte form otherwise; values
    // back within the block's step, the largest exact
    uint16_t flat[16];
    for (auto& v : flat) {
        v = 0x3c00;
    }
    uint8_t b[14];
    EXPECT_EQ(codec::detail::openexr::b44_pack(flat, b, true, true), 3u);
    uint16_t s[16];
    codec::detail::openexr::b44_unpack3(b, s);
    EXPECT_EQ(s[15], 0x3c00);
    EXPECT_EQ(codec::detail::openexr::b44_pack(flat, b, false, true), 14u);
    codec::detail::openexr::b44_unpack14(b, s);
    EXPECT_EQ(s[7], 0x3c00);
    std::mt19937 rng(4);
    for (int k = 0; k < 2000; ++k) {
        uint16_t in[16];
        for (auto& v : in) {
            v = codec::detail::float_to_half(float(rng() % 10000) / 1000.0f);   // one sign: the step is the block's range
        }
        codec::detail::openexr::b44_pack(in, b, false, true);
        codec::detail::openexr::b44_unpack14(b, s);
        // in the order of the halves' bits (as B44 sees them), each within
        // half a step of the block's shift, the largest exact
        auto ordered = [](uint16_t h) { return (h & 0x8000) ? int(uint16_t(~h)) : int(h | 0x8000); };
        const int shift = b[2] >> 2;
        int most = 0;
        for (int i = 0; i < 16; ++i) {
            most = std::max(most, ordered(in[i]));
        }
        for (int i = 0; i < 16; ++i) {
            ASSERT_LE(std::abs(ordered(s[i]) - ordered(in[i])), shift ? 1 << (shift - 1) : 0) << k << " " << i;
            if (ordered(in[i]) == most) {
                ASSERT_EQ(s[i], in[i]) << k;
            }
        }
    }
}

// A flat (3-byte) block is any whose third byte is 52 or more (a shift of
// 13 or more, as OpenEXR's B44 reads it), not only 0xfc: a block of 0xd0
// was read as 14 bytes, out of step with every block after it
TEST(CodecExrPieces, B44FlatBlockByItsShift) {
    const std::vector<codec::detail::openexr::BlockChannel> ch = {{1, false, 1, 1, 8, 4}};   // HALF, two 4 × 4 blocks
    for (uint8_t third : {uint8_t(0x34), uint8_t(0xd0), uint8_t(0xfc), uint8_t(0xff)}) {
        const uint8_t data[6] = {0xbc, 0x00, third, 0xc0, 0x00, 0xfc};   // 1.0 (0x3c00), then 2.0 (0x4000)
        uint16_t words[32] = {};
        ASSERT_TRUE(codec::detail::openexr::b44_decode(data, sizeof(data), ch, words)) << int(third);
        for (size_t y = 0; y < 4; ++y) {
            for (size_t x = 0; x < 8; ++x) {
                ASSERT_EQ(words[y * 8 + x], x < 4 ? 0x3c00 : 0x4000) << int(third) << " " << x << "," << y;
            }
        }
    }
    // under 52 a block is 14 bytes: 6 bytes are too few
    const uint8_t short_block[6] = {0xbc, 0x00, 0x33, 0xc0, 0x00, 0xfc};
    uint16_t words[32] = {};
    EXPECT_FALSE(codec::detail::openexr::b44_decode(short_block, sizeof(short_block), ch, words));
}

TEST(CodecExrPieces, Pxr24Rounding) {
    using codec::detail::openexr::float_to_float24;
    EXPECT_EQ(float_to_float24(std::bit_cast<uint32_t>(1.0f)), 0x3f8000u);
    EXPECT_EQ(float_to_float24(0x3f800080u), 0x3f8001u);   // the half rounds up
    EXPECT_EQ(float_to_float24(0x3f80007fu), 0x3f8000u);
    EXPECT_EQ(float_to_float24(0x7f800000u), 0x7f8000u);   // infinity
    EXPECT_NE(float_to_float24(0x7f800001u) & 0x7fffu, 0u);   // a NaN stays one
    EXPECT_EQ(float_to_float24(0x7f7fffffu), 0x7f7fffu);   // truncated where rounding makes an infinity
    EXPECT_EQ(float_to_float24(0x80000000u), 0x800000u);
}

TEST(CodecExr, RoundTripEveryCompression) {
    for (bool tiled : {false, true}) {
        for (pixel_format f : {pixel_format::rgb_f16, pixel_format::rgba_f16, pixel_format::rgb_f32, pixel_format::rgba_f32}) {
            const codec::image im = light(77, 45, f, uint32_t(f) * 3 + tiled);
            for (comp c : Written) {
                for (uint32_t tile : tiled ? std::vector<uint32_t>{7, 64} : std::vector<uint32_t>{64}) {
                    auto file = codec::exr::encode(im, {.compression = c, .tiled = tiled, .tile_size = tile});
                    ASSERT_TRUE(file) << name_of(c);
                    auto back = codec::exr::decode(*file);
                    ASSERT_TRUE(back) << name_of(c) << " " << back.error().message().c_str();
                    ASSERT_EQ(back->format(), f) << name_of(c);
                    ASSERT_EQ(back->width(), 77u);
                    const bool lossy = (c == comp::pxr24 && !codec::detail::half(f)) || ((c == comp::b44 || c == comp::b44a) && codec::detail::half(f));
                    if (!lossy) {
                        ASSERT_EQ(pixels_of(*back), pixels_of(im)) << name_of(c) << " tiled " << tiled << " " << int(f);
                    }
                    // what is read writes back the same (B44 and PXR24 are
                    // stable on what they made)
                    auto again = codec::exr::decode(*codec::exr::encode(*back, {.compression = c, .tiled = tiled, .tile_size = tile}));
                    ASSERT_TRUE(again);
                    if (c != comp::b44 && c != comp::b44a) {
                        ASSERT_EQ(pixels_of(*again), pixels_of(*back)) << name_of(c);
                    }
                }
            }
        }
    }
}

// The bytes after the offset table hold the window's samples at 2048 to
// one at the most (DESIGN 561 (3), fix-mem-pa): pages of zeros, the most
// any compression packs (ZIP about 1000 to one, PXR24 of FLOAT about 1380),
// 1024 x 1024 in each format and compression, in lines and in tiles, read
// as they were written
TEST(CodecExr, ZerosReadInEveryCompression) {
    for (bool tiled : {false, true}) {
        for (pixel_format f : {pixel_format::rgba_f16, pixel_format::rgba_f32}) {
            codec::image im(1024, 1024, f);
            std::memset(im.pixels().data(), 0, im.pixels().size());
            for (comp c : Written) {
                auto file = codec::exr::encode(im, {.compression = c, .tiled = tiled});
                ASSERT_TRUE(file) << name_of(c);
                auto back = codec::exr::decode(*file);
                ASSERT_TRUE(back) << name_of(c) << " tiled " << tiled << " " << int(f) << ": " << back.error().message().c_str();
                EXPECT_EQ(pixels_of(*back), pixels_of(im)) << name_of(c) << " tiled " << tiled << " " << int(f);
            }
        }
    }
}

// OpenEXR reads a block's data size as a signed 32-bit int: a block past
// 2^31 - 1 bytes was written with its size cut. A limit set small through
// the encoder's test hook stands for it: a raw block past it refused, a
// compressed one under it written
TEST(CodecExr, BlockPastItsSizeFieldIsRefused) {
    EXPECT_EQ(codec::detail::ExrBlockMax, 0x7FFFFFFFu);
    // 64 pixels of 4 HALF channels: a line is 512 bytes; NONE's block is
    // one line, ZIP's 16 (8192 bytes raw, two channels of noise in it:
    // packed, far more than 100)
    const codec::image noisy = light(64, 64, pixel_format::rgba_f16, 5);
    for (auto [c, limit] : {std::pair{comp::none, size_t(511)}, std::pair{comp::zip, size_t(100)}}) {
        vector<byte> out;
        codec::detail::VectorSink vs{out, nullopt};
        EXPECT_FALSE(codec::detail::exr_encode(noisy, {.compression = c}, vs, limit)) << name_of(c);
        ASSERT_TRUE(vs.failure);
        EXPECT_EQ(vs.failure->code(), codec::errc::invalid_argument);
        EXPECT_EQ(out.size(), 0u);
    }
    // flat: ZIP makes its blocks small, under the limit, though raw they pass it
    const codec::image flat(64, 64, pixel_format::rgba_f16);
    vector<byte> out;
    codec::detail::VectorSink vs{out, nullopt};
    ASSERT_TRUE(codec::detail::exr_encode(flat, {.compression = comp::zip}, vs, 1000));
    auto back = codec::exr::decode(out);
    ASSERT_TRUE(back);
    EXPECT_EQ(pixels_of(*back), pixels_of(flat));
    // the limit itself: raw blocks (NONE: one line, 512 bytes) of exactly it written
    vector<byte> exact;
    codec::detail::VectorSink es{exact, nullopt};
    EXPECT_TRUE(codec::detail::exr_encode(noisy, {.compression = comp::none}, es, 64 * 4 * 2));
    EXPECT_EQ(pixels_of(*codec::exr::decode(exact)), pixels_of(noisy.convert(pixel_format::rgba_f16)));
}

TEST(CodecExr, IntegerImagesAsHalfLight) {
    codec::image eight(30, 20, pixel_format::rgba8);
    std::mt19937 rng(8);
    for (byte& b : eight.pixels()) {
        b = byte(rng());
    }
    auto back = codec::exr::decode(codec::exr::encode(eight).value());
    ASSERT_TRUE(back);
    EXPECT_EQ(back->format(), pixel_format::rgba_f16);
    EXPECT_EQ(pixels_of(*back), pixels_of(eight.convert(pixel_format::rgba_f16)));
    EXPECT_EQ(pixels_of(codec::exr::decode(codec::exr::encode(eight).value(), {.want = pixel_format::rgba8}).value()), pixels_of(eight));
    codec::image gray(9, 9, pixel_format::gray16);
    auto g = codec::exr::decode(codec::exr::encode(gray).value());
    ASSERT_TRUE(g);
    EXPECT_EQ(g->format(), pixel_format::rgb_f16);
}

TEST(CodecExr, OpenExrReadsOursAsWeDo) {
    if (!have("exrmetrics")) {
        GTEST_SKIP() << "no exrmetrics (OpenEXR's tools)";
    }
    for (bool tiled : {false, true}) {
        for (pixel_format f : {pixel_format::rgba_f16, pixel_format::rgb_f32}) {
            const codec::image im = light(101, 67, f, 11 + uint32_t(f));
            for (comp c : Written) {
                const std::string name = std::string("ours_") + name_of(c) + (tiled ? "_t" : "_s") + std::to_string(int(f));
                const vector<byte> file = codec::exr::encode(im, {.compression = c, .tiled = tiled, .tile_size = 32}).value();
                const std::string path = save_bytes(name + ".exr", file);
                auto plain = openexr_plain(path, name);
                ASSERT_TRUE(plain) << "OpenEXR refuses " << name;
                auto theirs = codec::exr::decode(*plain);
                ASSERT_TRUE(theirs) << name;
                auto ours = codec::exr::decode(file);
                ASSERT_TRUE(ours);
                ASSERT_EQ(pixels_of(*theirs), pixels_of(*ours)) << name;
            }
        }
    }
}

TEST(CodecExr, WeReadOpenExrsFiles) {
    if (!have("exrmetrics")) {
        GTEST_SKIP() << "no exrmetrics (OpenEXR's tools)";
    }
    for (pixel_format f : {pixel_format::rgba_f16, pixel_format::rgb_f32, pixel_format::rgba_f32}) {
        const codec::image im = light(130, 75, f, 21 + uint32_t(f));
        const std::string src = save_bytes("src_" + std::to_string(int(f)) + ".exr", codec::exr::encode(im, {.compression = comp::none}).value());
        for (const char* c : {"none", "rle", "zips", "zip", "piz", "pxr24", "b44", "b44a"}) {
            const std::string name = "theirs_" + std::string(c) + std::to_string(int(f));
            auto file = openexr_convert(src, name, c);
            ASSERT_TRUE(file) << c;
            auto ours = codec::exr::decode(*file);
            ASSERT_TRUE(ours) << c << " " << ours.error().message().c_str();
            // OpenEXR's reading of its own file, uncompressed
            const std::string path = scratch(name + "_" + c + ".exr");
            auto plain = openexr_plain(path, name + "_back");
            ASSERT_TRUE(plain);
            ASSERT_EQ(pixels_of(*ours), pixels_of(codec::exr::decode(*plain).value())) << c << " " << int(f);
            const bool lossy = (std::string(c) == "pxr24" && f != pixel_format::rgba_f16) || (std::string(c).rfind("b44", 0) == 0 && f == pixel_format::rgba_f16);
            if (!lossy) {
                ASSERT_EQ(pixels_of(*ours), pixels_of(im)) << c;
            }
        }
    }
}

TEST(CodecExr, TiledAndLevelsOfOpenExr) {
    if (!have("exrmaketiled")) {
        GTEST_SKIP() << "no exrmaketiled (OpenEXR's tools)";
    }
    const codec::image im = light(150, 90, pixel_format::rgba_f16, 31);
    const std::string src = save_bytes("tiles_src.exr", codec::exr::encode(im, {.compression = comp::none}).value());
    for (const char* mode : {"-o", "-m", "-r"}) {
        for (const char* c : {"none", "zip", "piz", "b44a"}) {
            const std::string out = scratch(std::string("tiled") + mode + c + ".exr");
            ASSERT_EQ(run_status("exrmaketiled " + std::string(mode) + " -t 32 48 -z " + c + " '" + src + "' '" + out + "'", convert_cap), 0);
            auto file = read_bytes(out);
            ASSERT_TRUE(file);
            auto ours = codec::exr::decode(*file);
            ASSERT_TRUE(ours) << mode << " " << c << " " << ours.error().message().c_str();
            ASSERT_EQ(ours->width(), 150u);
            if (std::string(c) != "b44a") {
                ASSERT_EQ(pixels_of(*ours), pixels_of(im)) << mode << " " << c;
            }
        }
    }
}

TEST(CodecExr, MultiPartFirstImage) {
    if (!have("exrmultipart")) {
        GTEST_SKIP() << "no exrmultipart (OpenEXR's tools)";
    }
    const codec::image a = light(40, 30, pixel_format::rgba_f16, 41), b = light(40, 30, pixel_format::rgb_f32, 42);   // the parts' display windows alike
    const std::string pa = save_bytes("part_a.exr", codec::exr::encode(a, {.compression = comp::piz}).value());
    const std::string pb = save_bytes("part_b.exr", codec::exr::encode(b).value());
    const std::string out = scratch("multi.exr");
    ASSERT_EQ(run_status("exrmultipart -combine -i '" + pa + "' '" + pb + "' -o '" + out + "'", convert_cap), 0);
    auto file = read_bytes(out);
    ASSERT_TRUE(file);
    auto ours = codec::exr::decode(*file);
    ASSERT_TRUE(ours) << ours.error().message().c_str();
    EXPECT_EQ(pixels_of(*ours), pixels_of(a));
}

TEST(CodecExr, ImageIOAndFfmpegReadOurs) {
    const std::string& exe = float_oracle();
    for (comp c : Written) {
        // what the module reads of its file (B44 is lossy) is what they read
        const codec::image original = light(33, 21, pixel_format::rgba_f16, 51);
        const vector<byte> file = codec::exr::encode(original, {.compression = c}).value();
        const codec::image im = codec::exr::decode(file).value();
        const std::string path = save_bytes(std::string("imageio_") + name_of(c) + ".exr", file);
        // ImageIO (macOS 26) reads the last 4 × 4 blocks of a B44A channel
        // wrong where OpenEXR, ffmpeg and the module agree: held to ffmpeg alone there
        if (!exe.empty() && c != comp::b44a) {
            auto out = run_text("'" + exe + "' float '" + path + "'");
            ASSERT_TRUE(out) << name_of(c);
            const size_t head = out->find('\n') + 1;
            ASSERT_EQ(out->substr(0, head), "33 21\n");
            for (size_t i = 0; i < size_t(33) * 21; ++i) {
                float v[4];
                std::memcpy(v, out->data() + head + 16 * i, 16);
                uint16_t mine[4];
                std::memcpy(mine, im.pixels().data() + 8 * i, 8);
                const float alpha = codec::detail::half_to_float(mine[3]);
                ASSERT_NEAR(v[3], alpha, 1e-6f) << i;
                for (int k = 0; k < 3; ++k) {
                    // premultiplied, as a bitmap context holds it
                    ASSERT_NEAR(v[k], codec::detail::half_to_float(mine[k]) * alpha, 1e-3f * std::max(1.0f, std::fabs(v[k]))) << name_of(c) << " " << i;
                }
            }
        }
        if (have("ffmpeg")) {
            // its own halves, planar (its floats go through a scaler that clamps)
            auto out = run_text("ffmpeg -v error -i '" + path + "' -f rawvideo -pix_fmt gbrapf16le -");
            ASSERT_TRUE(out) << name_of(c);
            ASSERT_EQ(out->size(), size_t(33) * 21 * 8);
            const size_t plane = size_t(33) * 21;
            for (size_t i = 0; i < plane; ++i) {
                uint16_t mine[4], g, b, r, a;
                std::memcpy(mine, im.pixels().data() + 8 * i, 8);
                std::memcpy(&g, out->data() + 2 * i, 2);
                std::memcpy(&b, out->data() + 2 * (plane + i), 2);
                std::memcpy(&r, out->data() + 2 * (2 * plane + i), 2);
                std::memcpy(&a, out->data() + 2 * (3 * plane + i), 2);
                ASSERT_EQ(r, mine[0]) << name_of(c) << " " << i;
                ASSERT_EQ(g, mine[1]);
                ASSERT_EQ(b, mine[2]);
                ASSERT_EQ(a, mine[3]);
            }
        }
    }
}

TEST(CodecExr, ImageIOsFile) {
    const std::string& exe = float_oracle();
    if (exe.empty()) {
        GTEST_SKIP() << "no ImageIO";
    }
    // a PNG through ImageIO's OpenEXR encoder, read as ImageIO reads it
    codec::image picture(45, 28, pixel_format::rgb8);
    std::mt19937 rng(61);
    for (byte& b : picture.pixels()) {
        b = byte(rng());
    }
    const std::string png = save_bytes("for_imageio.png", codec::png::encode(picture));
    const std::string out = scratch("by_imageio.exr");
    ASSERT_EQ(run_status("'" + exe + "' make '" + png + "' '" + out + "' com.ilm.openexr-image", convert_cap), 0);
    auto file = read_bytes(out);
    ASSERT_TRUE(file);
    auto ours = codec::exr::decode(*file, {.want = pixel_format::rgba_f32});
    ASSERT_TRUE(ours) << ours.error().message().c_str();
    auto theirs = run_text("'" + exe + "' float '" + out + "'");
    ASSERT_TRUE(theirs);
    const size_t head = theirs->find('\n') + 1;
    ASSERT_EQ(theirs->size() - head, ours->pixels().size());
    for (size_t i = 0; i < ours->pixels().size() / 4; ++i) {
        float a, b;
        std::memcpy(&a, theirs->data() + head + 4 * i, 4);
        std::memcpy(&b, ours->pixels().data() + 4 * i, 4);
        ASSERT_NEAR(a, b, 1e-6f) << i;
    }
}

TEST(CodecExr, ChannelsOfOtherNames) {
    if (!have("exrmetrics")) {
        GTEST_SKIP() << "no exrmetrics";
    }
    // handmade headers: Y alone, a layer, a UINT channel; a file of the
    // module's with its channel names changed (same lengths)
    const codec::image im = light(10, 6, pixel_format::rgb_f16, 71);
    vector<byte> file = codec::exr::encode(im, {.compression = comp::none}).value();
    auto rename = [&](const vector<byte>& f, const std::string& from, const std::string& to) {
        vector<byte> g = f;
        std::string s(reinterpret_cast<const char*>(g.data()), g.size());
        const size_t at = s.find(from);
        EXPECT_NE(at, std::string::npos);
        std::memcpy(g.data() + at, to.data(), to.size());
        return g;
    };
    // channels B G R renamed Y, U, V: only Y read, as gray
    vector<byte> gray = rename(rename(rename(file, std::string("B\0\1", 3), std::string("U\0\1", 3)), std::string("G\0\1", 3), std::string("V\0\1", 3)),
                               std::string("R\0\1", 3), std::string("Y\0\1", 3));
    auto g = codec::exr::decode(gray);
    ASSERT_TRUE(g) << g.error().message().c_str();
    EXPECT_EQ(g->format(), pixel_format::rgb_f16);
    uint16_t px[3];
    std::memcpy(px, g->pixels().data(), 6);
    EXPECT_EQ(px[0], px[1]);
    EXPECT_EQ(px[1], px[2]);
    // none of R, G, B, Y: unsupported
    vector<byte> none = rename(gray, std::string("Y\0\1", 3), std::string("Z\0\1", 3));
    EXPECT_EQ(codec::exr::decode(none).error().code(), codec::errc::unsupported);
}

TEST(CodecExr, StreamsSniffAndFiles) {
    const codec::image im = light(64, 40, pixel_format::rgba_f16, 81);
    const vector<byte> file = codec::exr::encode(im).value();
    EXPECT_EQ(codec::sniff(file), codec::format::exr);
    for (size_t step : {1u, 7u, 4096u, 1u << 20}) {
        tracked_ptr<pieces> p = make_tracked<pieces>(&file, step);
        auto r = codec::exr::decode(io::reader(p));
        ASSERT_TRUE(r);
        EXPECT_EQ(pixels_of(*r), pixels_of(im));
        tracked_ptr<pieces> q = make_tracked<pieces>(&file, step);
        auto d = codec::decode(io::reader(q));
        ASSERT_TRUE(d);
        EXPECT_EQ(pixels_of(*d), pixels_of(im));
    }
    EXPECT_EQ(pixels_of(codec::decode(file).value()), pixels_of(im));
    std::string written;
    tracked_ptr<collect> c = make_tracked<collect>(&written);
    ASSERT_TRUE(codec::exr::encode(im, io::writer(c)));
    EXPECT_EQ(written, std::string(reinterpret_cast<const char*>(file.data()), file.size()));
    const std::string path = scratch("saved.exr");
    ASSERT_TRUE(im.save(path.c_str()));
    EXPECT_EQ(pixels_of(codec::load(path.c_str()).value()), pixels_of(im));
    EXPECT_TRUE(codec::exr::encode(im, {.compression = comp::dwaa}));
    EXPECT_EQ(codec::exr::encode(im, {.compression = comp(42)}).error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::exr::encode(im, {.tiled = true, .tile_size = 0}).error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::exr::decode(file, {.want = pixel_format(200)}).error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::exr::decode(file, {.limits = {.max_pixels = 100}}).error().code(), codec::errc::too_large);
}

TEST(CodecExr, MalformedAtEveryByte) {
    for (comp c : {comp::zip, comp::piz, comp::rle, comp::b44a, comp::pxr24}) {
        for (bool tiled : {false, true}) {
            const codec::image im = light(20, 35, pixel_format::rgba_f16, 91);
            const vector<byte> file = codec::exr::encode(im, {.compression = c, .tiled = tiled, .tile_size = 16}).value();
            // every truncation fails
            for (size_t n = 0; n < file.size(); n += 1 + n / 64) {
                vector<byte> cut(file.begin(), file.begin() + ptrdiff_t(n));
                ASSERT_FALSE(codec::exr::decode(cut)) << name_of(c) << " " << n;
            }
            // every byte changed: an error or an image, never a crash
            std::mt19937 rng{uint32_t(c)};
            for (size_t i = 0; i < file.size(); i += 1 + i / 128) {
                vector<byte> bad = file;
                bad[i] = byte(uint8_t(bad[i]) ^ uint8_t(1 + rng() % 255));
                auto r = codec::exr::decode(bad);
                (void)r;
            }
        }
    }
    EXPECT_EQ(codec::exr::decode(vector<byte>{}).error().code(), codec::errc::unexpected_end);
    vector<byte> magic = codec::exr::encode(light(4, 4, pixel_format::rgb_f16, 1)).value();
    magic[0] = byte(0);
    EXPECT_EQ(codec::exr::decode(magic).error().code(), codec::errc::corrupt);
    vector<byte> deep = codec::exr::encode(light(4, 4, pixel_format::rgb_f16, 1)).value();
    deep[5] = byte(uint8_t(deep[5]) | 0x08);
    EXPECT_EQ(codec::exr::decode(deep).error().code(), codec::errc::unsupported);
}

// The tiled form as exr/encode.md says it is written: tiles of
// o.tile_size x o.tile_size of one level. OpenEXR's exrheader reads the
// header the module writes: the tiled flag of the version field (0x200),
// the tiles attribute, "single level" of the size asked, the compression;
// a file of scanlines has neither the flag nor the attribute. Every
// compression the module writes, tiles of 7 (none of the sides a multiple)
// and of 64 (larger than the image's height); OpenEXR's reading of the
// tiles of 7, rewritten uncompressed by exrmetrics, is the module's. About
// 40 runs of OpenEXR's tools
TEST(CodecExr, TilesAsExrheaderReadsThem) {
    if (!have("exrheader") || !have("exrmetrics")) {
        GTEST_SKIP() << "no exrheader or exrmetrics (OpenEXR's tools): the tiles' header unread";
    }
    const codec::image im = light(101, 45, pixel_format::rgba_f16, 61);
    int capped = 0;
    for (comp c : {comp::none, comp::rle, comp::zips, comp::zip, comp::piz, comp::pxr24, comp::b44, comp::b44a, comp::dwaa, comp::dwab}) {
        for (uint32_t tile : {0u, 7u, 64u}) {
            const std::string name = std::string("header_") + name_of(c) + "_" + std::to_string(tile);
            const vector<byte> file = codec::exr::encode(im, {.compression = c, .tiled = tile != 0, .tile_size = tile ? tile : 64}).value();
            const std::string path = save_bytes(name + ".exr", file);
            const capped_run h = run_capped("exrheader '" + path + "'");
            capped += h.capped ? 1 : 0;
            ASSERT_EQ(h.status, 0) << name << ": " << h.err;
            EXPECT_NE(h.out.find(std::string("compression (type compression): ") + name_of(c) + ":"), std::string::npos) << name << "\n" << h.out;
            if (tile) {
                EXPECT_NE(h.out.find("file format version: 2, flags 0x200\n"), std::string::npos) << name << "\n" << h.out;
                const std::string tiles = "tiles (type tiledesc):\n    single level\n    tile size " + std::to_string(tile) + " by " + std::to_string(tile) + " pixels\n";
                EXPECT_NE(h.out.find(tiles), std::string::npos) << name << "\n" << h.out;
            } else {
                EXPECT_NE(h.out.find("file format version: 2, flags 0x0\n"), std::string::npos) << name << "\n" << h.out;
                EXPECT_EQ(h.out.find("tiles (type tiledesc)"), std::string::npos) << name;
            }
            if (tile == 7 && c != comp::dwaa && c != comp::dwab) {   // DWA's decoders agree within its loss (CodecExrDwa), not bit for bit
                auto plain = openexr_plain(path, name);
                ASSERT_TRUE(plain) << "OpenEXR refuses " << name;
                auto theirs = codec::exr::decode(*plain);
                ASSERT_TRUE(theirs) << name;
                EXPECT_EQ(pixels_of(*theirs), pixels_of(codec::exr::decode(file).value())) << name;
            }
        }
    }
    EXPECT_EQ(capped, 0);
}
