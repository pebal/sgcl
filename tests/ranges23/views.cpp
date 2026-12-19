//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The fourteen C++23 views of sgcl::views at their boundaries (DESIGN 408,
// 528): the elements each gives, worked out by hand from its section of
// the wording, forward, backward and by index; in tests_ranges23_own the
// standard's view beside the own one wherever the build has it
#include <tests/ranges23/common.h>

using namespace r23;

namespace {
    using vi = std::vector<int>;
    using t2 = std::tuple<int, int>;
    using t3 = std::tuple<int, int, int>;
    using it2 = std::tuple<std::ptrdiff_t, int>;
}

// [range.enumerate]: (index, element), the index of range_difference_t
TEST(Ranges23Enumerate, ElementsWithTheirIndex) {
    vi v{7, 8, 9};
    expect_elements(v | views::enumerate, std::vector<it2>{{0, 7}, {1, 8}, {2, 9}});
    expect_elements(vi() | views::enumerate, std::vector<it2>{});
    expect_elements(vi{5} | views::enumerate, std::vector<it2>{{0, 5}});
    std::list<int> l{1, 2};
    expect_elements(l | views::enumerate, std::vector<it2>{{0, 1}, {1, 2}});
    // the index type is the range's difference type
    using E = decltype(v | views::enumerate);
    static_assert(std::is_same_v<std::tuple_element_t<0, std::ranges::range_value_t<E>>, std::ptrdiff_t>);
    // reversed: the indices descend
    expect_elements(v | views::enumerate | views::reverse, std::vector<it2>{{2, 9}, {1, 8}, {0, 7}});
    // borrowed as the base: an iterator into a temporary span does not dangle
    auto it = std::ranges::begin(views::enumerate(std::span<int>(v)));
    static_assert(!std::is_same_v<decltype(std::ranges::find_if(views::enumerate(std::span<int>(v)), [](auto) { return true; })), std::ranges::dangling>);
    EXPECT_EQ(std::get<1>(*it), 7);
    // the iterator's index() and base()
    auto e = v | views::enumerate;
    auto i2 = std::ranges::next(e.begin(), 2);
    EXPECT_EQ(i2.index(), 2);
    EXPECT_EQ(*i2.base(), 9);
    // the element written through it
    for (auto [i, x] : v | views::enumerate) {
        x += int(i);
    }
    EXPECT_EQ(v, (vi{7, 9, 11}));
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_enumerate)
    expect_same(v | views::enumerate, v | std::views::enumerate);
    static_assert(same_properties<decltype(v | views::enumerate), decltype(v | std::views::enumerate)>());
    static_assert(same_properties<decltype(l | views::enumerate), decltype(l | std::views::enumerate)>());
#endif
}

// [range.zip]: as long as the shortest; the last iterator of a random
// access zip is begin + min of the sizes
TEST(Ranges23Zip, AsLongAsTheShortest) {
    vi a{1, 2, 3};
    vi b{10, 20};
    expect_elements(views::zip(a, b), std::vector<t2>{{1, 10}, {2, 20}});
    expect_elements(views::zip(b, a), std::vector<t2>{{10, 1}, {20, 2}});
    expect_elements(views::zip(a, vi()), std::vector<t2>{});
    expect_elements(views::zip(vi(), a), std::vector<t2>{});
    expect_elements(views::zip(a), std::vector<std::tuple<int>>{{1}, {2}, {3}});
    // zip() is an empty view of empty tuples
    static_assert(std::is_same_v<decltype(views::zip()), std::ranges::empty_view<std::tuple<>>>);
    EXPECT_TRUE(std::ranges::empty(views::zip()));
    // three ranges of three kinds
    std::list<int> l{100, 200, 300, 400};
    expect_elements(views::zip(a, b, l) | views::transform([](auto t) { return std::get<0>(t) + std::get<1>(t) + std::get<2>(t); }), vi{111, 222});
    // a list and a vector: bidirectional, not common (the shorter end is unknown)
    using Z = decltype(views::zip(l, a));
    static_assert(std::ranges::bidirectional_range<Z> && !std::ranges::random_access_range<Z> && !std::ranges::common_range<Z>);
    // the size is the minimum
    EXPECT_EQ(views::zip(a, b, l).size(), 2u);
}

TEST(Ranges23Zip, WritesThroughAndSortsBoth) {
    vi keys{3, 1, 2};
    std::vector<std::string> names{"c", "a", "b"};
    std::ranges::sort(views::zip(keys, names));
    EXPECT_EQ(keys, (vi{1, 2, 3}));
    EXPECT_EQ(names, (std::vector<std::string>{"a", "b", "c"}));
    // a write of a tuple through the proxy
    auto z = views::zip(keys, names);
    *z.begin() = std::tuple<int, std::string>(9, "z");
    EXPECT_EQ(keys[0], 9);
    EXPECT_EQ(names[0], "z");
    // iter_move takes the elements out as rvalues
    auto moved = std::ranges::iter_move(z.begin() + 1);
    std::tuple<int, std::string> taken = std::move(moved);
    EXPECT_EQ(std::get<1>(taken), "b");
    EXPECT_TRUE(names[1].empty());
    // iter_swap swaps both
    std::ranges::iter_swap(z.begin(), z.begin() + 2);
    EXPECT_EQ(keys, (vi{3, 2, 9}));
    EXPECT_EQ(names[0], "c");
    EXPECT_EQ(names[2], "z");
    // structured bindings and std::get on the proxy
    auto [k, n] = *z.begin();
    EXPECT_EQ(k, 3);
    EXPECT_EQ(n, "c");
    EXPECT_EQ(std::get<0>(*(z.begin() + 1)), 2);
}

TEST(Ranges23Zip, ReverseOfUnequalRandomAccessRanges) {
    // end = begin + min(sizes): the back is (3, 30), not (5, 30)
    vi a{1, 2, 3, 4, 5};
    vi b{10, 20, 30};
    expect_elements(views::zip(a, b) | views::reverse, std::vector<t2>{{3, 30}, {2, 20}, {1, 10}});
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_zip)
    expect_same(views::zip(a, b), std::views::zip(a, b));
    std::list<int> l{1, 2};
    static_assert(same_properties<decltype(views::zip(a, b)), decltype(std::views::zip(a, b))>());
    static_assert(same_properties<decltype(views::zip(l, a)), decltype(std::views::zip(l, a))>());
#endif
}

// [range.zip.transform]
TEST(Ranges23ZipTransform, TheFunctionOfTheElementsSideBySide) {
    vi a{1, 2, 3};
    vi b{4, 5};
    expect_elements(views::zip_transform(std::multiplies<>(), a, b), vi{4, 10});
    expect_elements(views::zip_transform(std::plus<>(), a, vi()), vi{});
    // with no range: an empty view of what the function returns
    static_assert(std::is_same_v<decltype(views::zip_transform([] { return 1; })), std::ranges::empty_view<int>>);
    // a function returning a reference keeps the category of the bases;
    // one returning a value makes it input
    auto first = [](int& x, int&) -> int& { return x; };
    using Ref = decltype(views::zip_transform(first, a, b));
    static_assert(std::is_same_v<std::iterator_traits<std::ranges::iterator_t<Ref>>::iterator_category, std::random_access_iterator_tag>);
    using Val = decltype(views::zip_transform(std::plus<>(), a, b));
    static_assert(std::is_same_v<std::iterator_traits<std::ranges::iterator_t<Val>>::iterator_category, std::input_iterator_tag>);
    for (int& x : views::zip_transform(first, a, b)) {
        x = 0;
    }
    EXPECT_EQ(a, (vi{0, 0, 3}));
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_zip)
    expect_same(views::zip_transform(std::plus<>(), a, b), std::views::zip_transform(std::plus<>(), a, b));
#endif
}

// [range.adjacent]: the windows of N; empty when N passes the size
TEST(Ranges23Adjacent, WindowsOfN) {
    vi v{1, 2, 3, 4};
    expect_elements(v | views::adjacent<3>, std::vector<t3>{{1, 2, 3}, {2, 3, 4}});
    expect_elements(v | views::pairwise, std::vector<t2>{{1, 2}, {2, 3}, {3, 4}});
    expect_elements(v | views::adjacent<1>, std::vector<std::tuple<int>>{{1}, {2}, {3}, {4}});
    // N == size: one; N > size: none (size max(0, size - (N - 1)))
    expect_elements(vi{1, 2, 3} | views::adjacent<3>, std::vector<t3>{{1, 2, 3}});
    expect_elements(vi{1, 2} | views::adjacent<3>, std::vector<t3>{});
    expect_elements(vi() | views::pairwise, std::vector<t2>{});
    // adjacent<0>: an empty view of empty tuples
    static_assert(std::is_same_v<decltype(v | views::adjacent<0>), std::ranges::empty_view<std::tuple<>>>);
    // a forward_list: forward, common (end built from the back is past it)
    std::forward_list<int> f{5, 6, 7};
    expect_elements(f | views::pairwise, std::vector<t2>{{5, 6}, {6, 7}});
    // a list walked back
    std::list<int> l{1, 2, 3};
    expect_elements(l | views::pairwise, std::vector<t2>{{1, 2}, {2, 3}});
    // writes through the proxy
    for (auto [x, y] : v | views::pairwise) {
        y += x;
    }
    EXPECT_EQ(v, (vi{1, 3, 6, 10}));
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_zip)
    expect_same(v | views::adjacent<3>, v | std::views::adjacent<3>);
    expect_same(l | views::pairwise, l | std::views::pairwise);
    static_assert(same_properties<decltype(f | views::pairwise), decltype(f | std::views::pairwise)>());
#endif
}

// [range.adjacent.transform]
TEST(Ranges23AdjacentTransform, TheFunctionOfEachWindow) {
    vi v{1, 4, 9, 16};
    expect_elements(v | views::pairwise_transform([](int a, int b) { return b - a; }), vi{3, 5, 7});
    expect_elements(v | views::adjacent_transform<3>([](int a, int b, int c) { return a + b + c; }), vi{14, 29});
    expect_elements(vi{1} | views::pairwise_transform(std::plus<>()), vi{});
    expect_elements(views::adjacent_transform<2>(vi{2, 3}, std::multiplies<>()), vi{6});
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_zip)
    expect_same(v | views::pairwise_transform(std::minus<>()), v | std::views::pairwise_transform(std::minus<>()));
#endif
}

// [range.chunk]: consecutive pieces of n, the last one shorter
TEST(Ranges23Chunk, PiecesOfN) {
    vi v{1, 2, 3, 4, 5};
    expect_elements(v | views::chunk(2), std::vector<vi>{{1, 2}, {3, 4}, {5}});
    expect_elements(v | views::chunk(1), std::vector<vi>{{1}, {2}, {3}, {4}, {5}});
    expect_elements(v | views::chunk(5), std::vector<vi>{{1, 2, 3, 4, 5}});
    expect_elements(v | views::chunk(9), std::vector<vi>{{1, 2, 3, 4, 5}});
    expect_elements(vi{1, 2, 3, 4} | views::chunk(2), std::vector<vi>{{1, 2}, {3, 4}});
    expect_elements(vi() | views::chunk(3), std::vector<vi>{});
    // the size is ceil(size / n)
    EXPECT_EQ((v | views::chunk(2)).size(), 3u);
    // a list backwards: the last chunk short, found by what was missing of it
    std::list<int> l{1, 2, 3, 4, 5, 6, 7};
    expect_elements(l | views::chunk(3), std::vector<vi>{{1, 2, 3}, {4, 5, 6}, {7}});
    // random access: it + n, it - it
    auto c = v | views::chunk(2);
    EXPECT_EQ(values(*(c.begin() + 2)), vi{5});
    EXPECT_EQ(c.end() - c.begin(), 3);
    EXPECT_EQ((c.begin() + 3) - c.begin(), 3);
    EXPECT_EQ(values(*(c.end() - 1)), vi{5});
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_chunk)
    expect_same(v | views::chunk(2), v | std::views::chunk(2));
#endif
}

// The input form: a single-pass range read once, a chunk's unread
// elements passed over by the next one
TEST(Ranges23Chunk, OverASinglePassRange) {
    std::vector<vi> got;
    for (auto c : numbers(7) | views::chunk(3)) {
        got.push_back(values(c));
    }
    EXPECT_EQ(got, (std::vector<vi>{{0, 1, 2}, {3, 4, 5}, {6}}));
    // a chunk left half read: the next starts at its own place
    std::vector<int> firsts;
    for (auto c : numbers(9) | views::chunk(3)) {
        firsts.push_back(*c.begin());
    }
    EXPECT_EQ(firsts, (vi{0, 3, 6}));
    // a sized input range: the outer and inner distances
    std::istringstream in("1 2 3 4 5");
    auto ch = std::views::istream<int>(in) | views::chunk(2);
    static_assert(std::ranges::input_range<decltype(ch)> && !std::ranges::forward_range<decltype(ch)>);
    std::vector<vi> parts;
    for (auto c : ch) {
        parts.push_back(values(c));
    }
    EXPECT_EQ(parts, (std::vector<vi>{{1, 2}, {3, 4}, {5}}));
}

// [range.slide]: every window of n; n > size gives none
TEST(Ranges23Slide, WindowsOfN) {
    vi v{1, 2, 3, 4};
    expect_elements(v | views::slide(2), std::vector<vi>{{1, 2}, {2, 3}, {3, 4}});
    expect_elements(v | views::slide(4), std::vector<vi>{{1, 2, 3, 4}});
    expect_elements(v | views::slide(5), std::vector<vi>{});
    expect_elements(v | views::slide(1), std::vector<vi>{{1}, {2}, {3}, {4}});
    // a contiguous base gives spans
    static_assert(std::is_same_v<std::ranges::range_value_t<decltype(v | views::slide(2))>, std::span<int>>);
    // a list (caches its last window) and a forward_list (its first)
    std::list<int> l{1, 2, 3, 4};
    expect_elements(l | views::slide(3), std::vector<vi>{{1, 2, 3}, {2, 3, 4}});
    std::forward_list<int> f{1, 2, 3};
    expect_elements(f | views::slide(2), std::vector<vi>{{1, 2}, {2, 3}});
    expect_elements(f | views::slide(4), std::vector<vi>{});
    // not common, forward: iota | take
    expect_elements(std::views::iota(0) | views::take(4) | views::filter([](int) { return true; }) | views::slide(3), std::vector<vi>{{0, 1, 2}, {1, 2, 3}});
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_slide)
    expect_same(l | views::slide(2), l | std::views::slide(2));
#endif
}

// [range.chunk.by]: runs where the predicate holds between neighbours
TEST(Ranges23ChunkBy, RunsOfThePredicate) {
    vi v{1, 1, 2, 3, 3, 3};
    expect_elements(v | views::chunk_by(std::ranges::equal_to()), std::vector<vi>{{1, 1}, {2}, {3, 3, 3}});
    expect_elements(vi() | views::chunk_by(std::ranges::equal_to()), std::vector<vi>{});
    expect_elements(vi{4, 4, 4} | views::chunk_by(std::ranges::equal_to()), std::vector<vi>{{4, 4, 4}});
    expect_elements(vi{1, 2, 3} | views::chunk_by(std::ranges::equal_to()), std::vector<vi>{{1}, {2}, {3}});
    // not an equivalence: ascending runs
    expect_elements(vi{1, 2, 5, 3, 4, 0} | views::chunk_by(std::ranges::less()), std::vector<vi>{{1, 2, 5}, {3, 4}, {0}});
    std::forward_list<int> f{1, 2, 2, 1};
    expect_elements(f | views::chunk_by(std::ranges::less_equal()), std::vector<vi>{{1, 2, 2}, {1}});
    // begin() found once: a second call gives the same
    auto c = v | views::chunk_by(std::ranges::equal_to());
    EXPECT_EQ(values(*c.begin()), (vi{1, 1}));
    EXPECT_EQ(values(*c.begin()), (vi{1, 1}));
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_chunk_by)
    expect_same(vi{1, 2, 5, 3, 4, 0} | views::chunk_by(std::ranges::less()), vi{1, 2, 5, 3, 4, 0} | std::views::chunk_by(std::ranges::less()));
    static_assert(same_properties<decltype(v | views::chunk_by(std::ranges::less())), decltype(v | std::views::chunk_by(std::ranges::less()))>());
#endif
}

// [range.stride]: every n-th from the first
TEST(Ranges23Stride, EveryNth) {
    vi v{0, 1, 2, 3, 4, 5, 6};
    expect_elements(v | views::stride(3), vi{0, 3, 6});
    expect_elements(v | views::stride(2), vi{0, 2, 4, 6});
    expect_elements(v | views::stride(1), v);
    expect_elements(v | views::stride(7), vi{0});
    expect_elements(v | views::stride(10), vi{0});
    expect_elements(vi() | views::stride(2), vi{});
    // the size is ceil(size / n)
    EXPECT_EQ((v | views::stride(4)).size(), 2u);
    // backwards when the size is not a multiple: the step short at the end
    std::list<int> l{0, 1, 2, 3, 4};
    expect_elements(l | views::stride(2), vi{0, 2, 4});
    expect_elements(l | views::stride(3), vi{0, 3});
    // unsized bidirectional (filter): not common, back only from begin's side
    auto f = l | views::filter([](int) { return true; }) | views::stride(3);
    static_assert(!std::ranges::common_range<decltype(f)>);
    EXPECT_EQ(values(f), (vi{0, 3}));
    // random access: it + n, it - it
    auto s = v | views::stride(3);
    EXPECT_EQ(*(s.begin() + 2), 6);
    EXPECT_EQ(s.end() - s.begin(), 3);
    EXPECT_EQ(*(s.end() - 1), 6);
    EXPECT_EQ(s.begin()[1], 3);
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_stride)
    expect_same(l | views::stride(3), l | std::views::stride(3));
    static_assert(same_properties<decltype(l | views::stride(3)), decltype(l | std::views::stride(3))>());
#endif
}

// [range.join.with]: the inner ranges with the pattern between each two
TEST(Ranges23JoinWith, InnerRangesWithThePattern) {
    using strings = std::vector<std::string>;
    auto joined = [](auto&& r) { std::string s; for (char c : r) { s += c; } return s; };
    EXPECT_EQ(joined(strings{"a", "b", "c"} | views::join_with(',')), "a,b,c");
    EXPECT_EQ(joined(strings{"a", "", "b"} | views::join_with(',')), "a,,b");
    EXPECT_EQ(joined(strings{"", ""} | views::join_with(',')), ",");
    EXPECT_EQ(joined(strings{} | views::join_with(',')), "");
    EXPECT_EQ(joined(strings{"ab", "cd"} | views::join_with(std::string())), "abcd");
    EXPECT_EQ(joined(strings{"ab", "cd"} | views::join_with(std::string("--"))), "ab--cd");
    // backwards over empty inner ranges and patterns
    strings words{"ab", "", "cd"};
    auto j = words | views::join_with(std::string("-"));
    std::string back;
    for (auto it = std::ranges::next(j.begin(), j.end()); it != j.begin();) {
        back += *--it;
    }
    EXPECT_EQ(back, "dc--ba");
    // a range of vectors with a vector pattern
    std::vector<vi> vv{{1, 2}, {3}};
    expect_elements(vv | views::join_with(vi{0, 0}), vi{1, 2, 0, 0, 3});
    // inner ranges by value (transform): kept in the view
    auto byvalue = vi{1, 2, 3} | views::transform([](int n) { return std::string(size_t(n), 'x'); }) | views::join_with('.');
    EXPECT_EQ(joined(byvalue), "x.xx.xxx");
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_join_with)
    expect_same(vv | views::join_with(vi{0}), vv | std::views::join_with(vi{0}));
    static_assert(same_properties<decltype(vv | views::join_with(vi{0})), decltype(vv | std::views::join_with(vi{0}))>());
#endif
}

// [range.cartesian]: every tuple, the last range turning fastest
TEST(Ranges23CartesianProduct, EveryTuple) {
    vi a{1, 2};
    vi b{10, 20, 30};
    expect_elements(views::cartesian_product(a, b), std::vector<t2>{{1, 10}, {1, 20}, {1, 30}, {2, 10}, {2, 20}, {2, 30}});
    expect_elements(views::cartesian_product(a, vi()), std::vector<t2>{});
    expect_elements(views::cartesian_product(vi(), b), std::vector<t2>{});
    // no ranges: one empty tuple
    EXPECT_EQ(std::ranges::distance(views::cartesian_product()), 1);
    // the size is the product; it + n and it - it agree with the nested loops
    auto cp = views::cartesian_product(a, b, vi{7, 8});
    EXPECT_EQ(cp.size(), 12u);
    std::vector<t3> loops;
    for (int x : a) {
        for (int y : b) {
            for (int z : vi{7, 8}) {
                loops.emplace_back(x, y, z);
            }
        }
    }
    expect_elements(cp, loops);
    for (std::ptrdiff_t k = 0; k <= 12; ++k) {
        auto it = cp.begin() + k;
        EXPECT_EQ(it - cp.begin(), k);
        EXPECT_EQ(cp.end() - it, 12 - k);
        EXPECT_EQ(it - std::default_sentinel, k - 12);
        if (k < 12) {
            EXPECT_EQ(element_value(*it), loops[size_t(k)]);
        }
    }
    // a list first and vectors after: bidirectional
    std::list<int> l{1, 2};
    expect_elements(views::cartesian_product(l, b), std::vector<t2>{{1, 10}, {1, 20}, {1, 30}, {2, 10}, {2, 20}, {2, 30}});
    // writes through the proxy
    for (auto [x, y] : views::cartesian_product(a, b)) {
        y += x;
    }
    EXPECT_EQ(b, (vi{13, 23, 33}));
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_cartesian_product)
    expect_same(views::cartesian_product(a, b), std::views::cartesian_product(a, b));
#endif
}

// [range.repeat]
TEST(Ranges23Repeat, OneValueBoundTimes) {
    expect_elements(views::repeat(7, 3), vi{7, 7, 7});
    expect_elements(views::repeat(7, 0), vi{});
    expect_elements(views::repeat(4) | views::take(2), vi{4, 4});
    static_assert(std::ranges::random_access_range<decltype(views::repeat(1, 2))>);
    static_assert(std::ranges::sized_range<decltype(views::repeat(1, 2))>);
    static_assert(!std::ranges::sized_range<decltype(views::repeat(1))>);
    // a string held once: every element is the same object
    auto r = views::repeat(std::string(100, 'x'), 3);
    EXPECT_EQ(&*r.begin(), &*(r.begin() + 2));
    EXPECT_EQ(r.begin()[1].size(), 100u);
    // an unsigned bound: the size and a wider difference
    auto u = views::repeat('c', size_t(2));
    EXPECT_EQ(u.size(), 2u);
    EXPECT_TRUE(u.end() - u.begin() == 2);
    static_assert(std::is_signed_v<std::ranges::range_difference_t<decltype(u)>> || !std::is_integral_v<std::ranges::range_difference_t<decltype(u)>>);
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_repeat)
    expect_same(views::repeat(7, 3), std::views::repeat(7, 3));
#endif
}

// [range.as.const]
TEST(Ranges23AsConst, ReadOnly) {
    vi v{1, 2, 3};
    auto c = v | views::as_const;
    expect_elements(c, vi{1, 2, 3});
    static_assert(!std::is_assignable_v<std::ranges::range_reference_t<decltype(c)>, int>);
    // a constant range unchanged: views::all of it
    const vi& cv = v;
    static_assert(std::is_same_v<decltype(cv | views::as_const), std::ranges::ref_view<const vi>>);
    // a span: a span of the const element
    static_assert(std::is_same_v<decltype(std::span<int>(v) | views::as_const), std::span<const int>>);
    // an lvalue container: a ref_view of it const
    static_assert(std::is_same_v<decltype(v | views::as_const), std::ranges::ref_view<const vi>>);
    // a view of non-const elements: the view itself, contiguous kept
    auto t = v | views::take(2) | views::as_const;
    static_assert(std::ranges::contiguous_range<decltype(t)>);
    static_assert(!std::is_assignable_v<std::ranges::range_reference_t<decltype(t)>, int>);
    expect_elements(t, vi{1, 2});
    std::list<int> l{4, 5};
    auto lt = l | views::filter([](int) { return true; }) | views::as_const;
    static_assert(std::is_same_v<std::ranges::range_reference_t<decltype(lt)>, const int&>);
    EXPECT_EQ(values(lt), (vi{4, 5}));
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_as_const)
    expect_same(v | views::take(2) | views::as_const, v | views::take(2) | std::views::as_const);
#endif
}

// [range.as.rvalue]
TEST(Ranges23AsRvalue, MovesOut) {
    std::vector<std::string> v{"aa", "bb"};
    std::vector<std::string> moved;
    for (std::string s : v | views::as_rvalue) {
        moved.push_back(std::move(s));
    }
    EXPECT_EQ(moved, (std::vector<std::string>{"aa", "bb"}));
    EXPECT_TRUE(v[0].empty() && v[1].empty());
    // a range of rvalues already: views::all of it
    auto r = vi{1} | views::as_rvalue | views::as_rvalue;
    static_assert(std::is_same_v<std::ranges::range_reference_t<decltype(r)>, int&&>);
    // sized as the base, common as the base
    static_assert(std::ranges::sized_range<decltype(v | views::as_rvalue)> && std::ranges::common_range<decltype(v | views::as_rvalue)>);
    static_assert(!std::ranges::common_range<decltype(numbers(2) | views::as_rvalue)>);
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_as_rvalue)
    std::vector<int> w{1, 2};
    static_assert(same_properties<decltype(w | views::as_rvalue), decltype(w | std::views::as_rvalue)>());
#endif
}

#if !defined(NDEBUG)
// The preconditions (open question 10): asserted in Debug
TEST(Ranges23PreconditionsDeathTest, NonPositiveSizes) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    vi v{1, 2};
#if !SGCL_RANGES_STD_CHUNK
    EXPECT_DEATH((void)(v | views::chunk(0)), "n must be positive");
#endif
#if !SGCL_RANGES_STD_SLIDE
    EXPECT_DEATH((void)(v | views::slide(0)), "n must be positive");
#endif
#if !SGCL_RANGES_STD_STRIDE
    EXPECT_DEATH((void)(v | views::stride(0)), "stride must be positive");
#endif
#if !SGCL_RANGES_STD_REPEAT
    EXPECT_DEATH((void)views::repeat(1, -1), "must not be negative");
#endif
}
#endif

// The reference of enumerate and of a zip of prvalue ranges holds values: it
// is assigned as C++23's tuple is (review c1-ranges23, finding 2)
TEST(Ranges23ZipReference, AssignedWhenItHoldsValues) {
    vi v{7, 8, 9};
    auto e = v | views::enumerate;
    auto t = *e.begin();
    t = *std::ranges::next(e.begin(), 2);
    EXPECT_EQ(std::get<0>(t), 2);
    EXPECT_EQ(std::get<1>(t), 9);
    EXPECT_EQ(v, (vi{9, 8, 9}));   // the element is a reference: its referent assigned, as std::tuple<long, int&> does
    auto z = views::zip(std::views::iota(0, 3), std::views::iota(10, 13));
    auto u = *z.begin();
    u = *std::ranges::next(z.begin(), 2);
    EXPECT_EQ(element_value(u), (std::tuple<int, int>(2, 12)));
    u = std::tuple<int, int>(5, 6);
    EXPECT_EQ(element_value(u), (std::tuple<int, int>(5, 6)));
#if SGCL_R23_ORACLE && defined(__cpp_lib_ranges_enumerate) && defined(__cpp_lib_ranges_zip)
    vi w{7, 8, 9};
    auto se = w | std::views::enumerate;
    auto st = *se.begin();
    st = *std::ranges::next(se.begin(), 2);
    EXPECT_EQ(element_value(t), element_value(st));
    EXPECT_EQ(v, w);
    auto sz = std::views::zip(std::views::iota(0, 3), std::views::iota(10, 13));
    auto su = *sz.begin();
    su = *std::ranges::next(sz.begin(), 2);
    auto ou = *z.begin();
    ou = *std::ranges::next(z.begin(), 2);
    EXPECT_EQ(element_value(ou), element_value(su));
#endif
}
