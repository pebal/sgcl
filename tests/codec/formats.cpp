//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: BMP, TIFF, ICO/CUR, QOI and Netpbm (bmp.h, tiff.h, ico.h, qoi.h,
// pnm.h). Every pixel format through each encoder and back through the
// module's decoder, and through ffmpeg's (Homebrew's, the tests' oracle of
// these formats; ImageIO, through the HEIF oracle, for what ffmpeg reads
// wrong: tiled TIFF); files that ffmpeg writes (every TIFF compression, BMP,
// QOI, PAM, PGM, PBM, ICO) decoded as ffmpeg decodes them; BMP's palettes
// of 1 to 8 bits, RLE4 and RLE8, bit fields, the core header, top-down rows
// and alpha made here; TIFF's tiles, planes, 16 bits, palette, bilevel,
// WhiteIsZero, associated alpha and JPEG made here; sniffing, load and
// save; streams; truncated and malformed files and the limits; every
// Netpbm form, an ICO of several entries and a CUR read by ffmpeg, and a
// TIFF of several pages by libtiff's tiffinfo and tiffcp.
#include <tests/codec/oracle.h>
#include <tests/expected_access.h>
#include <src/codec/detail/tiff_codec.h>   // the TIFF encoder and its codecs (the library's, DESIGN 571)
#include <src/codec/detail/ico_codec.h>
#include <src/codec/detail/input.h>   // output_made
#include <tests/common/own_new_probe.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace sgcl;
using codec::pixel_format;
using namespace codec_test;

namespace {
    std::string scratch(const std::string& name) {
        return (scratch_path("sgcl_codec_formats_tests") / name).string();
    }

    std::string save_bytes(const std::string& name, const vector<byte>& data) {
        const std::string path = scratch(name);
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        return path;
    }

    std::string save_text(const std::string& name, const std::string& data) {
        const std::string path = scratch(name);
        std::ofstream(path, std::ios::binary).write(data.data(), std::streamsize(data.size()));
        return path;
    }

    vector<byte> bytes_of(const std::string& s) {
        vector<byte> v(s.size());
        std::memcpy(v.data(), s.data(), s.size());
        return v;
    }

    std::string rgba8(const codec::image& im) {
        codec::image c = im.convert(pixel_format::rgba8);
        return std::string(reinterpret_cast<const char*>(c.pixels().data()), c.pixels().size());
    }

    std::string pixels_of(const codec::image& im) {
        return std::string(reinterpret_cast<const char*>(im.pixels().data()), im.pixels().size());
    }

    bool have_ffmpeg() {
        static const bool yes = have_program("ffmpeg");
        return yes;
    }

    // ffmpeg's pixels of a file's first image, RGBA of 8 bits (of 16,
    // little-endian, as the module's 16-bit channels on this machine, when
    // asked); "" when it refuses the file
    std::string ffmpeg_rgba(const std::string& path, bool wide = false) {
        const std::string cmd = "ffmpeg -v error -i '" + path + "' -frames:v 1 -f rawvideo -pix_fmt " + (wide ? "rgba64le" : "rgba") + " -";
        return output_of(cmd, query_cap).value_or(std::string());
    }

    // A file ffmpeg writes from a PNG of the image, with its arguments
    std::string ffmpeg_make(const codec::image& im, const std::string& name, const std::string& args) {
        const std::string in = save_bytes(name + ".png", *codec::png::encode(im));
        const std::string out = scratch(name);
        const std::string cmd = "ffmpeg -v error -y -i '" + in + "' " + args + " '" + out + "'";
        if (run_status(cmd, convert_cap) != 0) {
            return "";
        }
        std::ifstream f(out, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), {});
    }

    codec::image noise(uint32_t w, uint32_t h, pixel_format f, uint32_t seed = 1) {
        codec::image im(w, h, f);
        std::mt19937 rng(seed);
        for (auto& b : im.pixels()) {
            b = std::byte(rng());
        }
        return im;
    }

    // Smooth content in rgb8: compressors find something to do
    codec::image picture(uint32_t w, uint32_t h) {
        codec::image im(w, h, pixel_format::rgb8);
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                im.row(y)[3 * x] = std::byte(x * 255 / w);
                im.row(y)[3 * x + 1] = std::byte(y * 255 / h);
                im.row(y)[3 * x + 2] = std::byte((x ^ y) & 0xF0);
            }
        }
        return im;
    }

    // What a format keeps of an image (8 bits a channel, gray stays gray)
    codec::image as_held(const codec::image& im, pixel_format held) {
        return im.convert(held);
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

        vector<byte>* out;

        expected<size_t, io::error> write(span<const std::byte> b) {
            out->insert(out->end(), b.begin(), b.end());
            return b.size();
        }
    };

    // A little-endian writer of the test's own BMP and TIFF files
    struct Bytes {
        std::string s;
        bool big = false;   // big-endian (a TIFF of "MM")
        void u8(unsigned v) { s += char(v); }
        void u16(unsigned v) {
            if (big) {
                u8((v >> 8) & 0xff);
                u8(v & 0xff);
            } else {
                u8(v & 0xff);
                u8(v >> 8);
            }
        }
        void u32(uint32_t v) {
            if (big) {
                u16(v >> 16);
                u16(v & 0xffff);
            } else {
                u16(v & 0xffff);
                u16(v >> 16);
            }
        }
    };
}

// ---------------------------------------------------------------- QOI

TEST(CodecFormats_Tests, QoiRoundTripsAndFfmpegAgrees) {
    for (unsigned f = 0; f < 9; ++f) {
        for (auto im : {noise(37, 23, pixel_format(f), f), picture(64, 48).convert(pixel_format(f))}) {
            auto file = codec::qoi::encode(im);
            ASSERT_TRUE(file.has_value());
            auto back = codec::qoi::decode(*file);
            ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
            const bool alpha = codec::detail::alpha(pixel_format(f));
            EXPECT_EQ(back->format(), alpha ? pixel_format::rgba8 : pixel_format::rgb8);
            EXPECT_EQ(rgba8(*back), rgba8(im)) << f;
            if (have_ffmpeg() && f == 3) {
                EXPECT_EQ(ffmpeg_rgba(save_bytes("ours.qoi", *file)), rgba8(im));
            }
        }
    }
    if (have_ffmpeg()) {
        for (auto im : {picture(80, 60), noise(33, 21, pixel_format::rgba8, 4)}) {
            const std::string theirs = ffmpeg_make(im, "theirs.qoi", "");
            ASSERT_FALSE(theirs.empty());
            auto back = codec::qoi::decode(bytes(theirs));
            ASSERT_TRUE(back.has_value());
            EXPECT_EQ(rgba8(*back), rgba8(im));
        }
    }
}

TEST(CodecFormats_Tests, QoiMalformed) {
    auto file = *codec::qoi::encode(picture(20, 10));
    for (size_t cut : {size_t(0), size_t(5), size_t(13), size_t(14), file.size() / 2}) {
        auto r = codec::qoi::decode(span<const byte>(file.data(), cut));
        ASSERT_FALSE(r.has_value()) << cut;
        EXPECT_EQ(r.error().code(), cut < 4 ? codec::errc::unexpected_end : codec::errc::unexpected_end);
    }
    vector<byte> bad = file;
    bad[12] = std::byte(5);   // channels
    EXPECT_EQ(codec::qoi::decode(bad).error().code(), codec::errc::corrupt);
    bad = file;
    bad[0] = std::byte('x');
    EXPECT_EQ(codec::qoi::decode(bad).error().code(), codec::errc::corrupt);
    // the end marker is required (QoiEndMarkerIsRequired)
    EXPECT_EQ(error_of(codec::qoi::decode(span<const byte>(file.data(), file.size() - 8))).code(), codec::errc::unexpected_end);
    // a huge size claimed by a small file
    bad = file;
    bad[4] = bad[8] = std::byte(0x7f);
    EXPECT_EQ(codec::qoi::decode(bad).error().code(), codec::errc::too_large);
}

// The specification ends a QOI stream with seven zeros and a one, the
// encoder's last bytes: a file without them, or with 1 to 7 of them, is
// what a stream that failed before its last write leaves, refused as
// unexpected_end in memory and from a stream; eight bytes there that are
// not the marker are corrupt; what follows a whole marker is not read, as
// before. The reference decoder and ffmpeg take a file with no marker
// (and ffmpeg one cut anywhere, filling the rest) as whole: a deliberate
// difference (RULES section 5, damaged data; DESIGN 1591)
TEST(CodecFormats_Tests, QoiEndMarkerIsRequired) {
    const codec::image im = noise(29, 17, pixel_format::rgba8, 91);
    const vector<byte> file = *codec::qoi::encode(im);
    ASSERT_EQ(std::memcmp(file.data() + file.size() - 8, "\0\0\0\0\0\0\0\1", 8), 0);
    for (size_t gone = 1; gone <= 8; ++gone) {
        const vector<byte> cut(file.begin(), file.end() - std::ptrdiff_t(gone));
        auto r = codec::qoi::decode(cut);
        ASSERT_FALSE(r) << gone;
        EXPECT_EQ(r.error().code(), codec::errc::unexpected_end) << gone;
        EXPECT_EQ(r.error().offset(), cut.size()) << gone;
        EXPECT_EQ(std::string(r.error().message().as_string_view()), "offset " + std::to_string(cut.size()) + ": qoi: the data ends before its end marker");
        tracked_ptr<pieces> p = make_tracked<pieces>(&cut, 3);
        auto streamed = codec::qoi::decode(io::reader(p));
        ASSERT_FALSE(streamed) << gone;
        EXPECT_EQ(streamed.error().code(), codec::errc::unexpected_end) << gone;
        auto any = codec::decode(cut);
        ASSERT_FALSE(any) << gone;
        EXPECT_EQ(any.error().code(), codec::errc::unexpected_end) << gone;
    }
    for (size_t at = file.size() - 8; at < file.size(); ++at) {
        vector<byte> other = file;
        other[at] = std::byte(uint8_t(other[at]) ^ 2);
        auto r = codec::qoi::decode(other);
        ASSERT_FALSE(r) << at;
        EXPECT_EQ(r.error().code(), codec::errc::corrupt) << at;
        EXPECT_EQ(r.error().offset(), file.size() - 8) << at;
    }
    vector<byte> more = file;
    more.push_back(std::byte{7});
    more.push_back(std::byte{0});
    auto with_more = codec::qoi::decode(more);
    ASSERT_TRUE(with_more);
    EXPECT_EQ(pixels_of(*with_more), pixels_of(im));
    tracked_ptr<pieces> p = make_tracked<pieces>(&more, 5);
    EXPECT_TRUE(codec::qoi::decode(io::reader(p)));
    auto whole = codec::qoi::decode(file);
    ASSERT_TRUE(whole);
    EXPECT_EQ(pixels_of(*whole), pixels_of(im));
}

// ---------------------------------------------------------------- PNM

TEST(CodecFormats_Tests, PnmEveryKindRoundTrips) {
    using kind = codec::pnm::kind;
    for (unsigned f = 0; f < 9; ++f) {
        codec::image im = noise(31, 17, pixel_format(f), f + 40);
        for (kind k : {kind::automatic, kind::pgm, kind::ppm, kind::pam, kind::pbm}) {
            for (bool plain : {false, true}) {
                const bool pam = k == kind::pam || (k == kind::automatic && codec::detail::alpha(pixel_format(f)));
                if (pam && plain) {
                    EXPECT_EQ(codec::pnm::encode(im, {.kind = k, .plain = true}).error().code(), codec::errc::invalid_argument);
                    continue;
                }
                auto file = codec::pnm::encode(im, {.kind = k, .plain = plain});
                ASSERT_TRUE(file.has_value());
                auto back = codec::pnm::decode(*file);
                ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
                const bool w16 = codec::detail::wide(pixel_format(f));
                kind actual = k;
                if (k == kind::automatic) {
                    actual = codec::detail::alpha(pixel_format(f)) ? kind::pam : codec::detail::gray(pixel_format(f)) ? kind::pgm : kind::ppm;
                }
                pixel_format want;
                if (actual == kind::pbm) {
                    // black where the gray is below half
                    codec::image g = im.convert(pixel_format::gray8);
                    for (auto& b : g.pixels()) {
                        b = std::byte(uint8_t(b) < 128 ? 0 : 255);
                    }
                    EXPECT_EQ(pixels_of(*back), pixels_of(g)) << f;
                    continue;
                } else if (actual == kind::pgm) {
                    want = w16 ? pixel_format::gray16 : pixel_format::gray8;
                } else if (actual == kind::ppm) {
                    want = w16 ? pixel_format::rgb16 : pixel_format::rgb8;
                } else {
                    want = pixel_format(f) == pixel_format::cmyk8 ? pixel_format::rgb8 : pixel_format(f);
                }
                EXPECT_EQ(back->format(), want) << f << " " << int(actual);
                EXPECT_EQ(pixels_of(*back), pixels_of(im.convert(want))) << f << " " << int(actual) << " plain " << plain;
            }
        }
    }
}

TEST(CodecFormats_Tests, PnmFromFfmpegAndOddMaxvals) {
    if (have_ffmpeg()) {
        codec::image im = picture(50, 30);
        for (auto [name, args] : {std::pair{"a.pam", ""}, std::pair{"a.pgm", "-pix_fmt gray"}, std::pair{"a.pbm", "-pix_fmt monob"},
                                  std::pair{"a.ppm", ""}, std::pair{"b.pgm", "-pix_fmt gray16be"}}) {
            const std::string theirs = ffmpeg_make(im, name, args);
            ASSERT_FALSE(theirs.empty()) << name;
            auto back = codec::pnm::decode(bytes(theirs));
            ASSERT_TRUE(back.has_value()) << name << back.error().message().as_string_view();
            const bool w = codec::detail::wide(back->format());
            EXPECT_EQ(w ? pixels_of(back->convert(pixel_format::rgba16)) : rgba8(*back), ffmpeg_rgba(save_text(name, theirs), w)) << name;
        }
    }
    // maxval 15 scaled to the full range; comments; samples past maxval taken as maxval
    auto a = codec::pnm::decode(bytes(std::string("P2\n# a comment\n3 1 # more\n15\n0 15 16\n")));
    ASSERT_TRUE(a.has_value());
    EXPECT_EQ(pixels_of(*a), std::string("\x00\xff\xff", 3));
    auto b = codec::pnm::decode(bytes(std::string("P5 2 1 1000\n\x01\xf4\x03\xe8", 16)));
    ASSERT_TRUE(b.has_value());
    EXPECT_EQ(b->format(), pixel_format::gray16);
    uint16_t v[2];
    std::memcpy(v, b->pixels().data(), 4);
    EXPECT_EQ(v[0], uint16_t((500u * 65535 + 500) / 1000));
    EXPECT_EQ(v[1], 65535);
    auto c = codec::pnm::decode(bytes(std::string("P1\n4 2\n0101\n1 0 1 0\n")));
    ASSERT_TRUE(c.has_value());
    EXPECT_EQ(pixels_of(*c), std::string("\xff\x00\xff\x00\x00\xff\x00\xff", 8));
    auto d = codec::pnm::decode(bytes(std::string("P7\nWIDTH 1\nHEIGHT 1\nDEPTH 2\nMAXVAL 255\nTUPLTYPE GRAYSCALE_ALPHA\nENDHDR\n\x10\x20")));
    ASSERT_TRUE(d.has_value());
    EXPECT_EQ(d->format(), pixel_format::gray_alpha8);
    // malformed
    for (std::string bad : {std::string("P8\n1 1\n255\n"), std::string("P5\n1 1\n0\n\x00", 9), std::string("P5\n1 1\n70000\n"), std::string("P5\nx 1\n"),
                            std::string("P7\nWIDTH 1\nENDHDR\n"), std::string("P7\nWIDTH 1\nHEIGHT 1\nDEPTH 5\nMAXVAL 255\nENDHDR\n\x00", 41)}) {
        auto r = codec::pnm::decode(bytes(bad));
        EXPECT_FALSE(r.has_value()) << bad;
    }
    EXPECT_EQ(codec::pnm::decode(bytes(std::string("P6\n2 2\n255\n\x01\x02", 13))).error().code(), codec::errc::unexpected_end);
}

// ---------------------------------------------------------------- BMP

TEST(CodecFormats_Tests, BmpRoundTripsAndFfmpegAgrees) {
    for (unsigned f = 0; f < 9; ++f) {
        codec::image im = noise(29, 13, pixel_format(f), f + 60);
        auto file = codec::bmp::encode(im);
        ASSERT_TRUE(file.has_value());
        auto back = codec::bmp::decode(*file);
        ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
        const bool alpha = codec::detail::alpha(pixel_format(f));
        const pixel_format held = alpha ? pixel_format::rgba8 : pixel_format(f) == pixel_format::gray8 ? pixel_format::gray8 : pixel_format::rgb8;
        EXPECT_EQ(back->format(), held) << f;
        EXPECT_EQ(pixels_of(*back), pixels_of(im.convert(held))) << f;
        if (have_ffmpeg()) {
            EXPECT_EQ(ffmpeg_rgba(save_bytes("ours.bmp", *file)), rgba8(*back)) << f;
        }
    }
    if (have_ffmpeg()) {
        for (auto [args, f] : {std::pair{"", pixel_format::rgb8}, std::pair{"-pix_fmt bgra", pixel_format::rgba8}, std::pair{"-pix_fmt rgb565le", pixel_format::rgb8},
                               std::pair{"-pix_fmt rgb555le", pixel_format::rgb8}, std::pair{"-pix_fmt pal8", pixel_format::rgb8},
                               std::pair{"-pix_fmt gray", pixel_format::gray8}, std::pair{"-pix_fmt monob", pixel_format::gray8}}) {
            const std::string theirs = ffmpeg_make(picture(45, 27).convert(f), "theirs.bmp", args);
            ASSERT_FALSE(theirs.empty()) << args;
            auto back = codec::bmp::decode(bytes(theirs));
            ASSERT_TRUE(back.has_value()) << args << " " << back.error().message().as_string_view();
            EXPECT_EQ(rgba8(*back), ffmpeg_rgba(save_text("theirs.bmp", theirs))) << args;
        }
    }
}

namespace {
    // A BMP made here: a header of `hsize`, the palette, the rows as given
    std::string make_bmp(int32_t w, int32_t h, unsigned bpp, unsigned compression, const std::vector<uint32_t>& palette, const std::string& rows,
                         unsigned hsize = 40, const std::vector<uint32_t>& masks = {}) {
        Bytes b;
        const unsigned extra = (compression == 3 || compression == 6) && hsize == 40 ? unsigned(masks.size()) * 4 : 0;
        const unsigned pal = unsigned(palette.size()) * (hsize == 12 ? 3 : 4);
        b.s = "BM";
        b.u32(uint32_t(14 + hsize + extra + pal + rows.size()));
        b.u32(0);
        b.u32(14 + hsize + extra + pal);
        b.u32(hsize);
        if (hsize == 12) {
            b.u16(unsigned(w));
            b.u16(unsigned(h));
            b.u16(1);
            b.u16(bpp);
        } else {
            b.u32(uint32_t(w));
            b.u32(uint32_t(h));
            b.u16(1);
            b.u16(bpp);
            b.u32(compression);
            b.u32(uint32_t(rows.size()));
            b.u32(0);
            b.u32(0);
            b.u32(uint32_t(palette.size()));
            b.u32(0);
            for (unsigned i = 40; i < hsize; i += 4) {
                const size_t k = (i - 40) / 4;
                b.u32(k < masks.size() && hsize > 40 ? masks[k] : 0);
            }
            if (extra) {
                for (uint32_t m : masks) {
                    b.u32(m);
                }
            }
        }
        for (uint32_t c : palette) {
            b.u8(c & 0xff);
            b.u8((c >> 8) & 0xff);
            b.u8((c >> 16) & 0xff);
            if (hsize != 12) {
                b.u8(0);
            }
        }
        return b.s + rows;
    }
}

TEST(CodecFormats_Tests, BmpVariantsMadeHere) {
    // 1 bit, 2 x 2, bottom-up: palette black and white
    {
        const std::string rows = std::string("\x40\0\0\0\x80\0\0\0", 8);   // bottom row 0 1, top row 1 0
        auto im = codec::bmp::decode(bytes(make_bmp(2, 2, 1, 0, {0x000000, 0xffffff}, rows)));
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
        EXPECT_EQ(im->format(), pixel_format::gray8);
        EXPECT_EQ(pixels_of(*im), std::string("\xff\x00\x00\xff", 4));
    }
    // 4 bits, top-down, a colored palette
    {
        const std::string rows = std::string("\x12\0\0\0\x21\0\0\0", 8);
        auto im = codec::bmp::decode(bytes(make_bmp(2, -2, 4, 0, {0x000000, 0x0000ff, 0x00ff00}, rows)));
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
        EXPECT_EQ(pixels_of(*im), std::string("\x00\x00\xff\x00\xff\x00\x00\xff\x00\x00\x00\xff", 12));
    }
    // the core header (12 bytes, a palette of 3 bytes an entry), 8 bits, bottom-up
    {
        const std::string rows = std::string("\x01\x00\0\0\x00\x01\0\0", 8);
        auto im = codec::bmp::decode(bytes(make_bmp(2, 2, 8, 0, {0x000000, 0x0000ff}, rows, 12)));
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
        // the palette's 0x0000ff is blue (BGR); the top row is the second written
        EXPECT_EQ(pixels_of(*im), std::string("\x00\x00\x00\x00\x00\xff\x00\x00\xff\x00\x00\x00", 12));
    }
    // RLE8: a run, an absolute run, end of line, delta, end of bitmap; the skipped pixels transparent
    {
        const std::string rle = std::string("\x03\x01" "\x00\x03\x02\x01\x02\x00" "\x00\x00" "\x00\x02\x01\x00" "\x01\x02" "\x00\x01", 18);
        auto im = codec::bmp::decode(bytes(make_bmp(6, 2, 8, 1, {0x000000, 0xff0000, 0x00ff00}, rle)));
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
        EXPECT_EQ(im->format(), pixel_format::rgba8);
        // bottom row (the image's last): 1 1 1 2 1 2; top row: (skip 1) 2 then nothing
        const std::string px = pixels_of(*im);
        const std::string red("\xff\x00\x00\xff", 4), green("\x00\xff\x00\xff", 4), clear(4, '\0');
        EXPECT_EQ(px.substr(24, 24), red + red + red + green + red + green);
        EXPECT_EQ(px.substr(0, 24), clear + green + clear + clear + clear + clear);
    }
    // RLE4: nibbles alternating in a run and in an absolute run
    {
        const std::string rle = std::string("\x04\x12" "\x00\x03\x21\x20" "\x00\x01", 8);
        auto im = codec::bmp::decode(bytes(make_bmp(7, 1, 4, 2, {0x000000, 0x0000ff, 0xff0000}, rle)));
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
        const std::string blue("\x00\x00\xff\xff", 4), red("\xff\x00\x00\xff", 4);
        EXPECT_EQ(pixels_of(*im), blue + red + blue + red + red + blue + red);
    }
    // 16 bits 5-6-5 by bit fields under an INFO header; 32 bits with an alpha mask under V5
    {
        const std::string rows = std::string("\x1f\x00\xe0\x07", 4);   // blue, green
        auto im = codec::bmp::decode(bytes(make_bmp(2, 1, 16, 3, {}, rows, 40, {0xF800, 0x07E0, 0x001F})));
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
        EXPECT_EQ(pixels_of(*im), std::string("\x00\x00\xff\x00\xff\x00", 6));
        const std::string px32 = std::string("\x10\x20\x30\x80", 4);
        auto a = codec::bmp::decode(bytes(make_bmp(1, 1, 32, 3, {}, px32, 124, {0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000})));
        ASSERT_TRUE(a.has_value()) << a.error().message().as_string_view();
        EXPECT_EQ(pixels_of(*a), std::string("\x30\x20\x10\x80", 4));
        // 32 bits without masks under INFO: opaque, as Go and Chromium read it
        auto o = codec::bmp::decode(bytes(make_bmp(1, 1, 32, 0, {}, px32)));
        ASSERT_TRUE(o.has_value());
        EXPECT_EQ(pixels_of(*o), std::string("\x30\x20\x10", 3));
    }
    // malformed
    EXPECT_EQ(codec::bmp::decode(bytes(std::string("BM"))).error().code(), codec::errc::unexpected_end);
    EXPECT_EQ(codec::bmp::decode(bytes(make_bmp(2, 2, 7, 0, {}, std::string(16, '\0')))).error().code(), codec::errc::corrupt);
    EXPECT_EQ(codec::bmp::decode(bytes(make_bmp(0, 2, 24, 0, {}, ""))).error().code(), codec::errc::corrupt);
    EXPECT_EQ(codec::bmp::decode(bytes(make_bmp(4, 4, 24, 0, {}, std::string(20, '\0')))).error().code(), codec::errc::unexpected_end);
    EXPECT_EQ(codec::bmp::decode(bytes(make_bmp(100000, 100000, 24, 0, {}, ""))).error().code(), codec::errc::too_large);
    EXPECT_EQ(codec::bmp::decode(bytes(make_bmp(2, 2, 24, 4, {}, ""))).error().code(), codec::errc::unsupported);
}

// ---------------------------------------------------------------- TIFF

// P-A leftover (fuzz formats_decode, 1.7 KB): an RLE BMP whose codes stop
// before their end made its image first (1.9 MB), then failed. The codes
// are read whole first (the file's bytes): a cut RLE8 file of 1024 x 1024
// fails with no image made, from memory and from a stream (codec's count
// of what its decoders make, input.h: 4 MB before); whole, it reads (at
// 1024 x 16, where its 1024 red pixels are 1/16 of the image: at 1024 x
// 1024 they are under the 1/64 BmpRleCoverBelowOneSixtyFourth refuses)
TEST(CodecFormats_Tests, BmpRleCutShortMakesNoImage) {
    std::string codes;
    for (int i = 0; i < 64; ++i) {
        codes += std::string("\xff\x01", 2);
    }
    const std::string cut = make_bmp(1024, 1024, 8, 1, {0x000000, 0xff0000}, codes);
    for (int stream = 0; stream < 2; ++stream) {
        codec::detail::output_made() = 0;
        vector<byte> v = bytes_of(cut);
        tracked_ptr<pieces> p = make_tracked<pieces>(&v, 7);
        auto r = stream ? codec::bmp::decode(io::reader(p)) : codec::bmp::decode(bytes(cut));
        ASSERT_FALSE(r) << stream;
        EXPECT_EQ(r.error().code(), codec::errc::unexpected_end) << stream;
        EXPECT_EQ(codec::detail::output_made(), 0u) << stream;
    }
    auto whole = codec::bmp::decode(bytes(make_bmp(1024, 16, 8, 1, {0x000000, 0xff0000}, codes + std::string("\x00\x01", 2))));
    ASSERT_TRUE(whole) << whole.error().message().as_string_view();
    EXPECT_EQ(whole->pixels()[0], std::byte(0));                    // the top row: skipped, transparent
    EXPECT_EQ(whole->pixels()[size_t(15) * 1024 * 4], std::byte(255));   // the bottom row: red
}

// Review 2026-10-14 (codec, the older RLE defect; the owner's rule
// 2026-10-14): an RLE file whose first code ends the bitmap, 64 bytes
// declaring 10000 x 10000, made its 400 MB image (all of it transparent).
// An RLE image is refused (too_large) before it is made when its runs and
// absolute runs write less than 1/64 of it: delta and end-of-line skips,
// the rest after an end of bitmap and a run's part past its row count none.
TEST(CodecFormats_Tests, BmpRleCoverBelowOneSixtyFourth) {
    const std::vector<uint32_t> palette = {0x000000, 0xff0000};
    const std::string eob_first = make_bmp(10000, 10000, 8, 1, palette, std::string("\x00\x01", 2));
    ASSERT_EQ(eob_first.size(), 64u);
    for (int stream = 0; stream < 2; ++stream) {
        codec::detail::output_made() = 0;
        vector<byte> v = bytes_of(eob_first);
        tracked_ptr<pieces> p = make_tracked<pieces>(&v, 7);
        own_new_probe::meter u;
        auto r = stream ? codec::bmp::decode(io::reader(p)) : codec::bmp::decode(bytes(eob_first));
        u.stop();
        ASSERT_FALSE(r) << stream;
        EXPECT_EQ(r.error().code(), codec::errc::too_large) << stream;
        EXPECT_EQ(codec::detail::output_made(), 0u) << stream;   // no image made (400 MB before)
        EXPECT_LE(u.peak_bytes(), 16384u) << stream;              // the codes' buffer: 4 KB from a stream
    }
    // 64 x 64 = 4096 pixels: 64 written is exactly 1/64 (a run of 64 on the
    // bottom row), 63 one short; a run of 255 on a row of 32 writes 32
    auto decode = [&](uint32_t w, uint32_t h, const std::string& codes) {
        return codec::bmp::decode(bytes(make_bmp(int32_t(w), int32_t(h), 8, 1, palette, codes)));
    };
    auto exact = decode(64, 64, std::string("\x40\x01\x00\x01", 4));
    ASSERT_TRUE(exact) << exact.error().message().as_string_view();
    EXPECT_EQ(exact->pixels()[size_t(63) * 64 * 4], std::byte(255));   // the bottom row: red
    EXPECT_EQ(exact->pixels()[0], std::byte(0));                       // the rest: transparent
    auto under = decode(64, 64, std::string("\x3f\x01\x00\x01", 4));
    ASSERT_FALSE(under);
    EXPECT_EQ(under.error().code(), codec::errc::too_large);
    // spread over rows with skips between: 32 rows of 2 pixels, each after a
    // delta of 10 and closed by an end of line (64 written: accepted)
    std::string spread;
    for (int y = 0; y < 32; ++y) {
        spread += std::string("\x00\x02\x0a\x00" "\x02\x01" "\x00\x00", 8);
    }
    EXPECT_TRUE(decode(64, 64, spread + std::string("\x00\x01", 2)));
    auto clipped = decode(32, 128, std::string("\xff\x01\x00\x01", 4));   // 4096 pixels, 32 written
    ASSERT_FALSE(clipped);
    EXPECT_EQ(clipped.error().code(), codec::errc::too_large);
    EXPECT_TRUE(decode(32, 128, std::string("\xff\x01\x00\x00\xff\x01\x00\x01", 8)));   // two rows: 64
}

// Review 2026-10-14 (codec PA-4): from a stream the RLE codes were held
// without a bound: runs (`01 00`) never move to the next row, so an endless
// stream of them grew the buffer until the stream ended (8 MB of them: 8 MB
// held and more, then unexpected_end). The bound (bmp_codec.h) is the most
// the codes of a valid image of w x h can take: 4 bytes a pixel (a delta of
// one pixel), 2 a row (an end of line where the row is full) and 2 (the
// last row's delta past the end) - for 256 x 256: 262 658. Past it
// too_large, from a stream and from memory alike; from memory the codes are
// read in place (no copy of them); a valid file at the bound reads.
TEST(CodecFormats_Tests, BmpRleCodesAreBounded) {
    constexpr uint32_t side = 256;
    constexpr size_t most = size_t(side) * side * 4 + side * 2 + 2;
    static_assert(most == 262658);
    const std::vector<uint32_t> palette = {0x000000, 0xff0000};
    // a stream: the header, then `01 00` pairs, `total` bytes in all
    struct Runs {
        using families = sgcl::families<io::family::reader>;

        std::string head;
        uint64_t total;
        uint64_t at = 0;

        expected<size_t, io::error> read(span<std::byte> b) {
            const size_t n = size_t(std::min<uint64_t>(b.size(), total - at));
            for (size_t i = 0; i < n; ++i, ++at) {
                b.data()[i] = at < head.size() ? std::byte(uint8_t(head[size_t(at)])) : std::byte((at - head.size()) % 2 == 0 ? 1 : 0);
            }
            return n;
        }
    };
    {
        tracked_ptr<Runs> r = make_tracked<Runs>(make_bmp(side, side, 8, 1, palette, ""), uint64_t(8) << 20);
        own_new_probe::meter u;
        auto im = codec::bmp::decode(io::reader(r));
        u.stop();
        ASSERT_FALSE(im);
        EXPECT_EQ(im.error().code(), codec::errc::too_large) << im.error().message().as_string_view();
        EXPECT_LE(r->at, r->head.size() + most + 65536);   // read up to the bound (and the stream's block), not to the end
        // the codes held: grown doubling up to the bound, the old buffer and
        // the new one at once while it grows: at most twice the bound (the
        // last step 256 KiB + 262 658 B, rounded by the allocator to 16 KiB
        // pages: 540 672); 8 MB and more before
        EXPECT_LE(u.peak_bytes(), 2 * most + 32768) << u.peak_bytes();
        std::printf("bmp rle stream of runs: read %llu, unmanaged peak %zu\n", (unsigned long long)r->at, u.peak_bytes());
    }
    {
        // from memory: refused alike, and nothing copied
        std::string runs;
        for (size_t i = 0; i < (size_t(1) << 20); i += 2) {
            runs += std::string("\x01\x00", 2);
        }
        const std::string file = make_bmp(side, side, 8, 1, palette, runs);
        own_new_probe::meter u;
        auto im = codec::bmp::decode(bytes(file));
        u.stop();
        ASSERT_FALSE(im);
        EXPECT_EQ(im.error().code(), codec::errc::too_large) << im.error().message().as_string_view();
        EXPECT_LE(u.peak_bytes(), 16384u) << u.peak_bytes();
        std::printf("bmp rle memory of runs: unmanaged peak %zu\n", u.peak_bytes());
    }
    // a file at the bound: 4 bytes a pixel, an end of line after each full
    // row, the last row's delta past the end. Each row: 4 red pixels, each
    // a run of one and a no-op delta (6 bytes a pixel; 1/64 of the image,
    // the least BmpRleCoverBelowOneSixtyFourth lets through), 2 deltas of
    // two (2 bytes a pixel), 248 deltas of one (4 bytes a pixel): 1024
    // bytes a row. One no-op delta more is one code past it
    std::string codes, expected;
    for (uint32_t y = 0; y < side; ++y) {
        for (int k = 0; k < 4; ++k) {
            codes += std::string("\x01\x01" "\x00\x02\x00\x00", 6);
            expected += std::string("\xff\x00\x00\xff", 4);
        }
        codes += std::string("\x00\x02\x02\x00" "\x00\x02\x02\x00", 8);
        for (uint32_t x = 8; x < side; ++x) {
            codes += std::string("\x00\x02\x01\x00", 4);
        }
        codes += y + 1 < side ? std::string("\x00\x00", 2) : std::string("\x00\x02\x00\x01", 4);
        expected += std::string(size_t(side - 4) * 4, '\0');
    }
    ASSERT_EQ(codes.size(), most);
    const std::string at_bound = make_bmp(side, side, 8, 1, palette, codes);
    const std::string past = make_bmp(side, side, 8, 1, palette, std::string("\x00\x02\x00\x00", 4) + codes);
    for (int stream = 0; stream < 2; ++stream) {
        vector<byte> v = bytes_of(at_bound);
        tracked_ptr<pieces> p = make_tracked<pieces>(&v, 4093);
        auto ok = stream ? codec::bmp::decode(io::reader(p)) : codec::bmp::decode(bytes(at_bound));
        ASSERT_TRUE(ok) << stream << ": " << ok.error().message().as_string_view();
        EXPECT_EQ(rgba8(*ok), expected) << stream;   // 4 red pixels a row, the skipped ones transparent
        vector<byte> w = bytes_of(past);
        tracked_ptr<pieces> q = make_tracked<pieces>(&w, 4093);
        auto no = stream ? codec::bmp::decode(io::reader(q)) : codec::bmp::decode(bytes(past));
        ASSERT_FALSE(no) << stream;
        EXPECT_EQ(no.error().code(), codec::errc::too_large) << stream;
        // the same offset from both: the code that passes the bound
        EXPECT_EQ(no.error().offset(), past.size() - 4) << stream;
    }
}

TEST(CodecFormats_Tests, TiffRoundTripsEveryCompression) {
    using c = codec::tiff::compression;
    for (unsigned f = 0; f < 9; ++f) {
        for (auto im : {noise(41, 29, pixel_format(f), f + 80), picture(130, 70).convert(pixel_format(f))}) {
            for (c comp : {c::none, c::lzw, c::deflate}) {
                auto file = codec::tiff::encode(im, {.compression = comp});
                ASSERT_TRUE(file.has_value());
                auto back = codec::tiff::decode(*file);
                ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
                EXPECT_EQ(back->format(), im.format()) << f;
                EXPECT_EQ(pixels_of(*back), pixels_of(im)) << f << " " << int(comp);
                if (have_ffmpeg() && (f == 0 || f == 2 || f == 3)) {
                    EXPECT_EQ(ffmpeg_rgba(save_bytes("ours.tif", *file)), rgba8(im)) << f << " " << int(comp);
                }
            }
        }
    }
}

// A page whose strips must hold its samples before the image is made
// (DESIGN 561 (3), fix-mem-pa): the most compressible pages still read, in
// each compression at its best ratio. Pages of zeros, 2048 × 2048 gray8 and
// 1024 × 1024 rgba16 (one strip each and the writer's strips) in none, LZW
// and Deflate, and a PackBits page made here of runs of 128 (two bytes
// make 128, PackBits' most: 4096 × 64, one strip of 2048 bytes)
TEST(CodecFormats_Tests, TiffMostCompressibleStripsRead) {
    using c = codec::tiff::compression;
    for (auto im : {codec::image(2048, 2048, pixel_format::gray8), codec::image(1024, 1024, pixel_format::rgba16)}) {
        std::memset(im.pixels().data(), 0, im.pixels().size());
        for (c comp : {c::none, c::lzw, c::deflate}) {
            auto file = codec::tiff::encode(im, {.compression = comp});
            ASSERT_TRUE(file.has_value());
            auto back = codec::tiff::decode(*file);
            ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
            EXPECT_EQ(pixels_of(*back), pixels_of(im)) << int(comp);
        }
    }
    std::string runs;
    for (int i = 0; i < 64 * 32; ++i) {
        runs += std::string("\x81\x07", 2);   // -127: the next byte 128 times
    }
    std::string file = "II";
    file += std::string("\x2a\x00", 2);
    const uint32_t ifd = uint32_t(8 + runs.size());
    file += std::string{char(ifd), char(ifd >> 8), char(ifd >> 16), char(ifd >> 24)};
    file += runs;
    struct E {
        uint16_t tag, type;
        uint32_t value;
    };
    const E entries[] = {{256, 4, 4096}, {257, 4, 64}, {258, 3, 8}, {259, 3, 32773}, {262, 3, 1}, {273, 4, 8}, {278, 4, 64}, {279, 4, uint32_t(runs.size())}};
    file += std::string{char(std::size(entries)), 0};
    for (const E& e : entries) {
        file += std::string{char(e.tag), char(e.tag >> 8), char(e.type), char(e.type >> 8), 1, 0, 0, 0};
        file += std::string{char(e.value), char(e.value >> 8), char(e.value >> 16), char(e.value >> 24)};
    }
    file += std::string(4, '\0');
    auto packed = codec::tiff::decode(bytes(file));
    ASSERT_TRUE(packed.has_value()) << packed.error().message().as_string_view();
    ASSERT_EQ(packed->width(), 4096u);
    ASSERT_EQ(packed->height(), 64u);
    EXPECT_EQ(pixels_of(*packed), std::string(4096 * 64, '\x07'));
    // a quarter of the runs: short of the page's samples, refused as it was
    // (now before the image: 1024 bytes make 65 664 at most)
    const uint32_t shorter = uint32_t(runs.size() / 4);
    file[file.size() - 4 - 12 + 8] = char(shorter);
    file[file.size() - 4 - 12 + 9] = char(shorter >> 8);
    auto cut = codec::tiff::decode(bytes(file));
    ASSERT_FALSE(cut.has_value());
    EXPECT_EQ(cut.error().code(), codec::errc::unexpected_end);
}

TEST(CodecFormats_Tests, TiffFromFfmpegAndImageIo) {
    if (have_ffmpeg()) {
        for (const char* algo : {"raw", "packbits", "lzw", "deflate"}) {
            for (auto [fmt, f] : {std::pair{"rgb24", pixel_format::rgb8}, std::pair{"rgba", pixel_format::rgba8}, std::pair{"gray", pixel_format::gray8},
                                  std::pair{"rgb48le", pixel_format::rgb16}, std::pair{"gray16le", pixel_format::gray16},
                                  std::pair{"monob", pixel_format::gray8}, std::pair{"pal8", pixel_format::rgb8}}) {
                codec::image im = picture(77, 33).convert(f);
                const std::string theirs = ffmpeg_make(im, "theirs.tif", std::string("-pix_fmt ") + fmt + " -compression_algo " + algo);
                ASSERT_FALSE(theirs.empty()) << algo << " " << fmt;
                auto back = codec::tiff::decode(bytes(theirs));
                ASSERT_TRUE(back.has_value()) << algo << " " << fmt << " " << back.error().message().as_string_view();
                const bool w = codec::detail::wide(back->format());
                EXPECT_EQ(w ? pixels_of(back->convert(pixel_format::rgba16)) : rgba8(*back), ffmpeg_rgba(save_text("theirs.tif", theirs), w)) << algo << " " << fmt;
            }
        }
    }
    // ImageIO writes tiles of 256 (sips): the module reads them as ImageIO does
    if (!heif_oracle().empty()) {
        codec::image im = picture(600, 300);
        const std::string src = save_bytes("src.png", *codec::png::encode(im));
        const std::string out = scratch("imageio.tif");
        if (run_status("sips -s format tiff '" + src + "' --out '" + out + "'", convert_cap) == 0) {
            std::ifstream f(out, std::ios::binary);
            const std::string data((std::istreambuf_iterator<char>(f)), {});
            auto back = codec::tiff::decode(bytes(data));
            ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
            EXPECT_EQ(rgba8(*back), rgba8(im));
        }
    }
}

namespace {
    // A TIFF made here: one page of the given fields (tag, type, values)
    // and the chunks of data placed after the header
    struct Field {
        unsigned tag, type;
        std::vector<uint32_t> values;
    };

    std::string make_tiff(std::vector<Field> fields, const std::vector<std::string>& chunks, bool chunk_fields_are_tiles = false, bool big = false) {
        Bytes b;
        b.big = big;
        b.s = big ? "MM" : "II";
        b.u16(42);
        b.u32(0);
        std::vector<uint32_t> offsets, counts;
        for (const auto& c : chunks) {
            offsets.push_back(uint32_t(b.s.size()));
            counts.push_back(uint32_t(c.size()));
            b.s += c;
            if (b.s.size() & 1) {
                b.u8(0);
            }
        }
        fields.push_back({chunk_fields_are_tiles ? 324u : 273u, 4, offsets});
        fields.push_back({chunk_fields_are_tiles ? 325u : 279u, 4, counts});
        std::sort(fields.begin(), fields.end(), [](const Field& x, const Field& y) { return x.tag < y.tag; });
        // values that do not fit an entry
        std::vector<uint32_t> at(fields.size(), 0);
        for (size_t i = 0; i < fields.size(); ++i) {
            const unsigned size = fields[i].type == 3 ? 2 : fields[i].type == 1 || fields[i].type == 7 ? 1 : 4;
            if (fields[i].values.size() * size > 4) {
                at[i] = uint32_t(b.s.size());
                for (uint32_t v : fields[i].values) {
                    size == 2 ? b.u16(v) : size == 1 ? b.u8(v) : b.u32(v);
                }
                if (b.s.size() & 1) {
                    b.u8(0);
                }
            }
        }
        const uint32_t ifd = uint32_t(b.s.size());
        for (int k = 0; k < 4; ++k) {
            b.s[size_t(4 + k)] = char(ifd >> (big ? 24 - 8 * k : 8 * k));
        }
        b.u16(unsigned(fields.size()));
        for (size_t i = 0; i < fields.size(); ++i) {
            const auto& fl = fields[i];
            const unsigned size = fl.type == 3 ? 2 : fl.type == 1 || fl.type == 7 ? 1 : 4;
            b.u16(fl.tag);
            b.u16(fl.type);
            b.u32(uint32_t(fl.values.size()));
            if (at[i]) {
                b.u32(at[i]);
            } else {
                Bytes v;
                v.big = big;
                for (uint32_t x : fl.values) {
                    size == 2 ? v.u16(x) : size == 1 ? v.u8(x) : v.u32(x);
                }
                v.s.resize(4, '\0');
                b.s += v.s;
            }
        }
        b.u32(0);
        return b.s;
    }
}

TEST(CodecFormats_Tests, TiffVariantsMadeHere) {
    // planar RGB, 2 strips per plane
    {
        const std::string r = "\x01\x02\x03\x04", g = "\x11\x12\x13\x14", bl = "\x21\x22\x23\x24";
        auto im = codec::tiff::decode(bytes(make_tiff({{256, 3, {2}}, {257, 3, {2}}, {258, 3, {8, 8, 8}}, {262, 3, {2}}, {277, 3, {3}}, {278, 3, {1}}, {284, 3, {2}}},
                                                      {r.substr(0, 2), r.substr(2), g.substr(0, 2), g.substr(2), bl.substr(0, 2), bl.substr(2)})));
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
        EXPECT_EQ(pixels_of(*im), std::string("\x01\x11\x21\x02\x12\x22\x03\x13\x23\x04\x14\x24", 12));
    }
    // tiles of 16 x 16 over a 20 x 18 gray image, PackBits
    {
        std::vector<std::string> tiles;
        std::string want(20 * 18, '\0');
        for (int t = 0; t < 4; ++t) {
            std::string raw(256, '\0');
            for (int y = 0; y < 16; ++y) {
                for (int x = 0; x < 16; ++x) {
                    const int gx = (t % 2) * 16 + x, gy = (t / 2) * 16 + y;
                    raw[size_t(y * 16 + x)] = char(gx * 7 + gy * 3);
                    if (gx < 20 && gy < 18) {
                        want[size_t(gy * 20 + gx)] = char(gx * 7 + gy * 3);
                    }
                }
            }
            std::vector<uint8_t> packed;
            codec::detail::tiff_codec::packbits(reinterpret_cast<const uint8_t*>(raw.data()), raw.size(), packed);
            tiles.emplace_back(reinterpret_cast<const char*>(packed.data()), packed.size());
        }
        auto im = codec::tiff::decode(bytes(make_tiff({{256, 3, {20}}, {257, 3, {18}}, {258, 3, {8}}, {259, 3, {32773}}, {262, 3, {1}}, {322, 3, {16}}, {323, 3, {16}}},
                                                      tiles, true)));
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
        EXPECT_EQ(pixels_of(*im), want);
    }
    // a palette of 4 bits; bilevel WhiteIsZero; 4-bit gray
    {
        std::vector<uint32_t> map(48, 0);
        map[1] = 65535;           // red of 1
        map[16 + 2] = 65535;      // green of 2
        auto im = codec::tiff::decode(bytes(make_tiff({{256, 3, {3}}, {257, 3, {1}}, {258, 3, {4}}, {262, 3, {3}}, {320, 3, map}}, {std::string("\x12\x00", 2)})));
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
        EXPECT_EQ(pixels_of(*im), std::string("\xff\x00\x00\x00\xff\x00\x00\x00\x00", 9));
        auto bw = codec::tiff::decode(bytes(make_tiff({{256, 3, {4}}, {257, 3, {1}}, {258, 3, {1}}, {262, 3, {0}}}, {std::string("\xa0", 1)})));
        ASSERT_TRUE(bw.has_value());
        EXPECT_EQ(pixels_of(*bw), std::string("\x00\xff\x00\xff", 4));
        auto g4 = codec::tiff::decode(bytes(make_tiff({{256, 3, {2}}, {257, 3, {1}}, {258, 3, {4}}, {262, 3, {1}}}, {std::string("\x0f", 1)})));
        ASSERT_TRUE(g4.has_value());
        EXPECT_EQ(pixels_of(*g4), std::string("\x00\xff", 2));
    }
    // associated alpha divided out; 16 bits big-endian
    {
        auto im = codec::tiff::decode(bytes(make_tiff({{256, 3, {1}}, {257, 3, {1}}, {258, 3, {8, 8, 8, 8}}, {262, 3, {2}}, {277, 3, {4}}, {338, 3, {1}}},
                                                      {std::string("\x40\x20\x00\x80", 4)})));
        ASSERT_TRUE(im.has_value());
        EXPECT_EQ(pixels_of(*im), std::string("\x80\x40\x00\x80", 4));
    }
    // JPEG in TIFF: the module's JPEG of a picture, with its tables apart
    {
        codec::image pic = picture(32, 16);
        auto jpg = *codec::jpeg::encode(pic, {.quality = 90});
        const std::string j(reinterpret_cast<const char*>(jpg.data()), jpg.size());
        auto im = codec::tiff::decode(bytes(make_tiff({{256, 3, {32}}, {257, 3, {16}}, {258, 3, {8, 8, 8}}, {259, 3, {7}}, {262, 3, {6}}, {277, 3, {3}}}, {j})));
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
        EXPECT_EQ(pixels_of(*im), pixels_of(*codec::jpeg::decode(jpg)));
    }
    // multi-page: written and read back
    {
        codec::image a = picture(10, 5), b = noise(3, 7, pixel_format::gray16);
        vector<codec::image> pages;
        pages.push_back(a);
        pages.push_back(b);
        auto file = codec::tiff::encode(pages);
        ASSERT_TRUE(file.has_value());
        auto all = codec::tiff::decode_all(*file);
        ASSERT_TRUE(all.has_value());
        ASSERT_EQ(all->size(), 2u);
        EXPECT_EQ(pixels_of((*all)[0]), pixels_of(a));
        EXPECT_EQ(pixels_of((*all)[1]), pixels_of(b));
    }
    // malformed: a loop of IFDs, a strip outside the file, an unknown compression, cut data
    {
        std::string loop = make_tiff({{256, 3, {1}}, {257, 3, {1}}, {258, 3, {8}}, {262, 3, {1}}}, {std::string("\x05", 1)});
        const uint32_t ifd = uint32_t(uint8_t(loop[4])) | uint32_t(uint8_t(loop[5])) << 8;
        const size_t next = ifd + 2 + 6 * 12;   // after the six fields
        loop[next] = loop[4];
        loop[next + 1] = loop[5];
        loop[next + 2] = loop[6];
        loop[next + 3] = loop[7];
        EXPECT_EQ(codec::tiff::decode_all(bytes(loop)).error().code(), codec::errc::corrupt);
        EXPECT_EQ(codec::tiff::decode(bytes(make_tiff({{256, 3, {1}}, {257, 3, {1}}, {258, 3, {8}}, {259, 3, {2}}, {262, 3, {1}}}, {std::string("\x05", 1)}))).error().code(),
                  codec::errc::unsupported);
        EXPECT_EQ(codec::tiff::decode(bytes(make_tiff({{256, 3, {4}}, {257, 3, {4}}, {258, 3, {8}}, {262, 3, {1}}}, {std::string("\x05", 1)}))).error().code(),
                  codec::errc::unexpected_end);
        EXPECT_EQ(codec::tiff::decode(bytes(std::string("II\x2b\0\x08\0\0\0", 8))).error().code(), codec::errc::unsupported);
        EXPECT_EQ(codec::tiff::decode(bytes(std::string("IX\x2a\0", 4))).error().code(), codec::errc::unexpected_end);
        EXPECT_EQ(codec::tiff::decode(bytes(make_tiff({{256, 4, {100000}}, {257, 4, {100000}}, {258, 3, {8}}, {262, 3, {1}}}, {std::string("\x05", 1)}))).error().code(),
                  codec::errc::too_large);
    }
}

// Gray of 1, 2 and 4 bits with alpha: the alpha was kept unscaled (1 of 1
// bit read as 1 of 255, almost transparent); the horizontal predictor over
// samples under 8 bits was ignored, the image read as if it had none

// Tiles of 16-bit RGB with the horizontal predictor, in both byte orders,
// over a page they overhang (20 x 18 under four tiles of 16 x 16): written
// straight into the image (memory survey E2), each sample where the page's
// samples put it. The samples by the formula below, differenced along each
// tile's row as TIFF 6.0 section 14 says, written in the file's order
TEST(CodecFormats_Tests, TiffSixteenBitTilesWithThePredictor) {
    auto value = [](uint32_t x, uint32_t y, unsigned c) { return uint16_t(x * 1000 + y * 37 + c * 5000 + 11); };
    for (bool big : {false, true}) {
        std::vector<std::string> tiles;
        for (uint32_t t = 0; t < 4; ++t) {
            Bytes raw;
            raw.big = big;
            for (uint32_t y = 0; y < 16; ++y) {
                for (uint32_t x = 0; x < 16; ++x) {
                    for (unsigned c = 0; c < 3; ++c) {
                        const uint32_t gx = (t % 2) * 16 + x, gy = (t / 2) * 16 + y;
                        const uint16_t v = value(gx, gy, c), left = x ? value(gx - 1, gy, c) : 0;
                        raw.u16(uint16_t(v - left));
                    }
                }
            }
            tiles.push_back(raw.s);
        }
        auto im = codec::tiff::decode(bytes(make_tiff({{256, 3, {20}}, {257, 3, {18}}, {258, 3, {16, 16, 16}}, {259, 3, {1}}, {262, 3, {2}}, {277, 3, {3}},
                                                       {317, 3, {2}}, {322, 3, {16}}, {323, 3, {16}}},
                                                      tiles, true, big)));
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
        ASSERT_EQ(im->format(), pixel_format::rgb16);
        std::string want;
        for (uint32_t y = 0; y < 18; ++y) {
            for (uint32_t x = 0; x < 20; ++x) {
                for (unsigned c = 0; c < 3; ++c) {
                    const uint16_t v = value(x, y, c);
                    want.append(reinterpret_cast<const char*>(&v), 2);   // the machine's order, as the image holds it
                }
            }
        }
        EXPECT_EQ(pixels_of(*im), want) << (big ? "MM" : "II");
    }
}

// A Deflate strip inflated straight into the image's rows (memory survey
// E2): one that holds more than its rows gives its rows (libtiff does), one
// shorter is unexpected_end, one whose Adler-32 is wrong or that is no zlib
// stream is corrupt, as before
TEST(CodecFormats_Tests, TiffDeflateStripBoundaries) {
    const std::string rows = std::string(64 * 8, '\x2a');
    auto page = [&](const std::string& strip) {
        return codec::tiff::decode(bytes(make_tiff({{256, 3, {64}}, {257, 3, {8}}, {258, 3, {8}}, {259, 3, {8}}, {262, 3, {1}}}, {strip})));
    };
    auto z = [](const std::string& d) {
        auto c = compress::zlib::compress(bytes(d));
        return std::string(reinterpret_cast<const char*>(c.data()), c.size());
    };
    auto exact = page(z(rows));
    ASSERT_TRUE(exact.has_value()) << exact.error().message().as_string_view();
    EXPECT_EQ(pixels_of(*exact), rows);
    auto longer = page(z(rows + std::string(1000, '\x07')));
    ASSERT_TRUE(longer.has_value()) << longer.error().message().as_string_view();
    EXPECT_EQ(pixels_of(*longer), rows);
    auto shorter = page(z(rows.substr(0, rows.size() - 1)));
    ASSERT_FALSE(shorter.has_value());
    EXPECT_EQ(shorter.error().code(), codec::errc::unexpected_end);
    std::string wrong = z(rows);
    wrong.back() = char(wrong.back() ^ 1);   // the Adler-32's last byte
    auto checked = page(wrong);
    ASSERT_FALSE(checked.has_value());
    EXPECT_EQ(checked.error().code(), codec::errc::corrupt);
    auto none = page(std::string("\x00\x00\x00\x00", 4));
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().code(), codec::errc::corrupt);
}

TEST(CodecFormats_Tests, TiffUnder8BitsAlphaAndPredictor) {
    // 2 × 1, 1 bit: (gray 1, alpha 1), (gray 0, alpha 1) = 1101 0000
    auto one = codec::tiff::decode(bytes(make_tiff({{256, 3, {2}}, {257, 3, {1}}, {258, 3, {1, 1}}, {262, 3, {1}}, {277, 3, {2}}, {338, 3, {2}}},
                                                   {std::string("\xd0", 1)})));
    ASSERT_TRUE(one.has_value()) << one.error().message().as_string_view();
    EXPECT_EQ(one->format(), pixel_format::gray_alpha8);
    EXPECT_EQ(pixels_of(*one), std::string("\xff\xff\x00\xff", 4));
    // 2 bits: (3, 2), (1, 0) = 1110 0100; WhiteIsZero inverts the gray only
    auto two = codec::tiff::decode(bytes(make_tiff({{256, 3, {2}}, {257, 3, {1}}, {258, 3, {2, 2}}, {262, 3, {0}}, {277, 3, {2}}, {338, 3, {2}}},
                                                   {std::string("\xe4", 1)})));
    ASSERT_TRUE(two.has_value()) << two.error().message().as_string_view();
    EXPECT_EQ(pixels_of(*two), std::string("\x00\xaa\xaa\x00", 4));
    // 4 bits: (15, 5) = 1111 0101
    auto four = codec::tiff::decode(bytes(make_tiff({{256, 3, {1}}, {257, 3, {1}}, {258, 3, {4, 4}}, {262, 3, {1}}, {277, 3, {2}}, {338, 3, {2}}},
                                                    {std::string("\xf5", 1)})));
    ASSERT_TRUE(four.has_value()) << four.error().message().as_string_view();
    EXPECT_EQ(pixels_of(*four), std::string("\xff\x55", 2));
    // the horizontal predictor at 1, 2 and 4 bits: unsupported (as libtiff); at 8 bits read
    for (uint32_t bits : {1u, 2u, 4u}) {
        auto p = codec::tiff::decode(bytes(make_tiff({{256, 3, {2}}, {257, 3, {1}}, {258, 3, {bits}}, {262, 3, {1}}, {317, 3, {2}}}, {std::string("\x50", 1)})));
        ASSERT_FALSE(p.has_value()) << bits;
        EXPECT_EQ(p.error().code(), codec::errc::unsupported) << bits;
    }
    auto eight = codec::tiff::decode(bytes(make_tiff({{256, 3, {2}}, {257, 3, {1}}, {258, 3, {8}}, {262, 3, {1}}, {317, 3, {2}}}, {std::string("\x10\x05", 2)})));
    ASSERT_TRUE(eight.has_value());
    EXPECT_EQ(pixels_of(*eight), std::string("\x10\x15", 2));
}

namespace {
    // The tags of a little-endian TIFF's first IFD, in order
    std::vector<unsigned> tiff_tags(const vector<byte>& file) {
        const auto* p = reinterpret_cast<const uint8_t*>(file.data());
        auto u16 = [&](size_t at) { return unsigned(p[at]) | unsigned(p[at + 1]) << 8; };
        const size_t ifd = size_t(u16(4)) | size_t(u16(6)) << 16;
        std::vector<unsigned> tags;
        for (unsigned i = 0; i < u16(ifd); ++i) {
            tags.push_back(u16(ifd + 2 + 12 * i));
        }
        return tags;
    }
}

// TIFF 6.0 requires XResolution, YResolution and ResolutionUnit of every
// baseline image; the writer left them out (72 pixels an inch now, as BMP)
TEST(CodecFormats_Tests, TiffWritesTheResolution) {
    for (auto comp : {codec::tiff::compression::none, codec::tiff::compression::lzw}) {
        const vector<byte> file = codec::tiff::encode(picture(9, 5), {.compression = comp}).value();
        const auto tags = tiff_tags(file);
        for (unsigned t : {282u, 283u, 296u}) {
            EXPECT_NE(std::find(tags.begin(), tags.end(), t), tags.end()) << t;
        }
        EXPECT_TRUE(std::is_sorted(tags.begin(), tags.end()));
        const auto* p = reinterpret_cast<const uint8_t*>(file.data());
        auto u16 = [&](size_t at) { return unsigned(p[at]) | unsigned(p[at + 1]) << 8; };
        auto u32 = [&](size_t at) { return size_t(u16(at)) | size_t(u16(at + 2)) << 16; };
        const size_t ifd = u32(4);
        for (unsigned i = 0; i < u16(ifd); ++i) {
            const size_t e = ifd + 2 + 12 * i;
            if (u16(e) == 282 || u16(e) == 283) {
                EXPECT_EQ(u16(e + 2), 5u);   // RATIONAL
                EXPECT_EQ(u32(e + 4), 1u);
                EXPECT_EQ(u32(u32(e + 8)), 72u);
                EXPECT_EQ(u32(u32(e + 8) + 4), 1u);
            } else if (u16(e) == 296) {
                EXPECT_EQ(u16(e + 8), 2u);   // inches
            }
        }
        EXPECT_EQ(pixels_of(*codec::tiff::decode(file)), pixels_of(picture(9, 5)));
    }
}

// The check of 4 GB covered only the strips: the tables, the ICC profile
// and the IFD after them were appended past it with offsets cut to 32
// bits, and the file reported written. A limit set small through the
// writer's test hook stands for 4 GB.
TEST(CodecFormats_Tests, TiffPartsPastTheOffsetsAreRefused) {
    codec::image im = noise(40, 40, pixel_format::rgb8, 9);   // 4800 bytes: one strip
    vector<codec::image> pages;
    pages.push_back(im);
    span<const codec::image> one(pages.data(), pages.size());
    vector<byte> plain;
    codec::detail::VectorSink ps{plain, nullopt};
    ASSERT_TRUE(codec::detail::tiff_encode(one, {}, ps));
    EXPECT_EQ(codec::detail::TiffFileMax, 0xFFFFFFFFu);
    // a profile of 4000 bytes after strips that fit: refused, nothing written
    pages[0].set_icc(codec_test::bytes(std::string(4000, 'p')));
    vector<byte> past;
    codec::detail::VectorSink xs{past, nullopt};
    EXPECT_FALSE(codec::detail::tiff_encode(one, {}, xs, plain.size() + 1000));
    ASSERT_TRUE(xs.failure);
    EXPECT_EQ(xs.failure->code(), codec::errc::invalid_argument);
    EXPECT_EQ(past.size(), 0u);
    // room for it (and the padding): written, and read back with the profile
    vector<byte> fits;
    codec::detail::VectorSink fs{fits, nullopt};
    ASSERT_TRUE(codec::detail::tiff_encode(one, {}, fs, plain.size() + 4000 + 64));
    EXPECT_EQ(codec::tiff::decode(fits)->icc().size(), 4000u);
    // the IFD alone past the limit; the strips past it
    vector<byte> ifd_past, strips_past;
    codec::detail::VectorSink is{ifd_past, nullopt}, ss{strips_past, nullopt};
    pages[0] = im;
    EXPECT_FALSE(codec::detail::tiff_encode(one, {}, is, plain.size() - 10));
    EXPECT_FALSE(codec::detail::tiff_encode(one, {}, ss, 4000));
    EXPECT_EQ(is.failure->code(), codec::errc::invalid_argument);
    EXPECT_EQ(ss.failure->code(), codec::errc::invalid_argument);
    // two pages: the second's IFD past the limit refuses the whole file
    pages.push_back(im);
    span<const codec::image> two(pages.data(), pages.size());
    vector<byte> both;
    codec::detail::VectorSink bs{both, nullopt};
    EXPECT_FALSE(codec::detail::tiff_encode(two, {}, bs, 2 * plain.size() - 20));
    EXPECT_EQ(both.size(), 0u);
}

TEST(CodecFormats_Tests, TiffLzwAgainstItsOwnWriterAtEveryWidth) {
    // strings long enough to pass 512, 1024, 2048 and 4094 entries
    std::mt19937 rng(3);
    for (size_t n : {size_t(1), size_t(2), size_t(510), size_t(511), size_t(5000), size_t(100000)}) {
        for (int kind = 0; kind < 3; ++kind) {
            std::vector<uint8_t> in(n);
            for (auto& v : in) {
                v = kind == 0 ? uint8_t(rng()) : kind == 1 ? uint8_t(rng() % 4) : uint8_t(7);
            }
            std::vector<uint8_t> z;
            codec::detail::tiff_codec::LzwWriter w;
            w.write(in.data(), n, z);
            w.finish(z);
            std::vector<uint8_t> out(n);
            bool ok;
            ASSERT_EQ(codec::detail::tiff_codec::unlzw(z.data(), z.size(), out.data(), n, ok), n);
            ASSERT_TRUE(ok);
            ASSERT_EQ(out, in) << n << " " << kind;
        }
    }
}

// ---------------------------------------------------------------- ICO

TEST(CodecFormats_Tests, IcoRoundTripsAndOracles) {
    vector<codec::image> sizes;
    sizes.push_back(noise(16, 16, pixel_format::rgba8, 1));
    sizes.push_back(picture(32, 32));
    sizes.push_back(noise(256, 256, pixel_format::rgba8, 2));
    auto file = codec::ico::encode(sizes);
    ASSERT_TRUE(file.has_value());
    auto all = codec::ico::decode_all(*file);
    ASSERT_TRUE(all.has_value()) << all.error().message().as_string_view();
    ASSERT_EQ(all->size(), 3u);
    // BMP entries: alpha 0 pixels transparent black? the color is kept with its alpha
    EXPECT_EQ(rgba8((*all)[0]), rgba8(sizes[0]));
    EXPECT_EQ(rgba8((*all)[1]), rgba8(sizes[1]));
    EXPECT_EQ(rgba8((*all)[2]), rgba8(sizes[2]));
    auto largest = codec::ico::decode(*file);
    ASSERT_TRUE(largest.has_value());
    EXPECT_EQ(largest->width(), 256u);
    // CUR, and through load and save
    auto cur = codec::ico::encode(picture(24, 24), {.cursor = true, .hotspot_x = 3, .hotspot_y = 4});
    ASSERT_TRUE(cur.has_value());
    EXPECT_EQ(rgba8(*codec::ico::decode(*cur)), rgba8(picture(24, 24)));
    if (have_ffmpeg()) {
        const std::string theirs = ffmpeg_make(picture(48, 48).convert(pixel_format::rgba8), "theirs.ico", "-f ico");
        ASSERT_FALSE(theirs.empty());
        auto back = codec::ico::decode(bytes(theirs));
        ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
        EXPECT_EQ(rgba8(*back), ffmpeg_rgba(save_text("theirs.ico", theirs)));
        EXPECT_EQ(ffmpeg_rgba(save_bytes("ours.ico", *codec::ico::encode(picture(48, 48)))), rgba8(picture(48, 48)));
    }
    // refusals and malformed
    EXPECT_EQ(codec::ico::encode(picture(257, 10)).error().code(), codec::errc::invalid_argument);
    vector<codec::image> none;
    EXPECT_EQ(codec::ico::encode(none).error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::ico::decode(bytes(std::string("\0\0\1\0\0\0", 6))).error().code(), codec::errc::corrupt);
    EXPECT_EQ(codec::ico::decode(bytes(std::string("\0\0\1\0\1\0", 6))).error().code(), codec::errc::unexpected_end);
    vector<byte> cut(file->begin(), file->begin() + 100);
    EXPECT_FALSE(codec::ico::decode(cut).has_value());
}

// Entries of the same data (offset and size) decoded once, their images
// one image's copies (DESIGN 564 (7)): they share pixels and count once
// against max_total_pixels. Entries of other data, or of the same offset
// and another size, are decoded each; the order of the directory kept
TEST(CodecFormats_Tests, IcoEntriesOfTheSameDataShareOneImage) {
    vector<codec::image> two;
    two.push_back(noise(16, 16, pixel_format::rgba8, 6));
    two.push_back(noise(32, 32, pixel_format::rgba8, 7));
    auto file = codec::ico::encode(two);
    ASSERT_TRUE(file.has_value());
    // the directory again with its two entries repeated: A B A B A (offsets
    // of the first two copied), and an entry of A's offset one byte shorter
    std::string f(reinterpret_cast<const char*>(file->data()), file->size());
    const std::string a = f.substr(6, 16), b = f.substr(22, 16);
    std::string shorter = a;
    const uint32_t a_size = uint32_t(uint8_t(a[8])) | uint32_t(uint8_t(a[9])) << 8 | uint32_t(uint8_t(a[10])) << 16 | uint32_t(uint8_t(a[11])) << 24;
    const uint32_t cut = a_size - 1;
    for (int k = 0; k < 4; ++k) {
        shorter[size_t(8 + k)] = char(cut >> (8 * k));
    }
    std::string dir = a + b + a + b + a;
    const uint32_t extra = 16 * 3;   // the directory grows by three entries: every offset moves
    auto moved = [&](std::string e) {
        const uint32_t at = uint32_t(uint8_t(e[12])) | uint32_t(uint8_t(e[13])) << 8 | uint32_t(uint8_t(e[14])) << 16 | uint32_t(uint8_t(e[15])) << 24;
        for (int k = 0; k < 4; ++k) {
            e[size_t(12 + k)] = char((at + extra) >> (8 * k));
        }
        return e;
    };
    std::string entries;
    for (const std::string& e : {a, b, a, b, a}) {
        entries += moved(e);
    }
    std::string out = f.substr(0, 4) + std::string{5, 0} + entries + f.substr(38);
    auto all = codec::ico::decode_all(bytes(out));
    ASSERT_TRUE(all.has_value()) << all.error().message().as_string_view();
    ASSERT_EQ(all->size(), 5u);
    EXPECT_EQ((*all)[0].width(), 16u);
    EXPECT_EQ((*all)[1].width(), 32u);
    EXPECT_EQ(rgba8((*all)[0]), rgba8(two[0]));
    EXPECT_EQ(rgba8((*all)[1]), rgba8(two[1]));
    EXPECT_EQ((*all)[2].pixels().data(), (*all)[0].pixels().data());
    EXPECT_EQ((*all)[4].pixels().data(), (*all)[0].pixels().data());
    EXPECT_EQ((*all)[3].pixels().data(), (*all)[1].pixels().data());
    // the two images' pixels counted once each: a total of exactly them passes
    codec::decode_options o;
    o.limits.max_pixels = 32 * 32;
    o.limits.max_total_pixels = 16 * 16 + 32 * 32;
    EXPECT_TRUE(codec::ico::decode_all(bytes(out), o).has_value());
    o.limits.max_total_pixels = 16 * 16 + 32 * 32 - 1;
    EXPECT_EQ(codec::ico::decode_all(bytes(out), o).error().code(), codec::errc::too_large);
    // A's offset with another size is other data: decoded on its own (one
    // byte short of A's entry: refused, or an image of its own), never taken
    // for A's image
    const std::string other = f.substr(0, 4) + std::string{2, 0} + a + shorter + f.substr(38);
    auto r = codec::ico::decode_all(bytes(other));
    if (r) {
        ASSERT_EQ(r->size(), 2u);
        EXPECT_NE((*r)[1].pixels().data(), (*r)[0].pixels().data());
    }
}

// The directory's offsets are 32 bits: a file past 4 GB was written with
// the later entries' offsets wrapped. A limit set small through the
// encoder's test hook stands for 4 GB; the file is refused before a byte
// is written.
TEST(CodecFormats_Tests, IcoFilePastItsOffsetsIsRefused) {
    vector<codec::image> images;
    images.push_back(noise(16, 16, pixel_format::rgba8, 3));
    images.push_back(noise(256, 256, pixel_format::rgba8, 4));   // PNG inside
    images.push_back(noise(20, 20, pixel_format::rgba8, 5));
    span<const codec::image> all(images.data(), images.size());
    vector<byte> whole;
    codec::detail::VectorSink ws{whole, nullopt};
    ASSERT_TRUE(codec::detail::ico_encode(all, {}, ws));
    EXPECT_EQ(whole.size(), codec::ico::encode(images)->size());
    // the file just fits: written whole
    vector<byte> fits;
    codec::detail::VectorSink fs{fits, nullopt};
    EXPECT_TRUE(codec::detail::ico_encode(all, {}, fs, whole.size()));
    EXPECT_EQ(fits.size(), whole.size());
    // a byte past: invalid_argument, nothing written
    vector<byte> past;
    codec::detail::VectorSink ps{past, nullopt};
    EXPECT_FALSE(codec::detail::ico_encode(all, {}, ps, whole.size() - 1));
    ASSERT_TRUE(ps.failure);
    EXPECT_EQ(ps.failure->code(), codec::errc::invalid_argument);
    EXPECT_EQ(past.size(), 0u);
    EXPECT_EQ(codec::detail::IcoFileMax, 0xFFFFFFFFu);
}

// ---------------------------------------------------------------- the module

TEST(CodecFormats_Tests, SniffDecodeLoadSave) {
    codec::image im = picture(20, 12);
    struct Case {
        const char* ext;
        codec::format f;
    };
    for (Case c : {Case{"bmp", codec::format::bmp}, Case{"tif", codec::format::tiff}, Case{"tiff", codec::format::tiff}, Case{"ico", codec::format::ico},
                   Case{"cur", codec::format::ico}, Case{"qoi", codec::format::qoi}, Case{"ppm", codec::format::pnm}, Case{"pgm", codec::format::pnm},
                   Case{"pbm", codec::format::pnm}, Case{"pam", codec::format::pnm}, Case{"pnm", codec::format::pnm}}) {
        const std::string path = scratch(std::string("saved.") + c.ext);
        auto r = im.save(string(path.c_str()));
        ASSERT_TRUE(r.has_value()) << c.ext << " " << r.error().message().as_string_view();
        std::ifstream f(path, std::ios::binary);
        const std::string data((std::istreambuf_iterator<char>(f)), {});
        EXPECT_EQ(codec::sniff(bytes(data)), c.f) << c.ext;
        auto back = codec::load(string(path.c_str()));
        ASSERT_TRUE(back.has_value()) << c.ext << " " << back.error().message().as_string_view();
        EXPECT_EQ(back->width(), 20u);
        // through a stream in pieces as from memory
        vector<byte> v = bytes_of(data);
        tracked_ptr<pieces> p = make_tracked<pieces>(&v, 7);
        auto streamed = codec::decode(io::reader(p));
        ASSERT_TRUE(streamed.has_value()) << c.ext;
        EXPECT_EQ(pixels_of(*streamed), pixels_of(*back)) << c.ext;
    }
    // the streams' bytes the vectors'
    {
        vector<byte> a, b2, c2, d;
        tracked_ptr<collect> ca = make_tracked<collect>(&a);
        tracked_ptr<collect> cb = make_tracked<collect>(&b2);
        tracked_ptr<collect> cc = make_tracked<collect>(&c2);
        tracked_ptr<collect> cd = make_tracked<collect>(&d);
        ASSERT_TRUE(codec::bmp::encode(im, io::writer(ca)).has_value());
        ASSERT_TRUE(codec::tiff::encode(im, io::writer(cb)).has_value());
        ASSERT_TRUE(codec::qoi::encode(im, io::writer(cc)).has_value());
        ASSERT_TRUE(codec::pnm::encode(im, io::writer(cd)).has_value());
        EXPECT_EQ(a, *codec::bmp::encode(im));
        EXPECT_EQ(b2, *codec::tiff::encode(im));
        EXPECT_EQ(c2, *codec::qoi::encode(im));
        EXPECT_EQ(d, *codec::pnm::encode(im));
    }
    // decode_options: want and the limits
    vector<byte> q = *codec::qoi::encode(im);
    EXPECT_EQ(codec::decode(q, {.want = pixel_format::gray16})->format(), pixel_format::gray16);
    EXPECT_EQ(codec::decode(q, {.limits = {.max_pixels = 100}}).error().code(), codec::errc::too_large);
    EXPECT_EQ(codec::qoi::decode(q, {.want = pixel_format(99)}).error().code(), codec::errc::invalid_argument);
}

// ---------------------------------------------------------------- the forms no reference read (inventory 1273)

namespace {
    // ffmpeg's pixels of a file in a pixel format of its own naming, or of
    // the stream `map` of it; the run counted, a run the cap ended too
    struct FfmpegRead {
        bool ok = false;
        std::string pixels;
        std::string err;
    };

    FfmpegRead ffmpeg_pixels(const std::string& path, const std::string& pix_fmt, int& runs, int& capped, const std::string& before_input = "",
                             const std::string& map = "") {
        const capped_run r = run_capped("ffmpeg -v error " + before_input + " -i '" + path + "' " + (map.empty() ? "" : "-map " + map + " ") +
                                        "-frames:v 1 -f rawvideo -pix_fmt " + pix_fmt + " -");
        ++runs;
        capped += r.capped ? 1 : 0;
        return {r.status == 0 && r.err.empty(), r.out, r.err};
    }

    // black where the gray is below half (PBM's rule, the encoder's)
    codec::image thresholded(const codec::image& im) {
        codec::image g = im.convert(pixel_format::gray8);
        for (auto& b : g.pixels()) {
            b = std::byte(uint8_t(b) < 128 ? 0 : 255);
        }
        return g;
    }

    // A field of tiffinfo's text for directory `dir`: the rest of the line
    // after "<name>: ", "" when absent
    std::string tiffinfo_field(const std::string& info, int dir, const std::string& name) {
        const std::string head = "=== TIFF directory " + std::to_string(dir) + " ===";
        size_t at = info.find(head);
        if (at == std::string::npos) {
            return "";
        }
        const size_t end = info.find("=== TIFF directory", at + head.size());
        at = info.find(name + ": ", at);
        if (at == std::string::npos || at > end) {
            return "";
        }
        at += name.size() + 2;
        return info.substr(at, info.find('\n', at) - at);
    }
}

// PBM, PGM, PPM and PAM as the module writes them, raw and plain, read by
// ffmpeg (no other reference of the Netpbm forms is on this machine): every
// depth and channel layout the writer has (PBM's one bit, 8 and 16 bits of
// gray, of gray and alpha in PAM, of RGB, of RGBA in PAM), images of one
// pixel, of an odd width (PBM's rows padded to a byte), and of 1031 x 517;
// ffmpeg's samples are the image's as the format holds it, byte for byte
// in ffmpeg's own pixel format of the layout. About 70 runs of ffmpeg
TEST(CodecFormats_Tests, PnmEveryFormReadByFfmpeg) {
    if (!have_ffmpeg()) {
        GTEST_SKIP() << "no ffmpeg: no reference reads the Netpbm forms";
    }
    using kind = codec::pnm::kind;
    struct Form {
        kind k;
        pixel_format source;
        pixel_format held;   // what the file holds of the source
        const char* pix;     // ffmpeg's pixel format of that layout
    };
    const Form forms[] = {
        {kind::pbm, pixel_format::gray8, pixel_format::gray8, "gray"},
        {kind::pbm, pixel_format::rgb8, pixel_format::gray8, "gray"},
        {kind::pgm, pixel_format::gray8, pixel_format::gray8, "gray"},
        {kind::pgm, pixel_format::gray16, pixel_format::gray16, "gray16le"},
        {kind::pgm, pixel_format::rgb8, pixel_format::gray8, "gray"},
        {kind::ppm, pixel_format::rgb8, pixel_format::rgb8, "rgb24"},
        {kind::ppm, pixel_format::rgb16, pixel_format::rgb16, "rgb48le"},
        {kind::ppm, pixel_format::gray_alpha8, pixel_format::rgb8, "rgb24"},
        {kind::pam, pixel_format::gray8, pixel_format::gray8, "gray"},
        {kind::pam, pixel_format::gray16, pixel_format::gray16, "gray16le"},
        {kind::pam, pixel_format::gray_alpha8, pixel_format::gray_alpha8, "ya8"},
        {kind::pam, pixel_format::gray_alpha16, pixel_format::gray_alpha16, "ya16le"},
        {kind::pam, pixel_format::rgb8, pixel_format::rgb8, "rgb24"},
        {kind::pam, pixel_format::rgb16, pixel_format::rgb16, "rgb48le"},
        {kind::pam, pixel_format::rgba8, pixel_format::rgba8, "rgba"},
        {kind::pam, pixel_format::rgba16, pixel_format::rgba16, "rgba64le"},
    };
    int runs = 0, capped = 0;
    for (const Form& form : forms) {
        for (bool plain : {false, true}) {
            if (plain && form.k == kind::pam) {
                continue;   // PAM has no plain form
            }
            for (auto [w, h] : {std::pair<uint32_t, uint32_t>{1, 1}, std::pair<uint32_t, uint32_t>{13, 7}, std::pair<uint32_t, uint32_t>{1031, 517}}) {
                if (plain && w > 100) {
                    continue;
                }
                const std::string what = std::to_string(int(form.k)) + " from " + std::to_string(int(form.source)) + (plain ? " plain " : " raw ") +
                                         std::to_string(w) + "x" + std::to_string(h);
                const codec::image im = noise(w, h, form.source, w + uint32_t(form.source) * 7 + plain);
                auto file = codec::pnm::encode(im, {.kind = form.k, .plain = plain});
                ASSERT_TRUE(file) << what;
                const codec::image want = form.k == kind::pbm ? thresholded(im) : im.convert(form.held);
                const FfmpegRead theirs = ffmpeg_pixels(save_bytes("form.pnm", *file), form.pix, runs, capped);
                ASSERT_TRUE(theirs.ok) << what << ": " << theirs.err;
                EXPECT_EQ(theirs.pixels, pixels_of(want)) << what;
            }
        }
    }
    EXPECT_EQ(capped, 0);
    RecordProperty("ffmpeg_runs", runs);
}

// An ICO of several entries and a CUR, read by ffmpeg entry by entry (its
// ico demuxer gives each entry a stream; a CUR it is told is one, -f ico,
// since its probe looks for type 1 alone): BMP entries of 1 x 1 to 48 x 30,
// RGBA with every alpha, opaque RGB and gray, and a PNG entry of 256; the
// directory's fields as the format puts them (type 1 or 2; a cursor's
// hotspot where an icon's planes and bit count stand, by Microsoft's
// layout of the directory), which no reference shows. About 14 runs of
// ffmpeg
TEST(CodecFormats_Tests, IcoAndCurOfSeveralEntriesReadByFfmpeg) {
    vector<codec::image> entries;
    entries.push_back(noise(1, 1, pixel_format::rgba8, 31));
    entries.push_back(noise(16, 16, pixel_format::rgba8, 32));
    entries.push_back(picture(32, 32));
    entries.push_back(noise(48, 30, pixel_format::gray8, 33));
    entries.push_back(noise(256, 256, pixel_format::rgba8, 34));
    int runs = 0, capped = 0;
    for (bool cursor : {false, true}) {
        auto file = codec::ico::encode(entries, {.cursor = cursor, .hotspot_x = 5, .hotspot_y = 7});
        ASSERT_TRUE(file) << cursor;
        const std::string f(reinterpret_cast<const char*>(file->data()), file->size());
        auto le16 = [&](size_t at) { return unsigned(uint8_t(f[at])) | unsigned(uint8_t(f[at + 1])) << 8; };
        EXPECT_EQ(le16(0), 0u);
        EXPECT_EQ(le16(2), cursor ? 2u : 1u);
        ASSERT_EQ(le16(4), entries.size());
        for (size_t i = 0; i < entries.size(); ++i) {
            const size_t e = 6 + 16 * i;
            EXPECT_EQ(unsigned(uint8_t(f[e])), entries[i].width() % 256) << i;   // 0 for 256
            EXPECT_EQ(unsigned(uint8_t(f[e + 1])), entries[i].height() % 256) << i;
            EXPECT_EQ(le16(e + 4), cursor ? 5u : 1u) << i;    // planes, or the hotspot's x
            EXPECT_EQ(le16(e + 6), cursor ? 7u : 32u) << i;   // bits a pixel, or the hotspot's y
        }
        if (!have_ffmpeg()) {
            continue;
        }
        const std::string path = save_bytes(cursor ? "several.cur" : "several.ico", *file);
        const capped_run probe = run_capped("ffprobe -v error -f ico -show_entries stream=width,height -of csv=p=0 '" + path + "'");
        ++runs;
        capped += probe.capped ? 1 : 0;
        std::string sides;
        for (const codec::image& im : entries) {
            sides += std::to_string(im.width()) + "," + std::to_string(im.height()) + "\n";
        }
        EXPECT_EQ(probe.out, sides) << cursor;
        for (size_t i = 0; i < entries.size(); ++i) {
            const FfmpegRead theirs = ffmpeg_pixels(path, "rgba", runs, capped, "-f ico", "0:" + std::to_string(i));
            ASSERT_TRUE(theirs.ok) << cursor << " " << i << ": " << theirs.err;
            EXPECT_EQ(theirs.pixels, rgba8(entries[i])) << cursor << " " << i;
        }
    }
    EXPECT_EQ(capped, 0);
    if (!have_ffmpeg()) {
        GTEST_SKIP() << "the directory's fields checked; no ffmpeg to read the entries";
    }
}

// A TIFF of several pages, one of each pixel format the writer keeps (gray,
// gray and alpha, RGB and RGBA at 8 and 16 bits, CMYK), of one pixel to
// 1031 x 517, in each compression, read by libtiff's own tools: tiffinfo
// lists every directory with its sides, samples, bits, compression,
// predictor and photometric interpretation as the TIFF 6.0 specification
// gives them, and tiffcp takes each page out uncompressed (libtiff's
// reading of its strips), which is the page's pixels. ffmpeg reads the
// first page only. About 100 runs of libtiff's tools
TEST(CodecFormats_Tests, TiffOfSeveralPagesReadByLibtiff) {
    if (!have_program("tiffinfo") || !have_program("tiffcp")) {
        GTEST_SKIP() << "no tiffinfo or tiffcp (libtiff's tools): no reference reads the pages after the first";
    }
    struct Page {
        pixel_format f;
        uint32_t w, h;
        const char* samples;
        const char* bits;
        const char* photometric;
    };
    const Page kinds[] = {
        {pixel_format::gray8, 1, 1, "1", "8", "min-is-black"},
        {pixel_format::gray_alpha8, 13, 7, "2", "8", "min-is-black"},
        {pixel_format::rgb8, 1031, 517, "3", "8", "RGB color"},
        {pixel_format::rgba8, 64, 40, "4", "8", "RGB color"},
        {pixel_format::gray16, 77, 33, "1", "16", "min-is-black"},
        {pixel_format::gray_alpha16, 5, 300, "2", "16", "min-is-black"},
        {pixel_format::rgb16, 300, 5, "3", "16", "RGB color"},
        {pixel_format::rgba16, 31, 17, "4", "16", "RGB color"},
        {pixel_format::cmyk8, 40, 21, "4", "8", "separated"},
    };
    vector<codec::image> pages;
    for (const Page& p : kinds) {
        pages.push_back(p.f == pixel_format::rgb8 ? picture(p.w, p.h) : noise(p.w, p.h, p.f, p.w * 3 + p.h));
    }
    using c = codec::tiff::compression;
    int runs = 0, capped = 0;
    for (auto [comp, name] : {std::pair{c::none, "None"}, std::pair{c::lzw, "LZW"}, std::pair{c::deflate, "AdobeDeflate"}}) {
        auto file = codec::tiff::encode(span<const codec::image>(pages.data(), pages.size()), {.compression = comp});
        ASSERT_TRUE(file) << name;
        const std::string path = save_bytes(std::string("pages_") + name + ".tif", *file);
        const capped_run info = run_capped("tiffinfo '" + path + "'");
        ++runs;
        capped += info.capped ? 1 : 0;
        ASSERT_EQ(info.status, 0) << name << ": " << info.err;
        EXPECT_EQ(info.err, "") << name;
        for (size_t i = 0; i < pages.size(); ++i) {
            const Page& p = kinds[i];
            const int d = int(i);
            const std::string what = std::string(name) + " page " + std::to_string(i);
            EXPECT_EQ(tiffinfo_field(info.out, d, "Image Width"), std::to_string(p.w) + " Image Length: " + std::to_string(p.h)) << what;
            EXPECT_EQ(tiffinfo_field(info.out, d, "Samples/Pixel"), p.samples) << what;
            EXPECT_EQ(tiffinfo_field(info.out, d, "Bits/Sample"), p.bits) << what;
            EXPECT_EQ(tiffinfo_field(info.out, d, "Compression Scheme"), name) << what;
            EXPECT_EQ(tiffinfo_field(info.out, d, "Photometric Interpretation"), p.photometric) << what;
            EXPECT_EQ(tiffinfo_field(info.out, d, "Predictor").empty(), comp == c::none) << what;
            const bool alpha = p.samples == std::string("2") || (p.samples == std::string("4") && p.f != pixel_format::cmyk8);
            EXPECT_EQ(tiffinfo_field(info.out, d, "Extra Samples").find("unassoc-alpha") != std::string::npos, alpha) << what;
            const std::string out = scratch("page_" + std::to_string(i) + ".tif");
            const capped_run copy = run_capped("tiffcp -c none '" + path + "," + std::to_string(i) + "' '" + out + "'");
            ++runs;
            capped += copy.capped ? 1 : 0;
            ASSERT_EQ(copy.status, 0) << what << ": " << copy.err;
            EXPECT_EQ(copy.err, "") << what;
            std::ifstream in(out, std::ios::binary);
            const std::string theirs((std::istreambuf_iterator<char>(in)), {});
            auto page = codec::tiff::decode(bytes(theirs));
            ASSERT_TRUE(page) << what << ": " << page.error().message().as_string_view();
            EXPECT_EQ(page->format(), p.f) << what;
            EXPECT_EQ(pixels_of(*page), pixels_of(pages[i])) << what;
        }
        EXPECT_EQ(tiffinfo_field(info.out, int(pages.size()), "Image Width"), "") << name;   // no page more
    }
    EXPECT_EQ(capped, 0);
    RecordProperty("libtiff_runs", runs);
}
