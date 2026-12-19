//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// views::chunk, the library's own (C++23 [range.chunk], P2442R1): the
// elements in consecutive pieces of n, the last one shorter. Two forms, as
// the wording has them: over a single-pass range the view walks the range
// itself and a chunk is read once; over a forward range a chunk is a view
// of its elements (take of a subrange)
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/ranges/base.h>

#include <algorithm>
#include <cassert>
#include <compare>
#include <concepts>
#include <iterator>
#include <ranges>

#if !SGCL_RANGES_STD_CHUNK
namespace sgcl::inline v1::detail {
    template<std::ranges::view V>
    requires std::ranges::input_range<V>
    class ChunkView;

    template<class V>
    class ChunkOuterIterator;

    // The input form: the view keeps the range's iterator and what is left
    // of the chunk being read
    template<class V>
    class ChunkInnerIterator {
        friend class ChunkView<V>;
        friend typename ChunkOuterIterator<V>::value_type;

        constexpr explicit ChunkInnerIterator(ChunkView<V>& parent) noexcept
        : _parent(std::addressof(parent)) {
        }

    public:
        using iterator_concept = std::input_iterator_tag;
        using difference_type = std::ranges::range_difference_t<V>;
        using value_type = std::ranges::range_value_t<V>;

        ChunkInnerIterator(ChunkInnerIterator&&) = default;
        ChunkInnerIterator& operator=(ChunkInnerIterator&&) = default;

        constexpr const std::ranges::iterator_t<V>& base() const& {
            return *_parent->_current;
        }

        SGCL_INLINE_HOT constexpr std::ranges::range_reference_t<V> operator*() const {
            return **_parent->_current;
        }

        SGCL_INLINE_HOT constexpr ChunkInnerIterator& operator++() {
            ++*_parent->_current;
            if (*_parent->_current == std::ranges::end(_parent->_base)) {
                _parent->_remainder = 0;
            } else {
                --_parent->_remainder;
            }
            return *this;
        }

        SGCL_INLINE_HOT constexpr void operator++(int) {
            ++*this;
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const ChunkInnerIterator& x, std::default_sentinel_t) {
            return x._parent->_remainder == 0;
        }

        friend constexpr difference_type operator-(std::default_sentinel_t, const ChunkInnerIterator& x)
        requires std::sized_sentinel_for<std::ranges::sentinel_t<V>, std::ranges::iterator_t<V>> {
            return std::ranges::min(x._parent->_remainder, std::ranges::end(x._parent->_base) - *x._parent->_current);
        }

        friend constexpr difference_type operator-(const ChunkInnerIterator& x, std::default_sentinel_t y)
        requires std::sized_sentinel_for<std::ranges::sentinel_t<V>, std::ranges::iterator_t<V>> {
            return -(y - x);
        }

        friend constexpr std::ranges::range_rvalue_reference_t<V> iter_move(const ChunkInnerIterator& i)
        noexcept(noexcept(std::ranges::iter_move(std::declval<const std::ranges::iterator_t<V>&>()))) {
            return std::ranges::iter_move(*i._parent->_current);
        }

        friend constexpr void iter_swap(const ChunkInnerIterator& x, const ChunkInnerIterator& y)
        noexcept(noexcept(std::ranges::iter_swap(std::declval<const std::ranges::iterator_t<V>&>(), std::declval<const std::ranges::iterator_t<V>&>())))
        requires std::indirectly_swappable<std::ranges::iterator_t<V>> {
            std::ranges::iter_swap(*x._parent->_current, *y._parent->_current);
        }

    private:
        ChunkView<V>* _parent;
    };

    template<class V>
    class ChunkOuterIterator {
        friend class ChunkView<V>;

        constexpr explicit ChunkOuterIterator(ChunkView<V>& parent) noexcept
        : _parent(std::addressof(parent)) {
        }

    public:
        using iterator_concept = std::input_iterator_tag;
        using difference_type = std::ranges::range_difference_t<V>;

        // A chunk: the elements from where the range stands, as many as
        // are left of it
        class value_type : public std::ranges::view_interface<value_type> {
            friend class ChunkOuterIterator;

            constexpr explicit value_type(ChunkView<V>& parent) noexcept
            : _parent(std::addressof(parent)) {
            }

        public:
            constexpr ChunkInnerIterator<V> begin() const noexcept {
                return ChunkInnerIterator<V>(*_parent);
            }

            constexpr std::default_sentinel_t end() const noexcept {
                return std::default_sentinel;
            }

            constexpr auto size() const requires std::sized_sentinel_for<std::ranges::sentinel_t<V>, std::ranges::iterator_t<V>> {
                return to_unsigned_like(std::ranges::min(_parent->_remainder, std::ranges::end(_parent->_base) - *_parent->_current));
            }

        private:
            ChunkView<V>* _parent;
        };

        ChunkOuterIterator(ChunkOuterIterator&&) = default;
        ChunkOuterIterator& operator=(ChunkOuterIterator&&) = default;

        SGCL_INLINE_HOT constexpr value_type operator*() const {
            return value_type(*_parent);
        }

        // To the next chunk: what the inner iterator left unread is passed
        SGCL_INLINE_HOT constexpr ChunkOuterIterator& operator++() {
            std::ranges::advance(*_parent->_current, _parent->_remainder, std::ranges::end(_parent->_base));
            _parent->_remainder = _parent->_n;
            return *this;
        }

        SGCL_INLINE_HOT constexpr void operator++(int) {
            ++*this;
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const ChunkOuterIterator& x, std::default_sentinel_t) {
            return *x._parent->_current == std::ranges::end(x._parent->_base) && x._parent->_remainder != 0;
        }

        friend constexpr difference_type operator-(std::default_sentinel_t, const ChunkOuterIterator& x)
        requires std::sized_sentinel_for<std::ranges::sentinel_t<V>, std::ranges::iterator_t<V>> {
            const auto dist = std::ranges::end(x._parent->_base) - *x._parent->_current;
            if (dist < x._parent->_remainder) {
                return dist == 0 ? 0 : 1;
            }
            return div_ceil(dist - x._parent->_remainder, x._parent->_n) + 1;
        }

        friend constexpr difference_type operator-(const ChunkOuterIterator& x, std::default_sentinel_t y)
        requires std::sized_sentinel_for<std::ranges::sentinel_t<V>, std::ranges::iterator_t<V>> {
            return -(y - x);
        }

    private:
        ChunkView<V>* _parent;
    };

    template<std::ranges::view V>
    requires std::ranges::input_range<V>
    class ChunkView : public std::ranges::view_interface<ChunkView<V>> {
        friend class ChunkInnerIterator<V>;
        friend class ChunkOuterIterator<V>;
        friend typename ChunkOuterIterator<V>::value_type;

    public:
        // n > 0: checked in Debug (DESIGN 528, open question 10)
        constexpr explicit ChunkView(V base, std::ranges::range_difference_t<V> n)
        : _base(std::move(base))
        , _n(n) {
            assert(n > 0 && "sgcl::views::chunk: n must be positive");
        }

        constexpr V base() const& requires std::copy_constructible<V> {
            return _base;
        }

        constexpr V base() && {
            return std::move(_base);
        }

        constexpr ChunkOuterIterator<V> begin() {
            _current.emplace(std::ranges::begin(_base));
            _remainder = _n;
            return ChunkOuterIterator<V>(*this);
        }

        constexpr std::default_sentinel_t end() const noexcept {
            return std::default_sentinel;
        }

        constexpr auto size() requires std::ranges::sized_range<V> {
            return to_unsigned_like(div_ceil(std::ranges::distance(_base), _n));
        }

        constexpr auto size() const requires std::ranges::sized_range<const V> {
            return to_unsigned_like(div_ceil(std::ranges::distance(_base), _n));
        }

    private:
        V _base;
        std::ranges::range_difference_t<V> _n;
        std::ranges::range_difference_t<V> _remainder = 0;
        NonPropagatingCache<std::ranges::iterator_t<V>> _current;
    };

    // The forward form
    template<class V, bool Const>
    class ChunkForwardIterator {
        template<class, bool>
        friend class ChunkForwardIterator;

        template<std::ranges::view W>
        requires std::ranges::input_range<W>
        friend class ChunkView;

        using Parent = MaybeConst<Const, ChunkView<V>>;
        using Base = MaybeConst<Const, V>;
        using It = std::ranges::iterator_t<Base>;
        using End = std::ranges::sentinel_t<Base>;
        using Difference = std::ranges::range_difference_t<Base>;

        static auto _concept() noexcept {
            if constexpr (std::ranges::random_access_range<Base>) {
                return std::random_access_iterator_tag();
            } else if constexpr (std::ranges::bidirectional_range<Base>) {
                return std::bidirectional_iterator_tag();
            } else {
                return std::forward_iterator_tag();
            }
        }

        constexpr ChunkForwardIterator(It current, End end, Difference n, Difference missing = 0)
        : _current(std::move(current))
        , _end(std::move(end))
        , _n(n)
        , _missing(missing) {
        }

    public:
        using iterator_category = std::input_iterator_tag;
        using iterator_concept = decltype(_concept());
        using value_type = decltype(std::views::take(std::ranges::subrange(std::declval<It>(), std::declval<End>()), std::declval<Difference>()));
        using difference_type = Difference;

        ChunkForwardIterator() = default;

        constexpr ChunkForwardIterator(ChunkForwardIterator<V, !Const> i)
        requires Const && std::convertible_to<std::ranges::iterator_t<V>, It> && std::convertible_to<std::ranges::sentinel_t<V>, End>
        : _current(std::move(i._current))
        , _end(std::move(i._end))
        , _n(i._n)
        , _missing(i._missing) {
        }

        constexpr It base() const {
            return _current;
        }

        SGCL_INLINE_HOT constexpr value_type operator*() const {
            return std::views::take(std::ranges::subrange(_current, _end), _n);
        }

        SGCL_INLINE_HOT constexpr ChunkForwardIterator& operator++() {
            _missing = std::ranges::advance(_current, _n, _end);
            return *this;
        }

        SGCL_INLINE_HOT constexpr ChunkForwardIterator operator++(int) {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr ChunkForwardIterator& operator--() requires std::ranges::bidirectional_range<Base> {
            std::ranges::advance(_current, _missing - _n);
            _missing = 0;
            return *this;
        }

        SGCL_INLINE_HOT constexpr ChunkForwardIterator operator--(int) requires std::ranges::bidirectional_range<Base> {
            auto tmp = *this;
            --*this;
            return tmp;
        }

        constexpr ChunkForwardIterator& operator+=(difference_type x) requires std::ranges::random_access_range<Base> {
            if (x > 0) {
                std::ranges::advance(_current, _n * (x - 1));
                _missing = std::ranges::advance(_current, _n, _end);
            } else if (x < 0) {
                std::ranges::advance(_current, _n * x + _missing);
                _missing = 0;
            }
            return *this;
        }

        SGCL_INLINE_HOT constexpr ChunkForwardIterator& operator-=(difference_type x) requires std::ranges::random_access_range<Base> {
            return *this += -x;
        }

        SGCL_INLINE_HOT constexpr value_type operator[](difference_type n) const requires std::ranges::random_access_range<Base> {
            return *(*this + n);
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const ChunkForwardIterator& x, const ChunkForwardIterator& y) {
            return x._current == y._current;
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const ChunkForwardIterator& x, std::default_sentinel_t) {
            return x._current == x._end;
        }

        SGCL_INLINE_HOT friend constexpr bool operator<(const ChunkForwardIterator& x, const ChunkForwardIterator& y) requires std::ranges::random_access_range<Base> {
            return x._current < y._current;
        }

        SGCL_INLINE_HOT friend constexpr bool operator>(const ChunkForwardIterator& x, const ChunkForwardIterator& y) requires std::ranges::random_access_range<Base> {
            return y < x;
        }

        SGCL_INLINE_HOT friend constexpr bool operator<=(const ChunkForwardIterator& x, const ChunkForwardIterator& y) requires std::ranges::random_access_range<Base> {
            return !(y < x);
        }

        SGCL_INLINE_HOT friend constexpr bool operator>=(const ChunkForwardIterator& x, const ChunkForwardIterator& y) requires std::ranges::random_access_range<Base> {
            return !(x < y);
        }

        SGCL_INLINE_HOT friend constexpr auto operator<=>(const ChunkForwardIterator& x, const ChunkForwardIterator& y)
        requires std::ranges::random_access_range<Base> && std::three_way_comparable<It> {
            return x._current <=> y._current;
        }

        SGCL_INLINE_HOT friend constexpr ChunkForwardIterator operator+(const ChunkForwardIterator& i, difference_type n) requires std::ranges::random_access_range<Base> {
            auto r = i;
            r += n;
            return r;
        }

        SGCL_INLINE_HOT friend constexpr ChunkForwardIterator operator+(difference_type n, const ChunkForwardIterator& i) requires std::ranges::random_access_range<Base> {
            return i + n;
        }

        SGCL_INLINE_HOT friend constexpr ChunkForwardIterator operator-(const ChunkForwardIterator& i, difference_type n) requires std::ranges::random_access_range<Base> {
            auto r = i;
            r -= n;
            return r;
        }

        SGCL_INLINE_HOT friend constexpr difference_type operator-(const ChunkForwardIterator& x, const ChunkForwardIterator& y) requires std::sized_sentinel_for<It, It> {
            return (x._current - y._current + x._missing - y._missing) / x._n;
        }

        SGCL_INLINE_HOT friend constexpr difference_type operator-(std::default_sentinel_t, const ChunkForwardIterator& x) requires std::sized_sentinel_for<End, It> {
            return div_ceil(x._end - x._current, x._n);
        }

        SGCL_INLINE_HOT friend constexpr difference_type operator-(const ChunkForwardIterator& x, std::default_sentinel_t y) requires std::sized_sentinel_for<End, It> {
            return -(y - x);
        }

    private:
        It _current = It();
        End _end = End();
        Difference _n = 0;
        Difference _missing = 0;
    };

    template<std::ranges::view V>
    requires std::ranges::forward_range<V>
    class ChunkView<V> : public std::ranges::view_interface<ChunkView<V>> {
    public:
        constexpr explicit ChunkView(V base, std::ranges::range_difference_t<V> n)
        : _base(std::move(base))
        , _n(n) {
            assert(n > 0 && "sgcl::views::chunk: n must be positive");
        }

        constexpr V base() const& requires std::copy_constructible<V> {
            return _base;
        }

        constexpr V base() && {
            return std::move(_base);
        }

        constexpr auto begin() requires (!SimpleView<V>) {
            return ChunkForwardIterator<V, false>(std::ranges::begin(_base), std::ranges::end(_base), _n);
        }

        constexpr auto begin() const requires std::ranges::forward_range<const V> {
            return ChunkForwardIterator<V, true>(std::ranges::begin(_base), std::ranges::end(_base), _n);
        }

        constexpr auto end() requires (!SimpleView<V>) {
            return _end<false>(_base, _n);
        }

        constexpr auto end() const requires std::ranges::forward_range<const V> {
            return _end<true>(_base, _n);
        }

        constexpr auto size() requires std::ranges::sized_range<V> {
            return to_unsigned_like(div_ceil(std::ranges::distance(_base), _n));
        }

        constexpr auto size() const requires std::ranges::sized_range<const V> {
            return to_unsigned_like(div_ceil(std::ranges::distance(_base), _n));
        }

    private:
        template<bool Const, class B>
        static constexpr auto _end(B& base, std::ranges::range_difference_t<V> n) {
            using Base = MaybeConst<Const, V>;
            if constexpr (std::ranges::common_range<Base> && std::ranges::sized_range<Base>) {
                auto missing = (n - std::ranges::distance(base) % n) % n;
                return ChunkForwardIterator<V, Const>(std::ranges::end(base), std::ranges::end(base), n, missing);
            } else if constexpr (std::ranges::common_range<Base> && !std::ranges::bidirectional_range<Base>) {
                return ChunkForwardIterator<V, Const>(std::ranges::end(base), std::ranges::end(base), n);
            } else {
                return std::default_sentinel;
            }
        }

        V _base;
        std::ranges::range_difference_t<V> _n;
    };

    template<class R>
    ChunkView(R&&, std::ranges::range_difference_t<R>) -> ChunkView<std::views::all_t<R>>;

    struct ChunkFn {
        template<std::ranges::viewable_range R, class N>
        requires std::convertible_to<N, std::ranges::range_difference_t<R>>
              && requires(R&& r, N n) { ChunkView(std::forward<R>(r), std::ranges::range_difference_t<R>(n)); }
        constexpr auto operator()(R&& r, N n) const {
            return ChunkView(std::forward<R>(r), std::ranges::range_difference_t<R>(n));
        }

        template<std::integral N>
        constexpr auto operator()(N n) const {
            return bind_closure<ChunkFn>(n);
        }
    };
}

template<class V>
inline constexpr bool std::ranges::enable_borrowed_range<sgcl::detail::ChunkView<V>> = std::ranges::forward_range<V> && std::ranges::enable_borrowed_range<V>;
#endif
