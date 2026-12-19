//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Values nested through containers, destroyed on a small stack (DESIGN 584,
// 545/549): a container destroys its elements at once, and an element
// holding a container destroys that one's inside its own destructor, so a
// value 10 000 levels deep took 10 000 levels of frames (~1 MB in Release
// through sets, past a 512 KB thread). Past a nesting depth the storage
// goes to the thread's work list, run before the outermost destruction
// returns: every destructor runs, on the same thread, before the value's
// scope ends.
#include <sgcl/core/collector.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/flat_set.h>
#include <sgcl/core/forward_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/ordered_map.h>
#include <sgcl/core/set.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/vector.h>
#include <tests/common/small_stack.h>

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <ranges>
#include <type_traits>
#include <utility>

namespace {
    constexpr size_t Deep = 10000;
    constexpr size_t SmallStack = 128 * 1024;

    std::atomic<size_t> destroyed{0};

    // A level: a value and its children in a container of C. A moved-from
    // level (v = -1) is not counted
    template<template<class> class C>
    struct Nest {
        int32_t v = 0;
        C<Nest> kids;

        Nest() = default;

        Nest(Nest&& o) noexcept
        : v(o.v)
        , kids(std::move(o.kids)) {
            o.v = -1;
        }

        Nest& operator=(Nest&& o) noexcept {
            v = o.v;
            kids = std::move(o.kids);
            o.v = -1;
            return *this;
        }

        ~Nest() {
            if (v >= 0) {
                destroyed.fetch_add(1, std::memory_order_relaxed);
            }
        }

        bool operator<(const Nest& o) const noexcept {
            return v < o.v;
        }

        bool operator==(const Nest& o) const noexcept {
            return v == o.v;
        }
    };

    struct ByV {
        template<class T>
        size_t operator()(const T& x) const noexcept {
            return size_t(x.v);
        }
    };

    // The element type of list, forward_list and deque must be complete
    // where the container is declared (a node holds a Slot of it, a block
    // is sized by it), unlike std's: a level holds its children through
    // one of vectors
    template<class T> using ListOf = sgcl::list<sgcl::vector<T>>;
    template<class T> using ForwardListOf = sgcl::forward_list<sgcl::vector<T>>;
    template<class T> using VectorOf = sgcl::vector<T>;
    template<class T> using DequeOf = sgcl::deque<sgcl::vector<T>>;
    template<class T> using DynamicArrayOf = sgcl::dynamic_array<T>;
    template<class T> using SortedSetOf = sgcl::sorted_set<T>;
    template<class T> using SortedMapOf = sgcl::sorted_map<int32_t, T>;
    template<class T> using SetOf = sgcl::set<T, ByV>;
    template<class T> using MapOf = sgcl::map<int32_t, T>;
    template<class T> using OrderedMapOf = sgcl::ordered_map<int32_t, T>;
    template<class T> using FlatSetOf = sgcl::flat_set<T>;

    // Builds a value Deep levels deep from the bottom (each level made with
    // the one below as its only child, a loop) and destroys it, all on a
    // thread of `stack` bytes; every level's destructor ran once when the
    // value's scope ended
    template<class N, class Add>
    void destroy_deep_on(size_t stack, Add add) {
        small_stack::on_stack([&] {
            {
                N t;
                for (int32_t i = 1; i <= int32_t(Deep); ++i) {
                    N up;
                    up.v = i;
                    add(up.kids, std::move(t), i);
                    t = std::move(up);
                }
                destroyed = 0;
            }
            EXPECT_EQ(destroyed.load(), Deep + 1);
        }, stack);
    }

    // The same value cleared below its root: every level but the root
    // destroyed when clear() returns, the container usable after it
    template<class N, class Add>
    void clear_deep_on(size_t stack, Add add) {
        small_stack::on_stack([&] {
            N t;
            for (int32_t i = 1; i <= int32_t(Deep); ++i) {
                N up;
                up.v = i;
                add(up.kids, std::move(t), i);
                t = std::move(up);
            }
            destroyed = 0;
            t.kids.clear();
            EXPECT_EQ(destroyed.load(), Deep);
            EXPECT_TRUE(t.kids.empty());
            add(t.kids, N(), 0);
            EXPECT_EQ(std::ranges::distance(t.kids), 1);
        }, stack);
    }

    const auto push_back = [](auto& kids, auto&& n, int32_t) { kids.push_back(std::move(n)); };
    const auto into_list = [](auto& kids, auto&& n, int32_t) { kids.emplace_back().push_back(std::move(n)); };
    const auto into_forward_list = [](auto& kids, auto&& n, int32_t) { kids.emplace_front().push_back(std::move(n)); };
    const auto insert = [](auto& kids, auto&& n, int32_t) { kids.insert(std::move(n)); };
    const auto emplace_keyed = [](auto& kids, auto&& n, int32_t i) { kids.emplace(i, std::move(n)); };
    const auto one_element = [](auto& kids, auto&& n, int32_t) {
        std::remove_reference_t<decltype(kids)> a(1);
        a[0] = std::move(n);
        kids = std::move(a);
    };
}

TEST(NestedDestroy, ListTenThousandDeepOnA128KBStack) {
    destroy_deep_on<Nest<ListOf>>(SmallStack, into_list);
}

TEST(NestedDestroy, ForwardListTenThousandDeepOnA128KBStack) {
    destroy_deep_on<Nest<ForwardListOf>>(SmallStack, into_forward_list);
}

TEST(NestedDestroy, VectorTenThousandDeepOnA128KBStack) {
    destroy_deep_on<Nest<VectorOf>>(SmallStack, push_back);
}

TEST(NestedDestroy, DequeTenThousandDeepOnA128KBStack) {
    destroy_deep_on<Nest<DequeOf>>(SmallStack, into_list);
}

TEST(NestedDestroy, DynamicArrayTenThousandDeepOnA128KBStack) {
    destroy_deep_on<Nest<DynamicArrayOf>>(SmallStack, one_element);
}

TEST(NestedDestroy, SortedSetTenThousandDeepOnA128KBStack) {
    destroy_deep_on<Nest<SortedSetOf>>(SmallStack, insert);
}

TEST(NestedDestroy, SortedMapTenThousandDeepOnA128KBStack) {
    destroy_deep_on<Nest<SortedMapOf>>(SmallStack, emplace_keyed);
}

TEST(NestedDestroy, SetTenThousandDeepOnA128KBStack) {
    destroy_deep_on<Nest<SetOf>>(SmallStack, insert);
}

TEST(NestedDestroy, MapTenThousandDeepOnA128KBStack) {
    destroy_deep_on<Nest<MapOf>>(SmallStack, emplace_keyed);
}

TEST(NestedDestroy, OrderedMapTenThousandDeepOnA128KBStack) {
    destroy_deep_on<Nest<OrderedMapOf>>(SmallStack, emplace_keyed);
}

TEST(NestedDestroy, FlatSetTenThousandDeepOnA128KBStack) {
    destroy_deep_on<Nest<FlatSetOf>>(SmallStack, insert);
}

// The thread of an async worker or a std::thread on macOS
TEST(NestedDestroy, EveryKindTenThousandDeepOnA512KBStack) {
    destroy_deep_on<Nest<ListOf>>(small_stack::Default, into_list);
    destroy_deep_on<Nest<VectorOf>>(small_stack::Default, push_back);
    destroy_deep_on<Nest<SortedSetOf>>(small_stack::Default, insert);
    destroy_deep_on<Nest<MapOf>>(small_stack::Default, emplace_keyed);
    destroy_deep_on<Nest<DequeOf>>(small_stack::Default, into_list);
}

TEST(NestedDestroy, ClearOfTenThousandLevelsOnA128KBStack) {
    clear_deep_on<Nest<ListOf>>(SmallStack, into_list);
    clear_deep_on<Nest<ForwardListOf>>(SmallStack, into_forward_list);
    clear_deep_on<Nest<VectorOf>>(SmallStack, push_back);
    clear_deep_on<Nest<DequeOf>>(SmallStack, into_list);
    clear_deep_on<Nest<SortedSetOf>>(SmallStack, insert);
    clear_deep_on<Nest<SetOf>>(SmallStack, insert);
    clear_deep_on<Nest<OrderedMapOf>>(SmallStack, emplace_keyed);
}

// Levels of different kinds in turn (a list in a vector in a set in a map),
// each kind's storage handed over by the others' destructions
namespace {
    struct Mixed {
        int32_t v = 0;
        sgcl::vector<sgcl::list<sgcl::sorted_map<int32_t, Mixed>>> kids;

        Mixed() = default;

        Mixed(Mixed&& o) noexcept
        : v(o.v)
        , kids(std::move(o.kids)) {
            o.v = -1;
        }

        Mixed& operator=(Mixed&& o) noexcept {
            v = o.v;
            kids = std::move(o.kids);
            o.v = -1;
            return *this;
        }

        ~Mixed() {
            if (v >= 0) {
                destroyed.fetch_add(1, std::memory_order_relaxed);
            }
        }
    };
}

TEST(NestedDestroy, KindsInTurnTenThousandDeepOnA128KBStack) {
    small_stack::on_stack([&] {
        {
            Mixed t;
            for (int32_t i = 1; i <= int32_t(Deep); ++i) {
                Mixed up;
                up.v = i;
                up.kids.emplace_back();
                up.kids.back().emplace_back();
                up.kids.back().back().emplace(i, std::move(t));
                t = std::move(up);
            }
            destroyed = 0;
        }
        EXPECT_EQ(destroyed.load(), Deep + 1);
    }, SmallStack);
}

// A wide level past the depth: 40 levels, then 2 000 children each 40
// levels deep; the work list takes the siblings as they come
TEST(NestedDestroy, AWideLevelPastTheDepthOnA128KBStack) {
    using N = Nest<VectorOf>;
    small_stack::on_stack([&] {
        size_t made = 0;
        {
            N root;
            N* at = &root;
            ++made;
            for (int32_t i = 0; i < 40; ++i, ++made) {
                at = &at->kids.emplace_back();
                at->v = i;
            }
            for (int32_t c = 0; c < 2000; ++c) {
                N* down = &at->kids.emplace_back();
                down->v = c;
                ++made;
                for (int32_t i = 0; i < 40; ++i, ++made) {
                    down = &down->kids.emplace_back();
                    down->v = i;
                }
            }
            destroyed = 0;
        }
        EXPECT_EQ(destroyed.load(), made);
    }, SmallStack);
}

// Below the depth nothing changes: a level's children die inside its
// destructor, before it returns
TEST(NestedDestroy, ShallowNestingDestroysInsideTheHoldersDestructor) {
    struct Level {
        sgcl::vector<Level> kids;
        size_t* log;
        size_t depth;

        Level(size_t* l, size_t d)
        : log(l)
        , depth(d) {
        }

        ~Level() {
            kids.clear();
            // every level below this one is gone by now
            EXPECT_EQ(*log, depth);
            ++*log;
        }
    };
    size_t log = 0;
    {
        Level root(&log, 8);
        Level* at = &root;
        for (size_t d = 7; d < 8; --d) {
            at = &at->kids.emplace_back(&log, d);
        }
    }
    EXPECT_EQ(log, 9u);
}

// A value nested through vectors held only by garbage: the collector's
// sweep runs the destructor of the managed object holding it, on the
// collector's thread or a helper (a std::thread: 512 KB on macOS), and the
// vectors past the depth hand their buffers to that thread's work list as
// a mutator's would (the sweep never overlaps marking: the list needs no
// root there). Every level destroyed once by the end of the collections.
namespace {
    template<class N>
    struct Garbage {
        N value;
    };

    template<class N, class Add>
    SGCL_NOINLINE void make_deep_garbage(Add add) {
        sgcl::tracked_ptr<Garbage<N>> g = sgcl::make_tracked<Garbage<N>>();
        N t;
        for (int32_t i = 1; i <= int32_t(Deep); ++i) {
            N up;
            up.v = i;
            add(up.kids, std::move(t), i);
            t = std::move(up);
        }
        g->value = std::move(t);
        destroyed = 0;
    }

    template<class N, class Add>
    void collect_deep_garbage(Add add) {
        make_deep_garbage<N>(add);
        for (int i = 0; i < 4 && destroyed.load() != Deep + 1; ++i) {
            sgcl::collector::force_collect(true);
        }
        EXPECT_EQ(destroyed.load(), Deep + 1);
    }
}

TEST(NestedDestroy, VectorTenThousandDeepInGarbageDestroyedInTheSweep) {
    collect_deep_garbage<Nest<VectorOf>>(push_back);
}

TEST(NestedDestroy, DynamicArrayTenThousandDeepInGarbageDestroyedInTheSweep) {
    collect_deep_garbage<Nest<DynamicArrayOf>>(one_element);
}

// The same through the node containers: the sweep runs the destructor of
// the dead object, each container destroys its elements (its nodes may be
// garbage of the same sweep: no destroy function, their memory kept until
// the sweep's end, core/detail/slot.h), and past the depth hands its nodes
// to the thread's work list with the words moved without the barrier
TEST(NestedDestroy, ListTenThousandDeepInGarbageDestroyedInTheSweep) {
    collect_deep_garbage<Nest<ListOf>>(into_list);
}

TEST(NestedDestroy, ForwardListTenThousandDeepInGarbageDestroyedInTheSweep) {
    collect_deep_garbage<Nest<ForwardListOf>>(into_forward_list);
}

TEST(NestedDestroy, SortedSetTenThousandDeepInGarbageDestroyedInTheSweep) {
    collect_deep_garbage<Nest<SortedSetOf>>(insert);
}

TEST(NestedDestroy, SortedMapTenThousandDeepInGarbageDestroyedInTheSweep) {
    collect_deep_garbage<Nest<SortedMapOf>>(emplace_keyed);
}

TEST(NestedDestroy, SetTenThousandDeepInGarbageDestroyedInTheSweep) {
    collect_deep_garbage<Nest<SetOf>>(insert);
}

TEST(NestedDestroy, MapTenThousandDeepInGarbageDestroyedInTheSweep) {
    collect_deep_garbage<Nest<MapOf>>(emplace_keyed);
}

TEST(NestedDestroy, OrderedMapTenThousandDeepInGarbageDestroyedInTheSweep) {
    collect_deep_garbage<Nest<OrderedMapOf>>(emplace_keyed);
}

// A deque destroys its elements in a sweep as the node containers do (its
// blocks have no destroy function and stay as they are until the sweep's
// end), and past the depth hands its map to the work list, the word moved
// without the barrier
TEST(NestedDestroy, DequeTenThousandDeepInGarbageDestroyedInTheSweep) {
    collect_deep_garbage<Nest<DequeOf>>(into_list);
}
