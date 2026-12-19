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
#include <sgcl/core/mixin/weak_container.h>
#include <sgcl/core/set.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>

#include <cassert>
#include <cstddef>

namespace sgcl::inline v1 {
    // A set of objects that does not keep them alive: the weak_map of
    // nothing but keys (weak_map.h). Objects registered somewhere without
    // being owned there, a set that forgets. The iteration gives out the
    // live objects, held while the iterator stands on them.
    template<class Key>
    class weak_set
    : public detail::WeakTable<Key, set<weak_ptr<Key>, detail::WeakHash<Key>, detail::WeakEqual<Key>>>
    , public mixin::weak_container<weak_set<Key>> {
        using Base = detail::WeakTable<Key, set<weak_ptr<Key>, detail::WeakHash<Key>, detail::WeakEqual<Key>>>;
        using Table = typename Base::table_type;
        using Base::_table;

    public:
        using families = sgcl::families<family::weak_container<Key>>;
        using key_type = Key;
        using key_pointer = tracked_ptr<Key>;
        using size_type = size_t;

        // What an iterator gives out: the object, held
        using reference = key_pointer;
        using iterator = detail::WeakIterator<typename Table::iterator, Key, reference>;
        using const_iterator = detail::WeakIterator<typename Table::const_iterator, Key, reference>;

        weak_set() = default;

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

        SGCL_INLINE_HOT iterator find(const key_pointer& object) noexcept {
            return object ? iterator(_table.find(object), _table.end(), object) : end();
        }

        SGCL_INLINE_HOT const_iterator find(const key_pointer& object) const noexcept {
            return object ? const_iterator(_table.find(object), _table.end(), object) : end();
        }

        // The object added, unless it is in the set; whether it was added.
        // One search: the entry is made from the pointer when it finds none
        SGCL_INLINE_HOT pair<iterator, bool> insert(const key_pointer& object) noexcept {
            assert(object && "a weak_set has no entry for a null pointer");
            auto [node, inserted] = _table._try_emplace(object);
            if (inserted) {
                this->_watch(object);
            }
            this->_purge();
            return {iterator(_table._make_iterator(node), _table.end(), object), inserted};
        }

        // The next live entry up to the iterator's own bound
        SGCL_INLINE_HOT iterator erase(iterator pos) noexcept {
            weak_ptr<Key> key = this->_key_of(*pos.inner());
            iterator next(_table.erase(pos.inner()), pos.bound());
            this->_erased_alive(std::move(key));
            this->_purge();
            return next;
        }

        using Base::erase;
    };
}
