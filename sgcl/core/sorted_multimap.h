//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/rb_tree.h>
#include <sgcl/core/family.h>
#include <sgcl/core/less.h>
#include <sgcl/core/mixin/comparable.h>
#include <sgcl/core/mixin/container_ops.h>
#include <sgcl/core/mixin/lookup.h>

#include <initializer_list>
#include <iterator>
#include <ranges>

namespace sgcl::inline v1 {
    // std::multimap on a garbage-collected red-black tree (detail/rb_tree.h).
    // The container holds a tracked pointer, so it lives on the stack or
    // inside a managed object only; its iterators are raw node pointers
    // (trivially copyable, storable anywhere) that stay valid for as long
    // as the element is in the container, exactly as in std.
    template<class Key, class T, class Compare = sgcl::less<Key>>
    class sorted_multimap
    : public detail::RbTree<detail::MapTraits<Key, T, Compare, true>>
    , public mixin::comparable<sorted_multimap<Key, T, Compare>, pair<const Key, T>>
    , public mixin::container_ops<sorted_multimap<Key, T, Compare>, pair<const Key, T>>
    , public mixin::lookup<sorted_multimap<Key, T, Compare>> {
        using Base = detail::RbTree<detail::MapTraits<Key, T, Compare, true>>;

        static_assert(detail::nothrow_function_object<Compare, const Key&, const Key&>, "sgcl::sorted_multimap: Compare must be noexcept");

    public:
        using key_type = Key;
        using mapped_type = T;
        using typename Base::value_type;
        using families = sgcl::families<family::bidirectional<value_type>, family::lookup<value_type>>;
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
        using Base::insert;

        sorted_multimap() = default;
        sorted_multimap(const sorted_multimap&) = default;
        sorted_multimap(sorted_multimap&&) = default;
        sorted_multimap& operator=(const sorted_multimap&) = default;
        sorted_multimap& operator=(sorted_multimap&&) = default;

        SGCL_INLINE_HOT sorted_multimap& operator=(std::initializer_list<value_type> ilist) {
            Base::operator=(ilist);
            return *this;
        }

        template<class P> requires std::is_constructible_v<value_type, P&&>
        SGCL_INLINE_HOT iterator insert(P&& value) noexcept(std::is_nothrow_constructible_v<value_type, P&&>) {
            return this->emplace(std::forward<P>(value));
        }

        template<class P> requires std::is_constructible_v<value_type, P&&>
        SGCL_INLINE_HOT iterator insert(const_iterator hint, P&& value) noexcept(std::is_nothrow_constructible_v<value_type, P&&>) {
            return this->emplace_hint(hint, std::forward<P>(value));
        }
    };

    template<std::input_iterator InputIt, class Compare = sgcl::less<detail::IterKey<InputIt>>> sorted_multimap(InputIt, InputIt, Compare = Compare()) -> sorted_multimap<detail::IterKey<InputIt>, detail::IterMapped<InputIt>, Compare>;

    template<std::ranges::input_range R, class Compare = sgcl::less<detail::RangeKey<R>>> sorted_multimap(from_range_t, R&&, Compare = Compare()) -> sorted_multimap<detail::RangeKey<R>, detail::RangeMapped<R>, Compare>;

    template<class Key, class T, class Compare = sgcl::less<Key>>
    sorted_multimap(std::initializer_list<pair<Key, T>>, Compare = Compare()) -> sorted_multimap<Key, T, Compare>;

    template<class Key, class T, class Compare>
    SGCL_INLINE_HOT void swap(sorted_multimap<Key, T, Compare>& lhs, sorted_multimap<Key, T, Compare>& rhs) noexcept(noexcept(lhs.swap(rhs))) {
        lhs.swap(rhs);
    }

    template<class Key, class T, class Compare, class Pred>
    typename sorted_multimap<Key, T, Compare>::size_type erase_if(sorted_multimap<Key, T, Compare>& c, Pred pred) {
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
