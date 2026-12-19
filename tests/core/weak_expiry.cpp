//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The weak cell keeps its address with an expiry bit (DESIGN 1371, 1380): the
// word after an expiry, never written again; the walk that leaves an expired
// word whatever lies at its address now.
#include <tests/common/sanitizer_slowdown.h>
#include <tests/types.h>
#include <sgcl/core/expiry_queue.h>
#include <sgcl/core/map.h>
#include <sgcl/core/weak_map.h>
#include <sgcl/core/weak_ptr.h>

#include <algorithm>
#include <atomic>
#include <compare>
#include <concepts>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <thread>
#include <vector>

namespace {
    constexpr uint64_t Magic = 0x5A17C0DE5A17C0DEull;

    struct Item {
        explicit Item(int i = 0) : id(i) { alive.fetch_add(1, std::memory_order_relaxed); }
        ~Item() { magic = 0; alive.fetch_sub(1, std::memory_order_relaxed); }
        uint64_t magic = Magic;
        int id;
        inline static std::atomic<long> alive{0};
    };

    // The word of a weak pointer's cell as it is: the weak_ptr is one word,
    // the cell's address (weak_ptr.h, its layout)
    template<class T>
    std::atomic<void*>& cell_word(const weak_ptr<T>& w) noexcept {
        static_assert(sizeof(weak_ptr<T>) == sizeof(void*));
        return (*reinterpret_cast<detail::WeakCell* const*>(&w))->target;
    }

    template<class T>
    uintptr_t raw_word(const weak_ptr<T>& w) noexcept {
        return (uintptr_t)cell_word(w).load(std::memory_order_seq_cst);
    }

    // A type of these tests' own, so that its pages hold nothing of other tests
    struct Slot {
        uint64_t magic = Magic;
        int id = 0;
    };

    // Two pages of Slots, a weak pointer to one of the first page, every
    // object dropped but its neighbour, which keeps the page in use: the
    // pool hands a page's freed slots out again once its thread has left the
    // page, more than half of its slots are free and a cycle has rebuilt its
    // free bits (collector.cpp: _check_release; object_pool_allocator_base.h:
    // _next_page)
    SGCL_NOINLINE void make_tombstone(weak_ptr<Slot>& old, tracked_ptr<Slot>& neighbour) {
        vector<tracked_ptr<Slot>> batch;
        for (int i = 0; i < 8192; ++i) {
            batch.push_back(make_tracked<Slot>());
        }
        old = batch[100];
        neighbour = batch[101];
    }

    // Slots made in batches, all held, a collection after each, until one
    // lies at the address `hidden` hides; then f(fresh) in this frame, the
    // new object and every pointer to it kept off the caller's frame. False
    // when no slot came there within 200 000 objects
    template<class F>
    SGCL_NOINLINE bool with_slot_at(uintptr_t hidden, F&& f) {
        tracked_ptr<Slot> fresh;
        vector<tracked_ptr<Slot>> filler;
        for (int round = 0; round < 40 && !fresh; ++round) {
            for (int i = 0; i < 5000 && !fresh; ++i) {
                tracked_ptr<Slot> p = make_tracked<Slot>();
                if (hide(p.get()) == hidden) {
                    fresh = p;
                } else {
                    filler.push_back(p);
                }
            }
            if (!fresh) {
                collector::force_collect(true);
            }
        }
        if (!fresh) {
            return false;
        }
        f(fresh);
        return true;
    }
}

// The word after the cycle that found the object unreachable: the address,
// with the expiry bit, no mark; no heap address; never written again
TEST(WeakExpiry_Tests, AnExpiredCellKeepsItsAddressWithTheBit) {
    weak_ptr<Item> w;
    uintptr_t address = 0;
    off_frame([&] {
        tracked_ptr<Item> p = make_tracked<Item>(1);
        w = p;
        address = hide(p.get());
        EXPECT_EQ(raw_word(w), (uintptr_t)p.get());
        EXPECT_FALSE(w.expired());
        EXPECT_TRUE(w.lock() == p);
    });
    settle_heap();
    EXPECT_TRUE(w.expired());
    EXPECT_FALSE(w.lock());
    EXPECT_EQ(raw_word(w), (uintptr_t)unhide(address) | detail::WeakExpired);
    EXPECT_FALSE(detail::Heap::contains((void*)raw_word(w)));   // no scan takes it for a heap address
    settle_heap();                                              // decided once: the later cycles leave it
    EXPECT_EQ(raw_word(w), (uintptr_t)unhide(address) | detail::WeakExpired);
    EXPECT_FALSE(w.lock());
    EXPECT_TRUE(w.expired());
}

// A copy shares the cell, and so the expired word; a weak pointer made, by
// a copy or an assignment, from an expired one is expired; a reset one has
// no cell
TEST(WeakExpiry_Tests, CopiesOfAnExpiredWeakPointerAreExpired) {
    weak_ptr<Item> w;
    off_frame([&] { w = tracked_ptr<Item>(make_tracked<Item>(1)); });
    settle_heap();
    ASSERT_TRUE(w.expired());
    weak_ptr<Item> copy = w;
    weak_ptr<Item> assigned;
    assigned = w;
    weak_ptr<const Item> as_const = w;
    EXPECT_TRUE(copy.expired());
    EXPECT_TRUE(assigned.expired());
    EXPECT_TRUE(as_const.expired());
    EXPECT_EQ(raw_word(copy), raw_word(w));
    EXPECT_FALSE(copy.lock());
    copy.reset();
    EXPECT_TRUE(copy.expired());
    EXPECT_FALSE(copy.lock());
}

// The walk leaves an expired word before it reads anything its address
// names. A new object at the address, found unreachable by a later cycle,
// does not make the walk decide the old cell again: its word stays as the
// expiry left it, while the new object's own cell is decided and expires
// to the same word
TEST(WeakExpiry_Tests, AnExpiredWordIsNotDecidedAgainWhenANewObjectTakesItsAddress) {
    weak_ptr<Slot> old;
    tracked_ptr<Slot> neighbour;
    off_frame([&] { make_tombstone(old, neighbour); });
    settle_heap();
    ASSERT_TRUE(old.expired());
    const uintptr_t tombstone = raw_word(old);
    ASSERT_EQ(tombstone & detail::WeakExpired, detail::WeakExpired);
    // the address hidden: the plain word in this frame would be a root of the
    // conservative scan and keep the new object at it alive
    const uintptr_t hidden = hide((void*)(tombstone & ~detail::WeakExpired));
    weak_ptr<Slot> live;
    bool found = with_slot_at(hidden, [&](tracked_ptr<Slot>& fresh) {
        live = fresh;
        EXPECT_EQ(hide((void*)raw_word(live)), hidden);   // the plain address: the new object's
        EXPECT_EQ(raw_word(old), tombstone);               // the old cell untouched
        EXPECT_FALSE(old.lock());
        EXPECT_TRUE(live.lock() == fresh);
        collector::force_collect(true);                    // the new object held: the walk leaves both cells
        EXPECT_EQ(raw_word(old), tombstone);
        EXPECT_EQ(hide((void*)raw_word(live)), hidden);
    });
    ASSERT_TRUE(found) << "the freed slot was not handed out again within 200 000 objects of its type";
    settle_heap();                                         // the new object found unreachable
    EXPECT_TRUE(live.expired());
    EXPECT_EQ(raw_word(live), tombstone);                  // its own cell expired to the same word
    EXPECT_EQ(raw_word(old), tombstone);                   // and the old one never written again
    EXPECT_TRUE(neighbour);
}

// ---------------------------------------------------------------------------
// Equality, hash and order (DESIGN 1380, question 1: ==, <=> and std::hash)

namespace {
    template<class T>
    size_t hash_of(const weak_ptr<T>& w) noexcept {
        return std::hash<weak_ptr<T>>{}(w);
    }

    struct Other {};
    struct Base {
        int b = 0;
    };
    struct Derived : Base {
        int d = 0;
    };

    // The refusals are asked through concepts: a requires-expression
    // outside a template is no test, its invalid expression an error
    template<class A, class B>
    concept EqualityComparable = requires(const A& a, const B& b) { a == b; };
    template<class A, class B>
    concept ThreeWayComparable = requires(const A& a, const B& b) { a <=> b; };
    template<class A, class B>
    concept LessComparable = requires(const A& a, const B& b) { a < b; };
    template<class M, class K>
    concept ErasesBy = requires(M& m, const K& k) { m.erase(k); };

    // What compiles and what does not: weak pointers of one type, const or
    // not, compare with each other and with a strong pointer of that type
    // and nullptr; of two types they do not, a base and its derived class
    // included (a weak_ptr does not convert to a base either)
    static_assert(requires(const weak_ptr<Item>& a, const weak_ptr<const Item>& c, const tracked_ptr<Item>& p) {
        { a == c } -> std::same_as<bool>;
        { c == a } -> std::same_as<bool>;
        { a != c } -> std::same_as<bool>;
        { a == p } -> std::same_as<bool>;
        { p == a } -> std::same_as<bool>;
        { a != p } -> std::same_as<bool>;
        { a == nullptr } -> std::same_as<bool>;
        { nullptr == a } -> std::same_as<bool>;
        { a <=> c } -> std::same_as<std::strong_ordering>;
        { a < c } -> std::same_as<bool>;
        { std::hash<weak_ptr<Item>>{}(a) } -> std::same_as<size_t>;
    });
    static_assert(noexcept(std::declval<const weak_ptr<Item>&>() == std::declval<const weak_ptr<Item>&>()));
    static_assert(noexcept(std::declval<const weak_ptr<Item>&>() == std::declval<const tracked_ptr<Item>&>()));
    static_assert(noexcept(std::declval<const weak_ptr<Item>&>() == nullptr));
    static_assert(noexcept(std::declval<const weak_ptr<Item>&>() <=> std::declval<const weak_ptr<Item>&>()));
    static_assert(noexcept(std::hash<weak_ptr<Item>>{}(std::declval<const weak_ptr<Item>&>())));
    static_assert(EqualityComparable<weak_ptr<Item>, weak_ptr<const Item>>);
    static_assert(EqualityComparable<weak_ptr<Item>, tracked_ptr<Item>>);
    static_assert(!EqualityComparable<weak_ptr<Item>, weak_ptr<Other>>);
    static_assert(!ThreeWayComparable<weak_ptr<Item>, weak_ptr<Other>>);
    static_assert(!EqualityComparable<weak_ptr<Item>, tracked_ptr<Other>>);
    static_assert(!EqualityComparable<weak_ptr<Base>, weak_ptr<Derived>>);
    static_assert(!LessComparable<weak_ptr<Base>, weak_ptr<Derived>>);
    static_assert(!EqualityComparable<weak_ptr<Base>, tracked_ptr<Derived>>);
    static_assert(!EqualityComparable<weak_ptr<Item>, const Item*>);
    // the library's containers take a weak pointer as a key with nothing
    // written at the use
    static_assert(std::is_same_v<map<weak_ptr<Item>, int>::hasher, std::hash<weak_ptr<Item>>>);
    static_assert(requires(sorted_set<weak_ptr<Item>>& s, const weak_ptr<Item>& w) { s.insert(w); });
    // the weak containers' erase: by a strong pointer of the key's type or a
    // derived one, by the weak pointer, by nullptr (the strong form)
    static_assert(requires(weak_map<Base, int>& m, const tracked_ptr<Base>& b, const tracked_ptr<Derived>& d, const weak_ptr<Base>& w) {
        { m.erase(b) } -> std::same_as<size_t>;
        { m.erase(d) } -> std::same_as<size_t>;
        { m.erase(w) } -> std::same_as<size_t>;
        { m.erase(nullptr) } -> std::same_as<size_t>;
    });
    static_assert(noexcept(std::declval<weak_set<Item>&>().erase(std::declval<const weak_ptr<Item>&>())));
    static_assert(ErasesBy<weak_map<Base, int>, weak_ptr<Base>>);
    static_assert(!ErasesBy<weak_map<Base, int>, weak_ptr<Derived>>);
}

TEST(WeakExpiry_Tests, EqualityHashAndOrderBeforeAndAfterTheExpiry) {
    weak_ptr<Item> a, b, c, other;
    weak_ptr<Item> none;
    size_t ha = 0, hb = 0, ho = 0;
    tracked_ptr<Item> kept = make_tracked<Item>(9);
    weak_ptr<Item> wk = kept;
    off_frame([&] {
        tracked_ptr<Item> p = make_tracked<Item>(1);
        tracked_ptr<Item> q = make_tracked<Item>(2);
        a = p;          // two cells of one object
        b = p;
        c = a;          // a copy: the same cell
        other = q;
        ha = hash_of(a);
        hb = hash_of(b);
        ho = hash_of(other);
        EXPECT_TRUE(a == b);
        EXPECT_TRUE(a == c);
        EXPECT_TRUE(a == p);
        EXPECT_TRUE(p == a);
        EXPECT_FALSE(a != p);
        EXPECT_FALSE(a == other);
        EXPECT_TRUE(a != other);
        EXPECT_FALSE(a == q);
        EXPECT_FALSE(a == nullptr);
        EXPECT_FALSE(a == none);
        EXPECT_TRUE(none == nullptr);
        EXPECT_TRUE(nullptr == none);
        EXPECT_TRUE(none == weak_ptr<Item>());
        EXPECT_TRUE(none == tracked_ptr<Item>());
        EXPECT_FALSE(none == p);
        EXPECT_EQ(ha, hb);
        EXPECT_EQ(ha, detail::weak_hash(p.get()));   // the hash a strong pointer's lookup in the weak containers brings
        EXPECT_TRUE((a <=> b) == std::strong_ordering::equal);
        EXPECT_TRUE((a <=> c) == std::strong_ordering::equal);
        EXPECT_EQ(a < other, p.get() < q.get());
        EXPECT_EQ(other < a, q.get() < p.get());
        EXPECT_TRUE(none < a);
        weak_ptr<const Item> ca = a;
        EXPECT_TRUE(ca == a);
        EXPECT_TRUE(ca == b);
        EXPECT_TRUE(ca == p);
    });
    settle_heap();
    ASSERT_TRUE(a.expired());
    ASSERT_TRUE(b.expired());
    ASSERT_TRUE(other.expired());
    EXPECT_TRUE(a == b);                 // both expired, one address
    EXPECT_TRUE(a == c);
    EXPECT_TRUE(a == a);
    EXPECT_FALSE(a == other);
    EXPECT_FALSE(a == nullptr);          // expired is not null
    EXPECT_FALSE(a == none);
    EXPECT_FALSE(a == kept);
    EXPECT_FALSE(a == tracked_ptr<Item>());   // an expired weak pointer equals no strong pointer, null included
    EXPECT_FALSE(a == wk);
    EXPECT_EQ(hash_of(a), ha);           // the hash does not change at the expiry
    EXPECT_EQ(hash_of(b), hb);
    EXPECT_EQ(hash_of(other), ho);
    EXPECT_TRUE((a <=> b) == std::strong_ordering::equal);
    EXPECT_TRUE((a <=> other) != std::strong_ordering::equal);
    EXPECT_TRUE(none < a);
    EXPECT_TRUE(wk == kept);
    EXPECT_EQ(hash_of(none), detail::weak_hash(nullptr));
    weak_ptr<Item> reset = a;
    reset.reset();
    EXPECT_TRUE(reset == nullptr);
    EXPECT_FALSE(reset == a);
}

// A new object at the address a tombstone names: never taken for the old
// one, in the library's plain containers keyed by weak pointers (two hash
// tables, a hash multimap, two ordered ones) and in the weak containers.
// Then, both expired, two equal keys of two dead objects in one container
// of unique keys, the state DESIGN 1380 accepts: every operation does what
// the page says, nothing is lost or left
TEST(WeakExpiry_Tests, ANewObjectAtATombstonesAddressInTheContainers) {
    weak_ptr<Slot> old;
    tracked_ptr<Slot> neighbour;
    off_frame([&] { make_tombstone(old, neighbour); });
    settle_heap();
    ASSERT_TRUE(old.expired());
    const uintptr_t tombstone = raw_word(old);
    const uintptr_t hidden = hide((void*)(tombstone & ~detail::WeakExpired));
    weak_ptr<Slot> live;
    set<weak_ptr<Slot>> s;
    map<weak_ptr<Slot>, int> m;
    multimap<weak_ptr<Slot>, int> mm;
    sorted_set<weak_ptr<Slot>> o;
    sorted_map<weak_ptr<Slot>, int> om;
    weak_map<Slot, int> wm;
    weak_set<Slot> ws;
    weak_multimap<Slot, int> wmm;
    bool found = with_slot_at(hidden, [&](tracked_ptr<Slot>& fresh) {
        fresh->id = 7;
        live = fresh;
        EXPECT_EQ(raw_word(old), tombstone);
        EXPECT_FALSE(old == live);                       // the word and the bit
        EXPECT_FALSE(old == fresh);
        EXPECT_TRUE(live == fresh);
        EXPECT_EQ(hash_of(old), hash_of(live));          // one bucket
        EXPECT_TRUE(live < old);                         // the live one of an address before its expired ones
        EXPECT_FALSE(old.lock());
        EXPECT_TRUE(live.lock() == fresh);

        // a hash set and a hash map of unique keys
        EXPECT_TRUE(s.insert(old).second);
        EXPECT_TRUE(s.insert(live).second);              // the tombstone does not block the new object's key
        m.emplace(old, 1);
        m.emplace(live, 2);
        EXPECT_EQ(s.size(), 2u);
        EXPECT_EQ(m.find(live)->second, 2);
        EXPECT_EQ(m.find(old)->second, 1);
        EXPECT_FALSE(s.insert(weak_ptr<Slot>(fresh)).second);   // another cell of the live object: the key is there
        EXPECT_EQ(m.erase(old), 1u);                     // the published key erases the tombstone alone
        EXPECT_EQ(m.size(), 1u);
        EXPECT_EQ(m.find(live)->second, 2);
        m.emplace(old, 1);

        // a hash multimap
        mm.emplace(old, 1);
        mm.emplace(live, 2);
        mm.emplace(weak_ptr<Slot>(fresh), 3);
        EXPECT_EQ(mm.count(live), 2u);
        EXPECT_EQ(mm.count(old), 1u);
        EXPECT_EQ(mm.erase(old), 1u);
        EXPECT_EQ(mm.count(live), 2u);

        // an ordered set and an ordered map
        EXPECT_TRUE(o.insert(old).second);
        EXPECT_TRUE(o.insert(live).second);
        om.emplace(old, 1);
        om.emplace(live, 2);
        EXPECT_EQ(o.size(), 2u);
        EXPECT_TRUE(*o.begin() == live);                 // (address, live) before (address, expired)
        EXPECT_EQ(om.find(live)->second, 2);
        EXPECT_EQ(om.find(old)->second, 1);

        // the weak containers: the new object's entries; the tombstone of
        // the same address erases none of them
        wm.insert(fresh, 2);
        ws.insert(fresh);
        wmm.insert(fresh, 2);
        wmm.insert(fresh, 3);
        EXPECT_EQ(wm.count(fresh), 1u);
        EXPECT_EQ(wm.erase(old), 0u);                    // a tombstone erases no live entry
        EXPECT_EQ(ws.erase(old), 0u);
        EXPECT_EQ(wmm.erase(old), 0u);
        EXPECT_EQ(wm[fresh], 2);
        EXPECT_EQ(wmm.count(fresh), 2u);
        EXPECT_TRUE(ws.contains(fresh));
    });
    ASSERT_TRUE(found) << "the freed slot was not handed out again within 200 000 objects of its type";

    // both expired: two equal keys of two dead objects in one container of
    // unique keys (s, m, o, om), one key in the multimap
    settle_heap();
    ASSERT_TRUE(live.expired());
    EXPECT_EQ(raw_word(live), tombstone);
    EXPECT_TRUE(old == live);
    EXPECT_EQ(hash_of(old), hash_of(live));

    // the hash set: the iteration and a rehash keep both, a find finds one,
    // each published key erases one, then nothing is left
    EXPECT_EQ(s.size(), 2u);
    EXPECT_EQ(std::distance(s.begin(), s.end()), 2);
    s.rehash(s.bucket_count() * 4);
    EXPECT_EQ(s.size(), 2u);
    EXPECT_EQ(std::distance(s.begin(), s.end()), 2);
    EXPECT_TRUE(s.find(old) != s.end());
    EXPECT_TRUE(s.contains(live));
    EXPECT_EQ(s.count(old), 1u);                         // a set's count is 0 or 1, whichever entry it finds
    EXPECT_FALSE(s.insert(old).second);                  // an equal key is there
    EXPECT_EQ(s.erase(old), 1u);
    EXPECT_EQ(s.size(), 1u);
    EXPECT_TRUE(s.contains(old));
    EXPECT_EQ(s.erase(live), 1u);
    EXPECT_TRUE(s.empty());
    EXPECT_EQ(s.erase(old), 0u);

    // the hash map: the same, its values both reached by the iteration
    EXPECT_EQ(m.size(), 2u);
    int sum = 0;
    for (auto& [key, value] : m) {
        EXPECT_TRUE(key == old);
        sum += value;
    }
    EXPECT_EQ(sum, 3);
    m.rehash(m.bucket_count() * 4);
    EXPECT_EQ(m.size(), 2u);
    EXPECT_TRUE(m.find(live) != m.end());
    EXPECT_EQ(m.erase(live), 1u);
    EXPECT_EQ(m.erase(old), 1u);
    EXPECT_TRUE(m.empty());

    // the multimap: the two entries of the new object, by its two cells
    EXPECT_EQ(mm.count(old), 2u);
    EXPECT_EQ(mm.erase(old), 2u);
    EXPECT_TRUE(mm.empty());

    // the ordered set and map: (address, expired) twice, side by side
    EXPECT_EQ(o.size(), 2u);
    EXPECT_EQ(std::distance(o.begin(), o.end()), 2);
    EXPECT_TRUE(o.contains(old));
    EXPECT_EQ(o.erase(old), 1u);
    EXPECT_EQ(o.erase(live), 1u);
    EXPECT_TRUE(o.empty());
    EXPECT_EQ(om.size(), 2u);
    EXPECT_EQ(om.erase(live), 1u);
    EXPECT_EQ(om.erase(old), 1u);
    EXPECT_TRUE(om.empty());

    // the weak containers: the new object's entries, dead, erased by either
    // published key; a lookup by an object never finds them
    EXPECT_EQ(wm.size(), 1u);
    EXPECT_TRUE(wm.begin() == wm.end());   // a dead entry is not visited
    EXPECT_EQ(wm.erase(old), 1u);
    EXPECT_TRUE(wm.empty());
    EXPECT_EQ(ws.erase(live), 1u);
    EXPECT_TRUE(ws.empty());
    EXPECT_EQ(wmm.size(), 2u);
    EXPECT_EQ(wmm.erase(old), 2u);
    EXPECT_TRUE(wmm.empty());
    EXPECT_TRUE(neighbour);
}

// The weak containers erase by the weak pointer: a live one erases the
// object's entries, as the strong pointer does; an expired one the entries
// put in for its object; a null one nothing. size() is exact without a
// sweep
TEST(WeakExpiry_Tests, TheWeakContainersEraseByTheWeakPointer) {
    weak_map<Item, int> m;
    weak_set<Item> s;
    weak_multimap<Item, int> mm;
    tracked_ptr<Item> kept = make_tracked<Item>(1);
    weak_ptr<Item> wk = kept;
    weak_ptr<Item> gone;
    weak_ptr<Item> other_cell;
    off_frame([&] {
        tracked_ptr<Item> p = make_tracked<Item>(2);
        gone = p;
        other_cell = p;               // a cell of its own: the entries were put by the strong pointer
        m.insert(p, 2);
        m.insert(kept, 1);
        s.insert(p);
        s.insert(kept);
        mm.insert(p, 20);
        mm.insert(p, 21);
        mm.insert(kept, 10);
        EXPECT_EQ(m.erase(weak_ptr<Item>()), 0u);
        EXPECT_EQ(s.erase(weak_ptr<Item>()), 0u);
        EXPECT_EQ(mm.erase(weak_ptr<Item>()), 0u);
    });
    EXPECT_EQ(m.erase(wk), 1u);       // a live weak pointer: the object's entry
    EXPECT_FALSE(m.contains(kept));
    EXPECT_EQ(m.erase(wk), 0u);
    settle_heap();
    ASSERT_TRUE(gone.expired());
    EXPECT_EQ(m.size(), 1u);
    EXPECT_EQ(m.erase(gone), 1u);     // the published key, by another cell than the entry's
    EXPECT_EQ(m.size(), 0u);
    EXPECT_EQ(m.erase(gone), 0u);
    EXPECT_EQ(s.size(), 2u);
    EXPECT_EQ(s.erase(other_cell), 1u);
    EXPECT_EQ(s.size(), 1u);
    EXPECT_TRUE(s.contains(kept));
    EXPECT_EQ(mm.size(), 3u);
    EXPECT_EQ(mm.erase(gone), 2u);
    EXPECT_EQ(mm.size(), 1u);
    EXPECT_EQ(mm.count(kept), 1u);
    EXPECT_EQ(mm.sweep(), 0u);        // nothing left to sweep
}

// ---------------------------------------------------------------------------
// The walk and the many threads (DESIGN 1380)

namespace {
    using step = collector::stepper::phase;

    // Whether the slot of p is registered by the cycle in progress (white
    // box: page.h, the flags the collector's walks read)
    bool registered_slot(const void* p) noexcept {
        auto page = detail::Page::page_of(p);
        auto index = page->index_of(p);
        return (page->flags()[detail::Page::flag_index_of(index)].registered & detail::Page::flag_mask_of(index)) != 0;
    }
}

// The cell is its word: no flags (an expiry queue's node is a cell and a link: expiry_node.h)
static_assert(sizeof(detail::WeakCell) == sizeof(void*));

// A cell made after the cycle's registration, on a page the cycle
// registered, carries for a while the word of its slot's last occupant:
// here the address of an object the cycle finds unreachable, put into the
// cell's word by the test. The walk leaves a slot its cycle did not
// register (DESIGN 1377): after the weak phase the word is as it was put,
// no mark, no expiry bit, and the cell, its own word back, names its
// object through the next cycles
TEST(WeakExpiry_Tests, TheWalkLeavesACellItsCycleDidNotRegister) {
    collector::stepper s;
    s.finish_cycle();
    weak_ptr<Item> warm;                    // this thread's page of cells, registered by the cycle below
    tracked_ptr<Item> held = make_tracked<Item>(1);
    warm = held;
    uintptr_t y = 0;
    weak_ptr<Item> wy;
    off_frame([&] {
        tracked_ptr<Item> dying = make_tracked<Item>(2);   // registered by the cycle, unreachable in it
        wy = dying;
        y = hide(dying.get());
    });
    collector::clear_stack(SIZE_MAX);
    s.advance_to(step::registered);
    tracked_ptr<Item> b = make_tracked<Item>(3);
    weak_ptr<Item> late = b;                // made after the registration
    if (registered_slot(*reinterpret_cast<const void* const*>(&late))) {
        s.finish_cycle();
        GTEST_SKIP() << "the late cell's slot is registered by the cycle: the case tests nothing";
    }
    // the last occupant's word, as a stale read gives it; stored from a frame
    // of its own, cleared below: at -O0 the test's frame would keep the
    // unhidden address in a slot of its own, a root of the dying object
    off_frame([&] { cell_word(late).store((void*)unhide(y), std::memory_order_seq_cst); });
    collector::clear_stack(SIZE_MAX);
    s.advance_to(step::marked);             // the weak phase has run
    const uintptr_t after = raw_word(late);
    cell_word(late).store(b.get(), std::memory_order_seq_cst);            // the constructor's word lands
    EXPECT_EQ(after, (uintptr_t)unhide(y)) << "the walk acted on a cell its cycle did not register";
    EXPECT_TRUE(wy.expired());              // the dying object's own cell was decided
    s.finish_cycle();
    EXPECT_FALSE(late.expired());
    EXPECT_TRUE(late.lock() == b);
    s.finish_cycle();
    EXPECT_TRUE(late.lock() == b);
}

// The scenario with many threads (DESIGN 1122): more threads than the
// machine has cores, each making objects with two weak cells, keeping the
// keys in a plain map keyed by weak pointers, in a weak_map and in an
// expiry_queue, locking, comparing and hashing them while it drops objects,
// and one thread running full collections back to back. What it asserts:
//  - a held object's weak pointers are never expired, are equal to each
//    other and to the strong pointer, lock to it, and keep their hash;
//  - an expired weak pointer locks null for good, keeps its hash, equals
//    itself, and equals the object's other cell once that is expired too;
//  - a lock() that returns an object returns a live one, the cell it went
//    through still names it and is not expired, and neither is the object's
//    other cell (entry 1198's case A, which the one-step weak phase left
//    open); a second lock() of that cell may be null while the cycle that
//    found the object unreachable has not settled (DESIGN 1393), counted;
//  - the queue hands out only expired weak pointers, never one of a held
//    object, and each key it hands out erases exactly one entry of the map,
//    made with the object's other cell (the queue publishes after the
//    cycle's settling: DESIGN 1410), and at most one of the weak_map, whose
//    own passes drop dead entries too: at the end, after a sweep, the
//    weak_map holds the held objects' entries and the unpublished ones;
//  - at the end the map holds exactly the held objects' keys and those of
//    the dropped objects not yet found unreachable (a word of a stack the
//    conservative scan reads may keep one), counted.
namespace {
    struct StressCounts {
        std::atomic<long> made{0};
        std::atomic<long> dropped{0};
        std::atomic<long> published{0};
        std::atomic<long> erased{0};
        std::atomic<long> locks{0};
        std::atomic<long> revived{0};
        std::atomic<long> null_again{0};
        std::atomic<long> unpublished{0};
        std::atomic<long> fail_live_expired{0};
        std::atomic<long> fail_live_unequal{0};
        std::atomic<long> fail_live_lock{0};
        std::atomic<long> fail_live_lookup{0};
        std::atomic<long> fail_hash{0};
        std::atomic<long> fail_dead_lock{0};
        std::atomic<long> fail_dead_equal{0};
        std::atomic<long> fail_lock_object{0};
        std::atomic<long> fail_lock_cell{0};
        std::atomic<long> fail_lock_other{0};
        std::atomic<long> fail_published_live{0};
        std::atomic<long> fail_final{0};
    };

    struct Keys {
        tracked_ptr<Item> p;
        weak_ptr<Item> a;
        weak_ptr<Item> b;
        size_t hash = 0;
    };

    SGCL_NOINLINE void stress_worker(StressCounts& c, int rounds, unsigned seed) {
        sgcl::vector<Keys> live;
        sgcl::vector<Keys> gone;
        map<weak_ptr<Item>, long> table;
        weak_map<Item, long> wmap;
        expiry_queue<Item> queue;
        long published = 0;
        long erased = 0;
        long erased_weak = 0;
        long dropped = 0;
        uint64_t x = 0x9E3779B97F4A7C15ull * (seed + 1);
        auto next = [&x] {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            return x;
        };
        auto on_expire = [&](const weak_ptr<Item>& w) {
            ++published;
            if (!w.expired() || w.lock()) {
                c.fail_published_live.fetch_add(1);
            }
            erased += (long)table.erase(w);
            erased_weak += (long)wmap.erase(w);
        };
        auto check_gone = [&](Keys& g) {
            if (hash_of(g.a) != g.hash || hash_of(g.b) != g.hash) {
                c.fail_hash.fetch_add(1);
            }
            const bool ea = g.a.expired();
            const bool eb = g.b.expired();
            if (ea) {
                if (g.a.lock()) {
                    c.fail_dead_lock.fetch_add(1);
                }
                if (!(g.a == g.a)) {
                    c.fail_dead_equal.fetch_add(1);
                }
                if (eb && !(g.a == g.b)) {
                    c.fail_dead_equal.fetch_add(1);
                }
            }
            if (!eb) {
                if (tracked_ptr<Item> l = g.b.lock()) {   // it may bring the object back
                    c.locks.fetch_add(1, std::memory_order_relaxed);
                    c.revived.fetch_add(1, std::memory_order_relaxed);
                    if (ea || g.a.expired()) {
                        c.fail_lock_other.fetch_add(1);   // the object lives, its other cell expired: the one-step residue
                    }
                    if (l->magic != Magic) {
                        c.fail_lock_object.fetch_add(1);
                    }
                    if (g.b.expired() || !(g.b == l)) {
                        c.fail_lock_cell.fetch_add(1);
                    }
                    if (g.b.lock() != l) {
                        c.null_again.fetch_add(1, std::memory_order_relaxed);   // the cell blocked by a cycle not yet settled: allowed
                    }
                }
            }
        };
        // every phase in a frame of its own: the strong pointers it handles
        // die with the frame, and clear_stack() below takes their words
        auto make = [&] {
            for (int i = 0; i < 48; ++i) {
                Keys n;
                n.p = make_tracked<Item>((int)(next() & 0xFFFF));
                n.a = n.p;
                n.b = n.p;
                n.hash = hash_of(n.a);
                table.emplace(n.a, n.p->id);
                wmap.insert(n.p, n.p->id);
                queue.watch(n.p);
                live.push_back(n);
            }
            c.made.fetch_add(48, std::memory_order_relaxed);
        };
        auto check_live = [&] {
            for (auto& l : live) {
                if (l.a.expired() || l.b.expired()) {
                    c.fail_live_expired.fetch_add(1);
                }
                if (!(l.a == l.b) || !(l.a == l.p) || hash_of(l.b) != l.hash || (l.a <=> l.b) != std::strong_ordering::equal) {
                    c.fail_live_unequal.fetch_add(1);
                }
                if (l.b.lock() != l.p) {
                    c.fail_live_lock.fetch_add(1);
                }
                auto it = table.find(l.b);   // by the object's other cell
                if (it == table.end() || it->second != l.p->id || !wmap.contains(l.p)) {
                    c.fail_live_lookup.fetch_add(1);
                }
            }
            c.locks.fetch_add((long)live.size(), std::memory_order_relaxed);
        };
        auto drop = [&] {
            for (size_t i = 0; i < live.size();) {   // about half
                if (next() & 1) {
                    gone.push_back(Keys{nullptr, live[i].a, live[i].b, live[i].hash});
                    live[i] = live.back();
                    live.pop_back();
                    ++dropped;
                } else {
                    ++i;
                }
            }
            while (live.size() > 2048) {
                gone.push_back(Keys{nullptr, live.back().a, live.back().b, live.back().hash});
                live.pop_back();
                ++dropped;
            }
        };
        auto check_all_gone = [&] {
            for (auto& g : gone) {
                check_gone(g);
            }
            for (size_t i = 0; gone.size() > 4096 && i < gone.size();) {   // the long expired ones go
                if (gone[i].a.expired() && gone[i].b.expired()) {
                    gone[i] = gone.back();
                    gone.pop_back();
                } else {
                    ++i;
                }
            }
        };
        for (int r = 0; r < rounds; ++r) {
            off_frame(make);
            off_frame(check_live);
            off_frame(drop);
            collector::clear_stack();
            off_frame(check_all_gone);
            collector::clear_stack();
            off_frame([&] { queue.drain(on_expire); });
        }
        // the end: the collections (this thread's and the driver's) until
        // the dropped objects' keys are published, 64 at most
        collector::clear_stack();
        for (int i = 0; i < 64 && published < dropped; ++i) {
            collector::force_collect(true);
            off_frame([&] { queue.drain(on_expire); });
        }
        const long unpublished = dropped - published;
        const long swept = (long)wmap.sweep();
        if (unpublished < 0 || erased != published || erased_weak > published || (long)table.size() != (long)live.size() + unpublished
            || (long)wmap.size() > (long)live.size() + unpublished) {
            c.fail_final.fetch_add(1);
            std::fprintf(stderr, "stress worker %u: dropped %ld published %ld erased %ld %ld table %zu weak_map %zu swept %ld live %zu\n",
                         seed, dropped, published, erased, erased_weak, size_t(table.size()), size_t(wmap.size()), swept, size_t(live.size()));
        }
        off_frame([&] {
            for (auto& l : live) {
                auto it = table.find(l.a);
                if (it == table.end() || it->second != l.p->id || l.a.expired()) {
                    c.fail_final.fetch_add(1);
                }
            }
        });
        c.unpublished.fetch_add(unpublished);
        c.dropped.fetch_add(dropped);
        c.published.fetch_add(published);
        c.erased.fetch_add(erased);
    }
}

// Threads that go silent after their last act on a weak cell: each makes an
// object and a weak pointer to it, puts that in a place of a managed object
// of the test's, lets go of the object and runs no code of the library
// again until the cycles are over (a flag read relaxed, no order with the
// collector by any act of the test's). The collector finds each cell by its
// hidden read, blocks it and settles it: the thread sanitizer must report
// nothing (DESIGN 1414; collector.h: _block_weak_cell, _settle_weak_cell).
// The cells are read after the threads' join: those expired lock to null
TEST(WeakExpiry_Tests, ThreadsSilentAfterMakingAWeakPointer) {
    struct Places {
        sgcl::vector<weak_ptr<int>> of;
    };
    const int threads = int(std::max(2u, std::thread::hardware_concurrency())) + 2;   // more than cores
    const int each = 64;
    int expired = 0;
    for (int round = 0; round < 4; ++round) {
        tracked_ptr<Places> places = make_tracked<Places>();
        places->of.resize(size_t(threads * each));
        std::atomic<int> silent{0};
        std::atomic<bool> over{false};
        std::vector<std::thread> workers;
        for (int t = 0; t < threads; ++t) {
            workers.emplace_back([&, t] {
                off_frame([&] {
                    for (int i = 0; i < each; ++i) {
                        tracked_ptr<int> object = make_tracked<int>(t * each + i);
                        places->of[size_t(t * each + i)] = weak_ptr<int>(object);
                    }
                });
                silent.fetch_add(1, std::memory_order_relaxed);
                while (!over.load(std::memory_order_relaxed)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            });
        }
        while (silent.load(std::memory_order_relaxed) != threads) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        for (int i = 0; i < 4; ++i) {
            collector::force_collect(true);
        }
        over.store(true, std::memory_order_relaxed);
        for (auto& w : workers) {
            w.join();
        }
        for (const weak_ptr<int>& w : places->of) {
            if (w.expired()) {
                ++expired;
                EXPECT_FALSE(w.lock());
            }
        }
    }
    EXPECT_GT(expired, 2 * threads * each) << "the cells of the silent threads' dead objects, all but what a stale word of their stacks keeps";
}

TEST(WeakExpiry_Tests, ManyThreadsMakeLockCompareHashAndPublishBesideCycles) {
    const unsigned cores = std::max(2u, std::thread::hardware_concurrency());
    const unsigned threads = cores + 2;   // more threads than cores
    const int rounds = std::max(8, int(160 / sanitizer::work_factor));
    StressCounts c;
    std::atomic<bool> stop_cycles{false};
    std::atomic<long> cycles{0};
    std::vector<std::thread> workers;
    for (unsigned t = 0; t < threads; ++t) {
        workers.emplace_back([&c, rounds, t] { stress_worker(c, rounds, t); });
    }
    std::thread driver([&] {
        while (!stop_cycles.load(std::memory_order_relaxed)) {
            collector::force_collect(true);
            cycles.fetch_add(1, std::memory_order_relaxed);
        }
    });
    for (auto& w : workers) {
        w.join();
    }
    stop_cycles = true;
    driver.join();
    std::fprintf(stderr, "weak expiry stress: threads %u made %ld dropped %ld published %ld unpublished %ld erased %ld locks %ld revived %ld null_again %ld cycles %ld\n",
                 threads, c.made.load(), c.dropped.load(), c.published.load(), c.unpublished.load(), c.erased.load(), c.locks.load(), c.revived.load(),
                 c.null_again.load(), cycles.load());
    EXPECT_GT(c.dropped.load(), 0);
    EXPECT_GT(cycles.load(), 0);
    EXPECT_EQ(c.fail_live_expired.load(), 0) << "a held object's weak pointer expired";
    EXPECT_EQ(c.fail_live_unequal.load(), 0) << "two cells of a held object, or a cell and the strong pointer, were unequal or hashed apart";
    EXPECT_EQ(c.fail_live_lock.load(), 0) << "a held object's weak pointer did not lock to it";
    EXPECT_EQ(c.fail_live_lookup.load(), 0) << "a held object's key was not found by its other cell";
    EXPECT_EQ(c.fail_hash.load(), 0) << "a hash changed";
    EXPECT_EQ(c.fail_dead_lock.load(), 0) << "an expired weak pointer locked";
    EXPECT_EQ(c.fail_dead_equal.load(), 0) << "an expired weak pointer was unequal to itself or to the object's other expired cell";
    EXPECT_EQ(c.fail_lock_object.load(), 0) << "a lock returned a destroyed object";
    EXPECT_EQ(c.fail_lock_cell.load(), 0) << "the cell a lock went through did not name the object, or was expired";
    EXPECT_EQ(c.fail_lock_other.load(), 0) << "the other cell of an object a lock took was expired (entry 1198, case A)";
    EXPECT_EQ(c.fail_published_live.load(), 0) << "the queue published a weak pointer that was not expired";
    EXPECT_EQ(c.fail_final.load(), 0) << "a worker's table, weak_map and counts did not agree at the end (a published key that erased no entry of the map: F1)";
    EXPECT_EQ(c.published.load() + c.unpublished.load(), c.dropped.load());
    EXPECT_EQ(c.erased.load(), c.published.load());
}
