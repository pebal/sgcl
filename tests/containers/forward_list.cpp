//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/core/forward_list.h>
#include <tests/types.h>
#include <tests/containers/boundary.h>

#include <algorithm>
#include <atomic>
#include <forward_list>
#include <iterator>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

static_assert(std::forward_iterator<sgcl::forward_list<int>::iterator>);
static_assert(std::forward_iterator<sgcl::forward_list<int>::const_iterator>);
static_assert(std::ranges::forward_range<sgcl::forward_list<int>>);
static_assert(std::ranges::forward_range<const sgcl::forward_list<int>>);
static_assert(std::is_trivially_copyable_v<sgcl::forward_list<int>::iterator>);
static_assert(std::is_trivially_copyable_v<sgcl::forward_list<int>::const_iterator>);
static_assert(std::is_nothrow_default_constructible_v<sgcl::forward_list<int>::iterator>);
// Running out of memory ends the program: an insertion throws only what
// the element's construction throws (DESIGN 356)
static_assert(noexcept(std::declval<sgcl::forward_list<int>&>().push_front(1)));
static_assert(noexcept(std::declval<sgcl::forward_list<int>&>().insert_after(std::declval<sgcl::forward_list<int>&>().cbefore_begin(), 3, 1)));
static_assert(noexcept(std::declval<sgcl::forward_list<int>&>().erase_after(std::declval<sgcl::forward_list<int>&>().cbefore_begin())));
static_assert(noexcept(std::declval<sgcl::forward_list<int>&>().resize(4)));
static_assert(noexcept(std::declval<sgcl::forward_list<std::string>&>().push_front(std::string())));
static_assert(!noexcept(std::declval<sgcl::forward_list<std::string>&>().push_front(std::declval<const std::string&>())));
static_assert(sizeof(sgcl::forward_list<int>::iterator) == sizeof(void*));

namespace {
    struct MoveOnly {
        int value;

        MoveOnly() noexcept
        : value(0) {
        }

        explicit MoveOnly(int v) noexcept
        : value(v) {
        }

        MoveOnly(MoveOnly&& other) noexcept
        : value(other.value) {
            other.value = -1;
        }

        MoveOnly& operator=(MoveOnly&& other) noexcept {
            value = other.value;
            other.value = -1;
            return *this;
        }

        MoveOnly(const MoveOnly&) = delete;
        MoveOnly& operator=(const MoveOnly&) = delete;
    };

    struct Thrower {
        inline static int remaining = -1;
        inline static int live = 0;
        int value;

        explicit Thrower(int v)
        : value(v) {
            check();
            ++live;
        }

        Thrower(const Thrower& other)
        : value(other.value) {
            check();
            ++live;
        }

        Thrower& operator=(const Thrower&) = default;

        ~Thrower() {
            --live;
        }

        static void check() {
            if (remaining == 0) {
                remaining = -1;
                throw std::runtime_error("Thrower");
            }
            if (remaining > 0) {
                --remaining;
            }
        }
    };

    template<class L>
    std::vector<int> to_vector(const L& l) {
        return std::vector<int>(l.begin(), l.end());
    }

    template<class L>
    size_t length(const L& l) {
        return std::distance(l.begin(), l.end());
    }

    // Runs f in a frame of its own and returns its result. An iterator is a
    // raw node pointer: one left in a temporary of the test's frame roots
    // its node until the frame dies (README, "Stack roots"), so a step that
    // takes iterators before a live-object count runs here.
    template<class F>
    SGCL_NOINLINE decltype(auto) framed(F&& f) {
        return f();
    }

    // Elements with a key and an identity, for the stability checks.
    using Pair = std::pair<int, int>;

    bool by_key(const Pair& a, const Pair& b) {
        return a.first < b.first;
    }
}

TEST(ForwardList_Test, DefaultConstructorEmpty) {
    sgcl::forward_list<Int> lst;
    EXPECT_EQ(collector::get_live_object_count(), 0u);   // the sentinel is inside the list: no object
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_TRUE(lst.empty());
    EXPECT_EQ(lst.begin(), lst.end());
    EXPECT_EQ(lst.cbegin(), lst.cend());
    EXPECT_EQ(std::next(lst.before_begin()), lst.end());
    EXPECT_EQ(std::next(lst.cbefore_begin()), lst.cend());
    EXPECT_GT(lst.max_size(), 0u);
}

TEST(ForwardList_Test, ConstructorNDefault) {
    sgcl::forward_list<Int> lst(3);
    EXPECT_EQ(collector::get_live_object_count(), 3u);
    EXPECT_EQ(Int::counter, 3u);
    EXPECT_FALSE(lst.empty());
    std::vector<int> expected = {0, 0, 0};
    EXPECT_EQ(to_vector(lst), expected);
}

TEST(ForwardList_Test, ConstructorNValues) {
    sgcl::forward_list<Int> lst(4, 3);
    EXPECT_EQ(collector::get_live_object_count(), 4u);
    EXPECT_EQ(Int::counter, 4u);
    std::vector<int> expected = {3, 3, 3, 3};
    EXPECT_EQ(to_vector(lst), expected);
}

TEST(ForwardList_Test, InitializerList) {
    sgcl::forward_list<Int> lst({4, 5, 6});
    EXPECT_EQ(collector::get_live_object_count(), 3u);
    EXPECT_EQ(Int::counter, 3u);
    std::vector<int> expected = {4, 5, 6};
    EXPECT_EQ(to_vector(lst), expected);
}

TEST(ForwardList_Test, ConstructorRange) {
    std::vector<int> expected = {1, 2, 3};
    sgcl::forward_list<Int> lst(expected.begin(), expected.end());
    EXPECT_EQ(collector::get_live_object_count(), 3u);
    EXPECT_EQ(Int::counter, 3u);
    EXPECT_EQ(to_vector(lst), expected);
    std::istringstream in("7 8 9");
    auto first = std::istream_iterator<int>(in);
    auto last = std::istream_iterator<int>();
    sgcl::forward_list<Int> other(first, last);
    expected = {7, 8, 9};
    EXPECT_EQ(to_vector(other), expected);
    EXPECT_EQ(Int::counter, 6u);
}

TEST(ForwardList_Test, CopyConstructor) {
    sgcl::forward_list<Int> other({1, 2, 3});
    sgcl::forward_list<Int> lst(other);
    EXPECT_EQ(collector::get_live_object_count(), 6u);
    EXPECT_EQ(Int::counter, 6u);
    std::vector<int> expected = {1, 2, 3};
    EXPECT_EQ(to_vector(lst), expected);
    EXPECT_EQ(to_vector(other), expected);
}

TEST(ForwardList_Test, MoveConstructor) {
    sgcl::forward_list<Int> other({4, 5, 6});
    sgcl::forward_list<Int> lst(std::move(other));
    EXPECT_EQ(collector::get_live_object_count(), 3u);   // three nodes (the sentinels are inside the lists)
    EXPECT_EQ(Int::counter, 3u);
    EXPECT_TRUE(other.empty());
    EXPECT_EQ(other.begin(), other.end());
    std::vector<int> expected = {4, 5, 6};
    EXPECT_EQ(to_vector(lst), expected);
    other.push_front(1);   // a moved-from list is usable
    EXPECT_EQ(other.front(), 1);
}

TEST(ForwardList_Test, CopyAssignment) {
    // The lists are built, assigned and read in frames of their own: a
    // node pointer an inlined assignment or iteration spills into this
    // frame keeps that node alive at the count (seen in Release: 1 for 0,
    // a node of the dropped {2, 3} whose element was already destroyed);
    // a dead frame is zeroed before the count
    sgcl::forward_list<Int> other;
    sgcl::forward_list<Int> lst;
    off_frame([&] {
        other = sgcl::forward_list<Int>({1, 2, 3});
        lst = other;
    });
    EXPECT_EQ(collector::get_live_object_count(), 6u);
    EXPECT_EQ(Int::counter, 6u);
    off_frame([&] { EXPECT_EQ(to_vector(lst), (std::vector<int>{1, 2, 3})); });

    off_frame([&] {
        other = sgcl::forward_list<Int>({2, 3});
        lst = other;
    });
    EXPECT_EQ(collector::get_live_object_count(), 4u);
    EXPECT_EQ(Int::counter, 4u);
    off_frame([&] { EXPECT_EQ(to_vector(lst), (std::vector<int>{2, 3})); });

    off_frame([&] {
        other = sgcl::forward_list<Int>();
        lst = other;
    });
    EXPECT_EQ(collector::get_live_object_count(), 0u);
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_TRUE(lst.empty());

    lst = {1};
    lst = lst;
    EXPECT_EQ(lst.front(), 1);
}

TEST(ForwardList_Test, MoveAssignment) {
    sgcl::forward_list<Int> other({4, 5, 6});
    sgcl::forward_list<Int> lst{1};
    lst = std::move(other);
    EXPECT_EQ(collector::get_live_object_count(), 3u);
    EXPECT_EQ(Int::counter, 3u);
    EXPECT_TRUE(other.empty());
    std::vector<int> expected = {4, 5, 6};
    EXPECT_EQ(to_vector(lst), expected);
}

TEST(ForwardList_Test, ListAssignment) {
    sgcl::forward_list<Int> lst;
    lst = {7, 8, 9};
    EXPECT_EQ(collector::get_live_object_count(), 3u);
    EXPECT_EQ(Int::counter, 3u);
    std::vector<int> expected = {7, 8, 9};
    EXPECT_EQ(to_vector(lst), expected);
    lst = {8, 9};
    EXPECT_EQ(Int::counter, 2u);
    expected = {8, 9};
    EXPECT_EQ(to_vector(lst), expected);
    lst = std::initializer_list<Int>();
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_TRUE(lst.empty());
}

TEST(ForwardList_Test, Assign) {
    // built, assigned and read in frames of their own: a node pointer
    // spilled into this frame would keep a dropped node alive at a count
    // (CopyAssignment)
    sgcl::forward_list<Int> lst;
    off_frame([&] {
        lst = sgcl::forward_list<Int>({1, 2});
        lst.assign(4, 5);
    });
    EXPECT_EQ(collector::get_live_object_count(), 4u);
    EXPECT_EQ(Int::counter, 4u);
    off_frame([&] { EXPECT_EQ(to_vector(lst), (std::vector<int>{5, 5, 5, 5})); });
    off_frame([&] { lst.assign(2, 3); });
    EXPECT_EQ(collector::get_live_object_count(), 2u);
    EXPECT_EQ(Int::counter, 2u);
    off_frame([&] { EXPECT_EQ(to_vector(lst), (std::vector<int>{3, 3})); });

    off_frame([&] {
        std::vector<int> expected = {3, 4, 5};
        lst.assign(expected.begin(), expected.end());
        EXPECT_EQ(Int::counter, 3u);
        EXPECT_EQ(to_vector(lst), expected);
        std::istringstream in("1 2");
        lst.assign(std::istream_iterator<int>(in), std::istream_iterator<int>());
        expected = {1, 2};
        EXPECT_EQ(to_vector(lst), expected);

        lst.assign({6, 7, 8, 9});
        EXPECT_EQ(Int::counter, 4u);
        expected = {6, 7, 8, 9};
        EXPECT_EQ(to_vector(lst), expected);
        lst.assign(std::initializer_list<Int>());
    });
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_TRUE(lst.empty());
    EXPECT_EQ(collector::get_live_object_count(), 0u);
}

TEST(ForwardList_Test, FrontAndIterators) {
    sgcl::forward_list<int> lst({5, 6, 7});
    const auto& clst = lst;
    EXPECT_EQ(lst.front(), 5);
    EXPECT_EQ(clst.front(), 5);
    lst.front() = 4;
    EXPECT_EQ(*lst.begin(), 4);
    EXPECT_EQ(*clst.begin(), 4);
    EXPECT_EQ(*clst.cbegin(), 4);
    EXPECT_EQ(*std::next(lst.before_begin()), 4);
    EXPECT_EQ(*std::next(clst.before_begin()), 4);
    EXPECT_EQ(*std::next(clst.cbefore_begin()), 4);
    EXPECT_EQ(std::distance(lst.begin(), lst.end()), 3);
    EXPECT_EQ(std::distance(clst.cbegin(), clst.cend()), 3);
    auto it = lst.begin();
    sgcl::forward_list<int>::const_iterator cit = it;   // iterator converts to const_iterator
    EXPECT_EQ(cit, it);
    EXPECT_EQ(*it++, 4);
    EXPECT_EQ(*it, 6);
    EXPECT_EQ(*++it, 7);
    EXPECT_EQ(++it, lst.end());
    EXPECT_EQ(std::ranges::distance(lst), 3);
    EXPECT_EQ(std::ranges::find(lst, 6), std::next(lst.begin()));
}

TEST(ForwardList_Test, InsertAfter) {
    sgcl::forward_list<Int> lst({2, 5});
    auto it = lst.insert_after(lst.before_begin(), 1);
    EXPECT_EQ(*it, 1);
    Int three(3);
    it = lst.insert_after(std::next(lst.begin()), three);
    EXPECT_EQ(*it, 3);
    it = lst.insert_after(it, Int(4));
    EXPECT_EQ(*it, 4);
    it = lst.insert_after(std::next(it), 6);   // after the last one
    EXPECT_EQ(*it, 6);
    EXPECT_EQ(std::next(it), lst.end());
    EXPECT_EQ(collector::get_live_object_count(), 6u);
    EXPECT_EQ(Int::counter, 7u);
    std::vector<int> expected = {1, 2, 3, 4, 5, 6};
    EXPECT_EQ(to_vector(lst), expected);

    it = lst.insert_after(lst.begin(), 0, 9);
    EXPECT_EQ(it, lst.begin());
    it = lst.insert_after(lst.begin(), 2, 9);
    EXPECT_EQ(*it, 9);
    EXPECT_EQ(*std::next(lst.begin()), 9);
    expected = {1, 9, 9, 2, 3, 4, 5, 6};
    EXPECT_EQ(to_vector(lst), expected);
    EXPECT_EQ(Int::counter, 9u);   // the elements and `three`

    std::vector<int> range = {7, 8};
    it = lst.insert_after(lst.before_begin(), range.begin(), range.begin());
    EXPECT_EQ(it, lst.before_begin());
    it = lst.insert_after(lst.before_begin(), range.begin(), range.end());
    EXPECT_EQ(*it, 8);
    expected = {7, 8, 1, 9, 9, 2, 3, 4, 5, 6};
    EXPECT_EQ(to_vector(lst), expected);
    std::istringstream in("11 12");
    it = lst.insert_after(it, std::istream_iterator<int>(in), std::istream_iterator<int>());
    EXPECT_EQ(*it, 12);
    expected = {7, 8, 11, 12, 1, 9, 9, 2, 3, 4, 5, 6};
    EXPECT_EQ(to_vector(lst), expected);

    it = lst.insert_after(it, {13, 14});
    EXPECT_EQ(*it, 14);
    it = lst.insert_after(it, std::initializer_list<Int>());
    EXPECT_EQ(*it, 14);
    expected = {7, 8, 11, 12, 13, 14, 1, 9, 9, 2, 3, 4, 5, 6};
    EXPECT_EQ(to_vector(lst), expected);
    EXPECT_EQ(Int::counter, 15u);
    EXPECT_EQ(collector::get_live_object_count(), 14u);
}

TEST(ForwardList_Test, EmplaceAfter) {
    sgcl::forward_list<Int> lst({2, 4});
    auto it = lst.emplace_after(lst.before_begin(), 1);
    EXPECT_EQ(*it, 1);
    it = lst.emplace_after(std::next(it), 3);
    EXPECT_EQ(*it, 3);
    it = lst.emplace_after(std::next(it), 5);
    EXPECT_EQ(*it, 5);
    EXPECT_EQ(Int::counter, 5u);
    std::vector<int> expected = {1, 2, 3, 4, 5};
    EXPECT_EQ(to_vector(lst), expected);
}

TEST(ForwardList_Test, EraseAfter) {
    // Every check that dereferences an element leaves the element's address
    // in the frame it runs in (a spill of `*it`); the counts must not see
    // those, so the body runs in frames of their own and the counts in
    // this one.
    sgcl::forward_list<Int> lst;
    off_frame([&] {
        lst = sgcl::forward_list<Int>({1, 2, 3, 4, 5});
        auto it = lst.erase_after(lst.before_begin());
        EXPECT_EQ(*it, 2);
        EXPECT_EQ(Int::counter, 4u);
        it = lst.erase_after(lst.begin());
        EXPECT_EQ(*it, 4);
        EXPECT_EQ(Int::counter, 3u);
        it = lst.erase_after(std::next(lst.begin()));   // the last one
        EXPECT_EQ(it, lst.end());
        EXPECT_EQ(Int::counter, 2u);
        it = lst.erase_after(std::next(lst.begin()));   // nothing after the last one
        EXPECT_EQ(it, lst.end());
        std::vector<int> expected = {2, 4};
        EXPECT_EQ(to_vector(lst), expected);
    });
    EXPECT_EQ(collector::get_live_object_count(), 2u);
    off_frame([&] {
        lst = {1, 2, 3, 4, 5, 6, 7, 8};
        auto it = lst.erase_after(lst.before_begin(), std::next(lst.begin(), 2));
        EXPECT_EQ(*it, 3);
        EXPECT_EQ(Int::counter, 6u);
        it = lst.erase_after(lst.begin(), lst.begin());
        EXPECT_EQ(it, lst.begin());
        it = lst.erase_after(lst.begin(), std::next(lst.begin()));
        EXPECT_EQ(it, std::next(lst.begin()));
        EXPECT_EQ(Int::counter, 6u);
        it = lst.erase_after(lst.begin(), std::next(lst.begin(), 3));
        EXPECT_EQ(*it, 6);
        EXPECT_EQ(Int::counter, 4u);
        std::vector<int> expected = {3, 6, 7, 8};
        EXPECT_EQ(to_vector(lst), expected);
        it = lst.erase_after(std::next(lst.begin()), lst.end());
        EXPECT_EQ(it, lst.end());
        EXPECT_EQ(Int::counter, 2u);
        expected = {3, 6};
        EXPECT_EQ(to_vector(lst), expected);
        it = lst.erase_after(lst.before_begin(), lst.end());
        EXPECT_EQ(it, lst.end());
        EXPECT_EQ(Int::counter, 0u);
    });
    EXPECT_EQ(collector::get_live_object_count(), 0u);
}

TEST(ForwardList_Test, PushEmplacePopFront) {
    // a reference to an element (or a node pointer an inlined push or pop
    // spills) left in the frame would keep its node, and through the
    // node's link the rest of the list, alive after a pop
    sgcl::forward_list<Int> lst;
    off_frame([&] {
        lst = sgcl::forward_list<Int>{3};
        lst.push_front(2);
        Int one(1);
        lst.push_front(one);
        auto& v = lst.emplace_front(0);
        EXPECT_EQ(v, 0);
        EXPECT_EQ(&v, &lst.front());
    });
    EXPECT_EQ(Int::counter, 4u);
    EXPECT_EQ(collector::get_live_object_count(), 4u);
    off_frame([&] {
        EXPECT_EQ(to_vector(lst), (std::vector<int>{0, 1, 2, 3}));
        lst.pop_front();
    });
    EXPECT_EQ(Int::counter, 3u);
    off_frame([&] {
        EXPECT_EQ(lst.front(), 1);
        lst.pop_front();
        lst.pop_front();
        lst.pop_front();
    });
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_TRUE(lst.empty());
    EXPECT_EQ(collector::get_live_object_count(), 0u);
}

TEST(ForwardList_Test, Resize) {
    // built, resized and read in a frame of its own: the count at the end
    // must not see a node pointer spilled into this frame (CopyAssignment)
    sgcl::forward_list<Int> lst;
    off_frame([&] {
        lst = sgcl::forward_list<Int>({1, 2, 3});
        lst.resize(5);
        EXPECT_EQ(Int::counter, 5u);
        std::vector<int> expected = {1, 2, 3, 0, 0};
        EXPECT_EQ(to_vector(lst), expected);
        lst.resize(2);
        EXPECT_EQ(Int::counter, 2u);
        expected = {1, 2};
        EXPECT_EQ(to_vector(lst), expected);
        lst.resize(4, 8);
        EXPECT_EQ(Int::counter, 4u);
        expected = {1, 2, 8, 8};
        EXPECT_EQ(to_vector(lst), expected);
        lst.resize(4, 9);
        EXPECT_EQ(to_vector(lst), expected);
        lst.resize(0);
    });
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_TRUE(lst.empty());
    EXPECT_EQ(collector::get_live_object_count(), 0u);
    sgcl::forward_list<MoveOnly> movers;
    movers.resize(3);   // resize(n) needs no copy
    EXPECT_EQ(length(movers), 3u);
}

TEST(ForwardList_Test, Swap) {
    sgcl::forward_list<Int> lst1({1, 2});
    sgcl::forward_list<Int> lst2({4, 5, 6, 7});
    lst1.swap(lst2);
    EXPECT_EQ(collector::get_live_object_count(), 6u);
    EXPECT_EQ(Int::counter, 6u);
    std::vector<int> expected = {4, 5, 6, 7};
    EXPECT_EQ(to_vector(lst1), expected);
    expected = {1, 2};
    EXPECT_EQ(to_vector(lst2), expected);
    swap(lst1, lst2);
    EXPECT_EQ(to_vector(lst1), expected);
    sgcl::forward_list<Int> empty;
    lst1.swap(empty);
    EXPECT_TRUE(lst1.empty());
    EXPECT_EQ(to_vector(empty), expected);
}

TEST(ForwardList_Test, Clear) {
    // built and cleared in a frame of its own (CopyAssignment)
    sgcl::forward_list<Int> lst;
    off_frame([&] {
        lst = sgcl::forward_list<Int>({5, 6, 7});
        lst.clear();
    });
    EXPECT_EQ(collector::get_live_object_count(), 0u);
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_TRUE(lst.empty());
    EXPECT_EQ(lst.begin(), lst.end());
    lst.push_front(1);
    EXPECT_EQ(lst.front(), 1);
}

TEST(ForwardList_Test, Merge) {
    sgcl::forward_list<Int> lst({1, 3, 5, 7});
    sgcl::forward_list<Int> other({2, 3, 6, 8, 9});
    lst.merge(other);
    EXPECT_TRUE(other.empty());
    EXPECT_EQ(Int::counter, 9u);
    EXPECT_EQ(collector::get_live_object_count(), 9u);
    std::vector<int> expected = {1, 2, 3, 3, 5, 6, 7, 8, 9};
    EXPECT_EQ(to_vector(lst), expected);

    lst.merge(sgcl::forward_list<Int>({0, 10}));
    expected = {0, 1, 2, 3, 3, 5, 6, 7, 8, 9, 10};
    EXPECT_EQ(to_vector(lst), expected);

    lst.merge(other);   // an empty one
    EXPECT_EQ(to_vector(lst), expected);
    lst.merge(lst);     // itself
    EXPECT_EQ(to_vector(lst), expected);
    other.merge(lst);   // into an empty one
    EXPECT_TRUE(lst.empty());
    EXPECT_EQ(to_vector(other), expected);

    sgcl::forward_list<Int> desc1({9, 5, 1});
    sgcl::forward_list<Int> desc2({8, 2});
    desc1.merge(desc2, std::greater<int>());
    EXPECT_TRUE(desc2.empty());
    expected = {9, 8, 5, 2, 1};
    EXPECT_EQ(to_vector(desc1), expected);
    desc1.merge(sgcl::forward_list<Int>({7, 0}), std::greater<int>());
    expected = {9, 8, 7, 5, 2, 1, 0};
    EXPECT_EQ(to_vector(desc1), expected);
    EXPECT_EQ(Int::counter, 18u);

    // stable: on equal keys the elements of *this come first
    sgcl::forward_list<Pair> p1({{1, 1}, {2, 1}, {3, 1}});
    sgcl::forward_list<Pair> p2({{1, 2}, {3, 2}, {3, 3}});
    p1.merge(p2, by_key);
    std::vector<Pair> pairs(p1.begin(), p1.end());
    std::vector<Pair> expected_pairs = {{1, 1}, {1, 2}, {2, 1}, {3, 1}, {3, 2}, {3, 3}};
    EXPECT_EQ(pairs, expected_pairs);
}

TEST(ForwardList_Test, SpliceAfterOtherList) {
    // counted relative to the start: a word of an earlier test's frame may
    // survive under the listener's own frame and keep a node or two around
    const auto before = collector::get_live_object_count();
    sgcl::forward_list<Int> lst({1, 2, 3});
    sgcl::forward_list<Int> other({4, 5});
    lst.splice_after(lst.begin(), other);
    EXPECT_TRUE(other.empty());
    EXPECT_EQ(Int::counter, 5u);
    EXPECT_EQ(collector::get_live_object_count(), before + 5u);
    std::vector<int> expected = {1, 4, 5, 2, 3};
    EXPECT_EQ(to_vector(lst), expected);
    lst.splice_after(lst.before_begin(), sgcl::forward_list<Int>{0});
    expected = {0, 1, 4, 5, 2, 3};
    EXPECT_EQ(to_vector(lst), expected);
    lst.splice_after(std::next(lst.begin(), 5), sgcl::forward_list<Int>({6, 7}));   // after the last
    expected = {0, 1, 4, 5, 2, 3, 6, 7};
    EXPECT_EQ(to_vector(lst), expected);
    lst.splice_after(lst.begin(), other);   // nothing to move
    EXPECT_EQ(to_vector(lst), expected);
    EXPECT_EQ(Int::counter, 8u);

    // one element
    other = {10, 11, 12};
    lst.splice_after(lst.begin(), other, other.begin());   // 11
    expected = {0, 11, 1, 4, 5, 2, 3, 6, 7};
    EXPECT_EQ(to_vector(lst), expected);
    std::vector<int> expected_other = {10, 12};
    EXPECT_EQ(to_vector(other), expected_other);
    lst.splice_after(lst.before_begin(), other, other.before_begin());   // 10
    expected = {10, 0, 11, 1, 4, 5, 2, 3, 6, 7};
    EXPECT_EQ(to_vector(lst), expected);
    expected_other = {12};
    EXPECT_EQ(to_vector(other), expected_other);
    lst.splice_after(lst.begin(), other, other.begin());   // nothing after 12
    EXPECT_EQ(to_vector(lst), expected);
    lst.splice_after(lst.begin(), std::move(other), other.before_begin());   // 12
    expected = {10, 12, 0, 11, 1, 4, 5, 2, 3, 6, 7};
    EXPECT_EQ(to_vector(lst), expected);
    EXPECT_TRUE(other.empty());
    EXPECT_EQ(Int::counter, 11u);

    // a range
    other = {20, 21, 22, 23, 24};
    lst.splice_after(lst.begin(), other, other.begin(), std::next(other.begin(), 3));   // 21, 22
    expected = {10, 21, 22, 12, 0, 11, 1, 4, 5, 2, 3, 6, 7};
    EXPECT_EQ(to_vector(lst), expected);
    expected_other = {20, 23, 24};
    EXPECT_EQ(to_vector(other), expected_other);
    lst.splice_after(lst.begin(), other, other.begin(), std::next(other.begin()));   // empty range
    EXPECT_EQ(to_vector(lst), expected);
    lst.splice_after(std::next(lst.begin(), 12), std::move(other), other.before_begin(), other.end());   // all, after the last
    expected = {10, 21, 22, 12, 0, 11, 1, 4, 5, 2, 3, 6, 7, 20, 23, 24};
    EXPECT_EQ(to_vector(lst), expected);
    EXPECT_TRUE(other.empty());
    EXPECT_EQ(Int::counter, 16u);
    EXPECT_EQ(collector::get_live_object_count(), 16u);
}

TEST(ForwardList_Test, SpliceAfterSameList) {
    sgcl::forward_list<Int> lst({1, 2, 3, 4, 5, 6});
    lst.splice_after(lst.before_begin(), lst, std::next(lst.begin(), 2));   // 4 to the front
    std::vector<int> expected = {4, 1, 2, 3, 5, 6};
    EXPECT_EQ(to_vector(lst), expected);
    lst.splice_after(std::next(lst.begin(), 5), lst, lst.before_begin());   // 4 to the back
    expected = {1, 2, 3, 5, 6, 4};
    EXPECT_EQ(to_vector(lst), expected);
    lst.splice_after(lst.begin(), lst, lst.begin());   // pos == it: nothing
    EXPECT_EQ(to_vector(lst), expected);
    lst.splice_after(std::next(lst.begin()), lst, lst.begin());   // pos == the element after it: nothing
    EXPECT_EQ(to_vector(lst), expected);
    lst.splice_after(lst.before_begin(), lst, std::next(lst.begin(), 2), lst.end());   // 5, 6, 4 to the front
    expected = {5, 6, 4, 1, 2, 3};
    EXPECT_EQ(to_vector(lst), expected);
    lst.splice_after(std::next(lst.begin(), 5), lst, lst.before_begin(), std::next(lst.begin(), 2));   // 5, 6 to the back
    expected = {4, 1, 2, 3, 5, 6};
    EXPECT_EQ(to_vector(lst), expected);
    EXPECT_EQ(Int::counter, 6u);
    EXPECT_EQ(collector::get_live_object_count(), 6u);
}

TEST(ForwardList_Test, RemoveAndUnique) {
    // the removals run in frames of their own, the counts in this one
    // (CopyAssignment)
    sgcl::forward_list<Int> lst;
    off_frame([&] {
        lst = sgcl::forward_list<Int>({1, 2, 3, 2, 4, 2, 5});
        EXPECT_EQ(lst.remove_if([](const Int& v) { return v == 2; }), 3u);
        EXPECT_EQ(Int::counter, 4u);
        std::vector<int> expected = {1, 3, 4, 5};
        EXPECT_EQ(to_vector(lst), expected);
        EXPECT_EQ(lst.remove_if([](const Int& v) { return v > 3; }), 2u);
        EXPECT_EQ(Int::counter, 2u);
        expected = {1, 3};
        EXPECT_EQ(to_vector(lst), expected);
        EXPECT_EQ(lst.unique([](const Int& a, const Int& b) { return int(b) - int(a) == 2; }), 1u);
        EXPECT_EQ(Int::counter, 1u);
        EXPECT_EQ(erase(lst, 1), 1u);
        EXPECT_TRUE(lst.empty());
        EXPECT_EQ(lst.remove_if([](const Int&) { return true; }), 0u);
    });
    EXPECT_EQ(collector::get_live_object_count(), 0u);
    sgcl::forward_list<int> ints;
    off_frame([&] {
        lst = {1, 2, 3};
        EXPECT_EQ(erase_if(lst, [](const Int& v) { return v != 2; }), 2u);
        EXPECT_EQ(lst.front(), 2);
        EXPECT_EQ(Int::counter, 1u);

        ints = sgcl::forward_list<int>({1, 2, 3, 2, 4, 2, 5});
        EXPECT_EQ(ints.remove(2), 3u);
        std::vector<int> expected = {1, 3, 4, 5};
        EXPECT_EQ(to_vector(ints), expected);
        EXPECT_EQ(ints.remove(9), 0u);
        EXPECT_EQ(erase(ints, 4), 1u);
        expected = {1, 3, 5};
        EXPECT_EQ(to_vector(ints), expected);
        ints = {1, 1, 2, 2, 2, 3, 1, 1};
        EXPECT_EQ(ints.unique(), 4u);
        expected = {1, 2, 3, 1};
        EXPECT_EQ(to_vector(ints), expected);
        EXPECT_EQ(ints.unique(), 0u);
        EXPECT_EQ(ints.unique([](int a, int b) { return b - a == 1; }), 1u);   // 2 goes, then 1 and 3 are not consecutive
        expected = {1, 3, 1};
        EXPECT_EQ(to_vector(ints), expected);
        sgcl::forward_list<int> empty;
        EXPECT_EQ(empty.unique(), 0u);
        EXPECT_EQ(empty.remove(1), 0u);
    });
    EXPECT_EQ(collector::get_live_object_count(), 4u);
}

// The value may be an element of the list: it is read for every comparison
// and removed last. The destructor marks the element dead, so that a
// comparison against a destroyed one shows.
namespace {
    struct Marked {
        std::atomic<int> v;
        Marked(int x) noexcept : v(x) {}
        Marked(const Marked& o) noexcept : v(o.v.load()) {}
        Marked& operator=(const Marked& o) noexcept { v.store(o.v.load()); return *this; }
        ~Marked() { v.store(-1); }
        bool operator==(const Marked& o) const noexcept { return v.load() == o.v.load(); }
    };
}

TEST(ForwardList_Test, RemoveOwnElement) {
    sgcl::forward_list<Marked> lst({1, 2, 1, 1});
    EXPECT_EQ(lst.remove(lst.front()), 3u);
    ASSERT_FALSE(lst.empty());
    EXPECT_EQ(lst.front().v.load(), 2);
    EXPECT_EQ(std::next(lst.begin()), lst.end());
    sgcl::forward_list<Marked> tail({3, 1, 1, 2, 1});
    EXPECT_EQ(tail.remove(*std::next(tail.begin(), 2)), 3u);   // an element whose predecessor goes first
    std::vector<int> left;
    for (const Marked& m : tail) {
        left.push_back(m.v.load());
    }
    EXPECT_EQ(left, (std::vector<int>{3, 2}));
}

TEST(ForwardList_Test, Reverse) {
    sgcl::forward_list<Int> lst;
    lst.reverse();
    EXPECT_TRUE(lst.empty());
    lst = {1};
    lst.reverse();
    std::vector<int> expected = {1};
    EXPECT_EQ(to_vector(lst), expected);
    lst = {1, 2, 3, 4, 5};
    lst.reverse();
    expected = {5, 4, 3, 2, 1};
    EXPECT_EQ(to_vector(lst), expected);
    EXPECT_EQ(Int::counter, 5u);
    EXPECT_EQ(collector::get_live_object_count(), 5u);
}

TEST(ForwardList_Test, Sort) {
    sgcl::forward_list<Int> lst;
    lst.sort();
    EXPECT_TRUE(lst.empty());
    lst = {1};
    lst.sort();
    EXPECT_EQ(lst.front(), 1);
    lst = {5, 1, 4, 1, 3, 2};
    lst.sort();
    std::vector<int> expected = {1, 1, 2, 3, 4, 5};
    EXPECT_EQ(to_vector(lst), expected);
    lst.sort(std::greater<int>());
    expected = {5, 4, 3, 2, 1, 1};
    EXPECT_EQ(to_vector(lst), expected);
    EXPECT_EQ(Int::counter, 6u);
    EXPECT_EQ(collector::get_live_object_count(), 6u);

    std::mt19937 rng(3);
    sgcl::forward_list<int> big;
    std::vector<int> oracle;
    for (int i = 0; i < 5000; ++i) {
        int v = int(rng() % 1000);
        big.push_front(v);
        oracle.push_back(v);
    }
    big.sort();
    std::sort(oracle.begin(), oracle.end());
    EXPECT_EQ(to_vector(big), oracle);
    EXPECT_TRUE(std::is_sorted(big.begin(), big.end()));
    big.sort([](int a, int b) { return a > b; });
    std::sort(oracle.begin(), oracle.end(), std::greater<>());
    EXPECT_EQ(to_vector(big), oracle);

    // stable: equal keys keep their order
    sgcl::forward_list<Pair> pairs;
    std::vector<Pair> pair_oracle;
    for (int i = 0; i < 1000; ++i) {
        Pair p(int(rng() % 10), i);
        pairs.push_front(p);
        pair_oracle.insert(pair_oracle.begin(), p);
    }
    pairs.sort(by_key);
    std::stable_sort(pair_oracle.begin(), pair_oracle.end(), by_key);
    EXPECT_EQ(std::vector<Pair>(pairs.begin(), pairs.end()), pair_oracle);
}

// A comparison that throws: the list keeps all its elements (order
// unspecified) and remains usable.
TEST(ForwardList_Test, ThrowingComparator) {
    std::mt19937 rng(5);
    sgcl::forward_list<Int> lst;
    std::vector<int> oracle;
    for (int i = 0; i < 200; ++i) {
        int v = int(rng() % 100);
        lst.push_front(v);
        oracle.push_back(v);
    }
    std::sort(oracle.begin(), oracle.end());
    for (int fail_at : {1, 2, 7, 100, 700}) {
        int calls = 0;
        auto comp = [&](const Int& a, const Int& b) {
            if (++calls == fail_at) {
                throw std::runtime_error("comp");
            }
            return int(a) < int(b);
        };
        EXPECT_THROW(lst.sort(comp), std::runtime_error) << fail_at;
        auto after = to_vector(lst);
        std::sort(after.begin(), after.end());
        EXPECT_EQ(after, oracle) << fail_at;
        EXPECT_EQ(Int::counter, 200u);
        EXPECT_EQ(collector::get_live_object_count(), 200u);
    }
    lst.sort();
    EXPECT_EQ(to_vector(lst), oracle);

    sgcl::forward_list<Int> other({0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
    int calls = 0;
    auto comp = [&](const Int& a, const Int& b) {
        if (++calls == 6) {
            throw std::runtime_error("comp");
        }
        return int(a) < int(b);
    };
    EXPECT_THROW(lst.merge(other, comp), std::runtime_error);
    auto after = to_vector(lst);
    auto rest = to_vector(other);
    EXPECT_EQ(after.size() + rest.size(), 210u);
    EXPECT_EQ(Int::counter, 210u);
    EXPECT_EQ(collector::get_live_object_count(), 210u);
    after.insert(after.end(), rest.begin(), rest.end());
    std::sort(after.begin(), after.end());
    oracle.insert(oracle.end(), {0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
    std::sort(oracle.begin(), oracle.end());
    EXPECT_EQ(after, oracle);
    lst.sort();
    other.sort();
    lst.merge(other);
    EXPECT_EQ(to_vector(lst), oracle);
}

TEST(ForwardList_Test, Comparisons) {
    sgcl::forward_list<int> a({1, 2, 3});
    sgcl::forward_list<int> b({1, 2, 3});
    sgcl::forward_list<int> c({1, 2, 4});
    sgcl::forward_list<int> d({1, 2});
    sgcl::forward_list<int> e;
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a != b);
    EXPECT_TRUE(a != c);
    EXPECT_TRUE(a != d);
    EXPECT_TRUE(d != a);
    EXPECT_TRUE(a < c);
    EXPECT_TRUE(c > a);
    EXPECT_TRUE(a <= b);
    EXPECT_TRUE(a >= b);
    EXPECT_TRUE(d < a);
    EXPECT_TRUE(e < d);
    EXPECT_TRUE(e == sgcl::forward_list<int>());
    EXPECT_EQ(a <=> b, std::strong_ordering::equal);
    EXPECT_EQ(a <=> c, std::strong_ordering::less);
    EXPECT_EQ(a <=> d, std::strong_ordering::greater);
    sgcl::forward_list<std::string> s1({"a", "b"});
    sgcl::forward_list<std::string> s2({"a", "c"});
    EXPECT_TRUE(s1 < s2);
    sgcl::forward_list<double> f1({1.0});
    sgcl::forward_list<double> f2({1.5});
    EXPECT_EQ(f1 <=> f2, std::partial_ordering::less);
}

TEST(ForwardList_Test, MoveOnlyElements) {
    sgcl::forward_list<MoveOnly> lst;
    lst.push_front(MoveOnly(3));
    lst.emplace_front(2);
    lst.insert_after(lst.before_begin(), MoveOnly(1));
    lst.emplace_after(std::next(lst.begin(), 2), 4);
    std::vector<int> values;
    for (auto& m : lst) {
        values.push_back(m.value);
    }
    std::vector<int> expected = {1, 2, 3, 4};
    EXPECT_EQ(values, expected);
    lst.erase_after(lst.begin());
    lst.pop_front();
    lst.resize(4);
    lst.reverse();
    lst.sort([](const MoveOnly& a, const MoveOnly& b) { return a.value < b.value; });
    values.clear();
    for (auto& m : lst) {
        values.push_back(m.value);
    }
    expected = {0, 0, 3, 4};
    EXPECT_EQ(values, expected);
    sgcl::forward_list<MoveOnly> other(std::move(lst));
    EXPECT_TRUE(lst.empty());
    lst = std::move(other);
    EXPECT_EQ(length(lst), 4u);
    EXPECT_EQ(lst.remove_if([](const MoveOnly& m) { return m.value == 0; }), 2u);
    EXPECT_EQ(lst.front().value, 3);
}

TEST(ForwardList_Test, StringElements) {
    sgcl::forward_list<std::string> lst({"pear", "apple"});
    sgcl::forward_list<std::string> copy;
    off_frame([&] {
        lst.push_front("fig");
        lst.emplace_after(lst.begin(), 3, 'z');
        std::string s = "plum";
        lst.insert_after(std::next(lst.begin(), 3), s);
        std::vector<std::string> expected = {"fig", "zzz", "pear", "apple", "plum"};
        EXPECT_EQ(std::vector<std::string>(lst.begin(), lst.end()), expected);
        lst.sort();
        std::sort(expected.begin(), expected.end());
        EXPECT_EQ(std::vector<std::string>(lst.begin(), lst.end()), expected);
        EXPECT_EQ(lst.remove("zzz"), 1u);
        copy = lst;
        EXPECT_EQ(copy, lst);
        lst.clear();
    });
    EXPECT_EQ(length(copy), 4u);
    EXPECT_EQ(collector::get_live_object_count(), 4u);
}

TEST(ForwardList_Test, TrackedElements) {
    sgcl::forward_list<Foo> lst;
    off_frame([&] {
        lst.emplace_front(2);
        lst.push_front(Foo(1));
        lst.emplace_after(lst.begin(), 7);
    });
    collector::force_collect(true);
    EXPECT_EQ(collector::get_live_object_count(), 6u);   // three nodes, three Baz
    std::vector<int> values;
    off_frame([&] {
        for (auto& f : lst) {
            values.push_back(f.ptr->value);
        }
    });
    std::vector<int> expected = {1, 7, 2};
    EXPECT_EQ(values, expected);
    off_frame([&] {
        lst.erase_after(lst.begin());
    });
    EXPECT_EQ(collector::get_live_object_count(), 4u);
    off_frame([&] {
        lst.pop_front();
    });
    EXPECT_EQ(collector::get_live_object_count(), 2u);

    sgcl::forward_list<tracked_ptr<Baz>> ptrs;
    off_frame([&] {
        for (int i = 0; i < 1000; ++i) {
            ptrs.push_front(make_tracked<Baz>(i));
        }
    });
    collector::force_collect(true);
    off_frame([&] {
        int expected_value = 999;
        for (auto& p : ptrs) {
            ASSERT_EQ(p->value, expected_value--);
        }
    });
    off_frame([&] {
        ptrs.sort([](const tracked_ptr<Baz>& a, const tracked_ptr<Baz>& b) { return a->value < b->value; });
        EXPECT_EQ(ptrs.front()->value, 0);
        EXPECT_EQ(ptrs.remove_if([](const tracked_ptr<Baz>& p) { return p->value >= 500; }), 500u);
    });
    EXPECT_EQ(collector::get_live_object_count(), 2u + 500u + 500u);
    off_frame([&] {
        ptrs.clear();
        lst.clear();
    });
    EXPECT_EQ(collector::get_live_object_count(), 0u);
}

// Iterators are raw node pointers: they may sit in a std container or a
// lambda's capture, and stay valid while their element stays in the list.
TEST(ForwardList_Test, IteratorsInStdVector) {
    sgcl::forward_list<int> lst({1, 2, 3, 4, 5});
    std::vector<sgcl::forward_list<int>::iterator> its;
    its.push_back(lst.before_begin());
    for (auto it = lst.begin(); it != lst.end(); ++it) {
        its.push_back(it);
    }
    ASSERT_EQ(its.size(), 6u);
    for (size_t i = 1; i < its.size(); ++i) {
        EXPECT_EQ(*its[i], int(i));
    }
    lst.erase_after(its[3]);   // 4
    lst.erase_after(its[0]);   // 1
    EXPECT_EQ(to_vector(lst), (std::vector<int>{2, 3, 5}));
    EXPECT_EQ(std::next(its[3]), its[5]);
    EXPECT_EQ(std::next(its[0]), its[2]);
    auto value_of = [it = its[2]] { return *it; };   // captured by value
    EXPECT_EQ(value_of(), 2);
    std::vector<sgcl::forward_list<int>::const_iterator> cits(its.begin(), its.end());
    EXPECT_EQ(*cits[5], 5);
    lst.insert_after(cits[3], 4);
    EXPECT_EQ(to_vector(lst), (std::vector<int>{2, 3, 4, 5}));
}

// A raw iterator kept across a collection stays valid while its element
// stays in the list: the list roots the node. The nodes erased around it
// are collected: the vector's words are not roots.
TEST(ForwardList_Test, IteratorAcrossCollection) {
    sgcl::forward_list<Int> lst({1, 2, 3, 4});
    std::vector<sgcl::forward_list<Int>::iterator> kept;
    off_frame([&] {
        for (auto it = lst.begin(); it != lst.end(); ++it) {
            kept.push_back(it);
        }
    });
    auto it = kept[2];
    off_frame([&] {
        lst.pop_front();
        lst.erase_after(std::next(lst.begin()));   // 4
    });
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_EQ(*it, 3);
    EXPECT_EQ(*kept[1], 2);
    EXPECT_EQ(std::next(kept[1]), it);
    EXPECT_EQ(std::next(it), lst.end());
    EXPECT_EQ(Int::counter, 2u);
    EXPECT_EQ(collector::get_live_object_count(), 2u);   // two nodes
    lst.insert_after(it, 9);
    EXPECT_EQ(to_vector(lst), (std::vector<int>{2, 3, 9}));
    EXPECT_EQ(*std::next(it), 9);
}

TEST(ForwardList_Test, ListInsideManagedObject) {
    struct Holder {
        sgcl::forward_list<Int> values;
        sgcl::forward_list<tracked_ptr<Holder>> links;
    };
    off_frame([&] {
        tracked_ptr<Holder> a = make_tracked<Holder>();
        tracked_ptr<Holder> b = make_tracked<Holder>();
        a->values = {1, 2, 3};
        b->values.assign(500, 4);
        a->links.push_front(b);
        b->links.push_front(a);   // a cycle
        collector::force_collect(true);
        EXPECT_EQ(length(a->values), 3u);
        EXPECT_EQ(length(a->links.front()->values), 500u);
        EXPECT_EQ(Int::counter, 503u);
        // two holders, 3 + 1 + 500 + 1 nodes (the sentinels inside the holders)
        EXPECT_EQ(collector::get_live_object_count(), 2u + 505u);
    });
    EXPECT_EQ(collector::get_live_object_count(), 0u);
    EXPECT_EQ(Int::counter, 0u);
}

TEST(ForwardList_Test, ExceptionSafety) {
    sgcl::forward_list<Thrower> lst;
    for (int i = 4; i >= 0; --i) {
        lst.emplace_front(i);
    }
    EXPECT_EQ(Thrower::live, 5);
    auto values = [&] {
        std::vector<int> v;
        for (auto& t : lst) {
            v.push_back(t.value);
        }
        return v;
    };
    std::vector<int> expected = {0, 1, 2, 3, 4};

    Thrower::remaining = 0;
    EXPECT_THROW(lst.emplace_front(9), std::runtime_error);
    EXPECT_EQ(values(), expected);
    EXPECT_EQ(Thrower::live, 5);
    Thrower::remaining = 0;
    EXPECT_THROW(lst.emplace_after(std::next(lst.begin()), 9), std::runtime_error);
    EXPECT_EQ(values(), expected);
    Thrower value(7);
    Thrower::remaining = 2;
    EXPECT_THROW(lst.insert_after(lst.begin(), 4, value), std::runtime_error);
    EXPECT_EQ(values(), expected);
    EXPECT_EQ(Thrower::live, 6);
    std::vector<Thrower> range = {Thrower(8), Thrower(9), Thrower(10)};
    Thrower::remaining = 1;
    EXPECT_THROW(lst.insert_after(lst.before_begin(), range.begin(), range.end()), std::runtime_error);
    EXPECT_EQ(values(), expected);
    Thrower::remaining = 1;
    EXPECT_THROW(lst.resize(8, value), std::runtime_error);
    EXPECT_EQ(values(), expected);
    Thrower::remaining = 1;
    EXPECT_THROW(lst.assign(8, value), std::runtime_error);   // the first five are assigned, the sixth throws
    EXPECT_EQ(values().size(), 5u);
    EXPECT_EQ(Thrower::live, 9);
    EXPECT_EQ(collector::get_live_object_count(), 5u);   // nodes built for the failed insertions are garbage
    Thrower::remaining = 3;
    EXPECT_THROW(sgcl::forward_list<Thrower>(5, value), std::runtime_error);
    EXPECT_EQ(Thrower::live, 9);
    Thrower::remaining = 2;
    EXPECT_THROW({ sgcl::forward_list<Thrower> copy(lst); }, std::runtime_error);
    EXPECT_EQ(Thrower::live, 9);
    EXPECT_EQ(collector::get_live_object_count(), 5u);
    Thrower::remaining = -1;
    lst.clear();
    range.clear();
    EXPECT_EQ(Thrower::live, 1);
}

TEST(ForwardList_Test, StressAgainstStdForwardList) {
    std::mt19937 rng(11);
    sgcl::forward_list<Int> lst;
    std::forward_list<int> oracle;
    size_t size = 0;
    auto same = [&] {
        return length(lst) == size && Int::counter == size
            && std::equal(lst.begin(), lst.end(), oracle.begin(), oracle.end(), [](const Int& a, int b) { return a == b; });
    };
    off_frame([&] {
        for (int step = 0; step < 20000; ++step) {
            int op = rng() % 100;
            int value = int(rng() % 50);
            size_t pos = size ? rng() % size : 0;
            if (op < 25 || size == 0) {
                lst.push_front(value);
                oracle.push_front(value);
                ++size;
            } else if (op < 35) {
                lst.pop_front();
                oracle.pop_front();
                --size;
            } else if (op < 50) {
                auto it = lst.insert_after(std::next(lst.before_begin(), pos), value);
                auto oit = oracle.insert_after(std::next(oracle.before_begin(), pos), value);
                ASSERT_EQ(*it, *oit);
                ++size;
            } else if (op < 60) {
                if (pos + 1 < size) {
                    lst.erase_after(std::next(lst.begin(), pos));
                    oracle.erase_after(std::next(oracle.begin(), pos));
                    --size;
                }
            } else if (op < 65) {
                size_t count = std::min<size_t>(rng() % 4, size - pos);
                lst.erase_after(std::next(lst.before_begin(), pos), std::next(lst.before_begin(), pos + count + 1));
                oracle.erase_after(std::next(oracle.before_begin(), pos), std::next(oracle.before_begin(), pos + count + 1));
                size -= count;
            } else if (op < 70) {
                size -= lst.remove_if([value](const Int& v) { return v == value; });
                oracle.remove(value);
            } else if (op < 75) {
                lst.reverse();
                oracle.reverse();
            } else if (op < 80) {
                lst.sort();
                oracle.sort();
            } else if (op < 83) {
                size -= lst.unique([](const Int& a, const Int& b) { return int(a) == int(b); });
                oracle.unique();
            } else if (op < 90) {
                // a range spliced elsewhere within the same list
                size_t first = rng() % size;
                size_t last = first + rng() % std::min<size_t>(4, size - first);
                size_t target = rng() % size;
                if (target <= first || target > last) {
                    lst.splice_after(std::next(lst.before_begin(), target), lst, std::next(lst.before_begin(), first), std::next(lst.before_begin(), last + 1));
                    oracle.splice_after(std::next(oracle.before_begin(), target), oracle, std::next(oracle.before_begin(), first), std::next(oracle.before_begin(), last + 1));
                }
            } else if (op < 93) {
                collector::force_collect();
            } else {
                ASSERT_EQ(lst.front(), oracle.front());
                ASSERT_EQ(lst.empty(), oracle.empty());
            }
            if (step % 200 == 0) {
                ASSERT_TRUE(same()) << "step " << step << " size " << size << " length " << length(lst) << " counter " << Int::counter << " live " << collector::get_live_object_count();
            }
            if (size > 300) {   // keep the walks short
                lst.erase_after(std::next(lst.before_begin(), 100), lst.end());
                oracle.erase_after(std::next(oracle.before_begin(), 100), oracle.end());
                size = 100;
            }
        }
    });
    if (::testing::Test::HasFatalFailure()) {
        return;
    }
    ASSERT_TRUE(same());
    sgcl::forward_list<Int> copy(lst);
    ASSERT_TRUE(framed([&] { return std::equal(copy.begin(), copy.end(), lst.begin(), lst.end(), [](const Int& a, const Int& b) { return int(a) == int(b); }); }));
    lst.clear();
    EXPECT_EQ(Int::counter, size);
    copy.clear();
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_EQ(collector::get_live_object_count(), 0u);
}

// The sentinel is a link inside the list, not a node of its own: an
// empty list allocates nothing (a node each before), and the list works
// the same through it
TEST(ForwardList_Test, AnEmptyListAllocatesNothing) {
    EXPECT_EQ(managed_bytes_of(100000, [] {
        sgcl::forward_list<int> l;
        EXPECT_TRUE(l.empty());
    }), 0u);
    sgcl::forward_list<int> a, b;
    a.push_front(2);
    a.insert_after(a.before_begin(), 1);
    b.insert_after(b.cbefore_begin(), {5, 4, 3});
    b.splice_after(b.before_begin(), a);
    EXPECT_TRUE(a.empty());
    EXPECT_EQ(std::vector<int>(b.begin(), b.end()), (std::vector<int>{1, 2, 5, 4, 3}));
    b.sort();
    b.reverse();
    a = std::move(b);
    EXPECT_TRUE(b.empty());
    EXPECT_EQ(std::vector<int>(a.begin(), a.end()), (std::vector<int>{5, 4, 3, 2, 1}));
    sgcl::forward_list<int> c(std::move(a));
    c.swap(a);
    EXPECT_TRUE(c.empty());
    EXPECT_EQ(++a.cbefore_begin(), a.cbegin());
    a.erase_after(a.before_begin());
    a.pop_front();
    EXPECT_EQ(a.front(), 3);
    EXPECT_EQ(std::distance(a.begin(), a.end()), 3);
}

// The count constructors and the free erase and erase_if are as noexcept
// as what they do: the element's construction, its == with the value, the
// predicate's copy and call (they were potentially-throwing for every T).
// The edges: a count of zero, a copy that throws half-way (the elements
// made before it destroyed, nothing left alive), an empty list, a value
// that is no element's, a value that is the list's own element.
namespace {
    struct CopyMayThrowF {
        static inline int alive = 0;
        static inline int fail_at = 0;               // the copy that throws, counted down; 0: none
        int v = 0;

        CopyMayThrowF(int value = 0) noexcept : v(value) { ++alive; }
        CopyMayThrowF(const CopyMayThrowF& other) : v(other.v) {
            if (fail_at && --fail_at == 0) {
                throw std::runtime_error("copy");
            }
            ++alive;
        }
        ~CopyMayThrowF() { --alive; }
        CopyMayThrowF& operator=(const CopyMayThrowF&) = default;
        bool operator==(const CopyMayThrowF& other) const { return v == other.v; }   // may throw, as far as noexcept says
    };
}

TEST(ForwardList_Test, CountConstructorsAndFreeEraseNoexceptAndEdges) {
    using Ints = sgcl::forward_list<int>;
    using Values = sgcl::forward_list<CopyMayThrowF>;
    static_assert(std::is_nothrow_constructible_v<Ints, size_t>);
    static_assert(std::is_nothrow_constructible_v<Ints, size_t, const int&>);
    static_assert(std::is_nothrow_constructible_v<Values, size_t>);   // the default constructor cannot throw
    static_assert(!std::is_nothrow_constructible_v<Values, size_t, const CopyMayThrowF&>);
    Ints ints = {1, 2, 1, 3};
    Values values;
    auto odd = [](int x) noexcept { return x % 2 == 1; };
    auto odd_may_throw = [](int x) { return x % 2 == 1; };
    static_assert(noexcept(erase(ints, 1)));
    static_assert(noexcept(erase_if(ints, odd)));
    static_assert(!noexcept(erase_if(ints, odd_may_throw)));
    static_assert(!noexcept(erase(values, CopyMayThrowF(1))));   // its == is not noexcept

    EXPECT_TRUE(Ints(0).empty());
    EXPECT_TRUE(Ints(0, 7).empty());
    EXPECT_EQ(std::ranges::distance(Ints(3)), 3);

    CopyMayThrowF seed(5);
    for (int k : {1, 2, 3}) {
        CopyMayThrowF::fail_at = k;
        EXPECT_THROW(Values(3, seed), std::runtime_error);
        EXPECT_EQ(CopyMayThrowF::alive, 1);       // the seed alone: what was made is destroyed
    }
    CopyMayThrowF::fail_at = 0;
    {
        Values three(3, seed);
        EXPECT_EQ(CopyMayThrowF::alive, 4);
    }
    EXPECT_EQ(CopyMayThrowF::alive, 1);

    Ints none;
    EXPECT_EQ(erase(none, 1), 0u);
    EXPECT_EQ(erase_if(none, odd), 0u);
    EXPECT_EQ(erase(ints, 9), 0u);
    EXPECT_EQ(erase(ints, ints.front()), 2u);           // the list's own element as the value
    EXPECT_EQ(erase_if(ints, odd), 1u);
    EXPECT_EQ(std::ranges::distance(ints), 1);
    EXPECT_EQ(ints.front(), 2);
}

// Boundaries (DESIGN 408)

// A count no memory holds: no length_error (max_size() is a bound, as
// std's), the nodes are made until the heap refuses one
TEST(ForwardList_Test, ACountNoMemoryHoldsEnds) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // a forked child may not allocate managed memory (os.h)
    auto resize = [] {
        collector::set_memory_limit(collector::get_committed_memory() + (size_t(64) << 20));   // refused at 64 MB more
        sgcl::forward_list<int> l;
        l.resize(SIZE_MAX, 1);
    };
    EXPECT_DEATH(resize(), "sgcl: out of managed memory");
    EXPECT_EQ(sgcl::forward_list<char>().max_size(), size_t(PTRDIFF_MAX));
}

namespace {
    // Every member on an empty list (default, moved from, of no element)
    template<class T>
    void expect_forward_list_works_empty(sgcl::forward_list<T>& l, const T& value) {
        EXPECT_TRUE(l.empty());
        EXPECT_EQ(l.begin(), l.end());
        EXPECT_EQ(std::next(l.before_begin()), l.end());
        EXPECT_EQ(l.erase_after(l.before_begin()), l.end());
        EXPECT_EQ(l.erase_after(l.before_begin(), l.end()), l.end());
        EXPECT_EQ(l.remove(value), 0u);
        EXPECT_EQ(l.remove_if([](const T&) { return true; }), 0u);
        EXPECT_EQ(l.unique(), 0u);
        EXPECT_EQ(sgcl::erase(l, value), 0u);
        l.sort();
        l.reverse();
        l.resize(0);
        l.assign(0, value);
        EXPECT_TRUE(l == sgcl::forward_list<T>());
        EXPECT_FALSE(l < sgcl::forward_list<T>());
        sgcl::forward_list<T> copy(l);
        EXPECT_TRUE(copy.empty());
        sgcl::forward_list<T> other = {value};
        l.merge(other);
        EXPECT_FALSE(l.empty());
        other.splice_after(other.before_begin(), l);
        EXPECT_TRUE(l.empty());
        l.splice_after(l.before_begin(), other, other.before_begin());
        EXPECT_FALSE(l.empty());
        l.swap(other);
        EXPECT_TRUE(l.empty());
        l.clear();
        l.push_front(value);
        l.pop_front();
        EXPECT_TRUE(l.empty());
    }
}

TEST(ForwardList_Test, MovedFromAndDefaultWorkAsEmpty) {
    sgcl::forward_list<std::string> l = {"a", "b"};
    sgcl::forward_list<std::string> to(std::move(l));
    EXPECT_FALSE(to.empty());
    expect_forward_list_works_empty(l, std::string("x"));
    sgcl::forward_list<std::string> assigned = {"c"};
    assigned = std::move(to);
    EXPECT_EQ(std::distance(assigned.begin(), assigned.end()), 2);
    expect_forward_list_works_empty(to, std::string("y"));
    sgcl::forward_list<int> none(0);
    expect_forward_list_works_empty(none, 1);
    sgcl::forward_list<int> none_of(0, 3);
    expect_forward_list_works_empty(none_of, 1);
}

// The list on both sides: a copy and a move assignment to itself, swap,
// merge and splice of itself keep its nodes; a splice of its own element
// after itself or after the one before it changes nothing
TEST(ForwardList_Test, AListOnBothSidesKeepsItself) {
    sgcl::forward_list<std::string> l = {"one", "two", "three"};
    const auto before = l;
    auto first = l.begin();
    auto& self = l;
    l = self;
    l = std::move(self);
    l.swap(self);
    swap(l, self);
    l.merge(self);
    l.merge(std::move(self), std::greater<>());
    l.splice_after(l.before_begin(), self);
    EXPECT_EQ(l, before);
    EXPECT_EQ(l.begin(), first);
    l.splice_after(first, self, l.before_begin());   // "one" after itself
    l.splice_after(l.before_begin(), self, l.before_begin());   // after the one before it
    EXPECT_EQ(l, before);
    l.splice_after(l.before_begin(), self, first);   // "two" to the front
    EXPECT_EQ(l, (sgcl::forward_list<std::string>{"two", "one", "three"}));
    l.splice_after(l.before_begin(), self, l.before_begin(), l.begin());   // an empty range
    EXPECT_EQ(l.front(), "two");
}

// erase(l, value) with an element of l as the value: it went through
// remove_if, which destroyed that element and compared the rest with it;
// it now goes through remove, which erases that element last
TEST(ForwardList_Test, EraseOfAValueThatIsAnElement) {
    using boundary::Poisoned;
    sgcl::forward_list<Poisoned> l = {1, 2, 1, 3, 1};
    EXPECT_EQ(sgcl::erase(l, l.front()), 3u);
    EXPECT_EQ(l, (sgcl::forward_list<Poisoned>{2, 3}));
    sgcl::forward_list<Poisoned> m = {4, 4};
    EXPECT_EQ(std::erase(m, *std::next(m.begin())), 2u);
    EXPECT_TRUE(m.empty());
}

// The list's own element as the argument: assign and resize of copies of
// an element, shrinking past it and growing; insertions of an element
// after itself
TEST(ForwardList_Test, ItsOwnElementAsTheArgument) {
    using boundary::Poisoned;
    sgcl::forward_list<Poisoned> l = {1, 2, 3, 4};
    l.assign(2, *std::next(l.begin(), 3));
    EXPECT_EQ(l, (sgcl::forward_list<Poisoned>{4, 4}));
    l.assign(4, *std::next(l.begin()));
    EXPECT_EQ(l, (sgcl::forward_list<Poisoned>{4, 4, 4, 4}));
    l.front() = 1;
    l.resize(6, l.front());
    EXPECT_EQ(*std::next(l.begin(), 5), Poisoned(1));
    l.resize(1, *std::next(l.begin(), 5));
    EXPECT_EQ(l, (sgcl::forward_list<Poisoned>{1}));
    l.insert_after(l.begin(), l.front());
    l.emplace_after(l.begin(), l.front());
    l.insert_after(l.before_begin(), 2, l.front());
    EXPECT_EQ(l, (sgcl::forward_list<Poisoned>{1, 1, 1, 1, 1}));
    EXPECT_EQ(l.unique(), 4u);
    EXPECT_EQ(l.remove(l.front()), 1u);
    EXPECT_TRUE(l.empty());
}

// One element and empty ranges: an empty range erased after any node, an
// insertion of nothing returning its position, erase_after the last node
TEST(ForwardList_Test, OneElementAndEmptyRanges) {
    sgcl::forward_list<int> l = {5};
    EXPECT_EQ(l.erase_after(l.begin()), l.end());   // nothing after the last
    EXPECT_EQ(l.erase_after(l.before_begin(), l.begin()), l.begin());
    EXPECT_EQ(l.erase_after(l.begin(), l.end()), l.end());
    std::vector<int> none;
    EXPECT_EQ(l.insert_after(l.begin(), none.begin(), none.end()), l.begin());
    EXPECT_EQ(l.insert_after(l.before_begin(), 0, 1), l.before_begin());
    l.sort();
    l.reverse();
    EXPECT_EQ(l.unique(), 0u);
    EXPECT_EQ(l.front(), 5);
    EXPECT_EQ(std::next(l.begin()), l.end());
    l.pop_front();
    EXPECT_TRUE(l.empty());
}

// The iterators as the page states them: insertions keep all, erasures
// keep the others, merge and splice take an iterator along with its node,
// before_begin() is the list object's own and end() is null
TEST(ForwardList_Test, IteratorsAsThePageStatesThem) {
    sgcl::forward_list<int> l = {1, 2, 3};
    auto two = std::next(l.begin());
    auto bb = l.before_begin();
    l.push_front(0);
    l.insert_after(two, 9);
    l.erase_after(l.begin());   // the 1
    EXPECT_EQ(*two, 2);
    EXPECT_EQ(bb, l.before_begin());
    sgcl::forward_list<int> a = {1, 3};
    sgcl::forward_list<int> b = {2, 4};
    auto b_two = b.begin();
    a.merge(b);
    EXPECT_EQ(std::next(a.begin()), b_two);
    sgcl::forward_list<int> moved(std::move(a));
    EXPECT_EQ(std::next(moved.begin()), b_two);
    EXPECT_NE(moved.before_begin(), a.before_begin());   // each object's own sentinel
    EXPECT_EQ(a.begin(), a.end());
    EXPECT_EQ(moved.end(), sgcl::forward_list<int>::iterator());
}
