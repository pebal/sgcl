//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The elements of the node containers (core/detail/slot.h): stored by value
// in a node of a type of its own per element type, destroyed by the
// container (erase, clear, its destructor, a node handle's end), never by
// the node, which the collector frees running nothing.
// - The pointer maps: the collector finds an element's tracked words
//   through the node type's map, so the targets of elements held in a
//   container live through cycles, and die once their elements are erased.
// - A container that dies in a sweep, inside a dead managed object,
//   destroys each of its elements once, though its nodes are garbage of
//   the same sweep (their memory stays until the sweep's end).
#include <tests/managed_pages.h>
#include <tests/types.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <type_traits>

namespace {
    struct Target {
        int v;

        explicit Target(int x)
        : v(x) {
            alive.fetch_add(1, std::memory_order_relaxed);
        }

        ~Target() {
            v = -1;
            alive.fetch_sub(1, std::memory_order_relaxed);
        }

        inline static std::atomic<int> alive = 0;
    };

    // An element whose only reference to its target is a tracked word in
    // the middle of plain data: the node type's map must hold its offset
    struct Holder {
        uint64_t before = 0x1234567890abcdefu;
        tracked_ptr<Target> target;
        uint64_t after = 0xfedcba0987654321u;
        int id = 0;

        Holder() = default;

        explicit Holder(int i)
        : target(make_tracked<Target>(i))
        , id(i) {
        }

        bool operator==(const Holder& o) const noexcept {
            return id == o.id;
        }
    };

    struct HolderHash {
        size_t operator()(const Holder& h) const noexcept {
            return size_t(h.id);
        }
    };

    struct HolderLess {
        bool operator()(const Holder& a, const Holder& b) const noexcept {
            return a.id < b.id;
        }
    };

    constexpr int N = 3000;

    // `fill` puts N holders in, `walk` calls f(holder) for every element,
    // `drop_half` erases the holders with an odd id, `clear` the rest
    template<class C, class Fill, class Walk, class DropHalf>
    void check_maps(Fill fill, Walk walk, DropHalf drop_half) {
        settle_heap();
        const int before = Target::alive.load();
        C c;
        off_frame([&] {
            fill(c);
        });
        settle_heap();
        EXPECT_EQ(Target::alive.load(), before + N);   // traced through the nodes: none collected
        off_frame([&] {
            long sum = 0;
            int count = 0;
            walk(c, [&](const Holder& h) {
                EXPECT_EQ(h.target->v, h.id);
                EXPECT_EQ(h.before, 0x1234567890abcdefu);
                EXPECT_EQ(h.after, 0xfedcba0987654321u);
                sum += h.id;
                ++count;
            });
            EXPECT_EQ(count, N);
            EXPECT_EQ(sum, long(N) * (N - 1) / 2);
        });
        off_frame([&] {
            drop_half(c);
        });
        settle_heap();
        EXPECT_EQ(Target::alive.load(), before + N / 2);   // the erased holders' targets collected
        off_frame([&] {
            c.clear();
        });
        settle_heap();
        EXPECT_EQ(Target::alive.load(), before);
    }

    const auto walk_all = [](auto& c, auto f) {
        for (auto& e : c) {
            if constexpr (requires { e.second; }) {
                f(e.second);
            } else {
                f(e);
            }
        }
    };
}

TEST(NodeElements, ListElementsAreTracedThroughTheirNodes) {
    check_maps<sgcl::list<Holder>>(
        [](auto& c) { for (int i = 0; i < N; ++i) c.emplace_back(i); },
        walk_all,
        [](auto& c) { c.remove_if([](const Holder& h) { return h.id % 2 == 1; }); });
}

TEST(NodeElements, ForwardListElementsAreTracedThroughTheirNodes) {
    check_maps<sgcl::forward_list<Holder>>(
        [](auto& c) { for (int i = 0; i < N; ++i) c.emplace_front(i); },
        walk_all,
        [](auto& c) { c.remove_if([](const Holder& h) { return h.id % 2 == 1; }); });
}

TEST(NodeElements, MapElementsAreTracedThroughTheirNodes) {
    check_maps<sgcl::map<int, Holder>>(
        [](auto& c) { for (int i = 0; i < N; ++i) c.try_emplace(i, i); },
        walk_all,
        [](auto& c) { for (int i = 1; i < N; i += 2) c.erase(i); });
}

TEST(NodeElements, OrderedMapElementsAreTracedThroughTheirNodes) {
    check_maps<sgcl::ordered_map<int, Holder>>(
        [](auto& c) { for (int i = 0; i < N; ++i) c.try_emplace(i, i); },
        walk_all,
        [](auto& c) { for (int i = 1; i < N; i += 2) c.erase(i); });
}

TEST(NodeElements, SetElementsAreTracedThroughTheirNodes) {
    check_maps<sgcl::set<Holder, HolderHash>>(
        [](auto& c) { for (int i = 0; i < N; ++i) c.emplace(i); },
        walk_all,
        [](auto& c) { erase_if(c, [](const Holder& h) { return h.id % 2 == 1; }); });
}

TEST(NodeElements, SortedMapElementsAreTracedThroughTheirNodes) {
    check_maps<sgcl::sorted_map<int, Holder>>(
        [](auto& c) { for (int i = 0; i < N; ++i) c.try_emplace(i, i); },
        walk_all,
        [](auto& c) { for (int i = 1; i < N; i += 2) c.erase(i); });
}

TEST(NodeElements, SortedSetElementsAreTracedThroughTheirNodes) {
    check_maps<sgcl::sorted_set<Holder, HolderLess>>(
        [](auto& c) { for (int i = 0; i < N; ++i) c.emplace(i); },
        walk_all,
        [](auto& c) { std::erase_if(c, [](const Holder& h) { return h.id % 2 == 1; }); });
}

namespace {
    struct Counted {
        static constexpr uint64_t Live = 0x5ca1ab1e0ddba11u;
        static constexpr uint64_t Dead = 0xdeadbeefdeadbeefu;

        uint64_t word = Live;
        int id = 0;

        explicit Counted(int i)
        : id(i) {
        }

        Counted(const Counted& o)
        : id(o.id) {
        }

        ~Counted() {
            if (word != Live) {
                bad.fetch_add(1, std::memory_order_relaxed);   // destroyed twice, or its memory taken
            }
            word = Dead;
            destroyed.fetch_add(1, std::memory_order_relaxed);
        }

        bool operator==(const Counted& o) const noexcept {
            return id == o.id;
        }

        bool operator<(const Counted& o) const noexcept {
            return id < o.id;
        }

        inline static std::atomic<int> destroyed = 0;
        inline static std::atomic<int> bad = 0;
    };

    struct CountedHash {
        size_t operator()(const Counted& c) const noexcept {
            return size_t(c.id);
        }
    };

    template<class C>
    struct Owner {
        C c;
        typename C::node_type handle;
    };

    template<class C>
    struct OwnerOf {
        C c;
    };

    // Rounds of a managed object holding a container of n elements (and,
    // for the maps and sets, a node handle with one more), dropped: the
    // sweep runs the object's destructor, the container's destroys each
    // element once, its nodes garbage of the same sweep (no destroy
    // function: nothing runs on them, their memory stays until the sweep's
    // end), in whatever order the sweep reaches the object and the nodes.
}

namespace {
    template<class C, class Fill>
    void dies_in_a_sweep_counted(Fill fill) {
        constexpr int Rounds = 20;
        constexpr int Each = 500;
        settle_heap();
        Counted::bad = 0;
        for (int r = 0; r < Rounds; ++r) {
            int made = 0;
            off_frame([&] {
                if constexpr (requires { typename C::node_type; }) {
                    tracked_ptr<Owner<C>> o = make_tracked<Owner<C>>();
                    fill(o->c, Each + 1);
                    o->handle = o->c.extract(o->c.begin());
                    made = Each + 1;
                } else {
                    tracked_ptr<OwnerOf<C>> o = make_tracked<OwnerOf<C>>();
                    fill(o->c, Each);
                    made = Each;
                }
                Counted::destroyed = 0;   // the temporaries of filling are not counted
            });
            settle_heap();
            EXPECT_EQ(Counted::destroyed.load(), made) << "round " << r;
        }
        EXPECT_EQ(Counted::bad.load(), 0);
    }

    const auto fill_back = [](auto& c, int n) { for (int i = 0; i < n; ++i) c.emplace_back(i); };
    const auto fill_front = [](auto& c, int n) { for (int i = 0; i < n; ++i) c.emplace_front(i); };
    const auto fill_keyed = [](auto& c, int n) { for (int i = 0; i < n; ++i) c.try_emplace(i, i); };
    const auto fill_set = [](auto& c, int n) { for (int i = 0; i < n; ++i) c.emplace(i); };
}

TEST(NodeElements, AListDyingInASweepDestroysEachElementOnce) {
    dies_in_a_sweep_counted<sgcl::list<Counted>>(fill_back);
}

TEST(NodeElements, AForwardListDyingInASweepDestroysEachElementOnce) {
    dies_in_a_sweep_counted<sgcl::forward_list<Counted>>(fill_front);
}

TEST(NodeElements, AMapDyingInASweepDestroysEachElementOnce) {
    dies_in_a_sweep_counted<sgcl::map<int, Counted>>(fill_keyed);
}

TEST(NodeElements, AnOrderedMapDyingInASweepDestroysEachElementOnce) {
    dies_in_a_sweep_counted<sgcl::ordered_map<int, Counted>>(fill_keyed);
}

TEST(NodeElements, ASetDyingInASweepDestroysEachElementOnce) {
    dies_in_a_sweep_counted<sgcl::set<Counted, CountedHash>>(fill_set);
}

TEST(NodeElements, ASortedMapDyingInASweepDestroysEachElementOnce) {
    dies_in_a_sweep_counted<sgcl::sorted_map<int, Counted>>(fill_keyed);
}

TEST(NodeElements, ASortedSetDyingInASweepDestroysEachElementOnce) {
    dies_in_a_sweep_counted<sgcl::sorted_set<Counted>>(fill_set);
}

// A constructor that throws runs no destructor: the tree's header and the
// ordered table's sentinel, which have none of their own either (slot.h),
// are let go of by the constructor's catch with their links nulled (a dead
// header's or sentinel's pointer words are null; of the library's nodes a
// forward_list's alone is left with its link naming its own slot: maker.h,
// _init), not relinked to themselves by clear(). Probed on the slots their types take again: the
// failed copies' headers interleaved with kept ones, so that the pages
// stay the type's (tests/managed_pages.h: probe_slots).
namespace {
    struct ThrowOn {
        int v;

        explicit ThrowOn(int x) noexcept
        : v(x) {
        }

        ThrowOn(const ThrowOn& o)
        : v(o.v) {
            if (countdown > 0 && --countdown == 0) {
                throw std::runtime_error("copy");
            }
        }

        bool operator==(const ThrowOn& o) const noexcept {
            return v == o.v;
        }

        bool operator<(const ThrowOn& o) const noexcept {
            return v < o.v;
        }

        inline static int countdown = 0;
    };

    // The node an end() iterator holds (one raw pointer): the header of a
    // tree, the sentinel of an ordered table
    template<class It>
    const void* end_node(const It& it) noexcept {
        static_assert(sizeof(It) == sizeof(void*) && std::is_trivially_copyable_v<It>);
        const void* p;
        std::memcpy(&p, &it, sizeof(p));
        return p;
    }

    template<class Head, class C, class Fail>
    slot_probe::Probed probe_failed_heads(std::vector<size_t> words, Fail fail) {
        constexpr size_t N = 2 * (config::page_size / sizeof(Head));
        C source;
        for (int i = 0; i < 3; ++i) {
            source.try_emplace(i, i);
        }
        sgcl::vector<C> kept;
        slot_probe::PageSet pages;
        off_frame([&] {
            for (size_t i = 0; i < N; ++i) {
                if (i % 4 == 0) {   // a quarter kept: the pages end more than half free
                    auto& k = kept.emplace_back();
                    k.try_emplace(0, 0);
                    pages.add(end_node(k.end()));
                }
                ThrowOn::countdown = 2;   // the second element's copy throws
                EXPECT_THROW(fail(source), std::runtime_error);
            }
            ThrowOn::countdown = 0;
        });
        collector::clear_stack();
        for (int i = 0; i < 3; ++i) {
            collector::force_collect(true);
        }
        auto r = slot_probe::probe_slots<Head>(2 * N, pages, std::move(words));
        EXPECT_EQ(kept.size(), (N + 3) / 4);
        return r;
    }
}

TEST(NodeElements, AThrowingTreeConstructorLetsItsHeaderGoWithNullLinks) {
    using Map = sgcl::sorted_map<int, ThrowOn>;
    using Head = sgcl::detail::RbHeader;
    slot_probe::Shape<Head> shape;
    auto words = shape.offsets({&shape->parent, &shape->left, &shape->right});
    auto copied = probe_failed_heads<Head, Map>(words, [](const Map& m) { Map copy(m); });
    auto ranged = probe_failed_heads<Head, Map>(words, [](const Map& m) { Map copy(m.begin(), m.end()); });
    for (auto [name, r] : {std::pair{"copy", copied}, {"range", ranged}}) {
        EXPECT_GT(r.reused, 0u) << name;
        EXPECT_EQ(r.nonzero, 0u) << name << ": of " << r.reused << " reused slots";
    }
}

TEST(NodeElements, AThrowingOrderedTableCopyLetsItsSentinelGoWithNullLinks) {
    using Map = sgcl::ordered_map<int, ThrowOn>;
    using Head = sgcl::detail::HashSentinel<sgcl::detail::OrderedHashNodeBase>;
    slot_probe::Shape<Head> shape;
    auto words = shape.offsets({&shape->next, &shape->before, &shape->after});
    auto copied = probe_failed_heads<Head, Map>(words, [](const Map& m) { Map copy(m); });
    EXPECT_GT(copied.reused, 0u);
    EXPECT_EQ(copied.nonzero, 0u) << "of " << copied.reused << " reused slots";
}
