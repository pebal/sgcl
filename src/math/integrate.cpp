//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The integrals and ODEs of sgcl/math/integrate.h (DESIGN 627), from the
// methods' descriptions: Piessens, de Doncker-Kapenga, Überhuber and Kahaner,
// QUADPACK (1983), section 2 (the 21-point Kronrod extension of the 10-point
// Gauss rule, its error estimate, global adaptive bisection, extrapolation
// by Wynn's ε-algorithm); Takahasi and Mori (1974) for tanh–sinh; Dormand
// and Prince (1980) for the Runge–Kutta pair and Hairer, Nørsett and Wanner,
// Solving ODEs I (II.4 step-size control, the initial step, II.6 the
// continuous extension). The Gauss–Kronrod nodes and weights are computed by
// tools/math_tables.py.
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/math/error.h>
#include <sgcl/math/matrix.h>
#include <src/math/linalg_state.h>
#include <src/math/math_tables.h>

#include <sgcl/math/integrate.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace sgcl::inline v1::math {
    namespace {
        constexpr double Eps = std::numeric_limits<double>::epsilon();
        constexpr double HalfPi = 1.5707963267948966;

        struct Piece {
            double a, b, value, error;
            uint32_t depth;
        };

        struct Rule {
            double value, error;
            bool finite;
        };

        // The 21-point Kronrod rule on [a, b] and its error against the
        // 10-point Gauss rule, scaled as QUADPACK's QK21 does
        template<class G>
        Rule kronrod21(const G& g, double a, double b) {
            using namespace detail::tables;
            const double c = 0.5 * (a + b), h = 0.5 * (b - a), ah = std::fabs(h);
            const double fc = g(c);
            double resk = gk21_wk[10] * fc, resg = 0, resabs = std::fabs(resk);
            double fv1[10], fv2[10];
            bool finite = std::isfinite(fc);
            for (int i = 0; i < 10; ++i) {
                const double x = h * gk21_x[i];
                const double f1 = g(c - x), f2 = g(c + x);
                finite = finite && std::isfinite(f1) && std::isfinite(f2);
                fv1[i] = f1;
                fv2[i] = f2;
                resk += gk21_wk[i] * (f1 + f2);
                resg += gk21_wg[i] * (f1 + f2);
                resabs += gk21_wk[i] * (std::fabs(f1) + std::fabs(f2));
            }
            const double mean = 0.5 * resk;
            double resasc = gk21_wk[10] * std::fabs(fc - mean);
            for (int i = 0; i < 10; ++i) {
                resasc += gk21_wk[i] * (std::fabs(fv1[i] - mean) + std::fabs(fv2[i] - mean));
            }
            const double value = resk * h;
            resabs *= ah;
            resasc *= ah;
            double err = std::fabs((resk - resg) * h);
            if (resasc != 0 && err != 0) {
                err = resasc * std::min(1.0, std::pow(200.0 * err / resasc, 1.5));
            }
            if (resabs > std::numeric_limits<double>::min() / (50 * Eps)) {
                err = std::max(50 * Eps * resabs, err);
            }
            return {value, err, finite};
        }

        // Wynn's ε-algorithm over s (the last 50 values): the estimate of the
        // highest even column and an estimate of its error
        bool epsilon_extrapolate(const std::vector<double>& s, double& value, double& error) {
            const size_t n = s.size();
            if (n < 3) {
                return false;
            }
            std::vector<double> prev(n + 1, 0.0), cur(s.begin(), s.end());   // ε_{-1} = 0, ε_0 = s
            std::vector<double> best;   // the last value of each even column
            best.push_back(cur.back());
            for (size_t k = 1; k < n; ++k) {
                std::vector<double> next(cur.size() - 1);
                for (size_t i = 0; i + 1 < cur.size(); ++i) {
                    const double d = cur[i + 1] - cur[i];
                    if (d == 0 || !std::isfinite(d)) {
                        next.resize(i);
                        break;
                    }
                    next[i] = prev[i + 1] + 1.0 / d;
                }
                if (next.empty()) {
                    break;
                }
                prev = std::move(cur);
                cur = std::move(next);
                if (k % 2 == 0) {
                    best.push_back(cur.back());
                }
            }
            value = best.back();
            if (best.size() >= 2) {
                error = std::fabs(best.back() - best[best.size() - 2]);
                if (best.size() >= 3) {
                    error = std::max(error, std::fabs(best[best.size() - 2] - best[best.size() - 3]));
                }
            } else {
                error = std::fabs(s.back() - s[n - 2]);
            }
            return std::isfinite(value);
        }

        bool heap_less(const Piece& x, const Piece& y) noexcept {
            return x.error < y.error;
        }

        template<class G>
        expected<integral, error> adaptive(const G& g, double a, double b, const quad_options& o, uint32_t& evals) {
            std::vector<Piece> heap;   // grows by doubling with the bisections (no reserve ahead of need)
            Rule r = kronrod21(g, a, b);
            evals += 21;
            if (!r.finite) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "integrate: the function gave NaN or infinity"));
            }
            heap.push_back({a, b, r.value, r.error, 0});
            double total = r.value, total_err = r.error;
            size_t resum_at = 16;
            std::vector<double> depths;   // the estimate each time a new depth is reached
            uint32_t deepest = 0;
            double ex_value = 0, ex_error = std::numeric_limits<double>::infinity();
            int ex_count = 0;
            for (;;) {
                const double tol = std::max(o.abs_tolerance, o.rel_tolerance * std::fabs(total));
                if (total_err <= tol) {
                    return integral{total, total_err, evals};
                }
                if (ex_count >= 3 && ex_error <= std::max(o.abs_tolerance, o.rel_tolerance * std::fabs(ex_value))) {
                    return integral{ex_value, ex_error, evals};
                }
                if (heap.size() >= o.max_intervals) {
                    if (ex_count >= 3 && ex_error < total_err) {
                        return unexpected(detail::ErrorAccess::make(errc::limit_reached, "integrate: max_intervals reached before the tolerance (extrapolated)"));
                    }
                    return unexpected(detail::ErrorAccess::make(errc::limit_reached, "integrate: max_intervals reached before the tolerance"));
                }
                std::pop_heap(heap.begin(), heap.end(), heap_less);
                const Piece p = heap.back();
                heap.pop_back();
                const double m = 0.5 * (p.a + p.b);
                if (!(m > std::min(p.a, p.b) && m < std::max(p.a, p.b))) {
                    return unexpected(detail::ErrorAccess::make(errc::no_convergence, "integrate: an interval too small to bisect before the tolerance"));
                }
                const Rule left = kronrod21(g, p.a, m), right = kronrod21(g, m, p.b);
                evals += 42;
                if (!left.finite || !right.finite) {
                    return unexpected(detail::ErrorAccess::make(errc::not_finite, "integrate: the function gave NaN or infinity"));
                }
                heap.push_back({p.a, m, left.value, left.error, p.depth + 1});
                std::push_heap(heap.begin(), heap.end(), heap_less);
                heap.push_back({m, p.b, right.value, right.error, p.depth + 1});
                std::push_heap(heap.begin(), heap.end(), heap_less);
                // running sums, summed again from the pieces each time their
                // number doubles (no drift; linear work in all)
                total += (left.value + right.value) - p.value;
                total_err += (left.error + right.error) - p.error;
                if (heap.size() >= resum_at) {
                    total = 0;
                    total_err = 0;
                    for (const Piece& q : heap) {
                        total += q.value;
                        total_err += q.error;
                    }
                    resum_at *= 2;
                }
                if (p.depth + 1 > deepest) {
                    deepest = p.depth + 1;
                    depths.push_back(total);
                    if (depths.size() > 50) {
                        depths.erase(depths.begin());
                    }
                    double v, e;
                    if (epsilon_extrapolate(depths, v, e)) {
                        ex_value = v;
                        ex_error = std::max(e, 50 * Eps * std::fabs(v));
                        ++ex_count;
                    }
                }
            }
        }
    }

    expected<integral, error> integrate(const function<double(double)>& f, double a, double b, const quad_options& o) {
        if (std::isnan(a) || std::isnan(b)) {
            return unexpected(detail::ErrorAccess::make(errc::not_finite, "integrate: a NaN bound"));
        }
        if (a == b) {
            return integral{0, 0, 0};
        }
        if (a > b) {
            auto r = integrate(f, b, a, o);
            if (r.has_value()) {
                r.value().value = -r.value().value;
            }
            return r;
        }
        uint32_t evals = 0;
        const bool lo_inf = std::isinf(a), hi_inf = std::isinf(b);
        if (!lo_inf && !hi_inf) {
            return adaptive([&](double x) { return f(x); }, a, b, o, evals);
        }
        if (lo_inf && hi_inf) {
            // x = t / (1 - t²), dx = (1 + t²) / (1 - t²)² dt
            return adaptive(
                [&](double t) {
                    const double u = 1.0 - t * t;
                    return f(t / u) * (1.0 + t * t) / (u * u);
                },
                -1.0, 1.0, o, evals);
        }
        if (hi_inf) {
            // x = a + t / (1 - t)
            return adaptive(
                [&](double t) {
                    const double u = 1.0 - t;
                    return f(a + t / u) / (u * u);
                },
                0.0, 1.0, o, evals);
        }
        return adaptive(
            [&](double t) {
                const double u = 1.0 - t;
                return f(b - t / u) / (u * u);
            },
            0.0, 1.0, o, evals);
    }

    expected<integral, error> integrate_singular(const function<double(double)>& f, double a, double b, const quad_options& o) {
        if (std::isnan(a) || std::isnan(b)) {
            return unexpected(detail::ErrorAccess::make(errc::not_finite, "integrate_singular: a NaN bound"));
        }
        if (a == b) {
            return integral{0, 0, 0};
        }
        if (a > b) {
            auto r = integrate_singular(f, b, a, o);
            if (r.has_value()) {
                r.value().value = -r.value().value;
            }
            return r;
        }
        if (std::isinf(a) || std::isinf(b)) {
            return unexpected(detail::ErrorAccess::make(errc::infinite_bound, "integrate_singular: finite bounds wanted (integrate takes infinite ones)"));
        }
        const double c = 0.5 * (a + b), hw = 0.5 * (b - a);
        uint32_t evals = 0;
        bool bad = false;
        // the sum over the nodes t = k h of one level: the center once, then
        // both sides while the nodes stay inside and their terms count
        auto level_sum = [&](double h, bool odd_only) {
            double s = 0;
            if (!odd_only) {
                const double fc = f(c);
                ++evals;
                bad = bad || !std::isfinite(fc);
                s += HalfPi * fc;
            }
            for (long k = 1;; ++k) {
                if (odd_only && (k % 2 == 0)) {
                    continue;
                }
                const double t = double(k) * h;
                if (t > 6.6) {
                    break;
                }
                const double u = HalfPi * std::sinh(t);
                const double e2u = std::exp(2 * u);
                const double dist = hw * 2.0 / (e2u + 1.0);   // (b - a)/2 (1 - tanh u)
                const double w = HalfPi * std::cosh(t) / (std::cosh(u) * std::cosh(u));
                if (!(dist > 0) || !(w > 0)) {
                    break;
                }
                // each side while its node is still inside: near a singular
                // end the other side's nodes have reached their end already
                const double xl = a + dist, xr = b - dist;
                const bool left = xl > a, right = xr < b;
                if (!left && !right) {
                    break;
                }
                double fl = 0, fr = 0;
                if (left) {
                    fl = f(xl);
                    ++evals;
                }
                if (right) {
                    fr = f(xr);
                    ++evals;
                }
                bad = bad || !std::isfinite(fl) || !std::isfinite(fr);
                const double term = w * (fl + fr);
                s += term;
                if (t > 3 && std::fabs(term) <= 1e-20 * std::fabs(s)) {
                    break;
                }
            }
            return s;
        };
        double h = 1.0;
        double sum = level_sum(h, false);
        double estimate = hw * h * sum, previous = estimate;
        if (bad) {
            return unexpected(detail::ErrorAccess::make(errc::not_finite, "integrate_singular: the function gave NaN or infinity"));
        }
        for (int level = 1; level <= 12; ++level) {
            h *= 0.5;
            sum += level_sum(h, true);
            if (bad) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "integrate_singular: the function gave NaN or infinity"));
            }
            previous = estimate;
            estimate = hw * h * sum;
            const double err = std::fabs(estimate - previous);
            if (level >= 3 && err <= std::max(o.abs_tolerance, o.rel_tolerance * std::fabs(estimate))) {
                return integral{estimate, err, evals};
            }
        }
        return unexpected(detail::ErrorAccess::make(errc::no_convergence, "integrate_singular: 12 levels without the tolerance"));
    }

    // ---- ODEs

    namespace {
        // Dormand–Prince 5(4)
        constexpr double c2 = 1.0 / 5, c3 = 3.0 / 10, c4 = 4.0 / 5, c5 = 8.0 / 9;
        constexpr double a21 = 1.0 / 5;
        constexpr double a31 = 3.0 / 40, a32 = 9.0 / 40;
        constexpr double a41 = 44.0 / 45, a42 = -56.0 / 15, a43 = 32.0 / 9;
        constexpr double a51 = 19372.0 / 6561, a52 = -25360.0 / 2187, a53 = 64448.0 / 6561, a54 = -212.0 / 729;
        constexpr double a61 = 9017.0 / 3168, a62 = -355.0 / 33, a63 = 46732.0 / 5247, a64 = 49.0 / 176, a65 = -5103.0 / 18656;
        constexpr double a71 = 35.0 / 384, a73 = 500.0 / 1113, a74 = 125.0 / 192, a75 = -2187.0 / 6784, a76 = 11.0 / 84;
        constexpr double e1 = 71.0 / 57600, e3 = -71.0 / 16695, e4 = 71.0 / 1920, e5 = -17253.0 / 339200, e6 = 22.0 / 525, e7 = -1.0 / 40;
        // the continuous extension of order 4 (Dormand and Prince's dense
        // output: the bump's weights)
        constexpr double d1 = -12715105075.0 / 11282082432.0, d3 = 87487479700.0 / 32700410799.0, d4 = -10690763975.0 / 1880347072.0,
                         d5 = 701980252875.0 / 199316789632.0, d6 = -1453857185.0 / 822651844.0, d7 = 69997945.0 / 29380423.0;
    }

    expected<matrix, error> solve_ode(const ode_function& f, span<const double> y0, span<const double> times, const ode_options& o) {
        const size_t n = y0.size();
        const size_t count = times.size();
        if (count == 0) {
            return matrix(0, n);
        }
        double dir = 0;
        for (size_t i = 1; i < count; ++i) {
            const double d = times[i] - times[i - 1];
            if (std::isnan(d)) {
                throw invalid_argument("sgcl::math::solve_ode: a NaN time");
            }
            if (d != 0) {
                const double s = d > 0 ? 1.0 : -1.0;
                if (dir != 0 && s != dir) {
                    throw invalid_argument("sgcl::math::solve_ode: times neither ascending nor descending");
                }
                dir = s;
            }
        }
        if (!std::isfinite(times[0]) || !std::isfinite(times[count - 1])) {
            throw invalid_argument("sgcl::math::solve_ode: infinite times");
        }
        matrix out = detail::MatrixAccess::make(count, n);
        for (size_t j = 0; j < n; ++j) {
            out(0, j) = y0[j];
        }
        size_t next = 1;
        while (next < count && times[next] == times[0]) {
            for (size_t j = 0; j < n; ++j) {
                out(next, j) = y0[j];
            }
            ++next;
        }
        if (next == count || n == 0) {
            return out;
        }
        std::vector<double> y(y0.begin(), y0.end()), yn(n), tmp(n), k1(n), k2(n), k3(n), k4(n), k5(n), k6(n), k7(n), r5(n);
        auto call = [&](double t, const std::vector<double>& at, std::vector<double>& dy) {
            f(t, span<const double>(at.data(), n), span<double>(dy.data(), n));
            return detail::all_finite(dy.data(), n);
        };
        const double t_end = times[count - 1];
        const double span = std::fabs(t_end - times[0]);
        const double hmax = o.max_step > 0 ? std::min(o.max_step, span) : span;
        double t = times[0];
        if (!call(t, y, k1)) {
            return unexpected(detail::ErrorAccess::make(errc::not_finite, "solve_ode: the function gave NaN or infinity"));
        }
        auto scaled_norm = [&](const std::vector<double>& v, const std::vector<double>& ref) {
            double s = 0;
            for (size_t i = 0; i < n; ++i) {
                const double sc = o.abs_tolerance + o.rel_tolerance * std::fabs(ref[i]);
                const double q = v[i] / sc;
                s += q * q;
            }
            return std::sqrt(s / double(n));
        };
        double h = o.first_step;
        if (!(h > 0)) {
            // Hairer's starting step: from the sizes of y0, f(y0) and an estimate of y''
            const double dn0 = scaled_norm(y, y), dn1 = scaled_norm(k1, y);
            double h0 = dn0 < 1e-5 || dn1 < 1e-5 ? 1e-6 : 0.01 * dn0 / dn1;
            h0 = std::min(h0, hmax);
            for (size_t i = 0; i < n; ++i) {
                tmp[i] = y[i] + dir * h0 * k1[i];
            }
            if (!call(t + dir * h0, tmp, k2)) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "solve_ode: the function gave NaN or infinity"));
            }
            for (size_t i = 0; i < n; ++i) {
                k3[i] = k2[i] - k1[i];
            }
            const double dn2 = scaled_norm(k3, y) / h0;
            const double big = std::max(dn1, dn2);
            const double h1 = big <= 1e-15 ? std::max(1e-6, h0 * 1e-3) : std::pow(0.01 / big, 0.2);
            h = std::min(100 * h0, h1);
        }
        h = std::min(h, hmax);
        bool rejected = false;
        uint64_t steps = 0;
        while (next < count) {
            if (steps >= o.max_steps) {
                return unexpected(detail::ErrorAccess::make(errc::limit_reached, "solve_ode: max_steps reached"));
            }
            const double remaining = std::fabs(t_end - t);
            double hs = std::min(h, remaining);
            if (hs < 16 * Eps * std::fabs(t) || !(hs > 0)) {
                return unexpected(detail::ErrorAccess::make(errc::no_convergence, "solve_ode: the step fell below the precision of t (stiff or singular)"));
            }
            const double hd = dir * hs;
            for (size_t i = 0; i < n; ++i) {
                tmp[i] = y[i] + hd * a21 * k1[i];
            }
            bool ok = call(t + c2 * hd, tmp, k2);
            for (size_t i = 0; ok && i < n; ++i) {
                tmp[i] = y[i] + hd * (a31 * k1[i] + a32 * k2[i]);
            }
            ok = ok && call(t + c3 * hd, tmp, k3);
            for (size_t i = 0; ok && i < n; ++i) {
                tmp[i] = y[i] + hd * (a41 * k1[i] + a42 * k2[i] + a43 * k3[i]);
            }
            ok = ok && call(t + c4 * hd, tmp, k4);
            for (size_t i = 0; ok && i < n; ++i) {
                tmp[i] = y[i] + hd * (a51 * k1[i] + a52 * k2[i] + a53 * k3[i] + a54 * k4[i]);
            }
            ok = ok && call(t + c5 * hd, tmp, k5);
            for (size_t i = 0; ok && i < n; ++i) {
                tmp[i] = y[i] + hd * (a61 * k1[i] + a62 * k2[i] + a63 * k3[i] + a64 * k4[i] + a65 * k5[i]);
            }
            ok = ok && call(t + hd, tmp, k6);
            for (size_t i = 0; ok && i < n; ++i) {
                yn[i] = y[i] + hd * (a71 * k1[i] + a73 * k3[i] + a74 * k4[i] + a75 * k5[i] + a76 * k6[i]);
            }
            ok = ok && call(t + hd, yn, k7);
            if (!ok) {
                return unexpected(detail::ErrorAccess::make(errc::not_finite, "solve_ode: the function gave NaN or infinity"));
            }
            ++steps;
            double err = 0;
            for (size_t i = 0; i < n; ++i) {
                const double e = hd * (e1 * k1[i] + e3 * k3[i] + e4 * k4[i] + e5 * k5[i] + e6 * k6[i] + e7 * k7[i]);
                const double sc = o.abs_tolerance + o.rel_tolerance * std::max(std::fabs(y[i]), std::fabs(yn[i]));
                const double q = e / sc;
                err += q * q;
            }
            err = std::sqrt(err / double(n));
            if (err <= 1.0) {
                // the times inside (t, t + hd]: the continuous extension
                const double t_new = hs == remaining ? t_end : t + hd;
                bool any = false;
                while (next < count && (dir > 0 ? times[next] <= t_new : times[next] >= t_new)) {
                    if (!any) {
                        for (size_t i = 0; i < n; ++i) {
                            r5[i] = hd * (d1 * k1[i] + d3 * k3[i] + d4 * k4[i] + d5 * k5[i] + d6 * k6[i] + d7 * k7[i]);
                        }
                        any = true;
                    }
                    // y(t + θh) = the cubic Hermite interpolant of the step
                    // (y and y' at both ends: y, k1, yn, k7) plus the bump
                    // θ²(1-θ)² times h Σ d_i k_i, which has value and slope 0
                    // at both ends and lifts the order to 4. The Hermite
                    // basis written about y: y + H_y·(yn - y) + H_0·h k1 +
                    // H_1·h k7, with H_y = θ²(3 - 2θ), H_0 = θ(1-θ)², H_1 =
                    // -θ²(1-θ) (the weights computed once per output time)
                    const double theta = (times[next] - t) / hd;
                    const double rest = 1.0 - theta;
                    const double hy = theta * theta * (3.0 - 2.0 * theta);
                    const double h0 = theta * rest * rest * hd;
                    const double h1 = -theta * theta * rest * hd;
                    const double bump = theta * theta * rest * rest;
                    for (size_t i = 0; i < n; ++i) {
                        out(next, i) = theta == 1.0 ? yn[i] : y[i] + hy * (yn[i] - y[i]) + h0 * k1[i] + h1 * k7[i] + bump * r5[i];
                    }
                    ++next;
                }
                t = t_new;
                y.swap(yn);
                k1.swap(k7);
                const double fac = err == 0 ? 10.0 : 0.9 * std::pow(err, -0.2);
                h = std::min(hmax, hs * std::min(rejected ? 1.0 : 10.0, std::max(0.2, fac)));
                rejected = false;
            } else {
                h = hs * std::max(0.2, 0.9 * std::pow(err, -0.2));
                rejected = true;
            }
        }
        return out;
    }
}
