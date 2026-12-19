//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// extents, the three layouts, default_accessor and mdspan (C++23
// [views.multidim], sgcl/core/mdspan.h): the members at their boundaries
// against the wording's definitions worked out by hand (layout_right's
// stride r is the product of the extents after r, layout_left's of those
// before; REQUIRED-SPAN-SIZE is 1 plus the sum of (extent - 1) stride, 0
// for an empty space), and in tests_numeric26_own against std::mdspan
// (libc++) on the same shapes, every index.
#include <tests/numeric/common.h>

namespace {
    using namespace numeric_test;

    // Every multidimensional index of extents e, in row-major order
    template<class E, class F>
    void each_index(const E& e, F f) {
        constexpr size_t rank = E::rank();
        std::array<size_t, rank> i{};
        size_t total = 1;
        for (size_t r = 0; r < rank; ++r) {
            total *= size_t(e.extent(r));
        }
        for (size_t n = 0; n < total; ++n) {
            f(i);
            for (size_t r = rank; r-- > 0;) {
                if (++i[r] < size_t(e.extent(r))) {
                    break;
                }
                i[r] = 0;
            }
        }
    }

    template<class M, size_t... P>
    auto call(const M& m, const std::array<size_t, sizeof...(P)>& i, std::index_sequence<P...>) {
        return m(i[P]...);
    }

    template<class M>
    auto call(const M& m, const std::array<size_t, M::extents_type::rank()>& i) {
        return call(m, i, std::make_index_sequence<M::extents_type::rank()>());
    }
}

TEST(NumericMdspan, Extents) {
    using E = extents<int, 3, dynamic_extent, 5>;
    static_assert(E::rank() == 3 && E::rank_dynamic() == 1);
    static_assert(E::static_extent(0) == 3 && E::static_extent(1) == dynamic_extent);
    static_assert(std::is_same_v<E::index_type, int> && std::is_same_v<E::size_type, unsigned> && std::is_same_v<E::rank_type, size_t>);
    static_assert(std::is_trivially_copyable_v<E> && std::regular<E>);
    constexpr E a(4);          // the dynamic extents alone
    constexpr E b(3, 4, 5);    // every extent
    static_assert(a.extent(0) == 3 && a.extent(1) == 4 && a.extent(2) == 5);
    static_assert(a == b);
    static_assert(E(std::array<int, 1>{7}).extent(1) == 7);
    int dyn[] = {9};
    EXPECT_EQ(E(std::span<int, 1>(dyn)).extent(1), 9);
    // conversions: to dynamic implicitly, to static explicitly
    constexpr dextents<long, 3> d = b;
    static_assert(d.extent(2) == 5 && d == b);
    static_assert(!std::is_convertible_v<dextents<int, 3>, E>);
    static_assert(std::is_constructible_v<E, dextents<int, 3>>);
    static_assert(!std::is_constructible_v<E, extents<int, 4, dynamic_extent, 5>>);   // 3 against 4
    static_assert(!std::is_convertible_v<extents<long, 3, 4, 5>, extents<int, 3, 4, 5>>);   // a narrower index type: explicit
    static_assert(extents<int, 3, 4>() != extents<int, 3, 5>());
    static_assert(extents<int>() == extents<long>());
    static_assert(extents<int, 2>() != extents<int, 2, 1>());   // ranks differ
    // dextents and C++26's dims
    static_assert(std::is_same_v<dextents<size_t, 2>, extents<size_t, dynamic_extent, dynamic_extent>>);
    static_assert(std::is_same_v<dims<2>, dextents<size_t, 2>>);
    static_assert(std::is_same_v<dims<1, int>, dextents<int, 1>>);
    // rank 0: one element
    static_assert(extents<int>::rank() == 0);
#if !defined(SGCL_NUMERIC_STD_MDSPAN)
    // static extents cost nothing in the object; a dynamic one an index
    static_assert(sizeof(extents<int, 3, 4>) == 1 && sizeof(extents<int, 3, dynamic_extent>) == 4);
    static_assert(sizeof(layout_right::mapping<extents<int, 3, 4>>) == 1);
#endif
    SUCCEED();
}

// The deduction guide: size_t extents, dynamic for integers (C++26, P3029:
// static for an integral constant)
TEST(NumericMdspan, ExtentsDeduction) {
    extents e1(2, 3);
    static_assert(std::is_same_v<decltype(e1), dextents<size_t, 2>>);
#if !defined(SGCL_NUMERIC_STD_MDSPAN) || __cplusplus > 202302L
    extents e2(std::integral_constant<size_t, 4>(), 3);
    static_assert(decltype(e2)::static_extent(0) == 4 && decltype(e2)::static_extent(1) == dynamic_extent);
#endif
    EXPECT_EQ(e1.extent(1), 3u);
}

TEST(NumericMdspan, LayoutRight) {
    using E = extents<int, 2, dynamic_extent, 4>;
    using M = layout_right::mapping<E>;
    static_assert(std::is_trivially_copyable_v<M> && std::regular<M>);
    static_assert(M::is_always_unique() && M::is_always_exhaustive() && M::is_always_strided());
    constexpr M m(E(3));
    static_assert(m.stride(0) == 12 && m.stride(1) == 4 && m.stride(2) == 1);
    static_assert(m.required_span_size() == 24);
    static_assert(m(1, 2, 3) == 1 * 12 + 2 * 4 + 3);
    int seen = 0;
    each_index(m.extents(), [&](const std::array<size_t, 3>& i) { EXPECT_EQ(call(m, i), seen++); });
    // an empty space
    constexpr layout_right::mapping<dextents<int, 2>> empty(dextents<int, 2>(3, 0));
    static_assert(empty.required_span_size() == 0);
    // rank 0: one element at 0
    constexpr layout_right::mapping<extents<int>> scalar;
    static_assert(scalar.required_span_size() == 1 && scalar() == 0);
    // from layout_left of rank 1, from layout_stride with its strides
    static_assert(std::is_convertible_v<layout_left::mapping<dextents<int, 1>>, layout_right::mapping<dextents<int, 1>>>);
    static_assert(!std::is_constructible_v<layout_right::mapping<dextents<int, 2>>, layout_left::mapping<dextents<int, 2>>>);
    const layout_stride::mapping<E> s(E(3), std::array<int, 3>{12, 4, 1});
    const M from(s);
    EXPECT_TRUE(from == m);
}

TEST(NumericMdspan, LayoutLeft) {
    using E = dextents<size_t, 3>;
    using M = layout_left::mapping<E>;
    constexpr M m(E(2, 3, 4));
    static_assert(m.stride(0) == 1 && m.stride(1) == 2 && m.stride(2) == 6);
    static_assert(m.required_span_size() == 24);
    static_assert(m(1, 2, 3) == 1 + 2 * 2 + 3 * 6);
    // every offset once: exhaustive and unique
    std::vector<int> hits(24);
    each_index(m.extents(), [&](const std::array<size_t, 3>& i) { ++hits[call(m, i)]; });
    for (int h : hits) {
        EXPECT_EQ(h, 1);
    }
    static_assert(M(E(2, 3, 4)) == layout_left::mapping<extents<size_t, 2, 3, 4>>());
}

TEST(NumericMdspan, LayoutStride) {
    using E = dextents<int, 2>;
    using M = layout_stride::mapping<E>;
    static_assert(M::is_always_unique() && !M::is_always_exhaustive() && M::is_always_strided());
    const M padded(E(3, 4), std::array<int, 2>{5, 1});   // rows of 4 in rows of 5
    EXPECT_EQ(padded.required_span_size(), 2 * 5 + 3 * 1 + 1);
    EXPECT_FALSE(padded.is_exhaustive());
    EXPECT_EQ(padded(2, 3), 13);
    const M column(E(3, 4), std::array<int, 2>{1, 3});   // layout_left's strides
    EXPECT_TRUE(column.is_exhaustive());
    EXPECT_TRUE(column == layout_left::mapping<E>(E(3, 4)));
    EXPECT_FALSE(column == layout_right::mapping<E>(E(3, 4)));
    // exhaustive as defined ([mdspan.layout.reqmts]: every offset below the
    // span is an index's): a dimension of extent 1 with any stride, an
    // empty space
    EXPECT_TRUE(M(E(1, 4), std::array<int, 2>{1, 1}).is_exhaustive());
    EXPECT_TRUE(M(E(1, 1), std::array<int, 2>{7, 5}).is_exhaustive());
    EXPECT_TRUE(M(E(0, 3), std::array<int, 2>{4, 1}).is_exhaustive());
    EXPECT_FALSE(M(E(2, 1), std::array<int, 2>{2, 1}).is_exhaustive());
    // the default: layout_right's strides
    const layout_stride::mapping<extents<int, 2, 3>> d;
    EXPECT_EQ(d.stride(0), 3);
    EXPECT_EQ(d.stride(1), 1);
    EXPECT_EQ(d.strides()[0], 3);
    // empty: 0; rank 0: 1
    EXPECT_EQ(M(E(0, 4), std::array<int, 2>{4, 1}).required_span_size(), 0);
    EXPECT_EQ(layout_stride::mapping<extents<int>>().required_span_size(), 1);
    // from any strided mapping
    const M from_right(layout_right::mapping<E>(E(2, 7)));
    EXPECT_EQ(from_right.stride(0), 7);
    static_assert(std::is_convertible_v<layout_right::mapping<E>, M>);
}

TEST(NumericMdspan, DefaultAccessor) {
    int a[4] = {1, 2, 3, 4};
    default_accessor<int> acc;
    EXPECT_EQ(acc.access(a, 2), 3);
    EXPECT_EQ(acc.offset(a, 3), a + 3);
    default_accessor<const int> c = acc;   // int to const int
    EXPECT_EQ(c.access(a, 0), 1);
    static_assert(!std::is_constructible_v<default_accessor<int>, default_accessor<const int>>);
    static_assert(std::is_trivially_copyable_v<default_accessor<int>> && std::semiregular<default_accessor<int>>);
}

TEST(NumericMdspan, Mdspan) {
    int a[24];
    for (int i : range(24)) {
        a[i] = i;
    }
    mdspan<int, extents<size_t, 2, dynamic_extent, 4>> m(a, 3);
    static_assert(decltype(m)::rank() == 3 && decltype(m)::rank_dynamic() == 1);
    EXPECT_EQ(m.extent(1), 3u);
    EXPECT_EQ(m.size(), 24u);
    EXPECT_FALSE(m.empty());
    EXPECT_EQ((m[std::array{1, 2, 3}]), 1 * 12 + 2 * 4 + 3);
    std::array<size_t, 3> idx{1, 0, 2};
    EXPECT_EQ((m[std::span<size_t, 3>(idx)]), 14);
#if defined(__cpp_multidimensional_subscript)
    EXPECT_EQ((m[1, 2, 3]), 23);
#endif
    EXPECT_EQ(m.data_handle(), a);
    EXPECT_TRUE(m.is_exhaustive() && m.is_unique() && m.is_strided());
    EXPECT_EQ(m.stride(0), 12u);
    // the forms of the constructor
    mdspan<int, dextents<int, 2>> by_array(a, std::array{4, 6});
    mdspan<int, dextents<int, 2>> by_extents(a, dextents<int, 2>(4, 6));
    mdspan<int, dextents<int, 2>, layout_left> by_mapping(a, layout_left::mapping<dextents<int, 2>>(dextents<int, 2>(4, 6)));
    EXPECT_EQ((by_array[std::array{3, 5}]), 23);
    EXPECT_EQ((by_extents[std::array{3, 5}]), 23);
    EXPECT_EQ((by_mapping[std::array{3, 5}]), 23);
    // to const, to dynamic
    mdspan<const int, dextents<size_t, 3>> view = m;
    EXPECT_EQ((view[std::array{1, 2, 3}]), 23);
    static_assert(!std::is_convertible_v<mdspan<const int, dextents<size_t, 3>>, mdspan<int, dextents<size_t, 3>>>);
    // default: rank_dynamic() > 0 only
    mdspan<int, dims<2>> none;
    EXPECT_TRUE(none.empty());
    EXPECT_EQ(none.data_handle(), nullptr);
    static_assert(!std::is_default_constructible_v<mdspan<int, extents<int, 2>>>);
    mdspan<int, dims<2>> other(a + 1, 2, 2);
    swap(none, other);
    EXPECT_EQ(none.data_handle(), a + 1);
    EXPECT_TRUE(other.empty());
    // rank 0
    mdspan<int, extents<size_t>> one(a + 5);
    EXPECT_EQ(one.size(), 1u);
    EXPECT_EQ((one[std::array<size_t, 0>{}]), 5);
    static_assert(std::is_trivially_copyable_v<mdspan<int, dims<2>>>);
}

TEST(NumericMdspan, Deduction) {
    int a[6] = {};
    mdspan m1(a);
    static_assert(std::is_same_v<decltype(m1), mdspan<int, extents<size_t, 6>>>);
    int* p = a;
    mdspan m2(p);
    static_assert(std::is_same_v<decltype(m2), mdspan<int, extents<size_t>>>);
    mdspan m3(p, 2, 3);
    static_assert(std::is_same_v<decltype(m3), mdspan<int, dextents<size_t, 2>>>);
    mdspan m4(p, std::array{2, 3});
    static_assert(std::is_same_v<decltype(m4), mdspan<int, dextents<size_t, 2>>>);
    mdspan m5(p, extents<int, 2, 3>());
    static_assert(std::is_same_v<decltype(m5), mdspan<int, extents<int, 2, 3>>>);
    mdspan m6(p, layout_left::mapping<extents<int, 2, 3>>());
    static_assert(std::is_same_v<decltype(m6), mdspan<int, extents<int, 2, 3>, layout_left>>);
    EXPECT_EQ(m3.extent(1), 3u);
}

#if SGCL_NUMERIC_ORACLE && defined(__cpp_lib_mdspan)
// The own mdspan against libc++'s on the same shapes and data: every
// index's offset, the strides, the sizes, exhaustiveness
TEST(NumericMdspan, AgainstTheStandardLibrary) {
    std::vector<int> data(1000);
    for (int i : range(1000)) {
        data[size_t(i)] = i;
    }
    const auto compare = [&](auto own, auto oracle) {
        ASSERT_EQ(own.size(), oracle.size());
        ASSERT_EQ(own.mapping().required_span_size(), oracle.mapping().required_span_size());
#if defined(_LIBCPP_VERSION) && _LIBCPP_VERSION >= 230000
        // layout_stride's is_exhaustive as the definition of exhaustive (an
        // empty space, dimensions of extent 1): libc++ 23; the older libc++
        // follows C++23's permutation wording, which says no there
        ASSERT_EQ(own.is_exhaustive(), oracle.is_exhaustive());
#endif
        for (size_t r = 0; r < own.rank(); ++r) {
            ASSERT_EQ(own.stride(r), oracle.stride(r));
        }
        each_index(own.extents(), [&](const auto& i) { ASSERT_EQ(own[i], oracle[i]); });
    };
    for (size_t a : {0, 1, 3}) {
        for (size_t b : {1, 2, 5}) {
            for (size_t c : {1, 4}) {
                compare(mdspan<int, dims<3>>(data.data(), a, b, c), std::mdspan<int, std::dextents<size_t, 3>>(data.data(), a, b, c));
                compare(mdspan<int, dims<3>, layout_left>(data.data(), a, b, c),
                        std::mdspan<int, std::dextents<size_t, 3>, std::layout_left>(data.data(), a, b, c));
                const std::array<size_t, 3> s{b * c * 2, c + 1, 1};
                compare(mdspan<int, dims<3>, layout_stride>(data.data(), layout_stride::mapping<dims<3>>(dims<3>(a, b, c), s)),
                        std::mdspan<int, std::dextents<size_t, 3>, std::layout_stride>(
                            data.data(), std::layout_stride::mapping<std::dextents<size_t, 3>>(std::dextents<size_t, 3>(a, b, c), s)));
            }
        }
    }
}
#endif
