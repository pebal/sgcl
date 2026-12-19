//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The operators of a view are the hidden friends of mdslice, defined only
// where a module specializes detail::MdsliceArithmetic for the element type
// (math for double, in linalg.h; DESIGN 1015). A unit of core alone has no
// arithmetic on views: none of them compiles here. The positive side, with
// math included, is tests/math/module_review.cpp.
#include <sgcl/core/mdspan.h>
#include <sgcl/core/vector.h>
#include <tests/types.h>

namespace {
    using view = sgcl::mdslice<const double, 2>;
    using mutable_view = sgcl::mdslice<double, 2>;

    // Through concepts: a requires-expression outside a template may not
    // hold an invalid expression ([expr.prim.req]/5)
    template<class A, class B>
    concept Multiplies = requires(const A& a, const B& b) { a * b; };

    template<class A, class B>
    concept Divides = requires(const A& a, const B& b) { a / b; };

    template<class A, class B>
    concept Adds = requires(const A& a, const B& b) { a + b; };

    template<class A, class B>
    concept Subtracts = requires(const A& a, const B& b) { a - b; };

    template<class A>
    concept Negates = requires(const A& a) { -a; };
}

static_assert(!Multiplies<view, view>);
static_assert(!Adds<view, view>);
static_assert(!Subtracts<view, view>);
static_assert(!Negates<view>);
static_assert(!Multiplies<view, double>);
static_assert(!Multiplies<double, view>);
static_assert(!Divides<view, double>);
static_assert(!Multiplies<view, sgcl::span<const double>>);
static_assert(!Multiplies<mutable_view, view> && !Multiplies<view, mutable_view> && !Adds<mutable_view, view>);
static_assert(!Multiplies<sgcl::mdslice<int, 2>, sgcl::mdslice<int, 2>> && !Negates<sgcl::mdslice<int, 2>>);

TEST(CoreMdsliceArithmetic_Tests, AViewOfCoreAloneHasNoOperators) {
    sgcl::vector<double> v{1, 2, 3, 4};
    view a(v.as_slice(), {2, 2});
    EXPECT_EQ(a(1, 0), 3.0);
}
