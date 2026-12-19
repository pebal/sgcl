//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/interpolation.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/math/interpolation.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sgcl::inline v1::math {
    float easing::_solve_bezier(const float* p, float progress) noexcept {
        double x = progress;
        double cx = 3.0 * p[0];
        double bx = 3.0 * (p[2] - p[0]) - cx;
        double ax = 1.0 - cx - bx;
        double cy = 3.0 * p[1];
        double by = 3.0 * (p[3] - p[1]) - cy;
        double ay = 1.0 - cy - by;
        auto curve_x = [&](double t) {
            return ((ax * t + bx) * t + cx) * t;
        };
        constexpr double Epsilon = 1e-13;
        double t = x;
        bool found = false;
        for (int i = 0; i < 8; ++i) {
            double error = curve_x(t) - x;
            if (std::fabs(error) < Epsilon) {
                found = true;
                break;
            }
            double slope = (3.0 * ax * t + 2.0 * bx) * t + cx;
            if (std::fabs(slope) < 1e-6) {
                break;
            }
            t -= error / slope;
        }
        if (!found) {
            double low = 0;
            double high = 1;
            t = x;
            for (int i = 0; i < 64; ++i) {
                double v = curve_x(t);
                if (std::fabs(v - x) < Epsilon) {
                    break;
                }
                if (v < x) {
                    low = t;
                } else {
                    high = t;
                }
                t = (low + high) / 2;
            }
        }
        return float(((ay * t + by) * t + cy) * t);
    }

    double easing::_bounce_out(double x) noexcept {
        constexpr double N = 7.5625;
        constexpr double D = 2.75;
        if (x < 1 / D) {
            return N * x * x;
        }
        if (x < 2 / D) {
            x -= 1.5 / D;
            return N * x * x + 0.75;
        }
        if (x < 2.5 / D) {
            x -= 2.25 / D;
            return N * x * x + 0.9375;
        }
        x -= 2.625 / D;
        return N * x * x + 0.984375;
    }

    float easing::operator()(float progress) const noexcept {
        if (std::isnan(progress)) {
            return progress;
        }
        double x = std::clamp(progress, 0.0f, 1.0f);
        // every curve but steps() starts at 0 and ends at 1, exactly — the
        // equations of back round to 2^-52 there
        if ((x == 0 || x == 1) && _kind != Kind::steps) {
            return float(x);
        }
        constexpr double Pi = 3.14159265358979323846;
        auto power = [](double v, int n) {
            double r = 1;
            for (int i = 0; i < n; ++i) {
                r *= v;
            }
            return r;
        };
        // in, out and in-out of a power
        auto in = [&](int n) {
            return power(x, n);
        };
        auto out = [&](int n) {
            return 1 - power(1 - x, n);
        };
        auto in_out = [&](int n) {
            return x < 0.5 ? power(2, n - 1) * power(x, n) : 1 - power(-2 * x + 2, n) / 2;
        };
        constexpr double C1 = 1.70158;
        constexpr double C2 = C1 * 1.525;
        constexpr double C3 = C1 + 1;
        constexpr double C4 = 2 * Pi / 3;
        constexpr double C5 = 2 * Pi / 4.5;
        double y;
        switch (_kind) {
            case Kind::linear:
                return float(x);
            case Kind::bezier:
                if (x == 0 || x == 1) {
                    return float(x);
                }
                return _solve_bezier(_p, float(x));
            case Kind::steps: {
                // CSS Easing Functions, the step easing function: the step
                // is floor(x·count), one more for a jump at the start, held
                // to [0, jumps] — in 64 bits: INT32_MAX steps jumping at both
                // ends are one jump more than an int holds
                int64_t jumps = int64_t(_count) + (_position == step_position::jump_both) - (_position == step_position::jump_none);
                auto step = int64_t(std::floor(x * _count));
                if (_position == step_position::jump_start || _position == step_position::jump_both) {
                    ++step;
                }
                step = std::clamp<int64_t>(step, 0, jumps);
                return float(double(step) / jumps);
            }
            case Kind::in_sine:
                y = 1 - std::cos(x * Pi / 2);
                break;
            case Kind::out_sine:
                y = std::sin(x * Pi / 2);
                break;
            case Kind::in_out_sine:
                y = -(std::cos(Pi * x) - 1) / 2;
                break;
            case Kind::in_quad:
                y = in(2);
                break;
            case Kind::out_quad:
                y = out(2);
                break;
            case Kind::in_out_quad:
                y = in_out(2);
                break;
            case Kind::in_cubic:
                y = in(3);
                break;
            case Kind::out_cubic:
                y = out(3);
                break;
            case Kind::in_out_cubic:
                y = in_out(3);
                break;
            case Kind::in_quart:
                y = in(4);
                break;
            case Kind::out_quart:
                y = out(4);
                break;
            case Kind::in_out_quart:
                y = in_out(4);
                break;
            case Kind::in_quint:
                y = in(5);
                break;
            case Kind::out_quint:
                y = out(5);
                break;
            case Kind::in_out_quint:
                y = in_out(5);
                break;
            case Kind::in_expo:
                y = x == 0 ? 0 : std::exp2(10 * x - 10);
                break;
            case Kind::out_expo:
                y = x == 1 ? 1 : 1 - std::exp2(-10 * x);
                break;
            case Kind::in_out_expo:
                y = x == 0   ? 0
                    : x == 1 ? 1
                    : x < 0.5 ? std::exp2(20 * x - 10) / 2
                              : (2 - std::exp2(-20 * x + 10)) / 2;
                break;
            case Kind::in_circ:
                y = 1 - std::sqrt(1 - x * x);
                break;
            case Kind::out_circ:
                y = std::sqrt(1 - (x - 1) * (x - 1));
                break;
            case Kind::in_out_circ:
                y = x < 0.5 ? (1 - std::sqrt(1 - 4 * x * x)) / 2 : (std::sqrt(1 - (-2 * x + 2) * (-2 * x + 2)) + 1) / 2;
                break;
            case Kind::in_back:
                y = C3 * x * x * x - C1 * x * x;
                break;
            case Kind::out_back:
                y = 1 + C3 * power(x - 1, 3) + C1 * power(x - 1, 2);
                break;
            case Kind::in_out_back:
                y = x < 0.5 ? (power(2 * x, 2) * ((C2 + 1) * 2 * x - C2)) / 2
                            : (power(2 * x - 2, 2) * ((C2 + 1) * (x * 2 - 2) + C2) + 2) / 2;
                break;
            case Kind::in_elastic:
                y = x == 0 ? 0 : x == 1 ? 1 : -std::exp2(10 * x - 10) * std::sin((x * 10 - 10.75) * C4);
                break;
            case Kind::out_elastic:
                y = x == 0 ? 0 : x == 1 ? 1 : std::exp2(-10 * x) * std::sin((x * 10 - 0.75) * C4) + 1;
                break;
            case Kind::in_out_elastic:
                y = x == 0    ? 0
                    : x == 1  ? 1
                    : x < 0.5 ? -(std::exp2(20 * x - 10) * std::sin((20 * x - 11.125) * C5)) / 2
                              : (std::exp2(-20 * x + 10) * std::sin((20 * x - 11.125) * C5)) / 2 + 1;
                break;
            case Kind::in_bounce:
                y = 1 - _bounce_out(1 - x);
                break;
            case Kind::out_bounce:
                y = _bounce_out(x);
                break;
            case Kind::in_out_bounce:
                y = x < 0.5 ? (1 - _bounce_out(1 - 2 * x)) / 2 : (1 + _bounce_out(2 * x - 1)) / 2;
                break;
            default:
                y = x;
                break;
        }
        return float(y);
    }
}
