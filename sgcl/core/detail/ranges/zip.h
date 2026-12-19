//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// views::zip and views::zip_transform, the library's own (C++23
// [range.zip], [range.zip.transform], P2321R2): the elements of several
// ranges side by side, as long as the shortest
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/ranges/base.h>
#include <sgcl/core/detail/ranges/zip_reference.h>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <tuple>
#include <type_traits>
#include <utility>

#if !SGCL_RANGES_STD_ZIP
namespace sgcl::inline v1::detail {
    template<class... Rs>
    concept ZipIsCommon = (sizeof...(Rs) == 1 && (std::ranges::common_range<Rs> && ...))
        || (!(std::ranges::bidirectional_range<Rs> && ...) && (std::ranges::common_range<Rs> && ...))
        || ((std::ranges::random_access_range<Rs> && ...) && (std::ranges::sized_range<Rs> && ...));

    template<bool Const, class... Vs>
    concept ZipAllRandomAccess = (std::ranges::random_access_range<MaybeConst<Const, Vs>> && ...);

    template<bool Const, class... Vs>
    concept ZipAllBidirectional = (std::ranges::bidirectional_range<MaybeConst<Const, Vs>> && ...);

    template<bool Const, class... Vs>
    concept ZipAllForward = (std::ranges::forward_range<MaybeConst<Const, Vs>> && ...);

    // Whether any element of two tuples compares equal: every pair is
    // compared, none skipped (DESIGN 528, open question 1), so a lazy
    // single-pass range is asked at each step whatever its place
    template<class A, class B, size_t... I>
    SGCL_INLINE_HOT constexpr bool any_equal(const A& a, const B& b, std::index_sequence<I...>) {
        return (bool(std::get<I>(a) == std::get<I>(b)) | ...);
    }

    // The difference of two tuples of iterators (or of iterators and
    // sentinels) of the least absolute value
    template<class D, class A, class B, size_t... I>
    constexpr D least_distance(const A& a, const B& b, std::index_sequence<I...>) {
        D best = 0;
        bool first = true;
        auto take = [&](D d) {
            if (first || (d < 0 ? -d : d) < (best < 0 ? -best : best)) {
                best = d;
            }
            first = false;
        };
        (take(D(std::get<I>(a) - std::get<I>(b))), ...);
        return best;
    }

    template<std::ranges::input_range... Vs>
    requires (std::ranges::view<Vs> && ...) && (sizeof...(Vs) > 0)
    class ZipView;

    // iterator_category (input) exactly when every range is forward
    template<bool Const, class... Vs>
    class ZipIterator : public InputCategoryIf<ZipAllForward<Const, Vs...>> {
        template<bool, class...>
        friend class ZipIterator;

        template<std::ranges::input_range... Ws>
        requires (std::ranges::view<Ws> && ...) && (sizeof...(Ws) > 0)
        friend class ZipView;

        using Current = std::tuple<std::ranges::iterator_t<MaybeConst<Const, Vs>>...>;
        using Indices = std::index_sequence_for<Vs...>;

        static auto _concept() noexcept {
            if constexpr (ZipAllRandomAccess<Const, Vs...>) {
                return std::random_access_iterator_tag();
            } else if constexpr (ZipAllBidirectional<Const, Vs...>) {
                return std::bidirectional_iterator_tag();
            } else if constexpr (ZipAllForward<Const, Vs...>) {
                return std::forward_iterator_tag();
            } else {
                return std::input_iterator_tag();
            }
        }

        constexpr explicit ZipIterator(Current current)
        : _current(std::move(current)) {
        }

    public:
        using iterator_concept = decltype(_concept());
        using value_type = std::tuple<std::ranges::range_value_t<MaybeConst<Const, Vs>>...>;
        using difference_type = std::common_type_t<std::ranges::range_difference_t<MaybeConst<Const, Vs>>...>;

        ZipIterator() = default;

        constexpr ZipIterator(ZipIterator<!Const, Vs...> i)
        requires Const && (std::convertible_to<std::ranges::iterator_t<Vs>, std::ranges::iterator_t<const Vs>> && ...)
        : _current(std::move(i._current)) {
        }

        // The iterators of the ranges (zip_transform's access)
        SGCL_INLINE_HOT constexpr const Current& current() const noexcept {
            return _current;
        }

        SGCL_INLINE_HOT constexpr auto operator*() const {
            return std::apply([](const auto&... it) {
                return ZipReference<std::ranges::range_reference_t<MaybeConst<Const, Vs>>...>(*it...);
            }, _current);
        }

        SGCL_INLINE_HOT constexpr ZipIterator& operator++() {
            tuple_for_each([](auto& it) { ++it; }, _current);
            return *this;
        }

        SGCL_INLINE_HOT constexpr void operator++(int) {
            ++*this;
        }

        SGCL_INLINE_HOT constexpr ZipIterator operator++(int) requires ZipAllForward<Const, Vs...> {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr ZipIterator& operator--() requires ZipAllBidirectional<Const, Vs...> {
            tuple_for_each([](auto& it) { --it; }, _current);
            return *this;
        }

        SGCL_INLINE_HOT constexpr ZipIterator operator--(int) requires ZipAllBidirectional<Const, Vs...> {
            auto tmp = *this;
            --*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr ZipIterator& operator+=(difference_type x) requires ZipAllRandomAccess<Const, Vs...> {
            tuple_for_each([&]<class I>(I& it) { it += std::iter_difference_t<I>(x); }, _current);
            return *this;
        }

        SGCL_INLINE_HOT constexpr ZipIterator& operator-=(difference_type x) requires ZipAllRandomAccess<Const, Vs...> {
            tuple_for_each([&]<class I>(I& it) { it -= std::iter_difference_t<I>(x); }, _current);
            return *this;
        }

        SGCL_INLINE_HOT constexpr auto operator[](difference_type n) const requires ZipAllRandomAccess<Const, Vs...> {
            return std::apply([&]<class... I>(const I&... it) {
                return ZipReference<std::ranges::range_reference_t<MaybeConst<Const, Vs>>...>(it[std::iter_difference_t<I>(n)]...);
            }, _current);
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const ZipIterator& x, const ZipIterator& y)
        requires (std::equality_comparable<std::ranges::iterator_t<MaybeConst<Const, Vs>>> && ...) {
            if constexpr (ZipAllBidirectional<Const, Vs...>) {
                return x._current == y._current;
            } else {
                return any_equal(x._current, y._current, Indices());
            }
        }

        SGCL_INLINE_HOT friend constexpr auto operator<=>(const ZipIterator& x, const ZipIterator& y) requires ZipAllRandomAccess<Const, Vs...> {
            return x._current <=> y._current;
        }

        SGCL_INLINE_HOT friend constexpr ZipIterator operator+(const ZipIterator& i, difference_type n) requires ZipAllRandomAccess<Const, Vs...> {
            auto r = i;
            r += n;
            return r;
        }

        SGCL_INLINE_HOT friend constexpr ZipIterator operator+(difference_type n, const ZipIterator& i) requires ZipAllRandomAccess<Const, Vs...> {
            return i + n;
        }

        SGCL_INLINE_HOT friend constexpr ZipIterator operator-(const ZipIterator& i, difference_type n) requires ZipAllRandomAccess<Const, Vs...> {
            auto r = i;
            r -= n;
            return r;
        }

        SGCL_INLINE_HOT friend constexpr difference_type operator-(const ZipIterator& x, const ZipIterator& y)
        requires (std::sized_sentinel_for<std::ranges::iterator_t<MaybeConst<Const, Vs>>, std::ranges::iterator_t<MaybeConst<Const, Vs>>> && ...) {
            return least_distance<difference_type>(x._current, y._current, Indices());
        }

        SGCL_INLINE_HOT friend constexpr auto iter_move(const ZipIterator& i)
        noexcept((noexcept(std::ranges::iter_move(std::declval<const std::ranges::iterator_t<MaybeConst<Const, Vs>>&>())) && ...)
              && (std::is_nothrow_move_constructible_v<std::ranges::range_rvalue_reference_t<MaybeConst<Const, Vs>>> && ...)) {
            return std::apply([](const auto&... it) {
                return ZipReference<std::ranges::range_rvalue_reference_t<MaybeConst<Const, Vs>>...>(std::ranges::iter_move(it)...);
            }, i._current);
        }

        SGCL_INLINE_HOT friend constexpr void iter_swap(const ZipIterator& l, const ZipIterator& r)
        noexcept((noexcept(std::ranges::iter_swap(std::declval<const std::ranges::iterator_t<MaybeConst<Const, Vs>>&>(), std::declval<const std::ranges::iterator_t<MaybeConst<Const, Vs>>&>())) && ...))
        requires (std::indirectly_swappable<std::ranges::iterator_t<MaybeConst<Const, Vs>>> && ...) {
            [&]<size_t... I>(std::index_sequence<I...>) {
                (std::ranges::iter_swap(std::get<I>(l._current), std::get<I>(r._current)), ...);
            }(Indices());
        }

    private:
        Current _current;
    };

    template<bool Const, class... Vs>
    class ZipSentinel {
        template<bool, class...>
        friend class ZipSentinel;

        template<std::ranges::input_range... Ws>
        requires (std::ranges::view<Ws> && ...) && (sizeof...(Ws) > 0)
        friend class ZipView;

        using End = std::tuple<std::ranges::sentinel_t<MaybeConst<Const, Vs>>...>;
        using Indices = std::index_sequence_for<Vs...>;

        constexpr explicit ZipSentinel(End end)
        : _end(std::move(end)) {
        }

        template<bool OtherConst>
        static constexpr bool Reaches = (std::sentinel_for<std::ranges::sentinel_t<MaybeConst<Const, Vs>>, std::ranges::iterator_t<MaybeConst<OtherConst, Vs>>> && ...);

        template<bool OtherConst>
        static constexpr bool Measures = (std::sized_sentinel_for<std::ranges::sentinel_t<MaybeConst<Const, Vs>>, std::ranges::iterator_t<MaybeConst<OtherConst, Vs>>> && ...);

        template<bool OtherConst>
        using Difference = std::common_type_t<std::ranges::range_difference_t<MaybeConst<OtherConst, Vs>>...>;

    public:
        ZipSentinel() = default;

        constexpr ZipSentinel(ZipSentinel<!Const, Vs...> i)
        requires Const && (std::convertible_to<std::ranges::sentinel_t<Vs>, std::ranges::sentinel_t<const Vs>> && ...)
        : _end(std::move(i._end)) {
        }

        template<bool OtherConst>
        requires Reaches<OtherConst>
        SGCL_INLINE_HOT friend constexpr bool operator==(const ZipIterator<OtherConst, Vs...>& x, const ZipSentinel& y) {
            return any_equal(x.current(), y._end, Indices());
        }

        template<bool OtherConst>
        requires Measures<OtherConst>
        SGCL_INLINE_HOT friend constexpr Difference<OtherConst> operator-(const ZipIterator<OtherConst, Vs...>& x, const ZipSentinel& y) {
            return least_distance<Difference<OtherConst>>(x.current(), y._end, Indices());
        }

        template<bool OtherConst>
        requires Measures<OtherConst>
        SGCL_INLINE_HOT friend constexpr Difference<OtherConst> operator-(const ZipSentinel& y, const ZipIterator<OtherConst, Vs...>& x) {
            return -(x - y);
        }

    private:
        End _end;
    };

    template<std::ranges::input_range... Vs>
    requires (std::ranges::view<Vs> && ...) && (sizeof...(Vs) > 0)
    class ZipView : public std::ranges::view_interface<ZipView<Vs...>> {
    public:
        ZipView() = default;

        constexpr explicit ZipView(Vs... views)
        : _views(std::move(views)...) {
        }

        constexpr auto begin() requires (!(SimpleView<Vs> && ...)) {
            return Iterator<false>(tuple_transform(std::ranges::begin, _views));
        }

        constexpr auto begin() const requires (std::ranges::range<const Vs> && ...) {
            return Iterator<true>(tuple_transform(std::ranges::begin, _views));
        }

        constexpr auto end() requires (!(SimpleView<Vs> && ...)) {
            return _end<false>(*this);
        }

        constexpr auto end() const requires (std::ranges::range<const Vs> && ...) {
            return _end<true>(*this);
        }

        constexpr auto size() requires (std::ranges::sized_range<Vs> && ...) {
            return _size(_views);
        }

        constexpr auto size() const requires (std::ranges::sized_range<const Vs> && ...) {
            return _size(_views);
        }

    private:
        template<bool Const>
        using Iterator = ZipIterator<Const, Vs...>;

        template<bool Const, class Self>
        static constexpr auto _end(Self& self) {
            if constexpr (!ZipIsCommon<MaybeConst<Const, Vs>...>) {
                return ZipSentinel<Const, Vs...>(tuple_transform(std::ranges::end, self._views));
            } else if constexpr ((std::ranges::random_access_range<MaybeConst<Const, Vs>> && ...)) {
                return self.begin() + std::iter_difference_t<Iterator<Const>>(self.size());
            } else {
                return Iterator<Const>(tuple_transform(std::ranges::end, self._views));
            }
        }

        template<class Views>
        static constexpr auto _size(Views& views) {
            return std::apply([](auto... sizes) {
                using CT = std::make_unsigned_t<std::common_type_t<decltype(sizes)...>>;
                return std::ranges::min({CT(sizes)...});
            }, tuple_transform(std::ranges::size, views));
        }

        std::tuple<Vs...> _views;
    };

    template<class... Rs>
    ZipView(Rs&&...) -> ZipView<std::views::all_t<Rs>...>;

    struct ZipFn {
        constexpr auto operator()() const noexcept {
            return std::views::empty<std::tuple<>>;
        }

        template<std::ranges::viewable_range... Rs>
        requires (sizeof...(Rs) > 0) && requires(Rs&&... rs) { ZipView<std::views::all_t<Rs>...>(std::forward<Rs>(rs)...); }
        constexpr auto operator()(Rs&&... rs) const {
            return ZipView<std::views::all_t<Rs>...>(std::forward<Rs>(rs)...);
        }
    };

    // zip_transform: f of the elements side by side
    template<std::move_constructible F, std::ranges::input_range... Vs>
    requires (std::ranges::view<Vs> && ...) && (sizeof...(Vs) > 0) && std::is_object_v<F>
          && std::regular_invocable<F&, std::ranges::range_reference_t<Vs>...>
          && CanReference<std::invoke_result_t<F&, std::ranges::range_reference_t<Vs>...>>
    class ZipTransformView;

    template<class Category, bool Const, class F, class... Vs>
    struct ZipTransformCategory {
    };

    template<bool Const, class F, class... Vs>
    struct ZipTransformCategory<std::forward_iterator_tag, Const, F, Vs...> {
        static auto _category() noexcept {
            using Result = std::invoke_result_t<MaybeConst<Const, F>&, std::ranges::range_reference_t<MaybeConst<Const, Vs>>...>;
            if constexpr (!std::is_reference_v<Result>) {
                return std::input_iterator_tag();
            } else if constexpr ((std::derived_from<typename std::iterator_traits<std::ranges::iterator_t<MaybeConst<Const, Vs>>>::iterator_category, std::random_access_iterator_tag> && ...)) {
                return std::random_access_iterator_tag();
            } else if constexpr ((std::derived_from<typename std::iterator_traits<std::ranges::iterator_t<MaybeConst<Const, Vs>>>::iterator_category, std::bidirectional_iterator_tag> && ...)) {
                return std::bidirectional_iterator_tag();
            } else if constexpr ((std::derived_from<typename std::iterator_traits<std::ranges::iterator_t<MaybeConst<Const, Vs>>>::iterator_category, std::forward_iterator_tag> && ...)) {
                return std::forward_iterator_tag();
            } else {
                return std::input_iterator_tag();
            }
        }

        using iterator_category = decltype(_category());
    };

    template<bool Const, class F, class... Vs>
    using ZipTransformCategoryOf = ZipTransformCategory<std::conditional_t<std::ranges::forward_range<MaybeConst<Const, ZipView<Vs...>>>, std::forward_iterator_tag, void>, Const, F, Vs...>;

    template<bool Const, class F, class... Vs>
    class ZipTransformIterator : public ZipTransformCategoryOf<Const, F, Vs...> {
        template<bool, class, class...>
        friend class ZipTransformIterator;

        template<std::move_constructible G, std::ranges::input_range... Ws>
        requires (std::ranges::view<Ws> && ...) && (sizeof...(Ws) > 0) && std::is_object_v<G>
              && std::regular_invocable<G&, std::ranges::range_reference_t<Ws>...>
              && CanReference<std::invoke_result_t<G&, std::ranges::range_reference_t<Ws>...>>
        friend class ZipTransformView;

        using Parent = MaybeConst<Const, ZipTransformView<F, Vs...>>;
        using Base = MaybeConst<Const, ZipView<Vs...>>;
        using Inner = std::ranges::iterator_t<Base>;

        constexpr ZipTransformIterator(Parent& parent, Inner inner)
        : _parent(std::addressof(parent))
        , _inner(std::move(inner)) {
        }

    public:
        using iterator_concept = typename Inner::iterator_concept;
        using value_type = std::remove_cvref_t<std::invoke_result_t<MaybeConst<Const, F>&, std::ranges::range_reference_t<MaybeConst<Const, Vs>>...>>;
        using difference_type = std::ranges::range_difference_t<Base>;

        ZipTransformIterator() = default;

        constexpr ZipTransformIterator(ZipTransformIterator<!Const, F, Vs...> i)
        requires Const && std::convertible_to<std::ranges::iterator_t<ZipView<Vs...>>, Inner>
        : _parent(i._parent)
        , _inner(std::move(i._inner)) {
        }

        // The inner zip's iterator (the sentinel's comparisons)
        SGCL_INLINE_HOT constexpr const Inner& inner() const noexcept {
            return _inner;
        }

        SGCL_INLINE_HOT constexpr decltype(auto) operator*() const {
            return std::apply([&](const auto&... it) -> decltype(auto) {
                return std::invoke(_parent->_function(), *it...);
            }, _inner.current());
        }

        SGCL_INLINE_HOT constexpr ZipTransformIterator& operator++() {
            ++_inner;
            return *this;
        }

        SGCL_INLINE_HOT constexpr void operator++(int) {
            ++*this;
        }

        SGCL_INLINE_HOT constexpr ZipTransformIterator operator++(int) requires std::ranges::forward_range<Base> {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr ZipTransformIterator& operator--() requires std::ranges::bidirectional_range<Base> {
            --_inner;
            return *this;
        }

        SGCL_INLINE_HOT constexpr ZipTransformIterator operator--(int) requires std::ranges::bidirectional_range<Base> {
            auto tmp = *this;
            --*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr ZipTransformIterator& operator+=(difference_type x) requires std::ranges::random_access_range<Base> {
            _inner += x;
            return *this;
        }

        SGCL_INLINE_HOT constexpr ZipTransformIterator& operator-=(difference_type x) requires std::ranges::random_access_range<Base> {
            _inner -= x;
            return *this;
        }

        SGCL_INLINE_HOT constexpr decltype(auto) operator[](difference_type n) const requires std::ranges::random_access_range<Base> {
            return std::apply([&]<class... I>(const I&... it) -> decltype(auto) {
                return std::invoke(_parent->_function(), it[std::iter_difference_t<I>(n)]...);
            }, _inner.current());
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const ZipTransformIterator& x, const ZipTransformIterator& y) requires std::equality_comparable<Inner> {
            return x._inner == y._inner;
        }

        SGCL_INLINE_HOT friend constexpr auto operator<=>(const ZipTransformIterator& x, const ZipTransformIterator& y) requires std::ranges::random_access_range<Base> {
            return x._inner <=> y._inner;
        }

        SGCL_INLINE_HOT friend constexpr ZipTransformIterator operator+(const ZipTransformIterator& i, difference_type n) requires std::ranges::random_access_range<Base> {
            return ZipTransformIterator(*i._parent, i._inner + n);
        }

        SGCL_INLINE_HOT friend constexpr ZipTransformIterator operator+(difference_type n, const ZipTransformIterator& i) requires std::ranges::random_access_range<Base> {
            return ZipTransformIterator(*i._parent, i._inner + n);
        }

        SGCL_INLINE_HOT friend constexpr ZipTransformIterator operator-(const ZipTransformIterator& i, difference_type n) requires std::ranges::random_access_range<Base> {
            return ZipTransformIterator(*i._parent, i._inner - n);
        }

        SGCL_INLINE_HOT friend constexpr difference_type operator-(const ZipTransformIterator& x, const ZipTransformIterator& y) requires std::sized_sentinel_for<Inner, Inner> {
            return x._inner - y._inner;
        }

    private:
        Parent* _parent = nullptr;
        Inner _inner = Inner();
    };

    template<bool Const, class F, class... Vs>
    class ZipTransformSentinel {
        template<bool, class, class...>
        friend class ZipTransformSentinel;

        template<std::move_constructible G, std::ranges::input_range... Ws>
        requires (std::ranges::view<Ws> && ...) && (sizeof...(Ws) > 0) && std::is_object_v<G>
              && std::regular_invocable<G&, std::ranges::range_reference_t<Ws>...>
              && CanReference<std::invoke_result_t<G&, std::ranges::range_reference_t<Ws>...>>
        friend class ZipTransformView;

        using Inner = std::ranges::sentinel_t<MaybeConst<Const, ZipView<Vs...>>>;

        template<bool OtherConst>
        using InnerIterator = std::ranges::iterator_t<MaybeConst<OtherConst, ZipView<Vs...>>>;

        constexpr explicit ZipTransformSentinel(Inner inner)
        : _inner(std::move(inner)) {
        }

    public:
        ZipTransformSentinel() = default;

        constexpr ZipTransformSentinel(ZipTransformSentinel<!Const, F, Vs...> i)
        requires Const && std::convertible_to<std::ranges::sentinel_t<ZipView<Vs...>>, Inner>
        : _inner(std::move(i._inner)) {
        }

        template<bool OtherConst>
        requires std::sentinel_for<Inner, InnerIterator<OtherConst>>
        SGCL_INLINE_HOT friend constexpr bool operator==(const ZipTransformIterator<OtherConst, F, Vs...>& x, const ZipTransformSentinel& y) {
            return x.inner() == y._inner;
        }

        template<bool OtherConst>
        requires std::sized_sentinel_for<Inner, InnerIterator<OtherConst>>
        SGCL_INLINE_HOT friend constexpr std::ranges::range_difference_t<MaybeConst<OtherConst, ZipView<Vs...>>> operator-(const ZipTransformIterator<OtherConst, F, Vs...>& x, const ZipTransformSentinel& y) {
            return x.inner() - y._inner;
        }

        template<bool OtherConst>
        requires std::sized_sentinel_for<Inner, InnerIterator<OtherConst>>
        SGCL_INLINE_HOT friend constexpr std::ranges::range_difference_t<MaybeConst<OtherConst, ZipView<Vs...>>> operator-(const ZipTransformSentinel& y, const ZipTransformIterator<OtherConst, F, Vs...>& x) {
            return y._inner - x.inner();
        }

    private:
        Inner _inner = Inner();
    };

    template<std::move_constructible F, std::ranges::input_range... Vs>
    requires (std::ranges::view<Vs> && ...) && (sizeof...(Vs) > 0) && std::is_object_v<F>
          && std::regular_invocable<F&, std::ranges::range_reference_t<Vs>...>
          && CanReference<std::invoke_result_t<F&, std::ranges::range_reference_t<Vs>...>>
    class ZipTransformView : public std::ranges::view_interface<ZipTransformView<F, Vs...>> {
        template<bool, class, class...>
        friend class ZipTransformIterator;

        using InnerView = ZipView<Vs...>;

    public:
        ZipTransformView() = default;

        constexpr explicit ZipTransformView(F function, Vs... views)
        : _fn(std::in_place, std::move(function))
        , _zip(std::move(views)...) {
        }

        constexpr auto begin() {
            return ZipTransformIterator<false, F, Vs...>(*this, _zip.begin());
        }

        constexpr auto begin() const requires std::ranges::range<const InnerView> && std::regular_invocable<const F&, std::ranges::range_reference_t<const Vs>...> {
            return ZipTransformIterator<true, F, Vs...>(*this, _zip.begin());
        }

        constexpr auto end() {
            if constexpr (std::ranges::common_range<InnerView>) {
                return ZipTransformIterator<false, F, Vs...>(*this, _zip.end());
            } else {
                return ZipTransformSentinel<false, F, Vs...>(_zip.end());
            }
        }

        constexpr auto end() const requires std::ranges::range<const InnerView> && std::regular_invocable<const F&, std::ranges::range_reference_t<const Vs>...> {
            if constexpr (std::ranges::common_range<const InnerView>) {
                return ZipTransformIterator<true, F, Vs...>(*this, _zip.end());
            } else {
                return ZipTransformSentinel<true, F, Vs...>(_zip.end());
            }
        }

        constexpr auto size() requires std::ranges::sized_range<InnerView> {
            return _zip.size();
        }

        constexpr auto size() const requires std::ranges::sized_range<const InnerView> {
            return _zip.size();
        }

    private:
        constexpr F& _function() noexcept {
            return *_fn;
        }

        constexpr const F& _function() const noexcept {
            return *_fn;
        }

        MovableBox<F> _fn;
        InnerView _zip;
    };

    template<class F, class... Rs>
    ZipTransformView(F, Rs&&...) -> ZipTransformView<F, std::views::all_t<Rs>...>;

    struct ZipTransformFn {
        template<class F>
        requires std::move_constructible<std::decay_t<F>> && std::regular_invocable<std::decay_t<F>&>
              && std::is_object_v<std::decay_t<std::invoke_result_t<std::decay_t<F>&>>>
        constexpr auto operator()(F&& f) const {
            using FD = std::decay_t<F>;
            (void)f;
            return std::views::empty<std::decay_t<std::invoke_result_t<FD&>>>;
        }

        template<class F, std::ranges::viewable_range... Rs>
        requires (sizeof...(Rs) > 0) && requires(F&& f, Rs&&... rs) { ZipTransformView(std::forward<F>(f), std::forward<Rs>(rs)...); }
        constexpr auto operator()(F&& f, Rs&&... rs) const {
            return ZipTransformView(std::forward<F>(f), std::forward<Rs>(rs)...);
        }
    };
}

template<class... Vs>
inline constexpr bool std::ranges::enable_borrowed_range<sgcl::detail::ZipView<Vs...>> = (std::ranges::enable_borrowed_range<Vs> && ...);
#endif
