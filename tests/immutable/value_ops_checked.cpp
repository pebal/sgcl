//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// An immutable map walked with a test of the caller's
// (detail::ValueOps::for_each_entry_checked; DESIGN 1562): its version held
// for the call whatever order is asked, the places gathered in it for the
// key order of the library's keys (KeyOrderForm::version), the found form
// for keys of the program's text, the test after each fn (and after each
// key's text and find of the program's): the program's code that assigns the
// map a new version leaves every entry of the walked one given, alive, but
// in the found form, which finds each entry in the map as it is then; a
// test that says no or throws ends the walk where it stands. The same for
// an immutable list, vector and set walked by the checked form of a
// sequence's and a set's entries (detail::ValueOps::for_each_checked;
// DESIGN 1563): the walked version held by a copy of the handle.
#include <tests/types.h>
#include <sgcl/immutable/list.h>
#include <sgcl/immutable/map.h>
#include <sgcl/immutable/set.h>
#include <sgcl/immutable/vector.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/string.h>
#include <sgcl/core/detail/value_ops.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

using detail::EntryOrder;
using detail::KeyOrderForm;

namespace immutable_value_ops_checked_test {
    constexpr uint64_t Alive = 0xA11CEA11CEA11CEull;
    constexpr uint64_t Destroyed = 0xDEADDEADDEADDEADull;

    struct cv {
        int64_t v = 0;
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
        friend bool operator==(const cv& a, const cv& b) {
            return a.v == b.v;
        }
        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    // a key of the program's text
    struct pk {
        int64_t k = 0;
        string to_text() const {
            return string(std::to_string(k));
        }
        static optional<pk> from_text(const string& s) {
            return pk{std::stoll(std::string(s.as_string_view()))};
        }
        friend bool operator==(const pk&, const pk&) = default;
    };

    struct pk_hash {
        size_t operator()(const pk& k) const noexcept {
            return size_t(k.k) * 0x9e3779b97f4a7c15ull;
        }
    };

    template<class K>
    K key_of(int64_t i) {
        if constexpr (std::is_same_v<K, string>) {
            return string(std::to_string(1000 + i));   // four digits: the keys' texts in the integers' order
        } else {
            return K{i};
        }
    }

    template<class M>
    struct Walk {
        M* m = nullptr;
        int given = 0;
        int dead = 0;
        int tests = 0;
        int stop_at = 0;
        bool throws = false;
    };

    template<class M>
    bool fn(void* c, std::string_view, const void* v, const void*) {
        auto& w = *static_cast<Walk<M>*>(c);
        const cv& x = *static_cast<const cv*>(v);
        if (*static_cast<const volatile uint64_t*>(&x.mark) != Alive) {
            ++w.dead;
            return true;
        }
        if (w.given++ == 0) {
            *w.m = M();   // the program's code drops the walked version
            for (int r = 0; r < 4; ++r) {
                M other;
                for (int64_t i = 0; i < 60; ++i) {
                    other = other.set(key_of<typename M::key_type>(i), cv(-i));
                }
            }
        }
        return true;
    }

    template<class M>
    bool test(void* c) {
        auto& w = *static_cast<Walk<M>*>(c);
        if (++w.tests == w.stop_at) {
            if (w.throws) {
                throw std::runtime_error("the walk's test");
            }
            return false;
        }
        return true;
    }

    template<class M>
    M made(int n) {
        M m;
        for (int64_t i = 0; i < n; ++i) {
            m = m.set(key_of<typename M::key_type>(i), cv(i));
        }
        return m;
    }
}

using namespace immutable_value_ops_checked_test;

TEST(ImmutableValueOpsChecked, KeyOrderForms) {
    EXPECT_EQ((detail::value_ops<immutable::map<int64_t, cv>>()->key_order), KeyOrderForm::version);
    EXPECT_EQ((detail::value_ops<immutable::map<string, cv>>()->key_order), KeyOrderForm::version);
    EXPECT_EQ((detail::value_ops<immutable::map<pk, cv, pk_hash>>()->key_order), KeyOrderForm::found);
}

// The version form, the found form and the own order with the test: the
// map dropped by fn at the first entry (a new, empty version assigned to the
// walked object); the version form and the own order give every entry of the
// walked version alive (its version held for the call), the found form finds
// each later entry in the map as it is then, empty, and passes them over;
// the test after each fn, each key's text of the program's and each find
// that runs the program's code
TEST(ImmutableValueOpsChecked, VersionHeldWithTheTest) {
    auto each = []<class M>(const char* name, bool found) {
        for (int n : {6, 60}) {
            for (EntryOrder order : {EntryOrder::sorted, EntryOrder::unsorted}) {
                M m = made<M>(n);
                Walk<M> w;
                w.m = &m;
                EXPECT_TRUE(detail::value_ops<M>()->for_each_entry_checked(&m, &w, &fn<M>, order, &test<M>, &w)) << name;
                EXPECT_EQ(w.dead, 0) << name;
                if (found && order == EntryOrder::sorted) {
                    EXPECT_EQ(w.given, 1) << name;            // the rest erased by the new version: passed over
                    EXPECT_EQ(w.tests, n + n + 1) << name;    // each key's text, each find (the key's hash and equality), the one fn
                } else {
                    EXPECT_EQ(w.given, n) << name << " order " << int(order);
                    EXPECT_EQ(w.tests, found ? n + n : n) << name << " order " << int(order);   // each fn, and each key's text of the program's
                }
            }
        }
    };
    each.template operator()<immutable::map<int64_t, cv>>("int64 keys", false);
    each.template operator()<immutable::map<string, cv>>("string keys", false);
    each.template operator()<immutable::map<pk, cv, pk_hash>>("keys of the program's text", true);
}

// The test says no after the third entry, or throws there
TEST(ImmutableValueOpsChecked, TestStopsAndThrows) {
    using M = immutable::map<int64_t, cv>;
    for (EntryOrder order : {EntryOrder::sorted, EntryOrder::unsorted}) {
        for (bool throws : {false, true}) {
            M m = made<M>(20);
            M keep = m;
            Walk<M> w;
            w.m = &m;
            w.stop_at = 3;
            w.throws = throws;
            if (throws) {
                EXPECT_THROW(detail::value_ops<M>()->for_each_entry_checked(&m, &w, &fn<M>, order, &test<M>, &w), std::runtime_error);
            } else {
                EXPECT_FALSE(detail::value_ops<M>()->for_each_entry_checked(&m, &w, &fn<M>, order, &test<M>, &w));
            }
            EXPECT_EQ(w.given, 3);
            EXPECT_EQ(keep.size(), 20u);
        }
    }
}

namespace immutable_value_ops_checked_test {
    struct cv_hash {
        size_t operator()(const cv& e) const noexcept {
            return size_t(e.v) * 0x9e3779b97f4a7c15ull;
        }
    };

    template<class O>
    constexpr bool HasEachChecked = requires(const O* p) { p->for_each_checked; };

    // The checked walk, or on the base, which has none, for_each with the
    // test after each fn, as a caller there walks
    template<class O>
    bool each_checked(const O* o, const void* c, void* ctx, detail::ElementFn fn, detail::CheckFn check, void* check_ctx) {
        if constexpr (HasEachChecked<O>) {
            struct One {
                void* ctx;
                detail::ElementFn fn;
            };
            One w{ctx, fn};
            return o->for_each_checked(c, &w, [](void* x, const void* e, const void*) {
                auto& v = *static_cast<One*>(x);
                return v.fn(v.ctx, e);
            }, check, check_ctx);
        } else {
            struct Both {
                void* ctx;
                detail::ElementFn fn;
                detail::CheckFn check;
                void* check_ctx;
            };
            Both b{ctx, fn, check, check_ctx};
            return o->for_each(c, &b, [](void* x, const void* e) {
                auto& w = *static_cast<Both*>(x);
                return w.fn(w.ctx, e) && w.check(w.check_ctx);
            });
        }
    }

    template<class C>
    C made_seq(int n) {
        C c;
        for (int64_t i = 0; i < n; ++i) {
            if constexpr (requires { c.push_back(cv(i)); }) {
                c = c.push_back(cv(i));
            } else if constexpr (requires { c.push_front(cv(i)); }) {
                c = c.push_front(cv(i));
            } else {
                c = c.insert(cv(i));
            }
        }
        return c;
    }

    template<class C>
    struct SeqWalk {
        C* c = nullptr;
        int given = 0;
        int dead = 0;
        int tests = 0;
        int stop_at = 0;
        std::vector<int64_t> values;
    };

    // At the first element the program's code drops the walked version and
    // collects, then fills new versions over the freed pages
    template<class C>
    bool seq_fn(void* x, const void* e) {
        auto& w = *static_cast<SeqWalk<C>*>(x);
        const cv& el = *static_cast<const cv*>(e);
        if (*static_cast<const volatile uint64_t*>(&el.mark) != Alive) {
            ++w.dead;
            return true;
        }
        w.values.push_back(el.v);
        if (w.given++ == 0) {
            *w.c = C();
            collector::force_collect(true);
            for (int r = 0; r < 4; ++r) {
                (void)made_seq<C>(80);
            }
        }
        return true;
    }

    template<class C>
    bool seq_test(void* x) {
        auto& w = *static_cast<SeqWalk<C>*>(x);
        return ++w.tests != w.stop_at;
    }
}

// The version held: every element of the walked version given once, alive,
// in its order, though fn assigned the walked object an empty version and a
// collection ran; one test after each fn; a test that says no ends the walk
TEST(ImmutableValueOpsChecked, SequencesVersionHeldWithTheTest) {
    auto each = []<class C>(const char* name) {
        for (int n : {6, 60}) {
            C c = made_seq<C>(n);
            std::vector<int64_t> order;
            for (const cv& e : c) {
                order.push_back(e.v);
            }
            SeqWalk<C> w;
            w.c = &c;
            EXPECT_TRUE(each_checked(detail::value_ops<C>(), &c, &w, &seq_fn<C>, &seq_test<C>, &w)) << name;
            EXPECT_EQ(w.dead, 0) << name << " n=" << n;
            EXPECT_EQ(w.values, order) << name << " n=" << n;
            EXPECT_EQ(w.tests, n) << name;
            EXPECT_TRUE(c.empty()) << name;
            C d = made_seq<C>(n);
            SeqWalk<C> s;
            s.c = &d;
            s.stop_at = 2;
            EXPECT_FALSE(each_checked(detail::value_ops<C>(), &d, &s, &seq_fn<C>, &seq_test<C>, &s)) << name;
            EXPECT_EQ(s.given, 2) << name;
        }
    };
    each.template operator()<immutable::list<cv>>("list");
    each.template operator()<immutable::vector<cv>>("vector");
    each.template operator()<immutable::set<cv, cv_hash>>("set");
}
