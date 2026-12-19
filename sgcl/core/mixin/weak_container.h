//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>

#include <compare>
#include <concepts>
#include <utility>

namespace sgcl::inline v1::mixin {
    // weak_container<D>: the provider of the family
    // family::weak_container (family.h), a container of objects held by
    // weak pointers, keyed by the object's identity (weak_map,
    // weak_multimap, weak_set, concurrent::weak_map, concurrent::weak_set),
    // which declare it. An entry whose object is gone is dead:
    // never found, passed over by the iteration, erased later by the
    // container or at once by sweep. The
    // operations are D's own, or its table's (detail::WeakTable,
    // concurrent::detail::ConcurrentWeakTable): find, insert, emplace,
    // erase by the object or at an iterator, count, size (the dead entries
    // not yet erased included), empty, sweep, clear, begin and end. What
    // every member writes the same over them is carried here: contains,
    // over D's count; a function takes any member as `const
    // req::declares<family::weak_container<>> auto&`. No family of the
    // ranges: the iteration walks
    // live entries only and gives out handles to the objects (DESIGN 126,
    // 652). The form names D's key_pointer through a template
    // parameter that is D (C = D): a signature is instantiated
    // with the class, when D is not yet complete. A provider: its default
    // constructor public (an aggregate class of the program initializes
    // its base with braces), its copy constructor and assignment
    // protected (never taken by value, DESIGN 731).
    template<class D>
    class weak_container {
    public:
        weak_container() = default;

        // Whether the object has an entry: none for a null pointer, or for
        // an object that is gone
        template<class C = D> requires std::same_as<C, D>
        SGCL_INLINE_HOT bool contains(const typename C::key_pointer& object) const noexcept(noexcept(std::declval<const C&>().count(object))) {
            return _self().count(object) != 0;
        }

        // The provider's own type against itself: always equal, what the
        // defaulted == or <=> of a class of the program compares its base
        // subobject by (DESIGN 674, MIXINS.md §7)
        template<class B> requires std::same_as<B, weak_container>
        friend constexpr bool operator==(const B&, const B&) noexcept { return true; }
        template<class B> requires std::same_as<B, weak_container>
        friend constexpr std::strong_ordering operator<=>(const B&, const B&) noexcept { return std::strong_ordering::equal; }

    protected:
        weak_container(const weak_container&) = default;
        weak_container& operator=(const weak_container&) = default;

    private:
        SGCL_INLINE_HOT const D& _self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}
