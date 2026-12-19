//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>

#include <sgcl/core/detail/array_base.h>
#include <sgcl/core/detail/contiguous_iterator.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/held_access.h>
#include <sgcl/core/detail/nested_destroy.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/type_info.h>
#include <sgcl/core/detail/types.h>
#include <sgcl/core/mixin/mixin.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/types.h>
#include <sgcl/core/unique_ptr.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>
#include <vector>
#include <ranges>

namespace sgcl::inline v1 {
    namespace detail {
        struct VectorOverwrite;
        struct VectorRelease;
    }

    // std::vector over a managed buffer. The object is three words: a
    // tracked pointer to the first element, and copies of the size and
    // the capacity (below, _size); the buffer's header (detail::ArrayBase,
    // just before the elements) holds the capacity, by which the collector
    // traces the buffer. Which elements are constructed is the vector's
    // count: elements are constructed and destroyed in address order, and
    // the count equals the number of live elements whenever an operation
    // returns or throws (a batch of constructions, in a constructor,
    // assign, resize or an insertion, raises it once, after the last).
    //
    // An explicit removal (erase, pop_back, clear, resize, assign) destroys
    // the elements at once, like in std::vector. The vector destroys its
    // elements itself, always: on removal, on a reallocation (the moved-from
    // ones), in its destructor, wherever that runs. The collector never
    // destroys a buffer, it only frees one nobody refers to. A buffer is
    // referenced only through a pointer to its first element, the one the
    // vector holds: a pointer to an element does not keep the buffer, so it
    // dangles once the vector is gone, as in std (README, "Containers").
    // The buffer is held by a tracked_ptr, so the vector lives where one
    // may: on a stack or inside a managed object.
    template<class T>
    class vector
    : public mixin::comparable<vector<T>, T>
    , public mixin::container_ops<vector<T>, T> {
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

        vector() noexcept = default;

        SGCL_INLINE_HOT explicit vector(size_type count) {
            _construct_default(count);
        }

        SGCL_INLINE_HOT vector(size_type count, const T& value) {
            _construct_fill(count, value);
        }

        template<std::input_iterator InputIt>
        SGCL_INLINE_HOT vector(InputIt first, InputIt last) {
            _construct_range(first, last);
        }

        SGCL_INLINE_HOT vector(std::initializer_list<T> ilist)
        : vector(ilist.begin(), ilist.end()) {
        }

        // From a range of what the elements are made of (the pieces of a
        // string, a view, another container), as C++23's from_range, its
        // one form (DESIGN 1021): the elements convert implicitly, so
        // vector<vector<int>>(from_range, v) of a vector<int> is refused.
        // The end may be a sentinel; a sized or forward range is one buffer
        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT vector(from_range_t, R&& r) { _construct_range(std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT vector(const vector& other)
        : vector(other.begin(), other.end()) {
        }

        SGCL_INLINE_HOT vector(vector&& other) noexcept
        : _size(other._size)
        , _ptr(other._ptr)
        , _capacity(other._capacity) {
            other._ptr = nullptr;
            other._size = 0;
            other._capacity = 0;
        }

        // The elements die here, wherever the vector dies: on a stack, or
        // in a sweep inside a managed object. The buffer is the collector's
        // to free, never to destroy (array_base.h), so the elements are
        // intact until this runs, whatever thread the sweep is on.
        SGCL_INLINE_HOT ~vector() {
            _destroy_all([this]() noexcept { _destroy_range(_data(), _size); });
        }

        SGCL_INLINE_HOT vector& operator=(const vector& other) {
            if (this != &other) {
                assign(other.begin(), other.end());
            }
            return *this;
        }

        vector& operator=(vector&& other) noexcept {
            if (this != &other) {
                _destroy_all([this]() noexcept { _destroy_range(_data(), _size); });
                _ptr = other._ptr;
                _size = other._size;
                _capacity = other._capacity;
                other._ptr = nullptr;
                other._size = 0;
                other._capacity = 0;
            }
            return *this;
        }

        SGCL_INLINE_HOT vector& operator=(std::initializer_list<T> ilist) {
            assign(ilist.begin(), ilist.end());
            return *this;
        }

        void assign(size_type count, const T& value) {
            if (_inside(&value)) {
                T copy(value);
                assign(count, copy);
                return;
            }
            if (count > capacity()) {
                vector fresh(count, value);
                swap(fresh);
                return;
            }
            auto data = _data();
            auto s = size();
            auto n = std::min(s, count);
            for (size_type i = 0; i < n; ++i) {
                data[i] = value;
            }
            if (count > s) {
                _build_fill<true>(data + s, count - s, value);
            } else {
                _destroy(data + count, s - count);
            }
        }

        template<std::input_iterator InputIt> SGCL_INLINE_HOT void assign(InputIt first, InputIt last) { _assign_range(std::move(first), std::move(last)); }

        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT void assign_range(R&& r) { _assign_range(std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT void assign(std::initializer_list<T> ilist) {
            assign(ilist.begin(), ilist.end());
        }

        SGCL_INLINE_HOT reference at(size_type pos) {
            if (pos >= size()) {
                throw out_of_range("sgcl::vector::at");
            }
            return _values()[pos];
        }

        SGCL_INLINE_HOT const_reference at(size_type pos) const {
            if (pos >= size()) {
                throw out_of_range("sgcl::vector::at");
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

        // The elements as a slice that holds the buffer (slice.h): never on
        // freed memory, whatever the vector does next. The elements in it
        // are the vector's: a reallocation leaves the old buffer as it was
        // only for trivially copyable elements without tracked words and
        // for tracked pointers (_relocate copies their bytes); any other
        // element is moved (or copied) out and destroyed there, as the destructor,
        // erase and clear destroy theirs, so its slice is read only while
        // the vector neither reallocates nor removes it (a span's rule)
        SGCL_INLINE_HOT slice<T> as_slice() noexcept {
            return sgcl::detail::SliceAccess::held(_ptr, _values(), _values() + _size);
        }

        SGCL_INLINE_HOT slice<const T> as_slice() const noexcept {
            return sgcl::detail::SliceAccess::held(_ptr, static_cast<const T*>(_values()), static_cast<const T*>(_values() + _size));
        }

        // The bytes of a buffer of bytes as a span (family::bytes' as_span()),
        // living as long as the elements do
        SGCL_INLINE_HOT span<const byte> as_span() const noexcept requires std::is_same_v<T, byte> {
            return span<const byte>(_values(), _size);   // no slice made: no owner copied, no barrier
        }

        SGCL_INLINE_HOT slice<T> as_slice(size_type pos, size_type n = size_type(-1)) {
            if (pos > _size) {
                throw out_of_range("sgcl::vector::as_slice");
            }
            return sgcl::detail::SliceAccess::held(_ptr, _values() + pos, _values() + pos + std::min(n, _size - pos));
        }

        SGCL_INLINE_HOT slice<const T> as_slice(size_type pos, size_type n = size_type(-1)) const {
            if (pos > _size) {
                throw out_of_range("sgcl::vector::as_slice");
            }
            return sgcl::detail::SliceAccess::held(_ptr, static_cast<const T*>(_values() + pos), static_cast<const T*>(_values() + pos + std::min(n, _size - pos)));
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

        SGCL_INLINE_HOT void reserve(size_type new_capacity) {
            if (new_capacity > capacity()) {
                _check_size(new_capacity);
                _reallocate(new_capacity);
            }
        }

        SGCL_INLINE_HOT size_type capacity() const noexcept {
            return _capacity;
        }

        // The buffer is replaced by one sized for the elements; a size class
        // may still round it up a little.
        SGCL_INLINE_HOT void shrink_to_fit() noexcept(_nothrow_relocate()) {
            if (size() < capacity()) {
                if (empty()) {
                    _ptr = nullptr;
                    _capacity = 0;
                } else {
                    _reallocate(size());
                }
            }
        }

        // Past the nesting depth (an element's destructor clearing a vector
        // 16 levels down) the buffer goes with the elements: the capacity
        // is then 0 (_destroy_all)
        SGCL_INLINE_HOT void clear() noexcept {
            _destroy_all([this]() noexcept { _destroy(_data(), size()); });
        }

        SGCL_INLINE_HOT iterator insert(const_iterator pos, const T& value) noexcept(_nothrow_insert<const T&>()) {
            return emplace(pos, value);
        }

        SGCL_INLINE_HOT iterator insert(const_iterator pos, T&& value) noexcept(_nothrow_insert<T&&>()) {
            return emplace(pos, std::move(value));
        }

        iterator insert(const_iterator pos, size_type count, const T& value) {
            auto index = (size_type)(pos - cbegin());
            if (!count) {
                return begin() + index;
            }
            if (_inside(&value)) {
                T copy(value);
                return insert(pos, count, copy);
            }
            auto s = size();
            _check_growth(s, count);
            if (s + count > capacity()) {
                // the copies go into the new buffer first: `value` may be an
                // element of this vector, intact until the elements move
                tracked_ptr<T> lock = _ptr;   // the old buffer held from this frame
                    auto data = _allocate_at_least(s + count);
                size_type constructed = 0;
                try {
                    for (; constructed < count; ++constructed) {
                        _make_at(data + index + constructed, value);
                    }
                } catch (...) {
                    _destroy_range(data + index, constructed);
                    _restore(lock);
                    throw;
                }
                _relocate(lock, data, index, count, s);
                return begin() + index;
            }
            auto data = _data();
            _insert_in_place(data, s, index, count, [&](T* p) { _make_at(p, value); }, [&](T& e) { e = value; });
            return begin() + index;
        }

        template<std::input_iterator InputIt> SGCL_INLINE_HOT iterator insert(const_iterator pos, InputIt first, InputIt last) { return _insert_range(pos, std::move(first), std::move(last)); }

        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT iterator insert_range(const_iterator pos, R&& r) { return _insert_range(pos, std::ranges::begin(r), std::ranges::end(r)); }

        template<detail::CompatibleRange<T> R> SGCL_INLINE_HOT void append_range(R&& r) { _insert_range(cend(), std::ranges::begin(r), std::ranges::end(r)); }

        SGCL_INLINE_HOT iterator insert(const_iterator pos, std::initializer_list<T> ilist) {
            return insert(pos, ilist.begin(), ilist.end());
        }

        template<class... A>
        iterator emplace(const_iterator pos, A&&... a) noexcept(_nothrow_insert<A&&...>()) {
            auto index = (size_type)(pos - cbegin());
            auto s = size();
            if (index == s) {
                emplace_back(std::forward<A>(a)...);
                return begin() + index;
            }
            _check_growth(s, 1);
            if (s + 1 > capacity()) {
                tracked_ptr<T> lock = _ptr;   // the old buffer held from this frame
                    auto data = _allocate_at_least(s + 1);
                try {
                    _make_at(data + index, std::forward<A>(a)...);
                } catch (...) {
                    _restore(lock);
                    throw;
                }
                _relocate(lock, data, index, 1, s);
                return begin() + index;
            }
            // the arguments may refer to an element that is about to move
            T value(std::forward<A>(a)...);
            auto data = _data();
            _insert_in_place(data, s, index, 1, [&](T* p) { _make_at(p, std::move(value)); }, [&](T& e) { e = std::move(value); });
            return begin() + index;
        }

        SGCL_INLINE_HOT iterator erase(const_iterator pos) noexcept(std::is_nothrow_move_assignable_v<T>) {
            return pos == cend() ? end() : erase(pos, pos + 1);
        }

        iterator erase(const_iterator first, const_iterator last) noexcept(std::is_nothrow_move_assignable_v<T>) {
            auto index = (size_type)(first - cbegin());
            auto count = (size_type)(last - first);
            if (count) {
                auto data = _data();
                auto s = size();
                if constexpr(std::is_trivially_copyable_v<T> && !detail::TypeInfo<T>::MayContainTracked) {
                    detail::move_bytes((void*)(data + index), data + index + count, (s - index - count) * sizeof(T));
                } else {
                    for (auto i = index + count; i < s; ++i) {
                        data[i - count] = std::move(data[i]);
                    }
                }
                _destroy(data + s - count, count);
            }
            return begin() + index;
        }

        SGCL_INLINE_HOT void push_back(const T& value) noexcept(_nothrow_emplace<const T&>()) {
            emplace_back(value);
        }

        SGCL_INLINE_HOT void push_back(T&& value) noexcept(_nothrow_emplace<T&&>()) {
            emplace_back(std::move(value));
        }

        // The common case is a few instructions and inlines into the
        // caller's loop; the growth is a cold call. Noexcept when the
        // element's construction and the move of the others are: the
        // length check of the growth stays, but a growth by one cannot
        // pass max_size before the memory runs out (which ends the
        // program), so in a noexcept push it would end the program too.
        template<class... A>
        SGCL_INLINE_HOT reference emplace_back(A&&... a) noexcept(_nothrow_emplace<A&&...>()) {
            if (auto data = _data()) {
                auto s = _size;
                if (s < _capacity) {
                    auto p = data + s;
                    _make_at(p, std::forward<A>(a)...);
                    _size = s + 1;
                    return _value(p);
                }
            }
            if constexpr(sizeof...(A) == 1 && std::is_trivially_copyable_v<T> && sizeof(T) <= 2 * sizeof(void*) && std::is_constructible_v<T, A&&...>) {
                // by value: a reference would pin the caller's variable to memory
                return _emplace_back_grow(T(std::forward<A>(a)...));
            } else {
                return _emplace_back_grow(std::forward<A>(a)...);
            }
        }

        SGCL_INLINE_HOT void pop_back() noexcept {
            --_size;
            if constexpr(!std::is_trivially_destructible_v<T>) {
                detail::Maker<T>::destroy(_data() + _size);
            }
        }

        void resize(size_type count) {
            auto s = size();
            if (count < s) {
                _destroy(_data() + count, s - count);
            } else if (count > s) {
                if (count > capacity()) {
                    _check_size(count);
                    _grow(count);   // geometric, as a push grows: a resize by one at a time reallocates as rarely
                }
                auto data = _data();
                if constexpr(_zero_is_value()) {
                    detail::fill_bytes(static_cast<void*>(data + s), 0, (count - s) * sizeof(T));
                    _size = count;
                } else {
                    _build<false>(data + s, count - s, [](T* p) { _make_at(p); }, [] {});
                }
            }
        }

        // resize without the value-initialization of the new elements, for
        // the library's own buffers that it writes in full before anyone
        // sees them (detail::VectorOverwrite): a decoder's output sized
        // ahead of the decoding paid a zeroing pass for bytes it was about
        // to write (xz over 4 MB of stored chunks 21 500 -> 9 700 MB/s,
        // DESIGN 459). Only for the types a zero fill would value-initialize:
        // the new elements are what the buffer held
        void _resize_for_overwrite(size_type count) {
            static_assert(_zero_is_value(), "only for trivial types without tracked pointers");
            if (count <= size()) {
                resize(count);
                return;
            }
            if (count > capacity()) {
                _check_size(count);
                _grow(count);
            }
            _size = count;
        }

        SGCL_INLINE_HOT void resize(size_type count, const value_type& value) {
            auto s = size();
            if (count < s) {
                _destroy(_data() + count, s - count);
            } else if (count > s) {
                insert(cend(), count - s, value);
            }
        }

        SGCL_INLINE_HOT void swap(vector& other) noexcept {
            _ptr.swap(other._ptr);
            std::swap(_size, other._size);
            std::swap(_capacity, other._capacity);
        }

        SGCL_INLINE_HOT friend void swap(vector& l, vector& r) noexcept {
            l.swap(r);
        }

    private:
        friend struct detail::VectorOverwrite;
        friend struct detail::VectorRelease;
        friend struct detail::HeldAccess;

        // The count's and the first element's words, for a walk that finds
        // an element's place again with no call (detail::HeldAccess,
        // detail::contiguous_place; DESIGN 1511). SgclContiguous names the
        // class whose offsets these are: a class derived from this one
        // (another layout) is not taken for it
        using SgclContiguous = vector;

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
        static constexpr signed char _sgcl_count_at() noexcept {
            return static_cast<signed char>(offsetof(vector, _size));
        }

        static constexpr signed char _sgcl_data_at() noexcept {
            return static_cast<signed char>(offsetof(vector, _ptr));
        }
#pragma GCC diagnostic pop

        using Header = detail::ArrayBase;

        // Three words: the count, the first element and the capacity. The
        // buffer's header (the capacity the size class granted) is read
        // once, when the buffer is taken: a push_back is then a compare of
        // two words of this object, a store of the element and a store of
        // the count, with nothing loaded from the buffer (README,
        // "Containers"). The count and the capacity are not adjacent on
        // purpose: adjacent, the compiler loads them with one 16-byte
        // instruction, which the 8-byte store of the count cannot feed
        // (a stall of a dozen cycles per push).
        size_type _size = 0;
        tracked_ptr<T> _ptr;
        size_type _capacity = 0;

        // The slow path of push_back and emplace_back, out of line: a larger
        // buffer, the elements moved over, the new one constructed last.
        // The arguments come as they were given (by value they cost a copy
        // per growth, and an lvalue of a non-copyable type could not come
        // at all); emplace_back passes a small trivial element by value on
        // purpose, so that its variable is not pinned to memory
        template<class... A>
        SGCL_NOINLINE reference _emplace_back_grow(A&&... a) noexcept(_nothrow_emplace<A&&...>()) {
            auto s = size();
            _check_growth(s, 1);
            // the new element first: the arguments may refer to an element
            tracked_ptr<T> lock = _ptr;
            auto data = _allocate_at_least(s + 1);
            try {
                _make_at(data + s, std::forward<A>(a)...);
            } catch (...) {
                _restore(lock);
                throw;
            }
            _relocate(lock, data, s, 1, s);
            return _value(data + s);
        }


        // A reallocation moves the elements with move_if_noexcept: it
        // throws only when neither the move nor the copy is nothrow
        SGCL_INLINE_HOT static constexpr bool _nothrow_relocate() noexcept {
            return std::is_nothrow_move_constructible_v<T> || std::is_nothrow_copy_constructible_v<T>;
        }

        // An element appended from the arguments, a growth moving the others
        template<class... A>
        SGCL_INLINE_HOT static constexpr bool _nothrow_emplace() noexcept {
            return std::is_nothrow_constructible_v<T, A...> && _nothrow_relocate();
        }

        // An element inserted before the end: constructed (in place within
        // the capacity, as a temporary moved in), the tail moved up by
        // construction and assignment
        template<class... A>
        SGCL_INLINE_HOT static constexpr bool _nothrow_insert() noexcept {
            return std::is_nothrow_constructible_v<T, A...> && std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T>;
        }

        // The buffer's header lies before its first element (array_base.h)
        SGCL_INLINE_HOT static Header* _header(const T* data) noexcept {
            return (Header*)data - 1;
        }

        SGCL_INLINE_HOT T* _values() const noexcept {
            return _data();
        }

        SGCL_INLINE_HOT static T& _value(T* p) noexcept {
            return *p;
        }

        SGCL_INLINE_HOT T* _data() const noexcept {
            return _ptr.get_plain();   // this thread's own buffer: a plain load
        }

        // Whether p is one of the elements: an insertion of a reference into
        // the vector itself copies the value first
        SGCL_INLINE_HOT bool _inside(const void* p) const noexcept {
            auto data = (uintptr_t)_data();
            return data && (uintptr_t)p - data < size() * sizeof(T);
        }

        SGCL_INLINE_HOT void _check_size(size_type n) const {
            if (n > max_size()) {
                throw length_error("sgcl::vector");
            }
        }

        // A growth by `count` elements checked without forming the sum,
        // which wraps for a count near the type's range
        SGCL_INLINE_HOT void _check_growth(size_type s, size_type count) const {
            if (count > max_size() - s) {
                throw length_error("sgcl::vector");
            }
        }

        // A fresh buffer for at least `n` elements (geometric growth from
        // the current capacity); replaces _ptr, the caller keeps the old one.
        SGCL_INLINE_HOT T* _allocate_at_least(size_type n) noexcept {
            auto grown = capacity() * 2;   // an old buffer is not freed at once but collected: doubling halves what waits (README, Containers)
            auto wanted = std::min(std::max(n, grown), max_size());
            return _allocate(wanted);
        }

        // A fresh buffer for n elements (its capacity may be more: the size
        // class, or past a page what the pages hold), taken over from the
        // maker's unique_ptr
        SGCL_INLINE_HOT T* _allocate(size_type n) noexcept {
            _ptr = unique_ptr<T>(detail::Maker<T[]>::make_tracked_data_in_whole_pages(n));
            auto data = _data();
            _capacity = _header(data)->capacity;
            return data;
        }

        // Back to a previous buffer (an exception while filling a new one).
        SGCL_INLINE_HOT void _restore(const tracked_ptr<T>& p) noexcept {
            _ptr = p;
            auto data = _data();
            _capacity = data ? _header(data)->capacity : 0;
        }

        // A buffer of exactly `n` (reserve, shrink_to_fit): the elements
        // move over, the count follows.
        SGCL_INLINE_HOT void _reallocate(size_type n) noexcept(_nothrow_relocate()) {
            tracked_ptr<T> lock = _ptr;
            auto s = size();
            auto data = _allocate(n);
            _relocate(lock, data, s, 0, s);
        }

        // A buffer of at least `n`, geometric from the current capacity
        // (resize): the elements move over, the count follows.
        SGCL_INLINE_HOT void _grow(size_type n) {
            tracked_ptr<T> lock = _ptr;
            auto s = size();
            auto data = _allocate_at_least(n);
            _relocate(lock, data, s, 0, s);
        }

        // Whether a range of It may be built as one copy of bytes:
        // contiguous elements of T itself, plain ones (insert: the append)
        template<class It>
        SGCL_INLINE_HOT static constexpr bool _bytes_from() noexcept {
            return std::contiguous_iterator<It> && std::is_same_v<std::iter_value_t<It>, std::remove_cv_t<T>> && std::is_trivially_copyable_v<T> && !detail::TypeInfo<T>::MayContainTracked;
        }

        // Whether copies of a value are one fill of bytes
        SGCL_INLINE_HOT static constexpr bool _fill_as_bytes() noexcept {
            return sizeof(T) == 1 && std::is_trivially_copyable_v<T> && !detail::TypeInfo<T>::MayContainTracked;
        }

        // `count` elements built at `data`, the end of the constructed
        // ones, by make(p), with step() after each: the count raised once,
        // after the last. Counted in a local, not in _size: an element of a
        // byte type may alias the count, and a count raised per element is
        // a store the compiler must redo after every element (4 KB of
        // std::byte built in 2 us, a byte loop that never vectorized; the
        // allocation took 190 ns). What a throw from make or step leaves
        // built is destroyed again and the count stays (a constructor,
        // resize, an insertion), or with Keep it stays in the vector,
        // counted (assign: the elements appended before the throw)
        template<bool Keep, class Make, class Step>
        void _build(T* data, size_type count, Make make, Step step) {
            size_type i = 0;
            try {
                for (; i < count; step()) {
                    make(data + i);
                    ++i;
                }
            } catch (...) {
                if constexpr(Keep) {
                    _size += i;
                } else {
                    _destroy_built(data, i);
                }
                throw;
            }
            _size += count;
        }

        // `count` elements made from the range at `first`, built at `data`
        // (_build). The iterator is a local: the parameter may be the
        // caller's memory, which an element of a byte type may alias. With
        // the count and the iterator in registers the loop of a plain type
        // is vectorized, bytes as well as ints. One copy of bytes in its
        // place lost where the destination is warm, as within the capacity
        // (ints copied over the same buffer: 4 to 16 KB 1.03x, 64 KB
        // 1.13x), so only a fresh buffer takes it (_construct_range)
        template<bool Keep, class It>
        void _build_from(T* data, size_type count, It first) {
            auto it = first;
            _build<Keep>(data, count, [&](T* p) { _make_at(p, *it); }, [&] { ++it; });
        }

        // `count` copies of `value` (not one of the elements) built at
        // `data` (_build): a type of one plain byte as one fill
        template<bool Keep>
        void _build_fill(T* data, size_type count, const T& value) {
            if constexpr(_fill_as_bytes()) {
                unsigned char byte;
                std::memcpy(&byte, std::addressof(value), 1);
                detail::fill_bytes(static_cast<void*>(data), byte, count);
                _size += count;
            } else {
                _build<Keep>(data, count, [&](T* p) { _make_at(p, value); }, [] {});
            }
        }

        // The elements a _build made before a throw, the count not raised
        // for them: destroyed as _destroy destroys (the words of tracked
        // pointers null again, the slots raw as the buffer had them)
        static void _destroy_built(T* first, size_type n) noexcept {
            if constexpr(!std::is_trivially_destructible_v<T>) {
                for (auto i = n; i > 0; --i) {
                    detail::Maker<T>::destroy(first + i - 1);
                }
            }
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


        // Destroys the last `n` elements starting at `first` (which must be
        // the tail of the constructed elements), keeping the count exact.
        // Tracked pointers: the count lowered once, before their nulls; a
        // tracked_ptr's destructor runs nothing that reads it, and the
        // compiler's fence before each null (detail/types.h: drop_fence,
        // DESIGN 567) would otherwise keep the count in memory at every
        // element (the buffer is traced to its capacity, not to the count).
        void _destroy(T* first, size_type n) noexcept {
            if constexpr(detail::TypeInfo<T>::IsTracked) {
                _size -= n;
                for (auto i = n; i > 0; --i) {
                    detail::Maker<T>::destroy(first + i - 1);
                }
            } else {
                for (auto i = n; i > 0; --i) {
                    --_size;
                    if constexpr(!std::is_trivially_destructible_v<T>) {
                        detail::Maker<T>::destroy(first + i - 1);
                    }
                }
            }
        }

        // Every element destroyed by now() (the destructor, clear, a move
        // assignment). An element that holds a container destroys it inside
        // this call: past the nesting depth the buffer goes to the thread's
        // work list in a vector of its own, this one left empty, without a
        // buffer (detail/nested_destroy.h); on a sweeping thread too, the
        // words moved without the barrier (_detach_in_sweep)
        template<class Now>
        SGCL_INLINE_HOT void _destroy_all(Now now) noexcept {
            if constexpr(detail::DestroysNested<T>) {
                if (_size) {
                    detail::destroy_nested<vector, &vector::_destroy_detached>(now,
                        [this](vector& to) noexcept { swap(to); },
                        [this](vector& to) noexcept { _detach_in_sweep(to); });
                }
            } else {
                now();
            }
        }

        // The buffer moved into the empty `to` in a sweep, where it dies
        // with this vector's managed object: no barrier, which would make
        // the dying buffer Reachable (no marking runs during a sweep)
        void _detach_in_sweep(vector& to) noexcept {
            to._ptr.store(_ptr, barrier::off);
            _ptr = nullptr;
            to._size = _size;
            to._capacity = _capacity;
            _size = 0;
            _capacity = 0;
        }

        // The elements of a vector handed to the work list
        static void _destroy_detached(vector& v) noexcept {
            v._destroy(v._data(), v._size);
        }

        // The elements of a buffer the vector abandons (an old buffer after
        // a reallocation, the buffer of a dying or overwritten vector, a
        // new buffer dropped by an exception). Tracked pointers are left as
        // they are: their destructor only nulls the word, and a buffer
        // nothing refers to is not traced (one a stale word still keeps
        // alive holds its targets for a cycle, as any dead frame does).
        static void _destroy_range(T* first, size_type n) noexcept {
            if constexpr(!std::is_trivially_destructible_v<T> && !detail::TypeInfo<T>::IsTracked) {
                for (auto i = n; i > 0; --i) {
                    detail::Maker<T>::destroy(first + i - 1);
                }
            }
        }

        // Moves the `s` elements of `old` into `data`, leaving a gap of
        // `count` already constructed elements at `index`; the new count is
        // s + count. The moved-from elements of the old buffer are
        // destroyed here, as std::vector does: a pointer to one of them is
        // invalid after a reallocation.
        void _relocate(const tracked_ptr<T>& lock, T* data, size_type index, size_type count, size_type s) noexcept(_nothrow_relocate()) {
            auto old = lock.get_plain();
            if constexpr(std::is_trivially_copyable_v<T> && !detail::TypeInfo<T>::MayContainTracked) {
                if (index) {
                    detail::copy_bytes((void*)data, old, index * sizeof(T));
                }
                if (s > index) {
                    detail::copy_bytes((void*)(data + index + count), old + index, (s - index) * sizeof(T));
                }
                _size = s + count;
            } else if constexpr(detail::TypeInfo<T>::IsTracked) {
                // A buffer of tracked pointers moves as words, with no
                // barrier per target: the old buffer holds the targets
                // through this cycle instead, its words as they were
                // (_destroy_range), a root by its state. The state is set
                // here, after the new buffer came out of the allocator,
                // and not left to the copy into `lock`: the allocation read
                // the epoch (page.h: unique_state) and this barrier reads
                // it again, so a new buffer made after the flip, which the
                // cycle neither registers nor traces (collector.h:
                // _register_page), leaves the old one Reachable with the
                // current parity for the states pass. `lock` copied before
                // the flip and the buffer allocated after it (the growth
                // that takes a page wakes the collector) left the old
                // buffer with a retired state, the handle on the new one
                // and the targets held by neither once `lock` was gone:
                // the sweep took them (tests/containers/vector.cpp: GrowthDuringACycle).
                // A new buffer made before the flip is registered and
                // traced like any object, found through the handle or by
                // the barrier of the next growth. The old buffer is garbage
                // the cycle after, by which time the new one has been traced.
                if (s) {
                    detail::Page::set_state<detail::State::Reachable>(old);
                }
                if (index) {
                    detail::copy_bytes((void*)data, old, index * sizeof(T));
                }
                if (s > index) {
                    detail::copy_bytes((void*)(data + index + count), old + index, (s - index) * sizeof(T));
                }
                _size = s + count;
            } else {
                size_type i = 0;
                try {
                    for (; i < index; ++i) {
                        _make_at(data + i, std::move_if_noexcept(old[i]));
                    }
                    for (; i < s; ++i) {
                        _make_at(data + count + i, std::move_if_noexcept(old[i]));
                    }
                } catch (...) {
                    // only a copying type can throw here: the old buffer is
                    // intact, the new one is dropped with what it holds
                    _destroy_range(data, std::min(i, index));
                    if (i > index) {
                        _destroy_range(data + index + count, i - index);
                    }
                    _destroy_range(data + index, count);
                    _restore(lock);
                    throw;
                }
                _size = s + count;
                _destroy_range(old, s);
            }
        }

        // Inserts `count` elements before `index` within the capacity: the
        // tail [index, s) shifts up by `count`, and the new elements are
        // assigned where old elements were and constructed where the
        // storage is raw (`construct` and `assign` take the new elements
        // in order, the constructed ones first when the tail is shorter
        // than the count). Nothing is left alive and unaccounted: the
        // constructions into raw storage go in address order, in batches
        // (_build) that raise the count once they are done and destroy what
        // they built when one throws; what was built above the old end is
        // destroyed again and the count is `s` (a copy that throws leaves
        // its source intact: the vector is as it was). An assignment that throws
        // leaves the size at s + count and the values as far as they got,
        // as std::vector does (vector.md, insert).
        template<class Construct, class Assign>
        void _insert_in_place(T* data, size_type s, size_type index, size_type count, Construct construct, Assign assign) {
            auto tail = s - index;
            if constexpr(std::is_trivially_copyable_v<T> && !detail::TypeInfo<T>::MayContainTracked) {
                // plain elements, as erase moves them: the tail moved up in
                // one move, the new elements written into the gap in order
                // (an element per slot, construction and assignment alike)
                (void)construct;
                detail::move_bytes((void*)(data + index + count), data + index, tail * sizeof(T));
                _size += count;
                for (auto i = index; i < index + count; ++i) {
                    assign(data[i]);
                }
                return;
            }
            if (tail >= count) {
                // the top `count` of the tail into raw storage, the rest of
                // it assigned upwards, the new elements assigned into the gap
                _build<false>(data + s, count, [count](T* p) { _make_at(p, std::move(*(p - count))); }, [] {});
                for (auto i = s - count; i > index; --i) {
                    data[i - 1 + count] = std::move(data[i - 1]);
                }
                for (auto i = index; i < index + count; ++i) {
                    assign(data[i]);
                }
            } else {
                // the new elements past the old end into raw storage, the
                // whole tail above them, the other new elements assigned
                // over the moved-from tail
                _guarded_above(data, s, [&] {
                    _build<false>(data + s, index + count - s, construct, [] {});
                    _build<false>(data + index + count, tail, [count](T* p) { _make_at(p, std::move(*(p - count))); }, [] {});
                });
                for (auto i = index; i < s; ++i) {
                    assign(data[i]);
                }
            }
        }

        // Constructions above the old end `s` (an insertion within the
        // capacity): what a throw leaves built there is destroyed
        // again, the count back at `s`
        template<class F>
        void _guarded_above(T* data, size_type s, F fill) {
            try {
                fill();
            } catch (...) {
                _destroy(data + s, _size - s);
                throw;
            }
        }

        // The constructors' bodies: count elements value-initialized, or
        // copies of a value, or a range, into a buffer of the right size
        void _construct_default(size_type count) {
            if (!count) {
                return;
            }
            _check_size(count);
            auto data = _allocate(count);
            if constexpr(detail::TypeInfo<T>::IsTracked) {
                // the buffer is zeroed: null tracked pointers already
                (void)data;
                _size = count;
            } else if constexpr(_zero_is_value()) {
                detail::fill_bytes(static_cast<void*>(data), 0, count * sizeof(T));
                _size = count;
            } else {
                // one that throws takes those built before it along (the
                // destructor will not run)
                _build<false>(data, count, [](T* p) { _make_at(p); }, [] {});
            }
        }

        void _construct_fill(size_type count, const T& value) {
            if (!count) {
                return;
            }
            _check_size(count);
            auto data = _allocate(count);
            _build_fill<false>(data, count, value);
        }

        // The elements of a range in place of these: assigned over the
        // old ones, the rest built or destroyed; past the capacity, a
        // fresh buffer. The end may be a sentinel; the range does not
        // point into this buffer (as _insert_range)
        template<class It, class S>
        void _assign_range(It first, S last) {
            if constexpr(std::forward_iterator<It>) {
                auto count = (size_type)std::ranges::distance(first, last);
                if (count > capacity()) {
                    vector fresh;
                    fresh._construct_range(first, last);
                    swap(fresh);
                    return;
                }
                auto data = _data();
                auto s = size();
                auto n = std::min(s, count);
                // through a local: the parameter may be the caller's
                // memory, and a byte that may alias it is a reload and a
                // store of the iterator per element (4 KB of std::byte
                // assigned at 1 ns a byte; through the local, 0.013 ns,
                // as an int)
                auto it = first;
                for (size_type i = 0; i < n; ++i, ++it) {
                    data[i] = *it;
                }
                first = it;
                if (count > s) {
                    _build_from<true>(data + s, count - s, first);
                } else {
                    _destroy(data + count, s - count);
                }
            } else {
                clear();
                for (; first != last; ++first) {
                    emplace_back(*first);
                }
            }
        }

        // The elements of a range inserted before pos (insert,
        // insert_range, append_range); the end may be a sentinel. The
        // range does not point into this buffer (its iterators, a slice's
        // or a span's of it, which after a clear() view the room past
        // size()): the copy into place is not safe for overlap
        template<class It, class S>
        iterator _insert_range(const_iterator pos, It first, S last) {
            auto index = (size_type)(pos - cbegin());
            if constexpr(std::forward_iterator<It>) {
                auto count = (size_type)std::ranges::distance(first, last);
                if (!count) {
                    return begin() + index;
                }
                auto s = size();
                _check_growth(s, count);
                if (s + count > capacity()) {
                    tracked_ptr<T> lock = _ptr;   // the old buffer held from this frame
                            auto data = _allocate_at_least(s + count);
                    size_type constructed = 0;
                    try {
                        for (auto it = first; constructed < count; ++constructed, ++it) {
                            _make_at(data + index + constructed, *it);
                        }
                    } catch (...) {
                        _destroy_range(data + index, constructed);
                        _restore(lock);
                        throw;
                    }
                    _relocate(lock, data, index, count, s);
                    return begin() + index;
                }
                auto data = _data();
                auto tail = s - index;
                // an append of plain bytes from contiguous memory: one copy
                // and the count raised once. Raised per element below, the
                // count is a store the compiler must redo after every
                // element of a byte type (a byte may alias it): 4 KB
                // appended to an io::buffer was a byte loop of 7
                // instructions per byte
                if constexpr(_bytes_from<It>()) {
                    if (!tail) {
                        detail::copy_bytes(static_cast<void*>(data + s), std::to_address(first), count * sizeof(T));
                        _size = s + count;
                        return begin() + index;
                    }
                }
                // the elements past the old end are constructed before the
                // ones over the tail are assigned (_insert_in_place): a
                // cursor for each
                auto mid = tail < count ? std::ranges::next(first, (difference_type)tail) : first;
                _insert_in_place(data, s, index, count, [&](T* p) { _make_at(p, *mid); ++mid; }, [&](T& e) { e = *first; ++first; });
                return begin() + index;
            } else {
                // single pass: collect first, then insert by moving
                vector collected;
                for (; first != last; ++first) {
                    collected.emplace_back(*first);
                }
                return insert(pos, std::make_move_iterator(collected.begin()), std::make_move_iterator(collected.end()));
            }
        }

        // The elements of a range, into a vector being constructed; the end
        // may be a sentinel (a range constructor)
        template<class It, class S>
        void _construct_range(It first, S last) {
            if constexpr(std::forward_iterator<It>) {
                auto count = (size_type)std::ranges::distance(first, last);
                if (!count) {
                    return;
                }
                _check_size(count);
                auto data = _allocate(count);
                if constexpr(_bytes_from<It>()) {
                    // a fresh buffer is often cold, and there libc's copy
                    // beat the element loop from its lengths on (4 to 64 KB
                    // of ints into 4096 buffers in turn: 0.43 to 0.75x of
                    // the loop's time); below them the loop, which the
                    // compiler vectorizes and inlines in place of the call
                    if (count * sizeof(T) >= detail::CopyLibcFrom) {
                        detail::copy_bytes(static_cast<void*>(data), std::to_address(first), count * sizeof(T));
                        _size = count;
                        return;
                    }
                }
                _build_from<false>(data, count, first);
            } else {
                // appended as they come: one that throws takes those
                // appended before it along (the destructor will not run)
                try {
                    for (; first != last; ++first) {
                        emplace_back(*first);
                    }
                } catch (...) {
                    _destroy_range(_data(), _size);
                    _size = 0;
                    throw;
                }
            }
        }
    };

    template<std::input_iterator InputIt> vector(InputIt, InputIt) -> vector<std::iter_value_t<InputIt>>;

    template<std::ranges::input_range R> vector(from_range_t, R&&) -> vector<std::ranges::range_value_t<R>>;

    namespace detail {
        // The library's access to vector::_resize_for_overwrite: the new
        // elements left as the buffer holds them, every one written by the
        // caller before the vector leaves its hands. Only for the types a
        // zero fill would value-initialize (trivial, without tracked
        // pointers)
        struct VectorOverwrite {
            template<class T>
            requires (vector<T>::_zero_is_value())
            SGCL_INLINE_HOT static void resize(vector<T>& v, typename vector<T>::size_type count) {
                v._resize_for_overwrite(count);
            }

            // The same within the room already held, size() <= count <=
            // capacity(): a store of the count, no call
            template<class T>
            requires (vector<T>::_zero_is_value())
            SGCL_INLINE_HOT static void grow_within_capacity(vector<T>& v, typename vector<T>::size_type count) noexcept {
                v._size = count;
            }
        };

        // A vector's elements handed over with their buffer, as the slice
        // of them, the vector left empty without destroying them: they die
        // with the buffer, which the collector frees running nothing. Only
        // for elements shared with no single owner (RULES 3.7's exception)
        // whose words are managed pointers and plain values alone, so that
        // an element never destroyed leaves nothing behind: an opened zip's
        // or 7z's entries, a slice of which the program keeps past the
        // archive (DESIGN 1023; kept in the vector, the sweep of the
        // archive's state destroyed them under that slice)
        struct VectorRelease {
            template<class T>
            SGCL_INLINE_HOT static slice<const T> release(vector<T>& v) noexcept {
                slice<const T> all = v.as_slice();
                v._ptr = nullptr;
                v._size = 0;
                v._capacity = 0;
                return all;
            }
        };
    }

    // unique_ptr owns its object and needs no tracing: a plain std::vector.
    template<typename T>
    class vector<unique_ptr<T>>
    : public std::vector<unique_ptr<T>> {
    public:
        using std::vector<unique_ptr<T>>::vector;
        using std::vector<unique_ptr<T>>::operator=;
    };

    // `value` may be an element of v (erase(v, v[0])): remove moves the
    // elements down over it, so that element is taken out of the
    // comparison, erased by its address, and the others are compared
    // with its value moved out (copied when its move may throw)
    template<class T, class U>
    size_t erase(vector<T>& v, const U& value) {
        if constexpr(std::is_same_v<std::remove_cv_t<U>, T>) {
            const T* data = v.data();
            const T* p = std::addressof(value);
            if (std::less_equal<const T*>()(data, p) && std::less<const T*>()(p, data + v.size())) {
                T kept(std::move_if_noexcept(const_cast<T&>(value)));
                return erase_if(v, [&](const T& e) { return std::addressof(e) == p || e == kept; });
            }
        }
        auto it = std::remove(v.begin(), v.end(), value);
        auto n = (size_t)(v.end() - it);
        v.erase(it, v.end());
        return n;
    }

    template<class T, class Pred>
    SGCL_INLINE_HOT size_t erase_if(vector<T>& v, Pred pred) {
        auto it = std::remove_if(v.begin(), v.end(), pred);
        auto n = (size_t)(v.end() - it);
        v.erase(it, v.end());
        return n;
    }
}

namespace std {
    using sgcl::erase;
    using sgcl::erase_if;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::vector<int>) == 24);
    static_assert(alignof(sgcl::vector<int>) == 8);
}
#endif
// ABI layout end
