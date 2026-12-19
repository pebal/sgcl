//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/aliases.h>

#include <compare>
#include <concepts>
#include <ranges>
#include <type_traits>

namespace sgcl::inline v1::mixin {
    // lookup<D>: a map read by its key, as members over
    // D::find(key) — an iterator, end() when absent, as every find
    // of the library — or over D::_value_of(key), a pointer to the
    // value, null when absent, where a map gives one because its iterator
    // costs more than the pointer (immutable's carries a path of nodes;
    // _value_of private, the mixin a friend): the provider of the family
    // family::lookup (family.h), which D declares. The value
    // comes back as a copy in an optional (get), as a pointer into the
    // map (try_get), or as a default (value_or), one search each and no
    // exception; keys() and values() are views over the map's own range
    // of pairs (for_each is mixin::enumerable's, over the pairs). A key of
    // another type is accepted wherever the map's find is transparent; a
    // read is as noexcept as that find (or _value_of) with the key. A
    // map with several values per key (multimap) gives the first by get
    // and all of them by values_of, which exists where equal_range does.
    // A provider: its default constructor public (an aggregate class of
    // the program initializes its base with braces), its copy constructor
    // and assignment protected (never taken by value, DESIGN 731).
    template<class D>
    class lookup {
        // D, reached through a parameter of the member, so that a type of
        // D named in a signature is looked up at the call, D complete (this
        // and the helpers below stand before the members whose signatures
        // name them)
        template<class X, class>
        struct Delay {
            using type = X;
        };

        // The type of _found over C (D or const D): the pointer the map's
        // _value_of gives where it has one, else the address of the value
        // find's iterator reaches (declared for decltype only)
        template<class C, class K>
        static auto _found_type(C& d, const K& key) -> decltype(d._value_of(key));

        template<class C, class K>
        requires (!requires(C& c, const K& k) { c._value_of(k); })
        static auto _found_type(C& d, const K& key) -> decltype(&d.find(key)->second);

        // The values of a range of pairs [first, last) as a view
        template<class R>
        SGCL_INLINE_HOT static auto _values_in(const R& r) noexcept
            -> decltype(std::ranges::subrange(r.first, r.second) | std::views::values) {
            return std::ranges::subrange(r.first, r.second) | std::views::values;
        }

    public:
        lookup() = default;

        // A member's result names D's types through a parameter of the
        // member's own (K, or Self = D where the member has none): a
        // signature is instantiated with the class, when D is not yet
        // complete, and a trailing type that reaches D through Delay
        // waits for the call (MIXINS 6: no deduced return types)
        template<class K>
        SGCL_INLINE_HOT auto get(const K& key) const noexcept(std::is_nothrow_copy_constructible_v<typename D::mapped_type> && _nothrow_found<const D, K>())
            -> optional<typename Delay<D, K>::type::mapped_type> {
            using M = typename D::mapped_type;
            auto p = _found(key);
            return p ? optional<M>(*p) : optional<M>();
        }

        template<class K>
        SGCL_INLINE_HOT auto try_get(const K& key) noexcept(_nothrow_found<D, K>())
            -> decltype(_found_type(std::declval<typename Delay<D, K>::type&>(), key)) {
            return _found(key);
        }

        template<class K>
        SGCL_INLINE_HOT auto try_get(const K& key) const noexcept(_nothrow_found<const D, K>())
            -> decltype(_found_type(std::declval<const typename Delay<D, K>::type&>(), key)) {
            return _found(key);
        }

        template<class K, class U>
        SGCL_INLINE_HOT auto value_or(const K& key, U&& fallback) const noexcept(std::is_nothrow_copy_constructible_v<typename D::mapped_type> && std::is_nothrow_constructible_v<typename D::mapped_type, U&&> && _nothrow_found<const D, K>())
            -> typename Delay<D, K>::type::mapped_type {
            using M = typename D::mapped_type;
            auto p = _found(key);
            return p ? M(*p) : static_cast<M>(std::forward<U>(fallback));
        }

        template<class K>
        SGCL_INLINE_HOT bool contains_key(const K& key) const noexcept(_nothrow_found<const D, K>()) {
            return _found(key) != nullptr;
        }

        // The keys and the values as ranges over the map, in its order
        template<class Self = D>
        SGCL_INLINE_HOT auto keys() const noexcept -> decltype(std::views::keys(std::declval<const Self&>())) {
            return std::views::keys(_self());
        }

        template<class Self = D>
        SGCL_INLINE_HOT auto values() noexcept -> decltype(std::views::values(std::declval<Self&>())) {
            return std::views::values(_self());
        }

        template<class Self = D>
        SGCL_INLINE_HOT auto values() const noexcept -> decltype(std::views::values(std::declval<const Self&>())) {
            return std::views::values(_self());
        }

        // Every value under the key, as a range: what a multimap holds there
        template<class K>
        SGCL_INLINE_HOT auto values_of(const K& key) noexcept(noexcept(std::declval<D&>().equal_range(key)))
            -> decltype(_values_in(std::declval<typename Delay<D, K>::type&>().equal_range(key)))
            requires requires(D& d) { d.equal_range(key); } {
            return _values_in(_self().equal_range(key));
        }

        template<class K>
        SGCL_INLINE_HOT auto values_of(const K& key) const noexcept(noexcept(std::declval<const D&>().equal_range(key)))
            -> decltype(_values_in(std::declval<const typename Delay<D, K>::type&>().equal_range(key)))
            requires requires(const D& d) { d.equal_range(key); } {
            return _values_in(_self().equal_range(key));
        }

        // The provider's own type against itself: always equal, what the
        // defaulted == or <=> of a class of the program compares its base
        // subobject by (DESIGN 674, MIXINS.md §7)
        template<class B> requires std::same_as<B, lookup>
        friend constexpr bool operator==(const B&, const B&) noexcept { return true; }
        template<class B> requires std::same_as<B, lookup>
        friend constexpr std::strong_ordering operator<=>(const B&, const B&) noexcept { return std::strong_ordering::equal; }

    protected:
        lookup(const lookup&) = default;
        lookup& operator=(const lookup&) = default;

    private:
        SGCL_INLINE_HOT D& _self() noexcept { return static_cast<D&>(*this); }
        SGCL_INLINE_HOT const D& _self() const noexcept { return static_cast<const D&>(*this); }

        // Whether _found with a K cannot throw: the map's _value_of or find
        // with it (a transparent hash, equality or comparison with another
        // type may throw; with the key type they are required noexcept)
        template<class C, class K>
        SGCL_INLINE_HOT static constexpr bool _nothrow_found() noexcept {
            if constexpr (requires(C& d, const K& k) { d._value_of(k); }) {
                return noexcept(std::declval<C&>()._value_of(std::declval<const K&>()));
            } else {
                return noexcept(std::declval<C&>().find(std::declval<const K&>()));
            }
        }

        // The value under the key as a pointer, null when absent: through
        // the map's _value_of where it has one, else through find
        template<class K>
        SGCL_INLINE_HOT auto _found(const K& key) noexcept(_nothrow_found<D, K>())
            -> decltype(_found_type(std::declval<typename Delay<D, K>::type&>(), key)) {
            if constexpr (requires(D& d) { d._value_of(key); }) {
                return _self()._value_of(key);
            } else {
                auto found = _self().find(key);
                return found == _self().end() ? nullptr : &found->second;
            }
        }

        template<class K>
        SGCL_INLINE_HOT auto _found(const K& key) const noexcept(_nothrow_found<const D, K>())
            -> decltype(_found_type(std::declval<const typename Delay<D, K>::type&>(), key)) {
            if constexpr (requires(const D& d) { d._value_of(key); }) {
                return _self()._value_of(key);
            } else {
                auto found = _self().find(key);
                return found == _self().end() ? nullptr : &found->second;
            }
        }
    };
}
