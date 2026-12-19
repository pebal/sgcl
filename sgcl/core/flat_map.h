//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/flat_tree.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/transparent.h>
#include <sgcl/core/less.h>
#include <sgcl/core/mixin/mixin.h>
#include <sgcl/core/sorted_tags.h>
#include <sgcl/core/vector.h>

#include <initializer_list>
#include <iterator>
#include <ranges>

namespace sgcl::inline v1 {
    // std::flat_map (C++23) over two sgcl::vectors (detail/flat_tree.h):
    // the keys sorted by Compare in one, the values at the same positions
    // in the other, both managed buffers, so a key or a value holding
    // tracked pointers is traced. A lookup is a binary search over the
    // keys alone; an insertion or an erasure moves the elements after it.
    // The map holds the two vectors, so it lives on the stack or inside a
    // managed object only; its iterators are two raw pointers, valid
    // until the next insertion or erasure, as a vector's are.
    template<class Key, class T, class Compare = sgcl::less<Key>>
    class flat_map
    : public detail::FlatMap<Key, T, Compare, false>
    , public mixin::comparable<flat_map<Key, T, Compare>, pair<Key, T>>
    , public mixin::container_ops<flat_map<Key, T, Compare>, pair<Key, T>>
    , public mixin::lookup<flat_map<Key, T, Compare>> {
        using Base = detail::FlatMap<Key, T, Compare, false>;

    public:
        using typename Base::key_type;
        using typename Base::mapped_type;
        using typename Base::value_type;
        using families = sgcl::families<family::random_access<value_type>, family::lookup<value_type>>;
        using typename Base::iterator;
        using typename Base::const_iterator;

        using Base::Base;

        // The map's own, by the key and as the ends of the order, in
        // place of mixin::container_ops's walks; keys() and values() are the
        // vectors themselves, in place of mixin::lookup's views
        using Base::contains;
        using Base::lower_bound;   // by the key, O(log n): the container's own, in place of mixin::container_ops's over the walk
        using Base::upper_bound;
        using Base::min;
        using Base::max;
        using Base::keys;
        using Base::values;
        using Base::values_of;
        using Base::insert;

        flat_map() = default;
        flat_map(const flat_map&) = default;
        flat_map(flat_map&&) = default;
        flat_map& operator=(const flat_map&) = default;
        flat_map& operator=(flat_map&&) = default;

        SGCL_INLINE_HOT flat_map& operator=(std::initializer_list<value_type> ilist) {
            Base::operator=(ilist);
            return *this;
        }

        SGCL_INLINE_HOT mapped_type& at(const key_type& key) {
            return this->_at_key(key, "sgcl::flat_map::at");
        }

        SGCL_INLINE_HOT const mapped_type& at(const key_type& key) const {
            return this->_at_key(key, "sgcl::flat_map::at");
        }

        // With a key of another type the comparator takes (is_transparent):
        // a string_view for a string
        template<class K> requires detail::TransparentCompare<Compare>
        SGCL_INLINE_HOT mapped_type& at(const K& key) {
            return this->_at_key(key, "sgcl::flat_map::at");
        }

        template<class K> requires detail::TransparentCompare<Compare>
        SGCL_INLINE_HOT const mapped_type& at(const K& key) const {
            return this->_at_key(key, "sgcl::flat_map::at");
        }

        SGCL_INLINE_HOT mapped_type& operator[](const key_type& key) {
            return (*this->_try_emplace(key).first).second;
        }

        SGCL_INLINE_HOT mapped_type& operator[](key_type&& key) {
            return (*this->_try_emplace(std::move(key)).first).second;
        }

        template<class M>
        SGCL_INLINE_HOT pair<iterator, bool> insert_or_assign(const key_type& key, M&& obj) {
            return this->_insert_or_assign(key, std::forward<M>(obj));
        }

        template<class M>
        SGCL_INLINE_HOT pair<iterator, bool> insert_or_assign(key_type&& key, M&& obj) {
            return this->_insert_or_assign(std::move(key), std::forward<M>(obj));
        }

        template<class M>
        SGCL_INLINE_HOT iterator insert_or_assign(const_iterator hint, const key_type& key, M&& obj) {
            return this->_insert_or_assign_hint(hint, key, std::forward<M>(obj));
        }

        template<class M>
        SGCL_INLINE_HOT iterator insert_or_assign(const_iterator hint, key_type&& key, M&& obj) {
            return this->_insert_or_assign_hint(hint, std::move(key), std::forward<M>(obj));
        }

        // The mapped value is built in place from the arguments, only when
        // the key is absent
        template<class... A>
        SGCL_INLINE_HOT pair<iterator, bool> try_emplace(const key_type& key, A&&... a) {
            return this->_try_emplace(key, std::forward<A>(a)...);
        }

        template<class... A>
        SGCL_INLINE_HOT pair<iterator, bool> try_emplace(key_type&& key, A&&... a) {
            return this->_try_emplace(std::move(key), std::forward<A>(a)...);
        }

        template<class... A>
        SGCL_INLINE_HOT iterator try_emplace(const_iterator hint, const key_type& key, A&&... a) {
            return this->_try_emplace_hint(hint, key, std::forward<A>(a)...);
        }

        template<class... A>
        SGCL_INLINE_HOT iterator try_emplace(const_iterator hint, key_type&& key, A&&... a) {
            return this->_try_emplace_hint(hint, std::move(key), std::forward<A>(a)...);
        }

        // The value under the key, moved out, and the element erased;
        // nothing when the key is absent (sorted_map's take)
        SGCL_INLINE_HOT optional<mapped_type> take(const key_type& key) noexcept(noexcept(std::declval<flat_map&>()._take(key))) {
            return this->_take(key);
        }

        template<class K> requires detail::TransparentCompare<Compare>
        SGCL_INLINE_HOT optional<mapped_type> take(const K& key) noexcept(noexcept(std::declval<flat_map&>()._take(key))) {
            return this->_take(key);
        }

    private:
        friend class mixin::lookup<flat_map>;   // _value_of: the pointer read of try_get, get and value_or
        using Base::_value_of;
    };

    // std::flat_multimap (C++23): flat_map with equal keys, an element
    // inserted after the ones equal to it
    template<class Key, class T, class Compare = sgcl::less<Key>>
    class flat_multimap
    : public detail::FlatMap<Key, T, Compare, true>
    , public mixin::comparable<flat_multimap<Key, T, Compare>, pair<Key, T>>
    , public mixin::container_ops<flat_multimap<Key, T, Compare>, pair<Key, T>>
    , public mixin::lookup<flat_multimap<Key, T, Compare>> {
        using Base = detail::FlatMap<Key, T, Compare, true>;

    public:
        using typename Base::key_type;
        using typename Base::mapped_type;
        using typename Base::value_type;
        using families = sgcl::families<family::random_access<value_type>, family::lookup<value_type>>;

        using Base::Base;
        using Base::contains;
        using Base::lower_bound;   // by the key, O(log n): the container's own, in place of mixin::container_ops's over the walk
        using Base::upper_bound;
        using Base::min;
        using Base::max;
        using Base::keys;
        using Base::values;
        using Base::values_of;
        using Base::insert;

        flat_multimap() = default;
        flat_multimap(const flat_multimap&) = default;
        flat_multimap(flat_multimap&&) = default;
        flat_multimap& operator=(const flat_multimap&) = default;
        flat_multimap& operator=(flat_multimap&&) = default;

        SGCL_INLINE_HOT flat_multimap& operator=(std::initializer_list<value_type> ilist) {
            Base::operator=(ilist);
            return *this;
        }

    private:
        friend class mixin::lookup<flat_multimap>;
        using Base::_value_of;
    };

    template<std::input_iterator InputIt, class Compare = sgcl::less<detail::IterKey<InputIt>>> flat_map(InputIt, InputIt, Compare = Compare()) -> flat_map<detail::IterKey<InputIt>, detail::IterMapped<InputIt>, Compare>;

    template<std::ranges::input_range R, class Compare = sgcl::less<detail::RangeKey<R>>> flat_map(from_range_t, R&&, Compare = Compare()) -> flat_map<detail::RangeKey<R>, detail::RangeMapped<R>, Compare>;

    template<class Key, class T, class Compare = sgcl::less<Key>>
    flat_map(std::initializer_list<pair<Key, T>>, Compare = Compare()) -> flat_map<Key, T, Compare>;

    template<class Key, class T, class Compare = sgcl::less<Key>>
    flat_map(vector<Key>, vector<T>, Compare = Compare()) -> flat_map<Key, T, Compare>;

    template<class Key, class T, class Compare = sgcl::less<Key>>
    flat_map(sorted_unique_t, vector<Key>, vector<T>, Compare = Compare()) -> flat_map<Key, T, Compare>;

    template<std::input_iterator InputIt, class Compare = sgcl::less<detail::IterKey<InputIt>>> flat_multimap(InputIt, InputIt, Compare = Compare()) -> flat_multimap<detail::IterKey<InputIt>, detail::IterMapped<InputIt>, Compare>;

    template<std::ranges::input_range R, class Compare = sgcl::less<detail::RangeKey<R>>> flat_multimap(from_range_t, R&&, Compare = Compare()) -> flat_multimap<detail::RangeKey<R>, detail::RangeMapped<R>, Compare>;

    template<class Key, class T, class Compare = sgcl::less<Key>>
    flat_multimap(std::initializer_list<pair<Key, T>>, Compare = Compare()) -> flat_multimap<Key, T, Compare>;

    template<class Key, class T, class Compare = sgcl::less<Key>>
    flat_multimap(vector<Key>, vector<T>, Compare = Compare()) -> flat_multimap<Key, T, Compare>;

    template<class Key, class T, class Compare = sgcl::less<Key>>
    flat_multimap(sorted_equivalent_t, vector<Key>, vector<T>, Compare = Compare()) -> flat_multimap<Key, T, Compare>;

    template<class Key, class T, class Compare>
    SGCL_INLINE_HOT void swap(flat_map<Key, T, Compare>& lhs, flat_map<Key, T, Compare>& rhs) noexcept(noexcept(lhs.swap(rhs))) {
        lhs.swap(rhs);
    }

    template<class Key, class T, class Compare>
    SGCL_INLINE_HOT void swap(flat_multimap<Key, T, Compare>& lhs, flat_multimap<Key, T, Compare>& rhs) noexcept(noexcept(lhs.swap(rhs))) {
        lhs.swap(rhs);
    }

    template<class Key, class T, class Compare, class Pred>
    typename flat_map<Key, T, Compare>::size_type erase_if(flat_map<Key, T, Compare>& c, Pred pred) {
        return detail::flat_map_erase_if(c, pred);
    }

    template<class Key, class T, class Compare, class Pred>
    typename flat_multimap<Key, T, Compare>::size_type erase_if(flat_multimap<Key, T, Compare>& c, Pred pred) {
        return detail::flat_map_erase_if(c, pred);
    }
}

namespace std {
    using sgcl::erase_if;
}
