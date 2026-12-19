//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The concurrent sets as detail::ValueOps holds their elements for a walk
// that keeps one across the program's code (DESIGN 1511, 1514 Q7): each
// element with a word of its node; held_in answers whether the node is
// still in the set (an erasure marks it), and the element lives on with
// the node the word keeps (it dies with its node, by the collector). With
// more threads than cores changing the set while others walk it (RULES 7
// "Concurrent algorithms", DESIGN 1122): every element a walk is given is
// whole and in the set's order, and a node it holds answers held_in false
// once erased and true while it is in. The checked walk of a set
// (for_each_checked; DESIGN 1563) keeps a concurrent set's own iteration
// under the same load: every element there for the whole walk is given, once.
#include <tests/types.h>
#include <sgcl/concurrent/set.h>
#include <sgcl/concurrent/sorted_set.h>
#include <sgcl/core/detail/value_ops.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

namespace concurrent_value_ops_holds_test {
    using detail::ElementHold;
    using detail::ValueOps;

    struct held {
        vector<tracked_ptr<const void>> nodes;
        std::vector<const int64_t*> places;   // each kept alive by its node's word
        std::vector<int64_t> values;
    };

    template<class C>
    held nodes_of(const C& c) {
        held h;
        detail::value_ops<C>()->for_each_held(&c, &h, [](void* ctx, const void* e, const tracked_ptr<const void>& owner) {
            auto& out = *static_cast<held*>(ctx);
            out.nodes.push_back(owner);
            out.places.push_back(static_cast<const int64_t*>(e));
            out.values.push_back(*static_cast<const int64_t*>(e));
            return true;
        });
        return h;
    }

    template<class C>
    bool held_in(const C& c, const tracked_ptr<const void>& node) {
        return detail::value_ops<C>()->held_in(&c, node.get());
    }

    unsigned many_threads() {
        return 2 * std::max(1u, std::thread::hardware_concurrency());
    }
}

using namespace concurrent_value_ops_holds_test;

TEST(ConcurrentValueOpsHolds, TableKinds) {
    EXPECT_EQ(detail::value_ops<concurrent::sorted_set<int64_t>>()->element_hold, ElementHold::node);
    EXPECT_EQ(detail::value_ops<concurrent::set<int64_t>>()->element_hold, ElementHold::node);
    EXPECT_TRUE(detail::value_ops<concurrent::sorted_set<int64_t>>()->own_iteration);
    EXPECT_FALSE(detail::calls_program_of<concurrent::sorted_set<int64_t>>());
    static_assert(detail::HeldAccess::concurrent<concurrent::sorted_set<int64_t>>);
    static_assert(detail::HeldAccess::concurrent<concurrent::set<int64_t>>);
    // the table's mark (DESIGN 1568): a graph tool opens no node of a
    // concurrent container's element, which another thread may erase
    EXPECT_TRUE(detail::value_ops<concurrent::sorted_set<int64_t>>()->concurrent);
    EXPECT_TRUE(detail::value_ops<concurrent::set<int64_t>>()->concurrent);
    EXPECT_FALSE(detail::value_ops<concurrent::set<int64_t>>()->read_calls_program);
}

// An erased element: held_in false, its value still there under the word
// (the node and its element live while held), and after a full cycle too
template<class C>
void erase_held() {
    off_frame([] {
        C c;
        for (int64_t i = 0; i < 40; ++i) {
            c.insert(i * 7);
        }
        held h = nodes_of(c);
        ASSERT_EQ(h.nodes.size(), 40u);
        std::vector<int64_t> sorted = h.values;
        std::sort(sorted.begin(), sorted.end());
        for (size_t i = 0; i < 40; ++i) {
            EXPECT_EQ(sorted[i], int64_t(i) * 7);
            EXPECT_TRUE(held_in(c, h.nodes[i]));
        }
        for (size_t i = 0; i < 40; i += 3) {
            c.erase(h.values[i]);
        }
        collector::force_collect(true);
        for (size_t i = 0; i < 40; ++i) {
            EXPECT_EQ(held_in(c, h.nodes[i]), i % 3 != 0) << i;
            EXPECT_EQ(*h.places[i], h.values[i]) << i;   // erased or not, the element is whole under its node's word
        }
    });
}

TEST(ConcurrentValueOpsHolds, ErasedSortedSet) {
    erase_held<concurrent::sorted_set<int64_t>>();
}

TEST(ConcurrentValueOpsHolds, ErasedSet) {
    erase_held<concurrent::set<int64_t>>();
}

// Writers insert and erase while walkers take the elements with their node
// words and ask held_in of each: every element given is one a writer put
// (a multiple of 3), the sorted set's in strictly ascending order, and each
// read again after the walk is unchanged; a node of a key the writers never
// erase answers true throughout. The writers' keys lie in [0, 3 * 4096); key
// 0 is never erased
template<class C, bool Sorted>
void walk_while_changed() {
    C c;
    c.insert(int64_t(0));
    const unsigned threads = many_threads();
    const unsigned writers = threads / 2;
    const unsigned walkers = threads - writers;
    std::atomic<unsigned> writers_done{0};
    std::atomic<long> walks{0};
    std::atomic<long> bad{0};
    std::vector<std::thread> ts;
    for (unsigned w = 0; w < writers; ++w) {
        ts.emplace_back([&c, &writers_done, w] {
            uint64_t x = 0x9e3779b97f4a7c15ull * (w + 1);
            for (int i = 0; i < 20000; ++i) {
                x ^= x << 13;
                x ^= x >> 7;
                x ^= x << 17;
                const int64_t k = int64_t(1 + x % 4095) * 3;
                if (x & 1024) {
                    c.insert(k);
                } else {
                    c.erase(k);
                }
            }
            writers_done.fetch_add(1);
        });
    }
    for (unsigned r = 0; r < walkers; ++r) {
        ts.emplace_back([&c, &writers_done, &walks, &bad, writers] {
            do {
                held h = nodes_of(c);
                bool zero = false;
                for (size_t i = 0; i < h.values.size(); ++i) {
                    if (h.values[i] % 3 != 0 || h.values[i] < 0 || h.values[i] >= 3 * 4096) {
                        bad.fetch_add(1);
                    }
                    if constexpr (Sorted) {
                        if (i && h.values[i] <= h.values[i - 1]) {
                            bad.fetch_add(1);
                        }
                    }
                    zero |= h.values[i] == 0;
                }
                if (!zero) {
                    bad.fetch_add(1);
                }
                for (size_t i = 0; i < h.nodes.size(); ++i) {
                    const bool in = held_in(c, h.nodes[i]);
                    if (*h.places[i] != h.values[i] || (h.values[i] == 0 && !in)) {
                        bad.fetch_add(1);
                    }
                }
                walks.fetch_add(1);
            } while (writers_done.load() < writers);
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(bad.load(), 0);
    EXPECT_GE(walks.load(), long(walkers));
    // the end: every held node of an erased key answers false
    held h = nodes_of(c);
    for (size_t i = 0; i < h.values.size(); ++i) {
        if (h.values[i]) {
            c.erase(h.values[i]);
        }
    }
    for (size_t i = 0; i < h.values.size(); ++i) {
        EXPECT_EQ(held_in(c, h.nodes[i]), h.values[i] == 0) << h.values[i];
    }
}

TEST(ConcurrentValueOpsHolds, ManyThreadsSortedSet) {
    walk_while_changed<concurrent::sorted_set<int64_t>, true>();
}

TEST(ConcurrentValueOpsHolds, ManyThreadsSet) {
    walk_while_changed<concurrent::set<int64_t>, false>();
}

namespace concurrent_value_ops_holds_test {
    bool pass(void*) {
        return true;
    }

    // One checked walk: the values given, in the walk's order
    template<class C>
    std::vector<int64_t> checked_walk(const C& c) {
        std::vector<int64_t> got;
        detail::value_ops<C>()->for_each_checked(&c, &got, [](void* ctx, const void* e, const void*) {
            static_cast<std::vector<int64_t>*>(ctx)->push_back(*static_cast<const int64_t*>(e));
            return true;
        }, &pass, nullptr);
        return got;
    }

    template<class C>
    void put(C& c, int64_t k) {
        c.insert(k);
    }

    // Writers insert and erase keys in [3, 3 * 4095] while walkers walk with a
    // test: the keys 0 and 3 * 4096, the first and the last of the order,
    // are never erased and are given in every walk; every value given once,
    // a multiple of 3, ascending where the container is sorted
    template<class C, bool Sorted>
    void checked_walk_while_changed() {
        C c;
        constexpr int64_t Last = 3 * 4096;
        put(c, 0);
        put(c, Last);
        const unsigned threads = many_threads();
        const unsigned writers = threads / 2;
        const unsigned walkers = threads - writers;
        std::atomic<unsigned> writers_done{0};
        std::atomic<long> walks{0};
        std::atomic<long> bad{0};
        std::vector<std::thread> ts;
        for (unsigned w = 0; w < writers; ++w) {
            ts.emplace_back([&c, &writers_done, w] {
                uint64_t x = 0x9e3779b97f4a7c15ull * (w + 1);
                for (int i = 0; i < 20000; ++i) {
                    x ^= x << 13;
                    x ^= x >> 7;
                    x ^= x << 17;
                    const int64_t k = int64_t(1 + x % 4095) * 3;
                    if (x & 1024) {
                        put(c, k);
                    } else {
                        c.erase(k);
                    }
                }
                writers_done.fetch_add(1);
            });
        }
        for (unsigned r = 0; r < walkers; ++r) {
            ts.emplace_back([&c, &writers_done, &walks, &bad, writers] {
                do {
                    std::vector<int64_t> got = checked_walk(c);
                    bool first = false;
                    bool last = false;
                    for (size_t i = 0; i < got.size(); ++i) {
                        if (got[i] % 3 != 0 || got[i] < 0 || got[i] > Last) {
                            bad.fetch_add(1);
                        }
                        if constexpr (Sorted) {
                            if (i && got[i] <= got[i - 1]) {
                                bad.fetch_add(1);
                            }
                        }
                        first |= got[i] == 0;
                        last |= got[i] == Last;
                    }
                    std::sort(got.begin(), got.end());
                    if (!first || !last || std::adjacent_find(got.begin(), got.end()) != got.end()) {
                        bad.fetch_add(1);
                    }
                    walks.fetch_add(1);
                } while (writers_done.load() < writers);
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        EXPECT_EQ(bad.load(), 0);
        EXPECT_GE(walks.load(), long(walkers));
    }
}

TEST(ConcurrentValueOpsHolds, ManyThreadsCheckedSortedSet) {
    checked_walk_while_changed<concurrent::sorted_set<int64_t>, true>();
}

TEST(ConcurrentValueOpsHolds, ManyThreadsCheckedSet) {
    checked_walk_while_changed<concurrent::set<int64_t>, false>();
}

