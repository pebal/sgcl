//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The families of concurrent (DESIGN 652, 734, 795, MIXINS.md §2–§3): a class
// is a member by one line in its body, `using families =
// sgcl::families<concurrent::family::queue<T>>;`, and its contract met,
// checked where it is passed (req::declares<T, concurrent::family::x>).
// Membership is nominal: a type with the methods and no line is refused.
// Every family is static — an element is pushed, a key looked up or added
// one at a time, and the members are the library's —, so a function takes
// the full class, `const req::declares<concurrent::family::x> auto&`
// (`req::declares<concurrent::family::x> auto&` where it pushes, pops,
// inserts or adds); no interface value exists. The shared code is two
// providers, mixin::bounded_queue<D> and mixin::lookup<D>
// (concurrent/mixin/); the other three families have none. A ring is a
// queue (bounded_queue<T> implies queue<T>) and a map read by its key an
// associative container (lookup<T> implies associative<T>); no tag implies
// one of core's. The queues are not core's container_adapter, whose pop
// returns nothing and never waits; the maps and sets are not core's
// enumerable or lookup (DESIGN 652, 795): their walk is weakly consistent,
// begin() and empty() of the hash ones are not constant after erasures,
// and core's lookup provider gives a pointer into the map.
//
// The contracts name the module's types by their declarations only (the
// forward declarations below): a contract is checked where the member's
// header, which defines what it returns, is in.
#pragma once

#include <sgcl/core/aliases.h>   // optional, pair, string_view, byte
#include <sgcl/core/family.h>

#include <concepts>
#include <cstdint>
#include <iterator>

namespace sgcl::inline v1 {
    template<class T, class E>
    class expected;

    template<class T>
    class slice;

    template<class T>
    class vector;
}

namespace sgcl::inline v1::concurrent {
    class error;
}

namespace sgcl::inline v1::concurrent::detail {
    // The contracts, each a concept (a compound requirement left unsatisfied
    // in a constexpr variable's initializer crashes Apple clang's AST dump,
    // which tools/header_budget.py and tools/inline_audit.py read; DESIGN 763
    // point 1)

    // queue: push returns once the element is in, pop waits for one and
    // returns it, try_pop never waits; empty and size are a snapshot
    template<class C>
    concept QueueContract = requires(C& q, const C& c, const typename C::value_type& v) {
        typename C::size_type;
        q.push(v);
        { q.pop() } -> std::same_as<typename C::value_type>;
        { q.try_pop() } -> std::same_as<optional<typename C::value_type>>;
        { c.empty() } -> std::same_as<bool>;
        { c.size() } -> std::same_as<typename C::size_type>;
    };

    // bounded_queue: a ring of capacity() cells; the tries fail on a full ring
    template<class C>
    concept BoundedQueueContract = requires(C& q, const C& c, const typename C::value_type& v) {
        { q.try_emplace(v) } -> std::same_as<bool>;
        { q.try_push(v) } -> std::same_as<bool>;
        { c.capacity() } -> std::same_as<typename C::size_type>;
        { c.full() } -> std::same_as<bool>;
    };

    // associative: a lock-free map or set, walked weakly consistently
    template<class C>
    concept AssociativeContract = requires(C& m, const C& c, const typename C::key_type& k, const typename C::value_type& v) {
        typename C::size_type;
        typename C::iterator;
        typename C::const_iterator;
        { c.begin() } -> std::forward_iterator;
        { c.end() } -> std::sentinel_for<decltype(c.begin())>;
        { c.find(k) } -> std::same_as<typename C::const_iterator>;
        { c.contains(k) } -> std::same_as<bool>;
        { c.count(k) } -> std::same_as<typename C::size_type>;
        { m.insert(v) } -> std::same_as<pair<typename C::iterator, bool>>;
        { m.emplace(v) } -> std::same_as<pair<typename C::iterator, bool>>;
        { m.erase(k) } -> std::same_as<typename C::size_type>;
        { m.erase(c.begin()) } -> std::same_as<typename C::iterator>;
        m.clear();
        { c.size() } -> std::same_as<typename C::size_type>;
        { c.empty() } -> std::same_as<bool>;
    };

    // lookup: a lock-free map read by its key, the value out as a copy
    template<class C>
    concept LookupContract = requires(C& m, const C& c, const typename C::key_type& k, const typename C::mapped_type& x) {
        { m.try_emplace(k, x) } -> std::same_as<pair<typename C::iterator, bool>>;
        { c.value_or(k, x) } -> std::same_as<typename C::mapped_type>;
    };

    // sketch: a handle many threads add keys to, merged, saved and read back
    template<class T>
    concept SketchContract = requires(T& s, const T& c, uint64_t key, string_view text, span<const byte> view, const slice<const byte>& bytes) {
        s.add(key);
        s.add(text);
        s.add(view);   // bytes read, not kept: a span (RULES 4 Bytes in, DESIGN 1008); a slice does not take one
        s.merge(c);
        s.clear();
        { c.clone() } -> std::same_as<T>;
        { c.to_bytes() } -> std::same_as<vector<byte>>;
        { T::from_bytes(bytes) } -> std::same_as<expected<T, concurrent::error>>;
    };
}

namespace sgcl::inline v1::concurrent::family {
    // A queue shared by any number of threads, its elements moved out by the
    // thread that takes them: queue, stack, priority_queue, bounded_queue,
    // spsc_queue. Kinded by the element, value_type: queue<int> holds for a
    // queue of int, queue<> for every queue
    template<class T = void>
    struct queue {
        template<class C>
        static constexpr bool contract = detail::QueueContract<C> && sgcl::detail::FamilyValueKind<C, T>;
    };

    // A queue of a fixed number of cells, a ring: bounded_queue, spsc_queue
    // (try_emplace, try_push, capacity, full; every ring is a queue)
    template<class T = void>
    struct bounded_queue {
        using implies = sgcl::families<queue<T>>;

        template<class C>
        static constexpr bool contract = detail::QueueContract<C> && detail::BoundedQueueContract<C> && sgcl::detail::FamilyValueKind<C, T>;
    };

    // A lock-free map or set shared by any number of threads, walked weakly
    // consistently, an element destroyed by the collector with its node:
    // map, set, sorted_map, sorted_set. Kinded by the element begin() gives,
    // pair<const Key, T> for a map, Key for a set
    template<class T = void>
    struct associative {
        template<class C>
        static constexpr bool contract = detail::AssociativeContract<C> && sgcl::detail::FamilyElementKind<C, T>;
    };

    // A lock-free map read by its key, the value out as a copy: map,
    // sorted_map (try_emplace, value_or; every such map is associative)
    template<class T = void>
    struct lookup {
        using implies = sgcl::families<associative<T>>;

        template<class C>
        static constexpr bool contract = detail::AssociativeContract<C> && detail::LookupContract<C> && sgcl::detail::FamilyElementKind<C, T>;
    };

    // A sketch of a stream of keys many threads add to at once, a handle:
    // bloom_filter, count_min_sketch, hyperloglog (add of a number, a text
    // or bytes as a span, merge of a sketch of the same shape, clear,
    // clone, to_bytes, from_bytes). No kind: every member takes the same
    // keys
    struct sketch {
        template<class T>
        static constexpr bool contract = detail::SketchContract<T>;
    };
}
