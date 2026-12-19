//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/scan_geometry.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/codec/detail/scan_geometry.h>

#include <cmath>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    auto ScanTransform::square_to_quad(ScanPoint p0, ScanPoint p1, ScanPoint p2, ScanPoint p3) noexcept -> ScanTransform {
        ScanTransform t;
        const double dx3 = p0.x - p1.x + p2.x - p3.x, dy3 = p0.y - p1.y + p2.y - p3.y;
        if (std::fabs(dx3) < 1e-12 && std::fabs(dy3) < 1e-12) {
            t.a = p1.x - p0.x;
            t.b = p2.x - p1.x;
            t.c = p0.x;
            t.d = p1.y - p0.y;
            t.e = p2.y - p1.y;
            t.f = p0.y;
            t.g = 0;
            t.h = 0;
            t.i = 1;
            return t;
        }
        const double dx1 = p1.x - p2.x, dx2 = p3.x - p2.x, dy1 = p1.y - p2.y, dy2 = p3.y - p2.y;
        const double den = dx1 * dy2 - dx2 * dy1;
        t.g = (dx3 * dy2 - dx2 * dy3) / den;
        t.h = (dx1 * dy3 - dx3 * dy1) / den;
        t.a = p1.x - p0.x + t.g * p1.x;
        t.b = p3.x - p0.x + t.h * p3.x;
        t.c = p0.x;
        t.d = p1.y - p0.y + t.g * p1.y;
        t.e = p3.y - p0.y + t.h * p3.y;
        t.f = p0.y;
        t.i = 1;
        return t;
    }

    auto ScanTransform::inverse() const noexcept -> ScanTransform {
        ScanTransform t;
        t.a = e * i - f * h;
        t.b = c * h - b * i;
        t.c = b * f - c * e;
        t.d = f * g - d * i;
        t.e = a * i - c * g;
        t.f = c * d - a * f;
        t.g = d * h - e * g;
        t.h = b * g - a * h;
        t.i = a * e - b * d;
        return t;
    }

    auto ScanTransform::then(const ScanTransform& l, const ScanTransform& r) noexcept -> ScanTransform {
        ScanTransform t;
        t.a = r.a * l.a + r.b * l.d + r.c * l.g;
        t.b = r.a * l.b + r.b * l.e + r.c * l.h;
        t.c = r.a * l.c + r.b * l.f + r.c * l.i;
        t.d = r.d * l.a + r.e * l.d + r.f * l.g;
        t.e = r.d * l.b + r.e * l.e + r.f * l.h;
        t.f = r.d * l.c + r.e * l.f + r.f * l.i;
        t.g = r.g * l.a + r.h * l.d + r.i * l.g;
        t.h = r.g * l.b + r.h * l.e + r.i * l.h;
        t.i = r.g * l.c + r.h * l.f + r.i * l.i;
        return t;
    }

    bool scan_fit_line(const std::vector<ScanPoint>& pts, ScanLine& out) noexcept {
        if (pts.size() < 2) {
            return false;
        }
        double mx = 0, my = 0;
        for (const auto& p : pts) {
            mx += p.x;
            my += p.y;
        }
        mx /= double(pts.size());
        my /= double(pts.size());
        double sxx = 0, syy = 0, sxy = 0;
        for (const auto& p : pts) {
            sxx += (p.x - mx) * (p.x - mx);
            syy += (p.y - my) * (p.y - my);
            sxy += (p.x - mx) * (p.y - my);
        }
        const double angle = 0.5 * std::atan2(2 * sxy, sxx - syy);
        out.at = {mx, my};
        out.direction = {std::cos(angle), std::sin(angle)};
        return true;
    }

    bool scan_intersect(const ScanLine& a, const ScanLine& b, ScanPoint& out) noexcept {
        const double den = scan_cross(a.direction, b.direction);
        if (std::fabs(den) < 1e-9) {
            return false;
        }
        const double t = scan_cross(b.at - a.at, b.direction) / den;
        out = a.at + a.direction * t;
        return true;
    }
}
