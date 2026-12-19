//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// concurrent::weak_map, concurrent::weak_set: the weak containers shared by
// any number of threads; an entry whose object is gone is dead, the
// inserting threads sweep the dead ones out.
#include <tests/types.h>
#include <tests/common/linearity.h>
#include <tests/concurrent/split_list_check.h>
#include <tests/concurrent/together.h>

#include <algorithm>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

namespace {
    struct Node {
        explicit Node(int v) : value(v) { ++alive; }
        ~Node() { value = -1; --alive; }
        int value;
        tracked_ptr<Node> next;
        inline static sgcl::atomic<int> alive = {0};
    };

    using Check = concurrent::detail::SplitListCheck;
}

TEST(ConcurrentWeakMap_Tests, ValuesAreFoundByTheObject) {
    concurrent::weak_map<Node, std::string> names;
    tracked_ptr a = make_tracked<Node>(1);
    tracked_ptr b = make_tracked<Node>(2);
    EXPECT_TRUE(names.empty());
    auto [it, inserted] = names.insert(a, "a");
    EXPECT_TRUE(inserted);
    EXPECT_EQ(it->key, a);
    EXPECT_EQ(it->value, "a");
    EXPECT_FALSE(names.insert(a, "again").second);
    EXPECT_EQ(names.find(a)->value, "a");
    EXPECT_TRUE(names.try_emplace(b, 3, 'b').second);
    EXPECT_FALSE(names.emplace(b, "no").second);
    EXPECT_EQ(names.size(), 2u);
    EXPECT_EQ(names.find(b)->value, "bbb");
    EXPECT_TRUE(names.contains(a));
    EXPECT_EQ(names.count(b), 1u);
    EXPECT_EQ(names.erase(a), 1u);
    EXPECT_EQ(names.erase(a), 0u);
    EXPECT_FALSE(names.contains(a));
    EXPECT_TRUE(names.find(a) == names.end());
    EXPECT_EQ(names.size(), 1u);
    std::set<std::string> seen;
    for (auto [key, value] : names) {
        seen.insert(value);
    }
    EXPECT_EQ(seen, (std::set<std::string>{"bbb"}));
    names.clear();
    EXPECT_TRUE(names.empty());
    EXPECT_EQ(names.size(), 0u);
}

TEST(ConcurrentWeakMap_Tests, ANullPointerHasNoEntry) {
    concurrent::weak_map<Node, int> counts;
    tracked_ptr<Node> null;
    EXPECT_FALSE(counts.contains(null));
    EXPECT_EQ(counts.count(null), 0u);
    EXPECT_EQ(counts.erase(null), 0u);
    EXPECT_TRUE(counts.find(null) == counts.end());
    concurrent::weak_set<Node> objects;
    EXPECT_FALSE(objects.contains(null));
    EXPECT_TRUE(objects.find(null) == objects.end());
}

TEST(ConcurrentWeakMap_Tests, TheMapDoesNotKeepItsObjectsAlive) {
    settle_heap();
    const int before = Node::alive.load();
    concurrent::weak_map<Node, std::string> names;
    tracked_ptr<Node> kept;
    off_frame([&] {                        // the allocations in frames of their own: the test frame keeps exact words only
        kept = make_tracked<Node>(1);
        names.insert(kept, "kept");
        tracked_ptr dropped = make_tracked<Node>(2);
        names.insert(dropped, "dropped");
    });
    EXPECT_EQ(Node::alive.load(), before + 2);
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1);
    EXPECT_EQ(names.size(), 2u);           // the dead entry is still counted
    int seen = 0;
    for (auto entry : names) {             // and not visited
        ++seen;
        EXPECT_EQ(entry.key, kept);
        EXPECT_EQ(entry.value, "kept");
    }
    EXPECT_EQ(seen, 1);
    EXPECT_EQ(names.sweep(), 1u);
    EXPECT_EQ(names.size(), 1u);
    EXPECT_EQ(names.sweep(), 0u);
    EXPECT_EQ(names.find(kept)->value, "kept");
}

TEST(ConcurrentWeakMap_Tests, ADeadEntryDoesNotBlockTheSlotsNextObject) {
    // The slots of dead objects are handed out again; the entries left for
    // the old objects must not be found for the new ones. Enough objects
    // to fill pages, so that the freed slots are taken before the sweeps
    // run by themselves would have dropped the entries.
    settle_heap();
    constexpr int Count = 16384;
    concurrent::weak_map<Node, int> ids;
    std::set<uintptr_t> old_addresses;
    vector<tracked_ptr<Node>> kept;        // one in a while: the pages are not emptied entirely
    off_frame([&] {
        for (int i = 0; i < Count; ++i) {
            tracked_ptr dropped = make_tracked<Node>(i);
            ids.try_emplace(dropped, -1);
            old_addresses.insert(hide(dropped.get()));
            if (i % 256 == 0) {
                kept.push_back(dropped);
            }
        }
    });
    settle_heap();
    const auto dead = ids.size();          // the sweeps have not dropped all of them
    EXPECT_GT(dead, kept.size());
    int reused = 0;
    vector<tracked_ptr<Node>> fresh;
    for (int i = 0; i < Count; ++i) {
        tracked_ptr node = make_tracked<Node>(Count + i);
        reused += (int)old_addresses.count(hide(node.get()));
        EXPECT_FALSE(ids.contains(node));
        EXPECT_TRUE(ids.try_emplace(node, i).second);
        EXPECT_EQ(ids.find(node)->value, i);
        EXPECT_EQ(ids.count(node), 1u);
        fresh.push_back(node);
    }
    EXPECT_GT(reused, 0);                  // the case under test occurred
    ids.sweep();
    EXPECT_EQ(ids.size(), (size_t)Count + kept.size());
    for (int i = 0; i < Count; ++i) {
        EXPECT_EQ(ids.find(fresh[i])->value, i);
    }
}

TEST(ConcurrentWeakMap_Tests, TheInsertionsSweepTheDeadEntriesByThemselves) {
    settle_heap();
    concurrent::weak_map<Node, int> counts;
    off_frame([&] {
        for (int i = 0; i < 100; ++i) {
            tracked_ptr dropped = make_tracked<Node>(i);
            counts.try_emplace(dropped, i);
        }
    });
    settle_heap();
    EXPECT_LE(counts.size(), 100u);
    tracked_ptr kept = make_tracked<Node>(-1);
    counts.try_emplace(kept, 0);
    off_frame([&] {
        for (int i = 0; i < 200; ++i) {
            tracked_ptr dropped = make_tracked<Node>(i);
            counts.try_emplace(dropped, i);
        }
    });
    settle_heap();
    const auto before = counts.size();
    off_frame([&] {
        for (int i = 0; i < 400; ++i) {    // more insertions than entries: a sweep ran
            tracked_ptr dropped = make_tracked<Node>(i);
            counts.try_emplace(dropped, i);
        }
    });
    EXPECT_LT(counts.size(), before + 400);
    EXPECT_EQ(counts.find(kept)->value, 0);
    settle_heap();
    counts.sweep();
    EXPECT_EQ(counts.size(), 1u);
}

TEST(ConcurrentWeakMap_Tests, AValueHoldingItsKeyKeepsTheEntryAlive) {
    settle_heap();
    const int before = Node::alive.load();
    concurrent::weak_map<Node, tracked_ptr<Node>> self;
    off_frame([&] {
        tracked_ptr dropped = make_tracked<Node>(1);
        self.try_emplace(dropped, dropped);   // the documented pitfall: the value is traced, the key lives
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1);
    EXPECT_EQ(self.sweep(), 0u);
    off_frame([&] {                        // the walk and the clear in a frame below: the node cleared out is a managed object, and a word of it left in this frame would keep it, and the key with it
        for (auto [key, value] : self) {
            EXPECT_EQ(key, value);
            EXPECT_EQ(value->value, 1);
        }
        self.clear();
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
}

TEST(ConcurrentWeakMap_Tests, ErasingThroughAnIteratorReturnsTheNextLiveEntry) {
    settle_heap();
    concurrent::weak_map<Node, int> counts;
    tracked_ptr<Node> a, b;
    off_frame([&] {
        a = make_tracked<Node>(1);
        b = make_tracked<Node>(2);
        counts.try_emplace(a, 1);
        counts.try_emplace(b, 2);
        tracked_ptr dropped = make_tracked<Node>(3);
        counts.try_emplace(dropped, 3);
    });
    settle_heap();
    int seen = 0;
    for (auto it = counts.begin(); it != counts.end();) {
        ++seen;
        it = counts.erase(it);
    }
    EXPECT_EQ(seen, 2);
    EXPECT_EQ(counts.sweep(), 1u);
    EXPECT_TRUE(counts.empty());
}

TEST(ConcurrentWeakMap_Tests, MapInsideManagedObject) {
    settle_heap();
    const int before = Node::alive.load();
    struct Holder {
        concurrent::weak_map<Node, tracked_ptr<Baz>> m;
    };
    tracked_ptr h = make_tracked<Holder>();
    tracked_ptr<Node> kept;
    off_frame([&] {
        kept = make_tracked<Node>(1);
        h->m.try_emplace(kept, make_tracked<Baz>(1));
        tracked_ptr dropped = make_tracked<Node>(2);
        h->m.try_emplace(dropped, make_tracked<Baz>(2));
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1);
    EXPECT_EQ(h->m.find(kept)->value->value, 1);   // the value, traced through the holder
    EXPECT_EQ(h->m.sweep(), 1u);
    EXPECT_EQ(h->m.size(), 1u);
}

// Threads insert objects they then drop, a few kept, in two rounds with
// a collection between. Guarded: a map whose objects die under it grows
// without bound unless its inserting threads sweep it (README: an
// insertion that brings the count since the last sweep to as many as the
// map had entries after it sweeps), and that sweep runs under the other
// threads' insertions. Nothing here rests on the collector running by
// itself: the first round's dropped objects are found dead by the two
// full collections the test requests and waits for, and the second round
// sweeps by the insertion count alone. With N insertions a round, the
// last sweep of the first round left at most I entries (I the insertions
// before its end), and at least N - I came after it; the second round's N
// bring the count to 2N - I >= I, so an insertion of the second round
// sweeps, and every sweep of it drops the first round's dead entries
// (the threads' own force_collect calls only add cycles). Settled, the
// map holds the kept ones
TEST(ConcurrentWeakMap_Tests, ManyThreadsInsertObjectsTheyDrop) {
    settle_heap();
    const int before = Node::alive.load();
    const int threads = 8;
    const int per_thread = 4000;
    concurrent::weak_map<Node, int> m;
    vector<tracked_ptr<Node>> kept;
    sgcl::atomic<size_t> largest = {0};
    off_frame([&] {
        concurrent::queue<tracked_ptr<Node>> kept_by_threads;   // what the threads keep, handed over
        auto round = [&](int base) {
            std::vector<std::thread> ws;
            for (int t = 0; t < threads; ++t) {
                ws.emplace_back([&, t] {
                    for (int i = 0; i < per_thread; ++i) {
                        int k = base + i * threads + t;
                        tracked_ptr node = make_tracked<Node>(k);
                        if (!m.try_emplace(node, k).second) {
                            ADD_FAILURE() << "object " << k << " inserted twice";
                        }
                        if (m.find(node)->value != k) {
                            ADD_FAILURE() << "object " << k << " not found";
                        }
                        if (i % 500 == 0) {
                            kept_by_threads.push(node);
                        }
                        if (i % 500 == 499 && t == 0) {
                            collector::force_collect();
                        }
                        size_t n = m.size();
                        size_t seen = largest.load();
                        while (n > seen && !largest.compare_exchange_weak(seen, n)) {
                        }
                    }
                });
            }
            for (auto& w : ws) {
                w.join();
            }
        };
        round(0);
        collector::force_collect(true);    // the dropped objects of the first round are dead
        collector::force_collect(true);
        const size_t first = m.size();
        round(threads * per_thread);
        EXPECT_LT(m.size(), first + size_t(threads * per_thread));   // the count swept in the second round (above)
        while (auto p = kept_by_threads.try_pop()) {
            kept.push_back(*p);
        }
    });
    EXPECT_LE(largest.load(), size_t(2 * threads * per_thread));
    settle_heap();
    m.sweep();
    EXPECT_EQ(m.size(), kept.size());
    EXPECT_EQ(Node::alive.load(), before + (int)kept.size());
    for (auto& p : kept) {
        EXPECT_EQ(m.find(p)->value, p->value);
    }
    size_t walked = 0;
    for (auto [key, value] : m) {
        ++walked;
        EXPECT_EQ(key->value, value);
    }
    EXPECT_EQ(walked, kept.size());
}

// Threads insert, erase and look up over a shared set of objects, walk the
// map, and let the collector run, while other objects die under the map:
// every value matches its key, exactly one insertion of an object wins,
// and settled, the map holds what the lookups say.
TEST(ConcurrentWeakMap_Tests, ChurnManyThreadsOverSharedObjects) {
    settle_heap();
    const int threads = 8;
    const int range = 1000;
    const int ops = 30000;
    off_frame([&] {
        concurrent::weak_map<Node, int> m;
        vector<tracked_ptr<Node>> objects;
        for (int i = 0; i < range; ++i) {
            objects.push_back(make_tracked<Node>(i));
        }
        sgcl::atomic<bool> bad = {false};
        std::vector<std::thread> ws;
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t] {
                std::mt19937 rng(unsigned(t + 1));
                std::uniform_int_distribution<int> pick(0, range - 1);
                std::uniform_int_distribution<int> op(0, 99);
                for (int i = 0; i < ops; ++i) {
                    tracked_ptr<Node> node = objects[size_t(pick(rng))];
                    int a = op(rng);
                    if (a < 30) {
                        auto [it, ok] = m.try_emplace(node, node->value);
                        if (it->key != node || it->value != node->value) {
                            bad = true;
                        }
                    } else if (a < 50) {
                        m.erase(node);
                    } else if (a < 60) {
                        tracked_ptr dropped = make_tracked<Node>(-1);   // an object that dies under the map
                        m.try_emplace(dropped, -1);
                    } else if (a < 95) {
                        auto it = m.find(node);
                        if (it != m.end() && (it->key != node || it->value != node->value)) {
                            bad = true;
                        }
                    } else if (a < 99) {
                        for (auto [key, value] : m) {   // a walk while the others modify
                            if (key->value != value) {
                                bad = true;
                            }
                        }
                    } else if (t == 0) {
                        collector::force_collect();
                    }
                }
            });
        }
        for (auto& w : ws) {
            w.join();
        }
        EXPECT_FALSE(bad.load());
        collector::force_collect(true);    // the objects dropped by the threads are dead now
        collector::force_collect(true);
        size_t found = 0;
        for (auto& node : objects) {
            if (auto it = m.find(node); it != m.end()) {
                ++found;
                EXPECT_EQ(it->value, node->value);
            }
        }
        size_t walked = 0;
        for (auto [key, value] : m) {
            ++walked;
            EXPECT_EQ(key->value, value);
        }
        EXPECT_EQ(walked, found);
        m.sweep();
        EXPECT_EQ(m.size(), found);
    });
}

TEST(ConcurrentWeakSet_Tests, ObjectsRegisteredWithoutBeingKept) {
    settle_heap();
    const int before = Node::alive.load();
    concurrent::weak_set<Node> seen;
    tracked_ptr a = make_tracked<Node>(1);
    EXPECT_TRUE(seen.insert(a).second);
    EXPECT_FALSE(seen.insert(a).second);
    EXPECT_TRUE(seen.contains(a));
    EXPECT_EQ(*seen.find(a), a);
    off_frame([&] {
        tracked_ptr dropped = make_tracked<Node>(2);
        EXPECT_TRUE(seen.insert(dropped).second);
        EXPECT_EQ(seen.size(), 2u);
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before + 1);
    int visited = 0;
    for (auto object : seen) {
        ++visited;
        EXPECT_EQ(object, a);
        EXPECT_EQ(object->value, 1);
    }
    EXPECT_EQ(visited, 1);
    EXPECT_EQ(seen.sweep(), 1u);
    EXPECT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen.erase(a), 1u);
    EXPECT_TRUE(seen.empty());
}

TEST(ConcurrentWeakSet_Tests, TheIteratorHoldsTheObjectItStandsOn) {
    settle_heap();
    const int before = Node::alive.load();
    concurrent::weak_set<Node> seen;
    off_frame([&] {
        tracked_ptr dropped = make_tracked<Node>(2);
        seen.insert(dropped);
    });
    auto it = seen.begin();                // stands on the object: holds it
    ASSERT_TRUE(it != seen.end());
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_EQ(Node::alive.load(), before + 1);
    off_frame([&] {                        // the copies of the pointer in a frame of their own
        EXPECT_EQ((*it)->value, 2);
        it = seen.end();
    });
    settle_heap();
    EXPECT_EQ(Node::alive.load(), before);
    EXPECT_EQ(seen.sweep(), 1u);
}

// Every thread registers the same objects: one insertion per object wins;
// and objects registered and dropped by the threads in a first round are
// dead by a second, whose insertions sweep them out under the threads.
// The sweep runs when the insertions since the last one reach the count
// the table had then (README, detail/concurrent_weak_table.h), which is
// where the first round's last sweep fell, an interleaving's choice, at
// most every entry of the first round, the shared objects included: the
// second round inserts more than that, so a sweep runs in it whatever the
// interleaving (with as many as the first, a loaded machine left the
// threshold above them and no sweep ran). Guarded: a set whose objects
// die under it grows without bound unless its inserting threads sweep it,
// under the others. The first round's dropped objects are found dead by
// the two full collections the test requests and waits for; nothing rests
// on the collector running by itself
TEST(ConcurrentWeakSet_Tests, ManyThreadsRegisterAndDrop) {
    settle_heap();
    const int before = Node::alive.load();
    const int threads = 8;
    const int shared = 2000;
    const int dropped_per_thread = 3000;
    const int dropped_second = (shared + threads * dropped_per_thread) / threads + 500;
    concurrent::weak_set<Node> s;
    vector<tracked_ptr<Node>> objects;
    sgcl::atomic<int> inserted = {0};
    off_frame([&] {
        for (int i = 0; i < shared; ++i) {
            objects.push_back(make_tracked<Node>(i));
        }
        auto round = [&](int dropped_each) {
            std::vector<std::thread> ws;
            for (int t = 0; t < threads; ++t) {
                ws.emplace_back([&, t] {
                    for (int i = 0; i < shared; ++i) {
                        if (s.insert(objects[size_t(i)]).second) {
                            ++inserted;
                        }
                    }
                    for (int i = 0; i < dropped_each; ++i) {
                        tracked_ptr dropped = make_tracked<Node>(-1);
                        s.insert(dropped);
                        if (i % 500 == 499 && t == 0) {
                            collector::force_collect();
                        }
                    }
                });
            }
            for (auto& w : ws) {
                w.join();
            }
        };
        round(dropped_per_thread);
        collector::force_collect(true);    // the dropped objects of the first round are dead
        collector::force_collect(true);
        const size_t first = s.size();
        ASSERT_LE(first, size_t(shared + threads * dropped_per_thread));
        round(dropped_second);
        EXPECT_LT(s.size(), first + size_t(threads * dropped_second));   // the count swept in the second round (above)
    });
    EXPECT_EQ(inserted.load(), shared);    // one winner per shared object, in the first round
    settle_heap();
    s.sweep();
    EXPECT_EQ(s.size(), size_t(shared));
    EXPECT_EQ(Node::alive.load(), before + shared);
    for (auto& node : objects) {
        EXPECT_TRUE(s.contains(node));
    }
    size_t walked = 0;
    for (auto object : s) {
        ++walked;
        EXPECT_GE(object->value, 0);
    }
    EXPECT_EQ(walked, size_t(shared));
}

// Boundaries (DESIGN 408)

// Empty containers: the walk, the lookups and erasures of a null pointer
// and of an object never entered, sweep and clear of nothing; then one
// entry, erased through its iterator
TEST(ConcurrentWeakMap_Tests, EmptyAndOneEntry) {
    concurrent::weak_map<Node, int> m;
    concurrent::weak_set<Node> s;
    tracked_ptr<Node> null;
    tracked_ptr a = make_tracked<Node>(1);
    EXPECT_TRUE(m.begin() == m.end());
    EXPECT_TRUE(s.begin() == s.end());
    EXPECT_EQ(m.sweep(), 0u);
    EXPECT_EQ(s.sweep(), 0u);
    m.clear();
    s.clear();
    EXPECT_FALSE(m.contains(a));
    EXPECT_EQ(m.erase(a), 0u);
    EXPECT_EQ(s.count(null), 0u);
    EXPECT_EQ(s.erase(null), 0u);
    EXPECT_EQ(s.erase(a), 0u);
    EXPECT_TRUE(s.find(a) == s.end());
    EXPECT_TRUE(m.insert(a, 1).second);
    EXPECT_TRUE(s.insert(a).second);
    EXPECT_TRUE(m.erase(m.begin()) == m.end());
    EXPECT_TRUE(s.erase(s.begin()) == s.end());
    EXPECT_TRUE(m.empty());
    EXPECT_TRUE(s.empty());
    EXPECT_EQ(m.size() + s.size(), 0u);
}

// The container's own entry as the argument: the key an iterator gives
// back to insert, find and erase; a value read from the entry inserted
// under another object
TEST(ConcurrentWeakMap_Tests, ItsOwnEntryAsTheArgument) {
    concurrent::weak_map<Node, std::string> m;
    concurrent::weak_set<Node> s;
    tracked_ptr a = make_tracked<Node>(1);
    tracked_ptr b = make_tracked<Node>(2);
    m.insert(a, std::string(64, 'a'));
    s.insert(a);
    auto it = m.begin();
    EXPECT_FALSE(m.insert(it->key, "other").second);
    EXPECT_TRUE(m.insert(b, it->value).second);
    EXPECT_EQ(m.find(b)->value, std::string(64, 'a'));
    EXPECT_FALSE(s.insert(*s.begin()).second);
    EXPECT_EQ(s.erase(*s.begin()), 1u);
    EXPECT_EQ(m.erase(m.find(a)->key), 1u);
    EXPECT_EQ(m.size(), 1u);
    EXPECT_TRUE(s.empty());
}

// Threads at one object, many rounds: two insertions of it make one
// entry, two erasures of it erase once, in both containers
TEST(ConcurrentWeakMap_Tests, ThreadsAtOneObject) {
    concurrent::weak_map<Node, int> m;
    concurrent::weak_set<Node> s;
    tracked_ptr a = make_tracked<Node>(1);
    for (int round = 0; round < together::Rounds; ++round) {
        std::atomic<int> inserted = {0}, erased = {0};
        together::run(4, [&](int i) {
            inserted += int(m.try_emplace(a, i).second);
            inserted += int(s.insert(a).second);
        });
        EXPECT_EQ(inserted.load(), 2);
        EXPECT_EQ(m.size(), 1u);
        EXPECT_EQ(s.size(), 1u);
        together::run(4, [&](int) {
            erased += int(m.erase(a));
            erased += int(s.erase(a));
        });
        EXPECT_EQ(erased.load(), 2);
        EXPECT_TRUE(m.empty());
        EXPECT_TRUE(s.empty());
    }
}

// sweep against sweep and against insertions: one sweep runs at a time
// (the other returns 0 at once), and no live entry is ever swept
TEST(ConcurrentWeakMap_Tests, SweepsAgainstEachOtherAndInsertions) {
    concurrent::weak_set<Node> s;
    sgcl::vector<tracked_ptr<Node>> kept;
    for (int i = 0; i < 64; ++i) {
        kept.push_back(make_tracked<Node>(i));
        s.insert(kept.back());
    }
    for (int round = 0; round < together::Rounds / 10; ++round) {
        together::run(3, [&](int i) {
            if (i < 2) {
                EXPECT_EQ(s.sweep(), 0u);   // nothing dead: every object is held
            } else {
                for (auto& p : kept) {
                    s.insert(p);
                }
            }
        });
        EXPECT_EQ(s.size(), kept.size());
    }
}

// The key (DESIGN 1380, question 6; package 1392)

// The tables are keyed by the weak pointer alone, hashed where they need it
// by the address its cell keeps: a map's entry is the weak pointer and the
// value (16 bytes beside the node's 24 with a long, against 24 when the key
// carried its hash), a set's the weak pointer (8 against 16)
TEST(ConcurrentWeakMap_Tests, TheKeyIsTheWeakPointerAlone) {
    using MapTable = std::remove_reference_t<decltype(Check::table(std::declval<concurrent::weak_map<Node, long>&>()))>;
    using SetTable = std::remove_reference_t<decltype(Check::table(std::declval<concurrent::weak_set<Node>&>()))>;
    static_assert(std::is_same_v<MapTable::key_type, weak_ptr<Node>>);
    static_assert(std::is_same_v<SetTable::key_type, weak_ptr<Node>>);
    static_assert(sizeof(MapTable::value_type) == 16);
    static_assert(sizeof(SetTable::value_type) == 8);
    // the hash of a live key is the hash of a strong pointer to its object
    concurrent::weak_map<Node, long> m;
    tracked_ptr a = make_tracked<Node>(1);
    m.try_emplace(a, 1);
    auto& table = Check::table(m);
    EXPECT_EQ(table.hash_function()(table.begin()->first), table.hash_function()(a));
    EXPECT_EQ(table.hash_function()(table.begin()->first), table.hash_function()(a.get()));
}

// An entry is found and erased by an expired weak pointer of the program's
// own (a cell of its own, not the entry's) after the collection that found
// its object dead: the key hashes as it did at the insertion, from the
// address the cell keeps, and equals the entry's key, both expired at one
// address. Through the table, keyed by weak pointers: the containers'
// lookups take a strong pointer. Fails where the hash of a key changes at
// its expiry (the lookup goes to another bucket, or another split key)
TEST(ConcurrentWeakMap_Tests, AnExpiredWeakPointerFindsAndErasesItsEntry) {
    settle_heap();
    concurrent::weak_map<Node, int> m;
    concurrent::weak_set<Node> s;
    constexpr int Count = 256;
    sgcl::vector<weak_ptr<Node>> dead;
    sgcl::vector<tracked_ptr<Node>> kept;
    sgcl::vector<tracked_ptr<Node>> doomed;   // held through the insertions, so that no insertion's sweep takes an entry
    off_frame([&] {
        for (int i = 0; i < Count; ++i) {
            tracked_ptr node = make_tracked<Node>(i);
            m.try_emplace(node, i);
            s.insert(node);
            if (i % 2) {
                kept.push_back(node);
            } else {
                doomed.push_back(node);
                dead.push_back(weak_ptr<Node>(node));
            }
        }
        doomed.clear();
    });
    settle_heap();
    auto& mt = Check::table(m);
    auto& st = Check::table(s);
    ASSERT_EQ(mt.size(), size_t(Count));
    for (auto& w : dead) {
        ASSERT_TRUE(w.expired());
        EXPECT_EQ(mt.count(w), 1u);
        EXPECT_EQ(st.count(w), 1u);
        auto it = mt.find(w);
        ASSERT_TRUE(it != mt.end());
        EXPECT_TRUE(it->first == w);
        EXPECT_TRUE(it->first.expired());
    }
    for (auto& p : kept) {
        EXPECT_EQ(m.find(p)->value, p->value);
    }
    for (auto& w : dead) {
        EXPECT_EQ(mt.erase(w), 1u);
        EXPECT_EQ(st.erase(w), 1u);
        EXPECT_EQ(mt.erase(w), 0u);
        EXPECT_EQ(mt.count(w), 0u);
    }
    EXPECT_EQ(Check::marked(mt), 0u);
    EXPECT_EQ(Check::marked(st), 0u);
    EXPECT_EQ(m.size(), kept.size());
    EXPECT_EQ(s.size(), kept.size());
    EXPECT_EQ(m.sweep(), 0u);              // nothing dead left
    EXPECT_EQ(s.sweep(), 0u);
    for (auto& p : kept) {
        EXPECT_EQ(m.find(p)->value, p->value);
        EXPECT_TRUE(s.contains(p));
    }
    EXPECT_EQ(Check::consistent(mt), "");
    EXPECT_EQ(Check::consistent(st), "");
}

// Objects under 16 bytes apart share a hash (weak_hash leaves out the
// address's four low bits) and so a split key: the table tells them apart
// by equality, alive and after half of them died, and the structure's check
// takes a run of one split key as a list in order (package 1392, round 1:
// the check refused it before, though the table serves it). The objects are
// 4-byte slots side by side, but under the address sanitizer a pool slot is
// the object rounded to 8 bytes and a redzone of 16 bytes or more
// (core/detail/page_info.h: SlotSize), 24 bytes for an int, so no two live
// objects share a hash there: the test then expects no run, and the rest of
// it holds alike. The assertions inside the frame are EXPECTs, so that the
// doomed objects are let go on every path
TEST(ConcurrentWeakMap_Tests, ObjectsOfOneHashAreToldApartAliveAndDead) {
    settle_heap();
    concurrent::weak_map<int, int> m;
    auto& mt = Check::table(m);
    constexpr int Count = 1024;
    sgcl::vector<tracked_ptr<int>> kept;
    sgcl::vector<weak_ptr<int>> dead;
    sgcl::vector<tracked_ptr<int>> doomed;   // held through the insertions, so that no insertion's sweep takes an entry
    off_frame([&] {
        for (int i = 0; i < Count; ++i) {
            tracked_ptr p = make_tracked<int>(i);
            EXPECT_TRUE(m.try_emplace(p, i).second);
            if (i % 2) {
                kept.push_back(p);
            } else {
                doomed.push_back(p);
                dead.push_back(weak_ptr<int>(p));
            }
        }
#if defined(SGCL_ASAN)
        EXPECT_EQ(Check::ties(mt), 0u) << "slots of 24 bytes under the address sanitizer share no 16-byte group";
#else
        EXPECT_GT(Check::ties(mt), 0u) << "no two objects of 4 bytes under 16 bytes apart";
#endif
        EXPECT_EQ(Check::consistent(mt), "");
        for (auto& p : doomed) {
            auto it = m.find(p);
            EXPECT_TRUE(it != m.end() && it->value == *p);
        }
        doomed.clear();
    });
    settle_heap();
    ASSERT_EQ(mt.size(), size_t(Count));
    EXPECT_EQ(Check::consistent(mt), "");   // dead keys beside live ones of their split key
    for (auto& p : kept) {
        ASSERT_EQ(m.find(p)->value, *p);
    }
    for (auto& w : dead) {
        ASSERT_TRUE(w.expired());
        EXPECT_EQ(mt.count(w), 1u);
    }
    EXPECT_EQ(m.sweep(), dead.size());
    EXPECT_EQ(m.size(), kept.size());
    EXPECT_EQ(Check::consistent(mt), "");
}

// An erasure through an iterator of the table (what sweep does) of an
// entry whose object died after the iterator was taken: the iterator holds
// the node, not the object, and the erasure unlinks the node from where its
// hash placed it, the hash taken from the node's split key (no key hashed),
// so no marked node is left behind for a later search to find (a search
// that starts past the node, in a bucket another hash chooses, never meets
// it). The containers' own iterators hold the object, which cannot die
// under them
TEST(ConcurrentWeakMap_Tests, AnEntryWhoseObjectDiedUnderATablesIteratorIsErasedThroughIt) {
    settle_heap();
    concurrent::weak_map<Node, int> m;
    concurrent::weak_set<Node> s;
    auto& mt = Check::table(m);
    auto& st = Check::table(s);
    constexpr int Count = 128;
    sgcl::vector<tracked_ptr<Node>> kept;
    for (int i = 0; i < Count; ++i) {     // the buckets in use grown, so that the hash chooses among many
        kept.push_back(make_tracked<Node>(i));
        m.try_emplace(kept.back(), i);
        s.insert(kept.back());
    }
    using MapIt = std::remove_reference_t<decltype(mt)>::iterator;
    using SetIt = std::remove_reference_t<decltype(st)>::iterator;
    sgcl::vector<MapIt> mits;
    sgcl::vector<SetIt> sits;
    sgcl::vector<tracked_ptr<Node>> doomed;   // held through the insertions, so that no insertion's sweep takes an entry
    off_frame([&] {
        for (int i = 0; i < Count; ++i) {
            doomed.push_back(make_tracked<Node>(Count + i));
            m.try_emplace(doomed.back(), Count + i);
            s.insert(doomed.back());
            mits.push_back(mt.find(doomed.back()));
            sits.push_back(st.find(doomed.back()));
        }
        doomed.clear();
    });
    settle_heap();
    ASSERT_EQ(m.size(), size_t(2 * Count));
    for (auto& it : mits) {
        ASSERT_TRUE(it->first.expired());
        mt.erase(it);
        EXPECT_EQ(Check::marked(mt), 0u);
    }
    for (auto& it : sits) {
        ASSERT_TRUE(it->expired());
        st.erase(it);
        EXPECT_EQ(Check::marked(st), 0u);
    }
    EXPECT_EQ(m.size(), size_t(Count));
    EXPECT_EQ(s.size(), size_t(Count));
    EXPECT_EQ(m.sweep(), 0u);
    EXPECT_EQ(s.sweep(), 0u);
    for (auto& p : kept) {
        EXPECT_EQ(m.find(p)->value, p->value);
        EXPECT_TRUE(s.contains(p));
    }
    EXPECT_EQ(Check::consistent(mt), "");
    EXPECT_EQ(Check::consistent(st), "");
}

// The table grows between the insertion of an entry and its erasure after
// its object died: the buckets split, and the expired key's hash chooses
// the bucket of the new count, under whose dummy the split order put the
// node. Half the dead entries erased by expired weak pointers, half by
// sweep (by iterator), the buckets in use at most 32 at the insertion and
// at least 4096 at the erasure
TEST(ConcurrentWeakMap_Tests, ADeadEntryIsErasedAfterTheBucketsSplit) {
    settle_heap();
    concurrent::weak_map<Node, int> m;
    concurrent::weak_set<Node> s;
    auto& mt = Check::table(m);
    auto& st = Check::table(s);
    constexpr int Doomed = 16;
    constexpr int Grown = 8192;
    sgcl::vector<tracked_ptr<Node>> doomed;
    sgcl::vector<weak_ptr<Node>> dead;
    off_frame([&] {
        for (int i = 0; i < Doomed; ++i) {
            doomed.push_back(make_tracked<Node>(-i));
            m.try_emplace(doomed.back(), -i);
            s.insert(doomed.back());
            if (i % 2) {
                dead.push_back(weak_ptr<Node>(doomed.back()));
            }
        }
    });
    const size_t used_at_insertion = Check::used(mt);
    EXPECT_LE(used_at_insertion, 32u);
    sgcl::vector<tracked_ptr<Node>> kept;
    for (int i = 0; i < Grown; ++i) {
        kept.push_back(make_tracked<Node>(i));
        m.try_emplace(kept.back(), i);
        s.insert(kept.back());
    }
    EXPECT_GE(Check::used(mt), 4096u);
    EXPECT_GE(Check::used(st), 4096u);
    off_frame([&] {
        doomed.clear();
    });
    settle_heap();
    EXPECT_TRUE(Check::placed_hashes_agree(mt));   // every key hashes as it was placed, the expired ones too
    EXPECT_TRUE(Check::placed_hashes_agree(st));
    for (auto& w : dead) {
        ASSERT_TRUE(w.expired());
        EXPECT_EQ(mt.erase(w), 1u);
        EXPECT_EQ(st.erase(w), 1u);
    }
    EXPECT_EQ(Check::marked(mt), 0u);
    EXPECT_EQ(Check::marked(st), 0u);
    EXPECT_EQ(m.sweep(), size_t(Doomed / 2));
    EXPECT_EQ(s.sweep(), size_t(Doomed / 2));
    EXPECT_EQ(m.size(), size_t(Grown));
    EXPECT_EQ(s.size(), size_t(Grown));
    for (auto& p : kept) {
        ASSERT_EQ(m.find(p)->value, p->value);
        ASSERT_TRUE(s.contains(p));
    }
    EXPECT_EQ(Check::consistent(mt), "");
    EXPECT_EQ(Check::consistent(st), "");
}

// More threads than the machine has cores, and than the tables' stripes
// (16), insert objects, look them up, erase them by the object, through an
// iterator and by an expired weak pointer, let others die with their
// entries in place, walk and sweep, while another thread runs collections
// back to back (RULES section 7, DESIGN 1122). Each thread keeps the model
// of what it owns: the objects it holds have an entry in both containers
// with their value; those it erased or let go have none once dead. After
// the threads, a settled heap and a sweep: the containers hold the objects
// the threads still hold, each once, with its value, and nothing else
TEST(ConcurrentWeakMap_Tests, ManyThreadsInsertFindEraseAndLetObjectsDieWhileCyclesRun) {
    settle_heap();
    const int before = Node::alive.load();
    const int threads = std::max(32, int(std::thread::hardware_concurrency()) + 8);
    const int ops = 20000;
    concurrent::weak_map<Node, int> m;
    concurrent::weak_set<Node> s;
    sgcl::vector<tracked_ptr<Node>> held;
    sgcl::atomic<long> bad = {0};
    sgcl::atomic<long> erased_by_key = {0};
    off_frame([&] {
        concurrent::queue<tracked_ptr<Node>> handed;   // what the threads still hold at their end
        sgcl::atomic<bool> done = {false};
        std::thread cycles([&] {
            while (!done.load()) {
                collector::force_collect(true);
            }
        });
        std::vector<std::thread> ws;
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t] {
                std::mt19937 rng(unsigned(t + 7));
                std::uniform_int_distribution<int> op(0, 99);
                sgcl::vector<tracked_ptr<Node>> mine;
                sgcl::vector<weak_ptr<Node>> gone;
                auto pick = [&]() -> size_t { return std::uniform_int_distribution<size_t>(0, mine.size() - 1)(rng); };
                auto take = [&](size_t i) {
                    mine[i] = mine.back();
                    mine.pop_back();
                };
                for (int i = 0; i < ops; ++i) {
                    int a = op(rng);
                    if (a < 30 || mine.empty()) {
                        tracked_ptr node = make_tracked<Node>(t * ops + i);
                        bad += !m.try_emplace(node, node->value).second;
                        bad += !s.insert(node).second;
                        mine.push_back(node);
                    } else if (a < 50) {
                        tracked_ptr<Node> p = mine[pick()];
                        auto it = m.find(p);
                        bad += it == m.end() || it->key != p || it->value != p->value;
                        bad += !s.contains(p);
                    } else if (a < 58) {
                        size_t k = pick();
                        bad += m.erase(mine[k]) != 1;
                        bad += s.erase(mine[k]) != 1;
                        take(k);
                    } else if (a < 64) {
                        size_t k = pick();
                        auto it = m.find(mine[k]);
                        bad += it == m.end();
                        if (it != m.end()) {
                            m.erase(it);
                        }
                        auto si = s.find(mine[k]);
                        bad += si == s.end();
                        if (si != s.end()) {
                            s.erase(si);
                        }
                        bad += m.contains(mine[k]) || s.contains(mine[k]);
                        take(k);
                    } else if (a < 80) {
                        size_t k = pick();
                        gone.push_back(weak_ptr<Node>(mine[k]));   // its entries stay, dead once the object is
                        take(k);
                    } else if (a < 90) {
                        for (size_t g = 0; g < gone.size();) {     // the expired ones erased by their key, unless a sweep came first
                            if (gone[g].expired()) {
                                erased_by_key += long(Check::table(m).erase(gone[g]));
                                Check::table(s).erase(gone[g]);
                                gone[g] = gone.back();
                                gone.pop_back();
                            } else {
                                ++g;
                            }
                        }
                    } else if (a < 98) {
                        if (i % 64 == 0) {
                            for (auto [key, value] : m) {
                                bad += key->value != value;
                            }
                        }
                    } else {
                        m.sweep();
                        s.sweep();
                    }
                }
                for (auto& p : mine) {
                    handed.push(p);
                }
            });
        }
        for (auto& w : ws) {
            w.join();
        }
        done = true;
        cycles.join();
        while (auto p = handed.try_pop()) {
            held.push_back(*p);
        }
    });
    EXPECT_EQ(bad.load(), 0);
    settle_heap();
    m.sweep();
    s.sweep();
    EXPECT_EQ(Node::alive.load(), before + int(held.size()));
    EXPECT_EQ(m.size(), held.size());
    EXPECT_EQ(s.size(), held.size());
    for (auto& p : held) {
        auto it = m.find(p);
        ASSERT_TRUE(it != m.end());
        EXPECT_EQ(it->value, p->value);
        EXPECT_TRUE(s.contains(p));
    }
    size_t walked = 0;
    for (auto [key, value] : m) {
        ++walked;
        EXPECT_EQ(key->value, value);
    }
    EXPECT_EQ(walked, held.size());
    EXPECT_EQ(Check::consistent(Check::table(m), 16), "");
    EXPECT_EQ(Check::consistent(Check::table(s), 16), "");
    linearity::report("weak containers under " + std::to_string(threads) + " threads: " + std::to_string(held.size()) + " held at the end, " + std::to_string(erased_by_key.load()) + " entries erased by an expired key");
}
