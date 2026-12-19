//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ranges::to, the library's own (C++23 [range.utility.conv], P1206R7, as
// LWG 4016 amends it): a container made of a range. It accepts exactly what
// the standard's accepts (DESIGN 528): a program that builds under C++20
// builds when C++23's to takes its place
#pragma once

#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/ranges/base.h>

#include <concepts>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <tuple>
#include <type_traits>
#include <utility>

#if !SGCL_RANGES_STD_TO
namespace sgcl::inline v1::detail {
    // reservable-container
    template<class C>
    concept ReservableContainer = std::ranges::sized_range<C> && requires(C& c, std::ranges::range_size_t<C> n) {
        c.reserve(n);
        { c.capacity() } -> std::same_as<decltype(n)>;
        { c.max_size() } -> std::same_as<decltype(n)>;
    };

    // container-appendable (LWG 4016)
    template<class C, class Ref>
    concept ContainerAppendable = requires(C& c, Ref&& ref) {
        requires (requires { c.emplace_back(std::forward<Ref>(ref)); }
               || requires { c.push_back(std::forward<Ref>(ref)); }
               || requires { c.emplace(c.end(), std::forward<Ref>(ref)); }
               || requires { c.insert(c.end(), std::forward<Ref>(ref)); });
    };

    // container-append: the first of the four that is valid
    template<class C, class Ref>
    SGCL_INLINE_HOT constexpr void container_append(C& c, Ref&& ref) {
        if constexpr (requires { c.emplace_back(std::declval<Ref>()); }) {
            c.emplace_back(std::forward<Ref>(ref));
        } else if constexpr (requires { c.push_back(std::declval<Ref>()); }) {
            c.push_back(std::forward<Ref>(ref));
        } else if constexpr (requires { c.emplace(c.end(), std::declval<Ref>()); }) {
            c.emplace(c.end(), std::forward<Ref>(ref));
        } else {
            c.insert(c.end(), std::forward<Ref>(ref));
        }
    }

    template<class R>
    concept ToCommonCpp17Input = std::ranges::common_range<R>
        && requires { typename std::iterator_traits<std::ranges::iterator_t<R>>::iterator_category; }
        && std::derived_from<typename std::iterator_traits<std::ranges::iterator_t<R>>::iterator_category, std::input_iterator_tag>;

    template<class C>
    inline constexpr bool AlwaysFalse = false;

    // A reference that converts to the container's element: as it is, or a
    // tuple of two (views::enumerate) to a pair, as C++23's pair converts
    // from one (P2165)
    template<class Ref, class T>
    concept ToElementConvertible = std::convertible_to<Ref, T> || (IsStdPair<T> && OtherPairLike<Ref>);

    // The first case of [range.utility.conv.to]: C is not a range, or its
    // elements are made of R's as they are (no nested to)
    template<class C, class R>
    concept ToFlat = !std::ranges::input_range<C> || ToElementConvertible<std::ranges::range_reference_t<R>, std::ranges::range_value_t<C>>;

    // to<C>(r, args...), C a class: the four ways of [range.utility.conv.to]
    template<class C, std::ranges::input_range R, class... Args>
    requires (!std::ranges::view<C>)
    constexpr C to(R&& r, Args&&... args) {
        static_assert(std::is_class_v<C> && !std::is_const_v<C> && !std::is_volatile_v<C>, "sgcl::ranges::to: C must be a class type");
        if constexpr (ToFlat<C, R>) {
            if constexpr (std::constructible_from<C, R, Args...>) {
                return C(std::forward<R>(r), std::forward<Args>(args)...);
            } else if constexpr (std::constructible_from<C, from_range_t, R, Args...>) {
                return C(from_range, std::forward<R>(r), std::forward<Args>(args)...);
            } else if constexpr (ToCommonCpp17Input<R> && std::constructible_from<C, std::ranges::iterator_t<R>, std::ranges::sentinel_t<R>, Args...>) {
                return C(std::ranges::begin(r), std::ranges::end(r), std::forward<Args>(args)...);
            } else if constexpr (std::constructible_from<C, Args...> && ContainerAppendable<C, std::ranges::range_reference_t<R>>) {
                C c(std::forward<Args>(args)...);
                if constexpr (std::ranges::sized_range<R> && ReservableContainer<C>) {
                    c.reserve(static_cast<std::ranges::range_size_t<C>>(std::ranges::size(r)));
                }
                for (auto&& e : r) {
                    container_append(c, std::forward<decltype(e)>(e));
                }
                return c;
            } else {
                static_assert(AlwaysFalse<C>, "sgcl::ranges::to: C cannot be made of this range");
            }
        } else if constexpr (std::ranges::input_range<std::ranges::range_reference_t<R>>) {
            // nested: each element made a range_value_t<C> first
            auto inner = [](auto&& elem) {
                return detail::to<std::ranges::range_value_t<C>>(std::forward<decltype(elem)>(elem));
            };
            return detail::to<C>(std::ranges::ref_view(r) | std::views::transform(inner), std::forward<Args>(args)...);
        } else {
            static_assert(AlwaysFalse<C>, "sgcl::ranges::to: C cannot be made of this range");
        }
    }

    // input-iterator of the deduction: a C++17 input iterator of R's
    // elements, declared only
    template<class R>
    struct ToInputIterator {
        using iterator_category = std::input_iterator_tag;
        using value_type = std::ranges::range_value_t<R>;
        using difference_type = std::ptrdiff_t;
        using pointer = std::add_pointer_t<std::ranges::range_reference_t<R>>;
        using reference = std::ranges::range_reference_t<R>;
        reference operator*() const;
        pointer operator->() const;
        ToInputIterator& operator++();
        ToInputIterator operator++(int);
        bool operator==(const ToInputIterator&) const;
    };

    // DEDUCE_EXPR: the container type the template C makes of R
    template<template<class...> class C, class R, class... Args>
    auto to_deduce() {
        if constexpr (requires { C(std::declval<R>(), std::declval<Args>()...); }) {
            return std::type_identity<decltype(C(std::declval<R>(), std::declval<Args>()...))>();
        } else if constexpr (requires { C(from_range, std::declval<R>(), std::declval<Args>()...); }) {
            return std::type_identity<decltype(C(from_range, std::declval<R>(), std::declval<Args>()...))>();
        } else if constexpr (requires { C(std::declval<ToInputIterator<R>>(), std::declval<ToInputIterator<R>>(), std::declval<Args>()...); }) {
            return std::type_identity<decltype(C(std::declval<ToInputIterator<R>>(), std::declval<ToInputIterator<R>>(), std::declval<Args>()...))>();
        } else {
            static_assert(AlwaysFalse<R>, "sgcl::ranges::to: no container of this template is deduced from the range");
        }
    }

    template<template<class...> class C, std::ranges::input_range R, class... Args>
    constexpr auto to(R&& r, Args&&... args) {
        using Deduced = typename decltype(to_deduce<C, R, Args...>())::type;
        return detail::to<Deduced>(std::forward<R>(r), std::forward<Args>(args)...);
    }

    // The closures of to<C>(args...) and to<template>(args...): the
    // arguments copied, applied as to<C>(r, args...)
    template<class C, class... Args>
    struct ToClosure : RangeClosure<ToClosure<C, Args...>> {
        template<class... A>
        constexpr explicit ToClosure(std::in_place_t, A&&... a)
        : _args(std::forward<A>(a)...) {
        }

        template<std::ranges::input_range R>
        constexpr auto operator()(R&& r) const& {
            return std::apply([&](const Args&... a) { return detail::to<C>(std::forward<R>(r), a...); }, _args);
        }

        template<std::ranges::input_range R>
        constexpr auto operator()(R&& r) && {
            return std::apply([&](Args&... a) { return detail::to<C>(std::forward<R>(r), std::move(a)...); }, _args);
        }

        std::tuple<Args...> _args;
    };

    template<template<class...> class C, class... Args>
    struct ToTemplateClosure : RangeClosure<ToTemplateClosure<C, Args...>> {
        template<class... A>
        constexpr explicit ToTemplateClosure(std::in_place_t, A&&... a)
        : _args(std::forward<A>(a)...) {
        }

        template<std::ranges::input_range R>
        constexpr auto operator()(R&& r) const& {
            return std::apply([&](const Args&... a) { return detail::to<C>(std::forward<R>(r), a...); }, _args);
        }

        template<std::ranges::input_range R>
        constexpr auto operator()(R&& r) && {
            return std::apply([&](Args&... a) { return detail::to<C>(std::forward<R>(r), std::move(a)...); }, _args);
        }

        std::tuple<Args...> _args;
    };

    template<class C, class... Args>
    requires (!std::ranges::view<C>)
    constexpr auto to(Args&&... args) {
        static_assert(std::is_class_v<C> && !std::is_const_v<C> && !std::is_volatile_v<C>, "sgcl::ranges::to: C must be a class type");
        return ToClosure<C, std::decay_t<Args>...>(std::in_place, std::forward<Args>(args)...);
    }

    template<template<class...> class C, class... Args>
    constexpr auto to(Args&&... args) {
        return ToTemplateClosure<C, std::decay_t<Args>...>(std::in_place, std::forward<Args>(args)...);
    }
}
#endif
