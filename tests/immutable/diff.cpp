//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// immutable::diff and immutable::merge3 at their boundaries (DESIGN 408):
// equal versions, an empty side, one change of each kind, a change in the
// middle of a large vector reported alone, random edits held to std
// models, the cost proportional to the change (the callbacks and the
// elements read), the three-way merge of maps, sets and vectors with and
// without conflicts.
#include <tests/types.h>

#include <algorithm>
#include <map>
#include <random>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace {
    using V = sgcl::immutable::vector<int>;
    using M = sgcl::immutable::map<int, int>;
    using S = sgcl::immutable::set<int>;

    struct Events {
        std::vector<std::pair<size_t, int>> added, removed;
        std::vector<std::tuple<size_t, int, int>> changed;
    };

    Events diff_of(const V& a, const V& b) {
        Events e;
        sgcl::immutable::diff(a, b,
            [&](size_t i, int x) { e.added.emplace_back(i, x); },
            [&](size_t i, int x) { e.removed.emplace_back(i, x); },
            [&](size_t i, int was, int now) { e.changed.emplace_back(i, was, now); });
        return e;
    }

    V counted(int n) {
        V v;
        for (int i = 0; i < n; ++i) {
            v = v.push_back(i);
        }
        return v;
    }

    // An element that counts its comparisons: the elements a diff reads
    struct Counted {
        int v;
        inline static size_t compared = 0;

        friend bool operator==(const Counted& a, const Counted& b) noexcept {
            ++compared;
            return a.v == b.v;
        }
    };
}

TEST(ImDiff_Tests, VectorEqualAndEmpty) {
    V v = counted(1000);
    EXPECT_TRUE(diff_of(v, v).added.empty());
    auto copy = v;
    auto e = diff_of(v, copy);
    EXPECT_TRUE(e.added.empty() && e.removed.empty() && e.changed.empty());
    auto all = diff_of(V(), v);
    EXPECT_EQ(all.added.size(), 1000u);
    EXPECT_EQ(all.added[999], std::make_pair(size_t(999), 999));
    auto none = diff_of(v, V());
    EXPECT_EQ(none.removed.size(), 1000u);
    EXPECT_TRUE(diff_of(V(), V()).added.empty());
    // equal elements in other nodes: nothing reported
    EXPECT_TRUE(diff_of(v, counted(1000)).changed.empty());
}

TEST(ImDiff_Tests, OneChangeOfEachKindInTheMiddle) {
    V v = counted(100000);
    auto ins = diff_of(v, v.insert(50000, -1));
    ASSERT_EQ(ins.added.size(), 1u);
    EXPECT_EQ(ins.added[0], std::make_pair(size_t(50000), -1));
    EXPECT_TRUE(ins.removed.empty() && ins.changed.empty());
    auto era = diff_of(v, v.erase(777));
    ASSERT_EQ(era.removed.size(), 1u);
    EXPECT_EQ(era.removed[0], std::make_pair(size_t(777), 777));
    EXPECT_TRUE(era.added.empty() && era.changed.empty());
    auto set = diff_of(v, v.set(12345, -5));
    ASSERT_EQ(set.changed.size(), 1u);
    EXPECT_EQ(set.changed[0], std::make_tuple(size_t(12345), 12345, -5));
    auto both = diff_of(v, v.insert(500, -1).set(10, 99));
    ASSERT_EQ(both.changed.size(), 1u);
    EXPECT_EQ(both.changed[0], std::make_tuple(size_t(10), 10, 99));
    ASSERT_EQ(both.added.size(), 1u);
    EXPECT_EQ(both.added[0], std::make_pair(size_t(500), -1));
    auto front = diff_of(v, v.push_front(-7));
    ASSERT_EQ(front.added.size(), 1u);
    EXPECT_EQ(front.added[0], std::make_pair(size_t(0), -7));
    auto back = diff_of(v, v.pop_back());
    ASSERT_EQ(back.removed.size(), 1u);
    EXPECT_EQ(back.removed[0].first, 99999u);
}

TEST(ImDiff_Tests, TheCostIsTheChange) {
    // a change in a vector of a million elements reads a few leaves of
    // elements, not the million
    sgcl::immutable::vector<Counted> v;
    for (int i = 0; i < 1000000; ++i) {
        v = v.push_back(Counted{i});
    }
    auto w = v.insert(400000, Counted{-1}).set(900000, Counted{-2});
    Counted::compared = 0;
    size_t events = 0;
    sgcl::immutable::diff(v, w,
        [&](size_t, const Counted&) { ++events; },
        [&](size_t, const Counted&) { ++events; },
        [&](size_t, const Counted&, const Counted&) { ++events; });
    EXPECT_EQ(events, 2u);
    EXPECT_LT(Counted::compared, 2000u);
    // a map: one key changed in a million
    M m;
    {
        auto b = m.thaw();
        for (int i = 0; i < 1000000; ++i) {
            b.set(i, i);
        }
        m = b.freeze();
    }
    size_t calls = 0;
    sgcl::immutable::diff(m, m.set(5, -5),
        [&](const auto&) { ++calls; },
        [&](const auto&) { ++calls; },
        [&](const auto& was, const auto& now) { ++calls; EXPECT_EQ(was.second, 5); EXPECT_EQ(now.second, -5); });
    EXPECT_EQ(calls, 1u);
}

TEST(ImDiff_Tests, VectorRandomEditsAgainstStd) {
    std::mt19937 rng(424242);
    for (int round = 0; round < 200; ++round) {
        V a = counted(int(rng() % 3000));
        std::vector<int> ma(a.begin(), a.end());
        V b = a;
        std::vector<int> mb = ma;
        for (int k = int(rng() % 8); k >= 0; --k) {
            int x = -int(rng() % 1000) - 1;
            switch (rng() % 4) {
            case 0: {
                size_t p = rng() % (mb.size() + 1);
                b = b.insert(p, x);
                mb.insert(mb.begin() + std::ptrdiff_t(p), x);
                break;
            }
            case 1:
                if (!mb.empty()) {
                    size_t p = rng() % mb.size();
                    b = b.erase(p);
                    mb.erase(mb.begin() + std::ptrdiff_t(p));
                }
                break;
            case 2:
                if (!mb.empty()) {
                    size_t p = rng() % mb.size();
                    b = b.set(p, x);
                    mb[p] = x;
                }
                break;
            default:
                b = b.push_back(x);
                mb.push_back(x);
                break;
            }
        }
        auto e = diff_of(a, b);
        EXPECT_EQ(ptrdiff_t(ma.size()) + ptrdiff_t(e.added.size()) - ptrdiff_t(e.removed.size()), ptrdiff_t(mb.size()));
        for (auto& [i, x] : e.added) {
            ASSERT_LT(i, mb.size());
            EXPECT_EQ(mb[i], x);
        }
        for (auto& [i, x] : e.removed) {
            ASSERT_LT(i, ma.size());
            EXPECT_EQ(ma[i], x);
        }
        for (auto& [i, was, now] : e.changed) {
            ASSERT_LT(i, mb.size());
            EXPECT_EQ(mb[i], now);
            EXPECT_NE(was, now);
        }
        // the edits made: at most what was reported for each
        EXPECT_LE(e.added.size() + e.removed.size() + e.changed.size(), 9u * 96u);
    }
}

TEST(ImDiff_Tests, MapAndSetAgainstStd) {
    std::mt19937 rng(99);
    for (int round = 0; round < 50; ++round) {
        M a;
        for (int i = int(rng() % 500); i > 0; --i) {
            a = a.set(int(rng() % 1000), int(rng() % 5));
        }
        M b = round % 2 ? a : M();
        for (int i = int(rng() % 50); i > 0; --i) {
            int k = int(rng() % 1000);
            b = rng() % 3 ? b.set(k, int(rng() % 5)) : b.erase(k);
        }
        std::map<int, int> ma(a.begin(), a.end()), mb(b.begin(), b.end());
        std::map<int, int> added, removed, changed;
        sgcl::immutable::diff(a, b,
            [&](const auto& e) { EXPECT_TRUE(added.emplace(e.first, e.second).second); },
            [&](const auto& e) { EXPECT_TRUE(removed.emplace(e.first, e.second).second); },
            [&](const auto& was, const auto& now) { EXPECT_EQ(ma.at(was.first), was.second); EXPECT_TRUE(changed.emplace(now.first, now.second).second); });
        std::map<int, int> want_added, want_removed, want_changed;
        for (auto& [k, v] : mb) {
            auto it = ma.find(k);
            if (it == ma.end()) {
                want_added[k] = v;
            } else if (it->second != v) {
                want_changed[k] = v;
            }
        }
        for (auto& [k, v] : ma) {
            if (!mb.count(k)) {
                want_removed[k] = v;
            }
        }
        EXPECT_EQ(added, want_added);
        EXPECT_EQ(removed, want_removed);
        EXPECT_EQ(changed, want_changed);
        S sa, sb;
        for (auto& e : ma) {
            sa = sa.insert(e.first);
        }
        for (auto& e : mb) {
            sb = sb.insert(e.first);
        }
        std::set<int> sadd, srem;
        sgcl::immutable::diff(sa, sb, [&](int k) { sadd.insert(k); }, [&](int k) { srem.insert(k); });
        std::set<int> want_sadd, want_srem;
        for (auto& [k, v] : want_added) {
            want_sadd.insert(k);
        }
        for (auto& [k, v] : want_removed) {
            want_srem.insert(k);
        }
        EXPECT_EQ(sadd, want_sadd);
        EXPECT_EQ(srem, want_srem);
    }
}

TEST(ImMerge3_Tests, Maps) {
    M base = {{1, 1}, {2, 2}, {3, 3}};
    auto ours = base.set(1, 10).erase(3);
    auto theirs = base.set(2, 20).set(4, 4).set(1, 100);
    int conflicts = 0;
    auto merged = sgcl::immutable::merge3(base, ours, theirs, [&](int key, const int* was, const int* mine, const int* their) {
        ++conflicts;
        EXPECT_EQ(key, 1);
        EXPECT_EQ(*was, 1);
        EXPECT_EQ(*mine, 10);
        EXPECT_EQ(*their, 100);
        return sgcl::optional<int>();   // absent
    });
    EXPECT_EQ(conflicts, 1);
    EXPECT_EQ(merged, M({{2, 20}, {4, 4}}));
    // one side unchanged: the other side
    EXPECT_EQ(sgcl::immutable::merge3(base, ours, base, [](int, const int*, const int*, const int*) { return sgcl::optional<int>(); }), ours);
    EXPECT_EQ(sgcl::immutable::merge3(base, base, theirs, [](int, const int*, const int*, const int*) { return sgcl::optional<int>(); }), theirs);
    // both made one change: no conflict
    auto same = base.set(2, 7);
    EXPECT_EQ(sgcl::immutable::merge3(base, same, same, [](int, const int*, const int*, const int*) -> sgcl::optional<int> { ADD_FAILURE(); return {}; }), same);
    // a removal against a change: a conflict with a null pointer
    auto removed = base.erase(2);
    auto changed = base.set(2, 9);
    auto r = sgcl::immutable::merge3(base, removed, changed, [](int, const int*, const int* mine, const int* their) {
        EXPECT_EQ(mine, nullptr);
        return sgcl::optional<int>(*their);
    });
    EXPECT_EQ(r.at(2), 9);
}

TEST(ImMerge3_Tests, Sets) {
    S base = {1, 2, 3};
    auto ours = base.insert(4).erase(1);
    auto theirs = base.insert(5).erase(2);
    EXPECT_EQ(sgcl::immutable::merge3(base, ours, theirs), S({3, 4, 5}));
    EXPECT_EQ(sgcl::immutable::merge3(base, base, theirs), theirs);
    EXPECT_EQ(sgcl::immutable::merge3(base, ours, base), ours);
}

TEST(ImMerge3_Tests, Vectors) {
    V base = counted(10);
    auto no = [](const V&, const V&, const V&) -> V { ADD_FAILURE() << "no conflict here"; return V(); };
    // apart: both taken
    auto ours = base.insert(0, -1);
    auto theirs = base.set(9, -9);
    auto m = sgcl::immutable::merge3(base, ours, theirs, no);
    EXPECT_EQ(m, V({-1, 0, 1, 2, 3, 4, 5, 6, 7, 8, -9}));
    // the same change on both sides
    EXPECT_EQ(sgcl::immutable::merge3(base, theirs, theirs, no), theirs);
    // one side unchanged
    EXPECT_EQ(sgcl::immutable::merge3(base, base, theirs, no), theirs);
    EXPECT_EQ(sgcl::immutable::merge3(base, ours, base, no), ours);
    // overlapping: the conflict gets the three parts
    auto a = base.set(5, 50);
    auto b = base.erase(4, 7);
    int asked = 0;
    auto c = sgcl::immutable::merge3(base, a, b, [&](const V& part, const V& mine, const V& their) {
        ++asked;
        EXPECT_EQ(part, V({4, 5, 6}));
        EXPECT_EQ(mine, V({4, 50, 6}));
        EXPECT_TRUE(their.empty());
        return V({-100});
    });
    EXPECT_EQ(asked, 1);
    EXPECT_EQ(c, V({0, 1, 2, 3, -100, 7, 8, 9}));
    // insertions at one place on both sides: a conflict
    auto x = base.insert(3, 100);
    auto y = base.insert(3, 200);
    auto z = sgcl::immutable::merge3(base, x, y, [](const V& part, const V& mine, const V& their) {
        EXPECT_TRUE(part.empty());
        return mine.concat(their);
    });
    EXPECT_EQ(z, V({0, 1, 2, 100, 200, 3, 4, 5, 6, 7, 8, 9}));
    // a large vector, a change each side far apart: the result shares the base
    V big = counted(200000);
    auto big_ours = big.set(10, -1);
    auto big_theirs = big.insert(150000, -2);
    auto merged = sgcl::immutable::merge3(big, big_ours, big_theirs, no);
    EXPECT_EQ(merged.size(), 200001u);
    EXPECT_EQ(merged[10], -1);
    EXPECT_EQ(merged[150000], -2);
    EXPECT_EQ(merged[150001], 150000);
}
