//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>

#include <compare>
#include <concepts>
#include <type_traits>

namespace sgcl::inline v1::detail {
    // [expos.only.func] synth-three-way: <=> when the type has it, else a
    // weak ordering built from operator<, so that the containers compare
    // for every type the standard containers compare.
    struct SynthThreeWay {
        template<class T, class U>
        SGCL_INLINE_HOT constexpr auto operator()(const T& t, const U& u) const
            requires requires {
                { t < u } -> std::convertible_to<bool>;
                { u < t } -> std::convertible_to<bool>;
            } {
            if constexpr(std::three_way_comparable_with<T, U>) {
                return t <=> u;
            } else {
                if (t < u) {
                    return std::weak_ordering::less;
                }
                if (u < t) {
                    return std::weak_ordering::greater;
                }
                return std::weak_ordering::equivalent;
            }
        }
    };

    inline constexpr SynthThreeWay synth_three_way;

    template<class T, class U = T>
    using SynthThreeWayResult = decltype(synth_three_way(std::declval<T&>(), std::declval<U&>()));

    // The three-way comparison of two elements as the containers' <=>
    // orders them (mixin/comparable.h): two chars as unsigned chars, the
    // library's order of char (RULES §5 "char order", DESIGN 719: the one
    // place beside sgcl::less that holds the rule), every other pair by
    // synth-three-way
    struct ThreeWay {
        template<class A, class B>
        SGCL_INLINE_HOT constexpr auto operator()(const A& a, const B& b) const
            requires (std::is_same_v<A, char> && std::is_same_v<B, char>) || requires { synth_three_way(a, b); } {
            if constexpr (std::is_same_v<A, char> && std::is_same_v<B, char>) {
                return static_cast<unsigned char>(a) <=> static_cast<unsigned char>(b);
            } else {
                return synth_three_way(a, b);
            }
        }
    };

    // The category of the containers' <=> for an element type T, computed
    // from the type alone (DESIGN 705 point 5, 755): strong_ordering for
    // char; what T's own <=> gives (strong for int, partial for double, what
    // a program's type declares) for a T with <=>; weak_ordering for a T
    // with < alone (synth-three-way); no `type` for a T without comparison,
    // so an operator whose return type names it drops out of overload
    // resolution. From the type and not from a body: the first odr-use of
    // a type that holds a container of itself and defaults its <=> with an
    // explicit category would otherwise fall inside that body, a
    // recursion the compiler refuses. Partial specializations, not a
    // conditional_t: compare_three_way_result_t of a type without <=> may
    // not be named
    template<class T>
    struct ThreeWayResult {};

    template<class T>
    requires std::is_same_v<T, char>
    struct ThreeWayResult<T> {
        using type = std::strong_ordering;
    };

    template<class T>
    requires (!std::is_same_v<T, char>) && std::three_way_comparable<T>
    struct ThreeWayResult<T> {
        using type = std::compare_three_way_result_t<T>;
    };

    template<class T>
    requires (!std::is_same_v<T, char>) && (!std::three_way_comparable<T>) && requires(const T& a, const T& b) { { a < b } -> std::convertible_to<bool>; }
    struct ThreeWayResult<T> {
        using type = std::weak_ordering;
    };
}
