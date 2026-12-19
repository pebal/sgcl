//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tag of the containers' range constructors (C++23's from_range_t,
// [ranges.syn]) and what the containers need to take a range: the
// standard's own tag when the standard library has it, the library's
// otherwise (DESIGN 528)
#pragma once

#include <version>   // IWYU pragma: keep (needed by C++23)

#include <concepts>
#include <iterator>
#include <ranges>
#include <tuple>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1 {
#if defined(__cpp_lib_ranges_to_container) && !defined(SGCL_RANGES_OWN)
    using std::from_range_t;
    using std::from_range;
#else
    struct from_range_t { explicit from_range_t() = default; };
    inline constexpr from_range_t from_range{};
#endif

    // (The declarations are kept to a line each: every line here is parsed
    // by every program through sgcl/core.h, whose budget counts them,
    // DESIGN 572)
    namespace detail {
        // container-compatible-range: a range whose elements convert to T
        template<class R, class T> concept CompatibleRange = std::ranges::input_range<R> && std::convertible_to<std::ranges::range_reference_t<R>, T>;

        template<class T> inline constexpr bool IsStdPair = false;
        template<class A, class B> inline constexpr bool IsStdPair<std::pair<A, B>> = true;

        // A tuple-like of two elements other than a pair: a tuple, an
        // array of two, the proxy of views::zip and views::enumerate
        template<class V> concept OtherPairLike = !IsStdPair<std::remove_cvref_t<V>> && requires { requires std::tuple_size<std::remove_cvref_t<V>>::value == 2; };

        // A range a map or a set is built from: elements its value_type is
        // constructible from, or, for a map, tuple-likes of two (C++23's
        // pair is made from them; make_element below)
        template<class R, class V> concept ElementRange = std::ranges::input_range<R> && (std::is_constructible_v<V, std::ranges::range_reference_t<R>> || (IsStdPair<V> && OtherPairLike<std::ranges::range_reference_t<R>>));

        // A map's element made of what a range gives: a pair as it is, a
        // tuple-like of two by its two elements, as C++23's pair takes it
        // (P2165): a pair is not made from a tuple in C++20
        template<class P, class V>
        constexpr P make_element(V&& v) {
            using std::get;
            if constexpr (IsStdPair<P> && OtherPairLike<V>) { return P(get<0>(std::forward<V>(v)), get<1>(std::forward<V>(v))); } else { return P(std::forward<V>(v)); }
        }

        // The container of an adaptor (queue, stack, priority_queue) made of
        // a range, as C++23 makes it by ranges::to<C>; and the elements of a
        // range appended to it (push_range), by append_range when it has one
        template<class C, class R>
        constexpr C container_of(R&& r) {
            if constexpr (std::constructible_from<C, from_range_t, R>) { return C(from_range, std::forward<R>(r)); } else { C c; for (auto&& e : r) { c.push_back(std::forward<decltype(e)>(e)); } return c; }
        }

        template<class C, class R>
        constexpr void append_to(C& c, R&& r) {
            if constexpr (requires { c.append_range(std::forward<R>(r)); }) { c.append_range(std::forward<R>(r)); } else { for (auto&& e : r) { c.push_back(std::forward<decltype(e)>(e)); } }
        }

        // The key and the mapped type of a range of pairs or tuples, for the
        // maps' deduction guides (C++23's iter-key-type, range-key-type, ...)
        template<class It> using IterKey = std::remove_const_t<std::tuple_element_t<0, std::iter_value_t<It>>>;
        template<class It> using IterMapped = std::tuple_element_t<1, std::iter_value_t<It>>;
        template<class R> using RangeKey = std::remove_const_t<std::tuple_element_t<0, std::ranges::range_value_t<R>>>;
        template<class R> using RangeMapped = std::tuple_element_t<1, std::ranges::range_value_t<R>>;
    }
}
