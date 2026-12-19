//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/flat_tree.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/less.h>
#include <sgcl/core/mixin/mixin.h>
#include <sgcl/core/sorted_tags.h>
#include <sgcl/core/vector.h>

#include <initializer_list>
#include <iterator>
#include <ranges>

namespace sgcl::inline v1 {
    // std::flat_set (C++23) over one sgcl::vector sorted by Compare
    // (detail/flat_tree.h): a managed buffer, so a key holding tracked
    // pointers is traced. A lookup is a binary search; an insertion or an
    // erasure moves the keys after it. The set holds the vector, so it
    // lives on the stack or inside a managed object only; its iterators
    // are the vector's, raw pointers to const keys.
    template<class Key, class Compare = sgcl::less<Key>>
    class flat_set
    : public detail::FlatSet<Key, Compare, false>
    , public mixin::comparable<flat_set<Key, Compare>, Key>
    , public mixin::container_ops<flat_set<Key, Compare>, Key> {
        using Base = detail::FlatSet<Key, Compare, false>;

    public:
        using typename Base::value_type;
        using families = sgcl::families<family::contiguous<value_type>>;

        using Base::Base;

        // By the key and as the ends of the order, in place of
        // mixin::container_ops's walks
        using Base::contains;
        using Base::lower_bound;   // by the key, O(log n): the container's own, in place of mixin::container_ops's over the walk
        using Base::upper_bound;
        using Base::min;
        using Base::max;

        flat_set() = default;
        flat_set(const flat_set&) = default;
        flat_set(flat_set&&) = default;
        flat_set& operator=(const flat_set&) = default;
        flat_set& operator=(flat_set&&) = default;

        SGCL_INLINE_HOT flat_set& operator=(std::initializer_list<value_type> ilist) {
            Base::operator=(ilist);
            return *this;
        }
    };

    // std::flat_multiset (C++23): flat_set with equal keys, a key inserted
    // after the ones equal to it
    template<class Key, class Compare = sgcl::less<Key>>
    class flat_multiset
    : public detail::FlatSet<Key, Compare, true>
    , public mixin::comparable<flat_multiset<Key, Compare>, Key>
    , public mixin::container_ops<flat_multiset<Key, Compare>, Key> {
        using Base = detail::FlatSet<Key, Compare, true>;

    public:
        using typename Base::value_type;
        using families = sgcl::families<family::contiguous<value_type>>;

        using Base::Base;
        using Base::contains;
        using Base::lower_bound;   // by the key, O(log n): the container's own, in place of mixin::container_ops's over the walk
        using Base::upper_bound;
        using Base::min;
        using Base::max;

        flat_multiset() = default;
        flat_multiset(const flat_multiset&) = default;
        flat_multiset(flat_multiset&&) = default;
        flat_multiset& operator=(const flat_multiset&) = default;
        flat_multiset& operator=(flat_multiset&&) = default;

        SGCL_INLINE_HOT flat_multiset& operator=(std::initializer_list<value_type> ilist) {
            Base::operator=(ilist);
            return *this;
        }
    };

    template<std::input_iterator InputIt, class Compare = sgcl::less<typename std::iterator_traits<InputIt>::value_type>> flat_set(InputIt, InputIt, Compare = Compare()) -> flat_set<typename std::iterator_traits<InputIt>::value_type, Compare>;

    template<std::ranges::input_range R, class Compare = sgcl::less<std::ranges::range_value_t<R>>> flat_set(from_range_t, R&&, Compare = Compare()) -> flat_set<std::ranges::range_value_t<R>, Compare>;

    template<class Key, class Compare = sgcl::less<Key>>
    flat_set(std::initializer_list<Key>, Compare = Compare()) -> flat_set<Key, Compare>;

    template<class Key, class Compare = sgcl::less<Key>>
    flat_set(vector<Key>, Compare = Compare()) -> flat_set<Key, Compare>;

    template<class Key, class Compare = sgcl::less<Key>>
    flat_set(sorted_unique_t, vector<Key>, Compare = Compare()) -> flat_set<Key, Compare>;

    template<std::input_iterator InputIt, class Compare = sgcl::less<typename std::iterator_traits<InputIt>::value_type>> flat_multiset(InputIt, InputIt, Compare = Compare()) -> flat_multiset<typename std::iterator_traits<InputIt>::value_type, Compare>;

    template<std::ranges::input_range R, class Compare = sgcl::less<std::ranges::range_value_t<R>>> flat_multiset(from_range_t, R&&, Compare = Compare()) -> flat_multiset<std::ranges::range_value_t<R>, Compare>;

    template<class Key, class Compare = sgcl::less<Key>>
    flat_multiset(std::initializer_list<Key>, Compare = Compare()) -> flat_multiset<Key, Compare>;

    template<class Key, class Compare = sgcl::less<Key>>
    flat_multiset(vector<Key>, Compare = Compare()) -> flat_multiset<Key, Compare>;

    template<class Key, class Compare = sgcl::less<Key>>
    flat_multiset(sorted_equivalent_t, vector<Key>, Compare = Compare()) -> flat_multiset<Key, Compare>;

    template<class Key, class Compare>
    SGCL_INLINE_HOT void swap(flat_set<Key, Compare>& lhs, flat_set<Key, Compare>& rhs) noexcept(noexcept(lhs.swap(rhs))) {
        lhs.swap(rhs);
    }

    template<class Key, class Compare>
    SGCL_INLINE_HOT void swap(flat_multiset<Key, Compare>& lhs, flat_multiset<Key, Compare>& rhs) noexcept(noexcept(lhs.swap(rhs))) {
        lhs.swap(rhs);
    }

    template<class Key, class Compare, class Pred>
    typename flat_set<Key, Compare>::size_type erase_if(flat_set<Key, Compare>& c, Pred pred) {
        return detail::flat_set_erase_if(c, pred);
    }

    template<class Key, class Compare, class Pred>
    typename flat_multiset<Key, Compare>::size_type erase_if(flat_multiset<Key, Compare>& c, Pred pred) {
        return detail::flat_set_erase_if(c, pred);
    }
}

namespace std {
    using sgcl::erase_if;
}
