//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>

#include <cmath>
#include <vector>

// The plane of a symbol mapped into the image: the projective transform of
// four points (a symbol seen at a slant), points and lines.
namespace sgcl::inline v1::codec::detail {
    struct ScanPoint {
        double x = 0, y = 0;
    };

    SGCL_INLINE_HOT ScanPoint operator+(ScanPoint a, ScanPoint b) noexcept {
        return {a.x + b.x, a.y + b.y};
    }

    SGCL_INLINE_HOT ScanPoint operator-(ScanPoint a, ScanPoint b) noexcept {
        return {a.x - b.x, a.y - b.y};
    }

    SGCL_INLINE_HOT ScanPoint operator*(ScanPoint a, double k) noexcept {
        return {a.x * k, a.y * k};
    }

    SGCL_INLINE_HOT double scan_distance(ScanPoint a, ScanPoint b) noexcept {
        return std::hypot(a.x - b.x, a.y - b.y);
    }

    SGCL_INLINE_HOT double scan_cross(ScanPoint a, ScanPoint b) noexcept {
        return a.x * b.y - a.y * b.x;
    }

    SGCL_INLINE_HOT double scan_dot(ScanPoint a, ScanPoint b) noexcept {
        return a.x * b.x + a.y * b.y;
    }

    // A projective map of the plane, x' = (a x + b y + c) / (g x + h y + i)
    class ScanTransform {
    public:
        double a = 1, b = 0, c = 0, d = 0, e = 1, f = 0, g = 0, h = 0, i = 1;

        SGCL_INLINE_HOT ScanPoint apply(double x, double y) const noexcept {
            const double w = g * x + h * y + i;
            return {(a * x + b * y + c) / w, (d * x + e * y + f) / w};
        }

        SGCL_INLINE_HOT ScanPoint apply(ScanPoint p) const noexcept {
            return apply(p.x, p.y);
        }

        // The unit square's corners (0,0), (1,0), (1,1), (0,1) to the four
        // points, in that order
        SGCL_API static ScanTransform square_to_quad(ScanPoint p0, ScanPoint p1, ScanPoint p2, ScanPoint p3) noexcept;

        // The inverse (the adjoint, the scale left out: a projective map
        // does not care)
        SGCL_API ScanTransform inverse() const noexcept;

        // l then r: r.apply(l.apply(p))
        SGCL_API static ScanTransform then(const ScanTransform& l, const ScanTransform& r) noexcept;

        // Four points of one plane to four of the other, in order
        static ScanTransform quad_to_quad(const ScanPoint (&from)[4], const ScanPoint (&to)[4]) noexcept {
            const ScanTransform s = square_to_quad(from[0], from[1], from[2], from[3]).inverse();
            const ScanTransform d = square_to_quad(to[0], to[1], to[2], to[3]);
            return then(s, d);
        }

        // Whether the map is usable: finite, the points not on one line
        bool valid() const noexcept {
            const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
            return std::isfinite(det) && std::fabs(det) > 1e-12;
        }
    };

    // A straight line fitted to points (total least squares): a point on it
    // and its direction, unit length
    struct ScanLine {
        ScanPoint at, direction;
    };

    SGCL_API bool scan_fit_line(const std::vector<ScanPoint>& pts, ScanLine& out) noexcept;

    // The distance of a point from a line
    SGCL_INLINE_HOT double scan_line_distance(const ScanLine& l, ScanPoint p) noexcept {
        return std::fabs(scan_cross(l.direction, p - l.at));
    }

    // Where two lines cross; false for parallel ones
    SGCL_API bool scan_intersect(const ScanLine& a, const ScanLine& b, ScanPoint& out) noexcept;
}
