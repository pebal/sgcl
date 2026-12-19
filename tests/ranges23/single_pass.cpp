//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The single-pass ranges of the library (generator) through the views that
// take them (DESIGN 528, section 4): what each step receives, counted by
// the generator itself
#include <tests/ranges23/common.h>

#include <memory>

using namespace r23;

namespace {
    // 0, 1, ..., n - 1, counting the values it made
    sgcl::generator<int> counted(int n, int& made) {
        for (int i : sgcl::range(n)) {
            ++made;
            co_yield i;
        }
    }

    sgcl::generator<std::string> words() {
        co_yield std::string("ab");
        co_yield std::string("");
        co_yield std::string("cd");
    }
}

TEST(Ranges23SinglePass, WhatEachViewReceives) {
    // enumerate and stride: stride(3) receives the elements between and drops them
    int made = 0;
    std::vector<int> got;
    for (int x : counted(7, made) | views::stride(3)) {
        got.push_back(x);
    }
    EXPECT_EQ(got, (std::vector<int>{0, 3, 6}));
    EXPECT_EQ(made, 7);
    // zip with a shorter range: every end is compared at each step, so the
    // generator gives one value more than the zip yields (DESIGN 528, open
    // question 1); bounded first with take, it gives as many
    made = 0;
    std::vector<int> two{10, 20};
    int pairs = 0;
    for (auto [x, y] : views::zip(counted(5, made), two)) {
        (void)x;
        (void)y;
        ++pairs;
    }
    EXPECT_EQ(pairs, 2);
    EXPECT_EQ(made, 3);
    made = 0;
    pairs = 0;
    for (auto [x, y] : views::zip(two, counted(5, made) | views::take(2))) {
        (void)x;
        (void)y;
        ++pairs;
    }
    EXPECT_EQ(pairs, 2);
    EXPECT_EQ(made, 2);
    // chunk: one pass, what a chunk left unread passed over
    made = 0;
    int chunks = 0;
    for (auto c : counted(10, made) | views::chunk(4)) {
        (void)c;
        ++chunks;
    }
    EXPECT_EQ(chunks, 3);
    EXPECT_EQ(made, 10);
    // join_with over an outer generator of strings (held in the view)
    std::string joined;
    for (char ch : words() | views::join_with('/')) {
        joined += ch;
    }
    EXPECT_EQ(joined, "ab//cd");
    // cartesian_product with the generator first
    std::vector<int> small{1, 2};
    int n = 0;
    for (auto [x, y] : views::cartesian_product(counted(3, made), small)) {
        n += x * 10 + y;
    }
    EXPECT_EQ(n, (0 + 10 + 20) * 2 + 3 * (1 + 2));
    // enumerate, as_rvalue, as_const, to, folds and contains read it once
    made = 0;
    EXPECT_EQ(ranges::fold_left(counted(4, made) | views::enumerate | views::transform([](auto t) { return int(std::get<0>(t)) * std::get<1>(t); }), 0, std::plus<>()), 0 + 1 + 4 + 9);
    EXPECT_EQ(made, 4);
    auto moved = words() | views::as_rvalue | ranges::to<vector<std::string>>();
    EXPECT_EQ(moved.size(), 3u);
    EXPECT_EQ(values(counted(3, made) | views::as_const), (std::vector<int>{0, 1, 2}));
    made = 0;
    EXPECT_TRUE(ranges::contains(counted(10, made), 2));
    EXPECT_EQ(made, 3);
    EXPECT_TRUE(ranges::starts_with(counted(10, made), std::vector<int>{0, 1}));
}

TEST(Ranges23SinglePass, MoveOnlyValues) {
    auto make = []() -> sgcl::generator<std::unique_ptr<int>> {
        co_yield std::make_unique<int>(1);
        co_yield std::make_unique<int>(2);
    };
    auto owners = make() | views::as_rvalue | ranges::to<std::vector<std::unique_ptr<int>>>();
    EXPECT_EQ(owners.size(), 2u);
    EXPECT_EQ(*owners[1], 2);
}
