//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/type_info.h>
#include <sgcl/core/family.h>
#include <sgcl/core/less.h>
#include <sgcl/core/req.h>

#include <algorithm>
#include <compare>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <memory>
#include <numeric>
#include <ranges>
#include <type_traits>
#include <vector>

// The any-equal pass of _last_index_blocks over a block of 64: the loop
// vectorizer's OR-tree with one reduction (16 elements an iteration), not
// the full unroll and the SLP's four reductions clang takes on its own
// over a pointer loop of a known trip count (one block 3.3 ns against
// 4.6 on arm64, measured in the second fix round of DESIGN 755)
#if defined(__clang__)
#define SGCL_CONTAINER_OPS_ANY_LOOP _Pragma("clang loop vectorize(enable) interleave_count(4) unroll(disable)")
#else
#define SGCL_CONTAINER_OPS_ANY_LOOP
#endif

namespace sgcl::inline v1::detail {
    // The stable sort of elements that hold tracked pointers: the standard's
    // stable_sort moves them into a buffer of operator new, memory the
    // collector never scans (The rules, 1). Here the positions are sorted
    // instead — plain numbers, in a plain buffer — by std::stable_sort,
    // and the elements are then moved once each into place along the
    // cycles of that permutation, one of them at a time in a local on the
    // stack. O(n log n) comparisons and n moves: faster than the standard's
    // on the elements themselves, whose moves cost a write barrier each.
    template<class It, class Less>
    void stable_sort_by_positions(It first, It last, Less& less) {
        size_t n = size_t(last - first);
        std::vector<size_t> order(n);
        std::iota(order.begin(), order.end(), size_t(0));
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return less(first[a], first[b]); });
        // order[j] is the position of the element that goes to j
        for (size_t i = 0; i < n; ++i) {
            if (order[i] == i) {
                continue;
            }
            auto held = std::move(first[i]);
            size_t j = i;
            for (;;) {
                size_t k = order[j];
                order[j] = j;
                if (k == i) {
                    first[j] = std::move(held);
                    break;
                }
                first[j] = std::move(first[k]);
                j = k;
            }
        }
    }

    // Whether D's walk may be the sorted range that binary_search,
    // sorted_index_of, lower_bound and upper_bound ask for: not where D
    // names a hasher. A class that names one walks a hash table, as every
    // hash container of std and of this library does (set, multiset,
    // map, multimap, ordered_set, ordered_map, immutable::set,
    // immutable::map): no program orders that walk, or, in the ordered
    // ones, it is the order of insertion, never a sorted one the
    // container keeps, so the four would answer wrong in silence (DESIGN
    // 1463). Asked at the call, where D is complete
    template<class D>
    concept SortableWalk = !requires { typename D::hasher; };
}

namespace sgcl::inline v1::mixin {
    // container_ops<D, T>: the one provider of the container ladder —
    // family::enumerable, bidirectional, random_access, contiguous,
    // sequence and ordered (family.h; DESIGN 734, 755; MIXINS.md §6) — as
    // members of every container of the library that iterates, over D's
    // begin() and end(). D is the final class, T its element type (what
    // begin() gives, value_type); the class declares its families in its
    // `families` line, and this provider declares nothing. What it gives:
    // the questions asked of the elements (find_if, find_index, exists,
    // all, count_of, for_each; contains, index_of, last_index_of for
    // elements with ==; min, max for elements with <), the order of the
    // whole range (is_sorted; binary_search, sorted_index_of, lower_bound
    // and upper_bound where the walk may be sorted, not on a class that
    // names a hasher: detail::SortableWalk above; and the sorts where the
    // class declares family::sequence and its iterator is random
    // access) and the writes over it (fill,
    // reverse, where the class declares family::sequence). Every condition
    // is on a method, never on the class (requires, checked at the call:
    // T may be incomplete when the class is instantiated, a node holding a
    // vector<node>): a container of a type without == exists, only its
    // contains does not compile; a method that takes a predicate, a
    // comparator or a key asks nothing of the element. The faster path is
    // chosen by what D's iterators are (if constexpr on the iterator
    // concepts: last_index_of walks from the back in blocks of 64 where
    // the iterator is contiguous, element by element where it is
    // bidirectional, the binary searches are O(log n) where it is random
    // access), never by a chain of bases. The order without a comparator
    // is sgcl::less<> (less.h): char as unsigned char, as the text's. A
    // container whose own answer is better hides the provider's with a
    // method of the same name — every overload of the name with it, since
    // a constrained overload of the base and an unconstrained one of the
    // class would be ambiguous (a sorted_set's contains by the key and its
    // min as *begin(), a list's sort on the nodes). Each method is noexcept
    // as far as what it calls is: the element's == or <, the function
    // given (and its copy), a sort's moves and swaps. A provider: a static
    // interface, no virtual method, no state; its default constructor
    // public (an aggregate class of the program initializes its base with
    // braces) and defaulted; the one check, that the class gives begin()
    // and end(), at the first method used, where the class is complete
    // (not in the constructor: _begin() below says why); its copy
    // constructor and assignment protected (never
    // taken by value, DESIGN 731); its own type compares equal to itself
    // (DESIGN 674), so that a defaulted == or <=> of a class of the
    // program, which compares its base subobjects, works beside it. The
    // return types are named, none deduced: a result that depends on the
    // class is computed at the call through U = D (D is not complete when
    // its base is instantiated). The operators == and <=> of two containers
    // are mixin::comparable's (comparable.h), which a container derives
    // beside this one when its iteration order is a value.
    template<class D, class T>
    class container_ops {
    public:
        // What find_if gives for an iterator It: a pointer to the element,
        // or, where It gives values (range(n), the runes of a text), the
        // value found in an optional
        template<class It>
        using found = detail::Found<It>;

        container_ops() = default;

        // Searching by a predicate: the position of the first element
        // accepted (npos when none), a pointer to it (null when none). A
        // range whose iterator gives values, not elements (range(n), the
        // runes of a text), has no element to point to: find_if gives the
        // value found in an optional (empty when none), tested and read in
        // one if as the pointer is
        template<class Pred>
        SGCL_INLINE_HOT constexpr size_t find_index(Pred pred) const noexcept(detail::nothrow_callback<Pred, detail::ElementReference<const D>>) requires detail::ElementPredicate<Pred, D> {
            auto it = std::ranges::find_if(_begin(), _end(), pred);
            return it == _end() ? npos : size_t(std::ranges::distance(_begin(), it));
        }

        template<class Pred, class U = D>
        SGCL_INLINE_HOT constexpr found<std::ranges::iterator_t<U&>> find_if(Pred pred) noexcept(detail::nothrow_callback<Pred, detail::ElementReference<D>> && detail::nothrow_found<std::ranges::iterator_t<D&>>) requires detail::ElementPredicate<Pred, D> {
            return _found(std::ranges::find_if(_begin(), _end(), pred), _end());
        }

        template<class Pred, class U = D>
        SGCL_INLINE_HOT constexpr found<std::ranges::iterator_t<const U&>> find_if(Pred pred) const noexcept(detail::nothrow_callback<Pred, detail::ElementReference<const D>> && detail::nothrow_found<std::ranges::iterator_t<const D&>>) requires detail::ElementPredicate<Pred, D> {
            return _found(std::ranges::find_if(_begin(), _end(), pred), _end());
        }

        // Whether some element satisfies the predicate; whether every one
        // does; how many do
        template<class Pred>
        SGCL_INLINE_HOT constexpr bool exists(Pred pred) const noexcept(detail::nothrow_callback<Pred, detail::ElementReference<const D>>) requires detail::ElementPredicate<Pred, D> {
            return std::ranges::find_if(_begin(), _end(), pred) != _end();
        }

        template<class Pred>
        SGCL_INLINE_HOT constexpr bool all(Pred pred) const noexcept(detail::nothrow_callback<Pred, detail::ElementReference<const D>>) requires detail::ElementPredicate<Pred, D> {
            return std::ranges::all_of(_begin(), _end(), pred);
        }

        template<class Pred>
        SGCL_INLINE_HOT constexpr size_t count_of(Pred pred) const noexcept(detail::nothrow_callback<Pred, detail::ElementReference<const D>>) requires detail::ElementPredicate<Pred, D> {
            return size_t(std::ranges::count_if(_begin(), _end(), pred));
        }

        // Visiting
        template<class F>
        SGCL_INLINE_HOT constexpr void for_each(F f) noexcept(detail::nothrow_callback<F, detail::ElementReference<D>>) requires detail::ElementVisitor<F, D> {
            std::ranges::for_each(_begin(), _end(), f);
        }

        template<class F>
        SGCL_INLINE_HOT constexpr void for_each(F f) const noexcept(detail::nothrow_callback<F, detail::ElementReference<const D>>) requires detail::ElementVisitor<F, const D> {
            std::ranges::for_each(_begin(), _end(), f);
        }

        // Searching by a value: elements that compare equal
        SGCL_INLINE_HOT constexpr bool contains(const auto& value) const noexcept(detail::nothrow_equal<T, std::remove_cvref_t<decltype(value)>>) requires req::equatable<T> {
            return std::ranges::find(_begin(), _end(), value) != _end();
        }

        // The position of the first element equal to value, npos when none
        SGCL_INLINE_HOT constexpr size_t index_of(const auto& value) const noexcept(detail::nothrow_equal<T, std::remove_cvref_t<decltype(value)>>) requires req::equatable<T> {
            auto it = std::ranges::find(_begin(), _end(), value);
            return it == _end() ? npos : size_t(std::ranges::distance(_begin(), it));
        }

        // The position of the last element equal to value, npos when none.
        // On a contiguous range (a vector, an array, a slice, a flat_set)
        // of scalar elements with a scalar value (arithmetic, enumeration,
        // pointer) and more than 64 elements, _last_index_blocks, out of
        // line so that this body stays the short one clang inlines: from
        // the back in blocks of 64 — an any-equal pass over the block (a
        // vectorized reduction, no early exit), then, inside the block
        // that has one, the sub-blocks of 16 from the back, an any-pass
        // each, and the one with the hit walked backward to it. Every
        // other contiguous range — at most 64 elements, or a class element
        // or value (a vector<string> with a literal or a string, a struct
        // with ==) whatever its length — is walked forward once keeping
        // the last hit, the base's loop, inlined here (clang vectorizes
        // the scalar one): a class's == is a call no pass vectorizes, and
        // a literal's compare folds into the inlined walk — out of line it
        // cost 6-7 times the base on 70 strings and warned -Wpass-failed
        // (the re-review of 2026-10-26, findings 2 and 1). Measured
        // through this provider against the forward walk (DESIGN 755,
        // second and third addenda): vector<int> of 65 elements 0.75 for a
        // value at position 1, 0.52 at 32, 0.33 at 64, 0.36 absent; 1024
        // elements 0.38 at the front, 0.20 in the middle, 0.035 at the
        // back, 0.37 absent; vector<int*> of 1024 0.065 at the back, of
        // 64 1.02 (the forward walk and the length test); vector<string>
        // of 70 with a literal 1.00 at the front, at the back and absent,
        // with a string 1.00. On a bidirectional range whose memory
        // is not contiguous (a list, a deque, a sorted_set, the runes:
        // nothing vectorizes there, two passes would cost more than one)
        // from the back element by element, stopping at the first hit; a
        // walk of the whole range keeping the last hit otherwise (a
        // forward_list)
        constexpr size_t last_index_of(const auto& value) const noexcept(detail::nothrow_equal<T, std::remove_cvref_t<decltype(value)>>) requires req::equatable<T> {
            using V = std::remove_cvref_t<decltype(value)>;
            if constexpr (detail::Contiguous<const D>) {
                auto first = std::to_address(_begin());
                auto end = first + (_end() - _begin());
                if constexpr (std::is_scalar_v<T> && std::is_scalar_v<V>) {
                    if (end - first > LastIndexBlock) {
                        return _last_index_blocks<V>(first, end, value);
                    }
                }
                size_t found = npos, i = 0;
                for (auto it = first; it != end; ++it, ++i) {
                    if (*it == value) {
                        found = i;
                    }
                }
                return found;
            } else if constexpr (detail::Bidirectional<const D>) {
                auto first = _begin();
                for (auto it = _end(); it != first;) {
                    --it;
                    if (*it == value) {
                        return size_t(std::ranges::distance(first, it));
                    }
                }
                return npos;
            } else {
                size_t found = npos, i = 0;
                for (auto it = _begin(); it != _end(); ++it, ++i) {
                    if (*it == value) {
                        found = i;
                    }
                }
                return found;
            }
        }

        // The smallest and the largest element: undefined on an empty
        // range, as front(); by sgcl::less<>, or by the comparator given.
        // A reference into the range, or a value where the iterator gives
        // values (range(n))
        template<class U = D>
        SGCL_INLINE_HOT constexpr std::ranges::range_reference_t<const U> min() const noexcept(detail::nothrow_less<T>) requires req::comparable<T> {
            return *std::ranges::min_element(_begin(), _end(), less<>{});
        }

        template<class Compare, class U = D>
        SGCL_INLINE_HOT constexpr std::ranges::range_reference_t<const U> min(Compare cmp) const noexcept(detail::nothrow_callback<Compare, detail::ElementReference<const D>, detail::ElementReference<const D>>) requires detail::ElementOrder<Compare, D> {
            return *std::ranges::min_element(_begin(), _end(), cmp);
        }

        template<class U = D>
        SGCL_INLINE_HOT constexpr std::ranges::range_reference_t<const U> max() const noexcept(detail::nothrow_less<T>) requires req::comparable<T> {
            return *std::ranges::max_element(_begin(), _end(), less<>{});
        }

        template<class Compare, class U = D>
        SGCL_INLINE_HOT constexpr std::ranges::range_reference_t<const U> max(Compare cmp) const noexcept(detail::nothrow_callback<Compare, detail::ElementReference<const D>, detail::ElementReference<const D>>) requires detail::ElementOrder<Compare, D> {
            return *std::ranges::max_element(_begin(), _end(), cmp);
        }

        // The order of the whole range (family::ordered): whether it is
        // sorted, by sgcl::less<> or by the comparator given
        SGCL_INLINE_HOT constexpr bool is_sorted() const noexcept(detail::nothrow_less<T>) requires req::comparable<T> {
            return std::ranges::is_sorted(_begin(), _end(), less<>{});
        }

        template<class Compare>
        SGCL_INLINE_HOT constexpr bool is_sorted(Compare cmp) const noexcept(detail::nothrow_callback<Compare, detail::ElementReference<const D>, detail::ElementReference<const D>>) requires detail::ElementOrder<Compare, D> {
            return std::ranges::is_sorted(_begin(), _end(), cmp);
        }

        // On a sorted range (by sgcl::less<>, or by the comparator given):
        // whether the value is there, its position (npos when not), the
        // first position not less than it and the first greater; O(log n)
        // comparisons, and O(log n) steps of the iterator on a
        // random-access range, O(n) steps otherwise. Every form only where
        // D's walk may be that range (detail::SortableWalk: not on a class
        // that names a hasher, a hash container, whose walk no program
        // sorts; is_sorted above stays on every class)
        SGCL_INLINE_HOT constexpr bool binary_search(const auto& value) const noexcept(detail::nothrow_less<T, std::remove_cvref_t<decltype(value)>> && detail::nothrow_less<std::remove_cvref_t<decltype(value)>, T>) requires req::comparable<T> && detail::SortableWalk<D> {
            return std::ranges::binary_search(_begin(), _end(), value, less<>{});
        }

        template<class Compare>
        SGCL_INLINE_HOT constexpr bool binary_search(const auto& value, Compare cmp) const noexcept(detail::nothrow_callback<Compare, detail::ElementReference<const D>, const std::remove_cvref_t<decltype(value)>&> && detail::nothrow_callback<Compare, const std::remove_cvref_t<decltype(value)>&, detail::ElementReference<const D>>) requires detail::ElementOrder<Compare, D> && detail::SortableWalk<D> {
            return std::ranges::binary_search(_begin(), _end(), value, cmp);
        }

        SGCL_INLINE_HOT constexpr size_t sorted_index_of(const auto& value) const noexcept(detail::nothrow_less<T, std::remove_cvref_t<decltype(value)>> && detail::nothrow_less<std::remove_cvref_t<decltype(value)>, T>) requires req::comparable<T> && detail::SortableWalk<D> {
            auto it = std::ranges::lower_bound(_begin(), _end(), value, less<>{});
            return it != _end() && !less<>{}(value, *it) ? size_t(std::ranges::distance(_begin(), it)) : npos;
        }

        template<class Compare>
        SGCL_INLINE_HOT constexpr size_t sorted_index_of(const auto& value, Compare cmp) const noexcept(detail::nothrow_callback<Compare, detail::ElementReference<const D>, const std::remove_cvref_t<decltype(value)>&> && detail::nothrow_callback<Compare, const std::remove_cvref_t<decltype(value)>&, detail::ElementReference<const D>>) requires detail::ElementOrder<Compare, D> && detail::SortableWalk<D> {
            auto it = std::ranges::lower_bound(_begin(), _end(), value, cmp);
            return it != _end() && !cmp(value, *it) ? size_t(std::ranges::distance(_begin(), it)) : npos;
        }

        template<class U = D>
        SGCL_INLINE_HOT constexpr std::ranges::iterator_t<U&> lower_bound(const auto& value) noexcept(detail::nothrow_less<T, std::remove_cvref_t<decltype(value)>> && detail::nothrow_less<std::remove_cvref_t<decltype(value)>, T>) requires req::comparable<T> && detail::SortableWalk<D> {
            return std::ranges::lower_bound(_begin(), _end(), value, less<>{});
        }

        template<class U = D>
        SGCL_INLINE_HOT constexpr std::ranges::iterator_t<const U&> lower_bound(const auto& value) const noexcept(detail::nothrow_less<T, std::remove_cvref_t<decltype(value)>> && detail::nothrow_less<std::remove_cvref_t<decltype(value)>, T>) requires req::comparable<T> && detail::SortableWalk<D> {
            return std::ranges::lower_bound(_begin(), _end(), value, less<>{});
        }

        template<class Compare, class U = D>
        SGCL_INLINE_HOT constexpr std::ranges::iterator_t<U&> lower_bound(const auto& value, Compare cmp) noexcept(detail::nothrow_callback<Compare, detail::ElementReference<D>, const std::remove_cvref_t<decltype(value)>&> && detail::nothrow_callback<Compare, const std::remove_cvref_t<decltype(value)>&, detail::ElementReference<D>>) requires detail::ElementOrder<Compare, D> && detail::SortableWalk<D> {
            return std::ranges::lower_bound(_begin(), _end(), value, cmp);
        }

        template<class Compare, class U = D>
        SGCL_INLINE_HOT constexpr std::ranges::iterator_t<const U&> lower_bound(const auto& value, Compare cmp) const noexcept(detail::nothrow_callback<Compare, detail::ElementReference<const D>, const std::remove_cvref_t<decltype(value)>&> && detail::nothrow_callback<Compare, const std::remove_cvref_t<decltype(value)>&, detail::ElementReference<const D>>) requires detail::ElementOrder<Compare, D> && detail::SortableWalk<D> {
            return std::ranges::lower_bound(_begin(), _end(), value, cmp);
        }

        template<class U = D>
        SGCL_INLINE_HOT constexpr std::ranges::iterator_t<U&> upper_bound(const auto& value) noexcept(detail::nothrow_less<T, std::remove_cvref_t<decltype(value)>> && detail::nothrow_less<std::remove_cvref_t<decltype(value)>, T>) requires req::comparable<T> && detail::SortableWalk<D> {
            return std::ranges::upper_bound(_begin(), _end(), value, less<>{});
        }

        template<class U = D>
        SGCL_INLINE_HOT constexpr std::ranges::iterator_t<const U&> upper_bound(const auto& value) const noexcept(detail::nothrow_less<T, std::remove_cvref_t<decltype(value)>> && detail::nothrow_less<std::remove_cvref_t<decltype(value)>, T>) requires req::comparable<T> && detail::SortableWalk<D> {
            return std::ranges::upper_bound(_begin(), _end(), value, less<>{});
        }

        template<class Compare, class U = D>
        SGCL_INLINE_HOT constexpr std::ranges::iterator_t<U&> upper_bound(const auto& value, Compare cmp) noexcept(detail::nothrow_callback<Compare, detail::ElementReference<D>, const std::remove_cvref_t<decltype(value)>&> && detail::nothrow_callback<Compare, const std::remove_cvref_t<decltype(value)>&, detail::ElementReference<D>>) requires detail::ElementOrder<Compare, D> && detail::SortableWalk<D> {
            return std::ranges::upper_bound(_begin(), _end(), value, cmp);
        }

        template<class Compare, class U = D>
        SGCL_INLINE_HOT constexpr std::ranges::iterator_t<const U&> upper_bound(const auto& value, Compare cmp) const noexcept(detail::nothrow_callback<Compare, detail::ElementReference<const D>, const std::remove_cvref_t<decltype(value)>&> && detail::nothrow_callback<Compare, const std::remove_cvref_t<decltype(value)>&, detail::ElementReference<const D>>) requires detail::ElementOrder<Compare, D> && detail::SortableWalk<D> {
            return std::ranges::upper_bound(_begin(), _end(), value, cmp);
        }

        // Sorting in place, where the class declares family::sequence (its
        // elements can be written) and its iterator is random access: by
        // sgcl::less<>, by a comparator, or by a key taken from the element
        // (v.sort_by(&item::name)). The linked lists have a sort of their
        // own, on the nodes, which hides these.
        SGCL_INLINE_HOT constexpr void sort() noexcept(detail::nothrow_permutable<T> && detail::nothrow_less<T>) requires req::comparable<T> && req::declares<D, family::sequence<>> && detail::RandomAccess<D> {
            std::ranges::sort(_begin(), _end(), less<>{});
        }

        template<class Compare>
        SGCL_INLINE_HOT constexpr void sort(Compare cmp) noexcept(detail::nothrow_permutable<T> && detail::nothrow_callback<Compare, detail::ElementReference<D>, detail::ElementReference<D>>) requires detail::ElementOrder<Compare, D> && req::declares<D, family::sequence<>> && detail::RandomAccess<D> {
            std::ranges::sort(_begin(), _end(), cmp);
        }

        template<class Proj>
        SGCL_INLINE_HOT constexpr void sort_by(Proj proj) noexcept(detail::nothrow_permutable<T> && detail::nothrow_callback<Proj, detail::ElementReference<D>> && detail::nothrow_less<std::remove_cvref_t<std::invoke_result_t<Proj&, detail::ElementReference<D>>>>) requires detail::ElementKey<Proj, const D> && req::declares<D, family::sequence<>> && detail::RandomAccess<D> {
            std::ranges::sort(_begin(), _end(), less<>{}, proj);
        }

        // Stable; elements that may hold tracked pointers are sorted by
        // their positions (detail::stable_sort_by_positions), any other by
        // the standard's
        SGCL_INLINE_HOT void stable_sort() noexcept(detail::nothrow_permutable<T> && detail::nothrow_less<T>) requires req::comparable<T> && req::declares<D, family::sequence<>> && detail::RandomAccess<D> {
            less<> cmp;
            _stable_sort(cmp);
        }

        template<class Compare>
        SGCL_INLINE_HOT void stable_sort(Compare cmp) noexcept(detail::nothrow_permutable<T> && detail::nothrow_callback<Compare, detail::ElementReference<D>, detail::ElementReference<D>>) requires detail::ElementOrder<Compare, D> && req::declares<D, family::sequence<>> && detail::RandomAccess<D> {
            _stable_sort(cmp);
        }

        // The writes over every element (family::sequence): a value the
        // elements are assignable from; the order turned round, where the
        // iterator walks backwards. The linked lists have their own
        // reverse, on the nodes, which hides this one.
        template<class V>
        SGCL_INLINE_HOT constexpr void fill(const V& value) noexcept(std::is_nothrow_assignable_v<detail::ElementReference<D>, const V&>) requires std::is_assignable_v<detail::ElementReference<D>, const V&> && req::declares<D, family::sequence<>> {
            std::ranges::fill(_begin(), _end(), value);
        }

        SGCL_INLINE_HOT constexpr void reverse() noexcept(std::is_nothrow_swappable_v<T>) requires req::declares<D, family::sequence<>> && detail::Bidirectional<D> {
            std::ranges::reverse(_begin(), _end());
        }

        // The provider's own type against itself: always equal, what the
        // defaulted == or <=> of a class of the program compares its base
        // subobject by (DESIGN 674, MIXINS.md §7)
        template<class B> requires std::same_as<B, container_ops>
        friend constexpr bool operator==(const B&, const B&) noexcept { return true; }
        template<class B> requires std::same_as<B, container_ops>
        friend constexpr std::strong_ordering operator<=>(const B&, const B&) noexcept { return std::strong_ordering::equal; }

    protected:
        container_ops(const container_ops&) = default;
        container_ops& operator=(const container_ops&) = default;

    private:
        // The block walk of last_index_of over a contiguous range longer
        // than LastIndexBlock (above); [first, end) are the addresses of
        // D's elements (std::to_address of its contiguous iterators: an
        // iterator object with a destructor would be passed in memory,
        // with a spill and a frame in the caller's short path), held by
        // the caller for the whole call, never kept. Inside the block
        // that has a hit, the sub-blocks of LastIndexSubBlock are asked
        // from the back, an any-equal reduction each, and the one that
        // has it is walked backward element by element to the last hit:
        // at most 64 + 64 vectorized visits and 16 scalar ones whatever
        // the position, against the forward pass over the whole block
        // the fix round had, whose 128 visits cost more than the base's
        // one pass for 65–85 elements (the re-review of 2026-10-26,
        // finding 1)
        static constexpr std::ptrdiff_t LastIndexBlock = 64;
        static constexpr std::ptrdiff_t LastIndexSubBlock = 16;

        // Only for a scalar element and a scalar value (an arithmetic type, an
        // enumeration, a pointer: the compares the any-pass vectorizes); a
        // class element or value never comes here (last_index_of walks it
        // forward, inlined: a literal's compare folds there, in this helper
        // it is a call of about 5 ns an element, 6-7 times the base on a
        // vector<string> of 70 — the re-review of 2026-10-26, finding 2 — and
        // the forced vectorization of a compare that is a call warns
        // -Wpass-failed in every optimized build, finding 1). The value by
        // value (a scalar): the caller's short path spills nothing for the
        // call and keeps no frame (a tail call)
        template<class V, class E> requires (std::is_scalar_v<E> && std::is_scalar_v<V>)
        SGCL_NOINLINE static constexpr size_t _last_index_blocks(const E* first, const E* end, V value) noexcept(detail::nothrow_equal<T, V>) {
            do {
                auto begin = end - LastIndexBlock;
                bool any = false;
                SGCL_CONTAINER_OPS_ANY_LOOP
                for (auto it = begin; it != end; ++it) {
                    any |= bool(*it == value);
                }
                if (any) {
                    for (auto sub_end = end; sub_end != begin;) {
                        auto sub = sub_end - LastIndexSubBlock;
                        bool hit = false;
                        for (auto it = sub; it != sub_end; ++it) {
                            hit |= bool(*it == value);
                        }
                        if (hit) {
                            for (auto it = sub_end; it != sub;) {
                                --it;
                                if (*it == value) {
                                    return size_t(it - first);
                                }
                            }
                        }
                        sub_end = sub;
                    }
                    return npos;   // not reached: the any-pass saw the hit one sub-block holds
                }
                end = begin;
            } while (end - first > LastIndexBlock);
            size_t found = npos, i = 0;
            for (auto it = first; it != end; ++it, ++i) {
                if (*it == value) {
                    found = i;
                }
            }
            return found;
        }

        // What find_if gives for the iterator found: a pointer to the
        // element, or the value in an optional where the iterator gives
        // values; the copy of the value the one step that may throw
        template<class It, class End>
        SGCL_INLINE_HOT static constexpr detail::Found<It> _found(It it, End end) noexcept(detail::nothrow_found<It>) {
            if constexpr (std::is_lvalue_reference_v<std::iter_reference_t<It>>) {
                return it == end ? nullptr : &*it;
            } else {
                return it == end ? detail::Found<It>() : detail::Found<It>(*it);
            }
        }

        template<class Compare>
        SGCL_INLINE_HOT void _stable_sort(Compare& cmp) {
            if constexpr (detail::TypeInfo<T>::MayContainTracked) {
                detail::stable_sort_by_positions(_begin(), _end(), cmp);
            } else {
                std::ranges::stable_sort(_begin(), _end(), cmp);
            }
        }

        // The one check, at the first method used, where the class is
        // complete: begin() and end(). Not in the constructor, for two
        // classes of the library (clang 23.1.2 and Apple clang 21 alike;
        // `D() noexcept = default;` alone compiles with a check there):
        // array<T, N> is trivially default constructible, which vector's
        // and inplace_vector's plain paths read, and a constructor with a
        // body is not trivial (tests/containers/array.cpp: "static
        // assertion failed due to requirement
        // 'std::is_trivially_default_constructible_v<sgcl::array<int,
        // 4>>'"); and a constexpr constructor is instantiated in the body
        // of a constructor that a class which is not a template defines in
        // its body, before a begin() declared later has its deduced type:
        // txt::bidi_runs's move constructor ("static assertion failed due
        // to requirement 'requires (const sgcl::txt::bidi_runs &d) {
        // <<error-expression>>; d.end(); }'")
        SGCL_INLINE_HOT constexpr auto _begin() noexcept {
            static_assert(requires(const D& d) { d.begin(); d.end(); }, "sgcl::mixin::container_ops: the class gives no begin() and end() (the contract of family::enumerable)");
            return static_cast<D&>(*this).begin();
        }
        SGCL_INLINE_HOT constexpr auto _end() noexcept { return static_cast<D&>(*this).end(); }
        SGCL_INLINE_HOT constexpr auto _begin() const noexcept {
            static_assert(requires(const D& d) { d.begin(); d.end(); }, "sgcl::mixin::container_ops: the class gives no begin() and end() (the contract of family::enumerable)");
            return static_cast<const D&>(*this).begin();
        }
        SGCL_INLINE_HOT constexpr auto _end() const noexcept { return static_cast<const D&>(*this).end(); }
    };
}
