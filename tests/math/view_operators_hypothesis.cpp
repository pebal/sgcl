//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A unit that includes hypothesis.h alone (not tests/types.h, which brings the
// whole module, nor linalg.h) has the operators of a view of doubles: hypothesis.h
// includes matrix.h, which declares sgcl::detail::MdsliceArithmetic<double>
// (DESIGN 1015). Its pair is tests/math/view_operators_optimize.cpp.
#include <sgcl/math/hypothesis.h>

#include <gtest/gtest.h>

namespace {
    using view = sgcl::mdslice<const double, 2>;
}

static_assert(requires(view a, view b) { a * b; a + b; a - b; -a; a * 2.0; 2.0 * a; a / 2.0; });
static_assert(requires(view a, sgcl::span<const double> x) { a * x; });
static_assert(std::is_same_v<decltype(std::declval<view>() * std::declval<view>()), sgcl::math::matrix>);

TEST(MathViewOperatorsHypothesis_Tests, AProgramsViewComputesWithHypothesisAlone) {
    namespace math = sgcl::math;
    // A table of the program's own, a view of it given to the test and
    // computed with where only hypothesis.h is included
    sgcl::vector<double> cells{10, 20, 30, 40};
    const view table(cells.as_slice(), {2, 2});
    const math::matrix doubled = table * 2.0;
    EXPECT_EQ(doubled(1, 1), 80.0);
    const math::matrix product = table * table;   // [[10,20],[30,40]]²
    EXPECT_EQ(product(0, 0), 10.0 * 10 + 20 * 30);
    EXPECT_EQ(product(1, 1), 30.0 * 20 + 40 * 40);
    const auto t = math::chi_squared_independence(table);
    const auto t2 = math::chi_squared_independence(doubled);
    EXPECT_GT(t2.statistic, t.statistic);   // the same proportions, twice the counts: twice the statistic
    EXPECT_NEAR(t2.statistic, 2 * t.statistic, 1e-9);
}
