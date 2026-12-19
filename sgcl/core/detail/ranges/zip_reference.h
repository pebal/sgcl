//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The reference of the library's own zip, adjacent, cartesian_product and
// enumerate, and what their iter_move gives (DESIGN 528, open question 11):
// a tuple of the elements' references that
// assigns through itself when it is const and has a common reference with
// the tuple of the values, what C++23 gave std::tuple (P2321) and C++20's
// tuple lacks, so that a zip of writable ranges is writable
// (ranges::sort(views::zip(a, b)) sorts both). Derived from std::tuple:
// std::get, structured bindings and the conversions to a tuple work as on
// a tuple
#pragma once

#include <concepts>
#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::detail {
    template<class... Ts>
    class ZipReference : public std::tuple<Ts...> {
        using Base = std::tuple<Ts...>;

    public:
        using Base::Base;

        constexpr ZipReference(const ZipReference&) = default;
        constexpr ZipReference(ZipReference&&) = default;

        // From a tuple of values held as an lvalue, its elements referred
        // to (the common reference of the zip's reference and its value
        // type): C++20's tuple takes no tuple<U...>& in its constructors
        template<class... Us>
        requires (sizeof...(Us) == sizeof...(Ts)) && (sizeof...(Ts) > 0) && (std::is_constructible_v<Ts, Us&> && ...)
        constexpr ZipReference(std::tuple<Us...>& t) noexcept((std::is_nothrow_constructible_v<Ts, Us&> && ...))
        : ZipReference(t, std::index_sequence_for<Ts...>()) {
        }

        // A pair of the two elements (C++23's pair is made from a tuple of
        // two, P2165): views::zip(keys, values) | ranges::to<map>()
        template<class A, class B>
        requires (sizeof...(Ts) == 2) && std::constructible_from<A, std::tuple_element_t<0, Base>>
              && std::constructible_from<B, std::tuple_element_t<1, Base>>
        constexpr operator std::pair<A, B>() const {
            return std::pair<A, B>(std::get<0>(static_cast<const Base&>(*this)), std::get<1>(static_cast<const Base&>(*this)));
        }

        // The assignments of the object itself, as C++23's tuple has them:
        // a reference element assigns its referent, a value element itself
        // (the reference of enumerate, of a zip of prvalue ranges)
        constexpr ZipReference& operator=(const ZipReference& other) noexcept((std::is_nothrow_copy_assignable_v<Ts> && ...))
        requires (std::is_copy_assignable_v<Ts> && ...) {
            Base::operator=(static_cast<const Base&>(other));
            return *this;
        }

        constexpr ZipReference& operator=(ZipReference&& other) noexcept((std::is_nothrow_move_assignable_v<Ts> && ...))
        requires (std::is_move_assignable_v<Ts> && ...) {
            Base::operator=(static_cast<Base&&>(other));
            return *this;
        }

        template<class... Us>
        requires (sizeof...(Us) == sizeof...(Ts)) && (std::is_assignable_v<Ts&, const Us&> && ...)
        constexpr ZipReference& operator=(const std::tuple<Us...>& other) noexcept((std::is_nothrow_assignable_v<Ts&, const Us&> && ...)) {
            Base::operator=(other);
            return *this;
        }

        template<class... Us>
        requires (sizeof...(Us) == sizeof...(Ts)) && (std::is_assignable_v<Ts&, Us> && ...)
        constexpr ZipReference& operator=(std::tuple<Us...>&& other) noexcept((std::is_nothrow_assignable_v<Ts&, Us> && ...)) {
            Base::operator=(std::move(other));
            return *this;
        }

        // The assignments, through the references and the object const,
        // element by element
        constexpr const ZipReference& operator=(const ZipReference& other) const noexcept((std::is_nothrow_assignable_v<const Ts&, const Ts&> && ...))
        requires (std::is_assignable_v<const Ts&, const Ts&> && ...) {
            _assign(other, std::index_sequence_for<Ts...>());
            return *this;
        }

        template<class... Us>
        requires (sizeof...(Us) == sizeof...(Ts)) && (std::is_assignable_v<const Ts&, const Us&> && ...)
        constexpr const ZipReference& operator=(const std::tuple<Us...>& other) const noexcept((std::is_nothrow_assignable_v<const Ts&, const Us&> && ...)) {
            _assign(other, std::index_sequence_for<Ts...>());
            return *this;
        }

        template<class... Us>
        requires (sizeof...(Us) == sizeof...(Ts)) && (std::is_assignable_v<const Ts&, Us> && ...)
        constexpr const ZipReference& operator=(std::tuple<Us...>&& other) const noexcept((std::is_nothrow_assignable_v<const Ts&, Us> && ...)) {
            _assign_moved(other, std::index_sequence_for<Ts...>());
            return *this;
        }

    private:
        template<class T, size_t... I>
        constexpr ZipReference(T& t, std::index_sequence<I...>)
        : Base(std::get<I>(t)...) {
        }

        template<class T, size_t... I>
        constexpr void _assign(const T& other, std::index_sequence<I...>) const {
            ((std::get<I>(static_cast<const Base&>(*this)) = std::get<I>(other)), ...);
        }

        template<class T, size_t... I>
        constexpr void _assign_moved(T& other, std::index_sequence<I...>) const {
            ((std::get<I>(static_cast<const Base&>(*this)) = std::get<I>(std::move(other))), ...);
        }
    };

    template<class T>
    inline constexpr bool IsStdTuple = false;

    template<class... Ts>
    inline constexpr bool IsStdTuple<std::tuple<Ts...>> = true;
}

template<class... Ts>
struct std::tuple_size<sgcl::detail::ZipReference<Ts...>> : std::integral_constant<std::size_t, sizeof...(Ts)> {
};

template<std::size_t I, class... Ts>
struct std::tuple_element<I, sgcl::detail::ZipReference<Ts...>> : std::tuple_element<I, std::tuple<Ts...>> {
};

// The common reference of two proxies, and of a proxy and a tuple, is the
// proxy of the elements' common references (C++23's rule for tuples)
template<class... Ts, class... Us, template<class> class TQ, template<class> class UQ>
requires requires { typename sgcl::detail::ZipReference<std::common_reference_t<TQ<Ts>, UQ<Us>>...>; }
struct std::basic_common_reference<sgcl::detail::ZipReference<Ts...>, sgcl::detail::ZipReference<Us...>, TQ, UQ> {
    using type = sgcl::detail::ZipReference<std::common_reference_t<TQ<Ts>, UQ<Us>>...>;
};

template<class... Ts, class... Us, template<class> class TQ, template<class> class UQ>
requires requires { typename sgcl::detail::ZipReference<std::common_reference_t<TQ<Ts>, UQ<Us>>...>; }
struct std::basic_common_reference<sgcl::detail::ZipReference<Ts...>, std::tuple<Us...>, TQ, UQ> {
    using type = sgcl::detail::ZipReference<std::common_reference_t<TQ<Ts>, UQ<Us>>...>;
};

template<class... Ts, class... Us, template<class> class TQ, template<class> class UQ>
requires requires { typename sgcl::detail::ZipReference<std::common_reference_t<TQ<Ts>, UQ<Us>>...>; }
struct std::basic_common_reference<std::tuple<Ts...>, sgcl::detail::ZipReference<Us...>, TQ, UQ> {
    using type = sgcl::detail::ZipReference<std::common_reference_t<TQ<Ts>, UQ<Us>>...>;
};

// and the common type of a proxy and a tuple of values, the tuple of the
// elements' common types (std::tuple's own rule, C++23)
template<class... Ts, class... Us>
requires requires { typename std::tuple<std::common_type_t<Ts, Us>...>; }
struct std::common_type<sgcl::detail::ZipReference<Ts...>, std::tuple<Us...>> {
    using type = std::tuple<std::common_type_t<Ts, Us>...>;
};

template<class... Ts, class... Us>
requires requires { typename std::tuple<std::common_type_t<Ts, Us>...>; }
struct std::common_type<std::tuple<Ts...>, sgcl::detail::ZipReference<Us...>> {
    using type = std::tuple<std::common_type_t<Ts, Us>...>;
};
