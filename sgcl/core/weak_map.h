//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/weak_iterator.h>
#include <sgcl/core/detail/weak_table.h>
#include <sgcl/core/family.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mixin/weak_container.h>
#include <sgcl/core/multimap.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>

#include <cassert>
#include <cstddef>
#include <utility>

namespace sgcl::inline v1 {
    namespace detail {
        // What an iterator of a weak map gives out: the object, held, and
        // its value (const through a const_iterator)
        template<class Key, class V>
        struct WeakMapReference {
            tracked_ptr<Key> key;
            V& value;

            template<class Entry>
            SGCL_INLINE_HOT static WeakMapReference of(const tracked_ptr<Key>& object, Entry& entry) noexcept {
                return {object, entry.second};
            }
        };
    }

    // A map from objects to values that does not keep its objects alive:
    // the key is the object itself (its identity, not its contents), held
    // by a weak pointer, and an entry whose object is gone is dead: never
    // found, passed over by the iteration, erased by the calls that follow
    // the cycle that swept its object. Metadata attached to objects from
    // outside, a cache keyed by the object, a registry that forgets.
    // Hashed and compared by the object's address, which the weak
    // pointer's cell holds while the object lives and keeps with the
    // expiry bit once the object is gone (detail/weak_table.h). The values
    // are the map's, destroyed with the entry; a value holding a strong
    // pointer to its own key keeps the key alive, and the entry with it.
    // Each object the map has an entry for is watched by an expiry queue
    // of the map's own; every call that changes the map, after its own
    // work, erases the entries of a bounded number of the keys the queue
    // published, and sweep() all of them; size() counts the entries not
    // yet erased. The
    // map lives where a tracked_ptr may: on a stack or in a managed
    // object. weak_multimap holds several values per object.
    template<class Key, class T>
    class weak_map
    : public detail::WeakTable<Key, map<weak_ptr<Key>, T, detail::WeakHash<Key>, detail::WeakEqual<Key>>>
    , public mixin::weak_container<weak_map<Key, T>> {
        using Base = detail::WeakTable<Key, map<weak_ptr<Key>, T, detail::WeakHash<Key>, detail::WeakEqual<Key>>>;
        using Table = typename Base::table_type;
        using Base::_table;

    public:
        using families = sgcl::families<family::weak_container<Key>>;
        using key_type = Key;
        using key_pointer = tracked_ptr<Key>;
        using mapped_type = T;
        using size_type = size_t;

        // What an iterator gives out: the object, held, and its value
        using reference = detail::WeakMapReference<Key, T>;
        using iterator = detail::WeakIterator<typename Table::iterator, Key, reference>;
        using const_reference = detail::WeakMapReference<Key, const T>;
        using const_iterator = detail::WeakIterator<typename Table::const_iterator, Key, const_reference>;

        weak_map() = default;

        SGCL_INLINE_HOT iterator begin() noexcept {
            return iterator(_table.begin(), _table.end());
        }

        SGCL_INLINE_HOT iterator end() noexcept {
            return iterator(_table.end(), _table.end());
        }

        SGCL_INLINE_HOT const_iterator begin() const noexcept {
            return const_iterator(_table.begin(), _table.end());
        }

        SGCL_INLINE_HOT const_iterator end() const noexcept {
            return const_iterator(_table.end(), _table.end());
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept {
            return begin();
        }

        SGCL_INLINE_HOT const_iterator cend() const noexcept {
            return end();
        }

        // The entry of the object, or end(); a null pointer has none
        SGCL_INLINE_HOT iterator find(const key_pointer& object) noexcept {
            return object ? iterator(_table.find(object), _table.end(), object) : end();
        }

        SGCL_INLINE_HOT const_iterator find(const key_pointer& object) const noexcept {
            return object ? const_iterator(_table.find(object), _table.end(), object) : end();
        }

        // The value of the object, made if the object has none; a null
        // pointer is not an object. One search: the entry is made in place
        // from the pointer when the search finds none
        SGCL_INLINE_HOT T& operator[](const key_pointer& object) noexcept(std::is_nothrow_default_constructible_v<T>) {
            assert(object && "a weak_map has no entry for a null pointer");
            auto node = _try_entry(object).first;
            this->_purge();
            return node->slot.value.second;
        }

        // A value for the object, unless it has one; whether one was added.
        // The value is built in place, and not at all when the object has
        // one
        template<class... A>
        SGCL_INLINE_HOT pair<iterator, bool> emplace(const key_pointer& object, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A&&...>) {
            assert(object && "a weak_map has no entry for a null pointer");
            auto [node, inserted] = _try_entry(object, std::forward<A>(a)...);
            this->_purge();
            return {iterator(_table._make_iterator(node), _table.end(), object), inserted};
        }

        SGCL_INLINE_HOT pair<iterator, bool> insert(const key_pointer& object, const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            return emplace(object, value);
        }

        SGCL_INLINE_HOT pair<iterator, bool> insert(const key_pointer& object, T&& value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            return emplace(object, std::move(value));
        }

        // The value for the object, replaced if it has one
        template<class V>
        SGCL_INLINE_HOT pair<iterator, bool> insert_or_assign(const key_pointer& object, V&& value) noexcept(std::is_nothrow_constructible_v<T, V&&> && std::is_nothrow_assignable_v<T&, V&&>) {
            assert(object && "a weak_map has no entry for a null pointer");
            auto [node, inserted] = _try_entry(object, std::forward<V>(value));
            if (!inserted) {
                node->slot.value.second = std::forward<V>(value);
            }
            this->_purge();
            return {iterator(_table._make_iterator(node), _table.end(), object), inserted};
        }

        // The next live entry up to the iterator's own bound. The object,
        // held by the iterator, lives: its key is kept (weak_table.h)
        SGCL_INLINE_HOT iterator erase(iterator pos) noexcept {
            weak_ptr<Key> key = this->_key_of(*pos.inner());
            iterator next(_table.erase(pos.inner()), pos.bound());
            this->_erased_alive(std::move(key));
            this->_purge();
            return next;
        }

        using Base::erase;

    private:
        // The object's entry, made with its value from the arguments when
        // it has none (and the object then watched); nothing purged
        template<class... A>
        SGCL_INLINE_HOT auto _try_entry(const key_pointer& object, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A&&...>)
            -> decltype(this->_table._try_emplace(object, std::forward<A>(a)...)) {
            auto result = _table._try_emplace(object, std::forward<A>(a)...);
            if (result.second) {
                this->_watch(object);
            }
            return result;
        }
    };

    template<class Key, class T>
    class weak_multimap
    : public detail::WeakTable<Key, multimap<weak_ptr<Key>, T, detail::WeakHash<Key>, detail::WeakEqual<Key>>, false>
    , public mixin::weak_container<weak_multimap<Key, T>> {
        using Base = detail::WeakTable<Key, multimap<weak_ptr<Key>, T, detail::WeakHash<Key>, detail::WeakEqual<Key>>, false>;
        using Table = typename Base::table_type;
        using Base::_table;

    public:
        using families = sgcl::families<family::weak_container<Key>>;
        using key_type = Key;
        using key_pointer = tracked_ptr<Key>;
        using mapped_type = T;
        using size_type = size_t;

        using reference = detail::WeakMapReference<Key, T>;
        using iterator = detail::WeakIterator<typename Table::iterator, Key, reference, true>;
        using const_reference = detail::WeakMapReference<Key, const T>;
        using const_iterator = detail::WeakIterator<typename Table::const_iterator, Key, const_reference, true>;

        weak_multimap() = default;

        SGCL_INLINE_HOT iterator begin() noexcept {
            return iterator(_table.begin(), _table.end());
        }

        SGCL_INLINE_HOT iterator end() noexcept {
            return iterator(_table.end(), _table.end());
        }

        SGCL_INLINE_HOT const_iterator begin() const noexcept {
            return const_iterator(_table.begin(), _table.end());
        }

        SGCL_INLINE_HOT const_iterator end() const noexcept {
            return const_iterator(_table.end(), _table.end());
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept {
            return begin();
        }

        SGCL_INLINE_HOT const_iterator cend() const noexcept {
            return end();
        }

        // The first entry of the object, or end()
        SGCL_INLINE_HOT iterator find(const key_pointer& object) noexcept {
            return object ? iterator(_table.find(object), _table.end(), object) : end();
        }

        SGCL_INLINE_HOT const_iterator find(const key_pointer& object) const noexcept {
            return object ? const_iterator(_table.find(object), _table.end(), object) : end();
        }

        // The entries of the object: a range of its own, [first, last); a
        // walk from first ends with the object's run, at last, whatever
        // became of the entry last stands on
        SGCL_INLINE_HOT pair<iterator, iterator> equal_range(const key_pointer& object) noexcept {
            if (!object) {
                return {end(), end()};
            }
            auto [first, last] = _table.equal_range(object);
            return {iterator(first, last, true, object), iterator(last, last)};
        }

        SGCL_INLINE_HOT pair<const_iterator, const_iterator> equal_range(const key_pointer& object) const noexcept {
            if (!object) {
                return {end(), end()};
            }
            auto [first, last] = _table.equal_range(object);
            return {const_iterator(first, last, true, object), const_iterator(last, last)};
        }

        // One more value for the object, built in place
        template<class... A>
        SGCL_INLINE_HOT iterator emplace(const key_pointer& object, A&&... a) {
            assert(object && "a weak_multimap has no entry for a null pointer");
            auto it = _table.emplace(std::piecewise_construct, forward_as_tuple(object), forward_as_tuple(std::forward<A>(a)...));
            // The object's first entry: the table links a new entry before
            // the first of its key, so an entry of the object follows it
            // when it has others
            auto after = it;
            ++after;
            if (after == _table.end() || !detail::WeakEqual<Key>()(this->_key_of(*after), object)) {
                this->_watch(object);
            }
            this->_purge();
            return iterator(it, _table.end(), object);
        }

        SGCL_INLINE_HOT iterator insert(const key_pointer& object, const T& value) {
            return emplace(object, value);
        }

        SGCL_INLINE_HOT iterator insert(const key_pointer& object, T&& value) {
            return emplace(object, std::move(value));
        }

        // The next live entry up to the iterator's own bound: an erase
        // through an equal_range stops where the range does, with the
        // object's run
        SGCL_INLINE_HOT iterator erase(iterator pos) noexcept {
            weak_ptr<Key> key = this->_key_of(*pos.inner());
            iterator next(_table.erase(pos.inner()), pos);
            this->_erased_alive(std::move(key));
            this->_purge();
            return next;
        }

        using Base::erase;
    };
}
