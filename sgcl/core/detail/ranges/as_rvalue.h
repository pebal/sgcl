//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// views::as_rvalue, the library's own (C++23 [range.as.rvalue], P2446R2):
// the elements as rvalues, through std::move_iterator, so that what reads
// them moves them out
#pragma once

#include <sgcl/core/detail/ranges/base.h>

#include <concepts>
#include <iterator>
#include <ranges>

#if !SGCL_RANGES_STD_AS_RVALUE
namespace sgcl::inline v1::detail {
    template<std::ranges::view V>
    requires std::ranges::input_range<V>
    class AsRvalueView : public std::ranges::view_interface<AsRvalueView<V>> {
    public:
        AsRvalueView() requires std::default_initializable<V> = default;

        constexpr explicit AsRvalueView(V base)
        : _base(std::move(base)) {
        }

        constexpr V base() const& requires std::copy_constructible<V> {
            return _base;
        }

        constexpr V base() && {
            return std::move(_base);
        }

        constexpr auto begin() requires (!SimpleView<V>) {
            return std::move_iterator(std::ranges::begin(_base));
        }

        constexpr auto begin() const requires std::ranges::range<const V> {
            return std::move_iterator(std::ranges::begin(_base));
        }

        constexpr auto end() requires (!SimpleView<V>) {
            if constexpr (std::ranges::common_range<V>) {
                return std::move_iterator(std::ranges::end(_base));
            } else {
                return std::move_sentinel(std::ranges::end(_base));
            }
        }

        constexpr auto end() const requires std::ranges::range<const V> {
            if constexpr (std::ranges::common_range<const V>) {
                return std::move_iterator(std::ranges::end(_base));
            } else {
                return std::move_sentinel(std::ranges::end(_base));
            }
        }

        constexpr auto size() requires std::ranges::sized_range<V> {
            return std::ranges::size(_base);
        }

        constexpr auto size() const requires std::ranges::sized_range<const V> {
            return std::ranges::size(_base);
        }

    private:
        V _base = V();
    };

    template<class R>
    AsRvalueView(R&&) -> AsRvalueView<std::views::all_t<R>>;

    // a range of rvalues already: views::all
    struct AsRvalueFn : RangeClosure<AsRvalueFn> {
        template<std::ranges::viewable_range R>
        constexpr auto operator()(R&& r) const {
            if constexpr (std::same_as<std::ranges::range_rvalue_reference_t<R>, std::ranges::range_reference_t<R>>) {
                return std::views::all(std::forward<R>(r));
            } else {
                return AsRvalueView(std::forward<R>(r));
            }
        }
    };
}

template<class V>
inline constexpr bool std::ranges::enable_borrowed_range<sgcl::detail::AsRvalueView<V>> = std::ranges::enable_borrowed_range<V>;
#endif
