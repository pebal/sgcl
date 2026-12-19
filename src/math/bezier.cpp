//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/bezier.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/vector.h>
#include <sgcl/math/bezier.h>
#include <sgcl/math/geometry.h>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace sgcl::inline v1::math {
    namespace detail {
        size_t wang_segments(double k, double m, double tolerance, double extent) noexcept {
            if (!(tolerance > 0)) {
                tolerance = std::max(extent * 1e-4, 1e-30);
            }
            double n = std::ceil(std::sqrt(k * m / tolerance));
            if (!(n >= 1)) {
                return 1;
            }
            return n > double(MaxBezierSegments) ? MaxBezierSegments : size_t(n);
        }

        void unit_roots(double a, double b, double c, double* t, int& n) noexcept {
            auto keep = [&](double r) {
                if (r > 0 && r < 1) {
                    t[n++] = r;
                }
            };
            if (std::fabs(a) < 1e-12 * (std::fabs(b) + std::fabs(c)) || a == 0) {
                if (b != 0) {
                    keep(-c / b);
                }
                return;
            }
            double d = b * b - 4 * a * c;
            if (d < 0) {
                return;
            }
            // the root of the larger magnitude first, the other from the product
            double q = -0.5 * (b + std::copysign(std::sqrt(d), b));
            if (q != 0) {
                keep(q / a);
                keep(c / q);
            } else {
                keep(0);
            }
        }
    }

    auto quadratic_bezier::bounds() const noexcept -> rect {
        float l = std::min(p0.x, p2.x);
        float r = std::max(p0.x, p2.x);
        float t = std::min(p0.y, p2.y);
        float b = std::max(p0.y, p2.y);
        auto extreme = [](float a, float c, float d) {
            double den = double(a) - 2.0 * c + d;
            return den == 0 ? -1.0 : (double(a) - c) / den;
        };
        double tx = extreme(p0.x, p1.x, p2.x);
        if (tx > 0 && tx < 1) {
            float x = at(float(tx)).x;
            l = std::min(l, x);
            r = std::max(r, x);
        }
        double ty = extreme(p0.y, p1.y, p2.y);
        if (ty > 0 && ty < 1) {
            float y = at(float(ty)).y;
            t = std::min(t, y);
            b = std::max(b, y);
        }
        return {l, t, r - l, b - t};
    }

    auto quadratic_bezier::flatten(float tolerance) const -> vector<point> {
        vector<point> out;
        out.push_back(p0);
        flatten(out, tolerance);
        return out;
    }

    void quadratic_bezier::flatten(vector<point>& out, float tolerance) const {
        size_t n = segments(tolerance);
        out.reserve(out.size() + n);
        for (size_t i = 1; i < n; ++i) {
            out.push_back(at(float(double(i) / double(n))));
        }
        out.push_back(p2);
    }

    float quadratic_bezier::length(float tolerance) const noexcept {
        auto speed = [this](double t) {
            double u = 1 - t;
            double x = 2 * (u * (double(p1.x) - p0.x) + t * (double(p2.x) - p1.x));
            double y = 2 * (u * (double(p1.y) - p0.y) + t * (double(p2.y) - p1.y));
            return detail::norm(x, y);
        };
        double whole = detail::gauss5(speed, 0, 1);
        return float(detail::arc_length(speed, 0, 1, whole, std::max(double(tolerance), 1e-9), 0));
    }

    auto cubic_bezier::bounds() const noexcept -> rect {
        float l = std::min(p0.x, p3.x);
        float r = std::max(p0.x, p3.x);
        float t = std::min(p0.y, p3.y);
        float b = std::max(p0.y, p3.y);
        auto roots = [](double a0, double a1, double a2, double a3, double* out, int& n) {
            // B'(t)/3 = (1-t)²(a1-a0) + 2(1-t)t(a2-a1) + t²(a3-a2)
            double p = a1 - a0;
            double q = a2 - a1;
            double s = a3 - a2;
            detail::unit_roots(p - 2 * q + s, 2 * (q - p), p, out, n);
        };
        double ts[2];
        int n = 0;
        roots(p0.x, p1.x, p2.x, p3.x, ts, n);
        for (int i = 0; i < n; ++i) {
            float x = at(float(ts[i])).x;
            l = std::min(l, x);
            r = std::max(r, x);
        }
        n = 0;
        roots(p0.y, p1.y, p2.y, p3.y, ts, n);
        for (int i = 0; i < n; ++i) {
            float y = at(float(ts[i])).y;
            t = std::min(t, y);
            b = std::max(b, y);
        }
        return {l, t, r - l, b - t};
    }

    auto cubic_bezier::flatten(float tolerance) const -> vector<point> {
        vector<point> out;
        out.push_back(p0);
        flatten(out, tolerance);
        return out;
    }

    void cubic_bezier::flatten(vector<point>& out, float tolerance) const {
        size_t n = segments(tolerance);
        out.reserve(out.size() + n);
        for (size_t i = 1; i < n; ++i) {
            out.push_back(at(float(double(i) / double(n))));
        }
        out.push_back(p3);
    }

    float cubic_bezier::length(float tolerance) const noexcept {
        auto speed = [this](double t) {
            double u = 1 - t;
            auto d = [&](float a0, float a1, float a2, float a3) {
                return 3 * (u * u * (double(a1) - a0) + 2 * u * t * (double(a2) - a1) + t * t * (double(a3) - a2));
            };
            return detail::norm(d(p0.x, p1.x, p2.x, p3.x), d(p0.y, p1.y, p2.y, p3.y));
        };
        double whole = detail::gauss5(speed, 0, 1);
        return float(detail::arc_length(speed, 0, 1, whole, std::max(double(tolerance), 1e-9), 0));
    }
}

namespace sgcl::inline v1::math {
    size_t quadratic_bezier::segments(float tolerance) const noexcept {
        double m = detail::norm(double(p0.x) - 2.0 * p1.x + p2.x, double(p0.y) - 2.0 * p1.y + p2.y);
        return detail::wang_segments(0.25, m, tolerance, _extent());
    }

    double quadratic_bezier::_extent() const noexcept {
        double w = std::max({p0.x, p1.x, p2.x}) - double(std::min({p0.x, p1.x, p2.x}));
        double h = std::max({p0.y, p1.y, p2.y}) - double(std::min({p0.y, p1.y, p2.y}));
        return std::max(w, h);
    }

    size_t cubic_bezier::segments(float tolerance) const noexcept {
        double m = std::max(detail::norm(double(p0.x) - 2.0 * p1.x + p2.x, double(p0.y) - 2.0 * p1.y + p2.y),
                            detail::norm(double(p1.x) - 2.0 * p2.x + p3.x, double(p1.y) - 2.0 * p2.y + p3.y));
        return detail::wang_segments(0.75, m, tolerance, _extent());
    }

    double cubic_bezier::_extent() const noexcept {
        double w = std::max({p0.x, p1.x, p2.x, p3.x}) - double(std::min({p0.x, p1.x, p2.x, p3.x}));
        double h = std::max({p0.y, p1.y, p2.y, p3.y}) - double(std::min({p0.y, p1.y, p2.y, p3.y}));
        return std::max(w, h);
    }
}
