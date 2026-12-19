//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// views::cartesian_product, the library's own (C++23 [range.cartesian],
// P2374R4, P2540R1): every tuple of one element of each range, the last
// range turning fastest
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/ranges/base.h>
#include <sgcl/core/detail/ranges/zip_reference.h>

#include <cassert>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <tuple>
#include <type_traits>
#include <utility>

#if !SGCL_RANGES_STD_CARTESIAN_PRODUCT
namespace sgcl::inline v1::detail {
    template<bool Const, class First, class... Vs>
    concept CartesianIsRandomAccess = (std::ranges::random_access_range<MaybeConst<Const, First>> && ...
        && (std::ranges::random_access_range<MaybeConst<Const, Vs>> && std::ranges::sized_range<MaybeConst<Const, Vs>>));

    template<class R>
    concept CartesianCommonArg = std::ranges::common_range<R> || (std::ranges::sized_range<R> && std::ranges::random_access_range<R>);

    template<bool Const, class First, class... Vs>
    concept CartesianIsBidirectional = (std::ranges::bidirectional_range<MaybeConst<Const, First>> && ...
        && (std::ranges::bidirectional_range<MaybeConst<Const, Vs>> && CartesianCommonArg<MaybeConst<Const, Vs>>));

    template<class First, class... Vs>
    concept CartesianIsCommon = CartesianCommonArg<First>;

    template<class... Vs>
    concept CartesianIsSized = (std::ranges::sized_range<Vs> && ...);

    template<bool Const, template<class> class FirstSent, class First, class... Vs>
    concept CartesianIsSizedSentinel = (std::sized_sentinel_for<FirstSent<MaybeConst<Const, First>>, std::ranges::iterator_t<MaybeConst<Const, First>>> && ...
        && (std::ranges::sized_range<MaybeConst<Const, Vs>> && std::sized_sentinel_for<std::ranges::iterator_t<MaybeConst<Const, Vs>>, std::ranges::iterator_t<MaybeConst<Const, Vs>>>));

    template<CartesianCommonArg R>
    SGCL_INLINE_HOT constexpr auto cartesian_common_arg_end(R& r) {
        if constexpr (std::ranges::common_range<R>) {
            return std::ranges::end(r);
        } else {
            return std::ranges::begin(r) + std::ranges::distance(r);
        }
    }

    template<std::ranges::input_range First, std::ranges::forward_range... Vs>
    requires (std::ranges::view<First> && ... && std::ranges::view<Vs>)
    class CartesianProductView;

    template<bool Const, class First, class... Vs>
    class CartesianProductIterator {
        template<bool, class, class...>
        friend class CartesianProductIterator;

        template<std::ranges::input_range F, std::ranges::forward_range... Ws>
        requires (std::ranges::view<F> && ... && std::ranges::view<Ws>)
        friend class CartesianProductView;

        using Parent = MaybeConst<Const, CartesianProductView<First, Vs...>>;
        using Current = std::tuple<std::ranges::iterator_t<MaybeConst<Const, First>>, std::ranges::iterator_t<MaybeConst<Const, Vs>>...>;
        static constexpr size_t Last = sizeof...(Vs);
        using Indices = std::make_index_sequence<sizeof...(Vs) + 1>;

        static auto _concept() noexcept {
            if constexpr (CartesianIsRandomAccess<Const, First, Vs...>) {
                return std::random_access_iterator_tag();
            } else if constexpr (CartesianIsBidirectional<Const, First, Vs...>) {
                return std::bidirectional_iterator_tag();
            } else if constexpr (std::ranges::forward_range<MaybeConst<Const, First>>) {
                return std::forward_iterator_tag();
            } else {
                return std::input_iterator_tag();
            }
        }

        constexpr CartesianProductIterator(Parent& parent, Current current)
        : _parent(std::addressof(parent))
        , _current(std::move(current)) {
        }

    public:
        using iterator_category = std::input_iterator_tag;
        using iterator_concept = decltype(_concept());
        using value_type = std::tuple<std::ranges::range_value_t<MaybeConst<Const, First>>, std::ranges::range_value_t<MaybeConst<Const, Vs>>...>;
        using reference = ZipReference<std::ranges::range_reference_t<MaybeConst<Const, First>>, std::ranges::range_reference_t<MaybeConst<Const, Vs>>...>;
        using difference_type = std::common_type_t<std::ptrdiff_t, std::ranges::range_difference_t<MaybeConst<Const, First>>, std::ranges::range_difference_t<MaybeConst<Const, Vs>>...>;

        CartesianProductIterator() = default;

        constexpr CartesianProductIterator(CartesianProductIterator<!Const, First, Vs...> i)
        requires Const && (std::convertible_to<std::ranges::iterator_t<First>, std::ranges::iterator_t<const First>> && ...
                           && std::convertible_to<std::ranges::iterator_t<Vs>, std::ranges::iterator_t<const Vs>>)
        : _parent(i._parent)
        , _current(std::move(i._current)) {
        }

        SGCL_INLINE_HOT constexpr reference operator*() const {
            return std::apply([](const auto&... it) { return reference(*it...); }, _current);
        }

        SGCL_INLINE_HOT constexpr CartesianProductIterator& operator++() {
            _next<Last>();
            return *this;
        }

        SGCL_INLINE_HOT constexpr void operator++(int) {
            ++*this;
        }

        SGCL_INLINE_HOT constexpr CartesianProductIterator operator++(int) requires std::ranges::forward_range<MaybeConst<Const, First>> {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr CartesianProductIterator& operator--() requires CartesianIsBidirectional<Const, First, Vs...> {
            _prev<Last>();
            return *this;
        }

        SGCL_INLINE_HOT constexpr CartesianProductIterator operator--(int) requires CartesianIsBidirectional<Const, First, Vs...> {
            auto tmp = *this;
            --*this;
            return tmp;
        }

        // x steps at once: the position as a number in the mixed radix of
        // the sizes, moved by x and written back digit by digit
        constexpr CartesianProductIterator& operator+=(difference_type x) requires CartesianIsRandomAccess<Const, First, Vs...> {
            if (x == 0) {
                return *this;
            }
            difference_type position = _distance_to_begin(Indices()) + x;
            _set_position<Last>(position);
            return *this;
        }

        SGCL_INLINE_HOT constexpr CartesianProductIterator& operator-=(difference_type x) requires CartesianIsRandomAccess<Const, First, Vs...> {
            return *this += -x;
        }

        SGCL_INLINE_HOT constexpr reference operator[](difference_type n) const requires CartesianIsRandomAccess<Const, First, Vs...> {
            return *((*this) + n);
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const CartesianProductIterator& x, const CartesianProductIterator& y)
        requires std::equality_comparable<std::ranges::iterator_t<MaybeConst<Const, First>>> {
            return x._current == y._current;
        }

        // At the end when any iterator is at its range's end
        SGCL_INLINE_HOT friend constexpr bool operator==(const CartesianProductIterator& x, std::default_sentinel_t) {
            return x._at_end(Indices());
        }

        SGCL_INLINE_HOT friend constexpr auto operator<=>(const CartesianProductIterator& x, const CartesianProductIterator& y)
        requires (std::ranges::random_access_range<MaybeConst<Const, First>> && ... && std::ranges::random_access_range<MaybeConst<Const, Vs>>) {
            return x._current <=> y._current;
        }

        SGCL_INLINE_HOT friend constexpr CartesianProductIterator operator+(const CartesianProductIterator& x, difference_type y) requires CartesianIsRandomAccess<Const, First, Vs...> {
            auto r = x;
            r += y;
            return r;
        }

        SGCL_INLINE_HOT friend constexpr CartesianProductIterator operator+(difference_type x, const CartesianProductIterator& y) requires CartesianIsRandomAccess<Const, First, Vs...> {
            return y + x;
        }

        SGCL_INLINE_HOT friend constexpr CartesianProductIterator operator-(const CartesianProductIterator& x, difference_type y) requires CartesianIsRandomAccess<Const, First, Vs...> {
            auto r = x;
            r -= y;
            return r;
        }

        SGCL_INLINE_HOT friend constexpr difference_type operator-(const CartesianProductIterator& x, const CartesianProductIterator& y)
        requires CartesianIsSizedSentinel<Const, std::ranges::iterator_t, First, Vs...> {
            return x._distance_from(y._current, Indices());
        }

        friend constexpr difference_type operator-(const CartesianProductIterator& i, std::default_sentinel_t)
        requires CartesianIsSizedSentinel<Const, std::ranges::sentinel_t, First, Vs...> {
            return i._distance_from(i._end_tuple(Indices()), Indices());
        }

        SGCL_INLINE_HOT friend constexpr difference_type operator-(std::default_sentinel_t s, const CartesianProductIterator& i)
        requires CartesianIsSizedSentinel<Const, std::ranges::sentinel_t, First, Vs...> {
            return -(i - s);
        }

        SGCL_INLINE_HOT friend constexpr auto iter_move(const CartesianProductIterator& i) {
            return std::apply([](const auto&... it) {
                return ZipReference<std::ranges::range_rvalue_reference_t<MaybeConst<Const, First>>, std::ranges::range_rvalue_reference_t<MaybeConst<Const, Vs>>...>(std::ranges::iter_move(it)...);
            }, i._current);
        }

        friend constexpr void iter_swap(const CartesianProductIterator& l, const CartesianProductIterator& r)
        requires (std::indirectly_swappable<std::ranges::iterator_t<MaybeConst<Const, First>>> && ... && std::indirectly_swappable<std::ranges::iterator_t<MaybeConst<Const, Vs>>>) {
            [&]<size_t... I>(std::index_sequence<I...>) {
                (std::ranges::iter_swap(std::get<I>(l._current), std::get<I>(r._current)), ...);
            }(Indices());
        }

    private:
        template<size_t N>
        constexpr auto& _base() const noexcept {
            return std::get<N>(_parent->_bases);
        }

        // ++: the last iterator on, an ended one back to its start and the
        // one before it on
        template<size_t N>
        constexpr void _next() {
            auto& it = std::get<N>(_current);
            ++it;
            if constexpr (N > 0) {
                if (it == std::ranges::end(_base<N>())) {
                    it = std::ranges::begin(_base<N>());
                    _next<N - 1>();
                }
            }
        }

        template<size_t N>
        constexpr void _prev() {
            auto& it = std::get<N>(_current);
            if constexpr (N > 0) {
                if (it == std::ranges::begin(_base<N>())) {
                    it = cartesian_common_arg_end(_base<N>());
                    _prev<N - 1>();
                }
            }
            --it;
        }

        // scaled-size(N): the product of the sizes from the N-th on
        template<size_t N>
        constexpr difference_type _scaled_size() const {
            if constexpr (N <= Last) {
                return static_cast<difference_type>(std::ranges::size(_base<N>())) * _scaled_size<N + 1>();
            } else {
                return static_cast<difference_type>(1);
            }
        }

        template<class Tuple, size_t... I>
        constexpr difference_type _distance_from(const Tuple& t, std::index_sequence<I...>) const {
            return (difference_type(0) + ... + (static_cast<difference_type>(std::get<I>(_current) - std::get<I>(t)) * _scaled_size<I + 1>()));
        }

        template<size_t... I>
        constexpr auto _end_tuple(std::index_sequence<I...>) const {
            return std::tuple(_end_or_begin<I>()...);
        }

        template<size_t I>
        constexpr auto _end_or_begin() const {
            if constexpr (I == 0) {
                return std::ranges::end(_base<0>());
            } else {
                return std::ranges::begin(_base<I>());
            }
        }

        template<size_t... I>
        constexpr bool _at_end(std::index_sequence<I...>) const {
            return (bool(std::get<I>(_current) == std::ranges::end(_base<I>())) || ...);
        }

        template<size_t... I>
        constexpr difference_type _distance_to_begin(std::index_sequence<I...>) const {
            return (difference_type(0) + ... + (static_cast<difference_type>(std::get<I>(_current) - std::ranges::begin(_base<I>())) * _scaled_size<I + 1>()));
        }

        // The digits of a position from the last range back; the first
        // range takes what is left (its end when the position is the size)
        template<size_t N>
        constexpr void _set_position(difference_type position) {
            if constexpr (N == 0) {
                std::get<0>(_current) = std::ranges::begin(_base<0>()) + static_cast<std::ranges::range_difference_t<MaybeConst<Const, First>>>(position);
            } else {
                auto size = static_cast<difference_type>(std::ranges::size(_base<N>()));
                using D = std::iter_difference_t<std::remove_cvref_t<decltype(std::get<N>(_current))>>;
                std::get<N>(_current) = std::ranges::begin(_base<N>()) + static_cast<D>(position % size);
                _set_position<N - 1>(position / size);
            }
        }

        Parent* _parent = nullptr;
        Current _current = Current();
    };

    template<std::ranges::input_range First, std::ranges::forward_range... Vs>
    requires (std::ranges::view<First> && ... && std::ranges::view<Vs>)
    class CartesianProductView : public std::ranges::view_interface<CartesianProductView<First, Vs...>> {
        template<bool, class, class...>
        friend class CartesianProductIterator;

        using Indices = std::make_index_sequence<sizeof...(Vs) + 1>;

    public:
        constexpr CartesianProductView() = default;

        constexpr explicit CartesianProductView(First first, Vs... bases)
        : _bases(std::move(first), std::move(bases)...) {
        }

        constexpr CartesianProductIterator<false, First, Vs...> begin() requires (!SimpleView<First> || ... || !SimpleView<Vs>) {
            return CartesianProductIterator<false, First, Vs...>(*this, tuple_transform(std::ranges::begin, _bases));
        }

        constexpr CartesianProductIterator<true, First, Vs...> begin() const requires (std::ranges::range<const First> && ... && std::ranges::range<const Vs>) {
            return CartesianProductIterator<true, First, Vs...>(*this, tuple_transform(std::ranges::begin, _bases));
        }

        constexpr CartesianProductIterator<false, First, Vs...> end()
        requires ((!SimpleView<First> || ... || !SimpleView<Vs>) && CartesianIsCommon<First, Vs...>) {
            return CartesianProductIterator<false, First, Vs...>(*this, _end_tuple(_bases, Indices()));
        }

        constexpr CartesianProductIterator<true, First, Vs...> end() const requires CartesianIsCommon<const First, const Vs...> {
            return CartesianProductIterator<true, First, Vs...>(*this, _end_tuple(_bases, Indices()));
        }

        constexpr std::default_sentinel_t end() const noexcept {
            return std::default_sentinel;
        }

        // The product of the sizes; it must fit (DESIGN 528, open question
        // 10: checked in Debug)
        constexpr auto size() requires CartesianIsSized<First, Vs...> {
            return _size(_bases, Indices());
        }

        constexpr auto size() const requires CartesianIsSized<const First, const Vs...> {
            return _size(_bases, Indices());
        }

    private:
        // The end: the first range's end, or its begin when one of the
        // others is empty (the product is empty then), the others' begins
        template<class Bases, size_t... I>
        static constexpr auto _end_tuple(Bases& bases, std::index_sequence<I...>) {
            bool empty = (false || ... || (I > 0 && std::ranges::empty(std::get<I>(bases))));
            return std::tuple(_begin_or_first_end<I>(bases, empty)...);
        }

        template<size_t I, class Bases>
        static constexpr auto _begin_or_first_end(Bases& bases, bool empty) {
            if constexpr (I == 0) {
                return empty ? std::ranges::begin(std::get<0>(bases)) : cartesian_common_arg_end(std::get<0>(bases));
            } else {
                return std::ranges::begin(std::get<I>(bases));
            }
        }

        template<class Bases, size_t... I>
        static constexpr auto _size(Bases& bases, std::index_sequence<I...>) {
            using Size = std::common_type_t<size_t, std::make_unsigned_t<std::ranges::range_size_t<std::remove_reference_t<decltype(std::get<I>(bases))>>>...>;
            Size product = 1;
            bool fits = true;
            auto times = [&](Size n) {
                if (n != 0 && product > Size(-1) / n) {
                    fits = false;
                }
                product *= n;
            };
            (times(static_cast<Size>(std::ranges::size(std::get<I>(bases)))), ...);
            assert((fits || product == 0) && "sgcl::views::cartesian_product: the size does not fit");
            (void)fits;
            return product;
        }

        std::tuple<First, Vs...> _bases;
    };

    template<class... Vs>
    CartesianProductView(Vs&&...) -> CartesianProductView<std::views::all_t<Vs>...>;

    struct CartesianProductFn {
        constexpr auto operator()() const noexcept {
            return std::views::single(std::tuple<>());
        }

        template<std::ranges::viewable_range... Rs>
        requires (sizeof...(Rs) > 0) && requires(Rs&&... rs) { CartesianProductView<std::views::all_t<Rs>...>(std::forward<Rs>(rs)...); }
        constexpr auto operator()(Rs&&... rs) const {
            return CartesianProductView<std::views::all_t<Rs>...>(std::forward<Rs>(rs)...);
        }
    };
}
#endif
