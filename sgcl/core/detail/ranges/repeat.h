//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// views::repeat, the library's own (C++23 [range.repeat], P2474R2): one
// value, held once by the view, given bound times or without end
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/ranges/base.h>

#include <cassert>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <tuple>
#include <type_traits>
#include <utility>

#if !SGCL_RANGES_STD_REPEAT
namespace sgcl::inline v1::detail {
    template<class T>
    concept RepeatBound = std::integral<T> || std::same_as<T, std::unreachable_sentinel_t>;

    template<std::move_constructible T, std::semiregular Bound = std::unreachable_sentinel_t>
    requires (std::is_object_v<T> && std::same_as<T, std::remove_cv_t<T>> && RepeatBound<Bound>)
    class RepeatView;

    template<class T, class Bound>
    class RepeatIterator {
        template<std::move_constructible U, std::semiregular B>
        requires (std::is_object_v<U> && std::same_as<U, std::remove_cv_t<U>> && RepeatBound<B>)
        friend class RepeatView;

        using Index = std::conditional_t<std::same_as<Bound, std::unreachable_sentinel_t>, std::ptrdiff_t, Bound>;

        // IOTA-DIFF-T of the index: itself when signed, else what iota's
        // iterator over it takes (a wider signed type)
        static auto _difference() noexcept {
            if constexpr (std::is_signed_v<Index>) {
                return Index();
            } else {
                return std::iter_difference_t<std::ranges::iterator_t<std::ranges::iota_view<Index>>>();
            }
        }

        constexpr explicit RepeatIterator(const T* value, Index b = Index())
        : _value(value)
        , _current(b) {
        }

    public:
        using iterator_concept = std::random_access_iterator_tag;
        using iterator_category = std::random_access_iterator_tag;
        using value_type = T;
        using difference_type = decltype(_difference());

        RepeatIterator() = default;

        SGCL_INLINE_HOT constexpr const T& operator*() const noexcept {
            return *_value;
        }

        SGCL_INLINE_HOT constexpr RepeatIterator& operator++() noexcept {
            ++_current;
            return *this;
        }

        SGCL_INLINE_HOT constexpr RepeatIterator operator++(int) noexcept {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr RepeatIterator& operator--() noexcept {
            --_current;
            return *this;
        }

        SGCL_INLINE_HOT constexpr RepeatIterator operator--(int) noexcept {
            auto tmp = *this;
            --*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr RepeatIterator& operator+=(difference_type n) noexcept {
            _current = Index(_current + n);
            return *this;
        }

        SGCL_INLINE_HOT constexpr RepeatIterator& operator-=(difference_type n) noexcept {
            _current = Index(_current - n);
            return *this;
        }

        SGCL_INLINE_HOT constexpr const T& operator[](difference_type) const noexcept {
            return *_value;
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const RepeatIterator& x, const RepeatIterator& y) noexcept {
            return x._current == y._current;
        }

        SGCL_INLINE_HOT friend constexpr auto operator<=>(const RepeatIterator& x, const RepeatIterator& y) noexcept {
            return x._current <=> y._current;
        }

        SGCL_INLINE_HOT friend constexpr RepeatIterator operator+(RepeatIterator i, difference_type n) noexcept {
            i += n;
            return i;
        }

        SGCL_INLINE_HOT friend constexpr RepeatIterator operator+(difference_type n, RepeatIterator i) noexcept {
            i += n;
            return i;
        }

        SGCL_INLINE_HOT friend constexpr RepeatIterator operator-(RepeatIterator i, difference_type n) noexcept {
            i -= n;
            return i;
        }

        SGCL_INLINE_HOT friend constexpr difference_type operator-(const RepeatIterator& x, const RepeatIterator& y) noexcept {
            return static_cast<difference_type>(x._current) - static_cast<difference_type>(y._current);
        }

    private:
        const T* _value = nullptr;
        Index _current = Index();
    };

    template<std::move_constructible T, std::semiregular Bound>
    requires (std::is_object_v<T> && std::same_as<T, std::remove_cv_t<T>> && RepeatBound<Bound>)
    class RepeatView : public std::ranges::view_interface<RepeatView<T, Bound>> {
        static constexpr bool Bounded = !std::same_as<Bound, std::unreachable_sentinel_t>;

    public:
        RepeatView() requires std::default_initializable<T> = default;

        // bound >= 0: checked in Debug (DESIGN 528, open question 10)
        constexpr explicit RepeatView(const T& value, Bound bound = Bound()) requires std::copy_constructible<T>
        : _value(std::in_place, value)
        , _bound(bound) {
            _check();
        }

        constexpr explicit RepeatView(T&& value, Bound bound = Bound())
        : _value(std::in_place, std::move(value))
        , _bound(bound) {
            _check();
        }

        template<class... TArgs, class... BoundArgs>
        requires std::constructible_from<T, TArgs...> && std::constructible_from<Bound, BoundArgs...>
        constexpr explicit RepeatView(std::piecewise_construct_t, std::tuple<TArgs...> value_args, std::tuple<BoundArgs...> bound_args = std::tuple<>())
        : _value(std::make_from_tuple<MovableBox<T>>(std::tuple_cat(std::tuple<std::in_place_t>(std::in_place), std::move(value_args))))
        , _bound(std::make_from_tuple<Bound>(std::move(bound_args))) {
            _check();
        }

        constexpr RepeatIterator<T, Bound> begin() const {
            return RepeatIterator<T, Bound>(std::addressof(*_value));
        }

        constexpr RepeatIterator<T, Bound> end() const requires Bounded {
            return RepeatIterator<T, Bound>(std::addressof(*_value), _bound);
        }

        constexpr std::unreachable_sentinel_t end() const noexcept {
            return std::unreachable_sentinel;
        }

        constexpr auto size() const requires Bounded {
            return to_unsigned_like(_bound);
        }

    private:
        constexpr void _check() const noexcept {
            if constexpr (Bounded && std::is_signed_v<Bound>) {
                assert(_bound >= 0 && "sgcl::views::repeat: the bound must not be negative");
            }
        }

        MovableBox<T> _value;
        [[no_unique_address]] Bound _bound = Bound();
    };

    template<class T, class Bound = std::unreachable_sentinel_t>
    RepeatView(T, Bound = Bound()) -> RepeatView<T, Bound>;

    struct RepeatFn {
        template<class T>
        requires requires(T&& v) { RepeatView(std::forward<T>(v)); }
        constexpr auto operator()(T&& value) const {
            return RepeatView(std::forward<T>(value));
        }

        template<class T, class Bound>
        requires requires(T&& v, Bound&& b) { RepeatView(std::forward<T>(v), std::forward<Bound>(b)); }
        constexpr auto operator()(T&& value, Bound&& bound) const {
            return RepeatView(std::forward<T>(value), std::forward<Bound>(bound));
        }
    };
}
#endif
