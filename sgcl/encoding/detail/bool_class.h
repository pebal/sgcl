//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <concepts>
#include <type_traits>

namespace sgcl::inline v1::encoding::detail {
    // What an implicit conversion of an argument picks among the arithmetic
    // and the pointer types, as overload resolution picks it: an overload of
    // every arithmetic type, of every object pointer (const volatile void*,
    // so that a pointer is not taken for its conversion to bool) and of
    // nullptr. Declared alone, never defined: asked in a requires-expression
    // only (DESIGN 1456)
    namespace pick {
        template<class T>
        struct Picked {
            using type = T;
        };

        Picked<bool> to(bool);
        Picked<char> to(char);
        Picked<signed char> to(signed char);
        Picked<unsigned char> to(unsigned char);
        Picked<wchar_t> to(wchar_t);
        Picked<char8_t> to(char8_t);
        Picked<char16_t> to(char16_t);
        Picked<char32_t> to(char32_t);
        Picked<short> to(short);
        Picked<unsigned short> to(unsigned short);
        Picked<int> to(int);
        Picked<unsigned> to(unsigned);
        Picked<long> to(long);
        Picked<unsigned long> to(unsigned long);
        Picked<long long> to(long long);
        Picked<unsigned long long> to(unsigned long long);
#ifdef __SIZEOF_INT128__
        Picked<__int128> to(__int128);
        Picked<unsigned __int128> to(unsigned __int128);
#endif
        Picked<float> to(float);
        Picked<double> to(double);
        Picked<long double> to(long double);
        Picked<const volatile void*> to(const volatile void*);
        Picked<decltype(nullptr)> to(decltype(nullptr));

        template<class P>
        concept Bool = std::same_as<typename P::type, bool>;

        // office::cell_value's choice between its constructors of bool and
        // of double, and the double alone
        Picked<bool> to_bool_or_double(bool);
        Picked<double> to_bool_or_double(double);
        void to_double(double);

        template<class P>
        concept Double = std::same_as<typename P::type, double>;
    }

    // An argument of a class whose implicit conversion picks bool among the
    // arithmetic and the pointer types (std::vector<bool>::reference,
    // std::atomic<bool>, an operator bool however qualified, inherited or a
    // template, an operator bool& or const bool): the documents' and
    // office's cells' constructors of a bool alone take no such class, and
    // their constructors of the others would take its bool for a number, so
    // each refuses it by a deleted forwarding overload and the program
    // writes bool(x) (DESIGN 1456). B is that overload's deduced type: the
    // conversion is asked of the argument as given (an lvalue, a const one,
    // an rvalue). A class whose conversion picks another type (an integer, a
    // floating type, a pointer), or picks none (an explicit operator bool, a
    // conversion to a text, two conversions alike, a conversion template to
    // every type) is no such class: the constructors take it as they would
    // without the overload
    template<class B>
    concept BoolClass = std::is_class_v<std::remove_cvref_t<B>> && requires(B&& b) {
        { pick::to(static_cast<B&&>(b)) } -> pick::Bool;
    };

    // office::cell_value's, beside BoolClass: a class that converts to double
    // where a choice between bool and double does not pick double (a
    // conversion to an integer type, an enumeration or long double, which
    // reaches both alike; two conversions of its own, to an int and to a
    // double). cell_value has a constructor of double and none of an integer
    // that takes a class, so without a constructor of bool for classes the
    // double would take such a class for a number; it is refused as the
    // bool class is (DESIGN 1456), and the program writes int64_t(x) or
    // double(x). Not refused: a class converting to a float or a double,
    // which makes a number, and a class with a conversion of its own to T
    // (a conversion template to every type, expected<int, E>), which
    // overload resolution gives T through that conversion
    template<class B, class T>
    concept DoubleTieClass = std::is_class_v<std::remove_cvref_t<B>>
                          && requires(B&& b) { pick::to_double(static_cast<B&&>(b)); }
                          && !requires(B&& b) { { pick::to_bool_or_double(static_cast<B&&>(b)) } -> pick::Double; }
                          && !requires(B&& b) { static_cast<B&&>(b).operator T(); };
}
