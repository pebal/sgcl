//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The families (DESIGN 734): a family is a declaration and a contract, never
// a base. A class declares its families in one line in its body,
//
//     using families = sgcl::families<family::contiguous<int>, family::sequence<int>>;
//
// and a type the program cannot change gets the same line from a
// specialization of family_traits. A tag (namespace family, this header for
// core's, <module>/family.h for a module's) carries its contract, a
// requires-expression over the full class, and what it implies. Membership
// is nominal: req::declares<T, F> holds when T lists F, directly or by
// implication, and meets F's contract; a type with the right methods and no
// declaration is refused. The shared code of a family is a provider,
// mixin::<name><D> (core/mixin/), which a member derives and which declares
// nothing. README: docs/sgcl/core/family/README.md
#pragma once

#include <concepts>
#include <cstddef>
#include <iterator>
#include <span>     // the span<const byte> the bytes contract names (DESIGN 744: +47 k preprocessed lines for a TU of this header alone; every header of core that includes it parses <span> already through <ranges> or slice.h)
#include <string>
#include <type_traits>

namespace sgcl::inline v1 {
    template<class CharT, class Traits>
    class basic_string;   // string.h

    template<class T>
    class slice;          // slice.h

    // The alias of a piece of text (DESIGN 978, 979), declared here beside slice's forward declaration so that the
    // contracts of the text families name it without slice.h; slice.h gets it by include
    using string_slice = slice<const char>;

    // The list a class declares: `using families = sgcl::families<…>;`
    template<class... F>
    struct families {};

    // The families of a type the program cannot change, and the adapters
    // where its spelling differs: one specialization per foreign type,
    //   template<> struct sgcl::family_traits<Vendor> { using families = sgcl::families<…>; };
    // The class's own line wins where it has one
    template<class T>
    struct family_traits {};

    namespace detail {
        template<class T>
        struct IsFamilies : std::false_type {};

        template<class... F>
        struct IsFamilies<families<F...>> : std::true_type {};

        template<class T>
        concept HasOwnFamilies = requires { typename T::families; };

        template<class T>
        concept HasTraitFamilies = requires { typename family_traits<T>::families; };

        // A type that lists families at all, by its own line or by
        // family_traits: the cheap test in front of req::declares in the
        // constraint of a converting constructor or an operator (slice's and
        // string's constructors from a member, the text provider's
        // comparisons), which std traits probe with any type
        // (is_constructible, is_convertible): a type that lists nothing is
        // refused here without the probe below, which derives a class from
        // the type and, in the middle of that type's own constraint checking
        // (expected<optional<slice>> asking what converts to it), is a cycle
        template<class T>
        concept ListsFamilies = HasOwnFamilies<std::remove_cvref_t<T>> || HasTraitFamilies<std::remove_cvref_t<T>>;

        // The probe of an ambiguous `families`: a class derived from T and
        // from one more base that has the alias finds it ambiguous exactly
        // when T contributes one (its own, or two of its bases'), so a T
        // whose own lookup failed while the probe's fails too has two
        // bases each with `families`, or a member `families` that is no
        // type (a field, a function) — a hard error below, never a silent
        // non-member. A final class cannot be derived from and is not
        // probed: its ambiguous alias stays a silent non-member
        struct FamiliesProbeBase {
            using families = sgcl::families<>;
        };

        template<class T>
        struct FamiliesProbe
        : T
        , FamiliesProbeBase {};

        template<class T>
        constexpr bool ambiguous_families() noexcept {
            if constexpr (!std::is_class_v<T> || std::is_final_v<T> || HasOwnFamilies<T> || HasTraitFamilies<T>) {
                return false;
            } else {
                return !requires { typename FamiliesProbe<T>::families; };
            }
        }

        // The list T declares: its own line, else its family_traits, else
        // none
        template<class T>
        constexpr auto families_of() noexcept {
            if constexpr (HasOwnFamilies<T>) {
                return static_cast<typename T::families*>(nullptr);
            } else if constexpr (HasTraitFamilies<T>) {
                return static_cast<typename family_traits<T>::families*>(nullptr);
            } else {
                return static_cast<families<>*>(nullptr);
            }
        }

        // Whether a listed tag L answers for the asked tag F: the same tag,
        // or the same kinded family asked without its kind
        // (family::contiguous<char> answers family::contiguous<>)
        template<class L, class F>
        struct SameFamily : std::false_type {};

        template<class L>
        struct SameFamily<L, L> : std::true_type {};

        template<template<class> class Tag, class T>
            requires (!std::is_void_v<T>)
        struct SameFamily<Tag<T>, Tag<void>> : std::true_type {};

        template<class F, class L>
        constexpr bool covered() noexcept;

        template<class F, class... L>
        constexpr bool any_covers(families<L...>*) noexcept {
            return (covered<F, L>() || ...);
        }

        // Whether the listed tag L covers F: itself, or through what it
        // implies (`using implies = families<…>;`), transitively
        template<class F, class L>
        constexpr bool covered() noexcept {
            if constexpr (SameFamily<L, F>::value) {
                return true;
            } else if constexpr (requires { typename L::implies; }) {
                return any_covers<F>(static_cast<typename L::implies*>(nullptr));
            } else {
                return false;
            }
        }

        // Two lists as one, for a class whose line is computed (range<It>)
        template<class A, class B>
        struct JoinFamiliesT;

        template<class... A, class... B>
        struct JoinFamiliesT<families<A...>, families<B...>> {
            using type = families<A..., B...>;
        };

        template<class A, class B>
        using JoinFamilies = typename JoinFamiliesT<A, B>::type;

        // The declaration part of req::declares, with the two hard errors
        // a class's line can earn: an ambiguous `families` and a `families`
        // that is not sgcl::families<…>
        template<class T, class F>
        struct FamilyDeclared {
            static_assert(!ambiguous_families<T>(), "sgcl: `families` is ambiguous between the bases, or is not a type alias: declare `using families = sgcl::families<...>;` in the class");
            static_assert(IsFamilies<std::remove_pointer_t<decltype(families_of<T>())>>::value, "sgcl: `families` must be an alias of sgcl::families<...>");
            static constexpr bool value = any_covers<F>(families_of<T>());
        };

        // The element type a range's begin() gives, and the kind test of a
        // kinded family: no kind asked, or exactly this one
        template<class T>
        using ElementOf = std::iter_value_t<decltype(std::declval<const T&>().begin())>;

        template<class C, class T>
        concept FamilyElementKind = std::is_void_v<T> || (requires(const C& t) { t.begin(); } && std::same_as<ElementOf<C>, T>);

        template<class C, class T>
        concept FamilyValueKind = std::is_void_v<T> || std::same_as<typename C::value_type, T>;

        template<class C, class T>
        concept FamilyKeyKind = std::is_void_v<T> || std::same_as<typename C::key_type, T>;

        // The slice a data contract names, by its element type, without
        // slice complete: slice<const T> or slice<T> (what a container's
        // non-const as_slice() gives converts to the const one); any slice
        // for a void T
        template<class R>
        inline constexpr bool IsSlice = false;

        template<class U>
        inline constexpr bool IsSlice<slice<U>> = true;

        template<class R, class T>
        inline constexpr bool IsSliceOf = std::is_void_v<T> && IsSlice<R>;

        template<class U, class T>
        inline constexpr bool IsSliceOf<slice<U>, T> = std::is_void_v<T> || std::is_same_v<const U, const T>;

        template<class R, class T>
        concept SliceOf = IsSliceOf<std::remove_cvref_t<R>, T>;

        // The data families' contracts, each a concept: a compound
        // requirement left unsatisfied in a constexpr variable's initializer
        // crashes Apple clang's AST dump, which tools/header_budget.py and
        // tools/inline_audit.py read (DESIGN 763 point 1; met by a document,
        // DESIGN 785: a text with as_string() alone, its as_slice() asked)
        template<class T>
        concept TextByString = requires(const T& t) {
            { t.as_string() } -> std::same_as<basic_string<char, std::char_traits<char>>>;
        };

        template<class T>
        concept TextBySlice = requires(const T& t) {
            { t.as_slice() } -> SliceOf<const char>;
        };

        template<class T>
        concept BytesContract = requires(const T& t) {
            { t.as_span() } -> std::same_as<std::span<const std::byte>>;
        };

        template<class C, class T>
        concept ElementsContract = requires(const C& t) {
            { t.as_slice() } -> SliceOf<T>;
        };
    }

    namespace req {
        // T declares the family F — lists it in its own `families` or in
        // family_traits<T>::families, directly or through what a listed
        // tag implies — and meets F's contract. The form of a parameter:
        // `const req::declares<family::enumerable<>> auto& r`
        template<class T, class F>
        concept declares = detail::FamilyDeclared<std::remove_cvref_t<T>, F>::value && F::template contract<std::remove_cvref_t<T>>;
    }

    // The tags of core's families. A container family is kinded by its
    // element type, family::contiguous<char>; asked without the kind,
    // family::contiguous<>, it holds for every kind. Each contract lists
    // what the family requires of the full class (what its provider calls,
    // and what a function over `const req::declares<F> auto&` may call);
    // the methods a provider adds (mixin::container_ops's contains, index_of,
    // …) are the provider's, and a member gets them by deriving it
    namespace family {
        // The elements are walked from begin() to end(): every container
        // of the library that iterates, slice, range, runes
        template<class T = void>
        struct enumerable {
            template<class C>
            static constexpr bool contract = requires(const C& t) {
                { t.begin() } -> std::input_iterator;
                { t.end() } -> std::sentinel_for<decltype(t.begin())>;
            } && detail::FamilyElementKind<C, T>;
        };

        // The elements are walked from the back too (rbegin, last_index_of
        // cheap): the iterator is bidirectional
        template<class T = void>
        struct bidirectional {
            using implies = families<enumerable<T>>;

            template<class C>
            static constexpr bool contract = requires(const C& t) {
                { t.begin() } -> std::bidirectional_iterator;
                { t.end() } -> std::sentinel_for<decltype(t.begin())>;
            } && detail::FamilyElementKind<C, T>;
        };

        // An element is reached by its position in constant time (it + n),
        // the searches of a sorted range are O(log n)
        template<class T = void>
        struct random_access {
            using implies = families<bidirectional<T>>;

            template<class C>
            static constexpr bool contract = requires(const C& t) {
                { t.begin() } -> std::random_access_iterator;
                { t.end() } -> std::sentinel_for<decltype(t.begin())>;
                { t.size() } -> std::convertible_to<size_t>;
            } && detail::FamilyElementKind<C, T>;
        };

        // The elements lie in one block: the iterator is a pointer or as
        // good as one, and a slice of them holds the block
        template<class T = void>
        struct contiguous {
            using implies = families<random_access<T>>;

            template<class C>
            static constexpr bool contract = requires(const C& t) {
                { t.begin() } -> std::contiguous_iterator;
                { t.end() } -> std::sentinel_for<decltype(t.begin())>;
                { t.size() } -> std::convertible_to<size_t>;
            } && detail::FamilyElementKind<C, T>;
        };

        // The elements can be written in place (fill, reverse, the sorts of
        // mixin::container_ops): the non-const begin() gives a writable iterator
        template<class T = void>
        struct sequence {
            using implies = families<enumerable<T>>;

            template<class C>
            static constexpr bool contract = requires(C& t) {
                { t.begin() } -> std::forward_iterator;
                { t.end() } -> std::sentinel_for<decltype(t.begin())>;
                requires std::indirectly_writable<decltype(t.begin()), std::iter_value_t<decltype(t.begin())>>;
            } && detail::FamilyElementKind<C, T>;
        };

        // The range has an order: is_sorted, binary_search, lower_bound and
        // the sorts (mixin::container_ops). The contract is the walk; whether the
        // elements compare is asked by each method (DESIGN 705 point 4), so
        // a vector of a type without < is a member whose min() and sort()
        // do not compile
        template<class T = void>
        struct ordered {
            using implies = families<enumerable<T>>;

            template<class C>
            static constexpr bool contract = requires(const C& t) {
                { t.begin() } -> std::forward_iterator;
                { t.end() } -> std::sentinel_for<decltype(t.begin())>;
            } && detail::FamilyElementKind<C, T>;
        };

        // A map read by its key: find(key) gives an iterator, end() when
        // the key is absent; mapped_type the value (mixin::lookup's get,
        // try_get, value_or, contains_key, keys, values over them)
        template<class T = void>
        struct lookup {
            using implies = families<enumerable<T>>;

            template<class C>
            static constexpr bool contract = requires(const C& t, const typename C::key_type& key) {
                typename C::mapped_type;
                { t.begin() } -> std::forward_iterator;
                { t.end() } -> std::sentinel_for<decltype(t.begin())>;
                { t.find(key) == t.end() } -> std::convertible_to<bool>;
            } && detail::FamilyElementKind<C, T>;
        };

        // A value that never changes: no method writes an element in place,
        // every change is a const method returning a new container that
        // shares the old one's structure, a copy is one word (immutable's
        // containers). What a container that is merely not written
        // (slice<const T>) does not say
        template<class T = void>
        struct immutable {
            using implies = families<enumerable<T>>;

            template<class C>
            static constexpr bool contract = requires(const C& t) {
                { t.begin() } -> std::forward_iterator;
                { t.end() } -> std::sentinel_for<decltype(t.begin())>;
            } && std::is_copy_constructible_v<C> && detail::FamilyElementKind<C, T>;
        };

        // An adapter of std over a container (queue, stack, priority_queue):
        // push, pop (removes the next element, returns nothing), empty,
        // size; no iteration (not an enumerable). Not the queues of
        // concurrent, whose pop waits and returns the element
        template<class T = void>
        struct container_adapter {
            template<class C>
            static constexpr bool contract = requires(C& m, const C& c, const typename C::value_type& v) {
                typename C::container_type;
                typename C::size_type;
                { c.empty() } -> std::same_as<bool>;
                { c.size() } -> std::same_as<typename C::size_type>;
                m.push(v);
                m.pop();
            } && detail::FamilyValueKind<C, T>;
        };

        // A container of objects held by weak pointers, keyed by the
        // object's identity (the kind is the object's type, key_type): an
        // entry whose object is gone is never found,
        // passed over by the iteration, erased later by the container or
        // at once by sweep (weak_map,
        // weak_multimap, weak_set, concurrent's two); count and contains of
        // an object, size, empty, sweep, clear, begin and end; not an
        // enumerable (the iteration walks live entries only)
        template<class T = void>
        struct weak_container {
            template<class C>
            static constexpr bool contract = requires(C& m, const C& c, const typename C::key_pointer& object) {
                { c.count(object) } -> std::convertible_to<size_t>;
                { c.contains(object) } -> std::same_as<bool>;
                { c.size() } -> std::convertible_to<size_t>;
                { c.empty() } -> std::same_as<bool>;
                m.sweep();
                m.clear();
                m.begin();
                m.end();
            } && detail::FamilyKeyKind<C, T>;
        };

        // The error of a failed operation of the library, the E of its
        // expected<T, E>: message() says what failed in words; code(),
        // offset() and the rest are each member's own. No kind
        struct error {
            template<class T>
            static constexpr bool contract = requires(const T& t) {
                t.message();
            };
        };

        // The data families (DESIGN 744, MIXINS.md §5): what an object
        // gives as text, bytes or elements, with the owner that keeps them
        struct bytes;

        // The class gives its characters, UTF-8 text: as a string
        // (as_string()) or as a slice with its owner (as_slice()), at least
        // one of them the class's own; the provider mixin::text<D> derives
        // the other (mixin/text.h). Optional: as_string_view(), a view that
        // lives as long as the object, which the provider reads instead of
        // copying; is_string(). Every text is bytes, its characters' bytes
        // with the owner kept, never the reverse; a text whose characters
        // live only in a string it builds per call (as_string() alone) lists
        // bytes by implication and does not meet its contract (no as_span()
        // outlives the call): req::declares<T, bytes> is false for it and
        // slice<const byte>(t) does not compile; its bytes are reached
        // through a string of it, string(t) and then slice<const byte>,
        // with the built string as the owner. A string_slice is made
        // of a member implicitly where its as_slice() is the class's own
        // (the slice shares the owner), and only by a spelled construction,
        // string_slice(t), where it has none of its own (the one the
        // provider derives, or none) and a string may be built for it
        // (DESIGN 887, 889)
        struct text {
            using implies = families<bytes>;

            template<class T>
            static constexpr bool contract = detail::TextByString<T> || detail::TextBySlice<T>;
        };

        // The class gives its bytes: as_span(), a span<const byte> that
        // lives as long as the object. Optional as_slice(), a slice<const
        // byte> with its owner, which a slice<const byte> is made of
        // implicitly; where the class has none, slice<const byte>(x) copies
        // the span into a buffer of its own (DESIGN 712), and only so: the
        // constructor is explicit there, the copy spelled at the call
        // (DESIGN 887, 889)
        struct bytes {
            template<class T>
            static constexpr bool contract = detail::BytesContract<T>;
        };

        // The class gives its elements with their owner: as_slice(), a
        // slice<const T> (or slice<T>); asked without the kind, elements<>,
        // for every element type (vector, the arrays, slice)
        template<class T = void>
        struct elements {
            template<class C>
            static constexpr bool contract = detail::ElementsContract<C, T>;
        };
    }

    namespace detail {
        // The one list of the contiguous containers with a managed buffer
        // (vector, dynamic_array): their elements, and bytes when the
        // elements are bytes
        template<class T>
        using BufferFamilies = std::conditional_t<std::is_same_v<T, std::byte>,
            families<family::contiguous<T>, family::sequence<T>, family::ordered<T>, family::elements<T>, family::bytes>,
            families<family::contiguous<T>, family::sequence<T>, family::ordered<T>, family::elements<T>>>;

        // The containers whose elements lie in the value itself (array<T, N>,
        // array<T, 0>, inplace_vector): no owner, so no elements<T> and no
        // slice (DESIGN 825); bytes, whose contract is as_span(), when the
        // elements are bytes
        template<class T>
        using InlineBufferFamilies = std::conditional_t<std::is_same_v<T, std::byte>,
            families<family::contiguous<T>, family::sequence<T>, family::ordered<T>, family::bytes>,
            families<family::contiguous<T>, family::sequence<T>, family::ordered<T>>>;
    }
}
