//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>

#include <functional>
#include <type_traits>

namespace sgcl::inline v1 {
    // less<T>: the order the library puts on elements and keys (RULES §5
    // "char order", DESIGN 719, 725). A char is compared as an unsigned
    // char, as char_traits<char> compares text, so that the order of a
    // vector<char>, a sorted_set<char> or a text slice is the same on
    // every platform, whatever the sign of its char; every other type is
    // ordered as std::less<T> orders it, with std::less's transparency
    // where it has one (less<string> is transparent through the
    // specialization of std::less<string> in string.h, so a map keyed by
    // strings is looked up by a view without a copy). less<> (void) is
    // transparent: it compares two values of any types by <, two chars
    // without sign. The default Compare of every ordered container of the
    // library (sorted_set, sorted_map, flat_set, flat_map and their multi
    // forms, priority_queue, concurrent's sorted_set, sorted_map and
    // priority_queue) and the order the container provider's min, max,
    // is_sorted, binary_search, lower_bound, upper_bound, sort and
    // stable_sort use (mixin/container_ops.h); a program hands it to a std
    // algorithm for the same order: std::ranges::sort(bytes, sgcl::less<>{}).
    // A char inside a pair, a tuple or a struct orders as that type's own
    // comparison says (DESIGN 725 point 2); signed char and unsigned char
    // are what they are. A program that wants the platform's char order
    // names std::less<char>.
    template<class T = void>
    struct less : std::less<T> {};

    template<>
    struct less<char> {
        SGCL_INLINE_HOT constexpr bool operator()(char a, char b) const noexcept {
            return static_cast<unsigned char>(a) < static_cast<unsigned char>(b);
        }
    };

    template<>
    struct less<void> {
        using is_transparent = void;

        template<class A, class B>
        SGCL_INLINE_HOT constexpr bool operator()(const A& a, const B& b) const noexcept(noexcept(bool(a < b))) {
            if constexpr (std::is_same_v<A, char> && std::is_same_v<B, char>) {
                return static_cast<unsigned char>(a) < static_cast<unsigned char>(b);
            } else {
                return a < b;
            }
        }
    };
}
