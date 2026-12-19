//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// views::chunk_by, the library's own (C++23 [range.chunk.by], P2443R1): a
// forward range in runs, a run ending where the predicate is false for two
// neighbours
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/ranges/base.h>

#include <algorithm>
#include <concepts>
#include <iterator>
#include <ranges>
#include <type_traits>
#include <utility>

#if !SGCL_RANGES_STD_CHUNK_BY
namespace sgcl::inline v1::detail {
    template<std::ranges::forward_range V, std::indirect_binary_predicate<std::ranges::iterator_t<V>, std::ranges::iterator_t<V>> Pred>
    requires std::ranges::view<V> && std::is_object_v<Pred>
    class ChunkByView;

    template<class V, class Pred>
    class ChunkByIterator {
        template<std::ranges::forward_range W, std::indirect_binary_predicate<std::ranges::iterator_t<W>, std::ranges::iterator_t<W>> P>
        requires std::ranges::view<W> && std::is_object_v<P>
        friend class ChunkByView;

        using It = std::ranges::iterator_t<V>;

        constexpr ChunkByIterator(ChunkByView<V, Pred>& parent, It current, It next)
        : _parent(std::addressof(parent))
        , _current(std::move(current))
        , _next(std::move(next)) {
        }

    public:
        using value_type = std::ranges::subrange<It>;
        using difference_type = std::ranges::range_difference_t<V>;
        using iterator_category = std::input_iterator_tag;
        using iterator_concept = std::conditional_t<std::ranges::bidirectional_range<V>, std::bidirectional_iterator_tag, std::forward_iterator_tag>;

        ChunkByIterator() = default;

        SGCL_INLINE_HOT constexpr value_type operator*() const {
            return std::ranges::subrange(_current, _next);
        }

        SGCL_INLINE_HOT constexpr ChunkByIterator& operator++() {
            _current = _next;
            _next = _parent->_find_next(_current);
            return *this;
        }

        SGCL_INLINE_HOT constexpr ChunkByIterator operator++(int) {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        SGCL_INLINE_HOT constexpr ChunkByIterator& operator--() requires std::ranges::bidirectional_range<V> {
            _next = _current;
            _current = _parent->_find_prev(_next);
            return *this;
        }

        SGCL_INLINE_HOT constexpr ChunkByIterator operator--(int) requires std::ranges::bidirectional_range<V> {
            auto tmp = *this;
            --*this;
            return tmp;
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const ChunkByIterator& x, const ChunkByIterator& y) {
            return x._current == y._current;
        }

        SGCL_INLINE_HOT friend constexpr bool operator==(const ChunkByIterator& x, std::default_sentinel_t) {
            return x._current == x._next;
        }

    private:
        ChunkByView<V, Pred>* _parent = nullptr;
        It _current = It();
        It _next = It();
    };

    template<std::ranges::forward_range V, std::indirect_binary_predicate<std::ranges::iterator_t<V>, std::ranges::iterator_t<V>> Pred>
    requires std::ranges::view<V> && std::is_object_v<Pred>
    class ChunkByView : public std::ranges::view_interface<ChunkByView<V, Pred>> {
        friend class ChunkByIterator<V, Pred>;

        using It = std::ranges::iterator_t<V>;

    public:
        ChunkByView() requires std::default_initializable<V> && std::default_initializable<Pred> = default;

        constexpr explicit ChunkByView(V base, Pred pred)
        : _base(std::move(base))
        , _pred(std::in_place, std::move(pred)) {
        }

        constexpr V base() const& requires std::copy_constructible<V> {
            return _base;
        }

        constexpr V base() && {
            return std::move(_base);
        }

        constexpr const Pred& pred() const {
            return *_pred;
        }

        // The end of the first run found once and kept (amortized constant
        // begin, as a range's must be)
        constexpr ChunkByIterator<V, Pred> begin() {
            auto first = std::ranges::begin(_base);
            if (!_begin.has_value()) {
                _begin.emplace(_find_next(first));
            }
            return ChunkByIterator<V, Pred>(*this, std::move(first), *_begin);
        }

        constexpr auto end() {
            if constexpr (std::ranges::common_range<V>) {
                return ChunkByIterator<V, Pred>(*this, std::ranges::end(_base), std::ranges::end(_base));
            } else {
                return std::default_sentinel;
            }
        }

    private:
        // The start of the next run: one past the first neighbours the
        // predicate breaks between
        constexpr It _find_next(It current) {
            auto broken = [this]<class A, class B>(A&& a, B&& b) {
                return !bool(std::invoke(*_pred, std::forward<A>(a), std::forward<B>(b)));
            };
            return std::ranges::next(std::ranges::adjacent_find(current, std::ranges::end(_base), broken), 1, std::ranges::end(_base));
        }

        // The start of the run before current (not the range's start): the
        // same search on the elements before it, walked backwards
        constexpr It _find_prev(It current) requires std::ranges::bidirectional_range<V> {
            std::ranges::reverse_view rv(std::ranges::subrange(std::ranges::begin(_base), current));
            auto broken = [this]<class A, class B>(A&& a, B&& b) {
                return !bool(std::invoke(*_pred, std::forward<B>(b), std::forward<A>(a)));
            };
            return std::ranges::prev(std::ranges::adjacent_find(rv, broken).base(), 1, std::ranges::begin(_base));
        }

        V _base = V();
        MovableBox<Pred> _pred;
        NonPropagatingCache<It> _begin;
    };

    template<class R, class Pred>
    ChunkByView(R&&, Pred) -> ChunkByView<std::views::all_t<R>, Pred>;

    struct ChunkByFn {
        template<std::ranges::viewable_range R, class Pred>
        requires requires(R&& r, Pred&& p) { ChunkByView(std::forward<R>(r), std::forward<Pred>(p)); }
        constexpr auto operator()(R&& r, Pred&& pred) const {
            return ChunkByView(std::forward<R>(r), std::forward<Pred>(pred));
        }

        template<class Pred>
        requires (!std::ranges::range<Pred>)
        constexpr auto operator()(Pred&& pred) const {
            return bind_closure<ChunkByFn>(std::forward<Pred>(pred));
        }
    };
}
#endif
