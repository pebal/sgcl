//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// checked_add, _sub, _mul, _div and checked_cast (sgcl/core/utility.h, the
// library's own): every pair of 8-bit operands, every 16-bit value against
// the edges and a spread of others, and the edges of the wider types, against the exact result in __int128: the result when T
// holds it, nullopt when not; division by zero and MIN / -1 nullopt.
// checked_cast of floating values against the rule worked out by hand: the
// value truncated toward zero, nullopt when that is outside R, for an
// infinity and for NaN.
#include <tests/numeric/common.h>

#include <cmath>

using namespace numeric_test;

namespace {
    template<class T>
    optional<T> fit(i128 v) {
        return v < low<T>() || v > high<T>() ? nullopt : optional<T>(T(v));
    }

    template<class T>
    void check_pair(T x, T y) {
        ASSERT_EQ(checked_add(x, y), fit<T>(i128(x) + i128(y))) << text(i128(x)) << " + " << text(i128(y));
        ASSERT_EQ(checked_sub(x, y), fit<T>(i128(x) - i128(y))) << text(i128(x)) << " - " << text(i128(y));
        ASSERT_EQ(checked_mul(x, y), fit<T>(product(x, y))) << text(i128(x)) << " * " << text(i128(y));
        ASSERT_EQ(checked_div(x, y), y == 0 ? nullopt : fit<T>(i128(x) / i128(y))) << text(i128(x)) << " / " << text(i128(y));
    }

    template<class T>
    void every_pair() {
        for (i128 a = low<T>(); a <= high<T>(); ++a) {
            for (i128 b = low<T>(); b <= high<T>(); ++b) {
                check_pair(T(a), T(b));
            }
        }
    }

    // Every value of a 16-bit T against the edges and a spread of others
    // on either side (all 2^32 pairs take minutes)
    template<class T>
    void every_value_against_edges() {
        std::vector<T> others = edges<T>();
        for (i128 v = low<T>(); v <= high<T>(); v += 997) {
            others.push_back(T(v));
        }
        for (i128 a = low<T>(); a <= high<T>(); ++a) {
            for (T b : others) {
                check_pair(T(a), b);
                check_pair(b, T(a));
            }
        }
    }

    template<class T>
    void edge_pairs() {
        for (T a : edges<T>()) {
            for (T b : edges<T>()) {
                check_pair(a, b);
            }
        }
    }

    template<class R, class T>
    void integer_casts() {
        for (T x : edges<T>()) {
            ASSERT_EQ(checked_cast<R>(x), fit<R>(i128(x))) << text(i128(x));
        }
    }

    // A floating x: its integer part (trunc) when R holds it; the bounds
    // compared as exact powers of two (ldexp), the comparison exact
    template<class R, class F>
    optional<R> floating_fit(F x) {
        if (!std::isfinite(x)) {
            return nullopt;
        }
        const F t = std::trunc(x);
        const F top = std::ldexp(F(1), std::numeric_limits<R>::digits);   // 2^digits: past R's maximum
        const F bottom = std::is_signed_v<R> ? -top : F(0);
        if (t < bottom || t >= top) {
            return nullopt;
        }
        return R(t);
    }

    template<class R, class F>
    void floating_casts() {
        std::vector<F> values = {F(0), F(-0.0), F(0.5), F(-0.5), F(-0.999), F(1), F(-1), F(2.5), F(-2.5), F(127.9), F(128), F(-128.5), F(-129),
                                 F(255.5), F(256), F(32767.5), F(65535.9), F(65536), std::numeric_limits<F>::infinity(),
                                 -std::numeric_limits<F>::infinity(), std::numeric_limits<F>::quiet_NaN(), std::numeric_limits<F>::max(),
                                 std::numeric_limits<F>::lowest(), std::numeric_limits<F>::denorm_min()};
        for (int e : {31, 32, 53, 63, 64}) {
            const F p = std::ldexp(F(1), e);
            values.insert(values.end(), {p, -p, std::nextafter(p, F(0)), -std::nextafter(p, F(0)), std::nextafter(p, F(2) * p), -std::nextafter(p, F(2) * p)});
        }
        for (F x : values) {
            ASSERT_EQ(checked_cast<R>(x), (floating_fit<R, F>(x))) << double(x);
        }
    }

    template<class R>
    void casts_into() {
        integer_casts<R, int8_t>();
        integer_casts<R, uint8_t>();
        integer_casts<R, int16_t>();
        integer_casts<R, uint16_t>();
        integer_casts<R, int32_t>();
        integer_casts<R, uint32_t>();
        integer_casts<R, int64_t>();
        integer_casts<R, uint64_t>();
        floating_casts<R, float>();
        floating_casts<R, double>();
        floating_casts<R, long double>();
    }
}

TEST(NumericChecked, Every8BitPair) {
    every_pair<int8_t>();
    every_pair<uint8_t>();
}

TEST(NumericChecked, Every16BitValue) {
    every_value_against_edges<int16_t>();
    every_value_against_edges<uint16_t>();
}

TEST(NumericChecked, EdgesOfWiderTypes) {
    edge_pairs<int32_t>();
    edge_pairs<uint32_t>();
    edge_pairs<int64_t>();
    edge_pairs<uint64_t>();
}

TEST(NumericChecked, Casts) {
    casts_into<int8_t>();
    casts_into<uint8_t>();
    casts_into<int16_t>();
    casts_into<uint16_t>();
    casts_into<int32_t>();
    casts_into<uint32_t>();
    casts_into<int64_t>();
    casts_into<uint64_t>();
}

// The boundaries by hand: the first value past each limit is refused
TEST(NumericChecked, Boundaries) {
    EXPECT_EQ(checked_add<uint8_t>(255, 0), uint8_t(255));
    EXPECT_EQ(checked_add<uint8_t>(255, 1), nullopt);
    EXPECT_EQ(checked_sub<int8_t>(-128, 0), int8_t(-128));
    EXPECT_EQ(checked_sub<int8_t>(-128, 1), nullopt);
    EXPECT_EQ(checked_mul<int32_t>(46341, 46340), int32_t(2147441940));
    EXPECT_EQ(checked_mul<int32_t>(46341, 46341), nullopt);
    EXPECT_EQ(checked_div<int64_t>(INT64_MIN, -1), nullopt);
    EXPECT_EQ(checked_div<int64_t>(INT64_MIN, 1), INT64_MIN);
    EXPECT_EQ(checked_div<uint32_t>(7, 0), nullopt);
    EXPECT_EQ(checked_cast<int8_t>(127.99), int8_t(127));
    EXPECT_EQ(checked_cast<int8_t>(128.0), nullopt);
    EXPECT_EQ(checked_cast<int8_t>(-128.99), int8_t(-128));
    EXPECT_EQ(checked_cast<int8_t>(-129.0), nullopt);
    EXPECT_EQ(checked_cast<uint8_t>(-0.99), uint8_t(0));
    EXPECT_EQ(checked_cast<uint8_t>(-1.0), nullopt);
    EXPECT_EQ(checked_cast<int64_t>(9223372036854775807.0), nullopt);   // 2^63 exactly
    EXPECT_EQ(checked_cast<int64_t>(-9223372036854775808.0), INT64_MIN);
}

TEST(NumericChecked, ConstantEvaluation) {
    static_assert(*checked_add<int8_t>(100, 27) == 127);
    static_assert(!checked_add<int8_t>(100, 28));
    static_assert(!checked_div(1, 0));
    static_assert(*checked_cast<int>(2.5) == 2);
    static_assert(!checked_cast<unsigned>(-1));
    SUCCEED();
}
