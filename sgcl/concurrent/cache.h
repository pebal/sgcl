//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/backoff.h>
#include <sgcl/core/detail/nothrow_function.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>   // IWYU pragma: keep (needed by the build with assertions)
#include <sgcl/core/detail/transparent.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/detail/park_lock.h>
#include <sgcl/concurrent/detail/thread_state.h>
#include <sgcl/concurrent/map.h>

#include <algorithm>
#include <atomic>
#include <cassert>   // IWYU pragma: keep (needed by the build with assertions)
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::concurrent {
    namespace detail { using namespace sgcl::detail; }
    // A key-value cache shared by any number of threads, bounded by a
    // capacity (a number of entries) and, if asked, by a time to live,
    // evicting the entries least recently used: what Guava's Cache and
    // Caffeine are in Java (the standard libraries of Go and Java have
    // none, everybody writes one), and the concurrent counterpart of the
    // LRU cache that ordered_map gives in two lines to one thread. Built
    // over map, so that a lookup is the map's
    // lock-free search, and no lock and no shared write is on the path
    // of a hit: an exact LRU list is a global write on every access, the
    // one thing a cache read by many threads cannot afford (Caffeine's
    // lesson), so the order is approximated. Every entry keeps a stamp
    // of its last access, the value of a clock the cache's insertions
    // tick (a counter ticked by put, read by get: a hit stores the
    // current tick in its entry with one relaxed store, and only when it
    // differs from the one there, so a hot entry's line stays shared),
    // and when an insertion takes the size past the capacity the thread
    // that inserted evicts by sampling, as Redis's approximated LRU does:
    // a walk of `sample` entries on from a rotating position, the oldest
    // stamp among them erased, until the size is at the capacity. The
    // ticks are exactly as fine as the evictions need: two entries used
    // between the same two insertions are equally recent, an entry put
    // is as recent as the uses just before it and older than any use
    // after, and an entry untouched over the last n insertions is n
    // ticks old. With a sample of eight, an entry evicted is older than
    // seven others at least; what survives is what was used since most
    // of the cache was inserted, which is what LRU is for, and the
    // ordered_map is the one to reach for when the order has to be exact.
    //
    // A get that finds its entry fresh, or none, is lock-free: the map's
    // find, and the entry's box read by the atomic's load, read again
    // while a put replaces it. One that finds the entry stale erases it:
    // lock-free without a weight function; with one, the erasure takes
    // the entry's lock (Entry::locked, a short spin then a park), which
    // a put replacing that entry's value holds. A get writes the entry's
    // stamp when the tick moved and a count of its thread's stripe.
    // Without a weight function a put is lock-free (the map's
    // try_emplace, a store into the entry on a key already there) plus
    // the eviction it owes, which is the walk and the erasures; with
    // one, a replacement and each eviction's erasure take the entry's
    // lock, and a put that finds no room in the weights' total (past
    // 2^63) evicts or pauses until the puts that counted before it link
    // their entries (_make_room). The value lives in the
    // map's node, copied in by put and never modified there; a put on a
    // key already there puts the new value in a box of its own that the
    // entry points to (no moment of absence, and a get in flight reads
    // the old value whole), one load more on the gets of that entry. A
    // value is copied out (the entry may be evicted by another thread the
    // moment after), so the natural payload is a tracked_ptr, or a
    // string, one word each. An entry with a time to live is made absent
    // by the get that finds it stale, which erases it. get_or_compute
    // computes the value when the key is absent and inserts it; two
    // threads computing the same key at once both compute, one insertion
    // wins, and both return the value that won. hits() and misses() are
    // the counts of the gets, striped over cache lines as the map's count
    // is, and the stripes hold the cursors of the evictions, so that
    // threads evicting at once walk different stretches of the list. The
    // cache holds its map and a tracked_ptr to its counters, so it lives
    // where a tracked_ptr may: on a stack or, for a cache the threads share, inside
    // a managed object under a root_ptr.
    //
    // With a weight function (options::weight) the capacity is a weight, not
    // a number of entries (Caffeine's maximumWeight, Ristretto's cost): bytes
    // of a response or of an image, whatever the entries hold. Each entry
    // keeps its weight beside its value and the cache the total on a line of
    // its own; an insertion adds, an erasure takes off, a replacement adds
    // the difference, the value and its weight changed together under a
    // flag of the entry (a weighted cache's replacements and erasure only; a
    // replacement that finds the entry claimed by an eraser puts again); the
    // evictions run while the total is past the capacity. An entry heavier
    // than the whole capacity is not inserted at all (put, get_or_compute,
    // get_or_load): the entry under its key, if there was one, is erased,
    // and no other entry is touched; get_or_compute and get_or_load still
    // return the value to their caller. Inserted first, it would be the
    // newest entry and the last the evictions reach, after every other.
    // Without one the cache counts entries as it always did and touches no
    // weight.
    //
    // The capacity in effect is at most INT64_MAX (2^63 - 1): a larger one
    // asked, SIZE_MAX among them, is taken as that bound, never refused, and
    // capacity() answers the bound. A weighted cache's map starts at 16
    // buckets and grows with what is put, so for it SIZE_MAX means a cache
    // bounded by nothing a program can reach. An unweighted cache's map gets
    // its buckets for the capacity when it is built (a power of two at
    // least the capacity, 8 bytes a slot), so its capacity is bounded by
    // memory: one no memory holds ends the program as every refused managed
    // allocation does, before the bound of INT64_MAX could matter.
    //
    // get_or_load (sgcl/async.h) is the load of a task: one load per key at a
    // time, the other callers of the key waiting for it with co_await, the
    // value put before the waiters get it; and with options::refresh_after,
    // an entry older than that is handed out at once and loaded again in the
    // background (stale-while-revalidate, Caffeine's refreshAfterWrite). The
    // async module lies over this one, so the load is a hook declared here
    // and defined in sgcl/async/cache_load.h, which sgcl/async.h brings.
    namespace detail {
        template<class Cache>
        struct CacheLoad;   // sgcl/async/cache_load.h

        template<class Cache>
        struct CachePeek;   // below the cache
    }

    template<class Key, class T, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>>
    class cache {
        static_assert(std::is_copy_constructible_v<T>, "cache copies the value in on put and out on get");
        static_assert(detail::nothrow_function_object<Hash, const Key&>, "sgcl::concurrent::cache: Hash must be noexcept");
        static_assert(detail::nothrow_function_object<KeyEqual, const Key&, const Key&>, "sgcl::concurrent::cache: KeyEqual must be noexcept");

        static constexpr bool NothrowCopyOut = std::is_nothrow_copy_constructible_v<T>;
        // The capacity in effect at most (the class comment; Counters::weight)
        static constexpr size_t MaxCapacity = size_t(std::numeric_limits<int64_t>::max());
        static constexpr bool NothrowCopyIn = std::is_nothrow_copy_constructible_v<Key> && std::is_nothrow_copy_constructible_v<T>;

    public:
        using key_type = Key;
        using mapped_type = T;
        using hasher = Hash;
        using key_equal = KeyEqual;
        using size_type = size_t;
        using clock = sgcl::clock;   // the library's: the steady clock, or the manual clock while one is installed (a test moves the time to live on without sleeping)
        using duration = clock::duration;
        using time_point = clock::time_point;

        static constexpr unsigned DefaultSample = 8;

        // The settings beyond the capacity, for the second constructor
        struct options {
            duration ttl = duration::zero();                  // as the first constructor's
            duration refresh_after = duration::zero();        // older: get_or_load hands it out and loads it again
            unsigned sample = DefaultSample;                  // as the first constructor's
            function<size_t(const Key&, const T&)> weight;    // empty: every entry weighs one, the capacity a count
        };

    private:
        // A value put over one already there, and the moment it was put:
        // a managed object of its own, never modified, that the entry
        // points to from then on
        struct Box {
            template<class... A>
            SGCL_INLINE_HOT explicit Box(time_point m, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>)
            : value(std::forward<A>(a)...)
            , made(m) {
            }

            T value;
            time_point made;
        };

        // The entry in the map's node: the first value and the moment it
        // was put, never modified; the box of a later put, null until
        // then; the tick of the last access, which get writes and the
        // eviction reads; and the flag of its erasure: the cache erases
        // an entry by its node, and the one thread that sets the flag is
        // the one that erases the node and counts it off. A put that
        // finds the entry stores its box and then looks at the flag, an
        // eraser sets the flag and then looks at the box (a store then a
        // load on each side, seq_cst: one of the two sees the other), so
        // a put is never lost under an erasure: the put that sees the flag
        // puts again, the eraser that sees a fresh box gives the flag back
        struct Entry {
            template<class... A>
            SGCL_INLINE_HOT explicit Entry(uint64_t s, time_point m, size_t w, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>)
            : value(std::forward<A>(a)...)
            , made(m)
            , stamp(s)
            , weight(w) {
            }

            T value;
            time_point made;
            atomic<tracked_ptr<Box>> replaced;
            atomic<uint64_t> stamp;
            atomic<bool> dead = {false};
            size_t weight;                      // the current value's, with a weight function; under `locked`
            sgcl::detail::ParkLock locked;      // a weighted cache's replacements and erasure: the value and its weight changed together (a bounded spin, then a park: DESIGN 1123)

            // Nothing that may throw runs between lock() and unlock(): no
            // element's copy or move, no weight function, no allocation (a
            // lock left held blocks the key's next replacement or erasure
            // forever); what needs one runs before the lock or after it
            SGCL_INLINE_HOT void lock() noexcept {
                locked.lock();
            }

            SGCL_INLINE_HOT void unlock() noexcept {
                locked.unlock();
            }
        };

        using Map = map<Key, Entry, Hash, KeyEqual>;
        using iterator = typename Map::iterator;

        // Where a stripe's last eviction ended, for its next to go on
        // from: an iterator, which holds its node, in a managed object
        // swapped whole under a compare-exchange. The node held is the
        // first of the next sample, so the next pass lets go of it; an
        // entry erased under it by a get or an erase lives on until then.
        struct Cursor {
            SGCL_INLINE_HOT explicit Cursor(iterator it) noexcept
            : pos(it) {
            }

            iterator pos;
        };

        // The clock, the count and the stripes, on cache lines of their
        // own (the map's Counters has the same shape): the tick every put
        // advances and every get reads, with the count of the entries
        // next to it (the cache's own, exact: one word a put reads rather
        // than the sum of the map's stripes, which threads inserting at
        // once keep dirty), then a cell per thread with its hits, its
        // misses and its cursor, so that the threads do not fight over
        // one word, and threads evicting at once walk different stretches
        // of the list rather than the same one for the same victim
        static constexpr unsigned Stripes = 16;

        struct Counters {
            struct Cell {
                atomic<uint64_t> hits = {0};
                atomic<uint64_t> misses = {0};
                atomic<tracked_ptr<Cursor>> cursor;
                unsigned char _pad[config::cache_line_size - 2 * sizeof(atomic<uint64_t>) - sizeof(atomic<tracked_ptr<Cursor>>)] = {};
            };

            atomic<uint64_t> tick = {0};
            unsigned char _pad0[config::cache_line_size - sizeof(atomic<uint64_t>)] = {};
            atomic<long> size = {0};
            unsigned char _pad1[config::cache_line_size - sizeof(atomic<long>)] = {};
            // The entries' weights, with a weight function: unsigned, and
            // it never passes its range nor goes below zero, whatever the
            // puts, replacements, erasures, computed values and threads:
            // - every weight counted is at most the capacity, at most
            //   2^63 - 1 (_too_heavy refuses a heavier one before it is
            //   counted, MaxCapacity bounds the capacity);
            // - a weight is counted before its entry is linked (_count) and
            //   taken off once: by the eraser that claimed the linked entry,
            //   by a replacement for the weight it replaced, or by the call
            //   that counted it and linked nothing (_uncount): what is taken
            //   off was counted, the total never below what the map holds;
            // - every addition is a compare-exchange that never passes
            //   2^64 - 1: a thread that finds no room (a total past 2^64 - 1
            //   - w >= 2^63, above any capacity, so evictions are owed)
            //   evicts, or waits for the threads that counted before it to
            //   link and evict, and tries again. One thread alone never
            //   waits: the total before its count is at most the capacity,
            //   after it at most 2 (2^63 - 1) < 2^64
            atomic<uint64_t> weight = {0};
            atomic<long> refreshing = {0};  // the background loads of get_or_load in flight (a debug build's check at the end)
            unsigned char _pad2[config::cache_line_size - sizeof(atomic<uint64_t>) - sizeof(atomic<long>)] = {};
            Cell cell[Stripes];
        };

    public:
        // A cache of `capacity` entries, with no time to live (ttl zero)
        // or one; `sample` entries are looked at per eviction. The map
        // gets its buckets for the capacity up front.
        SGCL_INLINE_HOT explicit cache(size_type capacity, duration ttl = duration::zero(), unsigned sample = DefaultSample, const Hash& hash = Hash(), const KeyEqual& equal = KeyEqual()) noexcept(std::is_nothrow_copy_constructible_v<Hash> && std::is_nothrow_copy_constructible_v<KeyEqual>)
        : _map(std::max<size_type>(capacity, 16), hash, equal)
        , _flights(16, hash, equal)
        , _counters(make_tracked<Counters>())
        , _capacity(std::min<size_type>(capacity, MaxCapacity))   // unweighted: a map for more is refused first (the class comment)
        , _ttl(ttl)
        , _refresh(duration::zero())
        , _sample(sample ? sample : 1) {
        }

        // A cache of `capacity` with the options: a time to live, a refresh
        // of get_or_load, the sample, and a weight function, with which the
        // capacity is the most the entries weigh together (the map gets its
        // buckets for 16 entries then, and grows)
        cache(size_type capacity, options o, const Hash& hash = Hash(), const KeyEqual& equal = KeyEqual())
        : _map(o.weight ? size_type(16) : std::max<size_type>(capacity, 16), hash, equal)
        , _flights(16, hash, equal)
        , _counters(make_tracked<Counters>())
        , _capacity(std::min<size_type>(capacity, MaxCapacity))   // weighted: the bound of the total's range (Counters::weight)
        , _ttl(o.ttl)
        , _refresh(o.refresh_after)
        , _sample(o.sample ? o.sample : 1)
        , _weigh(std::move(o.weight))
        , _weighted((bool)_weigh) {
        }

#ifndef NDEBUG
        // The counters are this cache's own, never shared: in a sweep they
        // die with it and are read through get(), which a destructor may do
        // with a child of the same sweep (DESIGN 637, 4); operator-> on a
        // dying target is a Debug assertion (DESIGN 636). A cache the sweep
        // destroys may have refreshes open: the frames of abandoned ones die
        // in the same sweep, and their end leaves a dying cache alone
        // (cache_load.h: FlightEnd, DESIGN 676), so the count is checked
        // only for a cache destroyed by its owner
        ~cache() {
            assert((detail::dies_in_sweep(this) || _counters.get()->refreshing.load(std::memory_order_acquire) == 0) && "a cache destroyed while a refresh of get_or_load runs: the cache outlives its loads");
        }
#endif

        cache(const cache&) = delete;
        cache& operator=(const cache&) = delete;

        // A copy of the value under the key, or nothing: absent, or older
        // than the time to live (erased then). On a fresh entry or none
        // lock-free, as the map's find is: the map's search, a load of the
        // entry's box (the atomic's load, read again while a put replaces
        // the box), a relaxed store of the tick into the entry when it
        // changed, a hit or a miss counted in the thread's stripe; a stale
        // entry's erasure is lock-free without a weight function and
        // takes the entry's lock with one (_erase_claimed). With a key of another type the
        // hash and the equality take (is_transparent: a string_view for a
        // string), no key is built for the search.
        SGCL_INLINE_HOT optional<T> get(const Key& key) noexcept(NothrowCopyOut) {
            return _get(key);
        }

        template<class K> requires detail::TransparentLookup<Hash, KeyEqual>
        SGCL_INLINE_HOT optional<T> get(const K& key) noexcept(NothrowCopyOut) {
            return _get(key);
        }

        // Inserts a copy of the value under the key, or replaces the one
        // there; then, if the size is past the capacity, evicts down to it.
        // With a weight function, a value heavier than the whole capacity is
        // not inserted: the entry under the key is erased, if there is one,
        // and nothing else changes
        SGCL_INLINE_HOT void put(const Key& key, const T& value) noexcept(NothrowCopyIn) {
            _put(key, value);
        }

        SGCL_INLINE_HOT void put(const Key& key, T&& value) noexcept(NothrowCopyIn && std::is_nothrow_move_constructible_v<T>) {
            _put(key, std::move(value));
        }

        // The value under the key, computed by f() and put when it is
        // absent or stale. Two threads that find the key absent at once
        // both compute; one insertion wins and both return its value, so
        // f is a function of the key alone, called once or more. A value
        // heavier than the whole capacity (a weight function) is returned
        // and not put, the entry under the key erased, as put does it.
        template<class F>
        T get_or_compute(const Key& key, F&& f) {
            if (optional<T> v = _get(key)) {
                return *std::move(v);
            }
            T value = std::forward<F>(f)();
            size_t w = _weight_of(key, value);
            if (_too_heavy(w)) {
                (void)_erase(key);   // held by no entry: the key absent after the call (_put)
                return value;
            }
            time_point made = _now();
            uint64_t tick = _tick();
            tracked_ptr<Box> mine;
            bool counted = _weighted;   // w in the total and in no entry yet: taken off on every way out but a link
            if (counted) {
                _count(w);
            }
            try {
                for (;;) {
                    auto [it, inserted] = mine ? _map.try_emplace(key, tick, made, w, std::as_const(mine->value)) : _map.try_emplace(key, tick, made, w, std::as_const(value));
                    if (inserted) {
                        counted = false;   // the entry's now
                        _evict(_inserted());
                        if (mine) {
                            return mine->value;
                        }
                        return std::move(value);   // the entry holds its copy
                    }
                    Entry& e = it->second;   // another thread's, made meanwhile: its value, unless it is stale already
                    for (;;) {
                        tracked_ptr<Box> box = e.replaced.load(std::memory_order_acquire);
                        if (!_stale(box ? box->made : e.made, _now())) {
                            e.stamp.store(tick, std::memory_order_relaxed);
                            if (counted) {
                                counted = false;
                                _uncount(w);
                            }
                            return box ? box->value : e.value;
                        }
                        if (!mine) {
                            mine = make_tracked<Box>(made, std::move(value));
                        }
                        if (_weighted) {
                            // the value and its weight together: under the entry's lock, the claim of an eraser looked at first
                            e.lock();
                            if (e.dead.load(std::memory_order_seq_cst)) {
                                e.unlock();
                                break;   // put again (Entry)
                            }
                            box = e.replaced.load(std::memory_order_acquire);
                            if (!_stale(box ? box->made : e.made, _now())) {
                                // the copy after the unlock: an element's copy may throw, and nothing under
                                // the lock may (a lock left held blocks the next replacement or erasure of
                                // the key forever); e.value is never modified, the box held by `box`
                                e.unlock();
                                e.stamp.store(tick, std::memory_order_relaxed);
                                counted = false;
                                _uncount(w);
                                return box ? box->value : e.value;
                            }
                            e.replaced.store(mine, std::memory_order_seq_cst);
                            size_t old = e.weight;
                            e.weight = w;
                            e.unlock();
                            e.stamp.store(tick, std::memory_order_relaxed);
                            counted = false;   // the entry's now, the weight it replaced taken off
                            _replaced(w, old);
                            return mine->value;
                        }
                        if (e.replaced.compare_exchange_strong(box, mine, std::memory_order_seq_cst, std::memory_order_acquire)) {
                            if (e.dead.load(std::memory_order_seq_cst)) {
                                break;   // an eraser claimed the entry: the node may be gone with the box; put again (Entry)
                            }
                            e.stamp.store(tick, std::memory_order_relaxed);
                            return mine->value;
                        }
                    }
                }
            } catch (...) {
                if (counted) {
                    _uncount(w);   // an element's copy or move threw before an entry took the weight
                }
                throw;
            }
        }

        // Erases the entry under the key: whether there was one (an entry
        // another thread is erasing at the moment counts as gone)
        SGCL_INLINE_HOT bool erase(const Key& key) noexcept {
            return _erase(key);
        }

        template<class K> requires detail::TransparentLookup<Hash, KeyEqual>
        SGCL_INLINE_HOT bool erase(const K& key) noexcept {
            return _erase(key);
        }

        // Erases every entry there is at the time of the walk, and lets go
        // of the cursors, which hold the nodes the last evictions ended
        // at; the counts of the gets stay
        void clear() noexcept {
            for (iterator it = _map.begin(); it != _map.end(); ++it) {
                _erase_node(it);
            }
            for (auto& c : _counters->cell) {
                c.cursor.store(nullptr, std::memory_order_release);
            }
        }

        // The number of entries: exact, and at most the capacity once the
        // puts have returned
        SGCL_INLINE_HOT size_type size() const noexcept {
            long n = _counters->size.load(std::memory_order_relaxed);
            return n > 0 ? size_type(n) : 0;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _map.empty();
        }

        // The capacity in effect: the one asked, at most INT64_MAX
        SGCL_INLINE_HOT size_type capacity() const noexcept {
            return _capacity;
        }

        SGCL_INLINE_HOT duration ttl() const noexcept {
            return _ttl;
        }

        SGCL_INLINE_HOT unsigned sample_size() const noexcept {
            return _sample;
        }

        SGCL_INLINE_HOT duration refresh_after() const noexcept {
            return _refresh;
        }

        // What the entries weigh together: with a weight function, the sum of
        // its values; without one, the number of entries
        SGCL_INLINE_HOT size_type weight() const noexcept {
            if (_weighted) {
                return size_type(_counters->weight.load(std::memory_order_relaxed));
            }
            long n = _counters->size.load(std::memory_order_relaxed);
            return n > 0 ? size_type(n) : 0;
        }

        // The value under the key, loaded by load() when it is absent or
        // stale: one load per key at a time, the other callers of the key
        // waiting for it; an entry past refresh_after handed out and loaded
        // again in the background. load() gives T, expected<T, E> or a task
        // of either; the call gives a task of T, or of expected<T, E>, whose
        // error puts nothing in the cache. Defined in sgcl/async/cache_load.h
        // (sgcl/async.h)
        template<class F>
        auto get_or_load(const Key& key, F load) {
            return detail::CacheLoad<cache>::run(*this, key, std::move(load));
        }

        // The gets that found a value and the gets that did not (an entry
        // found stale is a miss), the sums of the stripes
        uint64_t hits() const noexcept {
            uint64_t n = 0;
            for (auto& c : _counters->cell) {
                n += c.hits.load(std::memory_order_relaxed);
            }
            return n;
        }

        uint64_t misses() const noexcept {
            uint64_t n = 0;
            for (auto& c : _counters->cell) {
                n += c.misses.load(std::memory_order_relaxed);
            }
            return n;
        }

        SGCL_INLINE_HOT hasher hash_function() const noexcept(std::is_nothrow_copy_constructible_v<Hash>) {
            return _map.hash_function();
        }

        SGCL_INLINE_HOT key_equal key_eq() const noexcept(std::is_nothrow_copy_constructible_v<KeyEqual>) {
            return _map.key_eq();
        }

    private:
        template<class> friend struct detail::CacheLoad;
        template<class> friend struct detail::CachePeek;

        // The clock is read only when there is a time to live or a refresh
        SGCL_INLINE_HOT time_point _now() const noexcept {
            return _ttl != duration::zero() || _refresh != duration::zero() ? clock::now() : time_point();
        }

        SGCL_INLINE_HOT size_t _weight_of(const Key& key, const T& value) {
            return _weighted ? _weigh(key, value) : 1;
        }

        // A weight no entry may have: past the whole capacity of a weighted
        // cache (an unweighted entry weighs one)
        SGCL_INLINE_HOT bool _too_heavy(size_t w) const noexcept {
            return _weighted && w > _capacity;
        }

        // w counted into the total, before its entry is linked, never past
        // the total's range (Counters::weight): one compare-exchange where
        // there is room, the way out of line where there is none
        SGCL_INLINE_HOT void _count(uint64_t w) noexcept {
            atomic<uint64_t>& total = _counters->weight;
            uint64_t t = total.load(std::memory_order_relaxed);
            for (;;) {
                if (w > std::numeric_limits<uint64_t>::max() - t) [[unlikely]] {
                    t = _make_room();
                    continue;
                }
                if (total.compare_exchange_weak(t, t + w, std::memory_order_relaxed, std::memory_order_relaxed)) {
                    return;
                }
            }
        }

        // No room in the total for a weight: it is past 2^63, above the
        // capacity, so the evictions are owed; one eviction, or a pause
        // while the threads that counted before link their entries
        SGCL_NOINLINE uint64_t _make_room() noexcept {
            if (!_evict_one()) {
                detail::Backoff<> backoff;
                backoff();
            }
            return _counters->weight.load(std::memory_order_relaxed);
        }

        // A weight counted that no entry took
        SGCL_INLINE_HOT void _uncount(uint64_t w) noexcept {
            _counters->weight.fetch_sub(w, std::memory_order_relaxed);
        }

        // A replacement: its weight w counted before, the weight it
        // replaced taken off; the evictions it owes when it weighs more
        SGCL_INLINE_HOT void _replaced(uint64_t w, uint64_t old) noexcept {
            _counters->weight.fetch_sub(old, std::memory_order_relaxed);
            if (w > old) {
                _evict(_counters->size.load(std::memory_order_relaxed));
            }
        }

        // The value under the key and when it was made, or nothing (the
        // get's look, counted as a get is: get_or_load's)
        template<class K>
        optional<pair<T, time_point>> _get_made(const K& key) noexcept(NothrowCopyOut) {
            iterator it = _map.find(key);
            if (it == _map.end()) {
                _cell().misses.fetch_add(1, std::memory_order_relaxed);
                return nullopt;
            }
            Entry& e = it->second;
            tracked_ptr<Box> box = e.replaced.load(std::memory_order_acquire);
            time_point made = box ? box->made : e.made;
            if (_stale(made, _now())) {
                (void)_get(key);   // the stale entry's erasure and its miss, as get does them
                return nullopt;
            }
            uint64_t tick = _counters->tick.load(std::memory_order_relaxed);
            if (e.stamp.load(std::memory_order_relaxed) != tick) {
                e.stamp.store(tick, std::memory_order_relaxed);
            }
            _cell().hits.fetch_add(1, std::memory_order_relaxed);
            return pair<T, time_point>(box ? box->value : e.value, made);
        }

        // The value under the key, or nothing (absent or stale), looked at
        // only: no tick stored into the entry, no hit or miss counted, a
        // stale entry left for a get or an eviction to erase
        template<class K>
        SGCL_INLINE_HOT optional<T> _peek(const K& key) noexcept(NothrowCopyOut) {
            iterator it = _map.find(key);
            if (it == _map.end()) {
                return nullopt;
            }
            Entry& e = it->second;
            tracked_ptr<Box> box = e.replaced.load(std::memory_order_acquire);
            if (_stale(box ? box->made : e.made, _now())) {
                return nullopt;
            }
            return box ? box->value : e.value;
        }

        SGCL_INLINE_HOT bool _stale(time_point made, time_point now) const noexcept {
            return _ttl != duration::zero() && now - made > _ttl;
        }

        // The clock of the cache, advanced by every put: the tick before
        // the advance is the stamp of what is put, so that an entry put
        // is as recent as the gets just before it and older than any get
        // after it
        SGCL_INLINE_HOT uint64_t _tick() noexcept {
            return _counters->tick.fetch_add(1, std::memory_order_relaxed);
        }

        SGCL_INLINE_HOT typename Counters::Cell& _cell() noexcept {
            return _counters->cell[detail::thread_stripe_index() % Stripes];   // the thread's own (detail/thread_state.h)
        }

        template<class K>
        optional<T> _get(const K& key) noexcept(NothrowCopyOut) {
            iterator it = _map.find(key);
            if (it == _map.end()) {
                _cell().misses.fetch_add(1, std::memory_order_relaxed);
                return nullopt;
            }
            Entry& e = it->second;
            tracked_ptr<Box> box = e.replaced.load(std::memory_order_acquire);
            if (_stale(box ? box->made : e.made, _now())) {
                if (!e.dead.exchange(true, std::memory_order_seq_cst)) {   // claimed: erased here, unless a put came meanwhile (Entry)
                    box = e.replaced.load(std::memory_order_seq_cst);
                    if (_stale(box ? box->made : e.made, _now())) {
                        _erase_claimed(it);
                        _cell().misses.fetch_add(1, std::memory_order_relaxed);
                        return nullopt;
                    }
                    e.dead.store(false, std::memory_order_seq_cst);   // a fresh value after all: the entry stays, and this is a hit
                } else {
                    _cell().misses.fetch_add(1, std::memory_order_relaxed);
                    return nullopt;
                }
            }
            uint64_t tick = _counters->tick.load(std::memory_order_relaxed);
            if (e.stamp.load(std::memory_order_relaxed) != tick) {
                e.stamp.store(tick, std::memory_order_relaxed);
            }
            _cell().hits.fetch_add(1, std::memory_order_relaxed);
            return box ? box->value : e.value;
        }

        // The node takes a copy of the value, so that an insertion lost
        // to another thread's (the node built and dropped) loses nothing;
        // a key already there gets the value in a box, moved when it may be
        //
        // An entry heavier than the whole capacity is never inserted: it
        // would be the newest stamp, so the evictions would empty the
        // cache before they reached it. The entry already under its key,
        // if any, is erased (its weight taken off), so that a get does not
        // find an older value than the one put; nothing else is touched,
        // and the clock does not advance
        template<class V>
        void _put(const Key& key, V&& value) noexcept(NothrowCopyIn && std::is_nothrow_constructible_v<T, V&&>) {
            size_t w = _weight_of(key, std::as_const(value));
            if (_too_heavy(w)) {
                (void)_erase(key);
                return;
            }
            time_point made = _now();
            uint64_t tick = _tick();
            tracked_ptr<Box> box;
            if (_weighted) {
                _count(w);   // before the link: an entry the map holds is counted (Counters::weight)
            }
            try {
                for (;;) {
                    auto [it, inserted] = box ? _map.try_emplace(key, tick, made, w, std::as_const(box->value)) : _map.try_emplace(key, tick, made, w, std::as_const(value));
                    if (inserted) {
                        _evict(_inserted());
                        return;
                    }
                    if (!box) {
                        box = make_tracked<Box>(made, std::forward<V>(value));
                    }
                    Entry& e = it->second;
                    if (_weighted) {
                        // the value and its weight together, under the entry's lock: an eraser that claimed the
                        // entry is seen before the store, and one that claims it after takes this weight off
                        e.lock();
                        if (e.dead.load(std::memory_order_seq_cst)) {
                            e.unlock();
                            continue;   // put again (Entry)
                        }
                        e.replaced.store(box, std::memory_order_seq_cst);
                        size_t old = e.weight;
                        e.weight = w;
                        e.unlock();
                        e.stamp.store(tick, std::memory_order_relaxed);
                        _replaced(w, old);
                        return;
                    }
                    e.replaced.store(box, std::memory_order_seq_cst);
                    if (e.dead.load(std::memory_order_seq_cst)) {
                        continue;   // an eraser claimed the entry: the node may be gone with the box; put again (Entry)
                    }
                    e.stamp.store(tick, std::memory_order_relaxed);
                    return;
                }
            } catch (...) {
                if (_weighted) {
                    _uncount(w);   // an element's copy or move threw before an entry took the weight
                }
                throw;
            }
        }

        // The count kept: an insertion counted once its node is linked,
        // an erasure once by the one thread that claimed the node (Entry:
        // dead), so the count is the map's, exact
        SGCL_INLINE_HOT long _inserted() noexcept {
            return _counters->size.fetch_add(1, std::memory_order_relaxed) + 1;
        }

        // The node claimed and erased: true when this thread erased it
        SGCL_INLINE_HOT bool _erase_node(iterator it) noexcept {
            if (it->second.dead.exchange(true, std::memory_order_seq_cst)) {
                return false;
            }
            _erase_claimed(it);
            return true;
        }

        // The node this thread claimed, erased from the map and counted
        // off
        SGCL_INLINE_HOT void _erase_claimed(iterator it) noexcept {
            if (_weighted) {
                Entry& e = it->second;
                e.lock();
                size_t w = e.weight;   // the claim is this thread's alone: counted off once
                e.weight = 0;
                e.unlock();
                _counters->weight.fetch_sub(w, std::memory_order_relaxed);
            }
            _map.erase(it);
            _counters->size.fetch_sub(1, std::memory_order_relaxed);
        }

        template<class K>
        SGCL_INLINE_HOT bool _erase(const K& key) noexcept {
            iterator it = _map.find(key);
            return it != _map.end() && _erase_node(it);
        }

        // Down to the capacity, from a count of `n`: a pass per entry
        // over, the count read again after each, until a pass finds
        // nothing to look at (the map emptied under it)
        void _evict(long n) noexcept {
            while (_over(n)) {
                if (!_evict_one()) {
                    return;
                }
                n = _counters->size.load(std::memory_order_relaxed);
            }
        }

        // Past the capacity: the weight with a weight function, else the
        // count n
        SGCL_INLINE_HOT bool _over(long n) const noexcept {
            return _weighted ? _counters->weight.load(std::memory_order_relaxed) > uint64_t(_capacity) : n > long(_capacity);   // _capacity at most INT64_MAX
        }

        // One pass: `sample` entries on from the stripe's cursor (wrapping
        // at the end; a stripe's first pass starts a stretch of its own
        // into the list), the stale ones erased on the way, then the
        // oldest stamp among the rest erased unless the stale were
        // enough; the cursor moved to where the walk ended. False when
        // there was nothing to walk.
        bool _evict_one() noexcept {
            typename Counters::Cell& cell = _cell();
            tracked_ptr<Cursor> cursor = cell.cursor.load(std::memory_order_acquire);
            iterator it = cursor ? cursor->pos : _map.begin();
            if (!cursor) {
                for (unsigned n = unsigned(&cell - _counters->cell) * _sample; n != 0 && it != _map.end(); --n) {
                    ++it;
                }
            }
            if (it == _map.end()) {
                it = _map.begin();
                if (it == _map.end()) {
                    return false;
                }
            }
            time_point now = _now();
            iterator oldest = _map.end();
            uint64_t oldest_stamp = std::numeric_limits<uint64_t>::max();
            bool stale = false;
            for (unsigned n = 0; n < _sample; ++n) {
                if (it == _map.end()) {
                    it = _map.begin();
                    if (it == _map.end()) {
                        break;
                    }
                }
                Entry& e = it->second;
                if (_ttl != duration::zero()) {
                    tracked_ptr<Box> box = e.replaced.load(std::memory_order_acquire);
                    if (_stale(box ? box->made : e.made, now)) {
                        iterator victim = it++;
                        stale |= _erase_node(victim);
                        continue;
                    }
                }
                uint64_t stamp = e.stamp.load(std::memory_order_relaxed);
                if (stamp < oldest_stamp) {
                    oldest_stamp = stamp;
                    oldest = it;
                }
                ++it;
            }
            if (oldest != _map.end() && (!stale || _over(_counters->size.load(std::memory_order_relaxed)))) {
                _erase_node(oldest);
            }
            cell.cursor.compare_exchange_strong(cursor, make_tracked<Cursor>(it), std::memory_order_acq_rel, std::memory_order_relaxed);
            return true;
        }

        Map _map;
        map<Key, tracked_ptr<void>, Hash, KeyEqual> _flights;   // get_or_load's loads in flight (sgcl/async/cache_load.h)
        tracked_ptr<Counters> _counters;
        const size_type _capacity;
        const duration _ttl;
        const duration _refresh;
        const unsigned _sample;
        function<size_t(const Key&, const T&)> _weigh;   // set by the constructor alone
        const bool _weighted = false;
    };
}

namespace sgcl::inline v1::concurrent::detail {
    // The library's own look into a cache that leaves its recency and its
    // statistics as they are (the idempotency middleware's accounts)
    template<class Cache>
    struct CachePeek {
        template<class K>
        SGCL_INLINE_HOT static auto get(Cache& c, const K& key) noexcept(noexcept(c._peek(key))) {
            return c._peek(key);
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::concurrent::cache<int, int>) == 128);
    static_assert(alignof(sgcl::concurrent::cache<int, int>) == 8);
}
#endif
// ABI layout end
