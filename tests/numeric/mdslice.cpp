//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// mdslice<T, Rank> (sgcl/core/mdspan.h, the library's own): the element at
// an index is element sum(i_r stride_r) of the slice (row-major strides by
// default: the product of the extents after r); its parts, rows and the
// transposition against that arithmetic; the refusals of a shape that does
// not fit; and the slice's owner kept alive by the mdslice alone.
#include <tests/numeric/common.h>

namespace {
    using namespace numeric_test;
}

TEST(NumericMdslice, Layout) {
    static_assert(sizeof(mdslice<double, 2>) == sizeof(slice<double>) + 2 * sizeof(size_t) + 2 * sizeof(ptrdiff_t));
    static_assert(sizeof(mdslice<double, 2>) == 56 && sizeof(mdslice<int, 3>) == 72);
    SUCCEED();
}

TEST(NumericMdslice, RowMajor) {
    vector<double> v = {1, 2, 3, 4, 5, 6};
    mdslice<double> m(v, {2, 3});
    EXPECT_EQ(m.extent(0), 2u);
    EXPECT_EQ(m.extent(1), 3u);
    EXPECT_EQ(m.stride(0), 3);
    EXPECT_EQ(m.stride(1), 1);
    EXPECT_EQ(m.size(), 6u);
    EXPECT_FALSE(m.empty());
    EXPECT_TRUE(m.contiguous());
    EXPECT_EQ(m.rank(), 2u);
    for (size_t i = 0; i < 2; ++i) {
        for (size_t j = 0; j < 3; ++j) {
            EXPECT_EQ(m(i, j), v[i * 3 + j]);   // row-major: i * 3 + j
        }
    }
#if defined(__cpp_multidimensional_subscript)
    EXPECT_EQ((m[1, 2]), 6);
#endif
    m(0, 1) = 20;   // the elements are the vector's
    EXPECT_EQ(v[1], 20);
    EXPECT_EQ(m.at({1, 0}), 4);
    EXPECT_THROW(m.at({2, 0}), out_of_range);
    EXPECT_THROW(m.at({0, 3}), out_of_range);
    EXPECT_EQ(m.elements().data(), v.data());
    EXPECT_EQ(m.elements().size(), 6u);
    mdslice<double, 1> line(v, {6});
    EXPECT_EQ(line[4], 5);
    mdslice<int, 3> cube;
    EXPECT_TRUE(cube.empty());
    EXPECT_EQ(cube.extent(2), 0u);
}

// A shape that does not fit: length_error, with no overflow of the product
TEST(NumericMdslice, Refusals) {
    vector<int> v(12);
    EXPECT_THROW((mdslice<int>(v, {5, 3})), length_error);
    EXPECT_THROW((mdslice<int>(v, {2, 5})), length_error);
    EXPECT_THROW((mdslice<int>(v, {size_t(1) << 33, size_t(1) << 33})), length_error);   // 2^66: overflows, refused
    EXPECT_NO_THROW((mdslice<int>(v, {3, 4})));
    EXPECT_NO_THROW((mdslice<int>(v, {12, 1})));
    // any strides: what they reach must lie in the slice
    EXPECT_NO_THROW((mdslice<int>(v, {3, 2}, {4, 1})));     // reaches 2 * 4 + 1 = 9
    EXPECT_THROW((mdslice<int>(v, {3, 4}, {5, 1})), length_error);   // reaches 13
    EXPECT_THROW((mdslice<int>(v, {2, 2}, {-1, 1})), length_error);   // below the start
    EXPECT_THROW((mdslice<int>(v, {2, 2}, {PTRDIFF_MAX, 1})), length_error);   // overflow
    EXPECT_NO_THROW((mdslice<int>(v, {0, 5}, {100, 100})));   // empty: reaches nothing
    EXPECT_NO_THROW((mdslice<int>(v, {3, 3}, {0, 1})));       // a repeated row (stride 0)
    vector<int> none;
    EXPECT_NO_THROW((mdslice<int>(none, {0, 7})));
}

TEST(NumericMdslice, Strided) {
    vector<int> v;
    for (int i : range(20)) {
        v.push_back(i);
    }
    mdslice<int> m(v, {3, 4}, {5, 1});   // a 3 x 4 block of a 4 x 5 image
    EXPECT_FALSE(m.contiguous());
    for (size_t i = 0; i < 3; ++i) {
        for (size_t j = 0; j < 4; ++j) {
            EXPECT_EQ(m(i, j), int(i * 5 + j));
        }
    }
}

// A part, a row and the transposition by index arithmetic; each keeps the
// owner and its elements() covers what it reaches
TEST(NumericMdslice, PartsRowsTransposition) {
    vector<int> v;
    for (int i : range(24)) {
        v.push_back(i);
    }
    mdslice<int, 3> m(v, {2, 3, 4});
    auto part = m.sub(std::pair{0, 2}, 1, full_extent);
    EXPECT_EQ(part.extent(0), 2u);
    EXPECT_EQ(part.extent(1), 1u);   // an index keeps its dimension, of extent 1
    EXPECT_EQ(part.extent(2), 4u);
    for (size_t i = 0; i < 2; ++i) {
        for (size_t k = 0; k < 4; ++k) {
            EXPECT_EQ(part(i, 0, k), int(i * 12 + 1 * 4 + k));
        }
    }
    EXPECT_EQ(part.elements().data(), v.data() + 4);
    EXPECT_EQ(part.elements().size(), 12u + 3 + 1);   // from (0, 1, 0) to (1, 1, 3)
    EXPECT_EQ(part.elements().owner(), m.elements().owner());
    EXPECT_THROW((void)m.sub(std::pair{1, 3}, 0, 0), out_of_range);
    EXPECT_THROW((void)m.sub(std::pair{2, 1}, 0, 0), out_of_range);
    EXPECT_THROW((void)m.sub(0, 3, 0), out_of_range);
    auto empty = m.sub(std::pair{2, 2}, full_extent, full_extent);   // empty, at the end
    EXPECT_TRUE(empty.empty());
    auto row = m.row(1);
    static_assert(std::is_same_v<decltype(row), mdslice<int, 2>>);
    EXPECT_EQ(row(2, 3), 1 * 12 + 2 * 4 + 3);
    EXPECT_TRUE(row.contiguous());
    EXPECT_THROW((void)m.row(2), out_of_range);
    mdslice<int> plane = m.row(0);
    auto t = plane.transposed();
    EXPECT_EQ(t.extent(0), 4u);
    EXPECT_EQ(t.extent(1), 3u);
    for (size_t i = 0; i < 4; ++i) {
        for (size_t j = 0; j < 3; ++j) {
            EXPECT_EQ(t(i, j), plane(j, i));
        }
    }
    EXPECT_FALSE(t.contiguous());
    EXPECT_EQ(t.elements().data(), plane.elements().data());   // nothing copied
}

// view(): a std-style mdspan of the same elements (layout_stride)
TEST(NumericMdslice, View) {
    vector<double> v = {1, 2, 3, 4, 5, 6};
    mdslice<double> m(v, {2, 3});
    auto view = m.transposed().view();
    static_assert(std::is_same_v<decltype(view), mdspan<double, dextents<size_t, 2>, layout_stride>>);
    EXPECT_EQ(view.extent(0), 3u);
    for (size_t i = 0; i < 3; ++i) {
        for (size_t j = 0; j < 2; ++j) {
            EXPECT_EQ((&view[std::array{i, j}]), &m(j, i));
        }
    }
    mdslice<const double> c = m;   // to const
    EXPECT_EQ(c(1, 1), 5);
    static_assert(!std::is_convertible_v<mdslice<const double>, mdslice<double>>);
}

// The mdslice alone keeps the slice's owner (a managed object holding the
// elements) alive, and lets it go when it ends
TEST(NumericMdslice, KeepsTheOwnerAlive) {
    struct Holder {
        Int items[6] = {Int(0), Int(1), Int(2), Int(3), Int(4), Int(5)};
    };
    settle_heap();
    EXPECT_EQ(Int::counter, 0u);
    mdslice<const Int> kept;
    off_frame([&] {
        sgcl::tracked_ptr h = make_tracked<Holder>();
        kept = mdslice<const Int>(slice<const Int>(h, h->items, 6), {2, 3});   // the owner arrives by assignment
    });
    settle_heap();
    EXPECT_EQ(Int::counter, 6u);   // the holder lives: the mdslice is its only root
    off_frame([&] {
        EXPECT_EQ(kept(1, 2), Int(5));
        auto row = kept.row(1);    // a part holds the owner too
        kept = mdslice<const Int>();
        EXPECT_EQ(row(0), Int(3));
    });
    settle_heap();
    EXPECT_EQ(Int::counter, 0u);   // and dies once nothing holds it
}
