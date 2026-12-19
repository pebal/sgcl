//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/slot.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/detail/anchor.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/held_access.h>
#include <sgcl/core/detail/nested_destroy.h>
#include <sgcl/core/detail/nothrow_function.h>
#include <sgcl/core/detail/transparent.h>
#include <sgcl/core/types.h>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::detail {
    // The red-black tree behind sgcl::sorted_map, set, multimap and multiset.
    //
    // Layout: a managed header node whose parent is the
    // root, left the leftmost and right the rightmost node, so that begin()
    // is O(1) and --end() is the maximum; the header is red and the root
    // black, which is how a decrement tells them apart. Links are tracked
    // pointers, so the whole tree hangs off the container's header pointer
    // and is traced from there. Everything else runs on raw pointers:
    // descents, the read-only lookups and the iterators, which hold one
    // raw node pointer and cost nothing to copy or advance (no write
    // barrier, no card check). That is sound because a linked node is
    // rooted by the tree, and an iterator to an erased element is invalid
    // exactly as in std. A node that is unlinked and then still touched
    // (its links cleared, its element destroyed, or handed to a node
    // handle) is held by a tracked_ptr on the mutator's stack for the
    // duration: a raw pointer may live only in a register, which the
    // collector does not see, and a concurrent cycle could sweep the node.
    // Elements live in a Slot and are destroyed at erase time; the node
    // memory is reclaimed by the collector later.
    //
    // The header is allocated on the first insertion, so an empty container
    // costs nothing and the default constructor cannot throw. Until then
    // begin() and end() are both null iterators (they compare equal, and
    // neither may be dereferenced or moved); an end() taken before the
    // first insertion does not compare equal to end() after it.

    struct RbNodeBase {
        tracked_ptr<RbNodeBase> parent;
        tracked_ptr<RbNodeBase> left;
        tracked_ptr<RbNodeBase> right;
        bool red;
    };

    // No destructor, for a node and for the header: the collector frees
    // them and runs nothing, in any order; the tree destroys the element
    // and nulls the links before it lets a node or the header go (slot.h)
    template<class V>
    struct RbNode : RbNodeBase {
        Slot<V> slot;

        ~RbNode() = delete;
    };

    struct RbHeader : RbNodeBase {
        ~RbHeader() = delete;
    };

    using RbPtr = tracked_ptr<RbNodeBase>;

    // The red-black tree algorithms (the header node's left and right are
    // the leftmost and rightmost nodes, its parent the root): the extremes
    // of a subtree, the in-order neighbours, the rotations, and the
    // rebalancing after an insertion and before an erase. The links are
    // tracked pointers, relinked with reset (one store with its barrier).
    inline RbNodeBase* rb_minimum(RbNodeBase* x) noexcept {
        while (x->left) {
            x = x->left.get();
        }
        return x;
    }

    inline RbNodeBase* rb_maximum(RbNodeBase* x) noexcept {
        while (x->right) {
            x = x->right.get();
        }
        return x;
    }

    // The in-order successor of x (of the maximum: the header). With a
    // right subtree, its smallest node; without one, the nearest ancestor
    // reached from its left side. The climb ends at the header when x is
    // the maximum: from the root, the step up lands on the header, whose
    // parent is the root again (the only node pair that are each other's
    // parent), or whose left is the root when the root is the minimum.
    inline RbNodeBase* rb_increment(RbNodeBase* x) noexcept {
        if (RbNodeBase* r = x->right.get()) {
            return rb_minimum(r);
        }
        for (;;) {
            RbNodeBase* up = x->parent.get();
            if (up->left.get() == x || up->parent.get() == x) {
                return up;
            }
            x = up;
        }
    }

    // The in-order predecessor of x; the header's is the maximum. The
    // header is the one red node whose grandparent is itself (the root's
    // parent is the header; the root is black). Otherwise the largest
    // node of the left subtree, or the nearest ancestor reached from its
    // right side (the minimum has none: decrementing begin() is undefined,
    // as in std).
    inline RbNodeBase* rb_decrement(RbNodeBase* x) noexcept {
        if (x->red && x->parent->parent.get() == x) {
            return x->right.get();
        }
        if (RbNodeBase* l = x->left.get()) {
            return rb_maximum(l);
        }
        for (;;) {
            RbNodeBase* up = x->parent.get();
            if (up->right.get() == x) {
                return up;
            }
            x = up;
        }
    }

    SGCL_API void rb_rotate_left(RbNodeBase* x, RbNodeBase* header) noexcept;

    SGCL_API void rb_rotate_right(RbNodeBase* x, RbNodeBase* header) noexcept;

    // Links x under p (left or right child) and restores the invariants.
    SGCL_API void rb_insert_and_rebalance(bool insert_left, RbNodeBase* x, RbNodeBase* p, RbNodeBase* header) noexcept;

    // Unlinks z from the tree and restores the invariants. z's own links
    // are left as they were; the caller clears them (a stale word pointing
    // at a dead node, on a conservatively scanned stack, must not retain
    // the nodes it once linked to) and destroys the element or hands the
    // node over to a node handle.
    SGCL_API void rb_rebalance_for_erase(RbNodeBase* z, RbNodeBase* header) noexcept;

    // One raw pointer: the node. Trivially copyable, so it may live anywhere
    // (in a std::vector, say), not only on the stack or in a managed
    // object; the node it points at is rooted by the tree for as long as
    // the element is in the container. Element iterators stay valid across
    // insertions, erasures of other elements, swaps and moves of the
    // container, because they follow the node.
    template<class V, bool Const>
    class RbIterator {
    public:
        using iterator_category = std::bidirectional_iterator_tag;
        using value_type = V;
        using difference_type = std::ptrdiff_t;
        using pointer = std::conditional_t<Const, const V*, V*>;
        using reference = std::conditional_t<Const, const V&, V&>;

        RbIterator() noexcept = default;

        SGCL_INLINE_HOT explicit RbIterator(RbNodeBase* node) noexcept
        : _node(node) {
        }

        template<bool C = Const, std::enable_if_t<C, int> = 0>
        SGCL_INLINE_HOT RbIterator(const RbIterator<V, false>& other) noexcept
        : _node(other._node) {
        }

        SGCL_INLINE_HOT reference operator*() const noexcept {
            return static_cast<RbNode<V>*>(_node)->slot.value;
        }

        SGCL_INLINE_HOT pointer operator->() const noexcept {
            return std::addressof(**this);
        }

        SGCL_INLINE_HOT RbIterator& operator++() noexcept {
            _node = rb_increment(_node);
            return *this;
        }

        SGCL_INLINE_HOT RbIterator operator++(int) noexcept {
            RbIterator tmp = *this;
            ++(*this);
            return tmp;
        }

        SGCL_INLINE_HOT RbIterator& operator--() noexcept {
            _node = rb_decrement(_node);
            return *this;
        }

        SGCL_INLINE_HOT RbIterator operator--(int) noexcept {
            RbIterator tmp = *this;
            --(*this);
            return tmp;
        }

    private:
        RbNodeBase* _node = nullptr;

        SGCL_INLINE_HOT friend bool operator==(const RbIterator& lhs, const RbIterator& rhs) noexcept {
            return lhs._node == rhs._node;
        }

        template<class, bool> friend class RbIterator;
        template<class> friend class RbTree;
    };

    // The node handle's part that does not depend on map/set: it owns one
    // unlinked node and destroys the element when it dies unused.
    template<class V>
    class NodeHandleBase {
    public:
        NodeHandleBase() noexcept = default;

        SGCL_INLINE_HOT NodeHandleBase(NodeHandleBase&& other) noexcept
        : _node(other._node) {
            other._node = nullptr;
        }

        SGCL_INLINE_HOT NodeHandleBase& operator=(NodeHandleBase&& other) noexcept {
            if (this != &other) {
                _destroy();
                _node = other._node;
                other._node = nullptr;
            }
            return *this;
        }

        SGCL_INLINE_HOT ~NodeHandleBase() {
            _destroy();
        }

        [[nodiscard]] SGCL_INLINE_HOT bool empty() const noexcept {
            return !_node;
        }

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _node != nullptr;
        }

    protected:
        SGCL_INLINE_HOT explicit NodeHandleBase(RbNodeBase* node) noexcept
        : _node(node) {
        }

        SGCL_INLINE_HOT V& _value() const noexcept {
            return static_cast<RbNode<V>*>(_node.get())->slot.value;
        }

        // The element destroyed with the handle, its owner. Also when the
        // handle dies in a sweep, inside a managed object nobody refers to
        // any more: its node is then garbage of the same sweep, but it has
        // no destroy function and its memory stays until the sweep's end
        // (slot.h), so nothing else destroys the element and nothing
        // touches the node meanwhile.
        SGCL_INLINE_HOT void _destroy() noexcept {
            if (auto n = _node.get()) {
                acquire_dying(n);
                static_cast<RbNode<V>*>(n)->slot.destroy();
            }
            _node = nullptr;
        }

        RbPtr _node;

        template<class> friend class RbTree;
    };

    template<class Key, class T>
    class MapNodeHandle
    : public NodeHandleBase<std::pair<const Key, T>> {
        using Base = NodeHandleBase<std::pair<const Key, T>>;

    public:
        using key_type = Key;
        using mapped_type = T;

        MapNodeHandle() noexcept = default;

        // Writable, as in std: the node is out of any tree, so its key may
        // change before it goes back in.
        SGCL_INLINE_HOT key_type& key() const noexcept {
            return const_cast<key_type&>(this->_value().first);
        }

        SGCL_INLINE_HOT mapped_type& mapped() const noexcept {
            return this->_value().second;
        }

        SGCL_INLINE_HOT void swap(MapNodeHandle& other) noexcept {
            this->_node.swap(other._node);
        }

        SGCL_INLINE_HOT friend void swap(MapNodeHandle& lhs, MapNodeHandle& rhs) noexcept {
            lhs.swap(rhs);
        }

    private:
        SGCL_INLINE_HOT explicit MapNodeHandle(RbNodeBase* node) noexcept
        : Base(node) {
        }

        template<class> friend class RbTree;
    };

    template<class Key>
    class SetNodeHandle
    : public NodeHandleBase<Key> {
        using Base = NodeHandleBase<Key>;

    public:
        using value_type = Key;

        SetNodeHandle() noexcept = default;

        SGCL_INLINE_HOT value_type& value() const noexcept {
            return this->_value();
        }

        SGCL_INLINE_HOT void swap(SetNodeHandle& other) noexcept {
            this->_node.swap(other._node);
        }

        SGCL_INLINE_HOT friend void swap(SetNodeHandle& lhs, SetNodeHandle& rhs) noexcept {
            lhs.swap(rhs);
        }

    private:
        SGCL_INLINE_HOT explicit SetNodeHandle(RbNodeBase* node) noexcept
        : Base(node) {
        }

        template<class> friend class RbTree;
    };

    template<class Iterator, class NodeType>
    struct InsertReturn {
        Iterator position;
        bool inserted;
        NodeType node;
    };

    template<class Key, class T, class Compare>
    class MapValueCompare {
    public:
        using value_type = std::pair<const Key, T>;

        SGCL_INLINE_HOT bool operator()(const value_type& lhs, const value_type& rhs) const noexcept {
            return comp(lhs.first, rhs.first);
        }

    protected:
        Compare comp;

        SGCL_INLINE_HOT MapValueCompare(Compare c) noexcept(std::is_nothrow_copy_constructible_v<Compare>)
        : comp(c) {
        }

        template<class> friend class RbTree;
    };

    template<class Key, class T, class Compare, bool Multi>
    struct MapTraits {
        using key_type = Key;
        using value_type = std::pair<const Key, T>;
        using key_compare = Compare;
        using value_compare = MapValueCompare<Key, T, Compare>;
        using node_type = MapNodeHandle<Key, T>;
        static constexpr bool multi = Multi;
        static constexpr bool const_iterators = false;

        template<class P>
        SGCL_INLINE_HOT static const auto& key(const P& p) noexcept {
            return p.first;
        }
    };

    template<class Key, class Compare, bool Multi>
    struct SetTraits {
        using key_type = Key;
        using value_type = Key;
        using key_compare = Compare;
        using value_compare = Compare;
        using node_type = SetNodeHandle<Key>;
        static constexpr bool multi = Multi;
        static constexpr bool const_iterators = true;

        template<class K>
        SGCL_INLINE_HOT static const K& key(const K& k) noexcept {
            return k;
        }
    };

    struct RbTreeCheck;

    template<class Traits>
    class RbTree {
    public:
        using key_type = typename Traits::key_type;
        using value_type = typename Traits::value_type;
        using key_compare = typename Traits::key_compare;
        using value_compare = typename Traits::value_compare;
        using size_type = size_t;
        using difference_type = ptrdiff_t;
        using reference = value_type&;
        using const_reference = const value_type&;
        using pointer = value_type*;
        using const_pointer = const value_type*;
        using const_iterator = RbIterator<value_type, true>;
        using iterator = std::conditional_t<Traits::const_iterators, const_iterator, RbIterator<value_type, false>>;
        using reverse_iterator = std::reverse_iterator<iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;
        using node_type = typename Traits::node_type;

    protected:
        static constexpr bool Multi = Traits::multi;   // equivalent keys allowed: sorted_multimap, sorted_multiset

        using NodeBase = RbNodeBase;
        using Node = RbNode<value_type>;
        using Ptr = RbPtr;
        using insert_return_type = InsertReturn<iterator, node_type>;
        using insert_result = std::conditional_t<Multi, iterator, std::pair<iterator, bool>>;
        using insert_result_node = std::conditional_t<Multi, iterator, insert_return_type>;

        // Where a new node goes: under parent, as its left or right child;
        // or nothing, because existing has an equivalent key (unique trees).
        struct InsertPos {
            // rules-lint: ok P1: a local of one insert or find; the node is linked in the tree, whose words hold it, until that call has used it (RULES 3.5)
            NodeBase* parent = nullptr;
            bool left = false;
            // rules-lint: ok P1: as parent, above
            NodeBase* existing = nullptr;
        };

    public:
        SGCL_INLINE_HOT RbTree() noexcept(std::is_nothrow_default_constructible_v<key_compare>)
        : _comp() {
        }

        SGCL_INLINE_HOT explicit RbTree(const key_compare& comp) noexcept(std::is_nothrow_copy_constructible_v<key_compare>)
        : _comp(comp) {
        }

        template<std::input_iterator InputIt> SGCL_INLINE_HOT RbTree(InputIt first, InputIt last, const key_compare& comp = key_compare()) : _comp(comp) { _guarded_insert(std::move(first), std::move(last)); }

        // From a range of the elements or of what they are made of (pairs
        // of other types, tuples of two for a map: views::zip), as C++23's
        // from_range, its one form (DESIGN 1021); the end may be a sentinel
        template<ElementRange<value_type> R> SGCL_INLINE_HOT RbTree(from_range_t, R&& r, const key_compare& comp = key_compare()) : _comp(comp) { _guarded_insert(std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT RbTree(std::initializer_list<value_type> ilist, const key_compare& comp = key_compare())
        : RbTree(ilist.begin(), ilist.end(), comp) {
        }

        SGCL_INLINE_HOT RbTree(const RbTree& other)
        : _comp(other._comp) {
            _copy_from(other);
        }

        SGCL_INLINE_HOT RbTree(RbTree&& other) noexcept(std::is_nothrow_move_constructible_v<key_compare>)
        : _header(other._header)
        , _size(other._size)
        , _comp(std::move(other._comp)) {
            other._header = nullptr;
            other._size = 0;
        }

        // The elements die here, wherever the tree dies: on a stack, or in a
        // sweep inside a managed object. Then its nodes and its header may
        // be garbage of the same sweep: they have no destroy function, so
        // the sweep runs nothing on them, and their memory stays as it is
        // until the sweep's end (no slot is issued again before:
        // collector.cpp, the bitmaps rebuilt after the sweep); the walk
        // stores no barrier there (_destroy_subtree)
        SGCL_INLINE_HOT ~RbTree() {
            static_assert(NoDestroyFunction<Node> && NoDestroyFunction<RbHeader>, "a node and the header of a tree have no destructor (slot.h)");
            if (_header) {
                _destroy_elements();
                _drop_header();
            }
        }

        SGCL_INLINE_HOT RbTree& operator=(const RbTree& other) {
            if (this != &other) {
                key_compare comp = other._comp;
                clear();
                _comp = std::move(comp);
                _copy_from(other);
            }
            return *this;
        }

        RbTree& operator=(RbTree&& other) noexcept(std::is_nothrow_move_assignable_v<key_compare>) {
            if (this != &other) {
                if (_header) {
                    _destroy_elements();
                    _drop_header();
                }
                _header = other._header;
                _size = other._size;
                _comp = std::move(other._comp);
                other._header = nullptr;
                other._size = 0;
            }
            return *this;
        }

        SGCL_INLINE_HOT RbTree& operator=(std::initializer_list<value_type> ilist) {
            clear();
            insert(ilist.begin(), ilist.end());
            return *this;
        }

        SGCL_INLINE_HOT key_compare key_comp() const noexcept(std::is_nothrow_copy_constructible_v<key_compare>) {
            return _comp;
        }

        SGCL_INLINE_HOT value_compare value_comp() const noexcept(std::is_nothrow_copy_constructible_v<key_compare>) {
            return value_compare(_comp);
        }

        SGCL_INLINE_HOT iterator begin() noexcept {
            return iterator(_leftmost());
        }

        SGCL_INLINE_HOT const_iterator begin() const noexcept {
            return const_iterator(_leftmost());
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept {
            return begin();
        }

        SGCL_INLINE_HOT iterator end() noexcept {
            return iterator(_hdr());
        }

        SGCL_INLINE_HOT const_iterator end() const noexcept {
            return const_iterator(_hdr());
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

        [[nodiscard]] SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT size_type max_size() const noexcept {
            return std::numeric_limits<difference_type>::max();
        }

        // In a sweep (a clear in the destructor of a dying object) the
        // header may be dying too: it is let go of, not relinked
        void clear() noexcept {
            if (_header) {
                _destroy_elements();
                if (sweeping) [[unlikely]] {
                    _drop_header();
                    _size = 0;
                    return;
                }
                NodeBase* h = _hdr();
                h->parent = nullptr;
                h->left = _header;
                h->right = _header;
                _size = 0;
            }
        }

        SGCL_INLINE_HOT insert_result insert(const value_type& value) noexcept(std::is_nothrow_copy_constructible_v<value_type>) {
            return _insert(value);
        }

        SGCL_INLINE_HOT insert_result insert(value_type&& value) noexcept(std::is_nothrow_move_constructible_v<value_type>) {
            return _insert(std::move(value));
        }

        SGCL_INLINE_HOT iterator insert(const_iterator hint, const value_type& value) noexcept(std::is_nothrow_copy_constructible_v<value_type>) {
            return _insert_hint(hint._node, value);
        }

        SGCL_INLINE_HOT iterator insert(const_iterator hint, value_type&& value) noexcept(std::is_nothrow_move_constructible_v<value_type>) {
            return _insert_hint(hint._node, std::move(value));
        }

        // One by one with end() as the hint. An element of the value type
        // is compared as it is and copied into its node once its place is
        // known; a range of another type (string_views for string keys,
        // pairs of a key and a value for a map) is converted once per
        // element, into the node first, and the node's key compared, as
        // emplace_hint does: the source may not be comparable with the
        // keys at all, and where it is, a conversion per comparison would
        // build a temporary key each time.
        template<std::input_iterator InputIt> SGCL_INLINE_HOT void insert(InputIt first, InputIt last) { _insert_range(std::move(first), std::move(last)); }

        template<ElementRange<value_type> R> SGCL_INLINE_HOT void insert_range(R&& r) { _insert_range(std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT void insert(std::initializer_list<value_type> ilist) {
            insert(ilist.begin(), ilist.end());
        }

        // Unique trees: {position, inserted, node}; the handle keeps the
        // node when an equivalent key is already there.
        insert_result_node insert(node_type&& nh) noexcept {
            if constexpr (Multi) {
                if (nh.empty()) {
                    return end();
                }
                _ensure_header();
                NodeBase* n = nh._node.get();
                InsertPos pos = _equal_pos(_key(n));
                _link(pos, n);
                nh._node = nullptr;
                return iterator(n);
            } else {
                insert_return_type result{end(), false, node_type()};
                if (nh.empty()) {
                    return result;
                }
                _ensure_header();
                NodeBase* n = nh._node.get();
                InsertPos pos = _unique_pos(_key(n));
                if (pos.existing) {
                    result.position = iterator(pos.existing);
                    result.node = std::move(nh);
                    return result;
                }
                _link(pos, n);
                nh._node = nullptr;
                result.position = iterator(n);
                result.inserted = true;
                return result;
            }
        }

        iterator insert(const_iterator hint, node_type&& nh) noexcept {
            if (nh.empty()) {
                return end();
            }
            _ensure_header();
            NodeBase* n = nh._node.get();
            InsertPos pos = _hint_pos(hint._node, _key(n));
            if (pos.existing) {
                return iterator(pos.existing);
            }
            _link(pos, n);
            nh._node = nullptr;
            return iterator(n);
        }

        // The element is built before its place is known, as in std; the
        // comparator is noexcept, so only that construction may throw.
        template<class... A>
        insert_result emplace(A&&... a) noexcept(std::is_nothrow_constructible_v<value_type, A&&...>) {
            _ensure_header();
            Ptr n = make_tracked<Node>();
            Node* node = _node(n.get());
            node->slot.construct(std::forward<A>(a)...);
            InsertPos pos = _pos(_key(n.get()));
            if constexpr (!Multi) {
                if (pos.existing) {
                    node->slot.destroy();
                    return {iterator(pos.existing), false};
                }
            }
            _link(pos, n.get());
            return _result(iterator(n.get()), true);
        }

        template<class... A>
        SGCL_INLINE_HOT iterator emplace_hint(const_iterator hint, A&&... a) noexcept(std::is_nothrow_constructible_v<value_type, A&&...>) {
            _ensure_header();
            return _emplace_hint(hint._node, std::forward<A>(a)...);
        }

        // The node is held by _erase_node while it is unlinked and cleared;
        // next stays linked, so the tree roots it.
        SGCL_INLINE_HOT iterator erase(const_iterator pos) noexcept {
            NodeBase* n = pos._node;
            NodeBase* next = rb_increment(n);
            _erase_node(n);
            return iterator(next);
        }

        SGCL_INLINE_HOT iterator erase(iterator pos) noexcept requires (!std::is_same_v<iterator, const_iterator>) {
            return erase(const_iterator(pos));
        }

        iterator erase(const_iterator first, const_iterator last) noexcept {
            if (first == begin() && last == end()) {
                clear();
            } else {
                while (first != last) {
                    first = erase(first);
                }
            }
            return iterator(last._node);
        }

        SGCL_INLINE_HOT size_type erase(const key_type& key) noexcept {
            return _erase_key(key);
        }

        // By a key of another type, where the comparator is transparent, as
        // the lookups (C++23's); an iterator is never taken for a key
        template<class K> requires TransparentCompare<key_compare>
            && (!std::is_convertible_v<K&&, iterator>) && (!std::is_convertible_v<K&&, const_iterator>)
        SGCL_INLINE_HOT size_type erase(K&& key) noexcept(_nothrow_compare<std::remove_cvref_t<K>>()) {
            return _erase_key(key);
        }

        SGCL_INLINE_HOT void swap(RbTree& other) noexcept(std::is_nothrow_swappable_v<key_compare>) {
            _header.swap(other._header);
            std::swap(_size, other._size);
            using std::swap;
            swap(_comp, other._comp);
        }

        node_type extract(const_iterator pos) noexcept {
            NodeBase* n = pos._node;
            Anchor keep(n);   // rooted from the unlinking until the handle holds it
            rb_rebalance_for_erase(n, _hdr());
            _unlink(n);
            --_size;
            return node_type(n);
        }

        SGCL_INLINE_HOT node_type extract(iterator pos) noexcept requires (!std::is_same_v<iterator, const_iterator>) {
            return extract(const_iterator(pos));
        }

        SGCL_INLINE_HOT node_type extract(const key_type& key) noexcept {
            return _extract_key(key);
        }

        template<class K> requires TransparentCompare<key_compare>
            && (!std::is_convertible_v<K&&, iterator>) && (!std::is_convertible_v<K&&, const_iterator>)
        SGCL_INLINE_HOT node_type extract(K&& key) noexcept(_nothrow_compare<std::remove_cvref_t<K>>()) {
            return _extract_key(key);
        }

        // Relinks the source's nodes whose keys fit (all of them, for a
        // multi tree); the rest stay in the source.
        template<class Traits2>
        void merge(RbTree<Traits2>& source) noexcept requires (std::is_same_v<typename Traits2::key_type, key_type> && std::is_same_v<typename Traits2::value_type, value_type>) {
            if constexpr (std::is_same_v<Traits2, Traits>) {
                if (this == &source) {
                    return;
                }
            }
            if (source.empty()) {
                return;
            }
            _ensure_header();
            Ptr hold;   // roots the node between the trees; next stays linked in the source
            NodeBase* n = source._leftmost();
            while (n != source._hdr()) {
                NodeBase* next = rb_increment(n);
                InsertPos pos = _pos(_key(n));
                if (!pos.existing) {
                    hold.reset(n);
                    rb_rebalance_for_erase(n, source._hdr());
                    --source._size;
                    _link(pos, n);
                }
                n = next;
            }
        }

        template<class Traits2>
        SGCL_INLINE_HOT void merge(RbTree<Traits2>&& source) noexcept requires (std::is_same_v<typename Traits2::key_type, key_type> && std::is_same_v<typename Traits2::value_type, value_type>) {
            merge(source);
        }

        SGCL_INLINE_HOT size_type count(const key_type& key) const noexcept {
            return _count(key);
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT size_type count(const K& key) const noexcept(_nothrow_compare<K>()) {
            return _count(key);
        }

        SGCL_INLINE_HOT iterator find(const key_type& key) noexcept {
            return iterator(_find(key));
        }

        SGCL_INLINE_HOT const_iterator find(const key_type& key) const noexcept {
            return const_iterator(_find(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT iterator find(const K& key) noexcept(_nothrow_compare<K>()) {
            return iterator(_find(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT const_iterator find(const K& key) const noexcept(_nothrow_compare<K>()) {
            return const_iterator(_find(key));
        }

        SGCL_INLINE_HOT bool contains(const key_type& key) const noexcept {
            return _header && _find(key) != _hdr();
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT bool contains(const K& key) const noexcept(_nothrow_compare<K>()) {
            return _header && _find(key) != _hdr();
        }

        SGCL_INLINE_HOT std::pair<iterator, iterator> equal_range(const key_type& key) noexcept {
            auto [first, last] = _equal_range(key);
            return {iterator(first), iterator(last)};
        }

        SGCL_INLINE_HOT std::pair<const_iterator, const_iterator> equal_range(const key_type& key) const noexcept {
            auto [first, last] = _equal_range(key);
            return {const_iterator(first), const_iterator(last)};
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT std::pair<iterator, iterator> equal_range(const K& key) noexcept(_nothrow_compare<K>()) {
            auto [first, last] = _equal_range(key);
            return {iterator(first), iterator(last)};
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT std::pair<const_iterator, const_iterator> equal_range(const K& key) const noexcept(_nothrow_compare<K>()) {
            auto [first, last] = _equal_range(key);
            return {const_iterator(first), const_iterator(last)};
        }

        SGCL_INLINE_HOT iterator lower_bound(const key_type& key) noexcept {
            return iterator(_lower_bound(key));
        }

        SGCL_INLINE_HOT const_iterator lower_bound(const key_type& key) const noexcept {
            return const_iterator(_lower_bound(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT iterator lower_bound(const K& key) noexcept(_nothrow_compare<K>()) {
            return iterator(_lower_bound(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT const_iterator lower_bound(const K& key) const noexcept(_nothrow_compare<K>()) {
            return const_iterator(_lower_bound(key));
        }

        SGCL_INLINE_HOT iterator upper_bound(const key_type& key) noexcept {
            return iterator(_upper_bound(key));
        }

        SGCL_INLINE_HOT const_iterator upper_bound(const key_type& key) const noexcept {
            return const_iterator(_upper_bound(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT iterator upper_bound(const K& key) noexcept(_nothrow_compare<K>()) {
            return iterator(_upper_bound(key));
        }

        template<class K> requires TransparentCompare<key_compare>
        SGCL_INLINE_HOT const_iterator upper_bound(const K& key) const noexcept(_nothrow_compare<K>()) {
            return const_iterator(_upper_bound(key));
        }

    private:
        // The red-black invariants, the header links, the parent links, the
        // order and the size; for the tests (RbTreeCheck)
        friend struct RbTreeCheck;

        // For a walk that keeps an element across the program's code
        // (HeldAccess, DESIGN 1511): each element with a word of its node,
        // in key order, in one iteration that runs no code of the program;
        // and whether a node held so is linked: an erase nulls its links
        // before it destroys the element (_unlink), a linked node always has
        // a parent (the root's is the header)
        template<class F>
        bool _sgcl_for_each_held(F&& f) const {
            if (!_header) {
                return true;
            }
            NodeBase* h = _hdr();
            for (NodeBase* n = h->left.get(); n != h; n = rb_increment(n)) {
                if (!f(static_cast<const void*>(std::addressof(_node(n)->slot.value)), tracked_ptr<const void>(static_cast<const void*>(n)))) {
                    return false;
                }
            }
            return true;
        }

        SGCL_INLINE_HOT static bool _sgcl_held_in(const RbTree&, const void* node) noexcept {
            return static_cast<const NodeBase*>(node)->parent.get() != nullptr;
        }

        friend struct HeldAccess;

        bool _check() const {
            if (!_header) {
                return _size == 0;
            }
            NodeBase* h = _hdr();
            NodeBase* root = _root();
            if (!h->red) {
                return false;
            }
            if (!root) {
                return _size == 0 && h->left.get() == h && h->right.get() == h;
            }
            if (root->red || root->parent.get() != h) {
                return false;
            }
            if (h->left.get() != rb_minimum(root) || h->right.get() != rb_maximum(root)) {
                return false;
            }
            int expected = -1;
            size_t count = 0;
            if (!_check_subtree(root, 0, expected, count) || count != _size) {
                return false;
            }
            NodeBase* prev = nullptr;
            size_t walked = 0;
            for (NodeBase* n = h->left.get(); n != h; n = rb_increment(n)) {
                ++walked;
                if (prev) {
                    if (_comp(_key(n), _key(prev))) {
                        return false;
                    }
                    if constexpr (!Multi) {
                        if (!_comp(_key(prev), _key(n))) {
                            return false;
                        }
                    }
                    if (rb_decrement(n) != prev) {
                        return false;
                    }
                }
                prev = n;
            }
            return walked == _size && prev == h->right.get() && rb_decrement(h) == prev;
        }

    protected:
        tracked_ptr<NodeBase> _header;   // the root of the container
        size_t _size = 0;
        [[no_unique_address]] key_compare _comp;

        // A comparison with K: the comparator is required noexcept for the
        // key type (the containers' static_asserts); a transparent one with
        // another type is as noexcept as its calls with it
        template<class K>
        SGCL_INLINE_HOT static constexpr bool _nothrow_compare() noexcept {
            if constexpr(std::is_same_v<K, key_type>) {
                return true;
            } else {
                return nothrow_function_object<const key_compare, const K&, const key_type&> && nothrow_function_object<const key_compare, const key_type&, const K&>;
            }
        }

        SGCL_INLINE_HOT NodeBase* _hdr() const noexcept {
            return _header.get();
        }

        SGCL_INLINE_HOT NodeBase* _root() const noexcept {
            return _hdr()->parent.get();
        }

        SGCL_INLINE_HOT NodeBase* _leftmost() const noexcept {
            return _header ? _hdr()->left.get() : nullptr;
        }

        SGCL_INLINE_HOT NodeBase* _rightmost() const noexcept {
            return _header ? _hdr()->right.get() : nullptr;
        }

        SGCL_INLINE_HOT static Node* _node(NodeBase* n) noexcept {
            return static_cast<Node*>(n);
        }

        // The node an iterator stands on, and the key of a node
        SGCL_INLINE_HOT static NodeBase* _raw(const const_iterator& it) noexcept {
            return it._node;
        }

        SGCL_INLINE_HOT static const key_type& _key(NodeBase* n) noexcept {
            return Traits::key(_node(n)->slot.value);
        }

        // The header node, made on the first insertion (an empty tree
        // holds nothing): red, so that it is never taken for a black node
        // by the rebalancing, its extremes itself
        SGCL_INLINE_HOT void _ensure_header() noexcept {
            if (!_header) {
                _header = make_tracked<RbHeader>();
                NodeBase* h = _hdr();
                h->red = true;
                h->left = _header;
                h->right = _header;
            }
        }

        // What insert returns: the iterator alone (a multi tree), or with
        // whether the node was inserted
        SGCL_INLINE_HOT static insert_result _result(iterator it, bool inserted) noexcept {
            if constexpr (Multi) {
                return it;
            } else {
                return {it, inserted};
            }
        }

        // The range forms of insert (insert, insert_range); the end may be
        // a sentinel. A tuple-like of two other than a pair (views::zip)
        // gives a map's element its two parts
        template<class It, class S>
        void _insert_range(It first, S last) {
            if (first == last) {
                return;
            }
            _ensure_header();
            for (; first != last; ++first) {
                if constexpr (std::is_same_v<std::remove_cvref_t<std::iter_reference_t<It>>, value_type>) {
                    _insert_hint(_hdr(), *first);
                } else if constexpr (IsStdPair<value_type> && OtherPairLike<std::iter_reference_t<It>>) {
                    using std::get;
                    std::iter_reference_t<It> e = *first;
                    _emplace_hint(_hdr(), get<0>(std::forward<std::iter_reference_t<It>>(e)), get<1>(std::forward<std::iter_reference_t<It>>(e)));
                } else {
                    _emplace_hint(_hdr(), *first);
                }
            }
        }

        // A range inserted into a fresh tree; the tree emptied if any
        // insertion throws (the constructors from a range)
        template<class It, class S>
        void _guarded_insert(It first, S last) {
            try {
                _insert_range(std::move(first), std::move(last));
            }
            catch (...) {
                _empty_after_throw();
                throw;
            }
        }

        // The elements destroyed and the header let go of with its links
        // nulled, not relinked to itself as clear() does: a constructor
        // that throws runs no destructor, and the header has none either:
        // of a node with no destructor the container that lets it go nulls
        // the pointer words, since the collector may read them while the
        // slot's next object is made (maker.h, _init, with the one word it
        // names that is left). A copy assignment that throws leaves the tree
        // empty without a header, as a default-constructed one
        void _empty_after_throw() noexcept {
            if (_header) {
                _destroy_elements();
                _drop_header();
            }
            _size = 0;
        }

        // The elements of `other`, shape for shape: a copy of `other`'s
        // tree, node for node with its colour and its three links, with
        // no comparison and no rebalancing (the copy has the same header
        // extremes and the same root). A throwing element copy leaves
        // the nodes made so far linked from the header, and the tree is
        // emptied (the copy constructor and copy assignment).
        void _copy_from(const RbTree& other) {
            if (other.empty()) {
                return;
            }
            try {
                _ensure_header();
                NodeBase* h = _hdr();
                _copy_subtree(other._root(), h, h->parent);
                h->left.reset(rb_minimum(h->parent.get()));
                h->right.reset(rb_maximum(h->parent.get()));
                _size = other._size;
            }
            catch (...) {
                _empty_after_throw();
                throw;
            }
        }

        // The subtree at x copied under p, hung from `link` (p's left or
        // right, or the header's parent for the root). Recursion on the
        // right subtree only, the left a loop, as _destroy_subtree walks.
        // A node is linked from its parent before the next is made, so
        // that the new tree roots it from its header; its own children
        // are null from the page.
        void _copy_subtree(const NodeBase* x, NodeBase* p, Ptr& link) {
            Ptr* at = &link;
            while (x) {
                auto n = make_tracked<Node>();   // rooted by its state (UniqueLock) and by this frame until it is linked
                Node* node = n.get();
                node->slot.construct(static_cast<const Node*>(x)->slot.value);
                node->red = x->red;
                node->parent.reset(p);
                *at = std::move(n);   // released from its unique_ptr into the tree
                _copy_subtree(x->right.get(), node, node->right);
                x = x->left.get();
                p = node;
                at = &node->left;
            }
        }

        // Every element destroyed and every node unlinked, the header kept
        // (not _size: a copy that threw has nodes linked and _size still
        // 0). An element that holds a container destroys it inside this
        // call: past the nesting depth the nodes go to the thread's work
        // list by the root (nested_destroy.h); on a sweeping thread too,
        // the root moved without the barrier, which would store a state on
        // a dying slot
        void _destroy_elements() noexcept {
            if constexpr(DestroysNested<value_type>) {
                if (_hdr()->parent) {
                    destroy_nested<Ptr, &RbTree::_destroy_detached>(
                        [this]() noexcept { _destroy_subtree(_root()); },
                        [this](Ptr& to) noexcept { to = _hdr()->parent; },
                        [this](Ptr& to) noexcept { to.store(_hdr()->parent, barrier::off); });
                }
            } else {
                _destroy_subtree(_root());
            }
        }

        // The header let go of, its links nulled first: it has no
        // destructor to null them, and the next object of its type is
        // made on its slot without zeroing (maker.h: _init)
        void _drop_header() noexcept {
            NodeBase* h = _hdr();
            h->parent = nullptr;
            h->left = nullptr;
            h->right = nullptr;
            _header = nullptr;
        }

        // Recursion on the right subtree only: bounded by the height. The
        // tree stays linked from the header while it runs, so every node
        // is rooted until its turn. The left child is anchored before its
        // parent is unlinked: the element's destructor runs between the
        // two, user code that may allocate and take long, and a raw
        // pointer may sit in a register the conservative scan does not
        // see. On a sweeping thread the nodes may be garbage of this
        // sweep: no anchor (a state stored on a dying slot), no barrier,
        // nothing running concurrently on a node (it has no destroy
        // function).
        static void _destroy_subtree(NodeBase* first) noexcept {
            if (!first) {
                return;
            }
            if (sweeping) [[unlikely]] {
                for (auto x = first; x;) {
                    acquire_dying(x);
                    _destroy_subtree(x->right.get());
                    auto y = x->left.get();
                    _unlink(x);
                    _node(x)->slot.destroy();
                    x = y;
                }
                return;
            }
            Anchor keep(first);   // rooted here once its parent lets go
            Anchor next(nullptr);
            auto x = first;
            while (x) {
                _destroy_subtree(x->right.get());
                auto y = x->left.get();
                next.reset(y);   // rooted by x until here
                _unlink(x);
                _node(x)->slot.destroy();
                keep.reset(y);   // the dead x let go
                x = y;
            }
        }

        // The elements of a tree handed to the work list by its root
        static void _destroy_detached(Ptr& root) noexcept {
            _destroy_subtree(root.get());
        }

        // The links of a node taken out nulled: a dead node holds nothing
        SGCL_INLINE_HOT static void _unlink(NodeBase* n) noexcept {
            n->parent = nullptr;
            n->left = nullptr;
            n->right = nullptr;
        }

        // One node out of the tree and its element destroyed; the node
        // itself is the collector's
        SGCL_INLINE_HOT void _erase_node(NodeBase* n) noexcept {
            Anchor keep(n);   // rooted while unlinked and cleared
            rb_rebalance_for_erase(n, _hdr());
            _unlink(n);
            _node(n)->slot.destroy();
            --_size;
        }

        // A new node at its position
        SGCL_INLINE_HOT void _link(const InsertPos& pos, NodeBase* n) noexcept {
            rb_insert_and_rebalance(pos.left, n, pos.parent, _hdr());
            ++_size;
        }

        // A new node for the value built from a, linked at pos.
        template<class... A>
        iterator _insert_at(const InsertPos& pos, A&&... a) noexcept(std::is_nothrow_constructible_v<value_type, A&&...>) {
            auto n = make_tracked<Node>();   // rooted by its state (UniqueLock) and by this frame until it is linked
            _node(n.get())->slot.construct(std::forward<A>(a)...);
            // shared from here: out of the unique state before the links to
            // the node are stored (reset() refuses a unique object), the
            // released state once they are, as a tracked_ptr's assignment
            // from a unique_ptr does it (page.h: set_state_releasing)
            auto release = Page::set_state_releasing(n.get());
            _link(pos, n.get());
            Page::set_state_released(release);
            return iterator(n.release());
        }

        // The insertions behind insert and emplace: the position found for
        // the key (with the hint tried first, for the hinted forms), a node
        // made and linked unless an equivalent key exists in a unique tree
        template<class Arg>
        SGCL_INLINE_HOT insert_result _insert(Arg&& value) noexcept(std::is_nothrow_constructible_v<value_type, Arg&&>) {
            _ensure_header();
            InsertPos pos = _pos(Traits::key(value));
            if constexpr (!Multi) {
                if (pos.existing) {
                    return {iterator(pos.existing), false};
                }
            }
            return _result(_insert_at(pos, std::forward<Arg>(value)), true);
        }

        template<class Arg>
        SGCL_INLINE_HOT iterator _insert_hint(NodeBase* hint, Arg&& value) noexcept(std::is_nothrow_constructible_v<value_type, Arg&&>) {
            _ensure_header();
            InsertPos pos = _hint_pos(hint, Traits::key(value));
            if (pos.existing) {
                return iterator(pos.existing);
            }
            return _insert_at(pos, std::forward<Arg>(value));
        }

        // The element built from a... before its place is known, as in
        // std; an equivalent key found destroys it again (emplace_hint,
        // and the range forms of insert for a range of another type). The
        // header exists.
        template<class... A>
        iterator _emplace_hint(NodeBase* hint, A&&... a) noexcept(std::is_nothrow_constructible_v<value_type, A&&...>) {
            Ptr n = make_tracked<Node>();
            Node* node = _node(n.get());
            node->slot.construct(std::forward<A>(a)...);
            InsertPos pos = _hint_pos(hint, _key(n.get()));
            if (pos.existing) {
                node->slot.destroy();
                return iterator(pos.existing);
            }
            _link(pos, n.get());
            return iterator(n.get());
        }

        // Every element equivalent to the key (a unique tree: the one)
        template<class K>
        size_type _erase_key(const K& key) noexcept(_nothrow_compare<K>()) {
            if (!_header) {
                return 0;
            }
            if constexpr (Multi) {
                auto [first, last] = _equal_range(key);
                size_type old_size = _size;
                erase(const_iterator(first), const_iterator(last));
                return old_size - _size;
            } else {
                NodeBase* n = _find(key);
                if (n == _hdr()) {
                    return 0;
                }
                _erase_node(n);
                return 1;
            }
        }

        // The first element equivalent to the key, as find gives it
        template<class K>
        SGCL_INLINE_HOT node_type _extract_key(const K& key) noexcept(_nothrow_compare<K>()) {
            if (!_header) {
                return node_type();
            }
            NodeBase* n = _find(key);
            if (n == _hdr()) {
                return node_type();
            }
            return extract(const_iterator(n));
        }

        template<class K>
        SGCL_INLINE_HOT InsertPos _pos(const K& key) const noexcept(_nothrow_compare<K>()) {
            if constexpr (Multi) {
                return _equal_pos(key);
            } else {
                return _unique_pos(key);
            }
        }

        template<class K>
        SGCL_INLINE_HOT InsertPos _hint_pos(NodeBase* hint, const K& key) const noexcept(_nothrow_compare<K>()) {
            if constexpr (Multi) {
                return _equal_hint_pos(hint, key);
            } else {
                return _unique_hint_pos(hint, key);
            }
        }

        // The positions, as the standard library's tree finds them: for a
        // unique key the node with an equivalent key if there is one, else
        // the leaf to hang the new node from; for a multi tree after the
        // last equivalent key (_equal_lower_pos: before the first); with a
        // hint, the hint's neighbourhood checked before a search
        template<class K>
        InsertPos _unique_pos(const K& key) const noexcept(_nothrow_compare<K>()) {
            NodeBase* x = _root();
            NodeBase* y = _hdr();
            bool comp = true;
            while (x) {
                y = x;
                auto l = x->left.get();   // both children before the compare: a select, not a branch
                auto r = x->right.get();
                comp = _comp(key, _key(x));
                x = comp ? l : r;
            }
            NodeBase* j = y;
            if (comp) {
                if (j == _hdr()->left.get()) {
                    return {y, true, nullptr};
                }
                j = rb_decrement(j);
            }
            if (_comp(_key(j), key)) {
                return {y, comp, nullptr};
            }
            return {nullptr, false, j};
        }

        // Equivalent keys go after the ones already there.
        template<class K>
        InsertPos _equal_pos(const K& key) const noexcept(_nothrow_compare<K>()) {
            NodeBase* x = _root();
            NodeBase* y = _hdr();
            bool left = true;
            while (x) {
                y = x;
                auto l = x->left.get();
                auto r = x->right.get();
                left = _comp(key, _key(x));
                x = left ? l : r;
            }
            return {y, left, nullptr};
        }

        template<class K>
        InsertPos _equal_lower_pos(const K& key) const noexcept(_nothrow_compare<K>()) {
            NodeBase* x = _root();
            NodeBase* y = _hdr();
            bool left = true;
            while (x) {
                y = x;
                auto l = x->left.get();
                auto r = x->right.get();
                left = !_comp(_key(x), key);
                x = left ? l : r;
            }
            return {y, left, nullptr};
        }

        // A hint is used when the key belongs right before it; an append
        // in sorted order at end() costs one comparison.
        template<class K>
        InsertPos _unique_hint_pos(NodeBase* pos, const K& key) const noexcept(_nothrow_compare<K>()) {
            if (!pos || pos == _hdr()) {
                if (_size > 0 && _comp(_key(_rightmost()), key)) {
                    return {_rightmost(), false, nullptr};
                }
                return _unique_pos(key);
            } else if (_comp(key, _key(pos))) {
                if (pos == _leftmost()) {
                    return {pos, true, nullptr};
                }
                NodeBase* before = rb_decrement(pos);
                if (_comp(_key(before), key)) {
                    if (!before->right) {
                        return {before, false, nullptr};
                    }
                    return {pos, true, nullptr};
                }
                return _unique_pos(key);
            } else if (_comp(_key(pos), key)) {
                if (pos == _rightmost()) {
                    return {pos, false, nullptr};
                }
                NodeBase* after = rb_increment(pos);
                if (_comp(key, _key(after))) {
                    if (!pos->right) {
                        return {pos, false, nullptr};
                    }
                    return {after, true, nullptr};
                }
                return _unique_pos(key);
            }
            return {nullptr, false, pos};
        }

        template<class K>
        InsertPos _equal_hint_pos(NodeBase* pos, const K& key) const noexcept(_nothrow_compare<K>()) {
            if (!pos || pos == _hdr()) {
                if (_size > 0 && !_comp(key, _key(_rightmost()))) {
                    return {_rightmost(), false, nullptr};
                }
                return _equal_pos(key);
            } else if (!_comp(_key(pos), key)) {
                if (pos == _leftmost()) {
                    return {pos, true, nullptr};
                }
                NodeBase* before = rb_decrement(pos);
                if (!_comp(key, _key(before))) {
                    if (!before->right) {
                        return {before, false, nullptr};
                    }
                    return {pos, true, nullptr};
                }
                return _equal_pos(key);
            } else {
                if (pos == _rightmost()) {
                    return {pos, false, nullptr};
                }
                NodeBase* after = rb_increment(pos);
                if (!_comp(_key(after), key)) {
                    if (!pos->right) {
                        return {pos, false, nullptr};
                    }
                    return {after, true, nullptr};
                }
                return _equal_lower_pos(key);
            }
        }

        // The searches: the first node not less than the key, the first
        // greater, the node equal to it, the range of the equivalent ones,
        // their count; from a subtree x with y the answer so far
        template<class K>
        NodeBase* _lower_bound_from(NodeBase* x, NodeBase* y, const K& key) const noexcept(_nothrow_compare<K>()) {
            while (x) {
                auto l = x->left.get();
                auto r = x->right.get();
                bool ge = !_comp(_key(x), key);
                y = ge ? x : y;
                x = ge ? l : r;
            }
            return y;
        }

        template<class K>
        NodeBase* _upper_bound_from(NodeBase* x, NodeBase* y, const K& key) const noexcept(_nothrow_compare<K>()) {
            while (x) {
                auto l = x->left.get();
                auto r = x->right.get();
                bool lt = _comp(key, _key(x));
                y = lt ? x : y;
                x = lt ? l : r;
            }
            return y;
        }

        template<class K>
        SGCL_INLINE_HOT NodeBase* _lower_bound(const K& key) const noexcept(_nothrow_compare<K>()) {
            if (!_header) {
                return nullptr;
            }
            return _lower_bound_from(_root(), _hdr(), key);
        }

        template<class K>
        SGCL_INLINE_HOT NodeBase* _upper_bound(const K& key) const noexcept(_nothrow_compare<K>()) {
            if (!_header) {
                return nullptr;
            }
            return _upper_bound_from(_root(), _hdr(), key);
        }

        template<class K>
        SGCL_INLINE_HOT NodeBase* _find(const K& key) const noexcept(_nothrow_compare<K>()) {
            if (!_header) {
                return nullptr;
            }
            auto h = _hdr();
            NodeBase* j = _lower_bound_from(h->parent.get(), h, key);
            return (j == h || _comp(key, _key(j))) ? h : j;
        }

        template<class K>
        std::pair<NodeBase*, NodeBase*> _equal_range(const K& key) const noexcept(_nothrow_compare<K>()) {
            if (!_header) {
                return {nullptr, nullptr};
            }
            NodeBase* x = _root();
            NodeBase* y = _hdr();
            while (x) {
                if (_comp(_key(x), key)) {
                    x = x->right.get();
                } else if (_comp(key, _key(x))) {
                    y = x;
                    x = x->left.get();
                } else {
                    if constexpr (!Multi) {
                        return {x, rb_increment(x)};
                    } else {
                        NodeBase* xu = x->right.get();
                        NodeBase* yu = y;
                        y = x;
                        x = x->left.get();
                        return {_lower_bound_from(x, y, key), _upper_bound_from(xu, yu, key)};
                    }
                }
            }
            return {y, y};
        }

        template<class K>
        size_type _count(const K& key) const noexcept(_nothrow_compare<K>()) {
            if constexpr (Multi) {
                auto [first, last] = _equal_range(key);
                size_type n = 0;
                for (; first != last; first = rb_increment(first)) {
                    ++n;
                }
                return n;
            } else {
                return _header && _find(key) != _hdr() ? 1 : 0;
            }
        }

        // The invariants of a subtree (the tests: verify): no red node with
        // a red child, the same black height on every path, the count
        static bool _check_subtree(NodeBase* x, int black, int& expected, size_t& count) {
            if (!x) {
                if (expected < 0) {
                    expected = black;
                }
                return expected == black;
            }
            ++count;
            if (x->red) {
                if ((x->left && x->left->red) || (x->right && x->right->red)) {
                    return false;
                }
            } else {
                ++black;
            }
            if (x->left && x->left->parent.get() != x) {
                return false;
            }
            if (x->right && x->right->parent.get() != x) {
                return false;
            }
            return _check_subtree(x->left.get(), black, expected, count) && _check_subtree(x->right.get(), black, expected, count);
        }

        template<class> friend class RbTree;
    };
}
