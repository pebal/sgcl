//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// flat_map and flat_multimap: std::flat_map's interface over two sorted
// sgcl::vectors. Every public method at its boundaries (DESIGN 408): an
// empty and a moved-from map, the first and the last position, a hint
// that is right and one that is wrong, equal keys, a key of the map's
// own passed back to it, a transparent key, a comparator of another
// order; tracked elements kept alive and released; a random sequence of
// operations against std::map and std::multimap.
#include <tests/types.h>
#include <tests/containers/boundary.h>

#include <sgcl/core/flat_map.h>

#include <algorithm>
#include <functional>
#include <map>
#include <random>
#include <sstream>
#include <iterator>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using M = sgcl::flat_map<int, int>;
    using MM = sgcl::flat_multimap<int, int>;

    static_assert(std::random_access_iterator<M::iterator>);
    static_assert(std::random_access_iterator<M::const_iterator>);
    static_assert(std::random_access_iterator<MM::iterator>);
    static_assert(std::ranges::random_access_range<M>);
    static_assert(std::ranges::random_access_range<const M>);
    static_assert(std::ranges::sized_range<M>);
    static_assert(std::convertible_to<M::iterator, M::const_iterator>);
    static_assert(!std::convertible_to<M::const_iterator, M::iterator>);
    static_assert(std::is_same_v<std::iter_value_t<M::iterator>, std::pair<int, int>>);
    static_assert(std::is_same_v<M::key_container_type, sgcl::vector<int>>);
    static_assert(std::is_same_v<M::mapped_container_type, sgcl::vector<int>>);
    static_assert(req::declares<M, family::random_access<>> && req::declares<M, family::lookup<>> && req::equatable<M> && req::comparable<M>);
    static_assert(!req::declares<M, family::contiguous<>>);
    static_assert(std::is_nothrow_default_constructible_v<M>);
    static_assert(std::is_nothrow_move_constructible_v<M>);
    static_assert(noexcept(std::declval<M&>().find(1)));
    static_assert(noexcept(std::declval<M&>().erase(1)));
    static_assert(noexcept(std::declval<M&>().clear()));
    static_assert(noexcept(std::declval<M&>().swap(std::declval<M&>())));
    // two raw pointers, stored anywhere
    static_assert(sizeof(M::iterator) == 2 * sizeof(void*));
    // the reference is a pair of references, with structured bindings
    static_assert(std::is_same_v<std::tuple_element_t<1, M::reference>, int&>);
    static_assert(std::is_same_v<std::tuple_element_t<1, M::const_reference>, const int&>);
    static_assert(std::is_convertible_v<M::reference, std::pair<int, int>>);

    template<class Map, class K>
    concept LooksUpWith = requires(Map& m, const K& k) {
        m.find(k);
        m.count(k);
        m.contains(k);
        m.equal_range(k);
        m.lower_bound(k);
        m.upper_bound(k);
    };

    static_assert(LooksUpWith<sgcl::flat_map<std::string, int, std::less<>>, std::string_view>);
    static_assert(!LooksUpWith<sgcl::flat_map<std::string, int>, std::string_view>);
    static_assert(LooksUpWith<sgcl::flat_multimap<std::string, int, std::less<>>, std::string_view>);

    template<class Map>
    std::vector<std::pair<typename Map::key_type, typename Map::mapped_type>> items(const Map& m) {
        std::vector<std::pair<typename Map::key_type, typename Map::mapped_type>> out;
        for (auto [k, v] : m) {
            out.emplace_back(k, v);
        }
        return out;
    }

    using Items = std::vector<std::pair<int, int>>;

    template<class Map>
    bool sorted(const Map& m) {
        auto& k = m.keys();
        for (size_t i = 1; i < k.size(); ++i) {
            if (m.key_comp()(k[i], k[i - 1])) {
                return false;
            }
        }
        return k.size() == m.values().size();
    }

    // A key made from an int, counting the conversions
    struct FromInt {
        int value;
        inline static size_t conversions = 0;

        FromInt(int v)
        : value(v) {
            ++conversions;
        }

        bool operator<(const FromInt& other) const noexcept {
            return value < other.value;
        }
    };

    struct Pinned {
        int value;

        explicit Pinned(int v)
        : value(v) {
        }

        Pinned(Pinned&& o) noexcept
        : value(o.value) {
            ++moves;
        }

        Pinned& operator=(Pinned&& o) noexcept {
            value = o.value;
            ++moves;
            return *this;
        }

        inline static int moves = 0;
    };

    struct Owner {
        sgcl::flat_map<int, tracked_ptr<Baz>> values;
    };

    // The live objects of exactly T after a full cycle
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
}

TEST(FlatMap_Test, DefaultAndEmpty) {
    M m;
    EXPECT_EQ(collector::get_live_object_count(), 0u);
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(m.size(), 0u);
    EXPECT_EQ(m.begin(), m.end());
    EXPECT_EQ(m.cbegin(), m.cend());
    EXPECT_EQ(m.rbegin(), m.rend());
    EXPECT_EQ(m.crbegin(), m.crend());
    EXPECT_EQ(m.find(1), m.end());
    EXPECT_EQ(m.count(1), 0u);
    EXPECT_FALSE(m.contains(1));
    EXPECT_EQ(m.lower_bound(1), m.end());
    EXPECT_EQ(m.upper_bound(1), m.end());
    EXPECT_EQ(m.equal_range(1).first, m.end());
    EXPECT_EQ(m.erase(1), 0u);
    EXPECT_EQ(m.erase(m.begin(), m.end()), m.end());
    EXPECT_FALSE(m.take(1));
    EXPECT_FALSE(m.get(1));
    EXPECT_EQ(m.try_get(1), nullptr);
    EXPECT_EQ(m.value_or(1, 7), 7);
    EXPECT_THROW(m.at(1), std::out_of_range);
    EXPECT_THROW(std::as_const(m).at(1), std::out_of_range);
    EXPECT_GT(m.max_size(), 0u);
    m.clear();
    auto c = std::move(m).extract();
    EXPECT_TRUE(c.keys.empty() && c.values.empty());
    EXPECT_EQ(erase_if(m, [](const auto&) { return true; }), 0u);
    EXPECT_EQ(m, M());
    EXPECT_FALSE(m < M());
}

TEST(FlatMap_Test, ConstructFromContainers) {
    sgcl::vector<int> keys = {3, 1, 2, 1, 5};
    sgcl::vector<int> values = {30, 10, 20, 11, 50};
    M m(std::move(keys), std::move(values));
    EXPECT_EQ(items(m), (Items{{1, 10}, {2, 20}, {3, 30}, {5, 50}}));   // the first of equal keys kept
    EXPECT_TRUE(sorted(m));
    // already sorted: taken as they are, no new buffer
    sgcl::vector<int> k2 = {1, 2, 3};
    sgcl::vector<int> v2 = {10, 20, 30};
    const int* data = k2.data();
    M sorted_in(std::move(k2), std::move(v2));
    EXPECT_EQ(sorted_in.keys().data(), data);
    // the sizes differ: invalid_argument, once per call
    EXPECT_THROW(M(sgcl::vector<int>{1, 2}, sgcl::vector<int>{1}), std::invalid_argument);
    EXPECT_THROW(M(sgcl::sorted_unique, sgcl::vector<int>{1, 2}, sgcl::vector<int>{1}), std::invalid_argument);
    // the tag: taken as given
    M tagged(sgcl::sorted_unique, sgcl::vector<int>{1, 4, 9}, sgcl::vector<int>{1, 2, 3});
    EXPECT_EQ(items(tagged), (Items{{1, 1}, {4, 2}, {9, 3}}));
    // a comparator of the other order
    sgcl::flat_map<int, int, std::greater<int>> g(sgcl::vector<int>{1, 3, 2}, sgcl::vector<int>{1, 3, 2}, std::greater<int>());
    EXPECT_EQ(g.keys(), (sgcl::vector<int>{3, 2, 1}));
    EXPECT_TRUE(g.key_comp()(2, 1));
    // deduction from the containers
    sgcl::flat_map deduced(sgcl::vector<std::string>{"b", "a"}, sgcl::vector<int>{2, 1});
    static_assert(std::is_same_v<decltype(deduced), sgcl::flat_map<std::string, int>>);
    EXPECT_EQ(deduced.begin()->first, "a");
}

TEST(FlatMap_Test, ConstructFromRanges) {
    std::vector<std::pair<int, int>> src = {{3, 30}, {1, 10}, {2, 20}, {1, 11}};
    M m(src.begin(), src.end());
    EXPECT_EQ(items(m), (Items{{1, 10}, {2, 20}, {3, 30}}));
    M empty_range(src.begin(), src.begin());
    EXPECT_TRUE(empty_range.empty());
    // an input range, single pass
    std::istringstream in("5 4 3");
    std::vector<int> ints{std::istream_iterator<int>(in), std::istream_iterator<int>()};
    std::vector<std::pair<int, int>> pairs;
    for (int i : ints) {
        pairs.emplace_back(i, i);
    }
    struct In {
        using iterator_category = std::input_iterator_tag;
        using value_type = std::pair<int, int>;
        using difference_type = ptrdiff_t;
        using pointer = const value_type*;
        using reference = const value_type&;
        const value_type* p;
        reference operator*() const { return *p; }
        In& operator++() { ++p; return *this; }
        void operator++(int) { ++p; }
        bool operator==(const In& o) const { return p == o.p; }
    };
    M from_input(In{pairs.data()}, In{pairs.data() + pairs.size()});
    EXPECT_EQ(items(from_input), (Items{{3, 3}, {4, 4}, {5, 5}}));
    // a range of another type, converted once per element
    std::vector<std::pair<std::string_view, int>> views = {{"b", 2}, {"a", 1}, {"a", 3}};
    sgcl::flat_map<std::string, int> strings(views.begin(), views.end());
    EXPECT_EQ(strings.size(), 2u);
    EXPECT_EQ(strings.at("a"), 1);
    std::vector<std::pair<int, int>> fi = {{3, 1}, {1, 2}, {2, 3}};
    FromInt::conversions = 0;
    sgcl::flat_map<FromInt, int> from_ints(fi.begin(), fi.end());
    EXPECT_EQ(FromInt::conversions, fi.size());
    EXPECT_EQ(from_ints.begin()->first.value, 1);
    // the tagged range: as given
    M tagged(sgcl::sorted_unique, src.begin(), src.begin() + 1);
    EXPECT_EQ(items(tagged), (Items{{3, 30}}));
    // initializer lists
    M list = {{2, 2}, {1, 1}, {2, 3}};
    EXPECT_EQ(items(list), (Items{{1, 1}, {2, 2}}));
    M tagged_list(sgcl::sorted_unique, {{1, 1}, {2, 2}});
    EXPECT_EQ(tagged_list.size(), 2u);
    sgcl::flat_map deduced = {std::pair{1, 2.5}, std::pair{0, 1.5}};
    static_assert(std::is_same_v<decltype(deduced), sgcl::flat_map<int, double>>);
    list = {{9, 9}, {8, 8}};
    EXPECT_EQ(items(list), (Items{{8, 8}, {9, 9}}));
}

TEST(FlatMap_Test, CopyMoveSwap) {
    M a = {{1, 1}, {2, 2}};
    M b(a);
    EXPECT_EQ(a, b);
    b[3] = 3;
    EXPECT_EQ(a.size(), 2u);
    M c(std::move(b));
    EXPECT_EQ(c.size(), 3u);
    EXPECT_TRUE(b.empty());   // moved from: empty and usable
    b[7] = 7;
    EXPECT_EQ(items(b), (Items{{7, 7}}));
    a = c;
    EXPECT_EQ(a, c);
    a = std::move(c);
    EXPECT_EQ(a.size(), 3u);
    a = a;   // self-assignment
    EXPECT_EQ(a.size(), 3u);
    a.swap(b);
    EXPECT_EQ(items(a), (Items{{7, 7}}));
    EXPECT_EQ(b.size(), 3u);
    swap(a, b);
    EXPECT_EQ(a.size(), 3u);
    sgcl::flat_map<int, int, std::greater<int>> g1 = {{1, 1}}, g2;
    g1.swap(g2);
    EXPECT_TRUE(g1.empty());
}

TEST(FlatMap_Test, InsertAndEmplace) {
    M m;
    auto [it, inserted] = m.insert({2, 20});
    EXPECT_TRUE(inserted);
    EXPECT_EQ(it->first, 2);
    auto again = m.insert({2, 21});
    EXPECT_FALSE(again.second);
    EXPECT_EQ(again.first->second, 20);
    std::pair<int, int> lvalue{1, 10};
    m.insert(lvalue);
    m.insert(std::pair<long, long>{3, 30});   // P&&: converted
    m.emplace(0, 0);
    m.emplace(std::piecewise_construct, std::forward_as_tuple(4), std::forward_as_tuple(40));
    EXPECT_EQ(items(m), (Items{{0, 0}, {1, 10}, {2, 20}, {3, 30}, {4, 40}}));
    // the first and the last position
    m.emplace(-1, -1);
    m.emplace(100, 100);
    EXPECT_EQ(m.min().first, -1);
    EXPECT_EQ(m.max().first, 100);
    EXPECT_TRUE(sorted(m));
}

TEST(FlatMap_Test, InsertWithAHint) {
    M m = {{10, 1}, {20, 2}, {30, 3}};
    // the right place: before the hint
    auto it = m.insert(m.find(20), {15, 0});
    EXPECT_EQ(it->first, 15);
    // at the end and at the beginning
    EXPECT_EQ(m.insert(m.end(), {40, 0})->first, 40);
    EXPECT_EQ(m.insert(m.begin(), {5, 0})->first, 5);
    // a wrong hint: still in order
    EXPECT_EQ(m.insert(m.begin(), {35, 0})->first, 35);
    EXPECT_EQ(m.emplace_hint(m.end(), 1, 0)->first, 1);
    // a hint at an equal key: nothing inserted, that element returned
    auto eq = m.insert(m.find(20), {20, 99});
    EXPECT_EQ(eq->first, 20);
    EXPECT_EQ(eq->second, 2);
    EXPECT_EQ(m.insert(m.begin(), {20, 99})->second, 2);
    EXPECT_EQ(m.keys(), (sgcl::vector<int>{1, 5, 10, 15, 20, 30, 35, 40}));
    std::pair<int, int> p{25, 0};
    EXPECT_EQ(m.insert(m.cend(), p)->first, 25);
    EXPECT_EQ(m.insert(m.cbegin(), std::pair<short, short>{26, 0})->first, 26);
    EXPECT_TRUE(sorted(m));
}

TEST(FlatMap_Test, InsertRanges) {
    M m = {{1, 1}, {5, 5}, {9, 9}};
    // new keys among the old ones, an equal key in the range and one
    // equal to an old key: the old one stays, the first of the new
    std::vector<std::pair<int, int>> src = {{7, 70}, {5, 50}, {3, 30}, {7, 71}, {0, 0}};
    m.insert(src.begin(), src.end());
    EXPECT_EQ(items(m), (Items{{0, 0}, {1, 1}, {3, 30}, {5, 5}, {7, 70}, {9, 9}}));
    // all after: appended as it is
    m.insert({{10, 10}, {11, 11}});
    EXPECT_EQ(m.size(), 8u);
    // the tag: sorted, merged
    std::vector<std::pair<int, int>> more = {{2, 2}, {4, 4}, {9, 99}};
    m.insert(sgcl::sorted_unique, more.begin(), more.end());
    EXPECT_EQ(m.keys(), (sgcl::vector<int>{0, 1, 2, 3, 4, 5, 7, 9, 10, 11}));
    EXPECT_EQ(m.at(9), 9);
    m.insert(sgcl::sorted_unique, {{12, 12}});
    m.insert(src.begin(), src.begin());
    EXPECT_EQ(m.size(), 11u);
    // the map's own elements back into it
    std::vector<std::pair<int, int>> own(m.begin(), m.end());
    m.insert(own.begin(), own.end());
    EXPECT_EQ(m.size(), 11u);
    EXPECT_TRUE(sorted(m));
}

TEST(FlatMap_Test, AccessAndAssign) {
    sgcl::flat_map<std::string, int> m;
    m["b"] = 2;
    std::string a = "a";
    m[a] = 1;
    m[std::string("c")] += 3;
    EXPECT_EQ(m.at("a"), 1);
    EXPECT_EQ(std::as_const(m).at("c"), 3);
    EXPECT_THROW(m.at("z"), std::out_of_range);
    auto [it, inserted] = m.insert_or_assign("b", 20);
    EXPECT_FALSE(inserted);
    EXPECT_EQ(it->second, 20);
    EXPECT_TRUE(m.insert_or_assign(std::string("d"), 4).second);
    EXPECT_EQ(m.insert_or_assign(m.end(), "e", 5)->second, 5);
    EXPECT_EQ(m.insert_or_assign(m.find("e"), "e", 50)->second, 50);   // the hint at the key
    EXPECT_EQ(m.insert_or_assign(m.begin(), std::string("f"), 6)->second, 6);   // a wrong hint
    EXPECT_EQ(m.at("f"), 6);
    EXPECT_EQ(m.size(), 6u);
    EXPECT_TRUE(sorted(m));
}

TEST(FlatMap_Test, TryEmplaceBuildsOnlyWhenAbsent) {
    sgcl::flat_map<int, Pinned> m;
    Pinned::moves = 0;
    EXPECT_TRUE(m.try_emplace(2, 20).second);
    EXPECT_FALSE(m.try_emplace(2, 21).second);
    EXPECT_EQ(m.at(2).value, 20);
    int k = 1;
    EXPECT_TRUE(m.try_emplace(k, 10).second);
    EXPECT_EQ(m.try_emplace(m.end(), 3, 30)->second.value, 30);
    EXPECT_EQ(m.try_emplace(m.begin(), 3, 31)->second.value, 30);
    EXPECT_EQ(m.try_emplace(m.begin(), k, 11)->second.value, 10);
    EXPECT_EQ(m.try_emplace(m.begin(), 0, 0)->first, 0);
    EXPECT_EQ(m.size(), 4u);
}

TEST(FlatMap_Test, AKeyOrValueOfTheMapPassedBack) {
    // a key and a value naming elements of the map itself, read before the
    // elements move
    sgcl::flat_map<int, int> m;
    for (int i = 0; i < 40; ++i) {
        m.emplace(i * 2, i * 2 + 1000);
    }
    m.try_emplace(1, m.keys()[10]);   // a value from the keys
    EXPECT_EQ(m.at(1), 20);
    m.try_emplace(m.values()[0] - 999 + 2, m.values()[0]);   // 3 -> 1000
    EXPECT_EQ(m.at(3), 1000);
    m[m.values()[1]] = 5;   // a key that is a value of the map: 20 (the value under 1)
    EXPECT_EQ(m.at(20), 5);
    sgcl::flat_map<int, int> same;
    for (int i = 0; i < 40; ++i) {
        same.emplace(i, 100 + i);
    }
    same.try_emplace(same.values()[0], 7);   // the key 100, read from the values
    EXPECT_EQ(same.at(100), 7);
    same.insert_or_assign(same.keys()[3], same.values()[5]);
    EXPECT_EQ(same.at(3), 105);
    // the element itself inserted again (multimap: a second one)
    sgcl::flat_multimap<int, int> mm = {{1, 1}, {2, 2}};
    for (int i = 0; i < 40; ++i) {
        mm.insert(*mm.begin());
    }
    EXPECT_EQ(mm.count(1), 41u);
    EXPECT_TRUE(sorted(same) && sorted(m) && sorted(mm));
}

TEST(FlatMap_Test, EraseForms) {
    M m = {{1, 1}, {2, 2}, {3, 3}, {4, 4}, {5, 5}};
    auto it = m.erase(m.begin());
    EXPECT_EQ(it->first, 2);
    it = m.erase(m.cbegin() + 1);
    EXPECT_EQ(it->first, 4);
    it = m.erase(m.end() - 1);
    EXPECT_EQ(it, m.end());
    EXPECT_EQ(m.erase(2), 1u);
    EXPECT_EQ(m.erase(2), 0u);
    EXPECT_EQ(items(m), (Items{{4, 4}}));
    m = {{1, 1}, {2, 2}, {3, 3}};
    EXPECT_EQ(m.erase(m.begin(), m.begin()), m.begin());
    EXPECT_EQ(m.erase(m.begin() + 1, m.end()), m.end());
    EXPECT_EQ(m.size(), 1u);
    // a key of the map's own: read before it is destroyed
    sgcl::flat_map<boundary::Poisoned, int> p = {{1, 1}, {2, 2}, {3, 3}};
    EXPECT_EQ(p.erase(p.begin()->first), 1u);
    EXPECT_EQ(p.erase(p.keys().back()), 1u);
    EXPECT_EQ(p.size(), 1u);
    EXPECT_EQ(p.begin()->first.v, 2);
}

TEST(FlatMap_Test, Take) {
    sgcl::flat_map<std::string, std::string> m = {{"a", "x"}, {"b", "y"}};
    auto taken = m.take("a");
    ASSERT_TRUE(taken);
    EXPECT_EQ(*taken, "x");
    EXPECT_FALSE(m.take("a"));
    sgcl::flat_map<std::string, int, std::less<>> t = {{"a", 1}};
    EXPECT_EQ(t.take(std::string_view("a")), 1);
    EXPECT_TRUE(t.empty());
}

TEST(FlatMap_Test, ExtractAndReplace) {
    M m = {{2, 20}, {1, 10}};
    auto c = std::move(m).extract();
    EXPECT_EQ(c.keys, (sgcl::vector<int>{1, 2}));
    EXPECT_EQ(c.values, (sgcl::vector<int>{10, 20}));
    EXPECT_TRUE(m.empty());
    c.keys.push_back(3);
    c.values.push_back(30);
    m.replace(std::move(c.keys), std::move(c.values));
    EXPECT_EQ(items(m), (Items{{1, 10}, {2, 20}, {3, 30}}));
    EXPECT_THROW(m.replace(sgcl::vector<int>{1}, sgcl::vector<int>{}), std::invalid_argument);
    EXPECT_EQ(m.size(), 3u);   // the throw leaves the map as it was
    m.replace({}, {});
    EXPECT_TRUE(m.empty());
}

TEST(FlatMap_Test, Lookups) {
    M m = {{10, 1}, {20, 2}, {30, 3}};
    EXPECT_EQ(m.find(20)->second, 2);
    EXPECT_EQ(m.find(25), m.end());
    EXPECT_EQ(m.find(5), m.end());
    EXPECT_EQ(m.find(35), m.end());
    EXPECT_EQ(m.lower_bound(15)->first, 20);
    EXPECT_EQ(m.lower_bound(20)->first, 20);
    EXPECT_EQ(m.upper_bound(20)->first, 30);
    EXPECT_EQ(m.lower_bound(5), m.begin());
    EXPECT_EQ(m.upper_bound(30), m.end());
    auto [lo, hi] = m.equal_range(20);
    EXPECT_EQ(hi - lo, 1);
    auto [lo2, hi2] = m.equal_range(21);
    EXPECT_EQ(lo2, hi2);
    EXPECT_EQ(m.count(30), 1u);
    const M& cm = m;
    EXPECT_EQ(cm.find(10)->second, 1);
    EXPECT_EQ(cm.lower_bound(11)->first, 20);
    EXPECT_EQ(cm.upper_bound(10)->first, 20);
    EXPECT_EQ(cm.equal_range(30).first->first, 30);
    // transparent
    sgcl::flat_map<std::string, int, std::less<>> t = {{"apple", 1}, {"pear", 2}};
    std::string_view pear = "pear";
    EXPECT_EQ(t.find(pear)->second, 2);
    EXPECT_TRUE(t.contains(pear));
    EXPECT_EQ(t.count(pear), 1u);
    EXPECT_EQ(t.lower_bound(std::string_view("b"))->first, "pear");
    EXPECT_EQ(t.upper_bound(std::string_view("apple"))->first, "pear");
    EXPECT_EQ(t.equal_range(pear).first->second, 2);
    EXPECT_EQ(t.at(pear), 2);
    EXPECT_EQ(std::as_const(t).at(pear), 2);
    EXPECT_EQ(t.erase(pear), 1u);
    EXPECT_EQ(t.size(), 1u);
    // every size to 70, every key and every gap between them
    for (int n = 0; n < 70; ++n) {
        M s;
        for (int i = 0; i < n; ++i) {
            s.emplace(2 * i, i);
        }
        for (int k = -1; k <= 2 * n; ++k) {
            auto expect_lower = (k + 1) / 2;   // the first key >= k
            EXPECT_EQ(s.lower_bound(k) - s.begin(), std::max(0, std::min(n, expect_lower)));
            auto expect_upper = k < 0 ? 0 : std::min(n, k / 2 + 1);
            EXPECT_EQ(s.upper_bound(k) - s.begin(), expect_upper);
            EXPECT_EQ(s.contains(k), k >= 0 && k % 2 == 0 && k < 2 * n);
        }
    }
}

TEST(FlatMap_Test, IteratorsWalkBothWays) {
    M m = {{1, 10}, {2, 20}, {3, 30}};
    for (auto& v : m.values()) {
        (void)v;
    }
    for (auto it = m.begin(); it != m.end(); ++it) {
        it->second += 1;
    }
    EXPECT_EQ(m.values(), (sgcl::vector<int>{11, 21, 31}));
    std::vector<int> back;
    for (auto it = m.rbegin(); it != m.rend(); ++it) {
        back.push_back(it->first);
    }
    EXPECT_EQ(back, (std::vector<int>{3, 2, 1}));
    auto it = m.begin();
    it += 2;
    EXPECT_EQ((*it).first, 3);
    EXPECT_EQ(it[-1].second, 21);
    EXPECT_EQ((it - 2)->first, 1);
    EXPECT_EQ((1 + m.begin())->first, 2);
    EXPECT_TRUE(m.begin() < it);
    EXPECT_EQ(m.end() - m.begin(), 3);
    M::const_iterator ci = it;
    EXPECT_EQ(ci, it);
    EXPECT_EQ(ci->second, 31);
    auto copy = it++;
    EXPECT_EQ(copy->first, 3);
    EXPECT_EQ(it, m.end());
    --it;
    it--;
    EXPECT_EQ(it->first, 2);
    // std::ranges over the map
    EXPECT_EQ(std::ranges::find_if(m, [](const auto& kv) { return kv.second == 21; })->first, 2);
    EXPECT_EQ(std::ranges::distance(m), 3);
    // a proxy's second is the value itself
    for (auto [k, v] : m) {
        v = k;
    }
    EXPECT_EQ(m.values(), (sgcl::vector<int>{1, 2, 3}));
}

TEST(FlatMap_Test, Mixins) {
    M m = {{1, 10}, {2, 20}, {3, 30}};
    EXPECT_EQ(m.get(2), 20);
    EXPECT_EQ(m.get(4), nullopt);
    *m.try_get(2) = 21;
    EXPECT_EQ(m.at(2), 21);
    EXPECT_EQ(std::as_const(m).try_get(9), nullptr);
    EXPECT_EQ(m.value_or(9, -1), -1);
    EXPECT_TRUE(m.contains_key(3));
    EXPECT_EQ(m.count_of([](const auto& kv) { return kv.second > 15; }), 2u);
    EXPECT_TRUE(m.exists([](const auto& kv) { return kv.first == 3; }));
    EXPECT_TRUE(m.all([](const auto& kv) { return kv.first > 0; }));
    auto found = m.find_if([](const auto& kv) { return kv.second == 30; });
    ASSERT_TRUE(found);
    EXPECT_EQ(found->first, 3);
    EXPECT_EQ(m.find_index([](const auto& kv) { return kv.first == 2; }), 1u);
    EXPECT_EQ(m.index_of(std::pair<int, int>{3, 30}), 2u);
    int sum = 0;
    m.for_each([&](const auto& kv) { sum += kv.second; });
    EXPECT_EQ(sum, 61);
    M other = m;
    EXPECT_EQ(m, other);
    other[2] = 22;
    EXPECT_NE(m, other);
    EXPECT_TRUE(m < other);
    EXPECT_EQ(m <=> other, std::strong_ordering::less);
    sgcl::flat_multimap<int, int> mm = {{1, 1}, {1, 2}, {2, 3}};
    std::vector<int> under;
    for (int v : mm.values_of(1)) {
        under.push_back(v);
    }
    EXPECT_EQ(under, (std::vector<int>{1, 2}));
    EXPECT_EQ(mm.get(1), 1);
}

TEST(FlatMap_Test, EraseIf) {
    M m;
    for (int i = 0; i < 20; ++i) {
        m.emplace(i, i * i);
    }
    EXPECT_EQ(erase_if(m, [](const auto& kv) { return kv.first % 3 == 0; }), 7u);
    EXPECT_EQ(m.size(), 13u);
    EXPECT_FALSE(m.contains(9));
    EXPECT_EQ(m.at(10), 100);
    EXPECT_TRUE(sorted(m));
    EXPECT_EQ(std::erase_if(m, [](const auto&) { return false; }), 0u);
    // a predicate that throws half-way: the elements it did not see are kept
    int calls = 0;
    EXPECT_THROW(erase_if(m, [&](const auto& kv) {
        if (++calls == 5) {
            throw std::runtime_error("pred");
        }
        return kv.first % 2 == 0;
    }), std::runtime_error);
    EXPECT_EQ(m.size(), 11u);   // two of the first four erased
    EXPECT_TRUE(sorted(m));
    sgcl::flat_multimap<int, int> mm = {{1, 1}, {1, 2}, {2, 2}};
    EXPECT_EQ(erase_if(mm, [](const auto& kv) { return kv.second == 2; }), 2u);
    EXPECT_EQ(mm.size(), 1u);
}

TEST(FlatMap_Test, TrackedElementsLiveAndDie) {
    off_frame([] {
        tracked_ptr owner = make_tracked<Owner>();
        for (int i = 0; i < 100; ++i) {
            owner->values.emplace(i, make_tracked<Baz>(i));
        }
        collector::force_collect(true);
        EXPECT_EQ(owner->values.at(50)->value, 50);
        EXPECT_EQ(live_of<Baz>(), 100u);
        for (int i = 0; i < 100; i += 2) {
            owner->values.erase(i);
        }
    });
    collector::clear_stack();
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_EQ(live_of<Baz>(), 0u);   // the owner is gone, and with it the buffers
    sgcl::flat_map<int, tracked_ptr<Baz>> m;
    off_frame([&] {
        for (int i = 0; i < 64; ++i) {
            m.emplace(i, make_tracked<Baz>(i));
        }
        m.erase(m.begin() + 10, m.end());
    });
    collector::clear_stack();
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_EQ(live_of<Baz>(), 10u);
    EXPECT_EQ(m.at(9)->value, 9);
    // keys that are tracked pointers
    sgcl::flat_map<tracked_ptr<Baz>, int> by_ptr;
    off_frame([&] {
        for (int i = 0; i < 16; ++i) {
            by_ptr.emplace(make_tracked<Baz>(i), i);
        }
    });
    collector::force_collect(true);
    for (auto [k, v] : by_ptr) {
        EXPECT_EQ(k->value, v);
    }
}

TEST(FlatMultimap_Test, EqualKeysInOrder) {
    MM m = {{2, 1}, {1, 1}, {2, 2}, {1, 2}};
    EXPECT_EQ(items(m), (Items{{1, 1}, {1, 2}, {2, 1}, {2, 2}}));   // stable: equal keys in the order they came
    auto it = m.insert({1, 3});   // after the equal ones
    EXPECT_EQ(it - m.begin(), 2);
    EXPECT_EQ(m.emplace(2, 3) - m.begin(), 5);
    EXPECT_EQ(m.count(1), 3u);
    EXPECT_EQ(m.count(2), 3u);
    EXPECT_EQ(m.count(3), 0u);
    auto [lo, hi] = m.equal_range(2);
    EXPECT_EQ(hi - lo, 3);
    EXPECT_EQ(lo->second, 1);
    // a hint: as close to it as the order lets
    auto h = m.insert(m.begin() + 1, {1, 9});
    EXPECT_EQ(h - m.begin(), 1);
    auto after = m.insert(m.begin(), {2, 9});   // the hint before the place: right after the hint's side
    EXPECT_EQ(after->first, 2);
    EXPECT_EQ((after - 1)->first, 1);
    auto before_end = m.insert(m.end(), {1, 8});   // the hint after the place: at the end of the equal ones
    EXPECT_EQ(before_end->first, 1);
    EXPECT_EQ((before_end + 1)->first, 2);
    EXPECT_EQ(m.emplace_hint(m.end(), 3, 3)->first, 3);
    EXPECT_TRUE(sorted(m));
    EXPECT_EQ(m.erase(1), 5u);
    EXPECT_EQ(m.count(1), 0u);
    // ranges with equal keys: all kept, the old before the new
    MM r = {{1, 1}};
    std::vector<std::pair<int, int>> src = {{1, 2}, {0, 0}, {1, 3}};
    r.insert(src.begin(), src.end());
    EXPECT_EQ(items(r), (Items{{0, 0}, {1, 1}, {1, 2}, {1, 3}}));
    r.insert(sgcl::sorted_equivalent, {{1, 4}, {2, 2}});
    EXPECT_EQ(r.size(), 6u);
    MM tagged(sgcl::sorted_equivalent, sgcl::vector<int>{1, 1, 2}, sgcl::vector<int>{1, 2, 3});
    EXPECT_EQ(tagged.count(1), 2u);
    MM from_containers(sgcl::vector<int>{2, 1, 2}, sgcl::vector<int>{1, 2, 3});
    EXPECT_EQ(items(from_containers), (Items{{1, 2}, {2, 1}, {2, 3}}));
    auto c = std::move(from_containers).extract();
    EXPECT_EQ(c.keys.size(), 3u);
    from_containers.replace(std::move(c.keys), std::move(c.values));
    EXPECT_EQ(from_containers.size(), 3u);
}

TEST(FlatMap_Test, RandomOperationsAgainstStd) {
    std::mt19937 rng(20261006);
    for (int round = 0; round < 20; ++round) {
        M m;
        MM mm;
        std::map<int, int> model;
        std::multimap<int, int> mmodel;
        for (int step = 0; step < 600; ++step) {
            int k = int(rng() % 200);
            int v = int(rng() % 1000);
            switch (rng() % 9) {
            case 0:
            case 1:
                EXPECT_EQ(m.insert({k, v}).second, model.insert({k, v}).second);
                mm.insert({k, v});
                mmodel.insert({k, v});
                break;
            case 2:
                m.insert_or_assign(k, v);
                model.insert_or_assign(k, v);
                break;
            case 3:
                EXPECT_EQ(m.erase(k), model.erase(k));
                EXPECT_EQ(mm.erase(k), mmodel.erase(k));
                break;
            case 4: {
                std::vector<std::pair<int, int>> src;
                for (int i = 0; i < int(rng() % 20); ++i) {
                    src.emplace_back(int(rng() % 200), i);
                }
                m.insert(src.begin(), src.end());
                mm.insert(src.begin(), src.end());
                for (auto& e : src) {
                    model.insert(e);
                    mmodel.insert(e);
                }
                break;
            }
            case 5: {
                auto hint = m.begin() + std::ptrdiff_t(m.empty() ? 0 : rng() % (m.size() + 1));
                m.insert(hint, {k, v});
                model.insert({k, v});
                auto mhint = mm.begin() + std::ptrdiff_t(mm.empty() ? 0 : rng() % (mm.size() + 1));
                mm.insert(mhint, {k, v});
                mmodel.insert({k, v});
                break;
            }
            case 6:
                EXPECT_EQ(m.take(k).has_value(), model.count(k) == 1);
                model.erase(k);
                break;
            case 7:
                m[k] += v;
                model[k] += v;
                break;
            default:
                EXPECT_EQ(m.count(k), model.count(k));
                EXPECT_EQ(mm.count(k), mmodel.count(k));
                EXPECT_EQ(m.lower_bound(k) - m.begin(), std::distance(model.begin(), model.lower_bound(k)));
                EXPECT_EQ(mm.upper_bound(k) - mm.begin(), std::distance(mmodel.begin(), mmodel.upper_bound(k)));
                break;
            }
            ASSERT_EQ(m.size(), model.size());
            ASSERT_EQ(mm.size(), mmodel.size());
        }
        EXPECT_EQ(items(m), Items(model.begin(), model.end()));
        // the multimap's equal keys may come in another order by a hint:
        // compared as sorted pairs
        auto got = items(mm);
        Items want(mmodel.begin(), mmodel.end());
        std::sort(got.begin(), got.end());
        std::sort(want.begin(), want.end());
        EXPECT_EQ(got, want);
        EXPECT_TRUE(sorted(m) && sorted(mm));
    }
}
