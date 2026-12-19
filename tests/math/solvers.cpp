//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Roots, minima, least squares (optimize.h), integrals and ODEs
// (integrate.h). Expected values: roots and minima from mpmath
// (stats_vectors.h), the minima of the Moré–Garbow–Hillstrom test
// functions as published (Rosenbrock (1, 1), Powell's singular function 0,
// Wood (1, 1, 1, 1), the helical valley (1, 0, 0), Beale (3, ½)), scipy's
// least_squares on the same data, integrals of closed forms, the Arenstorf
// orbit's period and starting point (Hairer, Nørsett and Wanner, Solving
// ODEs I, II.0: the orbit closes after T = 17.0652165601579625588917206249),
// Van der Pol by scipy's DOP853 at 1e-13. Then the boundaries of each
// function and the bounds of the work: iterations, evaluations, intervals,
// steps.
#include <tests/types.h>
#include <sgcl/math/math.h>
#include <tests/math/stats_vectors.h>
#include <tests/math/nist_vectors.h>
#include <tests/common/memory_meter.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace {
    using namespace stats_vectors;
    constexpr double eps = std::numeric_limits<double>::epsilon();

    span<const double> s(const std::vector<double>& v) {
        return span<const double>(v.data(), v.size());
    }

    // Rosenbrock's function of n variables (the extended form: pairs)
    double rosenbrock(span<const double> x) {
        double f = 0;
        for (size_t i = 0; i + 1 < x.size(); i += 2) {
            const double a = 10 * (x[i + 1] - x[i] * x[i]), b = 1 - x[i];
            f += a * a + b * b;
        }
        return f;
    }

    void rosenbrock_gradient(span<const double> x, span<double> g) {
        for (size_t i = 0; i + 1 < x.size(); i += 2) {
            const double a = 10 * (x[i + 1] - x[i] * x[i]), b = 1 - x[i];
            g[i] = -40 * x[i] * a - 2 * b;
            g[i + 1] = 20 * a;
        }
    }
}

TEST(OptimizeRoots, FindRootAndNewton) {
    auto r = math::find_root([](double x) { return std::cos(x) - x; }, 0, 1);
    ASSERT_TRUE(r.has_value());
    EXPECT_NEAR(r.value(), dottie, 2e-12);
    auto w = math::find_root([](double x) { return x * x * x - 2 * x - 5; }, 2, 3, {.tolerance = 0});
    EXPECT_NEAR(w.value(), wallis, 4 * eps * wallis);   // tolerance 0: to the last bits
    auto n = math::newton([](double x) { return std::exp(x) - 3 * x; }, [](double x) { return std::exp(x) - 3; }, 0.0);
    ASSERT_TRUE(n.has_value());
    EXPECT_NEAR(n.value(), exp3x, 1e-12);
    // Newton from a start where the plain iteration cycles (x³ - 2x + 2 from 0: 0 → 1 → 0 …):
    // a bracket found first keeps it from cycling forever, else the bound of iterations ends it
    auto cyc = math::newton([](double x) { return x * x * x - 2 * x + 2; }, [](double x) { return 3 * x * x - 2; }, 0.0, {.max_iterations = 50});
    EXPECT_FALSE(cyc.has_value());
    // the same with a bracket in reach converges inside it
    auto br = math::newton([](double x) { return std::atan(x); }, [](double x) { return 1 / (1 + x * x); }, 1.5);
    ASSERT_TRUE(br.has_value());
    EXPECT_NEAR(br.value(), 0.0, 1e-12);
}

TEST(OptimizeRoots, Boundaries) {
    EXPECT_FALSE(math::find_root([](double x) { return x * x + 1; }, -1, 1).has_value());   // no sign change
    EXPECT_EQ(math::find_root([](double x) { return x; }, 0, 1).value(), 0.0);              // a root at an end
    EXPECT_EQ(math::find_root([](double x) { return x - 1; }, 0, 1).value(), 1.0);
    EXPECT_FALSE(math::find_root([](double) { return std::nan(""); }, 0, 1).has_value());
    EXPECT_FALSE(math::find_root([](double x) { return x < 0.5 ? -1.0 : std::nan(""); }, 0, 1).has_value());
    // a zero-width bracket: an end that is a root, or no sign change
    EXPECT_EQ(math::find_root([](double x) { return x - 2; }, 2, 2).value(), 2.0);
    EXPECT_FALSE(math::find_root([](double x) { return x - 3; }, 2, 2).has_value());
    // the bound of iterations
    EXPECT_FALSE(math::find_root([](double x) { return std::exp(x) - 2; }, 0, 1, {.tolerance = 0, .max_iterations = 2}).has_value());
    EXPECT_FALSE(math::newton([](double) { return 1.0; }, [](double) { return 0.0; }, 0.0).has_value());   // zero derivative
    EXPECT_FALSE(math::newton([](double x) { return x; }, [](double) { return std::nan(""); }, 1.0).has_value());
    EXPECT_EQ(math::newton([](double x) { return x; }, [](double) { return 1.0; }, 0.0).value(), 0.0);
    // the callable's exception goes through
    EXPECT_THROW(math::find_root([](double) -> double { throw std::runtime_error("x"); }, 0, 1), std::runtime_error);
}

TEST(OptimizeMinimize, OneVariable) {
    auto m = math::minimize([](double x) { return x * x - std::sin(5 * x); }, 0, 1);
    ASSERT_TRUE(m.has_value());
    // the minimum's position to √ε (the function is flat there), its value to ε
    EXPECT_NEAR(m.value().x, min_x, 1e-7);
    EXPECT_NEAR(m.value().value, min_value, 1e-14);
    EXPECT_GT(m.value().iterations, 0u);
    auto rev = math::minimize([](double x) { return (x - 2) * (x - 2); }, 5, 0);   // the bounds in either order
    EXPECT_NEAR(rev.value().x, 2.0, 1e-7);
    // a monotone function: the minimum at the end
    auto edge = math::minimize([](double x) { return x; }, 0, 1);
    EXPECT_NEAR(edge.value().x, 0.0, 1e-7);
    EXPECT_FALSE(math::minimize([](double) { return std::nan(""); }, 0, 1).has_value());
    EXPECT_FALSE(math::minimize([](double x) { return x * x; }, std::nan(""), 1).has_value());
    EXPECT_FALSE(math::minimize([](double x) { return std::cos(x); }, 0, 6, {.max_iterations = 3}).has_value());
}

TEST(OptimizeRoots, TestSetAccuracyAndCalls) {
    // Fourteen brackets: smooth, steep, flat, multiple roots, a jump, a wide
    // bracket. The root (mpmath at 40 digits, or exact) lies within the
    // stopping width tolerance + 2ε|x| of the result; the calls of f are
    // compared with scipy.optimize.brentq's on the same brackets (xtol
    // 1e-12): 405 in all, and at most 4 more on any one (FIX 3: the
    // rewritten method takes 350; tanh50 +1, atan1e6 +3, tiny +1)
    struct Case {
        const char* name;
        double (*f)(double);
        double a, b, root;
        int scipy_calls;
    };
    const Case cases[] = {
        {"cos-x", [](double x) { return std::cos(x) - x; }, 0, 1, 0.73908513321516064166, 8},
        {"wallis", [](double x) { return x * x * x - 2 * x - 5; }, 2, 3, 2.0945514815423265915, 8},
        {"exp-2", [](double x) { return std::exp(x) - 2; }, 0, 1, 0.69314718055994530942, 8},
        {"cube", [](double x) { return x * x * x; }, -1, 2, 0.0, 126},
        {"fifth", [](double x) { return std::pow(x - 1, 5); }, 0, 3, 1.0, 106},
        {"tanh50", [](double x) { return std::tanh(50 * (x - 0.3)); }, 0, 1, 0.3, 12},
        {"inv-5", [](double x) { return 1 / x - 5; }, 0.1, 1, 0.2, 11},
        {"log", [](double x) { return std::log(x); }, 0.5, 5, 1.0, 10},
        {"x20", [](double x) { return std::pow(x, 20) - 1; }, 0, 1.5, 1.0, 15},
        {"atan1e6", [](double x) { return std::atan(1e6 * (x - 0.4)); }, 0, 1, 0.4, 25},
        {"lambert", [](double x) { return std::exp(-x) - x; }, 0, 1, 0.567143290409783873, 7},
        {"tiny", [](double x) { return std::sin(x) - 1e-9; }, -1, 1, 1.0000000000000000624e-9, 5},
        {"step", [](double x) { return x < 0.3 ? -1.0 : 1.0; }, 0, 1, 0.3, 42},
        {"far", [](double x) { return x * x * x - 1e6; }, 0, 1e4, 100.0, 22},
    };
    int ours = 0, theirs = 0;
    for (const auto& c : cases) {
        int calls = 0;
        auto r = math::find_root([&](double x) { ++calls; return c.f(x); }, c.a, c.b);
        ASSERT_TRUE(r.has_value()) << c.name;
        EXPECT_LE(std::fabs(*r - c.root), 1e-12 + 2 * eps * std::fabs(c.root) + 1e-15) << c.name;
        EXPECT_LE(calls, c.scipy_calls + 4) << c.name;
        ours += calls;
        theirs += c.scipy_calls;
    }
    EXPECT_LE(ours, theirs);
}

TEST(OptimizeMinimize, TestSetAccuracyAndCalls) {
    // Ten intervals (smooth, flat, kinked, monotone): the minimizer (exact
    // or mpmath) within the stopping distance 2(√ε|x| + tolerance/2) of the
    // result, f within its rounding of the minimum's (and the slope times the
    // distance for the kinked and monotone ones); calls against
    // scipy's minimize_scalar 'bounded' (xatol 1e-12): 166 in all, at most 2
    // more on any one (FIX 3: 166; cos +1)
    struct Case {
        const char* name;
        double (*f)(double);
        double a, b, x;
        int scipy_calls;
    };
    const Case cases[] = {
        {"x2-sin5x", [](double x) { return x * x - std::sin(5 * x); }, 0, 1, min_x, 10},
        {"quad", [](double x) { return (x - 2) * (x - 2); }, 0, 5, 2.0, 6},
        {"mono", [](double x) { return x; }, 0, 1, 0.0, 59},
        {"cos", [](double x) { return std::cos(x); }, 0, 6, 3.14159265358979323846, 9},
        {"quartic", [](double x) { return x * x * x * x - 3 * x * x * x + 2; }, 0, 4, 2.25, 12},
        {"abs", [](double x) { return std::fabs(x - 0.3); }, 0, 1, 0.3, 22},
        {"exp-4x", [](double x) { return std::exp(x) - 4 * x; }, 0, 3, 1.3862943611198906188, 12},
        {"xexp", [](double x) { return -x * std::exp(-x); }, 0, 5, 1.0, 13},
        {"flat4", [](double x) { return std::pow(x - 0.7, 4); }, 0, 1, 0.7, 12},
        {"xlogx", [](double x) { return x * std::log(x); }, 0.01, 1, 0.3678794411714423216, 11},
    };
    int ours = 0, theirs = 0;
    for (const auto& c : cases) {
        int calls = 0;
        auto r = math::minimize([&](double x) { ++calls; return c.f(x); }, c.a, c.b);
        ASSERT_TRUE(r.has_value()) << c.name;
        EXPECT_LE(std::fabs(r->x - c.x), 2 * (std::sqrt(eps) * std::fabs(c.x) + 0.5e-12)) << c.name;
        // the value: its rounding, plus the slope (at most 1 near these minima) times the distance
        EXPECT_LE(r->value - c.f(c.x), 8 * eps * std::max(1.0, std::fabs(c.f(c.x))) + std::fabs(r->x - c.x)) << c.name;
        EXPECT_LE(calls, c.scipy_calls + 2) << c.name;
        ours += calls;
        theirs += c.scipy_calls;
    }
    EXPECT_LE(ours, theirs);
}

TEST(OptimizeMany, NelderMeadAndLbfgsOnTheTestSet) {
    // Rosenbrock from (-1.2, 1): the minimum (1, 1)
    std::vector<double> x0{-1.2, 1};
    auto nm = math::nelder_mead(rosenbrock, s(x0), {.tolerance = 1e-10, .max_iterations = 5000});
    ASSERT_TRUE(nm.has_value());
    EXPECT_TRUE(nm.value().converged);
    EXPECT_NEAR(nm.value().x[0], 1.0, 1e-5);
    EXPECT_NEAR(nm.value().x[1], 1.0, 1e-5);
    auto lb = math::lbfgs(rosenbrock, rosenbrock_gradient, s(x0));
    ASSERT_TRUE(lb.has_value());
    EXPECT_TRUE(lb.value().converged);
    EXPECT_NEAR(lb.value().x[0], 1.0, 1e-7);
    EXPECT_LE(lb.value().value, 1e-14);
    // extended Rosenbrock of 100 variables
    std::vector<double> x100(100);
    for (size_t i = 0; i < 100; ++i) {
        x100[i] = i % 2 ? 1.0 : -1.2;
    }
    auto big = math::lbfgs(rosenbrock, rosenbrock_gradient, s(x100), {.max_iterations = 5000});
    ASSERT_TRUE(big.has_value());
    EXPECT_TRUE(big.value().converged);
    for (double v : big.value().x) {
        EXPECT_NEAR(v, 1.0, 1e-6);
    }
    // Powell's singular function from (3, -1, 0, 1): the minimum 0 at 0 (a singular Hessian: slow, linear convergence)
    auto powell = [](span<const double> x) {
        const double a = x[0] + 10 * x[1], b = x[2] - x[3], c = x[1] - 2 * x[2], d = x[0] - x[3];
        return a * a + 5 * b * b + c * c * c * c + 10 * d * d * d * d;
    };
    auto powell_g = [](span<const double> x, span<double> g) {
        const double a = x[0] + 10 * x[1], b = x[2] - x[3], c = x[1] - 2 * x[2], d = x[0] - x[3];
        g[0] = 2 * a + 40 * d * d * d;
        g[1] = 20 * a + 4 * c * c * c;
        g[2] = 10 * b - 8 * c * c * c;
        g[3] = -10 * b - 40 * d * d * d;
    };
    std::vector<double> p0{3, -1, 0, 1};
    auto pw = math::lbfgs(powell, powell_g, s(p0), {.tolerance = 1e-10, .max_iterations = 2000});
    ASSERT_TRUE(pw.has_value());
    EXPECT_LE(pw.value().value, 1e-10);
    // Wood's function from (-3, -1, -3, -1): the minimum 0 at (1, 1, 1, 1)
    auto wood = [](span<const double> x) {
        const double a = x[1] - x[0] * x[0], b = 1 - x[0], c = x[3] - x[2] * x[2], d = 1 - x[2], e = x[1] + x[3] - 2, f = x[1] - x[3];
        return 100 * a * a + b * b + 90 * c * c + d * d + 10 * e * e + 0.1 * f * f;
    };
    std::vector<double> w0{-3, -1, -3, -1};
    auto wd = math::nelder_mead(wood, s(w0), {.tolerance = 1e-12, .max_iterations = 20000, .max_evaluations = 40000});
    ASSERT_TRUE(wd.has_value());
    for (double v : wd.value().x) {
        EXPECT_NEAR(v, 1.0, 1e-4);
    }
    // Beale from (1, 1): the minimum 0 at (3, ½)
    auto beale = [](span<const double> x) {
        const double a = 1.5 - x[0] * (1 - x[1]), b = 2.25 - x[0] * (1 - x[1] * x[1]), c = 2.625 - x[0] * (1 - x[1] * x[1] * x[1]);
        return a * a + b * b + c * c;
    };
    std::vector<double> b0{1, 1};
    auto be = math::nelder_mead(beale, s(b0), {.tolerance = 1e-12, .max_iterations = 5000});
    EXPECT_NEAR(be.value().x[0], 3.0, 1e-5);
    EXPECT_NEAR(be.value().x[1], 0.5, 1e-5);
}

TEST(OptimizeMany, LevenbergMarquardt) {
    // a e^(-b x) + c against scipy's least_squares on the same 40 points
    const size_t m = decay_x.size();
    auto res = [&](span<const double> p, span<double> r) {
        for (size_t i = 0; i < m; ++i) {
            r[i] = p[0] * std::exp(-p[1] * decay_x[i]) + p[2] - decay_y[i];
        }
    };
    auto jac = [&](span<const double> p, const mdslice<double, 2>& j) {
        for (size_t i = 0; i < m; ++i) {
            const double e = std::exp(-p[1] * decay_x[i]);
            j(i, 0) = e;
            j(i, 1) = -p[0] * decay_x[i] * e;
            j(i, 2) = 1;
        }
    };
    std::vector<double> p0{1, 1, 0};
    for (bool analytic : {true, false}) {
        auto r = analytic ? math::levenberg_marquardt(res, m, s(p0), {}, jac) : math::levenberg_marquardt(res, m, s(p0));
        ASSERT_TRUE(r.has_value());
        EXPECT_TRUE(r.value().converged) << analytic;
        for (size_t i = 0; i < 3; ++i) {
            EXPECT_NEAR(r.value().x[i], decay_fit[i], 1e-7 * std::max(1.0, std::fabs(decay_fit[i]))) << i << " " << analytic;
        }
        EXPECT_NEAR(r.value().value, decay_cost, 1e-10 * decay_cost);
    }
    // the helical valley (Moré, Garbow and Hillstrom, problem 7): the minimum 0 at (1, 0, 0)
    auto helix = [](span<const double> x, span<double> r) {
        const double theta = std::atan2(x[1], x[0]) / (2 * 3.141592653589793);
        r[0] = 10 * (x[2] - 10 * theta);
        r[1] = 10 * (std::sqrt(x[0] * x[0] + x[1] * x[1]) - 1);
        r[2] = x[2];
    };
    std::vector<double> h0{-1, 0, 0};
    auto hv = math::levenberg_marquardt(helix, 3, s(h0), {.max_iterations = 500});
    ASSERT_TRUE(hv.has_value());
    EXPECT_NEAR(hv.value().x[0], 1.0, 1e-6);
    EXPECT_NEAR(hv.value().x[1], 0.0, 1e-6);
    EXPECT_NEAR(hv.value().x[2], 0.0, 1e-6);
}

TEST(OptimizeMany, LevenbergMarquardtIsUnitFree) {
    // the decay fit with every residual (and the Jacobian) times 1e-9 or
    // 1e9: the same x (review M3: the absolute gradient test stopped at the
    // start under 1e-9, as converged)
    const size_t m = decay_x.size();
    for (double unit : {1e-9, 1e9}) {
        auto res = [&](span<const double> p, span<double> r) {
            for (size_t i = 0; i < m; ++i) {
                r[i] = unit * (p[0] * std::exp(-p[1] * decay_x[i]) + p[2] - decay_y[i]);
            }
        };
        auto jac = [&](span<const double> p, const mdslice<double, 2>& j) {
            for (size_t i = 0; i < m; ++i) {
                const double e = std::exp(-p[1] * decay_x[i]);
                j(i, 0) = unit * e;
                j(i, 1) = -unit * p[0] * decay_x[i] * e;
                j(i, 2) = unit;
            }
        };
        std::vector<double> p0{1, 1, 0};
        for (bool analytic : {true, false}) {
            auto r = analytic ? math::levenberg_marquardt(res, m, s(p0), {}, jac) : math::levenberg_marquardt(res, m, s(p0));
            ASSERT_TRUE(r.has_value());
            EXPECT_TRUE(r.value().converged) << unit << " " << analytic;
            EXPECT_GT(r.value().iterations, 1u) << unit << " " << analytic;
            for (size_t i = 0; i < 3; ++i) {
                EXPECT_NEAR(r.value().x[i], decay_fit[i], 1e-7 * std::max(1.0, std::fabs(decay_fit[i]))) << i << " " << unit << " " << analytic;
            }
        }
    }
}

TEST(OptimizeMany, LevenbergMarquardtOnNistProblems) {
    // NIST StRD problems from both certified starts, default options, the
    // Jacobian by differences (tests/math/nist_vectors.h, tools/nist_vectors.py).
    // Review L2: Hahn1 from start 2 was reported converged at a point of 31
    // times the certified residual sum (the step test firing at a λ raised
    // by rejections; differences of an absolute √ε step for parameters of
    // 1e-7), Bennett5 and MGH17 from start 1 ran out of the evaluation cap.
    // A converged run must hold the certified values to 4 digits (log
    // relative error ≥ 4); MGH10 from start 1 (a valley to b1 → 0, which
    // scipy's 'lm' leaves and this one does not) must say it did not converge
    auto model = [](const std::string& name, const double* b, double x) {
        if (name == "Bennett5") {
            return b[0] * std::pow(b[1] + x, -1.0 / b[2]);
        }
        if (name == "Hahn1") {
            return (b[0] + x * (b[1] + x * (b[2] + x * b[3]))) / (1 + x * (b[4] + x * (b[5] + x * b[6])));
        }
        if (name == "MGH10") {
            return b[0] * std::exp(b[1] / (x + b[2]));
        }
        return b[0] + b[1] * std::exp(-x * b[3]) + b[2] * std::exp(-x * b[4]);   // MGH17
    };
    for (const auto& p : nist_vectors::problems) {
        ASSERT_EQ(p.x.size(), p.y.size());
        const std::string name = p.name;
        auto res = [&](span<const double> b, span<double> r) {
            for (size_t i = 0; i < p.x.size(); ++i) {
                r[i] = model(name, b.data(), p.x[i]) - p.y[i];
            }
        };
        for (int start = 1; start <= 2; ++start) {
            const auto out = math::levenberg_marquardt(res, p.x.size(), s(start == 1 ? p.start1 : p.start2));
            ASSERT_TRUE(out.has_value()) << name << " " << start;
            double lre = 99;
            for (size_t i = 0; i < p.certified.size(); ++i) {
                lre = std::min(lre, -std::log10(std::fabs(out->x[i] - p.certified[i]) / std::fabs(p.certified[i])));
            }
            if (name == "MGH10" && start == 1) {
                EXPECT_TRUE(out->converged ? lre >= 4 : true) << "converged at a non-solution, LRE " << lre;
                continue;
            }
            EXPECT_TRUE(out->converged) << name << " " << start << " LRE " << lre << " evaluations " << out->evaluations;
            EXPECT_GE(lre, 4.0) << name << " " << start;
        }
    }
}

TEST(OptimizeMany, LevenbergMarquardtRejectsANaNTrialPoint) {
    // r = √b - 2 from b = 100: the first Gauss–Newton step lands at b = -60,
    // where the residual is NaN; that trial is a rejected step (the region
    // shrinks), not an error (review L2)
    auto res = [](span<const double> b, span<double> r) { r[0] = std::sqrt(b[0]) - 2; };
    const std::vector<double> b0{100};
    for (bool analytic : {true, false}) {
        auto jac = [](span<const double> b, const mdslice<double, 2>& j) { j(0, 0) = 0.5 / std::sqrt(b[0]); };
        const auto out = analytic ? math::levenberg_marquardt(res, 1, s(b0), {}, jac) : math::levenberg_marquardt(res, 1, s(b0));
        ASSERT_TRUE(out.has_value()) << analytic;
        EXPECT_TRUE(out->converged) << analytic;
        EXPECT_NEAR(out->x[0], 4.0, 1e-7) << analytic;
    }
    // NaN at the start is still an error: there is no point to fall back to
    const std::vector<double> bad{-1};
    EXPECT_FALSE(math::levenberg_marquardt(res, 1, s(bad)).has_value());
}

TEST(OptimizeMany, Boundaries) {
    std::vector<double> none, one{0.5};
    auto e = math::nelder_mead([](span<const double>) { return 7.0; }, s(none));
    EXPECT_TRUE(e.value().converged);
    EXPECT_EQ(e.value().value, 7.0);
    EXPECT_FALSE(math::nelder_mead([](span<const double>) { return std::nan(""); }, s(one)).has_value());
    EXPECT_FALSE(math::lbfgs([](span<const double> x) { return x[0]; }, [](span<const double>, span<double> g) { g[0] = std::nan(""); },
                             s(one))
                     .has_value());
    // the bound of evaluations ends the run, unconverged
    std::vector<double> x0{-1.2, 1};
    auto cut = math::nelder_mead(rosenbrock, s(x0), {.tolerance = 1e-12, .max_evaluations = 30});
    ASSERT_TRUE(cut.has_value());
    EXPECT_FALSE(cut.value().converged);
    EXPECT_LE(cut.value().evaluations, 30u + 3u);   // a step's last evaluations
    auto cut2 = math::lbfgs(rosenbrock, rosenbrock_gradient, s(x0), {.max_iterations = 3});
    EXPECT_FALSE(cut2.value().converged);
    EXPECT_EQ(cut2.value().iterations, 3u);
    EXPECT_THROW(math::levenberg_marquardt([](span<const double>, span<double>) {}, 0, s(one)), std::invalid_argument);
    EXPECT_FALSE(math::levenberg_marquardt([](span<const double>, span<double> r) { r[0] = std::nan(""); }, 1, s(one)).has_value());
    // an unbounded objective: L-BFGS stops at the iteration bound (or on no progress), never loops
    auto down = math::lbfgs([](span<const double> x) { return -x[0]; }, [](span<const double>, span<double> g) { g[0] = -1; }, s(one),
                            {.max_iterations = 20});
    ASSERT_TRUE(down.has_value());
    EXPECT_FALSE(down.value().converged);
}

TEST(Integrate, ClosedForms) {
    struct Case {
        const char* name;
        double (*f)(double);
        double a, b, want;
    };
    const Case cases[] = {
        {"sin", [](double x) { return std::sin(x); }, 0, 3.141592653589793, 2.0},
        {"1/(1+x²)", [](double x) { return 1 / (1 + x * x); }, 0, 1, 0.7853981633974483},
        {"e^-x²", [](double x) { return std::exp(-x * x); }, -HUGE_VAL, HUGE_VAL, sqrt_pi},
        {"e^-x", [](double x) { return std::exp(-x); }, 0, HUGE_VAL, 1.0},
        {"e^x left", [](double x) { return std::exp(x); }, -HUGE_VAL, 0, 1.0},
        {"1/√x", [](double x) { return 1 / std::sqrt(x); }, 0, 1, 2.0},
        {"ln x", [](double x) { return std::log(x); }, 0, 1, -1.0},
        {"ln x ln(1-x)", [](double x) { return std::log(x) * std::log1p(-x); }, 0, 1, log_log},
        {"cos(10 sin t)", [](double t) { return std::cos(10 * std::sin(t)); }, 0, 3.141592653589793, bessel_like},
        {"x^-0.9", [](double x) { return std::pow(x, -0.9); }, 0, 1, 10.0},
    };
    for (const auto& c : cases) {
        auto r = math::integrate(c.f, c.a, c.b, {.abs_tolerance = 1e-12, .rel_tolerance = 1e-12, .max_intervals = 2000});
        ASSERT_TRUE(r.has_value()) << c.name << ": " << r.error().message().as_string_view();
        EXPECT_NEAR(r.value().value, c.want, 1e-10 * std::max(1.0, std::fabs(c.want))) << c.name;
        EXPECT_GT(r.value().evaluations, 0u);
        // reversed bounds: the negative
        if (std::isfinite(c.a) && std::isfinite(c.b)) {
            auto rr = math::integrate(c.f, c.b, c.a, {.abs_tolerance = 1e-12, .rel_tolerance = 1e-12, .max_intervals = 2000});
            EXPECT_NEAR(rr.value().value, -c.want, 1e-10 * std::max(1.0, std::fabs(c.want))) << c.name;
            auto ts = math::integrate_singular(c.f, c.a, c.b, {.abs_tolerance = 1e-12, .rel_tolerance = 1e-12});
            if (std::string(c.name) != "x^-0.9") {   // tanh-sinh needs more than double nodes near x^-0.9's end
                ASSERT_TRUE(ts.has_value()) << c.name << ": " << ts.error().message().as_string_view();
                EXPECT_NEAR(ts.value().value, c.want, 1e-10 * std::max(1.0, std::fabs(c.want))) << c.name;
            }
        }
    }
}

TEST(Integrate, Boundaries) {
    EXPECT_EQ(math::integrate([](double) { return 1.0; }, 2, 2).value().value, 0.0);
    EXPECT_EQ(math::integrate_singular([](double) { return 1.0; }, 2, 2).value().value, 0.0);
    EXPECT_FALSE(math::integrate([](double) { return std::nan(""); }, 0, 1).has_value());
    EXPECT_FALSE(math::integrate([](double x) { return 1 / x; }, -1, 1).has_value());   // not integrable: no tolerance, a bound or ∞
    EXPECT_FALSE(math::integrate([](double x) { return x; }, std::nan(""), 1).has_value());
    EXPECT_FALSE(math::integrate_singular([](double x) { return x; }, 0, HUGE_VAL).has_value());
    // the bound of intervals: an oscillation it cannot resolve in 10 intervals
    auto osc = math::integrate([](double x) { return std::sin(1000 * x); }, 0, 10, {.max_intervals = 10});
    EXPECT_FALSE(osc.has_value());
    // a polynomial the 10-point Gauss rule integrates exactly (degree ≤ 19): the estimate agrees, one step
    auto poly = math::integrate([](double x) { return std::pow(x, 18); }, -1, 1);
    EXPECT_NEAR(poly.value().value, 2.0 / 19, 4 * eps);
    EXPECT_EQ(poly.value().evaluations, 21u);
    EXPECT_THROW(math::integrate([](double) -> double { throw std::runtime_error("x"); }, 0, 1), std::runtime_error);
}

TEST(SolveOde, KnownSolutions) {
    // y' = -y: e^-t
    std::vector<double> times{0, 0.5, 1, 2, 5};
    std::vector<double> y0{1};
    auto r = math::solve_ode([](double, span<const double> y, span<double> dy) { dy[0] = -y[0]; }, s(y0), s(times),
                             {.rel_tolerance = 1e-10, .abs_tolerance = 1e-12});
    ASSERT_TRUE(r.has_value());
    for (size_t i = 0; i < times.size(); ++i) {
        EXPECT_NEAR(r.value()(i, 0), std::exp(-times[i]), 1e-9) << times[i];
    }
    // the Arenstorf orbit: back at its start after one period
    const double mu = 0.012277471, mup = 1 - mu;
    auto arenstorf = [&](double, span<const double> y, span<double> dy) {
        const double d1 = std::pow((y[0] + mu) * (y[0] + mu) + y[1] * y[1], 1.5);
        const double d2 = std::pow((y[0] - mup) * (y[0] - mup) + y[1] * y[1], 1.5);
        dy[0] = y[2];
        dy[1] = y[3];
        dy[2] = y[0] + 2 * y[3] - mup * (y[0] + mu) / d1 - mu * (y[0] - mup) / d2;
        dy[3] = y[1] - 2 * y[2] - mup * y[1] / d1 - mu * y[1] / d2;
    };
    std::vector<double> a0{0.994, 0, 0, -2.00158510637908252240537862224};
    std::vector<double> at{0, 17.0652165601579625588917206249};
    auto orbit = math::solve_ode(arenstorf, s(a0), s(at), {.rel_tolerance = 1e-12, .abs_tolerance = 1e-12});
    ASSERT_TRUE(orbit.has_value());
    EXPECT_NEAR(orbit.value()(1, 0), 0.994, 1e-6);
    EXPECT_NEAR(orbit.value()(1, 1), 0.0, 1e-6);
    // Van der Pol against scipy's DOP853 at 1e-13
    auto vdp = math::solve_ode([](double, span<const double> y, span<double> dy) {
        dy[0] = y[1];
        dy[1] = (1 - y[0] * y[0]) * y[1] - y[0];
    }, s(std::vector<double>{2, 0}), s(vdp_times), {.rel_tolerance = 1e-11, .abs_tolerance = 1e-12});
    ASSERT_TRUE(vdp.has_value());
    for (size_t i = 0; i < vdp_times.size(); ++i) {
        EXPECT_NEAR(vdp.value()(i, 0), vdp_y[2 * i], 1e-8) << vdp_times[i];
        EXPECT_NEAR(vdp.value()(i, 1), vdp_y[2 * i + 1], 1e-8) << vdp_times[i];
    }
    // backwards in time: e^t from 0 down to -3
    std::vector<double> back{0, -1, -3};
    auto rb = math::solve_ode([](double, span<const double> y, span<double> dy) { dy[0] = y[0]; }, s(y0), s(back),
                              {.rel_tolerance = 1e-10, .abs_tolerance = 1e-13});
    EXPECT_NEAR(rb.value()(2, 0), std::exp(-3.0), 1e-10);
}

TEST(SolveOde, DenseOutputIsOfOrderFour) {
    // y' = cos t, y = sin t, a fixed step of h (first_step = max_step = h, a loose tolerance so that no step is
    // refused): the error at the middle of the steps falls 2^5 = 32 times when h halves (order 4 of the
    // continuous extension: local error h^5), not 16 (an order-3 interpolant)
    auto mid_error = [](double h) {
        std::vector<double> times;
        for (int i = 0; i < 8; ++i) {
            times.push_back((i + 0.5) * h);
        }
        times.insert(times.begin(), 0.0);
        auto r = math::solve_ode([](double t, span<const double>, span<double> dy) { dy[0] = std::cos(t); },
                                 s(std::vector<double>{0}), s(times), {.rel_tolerance = 1, .abs_tolerance = 1, .first_step = h, .max_step = h});
        double e = 0;
        for (size_t i = 1; i < times.size(); ++i) {
            e = std::max(e, std::fabs(r.value()(i, 0) - std::sin(times[i])));
        }
        return e;
    };
    const double e1 = mid_error(0.2), e2 = mid_error(0.1);
    EXPECT_GT(e1 / e2, 25.0) << e1 << " " << e2;
}

TEST(SolveOde, DenseOutputAgainstScipy) {
    // y'' = -y (y = sin t, y' = cos t) over [0, 10] read at 1001 times,
    // most inside steps: the largest error of the dense output against the
    // exact solution, beside scipy.integrate.solve_ivp's RK45 dense output
    // at the same tolerances (1.274e-6 at rtol 1e-6, atol 1e-9; 1.144e-9 at
    // 1e-9, 1e-12): within 4 times that
    std::vector<double> times(1001);
    for (size_t i = 0; i < times.size(); ++i) {
        times[i] = 0.01 * double(i);
    }
    const struct {
        double rtol, atol, scipy;
    } rows[] = {{1e-6, 1e-9, 1.2739527174288057e-06}, {1e-9, 1e-12, 1.144430772370697e-09}};
    for (const auto& r : rows) {
        auto out = math::solve_ode([](double, span<const double> y, span<double> dy) {
            dy[0] = y[1];
            dy[1] = -y[0];
        }, s(std::vector<double>{0, 1}), s(times), {.rel_tolerance = r.rtol, .abs_tolerance = r.atol});
        ASSERT_TRUE(out.has_value());
        double e = 0;
        for (size_t i = 0; i < times.size(); ++i) {
            e = std::max({e, std::fabs(out.value()(i, 0) - std::sin(times[i])), std::fabs(out.value()(i, 1) - std::cos(times[i]))});
        }
        EXPECT_LE(e, 4 * r.scipy) << r.rtol;
    }
}

TEST(SolveOde, Boundaries) {
    auto f = [](double, span<const double> y, span<double> dy) { dy[0] = -y[0]; };
    std::vector<double> y0{1};
    EXPECT_EQ(math::solve_ode(f, s(y0), s(std::vector<double>{})).value().rows(), 0u);
    auto one = math::solve_ode(f, s(y0), s(std::vector<double>{3}));
    EXPECT_EQ(one.value()(0, 0), 1.0);
    auto same = math::solve_ode(f, s(y0), s(std::vector<double>{1, 1, 1}));
    EXPECT_EQ(same.value()(2, 0), 1.0);
    EXPECT_THROW(math::solve_ode(f, s(y0), s(std::vector<double>{0, 1, 0.5})), std::invalid_argument);
    EXPECT_THROW(math::solve_ode(f, s(y0), s(std::vector<double>{0, std::nan("")})), std::invalid_argument);
    EXPECT_THROW(math::solve_ode(f, s(y0), s(std::vector<double>{0, HUGE_VAL})), std::invalid_argument);
    EXPECT_FALSE(math::solve_ode([](double, span<const double>, span<double> dy) { dy[0] = std::nan(""); }, s(y0),
                                 s(std::vector<double>{0, 1}))
                     .has_value());
    // y' = y², y(0) = 1: y = 1/(1 - t) blows up at 1; the steps shrink until the bound or the precision of t ends it
    EXPECT_FALSE(math::solve_ode([](double, span<const double> y, span<double> dy) { dy[0] = y[0] * y[0]; }, s(y0),
                                 s(std::vector<double>{0, 2}), {.max_steps = 5000})
                     .has_value());
    // the bound of steps
    EXPECT_FALSE(math::solve_ode(f, s(y0), s(std::vector<double>{0, 100}), {.rel_tolerance = 1e-12, .abs_tolerance = 1e-14, .max_steps = 5})
                     .has_value());
    // no components: the rows of nothing
    EXPECT_EQ(math::solve_ode(f, s(std::vector<double>{}), s(std::vector<double>{0, 1})).value().columns(), 0u);
}

TEST(SolveOdeMemory, OutputCostsTimesTimesComponents) {
    // the result's 8 bytes a time a component, the integration's own state O(components)
    auto gen = [](size_t n) {
        std::vector<double> t(n);
        for (size_t i = 0; i < n; ++i) {
            t[i] = double(i) * 0.01;
        }
        return t;
    };
    std::vector<double> y0{1, 0};
    EXPECT_MEMORY_LINEAR(gen, [&](const std::vector<double>& t) {
        return math::solve_ode([](double, span<const double> y, span<double> dy) {
            dy[0] = y[1];
            dy[1] = -y[0];
        }, s(y0), s(t)).value().size();
    }, memory_linearity::Options{.n = 1000, .peak_per_unit = 24, .allocated_per_unit = 24});
}
