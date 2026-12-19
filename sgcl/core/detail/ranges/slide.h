//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// views::slide, the library's own (C++23 [range.slide], P2442R1): every
// window of n consecutive elements of a forward range, each a counted view
// of the range (a span over contiguous elements)
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/ranges/base.h>

#include <cassert>
#include <compare>
#include <concepts>
#include <iterator>
#include <ranges>

#if !SGCL_RANGES_STD_SLIDE
namespace sgcl::inline v1::detail {
    template<class V>
    concept SlideCachesNothing = std::ranges::random_access_range<V> && std::ranges::sized_range<V>;

    template<class V>
    concept SlideCachesLast = !SlideCachesNothing<V> && std::ranges::bidirectional_range<V> && std::ranges::common_range<V>;

    template<class V>
    concept SlideCachesFirst = !SlideCachesNothing<V> && !SlideCachesLast<V>;

    template<std::ranges::forward_range V>
    requires std::ranges::view<V>
    class SlideView;

    // The last element of the window, kept beside its first when the view
    // caches the first window (the end is then found by it)
    template<class It, bool>
    struct SlideLast {
    };

    template<class It>
    struct SlideLast<It, true> {
        It last = It();
    };

    template<class V, bool Const>
    class SlideIterator {
        template<class, bool>
        friend class SlideIterator;

        template<std::ranges::forward_range W>
        requires std::ranges::view<W>
        friend class SlideView;

        using Base = MaybeConst<Const, V>;
        using It = std::ranges::iterator_t<Base>;
        using Difference = std::ranges::range_difference_t<Base>;
        static constexpr bool First = SlideCachesFirst<Base>;

        static auto _concept() noexcept {
            if constexpr (std::ranges::random_access_range<Base>) {
                return std::random_access_iterator_tag();
            } else if constexpr (std::ranges::bidirectional_range<Base>) {
                return std::bidirectional_iterator_tag();
            } else {
                return std::forward_iterator_tag();
            }
        }

        constexpr SlideIterator(It current, Difference n) requires (!First)
        : _current(std::move(current))
        , _n(n) {
        }

        constexpr SlideIterator(It current, It last, Difference n) requires First
        : _current(std::move(current))
        , _last{std::move(last)}
        , _n(n) {
        }

    public:
        using iterator_category = std::input_iterator_tag;
        using iterator_concept = decltype(_concept());
        using value_type = decltype(std::views::counted(std::declval<It>(), std::declval<Difference>()));
        using difference_type = Difference;

        SlideIterator() = default;

        constexpr SlideIterator(SlideIterator<V, !Const> i) requires Const && std::convertible_to<std::ranges::iterator_t<V>, It>
        : _current(std::move(i._current))
        , _n(i._n) {
            if constexpr (First) {
                _last.last = std::move(i._last.last);
            }
        }

        // The window's last element (the sentinel's comparison)
        SGCL_INLINE_HOT constexpr const It& last() const noexcept requires First {
            return _last.last;
        }

        SGCL_INLINE_HOT constexpr auto operator*() const {
            return std::views::counted(_current, _n);
        }

        SGCL_INLINE_HOT constexpr SlideIterator& operator++() {
            _current = std::ranges::next(_current);
            if constexpr (First) {
                _last.last = std::ranges::next(_last.last);
            }
            return *this;
        }

        SGCL_INLINE_HOT constexpr SlideIterator operator++(int) {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr SlideIterator& operator--() requires std::ranges::bidirectional_range<Base> {
            _current = std::ranges::prev(_current);
            if constexpr (First) {
                _last.last = std::ranges::prev(_last.last);
            }
            return *this;
        }

        SGCL_INLINE_HOT constexpr SlideIterator operator--(int) requires std::ranges::bidirectional_range<Base> {
            auto tmp = *this;
            --*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr SlideIterator& operator+=(difference_type x) requires std::ranges::random_access_range<Base> {
            _current = _current + x;
            if constexpr (First) {
                _last.last = _last.last + x;
            }
            return *this;
        }

        SGCL_INLINE_HOT constexpr SlideIterator& operator-=(difference_type x) requires std::ranges::random_access_range<Base> {
            _current = _current - x;
            if constexpr (First) {
                _last.last = _last.last - x;
            }
            return *this;
        }

        SGCL_INLINE_HOT constexpr auto operator[](difference_type n) const requires std::ranges::random_access_range<Base> {
            return std::views::counted(_current + n, _n);
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const SlideIterator& x, const SlideIterator& y) {
            if constexpr (First) {
                return x._last.last == y._last.last;
            } else {
                return x._current == y._current;
            }
        }

        SGCL_INLINE_HOT friend constexpr bool operator<(const SlideIterator& x, const SlideIterator& y) requires std::ranges::random_access_range<Base> {
            return x._current < y._current;
        }

        SGCL_INLINE_HOT friend constexpr bool operator>(const SlideIterator& x, const SlideIterator& y) requires std::ranges::random_access_range<Base> {
            return y < x;
        }

        SGCL_INLINE_HOT friend constexpr bool operator<=(const SlideIterator& x, const SlideIterator& y) requires std::ranges::random_access_range<Base> {
            return !(y < x);
        }

        SGCL_INLINE_HOT friend constexpr bool operator>=(const SlideIterator& x, const SlideIterator& y) requires std::ranges::random_access_range<Base> {
            return !(x < y);
        }

        SGCL_INLINE_HOT friend constexpr auto operator<=>(const SlideIterator& x, const SlideIterator& y)
        requires std::ranges::random_access_range<Base> && std::three_way_comparable<It> {
            return x._current <=> y._current;
        }

        SGCL_INLINE_HOT friend constexpr SlideIterator operator+(const SlideIterator& i, difference_type n) requires std::ranges::random_access_range<Base> {
            auto r = i;
            r += n;
            return r;
        }

        SGCL_INLINE_HOT friend constexpr SlideIterator operator+(difference_type n, const SlideIterator& i) requires std::ranges::random_access_range<Base> {
            return i + n;
        }

        SGCL_INLINE_HOT friend constexpr SlideIterator operator-(const SlideIterator& i, difference_type n) requires std::ranges::random_access_range<Base> {
            auto r = i;
            r -= n;
            return r;
        }

        SGCL_INLINE_HOT friend constexpr difference_type operator-(const SlideIterator& x, const SlideIterator& y) requires std::sized_sentinel_for<It, It> {
            if constexpr (First) {
                return x._last.last - y._last.last;
            } else {
                return x._current - y._current;
            }
        }

    private:
        It _current = It();
        [[no_unique_address]] SlideLast<It, First> _last;
        Difference _n = 0;
    };

    template<class V>
    class SlideSentinel {
        template<std::ranges::forward_range W>
        requires std::ranges::view<W>
        friend class SlideView;

        constexpr explicit SlideSentinel(std::ranges::sentinel_t<V> end)
        : _end(std::move(end)) {
        }

    public:
        SlideSentinel() = default;

        SGCL_INLINE_HOT friend constexpr bool operator==(const SlideIterator<V, false>& x, const SlideSentinel& y) {
            return x.last() == y._end;
        }

        SGCL_INLINE_HOT friend constexpr std::ranges::range_difference_t<V> operator-(const SlideIterator<V, false>& x, const SlideSentinel& y)
        requires std::sized_sentinel_for<std::ranges::sentinel_t<V>, std::ranges::iterator_t<V>> {
            return x.last() - y._end;
        }

        SGCL_INLINE_HOT friend constexpr std::ranges::range_difference_t<V> operator-(const SlideSentinel& y, const SlideIterator<V, false>& x)
        requires std::sized_sentinel_for<std::ranges::sentinel_t<V>, std::ranges::iterator_t<V>> {
            return y._end - x.last();
        }

    private:
        std::ranges::sentinel_t<V> _end = std::ranges::sentinel_t<V>();
    };

    template<std::ranges::forward_range V>
    requires std::ranges::view<V>
    class SlideView : public std::ranges::view_interface<SlideView<V>> {
        using Difference = std::ranges::range_difference_t<V>;

    public:
        // n > 0: checked in Debug (DESIGN 528, open question 10)
        constexpr explicit SlideView(V base, Difference n)
        : _base(std::move(base))
        , _n(n) {
            assert(n > 0 && "sgcl::views::slide: n must be positive");
        }

        constexpr V base() const& requires std::copy_constructible<V> {
            return _base;
        }

        constexpr V base() && {
            return std::move(_base);
        }

        // The first window's end found once and kept when the range must be
        // walked to it (slide-caches-first)
        constexpr auto begin() requires (!(SimpleView<V> && SlideCachesNothing<const V>)) {
            if constexpr (SlideCachesFirst<V>) {
                if (!_cached.has_value()) {
                    _cached.emplace(std::ranges::next(std::ranges::begin(_base), _n - 1, std::ranges::end(_base)));
                }
                return SlideIterator<V, false>(std::ranges::begin(_base), *_cached, _n);
            } else {
                return SlideIterator<V, false>(std::ranges::begin(_base), _n);
            }
        }

        constexpr auto begin() const requires SlideCachesNothing<const V> {
            return SlideIterator<V, true>(std::ranges::begin(_base), _n);
        }

        // The last window's start found once and kept for a bidirectional
        // common range (slide-caches-last)
        constexpr auto end() requires (!(SimpleView<V> && SlideCachesNothing<const V>)) {
            if constexpr (SlideCachesNothing<V>) {
                return SlideIterator<V, false>(std::ranges::begin(_base) + Difference(size()), _n);
            } else if constexpr (SlideCachesLast<V>) {
                if (!_cached.has_value()) {
                    _cached.emplace(std::ranges::prev(std::ranges::end(_base), _n - 1, std::ranges::begin(_base)));
                }
                return SlideIterator<V, false>(*_cached, _n);
            } else if constexpr (std::ranges::common_range<V>) {
                return SlideIterator<V, false>(std::ranges::end(_base), std::ranges::end(_base), _n);
            } else {
                return SlideSentinel<V>(std::ranges::end(_base));
            }
        }

        constexpr auto end() const requires SlideCachesNothing<const V> {
            return begin() + std::ranges::range_difference_t<const V>(size());
        }

        constexpr auto size() requires std::ranges::sized_range<V> {
            return _size(std::ranges::distance(_base));
        }

        constexpr auto size() const requires std::ranges::sized_range<const V> {
            return _size(std::ranges::distance(_base));
        }

    private:
        template<class D>
        constexpr auto _size(D distance) const noexcept {
            auto sz = distance - _n + 1;
            if (sz < 0) {
                sz = 0;
            }
            return to_unsigned_like(sz);
        }

        V _base;
        Difference _n;
        // the first window's last element (caches-first) or the last
        // window's first (caches-last); a view caches one of the two at most
        NonPropagatingCache<std::ranges::iterator_t<V>> _cached;
    };

    template<class R>
    SlideView(R&&, std::ranges::range_difference_t<R>) -> SlideView<std::views::all_t<R>>;

    struct SlideFn {
        template<std::ranges::viewable_range R, class N>
        requires std::convertible_to<N, std::ranges::range_difference_t<R>>
              && requires(R&& r, N n) { SlideView(std::forward<R>(r), std::ranges::range_difference_t<R>(n)); }
        constexpr auto operator()(R&& r, N n) const {
            return SlideView(std::forward<R>(r), std::ranges::range_difference_t<R>(n));
        }

        template<std::integral N>
        constexpr auto operator()(N n) const {
            return bind_closure<SlideFn>(n);
        }
    };
}

template<class V>
inline constexpr bool std::ranges::enable_borrowed_range<sgcl::detail::SlideView<V>> = std::ranges::enable_borrowed_range<V>;
#endif
