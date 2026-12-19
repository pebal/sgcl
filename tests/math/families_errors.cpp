//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// math: the errors of math in the family of the errors (DESIGN 655, 794:
// family::error, the `families` line, no base): cycle_error (an aggregate of
// the cycle's nodes, built by the library and by the program with braces as
// before, and since DESIGN 794 with the nodes alone, no empty brace for a
// base before them) and parse_error (the reason a number's text is none, its
// == defaulted).
#include <tests/types.h>
#include <sgcl/core/req.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/math/graph.h>

#include <concepts>
#include <type_traits>

using namespace sgcl;

namespace {
    template<class E, class... A>
    concept BracedFrom = requires(A... a) { E{a...}; };
    template<class E, class... A>
    concept BracedAfterEmpty = requires(A... a) { E{{}, a...}; };
}

static_assert(req::declares<math::cycle_error, family::error>);
static_assert(req::declares<math::parse_error, family::error>);
static_assert(!req::declares<math::graph, family::error>);
static_assert(!req::declares<math::big_integer, family::error>);

static_assert(std::is_aggregate_v<math::cycle_error>);
static_assert(BracedFrom<math::cycle_error, vector<string>>);          // DESIGN 794: the nodes alone
static_assert(!BracedAfterEmpty<math::cycle_error, vector<string>>);   // the empty brace of the base is gone
static_assert(sizeof(math::cycle_error) == 24);
static_assert(sizeof(math::parse_error) == 16);
static_assert(!std::equality_comparable<math::cycle_error>);   // none before, none now
static_assert(std::equality_comparable<math::parse_error>);
static_assert(!std::equality_comparable_with<math::parse_error, math::cycle_error>);

TEST(MathFamiliesErrors_Tests, ACycleErrorAsBefore) {
    math::cycle_error none{};
    EXPECT_TRUE(none.cycle.empty());
    math::cycle_error named{.cycle = {"a", "b"}};
    EXPECT_EQ(named.cycle.size(), 2u);
    EXPECT_FALSE(named.message().empty());
    vector<string> nodes{"a", "b", "c"};
    math::cycle_error positional{nodes};   // DESIGN 794: no base before the field
    EXPECT_EQ(positional.cycle.size(), 3u);
    math::graph g;
    g.add("a", {"b"});
    g.add("b", {"a"});
    auto order = g.order();
    ASSERT_FALSE(order.has_value());
    EXPECT_EQ(order.error().cycle.size(), 2u);
    EXPECT_FALSE(order.error().message().empty());
}

TEST(MathFamiliesErrors_Tests, AParseErrorAsBefore) {
    auto a = math::big_integer::parse("12x");
    auto b = math::big_integer::parse("12x");
    auto c = math::big_integer::parse("");
    ASSERT_FALSE(a.has_value());
    ASSERT_FALSE(b.has_value());
    ASSERT_FALSE(c.has_value());
    EXPECT_TRUE(a.error() == b.error());
    EXPECT_FALSE(a.error() == c.error());
    EXPECT_EQ(a.error().offset(), 2u);
    EXPECT_FALSE(a.error().message().empty());
}
