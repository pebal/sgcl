//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The container families after DESIGN 755 (package families-containers,
// MIXINS.md §6, §7, §9): one provider of the ladder, mixin::container_ops<D, T>,
// and the operators of mixin::comparable<D, T> in the DESIGN 674 form — a
// container of a type without comparison exists and only its comparison does
// not compile, the category of <=> is the element's, a class's own operator
// wins, a defaulted comparison of a program's class works beside the
// providers, a class derived from a container gains no operator; the order
// of char as unsigned char everywhere the library orders (sgcl::less, RULES §5,
// DESIGN 719, 725); the kinds of begin(): begin<char32_t>() over the code
// points, bidirectional (DESIGN 716); every operation of every container
// family through the form on members not covered by tests/core/mixin.cpp and
// on minimal classes; the boundaries of the new and changed methods.
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/concurrent/priority_queue.h>
#include <sgcl/concurrent/sorted_map.h>
#include <sgcl/concurrent/sorted_set.h>
#include <sgcl/immutable.h>
#include <tests/core/sorted_questions.h>
#include <tests/types.h>

#include <algorithm>
#include <array>
#include <climits>
#include <compare>
#include <concepts>
#include <cstring>
#include <deque>
#include <functional>
#include <list>
#include <random>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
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

    // Counts the element comparisons
    struct Compared {
        static inline int eq_calls = 0;
        int v = 0;
        friend bool operator==(const Compared& a, const Compared& b) noexcept {
            ++eq_calls;
            return a.v == b.v;
        }
        friend std::strong_ordering operator<=>(const Compared& a, const Compared& b) noexcept { return a.v <=> b.v; }
    };

    // A value that holds a container of itself: its defaulted <=> declares
    // its category, as with std (MIXINS §7)
    struct Tree {
        int value = 0;
        vector<Tree> children;
        bool operator==(const Tree&) const = default;
        std::strong_ordering operator<=>(const Tree&) const = default;
    };

    // A class of the program's with the two providers, a defaulted == and <=>
    // beside them: the bases compare equal, the fields decide
    struct Point
    : mixin::comparable<Point, int>
    , mixin::container_ops<Point, int> {
        using families = sgcl::families<family::contiguous<int>, family::ordered<int>>;
        int x = 0;
        int y = 0;
        const int* begin() const noexcept { return &x; }
        const int* end() const noexcept { return &y + 1; }
        size_t size() const noexcept { return 2; }
        bool operator==(const Point&) const = default;
        auto operator<=>(const Point&) const = default;
    };

    // A class with its own == (counted) beside the provider's <=>: its own
    // non-template wins the 674 template (immutable::vector's case)
    template<class T>
    class Own
    : public mixin::comparable<Own<T>, T>
    , public mixin::container_ops<Own<T>, T> {
    public:
        using families = sgcl::families<family::random_access<T>, family::ordered<T>>;
        using value_type = T;
        [[maybe_unused]] static inline int own_eq_calls = 0;   // read for Own<int> alone; -Wunused-but-set-variable for the other instantiations
        Own(std::initializer_list<T> l) : _v(l) {}
        const T* begin() const noexcept { return _v.data(); }
        const T* end() const noexcept { return _v.data() + _v.size(); }
        size_t size() const noexcept { return _v.size(); }
        friend bool operator==(const Own& a, const Own& b) requires req::equatable<T> {
            ++own_eq_calls;
            return a._v == b._v;
        }
    private:
        std::vector<T> _v;
    };

    struct DerivedVector : vector<int> {
        using vector<int>::vector;
    };

    // The minimal classes of the families: the line, the contract and the
    // provider where the family has shared code, nothing else (what a
    // function over the family may call); Bare meets the contract and
    // derives no provider: a member with none of the methods
    class MinimalEnumerable
    : public mixin::container_ops<MinimalEnumerable, int> {
    public:
        using families = sgcl::families<family::enumerable<int>>;
        explicit MinimalEnumerable(std::list<int> l) : v(std::move(l)) {}
        std::list<int>::const_iterator begin() const noexcept { return v.begin(); }
        std::list<int>::const_iterator end() const noexcept { return v.end(); }
    private:
        std::list<int> v;
    };

    class MinimalBidirectional
    : public mixin::container_ops<MinimalBidirectional, int> {
    public:
        using families = sgcl::families<family::bidirectional<int>>;
        explicit MinimalBidirectional(std::list<int> l) : v(std::move(l)) {}
        std::list<int>::const_iterator begin() const noexcept { return v.begin(); }
        std::list<int>::const_iterator end() const noexcept { return v.end(); }
    private:
        std::list<int> v;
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

    // Writable iterators and no family::sequence line: the sorts, fill and
    // reverse do not exist (nominal: the class says what it is)
    struct WritableNotSequence
    : public mixin::container_ops<WritableNotSequence, int> {
        using families = sgcl::families<family::contiguous<int>, family::ordered<int>>;
        std::vector<int> v;
        int* begin() noexcept { return v.data(); }
        int* end() noexcept { return v.data() + v.size(); }
        const int* begin() const noexcept { return v.data(); }
        const int* end() const noexcept { return v.data() + v.size(); }
        size_t size() const noexcept { return v.size(); }
    };

    struct Bare {
        using families = sgcl::families<family::contiguous<int>, family::sequence<int>, family::ordered<int>>;
        std::vector<int> v;
        int* begin() noexcept { return v.data(); }
        int* end() noexcept { return v.data() + v.size(); }
        const int* begin() const noexcept { return v.data(); }
        const int* end() const noexcept { return v.data() + v.size(); }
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
        bool operator==(const MinimalLookup&) const = default;   // beside mixin::lookup: the base compares equal
    };

    // A program's adapter and weak container with a defaulted ==: the
    // empty-provider pair of lookup, container_adapter and weak_container
    struct AdapterWithDefaultedEq
    : public mixin::container_adapter<AdapterWithDefaultedEq> {
        friend class mixin::container_adapter<AdapterWithDefaultedEq>;
        using container_type = std::vector<int>;
        using value_type = int;
        using size_type = size_t;
        using families = sgcl::families<family::container_adapter<int>>;
        void push(const int& v) { c.push_back(v); }
        void pop() { c.pop_back(); }
        bool operator==(const AdapterWithDefaultedEq&) const = default;
    protected:
        container_type c;
    };

    // Aggregates of the program's over the three providers that keep no
    // check: no constructor of their own, the provider's base initialized
    // with braces (`x{}`, `x{{}, …}`), which asks for its default
    // constructor and its destructor where the aggregate is made (DESIGN
    // 731, MIXINS.md §6)
    struct BracedAdapter
    : public mixin::container_adapter<BracedAdapter> {
        using value_type = int;
        using size_type = size_t;
        std::vector<int> c;   // public: the aggregate's member, read by the provider's empty() and size()
    };

    struct BracedLookup
    : public mixin::lookup<BracedLookup> {
        using key_type = int;
        using mapped_type = int;
        using value_type = std::pair<const int, int>;
        std::vector<value_type> v;
        std::vector<value_type>::const_iterator begin() const noexcept { return v.begin(); }
        std::vector<value_type>::const_iterator end() const noexcept { return v.end(); }
        std::vector<value_type>::const_iterator find(int k) const noexcept { return std::find_if(v.begin(), v.end(), [k](const value_type& p) { return p.first == k; }); }
    };

    struct BracedWeak
    : public mixin::weak_container<BracedWeak> {
        using key_pointer = tracked_ptr<int>;
        tracked_ptr<int> held;
        size_t count(const key_pointer& p) const noexcept { return p && p == held ? 1 : 0; }
    };

    template<class T>
    concept BracedEmpty = requires { T{}; };
    template<class T, class... A>
    concept BracedAfterBase = requires(A&&... a) { T{{}, std::forward<A>(a)...}; };

    template<class A, class B = A>
    concept Eq = requires(const A& a, const B& b) { { a == b } -> std::convertible_to<bool>; };
    template<class A, class B = A>
    concept Ord = requires(const A& a, const B& b) { a <=> b; };
    template<class R, class... A>
    concept HasContains = requires(const R& r, A... a) { r.contains(a...); };
    template<class R>
    concept HasMin = requires(const R& r) { r.min(); };
    template<class R>
    concept HasSort = requires(R& r) { r.sort(); };
    template<class R>
    concept HasFill = requires(R& r) { r.fill(1); };
    template<class R>
    concept HasReverse = requires(R& r) { r.reverse(); };
    template<class R, class K>
    concept HasBeginOf = requires(const R& r) { r.template begin<K>(); r.template end<K>(); };
    template<class L>
    concept Transparent = requires { typename L::is_transparent; };

    template<class C>
    using Category = decltype(std::declval<const C&>() <=> std::declval<const C&>());

    // The model of the library's order of char: unsigned bytes
    std::strong_ordering model_order(std::string_view a, std::string_view b) {
        return std::lexicographical_compare_three_way(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return static_cast<unsigned char>(x) <=> static_cast<unsigned char>(y); });
    }

    size_t count_of_range(auto&& r) {
        size_t n = 0;
        for (auto it = r.begin(); it != r.end(); ++it) {
            ++n;
        }
        return n;
    }

    std::vector<char> model_sorted(std::vector<char> v) {
        std::sort(v.begin(), v.end(), [](char x, char y) { return static_cast<unsigned char>(x) < static_cast<unsigned char>(y); });
        return v;
    }
}

// ---- membership (the kinds, the implications) after the package

TEST(FamiliesContainers_Tests, WhatChangedInTheDeclarations) {
    static_assert(req::declares<runes, family::bidirectional<char32_t>> && req::declares<runes, family::enumerable<char32_t>> && !req::declares<runes, family::random_access<>>);
    static_assert(req::declares<string, family::contiguous<char>> && req::declares<string, family::text> && !req::declares<string, family::bidirectional<char32_t>> && !req::declares<string, family::enumerable<char32_t>>);
    static_assert(req::declares<string_slice, family::contiguous<char>> && !req::declares<string_slice, family::enumerable<char32_t>>);
    static_assert(std::is_same_v<std::ranges::iterator_t<string>, const char*> && std::is_same_v<std::ranges::iterator_t<string_slice>, const char*>);
    static_assert(std::ranges::contiguous_range<string> && std::ranges::contiguous_range<string_slice> && std::ranges::contiguous_range<u8string>);
    // The operators of mixin::comparable are constexpr (RULES 4 "Forms"): a comparison of two
    // arrays known at compile time is a constant, as it was before the provider was rewritten
    static_assert(array<int, 2>{1, 2} == array<int, 2>{1, 2} && !(array<int, 2>{1, 2} == array<int, 2>{1, 3}));
    static_assert((array<int, 2>{1, 2} <=> array<int, 2>{1, 3}) == std::strong_ordering::less);
    static_assert(std::bidirectional_iterator<runes::iterator> && std::ranges::bidirectional_range<runes>);
    // the minimal classes: the line and the contract, with or without the provider
    static_assert(req::declares<MinimalEnumerable, family::enumerable<>> && !req::declares<MinimalEnumerable, family::bidirectional<>>);
    static_assert(req::declares<MinimalBidirectional, family::bidirectional<>> && req::declares<MinimalBidirectional, family::enumerable<int>>);
    static_assert(req::declares<MinimalSequence, family::sequence<>> && !req::declares<MinimalSequence, family::ordered<>>);
    static_assert(req::declares<MinimalOrdered, family::ordered<>> && req::declares<MinimalOrdered, family::sequence<>> && req::declares<MinimalOrdered, family::random_access<>>);
    static_assert(req::declares<Bare, family::contiguous<>> && req::declares<Bare, family::sequence<>> && req::declares<Bare, family::ordered<>>);
    static_assert(req::declares<WritableNotSequence, family::contiguous<>> && !req::declares<WritableNotSequence, family::sequence<>>);
    static_assert(req::declares<Point, family::contiguous<int>> && req::declares<Own<int>, family::random_access<int>>);
    // a member without the provider has none of the provider's methods: the
    // contract is the walk, the methods are the provider's
    static_assert(!HasContains<Bare, int> && !HasMin<Bare> && !HasSort<Bare> && !HasFill<Bare>);
    static_assert(HasContains<MinimalEnumerable, int> && HasMin<MinimalEnumerable> && !HasSort<MinimalEnumerable> && !HasFill<MinimalEnumerable>);
    // the sorts, fill and reverse are nominal: writable iterators alone give none
    static_assert(!HasSort<WritableNotSequence> && !HasFill<WritableNotSequence> && !HasReverse<WritableNotSequence> && HasMin<WritableNotSequence>);
    static_assert(HasSort<MinimalOrdered> && HasFill<MinimalOrdered> && HasReverse<MinimalOrdered>);
    static_assert(HasFill<MinimalSequence> && HasReverse<MinimalSequence> && !HasSort<MinimalSequence>);   // a list: no random access
    static_assert(!HasSort<slice<const int>> && HasSort<slice<int>> && !HasFill<slice<const int>> && HasFill<slice<int>>);
    static_assert(!HasSort<immutable::vector<int>> && HasMin<immutable::vector<int>> && !HasFill<immutable::vector<int>>);
    static_assert(!HasSort<range<counting_iterator<int>>> && HasSort<range<int*>>);
}

// ---- the operators (MIXINS §7, §9; DESIGN 674, 705, 755)

TEST(FamiliesContainers_Tests, AContainerOfATypeWithoutComparisonExistsAndOnlyItsComparisonDoesNot) {
    static_assert(Eq<vector<int>> && Ord<vector<int>> && std::equality_comparable<vector<int>> && std::three_way_comparable<vector<int>>);
    static_assert(!Eq<vector<Plain>> && !Ord<vector<Plain>> && !req::equatable<vector<Plain>> && !req::comparable<vector<Plain>>);
    static_assert(!Eq<list<Plain>> && !Ord<deque<Plain>> && !Eq<array<Plain, 2>> && !Ord<slice<const Plain>> && !Eq<sorted_set<Plain, bool (*)(const Plain&, const Plain&) noexcept>>);
    static_assert(!Eq<immutable::vector<Plain>> && !Ord<immutable::vector<Plain>> && !Eq<immutable::list<Plain>>);
    static_assert(!Eq<vector<LessOnly>> && Ord<vector<LessOnly>> && !req::equatable<vector<LessOnly>> && req::comparable<vector<LessOnly>>);
    static_assert(req::equatable<vector<vector<int>>> && req::comparable<vector<vector<int>>> && !req::equatable<vector<vector<Plain>>>);
    vector<Plain> v = {Plain{1}, Plain{2}};   // the container exists and works
    EXPECT_EQ(v.size(), 2u);
    EXPECT_EQ(v.find_if([](const Plain& p) { return p.a == 2; })->a, 2);
    EXPECT_EQ(v.min([](const Plain& a, const Plain& b) { return a.a < b.a; }).a, 1);
    v.sort([](const Plain& a, const Plain& b) { return a.a > b.a; });
    EXPECT_EQ(v[0].a, 2);
}

TEST(FamiliesContainers_Tests, TheCategoryOfThreeWayIsTheElements) {
    static_assert(std::is_same_v<Category<vector<int>>, std::strong_ordering>);
    static_assert(std::is_same_v<Category<deque<int>>, std::strong_ordering> && std::is_same_v<Category<list<int>>, std::strong_ordering>);
    static_assert(std::is_same_v<Category<vector<double>>, std::partial_ordering>);
    static_assert(std::is_same_v<Category<vector<LessOnly>>, std::weak_ordering>);   // < alone: synth-three-way, as std
    static_assert(std::is_same_v<Category<vector<char>>, std::strong_ordering> && std::is_same_v<Category<slice<const int>>, std::strong_ordering>);
    static_assert(std::is_same_v<Category<vector<std::string>>, std::strong_ordering> && std::is_same_v<Category<sorted_map<int, double>>, std::partial_ordering>);
    static_assert(std::is_same_v<Category<immutable::vector<double>>, std::partial_ordering> && std::is_same_v<Category<Own<LessOnly>>, std::weak_ordering>);
    vector<double> a = {1.0, std::numeric_limits<double>::quiet_NaN()}, b = {1.0, 2.0};
    EXPECT_TRUE((a <=> b) == std::partial_ordering::unordered);
    EXPECT_FALSE(a < b || a > b || a == b);
    vector<LessOnly> lo = {{2}, {1}}, hi = {{2}, {3}};
    EXPECT_TRUE(lo < hi && (lo <=> hi) == std::weak_ordering::less && (lo <=> lo) == std::weak_ordering::equivalent);
    vector<int> x = {1, 2}, y = {1, 3}, z = {1, 2};
    EXPECT_TRUE(x == z && x != y && x < y && x <= z && y > x && (x <=> y) == std::strong_ordering::less);
}

TEST(FamiliesContainers_Tests, ATypeThatHoldsAContainerOfItselfDeclaresItsCategory) {
    static_assert(Eq<Tree> && req::equatable<vector<Tree>>);
    Tree a{1, {Tree{2, {}}}}, b = a;
    EXPECT_TRUE(a == b);
    b.children[0].value = 3;
    EXPECT_FALSE(a == b);
#if defined(__clang__)
    // The <=> through the container: the category computed from the type
    // (detail::ThreeWayResult), so the first odr-use of Tree's defaulted <=>
    // is not inside the operator's return type; clang accepts it where
    // libc++'s own std::vector<Tree> does not (the probe of the sketch),
    // g++-16 refuses the constraint's satisfaction as self-dependent
    // ("satisfaction of atomic constraint ... depends on itself") — a matter
    // of the platform matrix (DESIGN 755)
    static_assert(Ord<Tree> && std::is_same_v<Category<vector<Tree>>, std::strong_ordering>);
    EXPECT_TRUE(a < b);
    EXPECT_TRUE((a.children <=> b.children) == std::strong_ordering::less);
    EXPECT_TRUE((vector<Tree>{a} <=> vector<Tree>{a}) == std::strong_ordering::equal);
#endif
}

TEST(FamiliesContainers_Tests, ADefaultedComparisonWorksBesideTheProviders) {
    static_assert(Eq<Point> && Ord<Point>);
    Point p{{}, {}, 1, 2}, q{{}, {}, 1, 3}, r{{}, {}, 1, 2};
    EXPECT_TRUE(p == r && p != q && p < q && (p <=> q) == std::strong_ordering::less && (p <=> r) == std::strong_ordering::equal);
    EXPECT_TRUE(p.contains(2) && p.min() == 1 && p.is_sorted());   // the provider's methods beside the defaulted operators
    // the providers' own types compare equal to themselves alone
    static_assert(Eq<mixin::comparable<Point, int>> && Eq<mixin::container_ops<Point, int>> && Ord<mixin::comparable<Point, int>>);
    static_assert(!Eq<mixin::comparable<Point, int>, mixin::container_ops<Point, int>>);
    static_assert(Eq<mixin::lookup<MinimalLookup>> && Eq<mixin::container_adapter<AdapterWithDefaultedEq>> && Eq<mixin::weak_container<weak_set<Compared>>>);
    MinimalLookup m1({{1, "one"}}), m2({{1, "one"}}), m3({{1, "uno"}});
    EXPECT_TRUE(m1 == m2 && m1 != m3);
    AdapterWithDefaultedEq a1, a2;
    a1.push(1);
    EXPECT_FALSE(a1 == a2);
    a2.push(1);
    EXPECT_TRUE(a1 == a2);
}

TEST(FamiliesContainers_Tests, AClassesOwnOperatorWinsAndADerivedClassGainsNone) {
    Own<int> x = {1, 2}, y = {1, 2}, z = {1, 3};
    Own<int>::own_eq_calls = 0;
    EXPECT_TRUE(x == y && x != z);
    EXPECT_EQ(Own<int>::own_eq_calls, 2);   // its own, the two comparisons
    EXPECT_TRUE(x < z && (x <=> y) == std::strong_ordering::equal);   // the provider's <=>
    static_assert(!Eq<Own<Plain>> && !Ord<Own<Plain>>);
    // immutable::vector's own ==: a version and its copy by the trie, no element compared
    immutable::vector<Compared> iv = immutable::vector<Compared>().push_back(Compared{1}).push_back(Compared{2});
    immutable::vector<Compared> copy = iv;
    Compared::eq_calls = 0;
    EXPECT_TRUE(iv == copy);
    EXPECT_EQ(Compared::eq_calls, 0);
    immutable::vector<Compared> other = immutable::vector<Compared>().push_back(Compared{1}).push_back(Compared{2});
    EXPECT_TRUE(iv == other);
    EXPECT_EQ(Compared::eq_calls, 2);
    EXPECT_TRUE((iv <=> other.push_back(Compared{3})) == std::strong_ordering::less);   // the provider's <=>
    // a class derived from a container: no operator through the base (DESIGN 674)
    static_assert(!Eq<DerivedVector> && !Ord<DerivedVector> && !Eq<DerivedVector, vector<int>> && !Eq<vector<int>, DerivedVector>);
    DerivedVector d = {1, 2};
    EXPECT_TRUE(d.contains(2) && d.min() == 1);   // the methods are there, the operators are not
}

TEST(FamiliesContainers_Tests, TheComparisonsOfEveryContainerPairOfCore) {
    // the same elements in order are equal, the order is lexicographic
    forward_list<int> fa = {1, 2, 3}, fb = {1, 2};
    EXPECT_TRUE(fa != fb && fb < fa && (fa <=> fb) == std::strong_ordering::greater);
    dynamic_array<int> da = {1, 2}, db = {1, 3};
    EXPECT_TRUE(da == da && da < db);
    inplace_vector<int, 4> ia = {1, 2}, ib = {1, 2, 0};
    EXPECT_TRUE(ia < ib && ia != ib);
    sorted_multiset<int> ma = {1, 1, 2}, mb = {1, 2, 2};
    EXPECT_TRUE((ma < mb && ma == sorted_multiset<int>{2, 1, 1}));
    sorted_multimap<int, int> mma = {{1, 1}, {1, 2}}, mmb = {{1, 1}, {1, 3}};
    EXPECT_TRUE(mma < mmb && mma != mmb);
    flat_set<int> fsa = {1, 2}, fsb = {1, 3};
    EXPECT_TRUE((fsa < fsb && fsa == flat_set<int>{2, 1}));
    flat_multiset<int> fma = {1, 1}, fmb = {1, 2};
    EXPECT_TRUE(fma < fmb);
    flat_map<int, int> fla = {{1, 1}}, flb = {{1, 2}};
    EXPECT_TRUE((fla < flb && fla == flat_map<int, int>{{1, 1}}));
    flat_multimap<int, int> flma = {{1, 1}, {1, 1}}, flmb = {{1, 1}, {1, 2}};
    EXPECT_TRUE(flma < flmb);
    immutable::list<int> ila = {1, 2}, ilb = {1, 3};
    EXPECT_TRUE((ila < ilb && ila == immutable::list<int>{1, 2} && ila != ilb));
    std::vector<int> sv = {1, 2}, sw = {1, 3};
    EXPECT_TRUE(range(sv.begin(), sv.end()) < range(sw.begin(), sw.end()) && range(sv.begin(), sv.end()) == range(sv.begin(), sv.end()));
    EXPECT_TRUE(range(3) < range(4) && range(3) == range(3) && (range(0) <=> range(0)) == std::strong_ordering::equal);
    // the hash containers keep their own == and have no <=>
    static_assert(Eq<set<int>> && !Ord<set<int>> && Eq<map<int, int>> && !Ord<map<int, int>> && Eq<ordered_set<int>> && !Ord<ordered_map<int, int>>);
    static_assert(Eq<immutable::set<int>> && !Ord<immutable::set<int>> && Eq<immutable::map<int, int>> && !Ord<immutable::map<int, int>>);
    // a text slice compares as text: the text provider's operators, not the element walk
    string s = "ab", t = "ac";
    EXPECT_TRUE(s.as_slice() == string("ab").as_slice() && s.as_slice() < t.as_slice() && (s.as_slice() <=> t.as_slice()) == std::strong_ordering::less);
    static_assert(std::is_same_v<Category<string_slice>, std::strong_ordering> && std::is_same_v<Category<slice<char>>, std::strong_ordering>);
}

// ---- the order of char: unsigned wherever the library orders (sgcl::less)

TEST(FamiliesContainers_Tests, SgclLessOrdersCharWithoutSignAndTheRestAsStd) {
    static_assert(sgcl::less<char>{}('a', '\xC3') && !sgcl::less<char>{}('\xC3', 'a'));
    static_assert(sgcl::less<>{}('a', '\xC3') && !sgcl::less<>{}('\xC3', 'a') && sgcl::less<>{}(1, 2.5) && !sgcl::less<>{}(2, 1));
    static_assert(std::less<char>{}('\xC3', 'a') == (static_cast<char>(0xC3) < 0));   // the platform's char, the opposite where char is signed
    static_assert(sgcl::less<int>{}(1, 2) && !sgcl::less<int>{}(2, 1) && sgcl::less<std::string>{}("a", "b"));
    static_assert(sgcl::less<signed char>{}(static_cast<signed char>(-1), 1) && !sgcl::less<unsigned char>{}(255, 1));   // only char is special
    static_assert(sgcl::less<char>{}(CHAR_MIN, CHAR_MAX) == (static_cast<unsigned char>(CHAR_MIN) < static_cast<unsigned char>(CHAR_MAX)));
    static_assert(!sgcl::less<char>{}('\0', '\0') && sgcl::less<char>{}('\0', '\x01') && sgcl::less<char>{}('\x7F', '\x80') && sgcl::less<char>{}('\x80', '\xFF'));
    static_assert(Transparent<sgcl::less<void>> && Transparent<sgcl::less<string>> && Transparent<sgcl::less<string_slice>> && !Transparent<sgcl::less<int>> && !Transparent<sgcl::less<char>>);
    static_assert(std::is_empty_v<sgcl::less<int>> && std::is_empty_v<sgcl::less<char>> && std::is_empty_v<sgcl::less<>>);
    static_assert(noexcept(sgcl::less<char>{}('a', 'b')) && noexcept(sgcl::less<>{}(1, 2)));
    // a std algorithm with the library's order
    vector<char> bytes = {'\xFF', 'A', '\x80'};
    std::ranges::sort(bytes, sgcl::less<>{});
    EXPECT_EQ(bytes, (vector<char>{'A', '\x80', '\xFF'}));
    // a map keyed by strings is looked up by a view through the transparent order
    sorted_map<string, int> m = {{"b", 2}, {"a", 1}};
    EXPECT_TRUE(m.contains(string_view("a")) && m.find(std::string_view("b")) != m.end() && !m.contains(string_view("c")));
    static_assert(std::is_same_v<decltype(m)::key_compare, sgcl::less<string>>);
}

TEST(FamiliesContainers_Tests, TheSequencesOrderCharWithoutSign) {
    const std::vector<char> bytes = {'\x00', 'a', '\x7F', '\x80', 'z', '\xC3', '\xFF', 'A'};
    vector<char> v(bytes.begin(), bytes.end());
    deque<char> d(bytes.begin(), bytes.end());
    list<char> l(bytes.begin(), bytes.end());
    array<char, 8> a;
    std::copy(bytes.begin(), bytes.end(), a.begin());
    vector<char> hi = {'\xC3', '\xA9'}, lo = {'a'};
    EXPECT_TRUE(hi > lo && (hi <=> lo) == std::strong_ordering::greater && lo < hi);   // "é" after "a" on every platform
    EXPECT_TRUE((vector<char>{'\x80'} <=> vector<char>{'\x7F'}) == std::strong_ordering::greater);
    EXPECT_TRUE((deque<char>{'\xFF'} > deque<char>{'\x00'}) && (list<char>{'\x80'} > list<char>{'a'}) && (array<char, 1>{'\xFF'} > array<char, 1>{'A'}));
    // a slice of a vector<char> is a text slice: the text's order, bytes unsigned (0xC3 after 'a', 0x00 before it)
    EXPECT_TRUE(hi.as_slice() > lo.as_slice() && v.as_slice() < lo.as_slice() && (hi.as_slice() <=> lo.as_slice()) == std::strong_ordering::greater);
    // min, max, sort, stable_sort, is_sorted and the searches against the model
    EXPECT_EQ(v.min(), '\x00');
    EXPECT_EQ(v.max(), '\xFF');
    EXPECT_EQ(l.min(), '\x00');
    EXPECT_EQ(l.max(), '\xFF');
    EXPECT_EQ(d.max(), '\xFF');
    EXPECT_EQ(a.max(), '\xFF');
    EXPECT_FALSE(v.is_sorted());
    std::vector<char> model = model_sorted(bytes);
    v.sort();
    EXPECT_TRUE(std::equal(v.begin(), v.end(), model.begin(), model.end()) && v.is_sorted());
    d.sort();
    a.sort();
    EXPECT_TRUE(std::equal(d.begin(), d.end(), model.begin(), model.end()) && std::equal(a.begin(), a.end(), model.begin(), model.end()));
    vector<char> w(bytes.begin(), bytes.end());
    w.stable_sort();
    EXPECT_TRUE(std::equal(w.begin(), w.end(), model.begin(), model.end()));
    EXPECT_TRUE(v.binary_search('\xFF') && v.binary_search('\x00') && !v.binary_search('b'));
    EXPECT_EQ(v.sorted_index_of('\x80'), 5u);
    EXPECT_EQ(v.sorted_index_of('\xFF'), 7u);
    EXPECT_EQ(*v.lower_bound('\x80'), '\x80');
    EXPECT_EQ(*v.upper_bound('z'), '\x7F');
    EXPECT_EQ(v.lower_bound('\xFF') - v.begin(), 7);
    EXPECT_EQ(v.upper_bound('\xFF'), v.end());
    v.sort_by([](char c) { return -int(static_cast<unsigned char>(c)); });
    EXPECT_EQ(v[0], '\xFF');
    // slice<char> of the vector: sorted in place, the same order
    vector<char> u(bytes.begin(), bytes.end());
    slice<char> s = u.as_slice();
    s.sort();
    EXPECT_TRUE(std::equal(u.begin(), u.end(), model.begin(), model.end()) && s.is_sorted() && s.min() == '\x00' && s.max() == '\xFF');
    // signed char and unsigned char are what they are
    vector<signed char> sc = {static_cast<signed char>(-1), 1};
    EXPECT_TRUE(sc.is_sorted() && sc.min() == -1);
    vector<unsigned char> uc = {255, 1};
    EXPECT_FALSE(uc.is_sorted());
    // a char inside a pair orders as the pair does (the platform's char, DESIGN 725 point 2)
    vector<pair<char, int>> pairs = {{'\xC3', 0}, {'a', 0}};
    EXPECT_EQ(pairs.is_sorted(), std::less<char>{}('\xC3', 'a'));
}

TEST(FamiliesContainers_Tests, TheTextSlicesAndStringsOrderAsTheModel) {
    const std::vector<std::string> texts = {"", "a", "\x7F", "\x80", "\xC3\xA9", "\xFF", "ab", "a\xFF", "\xC3", "A"};
    for (const auto& x : texts) {
        for (const auto& y : texts) {
            string sx(x), sy(y);
            auto expected = model_order(x, y);
            EXPECT_TRUE((sx <=> sy) == expected) << x.size() << ' ' << y.size();
            EXPECT_TRUE((sx.as_slice() <=> sy.as_slice()) == expected);
            EXPECT_TRUE((sx.as_slice() <=> sy) == expected && (sx <=> sy.as_slice()) == expected);
            EXPECT_EQ(sx.as_slice() == sy.as_slice(), x == y);
            vector<char> vx(x.begin(), x.end()), vy(y.begin(), y.end());
            EXPECT_TRUE((vx <=> vy) == expected);
            EXPECT_TRUE((vx.as_slice() <=> vy.as_slice()) == expected);   // a slice<char>: text too
        }
    }
}

TEST(FamiliesContainers_Tests, TheOrderedContainersOfCharDefaultToTheLibrarysOrder) {
    const std::vector<char> bytes = {'\xC3', 'a', '\xFF', 'A', '\x80', '\x00'};
    std::vector<char> model = model_sorted(bytes);
    sorted_set<char> ss(bytes.begin(), bytes.end());
    EXPECT_TRUE(std::equal(ss.begin(), ss.end(), model.begin(), model.end()));
    EXPECT_EQ(*ss.begin(), '\x00');
    EXPECT_EQ(*ss.rbegin(), '\xFF');
    sorted_multiset<char> sm(bytes.begin(), bytes.end());
    EXPECT_TRUE(std::equal(sm.begin(), sm.end(), model.begin(), model.end()));
    flat_set<char> fs(bytes.begin(), bytes.end());
    EXPECT_TRUE(std::equal(fs.begin(), fs.end(), model.begin(), model.end()));
    flat_multiset<char> fm(bytes.begin(), bytes.end());
    EXPECT_TRUE(std::equal(fm.begin(), fm.end(), model.begin(), model.end()));
    sorted_map<char, int> smap;
    flat_map<char, int> fmap;
    for (char c : bytes) {
        smap.emplace(c, 1);
        fmap.emplace(c, 1);
    }
    EXPECT_TRUE(std::equal(smap.keys().begin(), smap.keys().end(), model.begin(), model.end()));
    EXPECT_TRUE(std::equal(fmap.keys().begin(), fmap.keys().end(), model.begin(), model.end()));
    priority_queue<char> pq(bytes.begin(), bytes.end());
    EXPECT_EQ(pq.top(), '\xFF');   // the greatest first: 0xFF, not 'a'
    pq.pop();
    EXPECT_EQ(pq.top(), '\xC3');
    concurrent::sorted_set<char> cs;
    concurrent::sorted_map<char, int> cm;
    concurrent::priority_queue<char> cq;
    for (char c : bytes) {
        cs.insert(c);
        cm.insert({c, 1});
        cq.push(c);
    }
    EXPECT_TRUE(std::equal(cs.begin(), cs.end(), model.begin(), model.end()));
    std::vector<char> ckeys;
    for (const auto& kv : cm) {
        ckeys.push_back(kv.first);
    }
    EXPECT_EQ(ckeys, model);
    std::vector<char> popped;   // concurrent::priority_queue hands out the least first: the model's order
    for (size_t i = 0; i < bytes.size(); ++i) {
        popped.push_back(cq.pop());
    }
    EXPECT_EQ(popped, model);
    // the types say so
    static_assert(std::is_same_v<sorted_set<char>::key_compare, sgcl::less<char>> && std::is_same_v<flat_map<char, int>::key_compare, sgcl::less<char>>);
    static_assert(std::is_same_v<priority_queue<char>::value_compare, sgcl::less<char>>);
    // a program that asks for std's order gets the platform's char
    sorted_set<char, std::less<char>> platform(bytes.begin(), bytes.end());
    std::vector<char> std_model = bytes;
    std::sort(std_model.begin(), std_model.end());
    EXPECT_TRUE(std::equal(platform.begin(), platform.end(), std_model.begin(), std_model.end()));
    // a comparator of the program's as before
    sorted_set<int, std::greater<int>> down = {1, 3, 2};
    EXPECT_EQ(*down.begin(), 3);
}

// ---- the kinds of begin(): the characters and the code points (DESIGN 716)

namespace {
    // The positions and widths of the code points, walked forward by
    // begin<char32_t>() and backward from end<char32_t>()
    template<class Text>
    std::vector<std::pair<size_t, size_t>> forward_walk(const Text& t) {
        std::vector<std::pair<size_t, size_t>> out;
        for (auto it = t.template begin<char32_t>(); it != t.template end<char32_t>(); ++it) {
            out.emplace_back(it.pos(), it.width());
        }
        return out;
    }

    // two code-point walks give the same code points, positions and widths, step by step
    template<class A, class B>
    bool same_walk(A a, A a_end, B b, B b_end) {
        for (; a != a_end && b != b_end; ++a, ++b) {
            if (*a != *b || a.pos() != b.pos() || a.width() != b.width()) {
                return false;
            }
        }
        return a == a_end && b == b_end;
    }

    template<class Text>
    std::vector<std::pair<size_t, size_t>> backward_walk(const Text& t) {
        std::vector<std::pair<size_t, size_t>> out;
        for (auto it = t.template end<char32_t>(); it != t.template begin<char32_t>();) {
            --it;
            out.emplace_back(it.pos(), it.width());
        }
        std::reverse(out.begin(), out.end());
        return out;
    }

    std::vector<std::pair<size_t, size_t>> decode_walk(std::string_view s) {
        std::vector<std::pair<size_t, size_t>> out;
        for (size_t i = 0; i < s.size();) {
            auto [c, n] = utf8::decode(s, i);
            out.emplace_back(i, n);
            i += n;
        }
        return out;
    }
}

TEST(FamiliesContainers_Tests, BeginOfCodePointsWalksTheTextBothWays) {
    static_assert(HasBeginOf<string, char> && HasBeginOf<string, char32_t> && !HasBeginOf<string, int> && !HasBeginOf<string, char8_t>);
    static_assert(HasBeginOf<string_slice, char> && HasBeginOf<string_slice, char32_t> && HasBeginOf<slice<char>, char32_t> && !HasBeginOf<string_slice, int>);
    static_assert(HasBeginOf<u8string, char8_t> && HasBeginOf<u8string, char32_t> && HasBeginOf<slice<const char8_t>, char32_t>);
    static_assert(HasBeginOf<u16string, char16_t> && !HasBeginOf<u16string, char32_t> && HasBeginOf<u32string, char32_t>);   // one kind: UTF-16 and UTF-32
    static_assert(!HasBeginOf<slice<const int>, char32_t> && !HasBeginOf<vector<char>, char32_t>);   // one kind, not a text
    static_assert(std::is_same_v<decltype(std::declval<const string&>().begin<char32_t>()), runes::iterator>);
    static_assert(std::is_same_v<decltype(std::declval<const string&>().begin<char>()), const char*> && std::is_same_v<decltype(std::declval<const string&>().begin()), const char*>);
    static_assert(std::is_same_v<decltype(std::declval<const slice<char>&>().begin<char>()), char*>);
    // a slice of one kind keeps a plain begin(): its address can be taken
    [[maybe_unused]] slice<int>::iterator (slice<int>::*plain)() const noexcept = &slice<int>::begin;
    string s = "Żółw Łukasz";   // 15 bytes, 11 code points
    EXPECT_EQ(s.size(), 15u);
    EXPECT_EQ(s.runes().count(), 11u);
    EXPECT_EQ(std::ranges::distance(s.begin<char32_t>(), s.end<char32_t>()), 11);
    EXPECT_EQ(*s.begin<char32_t>(), U'Ż');
    auto it = s.end<char32_t>();
    --it;
    EXPECT_EQ(*it, U'z');
    EXPECT_EQ(it.pos(), 14u);
    EXPECT_EQ(it.width(), 1u);
    EXPECT_TRUE(s.begin<char32_t>() == s.runes().begin() && s.end<char32_t>() == s.runes().end());   // runes::iterator's == compares the position
    EXPECT_TRUE(same_walk(s.begin<char32_t>(), s.end<char32_t>(), s.runes().begin(), s.runes().end()));   // and the two walks give the same code points, positions and widths
    EXPECT_EQ(forward_walk(s), backward_walk(s));
    EXPECT_EQ(forward_walk(s), decode_walk(s.as_string_view()));
    EXPECT_EQ(forward_walk(s.as_slice()), forward_walk(s));
    EXPECT_EQ(backward_walk(s.as_slice()), forward_walk(s));
    // the default kind is the bytes, as always
    size_t n = 0;
    for (char c : s) {
        n += c == ' ';
    }
    EXPECT_EQ(n, 1u);
    EXPECT_EQ(s.begin<char>(), s.begin());
    EXPECT_EQ(s.begin<char>(), s.data());
    // a piece with its owner: the byte positions are the piece's
    string_slice piece = s.substr(0, 7);   // "Żółw"
    auto r = piece.begin<char32_t>();
    EXPECT_EQ(r.pos(), 0u);
    EXPECT_EQ((++r).pos(), 2u);
    EXPECT_EQ((++r).pos(), 4u);
    EXPECT_EQ(*r, U'ł');
    EXPECT_EQ(std::ranges::distance(piece.begin<char32_t>(), piece.end<char32_t>()), 4);
    // a 4-byte code point, alone and mixed; one ASCII byte; the empty text
    string emoji = "😀a";
    EXPECT_EQ(forward_walk(emoji), (std::vector<std::pair<size_t, size_t>>{{0, 4}, {4, 1}}));
    EXPECT_EQ(backward_walk(emoji), forward_walk(emoji));
    EXPECT_EQ(*emoji.begin<char32_t>(), U'😀');
    string one = "a";
    EXPECT_EQ(forward_walk(one), (std::vector<std::pair<size_t, size_t>>{{0, 1}}));
    string empty;
    EXPECT_TRUE(empty.begin<char32_t>() == empty.end<char32_t>());
    EXPECT_TRUE(forward_walk(empty).empty() && backward_walk(empty).empty());
    string moved = std::move(one);
    EXPECT_EQ(one.data(), moved.data());   // NOLINT(bugprone-use-after-move): a moved-from string is the same handle (RULES 4, Shape of types): the same bytes, the same walk
    EXPECT_EQ(one.size(), moved.size());
    EXPECT_EQ(forward_walk(one), forward_walk(moved));
    EXPECT_TRUE(moved.begin<char32_t>() != moved.end<char32_t>());
    string_slice none;
    EXPECT_TRUE(none.begin<char32_t>() == none.end<char32_t>());
    // the u8string: the same walk over char8_t
    u8string u8 = u8"Żółw";
    EXPECT_EQ(std::ranges::distance(u8.begin<char32_t>(), u8.end<char32_t>()), 4);
    EXPECT_EQ(*u8.begin<char32_t>(), U'Ż');
    EXPECT_EQ(u8.begin<char8_t>(), u8.data());
}

TEST(FamiliesContainers_Tests, BeginOfCodePointsAgreesBothWaysOnInvalidBytes) {
    // a stray continuation byte, a truncated 3-byte sequence before ASCII,
    // an overlong form, a lead byte at the end, a surrogate: forward and
    // backward visit the same positions with the same widths, each
    // invalid byte one code point
    for (std::string_view bad : {"\x80", "a\x80", "\xE2\x82" "a", "\xC0\x80", "ab\xE2", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xE2\x82\xAC\x82", "\xFF\xFE"}) {
        string s(bad);
        EXPECT_EQ(forward_walk(s), backward_walk(s)) << bad.size();
        EXPECT_EQ(forward_walk(s), decode_walk(bad));
        EXPECT_EQ(size_t(std::ranges::distance(s.begin<char32_t>(), s.end<char32_t>())), utf8::count(bad));
    }
    // exhaustive over every 1-, 2- and 3-byte string of thirteen bytes: ASCII,
    // the ends of the ASCII range, continuation bytes, the leads of 2-, 3-
    // and 4-byte sequences and their continuations, and 0xFF
    const unsigned char alphabet[] = {0x61, 0x7F, 0x80, 0xBF, 0xC2, 0xE2, 0x82, 0xAC, 0xF0, 0x9F, 0x98, 0x80, 0xFF};
    size_t strings = 0;
    std::string buf;
    for (unsigned char a : alphabet) {
        buf.assign(1, char(a));
        for (size_t len = 1; len <= 3; ++len) {
            if (len == 1) {
                string s(buf);
                EXPECT_EQ(forward_walk(s), backward_walk(s));
                EXPECT_EQ(forward_walk(s), decode_walk(buf));
                ++strings;
                continue;
            }
            for (unsigned char b : alphabet) {
                if (len == 2) {
                    buf.assign({char(a), char(b)});
                    string s(buf);
                    EXPECT_EQ(forward_walk(s), backward_walk(s));
                    EXPECT_EQ(forward_walk(s), decode_walk(buf));
                    ++strings;
                    continue;
                }
                for (unsigned char c : alphabet) {
                    buf.assign({char(a), char(b), char(c)});
                    string s(buf);
                    auto f = forward_walk(s);
                    EXPECT_EQ(f, backward_walk(s));
                    EXPECT_EQ(f, decode_walk(buf));
                    EXPECT_EQ(f, forward_walk(s.as_slice()));
                    EXPECT_EQ(f.size(), utf8::count(buf));
                    ++strings;
                }
            }
        }
    }
    EXPECT_EQ(strings, 13u + 13u * 13u + 13u * 13u * 13u);
}

// ---- every operation through the form on the members tests/core/mixin.cpp
// does not reach (the sets and maps, slice, runes, immutable's, the minimal
// classes of this file)

namespace {
    void every_question(const req::declares<family::enumerable<>> auto& r, int expected_sum) {
        int sum = 0;
        r.for_each([&](const auto& x) { sum += int(x); });
        EXPECT_EQ(sum, expected_sum);
        EXPECT_TRUE(r.exists([](const auto& x) { return int(x) == 2; }));
        EXPECT_TRUE(r.all([](const auto& x) { return int(x) > 0; }));
        EXPECT_EQ(r.count_of([](const auto& x) { return int(x) % 2 != 0; }), 2u);
        EXPECT_NE(r.find_index([](const auto& x) { return int(x) == 2; }), npos);
        auto found = r.find_if([](const auto& x) { return int(x) == 3; });
        ASSERT_TRUE(found);
        EXPECT_EQ(int(*found), 3);
        EXPECT_TRUE(r.contains(1) && !r.contains(9));
        EXPECT_NE(r.index_of(3), npos);
        using Element = std::remove_cvref_t<decltype(*r.begin())>;   // the element's own type: a char32_t range and an int literal would compare signs
        EXPECT_EQ(r.last_index_of(Element(9)), npos);
        EXPECT_EQ(r.last_index_of(Element(1)), r.index_of(1));
        EXPECT_EQ(int(r.min()), 1);   // the sets' own min and max (by the key, O(1)) hide the provider's, every overload with them
        EXPECT_EQ(int(r.max()), 3);
    }

    void every_read_only_ordered(const req::declares<family::ordered<>> auto& r) {   // sorted ascending {1, 2, 3}
        EXPECT_TRUE(r.is_sorted() && r.binary_search(2) && !r.binary_search(9));
        EXPECT_TRUE(r.is_sorted([](int a, int b) { return a < b; }) && r.binary_search(2, [](int a, int b) { return a < b; }));
        EXPECT_EQ(r.sorted_index_of(3), 2u);
        EXPECT_EQ(r.sorted_index_of(9), npos);
        EXPECT_EQ(r.sorted_index_of(1, [](int a, int b) { return a < b; }), 0u);
        EXPECT_EQ(*r.lower_bound(2), 2);
        EXPECT_EQ(*r.upper_bound(2), 3);
        EXPECT_EQ(*r.lower_bound(2, [](int a, int b) { return a < b; }), 2);
        EXPECT_EQ(r.upper_bound(3, [](int a, int b) { return a < b; }), r.end());
    }
}

TEST(FamiliesContainers_Tests, EveryQuestionOnTheMembersTheOtherFileDoesNotReach) {
    every_question(sorted_set<int>{3, 1, 2}, 6);
    every_question(sorted_multiset<int>{3, 1, 2}, 6);
    every_question(flat_set<int>{3, 1, 2}, 6);
    every_question(flat_multiset<int>{3, 1, 2}, 6);
    every_question(set<int>{3, 1, 2}, 6);
    every_question(multiset<int>{3, 1, 2}, 6);
    every_question(ordered_set<int>{3, 1, 2}, 6);
    every_question(inplace_vector<int, 4>{3, 1, 2}, 6);
    every_question(dynamic_array<int>{3, 1, 2}, 6);
    vector<int> v = {3, 1, 2};
    every_question(slice<const int>(v.as_slice()), 6);
    every_question(immutable::vector<int>().push_back(3).push_back(1).push_back(2), 6);
    every_question(immutable::list<int>{3, 1, 2}, 6);
    every_question(immutable::set<int>().insert(3).insert(1).insert(2), 6);
    every_question(MinimalBidirectional({3, 1, 2}), 6);
    every_question(string("\x03\x01\x02").runes(), 6);   // the code points as values
    every_question(MinimalOrdered({3, 1, 2}), 6);
    // the maps: the pairs
    sorted_map<int, int> sm = {{3, 30}, {1, 10}, {2, 20}};
    EXPECT_EQ(sm.count_of([](const auto& kv) { return kv.second > 10; }), 2u);
    EXPECT_EQ(sm.min().first, 1);
    EXPECT_TRUE(sm.exists([](const auto& kv) { return kv.first == 2; }) && sm.contains(2) && !sm.contains(9));   // contains by the key: its own
    map<int, int> hm = {{1, 10}};
    EXPECT_TRUE(hm.contains(1) && hm.exists([](const auto& kv) { return kv.second == 10; }) && hm.all([](const auto& kv) { return kv.first == 1; }));
    flat_map<int, int> fm = {{2, 20}, {1, 10}};
    EXPECT_EQ(fm.min().first, 1);
    EXPECT_EQ(fm.find_index([](const auto& kv) { return kv.first == 2; }), 1u);
    immutable::map<int, int> im = immutable::map<int, int>().insert(1, 10).insert(2, 20);
    EXPECT_EQ(im.count_of([](const auto& kv) { return kv.second >= 10; }), 2u);
    EXPECT_TRUE(im.contains(1));
}

TEST(FamiliesContainers_Tests, TheOrderOfAReadOnlyRangeThroughTheForm) {
    every_read_only_ordered(immutable::vector<int>().push_back(1).push_back(2).push_back(3));
    every_read_only_ordered(immutable::list<int>{1, 2, 3});
    vector<int> v = {1, 2, 3};
    every_read_only_ordered(slice<const int>(v.as_slice()));
    every_read_only_ordered(range(1, 4));
    const vector<int> cv = {1, 2, 3};
    every_read_only_ordered(cv);
    every_read_only_ordered(MinimalOrdered({1, 2, 3}));
    every_read_only_ordered(WritableNotSequence{{}, {1, 2, 3}});
}

TEST(FamiliesContainers_Tests, EveryOperationOfLookupOnTheMultimapsAndTheMinimalClass) {
    sorted_multimap<int, std::string> mm = {{1, "one"}, {1, "uno"}, {2, "two"}};
    EXPECT_EQ(*mm.get(1), "one");
    EXPECT_FALSE(mm.get(3));
    EXPECT_EQ(*mm.try_get(2), "two");
    EXPECT_EQ(mm.try_get(3), nullptr);
    EXPECT_EQ(mm.value_or(3, "none"), "none");
    EXPECT_TRUE(mm.contains_key(1) && !mm.contains_key(3));
    size_t letters = 0;
    for (const auto& s : mm.values_of(1)) {
        letters += s.size();
    }
    EXPECT_EQ(letters, 6u);
    const auto& cmm = mm;
    EXPECT_EQ(count_of_range(cmm.values_of(1)), 2u);
    EXPECT_EQ(count_of_range(cmm.keys()), 3u);
    flat_multimap<int, int> fmm = {{1, 10}, {1, 11}};
    int sum = 0;
    for (int x : fmm.values_of(1)) {
        sum += x;
    }
    EXPECT_EQ(sum, 21);
    multimap<int, int> hmm = {{1, 1}, {1, 2}};
    EXPECT_EQ(count_of_range(hmm.values_of(1)), 2u);
    MinimalLookup ml({{1, "one"}, {2, "two"}});
    EXPECT_EQ(*ml.get(1), "one");
    EXPECT_EQ(ml.value_or(9, "none"), "none");
    *ml.try_get(2) = "dos";
    EXPECT_EQ(ml.v[1].second, "dos");
    EXPECT_EQ(count_of_range(ml.keys()), 2u);
    EXPECT_EQ(count_of_range(ml.values()), 2u);
    EXPECT_TRUE(ml.contains_key(2) && !ml.contains_key(3));
}

TEST(FamiliesContainers_Tests, LastIndexOfFromTheBackOnABidirectionalRange) {
    list<int> l = {1, 2, 1, 3};
    EXPECT_EQ(l.last_index_of(1), 2u);   // the back walk: the second 1
    EXPECT_EQ(l.last_index_of(3), 3u);   // at the back
    EXPECT_EQ(l.last_index_of(2), 1u);
    EXPECT_EQ(l.last_index_of(9), npos);
    l = {7};
    EXPECT_EQ(l.last_index_of(7), 0u);   // one element, at the front and at the back
    l.clear();
    EXPECT_EQ(l.last_index_of(7), npos);
    forward_list<int> f = {1, 2, 1};   // forward only: the walk of the whole range
    EXPECT_EQ(f.last_index_of(1), 2u);
    EXPECT_EQ(f.last_index_of(9), npos);
    vector<int> v = {1, 1};
    EXPECT_EQ(v.last_index_of(1), 1u);
    EXPECT_EQ(v.last_index_of(v[0]), 1u);   // aliasing: the container's own element
    sorted_set<int> s = {1, 2, 3};
    EXPECT_EQ(s.last_index_of(3), 2u);
    EXPECT_EQ(MinimalBidirectional({2, 1, 2}).last_index_of(2), 2u);
    EXPECT_EQ(MinimalEnumerable({2, 1, 2}).last_index_of(2), 2u);
    EXPECT_EQ(string("aba").runes().last_index_of(U'a'), 2u);
    // the block walk of a contiguous range longer than 64: the value at every block boundary, in two blocks,
    // absent, and ranges of exactly 64, 65, 128 and 129 elements, against the forward model
    auto model = [](const vector<int>& c, int x) {
        size_t found = npos;
        for (size_t i = 0; i < c.size(); ++i) {
            if (c[i] == x) {
                found = i;
            }
        }
        return found;
    };
    for (size_t n : {size_t(64), size_t(65), size_t(128), size_t(129), size_t(200)}) {
        vector<int> big;
        for (size_t i = 0; i < n; ++i) {
            big.push_back(int(i));
        }
        for (size_t at : {size_t(0), size_t(1), size_t(63), size_t(64), size_t(65), size_t(127), size_t(128), size_t(129), n - 1}) {
            if (at < n) {
                EXPECT_EQ(big.last_index_of(int(at)), at) << n << ' ' << at;
            }
        }
        EXPECT_EQ(big.last_index_of(-1), npos);
        big[n / 2] = 7;   // 7 in a front block and in the back one: the last wins
        big[7] = 7;
        EXPECT_EQ(big.last_index_of(7), model(big, 7));
        EXPECT_EQ(big.last_index_of(7), n / 2);
        big[n - 1] = 7;
        EXPECT_EQ(big.last_index_of(7), n - 1);
        big[n / 2] = 5;
        big[n - 1] = 5;
        EXPECT_EQ(big.last_index_of(7), 7u);
    }
    // the sub-blocks of 16 inside the block that has the hit (the second fix round): ranges a sub-block
    // boundary cuts, the value at every position and absent, and the value twice in one sub-block
    for (size_t n : {size_t(17), size_t(33), size_t(49), size_t(65), size_t(80), size_t(81), size_t(129)}) {
        vector<int> big;
        for (size_t i = 0; i < n; ++i) {
            big.push_back(int(i));
        }
        for (size_t at = 0; at < n; ++at) {
            EXPECT_EQ(big.last_index_of(int(at)), at) << n << ' ' << at;
        }
        EXPECT_EQ(big.last_index_of(-1), npos) << n;
        EXPECT_EQ(big.last_index_of(int(n)), npos) << n;
        big[n - 2] = int(n - 1);   // twice in the back sub-block: the later one
        EXPECT_EQ(big.last_index_of(int(n - 1)), n - 1) << n;
        big[0] = int(n - 1);   // and once more in the front: still the later one
        EXPECT_EQ(big.last_index_of(int(n - 1)), n - 1) << n;
        EXPECT_EQ(big.last_index_of(int(n - 2)), npos) << n;
    }
    // beyond 64 elements only a scalar element with a scalar value takes the block walk (third fix round:
    // a class element or value walks forward, inlined); every element type against the forward model, the
    // value at the front, at the back, twice and absent, on ranges of 70
    auto forward = [](const auto& c, const auto& x) {
        size_t found = npos;
        for (size_t i = 0; i < c.size(); ++i) {
            if (c[i] == x) {
                found = i;
            }
        }
        return found;
    };
    auto same_as_forward = [&](auto& c, const auto& hit, const auto& absent, const auto& filler, const char* what) {
        ASSERT_EQ(c.size(), 70u) << what;
        const size_t n = c.size();
        EXPECT_EQ(c.last_index_of(absent), npos) << what;
        EXPECT_EQ(forward(c, absent), npos) << what;
        EXPECT_EQ(c.last_index_of(filler), n - 1) << what;
        c[0] = hit;   // at the front alone
        EXPECT_EQ(c.last_index_of(hit), 0u) << what;
        EXPECT_EQ(c.last_index_of(hit), forward(c, hit)) << what;
        c[n - 1] = hit;   // twice: the front and the back, the back wins
        EXPECT_EQ(c.last_index_of(hit), n - 1) << what;
        EXPECT_EQ(c.last_index_of(hit), forward(c, hit)) << what;
        c[0] = filler;
        c[n - 1] = filler;
        c[40] = hit;   // in the middle of the back block alone
        EXPECT_EQ(c.last_index_of(hit), 40u) << what;
        EXPECT_EQ(c.last_index_of(hit), forward(c, hit)) << what;
        c[41] = hit;   // twice in one sub-block
        EXPECT_EQ(c.last_index_of(hit), 41u) << what;
        EXPECT_EQ(c.last_index_of(hit), forward(c, hit)) << what;
        c[40] = filler;
        c[41] = filler;
        EXPECT_EQ(c.last_index_of(hit), npos) << what;
        EXPECT_EQ(forward(c, hit), npos) << what;
        EXPECT_EQ(c.last_index_of(filler), n - 1) << what;   // the container as it was
    };
    vector<string> words;   // a class element: the forward walk, with a literal and with a string
    for (size_t i = 0; i < 70; ++i) {
        words.push_back("be");
    }
    same_as_forward(words, "to", "or", "be", "vector<string>, a literal");
    same_as_forward(words, string("to"), string("or"), string("be"), "vector<string>, a string");
    EXPECT_EQ(words.last_index_of("be"), 69u);
    vector<char> chars(70, 'b');   // a scalar element: the block walk
    same_as_forward(chars, 't', 'o', 'b', "vector<char>");
    int cells[3] = {};
    vector<int*> pointers(70, &cells[0]);   // a pointer is a scalar: the block walk
    same_as_forward(pointers, &cells[1], &cells[2], &cells[0], "vector<int*>");
    struct Labelled {
        int key;
        bool operator==(const Labelled&) const = default;
    };
    vector<Labelled> labelled(70, Labelled{0});   // a struct with ==: the forward walk
    same_as_forward(labelled, Labelled{1}, Labelled{2}, Labelled{0}, "vector<Labelled>");
    vector<int> ints(70, 0);   // the scalar case of the same model, for the record
    same_as_forward(ints, 1, 2, 0, "vector<int>");
}

// ---- boundaries of the new and changed methods

TEST(FamiliesContainers_Tests, BoundariesOfTheProvidersMethods) {
    // a default-constructed and a moved-from container: empty, as the pages say
    vector<int> none;
    sorted_set<int> ss = {1};
    sorted_set<int> moved = std::move(ss);
    EXPECT_TRUE(ss.empty());   // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(ss.last_index_of(1), npos);   // NOLINT(bugprone-use-after-move)
    EXPECT_FALSE(ss.contains(1));   // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(moved.index_of(1), 0u);
    EXPECT_EQ(none.last_index_of(0), npos);
    EXPECT_FALSE(none.binary_search(0));
    none.sort();
    none.stable_sort();
    none.fill(1);
    none.reverse();
    EXPECT_TRUE(none.empty() && none == vector<int>() && !(none < vector<int>()) && (none <=> vector<int>()) == std::strong_ordering::equal);
    EXPECT_TRUE(vector<int>() < vector<int>{0});
    // aliasing: the container's own element as the argument, the same container on both sides
    vector<std::string> v = {"b", "a long enough string to live on the heap", "a"};
    v.fill(v[1]);
    EXPECT_EQ(v, (vector<std::string>(3, "a long enough string to live on the heap")));
    v = {"a", "b", "c"};
    EXPECT_TRUE(v.contains(v.back()) && v.index_of(v[1]) == 1u && v.last_index_of(v[2]) == 2u && v == v && (v <=> v) == std::strong_ordering::equal);
    // the by-positions stable sort of elements with tracked words against std's on a copy of the texts
    std::mt19937 gen(755);
    vector<string> texts;
    std::vector<std::string> copy;
    for (int i = 0; i < 1000; ++i) {
        std::string t = std::to_string(gen() % 97);
        texts.push_back(string(t));
        copy.push_back(t);
    }
    texts.stable_sort();
    std::stable_sort(copy.begin(), copy.end());
    for (size_t i = 0; i < copy.size(); ++i) {
        EXPECT_EQ(texts[i].as_string_view(), copy[i]);
    }
    texts.sort([](const string& a, const string& b) { return a.size() < b.size(); });
    EXPECT_TRUE(texts.is_sorted([](const string& a, const string& b) { return a.size() < b.size(); }));
    // a vector<char> of 65 535 and of 2^20 bytes against the model
    for (size_t n : {size_t(65535), size_t(1) << 20}) {
        std::vector<char> raw(n);
        for (char& c : raw) {
            c = char(gen());
        }
        vector<char> big(raw.begin(), raw.end());
        big.sort();
        std::vector<char> model = model_sorted(raw);
        EXPECT_TRUE(std::equal(big.begin(), big.end(), model.begin(), model.end()));
        EXPECT_TRUE(big.is_sorted() && big.min() == model.front() && big.max() == model.back());
        EXPECT_EQ(big.lower_bound('\x80') - big.begin(), std::lower_bound(model.begin(), model.end(), '\x80', [](char x, char y) { return static_cast<unsigned char>(x) < static_cast<unsigned char>(y); }) - model.begin());
        vector<char> again(raw.begin(), raw.end());
        EXPECT_TRUE((big <=> again) == model_order(std::string_view(model.data(), model.size()), std::string_view(raw.data(), raw.size())));
    }
    // sgcl::less at the ends of char
    EXPECT_TRUE(sgcl::less<char>{}(CHAR_MIN, CHAR_MAX) == (static_cast<unsigned char>(CHAR_MIN) < static_cast<unsigned char>(CHAR_MAX)));
    EXPECT_FALSE(sgcl::less<char>{}('\xFF', '\xFF'));
    priority_queue<char> pq;
    pq.push('\0');
    pq.push('\xFF');
    pq.push('\x7F');
    EXPECT_EQ(pq.top(), '\xFF');
}

// ---- the compile-time properties of the providers

TEST(FamiliesContainers_Tests, TheProvidersHaveNoStateAndTheRightConstructors) {
    static_assert(std::is_empty_v<mixin::container_ops<vector<int>, int>> && std::is_empty_v<mixin::comparable<vector<int>, int>>);
    static_assert(std::is_empty_v<mixin::container_ops<runes, char32_t>> && std::is_empty_v<mixin::lookup<sorted_map<int, int>>>);
    static_assert(sizeof(vector<int>) == 3 * sizeof(void*) && sizeof(slice<int>) == 3 * sizeof(void*) && sizeof(array<int, 3>) == 3 * sizeof(int));
    static_assert(sizeof(sorted_set<char>) == sizeof(sorted_set<char, std::less<char>>) && sizeof(flat_map<char, int>) == sizeof(flat_map<char, int, std::less<char>>));
    static_assert(sizeof(Point) == 2 * sizeof(int) && sizeof(Own<int>) == sizeof(std::vector<int>));
    static_assert(sizeof(runes) == sizeof(string_slice));
    // the default constructor public, the copy protected: a provider is never taken by value (DESIGN 731)
    static_assert(std::is_default_constructible_v<mixin::container_ops<vector<int>, int>> && std::is_default_constructible_v<mixin::comparable<vector<int>, int>>);
    static_assert(!std::is_copy_constructible_v<mixin::container_ops<vector<int>, int>> && !std::is_copy_constructible_v<mixin::comparable<vector<int>, int>>);
    static_assert(std::is_default_constructible_v<mixin::container_adapter<BracedAdapter>> && std::is_default_constructible_v<mixin::lookup<BracedLookup>> && std::is_default_constructible_v<mixin::weak_container<BracedWeak>>);
    static_assert(!std::is_copy_constructible_v<mixin::container_adapter<BracedAdapter>> && !std::is_copy_assignable_v<mixin::container_adapter<BracedAdapter>>);
    static_assert(!std::is_copy_constructible_v<mixin::lookup<BracedLookup>> && !std::is_copy_assignable_v<mixin::lookup<BracedLookup>>);
    static_assert(!std::is_copy_constructible_v<mixin::weak_container<BracedWeak>> && !std::is_copy_assignable_v<mixin::weak_container<BracedWeak>>);
    static_assert(std::is_empty_v<mixin::container_adapter<queue<int>>> && std::is_empty_v<mixin::weak_container<weak_set<Compared>>>);
    // the classes over them keep their copies and moves (a weak set moves
    // and does not copy, as on the base), and the provider's defaulted
    // copy and default constructor stay trivial
    static_assert(std::is_copy_constructible_v<queue<int>> && std::is_copy_assignable_v<sorted_map<int, int>> && std::is_nothrow_move_constructible_v<weak_set<Compared>> && !std::is_copy_constructible_v<weak_set<Compared>>);
    static_assert(std::is_trivially_copyable_v<mixin::lookup<BracedLookup>> && std::is_trivially_default_constructible_v<mixin::lookup<BracedLookup>>);
}

// An aggregate of the program's deriving container_adapter, lookup or
// weak_container initializes with braces, the provider's base from `{}`
// (DESIGN 805): on the base the provider's constructor and destructor were
// protected, and `x{}` did not compile ("base class
// 'mixin::container_adapter<BracedAdapter>' has protected default
// constructor", "temporary of type 'mixin::container_adapter<BracedAdapter>'
// has protected destructor")
TEST(FamiliesContainers_Tests, AnAggregateOverAProviderInitializesWithBraces) {
    static_assert(std::is_aggregate_v<BracedAdapter> && std::is_aggregate_v<BracedLookup> && std::is_aggregate_v<BracedWeak>);
    static_assert(BracedEmpty<BracedAdapter> && BracedEmpty<BracedLookup> && BracedEmpty<BracedWeak>);
    static_assert(BracedAfterBase<BracedAdapter, std::vector<int>> && BracedAfterBase<BracedLookup, std::vector<std::pair<const int, int>>> && BracedAfterBase<BracedWeak, tracked_ptr<int>>);

    BracedAdapter none{};
    EXPECT_TRUE(none.empty());
    EXPECT_EQ(none.size(), 0u);
    BracedAdapter three{{}, {1, 2, 3}};
    EXPECT_FALSE(three.empty());
    EXPECT_EQ(three.size(), 3u);

    BracedLookup empty_map{};
    EXPECT_FALSE(empty_map.contains_key(1));
    BracedLookup m{{}, {{1, 10}, {2, 20}}};
    EXPECT_EQ(m.get(2), optional<int>(20));
    EXPECT_EQ(m.value_or(3, -1), -1);
    EXPECT_TRUE(m.contains_key(1) && !m.contains_key(0));

    tracked_ptr<int> seven = make_tracked<int>(7);
    BracedWeak nothing{};
    EXPECT_FALSE(nothing.contains(seven));
    BracedWeak w{{}, seven};
    EXPECT_TRUE(w.contains(seven));
    EXPECT_FALSE(w.contains(tracked_ptr<int>()));
}

// ---- the sorted-range questions only where the walk may be sorted (DESIGN
// 1463): binary_search, sorted_index_of, lower_bound and upper_bound, every
// form of each, do not exist on a class that names a hasher — the hash
// containers, whose walk no program sorts (set<int> of 300 integers answered
// binary_search of a present key false for 299 of them) — and stay on every
// other class that derives mixin::container_ops; is_sorted stays on all.
// The forms are learned by requires-expressions (tests/core/sorted_questions.h)
// and asserted at run time, so that the old code compiles this test and
// fails it (every hash container took all twelve forms there)

namespace {
    namespace sq = sgcl_test::sorted_questions;

    // Two minimal classes of the test's own over the same walk, a sorted
    // {1, 2, 3}: one names a hasher, as a hash container does, the other not
    struct SortableInts
    : public mixin::container_ops<SortableInts, int> {
        using value_type = int;
        using families = sgcl::families<family::enumerable<int>>;
        const int* begin() const noexcept { return values.data(); }
        const int* end() const noexcept { return values.data() + values.size(); }
        std::array<int, 3> values = {1, 2, 3};
    };

    struct HashedInts
    : public mixin::container_ops<HashedInts, int> {
        using value_type = int;
        using families = sgcl::families<family::enumerable<int>>;
        using hasher = std::hash<int>;
        const int* begin() const noexcept { return values.data(); }
        const int* end() const noexcept { return values.data() + values.size(); }
        std::array<int, 3> values = {1, 2, 3};
    };

    template<class C>
    constexpr bool keeps_is_sorted = requires(const C& c, sq::AnyOrder o) {
        { c.is_sorted() } -> std::same_as<bool>;
        { c.is_sorted(o) } -> std::same_as<bool>;
    };
}

TEST(FamiliesContainers_Tests, TheSortedRangeQuestionsOnlyWhereTheWalkMayBeSorted) {
    // the eight hash containers refuse every form; is_sorted of their walk
    // stays. A map is asked by its element, the pair: asked by its key, the
    // old code's map took the call and failed in the noexcept of the form
    // (no < of a pair with an int), which stopped this test's build there
    EXPECT_EQ((sq::forms<set<int>>()), 0u);
    EXPECT_EQ((sq::forms<multiset<int>>()), 0u);
    EXPECT_EQ((sq::forms<ordered_set<int>>()), 0u);
    EXPECT_EQ((sq::forms<immutable::set<int>>()), 0u);
    EXPECT_EQ((sq::forms<map<int, int>>()), 0u);
    EXPECT_EQ((sq::forms<multimap<int, int>>()), 0u);
    EXPECT_EQ((sq::forms<ordered_map<int, int>>()), 0u);
    EXPECT_EQ((sq::forms<immutable::map<int, int>>()), 0u);
    EXPECT_EQ((sq::forms<set<string>, string_view>()), 0u);   // a value of another type the element compares with: refused all the same
    EXPECT_TRUE((keeps_is_sorted<set<int>> && keeps_is_sorted<multiset<int>> && keeps_is_sorted<ordered_set<int>> && keeps_is_sorted<immutable::set<int>>));
    EXPECT_TRUE((keeps_is_sorted<map<int, int>> && keeps_is_sorted<multimap<int, int>> && keeps_is_sorted<ordered_map<int, int>> && keeps_is_sorted<immutable::map<int, int>>));

    // every other class keeps what it took: the sequences, the slices, a
    // range, the runes and immutable's vector and list all twelve forms
    EXPECT_EQ((sq::forms<vector<int>>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<dynamic_array<int>>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<array<int, 4>>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<array<int, 0>>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<inplace_vector<int, 4>>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<deque<int>>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<list<int>>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<forward_list<int>>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<slice<int>>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<slice<const int>>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<decltype(range(5))>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<runes>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<immutable::vector<int>>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<immutable::list<int>>()), unsigned(sq::Every));
    // the sorted and the flat sets and maps: the provider's binary_search
    // and sorted_index_of, their own lower_bound and upper_bound by the key
    EXPECT_EQ((sq::forms<sorted_set<int>>()), unsigned(sq::OwnBoundsByKey));
    EXPECT_EQ((sq::forms<sorted_multiset<int>>()), unsigned(sq::OwnBoundsByKey));
    EXPECT_EQ((sq::forms<flat_set<int>>()), unsigned(sq::OwnBoundsByKey));
    EXPECT_EQ((sq::forms<flat_multiset<int>>()), unsigned(sq::OwnBoundsByKey));
    EXPECT_EQ((sq::forms<sorted_map<int, int>, sorted_map<int, int>::value_type, int>()), unsigned(sq::OwnBoundsByKey));
    EXPECT_EQ((sq::forms<sorted_multimap<int, int>, sorted_multimap<int, int>::value_type, int>()), unsigned(sq::OwnBoundsByKey));
    EXPECT_EQ((sq::forms<flat_map<int, int>, flat_map<int, int>::value_type, int>()), unsigned(sq::OwnBoundsByKey));
    EXPECT_EQ((sq::forms<flat_multimap<int, int>, flat_multimap<int, int>::value_type, int>()), unsigned(sq::OwnBoundsByKey));

    // a class of the program: the hasher decides, nothing else
    EXPECT_EQ((sq::forms<SortableInts>()), unsigned(sq::Every));
    EXPECT_EQ((sq::forms<HashedInts>()), 0u);
    EXPECT_TRUE(keeps_is_sorted<HashedInts>);

    // the answers where the forms stay are the ones they gave
    SortableInts s;
    EXPECT_TRUE(s.binary_search(2) && !s.binary_search(4));
    EXPECT_TRUE(s.binary_search(3, std::less<int>()));
    EXPECT_EQ(s.sorted_index_of(3), 2u);
    EXPECT_EQ(s.sorted_index_of(0, std::less<int>()), npos);
    EXPECT_EQ(s.lower_bound(2) - s.begin(), 1);
    EXPECT_EQ(std::as_const(s).upper_bound(2) - s.begin(), 2);
    EXPECT_EQ(s.lower_bound(4, std::less<int>()), s.end());
    EXPECT_EQ(std::as_const(s).upper_bound(0, std::less<int>()), s.begin());
    HashedInts h;
    EXPECT_TRUE(h.is_sorted() && h.contains(2) && h.index_of(3) == 2u);
    set<int> one = {7};
    EXPECT_TRUE(one.is_sorted() && one.contains(7));
}
