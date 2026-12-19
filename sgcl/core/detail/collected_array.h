//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::detail {
    // The elements of a state made once and never changed, handed out as a
    // slice (DESIGN 1069): one managed buffer of their count, its owner and
    // the count, two words as a dynamic_array. Where a state gathers its
    // elements in a vector and hands them out whole, the state keeps the
    // slice VectorRelease gives (vector.h); this type serves the shapes
    // that one cannot: a node's field of two words (a tree's element, per
    // node), elements made in place of a known count, a piece of a shared
    // vector, a copy of a vector the maker reuses. The elements are never
    // destroyed one by one: they die with the buffer, by the collector,
    // which frees it running nothing (RULES 3.7's exception for elements
    // shared with no single owner). So a slice of them, which holds the
    // buffer, reads them intact for as long as it lives, whatever becomes
    // of the state that made them; a vector or a dynamic_array in the
    // state destroys its elements when the state is swept, under such a
    // slice, on the sweeping thread. For element types whose destructor
    // only lets go of tracked words (a string, a handle, a container of
    // them, numbers): what such an element holds goes with the buffer. A
    // copy shares the elements (they never change).
    template<class T>
    class CollectedArray {
    public:
        CollectedArray() noexcept = default;

        // n elements, the i-th made in place from make(i)
        template<class Make>
        SGCL_INLINE_HOT static CollectedArray made(size_t n, Make&& make)
            noexcept(std::is_nothrow_invocable_v<Make&, size_t> && std::is_nothrow_constructible_v<T, std::invoke_result_t<Make&, size_t>>) {
            CollectedArray a;
            if (n) {
                auto buffer = unique_ptr<T>(Maker<T[]>::make_tracked_data(n));
                T* p = buffer.get();
                for (size_t i = 0; i < n; ++i) {
                    Maker<T>::construct(p + i, make(i));
                }
                a._owner = std::move(buffer);
                a._size = n;
            }
            return a;
        }

        // The n elements at first moved in, and copied in
        SGCL_INLINE_HOT static CollectedArray moved(T* first, size_t n) noexcept requires std::is_nothrow_move_constructible_v<T> {
            return made(n, [first](size_t i) -> T&& { return std::move(first[i]); });
        }

        SGCL_INLINE_HOT static CollectedArray copied(const T* first, size_t n) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            return made(n, [first](size_t i) -> const T& { return first[i]; });
        }

        // The elements of a vector with its buffer, taken over through
        // VectorRelease: nothing moved or copied, the vector left empty
        // without destroying them (its spare room stays with the buffer,
        // as it stayed with the vector); a vector of no elements gives the
        // empty array
        SGCL_INLINE_HOT static CollectedArray taken(vector<T>& v) noexcept {
            CollectedArray a;
            if (!v.empty()) {
                slice<const T> all = VectorRelease::release(v);
                a._owner = all.owner();
                a._size = all.size();
            }
            return a;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        SGCL_INLINE_HOT const T* data() const noexcept {
            return static_cast<const T*>(_owner.get());
        }

        SGCL_INLINE_HOT const T* begin() const noexcept {
            return data();
        }

        SGCL_INLINE_HOT const T* end() const noexcept {
            return data() + _size;
        }

        SGCL_INLINE_HOT const T& operator[](size_t i) const noexcept {
            return data()[i];
        }

        SGCL_INLINE_HOT const T& front() const noexcept {
            return data()[0];
        }

        SGCL_INLINE_HOT const T& back() const noexcept {
            return data()[_size - 1];
        }

        // The elements to write, for the code that made the array, before
        // anything else can read them (a node not published yet): they
        // never change after that
        SGCL_INLINE_HOT span<T> unpublished() noexcept {
            return span<T>(const_cast<T*>(data()), _size);
        }

        // The elements with their buffer: the empty slice, no owner, for none
        SGCL_INLINE_HOT slice<const T> as_slice() const noexcept {
            if (_size == 0) {
                return slice<const T>();
            }
            return SliceAccess::held(_owner, data(), _size);
        }

    private:
        tracked_ptr<const void> _owner;
        size_t _size = 0;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::detail::CollectedArray<int>) == 16);
    static_assert(alignof(sgcl::detail::CollectedArray<int>) == 8);
}
#endif
// ABI layout end
