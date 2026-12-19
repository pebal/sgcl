//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The immutable containers as ranges (tests/ranges.h)
#include <tests/types.h>
#include <tests/ranges.h>

#include <type_traits>
#include <utility>
#include <vector>

SGCL_CHECK_RANGE(std::ranges::random_access_range, immutable::vector<int>);
SGCL_CHECK_RANGE(std::ranges::forward_range, immutable::list<int>);
SGCL_CHECK_RANGE(std::ranges::forward_range, immutable::map<int, int>);
SGCL_CHECK_RANGE(std::ranges::forward_range, immutable::set<int>);

TEST(ImmutableRanges_Tests, ViewsOverAVersion) {
    immutable::vector<int> v = immutable::vector<int>().push_back(1).push_back(2).push_back(3).push_back(4);
    std::vector<int> got;
    for (int x : v | std::views::reverse | std::views::filter([](int x) { return x != 3; })) {
        got.push_back(x);
    }
    EXPECT_EQ(got, (std::vector<int>{4, 2, 1}));
}

// The range constructor's one spelling, from_range (DESIGN 1021 point 2,
// 1025): the short form is gone from every immutable container, both ways
namespace {
    template<class C, class R>
    constexpr bool immutable_one_form() {
        static_assert(std::is_constructible_v<C, sgcl::from_range_t, R>, "from_range builds");
        static_assert(!std::is_constructible_v<C, R>, "the short form does not compile");
        return true;
    }
}

TEST(ImmutableRanges_Tests, TheRangeConstructorsOneSpelling) {
    static_assert(immutable_one_form<sgcl::immutable::vector<int>, std::vector<int>&>());
    static_assert(immutable_one_form<sgcl::immutable::list<int>, const std::vector<int>&>());
    static_assert(immutable_one_form<sgcl::immutable::set<int>, std::vector<int>&>());
    static_assert(immutable_one_form<sgcl::immutable::map<int, int>, std::vector<std::pair<int, int>>&>());
    static_assert(!std::is_constructible_v<sgcl::immutable::vector<sgcl::immutable::vector<int>>, std::vector<int>&>);
    std::vector<int> v = {1, 2, 3};
    sgcl::immutable::vector<int> iv(sgcl::from_range, v);
    EXPECT_EQ(iv.size(), 3u);
    sgcl::immutable::set<int> is(sgcl::from_range, v);
    EXPECT_EQ(is.size(), 3u);
}
