//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/nested_destroy.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/slot.h>
#include <sgcl/core/detail/type_info.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mixin/mixin.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/types.h>
#include <sgcl/core/unique_ptr.h>

#include <algorithm>
#include <bit>
#include <cassert>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>
#include <ranges>

namespace sgcl::inline v1 {
    namespace detail {
        // A block of a deque: storage for N elements, which the deque
        // constructs and destroys itself, as it pushes and pops, at erase,
        // clear and assignment and in its own destructor, wherever that
        // runs (DESIGN 637, 668). The block is the collector's: its
        // destructor is deleted, so the engine has no destroy function for
        // it and frees a dead block running nothing, in any order (slot.h):
        // the elements, in a union, are never destroyed by the block, and a
        // deque dying in a sweep beside its blocks reads them intact, their
        // memory kept until the sweep's end. A type of its own per element
        // type (the pointer maps are per type). The elements come first, so
        // that a pointer to the block is a pointer to its first slot. The
        // page is zeroed when this type takes it from the heap and a
        // destroyed element's tracked pointers are null again (maker.h:
        // _init), so the pointer map of the block never meets a stale
        // pointer in an unconstructed slot.
        template<class T, size_t N>
        struct DequeBlock {
            union {
                T elems[N];
            };
            // Eight bytes past the elements, never read or written: the
            // block keeps the size it had with its range fields (4104
            // bytes of longs, 15 to a page). Blocks of exactly 4096 bytes,
            // 16 to a page, took a deque popped at both ends in turn from
            // 1.6 to 2.5 ns a pop in most runs, for 6 % of its memory
            // (DESIGN 668)
            uint32_t pad[2];

            SGCL_INLINE_HOT DequeBlock() noexcept {
            }

            DequeBlock(const DequeBlock&) = delete;
            DequeBlock& operator=(const DequeBlock&) = delete;
            ~DequeBlock() = delete;
        };

        // A block may hold pointers only when its elements may: a block of
        // plain data is not scanned.
        template<class T, size_t N>
        struct MayContainTracked<DequeBlock<T, N>> {
            static constexpr auto value = MayContainTracked<T>::value;
        };
    }

    // Elements live in blocks on the managed heap, addressed through a
    // managed array of block pointers (the map). The deque constructs and
    // destroys its elements itself, at insert and erase time, as std::deque
    // does; the blocks and the maps are reclaimed by the collector once
    // nothing points at them. A map that is outgrown is replaced by a
    // fresh one (never shifted in place). A block that becomes empty stays
    // in the map as the spare block of its end, ready for the next push
    // there or, moved across, at the other end, so that a window of
    // elements travelling through the deque allocates no blocks; an older
    // spare at the same end goes, and every block goes when the deque
    // becomes empty. The non-null entries of the map are thus the blocks
    // holding elements plus at most one spare before them and one after;
    // one more entry, always null, follows the last, so that an iterator
    // stepping onto the end at a block boundary reads an entry. An empty
    // deque starts at a block boundary.
    //
    // An iterator is raw: a pointer to the map, the index of its slot and
    // a pointer to the element, so that a step within a block and the
    // access are plain loads, and a step across a boundary one load of
    // the map. The deque object roots the map and, through it, the
    // blocks, and an iterator in a frame roots them too, since the
    // collector scans the stacks conservatively. Copying an iterator costs
    // nothing and it may live anywhere, in a std::vector too. Invalidation
    // follows std::deque: an insertion or erasure at either end keeps
    // references valid but invalidates iterators, and any other insertion
    // or erasure invalidates both; an invalid iterator must not be used,
    // as in std.
    template<class T>
    class deque
    : public mixin::comparable<deque<T>, T>
    , public mixin::container_ops<deque<T>, T> {
        static constexpr size_t BlockSize = std::bit_floor(std::max<size_t>(1, 4096 / sizeof(T)));

        using Block = detail::DequeBlock<T, BlockSize>;
        using BlockPtr = tracked_ptr<Block>;
        using MapPtr = tracked_ptr<tracked_ptr<Block>>;

        template<class U>
        class Iterator {
        public:
            using iterator_category = std::random_access_iterator_tag;
            using iterator_concept = std::random_access_iterator_tag;
            using value_type = std::remove_const_t<U>;
            using difference_type = ptrdiff_t;
            using pointer = U*;
            using reference = U&;

            SGCL_INLINE_HOT Iterator() noexcept
            : _map(nullptr)
            , _index(0)
            , _elem(nullptr) {
            }

            Iterator(const Iterator&) = default;
            Iterator& operator=(const Iterator&) = default;

            // A dead iterator does not keep its map or block alive: the
            // collector scans the stack conservatively, and a temporary
            // left behind in a frame would count as a root until the word
            // is overwritten.
            SGCL_INLINE_HOT ~Iterator() noexcept {
                _map = nullptr;
                _elem = nullptr;
            }

            SGCL_INLINE_HOT reference operator*() const noexcept {
                return *_elem;
            }

            SGCL_INLINE_HOT pointer operator->() const noexcept {
                return _elem;
            }

            SGCL_INLINE_HOT reference operator[](difference_type n) const noexcept {
                return *_elem_at(_index + n);
            }

            SGCL_INLINE_HOT Iterator& operator++() noexcept {
                ++_index;
                if (_index % BlockSize) {
                    ++_elem;
                } else {
                    _elem = _block(_index);
                }
                return *this;
            }

            SGCL_INLINE_HOT Iterator operator++(int) noexcept {
                Iterator tmp = *this;
                ++*this;
                return tmp;
            }

            SGCL_INLINE_HOT Iterator& operator--() noexcept {
                if (_index % BlockSize) {
                    --_elem;
                } else {
                    _elem = _block(_index - 1) + (BlockSize - 1);
                }
                --_index;
                return *this;
            }

            SGCL_INLINE_HOT Iterator operator--(int) noexcept {
                Iterator tmp = *this;
                --*this;
                return tmp;
            }

            SGCL_INLINE_HOT Iterator& operator+=(difference_type n) noexcept {
                _index += n;
                _elem = _elem_at(_index);
                return *this;
            }

            SGCL_INLINE_HOT Iterator& operator-=(difference_type n) noexcept {
                _index -= n;
                _elem = _elem_at(_index);
                return *this;
            }

            SGCL_INLINE_HOT Iterator operator+(difference_type n) const noexcept {
                return Iterator(_map, _index + n);
            }

            SGCL_INLINE_HOT Iterator operator-(difference_type n) const noexcept {
                return Iterator(_map, _index - n);
            }

            SGCL_INLINE_HOT friend Iterator operator+(difference_type n, const Iterator& i) noexcept {
                return i + n;
            }

            SGCL_INLINE_HOT difference_type operator-(const Iterator& other) const noexcept {
                return difference_type(_index) - difference_type(other._index);
            }

            SGCL_INLINE_HOT operator Iterator<const value_type>() const noexcept {
                return Iterator<const value_type>(_map, _index, _elem);
            }

        private:
            // Without a map (an empty deque that never held anything) the
            // iterator is the end, whatever the index: begin() + 0,
            // `it += 0` and the like read no entry (_block below)
            SGCL_INLINE_HOT Iterator(BlockPtr* map, size_t index) noexcept
            : _map(map)
            , _index(index)
            , _elem(_elem_at(index)) {
            }

            SGCL_INLINE_HOT Iterator(BlockPtr* map, size_t index, value_type* elem) noexcept
            : _map(map)
            , _index(index)
            , _elem(elem) {
            }

            // The first slot of the block holding the slot `index`: one
            // plain load of the map; null when the block is not allocated,
            // which is the end at a block boundary, and when there is no
            // map at all (the end of a deque that never held anything).
            SGCL_INLINE_HOT value_type* _block(size_t index) const noexcept {
                return _map ? reinterpret_cast<value_type*>(_map[index / BlockSize].get()) : nullptr;
            }

            // The slot `index`, or null for an end whose block is not
            // there: no arithmetic on a null block (the end's _elem is
            // null, compared by index and never dereferenced)
            SGCL_INLINE_HOT value_type* _elem_at(size_t index) const noexcept {
                value_type* b = _block(index);
                return b ? b + index % BlockSize : nullptr;
            }

            BlockPtr* _map;
            size_t _index;
            value_type* _elem;

            SGCL_INLINE_HOT friend bool operator==(const Iterator& lhs, const Iterator& rhs) noexcept {
                return lhs._index == rhs._index;
            }

            SGCL_INLINE_HOT friend std::strong_ordering operator<=>(const Iterator& lhs, const Iterator& rhs) noexcept {
                return lhs._index <=> rhs._index;
            }

            template<class> friend class Iterator;
            template<class> friend class deque;
        };

    public:
        using families = sgcl::families<family::random_access<T>, family::sequence<T>, family::ordered<T>>;
        using value_type = T;
        using size_type = size_t;
        using difference_type = ptrdiff_t;
        using reference = T&;
        using const_reference = const T&;
        using pointer = T*;
        using const_pointer = const T*;
        using iterator = Iterator<T>;
        using const_iterator = Iterator<const T>;
        using reverse_iterator = std::reverse_iterator<iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;

        SGCL_INLINE_HOT deque() noexcept
        : _start(0)
        , _map_size(0)
        , _size(0) {
        }

        explicit deque(size_type count) requires std::default_initializable<T>
        : deque() {
            try {
                resize(count);
            }
            catch (...) {
                clear();
                throw;
            }
        }

        deque(size_type count, const T& value)
        : deque() {
            try {
                assign(count, value);
            }
            catch (...) {
                clear();
                throw;
            }
        }

        template<std::input_iterator InputIt> SGCL_INLINE_HOT deque(InputIt first, InputIt last) : deque() { _construct_range(std::move(first), std::move(last)); }

        // From a range of what the elements are made of (the pieces of a
        // string, a view, another container), as C++23's from_range, its
        // one form (DESIGN 1021). The end may be a sentinel
        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT deque(from_range_t, R&& r) : deque() { _construct_range(std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT deque(std::initializer_list<T> ilist)
        : deque(ilist.begin(), ilist.end()) {
        }

        SGCL_INLINE_HOT deque(const deque& other)
        : deque(other.begin(), other.end()) {
        }

        SGCL_INLINE_HOT deque(deque&& other) noexcept
        : _map(std::move(other._map))
        , _start(other._start)
        , _map_size(other._map_size)
        , _size(other._size) {
            other._map = nullptr;
            other._map_size = 0;
            other._start = 0;
            other._size = 0;
        }

        // The elements die here, wherever the deque dies: on a stack, or in
        // a sweep inside a managed object. Then its map and blocks may be
        // garbage of the same sweep: a block has no destroy function and
        // the map is a buffer, which the collector frees and never
        // destroys, so their memory stays as it is until the sweep's end
        // and the elements are intact until this runs, whatever thread the
        // sweep is on (_destroy_all).
        SGCL_INLINE_HOT ~deque() {
            static_assert(detail::NoDestroyFunction<Block>, "a block of a deque has no destructor (slot.h)");
            if (_map) {
                _destroy_all();
            }
        }

        SGCL_INLINE_HOT deque& operator=(const deque& other) {
            if (this != &other) {
                assign(other.begin(), other.end());
            }
            return *this;
        }

        deque& operator=(deque&& other) noexcept {
            if (this != &other) {
                clear();
                _map = other._map;
                _map_size = other._map_size;
                _start = other._start;
                _size = other._size;
                other._map = nullptr;
                other._map_size = 0;
                other._start = 0;
                other._size = 0;
            }
            return *this;
        }

        SGCL_INLINE_HOT deque& operator=(std::initializer_list<T> ilist) {
            assign(ilist);
            return *this;
        }

        void assign(size_type count, const T& value) {
            _check_size(count);
            size_type i = 0;
            for (; i < count && i < _size; ++i) {
                _elem(i) = value;
            }
            while (_size > count) {
                pop_back();
            }
            for (; i < count; ++i) {
                push_back(value);
            }
        }

        template<std::input_iterator InputIt> SGCL_INLINE_HOT void assign(InputIt first, InputIt last) { _assign_range(std::move(first), std::move(last)); }

        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT void assign_range(R&& r) { _assign_range(std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT void assign(std::initializer_list<T> ilist) {
            assign(ilist.begin(), ilist.end());
        }

        SGCL_INLINE_HOT reference at(size_type pos) {
            if (pos >= _size) {
                throw out_of_range("sgcl::deque::at");
            }
            return _value(pos);
        }

        SGCL_INLINE_HOT const_reference at(size_type pos) const {
            if (pos >= _size) {
                throw out_of_range("sgcl::deque::at");
            }
            return _value(pos);
        }

        SGCL_INLINE_HOT reference operator[](size_type pos) noexcept {
            return _value(pos);
        }

        SGCL_INLINE_HOT const_reference operator[](size_type pos) const noexcept {
            return _value(pos);
        }

        SGCL_INLINE_HOT reference front() noexcept {
            return _value(0);
        }

        SGCL_INLINE_HOT const_reference front() const noexcept {
            return _value(0);
        }

        SGCL_INLINE_HOT reference back() noexcept {
            return _value(_size - 1);
        }

        SGCL_INLINE_HOT const_reference back() const noexcept {
            return _value(_size - 1);
        }

        SGCL_INLINE_HOT iterator begin() noexcept {
            auto map = _map.get_plain();
            return map ? iterator(map, _start) : iterator();
        }

        SGCL_INLINE_HOT const_iterator begin() const noexcept {
            auto map = _map.get_plain();
            return map ? const_iterator(map, _start) : const_iterator();
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept {
            return begin();
        }

        SGCL_INLINE_HOT iterator end() noexcept {
            auto map = _map.get_plain();
            return map ? iterator(map, _start + _size) : iterator();
        }

        SGCL_INLINE_HOT const_iterator end() const noexcept {
            auto map = _map.get_plain();
            return map ? const_iterator(map, _start + _size) : const_iterator();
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

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT size_type max_size() const noexcept {
            return std::numeric_limits<difference_type>::max();
        }

        // Replaces the map by one holding exactly the blocks in use: the
        // spare blocks go.
        SGCL_INLINE_HOT void shrink_to_fit() noexcept {
            if (!_size) {
                clear();
                return;
            }
            auto used = _used_blocks();
            if (used < _map_size) {
                _reallocate_map(used, 0);
            }
        }

        SGCL_INLINE_HOT void clear() noexcept {
            if (_map) {
                _destroy_all();
            }
            _map = nullptr;
            _map_size = 0;
            _start = 0;
            _size = 0;
        }

        SGCL_INLINE_HOT iterator insert(const_iterator pos, const T& value) noexcept(_nothrow_insert<const T&>()) {
            return emplace(pos, value);
        }

        SGCL_INLINE_HOT iterator insert(const_iterator pos, T&& value) noexcept(_nothrow_insert<T&&>()) {
            return emplace(pos, std::move(value));
        }

        iterator insert(const_iterator pos, size_type count, const T& value) {
            size_type index = pos._index - _start;
            if (!count) {
                return begin() + index;
            }
            _check_size(count, _size);
            if (_inside(&value)) {   // an element of this deque: copied before anything moves
                T copy(value);
                return insert(pos, count, copy);
            }
            return _insert(index, count, true,
                [&] {
                    for (size_type i = 0; i < count; ++i) {
                        push_front(value);
                    }
                },
                [&] {
                    for (size_type i = 0; i < count; ++i) {
                        push_back(value);
                    }
                });
        }

        template<std::input_iterator InputIt> SGCL_INLINE_HOT iterator insert(const_iterator pos, InputIt first, InputIt last) { return _insert_range(pos, std::move(first), std::move(last)); }

        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT iterator insert_range(const_iterator pos, R&& r) { return _insert_range(pos, std::ranges::begin(r), std::ranges::end(r)); }

        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT void append_range(R&& r) { _insert_range(cend(), std::ranges::begin(r), std::ranges::end(r)); }

        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT void prepend_range(R&& r) { _insert_range(cbegin(), std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT iterator insert(const_iterator pos, std::initializer_list<T> ilist) {
            return insert(pos, ilist.begin(), ilist.end());
        }

        template<class... A>
        iterator emplace(const_iterator pos, A&&... a) noexcept(_nothrow_insert<A&&...>()) {
            size_type index = pos._index - _start;
            if (index == 0) {
                emplace_front(std::forward<A>(a)...);
                return begin();
            }
            if (index == _size) {
                emplace_back(std::forward<A>(a)...);
                return end() - 1;
            }
            T value(std::forward<A>(a)...);   // before anything moves: the arguments may refer into this deque
            if (index <= _size / 2) {
                emplace_front(std::move(front()));
                auto first = begin();
                std::move(first + 2, first + index + 1, first + 1);
                *(first + index) = std::move(value);
            } else {
                emplace_back(std::move(back()));
                auto first = begin();
                std::move_backward(first + index, first + _size - 2, first + _size - 1);
                *(first + index) = std::move(value);
            }
            return begin() + index;
        }

        // erase(end()) is a no-op that forms no iterator past the end: with
        // one element per block that would read the map entry past the
        // null one
        SGCL_INLINE_HOT iterator erase(const_iterator pos) noexcept(std::is_nothrow_move_assignable_v<T>) {
            return pos == cend() ? end() : erase(pos, pos + 1);
        }

        iterator erase(const_iterator first, const_iterator last) noexcept(std::is_nothrow_move_assignable_v<T>) {
            size_type index = first._index - _start;
            size_type count = last._index - first._index;
            if (index >= _size || !count) {
                return begin() + index;
            }
            if (index < _size - index - count) {
                std::move_backward(begin(), begin() + index, begin() + index + count);
                for (; count; --count) {
                    pop_front();
                }
            } else {
                std::move(begin() + index + count, end(), begin() + index);
                for (; count; --count) {
                    pop_back();
                }
            }
            return begin() + index;
        }

        SGCL_INLINE_HOT void push_back(const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            emplace_back(value);
        }

        SGCL_INLINE_HOT void push_back(T&& value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            emplace_back(std::move(value));
        }

        // The common case, a block at the end (the last one in use, or the
        // spare one): a load of the map, a load of the block, the
        // construction, the block's range, the size. The map at its end or
        // the block missing goes the slow way. The elements never move: only
        // the new one's construction may throw.
        template<class... A>
        reference emplace_back(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A&&...>) {
            auto index = _start + _size;
            if (index < _map_size * BlockSize) {
                auto block = _map.get()[index / BlockSize].get();
                if (block) {
                    auto& value = *::new (static_cast<void*>(block->elems + index % BlockSize)) T(std::forward<A>(a)...);
                    ++_size;
                    return value;
                }
            }
            return _emplace_back_slow(std::forward<A>(a)...);
        }

        // The element is destroyed first; a block left empty stays as the
        // spare of its end (the older spare goes) while the deque holds
        // elements, and every block goes when it holds none. A dropped
        // block is not touched again.
        void pop_back() noexcept {
            auto index = _start + _size - 1;
            auto offset = index % BlockSize;
            auto block = _map.get_plain()[index / BlockSize].get_plain();
            block->elems[offset].~T();
            --_size;
            if (!_size) {
                _drop_all_blocks(index / BlockSize);
            } else if (offset == 0) {
                _drop_block(index / BlockSize + 1);
            }
        }

        SGCL_INLINE_HOT void push_front(const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            emplace_front(value);
        }

        SGCL_INLINE_HOT void push_front(T&& value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            emplace_front(std::move(value));
        }

        template<class... A>
        reference emplace_front(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A&&...>) {
            if (_start) {
                auto index = _start - 1;
                auto block = _map.get_plain()[index / BlockSize].get_plain();
                if (block) {
                    auto& value = *::new (static_cast<void*>(block->elems + index % BlockSize)) T(std::forward<A>(a)...);
                    --_start;
                    ++_size;
                    return value;
                }
            }
            return _emplace_front_slow(std::forward<A>(a)...);
        }

        void pop_front() noexcept {
            auto index = _start;
            auto offset = index % BlockSize;
            auto block = _map.get_plain()[index / BlockSize].get_plain();
            block->elems[offset].~T();
            ++_start;
            --_size;
            if (!_size) {
                _drop_all_blocks(index / BlockSize);
            } else if (offset == BlockSize - 1) {
                _drop_block(index / BlockSize - 1);
            }
        }

        // A growth that throws pops what it pushed: the deque is left as it
        // was, as std's
        void resize(size_type count) requires std::default_initializable<T> {
            _check_size(count);
            while (_size > count) {
                pop_back();
            }
            if (_size < count) {
                auto push_all = [&] {
                    while (_size < count) {
                        emplace_back();
                    }
                };
                _guarded_back(push_all, _size);
            }
        }

        void resize(size_type count, const value_type& value) {
            _check_size(count);
            while (_size > count) {
                pop_back();
            }
            if (_size < count) {
                auto push_all = [&] {
                    while (_size < count) {
                        push_back(value);
                    }
                };
                _guarded_back(push_all, _size);
            }
        }

        SGCL_INLINE_HOT void swap(deque& other) noexcept {
            _map.swap(other._map);
            std::swap(_map_size, other._map_size);
            std::swap(_start, other._start);
            std::swap(_size, other._size);
        }

    private:
        // The elements of a range in place of these: assigned over the old
        // ones, the rest appended or popped; the end may be a sentinel
        template<class It, class S>
        void _assign_range(It first, S last) {
            size_type i = 0;
            for (; first != last && i < _size; ++first, ++i) {
                _elem(i) = *first;
            }
            while (_size > i) {
                pop_back();
            }
            for (; first != last; ++first) {
                emplace_back(*first);
            }
        }

        // The elements of a range inserted before pos (insert and the
        // _range forms); the end may be a sentinel
        template<class It, class S>
        iterator _insert_range(const_iterator pos, It first, S last) {
            size_type index = pos._index - _start;
            if constexpr (!std::forward_iterator<It>) {
                // single pass: the elements are collected first, so that
                // the count is known and a failure leaves the deque as it was
                deque tmp;
                tmp._assign_range(std::move(first), std::move(last));
                return insert(begin() + index, std::make_move_iterator(tmp.begin()), std::make_move_iterator(tmp.end()));
            } else {
                if (first == last) {
                    return begin() + index;
                }
                size_type count = size_type(std::ranges::distance(first, last));
                _check_size(count, _size);
                // At the front, a range walked backwards is pushed in its
                // order; a forward-only one is pushed as it comes and the
                // pushed elements reversed among themselves: either way the
                // elements already there keep their places, and references
                // to them stay valid
                return _insert(index, count, true,
                    [&] {
                        if constexpr (std::bidirectional_iterator<It> && std::same_as<It, S>) {
                            for (auto i = last; i != first;) {
                                emplace_front(*--i);
                            }
                        } else {
                            for (auto i = first; i != last; ++i) {
                                emplace_front(*i);
                            }
                            std::reverse(begin(), begin() + count);
                        }
                    },
                    [&] {
                        for (auto i = first; i != last; ++i) {
                            emplace_back(*i);
                        }
                    });
            }
        }

        // The elements of a range, into a deque being constructed (the
        // constructors from a range); the end may be a sentinel
        template<class It, class S>
        void _construct_range(It first, S last) {
            try {
                _assign_range(std::move(first), std::move(last));
            }
            catch (...) {
                clear();
                throw;
            }
        }

        tracked_ptr<BlockPtr> _map;   // the root
        // _start and _size apart: push_front changes both, and next to each
        // other clang's SLP vectorizer made the two one 16-byte load, add and
        // store, which cannot take the 8-byte store of _start a push_back had
        // just made from the store buffer and waited for it (push_back and
        // push_front in turn 2.9 -> 3.6 ns, 2.0 apart: DESIGN 458)
        size_t _start;      // slot index of the first element, at most _map_size * BlockSize
        size_t _map_size;   // entries in the map, not counting the null one past them
        size_t _size;

        // The map and the blocks are this thread's own (tracked_ptr.h:
        // get_plain): plain loads, which the compiler may keep in a loop
        SGCL_INLINE_HOT T& _elem(size_type i) const noexcept {
            auto index = _start + i;
            return _map.get_plain()[index / BlockSize].get_plain()->elems[index % BlockSize];
        }

        template<class D, class V>
        friend typename deque<D>::size_type erase(deque<D>& c, const V& value);

        // Whether p is one of the elements: a load of the map per block in
        // use, as the elements of a block are its first bytes
        bool _inside(const void* p) const noexcept {
            if (!_size) {
                return false;
            }
            auto map = _map.get_plain();
            for (auto block = _start / BlockSize, last = (_start + _size - 1) / BlockSize; block <= last; ++block) {
                if ((uintptr_t)p - (uintptr_t)map[block].get_plain() < sizeof(T) * BlockSize) {
                    return true;
                }
            }
            return false;
        }

        // The element at index i (one helper only: an overload taking an
        // element was ambiguous with this one for deque<size_t>)
        SGCL_INLINE_HOT T& _value(size_type i) const noexcept {
            return _elem(i);
        }

        // The blocks the elements occupy, and the spare ones at either end
        // of the map
        SGCL_INLINE_HOT size_t _used_blocks() const noexcept {
            return _size ? (_start + _size - 1) / BlockSize - _start / BlockSize + 1 : 0;
        }

        // The entries of the spare blocks: just before the first block in
        // use and just after the last one (out of the map's range when
        // there is no room for one). For an empty deque, at its block
        // boundary, the one after is the block of the boundary itself.
        SGCL_INLINE_HOT size_t _front_spare() const noexcept {
            return _start / BlockSize - 1;
        }

        SGCL_INLINE_HOT size_t _back_spare() const noexcept {
            return (_start + _size + BlockSize - 1) / BlockSize;
        }

        // A block let go of (its elements destroyed already): the map's
        // word nulled, the block is the collector's
        SGCL_INLINE_HOT void _drop_block(size_t block) noexcept {
            if (block < _map_size) {
                _map.get_plain()[block] = nullptr;
            }
        }

        // The deque is empty, its last element was in `block`: that block
        // and the spares go, and the deque starts at a block boundary.
        SGCL_INLINE_HOT void _drop_all_blocks(size_t block) noexcept {
            auto map = _map.get_plain();
            if (block >= 1) {
                map[block - 1] = nullptr;
            }
            map[block] = nullptr;
            if (block + 1 < _map_size) {
                map[block + 1] = nullptr;
            }
            _start = block * BlockSize;
        }

        // The map is at its end or the block is missing: the map grows if
        // it must, a block is found.
        template<class... A>
        SGCL_NOINLINE reference _emplace_back_slow(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A&&...>) {
            if (_start + _size == _map_size * BlockSize) {
                _grow_back();
            }
            auto& value = _construct_in_new_block(_start + _size, _front_spare(), std::forward<A>(a)...);
            ++_size;
            return value;
        }

        // The slow paths of the pushes, out of line: a block to make or the
        // map to grow at that end
        template<class... A>
        SGCL_NOINLINE reference _emplace_front_slow(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A&&...>) {
            if (!_start) {
                _grow_front();
            }
            auto& value = _construct_in_new_block(_start - 1, _back_spare(), std::forward<A>(a)...);
            --_start;
            ++_size;
            return value;
        }

        // The entry of the slot `index` is null: the spare block of the
        // other end, at the entry `spare` when there is one, moves in,
        // else a block is allocated; the element is constructed in it. The
        // block is dropped again when the constructor throws.
        template<class... A>
        reference _construct_in_new_block(size_t index, size_t spare, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A&&...>) {
            auto map = _map.get_plain();
            auto& entry = map[index / BlockSize];
            assert(!entry);
            if (spare < _map_size && map[spare]) {
                entry = map[spare];
                map[spare] = nullptr;
            } else {
                entry = make_tracked<Block>();
            }
            auto block = entry.get_plain();
            try {
                return *::new (static_cast<void*>(block->elems + index % BlockSize)) T(std::forward<A>(a)...);
            }
            catch (...) {
                entry = nullptr;
                throw;
            }
        }

        // An element inserted inside: constructed as a temporary, an end
        // element moved out by construction, the others shifted by
        // assignment
        template<class... A>
        SGCL_INLINE_HOT static constexpr bool _nothrow_insert() noexcept {
            return std::is_nothrow_constructible_v<T, A...> && std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T>;
        }

        // Every element destroyed (the destructor, clear, a move
        // assignment), on every thread, the sweeping one included: a block
        // has no destroy function, so nothing else destroys them, and in a
        // sweep (the destructor of a dying managed object) the map and the
        // blocks, garbage of the same sweep or not, are read through plain
        // loads and nothing is stored into them with the barrier. A
        // trivially destructible element has nothing to run: the blocks go
        // with the map as they are. An element that holds a container
        // destroys it inside this call: past the nesting depth the map goes
        // to the thread's work list in a deque of its own, this one left
        // empty (detail/nested_destroy.h); on a sweeping thread too, the
        // word moved without the barrier (_detach_in_sweep)
        SGCL_INLINE_HOT void _destroy_all() noexcept {
            if constexpr (!std::is_trivially_destructible_v<T>) {
                if constexpr(detail::DestroysNested<T>) {
                    if (_size) {
                        detail::destroy_nested<deque, &deque::_destroy_detached>(
                            [this]() noexcept { _destroy_elements(); },
                            [this](deque& to) noexcept { swap(to); },
                            [this](deque& to) noexcept { _detach_in_sweep(to); });
                    }
                } else {
                    _destroy_elements();
                }
            }
        }

        // The map moved into the empty `to` in a sweep, where it may die
        // with this deque's managed object: no barrier, which would store a
        // state on a dying buffer (no marking runs during a sweep)
        void _detach_in_sweep(deque& to) noexcept {
            to._map.store(_map, barrier::off);
            _map = nullptr;
            to._map_size = _map_size;
            to._start = _start;
            to._size = _size;
            _map_size = 0;
            _start = 0;
            _size = 0;
        }

        // The elements of a deque handed to the work list
        static void _destroy_detached(deque& d) noexcept {
            d._destroy_elements();
        }

        // Block by block, the map and the block loaded once per block; the
        // count is 0 after it, so that a later clear or destructor of this
        // deque (a record of the work list) destroys nothing again. In a
        // thread sanitizer build a block that may be garbage of this sweep
        // is acquired first (slot.h: acquire_dying)
        void _destroy_elements() noexcept {
            if constexpr (!std::is_trivially_destructible_v<T>) {
                auto map = _map.get_plain();
                for (auto index = _start, last = _start + _size; index < last;) {
                    auto block = map[index / BlockSize].get_plain();
                    detail::acquire_dying(block);
                    auto stop = std::min(last, (index / BlockSize + 1) * BlockSize);
                    for (; index < stop; ++index) {
                        block->elems[index % BlockSize].~T();
                    }
                }
                _size = 0;
            }
        }

        // A fresh map of `count` entries, plus the null one past them, with
        // the blocks in use at [first, first + used); the spare blocks
        // travel with them when the new map has room for them.
        void _reallocate_map(size_t count, size_t first) noexcept {
            auto used = _used_blocks();
            auto block = _start / BlockSize;
            auto old = _map.get_plain();
            bool with_front = first >= 1 && block >= 1 && old[block - 1];
            bool with_back = first + used < count && block + used < _map_size && old[block + used];
            MapPtr map = unique_ptr<BlockPtr>(detail::Maker<BlockPtr[]>::make_tracked_data(count + 1));
            auto src = old + block;
            auto dst = map.get_plain() + first;
            for (auto i = -ptrdiff_t(with_front), stop = ptrdiff_t(used + with_back); i < stop; ++i) {
                dst[i] = src[i];
            }
            _map = map;
            _map_size = count;
            _start = first * BlockSize + _start % BlockSize;
        }

        // Room for one more block at the back: the blocks in use are
        // recentred in the map when it is at most half full, else in a map
        // twice as large.
        SGCL_INLINE_HOT void _grow_back() noexcept {
            auto used = _used_blocks();
            auto count = _map_size >= 2 * (used + 1) ? _map_size : std::max(2 * _map_size, used + 3);
            _reallocate_map(count, (count - used) / 2);
        }

        // The map regrown or re-centred so that a block fits at that end
        SGCL_INLINE_HOT void _grow_front() noexcept {
            auto used = _used_blocks();
            auto count = _map_size >= 2 * (used + 1) ? _map_size : std::max(2 * _map_size, used + 3);
            _reallocate_map(count, (count - used + 1) / 2);
        }

        // A count of elements more than max_size() allows, beside `held`:
        // length_error before anything is built, as std's
        SGCL_INLINE_HOT void _check_size(size_type count, size_type held = 0) const {
            if (count > max_size() - held) {
                throw length_error("sgcl::deque");
            }
        }

        // Inserts `count` elements before `index`: they are pushed at the
        // nearer end (the front only when `can_front`) and rotated into
        // place. A push that throws is undone.
        template<class Front, class Back>
        iterator _insert(size_type index, size_type count, bool can_front, Front&& push_front_all, Back&& push_back_all) {
            auto old_size = _size;
            if (index == old_size) {
                _guarded_back(push_back_all, old_size);
            } else if (can_front && index <= old_size / 2) {
                _guarded_front(push_front_all, old_size);
                if (index) {
                    std::rotate(begin(), begin() + count, begin() + count + index);
                }
            } else {
                _guarded_back(push_back_all, old_size);
                std::rotate(begin() + index, begin() + old_size, end());
            }
            return begin() + index;
        }

        // A batch of pushes at one end; what was pushed is popped again if
        // one of them throws (the range and fill insertions at the ends)
        template<class F>
        void _guarded_back(F& push_all, size_type old_size) {
            try {
                push_all();
            }
            catch (...) {
                while (_size > old_size) {
                    pop_back();
                }
                throw;
            }
        }

        template<class F>
        void _guarded_front(F& push_all, size_type old_size) {
            try {
                push_all();
            }
            catch (...) {
                while (_size > old_size) {
                    pop_front();
                }
                throw;
            }
        }

    };

    template<std::input_iterator InputIt> deque(InputIt, InputIt) -> deque<std::iter_value_t<InputIt>>;

    template<std::ranges::input_range R> deque(from_range_t, R&&) -> deque<std::ranges::range_value_t<R>>;

    template<class T>
    class deque<unique_ptr<T>>
    : public std::deque<unique_ptr<T>> {
    public:
        using std::deque<unique_ptr<T>>::deque;
    };

    template<class T>
    SGCL_INLINE_HOT void swap(deque<T>& lhs, deque<T>& rhs) noexcept {
        lhs.swap(rhs);
    }

    template<class T, class Pred>
    SGCL_INLINE_HOT typename deque<T>::size_type erase_if(deque<T>& c, Pred pred) {
        auto it = std::remove_if(c.begin(), c.end(), pred);
        auto removed = c.end() - it;
        c.erase(it, c.end());
        return removed;
    }

    // `value` may be an element of c (erase(d, d[0])): remove_if moves the
    // elements over it, so that element is taken out of the comparison,
    // erased by its address, and the others are compared with its value
    // moved out (copied when its move may throw)
    template<class T, class U>
    inline typename deque<T>::size_type erase(deque<T>& c, const U& value) {
        if constexpr(std::is_same_v<std::remove_cv_t<U>, T>) {
            const T* p = std::addressof(value);
            if (c._inside(p)) {
                T kept(std::move_if_noexcept(const_cast<T&>(value)));
                return erase_if(c, [&](const T& e) { return std::addressof(e) == p || e == kept; });
            }
        }
        return erase_if(c, [&value](const T& v) { return v == value; });
    }
}

namespace std {
    using sgcl::erase;
    using sgcl::erase_if;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::deque<int>) == 32);
    static_assert(alignof(sgcl::deque<int>) == 8);
}
#endif
// ABI layout end
