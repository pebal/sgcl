//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The check every range of the library passes: its iterator
// models the concept of the category it declares (iterator_concept, else
// iterator_category; a pointer is contiguous), a type with size() is a
// sized_range, and the views of the standard library take it — filter,
// transform and take always, reverse when it is bidirectional.
// SGCL_CHECK_RANGE(concept, type) asserts that and the concept named.
// The C++23 views of sgcl::views take it too (DESIGN 528): enumerate,
// as_rvalue, as_const, stride, chunk and zip always; adjacent, slide,
// chunk_by and cartesian_product when it is forward; and ranges::to makes
// a vector of it (of its elements moved out when they only move).
#pragma once

#include <sgcl/core/ranges.h>
#include <sgcl/core/vector.h>

#include <iterator>
#include <ranges>
#include <type_traits>
#include <utility>

namespace ranges_check {
    template<class I>
    auto declared_tag() {
        if constexpr (std::is_pointer_v<I>) {
            return std::contiguous_iterator_tag{};
        } else if constexpr (requires { typename I::iterator_concept; }) {
            return typename I::iterator_concept{};
        } else if constexpr (requires { typename I::iterator_category; }) {
            return typename I::iterator_category{};
        }
    }

    template<class I>
    constexpr bool models_declared() {
        using Tag = decltype(declared_tag<I>());
        if constexpr (std::is_void_v<Tag>) {
            return false;
        } else if constexpr (std::derived_from<Tag, std::contiguous_iterator_tag>) {
            return std::contiguous_iterator<I>;
        } else if constexpr (std::derived_from<Tag, std::random_access_iterator_tag>) {
            return std::random_access_iterator<I>;
        } else if constexpr (std::derived_from<Tag, std::bidirectional_iterator_tag>) {
            return std::bidirectional_iterator<I>;
        } else if constexpr (std::derived_from<Tag, std::forward_iterator_tag>) {
            return std::forward_iterator<I>;
        } else {
            return std::input_iterator<I>;
        }
    }

    inline constexpr auto any_value = [](const auto&) { return true; };
    inline constexpr auto same_value = [](auto&& v) -> decltype(auto) { return std::forward<decltype(v)>(v); };

    template<class R, class A>
    constexpr bool view_ok(A adaptor) {
        return requires(R& r) {
            r | adaptor;
            requires std::ranges::input_range<std::remove_reference_t<decltype(r | adaptor)>>;
        };
    }

    inline constexpr auto any_pair = [](const auto&, const auto&) { return true; };

    template<class R>
    constexpr bool views23_ok() {
        return view_ok<R>(sgcl::views::enumerate)
            && view_ok<R>(sgcl::views::as_rvalue)
            && view_ok<R>(sgcl::views::as_const)
            && view_ok<R>(sgcl::views::stride(2))
            && view_ok<R>(sgcl::views::chunk(2))
            && requires(R& r) { requires std::ranges::input_range<decltype(sgcl::views::zip(r, r))>; }
            && (!std::ranges::forward_range<R&>
                || (view_ok<R>(sgcl::views::adjacent<2>)
                    && view_ok<R>(sgcl::views::slide(2))
                    && view_ok<R>(sgcl::views::chunk_by(any_pair))
                    && requires(R& r) { requires std::ranges::input_range<decltype(sgcl::views::cartesian_product(r, r))>; }));
    }

    template<class R>
    constexpr bool to_ok() {
        if constexpr (std::copy_constructible<std::ranges::range_value_t<R&>> && std::is_constructible_v<std::ranges::range_value_t<R&>, std::ranges::range_reference_t<R&>>) {
            return requires(R& r) { r | sgcl::ranges::to<sgcl::vector>(); };
        } else {
            return requires(R& r) { r | sgcl::views::as_rvalue | sgcl::ranges::to<sgcl::vector>(); };
        }
    }

    template<class R>
    constexpr bool ok() {
        return models_declared<std::ranges::iterator_t<R&>>()
            && std::ranges::input_range<R&>
            && (!requires(R& r) { r.size(); } || std::ranges::sized_range<R&>)
            && view_ok<R>(std::views::filter(any_value))
            && view_ok<R>(std::views::transform(same_value))
            && view_ok<R>(std::views::take(1))
            && (!std::ranges::bidirectional_range<R&> || view_ok<R>(std::views::reverse))
            && views23_ok<R>()
            && to_ok<R>();
    }
}

#define SGCL_CHECK_RANGE(Concept, ...) \
    static_assert(Concept<__VA_ARGS__&> && ranges_check::ok<__VA_ARGS__>(), #__VA_ARGS__)
