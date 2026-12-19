//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The C++23 algorithms of sgcl::ranges and the three functions of
// sgcl/core/utility.h at their boundaries (DESIGN 408, 528); the expected
// values by hand from [alg.contains], [alg.starts.with], [alg.ends.with],
// [alg.find.last], [alg.fold], [numeric.iota], [utility.underlying],
// [bit.byteswap]
#include <tests/ranges23/common.h>

#include <cstdint>
#include <functional>

using namespace r23;

namespace {
    using vi = std::vector<int>;

    struct item {
        int key;
        int value;
    };
}

TEST(Ranges23Contains, ValuesAndSubranges) {
    vi v{1, 2, 3, 4};
    EXPECT_TRUE(ranges::contains(v, 3));
    EXPECT_FALSE(ranges::contains(v, 5));
    EXPECT_FALSE(ranges::contains(vi(), 1));
    EXPECT_TRUE(ranges::contains(v.begin(), v.end(), 4));
    std::vector<item> items{{1, 10}, {2, 20}};
    EXPECT_TRUE(ranges::contains(items, 20, &item::value));
    EXPECT_FALSE(ranges::contains(items, 3, &item::key));
    // an empty needle is in every haystack, the empty one too
    EXPECT_TRUE(ranges::contains_subrange(v, vi{2, 3}));
    EXPECT_FALSE(ranges::contains_subrange(v, vi{3, 2}));
    EXPECT_TRUE(ranges::contains_subrange(v, vi()));
    EXPECT_TRUE(ranges::contains_subrange(vi(), vi()));
    EXPECT_FALSE(ranges::contains_subrange(vi{1}, vi{1, 1}));
    EXPECT_TRUE(ranges::contains_subrange(v, v));
    EXPECT_TRUE(ranges::contains_subrange(items, vi{20}, {}, &item::value));
    // a single-pass range: contains reads it once
    EXPECT_TRUE(ranges::contains(numbers(5), 4));
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_contains)
    for (int x : {0, 1, 4, 5}) {
        EXPECT_EQ(ranges::contains(v, x), std::ranges::contains(v, x));
    }
#endif
}

TEST(Ranges23StartsEndsWith, Boundaries) {
    vi v{1, 2, 3, 4};
    EXPECT_TRUE(ranges::starts_with(v, vi{1, 2}));
    EXPECT_FALSE(ranges::starts_with(v, vi{2}));
    EXPECT_TRUE(ranges::starts_with(v, vi()));
    EXPECT_TRUE(ranges::starts_with(vi(), vi()));
    EXPECT_FALSE(ranges::starts_with(vi{1}, vi{1, 2}));
    EXPECT_TRUE(ranges::starts_with(v, v));
    EXPECT_TRUE(ranges::ends_with(v, vi{3, 4}));
    EXPECT_FALSE(ranges::ends_with(v, vi{3}));
    EXPECT_TRUE(ranges::ends_with(v, vi()));
    EXPECT_TRUE(ranges::ends_with(vi(), vi()));
    EXPECT_FALSE(ranges::ends_with(vi{4}, vi{3, 4}));
    EXPECT_TRUE(ranges::ends_with(v, v));
    // projections
    std::vector<item> items{{1, 10}, {2, 20}};
    EXPECT_TRUE(ranges::starts_with(items, vi{1}, {}, &item::key));
    EXPECT_TRUE(ranges::ends_with(items, vi{20}, {}, &item::value));
    // ends_with on a forward range (a forward_list) and on a sized input one
    std::forward_list<int> f{5, 6, 7};
    EXPECT_TRUE(ranges::ends_with(f, vi{6, 7}));
    EXPECT_FALSE(ranges::ends_with(f, vi{5, 7}));
    // starts_with reads a single-pass range only as far as the needle
    EXPECT_TRUE(ranges::starts_with(numbers(100), vi{0, 1, 2}));
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_starts_ends_with)
    for (const vi& needle : {vi(), vi{1}, vi{4}, vi{3, 4}, vi{1, 2, 3, 4, 5}}) {
        EXPECT_EQ(ranges::starts_with(v, needle), std::ranges::starts_with(v, needle));
        EXPECT_EQ(ranges::ends_with(v, needle), std::ranges::ends_with(v, needle));
    }
#endif
}

TEST(Ranges23FindLast, TheLastMatch) {
    vi v{1, 2, 1, 3};
    auto r = ranges::find_last(v, 1);
    EXPECT_EQ(r.begin() - v.begin(), 2);
    EXPECT_EQ(r.end(), v.end());
    // none: {last, last}
    auto none = ranges::find_last(v, 9);
    EXPECT_EQ(none.begin(), v.end());
    EXPECT_TRUE(none.empty());
    // at the first
    vi two{7, 8};
    EXPECT_EQ(ranges::find_last(two, 7).size(), 2u);
    // a temporary that is not borrowed: dangling, as the standard's
    static_assert(std::is_same_v<decltype(ranges::find_last(vi{7, 8}, 7)), std::ranges::dangling>);
    EXPECT_EQ(ranges::find_last(v, 1).size(), 2u);
    // the forward walk (a forward_list) and the backward one (a list)
    std::forward_list<int> f{1, 2, 1, 3};
    EXPECT_EQ(std::ranges::distance(f.begin(), ranges::find_last(f, 1).begin()), 2);
    std::list<int> l{1, 2, 1, 3};
    EXPECT_EQ(std::ranges::distance(l.begin(), ranges::find_last(l, 1).begin()), 2);
    // a sentinel of another type, sized: from the back
    auto counted = std::views::counted(v.begin(), 3);
    EXPECT_EQ(ranges::find_last(counted, 1).begin() - v.begin(), 2);
    auto taken = std::views::iota(0) | std::views::take(6);
    EXPECT_EQ(*ranges::find_last_if(taken, [](int x) { return x % 2 == 0; }).begin(), 4);
    EXPECT_EQ(*ranges::find_last_if_not(v, [](int x) { return x == 3; }).begin(), 1);
    EXPECT_TRUE(ranges::find_last_if(v, [](int) { return false; }).empty());
    std::vector<item> items{{1, 10}, {2, 10}};
    EXPECT_EQ(ranges::find_last(items, 10, &item::value).begin()->key, 2);
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_find_last)
    EXPECT_EQ(ranges::find_last(f, 1).begin(), std::ranges::find_last(f, 1).begin());
    EXPECT_EQ(ranges::find_last(l, 3).begin(), std::ranges::find_last(l, 3).begin());
#endif
}

TEST(Ranges23Fold, LeftAndRight) {
    vi v{1, 2, 3};
    // ((0 - 1) - 2) - 3 = -6; 1 - (2 - (3 - 0)) = 2
    EXPECT_EQ(ranges::fold_left(v, 0, std::minus<>()), -6);
    EXPECT_EQ(ranges::fold_right(v, 0, std::minus<>()), 2);
    // empty: the initial value; one element: f(init, x)
    EXPECT_EQ(ranges::fold_left(vi(), 7, std::plus<>()), 7);
    EXPECT_EQ(ranges::fold_right(vi(), 7, std::plus<>()), 7);
    EXPECT_EQ(ranges::fold_left(vi{5}, 1, std::minus<>()), -4);
    EXPECT_EQ(ranges::fold_right(vi{5}, 1, std::minus<>()), 4);
    // _first and _last: nullopt when empty; (1 - 2) - 3 = -4, 1 - (2 - 3) = 2
    EXPECT_FALSE(ranges::fold_left_first(vi(), std::plus<>()).has_value());
    EXPECT_FALSE(ranges::fold_right_last(vi(), std::plus<>()).has_value());
    EXPECT_EQ(*ranges::fold_left_first(v, std::minus<>()), -4);
    EXPECT_EQ(*ranges::fold_right_last(v, std::minus<>()), 2);
    EXPECT_EQ(*ranges::fold_left_first(vi{9}, std::minus<>()), 9);
    // with_iter: the end and the value
    auto [in, value] = ranges::fold_left_with_iter(v, 10, std::plus<>());
    EXPECT_EQ(in, v.end());
    EXPECT_EQ(value, 16);
    auto first = ranges::fold_left_first_with_iter(v, std::plus<>());
    EXPECT_EQ(first.in, v.end());
    EXPECT_EQ(*first.value, 6);
    auto empty = ranges::fold_left_first_with_iter(vi(), std::plus<>());
    EXPECT_FALSE(empty.value.has_value());
    // the result type decays: a function returning a const reference gives a value
    auto pick = [](const std::string& a, const std::string& b) -> const std::string& { return a.size() >= b.size() ? a : b; };
    std::vector<std::string> words{"ab", "abcd", "a"};
    auto longest = ranges::fold_left(words, std::string(), pick);
    static_assert(std::is_same_v<decltype(longest), std::string>);
    EXPECT_EQ(longest, "abcd");
    // a single-pass range folds from the left
    EXPECT_EQ(ranges::fold_left(numbers(5), 0, std::plus<>()), 10);
    // the type the folds return: init's type promoted by f
    static_assert(std::is_same_v<decltype(ranges::fold_left(v, 0.0, std::plus<>())), double>);
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_fold)
    EXPECT_EQ(ranges::fold_right(v, 0, std::minus<>()), std::ranges::fold_right(v, 0, std::minus<>()));
    EXPECT_EQ(*ranges::fold_right_last(v, std::minus<>()), *std::ranges::fold_right_last(v, std::minus<>()));
#endif
}

TEST(Ranges23Iota, AscendingValues) {
    std::vector<long> v(4);
    auto r = ranges::iota(v, 10L);
    EXPECT_EQ(v, (std::vector<long>{10, 11, 12, 13}));
    EXPECT_EQ(r.out, v.end());
    EXPECT_EQ(r.value, 14);
    std::vector<char> c(3);
    ranges::iota(c.begin(), c.end(), 'a');
    EXPECT_EQ(std::string(c.begin(), c.end()), "abc");
    std::vector<int64_t> empty;
    auto e = ranges::iota(empty, int64_t(5));
    EXPECT_EQ(e.value, 5);
    static_assert(std::is_same_v<decltype(e), ranges::iota_result<std::vector<int64_t>::iterator, int64_t>>);
}

namespace {
    enum class small : int8_t { minus = -3 };
    enum big : uint64_t { top = 0xffffffffffffffffull };
}

TEST(Ranges23Utility, ToUnderlyingByteswapUnreachable) {
    static_assert(sgcl::to_underlying(small::minus) == -3);
    static_assert(std::is_same_v<decltype(sgcl::to_underlying(small::minus)), int8_t>);
    static_assert(sgcl::to_underlying(top) == 0xffffffffffffffffull);
    static_assert(sgcl::byteswap(uint8_t(0xab)) == 0xab);
    static_assert(sgcl::byteswap(uint16_t(0x0102)) == 0x0201);
    static_assert(sgcl::byteswap(uint32_t(0x01020304)) == 0x04030201u);
    static_assert(sgcl::byteswap(uint64_t(0x0102030405060708ull)) == 0x0807060504030201ull);
    // -2 = 0xfffe: swapped 0xfeff = -257
    static_assert(sgcl::byteswap(int16_t(-2)) == int16_t(-257));
    static_assert(sgcl::byteswap(int32_t(1)) == int32_t(0x01000000));
#if defined(__SIZEOF_INT128__)
    constexpr unsigned __int128 wide = (static_cast<unsigned __int128>(0x0102030405060708ull) << 64) | 0x090a0b0c0d0e0f10ull;
    constexpr unsigned __int128 swapped = (static_cast<unsigned __int128>(0x100f0e0d0c0b0a09ull) << 64) | 0x0807060504030201ull;
    static_assert(sgcl::byteswap(wide) == swapped);
#endif
    volatile uint32_t at_run_time = 0xdeadbeef;
    EXPECT_EQ(sgcl::byteswap(uint32_t(at_run_time)), 0xefbeaddeu);
    int x = 1;
    if (x != 1) {
        sgcl::unreachable();
    }
    EXPECT_EQ(x, 1);
}

#if !defined(NDEBUG) && !(defined(__cpp_lib_unreachable) && !defined(SGCL_RANGES_OWN))
// The library's own unreachable stops a Debug build with its message
TEST(Ranges23UtilityDeathTest, UnreachableReachedInDebug) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_DEATH(sgcl::unreachable(), "sgcl::unreachable: reached");
}
#endif
