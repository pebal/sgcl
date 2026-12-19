//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The algorithms C++23 added to std::ranges, the library's own where the
// standard library lacks them (DESIGN 528): contains, contains_subrange
// ([alg.contains], P2302R4), starts_with, ends_with ([alg.starts.with],
// [alg.ends.with], P1659R3), find_last ([alg.find.last], P1223R5), the
// folds ([alg.fold], P2322R6) and iota ([numeric.iota], P2440R1)
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/ranges/base.h>

#include <algorithm>
#include <concepts>
#include <functional>
#include <iterator>
#include <ranges>
#include <type_traits>
#include <utility>
#if SGCL_RANGES_STD_IOTA
#include <numeric>   // std::ranges::iota and iota_result, which ranges.h takes
#endif

namespace sgcl::inline v1::detail {
#if !SGCL_RANGES_STD_CONTAINS
    struct ContainsFn {
        template<std::input_iterator I, std::sentinel_for<I> S, class T, class Proj = std::identity>
        requires std::indirect_binary_predicate<std::ranges::equal_to, std::projected<I, Proj>, const T*>
        constexpr bool operator()(I first, S last, const T& value, Proj proj = {}) const {
            return std::ranges::find(std::move(first), last, value, std::ref(proj)) != last;
        }

        template<std::ranges::input_range R, class T, class Proj = std::identity>
        requires std::indirect_binary_predicate<std::ranges::equal_to, std::projected<std::ranges::iterator_t<R>, Proj>, const T*>
        constexpr bool operator()(R&& r, const T& value, Proj proj = {}) const {
            return (*this)(std::ranges::begin(r), std::ranges::end(r), value, std::ref(proj));
        }
    };

    struct ContainsSubrangeFn {
        template<std::forward_iterator I1, std::sentinel_for<I1> S1, std::forward_iterator I2, std::sentinel_for<I2> S2,
                 class Pred = std::ranges::equal_to, class Proj1 = std::identity, class Proj2 = std::identity>
        requires std::indirectly_comparable<I1, I2, Pred, Proj1, Proj2>
        constexpr bool operator()(I1 first1, S1 last1, I2 first2, S2 last2, Pred pred = {}, Proj1 proj1 = {}, Proj2 proj2 = {}) const {
            return first2 == last2 || !std::ranges::search(first1, last1, first2, last2, std::ref(pred), std::ref(proj1), std::ref(proj2)).empty();
        }

        template<std::ranges::forward_range R1, std::ranges::forward_range R2, class Pred = std::ranges::equal_to, class Proj1 = std::identity, class Proj2 = std::identity>
        requires std::indirectly_comparable<std::ranges::iterator_t<R1>, std::ranges::iterator_t<R2>, Pred, Proj1, Proj2>
        constexpr bool operator()(R1&& r1, R2&& r2, Pred pred = {}, Proj1 proj1 = {}, Proj2 proj2 = {}) const {
            return (*this)(std::ranges::begin(r1), std::ranges::end(r1), std::ranges::begin(r2), std::ranges::end(r2), std::ref(pred), std::ref(proj1), std::ref(proj2));
        }
    };
#endif

#if !SGCL_RANGES_STD_STARTS_ENDS_WITH
    struct StartsWithFn {
        template<std::input_iterator I1, std::sentinel_for<I1> S1, std::input_iterator I2, std::sentinel_for<I2> S2,
                 class Pred = std::ranges::equal_to, class Proj1 = std::identity, class Proj2 = std::identity>
        requires std::indirectly_comparable<I1, I2, Pred, Proj1, Proj2>
        constexpr bool operator()(I1 first1, S1 last1, I2 first2, S2 last2, Pred pred = {}, Proj1 proj1 = {}, Proj2 proj2 = {}) const {
            return std::ranges::mismatch(std::move(first1), last1, std::move(first2), last2, std::ref(pred), std::ref(proj1), std::ref(proj2)).in2 == last2;
        }

        template<std::ranges::input_range R1, std::ranges::input_range R2, class Pred = std::ranges::equal_to, class Proj1 = std::identity, class Proj2 = std::identity>
        requires std::indirectly_comparable<std::ranges::iterator_t<R1>, std::ranges::iterator_t<R2>, Pred, Proj1, Proj2>
        constexpr bool operator()(R1&& r1, R2&& r2, Pred pred = {}, Proj1 proj1 = {}, Proj2 proj2 = {}) const {
            return (*this)(std::ranges::begin(r1), std::ranges::end(r1), std::ranges::begin(r2), std::ranges::end(r2), std::ref(pred), std::ref(proj1), std::ref(proj2));
        }
    };

    // The tail of the haystack as long as the needle compared with it: the
    // two lengths taken once (a walk of each when neither knows its size)
    struct EndsWithFn {
        template<std::input_iterator I1, std::sentinel_for<I1> S1, std::input_iterator I2, std::sentinel_for<I2> S2,
                 class Pred = std::ranges::equal_to, class Proj1 = std::identity, class Proj2 = std::identity>
        requires (std::forward_iterator<I1> || std::sized_sentinel_for<S1, I1>) && (std::forward_iterator<I2> || std::sized_sentinel_for<S2, I2>)
              && std::indirectly_comparable<I1, I2, Pred, Proj1, Proj2>
        constexpr bool operator()(I1 first1, S1 last1, I2 first2, S2 last2, Pred pred = {}, Proj1 proj1 = {}, Proj2 proj2 = {}) const {
            const auto n1 = std::ranges::distance(first1, last1);
            const auto n2 = std::ranges::distance(first2, last2);
            return _tail(std::move(first1), last1, n1, std::move(first2), last2, n2, pred, proj1, proj2);
        }

        template<std::ranges::input_range R1, std::ranges::input_range R2, class Pred = std::ranges::equal_to, class Proj1 = std::identity, class Proj2 = std::identity>
        requires (std::ranges::forward_range<R1> || std::ranges::sized_range<R1>) && (std::ranges::forward_range<R2> || std::ranges::sized_range<R2>)
              && std::indirectly_comparable<std::ranges::iterator_t<R1>, std::ranges::iterator_t<R2>, Pred, Proj1, Proj2>
        constexpr bool operator()(R1&& r1, R2&& r2, Pred pred = {}, Proj1 proj1 = {}, Proj2 proj2 = {}) const {
            const auto n1 = std::ranges::distance(r1);
            const auto n2 = std::ranges::distance(r2);
            return _tail(std::ranges::begin(r1), std::ranges::end(r1), n1, std::ranges::begin(r2), std::ranges::end(r2), n2, pred, proj1, proj2);
        }

    private:
        template<class I1, class S1, class D1, class I2, class S2, class D2, class Pred, class Proj1, class Proj2>
        static constexpr bool _tail(I1 first1, S1 last1, D1 n1, I2 first2, S2 last2, D2 n2, Pred& pred, Proj1& proj1, Proj2& proj2) {
            if (n1 < n2) {
                return false;
            }
            std::ranges::advance(first1, n1 - D1(n2));
            return std::ranges::equal(std::move(first1), last1, std::move(first2), last2, std::ref(pred), std::ref(proj1), std::ref(proj2));
        }
    };
#endif

#if !SGCL_RANGES_STD_FIND_LAST
    // The last element that matches, as {it, last}; {last, last} when none
    // does. Walked from the back when the iterator goes back and the end
    // iterator is known (a common range, or a sized random-access one);
    // else forward, remembering the last match
    template<class I, class S, class Match>
    constexpr std::ranges::subrange<I> find_last_matching(I first, S last, Match match) {
        if constexpr (std::bidirectional_iterator<I> && (std::same_as<I, S> || (std::random_access_iterator<I> && std::sized_sentinel_for<S, I>))) {
            I end = std::ranges::next(first, last);
            I it = end;
            while (it != first) {
                --it;
                if (match(*it)) {
                    return {std::move(it), std::move(end)};
                }
            }
            return {end, end};
        } else {
            optional<I> found;
            for (; first != last; ++first) {
                if (match(*first)) {
                    found = first;
                }
            }
            if (!found) {
                return {first, first};
            }
            return {std::move(*found), std::move(first)};
        }
    }

    struct FindLastFn {
        template<std::forward_iterator I, std::sentinel_for<I> S, class T, class Proj = std::identity>
        requires std::indirect_binary_predicate<std::ranges::equal_to, std::projected<I, Proj>, const T*>
        constexpr std::ranges::subrange<I> operator()(I first, S last, const T& value, Proj proj = {}) const {
            return find_last_matching(std::move(first), last, [&](auto&& e) { return bool(std::invoke(proj, std::forward<decltype(e)>(e)) == value); });
        }

        template<std::ranges::forward_range R, class T, class Proj = std::identity>
        requires std::indirect_binary_predicate<std::ranges::equal_to, std::projected<std::ranges::iterator_t<R>, Proj>, const T*>
        constexpr std::ranges::borrowed_subrange_t<R> operator()(R&& r, const T& value, Proj proj = {}) const {
            return (*this)(std::ranges::begin(r), std::ranges::end(r), value, std::ref(proj));
        }
    };

    struct FindLastIfFn {
        template<std::forward_iterator I, std::sentinel_for<I> S, class Proj = std::identity, std::indirect_unary_predicate<std::projected<I, Proj>> Pred>
        constexpr std::ranges::subrange<I> operator()(I first, S last, Pred pred, Proj proj = {}) const {
            return find_last_matching(std::move(first), last, [&](auto&& e) { return bool(std::invoke(pred, std::invoke(proj, std::forward<decltype(e)>(e)))); });
        }

        template<std::ranges::forward_range R, class Proj = std::identity, std::indirect_unary_predicate<std::projected<std::ranges::iterator_t<R>, Proj>> Pred>
        constexpr std::ranges::borrowed_subrange_t<R> operator()(R&& r, Pred pred, Proj proj = {}) const {
            return (*this)(std::ranges::begin(r), std::ranges::end(r), std::ref(pred), std::ref(proj));
        }
    };

    struct FindLastIfNotFn {
        template<std::forward_iterator I, std::sentinel_for<I> S, class Proj = std::identity, std::indirect_unary_predicate<std::projected<I, Proj>> Pred>
        constexpr std::ranges::subrange<I> operator()(I first, S last, Pred pred, Proj proj = {}) const {
            return find_last_matching(std::move(first), last, [&](auto&& e) { return !bool(std::invoke(pred, std::invoke(proj, std::forward<decltype(e)>(e)))); });
        }

        template<std::ranges::forward_range R, class Proj = std::identity, std::indirect_unary_predicate<std::projected<std::ranges::iterator_t<R>, Proj>> Pred>
        constexpr std::ranges::borrowed_subrange_t<R> operator()(R&& r, Pred pred, Proj proj = {}) const {
            return (*this)(std::ranges::begin(r), std::ranges::end(r), std::ref(pred), std::ref(proj));
        }
    };
#endif

#if !SGCL_RANGES_STD_FOLD
    // in_value_result: where a walk stopped and the value it made
    template<class I, class T>
    struct InValueResult {
        [[no_unique_address]] I in;
        [[no_unique_address]] T value;

        template<class I2, class T2>
        requires std::convertible_to<const I&, I2> && std::convertible_to<const T&, T2>
        constexpr operator InValueResult<I2, T2>() const& {
            return {in, value};
        }

        template<class I2, class T2>
        requires std::convertible_to<I, I2> && std::convertible_to<T, T2>
        constexpr operator InValueResult<I2, T2>() && {
            return {std::move(in), std::move(value)};
        }
    };

    // flipped: f with its two arguments the other way round
    template<class F>
    class Flipped {
        F _f;

    public:
        template<class T, class U>
        requires std::invocable<F&, U, T>
        std::invoke_result_t<F&, U, T> operator()(T&&, U&&);
    };

    template<class F, class T, class I, class U>
    concept IndirectlyBinaryLeftFoldableImpl = std::movable<T> && std::movable<U> && std::convertible_to<T, U>
        && std::invocable<F&, U, std::iter_reference_t<I>> && std::assignable_from<U&, std::invoke_result_t<F&, U, std::iter_reference_t<I>>>;

    template<class F, class T, class I>
    concept IndirectlyBinaryLeftFoldable = std::copy_constructible<F> && std::indirectly_readable<I>
        && std::invocable<F&, T, std::iter_reference_t<I>>
        && std::convertible_to<std::invoke_result_t<F&, T, std::iter_reference_t<I>>, std::decay_t<std::invoke_result_t<F&, T, std::iter_reference_t<I>>>>
        && IndirectlyBinaryLeftFoldableImpl<F, T, I, std::decay_t<std::invoke_result_t<F&, T, std::iter_reference_t<I>>>>;

    template<class F, class T, class I>
    concept IndirectlyBinaryRightFoldable = IndirectlyBinaryLeftFoldable<Flipped<F>, T, I>;

    struct FoldLeftWithIterFn {
        template<std::input_iterator I, std::sentinel_for<I> S, class T, IndirectlyBinaryLeftFoldable<T, I> F>
        constexpr auto operator()(I first, S last, T init, F f) const {
            using U = std::decay_t<std::invoke_result_t<F&, T, std::iter_reference_t<I>>>;
            using Result = InValueResult<I, U>;
            if (first == last) {
                return Result{std::move(first), U(std::move(init))};
            }
            U accum = std::invoke(f, std::move(init), *first);
            for (++first; first != last; ++first) {
                accum = std::invoke(f, std::move(accum), *first);
            }
            return Result{std::move(first), std::move(accum)};
        }

        template<std::ranges::input_range R, class T, IndirectlyBinaryLeftFoldable<T, std::ranges::iterator_t<R>> F>
        constexpr auto operator()(R&& r, T init, F f) const {
            auto [in, value] = (*this)(std::ranges::begin(r), std::ranges::end(r), std::move(init), std::ref(f));
            return InValueResult<std::ranges::borrowed_iterator_t<R>, decltype(value)>{std::move(in), std::move(value)};
        }
    };

    inline constexpr FoldLeftWithIterFn fold_left_with_iter_fn{};

    struct FoldLeftFn {
        template<std::input_iterator I, std::sentinel_for<I> S, class T, IndirectlyBinaryLeftFoldable<T, I> F>
        constexpr auto operator()(I first, S last, T init, F f) const {
            return fold_left_with_iter_fn(std::move(first), last, std::move(init), std::ref(f)).value;
        }

        template<std::ranges::input_range R, class T, IndirectlyBinaryLeftFoldable<T, std::ranges::iterator_t<R>> F>
        constexpr auto operator()(R&& r, T init, F f) const {
            return (*this)(std::ranges::begin(r), std::ranges::end(r), std::move(init), std::ref(f));
        }
    };

    inline constexpr FoldLeftFn fold_left_fn{};

    struct FoldLeftFirstWithIterFn {
        template<std::input_iterator I, std::sentinel_for<I> S, IndirectlyBinaryLeftFoldable<std::iter_value_t<I>, I> F>
        requires std::constructible_from<std::iter_value_t<I>, std::iter_reference_t<I>>
        constexpr auto operator()(I first, S last, F f) const {
            using U = decltype(fold_left_fn(std::move(first), last, std::iter_value_t<I>(*first), f));
            using Result = InValueResult<I, optional<U>>;
            if (first == last) {
                return Result{std::move(first), optional<U>()};
            }
            optional<U> init(std::in_place, *first);
            for (++first; first != last; ++first) {
                *init = std::invoke(f, std::move(*init), *first);
            }
            return Result{std::move(first), std::move(init)};
        }

        template<std::ranges::input_range R, IndirectlyBinaryLeftFoldable<std::ranges::range_value_t<R>, std::ranges::iterator_t<R>> F>
        requires std::constructible_from<std::ranges::range_value_t<R>, std::ranges::range_reference_t<R>>
        constexpr auto operator()(R&& r, F f) const {
            auto [in, value] = (*this)(std::ranges::begin(r), std::ranges::end(r), std::ref(f));
            return InValueResult<std::ranges::borrowed_iterator_t<R>, decltype(value)>{std::move(in), std::move(value)};
        }
    };

    inline constexpr FoldLeftFirstWithIterFn fold_left_first_with_iter_fn{};

    struct FoldLeftFirstFn {
        template<std::input_iterator I, std::sentinel_for<I> S, IndirectlyBinaryLeftFoldable<std::iter_value_t<I>, I> F>
        requires std::constructible_from<std::iter_value_t<I>, std::iter_reference_t<I>>
        constexpr auto operator()(I first, S last, F f) const {
            return fold_left_first_with_iter_fn(std::move(first), last, std::ref(f)).value;
        }

        template<std::ranges::input_range R, IndirectlyBinaryLeftFoldable<std::ranges::range_value_t<R>, std::ranges::iterator_t<R>> F>
        requires std::constructible_from<std::ranges::range_value_t<R>, std::ranges::range_reference_t<R>>
        constexpr auto operator()(R&& r, F f) const {
            return (*this)(std::ranges::begin(r), std::ranges::end(r), std::ref(f));
        }
    };

    struct FoldRightFn {
        template<std::bidirectional_iterator I, std::sentinel_for<I> S, class T, IndirectlyBinaryRightFoldable<T, I> F>
        constexpr auto operator()(I first, S last, T init, F f) const {
            using U = std::decay_t<std::invoke_result_t<F&, std::iter_reference_t<I>, T>>;
            if (first == last) {
                return U(std::move(init));
            }
            I tail = std::ranges::next(first, last);
            U accum = std::invoke(f, *--tail, std::move(init));
            while (first != tail) {
                accum = std::invoke(f, *--tail, std::move(accum));
            }
            return accum;
        }

        template<std::ranges::bidirectional_range R, class T, IndirectlyBinaryRightFoldable<T, std::ranges::iterator_t<R>> F>
        constexpr auto operator()(R&& r, T init, F f) const {
            return (*this)(std::ranges::begin(r), std::ranges::end(r), std::move(init), std::ref(f));
        }
    };

    inline constexpr FoldRightFn fold_right_fn{};

    struct FoldRightLastFn {
        template<std::bidirectional_iterator I, std::sentinel_for<I> S, IndirectlyBinaryRightFoldable<std::iter_value_t<I>, I> F>
        requires std::constructible_from<std::iter_value_t<I>, std::iter_reference_t<I>>
        constexpr auto operator()(I first, S last, F f) const {
            using U = decltype(fold_right_fn(first, last, std::iter_value_t<I>(*first), f));
            if (first == last) {
                return optional<U>();
            }
            I tail = std::ranges::prev(std::ranges::next(first, std::move(last)));
            return optional<U>(std::in_place, fold_right_fn(std::move(first), tail, std::iter_value_t<I>(*tail), std::move(f)));
        }

        template<std::ranges::bidirectional_range R, IndirectlyBinaryRightFoldable<std::ranges::range_value_t<R>, std::ranges::iterator_t<R>> F>
        requires std::constructible_from<std::ranges::range_value_t<R>, std::ranges::range_reference_t<R>>
        constexpr auto operator()(R&& r, F f) const {
            return (*this)(std::ranges::begin(r), std::ranges::end(r), std::ref(f));
        }
    };
#endif

#if !SGCL_RANGES_STD_IOTA
    // out_value_result: where a write stopped and the value after the last
    template<class O, class T>
    struct OutValueResult {
        [[no_unique_address]] O out;
        [[no_unique_address]] T value;

        template<class O2, class T2>
        requires std::convertible_to<const O&, O2> && std::convertible_to<const T&, T2>
        constexpr operator OutValueResult<O2, T2>() const& {
            return {out, value};
        }

        template<class O2, class T2>
        requires std::convertible_to<O, O2> && std::convertible_to<T, T2>
        constexpr operator OutValueResult<O2, T2>() && {
            return {std::move(out), std::move(value)};
        }
    };

    struct IotaFn {
        template<std::input_or_output_iterator O, std::sentinel_for<O> S, std::weakly_incrementable T>
        requires std::indirectly_writable<O, const T&>
        constexpr OutValueResult<O, T> operator()(O first, S last, T value) const {
            while (first != last) {
                *first = std::as_const(value);
                ++first;
                ++value;
            }
            return {std::move(first), std::move(value)};
        }

        template<std::weakly_incrementable T, std::ranges::output_range<const T&> R>
        constexpr OutValueResult<std::ranges::borrowed_iterator_t<R>, T> operator()(R&& r, T value) const {
            return (*this)(std::ranges::begin(r), std::ranges::end(r), std::move(value));
        }
    };
#endif
}
