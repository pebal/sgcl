//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// submdspan (C++26 [mdspan.sub], sgcl/core/mdspan.h): every kind of slice
// (an index, full_extent, a pair [first, last), a strided_slice) on the
// three layouts, rank 1 to 3, against the definition worked out by index
// arithmetic: element (i...) of the result is the source's element at
// (first_k + i_k stride_k) for every kept dimension k and at the index for
// a removed one; the extents (last - first, or 1 + (extent - 1) / stride,
// 0 for an empty strided_slice); the layout of the result by the rules
// (layout_left kept when the kept dimensions come first, whole but the
// last, which is a unit-stride range, indices after; layout_right
// mirrored; else layout_stride), and the static extents an integral
// constant gives.
#include <tests/numeric/common.h>

namespace {
    using namespace numeric_test;

    template<class M, size_t... P>
    auto& at(const M& m, const std::array<size_t, sizeof...(P)>& i, std::index_sequence<P...>) {
        return m[std::array<size_t, sizeof...(P)>{i[P]...}];
    }

    template<class M>
    auto& at(const M& m, const std::array<size_t, M::rank()>& i) {
        return at(m, i, std::make_index_sequence<M::rank()>());
    }

    // A slice of one dimension, as data: what the test builds and what the
    // definition reads
    struct Cut {
        int kind;   // 0 index, 1 full, 2 pair, 3 strided
        size_t a = 0, b = 0, s = 1;   // index a; pair [a, b); strided {a, b, s}
    };

    size_t cut_extent(const Cut& c, size_t extent) {
        switch (c.kind) {
            case 1: return extent;
            case 2: return c.b - c.a;
            case 3: return c.b == 0 ? 0 : 1 + (c.b - 1) / c.s;
            default: return 0;
        }
    }

    size_t cut_first(const Cut& c) {
        return c.kind == 1 ? 0 : c.a;
    }

    size_t cut_step(const Cut& c) {
        return c.kind == 3 ? c.s : 1;
    }

    // The source index of the result's index i, by the definition
    template<size_t R>
    std::array<size_t, R> source_index(const std::array<Cut, R>& cuts, const size_t* i) {
        std::array<size_t, R> s{};
        size_t k = 0;
        for (size_t r = 0; r < R; ++r) {
            if (cuts[r].kind == 0) {
                s[r] = cuts[r].a;
            } else {
                s[r] = cut_first(cuts[r]) + i[k++] * cut_step(cuts[r]);
            }
        }
        return s;
    }

    template<class F>
    void with_slice(const Cut& c, F f) {
        switch (c.kind) {
            case 0: f(c.a); break;
            case 1: f(full_extent); break;
            case 2: f(std::pair{c.a, c.b}); break;
            default: f(strided_slice{c.a, c.b, c.s}); break;
        }
    }

    // Every element of the result against the source by the definition
    template<class Src, class Sub, size_t R>
    void check_sub(const Src& src, const Sub& sub, const std::array<Cut, R>& cuts) {
        size_t k = 0;
        for (size_t r = 0; r < R; ++r) {
            if (cuts[r].kind != 0) {
                ASSERT_EQ(size_t(sub.extent(k)), cut_extent(cuts[r], size_t(src.extent(r)))) << "dimension " << r;
                ++k;
            }
        }
        ASSERT_EQ(Sub::rank(), k);
        constexpr size_t SR = Sub::rank();
        std::array<size_t, SR> i{};
        size_t total = 1;
        for (size_t d = 0; d < SR; ++d) {
            total *= size_t(sub.extent(d));
        }
        for (size_t n = 0; n < total; ++n) {
            const auto s = source_index<R>(cuts, i.data());
            ASSERT_EQ(&at(sub, i), &at(src, s));
            for (size_t d = SR; d-- > 0;) {
                if (++i[d] < size_t(sub.extent(d))) {
                    break;
                }
                i[d] = 0;
            }
        }
    }

    // Every combination of cuts of a rank-2 source of extents 4 x 5
    std::vector<Cut> cuts_of(size_t extent) {
        std::vector<Cut> out;
        for (size_t a = 0; a < extent; ++a) {
            out.push_back({0, a});
        }
        out.push_back({1});
        out.push_back({2, 0, extent});
        out.push_back({2, 1, extent - 1});
        out.push_back({2, extent, extent});   // empty, at the end
        out.push_back({3, 0, extent, 2});
        out.push_back({3, 1, extent - 1, 3});
        out.push_back({3, 0, 0, 1});          // empty
        out.push_back({3, 2, 1, 5});          // stride past the extent: one element
        return out;
    }

    template<class Layout>
    void every_rank2_combination() {
        std::vector<int> data(64);
        using M = typename Layout::template mapping<dims<2>>;
        mdspan<int, dims<2>, Layout> src(data.data(), M(dims<2>(4, 5)));
        for (const Cut& c0 : cuts_of(4)) {
            for (const Cut& c1 : cuts_of(5)) {
                const std::array<Cut, 2> cuts{c0, c1};
                with_slice(c0, [&](auto s0) {
                    with_slice(c1, [&](auto s1) {
                        auto sub = submdspan(src, s0, s1);
                        check_sub(src, sub, cuts);
                    });
                });
            }
        }
    }
}

TEST(NumericSubmdspan, EveryRank2CombinationLayoutRight) {
    every_rank2_combination<layout_right>();
}

TEST(NumericSubmdspan, EveryRank2CombinationLayoutLeft) {
    every_rank2_combination<layout_left>();
}

TEST(NumericSubmdspan, EveryRank2CombinationLayoutStride) {
    std::vector<int> data(64);
    using M = layout_stride::mapping<dims<2>>;
    mdspan<int, dims<2>, layout_stride> src(data.data(), M(dims<2>(4, 5), std::array<size_t, 2>{1, 7}));   // padded columns
    for (const Cut& c0 : cuts_of(4)) {
        for (const Cut& c1 : cuts_of(5)) {
            const std::array<Cut, 2> cuts{c0, c1};
            with_slice(c0, [&](auto s0) { with_slice(c1, [&](auto s1) { check_sub(src, submdspan(src, s0, s1), cuts); }); });
        }
    }
}

// Rank 3, a sample of the combinations, and the layouts the rules give
TEST(NumericSubmdspan, Rank3AndTheResultsLayouts) {
    std::vector<int> data(120);
    mdspan<int, extents<size_t, 3, 4, 5>> right(data.data());
    mdspan<int, extents<size_t, 3, 4, 5>, layout_left> left(data.data());
    // layout_right: indices first, then a unit-stride range, then whole
    auto a = submdspan(right, 1, std::pair{1, 3}, full_extent);
    static_assert(std::is_same_v<decltype(a)::layout_type, layout_right>);
    check_sub(right, a, std::array<Cut, 3>{Cut{0, 1}, Cut{2, 1, 3}, Cut{1}});
    auto b = submdspan(right, full_extent, 2, full_extent);   // a hole between: strided
    static_assert(std::is_same_v<decltype(b)::layout_type, layout_stride>);
    check_sub(right, b, std::array<Cut, 3>{Cut{1}, Cut{0, 2}, Cut{1}});
    auto c = submdspan(right, 0, 1, 2);   // every dimension removed: rank 0
    static_assert(decltype(c)::rank() == 0);
    EXPECT_EQ((&c[std::array<size_t, 0>{}]), &data[0 * 20 + 1 * 5 + 2]);
    auto d = submdspan(right, 2, 3, strided_slice{1, 4, 2});   // a stride: strided
    static_assert(std::is_same_v<decltype(d)::layout_type, layout_stride>);
    check_sub(right, d, std::array<Cut, 3>{Cut{0, 2}, Cut{0, 3}, Cut{3, 1, 4, 2}});
    // layout_left: whole first, then a unit-stride range, then indices
    auto e = submdspan(left, full_extent, std::pair{0, 2}, 4);
    static_assert(std::is_same_v<decltype(e)::layout_type, layout_left>);
    check_sub(left, e, std::array<Cut, 3>{Cut{1}, Cut{2, 0, 2}, Cut{0, 4}});
    auto f = submdspan(left, 1, full_extent, full_extent);
    static_assert(std::is_same_v<decltype(f)::layout_type, layout_stride>);
    check_sub(left, f, std::array<Cut, 3>{Cut{0, 1}, Cut{1}, Cut{1}});
    // a strided_slice of an integral-constant stride 1 is unit-stride
    auto g = submdspan(right, 0, 0, strided_slice{1, 3, std::integral_constant<size_t, 1>()});
    static_assert(std::is_same_v<decltype(g)::layout_type, layout_right>);
    EXPECT_EQ(g.extent(0), 3u);
}

// Static extents: whole dimensions keep theirs; a pair of integral
// constants and a strided_slice of constants give one; anything else is
// dynamic
TEST(NumericSubmdspan, StaticExtents) {
    std::vector<int> data(120);
    mdspan<int, extents<size_t, 3, dynamic_extent, 5>> src(data.data(), 4);
    using C1 = std::integral_constant<size_t, 1>;
    using C3 = std::integral_constant<size_t, 3>;
    using C2 = std::integral_constant<size_t, 2>;
    auto a = submdspan(src, full_extent, full_extent, std::tuple{C1(), C3()});
    static_assert(decltype(a)::static_extent(0) == 3 && decltype(a)::static_extent(1) == dynamic_extent && decltype(a)::static_extent(2) == 2);
    auto b = submdspan(src, std::pair{0, 2}, 1, strided_slice{C1(), C3(), C2()});
    static_assert(decltype(b)::static_extent(0) == dynamic_extent && decltype(b)::static_extent(1) == 2);   // 1 + (3 - 1) / 2
    auto c = submdspan(src, 0, 0, strided_slice{0, std::integral_constant<size_t, 0>(), 7});
    static_assert(decltype(c)::static_extent(0) == 0);
    auto e = submdspan_extents(src.extents(), 1, full_extent, std::pair{1, 4});
    static_assert(decltype(e)::rank() == 2);
    EXPECT_EQ(e.extent(0), 4u);
    EXPECT_EQ(e.extent(1), 3u);
    EXPECT_EQ(b.extent(1), 2u);
    EXPECT_EQ(c.extent(0), 0u);
}

// The offset of an empty slice at a dimension's end does not index past
// the source (the definition sums first_k stride_k)
TEST(NumericSubmdspan, EmptyAtTheEnd) {
    std::vector<int> data(20);
    mdspan<int, dims<2>> src(data.data(), 4, 5);
    auto s = submdspan(src, std::pair{4, 4}, full_extent);
    EXPECT_TRUE(s.empty());
    EXPECT_EQ(s.data_handle(), data.data() + 20);
}
