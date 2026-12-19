//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// views::adjacent<N>, views::pairwise, views::adjacent_transform<N> and
// views::pairwise_transform, the library's own (C++23 [range.adjacent],
// [range.adjacent.transform], P2321R2): every N consecutive elements of a
// forward range, as a tuple or through a function
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/ranges/base.h>
#include <sgcl/core/detail/ranges/zip_reference.h>

#include <array>
#include <compare>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <tuple>
#include <type_traits>
#include <utility>

#if !SGCL_RANGES_STD_ZIP
namespace sgcl::inline v1::detail {
    // REPEAT(T, N) as a pack: Repeat<T, I> is T for every index I
    template<class T, size_t>
    using Repeat = T;

    template<class T, class Seq>
    struct RepeatTuple;

    template<class T, size_t... I>
    struct RepeatTuple<T, std::index_sequence<I...>> {
        using Values = std::tuple<Repeat<T, I>...>;
        using Proxy = ZipReference<Repeat<T, I>...>;

        template<class F>
        static constexpr bool Invocable = std::regular_invocable<F, Repeat<T, I>...>;

        template<class F>
        using Result = std::invoke_result_t<F, Repeat<T, I>...>;
    };

    template<std::ranges::forward_range V, size_t N>
    requires std::ranges::view<V> && (N > 0)
    class AdjacentView;

    struct AdjacentAsSentinel {
    };

    template<class V, size_t N, bool Const>
    class AdjacentIterator {
        template<class, size_t, bool>
        friend class AdjacentIterator;

        template<std::ranges::forward_range W, size_t M>
        requires std::ranges::view<W> && (M > 0)
        friend class AdjacentView;

        using Base = MaybeConst<Const, V>;
        using It = std::ranges::iterator_t<Base>;
        using Indices = std::make_index_sequence<N>;

        static auto _concept() noexcept {
            if constexpr (std::ranges::random_access_range<Base>) {
                return std::random_access_iterator_tag();
            } else if constexpr (std::ranges::bidirectional_range<Base>) {
                return std::bidirectional_iterator_tag();
            } else {
                return std::forward_iterator_tag();
            }
        }

        // current[0] is first, each next one past the one before, stopped
        // at last
        constexpr AdjacentIterator(It first, std::ranges::sentinel_t<Base> last) {
            _current[0] = first;
            for (size_t i = 1; i < N; ++i) {
                _current[i] = std::ranges::next(_current[i - 1], 1, last);
            }
        }

        // The end of a common range: the last one at last and the others
        // before it, stopped at first (all at last when the range is not
        // bidirectional)
        constexpr AdjacentIterator(AdjacentAsSentinel, It first, It last) {
            if constexpr (!std::ranges::bidirectional_range<Base>) {
                _current.fill(last);
            } else {
                _current[N - 1] = last;
                for (size_t i = N - 1; i-- > 0;) {
                    _current[i] = std::ranges::prev(_current[i + 1], 1, first);
                }
            }
        }

    public:
        using iterator_category = std::input_iterator_tag;
        using iterator_concept = decltype(_concept());
        using value_type = typename RepeatTuple<std::ranges::range_value_t<Base>, Indices>::Values;
        using difference_type = std::ranges::range_difference_t<Base>;

        AdjacentIterator() = default;

        constexpr AdjacentIterator(AdjacentIterator<V, N, !Const> i) requires Const && std::convertible_to<std::ranges::iterator_t<V>, It> {
            for (size_t k = 0; k < N; ++k) {
                _current[k] = std::move(i._current[k]);
            }
        }

        // The iterators (adjacent_transform's access and the sentinel's)
        SGCL_INLINE_HOT constexpr const std::array<It, N>& current() const noexcept {
            return _current;
        }

        SGCL_INLINE_HOT constexpr auto operator*() const {
            return _deref(Indices());
        }

        SGCL_INLINE_HOT constexpr AdjacentIterator& operator++() {
            for (auto& it : _current) {
                it = std::ranges::next(it);
            }
            return *this;
        }

        SGCL_INLINE_HOT constexpr AdjacentIterator operator++(int) {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr AdjacentIterator& operator--() requires std::ranges::bidirectional_range<Base> {
            for (auto& it : _current) {
                it = std::ranges::prev(it);
            }
            return *this;
        }

        SGCL_INLINE_HOT constexpr AdjacentIterator operator--(int) requires std::ranges::bidirectional_range<Base> {
            auto tmp = *this;
            --*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr AdjacentIterator& operator+=(difference_type x) requires std::ranges::random_access_range<Base> {
            for (auto& it : _current) {
                it += x;
            }
            return *this;
        }

        SGCL_INLINE_HOT constexpr AdjacentIterator& operator-=(difference_type x) requires std::ranges::random_access_range<Base> {
            for (auto& it : _current) {
                it -= x;
            }
            return *this;
        }

        SGCL_INLINE_HOT constexpr auto operator[](difference_type n) const requires std::ranges::random_access_range<Base> {
            return _subscript(n, Indices());
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const AdjacentIterator& x, const AdjacentIterator& y) {
            return x._current.back() == y._current.back();
        }

        SGCL_INLINE_HOT friend constexpr bool operator<(const AdjacentIterator& x, const AdjacentIterator& y) requires std::ranges::random_access_range<Base> {
            return x._current.back() < y._current.back();
        }

        SGCL_INLINE_HOT friend constexpr bool operator>(const AdjacentIterator& x, const AdjacentIterator& y) requires std::ranges::random_access_range<Base> {
            return y < x;
        }

        SGCL_INLINE_HOT friend constexpr bool operator<=(const AdjacentIterator& x, const AdjacentIterator& y) requires std::ranges::random_access_range<Base> {
            return !(y < x);
        }

        SGCL_INLINE_HOT friend constexpr bool operator>=(const AdjacentIterator& x, const AdjacentIterator& y) requires std::ranges::random_access_range<Base> {
            return !(x < y);
        }

        SGCL_INLINE_HOT friend constexpr auto operator<=>(const AdjacentIterator& x, const AdjacentIterator& y)
        requires std::ranges::random_access_range<Base> && std::three_way_comparable<It> {
            return x._current.back() <=> y._current.back();
        }

        SGCL_INLINE_HOT friend constexpr AdjacentIterator operator+(const AdjacentIterator& i, difference_type n) requires std::ranges::random_access_range<Base> {
            auto r = i;
            r += n;
            return r;
        }

        SGCL_INLINE_HOT friend constexpr AdjacentIterator operator+(difference_type n, const AdjacentIterator& i) requires std::ranges::random_access_range<Base> {
            return i + n;
        }

        SGCL_INLINE_HOT friend constexpr AdjacentIterator operator-(const AdjacentIterator& i, difference_type n) requires std::ranges::random_access_range<Base> {
            auto r = i;
            r -= n;
            return r;
        }

        SGCL_INLINE_HOT friend constexpr difference_type operator-(const AdjacentIterator& x, const AdjacentIterator& y) requires std::sized_sentinel_for<It, It> {
            return x._current.back() - y._current.back();
        }

        SGCL_INLINE_HOT friend constexpr auto iter_move(const AdjacentIterator& i)
        noexcept(noexcept(std::ranges::iter_move(std::declval<const It&>())) && std::is_nothrow_move_constructible_v<std::ranges::range_rvalue_reference_t<Base>>) {
            return i._moved(Indices());
        }

        SGCL_INLINE_HOT friend constexpr void iter_swap(const AdjacentIterator& l, const AdjacentIterator& r)
        noexcept(noexcept(std::ranges::iter_swap(std::declval<It>(), std::declval<It>())))
        requires std::indirectly_swappable<It> {
            for (size_t i = 0; i < N; ++i) {
                std::ranges::iter_swap(l._current[i], r._current[i]);
            }
        }

    private:
        template<size_t... I>
        SGCL_INLINE_HOT constexpr auto _deref(std::index_sequence<I...>) const {
            return typename RepeatTuple<std::ranges::range_reference_t<Base>, Indices>::Proxy(*_current[I]...);
        }

        template<size_t... I>
        SGCL_INLINE_HOT constexpr auto _subscript(difference_type n, std::index_sequence<I...>) const {
            return typename RepeatTuple<std::ranges::range_reference_t<Base>, Indices>::Proxy(_current[I][n]...);
        }

        template<size_t... I>
        SGCL_INLINE_HOT constexpr auto _moved(std::index_sequence<I...>) const {
            return typename RepeatTuple<std::ranges::range_rvalue_reference_t<Base>, Indices>::Proxy(std::ranges::iter_move(_current[I])...);
        }

        std::array<It, N> _current = std::array<It, N>();
    };

    template<class V, size_t N, bool Const>
    class AdjacentSentinel {
        template<class, size_t, bool>
        friend class AdjacentSentinel;

        template<std::ranges::forward_range W, size_t M>
        requires std::ranges::view<W> && (M > 0)
        friend class AdjacentView;

        using Base = MaybeConst<Const, V>;
        using End = std::ranges::sentinel_t<Base>;

        template<bool OtherConst>
        using IteratorOf = std::ranges::iterator_t<MaybeConst<OtherConst, V>>;

        constexpr explicit AdjacentSentinel(End end)
        : _end(std::move(end)) {
        }

    public:
        AdjacentSentinel() = default;

        constexpr AdjacentSentinel(AdjacentSentinel<V, N, !Const> i) requires Const && std::convertible_to<std::ranges::sentinel_t<V>, End>
        : _end(std::move(i._end)) {
        }

        template<bool OtherConst>
        requires std::sentinel_for<End, IteratorOf<OtherConst>>
        SGCL_INLINE_HOT friend constexpr bool operator==(const AdjacentIterator<V, N, OtherConst>& x, const AdjacentSentinel& y) {
            return x.current().back() == y._end;
        }

        template<bool OtherConst>
        requires std::sized_sentinel_for<End, IteratorOf<OtherConst>>
        SGCL_INLINE_HOT friend constexpr std::ranges::range_difference_t<MaybeConst<OtherConst, V>> operator-(const AdjacentIterator<V, N, OtherConst>& x, const AdjacentSentinel& y) {
            return x.current().back() - y._end;
        }

        template<bool OtherConst>
        requires std::sized_sentinel_for<End, IteratorOf<OtherConst>>
        SGCL_INLINE_HOT friend constexpr std::ranges::range_difference_t<MaybeConst<OtherConst, V>> operator-(const AdjacentSentinel& y, const AdjacentIterator<V, N, OtherConst>& x) {
            return y._end - x.current().back();
        }

    private:
        End _end = End();
    };

    template<std::ranges::forward_range V, size_t N>
    requires std::ranges::view<V> && (N > 0)
    class AdjacentView : public std::ranges::view_interface<AdjacentView<V, N>> {
    public:
        AdjacentView() requires std::default_initializable<V> = default;

        constexpr explicit AdjacentView(V base)
        : _base(std::move(base)) {
        }

        constexpr V base() const& requires std::copy_constructible<V> {
            return _base;
        }

        constexpr V base() && {
            return std::move(_base);
        }

        constexpr auto begin() requires (!SimpleView<V>) {
            return AdjacentIterator<V, N, false>(std::ranges::begin(_base), std::ranges::end(_base));
        }

        constexpr auto begin() const requires std::ranges::range<const V> {
            return AdjacentIterator<V, N, true>(std::ranges::begin(_base), std::ranges::end(_base));
        }

        constexpr auto end() requires (!SimpleView<V>) {
            if constexpr (std::ranges::common_range<V>) {
                return AdjacentIterator<V, N, false>(AdjacentAsSentinel(), std::ranges::begin(_base), std::ranges::end(_base));
            } else {
                return AdjacentSentinel<V, N, false>(std::ranges::end(_base));
            }
        }

        constexpr auto end() const requires std::ranges::range<const V> {
            if constexpr (std::ranges::common_range<const V>) {
                return AdjacentIterator<V, N, true>(AdjacentAsSentinel(), std::ranges::begin(_base), std::ranges::end(_base));
            } else {
                return AdjacentSentinel<V, N, true>(std::ranges::end(_base));
            }
        }

        // the size less N - 1, never below zero and never wrapped
        constexpr auto size() requires std::ranges::sized_range<V> {
            return _size(std::ranges::size(_base));
        }

        constexpr auto size() const requires std::ranges::sized_range<const V> {
            return _size(std::ranges::size(_base));
        }

    private:
        template<class ST>
        static constexpr ST _size(ST size) noexcept {
            using CT = std::common_type_t<ST, size_t>;
            auto sz = static_cast<CT>(size);
            sz -= std::min<CT>(sz, N - 1);
            return static_cast<ST>(sz);
        }

        V _base = V();
    };

    template<size_t N>
    struct AdjacentFn : RangeClosure<AdjacentFn<N>> {
        template<std::ranges::viewable_range R>
        requires (N == 0) || requires(R&& r) { AdjacentView<std::views::all_t<R>, N>(std::forward<R>(r)); }
        constexpr auto operator()(R&& r) const {
            if constexpr (N == 0) {
                return ((void)r, std::views::empty<std::tuple<>>);
            } else {
                return AdjacentView<std::views::all_t<R>, N>(std::forward<R>(r));
            }
        }
    };

    template<std::ranges::forward_range V, std::move_constructible F, size_t N>
    requires std::ranges::view<V> && (N > 0) && std::is_object_v<F>
          && RepeatTuple<std::ranges::range_reference_t<V>, std::make_index_sequence<N>>::template Invocable<F&>
          && CanReference<typename RepeatTuple<std::ranges::range_reference_t<V>, std::make_index_sequence<N>>::template Result<F&>>
    class AdjacentTransformView;

    template<class Category, class V, class F, size_t N, bool Const>
    struct AdjacentTransformCategory {
    };

    template<class V, class F, size_t N, bool Const>
    struct AdjacentTransformCategory<std::forward_iterator_tag, V, F, N, Const> {
        static auto _category() noexcept {
            using Base = MaybeConst<Const, V>;
            using Result = typename RepeatTuple<std::ranges::range_reference_t<Base>, std::make_index_sequence<N>>::template Result<MaybeConst<Const, F>&>;
            using C = typename std::iterator_traits<std::ranges::iterator_t<Base>>::iterator_category;
            if constexpr (!std::is_reference_v<Result>) {
                return std::input_iterator_tag();
            } else if constexpr (std::derived_from<C, std::random_access_iterator_tag>) {
                return std::random_access_iterator_tag();
            } else if constexpr (std::derived_from<C, std::bidirectional_iterator_tag>) {
                return std::bidirectional_iterator_tag();
            } else if constexpr (std::derived_from<C, std::forward_iterator_tag>) {
                return std::forward_iterator_tag();
            } else {
                return std::input_iterator_tag();
            }
        }

        using iterator_category = decltype(_category());
    };

    template<class V, class F, size_t N, bool Const>
    class AdjacentTransformIterator : public AdjacentTransformCategory<std::forward_iterator_tag, V, F, N, Const> {
        template<class, class, size_t, bool>
        friend class AdjacentTransformIterator;

        template<std::ranges::forward_range W, std::move_constructible G, size_t M>
        requires std::ranges::view<W> && (M > 0) && std::is_object_v<G>
              && RepeatTuple<std::ranges::range_reference_t<W>, std::make_index_sequence<M>>::template Invocable<G&>
              && CanReference<typename RepeatTuple<std::ranges::range_reference_t<W>, std::make_index_sequence<M>>::template Result<G&>>
        friend class AdjacentTransformView;

        using Parent = MaybeConst<Const, AdjacentTransformView<V, F, N>>;
        using Base = MaybeConst<Const, V>;
        using Inner = std::ranges::iterator_t<MaybeConst<Const, AdjacentView<V, N>>>;
        using Indices = std::make_index_sequence<N>;

        constexpr AdjacentTransformIterator(Parent& parent, Inner inner)
        : _parent(std::addressof(parent))
        , _inner(std::move(inner)) {
        }

    public:
        using iterator_concept = typename Inner::iterator_concept;
        using value_type = std::remove_cvref_t<typename RepeatTuple<std::ranges::range_reference_t<Base>, Indices>::template Result<MaybeConst<Const, F>&>>;
        using difference_type = std::ranges::range_difference_t<Base>;

        AdjacentTransformIterator() = default;

        constexpr AdjacentTransformIterator(AdjacentTransformIterator<V, F, N, !Const> i)
        requires Const && std::convertible_to<std::ranges::iterator_t<AdjacentView<V, N>>, Inner>
        : _parent(i._parent)
        , _inner(std::move(i._inner)) {
        }

        SGCL_INLINE_HOT constexpr const Inner& inner() const noexcept {
            return _inner;
        }

        SGCL_INLINE_HOT constexpr decltype(auto) operator*() const {
            return _apply(Indices());
        }

        SGCL_INLINE_HOT constexpr AdjacentTransformIterator& operator++() {
            ++_inner;
            return *this;
        }

        SGCL_INLINE_HOT constexpr AdjacentTransformIterator operator++(int) {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr AdjacentTransformIterator& operator--() requires std::ranges::bidirectional_range<Base> {
            --_inner;
            return *this;
        }

        SGCL_INLINE_HOT constexpr AdjacentTransformIterator operator--(int) requires std::ranges::bidirectional_range<Base> {
            auto tmp = *this;
            --*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr AdjacentTransformIterator& operator+=(difference_type x) requires std::ranges::random_access_range<Base> {
            _inner += x;
            return *this;
        }

        SGCL_INLINE_HOT constexpr AdjacentTransformIterator& operator-=(difference_type x) requires std::ranges::random_access_range<Base> {
            _inner -= x;
            return *this;
        }

        SGCL_INLINE_HOT constexpr decltype(auto) operator[](difference_type n) const requires std::ranges::random_access_range<Base> {
            return _apply_at(n, Indices());
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const AdjacentTransformIterator& x, const AdjacentTransformIterator& y) {
            return x._inner == y._inner;
        }

        SGCL_INLINE_HOT friend constexpr bool operator<(const AdjacentTransformIterator& x, const AdjacentTransformIterator& y) requires std::ranges::random_access_range<Base> {
            return x._inner < y._inner;
        }

        SGCL_INLINE_HOT friend constexpr bool operator>(const AdjacentTransformIterator& x, const AdjacentTransformIterator& y) requires std::ranges::random_access_range<Base> {
            return x._inner > y._inner;
        }

        SGCL_INLINE_HOT friend constexpr bool operator<=(const AdjacentTransformIterator& x, const AdjacentTransformIterator& y) requires std::ranges::random_access_range<Base> {
            return x._inner <= y._inner;
        }

        SGCL_INLINE_HOT friend constexpr bool operator>=(const AdjacentTransformIterator& x, const AdjacentTransformIterator& y) requires std::ranges::random_access_range<Base> {
            return x._inner >= y._inner;
        }

        SGCL_INLINE_HOT friend constexpr auto operator<=>(const AdjacentTransformIterator& x, const AdjacentTransformIterator& y)
        requires std::ranges::random_access_range<Base> && std::three_way_comparable<Inner> {
            return x._inner <=> y._inner;
        }

        SGCL_INLINE_HOT friend constexpr AdjacentTransformIterator operator+(const AdjacentTransformIterator& i, difference_type n) requires std::ranges::random_access_range<Base> {
            return AdjacentTransformIterator(*i._parent, i._inner + n);
        }

        SGCL_INLINE_HOT friend constexpr AdjacentTransformIterator operator+(difference_type n, const AdjacentTransformIterator& i) requires std::ranges::random_access_range<Base> {
            return AdjacentTransformIterator(*i._parent, i._inner + n);
        }

        SGCL_INLINE_HOT friend constexpr AdjacentTransformIterator operator-(const AdjacentTransformIterator& i, difference_type n) requires std::ranges::random_access_range<Base> {
            return AdjacentTransformIterator(*i._parent, i._inner - n);
        }

        SGCL_INLINE_HOT friend constexpr difference_type operator-(const AdjacentTransformIterator& x, const AdjacentTransformIterator& y) requires std::sized_sentinel_for<Inner, Inner> {
            return x._inner - y._inner;
        }

    private:
        template<size_t... I>
        SGCL_INLINE_HOT constexpr decltype(auto) _apply(std::index_sequence<I...>) const {
            return std::invoke(_parent->_function(), *_inner.current()[I]...);
        }

        template<size_t... I>
        SGCL_INLINE_HOT constexpr decltype(auto) _apply_at(difference_type n, std::index_sequence<I...>) const {
            return std::invoke(_parent->_function(), _inner.current()[I][n]...);
        }

        Parent* _parent = nullptr;
        Inner _inner = Inner();
    };

    template<class V, class F, size_t N, bool Const>
    class AdjacentTransformSentinel {
        template<class, class, size_t, bool>
        friend class AdjacentTransformSentinel;

        template<std::ranges::forward_range W, std::move_constructible G, size_t M>
        requires std::ranges::view<W> && (M > 0) && std::is_object_v<G>
              && RepeatTuple<std::ranges::range_reference_t<W>, std::make_index_sequence<M>>::template Invocable<G&>
              && CanReference<typename RepeatTuple<std::ranges::range_reference_t<W>, std::make_index_sequence<M>>::template Result<G&>>
        friend class AdjacentTransformView;

        using Inner = std::ranges::sentinel_t<MaybeConst<Const, AdjacentView<V, N>>>;

        template<bool OtherConst>
        using InnerIterator = std::ranges::iterator_t<MaybeConst<OtherConst, AdjacentView<V, N>>>;

        constexpr explicit AdjacentTransformSentinel(Inner inner)
        : _inner(std::move(inner)) {
        }

    public:
        AdjacentTransformSentinel() = default;

        constexpr AdjacentTransformSentinel(AdjacentTransformSentinel<V, F, N, !Const> i)
        requires Const && std::convertible_to<std::ranges::sentinel_t<AdjacentView<V, N>>, Inner>
        : _inner(std::move(i._inner)) {
        }

        template<bool OtherConst>
        requires std::sentinel_for<Inner, InnerIterator<OtherConst>>
        SGCL_INLINE_HOT friend constexpr bool operator==(const AdjacentTransformIterator<V, F, N, OtherConst>& x, const AdjacentTransformSentinel& y) {
            return x.inner() == y._inner;
        }

        template<bool OtherConst>
        requires std::sized_sentinel_for<Inner, InnerIterator<OtherConst>>
        SGCL_INLINE_HOT friend constexpr std::ranges::range_difference_t<MaybeConst<OtherConst, AdjacentView<V, N>>> operator-(const AdjacentTransformIterator<V, F, N, OtherConst>& x, const AdjacentTransformSentinel& y) {
            return x.inner() - y._inner;
        }

        template<bool OtherConst>
        requires std::sized_sentinel_for<Inner, InnerIterator<OtherConst>>
        SGCL_INLINE_HOT friend constexpr std::ranges::range_difference_t<MaybeConst<OtherConst, AdjacentView<V, N>>> operator-(const AdjacentTransformSentinel& y, const AdjacentTransformIterator<V, F, N, OtherConst>& x) {
            return y._inner - x.inner();
        }

    private:
        Inner _inner = Inner();
    };

    template<std::ranges::forward_range V, std::move_constructible F, size_t N>
    requires std::ranges::view<V> && (N > 0) && std::is_object_v<F>
          && RepeatTuple<std::ranges::range_reference_t<V>, std::make_index_sequence<N>>::template Invocable<F&>
          && CanReference<typename RepeatTuple<std::ranges::range_reference_t<V>, std::make_index_sequence<N>>::template Result<F&>>
    class AdjacentTransformView : public std::ranges::view_interface<AdjacentTransformView<V, F, N>> {
        template<class, class, size_t, bool>
        friend class AdjacentTransformIterator;

        using InnerView = AdjacentView<V, N>;

        template<bool Const>
        static constexpr bool ConstInvocable = RepeatTuple<std::ranges::range_reference_t<const V>, std::make_index_sequence<N>>::template Invocable<const F&>;

    public:
        AdjacentTransformView() = default;

        constexpr explicit AdjacentTransformView(V base, F function)
        : _fn(std::in_place, std::move(function))
        , _inner(std::move(base)) {
        }

        constexpr V base() const& requires std::copy_constructible<V> {
            return _inner.base();
        }

        constexpr V base() && {
            return std::move(_inner).base();
        }

        constexpr auto begin() {
            return AdjacentTransformIterator<V, F, N, false>(*this, _inner.begin());
        }

        constexpr auto begin() const requires std::ranges::range<const InnerView> && ConstInvocable<true> {
            return AdjacentTransformIterator<V, F, N, true>(*this, _inner.begin());
        }

        constexpr auto end() {
            if constexpr (std::ranges::common_range<InnerView>) {
                return AdjacentTransformIterator<V, F, N, false>(*this, _inner.end());
            } else {
                return AdjacentTransformSentinel<V, F, N, false>(_inner.end());
            }
        }

        constexpr auto end() const requires std::ranges::range<const InnerView> && ConstInvocable<true> {
            if constexpr (std::ranges::common_range<const InnerView>) {
                return AdjacentTransformIterator<V, F, N, true>(*this, _inner.end());
            } else {
                return AdjacentTransformSentinel<V, F, N, true>(_inner.end());
            }
        }

        constexpr auto size() requires std::ranges::sized_range<InnerView> {
            return _inner.size();
        }

        constexpr auto size() const requires std::ranges::sized_range<const InnerView> {
            return _inner.size();
        }

    private:
        constexpr F& _function() noexcept {
            return *_fn;
        }

        constexpr const F& _function() const noexcept {
            return *_fn;
        }

        MovableBox<F> _fn;
        InnerView _inner;
    };

    template<size_t N>
    struct AdjacentTransformFn {
        template<std::ranges::viewable_range R, class F>
        requires (N == 0) || requires(R&& r, F&& f) { AdjacentTransformView<std::views::all_t<R>, std::decay_t<F>, N>(std::forward<R>(r), std::forward<F>(f)); }
        constexpr auto operator()(R&& r, F&& f) const {
            if constexpr (N == 0) {
                using FD = std::decay_t<F>;
                return ((void)r, (void)f, std::views::empty<std::decay_t<std::invoke_result_t<FD&>>>);
            } else {
                return AdjacentTransformView<std::views::all_t<R>, std::decay_t<F>, N>(std::forward<R>(r), std::forward<F>(f));
            }
        }

        template<class F>
        constexpr auto operator()(F&& f) const {
            return bind_closure<AdjacentTransformFn>(std::forward<F>(f));
        }
    };
}

template<class V, size_t N>
inline constexpr bool std::ranges::enable_borrowed_range<sgcl::detail::AdjacentView<V, N>> = std::ranges::enable_borrowed_range<V>;
#endif
