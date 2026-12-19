# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The expected values of sgcl/math's special functions and distributions
# (tests/math/special.cpp): mpmath at 50 digits on the doubles the tests
# pass (every input is a double, converted exactly), each result rounded
# once to a double. Inverses are found here by mpmath.findroot on the
# function at 50 digits (scipy's own inverse only as the start). The
# discrete quantiles are the least k whose cdf (mpmath) reaches p. Run as a
# program only; writes tests/math/special_vectors.h:
#
#     ~/Programming/oracles/venv-math/bin/python -I tools/special_oracle.py > tests/math/special_vectors.h
import math
import sys

import mpmath
import numpy as np
import scipy.special as sc

mpmath.mp.dps = 50
mp = mpmath.mpf
rng = np.random.Generator(np.random.PCG64(6271))
out = []


def emit(s=""):
    out.append(s)


def d(x):
    """The double nearest to an mpf (or a float), as C++ text."""
    if isinstance(x, (int,)):
        x = float(x)
    v = float(x)
    if v != v:
        return "NaN"
    if v == math.inf:
        return "Inf"
    if v == -math.inf:
        return "-Inf"
    return repr(v)


def lower_series(A, X):
    """P(a, x) = x^a e^-x / Γ(a+1) Σ_k x^k / ((a+1) ⋯ (a+k)), every term
    positive, at the working precision."""
    t = mp(1)
    s = mp(1)
    k = 0
    eps = mp(10) ** (-mpmath.mp.dps - 5)
    while True:
        k += 1
        t *= X / (A + k)
        s += t
        if t < eps * s:
            break
    return mpmath.exp(A * mpmath.log(X) - X - mpmath.loggamma(A + 1)) * s


def upper_fraction(A, X):
    """Q(a, x) by Legendre's continued fraction of Γ(a, x) (Lentz), for
    x > a, at the working precision."""
    tiny = mp(10) ** (-mpmath.mp.dps * 4)
    eps = mp(10) ** (-mpmath.mp.dps - 5)
    b = X + 1 - A
    c = 1 / tiny
    d = 1 / b
    h = d
    i = 0
    while True:
        i += 1
        an = -i * (i - A)
        b += 2
        d = an * d + b
        if abs(d) < tiny:
            d = tiny
        c = b + an / c
        if abs(c) < tiny:
            c = tiny
        d = 1 / d
        de = d * c
        h *= de
        if abs(de - 1) < eps:
            break
    return mpmath.exp(A * mpmath.log(X) - X - mpmath.loggamma(A)) * h


def upper_q(A, X):
    try:
        return mpmath.gammainc(A, X, mpmath.inf, regularized=True)
    except mpmath.libmp.libhyper.NoConvergence:
        if X > A:
            return upper_fraction(A, X)
        return 1 - lower_series(A, X)


def beta_fraction_mp(A, B, X):
    """I_x(a, b) by the continued fraction (Lentz) at the working precision,
    for x below (a + 1)/(a + b + 2)."""
    tiny = mp(10) ** (-mpmath.mp.dps * 4)
    eps = mp(10) ** (-mpmath.mp.dps - 5)
    qab, qap, qam = A + B, A + 1, A - 1
    c = mp(1)
    d = 1 - qab * X / qap
    d = 1 / (d if abs(d) > tiny else tiny)
    h = d
    m = 0
    while True:
        m += 1
        m2 = 2 * m
        aa = m * (B - m) * X / ((qam + m2) * (A + m2))
        d = 1 + aa * d
        d = 1 / (d if abs(d) > tiny else tiny)
        c = 1 + aa / c
        c = c if abs(c) > tiny else tiny
        h *= d * c
        aa = -(A + m) * (qab + m) * X / ((A + m2) * (qap + m2))
        d = 1 + aa * d
        d = 1 / (d if abs(d) > tiny else tiny)
        c = 1 + aa / c
        c = c if abs(c) > tiny else tiny
        de = d * c
        h *= de
        if abs(de - 1) < eps:
            break
    pre = mpmath.exp(A * mpmath.log(X) + B * mpmath.log1p(-X) - (mpmath.loggamma(A) + mpmath.loggamma(B) - mpmath.loggamma(A + B)))
    return pre * h / A


def betai(A, B, X):
    """I_x(a, b) and 1 - I_x(a, b) at 50 digits: mpmath's betainc, or where it
    gives up or is slow (a parameter of 1000 or more), the continued fraction
    at 120 digits on the converging side."""
    A, B, X = mp(A), mp(B), mp(X)
    try:
        if max(A, B) >= 1000:
            raise ValueError("mpmath's betainc is slow there")
        # both as lower integrals (the complement as the swapped problem's at 1 - x,
        # exact in mpmath): mpmath's upper integral cancels to 0 in the far tail
        return mpmath.betainc(A, B, 0, X, regularized=True), mpmath.betainc(B, A, 0, 1 - X, regularized=True)
    except Exception:
        with mpmath.workdps(120):
            if X * (A + B + 2) <= A + 1:
                i = beta_fraction_mp(A, B, X)
                c = 1 - i
            else:
                c = beta_fraction_mp(B, A, 1 - X)
                i = 1 - c
        return +i, +c


def gpq(A, X):
    """P(a, x) and Q(a, x) at 50 digits: the positive series of P where x is
    below a and P ≤ ½ (at 400 digits for a below 1e-5, whose Q = 1 - P is
    tiny there), mpmath's upper function otherwise, P = 1 - Q while that
    keeps 30 digits, else the series."""
    A, X = mp(A), mp(X)
    if A < mp("1e-5") and X <= 1:
        with mpmath.workdps(400):
            p = lower_series(A, X)
            q = 1 - p
        return +p, +q
    if X < A:
        p = lower_series(A, X)
        if p <= mp("0.5"):
            return p, 1 - p
    q = upper_q(A, X)
    p = 1 - q
    if p >= mp("1e-20"):
        return p, q
    return lower_series(A, X), q


def arr(rows):
    return ",\n".join("        {" + ", ".join(r) + "}" for r in rows)


emit("//------------------------------------------------------------------------------")
emit("// SGCL: a C++20 application platform")
emit("// Copyright (c) 2022-2026 Sebastian Nibisz")
emit("// SPDX-License-Identifier: Apache-2.0")
emit("//------------------------------------------------------------------------------")
emit("// Generated by tools/special_oracle.py from mpmath %s at 50 digits; do not edit." % mpmath.__version__)
emit("#pragma once")
emit("")
emit("#include <cstdint>")
emit("#include <limits>")
emit("")
emit("namespace special_vectors {")
emit("    constexpr double Inf = std::numeric_limits<double>::infinity();")
emit("    constexpr double NaN = std::numeric_limits<double>::quiet_NaN();")
emit("")

# ---- erf_inv
xs = [1e-300, 1e-20, 1e-8, 1e-3, 0.1, 0.3, 0.5, 0.7, 0.84, 0.85, 0.8500000000000001, 0.86, 0.9, 0.99, 0.999999, 1 - 1e-10, 1 - 2.0 ** -52, 1 - 2.0 ** -53]
xs += list(rng.uniform(0, 1, 120))
xs += [1 - 10.0 ** -k for k in range(1, 16)]
rows = []
for x in xs:
    for s in (1, -1):
        v = s * float(x)
        rows.append([d(v), d(mpmath.erfinv(mp(v)))])
emit("    struct Fn1 { double x, y; };")
emit("    inline constexpr Fn1 erf_inv[] = {")
emit(arr(rows))
emit("    };")


def erfc_inv_mp(y):
    y = mp(y)
    if y == 1:
        return mp(0)
    if y < 1:
        if y >= mp("0.5"):
            return mpmath.erfinv(1 - y)
        x = mpmath.sqrt(-mpmath.log(y))
        ly = mpmath.log(y)
        return mpmath.findroot(lambda t: mpmath.log(mpmath.erfc(t)) - ly, x, tol=mp(10) ** -40)
    return -erfc_inv_mp(2 - y)


ys = [5e-324, 1e-320, 2.2250738585072014e-308, 1e-300, 1e-200, 1e-100, 1e-50, 1e-20, 1e-10, 1e-5, 0.01, 0.1, 0.149, 0.15, 0.151, 0.5, 1.0,
      1.5, 1.849, 1.85, 1.851, 1.99, 2 - 1e-10, 2 - 2.0 ** -52]
ys += list(rng.uniform(0, 2, 80))
ys += [10.0 ** -k for k in range(1, 300, 7)]
rows = [[d(y), d(erfc_inv_mp(y))] for y in ys]
emit("    inline constexpr Fn1 erfc_inv[] = {")
emit(arr(rows))
emit("    };")
emit("")

# ---- log1pmx, digamma
xs = [-1 + 2.0 ** -52, -0.999, -0.9, -0.6, -0.57, -0.5, -0.3, -0.1, -1e-3, -1e-8, -1e-20, 1e-300, 1e-20, 1e-8, 1e-3, 0.1, 0.5, 1.0, 1.3, 1.31, 2.0, 10.0,
      1e3, 1e10, 1e300]
xs += list(rng.uniform(-0.99, 3, 60))
rows = [[d(x), d(mpmath.log1p(mp(x)) - mp(x))] for x in xs]
emit("    inline constexpr Fn1 log1pmx[] = {")
emit(arr(rows))
emit("    };")
root = mpmath.findroot(mpmath.digamma, mp("1.46"))
xs = [1e-300, 1e-10, 0.001, 0.1, 0.5, 1.0, 1.25, 1.2616321449683623, 1.4, 1.46, float(root), float(root) + 1e-10, 1.47, 1.66, 1.7, 2.0, 2.5, 3.0, 9.99,
      10.0, 10.5, 100.0, 1e5, 1e10, 1e300, -0.5, -1.5, -0.999, -1e-10, -2.5, -10.25, -100.5, -1e5 - 0.5, -0.5040830082644554]
xs += list(rng.uniform(0.01, 30, 60)) + list(rng.uniform(-30, 0, 30))
rows = []
for x in xs:
    if x <= 0 and x == math.floor(x):
        continue
    rows.append([d(x), d(mpmath.digamma(mp(x)))])
emit("    inline constexpr Fn1 digamma[] = {")
emit(arr(rows))
emit("    };")
emit("")

# ---- gamma P, Q
emit("    struct Fn2 { double a, x, p, q; };")
emit("    inline constexpr Fn2 gamma_pq[] = {")
rows = []
avals = [1e-300, 1e-10, 1e-3, 0.1, 0.5, 1.0, 1.5, 2.5, 5.0, 9.5, 10.0, 19.5, 20.0, 25.0, 50.0, 100.0, 1e3, 1e4, 1e5, 1e6, 1e8, 1e10]
rels = [1e-3, 0.1, 0.3, 0.5, 0.8, 0.9, 0.99, 0.999, 1.0, 1.001, 1.01, 1.1, 1.2, 1.5, 2.0, 2.5, 3.0, 10.0]
for a in avals:
    xs = set([a * r for r in rels] + [1e-300, 1e-10, 0.1, 1.0, 10.0, 100.0, 700.0])
    if a >= 100:
        s = math.sqrt(a)
        xs |= set([a + k * s for k in (-30, -10, -5, -2, -1, -0.5, 0.5, 1, 2, 5, 10, 30)])
    for x in sorted(xs):
        if x <= 0:
            continue
        p, q = gpq(a, x)
        rows.append([d(a), d(x), d(p), d(q)])
for _ in range(150):
    a = float(10 ** rng.uniform(-3, 7))
    x = float(a * 10 ** rng.uniform(-1.5, 1.5))
    p, q = gpq(a, x)
    rows.append([d(a), d(x), d(p), d(q)])
emit(arr(rows))
emit("    };")


def gamma_inv_mp(a, p, upper):
    A = mp(a)
    target = mp(p)
    start = sc.gammainccinv(a, p) if upper else sc.gammaincinv(a, p)
    if not (start > 0) or not math.isfinite(start):
        start = a

    def f(lx):
        x = mpmath.exp(lx)
        p, q = gpq(A, x)
        return mpmath.log(q if upper else p) - mpmath.log(target)

    lx = mpmath.findroot(f, mpmath.log(mp(start)), tol=mp(10) ** -40, maxsteps=200)
    return mpmath.exp(lx)


emit("    // x of P(a, x) = p (upper false) or Q(a, x) = p (upper true)")
emit("    struct Inv2 { double a, p; bool upper; double x; };")
emit("    inline constexpr Inv2 gamma_inv[] = {")
rows = []
for a in [1e-3, 0.1, 0.5, 1.0, 2.5, 10.0, 25.0, 100.0, 1e4, 1e6]:
    for p in [1e-300, 1e-100, 1e-10, 1e-3, 0.1, 0.5, 0.9]:
        for upper in (False, True):
            try:
                x = gamma_inv_mp(a, p, upper)
            except Exception:
                continue
            if not (mp(1e-300) < x < mp(1e300)):
                continue
            rows.append([d(a), d(p), "true" if upper else "false", d(x)])
emit(arr(rows))
emit("    };")
emit("")

# ---- beta
emit("    struct Fn3 { double a, b, x, i, c; };")
emit("    inline constexpr Fn3 beta_inc[] = {")
rows = []
params = [0.001, 0.1, 0.5, 1.0, 2.0, 5.0, 9.5, 10.0, 30.0, 100.0, 1e3, 1e4, 1e5]
for a in params:
    for b in params:
        m = a / (a + b)
        sdv = math.sqrt(a * b / ((a + b) ** 2 * (a + b + 1)))
        xs = set([1e-10, 1e-3, 0.1, 0.3, 0.5, 0.7, 0.9, 0.999])
        for k in (-5, -2, -1, 0, 1, 2, 5):
            v = m + k * sdv
            if 0 < v < 1:
                xs.add(v)
        for x in sorted(xs):
            i, c = betai(a, b, x)
            rows.append([d(a), d(b), d(x), d(i), d(c)])
emit(arr(rows))
emit("    };")
emit("")


def beta_lower_quad(A, B, X):
    """∫_0^X t^(a-1) (1-t)^(b-1) dt / B(a, b) by mpmath.quad at 60 digits,
    X at or below the mean. Past a standard deviation from it, in y = L(X -
    t), L the slope of ln f at X: the integrand e^(ln f(X - y/L) - ln f(X))
    falls like e^-y with a smooth factor (tanh-sinh over the raw tail in t
    stalls at 5 to 10 digits there). Near the mean, in t, broken at
    multiples of the standard deviation."""
    mu = A + B
    m = A / mu
    s = mpmath.sqrt(A * B / (mu * mu * (mu + 1)))
    lb = mpmath.loggamma(A) + mpmath.loggamma(B) - mpmath.loggamma(mu)

    def lf(t):
        return (A - 1) * mpmath.log(t) + (B - 1) * mpmath.log1p(-t) - lb

    L = (A - 1) / X - (B - 1) / (1 - X)
    if L * s >= 1:
        lfx = lf(X)
        top = X * L * (1 - mp(10) ** -40)

        def g(y):
            return mpmath.exp(lf(X - y / L) - lfx)

        pts = [mp(0)] + [mp(v) for v in (1, 4, 16, 64, 256) if v < top] + [top]
        return mpmath.re(mpmath.quad(g, pts)) * mpmath.exp(lfx) / L
    lo = max(mp(0), m - 80 * s)
    pts = [m + k * s for k in (-60, -40, -30, -20, -10, -5, -2, -1)]
    pts = sorted(set([lo] + [t for t in pts if lo < t < X])) + [X]
    return mpmath.quad(lambda t: mpmath.exp(lf(t)), pts)


def beta_quad(A, B, X):
    """I_x(a, b) and 1 - I_x(a, b) for two large shapes at 60 digits: the
    side of x away from the mean by beta_lower_quad (the upper one as the
    lower of (b, a) at 1 - x), the other as 1 minus it; the continued
    fraction would need ~√(ab/(a+b)) terms."""
    with mpmath.workdps(60):
        A, B, X = mp(A), mp(B), mp(X)
        if X <= A / (A + B):
            i = beta_lower_quad(A, B, X)
            c = 1 - i
        else:
            c = beta_lower_quad(B, A, 1 - X)
            i = 1 - c
        return +i, +c


# two large shapes (the uniform expansion's domain, ν = s + s²/l ≥ 1e5),
# x at the mean plus k standard deviations, rounded to doubles
emit("    inline constexpr Fn3 beta_large[] = {")
rows = []
for a, b in [(1e5, 1e5), (2e5, 1e7), (1e6, 1e6 + 1), (3e5, 1e12), (5e8, 5e8 + 1), (1e9, 3e9), (1e14, 3e14), (1e14, 1e14 + 0.5),
             (4.5e15, 4.5e15), (2.0 ** 52, 2.0 ** 52 + 1), (7e15, 2e15), (1e20, 1e30)]:
    mu = a + b
    m = a / mu
    sdv = math.sqrt(a * b / (mu * mu * (mu + 1)))
    xs = set([m, 0.5 if 0 < 0.5 - m < 40 * sdv or 0 < m - 0.5 < 40 * sdv else m])
    for k in (-38, -20, -8, -3, -1, -0.1, 0.1, 1, 3, 8, 20, 38):
        v = m + k * sdv
        if 0 < v < 1:
            xs.add(v)
    if (a, b) == (1e14, 3e14):
        xs.add(0.2500001)   # the review's row (4.6 standard deviations up)
    for x in sorted(xs):
        i, c = beta_quad(a, b, x)
        rows.append([d(a), d(b), d(x), d(i), d(c)])
emit(arr(rows))
emit("    };")


def beta_inv_mp(a, b, p, upper=False):
    """x with I_x(a, b) = p, or with 1 - I_x(a, b) = p (upper: no 1 - p rounded in doubles)."""
    A, B, P = mp(a), mp(b), mp(p)
    start = sc.betainccinv(a, b, p) if upper else sc.betaincinv(a, b, p)
    if not (0 < start < 1):
        start = a / (a + b)
    # in the logit of x, the log of the smaller tail
    lower = (p <= 0.5) != upper

    def f(z):
        x = 1 / (1 + mpmath.exp(-z))
        i, c = betai(A, B, x)
        if upper:
            return mpmath.log(c) - mpmath.log(P) if p <= 0.5 else mpmath.log(i) - mpmath.log(1 - P)
        if lower:
            return mpmath.log(i) - mpmath.log(P)
        return mpmath.log(c) - mpmath.log(1 - P)

    z = mpmath.findroot(f, mpmath.log(mp(start) / (1 - mp(start))), tol=mp(10) ** -40, maxsteps=200)
    return 1 / (1 + mpmath.exp(-z))


emit("    struct Inv3 { double a, b, p, x; };")
emit("    inline constexpr Inv3 beta_inv[] = {")
rows = []
for a in [0.1, 0.5, 1.0, 2.0, 10.0, 100.0, 1e4]:
    for b in [0.1, 0.5, 3.0, 50.0, 1e4]:
        for p in [1e-100, 1e-10, 1e-3, 0.1, 0.5, 0.9, 0.999]:
            try:
                x = beta_inv_mp(a, b, p)
            except Exception:
                continue
            if not (mp(1e-300) < x < 1):
                continue
            rows.append([d(a), d(b), d(p), d(x)])
emit(arr(rows))
emit("    };")
emit("    struct LogBeta { double a, b, v; };")
emit("    inline constexpr LogBeta log_beta[] = {")
rows = []
for a in [1e-300, 1e-10, 1e-3, 0.1, 0.5, 1.0, 1.5, 2.0, 9.9, 10.0, 30.0, 1e3, 1e6, 1e10, 1e15, 1e300]:
    for b in [1e-10, 0.5, 1.0, 3.0, 10.0, 25.5, 1e4, 1e8, 1e15]:
        with mpmath.workdps(700):   # a + b of 1e300 + 3 exactly
            A, B = mp(a), mp(b)
            v = mpmath.loggamma(A) + mpmath.loggamma(B) - mpmath.loggamma(A + B)
        rows.append([d(a), d(b), d(v)])
emit(arr(rows))
emit("    };")
emit("")

# ---- distributions: (kind, p1, p2, x, pdf, cdf, sf)
emit("    enum class Kind { normal, lognormal, uniform, exponential, gamma, beta, chi2, t, f };")
emit("    struct Dist { Kind kind; double p1, p2, x, pdf, cdf, sf; };")
emit("    inline constexpr Dist dists[] = {")
rows = []


def add(kind, p1, p2, x, pdf, cdf, sf):
    rows.append(["Kind::" + kind, d(p1), d(p2), d(x), d(pdf), d(cdf), d(sf)])


for (mu, s) in [(0.0, 1.0), (3.0, 0.5), (-1e3, 1e-3), (0.0, 1e10)]:
    for z in [-38.0, -37.5, -30.0, -20.0, -10.0, -8.0, -5.0, -2.0, -1.0, -0.1, 0.0, 0.3, 1.0, 2.5, 5.0, 9.0, 20.0, 37.5]:
        x = mu + z * s
        X = (mp(x) - mp(mu)) / mp(s)
        pdf = mpmath.npdf(mp(x), mp(mu), mp(s))
        add("normal", mu, s, x, pdf, mpmath.ncdf(mp(x), mp(mu), mp(s)), mpmath.ncdf(-mp(x), -mp(mu), mp(s)))
for (mu, s) in [(0.0, 1.0), (1.0, 0.25)]:
    for x in [1e-10, 0.01, 0.5, 1.0, 2.0, 10.0, 1e5]:
        X = mp(x)
        z = (mpmath.log(X) - mu) / s
        add("lognormal", mu, s, x, mpmath.npdf(z) / (s * X), mpmath.ncdf(z), mpmath.ncdf(-z))
for x in [-1.0, 0.0, 0.25, 0.5, 2.0, 3.0]:
    a, b = 0.0, 2.0
    inside = a <= x <= b
    add("uniform", a, b, x, (1 / mp(b - a)) if inside else 0, min(max((mp(x) - a) / (b - a), 0), 1), min(max((b - mp(x)) / (b - a), 0), 1))
for rate in [1.0, 0.01, 50.0]:
    for x in [0.0, 1e-10, 0.1, 1.0, 10.0, 700.0]:
        X = mp(x)
        add("exponential", rate, 0, x, rate * mpmath.exp(-rate * X), -mpmath.expm1(-rate * X), mpmath.exp(-rate * X))
for (k, th) in [(0.5, 1.0), (1.0, 2.0), (3.5, 0.5), (50.0, 2.0), (1e5, 1e-5)]:
    for r in [1e-3, 0.1, 0.5, 0.9, 1.0, 1.1, 2.0, 5.0, 20.0]:
        x = k * th * r
        K, T, X = mp(k), mp(th), mp(x)
        pdf = X ** (K - 1) * mpmath.exp(-X / T) / (mpmath.gamma(K) * T ** K)
        gp, gq = gpq(K, X / T)
        add("gamma", k, th, x, pdf, gp, gq)
for (a, b) in [(0.5, 0.5), (2.0, 3.0), (1.0, 1.0), (50.0, 0.7), (200.0, 300.0)]:
    for x in [1e-8, 0.01, 0.2, 0.4, 0.5, 0.6, 0.9, 0.99]:
        A, B, X = mp(a), mp(b), mp(x)
        pdf = X ** (A - 1) * (1 - X) ** (B - 1) / mpmath.beta(A, B)
        add("beta", a, b, x, pdf, *betai(A, B, X))
for k in [1.0, 2.0, 3.0, 10.0, 100.0, 1e4]:
    for r in [1e-4, 0.1, 0.5, 1.0, 2.0, 4.0]:
        x = k * r
        K, X = mp(k) / 2, mp(x) / 2
        pdf = mpmath.exp((K - 1) * mpmath.log(X) - X - mpmath.loggamma(K)) / 2
        gp, gq = gpq(K, X)
        add("chi2", k, 0, x, pdf, gp, gq)


def t_cdf(nu, t):
    nu, t = mp(nu), mp(t)
    x = nu / (nu + t * t)
    tail = betai(nu / 2, mp(1) / 2, x)[0] / 2
    return (tail, 1 - tail) if t < 0 else (1 - tail, tail)


for nu in [0.5, 1.0, 2.0, 3.0, 5.0, 30.0, 1e4, 1e10]:
    for t in [-1e10, -1e3, -40.0, -10.0, -3.0, -1.0, -1e-5, 0.0, 0.5, 2.0, 7.0, 100.0]:
        nu_m, t_m = mp(nu), mp(t)
        pdf = mpmath.gamma((nu_m + 1) / 2) / (mpmath.sqrt(nu_m * mpmath.pi) * mpmath.gamma(nu_m / 2)) * (1 + t_m * t_m / nu_m) ** (-(nu_m + 1) / 2)
        c, s = t_cdf(nu, t)
        add("t", nu, 0, t, pdf, c, s)
for (d1, d2) in [(1.0, 1.0), (2.0, 5.0), (5.0, 2.0), (10.0, 30.0), (1e3, 1e3)]:
    for x in [1e-6, 0.1, 0.5, 1.0, 2.0, 5.0, 100.0]:
        D1, D2, X = mp(d1), mp(d2), mp(x)
        u = D1 * X / (D1 * X + D2)
        pdf = mpmath.sqrt((D1 * X) ** D1 * D2 ** D2 / (D1 * X + D2) ** (D1 + D2)) / (X * mpmath.beta(D1 / 2, D2 / 2))
        add("f", d1, d2, x, pdf, *betai(D1 / 2, D2 / 2, u))
emit(arr(rows))
emit("    };")

# quantiles: (kind, p1, p2, p, quantile, isf)
emit("    struct Quant { Kind kind; double p1, p2, p, quantile, isf; };")
emit("    inline constexpr Quant quants[] = {")
rows = []


def qrow(kind, p1, p2, p, qv, iv):
    rows.append(["Kind::" + kind, d(p1), d(p2), d(p), d(qv), d(iv)])


ps = [1e-300, 1e-100, 1e-20, 1e-8, 1e-3, 0.025, 0.1, 0.3, 0.5, 0.7, 0.975, 0.999]
for (mu, s) in [(0.0, 1.0), (3.0, 0.5)]:
    for p in ps:
        z = -mpmath.sqrt(2) * erfc_inv_mp(2 * mp(p)) if p < 1 else mpmath.inf
        qrow("normal", mu, s, p, mu + s * z, mu - s * z)
for (k, th) in [(0.5, 1.0), (3.5, 2.0), (100.0, 1.0)]:
    for p in [1e-100, 1e-8, 1e-3, 0.1, 0.5, 0.9, 0.999]:
        qrow("gamma", k, th, p, th * gamma_inv_mp(k, p, False), th * gamma_inv_mp(k, p, True))
for nu in [1.0, 2.5, 30.0]:
    for p in [1e-50, 1e-8, 1e-3, 0.1, 0.4, 0.5]:
        if p == 0.5:
            qrow("t", nu, 0, p, 0, 0)
            continue
        x = beta_inv_mp(nu / 2, 0.5, 2 * p)
        tq = -mpmath.sqrt(mp(nu) * (1 - x) / x)
        qrow("t", nu, 0, p, tq, -tq)
for (a, b) in [(0.5, 0.5), (2.0, 30.0)]:
    for p in [1e-10, 1e-3, 0.3, 0.5, 0.9]:
        qrow("beta", a, b, p, beta_inv_mp(a, b, p), beta_inv_mp(a, b, p, upper=True))
emit(arr(rows))
emit("    };")

# discrete
emit("    struct Discrete { bool binomial; uint64_t n; double p; uint64_t k; double pmf, cdf, sf; };")
emit("    inline constexpr Discrete discretes[] = {")
rows = []
for (n, p) in [(10, 0.3), (1000, 0.01), (1000, 0.5), (10 ** 6, 1e-3), (10 ** 9, 0.5), (2 ** 53, 1e-12)]:
    N, P = mp(n), mp(p)
    m = n * p
    sd = math.sqrt(n * p * (1 - p))
    ks = set([0, 1, n])
    for z in [-10, -3, -1, 0, 1, 3, 10]:
        k = int(round(m + z * sd))
        if 0 <= k <= n:
            ks.add(k)
    for k in sorted(ks):
        K = mp(k)
        if k == n:
            pmf = P ** N
            cdf = mp(1)
            sf = mp(0)
        else:
            pmf = mpmath.exp(mpmath.loggamma(N + 1) - mpmath.loggamma(K + 1) - mpmath.loggamma(N - K + 1) + K * mpmath.log(P) + (N - K) * mpmath.log1p(-P))
            cdf = betai(N - K, K + 1, 1 - P)[0]
            sf = betai(K + 1, N - K, P)[0]
        rows.append(["true", str(n) + "ull", d(p), str(k) + "ull", d(pmf), d(cdf), d(sf)])
for lam in [0.5, 10.0, 1e3, 1e9]:
    L = mp(lam)
    sd = math.sqrt(lam)
    ks = set([0, 1])
    for z in [-10, -3, -1, 0, 1, 3, 10, 30]:
        k = int(round(lam + z * sd))
        if k >= 0:
            ks.add(k)
    for k in sorted(ks):
        K = mp(k)
        pmf = mpmath.exp(K * mpmath.log(L) - L - mpmath.loggamma(K + 1))
        sf, cdf = gpq(K + 1, L)
        rows.append(["false", "0", d(lam), str(k) + "ull", d(pmf), d(cdf), d(sf)])
emit(arr(rows))
emit("    };")

# discrete quantiles, from mpmath's cdf: the least k with cdf(k) ≥ p, the least with sf(k) ≤ q
emit("    struct DiscreteQuant { bool binomial; uint64_t n; double p; double prob; uint64_t quantile, isf; };")
emit("    inline constexpr DiscreteQuant discrete_quants[] = {")
rows = []


def least(pred, lo, hi):
    while lo < hi:
        mid = (lo + hi) // 2
        if pred(mid):
            hi = mid
        else:
            lo = mid + 1
    return lo


for (n, p) in [(10, 0.3), (1000, 0.5), (10 ** 6, 1e-3)]:
    N, P = mp(n), mp(p)

    def cdfk(k):
        return mp(1) if k >= n else betai(N - k, k + 1, 1 - P)[0]

    def sfk(k):
        return mp(0) if k >= n else betai(k + 1, N - k, P)[0]

    for pr in [1e-10, 1e-3, 0.1, 0.5, 0.9, 0.999]:
        qk = least(lambda k: cdfk(k) >= mp(pr), 0, n)
        ik = least(lambda k: sfk(k) <= mp(pr), 0, n)
        rows.append(["true", str(n) + "ull", d(p), d(pr), str(qk) + "ull", str(ik) + "ull"])
for lam in [0.5, 10.0, 1e3]:
    L = mp(lam)

    def cdfk(k):
        return gpq(k + 1, L)[1]

    def sfk(k):
        return gpq(k + 1, L)[0]

    for pr in [1e-10, 1e-3, 0.1, 0.5, 0.9, 0.999]:
        top = int(lam + 60 * math.sqrt(lam) + 100)
        qk = least(lambda k: cdfk(k) >= mp(pr), 0, top)
        ik = least(lambda k: sfk(k) <= mp(pr), 0, top)
        rows.append(["false", "0", d(lam), d(pr), str(qk) + "ull", str(ik) + "ull"])
emit(arr(rows))
emit("    };")
emit("")

# the binomial's middle for n to 2^53 (I of two large shapes): k at the
# median and a few standard deviations off, by beta_quad
emit("    inline constexpr Discrete binomial_large[] = {")
rows = []
for (n, p) in [(10 ** 9, 0.5), (10 ** 12, 0.3), (10 ** 14, 0.5), (10 ** 15, 0.5), (2 ** 53, 0.5), (2 ** 53, 0.25)]:
    m = n * p
    sd = math.sqrt(n * p * (1 - p))
    for z in [-5, -1, 0, 1, 5]:
        k = int(round(m + z * sd))
        cdf = beta_quad(float(n - k), float(k + 1), 1 - mp(p))[0]   # 1 - p exact, as the library's own y = p
        sf = beta_quad(float(k + 1), float(n - k), p)[0]
        with mpmath.workdps(60):
            N, K, P = mp(n), mp(k), mp(p)
            pmf = mpmath.exp(mpmath.loggamma(N + 1) - mpmath.loggamma(K + 1) - mpmath.loggamma(N - K + 1) + K * mpmath.log(P) + (N - K) * mpmath.log1p(-P))
        rows.append(["true", str(n) + "ull", d(p), str(k) + "ull", d(pmf), d(cdf), d(sf)])
emit(arr(rows))
emit("    };")
emit("}")
sys.stdout.write("\n".join(out) + "\n")
