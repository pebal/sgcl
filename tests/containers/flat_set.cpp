//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// flat_set and flat_multiset: std::flat_set's interface over one sorted
// sgcl::vector, every public method at its boundaries (DESIGN 408), and a
// random sequence of operations against std::set and std::multiset.
#include <tests/types.h>
#include <tests/containers/boundary.h>

#include <sgcl/core/flat_set.h>

#include <algorithm>
#include <functional>
#include <random>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using S = sgcl::flat_set<int>;
    using MS = sgcl::flat_multiset<int>;

    static_assert(std::contiguous_iterator<S::iterator>);
    static_assert(std::is_same_v<S::iterator, S::const_iterator>);
    static_assert(std::ranges::contiguous_range<S>);
    static_assert(req::declares<S, family::contiguous<>> && req::equatable<S> && req::comparable<S>);
    static_assert(!req::declares<S, family::lookup<>>);
    static_assert(std::is_same_v<S::container_type, sgcl::vector<int>>);
    static_assert(std::is_same_v<std::iter_reference_t<S::iterator>, const int&>);
    static_assert(std::is_nothrow_default_constructible_v<S>);
    static_assert(noexcept(std::declval<S&>().find(1)));
    static_assert(noexcept(std::declval<S&>().erase(1)));

    template<class Set, class K>
    concept LooksUpWith = requires(Set& s, const K& k) {
        s.find(k);
        s.count(k);
        s.contains(k);
        s.equal_range(k);
        s.lower_bound(k);
        s.upper_bound(k);
    };

    static_assert(LooksUpWith<sgcl::flat_set<std::string, std::less<>>, std::string_view>);
    static_assert(!LooksUpWith<sgcl::flat_set<std::string>, std::string_view>);

    template<class Set>
    std::vector<typename Set::key_type> keys(const Set& s) {
        return std::vector<typename Set::key_type>(s.begin(), s.end());
    }

    using Keys = std::vector<int>;

    template<class Set>
    bool sorted(const Set& s) {
        for (auto it = s.begin(); it != s.end() && it + 1 != s.end(); ++it) {
            if (s.key_comp()(*(it + 1), *it)) {
                return false;
            }
        }
        return true;
    }

    // A key that is not trivially copyable: the permutation road of the sort
    struct Boxed {
        std::string text;

        Boxed(int v)
        : text(std::to_string(1000 + v)) {
        }

        bool operator<(const Boxed& o) const noexcept {
            return text < o.text;
        }

        bool operator==(const Boxed& o) const noexcept {
            return text == o.text;
        }
    };

    template<class T>
    size_t live_of() {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            if (*s.type == typeid(T) && !s.buffers) {
                n += s.live_objects;
            }
        }
        return n;
    }

    struct ByValue {
        bool operator()(const tracked_ptr<Baz>& a, const tracked_ptr<Baz>& b) const noexcept {
            return a->value < b->value;
        }
    };
}

TEST(FlatSet_Test, DefaultAndEmpty) {
    S s;
    EXPECT_EQ(collector::get_live_object_count(), 0u);
    EXPECT_TRUE(s.empty());
    EXPECT_EQ(s.size(), 0u);
    EXPECT_EQ(s.begin(), s.end());
    EXPECT_EQ(s.rbegin(), s.rend());
    EXPECT_EQ(s.find(1), s.end());
    EXPECT_EQ(s.count(1), 0u);
    EXPECT_FALSE(s.contains(1));
    EXPECT_EQ(s.lower_bound(1), s.end());
    EXPECT_EQ(s.upper_bound(1), s.end());
    EXPECT_EQ(s.erase(1), 0u);
    EXPECT_EQ(s.erase(s.begin(), s.end()), s.end());
    EXPECT_GT(s.max_size(), 0u);
    auto v = std::move(s).extract();
    EXPECT_TRUE(v.empty());
    EXPECT_EQ(erase_if(s, [](int) { return true; }), 0u);
    EXPECT_EQ(s, S());
}

TEST(FlatSet_Test, Construction) {
    S s(sgcl::vector<int>{5, 1, 3, 1, 2});
    EXPECT_EQ(keys(s), (Keys{1, 2, 3, 5}));
    sgcl::vector<int> in_order = {1, 2, 3};
    const int* data = in_order.data();
    S taken(std::move(in_order));
    EXPECT_EQ(&*taken.begin(), data);   // sorted already: the vector itself
    S tagged(sgcl::sorted_unique, sgcl::vector<int>{1, 4, 9});
    EXPECT_EQ(tagged.size(), 3u);
    std::vector<int> src = {3, 2, 3, 1};
    S range(src.begin(), src.end());
    EXPECT_EQ(keys(range), (Keys{1, 2, 3}));
    S tagged_range(sgcl::sorted_unique, src.begin() + 1, src.begin() + 3);
    EXPECT_EQ(keys(tagged_range), (Keys{2, 3}));
    S list = {3, 3, 1};
    EXPECT_EQ(keys(list), (Keys{1, 3}));
    S tagged_list(sgcl::sorted_unique, {1, 2});
    EXPECT_EQ(tagged_list.size(), 2u);
    list = {7, 6, 7};
    EXPECT_EQ(keys(list), (Keys{6, 7}));
    sgcl::flat_set<int, std::greater<int>> g({1, 3, 2}, std::greater<int>());
    EXPECT_EQ(keys(g), (Keys{3, 2, 1}));
    EXPECT_TRUE(g.value_comp()(3, 1));
    sgcl::flat_set deduced = {2.5, 1.5};
    static_assert(std::is_same_v<decltype(deduced), sgcl::flat_set<double>>);
    sgcl::flat_set from_vector(sgcl::vector<std::string>{"b", "a"});
    static_assert(std::is_same_v<decltype(from_vector), sgcl::flat_set<std::string>>);
    // keys that are not trivially copyable: the stable road, first of equal kept
    std::vector<Boxed> boxed = {Boxed(3), Boxed(1), Boxed(3), Boxed(2)};
    sgcl::flat_set<Boxed> bs(boxed.begin(), boxed.end());
    EXPECT_EQ(bs.size(), 3u);
    EXPECT_EQ(bs.begin()->text, "1001");
    S copy(s), moved(std::move(copy));
    EXPECT_TRUE(copy.empty());
    EXPECT_EQ(moved, s);
    copy = moved;
    EXPECT_EQ(copy, s);
    copy.swap(tagged);
    EXPECT_EQ(keys(copy), (Keys{1, 4, 9}));
    swap(copy, tagged);
    EXPECT_EQ(copy, s);
}

TEST(FlatSet_Test, InsertForms) {
    S s;
    EXPECT_TRUE(s.insert(5).second);
    EXPECT_FALSE(s.insert(5).second);
    int three = 3;
    EXPECT_EQ(*s.insert(three).first, 3);
    EXPECT_TRUE(s.emplace(4).second);
    EXPECT_EQ(*s.emplace(short(1)).first, 1);
    // hints: right, at the ends, wrong, at an equal key
    EXPECT_EQ(*s.insert(s.find(4), 2), 2);   // wrong: 2 does not go before 4, searched
    EXPECT_EQ(*s.insert(s.end(), 10), 10);
    EXPECT_EQ(*s.insert(s.begin(), 0), 0);
    EXPECT_EQ(*s.emplace_hint(s.begin(), 7), 7);
    EXPECT_EQ(s.insert(s.find(4), 4), s.find(4));
    EXPECT_EQ(*s.insert(s.find(5), three + 1), 4);
    EXPECT_EQ(keys(s), (Keys{0, 1, 2, 3, 4, 5, 7, 10}));
    // ranges: merged, the old kept, the first of the new
    std::vector<int> src = {9, 6, 6, 3, -1};
    s.insert(src.begin(), src.end());
    EXPECT_EQ(keys(s), (Keys{-1, 0, 1, 2, 3, 4, 5, 6, 7, 9, 10}));
    s.insert({11, 12});
    s.insert(sgcl::sorted_unique, {8, 13});
    s.insert(sgcl::sorted_unique, src.begin(), src.begin());
    EXPECT_EQ(s.size(), 15u);
    // the set's own keys back into it
    std::vector<int> own(s.begin(), s.end());
    s.insert(own.begin(), own.end());
    EXPECT_EQ(s.size(), 15u);
    EXPECT_FALSE(s.insert(*s.begin()).second);
    EXPECT_TRUE(sorted(s));
    // transparent insertion: the Key made only when absent
    sgcl::flat_set<std::string, std::less<>> t;
    EXPECT_TRUE(t.insert(std::string_view("b")).second);
    EXPECT_FALSE(t.insert(std::string_view("b")).second);
    EXPECT_EQ(*t.insert(t.end(), std::string_view("c")), "c");
    EXPECT_EQ(t.size(), 2u);
}

TEST(FlatSet_Test, EraseAndLookups) {
    S s = {10, 20, 30, 40};
    EXPECT_EQ(*s.erase(s.begin()), 20);
    EXPECT_EQ(s.erase(s.end() - 1), s.end());
    EXPECT_EQ(s.erase(20), 1u);
    EXPECT_EQ(s.erase(20), 0u);
    EXPECT_EQ(keys(s), (Keys{30}));
    s = {1, 2, 3, 4, 5};
    EXPECT_EQ(*s.erase(s.begin() + 1, s.begin() + 3), 4);
    EXPECT_EQ(*s.lower_bound(2), 4);
    EXPECT_EQ(*s.upper_bound(4), 5);
    EXPECT_EQ(s.equal_range(4).second - s.equal_range(4).first, 1);
    EXPECT_EQ(s.count(5), 1u);
    EXPECT_EQ(s.min(), 1);
    EXPECT_EQ(s.max(), 5);
    sgcl::flat_set<boundary::Poisoned> p = {1, 2, 3};
    EXPECT_EQ(p.erase(*p.begin()), 1u);   // the set's own key, read before it dies
    EXPECT_EQ(p.erase(p.max()), 1u);
    EXPECT_EQ(p.size(), 1u);
    sgcl::flat_set<std::string, std::less<>> t = {"a", "b"};
    std::string_view b = "b";
    EXPECT_TRUE(t.contains(b));
    EXPECT_EQ(*t.find(b), "b");
    EXPECT_EQ(t.count(b), 1u);
    EXPECT_EQ(*t.lower_bound(std::string_view("aa")), "b");
    EXPECT_EQ(t.upper_bound(b), t.end());
    EXPECT_EQ(t.equal_range(b).first, t.find(b));
    EXPECT_EQ(t.erase(b), 1u);
    for (int n = 0; n < 70; ++n) {
        S x;
        for (int i = 0; i < n; ++i) {
            x.insert(2 * i);
        }
        for (int k = -1; k <= 2 * n; ++k) {
            EXPECT_EQ(x.lower_bound(k) - x.begin(), std::max(0, std::min(n, (k + 1) / 2)));
            EXPECT_EQ(x.upper_bound(k) - x.begin(), k < 0 ? 0 : std::min(n, k / 2 + 1));
        }
    }
}

TEST(FlatSet_Test, ExtractReplaceEraseIf) {
    S s = {3, 1, 2};
    auto v = std::move(s).extract();
    EXPECT_EQ(v, (sgcl::vector<int>{1, 2, 3}));
    EXPECT_TRUE(s.empty());
    v.push_back(4);
    s.replace(std::move(v));
    EXPECT_EQ(keys(s), (Keys{1, 2, 3, 4}));
    EXPECT_EQ(erase_if(s, [](int k) { return k % 2 == 0; }), 2u);
    EXPECT_EQ(keys(s), (Keys{1, 3}));
    for (int i = 0; i < 10; ++i) {
        s.insert(i);
    }
    int calls = 0;
    EXPECT_THROW(erase_if(s, [&](int k) {
        if (++calls == 4) {
            throw std::runtime_error("pred");
        }
        return k < 2;
    }), std::runtime_error);
    EXPECT_EQ(keys(s), (Keys{2, 3, 4, 5, 6, 7, 8, 9}));
    MS ms = {1, 1, 2};
    EXPECT_EQ(std::erase_if(ms, [](int k) { return k == 1; }), 2u);
    EXPECT_EQ(ms.size(), 1u);
}

TEST(FlatSet_Test, MixinsAndComparison) {
    S s = {1, 2, 3};
    EXPECT_TRUE(s.exists([](int k) { return k == 2; }));
    EXPECT_EQ(s.count_of([](int k) { return k > 1; }), 2u);
    EXPECT_EQ(*s.find_if([](int k) { return k > 1; }), 2);
    EXPECT_EQ(s.index_of(3), 2u);
    S t = {1, 2, 4};
    EXPECT_TRUE(s < t);
    EXPECT_NE(s, t);
    EXPECT_EQ(s <=> t, std::strong_ordering::less);
    EXPECT_EQ(std::ranges::find(s, 3) - s.begin(), 2);
}

TEST(FlatSet_Test, TrackedKeys) {
    sgcl::flat_set<tracked_ptr<Baz>, ByValue> s;
    off_frame([&] {
        for (int i = 0; i < 50; ++i) {
            s.insert(make_tracked<Baz>(50 - i));
        }
        s.erase(s.begin() + 20, s.end());
    });
    collector::clear_stack();
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_EQ(live_of<Baz>(), 20u);
    EXPECT_EQ((*s.begin())->value, 1);
    EXPECT_EQ(s.max()->value, 20);
}

TEST(FlatMultiset_Test, EqualKeys) {
    MS m = {2, 1, 2, 1};
    EXPECT_EQ(keys(m), (Keys{1, 1, 2, 2}));
    EXPECT_EQ(m.insert(1) - m.begin(), 2);
    EXPECT_EQ(m.emplace(2) - m.begin(), 5);
    EXPECT_EQ(m.count(1), 3u);
    EXPECT_EQ(m.count(3), 0u);
    EXPECT_EQ(*m.insert(m.begin() + 1, 1), 1);
    EXPECT_EQ(m.insert(m.begin(), 2) - m.begin(), 4);   // after the hint's side: at the first 2
    EXPECT_EQ(m.insert(m.end(), 1) - m.begin(), 4);     // before the hint's side: after the last 1
    EXPECT_EQ(*m.emplace_hint(m.end(), 3), 3);
    EXPECT_TRUE(sorted(m));
    EXPECT_EQ(m.erase(1), 5u);
    std::vector<int> src = {2, 0, 2};
    m.insert(src.begin(), src.end());
    EXPECT_EQ(keys(m), (Keys{0, 2, 2, 2, 2, 2, 2, 3}));
    m.insert(sgcl::sorted_equivalent, {4, 4});
    EXPECT_EQ(m.count(4), 2u);
    MS tagged(sgcl::sorted_equivalent, sgcl::vector<int>{1, 1});
    EXPECT_EQ(tagged.size(), 2u);
    auto [lo, hi] = m.equal_range(2);
    EXPECT_EQ(hi - lo, 6);
}

TEST(FlatSet_Test, RandomOperationsAgainstStd) {
    std::mt19937 rng(61002026);
    for (int round = 0; round < 20; ++round) {
        S s;
        MS ms;
        std::set<int> model;
        std::multiset<int> mmodel;
        for (int step = 0; step < 600; ++step) {
            int k = int(rng() % 150);
            switch (rng() % 6) {
            case 0:
            case 1:
                EXPECT_EQ(s.insert(k).second, model.insert(k).second);
                ms.insert(k);
                mmodel.insert(k);
                break;
            case 2:
                EXPECT_EQ(s.erase(k), model.erase(k));
                EXPECT_EQ(ms.erase(k), mmodel.erase(k));
                break;
            case 3: {
                std::vector<int> src;
                for (int i = 0; i < int(rng() % 20); ++i) {
                    src.push_back(int(rng() % 150));
                }
                s.insert(src.begin(), src.end());
                ms.insert(src.begin(), src.end());
                model.insert(src.begin(), src.end());
                mmodel.insert(src.begin(), src.end());
                break;
            }
            case 4:
                s.insert(s.begin() + std::ptrdiff_t(s.empty() ? 0 : rng() % (s.size() + 1)), k);
                model.insert(k);
                ms.insert(ms.begin() + std::ptrdiff_t(ms.empty() ? 0 : rng() % (ms.size() + 1)), k);
                mmodel.insert(k);
                break;
            default:
                EXPECT_EQ(s.count(k), model.count(k));
                EXPECT_EQ(ms.count(k), mmodel.count(k));
                break;
            }
        }
        EXPECT_EQ(keys(s), Keys(model.begin(), model.end()));
        EXPECT_EQ(keys(ms), Keys(mmodel.begin(), mmodel.end()));
    }
}
