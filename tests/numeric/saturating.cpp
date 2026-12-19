//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// saturating_add, _sub, _mul, _div and saturating_cast (C++26
// [numeric.sat], sgcl/core/utility.h): every pair of 8-bit operands, every
// 16-bit value against the edges and a spread of others, the edges of the
// 32-, 64- and 128-bit types, against the exact result in __int128 clamped
// to T (the wording: "the largest or smallest representable value of type
// T, whichever is closer"); and, in tests_numeric26_own, against the
// standard's functions on the same input.
#include <tests/numeric/common.h>

using namespace numeric_test;

namespace {
    template<class T>
    void check_pair(T x, T y) {
        ASSERT_EQ(saturating_add(x, y), clamp_exact<T>(i128(x) + i128(y))) << text(i128(x)) << " + " << text(i128(y));
        ASSERT_EQ(saturating_sub(x, y), clamp_exact<T>(i128(x) - i128(y))) << text(i128(x)) << " - " << text(i128(y));
        ASSERT_EQ(saturating_mul(x, y), clamp_exact<T>(product(x, y))) << text(i128(x)) << " * " << text(i128(y));
        if (y != 0) {
            // C++ division truncates toward zero: so does __int128's
            ASSERT_EQ(saturating_div(x, y), clamp_exact<T>(i128(x) / i128(y))) << text(i128(x)) << " / " << text(i128(y));
        }
#if SGCL_NUMERIC_ORACLE && defined(__cpp_lib_saturation_arithmetic)
#if __cpp_lib_saturation_arithmetic >= 202603L
        ASSERT_EQ(saturating_add(x, y), std::saturating_add(x, y));
        ASSERT_EQ(saturating_sub(x, y), std::saturating_sub(x, y));
        ASSERT_EQ(saturating_mul(x, y), std::saturating_mul(x, y));
        if (y != 0) {
            ASSERT_EQ(saturating_div(x, y), std::saturating_div(x, y));
        }
#else
        ASSERT_EQ(saturating_add(x, y), std::add_sat(x, y));
        ASSERT_EQ(saturating_sub(x, y), std::sub_sat(x, y));
        ASSERT_EQ(saturating_mul(x, y), std::mul_sat(x, y));
        if (y != 0) {
            ASSERT_EQ(saturating_div(x, y), std::div_sat(x, y));
        }
#endif
#endif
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
    void casts() {
        for (T x : edges<T>()) {
            ASSERT_EQ(saturating_cast<R>(x), clamp_exact<R>(i128(x))) << text(i128(x));
#if SGCL_NUMERIC_ORACLE && defined(__cpp_lib_saturation_arithmetic)
#if __cpp_lib_saturation_arithmetic >= 202603L
            ASSERT_EQ(saturating_cast<R>(x), std::saturating_cast<R>(x));
#else
            ASSERT_EQ(saturating_cast<R>(x), std::saturate_cast<R>(x));
#endif
#endif
        }
    }

    template<class R>
    void casts_from_all() {
        casts<R, int8_t>();
        casts<R, uint8_t>();
        casts<R, int16_t>();
        casts<R, uint16_t>();
        casts<R, int32_t>();
        casts<R, uint32_t>();
        casts<R, int64_t>();
        casts<R, uint64_t>();
        casts<R, long long>();
        casts<R, unsigned long long>();
    }
}

TEST(NumericSaturating, Every8BitPair) {
    every_pair<int8_t>();
    every_pair<uint8_t>();
    every_pair<signed char>();
    every_pair<unsigned char>();
}

TEST(NumericSaturating, Every16BitValue) {
    every_value_against_edges<int16_t>();
    every_value_against_edges<uint16_t>();
}

TEST(NumericSaturating, EdgesOfWiderTypes) {
    edge_pairs<int32_t>();
    edge_pairs<uint32_t>();
    edge_pairs<int64_t>();
    edge_pairs<uint64_t>();
    edge_pairs<long>();
    edge_pairs<unsigned long>();
    edge_pairs<long long>();
    edge_pairs<unsigned long long>();
}

// The 128-bit types against the clamp worked out by hand at their edges
// (no wider type to compute in): MAX + 1 and MIN - 1 saturate, MIN / -1 is
// MAX, MAX * 2 is MAX, MIN * -1 is MAX
TEST(NumericSaturating, Edges128) {
    using u128 = unsigned __int128;
    constexpr i128 max = i128(~u128(0) >> 1);
    constexpr i128 min = -max - 1;
    EXPECT_TRUE(saturating_add(max, i128(1)) == max);
    EXPECT_TRUE(saturating_add(min, i128(-1)) == min);
    EXPECT_TRUE(saturating_add(max, min) == i128(-1));
    EXPECT_TRUE(saturating_sub(min, i128(1)) == min);
    EXPECT_TRUE(saturating_sub(i128(0), min) == max);
    EXPECT_TRUE(saturating_mul(max, i128(2)) == max);
    EXPECT_TRUE(saturating_mul(min, i128(-1)) == max);
    EXPECT_TRUE(saturating_mul(min, i128(2)) == min);
    EXPECT_TRUE(saturating_div(min, i128(-1)) == max);
    EXPECT_TRUE(saturating_add(~u128(0), u128(1)) == ~u128(0));
    EXPECT_TRUE(saturating_sub(u128(0), u128(1)) == u128(0));
    EXPECT_TRUE(saturating_cast<int64_t>(max) == INT64_MAX);
    EXPECT_TRUE(saturating_cast<uint64_t>(min) == 0);
    EXPECT_TRUE(saturating_cast<i128>(~u128(0)) == max);
    EXPECT_TRUE(saturating_cast<u128>(i128(-5)) == u128(0));
}

TEST(NumericSaturating, CastsBetweenEveryPairOfTypes) {
    casts_from_all<int8_t>();
    casts_from_all<uint8_t>();
    casts_from_all<int16_t>();
    casts_from_all<uint16_t>();
    casts_from_all<int32_t>();
    casts_from_all<uint32_t>();
    casts_from_all<int64_t>();
    casts_from_all<uint64_t>();
}

// constexpr, as the standard's: the values by hand from the wording
TEST(NumericSaturating, ConstantEvaluation) {
    static_assert(saturating_add<int8_t>(100, 100) == 127);
    static_assert(saturating_add<int8_t>(-100, -100) == -128);
    static_assert(saturating_sub<uint8_t>(3, 5) == 0);
    static_assert(saturating_mul<int16_t>(-300, 300) == -32768);
    static_assert(saturating_div<int32_t>(INT32_MIN, -1) == INT32_MAX);
    static_assert(saturating_div<int32_t>(-7, 2) == -3);
    static_assert(saturating_cast<uint8_t>(-1) == 0);
    static_assert(saturating_cast<int8_t>(200u) == 127);
    static_assert(saturating_cast<int16_t>(int64_t(-70000)) == -32768);
    SUCCEED();
}

namespace {
    template<class A, class B>
    concept CanAdd = requires(A a, B b) { saturating_add(a, b); };

    template<class R, class T>
    concept CanCast = requires(T x) { saturating_cast<R>(x); };
}

// Only signed and unsigned integer types: not bool, not the characters
// (a constraint, as the standard's: the call is not viable)
TEST(NumericSaturating, OnlyIntegerTypes) {
    static_assert(!CanAdd<bool, bool>);
    static_assert(!CanAdd<char, char>);
    static_assert(!CanAdd<char8_t, char8_t>);
    static_assert(!CanAdd<double, double>);
    static_assert(!CanCast<bool, int>);
    static_assert(!CanCast<int, double>);
    static_assert(CanAdd<int, int>);
    static_assert(CanCast<int8_t, long>);
    SUCCEED();
}

// Same-type operands only: no silent promotion (deduction fails)
TEST(NumericSaturating, SameTypeOperands) {
    static_assert(!CanAdd<int8_t, int>);
    static_assert(requires { saturating_add<int8_t>(1, 2); });
    SUCCEED();
}

#if !defined(NDEBUG) && !defined(SGCL_NUMERIC_STD_SATURATING)
// y == 0 is a precondition: Debug stops on it
TEST(NumericSaturatingDeathTest, DivisionByZeroAssertsInDebug) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    volatile int zero = 0;
    EXPECT_DEATH((void)saturating_div(1, int(zero)), "division by zero");
}
#endif
