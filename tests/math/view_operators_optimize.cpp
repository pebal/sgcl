//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A unit that includes optimize.h alone (not tests/types.h, which brings the
// whole module, nor linalg.h) has the operators of a view of doubles: optimize.h
// includes matrix.h, which declares sgcl::detail::MdsliceArithmetic<double>
// (DESIGN 1015). Its pair is tests/math/view_operators_hypothesis.cpp.
#include <sgcl/math/optimize.h>

#include <gtest/gtest.h>

namespace {
    using view = sgcl::mdslice<const double, 2>;
}

static_assert(requires(view a, view b) { a * b; a + b; a - b; -a; a * 2.0; 2.0 * a; a / 2.0; });
static_assert(requires(view a, sgcl::span<const double> x) { a * x; });
static_assert(std::is_same_v<decltype(std::declval<view>() * std::declval<view>()), sgcl::math::matrix>);

TEST(MathViewOperatorsOptimize_Tests, AJacobiansViewComputesWithOptimizeAlone) {
    namespace math = sgcl::math;
    // r(x) = x - 3, its jacobian 1: the view the library hands the callback
    // is multiplied, added and negated where only optimize.h is included
    double twice = 0, sum = 0, negated = 0;
    auto r = [](sgcl::span<const double> x, sgcl::span<double> out) { out[0] = x[0] - 3; };
    auto j = [&](sgcl::span<const double>, const sgcl::mdslice<double, 2>& jac) {
        jac(0, 0) = 1;
        const view v = jac;
        twice = (v * 2.0)(0, 0);
        sum = (v + v)(0, 0);
        negated = (-v)(0, 0);
    };
    const double x0[] = {0.0};
    auto got = math::levenberg_marquardt(r, 1, x0, {}, j);
    ASSERT_TRUE(got);
    EXPECT_NEAR(got->x[0], 3.0, 1e-9);
    EXPECT_EQ(twice, 2.0);
    EXPECT_EQ(sum, 2.0);
    EXPECT_EQ(negated, -1.0);
}
