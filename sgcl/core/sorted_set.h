//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/rb_tree.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/less.h>
#include <sgcl/core/mixin/comparable.h>
#include <sgcl/core/mixin/container_ops.h>

#include <initializer_list>
#include <iterator>
#include <ranges>

namespace sgcl::inline v1 {
    // std::set on a garbage-collected red-black tree (detail/rb_tree.h).
    // The container holds a tracked pointer, so it lives on the stack or
    // inside a managed object only; its iterators are raw node pointers
    // (trivially copyable, storable anywhere) that stay valid for as long
    // as the element is in the container, exactly as in std.
    template<class Key, class Compare = sgcl::less<Key>>
    class sorted_set
    : public detail::RbTree<detail::SetTraits<Key, Compare, false>>
    , public mixin::comparable<sorted_set<Key, Compare>, Key>
    , public mixin::container_ops<sorted_set<Key, Compare>, Key> {
        using Base = detail::RbTree<detail::SetTraits<Key, Compare, false>>;

        static_assert(detail::nothrow_function_object<Compare, const Key&, const Key&>, "sgcl::sorted_set: Compare must be noexcept");

    public:
        using key_type = Key;
        using typename Base::value_type;
        using families = sgcl::families<family::bidirectional<value_type>>;
        using typename Base::iterator;
        using typename Base::const_iterator;
        using typename Base::insert_return_type;

        using Base::Base;

        // By the key, the container's own, in place of mixin::container_ops's walk
        using Base::contains;
        using Base::lower_bound;   // by the key, O(log n): the container's own, in place of mixin::container_ops's over the walk
        using Base::upper_bound;

        // The smallest and the largest element are the ends of the order,
        // O(1), in place of mixin::container_ops's walk (hidden, the overloads with
        // a comparator too: the container orders by its own comparator)

        SGCL_INLINE_HOT const value_type& min() const noexcept {
            return *this->begin();
        }

        SGCL_INLINE_HOT const value_type& max() const noexcept {
            return *this->rbegin();
        }

        sorted_set() = default;
        sorted_set(const sorted_set&) = default;
        sorted_set(sorted_set&&) = default;
        sorted_set& operator=(const sorted_set&) = default;
        sorted_set& operator=(sorted_set&&) = default;

        SGCL_INLINE_HOT sorted_set& operator=(std::initializer_list<value_type> ilist) {
            Base::operator=(ilist);
            return *this;
        }
    };

    template<std::input_iterator InputIt, class Compare = sgcl::less<typename std::iterator_traits<InputIt>::value_type>> sorted_set(InputIt, InputIt, Compare = Compare()) -> sorted_set<typename std::iterator_traits<InputIt>::value_type, Compare>;

    template<std::ranges::input_range R, class Compare = sgcl::less<std::ranges::range_value_t<R>>> sorted_set(from_range_t, R&&, Compare = Compare()) -> sorted_set<std::ranges::range_value_t<R>, Compare>;

    template<class Key, class Compare = sgcl::less<Key>>
    sorted_set(std::initializer_list<Key>, Compare = Compare()) -> sorted_set<Key, Compare>;

    template<class Key, class Compare>
    SGCL_INLINE_HOT void swap(sorted_set<Key, Compare>& lhs, sorted_set<Key, Compare>& rhs) noexcept(noexcept(lhs.swap(rhs))) {
        lhs.swap(rhs);
    }

    template<class Key, class Compare, class Pred>
    typename sorted_set<Key, Compare>::size_type erase_if(sorted_set<Key, Compare>& c, Pred pred) {
        auto old_size = c.size();
        for (auto it = c.begin(), last = c.end(); it != last;) {
            if (pred(*it)) {
                it = c.erase(it);
            } else {
                ++it;
            }
        }
        return old_size - c.size();
    }
}

namespace std {
    using sgcl::erase_if;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::sorted_set<int>) == 16);
    static_assert(alignof(sgcl::sorted_set<int>) == 8);
}
#endif
// ABI layout end
