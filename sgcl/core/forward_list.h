//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/slot.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/mixin/mixin.h>
#include <sgcl/core/detail/anchor.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/held_access.h>
#include <sgcl/core/detail/nested_destroy.h>
#include <sgcl/core/types.h>
#include <sgcl/core/unique_ptr.h>

#include <cassert>
#include <concepts>
#include <cstddef>
#include <forward_list>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <ranges>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1 {
    // Singly linked nodes on the managed heap behind a sentinel, the one
    // before_begin() addresses: a bare link inside the list itself (the
    // list's one word), not a node of its own, so an empty list allocates
    // nothing, and insert_after and erase_after work the same at any
    // position. It has no element, so nothing is ever constructed or
    // destroyed in it; no link ever points to it (a list is not circular),
    // so it needs no place on the managed heap, and it lives where the
    // list does, which is where a tracked_ptr may. Elements are
    // constructed and destroyed by the list itself, as std::forward_list
    // does; the nodes are reclaimed by the collector, which runs nothing on
    // them (no destroy function: slot.h). Relinking operations
    // (splice_after, merge, sort, reverse) move nodes, never elements, and
    // every node stays reachable through a tracked_ptr (a link or a stack
    // local) while it is being moved. An iterator is a raw node pointer,
    // trivially copyable and at home in any container: the list roots
    // every linked node, and an iterator to an erased element is invalid,
    // as in std.
    template<class T>
    class forward_list
    : public mixin::comparable<forward_list<T>, T>
    , public mixin::container_ops<forward_list<T>, T> {
        struct NodeBase {
            tracked_ptr<NodeBase> next;
        };

        // No destructor: the collector frees a node and runs nothing; the
        // list destroys the element before it lets the node go, and links
        // the node to itself first (_erase_one_after, _release: the mark of
        // an erased node, _sgcl_held_in), so the link reaches no other node;
        // on a sweeping thread it nulls the link instead (slot.h). A
        // self-address left in the slot names only the slot (DESIGN 1511)
        struct Node : NodeBase {
            detail::Slot<T> slot;

            ~Node() = delete;
        };

        using Link = tracked_ptr<NodeBase>;

        // The sentinel is never passed here: every node behind a link that
        // is not the sentinel's own is a Node with a constructed element.
        SGCL_INLINE_HOT static detail::Slot<T>& _slot(NodeBase* node) noexcept {
            return static_cast<Node*>(node)->slot;
        }

        SGCL_INLINE_HOT static T& _value(NodeBase* node) noexcept {
            return static_cast<Node*>(node)->slot.value;
        }

        // A raw pointer to the node; stepping and dereferencing are plain
        // loads, with no write barrier.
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
                return _value(_node);
            }

            SGCL_INLINE_HOT pointer operator->() const noexcept {
                return &_value(_node);
            }

            SGCL_INLINE_HOT Iterator& operator++() noexcept {
                _node = _node->next.get();
                return *this;
            }

            SGCL_INLINE_HOT Iterator operator++(int) noexcept {
                Iterator tmp = *this;
                _node = _node->next.get();
                return tmp;
            }

            SGCL_INLINE_HOT operator Iterator<const value_type>() const noexcept {
                return Iterator<const value_type>(_node);
            }

        private:
            SGCL_INLINE_HOT explicit Iterator(NodeBase* node) noexcept
            : _node(node) {
            }

            // rules-lint: ok P1: an iterator of the list's, valid as std's while its element is linked: the list's words hold the node, the iterator holds nothing (RULES 3.5)
            NodeBase* _node = nullptr;

            SGCL_INLINE_HOT friend bool operator==(const Iterator& lhs, const Iterator& rhs) noexcept {
                return lhs._node == rhs._node;
            }

            template<class> friend class Iterator;
            template<class> friend class forward_list;
        };

    public:
        using families = sgcl::families<family::sequence<T>, family::ordered<T>>;
        using value_type = T;
        using size_type = size_t;
        using difference_type = ptrdiff_t;
        using reference = T&;
        using const_reference = const T&;
        using pointer = T*;
        using const_pointer = const T*;
        using iterator = Iterator<T>;
        using const_iterator = Iterator<const T>;

        forward_list() noexcept = default;

        // A throw leaves nothing: the chain is linked only once complete
        // (_emplace_chain_after), and the list is empty before it
        SGCL_INLINE_HOT explicit forward_list(size_type count) noexcept(std::is_nothrow_default_constructible_v<T>) requires std::default_initializable<T>
        : forward_list() {
            resize(count);
        }

        SGCL_INLINE_HOT forward_list(size_type count, const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>)
        : forward_list() {
            insert_after(before_begin(), count, value);
        }

        template<std::input_iterator InputIt>
        SGCL_INLINE_HOT forward_list(InputIt first, InputIt last)
        : forward_list() {
            insert_after(before_begin(), first, last);
        }

        // From a range of what the elements are made of (the pieces of a
        // string, a view, another container), as C++23's from_range, its
        // one form (DESIGN 1021). The end may be a sentinel
        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT forward_list(from_range_t, R&& r) : forward_list() { _insert_range_after(before_begin(), std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT forward_list(std::initializer_list<T> ilist)
        : forward_list(ilist.begin(), ilist.end()) {
        }

        SGCL_INLINE_HOT forward_list(const forward_list& other)
        : forward_list(other.begin(), other.end()) {
        }

        // Takes the chain of `other`, which keeps its sentinel and is empty.
        SGCL_INLINE_HOT forward_list(forward_list&& other) noexcept {
            _head.next = other._head.next;
            other._head.next = nullptr;
        }

        // The elements die here, wherever the list dies: on a stack, or in a
        // sweep inside a managed object. Then its nodes may be garbage of
        // the same sweep: a node has no destroy function, so the sweep runs
        // nothing on it, and its memory stays as it is until the sweep's end
        // (no slot is issued again before: collector.cpp, the bitmaps
        // rebuilt after the sweep); the walk stores no barrier there
        // (_release).
        SGCL_INLINE_HOT ~forward_list() {
            static_assert(detail::NoDestroyFunction<Node>, "a node of a forward_list has no destructor (slot.h)");
            _destroy_nested([this]() noexcept { _release(_head.next.get(), nullptr); });
        }

        SGCL_INLINE_HOT forward_list& operator=(const forward_list& other) {
            if (this != &other) {
                assign(other.begin(), other.end());
            }
            return *this;
        }

        SGCL_INLINE_HOT forward_list& operator=(forward_list&& other) noexcept {
            if (this != &other) {
                clear();
                _head.next = other._head.next;
                other._head.next = nullptr;
            }
            return *this;
        }

        SGCL_INLINE_HOT forward_list& operator=(std::initializer_list<T> ilist) {
            assign(ilist);
            return *this;
        }

        void assign(size_type count, const T& value) {
            NodeBase* prev = _sentinel();
            for (; count && prev->next; --count) {
                prev = prev->next.get();
                _value(prev) = value;
            }
            if (count) {
                _emplace_chain_after(prev, [&] { return count-- > 0; }, [&](detail::Slot<T>& slot) { slot.construct(value); });
            } else {
                _erase_after(prev, nullptr);
            }
        }

        template<std::input_iterator InputIt> SGCL_INLINE_HOT void assign(InputIt first, InputIt last) { _assign_range(std::move(first), std::move(last)); }

        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT void assign_range(R&& r) { _assign_range(std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT void assign(std::initializer_list<T> ilist) {
            assign(ilist.begin(), ilist.end());
        }

        SGCL_INLINE_HOT reference front() noexcept {
            assert(!empty());
            return _value(_head.next.get());
        }

        SGCL_INLINE_HOT const_reference front() const noexcept {
            assert(!empty());
            return _value(_head.next.get());
        }

        SGCL_INLINE_HOT iterator before_begin() noexcept {
            return iterator(_sentinel());
        }

        SGCL_INLINE_HOT const_iterator before_begin() const noexcept {
            return const_iterator(_sentinel());
        }

        SGCL_INLINE_HOT const_iterator cbefore_begin() const noexcept {
            return before_begin();
        }

        SGCL_INLINE_HOT iterator begin() noexcept {
            return iterator(_head.next.get());
        }

        SGCL_INLINE_HOT const_iterator begin() const noexcept {
            return const_iterator(_head.next.get());
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept {
            return begin();
        }

        SGCL_INLINE_HOT iterator end() noexcept {
            return iterator();
        }

        SGCL_INLINE_HOT const_iterator end() const noexcept {
            return const_iterator();
        }

        SGCL_INLINE_HOT const_iterator cend() const noexcept {
            return end();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return !_head.next;
        }

        SGCL_INLINE_HOT size_type max_size() const noexcept {
            return std::numeric_limits<difference_type>::max();
        }

        SGCL_INLINE_HOT void clear() noexcept {
            _destroy_nested([this]() noexcept { _erase_after(_sentinel(), nullptr); });
        }

        SGCL_INLINE_HOT iterator insert_after(const_iterator pos, const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            return emplace_after(pos, value);
        }

        SGCL_INLINE_HOT iterator insert_after(const_iterator pos, T&& value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            return emplace_after(pos, std::move(value));
        }

        SGCL_INLINE_HOT iterator insert_after(const_iterator pos, size_type count, const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            return _emplace_chain_after(pos._node, [&] { return count-- > 0; }, [&](detail::Slot<T>& slot) { slot.construct(value); });
        }

        template<std::input_iterator InputIt> SGCL_INLINE_HOT iterator insert_after(const_iterator pos, InputIt first, InputIt last) { return _insert_range_after(pos, std::move(first), std::move(last)); }

        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT iterator insert_range_after(const_iterator pos, R&& r) { return _insert_range_after(pos, std::ranges::begin(r), std::ranges::end(r)); }

        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT void prepend_range(R&& r) { _insert_range_after(cbefore_begin(), std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT iterator insert_after(const_iterator pos, std::initializer_list<T> ilist) {
            return insert_after(pos, ilist.begin(), ilist.end());
        }

        template<class... A>
        SGCL_INLINE_HOT iterator emplace_after(const_iterator pos, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
            Link node;
            _make_node(node, std::forward<A>(a)...);
            node->next = pos._node->next;
            pos._node->next = node;
            return iterator(node.get());
        }

        SGCL_INLINE_HOT iterator erase_after(const_iterator pos) noexcept {
            NodeBase* prev = pos._node;
            if (!prev->next) {
                return end();
            }
            _erase_one_after(prev);
            return iterator(prev->next.get());
        }

        SGCL_INLINE_HOT iterator erase_after(const_iterator first, const_iterator last) noexcept {
            _erase_after(first._node, last._node);
            return iterator(last._node);
        }

        SGCL_INLINE_HOT void push_front(const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            emplace_front(value);
        }

        SGCL_INLINE_HOT void push_front(T&& value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            emplace_front(std::move(value));
        }

        template<class... A>
        SGCL_INLINE_HOT reference emplace_front(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
            return *emplace_after(before_begin(), std::forward<A>(a)...);
        }

        SGCL_INLINE_HOT void pop_front() noexcept {
            assert(!empty());
            _erase_one_after(_sentinel());
        }

        void resize(size_type count) noexcept(std::is_nothrow_default_constructible_v<T>) requires std::default_initializable<T> {
            NodeBase* prev = _sentinel();
            for (; count && prev->next; --count) {
                prev = prev->next.get();
            }
            if (count) {
                _emplace_chain_after(prev, [&] { return count-- > 0; }, [](detail::Slot<T>& slot) { slot.construct(); });
            } else {
                _erase_after(prev, nullptr);
            }
        }

        void resize(size_type count, const value_type& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            NodeBase* prev = _sentinel();
            for (; count && prev->next; --count) {
                prev = prev->next.get();
            }
            if (count) {
                _emplace_chain_after(prev, [&] { return count-- > 0; }, [&](detail::Slot<T>& slot) { slot.construct(value); });
            } else {
                _erase_after(prev, nullptr);
            }
        }

        SGCL_INLINE_HOT void swap(forward_list& other) noexcept {
            _head.next.swap(other._head.next);
        }

        SGCL_INLINE_HOT void merge(forward_list& other) noexcept(detail::nothrow_less<T>) {
            std::less<T> comp;
            _merge(other, comp);
        }

        SGCL_INLINE_HOT void merge(forward_list&& other) noexcept(detail::nothrow_less<T>) {
            std::less<T> comp;
            _merge(other, comp);
        }

        template<class Compare>
        SGCL_INLINE_HOT void merge(forward_list& other, Compare comp) noexcept(std::is_nothrow_invocable_v<Compare&, T&, T&>) {
            _merge(other, comp);
        }

        template<class Compare>
        SGCL_INLINE_HOT void merge(forward_list&& other, Compare comp) noexcept(std::is_nothrow_invocable_v<Compare&, T&, T&>) {
            _merge(other, comp);
        }

        void splice_after(const_iterator pos, forward_list& other) noexcept {
            if (&other == this || other.empty()) {
                return;
            }
            NodeBase* p = pos._node;
            Link first = other._head.next;
            NodeBase* last = first.get();
            while (last->next) {
                last = last->next.get();
            }
            last->next = p->next;
            p->next = first;
            other._head.next = nullptr;
        }

        SGCL_INLINE_HOT void splice_after(const_iterator pos, forward_list&& other) noexcept {
            splice_after(pos, other);
        }

        // Moves the element after `it`.
        void splice_after(const_iterator pos, [[maybe_unused]] forward_list& other, const_iterator it) noexcept {
            NodeBase* p = pos._node;
            NodeBase* i = it._node;
            NodeBase* n = i->next.get();
            if (!n || p == i || p == n) {
                return;
            }
            Link node = i->next;
            i->next = n->next;
            n->next = p->next;
            p->next = node;
        }

        SGCL_INLINE_HOT void splice_after(const_iterator pos, forward_list&& other, const_iterator it) noexcept {
            splice_after(pos, other, it);
        }

        // Moves the elements in (first, last).
        void splice_after(const_iterator pos, [[maybe_unused]] forward_list& other, const_iterator first, const_iterator last) noexcept {
            NodeBase* p = pos._node;
            NodeBase* f = first._node;
            NodeBase* l = last._node;
            if (f == l || f->next.get() == l) {
                return;
            }
            NodeBase* before_last = f->next.get();
            while (before_last->next.get() != l) {
                before_last = before_last->next.get();
            }
            Link chain = f->next;   // the one temporary that breaks the cycle of three stores
            f->next = before_last->next;
            before_last->next = p->next;
            p->next = chain;
        }

        SGCL_INLINE_HOT void splice_after(const_iterator pos, forward_list&& other, const_iterator first, const_iterator last) noexcept {
            splice_after(pos, other, first, last);
        }

        // A value that is an element of this list is removed last, after
        // the comparisons that read it: its node is passed over and kept
        // with the one before it, which no later erasure touches (the
        // erasures after it are of nodes behind it)
        size_type remove(const T& value) noexcept(detail::nothrow_equal<T>) {
            size_type removed = 0;
            NodeBase* prev = _sentinel();
            NodeBase* before_self = nullptr;
            while (NodeBase* node = prev->next.get()) {
                if (_value(node) == value) {
                    if (&_value(node) == &value) {
                        before_self = prev;
                        prev = node;
                    } else {
                        _erase_one_after(prev);
                        ++removed;
                    }
                } else {
                    prev = node;
                }
            }
            if (before_self) {
                _erase_one_after(before_self);
                ++removed;
            }
            return removed;
        }

        template<class UnaryPredicate>
        size_type remove_if(UnaryPredicate pred) noexcept(std::is_nothrow_invocable_v<UnaryPredicate&, T&>) {
            size_type removed = 0;
            NodeBase* prev = _sentinel();
            while (NodeBase* node = prev->next.get()) {
                if (pred(_value(node))) {
                    _erase_one_after(prev);
                    ++removed;
                } else {
                    prev = node;
                }
            }
            return removed;
        }

        SGCL_INLINE_HOT size_type unique() noexcept(detail::nothrow_equal<T>) {
            return unique(std::equal_to<T>());
        }

        template<class BinaryPredicate>
        size_type unique(BinaryPredicate pred) noexcept(std::is_nothrow_invocable_v<BinaryPredicate&, T&, T&>) {
            size_type removed = 0;
            NodeBase* prev = _head.next.get();
            if (!prev) {
                return removed;
            }
            while (NodeBase* node = prev->next.get()) {
                if (pred(_value(prev), _value(node))) {
                    _erase_one_after(prev);
                    ++removed;
                } else {
                    prev = node;
                }
            }
            return removed;
        }

        // The sentinel's link always addresses the nodes not yet reversed,
        // `done` the reversed ones.
        void reverse() noexcept {
            NodeBase* head = _sentinel();
            Link done;
            while (head->next) {
                Link node = head->next;
                head->next = node->next;
                node->next = done;
                done = node;
            }
            head->next = done;
        }

        SGCL_INLINE_HOT void sort() noexcept(detail::nothrow_less<T>) {
            std::less<T> comp;
            _sort(comp);
        }

        template<class Compare>
        SGCL_INLINE_HOT void sort(Compare comp) noexcept(std::is_nothrow_invocable_v<Compare&, T&, T&>) {
            _sort(comp);
        }

    private:
        // The elements of a range in place of these: assigned over the old
        // ones, the rest linked or erased; the end may be a sentinel
        template<class It, class S>
        void _assign_range(It first, S last) {
            NodeBase* prev = _sentinel();
            for (; first != last && prev->next; ++first) {
                prev = prev->next.get();
                _value(prev) = *first;
            }
            if (first != last) {
                _emplace_chain_after(prev, [&] { return first != last; }, [&](detail::Slot<T>& slot) { slot.construct(*first); ++first; });
            } else {
                _erase_after(prev, nullptr);
            }
        }

        // The elements of a range linked after pos (insert_after and the
        // _range forms); the end may be a sentinel
        template<class It, class S>
        SGCL_INLINE_HOT iterator _insert_range_after(const_iterator pos, It first, S last) {
            return _emplace_chain_after(pos._node, [&] { return first != last; }, [&](detail::Slot<T>& slot) { slot.construct(*first); ++first; });
        }

        NodeBase _head;   // the sentinel, a bare NodeBase without an element: the root

        // The sentinel as the nodes are walked: a raw pointer, as an
        // iterator holds one (never made into a tracked_ptr: it is not an
        // object of the managed heap)
        SGCL_INLINE_HOT NodeBase* _sentinel() const noexcept {
            return const_cast<NodeBase*>(&_head);
        }

        // For a walk that keeps an element across the program's code
        // (detail::HeldAccess, DESIGN 1511): each element with a word of its
        // node, in one iteration that runs no code of the program; and
        // whether a node held so is linked: an erase links the node to
        // itself before it destroys the element (_erase_one_after,
        // _release), a linked node's link is the next node or, at the end,
        // null
        template<class F>
        bool _sgcl_for_each_held(F&& f) const {
            for (NodeBase* n = _head.next.get(); n; n = n->next.get()) {
                if (!f(static_cast<const void*>(&_value(n)), tracked_ptr<const void>(static_cast<const void*>(n)))) {
                    return false;
                }
            }
            return true;
        }

        SGCL_INLINE_HOT static bool _sgcl_held_in(const forward_list&, const void* node) noexcept {
            return static_cast<const void*>(static_cast<const NodeBase*>(node)->next.get()) != node;
        }

        friend struct detail::HeldAccess;

        // A node is made and its element constructed in one step, so no
        // linked node ever holds an unconstructed element: when the
        // constructor throws, the holder just drops the node, and nothing
        // is destroyed (no element was made; the node has no destroy
        // function).
        template<class... A>
        SGCL_INLINE_HOT static void _make_node(Link& node, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
            node = make_tracked<Node>();
            _slot(node.get()).construct(std::forward<A>(a)...);
        }

        // Destroys the elements of the detached nodes first..(last) and
        // drops their links (a stale word pointing at one dead node must
        // not keep a chain of them alive through it): each node's link is
        // set to the node itself, the mark by which a holder of the node's
        // word tells an erased node from the list's last one, whose link is
        // null (_sgcl_held_in; one store with the barrier's shade, of a node
        // this frame roots anyway). Two roots of this frame alternate along the walk:
        // a node is rooted from before its predecessor lets go of it,
        // through its element's destructor (user code, with the node
        // reachable from nowhere else), until the walk moves past it. One
        // root would not do: moved on to the next node before this one's
        // destructor runs, it leaves the node to a raw local, possibly a
        // register, which is no root, and a sweep could free and a later
        // allocation reuse the node under the destructor. The cost is one
        // set_state<Reachable> per node (the barrier's shade). On a
        // sweeping thread the nodes may be garbage of this sweep: no
        // anchor (a state stored on a dying slot), no barrier and no
        // self-link (the list dies with its nodes: no walker holds it),
        // nothing running concurrently on a node (it has no destroy
        // function).
        static void _release(NodeBase* first, NodeBase* last) noexcept {
            if (detail::sweeping) [[unlikely]] {
                for (NodeBase* node = first; node != last;) {
                    detail::acquire_dying(node);
                    NodeBase* next = node->next.get();
                    node->next = nullptr;
                    _slot(node).destroy();
                    node = next;
                }
                return;
            }
            detail::Anchor a(first);
            detail::Anchor b(nullptr);
            detail::Anchor* held = &a;    // the root of the node being released
            detail::Anchor* ahead = &b;   // the root of the one after it
            NodeBase* node = first;
            while (node != last) {
                NodeBase* next = node->next.get();
                ahead->reset(next);   // the next one rooted before this one lets go of it
                node->next.reset(node);   // the self-link: the mark of an erased node (_sgcl_held_in)
                _slot(node).destroy();
                std::swap(held, ahead);   // the next one's root stays; the other is free for the one after
                node = next;
            }
        }

        // Every element destroyed by now() (clear, the destructor). An
        // element that holds a container destroys it inside this call: past
        // the nesting depth the chain goes to the thread's work list in a
        // list of its own, this one left empty (detail/nested_destroy.h);
        // on a sweeping thread too, the word moved without the barrier,
        // which would store a state on a dying slot
        template<class Now>
        SGCL_INLINE_HOT void _destroy_nested(Now now) noexcept {
            if constexpr(detail::DestroysNested<T>) {
                if (_head.next) {
                    detail::destroy_nested<forward_list, &forward_list::_destroy_detached>(now,
                        [this](forward_list& to) noexcept { swap(to); },
                        [this](forward_list& to) noexcept {
                            to._head.next.store(_head.next, barrier::off);
                            _head.next = nullptr;
                        });
                }
            } else {
                now();
            }
        }

        // The elements of a list handed to the work list
        static void _destroy_detached(forward_list& l) noexcept {
            l._erase_after(l._sentinel(), nullptr);
        }

        // Unlinks the node after `prev` and destroys its element. The node
        // is held by a root of this frame meanwhile: the caller's raw
        // pointer may live in a register only, which the collector does not
        // see, and once unlinked the node has no other reference. The root
        // is the frame's word and the state Reachable together, which stays
        // until the cycle ends: the node is freed by a later cycle at the
        // earliest.
        SGCL_INLINE_HOT static void _erase_one_after(NodeBase* prev) noexcept {
            NodeBase* node = prev->next.get();
            detail::Anchor keep(node);
            prev->next = node->next;
            node->next.reset(node);   // the self-link: the mark of an erased node (_sgcl_held_in)
            _slot(node).destroy();
        }

        // Destroys the elements in (prev, last) and links prev to last; an
        // empty range, (prev, prev) included, is a no-op. The first node is
        // rooted before the range leaves the list; `last` is still linked
        // from the range when prev takes it.
        SGCL_INLINE_HOT void _erase_after(NodeBase* prev, NodeBase* last) noexcept {
            if (prev == last) {
                return;
            }
            NodeBase* first = prev->next.get();
            if (detail::sweeping) [[unlikely]] {   // a clear in a dying object's destructor: no state stored on a dying slot (_release)
                prev->next.reset(last);
                _release(first, last);
                return;
            }
            detail::Anchor keep(first);
            prev->next.reset(last);
            _release(first, last);
        }

        // Builds a chain of nodes, one per element `construct` places into
        // the slot given while `more()` holds, and links it after `prev`.
        // Returns the last node inserted, or `prev` when there is none. The
        // chain is linked in only once complete: an exception destroys the
        // elements built so far and leaves the list as it was; the node
        // whose element failed to construct is dropped with the local that
        // holds it (no element made, nothing to destroy).
        template<class More, class Construct>
        iterator _emplace_chain_after(NodeBase* prev, More&& more, Construct&& construct) {
            Link first;
            NodeBase* tail = nullptr;
            try {
                while (more()) {
                    Link node = make_tracked<Node>();
                    construct(_slot(node.get()));
                    if (tail) {
                        tail->next = node;
                    } else {
                        first = node;
                    }
                    tail = node.get();
                }
            }
            catch (...) {
                _release(first.get(), nullptr);
                throw;
            }
            if (!tail) {
                return iterator(prev);
            }
            tail->next = prev->next;
            prev->next = first;
            return iterator(tail);
        }

        // Moves the nodes (before, last] to after pos, within one list or
        // between two; pos is not one of them. Every link is copied from a
        // link that already holds the target, but for the one temporary that
        // breaks the cycle of three stores.
        SGCL_INLINE_HOT static void _transfer_after(NodeBase* pos, NodeBase* before, NodeBase* last) noexcept {
            Link rest = last->next;
            last->next = pos->next;
            pos->next = before->next;
            before->next = rest;
        }

        // Stable merge of the sorted `other` into this sorted list: of equal
        // elements, those of this list come first. Both lists are walked
        // through raw pointers, every node staying linked in one of them;
        // runs of the other list move over in one relink each, between
        // comparisons, so a throwing comparator leaves two valid lists.
        template<class Compare>
        void _merge(forward_list& other, Compare& comp) {
            if (this == &other || other.empty()) {
                return;
            }
            NodeBase* tail = _sentinel();   // the last node merged so far
            NodeBase* other_head = other._sentinel();
            while (tail->next && other_head->next) {
                NodeBase* a = tail->next.get();
                NodeBase* b = other_head->next.get();
                if (comp(_value(b), _value(a))) {
                    NodeBase* run_end = b;
                    while (run_end->next && comp(_value(run_end->next.get()), _value(a))) {
                        run_end = run_end->next.get();
                    }
                    _transfer_after(tail, other_head, run_end);
                    tail = run_end;
                } else {
                    tail = a;
                }
            }
            if (other_head->next) {
                tail->next = other_head->next;
                other_head->next = nullptr;
            }
        }

        // Bottom-up merge sort of the nodes, stable, as std::forward_list::sort
        template<class Compare>
        void _sort(Compare& comp) {
            size_type n = 0;
            for (NodeBase* node = _head.next.get(); node; node = node->next.get()) {
                ++n;
            }
            if (n > 1) {
                _sort_after(_sentinel(), n, comp);
            }
        }

        // Stable merge sort in place of the n nodes after prev (n > 0);
        // returns the last of them. The nodes are relinked within the list,
        // never detached, so a throwing comparator leaves a valid list of
        // the same elements.
        template<class Compare>
        static NodeBase* _sort_after(NodeBase* prev, size_type n, Compare& comp) {
            if (n < 2) {
                return prev->next.get();
            }
            size_type half = n / 2;
            NodeBase* a_last = _sort_after(prev, half, comp);
            NodeBase* b_last = _sort_after(a_last, n - half, comp);
            return _merge_after(prev, a_last, b_last, comp);
        }

        // Merges the adjacent sorted ranges (prev, a_last] and (a_last,
        // b_last] in place; returns the last node of the result. Runs of the
        // second range move in front of the node of the first they go
        // before, one relink each; the node after both ranges never moves.
        template<class Compare>
        static NodeBase* _merge_after(NodeBase* prev, NodeBase* a_last, NodeBase* b_last, Compare& comp) {
            NodeBase* end = b_last->next.get();
            NodeBase* tail = prev;
            while (tail != a_last && a_last->next.get() != end) {
                NodeBase* a = tail->next.get();
                NodeBase* b = a_last->next.get();
                if (comp(_value(b), _value(a))) {
                    NodeBase* run_end = b;
                    while (run_end->next.get() != end && comp(_value(run_end->next.get()), _value(a))) {
                        run_end = run_end->next.get();
                    }
                    _transfer_after(tail, a_last, run_end);
                    tail = run_end;
                } else {
                    tail = a;
                }
            }
            return a_last->next.get() == end ? a_last : b_last;
        }

    };

    template<class T>
    class forward_list<unique_ptr<T>>
    : public std::forward_list<unique_ptr<T>> {
    public:
        using std::forward_list<unique_ptr<T>>::forward_list;
    };

    template<class T>
    SGCL_INLINE_HOT void swap(forward_list<T>& lhs, forward_list<T>& rhs) noexcept {
        lhs.swap(rhs);
    }

    template<std::input_iterator InputIt> forward_list(InputIt, InputIt) -> forward_list<std::iter_value_t<InputIt>>;

    template<std::ranges::input_range R> forward_list(from_range_t, R&&) -> forward_list<std::ranges::range_value_t<R>>;

    template<class T, class Pred>
    SGCL_INLINE_HOT typename forward_list<T>::size_type erase_if(forward_list<T>& c, Pred pred) noexcept(noexcept(c.remove_if(pred))) {
        return c.remove_if(pred);
    }

    // A value of the element type goes through remove, which erases an
    // element the value refers to last, after the comparisons that read it
    // (erase(l, l.front()))
    template<class T, class U>
    SGCL_INLINE_HOT typename forward_list<T>::size_type erase(forward_list<T>& c, const U& value) noexcept(detail::nothrow_equal<T, U>) {
        if constexpr(std::is_same_v<std::remove_cv_t<U>, T>) {
            return c.remove(value);
        } else {
            return c.remove_if([&value](const T& v) noexcept(detail::nothrow_equal<T, U>) { return v == value; });
        }
    }
}

namespace std {
    using sgcl::erase;
    using sgcl::erase_if;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::forward_list<int>) == 8);
    static_assert(alignof(sgcl::forward_list<int>) == 8);
}
#endif
// ABI layout end
