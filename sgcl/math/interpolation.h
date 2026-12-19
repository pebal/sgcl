//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/math/family.h>
#include <sgcl/math/geometry.h>
#include <sgcl/math/mixin/vec.h>   // IWYU pragma: keep (detail::zip_components, which lerp's template calls with dependent arguments: a call the tool does not attribute)

#include <algorithm>
#include <cmath>
#include <cstdint>

// Interpolation and the timing functions of animations. lerp, inverse_lerp
// and smoothstep for the numbers and the shapes of the module, as overloads
// (lerp of the vectors one form over family::vec);
// easing, a timing function as a value: CSS's cubic-bezier() (bezier) with its
// solver, CSS's steps(), CSS's keywords and the named set of easings.net
// (Robert Penner's equations), each a constant of the class.
namespace sgcl::inline v1::math {
    // a + (b - a)·t: exactly a at t = 0 and b at t = 1, monotonic in t —
    // std::lerp's promises, std::lerp being what computes the numbers; t
    // outside [0, 1] extrapolates
    SGCL_INLINE_HOT float lerp(float a, float b, float t) noexcept {
        return std::lerp(a, b, t);
    }

    SGCL_INLINE_HOT double lerp(double a, double b, double t) noexcept {
        return std::lerp(a, b, t);
    }

    SGCL_INLINE_HOT point lerp(const point& a, const point& b, float t) noexcept {
        return {std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t)};
    }

    // Any vector of floats (family::vec: vec2, vec3, vec4, a class of the
    // program's with the line and the contract), component by component;
    // a and b of one class, which the result is too
    template<class V>
        requires req::declares<V, family::vec>
    SGCL_INLINE_HOT V lerp(const V& a, const V& b, float t) noexcept {
        return detail::zip_components(a, b, [t](float p, float q) noexcept { return std::lerp(p, q, t); });
    }

    // Where v lies on the way from a to b: (v - a)/(b - a), 0 at a and 1 at
    // b, not clamped; 0 when a == b, where every v is as far as any other
    SGCL_INLINE_HOT constexpr float inverse_lerp(float a, float b, float v) noexcept {
        return a == b ? 0.0f : (v - a) / (b - a);
    }

    SGCL_INLINE_HOT constexpr double inverse_lerp(double a, double b, double v) noexcept {
        return a == b ? 0.0 : (v - a) / (b - a);
    }

    // GLSL's smoothstep: 0 at and below edge0, 1 at and above edge1, and
    // 3t² - 2t³ of the way between; edges that meet are a step at them
    // (GLSL leaves that undefined); edge0 above edge1 runs the other way
    SGCL_INLINE_HOT constexpr float smoothstep(float edge0, float edge1, float x) noexcept {
        if (edge0 == edge1) {
            return x < edge0 ? 0.0f : 1.0f;
        }
        float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
        return t * t * (3 - 2 * t);
    }

    SGCL_INLINE_HOT constexpr double smoothstep(double edge0, double edge1, double x) noexcept {
        if (edge0 == edge1) {
            return x < edge0 ? 0.0 : 1.0;
        }
        double t = std::clamp((x - edge0) / (edge1 - edge0), 0.0, 1.0);
        return t * t * (3 - 2 * t);
    }

    // Where the jumps of CSS's steps() fall: jump_start at the start of
    // each interval, jump_end at its end (CSS's start and end), jump_none at
    // neither end of the whole, jump_both at both
    enum class step_position : uint8_t {
        jump_start,
        jump_end,
        jump_none,
        jump_both
    };

    // A timing function: the progress of an animation, 0 to 1, to the eased
    // progress. A value of a few numbers, compared and kept anywhere (an
    // immutable model of a user interface holds one); linear by default.
    // The progress is clamped to [0, 1]; what comes out may leave it (back,
    // elastic, a cubic-bezier with y outside [0, 1]). NaN in, NaN out.
    class easing {
        enum class Kind : uint8_t {
            linear,
            bezier,
            steps,
            in_sine,
            out_sine,
            in_out_sine,
            in_quad,
            out_quad,
            in_out_quad,
            in_cubic,
            out_cubic,
            in_out_cubic,
            in_quart,
            out_quart,
            in_out_quart,
            in_quint,
            out_quint,
            in_out_quint,
            in_expo,
            out_expo,
            in_out_expo,
            in_circ,
            out_circ,
            in_out_circ,
            in_back,
            out_back,
            in_out_back,
            in_elastic,
            out_elastic,
            in_out_elastic,
            in_bounce,
            out_bounce,
            in_out_bounce
        };

    public:
        // Linear: the progress as it is
        constexpr easing() noexcept = default;

        // CSS's cubic-bezier(x1, y1, x2, y2), named bezier so as not to be
        // taken for the curve type math::cubic_bezier: the curve from (0, 0) to
        // (1, 1) with those two control points, x the progress and y what
        // comes out; x1 and x2 are held to [0, 1], as CSS requires of them,
        // so that each progress has one value
        SGCL_INLINE_HOT static constexpr easing bezier(float x1, float y1, float x2, float y2) noexcept {
            easing e(Kind::bezier);
            e._p[0] = std::clamp(x1, 0.0f, 1.0f);
            e._p[1] = y1;
            e._p[2] = std::clamp(x2, 0.0f, 1.0f);
            e._p[3] = y2;
            return e;
        }

        // CSS's steps(count, position): the progress in count equal jumps;
        // a count below 1 is one (below 2 for jump_none, which needs two)
        SGCL_INLINE_HOT static constexpr easing steps(int count, step_position position = step_position::jump_end) noexcept {
            easing e(Kind::steps);
            int least = position == step_position::jump_none ? 2 : 1;
            e._count = count < least ? least : count;
            e._position = position;
            return e;
        }

        // CSS's keywords
        static const easing linear;
        static const easing ease;
        static const easing ease_in;
        static const easing ease_out;
        static const easing ease_in_out;

        // The named set of easings.net, Robert Penner's equations
        static const easing ease_in_sine;
        static const easing ease_out_sine;
        static const easing ease_in_out_sine;
        static const easing ease_in_quad;
        static const easing ease_out_quad;
        static const easing ease_in_out_quad;
        static const easing ease_in_cubic;
        static const easing ease_out_cubic;
        static const easing ease_in_out_cubic;
        static const easing ease_in_quart;
        static const easing ease_out_quart;
        static const easing ease_in_out_quart;
        static const easing ease_in_quint;
        static const easing ease_out_quint;
        static const easing ease_in_out_quint;
        static const easing ease_in_expo;
        static const easing ease_out_expo;
        static const easing ease_in_out_expo;
        static const easing ease_in_circ;
        static const easing ease_out_circ;
        static const easing ease_in_out_circ;
        static const easing ease_in_back;
        static const easing ease_out_back;
        static const easing ease_in_out_back;
        static const easing ease_in_elastic;
        static const easing ease_out_elastic;
        static const easing ease_in_out_elastic;
        static const easing ease_in_bounce;
        static const easing ease_out_bounce;
        static const easing ease_in_out_bounce;

        // The eased progress
        SGCL_API float operator()(float progress) const noexcept;

        friend constexpr bool operator==(const easing&, const easing&) noexcept = default;

    private:
        SGCL_INLINE_HOT constexpr explicit easing(Kind kind) noexcept
        : _kind(kind) {
        }

        SGCL_API static float _solve_bezier(const float* p, float x) noexcept;
        SGCL_API static double _bounce_out(double x) noexcept;

        float _p[4] = {};
        int32_t _count = 0;
        Kind _kind = Kind::linear;
        step_position _position = step_position::jump_end;
    };

    inline constexpr easing easing::linear = easing();
    inline constexpr easing easing::ease = easing::bezier(0.25f, 0.1f, 0.25f, 1.0f);
    inline constexpr easing easing::ease_in = easing::bezier(0.42f, 0.0f, 1.0f, 1.0f);
    inline constexpr easing easing::ease_out = easing::bezier(0.0f, 0.0f, 0.58f, 1.0f);
    inline constexpr easing easing::ease_in_out = easing::bezier(0.42f, 0.0f, 0.58f, 1.0f);
    inline constexpr easing easing::ease_in_sine = easing(Kind::in_sine);
    inline constexpr easing easing::ease_out_sine = easing(Kind::out_sine);
    inline constexpr easing easing::ease_in_out_sine = easing(Kind::in_out_sine);
    inline constexpr easing easing::ease_in_quad = easing(Kind::in_quad);
    inline constexpr easing easing::ease_out_quad = easing(Kind::out_quad);
    inline constexpr easing easing::ease_in_out_quad = easing(Kind::in_out_quad);
    inline constexpr easing easing::ease_in_cubic = easing(Kind::in_cubic);
    inline constexpr easing easing::ease_out_cubic = easing(Kind::out_cubic);
    inline constexpr easing easing::ease_in_out_cubic = easing(Kind::in_out_cubic);
    inline constexpr easing easing::ease_in_quart = easing(Kind::in_quart);
    inline constexpr easing easing::ease_out_quart = easing(Kind::out_quart);
    inline constexpr easing easing::ease_in_out_quart = easing(Kind::in_out_quart);
    inline constexpr easing easing::ease_in_quint = easing(Kind::in_quint);
    inline constexpr easing easing::ease_out_quint = easing(Kind::out_quint);
    inline constexpr easing easing::ease_in_out_quint = easing(Kind::in_out_quint);
    inline constexpr easing easing::ease_in_expo = easing(Kind::in_expo);
    inline constexpr easing easing::ease_out_expo = easing(Kind::out_expo);
    inline constexpr easing easing::ease_in_out_expo = easing(Kind::in_out_expo);
    inline constexpr easing easing::ease_in_circ = easing(Kind::in_circ);
    inline constexpr easing easing::ease_out_circ = easing(Kind::out_circ);
    inline constexpr easing easing::ease_in_out_circ = easing(Kind::in_out_circ);
    inline constexpr easing easing::ease_in_back = easing(Kind::in_back);
    inline constexpr easing easing::ease_out_back = easing(Kind::out_back);
    inline constexpr easing easing::ease_in_out_back = easing(Kind::in_out_back);
    inline constexpr easing easing::ease_in_elastic = easing(Kind::in_elastic);
    inline constexpr easing easing::ease_out_elastic = easing(Kind::out_elastic);
    inline constexpr easing easing::ease_in_out_elastic = easing(Kind::in_out_elastic);
    inline constexpr easing easing::ease_in_bounce = easing(Kind::in_bounce);
    inline constexpr easing easing::ease_out_bounce = easing(Kind::out_bounce);
    inline constexpr easing easing::ease_in_out_bounce = easing(Kind::in_out_bounce);

    // x(t) = 3(1-t)²t·x1 + 3(1-t)t²·x2 + t³ solved for t by Newton's method
    // from t = x, and by halving the interval where the slope is too flat
    // for it (x is monotonic in t, x1 and x2 being in [0, 1]); y(t) after.
    // In double, to 1e-13 of the progress: where the curve's x stands still
    // (a vertical tangent, cubic-bezier(1, 0, 0, 1) at its middle) the
    // parameter is known only to the cube root of that





}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::easing) == 24);
    static_assert(alignof(sgcl::math::easing) == 4);
}
#endif
// ABI layout end
