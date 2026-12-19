//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>

#include <algorithm>
#include <atomic>
#include <cstddef>

namespace sgcl::inline v1::concurrent::detail {
    using namespace sgcl::detail;
    // The hash and the equality of the concurrent weak containers' keys,
    // the weak pointers to the objects: by the object's identity, as
    // WeakHash and WeakEqual (weak_table.h); transparent to the strong
    // pointers and the raw pointers the lookups bring. The hash is of the
    // address bits alone (weak_cell.h: weak_hash), which the cell keeps
    // once the object is gone, so a key hashes to the hash it was placed
    // with whatever the collector has written into its cell since: the
    // block and the expiry bit are bits the hash leaves out (DESIGN 1380,
    // question 6; before, a key carried the hash it was placed with, made
    // when a dead key's hash was lost with its address). The table erases
    // a node by its place, the sweep's erasures included, without hashing
    // its key (split_list.h: _placed_hash); a lookup by a key, an expired
    // one included, hashes it from its cell. A key whose object is gone
    // carries the expiry bit (weak_cell.h: WeakExpired), so it
    // equals no strong pointer and no live key: a dead entry is never
    // found by an object and never blocks the entry of the object that
    // takes the slot next. Two keys compare as weak pointers do: one cell,
    // or equal words, so a key equals itself whatever the collector writes
    // between two reads of its cell; a table holds no null key. lock() is
    // what the iterator of the weak containers asks of a key
    // (weak_iterator.h), the weak pointer's own.
    template<class Key>
    struct ConcurrentWeakHash {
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
    struct ConcurrentWeakEqual {
        using is_transparent = void;

        SGCL_INLINE_HOT static const void* of(const weak_ptr<Key>& w) noexcept {
            return WeakIdentity::of(w);
        }

        SGCL_INLINE_HOT static const void* of(const tracked_ptr<Key>& p) noexcept {
            return p.get();
        }

        SGCL_INLINE_HOT static const void* of(const Key* p) noexcept {
            return p;
        }

        SGCL_INLINE_HOT bool operator()(const weak_ptr<Key>& a, const weak_ptr<Key>& b) const noexcept {
            return a == b;
        }

        template<class A, class B>
        SGCL_INLINE_HOT bool operator()(const A& a, const B& b) const noexcept {
            auto x = of(a);
            return x && x == of(b);
        }
    };

    // What the concurrent weak containers share: a lock-free hash table
    // keyed by weak pointers (the Table: a map or a set of them), or by
    // intern's entries, a weak pointer with the hash of the object's
    // contents (intern.h: InternEntry), the entries of dead objects
    // swept out every so many insertions, and the counters that decide
    // when. The sweep is a walk of the table that erases, by iterator,
    // every entry whose cell has expired: the collector sets the expiry
    // bit on a cell before the object's slot can be handed out again and
    // never takes it back, so an entry seen dead is dead for good and
    // nobody can find it alive meanwhile, and
    // erasing it races with nothing but another erase of the same node,
    // which the split list settles (one thread marks it). The inserting
    // thread whose insertion brings the count since the last sweep to
    // the threshold (as many as the table has entries, or half its
    // buckets when that is more, 16 at least, so that a pass costs less
    // than the insertions that paid for it) runs
    // the sweep; one sweep runs at a time, a thread finding one under
    // way goes on without waiting (sweep() returns 0 to it), so an
    // insertion never blocks on a sweep and stays lock-free.
    template<class Key, class Table>
    class ConcurrentWeakTable {
    public:
        using key_type = Key;
        using key_pointer = tracked_ptr<Key>;
        using weak_type = weak_ptr<Key>;
        using table_type = Table;
        using size_type = size_t;

        ConcurrentWeakTable() = default;
        ConcurrentWeakTable(const ConcurrentWeakTable&) = delete;
        ConcurrentWeakTable& operator=(const ConcurrentWeakTable&) = delete;

        // The entries, the dead ones not yet swept included: the sum of
        // the table's stripes, a snapshot under concurrent modification;
        // empty() is exact after a sweep() with the threads quiet
        SGCL_INLINE_HOT size_type size() const noexcept {
            return _table.size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _table.empty();
        }

        // Drops the entries whose objects are gone; returns how many, or
        // 0 at once when another thread's sweep is under way
        size_type sweep() noexcept {
            bool expected = false;
            if (!_sweeping.compare_exchange_strong(expected, true, std::memory_order_acquire, std::memory_order_relaxed)) {
                return 0;
            }
            _inserted.store(0, std::memory_order_relaxed);
            size_type count = 0;
            for (auto it = _table.begin(); it != _table.end();) {
                if (_weak_of(_key_of(*it)).expired()) {
                    it = _table.erase(it);
                    ++count;
                } else {
                    ++it;
                }
            }
            // the next pass walks the buckets' dummies as well as the
            // entries (iteration is linear in both, and this pass took out
            // the dummies of the buckets no longer in use that it passed),
            // and the buckets in use follow the entries down only as the
            // sweep's own erasures lower them — to at most four times the
            // entries, a halving in the usual case, to the floor in one
            // step after a bulk death, tripped when the entries fall below
            // a quarter (DESIGN 800, 864): a threshold of the entries alone
            // made every 16th insertion after a mass death walk them all
            // (DESIGN 798). Half the buckets: the count doubles once the
            // entries outnumber it, so while nothing died in bulk half of
            // them is fewer than the entries and the threshold stays the
            // entries' count; right after a lowering (the load in [1/4,
            // 1/2)) half the buckets is up to twice the entries and a pass
            // at most five times the entries, harmless. A table whose
            // buckets never fall (intern's) keeps the peak's term: its
            // sweeps come every half of the peak's buckets at least, each
            // linear in them
            _threshold.store(std::max({size_type(16), _table.size(), _table.bucket_count() / 2}), std::memory_order_relaxed);
            _inserted.store(0, std::memory_order_relaxed);
            _sweeping.store(false, std::memory_order_release);
            return count;
        }

        // Every entry there is at the time of the walk, dead or alive
        SGCL_INLINE_HOT void clear() noexcept {
            _table.clear();
            _inserted.store(0, std::memory_order_relaxed);
            _threshold.store(16, std::memory_order_relaxed);
        }

        // The entries of the object: none for a null pointer, or an object
        // that is gone; lock-free (split_list.h: find), writing nothing
        // of the table once the object's bucket has its dummy node but
        // the dead dummies a lookup takes out after passing eight of them
        // (contains is mixin::weak_container's, over count)
        SGCL_INLINE_HOT size_type count(const key_pointer& object) const noexcept {
            return object ? _table.count(object) : 0;
        }

        // The entry of the object, dropped: how many (0 or 1); lock-free
        SGCL_INLINE_HOT size_type erase(const key_pointer& object) noexcept {
            return object ? _table.erase(object) : 0;
        }

    protected:
        template<class V>
        SGCL_INLINE_HOT static auto& _key_of(V& value) noexcept {
            if constexpr(requires { value.first; }) {
                return value.first;
            } else {
                return value;
            }
        }

        // The weak pointer of a key: the key itself, or an intern entry's
        SGCL_INLINE_HOT static const weak_type& _weak_of(const weak_type& key) noexcept {
            return key;
        }

        template<class Entry> requires requires(const Entry& e) { e.weak; }
        SGCL_INLINE_HOT static const weak_type& _weak_of(const Entry& entry) noexcept {
            return entry.weak;
        }

        // The key of an object: a weak pointer to it, with a cell of its own
        SGCL_INLINE_HOT static weak_type _key(const key_pointer& object) noexcept {
            return weak_type(object);
        }

        // One more insertion: the sweep when the count reaches the
        // threshold, by this thread unless another is at it
        SGCL_INLINE_HOT void _inserted_one() noexcept {
            if (_inserted.fetch_add(1, std::memory_order_relaxed) + 1 >= _threshold.load(std::memory_order_relaxed)) {
                sweep();
            }
        }

        // The table with its insertion of a key that may be there opened
        // to this class: one search, the node built only when the key is
        // absent (split_list.h: _insert_absent), which the weak
        // containers and intern do with the object's key, or with the
        // object itself made only then; and the lookup that decides on
        // the element itself (_search_with), intern's: the entry locked
        // once, compared and handed out
        struct Opened : Table {
            using Table::Table;
            using Table::_insert_absent;
            using Table::_make_node;
            using Table::_search_with;
        };

        friend struct SplitListCheck;   // the table's structure, for the tests

        Opened _table;
        atomic<size_type> _inserted = {0};
        atomic<size_type> _threshold = {16};
        atomic<bool> _sweeping = {false};
    };
}
