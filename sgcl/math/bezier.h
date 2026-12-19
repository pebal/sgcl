//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/family.h>
#include <sgcl/math/geometry.h>

#include <cmath>

// Bézier curves of the plane, the segments of SVG paths, fonts and the
// shapes of a user interface: a quadratic of three control points and a
// cubic of four, as values of points (float). What a renderer asks of one:
// a point and the tangent at a parameter, a split, the tight bounding box,
// a polyline within a tolerance and the length.
//
// The polyline is the curve at evenly spaced parameters, as many as Wang's
// formula asks: for a curve of degree d whose second differences of the
// control points are at most M long, n segments keep every chord within
// d(d-1)/8 · M / n² of the curve, so n = ceil(sqrt(d(d-1)·M / (8·tolerance))).
// The count is known before a point is computed, and the bound holds for
// every curve; it is held to 2^16 segments, a curve that would want more
// (coordinates near float's limit) getting the 2^16.
//
// The length is the integral of the speed |B'(t)| by Gauss–Legendre's rule
// of five points, on halves of halves until two levels agree within the
// tolerance (and at most twenty levels down).
namespace sgcl::inline v1::math {
    struct cubic_bezier;

    namespace detail {
        constexpr size_t MaxBezierSegments = size_t(1) << 16;

        // n from Wang's formula: k·M / tolerance under the root, k = d(d-1)/8;
        // a tolerance not above zero (or NaN) is taken as a ten-thousandth
        // of the curve's own extent, never as an endless subdivision
        SGCL_API size_t wang_segments(double k, double m, double tolerance, double extent) noexcept;

        // Gauss–Legendre on [a, b] with five points
        template<class Speed>
        double gauss5(const Speed& speed, double a, double b) noexcept {
            constexpr double X[5] = {0.0, 0.5384693101056831, -0.5384693101056831, 0.9061798459386640,
                                     -0.9061798459386640};
            constexpr double W[5] = {0.5688888888888889, 0.4786286704993665, 0.4786286704993665, 0.2369268850561891,
                                     0.2369268850561891};
            double half = (b - a) / 2;
            double mid = (a + b) / 2;
            double sum = 0;
            for (int i = 0; i < 5; ++i) {
                sum += W[i] * speed(mid + half * X[i]);
            }
            return sum * half;
        }

        template<class Speed>
        double arc_length(const Speed& speed, double a, double b, double whole, double tolerance, int depth) noexcept {
            double mid = (a + b) / 2;
            double left = gauss5(speed, a, mid);
            double right = gauss5(speed, mid, b);
            if (depth >= 20 || std::fabs(left + right - whole) <= tolerance) {
                return left + right;
            }
            return arc_length(speed, a, mid, left, tolerance / 2, depth + 1)
                 + arc_length(speed, mid, b, right, tolerance / 2, depth + 1);
        }

        SGCL_INLINE_HOT point mix(const point& a, const point& b, float t) noexcept {
            return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
        }

        SGCL_INLINE_HOT double norm(double x, double y) noexcept {
            return std::sqrt(x * x + y * y);
        }

        // The roots in (0, 1) of a·t² + b·t + c, appended to t
        SGCL_API void unit_roots(double a, double b, double c, double* t, int& n) noexcept;
    }

    // A quadratic Bézier curve: from p0 towards p1 and on to p2
    struct quadratic_bezier {
        using families = sgcl::families<family::bezier>;

        // The control points: an aggregate, `quadratic_bezier{p0, p1, p2}` or
        // `{.p0 = …, .p1 = …, .p2 = …}`; a point not given at the origin
        point p0;
        point p1;
        point p2;

        // The point at t (0: p0, 1: p2), by de Casteljau's construction
        SGCL_INLINE_HOT point at(float t) const noexcept {
            return detail::mix(detail::mix(p0, p1, t), detail::mix(p1, p2, t), t);
        }

        // The derivative at t, the tangent's direction and the speed
        SGCL_INLINE_HOT point derivative(float t) const noexcept {
            return detail::mix(p1 - p0, p2 - p1, t) * 2;
        }

        // The two halves at t, each a quadratic of its own: the first from
        // p0 to at(t), the second from at(t) to p2
        SGCL_INLINE_HOT pair<quadratic_bezier, quadratic_bezier> split(float t) const noexcept {
            point a = detail::mix(p0, p1, t);
            point b = detail::mix(p1, p2, t);
            point m = detail::mix(a, b, t);
            return {quadratic_bezier{p0, a, m}, quadratic_bezier{m, b, p2}};
        }

        // The smallest rectangle holding the curve (not the control points):
        // the ends and the extremes where a coordinate's derivative is zero
        SGCL_API rect bounds() const noexcept;

        // How many segments flatten() makes for the tolerance
        SGCL_API size_t segments(float tolerance = 0.25f) const noexcept;

        // A polyline no further than the tolerance from the curve: p0, the
        // curve at evenly spaced parameters, p2
        SGCL_API vector<point> flatten(float tolerance = 0.25f) const;

        // The same appended to out, but p0, which a path has already as the
        // end of its segment before
        SGCL_API void flatten(vector<point>& out, float tolerance = 0.25f) const;

        // The length of the curve, within about the tolerance
        SGCL_API float length(float tolerance = 1e-3f) const noexcept;

        // The same curve as a cubic: the degree raised, the control points
        // two thirds of the way from each end to p1
        cubic_bezier to_cubic() const noexcept;

        friend constexpr bool operator==(const quadratic_bezier&, const quadratic_bezier&) noexcept = default;

    private:
        SGCL_API double _extent() const noexcept;
    };

    // A cubic Bézier curve: from p0, leaving towards p1, arriving from p2,
    // at p3
    struct cubic_bezier {
        using families = sgcl::families<family::bezier>;

        // The control points: an aggregate, `cubic_bezier{p0, p1, p2, p3}` or
        // designated; a point not given at the origin
        point p0;
        point p1;
        point p2;
        point p3;

        // The point at t (0: p0, 1: p3), by de Casteljau's construction
        SGCL_INLINE_HOT point at(float t) const noexcept {
            point a = detail::mix(p0, p1, t);
            point b = detail::mix(p1, p2, t);
            point c = detail::mix(p2, p3, t);
            return detail::mix(detail::mix(a, b, t), detail::mix(b, c, t), t);
        }

        // The derivative at t, the tangent's direction and the speed
        SGCL_INLINE_HOT point derivative(float t) const noexcept {
            point a = p1 - p0;
            point b = p2 - p1;
            point c = p3 - p2;
            return detail::mix(detail::mix(a, b, t), detail::mix(b, c, t), t) * 3;
        }

        // The two halves at t, each a cubic of its own
        SGCL_INLINE_HOT pair<cubic_bezier, cubic_bezier> split(float t) const noexcept {
            point a = detail::mix(p0, p1, t);
            point b = detail::mix(p1, p2, t);
            point c = detail::mix(p2, p3, t);
            point ab = detail::mix(a, b, t);
            point bc = detail::mix(b, c, t);
            point m = detail::mix(ab, bc, t);
            return {cubic_bezier{p0, a, ab, m}, cubic_bezier{m, bc, c, p3}};
        }

        // The smallest rectangle holding the curve: the ends and the
        // extremes, the roots of each coordinate's derivative, a quadratic
        SGCL_API rect bounds() const noexcept;

        // How many segments flatten() makes for the tolerance
        SGCL_API size_t segments(float tolerance = 0.25f) const noexcept;

        // A polyline no further than the tolerance from the curve: p0, the
        // curve at evenly spaced parameters, p3
        SGCL_API vector<point> flatten(float tolerance = 0.25f) const;

        // The same appended to out, but p0
        SGCL_API void flatten(vector<point>& out, float tolerance = 0.25f) const;

        // The length of the curve, within about the tolerance
        SGCL_API float length(float tolerance = 1e-3f) const noexcept;

        friend constexpr bool operator==(const cubic_bezier&, const cubic_bezier&) noexcept = default;

    private:
        SGCL_API double _extent() const noexcept;
    };

    SGCL_INLINE_HOT cubic_bezier quadratic_bezier::to_cubic() const noexcept {
        return {p0, detail::mix(p0, p1, 2.0f / 3), detail::mix(p2, p1, 2.0f / 3), p2};
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::quadratic_bezier) == 24);
    static_assert(alignof(sgcl::math::quadratic_bezier) == 4);
    static_assert(offsetof(sgcl::math::quadratic_bezier, p0) == 0);
    static_assert(offsetof(sgcl::math::quadratic_bezier, p1) == 8);
    static_assert(offsetof(sgcl::math::quadratic_bezier, p2) == 16);
    static_assert(sizeof(sgcl::math::cubic_bezier) == 32);
    static_assert(alignof(sgcl::math::cubic_bezier) == 4);
    static_assert(offsetof(sgcl::math::cubic_bezier, p0) == 0);
    static_assert(offsetof(sgcl::math::cubic_bezier, p1) == 8);
    static_assert(offsetof(sgcl::math::cubic_bezier, p2) == 16);
    static_assert(offsetof(sgcl::math::cubic_bezier, p3) == 24);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
