//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What an iterator of sorted_map and sorted_set keeps alive (DESIGN 1235). An
// erasure freezes the erased node's links: at each of its levels a marker
// holds the node that followed it there when that level was marked
// (skip_list.h: _mark), so that a search standing on it goes on without a
// restart. Whatever holds an erased node holds those followers, and each of
// them, once erased in turn, holds its own followers of that moment: along
// the bottom level up to the first node still in the map, along an upper
// level past it. Every node kept so lies after the held one in key order and
// was erased after it; that set is the bound, which erasures in ascending
// order from the held node on reach (the upward window below). A node
// inserted later between the held one and the node that followed it at its
// erasure is never reached through it (the 505 case); one inserted further
// on is kept like the others once it is erased (the upward window's own
// insertions).
// The window runs are one shape of erasures, whose figures hold whatever the
// random heights; the runs with chosen heights show the upper level's reach
// past the first live node and the node inserted later.
#include <tests/types.h>
#include <sgcl/concurrent/detail/thread_state.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace {
    // The keys of a run: from -Steps to 99 + Steps
    constexpr int Steps = 4000;
    constexpr int Size = 100;
    constexpr int Low = -Steps;
    constexpr int High = Size + Steps;   // one past the last
    constexpr int Held = 50;             // the key the iterator is held at

    // A table of live objects per key, one per run: a run's nodes left to a
    // later sweep (its container dies with its test's frame) count in its
    // own table, never in another run's. Static storage: the elements hold
    // a pointer into it, not a tracked word
    using Table = std::atomic<int>[High - Low];
    Table tables[12];

    // An element counting itself by its key (RULES 7, counting objects)
    struct Tally {
        Tally(std::atomic<int>* table, int key) noexcept
        : table(table)
        , key(key) {
            table[key - Low].fetch_add(1, std::memory_order_relaxed);
        }

        Tally(const Tally& other) noexcept
        : table(other.table)
        , key(other.key) {
            table[key - Low].fetch_add(1, std::memory_order_relaxed);
        }

        Tally& operator=(const Tally&) = delete;

        ~Tally() {
            table[key - Low].fetch_sub(1, std::memory_order_relaxed);
        }

        friend bool operator<(const Tally& a, const Tally& b) noexcept {
            return a.key < b.key;
        }

        std::atomic<int>* table;
        int key;
    };

    using Map = sgcl::concurrent::sorted_map<int, Tally>;
    using Set = sgcl::concurrent::sorted_set<Tally>;

    // The two containers through one form: an insertion, an erasure and a
    // lookup by an int key
    struct MapOps {
        static void insert(Map& m, std::atomic<int>* t, int k) {
            m.try_emplace(k, t, k);
        }

        static void erase(Map& m, std::atomic<int>*, int k) {
            m.erase(k);
        }

        static Map::const_iterator find(const Map& m, std::atomic<int>*, int k) {
            return m.find(k);
        }
    };

    struct SetOps {
        static void insert(Set& s, std::atomic<int>* t, int k) {
            s.emplace(t, k);
        }

        static void erase(Set& s, std::atomic<int>* t, int k) {
            s.erase(Tally(t, k));
        }

        static Set::const_iterator find(const Set& s, std::atomic<int>* t, int k) {
            return s.find(Tally(t, k));
        }
    };

    // The iterator in a managed object of its own, which a unique_ptr owns
    // (a root by its state): no word of a frame the counts run in holds the
    // node, and the iterator is let go of by the unique_ptr's reset
    template<class C>
    struct Holder {
        typename C::const_iterator it;
    };

    enum class Window { Up, Down };

    // The keys alive in a table: the expected count per key, checked key by
    // key; the number of keys that broke it
    template<class Expected>
    int mismatches(const Table& table, Expected expected) {
        int bad = 0;
        for (int k = Low; k < High; ++k) {
            int n = table[k - Low].load(std::memory_order_relaxed);
            if (n != expected(k)) {
                if (++bad <= 5) {
                    ADD_FAILURE() << "key " << k << ": " << n << " alive, expected " << expected(k);
                }
            }
        }
        return bad;
    }

    int alive(const Table& table) {
        int n = 0;
        for (int k = Low; k < High; ++k) {
            n += table[k - Low].load(std::memory_order_relaxed);
        }
        return n;
    }

    // A container of the keys 0 to 99, the iterator held at key 50 or not,
    // then a window of 100 keys moved by Steps steps, an erasure and an
    // insertion each: upward (erase i, insert i + 100: the keys 4000 to
    // 4099 left) or downward (erase 99 - i, insert -1 - i: -4000 to -3901
    // left). The containers' work runs in frames of its own (off_frame), the
    // counts in the test's after settle_heap(), three full collections with
    // wait
    template<class C, class Ops>
    void run(Table& table, Window window, bool hold) {
        std::atomic<int>* t = table;
        C c;
        auto holder = make_tracked<Holder<C>>();
        off_frame([&] {
            for (int k = 0; k < Size; ++k) {
                Ops::insert(c, t, k);
            }
            if (hold) {
                holder->it = Ops::find(c, t, Held);
                const auto& e = *holder->it;
                if constexpr (requires { e.second; }) {
                    EXPECT_EQ(e.second.key, Held);
                } else {
                    EXPECT_EQ(e.key, Held);
                }
            }
        });
        off_frame([&] {
            for (int i = 0; i < Steps; ++i) {
                if (window == Window::Up) {
                    Ops::erase(c, t, i);
                    Ops::insert(c, t, i + Size);
                } else {
                    Ops::erase(c, t, Size - 1 - i);
                    Ops::insert(c, t, -1 - i);
                }
            }
        });
        const int first = window == Window::Up ? Steps : -Steps;   // the window left: [first, first + 100)
        auto live = [&](int k) {
            return k >= first && k < first + Size ? 1 : 0;
        };
        settle_heap();
        if (!hold) {
            // Nothing holds an erased node: the elements alive are the
            // container's 100
            EXPECT_EQ(mismatches(table, live), 0);
            EXPECT_EQ(alive(table), Size);
            return;
        }
        if (window == Window::Up) {
            // Upward: key 50 was erased at step 50, its marker holding 51,
            // erased at step 51, its marker holding 52, and so on to 3999,
            // whose marker holds 4000, alive. Every key from 50 to 4099 is
            // alive (3950 erased, the 100 live); the 50 keys before it in key
            // order, erased before it, are not
            EXPECT_EQ(mismatches(table, [&](int k) { return k >= Held && k < Steps + Size ? 1 : 0; }), 0);
            EXPECT_EQ(alive(table), Steps + Size - Held);   // 4050
        } else {
            // Downward: key 50 was erased at step 49, after 51 to 99 were
            // erased and unlinked, so its links held nothing then; every key
            // erased after it lies before it in key order. Alive: the 100
            // live keys and 50 itself
            EXPECT_EQ(mismatches(table, [&](int k) { return live(k) + (k == Held ? 1 : 0); }), 0);
            EXPECT_EQ(alive(table), Size + 1);   // 101
        }
        holder.reset();   // the iterator let go of: all the erased go
        settle_heap();
        EXPECT_EQ(mismatches(table, live), 0);
        EXPECT_EQ(alive(table), Size);
    }
}

TEST(ConcurrentSortedMap_Test, AHeldIteratorKeepsTheElementsErasedAfterIt) {
    run<Map, MapOps>(tables[0], Window::Up, true);
    run<Map, MapOps>(tables[1], Window::Down, true);
    run<Map, MapOps>(tables[2], Window::Up, false);
}

TEST(ConcurrentSortedSet_Test, AHeldIteratorKeepsTheElementsErasedAfterIt) {
    run<Set, SetOps>(tables[3], Window::Up, true);
    run<Set, SetOps>(tables[4], Window::Down, true);
    run<Set, SetOps>(tables[5], Window::Up, false);
}

// Runs whose node heights the test chooses: the skip lists draw a height
// from the thread's xorshift64 state (concurrent/detail/thread_state.h), one
// draw per node inserted, 1 + (the trailing zeros of the next state) / 2.
// The state set before an insertion to the inverse of the step applied to
// 4^(h - 1) gives that node height h (h at most one above the levels in use)
namespace {
    // The inverse of x ^ (x << k), and of x ^ (x >> k): the same sum over
    // every multiple of k (over GF(2), (1 + L)^-1 = 1 + L + L^2 + ...)
    uint64_t undo_left(uint64_t y, unsigned k) noexcept {
        uint64_t x = y;
        for (unsigned s = k; s < 64; s += k) {
            x ^= y << s;
        }
        return x;
    }

    uint64_t undo_right(uint64_t y, unsigned k) noexcept {
        uint64_t x = y;
        for (unsigned s = k; s < 64; s += k) {
            x ^= y >> s;
        }
        return x;
    }

    // The state whose next step (s ^= s << 13; s ^= s >> 7; s ^= s << 17,
    // skip_list.h: _height) is 4^(h - 1)
    void next_height(unsigned h) noexcept {
        uint64_t s = uint64_t(1) << (2 * (h - 1));
        s = undo_left(s, 17);
        s = undo_right(s, 7);
        s = undo_left(s, 13);
        sgcl::concurrent::detail::skip_list_rng = s;
    }

    // The keys given, each at height 1 but those of `tall`, at height 2
    template<class C, class Ops>
    void build(C& c, std::atomic<int>* t, int first, int last, int step, std::initializer_list<int> tall) {
        for (int k = first; k <= last; k += step) {
            bool is_tall = false;
            for (int x : tall) {
                is_tall |= x == k;
            }
            next_height(is_tall ? 2 : 1);
            Ops::insert(c, t, k);
        }
    }

    // Keys 0..39, the iterator at 10, 10 erased, then 12..39 erased upward
    // (11 stays). With every node at height 1, 10's one link, frozen on 11,
    // stops at 11, still in the map: alive are the 11 live keys (0..9, 11)
    // and 10, 12 in all. With 10 and 14 at height 2, 10's upper link is
    // frozen on 14, past the live 11; 14, erased while 15 was live, holds
    // 15, and so on to 39: alive are the 11 live keys, 10 and 14..39, 38 in
    // all, 12 and 13 not. The bound: the 11 live keys, 10 and the 28 keys
    // after it erased after it, 40. The iterator let go of: 11
    template<class C, class Ops>
    void tall(Table& table, bool tall_nodes) {
        std::atomic<int>* t = table;
        C c;
        auto holder = make_tracked<Holder<C>>();
        off_frame([&] {
            if (tall_nodes) {
                build<C, Ops>(c, t, 0, 39, 1, {10, 14});
            } else {
                build<C, Ops>(c, t, 0, 39, 1, {});
            }
            holder->it = Ops::find(c, t, 10);
            Ops::erase(c, t, 10);
            for (int k = 12; k <= 39; ++k) {
                Ops::erase(c, t, k);
            }
        });
        settle_heap();
        auto live = [](int k) {
            return (k >= 0 && k <= 9) || k == 11 ? 1 : 0;
        };
        if (tall_nodes) {
            EXPECT_EQ(mismatches(table, [&](int k) { return live(k) + (k == 10 || (k >= 14 && k <= 39) ? 1 : 0); }), 0);
            EXPECT_EQ(alive(table), 38);
        } else {
            EXPECT_EQ(mismatches(table, [&](int k) { return live(k) + (k == 10 ? 1 : 0); }), 0);
            EXPECT_EQ(alive(table), 12);
        }
        EXPECT_LE(alive(table), 11 + 1 + 28);   // the bound
        holder.reset();
        settle_heap();
        EXPECT_EQ(mismatches(table, live), 0);
        EXPECT_EQ(alive(table), 11);
    }

    // Keys 0, 10, ..., 990, the iterator at 500, 500 erased, 505 inserted
    // and erased: 505 lay after 500 and was erased after it, but went in
    // after 500's links froze (on 510), so nothing 500 holds reaches it:
    // alive are the 99 live keys and 500, 505 not. The heights do not matter
    template<class C, class Ops>
    void inserted_later(Table& table) {
        std::atomic<int>* t = table;
        C c;
        auto holder = make_tracked<Holder<C>>();
        off_frame([&] {
            for (int k = 0; k <= 990; k += 10) {
                Ops::insert(c, t, k);
            }
            holder->it = Ops::find(c, t, 500);
            Ops::erase(c, t, 500);
            Ops::insert(c, t, 505);
            Ops::erase(c, t, 505);
        });
        settle_heap();
        EXPECT_EQ(table[505 - Low].load(std::memory_order_relaxed), 0);
        EXPECT_EQ(table[500 - Low].load(std::memory_order_relaxed), 1);
        EXPECT_EQ(alive(table), 100);
        holder.reset();
        settle_heap();
        EXPECT_EQ(alive(table), 99);
    }
}

TEST(ConcurrentSortedMap_Test, AnUpperLevelOfAHeldErasedNodeReachesPastTheFirstLiveOne) {
    tall<Map, MapOps>(tables[6], false);
    tall<Map, MapOps>(tables[7], true);
    inserted_later<Map, MapOps>(tables[8]);
}

TEST(ConcurrentSortedSet_Test, AnUpperLevelOfAHeldErasedNodeReachesPastTheFirstLiveOne) {
    tall<Set, SetOps>(tables[9], false);
    tall<Set, SetOps>(tables[10], true);
    inserted_later<Set, SetOps>(tables[11]);
}
