//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/rb_tree.h>
#include <sgcl/core/family.h>
#include <sgcl/core/less.h>
#include <sgcl/core/mixin/comparable.h>
#include <sgcl/core/mixin/container_ops.h>

#include <initializer_list>
#include <iterator>
#include <ranges>

namespace sgcl::inline v1 {
    // std::multiset on a garbage-collected red-black tree (detail/rb_tree.h).
    // The container holds a tracked pointer, so it lives on the stack or
    // inside a managed object only; its iterators are raw node pointers
    // (trivially copyable, storable anywhere) that stay valid for as long
    // as the element is in the container, exactly as in std.
    template<class Key, class Compare = sgcl::less<Key>>
    class sorted_multiset
    : public detail::RbTree<detail::SetTraits<Key, Compare, true>>
    , public mixin::comparable<sorted_multiset<Key, Compare>, Key>
    , public mixin::container_ops<sorted_multiset<Key, Compare>, Key> {
        using Base = detail::RbTree<detail::SetTraits<Key, Compare, true>>;

        static_assert(detail::nothrow_function_object<Compare, const Key&, const Key&>, "sgcl::sorted_multiset: Compare must be noexcept");

    public:
        using key_type = Key;
        using typename Base::value_type;
        using families = sgcl::families<family::bidirectional<value_type>>;
        using typename Base::iterator;
        using typename Base::const_iterator;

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

        sorted_multiset() = default;
        sorted_multiset(const sorted_multiset&) = default;
        sorted_multiset(sorted_multiset&&) = default;
        sorted_multiset& operator=(const sorted_multiset&) = default;
        sorted_multiset& operator=(sorted_multiset&&) = default;

        SGCL_INLINE_HOT sorted_multiset& operator=(std::initializer_list<value_type> ilist) {
            Base::operator=(ilist);
            return *this;
        }
    };

    template<std::input_iterator InputIt, class Compare = sgcl::less<typename std::iterator_traits<InputIt>::value_type>> sorted_multiset(InputIt, InputIt, Compare = Compare()) -> sorted_multiset<typename std::iterator_traits<InputIt>::value_type, Compare>;

    template<std::ranges::input_range R, class Compare = sgcl::less<std::ranges::range_value_t<R>>> sorted_multiset(from_range_t, R&&, Compare = Compare()) -> sorted_multiset<std::ranges::range_value_t<R>, Compare>;

    template<class Key, class Compare = sgcl::less<Key>>
    sorted_multiset(std::initializer_list<Key>, Compare = Compare()) -> sorted_multiset<Key, Compare>;

    template<class Key, class Compare>
    SGCL_INLINE_HOT void swap(sorted_multiset<Key, Compare>& lhs, sorted_multiset<Key, Compare>& rhs) noexcept(noexcept(lhs.swap(rhs))) {
        lhs.swap(rhs);
    }

    template<class Key, class Compare, class Pred>
    typename sorted_multiset<Key, Compare>::size_type erase_if(sorted_multiset<Key, Compare>& c, Pred pred) {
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
