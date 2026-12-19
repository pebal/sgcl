# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The constants of the special functions and the quadrature of
# sgcl/math (special.cpp, distributions.cpp, integrate.cpp; DESIGN 627),
# derived here from their definitions with exact rational arithmetic
# (fractions.Fraction) and mpmath at 60 digits (run only, as a calculator).
# Writes src/math/math_tables.h:
#
#     ~/Programming/oracles/venv-math/bin/python -I tools/math_tables.py > src/math/math_tables.h
#
# 1. Temme's uniform expansion of the incomplete gamma ratio (Temme 1979;
#    DiDonato and Morris 1986, section 4), derived from its integral:
#    with u = x / a and ½ζ² = u - 1 - ln u (ζ of the sign of u - 1),
#    Γ(a, x) = a^a e^-a ∫_η^∞ e^(-aζ²/2) f(ζ) dζ, f = ζ / (u - 1). Writing
#    f = 1 + ζ g_0(ζ) and integrating by parts again and again,
#    g_k = (g_(k-1)' - g_(k-1)'(0)) / ζ, gives
#        Q(a, x) = ½ erfc(η √(a/2)) + e^(-aη²/2) / √(2πa) · Σ_k g_k(η) a^-k / Σ_k c_k a^-k,
#    c_0 = 1, c_k = g_(k-1)'(0) (Stirling's series of Γ*(a) = Γ(a) / (√(2π/a) a^a e^-a)).
#    The series of u - 1 in ζ comes from Lagrange's inversion of
#    ζ = w √S(w), S(w) = 2(w - ln(1 + w)) / w²; the tables hold the Taylor
#    coefficients of g_0 … g_(K-1) and c_0 … c_K.
# 2. ln Γ(1 + a) = -γ a + Σ_(k≥2) (-1)^k ζ(k) a^k / k, for |a| ≤ ½: ζ(2) …
#    ζ(70) (mpmath.zeta).
# 3. The positive zero x₀ of ψ (as a pair hi + lo) and the Taylor
#    coefficients ψ^(k)(x₀) / k! (mpmath.psi), for ψ near x₀ with relative
#    accuracy.
# 4. The normal quantile Φ⁻¹(p) as three rational functions (the layout of
#    Wichura's AS 241, coefficients fitted here): the center |p - ½| ≤ 0.425
#    as q·P(r)/Q(r), r = 0.180625 - q²; the tails by r = √(-ln p) in
#    [1.6, 5] and [5, 27.3] as P(r - 1.6)/Q(r - 1.6) and P(r - 5)/Q(r - 5).
#    Fitted for the least relative error over Chebyshev nodes
#    (Sanathanan–Koerner iteration of linear least squares, then Lawson's
#    reweighting towards the minimax), the reference Φ⁻¹ from mpmath at 60
#    digits; the largest relative error of each fit is printed with it.
# 5. The 21-point Gauss–Kronrod rule on [-1, 1]: the Kronrod nodes are the
#    zeros of the Stieltjes polynomial E₁₁ (monic, orthogonal to x^k P₁₀(x)
#    for k < 11; its coefficients exact rationals), the weights those that
#    integrate x^j exactly for j ≤ 31; the 10-point Gauss weights
#    2 / ((1 - x²) P₁₀'(x)²).
import sys
from fractions import Fraction as Fr

import mpmath

mpmath.mp.dps = 60
mp = mpmath.mp

out = []


def emit(s=""):
    out.append(s)


def d(x):
    """A double's shortest text of an mpf or a Fraction."""
    v = float(mpmath.mpf(x.numerator) / x.denominator) if isinstance(x, Fr) else float(x)
    return repr(v)


# ---------------------------------------------------------------- series
def s_mul(a, b, n):
    r = [Fr(0)] * n
    for i, x in enumerate(a[:n]):
        if x == 0:
            continue
        for j, y in enumerate(b[: n - i]):
            r[i + j] += x * y
    return r


def s_pow_alpha(s, alpha, n):
    """s^alpha for s[0] = 1 (J. C. P. Miller's recurrence)."""
    t = [Fr(0)] * n
    t[0] = Fr(1)
    for k in range(1, n):
        acc = Fr(0)
        for j in range(1, k + 1):
            if j < len(s):
                acc += ((alpha + 1) * j - k) * s[j] * t[k - j]
        t[k] = acc / k
    return t


def s_inv(s, n):
    t = [Fr(0)] * n
    t[0] = 1 / s[0]
    for k in range(1, n):
        acc = Fr(0)
        for j in range(1, k + 1):
            if j < len(s):
                acc += s[j] * t[k - j]
        t[k] = -acc / s[0]
    return t


# ---------------------------------------------------------------- 1. Temme
K = 12        # terms of the expansion in 1/a
J = 40        # Taylor terms of each g_k
N = J + 2 * K + 4
S = [Fr(2 * (-1) ** j, j + 2) for j in range(N + 2)]   # S(w), S(0) = 1
psi = s_pow_alpha(S, Fr(-1, 2), N + 2)                  # ψ(w) = S^-1/2: w = ζ ψ(w)
# Lagrange: [ζ^n] w = (1/n) [w^(n-1)] ψ^n
b = [Fr(0)] * (N + 1)
power = [Fr(1)] + [Fr(0)] * (N + 1)
for n in range(1, N + 1):
    power = s_mul(power, psi, N + 2)
    b[n] = power[n - 1] / n
w_over_z = b[1:]                                  # w / ζ = 1 + ζ/3 + ζ²/36 - …
f = s_inv(w_over_z, N)                            # f = ζ / w
g = [f[j + 1] for j in range(N - 1)]              # g_0 = (f - 1) / ζ
gs = [g]
cs = [Fr(1)]
for k in range(1, K + 1):
    prev = gs[-1]
    deriv = [prev[j + 1] * (j + 1) for j in range(len(prev) - 1)]
    cs.append(deriv[0])
    nxt = [deriv[j + 1] for j in range(len(deriv) - 1)]
    gs.append(nxt)
assert w_over_z[1] == Fr(1, 3) and w_over_z[2] == Fr(1, 36) and w_over_z[3] == Fr(-1, 270)
assert cs[1] == Fr(1, 12) and cs[2] == Fr(1, 288) and cs[3] == Fr(-139, 51840)

emit("//------------------------------------------------------------------------------")
emit("// SGCL: a C++20 application platform")
emit("// Copyright (c) 2022-2026 Sebastian Nibisz")
emit("// SPDX-License-Identifier: Apache-2.0")
emit("//------------------------------------------------------------------------------")
emit("// Generated by tools/math_tables.py (exact rationals and mpmath %s); do not edit." % mpmath.__version__)
emit("#pragma once")
emit("")
emit("namespace sgcl::inline v1::math::detail::tables {")
emit("    // Temme's expansion of the incomplete gamma ratio: g_k(η) = Σ_j temme_g[k][j] η^j, k < %d" % K)
emit("    constexpr int TemmeK = %d;" % K)
emit("    constexpr int TemmeJ = %d;" % J)
emit("    constexpr double temme_g[TemmeK][TemmeJ] = {")
for k in range(K):
    emit("        {" + ", ".join(d(x) for x in gs[k][:J]) + "},")
emit("    };")
emit("    // Γ*(a) = Σ_k temme_c[k] a^-k")
emit("    constexpr double temme_c[TemmeK + 1] = {" + ", ".join(d(x) for x in cs[: K + 1]) + "};")
emit("")

# ---------------------------------------------------------------- 2. ζ(k)
emit("    // ζ(k) for k = 2 … 70: ln Γ(1 + a) near a = 0")
emit("    constexpr int ZetaCount = 69;")
emit("    constexpr double zeta[ZetaCount] = {" + ", ".join(repr(float(mpmath.zeta(k))) for k in range(2, 71)) + "};")
emit("    constexpr double euler_gamma = %s;" % repr(float(mpmath.euler)))
emit("")

# ---------------------------------------------------------------- 3. ψ near its zero
x0 = mpmath.findroot(mpmath.digamma, mpmath.mpf("1.46"))
hi = float(x0)
lo = float(x0 - mpmath.mpf(hi))
emit("    // the positive zero of ψ, hi + lo, and ψ^(k)(x0) / k! for k = 1 … 30")
emit("    constexpr double digamma_root_hi = %s;" % repr(hi))
emit("    constexpr double digamma_root_lo = %s;" % repr(lo))
emit("    constexpr double digamma_taylor[30] = {" + ", ".join(repr(float(mpmath.psi(k, x0) / mpmath.factorial(k))) for k in range(1, 31)) + "};")
emit("")


# ---------------------------------------------------------------- 4. Φ⁻¹
def ndtri(p):
    p = mpmath.mpf(p)
    if p < mpmath.mpf("1e-30"):
        # the tail: Newton on ln Φ(x) = ln p from the asymptotic start
        lp = mpmath.log(p)
        x = -mpmath.sqrt(-2 * lp)
        for _ in range(200):
            fx = mpmath.log(mpmath.ncdf(x)) - lp
            dfx = mpmath.npdf(x) / mpmath.ncdf(x)
            step = fx / dfx
            x -= step
            if abs(step) < mpmath.mpf("1e-50") * abs(x):
                break
        return x
    return mpmath.sqrt(2) * mpmath.erfinv(2 * p - 1)


def cheb_nodes(a, b, n):
    return [(a + b) / 2 + (b - a) / 2 * mpmath.cos(mpmath.pi * (2 * i + 1) / (2 * n)) for i in range(n)]


def poly(c, t):
    s = mpmath.mpf(0)
    for x in reversed(c):
        s = s * t + x
    return s


def fit(ts, fs, n, m):
    """P/Q (Q(0) = 1) of degrees n and m with the least relative error on (ts, fs)."""
    weights = [mpmath.mpf(1)] * len(ts)
    qprev = [mpmath.mpf(1)] * len(ts)
    best = None
    for it in range(60):
        rows = []
        rhs = []
        for t, fv, w, qp in zip(ts, fs, weights, qprev):
            scale = w / (fv * qp)
            rows.append([scale * t ** i for i in range(n + 1)] + [-scale * fv * t ** j for j in range(1, m + 1)])
            rhs.append(scale * fv)
        A = mpmath.matrix(rows)
        B = mpmath.matrix(rhs)
        sol = mpmath.qr_solve(A, B)[0]
        p = [sol[i] for i in range(n + 1)]
        q = [mpmath.mpf(1)] + [sol[n + j] for j in range(1, m + 1)]
        errs = [(poly(p, t) / poly(q, t) - fv) / fv for t, fv in zip(ts, fs)]
        worst = max(abs(e) for e in errs)
        if best is None or worst < best[0]:
            best = (worst, p, q)
        if it < 12:
            qprev = [poly(q, t) for t in ts]   # Sanathanan–Koerner
        else:
            # Lawson: weights grow where the error is large
            weights = [w * abs(e) for w, e in zip(weights, errs)]
            s = sum(weights)
            weights = [w / s * len(ts) for w in weights]
            weights = [max(w, mpmath.mpf("1e-30")) for w in weights]
    return best


def double_error(p, q, ts, fs):
    pc = [float(x) for x in p]
    qc = [float(x) for x in q]
    worst = 0.0
    for t, fv in zip(ts, fs):
        tf = float(t)
        num = 0.0
        for x in reversed(pc):
            num = num * tf + x
        den = 0.0
        for x in reversed(qc):
            den = den * tf + x
        v = num / den
        worst = max(worst, abs((mpmath.mpf(v) - fv) / fv))
    return worst


def region(name, ts, fs, n, m):
    worst, p, q = fit(ts, fs, n, m)
    emit("    // %s: relative error of the fit %.2e" % (name, float(worst)))
    emit("    constexpr double %s_p[%d] = {%s};" % (name, n + 1, ", ".join(repr(float(x)) for x in p)))
    emit("    constexpr double %s_q[%d] = {%s};" % (name, m + 1, ", ".join(repr(float(x)) for x in q)))
    return p, q


emit("    // Φ⁻¹: the center |p - ½| ≤ 0.425 as q·P(r)/Q(r), r = 0.180625 - q²; the tails")
emit("    // P(r - 1.6)/Q(r - 1.6) for r = √(-ln p) in [1.6, 5] and P(r - 5)/Q(r - 5) in [5, 27.3]")
DEG = 7
NODES = 160
ts = cheb_nodes(mpmath.mpf(0), mpmath.mpf("0.180625"), NODES)
fs = []
for r in ts:
    qv = mpmath.sqrt(mpmath.mpf("0.180625") - r)
    if qv == 0:
        fs.append(mpmath.sqrt(2 * mpmath.pi))
    else:
        fs.append(ndtri(mpmath.mpf("0.5") + qv) / qv)
region("ndtri_center", ts, fs, DEG, DEG)
rs = cheb_nodes(mpmath.mpf("1.6"), mpmath.mpf(5), NODES)
region("ndtri_tail1", [r - mpmath.mpf("1.6") for r in rs], [-ndtri(mpmath.exp(-r * r)) for r in rs], DEG, DEG)
rs = cheb_nodes(mpmath.mpf(5), mpmath.mpf("27.3"), NODES)
region("ndtri_tail2", [r - 5 for r in rs], [-ndtri(mpmath.exp(-r * r)) for r in rs], DEG, DEG)
emit("")

# ---------------------------------------------------------------- 5. Gauss–Kronrod 21
# P10 exact
def legendre(n):
    p0 = [Fr(1)]
    p1 = [Fr(0), Fr(1)]
    if n == 0:
        return p0
    for k in range(1, n):
        # (k+1) P_(k+1) = (2k+1) x P_k - k P_(k-1)
        xp = [Fr(0)] + p1
        nxt = [Fr(0)] * (k + 2)
        for i, c in enumerate(xp):
            nxt[i] += Fr(2 * k + 1, k + 1) * c
        for i, c in enumerate(p0):
            nxt[i] -= Fr(k, k + 1) * c
        p0, p1 = p1, nxt
    return p1


P10 = legendre(10)


def moment(j):
    return Fr(0) if j % 2 else Fr(2, j + 1)


# E11 = x^11 + e9 x^9 + … + e1 x: ∫ P10 E11 x^k = 0 for odd k < 11
unknown = [1, 3, 5, 7, 9]
rows = []
rhs = []
for k in [1, 3, 5, 7, 9]:
    row = []
    for u in unknown:
        row.append(sum(c * moment(i + u + k) for i, c in enumerate(P10)))
    rows.append(row)
    rhs.append(-sum(c * moment(i + 11 + k) for i, c in enumerate(P10)))
# Gaussian elimination in rationals
nunk = len(unknown)
M = [r + [v] for r, v in zip(rows, rhs)]
for c in range(nunk):
    piv = next(r for r in range(c, nunk) if M[r][c] != 0)
    M[c], M[piv] = M[piv], M[c]
    for r in range(nunk):
        if r != c and M[r][c] != 0:
            fct = M[r][c] / M[c][c]
            M[r] = [a - fct * b for a, b in zip(M[r], M[c])]
coef = {u: M[i][nunk] / M[i][i] for i, u in enumerate(unknown)}
E11 = [Fr(0)] * 12
E11[11] = Fr(1)
for u, v in coef.items():
    E11[u] = v


def roots(poly_fr):
    c = [mpmath.mpf(x.numerator) / x.denominator for x in reversed(poly_fr)]
    rr = mpmath.polyroots(c, maxsteps=400, extraprec=400)
    return sorted([mpmath.re(r) for r in rr])


gauss = [r for r in roots(P10) if r > 0]
kron = [r for r in roots(E11) if r > mpmath.mpf("1e-40")]
nodes = sorted(gauss + kron, reverse=True) + [mpmath.mpf(0)]   # 11 nodes x ≥ 0, largest first
A = mpmath.matrix(11, 11)
B = mpmath.matrix(11, 1)
for jj in range(11):
    j = 2 * jj
    for i, x in enumerate(nodes):
        A[jj, i] = (1 if x == 0 else 2) * x ** j
    B[jj] = mpmath.mpf(2) / (j + 1)
wk = mpmath.lu_solve(A, B)
dP10 = [c * i for i, c in enumerate(P10)][1:]


def peval(pfr, x):
    s = mpmath.mpf(0)
    for c in reversed(pfr):
        s = s * x + mpmath.mpf(c.numerator) / c.denominator
    return s


emit("    // 21-point Gauss–Kronrod on [-1, 1]: nodes x ≥ 0, largest first, 0 last; the 10-point Gauss weight")
emit("    // of each node (0 where it is a Kronrod node only)")
emit("    constexpr double gk21_x[11] = {" + ", ".join(repr(float(x)) for x in nodes) + "};")
emit("    constexpr double gk21_wk[11] = {" + ", ".join(repr(float(wk[i])) for i in range(11)) + "};")
wg = []
for x in nodes:
    if any(abs(x - gx) < mpmath.mpf("1e-40") for gx in gauss):
        wg.append(2 / ((1 - x * x) * peval(dP10, x) ** 2))
    else:
        wg.append(mpmath.mpf(0))
emit("    constexpr double gk21_wg[11] = {" + ", ".join(repr(float(x)) for x in wg) + "};")
# checks: the rule integrates x^30 exactly, Gauss x^18
chk = sum((1 if x == 0 else 2) * w * x ** 30 for x, w in zip(nodes, [wk[i] for i in range(11)])) - mpmath.mpf(2) / 31
chg = sum(2 * w * x ** 18 for x, w in zip(nodes, wg)) - mpmath.mpf(2) / 19
assert abs(chk) < mpmath.mpf("1e-40") and abs(chg) < mpmath.mpf("1e-40")
emit("}")
sys.stdout.write("\n".join(out) + "\n")
