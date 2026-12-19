//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Core's check points (DESIGN 1562): the walk of a map with a test of the
// caller's (detail::ValueOps::for_each_entry_checked) through every form of
// MapOps::_in_order, the form a map's walk in key order takes named by the
// table (key_order), and the checked byte entries of a program's own block.
// Each arm runs the program's code across it — an erase, a holder
// destroyed, a test that stops the walk or throws — and each value carries
// a canary its destructor overwrites, so that a destroyed value given to fn
// is counted, never read as a live one. The immutable map's version form is
// tests/immutable/value_ops_checked.cpp.
#include <tests/types.h>
#include <sgcl/core/family.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/ordered_map.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/detail/value_ops.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl;
using sgcl::detail::EntryOrder;
using sgcl::detail::KeyOrderForm;
using sgcl::detail::ValueOps;

namespace value_ops_checked_test {
    constexpr uint64_t Alive = 0xA11CEA11CEA11CEull;
    constexpr uint64_t Destroyed = 0xDEADDEADDEADDEADull;

    // a value whose destructor overwrites its canary
    struct cv {
        int64_t v = 0;
        uint64_t pad[3] = {};
        uint64_t mark = Alive;

        cv() = default;
        cv(int64_t x) : v(x) {}
        cv(const cv& o) : v(o.v) {}
        cv& operator=(const cv& o) {
            v = o.v;
            return *this;
        }
        ~cv() {
            *static_cast<volatile uint64_t*>(&mark) = Destroyed;
        }
        void describe(field_list& f) {
            f.add("v", v);
        }

        bool alive() const {
            return *static_cast<const volatile uint64_t*>(&mark) == Alive;
        }
    };

    template<class K>
    K key_at(int64_t k) {
        if constexpr (std::is_same_v<K, string>) {
            return string(std::to_string(k));
        } else if constexpr (std::is_same_v<K, std::string>) {
            return std::to_string(k);
        } else {
            return K(k);
        }
    }

    // A test that counts its calls and says no, or throws, at call `at`
    struct Counter {
        int calls = 0;
        int at = 0;   // 0: never
        bool throws = false;

        static bool call(void* c) {
            auto& x = *static_cast<Counter*>(c);
            ++x.calls;
            if (x.calls == x.at) {
                if (x.throws) {
                    throw std::runtime_error("the walk's test");
                }
                return false;
            }
            return true;
        }
    };

    // What the walk's fn does at the entry of value `at`
    enum class Act { none, erase_self, erase_next, erase_all, grow };

    template<class M>
    struct WalkRun {
        M* m = nullptr;
        Act act = Act::none;
        int64_t at = 3;
        int given = 0;
        int dead = 0;
        std::vector<int64_t> values;
    };

    template<class M>
    bool own_fn(void* c, std::string_view, const void* v, const void*) {
        auto& r = *static_cast<WalkRun<M>*>(c);
        const cv& x = *static_cast<const cv*>(v);
        if (!x.alive()) {
            ++r.dead;
            return true;
        }
        ++r.given;
        r.values.push_back(x.v);
        if (x.v == r.at) {
            using K = typename M::key_type;
            switch (r.act) {
                case Act::none:
                    break;
                case Act::erase_self:
                    r.m->erase(key_at<K>(r.at));
                    break;
                case Act::erase_next:
                    r.m->erase(key_at<K>(r.at + 1));
                    break;
                case Act::erase_all:
                    r.m->clear();
                    break;
                case Act::grow:
                    for (int64_t k = 1000; k < 1400; ++k) {
                        (*r.m)[key_at<K>(k)] = cv(k);   // a hashed map rehashes
                    }
                    break;
            }
        }
        return true;
    }

    template<class M>
    M filled(int n) {
        M m;
        for (int64_t k = 0; k < n; ++k) {
            m[key_at<typename M::key_type>(k)] = cv(k);
        }
        return m;
    }

    bool each_once(std::vector<int64_t> v) {
        std::sort(v.begin(), v.end());
        return std::adjacent_find(v.begin(), v.end()) == v.end();
    }
}

using namespace value_ops_checked_test;

// The held own order of the library's node maps (the form D of the sketch):
// the entry the walk stands on erased by fn, the next one, every one, and a
// growth that rehashes a hashed map; no destroyed value given, every entry
// the program left given once, none added given; 6 entries (the frame) and
// 40 (the lists). The walk with no test steps from the node fn unlinked
// (DESIGN 1550 R5, its graph test GraphProgramMap.KeyTextErasesItsOwnEntryOfASortedMap)
TEST(ValueOpsChecked, OwnOrderHeldAcrossTheProgramsCode) {
    auto each = []<class M>(const char* name) {
        for (int n : {6, 40}) {
            for (Act act : {Act::erase_self, Act::erase_next, Act::erase_all, Act::grow}) {
                M m = filled<M>(n);
                WalkRun<M> r;
                r.m = &m;
                r.act = act;
                Counter t;
                EXPECT_TRUE(detail::value_ops<M>()->for_each_entry_checked(&m, &r, &own_fn<M>, EntryOrder::unsorted, &Counter::call, &t));
                std::printf("%s n=%d act=%d: given %d, dead %d, tests %d\n", name, n, int(act), r.given, r.dead, t.calls);
                EXPECT_EQ(r.dead, 0) << name;
                EXPECT_EQ(t.calls, r.given) << name;   // one test after each fn (keys of the library's)
                if (act == Act::erase_self || act == Act::grow) {
                    EXPECT_EQ(r.given, n) << name << " act " << int(act);
                } else if (act == Act::erase_next) {
                    EXPECT_TRUE(r.given == n || r.given == n - 1) << name << " " << r.given;   // n - 1 where the next was still ahead
                } else {
                    EXPECT_LE(r.given, n) << name;
                }
                EXPECT_TRUE(each_once(r.values)) << name;
                for (int64_t k : r.values) {
                    EXPECT_LT(k, 1000) << name;   // none added given
                }
            }
        }
    };
    each.template operator()<sorted_map<int64_t, cv>>("sorted_map");
    each.template operator()<map<int64_t, cv>>("map");
    each.template operator()<ordered_map<int64_t, cv>>("ordered_map");
    each.template operator()<sorted_map<string, cv>>("sorted_map of strings");
    each.template operator()<map<std::string, cv>>("map of std::string");
}

// The held own order stops where the test says no and ends with the
// exception the test throws, after the entry it followed
TEST(ValueOpsChecked, OwnOrderHeldTestStopsAndThrows) {
    using M = map<int64_t, cv>;
    for (int n : {6, 40}) {
        M m = filled<M>(n);
        WalkRun<M> r;
        r.m = &m;
        Counter stop{.at = 3};
        EXPECT_FALSE(detail::value_ops<M>()->for_each_entry_checked(&m, &r, &own_fn<M>, EntryOrder::unsorted, &Counter::call, &stop));
        EXPECT_EQ(r.given, 3);
        WalkRun<M> q;
        q.m = &m;
        Counter thrower{.at = 2, .throws = true};
        EXPECT_THROW(detail::value_ops<M>()->for_each_entry_checked(&m, &q, &own_fn<M>, EntryOrder::unsorted, &Counter::call, &thrower), std::runtime_error);
        EXPECT_EQ(q.given, 2);
        EXPECT_EQ(m.size(), size_t(n));
    }
}

// unsorted_plain keeps the map's own iteration: the test after each fn,
// nothing held (an fn that runs no code of the program); the same with no
// test, and the checked entry given a null test walks as for_each_entry_in
TEST(ValueOpsChecked, UnsortedPlainAndNoTestKeepTheOwnIteration) {
    using M = sorted_map<int64_t, cv>;
    M m = filled<M>(10);
    WalkRun<M> r;
    r.m = &m;
    Counter t;
    EXPECT_TRUE(detail::value_ops<M>()->for_each_entry_checked(&m, &r, &own_fn<M>, EntryOrder::unsorted_plain, &Counter::call, &t));
    EXPECT_EQ(r.given, 10);
    EXPECT_EQ(t.calls, 10);
    WalkRun<M> q;
    q.m = &m;
    EXPECT_TRUE(detail::value_ops<M>()->for_each_entry_checked(&m, &q, &own_fn<M>, EntryOrder::unsorted, nullptr, nullptr));
    EXPECT_EQ(q.given, 10);
    WalkRun<M> u;
    u.m = &m;
    EXPECT_TRUE(detail::value_ops<M>()->for_each_entry_in(&m, &u, [](void* c, std::string_view k, const void* v) { return own_fn<M>(c, k, v, nullptr); }, EntryOrder::unsorted_plain));
    EXPECT_EQ(u.values, q.values);
}

namespace value_ops_checked_test {
    // A key of the program's text whose to_text erases its own entry once
    template<class M>
    struct ek {
        int64_t k = 0;
        ek() = default;
        ek(int64_t x) : k(x) {}
        string to_text() const;
        static optional<ek> from_text(const string& s) {
            return ek{std::stoll(std::string(s.as_string_view()))};
        }
        friend bool operator==(const ek&, const ek&) = default;
        friend auto operator<=>(const ek&, const ek&) = default;
    };

    struct ek_hash {
        template<class K>
        size_t operator()(const K& k) const noexcept {
            return size_t(k.k) * 0x9e3779b97f4a7c15ull;
        }
    };

    struct own_tag;
    struct held_tag;
    using SortedEk = sorted_map<ek<own_tag>, cv>;
    using HashedEk = map<ek<held_tag>, cv, ek_hash>;

    SortedEk* erase_own_sorted = nullptr;
    HashedEk* erase_own_hashed = nullptr;
    int64_t erase_own_at = 3;

    // The erase destroys the entry whose key this is: the text is made from
    // the value read before it
    template<class M>
    string ek<M>::to_text() const {
        const int64_t own = k;
        if constexpr (std::is_same_v<M, own_tag>) {
            if (own == erase_own_at && erase_own_sorted) {
                auto* m = erase_own_sorted;
                erase_own_sorted = nullptr;
                m->erase(ek{own});
            }
        } else {
            if (own == erase_own_at && erase_own_hashed) {
                auto* m = erase_own_hashed;
                erase_own_hashed = nullptr;
                m->erase(ek{own});
            }
        }
        return string(std::to_string(own));
    }
}

// A key's text that erases its own entry inside the held own order: the
// entry passed over (its node asked again after the test that follows the
// key's text), its value never read; a sorted and a hashed map, 6 and 40
// entries. On the tip the walk in the own order steps from the unlinked
// node (DESIGN 1550 R5)
TEST(ValueOpsChecked, KeyTextErasesItsOwnEntryInTheOwnOrder) {
    for (int n : {6, 40}) {
        SortedEk s;
        HashedEk h;
        for (int64_t k = 1; k <= n; ++k) {
            s[ek<own_tag>{k}] = cv(k);
            h[ek<held_tag>{k}] = cv(k);
        }
        erase_own_sorted = &s;
        erase_own_hashed = &h;
        WalkRun<SortedEk> rs;
        rs.m = &s;
        WalkRun<HashedEk> rh;
        rh.m = &h;
        Counter ts;
        Counter th;
        EXPECT_TRUE(detail::value_ops<SortedEk>()->for_each_entry_checked(&s, &rs, &own_fn<SortedEk>, EntryOrder::unsorted, &Counter::call, &ts));
        EXPECT_TRUE(detail::value_ops<HashedEk>()->for_each_entry_checked(&h, &rh, &own_fn<HashedEk>, EntryOrder::unsorted, &Counter::call, &th));
        erase_own_sorted = nullptr;
        erase_own_hashed = nullptr;
        EXPECT_EQ(rs.dead + rh.dead, 0);
        EXPECT_EQ(rs.given, n - 1);
        EXPECT_EQ(rh.given, n - 1);
        EXPECT_EQ(ts.calls, n + n - 1);   // after each key's text and each fn
        EXPECT_EQ(th.calls, n + n - 1);
        EXPECT_EQ(s.size(), size_t(n - 1));
        EXPECT_EQ(std::count(rs.values.begin(), rs.values.end(), erase_own_at), 0);
        EXPECT_EQ(std::count(rh.values.begin(), rh.values.end(), erase_own_at), 0);
    }
}

namespace value_ops_checked_test {
    // A key of the program's text whose to_text destroys the map's holder
    // at its second call; the texts taken counted. The key may lie in the
    // map it destroys (a node of std's map, freed at once): its value is
    // read before the holder goes, the text made from the copy, so that the
    // key's own code reads nothing of the destroyed map and every read of
    // freed memory the address sanitizer reports is the walk's
    template<class Tag>
    struct dk {
        int64_t k = 0;
        dk() = default;
        dk(int64_t x) : k(x) {}
        string to_text() const;
        static optional<dk> from_text(const string& s) {
            return dk{std::stoll(std::string(s.as_string_view()))};
        }
        friend bool operator==(const dk&, const dk&) = default;
        friend auto operator<=>(const dk&, const dk&) = default;
    };

    void (*destroy_holder)() = nullptr;
    int texts = 0;
    int destroy_at = 2;

    template<class Tag>
    string dk<Tag>::to_text() const {
        const int64_t own = k;
        ++texts;
        if (texts == destroy_at && destroy_holder) {
            void (*f)() = destroy_holder;
            destroy_holder = nullptr;
            f();   // `this` may be freed from here on
        }
        return string(std::to_string(own));
    }

    // A program's map over std::map, with find or not, its size() saying
    // what `says` says when set
    template<class K, class V, bool Find>
    struct pmap {
        using key_type = K;
        using mapped_type = V;
        using value_type = std::pair<const K, V>;
        using iterator = typename std::map<K, V>::iterator;
        using const_iterator = typename std::map<K, V>::const_iterator;
        std::map<K, V> m;
        size_t says = SIZE_MAX;
        mutable int finds = 0;

        iterator begin() {
            return m.begin();
        }
        iterator end() {
            return m.end();
        }
        const_iterator begin() const {
            return m.begin();
        }
        const_iterator end() const {
            return m.end();
        }
        size_t size() const {
            return says == SIZE_MAX ? m.size() : says;
        }
        V& operator[](const K& k) {
            return m[k];
        }
        void erase(const K& k) {
            m.erase(k);
        }
        void clear() {
            m.clear();
        }
        const_iterator find(const K& k) const requires Find {
            ++finds;
            return m.find(k);
        }
    };

    // A holder the program's code may destroy, and the test that asks it
    template<class M>
    struct Holder {
        std::optional<M> h;

        static bool alive(void* c) {
            return static_cast<Holder*>(c)->h.has_value();
        }
    };

    template<class M>
    Holder<M>* holder_of = nullptr;

    // The map of `n` entries keyed by dk, its holder destroyed by the key's
    // text at call `destroy_at`, walked in the given order with the
    // holder's test; how many entries were given
    template<class M>
    int walk_destroyed(int n, EntryOrder order, bool* answer) {
        Holder<M> hold;
        hold.h.emplace();
        for (int64_t k = 1; k <= n; ++k) {
            (*hold.h)[typename M::key_type{k}] = cv(k);
        }
        holder_of<M> = &hold;
        destroy_holder = [] { holder_of<M>->h.reset(); };
        texts = 0;
        int given = 0;
        *answer = detail::value_ops<M>()->for_each_entry_checked(&*hold.h, &given, [](void* c, std::string_view, const void* v, const void*) {
            EXPECT_TRUE(static_cast<const cv*>(v)->alive());
            ++*static_cast<int*>(c);
            return true;
        }, order, &Holder<M>::alive, &hold);
        destroy_holder = nullptr;
        holder_of<M> = nullptr;
        EXPECT_FALSE(hold.h.has_value());
        return given;
    }
}

// A key's text that destroys the map's holder, in every form that takes the
// program's key texts: the walk's test after that text ends the walk before
// the map is touched again — before the held form's next held_in (which
// reads a hashed map's table), before the found form's first find, before
// the copied form's next text, before the held own order asks the node
// again, before a program's map's iteration moves on; no entry given past
// it, no destroyed value read. 6 and 40 entries. On the tip the found form
// took every key's text and then found in the destroyed map (DESIGN 1550 R2)
TEST(ValueOpsChecked, KeyTextDestroysTheHolderSeenByTheTest) {
    struct t1;
    struct t2;
    struct t3;
    struct t4;
    struct t5;
    using Held = map<dk<t1>, cv, ek_hash>;
    using HeldSorted = sorted_map<dk<t2>, cv>;
    using Found = pmap<dk<t3>, cv, true>;
    using Copied = pmap<dk<t4>, cv, false>;
    using Own = pmap<dk<t5>, cv, true>;
    EXPECT_EQ(detail::value_ops<Held>()->key_order, KeyOrderForm::held);
    EXPECT_EQ(detail::value_ops<Found>()->key_order, KeyOrderForm::found);
    EXPECT_EQ(detail::value_ops<Copied>()->key_order, KeyOrderForm::copied);
    for (int n : {6, 40}) {
        bool ok = true;
        // the key-ordered forms take every key's text before the first fn
        EXPECT_EQ(walk_destroyed<Held>(n, EntryOrder::sorted, &ok), 0) << n;
        EXPECT_FALSE(ok);
        EXPECT_EQ(texts, 2);
        EXPECT_EQ(walk_destroyed<HeldSorted>(n, EntryOrder::sorted, &ok), 0) << n;
        EXPECT_FALSE(ok);
        EXPECT_EQ(texts, 2);
        EXPECT_EQ(walk_destroyed<Found>(n, EntryOrder::sorted, &ok), 0) << n;
        EXPECT_FALSE(ok);
        EXPECT_EQ(texts, 2);
        EXPECT_EQ(walk_destroyed<Copied>(n, EntryOrder::sorted, &ok), 0) << n;
        EXPECT_FALSE(ok);
        EXPECT_EQ(texts, 2);
        // the own order gives the first entry, then the second key's text
        EXPECT_EQ(walk_destroyed<Held>(n, EntryOrder::unsorted, &ok), 1) << n;
        EXPECT_FALSE(ok);
        EXPECT_EQ(texts, 2);
        EXPECT_EQ(walk_destroyed<Own>(n, EntryOrder::unsorted, &ok), 1) << n;
        EXPECT_FALSE(ok);
        EXPECT_EQ(texts, 2);
    }
}

namespace value_ops_checked_test {
    // A walk in key order whose fn erases two later entries at the first
    template<class M>
    struct EraseAhead {
        M* m;
        int given = 0;
        int dead = 0;
        std::vector<int64_t> values;
    };

    template<class M>
    bool erase_ahead_fn(void* c, std::string_view, const void* v, const void*) {
        auto& r = *static_cast<EraseAhead<M>*>(c);
        const cv& x = *static_cast<const cv*>(v);
        if (!x.alive()) {
            ++r.dead;
            return true;
        }
        if (r.given++ == 0) {
            using K = typename M::key_type;
            r.m->erase(K{3});
            r.m->erase(K{5});
        }
        r.values.push_back(x.v);
        return true;
    }

    template<class M>
    void erase_ahead_case(const char* name, int n, int expect_tests_per_entry) {
        M m;
        for (int64_t k = 1; k <= n; ++k) {
            m[typename M::key_type{k}] = cv(k);
        }
        EraseAhead<M> r{&m};
        Counter t;
        EXPECT_TRUE(detail::value_ops<M>()->for_each_entry_checked(&m, &r, &erase_ahead_fn<M>, EntryOrder::sorted, &Counter::call, &t));
        std::printf("%s n=%d: given %d, dead %d, tests %d\n", name, n, r.given, r.dead, t.calls);
        EXPECT_EQ(r.dead, 0) << name;
        if (detail::value_ops<M>()->key_order == KeyOrderForm::copied) {
            EXPECT_EQ(r.given, n) << name;   // the copies, made before any fn
        } else {
            EXPECT_EQ(r.given, n - 2) << name;   // the two erased passed over
            EXPECT_EQ(std::count(r.values.begin(), r.values.end(), 3), 0) << name;
            EXPECT_EQ(std::count(r.values.begin(), r.values.end(), 5), 0) << name;
        }
        if (expect_tests_per_entry) {
            EXPECT_GE(t.calls, r.given) << name;
        }
    }
}

// Each key-ordered form with the walk's test, an fn that erases two later
// entries at the first: held (text keys, integer keys, the program's text),
// found (std's map, a program's map with find of the library's keys and of
// the program's text), copied; the erased passed over, nothing destroyed
// given, the test called after each fn
TEST(ValueOpsChecked, KeyOrderFormsWithTheTestAcrossAnErase) {
    struct t6;
    struct t7;
    struct t8;
    for (int n : {6, 40}) {
        erase_ahead_case<sorted_map<int64_t, cv>>("held sorted_map<int64>", n, 1);
        erase_ahead_case<map<int64_t, cv>>("held map<int64>", n, 1);
        erase_ahead_case<map<dk<t6>, cv, ek_hash>>("held map<program text>", n, 1);
        erase_ahead_case<pmap<int64_t, cv, true>>("found program map<int64>", n, 1);
        erase_ahead_case<pmap<dk<t7>, cv, true>>("found program map<program text>", n, 1);
        erase_ahead_case<pmap<dk<t8>, cv, false>>("copied program map<program text>", n, 1);
    }
    // text keys of the library's in a map of std: found, no find of the program's
    std::map<std::string, int64_t> sm;
    for (int k = 0; k < 20; ++k) {
        sm[std::to_string(k)] = k;
    }
    Counter t;
    int given = 0;
    using SM = std::map<std::string, int64_t>;
    EXPECT_TRUE(detail::value_ops<SM>()->for_each_entry_checked(&sm, &given, [](void* c, std::string_view, const void*, const void*) {
        ++*static_cast<int*>(c);
        return true;
    }, EntryOrder::sorted, &Counter::call, &t));
    EXPECT_EQ(given, 20);
    EXPECT_EQ(t.calls, 20);   // after each fn alone: std's find runs nothing of the program
}

// The found form of a program's map of the library's keys: its size(), its
// begin(), its end() and its find are the program's code, so the test
// follows the first three once (DESIGN 1650), and then each find, the end()
// it is compared with, and each fn
TEST(ValueOpsChecked, FoundFormTestsAfterAProgramsFind) {
    using M = pmap<int64_t, cv, true>;
    M m;
    for (int64_t k = 1; k <= 10; ++k) {
        m[k] = cv(k);
    }
    Counter t;
    int given = 0;
    EXPECT_TRUE(detail::value_ops<M>()->for_each_entry_checked(&m, &given, [](void* c, std::string_view, const void*, const void*) {
        ++*static_cast<int*>(c);
        return true;
    }, EntryOrder::sorted, &Counter::call, &t));
    EXPECT_EQ(given, 10);
    EXPECT_EQ(m.finds, 10);
    EXPECT_EQ(t.calls, 3 + 3 * 10);
    // the test saying no after the third find: two entries given
    Counter stop{.at = 3 + 3 * 2 + 1};
    given = 0;
    m.finds = 0;
    EXPECT_FALSE(detail::value_ops<M>()->for_each_entry_checked(&m, &given, [](void* c, std::string_view, const void*, const void*) {
        ++*static_cast<int*>(c);
        return true;
    }, EntryOrder::sorted, &Counter::call, &stop));
    EXPECT_EQ(given, 2);
    EXPECT_EQ(m.finds, 3);
}

// Every key-ordered form stops where the test says no and ends with the
// exception it throws, after the third entry: held (text keys, integer
// keys), found (a program's map, its find followed by a test too), by
// places (sorted_plain); the map intact after it
TEST(ValueOpsChecked, KeyOrderFormsStopAndThrow) {
    auto each = []<class M>(const char* name, int at, bool plain) {
        for (int n : {6, 40}) {
            M m;
            for (int64_t k = 1; k <= n; ++k) {
                m[key_at<typename M::key_type>(k)] = cv(k);
            }
            for (EntryOrder order : {EntryOrder::sorted, EntryOrder::sorted_plain}) {
                if (order == EntryOrder::sorted_plain && !plain) {
                    continue;
                }
                for (bool throws : {false, true}) {
                    Counter t{.at = at, .throws = throws};
                    int given = 0;
                    auto fn = [](void* c, std::string_view, const void* v, const void*) {
                        EXPECT_TRUE(static_cast<const cv*>(v)->alive());
                        ++*static_cast<int*>(c);
                        return true;
                    };
                    if (throws) {
                        EXPECT_THROW(detail::value_ops<M>()->for_each_entry_checked(&m, &given, fn, order, &Counter::call, &t), std::runtime_error) << name;
                    } else {
                        EXPECT_FALSE(detail::value_ops<M>()->for_each_entry_checked(&m, &given, fn, order, &Counter::call, &t)) << name;
                    }
                    EXPECT_EQ(given, 3) << name << " n=" << n << " throws " << throws;
                    EXPECT_EQ(m.size(), size_t(n)) << name;
                }
            }
        }
    };
    each.template operator()<sorted_map<string, cv>>("held sorted_map<string>", 3, true);
    each.template operator()<map<string, cv>>("held map<string>", 3, true);
    each.template operator()<map<int64_t, cv>>("held map<int64>", 3, true);
    each.template operator()<pmap<std::string, cv, true>>("found program map<std::string>", 3 + 3 * 3, false);   // a test after its size(), begin() and end(), then after each find, its end() and each fn
}

// The table names each map's key-order form, by the function _in_order's
// branches ask
TEST(ValueOpsChecked, KeyOrderFormNamed) {
    struct t12;
    EXPECT_EQ((detail::value_ops<sorted_map<string, int64_t>>()->key_order), KeyOrderForm::held);
    EXPECT_EQ((detail::value_ops<map<string, int64_t>>()->key_order), KeyOrderForm::held);
    EXPECT_EQ((detail::value_ops<ordered_map<int64_t, int64_t>>()->key_order), KeyOrderForm::held);
    EXPECT_EQ((detail::value_ops<std::map<std::string, int64_t>>()->key_order), KeyOrderForm::found);
    EXPECT_EQ((detail::value_ops<pmap<int64_t, int64_t, true>>()->key_order), KeyOrderForm::found);
    EXPECT_EQ((detail::value_ops<pmap<int64_t, int64_t, false>>()->key_order), KeyOrderForm::copied);
    EXPECT_EQ((detail::value_ops<vector<int64_t>>()->key_order), KeyOrderForm::none);
    EXPECT_EQ((detail::value_ops<int64_t>()->key_order), KeyOrderForm::none);
    // a program's map without find whose values cannot be copied
    struct nocopy {
        int v = 0;
        nocopy() = default;
        nocopy(const nocopy&) = delete;
        nocopy(nocopy&&) = default;
        nocopy& operator=(nocopy&&) = default;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };
    using Refused = pmap<dk<t12>, nocopy, false>;
    EXPECT_EQ((detail::value_ops<Refused>()->key_order), KeyOrderForm::refused);
    Refused r;
    int given = 0;
    Counter t;
    EXPECT_THROW(detail::value_ops<Refused>()->for_each_entry_checked(&r, &given, [](void*, std::string_view, const void*, const void*) { return true; }, EntryOrder::sorted, &Counter::call, &t), std::logic_error);
    EXPECT_EQ(t.calls, 0);
}

namespace value_ops_checked_test {
    // A program's map of the library's keys, not the library's: the own
    // order on its own iteration, the test after each fn; its holder
    // destroyed by fn at the second entry
    using OwnMap = pmap<int64_t, cv, false>;
    Holder<OwnMap>* own_holder = nullptr;
}

// A program's map and std's map in their own order with the walk's test:
// the test after each fn (and after each key's text of the program's,
// KeyTextDestroysTheHolderSeenByTheTest); a holder fn destroys is seen by
// the test before the map's iteration moves on
TEST(ValueOpsChecked, OwnOrderOfStdAndProgramMapsTestedAfterEachCall) {
    Holder<OwnMap> hold;
    hold.h.emplace();
    for (int64_t k = 1; k <= 8; ++k) {
        (*hold.h)[k] = cv(k);
    }
    own_holder = &hold;
    int given = 0;
    EXPECT_FALSE(detail::value_ops<OwnMap>()->for_each_entry_checked(&*hold.h, &given, [](void* c, std::string_view, const void* v, const void*) {
        EXPECT_TRUE(static_cast<const cv*>(v)->alive());
        if (++*static_cast<int*>(c) == 2) {
            own_holder->h.reset();   // the map destroyed under its own iteration
        }
        return true;
    }, EntryOrder::unsorted, &Holder<OwnMap>::alive, &hold));
    own_holder = nullptr;
    EXPECT_EQ(given, 2);
    std::map<int64_t, int64_t> sm;
    for (int64_t k = 0; k < 8; ++k) {
        sm[k] = k;
    }
    Counter t{.at = 4};
    given = 0;
    using IM = std::map<int64_t, int64_t>;
    EXPECT_FALSE(detail::value_ops<IM>()->for_each_entry_checked(&sm, &given, [](void* c, std::string_view, const void*, const void*) {
        ++*static_cast<int*>(c);
        return true;
    }, EntryOrder::unsorted, &Counter::call, &t));
    EXPECT_EQ(given, 4);
}

// A program's map whose size() lies, walked with the test in key order
// (found and copied) and in its own order: every entry given once, whatever
// size() says (less, between the frame and the count, far more)
TEST(ValueOpsChecked, LyingSizeWithTheTest) {
    struct t13;
    auto each = []<class M>(const char* name) {
        for (size_t says : {size_t(1), size_t(20), size_t(1) << 40}) {
            M m;
            for (int64_t k = 1; k <= 40; ++k) {
                m[typename M::key_type{k}] = cv(k);
            }
            m.says = says;
            for (EntryOrder order : {EntryOrder::sorted, EntryOrder::unsorted}) {
                std::vector<int64_t> values;
                Counter t;
                EXPECT_TRUE(detail::value_ops<M>()->for_each_entry_checked(&m, &values, [](void* c, std::string_view, const void* v, const void*) {
                    static_cast<std::vector<int64_t>*>(c)->push_back(static_cast<const cv*>(v)->v);
                    return true;
                }, order, &Counter::call, &t)) << name;
                EXPECT_EQ(values.size(), 40u) << name << " says " << says;
                EXPECT_TRUE(each_once(values)) << name;
            }
        }
    };
    each.template operator()<pmap<int64_t, cv, true>>("found");
    each.template operator()<pmap<int64_t, cv, false>>("copied");
    each.template operator()<pmap<dk<t13>, cv, true>>("found, the program's text");
}

namespace value_ops_checked_test {
    // A program's block of bytes whose resize, data() or size() misbehaves
    struct obytes {
        using value_type = std::byte;
        using iterator = std::byte*;
        using const_iterator = const std::byte*;
        std::vector<std::byte> v;
        size_t short_by = 0;           // resize leaves this many fewer
        bool shrink_in_data = false;   // data() halves the block's count
        mutable int calls = 0;

        std::byte* begin() {
            return v.data();
        }
        std::byte* end() {
            return v.data() + v.size();
        }
        const std::byte* begin() const {
            return v.data();
        }
        const std::byte* end() const {
            return v.data() + v.size();
        }
        std::byte* data() {
            ++calls;
            return v.data();
        }
        const std::byte* data() const {
            ++calls;
            if (shrink_in_data) {
                const_cast<obytes*>(this)->v.resize(v.size() / 2);
            }
            return v.data();
        }
        size_t size() const {
            ++calls;
            return v.size();
        }
        void resize(size_t n) {
            ++calls;
            v.resize(n > short_by ? n - short_by : 0);
        }
        void push_back(std::byte b) {
            v.push_back(b);
        }
        void clear() {
            v.clear();
        }
    };

    // The same giving its bytes in one call (family::bytes)
    struct fbytes : obytes {
        using families = sgcl::families<family::bytes>;

        span<const std::byte> as_span() const {
            ++calls;
            return span<const std::byte>(v.data(), v.size());
        }
    };

    static_assert(req::declares<fbytes, family::bytes> && !req::declares<obytes, family::bytes>);
}

// assign_bytes_checked: the test after each of the program's three calls;
// a resize that leaves fewer than n refused, nothing written past it; the
// test saying no at each point; byte_data_checked: data() first and size()
// last, a test after each (a data() that shrinks its block gives the count
// after it), one call and one test for a type of family::bytes; neither
// entry for the library's and std's blocks, which keep the one-call copy
TEST(ValueOpsChecked, ByteEntriesOfTheProgramsOwnBlock) {
    const ValueOps* o = detail::value_ops<obytes>();
    ASSERT_TRUE(o->assign_bytes_checked && o->byte_data_checked);
    EXPECT_EQ(detail::value_ops<vector<std::byte>>()->assign_bytes_checked, nullptr);
    EXPECT_EQ(detail::value_ops<vector<std::byte>>()->byte_data_checked, nullptr);
    EXPECT_EQ(detail::value_ops<std::vector<std::byte>>()->assign_bytes_checked, nullptr);
    const uint8_t in[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    obytes b;
    Counter t;
    EXPECT_TRUE(o->assign_bytes_checked(&b, in, 8, &t, &Counter::call));
    EXPECT_EQ(t.calls, 3);
    EXPECT_EQ(b.calls, 3);
    ASSERT_EQ(b.v.size(), 8u);
    EXPECT_EQ(int(b.v[7]), 8);
    // n = 0: the resize and its test alone
    obytes e;
    Counter te;
    EXPECT_TRUE(o->assign_bytes_checked(&e, in, 0, &te, &Counter::call));
    EXPECT_EQ(te.calls, 1);
    EXPECT_TRUE(e.v.empty());
    // the resize leaves 5 of 8: refused, nothing written
    obytes s;
    s.short_by = 3;
    Counter ts;
    EXPECT_FALSE(o->assign_bytes_checked(&s, in, 8, &ts, &Counter::call));
    EXPECT_EQ(s.v.size(), 5u);
    EXPECT_EQ(int(s.v[4]), 0);
    // the test says no after the resize, after data(), after size(): the
    // program's next call never made
    for (int at : {1, 2, 3}) {
        obytes x;
        Counter tx{.at = at};
        EXPECT_FALSE(o->assign_bytes_checked(&x, in, 8, &tx, &Counter::call)) << at;
        EXPECT_EQ(x.calls, at) << at;
        EXPECT_TRUE(x.v.empty() || int(x.v[0]) == 0) << at;   // nothing copied
        Counter thr{.at = at, .throws = true};
        obytes y;
        EXPECT_THROW(o->assign_bytes_checked(&y, in, 8, &thr, &Counter::call), std::runtime_error);
    }
    // byte_data_checked of the general form: two calls, two tests
    size_t n = 0;
    Counter tr;
    b.calls = 0;
    const std::byte* d = o->byte_data_checked(&b, &n, &tr, &Counter::call);
    EXPECT_EQ(d, b.v.data());
    EXPECT_EQ(n, 8u);
    EXPECT_EQ(tr.calls, 2);
    EXPECT_EQ(b.calls, 2);
    for (int at : {1, 2}) {
        Counter tx{.at = at};
        b.calls = 0;
        EXPECT_EQ(o->byte_data_checked(&b, &n, &tx, &Counter::call), nullptr) << at;
        EXPECT_EQ(b.calls, at) << at;
    }
    // a data() that halves the block: the count read after it says so
    b.shrink_in_data = true;
    Counter tk;
    d = o->byte_data_checked(&b, &n, &tk, &Counter::call);
    EXPECT_EQ(d, b.v.data());
    EXPECT_EQ(n, 4u);
    b.shrink_in_data = false;
    // empty: a pointer that is not null, a count of 0
    obytes z;
    Counter tz;
    EXPECT_NE(o->byte_data_checked(&z, &n, &tz, &Counter::call), nullptr);
    EXPECT_EQ(n, 0u);
    // family::bytes: as_span() alone, one test
    const ValueOps* f = detail::value_ops<fbytes>();
    ASSERT_TRUE(f->byte_data_checked);
    fbytes fb;
    fb.v.assign(3, std::byte{9});
    Counter tf;
    d = f->byte_data_checked(&fb, &n, &tf, &Counter::call);
    EXPECT_EQ(d, fb.v.data());
    EXPECT_EQ(n, 3u);
    EXPECT_EQ(tf.calls, 1);
    EXPECT_EQ(fb.calls, 1);
    Counter tno{.at = 1};
    EXPECT_EQ(f->byte_data_checked(&fb, &n, &tno, &Counter::call), nullptr);
}

namespace value_ops_checked_test {
    // A range of the program's own over records of one number, its iterator
    // giving each as a const object made at each step (ByValue) or as a
    // reference (DESIGN 1624, round 2)
    struct one_number {
        int64_t n = 0;
        void describe(field_list& f) {
            f.add("n", n);
        }
    };

    template<bool ByValue>
    struct own_numbers {
        sgcl::vector<one_number> v;

        using value_type = one_number;

        struct iterator {
            using value_type = one_number;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::forward_iterator_tag;

            const one_number* p = nullptr;

            std::conditional_t<ByValue, const one_number, const one_number&> operator*() const {
                return *p;
            }
            iterator& operator++() {
                ++p;
                return *this;
            }
            iterator operator++(int) {
                iterator t = *this;
                ++p;
                return t;
            }
            friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a.p == b.p;
            }
        };

        own_numbers() = default;
        template<class It>
        own_numbers(It b, It e) {
            for (; b != e; ++b) {
                v.push_back(*b);
            }
        }

        iterator begin() const {
            return iterator{v.data()};
        }
        iterator end() const {
            return iterator{v.data() + v.size()};
        }
        size_t size() const {
            return v.size();
        }
        void push_back(const one_number& x) {
            v.push_back(x);
        }
        void clear() {
            v.clear();
        }
    };
}

// The table: the new members at its end, key_order in the padding
// (sgcl/core/mapper.h asserts the offsets); a node map's checked entry set,
// a sequence's not; elements_by_value and copy_elements set for a program's
// range whose iterator gives values alone (DESIGN 1624, round 2)
TEST(ValueOpsChecked, TableMembers) {
    using namespace value_ops_checked_test;
    EXPECT_EQ(sizeof(ValueOps), 520u);
    EXPECT_NE((detail::value_ops<map<string, int64_t>>()->for_each_entry_checked), nullptr);
    EXPECT_EQ((detail::value_ops<vector<int64_t>>()->for_each_entry_checked), nullptr);
    EXPECT_FALSE((detail::value_ops<vector<int64_t>>()->elements_by_value));
    EXPECT_EQ((detail::value_ops<vector<int64_t>>()->copy_elements), nullptr);
    EXPECT_FALSE((detail::value_ops<own_numbers<false>>()->elements_by_value));
    EXPECT_EQ((detail::value_ops<own_numbers<false>>()->copy_elements), nullptr);
    EXPECT_TRUE((detail::value_ops<own_numbers<true>>()->elements_by_value));
    EXPECT_NE((detail::value_ops<own_numbers<true>>()->copy_elements), nullptr);
}

// copy_elements: the copies in the range's order in a block the owner holds,
// stage_stride bytes apart; the test after begin() (call 1), after end()
// (call 2) and after each copy (calls 3 to 5): a no at any of them gives
// false and nothing; empty: true, no copy (DESIGN 1624, round 2)
TEST(ValueOpsChecked, CopyElementsOfARangeGivingValues) {
    using namespace value_ops_checked_test;
    const ValueOps* ops = detail::value_ops<own_numbers<true>>();
    own_numbers<true> r;
    for (const int64_t k : {4, 5, 6}) {
        r.push_back(one_number{k});
    }
    tracked_ptr<const void> owner;
    const void* first = nullptr;
    size_t n = 99;
    Counter never;
    ASSERT_TRUE(ops->copy_elements(&r, owner, first, n, &Counter::call, &never));
    EXPECT_EQ(never.calls, 5);
    ASSERT_EQ(n, 3u);
    EXPECT_TRUE(owner);
    ASSERT_NE(first, nullptr);
    const auto* e = static_cast<const unsigned char*>(first);
    for (size_t i = 0; i < n; ++i) {
        const auto* x = reinterpret_cast<const one_number*>(e + i * ops->stage_stride);
        EXPECT_EQ(x->n, int64_t(4 + i));
        EXPECT_NE(x, &r.v[i]);   // a copy, never the range's own element
    }
    for (const int at : {1, 2, 3, 5}) {
        SCOPED_TRACE(at);
        Counter stop{.at = at};
        tracked_ptr<const void> o;
        const void* f = nullptr;
        size_t m = 0;
        EXPECT_FALSE(ops->copy_elements(&r, o, f, m, &Counter::call, &stop));
        EXPECT_EQ(stop.calls, at);
        EXPECT_FALSE(o);
        EXPECT_EQ(f, nullptr);
        EXPECT_EQ(m, 0u);
    }
    own_numbers<true> empty;
    Counter none;
    size_t m = 99;
    EXPECT_TRUE(ops->copy_elements(&empty, owner, first, m, &Counter::call, &none));
    EXPECT_EQ(m, 0u);
    EXPECT_EQ(none.calls, 2);
}
