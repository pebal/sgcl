//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/collector.h>   // delete_unique
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/placement.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/make_tracked.h>

#include <cassert>
#include <cstddef>
#include <memory>   // std::destroy_at
#include <new>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1 {
    // A value that may live anywhere, its tracked pointers included (a
    // string, a container, a handle, a struct holding one), with the
    // semantics of the value: a copy copies it, a move moves it, the
    // destructor destroys it at once (DESIGN 600). Room for the value and
    // one pointer to where it is, decided by the box's own address in every
    // constructor, the move constructor included:
    // - where the collector reads the memory (on the stack of a registered
    //   thread, inside a managed object, a buffer or a coroutine's frame)
    //   the value lies in the box itself, and the collector sees its
    //   tracked pointers with the stack or with the object around it;
    // - in unmanaged memory (a std container, new or malloc, a global or a
    //   static, an exception object) the value is made in a managed object
    //   of its own that the box owns as a unique_ptr does, a root by that
    //   state with no cell; the destructor destroys it, so the value's
    //   destructor runs at once there too.
    // Access is one indirection with no test, whichever the place. A move
    // between two boxes in unmanaged memory hands the object over (the
    // value is not moved, the source left holding nothing, to be assigned
    // to or destroyed); any other move moves the value. Never null: a box
    // holds a value from its constructor, a default-constructed one when T
    // has a default constructor. A box in place holds a pointer to itself:
    // it is moved by its move constructor, never by copying its bytes.
    template<class T>
    class box {
        static_assert(std::is_object_v<T> && !std::is_array_v<T> && !std::is_const_v<T> && !std::is_volatile_v<T>, "a box holds one object of a type without const or volatile");

        template<class U>
        static constexpr bool NotBox = !std::is_same_v<std::remove_cvref_t<U>, box> && !std::is_same_v<std::remove_cvref_t<U>, std::in_place_t>;

        template<class... A>
        static constexpr bool Nothrow = detail::MakerBase::nothrow_constructible<T, A...>;

        // A type derived from T and not T: a box holds exactly T, and a
        // derived object made into one would be sliced (owner 2026-10-17).
        // Refused by the constraints below, so the traits say it too
        // (std::is_constructible_v<box<Base>, Derived> is false); the
        // compiler's message is then "no matching constructor". A derived
        // object is held by a box_ptr<T>
        template<class U>
        static constexpr bool Derived = std::is_base_of_v<T, std::remove_cvref_t<U>> && !std::is_same_v<std::remove_cvref_t<U>, T>;

        template<class... A>
        static constexpr bool OneDerived = sizeof...(A) == 1 && (Derived<A> && ...);

    public:
        using value_type = T;

        // A value-initialized T
        SGCL_INLINE_HOT box() noexcept(Nothrow<>)
        requires std::is_default_constructible_v<T>
        : box(std::in_place) {
        }

        // The value made from its arguments; never one argument of a type
        // derived from T (a box holds exactly T: a box_ptr<T> holds a
        // derived object)
        template<class... A>
        requires (!OneDerived<A...>) && std::is_constructible_v<T, A...>
        SGCL_INLINE_HOT explicit box(std::in_place_t, A&&... a) noexcept(Nothrow<A...>) {
            _not_sliced(a...);
            _make(std::forward<A>(a)...);
        }

        // The value copied or moved in; never a value of a type derived
        // from T, nor a box<Derived> (a box holds exactly T: a box_ptr<T>
        // holds a derived object). NotBox first: the constraints stop
        // there for a box of T itself, whatever T's completeness
        template<class U = T>
        requires NotBox<U> && (!Derived<U>) && std::is_constructible_v<T, U&&>
        SGCL_INLINE_HOT explicit(!std::is_convertible_v<U&&, T>) box(U&& value) noexcept(Nothrow<U>) {
            _not_sliced(value);
            _make(std::forward<U>(value));
        }

        // A copy of the value, of its own
        SGCL_INLINE_HOT box(const box& o) noexcept(Nothrow<const T&>)
        requires std::is_copy_constructible_v<T> {
            _held(o);
            _make(*o._p);
        }

        // In unmanaged memory from unmanaged memory: the object handed over;
        // otherwise the value moved, the source holding a moved-from value
        SGCL_INLINE_HOT box(box&& o) noexcept(Nothrow<T&&>)
        requires std::is_move_constructible_v<T> {
            if (detail::traced_place(this)) {
                _held(o);
                ::new (static_cast<void*>(_storage)) T(std::move(*o._p));
                _p = _here();
            } else if (!o._in_place()) {
                _p = std::exchange(o._p, nullptr);
            } else {
                _p = _unique(std::move(*o._p));
            }
        }

        SGCL_INLINE_HOT ~box() noexcept {
            if (_in_place()) {
                std::destroy_at(_p);
            } else if (_p) {
                detail::delete_unique(_p);   // the unique_ptr's deleter: the destructor now, the slot the sweep's
            }
        }

        // The value assigned: each box keeps its place
        SGCL_INLINE_HOT box& operator=(const box& o) noexcept(std::is_nothrow_copy_assignable_v<T> && Nothrow<const T&>)
        requires std::is_copy_assignable_v<T> && std::is_copy_constructible_v<T> {
            _held(o);
            if (_p) {
                *_p = *o._p;
            } else {
                _p = _unique(*o._p);
            }
            return *this;
        }

        // Between two boxes in unmanaged memory the object handed over (the
        // old value destroyed at once); otherwise the value moved
        SGCL_INLINE_HOT box& operator=(box&& o) noexcept(std::is_nothrow_move_assignable_v<T> && Nothrow<T&&>)
        requires std::is_move_assignable_v<T> && std::is_move_constructible_v<T> {
            if (this == &o) {
                return *this;
            }
            if (!_in_place() && !o._in_place()) {
                if (auto old = std::exchange(_p, std::exchange(o._p, nullptr))) {
                    detail::delete_unique(old);
                }
            } else {
                _held(o);
                if (_p) {
                    *_p = std::move(*o._p);
                } else {
                    _p = _unique(std::move(*o._p));
                }
            }
            return *this;
        }

        SGCL_INLINE_HOT T* get() noexcept {
            return _p;
        }

        SGCL_INLINE_HOT const T* get() const noexcept {
            return _p;
        }

        SGCL_INLINE_HOT T& operator*() noexcept {
            assert(_p && "a box moved from holds nothing");
            return *_p;
        }

        SGCL_INLINE_HOT const T& operator*() const noexcept {
            assert(_p && "a box moved from holds nothing");
            return *_p;
        }

        SGCL_INLINE_HOT T* operator->() noexcept {
            assert(_p && "a box moved from holds nothing");
            return _p;
        }

        SGCL_INLINE_HOT const T* operator->() const noexcept {
            assert(_p && "a box moved from holds nothing");
            return _p;
        }

        // The values exchanged; two boxes in unmanaged memory exchange
        // their objects
        SGCL_INLINE_HOT void swap(box& o) noexcept(std::is_nothrow_swappable_v<T>)
        requires std::is_swappable_v<T> {
            if (!_in_place() && !o._in_place()) {
                std::swap(_p, o._p);
            } else {
                _held(*this);
                _held(o);
                using std::swap;
                swap(*_p, *o._p);
            }
        }

    private:
        // The value made where this box is (detail/placement.h)
        template<class... A>
        SGCL_INLINE_HOT void _make(A&&... a) noexcept(Nothrow<A...>) {
            if (detail::traced_place(this)) {
                ::new (static_cast<void*>(_storage)) T(std::forward<A>(a)...);
                _p = _here();
            } else {
                _p = _unique(std::forward<A>(a)...);
            }
        }

        // The value in a managed object of its own, owned here. Without
        // arguments value-initialized, as in place (make_tracked
        // default-initializes: a trivial T is made again over it)
        template<class... A>
        static T* _unique(A&&... a) noexcept(Nothrow<A...>) {
            auto u = make_tracked<T>(std::forward<A>(a)...);
            if constexpr (sizeof...(A) == 0 && std::is_trivial_v<T>) {
                ::new (static_cast<void*>(u.get())) T();
            }
            return u.release();
        }

        // Debug: a T passed by a reference to a derived object, sliced by
        // the copy (owner 2026-10-17): its dynamic type, when T has one
        // (typeid, compared by same_type: an object made in another image
        // of a shared build carries that image's typeinfo), or the type of
        // the managed object it starts, when that object is of a type
        // derived from T (detail::sliced_in_heap). A T that is a member of
        // another object at an offset, or at offset 0 of an object not
        // derived from T, is no slicing. Nothing in Release
        template<class... A>
        SGCL_INLINE_HOT static void _not_sliced([[maybe_unused]] const A&... a) noexcept {
#if !defined(NDEBUG)
            if constexpr (sizeof...(A) == 1 && (std::is_same_v<A, T> && ...)) {
                const T& v = (a, ...);
                if constexpr (std::is_polymorphic_v<T>) {
                    assert(detail::same_type(typeid(v), typeid(T)) && "box<T> would slice a derived object: hold it by box_ptr<T>");
                }
                assert(!detail::sliced_in_heap(std::addressof(v), typeid(T)) && "box<T> would slice a derived object: hold it by box_ptr<T>");
            }
#endif
        }

        // Every read of a value (Debug): a box moved from in unmanaged
        // memory holds nothing
        SGCL_INLINE_HOT static void _held(const box& b) noexcept {
            assert(b._p && "a box moved from holds nothing");
            (void)b;
        }

        SGCL_INLINE_HOT T* _here() noexcept {
            return std::launder(reinterpret_cast<T*>(_storage));
        }

        SGCL_INLINE_HOT bool _in_place() const noexcept {
            return static_cast<const void*>(_p) == static_cast<const void*>(_storage);
        }

        alignas(T) std::byte _storage[sizeof(T) < sizeof(void*) ? sizeof(void*) : sizeof(T)];   // the value in place
        T* _p;   // the value: _storage, or the object owned in unmanaged memory (null once handed over)
    };

    template<class T>
    box(T) -> box<T>;

    template<class T>
    requires std::is_swappable_v<T>
    SGCL_INLINE_HOT void swap(box<T>& a, box<T>& b) noexcept(std::is_nothrow_swappable_v<T>) {
        a.swap(b);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::box<int>) == 16);
    static_assert(alignof(sgcl::box<int>) == 8);
}
#endif
// ABI layout end
