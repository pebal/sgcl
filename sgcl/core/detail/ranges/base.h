//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the library's own C++23 views share (DESIGN 528), written from the
// C++23 wording ([range.adaptor.object], [range.move.wrap],
// [range.nonprop.cache], the exposition-only helpers of [ranges.syn]): which
// item the standard library of the build has (the gates), the adaptor
// closures and their pipe, the boxes, and the tuple helpers
#pragma once

#include <version>

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>

#include <cassert>
#include <concepts>
#include <cstddef>
#include <functional>
#include <iterator>
#include <memory>
#include <ranges>
#include <tuple>
#include <type_traits>
#include <utility>

// The gates: 1 when the item is the standard's (its feature-test macro
// defined, SGCL_RANGES_OWN not), 0 when it is the library's own. Only the
// macro decides (DESIGN 528): a part the standard library has without its
// macro is taken as absent, the family one implementation
#if defined(__cpp_lib_ranges_to_container) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_TO 1
#else
#define SGCL_RANGES_STD_TO 0
#endif
#if defined(__cpp_lib_ranges_enumerate) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_ENUMERATE 1
#else
#define SGCL_RANGES_STD_ENUMERATE 0
#endif
#if defined(__cpp_lib_ranges_zip) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_ZIP 1
#else
#define SGCL_RANGES_STD_ZIP 0
#endif
#if defined(__cpp_lib_ranges_chunk) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_CHUNK 1
#else
#define SGCL_RANGES_STD_CHUNK 0
#endif
#if defined(__cpp_lib_ranges_slide) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_SLIDE 1
#else
#define SGCL_RANGES_STD_SLIDE 0
#endif
#if defined(__cpp_lib_ranges_chunk_by) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_CHUNK_BY 1
#else
#define SGCL_RANGES_STD_CHUNK_BY 0
#endif
#if defined(__cpp_lib_ranges_stride) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_STRIDE 1
#else
#define SGCL_RANGES_STD_STRIDE 0
#endif
#if defined(__cpp_lib_ranges_join_with) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_JOIN_WITH 1
#else
#define SGCL_RANGES_STD_JOIN_WITH 0
#endif
#if defined(__cpp_lib_ranges_cartesian_product) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_CARTESIAN_PRODUCT 1
#else
#define SGCL_RANGES_STD_CARTESIAN_PRODUCT 0
#endif
#if defined(__cpp_lib_ranges_repeat) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_REPEAT 1
#else
#define SGCL_RANGES_STD_REPEAT 0
#endif
#if defined(__cpp_lib_ranges_as_const) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_AS_CONST 1
#else
#define SGCL_RANGES_STD_AS_CONST 0
#endif
#if defined(__cpp_lib_ranges_as_rvalue) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_AS_RVALUE 1
#else
#define SGCL_RANGES_STD_AS_RVALUE 0
#endif
#if defined(__cpp_lib_ranges_contains) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_CONTAINS 1
#else
#define SGCL_RANGES_STD_CONTAINS 0
#endif
#if defined(__cpp_lib_ranges_starts_ends_with) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_STARTS_ENDS_WITH 1
#else
#define SGCL_RANGES_STD_STARTS_ENDS_WITH 0
#endif
#if defined(__cpp_lib_ranges_fold) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_FOLD 1
#else
#define SGCL_RANGES_STD_FOLD 0
#endif
#if defined(__cpp_lib_ranges_find_last) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_FIND_LAST 1
#else
#define SGCL_RANGES_STD_FIND_LAST 0
#endif
#if defined(__cpp_lib_ranges_iota) && !defined(SGCL_RANGES_OWN)
#define SGCL_RANGES_STD_IOTA 1
#else
#define SGCL_RANGES_STD_IOTA 0
#endif
// The standard's range_adaptor_closure (P2387): the own closures derive from
// it and the standard's operator| composes them with its own; without it
// the library's operator| below does both
#if defined(__cpp_lib_ranges) && __cpp_lib_ranges >= 202202L
#define SGCL_RANGES_STD_CLOSURE 1
#else
#define SGCL_RANGES_STD_CLOSURE 0
#endif

namespace sgcl::inline v1::detail {
    template<bool Const, class T>
    using MaybeConst = std::conditional_t<Const, const T, T>;

    // simple-view: a view whose const form iterates the same way
    template<class R>
    concept SimpleView = std::ranges::view<R> && std::ranges::range<const R>
        && std::same_as<std::ranges::iterator_t<R>, std::ranges::iterator_t<const R>>
        && std::same_as<std::ranges::sentinel_t<R>, std::ranges::sentinel_t<const R>>;

    // range-with-movable-references
    template<class R>
    concept RangeWithMovableReferences = std::ranges::input_range<R>
        && std::move_constructible<std::ranges::range_reference_t<R>>
        && std::move_constructible<std::ranges::range_rvalue_reference_t<R>>;

    template<class T>
    concept CanReference = requires { typename std::type_identity_t<T&>; };

    template<class T, class U>
    concept DifferentFrom = !std::same_as<std::remove_cvref_t<T>, std::remove_cvref_t<U>>;

    // An iterator's iterator_category of input_iterator_tag, declared only
    // when the condition holds (the views whose wording says "present only
    // if ... forward")
    template<bool>
    struct InputCategoryIf {
    };

    template<>
    struct InputCategoryIf<true> {
        using iterator_category = std::input_iterator_tag;
    };

    // div-ceil of two positive integers
    template<class I>
    SGCL_INLINE_HOT constexpr I div_ceil(I num, I denom) noexcept {
        I r = num / denom;
        if (num % denom) {
            ++r;
        }
        return r;
    }

    // to-unsigned-like
    template<class I>
    SGCL_INLINE_HOT constexpr auto to_unsigned_like(I i) noexcept {
        return static_cast<std::make_unsigned_t<I>>(i);
    }

    // movable-box<T> ([range.move.wrap]): a T that is assignable even when T
    // is not (a lambda), by destroying and constructing again; an optional
    // holds it (a value of its own place, aliases.h)
    template<class T>
    requires std::move_constructible<T> && std::is_object_v<T>
    class MovableBox {
    public:
        constexpr MovableBox() noexcept(std::is_nothrow_default_constructible_v<T>) requires std::default_initializable<T>
        : _value(std::in_place) {
        }

        template<class... A>
        requires std::constructible_from<T, A...>
        constexpr explicit MovableBox(std::in_place_t, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>)
        : _value(std::in_place, std::forward<A>(a)...) {
        }

        constexpr MovableBox(const MovableBox&) = default;
        constexpr MovableBox(MovableBox&&) = default;

        constexpr MovableBox& operator=(const MovableBox& other) noexcept(std::is_nothrow_copy_constructible_v<T>) requires std::copy_constructible<T> {
            if (this != std::addressof(other)) {
                if constexpr (std::copyable<T>) {
                    _value = other._value;
                } else {
                    _value.reset();
                    if (other._value) {
                        _value.emplace(*other._value);
                    }
                }
            }
            return *this;
        }

        constexpr MovableBox& operator=(MovableBox&& other) noexcept(std::is_nothrow_move_constructible_v<T>) {
            if (this != std::addressof(other)) {
                if constexpr (std::movable<T>) {
                    _value = std::move(other._value);
                } else {
                    _value.reset();
                    if (other._value) {
                        _value.emplace(std::move(*other._value));
                    }
                }
            }
            return *this;
        }

        SGCL_INLINE_HOT constexpr T& operator*() noexcept {
            return *_value;
        }

        SGCL_INLINE_HOT constexpr const T& operator*() const noexcept {
            return *_value;
        }

        SGCL_INLINE_HOT constexpr T* operator->() noexcept {
            return std::addressof(*_value);
        }

        SGCL_INLINE_HOT constexpr const T* operator->() const noexcept {
            return std::addressof(*_value);
        }

    private:
        optional<T> _value;
    };

    // non-propagating-cache<T> ([range.nonprop.cache]): a cache a view keeps
    // of what it computed (a begin, an outer element); a copy or a move of
    // the view starts with an empty one
    template<class T>
    requires std::is_object_v<T>
    class NonPropagatingCache {
    public:
        constexpr NonPropagatingCache() noexcept = default;

        constexpr NonPropagatingCache(const NonPropagatingCache&) noexcept {
        }

        constexpr NonPropagatingCache(NonPropagatingCache&& other) noexcept {
            other._value.reset();
        }

        constexpr NonPropagatingCache& operator=(const NonPropagatingCache& other) noexcept {
            if (this != std::addressof(other)) {
                _value.reset();
            }
            return *this;
        }

        constexpr NonPropagatingCache& operator=(NonPropagatingCache&& other) noexcept {
            _value.reset();
            other._value.reset();
            return *this;
        }

        SGCL_INLINE_HOT constexpr bool has_value() const noexcept {
            return _value.has_value();
        }

        SGCL_INLINE_HOT constexpr T& operator*() noexcept {
            return *_value;
        }

        SGCL_INLINE_HOT constexpr const T& operator*() const noexcept {
            return *_value;
        }

        template<class... A>
        constexpr T& emplace(A&&... a) {
            return _value.emplace(std::forward<A>(a)...);
        }

        // emplace-deref: the value *it denotes
        template<class I>
        constexpr T& emplace_deref(const I& it) {
            return _value.emplace(*it);
        }

    private:
        optional<T> _value;
    };

    // tuple-for-each and tuple-transform over a tuple (or an array) of
    // iterators: every element, in order
    template<class F, class Tuple>
    SGCL_INLINE_HOT constexpr void tuple_for_each(F&& f, Tuple&& t) {
        std::apply([&](auto&&... e) { (std::invoke(f, std::forward<decltype(e)>(e)), ...); }, std::forward<Tuple>(t));
    }

    template<class F, class Tuple>
    SGCL_INLINE_HOT constexpr auto tuple_transform(F&& f, Tuple&& t) {
        return std::apply([&](auto&&... e) {
            return std::tuple<std::invoke_result_t<F&, decltype(e)>...>(std::invoke(f, std::forward<decltype(e)>(e))...);
        }, std::forward<Tuple>(t));
    }

    // The adaptor closures ([range.adaptor.object]). RangeClosure<D> is the
    // base of every closure the library makes (a view adaptor without
    // arguments, one with its arguments bound, ranges::to's)
#if SGCL_RANGES_STD_CLOSURE
    template<class D>
    using RangeClosure = std::ranges::range_adaptor_closure<D>;
#else
    struct RangeClosureTag {
    };

    template<class D>
    struct RangeClosure : RangeClosureTag {
    };

    template<class T>
    concept OwnClosure = std::derived_from<std::remove_cvref_t<T>, RangeClosureTag>;

    // Two closures composed, the left applied first: `views::filter(f) |
    // views::enumerate` without a range. Either may be the standard's
    template<class L, class R>
    struct ComposedClosure : RangeClosure<ComposedClosure<L, R>> {
        template<class A, class B>
        constexpr ComposedClosure(A&& a, B&& b)
        : _left(std::forward<A>(a))
        , _right(std::forward<B>(b)) {
        }

        template<class V>
        requires std::invocable<const L&, V> && std::invocable<const R&, std::invoke_result_t<const L&, V>>
        constexpr decltype(auto) operator()(V&& v) const& {
            return std::invoke(_right, std::invoke(_left, std::forward<V>(v)));
        }

        template<class V>
        requires std::invocable<L, V> && std::invocable<R, std::invoke_result_t<L, V>>
        constexpr decltype(auto) operator()(V&& v) && {
            return std::invoke(std::move(_right), std::invoke(std::move(_left), std::forward<V>(v)));
        }

        L _left;
        R _right;
    };

    // range | closure: the closure called with the range
    template<class V, class C>
    requires OwnClosure<C> && (!OwnClosure<V>) && std::invocable<C, V>
    SGCL_INLINE_HOT constexpr decltype(auto) operator|(V&& v, C&& c) {
        return std::invoke(std::forward<C>(c), std::forward<V>(v));
    }

    // closure | closure, one of them the library's: composed
    template<class L, class R>
    requires (OwnClosure<L> || OwnClosure<R>) && (!std::ranges::range<L>) && (!std::ranges::range<R>)
          && std::is_class_v<std::remove_cvref_t<L>> && std::is_class_v<std::remove_cvref_t<R>>
    constexpr auto operator|(L&& l, R&& r) {
        return ComposedClosure<std::decay_t<L>, std::decay_t<R>>(std::forward<L>(l), std::forward<R>(r));
    }
#endif

    // An adaptor with its arguments after the range bound: views::chunk(2)
    // is BoundClosure<ChunkFn, ptrdiff_t>, applied as ChunkFn{}(r, 2)
    template<class F, class... Args>
    struct BoundClosure : RangeClosure<BoundClosure<F, Args...>> {
        template<class... A>
        constexpr explicit BoundClosure(std::in_place_t, A&&... a)
        : _args(std::forward<A>(a)...) {
        }

        template<class V>
        requires std::invocable<const F&, V, const Args&...>
        constexpr decltype(auto) operator()(V&& v) const& {
            return std::apply([&](const Args&... a) -> decltype(auto) { return F{}(std::forward<V>(v), a...); }, _args);
        }

        template<class V>
        requires std::invocable<const F&, V, Args...>
        constexpr decltype(auto) operator()(V&& v) && {
            return std::apply([&](Args&... a) -> decltype(auto) { return F{}(std::forward<V>(v), std::move(a)...); }, _args);
        }

        std::tuple<Args...> _args;
    };

    template<class F, class... A>
    constexpr auto bind_closure(A&&... a) {
        return BoundClosure<F, std::decay_t<A>...>(std::in_place, std::forward<A>(a)...);
    }
}
