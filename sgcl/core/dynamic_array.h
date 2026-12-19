//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/contiguous_iterator.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/held_access.h>
#include <sgcl/core/detail/nested_destroy.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/type_info.h>
#include <sgcl/core/mixin/mixin.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/types.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/core/vector.h>

#include <limits>
#include <new>
#include <ranges>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1 {
    // dynamic_array<T>: an array whose size is a value, fixed when it is
    // created and never changed after — Java's `new T[n]`, C#'s `T[]`;
    // std::dynarray was to be this. A handle of two words (a tracked
    // pointer to the first element, the count) that lives on a stack or
    // inside a managed object; the elements live in a managed buffer that
    // the collector reclaims, with the elements, once nothing refers to
    // it. What it has that vector has not: the buffer never moves, so a
    // pointer, an iterator or a slice to an element is valid for as long
    // as the array is, and a field of this type says in its type that it
    // does not grow (the rings of channel and broadcast, the buckets of
    // split_list). Copying copies the elements into a buffer of its own;
    // moving passes the buffer on. The buffer is referenced only through
    // the pointer to its first element: a pointer to an element does not
    // keep it, like with vector (README, "Containers"). array<T, N> is
    // the inline one, N in the type.
    template<class T>
    class dynamic_array
    : public mixin::comparable<dynamic_array<T>, T>
    , public mixin::container_ops<dynamic_array<T>, T> {
    public:
        using families = detail::BufferFamilies<T>;   // contiguous, sequence, ordered, elements<T>; bytes for byte elements (DESIGN 744)
        using value_type = T;
        using reference = T&;
        using const_reference = const T&;
        using pointer = T*;
        using const_pointer = const T*;
        using size_type = size_t;
        using difference_type = ptrdiff_t;
        using iterator = detail::ContiguousIterator<value_type>;
        using const_iterator = detail::ContiguousIterator<const value_type>;
        using reverse_iterator = std::reverse_iterator<iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;

        dynamic_array() noexcept = default;

        explicit dynamic_array(size_type count) {
            if (count) {
                _check_size(count);
                auto data = _allocate(count);
                if constexpr(detail::TypeInfo<T>::IsTracked) {
                    (void)data;
                    _size = count;   // zeroed: null tracked pointers already
                } else if constexpr(_zero_is_value()) {
                    detail::fill_bytes(static_cast<void*>(data), 0, count * sizeof(T));
                    _size = count;
                } else {
                    _build(data, count, [](T* p) { _make_at(p); }, [] {});
                }
            }
        }

        dynamic_array(size_type count, const T& value) {
            if (count) {
                _check_size(count);
                auto data = _allocate(count);
                if constexpr(sizeof(T) == 1 && std::is_trivially_copyable_v<T> && !detail::TypeInfo<T>::MayContainTracked) {
                    // one fill (vector.h: _build_fill)
                    unsigned char byte;
                    std::memcpy(&byte, std::addressof(value), 1);
                    detail::fill_bytes(static_cast<void*>(data), byte, count);
                    _size = count;
                } else {
                    _build(data, count, [&](T* p) { _make_at(p, value); }, [] {});
                }
            }
        }

        template<std::input_iterator InputIt> SGCL_INLINE_HOT dynamic_array(InputIt first, InputIt last) { _construct_range(std::move(first), std::move(last)); }

        // From a range of what the elements are made of (the pieces of a
        // string, a view, another container), as C++23's from_range and
        // every other sequence, its one form (DESIGN 1021). The end may be
        // a sentinel
        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT dynamic_array(from_range_t, R&& r) { _construct_range(std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT dynamic_array(std::initializer_list<T> ilist)
        : dynamic_array(ilist.begin(), ilist.end()) {
        }

        SGCL_INLINE_HOT dynamic_array(const dynamic_array& other)
        : dynamic_array(other.begin(), other.end()) {
        }

        SGCL_INLINE_HOT dynamic_array(dynamic_array&& other) noexcept
        : _ptr(other._ptr)
        , _size(other._size) {
            other._ptr = nullptr;
            other._size = 0;
        }

        // The elements die with the handle, wherever it dies (vector.h:
        // ~vector); the buffer is freed by the collector, never destroyed.
        SGCL_INLINE_HOT ~dynamic_array() {
            _destroy_all();
        }

        SGCL_INLINE_HOT dynamic_array& operator=(const dynamic_array& other) {
            if (this != &other) {
                if (size() == other.size()) {
                    std::copy(other.begin(), other.end(), begin());
                } else {
                    dynamic_array copy(other);
                    swap(copy);
                }
            }
            return *this;
        }

        dynamic_array& operator=(dynamic_array&& other) noexcept {
            if (this != &other) {
                _destroy_all();
                _ptr = other._ptr;
                _size = other._size;
                other._ptr = nullptr;
                other._size = 0;
            }
            return *this;
        }

        SGCL_INLINE_HOT dynamic_array& operator=(std::initializer_list<T> ilist) {
            dynamic_array fresh(ilist);
            swap(fresh);
            return *this;
        }

        SGCL_INLINE_HOT reference at(size_type pos) {
            if (pos >= size()) {
                throw out_of_range("sgcl::dynamic_array::at");
            }
            return _values()[pos];
        }

        SGCL_INLINE_HOT const_reference at(size_type pos) const {
            if (pos >= size()) {
                throw out_of_range("sgcl::dynamic_array::at");
            }
            return _values()[pos];
        }

        SGCL_INLINE_HOT reference operator[](size_type pos) noexcept {
            return _values()[pos];
        }

        SGCL_INLINE_HOT const_reference operator[](size_type pos) const noexcept {
            return _values()[pos];
        }

        SGCL_INLINE_HOT reference front() noexcept {
            return _values()[0];
        }

        SGCL_INLINE_HOT const_reference front() const noexcept {
            return _values()[0];
        }

        SGCL_INLINE_HOT reference back() noexcept {
            return _values()[size() - 1];
        }

        SGCL_INLINE_HOT const_reference back() const noexcept {
            return _values()[size() - 1];
        }

        SGCL_INLINE_HOT T* data() noexcept {
            return _values();
        }

        SGCL_INLINE_HOT const T* data() const noexcept {
            return _values();
        }

        // The elements as a slice that holds the buffer (slice.h): valid
        // for as long as the array is, and past it, the buffer never
        // moving
        SGCL_INLINE_HOT slice<T> as_slice() noexcept {
            return slice<T>(_ptr, _values(), _values() + _size);
        }

        SGCL_INLINE_HOT slice<const T> as_slice() const noexcept {
            return slice<const T>(_ptr, _values(), _values() + _size);
        }

        // The bytes of a buffer of bytes as a span (family::bytes' as_span()),
        // living as long as the elements do
        SGCL_INLINE_HOT span<const byte> as_span() const noexcept requires std::is_same_v<T, byte> {
            return span<const byte>(_values(), _size);   // no slice made: no owner copied, no barrier
        }

        SGCL_INLINE_HOT slice<T> as_slice(size_type pos, size_type n = size_type(-1)) {
            if (pos > _size) {
                throw out_of_range("sgcl::dynamic_array::as_slice");
            }
            return slice<T>(_ptr, _values() + pos, _values() + pos + std::min(n, _size - pos));
        }

        SGCL_INLINE_HOT slice<const T> as_slice(size_type pos, size_type n = size_type(-1)) const {
            if (pos > _size) {
                throw out_of_range("sgcl::dynamic_array::as_slice");
            }
            return slice<const T>(_ptr, _values() + pos, _values() + pos + std::min(n, _size - pos));
        }

        SGCL_INLINE_HOT operator slice<T>() noexcept {
            return as_slice();
        }

        SGCL_INLINE_HOT operator slice<const T>() const noexcept {
            return as_slice();
        }

        SGCL_INLINE_HOT iterator begin() noexcept {
            return iterator(_values());
        }

        SGCL_INLINE_HOT const_iterator begin() const noexcept {
            return const_iterator(_values());
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept {
            return begin();
        }

        SGCL_INLINE_HOT iterator end() noexcept {
            return iterator(_values() + size());
        }

        SGCL_INLINE_HOT const_iterator end() const noexcept {
            return const_iterator(_values() + size());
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
            return size() == 0;
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT size_type max_size() const noexcept {
            return (size_type)std::numeric_limits<difference_type>::max() / sizeof(T);
        }

        SGCL_INLINE_HOT void swap(dynamic_array& other) noexcept {
            _ptr.swap(other._ptr);
            std::swap(_size, other._size);
        }

        SGCL_INLINE_HOT friend void swap(dynamic_array& l, dynamic_array& r) noexcept {
            l.swap(r);
        }

    private:
        friend struct detail::HeldAccess;

        // The count's and the first element's words, for a walk that finds
        // an element's place again with no call (detail::HeldAccess,
        // detail::contiguous_place; DESIGN 1511). SgclContiguous names the
        // class whose offsets these are: a class derived from this one
        // (another layout) is not taken for it
        using SgclContiguous = dynamic_array;

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
        static constexpr signed char _sgcl_count_at() noexcept {
            return static_cast<signed char>(offsetof(dynamic_array, _size));
        }

        static constexpr signed char _sgcl_data_at() noexcept {
            return static_cast<signed char>(offsetof(dynamic_array, _ptr));
        }
#pragma GCC diagnostic pop

        // The elements of a range, into an array being constructed; the end
        // may be a sentinel (the constructors from a range)
        template<class It, class S>
        void _construct_range(It first, S last) {
            if constexpr(std::forward_iterator<It>) {
                auto count = (size_type)std::ranges::distance(first, last);
                if (count) {
                    _check_size(count);
                    auto data = _allocate(count);
                    if constexpr(std::contiguous_iterator<It> && std::is_same_v<std::iter_value_t<It>, std::remove_cv_t<T>> && std::is_trivially_copyable_v<T> && !detail::TypeInfo<T>::MayContainTracked) {
                        // plain elements of T from contiguous memory into a
                        // fresh buffer: one copy from libc's lengths on
                        // (vector.h: _construct_range)
                        if (count * sizeof(T) >= detail::CopyLibcFrom) {
                            detail::copy_bytes(static_cast<void*>(data), std::to_address(first), count * sizeof(T));
                            _size = count;
                            return;
                        }
                    }
                    auto it = first;   // a local: the parameter may be the caller's memory, which an element may alias (vector.h: _build_from)
                    _build(data, count, [&](T* p) { _make_at(p, *it); }, [&] { ++it; });
                }
            } else {
                // single pass: the count is not known in advance
                vector<T> collected;
                for (; first != last; ++first) {
                    collected.emplace_back(*first);
                }
                *this = dynamic_array(std::make_move_iterator(collected.begin()), std::make_move_iterator(collected.end()));
            }
        }

        // Two words: the first element and the count (a size class may
        // give the buffer more room than asked; the count is the handle's).
        tracked_ptr<T> _ptr;
        size_type _size = 0;

        SGCL_INLINE_HOT T* _data() const noexcept {
            return _ptr.get_plain();   // this thread's own buffer: a plain load
        }

        SGCL_INLINE_HOT void _check_size(size_type n) const {
            if (n > max_size()) {
                throw length_error("sgcl::dynamic_array");
            }
        }

        SGCL_INLINE_HOT T* _values() const noexcept {
            return _data();
        }

        SGCL_INLINE_HOT T* _allocate(size_type n) {
            _ptr = unique_ptr<T>(detail::Maker<T[]>::make_tracked_data(n));
            return _data();
        }

        // An element at p from the arguments; with none, value-initialized
        // (T(): zero for a trivial type), as std's containers do. Not the
        // maker's `new T`: a buffer of a type without tracked pointers is
        // not zeroed when it is issued, and a slot of a pool or a range of
        // pages holds what its last user left there (maker.h), so a
        // default-initialized trivial element would be those bytes
        template<class... A>
        SGCL_INLINE_HOT static void _make_at(T* p, A&&... a) {
            if constexpr(sizeof...(A) == 0) {
                ::new (static_cast<void*>(p)) std::remove_cv_t<T>();
            } else {
                detail::Maker<T>::construct(p, std::forward<A>(a)...);
            }
        }

        // Elements [from, to) value-initialized, the count raised once: a
        // trivial type that holds no tracked pointer is zeroed in one pass
        // (T() is zero for it), any other type constructed one by one
        SGCL_INLINE_HOT static constexpr bool _zero_is_value() noexcept {
            return std::is_trivially_default_constructible_v<T> && !detail::TypeInfo<T>::MayContainTracked && !std::is_member_pointer_v<T>;   // a null member pointer is not zero bytes (-1 on the Itanium ABI); a class holding one is not caught here
        }


        // A constructor's loop: `count` elements built at `data` by
        // make(p), with step() after each, counted in a local and the count
        // stored once, after the last (vector.h: _build; a byte type may
        // alias the count, which then is stored after every element). An
        // element that throws takes the ones built before it with it (the
        // destructor will not run; the buffer is the collector's).
        template<class Make, class Step>
        void _build(T* data, size_type count, Make make, Step step) {
            size_type i = 0;
            try {
                for (; i < count; step()) {
                    make(data + i);
                    ++i;
                }
            } catch (...) {
                if constexpr(!std::is_trivially_destructible_v<T> && !detail::TypeInfo<T>::IsTracked) {
                    for (; i > 0; --i) {
                        detail::Maker<T>::destroy(data + i - 1);
                    }
                }
                throw;
            }
            _size = count;
        }

        // An element that holds a container destroys it inside this call:
        // past the nesting depth the buffer goes to the thread's work list
        // in an array of its own, this one left empty (vector.h:
        // _destroy_all, detail/nested_destroy.h); on a sweeping thread too,
        // the words moved without the barrier (vector.h: _detach_in_sweep)
        void _destroy_all() noexcept {
            if constexpr(detail::DestroysNested<T>) {
                if (_size) {
                    detail::destroy_nested<dynamic_array, &dynamic_array::_destroy_detached>(
                        [this]() noexcept { _destroy_elements(); },
                        [this](dynamic_array& to) noexcept { swap(to); },
                        [this](dynamic_array& to) noexcept {
                            to._ptr.store(_ptr, barrier::off);
                            _ptr = nullptr;
                            to._size = _size;
                            _size = 0;
                        });
                }
            } else {
                _destroy_elements();
            }
        }

        static void _destroy_detached(dynamic_array& a) noexcept {
            a._destroy_elements();
        }

        void _destroy_elements() noexcept {   // vector.h: _destroy_range
            if constexpr(!std::is_trivially_destructible_v<T> && !detail::TypeInfo<T>::IsTracked) {
                auto data = _data();
                for (auto i = _size; i > 0; --i) {
                    detail::Maker<T>::destroy(data + i - 1);
                }
            }
            _size = 0;
        }
    };

    template<std::input_iterator InputIt> dynamic_array(InputIt, InputIt) -> dynamic_array<std::iter_value_t<InputIt>>;

    template<std::ranges::input_range R> dynamic_array(from_range_t, R&&) -> dynamic_array<std::ranges::range_value_t<R>>;
}
