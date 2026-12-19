//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// views::as_const, the library's own (C++23 [range.as.const],
// [const.iterators], P2278R4): the elements of a range read only, through
// an iterator whose reference is the const one (basic_const_iterator)
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/ranges/base.h>

#include <compare>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <span>
#include <type_traits>

#if !SGCL_RANGES_STD_AS_CONST
namespace sgcl::inline v1::detail {
    template<std::indirectly_readable It>
    using IterConstReference = std::common_reference_t<const std::iter_value_t<It>&&, std::iter_reference_t<It>>;

    template<class It>
    concept ConstantIterator = std::input_iterator<It> && std::same_as<IterConstReference<It>, std::iter_reference_t<It>>;

    template<class T>
    concept ConstantRange = std::ranges::input_range<T> && ConstantIterator<std::ranges::iterator_t<T>>;

    template<std::input_iterator It>
    class BasicConstIterator;

    template<class T>
    inline constexpr bool IsBasicConstIterator = false;

    template<class It>
    inline constexpr bool IsBasicConstIterator<BasicConstIterator<It>> = true;

    template<class It>
    concept NotAConstIterator = !IsBasicConstIterator<It>;

    template<std::indirectly_readable It>
    using IterConstRvalueReference = std::common_reference_t<const std::iter_value_t<It>&&, std::iter_rvalue_reference_t<It>>;

    template<class It, bool Forward = std::forward_iterator<It>>
    struct BasicConstCategory {
    };

    template<class It>
    struct BasicConstCategory<It, true> {
        using iterator_category = typename std::iterator_traits<It>::iterator_category;
    };

    // basic_const_iterator<It>: It's walk and order, the reference made const
    template<std::input_iterator It>
    class BasicConstIterator : public BasicConstCategory<It> {
        template<std::input_iterator>
        friend class BasicConstIterator;

        using Reference = IterConstReference<It>;
        using RvalueReference = IterConstRvalueReference<It>;

        static auto _concept() noexcept {
            if constexpr (std::contiguous_iterator<It>) {
                return std::contiguous_iterator_tag();
            } else if constexpr (std::random_access_iterator<It>) {
                return std::random_access_iterator_tag();
            } else if constexpr (std::bidirectional_iterator<It>) {
                return std::bidirectional_iterator_tag();
            } else if constexpr (std::forward_iterator<It>) {
                return std::forward_iterator_tag();
            } else {
                return std::input_iterator_tag();
            }
        }

    public:
        using iterator_concept = decltype(_concept());
        using value_type = std::iter_value_t<It>;
        using difference_type = std::iter_difference_t<It>;

        BasicConstIterator() requires std::default_initializable<It> = default;

        constexpr BasicConstIterator(It x) noexcept(std::is_nothrow_move_constructible_v<It>)
        : _current(std::move(x)) {
        }

        template<std::convertible_to<It> U>
        constexpr BasicConstIterator(BasicConstIterator<U> current)
        : _current(std::move(current._current)) {
        }

        template<DifferentFrom<BasicConstIterator> T>
        requires std::convertible_to<T, It>
        constexpr BasicConstIterator(T&& current)
        : _current(std::forward<T>(current)) {
        }

        SGCL_INLINE_HOT constexpr const It& base() const& noexcept {
            return _current;
        }

        SGCL_INLINE_HOT constexpr It base() && {
            return std::move(_current);
        }

        SGCL_INLINE_HOT constexpr Reference operator*() const {
            return static_cast<Reference>(*_current);
        }

        SGCL_INLINE_HOT constexpr const auto* operator->() const
        requires std::is_lvalue_reference_v<std::iter_reference_t<It>> && std::same_as<std::remove_cvref_t<std::iter_reference_t<It>>, value_type> {
            if constexpr (std::contiguous_iterator<It>) {
                return std::to_address(_current);
            } else {
                return std::addressof(*_current);
            }
        }

        SGCL_INLINE_HOT constexpr BasicConstIterator& operator++() {
            ++_current;
            return *this;
        }

        SGCL_INLINE_HOT constexpr void operator++(int) {
            ++_current;
        }

        SGCL_INLINE_HOT constexpr BasicConstIterator operator++(int) requires std::forward_iterator<It> {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr BasicConstIterator& operator--() requires std::bidirectional_iterator<It> {
            --_current;
            return *this;
        }

        SGCL_INLINE_HOT constexpr BasicConstIterator operator--(int) requires std::bidirectional_iterator<It> {
            auto tmp = *this;
            --*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr BasicConstIterator& operator+=(difference_type n) requires std::random_access_iterator<It> {
            _current += n;
            return *this;
        }

        SGCL_INLINE_HOT constexpr BasicConstIterator& operator-=(difference_type n) requires std::random_access_iterator<It> {
            _current -= n;
            return *this;
        }

        SGCL_INLINE_HOT constexpr Reference operator[](difference_type n) const requires std::random_access_iterator<It> {
            return static_cast<Reference>(_current[n]);
        }

        template<std::sentinel_for<It> S>
        SGCL_INLINE_HOT constexpr bool operator==(const S& s) const {
            return _current == s;
        }

        // To a constant iterator of another type It converts to (a pointer
        // to const from a pointer)
        template<NotAConstIterator CI>
        requires ConstantIterator<CI> && std::convertible_to<const It&, CI>
        constexpr operator CI() const& {
            return _current;
        }

        template<NotAConstIterator CI>
        requires ConstantIterator<CI> && std::convertible_to<It, CI>
        constexpr operator CI() && {
            return std::move(_current);
        }

        SGCL_INLINE_HOT constexpr bool operator<(const BasicConstIterator& y) const requires std::random_access_iterator<It> {
            return _current < y._current;
        }

        SGCL_INLINE_HOT constexpr bool operator>(const BasicConstIterator& y) const requires std::random_access_iterator<It> {
            return _current > y._current;
        }

        SGCL_INLINE_HOT constexpr bool operator<=(const BasicConstIterator& y) const requires std::random_access_iterator<It> {
            return _current <= y._current;
        }

        SGCL_INLINE_HOT constexpr bool operator>=(const BasicConstIterator& y) const requires std::random_access_iterator<It> {
            return _current >= y._current;
        }

        SGCL_INLINE_HOT constexpr auto operator<=>(const BasicConstIterator& y) const requires std::random_access_iterator<It> && std::three_way_comparable<It> {
            return _current <=> y._current;
        }

        template<DifferentFrom<BasicConstIterator> I>
        requires std::random_access_iterator<It> && std::totally_ordered_with<It, I>
        SGCL_INLINE_HOT constexpr bool operator<(const I& y) const {
            return _current < y;
        }

        template<DifferentFrom<BasicConstIterator> I>
        requires std::random_access_iterator<It> && std::totally_ordered_with<It, I>
        SGCL_INLINE_HOT constexpr bool operator>(const I& y) const {
            return _current > y;
        }

        template<DifferentFrom<BasicConstIterator> I>
        requires std::random_access_iterator<It> && std::totally_ordered_with<It, I>
        SGCL_INLINE_HOT constexpr bool operator<=(const I& y) const {
            return _current <= y;
        }

        template<DifferentFrom<BasicConstIterator> I>
        requires std::random_access_iterator<It> && std::totally_ordered_with<It, I>
        SGCL_INLINE_HOT constexpr bool operator>=(const I& y) const {
            return _current >= y;
        }

        template<DifferentFrom<BasicConstIterator> I>
        requires std::random_access_iterator<It> && std::totally_ordered_with<It, I> && std::three_way_comparable_with<It, I>
        SGCL_INLINE_HOT constexpr auto operator<=>(const I& y) const {
            return _current <=> y;
        }

        template<NotAConstIterator I>
        requires std::random_access_iterator<It> && std::totally_ordered_with<It, I>
        SGCL_INLINE_HOT friend constexpr bool operator<(const I& x, const BasicConstIterator& y) {
            return x < y._current;
        }

        template<NotAConstIterator I>
        requires std::random_access_iterator<It> && std::totally_ordered_with<It, I>
        SGCL_INLINE_HOT friend constexpr bool operator>(const I& x, const BasicConstIterator& y) {
            return x > y._current;
        }

        template<NotAConstIterator I>
        requires std::random_access_iterator<It> && std::totally_ordered_with<It, I>
        SGCL_INLINE_HOT friend constexpr bool operator<=(const I& x, const BasicConstIterator& y) {
            return x <= y._current;
        }

        template<NotAConstIterator I>
        requires std::random_access_iterator<It> && std::totally_ordered_with<It, I>
        SGCL_INLINE_HOT friend constexpr bool operator>=(const I& x, const BasicConstIterator& y) {
            return x >= y._current;
        }

        SGCL_INLINE_HOT friend constexpr BasicConstIterator operator+(const BasicConstIterator& i, difference_type n) requires std::random_access_iterator<It> {
            return BasicConstIterator(i._current + n);
        }

        SGCL_INLINE_HOT friend constexpr BasicConstIterator operator+(difference_type n, const BasicConstIterator& i) requires std::random_access_iterator<It> {
            return BasicConstIterator(i._current + n);
        }

        SGCL_INLINE_HOT friend constexpr BasicConstIterator operator-(const BasicConstIterator& i, difference_type n) requires std::random_access_iterator<It> {
            return BasicConstIterator(i._current - n);
        }

        template<std::sized_sentinel_for<It> S>
        SGCL_INLINE_HOT constexpr difference_type operator-(const S& y) const {
            return _current - y;
        }

        template<NotAConstIterator S>
        requires std::sized_sentinel_for<S, It>
        SGCL_INLINE_HOT friend constexpr difference_type operator-(const S& x, const BasicConstIterator& y) {
            return x - y._current;
        }

        SGCL_INLINE_HOT friend constexpr RvalueReference iter_move(const BasicConstIterator& i)
        noexcept(noexcept(static_cast<RvalueReference>(std::ranges::iter_move(i._current)))) {
            return static_cast<RvalueReference>(std::ranges::iter_move(i._current));
        }

    private:
        It _current = It();
    };

    template<std::input_iterator It>
    using ConstIterator = std::conditional_t<ConstantIterator<It>, It, BasicConstIterator<It>>;

    template<class S>
    struct ConstSentinelOf {
        using type = S;
    };

    template<std::input_iterator S>
    struct ConstSentinelOf<S> {
        using type = ConstIterator<S>;
    };

    template<std::semiregular S>
    using ConstSentinel = typename ConstSentinelOf<S>::type;

    // possibly-const-range: the range as const when that makes it constant
    // and it is not constant as it is
    template<std::ranges::input_range R>
    SGCL_INLINE_HOT constexpr auto& possibly_const_range(R& r) noexcept {
        if constexpr (ConstantRange<const R> && !ConstantRange<R>) {
            return const_cast<const R&>(r);
        } else {
            return r;
        }
    }

    // C++23's ranges::cbegin and cend of an lvalue: a constant iterator
    template<class R>
    SGCL_INLINE_HOT constexpr auto const_begin(R& r) {
        auto it = std::ranges::begin(possibly_const_range(r));
        return ConstIterator<decltype(it)>(std::move(it));
    }

    template<class R>
    SGCL_INLINE_HOT constexpr auto const_end(R& r) {
        auto s = std::ranges::end(possibly_const_range(r));
        return ConstSentinel<decltype(s)>(std::move(s));
    }

    template<std::ranges::view V>
    requires std::ranges::input_range<V>
    class AsConstView : public std::ranges::view_interface<AsConstView<V>> {
    public:
        AsConstView() requires std::default_initializable<V> = default;

        constexpr explicit AsConstView(V base)
        : _base(std::move(base)) {
        }

        constexpr V base() const& requires std::copy_constructible<V> {
            return _base;
        }

        constexpr V base() && {
            return std::move(_base);
        }

        constexpr auto begin() requires (!SimpleView<V>) {
            return const_begin(_base);
        }

        constexpr auto begin() const requires std::ranges::range<const V> {
            return const_begin(_base);
        }

        constexpr auto end() requires (!SimpleView<V>) {
            return const_end(_base);
        }

        constexpr auto end() const requires std::ranges::range<const V> {
            return const_end(_base);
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
    AsConstView(R&&) -> AsConstView<std::views::all_t<R>>;

    template<class T>
    inline constexpr bool IsEmptyView = false;

    template<class T>
    inline constexpr bool IsEmptyView<std::ranges::empty_view<T>> = true;

    template<class T>
    inline constexpr bool IsSpan = false;

    template<class T, size_t Extent>
    inline constexpr bool IsSpan<std::span<T, Extent>> = true;

    template<class T>
    inline constexpr bool IsRefView = false;

    template<class T>
    inline constexpr bool IsRefView<std::ranges::ref_view<T>> = true;

    // a ref_view of a range constant when const: the const range's ref_view
    template<class T>
    inline constexpr bool RefViewOfConstantWhenConst = false;

    template<class T>
    inline constexpr bool RefViewOfConstantWhenConst<std::ranges::ref_view<T>> = ConstantRange<const T>;

    // views::as_const: a constant range as it is (views::all), an empty
    // view or a span of the const element, a ref_view of the const range,
    // else the view above
    struct AsConstFn : RangeClosure<AsConstFn> {
        template<std::ranges::viewable_range R>
        constexpr auto operator()(R&& r) const {
            using U = std::remove_cvref_t<R>;
            if constexpr (ConstantRange<std::views::all_t<R>>) {
                return std::views::all(std::forward<R>(r));
            } else if constexpr (IsEmptyView<U>) {
                return std::views::empty<const std::ranges::range_value_t<U>>;
            } else if constexpr (IsSpan<U>) {
                return std::span<const typename U::element_type, U::extent>(std::forward<R>(r));
            } else if constexpr (RefViewOfConstantWhenConst<U>) {
                return std::ranges::ref_view(static_cast<const std::remove_reference_t<decltype(r.base())>&>(r.base()));
            } else if constexpr (std::is_lvalue_reference_v<R> && ConstantRange<const U> && !std::ranges::view<U>) {
                return std::ranges::ref_view(static_cast<const U&>(r));
            } else {
                return AsConstView(std::forward<R>(r));
            }
        }
    };
}

template<class It, std::common_with<It> U>
requires std::input_iterator<std::common_type_t<It, U>>
struct std::common_type<sgcl::detail::BasicConstIterator<It>, U> {
    using type = sgcl::detail::BasicConstIterator<std::common_type_t<It, U>>;
};

template<class It, std::common_with<It> U>
requires std::input_iterator<std::common_type_t<It, U>>
struct std::common_type<U, sgcl::detail::BasicConstIterator<It>> {
    using type = sgcl::detail::BasicConstIterator<std::common_type_t<It, U>>;
};

template<class It, std::common_with<It> U>
requires std::input_iterator<std::common_type_t<It, U>>
struct std::common_type<sgcl::detail::BasicConstIterator<It>, sgcl::detail::BasicConstIterator<U>> {
    using type = sgcl::detail::BasicConstIterator<std::common_type_t<It, U>>;
};

template<class V>
inline constexpr bool std::ranges::enable_borrowed_range<sgcl::detail::AsConstView<V>> = std::ranges::enable_borrowed_range<V>;
#endif
