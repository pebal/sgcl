//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>

#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <ranges>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1 {
    // The result of a search that finds nothing: the position that is no position
    inline constexpr size_t npos = SIZE_MAX;

    namespace detail {
        // What the standard containers ask of an element for their own
        // == and <=>: an == (not the whole of std::equality_comparable,
        // whose != a type with a converting == cannot always form), a <
        // alone when there is no <=> (synth-three-way)
        template<class T>
        concept EqualComparable = requires(const T& a, const T& b) {
            { a == b } -> std::convertible_to<bool>;
        };

        template<class T>
        concept LessOrdered = requires(const T& a, const T& b) {
            { a < b } -> std::convertible_to<bool>;
        };

        // The type, without its reference and cv, is one of the list: the
        // requires-clause of a form that takes only some members of a family
        // (tls::identity::from_key: the keys TLS signs with)
        template<class T, class... U>
        concept OneOf = (std::same_as<std::remove_cvref_t<T>, U> || ...);
    }

    // The requirements (namespace req): what a parameter of a library
    // function asks of its argument, and what the methods of a provider
    // ask of the class that carries them. A family is asked for by its
    // declaration, req::declares<T, F> (family.h): nominal, it asks
    // whether the type lists the tag in its `families` line and meets the
    // tag's contract, never whether the type happens to have the right
    // members, so that only what said "I am enumerable" passes and the
    // error for what did not is one line at the call; there are no
    // per-family aliases (DESIGN 726 point 4, 734). A requirement of a
    // value (equatable, comparable) is structural, because a value need
    // not be the library's: an int, a std::pair, a class with <=> of its
    // own pass on what they can do. A container passes the same way:
    // mixin::comparable gives it == and <=> only for elements that
    // compare, so a vector of a type without == is not equatable, though
    // it carries the provider. Used in the abbreviated
    // form as a parameter: `size_t count_odd(const
    // req::declares<family::enumerable<>> auto& r)`.
    namespace req {
        // Values
        template<class T>
        concept equatable = detail::EqualComparable<T>;

        template<class T>
        concept comparable = std::three_way_comparable<T> || detail::LessOrdered<T>;
    }

    namespace detail {
        // The requirements of the providers' methods on the elements of
        // the class that carries them, named once
        template<class R>
        concept EquatableElements = req::equatable<std::ranges::range_value_t<R>>;

        template<class R>
        concept ComparableElements = req::comparable<std::ranges::range_value_t<R>>;

        // What the container provider asks of the class's iterators where a
        // path depends on their category (MIXINS.md §6): the iterator of the
        // non-const walk (D&) for the sorts and reverse, of the const walk
        // (const D&) for last_index_of
        template<class R>
        concept Bidirectional = std::bidirectional_iterator<std::ranges::iterator_t<R&>>;

        template<class R>
        concept RandomAccess = std::random_access_iterator<std::ranges::iterator_t<R&>>;

        template<class R>
        concept Contiguous = std::contiguous_iterator<std::ranges::iterator_t<R&>>;

        // What find_if gives for an iterator: a pointer to the element, or
        // the value found in an optional where the iterator gives values
        // (range(n), the runes of a text); the copy of the value the one
        // step that may throw
        template<class It>
        struct FoundOf {
            using type = optional<std::iter_value_t<It>>;
        };

        template<class It>
        requires std::is_lvalue_reference_v<std::iter_reference_t<It>>
        struct FoundOf<It> {
            using type = std::remove_reference_t<std::iter_reference_t<It>>*;
        };

        template<class It>
        using Found = typename FoundOf<It>::type;

        template<class It>
        inline constexpr bool nothrow_found = std::is_lvalue_reference_v<std::iter_reference_t<It>> || std::is_nothrow_constructible_v<std::iter_value_t<It>, std::iter_reference_t<It>>;

        template<class F, class R>
        concept ElementPredicate = std::predicate<F&, std::ranges::range_reference_t<const R>>;

        template<class F, class R>
        concept ElementVisitor = std::invocable<F&, std::ranges::range_reference_t<R>>;

        // A projection of the elements to a key that has < (sort_by)
        template<class F, class R>
        concept ElementKey = ElementVisitor<F, R> && req::comparable<std::remove_cvref_t<std::invoke_result_t<F&, std::ranges::range_reference_t<R>>>>;

        template<class Cmp, class R>
        concept ElementOrder = std::strict_weak_order<Cmp&, std::ranges::range_reference_t<const R>, std::ranges::range_reference_t<const R>>;

        // When the mixins' methods cannot throw: the element's < and ==
        // with what it is compared to, and the caller's predicate, visitor
        // or comparator called on the elements (taken by value, so copied
        // too); a sort's moves and swaps of the elements. The methods are
        // noexcept as far as these are: nothing else they do can throw.
        // Read in the methods' noexcept only, where R is complete
        template<class R>
        using ElementValue = std::ranges::range_value_t<R>;

        template<class R>
        using ElementReference = std::ranges::range_reference_t<R>;

        template<class A, class B = A>
        inline constexpr bool nothrow_less = noexcept(bool(std::declval<const A&>() < std::declval<const B&>()));

        template<class A, class B = A>
        inline constexpr bool nothrow_equal = noexcept(bool(std::declval<const A&>() == std::declval<const B&>()));

        template<class F, class... A>
        inline constexpr bool nothrow_callback = std::is_nothrow_copy_constructible_v<F> && std::is_nothrow_invocable_v<F&, A...>;

        template<class T>
        inline constexpr bool nothrow_permutable = std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T> && std::is_nothrow_swappable_v<T>;
    }
}
