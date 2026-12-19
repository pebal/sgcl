//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The contracts of sgcl::inplace_vector<T, N> as C++ expressions (DESIGN 1297,
// 1298): the invariant and every public member's precondition, postcondition
// and throw clause, read against sgcl/core/inplace_vector.h and the pages of
// docs/sgcl/core/inplace_vector/. Part 1 of the class's proof; the domain
// programs of tests/containers/proof/ check them over a whole small domain,
// tools/proof_tie.py ties each to its member, its body and its page
// (tests/containers/proof/inplace_vector.tie).
//
// checked<T, N> holds one inplace_vector and has every public member of it,
// with the same signature: each takes what it needs of the state before the
// call, calls the vector's member and checks on return the postcondition, on
// an exception the throw clause, and in both the invariant. A clause that
// does not hold calls violated(member, clause), a function that is not
// constexpr: in a constant expression the evaluation stops there and the
// compiler names the clause; at run time the handler the program sets is
// called. erase and erase_if are friends over checked<T, N>&, the comparisons
// of mixin::comparable too (their bodies are the provider's).
//
// A contract states what the page states, no more: where a page says nothing
// of the state a throw leaves (operator= (1) and (3)), the clause is the
// invariant alone.
//
// What a contract sees of an element is Observe<T> (the program specialises
// it for its element types): key(t), a number standing for the value (an
// element moved from has its own key); default_key(), the key of T();
// key_of(args), the key of T(args...); slots_ok(p, n, N), the invariant's I2
// where the element type keeps a register of live objects (true where it
// keeps none); made(), the count of elements made so far (0 where nothing
// counts); Quiet, a scope in which the element's own operations count
// nothing and throw nothing, for the contract's own comparisons. The primary
// template serves arithmetic types.
#pragma once

#include <sgcl/core/inplace_vector.h>
#include <sgcl/core/slice.h>

#include <compare>
#include <concepts>
#include <cstddef>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <new>
#include <ranges>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace sgcl_contract {
    using std::size_t;

    // The handler of a violated clause at run time (the domain program sets
    // it); in a constant expression the call itself is the report
    inline void (*on_violation)(const char* member, const char* clause) = nullptr;
    inline void violated(const char* member, const char* clause) {
        if (on_violation) {
            on_violation(member, clause);
        }
    }

    constexpr void check(bool ok, const char* member, const char* clause) {
        if (!ok) {
            violated(member, clause);
        }
    }

    template<class T>
    struct Observe {
        struct Quiet {};
        static constexpr long key(const T& t) { return long(t); }
        static constexpr long default_key() { return long(T()); }
        template<class... A>
        static constexpr long key_of(const A&... a) {
            if constexpr (sizeof...(A) == 0) {
                return default_key();
            } else {
                return long(T(a...));
            }
        }
        static bool slots_ok(const T*, size_t, size_t) { return true; }
        static long made() { return 0; }
    };

    template<class T, class... A>
    constexpr long made_key(const A&... a) {
        if constexpr (sizeof...(A) == 0) {
            return Observe<T>::default_key();
        } else if constexpr (sizeof...(A) == 1 && (std::is_same_v<std::remove_cvref_t<A>, T> && ...)) {
            return (Observe<T>::key(a), ...);
        } else {
            return Observe<T>::key_of(a...);
        }
    }

    // A sequence of keys: the state's elements as the contracts compare them
    struct Keys {
        static constexpr size_t Cap = 24;
        size_t n = 0;
        long k[Cap] = {};
        constexpr void push(long x) {
            if (n < Cap) {
                k[n] = x;
            }
            ++n;
        }
        friend constexpr bool operator==(const Keys& a, const Keys& b) {
            if (a.n != b.n) {
                return false;
            }
            for (size_t i = 0; i < a.n && i < Cap; ++i) {
                if (a.k[i] != b.k[i]) {
                    return false;
                }
            }
            return true;
        }
    };

    constexpr Keys repeat(size_t n, long x) {
        Keys r;
        for (size_t i = 0; i < n && i <= Keys::Cap; ++i) {
            r.push(x);
        }
        return r;
    }
    constexpr Keys take(const Keys& a, size_t m) {
        Keys r;
        for (size_t i = 0; i < m && i < a.n; ++i) {
            r.push(a.k[i]);
        }
        return r;
    }
    constexpr Keys drop(const Keys& a, size_t m) {
        Keys r;
        for (size_t i = m; i < a.n; ++i) {
            r.push(a.k[i]);
        }
        return r;
    }
    constexpr Keys cat(const Keys& a, const Keys& b) {
        Keys r = a;
        for (size_t i = 0; i < b.n; ++i) {
            r.push(b.k[i]);
        }
        return r;
    }
    constexpr Keys ins(const Keys& a, size_t at, const Keys& b) {
        return cat(cat(take(a, at), b), drop(a, at));
    }
    constexpr Keys cut(const Keys& a, size_t i, size_t j) {
        Keys r;
        for (size_t x = 0; x < a.n; ++x) {
            if (x < i || x >= j) {
                r.push(a.k[x]);
            }
        }
        return r;
    }
    constexpr bool is_prefix(const Keys& a, const Keys& b) {
        return a.n <= b.n && take(b, a.n) == a;
    }
    // The state an assignment of the elements l over the elements was leaves
    // when an element's operation throws (assign.md, assign_range.md,
    // operator_assign.md (2)): for some i, the first i replaced by l's first
    // i and the others as they were, or, past was's size, l's first i
    constexpr bool assigned_part(const Keys& now, const Keys& l, const Keys& was) {
        for (size_t i = 0; i <= l.n; ++i) {
            if (now == (i <= was.n ? cat(take(l, i), drop(was, i)) : take(l, i))) {
                return true;
            }
        }
        return false;
    }

    // The three assignments replace the elements: the ones there are assigned
    // over, the rest made (operator_assign.md). The first half, where the
    // element can tell (Observe<T>::assigned_over): each of the first held
    // elements of v was assigned over; a trivially copyable T is copied as
    // bytes, which the page allows. The second half is I2's for an element
    // that keeps its address (the domain's Anchored), which a copy of another
    // slot's bytes breaks
    template<class T, class V>
    constexpr bool held_assigned_over(const V& v, size_t held) {
        if constexpr (!std::is_trivially_copyable_v<T> && requires(const T& e) { Observe<T>::assigned_over(e); }) {
            for (size_t i = 0; i < held && i < v.size(); ++i) {
                if (!Observe<T>::assigned_over(v.data()[i])) {
                    return false;
                }
            }
        }
        return true;
    }

    template<class It, class End>
    constexpr Keys keys_of_range(It first, End last) {
        using T = std::remove_cvref_t<std::iter_value_t<It>>;
        Keys r;
        for (; first != last; ++first) {
            r.push(Observe<T>::key(*first));
        }
        return r;
    }

    // the vector's own swap(a, b), found by its argument
    template<class V>
    constexpr void swap_of(V& a, V& b) {
        swap(a, b);
    }

    // The kinds of element the class tells apart, defined here from the
    // type's traits as the pages and DESIGN 1287, 1289 state them, never read
    // from the header's own names, so that the contracts judge a header that
    // defines them otherwise (or not at all): an array of T in a union for a
    // trivially copyable, trivially default constructible T (plain); bytes
    // whose slots past the size are zero for any other T that may hold a
    // tracked word (zeroed, the collector's MayContainTracked); an element
    // that ends by the size alone, its object left alive in its slot, for a
    // trivially copyable T or one with a trivial copy constructor, copy
    // assignment and destructor (ends_by_size)
    template<class T>
    inline constexpr bool plain = std::is_trivially_copyable_v<T> && std::is_trivially_default_constructible_v<T>;

    template<class T>
    inline constexpr bool zeroed = sgcl::detail::MayContainTracked<T>::value && !plain<T>;

    template<class T>
    inline constexpr bool ends_by_size = std::is_trivially_copyable_v<T>
        || (std::is_trivially_copy_constructible_v<T> && std::is_trivially_copy_assignable_v<T>
            && std::is_trivially_destructible_v<T>);

    template<class T, size_t N>
    class checked {
    public:
        using V = sgcl::inplace_vector<T, N>;
        using value_type = T;
        using size_type = typename V::size_type;
        using difference_type = typename V::difference_type;
        using reference = typename V::reference;
        using const_reference = typename V::const_reference;
        using pointer = typename V::pointer;
        using const_pointer = typename V::const_pointer;
        using iterator = typename V::iterator;
        using const_iterator = typename V::const_iterator;
        using reverse_iterator = typename V::reverse_iterator;
        using const_reverse_iterator = typename V::const_reverse_iterator;

        // The kinds the class tells apart, as the contracts define them
        // (plain, zeroed, ends_by_size above)
        static constexpr bool Plain = N != 0 && plain<T>;
        static constexpr bool Zeroed = N != 0 && zeroed<T>;
        static constexpr bool EndsBySize = ends_by_size<T>;
        // A move leaves the source as it was for a trivially copyable T (C++26),
        // empty otherwise (README, Rules; DESIGN 1025)
        static constexpr bool MoveKeeps = std::is_trivially_copyable_v<T>;
        using Quiet = typename Observe<T>::Quiet;

        // ----- the type's own promises (README: the first paragraph, Rules 2,
        // the template parameters and the destructor's row), checked where
        // checked<T, N> is made: for a trivially copyable T a copy, a move and
        // both assignments are trivial (where T has each); for a T trivially
        // copyable and trivially default constructible the vector is trivially
        // copyable; the destructor is trivial for a trivially destructible T;
        // N == 0 makes an empty class; the iterators, families and slice below
        static constexpr bool type_contract() {
            bool ok = true;
            if constexpr (std::is_trivially_copyable_v<T>) {
                ok = ok && (!std::is_copy_constructible_v<T> || std::is_trivially_copy_constructible_v<V>);
                ok = ok && (!std::is_move_constructible_v<T> || std::is_trivially_move_constructible_v<V>);
                ok = ok && (!std::is_copy_assignable_v<T> || !std::is_copy_constructible_v<T> || std::is_trivially_copy_assignable_v<V>);
                ok = ok && (!std::is_move_assignable_v<T> || !std::is_move_constructible_v<T> || std::is_trivially_move_assignable_v<V>);
            }
            if constexpr (plain<T>) {
                ok = ok && std::is_trivially_copyable_v<V>;
            }
            if constexpr (std::is_trivially_destructible_v<T>) {
                ok = ok && std::is_trivially_destructible_v<V>;
            }
            if constexpr (N == 0) {
                ok = ok && std::is_empty_v<V>;
            }
            // README, Rules 3 and 4: iterators are pointers in a thin class,
            // contiguous; the families contiguous, sequence and ordered, bytes
            // for elements of byte, never elements (no owner); a slice of a
            // vector of byte only by an explicit construction, a copy
            using It = typename V::iterator;
            using CIt = typename V::const_iterator;
            ok = ok && std::contiguous_iterator<It> && std::contiguous_iterator<CIt>;
            ok = ok && std::is_class_v<It> && sizeof(It) == sizeof(T*) && std::is_class_v<CIt> && sizeof(CIt) == sizeof(const T*);
            ok = ok && sgcl::req::declares<V, sgcl::family::contiguous<T>> && sgcl::req::declares<V, sgcl::family::sequence<T>>
                && sgcl::req::declares<V, sgcl::family::ordered<T>> && !sgcl::req::declares<V, sgcl::family::elements<T>>;
            if constexpr (std::is_same_v<T, std::byte>) {
                ok = ok && sgcl::req::declares<V, sgcl::family::bytes>;
                ok = ok && std::is_constructible_v<sgcl::slice<const std::byte>, const V&>
                    && !std::is_convertible_v<const V&, sgcl::slice<const std::byte>>;
            } else {
                ok = ok && !sgcl::req::declares<V, sgcl::family::bytes>;
            }
            // README, Member types
            ok = ok && std::is_same_v<typename V::value_type, T> && std::is_same_v<typename V::size_type, size_t>
                && std::is_same_v<typename V::difference_type, ptrdiff_t> && std::is_same_v<typename V::reference, T&>
                && std::is_same_v<typename V::const_reference, const T&> && std::is_same_v<typename V::pointer, T*>
                && std::is_same_v<typename V::const_pointer, const T*>
                && std::is_same_v<typename V::reverse_iterator, std::reverse_iterator<It>>
                && std::is_same_v<typename V::const_reverse_iterator, std::reverse_iterator<CIt>>;
            // the members whose page says "Exceptions: None"
            ok = ok && requires(V& a, const V& c, size_t i) {
                requires noexcept(a.as_span()) && noexcept(c.as_span());
                requires noexcept(a.back()) && noexcept(c.back()) && noexcept(a.front()) && noexcept(c.front());
                requires noexcept(a[i]) && noexcept(c[i]) && noexcept(a.data()) && noexcept(c.data());
                requires noexcept(a.begin()) && noexcept(c.begin()) && noexcept(c.cbegin()) && noexcept(a.end())
                    && noexcept(c.end()) && noexcept(c.cend()) && noexcept(a.rbegin()) && noexcept(c.rbegin())
                    && noexcept(c.crbegin()) && noexcept(a.rend()) && noexcept(c.rend()) && noexcept(c.crend());
                requires noexcept(c.capacity()) && noexcept(c.max_size()) && noexcept(c.empty()) && noexcept(c.size());
                requires noexcept(a.clear()) && noexcept(a.pop_back()) && noexcept(a.shrink_to_fit());
            };
            // operator_cmp.md (2): the order in the element's category, weak
            // for a T with < alone
            if constexpr (std::three_way_comparable<T>) {
                ok = ok && std::is_same_v<decltype(std::declval<const V&>() <=> std::declval<const V&>()), std::compare_three_way_result_t<T>>;
            } else if constexpr (requires(const T& a) { { a < a } -> std::convertible_to<bool>; }) {
                ok = ok && std::is_same_v<decltype(std::declval<const V&>() <=> std::declval<const V&>()), std::weak_ordering>;
            }
            // try_append_range.md: std::ranges::dangling for a temporary range
            if constexpr (N != 0 && std::is_copy_constructible_v<T>) {
                ok = ok && std::is_same_v<decltype(std::declval<V&>().try_append_range(std::declval<std::vector<T>>())), std::ranges::dangling>;
            }
            return ok;
        }
        static_assert(type_contract(), "inplace_vector's type contract: the trivial members, iterators, families and slice the README promises");

        // ----- the invariant, at every exit of every member:
        // I1 n <= N.
        // I2 the live elements are the slots [0, n) (Observe::slots_ok; run time).
        // I3 Zeroed: every byte of the slots [n, N) is zero (run time: a
        //    constant expression cannot read an object's bytes, and such a T
        //    is no literal type there).
        // I4 Plain: the vector is usable in constant expressions in every
        //    state, a copy of it included (README "How it works": after any
        //    removal); its copy reads all N slots, so every slot holds a T in
        //    its lifetime (a constant evaluation refuses the read otherwise).
        // I5 no member writes a byte past the vector (run time: the guard
        //    bytes checked<T, N> keeps right after it, which a fill or a copy
        //    running past the slots and the size would change).
        static constexpr void invariant(const V& v, const char* m) {
            check(v.size() <= N, m, "I1: size() <= N");
            if (std::is_constant_evaluated()) {
                if constexpr (Plain) {
                    const V copy(v);
                    check(copy.size() == v.size(), m, "I4: a copy of the vector is a constant expression");
                }
            } else {
                check(Observe<T>::slots_ok(v.data(), v.size(), N), m, "I2: the live elements are exactly the slots [0, size())");
                if constexpr (Zeroed) {
                    const auto* b = reinterpret_cast<const unsigned char*>(v.data());
                    bool zero = true;
                    for (size_t i = v.size() * sizeof(T); i < N * sizeof(T); ++i) {
                        zero = zero && b[i] == 0;
                    }
                    check(zero, m, "I3: every byte of the slots past size() is zero");
                }
                // every V checked here is the member v of a checked<T, N>,
                // whose guard follows it (an array of bytes: no padding
                // between them)
                check(Guard::intact(reinterpret_cast<const unsigned char*>(&v) + sizeof(V)), m, "I5: no byte past the vector written");
            }
        }

        // ----- what a removal leaves (README "How it works": an element that
        // ends by the size alone is removed by lowering the size, its object
        // left in its slot; the slots are zeroed only where the element may
        // hold a tracked word): at run time, for such an element kept
        // unzeroed, the bytes of the slots [n', n) after a removal are the
        // bytes they held at entry. Where the removal moves elements down
        // (erase), only for a T whose move assignment is trivial: another
        // one may write its source, which may lie in [n', n). A constant
        // expression cannot read an object's bytes.
        static constexpr bool Left = N != 0 && EndsBySize && !Zeroed;
        static constexpr bool LeftByShift = Left && std::is_trivially_move_assignable_v<T>;
        struct Slots {
            unsigned char b[N * sizeof(T) + 1] = {};
        };
        static Slots slots_of(const V& v) noexcept {
            Slots s;
            const auto* p = reinterpret_cast<const unsigned char*>(v.data());
            for (size_t i = 0; i < N * sizeof(T); ++i) {
                s.b[i] = p[i];
            }
            return s;
        }
        template<bool On = Left>
        static constexpr void slots_left(const V& v, const Slots& was, size_t was_n, const char* m) {
            if constexpr (On) {
                if (!std::is_constant_evaluated()) {
                    const auto* p = reinterpret_cast<const unsigned char*>(v.data());
                    bool same = true;
                    for (size_t i = v.size() * sizeof(T); i < was_n * sizeof(T); ++i) {
                        same = same && p[i] == was.b[i];
                    }
                    check(same, m, "post: a removed element's bytes left in its slot (it ends by the size alone, not zeroed)");
                }
            }
        }
        template<bool On = Left>
        static constexpr Slots slots_at_entry(const V& v) {
            if constexpr (On) {
                if (!std::is_constant_evaluated()) {
                    return slots_of(v);
                }
            }
            return Slots{};
        }

        static constexpr Keys keys(const V& v) {
            Keys r;
            for (size_t i = 0; i < v.size(); ++i) {
                r.push(Observe<T>::key(v.data()[i]));
            }
            return r;
        }

        // ----- the members. Each: pre, old, the call, then post (or the throw
        // clause), then the invariant. The constructors delegate to one that
        // checks (its handler may read only its parameters: a constructor's
        // function-try-block handler reads no member)

        // inplace_vector(): post n' = 0
        constexpr checked() : checked(Tag{}, "inplace_vector()", this, false, Keys{}, false, [] { return V(); }, [] {}) {}

        // inplace_vector(n): bad_alloc exactly when n > N, before anything is
        // made; post n elements T()
        constexpr explicit checked(size_type n)
            : checked(Tag{}, "inplace_vector(n)", this, n > N, n > N ? Keys{} : repeat(n, Observe<T>::default_key()), true, [&] { return V(n); }, [] {}) {}

        // inplace_vector(n, value): as (n), copies of value
        constexpr checked(size_type n, const T& value)
            : checked(Tag{}, "inplace_vector(n, value)", this, n > N, n > N ? Keys{} : repeat(n, Observe<T>::key(value)), true, [&] { return V(n, value); }, [] {}) {}

        // inplace_vector(first, last): the range's elements; bad_alloc when
        // they are more than N (before anything is made for iterators that
        // measure their distance)
        template<std::input_iterator InputIt>
        constexpr checked(InputIt first, InputIt last)
            : checked(Tag{}, "inplace_vector(first, last)", this, keys_of_range(first, last).n > N,
                      keys_of_range(first, last), std::sized_sentinel_for<InputIt, InputIt>, [&] { return V(first, last); }, [] {}) {}

        // inplace_vector(from_range, r): as (first, last); a sized range,
        // whatever its iterators, before anything is made
        template<sgcl::detail::CompatibleRange<T> R>
        constexpr checked(sgcl::from_range_t, R&& r)
            : checked(Tag{}, "inplace_vector(from_range, r)", this, keys_of_range(std::ranges::begin(r), std::ranges::end(r)).n > N,
                      keys_of_range(std::ranges::begin(r), std::ranges::end(r)), std::ranges::sized_range<R>, [&] { return V(sgcl::from_range, std::forward<R>(r)); }, [] {}) {}

        // inplace_vector(ilist)
        constexpr checked(std::initializer_list<T> ilist)
            : checked(Tag{}, "inplace_vector(ilist)", this, ilist.size() > N, keys_of_range(ilist.begin(), ilist.end()), true, [&] { return V(ilist); }, [] {}) {}

        // copy: post *this == other, other unchanged
        constexpr checked(const checked& other)
            : checked(Tag{}, "inplace_vector(const inplace_vector&)", this, false, keys(other.v), false, [&] { return V(other.v); },
                      [&other, o = keys(other.v)] { check(keys(other.v) == o, "inplace_vector(const inplace_vector&)", "post: the other unchanged"); }) {}

        // move: post *this holds the other's elements; the other empty, or as
        // it was for a trivially copyable T. A throw of T's: the other keeps
        // its elements, those moved from among them (inplace_vector.md, 8)
        constexpr checked(checked&& other)
            : checked(Tag{}, "inplace_vector(inplace_vector&&)", this, false, keys(other.v), false, [&] { return V(std::move(other.v)); },
                      [&other, o = keys(other.v)] {
                          if constexpr (MoveKeeps) {
                              check(keys(other.v) == o, "inplace_vector(inplace_vector&&)", "post: a trivially copyable T's source keeps its elements");
                          } else {
                              check(other.v.size() == 0, "inplace_vector(inplace_vector&&)", "post: the moved-from vector is empty");
                          }
                          invariant(other.v, "inplace_vector(inplace_vector&&)");
                      },
                      [&other, n = other.v.size()] {
                          invariant(other.v, "inplace_vector(inplace_vector&&)");
                          check(other.v.size() == n, "inplace_vector(inplace_vector&&)", "throw: the other keeps its elements");
                      }) {}

        // ~inplace_vector(): post every element destroyed
        constexpr ~checked() {
            invariant(v, "~inplace_vector()");
            v.~V();
            if (!std::is_constant_evaluated()) {
                check(Observe<T>::slots_ok(_slots(), 0, N), "~inplace_vector()", "post: no element left alive in the slots");
            }
        }

        // operator=(const&): post *this == other, other unchanged; to itself
        // nothing changes. A throw of T's: the other unchanged (the page states
        // nothing of *this, the invariant holds)
        constexpr checked& operator=(const checked& other) {
            const char* m = "operator=(const inplace_vector&)";
            const Keys was = keys(v), o = keys(other.v);
            try {
                v = other.v;
            } catch (...) {
                invariant(v, m);
                invariant(other.v, m);
                check(&other == this || keys(other.v) == o, m, "throw: the other unchanged");
                throw;
            }
            check(keys(v) == (&other == this ? was : o), m, "post: the other's elements in order (itself: unchanged)");
            check(&other == this || held_assigned_over<T>(v, was.n), m, "post: the elements held assigned over");
            check(keys(other.v) == o, m, "post: the other unchanged");
            invariant(v, m);
            return *this;
        }

        // operator=(&&): post *this holds the other's elements; the other
        // empty (or kept, trivially copyable T); to itself nothing changes. A
        // throw of T's: the other keeps its elements (some moved from), *this
        // the ones assigned or made so far, then its own not yet assigned over
        constexpr checked& operator=(checked&& other) noexcept(noexcept(std::declval<V&>() = std::declval<V&&>())) {
            const char* m = "operator=(inplace_vector&&)";
            const Keys was = keys(v), o = keys(other.v);
            const bool self = &other == this;
            try {
                v = std::move(other.v);
            } catch (...) {
                invariant(v, m);
                invariant(other.v, m);
                check(self || other.v.size() == o.n, m, "throw: the other keeps its elements");
                check(self || assigned_part(keys(v), o, was), m, "throw: the elements assigned or made so far, then its own not yet assigned over");
                throw;
            }
            if (self) {
                check(keys(v) == was, m, "post: a move into itself changes nothing");
            } else {
                check(keys(v) == o, m, "post: the other's elements in order");
                check(held_assigned_over<T>(v, was.n), m, "post: the elements held assigned over");
                if constexpr (MoveKeeps) {
                    check(keys(other.v) == o, m, "post: a trivially copyable T's source keeps its elements");
                } else {
                    check(other.v.size() == 0, m, "post: the moved-from vector is empty");
                }
            }
            invariant(v, m);
            invariant(other.v, m);
            return *this;
        }

        // operator=(ilist): bad_alloc when the list holds more than N, before
        // anything changes
        constexpr checked& operator=(std::initializer_list<T> ilist) {
            const char* m = "operator=(ilist)";
            const Keys was = keys(v), l = keys_of_range(ilist.begin(), ilist.end());
            long made = _made();
            _guard(m, l.n > N, [&] { v = ilist; },
                   [&] {
                       check(keys(v) == l, m, "post: the list's elements in order");
                       check(held_assigned_over<T>(v, was.n), m, "post: the elements held assigned over");
                   },
                   [&] {
                       check(keys(v) == was, m, "throw: bad_alloc before anything changes");
                       check(_made() == made, m, "throw: bad_alloc before anything is made");
                   },
                   [&] {});
            return *this;
        }

        // assign(first, last): the range's elements; bad_alloc when more than
        // N: before anything changes for iterators that measure their
        // distance, else as they pass N (the first N held). A throw of T's:
        // valid elements, some of them assigned
        template<std::input_iterator InputIt>
        constexpr void assign(InputIt first, InputIt last) {
            const char* m = "assign(first, last)";
            const Keys was = keys(v), l = keys_of_range(first, last);
            long made = _made();
            _guard(m, l.n > N, [&] { v.assign(first, last); },
                   [&] { check(keys(v) == l, m, "post: the range's elements in order"); },
                   [&] {
                       if constexpr (std::sized_sentinel_for<InputIt, InputIt>) {
                           check(keys(v) == was, m, "throw: bad_alloc before anything changes (iterators that measure)");
                           check(_made() == made, m, "throw: bad_alloc before anything is made (iterators that measure)");
                       } else {
                           check(keys(v) == take(l, N), m, "throw: bad_alloc as the elements pass N: the first N held");
                       }
                   },
                   [&] { check(assigned_part(keys(v), l, was), m, "throw: valid elements, some of them assigned"); });
        }

        // assign_range(r): as assign; a sized range, whatever its iterators,
        // before anything changes
        template<sgcl::detail::CompatibleRange<T> R>
        constexpr void assign_range(R&& r) {
            const char* m = "assign_range(r)";
            const Keys was = keys(v), l = keys_of_range(std::ranges::begin(r), std::ranges::end(r));
            long made = _made();
            _guard(m, l.n > N, [&] { v.assign_range(std::forward<R>(r)); },
                   [&] { check(keys(v) == l, m, "post: the range's elements in order"); },
                   [&] {
                       if constexpr (std::ranges::sized_range<R>) {
                           check(keys(v) == was, m, "throw: bad_alloc at once for a sized range, before anything changes");
                           check(_made() == made, m, "throw: bad_alloc for a sized range before anything is made");
                       } else {
                           check(keys(v) == take(l, N), m, "throw: bad_alloc as the elements pass N: the first N held");
                       }
                   },
                   [&] { check(assigned_part(keys(v), l, was), m, "throw: the first replaced by the range's, the others as they were, or the range's made so far"); });
        }

        // assign(n, value): n copies of value as it was at entry; bad_alloc
        // when n > N, before anything changes
        constexpr void assign(size_type n, const T& value) {
            const char* m = "assign(n, value)";
            const Keys was = keys(v);
            const long x = Observe<T>::key(value);
            long made = _made();
            _guard(m, n > N, [&] { v.assign(n, value); },
                   [&] { check(keys(v) == repeat(n, x), m, "post: n copies of value as it was at entry"); },
                   [&] {
                       check(keys(v) == was, m, "throw: bad_alloc before anything changes");
                       check(_made() == made, m, "throw: bad_alloc before anything is made");
                   },
                   [&] { check(n > N || assigned_part(keys(v), repeat(n, x), was), m, "throw: valid elements, some of them assigned"); });
        }

        constexpr void assign(std::initializer_list<T> ilist) {
            const char* m = "assign(ilist)";
            const Keys was = keys(v), l = keys_of_range(ilist.begin(), ilist.end());
            long made = _made();
            _guard(m, l.n > N, [&] { v.assign(ilist); },
                   [&] { check(keys(v) == l, m, "post: the list's elements in order"); },
                   [&] {
                       check(keys(v) == was, m, "throw: bad_alloc before anything changes");
                       check(_made() == made, m, "throw: bad_alloc before anything is made");
                   },
                   [&] { check(assigned_part(keys(v), l, was), m, "throw: valid elements, some of them assigned"); });
        }

        // at(pos): the element pos; out_of_range when pos >= n, nothing changes
        constexpr reference at(size_type pos) { return _at(*this, pos); }
        constexpr const_reference at(size_type pos) const { return _at(*this, pos); }

        // operator[], front, back: pre pos < n (n > 0); post the element pos, 0, n - 1
        constexpr reference operator[](size_type pos) noexcept { return _index(*this, pos, "operator[]"); }
        constexpr const_reference operator[](size_type pos) const noexcept { return _index(*this, pos, "operator[] const"); }
        constexpr reference front() noexcept { check(!v.empty(), "front()", "pre: not empty"); return _same(v.front(), v.data(), "front()"); }
        constexpr const_reference front() const noexcept { check(!v.empty(), "front() const", "pre: not empty"); return _same(v.front(), v.data(), "front() const"); }
        constexpr reference back() noexcept { check(!v.empty(), "back()", "pre: not empty"); return _same(v.back(), v.data() + (v.size() - 1), "back()"); }
        constexpr const_reference back() const noexcept { check(!v.empty(), "back() const", "pre: not empty"); return _same(v.back(), v.data() + (v.size() - 1), "back() const"); }

        // data(): the address of slot 0 (nullptr for N == 0); the elements at [data(), data() + n)
        constexpr T* data() noexcept { return _data(*this, "data()"); }
        constexpr const T* data() const noexcept { return _data(*this, "data() const"); }

        // as_span(): the n elements in place
        sgcl::span<T> as_span() noexcept {
            auto s = v.as_span();
            check(s.data() == v.data() && s.size() == v.size(), "as_span()", "post: a span of the elements in place");
            return s;
        }
        sgcl::span<const T> as_span() const noexcept {
            auto s = v.as_span();
            check(s.data() == v.data() && s.size() == v.size(), "as_span() const", "post: a span of the elements in place");
            return s;
        }

        // iterators: begin at slot 0, end at slot n; the reverse ones their reverse
        constexpr iterator begin() noexcept { auto i = v.begin(); check(i == iterator(v.data()), "begin()", "post: at slot 0"); return i; }
        constexpr const_iterator begin() const noexcept { auto i = v.begin(); check(i == const_iterator(v.data()), "begin() const", "post: at slot 0"); return i; }
        constexpr const_iterator cbegin() const noexcept { auto i = v.cbegin(); check(i == const_iterator(v.data()), "cbegin()", "post: at slot 0"); return i; }
        constexpr iterator end() noexcept { auto i = v.end(); check(i - v.begin() == difference_type(v.size()), "end()", "post: at slot size()"); return i; }
        constexpr const_iterator end() const noexcept { auto i = v.end(); check(i - v.begin() == difference_type(v.size()), "end() const", "post: at slot size()"); return i; }
        constexpr const_iterator cend() const noexcept { auto i = v.cend(); check(i - v.cbegin() == difference_type(v.size()), "cend()", "post: at slot size()"); return i; }
        constexpr reverse_iterator rbegin() noexcept { auto i = v.rbegin(); check(i.base() == v.end(), "rbegin()", "post: reverse of end()"); return i; }
        constexpr const_reverse_iterator rbegin() const noexcept { auto i = v.rbegin(); check(i.base() == v.end(), "rbegin() const", "post: reverse of end()"); return i; }
        constexpr const_reverse_iterator crbegin() const noexcept { auto i = v.crbegin(); check(i.base() == v.cend(), "crbegin()", "post: reverse of end()"); return i; }
        constexpr reverse_iterator rend() noexcept { auto i = v.rend(); check(i.base() == v.begin(), "rend()", "post: reverse of begin()"); return i; }
        constexpr const_reverse_iterator rend() const noexcept { auto i = v.rend(); check(i.base() == v.begin(), "rend() const", "post: reverse of begin()"); return i; }
        constexpr const_reverse_iterator crend() const noexcept { auto i = v.crend(); check(i.base() == v.cbegin(), "crend()", "post: reverse of begin()"); return i; }

        // size and capacity
        constexpr bool empty() const noexcept { const bool e = v.empty(); check(e == (v.end() == v.begin()), "empty()", "post: size() == 0"); return e; }
        constexpr size_type size() const noexcept { const auto n = v.size(); check(n <= N && v.end() - v.begin() == difference_type(n), "size()", "post: the count of elements, at most N"); return n; }
        static constexpr size_type max_size() noexcept { const auto n = V::max_size(); check(n == N, "max_size()", "post: N"); return n; }
        static constexpr size_type capacity() noexcept { const auto n = V::capacity(); check(n == N, "capacity()", "post: N"); return n; }

        // resize(n[, value]): n elements, the first min(n, size()) untouched,
        // new ones T() or copies of value as it was at entry; bad_alloc when
        // n > N, before anything changes; a throw of T's: the elements made
        // before it stay
        constexpr void resize(size_type n) {
            const char* m = "resize(n)";
            const Keys was = keys(v);
            const Keys want = n > N ? Keys{} : cat(take(was, n), repeat(n > was.n ? n - was.n : 0, Observe<T>::default_key()));
            long made = _made();
            const Slots bytes = slots_at_entry(v);
            _guard(m, n > N, [&] { v.resize(n); },
                   [&] {
                       check(keys(v) == want, m, "post: the first ones kept, T() appended or the last destroyed");
                       slots_left(v, bytes, was.n, m);
                   },
                   [&] {
                       check(keys(v) == was, m, "throw: bad_alloc before anything changes");
                       check(_made() == made, m, "throw: bad_alloc before anything is made");
                   },
                   [&] { check(is_prefix(was, keys(v)) && is_prefix(keys(v), want), m, "throw: the elements made before it stay"); });
        }
        constexpr void resize(size_type n, const T& value) {
            const char* m = "resize(n, value)";
            const Keys was = keys(v);
            const long x = Observe<T>::key(value);
            const Keys want = n > N ? Keys{} : cat(take(was, n), repeat(n > was.n ? n - was.n : 0, x));
            long made = _made();
            const Slots bytes = slots_at_entry(v);
            _guard(m, n > N, [&] { v.resize(n, value); },
                   [&] {
                       check(keys(v) == want, m, "post: the first ones kept, copies of value appended or the last destroyed");
                       slots_left(v, bytes, was.n, m);
                   },
                   [&] {
                       check(keys(v) == was, m, "throw: bad_alloc before anything changes");
                       check(_made() == made, m, "throw: bad_alloc before anything is made");
                   },
                   [&] { check(is_prefix(was, keys(v)) && is_prefix(keys(v), want), m, "throw: the elements made before it stay"); });
        }

        // reserve(n): bad_alloc exactly when n > N; shrink_to_fit: nothing
        static constexpr void reserve(size_type n) {
            try {
                V::reserve(n);
            } catch (const std::bad_alloc&) {
                check(n > N, "reserve(n)", "throw: bad_alloc only when n > N");
                throw;
            }
            check(n <= N, "reserve(n)", "throw: bad_alloc when n > N");
        }
        static constexpr void shrink_to_fit() noexcept { V::shrink_to_fit(); check(V::capacity() == N, "shrink_to_fit()", "post: nothing changes (the vector has no allocation)"); }

        // emplace_back(args): bad_alloc when n == N, nothing changes; post
        // element n is T(args...), a reference to it; a throw of T's: nothing
        // changes
        template<class... Args>
        constexpr reference emplace_back(Args&&... args) {
            return _push("emplace_back(args)", false, [&]() -> reference { return v.emplace_back(std::forward<Args>(args)...); }, made_key<T>(args...));
        }
        constexpr reference push_back(const T& value) {
            return _push("push_back(const T&)", false, [&]() -> reference { return v.push_back(value); }, Observe<T>::key(value));
        }
        constexpr reference push_back(T&& value) {
            return _push("push_back(T&&)", false, [&]() -> reference { return v.push_back(std::move(value)); }, Observe<T>::key(value));
        }

        // try_emplace_back(args): n == N: nullptr, nothing made, the arguments
        // untouched; else as emplace_back
        template<class... Args>
        constexpr pointer try_emplace_back(Args&&... args) {
            return _try_push("try_emplace_back(args)", [&] { return v.try_emplace_back(std::forward<Args>(args)...); }, made_key<T>(args...), [&] { return Keys{}; });
        }
        constexpr pointer try_push_back(const T& value) {
            return _try_push("try_push_back(const T&)", [&] { return v.try_push_back(value); }, Observe<T>::key(value), [&] { Keys k; k.push(Observe<T>::key(value)); return k; });
        }
        constexpr pointer try_push_back(T&& value) {
            return _try_push("try_push_back(T&&)", [&] { return v.try_push_back(std::move(value)); }, Observe<T>::key(value), [&] { Keys k; k.push(Observe<T>::key(value)); return k; });
        }

        // unchecked_emplace_back(args): pre n < N; post as emplace_back
        template<class... Args>
        constexpr reference unchecked_emplace_back(Args&&... args) {
            check(v.size() < N, "unchecked_emplace_back(args)", "pre: size() < N");
            return _push("unchecked_emplace_back(args)", true, [&]() -> reference { return v.unchecked_emplace_back(std::forward<Args>(args)...); }, made_key<T>(args...));
        }
        constexpr reference unchecked_push_back(const T& value) {
            check(v.size() < N, "unchecked_push_back(const T&)", "pre: size() < N");
            return _push("unchecked_push_back(const T&)", true, [&]() -> reference { return v.unchecked_push_back(value); }, Observe<T>::key(value));
        }
        constexpr reference unchecked_push_back(T&& value) {
            check(v.size() < N, "unchecked_push_back(T&&)", "pre: size() < N");
            return _push("unchecked_push_back(T&&)", true, [&]() -> reference { return v.unchecked_push_back(std::move(value)); }, Observe<T>::key(value));
        }

        // append_range(r): the range's elements appended; bad_alloc when they
        // do not all fit: a sized range is measured first and nothing is
        // appended, else the elements that fitted stay; a throw of T's: those
        // appended before it stay
        template<sgcl::detail::CompatibleRange<T> R>
        constexpr void append_range(R&& r) {
            const char* m = "append_range(r)";
            const Keys was = keys(v), want = cat(was, keys_of_range(std::ranges::begin(r), std::ranges::end(r)));
            long made = _made();
            _guard(m, want.n > N, [&] { v.append_range(std::forward<R>(r)); },
                   [&] { check(keys(v) == want, m, "post: the range's elements appended in order"); },
                   [&] {
                       if constexpr (std::ranges::sized_range<R>) {
                           check(keys(v) == was, m, "throw: bad_alloc for a sized range before anything is appended");
                           check(_made() == made, m, "throw: bad_alloc for a sized range: measured first, nothing made");
                       } else {
                           check(keys(v) == take(want, N), m, "throw: bad_alloc: the elements that fitted stay");
                       }
                   },
                   [&] { check(is_prefix(was, keys(v)) && is_prefix(keys(v), want), m, "throw: the elements appended before it stay"); });
        }

        // try_append_range(r): as many as fit appended; returns the iterator
        // to the first left out
        template<sgcl::detail::CompatibleRange<T> R>
        constexpr std::ranges::borrowed_iterator_t<R> try_append_range(R&& r) {
            const char* m = "try_append_range(r)";
            const Keys was = keys(v), all = keys_of_range(std::ranges::begin(r), std::ranges::end(r));
            const size_t fit = all.n < N - was.n ? all.n : N - was.n;
            const Keys want = cat(was, take(all, fit));
            try {
                auto it = v.try_append_range(r);
                check(keys(v) == want, m, "post: as many of the range's elements as fit appended in order");
                if constexpr (std::forward_iterator<decltype(it)>) {
                    check(size_t(std::ranges::distance(std::ranges::begin(r), it)) == fit, m, "post: the iterator to the first element left out");
                }
                invariant(v, m);
                return it;
            } catch (...) {
                check(is_prefix(was, keys(v)) && is_prefix(keys(v), want), m, "throw: the elements appended before it stay");
                invariant(v, m);
                throw;
            }
        }

        // pop_back(): pre n > 0; post the last element removed
        constexpr void pop_back() noexcept {
            const char* m = "pop_back()";
            check(!v.empty(), m, "pre: not empty");
            const Keys was = keys(v);
            const Slots bytes = slots_at_entry(v);
            v.pop_back();
            check(keys(v) == take(was, was.n - 1), m, "post: the last element removed, the others untouched");
            slots_left(v, bytes, was.n, m);
            invariant(v, m);
        }

        // emplace(pos, args), insert(pos, value): pre pos in [begin(), end()];
        // bad_alloc when n == N, nothing changes; post T(args...) at pos, the
        // old [at, n) after it; a throw of T's while it is made: nothing
        // changes; while the elements turn: every element valid (n' = n + 1)
        template<class... Args>
        constexpr iterator emplace(const_iterator pos, Args&&... args) {
            return _insert("emplace(pos, args)", pos, 1, false, [&](const_iterator p) { return v.emplace(p, std::forward<Args>(args)...); }, [&] { return repeat(1, made_key<T>(args...)); }, false);
        }
        constexpr iterator insert(const_iterator pos, const T& value) {
            return _insert("insert(pos, const T&)", pos, 1, false, [&](const_iterator p) { return v.insert(p, value); }, [&] { return repeat(1, Observe<T>::key(value)); }, true);
        }
        constexpr iterator insert(const_iterator pos, T&& value) {
            return _insert("insert(pos, T&&)", pos, 1, false, [&](const_iterator p) { return v.insert(p, std::move(value)); }, [&] { return repeat(1, Observe<T>::key(value)); }, true);
        }
        // insert(pos, n, value): bad_alloc when n > N - size(), before anything
        // is made; post n copies of value as it was at entry at pos; a throw
        // of T's while the copies are made: the vector as it was
        constexpr iterator insert(const_iterator pos, size_type n, const T& value) {
            return _insert("insert(pos, n, value)", pos, n, true, [&](const_iterator p) { return v.insert(p, n, value); }, [&] { return repeat(n, Observe<T>::key(value)); }, true);
        }
        // insert(pos, first, last), insert_range(pos, r), insert(pos, ilist):
        // the range's elements at pos; bad_alloc when they do not fit and a
        // throw of T's while they are made: the vector as it was; the list,
        // iterators that measure their distance and a sized range checked
        // before anything is made
        template<std::input_iterator InputIt>
        constexpr iterator insert(const_iterator pos, InputIt first, InputIt last) {
            const Keys l = keys_of_range(first, last);
            return _insert("insert(pos, first, last)", pos, l.n, std::sized_sentinel_for<InputIt, InputIt>, [&](const_iterator p) { return v.insert(p, first, last); }, [&] { return l; }, true);
        }
        template<sgcl::detail::CompatibleRange<T> R>
        constexpr iterator insert_range(const_iterator pos, R&& r) {
            const Keys l = keys_of_range(std::ranges::begin(r), std::ranges::end(r));
            return _insert("insert_range(pos, r)", pos, l.n, std::ranges::sized_range<R>, [&](const_iterator p) { return v.insert_range(p, std::forward<R>(r)); }, [&] { return l; }, true);
        }
        constexpr iterator insert(const_iterator pos, std::initializer_list<T> ilist) {
            const Keys l = keys_of_range(ilist.begin(), ilist.end());
            return _insert("insert(pos, ilist)", pos, l.n, true, [&](const_iterator p) { return v.insert(p, ilist); }, [&] { return l; }, true);
        }

        // erase(pos), erase(first, last): pre iterators of this vector, first
        // <= last (pos < end()); post the old [b, n) at [a, ...), [0, a)
        // untouched; returns the iterator to index a; a throw of T's: n' = n,
        // every element valid
        constexpr iterator erase(const_iterator pos) {
            const char* m = "erase(pos)";
            const size_t a = size_t(pos - v.cbegin());
            check(a < v.size(), m, "pre: pos in [begin(), end())");
            return _erase(m, a, a + 1, [&] { return v.erase(pos); });
        }
        constexpr iterator erase(const_iterator first, const_iterator last) {
            const char* m = "erase(first, last)";
            const size_t a = size_t(first - v.cbegin()), b = size_t(last - v.cbegin());
            check(a <= b && b <= v.size(), m, "pre: begin() <= first <= last <= end()");
            return _erase(m, a, b, [&] { return v.erase(first, last); });
        }

        // swap(other): each holds what the other held; a throw of T's: both
        // valid (the page states no more)
        constexpr void swap(checked& other) noexcept(noexcept(std::declval<V&>().swap(std::declval<V&>()))) {
            const char* m = "swap(other)";
            const Keys a = keys(v), b = keys(other.v);
            try {
                v.swap(other.v);
            } catch (...) {
                invariant(v, m);
                invariant(other.v, m);
                throw;
            }
            check(keys(v) == b && keys(other.v) == a, m, "post: each holds what the other held");
            invariant(v, m);
            invariant(other.v, m);
        }
        friend constexpr void swap(checked& a, checked& b) noexcept(noexcept(a.swap(b))) {
            const char* m = "swap(a, b)";
            const Keys ka = keys(a.v), kb = keys(b.v);
            try {
                swap_of(a.v, b.v);
            } catch (...) {
                invariant(a.v, m);
                invariant(b.v, m);
                throw;
            }
            check(keys(a.v) == kb && keys(b.v) == ka, m, "post: each holds what the other held");
            invariant(a.v, m);
            invariant(b.v, m);
        }

        // clear(): post empty
        constexpr void clear() noexcept {
            const size_t was_n = v.size();
            const Slots bytes = slots_at_entry(v);
            v.clear();
            check(v.size() == 0, "clear()", "post: empty");
            slots_left(v, bytes, was_n, "clear()");
            invariant(v, "clear()");
        }

        // erase(c, value): post the elements equal to value as it was at entry
        // removed, the others in order; their count. A throw: the size kept,
        // every element valid
        template<class U>
        friend constexpr size_t erase(checked& c, const U& value) {
            const char* m = "erase(c, value)";
            const Keys was = keys(c.v);
            Keys want;
            {
                [[maybe_unused]] Quiet q;
                for (size_t i = 0; i < c.v.size(); ++i) {
                    if (!(c.v.data()[i] == value)) {
                        want.push(was.k[i]);
                    }
                }
            }
            // a value that is an element of the vector is exchanged forward
            // as the elements move (erase_if.md), so a slot past the new size
            // may hold it: the slots are compared only for another value
            bool inside = false;
            if constexpr (std::is_same_v<U, T>) {
                if (!std::is_constant_evaluated()) {
                    const T* p = std::addressof(value);
                    inside = !std::less<const T*>()(p, c.v.data()) && std::less<const T*>()(p, c.v.data() + c.v.size());
                }
            }
            const Slots bytes = slots_at_entry<LeftByShift>(c.v);
            // erase_if.md (1): for a T that can be swapped no copy of the
            // value is made, observed where the element counts its copies
            constexpr bool Counts = std::is_same_v<U, T> && std::is_swappable_v<T> && requires { Observe<T>::copies(); };
            long copies0 = 0;
            if constexpr (Counts) {
                copies0 = Observe<T>::copies();
            }
            size_t n = 0;
            try {
                n = sgcl::erase(c.v, value);
            } catch (...) {
                check(c.v.size() == was.n, m, "throw: the vector keeps its size");
                invariant(c.v, m);
                throw;
            }
            if constexpr (Counts) {
                check(Observe<T>::copies() == copies0, m, "post: no copy of the value made");
            }
            check(keys(c.v) == want, m, "post: the elements equal to value as it was at entry removed, the others in order");
            if (!inside) {
                slots_left<LeftByShift>(c.v, bytes, was.n, m);
            }
            check(n == was.n - want.n, m, "post: the count removed");
            invariant(c.v, m);
            return n;
        }

        // erase_if(c, pred): post the elements pred accepts removed, the others
        // in order; their count. A throw: the size kept, every element valid
        template<class Pred>
        friend constexpr size_t erase_if(checked& c, Pred pred) {
            const char* m = "erase_if(c, pred)";
            const Keys was = keys(c.v);
            Keys want;
            {
                [[maybe_unused]] Quiet q;
                for (size_t i = 0; i < c.v.size(); ++i) {
                    if (!pred(c.v.data()[i])) {
                        want.push(was.k[i]);
                    }
                }
            }
            const Slots bytes = slots_at_entry<LeftByShift>(c.v);
            size_t n = 0;
            try {
                n = sgcl::erase_if(c.v, pred);
            } catch (...) {
                check(c.v.size() == was.n, m, "throw: the vector keeps its size");
                invariant(c.v, m);
                throw;
            }
            check(keys(c.v) == want, m, "post: the elements pred accepts removed, the others in order");
            slots_left<LeftByShift>(c.v, bytes, was.n, m);
            check(n == was.n - want.n, m, "post: the count removed");
            invariant(c.v, m);
            return n;
        }

        // operator==, operator<=> (mixin::comparable, operator_cmp.md): the
        // elements compared lexicographically; neither changes either vector
        friend constexpr bool operator==(const checked& a, const checked& b) requires std::equality_comparable<T> {
            const char* m = "operator==";
            const Keys ka = keys(a.v), kb = keys(b.v);
            const bool r = a.v == b.v;
            check(r == (ka == kb), m, "post: equal exactly when the elements are, in order");
            check(keys(a.v) == ka && keys(b.v) == kb, m, "post: neither vector changes");
            return r;
        }
        friend constexpr auto operator<=>(const checked& a, const checked& b) requires std::three_way_comparable<T> {
            const char* m = "operator<=>";
            const Keys ka = keys(a.v), kb = keys(b.v);
            const auto r = a.v <=> b.v;
            size_t i = 0;
            while (i < ka.n && i < kb.n && ka.k[i] == kb.k[i]) {
                ++i;
            }
            const int want = i < ka.n && i < kb.n ? (ka.k[i] < kb.k[i] ? -1 : 1) : ka.n < kb.n ? -1 : ka.n > kb.n ? 1 : 0;
            check(want < 0 ? r < 0 : want > 0 ? r > 0 : r == 0, m, "post: the lexicographic order of the elements, the shorter first on a common prefix");
            check(keys(a.v) == ka && keys(b.v) == kb, m, "post: neither vector changes");
            return r;
        }

        // The vector, for building states and for the observers
        constexpr V& raw() noexcept { return v; }
        constexpr const V& raw() const noexcept { return v; }

    private:
        union {
            V v;
        };
        // I5's guard: bytes of a known pattern right after the vector
        struct Guard {
            static constexpr unsigned char Pattern = 0xa5;
            static constexpr size_t Size = 32;
            unsigned char b[Size];
            constexpr Guard() noexcept : b{} {
                for (size_t i = 0; i < Size; ++i) {
                    b[i] = Pattern;
                }
            }
            constexpr Guard(const Guard&) noexcept : Guard() {}
            constexpr Guard& operator=(const Guard&) noexcept { return *this; }
            static bool intact(const unsigned char* p) noexcept {
                bool ok = true;
                for (size_t i = 0; i < Size; ++i) {
                    ok = ok && p[i] == Pattern;
                }
                return ok;
            }
        };
        Guard _after;

        struct Tag {};

        // The checking constructor: due, bad_alloc is due; want, the elements
        // after; measured, a bad_alloc comes before any element is made; make,
        // the vector's constructor; after, the clauses about the other vector;
        // thrown, those clauses on a throw (a parameter lives into the
        // handlers of a constructor's function-try-block, [except.handle])
        struct Nothing {
            constexpr void operator()() const noexcept {}
        };
        template<class Make, class After, class Thrown = Nothing>
        constexpr checked(Tag, const char* m, const void* self, bool due, Keys want, bool measured, Make make, After after,
                          Thrown thrown = Thrown{}) try
            : v((_note(), make())) {
            check(!due, m, "throw: bad_alloc where the contract says it is due");
            check(keys(v) == want, m, "post: the elements the constructor names, in order");
            after();
            invariant(v, m);
        } catch (const std::bad_alloc&) {
            check(due, m, "throw: bad_alloc only when the elements are more than N");
            check(Observe<T>::slots_ok(_slots(self), 0, N), m, "throw: no element left alive");
            if (measured) {
                check(Observe<T>::made() == _noted(), m, "throw: bad_alloc before anything is made");
            }
            thrown();
        } catch (...) {
            check(Observe<T>::slots_ok(_slots(self), 0, N), m, "throw: the elements made so far destroyed");
            thrown();
        }

        // the count of elements made, at the start of a constructor (run time;
        // a static, as a constructor's handler reads no member)
        static constexpr int _note() {
            if (!std::is_constant_evaluated()) {
                _noted() = Observe<T>::made();
            }
            return 0;
        }
        static long& _noted() {
            static long n = 0;
            return n;
        }

        // The count of elements made, at run time. Its locals are not const: a
        // const integral initialised by a constant expression is evaluated as
        // one ([expr.const] 2: manifestly constant-evaluated), where _made()
        // gives 0
        static constexpr long _made() {
            if (std::is_constant_evaluated()) {
                return 0;
            }
            return Observe<T>::made();
        }

        // the slots' address from the object's (the anonymous union is the
        // first member, the elements the storage's first bytes): read only at
        // run time, in a constructor's handler, where the vector never existed
        static const T* _slots(const void* self) noexcept {
            if constexpr (N == 0) {
                return nullptr;
            } else {
                return static_cast<const T*>(self);
            }
        }
        const T* _slots() const noexcept {
            return _slots(static_cast<const void*>(this));
        }

        template<class F, class Post, class OnAlloc, class OnT>
        constexpr void _guard(const char* m, bool alloc_due, F f, Post post, OnAlloc on_alloc, OnT on_t) {
            try {
                f();
            } catch (const std::bad_alloc&) {
                check(alloc_due, m, "throw: bad_alloc only when the contract says");
                on_alloc();
                invariant(v, m);
                throw;
            } catch (...) {
                on_t();
                invariant(v, m);
                throw;
            }
            check(!alloc_due, m, "throw: bad_alloc where the contract says it is due");
            post();
            invariant(v, m);
        }

        template<class F>
        constexpr reference _push(const char* m, bool unchecked, F f, long k) {
            const Keys was = keys(v);
            const bool full = was.n == N;
            try {
                T& r = f();
                check(!full || unchecked, m, "throw: bad_alloc when full");
                check(keys(v) == cat(was, repeat(1, k)), m, "post: the new element at the end, the others untouched");
                check(&r == v.data() + was.n, m, "post: a reference to the new element");
                invariant(v, m);
                return r;
            } catch (const std::bad_alloc&) {
                check(full, m, "throw: bad_alloc only when full");
                check(keys(v) == was, m, "throw: bad_alloc, nothing changes");
                invariant(v, m);
                throw;
            } catch (...) {
                check(keys(v) == was, m, "throw: a throw of T's leaves the vector as it was");
                invariant(v, m);
                throw;
            }
        }

        template<class F, class Arg>
        constexpr pointer _try_push(const char* m, F f, long k, Arg arg) {
            const Keys was = keys(v);
            const Keys a0 = arg();
            try {
                T* p = f();
                if (was.n == N) {
                    check(p == nullptr, m, "post: nullptr when full");
                    check(keys(v) == was, m, "post: nothing made when full");
                    check(arg() == a0, m, "post: the argument untouched when full");
                } else {
                    check(p == v.data() + was.n, m, "post: a pointer to the new element");
                    check(keys(v) == cat(was, repeat(1, k)), m, "post: the new element at the end, the others untouched");
                }
                invariant(v, m);
                return p;
            } catch (...) {
                check(keys(v) == was, m, "throw: a throw of T's leaves the vector as it was");
                invariant(v, m);
                throw;
            }
        }

        // measured: a bad_alloc comes before anything is made; last_first:
        // the page states the order in which the elements made are destroyed
        // on a throw of T's (insert.md: "the elements made so far destroyed,
        // the last first"; insert_range.md: "as for insert"), observed where the element logs its destruction
        // (Observe<T>::destroy_log, the domain's E)
        template<class F, class Made>
        constexpr iterator _insert(const char* m, const_iterator pos, size_t count, bool measured, F f, Made made, bool last_first) {
            constexpr bool Logs = requires(const T* p) { Observe<T>::destroy_log(true); Observe<T>::destroyed_last_first(p, p); };
            if constexpr (Logs) {
                Observe<T>::destroy_log(last_first);
            }
            const size_t at = size_t(pos - v.cbegin());
            check(at <= v.size(), m, "pre: pos in [begin(), end()]");
            const Keys was = keys(v);
            const bool fits = count <= N - was.n;
            const Keys want = fits ? ins(was, at, made()) : Keys{};
            long made0 = _made();
            try {
                iterator it = f(pos);
                if constexpr (Logs) {
                    Observe<T>::destroy_log(false);
                }
                check(fits, m, "throw: bad_alloc when the new elements do not fit");
                check(keys(v) == want, m, "post: the new elements at pos, the old [pos, end()) after them, [0, pos) untouched");
                check(it - v.begin() == difference_type(at), m, "post: an iterator to the first element inserted");
                invariant(v, m);
                return it;
            } catch (const std::bad_alloc&) {
                if constexpr (Logs) {
                    Observe<T>::destroy_log(false);
                }
                check(!fits, m, "throw: bad_alloc only when the new elements do not fit");
                check(keys(v) == was, m, "throw: bad_alloc: the vector as it was");
                check(!measured || _made() == made0, m, "throw: bad_alloc checked before anything is made");
                invariant(v, m);
                throw;
            } catch (...) {
                // T's: while the new elements are made the vector is as it was;
                // once all are made only their turning into place can throw,
                // and every element is valid (the order unspecified)
                check(keys(v) == was || v.size() == was.n + count, m, "throw: a throw of T's while the elements are made leaves the vector as it was");
                if constexpr (Logs) {
                    Observe<T>::destroy_log(false);
                    if (last_first && v.size() == was.n) {
                        check(Observe<T>::destroyed_last_first(v.data(), v.data() + N), m, "throw: the elements made so far destroyed, the last first");
                    }
                }
                invariant(v, m);
                throw;
            }
        }

        template<class F>
        constexpr iterator _erase(const char* m, size_t a, size_t b, F f) {
            const Keys was = keys(v);
            const Slots bytes = slots_at_entry<LeftByShift>(v);
            try {
                iterator it = f();
                check(keys(v) == cut(was, a, b), m, "post: [first, last) removed, the others in order");
                slots_left<LeftByShift>(v, bytes, was.n, m);
                check(it - v.begin() == difference_type(a), m, "post: an iterator to the element after the last removed");
                invariant(v, m);
                return it;
            } catch (...) {
                check(v.size() == was.n, m, "throw: a throw of T's: the size kept, every element valid");
                invariant(v, m);
                throw;
            }
        }

        template<class Self>
        static constexpr decltype(auto) _at(Self& self, size_type pos) {
            const Keys was = keys(self.v);
            try {
                decltype(auto) r = self.v.at(pos);
                check(pos < was.n, "at(pos)", "throw: out_of_range when pos >= size()");
                check(&r == self.v.data() + pos, "at(pos)", "post: the element pos");
                return r;
            } catch (const std::out_of_range&) {
                check(pos >= was.n, "at(pos)", "throw: out_of_range only when pos >= size()");
                check(keys(self.v) == was, "at(pos)", "throw: nothing changes");
                throw;
            }
        }

        template<class Self>
        static constexpr decltype(auto) _index(Self& self, size_type pos, const char* m) {
            check(pos < self.v.size(), m, "pre: pos < size()");
            decltype(auto) r = self.v[pos];
            check(&r == self.v.data() + pos, m, "post: the element pos");
            return r;
        }

        template<class R, class P>
        static constexpr R& _same(R& r, P p, const char* m) {
            check(&r == p, m, "post: the element named");
            return r;
        }

        template<class Self>
        static constexpr auto _data(Self& self, const char* m) {
            auto p = self.v.data();
            if constexpr (N == 0) {
                check(p == nullptr, m, "post: nullptr for N == 0");
            } else {
                // data.md: the elements lie inside the vector; at run time the
                // N slots from p lie within the object's bytes
                bool inside = p != nullptr;
                if (!std::is_constant_evaluated()) {
                    const std::less<const void*> before;
                    const auto* lo = reinterpret_cast<const unsigned char*>(&self.v);
                    const auto* first = reinterpret_cast<const unsigned char*>(p);
                    inside = inside && !before(first, lo) && !before(lo + sizeof(V), first + N * sizeof(T));
                }
                check(inside, m, "post: the address of slot 0, inside the vector");
            }
            return p;
        }
    };
}
