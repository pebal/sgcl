//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/req.h>
#include <sgcl/core/mixin/detail/synth_three_way.h>

#include <algorithm>
#include <compare>
#include <concepts>
#include <ranges>

namespace sgcl::inline v1::mixin {
    // comparable<D, T>: == and <=> of two containers of D, whose element
    // type is T — equal elements in the same order, the lexicographic
    // order of the elements (what the standard sequences and the sorted
    // associative containers have), so that D is req::equatable and
    // req::comparable when its elements are. Each operator exists only for
    // elements that compare, asked at the call (T may be incomplete when
    // the class is instantiated): == for elements with ==, <=> for
    // elements with <=> or with < alone (synth-three-way, a weak ordering,
    // as std's containers). The category of <=> is the element's, computed
    // at the call from the type (detail::ThreeWayResult): strong_ordering
    // for int and for char (two chars compare as unsigned chars: RULES §5
    // "char order", DESIGN 719, the order of sgcl::less), partial_ordering
    // for double (NaN: unordered), weak_ordering for a type with < alone,
    // what a program's type declares for its own; a type that holds a
    // container of itself declares its own <=> with an explicit category,
    // not auto, as with std. The DESIGN 674 form: B is deduced from both
    // sides and must be D itself, so that D's own non-template operator
    // wins by overload resolution (immutable::vector's == with its
    // same-trie shortcut beside this <=>; a non-template friend of the
    // same signature in the provider would be ambiguous with it) and a
    // class derived from D compares through no operator of the base
    // (nothing gained silently). A container whose iteration order is no
    // value (the hash containers) does not derive this provider; a
    // character slice compares as text (mixin::text) and does not derive it
    // either. Not noexcept even for elements whose comparison is, as std's
    // containers': a value whose defaulted == compares a container of
    // itself (a tree) would need its own exception specification to
    // compute this one's. The provider's own type compares equal to
    // itself (DESIGN 674), so that a defaulted == or <=> of a class of the
    // program works beside it. Its default constructor is public (an
    // aggregate class of the program initializes its base with braces), its
    // copy constructor and assignment protected (DESIGN 731).
    template<class D, class T>
    class comparable {
    public:
        // The sizes first where a container knows its size and the walk
        // does not (a list): std::equal compares the distance itself for
        // random access, a walk of two lists would compare the elements
        // up to the end of the shorter
        template<class B> requires std::same_as<B, D> && req::equatable<T>
        SGCL_INLINE_HOT friend constexpr bool operator==(const B& a, const B& b) {
            if constexpr (std::ranges::sized_range<const B> && !std::ranges::random_access_range<const B>) {
                if (std::ranges::size(a) != std::ranges::size(b)) {
                    return false;
                }
            }
            return std::equal(a.begin(), a.end(), b.begin(), b.end());
        }

        template<class B, class U = T> requires std::same_as<B, D> && req::comparable<U>
        SGCL_INLINE_HOT friend constexpr typename detail::ThreeWayResult<U>::type operator<=>(const B& a, const B& b) {
            return std::lexicographical_compare_three_way(a.begin(), a.end(), b.begin(), b.end(), detail::ThreeWay{});
        }

        // The provider's own type against itself: always equal, what the
        // defaulted == or <=> of a class of the program compares its base
        // subobject by (DESIGN 674, MIXINS.md §7)
        template<class B> requires std::same_as<B, comparable>
        friend constexpr bool operator==(const B&, const B&) noexcept { return true; }
        template<class B> requires std::same_as<B, comparable>
        friend constexpr std::strong_ordering operator<=>(const B&, const B&) noexcept { return std::strong_ordering::equal; }

        comparable() = default;

    protected:
        comparable(const comparable&) = default;
        comparable& operator=(const comparable&) = default;
    };
}
