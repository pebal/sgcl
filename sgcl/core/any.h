//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_storage.h>

#include <any>
#include <initializer_list>
#include <type_traits>
#include <typeinfo>
#include <utility>

namespace sgcl::inline v1 {
    using std::bad_any_cast;

    // An any with the interface of std::any, safe to hold a tracked
    // pointer or an object with tracked pointers inside. std::any keeps a
    // small value in a buffer inside itself, where a tracked_ptr would
    // share its word with the data of other values (the offset leaves the
    // type's pointer map by elimination: README, Pointer maps), and a
    // large one on the unmanaged heap, where a tracked_ptr may not live.
    // Here a value goes to one of three places by what it is
    // (detail/value_storage.h): a pointer word (tracked_ptr of either
    // kind, weak_ptr) into a word of the any that holds null or an
    // address and nothing else; a small value that cannot hold a pointer
    // into a buffer of 16 bytes; anything else into a managed node of its
    // own, held by a pointer in the same word and traced through its own
    // pointer map, destroyed the moment the any drops it (the node
    // reclaimed later, as a container's), so that a value pointing back
    // at the any's owner is a cycle collected like any other. The
    // interface is that of std::any: the constructors, in_place_type,
    // emplace, reset, swap, has_value, type, any_cast and make_any; a
    // copy of a value in a node is a node of its own. The word is a
    // tracked_ptr, so an any lives where one may: on a stack or in a
    // managed object. A value larger than a page is not supported. 32
    // bytes.
    class any : detail::ValueStorage<> {
        using Storage = detail::ValueStorage<>;

        template<class T>
        struct IsInPlace : std::false_type {};

        template<class T>
        struct IsInPlace<std::in_place_type_t<T>> : std::true_type {};

    public:
        any() noexcept = default;

        any(const any& o) = default;

        any(any&& o) noexcept = default;

        template<class T, class VT = std::decay_t<T>>
        requires (!std::is_same_v<VT, any> && !IsInPlace<VT>::value && std::is_copy_constructible_v<VT>)
        SGCL_INLINE_HOT any(T&& value) noexcept(std::is_nothrow_constructible_v<VT, T>) {
            this->template _emplace<VT, true, nullptr>(std::forward<T>(value));
        }

        template<class T, class... A, class VT = std::decay_t<T>>
        requires std::is_constructible_v<VT, A...> && std::is_copy_constructible_v<VT>
        SGCL_INLINE_HOT explicit any(std::in_place_type_t<T>, A&&... a) noexcept(std::is_nothrow_constructible_v<VT, A...>) {
            this->template _emplace<VT, true, nullptr>(std::forward<A>(a)...);
        }

        template<class T, class U, class... A, class VT = std::decay_t<T>>
        requires std::is_constructible_v<VT, std::initializer_list<U>&, A...> && std::is_copy_constructible_v<VT>
        SGCL_INLINE_HOT explicit any(std::in_place_type_t<T>, std::initializer_list<U> il, A&&... a) noexcept(std::is_nothrow_constructible_v<VT, std::initializer_list<U>&, A...>) {
            this->template _emplace<VT, true, nullptr>(il, std::forward<A>(a)...);
        }

        ~any() noexcept = default;

        SGCL_INLINE_HOT any& operator=(const any& o) {
            any(o).swap(*this);
            return *this;
        }

        SGCL_INLINE_HOT any& operator=(any&& o) noexcept {
            any(std::move(o)).swap(*this);
            return *this;
        }

        template<class T, class VT = std::decay_t<T>>
        requires (!std::is_same_v<VT, any> && std::is_copy_constructible_v<VT>)
        SGCL_INLINE_HOT any& operator=(T&& value) noexcept(std::is_nothrow_constructible_v<VT, T>) {
            any(std::forward<T>(value)).swap(*this);
            return *this;
        }

        template<class T, class... A, class VT = std::decay_t<T>>
        requires std::is_constructible_v<VT, A...> && std::is_copy_constructible_v<VT>
        SGCL_INLINE_HOT VT& emplace(A&&... a) noexcept(std::is_nothrow_constructible_v<VT, A...>) {
            reset();
            return this->template _emplace<VT, true, nullptr>(std::forward<A>(a)...);
        }

        template<class T, class U, class... A, class VT = std::decay_t<T>>
        requires std::is_constructible_v<VT, std::initializer_list<U>&, A...> && std::is_copy_constructible_v<VT>
        SGCL_INLINE_HOT VT& emplace(std::initializer_list<U> il, A&&... a) noexcept(std::is_nothrow_constructible_v<VT, std::initializer_list<U>&, A...>) {
            reset();
            return this->template _emplace<VT, true, nullptr>(il, std::forward<A>(a)...);
        }

        // The value destroyed now, on this thread, wherever it is
        SGCL_INLINE_HOT void reset() noexcept {
            this->_reset();
        }

        SGCL_INLINE_HOT void swap(any& o) noexcept {
            this->_swap(o);
        }

        SGCL_INLINE_HOT bool has_value() const noexcept {
            return this->_manager != nullptr;
        }

        SGCL_INLINE_HOT const std::type_info& type() const noexcept {
            return this->_manager ? this->_manager->type : typeid(void);
        }

    private:
        template<class T>
        friend const T* any_cast(const any*) noexcept;
        template<class T>
        friend T* any_cast(any*) noexcept;
    };

    SGCL_INLINE_HOT void swap(any& l, any& r) noexcept {
        l.swap(r);
    }

    template<class T, class... A>
    SGCL_INLINE_HOT any make_any(A&&... a) noexcept(std::is_nothrow_constructible_v<std::decay_t<T>, A...>) {
        return any(std::in_place_type<T>, std::forward<A>(a)...);
    }

    template<class T, class U, class... A>
    SGCL_INLINE_HOT any make_any(std::initializer_list<U> il, A&&... a) noexcept(std::is_nothrow_constructible_v<std::decay_t<T>, std::initializer_list<U>&, A...>) {
        return any(std::in_place_type<T>, il, std::forward<A>(a)...);
    }

    template<class T>
    SGCL_INLINE_HOT const T* any_cast(const any* a) noexcept {
        static_assert(!std::is_void_v<T>, "any_cast to void");
        return a && a->_manager && detail::same_type(a->_manager->type, typeid(T)) ? static_cast<const T*>(a->_manager->get(*a)) : nullptr;
    }

    template<class T>
    SGCL_INLINE_HOT T* any_cast(any* a) noexcept {
        static_assert(!std::is_void_v<T>, "any_cast to void");
        return a && a->_manager && detail::same_type(a->_manager->type, typeid(T)) ? static_cast<T*>(a->_manager->get(*a)) : nullptr;
    }

    template<class T, class U = std::remove_cvref_t<T>>
    requires std::is_constructible_v<T, const U&>
    SGCL_INLINE_HOT T any_cast(const any& a) {
        auto p = any_cast<U>(&a);
        if (!p) {
            throw bad_any_cast();
        }
        return static_cast<T>(*p);
    }

    template<class T, class U = std::remove_cvref_t<T>>
    requires std::is_constructible_v<T, U&>
    SGCL_INLINE_HOT T any_cast(any& a) {
        auto p = any_cast<U>(&a);
        if (!p) {
            throw bad_any_cast();
        }
        return static_cast<T>(*p);
    }

    template<class T, class U = std::remove_cvref_t<T>>
    requires std::is_constructible_v<T, U>
    SGCL_INLINE_HOT T any_cast(any&& a) {
        auto p = any_cast<U>(&a);
        if (!p) {
            throw bad_any_cast();
        }
        return static_cast<T>(std::move(*p));
    }
}
