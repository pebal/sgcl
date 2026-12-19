//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/core/collector.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/queue.h>
#include <sgcl/core/stack.h>
#include <tests/types.h>

#include <atomic>

#include <algorithm>
#include <deque>
#include <forward_list>
#include <list>
#include <iterator>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

static_assert(std::random_access_iterator<sgcl::deque<int>::iterator>);
static_assert(std::random_access_iterator<sgcl::deque<int>::const_iterator>);
static_assert(std::sized_sentinel_for<sgcl::deque<int>::iterator, sgcl::deque<int>::iterator>);
static_assert(std::sortable<sgcl::deque<int>::iterator>);
static_assert(std::ranges::random_access_range<sgcl::deque<int>>);
static_assert(std::ranges::random_access_range<const sgcl::deque<int>>);
static_assert(sizeof(sgcl::deque<int>::iterator) == 3 * sizeof(void*));   // raw: the map, the index, the slot
// Running out of memory ends the program: an insertion throws only what
// the element's construction throws (DESIGN 356)
static_assert(noexcept(std::declval<sgcl::deque<int>&>().push_back(1)));
static_assert(noexcept(std::declval<sgcl::deque<int>&>().push_front(1)));
static_assert(noexcept(std::declval<sgcl::deque<int>&>().emplace_back()));
static_assert(noexcept(std::declval<sgcl::deque<int>&>().insert(std::declval<sgcl::deque<int>&>().cbegin(), 1)));
static_assert(noexcept(std::declval<sgcl::deque<int>&>().erase(std::declval<sgcl::deque<int>&>().cbegin())));
static_assert(noexcept(std::declval<sgcl::deque<int>&>().shrink_to_fit()));
static_assert(noexcept(std::declval<sgcl::deque<std::string>&>().push_back(std::string())));
static_assert(!noexcept(std::declval<sgcl::deque<std::string>&>().push_back(std::declval<const std::string&>())));
static_assert(noexcept(std::declval<sgcl::deque<int>&>()[0]));
static_assert(noexcept(std::declval<const sgcl::deque<int>&>().front()));
static_assert(noexcept(std::declval<const sgcl::deque<int>&>().back()));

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

    // Throws from the construction that brings `remaining` to zero; moves
    // never throw. `live` counts the instances alive.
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

        Thrower(Thrower&& other) noexcept
        : value(other.value) {
            ++live;
        }

        Thrower& operator=(const Thrower&) = default;
        Thrower& operator=(Thrower&&) = default;

        ~Thrower() {
            --live;
        }

        bool operator==(const Thrower& other) const {
            return value == other.value;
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

    template<class D>
    std::vector<int> to_vector(const D& d) {
        return std::vector<int>(d.begin(), d.end());
    }

    template<class D>
    std::vector<int> to_reversed_vector(const D& d) {
        return std::vector<int>(d.rbegin(), d.rend());
    }
}

TEST(Deque_Test, DefaultConstructorEmpty) {
    sgcl::deque<Int> dq;
    EXPECT_EQ(collector::get_live_object_count(), 0u);
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_TRUE(dq.empty());
    EXPECT_EQ(dq.size(), 0u);
    EXPECT_EQ(dq.begin(), dq.end());
    EXPECT_EQ(dq.cbegin(), dq.cend());
    EXPECT_EQ(dq.rbegin(), dq.rend());
    EXPECT_EQ(dq.crbegin(), dq.crend());
    EXPECT_GT(dq.max_size(), 0u);
}

TEST(Deque_Test, ConstructorNDefault) {
    sgcl::deque<Int> dq(3);
    EXPECT_EQ(collector::get_live_object_count(), 2u);   // the map and one block
    EXPECT_EQ(Int::counter, 3u);
    EXPECT_FALSE(dq.empty());
    EXPECT_EQ(dq.size(), 3u);
    std::vector<int> expected = {0, 0, 0};
    EXPECT_EQ(to_vector(dq), expected);
}

TEST(Deque_Test, ConstructorNValues) {
    sgcl::deque<Int> dq(4, 3);
    EXPECT_EQ(collector::get_live_object_count(), 2u);
    EXPECT_EQ(Int::counter, 4u);
    EXPECT_EQ(dq.size(), 4u);
    std::vector<int> expected = {3, 3, 3, 3};
    EXPECT_EQ(to_vector(dq), expected);
}

TEST(Deque_Test, InitializerList) {
    sgcl::deque<Int> dq({4, 5, 6});
    EXPECT_EQ(collector::get_live_object_count(), 2u);
    EXPECT_EQ(Int::counter, 3u);
    EXPECT_EQ(dq.size(), 3u);
    std::vector<int> expected = {4, 5, 6};
    EXPECT_EQ(to_vector(dq), expected);
}

TEST(Deque_Test, ConstructorRange) {
    std::vector<int> expected = {1, 2, 3};
    sgcl::deque<Int> dq(expected.begin(), expected.end());
    EXPECT_EQ(collector::get_live_object_count(), 2u);
    EXPECT_EQ(Int::counter, 3u);
    EXPECT_EQ(dq.size(), 3u);
    EXPECT_EQ(to_vector(dq), expected);
}

TEST(Deque_Test, ConstructorInputIterators) {
    std::istringstream in("7 8 9");
    auto first = std::istream_iterator<int>(in);
    auto last = std::istream_iterator<int>();
    sgcl::deque<Int> dq(first, last);
    EXPECT_EQ(collector::get_live_object_count(), 2u);
    EXPECT_EQ(Int::counter, 3u);
    std::vector<int> expected = {7, 8, 9};
    EXPECT_EQ(to_vector(dq), expected);
}

TEST(Deque_Test, CopyConstructor) {
    sgcl::deque<Int> other({1, 2, 3});
    sgcl::deque<Int> dq(other);
    EXPECT_EQ(collector::get_live_object_count(), 4u);
    EXPECT_EQ(Int::counter, 6u);
    EXPECT_EQ(dq.size(), 3u);
    std::vector<int> expected = {1, 2, 3};
    EXPECT_EQ(to_vector(dq), expected);
    EXPECT_EQ(to_vector(other), expected);
}

TEST(Deque_Test, MoveConstructor) {
    sgcl::deque<Int> other({4, 5, 6});
    sgcl::deque<Int> dq(std::move(other));
    EXPECT_EQ(collector::get_live_object_count(), 2u);
    EXPECT_EQ(Int::counter, 3u);
    EXPECT_TRUE(other.empty());
    EXPECT_EQ(other.begin(), other.end());
    EXPECT_EQ(dq.size(), 3u);
    std::vector<int> expected = {4, 5, 6};
    EXPECT_EQ(to_vector(dq), expected);
    other.push_back(1);   // a moved-from deque is usable
    EXPECT_EQ(other.size(), 1u);
}

TEST(Deque_Test, CopyAssignment) {
    sgcl::deque<Int> other({1, 2, 3});
    sgcl::deque<Int> dq;
    dq = other;
    EXPECT_EQ(collector::get_live_object_count(), 4u);
    EXPECT_EQ(Int::counter, 6u);
    EXPECT_EQ(dq.size(), 3u);
    std::vector<int> expected = {1, 2, 3};
    EXPECT_EQ(to_vector(dq), expected);
    expected = {3, 2, 1};
    EXPECT_EQ(to_reversed_vector(dq), expected);

    other = sgcl::deque<Int>({2, 3});
    dq = other;
    EXPECT_EQ(collector::get_live_object_count(), 4u);
    EXPECT_EQ(Int::counter, 4u);
    EXPECT_EQ(dq.size(), 2u);
    expected = {2, 3};
    EXPECT_EQ(to_vector(dq), expected);

    other = sgcl::deque<Int>();
    dq = other;
    EXPECT_EQ(collector::get_live_object_count(), 1u);   // dq keeps its map
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_EQ(dq.size(), 0u);
    EXPECT_EQ(dq.begin(), dq.end());

    dq = dq;
    EXPECT_EQ(dq.size(), 0u);
}

TEST(Deque_Test, MoveAssignment) {
    sgcl::deque<Int> other({4, 5, 6});
    sgcl::deque<Int> dq{1};
    dq = std::move(other);
    EXPECT_EQ(collector::get_live_object_count(), 2u);
    EXPECT_EQ(Int::counter, 3u);
    EXPECT_TRUE(other.empty());
    EXPECT_EQ(dq.size(), 3u);
    std::vector<int> expected = {4, 5, 6};
    EXPECT_EQ(to_vector(dq), expected);
}

TEST(Deque_Test, ListAssignment) {
    sgcl::deque<Int> dq;
    dq = {7, 8, 9};
    EXPECT_EQ(collector::get_live_object_count(), 2u);
    EXPECT_EQ(Int::counter, 3u);
    std::vector<int> expected = {7, 8, 9};
    EXPECT_EQ(to_vector(dq), expected);
    expected = {9, 8, 7};
    EXPECT_EQ(to_reversed_vector(dq), expected);

    dq = {8, 9};
    EXPECT_EQ(Int::counter, 2u);
    expected = {8, 9};
    EXPECT_EQ(to_vector(dq), expected);

    dq = std::initializer_list<Int>();
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_EQ(dq.size(), 0u);
    EXPECT_EQ(dq.begin(), dq.end());
}

TEST(Deque_Test, AssignNValues) {
    sgcl::deque<Int> dq({1, 2});
    dq.assign(4, 5);
    EXPECT_EQ(collector::get_live_object_count(), 2u);
    EXPECT_EQ(Int::counter, 4u);
    std::vector<int> expected = {5, 5, 5, 5};
    EXPECT_EQ(to_vector(dq), expected);

    dq.assign(2, 3);
    EXPECT_EQ(Int::counter, 2u);
    expected = {3, 3};
    EXPECT_EQ(to_vector(dq), expected);

    dq.assign(0, 0);
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_EQ(dq.size(), 0u);
    EXPECT_EQ(dq.rbegin(), dq.rend());
}

TEST(Deque_Test, AssignRange) {
    sgcl::deque<Int> dq;
    std::vector<int> expected = {3, 4, 5};
    dq.assign(expected.begin(), expected.end());
    EXPECT_EQ(collector::get_live_object_count(), 2u);
    EXPECT_EQ(Int::counter, 3u);
    EXPECT_EQ(to_vector(dq), expected);

    expected = {2, 3, 4, 5};
    dq.assign(expected.begin(), expected.end());
    EXPECT_EQ(Int::counter, 4u);
    EXPECT_EQ(to_vector(dq), expected);

    std::istringstream in("1 2");
    dq.assign(std::istream_iterator<int>(in), std::istream_iterator<int>());
    EXPECT_EQ(Int::counter, 2u);
    expected = {1, 2};
    EXPECT_EQ(to_vector(dq), expected);

    dq.assign(expected.begin(), expected.begin());
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_EQ(dq.size(), 0u);
}

TEST(Deque_Test, AssignList) {
    sgcl::deque<Int> dq({1, 2});
    dq.assign({3, 4, 5});
    EXPECT_EQ(collector::get_live_object_count(), 2u);
    EXPECT_EQ(Int::counter, 3u);
    std::vector<int> expected = {3, 4, 5};
    EXPECT_EQ(std::vector<int>(dq.cbegin(), dq.cend()), expected);
    expected = {5, 4, 3};
    EXPECT_EQ(std::vector<int>(dq.crbegin(), dq.crend()), expected);

    dq.assign(std::initializer_list<Int>());
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_EQ(dq.cbegin(), dq.cend());
}

TEST(Deque_Test, ElementAccess) {
    sgcl::deque<Int> dq({0, 1, 2, 3, 4});
    const auto& cdq = dq;
    for (size_t i = 0; i < dq.size(); ++i) {
        EXPECT_EQ(dq[i], int(i));
        EXPECT_EQ(cdq[i], int(i));
        EXPECT_EQ(dq.at(i), int(i));
        EXPECT_EQ(cdq.at(i), int(i));
    }
    EXPECT_THROW(dq.at(5), std::out_of_range);
    EXPECT_THROW(cdq.at(10), std::out_of_range);
    EXPECT_EQ(dq.front(), 0);
    EXPECT_EQ(cdq.front(), 0);
    EXPECT_EQ(dq.back(), 4);
    EXPECT_EQ(cdq.back(), 4);
    dq[2] = 7;
    dq.front() = 5;
    dq.back() = 6;
    std::vector<int> expected = {5, 1, 7, 3, 6};
    EXPECT_EQ(to_vector(dq), expected);
}

TEST(Deque_Test, PushAndEmplaceBack) {
    sgcl::deque<Int> dq({1, 2, 3});
    dq.push_back(4);
    Int five(5);
    dq.push_back(five);
    auto& v = dq.emplace_back(6);
    EXPECT_EQ(v, 6);
    EXPECT_EQ(&v, &dq.back());
    EXPECT_EQ(collector::get_live_object_count(), 2u);
    EXPECT_EQ(Int::counter, 7u);
    std::vector<int> expected = {1, 2, 3, 4, 5, 6};
    EXPECT_EQ(to_vector(dq), expected);
}

TEST(Deque_Test, PushAndEmplaceFront) {
    sgcl::deque<Int> dq({4, 5, 6});
    dq.push_front(3);
    Int two(2);
    dq.push_front(two);
    auto& v = dq.emplace_front(1);
    EXPECT_EQ(v, 1);
    EXPECT_EQ(&v, &dq.front());
    EXPECT_EQ(collector::get_live_object_count(), 3u);   // the map, one block per direction
    EXPECT_EQ(Int::counter, 7u);
    std::vector<int> expected = {1, 2, 3, 4, 5, 6};
    EXPECT_EQ(to_vector(dq), expected);
    expected = {6, 5, 4, 3, 2, 1};
    EXPECT_EQ(to_reversed_vector(dq), expected);
}

TEST(Deque_Test, PopBackAndFront) {
    sgcl::deque<Int> dq({1, 2, 3, 4});
    dq.pop_back();
    EXPECT_EQ(Int::counter, 3u);
    dq.pop_front();
    EXPECT_EQ(Int::counter, 2u);
    EXPECT_EQ(collector::get_live_object_count(), 2u);
    std::vector<int> expected = {2, 3};
    EXPECT_EQ(to_vector(dq), expected);
    dq.pop_front();
    dq.pop_back();
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_TRUE(dq.empty());
    EXPECT_EQ(collector::get_live_object_count(), 1u);   // the empty block is dropped, the map stays
    dq.push_back(9);
    EXPECT_EQ(dq.front(), 9);
    EXPECT_EQ(dq.back(), 9);
}

// 100k elements each way: many blocks in both directions, several map
// reallocations, and the blocks released again as the ends are popped.
TEST(Deque_Test, GrowthInBothDirections) {
    const int n = 100000;
    sgcl::deque<int> dq;
    off_frame([&] {
        for (int i = 1; i <= n; ++i) {
            dq.push_front(-i);
        }
        for (int i = 0; i < n; ++i) {
            dq.push_back(i);
        }
    });
    ASSERT_EQ(dq.size(), size_t(2 * n));
    // the checks leave references to elements behind: in a frame of their own
    off_frame([&] {
        EXPECT_EQ(dq.front(), -n);
        EXPECT_EQ(dq.back(), n - 1);
        for (int i = 0; i < 2 * n; ++i) {
            ASSERT_EQ(dq[i], i - n);
        }
        int expected = -n;
        for (auto v : dq) {
            ASSERT_EQ(v, expected++);
        }
        expected = n - 1;
        for (auto i = dq.rbegin(); i != dq.rend(); ++i) {
            ASSERT_EQ(*i, expected--);
        }
    });
    // 1024 ints per block: 196 or 197 blocks depending on the alignment of
    // the first element within its block, plus the map
    auto count = collector::get_live_object_count();
    EXPECT_GE(count, 197u);
    EXPECT_LE(count, 198u);
    off_frame([&] {
        for (int i = 0; i < n; ++i) {
            dq.pop_front();
            dq.pop_back();
        }
    });
    EXPECT_TRUE(dq.empty());
    EXPECT_EQ(collector::get_live_object_count(), 1u);
    off_frame([&] {
        for (int i = 0; i < 1000; ++i) {   // the same map serves a moving window
            dq.push_back(i);
            dq.push_back(i);
            dq.pop_front();
        }
        EXPECT_EQ(dq.front(), 500);
    });
    EXPECT_EQ(dq.size(), 1000u);
    dq.clear();
    EXPECT_EQ(collector::get_live_object_count(), 0u);
}

TEST(Deque_Test, RandomAccessIteratorAndSort) {
    std::mt19937 rng(1);
    sgcl::deque<int> dq;
    for (int i = 0; i < 20000; ++i) {
        dq.push_back(int(rng() % 1000));
    }
    std::vector<int> expected(dq.begin(), dq.end());
    std::sort(expected.begin(), expected.end());
    std::ranges::sort(dq);
    EXPECT_EQ(to_vector(dq), expected);
    EXPECT_TRUE(std::ranges::binary_search(dq, expected[100]));
    std::sort(dq.begin(), dq.end(), std::greater<>());
    std::sort(expected.begin(), expected.end(), std::greater<>());
    EXPECT_EQ(to_vector(dq), expected);

    auto it = dq.begin();
    EXPECT_EQ(it[3], dq[3]);
    EXPECT_EQ(*(it + 5), dq[5]);
    EXPECT_EQ(*(5 + it), dq[5]);
    EXPECT_EQ(*(dq.end() - 1), dq.back());
    EXPECT_EQ(dq.end() - dq.begin(), ptrdiff_t(dq.size()));
    EXPECT_LT(it, it + 1);
    EXPECT_GE(it + 1, it);
    it += 10;
    EXPECT_EQ(*it, dq[10]);
    it -= 4;
    EXPECT_EQ(*it, dq[6]);
    EXPECT_EQ(*it++, dq[6]);
    EXPECT_EQ(*it, dq[7]);
    EXPECT_EQ(*--it, dq[6]);
    EXPECT_EQ(*it--, dq[6]);
    EXPECT_EQ(*it, dq[5]);
    sgcl::deque<int>::const_iterator cit = it;   // iterator converts to const_iterator
    EXPECT_EQ(cit, it);
    EXPECT_EQ(*cit, dq[5]);
    const auto& cdq = dq;
    EXPECT_EQ(std::distance(cdq.begin(), cdq.end()), ptrdiff_t(dq.size()));
    EXPECT_EQ(*cdq.rbegin(), cdq.back());
    EXPECT_EQ(*cdq.crbegin(), cdq.back());
    EXPECT_EQ(*(cdq.rend() - 1), cdq.front());
}

// Iterators hold raw pointers, so they may live anywhere, in a std::vector
// too: the deque roots the map and the blocks, not the iterators.
TEST(Deque_Test, IteratorsInStdVector) {
    sgcl::deque<Int> dq;
    for (int i = 0; i < 3000; ++i) {
        dq.push_back(i);
    }
    std::vector<sgcl::deque<Int>::iterator> its;
    for (auto it = dq.begin(); it != dq.end(); ++it) {
        its.push_back(it);
    }
    std::vector<sgcl::deque<Int>::const_iterator> cits(its.begin(), its.end());
    ASSERT_EQ(its.size(), 3000u);
    std::mt19937 rng(3);
    std::shuffle(its.begin(), its.end(), rng);
    std::sort(its.begin(), its.end());
    collector::force_collect(true);
    for (int i = 0; i < 3000; ++i) {
        ASSERT_EQ(*its[i], i);
        ASSERT_EQ(*cits[i], i);
        ASSERT_EQ(its[i] - dq.begin(), i);
        ASSERT_EQ(its[i], cits[i]);
    }
    EXPECT_EQ(cits[1000][500], 1500);
    EXPECT_EQ(*(its[2999] - 2999), 0);
    std::vector<sgcl::deque<Int>::iterator> copy = its;
    its.clear();
    EXPECT_EQ(*copy.back(), 2999);
    EXPECT_EQ(Int::counter, 3000u);
    EXPECT_EQ(collector::get_live_object_count(), 4u);   // 1024 per block: three blocks and the map
}

// An iterator kept across a collection stays valid as long as the deque is
// unchanged: the deque roots the map and the blocks, and the elements'
// pointers keep their targets.
TEST(Deque_Test, IteratorAcrossCollection) {
    sgcl::deque<Foo> dq;
    for (int i = 0; i < 1000; ++i) {
        dq.emplace_back(i);
    }
    sgcl::deque<Foo>::iterator it;
    sgcl::deque<Foo>::const_iterator cit;
    sgcl::deque<Foo>::reverse_iterator rit;
    std::vector<sgcl::deque<Foo>::iterator> its;
    off_frame([&] {
        it = dq.begin() + 600;
        cit = dq.cbegin() + 999;
        rit = dq.rbegin();
        its = {dq.begin(), dq.begin() + 63, dq.begin() + 64, dq.end() - 1};
    });
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_EQ(collector::get_live_object_count(), 1u + 16u + 1000u);   // the map, 64 per block, the Baz
    // the checks leave references to elements behind: in a frame of their own
    off_frame([&] {
        EXPECT_EQ(it->ptr->value, 600);
        EXPECT_EQ((*it).value, 600);
        EXPECT_EQ(cit->ptr->value, 999);
        EXPECT_EQ(rit->ptr->value, 999);
        EXPECT_EQ(it, dq.begin() + 600);
        EXPECT_EQ(it[100].ptr->value, 700);
        EXPECT_EQ(its[0]->ptr->value, 0);
        EXPECT_EQ(its[1]->ptr->value, 63);
        EXPECT_EQ(its[2]->ptr->value, 64);
        EXPECT_EQ(its[3]->ptr->value, 999);
        long sum = 0;
        for (auto i = it; i != dq.end(); ++i) {
            sum += i->ptr->value;
        }
        EXPECT_EQ(sum, (600 + 999) * 400 / 2);
        sum = 0;
        for (auto i = dq.rbegin(); i != dq.rend(); ++i) {   // a step back across every block boundary
            sum += i->value;
        }
        EXPECT_EQ(sum, 999 * 1000 / 2);
    });
    it = sgcl::deque<Foo>::iterator();
    cit = sgcl::deque<Foo>::const_iterator();
    rit = sgcl::deque<Foo>::reverse_iterator();
    its.clear();
    dq.clear();
    collector::force_collect(true);
    EXPECT_EQ(collector::get_live_object_count(), 0u);
}

// A deque emptied by pops starts at a block boundary: its iterators
// address no block, and the ends grow again from there.
TEST(Deque_Test, EmptiedInTheMiddleOfABlock) {
    sgcl::deque<Int> dq({1, 2, 3, 4, 5});
    dq.pop_front();
    dq.pop_back();
    dq.pop_back();
    dq.pop_front();
    dq.pop_back();
    EXPECT_TRUE(dq.empty());
    EXPECT_EQ(collector::get_live_object_count(), 1u);   // the map
    EXPECT_EQ(dq.begin(), dq.end());
    EXPECT_EQ(dq.begin() + 0, dq.end());
    EXPECT_EQ(dq.rbegin(), dq.rend());
    int visits = 0;
    for (auto& v : dq) {
        visits += v;
    }
    EXPECT_EQ(visits, 0);
    dq.push_front(2);
    dq.push_back(3);
    dq.push_front(1);
    std::vector<int> expected = {1, 2, 3};
    EXPECT_EQ(to_vector(dq), expected);
    sgcl::deque<Int> fresh;
    EXPECT_EQ(fresh.begin(), fresh.end());
    EXPECT_EQ(fresh.rbegin(), fresh.rend());
    EXPECT_EQ(fresh.end() - fresh.begin(), 0);
}

// A block left empty by pops stays as the spare of its end and serves the
// next push there or, moved across, at the other end: a window of elements
// travelling through the deque allocates no blocks. An emptied deque drops
// every block.
TEST(Deque_Test, SpareBlocks) {
    sgcl::deque<long> dq;   // 512 per block
    off_frame([&] {
        for (long i = 0; i < 1024; ++i) {
            dq.push_back(i);
        }
    });
    EXPECT_EQ(collector::get_live_object_count(), 3u);   // the map and two blocks
    off_frame([&] {
        for (long i = 0; i < 512; ++i) {
            dq.pop_front();
        }
        dq.push_front(-1);   // into the spare at the front
        dq.pop_front();
    });
    EXPECT_EQ(collector::get_live_object_count(), 3u);
    off_frame([&] {
        for (long i = 0; i < 512; ++i) {   // fills the back block, then the spare moves over
            dq.push_back(1000 + i);
        }
    });
    EXPECT_EQ(collector::get_live_object_count(), 3u);
    EXPECT_EQ(dq.size(), 1024u);
    off_frame([&] {
        EXPECT_EQ(dq.front(), 512);
        EXPECT_EQ(dq.back(), 1511);
        for (long i = 0; i < 512; ++i) {
            dq.pop_front();
        }
        for (long i = 0; i < 100000; ++i) {   // a window of 512 over some 200 blocks
            dq.push_back(i);
            dq.pop_front();
        }
        EXPECT_EQ(dq.front(), 100000 - 512);
        EXPECT_EQ(dq.back(), 99999);
    });
    EXPECT_EQ(dq.size(), 512u);
    auto count = collector::get_live_object_count();   // the map, one or two blocks, at most one spare
    EXPECT_GE(count, 2u);
    EXPECT_LE(count, 4u);
    off_frame([&] {
        for (long i = 0; i < 512; ++i) {
            dq.pop_back();
        }
        EXPECT_TRUE(dq.empty());
    });
    EXPECT_EQ(collector::get_live_object_count(), 1u);   // the map alone
    off_frame([&] {   // UBSan keeps the block pointers its checks read in this frame (tests/types.h)
        dq.push_back(7);
        dq.push_front(6);
        std::vector<long> expected = {6, 7};
        EXPECT_EQ(std::vector<long>(dq.begin(), dq.end()), expected);
        dq.clear();
    });
    EXPECT_EQ(collector::get_live_object_count(), 0u);
}

// The insertions run in a frame of their own: the counts must not see
// references the pushes left behind.
TEST(Deque_Test, Emplace) {
    sgcl::deque<Int> dq({2, 3, 5});
    sgcl::deque<Int>::iterator it;
    off_frame([&] {
        it = dq.emplace(dq.begin(), 1);
        EXPECT_EQ(*it, 1);
    });
    EXPECT_EQ(Int::counter, 4u);
    off_frame([&] {
        it = dq.emplace(dq.begin() + 3, 4);
        EXPECT_EQ(*it, 4);
    });
    EXPECT_EQ(Int::counter, 5u);
    off_frame([&] {
        it = dq.emplace(dq.end(), 6);
        EXPECT_EQ(*it, 6);
    });
    EXPECT_EQ(Int::counter, 6u);
    off_frame([&] {
        it = dq.emplace(dq.begin() + 1, 9);   // front half
        EXPECT_EQ(*it, 9);
    });
    EXPECT_EQ(Int::counter, 7u);
    std::vector<int> expected = {1, 9, 2, 3, 4, 5, 6};
    EXPECT_EQ(to_vector(dq), expected);
    off_frame([&] {
        it = dq.emplace(dq.begin() + 2, dq[5]);   // the argument refers into the deque
        EXPECT_EQ(*it, 5);
    });
    expected = {1, 9, 5, 2, 3, 4, 5, 6};
    EXPECT_EQ(to_vector(dq), expected);
    EXPECT_EQ(Int::counter, 8u);
    it = sgcl::deque<Int>::iterator();
    EXPECT_EQ(collector::get_live_object_count(), 3u);
}

TEST(Deque_Test, InsertValue) {
    sgcl::deque<Int> dq({2, 3, 5});
    sgcl::deque<Int>::iterator it;
    off_frame([&] {
        it = dq.insert(dq.begin(), 1);
        EXPECT_EQ(*it, 1);
        Int four(4);
        it = dq.insert(dq.begin() + 3, four);
        EXPECT_EQ(*it, 4);
        it = dq.insert(dq.end(), Int(6));
        EXPECT_EQ(*it, 6);
        it = dq.insert(dq.begin() + 4, dq[1]);
        EXPECT_EQ(*it, 2);
    });
    EXPECT_EQ(Int::counter, 7u);
    EXPECT_EQ(dq.size(), 7u);
    std::vector<int> expected = {1, 2, 3, 4, 2, 5, 6};
    EXPECT_EQ(to_vector(dq), expected);
}

TEST(Deque_Test, InsertNValues) {
    sgcl::deque<Int> dq({2, 3, 5});
    sgcl::deque<Int>::iterator it;
    off_frame([&] {
        it = dq.insert(dq.begin(), 0, 1);
        EXPECT_EQ(it, dq.begin());
        EXPECT_EQ(dq.size(), 3u);
        it = dq.insert(dq.begin(), 2, 1);
        EXPECT_EQ(*it, 1);
        EXPECT_EQ(*++it, 1);
        it = dq.insert(dq.begin() + 4, 2, 4);
        EXPECT_EQ(*it, 4);
        EXPECT_EQ(*++it, 4);
        it = dq.insert(dq.end(), 2, 6);
        EXPECT_EQ(*it, 6);
        EXPECT_EQ(*++it, 6);
        it = dq.insert(dq.begin() + 1, 2, dq[3]);   // front half, value from the deque
        EXPECT_EQ(*it, 3);
    });
    EXPECT_EQ(Int::counter, 11u);
    std::vector<int> expected = {1, 3, 3, 1, 2, 3, 4, 4, 5, 6, 6};
    EXPECT_EQ(to_vector(dq), expected);
}

TEST(Deque_Test, InsertRange) {
    sgcl::deque<Int> dq({2, 3, 5});
    std::vector<int> other = {4, 5};
    sgcl::deque<Int>::iterator it;
    off_frame([&] {
        it = dq.insert(dq.end(), other.begin(), other.begin());
        EXPECT_EQ(it, dq.end());
        it = dq.insert(dq.begin(), other.begin(), other.end());
        EXPECT_EQ(*it, 4);
        EXPECT_EQ(*++it, 5);
        other = {7, 8};
        it = dq.insert(dq.begin() + 4, other.begin(), other.end());
        EXPECT_EQ(*it, 7);
        EXPECT_EQ(*++it, 8);
        other = {2, 3};
        it = dq.insert(dq.end(), other.begin(), other.end());
        EXPECT_EQ(*it, 2);
        EXPECT_EQ(*++it, 3);
        other = {0, 1};
        it = dq.insert(dq.begin() + 1, other.begin(), other.end());   // front half
        EXPECT_EQ(*it, 0);
        std::istringstream in("11 12");
        it = dq.insert(dq.begin() + 3, std::istream_iterator<int>(in), std::istream_iterator<int>());
        EXPECT_EQ(*it, 11);
        std::forward_list<int> forward = {21, 22};   // forward only: pushed at the back and rotated
        it = dq.insert(dq.begin() + 2, forward.begin(), forward.end());
        EXPECT_EQ(*it, 21);
    });
    EXPECT_EQ(Int::counter, 15u);
    std::vector<int> expected = {4, 0, 21, 22, 1, 11, 12, 5, 2, 3, 7, 8, 5, 2, 3};
    EXPECT_EQ(to_vector(dq), expected);
}

TEST(Deque_Test, InsertList) {
    sgcl::deque<Int> dq({2, 3, 5});
    sgcl::deque<Int>::iterator it;
    off_frame([&] {
        it = dq.insert(dq.end(), std::initializer_list<Int>());
        EXPECT_EQ(it, dq.end());
        it = dq.insert(dq.begin(), {5, 4});
        EXPECT_EQ(*it, 5);
        it = dq.insert(dq.begin() + 4, {8, 7});
        EXPECT_EQ(*it, 8);
        it = dq.insert(dq.end(), {3, 2});
        EXPECT_EQ(*it, 3);
    });
    EXPECT_EQ(Int::counter, 9u);
    std::vector<int> expected = {5, 4, 2, 3, 8, 7, 5, 3, 2};
    EXPECT_EQ(to_vector(dq), expected);
}

TEST(Deque_Test, Erase) {
    sgcl::deque<Int> dq({1, 2, 3, 4, 5});
    sgcl::deque<Int>::iterator it;
    off_frame([&] {
        it = dq.erase(dq.begin());
        EXPECT_EQ(*it, 2);
    });
    EXPECT_EQ(Int::counter, 4u);
    off_frame([&] {
        it = dq.erase(++dq.begin());
        EXPECT_EQ(*it, 4);
    });
    EXPECT_EQ(Int::counter, 3u);
    off_frame([&] {
        it = dq.erase(--dq.end());
        EXPECT_EQ(it, dq.end());
    });
    EXPECT_EQ(Int::counter, 2u);
    off_frame([&] {
        it = dq.erase(dq.end());
        EXPECT_EQ(it, dq.end());
    });
    std::vector<int> expected = {2, 4};
    EXPECT_EQ(to_vector(dq), expected);
}

TEST(Deque_Test, EraseRange) {
    sgcl::deque<Int> dq({1, 2, 3, 4, 5, 6, 7, 8});
    sgcl::deque<Int>::iterator it;
    off_frame([&] {
        it = dq.erase(dq.begin(), dq.begin() + 2);
        EXPECT_EQ(*it, 3);
    });
    EXPECT_EQ(Int::counter, 6u);
    off_frame([&] {
        it = dq.erase(dq.begin() + 1, dq.begin() + 3);   // front half
        EXPECT_EQ(*it, 6);
    });
    EXPECT_EQ(Int::counter, 4u);
    off_frame([&] {
        it = dq.erase(dq.end() - 2, dq.end());
        EXPECT_EQ(it, dq.end());
    });
    EXPECT_EQ(Int::counter, 2u);
    off_frame([&] {
        it = dq.erase(dq.end(), dq.end());
        EXPECT_EQ(it, dq.end());
        it = dq.erase(dq.begin(), dq.begin());
        EXPECT_EQ(it, dq.begin());
    });
    std::vector<int> expected = {3, 6};
    EXPECT_EQ(to_vector(dq), expected);
    off_frame([&] {
        it = dq.erase(dq.begin(), dq.end());
        EXPECT_EQ(it, dq.end());
    });
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_TRUE(dq.empty());
}

TEST(Deque_Test, Resize) {
    sgcl::deque<Int> dq({1, 2, 3});
    dq.resize(5);
    EXPECT_EQ(Int::counter, 5u);
    std::vector<int> expected = {1, 2, 3, 0, 0};
    EXPECT_EQ(to_vector(dq), expected);
    dq.resize(2);
    EXPECT_EQ(Int::counter, 2u);
    expected = {1, 2};
    EXPECT_EQ(to_vector(dq), expected);
    dq.resize(4, 8);
    EXPECT_EQ(Int::counter, 4u);
    expected = {1, 2, 8, 8};
    EXPECT_EQ(to_vector(dq), expected);
    dq.resize(0);
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_TRUE(dq.empty());
    dq.resize(2000);
    EXPECT_EQ(Int::counter, 2000u);
    EXPECT_EQ(dq.size(), 2000u);
    EXPECT_EQ(collector::get_live_object_count(), 3u);   // two blocks of 1024 and the map
}

TEST(Deque_Test, Swap) {
    sgcl::deque<Int> dq1({1, 2});
    sgcl::deque<Int> dq2({4, 5, 6, 7});
    dq1.swap(dq2);
    EXPECT_EQ(collector::get_live_object_count(), 4u);
    EXPECT_EQ(Int::counter, 6u);
    std::vector<int> expected = {4, 5, 6, 7};
    EXPECT_EQ(to_vector(dq1), expected);
    expected = {1, 2};
    EXPECT_EQ(to_vector(dq2), expected);
    swap(dq1, dq2);
    EXPECT_EQ(to_vector(dq1), expected);
    sgcl::deque<Int> empty;
    dq1.swap(empty);
    EXPECT_TRUE(dq1.empty());
    EXPECT_EQ(to_vector(empty), expected);
}

TEST(Deque_Test, Clear) {
    sgcl::deque<Int> dq({5, 6, 7});
    dq.clear();
    EXPECT_EQ(collector::get_live_object_count(), 0u);
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_TRUE(dq.empty());
    EXPECT_EQ(dq.begin(), dq.end());
    EXPECT_EQ(dq.rbegin(), dq.rend());
    dq.push_back(1);
    EXPECT_EQ(dq.size(), 1u);
    EXPECT_EQ(dq.front(), 1);
}

TEST(Deque_Test, ShrinkToFit) {
    sgcl::deque<Int> dq;
    off_frame([&] {
        for (int i = 0; i < 5000; ++i) {
            dq.push_front(i);
        }
        dq.erase(dq.begin() + 3, dq.end());
    });
    EXPECT_EQ(Int::counter, 3u);
    EXPECT_EQ(collector::get_live_object_count(), 3u);   // the blocks went as they emptied, but for the last one, the spare
    dq.shrink_to_fit();
    EXPECT_EQ(collector::get_live_object_count(), 2u);   // the spare went too
    std::vector<int> expected = {4999, 4998, 4997};
    EXPECT_EQ(to_vector(dq), expected);
    dq.push_back(1);   // the shrunk map grows again
    dq.push_front(2);
    expected = {2, 4999, 4998, 4997, 1};
    EXPECT_EQ(to_vector(dq), expected);
    dq.clear();
    dq.shrink_to_fit();
    EXPECT_EQ(collector::get_live_object_count(), 0u);
}

TEST(Deque_Test, Comparisons) {
    sgcl::deque<int> a({1, 2, 3});
    sgcl::deque<int> b({1, 2, 3});
    sgcl::deque<int> c({1, 2, 4});
    sgcl::deque<int> d({1, 2});
    sgcl::deque<int> e;
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a != b);
    EXPECT_TRUE(a != c);
    EXPECT_TRUE(a < c);
    EXPECT_TRUE(c > a);
    EXPECT_TRUE(a <= b);
    EXPECT_TRUE(a >= b);
    EXPECT_TRUE(d < a);
    EXPECT_TRUE(e < d);
    EXPECT_TRUE(e == sgcl::deque<int>());
    EXPECT_EQ(a <=> b, std::strong_ordering::equal);
    EXPECT_EQ(a <=> c, std::strong_ordering::less);
    EXPECT_EQ(a <=> d, std::strong_ordering::greater);
    sgcl::deque<std::string> s1({"a", "b"});
    sgcl::deque<std::string> s2({"a", "c"});
    EXPECT_TRUE(s1 < s2);
    EXPECT_TRUE(s1 != s2);
    sgcl::deque<double> f1({1.0, 2.0});
    sgcl::deque<double> f2({1.0, 2.5});
    EXPECT_EQ(f1 <=> f2, std::partial_ordering::less);
}

TEST(Deque_Test, MoveOnlyElements) {
    sgcl::deque<MoveOnly> dq;
    dq.push_back(MoveOnly(3));
    dq.emplace_back(4);
    dq.push_front(MoveOnly(1));
    dq.emplace_front(0);
    dq.insert(dq.begin() + 2, MoveOnly(2));
    dq.emplace(dq.end() - 1, 7);
    EXPECT_EQ(dq.size(), 6u);
    std::vector<int> values;
    for (auto& m : dq) {
        values.push_back(m.value);
    }
    std::vector<int> expected = {0, 1, 2, 3, 7, 4};
    EXPECT_EQ(values, expected);
    dq.erase(dq.begin() + 4);
    dq.erase(dq.begin(), dq.begin() + 2);
    dq.resize(5);   // resize(n) needs no copy
    dq.pop_front();
    values.clear();
    for (auto& m : dq) {
        values.push_back(m.value);
    }
    expected = {3, 4, 0, 0};
    EXPECT_EQ(values, expected);
    sgcl::deque<MoveOnly> other(std::move(dq));
    EXPECT_EQ(other.size(), 4u);
    EXPECT_TRUE(dq.empty());
    dq = std::move(other);
    EXPECT_EQ(dq.size(), 4u);
    std::sort(dq.begin(), dq.end(), [](const MoveOnly& a, const MoveOnly& b) { return a.value < b.value; });
    EXPECT_EQ(dq.front().value, 0);
    EXPECT_EQ(dq.back().value, 4);
}

TEST(Deque_Test, StringElements) {
    // every operation runs in a frame of its own: in optimized builds the
    // inlined push paths leave block pointers in the frame they run in
    sgcl::deque<std::string> dq;
    sgcl::deque<std::string> copy;
    off_frame([&] {
        dq = {"pear", "apple"};
        dq.push_back("fig");
        dq.emplace_front(3, 'z');
        dq.insert(dq.begin() + 2, "kiwi");
        std::string s = "plum";
        dq.insert(dq.end(), s);
        std::vector<std::string> expected = {"zzz", "pear", "kiwi", "apple", "fig", "plum"};
        EXPECT_EQ(std::vector<std::string>(dq.begin(), dq.end()), expected);
        std::ranges::sort(dq);
        std::sort(expected.begin(), expected.end());
        EXPECT_EQ(std::vector<std::string>(dq.begin(), dq.end()), expected);
        dq.erase(dq.begin() + 1, dq.begin() + 3);
        EXPECT_EQ(dq.size(), 4u);
        EXPECT_EQ(dq[1], "pear");
        copy = dq;
        EXPECT_EQ(copy, dq);
        dq.clear();
    });
    EXPECT_EQ(copy.size(), 4u);
    EXPECT_EQ(collector::get_live_object_count(), 2u);
}

// Elements holding tracked pointers: what they point to stays alive with
// the element, and dies with it. The deques are touched only inside
// off_frame and counted from this frame, which holds nothing but their own
// words (RULES §7, "Counting objects"): an operation run here left a word of
// the cleared map in this frame in the optimized build with assertions,
// which kept six objects through the last count (DESIGN 1292).
TEST(Deque_Test, TrackedElements) {
    sgcl::deque<Foo> dq;
    sgcl::deque<tracked_ptr<Baz>> ptrs;
    off_frame([&] {
        dq.emplace_back(1);
        dq.push_back(Foo(2));
        dq.emplace_front(0);
        dq.insert(dq.begin() + 1, Foo(7));
    });
    collector::force_collect(true);
    EXPECT_EQ(collector::get_live_object_count(), 7u);   // the map, two blocks, four Baz
    std::vector<int> values;
    off_frame([&] {
        for (auto& f : dq) {
            values.push_back(f.ptr->value);
        }
    });
    std::vector<int> expected = {0, 7, 1, 2};
    EXPECT_EQ(values, expected);
    off_frame([&] {
        dq.erase(dq.begin() + 1);
    });
    EXPECT_EQ(collector::get_live_object_count(), 6u);
    off_frame([&] {
        dq.pop_front();
    });
    EXPECT_EQ(collector::get_live_object_count(), 5u);   // the Baz went with the element, the emptied front block stays as the spare

    off_frame([&] {
        for (int i = 0; i < 1000; ++i) {
            ptrs.push_back(make_tracked<Baz>(i));
        }
    });
    collector::force_collect(true);
    off_frame([&] {
        for (int i = 0; i < 1000; ++i) {
            ASSERT_EQ(ptrs[i]->value, i);
        }
    });
    off_frame([&] {
        ptrs.erase(ptrs.begin() + 100, ptrs.begin() + 600);
    });
    EXPECT_EQ(ptrs.size(), 500u);
    // 512 pointers per block: the 500 left, shifted by the erasure, span
    // two blocks; with the map, the 500 Baz and the five objects of dq
    EXPECT_EQ(collector::get_live_object_count(), 5u + 3u + 500u);
    off_frame([&] {
        EXPECT_EQ(ptrs[100]->value, 600);
    });
    off_frame([&] {
        ptrs.clear();
        dq.clear();
    });
    EXPECT_EQ(collector::get_live_object_count(), 0u);
}

// A deque inside a managed object: when the object becomes garbage, the
// deque's destructor, run by the sweep, destroys the elements.
TEST(Deque_Test, DequeInsideManagedObject) {
    struct Holder {
        sgcl::deque<Int> values;
        sgcl::deque<tracked_ptr<Holder>> links;
    };
    off_frame([&] {
        tracked_ptr<Holder> a = make_tracked<Holder>();
        tracked_ptr<Holder> b = make_tracked<Holder>();
        a->values = {1, 2, 3};
        b->values.assign(2000, 4);
        a->links.push_back(b);
        b->links.push_back(a);   // a cycle
        collector::force_collect(true);
        EXPECT_EQ(a->values.size(), 3u);
        EXPECT_EQ(b->values[1999], 4);
        EXPECT_EQ(a->links.front()->values.size(), 2000u);
        EXPECT_EQ(Int::counter, 2003u);
        // two holders; a: map and block for the values, the same for the
        // links; b: map and two blocks for the values, map and block for the links
        EXPECT_EQ(collector::get_live_object_count(), 2u + 2u + 2u + 3u + 2u);
    });
    EXPECT_EQ(collector::get_live_object_count(), 0u);
    EXPECT_EQ(Int::counter, 0u);
}

TEST(Deque_Test, ExceptionSafety) {
    sgcl::deque<Thrower> dq;
    for (int i = 0; i < 5; ++i) {
        dq.emplace_back(i);
    }
    EXPECT_EQ(Thrower::live, 5);
    std::vector<int> expected = {0, 1, 2, 3, 4};
    auto values = [&] {
        std::vector<int> v;
        for (auto& t : dq) {
            v.push_back(t.value);
        }
        return v;
    };

    Thrower::remaining = 0;
    EXPECT_THROW(dq.emplace_back(9), std::runtime_error);
    EXPECT_EQ(dq.size(), 5u);
    EXPECT_EQ(Thrower::live, 5);
    Thrower::remaining = 0;
    EXPECT_THROW(dq.emplace_front(9), std::runtime_error);
    EXPECT_EQ(dq.size(), 5u);
    EXPECT_EQ(values(), expected);
    EXPECT_EQ(collector::get_live_object_count(), 2u);   // the block allocated for the failed front element was dropped

    Thrower value(7);
    Thrower::remaining = 1;   // not an element, so no private copy: the first pushed copy succeeds, the second throws
    EXPECT_THROW(dq.insert(dq.begin() + 3, 3, value), std::runtime_error);
    EXPECT_EQ(dq.size(), 5u);
    EXPECT_EQ(values(), expected);
    EXPECT_EQ(Thrower::live, 6);
    Thrower::remaining = 0;
    EXPECT_THROW(dq.insert(dq.begin() + 1, 3, value), std::runtime_error);   // front half: the first push throws, the block it took is dropped
    EXPECT_EQ(values(), expected);
    std::vector<Thrower> range = {Thrower(8), Thrower(9), Thrower(10)};
    Thrower::remaining = 1;
    EXPECT_THROW(dq.insert(dq.begin() + 4, range.begin(), range.end()), std::runtime_error);
    EXPECT_EQ(values(), expected);
    Thrower::remaining = 0;
    EXPECT_THROW(dq.emplace(dq.begin() + 2, 9), std::runtime_error);
    EXPECT_EQ(values(), expected);
    Thrower::remaining = 0;
    EXPECT_THROW(dq.resize(8, value), std::runtime_error);
    EXPECT_EQ(values(), expected);
    EXPECT_EQ(Thrower::live, 9);
    EXPECT_EQ(collector::get_live_object_count(), 2u);

    dq.insert(dq.begin() + 2, range.begin(), range.end());
    expected = {0, 1, 8, 9, 10, 2, 3, 4};
    EXPECT_EQ(values(), expected);
    EXPECT_EQ(Thrower::live, 12);

    Thrower::remaining = 3;
    EXPECT_THROW(sgcl::deque<Thrower>(5, value), std::runtime_error);
    EXPECT_EQ(Thrower::live, 12);
    Thrower::remaining = 2;
    EXPECT_THROW(sgcl::deque<Thrower>(range.begin(), range.end()), std::runtime_error);
    EXPECT_EQ(Thrower::live, 12);
    Thrower::remaining = 2;
    EXPECT_THROW({ sgcl::deque<Thrower> copy(dq); }, std::runtime_error);
    EXPECT_EQ(Thrower::live, 12);
    EXPECT_EQ(collector::get_live_object_count(), 3u);   // the insertion in the front half took a second block
    Thrower::remaining = -1;
    dq.clear();
    range.clear();
    EXPECT_EQ(Thrower::live, 1);
}

TEST(Deque_Test, EraseFunctions) {
    sgcl::deque<Int> dq({1, 2, 3, 2, 4, 2, 5});
    EXPECT_EQ(erase(dq, 2), 3u);
    EXPECT_EQ(Int::counter, 4u);
    std::vector<int> expected = {1, 3, 4, 5};
    EXPECT_EQ(to_vector(dq), expected);
    EXPECT_EQ(erase_if(dq, [](const Int& v) { return v > 3; }), 2u);
    EXPECT_EQ(Int::counter, 2u);
    expected = {1, 3};
    EXPECT_EQ(to_vector(dq), expected);
    EXPECT_EQ(erase(dq, 9), 0u);
    EXPECT_EQ(dq.size(), 2u);
}

// Random operations against std::deque, with the collector kicked now and
// then; eager destruction is checked through the instance counter.
TEST(Deque_Test, StressAgainstStdDeque) {
    std::mt19937 rng(7);
    sgcl::deque<Int> dq;
    std::deque<int> oracle;
    auto same = [&] {
        if (dq.size() != oracle.size() || Int::counter != oracle.size()) {
            return false;
        }
        return std::equal(dq.begin(), dq.end(), oracle.begin(), [](const Int& a, int b) { return a == b; });
    };
    off_frame([&] {
        for (int step = 0; step < 30000; ++step) {
            int op = rng() % 100;
            int value = int(rng() % 1000);
            size_t size = oracle.size();
            size_t pos = size ? rng() % size : 0;
            if (op < 15) {
                dq.push_back(value);
                oracle.push_back(value);
            } else if (op < 30) {
                dq.push_front(value);
                oracle.push_front(value);
            } else if (op < 40) {
                if (size) {
                    dq.pop_back();
                    oracle.pop_back();
                }
            } else if (op < 50) {
                if (size) {
                    dq.pop_front();
                    oracle.pop_front();
                }
            } else if (op < 60) {
                auto it = dq.insert(dq.begin() + pos, value);
                oracle.insert(oracle.begin() + pos, value);
                ASSERT_EQ(*it, value);
            } else if (op < 65) {
                size_t count = rng() % 5;
                dq.insert(dq.begin() + pos, count, value);
                oracle.insert(oracle.begin() + pos, count, value);
            } else if (op < 75) {
                if (size) {
                    auto it = dq.erase(dq.begin() + pos);
                    auto oit = oracle.erase(oracle.begin() + pos);
                    ASSERT_EQ(it - dq.begin(), oit - oracle.begin());
                }
            } else if (op < 80) {
                size_t last = pos + rng() % 4;
                last = std::min(last, size);
                dq.erase(dq.begin() + pos, dq.begin() + last);
                oracle.erase(oracle.begin() + pos, oracle.begin() + last);
            } else if (op < 90) {
                if (size) {
                    ASSERT_EQ(dq[pos], oracle[pos]);
                    ASSERT_EQ(dq.at(pos), oracle.at(pos));
                }
            } else if (op < 93) {
                collector::force_collect();
            } else if (op < 96) {
                if (size) {
                    ASSERT_EQ(dq.front(), oracle.front());
                    ASSERT_EQ(dq.back(), oracle.back());
                }
            } else {
                ASSERT_EQ(dq.size(), oracle.size());
                ASSERT_EQ(dq.empty(), oracle.empty());
            }
            if (step % 500 == 0) {
                ASSERT_TRUE(same()) << "step " << step;
            }
        }
    });
    if (::testing::Test::HasFatalFailure()) {
        return;
    }
    ASSERT_TRUE(same());
    off_frame([&] {   // the blocks the copy and the clears touch must not linger in this frame
        sgcl::deque<Int> copy(dq);
        ASSERT_TRUE(std::equal(copy.begin(), copy.end(), dq.begin(), dq.end(), [](const Int& a, const Int& b) { return int(a) == int(b); }));
        dq.clear();
        EXPECT_EQ(Int::counter, oracle.size());
        copy.clear();
    });
    EXPECT_EQ(Int::counter, 0u);
    EXPECT_EQ(collector::get_live_object_count(), 0u);
}

// The review's fixes: the operations that form an iterator on a deque
// without a map, erase(end()), a fill insertion of an element of the deque
namespace {
    struct Page {
        char bytes[4096];   // one element per block
    };
}

TEST(Deque_Test, OperationsOnAnEmptyDeque) {
    sgcl::deque<int> d;
    EXPECT_EQ(d.erase(d.begin(), d.end()), d.end());
    EXPECT_EQ(d.erase(d.end()), d.end());
    EXPECT_EQ(d.erase(d.begin()), d.end());   // begin() is end()
    std::vector<int> none;
    EXPECT_EQ(d.insert(d.begin(), none.begin(), none.end()), d.begin());
    EXPECT_EQ(d.insert(d.end(), 0, 7), d.begin());
    EXPECT_EQ(d.insert(d.begin(), {}), d.begin());
    EXPECT_EQ(std::erase_if(d, [](int) { return true; }), 0u);
    EXPECT_EQ(std::erase(d, 1), 0u);
    EXPECT_TRUE(d.empty());
    d.assign({1, 2, 3});
    d.clear();   // the map let go: the same again
    EXPECT_EQ(d.erase(d.begin(), d.end()), d.end());
    EXPECT_EQ(d.insert(d.begin(), 0, 7), d.begin());
    EXPECT_EQ(std::erase_if(d, [](int) { return true; }), 0u);
    d = {1, 2};
    EXPECT_EQ(d.erase(d.end()), d.end());   // a no-op on a deque with elements
    EXPECT_EQ(d.size(), 2u);
    d.pop_front();
    d.pop_front();   // emptied by pops: the map stays
    EXPECT_EQ(d.erase(d.end()), d.end());
    EXPECT_EQ(d.insert(d.begin(), none.begin(), none.end()), d.end());
    EXPECT_TRUE(d.empty());
}

// `it += 0` and `it -= 0` on the begin() of a deque that never held
// anything read no entry of the map it does not have (found by
// tests/containers/fuzz/containers_fuzz.cpp: std::advance(begin(), 0)
// read through a null map)
TEST(Deque_Test, ArithmeticOnTheIteratorOfANeverAllocatedDeque) {
    sgcl::deque<int> d;
    auto it = d.begin();
    it += 0;
    EXPECT_EQ(it, d.end());
    it -= 0;
    EXPECT_EQ(it, d.end());
    std::advance(it, 0);
    EXPECT_EQ(d.begin() + 0, d.end());
    EXPECT_EQ(d.end() - 0, d.begin());
    d.insert(it, 1);
    EXPECT_EQ(d.size(), 1u);
    EXPECT_EQ(d.front(), 1);
    const sgcl::deque<int> c;
    auto ci = c.begin();
    ci += 0;
    EXPECT_EQ(ci, c.end());
}

TEST(Deque_Test, EraseEndWithOneElementPerBlock) {
    sgcl::deque<Page> big;
    EXPECT_EQ(big.erase(big.end()), big.end());
    for (int i = 0; i < 3; ++i) {
        big.emplace_back().bytes[0] = char('a' + i);   // the end reaches the end of the map
    }
    EXPECT_EQ(big.erase(big.end()), big.end());   // forms no iterator past the end, which would read past the map
    EXPECT_EQ(big.size(), 3u);
    EXPECT_EQ(big.erase(big.begin())->bytes[0], 'b');
    EXPECT_EQ(big.erase(big.begin(), big.end()), big.end());
    EXPECT_TRUE(big.empty());
    EXPECT_EQ(big.erase(big.end()), big.end());
}

TEST(Deque_Test, FillInsertOfAnElementOfTheDeque) {
    sgcl::deque<std::string> s = {"a", "b", "c"};
    s.insert(s.begin(), 2, s.back());   // the front half: the value copied first
    std::vector<std::string> expected = {"c", "c", "a", "b", "c"};
    EXPECT_EQ(std::vector<std::string>(s.begin(), s.end()), expected);
    s.insert(s.end(), 2, s.front());
    expected = {"c", "c", "a", "b", "c", "c", "c"};
    EXPECT_EQ(std::vector<std::string>(s.begin(), s.end()), expected);
    s.insert(s.begin() + 3, 2, s[2]);   // the middle: rotated after the pushes
    expected = {"c", "c", "a", "a", "a", "b", "c", "c", "c"};
    EXPECT_EQ(std::vector<std::string>(s.begin(), s.end()), expected);
    std::string outside = "z";
    s.insert(s.begin() + 1, 1, outside);   // not an element: no copy before the pushes
    EXPECT_EQ(s[1], "z");
    EXPECT_EQ(s.size(), 10u);
}

// A range of forward-only iterators inserted at the front is pushed at the
// front, as one of any other kind is: the elements there keep their
// places, so references to them stay valid (std's deque keeps them)
TEST(Deque_Test, AFrontInsertOfAForwardRangeKeepsTheReferences) {
    sgcl::deque<int> dq = {1, 2, 3};
    int* first = &dq[0];
    int* last = &dq[2];
    std::forward_list<int> forward = {7, 8, 9};
    auto it = dq.insert(dq.begin(), forward.begin(), forward.end());
    EXPECT_EQ(it, dq.begin());
    EXPECT_EQ(to_vector(dq), (std::vector<int>{7, 8, 9, 1, 2, 3}));
    EXPECT_EQ(&dq[3], first);
    EXPECT_EQ(&dq[5], last);
    std::forward_list<int> more = {5, 6};
    it = dq.insert(dq.begin() + 1, more.begin(), more.end());   // the front half: pushed at the front, rotated
    EXPECT_EQ(*it, 5);
    EXPECT_EQ(to_vector(dq), (std::vector<int>{7, 5, 6, 8, 9, 1, 2, 3}));
}

// A deque is made from a pair of iterators without naming its element type
TEST(Deque_Test, DeducedFromAPairOfIterators) {
    std::list<int> source = {1, 2, 3};
    sgcl::deque dq(source.begin(), source.end());
    static_assert(std::is_same_v<decltype(dq), sgcl::deque<int>>);
    EXPECT_EQ(dq.size(), 3u);
}

// A count or a size past max_size() is length_error before anything is
// built, as std's
TEST(Deque_Test, ACountPastMaxSizeIsLengthError) {
    sgcl::deque<int> dq = {1, 2};
    size_t too_many = dq.max_size() + size_t(1);
    EXPECT_THROW(dq.resize(too_many), sgcl::length_error);
    EXPECT_THROW(dq.resize(too_many, 7), sgcl::length_error);
    EXPECT_THROW(dq.insert(dq.begin(), too_many, 7), sgcl::length_error);
    EXPECT_THROW(dq.assign(too_many, 7), sgcl::length_error);
    EXPECT_THROW({ sgcl::deque<int> built(too_many, 7); }, sgcl::length_error);
    EXPECT_THROW({ sgcl::deque<int> built(too_many); }, sgcl::length_error);
    EXPECT_EQ(to_vector(dq), (std::vector<int>{1, 2}));
}

// A resize that throws leaves the deque as it was
TEST(Deque_Test, AResizeThatThrowsLeavesTheDeque) {
    sgcl::deque<Thrower> things;
    things.emplace_back(1);
    things.emplace_back(2);
    Thrower::remaining = 3;   // the third copy throws
    EXPECT_THROW(things.resize(6, Thrower(9)), std::runtime_error);
    Thrower::remaining = -1;
    EXPECT_EQ(things.size(), 2u);
    EXPECT_EQ(things[1].value, 2);
}

// at() names the function, as vector's does
TEST(Deque_Test, AtNamesItself) {
    sgcl::deque<int> dq = {1};
    try {
        (void)dq.at(1);
        ADD_FAILURE();
    } catch (const sgcl::out_of_range& e) {
        EXPECT_STREQ(e.what(), "sgcl::deque::at");
    }
}

// Boundaries (DESIGN 408)

// A count past max_size() beside the elements there is length_error, the
// deque unchanged (SIZE_MAX, and one past with two held); at and
// operator[] at the ends; a count within max_size() that no memory holds
// ends the program at the push the heap refuses
TEST(Deque_Test, CountsAtTheLimits) {
    sgcl::deque<int> d = {1, 2};
    EXPECT_EQ(d.max_size(), size_t(PTRDIFF_MAX));
    EXPECT_THROW(d.insert(d.end(), d.max_size() - 1, 7), sgcl::length_error);
    EXPECT_THROW(d.insert(d.begin() + 1, SIZE_MAX, 7), sgcl::length_error);
    EXPECT_THROW(d.resize(SIZE_MAX), sgcl::length_error);
    EXPECT_THROW(d.assign(SIZE_MAX, 7), sgcl::length_error);
    EXPECT_EQ(to_vector(d), (std::vector<int>{1, 2}));
    EXPECT_THROW(d.at(2), std::out_of_range);
    EXPECT_THROW(d.at(SIZE_MAX), std::out_of_range);
    EXPECT_EQ(d.at(1), 2);
}

TEST(Deque_Test, ACountNoMemoryHoldsEnds) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // a forked child may not allocate managed memory (os.h)
    auto resize = [] {
        collector::set_memory_limit(collector::get_committed_memory() + (size_t(64) << 20));   // refused at 64 MB more
        sgcl::deque<int> d;
        d.resize(d.max_size());
    };
    EXPECT_DEATH(resize(), "sgcl: out of managed memory");
}

namespace {
    // Every member on an empty deque without a map (default or moved from)
    template<class T>
    void expect_deque_works_empty(sgcl::deque<T>& d, const T& value) {
        EXPECT_TRUE(d.empty());
        EXPECT_EQ(d.size(), 0u);
        EXPECT_EQ(d.begin(), d.end());
        EXPECT_EQ(d.rbegin(), d.rend());
        EXPECT_THROW(d.at(0), std::out_of_range);
        EXPECT_EQ(d.erase(d.begin(), d.end()), d.end());
        EXPECT_EQ(d.erase(d.end()), d.end());
        EXPECT_EQ(sgcl::erase(d, value), 0u);
        EXPECT_TRUE(d == sgcl::deque<T>());
        EXPECT_FALSE(d < sgcl::deque<T>());
        d.shrink_to_fit();
        d.clear();
        d.resize(0, value);
        d.assign(0, value);
        sgcl::deque<T> copy(d);
        EXPECT_TRUE(copy.empty());
        sgcl::deque<T> other = {value};
        d.swap(other);
        d.swap(other);
        EXPECT_TRUE(d.empty());
        d.push_front(value);
        d.push_back(value);
        EXPECT_EQ(d.size(), 2u);
        d.pop_back();
        d.pop_front();
        EXPECT_TRUE(d.empty());
    }
}

TEST(Deque_Test, MovedFromAndDefaultWorkAsEmpty) {
    sgcl::deque<std::string> d = {"a", "b"};
    sgcl::deque<std::string> to(std::move(d));
    EXPECT_EQ(to.size(), 2u);
    expect_deque_works_empty(d, std::string("x"));
    sgcl::deque<std::string> assigned = {"c"};
    assigned = std::move(to);
    EXPECT_EQ(assigned.size(), 2u);
    expect_deque_works_empty(to, std::string("y"));
    sgcl::deque<int> none(0);
    expect_deque_works_empty(none, 1);
    sgcl::deque<int> none_of(0, 3);
    expect_deque_works_empty(none_of, 1);
}

// The deque on both sides: a copy and a move assignment to itself and swap
// with itself keep its elements where they are
TEST(Deque_Test, ADequeOnBothSidesKeepsItself) {
    sgcl::deque<std::string> d;
    for (int i = 0; i < 300; ++i) {   // several blocks
        d.push_back(std::to_string(i));
    }
    const auto before = d;
    auto* first = &d.front();
    auto& self = d;
    d = self;
    EXPECT_EQ(d, before);
    EXPECT_EQ(&d.front(), first);
    d = std::move(self);
    EXPECT_EQ(d, before);
    EXPECT_EQ(&d.front(), first);
    d.swap(self);
    swap(d, self);
    EXPECT_EQ(d, before);
    EXPECT_EQ(&d.front(), first);
    EXPECT_TRUE(d == self);
}

// erase(d, value) with an element of d as the value: the elements moved
// over the one the value referred to and the rest were compared with what
// had been moved there. The element is now taken out of the comparison
// first, in any block, a move-only element too
TEST(Deque_Test, EraseOfAValueThatIsAnElement) {
    sgcl::deque<int> d = {1, 2, 1, 3, 1};
    EXPECT_EQ(sgcl::erase(d, d[0]), 3u);
    EXPECT_EQ(to_vector(d), (std::vector<int>{2, 3}));
    sgcl::deque<int> many;
    for (int i = 0; i < 3000; ++i) {   // blocks of 1024
        many.push_back(i % 3);
    }
    many.push_front(5);
    EXPECT_EQ(sgcl::erase(many, many[1500]), 1000u);   // 1500 - 1 = 1499, of the residue 2
    EXPECT_EQ(many.size(), 2001u);
    EXPECT_EQ(std::count(many.begin(), many.end(), 2), 0);
    sgcl::deque<std::unique_ptr<int>> u;
    u.push_back(nullptr);
    u.push_back(std::make_unique<int>(1));
    u.push_front(nullptr);
    EXPECT_EQ(sgcl::erase(u, u[1]), 2u);   // the null at the front and the one after it
    ASSERT_EQ(u.size(), 1u);
    EXPECT_EQ(*u[0], 1);
    sgcl::deque<std::string> one = {"only"};
    EXPECT_EQ(sgcl::erase(one, one.front()), 1u);
    EXPECT_TRUE(one.empty());
}

// The deque's own element as the argument: assign and resize of copies of
// an element, shrinking past it and growing past a block; emplace in the
// middle from an element moved out of the deque itself
TEST(Deque_Test, ItsOwnElementAsTheArgument) {
    sgcl::deque<std::string> d = {"a", "b", "long enough to live on the heap", "d"};
    d.assign(2, d[2]);   // the element is past the new size: popped after the copies
    EXPECT_EQ(std::vector<std::string>(d.begin(), d.end()), (std::vector<std::string>{"long enough to live on the heap", "long enough to live on the heap"}));
    d.assign(5, d[1]);
    EXPECT_EQ(d.size(), 5u);
    EXPECT_EQ(d[4], "long enough to live on the heap");
    d.resize(2000, d[3]);
    EXPECT_EQ(d[1999], "long enough to live on the heap");
    d.resize(1, d[1500]);
    EXPECT_EQ(d.size(), 1u);
    sgcl::deque<std::string> m = {"one", "two", "three", "four", "five"};
    m.emplace(m.begin() + 2, std::move(m[4]));
    EXPECT_EQ(m[2], "five");
    m.emplace(m.begin() + 4, std::move(m[0]));
    EXPECT_EQ(m[4], "one");
    EXPECT_EQ(m.size(), 7u);
}

namespace {
    struct WholeBlock {
        char bytes[5000] = {};
        int value = 0;

        WholeBlock() = default;

        WholeBlock(int v)
        : value(v) {
        }
    };
}

// One element a block (an element past 4096 bytes): one element pushed,
// inserted before, erased back to empty, at both ends
TEST(Deque_Test, OneElementABlock) {
    sgcl::deque<WholeBlock> d;
    d.emplace_back(1);
    d.emplace(d.begin(), 0);
    d.emplace(d.end(), 2);
    d.emplace(d.begin() + 1, 9);
    ASSERT_EQ(d.size(), 4u);
    EXPECT_EQ(d[0].value, 0);
    EXPECT_EQ(d[1].value, 9);
    EXPECT_EQ(d[3].value, 2);
    EXPECT_EQ(d.erase(d.begin() + 1), d.begin() + 1);
    EXPECT_EQ(d.erase(d.end() - 1), d.end());
    EXPECT_EQ(d.erase(d.begin()), d.begin());
    EXPECT_EQ(d.size(), 1u);
    EXPECT_EQ(d.front().value, 1);
    EXPECT_EQ(d.erase(d.begin(), d.end()), d.end());
    EXPECT_TRUE(d.empty());
    d.emplace_front(3);
    EXPECT_EQ(d.back().value, 3);
}

// The iterators and references as the page states them: the ends' pushes
// keep the references, also across a new map; an erasure or a pop at
// either end keeps the iterators to the other elements; swap keeps both,
// now into the other deque
TEST(Deque_Test, IteratorsAsThePageStatesThem) {
    sgcl::deque<int> d;
    for (int i = 0; i < 100; ++i) {
        d.push_back(i);
    }
    int* fifty = &d[50];
    for (int i = 0; i < 5000; ++i) {   // the map regrown at both ends
        d.push_back(i);
        d.push_front(-i);
    }
    EXPECT_EQ(*fifty, 50);
    d.insert(d.begin(), 3, 7);
    d.insert(d.end(), {8, 9});
    EXPECT_EQ(*fifty, 50);
    auto it = d.begin() + 5000;
    const int at_it = *it;
    d.erase(d.begin(), d.begin() + 2);
    d.pop_front();
    EXPECT_EQ(*it, at_it);
    d.erase(d.end() - 2, d.end());
    d.pop_back();
    EXPECT_EQ(*it, at_it);
    d.shrink_to_fit();
    EXPECT_EQ(*fifty, 50);
    sgcl::deque<int> other;
    auto first = d.begin();
    d.swap(other);
    EXPECT_EQ(first, other.begin());
    EXPECT_EQ(*fifty, 50);
}

// An element type equal to size_type: the helper taking an index and the one
// taking an element were one overload set, ambiguous for deque<size_t>, so
// push_back did not compile (found by sgcl/net/jsonrpc's deque<unsigned long>)
TEST(Deque_Test, ElementsOfTheIndexType) {
    sgcl::deque<size_t> d;
    d.push_back(size_t(2));
    d.push_front(size_t(1));
    EXPECT_EQ(d.emplace_back(size_t(4)), 4u);
    EXPECT_EQ(d.emplace_front(size_t(0)), 0u);
    auto it = d.insert(d.begin() + 3, size_t(3));
    EXPECT_EQ(*it, 3u);
    it = d.emplace(d.end(), size_t(5));
    EXPECT_EQ(*it, 5u);
    for (size_t i = 0; i < 2000; ++i) {   // through new blocks at both ends
        d.push_back(6 + i);
        d.push_front(size_t(0) - 1 - i);
    }
    d.erase(d.begin(), d.begin() + 2000);
    d.erase(d.begin() + 6, d.end());
    ASSERT_EQ(d.size(), 6u);
    for (size_t i = 0; i < d.size(); ++i) {
        EXPECT_EQ(d[i], i);
        EXPECT_EQ(d.at(i), i);
    }
    EXPECT_EQ(d.front(), 0u);
    EXPECT_EQ(d.back(), 5u);
    EXPECT_THROW((void)d.at(6), std::out_of_range);
}

// The destructor of a dying managed object reads its member deque, queue
// and stack (core README, The rules, 5: a member container may be read or
// cleared there, its elements intact until its own destructor destroys
// them). The blocks have no destroy function: the deque destroys its
// elements itself, in its destructor, after the owner's destructor body.
// On the old code each block destroyed its elements when the sweep reached
// it, in any order and on any helper: 13 925 of the 280 000 reads saw a
// destroyed element (coreaudit-core-2026-10-20, C1; DESIGN 668).
namespace {
    // An element that reads -1 once destroyed
    struct Marked {
        static inline std::atomic<long> alive = 0;
        int v = 1;

        Marked() noexcept {
            alive.fetch_add(1, std::memory_order_relaxed);
        }

        Marked(const Marked&) noexcept {
            alive.fetch_add(1, std::memory_order_relaxed);
        }

        Marked& operator=(const Marked&) = default;

        ~Marked() {
            v = -1;
            alive.fetch_sub(1, std::memory_order_relaxed);
        }
    };

    std::atomic<long> reads_seen = 0;
    std::atomic<long> reads_destroyed = 0;

    void read_marked(const Marked& e) noexcept {
        reads_seen.fetch_add(1, std::memory_order_relaxed);
        if (e.v != 1) {
            reads_destroyed.fetch_add(1, std::memory_order_relaxed);
        }
    }

    struct ReadsItsDeque {
        sgcl::deque<Marked> d;
        sgcl::queue<Marked> q;
        sgcl::stack<Marked> s;

        ~ReadsItsDeque() {
            for (auto& e : d) {
                read_marked(e);
            }
            if (!q.empty()) {
                read_marked(q.front());
                read_marked(q.back());
            }
            if (!s.empty()) {
                read_marked(s.top());
            }
        }
    };

    SGCL_NOINLINE void make_readers(int n) {
        for (int i = 0; i < n; ++i) {
            tracked_ptr<ReadsItsDeque> h = make_tracked<ReadsItsDeque>();
            for (int k = 0; k < 4; ++k) {
                h->d.emplace_back();
            }
            h->q.emplace();
            h->q.emplace();
            h->s.emplace();
        }
    }
}

TEST(Deque_Test, AMemberDequeIsIntactInItsOwnersDestructorInASweep) {
    reads_seen = 0;
    reads_destroyed = 0;
    long before = Marked::alive.load();
    for (int round = 0; round < 20; ++round) {
        make_readers(2000);
        collector::clear_stack(SIZE_MAX);
        collector::force_collect(true);
    }
    collector::force_collect(true);
    EXPECT_EQ(reads_seen.load(), 20 * 2000 * 7);
    EXPECT_EQ(reads_destroyed.load(), 0);
    EXPECT_EQ(Marked::alive.load(), before);
}

// A deque whose map and blocks are old (marked by earlier full cycles)
// moved into a young managed object that dies: the young cycle that sweeps
// the object destroys the elements, through the deque's destructor. On the
// old code the old blocks held them until the next full cycle (up to eight
// young cycles later): 3 elements alive after 3 young cycles; now none
// after the first.
namespace {
    struct OldDeque {
        sgcl::deque<Marked> d;
    };

    // Forced inline: the clearing runs from the caller's own frame, so the
    // words of its earlier calls below it are zeroed; a frame of its own
    // would keep those it never writes (DESIGN 1115, rules_lint W3)
    SGCL_ALWAYS_INLINE void full_cycles(collector::stepper& s, int n) {
        s.full(true);
        for (int i = 0; i < n; ++i) {
            collector::clear_stack(SIZE_MAX);
            s.finish_cycle();
        }
    }
}

TEST(Deque_Test, OldBlocksDieWithAYoungOwner) {
    long before = Marked::alive.load();
    collector::stepper s(false);
    full_cycles(s, 2);
    tracked_ptr<OldDeque> a;
    off_frame([&] {
        a = make_tracked<OldDeque>();
        for (int i = 0; i < 3; ++i) {
            a->d.emplace_back();
        }
    });
    full_cycles(s, 2);   // the holder, the map and the block old and marked
    s.full(false);       // young cycles from here
    off_frame([&] {
        tracked_ptr<OldDeque> b = make_tracked<OldDeque>();   // young
        b->d = std::move(a->d);                                // the old map and block move into it
    });                                                        // b dropped: garbage
    EXPECT_EQ(Marked::alive.load(), before + 3);
    for (int i = 0; i < 3 && Marked::alive.load() != before; ++i) {
        collector::clear_stack(SIZE_MAX);
        s.finish_cycle();
    }
    EXPECT_EQ(Marked::alive.load(), before);
    a = nullptr;
    full_cycles(s, 1);
}

// A cycle through a deque, a queue and a stack in a managed object: the
// elements point back at the object holding them; once the program lets
// go of it, a collection takes the object, the maps, the blocks and the
// elements (RULES section 11, point 10)
namespace {
    struct InCycle;

    struct Back {
        tracked_ptr<InCycle> owner;
        Int counted;
    };

    struct InCycle {
        sgcl::deque<Back> d;
        sgcl::queue<Back> q;
        sgcl::stack<Back> s;
    };

    SGCL_NOINLINE void make_cycle() {
        tracked_ptr<InCycle> h = make_tracked<InCycle>();
        for (int i = 0; i < 1000; ++i) {   // past a block: 4096 / sizeof(Back) elements each
            h->d.push_back(Back{h, Int(i)});
            h->d.push_front(Back{h, Int(-i)});
            h->q.push(Back{h, Int(i)});
            h->s.push(Back{h, Int(i)});
        }
    }
}

TEST(Deque_Test, ACycleThroughTheElementsIsCollected) {
    collector::force_collect(true);
    auto objects = collector::get_live_object_count();
    auto ints = Int::counter.load();
    make_cycle();
    collector::clear_stack(SIZE_MAX);
    collector::force_collect(true);
    EXPECT_EQ(collector::get_live_object_count(), objects);
    EXPECT_EQ(Int::counter.load(), ints);
}
