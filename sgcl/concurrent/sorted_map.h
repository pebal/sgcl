//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/concurrent/detail/skip_list.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/nothrow_function.h>   // IWYU pragma: keep (detail::nothrow_function_object of a static_assert over the class's template arguments, which the tool does not attribute)
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/less.h>
#include <sgcl/concurrent/family.h>
#include <sgcl/concurrent/mixin/lookup.h>

#include <utility>

namespace sgcl::inline v1::concurrent {
    namespace detail { using namespace sgcl::detail; }
    // A lock-free ordered map shared by any number of threads: a skip list
    // with the algorithm of Herlihy and Shavit (The Art of Multiprocessor
    // Programming, the LockFreeSkipList), the structure Java's
    // ConcurrentSkipListMap is. The bottom level is a sorted singly linked
    // list holding every element; each node also stands in a random
    // number of the levels above, a quarter of the nodes of one level in
    // the next, so that a search descends from the top level in
    // logarithmic time and finishes on the bottom list, which alone
    // decides what the map holds. What the collector does for the
    // algorithm is what it does for the queue and the stack: no node is
    // reused while a thread holds it, so there is no ABA and no
    // reclamation scheme, and a logical deletion is a marker node linked
    // after the deleted one, at each of its levels (Java's way of marking
    // without a bit stolen from the pointer, which the collector's pointer
    // maps could not follow); a marker is an allocation of 16 bytes (a
    // node's first two words: the link and the flags), and
    // a marked node is unlinked by the next search that passes it.
    //
    // A node is one managed object: the bottom link and the element,
    // then its links of the upper levels, as many as its height, so that a
    // search steps through one object per node at any level. The
    // container holds the head node (a sentinel of the maximum height and
    // no element) and the number of levels in use; it lives where a
    // tracked_ptr may (on a stack or inside a managed object).
    //
    // insert, try_emplace, emplace and erase are lock-free and
    // linearizable: an insertion takes effect at the compare-exchange that
    // links the node into the bottom list, an erasure at the one that
    // marks it there; find, contains, lower_bound and upper_bound are
    // lock-free and write nothing of the map (skip_list.h: _search). The
    // iterators are weakly consistent, as
    // Java's: an iterator holds its node by a tracked pointer, so it is
    // valid whatever the other threads do, it skips the elements erased
    // since it passed them, and it may or may not see the ones inserted
    // meanwhile; the element it addresses stays alive for as long as the
    // iterator does, its key immutable, its mapped value what the
    // threads make of it. An erased node keeps its links at every level,
    // frozen at its erasure, so an iterator left on an erased element
    // also keeps what those links reach: elements that lie after it in
    // key order and were erased after it, along the bottom level up to
    // the first element still in the map and along an upper level past
    // it; at most every element erased after it that lay after it, a
    // node and its markers each (skip_list.h: Iterator, _mark). An
    // element is destroyed by the collector with
    // its node, once nothing holds it: not at the erase, which other
    // threads may be reading it across. size() counts, in linear time,
    // as Java's does.
    template<class Key, class T, class Compare = sgcl::less<Key>>
    class sorted_map
    : public detail::SkipList<detail::ConcurrentSortedMapTraits<Key, T, Compare>>
    , public mixin::lookup<sorted_map<Key, T, Compare>> {
        using Base = detail::SkipList<detail::ConcurrentSortedMapTraits<Key, T, Compare>>;
        static_assert(detail::nothrow_function_object<Compare, const Key&, const Key&>, "sgcl::concurrent::sorted_map: Compare must be noexcept");

    public:
        using families = sgcl::families<family::lookup<pair<const Key, T>>>;

        using mapped_type = T;
        using typename Base::value_type;
        using typename Base::iterator;

        using Base::Base;
        using Base::insert;

        sorted_map() = default;

        // try_emplace searches once: the element is built from the key
        // and the arguments only when the key is absent, and linked
        // between the neighbours that search found
        template<class... A>
        SGCL_INLINE_HOT pair<iterator, bool> try_emplace(const Key& key, A&&... a) noexcept(std::is_nothrow_copy_constructible_v<Key> && std::is_nothrow_constructible_v<T, A...>) {
            return this->_insert_absent(key, [&](unsigned h) {
                return this->_make_node(h, std::piecewise_construct, forward_as_tuple(key), forward_as_tuple(std::forward<A>(a)...));
            });
        }

        template<class... A>
        SGCL_INLINE_HOT pair<iterator, bool> try_emplace(Key&& key, A&&... a) noexcept(std::is_nothrow_move_constructible_v<Key> && std::is_nothrow_constructible_v<T, A...>) {
            return this->_insert_absent(key, [&](unsigned h) {
                return this->_make_node(h, std::piecewise_construct, forward_as_tuple(std::move(key)), forward_as_tuple(std::forward<A>(a)...));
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
    static_assert(sizeof(sgcl::concurrent::sorted_map<int, int>) == 16);
    static_assert(alignof(sgcl::concurrent::sorted_map<int, int>) == 8);
}
#endif
// ABI layout end
