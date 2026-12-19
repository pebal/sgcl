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

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <list>
#include <type_traits>
#include <utility>
#include <ranges>

namespace sgcl::inline v1 {
    // A std::list over managed nodes: a circular doubly linked list around a
    // managed sentinel. The links are tracked_ptrs, so a rooted sentinel
    // keeps every node alive and the list may walk them through raw
    // pointers. Each element lives in a detail::Slot of its node and is
    // constructed at insertion and destroyed at removal, as in std::list;
    // the node itself is reclaimed later by the collector, which runs
    // nothing on it (no destroy function: slot.h). The sentinel is
    // created on first use, so a default-constructed list allocates nothing.
    // The list holds its sentinel by a tracked_ptr, so it lives on a
    // stack or inside a managed object. An iterator is a raw node pointer, trivially
    // copyable and at home in any container: the list roots every linked
    // node, and an iterator to an erased element is invalid, as in std.
    template<class T>
    class list
    : public mixin::comparable<list<T>, T>
    , public mixin::container_ops<list<T>, T> {
        struct NodeBase {
            tracked_ptr<NodeBase> prev;
            tracked_ptr<NodeBase> next;
        };

        // No destructor: the collector frees a node and runs nothing; the
        // list destroys the element and nulls the links before it lets the
        // node go (slot.h)
        struct Node : NodeBase {
            detail::Slot<T> slot;

            ~Node() = delete;
        };

        // The sentinel: no destructor either, so that the sweep never
        // nulls its links while a dying list still walks from it; the list
        // nulls them when it lets the sentinel go (_drop_sentinel)
        struct Sentinel : NodeBase {
            ~Sentinel() = delete;
        };

        using Link = tracked_ptr<NodeBase>;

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
            using iterator_category = std::bidirectional_iterator_tag;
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

            SGCL_INLINE_HOT Iterator& operator--() noexcept {
                _node = _node->prev.get();
                return *this;
            }

            SGCL_INLINE_HOT Iterator operator--(int) noexcept {
                Iterator tmp = *this;
                _node = _node->prev.get();
                return tmp;
            }

            SGCL_INLINE_HOT operator Iterator<const value_type>() const noexcept requires (!std::is_const_v<U>) {
                return Iterator<const value_type>(_node);
            }

        private:
            // rules-lint: ok P1: an iterator of the list's, valid as std's while its element is linked: the list's words hold the node, the iterator holds nothing (RULES 3.5)
            NodeBase* _node = nullptr;

            SGCL_INLINE_HOT explicit Iterator(NodeBase* node) noexcept
            : _node(node) {
            }

            SGCL_INLINE_HOT friend bool operator==(const Iterator& lhs, const Iterator& rhs) noexcept {
                return lhs._node == rhs._node;
            }

            template<class> friend class Iterator;
            friend class list;
        };

    public:
        using families = sgcl::families<family::bidirectional<T>, family::sequence<T>, family::ordered<T>>;
        using value_type = T;
        using reference = T&;
        using const_reference = const T&;
        using pointer = T*;
        using const_pointer = const T*;
        using size_type = size_t;
        using difference_type = ptrdiff_t;
        using iterator = Iterator<T>;
        using const_iterator = Iterator<const T>;
        using reverse_iterator = std::reverse_iterator<iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;

        SGCL_INLINE_HOT list() noexcept
        : _size(0) {
        }

        // A throw leaves nothing: the chain is linked only once complete
        SGCL_INLINE_HOT explicit list(size_type count) noexcept(std::is_nothrow_default_constructible_v<T>)
        : list() {
            resize(count);
        }

        SGCL_INLINE_HOT list(size_type count, const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>)
        : list() {
            insert(end(), count, value);
        }

        template<std::input_iterator InputIt> SGCL_INLINE_HOT list(InputIt first, InputIt last) : list() { _insert_from(cend(), std::move(first), std::move(last)); }

        // From a range of what the elements are made of (the pieces of a
        // string, a view, another container), as C++23's from_range, its
        // one form (DESIGN 1021). The end may be a sentinel
        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT list(from_range_t, R&& r) : list() { _insert_from(cend(), std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT list(std::initializer_list<T> ilist)
        : list() {
            insert(end(), ilist.begin(), ilist.end());
        }

        SGCL_INLINE_HOT list(const list& other)
        : list() {
            insert(end(), other.begin(), other.end());
        }

        SGCL_INLINE_HOT list(list&& other) noexcept
        : _sentinel(other._sentinel)
        , _size(other._size) {
            other._sentinel = nullptr;
            other._size = 0;
        }

        // The elements die here, wherever the list dies: on a stack, or in a
        // sweep inside a managed object. Then its nodes may be garbage of
        // the same sweep: a node has no destroy function, so the sweep runs
        // nothing on it, and its memory stays as it is until the sweep's end
        // (no slot is issued again before: collector.cpp, the bitmaps
        // rebuilt after the sweep), so the walk reads and writes it safely;
        // it stores no barrier there (_release).
        SGCL_INLINE_HOT ~list() {
            static_assert(detail::NoDestroyFunction<Node> && detail::NoDestroyFunction<Sentinel>, "a node of a list has no destructor (slot.h)");
            _destroy_all();
            _drop_sentinel();
        }

        SGCL_INLINE_HOT list& operator=(const list& other) {
            if (this != &other) {
                assign(other.begin(), other.end());
            }
            return *this;
        }

        list& operator=(list&& other) noexcept {
            if (this != &other) {
                _destroy_all();
                _drop_sentinel();
                _sentinel = other._sentinel;
                _size = other._size;
                other._sentinel = nullptr;
                other._size = 0;
            }
            return *this;
        }

        SGCL_INLINE_HOT list& operator=(std::initializer_list<T> ilist) {
            assign(ilist.begin(), ilist.end());
            return *this;
        }

        void assign(size_type count, const T& value) {
            NodeBase* end = _end();
            NodeBase* node = end->next.get();
            for (; count && node != end; --count, node = node->next.get()) {
                _value(node) = value;
            }
            if (node == end) {
                _insert_n(end, count, value);
            } else {
                _erase(node, end);
            }
        }

        template<std::input_iterator InputIt> SGCL_INLINE_HOT void assign(InputIt first, InputIt last) { _assign_range(std::move(first), std::move(last)); }

        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT void assign_range(R&& r) { _assign_range(std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT void assign(std::initializer_list<T> ilist) {
            assign(ilist.begin(), ilist.end());
        }

        // The ends read through the raw sentinel, as every other path of
        // the list: a destructor may read a member list whose sentinel dies
        // in the same sweep (DESIGN 637, 4), which a tracked_ptr's
        // operator-> asserts (DESIGN 636)
        SGCL_INLINE_HOT reference front() noexcept {
            assert(!empty());
            return _value(_sentinel.get()->next.get());
        }

        SGCL_INLINE_HOT const_reference front() const noexcept {
            assert(!empty());
            return _value(_sentinel.get()->next.get());
        }

        SGCL_INLINE_HOT reference back() noexcept {
            assert(!empty());
            return _value(_sentinel.get()->prev.get());
        }

        SGCL_INLINE_HOT const_reference back() const noexcept {
            assert(!empty());
            return _value(_sentinel.get()->prev.get());
        }

        SGCL_INLINE_HOT iterator begin() noexcept {
            return iterator(_first());
        }

        SGCL_INLINE_HOT const_iterator begin() const noexcept {
            return const_iterator(_first());
        }

        SGCL_INLINE_HOT iterator end() noexcept {
            return iterator(_sentinel.get());
        }

        SGCL_INLINE_HOT const_iterator end() const noexcept {
            return const_iterator(_sentinel.get());
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept {
            return begin();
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

        SGCL_INLINE_HOT reverse_iterator rend() noexcept {
            return reverse_iterator(begin());
        }

        SGCL_INLINE_HOT const_reverse_iterator rend() const noexcept {
            return const_reverse_iterator(begin());
        }

        SGCL_INLINE_HOT const_reverse_iterator crbegin() const noexcept {
            return rbegin();
        }

        SGCL_INLINE_HOT const_reverse_iterator crend() const noexcept {
            return rend();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT size_type max_size() const noexcept {
            return std::numeric_limits<difference_type>::max();
        }

        // The sentinel read again: past the nesting depth the nodes go to
        // the work list with it (_destroy_all), and the list has none. In a
        // sweep (a clear in the destructor of a dying object) the sentinel
        // may be dying too: it is let go of, not relinked
        SGCL_INLINE_HOT void clear() noexcept {
            _destroy_all();
            if (NodeBase* end = _sentinel.get()) {
                if (detail::sweeping) [[unlikely]] {
                    _drop_sentinel();
                    return;
                }
                end->next = _sentinel;
                end->prev = _sentinel;
            }
        }

        template<class... A>
        SGCL_INLINE_HOT iterator emplace(const_iterator pos, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
            NodeBase* p = _pos(pos);
            Link node;
            _make_node(node, std::forward<A>(a)...);
            _link(p, node);
            return iterator(node.get());
        }

        SGCL_INLINE_HOT iterator insert(const_iterator pos, const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            return emplace(pos, value);
        }

        SGCL_INLINE_HOT iterator insert(const_iterator pos, T&& value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            return emplace(pos, std::move(value));
        }

        SGCL_INLINE_HOT iterator insert(const_iterator pos, size_type count, const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            if (!count) {
                return iterator(pos._node);
            }
            return iterator(_insert_n(_pos(pos), count, value));
        }

        template<std::input_iterator InputIt> SGCL_INLINE_HOT iterator insert(const_iterator pos, InputIt first, InputIt last) { return _insert_from(pos, std::move(first), std::move(last)); }

        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT iterator insert_range(const_iterator pos, R&& r) { return _insert_from(pos, std::ranges::begin(r), std::ranges::end(r)); }

        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT void append_range(R&& r) { _insert_from(cend(), std::ranges::begin(r), std::ranges::end(r)); }

        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT void prepend_range(R&& r) { _insert_from(cbegin(), std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT iterator insert(const_iterator pos, std::initializer_list<T> ilist) {
            return insert(pos, ilist.begin(), ilist.end());
        }

        SGCL_INLINE_HOT iterator erase(const_iterator pos) noexcept {
            NodeBase* node = pos._node;
            if (!node || node == _sentinel.get()) {
                return iterator(node);
            }
            NodeBase* next = node->next.get();
            _erase_one(node);
            return iterator(next);
        }

        SGCL_INLINE_HOT iterator erase(const_iterator first, const_iterator last) noexcept {
            return iterator(_erase(first._node, last._node));
        }

        SGCL_INLINE_HOT void push_back(const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            emplace_back(value);
        }

        SGCL_INLINE_HOT void push_back(T&& value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            emplace_back(std::move(value));
        }

        template<class... A>
        SGCL_INLINE_HOT reference emplace_back(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
            NodeBase* end = _end();
            Link node;
            _make_node(node, std::forward<A>(a)...);
            _link(end, node);
            return _value(node.get());
        }

        SGCL_INLINE_HOT void push_front(const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            emplace_front(value);
        }

        SGCL_INLINE_HOT void push_front(T&& value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            emplace_front(std::move(value));
        }

        template<class... A>
        SGCL_INLINE_HOT reference emplace_front(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
            NodeBase* end = _end();
            Link node;
            _make_node(node, std::forward<A>(a)...);
            _link(end->next.get(), node);
            return _value(node.get());
        }

        SGCL_INLINE_HOT void pop_back() noexcept {
            assert(!empty());
            _erase_one(_sentinel.get()->prev.get());
        }

        SGCL_INLINE_HOT void pop_front() noexcept {
            assert(!empty());
            _erase_one(_sentinel.get()->next.get());
        }

        void resize(size_type count) noexcept(std::is_nothrow_default_constructible_v<T>) {
            if (count > _size) {
                NodeBase* end = _end();
                Chain chain;
                for (size_type n = count - _size; n; --n) {
                    chain.emplace_back();
                }
                _link_chain(end, chain);
            } else if (count < _size) {
                _erase(_nth(count), _sentinel.get());
            }
        }

        SGCL_INLINE_HOT void resize(size_type count, const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            if (count > _size) {
                _insert_n(_end(), count - _size, value);
            } else if (count < _size) {
                _erase(_nth(count), _sentinel.get());
            }
        }

        SGCL_INLINE_HOT void swap(list& other) noexcept {
            _sentinel.swap(other._sentinel);
            std::swap(_size, other._size);
        }

        SGCL_INLINE_HOT void merge(list& other) noexcept(detail::nothrow_less<T>) {
            merge(other, std::less<>());
        }

        SGCL_INLINE_HOT void merge(list&& other) noexcept(detail::nothrow_less<T>) {
            merge(other, std::less<>());
        }

        template<class Compare>
        SGCL_INLINE_HOT void merge(list&& other, Compare comp) noexcept(detail::nothrow_callback<Compare, T&, T&>) {
            merge(other, comp);
        }

        // Stable: of equal elements, those of this list come first. Runs of
        // the other list move over in one relink; the sizes follow each
        // move, so a throwing comparator leaves two valid lists.
        template<class Compare>
        void merge(list& other, Compare comp) noexcept(std::is_nothrow_invocable_v<Compare&, T&, T&>) {
            if (this == &other || other.empty()) {
                return;
            }
            NodeBase* end = _end();
            NodeBase* other_end = other._sentinel.get();
            NodeBase* a = end->next.get();
            NodeBase* b = other_end->next.get();
            while (a != end && b != other_end) {
                if (comp(_value(b), _value(a))) {
                    NodeBase* run_end = b->next.get();
                    size_type n = 1;
                    while (run_end != other_end && comp(_value(run_end), _value(a))) {
                        run_end = run_end->next.get();
                        ++n;
                    }
                    _transfer(a, b, run_end->prev.get());
                    _size += n;
                    other._size -= n;
                    b = run_end;
                } else {
                    a = a->next.get();
                }
            }
            if (b != other_end) {
                _transfer(end, b, other_end->prev.get());
                _size += other._size;
                other._size = 0;
            }
        }

        void splice(const_iterator pos, list& other) noexcept {
            if (this == &other || other.empty()) {
                return;
            }
            NodeBase* p = _pos(pos);
            NodeBase* other_end = other._sentinel.get();
            _transfer(p, other_end->next.get(), other_end->prev.get());
            _size += other._size;
            other._size = 0;
        }

        SGCL_INLINE_HOT void splice(const_iterator pos, list&& other) noexcept {
            splice(pos, other);
        }

        void splice(const_iterator pos, list& other, const_iterator it) noexcept {
            NodeBase* node = it._node;
            if (!node || node == other._sentinel.get()) {
                return;
            }
            NodeBase* p = _pos(pos);
            if (p == node || p == node->next.get()) {
                return;
            }
            _transfer(p, node, node);
            if (this != &other) {
                ++_size;
                --other._size;
            }
        }

        SGCL_INLINE_HOT void splice(const_iterator pos, list&& other, const_iterator it) noexcept {
            splice(pos, other, it);
        }

        // A null `first` or `last` is the end() of `other` from before it
        // had a sentinel: an empty range, or one that ends at its sentinel
        // now (_erase)
        void splice(const_iterator pos, list& other, const_iterator first, const_iterator last) noexcept {
            NodeBase* f = first._node;
            NodeBase* l = last._node;
            if (!f) {
                return;
            }
            if (!l) {
                l = other._sentinel.get();
            }
            if (f == l) {
                return;
            }
            NodeBase* p = _pos(pos);
            if (this != &other) {
                size_type n = 0;
                for (NodeBase* node = f; node != l; node = node->next.get()) {
                    ++n;
                }
                _size += n;
                other._size -= n;
            }
            _transfer(p, f, l->prev.get());
        }

        SGCL_INLINE_HOT void splice(const_iterator pos, list&& other, const_iterator first, const_iterator last) noexcept {
            splice(pos, other, first, last);
        }

        // A value that is an element of this list is removed last, after
        // the comparisons that read it.
        size_type remove(const T& value) noexcept(detail::nothrow_equal<T>) {
            NodeBase* end = _sentinel.get();
            if (!end) {
                return 0;
            }
            NodeBase* self = nullptr;
            size_type removed = 0;
            NodeBase* node = end->next.get();
            while (node != end) {
                NodeBase* next = node->next.get();
                if (_value(node) == value) {
                    if (&_value(node) == &value) {
                        self = node;
                    } else {
                        _erase_one(node);
                        ++removed;
                    }
                }
                node = next;
            }
            if (self) {
                _erase_one(self);
                ++removed;
            }
            return removed;
        }

        template<class UnaryPredicate>
        size_type remove_if(UnaryPredicate pred) noexcept(std::is_nothrow_invocable_v<UnaryPredicate&, T&>) {
            NodeBase* end = _sentinel.get();
            if (!end) {
                return 0;
            }
            size_type removed = 0;
            NodeBase* node = end->next.get();
            while (node != end) {
                NodeBase* next = node->next.get();
                if (pred(_value(node))) {
                    _erase_one(node);
                    ++removed;
                }
                node = next;
            }
            return removed;
        }

        void reverse() noexcept {
            if (_size < 2) {
                return;
            }
            NodeBase* end = _sentinel.get();
            NodeBase* node = end;
            Link next;
            do {
                next = node->next;
                node->next = node->prev;
                node->prev = next;
                node = next.get();
            } while (node != end);
        }

        SGCL_INLINE_HOT size_type unique() noexcept(detail::nothrow_equal<T>) {
            return unique([](const T& a, const T& b) { return a == b; });
        }

        template<class BinaryPredicate>
        size_type unique(BinaryPredicate pred) noexcept(std::is_nothrow_invocable_v<BinaryPredicate&, T&, T&>) {
            NodeBase* end = _sentinel.get();
            if (!end) {
                return 0;
            }
            size_type removed = 0;
            NodeBase* node = end->next.get();
            if (node == end) {
                return 0;
            }
            NodeBase* next = node->next.get();
            while (next != end) {
                if (pred(_value(node), _value(next))) {
                    _erase_one(next);
                    ++removed;
                } else {
                    node = next;
                }
                next = node->next.get();
            }
            return removed;
        }

        SGCL_INLINE_HOT void sort() noexcept(detail::nothrow_less<T>) {
            sort(std::less<>());
        }

        // Stable merge sort in place: the nodes are relinked within the
        // list, never detached, so a throwing comparator leaves a valid
        // list of the same elements.
        template<class Compare>
        SGCL_INLINE_HOT void sort(Compare comp) noexcept(std::is_nothrow_invocable_v<Compare&, T&, T&>) {
            if (_size < 2) {
                return;
            }
            NodeBase* end = _sentinel.get();
            _sort(end->next.get(), end, _size, comp);
        }

    private:
        tracked_ptr<NodeBase> _sentinel;
        size_type _size;

        // For a walk that keeps an element across the program's code
        // (detail::HeldAccess, DESIGN 1511): each element with a word of its
        // node, in one iteration that runs no code of the program; and
        // whether a node held so is linked: an erase nulls the links before
        // it destroys the element (_unlink, _release), a linked node always
        // has both (the sentinel closes the ring)
        template<class F>
        bool _sgcl_for_each_held(F&& f) const {
            if (NodeBase* end = _sentinel.get()) {
                for (NodeBase* n = end->next.get(); n != end; n = n->next.get()) {
                    if (!f(static_cast<const void*>(&_value(n)), tracked_ptr<const void>(static_cast<const void*>(n)))) {
                        return false;
                    }
                }
            }
            return true;
        }

        SGCL_INLINE_HOT static bool _sgcl_held_in(const list&, const void* node) noexcept {
            return static_cast<const NodeBase*>(node)->next.get() != nullptr;
        }

        friend struct detail::HeldAccess;

        // A run of new nodes not yet in any list, rooted by `first`. Until
        // it is linked in, its destructor destroys the elements and drops
        // the links, as _unlink does: a throwing element constructor leaves
        // the list as it was, and a stale word pointing at one node of the
        // run keeps no other.
        struct Chain {
            Link first;
            Link last;
            size_type count = 0;

            SGCL_INLINE_HOT ~Chain() {
                _release(first.get(), nullptr);
            }

            template<class... A>
            void emplace_back(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
                Link node;
                _make_node(node, std::forward<A>(a)...);
                if (last) {
                    node->prev = last;
                    last->next = node;
                } else {
                    first = node;
                }
                last = node;
                ++count;
            }
        };

        // The nodes: the first, the end (the sentinel, made with the first
        // insertion), the nth from whichever end is nearer
        SGCL_INLINE_HOT NodeBase* _first() const noexcept {
            NodeBase* end = _sentinel.get();
            return end ? end->next.get() : nullptr;
        }

        SGCL_INLINE_HOT NodeBase* _end() noexcept {
            if (!_sentinel) {
                _sentinel = make_tracked<Sentinel>();
                NodeBase* end = _sentinel.get();
                end->prev = _sentinel;
                end->next = _sentinel;
            }
            return _sentinel.get();
        }

        // The node an iterator names; end() of a list that had no sentinel
        // yet is null and means the end.
        SGCL_INLINE_HOT NodeBase* _pos(const const_iterator& it) noexcept {
            NodeBase* end = _end();
            NodeBase* node = it._node;
            return node ? node : end;
        }

        NodeBase* _nth(size_type index) const noexcept {
            NodeBase* node = _sentinel.get();
            if (index < _size - index) {
                for (size_type i = 0; i <= index; ++i) {
                    node = node->next.get();
                }
            } else {
                for (size_type i = _size; i > index; --i) {
                    node = node->prev.get();
                }
            }
            return node;
        }

        // A node with its element constructed, held by `node`
        template<class... A>
        SGCL_INLINE_HOT static void _make_node(Link& node, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
            node = make_tracked<Node>();
            _slot(node.get()).construct(std::forward<A>(a)...);
        }

        // A node linked before pos; a chain of nodes likewise
        void _link(NodeBase* pos, const Link& node) noexcept {
            NodeBase* n = node.get();
            NodeBase* before = pos->prev.get();
            n->prev.reset(before);   // the neighbours are linked: one store each, no reload
            n->next.reset(pos);
            before->next = node;
            pos->prev = node;
            ++_size;
        }

        // A removed node loses its links as well: the stack is scanned
        // conservatively, and a stale word pointing at one dead node must
        // not keep a chain of them alive through it. A null store has no
        // write barrier.
        void _unlink(NodeBase* node) noexcept {
            NodeBase* prev = node->prev.get();
            NodeBase* next = node->next.get();
            prev->next = node->next;
            next->prev = node->prev;
            node->prev = nullptr;
            node->next = nullptr;
            --_size;
        }

        // Unlinks one linked node and destroys its element. The node is held
        // by a root of this frame meanwhile: the caller's raw pointer may
        // live in a register only, which the collector does not see, and
        // once unlinked the node has no other reference. The root is the
        // frame's word and the state Reachable together, which stays until
        // the cycle ends: the node is freed by a later cycle at the earliest.
        SGCL_INLINE_HOT void _erase_one(NodeBase* node) noexcept {
            detail::Anchor keep(node);
            _unlink(node);
            _slot(node).destroy();
        }

        NodeBase* _link_chain(NodeBase* pos, Chain& chain) noexcept {
            if (!chain.count) {
                return pos;
            }
            NodeBase* first = chain.first.get();
            NodeBase* last = chain.last.get();
            NodeBase* before = pos->prev.get();
            first->prev = pos->prev;
            last->next = before->next;
            before->next = chain.first;
            pos->prev = chain.last;
            _size += chain.count;
            chain.first = nullptr;
            return first;
        }

        // The insertions of several: the nodes made into a chain first,
        // rooted by it, linked in at once
        NodeBase* _insert_n(NodeBase* pos, size_type count, const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            Chain chain;
            for (; count; --count) {
                chain.emplace_back(value);
            }
            return _link_chain(pos, chain);
        }

        // The elements of a range in place of these: assigned over the old
        // ones, the rest inserted or erased; the end may be a sentinel
        template<class It, class S>
        void _assign_range(It first, S last) {
            NodeBase* end = _end();
            NodeBase* node = end->next.get();
            for (; first != last && node != end; ++first, node = node->next.get()) {
                _value(node) = *first;
            }
            if (node == end) {
                _insert_range(end, std::move(first), std::move(last));
            } else {
                _erase(node, end);
            }
        }

        // The elements of a range before pos (insert and the _range forms):
        // nothing made for an empty one, not even the sentinel
        template<class It, class S>
        SGCL_INLINE_HOT iterator _insert_from(const_iterator pos, It first, S last) {
            if (first == last) {
                return iterator(pos._node);
            }
            return iterator(_insert_range(_pos(pos), std::move(first), std::move(last)));
        }

        template<class It, class S>
        NodeBase* _insert_range(NodeBase* pos, It first, S last) {
            Chain chain;
            for (; first != last; ++first) {
                chain.emplace_back(*first);
            }
            return _link_chain(pos, chain);
        }

        // [first, last) unlinked and their elements destroyed. A null
        // iterator is the end() of a list that had no sentinel yet: as the
        // start of a range it makes the range empty, as its end it means
        // the sentinel the list has by now.
        NodeBase* _erase(NodeBase* first, NodeBase* last) noexcept {
            if (!first) {
                return last;
            }
            if (!last) {
                last = _sentinel.get();
            }
            if (first == last) {
                return last;
            }
            detail::Anchor keep(first);   // rooted before the range leaves the list
            NodeBase* before = first->prev.get();
            before->next.reset(last);
            last->prev.reset(before);
            _size -= _release(first, last);
            return last;
        }

        // Destroys the elements of the detached nodes first..(last) and
        // drops their links (see _unlink); returns how many. Two roots of
        // this frame alternate along the walk: a node is rooted from before
        // its predecessor lets go of it, through its element's destructor
        // (user code, with the node reachable from nowhere else), until the
        // walk moves past it. One root would not do: moved on to the next
        // node before this one's destructor runs, it leaves the node to a
        // raw local, possibly a register, which is no root, and a sweep
        // could free and a later allocation reuse the node under the
        // destructor. The cost is one set_state<Reachable> per node (the
        // barrier's shade).
        static size_type _release(NodeBase* first, NodeBase* last) noexcept {
            if (detail::sweeping) [[unlikely]] {
                return _release_in_sweep(first, last);
            }
            detail::Anchor a(first);
            detail::Anchor b(nullptr);
            detail::Anchor* held = &a;    // the root of the node being released
            detail::Anchor* ahead = &b;   // the root of the one after it
            size_type count = 0;
            NodeBase* node = first;
            while (node != last) {
                NodeBase* next = node->next.get();
                ahead->reset(next);   // the next one rooted before this one lets go of it
                node->prev = nullptr;
                node->next = nullptr;
                _slot(node).destroy();
                std::swap(held, ahead);   // the next one's root stays; the other is free for the one after
                node = next;
                ++count;
            }
            return count;
        }

        // _release on a sweeping thread: the nodes may be garbage of this
        // sweep (~list), so no anchor (a state stored on a dying slot) and
        // no barrier; nothing runs concurrently on a node (it has no destroy
        // function). The walk also stops at a null link: the list handed
        // to the work list in a sweep is walked once more by its record's
        // destructor (nested_destroy.h: run_storage).
        static size_type _release_in_sweep(NodeBase* first, NodeBase* last) noexcept {
            size_type count = 0;
            for (NodeBase* node = first; node && node != last; ++count) {
                detail::acquire_dying(node);
                NodeBase* next = node->next.get();
                node->prev = nullptr;
                node->next = nullptr;
                _slot(node).destroy();
                node = next;
            }
            return count;
        }

        // Every element destroyed and every node let go of (clear, the
        // destructor). An element that holds a container destroys it
        // inside this call: past the nesting depth the nodes and the
        // sentinel go to the thread's work list in a list of their own,
        // this one left without a sentinel (detail/nested_destroy.h); on a
        // sweeping thread too, the word moved without the barrier
        SGCL_INLINE_HOT void _destroy_all() noexcept {
            NodeBase* end = _sentinel.get();
            if (end) {
                if constexpr(detail::DestroysNested<T>) {
                    if (_size) {
                        detail::destroy_nested<list, &list::_destroy_detached>(
                            [&]() noexcept { _size -= _release(end->next.get(), end); },
                            [&](list& to) noexcept { swap(to); },
                            [&](list& to) noexcept { _detach_in_sweep(to); });
                    }
                } else {
                    _size -= _release(end->next.get(), end);
                }
            }
        }

        // The sentinel let go of, its links nulled first: it has no
        // destructor to null them, and the next object of its type is made
        // on its slot without zeroing (maker.h: _init)
        SGCL_INLINE_HOT void _drop_sentinel() noexcept {
            if (NodeBase* end = _sentinel.get()) {
                end->prev = nullptr;
                end->next = nullptr;
                _sentinel = nullptr;
            }
        }

        // The sentinel moved into the empty `to` in a sweep, where it may
        // die with this list's managed object: no barrier, which would
        // store a state on a dying slot (no marking runs during a sweep)
        void _detach_in_sweep(list& to) noexcept {
            to._sentinel.store(_sentinel, barrier::off);
            _sentinel = nullptr;
            to._size = _size;
            _size = 0;
        }

        // The elements of a list handed to the work list
        static void _destroy_detached(list& l) noexcept {
            NodeBase* end = l._sentinel.get();
            l._size -= _release(end->next.get(), end);
        }

        // Moves the nodes first..last (inclusive) in front of pos, within
        // one list or between two; the sizes are the caller's. Every link
        // is copied from a link that already holds the target, so the only
        // temporaries are the two that break the cycle of six stores.
        static void _transfer(NodeBase* pos, NodeBase* first, NodeBase* last) noexcept {
            NodeBase* after = last->next.get();
            if (pos == first || pos == after) {
                return;
            }
            NodeBase* source = first->prev.get();
            NodeBase* before = pos->prev.get();
            Link f = source->next;
            Link l = after->prev;
            source->next = last->next;
            after->prev = first->prev;
            first->prev = pos->prev;
            last->next = before->next;
            before->next = f;
            pos->prev = l;
        }

        // Sorts [first, last) of n nodes; returns its new first node. The
        // node `last` never moves, so the ranges stay well defined.
        template<class Compare>
        static NodeBase* _sort(NodeBase* first, NodeBase* last, size_type n, Compare& comp) {
            if (n < 2) {
                return first;
            }
            size_type half = n / 2;
            NodeBase* mid = first;
            for (size_type i = 0; i < half; ++i) {
                mid = mid->next.get();
            }
            first = _sort(first, mid, half, comp);
            mid = _sort(mid, last, n - half, comp);
            return _merge(first, mid, last, comp);
        }

        // Merges the adjacent sorted ranges [a, b) and [b, last) in place;
        // returns the first node of the result.
        template<class Compare>
        static NodeBase* _merge(NodeBase* a, NodeBase* b, NodeBase* last, Compare& comp) {
            NodeBase* first = a;
            while (a != b && b != last) {
                if (comp(_value(b), _value(a))) {
                    NodeBase* run_end = b->next.get();
                    while (run_end != last && comp(_value(run_end), _value(a))) {
                        run_end = run_end->next.get();
                    }
                    _transfer(a, b, run_end->prev.get());
                    if (a == first) {
                        first = b;
                    }
                    b = run_end;
                } else {
                    a = a->next.get();
                }
            }
            return first;
        }
    };

    template<class T>
    SGCL_INLINE_HOT void swap(list<T>& lhs, list<T>& rhs) noexcept {
        lhs.swap(rhs);
    }

    template<std::input_iterator InputIt> list(InputIt, InputIt) -> list<std::iter_value_t<InputIt>>;

    template<std::ranges::input_range R> list(from_range_t, R&&) -> list<std::ranges::range_value_t<R>>;

    template<typename T>
    class list<unique_ptr<T>>
    : public std::list<unique_ptr<T>> {
    public:
        using std::list<unique_ptr<T>>::list;
    };

    // A value of the element type goes through remove, which erases an
    // element the value refers to last, after the comparisons that read it
    // (erase(l, l.front()))
    template<class T, class U>
    SGCL_INLINE_HOT typename list<T>::size_type erase(list<T>& c, const U& value) noexcept(detail::nothrow_equal<T, U>) {
        if constexpr(std::is_same_v<std::remove_cv_t<U>, T>) {
            return c.remove(value);
        } else {
            return c.remove_if([&](const T& element) noexcept(detail::nothrow_equal<T, U>) { return element == value; });
        }
    }

    template<class T, class Pred>
    SGCL_INLINE_HOT typename list<T>::size_type erase_if(list<T>& c, Pred pred) noexcept(noexcept(c.remove_if(pred))) {
        return c.remove_if(pred);
    }
}

namespace std {
    using sgcl::erase;
    using sgcl::erase_if;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::list<int>) == 16);
    static_assert(alignof(sgcl::list<int>) == 8);
}
#endif
// ABI layout end
