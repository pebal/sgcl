//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The properties the C++23 wording gives each view (DESIGN 528): its
// iterator's concept, sized, common, borrowed, const-iterable, worked out
// from the view's section for a vector, a list, a forward_list and a
// single-pass range; and the composition of the library's closures with
// the standard's in both orders, without a range
#include <tests/ranges23/common.h>

using namespace r23;

namespace {
    using V = std::ranges::ref_view<std::vector<int>>;
    using L = std::ranges::ref_view<std::list<int>>;
    using F = std::ranges::ref_view<std::forward_list<int>>;
    using G = std::ranges::owning_view<sgcl::generator<int>>;
    using S = std::span<int>;

    template<class R>
    constexpr bool random_sized_common = std::ranges::random_access_range<R> && std::ranges::sized_range<R> && std::ranges::common_range<R>;

    std::vector<int>& vec();
    std::list<int>& lst();
    std::forward_list<int>& fwd();
    sgcl::generator<int> gen();
}

// enumerate: mirrors the base; common when common and sized
static_assert(random_sized_common<decltype(vec() | views::enumerate)>);
static_assert(std::ranges::bidirectional_range<decltype(lst() | views::enumerate)> && !std::ranges::random_access_range<decltype(lst() | views::enumerate)>);
static_assert(std::ranges::common_range<decltype(lst() | views::enumerate)>);
static_assert(!std::ranges::common_range<decltype(fwd() | views::enumerate)> && !std::ranges::sized_range<decltype(fwd() | views::enumerate)>);
static_assert(std::ranges::input_range<decltype(gen() | views::enumerate)> && !std::ranges::forward_range<decltype(gen() | views::enumerate)>);
static_assert(std::ranges::borrowed_range<decltype(std::declval<S>() | views::enumerate)>);
static_assert(std::ranges::range<const decltype(vec() | views::enumerate)>);

// zip: random access when all are; common when all random access and
// sized; any forward_list makes it forward and (all common, not all
// bidirectional) common
static_assert(random_sized_common<decltype(views::zip(vec(), vec()))>);
static_assert(std::ranges::bidirectional_range<decltype(views::zip(vec(), lst()))> && !std::ranges::common_range<decltype(views::zip(vec(), lst()))>);
static_assert(std::ranges::forward_range<decltype(views::zip(vec(), fwd()))> && std::ranges::common_range<decltype(views::zip(vec(), fwd()))>);
static_assert(std::ranges::common_range<decltype(views::zip(lst()))>);
static_assert(std::ranges::borrowed_range<decltype(views::zip(std::declval<S>(), std::declval<S>()))>);
static_assert(!std::ranges::borrowed_range<decltype(views::zip(std::declval<S>(), views::repeat(1)))>);
static_assert(std::ranges::input_range<decltype(views::zip(vec(), gen()))> && !std::ranges::forward_range<decltype(views::zip(vec(), gen()))>);
static_assert(std::ranges::random_access_range<decltype(views::zip_transform(std::plus<>(), vec(), vec()))>);
static_assert(!std::ranges::borrowed_range<decltype(views::zip_transform(std::negate<>(), std::declval<S>()))>);

// adjacent: mirrors the base (forward at least); common when the base is
static_assert(random_sized_common<decltype(vec() | views::pairwise)>);
static_assert(std::ranges::bidirectional_range<decltype(lst() | views::adjacent<3>)> && std::ranges::common_range<decltype(lst() | views::adjacent<3>)>);
static_assert(std::ranges::forward_range<decltype(fwd() | views::pairwise)> && !std::ranges::bidirectional_range<decltype(fwd() | views::pairwise)>);
static_assert(std::ranges::borrowed_range<decltype(std::declval<S>() | views::pairwise)>);
static_assert(random_sized_common<decltype(vec() | views::pairwise_transform(std::plus<>()))>);

// chunk: the input form is input with a default_sentinel end; the forward
// form mirrors, common when common and sized
static_assert(random_sized_common<decltype(vec() | views::chunk(2))>);
static_assert(std::ranges::bidirectional_range<decltype(lst() | views::chunk(2))> && std::ranges::common_range<decltype(lst() | views::chunk(2))>);
static_assert(std::ranges::forward_range<decltype(fwd() | views::chunk(2))> && std::ranges::common_range<decltype(fwd() | views::chunk(2))>);
static_assert(std::ranges::input_range<decltype(gen() | views::chunk(2))> && !std::ranges::forward_range<decltype(gen() | views::chunk(2))>);
static_assert(std::same_as<std::ranges::sentinel_t<decltype(gen() | views::chunk(2))>, std::default_sentinel_t>);
static_assert(std::ranges::borrowed_range<decltype(std::declval<S>() | views::chunk(2))>);

// slide: forward at least, mirrors; a span of a contiguous base
static_assert(random_sized_common<decltype(vec() | views::slide(2))>);
static_assert(std::ranges::bidirectional_range<decltype(lst() | views::slide(2))> && std::ranges::common_range<decltype(lst() | views::slide(2))>);
static_assert(std::ranges::forward_range<decltype(fwd() | views::slide(2))> && std::ranges::common_range<decltype(fwd() | views::slide(2))>);
static_assert(std::ranges::borrowed_range<decltype(std::declval<S>() | views::slide(2))>);

// chunk_by: bidirectional when the base is, else forward; common when the
// base is; never sized; not const-iterable
static_assert(std::ranges::bidirectional_range<decltype(vec() | views::chunk_by(std::ranges::less()))>);
static_assert(!std::ranges::random_access_range<decltype(vec() | views::chunk_by(std::ranges::less()))>);
static_assert(!std::ranges::sized_range<decltype(vec() | views::chunk_by(std::ranges::less()))>);
static_assert(std::ranges::common_range<decltype(vec() | views::chunk_by(std::ranges::less()))>);
static_assert(!std::ranges::range<const decltype(vec() | views::chunk_by(std::ranges::less()))>);
static_assert(std::ranges::forward_range<decltype(fwd() | views::chunk_by(std::ranges::less()))> && !std::ranges::bidirectional_range<decltype(fwd() | views::chunk_by(std::ranges::less()))>);

// stride: mirrors; common when common and (sized or not bidirectional)
static_assert(random_sized_common<decltype(vec() | views::stride(2))>);
static_assert(std::ranges::bidirectional_range<decltype(lst() | views::stride(2))> && std::ranges::common_range<decltype(lst() | views::stride(2))>);
static_assert(std::ranges::common_range<decltype(fwd() | views::stride(2))>);
static_assert(std::ranges::input_range<decltype(gen() | views::stride(2))> && !std::ranges::common_range<decltype(gen() | views::stride(2))>);
static_assert(std::ranges::borrowed_range<decltype(std::declval<S>() | views::stride(2))>);

// join_with: bidirectional over bidirectional common inner ranges; common
// when outer and inner are forward and common; not sized; input over a
// single-pass outer range
using Strings = std::ranges::ref_view<std::vector<std::string>>;
static_assert(std::ranges::bidirectional_range<decltype(std::declval<Strings>() | views::join_with(','))>);
static_assert(std::ranges::common_range<decltype(std::declval<Strings>() | views::join_with(','))>);
static_assert(!std::ranges::sized_range<decltype(std::declval<Strings>() | views::join_with(','))>);
static_assert(std::ranges::range<const decltype(std::declval<Strings>() | views::join_with(','))>);

// cartesian_product: random access when all are and the rest sized;
// common when the first is a common argument; sized when all are
static_assert(random_sized_common<decltype(views::cartesian_product(vec(), vec()))>);
static_assert(std::ranges::bidirectional_range<decltype(views::cartesian_product(lst(), vec()))>);
static_assert(std::ranges::forward_range<decltype(views::cartesian_product(fwd(), vec()))> && !std::ranges::bidirectional_range<decltype(views::cartesian_product(fwd(), vec()))>);
static_assert(std::ranges::input_range<decltype(views::cartesian_product(gen(), vec()))> && !std::ranges::forward_range<decltype(views::cartesian_product(gen(), vec()))>);
static_assert(!std::ranges::borrowed_range<decltype(views::cartesian_product(std::declval<S>(), std::declval<S>()))>);

// repeat: random access; sized and common when bounded
static_assert(random_sized_common<decltype(views::repeat(1, 3))>);
static_assert(std::ranges::random_access_range<decltype(views::repeat(1))> && !std::ranges::common_range<decltype(views::repeat(1))>);

// as_const, as_rvalue: sized, common and borrowed as the base
static_assert(random_sized_common<decltype(vec() | views::take(2) | views::as_const)>);
static_assert(std::ranges::contiguous_range<decltype(vec() | views::take(2) | views::as_const)>);
static_assert(random_sized_common<decltype(vec() | views::as_rvalue)>);
static_assert(std::ranges::input_range<decltype(gen() | views::as_rvalue)> && !std::ranges::common_range<decltype(gen() | views::as_rvalue)>);
static_assert(std::ranges::borrowed_range<decltype(std::declval<S>() | views::as_rvalue)>);

// A range of the library's own refused where the wording asks for forward
// (a generator: single pass)
template<class R, class A>
concept Takes = requires(R&& r, A a) { std::forward<R>(r) | a; };
static_assert(!Takes<sgcl::generator<int>, decltype(views::pairwise)>);
static_assert(!Takes<sgcl::generator<int>, decltype(views::slide(2))>);
static_assert(!Takes<sgcl::generator<int>, decltype(views::chunk_by(std::ranges::less()))>);
static_assert(Takes<sgcl::generator<int>, decltype(views::enumerate)>);
static_assert(Takes<sgcl::generator<int>, decltype(views::stride(2))>);
static_assert(Takes<sgcl::generator<int>, decltype(views::chunk(2))>);

// The standard's closures composed with the library's, in both orders
TEST(Ranges23Composition, ClosuresInBothOrders) {
    std::vector<int> v{0, 1, 2, 3, 4, 5, 6, 7};
    auto odd = [](int x) { return x % 2 == 1; };
    auto p = views::filter(odd) | views::enumerate | views::stride(2);
    EXPECT_EQ(values(v | p), (std::vector<std::tuple<std::ptrdiff_t, int>>{{0, 1}, {2, 5}}));
    auto q = views::stride(2) | views::transform([](int x) { return x * 10; });
    EXPECT_EQ(values(v | q), (std::vector<int>{0, 20, 40, 60}));
    auto r = views::chunk(3) | views::transform([](auto c) { return std::ranges::distance(c); }) | ranges::to<std::vector<std::ptrdiff_t>>();
    EXPECT_EQ(v | r, (std::vector<std::ptrdiff_t>{3, 3, 2}));
    auto s = views::reverse | views::pairwise_transform(std::minus<>()) | views::take(2);
    EXPECT_EQ(values(v | s), (std::vector<int>{1, 1}));
    // a closure applied as a function
    EXPECT_EQ(values(views::enumerate(v | views::take(1))), (std::vector<std::tuple<std::ptrdiff_t, int>>{{0, 0}}));
    EXPECT_EQ(values(views::stride(v, 4)), (std::vector<int>{0, 4}));
}
