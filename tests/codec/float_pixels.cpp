//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: the float pixel formats (rgb_f16, rgba_f16, rgb_f32, rgba_f32) and
// transfer. binary16 both ways for every half and against the plain bit
// conversion; the sRGB curve's tables exact against the curve in double
// (every 8-bit and 16-bit value there and back, every threshold, every
// bucket of the coarse table); image::convert between every pair of the 13
// formats, both transfers, on values past white, negative and NaN; the
// encoders of integer formats given a float image, and every decoder asked
// for a float format.
#include <tests/codec/oracle.h>

#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>
#include <string>

using namespace sgcl;
using codec::pixel_format;
using codec::transfer;
using namespace codec_test;

namespace {
    constexpr pixel_format AllFormats[] = {pixel_format::gray8,   pixel_format::gray_alpha8,  pixel_format::rgb8,     pixel_format::rgba8,   pixel_format::gray16,
                                           pixel_format::gray_alpha16, pixel_format::rgb16, pixel_format::rgba16, pixel_format::cmyk8, pixel_format::rgb_f16,
                                           pixel_format::rgba_f16, pixel_format::rgb_f32,  pixel_format::rgba_f32};

    codec::image float_image(uint32_t w, uint32_t h, pixel_format f, const std::vector<float>& values) {
        codec::image im(w, h, f);
        const unsigned n = codec::detail::channels(f);
        auto px = im.pixels();
        for (size_t i = 0; i < size_t(w) * h * n; ++i) {
            const float v = values[i % values.size()];
            if (codec::detail::half(f)) {
                const uint16_t b = codec::detail::float_to_half(v);
                std::memcpy(px.data() + 2 * i, &b, 2);
            } else {
                std::memcpy(px.data() + 4 * i, &v, 4);
            }
        }
        return im;
    }

    float channel(const codec::image& im, size_t i) {
        if (codec::detail::half(im.format())) {
            uint16_t b;
            std::memcpy(&b, im.pixels().data() + 2 * i, 2);
            return codec::detail::half_to_float(b);
        }
        float v;
        std::memcpy(&v, im.pixels().data() + 4 * i, 4);
        return v;
    }

    int byte_at(const codec::image& im, size_t i) {
        return std::to_integer<int>(im.pixels()[i]);
    }

    uint16_t word_at(const codec::image& im, size_t i) {
        uint16_t v;
        std::memcpy(&v, im.pixels().data() + 2 * i, 2);
        return v;
    }

    std::string pixels_of(const codec::image& im) {
        return std::string(reinterpret_cast<const char*>(im.pixels().data()), im.pixels().size());
    }

    bool same_bits(float a, float b) {
        return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b) || (a != a && b != b);
    }
}

TEST(CodecFloat, FormatsAreLaidOut) {
    EXPECT_EQ(codec::detail::bytes_per_pixel(pixel_format::rgb_f16), 6u);
    EXPECT_EQ(codec::detail::bytes_per_pixel(pixel_format::rgba_f16), 8u);
    EXPECT_EQ(codec::detail::bytes_per_pixel(pixel_format::rgb_f32), 12u);
    EXPECT_EQ(codec::detail::bytes_per_pixel(pixel_format::rgba_f32), 16u);
    EXPECT_TRUE(codec::detail::alpha(pixel_format::rgba_f16));
    EXPECT_FALSE(codec::detail::alpha(pixel_format::rgb_f32));
    EXPECT_FALSE(codec::detail::gray(pixel_format::rgb_f32));
    EXPECT_FALSE(codec::detail::wide(pixel_format::rgb_f16));
    codec::image im(3, 2, pixel_format::rgba_f32);
    EXPECT_EQ(im.stride(), 48u);
    EXPECT_EQ(im.pixels().size(), 96u);
    for (byte b : im.pixels()) {
        ASSERT_EQ(b, byte(0));   // all zero: black, transparent
    }
    EXPECT_THROW(codec::image(1, 1, static_cast<pixel_format>(13)), std::invalid_argument);
    EXPECT_THROW((void)im.convert(static_cast<pixel_format>(13)), std::invalid_argument);
    EXPECT_THROW((void)im.convert(pixel_format::rgb8, static_cast<transfer>(2)), std::invalid_argument);
}

TEST(CodecFloat, HalfEveryValueBothWays) {
    for (uint32_t h = 0; h < 65536; ++h) {
        const float f = codec::detail::half_to_float(uint16_t(h));
        const float p = codec::detail::half_to_float_portable(uint16_t(h));
        ASSERT_TRUE(same_bits(f, p)) << h;
        const bool nan = (h & 0x7c00) == 0x7c00 && (h & 0x3ff) != 0;
        if (nan) {
            ASSERT_TRUE(f != f) << h;
            ASSERT_EQ(codec::detail::float_to_half(f) & 0x7c00, 0x7c00);
            ASSERT_NE(codec::detail::float_to_half(f) & 0x3ff, 0);
            continue;
        }
        ASSERT_EQ(codec::detail::float_to_half(f), uint16_t(h)) << h;
        ASSERT_EQ(codec::detail::float_to_half_portable(f), uint16_t(h)) << h;
    }
    EXPECT_EQ(codec::detail::half_to_float(0x3c00), 1.0f);
    EXPECT_EQ(codec::detail::half_to_float(0x7bff), 65504.0f);
    EXPECT_EQ(codec::detail::half_to_float(0x0001), 0x1p-24f);
    EXPECT_EQ(codec::detail::half_to_float(0xfc00), -std::numeric_limits<float>::infinity());
}

TEST(CodecFloat, FloatToHalfRoundsToNearestEven) {
    // between every two neighbouring halves: the midpoint goes to the even
    // one, a hair either side to the nearer; and the portable conversion is
    // the processor's for every pattern of a float's top 20 bits and its last ones
    for (uint32_t h = 0; h < 0x7bff; ++h) {
        const double a = codec::detail::half_to_float(uint16_t(h)), b = codec::detail::half_to_float(uint16_t(h + 1));
        const float mid = float((a + b) / 2);
        const uint16_t even = (h & 1) ? uint16_t(h + 1) : uint16_t(h);
        ASSERT_EQ(codec::detail::float_to_half_portable(mid), even) << h;
        ASSERT_EQ(codec::detail::float_to_half(mid), even) << h;
        ASSERT_EQ(codec::detail::float_to_half_portable(std::nextafter(mid, 0.0f)), h) << h;
        ASSERT_EQ(codec::detail::float_to_half_portable(std::nextafter(mid, 1e9f)), uint16_t(h + 1)) << h;
    }
    EXPECT_EQ(codec::detail::float_to_half_portable(65519.0f), 0x7bff);
    EXPECT_EQ(codec::detail::float_to_half_portable(65520.0f), 0x7c00);
    EXPECT_EQ(codec::detail::float_to_half_portable(1e30f), 0x7c00);
    EXPECT_EQ(codec::detail::float_to_half_portable(-1e30f), 0xfc00);
    EXPECT_EQ(codec::detail::float_to_half_portable(1e-30f), 0x0000);
    EXPECT_EQ(codec::detail::float_to_half_portable(-0.0f), 0x8000);
    std::mt19937 rng(7);
    for (int i = 0; i < 2000000; ++i) {
        const uint32_t bits = uint32_t(rng());
        const float f = std::bit_cast<float>(bits);
        const uint16_t a = codec::detail::float_to_half(f), b = codec::detail::float_to_half_portable(f);
        if (f != f) {
            ASSERT_TRUE((a & 0x7c00) == 0x7c00 && (a & 0x3ff) && (b & 0x7c00) == 0x7c00 && (b & 0x3ff)) << bits;
        } else {
            ASSERT_EQ(a, b) << bits;
        }
    }
}

TEST(CodecFloat, Srgb8TablesAreTheCurve) {
    const auto& t = codec::detail::srgb8_tables();
    for (unsigned k = 0; k < 256; ++k) {
        ASSERT_EQ(t.to_linear[k], float(codec::detail::srgb_to_linear(k / 255.0)));
        ASSERT_EQ(codec::detail::light_to_srgb8(t.to_linear[k], t), k) << k;
    }
    for (unsigned k = 1; k < 256; ++k) {
        // the threshold is the least float at or past the light of k - 1/2
        const double exact = codec::detail::srgb_to_linear((k - 0.5) / 255.0);
        ASSERT_GE(double(t.thresholds[k]), exact);
        ASSERT_LT(double(std::nextafter(t.thresholds[k], 0.0f)), exact);
        ASSERT_EQ(codec::detail::light_to_srgb8(t.thresholds[k], t), k);
        ASSERT_EQ(codec::detail::light_to_srgb8(std::nextafter(t.thresholds[k], 0.0f), t), k - 1);
    }
    // no bucket of the coarse table holds two thresholds
    for (size_t i = 1; i + 1 < codec::detail::Srgb8Tables::Buckets; ++i) {
        const float low = std::bit_cast<float>(codec::detail::Srgb8Tables::Base + uint32_t(i - 1) * (1u << 15));
        const float high = std::bit_cast<float>(codec::detail::Srgb8Tables::Base + uint32_t(i) * (1u << 15));
        int inside = 0;
        for (unsigned k = 1; k < 256; ++k) {
            inside += t.thresholds[k] > low && t.thresholds[k] < high;
        }
        ASSERT_LE(inside, 1) << i;
    }
    // every float of [0, 1] in steps, against the curve in double where it is not a tie
    for (uint32_t bits = 0; bits <= 0x3f800000u; bits += 97) {
        const float v = std::bit_cast<float>(bits);
        const double d = codec::detail::linear_to_srgb(v) * 255.0;
        if (std::fabs(d - std::floor(d) - 0.5) < 1e-6) {
            continue;
        }
        ASSERT_EQ(codec::detail::light_to_srgb8(v, t), unsigned(std::floor(d + 0.5))) << v;
    }
    EXPECT_EQ(codec::detail::light_to_srgb8(2.0f, t), 255u);
    EXPECT_EQ(codec::detail::light_to_srgb8(-1.0f, t), 0u);
    EXPECT_EQ(codec::detail::light_to_srgb8(std::numeric_limits<float>::quiet_NaN(), t), 0u);
    EXPECT_EQ(codec::detail::light_to_srgb8(std::numeric_limits<float>::infinity(), t), 255u);
    EXPECT_EQ(codec::detail::light_to_srgb8(-std::numeric_limits<float>::infinity(), t), 0u);
}

TEST(CodecFloat, Srgb16EveryValueThereAndBack) {
    const float* t = codec::detail::srgb16_table();
    for (unsigned k = 0; k < 65536; ++k) {
        ASSERT_EQ(codec::detail::light_to_srgb16(t[k]), k) << k;
    }
    EXPECT_EQ(codec::detail::light_to_srgb16(5.0f), 65535u);
    EXPECT_EQ(codec::detail::light_to_srgb16(std::numeric_limits<float>::quiet_NaN()), 0u);
}

TEST(CodecFloat, IntegerToFloatAndBack) {
    // every 8-bit and 16-bit integer format to each float format and back
    // is the identity (the half keeps 8 bits; 16 bits need the f32)
    std::mt19937 rng(11);
    for (pixel_format src : {pixel_format::gray8, pixel_format::gray_alpha8, pixel_format::rgb8, pixel_format::rgba8, pixel_format::gray16,
                             pixel_format::gray_alpha16, pixel_format::rgb16, pixel_format::rgba16}) {
        codec::image im(64, 17, src);
        for (byte& b : im.pixels()) {
            b = byte(rng());
        }
        for (pixel_format f : {pixel_format::rgba_f16, pixel_format::rgba_f32}) {
            for (transfer t : {transfer::srgb, transfer::linear}) {
                if (codec::detail::wide(src) && f == pixel_format::rgba_f16) {
                    continue;
                }
                codec::image back = im.convert(f, t).convert(src, t);
                ASSERT_EQ(pixels_of(back), pixels_of(im)) << int(src) << " " << int(f) << " " << int(t);
            }
        }
    }
}

TEST(CodecFloat, ConvertRules) {
    codec::image px(1, 1, pixel_format::rgba8);
    px.pixels()[0] = byte(255);
    px.pixels()[1] = byte(128);
    px.pixels()[2] = byte(0);
    px.pixels()[3] = byte(128);
    codec::image srgb = px.convert(pixel_format::rgba_f32);
    EXPECT_EQ(channel(srgb, 0), 1.0f);
    EXPECT_FLOAT_EQ(channel(srgb, 1), float(codec::detail::srgb_to_linear(128 / 255.0)));
    EXPECT_NEAR(channel(srgb, 1), 0.2158605f, 1e-6);
    EXPECT_EQ(channel(srgb, 2), 0.0f);
    EXPECT_EQ(channel(srgb, 3), 128.0f / 255.0f);   // alpha linear
    codec::image lin = px.convert(pixel_format::rgba_f32, transfer::linear);
    EXPECT_EQ(channel(lin, 1), 128.0f / 255.0f);
    codec::image opaque = px.convert(pixel_format::rgb_f16);
    EXPECT_EQ(opaque.stride(), 6u);
    EXPECT_EQ(channel(opaque.convert(pixel_format::rgba_f32), 3), 1.0f);

    // past white, below black and NaN clamped on the way to integers
    codec::image wild = float_image(1, 4, pixel_format::rgb_f32,
                                    {4.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 0.5f, 1.0f,
                                     -std::numeric_limits<float>::infinity(), 0.0031308f, 1e-9f, 0.2158605f, 0.2158605f, 0.2158605f});
    codec::image eight = wild.convert(pixel_format::rgb8);
    EXPECT_EQ(byte_at(eight, 0), 255);
    EXPECT_EQ(byte_at(eight, 1), 0);
    EXPECT_EQ(byte_at(eight, 2), 0);
    EXPECT_EQ(byte_at(eight, 3), 255);
    EXPECT_EQ(byte_at(eight, 4), 188);
    EXPECT_EQ(byte_at(eight, 5), 255);
    EXPECT_EQ(byte_at(eight, 6), 0);
    EXPECT_EQ(byte_at(eight, 7), 10);   // 0.0031308 · 12.92 · 255 = 10.3
    EXPECT_EQ(byte_at(eight, 8), 0);
    EXPECT_EQ(byte_at(eight, 9), 128);
    codec::image lin8 = wild.convert(pixel_format::rgb8, transfer::linear);
    EXPECT_EQ(byte_at(lin8, 4), 128);   // 0.5 · 255 + 0.5
    codec::image sixteen = wild.convert(pixel_format::rgb16);
    EXPECT_EQ(word_at(sixteen, 0), 65535);
    EXPECT_EQ(word_at(sixteen, 1), 0);
    EXPECT_EQ(word_at(sixteen, 4), uint16_t(codec::detail::linear_to_srgb(0.5) * 65535 + 0.5));
    // gray: the luma of the encoded values; a gray light stays itself
    codec::image gray = wild.convert(pixel_format::gray8);
    EXPECT_EQ(byte_at(gray, 3), 128);
    EXPECT_EQ(byte_at(gray, 0), int(codec::detail::luma<uint8_t>(255, 0, 0)));
    // CMYK through RGB
    codec::image ink = wild.convert(pixel_format::cmyk8);
    EXPECT_EQ(pixels_of(ink), pixels_of(eight.convert(pixel_format::cmyk8)));
    // f32 to f16 and back: rounded to the nearest half, 1e9 past the largest an infinity
    codec::image h = float_image(1, 1, pixel_format::rgb_f32, {1.0f / 3.0f, 1e9f, -2.5f}).convert(pixel_format::rgb_f16);
    EXPECT_EQ(word_at(h, 0), codec::detail::float_to_half(1.0f / 3.0f));
    EXPECT_EQ(word_at(h, 1), 0x7c00);
    EXPECT_EQ(channel(h, 2), -2.5f);   // kept negative between floats
    // the metadata goes with the pixels
    px.set_orientation(6);
    EXPECT_EQ(px.convert(pixel_format::rgb_f32).orientation(), 6);
}

TEST(CodecFloat, EveryPairConverts) {
    // 13 × 13 formats, both transfers, on random bytes (NaN and infinities
    // among the floats): the size right, and from a float format every
    // integer destination equal to the float made from rgba_f32 first
    std::mt19937 rng(5);
    for (pixel_format s : AllFormats) {
        codec::image im(33, 3, s);
        for (byte& b : im.pixels()) {
            b = byte(rng());
        }
        for (pixel_format d : AllFormats) {
            for (transfer t : {transfer::srgb, transfer::linear}) {
                codec::image out = im.convert(d, t);
                ASSERT_EQ(out.format(), d);
                ASSERT_EQ(out.stride(), size_t(33) * codec::detail::bytes_per_pixel(d));
                if (codec::detail::floating(s) && !codec::detail::floating(d) && s != pixel_format::rgba_f32) {
                    ASSERT_EQ(pixels_of(out), pixels_of(im.convert(pixel_format::rgba_f32).convert(d, t))) << int(s) << " " << int(d);
                }
            }
        }
    }
}

TEST(CodecFloat, EncodersOfIntegersTakeAFloatImage) {
    std::mt19937 rng(3);
    std::vector<float> values;
    for (int i = 0; i < 997; ++i) {
        values.push_back(float(rng() % 3000) / 1000.0f - 0.2f);
    }
    for (pixel_format f : {pixel_format::rgb_f16, pixel_format::rgba_f16, pixel_format::rgb_f32, pixel_format::rgba_f32}) {
        const codec::image im = float_image(23, 9, f, values);
        const bool a = codec::detail::alpha(f);
        // 16 bits where the format holds them: PNG, TIFF, PAM/PPM
        const pixel_format deep = a ? pixel_format::rgba16 : pixel_format::rgb16;
        codec::image png = codec::png::decode(codec::png::encode(im));
        EXPECT_EQ(png.format(), deep);
        EXPECT_EQ(pixels_of(png), pixels_of(im.convert(deep)));
        codec::image tiff = codec::tiff::decode(codec::tiff::encode(im));
        EXPECT_EQ(pixels_of(tiff), pixels_of(im.convert(deep)));
        codec::image tiff_lzw = codec::tiff::decode(codec::tiff::encode(im, {.compression = codec::tiff::compression::lzw}));
        EXPECT_EQ(pixels_of(tiff_lzw), pixels_of(im.convert(deep)));
        codec::image pam = codec::pnm::decode(codec::pnm::encode(im, {.kind = codec::pnm::kind::pam}));
        EXPECT_EQ(pixels_of(pam), pixels_of(im.convert(deep)));
        codec::image ppm = codec::pnm::decode(codec::pnm::encode(im, {.kind = codec::pnm::kind::ppm}));
        EXPECT_EQ(pixels_of(ppm), pixels_of(im.convert(pixel_format::rgb16)));
        // 8 bits elsewhere
        const pixel_format shallow = a ? pixel_format::rgba8 : pixel_format::rgb8;
        EXPECT_EQ(pixels_of(codec::qoi::decode(codec::qoi::encode(im))), pixels_of(im.convert(shallow)));
        EXPECT_EQ(pixels_of(codec::bmp::decode(codec::bmp::encode(im))), pixels_of(im.convert(shallow)));
        EXPECT_EQ(pixels_of(codec::webp::decode(codec::webp::encode(im, {.lossless = true}))), pixels_of(im.convert(shallow)));
        codec::image jpeg = codec::jpeg::decode(codec::jpeg::encode(im));
        EXPECT_EQ(jpeg.width(), 23u);
        EXPECT_EQ(pixels_of(jpeg), pixels_of(codec::jpeg::decode(codec::jpeg::encode(im.convert(pixel_format::rgb8)))));
        codec::image gif = codec::gif::decode(codec::gif::encode(im));
        EXPECT_EQ(gif.height(), 9u);
        auto ico = codec::ico::encode(im);
        ASSERT_TRUE(ico);
        EXPECT_EQ(codec::ico::decode(*ico)->width(), 23u);
        auto heic = codec::heif::encode(im);
        if (heic) {
            EXPECT_EQ(codec::heif::decode(*heic)->width(), 23u);
        } else {
            EXPECT_EQ(heic.error().code(), codec::errc::unsupported);
        }
    }
}

TEST(CodecFloat, DecodersGiveAFloatFormat) {
    // a decoder asked for a float format converts each row as convert does
    std::mt19937 rng(9);
    codec::image im(19, 7, pixel_format::rgba16);
    for (byte& b : im.pixels()) {
        b = byte(rng());
    }
    const vector<byte> png = codec::png::encode(im);
    for (pixel_format f : {pixel_format::rgb_f16, pixel_format::rgba_f16, pixel_format::rgb_f32, pixel_format::rgba_f32}) {
        codec::image read = codec::decode(png, {.want = f});
        EXPECT_EQ(pixels_of(read), pixels_of(im.convert(f)));
        codec::image q = codec::decode(codec::qoi::encode(im), {.want = f});
        EXPECT_EQ(pixels_of(q), pixels_of(im.convert(pixel_format::rgba8).convert(f)));
        codec::image j = codec::decode(codec::jpeg::encode(im), {.want = f});
        EXPECT_EQ(pixels_of(j), pixels_of(codec::jpeg::decode(codec::jpeg::encode(im))->convert(f)));
        codec::image g = codec::decode(codec::gif::encode(im), {.want = f});
        EXPECT_EQ(pixels_of(g), pixels_of(codec::gif::decode(codec::gif::encode(im))->convert(f)));
        codec::image w = codec::decode(codec::webp::encode(im, {.lossless = true}), {.want = f});
        EXPECT_EQ(pixels_of(w), pixels_of(im.convert(pixel_format::rgba8).convert(f)));
        codec::image t = codec::decode(codec::tiff::encode(im), {.want = f});
        EXPECT_EQ(pixels_of(t), pixels_of(im.convert(f)));
        codec::image b = codec::decode(codec::bmp::encode(im), {.want = f});
        EXPECT_EQ(pixels_of(b), pixels_of(im.convert(pixel_format::rgba8).convert(f)));
    }
}

TEST(CodecFloat, LimitsAtSixteenBytesAPixel) {
    // the size bound is what an image of rgba_f32 can address
    const codec::limits all{.max_pixels = ~uint64_t(0)};
    EXPECT_FALSE(codec::detail::check_size(1u << 30, 1u << 28, all, 0));   // 2^58 pixels
    auto past = codec::detail::check_size(0xFFFFFFFFu, 0xFFFFFFFFu, all, 0);
    ASSERT_TRUE(past);
    EXPECT_EQ(past->code(), codec::errc::too_large);
    auto just = codec::detail::check_size(1u << 31, 1u << 28, all, 0);   // 2^59 pixels: 2^63 bytes
    ASSERT_TRUE(just);
}
