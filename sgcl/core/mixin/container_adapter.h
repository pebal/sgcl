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
    // container_adapter<D>: the provider of the family
    // family::container_adapter (family.h), the adapters of std over a
    // container of the library (queue, stack, priority_queue), which
    // declare it. An adapter keeps its elements in the protected
    // member c, as std's do, and gives one end of them: push, emplace and
    // push_range put an element in, pop removes the next one and returns
    // nothing (undefined on an empty adapter, as in std), front, back or
    // top read it, swap exchanges two adapters. Those are D's own:
    // the end differs (push_back and pop_front, pop_back, the steps of a
    // heap). What the three write the same, over c, is carried here:
    // empty() and size(), as noexcept as the container's; D names
    // the mixin a friend for c. No iteration and none of the mixins of the
    // ranges: an adapter is not a range (DESIGN 126, 652). Not the family
    // of the concurrent queues (concurrent::family::queue), whose pop waits
    // for an element and returns it. A function takes any member as
    // `req::declares<family::container_adapter<>> auto&`. A provider: its
    // default constructor public (an aggregate class of the program
    // initializes its base with braces), its copy constructor and
    // assignment protected (never taken by value, DESIGN 731).
    template<class D>
    class container_adapter {
    public:
        container_adapter() = default;

        // Whether the container holds no element
        SGCL_INLINE_HOT bool empty() const noexcept(noexcept(std::declval<const D&>().c.empty())) {
            return _self().c.empty();
        }

        // The number of elements, as D's size_type (named through Self = D:
        // the signature is instantiated with the class, D incomplete then;
        // MIXINS 6, no deduced return types)
        template<class Self = D>
        SGCL_INLINE_HOT auto size() const noexcept(noexcept(std::declval<const D&>().c.size())) -> typename Self::size_type {
            return typename Self::size_type(_self().c.size());
        }

        // The provider's own type against itself: always equal, what the
        // defaulted == or <=> of a class of the program compares its base
        // subobject by (DESIGN 674, MIXINS.md §7)
        template<class B> requires std::same_as<B, container_adapter>
        friend constexpr bool operator==(const B&, const B&) noexcept { return true; }
        template<class B> requires std::same_as<B, container_adapter>
        friend constexpr std::strong_ordering operator<=>(const B&, const B&) noexcept { return std::strong_ordering::equal; }

    protected:
        container_adapter(const container_adapter&) = default;
        container_adapter& operator=(const container_adapter&) = default;

    private:
        SGCL_INLINE_HOT const D& _self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}
