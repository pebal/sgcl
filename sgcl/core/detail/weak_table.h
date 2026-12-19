//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/expiry_queue.h>
#include <sgcl/core/set.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>

#include <concepts>
#include <cstddef>
#include <utility>

namespace sgcl::inline v1::detail {
    // The hash and the equality of the weak containers' keys, transparent
    // to the strong pointers and the raw pointers the lookups bring: a
    // key whose object is gone carries the expiry bit, so it equals no
    // strong pointer and no live key: a dead entry is never found by an
    // object and never blocks the entry of the object that takes its
    // address next. The hash is of the address bits alone (weak_cell.h:
    // weak_hash) and does not change when the object dies; the table of
    // sgcl's map and set keeps the hash it placed each node with all the
    // same (detail/hash_table.h), and it requires the hash noexcept.
    template<class Key>
    struct WeakHash {
        using is_transparent = void;
        SGCL_INLINE_HOT size_t operator()(const weak_ptr<Key>& w) const noexcept {
            return weak_hash(WeakIdentity::of(w));
        }
        SGCL_INLINE_HOT size_t operator()(const tracked_ptr<Key>& p) const noexcept {
            return weak_hash(p.get());
        }
        SGCL_INLINE_HOT size_t operator()(const Key* p) const noexcept {
            return weak_hash(p);
        }
    };

    template<class Key>
    struct WeakEqual {
        using is_transparent = void;
        SGCL_INLINE_HOT static const void* of(const weak_ptr<Key>& w) noexcept { return WeakIdentity::of(w); }
        SGCL_INLINE_HOT static const void* of(const tracked_ptr<Key>& p) noexcept { return p.get(); }
        SGCL_INLINE_HOT static const void* of(const Key* p) noexcept { return p; }
        // Two keys: the weak pointers' own equality, which holds for one
        // cell whatever the collector writes between two reads of it
        SGCL_INLINE_HOT bool operator()(const weak_ptr<Key>& a, const weak_ptr<Key>& b) const noexcept {
            return a == b && !(a == nullptr);
        }
        template<class A, class B>
        SGCL_INLINE_HOT bool operator()(const A& a, const B& b) const noexcept {
            auto x = of(a);
            return x && x == of(b);   // null equals nothing here: the tables hold no null key
        }
    };

    // What the weak containers share: a hash table keyed by weak pointers
    // (the Table: map, multimap or set of them), the entries of dead
    // objects erased by an expiry queue of the table's own (DESIGN 1410,
    // 1411), and an iterator that passes the dead ones over.
    //
    // Every object the table has an entry for is watched by the queue, once
    // (expiry_queue.h: a node of 16 bytes the collector reads once a cycle):
    // an insertion that makes the object's first entry watches it. The
    // cycle that sweeps the object publishes the node, after every weak
    // cell of the object is expired, and the published key equals the
    // expired keys of the object's entries alone. Every call that changes
    // the table, after its own work, takes at most PurgeBound published
    // keys and erases their entries; the rest wait in the queue for the
    // next calls. sweep() takes them all. After its own work: a value the
    // call copies or moves is read before anything is erased (it may be the
    // value of an entry whose key waits), and a value whose constructor
    // throws leaves the table as it was.
    //
    // An observation cannot be withdrawn (DESIGN 1410 point 3): an entry
    // the program erases while its object lives leaves the node watching
    // until the object dies. So that an object inserted again is not
    // watched a second time, and a loop that inserts and erases live
    // objects makes no node beyond the first of each, the keys of such
    // objects stay in `_erased`, the entry's own weak pointer (its cell
    // shared, nothing made) in a set of the same table form: an insertion
    // of an object found there takes it out and watches nothing; the key
    // published when the object dies erases it there when the table has no
    // entry of it. So the watching nodes are at most one an object that
    // is in the table or was erased from it alive and has not died, and
    // `_erased` holds the second of the two kinds alone (DESIGN 1411).
    //
    // A published key erases the entries equal to it: the object's own,
    // or those of another dead object of the same address, which is
    // published too (each key then erases one of the equal entries, or
    // none: in a table of unique keys one entry a key). A key handed out
    // for an entry the program erased already, or twice for one object
    // inserted, erased and inserted again around one death, erases
    // nothing; it never equals a live key.
    // Unique: whether the table holds one entry a key (a map or a set), or
    // several (a multimap)
    template<class Key, class Table, bool Unique = true>
    class WeakTable {
    public:
        using key_type = Key;
        using key_pointer = tracked_ptr<Key>;
        using weak_type = weak_ptr<Key>;
        using table_type = Table;
        using size_type = size_t;

        // An empty table: the queue's container, a managed object of 40
        // bytes, is made here (expiry_queue.h)
        WeakTable() = default;
        // A move takes the entries, the queue and the erased keys; the
        // source is left empty, its queue a new one
        WeakTable(WeakTable&& other) noexcept
        : _table(std::move(other._table))
        , _expired(std::move(other._expired))
        , _erased(std::move(other._erased))
        , _last_erased(other._last_erased) {
            other._last_erased = nullptr;
        }

        WeakTable& operator=(WeakTable&& other) noexcept {
            if (this != &other) {
                _table = std::move(other._table);
                _expired = std::move(other._expired);
                _erased = std::move(other._erased);
                _last_erased = other._last_erased;
                other._last_erased = nullptr;
            }
            return *this;
        }
        WeakTable(const WeakTable&) = delete;
        WeakTable& operator=(const WeakTable&) = delete;

        // The entries, the dead ones not yet erased included; empty() is
        // exact after a sweep() once the cycle that swept the objects has
        // ended
        SGCL_INLINE_HOT size_type size() const noexcept {
            return _table.size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _table.empty();
        }

        // Erases the entries of every key the queue holds, published by the
        // cycles that ended before the call; returns how many entries
        // When the keys pass a quarter of the table, the rest of the dead
        // entries go by one walk of the table in order, which erases every
        // entry whose key is expired. The keys waiting then are taken before
        // the walk without a lookup in the table: each was published after
        // every cell of its object expired, so the walk erases its entries;
        // a kept key equal to one is dropped. The keys published during the
        // walk (a cycle that ended meanwhile) look their entries up after it
        SGCL_NOINLINE size_type sweep() noexcept {
            size_type count = 0;
            const size_type walk_at = _table.size() / 4 + 16;
            for (size_type taken = 0;; ++taken) {
                weak_type key = _expired.pop();
                if (key == nullptr) {
                    return count;
                }
                count += _erase_published(key);
                if (taken == walk_at) {
                    break;
                }
            }
            _expired.drain([this](const weak_type& key) noexcept {
                _drop_kept(key);
            });
            for (auto it = _table.begin(); it != _table.end();) {
                if (_key_of(*it).expired()) {
                    it = _table.erase(it);
                    ++count;
                } else {
                    ++it;
                }
            }
            _expired.drain([this, &count](const weak_type& key) noexcept {
                count += _erase_published(key);
            });
            return count;
        }

        // Every entry erased; the queue's observations dropped with a new
        // queue (the old container and its nodes go with the next cycle
        // that finds the container unreachable), unless nothing was in the
        // table or erased from it alive: then the queue watches nothing
        // and stays
        SGCL_INLINE_HOT void clear() noexcept {
            if (_table.empty() && _erased.empty() && _last_erased == nullptr) {
                return;
            }
            _table.clear();
            _erased.clear();
            _last_erased = nullptr;
            _expired.clear();
        }

        // The entries of the object: none for a null pointer, or an object
        // that is gone (contains is mixin::weak_container's, over count)
        SGCL_INLINE_HOT size_type count(const key_pointer& object) const noexcept {
            return object ? _table.count(object) : 0;
        }

        // The entries of the object erased; its key kept in _erased, the
        // object being alive (the caller holds it)
        SGCL_INLINE_HOT size_type erase(const key_pointer& object) noexcept {
            if (!object) {
                return 0;
            }
            size_type n = 0;
            if constexpr(unique) {
                auto it = _table.find(object);
                if (it != _table.end()) {
                    weak_type key = _key_of(*it);
                    _table.erase(it);
                    _keep_erased(std::move(key));
                    n = 1;
                }
            } else {
                auto [first, last] = _table.equal_range(object);
                if (first != last) {
                    weak_type key = _key_of(*first);
                    const auto before = _table.size();
                    _table.erase(first, last);
                    _keep_erased(std::move(key));
                    n = before - _table.size();
                }
            }
            _purge();
            return n;
        }

        // The entries of a key by the weak pointer itself (DESIGN 1380):
        // a live one, or an expired one an expiry_queue published. The key
        // hashes to the bucket its entry was put in and equals the entry's
        // own key (one cell, or an expired word of the same address). In a
        // table of unique keys one entry, the key's own or that of another
        // expired key of the same address (both of objects that are gone);
        // none for a null weak pointer. Expected constant. A key not
        // expired is kept in _erased (its object may live on); in a
        // multimap only when no kept key equals it, since two erases by a
        // weak key of an object a cycle is settling may each take a part of
        // its run, and the object's one published key drops one. A template
        // taking exactly a weak_type, so that a strong pointer of another
        // type (a derived class, a unique_ptr), which converts to both
        // key_pointer and weak_type, still takes the form above
        template<class W>
            requires std::same_as<W, weak_type>
        SGCL_INLINE_HOT size_type erase(const W& key) noexcept {
            if (key == nullptr) {
                return 0;
            }
            auto n = _table.erase(key);
            if (n != 0 && !key.expired() && (unique || !_is_kept(key))) {
                _keep_erased(weak_type(key));
            }
            _purge();
            return n;
        }

    protected:
        static constexpr bool unique = Unique;

        // The published keys a call takes at most: a bound on the work of
        // one call whatever one cycle swept, and more than the one entry an
        // insertion adds, so that a table that is changed keeps up with
        // what dies (DESIGN 1411: the measurement)
        static constexpr size_type PurgeBound = 8;

        template<class V>
        SGCL_INLINE_HOT static auto& _key_of(V& value) noexcept {
            if constexpr(requires { value.first; }) {
                return value.first;
            } else {
                return value;
            }
        }

        // After a call has changed the table: at most PurgeBound published
        // keys taken and their entries erased; one read of the queue when
        // none waits
        SGCL_INLINE_HOT void _purge() noexcept {
            if (!_expired.empty()) [[unlikely]] {
                _purge_some();
            }
        }

        // The keys of one call a batch: each key's bucket read and its
        // first node asked for before the first erase, so that their misses
        // overlap
        SGCL_NOINLINE void _purge_some() noexcept {
            weak_type keys[PurgeBound];
            size_type taken = 0;
            for (; taken < PurgeBound; ++taken) {
                keys[taken] = _expired.pop();
                if (keys[taken] == nullptr) {
                    break;
                }
                const auto n = _table.bucket(keys[taken]);
                auto first = _table.begin(n);
                if (first != _table.end(n)) {
                    __builtin_prefetch(&*first);
                }
            }
            for (size_type i = 0; i < taken; ++i) {
                _erase_published(keys[i]);
            }
        }

        // The entries a published key equals, and the key of an object
        // erased alive that has died since: in a table of unique keys only
        // when the table has no entry of it; in a multimap whatever it
        // erased, since a program's erase by a weak key of an object a cycle
        // is settling may take the part of its run whose cells are not yet
        // expired and keep the key, the rest left for the published key
        SGCL_INLINE_HOT size_type _erase_published(const weak_type& key) noexcept {
            auto n = _table.erase(key);
            if (n == 0 || !unique) {
                _drop_kept(key);
            }
            return n;
        }

        // The kept key equal to a published key dropped: an expired key
        // equals no live one, so what it drops is the key of a dead object
        SGCL_INLINE_HOT void _drop_kept(const weak_type& key) noexcept {
            if (_last_erased == key) {
                _last_erased = nullptr;
            } else if (!_erased.empty()) {
                _erased.erase(key);
            }
        }

        // A kept key equal to the key: the word, then the set
        SGCL_INLINE_HOT bool _is_kept(const weak_type& key) const noexcept {
            return _last_erased == key || (!_erased.empty() && _erased.contains(key));
        }

        // The object of an entry just made, when it is the object's first:
        // watched, unless its key waits in _erased, whose node watches it
        // still
        SGCL_INLINE_HOT void _watch(const key_pointer& object) noexcept {
            if (_last_erased != nullptr && WeakEqual<Key>()(_last_erased, object)) {
                _last_erased = nullptr;
                return;
            }
            if (!_erased.empty() && _erased.erase(object) != 0) [[unlikely]] {
                return;
            }
            _expired.watch(object);
        }

        // An entry the program erased through an iterator, the object
        // held: its key kept in _erased when it was the object's last
        SGCL_INLINE_HOT void _erased_alive(weak_type&& key) noexcept {
            if constexpr(!unique) {
                if (_table.contains(key)) {
                    return;
                }
            }
            _keep_erased(std::move(key));
        }

        // The key of an object erased alive: the last one in a word of its
        // own, which an insertion of the object again reads first, the one
        // before it moved into _erased
        SGCL_INLINE_HOT void _keep_erased(weak_type&& key) noexcept {
            if (_last_erased != nullptr) {
                _erased.insert(std::move(_last_erased));
            }
            _last_erased = std::move(key);
        }

        // The table with its keyed emplace in reach: the object looked up
        // by its pointer (the hash and the equality are transparent to it)
        // and the entry made from it only when there is none, one search
        // where a find and an emplace were two
        struct Opened : Table {
            using Table::Table;
            using Table::_try_emplace;
            using Table::_make_iterator;
        };

        Opened _table;
        expiry_queue<Key> _expired;
        set<weak_type, WeakHash<Key>, WeakEqual<Key>> _erased;
        weak_type _last_erased;
    };
}
