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
    // The provider of family::mat (DESIGN 653, 789): a small matrix of
    // floats, column-major (mat3, mat4), over what the class gives itself:
    // its columns, an array of vectors, the identity by default. What it
    // gives is the part the same for every size: identity() and data(), the
    // floats column after column as a GPU takes them. The element
    // (operator()), transposed(), determinant() and inverse() follow the size
    // and stay the classes' own, as do the products (operators: RULES 4).
    // The class lists the family in its own line, the provider declares
    // nothing. In the form of MIXINS.md §6: D is the final class, reached by
    // self(); a public default constructor, a protected copy.
    //
    // The comparison (MIXINS.md §7, DESIGN 674): the provider holds nothing,
    // and its == and <=> compare only two provider subobjects of one class,
    // what the class's defaulted == and <=> ask of their base — equal.
    template<class D>
    class mat {
    public:
        constexpr mat() noexcept = default;

        SGCL_INLINE_HOT static constexpr D identity() noexcept {
            return D();
        }

        // The floats, column after column
        SGCL_INLINE_HOT const float* data() const noexcept {
            return &self().columns[0].x;
        }

        template<class B>
            requires std::same_as<B, mat>
        friend constexpr bool operator==(const B&, const B&) noexcept {
            return true;
        }

        template<class B>
            requires std::same_as<B, mat>
        friend constexpr std::strong_ordering operator<=>(const B&, const B&) noexcept {
            return std::strong_ordering::equal;
        }

    protected:
        constexpr mat(const mat&) noexcept = default;
        constexpr mat& operator=(const mat&) noexcept = default;

    private:
        SGCL_INLINE_HOT constexpr const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}
