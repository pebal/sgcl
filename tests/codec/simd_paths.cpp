//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The codec's vector kernels (simd.h: NEON, SSE2) against their plain twins
// in one program, on random inputs over the whole range each takes: the
// same bytes, bit for bit. tests_codec_portable runs the files on the plain
// roads alone; this is where the two meet.
#include <gtest/gtest.h>

#include <src/codec/detail/bmp_codec.h>
#include <src/codec/detail/exr_codec.h>
#include <src/codec/detail/exr_codecs.h>
#include <src/codec/detail/exr_dwa.h>
#include <src/codec/detail/hdr_codec.h>
#include <src/codec/detail/jpeg_color.h>
#include <src/codec/detail/jpeg_fdct.h>
#include <src/codec/detail/jpeg_idct.h>
#include <src/codec/detail/jpeg_idct_scaled.h>
#include <src/codec/detail/orient.h>
#include <src/codec/detail/png_filter.h>
#include <src/codec/detail/vp8_decoder.h>
#include <src/codec/detail/vp8_encoder.h>
#include <src/codec/detail/vp8_yuv.h>
#include <src/codec/detail/vp8l_simd.h>
#include <sgcl/codec/detail/pixels.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <random>
#include <tuple>
#include <vector>

using namespace sgcl::codec::detail;

namespace {
    // A block of coefficients: `bound` their largest magnitude, `density`
    // the chance of a nonzero one after the DC
    void random_block(std::mt19937_64& rng, int16_t* coef, int bound, double density) {
        std::uniform_int_distribution<int> value(-bound, bound);
        std::bernoulli_distribution nonzero(density);
        for (int i = 0; i < 64; ++i) {
            coef[i] = int16_t(i == 0 || nonzero(rng) ? value(rng) : 0);
        }
    }

    void random_quant(std::mt19937_64& rng, uint16_t* quant, int bound) {
        std::uniform_int_distribution<int> value(1, bound);
        for (int i = 0; i < 64; ++i) {
            quant[i] = uint16_t(value(rng));
        }
    }
}

TEST(CodecSimd_Tests, IdctAgainstThePlainRoad) {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    std::mt19937_64 rng(41);
    // (coefficient bound, quantizer bound, density): the blocks of real
    // files, then larger and larger ones, up to every 16-bit coefficient
    // with 16-bit quantizers, where most leave the vector road
    const struct {
        int coef, quant;
        double density;
        int rounds;
    } sets[] = {
        {64, 64, 0.2, 20000},     {256, 16, 0.5, 20000},  {1023, 8, 0.3, 20000}, {2047, 1, 1.0, 20000},
        {1023, 255, 0.1, 20000},  {4000, 8, 0.8, 20000},  {32767, 1, 1.0, 20000}, {32767, 255, 0.5, 20000},
        {32767, 65535, 0.5, 20000}, {200, 30000, 0.3, 20000}, {0, 1, 0.0, 2000},
    };
    size_t vector_blocks = 0, all = 0;
    for (const auto& set : sets) {
        const size_t before = vector_blocks;
        for (int round = 0; round < set.rounds; ++round) {
            int16_t coef[64];
            uint16_t quant[64];
            random_block(rng, coef, set.coef, set.density);
            random_quant(rng, quant, set.quant);
            uint8_t a[8 * 11], b[8 * 11];
            std::memset(a, 0xAA, sizeof a);
            std::memset(b, 0xAA, sizeof b);
            idct_islow_plain(coef, quant, a, 11);
            const bool vector = idct_islow_vector(coef, quant, b, 11);
            ++all;
            if (!vector) {
                // nothing written: the plain road takes the block
                uint8_t untouched[8 * 11];
                std::memset(untouched, 0xAA, sizeof untouched);
                ASSERT_EQ(std::memcmp(b, untouched, sizeof b), 0);
                continue;
            }
            ++vector_blocks;
            ASSERT_EQ(std::memcmp(a, b, sizeof a), 0) << "coef bound " << set.coef << " quant bound " << set.quant << " round " << round;
        }
        std::printf("[ idct     ] coef %d quant %d density %.1f: %zu of %d on the vector road\n", set.coef, set.quant, set.density, vector_blocks - before, set.rounds);
    }
    // (random dense blocks of large coefficients leave 16 bits in the first
    // pass and go the plain way; the blocks of real files keep to 16 bits)
    EXPECT_GT(vector_blocks, 0u);
    std::printf("[ idct     ] %zu of %zu blocks on the vector road\n", vector_blocks, all);
    // the samples' wrapping past [-512, 511] on the vector road: DC terms
    // whose results pass 511 with 16-bit numbers throughout
    for (int dc = -32768; dc <= 32767; dc += 7) {
        int16_t coef[64] = {};
        uint16_t quant[64];
        for (auto& q : quant) {
            q = 1;
        }
        coef[0] = int16_t(dc);
        uint8_t a[64], b[64];
        idct_islow_plain(coef, quant, a, 8);
        if (idct_islow_vector(coef, quant, b, 8)) {
            ASSERT_EQ(std::memcmp(a, b, 64), 0) << dc;
        }
    }
#else
    GTEST_SKIP() << "the plain road only";
#endif
}

// fuzz-fix-a 3 (fuzz 2026-10-15, codec_simd): the NEON road's test of a
// value fitting 16 bits compared the saturated narrowing with the wrapped
// one, which agree on x = ±2^15 + k·2^16 outside the range (−98304 wraps to
// −32768 as it saturates): it took such blocks and made other pixels than
// the plain road. A first pass of −24576·4 = −98304 (a column of its DC
// alone, the fuzz input's block: the old road failed here); dequantized
// coefficients of −6·16384 = −98304 and 197·499 = 98303 = 32767 + 2^16
// (the old road took them as ∓2^15, whose first pass then left 16 bits and
// the block). The vector road either leaves the block (writing nothing) or
// makes the plain road's pixels
TEST(CodecSimd_Tests, IdctValuesThatWrapOntoTheSaturationBound) {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    struct Case {
        int at;
        int16_t coef;
        uint16_t quant;
    };
    const Case cases[] = {{0, -6, 16384}, {9, 197, 499}, {2, -1, 24576}};
    for (const auto& k : cases) {
        int16_t coef[64] = {};
        uint16_t quant[64];
        for (auto& q : quant) {
            q = 1;
        }
        coef[k.at] = k.coef;
        quant[k.at] = k.quant;
        uint8_t a[64], b[64];
        std::memset(b, 0xAA, sizeof b);
        idct_islow_plain(coef, quant, a, 8);
        if (idct_islow_vector(coef, quant, b, 8)) {
            EXPECT_EQ(std::memcmp(a, b, 64), 0) << "coefficient " << k.coef << " x quantizer " << k.quant << " at " << k.at;
        } else {
            uint8_t untouched[64];
            std::memset(untouched, 0xAA, sizeof untouched);
            EXPECT_EQ(std::memcmp(b, untouched, 64), 0);
        }
    }
#else
    GTEST_SKIP() << "the plain road only";
#endif
}

// YCbCr to RGB: every Y, Cb and Cr, the vector road's pixels the tables'
TEST(CodecSimd_Tests, ScaledIdctAgainstThePlainRoad) {
#if defined(SGCL_CODEC_NEON)
    // the reduced IDCTs of 2 and 4 (scaled decoding) in floats against the
    // integer road of 13-bit tables: a level apart at most, where a sum
    // falls near a half; 98% of the samples the same
    std::mt19937_64 rng(43);
    size_t samples = 0, apart = 0;
    // (the dequantized coefficients of 8-bit samples, within ±2^14; past
    // that the integer road's 13-bit tables are the coarser of the two)
    for (const auto& [cb, qb, density] : {std::tuple{64, 64, 0.2}, std::tuple{256, 16, 0.5}, std::tuple{1023, 8, 0.3}, std::tuple{2047, 1, 1.0}}) {
        for (int round = 0; round < 20000; ++round) {
            int16_t coef[64];
            uint16_t quant[64];
            random_block(rng, coef, cb, density);
            random_quant(rng, quant, qb);
            for (unsigned nw : {2u, 4u}) {
                for (unsigned nh : {2u, 4u}) {
                    uint8_t a[4 * 5] = {}, b[4 * 5] = {};
                    idct_scaled_plain(coef, quant, a, 5, nw, nh);
                    idct_scaled_neon(coef, quant, b, 5, nw, nh);
                    for (unsigned y = 0; y < nh; ++y) {
                        for (unsigned x = 0; x < nw; ++x) {
                            const int d = std::abs(int(a[y * 5 + x]) - int(b[y * 5 + x]));
                            ASSERT_LE(d, 1) << cb << " " << qb << " " << nw << "x" << nh;
                            apart += d != 0;
                            ++samples;
                        }
                    }
                }
            }
        }
    }
    EXPECT_LT(double(apart), 0.02 * double(samples));
    std::printf("[ scaled   ] %zu of %zu samples a level apart\n", apart, samples);
#else
    GTEST_SKIP() << "no vector road";
#endif
}

TEST(CodecSimd_Tests, YccToRgbAgainstThePlainRoad) {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    uint8_t y[256], cb[256], cr[256], a[3 * 256 + 4], b[3 * 256 + 4];
    for (int i = 0; i < 256; ++i) {
        y[i] = uint8_t(i);
    }
    for (int u = 0; u < 256; ++u) {
        for (int v = 0; v < 256; ++v) {
            std::memset(cb, u, sizeof cb);
            std::memset(cr, v, sizeof cr);
            ycc_to_rgb_plain(y, cb, cr, a, 256);
            const size_t done = ycc_to_rgb_vector(y, cb, cr, b, 256);
            ASSERT_GE(done, 240u);
            ASSERT_EQ(std::memcmp(a, b, 3 * done), 0) << u << " " << v;
        }
    }
    // every length, random samples, through the whole function
    std::mt19937_64 rng(42);
    for (size_t n = 0; n <= 70; ++n) {
        for (int round = 0; round < 50; ++round) {
            for (size_t i = 0; i < n; ++i) {
                y[i] = uint8_t(rng());
                cb[i] = uint8_t(rng());
                cr[i] = uint8_t(rng());
            }
            std::memset(a, 0x5A, sizeof a);
            std::memset(b, 0x5A, sizeof b);
            ycc_to_rgb_plain(y, cb, cr, a, n);
            ycc_to_rgb(y, cb, cr, b, n);
            ASSERT_EQ(std::memcmp(a, b, sizeof a), 0) << n;   // nothing written past 3n either
        }
    }
#else
    GTEST_SKIP() << "the plain road only";
#endif
}

// PNG's filters undone: every filter, every pixel size, random rows (and
// rows of extremes, where Paeth's ties fall), the vector road's rows the
// plain one's
TEST(CodecSimd_Tests, UnfilterAgainstThePlainRoad) {
    std::mt19937_64 rng(43);
    for (unsigned bpp : {1u, 2u, 3u, 4u, 6u, 8u}) {
        for (uint8_t type = 0; type <= 4; ++type) {
            for (size_t pixels : {size_t(1), size_t(2), size_t(3), size_t(7), size_t(64), size_t(333)}) {
                const size_t n = pixels * bpp;
                for (int round = 0; round < 40; ++round) {
                    std::vector<uint8_t> raw(n), prior(n), a(n + 8, 0x5A), b(n + 8, 0x5A);
                    for (size_t i = 0; i < n; ++i) {
                        // a third of the rounds from {0, 1, 127, 128, 254, 255}: ties and edges
                        static const uint8_t edges[] = {0, 1, 127, 128, 254, 255};
                        raw[i] = round % 3 == 0 ? edges[rng() % 6] : uint8_t(rng());
                        prior[i] = round % 3 == 0 ? edges[rng() % 6] : uint8_t(rng());
                    }
                    unfilter_plain(type, raw.data(), prior.data(), a.data(), n, bpp);
                    unfilter(type, raw.data(), prior.data(), b.data(), n, bpp);
                    ASSERT_EQ(a, b) << "filter " << int(type) << " bpp " << bpp << " pixels " << pixels;
                }
            }
        }
    }
}

// The forward DCT: random blocks, blocks of extremes (0 and 255, where
// the sums are largest) and flat ones, two strides; the vector road's
// coefficients the plain one's
TEST(CodecSimd_Tests, FdctAgainstThePlainRoad) {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    std::mt19937_64 rng(44);
    for (size_t stride : {size_t(8), size_t(13)}) {
        for (int round = 0; round < 100000; ++round) {
            uint8_t in[8 * 13];
            const int kind = round % 5;
            const uint8_t flat = uint8_t(rng());
            for (auto& s : in) {
                s = kind == 0 ? uint8_t(rng() & 1 ? 255 : 0) : kind == 1 ? flat : kind == 2 ? uint8_t(128 + int(rng() % 9) - 4) : uint8_t(rng());
            }
            int32_t a[64], b[64];
            fdct_islow_plain(in, stride, a);
            fdct_islow_vector(in, stride, b);
            ASSERT_EQ(std::memcmp(a, b, sizeof a), 0) << "stride " << stride << " round " << round;
        }
    }
    // the corners: every block of 0 and 255 whose rows are one pattern
    // (the first pass's extremes) or whose columns are
    for (int pattern = 0; pattern < 256; ++pattern) {
        for (int transposed = 0; transposed < 2; ++transposed) {
            uint8_t in[64];
            for (int y = 0; y < 8; ++y) {
                for (int x = 0; x < 8; ++x) {
                    in[8 * y + x] = (pattern >> (transposed ? y : x)) & 1 ? 255 : 0;
                }
            }
            int32_t a[64], b[64];
            fdct_islow_plain(in, 8, a);
            fdct_islow_vector(in, 8, b);
            ASSERT_EQ(std::memcmp(a, b, sizeof a), 0) << pattern;
        }
    }
#else
    GTEST_SKIP() << "the plain road only";
#endif
}

// The quantizer's reciprocals: for every q of a baseline table (1..255)
// and every v = |x| + 4q under 2^15, ((v·m) >> 16)·scale >> 16 is v / 8q.
// The arithmetic both roads' instructions do, tried one value at a time,
// on any build
TEST(CodecSimd_Tests, QuantStepsEqualDivision) {
    for (uint16_t q = 1; q <= 255; ++q) {
        uint16_t table[64];
        for (auto& t : table) {
            t = q;
        }
        const QuantSteps steps(table);
        ASSERT_TRUE(steps.reciprocal) << q;
        ASSERT_EQ(steps.half[0], 4 * q);
        for (uint32_t v = 0; v < 32768; ++v) {
            const uint32_t p = (v * steps.m[0]) >> 16;
            ASSERT_EQ((p * steps.scale[0]) >> 16, v / (8u * q)) << "q " << q << " v " << v;
        }
    }
    // a table with a step outside 1..255 keeps the division
    uint16_t table[64];
    for (auto& t : table) {
        t = 7;
    }
    table[63] = 256;
    EXPECT_FALSE(QuantSteps(table).reciprocal);
    table[63] = 0;
    EXPECT_FALSE(QuantSteps(table).reciprocal);
}

// Quantization on the vector road against the division: every q, every
// x the reciprocals hold for (|x| + 4q under 2^15, far past the FDCT's
// ±8192), and random mixed tables
TEST(CodecSimd_Tests, QuantizeAgainstThePlainRoad) {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    for (uint16_t q = 1; q <= 255; ++q) {
        uint16_t table[64];
        for (auto& t : table) {
            t = q;
        }
        const QuantSteps steps(table);
        const int32_t top = 32767 - 4 * q;
        for (int32_t from = -top; from <= top; from += 64) {
            int32_t dct[64];
            for (int i = 0; i < 64; ++i) {
                dct[i] = std::min(from + i, top);
            }
            int16_t a[64], b[64];
            quantize_plain(dct, table, a);
            quantize_vector(dct, steps, b);
            ASSERT_EQ(std::memcmp(a, b, sizeof a), 0) << "q " << q << " from " << from;
        }
    }
    std::mt19937_64 rng(45);
    for (int round = 0; round < 20000; ++round) {
        uint16_t table[64];
        int32_t dct[64];
        for (int i = 0; i < 64; ++i) {
            table[i] = uint16_t(1 + rng() % 255);
            dct[i] = int32_t(rng() % 16385) - 8192;
        }
        int16_t a[64], b[64];
        quantize_plain(dct, table, a);
        quantize(dct, QuantSteps(table), b);
        ASSERT_EQ(std::memcmp(a, b, sizeof a), 0) << round;
    }
#else
    GTEST_SKIP() << "the plain road only";
#endif
}

// RGB to YCbCr: every R, G and B, the vector road's samples the plain
// one's; then every length through the whole function
TEST(CodecSimd_Tests, RgbToYccAgainstThePlainRoad) {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    uint8_t rgb[3 * 256];
    uint8_t y[2][256 + 8], cb[2][256 + 8], cr[2][256 + 8];
    for (int g = 0; g < 256; ++g) {
        for (int bl = 0; bl < 256; ++bl) {
            for (int r = 0; r < 256; ++r) {
                rgb[3 * r] = uint8_t(r);
                rgb[3 * r + 1] = uint8_t(g);
                rgb[3 * r + 2] = uint8_t(bl);
            }
            rgb_to_ycc_plain(rgb, y[0], cb[0], cr[0], 256);
            const size_t done = rgb_to_ycc_vector(rgb, y[1], cb[1], cr[1], 256);
            ASSERT_GE(done, 240u);
            ASSERT_EQ(std::memcmp(y[0], y[1], done), 0) << g << " " << bl;
            ASSERT_EQ(std::memcmp(cb[0], cb[1], done), 0) << g << " " << bl;
            ASSERT_EQ(std::memcmp(cr[0], cr[1], done), 0) << g << " " << bl;
        }
    }
    std::mt19937_64 rng(46);
    for (size_t n = 0; n <= 70; ++n) {
        for (int round = 0; round < 50; ++round) {
            for (size_t i = 0; i < 3 * n; ++i) {
                rgb[i] = uint8_t(rng());
            }
            for (int k = 0; k < 2; ++k) {
                std::memset(y[k], 0x5A, sizeof y[k]);
                std::memset(cb[k], 0x5A, sizeof cb[k]);
                std::memset(cr[k], 0x5A, sizeof cr[k]);
            }
            rgb_to_ycc_plain(rgb, y[0], cb[0], cr[0], n);
            rgb_to_ycc(rgb, y[1], cb[1], cr[1], n);
            ASSERT_EQ(std::memcmp(y[0], y[1], sizeof y[0]), 0) << n;   // nothing written past n either
            ASSERT_EQ(std::memcmp(cb[0], cb[1], sizeof cb[0]), 0) << n;
            ASSERT_EQ(std::memcmp(cr[0], cr[1], sizeof cr[0]), 0) << n;
        }
    }
#else
    GTEST_SKIP() << "the plain road only";
#endif
}

// The encoder's subsampling: every output count up to 70 and a long row,
// random samples and extremes, the vector road's rows the plain one's
TEST(CodecSimd_Tests, DownsampleAgainstThePlainRoad) {
    std::mt19937_64 rng(47);
    for (size_t n : {size_t(0), size_t(1), size_t(7), size_t(8), size_t(9), size_t(15), size_t(16), size_t(17), size_t(70), size_t(1000)}) {
        for (int round = 0; round < 200; ++round) {
            std::vector<uint8_t> a(2 * n), b(2 * n);
            for (size_t i = 0; i < 2 * n; ++i) {
                a[i] = round % 2 ? uint8_t(rng() & 1 ? 255 : 0) : uint8_t(rng());
                b[i] = round % 2 ? uint8_t(rng() & 1 ? 255 : 0) : uint8_t(rng());
            }
            std::vector<uint8_t> p(n + 8, 0x5A), v(n + 8, 0x5A);
            downsample::h2v1_plain(a.data(), p.data(), n);
            downsample::h2v1(a.data(), v.data(), n);
            ASSERT_EQ(p, v) << "h2v1 " << n;
            std::fill(p.begin(), p.end(), 0x5A);
            std::fill(v.begin(), v.end(), 0x5A);
            downsample::h2v2_plain(a.data(), b.data(), p.data(), n);
            downsample::h2v2(a.data(), b.data(), v.data(), n);
            ASSERT_EQ(p, v) << "h2v2 " << n;
        }
    }
}

// The encoder's mask of nonzero coefficients: every single coefficient set
// (each value class: small, large, the ends of 16 bits), then random blocks
// of every density; the vector road's mask the plain one's
TEST(CodecSimd_Tests, NonzeroMaskAgainstThePlainRoad) {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    for (int i = 0; i < 64; ++i) {
        for (int v : {1, -1, 127, -128, 128, -129, 255, 256, 32767, -32768}) {
            int16_t z[64] = {};
            z[i] = int16_t(v);
            ASSERT_EQ(nonzero_mask_vector(z), uint64_t(1) << i) << i << " " << v;
        }
    }
    std::mt19937_64 rng(48);
    for (int round = 0; round < 200000; ++round) {
        int16_t z[64];
        const unsigned density = unsigned(rng() % 65);
        for (auto& x : z) {
            x = rng() % 64 < density ? int16_t(rng()) : int16_t(0);
        }
        ASSERT_EQ(nonzero_mask_vector(z), nonzero_mask_plain(z)) << round;
    }
#else
    GTEST_SKIP() << "the plain road only";
#endif
}

// The block made ready for the coder: every coefficient at every value
// class (the ends of 16 bits among them), random blocks of every density;
// the vector road's order, categories, bits and mask the plain one's
TEST(CodecSimd_Tests, CodedBlockAgainstThePlainRoad) {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    auto same = [](const CodedBlock& a, const CodedBlock& b) {
        return std::memcmp(a.z, b.z, sizeof a.z) == 0 && std::memcmp(a.bits, b.bits, sizeof a.bits) == 0 &&
               std::memcmp(a.size, b.size, sizeof a.size) == 0 && a.mask == b.mask;
    };
    for (int i = 0; i < 64; ++i) {
        for (int v : {1, -1, 2, -2, 1023, -1023, 1024, -1024, 32767, -32767, -32768}) {
            int16_t block[64] = {};
            block[i] = int16_t(v);
            CodedBlock a, b;
            coded_block_plain(block, a);
            coded_block_vector(block, b);
            ASSERT_TRUE(same(a, b)) << i << " " << v;
        }
    }
    std::mt19937_64 rng(50);
    for (int round = 0; round < 200000; ++round) {
        int16_t block[64];
        const unsigned density = unsigned(rng() % 65);
        const int bound = round % 4 == 0 ? 32768 : 2048;
        for (auto& x : block) {
            x = rng() % 64 < density ? int16_t(int(rng() % (2 * bound)) - bound) : int16_t(0);
        }
        CodedBlock a, b;
        coded_block_plain(block, a);
        coded_block_vector(block, b);
        ASSERT_TRUE(same(a, b)) << round;
    }
#else
    GTEST_SKIP() << "the plain road only";
#endif
}

// The decoder's fancy upsampling: every width up to 70 and a long row,
// random samples and extremes; the dispatching entries (the vector road
// inside, the plain one at the edges and the rest) against the plain ones
TEST(CodecSimd_Tests, UpsampleAgainstThePlainRoad) {
    std::mt19937_64 rng(49);
    for (size_t n = 3; n <= 70; ++n) {
        for (int round = 0; round < 300; ++round) {
            std::vector<uint8_t> row(n), near(n);
            for (size_t i = 0; i < n; ++i) {
                row[i] = round % 3 == 0 ? uint8_t(rng() & 1 ? 255 : 0) : uint8_t(rng());
                near[i] = round % 3 == 0 ? uint8_t(rng() & 1 ? 255 : 0) : uint8_t(rng());
            }
            std::vector<uint8_t> a(2 * n + 8, 0x5A), b(2 * n + 8, 0x5A);
            upsample::h2_plain(row.data(), a.data(), n);
            upsample::h2(row.data(), b.data(), n);
            ASSERT_EQ(a, b) << "h2 " << n;
            std::fill(a.begin(), a.end(), 0x5A);
            std::fill(b.begin(), b.end(), 0x5A);
            upsample::h2v2_plain(row.data(), near.data(), a.data(), n);
            upsample::h2v2(row.data(), near.data(), b.data(), n);
            ASSERT_EQ(a, b) << "h2v2 " << n;
            for (bool lower : {false, true}) {
                std::fill(a.begin(), a.end(), 0x5A);
                std::fill(b.begin(), b.end(), 0x5A);
                upsample::v2_plain(row.data(), near.data(), lower, a.data(), n);
                upsample::v2(row.data(), near.data(), lower, b.data(), n);
                ASSERT_EQ(a, b) << "v2 " << n << " " << lower;
            }
        }
    }
    const size_t n = 1200;
    std::vector<uint8_t> row(n), near(n);
    for (size_t i = 0; i < n; ++i) {
        row[i] = uint8_t(rng());
        near[i] = uint8_t(rng());
    }
    std::vector<uint8_t> a(2 * n), b(2 * n);
    upsample::h2v2_plain(row.data(), near.data(), a.data(), n);
    upsample::h2v2(row.data(), near.data(), b.data(), n);
    ASSERT_EQ(a, b);
}

// The decoder's shortcut for a block of its DC alone against the full
// integer IDCT: every DC under a set of quantizers (the whole 2^32 pairs
// are tools/jpeg_dc_only_proof.cpp's), and random pairs
TEST(CodecSimd_Tests, DcOnlyAgainstTheFullIdct) {
    auto check = [](int dc, int q) {
        int16_t coef[64] = {};
        uint16_t quant[64];
        for (auto& x : quant) {
            x = uint16_t(q);
        }
        coef[0] = int16_t(dc);
        uint8_t full[8 * 11], fill[8 * 11];
        std::memset(full, 0x5A, sizeof full);
        std::memset(fill, 0x5A, sizeof fill);
        idct_islow_plain(coef, quant, full, 11);
        idct_dc_only_fill(int16_t(dc), uint16_t(q), fill, 11);
        return std::memcmp(full, fill, sizeof full) == 0;
    };
    for (int q : {0, 1, 2, 3, 7, 16, 99, 255, 256, 1000, 32768, 65535}) {
        for (int dc = -32768; dc <= 32767; ++dc) {
            ASSERT_TRUE(check(dc, q)) << dc << " " << q;
        }
    }
    std::mt19937_64 rng(51);
    for (int round = 0; round < 1000000; ++round) {
        ASSERT_TRUE(check(int(int16_t(rng())), int(uint16_t(rng())))) << round;
    }
}

// The loop filters' saturating form of RFC 6386's c8(s + 3 (q0 - p0)):
// saturating each of the three additions of d = c8(q0 - p0) gives the same
// for every s of 8 bits and every difference of two pixels
TEST(CodecSimd_Tests, SaturatingChainIsTheClamp) {
    auto c8 = [](int v) { return v < -128 ? -128 : v > 127 ? 127 : v; };
    for (int s = -128; s <= 127; ++s) {
        for (int x = -255; x <= 255; ++x) {
            const int d = c8(x);
            const int chain = c8(c8(c8(s + d) + d) + d);
            ASSERT_EQ(chain, c8(s + 3 * x)) << s << " " << x;
        }
    }
}

// The VP8 loop filters, vector road against the scalar one: every kind
// (simple, subblock, macroblock), across a column and across a row, luma
// (16 segments) and chroma (U and V, 8 each), random pixels and pixels of
// small differences (where the filters act), every limit
TEST(CodecSimd_Tests, Vp8FiltersAgainstThePlainRoad) {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    using namespace sgcl::codec::detail::vp8;
    namespace fv = sgcl::codec::detail::vp8::filter_vector;
    std::mt19937_64 rng(52);
    constexpr ptrdiff_t Stride = 24;
    for (int round = 0; round < 60000; ++round) {
        // a 16x16 patch inside a 24-wide plane of 24 rows; the edge at
        // (8, 8) of the patch: columns or rows 4..11 around it
        uint8_t a[24 * 24], b[24 * 24], a2[24 * 24], b2[24 * 24];
        const int base = int(rng() % 256), spread = round % 3 == 0 ? 255 : int(1 + rng() % 24);
        for (int i = 0; i < 24 * 24; ++i) {
            a[i] = uint8_t(std::clamp(base + int(rng() % (2 * spread + 1)) - spread, 0, 255));
            a2[i] = uint8_t(std::clamp(base + int(rng() % (2 * spread + 1)) - spread, 0, 255));
        }
        std::memcpy(b, a, sizeof a);
        std::memcpy(b2, a2, sizeof a2);
        const int level = int(rng() % 64), interior = int(1 + rng() % 63), hev = int(rng() % 3);
        const int limit = round % 2 ? (level + 2) * 2 + interior : level * 2 + interior;
        const int kind = int(rng() % 3);
        const bool across_column = rng() & 1, chroma = rng() & 1;
        uint8_t* qa = a + 4 * Stride + 8;   // rows 4..19 (16) or 4..11 (8), the edge before column 8
        uint8_t* qb = b + 4 * Stride + 8;
        uint8_t* qa2 = a2 + 4 * Stride + 8;
        uint8_t* qb2 = b2 + 4 * Stride + 8;
        if (!across_column) {   // the edge before row 8, segments along columns 4..19 or 4..11
            qa = a + 8 * Stride + 4;
            qb = b + 8 * Stride + 4;
            qa2 = a2 + 8 * Stride + 4;
            qb2 = b2 + 8 * Stride + 4;
        }
        const ptrdiff_t step = across_column ? 1 : Stride, along = across_column ? Stride : 1;
        const int n = chroma ? 8 : 16;
        auto scalar = [&](uint8_t* q) {
            if (kind == 0) {
                filter::simple_edge(q, step, along, n, limit);
            } else if (kind == 1) {
                filter::subblock_edge(q, step, along, n, limit, interior, hev);
            } else {
                filter::macroblock_edge(q, step, along, n, limit, interior, hev);
            }
        };
        scalar(qa);
        if (chroma) {
            scalar(qa2);
        }
        uint8_t* second = chroma ? qb2 : nullptr;
        if (across_column) {
            if (kind == 0) {
                fv::vertical_edge<fv::Simple>(qb, second, Stride, limit, interior, hev);
            } else if (kind == 1) {
                fv::vertical_edge<fv::Subblock>(qb, second, Stride, limit, interior, hev);
            } else {
                fv::vertical_edge<fv::Macroblock>(qb, second, Stride, limit, interior, hev);
            }
        } else {
            if (kind == 0) {
                fv::horizontal_edge<fv::Simple>(qb, second, Stride, limit, interior, hev);
            } else if (kind == 1) {
                fv::horizontal_edge<fv::Subblock>(qb, second, Stride, limit, interior, hev);
            } else {
                fv::horizontal_edge<fv::Macroblock>(qb, second, Stride, limit, interior, hev);
            }
        }
        ASSERT_EQ(std::memcmp(a, b, sizeof a), 0) << "round " << round << " kind " << kind << " column " << across_column << " chroma " << chroma;
        ASSERT_EQ(std::memcmp(a2, b2, sizeof a2), 0) << "round " << round << " (second plane)";
    }
#else
    GTEST_SKIP() << "the plain road only";
#endif
}

// VP8's 4x4 inverse DCT with its add: blocks within the vector road's
// bound (every magnitude, sparse and dense) and past it (the plain road
// then), on random pixels; the dispatching entry against the plain one
TEST(CodecSimd_Tests, Vp8IdctAgainstThePlainRoad) {
    using namespace sgcl::codec::detail::vp8;
    std::mt19937_64 rng(53);
    size_t vector_blocks = 0;
    for (int round = 0; round < 400000; ++round) {
        int16_t in[16];
        const int bound = round % 4 == 0 ? 32767 : round % 4 == 1 ? 15000 : round % 4 == 2 ? 2048 : 64;
        const unsigned density = unsigned(1 + rng() % 16);
        for (auto& x : in) {
            x = rng() % 16 < density ? int16_t(int(rng() % (2 * uint64_t(bound) + 1)) - bound) : int16_t(0);
        }
        if (round % 1000 == 0) {
            in[rng() % 16] = int16_t(round % 2000 ? 15000 : -15000);
        }
        uint8_t a[4 * 7], b[4 * 7];
        for (auto& x : a) {
            x = uint8_t(rng());
        }
        std::memcpy(b, a, sizeof a);
        inverse_dct_add_plain(in, a, 7);
        inverse_dct_add(in, b, 7);
        ASSERT_EQ(std::memcmp(a, b, sizeof a), 0) << round;
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
        uint8_t c[4 * 7];
        std::memcpy(c, b, sizeof c);
        vector_blocks += inverse_dct_add_vector(in, c, 7);
#endif
    }
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    EXPECT_GT(vector_blocks, 200000u);
#endif
}

// Lossy WebP's colors written as the image's bytes: every Y, U and V, the
// vector road's rgb8 and rgba8 the plain one's and yuv_to_argb's channels
// (the path they replace for a still image); then every length
TEST(CodecSimd_Tests, Vp8YuvToRgbAgainstTheArgbRoad) {
    using namespace sgcl::codec::detail::vp8;
    uint8_t y[256], u[256], v[256], a[256];
    uint32_t argb[256];
    uint8_t rgb[3][3 * 256 + 4], rgba[3][4 * 256 + 4];
    for (int i = 0; i < 256; ++i) {
        y[i] = uint8_t(i);
        a[i] = uint8_t(255 - i);
    }
    for (int uu = 0; uu < 256; ++uu) {
        for (int vv = 0; vv < 256; ++vv) {
            std::memset(u, uu, sizeof u);
            std::memset(v, vv, sizeof v);
            yuv_to_argb(y, u, v, a, argb, 256);
            yuv_to_rgb(y, u, v, rgb[0], 256);
            yuv_to_rgb_plain(y, u, v, rgb[1], 256);
            yuv_to_rgba(y, u, v, a, rgba[0], 256);
            yuv_to_rgba_plain(y, u, v, a, rgba[1], 256);
            for (int i = 0; i < 256; ++i) {
                rgb[2][3 * i] = uint8_t(argb[i] >> 16);
                rgb[2][3 * i + 1] = uint8_t(argb[i] >> 8);
                rgb[2][3 * i + 2] = uint8_t(argb[i]);
                rgba[2][4 * i] = uint8_t(argb[i] >> 16);
                rgba[2][4 * i + 1] = uint8_t(argb[i] >> 8);
                rgba[2][4 * i + 2] = uint8_t(argb[i]);
                rgba[2][4 * i + 3] = uint8_t(argb[i] >> 24);
            }
            ASSERT_EQ(std::memcmp(rgb[0], rgb[2], 3 * 256), 0) << uu << " " << vv;
            ASSERT_EQ(std::memcmp(rgb[1], rgb[2], 3 * 256), 0) << uu << " " << vv;
            ASSERT_EQ(std::memcmp(rgba[0], rgba[2], 4 * 256), 0) << uu << " " << vv;
            ASSERT_EQ(std::memcmp(rgba[1], rgba[2], 4 * 256), 0) << uu << " " << vv;
        }
    }
    std::mt19937_64 rng(54);
    for (size_t n = 0; n <= 40; ++n) {
        for (int round = 0; round < 30; ++round) {
            for (size_t i = 0; i < n; ++i) {
                y[i] = uint8_t(rng());
                u[i] = uint8_t(rng());
                v[i] = uint8_t(rng());
                a[i] = uint8_t(rng());
            }
            std::memset(rgb, 0x5A, sizeof rgb);
            std::memset(rgba, 0x5A, sizeof rgba);
            yuv_to_rgb(y, u, v, rgb[0], n);
            yuv_to_rgb_plain(y, u, v, rgb[1], n);
            yuv_to_rgba(y, u, v, round & 1 ? a : nullptr, rgba[0], n);
            yuv_to_rgba_plain(y, u, v, round & 1 ? a : nullptr, rgba[1], n);
            ASSERT_EQ(std::memcmp(rgb[0], rgb[1], sizeof rgb[0]), 0) << n;   // nothing past 3n either
            ASSERT_EQ(std::memcmp(rgba[0], rgba[1], sizeof rgba[0]), 0) << n;
        }
    }
}

// TM_PRED of 16x16 and 8x8 and the DC-only residue add against their plain
// forms: random edges and extremes (where the clamps act); every DC
TEST(CodecSimd_Tests, Vp8TmAndDcOnlyAgainstThePlainRoad) {
    using namespace sgcl::codec::detail::vp8;
    std::mt19937_64 rng(55);
    for (int round = 0; round < 100000; ++round) {
        uint8_t above[17], left[16];
        for (auto& x : above) {
            x = round % 3 == 0 ? uint8_t(rng() & 1 ? 255 : 0) : uint8_t(rng());
        }
        for (auto& x : left) {
            x = round % 3 == 0 ? uint8_t(rng() & 1 ? 255 : 0) : uint8_t(rng());
        }
        uint8_t a[16 * 19], b[16 * 19];
        std::memset(a, 0x5A, sizeof a);
        std::memset(b, 0x5A, sizeof b);
        if (round & 1) {
            tm_predict_plain<16>(a, 19, above + 1, left);
            tm_predict<16>(b, 19, above + 1, left);
        } else {
            tm_predict_plain<8>(a, 19, above + 1, left);
            tm_predict<8>(b, 19, above + 1, left);
        }
        ASSERT_EQ(std::memcmp(a, b, sizeof a), 0) << round;
    }
    for (int dc = -32768; dc <= 32767; dc += 3) {
        int16_t in[16] = {};
        in[0] = int16_t(dc);
        uint8_t a[4 * 5], b[4 * 5];
        for (auto& x : a) {
            x = uint8_t(rng());
        }
        std::memcpy(b, a, sizeof a);
        inverse_dct_add_plain(in, a, 5);
        dc_only_add(int16_t(dc), b, 5);
        ASSERT_EQ(std::memcmp(a, b, sizeof a), 0) << dc;
    }
}

// VP8L's predictors that read the pixel to the left, as runs by mode,
// against the plain road: every such mode, every run length up to 40,
// random pixels and pixels of extremes (where Select's sums tie and the
// clamps act)
TEST(CodecSimd_Tests, Vp8lPredictLeftAgainstThePlainRoad) {
    using namespace sgcl::codec::detail::vp8l;
    std::mt19937_64 rng(57);
    for (unsigned mode : {1u, 5u, 6u, 7u, 10u, 11u, 12u, 13u}) {
        for (size_t n = 1; n <= 40; ++n) {
            for (int round = 0; round < 400; ++round) {
                // top: TL at [0], the n pixels above at [1..n], TR of the last at [n + 1]
                std::vector<uint32_t> top(n + 2), a(n + 1), b(n + 1);
                auto pixel = [&] {
                    if (round % 3 == 0) {
                        uint32_t v = 0;
                        for (int c = 0; c < 4; ++c) {
                            static const uint8_t edges[] = {0, 1, 127, 128, 254, 255};
                            v |= uint32_t(edges[rng() % 6]) << (8 * c);
                        }
                        return v;
                    }
                    return uint32_t(rng());
                };
                for (auto& x : top) {
                    x = pixel();
                }
                for (auto& x : a) {
                    x = pixel();
                }
                b = a;   // a[0] is L of the first pixel
                predict_left_run_plain(mode, a.data() + 1, top.data() + 1, n);
                predict_left_run(mode, b.data() + 1, top.data() + 1, n);
                ASSERT_EQ(a, b) << "mode " << mode << " n " << n << " round " << round;
            }
        }
    }
}

TEST(CodecSimd_Tests, Vp8EncoderKernelsAgainstThePlainRoad) {
    // the encoder's 4×4 DCT of the residue, its quantizer and the squared
    // error (vp8_encoder.h)
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    std::mt19937 rng(11);
    for (int t = 0; t < 20000; ++t) {
        uint8_t src[64], pred[64];
        for (int i = 0; i < 64; ++i) {
            src[i] = uint8_t(rng());
            pred[i] = t % 3 == 0 ? uint8_t(rng()) : uint8_t(src[i] + int(rng() % 9) - 4);
        }
        int16_t a[16], b[16];
        vp8::residue_dct(src, 8, pred, 8, a);
        vp8::residue_dct_plain(src, 8, pred, 8, b);
        ASSERT_EQ(std::memcmp(a, b, sizeof a), 0) << t;
        const int16_t qs[] = {4, 8, 37, 157, 314};
        const vp8::Quantizer4 k(qs[rng() % 5], qs[rng() % 5]);
        const int first = int(rng() % 2);
        int16_t la[16], lb[16], da[16], db[16];
        const int last_a = vp8::quantize(a, first, k, la, da);
        const int last_b = vp8::quantize_plain(a, first, k, lb, db);
        ASSERT_EQ(last_a, last_b) << t;
        ASSERT_EQ(std::memcmp(la, lb, sizeof la), 0) << t;
        ASSERT_EQ(std::memcmp(da, db, sizeof da), 0) << t;
        for (int w : {4, 8}) {
            ASSERT_EQ(vp8::sse(src, 8, pred, 8, w, 8), vp8::sse_plain(src, 8, pred, 8, w, 8));
        }
    }
    uint8_t s16[16 * 16], p16[16 * 16];
    for (int i = 0; i < 256; ++i) {
        s16[i] = uint8_t(rng());
        p16[i] = uint8_t(rng());
    }
    EXPECT_EQ(vp8::sse(s16, 16, p16, 16, 16, 16), vp8::sse_plain(s16, 16, p16, 16, 16, 16));
    // the extremes: a full-scale residue
    uint8_t white[16], black[16];
    std::memset(white, 255, 16);
    std::memset(black, 0, 16);
    int16_t a[16], b[16];
    vp8::residue_dct(white, 4, black, 4, a);
    vp8::residue_dct_plain(white, 4, black, 4, b);
    EXPECT_EQ(std::memcmp(a, b, sizeof a), 0);
    // checkerboards of full-scale residues (the largest sums of each pass)
    for (int pattern = 0; pattern < 1 << 16; pattern += 37) {
        uint8_t s[16], p[16];
        for (int i = 0; i < 16; ++i) {
            s[i] = pattern >> i & 1 ? 255 : 0;
            p[i] = uint8_t(255 - s[i]);
        }
        vp8::residue_dct(s, 4, p, 4, a);
        vp8::residue_dct_plain(s, 4, p, 4, b);
        ASSERT_EQ(std::memcmp(a, b, sizeof a), 0) << pattern;
    }
    // the quantizer at its edges: every 16-bit coefficient, the smallest and
    // the largest steps (q = 1 wraps the 32-bit product past 32768), the
    // DC alone, a level in the last place only, every `first`
    std::uniform_int_distribution<int> any(-32768, 32767);
    const int16_t steps[] = {1, 2, 3, 127, 2048, 8191, 32767};
    for (int t = 0; t < 40000; ++t) {
        int16_t c[16];
        for (int i = 0; i < 16; ++i) {
            const int kind = int(rng() % 4);
            c[i] = int16_t(kind == 0 ? 0 : kind == 1 ? any(rng) : kind == 2 ? (rng() & 1 ? -32768 : 32767) : int(rng() % 64) - 32);
        }
        if (t % 7 == 0) {
            std::memset(c, 0, sizeof c);
            c[t % 14 == 0 ? 0 : 15] = int16_t(any(rng));
        }
        const vp8::Quantizer4 k(steps[rng() % 7], steps[rng() % 7]);
        const int first = int(rng() % 2);
        int16_t la[16], lb[16], da[16], db[16];
        ASSERT_EQ(vp8::quantize(c, first, k, la, da), vp8::quantize_plain(c, first, k, lb, db)) << t;
        ASSERT_EQ(std::memcmp(la, lb, sizeof la), 0) << t;
        ASSERT_EQ(std::memcmp(da, db, sizeof da), 0) << t;
    }
    // the squared error at full scale, every height, unaligned rows
    uint8_t big_a[17 * 16 + 1], big_b[17 * 16 + 1];
    for (int i = 0; i < int(sizeof big_a); ++i) {
        big_a[i] = uint8_t(i & 1 ? 255 : rng());
        big_b[i] = uint8_t(i & 1 ? 0 : rng());
    }
    for (int w : {4, 8, 16}) {
        for (int h = 0; h <= 16; ++h) {
            ASSERT_EQ(vp8::sse(big_a + 1, 17, big_b, 16, w, h), vp8::sse_plain(big_a + 1, 17, big_b, 16, w, h)) << w << " " << h;
        }
    }
#else
    GTEST_SKIP() << "no vector road";
#endif
}

// OpenEXR's ZIP/RLE predictor (exr_codecs.h): the split and delta, and the
// prefix sum and join back, on the vector road and the plain one: every
// length to 200 (the vector road starts at 64; its blocks of 16 and 32),
// unaligned starts, random bytes and every byte value in runs
TEST(CodecSimd_Tests, ExrPredictorAgainstThePlainRoad) {
    using namespace sgcl::codec::detail::openexr;
    std::mt19937_64 rng(83);
    for (size_t n = 0; n <= 200; ++n) {
        for (int round = 0; round < 8; ++round) {
            const size_t at = size_t(round % 4);
            std::vector<uint8_t> raw(n + at), a(n + at, 0xAA), b(n + at, 0xAA);
            for (size_t i = 0; i < n; ++i) {
                raw[at + i] = round < 4 ? uint8_t(rng()) : uint8_t(i * 7 + round);
            }
            predict_and_split(raw.data() + at, n, a.data() + at);
            predict_and_split_portable(raw.data() + at, n, b.data() + at);
            ASSERT_EQ(a, b) << "split " << n << " " << round;
            std::vector<uint8_t> ja(n + at, 0x55), jb(n + at, 0x55), ta = a, tb = a;
            unpredict_and_join(ta.data() + at, n, ja.data() + at);
            unpredict_and_join_portable(tb.data() + at, n, jb.data() + at);
            ASSERT_EQ(ta, tb) << "sums " << n << " " << round;
            ASSERT_EQ(ja, jb) << "join " << n << " " << round;
            ASSERT_TRUE(std::equal(ja.begin() + long(at), ja.end(), raw.begin() + long(at))) << n << " " << round;
        }
    }
}

// DWA's 8×8 inverse DCT (exr_dwa.h) on the vector road and the plain one:
// a DC alone, the first row, sparse and full blocks, zeros of either sign
// (NEON fuses the multiply-adds: a rounding apart at most, relative)
TEST(CodecSimd_Tests, DwaIdctAgainstThePlainRoad) {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    using namespace sgcl::codec::detail::openexr;
    const DwaTables& t = dwa_tables();
    std::mt19937_64 rng(91);
    for (int round = 0; round < 20000; ++round) {
        float a[64] = {}, p[64];
        const int fill = round % 5;   // DC alone, the first row, a few, all, a negative zero below
        for (int i = 0; i < 64; ++i) {
            if (i == 0 || (fill == 1 && i < 8) || (fill == 2 && rng() % 8 == 0) || fill == 3) {
                a[i] = float(int64_t(rng() % 200001) - 100000) / 64.0f;
            }
        }
        if (fill == 4) {
            a[8 + rng() % 56] = -0.0f;
        }
        std::memcpy(p, a, sizeof a);
        dwa_idct(a, t.basis);
        dwa_idct_portable(p, t.basis);
        for (int i = 0; i < 64; ++i) {
            ASSERT_NEAR(a[i], p[i], 1e-5f * (1.0f + std::fabs(p[i]))) << round << " " << i;
        }
    }
#else
    GTEST_SKIP() << "no vector road";
#endif
}

// VP8L's ARGB words to RGBA and RGB bytes (vp8l_simd.h) against the formula,
// one pixel at a time: every length to 100 (blocks of 4 and 16, tails),
// unaligned sources and destinations, all byte values
TEST(CodecSimd_Tests, Vp8lArgbOutAgainstOnePixelAtATime) {
    using namespace sgcl::codec::detail::vp8l;
    std::mt19937 rng(61);
    for (size_t n = 0; n <= 100; ++n) {
        for (size_t at = 0; at < 4; ++at) {
            std::vector<uint32_t> src(n + 1);
            for (auto& v : src) {
                v = at == 3 ? uint32_t(rng() % 4 == 0 ? 0xffffffffu : 0u) : uint32_t(rng());
            }
            std::vector<uint8_t> rgba(n * 4 + at + 1, 0xAA), rgb(n * 3 + at + 1, 0xAA);
            argb_to_rgba(src.data() + (at & 1), rgba.data() + at, n);
            argb_to_rgb(src.data() + (at & 1), rgb.data() + at, n);
            for (size_t i = 0; i < n; ++i) {
                const uint32_t v = src[i + (at & 1)];
                const uint8_t want[4] = {uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v), uint8_t(v >> 24)};
                ASSERT_EQ(std::memcmp(rgba.data() + at + i * 4, want, 4), 0) << n << " " << at << " " << i;
                ASSERT_EQ(std::memcmp(rgb.data() + at + i * 3, want, 3), 0) << n << " " << at << " " << i;
            }
            // nothing written past the end
            ASSERT_EQ(rgba.back(), 0xAA) << n;
            ASSERT_EQ(rgb.back(), 0xAA) << n;
        }
    }
}

// image's eight transforms (orient.h) on the vector road against the plain
// one: every pixel size, sides around the blocks (2, 4, 8) and the tiles
// (64), wide and tall
TEST(CodecSimd_Tests, OrientAgainstThePlainRoad) {
    using namespace sgcl::codec::detail;
    std::mt19937 rng(67);
    for (unsigned bytes : {1u, 2u, 3u, 4u, 6u, 8u, 12u, 16u}) {
        for (auto [w, h] : {std::pair<size_t, size_t>{1, 1}, {2, 2}, {4, 4}, {7, 9}, {8, 8}, {9, 7}, {15, 17}, {16, 16}, {17, 33}, {64, 64}, {65, 130}, {200, 3}, {3, 200}}) {
            std::vector<uint8_t> src(w * h * bytes), a(src.size()), b(src.size());
            for (auto& v : src) {
                v = uint8_t(rng());
            }
            for (unsigned o = 1; o <= 8; ++o) {
                orient::apply(src.data(), w, h, bytes, o, a.data());
                orient::apply_plain(src.data(), w, h, bytes, o, b.data());
                ASSERT_EQ(a, b) << "bytes " << bytes << " " << w << "x" << h << " o " << o;
            }
        }
    }
}

// The PNG encoder's filters and their score in one pass (png_filter.h:
// filter_scored, score) against filter() and the plain score: every
// filter, every bpp the encoder uses, every length to 80 and long rows,
// unaligned rows, random bytes and the extremes (where Paeth's distances
// tie and pc passes 255)
TEST(CodecSimd_Tests, PngFilterScoredAgainstThePlainRoad) {
    std::mt19937_64 rng(71);
    for (unsigned bpp : {1u, 2u, 3u, 4u, 6u, 8u}) {
        for (size_t n : [] {
                 std::vector<size_t> v;
                 for (size_t k = 0; k <= 80; ++k) {
                     v.push_back(k);
                 }
                 v.insert(v.end(), {127, 128, 129, 1000, 4099});
                 return v;
             }()) {
            for (int round = 0; round < 6; ++round) {
                const size_t at = size_t(round % 3);
                std::vector<uint8_t> x(n + at), prior(n + at), a(n + at, 0xAA), b(n + at, 0xAA);
                for (size_t i = 0; i < n; ++i) {
                    static const uint8_t edges[] = {0, 1, 127, 128, 129, 254, 255};
                    x[at + i] = round < 3 ? uint8_t(rng()) : edges[rng() % 7];
                    prior[at + i] = round < 3 ? uint8_t(rng()) : edges[rng() % 7];
                }
                for (uint8_t type = FilterNone; type <= FilterPaeth; ++type) {
                    const uint64_t sa = filter_scored(type, x.data() + at, prior.data() + at, a.data() + at, n, bpp);
                    const uint64_t sb = filter_scored_plain(type, x.data() + at, prior.data() + at, b.data() + at, n, bpp);
                    ASSERT_EQ(a, b) << "type " << int(type) << " bpp " << bpp << " n " << n << " round " << round;
                    ASSERT_EQ(sa, sb) << "type " << int(type) << " bpp " << bpp << " n " << n << " round " << round;
                    ASSERT_EQ(score(a.data() + at, n), score_plain(b.data() + at, n)) << n;
                }
            }
        }
    }
}

// Radiance HDR's runs of pixels (hdr_codec.h: rgbe_to_float_run,
// float_to_rgbe_run) against the pixel functions: every exponent (0, the
// subnormal scales below 10, the rest), every length to 70; floats of
// every kind (negative, NaN, infinite, past the largest RGBE, below the
// fast form's 2^-100, ones that round up to the next exponent)
TEST(CodecSimd_Tests, HdrRunsAgainstThePixelFunctions) {
    using namespace sgcl::codec::detail;
    std::mt19937_64 rng(73);
    for (size_t n = 0; n <= 70; ++n) {
        for (int round = 0; round < 40; ++round) {
            std::vector<uint8_t> rgbe(4 * n);
            for (size_t j = 0; j < n; ++j) {
                for (int c = 0; c < 3; ++c) {
                    rgbe[4 * j + size_t(c)] = uint8_t(rng());
                }
                // mostly ordinary exponents; a small one in some rounds
                rgbe[4 * j + 3] = round % 4 == 3 ? uint8_t(rng() % 12) : uint8_t(10 + rng() % 246);
            }
            std::vector<float> a(3 * n, -1.0f), b(3 * n, -2.0f);
            rgbe_to_float_run(rgbe.data(), a.data(), n);
            for (size_t j = 0; j < n; ++j) {
                rgbe_to_float(rgbe.data() + 4 * j, b.data() + 3 * j);
            }
            ASSERT_EQ(std::memcmp(a.data(), b.data(), a.size() * sizeof(float)), 0) << n << " " << round;
            // and back, from those floats and from floats of every kind
            std::vector<float> f = a;
            if (round % 2) {
                for (auto& v : f) {
                    switch (rng() % 10) {
                        case 0: v = -float(rng() % 1000); break;
                        case 1: v = std::nanf(""); break;
                        case 2: v = INFINITY; break;
                        case 3: v = 1e38f * float(1 + rng() % 3); break;
                        case 4: v = 0x1p-110f * float(rng() % 1000); break;
                        case 5: v = 0.999999f * std::ldexp(1.0f, int(rng() % 40) - 20); break;
                        default: v = std::ldexp(float(rng() % 100000) / 100000.0f, int(rng() % 60) - 30); break;
                    }
                }
            }
            for (bool planar : {true, false}) {
                std::vector<uint8_t> x(4 * n, 0xAA), y(4 * n, 0x55);
                float_to_rgbe_run(f.data(), n, x.data(), planar);
                for (size_t j = 0; j < n; ++j) {
                    uint8_t q[4];
                    float_to_rgbe(f[3 * j], f[3 * j + 1], f[3 * j + 2], q);
                    for (size_t c = 0; c < 4; ++c) {
                        y[planar ? c * n + j : 4 * j + c] = q[c];
                    }
                }
                ASSERT_EQ(x, y) << n << " " << round << " planar " << planar;
            }
        }
    }
}

// PIZ's wavelet (exr_codecs.h): its finest level goes eight blocks at once
// for channels of one word a sample (ox = 1); the same channel at a stride
// of two words (ox = 2, a float channel's layout) stays on the plain road,
// so the two layouts give the vector road and the plain one. 14-bit and
// 16-bit arithmetic, every side to 40 and some longer, and back
TEST(CodecSimd_Tests, PizWaveletAgainstThePlainRoad) {
    using namespace sgcl::codec::detail::openexr;
    std::mt19937_64 rng(79);
    std::vector<std::pair<size_t, size_t>> sides;
    for (size_t nx = 1; nx <= 40; ++nx) {
        sides.push_back({nx, 1 + rng() % 40});
    }
    sides.insert(sides.end(), {{64, 64}, {100, 3}, {3, 100}, {257, 9}, {1, 1}, {16, 2}, {17, 2}});
    for (auto [nx, ny] : sides) {
        for (uint16_t mx : {uint16_t(0x3fff), uint16_t(0xffff)}) {
            for (int round = 0; round < 4; ++round) {
                std::vector<uint16_t> one(nx * ny), two(2 * nx * ny, 0x5a5a);
                for (size_t i = 0; i < one.size(); ++i) {
                    one[i] = round == 3 ? uint16_t(rng() & 1 ? 0 : mx) : uint16_t(rng() % (size_t(mx) + 1));
                    two[2 * i] = one[i];
                }
                const std::vector<uint16_t> orig = one;
                wav2_encode(one.data(), nx, 1, ny, nx, mx);
                wav2_encode(two.data(), nx, 2, ny, 2 * nx, mx);
                for (size_t i = 0; i < one.size(); ++i) {
                    ASSERT_EQ(one[i], two[2 * i]) << "encode " << nx << "x" << ny << " mx " << mx << " at " << i;
                }
                wav2_decode(one.data(), nx, 1, ny, nx, mx);
                wav2_decode(two.data(), nx, 2, ny, 2 * nx, mx);
                for (size_t i = 0; i < one.size(); ++i) {
                    ASSERT_EQ(one[i], two[2 * i]) << "decode " << nx << "x" << ny << " mx " << mx << " at " << i;
                    ASSERT_EQ(two[2 * i + 1], 0x5a5a);
                }
                ASSERT_EQ(one, orig) << nx << "x" << ny;
            }
        }
    }
}

// DWA's 8×8 forward DCT (exr_dwa.h) on the vector road against the plain
// one: the same products in the same order, so the same floats (bit for
// bit; the zeros' signs aside)
TEST(CodecSimd_Tests, DwaFdctAgainstThePlainRoad) {
    using namespace sgcl::codec::detail::openexr;
    const DwaTables& t = dwa_tables();
    std::mt19937_64 rng(97);
    for (int round = 0; round < 20000; ++round) {
        float a[64], p[64];
        for (int i = 0; i < 64; ++i) {
            a[i] = round % 3 == 0 ? float(int(rng() % 2001) - 1000) / 400.0f : float(int64_t(rng() % 2000001) - 1000000) / 1024.0f;
        }
        std::memcpy(p, a, sizeof a);
        dwa_fdct(a, t.basis, t.basis_t);
        dwa_fdct_portable(p, t.basis);
        for (int i = 0; i < 64; ++i) {
            ASSERT_EQ(a[i] + 0.0f, p[i] + 0.0f) << round << " " << i;
        }
    }
}

// The EXR encoder's line split into channels (exr_codec.h: split_line) on
// the vector road against the plain one: 16- and 32-bit samples, 3 and 4
// channels in every order, every width to 40
TEST(CodecSimd_Tests, ExrSplitLineAgainstThePlainRoad) {
    using namespace sgcl::codec::detail::openexr;
    std::mt19937_64 rng(101);
    unsigned order[4] = {0, 1, 2, 3};
    for (uint32_t nx = 0; nx <= 40; ++nx) {
        for (unsigned nch : {3u, 4u}) {
            for (int round = 0; round < 6; ++round) {
                std::shuffle(order, order + nch, rng);
                if (nch == 3 && std::find(order, order + 3, 3u) != order + 3) {
                    std::sort(order, order + 4);
                }
                std::vector<uint8_t> src(size_t(nx) * nch * 4 + 1), a(src.size() + 8, 0xAA), b(src.size() + 8, 0xAA);
                for (auto& v : src) {
                    v = uint8_t(rng());
                }
                ASSERT_EQ(split_line<uint16_t>(src.data(), nx, nch, order, a.data()) - a.data(), split_line_plain<uint16_t>(src.data(), nx, nch, order, b.data()) - b.data());
                ASSERT_EQ(a, b) << "16-bit " << nx << " " << nch;
                ASSERT_EQ(split_line<uint32_t>(src.data(), nx, nch, order, a.data()) - a.data(), split_line_plain<uint32_t>(src.data(), nx, nch, order, b.data()) - b.data());
                ASSERT_EQ(a, b) << "32-bit " << nx << " " << nch;
            }
        }
    }
}

namespace {
    // converter(S, D) (the table, with its hand kernels) against the
    // template it stands for, both transfers, every length to 70,
    // unaligned rows, random bytes and the extremes
    template<sgcl::codec::pixel_format S, sgcl::codec::pixel_format D>
    void convert_against_template(std::mt19937_64& rng) {
        using namespace sgcl::codec::detail;
        constexpr size_t sb = bytes_per_pixel(S), db = bytes_per_pixel(D);
        for (size_t n = 0; n <= 70; ++n) {
            for (int round = 0; round < 6; ++round) {
                const size_t at = size_t(round % 3);
                std::vector<std::byte> src(n * sb + at), a(n * db + at + 1, std::byte{0xAA}), b(n * db + at + 1, std::byte{0xAA});
                for (auto& v : src) {
                    v = std::byte(round < 3 ? uint8_t(rng()) : uint8_t(rng() & 1 ? 255 : 0));
                }
                for (auto t : {sgcl::codec::transfer::srgb, sgcl::codec::transfer::linear}) {
                    converter(S, D, t)(src.data() + at, a.data() + at, n);
                    convert_pixels<S, D, false>(src.data() + at, b.data() + at, n);
                    ASSERT_EQ(a, b) << int(S) << " -> " << int(D) << " n " << n << " round " << round;
                }
            }
        }
    }
}

TEST(CodecSimd_Tests, PixelConversionsAgainstTheTemplate) {
    using pf = sgcl::codec::pixel_format;
    std::mt19937_64 rng(103);
    convert_against_template<pf::gray8, pf::rgba8>(rng);
    convert_against_template<pf::gray8, pf::rgb8>(rng);
    convert_against_template<pf::rgba8, pf::gray8>(rng);
    convert_against_template<pf::rgb8, pf::gray8>(rng);
    convert_against_template<pf::rgba8, pf::gray_alpha8>(rng);
    convert_against_template<pf::rgb8, pf::rgba8>(rng);
    convert_against_template<pf::rgba16, pf::rgba8>(rng);
    convert_against_template<pf::rgb16, pf::rgb8>(rng);
    convert_against_template<pf::gray_alpha16, pf::gray_alpha8>(rng);
    convert_against_template<pf::gray16, pf::gray8>(rng);
    convert_against_template<pf::rgba_f16, pf::rgba_f32>(rng);
    convert_against_template<pf::rgb_f16, pf::rgb_f32>(rng);
    convert_against_template<pf::rgba_f32, pf::rgba_f16>(rng);
    convert_against_template<pf::rgb_f32, pf::rgb_f16>(rng);
}

// Half floats through the conversion table: every one of the 65536 halves
// to floats, and floats around every rounding boundary of the halves (each
// half's bits shifted up, ±1 and ±2^12 ulp: ties, the subnormal range, the
// overflow to infinity), NaN payloads and infinities back, against the
// pixel functions (on x86-64 with the wide gate open the F16C kernels against
// the portable bit forms, otherwise the SSE2 or NEON ones)
TEST(CodecSimd_Tests, HalfFloatBatchesAgainstThePixelFunctions) {
    using namespace sgcl::codec::detail;
    using pf = sgcl::codec::pixel_format;
    std::vector<uint16_t> halves(65536);
    for (uint32_t h = 0; h < 65536; ++h) {
        halves[h] = uint16_t(h);
    }
    std::vector<float> f(65536);
    converter(pf::rgba_f16, pf::rgba_f32)(reinterpret_cast<const std::byte*>(halves.data()), reinterpret_cast<std::byte*>(f.data()), 16384);
    for (uint32_t h = 0; h < 65536; ++h) {
        ASSERT_EQ(std::bit_cast<uint32_t>(f[h]), std::bit_cast<uint32_t>(half_to_float(uint16_t(h)))) << h;
    }
    std::vector<float> in;
    for (uint32_t h = 0; h < 0x8000; ++h) {
        const uint32_t up = std::bit_cast<uint32_t>(half_to_float(uint16_t(h)));
        for (int64_t d : {-4096, -4095, -1, 0, 1, 4095, 4096}) {
            const uint32_t b = uint32_t(int64_t(up) + d);
            in.push_back(std::bit_cast<float>(b));
            in.push_back(std::bit_cast<float>(b | 0x80000000u));
        }
    }
    for (uint32_t b : {0x7f800000u, 0x7f800001u, 0x7fc00000u, 0x7fffffffu, 0x7fa5a5a5u, 0x477ff000u, 0x477fefffu, 0x38800000u, 0x387fffffu, 0x00000001u}) {
        in.push_back(std::bit_cast<float>(b));
        in.push_back(std::bit_cast<float>(b | 0x80000000u));
    }
    while (in.size() % 4) {
        in.push_back(0.0f);
    }
    std::vector<uint16_t> out(in.size());
    converter(pf::rgba_f32, pf::rgba_f16)(reinterpret_cast<const std::byte*>(in.data()), reinterpret_cast<std::byte*>(out.data()), in.size() / 4);
    for (size_t i = 0; i < in.size(); ++i) {
        ASSERT_EQ(out[i], float_to_half(in[i])) << std::hex << std::bit_cast<uint32_t>(in[i]);
    }
}

// BMP's 24-bit rows, B and R swapped (bmp_codec.h: swap_rb24): the
// dispatching entry and, where the processor has SSSE3, the PSHUFB loop
// itself against the plain road; every length to 80, unaligned rows
TEST(CodecSimd_Tests, BmpSwapAgainstThePlainRoad) {
    using namespace sgcl::codec::detail;
    std::mt19937_64 rng(107);
    for (size_t n = 0; n <= 80; ++n) {
        for (size_t at = 0; at < 3; ++at) {
            std::vector<uint8_t> src(3 * n + at), a(3 * n + at + 1, 0xAA), b(3 * n + at + 1, 0xAA);
            for (auto& v : src) {
                v = uint8_t(rng());
            }
            swap_rb24(src.data() + at, a.data() + at, n);
            swap_rb24_plain(src.data() + at, b.data() + at, n);
            ASSERT_EQ(a, b) << n << " " << at;
#if defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__)) && !defined(SGCL_CODEC_PORTABLE)
            if (__builtin_cpu_supports("ssse3")) {
                std::vector<uint8_t> c(a.size(), 0xAA);
                const size_t done = swap_rb24_ssse3(src.data() + at, c.data() + at, n);
                ASSERT_LE(done, n);
                swap_rb24_plain(src.data() + at + 3 * done, c.data() + at + 3 * done, n - done);
                ASSERT_EQ(c, b) << n << " " << at;
                ASSERT_TRUE(n < 6 || done > 0) << n;
            }
#endif
        }
    }
}

// The VP8L encoder's residuals (vp8l_simd.h: residuals) on the vector road
// against the plain one: every mode, every run length to 40, random pixels
// and pixels of extremes (Select's sums tie, the clamps act)
TEST(CodecSimd_Tests, Vp8lResidualsAgainstThePlainRoad) {
    using namespace sgcl::codec::detail::vp8l;
    std::mt19937_64 rng(109);
    for (unsigned mode = 0; mode < 14; ++mode) {
        for (size_t n = 0; n <= 40; ++n) {
            for (int round = 0; round < 200; ++round) {
                auto pixel = [&] {
                    if (round % 3 == 0) {
                        uint32_t v = 0;
                        for (int c = 0; c < 4; ++c) {
                            static const uint8_t edges[] = {0, 1, 127, 128, 254, 255};
                            v |= uint32_t(edges[rng() % 6]) << (8 * c);
                        }
                        return v;
                    }
                    return uint32_t(rng());
                };
                std::vector<uint32_t> top(n + 2), cur(n + 1), a(n + 1, 0xAAAAAAAAu), b(n + 1, 0xAAAAAAAAu);
                for (auto& x : top) {
                    x = pixel();
                }
                for (auto& x : cur) {
                    x = pixel();
                }
                residuals(mode, cur.data() + 1, top.data() + 1, a.data(), n);
                residuals_plain(mode, cur.data() + 1, top.data() + 1, b.data(), n);
                ASSERT_EQ(a, b) << "mode " << mode << " n " << n << " round " << round;
            }
        }
    }
}
