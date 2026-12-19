#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The inputs of money's oracle (DESIGN 1546): one call a line, the form tests/proof_lean/oracle/money.cpp (the
members) and tests/proof_lean/Oracle.lean (the models) both read. A small whole domain in the manner of the
proof's domain: every state of 26 amounts at 7 scales in 8 currencies and money(), by every argument form at
its boundaries; the texts of parse around the forms, the malformed ones and the lengths around 1024 bytes.

    python3 -I tests/proof_lean/oracle/money_inputs.py > lines

The lines (fields separated by tabs; a text travels as hex):
    P <hex>                          money::parse
    S <u> <s> <code>                 money(decimal(u, s), code).to_string()
    F <u> <s> <code> <w> <a> <fill>  format_value in a field (a: 0, '<', '>', '^' as a number; fill: a code point)
    U <u> <s> <code>                 minor_units
    A <u> <s> <code> <u:s,...>       allocate
    T <u> <s> <code> <parts>         split
    M <code> <code>                  the currency of a + b and of a - b, or the throw
A code "-" is money() (the zero of no currency; u and s are then not read).
"""
import itertools
import sys

CODES = ["JPY", "PLN", "BHD", "CLF", "CHF", "DKK", "HUF", "QQQ"]
# the fills of the field: one byte, and code points of two, three and four bytes in UTF-8
FILLS = [32, 42, 0xE9, 0x20AC, 0x1F600]


def hx(s):
    return s.encode("latin-1").hex()


def amounts():
    out = []
    for u in [0, 1, -1, 5, -5, 15, 25, -25, 35, 45, 50, 55, 125, -125, 995, 1005, 1250, -1250, 12345, -99999,
              9223372036854775807, -9223372036854775808, 9223372036854775808, -9223372036854775809,
              10**25 + 1, -(10**30)]:
        for s in [-2, 0, 1, 2, 3, 4, 5]:
            out.append((u, s))
    return out


def lines():
    L = []
    states = [(u, s, c) for (u, s) in amounts() for c in CODES] + [(0, 0, "-")]
    ratios = ["0:0", "1:0", "2:0", "3:0", "5:1"]
    lists = [",".join(p) for n in (1, 2, 3) for p in itertools.product(ratios, repeat=n)] + ["", "0:0,0:0", "-1:0,1:0"]
    for (u, s, c) in states:
        L.append(f"S\t{u}\t{s}\t{c}")
        L.append(f"U\t{u}\t{s}\t{c}")
        for wi, w in enumerate((0, 1, 9, 40)):
            for ai, a in enumerate((0, 60, 62, 94)):
                L.append(f"F\t{u}\t{s}\t{c}\t{w}\t{a}\t{FILLS[(wi * 4 + ai) % len(FILLS)]}")
        for parts in (0, 1, 2, 3, 7, 10):
            L.append(f"T\t{u}\t{s}\t{c}\t{parts}")
    for (u, s, c) in [(u, s, c) for (u, s) in amounts() for c in ("JPY", "PLN", "BHD") if abs(u) < 10**7] + [(0, 0, "-")]:
        for r in lists:
            L.append(f"A\t{u}\t{s}\t{c}\t{r}")
    for a in CODES[:3] + ["-"]:
        for b in CODES[:3] + ["-"]:
            L.append(f"M\t{a}\t{b}")
    # the texts of parse
    texts = set()
    wholes = ["0", "1", "00", "007", "12", "1250", "9" * 20]
    fracs = [None, "0", "5", "00", "50", "05", "125", "0000", "12345"]
    for c in ["PLN", "JPY", "BHD", "CLF", "pln", "QqQ", "ZZZ", "AZa"]:
        for sign in ("", "-"):
            for w in wholes:
                for f in fracs:
                    a = sign + w + ("" if f is None else "." + f)
                    texts.add(a + " " + c)
                    texts.add(c + " " + a)
    for b in ["12.50 PLN", "PLN -0.05", "-7 JPY", "BHD 1.2345"]:
        for i in range(len(b) + 1):
            texts.add(b[:i])
            texts.add(b[i:])
    texts.update(["", " ", "PLN", "PLN ", " PLN", "- PLN", "12. PLN", ".5 PLN", "1..2 PLN", "+1 PLN", "1 PLNX", "1 PL",
                  "1  PLN", "PLN  1", "PL1 1", "P1N 1", "1PLN 1", "PLN1", "1 P1N", "1 PL1", "1 1LN", "1e5 PLN", "1,5 PLN",
                  "@@@ 1", "[[[ 1", "``` 1", "{{{ 1", "1 @@@", "1 [[[", "1 ```", "1 {{{", "AAA 1", "ZZZ 1", "aaa 1", "zzz 1",
                  "PLN 1 ", "PLN -", "PLN -.", "PLN 1.", "PLN .", "-", "1", "1 ", "\x00\x00\x00 1", "PLN\t1", "1\tPLN",
                  "\xe9\xe9\xe9 1", "1 \xff\xffA"])
    # the lengths around 1024 bytes
    for c in ("JPY", "PLN", "BHD", "CLF"):
        for total in range(1016, 1027):
            for form in range(2):
                for sign in ("", "-"):
                    for fl in (None, 1, 2, 3, 4, 5):
                        for lead in ("9", "0", "00009", "0" * 600):
                            for fill in ("9", "0"):
                                fr = "" if fl is None else "." + fill * fl
                                room = total - 4 - len(sign) - len(fr)
                                if room < len(lead):
                                    continue
                                w = lead + fill * (room - len(lead))
                                a = sign + w + fr
                                texts.add(a + " " + c if form == 0 else c + " " + a)
    for t in sorted(texts):
        L.append("P\t" + hx(t))
    return L


if __name__ == "__main__":
    sys.stdout.write("\n".join(lines()) + "\n")
