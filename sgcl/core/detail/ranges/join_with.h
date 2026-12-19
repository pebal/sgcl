//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// views::join_with, the library's own (C++23 [range.join.with], P2441R2):
// the inner ranges of a range of ranges one after another, a pattern
// between each two. The wording keeps the iterator into the pattern and the
// one into an inner range in a variant; here both stand side by side with a
// flag of which one is current, so that no iterator holding a tracked word
// ever shares its place with another (aliases.h)
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/ranges/base.h>

#include <concepts>
#include <iterator>
#include <ranges>
#include <type_traits>

#if !SGCL_RANGES_STD_JOIN_WITH
namespace sgcl::inline v1::detail {
    template<class R, class P>
    concept CompatibleJoinableRanges = std::common_with<std::ranges::range_value_t<R>, std::ranges::range_value_t<P>>
        && std::common_reference_with<std::ranges::range_reference_t<R>, std::ranges::range_reference_t<P>>
        && std::common_reference_with<std::ranges::range_rvalue_reference_t<R>, std::ranges::range_rvalue_reference_t<P>>;

    template<class R>
    concept BidirectionalCommon = std::ranges::bidirectional_range<R> && std::ranges::common_range<R>;

    template<std::ranges::input_range V, std::ranges::forward_range Pattern>
    requires std::ranges::view<V> && std::ranges::input_range<std::ranges::range_reference_t<V>> && std::ranges::view<Pattern>
          && CompatibleJoinableRanges<std::ranges::range_reference_t<V>, Pattern>
    class JoinWithView;

    // The outer iterator, kept in the view for a single-pass outer range
    // (its iterator cannot be copied into the iterator); the inner range,
    // kept in the view when the outer one gives it by value
    template<class Iterator, bool>
    struct JoinWithOuter {
        NonPropagatingCache<Iterator> outer;
    };

    template<class Iterator>
    struct JoinWithOuter<Iterator, true> {
    };

    template<class Inner, bool>
    struct JoinWithInner {
        NonPropagatingCache<std::remove_cv_t<Inner>> inner;
    };

    template<class Inner>
    struct JoinWithInner<Inner, true> {
    };

    template<class V, class Pattern, bool Const>
    struct JoinWithCategory {
    };

    template<class V, class Pattern, bool Const>
    requires std::is_reference_v<std::ranges::range_reference_t<MaybeConst<Const, V>>>
          && std::ranges::forward_range<MaybeConst<Const, V>> && std::ranges::forward_range<std::ranges::range_reference_t<MaybeConst<Const, V>>>
    struct JoinWithCategory<V, Pattern, Const> {
        static auto _category() noexcept {
            using Base = MaybeConst<Const, V>;
            using InnerBase = std::ranges::range_reference_t<Base>;
            using PatternBase = MaybeConst<Const, Pattern>;
            using OuterC = typename std::iterator_traits<std::ranges::iterator_t<Base>>::iterator_category;
            using InnerC = typename std::iterator_traits<std::ranges::iterator_t<InnerBase>>::iterator_category;
            using PatternC = typename std::iterator_traits<std::ranges::iterator_t<PatternBase>>::iterator_category;
            if constexpr (!std::is_reference_v<std::common_reference_t<std::iter_reference_t<std::ranges::iterator_t<InnerBase>>, std::iter_reference_t<std::ranges::iterator_t<PatternBase>>>>) {
                return std::input_iterator_tag();
            } else if constexpr (std::derived_from<OuterC, std::bidirectional_iterator_tag> && std::derived_from<InnerC, std::bidirectional_iterator_tag>
                              && std::derived_from<PatternC, std::bidirectional_iterator_tag> && std::ranges::common_range<InnerBase> && std::ranges::common_range<PatternBase>) {
                return std::bidirectional_iterator_tag();
            } else if constexpr (std::derived_from<OuterC, std::forward_iterator_tag> && std::derived_from<InnerC, std::forward_iterator_tag>
                              && std::derived_from<PatternC, std::forward_iterator_tag>) {
                return std::forward_iterator_tag();
            } else {
                return std::input_iterator_tag();
            }
        }

        using iterator_category = decltype(_category());
    };

    template<class V, class Pattern, bool Const>
    class JoinWithIterator : public JoinWithCategory<V, Pattern, Const> {
        template<class, class, bool>
        friend class JoinWithIterator;

        template<class, class, bool>
        friend class JoinWithSentinel;

        template<std::ranges::input_range W, std::ranges::forward_range P>
        requires std::ranges::view<W> && std::ranges::input_range<std::ranges::range_reference_t<W>> && std::ranges::view<P>
              && CompatibleJoinableRanges<std::ranges::range_reference_t<W>, P>
        friend class JoinWithView;

        using Parent = MaybeConst<Const, JoinWithView<V, Pattern>>;
        using Base = MaybeConst<Const, V>;
        using InnerBase = std::ranges::range_reference_t<Base>;
        using PatternBase = MaybeConst<Const, Pattern>;
        using OuterIter = std::ranges::iterator_t<Base>;
        using InnerIter = std::ranges::iterator_t<InnerBase>;
        using PatternIter = std::ranges::iterator_t<PatternBase>;
        static constexpr bool RefIsGlvalue = std::is_reference_v<InnerBase>;
        static constexpr bool ForwardOuter = std::ranges::forward_range<Base>;

        static auto _concept() noexcept {
            if constexpr (RefIsGlvalue && std::ranges::bidirectional_range<Base> && BidirectionalCommon<InnerBase> && BidirectionalCommon<PatternBase>) {
                return std::bidirectional_iterator_tag();
            } else if constexpr (RefIsGlvalue && std::ranges::forward_range<Base> && std::ranges::forward_range<InnerBase>) {
                return std::forward_iterator_tag();
            } else {
                return std::input_iterator_tag();
            }
        }

        // The outer iterator, held here for a forward outer range
        template<class It, bool>
        struct OuterHere {
            It it = It();
        };

        template<class It>
        struct OuterHere<It, false> {
        };

        constexpr JoinWithIterator(Parent& parent, OuterIter outer) requires ForwardOuter
        : _parent(std::addressof(parent))
        , _outer{std::move(outer)} {
            if (_outer.it != std::ranges::end(_parent->_base)) {
                _inner.emplace(std::ranges::begin(_update_inner()));
                _in_pattern = false;
                _satisfy();
            }
        }

        constexpr explicit JoinWithIterator(Parent& parent) requires (!ForwardOuter)
        : _parent(std::addressof(parent)) {
            if (_outer_it() != std::ranges::end(_parent->_base)) {
                _inner.emplace(std::ranges::begin(_update_inner()));
                _in_pattern = false;
                _satisfy();
            }
        }

    public:
        using iterator_concept = decltype(_concept());
        using value_type = std::common_type_t<std::iter_value_t<InnerIter>, std::iter_value_t<PatternIter>>;
        using difference_type = std::common_type_t<std::iter_difference_t<OuterIter>, std::iter_difference_t<InnerIter>, std::iter_difference_t<PatternIter>>;

        JoinWithIterator() = default;

        constexpr JoinWithIterator(JoinWithIterator<V, Pattern, !Const> i)
        requires Const && std::convertible_to<std::ranges::iterator_t<V>, OuterIter> && std::convertible_to<std::ranges::iterator_t<std::ranges::range_reference_t<V>>, InnerIter>
              && std::convertible_to<std::ranges::iterator_t<Pattern>, PatternIter>
        : _parent(i._parent)
        , _outer{std::move(i._outer.it)}
        , _pattern(std::move(i._pattern))
        , _in_pattern(i._in_pattern) {
            if (i._inner) {
                _inner.emplace(std::move(*i._inner));
            }
        }

        // The outer iterator (the sentinel's comparison)
        SGCL_INLINE_HOT constexpr const OuterIter& outer() const noexcept {
            if constexpr (ForwardOuter) {
                return _outer.it;
            } else {
                return *_parent->_outer.outer;
            }
        }

        SGCL_INLINE_HOT constexpr decltype(auto) operator*() const {
            using Reference = std::common_reference_t<std::iter_reference_t<InnerIter>, std::iter_reference_t<PatternIter>>;
            if (_in_pattern) {
                return static_cast<Reference>(*_pattern);
            }
            return static_cast<Reference>(**_inner);
        }

        SGCL_INLINE_HOT constexpr JoinWithIterator& operator++() {
            if (_in_pattern) {
                ++_pattern;
            } else {
                ++*_inner;
            }
            _satisfy();
            return *this;
        }

        SGCL_INLINE_HOT constexpr void operator++(int) {
            ++*this;
        }

        SGCL_INLINE_HOT constexpr JoinWithIterator operator++(int)
        requires RefIsGlvalue && std::forward_iterator<OuterIter> && std::forward_iterator<InnerIter> {
            auto tmp = *this;
            ++*this;
            return tmp;
        }

        // Back over the empty inner ranges and patterns to the element
        // before
        constexpr JoinWithIterator& operator--()
        requires RefIsGlvalue && std::ranges::bidirectional_range<Base> && BidirectionalCommon<InnerBase> && BidirectionalCommon<PatternBase> {
            if (_outer.it == std::ranges::end(_parent->_base)) {
                auto&& inner = *--_outer.it;
                _inner.emplace(std::ranges::end(inner));
                _in_pattern = false;
            }
            while (true) {
                if (_in_pattern) {
                    if (_pattern == std::ranges::begin(_parent->_pattern)) {
                        auto&& inner = *--_outer.it;
                        _inner.emplace(std::ranges::end(inner));
                        _in_pattern = false;
                    } else {
                        break;
                    }
                } else {
                    auto&& inner = *_outer.it;
                    if (*_inner == std::ranges::begin(inner)) {
                        _pattern = std::ranges::end(_parent->_pattern);
                        _in_pattern = true;
                    } else {
                        break;
                    }
                }
            }
            if (_in_pattern) {
                --_pattern;
            } else {
                --*_inner;
            }
            return *this;
        }

        SGCL_INLINE_HOT constexpr JoinWithIterator operator--(int)
        requires RefIsGlvalue && std::ranges::bidirectional_range<Base> && BidirectionalCommon<InnerBase> && BidirectionalCommon<PatternBase> {
            auto tmp = *this;
            --*this;
            return tmp;
        }

        // Equal: the same outer place and the same place in the pattern or
        // the inner range (the variant's equality)
        SGCL_INLINE_HOT friend constexpr bool operator==(const JoinWithIterator& x, const JoinWithIterator& y)
        requires RefIsGlvalue && std::ranges::forward_range<Base> && std::equality_comparable<InnerIter> {
            if (!(x._outer.it == y._outer.it) || x._in_pattern != y._in_pattern) {
                return false;
            }
            if (x._in_pattern) {
                return x._pattern == y._pattern;
            }
            return *x._inner == *y._inner;
        }

        SGCL_INLINE_HOT friend constexpr decltype(auto) iter_move(const JoinWithIterator& x) {
            using RvalueReference = std::common_reference_t<std::iter_rvalue_reference_t<InnerIter>, std::iter_rvalue_reference_t<PatternIter>>;
            if (x._in_pattern) {
                return static_cast<RvalueReference>(std::ranges::iter_move(x._pattern));
            }
            return static_cast<RvalueReference>(std::ranges::iter_move(*x._inner));
        }

        friend constexpr void iter_swap(const JoinWithIterator& x, const JoinWithIterator& y)
        requires std::indirectly_swappable<InnerIter, PatternIter> {
            if (x._in_pattern) {
                if (y._in_pattern) {
                    std::ranges::iter_swap(x._pattern, y._pattern);
                } else {
                    std::ranges::iter_swap(x._pattern, *y._inner);
                }
            } else if (y._in_pattern) {
                std::ranges::iter_swap(*x._inner, y._pattern);
            } else {
                std::ranges::iter_swap(*x._inner, *y._inner);
            }
        }

    private:
        constexpr OuterIter& _outer_it() noexcept {
            if constexpr (ForwardOuter) {
                return _outer.it;
            } else {
                return *_parent->_outer.outer;
            }
        }

        // The inner range of the outer element: the element itself when the
        // outer range gives references, else kept in the view
        constexpr auto& _update_inner() {
            if constexpr (RefIsGlvalue) {
                return static_cast<std::remove_reference_t<InnerBase>&>(*_outer_it());
            } else {
                return _parent->_inner.inner.emplace_deref(_outer_it());
            }
        }

        constexpr auto& _get_inner() {
            if constexpr (RefIsGlvalue) {
                return static_cast<std::remove_reference_t<InnerBase>&>(*_outer_it());
            } else {
                return *_parent->_inner.inner;
            }
        }

        // On to the next element: past an ended pattern into the next inner
        // range, past an ended inner range into the pattern before the next
        constexpr void _satisfy() {
            while (true) {
                if (_in_pattern) {
                    if (_pattern != std::ranges::end(_parent->_pattern)) {
                        break;
                    }
                    _inner.emplace(std::ranges::begin(_update_inner()));
                    _in_pattern = false;
                } else {
                    if (*_inner != std::ranges::end(_get_inner())) {
                        break;
                    }
                    if (++_outer_it() == std::ranges::end(_parent->_base)) {
                        if constexpr (RefIsGlvalue) {
                            _pattern = PatternIter();
                            _inner.reset();
                            _in_pattern = true;
                        }
                        break;
                    }
                    _pattern = std::ranges::begin(_parent->_pattern);
                    _in_pattern = true;
                }
            }
        }

        Parent* _parent = nullptr;
        [[no_unique_address]] OuterHere<OuterIter, ForwardOuter> _outer;
        PatternIter _pattern = PatternIter();
        optional<InnerIter> _inner;
        bool _in_pattern = true;
    };

    template<class V, class Pattern, bool Const>
    class JoinWithSentinel {
        template<class, class, bool>
        friend class JoinWithSentinel;

        template<std::ranges::input_range W, std::ranges::forward_range P>
        requires std::ranges::view<W> && std::ranges::input_range<std::ranges::range_reference_t<W>> && std::ranges::view<P>
              && CompatibleJoinableRanges<std::ranges::range_reference_t<W>, P>
        friend class JoinWithView;

        using Parent = MaybeConst<Const, JoinWithView<V, Pattern>>;
        using Base = MaybeConst<Const, V>;

        constexpr explicit JoinWithSentinel(Parent& parent)
        : _end(std::ranges::end(parent._base)) {
        }

    public:
        JoinWithSentinel() = default;

        constexpr JoinWithSentinel(JoinWithSentinel<V, Pattern, !Const> s) requires Const && std::convertible_to<std::ranges::sentinel_t<V>, std::ranges::sentinel_t<Base>>
        : _end(std::move(s._end)) {
        }

        template<bool OtherConst>
        requires std::sentinel_for<std::ranges::sentinel_t<Base>, std::ranges::iterator_t<MaybeConst<OtherConst, V>>>
        SGCL_INLINE_HOT friend constexpr bool operator==(const JoinWithIterator<V, Pattern, OtherConst>& x, const JoinWithSentinel& y) {
            return x.outer() == y._end;
        }

    private:
        std::ranges::sentinel_t<Base> _end = std::ranges::sentinel_t<Base>();
    };

    template<std::ranges::input_range V, std::ranges::forward_range Pattern>
    requires std::ranges::view<V> && std::ranges::input_range<std::ranges::range_reference_t<V>> && std::ranges::view<Pattern>
          && CompatibleJoinableRanges<std::ranges::range_reference_t<V>, Pattern>
    class JoinWithView : public std::ranges::view_interface<JoinWithView<V, Pattern>> {
        template<class, class, bool>
        friend class JoinWithIterator;

        template<class, class, bool>
        friend class JoinWithSentinel;

        using InnerRng = std::ranges::range_reference_t<V>;

    public:
        JoinWithView() requires std::default_initializable<V> && std::default_initializable<Pattern> = default;

        constexpr explicit JoinWithView(V base, Pattern pattern)
        : _base(std::move(base))
        , _pattern(std::move(pattern)) {
        }

        template<std::ranges::input_range R>
        requires std::constructible_from<V, std::views::all_t<R>>
              && std::constructible_from<Pattern, std::ranges::single_view<std::ranges::range_value_t<InnerRng>>>
        constexpr explicit JoinWithView(R&& r, std::ranges::range_value_t<InnerRng> e)
        : _base(std::views::all(std::forward<R>(r)))
        , _pattern(std::views::single(std::move(e))) {
        }

        constexpr V base() const& requires std::copy_constructible<V> {
            return _base;
        }

        constexpr V base() && {
            return std::move(_base);
        }

        constexpr auto begin() {
            if constexpr (std::ranges::forward_range<V>) {
                constexpr bool UseConst = SimpleView<V> && std::is_reference_v<InnerRng> && SimpleView<Pattern>;
                return JoinWithIterator<V, Pattern, UseConst>(*this, std::ranges::begin(_base));
            } else {
                _outer.outer.emplace(std::ranges::begin(_base));
                return JoinWithIterator<V, Pattern, false>(*this);
            }
        }

        constexpr auto begin() const
        requires std::ranges::forward_range<const V> && std::ranges::forward_range<const Pattern>
              && std::is_reference_v<std::ranges::range_reference_t<const V>> && std::ranges::input_range<std::ranges::range_reference_t<const V>> {
            return JoinWithIterator<V, Pattern, true>(*this, std::ranges::begin(_base));
        }

        constexpr auto end() {
            constexpr bool UseConst = SimpleView<V> && SimpleView<Pattern>;
            if constexpr (std::ranges::forward_range<V> && std::is_reference_v<InnerRng> && std::ranges::forward_range<InnerRng>
                          && std::ranges::common_range<V> && std::ranges::common_range<InnerRng>) {
                return JoinWithIterator<V, Pattern, UseConst>(*this, std::ranges::end(_base));
            } else {
                return JoinWithSentinel<V, Pattern, UseConst>(*this);
            }
        }

        constexpr auto end() const
        requires std::ranges::forward_range<const V> && std::ranges::forward_range<const Pattern>
              && std::is_reference_v<std::ranges::range_reference_t<const V>> && std::ranges::input_range<std::ranges::range_reference_t<const V>> {
            using InnerConstRng = std::ranges::range_reference_t<const V>;
            if constexpr (std::ranges::forward_range<InnerConstRng> && std::ranges::common_range<const V> && std::ranges::common_range<InnerConstRng>) {
                return JoinWithIterator<V, Pattern, true>(*this, std::ranges::end(_base));
            } else {
                return JoinWithSentinel<V, Pattern, true>(*this);
            }
        }

    private:
        V _base = V();
        [[no_unique_address]] JoinWithOuter<std::ranges::iterator_t<V>, std::ranges::forward_range<V>> _outer;
        [[no_unique_address]] JoinWithInner<InnerRng, std::is_reference_v<InnerRng>> _inner;
        Pattern _pattern = Pattern();
    };

    template<class R, class P>
    JoinWithView(R&&, P&&) -> JoinWithView<std::views::all_t<R>, std::views::all_t<P>>;

    template<std::ranges::input_range R>
    JoinWithView(R&&, std::ranges::range_value_t<std::ranges::range_reference_t<R>>)
        -> JoinWithView<std::views::all_t<R>, std::ranges::single_view<std::ranges::range_value_t<std::ranges::range_reference_t<R>>>>;

    struct JoinWithFn {
        template<std::ranges::viewable_range R, class P>
        requires requires(R&& r, P&& p) { JoinWithView(std::forward<R>(r), std::forward<P>(p)); }
        constexpr auto operator()(R&& r, P&& pattern) const {
            return JoinWithView(std::forward<R>(r), std::forward<P>(pattern));
        }

        template<class P>
        constexpr auto operator()(P&& pattern) const {
            return bind_closure<JoinWithFn>(std::forward<P>(pattern));
        }
    };
}
#endif
