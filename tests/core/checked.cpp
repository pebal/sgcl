//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// detail/checked.h (DESIGN 540, groups a and n): fits<T> at the edges of
// every integer type and for doubles (NaN, the infinities, 2^63, -2^63);
// checked_add, checked_sub and checked_mul at the overflow edges and with
// operands of other types than the result; IngressReserve: never more than
// declared, never more than arrived·ratio + slack, growth by doubling to
// declared, and the saturation of the products past 2^64.
#include <tests/types.h>
#include <sgcl/core/detail/checked.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

using sgcl::detail::checked_add;
using sgcl::detail::checked_mul;
using sgcl::detail::checked_sub;
using sgcl::detail::fits;
using sgcl::detail::IngressReserve;
using sgcl::detail::IngressSlack;

TEST(DetailChecked, FitsIntegers) {
    EXPECT_TRUE(fits<uint16_t>(0));
    EXPECT_TRUE(fits<uint16_t>(65535));
    EXPECT_FALSE(fits<uint16_t>(65536));
    EXPECT_FALSE(fits<uint16_t>(-1));
    EXPECT_FALSE(fits<uint16_t>(size_t(1) << 40));
    EXPECT_TRUE(fits<int8_t>(-128));
    EXPECT_TRUE(fits<int8_t>(127));
    EXPECT_FALSE(fits<int8_t>(128));
    EXPECT_FALSE(fits<int8_t>(-129));
    EXPECT_FALSE(fits<int8_t>(uint8_t(200)));     // unsigned into signed
    EXPECT_TRUE(fits<uint8_t>(int8_t(5)));        // signed into unsigned
    EXPECT_FALSE(fits<uint8_t>(int8_t(-1)));
    EXPECT_TRUE(fits<int64_t>(std::numeric_limits<int64_t>::min()));
    EXPECT_TRUE(fits<int64_t>(uint64_t(INT64_MAX)));
    EXPECT_FALSE(fits<int64_t>(uint64_t(INT64_MAX) + 1));
    EXPECT_TRUE(fits<uint64_t>(uint64_t(UINT64_MAX)));
    EXPECT_FALSE(fits<uint64_t>(int64_t(-1)));
    EXPECT_TRUE(fits<uint64_t>(INT64_MAX));
    EXPECT_FALSE(fits<uint32_t>(uint64_t(UINT32_MAX) + 1));
    EXPECT_TRUE(fits<uint32_t>(uint64_t(UINT32_MAX)));
    EXPECT_TRUE(fits<int>(true));
    static_assert(fits<uint16_t>(65535) && !fits<uint16_t>(65536));
    static_assert(noexcept(fits<int>(1L)));
}

TEST(DetailChecked, FitsDoubles) {
    const double two63 = 9223372036854775808.0;   // 2^63
    EXPECT_TRUE(fits<int64_t>(0.0));
    EXPECT_TRUE(fits<int64_t>(-two63));            // INT64_MIN exactly
    EXPECT_FALSE(fits<int64_t>(two63));            // one past INT64_MAX
    EXPECT_TRUE(fits<int64_t>(std::nextafter(two63, 0.0)));
    EXPECT_FALSE(fits<int64_t>(std::nextafter(-two63, -1e300)));
    EXPECT_FALSE(fits<int64_t>(std::numeric_limits<double>::quiet_NaN()));
    EXPECT_FALSE(fits<int64_t>(std::numeric_limits<double>::infinity()));
    EXPECT_FALSE(fits<int64_t>(-std::numeric_limits<double>::infinity()));
    EXPECT_TRUE(fits<uint64_t>(18446744073709549568.0));   // the largest double below 2^64
    EXPECT_FALSE(fits<uint64_t>(18446744073709551616.0));  // 2^64
    EXPECT_FALSE(fits<uint64_t>(-1.0));
    EXPECT_TRUE(fits<uint64_t>(-0.5));                      // truncates to 0
    EXPECT_TRUE(fits<int>(2.5));
    EXPECT_TRUE(fits<int8_t>(127.9));
    EXPECT_FALSE(fits<int8_t>(128.0));
    EXPECT_TRUE(fits<int8_t>(-128.0));
    EXPECT_FALSE(fits<int8_t>(-128.5));                     // refused, though it truncates to -128
    EXPECT_TRUE(fits<int32_t>(2147483647.0f - 128.0f));
    EXPECT_FALSE(fits<int32_t>(2147483648.0f));
    EXPECT_FALSE(fits<uint16_t>(std::numeric_limits<float>::quiet_NaN()));
}

TEST(DetailChecked, AddSubMul) {
    uint32_t u32 = 0;
    EXPECT_TRUE(checked_add(UINT32_MAX - 1, 1u, u32));
    EXPECT_EQ(u32, UINT32_MAX);
    EXPECT_FALSE(checked_add(UINT32_MAX, 1u, u32));
    EXPECT_TRUE(checked_sub(1u, 1u, u32));
    EXPECT_EQ(u32, 0u);
    EXPECT_FALSE(checked_sub(0u, 1u, u32));
    int64_t i64 = 0;
    EXPECT_FALSE(checked_sub(INT64_MIN, 1, i64));     // time 4: *p - 1 at INT64_MIN
    EXPECT_TRUE(checked_sub(INT64_MIN + 1, 1, i64));
    EXPECT_EQ(i64, INT64_MIN);
    EXPECT_FALSE(checked_add(INT64_MAX, 1, i64));
    EXPECT_FALSE(checked_mul(INT64_MIN, -1, i64));
    EXPECT_TRUE(checked_mul(INT64_MIN, 1, i64));
    // operands narrower than the result: the product in the result's type
    size_t bytes = 0;
    EXPECT_TRUE(checked_mul(uint32_t(65536), uint32_t(65536), bytes));
    EXPECT_EQ(bytes, size_t(1) << 32);
    uint32_t narrow = 0;
    EXPECT_FALSE(checked_mul(uint32_t(65536), uint32_t(65536), narrow));
    EXPECT_FALSE(checked_mul(uint64_t(1) << 32, uint64_t(1) << 32, bytes));
    EXPECT_TRUE(checked_mul(uint64_t(0), UINT64_MAX, bytes));
    EXPECT_EQ(bytes, 0u);
    // a negative into an unsigned result is an overflow
    EXPECT_FALSE(checked_add(-5, 2, bytes));
    EXPECT_TRUE(checked_add(-5, 7, bytes));
    EXPECT_EQ(bytes, 2u);
    uint16_t field = 0;
    EXPECT_FALSE(checked_add(size_t(65535), 1, field));
    static_assert(noexcept(checked_mul(1, 2, bytes)));
}

TEST(DetailIngressReserve, Initial) {
    // nothing arrived: the slack at most, the declared size when smaller
    EXPECT_EQ((IngressReserve{.declared = 1u << 30}.initial()), IngressSlack);
    EXPECT_EQ((IngressReserve{.declared = 100}.initial()), 100u);
    EXPECT_EQ((IngressReserve{.declared = 0}.initial()), 0u);
    EXPECT_EQ((IngressReserve{}.initial()), 0u);
    // a small body here whole: its exact size at once
    EXPECT_EQ((IngressReserve{.declared = 5000, .arrived = 5000}.initial()), 5000u);
    // a large body, a part of it here: the part and the slack
    EXPECT_EQ((IngressReserve{.declared = 1u << 30, .arrived = 1u << 20}.initial()), (1u << 20) + IngressSlack);
    // a format that expands: arrived·ratio + slack
    EXPECT_EQ((IngressReserve{.declared = 1u << 30, .arrived = 1000, .ratio = 255}.initial()), 255000u + IngressSlack);
    // a count of elements with a slack of its own (time 5: cron::next(count))
    EXPECT_EQ((IngressReserve{.declared = SIZE_MAX, .slack = 64}.initial()), 64u);
    EXPECT_EQ((IngressReserve{.declared = 10, .slack = 64}.initial()), 10u);
    // products and sums past 2^64 saturate: never more than declared
    EXPECT_EQ((IngressReserve{.declared = 77, .arrived = UINT64_MAX, .ratio = UINT64_MAX}.initial()), 77u);
    EXPECT_EQ((IngressReserve{.declared = UINT64_MAX, .arrived = UINT64_MAX, .ratio = 2}.initial()), SIZE_MAX);
    EXPECT_EQ((IngressReserve{.declared = UINT64_MAX, .arrived = 0, .slack = UINT64_MAX}.initial()), SIZE_MAX);
    static_assert(IngressReserve{.declared = 3}.initial() == 3);
}

TEST(DetailIngressReserve, NextDoublesToDeclared) {
    const IngressReserve r{.declared = 1000000};
    EXPECT_EQ(r.next(0), IngressSlack);                        // the slack first
    EXPECT_EQ(r.next(1), 1 + IngressSlack);
    EXPECT_EQ(r.next(IngressSlack), 2 * IngressSlack);
    EXPECT_EQ(r.next(300000), 600000u);                        // doubling
    EXPECT_EQ(r.next(600000), 1000000u);                       // never past declared
    EXPECT_EQ(r.next(1000000), 1000000u);                      // no growth at declared
    EXPECT_EQ(r.next(2000000), 1000000u);
    // no slack: still growth, one element at least, then doubling
    const IngressReserve bare{.declared = 10, .slack = 0};
    EXPECT_EQ(bare.initial(), 0u);
    EXPECT_EQ(bare.next(0), 1u);
    EXPECT_EQ(bare.next(1), 2u);
    EXPECT_EQ(bare.next(6), 10u);
    // the whole walk: strictly growing to declared, each step at most double
    uint64_t have = 0;
    int steps = 0;
    while (have < r.declared) {
        uint64_t next = r.next(have);
        ASSERT_GT(next, have);
        ASSERT_LE(next, std::max<uint64_t>(2 * have, have + IngressSlack));
        have = next;
        ++steps;
    }
    EXPECT_EQ(have, r.declared);
    EXPECT_LE(steps, 6);
    // near 2^64: saturates at declared
    const IngressReserve huge{.declared = UINT64_MAX};
    EXPECT_EQ(huge.next(UINT64_MAX - 1), SIZE_MAX);
    EXPECT_EQ(huge.next(uint64_t(1) << 63), SIZE_MAX);
    static_assert(noexcept(r.next(0)) && noexcept(r.initial()));
}
