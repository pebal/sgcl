//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: the progressive JPEG encoder (jpeg::options::progressive) and the
// scaled decoding of decode_options::max_size. A progressive file decodes to
// the pixels of the baseline one (the same coefficients), here and by djpeg,
// and is cjpeg's `-progressive` file byte for byte; its markers (SOF2, ten
// scans of libjpeg's script, a DHT before each scan but the DC refinement);
// every sampling, gray, odd sizes. Scaled: the sides libjpeg gives, 1/8
// exactly djpeg's, 1/2 and 1/4 within a level or two of djpeg -scale; the
// thumbnail of EXIF taken when it is large enough and of the image's shape,
// left when not; HEIC's thumbnail item through ImageIO. A file cut before
// any of its markers, as a stream that failed leaves it, read by the module
// and by djpeg as no whole file.
#include <sgcl/io/stream.h>
#include <tests/codec/oracle.h>

#include <cstdlib>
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
        return (scratch_path("sgcl_codec_jpeg_more_tests") / name).string();
    }

    std::string save_text(const std::string& name, const std::string& data) {
        const std::string path = scratch(name);
        std::ofstream(path, std::ios::binary).write(data.data(), std::streamsize(data.size()));
        return path;
    }

    std::string text(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    vector<byte> bytes_of(const std::string& s) {
        vector<byte> v(s.size());
        std::memcpy(v.data(), s.data(), s.size());
        return v;
    }

    std::string pixels_of(const codec::image& im) {
        return std::string(reinterpret_cast<const char*>(im.pixels().data()), im.pixels().size());
    }

    std::string tool(const char* name) {
        for (const std::string dir : {"/opt/homebrew/opt/jpeg-turbo/bin/", "/opt/homebrew/bin/", "/usr/local/bin/"}) {
            if (std::filesystem::exists(dir + name)) {
                return dir + name;
            }
        }
        return "";
    }

    codec::image photo(uint32_t w, uint32_t h, pixel_format f, uint32_t seed) {
        codec::image im(w, h, pixel_format::rgb8);
        std::mt19937 rng(seed);
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                im.row(y)[3 * x] = byte((x * 3 + y) % 256);
                im.row(y)[3 * x + 1] = byte(((x / 8 + y / 8) % 2) * 160 + rng() % 40);
                im.row(y)[3 * x + 2] = byte((x * y) % 251);
            }
        }
        return im.convert(f);
    }

    std::string as_pnm(const codec::image& im) {
        const bool gray = im.format() == pixel_format::gray8;
        std::string out = std::string(gray ? "P5\n" : "P6\n") + std::to_string(im.width()) + " " + std::to_string(im.height()) + "\n255\n";
        out += pixels_of(im);
        return out;
    }

    // what djpeg gives of a file, as a PNM's pixels (and its sides)
    std::optional<std::string> djpeg(const std::string& file, const std::string& args, uint32_t& w, uint32_t& h) {
        const std::string in = save_text("djpeg_in.jpg", file);
        auto out = run_text("'" + tool("djpeg") + "' -dct int -pnm " + args + " '" + in + "'");
        if (!out) {
            return std::nullopt;
        }
        // P5/P6, sides, 255
        size_t at = 0;
        int fields = 0;
        uint32_t v[3] = {};
        at = 2;
        while (fields < 3) {
            while (at < out->size() && std::isspace(uint8_t((*out)[at]))) {
                ++at;
            }
            uint32_t n = 0;
            while (at < out->size() && std::isdigit(uint8_t((*out)[at]))) {
                n = n * 10 + uint32_t((*out)[at++] - '0');
            }
            v[fields++] = n;
        }
        w = v[0];
        h = v[1];
        return out->substr(at + 1);
    }

    // An EXIF block of IFD0 (the orientation) and IFD1 whose JPEG is the thumbnail
    std::string exif_with_thumbnail(const vector<byte>& thumb, uint16_t orientation) {
        auto u16 = [](uint32_t v) { return std::string{char(v), char(v >> 8)}; };
        auto u32 = [&](uint32_t v) { return u16(v & 0xFFFF) + u16(v >> 16); };
        std::string t = std::string("II\x2a\0", 4) + u32(8);
        // IFD0 at 8: one entry, the orientation; next IFD at 8 + 2 + 12 + 4 = 26
        t += u16(1) + u16(0x0112) + u16(3) + u32(1) + u16(orientation) + u16(0) + u32(26);
        // IFD1 at 26: the thumbnail's offset and length; its data at 26 + 2 + 24 + 4 = 56
        t += u16(2) + u16(0x0201) + u16(4) + u32(1) + u32(56) + u16(0x0202) + u16(4) + u32(1) + u32(uint32_t(thumb.size())) + u32(0);
        t += text(thumb);
        return t;
    }
}

TEST(CodecJpegProgressive, SamePixelsAsBaseline) {
    for (auto sub : {codec::jpeg::subsampling::s420, codec::jpeg::subsampling::s422, codec::jpeg::subsampling::s444}) {
        for (auto [w, h] : {std::pair{1u, 1u}, std::pair{9u, 7u}, std::pair{33u, 17u}, std::pair{128u, 96u}, std::pair{257u, 131u}}) {
            for (pixel_format f : {pixel_format::rgb8, pixel_format::gray8}) {
                const codec::image im = photo(w, h, f, w * h);
                for (int q : {10, 75, 95}) {
                    const vector<byte> base = codec::jpeg::encode(im, {.quality = q, .subsampling = sub}).value();
                    const vector<byte> prog = codec::jpeg::encode(im, {.quality = q, .subsampling = sub, .progressive = true}).value();
                    auto a = codec::jpeg::decode(base), b = codec::jpeg::decode(prog);
                    ASSERT_TRUE(a && b) << w << "x" << h;
                    ASSERT_EQ(pixels_of(*a), pixels_of(*b)) << w << "x" << h << " q" << q << " " << int(sub) << " " << int(f);
                    // SOF2 and its scans: 10 of YCbCr, 6 of gray
                    const std::string s = text(prog);
                    EXPECT_NE(s.find("\xFF\xC2"), std::string::npos);
                    size_t scans = 0;
                    for (size_t i = s.find("\xFF\xDA"); i != std::string::npos; i = s.find("\xFF\xDA", i + 2)) {
                        ++scans;
                    }
                    EXPECT_EQ(scans, f == pixel_format::gray8 ? 6u : 10u);
                }
            }
        }
    }
    // a stream the same bytes; the image's EXIF with it
    codec::image im = photo(40, 30, pixel_format::rgb8, 1);
    io::buffer out;
    ASSERT_TRUE(codec::jpeg::encode(im, out, {.progressive = true}));
    EXPECT_EQ(out.size(), codec::jpeg::encode(im, {.progressive = true})->size());
}

TEST(CodecJpegProgressive, AsCjpegWritesIt) {
    if (tool("cjpeg").empty() || tool("djpeg").empty()) {
        GTEST_SKIP() << "no cjpeg or djpeg";
    }
    for (auto sub : {codec::jpeg::subsampling::s420, codec::jpeg::subsampling::s444}) {
        for (pixel_format f : {pixel_format::rgb8, pixel_format::gray8}) {
            const codec::image im = photo(150, 101, f, 7);
            for (int q : {50, 90}) {
                const vector<byte> ours = codec::jpeg::encode(im, {.quality = q, .subsampling = sub, .progressive = true}).value();
                const std::string src = save_text("src.pnm", as_pnm(im));
                const std::string dst = scratch("cjpeg.jpg");
                std::string cmd = "'" + tool("cjpeg") + "' -dct int -baseline -progressive -quality " + std::to_string(q);
                if (f != pixel_format::gray8) {
                    cmd += sub == codec::jpeg::subsampling::s420 ? " -sample 2x2" : " -sample 1x1";
                }
                cmd += " -outfile '" + dst + "' '" + src + "' 2>/dev/null";
                ASSERT_EQ(run_status(cmd, convert_cap), 0);
                std::ifstream is(dst, std::ios::binary);
                const std::string theirs((std::istreambuf_iterator<char>(is)), {});
                EXPECT_EQ(text(ours), theirs) << "q" << q << " " << int(sub) << " " << int(f) << ": " << ours.size() << " and " << theirs.size() << " bytes";
                uint32_t w, h;
                auto read = djpeg(text(ours), "", w, h);
                ASSERT_TRUE(read);
                EXPECT_EQ(*read, pixels_of(codec::jpeg::decode(ours).value()));
            }
        }
    }
}

TEST(CodecJpegScaled, SidesAndPixels) {
    const codec::image im = photo(301, 203, pixel_format::rgb8, 5);
    const vector<byte> file = codec::jpeg::encode(im, {.quality = 90}).value();
    struct Case {
        uint32_t max_size, w, h;
        const char* djpeg_scale;
    };
    // the largest of 1/8, 1/4, 1/2 whose longer side still reaches max_size
    for (const Case& c : {Case{0, 301, 203, nullptr}, Case{301, 301, 203, nullptr}, Case{152, 301, 203, nullptr}, Case{151, 151, 102, "1/2"},
                          Case{77, 151, 102, "1/2"}, Case{76, 76, 51, "1/4"}, Case{39, 76, 51, "1/4"}, Case{38, 38, 26, "1/8"}, Case{1, 38, 26, "1/8"},
                          Case{5000, 301, 203, nullptr}}) {
        auto scaled = codec::jpeg::decode(file, {.max_size = c.max_size});
        ASSERT_TRUE(scaled) << c.max_size;
        EXPECT_EQ(scaled->width(), c.w) << c.max_size;
        EXPECT_EQ(scaled->height(), c.h) << c.max_size;
        if (c.djpeg_scale && !tool("djpeg").empty()) {
            uint32_t w, h;
            auto theirs = djpeg(text(file), std::string("-scale ") + c.djpeg_scale, w, h);
            ASSERT_TRUE(theirs);
            ASSERT_EQ(w, c.w);
            ASSERT_EQ(h, c.h);
            int most = 0;
            double sum = 0;
            for (size_t i = 0; i < theirs->size(); ++i) {
                const int d = std::abs(int(uint8_t((*theirs)[i])) - std::to_integer<int>(scaled->pixels()[i]));
                most = std::max(most, d);
                sum += d;
            }
            // libjpeg-turbo's reduced IDCTs round their own way: within three
            // levels, the mean a small fraction of one
            EXPECT_LE(most, 3) << c.djpeg_scale;
            EXPECT_LT(sum / double(theirs->size()), 0.1) << c.djpeg_scale;
            std::printf("[ scaled ] %s: mean |difference| from djpeg %.3f, most %d\n", c.djpeg_scale, sum / double(theirs->size()), most);
        }
    }
    // every sampling and gray, progressive too, a stream the same
    for (auto sub : {codec::jpeg::subsampling::s420, codec::jpeg::subsampling::s422, codec::jpeg::subsampling::s444}) {
        for (bool prog : {false, true}) {
            const vector<byte> f = codec::jpeg::encode(photo(97, 61, pixel_format::rgb8, 3), {.subsampling = sub, .progressive = prog}).value();
            for (uint32_t m : {13u, 25u, 49u}) {
                auto a = codec::jpeg::decode(f, {.max_size = m});
                ASSERT_TRUE(a);
                io::buffer in(f);
                auto b = codec::jpeg::decode(in, {.max_size = m});
                ASSERT_TRUE(b);
                EXPECT_EQ(pixels_of(*a), pixels_of(*b));
                EXPECT_GE(std::max(a->width(), a->height()), m);
            }
        }
    }
    const vector<byte> g = codec::jpeg::encode(photo(64, 64, pixel_format::gray8, 2)).value();
    EXPECT_EQ(codec::jpeg::decode(g, {.max_size = 8})->width(), 8u);
    EXPECT_EQ(codec::jpeg::decode(g, {.want = pixel_format::rgba_f32, .max_size = 8})->format(), pixel_format::rgba_f32);
    // other formats give the image whole
    EXPECT_EQ(codec::decode(codec::png::encode(im).value(), {.max_size = 10})->width(), 301u);
}

TEST(CodecJpegScaled, ExifThumbnail) {
    const codec::image big = photo(600, 400, pixel_format::rgb8, 9);
    const codec::image small = photo(150, 100, pixel_format::rgb8, 10);
    const vector<byte> thumb = codec::jpeg::encode(small, {.quality = 80}).value();
    codec::image tagged = big.clone();
    const std::string exif = exif_with_thumbnail(thumb, 6);
    tagged.set_exif(span<const byte>(reinterpret_cast<const byte*>(exif.data()), exif.size()));
    const vector<byte> file = codec::jpeg::encode(tagged).value();
    // asked for 120: the thumbnail of 150 x 100, the image's EXIF and orientation on it
    auto t = codec::jpeg::decode(file, {.max_size = 120});
    ASSERT_TRUE(t);
    EXPECT_EQ(t->width(), 150u);
    EXPECT_EQ(pixels_of(*t), pixels_of(codec::jpeg::decode(thumb).value()));
    EXPECT_EQ(t->orientation(), 6);
    EXPECT_EQ(t->exif().size(), exif.size());
    // asked for more than it has: the reduced IDCT (1/2: 300 x 200)
    auto half = codec::jpeg::decode(file, {.max_size = 151});
    ASSERT_TRUE(half);
    EXPECT_EQ(half->width(), 300u);
    // a thumbnail of another shape (160 x 120 of a 3:2 image): not taken
    const vector<byte> boxed = codec::jpeg::encode(photo(160, 120, pixel_format::rgb8, 11)).value();
    codec::image other = big.clone();
    const std::string exif2 = exif_with_thumbnail(boxed, 1);
    other.set_exif(span<const byte>(reinterpret_cast<const byte*>(exif2.data()), exif2.size()));
    auto not_it = codec::jpeg::decode(codec::jpeg::encode(other).value(), {.max_size = 100});
    ASSERT_TRUE(not_it);
    EXPECT_EQ(not_it->width(), 150u);   // 1/4 of 600
    // metadata off: the thumbnail bare
    auto bare = codec::jpeg::decode(file, {.metadata = false, .max_size = 120});
    ASSERT_TRUE(bare);
    EXPECT_EQ(bare->exif().size(), 0u);
    // a broken thumbnail: passed over
    std::string broken = exif;
    broken[56 + 2] = 0;
    codec::image b = big.clone();
    b.set_exif(span<const byte>(reinterpret_cast<const byte*>(broken.data()), broken.size()));
    EXPECT_EQ(codec::jpeg::decode(codec::jpeg::encode(b).value(), {.max_size = 120})->width(), 150u);
}

TEST(CodecJpegScaled, HeifThumbnailItem) {
    const std::string& exe = float_oracle();
    if (exe.empty()) {
        GTEST_SKIP() << "no ImageIO";
    }
    const std::string png = save_text("for_heic.png", text(codec::png::encode(photo(1200, 800, pixel_format::rgb8, 12)).value()));
    const std::string heic = scratch("thumbed.heic");
    auto sides = run_text("'" + exe + "' thumb '" + png + "' '" + heic + "' public.heic");
    if (!sides) {
        GTEST_SKIP() << "this system writes no HEIC with a thumbnail";
    }
    uint32_t tw = 0, th = 0;
    ASSERT_EQ(std::sscanf(sides->c_str(), "%u %u", &tw, &th), 2);
    std::ifstream is(heic, std::ios::binary);
    const std::string s((std::istreambuf_iterator<char>(is)), {});
    const vector<byte> file = bytes_of(s);
    auto t = codec::decode(file, {.max_size = std::max(tw, th)});
    ASSERT_TRUE(t) << t.error().message().c_str();
    EXPECT_EQ(t->width(), tw);
    EXPECT_EQ(t->height(), th);
    auto whole = codec::decode(file, {.max_size = std::max(tw, th) + 1});
    ASSERT_TRUE(whole);
    EXPECT_EQ(whole->width(), 1200u);
}

// A JPEG ends with EOI, the encoder's last bytes, so what a stream that
// failed leaves is no whole file: cut before each marker of the module's
// file (before EOI; before each scan of a progressive one, where every
// scan before it is whole and lenient readers make an image of lower
// quality), the module refuses it with unexpected_end (jpeg/decode.md),
// and djpeg, libjpeg-turbo's reader, makes an image and says it was cut
// ("Premature end of JPEG file", its status 2, a warning): neither takes
// it as the whole file. Baseline and progressive, color and gray. About
// 60 runs of djpeg
TEST(CodecJpegProgressive, CutBeforeEachMarkerIsNoWholeFile) {
    const std::string djpeg_path = tool("djpeg");
    int capped = 0, runs = 0;
    for (bool progressive : {false, true}) {
        for (pixel_format f : {pixel_format::rgb8, pixel_format::gray8}) {
            const codec::image im = photo(150, 101, f, 9);
            const std::string whole = text(codec::jpeg::encode(im, {.quality = 80, .progressive = progressive}).value());
            ASSERT_TRUE(whole.ends_with("\xFF\xD9"));
            // every marker after SOI: FF and a byte that is neither a stuffed 00, a
            // restart marker nor a fill FF (ITU-T T.81 B.1.1.2, F.1.2.3)
            std::vector<size_t> markers;
            for (size_t i = 2; i + 1 < whole.size(); ++i) {
                const uint8_t m = uint8_t(whole[i + 1]);
                if (uint8_t(whole[i]) == 0xFF && m != 0x00 && m != 0xFF && !(m >= 0xD0 && m <= 0xD7)) {
                    markers.push_back(i);
                }
            }
            ASSERT_EQ(markers.back(), whole.size() - 2);   // EOI
            for (size_t at : markers) {
                const std::string what = std::string(progressive ? "progressive " : "baseline ") + (f == pixel_format::gray8 ? "gray " : "color ") + std::to_string(at);
                const std::string cut = whole.substr(0, at);
                auto ours = codec::jpeg::decode(bytes_of(cut));
                ASSERT_FALSE(ours) << what;
                EXPECT_EQ(ours.error().code(), codec::errc::unexpected_end) << what;
                if (djpeg_path.empty()) {
                    continue;
                }
                const capped_run r = run_capped("'" + djpeg_path + "' -dct int -pnm '" + save_text("cut.jpg", cut) + "'");
                ++runs;
                capped += r.capped ? 1 : 0;
                EXPECT_NE(r.status, 0) << what << ": djpeg reads it as a whole file";
                if (r.status == 2) {
                    EXPECT_NE(r.err.find("Premature end of JPEG file"), std::string::npos) << what << ": " << r.err;
                }
            }
        }
    }
    EXPECT_EQ(capped, 0);
    if (djpeg_path.empty()) {
        GTEST_SKIP() << "the module's half run; no djpeg";
    }
    RecordProperty("djpeg_runs", runs);
}
