#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The ziggurats of math::random, computed from the equations of the method
alone (DESIGN 1181): sgcl/math/detail/ziggurat.h (the declarations and the two
tail edges) and src/math/detail/ziggurat.cpp (the six tables).

    python3 -I tools/gen_ziggurat.py sgcl/math/detail/ziggurat.h src/math/detail/ziggurat.cpp

A ziggurat covers a decreasing density f on [0, inf) with n layers of one area
v. The base layer is the rectangle of width r and height f(r) with the whole
tail beyond r, so v = r * f(r) + (the integral of f from r to infinity); as a
rectangle of height f(r) it is v / f(r) wide. Every other layer reaches from 0
to its edge x and stands between f(x) and the density at the next inner edge:
x * (f(inner) - f(x)) = v, which gives the inner edge from the outer one by
inverting f. The only inputs are f, its inverse and n (128 layers for the
normal density exp(-x^2/2), 256 for the exponential exp(-x)): the outermost
edge r is the root of the closure condition, that the edges computed from r
inwards reach the top of the density exactly, the top layer standing between
f(x_1) and f(0) = 1. Its v follows from r, the edges from both, and the tables
from the edges.

Everything is computed in decimal arithmetic of PRECISION digits (Python's
decimal module: exp, ln and sqrt correctly rounded there; pi by Machin's
formula; the normal tail's integral by its series), r found by bisection to
ROOT_WIDTH; each double is then the correctly rounded value, so the output does
not depend on the platform's math library. Layer 0 is the base, layer n - 1
the one whose edge is r, layer 1 the top, whose inner edge is the axis. For
layer i the tables keep:

  W[i]  the width that turns a draw of 56 bits into a value: the layer's edge
        over 2^56 (for the base, v / f(r) over 2^56), the double nearest it;
  K[i]  the threshold of the reader's sure test `m < K[i]` (sgcl/math/random.h,
        m the draw's magnitude): the least integer not below e / W[i], e the
        inner edge as the tables store it (W[i - 1] * 2^56; for the top layer
        0, for the base the tail edge W[n - 1] * 2^56), computed exactly from
        the doubles, so the test passes exactly the draws whose value
        m * W[i], before its rounding, lies below the inner edge;
  F[i]  the density at the layer's edge, the double nearest it (entry 0 holds
        f(0) = 1, the density at the top layer's inner edge, which the reader
        takes as F[i - 1]).

Checks before writing: the counts are the reader's (u & 127, u & 255), the
edges fall strictly, every layer's area is v to AREA_TOLERANCE, r and v agree
with the values an independent computation found (the provenance probe of
DESIGN 1181, digits given in INDEPENDENT; a check, never an input), every
threshold lies in [0, 2^56]. After writing, both files are read back.
"""

import decimal
import fractions
import re
import sys

PRECISION = 60
ROOT_WIDTH = decimal.Decimal("1e-45")
AREA_TOLERANCE = decimal.Decimal("1e-40")
SCALE_BITS = 56   # a draw's value has 56 bits (the normal one a sign beside them)

decimal.getcontext().prec = PRECISION
D = decimal.Decimal
ONE = D(1)


def pi():
    """Machin's formula, pi = 16 atan(1/5) - 4 atan(1/239), by the series of atan"""
    def atan_inverse(k):
        total, power, n, sign = D(0), ONE / k, 1, 1
        square = D(k) * k
        while power > D(10) ** -(PRECISION + 5):
            total += sign * power / n
            power /= square
            n += 2
            sign = -sign
        return total
    return 16 * atan_inverse(5) - 4 * atan_inverse(239)


PI = pi()


def normal_density(x):
    return (-(x * x) / 2).exp()


def normal_inverse(y):
    return (-2 * y.ln()).sqrt()


def normal_tail(r):
    """The integral of exp(-t^2/2) from r to infinity: sqrt(pi/2) less the
    integral from 0 to r, exp(-r^2/2) * sum of r^(2k+1) / (1 * 3 * ... * (2k+1)),
    whose terms are all positive"""
    term, total, k = r, D(0), 0
    while term > D(10) ** -(PRECISION + 5) * total or total == 0:
        total += term
        k += 1
        term = term * r * r / (2 * k + 1)
    return (PI / 2).sqrt() - normal_density(r) * total


def exponential_density(x):
    return (-x).exp()


def exponential_inverse(y):
    return -y.ln()


def exponential_tail(r):
    return (-r).exp()


class Ziggurat:
    def __init__(self, name, layers, density, inverse, tail, bracket):
        self.name = name           # the prefix of the C++ arrays
        self.layers = layers
        self.density = density     # f
        self.inverse = inverse     # f^-1
        self.tail = tail           # the integral of f from r to infinity
        self.bracket = bracket     # an interval holding r, closure() changing its sign in it


ZIGGURATS = [
    Ziggurat("Normal", 128, normal_density, normal_inverse, normal_tail, (D(1), D(10))),
    Ziggurat("Exponential", 256, exponential_density, exponential_inverse, exponential_tail, (D(1), D(20))),
]

READER_LAYERS = {"Normal": 128, "Exponential": 256}   # random.h chooses a layer by u & 127 and u & 255

# The probe's own computation of the roots (DESIGN 1181), to the digits it gave
INDEPENDENT = {
    "Normal": (D("3.44261985589665212"), D("9.91256303533646108e-3")),
    "Exponential": (D("7.69711747013104971"), D("3.94965982258155722e-3")),
}


def layer_area(z, r):
    return r * z.density(r) + z.tail(r)


def climb(z, r, v):
    """The edges by index from r inwards: edges[n - 1] = r, edges[i - 1] the
    inner edge of layer i, down to edges[1]; edges[0] = 0, the axis. Returns
    the edges and the density the top layer would need at its inner edge
    (1 when r is the root), or None when the climb passes the top before it."""
    edges = [D(0)] * z.layers
    edges[-1] = r
    for i in range(z.layers - 1, 1, -1):
        y = z.density(edges[i]) + v / edges[i]
        if y >= ONE:
            return edges, None
        edges[i - 1] = z.inverse(y)
    return edges, z.density(edges[1]) + v / edges[1]


def closure(z, r):
    """Positive where r is too small (v too large: the climb passes the top),
    negative where it is too large; zero at the root"""
    _, top = climb(z, r, layer_area(z, r))
    return ONE if top is None else top - ONE


def outer_edge(z):
    low, high = z.bracket
    if not (closure(z, low) > 0 > closure(z, high)):
        sys.exit("gen_ziggurat: %s: the closure does not change sign in %s" % (z.name, z.bracket))
    while high - low > ROOT_WIDTH:
        middle = (low + high) / 2
        if closure(z, middle) > 0:
            low = middle
        else:
            high = middle
    return (low + high) / 2


def check(z, r, v, edges):
    n = z.layers
    if n != READER_LAYERS[z.name] or len(edges) != n:
        sys.exit("gen_ziggurat: %s has %d layers, the reader takes %d" % (z.name, n, READER_LAYERS[z.name]))
    for i in range(1, n):
        if not edges[i - 1] < edges[i]:
            sys.exit("gen_ziggurat: %s edges do not fall at layer %d" % (z.name, i))
    areas = [layer_area(z, r)] + [edges[i] * (z.density(edges[i - 1]) - z.density(edges[i])) for i in range(1, n)]
    for i, area in enumerate(areas):
        if abs(area - v) > AREA_TOLERANCE * v:
            sys.exit("gen_ziggurat: %s layer %d has the area %s, not %s" % (z.name, i, area, v))
    known_r, known_v = INDEPENDENT[z.name]
    if abs(r - known_r) > D("1e-17") or abs(v - known_v) > D("1e-20"):
        sys.exit("gen_ziggurat: %s: r = %s, v = %s disagree with %s, %s" % (z.name, r, v, known_r, known_v))


def nearest_double(x):
    return float(x)   # Decimal to float: float(str(x)), correctly rounded


def threshold(inner, width):
    """The least integer K with m < K exactly when m * width < inner, from
    the two doubles exactly (the ceiling of inner / width)"""
    ratio = fractions.Fraction(inner) / fractions.Fraction(width)
    k = -((-ratio.numerator) // ratio.denominator)
    if not 0 <= k <= 2 ** SCALE_BITS:
        sys.exit("gen_ziggurat: threshold %d out of [0, 2^56]" % k)
    return k


def tables(z):
    r = outer_edge(z)
    v = layer_area(z, r)
    edges, _ = climb(z, r, v)
    check(z, r, v, edges)
    unit = D(2) ** SCALE_BITS
    w = [nearest_double(v / z.density(r) / unit)] + [nearest_double(edges[i] / unit) for i in range(1, z.layers)]
    tail_edge = nearest_double(r)
    if w[-1] * 2.0 ** SCALE_BITS != tail_edge:
        sys.exit("gen_ziggurat: %s: the last width is not the tail edge" % z.name)
    inner = [tail_edge, 0.0] + [w[i - 1] * 2.0 ** SCALE_BITS for i in range(2, z.layers)]
    k = [threshold(inner[i], w[i]) for i in range(z.layers)]
    f = [1.0] + [nearest_double(z.density(edges[i])) for i in range(1, z.layers)]
    return {"K": k, "W": w, "F": f, "tail": tail_edge}


RULE = "//" + "-" * 78 + "\n"
BLOCK = (RULE + "// SGCL: a C++20 application platform\n"
         "// Copyright (c) 2022-2026 Sebastian Nibisz\n"
         "// SPDX-License-Identifier: Apache-2.0\n" + RULE)
NAMESPACE = "namespace sgcl::inline v1::math::detail {\n"


def header_text(zigs, computed):
    normal, exponential = zigs
    out = [BLOCK, "// Generated by tools/gen_ziggurat.py; do not edit.\n", "#pragma once\n\n",
           "#include <sgcl/core/detail/api.h>   // SGCL_API\n\n", "#include <cstdint>\n\n",
           "// The ziggurats of math::random (random.h): for each layer the threshold\n"
           "// below which a draw is inside the layer's rectangle (k, scaled by 2^56),\n"
           "// the width that turns a draw into a value (w), and the density at the\n"
           "// layer's edge (f). Normal: %d layers, the tail beyond %r;\n"
           "// exponential: %d layers, the tail beyond %r.\n"
           % (normal.layers, computed[normal.name]["tail"], exponential.layers, computed[exponential.name]["tail"]),
           NAMESPACE]
    for z in zigs:
        for table, kind in (("K", "uint64_t"), ("W", "double"), ("F", "double")):
            out.append("    SGCL_API extern %s const %s%s[%d];   // src/math/detail/ziggurat.cpp\n\n"
                       % (kind, z.name, table, z.layers))
    for z in zigs:
        out.append("    inline constexpr double %sTail = %r;\n" % (z.name, computed[z.name]["tail"]))
    out.append("}\n")
    return "".join(out)


def rows(items, per_row):
    return "".join("        " + ", ".join(items[i:i + per_row]) + ",\n" for i in range(0, len(items), per_row))


def source_text(zigs, computed):
    out = [BLOCK, "// The data of sgcl/math/detail/ziggurat.h (DESIGN 571: constant data compiled once, in the library)\n",
           "#include <sgcl/math/detail/ziggurat.h>\n\n", NAMESPACE]
    blocks = []
    for z in zigs:
        t = computed[z.name]
        blocks.append("    constinit uint64_t const %sK[%d] = {\n" % (z.name, z.layers)
                      + rows(["%dull" % k for k in t["K"]], 4) + "    };\n")
        for table in ("W", "F"):
            blocks.append("    constinit double const %s%s[%d] = {\n" % (z.name, table, z.layers)
                          + rows([x.hex() for x in t[table]], 3) + "    };\n")
    out.append("\n".join(blocks))
    out.append("}\n")
    return "".join(out)


def read_back(header_path, source_path, header, zigs, computed):
    with open(header_path, encoding="utf-8", newline="") as h:
        if h.read() != header:
            sys.exit("gen_ziggurat: %s does not read back" % header_path)
    with open(source_path, encoding="utf-8", newline="") as s:
        text = s.read()
    for z in zigs:
        for table in ("K", "W", "F"):
            m = re.search(r"\b%s%s\[%d\] = \{(.*?)\};" % (z.name, table, z.layers), text, re.S)
            if not m:
                sys.exit("gen_ziggurat: %s%s missing from %s" % (z.name, table, source_path))
            items = [t.strip() for t in m.group(1).split(",") if t.strip()]
            if table == "K":
                values = [int(t[:-3]) for t in items]
            else:
                values = [float.fromhex(t) for t in items]
            if values != computed[z.name][table]:
                sys.exit("gen_ziggurat: %s%s does not read back from %s" % (z.name, table, source_path))


def main(argv):
    if len(argv) != 3:
        sys.exit("usage: gen_ziggurat.py <ziggurat.h> <ziggurat.cpp>")
    header_path, source_path = argv[1], argv[2]
    computed = {z.name: tables(z) for z in ZIGGURATS}
    header = header_text(ZIGGURATS, computed)
    with open(header_path, "w", encoding="utf-8", newline="\n") as h:
        h.write(header)
    with open(source_path, "w", encoding="utf-8", newline="\n") as s:
        s.write(source_text(ZIGGURATS, computed))
    read_back(header_path, source_path, header, ZIGGURATS, computed)


if __name__ == "__main__":
    main(sys.argv)
