//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// float16 and bfloat16 (sgcl/core/float16.h). The oracles:
//   - the compiler's _Float16 and __bf16 on arm64 (the processor's FCVT, IEEE
//     754's rounding to the nearest, ties to even): every bit pattern to
//     float; every float at or beside a halfway point of either format, and
//     every 7th float (every 1031st in Debug and under sanitizers), to both
//     formats; doubles to binary16;
//   - the definition worked out here: the two neighbours of a value found
//     by their bit patterns and the nearer taken, ties to the even one, the
//     distances exact (Sterbenz: neighbours within a factor of two);
//   - tests/numeric/float16_vectors.h (tools/float16_oracle.py, exact
//     rational arithmetic, its binary16 half checked against Swift's
//     Float16): the text of every value and the reading of texts at and
//     beside every halfway point.
#include <tests/numeric/common.h>
#include <tests/numeric/float16_vectors.h>
#include <sgcl/txt.h>
#include <sgcl/async.h>

#include <bit>
#include <cmath>
#include <random>

namespace {
    using namespace numeric_test;

#if defined(NDEBUG) && !defined(SGCL_ASAN) && !defined(SGCL_TSAN)
    constexpr uint64_t FloatStride = 7;     // every 7th float (all 2^32 took 40 s), and every halfway point below
#else
    constexpr uint64_t FloatStride = 1031;  // Debug and sanitizers
#endif

    bool is_nan16(uint16_t b) {
        return (b & 0x7c00) == 0x7c00 && (b & 0x3ff);
    }

    bool is_nanbf(uint16_t b) {
        return (b & 0x7f80) == 0x7f80 && (b & 0x7f);
    }

    // The format's value nearest to d by the definition: the neighbours by
    // their bit patterns (the order of the magnitudes is the order of the
    // patterns), the nearer one, ties to the even pattern; past the largest
    // finite value plus half its gap, infinity
    template<class H>
    uint16_t nearest(double d) {
        const uint16_t sign = std::signbit(d) ? 0x8000 : 0;
        const double a = std::fabs(d);
        const uint16_t inf = std::numeric_limits<H>::infinity().bits();
        const uint16_t top = std::numeric_limits<H>::max().bits();
        const double topv = float(H::from_bits(top));
        const double gap = topv - float(H::from_bits(uint16_t(top - 1)));
        if (a >= topv + gap / 2) {
            return uint16_t(sign | inf);   // a tie there goes to the even 2^(emax+1): infinity
        }
        uint16_t lo = 0;
        uint16_t hi = top;
        while (hi - lo > 1) {
            const auto mid = uint16_t((lo + hi) / 2);
            if (double(float(H::from_bits(mid))) <= a) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        const double below = float(H::from_bits(lo));
        const double above = float(H::from_bits(hi));
        if (a >= above) {
            return uint16_t(sign | hi);
        }
        const double dl = a - below;   // exact: below <= a < above <= 2 below (or both subnormal)
        const double du = above - a;
        const uint16_t r = dl < du ? lo : du < dl ? hi : (lo % 2 == 0 ? lo : hi);
        return uint16_t(sign | r);
    }

    std::string text_of(float16 h) {
        return std::string(std::string_view(to_string(h)));
    }

    std::string text_of(bfloat16 h) {
        return std::string(std::string_view(to_string(h)));
    }

    uint64_t fnv(uint64_t h, std::string_view s) {
        for (char c : s) {
            h ^= uint8_t(c);
            h *= 0x100000001b3ull;
        }
        return h;
    }
}

// The layout: two bytes, trivially copyable, frozen (DESIGN 571)
TEST(NumericFloat16, Layout) {
    static_assert(sizeof(float16) == 2 && alignof(float16) == 2);
    static_assert(sizeof(bfloat16) == 2 && alignof(bfloat16) == 2);
    static_assert(std::is_trivially_copyable_v<float16> && std::is_trivially_copyable_v<bfloat16>);
    static_assert(std::is_standard_layout_v<float16> && std::is_standard_layout_v<bfloat16>);
    static_assert(std::is_trivially_default_constructible_v<float16>);
    SUCCEED();
}

// Every binary16 to float against the processor's conversion and the
// portable form; every bfloat16 against __bf16 (the bits are the float's
// upper half)
TEST(NumericFloat16, EveryBitPatternToFloat) {
    for (uint32_t b = 0; b < 65536; ++b) {
        const auto bits = uint16_t(b);
        const float mine = float16::from_bits(bits);
        const float hw = float(std::bit_cast<_Float16>(bits));
        const float portable = sgcl::detail::binary16_to_float_portable(bits);
        ASSERT_EQ(std::bit_cast<uint32_t>(mine), std::bit_cast<uint32_t>(hw)) << std::hex << b;
        ASSERT_EQ(std::bit_cast<uint32_t>(portable), std::bit_cast<uint32_t>(hw)) << std::hex << b;
        const float bf = bfloat16::from_bits(bits);
        ASSERT_EQ(std::bit_cast<uint32_t>(bf), std::bit_cast<uint32_t>(float(std::bit_cast<__bf16>(bits)))) << std::hex << b;
        // widening is exact: back to the same bits (a NaN stays a NaN)
        if (!is_nan16(bits)) {
            ASSERT_EQ(float16(mine).bits(), bits) << std::hex << b;
        }
        if (!is_nanbf(bits)) {
            ASSERT_EQ(bfloat16(bf).bits(), bits) << std::hex << b;
        }
    }
}

// Every float (or every 257th) to both formats against the processor's
// rounding, the portable form, the exact rule through double, and the
// definition at the halfway points
TEST(NumericFloat16, FloatsRoundToNearestEven) {
    // the floats at the halfway points of both formats and one step to
    // either side (binary16's: the 13 bits it drops are 0x1000; bfloat16's:
    // the 16 bits are 0x8000), then a spread of all of them
    std::vector<uint32_t> floats;
    for (uint32_t high = 0; high < 0x80000; ++high) {
        const uint32_t mid = (high << 13) | 0x1000;
        floats.insert(floats.end(), {mid - 1, mid, mid + 1});
    }
    for (uint32_t high = 0; high < 0x10000; ++high) {
        const uint32_t mid = (high << 16) | 0x8000;
        floats.insert(floats.end(), {mid - 1, mid, mid + 1});
    }
    for (uint64_t u = 0; u < (uint64_t(1) << 32); u += FloatStride) {
        floats.push_back(uint32_t(u));
    }
    for (const uint32_t x : floats) {
        const float f = std::bit_cast<float>(x);
        const uint16_t hw = std::bit_cast<uint16_t>(static_cast<_Float16>(f));
        const uint16_t mine = float16(f).bits();
        ASSERT_EQ(mine, hw) << std::hex << x;
        ASSERT_EQ(sgcl::detail::float_to_binary16_portable(f), hw) << std::hex << x;
        if (!std::isnan(f)) {
            ASSERT_EQ(sgcl::detail::half_from_double<sgcl::detail::Binary16Format>(double(f)), hw) << std::hex << x;
        }
        const uint16_t bhw = std::bit_cast<uint16_t>(static_cast<__bf16>(f));
        const uint16_t bmine = bfloat16(f).bits();
        if (std::isnan(f)) {
            ASSERT_TRUE(is_nanbf(bmine)) << std::hex << x;
            ASSERT_EQ(bmine & 0x8000, x >> 16 & 0x8000) << std::hex << x;
        } else {
            ASSERT_EQ(bmine, bhw) << std::hex << x;
            ASSERT_EQ(sgcl::detail::half_from_double<sgcl::detail::BFloat16Format>(double(f)), bhw) << std::hex << x;
        }
    }
}

// A NaN stays a NaN, quiet, with the top of its payload and its sign
TEST(NumericFloat16, NaNPayloads) {
    const float qnan = std::bit_cast<float>(0x7fc12345u);
    const float snan = std::bit_cast<float>(0xff812345u);
    EXPECT_EQ(float16(qnan).bits(), 0x7e00 | ((0x7fc12345u >> 13) & 0x3ff));
    EXPECT_EQ(float16(snan).bits(), 0xfe00 | ((0xff812345u >> 13) & 0x3ff));
    EXPECT_EQ(bfloat16(qnan).bits(), 0x7fc1);
    EXPECT_EQ(bfloat16(snan).bits(), 0xffc1);
    EXPECT_TRUE(std::isnan(float(float16(std::numeric_limits<double>::quiet_NaN()))));
}

// Doubles round once to binary16 (never through float, which rounds twice:
// 1 + 2^-11 + 2^-40 is above the halfway point of 1 and its successor, and
// float drops the 2^-40, landing on the tie)
TEST(NumericFloat16, DoublesRoundOnce) {
    const double above_tie = 1.0 + 0x1p-11 + 0x1p-40;
    EXPECT_EQ(float16(above_tie).bits(), 0x3c01);
    EXPECT_EQ(float16(float(above_tie)).bits(), 0x3c00);   // the float rounded first: the tie, to even
    EXPECT_EQ(bfloat16(1.0 + 0x1p-8 + 0x1p-40).bits(), 0x3f81);
    std::mt19937_64 gen(611);
    for (int i = 0; i < 400000; ++i) {
        // values around every binade of both formats, and the halfway points with a nudge
        const double base = std::ldexp(1.0 + double(gen() % 4096) / 4096.0, int(gen() % 300) - 150);
        const double d = (gen() % 2 ? base : -base) * (1.0 + double(int64_t(gen() % 2001) - 1000) * 0x1p-45);
        ASSERT_EQ(float16(d).bits(), std::bit_cast<uint16_t>(static_cast<_Float16>(d))) << d;
        ASSERT_EQ(float16(d).bits(), nearest<float16>(d)) << d;
        ASSERT_EQ(bfloat16(d).bits(), nearest<bfloat16>(d)) << d;
    }
    for (uint32_t b = 0; b < 0x7c00; ++b) {
        // every halfway point of binary16, and either side of it
        const double lo = float16::from_bits(uint16_t(b));
        const double hi = b + 1 < 0x7c00 ? double(float16::from_bits(uint16_t(b + 1))) : 65536.0;
        const double mid = (lo + hi) / 2;
        for (double d : {mid, std::nextafter(mid, 0.0), std::nextafter(mid, 1e9)}) {
            ASSERT_EQ(float16(d).bits(), nearest<float16>(d)) << d;
            ASSERT_EQ(float16(-d).bits(), nearest<float16>(-d)) << d;
        }
    }
    for (uint32_t b = 0; b < 0x7f80; b += 3) {
        const double lo = bfloat16::from_bits(uint16_t(b));
        const double hi = b + 1 < 0x7f80 ? double(bfloat16::from_bits(uint16_t(b + 1))) : 0x1p128;
        const double mid = (lo + hi) / 2;
        for (double d : {mid, std::nextafter(mid, 0.0), std::nextafter(mid, 1e300)}) {
            ASSERT_EQ(bfloat16(d).bits(), nearest<bfloat16>(d)) << d;
        }
    }
}

// Integers: exact up to 2048 (binary16) and 256 (bfloat16), then rounded;
// one wider than double's 53 bits rounds once from its own value (the
// halfway case of bfloat16 decided by the integer, not by the double)
TEST(NumericFloat16, Integers) {
    for (int i = -70000; i <= 70000; ++i) {
        ASSERT_EQ(float16(i).bits(), nearest<float16>(double(i))) << i;
        ASSERT_EQ(bfloat16(i).bits(), nearest<bfloat16>(double(i))) << i;
    }
    EXPECT_EQ(float16(65519).bits(), 0x7bff);
    EXPECT_EQ(float16(65520).bits(), 0x7c00);
    // 2^63 + 2^55 is halfway between two bfloat16 values (2^63 and 2^63 +
    // 2^56); one more makes it above: double rounds both to the tie
    const uint64_t tie = (uint64_t(1) << 63) + (uint64_t(1) << 55);
    EXPECT_EQ(bfloat16(tie).bits(), 0x5f00);       // to even: 2^63
    EXPECT_EQ(bfloat16(tie + 1).bits(), 0x5f01);   // above the tie
    EXPECT_EQ(bfloat16(tie - 1).bits(), 0x5f00);
    EXPECT_EQ(bfloat16(UINT64_MAX).bits(), 0x5f80);   // 2^64
    EXPECT_EQ(bfloat16(INT64_MIN).bits(), 0xdf00);
    using u128 = unsigned __int128;
    EXPECT_EQ(bfloat16(~u128(0)).bits(), 0x7f80);     // 2^128 - 1: past the largest + half its gap
    EXPECT_EQ(float16(true).bits(), 0x3c00);
}

// The arithmetic: the correctly rounded result of the 16-bit operation, the
// exact one worked out in double (a sum, a difference and a product of two
// 16-bit values are exact in double; a quotient is rounded once to 53 bits,
// more than twice the format's digits plus two) and rounded by the processor
TEST(NumericFloat16, Arithmetic) {
    std::mt19937 gen(16);
    std::vector<uint16_t> values;
    for (uint16_t b : {0x0000, 0x8000, 0x0001, 0x03ff, 0x0400, 0x3c00, 0xbc00, 0x3c01, 0x7bff, 0xfbff, 0x7c00, 0xfc00, 0x7e00, 0x3555}) {
        values.push_back(b);
    }
    for (int i = 0; i < 1200; ++i) {
        values.push_back(uint16_t(gen()));
    }
    for (uint16_t a : values) {
        for (uint16_t b : values) {
            const float16 x = float16::from_bits(a);
            const float16 y = float16::from_bits(b);
            const double dx = float(x);
            const double dy = float(y);
            const auto expect = [](double d) { return std::bit_cast<uint16_t>(static_cast<_Float16>(d)); };
            const auto same = [](uint16_t got, uint16_t want) { return got == want || (is_nan16(got) && is_nan16(want)); };
            ASSERT_TRUE(same((x + y).bits(), expect(dx + dy))) << std::hex << a << " + " << b;
            ASSERT_TRUE(same((x - y).bits(), expect(dx - dy))) << std::hex << a << " - " << b;
            ASSERT_TRUE(same((x * y).bits(), expect(dx * dy))) << std::hex << a << " * " << b;
            ASSERT_TRUE(same((x / y).bits(), expect(dx / dy))) << std::hex << a << " / " << b;
            const bfloat16 p = bfloat16::from_bits(a);
            const bfloat16 q = bfloat16::from_bits(b);
            const auto bexpect = [](double d) { return std::isnan(d) ? uint16_t(0x7fc0) : nearest<bfloat16>(d); };
            const auto bsame = [](uint16_t got, uint16_t want) { return got == want || (is_nanbf(got) && is_nanbf(want)); };
            ASSERT_TRUE(bsame((p + q).bits(), bexpect(double(float(p)) + double(float(q))))) << std::hex << a << " + " << b;
            ASSERT_TRUE(bsame((p * q).bits(), bexpect(double(float(p)) * double(float(q))))) << std::hex << a << " * " << b;
            ASSERT_TRUE(bsame((p / q).bits(), bexpect(double(float(p)) / double(float(q))))) << std::hex << a << " / " << b;
        }
    }
}

// Mixed operands: an integer is made a 16-bit value first (as for
// std::float16_t); a float or a double gives a float or a double, and a
// compound assignment rounds that back
TEST(NumericFloat16, MixedOperands) {
    const float16 h(1.5);
    static_assert(std::is_same_v<decltype(h + 1), float16>);
    static_assert(std::is_same_v<decltype(2 * h), float16>);
    static_assert(std::is_same_v<decltype(h + 1.0f), float>);
    static_assert(std::is_same_v<decltype(h + 1.0), double>);
    static_assert(std::is_same_v<decltype(h + h), float16>);
    static_assert(std::is_same_v<decltype(bfloat16(1) + bfloat16(2)), bfloat16>);
    static_assert(!std::is_convertible_v<float, float16>);   // narrowing: explicit
    static_assert(std::is_convertible_v<float16, float> && std::is_convertible_v<float16, double>);
    EXPECT_EQ((h * 2).bits(), 0x4200);           // 3
    EXPECT_EQ((h + 70000).bits(), 0x7c00);       // 70000 is infinity in binary16, as std::float16_t(70000)
    float16 a(1);
    a += 0.1f;
    EXPECT_EQ(a.bits(), float16(1.0f + 0.1f).bits());
    a = float16(2048);
    ++a;   // 2049 is not a binary16: back to 2048 (to even)
    EXPECT_EQ(float(a), 2048.0f);
    a--;
    EXPECT_EQ(float(a), 2047.0f);
    EXPECT_EQ((-h).bits(), 0xbe00);
    EXPECT_EQ((-float16::from_bits(0x7e00)).bits(), 0xfe00);
    EXPECT_EQ((+h).bits(), h.bits());
}

// As floating-point values compare: -0 == +0, NaN equal to nothing and
// unordered with everything
TEST(NumericFloat16, Comparisons) {
    const float16 pz = float16::from_bits(0x0000);
    const float16 nz = float16::from_bits(0x8000);
    const float16 nan = std::numeric_limits<float16>::quiet_NaN();
    EXPECT_TRUE(pz == nz);
    EXPECT_FALSE(nan == nan);
    EXPECT_TRUE(nan != nan);
    EXPECT_EQ(nan <=> pz, std::partial_ordering::unordered);
    EXPECT_TRUE(float16(1) < float16(2));
    EXPECT_TRUE(float16(1) < 1.5f);
    EXPECT_TRUE(bfloat16(-1) < bfloat16(0));
    EXPECT_EQ(std::hash<float16>()(pz), std::hash<float16>()(nz));
    EXPECT_EQ(std::hash<bfloat16>()(bfloat16::from_bits(0)), std::hash<bfloat16>()(bfloat16::from_bits(0x8000)));
}

// numeric_limits from IEEE 754's binary16 (5 exponent bits, bias 15, 10
// fraction bits) and from bfloat16's layout (8, 127, 7), by hand
TEST(NumericFloat16, Limits) {
    using L = std::numeric_limits<float16>;
    EXPECT_EQ(float(L::max()), 65504.0f);
    EXPECT_EQ(float(L::min()), 0x1p-14f);
    EXPECT_EQ(float(L::denorm_min()), 0x1p-24f);
    EXPECT_EQ(float(L::epsilon()), 0x1p-10f);
    EXPECT_EQ(float(L::lowest()), -65504.0f);
    EXPECT_EQ(float(L::round_error()), 0.5f);
    EXPECT_TRUE(std::isinf(float(L::infinity())));
    EXPECT_TRUE(std::isnan(float(L::quiet_NaN())));
    EXPECT_TRUE(std::isnan(float(L::signaling_NaN())));
    EXPECT_EQ(L::digits, 11);
    EXPECT_EQ(L::max_digits10, 5);
    EXPECT_EQ(std::ldexp(1.0, L::max_exponent - 1), 32768.0);   // the largest power of two below the maximum
    using B = std::numeric_limits<bfloat16>;
    EXPECT_EQ(float(B::max()), std::bit_cast<float>(0x7f7f0000u));
    EXPECT_EQ(float(B::min()), std::numeric_limits<float>::min());
    EXPECT_EQ(float(B::denorm_min()), 0x1p-133f);
    EXPECT_EQ(float(B::epsilon()), 0x1p-7f);
    EXPECT_EQ(B::digits, 8);
    EXPECT_EQ(B::max_digits10, 4);
    EXPECT_EQ(B::min_exponent, std::numeric_limits<float>::min_exponent);
    EXPECT_EQ(B::max_exponent, std::numeric_limits<float>::max_exponent);
}

// The text of every value of both formats against the oracle's digest
// (the definition, the binary16 half checked against Swift), and its
// samples one by one; each text reads back as the value
TEST(NumericFloat16, TextOfEveryValue) {
    uint64_t h16 = 0xcbf29ce484222325ull;
    uint64_t hbf = 0xcbf29ce484222325ull;
    char hex[8];
    for (uint32_t b = 0; b < 65536; ++b) {
        const auto bits = uint16_t(b);
        std::snprintf(hex, sizeof hex, "%04x", b);
        if ((bits & 0x7c00) != 0x7c00) {
            const std::string t = text_of(float16::from_bits(bits));
            h16 = fnv(fnv(fnv(fnv(h16, hex), ":"), t), "\n");
            auto back = parse<float16>(t);
            ASSERT_TRUE(back.has_value()) << t;
            ASSERT_EQ(back->bits(), (bits & 0x7fff) ? bits : bits) << t;
        }
        if ((bits & 0x7f80) != 0x7f80) {
            const std::string t = text_of(bfloat16::from_bits(bits));
            hbf = fnv(fnv(fnv(fnv(hbf, hex), ":"), t), "\n");
            auto back = parse<bfloat16>(t);
            ASSERT_TRUE(back.has_value()) << t;
            ASSERT_EQ(back->bits(), bits) << t;
        }
    }
    for (const auto& v : float16_vectors::binary16_text) {
        EXPECT_EQ(text_of(float16::from_bits(v.bits)), v.text) << std::hex << v.bits;
    }
    for (const auto& v : float16_vectors::bfloat16_text) {
        EXPECT_EQ(text_of(bfloat16::from_bits(v.bits)), v.text) << std::hex << v.bits;
    }
    EXPECT_EQ(h16, float16_vectors::binary16_digest);
    EXPECT_EQ(hbf, float16_vectors::bfloat16_digest);
}

TEST(NumericFloat16, TextOfSpecialValues) {
    EXPECT_EQ(text_of(std::numeric_limits<float16>::infinity()), "inf");
    EXPECT_EQ(text_of(-std::numeric_limits<float16>::infinity()), "-inf");
    EXPECT_EQ(text_of(std::numeric_limits<float16>::quiet_NaN()), "nan");
    EXPECT_EQ(text_of(-std::numeric_limits<bfloat16>::quiet_NaN()), "-nan");
    EXPECT_EQ(text_of(float16::from_bits(0x8000)), "-0");
    EXPECT_EQ(text_of(float16(0.1)), "0.1");
    EXPECT_EQ(text_of(float16(65504)), "65504");
    EXPECT_EQ(text_of(float16::from_bits(1)), "6e-08");
    EXPECT_EQ(text_of(bfloat16(1e10)), "1e+10");
}

// Reading: the texts at and beside every 97th halfway point against the
// definition (exact rational arithmetic in the oracle); out of range past
// the largest value and for a nonzero value that rounds to zero
TEST(NumericFloat16, ReadingRoundsOnceFromTheDecimal) {
    for (const auto& r : float16_vectors::reads) {
        auto a = parse<float16>(r.text);
        if (r.binary16 < 0) {
            ASSERT_FALSE(a.has_value()) << r.text;
            ASSERT_EQ(a.error().why(), number_error::reason::out_of_range) << r.text;
        } else {
            ASSERT_TRUE(a.has_value()) << r.text;
            ASSERT_EQ(a->bits(), r.binary16) << r.text;
        }
        auto b = parse<bfloat16>(r.text);
        if (r.bfloat16 < 0) {
            ASSERT_FALSE(b.has_value()) << r.text;
            ASSERT_EQ(b.error().why(), number_error::reason::out_of_range) << r.text;
        } else {
            ASSERT_TRUE(b.has_value()) << r.text;
            ASSERT_EQ(b->bits(), r.bfloat16) << r.text;
        }
    }
}

// The errors as parse<double> gives them (number_error's reason and offset)
TEST(NumericFloat16, ReadingErrors) {
    const auto why = [](std::string_view t) { return parse<float16>(t).error().why(); };
    EXPECT_EQ(why(""), number_error::reason::empty);
    EXPECT_EQ(why("abc"), number_error::reason::not_a_number);
    EXPECT_EQ(why(" 1"), number_error::reason::not_a_number);
    EXPECT_EQ(why("+1"), number_error::reason::not_a_number);
    EXPECT_EQ(why("1.5x"), number_error::reason::trailing);
    EXPECT_EQ(parse<float16>("1.5x").error().offset(), 3u);
    EXPECT_EQ(why("70000"), number_error::reason::out_of_range);
    EXPECT_EQ(why("1e-9"), number_error::reason::out_of_range);
    EXPECT_EQ(why("1e-400"), number_error::reason::out_of_range);
    EXPECT_EQ(parse<bfloat16>("1e39").error().why(), number_error::reason::out_of_range);
    EXPECT_EQ(parse<float16>("inf")->bits(), 0x7c00);
    EXPECT_EQ(parse<float16>("-infinity")->bits(), 0xfc00);
    EXPECT_TRUE(std::isnan(float(*parse<float16>("nan"))));
    EXPECT_EQ(parse<float16>("0e999999")->bits(), 0x0000);
    EXPECT_EQ(parse<float16>("-0")->bits(), 0x8000);
}

// A literal constructs (DESIGN 234): bad_expected_access<number_error> for
// a bad one
TEST(NumericFloat16, ConstructedFromText) {
    EXPECT_EQ(float16(string("0.5")).bits(), 0x3800);
    EXPECT_EQ(bfloat16(string("-2")).bits(), 0xc000);
    EXPECT_THROW(float16(string("half")), bad_expected_access<number_error>);
    EXPECT_THROW(bfloat16(string("1e40")), bad_expected_access<number_error>);
}

// txt::format: {} is to_string's text; a form or a precision writes the float
TEST(NumericFloat16, Format) {
    EXPECT_EQ(txt::format("{}", float16(0.1)), "0.1");
    EXPECT_EQ(txt::format("{} {}", float16(-1.5), bfloat16(3)), "-1.5 3");
    EXPECT_EQ(txt::format("{:.3f}", float16(0.1)), "0.100");
    EXPECT_EQ(txt::format("{:e}", float16(1)), "1.000000e+00");
    EXPECT_EQ(txt::format("{:>6}", float16(0.5)), "   0.5");
    EXPECT_EQ(txt::format("{:+}", float16(2)), "+2");
    EXPECT_EQ(txt::format("{:<5}|", float16(-1)), "-1   |");
}

// Many values at once: the scalar conversion's bits for every element, on
// 1 MB of mixed values (every pattern, then random floats of every
// magnitude and the halfway points) and on every length 0 to 33 (the tail
// after the vector steps)
TEST(NumericFloat16, BulkConvert) {
    std::mt19937 gen(32);
    const size_t n = 1 << 18;   // 2^18 floats: 1 MB
    vector<float> floats(n);
    for (size_t i = 0; i < n; ++i) {
        const uint32_t r = gen();
        switch (i % 4) {
            case 0: floats[i] = std::bit_cast<float>(r); break;                                         // any bits: NaNs, infinities, subnormals
            case 1: floats[i] = float(float16::from_bits(uint16_t(r))) + float(r & 1) * 0x1p-25f; break;   // near binary16 values
            case 2: floats[i] = std::ldexp(float(r % 1000) / 999.0f, int(r % 60) - 30); break;
            default: floats[i] = std::bit_cast<float>((r & 0xffff0000u) | 0x8000u); break;               // bfloat16 halfway points
        }
    }
    vector<float16> halves(n);
    vector<bfloat16> brains(n);
    convert(floats, halves);
    convert(floats, brains);
    for (size_t i = 0; i < n; ++i) {
        ASSERT_EQ(halves[i].bits(), float16(floats[i]).bits()) << i;
        ASSERT_EQ(brains[i].bits(), bfloat16(floats[i]).bits()) << i;
    }
    vector<float> back(n);
    convert(halves, back);
    for (size_t i = 0; i < n; ++i) {
        ASSERT_EQ(std::bit_cast<uint32_t>(back[i]), std::bit_cast<uint32_t>(float(halves[i]))) << i;
    }
    convert(brains, back);
    for (size_t i = 0; i < n; ++i) {
        ASSERT_EQ(std::bit_cast<uint32_t>(back[i]), std::bit_cast<uint32_t>(float(brains[i]))) << i;
    }
    for (size_t len = 0; len <= 33; ++len) {
        vector<float> f(floats.begin(), floats.begin() + ptrdiff_t(len));
        vector<float16> h(len);
        vector<bfloat16> b(len);
        convert(f, h);
        convert(f, b);
        for (size_t i = 0; i < len; ++i) {
            ASSERT_EQ(h[i].bits(), float16(f[i]).bits());
            ASSERT_EQ(b[i].bits(), bfloat16(f[i]).bits());
        }
    }
}

TEST(NumericFloat16, BulkConvertRefusesOtherSizes) {
    vector<float> f(3);
    vector<float16> h(4);
    vector<bfloat16> b(2);
    EXPECT_THROW(convert(f, h), length_error);
    EXPECT_THROW(convert(h, f), length_error);
    EXPECT_THROW(convert(f, b), length_error);
    EXPECT_THROW(convert(b, f), length_error);
    vector<float> none;
    vector<float16> nothing;
    convert(none, nothing);   // empty to empty: nothing to do
    SUCCEED();
}

// constexpr: the conversions and the operators in constant evaluation (the
// portable forms)
TEST(NumericFloat16, ConstantEvaluation) {
    static_assert(float16(1.5).bits() == 0x3e00);
    static_assert(float16(0.1f).bits() == 0x2e66);
    static_assert(float(float16::from_bits(0x3c00)) == 1.0f);
    static_assert((float16(1) + float16(2)).bits() == 0x4200);
    static_assert(bfloat16(1.0f).bits() == 0x3f80);
    static_assert(float16(65520.0).bits() == 0x7c00);
    SUCCEED();
}

// --- a program's coroutine resumed on another stack (DESIGN 823) -------------
namespace {
    using namespace sgcl::async;

    // The shape of NetIp_Tests.TextMadeInACoroutineResumedOnAnotherStack
    // (tests/net/ip.cpp): an object named at the top of a coroutine's loop,
    // the wait at its bottom
    struct NamedHalf {
        float16 h;
        bfloat16 b;
        std::atomic<int> state = 0;   // 2: late, 3: taken

        SGCL_INLINE_HOT sgcl::string describe() const noexcept {
            return to_string(h) + " " + to_string(b);
        }

        SGCL_INLINE_HOT optional<sgcl::string> check() const noexcept {
            if (state.load() == 2) {
                return sgcl::string("late ") + describe();
            }
            return nullopt;
        }

        SGCL_NOINLINE sgcl::string taken() const noexcept {
            return state.load() == 3 ? sgcl::string("taken") : sgcl::string();
        }
    };

    task<sgcl::string> name_half_after_wait(tracked_ptr<const NamedHalf> n, event ready) {
        for (;;) {
            if (auto e = n->check()) {
                co_return *e;
            }
            sgcl::string got = n->taken();
            if (!got.empty()) {
                co_return got;
            }
            co_await ready;
        }
    }

    // The coroutine's first run to its wait, by hand, in a deep frame below
    // the test's: whatever that run left in the frame about its stack is an
    // address there
    SGCL_NOINLINE void first_run_deep(task<sgcl::string>& t) {
        volatile char pad[32 * 1024];
        pad[0] = 0;
        t.resume();
        pad[sizeof(pad) - 1] = 0;
    }

    // That region of the stack written over with a byte no text holds
    SGCL_NOINLINE void scribble_stack() {
        volatile char pad[64 * 1024];
        for (size_t i = 0; i < sizeof(pad); ++i) {
            pad[i] = char(0xA5);
        }
    }
}

// A program's coroutine names a float16 and a bfloat16 after a wait it was
// resumed from on another stack. With to_string inline in float16.h (its
// buffer on the caller's stack), clang (Homebrew 23.1.2, Apple 21; -O2 and
// -O3) kept the buffer's address of the first run in the frame and made the
// string from there after the resume (LLVM issue 236815): the text was
// the bytes of the first stack. Out of line (DESIGN 823), the buffer is on
// the stack of each call. The texts: "0.1" is to_string's page, 1.5 is exact
// in bfloat16
TEST(NumericFloat16, TextMadeInACoroutineResumedOnAnotherStack) {
    tracked_ptr<NamedHalf> n = make_tracked<NamedHalf>();
    n->h = float16(0.1);
    n->b = bfloat16(1.5);
    sgcl::async::event ready;
    auto t = name_half_after_wait(n, ready);
    first_run_deep(t);
    ASSERT_FALSE(t.done());   // waiting: the event is not set
    scribble_stack();
    n->state = 2;
    ready.set();
    auto& got = t.wait();
    EXPECT_EQ(std::string(got.data(), got.size()), "late 0.1 1.5");
}
