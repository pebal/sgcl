//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: Radiance HDR (hdr.h) and PFM (pnm.h's PF and Pf). RGBE both ways
// (the error of a pixel within half its mantissa's step, a pixel read
// written back as it was), the run-length and flat scanlines at every width
// around their bounds, the old runs, the eight orientations, XYZE, the
// header's limits; files ffmpeg writes read as ffmpeg reads them, and files
// written here read by ffmpeg and by ImageIO (the float oracle) as the
// module reads them; sniffing, decode, load and save; streams; every
// truncation and the malformed forms.
#include <tests/codec/oracle.h>
#include <src/codec/detail/hdr_codec.h>   // RGBE's conversions (the library's, DESIGN 571)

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

namespace {
    std::string scratch(const std::string& name) {
        return (scratch_path("sgcl_codec_hdr_tests") / name).string();
    }

    std::string save_bytes(const std::string& name, const vector<byte>& data) {
        const std::string path = scratch(name);
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        return path;
    }

    vector<byte> bytes_of(const std::string& s) {
        vector<byte> v(s.size());
        std::memcpy(v.data(), s.data(), s.size());
        return v;
    }

    std::string pixels_of(const codec::image& im) {
        return std::string(reinterpret_cast<const char*>(im.pixels().data()), im.pixels().size());
    }

    float at(const codec::image& im, size_t i) {
        float v;
        std::memcpy(&v, im.pixels().data() + 4 * i, 4);
        return v;
    }

    codec::image light(uint32_t w, uint32_t h, uint32_t seed, float most = 1000.0f) {
        codec::image im(w, h, pixel_format::rgb_f32);
        std::mt19937 rng(seed);
        auto px = im.pixels();
        for (size_t i = 0; i < size_t(w) * h * 3; ++i) {
            // runs of equal pixels too, for the run-length form
            const float v = (rng() % 4 == 0 && i >= 3) ? at(im, i - 3) : std::ldexp(float(rng() % 10000) / 10000.0f, int(rng() % 24) - 12) * most / 4096.0f;
            std::memcpy(px.data() + 4 * i, &v, 4);
        }
        return im;
    }

    // A header and its scanlines of RGBE bytes, given as they go in the file
    std::string radiance(const std::string& resolution, const std::string& body, const std::string& format = "32-bit_rle_rgbe") {
        return "#?RADIANCE\n# made by the tests\nFORMAT=" + format + "\nEXPOSURE=1.0\n\n" + resolution + "\n" + body;
    }

    std::string flat(const std::vector<uint8_t>& rgbe) {
        return std::string(reinterpret_cast<const char*>(rgbe.data()), rgbe.size());
    }

    struct pieces {
        using families = sgcl::families<io::family::reader>;

        const std::string* data;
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

    struct broken_writer {
        using families = sgcl::families<io::family::writer>;

        size_t left;

        expected<size_t, io::error> write(span<const std::byte> b) {
            if (b.size() > left) {
                return unexpected(io::error(std::make_error_code(std::errc::no_space_on_device), "write"));
            }
            left -= b.size();
            return b.size();
        }
    };

    bool have_ffmpeg() {
        static const bool yes = have_program("ffmpeg");
        return yes;
    }

    // ffmpeg's floats of a file's first image, as r, g, b per pixel
    std::optional<std::vector<float>> ffmpeg_floats(const std::string& path, uint32_t w, uint32_t h) {
        auto out = run_text("ffmpeg -v error -i '" + path + "' -frames:v 1 -f rawvideo -pix_fmt gbrpf32le -");
        if (!out || out->size() != size_t(w) * h * 12) {
            return std::nullopt;
        }
        std::vector<float> v(size_t(w) * h * 3);
        const size_t plane = size_t(w) * h;
        for (size_t i = 0; i < plane; ++i) {
            float g, b, r;
            std::memcpy(&g, out->data() + 4 * i, 4);
            std::memcpy(&b, out->data() + 4 * (plane + i), 4);
            std::memcpy(&r, out->data() + 4 * (2 * plane + i), 4);
            v[3 * i] = r;
            v[3 * i + 1] = g;
            v[3 * i + 2] = b;
        }
        return v;
    }
}

TEST(CodecHdr, RgbeBothWays) {
    // every RGBE pixel whose brightest mantissa is normalised (128..255)
    // back to its bytes, for a spread of exponents
    for (int e : {1, 60, 120, 128, 129, 136, 200, 255}) {
        for (int m = 128; m < 256; m += 3) {
            const uint8_t p[4] = {uint8_t(m), uint8_t(m / 2), uint8_t(m / 7), uint8_t(e)};
            float f[3];
            codec::detail::rgbe_to_float(p, f);
            EXPECT_EQ(f[0], std::ldexp(float(m), e - 136));
            uint8_t q[4];
            codec::detail::float_to_rgbe(f[0], f[1], f[2], q);
            ASSERT_EQ(std::memcmp(p, q, 4), 0) << e << " " << m;
        }
    }
    uint8_t q[4];
    codec::detail::float_to_rgbe(0, 0, 0, q);
    EXPECT_EQ(q[3], 0);
    codec::detail::float_to_rgbe(-5, std::nanf(""), 1e-40f, q);
    EXPECT_EQ(q[0] | q[1] | q[2] | q[3], 0);
    codec::detail::float_to_rgbe(INFINITY, 1, 1, q);
    EXPECT_EQ(q[0], 255);
    EXPECT_EQ(q[3], 255);
    codec::detail::float_to_rgbe(0.999999f, 0, 0, q);   // rounds up to 256: one exponent more
    EXPECT_EQ(q[0], 128);
    EXPECT_EQ(q[3], 129);
    float f[3];
    const uint8_t zero_e[4] = {200, 100, 50, 0};
    codec::detail::rgbe_to_float(zero_e, f);
    EXPECT_EQ(f[0], 0.0f);
}

TEST(CodecHdr, RoundTripAtEveryWidth) {
    for (uint32_t w : {1u, 2u, 7u, 8u, 9u, 127u, 128u, 129u, 300u, 1000u}) {
        const codec::image im = light(w, 5, w);
        auto file = codec::hdr::encode(im);
        ASSERT_TRUE(file);
        auto back = codec::hdr::decode(*file);
        ASSERT_TRUE(back) << back.error().message().c_str();
        ASSERT_EQ(back->format(), pixel_format::rgb_f32);
        ASSERT_EQ(back->width(), w);
        for (size_t i = 0; i < size_t(w) * 5; ++i) {
            const float r = at(im, 3 * i), g = at(im, 3 * i + 1), b = at(im, 3 * i + 2);
            const float most = std::max({r, g, b});
            for (int c = 0; c < 3; ++c) {
                // half a step of the shared mantissa
                ASSERT_LE(std::fabs(at(*back, 3 * i + size_t(c)) - at(im, 3 * i + size_t(c))), most / 255.0f + 1e-30f) << w << " " << i;
            }
        }
        // a pixel read is written as it was
        ASSERT_EQ(pixels_of(codec::hdr::decode(codec::hdr::encode(*back)).value()), pixels_of(*back)) << w;
        // the run-length form from a width of 8 (2 2 and the width first)
        const auto* p = reinterpret_cast<const uint8_t*>(file->data());
        const std::string head(reinterpret_cast<const char*>(p), file->size());
        const size_t body = head.find("+X " + std::to_string(w) + "\n") + 4 + std::to_string(w).size();
        EXPECT_EQ(head.compare(0, 11, "#?RADIANCE\n"), 0);
        EXPECT_EQ(w >= 8 && p[body] == 2 && p[body + 1] == 2, w >= 8) << w;
    }
}

TEST(CodecHdr, WidthsOfTheFormsEnds) {
    // 32767 is the widest run-length scanline, 32768 is flat
    for (uint32_t w : {32767u, 32768u}) {
        const codec::image im = light(w, 2, 77);
        auto file = codec::hdr::encode(im);
        auto back = codec::hdr::decode(*file);
        ASSERT_TRUE(back);
        EXPECT_EQ(pixels_of(codec::hdr::decode(codec::hdr::encode(*back)).value()), pixels_of(*back));
        if (w == 32768) {
            EXPECT_EQ(file->size(), std::string("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 32768\n").size() + size_t(w) * 2 * 4);
        }
    }
}

TEST(CodecHdr, EveryOrientation) {
    // a 3 × 2 picture of pixels 0..5 (row by row from the top left), each a
    // mantissa of its number + 1, written in the order each resolution line says
    struct Case {
        const char* line;
        int order[6];   // the picture's pixel each scanline pixel is, in file order
    };
    const Case cases[] = {
        {"-Y 2 +X 3", {0, 1, 2, 3, 4, 5}}, {"-Y 2 -X 3", {2, 1, 0, 5, 4, 3}}, {"+Y 2 +X 3", {3, 4, 5, 0, 1, 2}}, {"+Y 2 -X 3", {5, 4, 3, 2, 1, 0}},
        {"+X 3 -Y 2", {0, 3, 1, 4, 2, 5}}, {"+X 3 +Y 2", {3, 0, 4, 1, 5, 2}}, {"-X 3 -Y 2", {2, 5, 1, 4, 0, 3}}, {"-X 3 +Y 2", {5, 2, 4, 1, 3, 0}},
    };
    for (const Case& c : cases) {
        std::vector<uint8_t> px;
        for (int k : c.order) {
            px.insert(px.end(), {uint8_t(k + 1), 0, 0, 136});
        }
        auto im = codec::hdr::decode(bytes_of(radiance(c.line, flat(px))));
        ASSERT_TRUE(im) << c.line;
        ASSERT_EQ(im->width(), 3u) << c.line;
        ASSERT_EQ(im->height(), 2u) << c.line;
        for (int k = 0; k < 6; ++k) {
            EXPECT_EQ(at(*im, size_t(3 * k)), float(k + 1)) << c.line << " " << k;
        }
    }
}

TEST(CodecHdr, OldRuns) {
    // 1 1 1 n repeats the pixel before n times, a run after a run 256 times more
    std::vector<uint8_t> px = {10, 0, 0, 136, 1, 1, 1, 3, 20, 0, 0, 136, 1, 1, 1, 1, 1, 1, 1, 1};   // 10 ×4, 20, then 1 + 256
    auto im = codec::hdr::decode(bytes_of(radiance("-Y 1 +X 262", flat(px))));
    ASSERT_TRUE(im) << im.error().message().c_str();
    EXPECT_EQ(at(*im, 0), 10.0f);
    EXPECT_EQ(at(*im, 9), 10.0f);
    EXPECT_EQ(at(*im, 12), 20.0f);
    EXPECT_EQ(at(*im, 3 * 261), 20.0f);
    // a run first in a scanline, or past it
    EXPECT_EQ(codec::hdr::decode(bytes_of(radiance("-Y 1 +X 4", flat({1, 1, 1, 3, 1, 1, 1, 1})))).error().code(), codec::errc::corrupt);
    EXPECT_EQ(codec::hdr::decode(bytes_of(radiance("-Y 1 +X 4", flat({9, 0, 0, 136, 1, 1, 1, 4})))).error().code(), codec::errc::corrupt);
}

// The image is made once a sixteenth of the scanlines are decoded (DESIGN
// 561 (3)); the lines before wait as RGBE and go into it then. Pictures of
// 300 × 50 and 50 × 300 in all eight orientations (Y first: 50 or 300
// scanlines, the image made after 3 or 18; X first the same as columns),
// each pixel k (row by row from the top left) R = k % 251 + 1 and G =
// k / 251 + 1, B 128 at an exponent of 136 (a mantissa as its light), written in
// the order its resolution line says: every pixel where it belongs, from
// memory and from a stream of small pieces, and converted (rgba_f16) as
// the native image converts
TEST(CodecHdr, EveryOrientationPastTheStagedLines) {
    for (const auto& [w, h] : {std::pair<uint32_t, uint32_t>{300, 50}, {50, 300}}) {
        for (const char* form : {"-Y +X", "-Y -X", "+Y +X", "+Y -X", "+X -Y", "+X +Y", "-X -Y", "-X +Y"}) {
            const bool y_first = form[1] == 'Y';
            const char s1 = form[0], s2 = form[3];
            const uint32_t n1 = y_first ? h : w, n2 = y_first ? w : h;
            const std::string line = std::string(1, s1) + form[1] + " " + std::to_string(n1) + " " + s2 + form[4] + " " + std::to_string(n2);
            std::string body;
            for (uint32_t i = 0; i < n1; ++i) {
                for (uint32_t j = 0; j < n2; ++j) {
                    uint32_t x, y;
                    if (y_first) {
                        y = s1 == '-' ? i : h - 1 - i;
                        x = s2 == '+' ? j : w - 1 - j;
                    } else {
                        x = s1 == '+' ? i : w - 1 - i;
                        y = s2 == '-' ? j : h - 1 - j;
                    }
                    const uint32_t k = y * w + x;
                    body += flat({uint8_t(k % 251 + 1), uint8_t(k / 251 + 1), 128, 136});   // B 128: never the 2 2 of the run-length form
                }
            }
            const std::string file = radiance(line, body);
            auto im = codec::hdr::decode(bytes_of(file));
            ASSERT_TRUE(im) << line << ": " << im.error().message().c_str();
            ASSERT_EQ(im->width(), w) << line;
            ASSERT_EQ(im->height(), h) << line;
            for (uint32_t k = 0; k < w * h; ++k) {
                ASSERT_EQ(at(*im, 3 * size_t(k)), float(k % 251 + 1)) << line << " " << k;
                ASSERT_EQ(at(*im, 3 * size_t(k) + 1), float(k / 251 + 1)) << line << " " << k;
                ASSERT_EQ(at(*im, 3 * size_t(k) + 2), 128.0f) << line << " " << k;
            }
            tracked_ptr<pieces> p = make_tracked<pieces>(&file, 13);
            auto streamed = codec::hdr::decode(io::reader(p));
            ASSERT_TRUE(streamed) << line;
            EXPECT_EQ(pixels_of(*streamed), pixels_of(*im)) << line;
            auto half = codec::hdr::decode(bytes_of(file), {.want = pixel_format::rgba_f16});
            ASSERT_TRUE(half) << line;
            EXPECT_EQ(pixels_of(*half), pixels_of(im->convert(pixel_format::rgba_f16))) << line;
        }
    }
}

// Old runs keep a scanline of any length in a few bytes (DESIGN 561 (3)):
// 64 scanlines of 4098 pixels, each a pixel, a run of 1 and a run of 16 ×
// 256 (12 bytes), make the whole image, Y first and X first
TEST(CodecHdr, OldRunsOverManyScanlines) {
    for (const char* line : {"-Y 64 +X 4098", "+X 64 -Y 4098"}) {
        std::string body;
        for (int i = 0; i < 64; ++i) {
            body += flat({uint8_t(i + 1), 0, 0, 136, 1, 1, 1, 1, 1, 1, 1, 16});
        }
        auto im = codec::hdr::decode(bytes_of(radiance(line, body)));
        ASSERT_TRUE(im) << line << ": " << im.error().message().c_str();
        const bool y_first = line[1] == 'Y';
        ASSERT_EQ(im->width(), y_first ? 4098u : 64u) << line;
        ASSERT_EQ(im->height(), y_first ? 64u : 4098u) << line;
        for (uint32_t y = 0; y < im->height(); y += 37) {
            for (uint32_t x = 0; x < im->width(); x += 41) {
                const uint32_t scanline = y_first ? y : x;
                ASSERT_EQ(at(*im, 3 * (size_t(y) * im->width() + x)), float(scanline + 1)) << line << " " << x << " " << y;
            }
        }
    }
}

TEST(CodecHdr, RunLengthScanlines) {
    // made by hand: a width of 10, each channel a run and literals
    std::string body = flat({2, 2, 0, 10});
    for (int c = 0; c < 4; ++c) {
        const uint8_t v = c == 3 ? 130 : uint8_t(100 + c);
        body += flat({128 + 6, v, 4, v, uint8_t(v + 1), v, v});
    }
    auto im = codec::hdr::decode(bytes_of(radiance("-Y 1 +X 10", body)));
    ASSERT_TRUE(im) << im.error().message().c_str();
    EXPECT_EQ(at(*im, 0), std::ldexp(100.0f, 130 - 136));
    EXPECT_EQ(at(*im, 3 * 7 + 1), std::ldexp(102.0f, 131 - 136));   // the literal's second byte in every channel, the exponent too
    EXPECT_EQ(at(*im, 3 * 8 + 1), std::ldexp(101.0f, 130 - 136));
    // a scanline of another length, a run past it, a literal of 0
    EXPECT_EQ(codec::hdr::decode(bytes_of(radiance("-Y 1 +X 10", flat({2, 2, 0, 11})))).error().code(), codec::errc::corrupt);
    EXPECT_EQ(codec::hdr::decode(bytes_of(radiance("-Y 1 +X 10", flat({2, 2, 0, 10, 128 + 11, 1})))).error().code(), codec::errc::corrupt);
    EXPECT_EQ(codec::hdr::decode(bytes_of(radiance("-Y 1 +X 10", flat({2, 2, 0, 10, 0})))).error().code(), codec::errc::corrupt);
    EXPECT_EQ(codec::hdr::decode(bytes_of(radiance("-Y 1 +X 10", flat({2, 2, 0, 10, 11})))).error().code(), codec::errc::corrupt);
    // under a width of 8, 2 2 0 n is a flat pixel
    auto small = codec::hdr::decode(bytes_of(radiance("-Y 1 +X 1", flat({2, 2, 0, 136}))));
    ASSERT_TRUE(small);
    EXPECT_EQ(at(*small, 0), 2.0f);
}

TEST(CodecHdr, Xyze) {
    // the equal-energy white of Radiance's XYZ is its RGB's white
    auto im = codec::hdr::decode(bytes_of(radiance("-Y 1 +X 1", flat({128, 128, 128, 129}), "32-bit_rle_xyze")));
    ASSERT_TRUE(im);
    for (int c = 0; c < 3; ++c) {
        EXPECT_NEAR(at(*im, size_t(c)), 1.0f, 2e-4f);
    }
    EXPECT_EQ(codec::hdr::decode(bytes_of(radiance("-Y 1 +X 1", flat({1, 1, 1, 1}), "16-bit_whatever"))).error().code(), codec::errc::unsupported);
}

TEST(CodecHdr, HeaderAndMalformed) {
    const std::string px = flat({128, 64, 32, 129});
    EXPECT_TRUE(codec::hdr::decode(bytes_of("#?RGBE\n\n-Y 1 +X 1\n" + px)));                       // no FORMAT: RGBE
    EXPECT_TRUE(codec::hdr::decode(bytes_of("#?RADIANCE\r\nFORMAT=32-bit_rle_rgbe\r\n\r\n-Y 1 +X 1\r\n" + px)));
    EXPECT_TRUE(codec::hdr::decode(bytes_of("#?ANYPROGRAM\n\n-Y 1 +X 1\n" + px)));
    EXPECT_EQ(codec::hdr::decode(bytes_of("RADIANCE\n\n-Y 1 +X 1\n" + px)).error().code(), codec::errc::corrupt);
    for (const char* bad : {"-Y 1", "-Y 1 +Y 1", "Y 1 +X 1", "-Y +X 1", "-Y 1 +X 1 extra", "-Z 1 +X 1", "-Y 99999999999 +X 1", "-Y 1 +X"}) {
        EXPECT_EQ(codec::hdr::decode(bytes_of("#?RADIANCE\n\n" + std::string(bad) + "\n" + px)).error().code(), codec::errc::corrupt) << bad;
    }
    EXPECT_EQ(codec::hdr::decode(bytes_of("#?RADIANCE\n\n-Y 0 +X 1\n")).error().code(), codec::errc::corrupt);
    EXPECT_EQ(codec::hdr::decode(bytes_of("#?RADIANCE\n\n-Y 100000 +X 100000\n"), {.limits = {.max_pixels = 1000}}).error().code(), codec::errc::too_large);
    EXPECT_EQ(codec::hdr::decode(bytes_of("#?RADIANCE\n" + std::string(5000, 'x') + "\n\n-Y 1 +X 1\n" + px), {.limits = {.max_metadata = 1000}}).error().code(),
              codec::errc::too_large);
    EXPECT_EQ(codec::hdr::decode(bytes_of(""), {}).error().code(), codec::errc::unexpected_end);
    EXPECT_EQ(codec::hdr::decode(bytes_of("#?RADIANCE\n\n-Y 1 +X 1\n" + px), {.want = static_cast<pixel_format>(200)}).error().code(),
              codec::errc::invalid_argument);
    // every truncation of a file of both forms: the end, never a crash
    const vector<byte> whole = codec::hdr::encode(light(40, 3, 9));
    const std::string s(reinterpret_cast<const char*>(whole.data()), whole.size());
    for (size_t n = 0; n < s.size(); ++n) {
        auto r = codec::hdr::decode(bytes_of(s.substr(0, n)));
        ASSERT_FALSE(r) << n;
        ASSERT_EQ(r.error().code(), codec::errc::unexpected_end) << n;
    }
}

TEST(CodecHdr, Want) {
    const codec::image im = light(20, 4, 3, 2.0f);
    const vector<byte> file = codec::hdr::encode(im);
    const codec::image native = codec::hdr::decode(file).value();
    for (pixel_format f : {pixel_format::rgba8, pixel_format::gray16, pixel_format::rgba_f16, pixel_format::cmyk8}) {
        auto r = codec::hdr::decode(file, {.want = f});
        ASSERT_TRUE(r);
        EXPECT_EQ(pixels_of(*r), pixels_of(native.convert(f)));
    }
    // an integer image written as its light, read back as it was (gray:
    // a shared exponent keeps every channel's 8 bits of mantissa)
    codec::image eight(30, 2, pixel_format::rgba8);
    std::mt19937 rng(1);
    for (size_t i = 0; i < 60; ++i) {
        const byte v = byte(rng());
        eight.pixels()[4 * i] = eight.pixels()[4 * i + 1] = eight.pixels()[4 * i + 2] = v;
        eight.pixels()[4 * i + 3] = byte(rng());
    }
    auto back = codec::hdr::decode(codec::hdr::encode(eight), {.want = pixel_format::rgb8});
    ASSERT_TRUE(back);
    const codec::image want = eight.convert(pixel_format::rgb8);
    for (size_t i = 0; i < want.pixels().size(); ++i) {
        ASSERT_LE(std::abs(std::to_integer<int>(back->pixels()[i]) - std::to_integer<int>(want.pixels()[i])), 1) << i;
    }
}

TEST(CodecHdr, StreamsAndFiles) {
    const codec::image im = light(50, 6, 21);
    const vector<byte> file = codec::hdr::encode(im);
    const std::string s(reinterpret_cast<const char*>(file.data()), file.size());
    const codec::image memory = codec::hdr::decode(file).value();
    for (size_t step : {1u, 3u, 7u, 64u, 100000u}) {
        tracked_ptr<pieces> p = make_tracked<pieces>(&s, step);
        auto r = codec::hdr::decode(io::reader(p));
        ASSERT_TRUE(r) << step;
        EXPECT_EQ(pixels_of(*r), pixels_of(memory));
        tracked_ptr<pieces> q = make_tracked<pieces>(&s, step);
        auto d = codec::decode(io::reader(q));
        ASSERT_TRUE(d);
        EXPECT_EQ(pixels_of(*d), pixels_of(memory));
    }
    std::string written;
    tracked_ptr<collect> c = make_tracked<collect>(&written);
    ASSERT_TRUE(codec::hdr::encode(im, io::writer(c)));
    EXPECT_EQ(written, s);
    tracked_ptr<broken_writer> w = make_tracked<broken_writer>(20);
    auto failed = codec::hdr::encode(im, io::writer(w));
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error().code(), codec::errc::io);
    EXPECT_EQ(codec::sniff(file), codec::format::hdr);
    EXPECT_EQ(codec::sniff(bytes_of("#?RGBE\n")), codec::format::hdr);
    EXPECT_FALSE(codec::sniff(bytes_of("#?RADIANC")));
    EXPECT_EQ(pixels_of(codec::decode(file).value()), pixels_of(memory));
    for (const char* name : {"a.hdr", "b.PIC"}) {
        const std::string path = scratch(name);
        ASSERT_TRUE(im.save(path.c_str()));
        auto loaded = codec::load(path.c_str());
        ASSERT_TRUE(loaded);
        EXPECT_EQ(pixels_of(*loaded), pixels_of(memory));
    }
}

TEST(CodecHdr, AgainstFfmpeg) {
    if (!have_ffmpeg()) {
        GTEST_SKIP() << "no ffmpeg";
    }
    // ours read by ffmpeg: the same floats, bit for bit
    for (uint32_t w : {5u, 64u, 333u}) {
        const codec::image im = light(w, 7, w + 100);
        const std::string path = save_bytes("ours_" + std::to_string(w) + ".hdr", codec::hdr::encode(im));
        auto theirs = ffmpeg_floats(path, w, 7);
        ASSERT_TRUE(theirs);
        const codec::image ours = codec::load(path.c_str()).value();
        for (size_t i = 0; i < theirs->size(); ++i) {
            ASSERT_EQ((*theirs)[i], at(ours, i)) << w << " " << i;
        }
    }
    // ffmpeg's file (of a PNG of 16 bits) read as ffmpeg reads it
    codec::image deep(97, 31, pixel_format::rgb16);
    std::mt19937 rng(4);
    for (byte& b : deep.pixels()) {
        b = byte(rng() % 3 ? rng() : 0);
    }
    const std::string png = save_bytes("deep.png", codec::png::encode(deep));
    const std::string made = scratch("ffmpeg.hdr");
    ASSERT_EQ(run_status("ffmpeg -v error -y -i '" + png + "' -c:v hdr '" + made + "'", convert_cap), 0);
    auto theirs = ffmpeg_floats(made, 97, 31);
    ASSERT_TRUE(theirs);
    const codec::image ours = codec::load(made.c_str()).value();
    ASSERT_EQ(ours.width(), 97u);
    for (size_t i = 0; i < theirs->size(); ++i) {
        ASSERT_EQ((*theirs)[i], at(ours, i)) << i;
    }
}

TEST(CodecHdr, AgainstImageIO) {
    const std::string& exe = float_oracle();
    if (exe.empty()) {
        GTEST_SKIP() << "no ImageIO";
    }
    // ImageIO reads ours to halves: ours rounded to a half each
    const codec::image im = light(41, 9, 55, 50.0f);
    const std::string path = save_bytes("imageio.hdr", codec::hdr::encode(im));
    auto out = run_text("'" + exe + "' float '" + path + "'");
    ASSERT_TRUE(out);
    const size_t head = out->find('\n') + 1;
    ASSERT_EQ(out->substr(0, head), "41 9\n");
    const codec::image ours = codec::load(path.c_str()).value();
    for (size_t i = 0; i < size_t(41) * 9; ++i) {
        for (int c = 0; c < 3; ++c) {
            float v;
            std::memcpy(&v, out->data() + head + 16 * i + 4 * size_t(c), 4);
            const float mine = codec::detail::half_to_float(codec::detail::float_to_half(at(ours, 3 * i + size_t(c))));
            ASSERT_EQ(v, mine) << i << " " << c;
        }
    }
}

TEST(CodecPfm, RoundTripAndForms) {
    const codec::image im = light(13, 5, 8, 100.0f);
    const vector<byte> file = codec::pnm::encode(im);   // automatic: PFM for a float image
    ASSERT_EQ(std::string(reinterpret_cast<const char*>(file.data()), 3), "PF\n");
    auto back = codec::pnm::decode(file);
    ASSERT_TRUE(back);
    EXPECT_EQ(back->format(), pixel_format::rgb_f32);
    EXPECT_EQ(pixels_of(*back), pixels_of(im));
    // gray as Pf, read back as three equal channels
    codec::image gray(4, 3, pixel_format::gray16);
    for (size_t i = 0; i < 12; ++i) {
        const uint16_t v = uint16_t(i * 5000);
        std::memcpy(gray.pixels().data() + 2 * i, &v, 2);
    }
    const vector<byte> pf = codec::pnm::encode(gray, {.kind = codec::pnm::kind::pfm});
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(pf.data()), 3), "Pf\n");
    EXPECT_EQ(pf.size(), std::string("Pf\n4 3\n-1.0\n").size() + 12 * 4);
    const codec::image g = codec::pnm::decode(pf).value();
    EXPECT_EQ(pixels_of(g), pixels_of(gray.convert(pixel_format::rgb_f32)));
    // a big-endian file (a positive scale, not applied), rows from the bottom
    std::string be = "PF\n1 2\n2.5\n";
    for (float v : {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}) {
        const uint32_t b = __builtin_bswap32(std::bit_cast<uint32_t>(v));
        be.append(reinterpret_cast<const char*>(&b), 4);
    }
    auto two = codec::pnm::decode(bytes_of(be));
    ASSERT_TRUE(two);
    EXPECT_EQ(at(*two, 0), 4.0f);   // the top row is the file's last
    EXPECT_EQ(at(*two, 3), 1.0f);
    EXPECT_EQ(codec::sniff(bytes_of(be)), codec::format::pnm);
    EXPECT_EQ(pixels_of(codec::decode(bytes_of(be)).value()), pixels_of(*two));
    // malformed
    EXPECT_EQ(codec::pnm::decode(bytes_of("PF\n1 1\n0\n" + std::string(12, '\0'))).error().code(), codec::errc::corrupt);
    EXPECT_EQ(codec::pnm::decode(bytes_of("PF\n1 1\nabc\n" + std::string(12, '\0'))).error().code(), codec::errc::corrupt);
    EXPECT_EQ(codec::pnm::decode(bytes_of("PF\n1 1\n-1.0\n" + std::string(11, '\0'))).error().code(), codec::errc::unexpected_end);
    EXPECT_EQ(codec::pnm::decode(bytes_of("PF\n1 1\n-1.0")).error().code(), codec::errc::unexpected_end);
    EXPECT_EQ(codec::pnm::decode(bytes_of("PF\n1 1\n" + std::string(100, '1') + "\n")).error().code(), codec::errc::corrupt);
    EXPECT_EQ(codec::pnm::encode(im, {.kind = codec::pnm::kind::pfm, .plain = true}).error().code(), codec::errc::invalid_argument);
    const std::string s(reinterpret_cast<const char*>(file.data()), file.size());
    for (size_t n = 0; n < s.size(); ++n) {
        ASSERT_FALSE(codec::pnm::decode(bytes_of(s.substr(0, n)))) << n;
    }
    for (size_t step : {1u, 5u, 1000u}) {
        tracked_ptr<pieces> p = make_tracked<pieces>(&s, step);
        EXPECT_EQ(pixels_of(codec::pnm::decode(io::reader(p)).value()), pixels_of(im));
    }
    const std::string path = scratch("a.pfm");
    ASSERT_TRUE(im.save(path.c_str()));
    EXPECT_EQ(pixels_of(codec::load(path.c_str()).value()), pixels_of(im));
    // an alpha image's alpha left out, an integer image as its light
    codec::image rgba(2, 2, pixel_format::rgba8);
    rgba.pixels()[0] = byte(255);
    EXPECT_EQ(pixels_of(codec::pnm::decode(codec::pnm::encode(rgba, {.kind = codec::pnm::kind::pfm})).value()), pixels_of(rgba.convert(pixel_format::rgb_f32)));
}

TEST(CodecPfm, AgainstFfmpeg) {
    if (!have_ffmpeg()) {
        GTEST_SKIP() << "no ffmpeg";
    }
    const codec::image im = light(21, 8, 66, 10.0f);
    const std::string path = save_bytes("ours.pfm", codec::pnm::encode(im));
    auto theirs = ffmpeg_floats(path, 21, 8);
    ASSERT_TRUE(theirs);
    for (size_t i = 0; i < theirs->size(); ++i) {
        ASSERT_EQ((*theirs)[i], at(im, i)) << i;
    }
    // ffmpeg's PFM of a 16-bit PNG read as ffmpeg reads it
    codec::image deep(17, 9, pixel_format::rgb16);
    std::mt19937 rng(14);
    for (byte& b : deep.pixels()) {
        b = byte(rng());
    }
    const std::string png = save_bytes("deep_pfm.png", codec::png::encode(deep));
    const std::string made = scratch("ffmpeg.pfm");
    ASSERT_EQ(run_status("ffmpeg -v error -y -i '" + png + "' -c:v pfm '" + made + "'", convert_cap), 0);
    auto read = ffmpeg_floats(made, 17, 9);
    ASSERT_TRUE(read);
    const codec::image ours = codec::load(made.c_str()).value();
    for (size_t i = 0; i < read->size(); ++i) {
        ASSERT_EQ((*read)[i], at(ours, i)) << i;
    }
}
