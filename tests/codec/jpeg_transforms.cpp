//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: the JPEG kernels against their specifications, in floating point
// (clean-room rewrite 2026-10-14). The decoder and encoder tests hold the
// integer forms to libjpeg-turbo bit for bit; these hold them to what the
// standards define, so that the expected values come from the formulas:
//   the IDCT and FDCT of ITU-T T.81 A.3.3 (the accuracy of IEEE 1180: one
//   level at most for blocks of real files);
//   the sample's level shift and range (T.81 A.3.1) and the wrap the
//   decoder applies past it (the contract of jpeg_idct.h);
//   YCbCr <-> RGB of JFIF 1.02 (T.871): half a level and the 16-bit
//   weights' error at most;
//   the triangle filter of the upsampling: 3/4 and 1/4 per direction, half
//   a level at most, flat stays flat.
#include <gtest/gtest.h>

#include <src/codec/detail/jpeg_color.h>
#include <src/codec/detail/jpeg_fdct.h>
#include <src/codec/detail/jpeg_idct.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>
#include <vector>

using namespace sgcl::codec::detail;

namespace {
    const double Pi = std::acos(-1.0);

    double basis(int k, int x) {
        return std::cos((2 * x + 1) * k * Pi / 16) * (k == 0 ? std::sqrt(0.5) : 1.0);
    }

    // T.81 A.3.3 IDCT of dequantized coefficients, + 128 (A.3.1)
    void idct_definition(const double* s, double* out) {
        for (int y = 0; y < 8; ++y) {
            for (int x = 0; x < 8; ++x) {
                double sum = 0;
                for (int v = 0; v < 8; ++v) {
                    for (int u = 0; u < 8; ++u) {
                        sum += s[8 * v + u] * basis(u, x) * basis(v, y);
                    }
                }
                out[8 * y + x] = sum / 4 + 128;
            }
        }
    }
}

// Every coefficient alone at several amplitudes, then random blocks of the
// magnitudes of real files: each pixel within one level of the definition
// (rounded and clamped), on the plain road and through idct_islow
TEST(CodecJpegTransforms, IdctAgainstTheDefinition) {
    auto check = [](const int16_t* coef, const uint16_t* quant) {
        double s[64], want[64];
        for (int i = 0; i < 64; ++i) {
            s[i] = double(coef[i]) * quant[i];
        }
        idct_definition(s, want);
        uint8_t plain[64], any[64];
        idct_islow_plain(coef, quant, plain, 8);
        idct_islow(coef, quant, any, 8);
        for (int i = 0; i < 64; ++i) {
            const double w = std::min(255.0, std::max(0.0, std::round(want[i])));
            if (std::fabs(plain[i] - w) > 1 || std::fabs(any[i] - w) > 1) {
                return false;
            }
        }
        return true;
    };
    uint16_t ones[64];
    for (auto& q : ones) {
        q = 1;
    }
    for (int k = 0; k < 64; ++k) {
        for (int amplitude : {1, -1, 7, -7, 100, -100, 500, -500, 1023, -1024}) {
            int16_t coef[64] = {};
            coef[k] = int16_t(amplitude);
            ASSERT_TRUE(check(coef, ones)) << k << " " << amplitude;
        }
    }
    std::mt19937_64 rng(71);
    for (int round = 0; round < 20000; ++round) {
        int16_t coef[64];
        uint16_t quant[64];
        for (int i = 0; i < 64; ++i) {
            quant[i] = uint16_t(1 + rng() % 16);
            coef[i] = i == 0 ? int16_t(int(rng() % 129) - 64) : rng() % 4 == 0 ? int16_t(int(rng() % 21) - 10) : int16_t(0);
        }
        ASSERT_TRUE(check(coef, quant)) << round;
    }
}

// T.81 A.3.3 FDCT, 8 times (the encoder's scale): within two units of the
// definition, the DC exact (the sum of the samples less 128 each). The
// bound: the final rounding (1/2), the first pass's rounding (1/2 of a unit
// of 4 times its result) carried through the second pass's weights (at most
// √2·Σ|cos| = 7.25 over eight inputs, /4: 0.91), and the 13-bit constants'
// error (2^-14 per weight on inputs below 2^15: under 0.5)
TEST(CodecJpegTransforms, FdctAgainstTheDefinition) {
    const double FdctSlack = 2.0;
    std::mt19937_64 rng(72);
    for (int round = 0; round < 5000; ++round) {
        uint8_t in[64];
        const int kind = round % 4;
        for (auto& v : in) {
            v = kind == 0 ? uint8_t(rng() & 1 ? 255 : 0) : kind == 1 ? uint8_t(100 + rng() % 20) : uint8_t(rng());
        }
        int32_t plain[64], any[64];
        fdct_islow_plain(in, 8, plain);
        fdct_islow(in, 8, any);
        ASSERT_EQ(std::memcmp(plain, any, sizeof plain), 0) << round;
        int sum = 0;
        for (uint8_t v : in) {
            sum += v - 128;
        }
        ASSERT_EQ(plain[0], sum) << round;
        for (int v = 0; v < 8; ++v) {
            for (int u = 0; u < 8; ++u) {
                double s = 0;
                for (int y = 0; y < 8; ++y) {
                    for (int x = 0; x < 8; ++x) {
                        s += (in[8 * y + x] - 128.0) * basis(u, x) * basis(v, y);
                    }
                }
                ASSERT_LE(std::fabs(plain[8 * v + u] - 8 * s / 4), FdctSlack) << round << " " << u << " " << v;
                ASSERT_LE(std::abs(plain[8 * v + u]), 8192) << round;
            }
        }
    }
}

// A block of its DC alone: every pixel (dc·q)/8 + 128 rounded, clamped to
// 0..255 within [-512, 511] and wrapped modulo 1024 outside it; q = 8 makes
// the value the DC itself
TEST(CodecJpegTransforms, TheSampleRangeAndItsWrap) {
    const struct {
        int value, pixel;
    } cases[] = {
        {0, 128},   {-128, 0},  {-129, 0},  {127, 255}, {128, 255}, {511, 255},  {-512, 0},  {512, 0},
        {639, 0},   {640, 0},   {895, 0},   {896, 0},   {897, 1},   {1023, 127}, {1024, 128}, {-513, 255},
        {-640, 255}, {-641, 255}, {-1024, 128}, {-897, 255}, {-896, 255}, {-895, 255}, {2047, 127}, {-2048, 128},
    };
    for (const auto& c : cases) {
        int16_t coef[64] = {};
        uint16_t quant[64];
        for (auto& q : quant) {
            q = 8;
        }
        coef[0] = int16_t(c.value);
        uint8_t full[64];
        idct_islow_plain(coef, quant, full, 8);
        EXPECT_EQ(int(idct_dc_only(int16_t(c.value), 8)), c.pixel) << c.value;
        for (uint8_t p : full) {
            ASSERT_EQ(int(p), c.pixel) << c.value;
        }
    }
    // the rounding of (dc·q)/8: a half goes up
    EXPECT_EQ(int(idct_dc_only(1, 4)), 129);    // 0.5
    EXPECT_EQ(int(idct_dc_only(-1, 4)), 128);   // -0.5
    EXPECT_EQ(int(idct_dc_only(3, 1)), 128);    // 0.375
    EXPECT_EQ(int(idct_dc_only(-5, 1)), 127);   // -0.625
}

// YCbCr to RGB through the tables as the decoder combines them: every
// table term within half a level of the JFIF formula (plus the 16-bit
// weight's error, at most 128·2^-17), green's sum rounded once
TEST(CodecJpegTransforms, YccTablesAgainstJfif) {
    const YccTables& t = ycc_tables();
    const double slack = 0.5 + 128.0 / 131072 + 1e-9;
    for (int c = 0; c < 256; ++c) {
        EXPECT_LE(std::fabs(t.cr_r[size_t(c)] - 1.402 * (c - 128)), slack) << c;
        EXPECT_LE(std::fabs(t.cb_b[size_t(c)] - 1.772 * (c - 128)), slack) << c;
    }
    for (int cb = 0; cb < 256; ++cb) {
        for (int cr = 0; cr < 256; ++cr) {
            const int green = (t.cb_g[size_t(cb)] + t.cr_g[size_t(cr)]) >> 16;
            ASSERT_LE(std::fabs(green - (-0.34414 * (cb - 128) - 0.71414 * (cr - 128))), 0.5 + 256.0 / 131072 + 1e-9) << cb << " " << cr;
        }
    }
    // the neutral axis: Cb = Cr = 128 adds nothing
    EXPECT_EQ(t.cr_r[128], 0);
    EXPECT_EQ(t.cb_b[128], 0);
    EXPECT_EQ((t.cb_g[128] + t.cr_g[128]) >> 16, 0);
    // and the converter over a row: R = Y + cr_r[Cr] clamped, and so on
    uint8_t y[3] = {0, 128, 255}, cb[3] = {255, 128, 0}, cr[3] = {0, 128, 255}, rgb[9];
    ycc_to_rgb_plain(y, cb, cr, rgb, 3);
    // the formula: (0 − 179.5, 0 + 47.7, 0 + 225.0), gray, (255 + 178.1, 208.4, 28.2), clamped and rounded
    const uint8_t want[9] = {0, 48, 225, 128, 128, 128, 255, 208, 28};
    for (int i = 0; i < 9; ++i) {
        EXPECT_EQ(rgb[i], want[i]) << i;
    }
}

// RGB to YCbCr: every colour within half a level of JFIF 1.02's formula
// with the five-place weights, plus the 16-bit weights' error (each under
// 2^-17, three of them on 255: 0.003), and within 0.52 of its four-place
// text;
// gray exactly (v, 128, 128); nothing written for no pixels
TEST(CodecJpegTransforms, RgbToYccAgainstJfif) {
    std::vector<uint8_t> rgb(3 * 256), y(256), cb(256), cr(256);
    for (int g = 0; g < 256; ++g) {
        for (int b = 0; b < 256; ++b) {
            for (int r = 0; r < 256; ++r) {
                rgb[size_t(3 * r)] = uint8_t(r);
                rgb[size_t(3 * r + 1)] = uint8_t(g);
                rgb[size_t(3 * r + 2)] = uint8_t(b);
            }
            rgb_to_ycc_plain(rgb.data(), y.data(), cb.data(), cr.data(), 256);
            for (int r = 0; r < 256; ++r) {
                const double Y = 0.299 * r + 0.587 * g + 0.114 * b;
                const double Cb = -0.16874 * r - 0.33126 * g + 0.5 * b + 128;
                const double Cr = 0.5 * r - 0.41869 * g - 0.08131 * b + 128;
                ASSERT_LE(std::fabs(y[size_t(r)] - Y), 0.503) << r << " " << g << " " << b;
                ASSERT_LE(std::fabs(cb[size_t(r)] - Cb), 0.503) << r << " " << g << " " << b;
                ASSERT_LE(std::fabs(cr[size_t(r)] - Cr), 0.503) << r << " " << g << " " << b;
                ASSERT_LE(std::fabs(cb[size_t(r)] - (-0.1687 * r - 0.3313 * g + 0.5 * b + 128)), 0.52) << r << " " << g << " " << b;
            }
        }
    }
    for (int v = 0; v < 256; ++v) {
        const uint8_t gray[3] = {uint8_t(v), uint8_t(v), uint8_t(v)};
        uint8_t a, b, c;
        rgb_to_ycc(gray, &a, &b, &c, 1);
        EXPECT_EQ(a, v);
        EXPECT_EQ(b, 128);
        EXPECT_EQ(c, 128);
    }
    // the largest chroma sums, exactly 255.5 before the rounding: 255
    const uint8_t blue[3] = {0, 0, 255}, red[3] = {255, 0, 0};
    uint8_t a, b, c;
    rgb_to_ycc(blue, &a, &b, &c, 1);
    EXPECT_EQ(b, 255);
    rgb_to_ycc(red, &a, &b, &c, 1);
    EXPECT_EQ(c, 255);
    uint8_t untouched[4] = {1, 2, 3, 4};
    rgb_to_ycc(rgb.data(), untouched, untouched + 1, untouched + 2, 0);
    EXPECT_EQ(untouched[0], 1);
    EXPECT_EQ(untouched[1], 2);
    EXPECT_EQ(untouched[2], 3);
}

// The upsampling's triangle filter: each output within half a level of
// 3/4·nearest + 1/4·next (across or down) or 9/16, 3/16, 3/16, 1/16 (both),
// the sample itself standing for its missing neighbour at the edges; a flat
// row stays flat; every width from 1, on the plain roads and the entries
TEST(CodecJpegTransforms, UpsamplingIsTheTriangleFilter) {
    std::mt19937_64 rng(73);
    for (size_t n = 1; n <= 40; ++n) {
        for (int round = 0; round < 200; ++round) {
            std::vector<uint8_t> row(n), near(n), a(2 * n), b(2 * n);
            const bool flat = round % 10 == 0;
            const uint8_t level = uint8_t(rng());
            for (size_t i = 0; i < n; ++i) {
                row[i] = flat ? level : uint8_t(rng());
                near[i] = flat ? level : uint8_t(rng());
            }
            auto at = [&](const std::vector<uint8_t>& v, long i) {
                return double(v[size_t(std::clamp(i, 0L, long(n) - 1))]);
            };
            upsample::h2_plain(row.data(), a.data(), n);
            if (n > 2) {
                upsample::h2(row.data(), b.data(), n);
                ASSERT_EQ(a, b) << n;
            }
            for (size_t i = 0; i < n; ++i) {
                const long k = long(i);
                ASSERT_LE(std::fabs(a[2 * i] - (0.75 * at(row, k) + 0.25 * at(row, k - 1))), 0.5) << n << " " << i;
                ASSERT_LE(std::fabs(a[2 * i + 1] - (0.75 * at(row, k) + 0.25 * at(row, k + 1))), 0.5) << n << " " << i;
                if (flat) {
                    ASSERT_TRUE(a[2 * i] == level && a[2 * i + 1] == level);
                }
            }
            for (bool lower : {false, true}) {
                std::vector<uint8_t> v(n);
                upsample::v2_plain(row.data(), near.data(), lower, v.data(), n);
                for (size_t i = 0; i < n; ++i) {
                    ASSERT_LE(std::fabs(v[i] - (0.75 * row[i] + 0.25 * near[i])), 0.5) << n << " " << i;
                }
            }
            upsample::h2v2_plain(row.data(), near.data(), a.data(), n);
            upsample::h2v2(row.data(), near.data(), b.data(), n);
            ASSERT_EQ(a, b) << n;
            for (size_t i = 0; i < n; ++i) {
                const long k = long(i);
                auto column = [&](long j) { return 0.75 * at(row, j) + 0.25 * at(near, j); };
                ASSERT_LE(std::fabs(a[2 * i] - (0.75 * column(k) + 0.25 * column(k - 1))), 0.5) << n << " " << i;
                ASSERT_LE(std::fabs(a[2 * i + 1] - (0.75 * column(k) + 0.25 * column(k + 1))), 0.5) << n << " " << i;
                if (flat) {
                    ASSERT_TRUE(a[2 * i] == level && a[2 * i + 1] == level);
                }
            }
        }
    }
}
