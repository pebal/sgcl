//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// inplace_vector<T, N>: C++26's inplace_vector, member for member (DESIGN
// 611): up to N elements inside the object, no allocation. Always the
// library's own (the owner's decision of 2026-10-18): the standard's leaves
// the slots past size() as they were, and a slot of a managed object that
// held data and later holds a tracked_ptr would have left the type's
// pointer map for good (the map is built by elimination: a word seen
// holding a value that is not a managed address is data from then on).
// For an element that may hold a tracked word (the collector's own test,
// detail::MayContainTracked) the storage is zeroed when the vector is made
// and a slot is zeroed when its element is destroyed or its constructor
// throws, so that every slot past the size is zero in every state; for any
// other element nothing is zeroed, the standard's cost. A trivially copyable
// element, and one the defaulted copy assignment copies as bytes, ends by
// the size alone, its object left in its slot (DESIGN 1287, 1289).
// constexpr for elements that are trivially copyable and trivially default
// constructible.
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/mixin/mixin.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/contiguous_iterator.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/type_info.h>

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <new>
#include <ranges>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1 {
    namespace detail {
        // The elements of a trivial type in an array of T (a union's one
        // member, InplaceStorage), which constant evaluation can write and
        // read; any other type in bytes, its elements made in place and
        // ended in place, or by the size alone (InplaceEndsBySize)
        template<class T>
        inline constexpr bool InplacePlain = std::is_trivially_copyable_v<T> && std::is_trivially_default_constructible_v<T>;

        // Zeroed storage and slots: an element that may hold a tracked word
        template<class T>
        inline constexpr bool InplaceZeroed = MayContainTracked<T>::value && !InplacePlain<T>;

        // An element that ends by the size alone, its object left alive in
        // its slot (DESIGN 1287, 1289): a T whose destructor is trivial, so
        // none need run ([basic.life] 5), and that is trivially copyable or
        // gets the vector's defaulted copy assignment (trivially copy
        // constructible, copy assignable and destructible, the condition of
        // that member below: a T with a move constructor of its own
        // included). Every assignment of the vector that copies its bytes
        // into existing slots (the defaulted copy and move assignments) is
        // chosen only for such a T, and an assignment creates no object
        // ([intro.object] 10-13): it writes the source's bytes into the
        // destination's slots, which therefore hold live Ts, made when the
        // vector was made (its array of bytes begins its lifetime and
        // creates them, [intro.object] 13; T has a trivial eligible copy
        // constructor and a trivial destructor there, so it is an
        // implicit-lifetime type, [class.prop] 9) or by construct_at, never
        // ended by destroy_at. A limit of the copies of bytes (DESIGN 1289):
        // a T whose scalar member is declared [[no_unique_address]] and
        // shares its bytes with another object is copied whole all the same
        template<class T>
        inline constexpr bool InplaceEndsBySize = std::is_trivially_copyable_v<T>
            || (std::is_trivially_copy_constructible_v<T> && std::is_trivially_copy_assignable_v<T> && std::is_trivially_destructible_v<T>);

        // The size: the smallest unsigned type that holds N, but 32 bits for
        // an element that may hold a tracked word, whose alignment (a
        // pointer's) leaves that room after the elements anyway. Such an
        // element's construction escapes its address, so the count is
        // loaded and stored around every push and pop: at 8 bits that
        // measured 2.67 ns a push and pop against 1.72 at 32 (bench_numeric
        // inplace_tracked16, M2 Ultra, 2026-10-18). Not for other elements:
        // inplace_vector<int, 16> keeps its count in a register at 8 bits
        // and lost it at 32 (0.43 -> 1.33 ns, inplace_push_pop16)
        template<class T, size_t N>
        using InplaceSize = std::conditional_t<InplaceZeroed<T> && alignof(T) >= 4 && N <= UINT32_MAX, uint32_t,
                            std::conditional_t<N <= UINT8_MAX, uint8_t,
                            std::conditional_t<N <= UINT16_MAX, uint16_t,
                            std::conditional_t<N <= UINT32_MAX, uint32_t, uint64_t>>>>;

        // 0: no elements, 1: an array of T in a union, 2: bytes
        template<class T, size_t N>
        inline constexpr int InplaceKind = N == 0 ? 0 : InplacePlain<T> ? 1 : 2;

        // The plain kind: the slots are the one member of a union, so that
        // the defaulted copy, move and their assignments, trivial as T's
        // are, copy the union's object representation and give the copy
        // the objects the source holds ([class.copy.ctor] 15,
        // [class.copy.assign] 13), where a plain array member would be
        // copied element by element ([class.copy.ctor] 14) and a slot never
        // written read as an indeterminate value, undefined for every T but
        // unsigned char and std::byte ([basic.indet] 2; DESIGN 1289). The
        // class stays trivially copyable, of the same size and layout. The
        // array's lifetime begins in the default constructor (_init): at
        // run time by a placement new of T[N], which initializes nothing,
        // writes nothing and makes the array the union's member
        // ([intro.object] 2, [basic.life] 1; no overhead for the library's
        // operator new[](size_t, void*), [expr.new] 16); in a constant
        // evaluation by the first assignment to a slot ([class.union.general]
        // 5), each slot then given a value. An element made in a slot later
        // is an element of that array ([intro.object] 2)
        template<class T, size_t N, int Kind = InplaceKind<T, N>>
        struct InplaceStorage {
            union {
                T _items[N];
            };
            InplaceSize<T, N> _size;

            SGCL_INLINE_HOT constexpr T* _ptr() noexcept { return _items; }
            SGCL_INLINE_HOT constexpr const T* _ptr() const noexcept { return _items; }
        };

        template<class T, size_t N>
        struct InplaceStorage<T, N, 2> {
            alignas(T) unsigned char _raw[N * sizeof(T)];
            InplaceSize<T, N> _size;

            // Laundered only where the first slot holds an element, as
            // std::launder asks (an object of T alive at the address); with
            // none, the address alone. One address either way: no branch is
            // left of it in optimized code
            SGCL_INLINE_HOT T* _ptr() noexcept {
                T* p = reinterpret_cast<T*>(_raw);
                return _size != 0 ? std::launder(p) : p;
            }
            SGCL_INLINE_HOT const T* _ptr() const noexcept {
                const T* p = reinterpret_cast<const T*>(_raw);
                return _size != 0 ? std::launder(p) : p;
            }
        };

        template<class T>
        struct InplaceStorage<T, 0, 0> {
            static constexpr uint8_t _size = 0;

            SGCL_INLINE_HOT constexpr T* _ptr() noexcept { return nullptr; }
            SGCL_INLINE_HOT constexpr const T* _ptr() const noexcept { return nullptr; }
        };

        [[noreturn]] SGCL_API void throw_inplace_full();
        [[noreturn]] SGCL_API void throw_inplace_at();
    }

    // Up to N elements inside the object: a vector with no allocation. Lives
    // wherever its elements may: when T is or holds a tracked_ptr, on a stack
    // or inside a managed object (README: The rules, 1)
    template<class T, size_t N>
    class inplace_vector
    : public mixin::comparable<inplace_vector<T, N>, T>
    , public mixin::container_ops<inplace_vector<T, N>, T>
    , private detail::InplaceStorage<T, N> {
        using Storage = detail::InplaceStorage<T, N>;
        using Storage::_ptr;
        using Storage::_size;

        static constexpr bool Plain = detail::InplacePlain<T>;
        static constexpr bool Zeroed = detail::InplaceZeroed<T>;
        static constexpr bool EndsBySize = detail::InplaceEndsBySize<T>;
        // A range with a size and iterators that cannot measure it (a
        // std::list): the range members measure it by its size first; one
        // whose iterators measure it is measured by them in the helpers
        template<class R>
        static constexpr bool MeasuredByRange = std::ranges::sized_range<R>
            && !std::sized_sentinel_for<std::ranges::sentinel_t<R>, std::ranges::iterator_t<R>>;

    public:
        using families = detail::InlineBufferFamilies<T>;   // contiguous, sequence, ordered; bytes for byte elements; no elements<T>: no owner (DESIGN 744, 825)
        using value_type = T;
        using pointer = T*;
        using const_pointer = const T*;
        using reference = T&;
        using const_reference = const T&;
        using size_type = size_t;
        using difference_type = ptrdiff_t;
        using iterator = detail::ContiguousIterator<value_type>;
        using const_iterator = detail::ContiguousIterator<const value_type>;
        using reverse_iterator = std::reverse_iterator<iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;

        // Empty
        SGCL_INLINE_HOT constexpr inplace_vector() noexcept {
            _init();
        }

        // n values made by T(), or copies of value; bad_alloc when n > N
        SGCL_INLINE_HOT constexpr explicit inplace_vector(size_type n) : inplace_vector() {
            _check_room(n);
            _grow_with(n);
        }

        SGCL_INLINE_HOT constexpr inplace_vector(size_type n, const T& value) : inplace_vector() {
            _check_room(n);
            _grow_with(n, value);
        }

        template<std::input_iterator InputIt>
        SGCL_INLINE_HOT constexpr inplace_vector(InputIt first, InputIt last) : inplace_vector() {
            _append_all(std::move(first), std::move(last));
        }

        // A sized range is measured by its size, whatever its iterators,
        // before anything is made
        template<detail::CompatibleRange<T> R>
        SGCL_INLINE_HOT constexpr inplace_vector(from_range_t, R&& r) : inplace_vector() {
            if constexpr (MeasuredByRange<R>) {
                _check_room(size_type(std::ranges::size(r)));
            }
            _append_all<MeasuredByRange<R>>(std::ranges::begin(r), std::ranges::end(r));
        }

        SGCL_INLINE_HOT constexpr inplace_vector(std::initializer_list<T> ilist) : inplace_vector() {
            _append_all(ilist.begin(), ilist.end());
        }

        // A copy and a move: trivial when T's are (C++26), else element by
        // element. A moved-from vector of a T that is not trivially copyable
        // (a string, a tracked_ptr, a container) is empty, as every
        // container of the library is after a move: its elements, moved
        // from, are destroyed as clear() destroys them, so it keeps nothing
        // alive (a move of a handle is a copy). One of a trivially copyable
        // T keeps its elements, the copy of their bytes, as C++26's does
        // (DESIGN 611, 1025); the move of such a T is trivial
        constexpr inplace_vector(const inplace_vector&) requires(N == 0 || std::is_trivially_copy_constructible_v<T>) = default;

        SGCL_INLINE_HOT constexpr inplace_vector(const inplace_vector& other) : inplace_vector() {
            _append_all(other.begin(), other.end());
        }

        constexpr inplace_vector(inplace_vector&&) requires(N == 0 || (std::is_trivially_move_constructible_v<T> && std::is_trivially_copyable_v<T>)) = default;

        SGCL_INLINE_HOT constexpr inplace_vector(inplace_vector&& other) noexcept(N == 0 || std::is_nothrow_move_constructible_v<T>) : inplace_vector() {
            // rules-lint: ok E7: the other vector of the same N holds at most N elements, so the check of the room never throws (DESIGN 1650)
            _append_all(std::make_move_iterator(other.begin()), std::make_move_iterator(other.end()));
            other._shrink_to(0);
        }

        constexpr ~inplace_vector() requires(N == 0 || std::is_trivially_destructible_v<T>) = default;

        SGCL_INLINE_HOT constexpr ~inplace_vector() {
            _shrink_to(0);
        }

        constexpr inplace_vector& operator=(const inplace_vector&) requires(N == 0 || (std::is_trivially_copy_constructible_v<T> && std::is_trivially_copy_assignable_v<T> && std::is_trivially_destructible_v<T>)) = default;

        SGCL_INLINE_HOT constexpr inplace_vector& operator=(const inplace_vector& other) {
            if (this != &other) {
                _assign_iter(other.begin(), other.end());
            }
            return *this;
        }

        constexpr inplace_vector& operator=(inplace_vector&&) requires(N == 0 || (std::is_trivially_move_constructible_v<T> && std::is_trivially_move_assignable_v<T> && std::is_trivially_destructible_v<T> && std::is_trivially_copyable_v<T>)) = default;

        // A move into itself changes nothing
        SGCL_INLINE_HOT constexpr inplace_vector& operator=(inplace_vector&& other) noexcept(N == 0 || (std::is_nothrow_move_assignable_v<T> && std::is_nothrow_move_constructible_v<T>)) {
            if (this != &other) {
                // rules-lint: ok E7: as the move constructor's: at most N elements, the check of the room never throws (DESIGN 1650)
                _assign_iter(std::make_move_iterator(other.begin()), std::make_move_iterator(other.end()));
                other._shrink_to(0);
            }
            return *this;
        }

        SGCL_INLINE_HOT constexpr inplace_vector& operator=(std::initializer_list<T> ilist) {
            _check_room(ilist.size());
            _assign_iter(ilist.begin(), ilist.end());
            return *this;
        }

        // The elements replaced; bad_alloc when they are more than N, before
        // anything changes for iterators whose distance is known and for a
        // sized range, whatever its iterators (a std::list measured by its
        // size)
        template<std::input_iterator InputIt>
        SGCL_INLINE_HOT constexpr void assign(InputIt first, InputIt last) {
            _assign_iter(std::move(first), std::move(last));
        }

        template<detail::CompatibleRange<T> R>
        SGCL_INLINE_HOT constexpr void assign_range(R&& r) {
            if constexpr (MeasuredByRange<R>) {
                _check_room(size_type(std::ranges::size(r)));
            }
            _assign_iter<MeasuredByRange<R>>(std::ranges::begin(r), std::ranges::end(r));
        }

        SGCL_INLINE_HOT constexpr void assign(size_type n, const T& value) {
            _check_room(n);
            const size_type common = n < size() ? n : size();
            std::fill_n(data(), common, value);
            if (n > size()) {
                _grow_with(n - size(), value);
            } else {
                _shrink_to(n);
            }
        }

        SGCL_INLINE_HOT constexpr void assign(std::initializer_list<T> ilist) {
            _check_room(ilist.size());
            _assign_iter(ilist.begin(), ilist.end());
        }

        // Element access
        SGCL_INLINE_HOT constexpr reference at(size_type pos) {
            if (pos >= size()) {
                detail::throw_inplace_at();
            }
            return data()[pos];
        }

        SGCL_INLINE_HOT constexpr const_reference at(size_type pos) const {
            if (pos >= size()) {
                detail::throw_inplace_at();
            }
            return data()[pos];
        }

        SGCL_INLINE_HOT constexpr reference operator[](size_type pos) noexcept {
            assert(pos < size() && "sgcl::inplace_vector::operator[]: past the end");
            return data()[pos];
        }

        SGCL_INLINE_HOT constexpr const_reference operator[](size_type pos) const noexcept {
            assert(pos < size() && "sgcl::inplace_vector::operator[]: past the end");
            return data()[pos];
        }

        SGCL_INLINE_HOT constexpr reference front() noexcept {
            assert(!empty() && "sgcl::inplace_vector::front: empty");
            return data()[0];
        }

        SGCL_INLINE_HOT constexpr const_reference front() const noexcept {
            assert(!empty() && "sgcl::inplace_vector::front: empty");
            return data()[0];
        }

        SGCL_INLINE_HOT constexpr reference back() noexcept {
            assert(!empty() && "sgcl::inplace_vector::back: empty");
            return data()[size() - 1];
        }

        SGCL_INLINE_HOT constexpr const_reference back() const noexcept {
            assert(!empty() && "sgcl::inplace_vector::back: empty");
            return data()[size() - 1];
        }

        SGCL_INLINE_HOT constexpr T* data() noexcept {
            return _ptr();
        }

        SGCL_INLINE_HOT constexpr const T* data() const noexcept {
            return _ptr();
        }

        // The elements as a span (as_span()): the elements lie in the value
        // itself, on a stack, in a static or inside an object, where no owner
        // is known, so the value hands out no slice (DESIGN 825); a slice of
        // the elements is made of a vector in an object of its own,
        // make_tracked<inplace_vector<T, N>>(), with that object as its
        // owner. For a buffer of bytes the const form is family::bytes'
        // as_span()
        SGCL_INLINE_HOT span<T> as_span() noexcept {
            return span<T>(data(), size());
        }

        SGCL_INLINE_HOT span<const T> as_span() const noexcept {
            return span<const T>(data(), size());
        }

        // Iterators
        SGCL_INLINE_HOT constexpr iterator begin() noexcept { return iterator(data()); }
        SGCL_INLINE_HOT constexpr const_iterator begin() const noexcept { return const_iterator(data()); }
        SGCL_INLINE_HOT constexpr const_iterator cbegin() const noexcept { return begin(); }
        SGCL_INLINE_HOT constexpr iterator end() noexcept { return iterator(data() + size()); }
        SGCL_INLINE_HOT constexpr const_iterator end() const noexcept { return const_iterator(data() + size()); }
        SGCL_INLINE_HOT constexpr const_iterator cend() const noexcept { return end(); }
        SGCL_INLINE_HOT constexpr reverse_iterator rbegin() noexcept { return reverse_iterator(end()); }
        SGCL_INLINE_HOT constexpr const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator(end()); }
        SGCL_INLINE_HOT constexpr const_reverse_iterator crbegin() const noexcept { return rbegin(); }
        SGCL_INLINE_HOT constexpr reverse_iterator rend() noexcept { return reverse_iterator(begin()); }
        SGCL_INLINE_HOT constexpr const_reverse_iterator rend() const noexcept { return const_reverse_iterator(begin()); }
        SGCL_INLINE_HOT constexpr const_reverse_iterator crend() const noexcept { return rend(); }

        // Size and capacity
        SGCL_INLINE_HOT constexpr bool empty() const noexcept {
            return size() == 0;
        }

        SGCL_INLINE_HOT constexpr size_type size() const noexcept {
            return size_type(_size);
        }

        SGCL_INLINE_HOT static constexpr size_type max_size() noexcept {
            return N;
        }

        SGCL_INLINE_HOT static constexpr size_type capacity() noexcept {
            return N;
        }

        // n elements: the last ones destroyed, or T() or copies of value
        // appended; bad_alloc when n > N
        SGCL_INLINE_HOT constexpr void resize(size_type n) {
            _check_room(n);
            if (n > size()) {
                _grow_with(n - size());
            } else {
                _shrink_to(n);
            }
        }

        SGCL_INLINE_HOT constexpr void resize(size_type n, const T& value) {
            _check_room(n);
            if (n > size()) {
                _grow_with(n - size(), value);
            } else {
                _shrink_to(n);
            }
        }

        // Nothing to reserve: bad_alloc when n > N, as the standard's
        SGCL_INLINE_HOT static constexpr void reserve(size_type n) {
            if (n > N) {
                detail::throw_inplace_full();
            }
        }

        SGCL_INLINE_HOT static constexpr void shrink_to_fit() noexcept {
        }

        // Modifiers: at the end. emplace_back and push_back throw bad_alloc
        // when the vector is full; the try_ forms return nullptr then and
        // leave the value untouched; the unchecked_ forms require room
        // (asserted in Debug)
        template<class... Args>
        SGCL_INLINE_HOT constexpr reference emplace_back(Args&&... args) {
            if (size() == N) {
                detail::throw_inplace_full();
            }
            return unchecked_emplace_back(std::forward<Args>(args)...);
        }

        SGCL_INLINE_HOT constexpr reference push_back(const T& value) {
            return emplace_back(value);
        }

        SGCL_INLINE_HOT constexpr reference push_back(T&& value) {
            return emplace_back(std::move(value));
        }

        template<class... Args>
        SGCL_INLINE_HOT constexpr pointer try_emplace_back(Args&&... args) {
            if (size() == N) {
                return nullptr;
            }
            return std::addressof(unchecked_emplace_back(std::forward<Args>(args)...));
        }

        SGCL_INLINE_HOT constexpr pointer try_push_back(const T& value) {
            return try_emplace_back(value);
        }

        SGCL_INLINE_HOT constexpr pointer try_push_back(T&& value) {
            return try_emplace_back(std::move(value));
        }

        template<class... Args>
        SGCL_INLINE_HOT constexpr reference unchecked_emplace_back(Args&&... args) {
            assert(size() < N && "sgcl::inplace_vector::unchecked_emplace_back: full");
            T* p = data() + size();
            _make_at(p, std::forward<Args>(args)...);
            _set_size(size() + 1);
            return *p;
        }

        SGCL_INLINE_HOT constexpr reference unchecked_push_back(const T& value) {
            return unchecked_emplace_back(value);
        }

        SGCL_INLINE_HOT constexpr reference unchecked_push_back(T&& value) {
            return unchecked_emplace_back(std::move(value));
        }

        // The elements of r appended: bad_alloc when they do not all fit (a
        // sized range is measured first, whatever its size, and nothing is
        // appended; otherwise the elements that fitted stay, as the
        // standard says)
        template<detail::CompatibleRange<T> R>
        SGCL_INLINE_HOT constexpr void append_range(R&& r) {
            if constexpr (std::ranges::sized_range<R>) {
                _check_more(size_type(std::ranges::size(r)));
            }
            auto first = std::ranges::begin(r);
            auto last = std::ranges::end(r);
            for (; first != last; ++first) {
                emplace_back(*first);
            }
        }

        // As many elements of r as fit appended: an iterator to the first
        // one left out (r's end when all fitted)
        template<detail::CompatibleRange<T> R>
        SGCL_INLINE_HOT constexpr std::ranges::borrowed_iterator_t<R> try_append_range(R&& r) {
            auto first = std::ranges::begin(r);
            auto last = std::ranges::end(r);
            for (; first != last && size() < N; ++first) {
                unchecked_emplace_back(*first);
            }
            return first;
        }

        SGCL_INLINE_HOT constexpr void pop_back() noexcept {
            assert(!empty() && "sgcl::inplace_vector::pop_back: empty");
            _shrink_to(size() - 1);
        }

        // Modifiers at any position: the new elements are made at the end
        // and rotated into place; bad_alloc when they do not fit (a count and
        // a sized range, whatever its iterators, checked before anything is
        // made), and a throw of T's while they are made, with the vector as
        // it was. An iterator to the first element inserted
        template<class... Args>
        SGCL_INLINE_HOT constexpr iterator emplace(const_iterator pos, Args&&... args) {
            const size_type at = _index(pos);
            emplace_back(std::forward<Args>(args)...);
            return _rotate_in(at, size() - 1);
        }

        SGCL_INLINE_HOT constexpr iterator insert(const_iterator pos, const T& value) {
            return emplace(pos, value);
        }

        SGCL_INLINE_HOT constexpr iterator insert(const_iterator pos, T&& value) {
            return emplace(pos, std::move(value));
        }

        SGCL_INLINE_HOT constexpr iterator insert(const_iterator pos, size_type n, const T& value) {
            const size_type at = _index(pos);
            _check_more(n);
            const size_type old = size();
            _grow_or_undo(n, value);
            return _rotate_in(at, old);
        }

        template<std::input_iterator InputIt>
        SGCL_INLINE_HOT constexpr iterator insert(const_iterator pos, InputIt first, InputIt last) {
            const size_type at = _index(pos);
            const size_type old = size();
            _append_or_undo(std::move(first), std::move(last), old);
            return _rotate_in(at, old);
        }

        template<detail::CompatibleRange<T> R>
        SGCL_INLINE_HOT constexpr iterator insert_range(const_iterator pos, R&& r) {
            const size_type at = _index(pos);
            const size_type old = size();
            if constexpr (MeasuredByRange<R>) {
                _check_more(size_type(std::ranges::size(r)));
            }
            _append_or_undo<MeasuredByRange<R>>(std::ranges::begin(r), std::ranges::end(r), old);
            return _rotate_in(at, old);
        }

        SGCL_INLINE_HOT constexpr iterator insert(const_iterator pos, std::initializer_list<T> ilist) {
            return insert(pos, ilist.begin(), ilist.end());
        }

        // The element at pos, or those in [first, last), removed: the ones
        // after moved down. An iterator to the element after the last removed
        SGCL_INLINE_HOT constexpr iterator erase(const_iterator pos) {
            return erase(pos, pos + 1);
        }

        SGCL_INLINE_HOT constexpr iterator erase(const_iterator first, const_iterator last) {
            const size_type a = _index(first);
            const size_type b = _index(last);
            assert(a <= b && "sgcl::inplace_vector::erase: first after last");
            if (a != b) {
                T* p = data();
                std::move(p + b, p + size(), p + a);
                _shrink_to(size() - (b - a));
            }
            return begin() + difference_type(a);
        }

        SGCL_INLINE_HOT constexpr void swap(inplace_vector& other) noexcept(N == 0 || (std::is_nothrow_swappable_v<T> && std::is_nothrow_move_constructible_v<T>)) {
            inplace_vector& small = size() <= other.size() ? *this : other;
            inplace_vector& large = size() <= other.size() ? other : *this;
            const size_type common = small.size();
            for (size_type i = 0; i < common; ++i) {
                using std::swap;
                swap(small.data()[i], large.data()[i]);
            }
            for (size_type i = common; i < large.size(); ++i) {
                small.unchecked_emplace_back(std::move(large.data()[i]));
            }
            large._shrink_to(common);
        }

        SGCL_INLINE_HOT friend constexpr void swap(inplace_vector& a, inplace_vector& b) noexcept(noexcept(a.swap(b))) {
            a.swap(b);
        }

        SGCL_INLINE_HOT constexpr void clear() noexcept {
            _shrink_to(0);
        }

    private:
        SGCL_INLINE_HOT constexpr void _init() noexcept {
            if constexpr (N != 0) {
                if constexpr (Plain) {
                    // The slots' array begins its lifetime (InplaceStorage).
                    // Constant evaluation reads no indeterminate value: the
                    // slots past the size get one, by the assignment that
                    // begins the array's lifetime, or, for a T that cannot
                    // be assigned, by the storage made in place with its
                    // slots value-initialized; at run time nothing is
                    // written
                    if (std::is_constant_evaluated()) {
                        if constexpr (std::is_assignable_v<T&, T>) {
                            for (size_t i = 0; i < N; ++i) {
                                this->_items[i] = T();
                            }
                        } else {
                            std::construct_at(static_cast<detail::InplaceStorage<T, N>*>(this));
                        }
                    } else {
                        ::new (static_cast<void*>(&this->_items)) T[N];
                    }
                } else if constexpr (Zeroed) {
                    std::memset(this->_raw, 0, sizeof this->_raw);
                }
                this->_size = 0;   // last: the storage made again has its own
            }
        }

        SGCL_INLINE_HOT constexpr void _set_size(size_type n) noexcept {
            if constexpr (N != 0) {
                this->_size = static_cast<detail::InplaceSize<T, N>>(n);
            }
        }

        SGCL_INLINE_HOT static constexpr void _check_room(size_type n) {
            if (n > N) {
                detail::throw_inplace_full();
            }
        }

        // Room for n more elements, compared without a sum: size() + n wraps
        // for a count near SIZE_MAX and would pass (DESIGN 1025); checked
        // once, before anything is written
        SGCL_INLINE_HOT constexpr void _check_more(size_type n) const {
            if (n > N - size()) {
                detail::throw_inplace_full();
            }
        }

        SGCL_INLINE_HOT constexpr size_type _index(const_iterator pos) const noexcept {
            const auto at = size_type(pos - begin());
            assert(at <= size() && "sgcl::inplace_vector: an iterator of another vector or past the end");
            return at;
        }

        // The slot of an element that ended, by the size or by its
        // destructor, or whose constructor threw, zeroed (only where an
        // element may hold a tracked word): every slot past the size is zero
        // in every state
        SGCL_INLINE_HOT static void _zero_slot(T* p) noexcept {
            // lint-rules-grep: ok a length that changes with T: 16-32 KB of zeros are dc zva lines here
            // (the helper's), and memset of a dead T's storage, zeroed so that its tracked words
            // root nothing, is rules_lint's B2 (an object filled as bytes)
            detail::fill_bytes(static_cast<void*>(p), 0, sizeof(T));
        }

        // An element made at p, an empty slot. Where the slots are zeroed and
        // the constructor may throw, a throw zeroes the slot again before it
        // goes on: the constructor may have written it (a try costs nothing
        // on the path that does not throw). In the bytes kind, a T ended by
        // the size alone (InplaceEndsBySize) whose constructor threw leaves
        // no object in the slot
        // (the T it held ended when its storage was reused, [basic.life] 1):
        // a T is made there again, with no write, by memmove of the slot onto
        // itself, which creates objects of implicit-lifetime types in its
        // destination ([cstring.syn] 3), so that the slot holds a live T as
        // InplaceEndsBySize says. A T is one ([class.prop] 9) where it has a
        // trivial copy or move constructor that is not deleted; for a
        // trivially copyable T without one (copied by assignment alone), the
        // standard makes no such object, and the bytes are all there is
        template<class... Args>
        SGCL_INLINE_HOT constexpr void _make_at(T* p, Args&&... args) {
            if constexpr ((Zeroed || (EndsBySize && !Plain)) && !std::is_nothrow_constructible_v<T, Args...>) {
                try {
                    std::construct_at(p, std::forward<Args>(args)...);
                } catch (...) {
                    if constexpr (Zeroed) {
                        _zero_slot(p);
                    }
                    if constexpr (EndsBySize && !Plain) {
                        _remake_slot(p);
                    }
                    throw;
                }
            } else {
                std::construct_at(p, std::forward<Args>(args)...);
            }
        }

        // A T made again in the slot at p, its bytes as they are: memmove
        // creates objects in its destination before it copies (fixed width,
        // a call on the throw path alone)
        static void _remake_slot(T* p) noexcept {
            // A fixed width, the slot onto itself: the standard's way to make a T
            // in storage without writing it ([cstring.syn] 3), no object moved
            // rules-lint: ok B2 the slot onto itself makes a T of an implicit-lifetime type, copies none (DESIGN 1289)
            std::memmove(static_cast<void*>(p), static_cast<const void*>(p), sizeof(T));
        }

        // n elements made at the end from args (none: T()), the size raised
        // after each, so that a throw leaves the ones made counted. args may
        // be elements of the vector: those are not touched while it grows
        template<class... Args>
        SGCL_INLINE_HOT constexpr void _grow_with(size_type n, const Args&... args) {
            for (size_type i = 0; i < n; ++i) {
                _make_at(data() + size(), args...);
                _set_size(size() + 1);
            }
        }

        // _grow_with, or on a throw of T's the vector back to the elements
        // it had
        template<class... Args>
        SGCL_INLINE_HOT constexpr void _grow_or_undo(size_type n, const Args&... args) {
            const size_type old = size();
            try {
                _grow_with(n, args...);
            } catch (...) {
                _shrink_to(old);
                throw;
            }
        }

        // The elements past n destroyed, the last first; their slots zeroed
        // where an element may hold a tracked word. A trivially copyable
        // element, or one the defaulted copy assignment copies as bytes
        // (both trivially destructible), ends by the size alone
        // (InplaceEndsBySize), its slot zeroed where the slots are, the T in
        // it left alive: the plain kind's defaulted copy, which copies all N
        // slots, reads no object whose lifetime ended (a read a constant
        // expression refuses), and the bytes kind's defaulted assignments
        // write their bytes into live Ts (DESIGN 1287, 1289)
        SGCL_INLINE_HOT constexpr void _shrink_to(size_type n) noexcept {
            if constexpr (N != 0) {
                if constexpr (EndsBySize) {
                    if (n < size()) {
                        if constexpr (Zeroed) {
                            // The bytes of the live Ts past the new size,
                            // zeroed as _zero_slot does
                            // rules-lint: ok B2 the slots past the size zeroed, their Ts ended by the size and never read (DESIGN 1289)
                            detail::fill_bytes(static_cast<void*>(data() + n), 0, (size() - n) * sizeof(T));
                        }
                        _set_size(n);
                    }
                } else {
                    for (size_type i = size(); i > n; --i) {
                        T* p = data() + (i - 1);
                        std::destroy_at(p);
                        if constexpr (Zeroed) {
                            _zero_slot(p);
                        }
                        _set_size(i - 1);
                    }
                }
            }
        }

        // The elements of [first, last) appended; Measured: the caller
        // checked the room by the range's size
        template<bool Measured = false, class It, class End>
        SGCL_INLINE_HOT constexpr void _append_all(It first, End last) {
            if constexpr (!Measured && std::sized_sentinel_for<End, It>) {
                _check_more(size_type(last - first));
            }
            for (; first != last; ++first) {
                emplace_back(*first);
            }
        }

        // Appended, or, on any throw (bad_alloc when full, an element's),
        // the vector back to `old` elements
        template<bool Measured = false, class It, class End>
        SGCL_INLINE_HOT constexpr void _append_or_undo(It first, End last, size_type old) {
            if constexpr (!Measured && std::sized_sentinel_for<End, It>) {
                _check_more(size_type(last - first));
            }
            try {
                for (; first != last; ++first) {
                    emplace_back(*first);
                }
            } catch (...) {
                _shrink_to(old);
                throw;
            }
        }

        // The elements replaced by [first, last): assigned over the ones
        // there, the rest made or destroyed
        template<bool Measured = false, class It, class End>
        SGCL_INLINE_HOT constexpr void _assign_iter(It first, End last) {
            if constexpr (!Measured && std::sized_sentinel_for<End, It>) {
                _check_room(size_type(last - first));
            }
            size_type i = 0;
            for (; first != last && i < size(); ++first, ++i) {
                data()[i] = *first;
            }
            if (i < size()) {
                _shrink_to(i);
            }
            for (; first != last; ++first) {
                emplace_back(*first);
            }
        }

        // The elements [from, size()) made at the end moved to `at`
        SGCL_INLINE_HOT constexpr iterator _rotate_in(size_type at, size_type from) {
            T* p = data();
            std::rotate(p + at, p + from, p + size());
            return begin() + difference_type(at);
        }
    };

    namespace detail {
        // std::remove over p[0, n) with the value at v, which may be one of
        // the elements: compared where it stands, never written while it is
        // there. A kept element that would be moved over the value's slot is
        // exchanged with it instead (the value goes on to the slot just
        // read, which is behind every later write), and a value kept as an
        // element (one not equal to itself) is followed to where it moves.
        // The count of elements kept, now at p[0, count)
        template<class T>
        constexpr size_t inplace_remove_value(T* p, size_t n, const T* v) {
            size_t w = 0;
            for (size_t i = 0; i < n; ++i) {
                if (p[i] == *v) {
                    continue;
                }
                if (w != i) {
                    if (p + w == v) {
                        using std::swap;
                        swap(p[w], p[i]);
                        v = p + i;
                    } else {
                        p[w] = std::move(p[i]);
                        if (p + i == v) {
                            v = p + w;
                        }
                    }
                }
                ++w;
            }
            return w;
        }
    }

    // The elements equal to value, or those pred accepts, removed: their
    // count. value may be an element of c (erase(c, c[0])): no copy of it is
    // made, and it is compared as it was at entry, never moved over while
    // it is the value (detail::inplace_remove_value); in a constant
    // expression, where the pointers cannot be ordered, that way always. A
    // T that is not swappable (move assignable, not move constructible)
    // takes std::remove's path, which compares an element as std::remove
    // does
    template<class T, size_t N, class U = T>
    SGCL_INLINE_HOT constexpr size_t erase(inplace_vector<T, N>& c, const U& value) {
        if constexpr (std::is_same_v<U, T> && std::is_swappable_v<T>) {
            const T* p = std::addressof(value);
            if (std::is_constant_evaluated()
                || (c.size() != 0 && !std::less<const T*>()(p, c.data()) && std::less<const T*>()(p, c.data() + c.size()))) {
                const size_t kept = detail::inplace_remove_value(c.data(), c.size(), p);
                const size_t n = c.size() - kept;
                c.erase(c.begin() + ptrdiff_t(kept), c.end());
                return n;
            }
        }
        auto it = std::remove(c.begin(), c.end(), value);
        const auto n = size_t(c.end() - it);
        c.erase(it, c.end());
        return n;
    }

    template<class T, size_t N, class Pred>
    SGCL_INLINE_HOT constexpr size_t erase_if(inplace_vector<T, N>& c, Pred pred) {
        auto it = std::remove_if(c.begin(), c.end(), pred);
        const auto n = size_t(c.end() - it);
        c.erase(it, c.end());
        return n;
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::inplace_vector<int, 4>) == 20);
    static_assert(alignof(sgcl::inplace_vector<int, 4>) == 4);
}
#endif
// ABI layout end
