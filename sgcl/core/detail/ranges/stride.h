//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// views::stride, the library's own (C++23 [range.stride], P1899R3): every
// n-th element, from the first
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/ranges/base.h>

#include <cassert>
#include <compare>
#include <concepts>
#include <iterator>
#include <ranges>
#include <type_traits>

#if !SGCL_RANGES_STD_STRIDE
namespace sgcl::inline v1::detail {
    template<std::ranges::input_range V>
    requires std::ranges::view<V>
    class StrideView;

    template<class Base, bool Forward = std::ranges::forward_range<Base>>
    struct StrideCategory {
    };

    template<class Base>
    struct StrideCategory<Base, true> {
        using C = typename std::iterator_traits<std::ranges::iterator_t<Base>>::iterator_category;
        using iterator_category = std::conditional_t<std::derived_from<C, std::random_access_iterator_tag>, std::random_access_iterator_tag, C>;
    };

    template<class V, bool Const>
    class StrideIterator : public StrideCategory<MaybeConst<Const, V>> {
        template<class, bool>
        friend class StrideIterator;

        template<std::ranges::input_range W>
        requires std::ranges::view<W>
        friend class StrideView;

        using Base = MaybeConst<Const, V>;
        using It = std::ranges::iterator_t<Base>;
        using End = std::ranges::sentinel_t<Base>;
        using Difference = std::ranges::range_difference_t<Base>;

        static auto _concept() noexcept {
            if constexpr (std::ranges::random_access_range<Base>) {
                return std::random_access_iterator_tag();
            } else if constexpr (std::ranges::bidirectional_range<Base>) {
                return std::bidirectional_iterator_tag();
            } else if constexpr (std::ranges::forward_range<Base>) {
                return std::forward_iterator_tag();
            } else {
                return std::input_iterator_tag();
            }
        }

        constexpr StrideIterator(It current, End end, Difference stride, Difference missing = 0)
        : _current(std::move(current))
        , _end(std::move(end))
        , _stride(stride)
        , _missing(missing) {
        }

    public:
        using difference_type = Difference;
        using value_type = std::ranges::range_value_t<Base>;
        using iterator_concept = decltype(_concept());

        StrideIterator() requires std::default_initializable<It> = default;

        constexpr StrideIterator(StrideIterator<V, !Const> i)
        requires Const && std::convertible_to<std::ranges::iterator_t<V>, It> && std::convertible_to<std::ranges::sentinel_t<V>, End>
        : _current(std::move(i._current))
        , _end(std::move(i._end))
        , _stride(i._stride)
        , _missing(i._missing) {
        }

        SGCL_INLINE_HOT constexpr const It& base() const& noexcept {
            return _current;
        }

        SGCL_INLINE_HOT constexpr It base() && {
            return std::move(_current);
        }

        SGCL_INLINE_HOT constexpr decltype(auto) operator*() const {
            return *_current;
        }

        // stride elements on, stopped at the end: what is missing to a full
        // stride kept for the way back
        SGCL_INLINE_HOT constexpr StrideIterator& operator++() {
            _missing = std::ranges::advance(_current, _stride, _end);
            return *this;
        }

        SGCL_INLINE_HOT constexpr void operator++(int) {
            ++*this;
        }

        SGCL_INLINE_HOT constexpr StrideIterator operator++(int) requires std::ranges::forward_range<Base> {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr StrideIterator& operator--() requires std::ranges::bidirectional_range<Base> {
            std::ranges::advance(_current, _missing - _stride);
            _missing = 0;
            return *this;
        }

        SGCL_INLINE_HOT constexpr StrideIterator operator--(int) requires std::ranges::bidirectional_range<Base> {
            auto tmp = *this;
            --*this;
            return tmp;
        }

        constexpr StrideIterator& operator+=(difference_type n) requires std::ranges::random_access_range<Base> {
            if (n > 0) {
                std::ranges::advance(_current, _stride * (n - 1));
                _missing = std::ranges::advance(_current, _stride, _end);
            } else if (n < 0) {
                std::ranges::advance(_current, _stride * n + _missing);
                _missing = 0;
            }
            return *this;
        }

        SGCL_INLINE_HOT constexpr StrideIterator& operator-=(difference_type n) requires std::ranges::random_access_range<Base> {
            return *this += -n;
        }

        SGCL_INLINE_HOT constexpr decltype(auto) operator[](difference_type n) const requires std::ranges::random_access_range<Base> {
            return *(*this + n);
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const StrideIterator& x, std::default_sentinel_t) {
            return x._current == x._end;
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const StrideIterator& x, const StrideIterator& y) requires std::equality_comparable<It> {
            return x._current == y._current;
        }

        SGCL_INLINE_HOT friend constexpr bool operator<(const StrideIterator& x, const StrideIterator& y) requires std::ranges::random_access_range<Base> {
            return x._current < y._current;
        }

        SGCL_INLINE_HOT friend constexpr bool operator>(const StrideIterator& x, const StrideIterator& y) requires std::ranges::random_access_range<Base> {
            return y < x;
        }

        SGCL_INLINE_HOT friend constexpr bool operator<=(const StrideIterator& x, const StrideIterator& y) requires std::ranges::random_access_range<Base> {
            return !(y < x);
        }

        SGCL_INLINE_HOT friend constexpr bool operator>=(const StrideIterator& x, const StrideIterator& y) requires std::ranges::random_access_range<Base> {
            return !(x < y);
        }

        SGCL_INLINE_HOT friend constexpr auto operator<=>(const StrideIterator& x, const StrideIterator& y)
        requires std::ranges::random_access_range<Base> && std::three_way_comparable<It> {
            return x._current <=> y._current;
        }

        SGCL_INLINE_HOT friend constexpr StrideIterator operator+(const StrideIterator& i, difference_type n) requires std::ranges::random_access_range<Base> {
            auto r = i;
            r += n;
            return r;
        }

        SGCL_INLINE_HOT friend constexpr StrideIterator operator+(difference_type n, const StrideIterator& i) requires std::ranges::random_access_range<Base> {
            return i + n;
        }

        SGCL_INLINE_HOT friend constexpr StrideIterator operator-(const StrideIterator& i, difference_type n) requires std::ranges::random_access_range<Base> {
            auto r = i;
            r -= n;
            return r;
        }

        friend constexpr difference_type operator-(const StrideIterator& x, const StrideIterator& y) requires std::sized_sentinel_for<It, It> {
            auto n = x._current - y._current;
            if constexpr (std::ranges::forward_range<Base>) {
                return (n + x._missing - y._missing) / x._stride;
            } else if (n < 0) {
                return -div_ceil(-n, x._stride);
            } else {
                return div_ceil(n, x._stride);
            }
        }

        SGCL_INLINE_HOT friend constexpr difference_type operator-(std::default_sentinel_t, const StrideIterator& x) requires std::sized_sentinel_for<End, It> {
            return div_ceil(x._end - x._current, x._stride);
        }

        SGCL_INLINE_HOT friend constexpr difference_type operator-(const StrideIterator& x, std::default_sentinel_t y) requires std::sized_sentinel_for<End, It> {
            return -(y - x);
        }

        SGCL_INLINE_HOT friend constexpr std::ranges::range_rvalue_reference_t<Base> iter_move(const StrideIterator& i)
        noexcept(noexcept(std::ranges::iter_move(std::declval<const It&>()))) {
            return std::ranges::iter_move(i._current);
        }

        SGCL_INLINE_HOT friend constexpr void iter_swap(const StrideIterator& x, const StrideIterator& y)
        noexcept(noexcept(std::ranges::iter_swap(std::declval<const It&>(), std::declval<const It&>())))
        requires std::indirectly_swappable<It> {
            std::ranges::iter_swap(x._current, y._current);
        }

    private:
        It _current = It();
        End _end = End();
        Difference _stride = 0;
        Difference _missing = 0;
    };

    template<std::ranges::input_range V>
    requires std::ranges::view<V>
    class StrideView : public std::ranges::view_interface<StrideView<V>> {
        using Difference = std::ranges::range_difference_t<V>;

    public:
        // stride > 0: checked in Debug (DESIGN 528, open question 10)
        constexpr explicit StrideView(V base, Difference stride)
        : _base(std::move(base))
        , _stride(stride) {
            assert(stride > 0 && "sgcl::views::stride: the stride must be positive");
        }

        constexpr V base() const& requires std::copy_constructible<V> {
            return _base;
        }

        constexpr V base() && {
            return std::move(_base);
        }

        constexpr Difference stride() const noexcept {
            return _stride;
        }

        constexpr auto begin() requires (!SimpleView<V>) {
            return StrideIterator<V, false>(std::ranges::begin(_base), std::ranges::end(_base), _stride);
        }

        constexpr auto begin() const requires std::ranges::range<const V> {
            return StrideIterator<V, true>(std::ranges::begin(_base), std::ranges::end(_base), _stride);
        }

        constexpr auto end() requires (!SimpleView<V>) {
            return _end<false>(_base, _stride);
        }

        constexpr auto end() const requires std::ranges::range<const V> {
            return _end<true>(_base, _stride);
        }

        constexpr auto size() requires std::ranges::sized_range<V> {
            return to_unsigned_like(div_ceil(std::ranges::distance(_base), _stride));
        }

        constexpr auto size() const requires std::ranges::sized_range<const V> {
            return to_unsigned_like(div_ceil(std::ranges::distance(_base), _stride));
        }

    private:
        template<bool Const, class B>
        static constexpr auto _end(B& base, Difference stride) {
            using Base = MaybeConst<Const, V>;
            if constexpr (std::ranges::common_range<Base> && std::ranges::sized_range<Base> && std::ranges::forward_range<Base>) {
                auto missing = (stride - std::ranges::distance(base) % stride) % stride;
                return StrideIterator<V, Const>(std::ranges::end(base), std::ranges::end(base), stride, missing);
            } else if constexpr (std::ranges::common_range<Base> && !std::ranges::bidirectional_range<Base>) {
                return StrideIterator<V, Const>(std::ranges::end(base), std::ranges::end(base), stride);
            } else {
                return std::default_sentinel;
            }
        }

        V _base;
        Difference _stride;
    };

    template<class R>
    StrideView(R&&, std::ranges::range_difference_t<R>) -> StrideView<std::views::all_t<R>>;

    struct StrideFn {
        template<std::ranges::viewable_range R, class N>
        requires std::convertible_to<N, std::ranges::range_difference_t<R>>
              && requires(R&& r, N n) { StrideView(std::forward<R>(r), std::ranges::range_difference_t<R>(n)); }
        constexpr auto operator()(R&& r, N n) const {
            return StrideView(std::forward<R>(r), std::ranges::range_difference_t<R>(n));
        }

        template<std::integral N>
        constexpr auto operator()(N n) const {
            return bind_closure<StrideFn>(n);
        }
    };
}

template<class V>
inline constexpr bool std::ranges::enable_borrowed_range<sgcl::detail::StrideView<V>> = std::ranges::enable_borrowed_range<V>;
#endif
