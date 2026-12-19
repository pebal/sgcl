//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/concurrent/detail/split_list.h>
#include <sgcl/concurrent/family.h>
#include <sgcl/concurrent/mixin/lookup.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/nothrow_function.h>   // IWYU pragma: keep (detail::nothrow_function_object of a static_assert over the class's template arguments, which the tool does not attribute)
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>

#include <functional>
#include <utility>

namespace sgcl::inline v1::concurrent {
    namespace detail { using namespace sgcl::detail; }
    // A lock-free hash map shared by any number of threads: the
    // split-ordered list of Shalev and Shavit (2006), the structure that
    // makes a resizable lock-free hash table possible, and the one whose
    // resize is the reason for a collector. Every element sits in one
    // sorted singly linked list (Harris and Michael's, with marker nodes
    // for the deletions as in sorted_map), ordered by the bit
    // reversal of its hash; an array of buckets points into that list at
    // dummy nodes, one per bucket, made on the bucket's first use and
    // inserted after the parent bucket's dummy (the bucket's number with
    // its highest bit cleared). In split order the elements of bucket i
    // of an array of n follow its dummy and precede the dummy of the
    // bucket that i splits into at 2n, so doubling the array moves no
    // node: the new array gets the old slots copied and the rest made on
    // use, the list stays what it was, and the old array is garbage once
    // nothing walks it. In C++ without a collector that old array, and
    // every node a walk may be standing on, is exactly what a reclamation
    // scheme has to guard; here it is nothing.
    //
    // find, contains and count are lock-free, not wait-free: each link
    // is read by the atomic's load, read again while a writer changes it
    // (detail/split_list.h: find). They write nothing of the map once
    // the key's bucket has its dummy node; the first lookup in a bucket
    // without one makes it, as an insertion would (lock-free: an
    // allocation and a compare-exchange, detail/split_list.h:
    // _bucket), and a lookup that passed eight dead dummies takes them
    // out after its answer. insert,
    // emplace, try_emplace and erase are lock-free and linearizable (at
    // the compare-exchange that links the node, and at the one that
    // marks it). The count of the elements is striped over cache lines,
    // as Java's LongAdder; size() is its sum, a snapshot of no particular
    // moment under concurrent modification; the buckets in use double
    // once the elements outnumber them (the array with them when they
    // have reached its slots) and fall, one word, as the elements fall
    // below a quarter of them, the dummies of the buckets given up taken
    // out of the list by the operations that pass them (DESIGN 864). The
    // iterators are weakly
    // consistent, as Java's: an iterator holds its node, is valid
    // whatever the other threads do, skips the elements erased since it
    // passed them and may or may not see the ones inserted meanwhile; the
    // order is the list's, the bit reversal of the hashes. An element is
    // destroyed by the collector with its node, once nothing holds it:
    // not at the erase, which other threads may be reading it across.
    // The container holds its bucket array and its head node by
    // tracked_ptrs and its counters (plain numbers) by a
    // std::unique_ptr, so it lives where a tracked_ptr may (on a stack or
    // inside a managed object).
    // No operator[], at, insert_or_assign, node handles or local iteration
    // of a bucket.
    template<class Key, class T, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>>
    class map
    : public detail::SplitList<detail::ConcurrentMapTraits<Key, T, Hash, KeyEqual>>
    , public mixin::lookup<map<Key, T, Hash, KeyEqual>> {
        using Base = detail::SplitList<detail::ConcurrentMapTraits<Key, T, Hash, KeyEqual>>;
        static_assert(detail::nothrow_function_object<Hash, const Key&>, "sgcl::concurrent::map: Hash must be noexcept");
        static_assert(detail::nothrow_function_object<KeyEqual, const Key&, const Key&>, "sgcl::concurrent::map: KeyEqual must be noexcept");

    public:
        using families = sgcl::families<family::lookup<pair<const Key, T>>>;

        using mapped_type = T;
        using typename Base::value_type;
        using typename Base::iterator;

        using Base::Base;
        using Base::insert;

        map() = default;

        // try_emplace searches once: the element is built from the key
        // and the arguments only when the key is absent, and linked
        // where that search found its place
        template<class... A>
        SGCL_INLINE_HOT pair<iterator, bool> try_emplace(const Key& key, A&&... a) noexcept(std::is_nothrow_copy_constructible_v<Key> && std::is_nothrow_constructible_v<T, A...>) {
            return this->_insert_absent(key, [&] {
                return this->_make_node(std::piecewise_construct, forward_as_tuple(key), forward_as_tuple(std::forward<A>(a)...));
            });
        }

        template<class... A>
        SGCL_INLINE_HOT pair<iterator, bool> try_emplace(Key&& key, A&&... a) noexcept(std::is_nothrow_move_constructible_v<Key> && std::is_nothrow_constructible_v<T, A...>) {
            return this->_insert_absent(key, [&] {
                return this->_make_node(std::piecewise_construct, forward_as_tuple(std::move(key)), forward_as_tuple(std::forward<A>(a)...));
            });
        }

        // value_or is mixin::lookup's, over find and end

        // A pair whose first is of the key type is searched by that key
        // first, as the element is, and left as it was when the key is
        // taken; a pair of other types is built into the element first
        template<class P> requires std::is_constructible_v<value_type, P&&>
        SGCL_INLINE_HOT pair<iterator, bool> insert(P&& value) noexcept(std::is_nothrow_constructible_v<value_type, P&&>) {
            return this->_insert_value(std::forward<P>(value));
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::concurrent::map<int, int>) == 24);
    static_assert(alignof(sgcl::concurrent::map<int, int>) == 8);
}
#endif
// ABI layout end
