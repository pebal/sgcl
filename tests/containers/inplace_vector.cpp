//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// inplace_vector<T, N> (C++26 [inplace.vector], sgcl/core/inplace_vector.h):
// every member at its boundaries (empty, full, N == 0, an element of the
// vector as the argument), the throws C++26 names (bad_alloc past N,
// out_of_range from at), the guarantees (insert of a range that does not
// fit leaves the vector as it was; append_range of a sized one too; a
// throwing copy in the middle of an insert keeps every element valid), the
// layout (N elements inline, the size in the smallest unsigned type that
// holds N), the trivial copies for trivially copyable T, constexpr for
// trivial T; and what the library adds: a slot zeroed when its element ends
// for an element that may hold a tracked word, and tracked_ptr elements
// inside a managed object traced through every insert and erase. The
// findings of the proof pilot (DESIGN 1280, 1287): every growing member
// with a throw at every element operation, the state compared whole
// (EveryGrowingMemberAtEveryThrowPoint); erase of an element of the vector;
// a sized range whose iterators are not measured first. The constant
// expressions after every member that removes elements are in
// inplace_vector_constant.cpp.
#include <tests/types.h>
#include <tests/containers/exception_safety.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/core/ranges.h>

#include <array>
#include <cmath>
#include <cstring>
#include <forward_list>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <ranges>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
    using IV = inplace_vector<int, 8>;

    std::vector<int> std_of(const IV& v) {
        return std::vector<int>(v.begin(), v.end());
    }

    struct Node {
        int v = 0;
        inline static std::atomic<int> alive = 0;
        explicit Node(int x) : v(x) { ++alive; }
        ~Node() { --alive; }
    };

    // An element with a data word beside its tracked word, whose destructor
    // leaves the data as it was
    struct Tagged {
        size_t data = 77;
        tracked_ptr<Node> p;
        Tagged() = default;
        explicit Tagged(tracked_ptr<Node> n) : p(std::move(n)) {}
        ~Tagged() {}
    };

    // A single-pass range of 0..n-1 (not sized): what an input range is
    sgcl::generator<int> numbers(int n) {
        for (int i : range(n)) {
            co_yield i;
        }
    }
}

static_assert(std::contiguous_iterator<IV::iterator>);
static_assert(std::ranges::contiguous_range<IV> && std::ranges::sized_range<IV>);
static_assert(std::is_same_v<IV::value_type, int> && std::is_same_v<IV::size_type, size_t>);

// N elements inline; the size in the smallest unsigned type that holds N,
// 32 bits for an element that may hold a tracked word, in the room its
// alignment leaves after the elements: no larger for it (2 * 8 + 8, 300 * 8 + 8)
TEST(InplaceVector, Layout) {
    static_assert(sizeof(inplace_vector<int, 4>) == 20);
    static_assert(sizeof(inplace_vector<char, 255>) == 256);
    static_assert(sizeof(inplace_vector<char, 256>) == 258);
    static_assert(sizeof(inplace_vector<double, 3>) == 32);
    static_assert(sizeof(inplace_vector<tracked_ptr<int>, 2>) == 24);
    static_assert(sizeof(inplace_vector<tracked_ptr<int>, 300>) == 2408);
    static_assert(alignof(inplace_vector<double, 3>) == alignof(double));
    SUCCEED();
}

// C++26: trivially copyable when T is, empty and trivially copyable for N == 0
TEST(InplaceVector, TrivialWhereTIs) {
    static_assert(std::is_trivially_copyable_v<inplace_vector<int, 4>>);
    static_assert(std::is_trivially_destructible_v<inplace_vector<int, 4>>);
    static_assert(std::is_trivially_copy_constructible_v<inplace_vector<double, 4>>);
    static_assert(!std::is_trivially_copyable_v<inplace_vector<string, 4>>);
    static_assert(!std::is_trivially_destructible_v<inplace_vector<string, 4>>);
    static_assert(std::is_trivially_copyable_v<inplace_vector<string, 0>> && std::is_empty_v<inplace_vector<string, 0>>);
    static_assert(std::is_nothrow_move_constructible_v<inplace_vector<string, 4>>);
    static_assert(!std::is_nothrow_move_constructible_v<inplace_vector<es::Element, 4>>);
    static_assert(std::is_nothrow_move_constructible_v<inplace_vector<es::Element, 0>>);
    SUCCEED();
}

TEST(InplaceVector, Constructors) {
    IV empty;
    EXPECT_TRUE(empty.empty());
    EXPECT_EQ(empty.size(), 0u);
    IV zeros(3);
    EXPECT_EQ(std_of(zeros), (std::vector<int>{0, 0, 0}));
    IV sevens(8, 7);
    EXPECT_EQ(sevens.size(), 8u);
    EXPECT_EQ(sevens.back(), 7);
    std::vector<int> src = {1, 2, 3};
    IV from_iters(src.begin(), src.end());
    EXPECT_EQ(std_of(from_iters), src);
    IV from_range(sgcl::from_range, std::list<int>{4, 5});
    EXPECT_EQ(std_of(from_range), (std::vector<int>{4, 5}));
    IV from_single_pass(sgcl::from_range, numbers(6));
    EXPECT_EQ(from_single_pass.size(), 6u);
    IV listed = {9, 8, 7};
    EXPECT_EQ(std_of(listed), (std::vector<int>{9, 8, 7}));
    IV copy = listed;
    EXPECT_EQ(copy, listed);
    IV moved = std::move(copy);
    EXPECT_EQ(moved, listed);
    // past N: bad_alloc, as C++26 says
    EXPECT_THROW(IV(9), std::bad_alloc);
    EXPECT_THROW(IV(9, 1), std::bad_alloc);
    EXPECT_THROW((IV{1, 2, 3, 4, 5, 6, 7, 8, 9}), std::bad_alloc);
    EXPECT_THROW(IV(sgcl::from_range, numbers(9)), std::bad_alloc);   // single pass: found while appending
    std::vector<int> nine(9);
    EXPECT_THROW(IV(nine.begin(), nine.end()), std::bad_alloc);
    // to<inplace_vector> (ranges::to, DESIGN 528)
    auto squares = views::iota(1, 5) | views::transform([](int x) { return x * x; }) | ranges::to<IV>();
    EXPECT_EQ(std_of(squares), (std::vector<int>{1, 4, 9, 16}));
}

TEST(InplaceVector, Assignment) {
    IV a = {1, 2, 3};
    IV b = {4, 5};
    a = b;
    EXPECT_EQ(a, b);
    a = IV{6, 7, 8, 9};
    EXPECT_EQ(std_of(a), (std::vector<int>{6, 7, 8, 9}));
    a = {1};
    EXPECT_EQ(a.size(), 1u);
    EXPECT_THROW((a = {1, 2, 3, 4, 5, 6, 7, 8, 9}), std::bad_alloc);
    EXPECT_EQ(a.size(), 1u);   // a sized list is measured first
    a.assign(5, 2);
    EXPECT_EQ(std_of(a), (std::vector<int>{2, 2, 2, 2, 2}));
    a.assign(2, 3);
    EXPECT_EQ(std_of(a), (std::vector<int>{3, 3}));
    EXPECT_THROW(a.assign(9, 0), std::bad_alloc);
    a.assign_range(std::list<int>{1, 2, 3});
    EXPECT_EQ(std_of(a), (std::vector<int>{1, 2, 3}));
    a.assign({5, 6});
    EXPECT_EQ(std_of(a), (std::vector<int>{5, 6}));
    std::vector<int> v = {7, 8, 9};
    a.assign(v.begin(), v.end());
    EXPECT_EQ(std_of(a), v);
    inplace_vector<string, 3> s = {"a", "b", "c"};
    s = inplace_vector<string, 3>{"x"};
    EXPECT_EQ(s.size(), 1u);
    EXPECT_EQ(s[0], "x");
    s = s;   // self-assignment keeps the elements
    EXPECT_EQ(s[0], "x");
}

TEST(InplaceVector, ElementAccess) {
    IV v = {1, 2, 3};
    EXPECT_EQ(v[1], 2);
    EXPECT_EQ(v.at(2), 3);
    EXPECT_THROW((void)v.at(3), out_of_range);
    EXPECT_THROW((void)IV().at(0), out_of_range);
    EXPECT_EQ(v.front(), 1);
    EXPECT_EQ(v.back(), 3);
    EXPECT_EQ(v.data(), &v[0]);
    const IV& c = v;
    EXPECT_EQ(c.at(0), 1);
    EXPECT_EQ(c.at(2), 3);   // the const forms at their boundaries: the last element, one past it, the first
    EXPECT_THROW((void)c.at(3), out_of_range);
    EXPECT_EQ(c.front(), 1);
    EXPECT_EQ(c.back(), 3);
    EXPECT_EQ(c.data()[2], 3);
    v.front() = 10;
    v.back() = 30;
    EXPECT_EQ(std_of(v), (std::vector<int>{10, 2, 30}));
    EXPECT_EQ((inplace_vector<int, 0>().data()), nullptr);
    span<int> s = v.as_span();   // the elements are inside the vector: a span, no slice (DESIGN 825)
    EXPECT_EQ(s.size(), 3u);
    EXPECT_EQ(s.data(), v.data());
    static_assert(!std::is_constructible_v<slice<int>, IV&>);
    static_assert(std::is_same_v<decltype(c.as_span()), span<const int>>);
    EXPECT_EQ(c.as_span().size(), 3u);
}

TEST(InplaceVector, Iterators) {
    IV v = {1, 2, 3, 4};
    EXPECT_EQ(std::accumulate(v.begin(), v.end(), 0), 10);
    EXPECT_EQ(*v.rbegin(), 4);
    EXPECT_EQ(*(v.rend() - 1), 1);
    EXPECT_EQ(v.cend() - v.cbegin(), 4);
    EXPECT_EQ(*v.crbegin(), 4);
    IV e;
    EXPECT_EQ(e.begin(), e.end());
}

TEST(InplaceVector, Capacity) {
    static_assert(IV::max_size() == 8 && IV::capacity() == 8);
    IV v = {1, 2};
    v.resize(5);
    EXPECT_EQ(std_of(v), (std::vector<int>{1, 2, 0, 0, 0}));
    v.resize(6, 9);
    EXPECT_EQ(v.back(), 9);
    v.resize(1);
    EXPECT_EQ(std_of(v), (std::vector<int>{1}));
    EXPECT_THROW(v.resize(9), std::bad_alloc);
    EXPECT_THROW(v.resize(9, 1), std::bad_alloc);
    EXPECT_EQ(v.size(), 1u);
    IV::reserve(8);
    EXPECT_THROW(IV::reserve(9), std::bad_alloc);
    v.shrink_to_fit();
    static_assert(noexcept(v.shrink_to_fit()));
    EXPECT_EQ(v.size(), 1u);
}

TEST(InplaceVector, AtTheEnd) {
    IV v;
    for (int i : range(8)) {
        int& r = v.push_back(i);   // C++26: push_back returns the element
        EXPECT_EQ(&r, &v.back());
    }
    EXPECT_THROW(v.push_back(8), std::bad_alloc);
    EXPECT_THROW(v.emplace_back(8), std::bad_alloc);
    EXPECT_EQ(v.size(), 8u);
    EXPECT_EQ(v.try_push_back(8), nullptr);
    EXPECT_EQ(v.try_emplace_back(8), nullptr);
    v.pop_back();
    int* p = v.try_push_back(42);
    ASSERT_NE(p, nullptr);
    EXPECT_EQ(*p, 42);
    v.pop_back();
    EXPECT_EQ(v.unchecked_push_back(5), 5);
    v.pop_back();
    EXPECT_EQ(v.unchecked_emplace_back(6), 6);
    // the try form leaves a refused value untouched
    inplace_vector<string, 1> one = {"a"};
    string s = "kept";
    EXPECT_EQ(one.try_push_back(std::move(s)), nullptr);
    EXPECT_EQ(s, "kept");
    // an element of the vector as the argument
    inplace_vector<string, 4> w = {"x"};
    w.push_back(w[0]);
    w.emplace_back(w.back());
    EXPECT_EQ(w.size(), 3u);
    EXPECT_EQ(w[2], "x");
    inplace_vector<int, 0> none;
    EXPECT_THROW(none.push_back(1), std::bad_alloc);
    EXPECT_EQ(none.try_push_back(1), nullptr);
}

#if !defined(NDEBUG)
TEST(InplaceVectorDeathTest, UncheckedPastTheEndAssertsInDebug) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    inplace_vector<int, 1> v = {1};
    EXPECT_DEATH(v.unchecked_push_back(2), "full");
    inplace_vector<int, 1> e;
    EXPECT_DEATH(e.pop_back(), "empty");
}
#endif

TEST(InplaceVector, AppendRange) {
    IV v = {1, 2};
    v.append_range(std::vector<int>{3, 4});
    EXPECT_EQ(std_of(v), (std::vector<int>{1, 2, 3, 4}));
    // sized and too long: refused before anything is appended
    EXPECT_THROW(v.append_range(std::vector<int>(5)), std::bad_alloc);
    EXPECT_EQ(v.size(), 4u);
    // not sized: the elements that fitted stay (C++26's remark)
    EXPECT_THROW(v.append_range(numbers(10)), std::bad_alloc);
    EXPECT_EQ(std_of(v), (std::vector<int>{1, 2, 3, 4, 0, 1, 2, 3}));
    // try_append_range: as many as fit, an iterator to the first left out
    IV w = {1};
    std::vector<int> src = {2, 3, 4, 5, 6, 7, 8, 9, 10};
    auto rest = w.try_append_range(src);
    EXPECT_EQ(rest, src.begin() + 7);
    EXPECT_EQ(w.size(), 8u);
    auto none = w.try_append_range(src);
    EXPECT_EQ(none, src.begin());
    IV x;
    std::vector<int> two = {1, 2};
    EXPECT_EQ(x.try_append_range(two), two.end());
}

TEST(InplaceVector, Insert) {
    IV v = {1, 4};
    auto it = v.insert(v.begin() + 1, 2);
    EXPECT_EQ(*it, 2);
    v.emplace(v.begin() + 2, 3);
    EXPECT_EQ(std_of(v), (std::vector<int>{1, 2, 3, 4}));
    v.insert(v.end(), 2, 5);
    v.insert(v.begin(), {-1, 0});
    EXPECT_EQ(std_of(v), (std::vector<int>{-1, 0, 1, 2, 3, 4, 5, 5}));
    // full: bad_alloc, the vector as it was
    EXPECT_THROW(v.insert(v.begin(), 9), std::bad_alloc);
    EXPECT_THROW(v.insert(v.begin(), 1, 9), std::bad_alloc);
    EXPECT_THROW(v.insert(v.begin() + 3, {9}), std::bad_alloc);
    EXPECT_EQ(std_of(v), (std::vector<int>{-1, 0, 1, 2, 3, 4, 5, 5}));
    IV w = {1, 2, 3};
    EXPECT_THROW(w.insert_range(w.begin() + 1, numbers(6)), std::bad_alloc);   // single pass: found late, undone
    EXPECT_EQ(std_of(w), (std::vector<int>{1, 2, 3}));
    auto at = w.insert_range(w.begin() + 1, numbers(3));
    EXPECT_EQ(at - w.begin(), 1);
    EXPECT_EQ(std_of(w), (std::vector<int>{1, 0, 1, 2, 2, 3}));
    std::forward_list<int> fl = {7, 8};
    w.insert(w.end(), fl.begin(), fl.end());
    EXPECT_EQ(w.back(), 8);
    // an element of the vector as the value
    inplace_vector<string, 4> s = {"a", "b"};
    s.insert(s.begin(), s[1]);
    s.insert(s.end(), s[0]);
    EXPECT_EQ(s[0], "b");
    EXPECT_EQ(s[3], "b");
}

TEST(InplaceVector, Erase) {
    IV v = {1, 2, 3, 4, 5};
    auto it = v.erase(v.begin() + 1);
    EXPECT_EQ(*it, 3);
    it = v.erase(v.begin() + 1, v.begin() + 3);
    EXPECT_EQ(*it, 5);
    EXPECT_EQ(std_of(v), (std::vector<int>{1, 5}));
    EXPECT_EQ(v.erase(v.begin(), v.begin()), v.begin());
    EXPECT_EQ(v.erase(v.begin(), v.end()), v.end());
    EXPECT_TRUE(v.empty());
    IV w = {1, 2, 1, 3, 1};
    EXPECT_EQ(erase(w, 1), 3u);
    EXPECT_EQ(std_of(w), (std::vector<int>{2, 3}));
    w = {1, 2, 3, 4};
    EXPECT_EQ(erase_if(w, [](int x) { return x % 2 == 0; }), 2u);
    EXPECT_EQ(std_of(w), (std::vector<int>{1, 3}));
    // the value an element of the vector: compared where it stands, no copy
    inplace_vector<string, 4> s = {"a", "b", "a", "a"};
    EXPECT_EQ(erase(s, s[0]), 3u);
    EXPECT_EQ(s.size(), 1u);
    v = {1, 2};
    v.clear();
    EXPECT_TRUE(v.empty());
    static_assert(noexcept(v.clear()));
}

// Every member that removes, at N == 1, for each kind of storage (the plain
// kind, bytes, bytes zeroed for a tracked word): the one element ends and
// the vector is empty. A removal that did nothing at N == 1 went unseen by
// these tests (mutant 385 of DESIGN 1298's run, ended only by the constant
// domain)
namespace {
    // An element kept as bytes (not trivially copyable), equal to another
    struct Held {
        std::unique_ptr<int> p = std::make_unique<int>(1);

        friend bool operator==(const Held& a, const Held& b) noexcept {
            return *a.p == *b.p;
        }
    };
}

TEST(InplaceVector, EveryRemovalAtCapacityOne) {
    int cases = 0;
    auto each = [&]<class T>(std::type_identity<T>) {
        using V = inplace_vector<T, 1>;
        const auto removals = std::to_array<void (*)(V&)>({
            [](V& v) { v.pop_back(); },
            [](V& v) { v.clear(); },
            [](V& v) { EXPECT_EQ(v.erase(v.begin()), v.end()); },
            [](V& v) { EXPECT_EQ(v.erase(v.begin(), v.end()), v.end()); },
            [](V& v) { v.resize(0); },
            [](V& v) { EXPECT_EQ(erase_if(v, [](const T&) { return true; }), 1u); },
            [](V& v) {
                if constexpr (std::equality_comparable<T>) {
                    EXPECT_EQ(erase(v, T{}), 1u);
                } else {
                    v.pop_back();
                }
            },
        });
        for (const auto& remove : removals) {
            V v;
            v.emplace_back();
            ASSERT_EQ(v.size(), 1u);
            remove(v);
            EXPECT_TRUE(v.empty());
            EXPECT_EQ(v.size(), 0u);
            v.emplace_back();
            EXPECT_EQ(v.size(), 1u);
            ++cases;
        }
    };
    each(std::type_identity<int>{});
    each(std::type_identity<Held>{});
    each(std::type_identity<Tagged>{});
    static_assert(std::is_trivially_copyable_v<inplace_vector<int, 1>>);
    static_assert(!std::is_trivially_copyable_v<inplace_vector<Held, 1>>);
    EXPECT_EQ(cases, 21);
}

TEST(InplaceVector, Swap) {
    inplace_vector<string, 4> a = {"a", "b", "c"};
    inplace_vector<string, 4> b = {"x"};
    a.swap(b);
    EXPECT_EQ(a.size(), 1u);
    EXPECT_EQ(b.size(), 3u);
    EXPECT_EQ(b[2], "c");
    swap(a, b);
    EXPECT_EQ(a[0], "a");
    EXPECT_EQ(b[0], "x");
    inplace_vector<string, 4> e;
    swap(a, e);
    EXPECT_TRUE(a.empty());
    EXPECT_EQ(e.size(), 3u);
}

TEST(InplaceVector, ComparisonsAndMixins) {
    IV a = {1, 2, 3};
    IV b = {1, 2, 4};
    EXPECT_TRUE(a < b);
    EXPECT_TRUE(a != b);
    EXPECT_EQ(a <=> a, std::strong_ordering::equal);
    EXPECT_TRUE(IV{} < a);
    EXPECT_TRUE(a.contains(2));
    EXPECT_EQ(a.index_of(3), 2u);
    b.reverse();
    EXPECT_EQ(std_of(b), (std::vector<int>{4, 2, 1}));
    b.sort();
    EXPECT_EQ(std_of(b), (std::vector<int>{1, 2, 4}));
    EXPECT_EQ(b.max(), 4);
}

// constexpr for trivial elements: the arithmetic of a full run by hand
TEST(InplaceVector, ConstantEvaluation) {
    constexpr auto sum = [] {
        inplace_vector<int, 6> v = {5, 1, 4};
        v.push_back(2);
        v.insert(v.begin(), 9);       // 9 5 1 4 2
        v.erase(v.begin() + 2);       // 9 5 4 2
        v.resize(5, 3);               // 9 5 4 2 3
        int s = 0;
        for (int x : v) {
            s = s * 10 + x;
        }
        return s;
    }();
    static_assert(sum == 95423);
    constexpr inplace_vector<int, 3> c = {1, 2};
    static_assert(c.size() == 2 && c[1] == 2 && c.back() == 2);
    SUCCEED();
}

// The library's own: for an element that may hold a tracked word, the
// storage is zero when the vector is made and a slot is zero again when its
// element ends (the destructor of Tagged leaves its data word); the
// standard's leaves the slot as the element left it
TEST(InplaceVector, SlotsOfTrackedElementsAreZeroed) {
    static_assert(sgcl::detail::MayContainTracked<Tagged>::value);
    inplace_vector<Tagged, 4> v;
    const auto* bytes = reinterpret_cast<const unsigned char*>(v.data());
    const auto all_zero = [&](size_t from, size_t to) {
        for (size_t i = from * sizeof(Tagged); i < to * sizeof(Tagged); ++i) {
            if (bytes[i]) {
                return false;
            }
        }
        return true;
    };
    EXPECT_TRUE(all_zero(0, 4));
    v.emplace_back();
    v.emplace_back();
    v.emplace_back();
    EXPECT_EQ(v[2].data, 77u);
    v.pop_back();
    EXPECT_TRUE(all_zero(2, 4));
    v.erase(v.begin());
    EXPECT_TRUE(all_zero(1, 4));
    v.clear();
    EXPECT_TRUE(all_zero(0, 4));
}

// The fill that zeroes the slots of elements ended by the size stays within
// the slots of a full vector: an element of two words, zeroed, is wider than
// the room the 32-bit size leaves after the slots, so a fill one slot too
// long would reach the bytes after the vector
TEST(InplaceVector, ZeroingTheSlotsOfAFullVectorWritesNothingPastIt) {
    struct Wide {
        int64_t a = 1;
        int64_t b = 2;
    };
    static_assert(sgcl::detail::InplaceZeroed<Wide> && sgcl::detail::InplaceEndsBySize<Wide>);
    static_assert(sizeof(inplace_vector<Wide, 4>) == 4 * sizeof(Wide) + 8);
    struct Guarded {
        inplace_vector<Wide, 4> v;
        unsigned char after[16];
    };
    const auto intact = [](const Guarded& g) {
        for (unsigned char c : g.after) {
            if (c != 0xa5) {
                return false;
            }
        }
        return true;
    };
    const auto full = [](Guarded& g) {
        g.v.clear();
        for (int i = 0; i < 4; ++i) {
            g.v.emplace_back();
        }
        for (unsigned char& c : g.after) {
            c = 0xa5;
        }
    };
    Guarded g;
    full(g);
    g.v.pop_back();
    EXPECT_TRUE(intact(g)) << "pop_back";
    full(g);
    g.v.resize(1);
    EXPECT_TRUE(intact(g)) << "resize";
    full(g);
    g.v.erase(g.v.begin() + 1, g.v.end());
    EXPECT_TRUE(intact(g)) << "erase";
    full(g);
    g.v.clear();
    EXPECT_TRUE(intact(g)) << "clear";
    EXPECT_EQ(g.v.size(), 0u);
}

// tracked_ptr elements inside a managed object: traced through every
// insert, erase and rotation; one removed is collected
TEST(InplaceVector, TrackedElementsInAManagedObject) {
    struct Holder {
        inplace_vector<tracked_ptr<Node>, 6> nodes;
    };
    settle_heap();
    const int before = Node::alive;
    tracked_ptr<Holder> h;
    int size = 0;   // read off the test's frame: a member access through h leaves its address in the frame
    off_frame([&] {
        h = make_tracked<Holder>();
        for (int round : range(20)) {
            h->nodes.insert(h->nodes.begin(), make_tracked<Node>(round));
            if (h->nodes.size() == 6) {
                h->nodes.erase(h->nodes.begin() + 2, h->nodes.begin() + 4);
            }
            collector::force_collect(true);
        }
        size = int(h->nodes.size());
    });
    settle_heap();
    EXPECT_EQ(Node::alive - before, size);
    off_frame([&] {
        for (const auto& n : h->nodes) {
            EXPECT_GE(n->v, 0);   // every element alive and readable
        }
        h->nodes.pop_back();
        h->nodes.erase(h->nodes.begin());
        size = int(h->nodes.size());
    });
    settle_heap();
    EXPECT_EQ(Node::alive - before, size);
    off_frame([&] { h = nullptr; });
    settle_heap();
    EXPECT_EQ(Node::alive, before);
}

// A throwing copy in the middle of an insert of a range: undone, the
// vector as it was (the elements are made at the end, then rotated)
TEST(InplaceVector, ThrowingCopyInAnInsert) {
    throwing::Disarm disarm;
    using V = inplace_vector<es::Element, 8>;
    for (int k = 1; k <= 3; ++k) {
        V v;
        for (int i : range(4)) {
            v.emplace_back(i);
        }
        std::vector<es::Element> src;
        for (int i : range(3)) {
            src.emplace_back(10 + i);
        }
        throwing::countdown.copy = k;
        EXPECT_THROW(v.insert(v.begin() + 1, src.begin(), src.end()), throwing::Error);
        throwing::countdown = {};
        EXPECT_EQ(es::ints(v), (std::vector<int>{0, 1, 2, 3}));
    }
    // a throwing move in the rotation: every element still valid (basic)
    for (int k = 1; k <= 6; ++k) {
        V v;
        for (int i : range(4)) {
            v.emplace_back(i);
        }
        throwing::countdown.move = k;
        try {
            v.emplace(v.begin(), 9);
        } catch (const throwing::Error&) {
        }
        throwing::countdown = {};
        for (const auto& e : v) {
            EXPECT_NE(e.v, es::Dead);
        }
        EXPECT_LE(v.size(), 5u);
    }
}

namespace {
    // An element that logs the address it is destroyed at, into the log a
    // test lends, and whose copy constructor throws at the countdown's end
    struct OrderLogged {
        static inline std::vector<const void*>* log = nullptr;
        static inline int countdown = 0;
        int v = 0;
        explicit OrderLogged(int x) noexcept : v(x) {}
        OrderLogged(const OrderLogged& o) : v(o.v) {
            if (countdown > 0 && --countdown == 0) {
                throw std::runtime_error("copy");
            }
        }
        OrderLogged& operator=(const OrderLogged&) = default;
        ~OrderLogged() {
            if (log) {
                log->push_back(this);
            }
        }
    };
}

// A copy that throws while insert makes its elements: those made so far are
// destroyed, the last first (insert.md), in every form that copies
TEST(InplaceVector, AThrowInAnInsertDestroysTheElementsMadeTheLastFirst) {
    using V = inplace_vector<OrderLogged, 8>;
    std::vector<const void*> log;
    const std::vector<OrderLogged> src = {OrderLogged(10), OrderLogged(11), OrderLogged(12)};
    const OrderLogged value(7);
    for (int form = 0; form < 3; ++form) {
        V v;
        for (int i : range(4)) {
            v.emplace_back(i);
        }
        OrderLogged::log = &log;
        OrderLogged::countdown = 3;   // the third copy throws: two made at slots 4 and 5
        if (form == 0) {
            EXPECT_THROW(v.insert(v.begin() + 1, src.begin(), src.end()), std::runtime_error);
        } else if (form == 1) {
            EXPECT_THROW(v.insert(v.begin() + 1, 3, value), std::runtime_error);
        } else {
            EXPECT_THROW(v.insert(v.begin() + 1, {OrderLogged(1), OrderLogged(2), OrderLogged(3)}), std::runtime_error);
        }
        OrderLogged::countdown = 0;
        // the list's own three elements are destroyed after the insert, at
        // addresses outside the vector; only the slots are compared
        std::vector<const void*> slots;
        for (const void* p : log) {
            const std::less<const void*> before;
            if (!before(p, v.data()) && before(p, v.data() + 8)) {
                slots.push_back(p);
            }
        }
        OrderLogged::log = nullptr;
        log.clear();
        EXPECT_EQ(slots, (std::vector<const void*>{v.data() + 5, v.data() + 4})) << form;
        ASSERT_EQ(v.size(), 4u);
        EXPECT_EQ(v[1].v, 1);
    }
}

// On the stack, tracked elements are roots as any other word of the frame
TEST(InplaceVector, TrackedElementsOnTheStack) {
    inplace_vector<tracked_ptr<Node>, 3> v;
    v.push_back(make_tracked<Node>(1));
    v.push_back(make_tracked<Node>(2));
    collector::force_collect(true);
    EXPECT_EQ(v[0]->v + v[1]->v, 3);
}

// A count near SIZE_MAX: the room is compared without a sum (n > N - size()),
// so 1 + SIZE_MAX, which wraps to 0, no longer passes; bad_alloc before
// anything is written, the vector as it was, at every entry taking a count
// or a sized range (DESIGN 1025)
TEST(InplaceVector, ACountNearSizeMaxIsRefusedBeforeAnyWrite) {
    using Small = inplace_vector<int, 4>;
    Small v = {1};
    const auto unchanged = [&] {
        EXPECT_EQ(v.size(), 1u);
        EXPECT_EQ(v[0], 1);
    };
    const size_t most = size_t(-1);
    EXPECT_THROW(v.insert(v.begin(), most, 7), std::bad_alloc);
    unchanged();
    EXPECT_THROW(v.insert(v.end(), most - 2, 7), std::bad_alloc);
    unchanged();
    auto huge = std::views::iota(size_t(0), most);   // sized: SIZE_MAX elements
    static_assert(std::ranges::sized_range<decltype(huge)>);
    EXPECT_THROW(v.insert_range(v.begin(), huge), std::bad_alloc);
    unchanged();
    EXPECT_THROW(v.insert(v.begin(), huge.begin(), huge.end()), std::bad_alloc);
    unchanged();
    EXPECT_THROW(v.append_range(huge), std::bad_alloc);
    unchanged();
    EXPECT_THROW(v.assign(most, 0), std::bad_alloc);
    unchanged();
    EXPECT_THROW(v.assign_range(huge), std::bad_alloc);
    unchanged();
    EXPECT_THROW(v.resize(most), std::bad_alloc);
    unchanged();
    EXPECT_THROW(v.resize(most, 3), std::bad_alloc);
    unchanged();
    EXPECT_THROW(Small(sgcl::from_range, huge), std::bad_alloc);
    // at the edge: exactly the room left fits, one more does not
    EXPECT_THROW(v.insert(v.begin(), 4, 7), std::bad_alloc);
    unchanged();
    v.insert(v.begin(), 3, 7);
    EXPECT_EQ(v.size(), 4u);
    EXPECT_EQ(v[3], 1);
    EXPECT_THROW(v.append_range(std::views::iota(size_t(0), size_t(1))), std::bad_alloc);
    EXPECT_EQ(v.size(), 4u);
    // try_append_range stops at N, whatever the range's size
    Small t;
    auto rest = t.try_append_range(huge);
    EXPECT_EQ(t.size(), 4u);
    EXPECT_EQ(*rest, 4u);
}

namespace {
    struct MovedLeaf {
        int v = 5;
    };

    struct MovedHolder {
        inplace_vector<tracked_ptr<MovedLeaf>, 4> v;
    };
}

// A moved-from vector of a T that is not trivially copyable is empty
// (DESIGN 611 amended by 1025): a vector of handles keeps nothing alive
// after a move; one of a trivially copyable T keeps its elements, the copy
// of their bytes, as C++26's
TEST(InplaceVector, AMovedFromVectorIsEmptyUnlessTIsTriviallyCopyable) {
    inplace_vector<string, 4> a = {"x", "y"};
    auto b = std::move(a);
    EXPECT_TRUE(a.empty());
    ASSERT_EQ(b.size(), 2u);
    EXPECT_EQ(b[1], "y");
    inplace_vector<string, 4> c = {"z"};
    c = std::move(b);
    EXPECT_TRUE(b.empty());
    ASSERT_EQ(c.size(), 2u);
    EXPECT_EQ(c[0], "x");
    auto& same = c;
    c = std::move(same);   // a move into itself changes nothing
    ASSERT_EQ(c.size(), 2u);
    EXPECT_EQ(c[1], "y");
    b.push_back("again");   // a moved-from vector is usable, as an empty one
    EXPECT_EQ(b.size(), 1u);

    inplace_vector<int, 4> i = {1, 2, 3};
    auto j = std::move(i);
    EXPECT_EQ(i.size(), 3u);   // trivially copyable: the copy stays
    EXPECT_EQ(i, j);
    inplace_vector<int, 4> k;
    k = std::move(j);
    EXPECT_EQ(j.size(), 3u);
    EXPECT_EQ(k, i);
    static_assert(std::is_trivially_move_constructible_v<inplace_vector<int, 4>>);
    static_assert(!std::is_trivially_move_constructible_v<inplace_vector<string, 4>>);
}

namespace {
    // A copy constructor of its own and a trivial move: not trivially copyable
    struct OwnCopy {
        int x = 0;
        OwnCopy() = default;
        explicit OwnCopy(int v) : x(v) {}
        OwnCopy(const OwnCopy& o) : x(o.x) {}
        OwnCopy(OwnCopy&&) = default;
        OwnCopy& operator=(const OwnCopy&) = default;
        OwnCopy& operator=(OwnCopy&&) = default;
    };
    static_assert(std::is_trivially_move_constructible_v<OwnCopy> && !std::is_trivially_copyable_v<OwnCopy>);

    // A trivial copy constructor and a copy assignment of its own, which
    // marks the element assigned over
    struct OwnAssign {
        int x = 0;
        bool assigned = false;
        OwnAssign() = default;
        explicit OwnAssign(int v) : x(v) {}
        OwnAssign(const OwnAssign&) = default;
        OwnAssign& operator=(const OwnAssign& o) {
            x = o.x;
            assigned = true;
            return *this;
        }
    };
    static_assert(std::is_trivially_copy_constructible_v<OwnAssign> && !std::is_trivially_copyable_v<OwnAssign>);

    // Trivially destructible, its own address kept by its constructors and
    // its assignment
    struct OwnAddress {
        int x = 0;
        const OwnAddress* self;
        OwnAddress() : self(this) {}
        explicit OwnAddress(int v) : x(v), self(this) {}
        OwnAddress(const OwnAddress& o) : x(o.x), self(this) {}
        OwnAddress& operator=(const OwnAddress& o) {
            x = o.x;
            return *this;
        }
    };
    static_assert(std::is_trivially_destructible_v<OwnAddress> && !std::is_trivially_copy_constructible_v<OwnAddress>);
}

// A T that is not trivially copyable though some of its members are trivial:
// a move empties the source, and an assignment assigns over the elements
// there with T's assignment and makes the rest with T's constructor
// (operator_assign.md), as for any T that is not trivially copyable
TEST(InplaceVector, AnElementWithSomeTrivialMembersIsMovedAndAssignedAsItsOwn) {
    inplace_vector<OwnCopy, 4> a;
    a.emplace_back(1);
    a.emplace_back(2);
    auto b = std::move(a);
    EXPECT_TRUE(a.empty());
    ASSERT_EQ(b.size(), 2u);
    EXPECT_EQ(b[1].x, 2);
    inplace_vector<OwnCopy, 4> c;
    c.emplace_back(9);
    c = std::move(b);
    EXPECT_TRUE(b.empty());
    ASSERT_EQ(c.size(), 2u);
    EXPECT_EQ(c[0].x, 1);

    inplace_vector<OwnAssign, 4> d;
    d.emplace_back(5);
    inplace_vector<OwnAssign, 4> e;
    e.emplace_back(1);
    e.emplace_back(2);
    d = e;
    ASSERT_EQ(d.size(), 2u);
    EXPECT_TRUE(d[0].assigned);    // the one there assigned over
    EXPECT_FALSE(d[1].assigned);   // the rest made by the copy constructor
    EXPECT_EQ(d[0].x, 1);
    EXPECT_EQ(d[1].x, 2);

    inplace_vector<OwnAddress, 4> f;
    f.emplace_back(5);
    inplace_vector<OwnAddress, 4> g;
    g.emplace_back(1);
    g.emplace_back(2);
    g.emplace_back(3);
    f = g;
    ASSERT_EQ(f.size(), 3u);
    for (size_t i = 0; i < f.size(); ++i) {
        EXPECT_EQ(f[i].self, &f[i]) << i;
        EXPECT_EQ(f[i].x, int(i) + 1);
    }
}

TEST(InplaceVector, AMovedFromVectorOfTrackedPointersKeepsNothingAlive) {
    weak_ptr<MovedLeaf> watch;
    tracked_ptr<MovedHolder> h;
    off_frame([&] {
        h = make_tracked<MovedHolder>();
        tracked_ptr<MovedLeaf> leaf = make_tracked<MovedLeaf>();
        watch = leaf;
        h->v.push_back(leaf);
    });
    off_frame([&] {
        auto b = std::move(h->v);   // the move constructor
        EXPECT_TRUE(h->v.empty());
        EXPECT_EQ(b.size(), 1u);
    });
    settle_heap();
    EXPECT_TRUE(watch.expired());   // b let go, the moved-from vector holds nothing

    weak_ptr<MovedLeaf> second;
    inplace_vector<tracked_ptr<MovedLeaf>, 4> b;
    off_frame([&] {
        tracked_ptr<MovedLeaf> leaf = make_tracked<MovedLeaf>();
        second = leaf;
        h->v.push_back(leaf);
        b = std::move(h->v);   // the move assignment
        EXPECT_TRUE(h->v.empty());
    });
    settle_heap();
    EXPECT_FALSE(second.expired());   // b holds it
    b.clear();
    settle_heap();
    EXPECT_TRUE(second.expired());
}

// A move whose element move throws half-way (RULES 7, an exception from an
// element operation; DESIGN 1025): the source keeps every element, those
// moved from among them, as the source is emptied only after the last move;
// the constructor's elements made so far are destroyed; the assignment's
// target keeps what it holds at the throw, assigned and made elements and its
// old ones; no element lost, none left twice
TEST(InplaceVector, AMoveThatThrowsHalfWayLeavesBothSidesValid) {
    using V = inplace_vector<es::Element, 4>;
    const auto values = [](const V& v) {
        std::vector<int> out;
        for (const auto& e : v) {
            out.push_back(e.v);
        }
        return out;
    };
    const int before = es::Element::alive;
    off_frame([&] {
        throwing::Disarm disarm;
        // the move constructor: the second element's move throws
        V a = {0, 1, 2};
        es::countdown.move = 2;
        EXPECT_THROW(V b(std::move(a)), throwing::Error);
        es::countdown = {};
        EXPECT_EQ(values(a), (std::vector<int>{es::Moved, 1, 2}));
        EXPECT_EQ(es::Element::alive - before, 3);   // the one element made in b destroyed

        // the move assignment onto a full target: the first element assigned, the second's assignment throws
        V c = {0, 1, 2};
        V d = {10, 11, 12, 13};
        es::countdown.move = 2;
        EXPECT_THROW(d = std::move(c), throwing::Error);
        es::countdown = {};
        EXPECT_EQ(values(c), (std::vector<int>{es::Moved, 1, 2}));
        EXPECT_EQ(values(d), (std::vector<int>{0, 11, 12, 13}));
        EXPECT_EQ(es::Element::alive - before, 3 + 3 + 4);

        // the move assignment onto a smaller target: its element assigned, one made, the next made throws
        V e = {0, 1, 2};
        V f = {10};
        es::countdown.move = 3;
        EXPECT_THROW(f = std::move(e), throwing::Error);
        es::countdown = {};
        EXPECT_EQ(values(e), (std::vector<int>{es::Moved, es::Moved, 2}));
        EXPECT_EQ(values(f), (std::vector<int>{0, 1}));
        EXPECT_EQ(es::Element::alive - before, 3 + 3 + 4 + 3 + 2);

        // both sides stay usable: the source moves on once nothing throws, and is empty after
        d = std::move(c);
        EXPECT_TRUE(c.empty());
        EXPECT_EQ(values(d), (std::vector<int>{es::Moved, 1, 2}));
        f.push_back(7);
        EXPECT_EQ(values(f), (std::vector<int>{0, 1, 7}));
    });
    EXPECT_EQ(es::Element::alive, before);   // every element of every side destroyed once
}

namespace {
    // An element whose slots the vector zeroes (it may hold a tracked word:
    // not trivially default constructible, a pointer's size and alignment),
    // whose constructions, copies and moves throw at the k-th call of their
    // kind (tests/throwing.h's countdowns), and which writes its words before
    // it can throw: a slot whose constructor threw holds them
    struct Zelem {
        inline static int alive = 0;

        int v = 0;
        int filler = 0x5a5a5a5a;
        const void* word = &alive;

        Zelem()
        : v(5) {
            throwing::tick(throwing::countdown.construct, "construct");
            ++alive;
        }

        Zelem(int x)
        : v(x) {
            throwing::tick(throwing::countdown.construct, "construct");
            ++alive;
        }

        Zelem(const Zelem& o)
        : v(o.v) {
            throwing::tick(throwing::countdown.copy, "copy");
            ++alive;
        }

        Zelem(Zelem&& o)
        : v(o.v) {
            throwing::tick(throwing::countdown.move, "move");
            o.v = es::Moved;
            ++alive;
        }

        Zelem& operator=(const Zelem& o) {
            throwing::tick(throwing::countdown.copy, "copy");
            v = o.v;
            return *this;
        }

        Zelem& operator=(Zelem&& o) {
            throwing::tick(throwing::countdown.move, "move");
            v = o.v;
            o.v = es::Moved;
            return *this;
        }

        ~Zelem() {
            --alive;
        }

        friend bool operator==(const Zelem& a, const Zelem& b) noexcept {
            return a.v == b.v;
        }
    };
    static_assert(sgcl::detail::InplaceZeroed<Zelem>);

    constexpr size_t ZN = 4;
    using ZV = inplace_vector<Zelem, ZN>;
    using Ints = std::vector<int>;

    Ints values(const ZV& v) {
        Ints out;
        for (const auto& e : v) {
            out.push_back(e.v);
        }
        return out;
    }

    // Every byte of the slots past size() zero
    bool zero_past_size(const ZV& v) {
        const auto* b = reinterpret_cast<const unsigned char*>(v.data());
        for (size_t i = v.size() * sizeof(Zelem); i < ZN * sizeof(Zelem); ++i) {
            if (b[i] != 0) {
                return false;
            }
        }
        return true;
    }

    Ints ints_from(int first, size_t n) {
        Ints out;
        for (size_t i = 0; i < n; ++i) {
            out.push_back(first + int(i));
        }
        return out;
    }

    Ints joined(Ints a, const Ints& b) {
        a.insert(a.end(), b.begin(), b.end());
        return a;
    }

    Ints inserted(Ints a, size_t at, const Ints& b) {
        a.insert(a.begin() + ptrdiff_t(at), b.begin(), b.end());
        return a;
    }

    bool is_prefix(const Ints& a, const Ints& b) {
        return a.size() <= b.size() && std::equal(a.begin(), a.end(), b.begin());
    }

    std::string text(const Ints& a) {
        std::string s = "{";
        for (size_t i = 0; i < a.size(); ++i) {
            s += (i ? " " : "") + std::to_string(a[i]);
        }
        return s + "}";
    }

    // The arguments of a member, made before a throw point is armed: a sized
    // range whose iterators are sized (vec), one whose iterators are not
    // (lst), a range of one pass without a size, a value, a list; and the
    // vector a constructor makes
    struct Args {
        std::vector<Zelem> vec;
        std::list<Zelem> lst;
        Zelem value{7};
        const std::initializer_list<Zelem>* list = nullptr;
        std::optional<ZV> made;

        auto one_pass() const {
            return std::ranges::subrange(es::InputOf<Zelem>{vec.data()}, es::InputOf<Zelem>{vec.data() + vec.size()});
        }
    };

    // What a member's page says it leaves: as it was; the elements made
    // before the throw kept (a prefix of the result); the first N of the
    // range; valid elements; for a throw of a move while the elements turn,
    // as it was or every element made
    enum class Keep { Unchanged, Prefix, FirstN, Valid, Turned };

    struct Expect {
        Ints v;               // the vector after a return
        Ints o;               // the second vector after a return
        Ints made;            // the vector a constructor made
        bool full = false;    // bad_alloc: the elements are more than N
        bool makes = false;   // a constructor
    };

    struct Op {
        std::string name;
        size_t k = 0;           // the elements of the ranges of Args
        bool binary = false;    // over every state of the second vector too
        std::function<std::optional<Expect>(const Ints& v, const Ints& o)> model;   // nullopt: not for this state
        std::function<void(ZV& v, ZV& o, Args& a)> run;
        Keep on_full = Keep::Unchanged;
        std::function<Keep(unsigned kind)> on_throw;
    };

    struct Domain {
        struct Report {
            int runs = 0;
            std::string first;                // the first run that showed it
            std::set<std::string> members;    // the members and argument forms
        };

        std::map<std::string, Report> reports;   // by what the run showed
        int runs = 0;
        int with_throw = 0;

        void say(const std::string& what, const std::string& member, const std::string& where) {
            auto& r = reports[what];
            if (r.runs++ == 0) {
                r.first = where;
            }
            r.members.insert(member);
        }

        // One run of op on the states sv, so with the kind-th countdown at
        // k (no throw for kind 0); whether the armed point was reached
        bool run(const Op& op, const Ints& sv, const Ints& so, const Expect& e, unsigned kind, int k) {
            throwing::Disarm disarm;
            const std::string where = op.name + " on " + text(sv) + (op.binary ? " and " + text(so) : "")
                                      + (kind ? ", the " + std::to_string(k) + ". " + es::kind_name(kind) + " throws" : "");
            ZV v;
            ZV o;
            for (int x : sv) {
                v.emplace_back(x);
            }
            for (int x : so) {
                o.emplace_back(x);
            }
            Args a;
            for (int x : ints_from(7, op.k)) {
                a.vec.emplace_back(x);
                a.lst.emplace_back(x);
            }
            const std::initializer_list<Zelem> list = {Zelem(7), Zelem(8)};
            a.list = &list;
            const int outside = Zelem::alive - int(v.size() + o.size());
            if (kind) {
                es::counter_of(kind) = k;
            }
            enum { Returned, Full, Threw } how = Returned;
            try {
                op.run(v, o, a);
            } catch (const std::bad_alloc&) {
                how = Full;
            } catch (const throwing::Error&) {
                how = Threw;
            }
            const bool fired = kind != 0 && es::counter_of(kind) == 0;
            throwing::countdown = {};
            ++runs;
            const auto fail = [&](const std::string& what) {
                say(what, op.name, where);
            };
            const Ints av = values(v);
            const Ints ao = values(o);
            if (!zero_past_size(v) || !zero_past_size(o) || (a.made && !zero_past_size(*a.made))) {
                fail("a byte of a slot past size() is not zero");
            }
            if (Zelem::alive - outside != int(v.size() + o.size() + (a.made ? a.made->size() : 0))) {
                fail("the elements alive are not the elements held");
            }
            const auto keep = [&](Keep g) {
                switch (g) {
                case Keep::Unchanged:
                    if (av != sv || ao != so || a.made) {
                        fail("the vector is not as it was");
                    }
                    break;
                case Keep::Prefix:
                    if (!is_prefix(sv, av) || !is_prefix(av, e.v)) {
                        fail("the elements held are not the old ones and those made before the throw");
                    }
                    break;
                case Keep::FirstN:
                    if (av.size() != ZN || !is_prefix(av, e.v)) {
                        fail("the vector does not hold the first N elements");
                    }
                    break;
                case Keep::Valid:
                    break;
                case Keep::Turned:
                    if (av != sv && av.size() != e.v.size()) {
                        fail("the vector is neither as it was nor holds every element made");
                    }
                    break;
                }
            };
            switch (how) {
            case Returned:
                if (e.full) {
                    fail("returned where the page says bad_alloc");
                } else if (av != e.v || ao != e.o) {
                    fail("the result is not the page's");
                } else if (e.makes && (!a.made || values(*a.made) != e.made)) {
                    fail("the vector made is not the page's");
                }
                break;
            case Full:
                if (!e.full) {
                    fail("bad_alloc where the page says none");
                } else {
                    keep(op.on_full);
                }
                break;
            case Threw:
                if (!fired) {
                    fail("an error that was not armed");
                }
                keep(op.on_throw(kind));
                break;
            }
            return fired;
        }
    };

    // Every member that makes elements, each argument form at its
    // boundaries (every position, counts and ranges of 0 to N + 1 elements,
    // ranges sized by their iterators, sized without them and of one pass)
    std::vector<Op> growing_members() {
        std::vector<Op> ops;
        const auto strict = [](unsigned) { return Keep::Unchanged; };
        const auto made_then_turned = [](unsigned kind) { return kind == throwing::Move ? Keep::Turned : Keep::Unchanged; };
        const auto made_stay = [](unsigned) { return Keep::Prefix; };
        const auto valid = [](unsigned) { return Keep::Valid; };
        // the result of a member that changes v alone; bad_alloc past N
        const auto alone = [](Ints r, const Ints& o) {
            Expect e;
            e.full = r.size() > ZN;
            e.v = std::move(r);
            e.o = o;
            return std::optional<Expect>(std::move(e));
        };
        const auto made = [](const Ints& v, const Ints& o, Ints m) {
            Expect e;
            e.v = v;
            e.o = o;
            e.makes = true;
            e.full = m.size() > ZN;
            e.made = std::move(m);
            return std::optional<Expect>(std::move(e));
        };
        const std::vector<size_t> counts = {0, 1, 2, ZN + 1};

        ops.push_back({"emplace_back(7)", 0, false, [=](const Ints& v, const Ints& o) { return alone(joined(v, {7}), o); },
                       [](ZV& v, ZV&, Args&) { v.emplace_back(7); }, Keep::Unchanged, strict});
        ops.push_back({"push_back(const T&)", 0, false, [=](const Ints& v, const Ints& o) { return alone(joined(v, {7}), o); },
                       [](ZV& v, ZV&, Args& a) { v.push_back(a.value); }, Keep::Unchanged, strict});
        ops.push_back({"push_back(T&&)", 0, false, [=](const Ints& v, const Ints& o) { return alone(joined(v, {7}), o); },
                       [](ZV& v, ZV&, Args& a) { v.push_back(std::move(a.value)); }, Keep::Unchanged, strict});
        // an element of the vector as the value: read while the vector grows
        for (size_t j = 0; j < ZN; ++j) {
            const std::string el = "element " + std::to_string(j);
            ops.push_back({"push_back(" + el + ")", 0, false,
                           [=](const Ints& v, const Ints& o) { return j < v.size() ? alone(joined(v, {v[j]}), o) : std::nullopt; },
                           [=](ZV& v, ZV&, Args&) { v.push_back(v[j]); }, Keep::Unchanged, strict});
            for (size_t at = 0; at <= ZN; ++at) {
                const std::string pos = "begin()+" + std::to_string(at);
                for (size_t n : {size_t(1), size_t(2)}) {
                    ops.push_back({"insert(" + pos + ", " + std::to_string(n) + ", " + el + ")", 0, false,
                                   [=](const Ints& v, const Ints& o) {
                                       return j < v.size() && at <= v.size() ? alone(inserted(v, at, Ints(n, v[j])), o) : std::nullopt;
                                   },
                                   [=](ZV& v, ZV&, Args&) { v.insert(v.begin() + ptrdiff_t(at), n, v[j]); }, Keep::Unchanged, made_then_turned});
                }
            }
            for (size_t n : counts) {
                ops.push_back({"resize(" + std::to_string(n) + ", " + el + ")", 0, false,
                               [=](const Ints& v, const Ints& o) {
                                   if (j >= v.size()) {
                                       return std::optional<Expect>();
                                   }
                                   Ints r = v;
                                   r.resize(n, v[j]);
                                   return alone(r, o);
                               },
                               [=](ZV& v, ZV&, Args&) { v.resize(n, v[j]); }, Keep::Unchanged, made_stay});
                ops.push_back({"assign(" + std::to_string(n) + ", " + el + ")", 0, false,
                               [=](const Ints& v, const Ints& o) { return j < v.size() ? alone(Ints(n, v[j]), o) : std::nullopt; },
                               [=](ZV& v, ZV&, Args&) { v.assign(n, v[j]); }, Keep::Unchanged, valid});
            }
        }
        ops.push_back({"try_emplace_back(7)", 0, false,
                       [=](const Ints& v, const Ints& o) { return alone(v.size() == ZN ? v : joined(v, {7}), o); },
                       [](ZV& v, ZV&, Args&) { (void)v.try_emplace_back(7); }, Keep::Unchanged, strict});
        ops.push_back({"unchecked_emplace_back(7)", 0, false,
                       [=](const Ints& v, const Ints& o) { return v.size() == ZN ? std::nullopt : alone(joined(v, {7}), o); },
                       [](ZV& v, ZV&, Args&) { v.unchecked_emplace_back(7); }, Keep::Unchanged, strict});
        for (size_t at = 0; at <= ZN; ++at) {
            const std::string pos = "begin()+" + std::to_string(at);
            const auto in = [=](Ints add) {
                return [=](const Ints& v, const Ints& o) { return at > v.size() ? std::nullopt : alone(inserted(v, at, add), o); };
            };
            ops.push_back({"emplace(" + pos + ", 7)", 0, false, in({7}),
                           [=](ZV& v, ZV&, Args&) { v.emplace(v.begin() + ptrdiff_t(at), 7); }, Keep::Unchanged, made_then_turned});
            ops.push_back({"insert(" + pos + ", const T&)", 0, false, in({7}),
                           [=](ZV& v, ZV&, Args& a) { v.insert(v.begin() + ptrdiff_t(at), a.value); }, Keep::Unchanged, made_then_turned});
            ops.push_back({"insert(" + pos + ", T&&)", 0, false, in({7}),
                           [=](ZV& v, ZV&, Args& a) { v.insert(v.begin() + ptrdiff_t(at), std::move(a.value)); }, Keep::Unchanged, made_then_turned});
            ops.push_back({"insert(" + pos + ", {7, 8})", 0, false, in({7, 8}),
                           [=](ZV& v, ZV&, Args& a) { v.insert(v.begin() + ptrdiff_t(at), *a.list); }, Keep::Unchanged, made_then_turned});
            for (size_t n : counts) {
                const std::string c = std::to_string(n);
                ops.push_back({"insert(" + pos + ", " + c + ", const T&)", 0, false, in(Ints(n, 7)),
                               [=](ZV& v, ZV&, Args& a) { v.insert(v.begin() + ptrdiff_t(at), n, a.value); }, Keep::Unchanged, made_then_turned});
                ops.push_back({"insert(" + pos + ", first, last) of " + c + ", sized", n, false, in(ints_from(7, n)),
                               [=](ZV& v, ZV&, Args& a) { v.insert(v.begin() + ptrdiff_t(at), a.vec.begin(), a.vec.end()); },
                               Keep::Unchanged, made_then_turned});
                ops.push_back({"insert(" + pos + ", first, last) of " + c + ", one pass", n, false, in(ints_from(7, n)),
                               [=](ZV& v, ZV&, Args& a) { auto r = a.one_pass(); v.insert(v.begin() + ptrdiff_t(at), r.begin(), r.end()); },
                               Keep::Unchanged, made_then_turned});
                ops.push_back({"insert_range(" + pos + ", std::vector of " + c + ")", n, false, in(ints_from(7, n)),
                               [=](ZV& v, ZV&, Args& a) { v.insert_range(v.begin() + ptrdiff_t(at), a.vec); }, Keep::Unchanged, made_then_turned});
                ops.push_back({"insert_range(" + pos + ", std::list of " + c + ")", n, false, in(ints_from(7, n)),
                               [=](ZV& v, ZV&, Args& a) { v.insert_range(v.begin() + ptrdiff_t(at), a.lst); }, Keep::Unchanged, made_then_turned});
                ops.push_back({"insert_range(" + pos + ", one pass of " + c + ")", n, false, in(ints_from(7, n)),
                               [=](ZV& v, ZV&, Args& a) { v.insert_range(v.begin() + ptrdiff_t(at), a.one_pass()); }, Keep::Unchanged, made_then_turned});
            }
        }
        for (size_t n : counts) {
            const std::string c = std::to_string(n);
            const auto more = [=](const Ints& v, const Ints& o) { return alone(joined(v, ints_from(7, n)), o); };
            const auto fresh = [=](const Ints&, const Ints& o) { return alone(ints_from(7, n), o); };
            ops.push_back({"append_range(std::vector of " + c + ")", n, false, more,
                           [](ZV& v, ZV&, Args& a) { v.append_range(a.vec); }, Keep::Unchanged, made_stay});
            ops.push_back({"append_range(std::list of " + c + ")", n, false, more,
                           [](ZV& v, ZV&, Args& a) { v.append_range(a.lst); }, Keep::Unchanged, made_stay});
            ops.push_back({"append_range(one pass of " + c + ")", n, false, more,
                           [](ZV& v, ZV&, Args& a) { v.append_range(a.one_pass()); }, Keep::Prefix, made_stay});
            ops.push_back({"try_append_range(std::vector of " + c + ")", n, false,
                           [=](const Ints& v, const Ints& o) {
                               Ints r = joined(v, ints_from(7, n));
                               r.resize(std::min(r.size(), ZN));
                               return alone(r, o);
                           },
                           [](ZV& v, ZV&, Args& a) { (void)v.try_append_range(a.vec); }, Keep::Unchanged, made_stay});
            ops.push_back({"resize(" + c + ")", 0, false,
                           [=](const Ints& v, const Ints& o) { Ints r = v; r.resize(n, 5); return alone(r, o); },
                           [=](ZV& v, ZV&, Args&) { v.resize(n); }, Keep::Unchanged, made_stay});
            ops.push_back({"resize(" + c + ", const T&)", 0, false,
                           [=](const Ints& v, const Ints& o) { Ints r = v; r.resize(n, 7); return alone(r, o); },
                           [=](ZV& v, ZV&, Args& a) { v.resize(n, a.value); }, Keep::Unchanged, made_stay});
            ops.push_back({"assign(" + c + ", const T&)", 0, false, [=](const Ints&, const Ints& o) { return alone(Ints(n, 7), o); },
                           [=](ZV& v, ZV&, Args& a) { v.assign(n, a.value); }, Keep::Unchanged, valid});
            ops.push_back({"assign(first, last) of " + c + ", sized", n, false, fresh,
                           [](ZV& v, ZV&, Args& a) { v.assign(a.vec.begin(), a.vec.end()); }, Keep::Unchanged, valid});
            ops.push_back({"assign(first, last) of " + c + ", one pass", n, false, fresh,
                           [](ZV& v, ZV&, Args& a) { auto r = a.one_pass(); v.assign(r.begin(), r.end()); }, Keep::FirstN, valid});
            ops.push_back({"assign_range(std::vector of " + c + ")", n, false, fresh,
                           [](ZV& v, ZV&, Args& a) { v.assign_range(a.vec); }, Keep::Unchanged, valid});
            ops.push_back({"assign_range(std::list of " + c + ")", n, false, fresh,
                           [](ZV& v, ZV&, Args& a) { v.assign_range(a.lst); }, Keep::Unchanged, valid});
            ops.push_back({"assign_range(one pass of " + c + ")", n, false, fresh,
                           [](ZV& v, ZV&, Args& a) { v.assign_range(a.one_pass()); }, Keep::FirstN, valid});
            ops.push_back({"construct(" + c + ")", 0, false, [=](const Ints& v, const Ints& o) { return made(v, o, Ints(n, 5)); },
                           [=](ZV&, ZV&, Args& a) { a.made.emplace(n); }, Keep::Unchanged, strict});
            ops.push_back({"construct(" + c + ", const T&)", 0, false, [=](const Ints& v, const Ints& o) { return made(v, o, Ints(n, 7)); },
                           [=](ZV&, ZV&, Args& a) { a.made.emplace(n, a.value); }, Keep::Unchanged, strict});
            ops.push_back({"construct(first, last) of " + c + ", sized", n, false,
                           [=](const Ints& v, const Ints& o) { return made(v, o, ints_from(7, n)); },
                           [](ZV&, ZV&, Args& a) { a.made.emplace(a.vec.begin(), a.vec.end()); }, Keep::Unchanged, strict});
            ops.push_back({"construct(first, last) of " + c + ", one pass", n, false,
                           [=](const Ints& v, const Ints& o) { return made(v, o, ints_from(7, n)); },
                           [](ZV&, ZV&, Args& a) { auto r = a.one_pass(); a.made.emplace(r.begin(), r.end()); }, Keep::Unchanged, strict});
            ops.push_back({"construct(from_range, std::vector of " + c + ")", n, false,
                           [=](const Ints& v, const Ints& o) { return made(v, o, ints_from(7, n)); },
                           [](ZV&, ZV&, Args& a) { a.made.emplace(sgcl::from_range, a.vec); }, Keep::Unchanged, strict});
            ops.push_back({"construct(from_range, std::list of " + c + ")", n, false,
                           [=](const Ints& v, const Ints& o) { return made(v, o, ints_from(7, n)); },
                           [](ZV&, ZV&, Args& a) { a.made.emplace(sgcl::from_range, a.lst); }, Keep::Unchanged, strict});
            ops.push_back({"construct(from_range, one pass of " + c + ")", n, false,
                           [=](const Ints& v, const Ints& o) { return made(v, o, ints_from(7, n)); },
                           [](ZV&, ZV&, Args& a) { a.made.emplace(sgcl::from_range, a.one_pass()); }, Keep::Unchanged, strict});
        }
        ops.push_back({"assign({7, 8})", 0, false, [=](const Ints&, const Ints& o) { return alone({7, 8}, o); },
                       [](ZV& v, ZV&, Args& a) { v.assign(*a.list); }, Keep::Unchanged, valid});
        ops.push_back({"operator=({7, 8})", 0, false, [=](const Ints&, const Ints& o) { return alone({7, 8}, o); },
                       [](ZV& v, ZV&, Args& a) { v = *a.list; }, Keep::Unchanged, valid});
        ops.push_back({"construct({7, 8})", 0, false, [=](const Ints& v, const Ints& o) { return made(v, o, {7, 8}); },
                       [](ZV&, ZV&, Args& a) { a.made.emplace(*a.list); }, Keep::Unchanged, strict});
        ops.push_back({"copy-construct", 0, false, [=](const Ints& v, const Ints& o) { return made(v, o, v); },
                       [](ZV& v, ZV&, Args& a) { a.made.emplace(v); }, Keep::Unchanged, strict});
        ops.push_back({"move-construct", 0, false, [=](const Ints& v, const Ints& o) { return made({}, o, v); },
                       [](ZV& v, ZV&, Args& a) { a.made.emplace(std::move(v)); }, Keep::Unchanged, valid});
        ops.push_back({"copy-assign", 0, true,
                       [](const Ints&, const Ints& o) { Expect e; e.v = o; e.o = o; return std::optional<Expect>(e); },
                       [](ZV& v, ZV& o, Args&) { v = o; }, Keep::Unchanged, valid});
        ops.push_back({"move-assign", 0, true,
                       [](const Ints&, const Ints& o) { Expect e; e.v = o; return std::optional<Expect>(e); },
                       [](ZV& v, ZV& o, Args&) { v = std::move(o); }, Keep::Unchanged, valid});
        ops.push_back({"swap", 0, true,
                       [](const Ints& v, const Ints& o) { Expect e; e.v = o; e.o = v; return std::optional<Expect>(e); },
                       [](ZV& v, ZV& o, Args&) { v.swap(o); }, Keep::Unchanged, valid});
        return ops;
    }
}

// Every member that makes elements, in every state of a vector of four
// elements that the vector zeroes, each argument form at its boundaries (an
// element of the vector as the value among them), run once without a throw and then with a throw at the k-th construction,
// copy or move of an element for every k the member reaches. After each run
// the state is compared whole: the size and the values against what the
// page says (the result; as it was; the elements made before the throw;
// the first N), every byte of the slots past size() zero, and the elements
// alive exactly the elements held. Insert of a count (its copies made and
// left: a vector of 3 became 5), the slot of a constructor that threw (not
// zero again) and assign_range of a sized range without sized iterators
// (changed before bad_alloc) failed here (DESIGN 1287)
TEST(InplaceVector, EveryGrowingMemberAtEveryThrowPoint) {
    Domain d;
    const std::vector<Op> ops = growing_members();
    for (const Op& op : ops) {
        for (size_t s = 0; s <= ZN; ++s) {
            for (size_t t = 0; t <= (op.binary ? ZN : 0); ++t) {
                const Ints sv = ints_from(1, s);
                const Ints so = ints_from(21, t);
                const std::optional<Expect> e = op.model(sv, so);
                if (!e) {
                    continue;
                }
                d.run(op, sv, so, *e, 0, 0);
                for (unsigned kind : {unsigned(throwing::Construct), unsigned(throwing::Copy), unsigned(throwing::Move)}) {
                    for (int k = 1; d.run(op, sv, so, *e, kind, k); ++k) {
                        ++d.with_throw;
                    }
                }
            }
        }
    }
    for (const auto& [what, r] : d.reports) {
        std::string members;
        for (const auto& m : r.members) {
            members += (members.empty() ? "" : "; ") + m;
        }
        ADD_FAILURE() << what << ": " << r.runs << " runs; the first: " << r.first << "; the members: " << members;
    }
    // the domain's reach (the test's properties runs and with_throw, in
    // --gtest_output): with the header of DESIGN 1287 305 members and
    // argument forms, 5817 runs, 1441 of them with a throw of an element
    // operation; the bound keeps the throws from being lost to a change of
    // the argument forms
    RecordProperty("runs", d.runs);
    RecordProperty("with_throw", d.with_throw);
    EXPECT_EQ(ops.size(), 305u);
    EXPECT_GE(d.with_throw, 1000) << "runs " << d.runs << ", with a throw " << d.with_throw;
}

namespace {
    // A value that owns its int: no copy of it can be made
    struct Owned {
        std::unique_ptr<int> p;

        explicit Owned(int x)
        : p(std::make_unique<int>(x)) {}

        friend bool operator==(const Owned& a, const Owned& b) noexcept {
            return a.p && b.p && *a.p == *b.p;
        }
    };

    // Equal to an element of the same number and another tag, so not equal
    // to itself: as the value of erase it is kept, and moved down when an
    // element before it is removed
    struct Twin {
        std::unique_ptr<int> p;
        int tag = 0;

        Twin(int x, int t)
        : p(std::make_unique<int>(x))
        , tag(t) {}

        friend bool operator==(const Twin& a, const Twin& b) noexcept {
            return a.p && b.p && *a.p == *b.p && a.tag != b.tag;
        }
    };
}

namespace {
    // An element that counts its copies into the count a test lends
    struct CopyCounted {
        static inline long* copies = nullptr;
        int v = 0;
        explicit CopyCounted(int x) noexcept : v(x) {}
        CopyCounted(const CopyCounted& o) noexcept : v(o.v) {
            if (copies) {
                ++*copies;
            }
        }
        CopyCounted(CopyCounted&&) noexcept = default;
        CopyCounted& operator=(const CopyCounted&) noexcept = default;
        CopyCounted& operator=(CopyCounted&&) noexcept = default;
        friend bool operator==(const CopyCounted& a, const CopyCounted& b) noexcept { return a.v == b.v; }
    };
}

// erase(c, value) of a T that can be swapped makes no copy of the value
// (erase_if.md (1)), whether the value is an element or not
TEST(InplaceVector, EraseByValueMakesNoCopy) {
    long copies = 0;
    for (size_t k = 0; k < 4; ++k) {
        inplace_vector<CopyCounted, 4> v;
        for (int x : {1, 2, 1, 2}) {
            v.emplace_back(x);
        }
        CopyCounted::copies = &copies;
        const size_t n = erase(v, v[k]);
        CopyCounted::copies = nullptr;
        EXPECT_EQ(n, 2u) << k;
        EXPECT_EQ(copies, 0) << k;
    }
    inplace_vector<CopyCounted, 4> w;
    w.emplace_back(3);
    const CopyCounted three(3);
    CopyCounted::copies = &copies;
    EXPECT_EQ(erase(w, three), 1u);
    CopyCounted::copies = nullptr;
    EXPECT_EQ(copies, 0);
}

// erase(c, value) with value an element of c: the elements equal to value as
// it was at entry removed, the others in their order, with no copy of value
// (a T without a copy constructor too). Every sequence of 0 to 6 elements
// over {1, 2} with each of its elements as the value, against the model
// (the elements not equal to that number). A move-only T gave {2, 1} for
// {1, 2, 1, 2} and its first element (DESIGN 1287); the constant evaluation
// is in inplace_vector_constant.cpp
TEST(InplaceVector, EraseOfAnElementOfTheVector) {
    int cases = 0;
    std::map<std::string, std::pair<int, std::string>> wrong;   // the kind of T -> (cases, the first)
    const auto check = [&](const char* kind, size_t got_gone, const Ints& got, size_t gone, const Ints& want, const std::string& where) {
        if (got_gone != gone || got != want) {
            auto& w = wrong[kind];
            if (w.first++ == 0) {
                w.second = where + ": removed " + std::to_string(got_gone) + ", left " + text(got);
            }
        }
    };
    for (size_t len = 0; len <= 6; ++len) {
        for (size_t bits = 0; bits < (size_t(1) << len); ++bits) {
            Ints seq;
            for (size_t i = 0; i < len; ++i) {
                seq.push_back(bits >> i & 1 ? 2 : 1);
            }
            for (size_t j = 0; j < len; ++j) {
                Ints want;
                for (int x : seq) {
                    if (x != seq[j]) {
                        want.push_back(x);
                    }
                }
                const size_t gone = len - want.size();
                const std::string where = text(seq) + " and its element " + std::to_string(j);
                inplace_vector<int, 6> i;
                inplace_vector<string, 6> s;
                inplace_vector<Owned, 6> o;
                for (int x : seq) {
                    i.push_back(x);
                    s.push_back(string(std::to_string(x)));
                    o.emplace_back(x);
                }
                size_t n = erase(i, i[j]);
                check("int", n, Ints(i.begin(), i.end()), gone, want, where);
                n = erase(s, s[j]);
                Ints got;
                for (const auto& x : s) {
                    got.push_back(std::stoi(std::string(x.as_string_view())));
                }
                check("string", n, got, gone, want, where);
                n = erase(o, o[j]);
                got.clear();
                for (const auto& x : o) {
                    got.push_back(x.p ? *x.p : -1);
                }
                check("a T without a copy", n, got, gone, want, where);
                ++cases;
            }
        }
    }
    for (const auto& [kind, w] : wrong) {
        ADD_FAILURE() << kind << ": " << w.first << " cases wrong; the first: " << w.second;
    }
    EXPECT_EQ(cases, 642);   // the sum of len * 2^len for len 0 to 6
    // a value not equal to itself: kept, moved down past a removed element
    inplace_vector<Twin, 4> t;
    t.emplace_back(1, 0);
    t.emplace_back(1, 1);
    t.emplace_back(2, 0);
    t.emplace_back(1, 2);
    EXPECT_EQ(erase(t, t[1]), 2u);   // (1, 0) and (1, 2) equal (1, 1); (1, 1) does not equal itself
    ASSERT_EQ(t.size(), 2u);
    ASSERT_TRUE(t[0].p && t[1].p);
    EXPECT_EQ(*t[0].p, 1);
    EXPECT_EQ(t[0].tag, 1);
    EXPECT_EQ(*t[1].p, 2);
    // the same value moved down past a kept and a removed element: it is
    // followed to its new slot, so the element after it is compared with
    // it there (a Twin before the vector, equal to nothing here, would
    // leave that element kept)
    struct {
        Twin before{9, 9};
        inplace_vector<Twin, 4> v;
    } u;
    u.v.emplace_back(2, 0);
    u.v.emplace_back(1, 0);
    u.v.emplace_back(1, 1);
    u.v.emplace_back(1, 2);
    EXPECT_EQ(erase(u.v, u.v[2]), 2u);   // (1, 0) and (1, 2) equal (1, 1)
    ASSERT_EQ(u.v.size(), 2u);
    ASSERT_TRUE(u.v[0].p && u.v[1].p);
    EXPECT_EQ(*u.v[0].p, 2);
    EXPECT_EQ(*u.v[1].p, 1);
    EXPECT_EQ(u.v[1].tag, 1);
    // the plain kind: NaN equals nothing, itself included
    inplace_vector<double, 4> d = {std::nan(""), 1.0, std::nan(""), 2.0};
    EXPECT_EQ(erase(d, d[0]), 0u);
    EXPECT_EQ(d.size(), 4u);
    EXPECT_EQ(erase(d, d[1]), 1u);
    ASSERT_EQ(d.size(), 3u);
    EXPECT_TRUE(std::isnan(d[0]) && std::isnan(d[1]));
    EXPECT_EQ(d[2], 2.0);
    inplace_vector<int, 0> none;
    EXPECT_EQ(erase(none, 1), 0u);
}

namespace {
    // The countdowns of erase's element operations, each armed on its own
    // (tests/throwing.h's move countdown serves construction and
    // assignment together)
    struct EraseCountdowns {
        int compare = 0;
        int assign = 0;      // move assignment
        int construct = 0;   // move construction (std::swap's temporary)
        int swap = 0;        // a swap of the type's own
    };
    thread_local EraseCountdowns erase_countdown;

    // An element of the zeroed kind whose comparison, move assignment and
    // move construction count down, with OwnSwap a swap of its own found
    // by ADL, otherwise std::swap's path (a move construction and two move
    // assignments)
    template<bool OwnSwap>
    struct Eelem {
        static constexpr int Moved = -1;
        inline static int alive = 0;
        inline static int swaps = 0;

        int v = 0;
        const void* word = &alive;

        Eelem(int x)
        : v(x) {
            ++alive;
        }

        Eelem(Eelem&& o)
        : v(o.v) {
            throwing::tick(erase_countdown.construct, "move construction");
            o.v = Moved;
            ++alive;
        }

        Eelem& operator=(Eelem&& o) {
            throwing::tick(erase_countdown.assign, "move assignment");
            v = o.v;
            o.v = Moved;
            return *this;
        }

        ~Eelem() {
            --alive;
        }

        friend bool operator==(const Eelem& a, const Eelem& b) {
            throwing::tick(erase_countdown.compare, "comparison");
            return a.v == b.v;
        }

        friend void swap(Eelem& a, Eelem& b)
            requires OwnSwap
        {
            throwing::tick(erase_countdown.swap, "swap");
            std::swap(a.v, b.v);
            ++swaps;
        }
    };
    static_assert(sgcl::detail::InplaceZeroed<Eelem<false>>);
    static_assert(sgcl::detail::InplaceZeroed<Eelem<true>>);

    // Every byte of the slots past size() zero
    template<class T, size_t N>
    bool all_zero_past_size(const inplace_vector<T, N>& v) {
        const auto* b = reinterpret_cast<const unsigned char*>(v.data());
        for (size_t i = v.size() * sizeof(T); i < N * sizeof(T); ++i) {
            if (b[i] != 0) {
                return false;
            }
        }
        return true;
    }

    // erase(c, value) over every vector of 0 to 4 elements over {1, 2},
    // every element as the value and the values 1 and 2 from outside, with
    // the comparison, the move assignment, the move construction and the
    // own swap each armed at k = 1, 2, ... until a run ends without a
    // throw. A run that throws keeps the size, holds live exactly the
    // elements of the vector (and the value from outside) and leaves every
    // byte past size() zero; a run that ends removes what the model says.
    // The failures, grouped by what failed: (runs, the first)
    template<bool OwnSwap>
    void erase_at_every_throw(int& runs, int& with_throw, std::map<std::string, std::pair<int, std::string>>& wrong) {
        using E = Eelem<OwnSwap>;
        using V = inplace_vector<E, 4>;
        const auto fail = [&](const char* what, const std::string& where) {
            auto& w = wrong[std::string(OwnSwap ? "own swap: " : "std::swap: ") + what];
            if (w.first++ == 0) {
                w.second = where;
            }
        };
        int EraseCountdowns::* const kinds[] = {
            &EraseCountdowns::compare, &EraseCountdowns::assign, &EraseCountdowns::construct, &EraseCountdowns::swap};
        const char* const names[] = {"comparison", "move assignment", "move construction", "swap"};
        for (size_t len = 0; len <= 4; ++len) {
            for (size_t bits = 0; bits < (size_t(1) << len); ++bits) {
                Ints seq;
                for (size_t i = 0; i < len; ++i) {
                    seq.push_back(bits >> i & 1 ? 2 : 1);
                }
                // j < len: the element j as the value; len, len + 1: 1 and 2 from outside
                for (size_t j = 0; j < len + 2; ++j) {
                    const int x = j < len ? seq[j] : int(j - len) + 1;
                    Ints want;
                    for (int e : seq) {
                        if (e != x) {
                            want.push_back(e);
                        }
                    }
                    for (size_t kind = 0; kind < 4; ++kind) {
                        for (int k = 1;; ++k) {
                            const int before = E::alive;
                            bool threw = false;
                            {
                                const E outside(x);
                                V c;
                                for (int e : seq) {
                                    c.emplace_back(e);
                                }
                                const E& value = j < len ? c[j] : outside;
                                const std::string where = text(seq) + (j < len ? " and its element " + std::to_string(j) : " and " + std::to_string(x) + " from outside") + ", the " + std::to_string(k) + ". " + names[kind] + " throws";
                                erase_countdown = {};
                                erase_countdown.*kinds[kind] = k;
                                size_t gone = 0;
                                try {
                                    gone = erase(c, value);
                                } catch (const throwing::Error&) {
                                    threw = true;
                                }
                                erase_countdown = {};
                                ++runs;
                                if (threw) {
                                    ++with_throw;
                                    if (c.size() != len) {
                                        fail("the size changed after a throw", where);
                                    }
                                } else {
                                    Ints got;
                                    for (const auto& e : c) {
                                        got.push_back(e.v);
                                    }
                                    if (got != want || gone != len - want.size()) {
                                        fail("a wrong result", where);
                                    }
                                }
                                if (E::alive != before + 1 + int(c.size())) {
                                    fail("the live elements are not those held", where);
                                }
                                if (!all_zero_past_size(c)) {
                                    fail("a byte of a slot past size() is not zero", where);
                                }
                            }
                            if (E::alive != before) {
                                fail("an element outlived the vector", text(seq));
                            }
                            if (!threw) {
                                break;
                            }
                        }
                    }
                }
            }
        }
    }
}

// erase(c, value) when an element operation throws (its page: "the vector
// then keeps its size, every element valid"): every vector of 0 to 4
// elements, every element of it and two values from outside as the value,
// the comparison, the move assignment, the move construction and the swap
// armed at every point in turn, for a type with a swap of its own and for
// one that takes std::swap's path; the empty and the moved-from vector
TEST(InplaceVector, EraseWhenAnElementOperationThrows) {
    int runs = 0;
    int with_throw = 0;
    std::map<std::string, std::pair<int, std::string>> wrong;
    erase_at_every_throw<false>(runs, with_throw, wrong);
    erase_at_every_throw<true>(runs, with_throw, wrong);
    for (const auto& [what, w] : wrong) {
        ADD_FAILURE() << what << ": " << w.first << " runs; the first: " << w.second;
    }
    RecordProperty("runs", runs);
    RecordProperty("with_throw", with_throw);
    EXPECT_EQ(runs, 2704);         // read back from the RecordProperty of this code (--gtest_output)
    EXPECT_EQ(with_throw, 1424);
    // the empty and the moved-from vector: nothing to compare, nothing throws
    using V = inplace_vector<Eelem<true>, 4>;
    const int before = Eelem<true>::alive;
    {
        const Eelem<true> one(1);
        V empty;
        V from;
        from.emplace_back(1);
        V to = std::move(from);
        erase_countdown = {1, 1, 1, 1};
        EXPECT_EQ(erase(empty, one), 0u);
        EXPECT_EQ(erase(from, one), 0u);   // moved from: empty (Eelem is not trivially copyable)
        erase_countdown = {};
        EXPECT_TRUE(empty.empty());
        EXPECT_TRUE(from.empty());
        EXPECT_TRUE(all_zero_past_size(from));
        EXPECT_EQ(Eelem<true>::alive, before + 2);
    }
    // a swappable T takes the pass that compares where the value stands:
    // {1, 2, 1, 2} with its first element swaps each 2 in turn with the
    // value's slot, two swaps (std::remove would move the first 2 over the
    // value and leave {2, 1})
    {
        V c;
        for (int e : {1, 2, 1, 2}) {
            c.emplace_back(e);
        }
        const int swaps = Eelem<true>::swaps;
        EXPECT_EQ(erase(c, c[0]), 2u);
        ASSERT_EQ(c.size(), 2u);
        EXPECT_EQ(c[0].v, 2);
        EXPECT_EQ(c[1].v, 2);
        EXPECT_EQ(Eelem<true>::swaps, swaps + 2);
    }
    EXPECT_EQ(Eelem<true>::alive, before);
    EXPECT_EQ(Eelem<false>::alive, 0);
}

namespace {
    // Move assignable, not move constructible: not swappable (std::swap
    // needs the move construction), so erase(c, value) takes std::remove's
    // path, as std::erase on a std::vector does (DESIGN 1287)
    struct NoMoveConstruction {
        int v = 0;

        explicit NoMoveConstruction(int x)
        : v(x) {}

        NoMoveConstruction(NoMoveConstruction&&) = delete;
        NoMoveConstruction& operator=(NoMoveConstruction&&) = default;

        // written out: a defaulted == makes the type trivially equality
        // comparable, and libc++'s std::find then copies the value
        friend bool operator==(const NoMoveConstruction& a, const NoMoveConstruction& b) {
            return a.v == b.v;
        }
    };

    template<class T>
    concept erasable_by_value = requires(inplace_vector<T, 4>& c, const T& v) {
        { erase(c, v) } -> std::same_as<size_t>;
    };
}

// A T that is not swappable still compiles erase(c, value) and removes a
// value from outside the vector; the first form of DESIGN 1287 swapped for
// every T and refused it, whatever the value
TEST(InplaceVector, EraseOfATypeThatIsNotSwappable) {
    static_assert(!std::is_swappable_v<NoMoveConstruction>);
    static_assert(std::is_swappable_v<Eelem<true>> && std::is_swappable_v<Eelem<false>>);
    static_assert(erasable_by_value<NoMoveConstruction>);
    static_assert(erasable_by_value<Eelem<false>>);
    inplace_vector<NoMoveConstruction, 4> c;
    for (int e : {1, 2, 1, 3}) {
        c.emplace_back(e);
    }
    EXPECT_EQ(erase(c, NoMoveConstruction(1)), 2u);
    ASSERT_EQ(c.size(), 2u);
    EXPECT_EQ(c[0].v, 2);
    EXPECT_EQ(c[1].v, 3);
    EXPECT_EQ(erase(c, NoMoveConstruction(7)), 0u);
    EXPECT_EQ(c.size(), 2u);
}

// A sized range too long for the room left is refused before anything is
// made, whether its iterators are sized or not: with the first copy armed
// to throw, bad_alloc comes first, no copy is made and the vector is as it
// was, in every member that takes a range. assign_range, insert_range and
// the range constructor tested the iterators instead and copied first
// (DESIGN 1287); append_range asked the range
TEST(InplaceVector, ASizedRangeIsMeasuredBeforeAnythingIsMade) {
    throwing::Disarm disarm;
    std::list<Zelem> five;
    for (int x : range(1, 6)) {
        five.emplace_back(x);
    }
    const auto sized = std::ranges::subrange(five.begin(), five.end(), five.size());
    static_assert(std::ranges::sized_range<decltype(five)> && std::ranges::sized_range<decltype(sized)>);
    static_assert(!std::sized_sentinel_for<std::list<Zelem>::iterator, std::list<Zelem>::iterator>);
    const auto refused = [&](const char* what, auto member) {
        SCOPED_TRACE(what);
        ZV v = {10, 20};
        const int alive = Zelem::alive;
        throwing::countdown.copy = 1;
        EXPECT_THROW(member(v), std::bad_alloc);
        EXPECT_EQ(throwing::countdown.copy, 1);   // no copy made
        throwing::countdown = {};
        EXPECT_EQ(values(v), (Ints{10, 20}));
        EXPECT_EQ(Zelem::alive, alive);
    };
    refused("assign_range(list)", [&](ZV& v) { v.assign_range(five); });
    refused("assign_range(sized subrange)", [&](ZV& v) { v.assign_range(sized); });
    refused("insert_range(list)", [&](ZV& v) { v.insert_range(v.begin() + 1, five); });
    refused("insert_range(sized subrange)", [&](ZV& v) { v.insert_range(v.begin(), sized); });
    refused("append_range(list)", [&](ZV& v) { v.append_range(five); });
    refused("append_range(sized subrange)", [&](ZV& v) { v.append_range(sized); });
    refused("inplace_vector(from_range, list)", [&](ZV&) { ZV w(sgcl::from_range, five); });
    refused("inplace_vector(from_range, sized subrange)", [&](ZV&) { ZV w(sgcl::from_range, sized); });
    // iterators that measure their distance: the same, before anything is made
    const std::vector<Zelem> five_at_hand(five.begin(), five.end());
    static_assert(std::sized_sentinel_for<std::vector<Zelem>::const_iterator, std::vector<Zelem>::const_iterator>);
    refused("inplace_vector(first, last)", [&](ZV&) { ZV w(five_at_hand.begin(), five_at_hand.end()); });
    refused("insert(pos, first, last)", [&](ZV& v) { v.insert(v.begin() + 1, five_at_hand.begin(), five_at_hand.end()); });
    refused("assign(first, last)", [&](ZV& v) { v.assign(five_at_hand.begin(), five_at_hand.end()); });
    // the room exactly: taken
    std::list<Zelem> two;
    two.emplace_back(1);
    two.emplace_back(2);
    ZV v = {10, 20};
    v.insert_range(v.begin() + 1, two);
    EXPECT_EQ(values(v), (Ints{10, 1, 2, 20}));
    v.assign_range(two);
    EXPECT_EQ(values(v), (Ints{1, 2}));
}
