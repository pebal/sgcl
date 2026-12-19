//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The range constructor has one spelling, C++23's `C(from_range, r)` (DESIGN
// 1021 point 2, 1025): the short form `C(r)` is gone from every container,
// so a container of containers no longer takes a container of elements for
// a range of counts (`vector<vector<int>> vv(v)` built v.size() vectors of
// v[i] elements each, through the explicit count constructor the short
// form allowed; from_range takes only what converts implicitly). Both ways, per container: from_range builds, the
// short form does not compile; the copy constructor stays.
#include <tests/types.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/flat_map.h>
#include <sgcl/core/flat_set.h>
#include <sgcl/core/forward_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/multimap.h>
#include <sgcl/core/multiset.h>
#include <sgcl/core/ordered_map.h>
#include <sgcl/core/ordered_set.h>
#include <sgcl/core/set.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_multimap.h>
#include <sgcl/core/sorted_multiset.h>
#include <sgcl/core/sorted_set.h>

#include <list>
#include <ranges>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
    template<class C, class R>
    constexpr bool one_form() {
        static_assert(std::is_constructible_v<C, from_range_t, R>, "from_range builds");
        static_assert(!std::is_constructible_v<C, R>, "the short form does not compile");
        static_assert(std::is_copy_constructible_v<C>, "the copy stays");
        return true;
    }

    template<class C>
    constexpr bool sequence_one_form() {
        return one_form<C, std::vector<int>&>() && one_form<C, const std::list<int>&>() && one_form<C, decltype(std::views::iota(0, 3))>()
               && one_form<C, sgcl::vector<long>&>();
    }

    template<class C>
    constexpr bool map_one_form() {
        return one_form<C, std::vector<std::pair<int, int>>&>() && one_form<C, const sgcl::vector<std::pair<long, int>>&>();
    }
}

TEST(RangeConstructor_Tests, OneSpellingPerContainer) {
    static_assert(sequence_one_form<sgcl::vector<int>>());
    static_assert(sequence_one_form<sgcl::deque<int>>());
    static_assert(sequence_one_form<sgcl::list<int>>());
    static_assert(sequence_one_form<sgcl::forward_list<int>>());
    static_assert(sequence_one_form<sgcl::dynamic_array<int>>());
    static_assert(sequence_one_form<sgcl::set<int>>());
    static_assert(sequence_one_form<sgcl::multiset<int>>());
    static_assert(sequence_one_form<sgcl::ordered_set<int>>());
    static_assert(sequence_one_form<sgcl::sorted_set<int>>());
    static_assert(sequence_one_form<sgcl::sorted_multiset<int>>());
    static_assert(sequence_one_form<sgcl::flat_set<int>>());
    static_assert(sequence_one_form<sgcl::flat_multiset<int>>());
    static_assert(map_one_form<sgcl::map<int, int>>());
    static_assert(map_one_form<sgcl::multimap<int, int>>());
    static_assert(map_one_form<sgcl::ordered_map<int, int>>());
    static_assert(map_one_form<sgcl::sorted_map<int, int>>());
    static_assert(map_one_form<sgcl::sorted_multimap<int, int>>());
    static_assert(map_one_form<sgcl::flat_map<int, int>>());
    static_assert(map_one_form<sgcl::flat_multimap<int, int>>());
    SUCCEED();
}

// The trap the short form set: a container of containers from a container of
// elements. Refused now, at compile time; from_range says what is meant
TEST(RangeConstructor_Tests, AContainerOfContainersTakesNoContainerOfCounts) {
    static_assert(!std::is_constructible_v<sgcl::vector<sgcl::vector<int>>, sgcl::vector<int>&>);
    static_assert(!std::is_constructible_v<sgcl::vector<sgcl::vector<int>>, std::vector<int>&>);
    static_assert(!std::is_constructible_v<sgcl::deque<sgcl::vector<int>>, sgcl::vector<int>&>);
    static_assert(!std::is_constructible_v<sgcl::list<sgcl::dynamic_array<int>>, const sgcl::vector<int>&>);
    static_assert(!std::is_constructible_v<sgcl::dynamic_array<sgcl::vector<int>>, sgcl::vector<int>&>);
    sgcl::vector<int> v = {2, 3};
    sgcl::vector<sgcl::vector<int>> copies(2, v);   // the count form says it
    EXPECT_EQ(copies.size(), 2u);
    // from_range takes elements that convert implicitly: an int is no
    // vector (its count constructor is explicit), so the trap does not
    // compile in that spelling either
    static_assert(!std::is_constructible_v<sgcl::vector<sgcl::vector<int>>, from_range_t, sgcl::vector<int>&>);
    static_assert(std::is_constructible_v<sgcl::vector<sgcl::vector<int>>, from_range_t, sgcl::vector<sgcl::vector<int>>&>);
    sgcl::vector<sgcl::vector<int>> one = {v};   // a list of one element
    ASSERT_EQ(one.size(), 1u);
    EXPECT_EQ(one[0], v);
}

// from_range at work, a run per kind of range: a sized one, a single-pass
// view, a range of what the elements are made of
TEST(RangeConstructor_Tests, FromRangeBuilds) {
    std::list<int> l = {3, 1, 2};
    sgcl::vector<long> longs(from_range, l);
    ASSERT_EQ(longs.size(), 3u);
    EXPECT_EQ(longs[2], 2);
    sgcl::sorted_set<int> sorted(from_range, std::views::iota(0, 5) | std::views::reverse);
    EXPECT_EQ(*sorted.begin(), 0);
    EXPECT_EQ(sorted.size(), 5u);
    std::vector<std::pair<long, int>> pairs = {{1, 10}, {2, 20}};
    sgcl::map<int, int> m(from_range, pairs);
    EXPECT_EQ(m.at(2), 20);
    sgcl::flat_map<int, int> f(from_range, pairs);
    EXPECT_EQ(f.at(1), 10);
}
