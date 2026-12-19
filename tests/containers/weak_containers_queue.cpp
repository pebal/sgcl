//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// weak_map, weak_multimap, weak_set over an expiry queue of their own
// (DESIGN 1410 point 2, 1411): each object with an entry is watched once,
// the cycle that sweeps it publishes its key, and every call that changes
// the container erases the entries of at most a bounded number of published
// keys (sweep() of all of them). What the tests hold: the dead entries gone
// with the calls that follow the cycle, a call's work bounded whatever one
// cycle swept, an object erased alive and inserted again watched once (the
// loop that does so makes no node past the first of each object), a key
// whose entry is gone erasing nothing else, a weak_multimap's key erasing
// every entry of its object, the queue's container and nodes when the
// container is let go of, moved from, cleared and swapped, the moved-from
// container watching an object inserted into it, the bytes of objects erased
// alive while they live and none of their keys after their deaths, a value
// read before the call's purge, a throwing value leaving the container as it
// was, and sweep() taking the keys published while it walks.
#include <tests/types.h>

#include <cstdio>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
    struct Obj {
        explicit Obj(int v) noexcept : value(v) { ++alive; }
        ~Obj() { value = -1; --alive; }
        int value;
        tracked_ptr<Obj> next;
        inline static sgcl::atomic<int> alive = {0};
    };

    // A value whose destructions are counted: the work of a call, an entry
    // erased a destruction
    struct Counted {
        explicit Counted(int v) noexcept : value(v) {}
        Counted(const Counted&) = delete;
        Counted& operator=(const Counted&) = delete;
        ~Counted() { ++destroyed; }
        int value;
        inline static size_t destroyed = 0;
    };

    // The bound of one call, as the containers have it; the old table, which
    // had none, reads as 8, so that the test builds against it for the
    // check on the old code
    template<class C>
    struct Bound : C {
        static constexpr size_t get() noexcept {
            if constexpr (requires { C::PurgeBound; }) {
                return C::PurgeBound;
            } else {
                return 8;
            }
        }
        static constexpr size_t value = get();
    };

    size_t watching() {
        return collector::get_statistics().expiry_watching;
    }

    // n entries of objects nothing else holds, made in frames of their own
    template<class C, class F>
    SGCL_NOINLINE void fill_dropped(C& c, int n, F insert) {
        for (int i = 0; i < n; ++i) {
            tracked_ptr dropped = make_tracked<Obj>(i);
            insert(c, dropped, i);
        }
    }
}

// The dead entries go with the calls that follow the cycle that swept their
// objects, PurgeBound keys a call, whether the map holds n or 4n of them: the
// work of a call (the values destroyed in it) does not depend on how many
// one cycle swept; on the old code (a sweep every as many insertions as
// entries) none goes in these calls
TEST(WeakContainersQueue_Tests, TheDeadEntriesGoWithTheCallsAfterTheCycleABoundedNumberACall) {
    using Map = weak_map<Obj, Counted>;
    constexpr size_t B = Bound<Map>::value;
    static_assert(B >= 2, "a call must take more keys than an insertion adds");
    for (int n : {256, 1024}) {
        settle_heap();
        Map m;
        tracked_ptr kept = make_tracked<Obj>(-1);
        m.emplace(kept, -1);
        off_frame([&] { fill_dropped(m, n, [](Map& c, const tracked_ptr<Obj>& o, int i) { c.emplace(o, i); }); });
        settle_heap();
        ASSERT_EQ(m.size(), (size_t)n + 1);   // nothing runs in the map by itself
        size_t calls = 0;
        size_t most = 0;
        while (m.size() > 1) {
            const size_t before = Counted::destroyed;
            m.emplace(kept, 0);               // a call that changes nothing but the purge: the object has its entry
            const size_t work = Counted::destroyed - before;
            most = std::max(most, work);
            ++calls;
            ASSERT_LE(calls, (size_t)n) << "the calls do not keep up";
        }
        EXPECT_EQ(most, B) << "n = " << n;
        EXPECT_EQ(calls, (n + B - 1) / B) << "n = " << n;
        EXPECT_EQ(m.find(kept)->value.value, -1);
        EXPECT_EQ(m.sweep(), 0u);
    }
}

// sweep() erases the entries of every key published by the cycles that have
// ended, and says how many; empty() is exact after it
TEST(WeakContainersQueue_Tests, SweepErasesEveryPublishedKeyAndCountsTheEntries) {
    settle_heap();
    weak_map<Obj, int> m;
    weak_multimap<Obj, int> mm;
    weak_set<Obj> s;
    off_frame([&] {
        fill_dropped(m, 300, [](auto& c, const tracked_ptr<Obj>& o, int i) { c.emplace(o, i); });
        fill_dropped(mm, 100, [](auto& c, const tracked_ptr<Obj>& o, int i) { c.emplace(o, i); c.emplace(o, -i); });
        fill_dropped(s, 50, [](auto& c, const tracked_ptr<Obj>& o, int) { c.insert(o); });
    });
    settle_heap();
    EXPECT_EQ(m.size(), 300u);
    EXPECT_EQ(m.sweep(), 300u);
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.sweep(), 0u);
    EXPECT_EQ(mm.size(), 200u);
    EXPECT_EQ(mm.sweep(), 200u);           // every entry of each key
    EXPECT_TRUE(mm.empty());
    EXPECT_EQ(s.sweep(), 50u);
    EXPECT_TRUE(s.empty());
}

// A weak_multimap's published key erases every entry of its object, in one
// take, the object's other entries made after its first included
TEST(WeakContainersQueue_Tests, AMultimapsKeyErasesEveryEntryOfItsObject) {
    settle_heap();
    weak_multimap<Obj, Counted> mm;
    tracked_ptr kept = make_tracked<Obj>(-1);
    mm.emplace(kept, -1);
    const size_t before_watch = watching();
    off_frame([&] {
        tracked_ptr dropped = make_tracked<Obj>(1);
        for (int i = 0; i < 40; ++i) {     // past PurgeBound: entries, not keys, are many
            mm.emplace(dropped, i);
        }
    });
    collector::force_collect(true);
    EXPECT_EQ(watching(), before_watch + 1) << "one node for the object's forty entries";
    settle_heap();
    ASSERT_EQ(mm.size(), 41u);
    const size_t before = Counted::destroyed;
    mm.emplace(kept, 0);                   // one call: one key, its forty entries
    EXPECT_EQ(Counted::destroyed - before, 40u);
    EXPECT_EQ(mm.size(), 2u);
    EXPECT_EQ(mm.count(kept), 2u);
}

namespace {
    // A loop of `rounds` rounds over K live objects: each inserted, then
    // erased. What it leaves: the watching nodes past those before it, and
    // the live managed bytes past those before it, after full cycles; then
    // the objects let go of: what one sweep() erases (the kept keys alone,
    // no entry) and the nodes left
    struct LoopResult {
        size_t nodes = 0;
        size_t bytes = 0;
        size_t swept_after_death = 0;
        size_t nodes_after_death = 0;
    };

    constexpr int K = 8;

    template<class C, class Insert, class Erase>
    SGCL_NOINLINE LoopResult insert_erase_loop(int rounds, Insert insert, Erase erase) {
        LoopResult r;
        tracked_ptr holder = make_tracked<C>();
        tracked_ptr objects = make_tracked<vector<tracked_ptr<Obj>>>();
        off_frame([&] {
            for (int i = 0; i < K; ++i) {
                objects->push_back(make_tracked<Obj>(i));
            }
        });
        settle_heap();
        const size_t base = watching();
        const size_t bytes0 = collector::get_statistics().live_bytes;
        off_frame([&] {
            for (int round = 0; round < rounds; ++round) {
                for (auto& o : *objects) {
                    insert(*holder, o, round);
                }
                for (auto& o : *objects) {
                    erase(*holder, o);
                }
            }
        });
        settle_heap();
        r.nodes = watching() - base;
        const size_t bytes1 = collector::get_statistics().live_bytes;
        r.bytes = bytes1 > bytes0 ? bytes1 - bytes0 : 0;
        EXPECT_TRUE(holder->empty());
        objects->clear();
        settle_heap();
        r.swept_after_death = holder->sweep();
        settle_heap();
        r.nodes_after_death = watching() - std::min(watching(), base);
        return r;
    }

    template<class C, class Insert, class Erase>
    void check_loop(const char* what, Insert insert, Erase erase) {
        auto at_n = insert_erase_loop<C>(64, insert, erase);
        auto at_4n = insert_erase_loop<C>(256, insert, erase);
        EXPECT_EQ(at_n.nodes, (size_t)K) << what;
        EXPECT_EQ(at_4n.nodes, (size_t)K) << what << ": a node more an insertion of an erased object";
        // the kept keys of K objects and their nodes; one page of slack for
        // the size classes' pages: nothing grows with the rounds
        EXPECT_LE(at_4n.bytes, at_n.bytes + 65536) << what << ": " << at_n.bytes << " B at n, " << at_4n.bytes << " B at 4n";
        EXPECT_EQ(at_4n.swept_after_death, 0u) << what << ": a key of an erased object erased an entry";
        EXPECT_EQ(at_4n.nodes_after_death, 0u) << what;
    }
}

// An object erased while it lives keeps its node watching (an observation is
// not withdrawn) and is not watched again when it is inserted again: a loop
// that inserts and erases live objects, n and 4n rounds, makes no node past
// the first of each object and keeps no more memory at 4n than at n,
// whichever erase it uses; the key published at the object's death erases
// nothing of the container, and the node goes
TEST(WeakContainersQueue_Tests, ALoopThatInsertsAndErasesLiveObjectsWatchesEachOnce) {
    using M = weak_map<Obj, int>;
    using MM = weak_multimap<Obj, int>;
    using S = weak_set<Obj>;
    auto map_insert = [](M& c, const tracked_ptr<Obj>& o, int r) { c[o] = r; };
    check_loop<M>("weak_map, erase(object)", map_insert, [](M& c, const tracked_ptr<Obj>& o) { EXPECT_EQ(c.erase(o), 1u); });
    check_loop<M>("weak_map, erase(iterator)", map_insert, [](M& c, const tracked_ptr<Obj>& o) { c.erase(c.find(o)); });
    check_loop<M>("weak_map, erase(weak key)", map_insert, [](M& c, const tracked_ptr<Obj>& o) {
        EXPECT_EQ(c.erase(weak_ptr<Obj>(o)), 1u);
    });
    auto multi_insert = [](MM& c, const tracked_ptr<Obj>& o, int r) { c.emplace(o, r); c.emplace(o, -r); };
    check_loop<MM>("weak_multimap, erase(object)", multi_insert, [](MM& c, const tracked_ptr<Obj>& o) { EXPECT_EQ(c.erase(o), 2u); });
    check_loop<MM>("weak_multimap, erase(iterator)", multi_insert, [](MM& c, const tracked_ptr<Obj>& o) {
        c.erase(c.find(o));                // the object's first entry, then its last
        c.erase(c.find(o));
    });
    auto set_insert = [](S& c, const tracked_ptr<Obj>& o, int) { c.insert(o); };
    check_loop<S>("weak_set, erase(object)", set_insert, [](S& c, const tracked_ptr<Obj>& o) { EXPECT_EQ(c.erase(o), 1u); });
    check_loop<S>("weak_set, erase(iterator)", set_insert, [](S& c, const tracked_ptr<Obj>& o) { c.erase(c.find(o)); });
}

// A key published for an entry that is gone erases nothing else: the object
// erased alive, then dead (its kept key goes); an object erased by the
// program through an expired weak pointer before the container's own key
// came; and a key handed out twice for one object (a queue of the
// program's that watched it twice) erasing its entry once. The live
// entries are never touched
TEST(WeakContainersQueue_Tests, AKeyWhoseEntryIsGoneErasesNothingElse) {
    settle_heap();
    weak_map<Obj, Counted> m;
    vector<tracked_ptr<Obj>> live;
    for (int i = 0; i < 20; ++i) {
        live.push_back(make_tracked<Obj>(100 + i));
        m.emplace(live.back(), 100 + i);
    }
    expiry_queue<Obj> mine;
    tracked_ptr<Obj> erased_alive, dropped_twice;
    off_frame([&] {
        erased_alive = make_tracked<Obj>(1);
        m.emplace(erased_alive, 1);
        EXPECT_EQ(m.erase(erased_alive), 1u);
        dropped_twice = make_tracked<Obj>(2);
        m.emplace(dropped_twice, 2);
        mine.watch(dropped_twice);
        mine.watch(dropped_twice);         // handed out twice
        erased_alive = nullptr;
        dropped_twice = nullptr;
    });
    settle_heap();
    EXPECT_EQ(m.size(), 21u);              // the dropped entry, not yet erased
    const size_t before = Counted::destroyed;
    size_t by_program = 0;
    off_frame([&] {
        mine.drain([&](const weak_ptr<Obj>& key) { by_program += m.erase(key); });
    });
    EXPECT_EQ(by_program, 1u) << "two keys of one object erased its entry once";
    EXPECT_EQ(m.sweep(), 0u) << "the container's own keys found their entries gone";
    EXPECT_EQ(Counted::destroyed - before, 1u);
    EXPECT_EQ(m.size(), 20u);
    for (auto& o : live) {
        EXPECT_EQ(m.find(o)->value.value, o->value);
    }
}

// Two dead objects of one address have equal keys: the entries of both go,
// each once, whichever of their keys comes first, and the entries of the
// live objects are never touched. Enough objects to fill pages, so that the
// slots the first ones leave are handed to the second ones while the first
// ones' keys still wait; then half of the second ones die too
TEST(WeakContainersQueue_Tests, EqualKeysOfTwoDeadObjectsOfOneAddressEraseBothEntriesOnce) {
    constexpr int Count = 16384;
    settle_heap();
    weak_map<Obj, int> m;
    weak_set<Obj> s;
    std::set<uintptr_t> old_addresses;
    vector<tracked_ptr<Obj>> kept;           // one in a while: the pages are not emptied entirely
    off_frame([&] {
        for (int i = 0; i < Count; ++i) {
            tracked_ptr dropped = make_tracked<Obj>(i);
            m[dropped] = -1;
            s.insert(dropped);
            if (i % 256 == 0) {
                kept.push_back(dropped);
            } else {
                old_addresses.insert(hide(dropped.get()));
            }
        }
    });
    settle_heap();
    const size_t dead = Count - kept.size();
    size_t erased = Count - m.size();        // by the calls of the loop, the earlier cycles' dead
    size_t erased_set = Count - s.size();
    vector<tracked_ptr<Obj>> fresh;
    int reused = 0;
    off_frame([&] {
        for (int i = 0; i < Count; ++i) {
            tracked_ptr o = make_tracked<Obj>(Count + i);
            reused += (int)old_addresses.count(hide(o.get()));
            const size_t before = m.size();
            m[o] = i;
            erased += before + 1 - m.size();
            const size_t before_set = s.size();
            s.insert(o);
            erased_set += before_set + 1 - s.size();
            fresh.push_back(o);
        }
        for (int i = 0; i < Count; i += 2) {
            fresh[(size_t)i] = nullptr;      // half of them die
        }
    });
    EXPECT_GT(reused, 0);                    // the case under test occurred
    settle_heap();
    erased += m.sweep();
    erased_set += s.sweep();
    EXPECT_EQ(erased, dead + Count / 2) << "every dead entry erased once";
    EXPECT_EQ(erased_set, dead + Count / 2);
    EXPECT_EQ(m.size(), kept.size() + Count / 2);
    for (auto& o : kept) {
        EXPECT_EQ(m.find(o)->value, -1);
    }
    for (int i = 1; i < Count; i += 2) {
        auto it = m.find(fresh[(size_t)i]);
        ASSERT_TRUE(it != m.end());
        EXPECT_EQ(it->value, i);
        EXPECT_TRUE(s.contains(fresh[(size_t)i]));
    }
}

// The container let go of with nodes watching: its queue's container and
// the nodes go with the next cycles, whatever the watched objects do; moved
// from: the entries and their observations go with the move, the source a
// new empty container; cleared: a new queue; swapped (by moves): each
// container's dead go from it alone
TEST(WeakContainersQueue_Tests, LetGoOfMovedFromClearedAndSwapped) {
    settle_heap();
    vector<tracked_ptr<Obj>> live;
    for (int i = 0; i < 64; ++i) {
        live.push_back(make_tracked<Obj>(i));
    }
    const size_t base = watching();
    off_frame([&] {
        weak_map<Obj, int> m;
        for (auto& o : live) {
            m[o] = o->value;
        }
        collector::force_collect(true);
        EXPECT_EQ(watching(), base + 64);
    });
    settle_heap();
    EXPECT_EQ(watching(), base) << "the nodes of a container let go of";

    weak_map<Obj, int> a, b;
    off_frame([&] {
        for (int i = 0; i < 32; ++i) {
            a[live[(size_t)i]] = i;
            b[live[(size_t)(32 + i)]] = 32 + i;
        }
        weak_map<Obj, int> moved(std::move(a));
        EXPECT_TRUE(a.empty());
        a = std::move(b);                  // a holds b's, b is empty
        b = std::move(moved);              // b holds a's first entries
        std::swap(a, b);                   // back: a its own, b its own
    });
    for (int i = 0; i < 32; ++i) {
        EXPECT_EQ(a[live[(size_t)i]], i);
        EXPECT_EQ(b[live[(size_t)(32 + i)]], 32 + i);
    }
    settle_heap();
    EXPECT_EQ(watching(), base + 64) << "one node an object, the moved queues' alone";
    // half of each dies: each map erases its own
    off_frame([&] {
        for (int i = 0; i < 64; i += 2) {
            live[(size_t)i] = nullptr;
        }
    });
    settle_heap();
    EXPECT_EQ(a.sweep(), 16u);
    EXPECT_EQ(b.sweep(), 16u);
    EXPECT_EQ(a.size(), 16u);
    EXPECT_EQ(b.size(), 16u);
    EXPECT_EQ(watching(), base + 32) << "the dead objects' nodes published";
    // cleared: the observations dropped with a new queue; an object
    // inserted after is watched by it, and its death erases its entry
    a.clear();
    EXPECT_TRUE(a.empty());
    settle_heap();
    EXPECT_EQ(watching(), base + 16) << "a's nodes gone with its old queue";
    off_frame([&] {
        tracked_ptr dropped = make_tracked<Obj>(7);
        a[dropped] = 7;
    });
    settle_heap();
    EXPECT_EQ(a.sweep(), 1u);
    EXPECT_TRUE(a.empty());
    b.clear();
    b.clear();                             // an empty container keeps its queue
}

// The key of the object erased alive last waits in a word of the table's own
// (the ones before it in the set of erased keys): a move takes it with the
// queue whose node watches the object, leaving the moved-from table none, so
// that the object inserted there is watched by the new queue; a clear()
// drops it with the old queue; a published key finds it and erases nothing
TEST(WeakContainersQueue_Tests, TheLastErasedKeyMovesWithItsQueue) {
    settle_heap();
    tracked_ptr kept = make_tracked<Obj>(1);
    const size_t base = watching();
    weak_map<Obj, int> a;
    off_frame([&] {
        a[kept] = 1;
        EXPECT_EQ(a.erase(kept), 1u);      // its key kept, its node watching
        weak_map<Obj, int> b(std::move(a));
        a[kept] = 2;                       // a's new queue watches it
        b[kept] = 3;                       // b's node watches it still: no second
        settle_heap();
        EXPECT_EQ(watching(), base + 2) << "b's node and a's new queue's";
        EXPECT_EQ(a.erase(kept), 1u);
        a.clear();                         // the key dropped with a's queue
        a[kept] = 4;                       // a's newest queue watches it
        settle_heap();
        EXPECT_EQ(watching(), base + 2) << "b's node and a's newest";
        EXPECT_EQ(b.erase(kept), 1u);      // b keeps the key
    });
    settle_heap();
    EXPECT_EQ(watching(), base + 1) << "b's queue gone with b, a's node alone";
    kept = nullptr;
    settle_heap();
    EXPECT_EQ(a.sweep(), 1u);
    EXPECT_TRUE(a.empty());
    EXPECT_EQ(watching(), base);
}

// The moved-from table keeps no key of the source's: an object whose key
// waited in the source's word, inserted into the moved-from table, is watched
// by its new queue, and its death erases its entry there; the move
// constructor and the move assignment alike
TEST(WeakContainersQueue_Tests, TheMovedFromTableWatchesTheObjectOfItsOldWord) {
    for (int form = 0; form < 2; ++form) {
        settle_heap();
        weak_map<Obj, int> a;
        weak_set<Obj> s;
        off_frame([&] {
            tracked_ptr x = make_tracked<Obj>(1);
            a[x] = 1;
            s.insert(x);
            EXPECT_EQ(a.erase(x), 1u);         // x's key in a's word
            EXPECT_EQ(s.erase(x), 1u);
            if (form == 0) {
                weak_map<Obj, int> b(std::move(a));
                weak_set<Obj> t(std::move(s));
                a[x] = 2;                      // a's new queue must watch x
                s.insert(x);
            } else {
                weak_map<Obj, int> b;
                weak_set<Obj> t;
                b = std::move(a);
                t = std::move(s);
                a[x] = 2;
                s.insert(x);
            }
        });
        settle_heap();
        EXPECT_EQ(a.sweep(), 1u) << "form " << form << ": the moved-from map never learns of the death";
        EXPECT_TRUE(a.empty()) << "form " << form;
        EXPECT_EQ(s.sweep(), 1u) << "form " << form << ": the moved-from set never learns of the death";
        EXPECT_TRUE(s.empty()) << "form " << form;
    }
}

namespace {
    // n distinct objects inserted and erased while they live, never inserted
    // again: the managed bytes the container holds for them while they live
    // (its table emptied), and what it still holds after they died and
    // their keys came, both against the container before them. The keys
    // taken by changing calls (an erase of an object it has no entry for,
    // n / 8 + 2 of them) or by one sweep(), which takes most of them before
    // its walk
    struct ErasedAlive {
        long while_alive = 0;
        long after_death = 0;
        size_t swept = 0;
    };

    template<class C, class Insert>
    SGCL_NOINLINE ErasedAlive erased_alive_bytes(int n, bool by_calls, Insert insert) {
        ErasedAlive r;
        tracked_ptr holder = make_tracked<C>();
        tracked_ptr objects = make_tracked<vector<tracked_ptr<Obj>>>();
        objects->reserve((size_t)n);
        settle_heap();
        const long before = (long)collector::get_statistics().live_bytes;
        off_frame([&] {
            for (int i = 0; i < n; ++i) {
                objects->push_back(make_tracked<Obj>(i));
            }
        });
        settle_heap();
        const long with_objects = (long)collector::get_statistics().live_bytes;
        off_frame([&] {
            for (auto& o : *objects) {
                insert(*holder, o);
            }
            for (auto& o : *objects) {
                EXPECT_GE(holder->erase(o), 1u);
            }
        });
        settle_heap();
        EXPECT_TRUE(holder->empty());
        r.while_alive = (long)collector::get_statistics().live_bytes - with_objects;
        objects->clear();
        settle_heap();
        if (by_calls) {
            tracked_ptr probe = make_tracked<Obj>(-1);
            for (int i = 0; i < n / 8 + 2; ++i) {
                EXPECT_EQ(holder->erase(probe), 0u);
            }
        }
        r.swept = holder->sweep();
        settle_heap();
        r.after_death = (long)collector::get_statistics().live_bytes - before;
        return r;
    }

    template<class C, class Insert>
    void check_erased_alive(const char* what, Insert insert) {
        // While they live, an object: its watching node (16 bytes) and the
        // cell of its kept key (8), the kept key's node in the set of erased
        // keys (24) and its share of the set's buckets (8 bytes a bucket, up
        // to two buckets an object at a load factor of 1 after a doubling),
        // and the share of the emptied table's buckets (the same 16 at
        // most): 16 + 8 + 24 + 16 + 16 = 80 bytes, 112 with a slack of 32 for
        // the buckets' rounding to their size classes and the pages. After
        // the deaths and their keys: the nodes, the cells and the set's nodes
        // given back, the two tables' buckets alone kept at their peak (16 +
        // 16 bytes an object at most), 40 with a slack of 8. A kept key that
        // never leaves stays 32 bytes an object more.
        // Under the address sanitizer an object's slot is its bytes rounded
        // to the 8-byte granule and a redzone of 16 past them (page_info.h:
        // SlotSize), so each of the three objects an object erased alive
        // keeps (the node, the cell, the set's node: 16, 8 and 24 bytes)
        // takes 16 more: 48 more an object while they live, measured 116
        // and 113 against 68 and 65 (DESIGN 1667). After the deaths only
        // buckets stay, whose buffers keep the bound
#if defined(SGCL_ASAN)
        constexpr long Redzones = 3 * 16;
#else
        constexpr long Redzones = 0;
#endif
        constexpr long Alive = 112 + Redzones, Dead = 40;
        // The first run of a type takes its pages from the heap and keeps
        // them for the runs after it (176 B an object while they live and 92
        // after their deaths, in a process that ran this test alone under
        // the sanitizer): one run warms them, not measured
        (void)erased_alive_bytes<C>(16384, true, insert);
        // 16 384 and 65 536 objects: the live bytes move by pages of 64
        // KiB, 4 bytes an object and 1 at these counts (16 at 4096)
        for (int n : {16384, 65536}) {
            for (bool by_calls : {true, false}) {
                auto r = erased_alive_bytes<C>(n, by_calls, insert);
                std::printf("%s, %d objects erased alive: %.1f B an object while they live, %.1f after their deaths (%s)\n", what,
                            n, double(r.while_alive) / n, double(r.after_death) / n, by_calls ? "changing calls" : "sweep");
                EXPECT_LE(r.while_alive, Alive * n) << what << " n = " << n << ": " << r.while_alive / n << " B an object";
                EXPECT_GT(r.while_alive, 24L * n) << what << " n = " << n << ": the nodes and cells are counted";
                EXPECT_EQ(r.swept, 0u) << what << ": a kept key erased an entry";
                EXPECT_LE(r.after_death, Dead * n) << what << " n = " << n << (by_calls ? ", changing calls" : ", sweep") << ": "
                                                   << r.after_death / n << " B an object kept after the deaths";
            }
        }
    }
}

// The keys of objects erased alive leave with the objects: n and 4n distinct
// objects inserted and erased alive, each container: what they cost while
// they live, by a stated bound an object, and what is left after their
// deaths, their keys taken by changing calls or by one sweep(): the buckets
// alone
TEST(WeakContainersQueue_Tests, TheKeysOfObjectsErasedAliveLeaveWithTheObjects) {
    using M = weak_map<Obj, int>;
    using MM = weak_multimap<Obj, int>;
    using S = weak_set<Obj>;
    check_erased_alive<M>("weak_map", [](M& c, const tracked_ptr<Obj>& o) { c[o] = 1; });
    check_erased_alive<MM>("weak_multimap", [](MM& c, const tracked_ptr<Obj>& o) { c.emplace(o, 1); });
    check_erased_alive<S>("weak_set", [](S& c, const tracked_ptr<Obj>& o) { c.insert(o); });
}

namespace {
    // A value that records the addresses of the values destroyed, and counts
    // the copies made from one of them: a copy that reads a value its own
    // call destroyed first
    struct Witness {
        explicit Witness(int v) noexcept : value(v) {}
        Witness(const Witness& o) : value(read(o)) {}
        Witness& operator=(const Witness& o) {
            value = read(o);
            return *this;
        }
        ~Witness() { graves.push_back(hide(this)); }
        static int read(const Witness& o) {
            for (auto g : graves) {
                if (g == hide(&o)) {
                    ++read_dead;
                    return -1;               // never read: the object is gone
                }
            }
            return o.value;
        }
        int value;
        inline static std::vector<uintptr_t> graves;
        inline static int read_dead = 0;
    };

    // The value of an entry whose object is let go of, published by the
    // collections before the call that reads it
    template<class C>
    SGCL_NOINLINE const Witness* dropped_value(C& c, int v) {
        const Witness* value = nullptr;
        off_frame([&] {
            tracked_ptr dropped = make_tracked<Obj>(v);
            auto it = c.emplace(dropped, v);
            if constexpr (requires { it.first; }) {
                value = &it.first->value;
            } else {
                value = &it->value;
            }
        });
        return value;
    }
}

// A call that copies a value given by reference reads it before it erases
// anything: the reference may be the value of an entry whose object died and
// whose key waits (RULES 7, aliasing), which the call's purge destroys; on
// the old code the purge ran first and the copy read a destroyed value
TEST(WeakContainersQueue_Tests, AValueOfAnEntryWhoseKeyWaitsIsReadBeforeThePurge) {
    settle_heap();
    weak_map<Obj, Witness> m;
    weak_multimap<Obj, Witness> mm;
    tracked_ptr kept = make_tracked<Obj>(-1);
    tracked_ptr other = make_tracked<Obj>(-2);
    m.emplace(other, 0);
    const Witness* in_map = dropped_value(m, 7);
    const Witness* in_multi = dropped_value(mm, 9);
    settle_heap();
    Witness::graves.clear();
    Witness::read_dead = 0;
    // insert(object, const T&): a new entry made from the dead entry's value
    m.insert(kept, *in_map);
    EXPECT_EQ(Witness::read_dead, 0) << "insert read a value its purge destroyed";
    EXPECT_EQ(m.find(kept)->value.value, 7);
    // insert_or_assign over an entry the object has: the assignment
    const Witness* again = dropped_value(m, 8);
    settle_heap();
    Witness::graves.clear();
    m.insert_or_assign(other, *again);
    EXPECT_EQ(Witness::read_dead, 0) << "insert_or_assign read a value its purge destroyed";
    EXPECT_EQ(m.find(other)->value.value, 8);
    mm.insert(kept, *in_multi);
    EXPECT_EQ(Witness::read_dead, 0) << "weak_multimap::insert read a value its purge destroyed";
    EXPECT_EQ(mm.find(kept)->value.value, 9);
    EXPECT_EQ(m.sweep(), 0u);
    EXPECT_EQ(m.size(), 2u);
    EXPECT_EQ(mm.size(), 1u);
    Witness::graves.clear();
}

namespace {
    // implicit from an int, so that insert_or_assign may assign one
    struct Thrower {
        Thrower(int v) : value(v) {
            if (v < 0) {
                throw std::runtime_error("refused");
            }
        }
        int value;
    };
}

// An insertion whose value's constructor throws leaves the map as it was,
// the dead entries whose keys wait included: the purge follows the call's
// own work
TEST(WeakContainersQueue_Tests, AThrowingValueLeavesTheMapAsItWas) {
    settle_heap();
    weak_map<Obj, Thrower> m;
    weak_multimap<Obj, Thrower> mm;
    tracked_ptr kept = make_tracked<Obj>(-1);
    off_frame([&] {
        fill_dropped(m, 20, [](auto& c, const tracked_ptr<Obj>& o, int i) { c.emplace(o, i); });
        fill_dropped(mm, 20, [](auto& c, const tracked_ptr<Obj>& o, int i) { c.emplace(o, i); });
    });
    settle_heap();
    EXPECT_THROW(m.emplace(kept, -1), std::runtime_error);
    EXPECT_EQ(m.size(), 20u) << "the dead entries erased before the throw";
    EXPECT_FALSE(m.contains(kept));
    EXPECT_THROW(m.insert_or_assign(kept, -1), std::runtime_error);
    EXPECT_EQ(m.size(), 20u);
    EXPECT_THROW(mm.emplace(kept, -1), std::runtime_error);
    EXPECT_EQ(mm.size(), 20u);
    EXPECT_EQ(m.sweep(), 20u);
    EXPECT_EQ(mm.sweep(), 20u);
    // the object's entry made after a throw, its death erasing it
    off_frame([&] {
        tracked_ptr dropped = make_tracked<Obj>(5);
        EXPECT_THROW(m.emplace(dropped, -1), std::runtime_error);
        m.emplace(dropped, 5);
    });
    settle_heap();
    EXPECT_EQ(m.sweep(), 1u);
    EXPECT_TRUE(m.empty());
}

namespace {
    // A value whose destruction, the Nth of the test, runs a whole cycle: the
    // cycle that finds the objects let go of meanwhile unreachable and
    // publishes their keys while sweep() walks the table
    struct CycleInTheWalk {
        explicit CycleInTheWalk(int v) noexcept : value(v) {}
        CycleInTheWalk(const CycleInTheWalk&) = delete;
        CycleInTheWalk& operator=(const CycleInTheWalk&) = delete;
        ~CycleInTheWalk() {
            if (++destroyed == at && stepper) {
                stepper->full(true);
                stepper->finish_cycle();
            }
        }
        int value;
        inline static size_t destroyed = 0;
        inline static size_t at = 0;
        inline static collector::stepper* stepper = nullptr;
    };
}

// sweep() takes the keys published while it runs: the objects let go of
// before it, whose cycle runs inside its walk after the walk passed their
// entries, are erased by its last take of the queue, not left to the next
// call; the queue is then empty
TEST(WeakContainersQueue_Tests, SweepTakesTheKeysPublishedWhileItWalks) {
    constexpr int Late = 100, Dead = 400;
    settle_heap();
    weak_map<Obj, CycleInTheWalk> m;
    vector<tracked_ptr<Obj>> late, live;
    off_frame([&] {
        for (int i = 0; i < Late; ++i) {       // first in the table's order: the walk passes them first
            late.push_back(make_tracked<Obj>(i));
            m.emplace(late.back(), i);
        }
        for (int i = 0; i < 20; ++i) {
            live.push_back(make_tracked<Obj>(1000 + i));
            m.emplace(live.back(), 1000 + i);
        }
        fill_dropped(m, Dead, [](auto& c, const tracked_ptr<Obj>& o, int i) { c.emplace(o, i); });
    });
    settle_heap();                             // the Dead keys published
    ASSERT_EQ(m.size(), (size_t)(Late + 20 + Dead));
    size_t swept = 0;
    {
        collector::stepper st;
        st.helpers(0);
        off_frame([&] { late.clear(); });
        collector::clear_stack();
        CycleInTheWalk::destroyed = 0;
        CycleInTheWalk::at = Dead;             // the last of the dead the walk erases
        CycleInTheWalk::stepper = &st;
        swept = m.sweep();
        CycleInTheWalk::stepper = nullptr;
    }
    EXPECT_GE(CycleInTheWalk::destroyed, (size_t)Dead);
    EXPECT_EQ(swept, (size_t)(Late + Dead)) << "the keys published while sweep() walked are taken by it";
    EXPECT_EQ(m.size(), live.size());
    EXPECT_EQ(m.sweep(), 0u) << "the queue left empty";
}

namespace {
    struct Holder {
        weak_map<Obj, tracked_ptr<Holder>> map;
        weak_multimap<Obj, tracked_ptr<Holder>> multi;
        weak_set<Obj> set;
        inline static sgcl::atomic<int> alive = {0};
        Holder() { ++alive; }
        ~Holder() { --alive; }
    };
}

// RULES 11.10: a container whose values reach back to the object that holds
// it, and whose key objects hold that object too: after the program lets go,
// nothing of either is alive
TEST(WeakContainersQueue_Tests, ACycleThroughTheValuesIsCollected) {
    settle_heap();
    const int objects = Obj::alive.load();
    const int holders = Holder::alive.load();
    const size_t base = watching();
    off_frame([&] {
        tracked_ptr holder = make_tracked<Holder>();
        for (int i = 0; i < 10; ++i) {
            tracked_ptr key = make_tracked<Obj>(i);
            holder->map[key] = holder;     // the value reaches back to the holder
            holder->multi.emplace(key, holder);
            holder->set.insert(key);
            holder->map[key]->map.find(key);
        }
    });
    settle_heap();
    EXPECT_EQ(Holder::alive.load(), holders);
    EXPECT_EQ(Obj::alive.load(), objects);
    EXPECT_EQ(watching(), base);
}
