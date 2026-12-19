# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The cases of bench_linalg (benchmarks/math/linalg.cpp) in numpy and scipy,
# the practical reference (Apple's Accelerate under numpy and scipy's LAPACK;
# scipy's special functions in C). Run with the oracles' environment:
#
#     ~/Programming/oracles/venv-math/bin/python -I benchmarks/math/linalg_python.py <case> [n] [m]
#
# The special functions are timed over arrays of a million arguments (a
# call from Python per value would time the interpreter): ns per value.
# Each case repeats, doubling the count, until a run takes half a second;
# prints ns per operation and the peak resident memory (ru_maxrss).
import resource
import sys
import time

import numpy as np
import scipy.integrate as si
import scipy.linalg as sl
import scipy.optimize as so
import scipy.special as sc
import scipy.stats as st


def measure(f):
    f(1)
    count = 1
    while True:
        t0 = time.perf_counter()
        f(count)
        s = time.perf_counter() - t0
        if s > 0.5:
            return s * 1e9 / count
        count *= 2


def main():
    op = sys.argv[1]
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 100
    m = int(sys.argv[3]) if len(sys.argv) > 3 else n
    rng = np.random.default_rng(1)
    a = rng.standard_normal((m, n))
    per = 1
    if op == "gemm":
        b = rng.standard_normal((n, n))
        f = lambda c: [a @ b for _ in range(c)]
    elif op == "gemv":
        x = rng.standard_normal(n)
        f = lambda c: [a @ x for _ in range(c)]
    elif op == "dot":
        x, y = rng.standard_normal(n), rng.standard_normal(n)
        f = lambda c: [x @ y for _ in range(c)]
    elif op == "lu":
        bv = rng.standard_normal(n)
        f = lambda c: [sl.lu_solve(sl.lu_factor(a), bv) for _ in range(c)]
    elif op == "chol":
        s = a @ a.T + n * np.eye(n)
        bv = rng.standard_normal(n)
        f = lambda c: [sl.cho_solve(sl.cho_factor(s, lower=True), bv) for _ in range(c)]
    elif op == "inv":
        f = lambda c: [np.linalg.inv(a) for _ in range(c)]
    elif op == "qr":
        f = lambda c: [sl.qr(a, mode="r") for _ in range(c)]
    elif op == "lstsq":
        bv = rng.standard_normal(m)
        f = lambda c: [np.linalg.lstsq(a, bv, rcond=None) for _ in range(c)]
    elif op == "svd":
        f = lambda c: [np.linalg.svd(a, full_matrices=False) for _ in range(c)]
    elif op == "eigh":
        s = a + a.T
        f = lambda c: [np.linalg.eigh(s) for _ in range(c)]
    elif op == "eig":
        f = lambda c: [np.linalg.eig(a) for _ in range(c)]
    elif op in ("nquant", "gammap", "betainc", "tcdf"):
        per = 1000000
        i = np.arange(per)
        if op == "nquant":
            p = ((i * 0.6180339887498949) % 1.0) * 0.999998 + 1e-6
            f = lambda c: [sc.ndtri(p) for _ in range(c)]
        elif op == "gammap":
            av, xv = 0.5 + (i % 64) * 1.7, 0.25 + (i % 37) * 2.3
            f = lambda c: [sc.gammainc(av, xv) for _ in range(c)]
        elif op == "betainc":
            av, bv, xv = 0.5 + (i % 31) * 1.3, 0.7 + (i % 17) * 2.1, ((i % 97) + 0.5) / 97
            f = lambda c: [sc.betainc(av, bv, xv) for _ in range(c)]
        else:
            tv = -6 + (i % 1201) * 0.01
            f = lambda c: [st.t.cdf(tv, 5) for _ in range(c)]
    elif op == "ttest":
        x = rng.standard_normal(n)
        f = lambda c: [st.ttest_1samp(x, 0) for _ in range(c)]
    elif op in ("lbfgs", "nm"):
        vars_ = 2 if op == "nm" else n
        x0 = np.array([1.0 if k % 2 else -1.2 for k in range(vars_)])

        def rosen(x):
            a_, b_ = 10 * (x[1::2] - x[::2] ** 2), 1 - x[::2]
            return np.sum(a_ * a_ + b_ * b_)

        def grad(x):
            g = np.empty_like(x)
            a_, b_ = 10 * (x[1::2] - x[::2] ** 2), 1 - x[::2]
            g[::2] = -40 * x[::2] * a_ - 2 * b_
            g[1::2] = 20 * a_
            return g

        if op == "nm":
            f = lambda c: [so.minimize(rosen, x0, method="Nelder-Mead") for _ in range(c)]
        else:
            f = lambda c: [so.minimize(rosen, x0, jac=grad, method="L-BFGS-B") for _ in range(c)]
    elif op == "brent":
        import math
        f = lambda c: [so.brentq(lambda x: math.cos(x) - x, 0, 1) for _ in range(c)]
    elif op == "quad":
        import math
        f = lambda c: [si.quad(lambda x: math.exp(-x * x), -3, 3) for _ in range(c)]
    elif op == "ode":
        import math
        mu, mup = 0.012277471, 1 - 0.012277471

        def rhs(t, y):
            d1 = ((y[0] + mu) ** 2 + y[1] ** 2) ** 1.5
            d2 = ((y[0] - mup) ** 2 + y[1] ** 2) ** 1.5
            return [y[2], y[3], y[0] + 2 * y[3] - mup * (y[0] + mu) / d1 - mu * (y[0] - mup) / d2, y[1] - 2 * y[2] - mup * y[1] / d1 - mu * y[1] / d2]

        y0 = [0.994, 0, 0, -2.00158510637908252240537862224]
        f = lambda c: [si.solve_ivp(rhs, (0, 17.0652165601579625588917206249), y0, rtol=1e-9, atol=1e-9) for _ in range(c)]
    else:
        print("linalg_python: unknown case", op, file=sys.stderr)
        sys.exit(1)
    ns = measure(f) / per
    peak = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / (1024 * 1024)
    print("python op=%s n=%d m=%d ns/op=%.1f peak_mb=%.1f" % (op, n, m, ns, peak))


main()
