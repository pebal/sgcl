//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: OpenEXR's DWAA and DWAB (exr.h, detail/exr_dwa.h). The pieces on
// their own (the perceptual curve's tables, the DCT both ways, Y'CbCr both
// ways, the quantiser's tolerance, the AC runs); the module's files through
// the module and back (alpha exact, the color within the loss of its level,
// level 0 near the halves' rounding); OpenEXR's tools as the oracle both
// ways: exrmetrics reads the module's DWA files to what the module reads,
// and writes DWAA and DWAB of the module's pictures (half and float, RGB and
// RGBA, odd sizes, tiles through exrmaketiled, channels of other names) that
// the module reads to what OpenEXR reads, within the last step's rounding;
// sizes against OpenEXR's at the same level; malformed blocks at every byte.
#include <tests/codec/oracle.h>
#include <src/codec/detail/exr_dwa.h>   // DWA's tables (the library's, DESIGN 571)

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
        return (scratch_path("sgcl_codec_exr_dwa_tests") / name).string();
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

    bool have(const char* tool) {
        return have_program(tool);
    }

    std::optional<vector<byte>> exrmetrics(const std::string& path, const std::string& out_name, const char* compression) {
        const std::string out = scratch(out_name);
        if (run_status("exrmetrics --convert -z " + std::string(compression) + " '" + path + "' -o '" + out + "'", convert_cap) != 0) {
            return std::nullopt;
        }
        return read_bytes(out);
    }

    // a photograph's light: smooth gradients, edges, a highlight past white,
    // a little noise; alpha of steps
    codec::image photo(uint32_t w, uint32_t h, pixel_format f, uint32_t seed) {
        codec::image im(w, h, pixel_format::rgba_f32);
        std::mt19937 rng(seed);
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                float v[4];
                const float fx = float(x) / float(w), fy = float(y) / float(h);
                v[0] = 0.18f + 0.5f * fx * fx + (x > w / 2 ? 0.2f : 0.0f);
                v[1] = 0.1f + 0.6f * fy + 0.05f * std::sin(float(x) * 0.3f);
                v[2] = 0.05f + 0.3f * (1.0f - fx) * fy + float(rng() % 100) / 5000.0f;
                v[3] = float((x / 9 + y / 5) % 4) / 3.0f;
                if (x == w / 3 && y == h / 3) {
                    v[0] = v[1] = v[2] = 40.0f;
                }
                std::memcpy(im.pixels().data() + (size_t(y) * w + x) * 16, v, 16);
            }
        }
        return im.convert(f);
    }

    float sample(const codec::image& im, size_t i, unsigned k) {
        const unsigned n = codec::detail::channels(im.format());
        if (codec::detail::half(im.format())) {
            uint16_t v;
            std::memcpy(&v, im.pixels().data() + 2 * (i * n + k), 2);
            return codec::detail::half_to_float(v);
        }
        float v;
        std::memcpy(&v, im.pixels().data() + 4 * (i * n + k), 4);
        return v;
    }

    // the perceptual value of a light (the curve DWA codes in)
    float perceptual(float x) {
        const float a = std::fabs(x), s = x < 0 ? -1.0f : 1.0f;
        return s * (a <= 1.0f ? std::pow(a, 1.0f / 2.2f) : 1.0f + std::log(a) / 2.2f);
    }

    // the root mean square of the color's error in the perceptual space,
    // and whether alpha (when both have it) is exact
    double perceptual_rms(const codec::image& a, const codec::image& b, bool& alpha_exact) {
        double sum = 0;
        size_t n = 0;
        alpha_exact = true;
        const size_t pixels = size_t(a.width()) * a.height();
        for (size_t i = 0; i < pixels; ++i) {
            for (unsigned k = 0; k < 3; ++k) {
                const double d = perceptual(sample(a, i, k)) - perceptual(sample(b, i, k));
                sum += d * d;
                ++n;
            }
            if (codec::detail::alpha(a.format()) && codec::detail::alpha(b.format())) {
                alpha_exact = alpha_exact && sample(a, i, 3) == sample(b, i, 3);
            }
        }
        return std::sqrt(sum / double(n));
    }

    // two decodings of one DWA file alike: the same halves but for the
    // rounding of the last step (a half of the perceptual value one step
    // off becomes two or three steps of the light); few of them
    void expect_alike(const codec::image& a, const codec::image& b, const std::string& what) {
        ASSERT_EQ(a.format(), b.format()) << what;
        ASSERT_EQ(a.width(), b.width()) << what;
        ASSERT_EQ(a.height(), b.height()) << what;
        const unsigned n = codec::detail::channels(a.format());
        const size_t count = size_t(a.width()) * a.height() * n;
        size_t differ = 0;
        for (size_t i = 0; i < count; ++i) {
            const float x = sample(a, i / n, unsigned(i % n)), y = sample(b, i / n, unsigned(i % n));
            if (x == y) {
                continue;
            }
            ++differ;
            ASSERT_NEAR(perceptual(x), perceptual(y), 2e-3f) << what << " at " << i << ": " << x << " " << y;
        }
        EXPECT_LE(differ, count / 50 + 1) << what;
    }

    constexpr comp Dwa[] = {comp::dwaa, comp::dwab};
    const char* name_of(comp c) {
        return c == comp::dwaa ? "dwaa" : "dwab";
    }
}

TEST(CodecExrDwaPieces, PerceptualCurveTables) {
    using namespace codec::detail;
    using namespace codec::detail::openexr;
    const DwaTables& t = dwa_tables();
    // every finite half: there and back within a step or two of the half
    // (the curve is steep at 0, flat above 1)
    for (uint32_t i = 0; i < 0x7c00; i += 7) {
        for (uint32_t sign : {0u, 0x8000u}) {
            const uint16_t h = uint16_t(i | sign);
            const float x = half_to_float(h);
            const float p = half_to_float(t.to_nonlinear[h]);
            ASSERT_NEAR(p, perceptual(x), std::max(1e-3f * std::fabs(p), 1e-6f)) << i;
            const float back = half_to_float(t.to_linear[t.to_nonlinear[h]]);
            ASSERT_NEAR(back, x, std::max(2e-2f * std::fabs(x), 1e-4f)) << i;
        }
    }
    // the known points: 0, 1, e^2.2 (perceptual 2), and infinities and NaNs to 0
    EXPECT_EQ(t.to_nonlinear[0], 0);
    EXPECT_EQ(t.to_nonlinear[0x3c00], 0x3c00);
    EXPECT_EQ(t.to_linear[0x3c00], 0x3c00);
    EXPECT_NEAR(half_to_float(t.to_linear[float_to_half(2.0f)]), std::exp(2.2f), 0.01f);
    EXPECT_EQ(t.to_linear[0x7c00], 0);
    EXPECT_EQ(t.to_nonlinear[0x7e00], 0);
    EXPECT_EQ(t.to_nonlinear[0xfc00], 0);
    // OpenEXR's DC of a flat block of 4.0 in R, G and B (read off a file
    // exrmetrics wrote): 8 × (1 + ln 4 / 2.2), as a half 0x4a85
    const float p4 = half_to_float(t.to_nonlinear[float_to_half(4.0f)]);
    EXPECT_EQ(float_to_half(8.0f * p4), 0x4a85);
}

TEST(CodecExrDwaPieces, DctBothWaysAndColor) {
    using namespace codec::detail::openexr;
    const auto& t = dwa_tables();
    std::mt19937 rng(3);
    for (int round = 0; round < 200; ++round) {
        float b[64], orig[64];
        for (int i = 0; i < 64; ++i) {
            orig[i] = b[i] = float(int(rng() % 2001) - 1000) / 400.0f;
        }
        dwa_fdct(b, t.basis, t.basis_t);
        // orthonormal: the DC is the sum over 8, the energy kept
        float sum = 0, e0 = 0, e1 = 0;
        for (int i = 0; i < 64; ++i) {
            sum += orig[i];
            e0 += orig[i] * orig[i];
            e1 += b[i] * b[i];
        }
        ASSERT_NEAR(b[0], sum / 8.0f, 1e-3f);
        ASSERT_NEAR(e0, e1, 1e-3f * e0);
        dwa_idct(b, t.basis);
        for (int i = 0; i < 64; ++i) {
            ASSERT_NEAR(b[i], orig[i], 1e-4f) << i;
        }
    }
    // the vector road (NEON) and the plain one alike, sparse blocks and full
    for (int round = 0; round < 2000; ++round) {
        float a[64] = {}, p[64];
        const int fill = round % 4;   // DC alone, the first row, a few, all
        for (int i = 0; i < 64; ++i) {
            if (i == 0 || (fill == 1 && i < 8) || (fill == 2 && rng() % 8 == 0) || fill == 3) {
                a[i] = float(int(rng() % 2001) - 1000) / 100.0f;
            }
        }
        std::memcpy(p, a, sizeof a);
        dwa_idct(a, t.basis);
        dwa_idct_portable(p, t.basis);
        for (int i = 0; i < 64; ++i) {
            ASSERT_NEAR(a[i], p[i], 1e-4f * (1.0f + std::fabs(p[i]))) << round << " " << i;
        }
    }
    // a DC alone is a flat block of DC / 8, as the decoder's shortcut makes it
    float flat[64] = {};
    flat[0] = 13.0390625f;
    dwa_idct(flat, t.basis);
    for (float v : flat) {
        ASSERT_NEAR(v, 13.0390625f / 8.0f, 1e-6f);
    }
    // Y'CbCr there and back (the constants have four digits)
    for (int round = 0; round < 1000; ++round) {
        float r = float(rng() % 1000) / 300.0f, g = float(rng() % 1000) / 300.0f, b = float(rng() % 1000) / 300.0f;
        float y = r, cb = g, cr = b;
        dwa_csc_forward(y, cb, cr);
        if (r == g && g == b) {
            EXPECT_NEAR(cb, 0.0f, 1e-6f);
            EXPECT_NEAR(cr, 0.0f, 1e-6f);
        }
        dwa_csc_inverse(y, cb, cr);
        ASSERT_NEAR(y, r, 2e-3f);
        ASSERT_NEAR(cb, g, 2e-3f);
        ASSERT_NEAR(cr, b, 2e-3f);
    }
}

TEST(CodecExrDwaPieces, QuantiserAndRuns) {
    using namespace codec::detail;
    using namespace codec::detail::openexr;
    std::mt19937 rng(5);
    for (int round = 0; round < 100000; ++round) {
        const float v = std::ldexp(float(int(rng() % 20001) - 10000) / 10000.0f, int(rng() % 20) - 10);
        const float tol = std::ldexp(float(rng() % 1000) / 1000.0f, int(rng() % 16) - 12);
        const uint16_t q = dwa_quantize(v, tol);
        const float back = half_to_float(q);
        // within the tolerance, or v's own half where the tolerance is below its rounding
        if (std::fabs(back - v) > tol) {
            ASSERT_EQ(q, float_to_half(v)) << v << " " << tol;
        }
        // no more low bits set than v's half
        if (q) {
            ASSERT_GE(std::countr_zero(uint32_t(q) | 0x10000u), std::countr_zero(uint32_t(float_to_half(v)) | 0x10000u)) << v << " " << tol;
        }
    }
    EXPECT_EQ(dwa_quantize(0.001f, 0.01f), 0);
    EXPECT_EQ(dwa_quantize(std::nanf(""), 0.01f), 0);
    EXPECT_EQ(dwa_quantize(1.0009765625f, 0.0f), float_to_half(1.0009765625f));
    EXPECT_EQ(dwa_quantize(1.0009765625f, 0.01f), 0x3c00);
    // the runs: a value, a zero alone, a run, the end of the block
    uint16_t q[64] = {};
    q[0] = 0x4000;
    q[1] = 0x3c00;
    q[3] = 0xbc00;
    q[10] = 0x3800;
    std::vector<uint16_t> ac;
    dwa_rle_ac(q, ac);
    EXPECT_EQ(ac, (std::vector<uint16_t>{0x3c00, 0, 0xbc00, 0xff00 | 6, 0x3800, 0xff00}));
    uint16_t full[64];
    for (int i = 0; i < 64; ++i) {
        full[i] = uint16_t(0x3c00 + i);
    }
    ac.clear();
    dwa_rle_ac(full, ac);
    EXPECT_EQ(ac.size(), 63u);
    uint16_t zeros[64] = {};
    ac.clear();
    dwa_rle_ac(zeros, ac);
    EXPECT_EQ(ac, std::vector<uint16_t>{0xff00});
}

TEST(CodecExrDwa, RoundTrips) {
    for (bool tiled : {false, true}) {
        for (pixel_format f : {pixel_format::rgb_f16, pixel_format::rgba_f16, pixel_format::rgb_f32, pixel_format::rgba_f32}) {
            const codec::image im = photo(77, 300, f, uint32_t(f) + 10 * tiled);
            for (comp c : Dwa) {
                const std::string what = std::string(name_of(c)) + (tiled ? " tiled " : " ") + std::to_string(int(f));
                auto file = codec::exr::encode(im, {.compression = c, .tiled = tiled, .tile_size = 40});
                ASSERT_TRUE(file) << what;
                auto back = codec::exr::decode(*file);
                ASSERT_TRUE(back) << what << " " << back.error().message().c_str();
                ASSERT_EQ(back->format(), f) << what;
                bool alpha_exact;
                const double rms = perceptual_rms(im, *back, alpha_exact);
                EXPECT_LT(rms, 0.01) << what;
                EXPECT_TRUE(alpha_exact) << what;
                // smaller than the lossless ZIP
                EXPECT_LT(file->size(), codec::exr::encode(im, {.compression = comp::zip, .tiled = tiled, .tile_size = 40})->size()) << what;
                // what is read writes back close to itself
                auto again = codec::exr::decode(*codec::exr::encode(*back, {.compression = c, .tiled = tiled, .tile_size = 40}));
                ASSERT_TRUE(again);
                EXPECT_LT(perceptual_rms(*back, *again, alpha_exact), 0.01) << what;
            }
        }
    }
}

TEST(CodecExrDwa, LevelsAndEdges) {
    const codec::image im = photo(64, 64, pixel_format::rgb_f16, 7);
    size_t last = 0;
    double last_rms = -1;
    for (float level : {0.0f, 10.0f, 45.0f, 200.0f, 1000.0f}) {
        auto file = codec::exr::encode(im, {.compression = comp::dwaa, .dwa_level = level});
        ASSERT_TRUE(file) << level;
        bool alpha_exact;
        const double rms = perceptual_rms(im, codec::exr::decode(*file).value(), alpha_exact);
        if (level == 0.0f) {
            EXPECT_LT(rms, 2e-3);   // the halves' rounding of the coefficients only
        } else {
            EXPECT_LE(file->size(), last) << level;   // coarser, not larger
            EXPECT_GE(rms, last_rms) << level;
        }
        last = file->size();
        last_rms = rms;
    }
    // sizes of one pixel, a line, a column, of no whole 8 × 8 block
    for (auto [w, h] : {std::pair{1u, 1u}, std::pair{1u, 70u}, std::pair{70u, 1u}, std::pair{9u, 9u}, std::pair{17u, 33u}}) {
        const codec::image small = photo(w, h, pixel_format::rgba_f32, w * 100 + h);
        for (comp c : Dwa) {
            auto back = codec::exr::decode(codec::exr::encode(small, {.compression = c}).value());
            ASSERT_TRUE(back) << w << "x" << h;
            bool alpha_exact;
            EXPECT_LT(perceptual_rms(small, *back, alpha_exact), 0.02) << w << "x" << h;
            EXPECT_TRUE(alpha_exact);
        }
    }
    // flat pictures: DC alone, every value of a gray
    for (float v : {0.0f, 0.18f, 1.0f, 4.0f, 1000.0f, -0.5f}) {
        codec::image flat(24, 40, pixel_format::rgb_f32);
        for (size_t i = 0; i < size_t(24) * 40 * 3; ++i) {
            std::memcpy(flat.pixels().data() + 4 * i, &v, 4);
        }
        auto back = codec::exr::decode(codec::exr::encode(flat, {.compression = comp::dwab}).value()).value();
        for (size_t i = 0; i < size_t(24) * 40 * 3; ++i) {
            ASSERT_NEAR(perceptual(sample(back, i / 3, unsigned(i % 3))), perceptual(v), 5e-3f) << v;
        }
    }
    // the options' contract
    for (float bad : {-1.0f, std::nanf(""), INFINITY}) {
        EXPECT_EQ(codec::exr::encode(im, {.compression = comp::dwaa, .dwa_level = bad}).error().code(), codec::errc::invalid_argument);
    }
    // integers go as their light, as for the other compressions
    codec::image eight(20, 12, pixel_format::rgba8);
    std::mt19937 rng(9);
    for (byte& b : eight.pixels()) {
        b = byte(rng());
    }
    auto back = codec::exr::decode(codec::exr::encode(eight, {.compression = comp::dwaa}).value());
    ASSERT_TRUE(back);
    EXPECT_EQ(back->format(), pixel_format::rgba_f16);
}

TEST(CodecExrDwa, OpenExrReadsOursAsWeDo) {
    if (!have("exrmetrics")) {
        GTEST_SKIP() << "no exrmetrics (OpenEXR's tools)";
    }
    for (bool tiled : {false, true}) {
        for (pixel_format f : {pixel_format::rgba_f16, pixel_format::rgb_f32, pixel_format::rgb_f16}) {
            const codec::image im = photo(101, 297, f, 11 + uint32_t(f));
            for (comp c : Dwa) {
                const std::string name = std::string("ours_") + name_of(c) + (tiled ? "_t" : "_s") + std::to_string(int(f));
                const vector<byte> file = codec::exr::encode(im, {.compression = c, .tiled = tiled, .tile_size = 48}).value();
                const std::string path = save_bytes(name + ".exr", file);
                auto plain = exrmetrics(path, name + "_plain.exr", "none");
                ASSERT_TRUE(plain) << "OpenEXR refuses " << name;
                auto theirs = codec::exr::decode(*plain);
                ASSERT_TRUE(theirs) << name;
                auto ours = codec::exr::decode(file);
                ASSERT_TRUE(ours);
                expect_alike(*theirs, *ours, name);
            }
        }
    }
}

TEST(CodecExrDwa, WeReadOpenExrsFiles) {
    if (!have("exrmetrics")) {
        GTEST_SKIP() << "no exrmetrics (OpenEXR's tools)";
    }
    for (pixel_format f : {pixel_format::rgba_f16, pixel_format::rgb_f32, pixel_format::rgba_f32, pixel_format::rgb_f16}) {
        const codec::image im = photo(130, 301, f, 21 + uint32_t(f));
        const std::string src = save_bytes("src_" + std::to_string(int(f)) + ".exr", codec::exr::encode(im, {.compression = comp::none}).value());
        for (const char* c : {"dwaa", "dwab"}) {
            for (const char* level : {"", " -l 5", " -l 300"}) {
                const std::string name = "theirs_" + std::string(c) + std::to_string(int(f)) + (*level ? std::string("_l") + (level + 4) : "");
                const std::string out = scratch(name + ".exr");
                ASSERT_EQ(run_status("exrmetrics --convert -z " + std::string(c) + level + " '" + src + "' -o '" + out + "'", convert_cap), 0);
                auto file = read_bytes(out);
                ASSERT_TRUE(file);
                auto ours = codec::exr::decode(*file);
                ASSERT_TRUE(ours) << name << " " << ours.error().message().c_str();
                auto plain = exrmetrics(out, name + "_plain.exr", "none");
                ASSERT_TRUE(plain);
                expect_alike(codec::exr::decode(*plain).value(), *ours, name);
                bool alpha_exact;
                if (!*level) {
                    EXPECT_LT(perceptual_rms(im, *ours, alpha_exact), 0.01) << name;
                    EXPECT_TRUE(alpha_exact) << name;
                    // ours at the same level no more than a third larger
                    const size_t mine = codec::exr::encode(im, {.compression = std::string(c) == "dwaa" ? comp::dwaa : comp::dwab})->size();
                    EXPECT_LT(double(mine), 1.34 * double(file->size())) << name << ": " << mine << " against " << file->size();
                }
            }
        }
    }
}

TEST(CodecExrDwa, TilesAndChannelsOfOpenExr) {
    if (!have("exrmetrics") || !have("exrmaketiled")) {
        GTEST_SKIP() << "no exrmetrics or exrmaketiled (OpenEXR's tools)";
    }
    const codec::image im = photo(150, 90, pixel_format::rgba_f16, 31);
    const vector<byte> none = codec::exr::encode(im, {.compression = comp::none}).value();
    const std::string src = save_bytes("tiles_src.exr", none);
    for (const char* c : {"dwaa", "dwab"}) {
        const std::string out = scratch(std::string("tiled_") + c + ".exr");
        ASSERT_EQ(run_status("exrmaketiled -o -t 32 48 -z " + std::string(c) + " '" + src + "' '" + out + "'", convert_cap), 0);
        auto file = read_bytes(out);
        ASSERT_TRUE(file);
        auto ours = codec::exr::decode(*file);
        ASSERT_TRUE(ours) << c << " " << ours.error().message().c_str();
        auto plain = exrmetrics(out, std::string("tiled_") + c + "_plain.exr", "none");
        ASSERT_TRUE(plain);
        expect_alike(codec::exr::decode(*plain).value(), *ours, std::string("tiled ") + c);
    }
    // the channels renamed (lengths kept): B G R A to U V Y A — Y a lone DCT
    // channel, U and V kept whole, A run-length; and to Z.B Z.G Z.R... is
    // not possible at one byte, so a layer's set comes from l.B l.G l.R of a
    // three-channel file renamed in place (two bytes each)
    auto rename = [](vector<byte> f, const std::string& from, const std::string& to) {
        std::string s(reinterpret_cast<const char*>(f.data()), f.size());
        const size_t at = s.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        std::memcpy(f.data() + at, to.data(), to.size());
        return f;
    };
    vector<byte> uvy = rename(rename(rename(none, std::string("B\0\1", 3), std::string("U\0\1", 3)), std::string("G\0\1", 3), std::string("V\0\1", 3)),
                              std::string("R\0\1", 3), std::string("Y\0\1", 3));
    const std::string uvy_path = save_bytes("uvy.exr", uvy);
    for (const char* c : {"dwaa", "dwab"}) {
        auto file = exrmetrics(uvy_path, std::string("uvy_") + c + ".exr", c);
        ASSERT_TRUE(file);
        auto ours = codec::exr::decode(*file);
        ASSERT_TRUE(ours) << c << " " << ours.error().message().c_str();
        auto plain = exrmetrics(scratch(std::string("uvy_") + c + ".exr"), std::string("uvy_") + c + "_plain.exr", "none");
        ASSERT_TRUE(plain);
        expect_alike(codec::exr::decode(*plain).value(), *ours, std::string("uvy ") + c);
    }
}

TEST(CodecExrDwa, MalformedAtEveryByte) {
    for (comp c : Dwa) {
        for (bool tiled : {false, true}) {
            const codec::image im = photo(20, 70, pixel_format::rgba_f16, 91);
            const vector<byte> file = codec::exr::encode(im, {.compression = c, .tiled = tiled, .tile_size = 16}).value();
            for (size_t n = 0; n < file.size(); n += 1 + n / 64) {
                vector<byte> cut(file.begin(), file.begin() + ptrdiff_t(n));
                ASSERT_FALSE(codec::exr::decode(cut)) << name_of(c) << " " << n;
            }
            std::mt19937 rng{uint32_t(c) + tiled};
            for (size_t i = 0; i < file.size(); i += 1 + i / 256) {
                for (int k = 0; k < 3; ++k) {
                    vector<byte> bad = file;
                    bad[i] = byte(uint8_t(bad[i]) ^ uint8_t(1 + rng() % 255));
                    auto r = codec::exr::decode(bad);
                    (void)r;
                }
            }
        }
    }
    // a block of version 1 (before OpenEXR 2.2): unsupported; of version 3: corrupt
    const codec::image im = photo(64, 64, pixel_format::rgb_f16, 92);
    const vector<byte> file = codec::exr::encode(im, {.compression = comp::dwaa}).value();
    std::string s(reinterpret_cast<const char*>(file.data()), file.size());
    // the first chunk: its offset is the table's first entry, after the header's null
    const size_t table = s.find(std::string("scanlineimage\0", 14)) + 14;
    uint64_t chunk;
    std::memcpy(&chunk, file.data() + table, 8);
    const size_t version_at = size_t(chunk) + 8;
    ASSERT_EQ(uint8_t(file[version_at]), 2);
    vector<byte> v1 = file, v3 = file;
    v1[version_at] = byte(1);
    v3[version_at] = byte(3);
    EXPECT_EQ(codec::exr::decode(v1).error().code(), codec::errc::unsupported);
    EXPECT_EQ(codec::exr::decode(v3).error().code(), codec::errc::corrupt);
}
