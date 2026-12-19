//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The flat containers (flat_map.h, flat_set.h): C++23's std::flat_map and
// std::flat_set over sorted sgcl::vectors, so that elements holding
// tracked pointers lie in managed buffers the collector reads.
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/type_info.h>
#include <sgcl/core/sorted_tags.h>   // sorted_unique_t, sorted_equivalent_t
#include <sgcl/core/vector.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/nothrow_function.h>
#include <sgcl/core/detail/transparent.h>

#include <algorithm>
#include <cassert>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <ranges>
#include <type_traits>
#include <utility>
#include <vector>

namespace sgcl::inline v1::detail {
    // The bounds over a sorted run of keys without a branch on the
    // comparison: the half kept is chosen by arithmetic, so the loop has
    // no jump the predictor can miss (the rule of the byte loops, DESIGN
    // 297: a missed branch per step costs more than the step); the length
    // halves every turn, ceil(log2 n) comparisons and one more.
    template<class Key, class K, class Compare>
    SGCL_INLINE_HOT size_t flat_lower_bound(const Key* first, size_t n, const K& key, const Compare& comp) noexcept(nothrow_function_object<const Compare, const Key&, const K&>) {
        if (n == 0) {
            return 0;
        }
        const Key* base = first;
        while (n > 1) {
            size_t half = n / 2;
            base += half * size_t(bool(comp(base[half], key)));
            n -= half;
        }
        return size_t(base - first) + size_t(bool(comp(*base, key)));
    }

    template<class Key, class K, class Compare>
    SGCL_INLINE_HOT size_t flat_upper_bound(const Key* first, size_t n, const K& key, const Compare& comp) noexcept(nothrow_function_object<const Compare, const K&, const Key&>) {
        if (n == 0) {
            return 0;
        }
        const Key* base = first;
        while (n > 1) {
            size_t half = n / 2;
            base += half * size_t(!comp(key, base[half]));
            n -= half;
        }
        return size_t(base - first) + size_t(!comp(key, *base));
    }

    // What the iterator of a flat map gives: std::flat_map's pair of
    // references (first the key, second the value), as a class of its
    // own derived from it, so that the common reference with the
    // element's pair, which C++20's pair does not declare (C++23 does),
    // can be declared for it below: without one the iterator is no
    // std::input_iterator and std::ranges takes nothing over the map.
    template<class Key, class V>
    struct FlatMapReference : pair<const Key&, V&> {
        using pair<const Key&, V&>::pair;
    };

    // The iterator of a flat map: a key and its value, one raw pointer
    // into each vector, moved together. Its reference is a pair of
    // references made on the spot (std::flat_map's); random access for
    // std::ranges and, as libc++ declares its own, for the algorithms of
    // C++17 too (std::prev, std::sort's tag dispatch), which read *it as a
    // value. The pointers are cleared by the destructor, as a vector's
    // iterator's: a dead iterator left in a frame is no root.
    template<class Key, class T, bool Const>
    class FlatMapIterator {
        using Value = std::conditional_t<Const, const T, T>;

    public:
        using iterator_concept = std::random_access_iterator_tag;
        using iterator_category = std::random_access_iterator_tag;   // as libc++'s std::flat_map: the algorithms of C++17 take it
        using value_type = pair<Key, T>;
        using reference = FlatMapReference<Key, Value>;
        using difference_type = ptrdiff_t;

        // What -> gives: the pair of references held, so that it->second
        // is the value itself
        class pointer {
        public:
            SGCL_INLINE_HOT const reference* operator->() const noexcept {
                return &_ref;
            }

        private:
            friend class FlatMapIterator;

            SGCL_INLINE_HOT explicit pointer(reference ref) noexcept
            : _ref(ref) {
            }

            reference _ref;
        };

        SGCL_INLINE_HOT FlatMapIterator() noexcept = default;
        FlatMapIterator(const FlatMapIterator&) noexcept = default;
        FlatMapIterator& operator=(const FlatMapIterator&) noexcept = default;

        // iterator to const_iterator, not back
        template<bool C = Const> requires C
        SGCL_INLINE_HOT FlatMapIterator(const FlatMapIterator<Key, T, false>& other) noexcept
        : _key(other._key)
        , _value(other._value) {
        }

        SGCL_INLINE_HOT ~FlatMapIterator() noexcept {
            *(const void* volatile*)&_key = nullptr;
            *(const void* volatile*)&_value = nullptr;
        }

        SGCL_INLINE_HOT reference operator*() const noexcept {
            return reference(*_key, *_value);
        }

        SGCL_INLINE_HOT pointer operator->() const noexcept {
            return pointer(**this);
        }

        SGCL_INLINE_HOT reference operator[](difference_type n) const noexcept {
            return reference(_key[n], _value[n]);
        }

        SGCL_INLINE_HOT FlatMapIterator& operator++() noexcept {
            ++_key;
            ++_value;
            return *this;
        }

        SGCL_INLINE_HOT FlatMapIterator operator++(int) noexcept {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        SGCL_INLINE_HOT FlatMapIterator& operator--() noexcept {
            --_key;
            --_value;
            return *this;
        }

        SGCL_INLINE_HOT FlatMapIterator operator--(int) noexcept {
            auto tmp = *this;
            --*this;
            return tmp;
        }

        SGCL_INLINE_HOT FlatMapIterator& operator+=(difference_type n) noexcept {
            _key += n;
            _value += n;
            return *this;
        }

        SGCL_INLINE_HOT FlatMapIterator& operator-=(difference_type n) noexcept {
            _key -= n;
            _value -= n;
            return *this;
        }

        SGCL_INLINE_HOT friend FlatMapIterator operator+(FlatMapIterator it, difference_type n) noexcept {
            it += n;
            return it;
        }

        SGCL_INLINE_HOT friend FlatMapIterator operator+(difference_type n, FlatMapIterator it) noexcept {
            it += n;
            return it;
        }

        SGCL_INLINE_HOT friend FlatMapIterator operator-(FlatMapIterator it, difference_type n) noexcept {
            it -= n;
            return it;
        }

        SGCL_INLINE_HOT friend difference_type operator-(const FlatMapIterator& a, const FlatMapIterator& b) noexcept {
            return a._key - b._key;
        }

        SGCL_INLINE_HOT friend bool operator==(const FlatMapIterator& a, const FlatMapIterator& b) noexcept {
            return a._key == b._key;
        }

        SGCL_INLINE_HOT friend std::strong_ordering operator<=>(const FlatMapIterator& a, const FlatMapIterator& b) noexcept {
            return std::compare_three_way()(a._key, b._key);
        }

    private:
        template<class, class, bool>
        friend class FlatMapIterator;
        template<class, class, class, bool>
        friend class FlatMap;

        SGCL_INLINE_HOT FlatMapIterator(const Key* key, Value* value) noexcept
        : _key(key)
        , _value(value) {
        }

        const Key* _key = nullptr;
        Value* _value = nullptr;
    };

    // What the flat containers share: the comparator and the questions
    // asked of a key against it
    template<class Key, class Compare>
    class FlatCompare {
    public:
        using key_compare = Compare;

        SGCL_INLINE_HOT key_compare key_comp() const noexcept(std::is_nothrow_copy_constructible_v<key_compare>) {
            return _comp;
        }

    protected:
        SGCL_INLINE_HOT FlatCompare() noexcept(std::is_nothrow_default_constructible_v<Compare>) = default;

        SGCL_INLINE_HOT explicit FlatCompare(const Compare& comp) noexcept(std::is_nothrow_copy_constructible_v<Compare>)
        : _comp(comp) {
        }

        // Whether a lookup with a K cannot throw: with the key type the
        // comparison is required noexcept; with another (a transparent
        // one) it may throw
        template<class K>
        SGCL_INLINE_HOT static constexpr bool _nothrow_compare() noexcept {
            if constexpr (std::is_same_v<K, Key>) {
                return true;
            } else {
                return nothrow_function_object<const Compare, const K&, const Key&> && nothrow_function_object<const Compare, const Key&, const K&>;
            }
        }

        // Whether two keys are equivalent: neither before the other
        template<class A, class B>
        SGCL_INLINE_HOT bool _equivalent(const A& a, const B& b) const noexcept(noexcept(_comp(a, b)) && noexcept(_comp(b, a))) {
            return !_comp(a, b) && !_comp(b, a);
        }

        [[no_unique_address]] Compare _comp;
    };

    // The order of the elements [from, from + n) of `keys` by Compare,
    // ties by position: a permutation of plain integers, sorted, so that
    // the elements themselves (which may hold tracked pointers) never
    // pass through a temporary buffer of std (std::stable_sort's), and the
    // first of equal keys comes first
    template<class Key, class Compare>
    vector<size_t> flat_sorted_order(const Key* keys, size_t n, const Compare& comp) {
        vector<size_t> order;
        order.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            order.push_back(i);
        }
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) noexcept {
            if (comp(keys[a], keys[b])) {
                return true;
            }
            if (comp(keys[b], keys[a])) {
                return false;
            }
            return a < b;
        });
        return order;
    }

    // std::flat_map and std::flat_multimap over two sgcl::vectors, the
    // keys sorted by Compare and the values at the same positions
    template<class Key, class T, class Compare, bool Multi>
    class FlatMap : public FlatCompare<Key, Compare> {
        using Base = FlatCompare<Key, Compare>;
        using Tag = std::conditional_t<Multi, sorted_equivalent_t, sorted_unique_t>;

        static_assert(nothrow_function_object<Compare, const Key&, const Key&>, "sgcl::flat_map: Compare must be noexcept");

    public:
        using key_type = Key;
        using mapped_type = T;
        using value_type = pair<Key, T>;
        using key_compare = Compare;
        using reference = FlatMapReference<Key, T>;
        using const_reference = FlatMapReference<Key, const T>;
        using size_type = size_t;
        using difference_type = ptrdiff_t;
        using iterator = FlatMapIterator<Key, T, false>;
        using const_iterator = FlatMapIterator<Key, T, true>;
        using reverse_iterator = std::reverse_iterator<iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;
        using key_container_type = vector<Key>;
        using mapped_container_type = vector<T>;

        // The keys and the values as extract() hands them out
        struct containers {
            key_container_type keys;
            mapped_container_type values;
        };

        // Two elements compared by their keys
        class value_compare {
        public:
            SGCL_INLINE_HOT bool operator()(const_reference x, const_reference y) const noexcept {
                return _comp(x.first, y.first);
            }

        private:
            friend class FlatMap;

            SGCL_INLINE_HOT explicit value_compare(const key_compare& comp) noexcept(std::is_nothrow_copy_constructible_v<key_compare>)
            : _comp(comp) {
            }

            [[no_unique_address]] key_compare _comp;
        };

        FlatMap() noexcept(std::is_nothrow_default_constructible_v<key_compare>) = default;

        SGCL_INLINE_HOT explicit FlatMap(const key_compare& comp) noexcept(std::is_nothrow_copy_constructible_v<key_compare>)
        : Base(comp) {
        }

        FlatMap(key_container_type keys, mapped_container_type values, const key_compare& comp = key_compare())
        : Base(comp)
        , _keys(std::move(keys))
        , _values(std::move(values)) {
            _check_sizes("sgcl::flat_map: keys and values differ in size");
            _sort_merge(0);
        }

        FlatMap(Tag, key_container_type keys, mapped_container_type values, const key_compare& comp = key_compare())
        : Base(comp)
        , _keys(std::move(keys))
        , _values(std::move(values)) {
            _check_sizes("sgcl::flat_map: keys and values differ in size");
            assert(_sorted() && "sgcl::flat_map: the keys are not sorted");
        }

        template<std::input_iterator InputIt>
        FlatMap(InputIt first, InputIt last, const key_compare& comp = key_compare())
        : Base(comp) {
            _append(first, last);
            _sort_merge(0);
        }

        template<std::input_iterator InputIt>
        FlatMap(Tag, InputIt first, InputIt last, const key_compare& comp = key_compare())
        : Base(comp) {
            _append(first, last);
            assert(_sorted() && "sgcl::flat_map: the keys are not sorted");
        }

        // From a range of the elements or of what they are made of, as
        // C++23's from_range (a map: pairs of other types, tuples of two),
        // its one form (DESIGN 1021); the end may be a sentinel
        template<ElementRange<value_type> R> FlatMap(from_range_t, R&& r, const key_compare& comp = key_compare()) : Base(comp) { _append(std::ranges::begin(r), std::ranges::end(r)); _sort_merge(0); }

        SGCL_INLINE_HOT FlatMap(std::initializer_list<value_type> ilist, const key_compare& comp = key_compare())
        : FlatMap(ilist.begin(), ilist.end(), comp) {
        }

        SGCL_INLINE_HOT FlatMap(Tag tag, std::initializer_list<value_type> ilist, const key_compare& comp = key_compare())
        : FlatMap(tag, ilist.begin(), ilist.end(), comp) {
        }

        FlatMap(const FlatMap&) = default;
        FlatMap(FlatMap&&) noexcept(std::is_nothrow_move_constructible_v<key_compare>) = default;
        FlatMap& operator=(const FlatMap&) = default;
        FlatMap& operator=(FlatMap&&) noexcept(std::is_nothrow_move_assignable_v<key_compare>) = default;

        FlatMap& operator=(std::initializer_list<value_type> ilist) {
            clear();
            _append(ilist.begin(), ilist.end());
            _sort_merge(0);
            return *this;
        }

        // Iterators
        SGCL_INLINE_HOT iterator begin() noexcept {
            return iterator(_keys.data(), _values.data());
        }

        SGCL_INLINE_HOT const_iterator begin() const noexcept {
            return const_iterator(_keys.data(), _values.data());
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept {
            return begin();
        }

        SGCL_INLINE_HOT iterator end() noexcept {
            return begin() + difference_type(size());
        }

        SGCL_INLINE_HOT const_iterator end() const noexcept {
            return begin() + difference_type(size());
        }

        SGCL_INLINE_HOT const_iterator cend() const noexcept {
            return end();
        }

        SGCL_INLINE_HOT reverse_iterator rbegin() noexcept {
            return reverse_iterator(end());
        }

        SGCL_INLINE_HOT const_reverse_iterator rbegin() const noexcept {
            return const_reverse_iterator(end());
        }

        SGCL_INLINE_HOT const_reverse_iterator crbegin() const noexcept {
            return rbegin();
        }

        SGCL_INLINE_HOT reverse_iterator rend() noexcept {
            return reverse_iterator(begin());
        }

        SGCL_INLINE_HOT const_reverse_iterator rend() const noexcept {
            return const_reverse_iterator(begin());
        }

        SGCL_INLINE_HOT const_reverse_iterator crend() const noexcept {
            return rend();
        }

        // Capacity
        SGCL_INLINE_HOT bool empty() const noexcept {
            return _keys.empty();
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return _keys.size();
        }

        SGCL_INLINE_HOT size_type max_size() const noexcept {
            return std::min(_keys.max_size(), _values.max_size());
        }

        // The ends of the order
        SGCL_INLINE_HOT const_reference min() const noexcept {
            return const_reference(_keys.front(), _values.front());
        }

        SGCL_INLINE_HOT const_reference max() const noexcept {
            return const_reference(_keys.back(), _values.back());
        }

        // Modifiers
        template<class... A>
        auto emplace(A&&... a) {
            value_type v(std::forward<A>(a)...);
            if constexpr (Multi) {
                return _insert_at(_upper(v.first), std::move(v.first), std::move(v.second));
            } else {
                return _try_emplace(std::move(v.first), std::move(v.second));
            }
        }

        template<class... A>
        iterator emplace_hint(const_iterator hint, A&&... a) {
            value_type v(std::forward<A>(a)...);
            return _try_emplace_hint(hint, std::move(v.first), std::move(v.second));
        }

        SGCL_INLINE_HOT auto insert(const value_type& value) {
            if constexpr (Multi) {
                return _insert_at(_upper(value.first), value.first, value.second);
            } else {
                return _try_emplace(value.first, value.second);
            }
        }

        SGCL_INLINE_HOT auto insert(value_type&& value) {
            if constexpr (Multi) {
                return _insert_at(_upper(value.first), std::move(value.first), std::move(value.second));
            } else {
                return _try_emplace(std::move(value.first), std::move(value.second));
            }
        }

        template<class P> requires std::is_constructible_v<value_type, P&&>
        SGCL_INLINE_HOT auto insert(P&& value) {
            return emplace(std::forward<P>(value));
        }

        SGCL_INLINE_HOT iterator insert(const_iterator hint, const value_type& value) {
            return _try_emplace_hint(hint, value.first, value.second);
        }

        SGCL_INLINE_HOT iterator insert(const_iterator hint, value_type&& value) {
            return _try_emplace_hint(hint, std::move(value.first), std::move(value.second));
        }

        template<class P> requires std::is_constructible_v<value_type, P&&>
        SGCL_INLINE_HOT iterator insert(const_iterator hint, P&& value) {
            return emplace_hint(hint, std::forward<P>(value));
        }

        // A range: appended, the appended part sorted, the two merged
        template<std::input_iterator InputIt>
        void insert(InputIt first, InputIt last) {
            auto from = size();
            _append(first, last);
            _sort_merge(from);
        }

        template<std::input_iterator InputIt>
        void insert(Tag, InputIt first, InputIt last) {
            auto from = size();
            _append(first, last);
            _sort_merge(from);
        }

        // A range: appended, the appended part sorted, the two merged
        template<ElementRange<value_type> R> void insert_range(R&& r) { auto from = size(); _append(std::ranges::begin(r), std::ranges::end(r)); _sort_merge(from); }

        SGCL_INLINE_HOT void insert(std::initializer_list<value_type> ilist) {
            insert(ilist.begin(), ilist.end());
        }

        SGCL_INLINE_HOT void insert(Tag tag, std::initializer_list<value_type> ilist) {
            insert(tag, ilist.begin(), ilist.end());
        }

        SGCL_INLINE_HOT iterator erase(iterator pos) noexcept(_nothrow_erase()) {
            return erase(const_iterator(pos));
        }

        SGCL_INLINE_HOT iterator erase(const_iterator pos) noexcept(_nothrow_erase()) {
            auto i = _index(pos);
            _guarded([&] {
                _keys.erase(_keys.begin() + difference_type(i));
                _values.erase(_values.begin() + difference_type(i));
            });
            return _at(i);
        }

        iterator erase(const_iterator first, const_iterator last) noexcept(_nothrow_erase()) {
            auto i = _index(first);
            auto j = _index(last);
            _guarded([&] {
                _keys.erase(_keys.begin() + difference_type(i), _keys.begin() + difference_type(j));
                _values.erase(_values.begin() + difference_type(i), _values.begin() + difference_type(j));
            });
            return _at(i);
        }

        SGCL_INLINE_HOT size_type erase(const key_type& key) noexcept(_nothrow_erase()) {
            return _erase(key);
        }

        template<class K> requires TransparentCompare<key_compare> && (!std::is_convertible_v<K, iterator>) && (!std::is_convertible_v<K, const_iterator>)
        SGCL_INLINE_HOT size_type erase(K&& key) noexcept(_nothrow_erase() && Base::template _nothrow_compare<std::remove_cvref_t<K>>()) {
            return _erase(key);
        }

        SGCL_INLINE_HOT void swap(FlatMap& other) noexcept(std::is_nothrow_swappable_v<key_compare>) {
            using std::swap;
            _keys.swap(other._keys);
            _values.swap(other._values);
            swap(this->_comp, other._comp);
        }

        SGCL_INLINE_HOT void clear() noexcept {
            _keys.clear();
            _values.clear();
        }

        // The two vectors handed out; the map is left empty
        SGCL_INLINE_HOT containers extract() && noexcept {
            containers c{std::move(_keys), std::move(_values)};
            _keys.clear();
            _values.clear();
            return c;
        }

        // The two vectors taken in place of the elements: sorted by the
        // keys (unique ones for a map), as the tagged constructor takes them
        void replace(key_container_type&& keys, mapped_container_type&& values) {
            if (keys.size() != values.size()) {
                throw invalid_argument("sgcl::flat_map::replace: keys and values differ in size");
            }
            _keys = std::move(keys);
            _values = std::move(values);
            assert(_sorted() && "sgcl::flat_map::replace: the keys are not sorted");
        }

        // Observers
        SGCL_INLINE_HOT value_compare value_comp() const noexcept(std::is_nothrow_copy_constructible_v<key_compare>) {
            return value_compare(this->_comp);
        }

        SGCL_INLINE_HOT const key_container_type& keys() const noexcept {
            return _keys;
        }

        SGCL_INLINE_HOT const mapped_container_type& values() const noexcept {
            return _values;
        }

        // Every value under a key, as a run of the values vector (in place
        // of mixin::lookup's view over the pairs, which std's elements view
        // does not take for a reference of the library's own)
        template<class K>
        SGCL_INLINE_HOT auto values_of(const K& key) noexcept(Base::template _nothrow_compare<K>()) requires (std::is_same_v<K, Key> || TransparentCompare<key_compare>) {
            auto [i, j] = _equal_range(key);
            return std::ranges::subrange(_values.begin() + difference_type(i), _values.begin() + difference_type(j));
        }

        template<class K>
        SGCL_INLINE_HOT auto values_of(const K& key) const noexcept(Base::template _nothrow_compare<K>()) requires (std::is_same_v<K, Key> || TransparentCompare<key_compare>) {
            auto [i, j] = _equal_range(key);
            return std::ranges::subrange(_values.cbegin() + difference_type(i), _values.cbegin() + difference_type(j));
        }

        // Lookup
        SGCL_INLINE_HOT iterator find(const key_type& key) noexcept {
            return _at(_find(key));
        }

        SGCL_INLINE_HOT const_iterator find(const key_type& key) const noexcept {
            return _at(_find(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT iterator find(const K& key) noexcept(Base::template _nothrow_compare<K>()) {
            return _at(_find(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT const_iterator find(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            return _at(_find(key));
        }

        SGCL_INLINE_HOT size_type count(const key_type& key) const noexcept {
            return _count(key);
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT size_type count(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            return _count(key);
        }

        SGCL_INLINE_HOT bool contains(const key_type& key) const noexcept {
            return _find(key) != size();
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT bool contains(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            return _find(key) != size();
        }

        SGCL_INLINE_HOT iterator lower_bound(const key_type& key) noexcept {
            return _at(_lower(key));
        }

        SGCL_INLINE_HOT const_iterator lower_bound(const key_type& key) const noexcept {
            return _at(_lower(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT iterator lower_bound(const K& key) noexcept(Base::template _nothrow_compare<K>()) {
            return _at(_lower(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT const_iterator lower_bound(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            return _at(_lower(key));
        }

        SGCL_INLINE_HOT iterator upper_bound(const key_type& key) noexcept {
            return _at(_upper(key));
        }

        SGCL_INLINE_HOT const_iterator upper_bound(const key_type& key) const noexcept {
            return _at(_upper(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT iterator upper_bound(const K& key) noexcept(Base::template _nothrow_compare<K>()) {
            return _at(_upper(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT const_iterator upper_bound(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            return _at(_upper(key));
        }

        SGCL_INLINE_HOT pair<iterator, iterator> equal_range(const key_type& key) noexcept {
            auto [i, j] = _equal_range(key);
            return {_at(i), _at(j)};
        }

        SGCL_INLINE_HOT pair<const_iterator, const_iterator> equal_range(const key_type& key) const noexcept {
            auto [i, j] = _equal_range(key);
            return {_at(i), _at(j)};
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT pair<iterator, iterator> equal_range(const K& key) noexcept(Base::template _nothrow_compare<K>()) {
            auto [i, j] = _equal_range(key);
            return {_at(i), _at(j)};
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT pair<const_iterator, const_iterator> equal_range(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            auto [i, j] = _equal_range(key);
            return {_at(i), _at(j)};
        }

    protected:
        SGCL_INLINE_HOT iterator _at(size_t i) noexcept {
            return iterator(_keys.data() + i, _values.data() + i);
        }

        SGCL_INLINE_HOT const_iterator _at(size_t i) const noexcept {
            return const_iterator(_keys.data() + i, _values.data() + i);
        }

        SGCL_INLINE_HOT size_t _index(const_iterator it) const noexcept {
            return size_t(it._key - _keys.data());
        }

        template<class K>
        SGCL_INLINE_HOT size_t _lower(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            return flat_lower_bound(_keys.data(), _keys.size(), key, this->_comp);
        }

        template<class K>
        SGCL_INLINE_HOT size_t _upper(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            return flat_upper_bound(_keys.data(), _keys.size(), key, this->_comp);
        }

        // The position of the (first) element under key, size() when absent
        template<class K>
        SGCL_INLINE_HOT size_t _find(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            auto i = _lower(key);
            return i < size() && !this->_comp(key, _keys[i]) ? i : size();
        }

        template<class K>
        SGCL_INLINE_HOT pair<size_t, size_t> _equal_range(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            auto i = _lower(key);
            if constexpr (Multi) {
                return {i, i + flat_upper_bound(_keys.data() + i, size() - i, key, this->_comp)};
            } else {
                return {i, i + size_t(i < size() && !this->_comp(key, _keys[i]))};
            }
        }

        template<class K>
        SGCL_INLINE_HOT size_t _count(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            auto [i, j] = _equal_range(key);
            return j - i;
        }

        // The value under key as a pointer, null when absent: mixin::lookup's read
        template<class K>
        SGCL_INLINE_HOT T* _value_of(const K& key) noexcept(Base::template _nothrow_compare<K>()) {
            auto i = _find(key);
            return i < size() ? _values.data() + i : nullptr;
        }

        template<class K>
        SGCL_INLINE_HOT const T* _value_of(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            auto i = _find(key);
            return i < size() ? _values.data() + i : nullptr;
        }

        SGCL_INLINE_HOT static constexpr bool _nothrow_erase() noexcept {
            return std::is_nothrow_move_assignable_v<Key> && std::is_nothrow_move_assignable_v<T>;
        }

        // Whether no move of an element may throw: then a vector's change
        // that throws leaves it as it was (vector's strong cases); else a
        // throw may leave a moved-from element anywhere, and the map is
        // cleared to stay sorted
        static constexpr bool NothrowMoves = std::is_nothrow_move_constructible_v<Key> && std::is_nothrow_move_assignable_v<Key>
            && std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T>;

        template<class F>
        SGCL_INLINE_HOT void _guarded(F&& f) noexcept(noexcept(f())) {
            if constexpr (noexcept(f())) {
                f();
            } else {
                try {
                    f();
                } catch (...) {
                    clear();
                    throw;
                }
            }
        }

        template<class K>
        size_type _erase(const K& key) noexcept(_nothrow_erase() && Base::template _nothrow_compare<K>()) {
            auto [i, j] = _equal_range(key);
            if (i != j) {
                _guarded([&] {
                    _keys.erase(_keys.begin() + difference_type(i), _keys.begin() + difference_type(j));
                    _values.erase(_values.begin() + difference_type(i), _values.begin() + difference_type(j));
                });
            }
            return j - i;
        }

        // A new element at position i: the value first, then the key, so
        // that arguments naming a key of this map are read before the keys
        // move; a key naming one of the values is copied before the values
        // move. A throw with moves that cannot throw comes from the
        // construction, before anything moved (vector::emplace): the value
        // inserted, if it was, is taken out again and the map is as it
        // was. With moves that may throw, a vector may be left with a
        // moved-from element anywhere in it: the map is cleared.
        template<class K, class... A>
        iterator _insert_at(size_t i, K&& key, A&&... a) {
            if constexpr (std::is_same_v<std::remove_cvref_t<K>, T>) {
                if (_inside(_values, std::addressof(key))) {
                    Key copy(key);
                    return _insert_at(i, std::move(copy), std::forward<A>(a)...);
                }
            }
            auto n = size();
            try {
                _values.emplace(_values.begin() + difference_type(i), std::forward<A>(a)...);
                _keys.emplace(_keys.begin() + difference_type(i), std::forward<K>(key));
            } catch (...) {
                if constexpr (NothrowMoves) {
                    if (_values.size() != n) {
                        _values.erase(_values.begin() + difference_type(i));
                    }
                } else {
                    clear();
                }
                throw;
            }
            return _at(i);
        }

        template<class K, class... A>
        pair<iterator, bool> _try_emplace(K&& key, A&&... a) {
            auto i = _lower(key);
            if (i < size() && !this->_comp(key, _keys[i])) {
                return {_at(i), false};
            }
            return {_insert_at(i, std::forward<K>(key), std::forward<A>(a)...), true};
        }

        // With a hint: the position right before `hint` when the key
        // belongs there (one or two comparisons), a search otherwise; an
        // equal key of a multimap goes as close to the hint as the order lets
        template<class K, class... A>
        iterator _try_emplace_hint(const_iterator hint, K&& key, A&&... a) {
            auto h = _index(hint);
            auto n = size();
            if constexpr (Multi) {
                // the order holds at h when keys[h - 1] <= key <= keys[h]
                if ((h == 0 || !this->_comp(key, _keys[h - 1])) && (h == n || !this->_comp(_keys[h], key))) {
                    return _insert_at(h, std::forward<K>(key), std::forward<A>(a)...);
                }
                if (h < n && this->_comp(_keys[h], key)) {   // after the hint: as close to it as the order lets
                    return _insert_at(h + flat_lower_bound(_keys.data() + h, n - h, key, this->_comp), std::forward<K>(key), std::forward<A>(a)...);
                }
                return _insert_at(flat_upper_bound(_keys.data(), h, key, this->_comp), std::forward<K>(key), std::forward<A>(a)...);
            } else {
                if ((h == 0 || this->_comp(_keys[h - 1], key)) && (h == n || this->_comp(key, _keys[h]))) {
                    return _insert_at(h, std::forward<K>(key), std::forward<A>(a)...);
                }
                return _try_emplace(std::forward<K>(key), std::forward<A>(a)...).first;
            }
        }

        template<class K, class M>
        pair<iterator, bool> _insert_or_assign(K&& key, M&& obj) {
            auto i = _lower(key);
            if (i < size() && !this->_comp(key, _keys[i])) {
                _values[i] = std::forward<M>(obj);
                return {_at(i), false};
            }
            return {_insert_at(i, std::forward<K>(key), std::forward<M>(obj)), true};
        }

        template<class K, class M>
        iterator _insert_or_assign_hint(const_iterator hint, K&& key, M&& obj) {
            auto h = _index(hint);
            auto n = size();
            if (h < n && !this->_comp(key, _keys[h]) && !this->_comp(_keys[h], key)) {
                _values[h] = std::forward<M>(obj);
                return _at(h);
            }
            if ((h == 0 || this->_comp(_keys[h - 1], key)) && (h == n || this->_comp(key, _keys[h]))) {
                return _insert_at(h, std::forward<K>(key), std::forward<M>(obj));
            }
            return _insert_or_assign(std::forward<K>(key), std::forward<M>(obj)).first;
        }

        template<class K>
        optional<T> _take(const K& key) noexcept(std::is_nothrow_move_constructible_v<T> && _nothrow_erase() && Base::template _nothrow_compare<K>()) {
            auto i = _find(key);
            if (i == size()) {
                return nullopt;
            }
            optional<T> value(std::move(_values[i]));
            _guarded([&] {
                _keys.erase(_keys.begin() + difference_type(i));
                _values.erase(_values.begin() + difference_type(i));
            });
            return value;
        }

        template<class K>
        SGCL_INLINE_HOT T& _at_key(const K& key, const char* what) {
            auto i = _find(key);
            if (i == size()) {
                throw out_of_range(what);
            }
            return _values[i];
        }

        template<class K>
        SGCL_INLINE_HOT const T& _at_key(const K& key, const char* what) const {
            auto i = _find(key);
            if (i == size()) {
                throw out_of_range(what);
            }
            return _values[i];
        }

    private:
        template<class V>
        SGCL_INLINE_HOT static bool _inside(const vector<V>& v, const void* p) noexcept {
            auto data = (uintptr_t)v.data();
            return data && (uintptr_t)p - data < v.size() * sizeof(V);
        }

        void _check_sizes(const char* what) const {
            if (_keys.size() != _values.size()) {
                throw invalid_argument(what);
            }
        }

        // Whether the keys are in the order of the container: increasing
        // (non-decreasing for a multimap) from `from` on, and after the
        // ones before it
        bool _sorted(size_t from = 0) const noexcept {
            for (auto i = std::max<size_t>(from, 1), n = size(); i < n; ++i) {
                if (Multi ? bool(this->_comp(_keys[i], _keys[i - 1])) : !this->_comp(_keys[i - 1], _keys[i])) {
                    return false;
                }
            }
            return true;
        }

        // The elements of a range appended to the two vectors, each made a
        // value_type first (a range of pairs of other types converts); a
        // throw takes the appended part out again
        template<class It, class S>
        void _append(It first, S last) {
            auto from = size();
            if constexpr (std::forward_iterator<It>) {
                auto n = size_t(std::ranges::distance(first, last));
                // geometric: an exact reserve per insert made new vectors
                // of the whole size each time (k inserts into n elements:
                // k x n of managed buffers, DESIGN 581)
                if (from + n > _keys.capacity()) {
                    _keys.reserve(std::max(from + n, 2 * _keys.capacity()));
                }
                if (from + n > _values.capacity()) {
                    _values.reserve(std::max(from + n, 2 * _values.capacity()));
                }
            }
            try {
                for (; first != last; ++first) {
                    value_type v = make_element<value_type>(*first);
                    _keys.emplace_back(std::move(v.first));
                    try {
                        _values.emplace_back(std::move(v.second));
                    } catch (...) {
                        _keys.pop_back();
                        throw;
                    }
                }
            } catch (...) {
                _keys.erase(_keys.begin() + difference_type(from), _keys.end());
                _values.erase(_values.begin() + difference_type(from), _values.end());
                throw;
            }
        }

        // The elements from `from` on sorted into the ones before them (a
        // map keeps the first of equal keys, those already in it before the
        // new ones): nothing to do when they come in order; else their
        // order sorted as a permutation and the two runs merged into new
        // vectors. A throw on the way (an element's move) leaves the map
        // empty.
        void _sort_merge(size_t from) {
            if (_sorted(from)) {
                return;
            }
            try {
                _merge(from);
            } catch (...) {
                clear();
                throw;
            }
        }

        // Keys and values without tracked words, copied as bytes: sorted
        // as pairs in a std buffer (plain memory holds nothing the
        // collector needs), the sort std::stable_sort's
        static constexpr bool Plain = std::is_trivially_copyable_v<Key> && std::is_trivially_copyable_v<T>
            && !TypeInfo<Key>::MayContainTracked && !TypeInfo<T>::MayContainTracked;

        void _merge(size_t from) {
            const size_t n = size();
            if constexpr (Plain) {
                _merge_plain(from);
            } else {
                _merge_order(from);
            }
            // a merge that dropped more than half (equal keys) gives the
            // room back: a map of one key made from a million equal ones
            // does not keep the million's buffers (a merge that dropped
            // less keeps the room it had, a reserve's too)
            if (!Multi && _keys.size() < n / 2 && _keys.size() < _keys.capacity() / 2) {
                _keys.shrink_to_fit();
                _values.shrink_to_fit();
            }
        }

        // The new elements, sorted, merged into the old ones where they lie:
        // from the back (the vectors already hold n), the old one of equal
        // keys before the new; then, for a map, the equal keys after the
        // first dropped. No vector of n made per insert: a run of range
        // inserts is O(n) work each but no O(n) garbage each (close-encio,
        // DESIGN 581: 165 inserts of 10 left 2.7 MB of managed buffers)
        template<class NewKey, class NewValue>
        void _merge_back(size_t from, size_t m, NewKey&& new_key, NewValue&& new_value) {
            size_t i = from, j = m, k = from + m;
            while (j > 0) {
                if (i > 0 && this->_comp(new_key(j - 1), _keys[i - 1])) {
                    --i;
                    --k;
                    _keys[k] = std::move(_keys[i]);
                    _values[k] = std::move(_values[i]);
                } else {
                    --j;
                    --k;
                    _keys[k] = new_key(j);
                    _values[k] = new_value(j);
                }
            }
            if constexpr (!Multi) {
                const size_t n = size();
                size_t w = 0;
                for (size_t r = 0; r < n; ++r) {
                    if (w && !this->_comp(_keys[w - 1], _keys[r])) {
                        continue;   // equal to the last one kept: the first of equal keys stays
                    }
                    if (w != r) {
                        _keys[w] = std::move(_keys[r]);
                        _values[w] = std::move(_values[r]);
                    }
                    ++w;
                }
                _keys.erase(_keys.begin() + difference_type(w), _keys.end());
                _values.erase(_values.begin() + difference_type(w), _values.end());
            }
        }

        void _merge_plain(size_t from) {
            auto n = size();
            std::vector<pair<Key, T>> added;
            added.reserve(n - from);
            for (auto i = from; i < n; ++i) {
                added.emplace_back(_keys[i], _values[i]);
            }
            std::stable_sort(added.begin(), added.end(), [&](const auto& a, const auto& b) noexcept {
                return this->_comp(a.first, b.first);
            });
            _merge_back(from, added.size(), [&](size_t j) -> const Key& { return added[j].first; },
                        [&](size_t j) -> const T& { return added[j].second; });
        }

        void _merge_order(size_t from) {
            auto n = size();
            auto m = n - from;
            vector<size_t> order = flat_sorted_order(_keys.data() + from, m, this->_comp);
            // the new elements moved out in their order (m of them, not n)
            key_container_type keys;
            mapped_container_type values;
            keys.reserve(m);
            values.reserve(m);
            for (size_t j = 0; j < m; ++j) {
                keys.emplace_back(std::move(_keys[from + order[j]]));
                values.emplace_back(std::move(_values[from + order[j]]));
            }
            _merge_back(from, m, [&](size_t j) -> Key&& { return std::move(keys[j]); },
                        [&](size_t j) -> T&& { return std::move(values[j]); });
        }

        key_container_type _keys;
        mapped_container_type _values;
    };

    // std::flat_set and std::flat_multiset over one sgcl::vector sorted by
    // Compare
    template<class Key, class Compare, bool Multi>
    class FlatSet : public FlatCompare<Key, Compare> {
        using Base = FlatCompare<Key, Compare>;
        using Tag = std::conditional_t<Multi, sorted_equivalent_t, sorted_unique_t>;

        static_assert(nothrow_function_object<Compare, const Key&, const Key&>, "sgcl::flat_set: Compare must be noexcept");

    public:
        using key_type = Key;
        using value_type = Key;
        using key_compare = Compare;
        using value_compare = Compare;
        using reference = const Key&;
        using const_reference = const Key&;
        using size_type = size_t;
        using difference_type = ptrdiff_t;
        using container_type = vector<Key>;
        using iterator = typename container_type::const_iterator;
        using const_iterator = typename container_type::const_iterator;
        using reverse_iterator = std::reverse_iterator<iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;

        FlatSet() noexcept(std::is_nothrow_default_constructible_v<key_compare>) = default;

        SGCL_INLINE_HOT explicit FlatSet(const key_compare& comp) noexcept(std::is_nothrow_copy_constructible_v<key_compare>)
        : Base(comp) {
        }

        explicit FlatSet(container_type keys, const key_compare& comp = key_compare())
        : Base(comp)
        , _keys(std::move(keys)) {
            _sort_merge(0);
        }

        FlatSet(Tag, container_type keys, const key_compare& comp = key_compare())
        : Base(comp)
        , _keys(std::move(keys)) {
            assert(_sorted() && "sgcl::flat_set: the keys are not sorted");
        }

        template<std::input_iterator InputIt>
        FlatSet(InputIt first, InputIt last, const key_compare& comp = key_compare())
        : Base(comp) {
            _append(first, last);
            _sort_merge(0);
        }

        template<std::input_iterator InputIt>
        FlatSet(Tag, InputIt first, InputIt last, const key_compare& comp = key_compare())
        : Base(comp) {
            _append(first, last);
            assert(_sorted() && "sgcl::flat_set: the keys are not sorted");
        }

        // From a range of the elements or of what they are made of, as
        // C++23's from_range (a map: pairs of other types, tuples of two),
        // its one form (DESIGN 1021); the end may be a sentinel
        template<ElementRange<value_type> R> FlatSet(from_range_t, R&& r, const key_compare& comp = key_compare()) : Base(comp) { _append(std::ranges::begin(r), std::ranges::end(r)); _sort_merge(0); }

        SGCL_INLINE_HOT FlatSet(std::initializer_list<value_type> ilist, const key_compare& comp = key_compare())
        : FlatSet(ilist.begin(), ilist.end(), comp) {
        }

        SGCL_INLINE_HOT FlatSet(Tag tag, std::initializer_list<value_type> ilist, const key_compare& comp = key_compare())
        : FlatSet(tag, ilist.begin(), ilist.end(), comp) {
        }

        FlatSet(const FlatSet&) = default;
        FlatSet(FlatSet&&) noexcept(std::is_nothrow_move_constructible_v<key_compare>) = default;
        FlatSet& operator=(const FlatSet&) = default;
        FlatSet& operator=(FlatSet&&) noexcept(std::is_nothrow_move_assignable_v<key_compare>) = default;

        FlatSet& operator=(std::initializer_list<value_type> ilist) {
            clear();
            _append(ilist.begin(), ilist.end());
            _sort_merge(0);
            return *this;
        }

        // Iterators
        SGCL_INLINE_HOT const_iterator begin() const noexcept {
            return _keys.cbegin();
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept {
            return begin();
        }

        SGCL_INLINE_HOT const_iterator end() const noexcept {
            return _keys.cend();
        }

        SGCL_INLINE_HOT const_iterator cend() const noexcept {
            return end();
        }

        SGCL_INLINE_HOT const_reverse_iterator rbegin() const noexcept {
            return const_reverse_iterator(end());
        }

        SGCL_INLINE_HOT const_reverse_iterator crbegin() const noexcept {
            return rbegin();
        }

        SGCL_INLINE_HOT const_reverse_iterator rend() const noexcept {
            return const_reverse_iterator(begin());
        }

        SGCL_INLINE_HOT const_reverse_iterator crend() const noexcept {
            return rend();
        }

        // Capacity
        SGCL_INLINE_HOT bool empty() const noexcept {
            return _keys.empty();
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return _keys.size();
        }

        SGCL_INLINE_HOT size_type max_size() const noexcept {
            return _keys.max_size();
        }

        // The ends of the order
        SGCL_INLINE_HOT const value_type& min() const noexcept {
            return _keys.front();
        }

        SGCL_INLINE_HOT const value_type& max() const noexcept {
            return _keys.back();
        }

        // Modifiers
        template<class... A>
        auto emplace(A&&... a) {
            if constexpr (sizeof...(A) == 1 && (std::is_same_v<std::remove_cvref_t<A>, Key> && ...)) {
                return _insert(std::forward<A>(a)...);
            } else {
                Key key(std::forward<A>(a)...);
                return _insert(std::move(key));
            }
        }

        template<class... A>
        iterator emplace_hint(const_iterator hint, A&&... a) {
            if constexpr (sizeof...(A) == 1 && (std::is_same_v<std::remove_cvref_t<A>, Key> && ...)) {
                return _insert_hint(hint, std::forward<A>(a)...);
            } else {
                Key key(std::forward<A>(a)...);
                return _insert_hint(hint, std::move(key));
            }
        }

        SGCL_INLINE_HOT auto insert(const value_type& value) {
            return _insert(value);
        }

        SGCL_INLINE_HOT auto insert(value_type&& value) {
            return _insert(std::move(value));
        }

        // A key of another type the comparison takes, made a Key only when
        // it is absent (a set; a multiset makes it always)
        template<class K> requires TransparentCompare<key_compare> && std::is_constructible_v<Key, K&&> && (!std::is_convertible_v<K, const_iterator>)
        SGCL_INLINE_HOT auto insert(K&& key) {
            if constexpr (Multi) {
                return _insert(Key(std::forward<K>(key)));
            } else {
                auto i = _lower(key);
                if (i < size() && !this->_comp(key, _keys[i])) {
                    return pair<iterator, bool>(_at(i), false);
                }
                _emplace_at(i, std::forward<K>(key));
                return pair<iterator, bool>(_at(i), true);
            }
        }

        SGCL_INLINE_HOT iterator insert(const_iterator hint, const value_type& value) {
            return _insert_hint(hint, value);
        }

        SGCL_INLINE_HOT iterator insert(const_iterator hint, value_type&& value) {
            return _insert_hint(hint, std::move(value));
        }

        template<class K> requires TransparentCompare<key_compare> && std::is_constructible_v<Key, K&&>
        SGCL_INLINE_HOT iterator insert(const_iterator hint, K&& key) {
            return _insert_hint(hint, Key(std::forward<K>(key)));
        }

        template<std::input_iterator InputIt>
        void insert(InputIt first, InputIt last) {
            auto from = size();
            _append(first, last);
            _sort_merge(from);
        }

        template<std::input_iterator InputIt>
        void insert(Tag, InputIt first, InputIt last) {
            auto from = size();
            _append(first, last);
            _sort_merge(from);
        }

        // A range: appended, the appended part sorted, the two merged
        template<ElementRange<value_type> R> void insert_range(R&& r) { auto from = size(); _append(std::ranges::begin(r), std::ranges::end(r)); _sort_merge(from); }

        SGCL_INLINE_HOT void insert(std::initializer_list<value_type> ilist) {
            insert(ilist.begin(), ilist.end());
        }

        SGCL_INLINE_HOT void insert(Tag tag, std::initializer_list<value_type> ilist) {
            insert(tag, ilist.begin(), ilist.end());
        }

        SGCL_INLINE_HOT iterator erase(const_iterator pos) noexcept(std::is_nothrow_move_assignable_v<Key>) {
            auto i = size_t(pos - _keys.cbegin());
            _guarded([&] { _keys.erase(pos); });
            return _at(i);
        }

        SGCL_INLINE_HOT iterator erase(const_iterator first, const_iterator last) noexcept(std::is_nothrow_move_assignable_v<Key>) {
            auto i = size_t(first - _keys.cbegin());
            _guarded([&] { _keys.erase(first, last); });
            return _at(i);
        }

        SGCL_INLINE_HOT size_type erase(const key_type& key) noexcept(std::is_nothrow_move_assignable_v<Key>) {
            return _erase(key);
        }

        template<class K> requires TransparentCompare<key_compare> && (!std::is_convertible_v<K, const_iterator>)
        SGCL_INLINE_HOT size_type erase(K&& key) noexcept(std::is_nothrow_move_assignable_v<Key> && Base::template _nothrow_compare<std::remove_cvref_t<K>>()) {
            return _erase(key);
        }

        SGCL_INLINE_HOT void swap(FlatSet& other) noexcept(std::is_nothrow_swappable_v<key_compare>) {
            using std::swap;
            _keys.swap(other._keys);
            swap(this->_comp, other._comp);
        }

        SGCL_INLINE_HOT void clear() noexcept {
            _keys.clear();
        }

        // The vector handed out; the set is left empty
        SGCL_INLINE_HOT container_type extract() && noexcept {
            container_type keys(std::move(_keys));
            _keys.clear();
            return keys;
        }

        // The vector taken in place of the elements: sorted (and unique
        // for a set), as the tagged constructor takes it
        SGCL_INLINE_HOT void replace(container_type&& keys) noexcept {
            _keys = std::move(keys);
            assert(_sorted() && "sgcl::flat_set::replace: the keys are not sorted");
        }

        // Observers
        SGCL_INLINE_HOT value_compare value_comp() const noexcept(std::is_nothrow_copy_constructible_v<key_compare>) {
            return this->_comp;
        }

        // Lookup
        SGCL_INLINE_HOT const_iterator find(const key_type& key) const noexcept {
            return _at(_find(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT const_iterator find(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            return _at(_find(key));
        }

        SGCL_INLINE_HOT size_type count(const key_type& key) const noexcept {
            auto [i, j] = _equal_range(key);
            return j - i;
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT size_type count(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            auto [i, j] = _equal_range(key);
            return j - i;
        }

        SGCL_INLINE_HOT bool contains(const key_type& key) const noexcept {
            return _find(key) != size();
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT bool contains(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            return _find(key) != size();
        }

        SGCL_INLINE_HOT const_iterator lower_bound(const key_type& key) const noexcept {
            return _at(_lower(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT const_iterator lower_bound(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            return _at(_lower(key));
        }

        SGCL_INLINE_HOT const_iterator upper_bound(const key_type& key) const noexcept {
            return _at(_upper(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT const_iterator upper_bound(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            return _at(_upper(key));
        }

        SGCL_INLINE_HOT pair<const_iterator, const_iterator> equal_range(const key_type& key) const noexcept {
            auto [i, j] = _equal_range(key);
            return {_at(i), _at(j)};
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT pair<const_iterator, const_iterator> equal_range(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            auto [i, j] = _equal_range(key);
            return {_at(i), _at(j)};
        }

    protected:
        SGCL_INLINE_HOT const_iterator _at(size_t i) const noexcept {
            return _keys.cbegin() + difference_type(i);
        }

        template<class K>
        SGCL_INLINE_HOT size_t _lower(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            return flat_lower_bound(_keys.data(), _keys.size(), key, this->_comp);
        }

        template<class K>
        SGCL_INLINE_HOT size_t _upper(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            return flat_upper_bound(_keys.data(), _keys.size(), key, this->_comp);
        }

        template<class K>
        SGCL_INLINE_HOT size_t _find(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            auto i = _lower(key);
            return i < size() && !this->_comp(key, _keys[i]) ? i : size();
        }

        template<class K>
        SGCL_INLINE_HOT pair<size_t, size_t> _equal_range(const K& key) const noexcept(Base::template _nothrow_compare<K>()) {
            auto i = _lower(key);
            if constexpr (Multi) {
                return {i, i + flat_upper_bound(_keys.data() + i, size() - i, key, this->_comp)};
            } else {
                return {i, i + size_t(i < size() && !this->_comp(key, _keys[i]))};
            }
        }

        template<class K>
        size_type _erase(const K& key) noexcept(std::is_nothrow_move_assignable_v<Key> && Base::template _nothrow_compare<K>()) {
            auto [i, j] = _equal_range(key);
            if (i != j) {
                _guarded([&] { _keys.erase(_keys.begin() + difference_type(i), _keys.begin() + difference_type(j)); });
            }
            return j - i;
        }

        // One key: a set's where it is absent (pair<iterator, bool>), a
        // multiset's after the equal ones (iterator)
        template<class K>
        auto _insert(K&& key) {
            if constexpr (Multi) {
                auto i = _upper(key);
                _emplace_at(i, std::forward<K>(key));
                return _at(i);
            } else {
                auto i = _lower(key);
                if (i < size() && !this->_comp(key, _keys[i])) {
                    return pair<iterator, bool>(_at(i), false);
                }
                _emplace_at(i, std::forward<K>(key));
                return pair<iterator, bool>(_at(i), true);
            }
        }

        template<class K>
        iterator _insert_hint(const_iterator hint, K&& key) {
            auto h = size_t(hint - _keys.cbegin());
            auto n = size();
            if constexpr (Multi) {
                if ((h == 0 || !this->_comp(key, _keys[h - 1])) && (h == n || !this->_comp(_keys[h], key))) {
                    _emplace_at(h, std::forward<K>(key));
                    return _at(h);
                }
                size_t i = h < n && this->_comp(_keys[h], key)
                    ? h + flat_lower_bound(_keys.data() + h, n - h, key, this->_comp)
                    : flat_upper_bound(_keys.data(), h, key, this->_comp);
                _emplace_at(i, std::forward<K>(key));
                return _at(i);
            } else {
                if ((h == 0 || this->_comp(_keys[h - 1], key)) && (h == n || this->_comp(key, _keys[h]))) {
                    _emplace_at(h, std::forward<K>(key));
                    return _at(h);
                }
                return _insert(std::forward<K>(key)).first;
            }
        }

        // A key at position i (vector::emplace): with moves that may throw,
        // a throw may leave a moved-from key anywhere, and the set is
        // cleared to stay sorted
        static constexpr bool NothrowMoves = std::is_nothrow_move_constructible_v<Key> && std::is_nothrow_move_assignable_v<Key>;

        template<class K>
        SGCL_INLINE_HOT void _emplace_at(size_t i, K&& key) {
            _guarded([&] { _keys.emplace(_keys.begin() + difference_type(i), std::forward<K>(key)); }, NothrowMoves);
        }

        template<class F>
        SGCL_INLINE_HOT void _guarded(F&& f, bool safe = false) noexcept(noexcept(f())) {
            if constexpr (noexcept(f())) {
                f();
            } else {
                try {
                    f();
                } catch (...) {
                    if (!safe) {
                        clear();
                    }
                    throw;
                }
            }
        }

    private:
        bool _sorted(size_t from = 0) const noexcept {
            for (auto i = std::max<size_t>(from, 1), n = size(); i < n; ++i) {
                if (Multi ? bool(this->_comp(_keys[i], _keys[i - 1])) : !this->_comp(_keys[i - 1], _keys[i])) {
                    return false;
                }
            }
            return true;
        }

        template<class It, class S>
        void _append(It first, S last) {
            auto from = size();
            if constexpr (std::forward_iterator<It>) {
                // geometric, as FlatMap's _append
                const size_t want = from + size_t(std::ranges::distance(first, last));
                if (want > _keys.capacity()) {
                    _keys.reserve(std::max(want, 2 * _keys.capacity()));
                }
            }
            try {
                for (; first != last; ++first) {
                    _keys.emplace_back(*first);
                }
            } catch (...) {
                _keys.erase(_keys.begin() + difference_type(from), _keys.end());
                throw;
            }
        }

        void _sort_merge(size_t from) {
            if (_sorted(from)) {
                return;
            }
            try {
                _merge(from);
            } catch (...) {
                clear();
                throw;
            }
        }

        // The new keys, sorted, merged into the old ones where they lie,
        // from the back (as FlatMap's _merge_back: no vector of n per
        // insert), then for a set the equal keys after the first dropped
        void _merge(size_t from) {
            auto n = size();
            auto m = n - from;
            auto merge_back = [&](auto&& new_key) {
                size_t i = from, j = m, k = n;
                while (j > 0) {
                    if (i > 0 && this->_comp(new_key(j - 1), _keys[i - 1])) {
                        --i;
                        --k;
                        _keys[k] = std::move(_keys[i]);
                    } else {
                        --j;
                        --k;
                        _keys[k] = new_key(j);
                    }
                }
            };
            if constexpr (std::is_trivially_copyable_v<Key> && !TypeInfo<Key>::MayContainTracked) {
                // plain keys: the new ones sorted in a std buffer (nothing the collector needs)
                std::vector<Key> added(_keys.begin() + difference_type(from), _keys.end());
                std::stable_sort(added.begin(), added.end(), this->_comp);
                merge_back([&](size_t j) -> const Key& { return added[j]; });
            } else {
                vector<size_t> order = flat_sorted_order(_keys.data() + from, m, this->_comp);
                container_type added;   // the new keys moved out in their order (m of them, not n)
                added.reserve(m);
                for (size_t j = 0; j < m; ++j) {
                    added.emplace_back(std::move(_keys[from + order[j]]));
                }
                merge_back([&](size_t j) -> Key&& { return std::move(added[j]); });
            }
            if constexpr (!Multi) {
                size_t w = 0;
                for (size_t r = 0; r < n; ++r) {
                    if (w && !this->_comp(_keys[w - 1], _keys[r])) {
                        continue;   // equal to the last one kept: the first of equal keys stays
                    }
                    if (w != r) {
                        _keys[w] = std::move(_keys[r]);
                    }
                    ++w;
                }
                _keys.erase(_keys.begin() + difference_type(w), _keys.end());
            }
            // a merge that dropped more than half (equal keys) gives the
            // room back: a set of one key made from a million equal ones
            // does not keep the million's buffer (a merge that dropped
            // less keeps the room it had, a reserve's too)
            if (!Multi && _keys.size() < n / 2 && _keys.size() < _keys.capacity() / 2) {
                _keys.shrink_to_fit();
            }
        }

        container_type _keys;
    };

    // erase_if of a flat map or set: every element the predicate accepts
    // (a map's given as a pair of references, the key and the value)
    // erased in one pass, the others moved down together. When the
    // predicate throws, the elements not yet asked about are kept after
    // the ones kept so far.
    template<class Map, class Pred>
    typename Map::size_type flat_map_erase_if(Map& c, Pred& pred) {
        auto containers = std::move(c).extract();
        auto& keys = containers.keys;
        auto& values = containers.values;
        size_t kept = 0, i = 0, n = keys.size();
        auto finish = [&] {
            keys.erase(keys.begin() + ptrdiff_t(kept), keys.end());
            values.erase(values.begin() + ptrdiff_t(kept), values.end());
            c.replace(std::move(keys), std::move(values));
        };
        bool asking = false;   // a throw of the predicate, not of a move
        try {
            for (; i < n; ++i) {
                asking = true;
                bool erase = bool(pred(typename Map::const_reference(keys[i], values[i])));
                asking = false;
                if (!erase) {
                    if (kept != i) {
                        keys[kept] = std::move(keys[i]);
                        values[kept] = std::move(values[i]);
                    }
                    ++kept;
                }
            }
        } catch (...) {
            if (!asking) {   // a move threw: an element may be moved from anywhere; the container stays empty
                throw;
            }
            try {
                for (; i < n; ++i, ++kept) {
                    if (kept != i) {
                        keys[kept] = std::move(keys[i]);
                        values[kept] = std::move(values[i]);
                    }
                }
                finish();
            } catch (...) {
                c.clear();
            }
            throw;
        }
        auto erased = n - kept;
        finish();
        return erased;
    }

    template<class Set, class Pred>
    typename Set::size_type flat_set_erase_if(Set& c, Pred& pred) {
        auto keys = std::move(c).extract();
        size_t kept = 0, i = 0, n = keys.size();
        auto finish = [&] {
            keys.erase(keys.begin() + ptrdiff_t(kept), keys.end());
            c.replace(std::move(keys));
        };
        bool asking = false;   // a throw of the predicate, not of a move
        try {
            for (; i < n; ++i) {
                asking = true;
                bool erase = bool(pred(std::as_const(keys[i])));
                asking = false;
                if (!erase) {
                    if (kept != i) {
                        keys[kept] = std::move(keys[i]);
                    }
                    ++kept;
                }
            }
        } catch (...) {
            if (!asking) {   // a move threw: an element may be moved from anywhere; the container stays empty
                throw;
            }
            try {
                for (; i < n; ++i, ++kept) {
                    if (kept != i) {
                        keys[kept] = std::move(keys[i]);
                    }
                }
                finish();
            } catch (...) {
                c.clear();
            }
            throw;
        }
        auto erased = n - kept;
        finish();
        return erased;
    }
}

// The common reference of a flat map's reference and its element's pair:
// a pair of const references, which both convert to (std::ranges asks for
// it of every input iterator)
template<class Key, class V, class T, template<class> class TQual, template<class> class UQual>
requires std::is_same_v<std::remove_const_t<V>, T>
struct std::basic_common_reference<sgcl::detail::FlatMapReference<Key, V>, std::pair<Key, T>, TQual, UQual> {
    using type = std::pair<const Key&, const T&>;
};

template<class Key, class V, class T, template<class> class TQual, template<class> class UQual>
requires std::is_same_v<std::remove_const_t<V>, T>
struct std::basic_common_reference<std::pair<Key, T>, sgcl::detail::FlatMapReference<Key, V>, TQual, UQual> {
    using type = std::pair<const Key&, const T&>;
};

// A pair to structured bindings and to the writers of tuples, as its base is
template<class Key, class V>
struct std::tuple_size<sgcl::detail::FlatMapReference<Key, V>> : std::integral_constant<size_t, 2> {};

template<class Key, class V>
struct std::tuple_element<0, sgcl::detail::FlatMapReference<Key, V>> {
    using type = const Key&;
};

template<class Key, class V>
struct std::tuple_element<1, sgcl::detail::FlatMapReference<Key, V>> {
    using type = V&;
};
