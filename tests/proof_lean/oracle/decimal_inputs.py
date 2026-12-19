#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The inputs of decimal's oracle (DESIGN 1574): one call a line, the form tests/proof_lean/oracle/decimal.cpp (the
functions) and tests/proof_lean/Oracle.lean (their models in Sgcl/Decimal/Round.lean) both read. Every mode, at
the edges the bodies branch on: dividends and divisors at and past int64_t's ends (round_div's first branch and
its big path), signs, ties, a remainder just below and just above a half; k on both sides of 18 and of the
shortcut's condition digits(n) + 1 < digits(d) + k; scales up, down and the same.

    python3 -I tests/proof_lean/oracle/decimal_inputs.py > lines

The lines (fields separated by tabs):
    R <n> <d> <mode> <sticky 0|1>    detail::round_div(n, d, mode, sticky)
    Q <n> <d> <k> <mode>             detail::round_div_pow10(n, d, k, mode)
    E <u> <s> <s'> <mode>            decimal(u, s).rescale(s', mode): its unscaled part and scale
A divisor is never zero (both functions take it so from their callers).
"""
import sys

MODES = ["half_even", "half_up", "half_down", "up", "down", "ceiling", "floor", "unnecessary"]
I64 = 2 ** 63
DIVIDENDS = [0, 1, -1, 2, -2, 5, -5, 7, -7, 15, -15, 25, -25, 35, 45, 99, 100, 125, -125, 149, 151,
             I64 - 1, -I64, I64 - 2, I64, -I64 - 1, 2 ** 62, 10 ** 19, -(10 ** 19), 10 ** 25 + 5, -(10 ** 30) - 15,
             2 ** 127, -(2 ** 127), 5 * 10 ** 40]
DIVISORS = [1, -1, 2, -2, 3, -3, 4, 7, 10, -10, 100, 250, I64 - 1, -I64, I64, 10 ** 20, -(10 ** 20) + 3]
POW_DIVISORS = [1, -1, 3, -7, 10, 250, I64 - 1, -I64, 10 ** 20]
KS = [0, 1, 2, 17, 18, 19, 20, 21, 25, 40, 60]
UNSCALED = [0, 1, -1, 5, -5, 15, 25, -25, 125, -125, 995, 1005, 12345, -99999, I64 - 1, -I64, I64,
            10 ** 25 + 1, -(10 ** 30) - 5]
SCALES = [-3, 0, 2, 5]
TARGETS = [-2, 0, 1, 3, 7, 25]


def main():
    out = []
    for n in DIVIDENDS:
        for d in DIVISORS:
            for m in MODES:
                for sticky in (0, 1):
                    out.append("R\t%d\t%d\t%s\t%d" % (n, d, m, sticky))
    for n in DIVIDENDS:
        for d in POW_DIVISORS:
            for k in KS:
                for m in MODES:
                    out.append("Q\t%d\t%d\t%d\t%s" % (n, d, k, m))
    for u in UNSCALED:
        for s in SCALES:
            for t in TARGETS:
                for m in MODES:
                    out.append("E\t%d\t%d\t%d\t%s" % (u, s, t, m))
    sys.stdout.write("\n".join(out) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
