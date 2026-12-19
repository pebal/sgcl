//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The compatibility tests of the library's own declarations of system
// functions (the rule for platform headers: a declaration under a name of
// the library's, bound to the system's symbol by an asm label, held against
// the SDK's header by a test that includes it).
//
// same_function<Ours, Theirs>() holds a declaration's function type against
// the SDK's where the two cannot be the same C++ type (the library names an
// opaque object `const void*` where the SDK has CFStringRef, a bool where it
// has Boolean, uint8_t where it has an enumeration of that type): the same
// number of parameters, the same variadic form, and the result and every
// parameter the same as the processor's calling convention passes it — a
// pointer, a signed integer, an unsigned integer (bool among them) or a
// floating value, of the same size. A pointer to a function is held as a
// function, recursively (a callback's parameters); a pointer to a number as
// a pointer to that number; a pointer to anything else (void, a structure,
// an opaque type) as a pointer, the structures' layouts being held apart by
// the tests' own static_asserts. A structure passed by value must be the
// same type. What it cannot see: whether an int means the same as another
// int (a flag word for a count), and attributes that are no part of the
// type (not_tail_called, availability, nullability).
//
// same_symbol(ours, theirs, name) holds that a declaration and the SDK's are
// the symbol the loader resolves for `name`. The addresses are compared as
// the loader resolved the symbol (dlsym): two declarations are two functions
// (or objects) to the optimizer, which may fold an == between them to false,
// so each goes through a volatile first.
#pragma once

#include <cstddef>
#include <dlfcn.h>
#include <type_traits>

namespace sgcl_test::abi {
    enum class Kind {
        Void,
        Pointer,
        Signed,
        Unsigned,
        Floating,
        Other,   // a structure or union by value
    };

    template<class T>
    constexpr Kind kind_of() noexcept {
        using U = std::remove_cv_t<T>;
        if constexpr (std::is_void_v<U>) {
            return Kind::Void;
        } else if constexpr (std::is_pointer_v<U> || std::is_null_pointer_v<U>) {
            return Kind::Pointer;
        } else if constexpr (std::is_enum_v<U>) {
            return kind_of<std::underlying_type_t<U>>();
        } else if constexpr (std::is_integral_v<U>) {
            return std::is_signed_v<U> ? Kind::Signed : Kind::Unsigned;
        } else if constexpr (std::is_floating_point_v<U>) {
            return Kind::Floating;
        } else {
            return Kind::Other;
        }
    }

    template<class T>
    constexpr std::size_t size_of() noexcept {
        if constexpr (std::is_void_v<T>) {
            return 0;
        } else {
            return sizeof(T);
        }
    }

    template<class... A>
    struct Pack {};

    // A function type with its noexcept dropped (no part of the calling
    // convention)
    template<class F>
    struct Signature;

    template<class R, class... A>
    struct Signature<R(A...)> {
        using result = R;
        using params = Pack<A...>;
        static constexpr bool variadic = false;
    };

    template<class R, class... A>
    struct Signature<R(A...) noexcept> : Signature<R(A...)> {};

    template<class R, class... A>
    struct Signature<R(A..., ...)> {
        using result = R;
        using params = Pack<A...>;
        static constexpr bool variadic = true;
    };

    template<class R, class... A>
    struct Signature<R(A..., ...) noexcept> : Signature<R(A..., ...)> {};

    template<class F, class G>
    constexpr bool same_function() noexcept;

    template<class A, class B>
    constexpr bool same_value() noexcept;

    template<class P, class Q>
    constexpr bool same_target() noexcept {
        using X = std::remove_cv_t<P>;
        using Y = std::remove_cv_t<Q>;
        constexpr bool fx = std::is_function_v<X>;
        constexpr bool fy = std::is_function_v<Y>;
        constexpr bool nx = std::is_arithmetic_v<X> || std::is_enum_v<X> || std::is_pointer_v<X>;
        constexpr bool ny = std::is_arithmetic_v<Y> || std::is_enum_v<Y> || std::is_pointer_v<Y>;
        if constexpr (fx || fy) {
            if constexpr (fx && fy) {
                return same_function<X, Y>();
            } else {
                return false;
            }
        } else if constexpr (nx || ny) {
            if constexpr (nx && ny) {
                return same_value<X, Y>();
            } else {
                return false;
            }
        } else {
            return true;   // void, a structure, an opaque type: a pointer to an object
        }
    }

    template<class A, class B>
    constexpr bool same_value() noexcept {
        using X = std::remove_cv_t<A>;
        using Y = std::remove_cv_t<B>;
        if constexpr (kind_of<X>() != kind_of<Y>() || size_of<X>() != size_of<Y>()) {
            return false;
        } else if constexpr (kind_of<X>() == Kind::Other) {
            return std::is_same_v<X, Y>;
        } else if constexpr (kind_of<X>() == Kind::Pointer && !std::is_null_pointer_v<X> && !std::is_null_pointer_v<Y>) {
            return same_target<std::remove_pointer_t<X>, std::remove_pointer_t<Y>>();
        } else {
            return true;
        }
    }

    template<class P, class Q>
    struct SamePack : std::false_type {};

    template<class... A, class... B>
        requires(sizeof...(A) == sizeof...(B))
    struct SamePack<Pack<A...>, Pack<B...>> : std::bool_constant<(same_value<A, B>() && ...)> {};

    template<class F, class G>
    constexpr bool same_function() noexcept {
        using S = Signature<F>;
        using T = Signature<G>;
        return S::variadic == T::variadic && same_value<typename S::result, typename T::result>() &&
               SamePack<typename S::params, typename T::params>::value;
    }

    // The function types of two declarations: same_function<decltype(ours), decltype(theirs)>
    template<class F, class G>
    constexpr bool same_function(F*, G*) noexcept {
        return same_function<F, G>();
    }

    // What the comparison tells apart, and what it lets pass
    namespace self_check {
        struct Opaque;
        static_assert(same_function<int(long), int(long) noexcept>());
        static_assert(same_function<bool(), unsigned char()>());   // Boolean
        static_assert(same_function<void(const void*), void(Opaque*)>());
        static_assert(same_function<void(const unsigned*), void(unsigned*)>());
        static_assert(!same_function<int(long), int(int)>());   // a size
        static_assert(!same_function<int(unsigned), int(int)>());   // a sign
        static_assert(!same_function<bool(), signed char()>());   // BOOL on x86-64
        static_assert(!same_function<void(double), void(float)>());
        static_assert(!same_function<void(int), void(int, int)>());   // a count
        static_assert(!same_function<void(int, ...), void(int)>());   // variadic
        static_assert(!same_function<void(void*), void(long)>());   // a pointer for a word
        static_assert(!same_function<void(const unsigned*), void(const unsigned long*)>());
        static_assert(!same_function<void(void (*)(int)), void(void (*)(long))>());   // a callback's parameter
        static_assert(!same_function<void(void (*)(int)), void(void*)>());
    }

    // Both declarations the symbol the loader finds for `name`
    template<class A, class B>
    bool same_symbol(A* ours, B* theirs, const char* name) {
        const void* symbol = ::dlsym(RTLD_DEFAULT, name);
        const void* volatile a = reinterpret_cast<const void*>(ours);
        const void* volatile b = reinterpret_cast<const void*>(theirs);
        return symbol != nullptr && a == symbol && b == symbol;
    }
}
