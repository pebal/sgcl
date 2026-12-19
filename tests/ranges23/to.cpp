//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ranges::to ([range.utility.conv], DESIGN 528) into the library's
// containers and the standard's: which of the four ways each takes, the
// deduced type of to<template>, the arguments passed on, nested ranges,
// and the sources of every kind (sized, unsized, single-pass, move-only,
// pairs, tuples)
#include <tests/ranges23/common.h>

#include <memory>
#include <set>
#include <unordered_map>

using namespace r23;

namespace {
    using vi = std::vector<int>;

    // A container made only by appending (the fourth way)
    struct appended {
        using value_type = int;
        std::vector<int> items;
        size_t reserved = 0;

        appended() = default;   // not an aggregate: appended(v) would copy v into items

        auto begin() {
            return items.begin();
        }

        auto end() {
            return items.end();
        }

        auto begin() const {
            return items.begin();
        }

        auto end() const {
            return items.end();
        }

        size_t size() const {
            return items.size();
        }

        void push_back(int x) {
            items.push_back(x);
        }

        void reserve(size_t n) {
            reserved = n;
            items.reserve(n);
        }

        size_t capacity() const {
            return items.capacity();
        }

        size_t max_size() const {
            return items.max_size();
        }
    };

    // A container made only from two iterators of one type (the third way)
    struct pair_made {
        std::vector<int> items;

        template<class It>
        pair_made(It first, It last)
        : items(first, last) {
        }
    };
}

TEST(Ranges23To, TheLibrarysSequences) {
    auto evens = vi{1, 2, 3, 4, 5, 6} | views::filter([](int x) { return x % 2 == 0; });
    // to<vector>: deduced from the range, made by its range constructor
    auto v = evens | ranges::to<vector>();
    static_assert(std::is_same_v<decltype(v), sgcl::vector<int>>);
    EXPECT_EQ(values(v), (vi{2, 4, 6}));
    auto d = ranges::to<deque<int>>(evens);
    EXPECT_EQ(values(d), (vi{2, 4, 6}));
    auto l = evens | ranges::to<list>();
    static_assert(std::is_same_v<decltype(l), sgcl::list<int>>);
    EXPECT_EQ(values(l), (vi{2, 4, 6}));
    auto f = evens | ranges::to<forward_list>();
    static_assert(std::is_same_v<decltype(f), sgcl::forward_list<int>>);
    EXPECT_EQ(values(f), (vi{2, 4, 6}));
    auto a = evens | ranges::to<dynamic_array<int>>();
    EXPECT_EQ(values(a), (vi{2, 4, 6}));
    // a non-common sized source (iota | take) and a single-pass one
    auto t = std::views::iota(0) | views::take(4) | ranges::to<vector<int>>();
    EXPECT_EQ(values(t), (vi{0, 1, 2, 3}));
    auto g = numbers(3) | ranges::to<vector>();
    EXPECT_EQ(values(g), (vi{0, 1, 2}));
    auto gl = numbers(3) | ranges::to<list<int>>();
    EXPECT_EQ(values(gl), (vi{0, 1, 2}));
    // a string of characters
    auto s = std::views::iota('a', 'e') | ranges::to<string>();
    EXPECT_EQ(s, "abcd");
    auto joined = std::vector<std::string>{"x", "y", "z"} | views::join_with('-') | ranges::to<string>();
    EXPECT_EQ(joined, "x-y-z");
    // the pieces of a split, each a string
    string csv = "a,bb,c";
    auto parts = csv.split(",") | ranges::to<vector<string>>();
    EXPECT_EQ(parts.size(), 3u);
    EXPECT_EQ(parts[1], "bb");
}

TEST(Ranges23To, MapsAndSetsFromPairsAndTuples) {
    vi keys{3, 1, 2};
    std::vector<std::string> names{"c", "a", "b"};
    // a zip of keys and values (tuples of references) into a map
    auto m = views::zip(keys, names) | ranges::to<map>();
    static_assert(std::is_same_v<decltype(m), sgcl::map<int, std::string>>);
    EXPECT_EQ(m.size(), 3u);
    EXPECT_EQ(m.at(1), "a");
    auto sm = views::zip(keys, names) | ranges::to<sorted_map>();
    static_assert(std::is_same_v<decltype(sm), sgcl::sorted_map<int, std::string>>);
    EXPECT_EQ(sm.begin()->first, 1);
    EXPECT_EQ(sm.begin()->second, "a");
    // enumerate: index -> element
    auto byindex = views::enumerate(names) | ranges::to<sorted_map>();
    EXPECT_EQ(byindex.size(), 3u);
    EXPECT_EQ(byindex.at(0), "c");
    auto om = views::zip(keys, names) | ranges::to<ordered_map>();
    EXPECT_EQ(om.begin()->first, 3);
    auto fm = views::zip(keys, names) | ranges::to<flat_map>();
    EXPECT_EQ(fm.begin()->first, 1);
    auto mm = views::zip(vi{1, 1}, names) | ranges::to<multimap>();
    EXPECT_EQ(mm.count(1), 2u);
    auto smm = views::zip(vi{1, 1}, names) | ranges::to<sorted_multimap>();
    EXPECT_EQ(smm.size(), 2u);
    // pairs
    std::vector<std::pair<std::string, int>> pairs{{"x", 1}, {"y", 2}};
    auto pm = pairs | ranges::to<map>();
    static_assert(std::is_same_v<decltype(pm), sgcl::map<std::string, int>>);
    EXPECT_EQ(pm.at("y"), 2);
    // sets
    auto s = vi{3, 1, 3} | ranges::to<sorted_set>();
    static_assert(std::is_same_v<decltype(s), sgcl::sorted_set<int>>);
    EXPECT_EQ(values(s), (vi{1, 3}));
    auto hs = vi{3, 1, 3} | ranges::to<set>();
    EXPECT_EQ(hs.size(), 2u);
    auto ms = vi{3, 1, 3} | ranges::to<multiset>();
    EXPECT_EQ(ms.size(), 3u);
    auto os = vi{3, 1, 3} | ranges::to<ordered_set>();
    EXPECT_EQ(values(os), (vi{3, 1}));
    auto fs = vi{3, 1, 3} | ranges::to<flat_set>();
    EXPECT_EQ(values(fs), (vi{1, 3}));
    auto sms = vi{3, 1, 3} | ranges::to<sorted_multiset>();
    EXPECT_EQ(values(sms), (vi{1, 3, 3}));
}

TEST(Ranges23To, ArgumentsArePassedOn) {
    vi v{1, 2, 3};
    // a bucket count and a comparison
    auto m = views::zip(v, v) | ranges::to<map<int, int>>(64);
    EXPECT_GE(m.bucket_count(), 64u);
    auto sm = views::zip(v, v) | ranges::to<sorted_map<int, int, std::greater<int>>>(std::greater<int>());
    EXPECT_EQ(sm.begin()->first, 3);
    auto deduced = views::zip(v, v) | ranges::to<sorted_map>(std::greater<int>());
    static_assert(std::is_same_v<decltype(deduced), sgcl::sorted_map<int, int, std::greater<int>>>);
    EXPECT_EQ(deduced.begin()->first, 3);
    auto pq = v | ranges::to<priority_queue>();
    EXPECT_EQ(pq.top(), 3);
    auto q = v | ranges::to<queue>();
    EXPECT_EQ(q.front(), 1);
    auto st = v | ranges::to<stack>();
    EXPECT_EQ(st.top(), 3);
}

TEST(Ranges23To, NestedRanges) {
    std::vector<std::list<int>> lists{{1, 2}, {}, {3}};
    // a list<int> does not convert to vector<int>: each inner one is made
    auto vv = lists | ranges::to<vector<vector<int>>>();
    EXPECT_EQ(vv.size(), 3u);
    EXPECT_EQ(values(vv[0]), (vi{1, 2}));
    EXPECT_TRUE(vv[1].empty());
    auto chunks = vi{1, 2, 3, 4, 5} | views::chunk(2) | ranges::to<std::vector<std::vector<int>>>();
    EXPECT_EQ(chunks, (std::vector<vi>{{1, 2}, {3, 4}, {5}}));
}

TEST(Ranges23To, TheFourWays) {
    vi v{1, 2, 3};
    // 4: appended, reserved once for a sized range
    auto a = ranges::to<appended>(v);
    EXPECT_EQ(a.items, v);
    EXPECT_EQ(a.reserved, 3u);
    auto unsized = ranges::to<appended>(v | views::filter([](int) { return true; }));
    EXPECT_EQ(unsized.items, v);
    EXPECT_EQ(unsized.reserved, 0u);
    // 3: two iterators of one type, a common C++17 input range
    auto p = ranges::to<pair_made>(v);
    EXPECT_EQ(p.items, v);
    // the standard's containers as the control
    auto sv = v | views::transform([](int x) { return x * 2; }) | ranges::to<std::vector>();
    static_assert(std::is_same_v<decltype(sv), std::vector<int>>);
    EXPECT_EQ(sv, (vi{2, 4, 6}));
    auto smap = views::zip(v, v) | ranges::to<std::map<int, int>>();
    EXPECT_EQ(smap.size(), 3u);
    auto sset = v | ranges::to<std::set<int>>();
    EXPECT_EQ(sset.size(), 3u);
    // the closure keeps its arguments and is applied later
    auto closure = ranges::to<std::vector<int>>();
    EXPECT_EQ(closure(v), v);
    EXPECT_EQ(v | closure, v);
}

TEST(Ranges23To, MoveOnlyElementsThroughAsRvalue) {
    std::vector<std::unique_ptr<int>> owners;
    owners.push_back(std::make_unique<int>(1));
    owners.push_back(std::make_unique<int>(2));
    auto taken = owners | views::as_rvalue | ranges::to<std::vector<std::unique_ptr<int>>>();
    EXPECT_EQ(*taken[1], 2);
    EXPECT_EQ(owners[0], nullptr);
    std::vector<std::string> strings{"a", "b"};
    auto moved = strings | views::as_rvalue | ranges::to<vector<std::string>>();
    EXPECT_EQ(moved[0], "a");
    EXPECT_TRUE(strings[0].empty());
}

// A sized source makes a vector in one managed allocation: the bytes of one
// buffer of the elements and nothing besides
TEST(Ranges23To, OneAllocationForASizedSource) {
    std::vector<int> source(1000, 7);
    size_t direct = managed_bytes_of(200, [&] { sgcl::vector<int> v(source.begin(), source.end()); });
    size_t through_to = managed_bytes_of(200, [&] { auto v = source | ranges::to<sgcl::vector<int>>(); });
    size_t through_view = managed_bytes_of(200, [&] { auto v = source | views::transform([](int x) { return x; }) | ranges::to<sgcl::vector<int>>(); });
    EXPECT_GT(direct, 0u);
    EXPECT_EQ(through_to, direct);
    EXPECT_EQ(through_view, direct);
}

#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_to_container)
// The standard's to builds the library's containers the same way
TEST(Ranges23To, TheStandardsToAgrees) {
    vi v{3, 1, 2};
    EXPECT_EQ(values(v | ranges::to<vector>()), values(v | std::ranges::to<vector>()));
    EXPECT_EQ(values(v | ranges::to<sorted_set>()), values(v | std::ranges::to<sorted_set>()));
    EXPECT_EQ(values(numbers(4) | ranges::to<list>()), values(numbers(4) | std::ranges::to<list>()));
    auto own = views::zip(v, v) | ranges::to<sorted_map>();
    auto oracle = views::zip(v, v) | std::ranges::to<sorted_map>();
    static_assert(std::is_same_v<decltype(own), decltype(oracle)>);
    EXPECT_EQ(values(own), values(oracle));
}
#endif
