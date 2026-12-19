//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT

#include <cmath>
#include <compare>
#include <concepts>

namespace sgcl::inline v1::math::detail {
    // The components of two vectors of one class (family::vec: x and y, then z
    // and w as the class has them) paired by f, in order, into a vector of
    // that class: what a function of a vector does component by component
    // (lerp), written once for every dimension. The result is made as the
    // contract asks it, V{…}: direct-list-initialization, so a class whose
    // constructor of its components is explicit is built as well
    template<class V, class F>
    SGCL_INLINE_HOT constexpr V zip_components(const V& a, const V& b, const F& f) noexcept(noexcept(f(a.x, b.x))) {
        if constexpr (requires { a.w; }) {
            return V{f(a.x, b.x), f(a.y, b.y), f(a.z, b.z), f(a.w, b.w)};
        } else if constexpr (requires { a.z; }) {
            return V{f(a.x, b.x), f(a.y, b.y), f(a.z, b.z)};
        } else {
            return V{f(a.x, b.x), f(a.y, b.y)};
        }
    }
}

namespace sgcl::inline v1::math::mixin {
    // The provider of family::vec (DESIGN 653, 715, 789): a vector of floats
    // (vec2, vec3, vec4, a program's class with the line), over what the
    // class gives itself: dot(v), the difference a - b and the quotient a / k
    // by a float. What it gives is the rest of the shape, the same for every
    // dimension: the length, its square, the distance and the vector
    // normalized. The operators stay the classes' own: arithmetic is what a
    // value requirement asks for, not a family (RULES 4). The class lists
    // the family in its own line, the provider declares nothing. In the form
    // of MIXINS.md §6: D is the final class, reached by self(); a public
    // default constructor, a protected copy (a provider is never taken by
    // value; the class's own copy is unchanged by it).
    //
    // The comparison (MIXINS.md §7, DESIGN 674): the provider holds nothing,
    // and its == and <=> compare only two provider subobjects of one class,
    // what the class's defaulted == and <=> ask of their base — equal. A
    // class without an operator of its own gains none from here, and a class
    // derived from a member compares as the member does.
    template<class D>
    class vec {
    public:
        constexpr vec() noexcept = default;

        SGCL_INLINE_HOT constexpr float length_squared() const noexcept {
            return self().dot(self());
        }

        SGCL_INLINE_HOT float length() const noexcept {
            return std::sqrt(length_squared());
        }

        // The length of the difference
        SGCL_INLINE_HOT float distance(const D& v) const noexcept {
            return (self() - v).length();
        }

        // Of length one in the same direction; a zero vector stays zero
        SGCL_INLINE_HOT D normalized() const noexcept {
            float l = length();
            return l > 0 ? self() / l : self();
        }

        template<class B>
            requires std::same_as<B, vec>
        friend constexpr bool operator==(const B&, const B&) noexcept {
            return true;
        }

        template<class B>
            requires std::same_as<B, vec>
        friend constexpr std::strong_ordering operator<=>(const B&, const B&) noexcept {
            return std::strong_ordering::equal;
        }

    protected:
        constexpr vec(const vec&) noexcept = default;
        constexpr vec& operator=(const vec&) noexcept = default;

    private:
        SGCL_INLINE_HOT constexpr const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}
