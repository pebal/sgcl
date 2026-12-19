//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec's encoders and files at their boundaries (DESIGN 408): one pixel of
// every format through every encoder, the options at their bounds and
// outside them, metadata at what a format holds, a stream that fails after
// every number of bytes or throws (every writer with state, what it leaves
// read by the module and by the format's reference), and the files' paths
// at their edges. What
// the format's own tests hold is not repeated: every format and size through
// PNG (CodecPngEncode_Tests.RoundTripEveryFormatSizeAndLevel), every format
// through JPEG at 19 × 13 (CodecJpegEncode_Tests.WhatItWritesReadsBack), a
// JPEG side past 65 535 (ASidePast65535IsRefused), a quality of 0 and 101
// (WhatItWritesReadsBack, CodecHeif_Tests.QualityOrientationAndProfile), a
// moved-from image (CodecFiles_Tests.AMovedFromImageEncodesAsItsSource), the
// extensions not written and a rename that fails (CodecFiles_Tests.*).
#include <tests/codec/oracle.h>
#include <tests/common/temp_dir.h>
#include <src/codec/detail/png_encoder.h>   // the encoder with its chunk limit (the library's, DESIGN 571)

#include <atomic>
#include <cerrno>
#include <cmath>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <stdexcept>
#include <thread>
#include <signal.h>
#include <unistd.h>
#include <vector>

using namespace sgcl;
using codec::pixel_format;
using namespace codec_test;

namespace {
    constexpr pixel_format AllFormats[] = {
        pixel_format::gray8, pixel_format::gray_alpha8, pixel_format::rgb8, pixel_format::rgba8,
        pixel_format::gray16, pixel_format::gray_alpha16, pixel_format::rgb16, pixel_format::rgba16,
        pixel_format::cmyk8
    };

    template<class T>
    codec::errc code_of(const expected<T, codec::error>& r) {
        return r ? codec::errc{} : r.error().code();
    }

    void fill_random(codec::image& im, uint32_t seed) {
        std::mt19937 rng(seed);
        for (auto& b : im.pixels()) {
            b = static_cast<std::byte>(rng());
        }
    }

    std::vector<std::byte> random_bytes(size_t n, uint32_t seed) {
        std::mt19937 rng(seed);
        std::vector<std::byte> out(n);
        for (auto& b : out) {
            b = std::byte(rng());
        }
        return out;
    }

    // A stream that takes `room` bytes, then fails every write
    struct failing_writer {
        using families = sgcl::families<io::family::writer>;

        size_t room;
        std::string took;

        expected<size_t, io::error> write(span<const std::byte> b) {
            if (took.size() + b.size() > room) {
                return unexpected(io::error(std::make_error_code(std::errc::no_space_on_device), "write", "test"));
            }
            took.append(reinterpret_cast<const char*>(b.data()), b.size());
            return b.size();
        }
    };

    // A stream whose write throws once it has taken `room` bytes
    struct throwing_writer {
        using families = sgcl::families<io::family::writer>;

        size_t room;
        size_t took = 0;

        expected<size_t, io::error> write(span<const std::byte> b) {
            if (took + b.size() > room) {
                throw std::runtime_error("the stream's own failure");
            }
            took += b.size();
            return b.size();
        }
    };

    struct Scratch {
        std::string dir;

        Scratch() {
            static std::atomic<int> n{0};
            dir = (sgcl_test::temp_root() / ("sgcl_codec_bounds_" + std::to_string(::getpid()) + "_" + std::to_string(n++))).string();
            std::filesystem::create_directories(dir);
        }

        ~Scratch() {
            std::filesystem::remove_all(dir);
        }

        string operator/(const std::string& name) const {
            return string(dir + "/" + name);
        }
    };

    bool exists(const string& path) {
        return std::filesystem::exists(std::string(path.as_string_view()));
    }

    bool heic_written() {
        auto r = codec::heif::encode(codec::image(2, 2, pixel_format::rgb8));
        return bool(r);
    }
}

TEST(CodecEncodeBounds_Tests, OnePixelOfEveryFormatThroughEveryEncoder) {
    // PNG back as it was (CMYK as RGB); JPEG of every subsampling, plain and
    // optimized, at the qualities' bounds: one pixel back, gray as gray
    for (pixel_format f : AllFormats) {
        codec::image dot(1, 1, f);
        fill_random(dot, unsigned(f) + 3);
        auto png = codec::png::decode(*codec::png::encode(dot));
        ASSERT_TRUE(png) << int(f);
        EXPECT_EQ(png->width(), 1u);
        const codec::image expected = f == pixel_format::cmyk8 ? dot.convert(pixel_format::rgb8) : dot;
        EXPECT_EQ(std::memcmp(png->pixels().data(), expected.pixels().data(), expected.pixels().size()), 0) << int(f);
        for (auto s : {codec::jpeg::subsampling::s444, codec::jpeg::subsampling::s422, codec::jpeg::subsampling::s420}) {
            for (bool optimize : {false, true}) {
                for (int q : {1, 100}) {
                    auto file = codec::jpeg::encode(dot, {.quality = q, .subsampling = s, .optimize = optimize});
                    ASSERT_TRUE(file);
                    auto back = codec::jpeg::decode(*file);
                    ASSERT_TRUE(back) << int(f) << " " << int(s) << " " << q;
                    EXPECT_EQ(back->width(), 1u);
                    EXPECT_EQ(back->height(), 1u);
                    EXPECT_EQ(back->format(), codec::detail::gray(f) ? pixel_format::gray8 : pixel_format::rgb8);
                }
            }
        }
    }
}

TEST(CodecEncodeBounds_Tests, JpegQualityAtItsBoundsAndSidesOfEveryRemainder) {
    // quality 1 and 100 hold the colors as far as they can; sides of every
    // remainder of the 16-pixel MCU of 4:2:0, near the source
    codec::image flat(17, 9, pixel_format::rgb8);
    for (size_t i = 0; i < flat.pixels().size(); i += 3) {
        flat.pixels()[i] = std::byte{200};
        flat.pixels()[i + 1] = std::byte{100};
        flat.pixels()[i + 2] = std::byte{50};
    }
    for (int q : {1, 100}) {
        codec::image back = *codec::jpeg::decode(*codec::jpeg::encode(flat, {.quality = q}));
        for (size_t i = 0; i < back.pixels().size(); ++i) {
            const int d = int(uint8_t(back.pixels()[i])) - int(uint8_t(flat.pixels()[i]));
            ASSERT_LE(std::abs(d), q == 100 ? 2 : 64) << q << " " << i;
        }
    }
    for (uint32_t w = 1; w <= 17; ++w) {
        codec::image im(w, 17 - w + 1, pixel_format::rgb8);
        fill_random(im, w);
        auto back = codec::jpeg::decode(*codec::jpeg::encode(im, {.quality = 100, .subsampling = codec::jpeg::subsampling::s444}));
        ASSERT_TRUE(back) << w;
        EXPECT_EQ(back->width(), w);
        EXPECT_EQ(back->height(), 18 - w);
    }
}

TEST(CodecEncodeBounds_Tests, JpegSubsamplingOutsideTheListIsAContract) {
    // the subsampling is a contract as the quality is: one outside the list
    // is invalid_argument, nothing written, never a guess of 4:2:2
    codec::image im(8, 8, pixel_format::rgb8);
    const auto odd = static_cast<codec::jpeg::subsampling>(3);
    EXPECT_THROW((void)codec::jpeg::encode(im, {.subsampling = odd}), std::invalid_argument);
    tracked_ptr<failing_writer> out = make_tracked<failing_writer>(1u << 20);
    EXPECT_THROW((void)codec::jpeg::encode(im, io::writer(out), {.subsampling = odd}), std::invalid_argument);
    EXPECT_TRUE(out->took.empty());
    Scratch s;
    EXPECT_THROW((void)im.save(s / "odd.jpg", {.subsampling = odd}), std::invalid_argument);
    EXPECT_FALSE(exists(s / "odd.jpg"));
    EXPECT_FALSE(exists(s / "odd.jpg.part"));
    // a PNG or HEIC leaves the field alone
    EXPECT_TRUE(im.save(s / "odd.png", {.subsampling = odd}));
}

TEST(CodecEncodeBounds_Tests, PngAtWhatAChunkHolds) {
    // PNG's four-byte numbers stop at 2^31 - 1: a side past it is
    // invalid_argument before anything is written; an eXIf or iCCP chunk
    // past it is left out, as JPEG leaves out what a segment does not hold.
    // The bound is the encoder's parameter (PngChunkMax by default): held
    // here at small values, the real one where nothing large is needed
    static_assert(codec::detail::PngChunkMax == 0x7FFFFFFFu);
    auto encode = [](const codec::image& im, size_t most) -> expected<std::string, codec::error> {
        vector<byte> out;
        codec::detail::VectorSink sink{out, nullopt};
        if (!codec::detail::PngEncoder<codec::detail::VectorSink>(im, 7, sink, most).run()) {
            return unexpected(*sink.failure);
        }
        return std::string(reinterpret_cast<const char*>(out.data()), out.size());
    };
    // sides at the bound and one past
    EXPECT_TRUE(encode(codec::image(20, 3, pixel_format::gray8), 20));
    EXPECT_TRUE(encode(codec::image(3, 20, pixel_format::gray8), 20));
    for (auto [w, h] : {std::pair{21u, 3u}, std::pair{3u, 21u}}) {
        auto r = encode(codec::image(w, h, pixel_format::gray8), 20);
        ASSERT_FALSE(r) << w << "x" << h;
        EXPECT_EQ(r.error().code(), codec::errc::invalid_argument);
    }
    // the EXIF block at the bound written, one byte past it left out, the
    // image written all the same
    codec::image im(4, 2, pixel_format::rgb8);
    auto block = random_bytes(300, 4);
    block[0] = block[1] = std::byte{'M'};
    im.set_exif(span<const byte>(block.data(), block.size()));
    auto at = encode(im, 300);
    ASSERT_TRUE(at);
    EXPECT_EQ(codec::png::decode(bytes(*at))->exif().size(), 300u);
    auto past = encode(im, 299);
    ASSERT_TRUE(past);
    EXPECT_EQ(past->find("eXIf"), std::string::npos);
    auto read = codec::png::decode(bytes(*past));
    ASSERT_TRUE(read);
    EXPECT_TRUE(read->exif().empty());
    EXPECT_EQ(read->width(), 4u);
    // the iCCP chunk: its whole body (name, method, the zlib stream) at the
    // bound written, one byte past it left out
    im.set_exif({});
    auto profile = random_bytes(500, 5);
    im.set_icc(span<const byte>(profile.data(), profile.size()));
    const std::string whole = *encode(im, codec::detail::PngChunkMax);
    const size_t at_iccp = whole.find("iCCP");
    ASSERT_NE(at_iccp, std::string::npos);
    const size_t body = size_t(uint8_t(whole[at_iccp - 4])) << 24 | size_t(uint8_t(whole[at_iccp - 3])) << 16 |
                        size_t(uint8_t(whole[at_iccp - 2])) << 8 | size_t(uint8_t(whole[at_iccp - 1]));
    EXPECT_EQ(codec::png::decode(bytes(*encode(im, body)))->icc().size(), 500u);
    auto no_profile = encode(im, body - 1);
    ASSERT_TRUE(no_profile);
    EXPECT_EQ(no_profile->find("iCCP"), std::string::npos);
    EXPECT_TRUE(codec::png::decode(bytes(*no_profile))->icc().empty());
    // the public path at the real bound, with no image of that size made:
    // the encoder reads the sides before any pixel. 2^31 is refused with
    // nothing written; 2^31 - 1 is taken, IHDR written with it (the stream
    // fails at the next chunk, before any row)
    codec::image claim(1, 1, pixel_format::gray8);
    claim.set_exif(span<const byte>(block.data(), block.size()));
    auto& s = codec::detail::ImageAccess::state(claim);
    s.width = 0x80000000u;
    tracked_ptr<failing_writer> none = make_tracked<failing_writer>(1u << 20);
    auto refused = codec::png::encode(claim, io::writer(none));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), codec::errc::invalid_argument);
    EXPECT_TRUE(none->took.empty());
    EXPECT_EQ(codec::png::encode(claim).error().code(), codec::errc::invalid_argument);
    s.width = 1;
    s.height = 0x80000000u;
    EXPECT_EQ(codec::png::encode(claim).error().code(), codec::errc::invalid_argument);
    s.height = 0x7FFFFFFFu;
    tracked_ptr<failing_writer> head = make_tracked<failing_writer>(8 + 25);
    auto taken = codec::png::encode(claim, io::writer(head));
    ASSERT_FALSE(taken);
    EXPECT_EQ(taken.error().code(), codec::errc::io);
    ASSERT_EQ(head->took.size(), 8u + 25u);
    EXPECT_EQ(head->took.substr(16, 8), std::string("\0\0\0\x01\x7F\xFF\xFF\xFF", 8));
    s.height = 1;
}

TEST(CodecEncodeBounds_Tests, JpegMetadataAtWhatASegmentHolds) {
    // EXIF of 65 527 bytes is one APP1 segment, one byte more is not
    // written; an ICC profile of 255 chunks of 65 519 is written, one byte
    // more is not; an empty block writes nothing
    codec::image im(4, 4, pixel_format::rgb8);
    for (size_t n : {size_t(1), size_t(65527), size_t(65528)}) {
        auto block = random_bytes(n, uint32_t(n));
        block[0] = std::byte{'M'};
        block[n - 1] = std::byte{'M'};
        im.set_exif(span<const byte>(block.data(), block.size()));
        auto back = codec::jpeg::decode(*codec::jpeg::encode(im));
        ASSERT_TRUE(back) << n;
        EXPECT_EQ(back->exif().size(), n <= 65527 ? n : 0u) << n;
        if (n <= 65527) {
            EXPECT_EQ(std::memcmp(back->exif().data(), block.data(), n), 0);
        }
    }
    im.set_exif({});
    for (size_t n : {size_t(65519), size_t(65520), size_t(255) * 65519, size_t(255) * 65519 + 1}) {
        auto profile = random_bytes(n, uint32_t(n));
        im.set_icc(span<const byte>(profile.data(), profile.size()));
        auto back = codec::jpeg::decode(*codec::jpeg::encode(im));
        ASSERT_TRUE(back) << n;
        EXPECT_EQ(back->icc().size(), n <= size_t(255) * 65519 ? n : 0u) << n;
        if (back->icc().size() == n) {
            EXPECT_EQ(std::memcmp(back->icc().data(), profile.data(), n), 0) << n;
        }
    }
    // PNG holds both whole
    auto profile = random_bytes(70000, 1);
    auto block = random_bytes(70000, 2);
    im.set_icc(span<const byte>(profile.data(), profile.size()));
    im.set_exif(span<const byte>(block.data(), block.size()));
    auto png = codec::png::decode(*codec::png::encode(im));
    ASSERT_TRUE(png);
    EXPECT_EQ(png->icc().size(), 70000u);
    EXPECT_EQ(png->exif().size(), 70000u);
}

// A profile describes pixels of its own color model (its header's data
// color space, bytes 16 to 19): PNG allows only RGB with color pixels and
// GRAY with gray ones, and a CMYK profile over a JPEG's YCbCr or a WebP is
// read through the wrong model. Each encoder wrote the profile whatever
// it was; now one naming another model is left out, the others kept (and
// a profile without a header it can read, as before)
TEST(CodecEncodeBounds_Tests, IccProfileOfAnotherModelIsLeftOut) {
    auto profile = [](const char* space) {
        std::vector<std::byte> p(200, std::byte{7});
        if (space) {
            for (int i = 0; i < 4; ++i) {
                p[size_t(16 + i)] = std::byte(space[i]);
            }
        }
        return p;
    };
    auto kept = [](const expected<vector<byte>, codec::error>& file) {
        EXPECT_TRUE(file);
        auto back = codec::decode(*file);
        EXPECT_TRUE(back);
        return back ? back->icc().size() == 200 : false;
    };
    struct Case {
        pixel_format f;
        const char* space;
        bool png, png16colors, jpeg, webp, tiff;
    };
    const Case cases[] = {
        {pixel_format::rgb8, "RGB ", true, true, true, true, true},
        {pixel_format::cmyk8, "CMYK", false, false, false, false, true},
        {pixel_format::gray8, "GRAY", true, false, true, false, true},
        {pixel_format::gray8, "RGB ", false, true, false, true, false},
        {pixel_format::rgba8, "Lab ", false, false, false, false, false},
        {pixel_format::rgb8, "GRAY", false, false, false, false, false},
        // no color space the ICC lists, or no header: written as given
        {pixel_format::cmyk8, "pppp", true, true, true, true, true},
        {pixel_format::gray8, nullptr, true, true, true, true, true},
    };
    for (const Case& c : cases) {
        codec::image im(9, 7, c.f);
        fill_random(im, 3);
        const auto p = profile(c.space);
        im.set_icc(span<const byte>(p.data(), p.size()));
        const std::string what = std::string(c.space ? c.space : "none") + " on " + std::to_string(int(c.f));
        EXPECT_EQ(kept(codec::png::encode(im)), c.png) << what;
        EXPECT_EQ(kept(codec::png::encode(im, {.colors = 16})), c.png16colors) << what;
        EXPECT_EQ(kept(codec::jpeg::encode(im)), c.jpeg) << what;
        EXPECT_EQ(kept(codec::webp::encode(im)), c.webp) << what;
        EXPECT_EQ(kept(codec::webp::encode(im, {.lossless = true})), c.webp) << what;
        EXPECT_EQ(kept(codec::tiff::encode(im)), c.tiff) << what;
    }
    // shorter than a header: written as given
    codec::image im(3, 3, pixel_format::cmyk8);
    const std::vector<std::byte> short_one(19, std::byte{'C'});
    im.set_icc(span<const byte>(short_one.data(), short_one.size()));
    EXPECT_EQ(codec::png::decode(*codec::png::encode(im))->icc().size(), 19u);
    EXPECT_TRUE(codec::detail::icc_fits(short_one.data(), short_one.size(), codec::detail::IccModel::gray));
}

TEST(CodecEncodeBounds_Tests, AStreamThatFailsAfterEveryNumberOfBytes) {
    // the stream takes n bytes, then fails: errc::io with the stream's error,
    // at the offset of the bytes it took, and nothing written after the failure
    codec::image im(40, 30, pixel_format::rgba8);
    fill_random(im, 5);
    auto exif = random_bytes(300, 3);
    exif[0] = exif[1] = std::byte{'I'};
    im.set_exif(span<const byte>(exif.data(), exif.size()));
    const std::string png = [&] { auto v = *codec::png::encode(im); return std::string(reinterpret_cast<const char*>(v.data()), v.size()); }();
    const std::string jpg = [&] { auto v = *codec::jpeg::encode(im); return std::string(reinterpret_cast<const char*>(v.data()), v.size()); }();
    for (const std::string* whole : {&png, &jpg}) {
        for (size_t room = 0; room < whole->size(); room += whole->size() / 97 + 1) {
            tracked_ptr<failing_writer> out = make_tracked<failing_writer>(room);
            auto r = whole == &png ? codec::png::encode(im, io::writer(out)) : codec::jpeg::encode(im, io::writer(out));
            ASSERT_FALSE(r) << room;
            EXPECT_EQ(r.error().code(), codec::errc::io);
            ASSERT_TRUE(r.error().io_error());
            EXPECT_EQ(r.error().offset(), out->took.size()) << room;
            EXPECT_LE(out->took.size(), room);
            EXPECT_EQ(out->took, whole->substr(0, out->took.size())) << room;
        }
        tracked_ptr<failing_writer> exact = make_tracked<failing_writer>(whole->size());
        EXPECT_TRUE(whole == &png ? codec::png::encode(im, io::writer(exact)) : codec::jpeg::encode(im, io::writer(exact)));
        EXPECT_EQ(exact->took, *whole);
    }
}

TEST(CodecEncodeBounds_Tests, AStreamThatThrows) {
    // the stream's exception passes, at the first write, a later one and
    // the last, from PNG, JPEG and HEIC alike; HEIC's, written from inside
    // the system's encoder, is carried out of it and thrown after it
    codec::image im(64, 48, pixel_format::rgb8);
    fill_random(im, 6);
    const size_t png = codec::png::encode(im)->size(), jpg = codec::jpeg::encode(im)->size();
    for (size_t room : {size_t(0), size_t(100), png / 2, png - 1}) {
        tracked_ptr<throwing_writer> a = make_tracked<throwing_writer>(room);
        EXPECT_THROW((void)codec::png::encode(im, io::writer(a)), std::runtime_error) << room;
    }
    for (size_t room : {size_t(0), size_t(100), jpg / 2, jpg - 1}) {
        tracked_ptr<throwing_writer> b = make_tracked<throwing_writer>(room);
        EXPECT_THROW((void)codec::jpeg::encode(im, io::writer(b)), std::runtime_error) << room;
    }
#if defined(__APPLE__)
    if (!heic_written()) {
        GTEST_SKIP() << "no HEIC encoder";
    }
    const size_t heic = codec::heif::encode(im)->size();
    tracked_ptr<failing_writer> whole = make_tracked<failing_writer>(heic);
    EXPECT_TRUE(codec::heif::encode(im, io::writer(whole)));
    for (size_t room : {size_t(0), size_t(100), heic / 2, heic - 1}) {
        tracked_ptr<throwing_writer> h = make_tracked<throwing_writer>(room);
        EXPECT_THROW((void)codec::heif::encode(im, io::writer(h)), std::runtime_error) << room;
        // and a writer that fails with a value there: errc::io
        tracked_ptr<failing_writer> f = make_tracked<failing_writer>(room);
        auto r = codec::heif::encode(im, io::writer(f));
        ASSERT_FALSE(r) << room;
        EXPECT_EQ(r.error().code(), codec::errc::io);
        EXPECT_EQ(r.error().offset(), f->took.size());
    }
    // the encoder whole after either
    EXPECT_TRUE(codec::heif::encode(im));
#endif
}

TEST(CodecEncodeBounds_Tests, HeicOfEveryFormatAndOnePixel) {
#if defined(__APPLE__)
    if (!heic_written()) {
        GTEST_SKIP() << "no HEIC encoder";
    }
    for (pixel_format f : AllFormats) {
        for (auto [w, h] : {std::pair{1u, 1u}, std::pair{33u, 17u}}) {
            codec::image im(w, h, f);
            fill_random(im, unsigned(f) * 7 + w);
            for (int q : {1, 100}) {
                auto file = codec::heif::encode(im, {.quality = q});
                ASSERT_TRUE(file) << int(f) << " " << w << " q " << q << ": " << file.error().message().as_string_view();
                auto back = codec::heif::decode(*file);
                ASSERT_TRUE(back) << int(f) << " " << w << ": " << back.error().message().as_string_view();
                EXPECT_EQ(back->width(), w);
                EXPECT_EQ(back->height(), h);
                EXPECT_EQ(codec::detail::alpha(back->format()), codec::detail::alpha(f)) << int(f);
            }
        }
    }
#else
    EXPECT_EQ(code_of(codec::heif::encode(codec::image(1, 1, pixel_format::gray8))), codec::errc::unsupported);
#endif
}

TEST(CodecEncodeBounds_Tests, HeifProfileAtMaxMetadata) {
#if defined(__APPLE__)
    if (!heic_written()) {
        GTEST_SKIP() << "no HEIC encoder";
    }
    codec::image im(16, 16, pixel_format::rgb8);
    fill_random(im, 9);
    auto file = codec::heif::encode(im);
    ASSERT_TRUE(file);
    auto plain = codec::decode(*file);
    ASSERT_TRUE(plain);
    const size_t n = plain->icc().size();
    ASSERT_GT(n, 0u);
    auto at = codec::decode(*file, {.limits = {.max_metadata = n}});
    ASSERT_TRUE(at);
    EXPECT_EQ(at->icc().size(), n);
    EXPECT_EQ(code_of(codec::decode(*file, {.limits = {.max_metadata = n - 1}})), codec::errc::too_large);
    auto bare = codec::decode(*file, {.limits = {.max_metadata = 0}, .metadata = false});
    ASSERT_TRUE(bare);
    EXPECT_TRUE(bare->icc().empty());
    // max_pixels at the bound and one past
    EXPECT_TRUE(codec::decode(*file, {.limits = {.max_pixels = 256}}));
    EXPECT_EQ(code_of(codec::decode(*file, {.limits = {.max_pixels = 255}})), codec::errc::too_large);
    // a want outside the list, from bytes and from a stream
    EXPECT_EQ(code_of(codec::decode(*file, {.want = static_cast<pixel_format>(13)})), codec::errc::invalid_argument);
#endif
}

TEST(CodecFilesBounds_Tests, PathsAtTheirEdges) {
    Scratch s;
    const codec::image im(3, 2, pixel_format::rgb8);
    // no name, a name that is only an extension, a dot at the end
    auto empty = im.save(string());
    ASSERT_FALSE(empty);
    EXPECT_EQ(empty.error().code(), codec::errc::unsupported);
    auto dot = im.save(s / "a.");
    ASSERT_FALSE(dot);
    EXPECT_EQ(dot.error().code(), codec::errc::unsupported);
    EXPECT_FALSE(exists(s / "a."));
    ASSERT_TRUE(im.save(s / ".png"));
    EXPECT_TRUE(codec::load(s / ".png"));
    ASSERT_TRUE(im.save(s / "UPPER.PNG"));
    // the old part's name taken by a directory: no obstacle (the temporary
    // has a name of its own), the directory left as it was
    std::filesystem::create_directories(std::string((s / "busy.png.part").as_string_view()));
    ASSERT_TRUE(im.save(s / "busy.png"));
    EXPECT_TRUE(exists(s / "busy.png"));
    EXPECT_TRUE(std::filesystem::is_directory(std::string((s / "busy.png.part").as_string_view())));
    // load: an empty file, a directory, a file of one byte
    std::ofstream(std::string((s / "empty.png").as_string_view())).flush();
    EXPECT_EQ(code_of(codec::load(s / "empty.png")), codec::errc::unsupported);
    EXPECT_EQ(code_of(codec::load(string(s.dir))), codec::errc::io);
    EXPECT_EQ(code_of(codec::load(string())), codec::errc::io);
    std::ofstream(std::string((s / "one.png").as_string_view())) << '\x89';
    EXPECT_EQ(code_of(codec::load(s / "one.png")), codec::errc::unsupported);
}

TEST(CodecFilesBounds_Tests, TasksAtTheirEdges) {
    Scratch s;
    const codec::image im(3, 2, pixel_format::rgb8);
    // the contract broken in a task: wait() rethrows it, nothing left
    EXPECT_THROW((void)im.async_save(s / "q.jpg", {.quality = 0}).wait(), std::invalid_argument);
    EXPECT_THROW((void)codec::async_save(im, s / "q.jpg", {.quality = 101}).wait(), std::invalid_argument);
    EXPECT_FALSE(exists(s / "q.jpg"));
    EXPECT_FALSE(exists(s / "q.jpg.part"));
    // a file that is not there, and no extension: errors through the task
    EXPECT_EQ(code_of(codec::async_load(s / "none.png").wait()), codec::errc::io);
    EXPECT_EQ(code_of(im.async_save(s / "none").wait()), codec::errc::unsupported);
    // a task made and never run writes nothing
    {
        auto never = im.async_save(s / "never.png");
    }
    EXPECT_FALSE(exists(s / "never.png"));
}

namespace {
    // A stream that keeps the whole writes it takes, up to `room` bytes,
    // then refuses every write; `calls_after` counts the writes tried after
    // its first refusal
    struct keeping_writer {
        using families = sgcl::families<io::family::writer>;

        size_t room;
        std::string took;
        bool refused = false;
        int calls_after = 0;

        expected<size_t, io::error> write(span<const std::byte> b) {
            if (refused || took.size() + b.size() > room) {
                calls_after += refused ? 1 : 0;
                refused = true;
                return unexpected(io::error(std::make_error_code(std::errc::io_error), "write", "test"));
            }
            took.append(reinterpret_cast<const char*>(b.data()), b.size());
            return b.size();
        }
    };

    // Every frame of an animation read through the module's frames: their
    // count, or -1 where a frame's reading fails
    int frames_read(const expected<codec::frames, codec::error>& opened) {
        if (!opened) {
            return -1;
        }
        codec::frames f = *opened;
        for (int n = 0;; ++n) {
            auto next = f.next();
            if (!next) {
                return -1;
            }
            if (!*next) {
                return n;
            }
        }
    }

    // A writer with state of the thirteen that had no test of a stream that
    // fails half-way (inventory 1273, codec part 5): how it writes into a
    // stream, whether the module reads given bytes as the whole file, and
    // the reference that reads the format: a command over a file, and
    // whether its run reads the file whole
    struct WriterCase {
        const char* name;
        const char* ext;   // the file's extension, by which ffmpeg tells some formats
        std::function<expected<void, codec::error>(const io::writer&)> encode;
        std::function<bool(const std::string&)> ours_whole;
        std::function<std::string(const std::string&)> reference;   // the command, "" when the reference is not here
        std::function<bool(const capped_run&)> clean;   // the run ended with no complaint
        size_t unread_tail = 0;   // the last bytes the reference does not need to read the file as whole
    };

    std::string ffmpeg_command(const std::string& file) {
        static const bool have = have_program("ffmpeg");
        return have ? "ffmpeg -v error -i '" + file + "' -fps_mode passthrough -f rawvideo -pix_fmt rgba -" : std::string();
    }

    // ffmpeg's run with no complaint: status 0, nothing under -v error
    bool ffmpeg_clean(const capped_run& r) {
        return r.status == 0 && r.err.empty();
    }

    std::string saved(const std::string& name, const std::string& data) {
        const std::string path = (scratch_path("sgcl_codec_bounds_cut") / name).string();
        std::ofstream(path, std::ios::binary).write(data.data(), std::streamsize(data.size()));
        return path;
    }

    codec::image noisy(uint32_t w, uint32_t h, pixel_format f, uint32_t seed) {
        codec::image im(w, h, pixel_format::rgba8);
        fill_random(im, seed);
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w / 2; ++x) {
                std::memcpy(im.row(y).data() + 4 * x, "\x40\x80\xc0\xff", 4);   // a flat half, so that run-length forms have runs
            }
        }
        return im.convert(f);
    }
}

// Each writer of the thirteen into a stream that takes some whole writes
// and then fails: the result is errc::io with the stream's error at the
// offset of the bytes it took, nothing is written after the failure (the
// encoders are one call each: no later write or close exists to try), the
// bytes taken are a prefix of the whole file, and no reader takes them as
// the whole file: the module's own (decode, decode_all, every frame), at
// every number of bytes, and the reference of the format, which takes them
// as whole when it reads them with no complaint into what it made of the
// whole file (ffmpeg, which fills what a QOI file lacks with no word, says
// so only by the pixels; and it reads a QOI file with no end marker, and an
// APNG with no IEND or a part of it, as whole: a deliberate difference of
// the module, which refuses both, RULES section 5, damaged data; giflib
// and Go for GIF; libwebp's WebPAnimDecoder for animated WebP; djpeg for
// the progressive JPEG, whose status 2 is its warning of a premature end)
// at every fourteenth and at those near the end. About 120 runs of the
// references
TEST(CodecEncodeBounds_Tests, EveryWriterWithAStreamThatFailsHalfWay) {
    const codec::image rgb = noisy(97, 61, pixel_format::rgb8, 11);
    const codec::image rgba = noisy(97, 61, pixel_format::rgba8, 12);
    const codec::image gray16 = noisy(97, 61, pixel_format::gray16, 13);
    const codec::image light = noisy(97, 61, pixel_format::rgb_f32, 14);
    const codec::image half = noisy(97, 61, pixel_format::rgba_f16, 15);
    vector<codec::image> pages;
    pages.push_back(rgb);
    pages.push_back(gray16);
    vector<codec::frame> anim;
    for (uint32_t i = 0; i < 4; ++i) {
        anim.push_back({noisy(97, 61, pixel_format::rgba8, 20 + i), std::chrono::milliseconds(100)});
    }
    const span<const codec::frame> frames(anim.data(), anim.size());
    const codec::image icon = noisy(48, 48, pixel_format::rgba8, 16);
    auto opened = [](const auto& r) { return bool(r); };
    auto status_zero = [](const capped_run& r) { return r.status == 0; };
    const std::string djpeg = std::filesystem::exists("/opt/homebrew/bin/djpeg") ? "/opt/homebrew/bin/djpeg" : "";
    std::vector<WriterCase> cases = {
        {"bmp", ".bmp", [&](const io::writer& w) { return codec::bmp::encode(rgba, w); },
         [&](const std::string& d) { return opened(codec::bmp::decode(bytes(d))); }, ffmpeg_command, ffmpeg_clean},
        {"tiff", ".tif", [&](const io::writer& w) { return codec::tiff::encode(span<const codec::image>(pages.data(), pages.size()), w); },
         [&](const std::string& d) { auto r = codec::tiff::decode_all(bytes(d)); return r && r->size() == 2; }, ffmpeg_command, ffmpeg_clean},
        {"qoi", ".qoi", [&](const io::writer& w) { return codec::qoi::encode(rgba, w); },
         [&](const std::string& d) { return opened(codec::qoi::decode(bytes(d))); }, ffmpeg_command, ffmpeg_clean, 8},
        {"ppm", ".ppm", [&](const io::writer& w) { return codec::pnm::encode(rgb, w); },
         [&](const std::string& d) { return opened(codec::pnm::decode(bytes(d))); }, ffmpeg_command, ffmpeg_clean},
        {"pam", ".pam", [&](const io::writer& w) { return codec::pnm::encode(rgba, w, {.kind = codec::pnm::kind::pam}); },
         [&](const std::string& d) { return opened(codec::pnm::decode(bytes(d))); }, ffmpeg_command, ffmpeg_clean},
        {"pfm", ".pfm", [&](const io::writer& w) { return codec::pnm::encode(light, w); },
         [&](const std::string& d) { return opened(codec::pnm::decode(bytes(d))); }, ffmpeg_command, ffmpeg_clean},
        {"ico", ".ico", [&](const io::writer& w) { return codec::ico::encode(icon, w); },
         [&](const std::string& d) { return opened(codec::ico::decode(bytes(d))); }, ffmpeg_command, ffmpeg_clean},
        {"hdr", ".hdr", [&](const io::writer& w) { return codec::hdr::encode(light, w); },
         [&](const std::string& d) { return opened(codec::hdr::decode(bytes(d))); }, ffmpeg_command, ffmpeg_clean},
        {"exr", ".exr", [&](const io::writer& w) { return codec::exr::encode(half, w); },
         [&](const std::string& d) { return opened(codec::exr::decode(bytes(d))); }, ffmpeg_command, ffmpeg_clean},
        {"apng", ".png", [&](const io::writer& w) { return codec::png::encode(frames, w); },
         [&](const std::string& d) { return frames_read(codec::png::frames(bytes(d))) == 4; }, ffmpeg_command, ffmpeg_clean, 12},
        {"progressive jpeg", ".jpg", [&](const io::writer& w) { return codec::jpeg::encode(rgb, w, {.progressive = true}); },
         [&](const std::string& d) { return opened(codec::jpeg::decode(bytes(d))); },
         [&](const std::string& f) { return djpeg.empty() ? std::string() : "'" + djpeg + "' -dct int -pnm '" + f + "'"; }, status_zero},
        {"gif animation (giflib)", ".gif", [&](const io::writer& w) { return codec::gif::encode(frames, w); },
         [&](const std::string& d) { return frames_read(codec::gif::frames(bytes(d))) == 4; },
         [&](const std::string& f) { return c_oracle().empty() ? std::string() : "'" + c_oracle() + "' gif '" + f + "'"; }, status_zero},
        {"gif animation (Go)", ".gif", [&](const io::writer& w) { return codec::gif::encode(frames, w); },
         [&](const std::string& d) { return frames_read(codec::gif::frames(bytes(d))) == 4; },
         [&](const std::string& f) { return go_oracle().empty() ? std::string() : "'" + go_oracle() + "' gif '" + f + "'"; }, status_zero},
        {"webp animation", ".webp", [&](const io::writer& w) { return codec::webp::encode(frames, w); },
         [&](const std::string& d) { return frames_read(codec::webp::frames(bytes(d))) == 4; },
         [&](const std::string& f) { return c_oracle().empty() ? std::string() : "'" + c_oracle() + "' webpanim '" + f + "'"; }, status_zero},
    };
    int capped = 0, reference_runs = 0;
    std::vector<std::string> missing;
    for (const WriterCase& c : cases) {
        SCOPED_TRACE(c.name);
        tracked_ptr<keeping_writer> all = make_tracked<keeping_writer>(SIZE_MAX);
        ASSERT_TRUE(c.encode(io::writer(all)));
        const std::string whole = all->took;
        ASSERT_GT(whole.size(), 64u);
        ASSERT_TRUE(c.ours_whole(whole));
        const std::string whole_file = saved(std::string("whole") + c.ext, whole);
        const bool reference = !c.reference(whole_file).empty();
        std::string theirs_of_whole;   // what the reference makes of the whole file
        if (reference) {
            const capped_run r = run_capped(c.reference(whole_file));
            ASSERT_TRUE(c.clean(r)) << "the reference does not read the whole file: " << r.status << " " << r.err;
            ASSERT_FALSE(r.out.empty());
            theirs_of_whole = r.out;
        } else {
            missing.push_back(c.name);
        }
        std::vector<size_t> rooms;
        for (size_t room = 0; room < whole.size(); room += whole.size() / 53 + 1) {
            rooms.push_back(room);
        }
        for (size_t back : {size_t(1), size_t(2), size_t(8), size_t(9), size_t(13)}) {
            rooms.push_back(whole.size() - back);
        }
        size_t last_taken = SIZE_MAX;
        for (size_t i = 0; i < rooms.size(); ++i) {
            const size_t room = rooms[i];
            tracked_ptr<keeping_writer> out = make_tracked<keeping_writer>(room);
            auto r = c.encode(io::writer(out));
            ASSERT_FALSE(r) << room;
            EXPECT_EQ(r.error().code(), codec::errc::io) << room;
            EXPECT_TRUE(r.error().io_error()) << room;
            EXPECT_EQ(r.error().offset(), out->took.size()) << room;
            EXPECT_LE(out->took.size(), room);
            EXPECT_EQ(out->calls_after, 0) << room;
            ASSERT_EQ(out->took, whole.substr(0, out->took.size())) << room;
            EXPECT_FALSE(c.ours_whole(out->took)) << "the module reads as whole the " << out->took.size() << " bytes of " << whole.size() << " a failed write left";
            if (out->took.size() == last_taken) {
                continue;
            }
            last_taken = out->took.size();
            // the reference at every fourteenth prefix and at those near the end
            const bool near_end = out->took.size() + 16 >= whole.size();
            if (reference && !out->took.empty() && (i % 14 == 0 || near_end)) {
                ++reference_runs;
                const capped_run t = run_capped(c.reference(saved(std::string("cut") + c.ext, out->took)));
                capped += t.capped ? 1 : 0;
                EXPECT_EQ(c.clean(t) && t.out == theirs_of_whole, out->took.size() + c.unread_tail >= whole.size())
                    << "the reference's reading of the " << out->took.size() << " bytes of " << whole.size() << " a failed write left";
            }
        }
    }
    EXPECT_EQ(capped, 0);
    if (!missing.empty()) {
        std::string names;
        for (const auto& m : missing) {
            names += " " + m;
        }
        GTEST_SKIP() << "the module's half run for all; no reference on this machine for:" << names << " (" << reference_runs << " reference runs made)";
    }
}
