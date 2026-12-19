//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Cost of math's dense linear algebra (linalg.h) and of its statistics,
// optimization and integration (special.h, distributions.h, hypothesis.h,
// optimize.h, integrate.h), against Go's gonum (benchmarks/go/linalg, the
// same cases under the same names) and numpy/scipy (linalg_python.py).
//   linalg <case> [n] [m]
//
// Matrices of standard normal values from a fixed seed; n × n unless m
// is given (m × n):
//   gemm   C = A B
//   gemmtall  C = A B, A m × n, B n × 8
//   gemv   y = A x
//   dot    x · y of n values
//   lu     the LU factorization and one solve
//   chol   Cholesky of A Aᵀ + n I and one solve
//   inv    the inverse (LU)
//   qr     the Householder QR, m × n
//   lstsq  least_squares of m × n
//   svd    the thin SVD with U and V, m × n
//   eigh   eigen_symmetric with the vectors
//   eig    eigen with the vectors
// Special functions and distributions (n ignored; per call):
//   nquant  normal().quantile(p), p over (0, 1)
//   gammap  gamma_p(a, x) over a grid
//   betainc beta_inc(a, b, x) over a grid
//   tcdf    student_t(5).cdf(x)
//   binom   binomial(n, 0.5).cdf(k), k over the middle ±3 sd (n default 1e9)
// Tests, solvers, integrals (per call):
//   ttest   t_test of n values against 0
//   lbfgs   lbfgs on the extended Rosenbrock function of n variables
//   nm      nelder_mead on Rosenbrock of 2 variables
//   lm      levenberg_marquardt of a e^(-bx) + c to 40 points (Jacobian given)
//   brent   find_root of cos(x) - x on [0, 1]
//   minimize  minimize of x² - sin 5x on [0, 1]
//   quad    integrate exp(-x²) over [-3, 3] (Gauss–Kronrod)
//   ode     solve_ode of the Arenstorf orbit over one period
// Each case is repeated, doubling the count, until a run takes half a
// second; prints nanoseconds per operation and the peak resident memory.
#include <sgcl/core.h>
#include <sgcl/math/math.h>
#include <benchmarks/common.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>

#if !defined(_WIN32)
#include <sys/resource.h>
#endif

using namespace sgcl;

namespace {
    math::matrix random_matrix(size_t r, size_t c, uint64_t seed) {
        std::mt19937_64 g(seed);
        std::normal_distribution<double> d;
        math::matrix m(r, c);
        for (size_t i = 0; i < r; ++i) {
            for (size_t j = 0; j < c; ++j) {
                m(i, j) = d(g);
            }
        }
        return m;
    }

    vector<double> random_vector(size_t n, uint64_t seed) {
        std::mt19937_64 g(seed);
        std::normal_distribution<double> d;
        vector<double> v(n);
        for (auto& x : v) {
            x = d(g);
        }
        return v;
    }

    volatile double sink;

    // BENCH_ONCE set: one call only, after a full collection, and the
    // growth of the peak resident memory it caused (the call's own memory,
    // apart from the garbage a loop of calls leaves to the collector)
    bool once = std::getenv("BENCH_ONCE") != nullptr;
    double once_mb = 0;

    double peak_mb();

    template<class F>
    double measure(F&& f) {
        long count = 1;
        if (once) {
            // the workers of the scheduler started first (a product split
            // over them): their stacks are not the call's memory
            sink = (random_matrix(200, 200, 9) * random_matrix(200, 200, 10))(0, 0);
            collector::force_collect(true);
            const double before = peak_mb();
            auto t0 = bench::Clock::now();
            f(1);
            const double s = bench::seconds_since(t0);
            once_mb = peak_mb() - before;
            return s * 1e9;
        }
        f(1);   // warm: first-use costs out (RULES pitfall 21)
        for (;;) {
            auto t0 = bench::Clock::now();
            f(count);
            double s = bench::seconds_since(t0);
            if (s > 0.5 || count > (1L << 40)) {
                return s * 1e9 / double(count);
            }
            count *= 2;
        }
    }

}

namespace {
    double peak_mb() {
#if defined(_WIN32)
        return 0;
#else
        struct rusage u {};
        getrusage(RUSAGE_SELF, &u);
#if defined(__APPLE__)
        return double(u.ru_maxrss) / (1024.0 * 1024.0);
#else
        return double(u.ru_maxrss) / 1024.0;
#endif
#endif
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: bench_linalg <case> [n] [m]\n"
                             "  gemm gemv dot lu chol inv qr lstsq svd eigh eig\n"
                             "  nquant gammap betainc tcdf ttest lbfgs nm brent quad ode\n");
        return 1;
    }
    const char* op = argv[1];
    const size_t n = argc > 2 ? size_t(std::atol(argv[2])) : 100;
    const size_t m = argc > 3 ? size_t(std::atol(argv[3])) : n;
    auto is = [&](const char* name) { return !std::strcmp(op, name); };
    double ns = -1;
    if (is("gemm")) {
        auto a = random_matrix(n, n, 1), b = random_matrix(n, n, 2);
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = (a * b)(0, 0);
            }
        });
    } else if (is("gemmtall")) {
        // A of m × n times B of n × 8 (the split product over many row blocks)
        auto a = random_matrix(m, n, 1), b = random_matrix(n, 8, 2);
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = (a * b)(0, 0);
            }
        });
    } else if (is("gemv")) {
        auto a = random_matrix(n, n, 1);
        auto x = random_vector(n, 2);
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = (a * x)[0];
            }
        });
    } else if (is("dot")) {
        auto x = random_vector(n, 1), y = random_vector(n, 2);
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = math::dot(x, y);
            }
        });
    } else if (is("lu")) {
        auto a = random_matrix(n, n, 1);
        auto b = random_vector(n, 2);
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = math::lu(a).solve(b).value()[0];
            }
        });
    } else if (is("chol")) {
        auto g = random_matrix(n, n, 1);
        math::matrix a = g * g.transposed();
        for (size_t i = 0; i < n; ++i) {
            a(i, i) += double(n);
        }
        auto b = random_vector(n, 2);
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = math::cholesky(a).solve(b).value()[0];
            }
        });
    } else if (is("inv")) {
        auto a = random_matrix(n, n, 1);
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = math::inverse(a).value()(0, 0);
            }
        });
    } else if (is("qr")) {
        auto a = random_matrix(m, n, 1);
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = double(math::qr(a).rank());
            }
        });
    } else if (is("lstsq")) {
        auto a = random_matrix(m, n, 1);
        auto b = random_vector(m, 2);
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = math::least_squares(a, b).value()[0];
            }
        });
    } else if (is("svd")) {
        auto a = random_matrix(m, n, 1);
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = math::svd(a).singular_values()[0];
            }
        });
    } else if (is("eigh")) {
        auto g = random_matrix(n, n, 1);
        math::matrix a = g + g.transposed();
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = math::eigen_symmetric(a).values()[0];
            }
        });
    } else if (is("eig")) {
        auto a = random_matrix(n, n, 1);
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = math::eigen(a).values()[0].real();
            }
        });
    }
    if (is("nquant")) {
        math::normal d;
        ns = measure([&](long c) {
            double p = 0;
            for (long i = 0; i < c; ++i) {
                p += 0.6180339887498949;
                if (p >= 1) {
                    p -= 1;
                }
                sink = d.quantile(p * 0.999998 + 1e-6);
            }
        });
    } else if (is("gammap")) {
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                const double a = 0.5 + double(i % 64) * 1.7, x = 0.25 + double(i % 37) * 2.3;
                sink = math::gamma_p(a, x);
            }
        });
    } else if (is("betainc")) {
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                const double a = 0.5 + double(i % 31) * 1.3, b = 0.7 + double(i % 17) * 2.1, x = (double(i % 97) + 0.5) / 97;
                sink = math::beta_inc(a, b, x);
            }
        });
    } else if (is("binom")) {
        const uint64_t trials = argc > 2 ? uint64_t(std::atof(argv[2])) : 1000000000ull;
        math::binomial d(trials, 0.5);
        const double sd = std::sqrt(double(trials) * 0.25);
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = d.cdf(uint64_t(double(trials) * 0.5 + sd * (double(i % 61) * 0.1 - 3.0)));
            }
        });
    } else if (is("lm")) {
        std::vector<double> xs(40), ys(40);
        for (size_t i = 0; i < 40; ++i) {
            xs[i] = double(i) * 0.25;
            ys[i] = 2.5 * std::exp(-1.3 * xs[i]) + 0.5 + 0.01 * std::sin(double(i) * 7.0);
        }
        auto res = [&](span<const double> p, span<double> r) {
            for (size_t i = 0; i < 40; ++i) {
                r[i] = p[0] * std::exp(-p[1] * xs[i]) + p[2] - ys[i];
            }
        };
        auto jac = [&](span<const double> p, const mdslice<double, 2>& j) {
            for (size_t i = 0; i < 40; ++i) {
                const double e = std::exp(-p[1] * xs[i]);
                j(i, 0) = e;
                j(i, 1) = -p[0] * xs[i] * e;
                j(i, 2) = 1;
            }
        };
        const vector<double> p0{1, 1, 0};
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = math::levenberg_marquardt(res, 40, p0, {}, jac).value().x[1];
            }
        });
    } else if (is("tcdf")) {
        math::student_t d(5);
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = d.cdf(-6 + double(i % 1201) * 0.01);
            }
        });
    } else if (is("ttest")) {
        auto x = random_vector(n, 1);
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = math::t_test(x).p_value;
            }
        });
    } else if (is("lbfgs") || is("nm")) {
        const size_t vars = is("nm") ? 2 : n;
        auto f = [](span<const double> x) {
            double v = 0;
            for (size_t i = 0; i + 1 < x.size(); i += 2) {
                const double a = 10 * (x[i + 1] - x[i] * x[i]), b = 1 - x[i];
                v += a * a + b * b;
            }
            return v;
        };
        auto g = [](span<const double> x, span<double> gr) {
            for (size_t i = 0; i + 1 < x.size(); i += 2) {
                const double a = 10 * (x[i + 1] - x[i] * x[i]), b = 1 - x[i];
                gr[i] = -40 * x[i] * a - 2 * b;
                gr[i + 1] = 20 * a;
            }
        };
        vector<double> x0(vars);
        for (size_t i = 0; i < vars; ++i) {
            x0[i] = i % 2 ? 1.0 : -1.2;
        }
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = is("nm") ? math::nelder_mead(f, x0).value().value : math::lbfgs(f, g, x0).value().value;
            }
        });
    } else if (is("minimize")) {
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = math::minimize([](double x) { return x * x - std::sin(5 * x); }, 0, 1).value().x;
            }
        });
    } else if (is("brent")) {
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = math::find_root([](double x) { return std::cos(x) - x; }, 0, 1).value();
            }
        });
    } else if (is("quad")) {
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = math::integrate([](double x) { return std::exp(-x * x); }, -3, 3).value().value;
            }
        });
    } else if (is("ode")) {
        const double mu = 0.012277471, mup = 1 - mu;
        auto f = [&](double, span<const double> y, span<double> dy) {
            const double d1 = std::pow((y[0] + mu) * (y[0] + mu) + y[1] * y[1], 1.5);
            const double d2 = std::pow((y[0] - mup) * (y[0] - mup) + y[1] * y[1], 1.5);
            dy[0] = y[2];
            dy[1] = y[3];
            dy[2] = y[0] + 2 * y[3] - mup * (y[0] + mu) / d1 - mu * (y[0] - mup) / d2;
            dy[3] = y[1] - 2 * y[2] - mup * y[1] / d1 - mu * y[1] / d2;
        };
        vector<double> y0{0.994, 0, 0, -2.00158510637908252240537862224};
        vector<double> t{0, 17.0652165601579625588917206249};
        ns = measure([&](long c) {
            for (long i = 0; i < c; ++i) {
                sink = math::solve_ode(f, y0, t, {.rel_tolerance = 1e-9, .abs_tolerance = 1e-9}).value()(1, 0);
            }
        });
    }
    if (ns < 0) {
        std::fprintf(stderr, "bench_linalg: unknown case %s\n", op);
        return 1;
    }
    if (once) {
        std::printf("sgcl op=%s n=%zu m=%zu once ns=%.1f call_peak_mb=%.2f\n", op, n, m, ns, once_mb);
    } else {
        std::printf("sgcl op=%s n=%zu m=%zu ns/op=%.1f peak_mb=%.1f\n", op, n, m, ns, peak_mb());
    }
    return 0;
}
