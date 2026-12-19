//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// expiry_queue: a list of the expired alone (DESIGN 1407, 1410). watch()
// makes a node of the queue's own per watched object and lets go of it; the
// collector keeps a watching node while the queue's container lives and, in
// the cycle that sweeps the object, after that cycle's weak cells are
// settled, publishes it into the container's list (collector.cpp:
// _publish_expired); pop() and drain() hand the published nodes out as
// expired weak pointers, oldest first.
//
// The expected values: what DESIGN 1407 and 1410 state of the form (the dead
// alone, each once, first in first out by cycle, a published key equal to
// every expired weak pointer of its object and to no living one, the
// publication before the sweep, nothing called when the queue is gone) and
// the collector's counts of the nodes (collector::statistics:
// expiry_watching, expiry_published).
#include <tests/common/memory_meter.h>
#include <tests/common/sanitizer_slowdown.h>
#include <tests/types.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/detail/expiry_list.h>
#include <sgcl/core/detail/expiry_node.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/expiry_queue.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_map.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/core/weak_set.h>
#include <src/core/detail/collector.h>   // the engine's collector, the library's own header

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace {
    constexpr uintptr_t Bit63 = uintptr_t(1) << 63;
    constexpr uintptr_t Bit62 = uintptr_t(1) << 62;
    constexpr uint64_t Magic = 0x4558505155455545ull;   // "EXPQUEUE"

    std::atomic<long> alive{0};

    struct Item {
        uint64_t magic = Magic;
        long id;

        explicit Item(long id) noexcept
        : id(id) {
            alive.fetch_add(1, std::memory_order_relaxed);
        }

        ~Item() {
            *(volatile uint64_t*)&magic = 0;
            alive.fetch_sub(1, std::memory_order_relaxed);
        }
    };

    template<class T>
    uintptr_t raw_word(const weak_ptr<T>& w) noexcept {
        static_assert(sizeof(weak_ptr<T>) == sizeof(void*));
        auto cell = *reinterpret_cast<const detail::WeakCell* const*>(&w);
        return cell ? (uintptr_t)cell->target.load(std::memory_order_seq_cst) : 0;
    }

    size_t published() noexcept {
        return collector::get_statistics().expiry_published;
    }

    size_t watching() noexcept {
        return collector::get_statistics().expiry_watching;
    }

    // The queue's container, its first member (white box)
    template<class T>
    detail::ExpiryList* container_of(const expiry_queue<T>& queue) noexcept {
        return *reinterpret_cast<detail::ExpiryList* const*>(&queue);
    }

    // n items made, watched by the queue and weakly remembered, each also a
    // key of a weak_map and of a plain map keyed by a weak pointer made
    // again from it (every one a cell of its own); every `keep`-th kept.
    // The weak_map watches each item in a queue of its own too (DESIGN
    // 1411): the counts of nodes watching and published are twice the
    // queue's, and an entry the queue's key comes to erase may be gone
    // already, erased by the map's own key in an earlier call
    struct World {
        expiry_queue<Item> queue;
        vector<tracked_ptr<Item>> kept;
        vector<weak_ptr<Item>> weak;     // at the item's id
        weak_map<Item, long> table;
        map<weak_ptr<Item>, long> plain;
    };

    // Two full cycles of a collector that runs only when stepped: no cycle
    // of its own comes between a test's steps
    SGCL_ALWAYS_INLINE void settle(collector::stepper& st) {
        st.helpers(0);
        st.full(true);
        collector::clear_stack(SIZE_MAX);
        st.finish_cycle();
        collector::clear_stack(SIZE_MAX);
        st.finish_cycle();
    }

    SGCL_NOINLINE void fill(World& w, long first, long n, long keep_every) {
        for (long i = first; i < first + n; ++i) {
            tracked_ptr<Item> item = make_tracked<Item>(i);
            w.weak.push_back(item);
            w.table.emplace(item, i);
            w.plain.try_emplace(weak_ptr<Item>(item), i);
            w.queue.watch(item);
            if (keep_every && i % keep_every == 0) {
                w.kept.push_back(item);
            }
        }
    }

    // which remembered weak pointer equals w
    long id_of(World& world, const weak_ptr<Item>& w) {
        for (size_t i = 0; i < world.weak.size(); ++i) {
            if (world.weak[i] == w) {
                return (long)i;
            }
        }
        return -1;
    }

    SGCL_NOINLINE void drop(World& w, long first, long n) {
        for (long i = first; i < first + n; ++i) {
            w.kept[(size_t)i] = nullptr;
        }
    }

    SGCL_NOINLINE void drain_ids(World& w, std::vector<long>& out) {
        w.queue.drain([&](const weak_ptr<Item>& x) { out.push_back(id_of(w, x)); });
    }

    // The node a weak pointer handed out holds: its word names the node's
    // cell, the node's second word (expiry_node.h, its static_assert of the
    // offset; white box)
    template<class T>
    uintptr_t node_of(const weak_ptr<T>& w) noexcept {
        auto cell = *reinterpret_cast<const detail::WeakCell* const*>(&w);
        return (uintptr_t)cell - sizeof(void*);
    }

    // drain_ids, and the address and the page of each node handed out, read
    // while the weak pointer holds it
    SGCL_NOINLINE void drain_ids_and_nodes(World& w, std::vector<long>& out, std::vector<uintptr_t>& nodes,
                                           std::vector<const void*>& pages) {
        w.queue.drain([&](const weak_ptr<Item>& x) {
            out.push_back(id_of(w, x));
            nodes.push_back(node_of(x));
            pages.push_back(detail::Page::page_of((const void*)node_of(x)));
        });
    }

    // The array rule of weak_ptr: no array type, bounded or not
    template<class T>
    concept queue_of = requires { typename expiry_queue<T>; };

    struct Base1 {
        long one = 1;
    };

    struct Base2 {
        long two = 2;
    };

    struct Both : Base1, Base2 {
        Item item{-7};
    };
}

static_assert(queue_of<Item>);
static_assert(queue_of<const Item>);
static_assert(queue_of<void>);
static_assert(queue_of<Base2>);
static_assert(!queue_of<int[]>, "an expiry_queue of an array type is refused, as weak_ptr refuses it");
static_assert(!queue_of<int[3]>);
static_assert(!queue_of<Item[]>);
static_assert(!std::is_copy_constructible_v<expiry_queue<Item>>);
static_assert(!std::is_copy_assignable_v<expiry_queue<Item>>);
static_assert(std::is_nothrow_move_constructible_v<expiry_queue<Item>>);
static_assert(std::is_nothrow_move_assignable_v<expiry_queue<Item>>);
static_assert(std::is_nothrow_default_constructible_v<expiry_queue<Item>>);
static_assert(std::is_same_v<expiry_queue<Item>::weak_type, weak_ptr<Item>>);
static_assert(std::is_same_v<expiry_queue<const Item>::element_type, const Item>);

// The dead alone are handed out, each once; what is handed out is expired,
// locks null, equals the dead object's other weak pointers and erases its
// entries of a weak_map and of a plain map of weak pointers; a living
// object's key is never handed out.
TEST(ExpiryQueue_Tests, HandsOutTheDeadAloneEachOnce) {
    constexpr long N = 3000;
    collector::stepper st;
    settle(st);
    tracked_ptr<World> world = make_tracked<World>();
    off_frame([&] { fill(*world, 0, N, 3); });
    EXPECT_TRUE(world->queue.empty());            // no cycle has found anything
    off_frame([&] { EXPECT_TRUE(world->queue.pop() == nullptr); });
    auto before = published();
    settle(st);
    EXPECT_EQ(published() - before, 2 * (size_t)(N - (N + 2) / 3));   // the queue's and the weak_map's
    EXPECT_FALSE(world->queue.empty());
    std::vector<int> seen(N, 0);
    long handed = 0;
    off_frame([&] {
        for (;;) {
            auto w = world->queue.pop();
            if (w == nullptr) {
                break;
            }
            ++handed;
            ASSERT_TRUE(w.expired());
            ASSERT_TRUE(w.lock() == nullptr);
            ASSERT_EQ(raw_word(w) & (Bit62 | Bit63), Bit62);
            long id = -1;
            for (long i = 0; i < N; ++i) {
                if (world->weak[(size_t)i] == w) {
                    ASSERT_EQ(id, -1) << "two remembered weak pointers equal one handed out";
                    id = i;
                }
            }
            ASSERT_GE(id, 0);
            ASSERT_NE(id % 3, 0) << "a kept item was handed out";
            ++seen[(size_t)id];
            ASSERT_TRUE(world->weak[(size_t)id].expired());
            ASSERT_EQ(std::hash<weak_ptr<Item>>()(w), std::hash<weak_ptr<Item>>()(world->weak[(size_t)id]));
            ASSERT_LE(world->table.erase(w), 1u);   // 0 when the map's own key came first
            ASSERT_EQ(world->table.erase(w), 0u);
            ASSERT_EQ(world->plain.erase(w), 1u);
        }
    });
    for (long i = 0; i < N; ++i) {
        EXPECT_EQ(seen[(size_t)i], i % 3 == 0 ? 0 : 1) << i;
    }
    EXPECT_EQ(handed, N - (N + 2) / 3);
    EXPECT_EQ(world->table.size(), (size_t)((N + 2) / 3));   // exact with no sweep: the living alone
    EXPECT_EQ(world->plain.size(), (size_t)((N + 2) / 3));
    EXPECT_TRUE(world->queue.empty());
    // the kept die later: handed out then, and only then
    world->kept.clear();
    settle(st);
    long late = 0;
    off_frame([&] {
        late = (long)world->queue.drain([&](const weak_ptr<Item>& w) {
            EXPECT_TRUE(w.expired());
            EXPECT_LE(world->table.erase(w), 1u);
            EXPECT_EQ(world->plain.erase(w), 1u);
        });
    });
    EXPECT_EQ(late, (N + 2) / 3);
    EXPECT_EQ(world->table.size(), 0u);
    EXPECT_EQ(world->plain.size(), 0u);
    EXPECT_EQ(alive.load(), 0);
}

// First in, first out: what a cycle publishes is linked behind what an
// earlier cycle published and nobody took. Inside one cycle the order is the
// nodes' order in memory, as the page says (expiry_queue/README.md, "the
// objects of one cycle in the order of their nodes in memory, which is not
// the order of watch()"): the walk takes the pages of the nodes' type one by
// one and each page's slots upwards (collector.cpp: _publish_expired), so
// the nodes of one cycle come a page at a time, each page once, its nodes at
// rising addresses. That is the order of watch() only where watch() took
// fresh slots in turn: where the slots are ones earlier nodes freed (the
// repeated pass, after the weak containers' tests had freed nodes of the
// type: 2026-12-15, DESIGN 1665) watch() takes them in the order the pages
// give them back, and the order of watch() is not kept.
TEST(ExpiryQueue_Tests, KeepsTheOrderOfPublicationAcrossCycles) {
    constexpr long N = 500;
    collector::stepper st;
    settle(st);
    tracked_ptr<World> world = make_tracked<World>();
    off_frame([&] { fill(*world, 0, N, 1); });          // all kept
    auto before = published();
    for (int batch = 0; batch < 3; ++batch) {             // three batches die in three cycles, nothing taken in between
        off_frame([&] {
            for (long i = batch; i < N; i += 3) {
                world->kept[(size_t)i] = nullptr;
            }
        });
        settle(st);
    }
    EXPECT_EQ(published() - before, 2 * (size_t)N);   // the queue's and the weak_map's
    std::vector<long> order;
    std::vector<uintptr_t> nodes;
    std::vector<const void*> pages;
    off_frame([&] { drain_ids_and_nodes(*world, order, nodes, pages); });
    ASSERT_EQ(order.size(), (size_t)N);
    ASSERT_EQ(nodes.size(), (size_t)N);
    size_t at = 0;
    size_t out_of_watch_order = 0;
    for (int batch = 0; batch < 3; ++batch) {
        size_t first = at;
        std::vector<long> expected;
        for (long i = batch; i < N; i += 3, ++at) {
            ASSERT_EQ(order[at] % 3, batch) << "at " << at;
            expected.push_back(i);
        }
        // the cycle's objects, each once
        std::vector<long> got(order.begin() + (ptrdiff_t)first, order.begin() + (ptrdiff_t)at);
        std::sort(got.begin(), got.end());
        EXPECT_EQ(got, expected) << "batch " << batch;
        // in the order of their nodes in memory: a page at a time, each
        // page once, its nodes at rising addresses
        std::vector<const void*> done;
        for (size_t k = first; k < at; ++k) {
            bool same_page = k > first && pages[k] == pages[k - 1];
            if (same_page) {
                EXPECT_LT(nodes[k - 1], nodes[k]) << "batch " << batch << " at " << k;
            } else {
                EXPECT_EQ(std::find(done.begin(), done.end(), pages[k]), done.end())
                    << "batch " << batch << " at " << k << ": a page met again";
                done.push_back(pages[k]);
            }
            if (k > first && order[k] < order[k - 1]) {
                ++out_of_watch_order;
            }
        }
    }
    std::printf("[ expiry ] the order inside a cycle: %zu of %zu objects handed out before one watched earlier\n",
                out_of_watch_order, (size_t)N);
}

// A watching node is kept while the queue's container lives, read once a
// cycle; when the queue is gone, its container and its watching nodes go with
// the next cycle that finds the container unreachable, whatever the watched
// objects do; nothing is published for them, nothing called.
TEST(ExpiryQueue_Tests, AQueueThatIsGoneFreesItsContainerAndItsWatchingNodes) {
    constexpr long N = 2000;
    settle_heap();
    auto base_watching = watching();
    tracked_ptr<World> world = make_tracked<World>();
    off_frame([&] { fill(*world, 0, N, 1); });          // all kept: nothing expires
    settle_heap();
    EXPECT_EQ(watching(), base_watching + 2 * N);       // the queue's and the weak_map's
    auto before = published();
    weak_ptr<detail::ExpiryList> container;
    off_frame([&] {
        container = tracked_ptr<detail::ExpiryList>(container_of(world->queue));
        world->queue = expiry_queue<Item>();            // the queue replaced: its container is unreachable, the items live on
    });
    settle_heap();
    EXPECT_TRUE(container.expired()) << "the container of a queue that is gone stays";
    EXPECT_EQ(watching(), base_watching + N) << "the watching nodes of a queue that is gone are still read";   // the weak_map's alone
    EXPECT_EQ(published(), before);
    EXPECT_EQ(alive.load(), N);
    EXPECT_TRUE(world->queue.empty());
    world = nullptr;
    settle_heap();
    EXPECT_EQ(alive.load(), 0);
    EXPECT_EQ(published(), before);
}

// A weak pointer handed out holds its own node and no other: the link is
// cleared before it leaves. Kept in a managed object across cycles, the
// queue gone, it stays expired and equal to the dead key.
TEST(ExpiryQueue_Tests, AWeakPointerHandedOutIsKeptAsAnyWeakPointer) {
    constexpr long N = 64;
    tracked_ptr<World> world = make_tracked<World>();
    off_frame([&] { fill(*world, 0, N, 0); });
    settle_heap();
    struct Kept {
        vector<weak_ptr<Item>> handed;
    };
    tracked_ptr<Kept> kept = make_tracked<Kept>();
    off_frame([&] {
        world->queue.drain([&](const weak_ptr<Item>& w) {
            kept->handed.push_back(w);
        });
    });
    ASSERT_EQ(kept->handed.size(), (size_t)N);
    off_frame([&] {
        for (auto& w : kept->handed) {
            auto node = (const detail::ExpiryNode*)((const char*)*reinterpret_cast<const detail::WeakCell* const*>(&w) - sizeof(void*));
            ASSERT_EQ(node->link.load(), nullptr);
        }
    });
    world->queue = expiry_queue<Item>();
    settle_heap();
    off_frame([&] {
        size_t equal = 0;
        for (auto& w : kept->handed) {
            ASSERT_TRUE(w.expired());
            ASSERT_EQ(raw_word(w) & (Bit62 | Bit63), Bit62);
            for (long i = 0; i < N; ++i) {
                equal += world->weak[(size_t)i] == w;
            }
        }
        EXPECT_EQ(equal, (size_t)N);
    });
}

// A default-constructed queue is empty and hands out nothing. A move takes
// the container and what was taken from it; the source is a new empty queue
// that works as one. A self-move changes nothing. clear() drops every
// observation and what was taken and not handed out.
TEST(ExpiryQueue_Tests, DefaultMoveAndClear) {
    constexpr long N = 100;
    tracked_ptr<World> world = make_tracked<World>();
    off_frame([&] {
        EXPECT_TRUE(world->queue.empty());
        EXPECT_TRUE(world->queue.pop() == nullptr);
        EXPECT_EQ(world->queue.drain([](const weak_ptr<Item>&) { ADD_FAILURE(); }), 0u);
        world->queue.clear();
        EXPECT_TRUE(world->queue.empty());
    });
    off_frame([&] { fill(*world, 0, N, 0); });
    settle_heap();
    struct Two {
        expiry_queue<Item> a, b;
    };
    tracked_ptr<Two> two = make_tracked<Two>();
    off_frame([&] {
        EXPECT_FALSE(world->queue.pop() == nullptr);          // one handed out, the rest taken and waiting
        two->a = std::move(world->queue);
        EXPECT_TRUE(world->queue.empty());
        EXPECT_TRUE(world->queue.pop() == nullptr);
        auto& self = two->a;
        two->a = std::move(self);
        EXPECT_FALSE(two->a.empty());
        two->b = expiry_queue<Item>(std::move(two->a));
        EXPECT_TRUE(two->a.empty());
        EXPECT_EQ(two->b.drain([](const weak_ptr<Item>&) {}), (size_t)(N - 1));
        fill(*world, N, 10, 0);                              // the moved-from queue works as a new one
    });
    settle_heap();
    off_frame([&] {
        EXPECT_EQ(world->queue.drain([](const weak_ptr<Item>&) {}), 10u);
        fill(*world, 2 * N, 10, 0);
    });
    settle_heap();
    off_frame([&] {
        EXPECT_FALSE(world->queue.pop() == nullptr);          // taken: nine wait under the queue's own pointer
        world->queue.clear();
        EXPECT_TRUE(world->queue.empty());
        EXPECT_TRUE(world->queue.pop() == nullptr);
        fill(*world, 3 * N, 4, 0);                            // the cleared queue watches again
    });
    settle_heap();
    off_frame([&] { EXPECT_EQ(world->queue.drain([](const weak_ptr<Item>&) {}), 4u); });
    EXPECT_TRUE(world->queue.empty());
    EXPECT_EQ(alive.load(), 0);
}

// A null pointer makes no node and nothing is ever handed out for it.
TEST(ExpiryQueue_Tests, ANullPointerMakesNoNode) {
    settle_heap();
    auto base_watching = watching();
    auto before = published();
    expiry_queue<Item> queue;
    off_frame([&] {
        queue.watch(tracked_ptr<Item>());
        queue.watch(nullptr);
    });
    settle_heap();
    EXPECT_EQ(watching(), base_watching);
    EXPECT_EQ(published(), before);
    EXPECT_TRUE(queue.empty());
    EXPECT_TRUE(queue.pop() == nullptr);
}

// Two queues and a weak set watch the same objects: each queue hands each
// dead object out once per watch(), and every key erases the one entry
// between them.
TEST(ExpiryQueue_Tests, AnObjectWatchedTwiceAndInTwoQueues) {
    constexpr long N = 400;
    struct Three {
        expiry_queue<Item> a, b;
        weak_set<Item> set;
        vector<tracked_ptr<Item>> kept;
    };
    tracked_ptr<Three> t = make_tracked<Three>();
    off_frame([&] {
        for (long i = 0; i < N; ++i) {
            tracked_ptr<Item> item = make_tracked<Item>(i);
            t->a.watch(item);
            t->b.watch(item);
            t->b.watch(item);       // twice in one queue: two nodes, handed out twice
            t->set.insert(item);
            if (i % 2) {
                t->kept.push_back(item);
            }
        }
    });
    settle_heap();
    size_t erased = 0, a = 0, b = 0;
    off_frame([&] {
        a = t->a.drain([&](const weak_ptr<Item>& w) { erased += t->set.erase(w); });
        b = t->b.drain([&](const weak_ptr<Item>& w) { erased += t->set.erase(w); });
    });
    EXPECT_EQ(a, (size_t)N / 2);
    EXPECT_EQ(b, (size_t)N);
    EXPECT_LE(erased, (size_t)N / 2);       // the set's own keys erase some first (DESIGN 1411)
    EXPECT_EQ(t->set.size(), (size_t)N / 2);
}

// A base that is not the object's first: the node addresses the base, as a
// weak pointer to it does, and the key handed out equals that weak pointer.
TEST(ExpiryQueue_Tests, AnObjectWatchedThroughABaseThatIsNotItsFirst) {
    struct Held {
        expiry_queue<Base2> queue;
        weak_ptr<Base2> weak;
        weak_ptr<Both> whole;
    };
    settle_heap();
    tracked_ptr<Held> h = make_tracked<Held>();
    auto start = alive.load();
    off_frame([&] {
        tracked_ptr<Both> object = make_tracked<Both>();
        tracked_ptr<Base2> base = object;
        ASSERT_NE((void*)base.get(), (void*)object.get());
        h->weak = base;
        h->whole = object;
        h->queue.watch(object);                 // the derived pointer converts at the call
    });
    settle_heap();
    EXPECT_EQ(alive.load(), start);
    off_frame([&] {
        auto w = h->queue.pop();
        ASSERT_FALSE(w == nullptr);
        EXPECT_TRUE(w.expired());
        EXPECT_TRUE(w == h->weak);
        EXPECT_TRUE(h->queue.pop() == nullptr);
    });
}

// An exception of f leaves drain(): the weak pointer f was given was handed
// out, the rest wait for the next drain(). f may watch, pop and drain.
TEST(ExpiryQueue_Tests, AFunctionThatThrowsOrCallsTheQueue) {
    tracked_ptr<World> world = make_tracked<World>();
    off_frame([&] { fill(*world, 0, 6, 0); });
    settle_heap();
    int calls = 0;
    off_frame([&] {
        EXPECT_THROW(world->queue.drain([&](const weak_ptr<Item>&) {
            if (++calls == 2) {
                throw std::runtime_error("f");
            }
        }), std::runtime_error);
    });
    EXPECT_EQ(calls, 2);
    EXPECT_FALSE(world->queue.empty());
    size_t inner = 0, outer = 0;
    long popped = -1;
    off_frame([&] {
        outer = world->queue.drain([&](const weak_ptr<Item>& w) {
            EXPECT_TRUE(w.expired());
            if (popped < 0) {
                popped = id_of(*world, world->queue.pop());   // the next one, handed out by the inner pop
                inner = world->queue.drain([](const weak_ptr<Item>&) {});   // and the rest
                tracked_ptr<Item> late = make_tracked<Item>(100);
                world->weak.push_back(late);
                world->queue.watch(late);                          // a watch from f
            }
        });
    });
    EXPECT_EQ(outer, 1u);
    EXPECT_GE(popped, 0);
    EXPECT_EQ(inner, 2u);
    settle_heap();
    std::vector<long> ids;
    off_frame([&] { drain_ids(*world, ids); });
    EXPECT_EQ(ids, (std::vector<long>{6}));   // the object f watched, at its place in weak
    EXPECT_EQ(alive.load(), 0);
}

// Finding F2 of package 1381's review in the new form: the publication stands
// before the sweep, so a function may run before the object's destructor
// (the pages say so).
TEST(ExpiryQueue_Tests, TheFunctionMayRunBeforeTheObjectsDestructor) {
    using phase = collector::stepper::phase;
    collector::stepper st;
    settle(st);
    tracked_ptr<World> world = make_tracked<World>();
    off_frame([&] { fill(*world, 0, 8, 0); });   // none kept
    auto before = alive.load();
    collector::clear_stack(SIZE_MAX);
    ASSERT_EQ(st.advance_to(phase::marked), phase::marked);   // published, not swept
    long destroyed_when_called = -1;
    size_t n = 0;
    off_frame([&] {
        n = world->queue.drain([&](const weak_ptr<Item>& w) {
            EXPECT_TRUE(w.expired());
            EXPECT_TRUE(w.lock() == nullptr);
            if (destroyed_when_called < 0) {
                destroyed_when_called = before - alive.load();
            }
        });
    });
    EXPECT_EQ(n, 8u);
    EXPECT_EQ(destroyed_when_called, 0) << "the function ran after the destructor: the test does not place it before";
    EXPECT_EQ(alive.load(), before);
    st.finish_cycle();
    EXPECT_EQ(alive.load(), before - 8);
}

// The address word of a node is never traced: it leaves the type's pointer
// map at the first trace of a node, and the link stays.
TEST(ExpiryQueue_Tests, TheAddressWordLeavesThePointerMapAndTheLinkStays) {
    constexpr long N = 50;
    tracked_ptr<World> world = make_tracked<World>();
    off_frame([&] { fill(*world, 0, N, 0); });
    settle_heap();                                  // published: the container's trace follows the chain
    collector::force_collect(true);
    auto& map = detail::TypeInfo<detail::ExpiryNode>::child_pointers();
    EXPECT_EQ(map.word(0) & 3, 1u);                 // the link (word 0) in, the cell's word (word 1) out
    size_t n = 0;
    off_frame([&] { n = world->queue.drain([](const weak_ptr<Item>&) {}); });
    EXPECT_EQ(n, (size_t)N);                        // the chain was held by the container through the full cycles
}

// An object watched while a cycle runs: its node is made after the cycle's
// registration, so that cycle's walk does not read it, and watch() gives the
// object the state a copy of its pointer gives (expiry_queue.h: watch). The
// object survives the cycle although its last pointer goes before the stacks
// are scanned, and the next cycle, which finds it unreachable, publishes it.
TEST(ExpiryQueue_Tests, AnObjectWatchedWhileACycleRunsSurvivesItAndIsPublishedByTheNext) {
    using phase = collector::stepper::phase;
    collector::stepper st;
    st.helpers(0);
    collector::clear_stack(SIZE_MAX);
    st.finish_cycle();
    st.finish_cycle();
    struct Late {
        expiry_queue<Item> queue;
        tracked_ptr<Item> strong;
        weak_ptr<Item> weak;
    };
    tracked_ptr<Late> late = make_tracked<Late>();
    auto before = alive.load();
    off_frame([&] {
        late->strong = make_tracked<Item>(7);
        late->weak = late->strong;
    });
    collector::clear_stack(SIZE_MAX);
    ASSERT_EQ(st.advance_to(phase::flipped), phase::flipped);
    auto a = published();
    off_frame([&] {
        late->queue.watch(late->strong);   // the node: made after the flip, not this cycle's
        late->strong = nullptr;            // before the registration, the roots and the marking
    });
    collector::clear_stack(SIZE_MAX);
    st.finish_cycle();
    auto b = published();
    EXPECT_EQ(alive.load(), before + 1) << "the object watched during the cycle was swept by it";
    EXPECT_EQ(b - a, 0u);
    EXPECT_FALSE(late->weak.expired());
    EXPECT_TRUE(late->queue.empty());
    collector::clear_stack(SIZE_MAX);
    st.finish_cycle();
    EXPECT_EQ(alive.load(), before);
    EXPECT_EQ(published() - b, 1u);
    off_frame([&] {
        auto w = late->queue.pop();
        ASSERT_FALSE(w == nullptr);
        EXPECT_TRUE(w == late->weak);
        EXPECT_TRUE(late->queue.pop() == nullptr);
    });
}

// A queue that lets go of its container right after a watch, inside a cycle
// (DESIGN 1381, round 2; the review's R1-F1). The node is made after the
// cycle's flip, so that cycle neither walks nor sweeps it; the container,
// made before, is let go of (clear()) before the stacks are scanned. watch()
// shades the container after the node is made (expiry_queue.h: watch), so
// the cycle keeps it; the next full cycle, which finds it unreachable, frees
// it with the node. Then nothing watches for the cleared queue: the object's
// death publishes nothing and nothing is handed out. Without the shade the
// container went in that cycle and the node, kept by its mark from the next
// one on, published through its link into the freed slot (expiry_watching
// stayed up, expiry_published rose). A young cycle sweeps a young container
// in the same way, so both kinds are placed.
namespace {
    struct Cleared {
        expiry_queue<Item> queue;
        tracked_ptr<Item> strong;
        weak_ptr<Item> weak;
        weak_ptr<detail::ExpiryList> container;
    };

    void a_watch_then_a_clear_inside_a_cycle(bool full) {
        using phase = collector::stepper::phase;
        collector::stepper st;
        settle(st);
        auto base_watching = watching();
        auto base_published = published();
        auto base_alive = alive.load();
        tracked_ptr<Cleared> c = make_tracked<Cleared>();
        off_frame([&] {
            c->strong = make_tracked<Item>(7);
            c->weak = c->strong;
            c->container = tracked_ptr<detail::ExpiryList>(container_of(c->queue));
        });
        if (full) {
            settle(st);   // the container old, marked by a full cycle
        }
        collector::clear_stack(SIZE_MAX);
        st.full(full);    // young: the container made since the last cycle, which a young cycle sweeps
        ASSERT_EQ(st.advance_to(phase::flipped), phase::flipped);
        off_frame([&] {
            c->queue.watch(c->strong);   // the node: made after the flip, not this cycle's
            c->queue.clear();            // the container let go of before the stacks are scanned
        });
        collector::clear_stack(SIZE_MAX);
        st.finish_cycle();
        EXPECT_FALSE(c->container.expired()) << "the cycle swept the container of a node it did not register";
        settle(st);
        EXPECT_TRUE(c->container.expired()) << "the container of a cleared queue stays";
        EXPECT_EQ(watching(), base_watching) << "a node of a cleared queue is still watching";
        off_frame([&] { c->strong = nullptr; });
        settle(st);
        EXPECT_TRUE(c->weak.expired());
        EXPECT_EQ(alive.load(), base_alive);
        EXPECT_EQ(published(), base_published) << "a node was published for a cleared queue";
        off_frame([&] {
            EXPECT_TRUE(c->queue.pop() == nullptr);
        });
    }
}

TEST(ExpiryQueue_Tests, AContainerLetGoOfRightAfterAWatchInsideAFullCycle) {
    a_watch_then_a_clear_inside_a_cycle(true);
}

TEST(ExpiryQueue_Tests, AContainerLetGoOfRightAfterAWatchInsideAYoungCycle) {
    a_watch_then_a_clear_inside_a_cycle(false);
}

// The same case, with the slot of the cleared queue's container taken by
// another queue's container before the watched object dies (the review's
// R1-F1, its second form). The container's page is filled with other queues'
// containers first, and most of them are let go of after the cycle, so that
// new containers take the page's slots. A queue of another type, which never
// watched anything, hands nothing out, and nothing is published. Without the
// shade the walk published the node into the new container, and that queue
// handed out a weak_ptr<Base2> whose word was the Item's.
namespace {
    struct Catcher {
        expiry_queue<Base2> queue;
    };

    struct SlotTaken {
        expiry_queue<Item> queue;
        tracked_ptr<Item> strong;
        weak_ptr<Item> weak;
        weak_ptr<detail::ExpiryList> container;
        vector<tracked_ptr<Catcher>> fillers;
        vector<tracked_ptr<Catcher>> catchers;
        tracked_ptr<Catcher> caught;
    };
}

TEST(ExpiryQueue_Tests, TheSlotOfAClearedQueuesContainerTakenByAnotherQueue) {
    using phase = collector::stepper::phase;
    collector::stepper st;
    settle(st);
    tracked_ptr<SlotTaken> s = make_tracked<SlotTaken>();
    uintptr_t hidden = 0;   // the container's address, hidden: in this frame it would keep the container
    off_frame([&] {
        for (int i = 0; i < 1200; ++i) {
            s->fillers.push_back(make_tracked<Catcher>());
        }
        s->queue = expiry_queue<Item>();   // a container among the fillers' on their page
        for (int i = 0; i < 1200; ++i) {
            s->fillers.push_back(make_tracked<Catcher>());
        }
        s->strong = make_tracked<Item>(7);
        s->weak = s->strong;
        s->container = tracked_ptr<detail::ExpiryList>(container_of(s->queue));
        hidden = hide(container_of(s->queue));
    });
    settle(st);
    auto base_published = published();
    collector::clear_stack(SIZE_MAX);
    ASSERT_EQ(st.advance_to(phase::flipped), phase::flipped);
    off_frame([&] {
        s->queue.watch(s->strong);
        s->queue.clear();
    });
    collector::clear_stack(SIZE_MAX);
    st.finish_cycle();
    EXPECT_FALSE(s->container.expired()) << "the cycle swept the container of a node it did not register";
    off_frame([&] {   // the page emptied by more than half: every eighth filler stays
        for (size_t i = 0; i < s->fillers.size(); ++i) {
            if (i % 8) {
                s->fillers[i] = nullptr;
            }
        }
    });
    settle(st);
    EXPECT_TRUE(s->container.expired());
    bool caught = false;
    int tries = 0;
    off_frame([&] {
        for (; tries < 40000 && !caught; ++tries) {
            tracked_ptr<Catcher> c = make_tracked<Catcher>();
            if (hide(container_of(c->queue)) == hidden) {
                s->caught = c;
                caught = true;
            } else {
                s->catchers.push_back(c);
            }
        }
    });
    EXPECT_TRUE(caught) << "no new container took the old one's slot in " << tries << " tries: the case is not placed";
    off_frame([&] { s->strong = nullptr; });   // the watched object dies
    settle(st);
    EXPECT_TRUE(s->weak.expired());
    EXPECT_EQ(published(), base_published) << "a node was published for a cleared queue";
    off_frame([&] {
        if (s->caught) {
            EXPECT_TRUE(s->caught->queue.pop() == nullptr) << "a queue was handed an object it never watched";
        }
        EXPECT_TRUE(s->queue.pop() == nullptr);
    });
}

// The queue publishes in the cycle that sweeps the object, whatever the kind
// of the cycle: after every cycle, young or full, the number published is the
// number of watched objects destroyed.
TEST(ExpiryQueue_Tests, PublishedInTheCycleThatSweepsYoungOrFull) {
    constexpr long N = 600;
    collector::stepper st;
    st.helpers(0);
    collector::clear_stack(SIZE_MAX);
    st.finish_cycle();
    st.finish_cycle();
    tracked_ptr<World> world = make_tracked<World>();
    auto base = published();
    auto alive0 = alive.load();
    long made = 0;
    auto check = [&](const char* where) {   // each destroyed item twice: the queue's and the weak_map's
        EXPECT_EQ((long)(published() - base), 2 * (made - (alive.load() - alive0))) << where;
    };
    st.full(false);
    off_frame([&] { fill(*world, 0, N, 2); });           // half of them dropped at once: young and dead
    made += N;
    collector::clear_stack(SIZE_MAX);
    st.finish_cycle();
    check("a young cycle over young objects");
    st.finish_cycle();
    check("a second young cycle");
    off_frame([&] {                                      // the survivors, old by now: half of them dropped
        for (size_t i = 0; i < world->kept.size(); i += 2) {
            world->kept[i] = nullptr;
        }
    });
    collector::clear_stack(SIZE_MAX);
    st.finish_cycle();
    check("a young cycle after old objects were dropped");
    st.full(true);
    collector::clear_stack(SIZE_MAX);
    st.finish_cycle();
    st.finish_cycle();
    check("full cycles");
    EXPECT_EQ(alive.load() - alive0, N / 4);
    off_frame([&] {
        EXPECT_EQ((long)world->queue.drain([](const weak_ptr<Item>& w) noexcept { (void)w; }), N - N / 4);
    });
}

// A cycle through the queue (RULES 11.10): an object of the program holds the
// queue, the queue watches that object and the objects it holds, and the
// published nodes of earlier deaths stay in the container; once the program
// lets go of the holder, nothing of either is alive after the collections.
TEST(ExpiryQueue_Tests, ACycleThroughTheQueueIsCollected) {
    struct Holder {
        expiry_queue<Holder> queue;
        vector<tracked_ptr<Holder>> children;
        Item item{-1};
    };
    settle_heap();
    auto start = alive.load();
    weak_ptr<Holder> weak;
    weak_ptr<detail::ExpiryList> container;
    tracked_ptr<Holder> h = make_tracked<Holder>();   // the program's one strong pointer
    off_frame([&] {
        h->queue.watch(h);
        for (int i = 0; i < 10; ++i) {
            tracked_ptr<Holder> child = make_tracked<Holder>();
            child->queue.watch(h);                // the child's queue watches its parent
            h->children.push_back(child);
            h->queue.watch(child);
        }
        tracked_ptr<Holder> gone = make_tracked<Holder>();
        h->queue.watch(gone);                     // published by the next cycle and left in the container
        weak = h;
        container = tracked_ptr<detail::ExpiryList>(container_of(h->queue));
    });
    settle_heap();
    EXPECT_FALSE(weak.expired());
    EXPECT_FALSE(container.expired());
    EXPECT_FALSE(h->queue.empty());
    h = nullptr;
    settle_heap();
    EXPECT_TRUE(weak.expired());
    EXPECT_TRUE(container.expired());
    EXPECT_EQ(alive.load(), start);
}

// One watching node: a managed object of 16 bytes per watched object, kept
// by the collector while the queue lives; nothing else grows with what the
// queue watches.
TEST(ExpiryQueue_Tests, AWatchedObjectCostsItsNode) {
    struct Watched {
        tracked_ptr<vector<tracked_ptr<Item>>> objects;
    };
    auto gen = [](const size_t& n) {
        Watched w{make_tracked<vector<tracked_ptr<Item>>>()};
        for (size_t i = 0; i < n; ++i) {
            w.objects->push_back(make_tracked<Item>(long(i)));
        }
        return w;
    };
    auto watch_all = [](const Watched& w) {
        expiry_queue<Item> q;
        for (const auto& object : *w.objects) {
            q.watch(object);
        }
        memory_linearity::keep(&q);
    };
    // 16 bytes a node, its slot in pages of its own type; 24 leaves a page's
    // metadata and the first page's rounding
    EXPECT_MEMORY_LINEAR(gen, watch_all, memory_linearity::Options{.n = 4096, .peak_per_unit = 24, .allocated_per_unit = 24,
                                                                  .which = memory_linearity::memory::managed});
}

#if !defined(NDEBUG)
namespace {
    // The collector held inside the walk (collector.h: debug_expiry_hook) at
    // one step for one subject, a watched object's address or a container's,
    // while a worker thread does its part
    struct Placed {
        World* world = nullptr;                 // raw: the test's tracked_ptr keeps it
        std::atomic<uintptr_t> subject{0};      // hidden
        std::atomic<int> at_step{-1};
        std::atomic<bool> armed{false};
        std::atomic<int> reached{0};
        std::atomic<int> released{0};
        std::atomic<unsigned> seen{0};          // the steps the seam ran at for the subject
        std::atomic<int64_t> v[8] = {};
    };

    std::atomic<Placed*> placed{nullptr};

    template<class T, class V>
    bool wait_at_least(const std::atomic<T>& a, V n) noexcept {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);   // a net, never the assertion
        while (a.load(std::memory_order_acquire) < T(n)) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }

    void expiry_hook(void* subject, int step) noexcept {
        auto p = placed.load();
        if (!p || hide(subject) != p->subject.load()) {
            return;
        }
        p->seen.fetch_or(1u << step);
        if (step == p->at_step.load() && p->armed.exchange(false)) {
            p->reached.store(1, std::memory_order_release);
            wait_at_least(p->released, 1);
        }
    }

    // One full cycle driven to its sweep with the collector held at `step`
    // for `subject` while `body` runs on a thread of its own
    template<class F>
    SGCL_ALWAYS_INLINE void place(collector::stepper& st, Placed& p, uintptr_t hidden_subject, int step, F body) {
        using phase = collector::stepper::phase;
        p.subject = hidden_subject;
        p.at_step = step;
        p.reached = 0;
        p.released = 0;
        p.armed = true;
        std::thread t([&p, body] {
            detail::ensure_thread_registered();
            if (wait_at_least(p.reached, 1)) {
                body(p);
            }
            p.released.store(1, std::memory_order_release);
        });
        placed = &p;
        detail::Collector::debug_expiry_hook = expiry_hook;
        EXPECT_EQ(st.advance_to(phase::swept), phase::swept);
        detail::Collector::debug_expiry_hook = nullptr;   // the collector stands at a gate
        placed = nullptr;
        p.reached.store(1, std::memory_order_release);    // a hook that never held: the worker ends
        t.join();
        st.finish_cycle();
    }
}

// The reader's take against the collector's steps on a head that holds a
// list: after the collector's compare-exchange the reader finds the head
// empty and takes nothing; the store gives it the old list with the new
// nodes behind it.
TEST(ExpiryQueue_Tests, ATakeBetweenTheCollectorsExchangeAndItsStore) {
    for (int step : {2, 3}) {
        collector::stepper st;
        settle(st);
        tracked_ptr<World> world = make_tracked<World>();
        off_frame([&] { fill(*world, 0, 6, 1); });
        off_frame([&] { drop(*world, 0, 3); });
        collector::clear_stack(SIZE_MAX);
        auto a = published();
        st.finish_cycle();
        ASSERT_EQ(published() - a, 6u);                    // the head holds 0, 1, 2; the weak_map's queue the same three
        off_frame([&] { drop(*world, 3, 3); });
        collector::clear_stack(SIZE_MAX);
        Placed p;
        p.world = world.get();
        place(st, p, hide(container_of(world->queue)), step, [](Placed& p) {
            p.v[0] = p.world->queue.empty();
            auto w = p.world->queue.pop();
            p.v[1] = w == nullptr;
        });
        EXPECT_EQ(p.seen.load() & (1u << step), 1u << step);
        EXPECT_EQ(p.v[0].load(), 1) << "step " << step;   // the list is with the collector
        EXPECT_EQ(p.v[1].load(), 1) << "step " << step;
        std::vector<long> ids;
        off_frame([&] { drain_ids(*world, ids); });
        EXPECT_EQ(ids, (std::vector<long>{0, 1, 2, 3, 4, 5})) << "step " << step;
    }
}

// The reader takes the old list while the walk is still publishing nodes: the
// collector then finds the head empty and stores the new nodes alone; what
// the reader took stays its own, under the queue's own pointer, across the
// cycle.
TEST(ExpiryQueue_Tests, ATakeBeforeTheCollectorsExchange) {
    collector::stepper st;
    settle(st);
    tracked_ptr<World> world = make_tracked<World>();
    off_frame([&] { fill(*world, 0, 6, 1); });
    off_frame([&] { drop(*world, 0, 3); });
    collector::clear_stack(SIZE_MAX);
    st.finish_cycle();
    uintptr_t x = 0;   // hidden: the object's address in this frame would keep it
    off_frame([&] { x = hide(world->kept[4].get()); drop(*world, 3, 3); });
    collector::clear_stack(SIZE_MAX);
    Placed p;
    p.world = world.get();
    place(st, p, x, 1, [](Placed& p) {                    // item 4's node has its expired word
        auto w = p.world->queue.pop();                    // takes 0, 1, 2 and hands out 0
        p.v[0] = id_of(*p.world, w);
        p.v[1] = p.world->queue.empty();                  // 1 and 2 wait under the queue's own pointer
    });
    EXPECT_EQ(p.v[0].load(), 0);
    EXPECT_EQ(p.v[1].load(), 0);
    std::vector<long> ids;
    off_frame([&] { drain_ids(*world, ids); });
    EXPECT_EQ(ids, (std::vector<long>{1, 2, 3, 4, 5}));
}

// Finding F1 of package 1381's review in the new form: when a node is
// published the cycle's weak cells are settled, so every weak pointer of the
// object is expired already, and the key handed out erases the entries made
// with the object's other cells, of a weak_map and of a plain map of weak
// pointers, at the first try, while the collector still stands in the walk.
TEST(ExpiryQueue_Tests, AtPublicationEveryWeakCellOfTheObjectIsExpired) {
    for (int step : {0, 1, 4}) {
        collector::stepper st;
        settle(st);
        tracked_ptr<World> world = make_tracked<World>();
        off_frame([&] { fill(*world, 0, 4, 1); });
        uintptr_t x = 0;   // hidden: the object's address in this frame would keep it
        off_frame([&] { x = hide(world->kept[2].get()); drop(*world, 2, 1); });
        uintptr_t subject = step == 4 ? hide(container_of(world->queue)) : x;
        collector::clear_stack(SIZE_MAX);
        Placed p;
        p.world = world.get();
        place(st, p, subject, step, [x](Placed& p) {
            auto& w = p.world->weak[2];
            p.v[0] = (raw_word(w) & (Bit62 | Bit63)) == Bit62 && (raw_word(w) & ~Bit62) == (uintptr_t)unhide(x);   // settled: expired, not blocked
            p.v[1] = w.expired() && w.lock() == nullptr;
            int64_t erased = 0, handed = 0, equal = 0;
            p.world->queue.drain([&](const weak_ptr<Item>& k) {   // empty before the store (steps 0, 1)
                ++handed;
                equal += k == w;
                erased += (int64_t)p.world->table.erase(k) + 10 * (int64_t)p.world->plain.erase(k);
            });
            p.v[2] = handed;
            p.v[3] = equal;
            p.v[4] = erased;
            p.v[5] = (int64_t)p.world->table.size() + 10 * (int64_t)p.world->plain.size();
        });
        EXPECT_EQ(p.seen.load() & (1u << step), 1u << step) << "step " << step;
        EXPECT_EQ(p.v[0].load(), 1) << "step " << step;
        EXPECT_EQ(p.v[1].load(), 1) << "step " << step;
        if (step == 4) {                                   // the head stored: the key is handed out in the walk
            EXPECT_EQ(p.v[2].load(), 1);
            EXPECT_EQ(p.v[3].load(), 1);
            EXPECT_EQ(p.v[4].load(), 11) << "the published key erased the entries of the object's other cells";
            EXPECT_EQ(p.v[5].load(), 33);
        } else {
            EXPECT_EQ(p.v[2].load(), 0) << "step " << step << ": handed out before its container's head was stored";
        }
        off_frame([&] {
            if (step != 4) {
                auto w = world->queue.pop();
                ASSERT_FALSE(w == nullptr);
                EXPECT_TRUE(w == world->weak[2]);
                EXPECT_EQ(world->table.erase(w), 1u);
                EXPECT_EQ(world->plain.erase(w), 1u);
            }
            EXPECT_TRUE(world->queue.pop() == nullptr);
            EXPECT_EQ(world->table.size(), 3u);
            EXPECT_EQ(world->plain.size(), 3u);
        });
    }
}
#endif

// Many threads at once, more than the machine has cores: every thread makes
// objects, watches each in one or two of four queues, keeps weak pointers of
// them as values and as keys of a weak map and a weak set of its own, locks
// and compares them, and drops its strong pointers; four of the threads read
// a queue each, and a thread of its own runs one full collection after
// another. What is asserted is what the design states: every watched object
// that died is handed out by each queue that watched it exactly once; what a
// queue hands out is dead (expired, no lock returns it, its owner had let go
// of it, no thread holds it); within a queue the objects leave in the order
// of the cycles that swept them.
namespace {
    constexpr int Queues = 4;

    struct Tracked : Item {
        using Item::Item;
        ~Tracked();
    };

    struct Scenario {
        expiry_queue<Tracked> queues[Queues];
    };

    // plain memory of the test, shared by its threads
    struct Ledger {
        std::vector<std::atomic<uint8_t>> watched;      // per id: the queues that watch it (bits)
        std::vector<std::atomic<uint8_t>> handed;       // per id: the queues that handed it out
        std::vector<std::atomic<uint8_t>> let_go;       // per id: its owner dropped its last strong pointer
        std::vector<std::atomic<int32_t>> held;         // per id: locks that hold it now
        std::vector<std::atomic<uint64_t>> died_at;     // per id: the cycle whose sweep ran its destructor (statistics::cycles + 1)
        std::mutex m[Queues];
        std::map<uintptr_t, std::deque<long>> ids[Queues];   // per queue and address: the ids watched there, oldest first
        std::atomic<long> handed_alive{0};
        std::atomic<long> handed_twice{0};
        std::atomic<long> handed_unknown{0};
        std::atomic<long> locked_after_handed{0};
        std::atomic<long> bad_object{0};

        explicit Ledger(size_t n)
        : watched(n), handed(n), let_go(n), held(n), died_at(n) {
        }
    };

    std::atomic<Ledger*> ledger{nullptr};

    Tracked::~Tracked() {
        if (auto l = ledger.load(std::memory_order_acquire)) {
            l->died_at[(size_t)id].store(collector::get_statistics().cycles + 1, std::memory_order_release);
        }
    }

    struct Local {
        vector<tracked_ptr<Tracked>> strong;
        vector<weak_ptr<Tracked>> weak;
        vector<long> weak_id;
        weak_map<Tracked, long> table;
        weak_set<Tracked> set;
    };

    // a queue's reader: every expired weak pointer waiting, checked and booked
    SGCL_NOINLINE void read_queue(Scenario& s, Ledger& l, int which, std::vector<long>& sequence) {
        s.queues[which].drain([&](const weak_ptr<Tracked>& w) {
            auto word = raw_word(w);
            if ((word & (Bit62 | Bit63)) != Bit62 || !w.expired() || w.lock() != nullptr) {
                l.handed_alive.fetch_add(1);
            }
            long id = -1;
            {
                std::lock_guard<std::mutex> g(l.m[which]);
                auto it = l.ids[which].find(word & ~Bit62);
                if (it != l.ids[which].end() && !it->second.empty()) {
                    id = it->second.front();
                    it->second.pop_front();
                }
            }
            if (id < 0) {
                l.handed_unknown.fetch_add(1);
                return;
            }
            if (l.handed[(size_t)id].fetch_or((uint8_t)(1u << which)) & (1u << which)) {
                l.handed_twice.fetch_add(1);
            }
            if (!l.let_go[(size_t)id].load() || l.held[(size_t)id].load() != 0) {
                l.handed_alive.fetch_add(1);
            }
            sequence.push_back(id);
        });
    }

    SGCL_NOINLINE void work(Scenario& s, Ledger& l, Local& local, int thread, int round, int batch, long first_id) {
        // the batch: made, watched, remembered
        size_t base = local.strong.size();
        for (int i = 0; i < batch; ++i) {
            long id = first_id + i;
            tracked_ptr<Tracked> item = make_tracked<Tracked>(id);
            int a = (int)(id % Queues);
            int b = (int)((id / Queues + 1 + a) % Queues);
            uint8_t mask = (uint8_t)(1u << a);
            if (id % 3 == 0 && b != a) {
                mask |= (uint8_t)(1u << b);
            }
            l.watched[(size_t)id].store(mask);
            for (int k = 0; k < Queues; ++k) {
                if (mask & (1u << k)) {
                    {
                        std::lock_guard<std::mutex> g(l.m[k]);
                        l.ids[k][(uintptr_t)item.get()].push_back(id);
                    }
                    s.queues[k].watch(item);
                }
            }
            local.strong.push_back(item);
            local.weak.push_back(item);
            local.weak_id.push_back(id);
            local.table.emplace(item, id);
            if (id % 2) {
                local.set.insert(item);
            }
        }
        // weak pointers locked, compared and looked up while cycles run
        size_t n = local.weak.size();
        for (size_t probe = 0; probe < 2 * (size_t)batch && n; ++probe) {
            size_t at = (size_t)((uint64_t)(thread + 1) * 2654435761u + (uint64_t)round * 40503u + probe * 9973u) % n;
            long id = local.weak_id[at];
            tracked_ptr<Tracked> p = local.weak[at].lock();
            if (p) {
                l.held[(size_t)id].fetch_add(1);
                if (p->magic != Magic || p->id != id || !(local.weak[at] == p) || local.weak[at].expired()) {
                    l.bad_object.fetch_add(1);
                }
                auto it = local.table.find(p);
                if (it == local.table.end() || (*it).value != id) {
                    l.bad_object.fetch_add(1);
                }
                if (l.handed[(size_t)id].load() != 0) {
                    l.locked_after_handed.fetch_add(1);
                }
                l.held[(size_t)id].fetch_sub(1);
            } else if (!l.let_go[(size_t)id].load()) {
                l.bad_object.fetch_add(1);   // a weak pointer of an object its owner still holds answered null
            }
        }
        // most of the batch let go of; every eighth object lives to the end
        for (size_t i = base; i < local.strong.size(); ++i) {
            long id = local.weak_id[i];
            if (id % 8 != 0) {
                l.let_go[(size_t)id].store(1);
                local.strong[i] = nullptr;
            }
        }
    }
}

TEST(ExpiryQueue_Tests, ManyThreadsWatchLockAndTakeWhileCyclesRun) {
    const int threads = (int)std::max(24u, std::thread::hardware_concurrency()) + 8;
    const int rounds = std::max(8, int(60 / sanitizer::work_factor));
    const int batch = 50;
    const long total = (long)threads * rounds * batch;
    settle_heap();
    auto ledger_owner = std::make_unique<Ledger>((size_t)total);
    Ledger& l = *ledger_owner;
    ledger = &l;
    auto before = published();
    tracked_ptr<Scenario> scenario = make_tracked<Scenario>();
    Scenario* s = scenario.get();   // raw for the threads: the test's tracked_ptr keeps it
    std::vector<std::vector<long>> sequence(Queues);
    std::atomic<int> started{0};
    std::atomic<bool> go{false};
    std::atomic<bool> stop_cycles{false};
    std::atomic<long> cycles{0};
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t) {
        pool.emplace_back([&, t] {
            detail::ensure_thread_registered();
            started.fetch_add(1);
            while (!go.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            tracked_ptr<Local> local = make_tracked<Local>();
            for (int r = 0; r < rounds; ++r) {
                work(*s, l, *local, t, r, batch, ((long)t * rounds + r) * batch);
                if (t < Queues) {
                    read_queue(*s, l, t, sequence[(size_t)t]);
                }
            }
            for (size_t i = 0; i < local->strong.size(); ++i) {   // the end: everything let go of
                l.let_go[(size_t)local->weak_id[i]].store(1);
                local->strong[i] = nullptr;
            }
        });
    }
    std::thread driver([&] {
        while (!stop_cycles.load(std::memory_order_relaxed)) {
            collector::force_collect(true);
            cycles.fetch_add(1, std::memory_order_relaxed);
        }
    });
    while (started.load() < threads) {
        std::this_thread::yield();
    }
    go.store(true, std::memory_order_release);
    for (auto& t : pool) {
        t.join();
    }
    stop_cycles = true;
    driver.join();
    settle_heap();
    for (int k = 0; k < Queues; ++k) {
        off_frame([&] { read_queue(*s, l, k, sequence[(size_t)k]); });
    }
    ledger = nullptr;
    auto after = published();
    EXPECT_GT(cycles.load(), 0);
    EXPECT_EQ(l.handed_alive.load(), 0);
    EXPECT_EQ(l.handed_twice.load(), 0);
    EXPECT_EQ(l.handed_unknown.load(), 0);
    EXPECT_EQ(l.locked_after_handed.load(), 0);
    EXPECT_EQ(l.bad_object.load(), 0);
    long expected = 0, missing = 0, never_died = 0;
    for (long id = 0; id < total; ++id) {
        auto w = l.watched[(size_t)id].load();
        expected += std::popcount(w);
        missing += l.handed[(size_t)id].load() != w;
        never_died += l.died_at[(size_t)id].load() == 0;
    }
    EXPECT_EQ(missing, 0) << "objects not handed out by every queue that watched them";
    EXPECT_EQ(never_died, 0);
    // the queues' nodes, and those of the threads' weak_map and weak_set whose
    // containers still lived when their objects died (DESIGN 1411): at most
    // one an object and one an object of odd id
    EXPECT_GE((long)(after - before), expected);
    EXPECT_LE((long)(after - before), expected + total + total / 2);
    size_t handed_out = 0;
    for (int k = 0; k < Queues; ++k) {
        handed_out += sequence[(size_t)k].size();
        long out_of_order = 0;
        uint64_t last = 0;
        for (long id : sequence[(size_t)k]) {
            auto at = l.died_at[(size_t)id].load();
            out_of_order += at < last;
            last = std::max(last, at);
        }
        EXPECT_EQ(out_of_order, 0) << "queue " << k << ": an object swept by a later cycle left before one swept earlier";
    }
    EXPECT_EQ((long)handed_out, expected);
    std::printf("[ expiry ] %d threads, %ld objects, %ld observations, %ld collections\n", threads, total, expected, cycles.load());
}

// A thread whose last act in the library before a cycle is a watch(), and
// whose watched objects that cycle sweeps: the node's maker wrote its two
// words in the constructor, and the thread does nothing in the library
// after it, so no barrier or allocation of its own tells the collector's
// stack scan of those writes. The walk publishes such a node; under the
// thread sanitizer the walk must say what orders its stores after the
// constructor's (collector.cpp: _publish_expired, DESIGN 1381 round 5).
// What every build guarantees: each object handed out once, expired, and
// all of a round's objects handed out by the cycle after the thread's end.
// The sleeps order nothing: they only let the cycle come while the
// watching thread is silent, the case the sanitizer looks at
namespace {
    SGCL_NOINLINE void watch_one_made(expiry_queue<Item>& q, long id) {
        tracked_ptr<Item> p = make_tracked<Item>(id);
        q.watch(p);
    }

    SGCL_NOINLINE void scrub_frames() {
        volatile char pad[16384];
        for (auto& c : pad) {
            c = 0;
        }
    }
}

TEST(ExpiryQueue_Tests, AWatchAsAThreadsLastActBeforeACycle) {
    const int Rounds = 10, Each = 64;
    size_t while_silent = 0;
    for (int round = 0; round < Rounds; ++round) {
        expiry_queue<Item> q;
        std::thread t([&q, round] {
            for (int i = 0; i < Each; ++i) {
                watch_one_made(q, round * 1000 + i);
            }
            scrub_frames();
            std::this_thread::sleep_for(std::chrono::milliseconds(400));   // outside the library
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        collector::force_collect(true);
        size_t n = 0, live = 0;
        for (auto w = q.pop(); !(w == nullptr); w = q.pop()) {
            ++n;
            live += w.lock() != nullptr;
        }
        while_silent += n;
        t.join();
        collector::force_collect(true);   // the thread's stack is gone: whatever its words still named is swept now
        for (auto w = q.pop(); !(w == nullptr); w = q.pop()) {
            ++n;
            live += w.lock() != nullptr;
        }
        EXPECT_EQ(n, (size_t)Each) << "round " << round;
        EXPECT_EQ(live, 0u);
    }
    std::printf("[ expiry ] %d rounds of %d, %zu handed out while the watching thread was silent\n", Rounds, Each, while_silent);
}
