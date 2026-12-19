//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The shapes of a class whose implicit conversion picks bool among the
// arithmetic and the pointer types, for the tables of the constructors that
// take a bool alone and refuse such a class (json, plist, yaml, toml,
// office::cell_value; DESIGN 1456): an operator bool const, not const, of an
// lvalue (`&`, `const&`), of an rvalue (`&&`, `const&&`), explicit (const
// and not), a template of bool alone, inherited, reached through `using`; a
// conversion to bool&, to const bool&, to const bool; to an enumeration of
// bool. Each is asked as an lvalue, a const lvalue, an rvalue and a const
// rvalue, and as an implicit conversion of an lvalue and of an rvalue: none
// constructs the type, so none is ever taken for a number. Beside them the
// classes whose conversion picks another type, or none, which each table
// holds to what the type made of them at the merge base (71b45b4ef): a
// conversion to an int, a double, long double, an enumeration, a pointer, a
// std::string; a catch-all conversion template; two conversions (bool and
// int, int and double); and the classes that keep a route of their own: a
// conversion to a const char* (const and not), which converts to bool too
// and makes a text; a text of the program's (family::text); a class derived
// from the type with an operator bool of its own, which is copied as the
// type.
#pragma once

#include <sgcl/core/family.h>
#include <sgcl/core/mixin/text.h>

#include <concepts>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace sgcl_test {
    struct const_flag {
        operator bool() const noexcept { return true; }
    };

    struct mutable_flag {
        operator bool() noexcept { return true; }
    };

    struct lvalue_flag {
        operator bool() & noexcept { return true; }
    };

    struct const_lvalue_flag {
        operator bool() const& noexcept { return true; }
    };

    struct rvalue_flag {
        operator bool() && noexcept { return true; }
    };

    struct const_rvalue_flag {
        operator bool() const&& noexcept { return true; }
    };

    struct explicit_flag {
        explicit operator bool() const noexcept { return true; }
    };

    struct explicit_mutable_flag {
        explicit operator bool() noexcept { return true; }
    };

    // A conversion to bool not spelled operator bool: to bool&, to const
    // bool&, to const bool (DESIGN 1456, round 3)
    struct ref_flag {
        bool value = true;
        operator bool&() noexcept { return value; }
    };

    struct const_ref_flag {
        bool value = true;
        operator const bool&() const noexcept { return value; }
    };

    struct cv_flag {
        operator const bool() const noexcept { return true; }
    };

    // An operator bool that is a template giving bool alone, inherited, or
    // reached through `using` under private inheritance
    struct bool_template_flag {
        template<class B>
        requires std::same_as<B, bool>
        operator B() const noexcept { return true; }
    };

    struct inherited_flag : const_flag {};

    struct using_flag : private const_flag {
        using const_flag::operator bool;
    };

    // A conversion to an enumeration of bool, which promotes to bool
    enum bool_enum : bool {
        bool_enum_true = true
    };

    struct bool_enum_flag {
        operator bool_enum() const noexcept { return bool_enum_true; }
    };

    // Every value category and cv form of X: never constructs T, never
    // converts to it
    template<class T, class X>
    constexpr bool refused_in_every_form = !std::is_constructible_v<T, X&>
                                        && !std::is_constructible_v<T, const X&>
                                        && !std::is_constructible_v<T, X>
                                        && !std::is_constructible_v<T, const X>
                                        && !std::is_convertible_v<X&, T>
                                        && !std::is_convertible_v<X, T>;

    template<class T>
    constexpr bool refuses_every_bool_class = refused_in_every_form<T, const_flag>
                                           && refused_in_every_form<T, mutable_flag>
                                           && refused_in_every_form<T, lvalue_flag>
                                           && refused_in_every_form<T, const_lvalue_flag>
                                           && refused_in_every_form<T, rvalue_flag>
                                           && refused_in_every_form<T, const_rvalue_flag>
                                           && refused_in_every_form<T, explicit_flag>
                                           && refused_in_every_form<T, explicit_mutable_flag>
                                           && refused_in_every_form<T, ref_flag>
                                           && refused_in_every_form<T, const_ref_flag>
                                           && refused_in_every_form<T, cv_flag>
                                           && refused_in_every_form<T, bool_template_flag>
                                           && refused_in_every_form<T, inherited_flag>
                                           && refused_in_every_form<T, using_flag>
                                           && refused_in_every_form<T, bool_enum_flag>;

    // The classes whose conversion picks another type, or none: each table
    // holds them to the merge base's figures
    struct int_flag {
        operator int() const noexcept { return 1; }
    };

    struct double_flag {
        operator double() const noexcept { return 1.5; }
    };

    struct long_double_flag {
        operator long double() const noexcept { return 1.5L; }
    };

    enum plain_enum {
        plain_one = 1
    };

    struct enum_flag {
        operator plain_enum() const noexcept { return plain_one; }
    };

    enum class scoped_enum {
        one = 1
    };

    struct scoped_enum_flag {
        operator scoped_enum() const noexcept { return scoped_enum::one; }
    };

    // A pointer that is no text of char: the merge base made a boolean of it
    // in json, plist and cell_value through its constructor of bool, which
    // took every pointer; since the bool alone none takes it (DESIGN 1456,
    // item 3), as none takes the pointer itself
    struct pointer_flag {
        int value = 0;
        operator int*() noexcept { return &value; }
    };

    struct void_pointer_flag {
        operator void*() const noexcept { return nullptr; }
    };

    struct std_string_flag {
        operator std::string() const { return "std"; }
    };

    struct any_flag {
        template<class U>
        operator U() const { return U(1); }
    };

    struct bool_and_int_flag {
        operator bool() const noexcept { return true; }
        operator int() const noexcept { return 1; }
    };

    struct int_and_double_flag {
        operator int() const noexcept { return 1; }
        operator double() const noexcept { return 1; }
    };

    // Taken in the four value categories, and not by an implicit
    // conversion (two user conversions do not copy-initialize)
    template<class T, class X>
    constexpr bool taken_directly = std::is_constructible_v<T, X&>
                                 && std::is_constructible_v<T, const X&>
                                 && std::is_constructible_v<T, X>
                                 && std::is_constructible_v<T, const X>
                                 && !std::is_convertible_v<X&, T>
                                 && !std::is_convertible_v<X, T>;

    // Refused by every type, as at the merge base
    template<class T>
    constexpr bool refuses_as_before = refused_in_every_form<T, scoped_enum_flag>
                                    && refused_in_every_form<T, std_string_flag>
                                    && refused_in_every_form<T, bool_and_int_flag>;

    // Refused by every type since the bool alone (item 3)
    template<class T>
    constexpr bool refuses_a_pointer_class = refused_in_every_form<T, pointer_flag>
                                          && refused_in_every_form<T, void_pointer_flag>;

    // What T makes of X in each of the four value categories, all of kind k
    template<class T, class X, class K>
    bool makes_in_every_form(K k) {
        X a{};
        const X b{};
        X c{};
        const X d{};
        return T(a).type() == k && T(b).type() == k && T(std::move(c)).type() == k && T(std::move(d)).type() == k;
    }

    // A conversion to a text, not to bool: const and not
    struct a_text {
        operator const char*() const noexcept { return "converted"; }
    };

    struct a_mutable_text {
        operator const char*() noexcept { return "converted"; }
    };

    // A text of the program's
    struct own_text : sgcl::mixin::text<own_text> {
        using families = sgcl::families<sgcl::family::text>;
        std::string_view as_string_view() const noexcept { return "own"; }
    };

    // A class derived from the type with an operator bool of its own, const
    // and not
    template<class T>
    struct derived_flag : T {
        using T::T;
        operator bool() const noexcept { return true; }
    };

    template<class T>
    struct derived_mutable_flag : T {
        using T::T;
        operator bool() noexcept { return true; }
    };

    // Each in every value category it converts in (directly: two user
    // conversions do not copy-initialize)
    template<class T, class X>
    constexpr bool taken_in_every_form = std::is_constructible_v<T, X&>
                                      && std::is_constructible_v<T, X>;

    template<class T>
    constexpr bool keeps_the_routes_of_its_own = std::is_constructible_v<T, const a_text&>
                                              && taken_in_every_form<T, a_text>
                                              && taken_in_every_form<T, a_mutable_text>
                                              && std::is_constructible_v<T, const own_text&>
                                              && taken_in_every_form<T, own_text>
                                              && std::is_constructible_v<T, const derived_flag<T>&>
                                              && taken_in_every_form<T, derived_flag<T>>
                                              && std::is_convertible_v<derived_flag<T>&, T>
                                              && taken_in_every_form<T, derived_mutable_flag<T>>
                                              && std::is_convertible_v<derived_mutable_flag<T>&, T>
                                              && std::is_constructible_v<T, T&>
                                              && std::is_constructible_v<T, const T&>
                                              && std::is_constructible_v<T, T>;
}
