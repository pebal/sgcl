//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The algebra of immutable::map and immutable::set (merge, merge_with,
// intersect, subtract) and filter and update_if of every container of the
// module, at their boundaries (DESIGN 408): an empty side, a side and
// itself, a side made from the other (subtries shared), keys whose hashes
// collide to the last bit (chains), against std models; the inputs
// unchanged, the untouched subtries shared, a throwing copy leaving
// nothing made.
#include <tests/types.h>
#include <tests/throwing.h>

#include <algorithm>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {
    using M = sgcl::immutable::map<int, int>;
    using S = sgcl::immutable::set<int>;

    // A hash of seven values: keys share slots and hang in chains
    struct Weak {
        size_t operator()(int k) const noexcept {
            return size_t(k % 7);
        }
    };

    using WM = sgcl::immutable::map<int, int, Weak>;
    using WS = sgcl::immutable::set<int, Weak>;

    template<class Map>
    std::map<int, int> model(const Map& m) {
        std::map<int, int> out;
        for (auto& [k, v] : m) {
            EXPECT_TRUE(out.emplace(k, v).second) << "a key twice";
        }
        EXPECT_EQ(out.size(), m.size());
        return out;
    }

    template<class Set>
    std::set<int> model_set(const Set& s) {
        std::set<int> out;
        for (int k : s) {
            EXPECT_TRUE(out.insert(k).second) << "a key twice";
        }
        EXPECT_EQ(out.size(), s.size());
        return out;
    }

    template<class Map>
    Map random_map(std::mt19937& rng, int n, int range) {
        Map m;
        for (int i = 0; i < n; ++i) {
            m = m.set(int(rng() % unsigned(range)), int(rng() % 1000));
        }
        return m;
    }

    // The objects a call leaves live, after the collections
    template<class F>
    SGCL_NOINLINE size_t objects_made(F&& f) {
        settle_heap();
        auto before = collector::get_live_object_count();
        f();
        settle_heap();
        auto after = collector::get_live_object_count();
        return after > before ? after - before : 0;
    }
}

TEST(ImAlgebra_Tests, EmptySides) {
    M a = {{1, 10}, {2, 20}};
    M e;
    EXPECT_EQ(a.merge(e), a);
    EXPECT_EQ(e.merge(a), a);
    EXPECT_TRUE(e.merge(e).empty());
    EXPECT_TRUE(a.intersect(e).empty());
    EXPECT_TRUE(e.intersect(a).empty());
    EXPECT_EQ(a.subtract(e), a);
    EXPECT_TRUE(e.subtract(a).empty());
    EXPECT_EQ(a.merge_with(e, [](int x, int y) { return x + y; }), a);
    S s = {1, 2};
    EXPECT_EQ(s.merge(S()), s);
    EXPECT_TRUE(S().intersect(s).empty());
    EXPECT_EQ(s.subtract(S()), s);
}

TEST(ImAlgebra_Tests, ASideAndItself) {
    std::mt19937 rng(1);
    M a = random_map<M>(rng, 3000, 100000);
    EXPECT_EQ(a.merge(a), a);
    EXPECT_EQ(a.intersect(a), a);
    EXPECT_TRUE(a.subtract(a).empty());
    // merge_with calls f for every key, a shared subtrie too
    size_t calls = 0;
    auto doubled = a.merge_with(a, [&](int x, int y) { ++calls; return x + y; });
    EXPECT_EQ(calls, a.size());
    for (auto& [k, v] : a) {
        EXPECT_EQ(doubled.at(k), 2 * v);
    }
}

TEST(ImAlgebra_Tests, AgainstStd) {
    std::mt19937 rng(20261006);
    for (int round = 0; round < 40; ++round) {
        int range = round % 2 ? 300 : 30000;
        M a = random_map<M>(rng, int(rng() % 600), range);
        M b = round % 3 ? random_map<M>(rng, int(rng() % 600), range) : a.set(1, 1).erase(int(rng() % unsigned(range)));
        auto ma = model(a), mb = model(b);
        auto want_merge = ma;
        want_merge.insert(mb.begin(), mb.end());
        EXPECT_EQ(model(a.merge(b)), want_merge);
        std::map<int, int> sum = mb;
        for (auto& [k, v] : ma) {
            auto it = mb.find(k);
            sum[k] = it == mb.end() ? v : v - it->second;
        }
        EXPECT_EQ(model(a.merge_with(b, [](int mine, int theirs) { return mine - theirs; })), sum);
        std::map<int, int> both, only;
        for (auto& e : ma) {
            (mb.count(e.first) ? both : only).insert(e);
        }
        EXPECT_EQ(model(a.intersect(b)), both);
        EXPECT_EQ(model(a.subtract(b)), only);
        EXPECT_EQ(model(a), ma);   // the inputs unchanged
        EXPECT_EQ(model(b), mb);
    }
}

TEST(ImAlgebra_Tests, CollidingHashes) {
    std::mt19937 rng(7);
    for (int round = 0; round < 30; ++round) {
        WM a = random_map<WM>(rng, int(rng() % 80), 200);
        WM b = random_map<WM>(rng, int(rng() % 80), 200);
        auto ma = model(a), mb = model(b);
        auto want = ma;
        want.insert(mb.begin(), mb.end());
        EXPECT_EQ(model(a.merge(b)), want);
        std::map<int, int> both, only;
        for (auto& e : ma) {
            (mb.count(e.first) ? both : only).insert(e);
        }
        EXPECT_EQ(model(a.intersect(b)), both);
        EXPECT_EQ(model(a.subtract(b)), only);
        WS s, t;
        for (auto& e : ma) {
            s = s.insert(e.first);
        }
        for (auto& e : mb) {
            t = t.insert(e.first);
        }
        auto ms = model_set(s), mt = model_set(t);
        std::set<int> u = ms, i, d;
        u.insert(mt.begin(), mt.end());
        std::set_intersection(ms.begin(), ms.end(), mt.begin(), mt.end(), std::inserter(i, i.end()));
        std::set_difference(ms.begin(), ms.end(), mt.begin(), mt.end(), std::inserter(d, d.end()));
        EXPECT_EQ(model_set(s.merge(t)), u);
        EXPECT_EQ(model_set(s.intersect(t)), i);
        EXPECT_EQ(model_set(s.subtract(t)), d);
    }
}

TEST(ImAlgebra_Tests, SharedSubtriesAreNotCopied) {
    // b is a with one change: the merge copies the path of that change
    off_frame([] {
        std::mt19937 rng(3);
        M a = random_map<M>(rng, 20000, 1 << 30);
        M b = a.set(-5, 5);
        M c;
        EXPECT_LE(objects_made([&] { c = a.merge(b); }), 12u);
        EXPECT_EQ(c.size(), a.size() + 1);
        EXPECT_EQ(c.at(-5), 5);
        M d;
        EXPECT_LE(objects_made([&] { d = b.subtract(M().set(-5, 0)); }), 12u);
        EXPECT_EQ(d, a);
        M i;
        EXPECT_EQ(objects_made([&] { i = a.intersect(b); }), 0u);   // all of a: a itself
        EXPECT_EQ(i, a);
    });
}

TEST(ImAlgebra_Tests, TrackedValuesSurvive) {
    sgcl::immutable::map<int, sgcl::string> a, b;
    off_frame([&] {
        for (int i = 0; i < 500; ++i) {
            a = a.set(i, sgcl::string(std::to_string(i)));
            b = b.set(i + 250, sgcl::string("b" + std::to_string(i)));
        }
        a = a.merge(b).subtract(b.filter([](const auto& e) { return e.first >= 700; }));
    });
    settle_heap();
    EXPECT_EQ(a.size(), 700u);
    EXPECT_EQ(a.at(10), "10");
    EXPECT_EQ(a.at(600), "b350");
    EXPECT_FALSE(a.contains(700));
}

TEST(ImAlgebra_Tests, AThrowingCopyMakesNothing) {
    using throwing::Val;
    struct ValHash {
        size_t operator()(const Val& v) const noexcept { return size_t(v.v % 13); }
    };
    struct ValEq {
        bool operator()(const Val& a, const Val& b) const noexcept { return a.v == b.v; }
    };
    using VM = sgcl::immutable::set<Val, ValHash, ValEq>;
    VM a, b;
    for (int i = 0; i < 60; ++i) {
        a = a.insert(Val(i));
        b = b.insert(Val(i * 2));
    }
    throwing::Disarm disarm;
    int threw = 0;
    for (int k = 1; k < 400; ++k) {
        throwing::countdown.copy = k;
        try {
            auto x = a.merge(b).intersect(b).subtract(a.filter([](const Val& v) { return v.v % 3 == 0; }));
            (void)x;
        } catch (const throwing::Error&) {
            ++threw;
        }
        throwing::countdown = {};
        ASSERT_EQ(a.size(), 60u);
        ASSERT_EQ(b.size(), 60u);
    }
    EXPECT_GT(threw, 0);
}

TEST(ImDerived_Tests, FilterAndUpdateIfOfAMap) {
    std::mt19937 rng(11);
    for (int round = 0; round < 20; ++round) {
        M m = random_map<M>(rng, int(rng() % 2000), round % 2 ? 100 : 1 << 20);
        auto mm = model(m);
        int d = int(rng() % 5) + 2;
        auto f = m.filter([d](const auto& e) { return e.first % d != 0; });
        std::erase_if(mm, [d](const auto& e) { return e.first % d == 0; });
        EXPECT_EQ(model(f), mm);
        auto u = f.update_if([d](const auto& e) { return e.second % d == 0; }, [](int v) { return -v; });
        for (auto& [k, v] : mm) {
            if (v % d == 0) {
                v = -v;
            }
        }
        EXPECT_EQ(model(u), mm);
    }
    M m = {{1, 1}, {2, 2}};
    EXPECT_EQ(m.filter([](const auto&) { return true; }), m);
    EXPECT_TRUE(m.filter([](const auto&) { return false; }).empty());
    EXPECT_EQ(m.update_if([](const auto&) { return false; }, [](int v) { return v; }), m);
    EXPECT_TRUE(M().filter([](const auto&) { return true; }).empty());
    // pred once per element
    size_t calls = 0;
    (void)m.filter([&](const auto&) { ++calls; return true; });
    EXPECT_EQ(calls, 2u);
    // the colliding hash: chains filtered
    WM w;
    for (int i = 0; i < 100; ++i) {
        w = w.set(i, i);
    }
    auto odd = w.filter([](const auto& e) { return e.first % 2; });
    EXPECT_EQ(odd.size(), 50u);
    for (int i = 0; i < 100; ++i) {
        EXPECT_EQ(odd.contains(i), i % 2 == 1);
    }
    auto bumped = w.update_if([](const auto& e) { return e.first % 3 == 0; }, [](int v) { return v + 1000; });
    for (int i = 0; i < 100; ++i) {
        EXPECT_EQ(bumped.at(i), i % 3 == 0 ? i + 1000 : i);
    }
}

TEST(ImDerived_Tests, FilterOfASet) {
    S s;
    for (int i = 0; i < 5000; ++i) {
        s = s.insert(i);
    }
    auto t = s.filter([](int k) { return k % 10 == 3; });
    EXPECT_EQ(t.size(), 500u);
    EXPECT_TRUE(t.contains(13) && !t.contains(14));
    EXPECT_EQ(s.filter([](int) { return true; }), s);
    // what is left of one subtrie folds into its parent: an erase of the
    // rest leaves the canonical trie, equal to one built anew
    auto one = s.filter([](int k) { return k == 4242; });
    EXPECT_EQ(one, S({4242}));
    EXPECT_EQ(one.erase(4242), S());
}

TEST(ImDerived_Tests, FilterAndUpdateIfOfAVector) {
    for (int n : {0, 1, 31, 32, 33, 100, 1056, 40000}) {
        sgcl::immutable::vector<int> v;
        std::vector<int> m;
        for (int i = 0; i < n; ++i) {
            v = v.push_back(i);
            m.push_back(i);
        }
        for (int d : {2, 3, 7, 1000000}) {
            auto f = v.filter([d](int x) { return x % d != 0; });
            std::vector<int> want;
            for (int x : m) {
                if (x % d != 0) {
                    want.push_back(x);
                }
            }
            ASSERT_EQ(f.size(), want.size());
            ASSERT_TRUE(std::equal(f.begin(), f.end(), want.begin()));
            for (size_t i = 0; i < want.size(); i += 97) {
                EXPECT_EQ(f[i], want[i]);
            }
            auto u = v.update_if([d](int x) { return x % d == 1; }, [](int x) { return -x; });
            ASSERT_EQ(u.size(), m.size());
            for (int i = 0; i < n; ++i) {
                ASSERT_EQ(u[size_t(i)], i % d == 1 ? -i : i);
            }
        }
        EXPECT_EQ(v.filter([](int) { return true; }), v);
        EXPECT_TRUE(v.filter([](int) { return false; }).empty());
        EXPECT_EQ(v.update_if([](int) { return false; }, [](int x) { return x; }), v);
        // the tail filtered empty: the tree's last leaf is the tail
        auto last_out = v.filter([n](int x) { return x < n - 5; });
        EXPECT_EQ(last_out.size(), size_t(std::max(0, n - 5)));
        if (n > 5) {
            EXPECT_EQ(last_out.back(), n - 6);
            EXPECT_EQ(last_out.push_back(7).back(), 7);
        }
    }
    // a relaxed vector filtered and updated
    auto r = sgcl::immutable::vector<int>({1, 2, 3}).concat(sgcl::immutable::vector<int>({4, 5, 6})).insert(1, 9);
    EXPECT_EQ(r.filter([](int x) { return x != 9; }), sgcl::immutable::vector<int>({1, 2, 3, 4, 5, 6}));
    EXPECT_EQ(r.update_if([](int x) { return x == 9; }, [](int) { return 0; }), sgcl::immutable::vector<int>({1, 0, 2, 3, 4, 5, 6}));
}

TEST(ImDerived_Tests, UpdateIfSharesTheUntouchedLeaves) {
    off_frame([] {
        sgcl::immutable::vector<int> v;
        for (int i = 0; i < 32 * 1024; ++i) {
            v = v.push_back(i);
        }
        sgcl::immutable::vector<int> u;
        EXPECT_LE(objects_made([&] { u = v.update_if([](int x) { return x == 5000; }, [](int) { return -1; }); }), 6u);
        EXPECT_EQ(u[5000], -1);
        EXPECT_EQ(u[4999], 4999);
        sgcl::immutable::vector<int> f;
        EXPECT_LE(objects_made([&] { f = v.filter([](int x) { return x != 5000; }); }), 40u);
        EXPECT_EQ(f.size(), v.size() - 1);
        EXPECT_EQ(f[5000], 5001);
    });
}

TEST(ImDerived_Tests, FilterAndUpdateIfOfAList) {
    sgcl::immutable::list<int> l;
    for (int i = 9; i >= 0; --i) {
        l = l.push_front(i);
    }
    auto f = l.filter([](int x) { return x % 3 != 0; });
    EXPECT_EQ(std::vector<int>(f.begin(), f.end()), (std::vector<int>{1, 2, 4, 5, 7, 8}));
    auto u = l.update_if([](int x) { return x < 2; }, [](int x) { return x + 100; });
    EXPECT_EQ(std::vector<int>(u.begin(), u.end()), (std::vector<int>{100, 101, 2, 3, 4, 5, 6, 7, 8, 9}));
    EXPECT_EQ(l.filter([](int) { return true; }), l);
    EXPECT_EQ(l.update_if([](int) { return false; }, [](int x) { return x; }), l);
    EXPECT_TRUE(l.filter([](int) { return false; }).empty());
    EXPECT_TRUE(sgcl::immutable::list<int>().filter([](int) { return true; }).empty());
    // the cells after the last one left out are shared
    off_frame([&] {
        sgcl::immutable::list<int> big;
        for (int i = 0; i < 10000; ++i) {
            big = big.push_front(i);
        }
        sgcl::immutable::list<int> g;
        EXPECT_LE(objects_made([&] { g = big.filter([](int x) { return x != 9990; }); }), 12u);
        EXPECT_EQ(g.size(), 9999u);
    });
}
