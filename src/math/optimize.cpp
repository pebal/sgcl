//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The solvers of sgcl/math/optimize.h (DESIGN 627), from the methods'
// descriptions: the root in a bracket by bisection with inverse quadratic
// and secant steps, and the minimum by golden section with parabolic steps
// (the methods of Brent, Algorithms for Minimization without Derivatives,
// 1973, chapters 4 and 5), each in its own state and step rules below;
// Nelder and Mead (1965); Nocedal (1980) and Liu and Nocedal (1989) for
// L-BFGS's two-loop recursion; the strong Wolfe conditions (Wolfe 1969)
// for its steps, met by an own bracketing and interpolation (the cubic of
// two points' values and slopes, derived below); Moré, "The Levenberg–Marquardt
// algorithm: implementation and theory" (1978) for the scaling, with
// Nielsen's update of the damping (1999).
#include <src/math/linalg_state.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/error.h>
#include <sgcl/math/linalg.h>
#include <sgcl/math/matrix.h>
#include <sgcl/math/optimize.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <vector>

namespace sgcl::inline v1::math {
    namespace {
        constexpr double Eps = std::numeric_limits<double>::epsilon();

        uint32_t evaluation_limit(const optimize_options& o, size_t n) noexcept {
            if (o.max_evaluations) {
                return o.max_evaluations;
            }
            const uint64_t v = std::max<uint64_t>(200, 200 * uint64_t(n));
            return uint32_t(std::min<uint64_t>(v, UINT32_MAX));
        }
    }

    namespace {
        // One evaluation of a function of one variable
        struct Sample {
            double x, f;
        };

        // The zero of the quadratic in f through three samples of distinct
        // values, x as a function of f (inverse interpolation, Lagrange's
        // form at f = 0); NaN where two values coincide
        double inverse_quadratic(const Sample& p, const Sample& q, const Sample& r) noexcept {
            const double pq = p.f - q.f, pr = p.f - r.f, qr = q.f - r.f;
            if (pq == 0 || pr == 0 || qr == 0) {
                return std::numeric_limits<double>::quiet_NaN();
            }
            return p.x * (q.f * r.f) / (pq * pr) - q.x * (p.f * r.f) / (pq * qr) + r.x * (p.f * q.f) / (pr * qr);
        }

        // The zero of the line through two samples; NaN for equal values
        double secant_zero(const Sample& p, const Sample& q) noexcept {
            const double df = p.f - q.f;
            return df == 0 ? std::numeric_limits<double>::quiet_NaN() : p.x - p.f * (p.x - q.x) / df;
        }

        // A candidate strictly between two points
        bool strictly_between(double c, double u, double v) noexcept {
            return u < v ? (c > u && c < v) : (c > v && c < u);
        }
    }

    // A bracket [lo, hi] with a sign change, kept at every evaluation (the
    // new point replaces the end of its own sign). The next point is the
    // zero of the interpolant through the three latest evaluations
    // (inverse quadratic; the secant line while only two are distinct),
    // taken when it falls on the half of the bracket next to the best end
    // (the smaller |f|) and moves at most 3/4 as far as the last step;
    // otherwise, and whenever three evaluations in a row left the bracket
    // above half the width it had at its last halving, the midpoint. So
    // the width halves at least every four evaluations (at most about 4
    // log2(width / tolerance) of them), and near a simple root the
    // interpolation converges superlinearly. A candidate within half the
    // tolerance of the best end becomes a step of that length toward the
    // other end: the root is within it, so the point closes the bracket.
    // Done when the width is at most tolerance + 2ε|x|; the best end is
    // returned.
    expected<double, error> find_root(const function<double(double)>& f, double a, double b, const solve_options& o) {
        const double fa = f(a), fb = f(b);
        if (std::isnan(fa) || std::isnan(fb)) {
            return unexpected(detail::ErrorAccess::make(errc::not_finite, "find_root: the function gave NaN"));
        }
        if (fa == 0) {
            return a;
        }
        if (fb == 0) {
            return b;
        }
        if ((fa > 0) == (fb > 0)) {
            return unexpected(detail::ErrorAccess::make(errc::no_sign_change, "find_root: f(a) and f(b) have the same sign"));
        }
        Sample lo{a, fa}, hi{b, fb};
        Sample latest[3] = {{a, fa}, {b, fb}, {b, fb}};   // newest first; the third a copy until a third point exists
        size_t seen = 2;
        double last_step = std::fabs(b - a);
        double mark = std::fabs(b - a);   // the width at the last halving
        int since_mark = 0;
        for (uint32_t it = 0; it < o.max_iterations; ++it) {
            const Sample& best = std::fabs(lo.f) <= std::fabs(hi.f) ? lo : hi;
            const Sample& other = &best == &lo ? hi : lo;
            const double width = std::fabs(hi.x - lo.x);
            const double tau = o.tolerance + 2 * Eps * std::fabs(best.x);
            if (width <= tau) {
                return best.x;
            }
            const double mid = 0.5 * (lo.x + hi.x);
            const double least = 0.5 * tau;
            const double cand0 = seen >= 3 ? inverse_quadratic(latest[0], latest[1], latest[2]) : secant_zero(latest[0], latest[1]);
            const double cand = std::isnan(cand0) ? secant_zero(latest[0], latest[1]) : cand0;
            double next = mid;
            if (std::fabs(cand - best.x) < least) {
                // the root within the tolerance of the best end: a step of
                // that length toward the other end closes the bracket
                next = best.x + (other.x > best.x ? least : -least);
            } else if (since_mark < 3 && strictly_between(cand, best.x, mid) && std::fabs(cand - best.x) <= 0.75 * last_step) {
                next = cand;
            }
            const double fn = f(next);
            if (std::isnan(fn)) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "find_root: the function gave NaN"));
            }
            if (fn == 0) {
                return next;
            }
            last_step = std::fabs(next - best.x);
            if ((fn > 0) == (lo.f > 0)) {
                lo = {next, fn};
            } else {
                hi = {next, fn};
            }
            latest[2] = latest[1];
            latest[1] = latest[0];
            latest[0] = {next, fn};
            seen = std::min<size_t>(seen + 1, 3);
            const double now = std::fabs(hi.x - lo.x);
            if (now <= 0.5 * mark) {
                mark = now;
                since_mark = 0;
            } else {
                ++since_mark;
            }
        }
        return unexpected(detail::ErrorAccess::make(errc::limit_reached, "find_root: no convergence within max_iterations"));
    }

    expected<double, error> newton(const function<double(double)>& f, const function<double(double)>& df, double x0, const solve_options& o) {
        double x = x0;
        double fx = f(x);
        if (std::isnan(fx)) {
            return unexpected(detail::ErrorAccess::make(errc::not_finite, "newton: the function gave NaN"));
        }
        if (fx == 0) {
            return x;
        }
        bool has_lo = false, has_hi = false;   // points of f < 0 and f > 0
        double lo = 0, hi = 0;
        auto note = [&](double at, double v) {
            if (v < 0) {
                lo = at;
                has_lo = true;
            } else if (v > 0) {
                hi = at;
                has_hi = true;
            }
        };
        note(x, fx);
        for (uint32_t it = 0; it < o.max_iterations; ++it) {
            const double d = df(x);
            if (std::isnan(d)) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "newton: the derivative gave NaN"));
            }
            const bool bracket = has_lo && has_hi;
            double next = d != 0 && std::isfinite(d) ? x - fx / d : std::numeric_limits<double>::quiet_NaN();
            if (bracket) {
                const double l = std::min(lo, hi), h = std::max(lo, hi);
                if (!(next > l && next < h)) {
                    next = 0.5 * (lo + hi);
                }
            } else if (std::isnan(next) || std::isinf(next)) {
                return unexpected(detail::ErrorAccess::make(errc::zero_derivative, "newton: a zero derivative outside a bracket"));
            }
            const double fn = f(next);
            if (std::isnan(fn)) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "newton: the function gave NaN"));
            }
            if (fn == 0) {
                return next;
            }
            note(next, fn);
            const double step = std::fabs(next - x);
            x = next;
            fx = fn;
            if (step <= o.tolerance + 4 * Eps * std::fabs(x)) {
                return x;
            }
            if (has_lo && has_hi && std::fabs(hi - lo) <= o.tolerance + 4 * Eps * std::fabs(x)) {
                return x;
            }
        }
        return unexpected(detail::ErrorAccess::make(errc::limit_reached, "newton: no convergence within max_iterations"));
    }

    namespace {
        // The vertex of the parabola through three samples of distinct
        // positions, as a step from the first: with d = q.x - p.x, e = r.x -
        // p.x and g = q.f - p.f, h = r.f - p.f the parabola p.f + βt + αt²
        // has α = (ge - hd)/(de(d - e)) and β = (hd² - ge²)/(de(d - e)), so
        // the vertex -β/2α is (ge² - hd²)/(2(ge - hd)), one division; NaN
        // unless α > 0 (a minimum)
        double parabola_step(const Sample& p, const Sample& q, const Sample& r) noexcept {
            const double d = q.x - p.x, e = r.x - p.x;
            const double g = q.f - p.f, h = r.f - p.f;
            const double curv = g * e - h * d;   // α · de(d - e)
            const double span = d * e * (d - e);
            if (!(curv * span > 0)) {
                return std::numeric_limits<double>::quiet_NaN();
            }
            return (g * e * e - h * d * d) / (2 * curv);
        }
    }

    // [lo, hi] holds a minimum (for a unimodal f) and the three lowest
    // samples seen, best first. The next point is the vertex of the
    // parabola through them, taken when it lies inside the interval (half
    // a tolerance from its ends) and moves no farther than the step before
    // the last; otherwise, and whenever three evaluations in a row left the
    // interval above half the length it had at its last halving, a golden
    // section step from the best point into the longer of its two sides
    // (the fraction (3 - √5)/2 of it): the length halves at least every
    // four evaluations. A vertex within the tolerance of the best point, or
    // any shorter step, becomes a step of the tolerance into the longer
    // side, which closes that side. A lower value moves
    // the interval's end on the far side of the best point to it; a higher
    // one moves the end on its own side to it. Done when the best point is
    // within twice the tolerance √ε|x| + tolerance/2 of both ends (a
    // minimum's position is known only to √ε of its value's precision).
    expected<minimum, error> minimize(const function<double(double)>& f, double a, double b, const solve_options& o) {
        if (a > b) {
            std::swap(a, b);
        }
        if (std::isnan(a) || std::isnan(b)) {
            return unexpected(detail::ErrorAccess::make(errc::not_finite, "minimize: a NaN bound"));
        }
        constexpr double Golden = 0.38196601125010515;   // (3 - √5) / 2
        const double rel = std::sqrt(Eps);
        double lo = a, hi = b;
        const double x0 = a + Golden * (b - a);
        Sample low[3] = {{x0, f(x0)}, {x0, 0}, {x0, 0}};   // the lowest samples, best first
        if (std::isnan(low[0].f)) {
            return unexpected(detail::ErrorAccess::make(errc::not_finite, "minimize: the function gave NaN"));
        }
        size_t kept = 1;
        double last_step = b - a, step_before = b - a;   // the last two steps' lengths
        double mark = b - a;   // the length at the last halving
        int since_mark = 0;
        for (uint32_t it = 0; it < o.max_iterations; ++it) {
            const Sample& best = low[0];
            const double tol = rel * std::fabs(best.x) + 0.5 * o.tolerance;
            if (best.x - lo <= 2 * tol && hi - best.x <= 2 * tol) {
                return minimum{best.x, best.f, it};
            }
            const bool up_longer = hi - best.x > best.x - lo;   // the longer side of the best point
            double step = std::numeric_limits<double>::quiet_NaN();
            const double t = kept == 3 ? parabola_step(low[0], low[1], low[2]) : step;
            if (std::fabs(t) < tol) {
                // the vertex within the tolerance of the best point: a step
                // of the tolerance into the longer side closes that side
                step = up_longer ? tol : -tol;
            } else if (since_mark < 3 && best.x + t > lo + 0.5 * tol && best.x + t < hi - 0.5 * tol && std::fabs(t) <= step_before) {
                step = t;
            } else {
                step = Golden * ((up_longer ? hi : lo) - best.x);
            }
            if (std::fabs(step) < tol) {
                step = up_longer ? tol : -tol;
            }
            const Sample s{best.x + step, f(best.x + step)};
            if (std::isnan(s.f)) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "minimize: the function gave NaN"));
            }
            step_before = last_step;
            last_step = std::fabs(step);
            if (s.f <= best.f) {
                (s.x < best.x ? hi : lo) = best.x;
            } else {
                (s.x < best.x ? lo : hi) = s.x;
            }
            // insert into the lowest three (positions distinct), best first
            size_t at = kept;
            while (at > 0 && s.f <= low[at - 1].f) {
                --at;
            }
            if (at < 3) {
                for (size_t k = std::min<size_t>(kept, 2); k > at; --k) {
                    low[k] = low[k - 1];
                }
                low[at] = s;
                kept = std::min<size_t>(kept + 1, 3);
            }
            const double now = hi - lo;
            if (now <= 0.5 * mark) {
                mark = now;
                since_mark = 0;
            } else {
                ++since_mark;
            }
        }
        return unexpected(detail::ErrorAccess::make(errc::limit_reached, "minimize: no convergence within max_iterations"));
    }

    // ---- Nelder–Mead

    expected<optimum, error> nelder_mead(const objective& f, span<const double> x0, const optimize_options& o) {
        const size_t n = x0.size();
        const uint32_t max_eval = evaluation_limit(o, n);
        optimum out;
        std::vector<double> pts((n + 1) * n);
        std::vector<double> vals(n + 1);
        uint32_t evals = 0;
        auto eval = [&](const double* p) {
            ++evals;
            return f(span<const double>(p, n));
        };
        for (size_t i = 0; i <= n; ++i) {
            double* p = pts.data() + i * n;
            std::copy(x0.begin(), x0.end(), p);
            if (i > 0) {
                p[i - 1] = p[i - 1] != 0 ? 1.05 * p[i - 1] : 0.00025;
            }
            vals[i] = eval(p);
            if (std::isnan(vals[i])) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "nelder_mead: the function gave NaN"));
            }
        }
        std::vector<size_t> order(n + 1);
        std::vector<double> centroid(n), xr(n), xe(n), xc(n);
        uint32_t it = 0;
        bool converged = n == 0;
        while (!converged && it < o.max_iterations && evals < max_eval) {
            std::iota(order.begin(), order.end(), size_t(0));
            std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return vals[a] < vals[b]; });
            {
                // the best first: the points and values reordered
                std::vector<double> p2(pts.size()), v2(n + 1);
                for (size_t i = 0; i <= n; ++i) {
                    std::copy(pts.begin() + ptrdiff_t(order[i] * n), pts.begin() + ptrdiff_t(order[i] * n + n), p2.begin() + ptrdiff_t(i * n));
                    v2[i] = vals[order[i]];
                }
                pts.swap(p2);
                vals.swap(v2);
            }
            double dx = 0, dfv = 0;
            for (size_t i = 1; i <= n; ++i) {
                dfv = std::max(dfv, std::fabs(vals[i] - vals[0]));
                for (size_t j = 0; j < n; ++j) {
                    dx = std::max(dx, std::fabs(pts[i * n + j] - pts[j]));
                }
            }
            if (dx <= o.tolerance && dfv <= o.tolerance) {
                converged = true;
                break;
            }
            ++it;
            std::fill(centroid.begin(), centroid.end(), 0.0);
            for (size_t i = 0; i < n; ++i) {
                for (size_t j = 0; j < n; ++j) {
                    centroid[j] += pts[i * n + j];
                }
            }
            for (double& c : centroid) {
                c /= double(n);
            }
            const double* worst = pts.data() + n * n;
            for (size_t j = 0; j < n; ++j) {
                xr[j] = centroid[j] + (centroid[j] - worst[j]);
            }
            const double fr = eval(xr.data());
            if (std::isnan(fr)) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "nelder_mead: the function gave NaN"));
            }
            auto replace_worst = [&](const std::vector<double>& p, double v) {
                std::copy(p.begin(), p.end(), pts.begin() + ptrdiff_t(n * n));
                vals[n] = v;
            };
            if (fr < vals[0]) {
                for (size_t j = 0; j < n; ++j) {
                    xe[j] = centroid[j] + 2.0 * (xr[j] - centroid[j]);
                }
                const double fe = eval(xe.data());
                if (std::isnan(fe)) {
                    return unexpected(detail::ErrorAccess::make(errc::not_finite, "nelder_mead: the function gave NaN"));
                }
                if (fe < fr) {
                    replace_worst(xe, fe);
                } else {
                    replace_worst(xr, fr);
                }
                continue;
            }
            if (fr < vals[n - 1]) {
                replace_worst(xr, fr);
                continue;
            }
            const bool outside = fr < vals[n];
            for (size_t j = 0; j < n; ++j) {
                xc[j] = outside ? centroid[j] + 0.5 * (xr[j] - centroid[j]) : centroid[j] + 0.5 * (worst[j] - centroid[j]);
            }
            const double fc = eval(xc.data());
            if (std::isnan(fc)) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "nelder_mead: the function gave NaN"));
            }
            if (outside ? fc <= fr : fc < vals[n]) {
                replace_worst(xc, fc);
                continue;
            }
            // shrink towards the best
            for (size_t i = 1; i <= n; ++i) {
                double* p = pts.data() + i * n;
                for (size_t j = 0; j < n; ++j) {
                    p[j] = pts[j] + 0.5 * (p[j] - pts[j]);
                }
                vals[i] = eval(p);
                if (std::isnan(vals[i])) {
                    return unexpected(detail::ErrorAccess::make(errc::not_finite, "nelder_mead: the function gave NaN"));
                }
            }
        }
        size_t best = 0;
        for (size_t i = 1; i <= n; ++i) {
            if (vals[i] < vals[best]) {
                best = i;
            }
        }
        out.x = vector<double>(pts.begin() + ptrdiff_t(best * n), pts.begin() + ptrdiff_t(best * n + n));
        out.value = vals[best];
        out.iterations = it;
        out.evaluations = evals;
        out.converged = converged;
        return out;
    }

    // ---- L-BFGS

    namespace {
        struct LineResult {
            double step = 0;
            bool ok = false;
            bool nan = false;
        };

        // One point of φ(α) = f(x + α d): the step, the value, the slope
        // φ'(α) = ∇f(x + α d)·d
        struct LinePoint {
            double step, value, slope;
        };

        // The minimizer, as a fraction of the way from `from` to `to`, of
        // the cubic with the two points' values and slopes. With h = b - a
        // and p(s) = f_a + g_a h s + c2 s² + c3 s³ (s in [0, 1]): p(1) = f_b
        // and p'(1) = g_b h give c2 + c3 = D = f_b - f_a - g_a h and 2c2 +
        // 3c3 = G = (g_b - g_a) h, so c3 = G - 2D, c2 = 3D - G; p' = 0 with
        // p'' > 0 at s = -g_a h / (c2 + √(c2² - 3 c3 g_a h)) (the form that
        // holds for c3 = 0 too). Without such a minimizer, that of the
        // parabola of f_a, g_a and f_b (s = -g_a h / 2D, D > 0); NaN when
        // neither has one
        double interpolate(const LinePoint& from, const LinePoint& to) noexcept {
            const double h = to.step - from.step;
            const double ga = from.slope * h;
            const double D = to.value - from.value - ga;
            const double G = (to.slope - from.slope) * h;
            const double c3 = G - 2.0 * D, c2 = 3.0 * D - G;
            const double disc = c2 * c2 - 3.0 * c3 * ga;
            if (disc >= 0) {
                const double den = c2 + std::sqrt(disc);
                if (den > 0) {
                    return -ga / den;
                }
            }
            if (D > 0) {
                return -ga / (2.0 * D);
            }
            return std::numeric_limits<double>::quiet_NaN();
        }

        // A step meeting the strong Wolfe conditions,
        //   φ(α) ≤ φ(0) + 1e-4·α φ'(0)   (enough decrease),
        //   |φ'(α)| ≤ 0.9·|φ'(0)|         (the slope flattened),
        // in two phases. Growing: from the first trial the step triples
        // until a trial fails the decrease, rises above the previous one or
        // has a non-negative slope; then a minimizer of φ with both
        // conditions lies between that trial and the previous one. Narrowing:
        // `good` is the end with the least value that meets the decrease, its
        // slope pointing into the interval; the next trial is the
        // interpolated minimizer of the two ends, kept within the middle 80 %
        // of the interval (so that it shrinks by at least a tenth a trial);
        // a trial that fails the decrease or does not improve on `good`
        // becomes the other end, else it becomes `good` (the old good the
        // other end if the slope changed sign). At most 20 evaluations; x,
        // fx and g move to the point found (the best one with enough
        // decrease when the search ends early)
        template<class Eval>
        LineResult wolfe_search(Eval&& eval, size_t n, std::vector<double>& x, double& fx, std::vector<double>& g, const std::vector<double>& d,
                                double first, std::vector<double>& xt, std::vector<double>& gt) {
            constexpr double Decrease = 1e-4, Flatten = 0.9, Largest = 1e20;
            constexpr int Trials = 20;
            const LinePoint origin{0.0, fx, detail::dot(g.data(), d.data(), n)};
            std::vector<double> x_good, g_good;   // the arguments of `good` when it is not the origin
            LinePoint good = origin, other = origin;
            const auto decreases = [&](const LinePoint& t) noexcept { return t.value <= origin.value + Decrease * t.step * origin.slope; };
            const auto flat = [&](const LinePoint& t) noexcept { return std::fabs(t.slope) <= Flatten * -origin.slope; };
            const auto try_step = [&](double step, LinePoint& t) {
                for (size_t i = 0; i < n; ++i) {
                    xt[i] = x[i] + step * d[i];
                }
                const double v = eval(xt, gt);
                t = {step, v, detail::dot(gt.data(), d.data(), n)};
                return !std::isnan(v);
            };
            const auto accept = [&](double step) {
                x = xt;
                g = gt;
                fx = good.value;
                return LineResult{step, true, false};
            };
            const auto keep_good = [&](const LinePoint& t) {
                good = t;
                x_good = xt;
                g_good = gt;
            };
            int used = 0;
            bool bracketed = false;
            double step = std::min(first, Largest);
            LinePoint previous = origin;
            while (used < Trials && !bracketed) {
                LinePoint t;
                ++used;
                if (!try_step(step, t)) {
                    return {0, false, true};
                }
                if (!decreases(t) || (used > 1 && t.value >= previous.value)) {
                    other = t;   // good stays the previous point
                    bracketed = true;
                } else if (flat(t)) {
                    good = t;
                    return accept(step);
                } else if (t.slope >= 0) {
                    other = previous;
                    keep_good(t);
                    bracketed = true;
                } else {
                    keep_good(t);
                    previous = t;
                    if (step >= Largest) {
                        break;
                    }
                    step = std::min(3.0 * step, Largest);
                }
            }
            while (bracketed && used < Trials) {
                const double width = other.step - good.step;
                if (std::fabs(width) <= Eps * std::max(1.0, std::fabs(good.step))) {
                    break;
                }
                double s = interpolate(good, other);
                if (!(s >= 0.1 && s <= 0.9)) {
                    s = std::isnan(s) ? 0.5 : std::clamp(s, 0.1, 0.9);
                }
                LinePoint t;
                ++used;
                if (!try_step(good.step + s * width, t)) {
                    return {0, false, true};
                }
                if (!decreases(t) || t.value >= good.value) {
                    other = t;
                    continue;
                }
                if (flat(t)) {
                    good = t;
                    return accept(t.step);
                }
                if (t.slope * width >= 0) {
                    other = good;
                }
                keep_good(t);
            }
            if (good.step > 0) {
                x = x_good;
                g = g_good;
                fx = good.value;
                return {good.step, true, false};
            }
            return {0, false, false};
        }
    }

    expected<optimum, error> lbfgs(const objective& f, const gradient& grad, span<const double> x0, const optimize_options& o) {
        const size_t n = x0.size();
        constexpr size_t M = 10;
        const uint32_t max_eval = evaluation_limit(o, n);
        uint32_t evals = 0;
        auto eval = [&](const std::vector<double>& x, std::vector<double>& g) {
            ++evals;
            const span<const double> xs(x.data(), n);
            const double v = f(xs);
            grad(xs, span<double>(g.data(), n));
            for (double e : g) {
                if (std::isnan(e)) {
                    return std::numeric_limits<double>::quiet_NaN();
                }
            }
            return v;
        };
        std::vector<double> x(x0.begin(), x0.end()), g(n), d(n), xt(n), gt(n), xprev(n), gprev(n);
        double fx = eval(x, g);
        if (std::isnan(fx)) {
            return unexpected(detail::ErrorAccess::make(errc::not_finite, "lbfgs: the function or the gradient gave NaN"));
        }
        std::vector<double> s(M * n), y(M * n), rho(M), alpha(M);
        size_t stored = 0, head = 0;
        auto norm_inf = [&](const std::vector<double>& v) {
            double m = 0;
            for (double e : v) {
                m = std::max(m, std::fabs(e));
            }
            return m;
        };
        optimum out;
        // the gradient's tolerance scaled by the start's value (fixed: a run
        // that diverges does not loosen it)
        const double gtol = o.tolerance * std::max(1.0, std::fabs(fx));
        bool converged = n == 0 || norm_inf(g) <= gtol;
        uint32_t it = 0;
        while (!converged && it < o.max_iterations && evals < max_eval) {
            // the two-loop recursion: d = -H g
            for (size_t i = 0; i < n; ++i) {
                d[i] = -g[i];
            }
            for (size_t k = 0; k < stored; ++k) {
                const size_t idx = (head + M - 1 - k) % M;
                const double a = rho[idx] * detail::dot(s.data() + idx * n, d.data(), n);
                alpha[idx] = a;
                detail::axpy(d.data(), y.data() + idx * n, -a, n);
            }
            double first_step = 1.0;
            if (stored > 0) {
                const size_t last = (head + M - 1) % M;
                const double yy = detail::dot(y.data() + last * n, y.data() + last * n, n);
                const double scale = 1.0 / (rho[last] * yy);
                for (double& e : d) {
                    e *= scale;
                }
            } else {
                double gn = 0;
                for (double e : g) {
                    gn += e * e;
                }
                first_step = 1.0 / std::max(std::sqrt(gn), 1e-300);
            }
            for (size_t k = stored; k-- > 0;) {
                const size_t idx = (head + M - 1 - k) % M;
                const double b = rho[idx] * detail::dot(y.data() + idx * n, d.data(), n);
                detail::axpy(d.data(), s.data() + idx * n, alpha[idx] - b, n);
            }
            double dg = detail::dot(d.data(), g.data(), n);
            if (!(dg < 0)) {
                // not a descent direction: the history dropped, steepest descent
                stored = 0;
                for (size_t i = 0; i < n; ++i) {
                    d[i] = -g[i];
                }
                double gn = detail::dot(g.data(), g.data(), n);
                first_step = 1.0 / std::max(std::sqrt(gn), 1e-300);
            }
            xprev = x;
            gprev = g;
            const double fprev = fx;
            const LineResult ls = wolfe_search(eval, n, x, fx, g, d, first_step, xt, gt);
            ++it;
            if (ls.nan) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "lbfgs: the function or the gradient gave NaN"));
            }
            if (!ls.ok) {
                if (stored > 0) {
                    stored = 0;   // once more from steepest descent
                    continue;
                }
                break;
            }
            // the pair (s, y), kept when its curvature is positive
            double sy = 0, yy = 0;
            double* sp = s.data() + head * n;
            double* yp = y.data() + head * n;
            for (size_t i = 0; i < n; ++i) {
                sp[i] = x[i] - xprev[i];
                yp[i] = g[i] - gprev[i];
                sy += sp[i] * yp[i];
                yy += yp[i] * yp[i];
            }
            if (sy > Eps * yy) {
                rho[head] = 1.0 / sy;
                head = (head + 1) % M;
                stored = std::min(stored + 1, M);
            }
            if (norm_inf(g) <= gtol) {
                converged = true;
                break;
            }
            if (fprev - fx <= 10 * Eps * std::max({std::fabs(fprev), std::fabs(fx), 1.0})) {
                break;   // no progress left at this precision
            }
        }
        out.x = vector<double>(x.begin(), x.end());
        out.value = fx;
        out.iterations = it;
        out.evaluations = evals;
        out.converged = converged;
        return out;
    }

    // ---- Levenberg–Marquardt

    expected<optimum, error> levenberg_marquardt(const residuals& res, size_t m, span<const double> x0, const optimize_options& o,
                                                  const jacobian& jac) {
        const size_t n = x0.size();
        if (m == 0) {
            throw invalid_argument("sgcl::math::levenberg_marquardt: no residuals (m = 0)");
        }
        // the default cap: 200 steps a variable and one more, each with the
        // n residual calls of a Jacobian by differences when none is given
        const uint32_t max_eval = o.max_evaluations ? o.max_evaluations
                                                    : uint32_t(std::min<uint64_t>(UINT32_MAX, 200 * (uint64_t(n) + 1) * (jac ? 1 : uint64_t(n) + 1)));
        uint32_t evals = 0;
        std::vector<double> x(x0.begin(), x0.end()), r(m), rt(m), xt(n), step(n), dscale(n, 0.0), colnorm(n), gvec(n);
        auto eval = [&](const std::vector<double>& at, std::vector<double>& out) {
            ++evals;
            res(span<const double>(at.data(), n), span<double>(out.data(), m));
            double c = 0;
            for (double e : out) {
                c += e * e;
            }
            return 0.5 * c;
        };
        matrix J(m, n);
        auto jacobian_at = [&]() -> bool {
            if (jac) {
                jac(span<const double>(x.data(), n), J.view());
            } else {
                std::vector<double> xh = x;
                for (size_t i = 0; i < n; ++i) {
                    // relative to the parameter (a parameter of 1e-9 next to
                    // one of 1e3 gets its own scale), √ε where it is 0
                    const double h = std::sqrt(Eps) * (x[i] != 0 ? std::fabs(x[i]) : 1.0);
                    xh[i] = x[i] + h;
                    const double hh = xh[i] - x[i];   // the step as represented
                    eval(xh, rt);
                    for (size_t k = 0; k < m; ++k) {
                        J(k, i) = (rt[k] - r[k]) / hh;
                    }
                    xh[i] = x[i];
                }
            }
            return detail::all_finite(J.data(), J.size());
        };
        double cost = eval(x, r);
        if (std::isnan(cost)) {
            return unexpected(detail::ErrorAccess::make(errc::not_finite, "levenberg_marquardt: the residuals gave NaN"));
        }
        if (!jacobian_at()) {
            return unexpected(detail::ErrorAccess::make(errc::not_finite, "levenberg_marquardt: the Jacobian gave NaN"));
        }
        double lambda = 1e-3, nu = 2;
        bool converged = n == 0;
        uint32_t it = 0;
        bool stopping = false;
        const double rnorm0 = std::sqrt(2.0 * cost);
        matrix aug(m + n, n);
        std::vector<double> rhs(m + n);
        while (!converged && it < o.max_iterations && evals < max_eval) {
            ++it;
            // Moré's scaling: the largest column norm of J seen so far
            for (size_t i = 0; i < n; ++i) {
                double c = 0;
                for (size_t k = 0; k < m; ++k) {
                    c += J(k, i) * J(k, i);
                }
                colnorm[i] = std::sqrt(c);
                dscale[i] = std::max(dscale[i], colnorm[i]);
                if (dscale[i] == 0) {
                    dscale[i] = 1;
                }
            }
            // stationary: the largest cosine between r and a column of J at
            // most the tolerance (free of the residuals' and the
            // parameters' units); an exact fit (r = 0) is one
            const double rnorm = std::sqrt(2.0 * cost);   // cost = ½‖r‖²
            double cosine = 0;
            for (size_t i = 0; i < n; ++i) {
                double s = 0;
                for (size_t k = 0; k < m; ++k) {
                    s += J(k, i) * r[k];
                }
                gvec[i] = s;
                if (colnorm[i] > 0 && rnorm > 0) {
                    cosine = std::max(cosine, std::fabs(s) / (colnorm[i] * rnorm));
                }
            }
            if (cosine <= o.tolerance) {
                converged = true;
                break;
            }
            // where the step or the decrease test stopped the iteration: a
            // point is reported converged only if it is stationary to √tol
            // (the step's own rounding) or its residuals fell to the
            // rounding of the start's (a zero-residual problem, where r is
            // noise and its cosine says nothing)
            const auto settled = [&]() noexcept { return cosine <= std::sqrt(o.tolerance) || rnorm <= std::sqrt(Eps) * rnorm0; };
            if (stopping) {
                converged = settled();
                break;
            }
            // min ‖[J; √λ D] δ + [r; 0]‖ by QR, in u = D δ: [J D⁻¹; √λ I] u
            // = [-r; 0], every column of J D⁻¹ of norm at most 1, so that the
            // QR's rank test (relative to its largest diagonal entry) does
            // not take a column of small units for a dependent one (MGH10:
            // columns 1e14 apart, every step refused as rank-deficient)
            for (size_t k = 0; k < m; ++k) {
                for (size_t i = 0; i < n; ++i) {
                    aug(k, i) = J(k, i) / dscale[i];
                }
                rhs[k] = -r[k];
            }
            const double sl = std::sqrt(lambda);
            for (size_t i = 0; i < n; ++i) {
                for (size_t c = 0; c < n; ++c) {
                    aug(m + i, c) = i == c ? sl : 0.0;
                }
                rhs[m + i] = 0;
            }
            auto sol = qr(aug).solve(span<const double>(rhs.data(), rhs.size()));
            if (!sol.has_value()) {
                lambda *= nu;
                nu *= 2;
                if (!(lambda < 1e300)) {
                    break;
                }
                continue;
            }
            double snorm = 0, xnorm = 0, dnorm = 0;
            for (size_t i = 0; i < n; ++i) {
                step[i] = sol.value()[i] / dscale[i];
                xt[i] = x[i] + step[i];
                snorm += step[i] * step[i] * dscale[i] * dscale[i];
                xnorm += x[i] * x[i] * dscale[i] * dscale[i];
                dnorm += dscale[i] * dscale[i];
            }
            // the step's test in D's units on both sides (scaling the
            // residuals scales D: the test does not move). It means
            // convergence only for a step near the Gauss–Newton one (λ ≤ 1:
            // the damping below the curvature): a step made short by a λ
            // that rejections raised says nothing of stationarity, and the
            // iteration goes on (the cosine test, the evaluations or λ's
            // bound ends it)
            const bool near_gauss_newton = lambda <= 1;
            if (near_gauss_newton && std::sqrt(snorm) <= o.tolerance * (std::sqrt(xnorm) + o.tolerance * std::sqrt(dnorm))) {
                converged = settled();
                break;
            }
            const double trial = eval(xt, rt);
            if (!(trial <= std::numeric_limits<double>::max())) {
                // NaN or infinite residuals at the trial point: rejected, the
                // region shrinks (λ up), as for a step that does not reduce
                lambda *= nu;
                nu *= 2;
                if (!(lambda < 1e300)) {
                    break;
                }
                continue;
            }
            // the reduction the linear model predicts: ½(‖r‖² - ‖r + Jδ‖²)
            double model = 0;
            for (size_t k = 0; k < m; ++k) {
                double v = r[k];
                for (size_t i = 0; i < n; ++i) {
                    v += J(k, i) * step[i];
                }
                model += v * v;
            }
            const double predicted = cost - 0.5 * model;
            const double rho_ratio = predicted > 0 ? (cost - trial) / predicted : -1;
            if (rho_ratio > 0) {
                const double previous = cost;
                x = xt;
                r = rt;
                cost = trial;
                const double t = 2 * rho_ratio - 1;
                lambda *= std::max(1.0 / 3.0, 1.0 - t * t * t);
                nu = 2;
                if (!jacobian_at()) {
                    return unexpected(detail::ErrorAccess::make(errc::not_finite, "levenberg_marquardt: the Jacobian gave NaN"));
                }
                if (near_gauss_newton && previous - cost <= o.tolerance * o.tolerance * previous) {
                    stopping = true;   // judged at the new point, at the top of the loop
                }
            } else {
                lambda *= nu;
                nu *= 2;
                if (!(lambda < 1e300)) {
                    break;
                }
            }
        }
        optimum out;
        out.x = vector<double>(x.begin(), x.end());
        out.value = cost;
        out.iterations = it;
        out.evaluations = evals;
        out.converged = converged;
        return out;
    }
}
