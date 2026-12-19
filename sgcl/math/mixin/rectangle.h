//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT

#include <compare>
#include <concepts>

namespace sgcl::inline v1::math::mixin {
    // The provider of family::rectangle (DESIGN 653, 789): a rectangle along
    // the axes (rect, int_rect), x, y, width and height, holding the points
    // with left <= x < right and top <= y < bottom, over what the class gives
    // itself: x and y, right(), bottom() and is_empty(). What it gives is the
    // two questions asked of another rectangle of the same class, whose
    // bodies are the same for floats and for whole pixels (the edges of an
    // int_rect in 64 bits). The rest follows the numbers (an int_rect
    // saturates and wraps where a rect rounds) and stays the classes' own. A
    // class that has a contains of its own (of a point) names this one with
    // `using rectangle::contains;`. The class lists the family in its own
    // line, the provider declares nothing. In the form of MIXINS.md §6: D is
    // the final class, reached by self(); a public default constructor, a
    // protected copy.
    //
    // The comparison (MIXINS.md §7, DESIGN 674): the provider holds nothing,
    // and its == and <=> compare only two provider subobjects of one class,
    // what the class's defaulted == and <=> ask of their base — equal.
    template<class D>
    class rectangle {
    public:
        constexpr rectangle() noexcept = default;

        // Whether the other lies wholly inside; an empty one lies inside
        // none, and none inside an empty one
        SGCL_INLINE_HOT constexpr bool contains(const D& r) const noexcept {
            const D& s = self();
            return !s.is_empty() && !r.is_empty() && r.x >= s.x && r.y >= s.y && r.right() <= s.right() && r.bottom() <= s.bottom();
        }

        // Whether the two share any point; an empty one shares none
        SGCL_INLINE_HOT constexpr bool intersects(const D& r) const noexcept {
            const D& s = self();
            return !s.is_empty() && !r.is_empty() && r.x < s.right() && s.x < r.right() && r.y < s.bottom() && s.y < r.bottom();
        }

        template<class B>
            requires std::same_as<B, rectangle>
        friend constexpr bool operator==(const B&, const B&) noexcept {
            return true;
        }

        template<class B>
            requires std::same_as<B, rectangle>
        friend constexpr std::strong_ordering operator<=>(const B&, const B&) noexcept {
            return std::strong_ordering::equal;
        }

    protected:
        constexpr rectangle(const rectangle&) noexcept = default;
        constexpr rectangle& operator=(const rectangle&) noexcept = default;

    private:
        SGCL_INLINE_HOT constexpr const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}
