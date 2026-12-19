//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// views::enumerate, the library's own (C++23 [range.enumerate], P2164R9):
// each element with its index, a tuple of the two (the proxy of zip, which
// is a std::tuple with C++23's common reference)
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/ranges/base.h>
#include <sgcl/core/detail/ranges/zip_reference.h>

#include <compare>
#include <concepts>
#include <iterator>
#include <ranges>
#include <tuple>

#if !SGCL_RANGES_STD_ENUMERATE
namespace sgcl::inline v1::detail {
    template<std::ranges::view V>
    requires RangeWithMovableReferences<V>
    class EnumerateView;

    template<class V, bool Const>
    class EnumerateIterator {
        using Base = MaybeConst<Const, V>;

        template<class, bool>
        friend class EnumerateIterator;

        template<std::ranges::view W>
        requires RangeWithMovableReferences<W>
        friend class EnumerateView;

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

    public:
        using iterator_category = std::input_iterator_tag;
        using iterator_concept = decltype(_concept());
        using difference_type = std::ranges::range_difference_t<Base>;
        using value_type = std::tuple<difference_type, std::ranges::range_value_t<Base>>;

    private:
        // C++23's tuple<difference_type, range_reference_t<Base>>: the
        // library's tuple that C++23's std::tuple is (zip_reference.h), so
        // that it has a common reference with the value type under C++20
        // too (a tuple of a const reference has none there)
        using Reference = ZipReference<difference_type, std::ranges::range_reference_t<Base>>;

        constexpr explicit EnumerateIterator(std::ranges::iterator_t<Base> current, difference_type pos)
        : _current(std::move(current))
        , _pos(pos) {
        }

    public:
        EnumerateIterator() requires std::default_initializable<std::ranges::iterator_t<Base>> = default;

        constexpr EnumerateIterator(EnumerateIterator<V, !Const> i) requires Const && std::convertible_to<std::ranges::iterator_t<V>, std::ranges::iterator_t<Base>>
        : _current(std::move(i._current))
        , _pos(i._pos) {
        }

        SGCL_INLINE_HOT constexpr const std::ranges::iterator_t<Base>& base() const& noexcept {
            return _current;
        }

        SGCL_INLINE_HOT constexpr std::ranges::iterator_t<Base> base() && {
            return std::move(_current);
        }

        SGCL_INLINE_HOT constexpr difference_type index() const noexcept {
            return _pos;
        }

        SGCL_INLINE_HOT constexpr auto operator*() const noexcept(noexcept(*std::declval<const std::ranges::iterator_t<Base>&>())) {
            return Reference(_pos, *_current);
        }

        SGCL_INLINE_HOT constexpr EnumerateIterator& operator++() noexcept(noexcept(++std::declval<std::ranges::iterator_t<Base>&>())) {
            ++_current;
            ++_pos;
            return *this;
        }

        SGCL_INLINE_HOT constexpr void operator++(int) {
            ++*this;
        }

        SGCL_INLINE_HOT constexpr EnumerateIterator operator++(int) requires std::ranges::forward_range<Base> {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr EnumerateIterator& operator--() requires std::ranges::bidirectional_range<Base> {
            --_current;
            --_pos;
            return *this;
        }

        SGCL_INLINE_HOT constexpr EnumerateIterator operator--(int) requires std::ranges::bidirectional_range<Base> {
            auto tmp = *this;
            --*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr EnumerateIterator& operator+=(difference_type n) requires std::ranges::random_access_range<Base> {
            _current += n;
            _pos += n;
            return *this;
        }

        SGCL_INLINE_HOT constexpr EnumerateIterator& operator-=(difference_type n) requires std::ranges::random_access_range<Base> {
            _current -= n;
            _pos -= n;
            return *this;
        }

        SGCL_INLINE_HOT constexpr auto operator[](difference_type n) const requires std::ranges::random_access_range<Base> {
            return Reference(_pos + n, _current[n]);
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const EnumerateIterator& x, const EnumerateIterator& y) noexcept {
            return x._pos == y._pos;
        }

        SGCL_INLINE_HOT friend constexpr std::strong_ordering operator<=>(const EnumerateIterator& x, const EnumerateIterator& y) noexcept {
            return x._pos <=> y._pos;
        }

        SGCL_INLINE_HOT friend constexpr EnumerateIterator operator+(const EnumerateIterator& x, difference_type y) requires std::ranges::random_access_range<Base> {
            auto tmp = x;
            tmp += y;
            return tmp;
        }

        SGCL_INLINE_HOT friend constexpr EnumerateIterator operator+(difference_type x, const EnumerateIterator& y) requires std::ranges::random_access_range<Base> {
            return y + x;
        }

        SGCL_INLINE_HOT friend constexpr EnumerateIterator operator-(const EnumerateIterator& x, difference_type y) requires std::ranges::random_access_range<Base> {
            auto tmp = x;
            tmp -= y;
            return tmp;
        }

        SGCL_INLINE_HOT friend constexpr difference_type operator-(const EnumerateIterator& x, const EnumerateIterator& y) noexcept {
            return x._pos - y._pos;
        }

        SGCL_INLINE_HOT friend constexpr auto iter_move(const EnumerateIterator& i)
        noexcept(noexcept(std::ranges::iter_move(i._current)) && std::is_nothrow_move_constructible_v<std::ranges::range_rvalue_reference_t<Base>>) {
            return ZipReference<difference_type, std::ranges::range_rvalue_reference_t<Base>>(i._pos, std::ranges::iter_move(i._current));
        }

    private:
        std::ranges::iterator_t<Base> _current = std::ranges::iterator_t<Base>();
        difference_type _pos = 0;
    };

    template<class V, bool Const>
    class EnumerateSentinel {
        using Base = MaybeConst<Const, V>;

        template<class, bool>
        friend class EnumerateSentinel;

        template<std::ranges::view W>
        requires RangeWithMovableReferences<W>
        friend class EnumerateView;

        constexpr explicit EnumerateSentinel(std::ranges::sentinel_t<Base> end)
        : _end(std::move(end)) {
        }

        template<bool OtherConst>
        using IteratorOf = std::ranges::iterator_t<MaybeConst<OtherConst, V>>;

    public:
        EnumerateSentinel() = default;

        constexpr EnumerateSentinel(EnumerateSentinel<V, !Const> other) requires Const && std::convertible_to<std::ranges::sentinel_t<V>, std::ranges::sentinel_t<Base>>
        : _end(std::move(other._end)) {
        }

        constexpr std::ranges::sentinel_t<Base> base() const {
            return _end;
        }

        template<bool OtherConst>
        requires std::sentinel_for<std::ranges::sentinel_t<Base>, IteratorOf<OtherConst>>
        SGCL_INLINE_HOT friend constexpr bool operator==(const EnumerateIterator<V, OtherConst>& x, const EnumerateSentinel& y) {
            return x.base() == y._end;
        }

        template<bool OtherConst>
        requires std::sized_sentinel_for<std::ranges::sentinel_t<Base>, IteratorOf<OtherConst>>
        SGCL_INLINE_HOT friend constexpr std::ranges::range_difference_t<MaybeConst<OtherConst, V>> operator-(const EnumerateIterator<V, OtherConst>& x, const EnumerateSentinel& y) {
            return x.base() - y._end;
        }

        template<bool OtherConst>
        requires std::sized_sentinel_for<std::ranges::sentinel_t<Base>, IteratorOf<OtherConst>>
        SGCL_INLINE_HOT friend constexpr std::ranges::range_difference_t<MaybeConst<OtherConst, V>> operator-(const EnumerateSentinel& x, const EnumerateIterator<V, OtherConst>& y) {
            return x._end - y.base();
        }

    private:
        std::ranges::sentinel_t<Base> _end = std::ranges::sentinel_t<Base>();
    };

    template<std::ranges::view V>
    requires RangeWithMovableReferences<V>
    class EnumerateView : public std::ranges::view_interface<EnumerateView<V>> {
    public:
        EnumerateView() requires std::default_initializable<V> = default;

        constexpr explicit EnumerateView(V base) noexcept(std::is_nothrow_move_constructible_v<V>)
        : _base(std::move(base)) {
        }

        constexpr auto begin() requires (!SimpleView<V>) {
            return EnumerateIterator<V, false>(std::ranges::begin(_base), 0);
        }

        constexpr auto begin() const requires RangeWithMovableReferences<const V> {
            return EnumerateIterator<V, true>(std::ranges::begin(_base), 0);
        }

        constexpr auto end() requires (!SimpleView<V>) {
            if constexpr (std::ranges::common_range<V> && std::ranges::sized_range<V>) {
                return EnumerateIterator<V, false>(std::ranges::end(_base), std::ranges::distance(_base));
            } else {
                return EnumerateSentinel<V, false>(std::ranges::end(_base));
            }
        }

        constexpr auto end() const requires RangeWithMovableReferences<const V> {
            if constexpr (std::ranges::common_range<const V> && std::ranges::sized_range<const V>) {
                return EnumerateIterator<V, true>(std::ranges::end(_base), std::ranges::distance(_base));
            } else {
                return EnumerateSentinel<V, true>(std::ranges::end(_base));
            }
        }

        constexpr auto size() requires std::ranges::sized_range<V> {
            return std::ranges::size(_base);
        }

        constexpr auto size() const requires std::ranges::sized_range<const V> {
            return std::ranges::size(_base);
        }

        constexpr V base() const& requires std::copy_constructible<V> {
            return _base;
        }

        constexpr V base() && {
            return std::move(_base);
        }

    private:
        V _base = V();
    };

    template<class R>
    EnumerateView(R&&) -> EnumerateView<std::views::all_t<R>>;

    struct EnumerateFn : RangeClosure<EnumerateFn> {
        template<std::ranges::viewable_range R>
        requires requires(R&& r) { EnumerateView<std::views::all_t<R>>(std::forward<R>(r)); }
        constexpr auto operator()(R&& r) const {
            return EnumerateView<std::views::all_t<R>>(std::forward<R>(r));
        }
    };
}

template<class V>
inline constexpr bool std::ranges::enable_borrowed_range<sgcl::detail::EnumerateView<V>> = std::ranges::enable_borrowed_range<V>;
#endif
