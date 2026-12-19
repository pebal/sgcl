//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/concurrent/detail/pair_of_key.h>
#include <sgcl/concurrent/detail/thread_state.h>
#include <sgcl/core/detail/transparent.h>
#include <sgcl/core/detail/held_access.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/atomic.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <type_traits>
#include <utility>
#include <vector>

namespace sgcl::inline v1::concurrent::detail {
    using namespace sgcl::detail;

    template<class Key, class T, class Compare>
    struct ConcurrentSortedMapTraits {
        using key_type = Key;
        using value_type = pair<const Key, T>;
        using key_compare = Compare;
        static constexpr bool const_iterators = false;

        template<class P>
        static constexpr bool carries_key = PairOfKey<P, Key>;

        template<class P>
        SGCL_INLINE_HOT static const auto& key(const P& p) noexcept {
            return p.first;
        }
    };

    template<class Key, class Compare>
    struct ConcurrentSortedSetTraits {
        using key_type = Key;
        using value_type = Key;
        using key_compare = Compare;
        static constexpr bool const_iterators = true;

        template<class P>
        static constexpr bool carries_key = std::is_same_v<P, Key>;

        template<class K>
        SGCL_INLINE_HOT static const K& key(const K& k) noexcept {
            return k;
        }
    };

    // The skip list under sorted_map and sorted_set (sorted_map.h
    // has the account of the algorithm): Traits names the element
    // (value_type), the key inside it, the comparison and whether the
    // iterators are const.
    template<class Traits>
    class SkipList {
    public:
        using key_type = typename Traits::key_type;
        using value_type = typename Traits::value_type;
        using key_compare = typename Traits::key_compare;
        using size_type = size_t;
        using difference_type = ptrdiff_t;

    protected:
        using Key = key_type;
        using Compare = key_compare;
        using Value = value_type;

    private:

        // Up to 32 levels: with a quarter of the nodes rising to each next
        // level, that is the height of a list of 4^32 elements
        static constexpr size_t MaxHeight = 32;

        // The first two words of every node: its bottom link (level 0),
        // its height and whether it is a marker. A marker is a NodeBase of its own: linked after the node
        // it marks, at one level, holding what followed that node there.
        struct NodeBase {
            SGCL_INLINE_HOT explicit NodeBase(unsigned h) noexcept
            : height(uint8_t(h))
            , marker(false) {
            }

            struct MarkerTag {};

            SGCL_INLINE_HOT NodeBase(MarkerTag, tracked_ptr<NodeBase> succ) noexcept
            : next(succ)
            , height(1)
            , marker(true) {
            }

            atomic<tracked_ptr<NodeBase>> next;
            const uint8_t height;
            const bool marker;
            unsigned char _pad[6] = {};   // no tail padding: the value follows at a known offset
        };
        static_assert(sizeof(NodeBase) == 16);

        using Link = atomic<tracked_ptr<NodeBase>>;

        SGCL_INLINE_HOT static constexpr size_t _align_up(size_t n, size_t a) noexcept {
            return (n + a - 1) & ~(a - 1);
        }

        // The element and the upper links at the same offsets in a node
        // of any height and in the head: what a search reads without
        // knowing the node's type
        static constexpr size_t ValueOffset = _align_up(sizeof(NodeBase), alignof(Value));
        static constexpr size_t LinkOffset = _align_up(ValueOffset + sizeof(Value), alignof(Link));

        template<size_t N, class = void>
        struct Tower {
            Link up[N];
        };

        template<class D>
        struct Tower<0, D> {
        };

        // A node of height H: the bottom link, the element, H - 1 links
        template<size_t H>
        struct Node : NodeBase {
            template<class... A>
            SGCL_INLINE_HOT explicit Node(A&&... a) noexcept(std::is_nothrow_constructible_v<Value, A...>)
            : NodeBase(unsigned(H))
            , value(std::forward<A>(a)...) {
                assert(reinterpret_cast<char*>(&value) - reinterpret_cast<char*>(this) == ptrdiff_t(ValueOffset));
                if constexpr (H > 1) {
                    assert(reinterpret_cast<char*>(&tower.up[0]) - reinterpret_cast<char*>(this) == ptrdiff_t(LinkOffset));
                }
            }

            Value value;
            [[no_unique_address]] Tower<H - 1> tower;
        };

        // The sentinel: every level's list starts here; no element, its
        // place left so that the links sit where a node's do
        struct Head : NodeBase {
            SGCL_INLINE_HOT Head() noexcept
            : NodeBase(unsigned(MaxHeight)) {
                assert(reinterpret_cast<char*>(&up[0]) - reinterpret_cast<char*>(this) == ptrdiff_t(LinkOffset));
            }

            alignas(alignof(Value)) unsigned char place[sizeof(Value)] = {};
            Link up[MaxHeight - 1];
        };

        SGCL_INLINE_HOT static Link& _link(NodeBase* node, size_t level) noexcept {
            assert(level < node->height);
            return level == 0 ? node->next : reinterpret_cast<Link*>(reinterpret_cast<char*>(node) + LinkOffset)[level - 1];
        }

        SGCL_INLINE_HOT static value_type& _value(NodeBase* node) noexcept {
            assert(!node->marker);
            return *reinterpret_cast<value_type*>(reinterpret_cast<char*>(node) + ValueOffset);
        }

        SGCL_INLINE_HOT static const Key& _key(NodeBase* node) noexcept {
            return Traits::key(_value(node));
        }

        // The first node after `node` on the bottom list that is not
        // erased, or null: what an iterator steps to. A marker after
        // `node` means `node` is erased and the marker leads on; a marker
        // after the candidate means the candidate is erased.
        static tracked_ptr<NodeBase> _next_live(NodeBase* node) noexcept {
            tracked_ptr<NodeBase> curr = node->next.load(std::memory_order_acquire);
            for (;;) {
                if (!curr) {
                    return curr;
                }
                if (curr->marker) {
                    curr = curr->next.load(std::memory_order_acquire);
                    continue;
                }
                tracked_ptr<NodeBase> succ = curr->next.load(std::memory_order_acquire);
                if (succ && succ->marker) {
                    curr = succ->next.load(std::memory_order_acquire);
                    continue;
                }
                return curr;
            }
        }

        // The iterator holds its node by a tracked_ptr: the node lives
        // for as long as the iterator does, and so does what the node's
        // links reach. A live node's links lead to nodes of the list. An
        // erased node's links are frozen (_mark): at each of its levels
        // its marker holds the node that followed it there when that
        // level was marked, and each of those, once erased in turn, holds
        // its own followers of that moment, and so on. So an iterator on
        // an erased node keeps the nodes reachable along those frozen
        // links: along the bottom level up to the first node still in the
        // list, along an upper level past it (a tall node's link jumps over
        // live nodes to a later tall one). Every node kept so lies after
        // the held one in key order and was erased after it (or, with
        // other threads erasing, was marked and not yet unlinked when it
        // was erased): that set, a node and a marker a level each, is the
        // bound; erasures in ascending key order from the held node on,
        // each node erased while its successor is the next to go, reach
        // it. A node inserted later between the held one and the node
        // that followed it at its erasure is never reached through it;
        // one inserted further on is kept like the others once it is
        // erased (tests/concurrent/sorted_retention.cpp).
        template<class U>
        class Iterator {
        public:
            using iterator_category = std::forward_iterator_tag;
            using iterator_concept = std::forward_iterator_tag;
            using value_type = std::remove_const_t<U>;
            using difference_type = ptrdiff_t;
            using pointer = U*;
            using reference = U&;

            Iterator() noexcept = default;

            SGCL_INLINE_HOT reference operator*() const noexcept {
                return _value(_node.get());
            }

            SGCL_INLINE_HOT pointer operator->() const noexcept {
                return &_value(_node.get());
            }

            SGCL_INLINE_HOT Iterator& operator++() noexcept {
                _node = _next_live(_node.get());
                return *this;
            }

            SGCL_INLINE_HOT Iterator operator++(int) noexcept {
                Iterator it = *this;
                ++*this;
                return it;
            }

            SGCL_INLINE_HOT operator Iterator<const SkipList::value_type>() const noexcept {
                return Iterator<const SkipList::value_type>(_node);
            }

        private:
            SGCL_INLINE_HOT explicit Iterator(tracked_ptr<NodeBase> node) noexcept
            : _node(node) {
            }

            tracked_ptr<NodeBase> _node;

            SGCL_INLINE_HOT friend bool operator==(const Iterator& lhs, const Iterator& rhs) noexcept {
                return lhs._node.get() == rhs._node.get();
            }

            template<class> friend class Iterator;
            template<class> friend class SkipList;
        };

    public:
        using iterator = Iterator<std::conditional_t<Traits::const_iterators, const value_type, value_type>>;
        using const_iterator = Iterator<const value_type>;

        SGCL_INLINE_HOT SkipList() noexcept(std::is_nothrow_default_constructible_v<Compare> && std::is_nothrow_copy_constructible_v<Compare>)
        : SkipList(Compare()) {
        }

        SGCL_INLINE_HOT explicit SkipList(const Compare& comp) noexcept(std::is_nothrow_copy_constructible_v<Compare>)
        : _head(make_tracked<Head>())
        , _comp(comp) {
        }

        // A list built at once from a range, nobody sharing it yet: the
        // elements taken into a buffer, their order sorted (the first of
        // two with one key kept, as the inserts would keep it), and the
        // nodes linked in that order at every level behind the last one
        // there, a plain store each, a fence a node and no search; against an insert per
        // element, a search each
        template<std::input_iterator InputIt>
        SGCL_INLINE_HOT SkipList(InputIt first, InputIt last, const Compare& comp = Compare())
        : SkipList(comp) {
            _build(std::move(first), std::move(last));
        }

        // From a range of the elements or of what they are made of (for a
        // map, pairs of other types and tuples of two: views::zip), as
        // C++23's from_range, built at once as from two iterators; the end
        // may be a sentinel
        template<sgcl::detail::ElementRange<value_type> R>
        requires (!std::derived_from<std::remove_cvref_t<R>, SkipList>)
        SGCL_INLINE_HOT explicit SkipList(R&& r, const Compare& comp = Compare())
        : SkipList(comp) {
            _build(std::ranges::begin(r), std::ranges::end(r));
        }

        SGCL_INLINE_HOT SkipList(std::initializer_list<value_type> ilist, const Compare& comp = Compare())
        : SkipList(ilist.begin(), ilist.end(), comp) {
        }

        SkipList(const SkipList&) = delete;
        SkipList& operator=(const SkipList&) = delete;

        // Iteration: the elements in key order, weakly consistent
        SGCL_INLINE_HOT iterator begin() noexcept {
            return iterator(_next_live(_head.get()));
        }

        SGCL_INLINE_HOT const_iterator begin() const noexcept {
            return const_iterator(_next_live(_head.get()));
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept {
            return begin();
        }

        SGCL_INLINE_HOT iterator end() noexcept {
            return iterator(tracked_ptr<NodeBase>());
        }

        SGCL_INLINE_HOT const_iterator end() const noexcept {
            return const_iterator(tracked_ptr<NodeBase>());
        }

        SGCL_INLINE_HOT const_iterator cend() const noexcept {
            return end();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return !_next_live(_head.get());
        }

        // The number of elements at some moment of the walk: linear
        size_type size() const noexcept {
            size_type n = 0;
            for (tracked_ptr<NodeBase> node = _next_live(_head.get()); node; node = _next_live(node.get())) {
                ++n;
            }
            return n;
        }

        // Lookup: lock-free (_search), the element as it was found. With a key of
        // another type the comparison takes (is_transparent: a string_view
        // for a string), no key is built for the search.
        SGCL_INLINE_HOT iterator find(const Key& key) noexcept {
            return iterator(_find_node(key));
        }

        SGCL_INLINE_HOT const_iterator find(const Key& key) const noexcept {
            return const_iterator(_find_node(key));
        }

        SGCL_INLINE_HOT bool contains(const Key& key) const noexcept {
            return _find_node(key) != nullptr;
        }

        SGCL_INLINE_HOT size_type count(const Key& key) const noexcept {
            return contains(key) ? 1 : 0;
        }

        SGCL_INLINE_HOT iterator lower_bound(const Key& key) noexcept {
            return iterator(_search(key));
        }

        SGCL_INLINE_HOT const_iterator lower_bound(const Key& key) const noexcept {
            return const_iterator(_search(key));
        }

        SGCL_INLINE_HOT iterator upper_bound(const Key& key) noexcept {
            return iterator(_upper_node(key));
        }

        SGCL_INLINE_HOT const_iterator upper_bound(const Key& key) const noexcept {
            return const_iterator(_upper_node(key));
        }

        template<class K> requires TransparentCompare<Compare>
        SGCL_INLINE_HOT iterator find(const K& key) noexcept {
            return iterator(_find_node(key));
        }

        template<class K> requires TransparentCompare<Compare>
        SGCL_INLINE_HOT const_iterator find(const K& key) const noexcept {
            return const_iterator(_find_node(key));
        }

        template<class K> requires TransparentCompare<Compare>
        SGCL_INLINE_HOT bool contains(const K& key) const noexcept {
            return _find_node(key) != nullptr;
        }

        template<class K> requires TransparentCompare<Compare>
        SGCL_INLINE_HOT size_type count(const K& key) const noexcept {
            return contains(key) ? 1 : 0;
        }

        template<class K> requires TransparentCompare<Compare>
        SGCL_INLINE_HOT iterator lower_bound(const K& key) noexcept {
            return iterator(_search(key));
        }

        template<class K> requires TransparentCompare<Compare>
        SGCL_INLINE_HOT const_iterator lower_bound(const K& key) const noexcept {
            return const_iterator(_search(key));
        }

        template<class K> requires TransparentCompare<Compare>
        SGCL_INLINE_HOT iterator upper_bound(const K& key) noexcept {
            return iterator(_upper_node(key));
        }

        template<class K> requires TransparentCompare<Compare>
        SGCL_INLINE_HOT const_iterator upper_bound(const K& key) const noexcept {
            return const_iterator(_upper_node(key));
        }

        // Insertion: the element and whether it was inserted, or the one
        // already there under the key and false, as std::map. emplace
        // builds the element first, in a node of its own, and drops the
        // node when the key turns out to be taken; insert searches first
        // and builds the node only for an absent key, so that an argument
        // whose key is taken is left as it was, as std::map leaves it.
        template<class... A>
        SGCL_INLINE_HOT pair<iterator, bool> emplace(A&&... a) noexcept(std::is_nothrow_constructible_v<value_type, A...>) {
            unsigned h = _height();
            tracked_ptr<NodeBase> node = _make_node(h, std::forward<A>(a)...);
            return _insert(node, h);
        }

        SGCL_INLINE_HOT pair<iterator, bool> insert(const value_type& value) noexcept(std::is_nothrow_copy_constructible_v<value_type>) {
            return _insert_value(value);
        }

        SGCL_INLINE_HOT pair<iterator, bool> insert(value_type&& value) noexcept(std::is_nothrow_move_constructible_v<value_type>) {
            return _insert_value(std::move(value));
        }

        template<std::input_iterator InputIt>
        void insert(InputIt first, InputIt last) {
            for (; first != last; ++first) {
                _insert_value(*first);
            }
        }

        SGCL_INLINE_HOT void insert(std::initializer_list<value_type> ilist) noexcept(std::is_nothrow_copy_constructible_v<value_type>) {
            insert(ilist.begin(), ilist.end());
        }

        // Erasure: the number of elements erased, 0 or 1; erase(it) erases
        // the element the iterator addresses, if it is still there. The
        // node is marked at each of its levels, the bottom one last (the
        // linearization point: one thread wins it), then unlinked by a
        // search.
        SGCL_INLINE_HOT size_type erase(const Key& key) noexcept {
            return _erase_key(key);
        }

        template<class K> requires TransparentCompare<Compare>
            && (!std::is_convertible_v<const K&, const_iterator>)
        SGCL_INLINE_HOT size_type erase(const K& key) noexcept {
            return _erase_key(key);
        }

        SGCL_INLINE_HOT iterator erase(const_iterator pos) noexcept {
            tracked_ptr<NodeBase> node(pos._node);
            _erase(node);
            return iterator(_next_live(node.get()));
        }

        // Erases every element there is at the time of the walk
        void clear() noexcept {
            for (tracked_ptr<NodeBase> node = _next_live(_head.get()); node; node = _next_live(node.get())) {
                _erase(node);
            }
        }

        SGCL_INLINE_HOT key_compare key_comp() const noexcept(std::is_nothrow_copy_constructible_v<Compare>) {
            return _comp;
        }

    protected:
        // The list of a range, built at once (the constructors from a range)
        template<class It, class S>
        void _build(It first, S last) {
            vector<value_type> items;   // the elements may hold tracked pointers: a managed buffer
            for (; first != last; ++first) {
                if constexpr (sgcl::detail::IsStdPair<value_type> && sgcl::detail::OtherPairLike<std::iter_reference_t<It>>) {
                    items.emplace_back(sgcl::detail::make_element<value_type>(*first));   // a tuple of two (views::zip)
                } else {
                    items.emplace_back(*first);
                }
            }
            std::vector<size_t> order;   // indices only, scratch of this call: plain memory
            order.reserve(items.size());
            for (size_t i = 0; i < items.size(); ++i) {
                order.push_back(i);
            }
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
                return _comp(Traits::key(items[a]), Traits::key(items[b]));
            });
            NodeBase* tails[MaxHeight];   // the last node linked at each level
            detail::os::escape(tails);
            for (auto& t : tails) {
                t = static_cast<NodeBase*>(_head.get());
            }
            const NodeBase* head = static_cast<NodeBase*>(_head.get());
            for (size_t i : order) {
                // The same key as the last node's: the first stays. The
                // key is read from the node, as the element it was made
                // of is moved from (a set's key itself)
                if (tails[0] != head && !_comp(_key(tails[0]), Traits::key(items[i]))) {
                    continue;
                }
                unsigned h = _height();
                tracked_ptr<NodeBase> node = _make_node(h, std::move(items[i]));
                for (unsigned level = 0; level < h; ++level) {
                    _link(tails[level], level).store(node, std::memory_order_relaxed);
                    tails[level] = node.get();
                }
                // The node's links, relaxed, before its other holders go
                // (the local at this iteration's end, tails[0] at the next):
                // else the collector may find it in none (DESIGN 1377)
                std::atomic_thread_fence(std::memory_order_release);
            }
        }

        // The height of a new node: 1 with probability 3/4, one more with
        // a quarter of that, and so on (a xorshift64 of the thread's own),
        // and never more than one above the levels in use, as Java does
        // it, so that the top levels are not one node long
        SGCL_INLINE_HOT unsigned _height() noexcept {
            return _height(_top.load(std::memory_order_relaxed));
        }

        // The height against the levels in use as the caller saw them
        // (a search's `top`): no more than one above those, so that the
        // search's neighbours cover every level of the node but a new
        // top one; the levels in use are raised when the height is
        // above them
        unsigned _height(unsigned top) noexcept {
            uint64_t s = skip_list_rng;   // the thread's (thread_state.h): 0 before its first insertion
            if (s == 0) [[unlikely]] {
                s = skip_list_rng_first();
            }
            s ^= s << 13;
            s ^= s >> 7;
            s ^= s << 17;
            skip_list_rng = s;
            unsigned h = 1 + unsigned(std::countr_zero(s | (uint64_t(1) << 62))) / 2;
            if (h > top + 1) {
                h = top + 1;
            }
            unsigned used = _top.load(std::memory_order_relaxed);
            while (h > used && !_top.compare_exchange_weak(used, h, std::memory_order_relaxed)) {
            }
            return h;
        }

        // A node of height h, as a managed object of the type of that
        // height, built from the element's arguments
        template<size_t H = 1, class... A>
        SGCL_INLINE_HOT static tracked_ptr<NodeBase> _make_node(unsigned h, A&&... a) noexcept(std::is_nothrow_constructible_v<value_type, A...>) {
            if constexpr (H < MaxHeight) {
                if (h != H) {
                    return _make_node<H + 1>(h, std::forward<A>(a)...);
                }
            }
            return make_tracked<Node<H>>(std::forward<A>(a)...);
        }

        SGCL_INLINE_HOT static tracked_ptr<NodeBase> _make_marker(tracked_ptr<NodeBase> succ) noexcept {
            return make_tracked<NodeBase>(typename NodeBase::MarkerTag(), succ);
        }

        template<class K>
        size_type _erase_key(const K& key) noexcept {
            NodeBase* preds[MaxHeight];
            NodeBase* succs[MaxHeight];
            detail::os::escape(preds);
            detail::os::escape(succs);
            unsigned top;
            if (!_find(key, preds, succs, top)) {
                return 0;
            }
            tracked_ptr<NodeBase> node(succs[0]);
            if (!_mark(node)) {
                return 0;
            }
            if (node->height > top) [[unlikely]] {
                // The node rose above the levels the search saw: its
                // inserter raised them after the search began, and the
                // predecessors of the levels above were never found. A
                // search unlinks it; it loads the levels in use again,
                // which hold the node's height now (the node was reached
                // through the inserter's link, made after it raised them)
                _find(key, preds, succs, top);
                return 1;
            }
            // Unlinked with the predecessors of the search above, from
            // the top level down: at each, a compare-exchange from the
            // node to what its marker there leads to; the first that
            // fails (the predecessor erased or moved on) hands the rest
            // to a search, which unlinks every marked node it meets
            for (unsigned level = node->height; level-- > 0;) {
                NodeBase* expected = node.get();
                tracked_ptr<NodeBase> after = _link(node.get(), level).load(std::memory_order_acquire)->next.load(std::memory_order_acquire);   // the marker's next
                tracked_ptr<NodeBase> e(expected);
                if (!_link(preds[level], level).compare_exchange_strong(e, after, std::memory_order_acq_rel, std::memory_order_relaxed)) {
                    _find(key, preds, succs, top);
                    break;
                }
            }
            return 1;
        }

        // The node with the key, null when there is none; the node after
        // the key's place
        template<class K>
        SGCL_INLINE_HOT tracked_ptr<NodeBase> _find_node(const K& key) const noexcept {
            tracked_ptr<NodeBase> node = _search(key);
            return node && !_comp(key, _key(node.get())) ? node : tracked_ptr<NodeBase>();
        }

        template<class K>
        SGCL_INLINE_HOT tracked_ptr<NodeBase> _upper_node(const K& key) const noexcept {
            tracked_ptr<NodeBase> node = _search(key);
            if (node && !_comp(key, _key(node.get()))) {
                node = _next_live(node.get());
            }
            return node;
        }

        // The search of Herlihy and Shavit's contains: from the top level
        // in use, along each level while the keys are less than the one
        // sought, stepping over erased nodes (a marker after a node) and
        // unlinking none, down to the bottom list. Returns the first node
        // there whose key is not less than the one sought, null when there
        // is none. Lock-free, not wait-free: each link is read by the
        // atomic's load (core/detail/atomic_word.h: _load), which reads the
        // word again for as long as it changes between its two reads, so
        // a writer changing that very link holds the read up. Nothing of
        // the list is written; the load stores the thread's hazard
        // pointer, and each tracked_ptr it makes runs the barrier, which
        // may store the target's state and raise its page's flag.
        template<class K>
        tracked_ptr<NodeBase> _search(const K& key) const noexcept {
            unsigned top = _top.load(std::memory_order_acquire);
            tracked_ptr<NodeBase> pred(static_cast<NodeBase*>(_head.get()));
            tracked_ptr<NodeBase> curr;
            for (unsigned level = top; level-- > 0;) {
                curr = _link(pred.get(), level).load(std::memory_order_acquire);
                for (;;) {
                    if (curr && curr->marker) {   // pred is erased at this level: its marker leads on
                        curr = curr->next.load(std::memory_order_acquire);
                        continue;
                    }
                    if (!curr) {
                        break;
                    }
                    tracked_ptr<NodeBase> succ = _link(curr.get(), level).load(std::memory_order_acquire);
                    if (succ && succ->marker) {   // curr is erased: step over it
                        curr = succ->next.load(std::memory_order_acquire);
                        continue;
                    }
                    if (!_comp(_key(curr.get()), key)) {
                        break;
                    }
                    pred = curr;
                    curr = succ;
                }
            }
            return curr;
        }

        // The search of Herlihy and Shavit's find: the same walk, but an
        // erased node met on the way is unlinked from the level with a
        // compare-exchange on its predecessor's link (and the walk starts
        // over when that fails: the predecessor changed, or was erased
        // itself). Fills preds[i] and succs[i], the nodes between which the
        // key sits at level i, for every level in use; returns whether
        // succs[0] holds the key, and the levels in use in `top`. The
        // arrays are the caller's, in its frame: raw pointers the
        // conservative scan sees, each copied there from a tracked_ptr of
        // this frame that held the node when it was loaded.
        template<class K>
        bool _find(const K& key, NodeBase** preds, NodeBase** succs, unsigned& top) noexcept {
        retry:
            top = _top.load(std::memory_order_acquire);
            tracked_ptr<NodeBase> pred(static_cast<NodeBase*>(_head.get()));
            tracked_ptr<NodeBase> curr;
            for (unsigned level = top; level-- > 0;) {
                curr = _link(pred.get(), level).load(std::memory_order_acquire);
                for (;;) {
                    if (curr && curr->marker) {   // pred is erased at this level
                        goto retry;
                    }
                    if (!curr) {
                        break;
                    }
                    tracked_ptr<NodeBase> succ = _link(curr.get(), level).load(std::memory_order_acquire);
                    if (succ && succ->marker) {   // curr is erased at this level: unlink it
                        tracked_ptr<NodeBase> after = succ->next.load(std::memory_order_acquire);
                        if (!_link(pred.get(), level).compare_exchange_strong(curr, after, std::memory_order_acq_rel, std::memory_order_acquire)) {
                            goto retry;
                        }
                        curr = after;
                        continue;
                    }
                    if (!_comp(_key(curr.get()), key)) {
                        break;
                    }
                    pred = curr;
                    curr = succ;
                }
                preds[level] = pred.get();
                succs[level] = curr.get();
            }
            return curr && !_comp(key, _key(curr.get()));
        }

        // Links a node of height h whose element holds the key: into the
        // bottom list first, with the compare-exchange that makes it an
        // element of the map, then into each upper level, refreshing the
        // neighbours by a search when a compare-exchange fails; the node's
        // own link at a level is brought up to date under a
        // compare-exchange, which fails, and ends the linking, once the
        // node is erased there.
        pair<iterator, bool> _insert(tracked_ptr<NodeBase> node, unsigned h) noexcept {
            NodeBase* preds[MaxHeight];
            NodeBase* succs[MaxHeight];
            detail::os::escape(preds);
            detail::os::escape(succs);
            unsigned top;
            if (_find(_key(node.get()), preds, succs, top)) {
                return {iterator(tracked_ptr<NodeBase>(succs[0])), false};
            }
            return _link_node(node, h, preds, succs, top);
        }

        // Insertion of a key that may be there (try_emplace, the set's
        // insert): one search, and the node built by `make`, of the
        // height given, only when the key is absent, linked between the
        // neighbours that search found. The allocation sits between the
        // search and the link's compare-exchange: a neighbour changed
        // meanwhile fails the exchange and the search is done again, as
        // after any lost exchange. The height is drawn against the levels
        // the search saw, so that its neighbours cover every level of the
        // node but a new top one, where the head and null are the
        // neighbours; the levels in use are raised for a node that goes
        // in, never for a key found.
        template<class K, class Make>
        pair<iterator, bool> _insert_absent(const K& key, Make make) noexcept(noexcept(make(1u))) {
            NodeBase* preds[MaxHeight];
            NodeBase* succs[MaxHeight];
            detail::os::escape(preds);
            detail::os::escape(succs);
            unsigned top;
            if (_find(key, preds, succs, top)) {
                return {iterator(tracked_ptr<NodeBase>(succs[0])), false};
            }
            unsigned h = _height(top);
            if (h > top) {
                preds[top] = static_cast<NodeBase*>(_head.get());
                succs[top] = nullptr;
                top = h;
            }
            return _link_node(make(h), h, preds, succs, top);
        }

        // The insertion of one element given whole (insert): an argument
        // that carries the key as Traits reads it (the element, or for
        // the map a pair whose first is of the key type) goes through
        // the search first and is used only for an absent key; any other
        // is built into a node first, as by emplace, since the key is
        // known only once the element is
        template<class P>
        SGCL_INLINE_HOT pair<iterator, bool> _insert_value(P&& value) noexcept(std::is_nothrow_constructible_v<value_type, P&&>) {
            if constexpr (Traits::template carries_key<std::remove_cvref_t<P>>) {
                return _insert_absent(Traits::key(value), [&](unsigned h) { return _make_node(h, std::forward<P>(value)); });
            } else {
                return emplace(std::forward<P>(value));
            }
        }

        // The linking, from the neighbours a search found: the bottom
        // list first, with the compare-exchange that makes the node an
        // element (the search done again when it fails, and the key may
        // be there by then), then the upper levels
        pair<iterator, bool> _link_node(tracked_ptr<NodeBase> node, unsigned h, NodeBase** preds, NodeBase** succs, unsigned top) noexcept {
            const Key& key = _key(node.get());
            for (;;) {
                assert(top >= h);   // _height raised the levels in use to h
                for (unsigned i = 0; i < h; ++i) {
                    // rules-lint: ok a temporary from the raw succs[i], whose node the caller's search holds in succs[] on this frame throughout; the acq_rel compare-exchange below orders the links (DESIGN 1377)
                    _link(node.get(), i).store(tracked_ptr<NodeBase>(succs[i]), std::memory_order_relaxed);
                }
                tracked_ptr<NodeBase> expected(succs[0]);
                if (_link(preds[0], 0).compare_exchange_strong(expected, node, std::memory_order_acq_rel, std::memory_order_relaxed)) {
                    break;
                }
                if (_find(key, preds, succs, top)) {
                    return {iterator(tracked_ptr<NodeBase>(succs[0])), false};
                }
            }
            for (unsigned i = 1; i < h; ++i) {
                for (;;) {
                    tracked_ptr<NodeBase> expected(succs[i]);
                    if (_link(preds[i], i).compare_exchange_strong(expected, node, std::memory_order_acq_rel, std::memory_order_relaxed)) {
                        tracked_ptr<NodeBase> mine = _link(node.get(), i).load(std::memory_order_acquire);
                        if (mine && mine->marker) {   // erased meanwhile, and the eraser's search may have passed this level before the link: unlinked here, or the node stays reachable at this level (a search steps over it, only a mutating one unlinks) and holds its element
                            _find(key, preds, succs, top);
                            return {iterator(node), true};
                        }
                        break;
                    }
                    if (!_find(key, preds, succs, top) || succs[0] != node.get()) {   // erased meanwhile
                        return {iterator(node), true};
                    }
                    tracked_ptr<NodeBase> old = _link(node.get(), i).load(std::memory_order_acquire);
                    if (old && old->marker) {
                        return {iterator(node), true};
                    }
                    if (old.get() != succs[i] && !_link(node.get(), i).compare_exchange_strong(old, tracked_ptr<NodeBase>(succs[i]), std::memory_order_acq_rel, std::memory_order_relaxed)) {
                        return {iterator(node), true};
                    }
                }
            }
            return {iterator(node), true};
        }

        // Marks the node at each of its levels from the top down, the
        // bottom one last: the thread whose marker lands at the bottom has
        // erased the element, and unlinks the node with a search. Returns
        // false when another thread had marked the bottom first. The
        // node's own links stay: each marker holds what followed the node
        // at its level, so that a search standing on the node goes on
        // without a restart; whatever still holds the node (an iterator,
        // a reader's tracked_ptr) holds those successors too, and what
        // they hold once erased in turn (the bound: Iterator).
        bool _erase(tracked_ptr<NodeBase> node) noexcept {
            if (!_mark(node)) {
                return false;
            }
            NodeBase* preds[MaxHeight];
            NodeBase* succs[MaxHeight];
            detail::os::escape(preds);
            detail::os::escape(succs);
            unsigned top;
            _find(_key(node.get()), preds, succs, top);
            return true;
        }

        // The marking alone: true for the thread whose marker landed at
        // the bottom, which erased the element. Each level is marked by
        // a marker holding the node's successor there at that moment; the
        // node's links never change after (what a holder of the erased
        // node keeps: Iterator)
        bool _mark(const tracked_ptr<NodeBase>& node) noexcept {
            for (unsigned level = node->height; level-- > 1;) {
                tracked_ptr<NodeBase> succ = _link(node.get(), level).load(std::memory_order_acquire);
                while (!(succ && succ->marker)) {
                    if (_link(node.get(), level).compare_exchange_strong(succ, _make_marker(succ), std::memory_order_acq_rel, std::memory_order_acquire)) {
                        break;
                    }
                }
            }
            tracked_ptr<NodeBase> succ = node->next.load(std::memory_order_acquire);
            for (;;) {
                if (succ && succ->marker) {
                    return false;
                }
                if (node->next.compare_exchange_strong(succ, _make_marker(succ), std::memory_order_acq_rel, std::memory_order_acquire)) {
                    return true;
                }
            }
        }

        // For a walk that keeps an element across the program's code
        // (sgcl::detail::HeldAccess, DESIGN 1511): each element with a word
        // of its node, in key order, as an iteration finds them (weakly
        // consistent, running no code of the program); and whether a node
        // held so is still in the list: an erasure marks the node's bottom
        // link first (_mark), and the element lives on with its node, which
        // the word keeps (an element here dies with its node, by the
        // collector)
        template<class F>
        bool _sgcl_for_each_held(F&& f) const {
            for (tracked_ptr<NodeBase> node = _next_live(_head.get()); node; node = _next_live(node.get())) {
                if (!f(static_cast<const void*>(&_value(node.get())), tracked_ptr<const void>(node))) {
                    return false;
                }
            }
            return true;
        }

        static bool _sgcl_held_in(const SkipList&, const void* node) noexcept {
            tracked_ptr<NodeBase> succ = static_cast<const NodeBase*>(node)->next.load(std::memory_order_acquire);
            return !(succ && succ->marker);
        }

        static constexpr bool _sgcl_concurrent = true;

        friend struct sgcl::detail::HeldAccess;

        tracked_ptr<Head> _head;
        atomic<unsigned> _top = 1;   // the levels in use: a search starts at the top one
        [[no_unique_address]] Compare _comp;
    };
}
