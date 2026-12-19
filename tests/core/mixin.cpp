//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The families of core and their providers (sgcl/core/family.h,
// mixin::container_ops and mixin::comparable since DESIGN 755;
// sgcl/core/mixin/; DESIGN 734): what a container declares in its
// `families` line, what req::declares asks (the declaration and the
// contract, nominal: a look-alike is refused), the implications
// (contiguous ⇒ random_access ⇒ bidirectional ⇒ enumerable; sequence,
// ordered, lookup ⇒ enumerable), the kind (family::contiguous<int> against
// family::contiguous<>), every operation of every family called through
// `const req::declares<F> auto&` on a member and on a minimal class of
// the test's own, a method that exists only for elements that allow it, a
// container hiding a provider's answer with a better one, the adapters
// for std, and the hard errors a `families` line can earn
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/immutable.h>
#include <tests/types.h>

#include <algorithm>
#include <deque>
#include <list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {
    using namespace sgcl;

    struct Plain {   // no ==, no <
        int a;
    };

    struct LessOnly {   // < alone, as a std container orders
        int a;
        bool operator<(const LessOnly& o) const noexcept { return a < o.a; }
    };

    // A class of the user's own: a range of the library by declaration,
    // with the providers for the shared code
    template<class T>
    class Ring
    : public mixin::comparable<Ring<T>, T>
    , public mixin::container_ops<Ring<T>, T> {
    public:
        using families = sgcl::families<family::contiguous<T>, family::sequence<T>, family::ordered<T>>;
        using value_type = T;
        Ring(std::initializer_list<T> l) : _v(l) {}
        T* begin() noexcept { return _v.data(); }
        T* end() noexcept { return _v.data() + _v.size(); }
        const T* begin() const noexcept { return _v.data(); }
        const T* end() const noexcept { return _v.data() + _v.size(); }
        size_t size() const noexcept { return _v.size(); }
    private:
        std::vector<T> _v;
    };

    // The minimal classes of the families: the line, the contract and the
    // provider, nothing else (what a function over the family may call)
    struct MinimalEnumerable
    : public mixin::container_ops<MinimalEnumerable, int> {
        using families = sgcl::families<family::enumerable<int>>;
        explicit MinimalEnumerable(std::list<int> l) : v(std::move(l)) {}
        std::list<int>::const_iterator begin() const noexcept { return v.begin(); }
        std::list<int>::const_iterator end() const noexcept { return v.end(); }
    private:
        std::list<int> v;
    };

    struct MinimalBidirectional {
        using families = sgcl::families<family::bidirectional<int>>;
        std::list<int> v;
        std::list<int>::const_iterator begin() const noexcept { return v.begin(); }
        std::list<int>::const_iterator end() const noexcept { return v.end(); }
    };

    struct MinimalRandomAccess {
        using families = sgcl::families<family::random_access<int>>;
        std::deque<int> v;
        std::deque<int>::const_iterator begin() const noexcept { return v.begin(); }
        std::deque<int>::const_iterator end() const noexcept { return v.end(); }
        size_t size() const noexcept { return v.size(); }
    };

    struct MinimalContiguous {
        using families = sgcl::families<family::contiguous<int>>;
        std::vector<int> v;
        const int* begin() const noexcept { return v.data(); }
        const int* end() const noexcept { return v.data() + v.size(); }
        size_t size() const noexcept { return v.size(); }
    };

    struct MinimalSequence
    : public mixin::container_ops<MinimalSequence, int> {
        using families = sgcl::families<family::bidirectional<int>, family::sequence<int>>;
        explicit MinimalSequence(std::list<int> l) : v(std::move(l)) {}
        std::list<int> v;
        std::list<int>::iterator begin() noexcept { return v.begin(); }
        std::list<int>::iterator end() noexcept { return v.end(); }
        std::list<int>::const_iterator begin() const noexcept { return v.begin(); }
        std::list<int>::const_iterator end() const noexcept { return v.end(); }
    };

    struct MinimalOrdered
    : public mixin::container_ops<MinimalOrdered, int> {
        using families = sgcl::families<family::random_access<int>, family::sequence<int>, family::ordered<int>>;
        explicit MinimalOrdered(std::vector<int> l) : v(std::move(l)) {}
        std::vector<int> v;
        std::vector<int>::iterator begin() noexcept { return v.begin(); }
        std::vector<int>::iterator end() noexcept { return v.end(); }
        std::vector<int>::const_iterator begin() const noexcept { return v.begin(); }
        std::vector<int>::const_iterator end() const noexcept { return v.end(); }
        size_t size() const noexcept { return v.size(); }
    };

    struct MinimalLookup
    : public mixin::lookup<MinimalLookup> {
        using key_type = int;
        using mapped_type = std::string;
        using value_type = std::pair<const int, std::string>;
        using families = sgcl::families<family::lookup<value_type>>;
        explicit MinimalLookup(std::vector<value_type> l) : v(std::move(l)) {}
        std::vector<value_type> v;
        std::vector<value_type>::iterator begin() noexcept { return v.begin(); }
        std::vector<value_type>::iterator end() noexcept { return v.end(); }
        std::vector<value_type>::const_iterator begin() const noexcept { return v.begin(); }
        std::vector<value_type>::const_iterator end() const noexcept { return v.end(); }
        std::vector<value_type>::iterator find(int k) noexcept { return std::find_if(v.begin(), v.end(), [k](const value_type& p) { return p.first == k; }); }
        std::vector<value_type>::const_iterator find(int k) const noexcept { return std::find_if(v.begin(), v.end(), [k](const value_type& p) { return p.first == k; }); }
    };

    struct MinimalImmutable {
        using families = sgcl::families<family::immutable<int>>;
        std::vector<int> v;
        const int* begin() const noexcept { return v.data(); }
        const int* end() const noexcept { return v.data() + v.size(); }
        MinimalImmutable push_back(int x) const { auto w = v; w.push_back(x); return MinimalImmutable{w}; }
    };

    // A class of the program's with the right methods and no declaration:
    // not a member (the requirement is nominal)
    struct LookAlike {
        std::vector<int> v;
        const int* begin() const noexcept { return v.data(); }
        const int* end() const noexcept { return v.data() + v.size(); }
        size_t size() const noexcept { return v.size(); }
    };

    // The line without the contract: listed, not a member
    struct ListedWithoutContract {
        using families = sgcl::families<family::contiguous<int>>;
    };

    // A type the program cannot change, joined through family_traits
    struct VendorRange {
        std::vector<int> v;
        const int* begin() const noexcept { return v.data(); }
        const int* end() const noexcept { return v.data() + v.size(); }
        size_t size() const noexcept { return v.size(); }
    };

    // Two members as bases: `families` ambiguous, a hard error at every
    // req::declares; with a line of its own, what the line says
    struct TwoBases : vector<int>, list<int> {};

    struct TwoBasesOwnLine : vector<int>, list<int> {
        using families = sgcl::families<family::enumerable<int>>;
        using vector<int>::begin;
        using vector<int>::end;
    };

    // The forms, as parameters
    size_t odd(const req::declares<family::enumerable<>> auto& r) { return r.count_of([](int x) { return x % 2 != 0; }); }
    decltype(auto) largest(const req::declares<family::ordered<>> auto& r) { return r.max(); }
    void sort_in_place(req::declares<family::sequence<>> auto& r) requires req::declares<decltype(r), family::ordered<>> { r.sort(); }
    bool has_key(const req::declares<family::lookup<>> auto& m, int k) { return m.contains_key(k); }

    template<class R, class... A>
    concept HasContains = requires(const R& r, A... a) { r.contains(a...); };
    template<class R>
    concept HasMin = requires(const R& r) { r.min(); };
    template<class R>
    concept HasSort = requires(R& r) { r.sort(); };
    template<class M>
    concept HasValuesOf = requires(M& m) { m.values_of(1); };
    template<class R>
    concept TakenByOdd = requires(const R& r) { odd(r); };
}

template<>
struct sgcl::family_traits<VendorRange> {
    using families = sgcl::families<family::contiguous<int>>;
};

TEST(Mixin_Tests, WhatTheContainersDeclare) {
    static_assert(req::declares<vector<int>, family::enumerable<>> && req::declares<vector<int>, family::bidirectional<>> && req::declares<vector<int>, family::random_access<>> && req::declares<vector<int>, family::contiguous<>>);
    static_assert(req::declares<vector<int>, family::sequence<>> && req::declares<vector<int>, family::ordered<>> && !req::declares<vector<int>, family::lookup<>>);
    static_assert(req::declares<array<int, 3>, family::contiguous<>> && req::declares<array<int, 3>, family::ordered<>> && req::declares<array<int, 3>, family::sequence<>> && req::declares<dynamic_array<int>, family::contiguous<>> && req::declares<dynamic_array<int>, family::sequence<>>);
    static_assert(req::declares<array<int, 0>, family::contiguous<>> && req::declares<inplace_vector<int, 4>, family::contiguous<>> && req::declares<inplace_vector<int, 4>, family::sequence<>>);
    static_assert(req::declares<deque<int>, family::random_access<>> && !req::declares<deque<int>, family::contiguous<>>);
    static_assert(req::declares<list<int>, family::bidirectional<>> && !req::declares<list<int>, family::random_access<>> && req::declares<list<int>, family::sequence<>>);
    static_assert(req::declares<forward_list<int>, family::enumerable<>> && !req::declares<forward_list<int>, family::bidirectional<>>);
    static_assert(req::declares<sorted_set<int>, family::bidirectional<>> && !req::declares<sorted_set<int>, family::ordered<>> && !req::declares<sorted_set<int>, family::sequence<>> && !req::declares<sorted_set<int>, family::lookup<>>);
    static_assert(req::declares<sorted_multiset<int>, family::bidirectional<>> && !req::declares<sorted_multiset<int>, family::lookup<>>);
    static_assert(req::declares<sorted_map<int, int>, family::lookup<>> && req::declares<sorted_multimap<int, int>, family::lookup<>> && req::declares<map<int, int>, family::lookup<>> && req::declares<multimap<int, int>, family::lookup<>> && req::declares<ordered_map<int, int>, family::lookup<>> && req::declares<immutable::map<int, int>, family::lookup<>>);
    static_assert(req::declares<flat_map<int, int>, family::lookup<>> && req::declares<flat_map<int, int>, family::random_access<>> && !req::declares<flat_map<int, int>, family::contiguous<>> && req::declares<flat_multimap<int, int>, family::lookup<>>);
    static_assert(req::declares<flat_set<int>, family::contiguous<>> && req::declares<flat_multiset<int>, family::contiguous<>> && !req::declares<flat_set<int>, family::lookup<>> && !req::declares<flat_set<int>, family::sequence<>>);
    static_assert(req::declares<set<int>, family::enumerable<>> && !req::declares<set<int>, family::bidirectional<>> && req::declares<multiset<int>, family::enumerable<>> && req::declares<ordered_set<int>, family::enumerable<>>);
    static_assert(req::declares<immutable::vector<int>, family::random_access<>> && req::declares<immutable::vector<int>, family::ordered<>> && !req::declares<immutable::vector<int>, family::sequence<>>);
    static_assert(req::declares<immutable::list<int>, family::enumerable<>> && req::declares<immutable::list<int>, family::ordered<>> && req::declares<immutable::map<int, int>, family::enumerable<>> && req::declares<immutable::set<int>, family::enumerable<>>);
    static_assert(req::declares<immutable::vector<int>, family::immutable<>> && req::declares<immutable::list<int>, family::immutable<>> && req::declares<immutable::map<int, int>, family::immutable<>> && req::declares<immutable::set<int>, family::immutable<>>);
    static_assert(!req::declares<vector<int>, family::immutable<>> && !req::declares<slice<const int>, family::immutable<>> && !req::declares<sorted_set<int>, family::immutable<>>);   // not written is not immutable
    static_assert(req::declares<slice<int>, family::contiguous<>> && req::declares<slice<int>, family::sequence<>> && req::declares<slice<const int>, family::contiguous<>> && !req::declares<slice<const int>, family::sequence<>>);
    static_assert(req::declares<string_slice, family::contiguous<char>> && req::declares<string_slice, family::ordered<>> && !req::declares<string_slice, family::contiguous<int>>);
    static_assert(req::declares<range<int*>, family::contiguous<>> && req::declares<range<int*>, family::sequence<>> && req::declares<range<counting_iterator<int>>, family::random_access<>> && !req::declares<range<counting_iterator<int>>, family::sequence<>>);
    static_assert(req::declares<runes, family::enumerable<char32_t>> && req::declares<runes, family::bidirectional<char32_t>> && !req::declares<runes, family::random_access<>>);   // DESIGN 755: the rune iterator walks back
    static_assert(req::declares<string, family::enumerable<>> && req::declares<string, family::contiguous<char>> && req::declares<string, family::text>);   // DESIGN 744: text and contiguous<char> (its data families, tests/core/families_data.cpp)
    static_assert(req::declares<Ring<int>, family::enumerable<>> && req::declares<Ring<int>, family::ordered<>> && req::declares<Ring<int>, family::sequence<>> && req::declares<Ring<int>, family::contiguous<int>>);
    // the kind: the element type, or none
    static_assert(req::declares<vector<int>, family::contiguous<int>> && !req::declares<vector<int>, family::contiguous<char>> && !req::declares<vector<int>, family::enumerable<long>>);
    static_assert(req::declares<sorted_map<int, int>, family::lookup<pair<const int, int>>> && !req::declares<sorted_map<int, int>, family::lookup<int>>);
    static_assert(req::declares<list<Plain>, family::bidirectional<Plain>> && req::declares<const vector<int>&, family::contiguous<int>> && req::declares<vector<int>&&, family::sequence<>>);
}

TEST(Mixin_Tests, ADeclarationIsNominalAndNeedsTheContract) {
    static_assert(!req::declares<std::vector<int>, family::enumerable<>> && !req::declares<std::list<int>, family::enumerable<>> && !req::declares<int[3], family::enumerable<>> && !req::declares<int, family::enumerable<>>);
    static_assert(!req::declares<LookAlike, family::enumerable<>> && !req::declares<LookAlike, family::contiguous<>> && !TakenByOdd<LookAlike>);
    static_assert(!req::declares<ListedWithoutContract, family::contiguous<>> && !req::declares<ListedWithoutContract, family::enumerable<>>);
    static_assert(req::declares<VendorRange, family::contiguous<>> && req::declares<VendorRange, family::enumerable<int>> && TakenByOdd<VendorRange>);
    // the minimal classes: the line and the contract
    static_assert(req::declares<MinimalEnumerable, family::enumerable<>> && req::declares<MinimalEnumerable, family::enumerable<int>> && !req::declares<MinimalEnumerable, family::bidirectional<>>);
    static_assert(req::declares<MinimalBidirectional, family::bidirectional<>> && req::declares<MinimalBidirectional, family::enumerable<>> && !req::declares<MinimalBidirectional, family::random_access<>>);
    static_assert(req::declares<MinimalRandomAccess, family::random_access<>> && req::declares<MinimalRandomAccess, family::bidirectional<>> && !req::declares<MinimalRandomAccess, family::contiguous<>>);
    static_assert(req::declares<MinimalContiguous, family::contiguous<>> && req::declares<MinimalContiguous, family::random_access<>> && req::declares<MinimalContiguous, family::enumerable<int>>);
    static_assert(req::declares<MinimalSequence, family::sequence<>> && req::declares<MinimalSequence, family::enumerable<>> && !req::declares<MinimalSequence, family::ordered<>>);
    static_assert(req::declares<MinimalOrdered, family::ordered<>> && req::declares<MinimalOrdered, family::sequence<>> && req::declares<MinimalOrdered, family::random_access<>>);
    static_assert(req::declares<MinimalLookup, family::lookup<>> && req::declares<MinimalLookup, family::enumerable<>> && !req::declares<MinimalLookup, family::ordered<>>);
    static_assert(req::declares<MinimalImmutable, family::immutable<>> && req::declares<MinimalImmutable, family::enumerable<int>> && !req::declares<MinimalImmutable, family::sequence<>>);
    // two bases with the alias: ambiguous (a hard error at a use; the
    // probe sees it); a line of the class's own decides
    static_assert(sgcl::detail::ambiguous_families<TwoBases>());
    static_assert(!sgcl::detail::ambiguous_families<TwoBasesOwnLine>() && !sgcl::detail::ambiguous_families<LookAlike>() && !sgcl::detail::ambiguous_families<vector<int>>());
    static_assert(req::declares<TwoBasesOwnLine, family::enumerable<>> && !req::declares<TwoBasesOwnLine, family::contiguous<>>);
    // the adapter is how std enters
    std::vector<int> sv = {3, 1, 2};
    range r(sv.begin(), sv.end());
    static_assert(req::declares<decltype(r), family::contiguous<>> && req::declares<decltype(r), family::sequence<>> && req::declares<decltype(r), family::ordered<>>);
    EXPECT_EQ(odd(r), 2u);
    EXPECT_EQ(largest(r), 3);
    sort_in_place(r);
    EXPECT_TRUE(r.is_sorted() && sv[0] == 1);
    std::list<int> sl = {1, 2};
    range lr(sl.begin(), sl.end());
    static_assert(req::declares<decltype(lr), family::bidirectional<>> && !req::declares<decltype(lr), family::random_access<>> && !HasSort<decltype(lr)>);
    EXPECT_EQ(lr.last_index_of(2), 1u);
}

// Every operation of the enumerable family through the form, on a member
// and on the minimal class
namespace {
    template<class R>
    void every_enumerable_operation(const req::declares<family::enumerable<>> auto& r, const R& expected_elements) {
        auto odd_pred = [](int x) { return x % 2 != 0; };
        EXPECT_EQ(r.find_index(odd_pred), 0u);
        auto found = r.find_if(odd_pred);
        ASSERT_TRUE(found);
        EXPECT_EQ(*found, 3);
        EXPECT_TRUE(r.exists(odd_pred));
        EXPECT_FALSE(r.all(odd_pred));
        EXPECT_EQ(r.count_of(odd_pred), 2u);
        int sum = 0;
        r.for_each([&](int x) { sum += x; });
        EXPECT_EQ(sum, 6);
        EXPECT_TRUE(r.contains(2) && !r.contains(9));
        EXPECT_EQ(r.index_of(2), 1u);
        EXPECT_EQ(r.last_index_of(1), 2u);
        EXPECT_EQ(r.min(), 1);
        EXPECT_EQ(r.max(), 3);
        EXPECT_EQ(r.min([](int a, int b) { return a > b; }), 3);
        EXPECT_EQ(r.max([](int a, int b) { return a > b; }), 1);
        EXPECT_TRUE(std::equal(r.begin(), r.end(), expected_elements.begin(), expected_elements.end()));
    }
}

TEST(Mixin_Tests, EveryOperationOfEnumerableThroughTheForm) {
    std::vector<int> expected = {3, 2, 1};
    every_enumerable_operation(vector<int>{3, 2, 1}, expected);
    every_enumerable_operation(list<int>{3, 2, 1}, expected);
    every_enumerable_operation(forward_list<int>{3, 2, 1}, expected);
    every_enumerable_operation(deque<int>{3, 2, 1}, expected);
    every_enumerable_operation(array<int, 3>{3, 2, 1}, expected);
    every_enumerable_operation(Ring<int>{3, 2, 1}, expected);
    every_enumerable_operation(MinimalEnumerable({3, 2, 1}), expected);
    vector<int> v = {3, 2, 1};
    every_enumerable_operation(v.as_slice(), expected);
    every_enumerable_operation(range(v.begin(), v.end()), expected);
}

// The walks of bidirectional, random_access and contiguous through the
// form: the iterator's category, size(), the elements by position, the
// block
namespace {
    size_t from_the_back(const req::declares<family::bidirectional<>> auto& r) {
        size_t n = 0;
        for (auto it = r.end(); it != r.begin(); --it) {
            ++n;
        }
        return n;
    }

    int by_position(const req::declares<family::random_access<>> auto& r, size_t i) {
        return i < r.size() ? r.begin()[ptrdiff_t(i)] : -1;
    }

    const int* block_of(const req::declares<family::contiguous<>> auto& r) {
        return r.size() ? std::to_address(r.begin()) : nullptr;
    }
}

TEST(Mixin_Tests, TheWalksThroughTheForm) {
    list<int> l = {1, 2, 3};
    EXPECT_EQ(from_the_back(l), 3u);
    EXPECT_EQ(from_the_back(MinimalBidirectional{{1, 2}}), 2u);
    EXPECT_EQ(from_the_back(sorted_set<int>{5, 6}), 2u);
    deque<int> d = {4, 5, 6};
    EXPECT_EQ(by_position(d, 1), 5);
    EXPECT_EQ(by_position(MinimalRandomAccess{{7, 8}}, 1), 8);
    EXPECT_EQ(by_position(flat_set<int>{3, 1}, 0), 1);
    vector<int> v = {9, 8};
    EXPECT_EQ(*block_of(v), 9);
    EXPECT_EQ(*block_of(MinimalContiguous{{6}}), 6);
    EXPECT_EQ(*block_of(v.as_slice()), 9);
    EXPECT_EQ(block_of(vector<int>{}), nullptr);
}

// Every operation of sequence and ordered through the form
namespace {
    void every_sequence_operation(req::declares<family::sequence<>> auto& r) {
        r.fill(1);
        for (int x : r) {
            EXPECT_EQ(x, 1);
        }
        auto it = r.begin();
        *it = 2;
        r.reverse();
        EXPECT_EQ(*r.begin(), 1);
    }

    void every_ordered_operation(req::declares<family::ordered<>> auto& r) requires req::declares<decltype(r), family::sequence<>> && req::declares<decltype(r), family::random_access<>> {
        EXPECT_FALSE(r.is_sorted());
        r.sort();
        EXPECT_TRUE(r.is_sorted() && r.binary_search(2) && r.sorted_index_of(3) == 2u && !r.binary_search(9));
        EXPECT_EQ(r.sorted_index_of(9), npos);
        EXPECT_EQ(*r.lower_bound(2), 2);
        EXPECT_EQ(*r.upper_bound(2), 3);
        auto greater = [](int a, int b) { return a > b; };
        r.sort(greater);
        EXPECT_TRUE(r.is_sorted(greater) && r.binary_search(1, greater) && r.sorted_index_of(3, greater) == 0u);
        EXPECT_EQ(*r.lower_bound(2, greater), 2);
        EXPECT_EQ(*r.upper_bound(2, greater), 1);
        r.sort_by([](int x) { return -x; });
        EXPECT_EQ(*r.begin(), 3);
        r.stable_sort();
        EXPECT_EQ(*r.begin(), 1);
        r.stable_sort(greater);
        EXPECT_EQ(*r.begin(), 3);
        const auto& c = r;
        EXPECT_EQ(*c.lower_bound(2, greater), 2);
        EXPECT_EQ(*c.upper_bound(2, greater), 1);
    }
}

TEST(Mixin_Tests, EveryOperationOfSequenceAndOrderedThroughTheForm) {
    vector<int> v = {3, 1, 2};
    every_sequence_operation(v);
    list<int> l = {3, 1, 2};
    every_sequence_operation(l);
    MinimalSequence ms({3, 1, 2});
    every_sequence_operation(ms);
    Ring<int> ring = {3, 1, 2};
    every_sequence_operation(ring);
    vector<int> w = {3, 1, 2};
    every_ordered_operation(w);
    deque<int> d = {3, 1, 2};
    every_ordered_operation(d);
    array<int, 3> a = {3, 1, 2};
    every_ordered_operation(a);
    MinimalOrdered mo({3, 1, 2});
    every_ordered_operation(mo);
    Ring<int> ring2 = {3, 1, 2};
    every_ordered_operation(ring2);
    slice<int> s = w.as_slice();
    w = {3, 1, 2};
    every_ordered_operation(s);
}

// Every operation of lookup through the form
namespace {
    void every_lookup_operation(req::declares<family::lookup<>> auto& m) {
        EXPECT_EQ(*m.get(1), "one");
        EXPECT_FALSE(m.get(3));
        EXPECT_EQ(*m.try_get(2), "two");
        EXPECT_EQ(m.try_get(3), nullptr);
        EXPECT_EQ(m.value_or(3, "none"), "none");
        EXPECT_EQ(m.value_or(1, "none"), "one");
        EXPECT_TRUE(m.contains_key(2) && !m.contains_key(3));
        EXPECT_TRUE(has_key(m, 1));
        int keys = 0;
        for (int k : m.keys()) {
            keys += k;
        }
        EXPECT_EQ(keys, 3);
        size_t letters = 0;
        for (const auto& v : m.values()) {
            letters += v.size();
        }
        EXPECT_EQ(letters, 6u);
        const auto& c = m;
        EXPECT_EQ(*c.try_get(1), "one");
        EXPECT_EQ(c.values().size(), 2u);
    }
}

TEST(Mixin_Tests, EveryOperationOfLookupThroughTheForm) {
    sorted_map<int, std::string> sm = {{1, "one"}, {2, "two"}};
    every_lookup_operation(sm);
    map<int, std::string> hm = {{1, "one"}, {2, "two"}};
    every_lookup_operation(hm);
    ordered_map<int, std::string> om = {{1, "one"}, {2, "two"}};
    every_lookup_operation(om);
    flat_map<int, std::string> fm = {{1, "one"}, {2, "two"}};
    every_lookup_operation(fm);
    MinimalLookup ml({{1, "one"}, {2, "two"}});
    every_lookup_operation(ml);
    immutable::map<int, std::string> imm = immutable::map<int, std::string>().insert(1, "one").insert(2, "two");
    every_lookup_operation(imm);
}

// immutable through the form: a member kept and compared with a version
TEST(Mixin_Tests, ImmutableThroughTheForm) {
    auto sum_of = [](const req::declares<family::immutable<>> auto& r) {
        int s = 0;
        for (int x : r) {
            s += x;
        }
        return s;
    };
    immutable::vector<int> iv = immutable::vector<int>().push_back(1).push_back(2);
    EXPECT_EQ(sum_of(iv), 3);
    EXPECT_EQ(sum_of(iv.push_back(3)), 6);
    EXPECT_EQ(sum_of(iv), 3);
    MinimalImmutable mi{{4, 5}};
    EXPECT_EQ(sum_of(mi), 9);
    EXPECT_EQ(sum_of(mi.push_back(6)), 15);
    EXPECT_EQ(sum_of(mi), 9);
}

TEST(Mixin_Tests, AConceptOfAValueIsStructuralToo) {
    static_assert(req::equatable<int> && req::comparable<int> && req::comparable<double>);
    static_assert(req::equatable<std::string> && req::comparable<std::string> && req::comparable<std::pair<int, int>>);
    static_assert(req::equatable<string> && req::comparable<string> && req::comparable<vector<int>> && req::equatable<std::vector<int>>);
    static_assert(!req::equatable<Plain> && !req::comparable<Plain>);
    static_assert(!req::equatable<LessOnly> && req::comparable<LessOnly>);   // as the standard containers order: < alone
    static_assert(req::comparable<Int>);   // the test type, by <=>
    static_assert(req::handle<string>);    // the handle protocol, structural (atomic<string>)
}

namespace {
    struct Tree {   // a value whose == compares a container of itself
        int value;
        vector<Tree> children;
        bool operator==(const Tree&) const = default;
    };
}

TEST(Mixin_Tests, AContainerIsEquatableAndComparableOnlyWhenItsElementsAre) {
    // carrying the provider is not enough: its operators exist only for
    // elements that compare, and the concept says what the operators do
    // (mixin::comparable: == and <=>, DESIGN 755)
    static_assert(!req::equatable<vector<Plain>> && !req::comparable<vector<Plain>>);
    static_assert(!req::equatable<list<Plain>> && !req::equatable<sorted_set<Plain, bool (*)(Plain, Plain) noexcept>>);
    static_assert(!req::equatable<slice<const Plain>> && !req::equatable<immutable::vector<Plain>>);
    static_assert(!req::equatable<immutable::list<Plain>> && !req::equatable<immutable::map<int, Plain>>);
    static_assert(req::equatable<immutable::vector<int>> && req::equatable<immutable::map<int, int>>);
    static_assert(!req::equatable<vector<LessOnly>> && req::comparable<vector<LessOnly>>);
    static_assert(req::equatable<vector<int>> && req::comparable<vector<int>> && req::equatable<const vector<int>&>);
    static_assert(req::equatable<vector<vector<int>>> && req::comparable<vector<vector<int>>>);
    static_assert(!req::equatable<vector<vector<Plain>>> && !req::comparable<vector<vector<Plain>>>);
    static_assert(req::equatable<Tree> && req::equatable<vector<Tree>> && !req::comparable<Tree>);
    Tree a{1, {Tree{2, {}}}}, b = a;
    EXPECT_TRUE(a == b);
    b.children[0].value = 3;
    EXPECT_FALSE(a == b);
}

TEST(Mixin_Tests, AMethodExistsOnlyForElementsThatAllowIt) {
    static_assert(HasContains<vector<int>, int> && HasMin<vector<int>> && HasSort<vector<int>>);
    static_assert(!HasContains<vector<Plain>, Plain> && !HasMin<vector<Plain>> && !HasSort<vector<Plain>>);
    // DESIGN 734: a vector of a type without < is a member of ordered (the contract is the walk; whether the elements compare is each method's requires, DESIGN 705 point 4); before, req::ordered was false for it
    static_assert(req::declares<vector<Plain>, family::ordered<>> && req::declares<vector<Plain>, family::enumerable<>> && req::declares<vector<Plain>, family::sequence<>>);
    static_assert(HasMin<vector<LessOnly>> && HasSort<vector<LessOnly>> && !HasContains<vector<LessOnly>, LessOnly>);
    static_assert(!HasSort<immutable::vector<int>> && HasMin<immutable::vector<int>>);   // ordered, not written in place
    static_assert(!HasSort<slice<const int>> && HasSort<slice<int>>);
    vector<Plain> v = {Plain{1}, Plain{2}};
    EXPECT_TRUE(v.exists([](const Plain& p) { return p.a == 2; }));
    EXPECT_EQ(v.find_if([](const Plain& p) { return p.a == 2; })->a, 2);
    EXPECT_EQ(v.min([](const Plain& a, const Plain& b) { return a.a < b.a; }).a, 1);   // a comparator asks nothing
    v.sort([](const Plain& a, const Plain& b) { return a.a > b.a; });
    EXPECT_EQ(v[0].a, 2);
    v.sort_by(&Plain::a);
    EXPECT_EQ(v[0].a, 1);
    vector<LessOnly> lo = {{2}, {1}};
    lo.sort();
    EXPECT_EQ(lo[0].a, 1);
    vector<LessOnly> lo13 = {{1}, {3}};
    EXPECT_TRUE(lo < lo13);   // <=> from < alone, a weak ordering
    static_assert(std::is_same_v<decltype(lo <=> lo), std::weak_ordering>);
}

TEST(Mixin_Tests, TheContainersCompareByTheirProviders) {
    vector<int> a = {1, 2}, b = {1, 3};
    EXPECT_TRUE(a == a && a != b && a < b && (a <=> b) < 0);
    list<int> la = {1, 2}, lb = {1, 3};
    EXPECT_TRUE(la == la && la < lb);
    deque<int> da = {1, 2}, db = {1, 2}, dc = {2};
    EXPECT_TRUE(da == db && da < dc);
    forward_list<int> fa = {1, 2, 3}, fb = {1, 2};
    EXPECT_TRUE(fa != fb && fb < fa);
    sorted_set<int> sa = {1, 2}, sb = {1, 3}, sc = {2, 1};
    EXPECT_TRUE(sa == sc && sa < sb);
    sorted_map<int, int> ma = {{1, 1}}, mb = {{1, 2}}, mc = {{1, 1}};
    EXPECT_TRUE(ma < mb && ma == mc);
    slice<const int> s = a.as_slice(), t = b.as_slice();
    EXPECT_TRUE(s == a.as_slice() && s < t);
    array<int, 2> x = {1, 2}, y = {1, 3}, z = {1, 2};
    EXPECT_TRUE(x < y && x == z);
    Ring<int> r1 = {1, 2}, r2 = {1, 3};
    EXPECT_TRUE(r1 == r1 && r1 < r2);
}

TEST(Mixin_Tests, AContainerHidesTheProviderWithABetterAnswer) {
    sorted_set<int> s = {3, 1, 2};
    EXPECT_EQ(s.min(), 1);   // *begin(), not a walk
    EXPECT_EQ(s.max(), 3);
    EXPECT_TRUE(s.contains(2));   // by the key
    EXPECT_FALSE(s.contains(9));
    EXPECT_EQ(s.count_of([](int x) { return x > 1; }), 2u);   // the provider's, no better answer
    EXPECT_EQ(s.index_of(3), 2u);   // the position in the order
    sorted_map<int, std::string> m = {{2, "b"}, {1, "a"}};
    EXPECT_EQ(m.min().first, 1);
    EXPECT_TRUE(m.contains(1) && !m.contains(3));
    EXPECT_TRUE(m.exists([](const auto& kv) { return kv.second == "b"; }));
    set<int> us = {1, 2};
    EXPECT_TRUE(us.contains(1) && us.all([](int x) { return x > 0; }));
    immutable::set<int> is = immutable::set<int>().insert(1).insert(2);
    EXPECT_TRUE(is.contains(2) && is.exists([](int x) { return x == 1; }));
}

TEST(Mixin_Tests, LookupOnEveryMap) {
    sorted_map<int, std::string> m = {{1, "one"}, {2, "two"}};
    *m.try_get(1) = "uno";
    EXPECT_EQ(m.at(1), "uno");
    sorted_multimap<int, int> mm = {{1, 10}, {1, 11}, {2, 20}};
    int sum = 0;
    for (int v : mm.values_of(1)) {
        sum += v;
    }
    EXPECT_EQ(sum, 21);
    EXPECT_EQ(*mm.get(2), 20);
    map<std::string, int> um = {{"a", 1}};
    EXPECT_EQ(um.get("a"), 1);
    ordered_map<int, int> om = {{5, 50}};
    EXPECT_EQ(om.value_or(6, -1), -1);
    // the immutable map: find gives a pointer, not an iterator; the provider tells the two apart
    immutable::map<int, std::string> imm = immutable::map<int, std::string>().insert(1, "one").insert(2, "two");
    static_assert(req::declares<decltype(imm), family::lookup<>> && !req::declares<immutable::set<int>, family::lookup<>>);
    EXPECT_EQ(*imm.get(1), "one");
    EXPECT_FALSE(imm.get(3));
    EXPECT_EQ(*imm.try_get(2), "two");
    EXPECT_EQ(imm.value_or(3, "none"), "none");
    EXPECT_TRUE(imm.contains_key(2) && has_key(imm, 1));
    int ikeys = 0;
    for (int k : imm.keys()) {
        ikeys += k;
    }
    EXPECT_EQ(ikeys, 3);
    static_assert(!HasValuesOf<decltype(imm)> && HasValuesOf<sorted_multimap<int, int>>);   // no equal_range: no values_of
}

TEST(Mixin_Tests, TheOrderOfARange) {
    vector<int> v = {3, 1, 2};
    EXPECT_FALSE(v.is_sorted());
    v.sort();
    EXPECT_TRUE(v.is_sorted() && v.binary_search(2) && v.sorted_index_of(3) == 2u && !v.binary_search(9));
    EXPECT_EQ(*v.lower_bound(2), 2);
    EXPECT_EQ(*v.upper_bound(2), 3);
    v.stable_sort([](int a, int b) { return a > b; });
    EXPECT_EQ(v[0], 3);
    EXPECT_TRUE(v.is_sorted([](int a, int b) { return a > b; }));
    immutable::vector<int> iv = immutable::vector<int>().push_back(1).push_back(2);
    EXPECT_TRUE(iv.is_sorted() && iv.binary_search(2) && iv.max() == 2);
    immutable::list<int> il = {1, 2, 3};
    EXPECT_TRUE(il.is_sorted() && il.min() == 1 && il.contains(3) && il.index_of(2) == 1u);
    EXPECT_EQ(range(5).max(), 4);   // a value, the counter's
    EXPECT_TRUE(range(5).contains(3) && range(5).is_sorted() && range(5).binary_search(4));
    array<int, 3> a = {3, 1, 2};
    a.sort();
    EXPECT_TRUE(a.is_sorted() && a.binary_search(2));
    constexpr array<int, 2> ca = {1, 2};
    static_assert(ca.contains(2) && ca.min() == 1 && ca.is_sorted() && ca.find_if([](int x) { return x > 1; }) != nullptr);
    slice<int> s = v.as_slice(1);
    s.sort();
    EXPECT_TRUE(s.is_sorted() && v[1] == 1);
    string_slice t = string("cab").as_slice();
    EXPECT_TRUE(t.contains('a') && t.contains("ab") && !t.contains("x") && t.min() == 'a' && !t.is_sorted());
}

TEST(Mixin_Tests, TheProvidersHaveNoStateAndTheDeclarationNoRoom) {
    static_assert(std::is_empty_v<mixin::container_ops<Ring<int>, int>> && std::is_empty_v<mixin::lookup<sorted_map<int, int>>> && std::is_empty_v<mixin::comparable<vector<int>, int>>);
    static_assert(sizeof(Ring<int>) == sizeof(std::vector<int>));
    static_assert(sizeof(slice<int>) == 3 * sizeof(void*));
    static_assert(sizeof(vector<int>) == 3 * sizeof(void*));
    static_assert(sizeof(MinimalContiguous) == sizeof(std::vector<int>) && sizeof(MinimalEnumerable) == sizeof(std::list<int>));
    static_assert(std::is_default_constructible_v<mixin::container_ops<Ring<int>, int>> && !std::is_copy_constructible_v<mixin::container_ops<Ring<int>, int>>);   // the default constructor public (a program's aggregate), the copy protected: never taken by value (DESIGN 731)
}

// find_if on a range whose iterator gives values (range(n), runes) has
// no element to point to: it gives the value found, in an optional, which
// is tested and read in one if as the pointer is
TEST(Mixin_Tests, FindIfOnARangeOfValuesGivesTheValue) {
    auto seven = range(10).find_if([](int x) { return x > 6; });
    static_assert(std::is_same_v<decltype(seven), optional<int>>);
    ASSERT_TRUE(seven);
    EXPECT_EQ(*seven, 7);
    EXPECT_FALSE(range(3).find_if([](int x) { return x > 5; }));
    const auto counter = range(2, 6);
    EXPECT_EQ(counter.find_if([](int x) { return x % 2 == 1; }), optional<int>(3));
    auto l = string("żółw").runes().find_if([](char32_t c) { return c > 0x7F && c != U'ż'; });
    static_assert(std::is_same_v<decltype(l), optional<char32_t>>);
    EXPECT_EQ(l, optional<char32_t>(U'ó'));
    vector<int> v = {1, 2};
    static_assert(std::is_same_v<decltype(v.find_if([](int) { return true; })), int*>);   // elements: a pointer, as before
}

namespace {
    template<class A, class W>
    concept ConvertsToItsWord = std::is_convertible_v<const A&, W>;
}

// Nothing public takes or gives a detail type: the null that skips the
// thread's registration and the slice of memory outside its owner are the
// library's own constructors; an atomic of a handle does not convert to
// its word; a frame's word and the counting iterator have public names
TEST(Mixin_Tests, NoDetailTypeInThePublicSurface) {
    EXPECT_FALSE((std::is_constructible_v<tracked_ptr<int>, std::nullptr_t, detail::unregistered_t>));
    EXPECT_FALSE((std::is_constructible_v<slice<const byte>, const tracked_ptr<const void>&, const byte*, const byte*, detail::OutsideOwner>));
    using Word = tracked_ptr<detail::HandleStateOf<string>>;
    EXPECT_FALSE((ConvertsToItsWord<atomic<string>, Word>));
    EXPECT_FALSE((ConvertsToItsWord<atomic_ref<string>, Word>));
    static_assert(std::is_same_v<decltype(managed_frame::self), tracked_ptr<managed_frame::word>>);
    static_assert(std::is_same_v<decltype(range(3)), range<counting_iterator<int>>>);
    atomic<string> text("a");   // what the atomic gives is the handle
    string read = text;
    EXPECT_EQ(read, "a");
    EXPECT_TRUE(text.is_lock_free() && atomic<string>::is_always_lock_free);
    text.notify_all();
}

// mixin::lookup's results, named by trailing types (MIXINS 6: no deduced
// return types; DESIGN 1025): each member's type, on the minimal class, a
// hash map, a sorted one and a flat one (whose _value_of gives the pointer)
namespace {
    template<class M, bool ProviderViews = true>
    constexpr bool lookup_results() {
        using V = typename M::mapped_type;
        static_assert(std::is_same_v<decltype(std::declval<const M&>().get(1)), optional<V>>);
        static_assert(std::is_same_v<decltype(std::declval<M&>().try_get(1)), V*>);
        static_assert(std::is_same_v<decltype(std::declval<const M&>().try_get(1)), const V*>);
        static_assert(std::is_same_v<decltype(std::declval<const M&>().value_or(1, V())), V>);
        if constexpr (ProviderViews) {   // a flat map gives its own keys() and values(), its containers
            static_assert(std::is_same_v<decltype(std::declval<const M&>().keys()), decltype(std::views::keys(std::declval<const M&>()))>);
            static_assert(std::is_same_v<decltype(std::declval<M&>().values()), decltype(std::views::values(std::declval<M&>()))>);
            static_assert(std::is_same_v<decltype(std::declval<const M&>().values()), decltype(std::views::values(std::declval<const M&>()))>);
        }
        return true;
    }

    template<class M>
    constexpr bool values_of_result() {
        using Range = decltype(std::declval<M&>().equal_range(1));
        using ConstRange = decltype(std::declval<const M&>().equal_range(1));
        static_assert(std::is_same_v<decltype(std::declval<M&>().values_of(1)),
                                     decltype(std::ranges::subrange(std::declval<Range>().first, std::declval<Range>().second) | std::views::values)>);
        static_assert(std::is_same_v<decltype(std::declval<const M&>().values_of(1)),
                                     decltype(std::ranges::subrange(std::declval<ConstRange>().first, std::declval<ConstRange>().second) | std::views::values)>);
        return true;
    }
}

TEST(Mixin_Tests, TheResultsOfLookupByName) {
    static_assert(lookup_results<MinimalLookup>());
    static_assert(lookup_results<map<int, std::string>>());
    static_assert(lookup_results<ordered_map<int, int>>());
    static_assert(lookup_results<sorted_map<int, std::string>>());
    static_assert(lookup_results<flat_map<int, int>, false>());
    static_assert(values_of_result<multimap<int, int>>());
    static_assert(values_of_result<sorted_multimap<int, std::string>>());
    static_assert(!HasValuesOf<MinimalLookup>);   // no equal_range: no values_of
    MinimalLookup m({{1, "one"}});
    ASSERT_NE(m.try_get(1), nullptr);
    EXPECT_EQ(*m.try_get(1), "one");
    EXPECT_EQ(m.get(2), nullopt);
    EXPECT_EQ(m.value_or(2, "none"), "none");
}
