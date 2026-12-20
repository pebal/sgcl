//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/value_storage.h>

#include <cassert>
#include <cstddef>
#include <functional>
#include <initializer_list>
#include <type_traits>
#include <typeinfo>
#include <utility>

namespace sgcl::inline v1 {
    using std::bad_function_call;

    namespace detail {
        template<class R, bool Const, bool Noexcept, class... Args>
        class MoveOnlyFunction;

        // A move_only_function of any signature: the class below or one
        // derived from it (deduction takes the base)
        template<class R, bool Const, bool Noexcept, class... Args>
        std::true_type is_move_only_function(const MoveOnlyFunction<R, Const, Noexcept, Args...>*);
        std::false_type is_move_only_function(...);

        template<class F>
        inline constexpr bool IsMoveOnlyFunction = decltype(is_move_only_function(std::declval<F*>()))::value;

        // A null function pointer, member pointer or empty function: what
        // std::function treats as nothing to hold. A function of either
        // library is known by its target_type, a move_only_function (which
        // has none) by its class.
        template<class F>
        bool callable_is_null(const F& f) noexcept {
            if constexpr(std::is_pointer_v<F> || std::is_member_pointer_v<F>) {
                return f == nullptr;
            } else if constexpr(IsMoveOnlyFunction<F> || requires { typename F::result_type; f.target_type(); static_cast<bool>(!f); }) {
                return !f;
            } else {
                return false;
            }
        }

        template<class T>
        struct IsInPlaceType : std::false_type {};

        template<class T>
        struct IsInPlaceType<std::in_place_type_t<T>> : std::true_type {};

        template<class R, class F, class... A>
        SGCL_INLINE_HOT R invoke_as(F& f, A&&... a) noexcept(std::is_nothrow_invocable_r_v<R, F&, A...>) {
            if constexpr(std::is_void_v<R>) {
                std::invoke(f, std::forward<A>(a)...);
            } else {
                return std::invoke(f, std::forward<A>(a)...);
            }
        }

        // The signature a class's operator() has: the deduction guide of
        // function from a functor
        template<class T>
        struct CallSignature;

        template<class G, class R, class... A>
        struct CallSignature<R (G::*)(A...)> { using type = R(A...); };
        template<class G, class R, class... A>
        struct CallSignature<R (G::*)(A...) const> { using type = R(A...); };
        template<class G, class R, class... A>
        struct CallSignature<R (G::*)(A...) noexcept> { using type = R(A...); };
        template<class G, class R, class... A>
        struct CallSignature<R (G::*)(A...) const noexcept> { using type = R(A...); };
        template<class G, class R, class... A>
        struct CallSignature<R (G::*)(A...) &> { using type = R(A...); };
        template<class G, class R, class... A>
        struct CallSignature<R (G::*)(A...) const &> { using type = R(A...); };
        template<class G, class R, class... A>
        struct CallSignature<R (G::*)(A...) & noexcept> { using type = R(A...); };
        template<class G, class R, class... A>
        struct CallSignature<R (G::*)(A...) const & noexcept> { using type = R(A...); };
    }

    template<class Signature>
    class function;

    // A function with the interface of std::function whose closure may
    // capture tracked pointers: the closure lives in a managed node of
    // its own (detail/value_storage.h), held by a pointer in the function's
    // word and traced through its own pointer map, so that a closure
    // capturing the object that holds the function is a cycle collected
    // like any other; a small closure without pointers lives in the
    // function itself. Copyable when the callable is (a copy of a closure
    // in a node is a node of its own); the callable is called as an
    // lvalue, as std::function calls it; bad_function_call (the one of
    // std) on an empty function; the closure destroyed the moment the
    // function drops it. The word is a tracked_ptr, so a function lives
    // where one may: on a stack or in a managed object. 32 bytes.
    template<class R, class... Args>
    class function<R(Args...)> : detail::ValueStorage<R (*)(const void*, Args&&...)> {
        using Storage = detail::ValueStorage<R (*)(const void*, Args&&...)>;   // the invoker gets the storage as a void pointer

        template<class F>
        static constexpr bool Callable = !std::is_same_v<F, function> && std::is_invocable_r_v<R, F&, Args...>;

    public:
        using result_type = R;

        function() noexcept = default;

        SGCL_INLINE_HOT function(std::nullptr_t) noexcept {
        }

        function(const function& o) = default;

        function(function&& o) noexcept = default;

        // From a callable: nothing to hold for a null function pointer,
        // a null member pointer or an empty function
        template<class F, class VF = std::decay_t<F>>
        requires Callable<VF> && std::is_copy_constructible_v<VF>
        SGCL_INLINE_HOT function(F&& f) noexcept(std::is_nothrow_constructible_v<VF, F>) {
            if (!detail::callable_is_null(f)) {
                this->template _emplace<VF, true, &_call<VF>>(std::forward<F>(f));
            }
        }

        ~function() noexcept = default;

        SGCL_INLINE_HOT function& operator=(const function& o) {
            function(o).swap(*this);
            return *this;
        }

        SGCL_INLINE_HOT function& operator=(function&& o) noexcept {
            function(std::move(o)).swap(*this);
            return *this;
        }

        SGCL_INLINE_HOT function& operator=(std::nullptr_t) noexcept {
            this->_reset();
            return *this;
        }

        template<class F, class VF = std::decay_t<F>>
        requires Callable<VF> && std::is_copy_constructible_v<VF>
        SGCL_INLINE_HOT function& operator=(F&& f) noexcept(std::is_nothrow_constructible_v<VF, F>) {
            function(std::forward<F>(f)).swap(*this);
            return *this;
        }

        template<class F>
        requires Callable<std::reference_wrapper<F>>
        SGCL_INLINE_HOT function& operator=(std::reference_wrapper<F> f) noexcept {
            function(f).swap(*this);
            return *this;
        }

        SGCL_INLINE_HOT void swap(function& o) noexcept {
            this->_swap(o);
        }

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return this->_manager != nullptr;
        }

        SGCL_INLINE_HOT R operator()(Args... a) const {
            if (!this->_manager) {
                throw bad_function_call();
            }
            return this->_manager->extra(this, std::forward<Args>(a)...);
        }

        SGCL_INLINE_HOT const std::type_info& target_type() const noexcept {
            return this->_manager ? this->_manager->type : typeid(void);
        }

        template<class T>
        SGCL_INLINE_HOT T* target() noexcept {
            return this->_manager && detail::same_type(this->_manager->type, typeid(T)) ? static_cast<T*>(this->_get()) : nullptr;
        }

        template<class T>
        SGCL_INLINE_HOT const T* target() const noexcept {
            return this->_manager && detail::same_type(this->_manager->type, typeid(T)) ? static_cast<const T*>(this->_get()) : nullptr;
        }

    private:
        // Never forced inline: a callable that holds a function of the same
        // signature may call this same invoker again, and GCC refuses a forced
        // function it meets inside itself (DESIGN 1719)
        template<class F>
        static R _call(const void* s, Args&&... a) {
            return detail::invoke_as<R>(*Storage::template _value<F>(*static_cast<const Storage*>(s)), std::forward<Args>(a)...);
        }
    };

    template<class R, class... Args>
    function(R (*)(Args...)) -> function<R(Args...)>;

    template<class F>
    function(F) -> function<typename detail::CallSignature<decltype(&F::operator())>::type>;

    template<class R, class... Args>
    SGCL_INLINE_HOT void swap(function<R(Args...)>& l, function<R(Args...)>& r) noexcept {
        l.swap(r);
    }

    template<class R, class... Args>
    SGCL_INLINE_HOT bool operator==(const function<R(Args...)>& f, std::nullptr_t) noexcept {
        return !f;
    }

    namespace detail {
        // move_only_function's one implementation for the signatures with
        // and without const and noexcept: the qualifiers are the class's
        // parameters
        template<class R, bool Const, bool Noexcept, class... Args>
        class MoveOnlyFunction : ValueStorage<R (*)(const void*, Args&&...)> {
            using Storage = ValueStorage<R (*)(const void*, Args&&...)>;

            template<class F>
            using CallAs = std::conditional_t<Const, const F, F>;

            template<class F>
            static constexpr bool Callable = (Noexcept ? std::is_nothrow_invocable_r_v<R, CallAs<F>&, Args...> : std::is_invocable_r_v<R, CallAs<F>&, Args...>);

        public:
            using result_type = R;

            MoveOnlyFunction() noexcept = default;

            SGCL_INLINE_HOT MoveOnlyFunction(std::nullptr_t) noexcept {
            }

            MoveOnlyFunction(MoveOnlyFunction&& o) noexcept = default;

            MoveOnlyFunction(const MoveOnlyFunction&) = delete;

            template<class F, class VF = std::decay_t<F>>
            requires (!std::is_same_v<VF, MoveOnlyFunction>) && (!IsInPlaceType<VF>::value) && Callable<VF> && std::is_constructible_v<VF, F>
            SGCL_INLINE_HOT MoveOnlyFunction(F&& f) noexcept(std::is_nothrow_constructible_v<VF, F>) {
                if (!callable_is_null(f)) {
                    this->template _emplace<VF, false, &_call<VF>>(std::forward<F>(f));
                }
            }

            template<class T, class... A, class VF = std::decay_t<T>>
            requires Callable<VF> && std::is_constructible_v<VF, A...>
            SGCL_INLINE_HOT explicit MoveOnlyFunction(std::in_place_type_t<T>, A&&... a) noexcept(std::is_nothrow_constructible_v<VF, A...>) {
                this->template _emplace<VF, false, &_call<VF>>(std::forward<A>(a)...);
            }

            template<class T, class U, class... A, class VF = std::decay_t<T>>
            requires Callable<VF> && std::is_constructible_v<VF, std::initializer_list<U>&, A...>
            SGCL_INLINE_HOT explicit MoveOnlyFunction(std::in_place_type_t<T>, std::initializer_list<U> il, A&&... a) noexcept(std::is_nothrow_constructible_v<VF, std::initializer_list<U>&, A...>) {
                this->template _emplace<VF, false, &_call<VF>>(il, std::forward<A>(a)...);
            }

            ~MoveOnlyFunction() noexcept = default;

            SGCL_INLINE_HOT MoveOnlyFunction& operator=(MoveOnlyFunction&& o) noexcept {
                MoveOnlyFunction(std::move(o)).swap(*this);
                return *this;
            }

            MoveOnlyFunction& operator=(const MoveOnlyFunction&) = delete;

            SGCL_INLINE_HOT MoveOnlyFunction& operator=(std::nullptr_t) noexcept {
                this->_reset();
                return *this;
            }

            template<class F>
            requires std::is_constructible_v<MoveOnlyFunction, F>
            SGCL_INLINE_HOT MoveOnlyFunction& operator=(F&& f) noexcept(std::is_nothrow_constructible_v<MoveOnlyFunction, F>) {
                MoveOnlyFunction(std::forward<F>(f)).swap(*this);
                return *this;
            }

            SGCL_INLINE_HOT void swap(MoveOnlyFunction& o) noexcept {
                this->_swap(o);
            }

            SGCL_INLINE_HOT explicit operator bool() const noexcept {
                return this->_manager != nullptr;
            }

            // Calling an empty one is undefined, as with std (asserted here)
            SGCL_INLINE_HOT R operator()(Args... a) noexcept(Noexcept)
            requires (!Const) {
                assert(this->_manager && "an empty move_only_function called");
                return this->_manager->extra(this, std::forward<Args>(a)...);
            }

            SGCL_INLINE_HOT R operator()(Args... a) const noexcept(Noexcept)
            requires Const {
                assert(this->_manager && "an empty move_only_function called");
                return this->_manager->extra(this, std::forward<Args>(a)...);
            }

            SGCL_INLINE_HOT friend void swap(MoveOnlyFunction& l, MoveOnlyFunction& r) noexcept {
                l.swap(r);
            }

            SGCL_INLINE_HOT friend bool operator==(const MoveOnlyFunction& f, std::nullptr_t) noexcept {
                return !f;
            }

        private:
            // Never forced inline, as function's
            template<class F>
            static R _call(const void* s, Args&&... a) noexcept(Noexcept) {
                return invoke_as<R>(*static_cast<CallAs<F>*>(Storage::template _value<F>(*static_cast<const Storage*>(s))), std::forward<Args>(a)...);
            }
        };
    }

    // std::move_only_function for a closure with tracked pointers: the
    // storage of function, a callable that need not be copyable, the
    // signature's const and noexcept honoured (the reference qualifiers
    // are not supported). Calling an empty one is undefined.
    template<class Signature>
    class move_only_function;

    template<class R, class... Args>
    class move_only_function<R(Args...)>
    : public detail::MoveOnlyFunction<R, false, false, Args...> {
        using Base = detail::MoveOnlyFunction<R, false, false, Args...>;
    public:
        using Base::Base;
        using Base::operator=;
    };

    template<class R, class... Args>
    class move_only_function<R(Args...) const>
    : public detail::MoveOnlyFunction<R, true, false, Args...> {
        using Base = detail::MoveOnlyFunction<R, true, false, Args...>;
    public:
        using Base::Base;
        using Base::operator=;
    };

    template<class R, class... Args>
    class move_only_function<R(Args...) noexcept>
    : public detail::MoveOnlyFunction<R, false, true, Args...> {
        using Base = detail::MoveOnlyFunction<R, false, true, Args...>;
    public:
        using Base::Base;
        using Base::operator=;
    };

    template<class R, class... Args>
    class move_only_function<R(Args...) const noexcept>
    : public detail::MoveOnlyFunction<R, true, true, Args...> {
        using Base = detail::MoveOnlyFunction<R, true, true, Args...>;
    public:
        using Base::Base;
        using Base::operator=;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::function<int(int)>) == 32);
    static_assert(alignof(sgcl::function<int(int)>) == 8);
}
#endif
// ABI layout end
