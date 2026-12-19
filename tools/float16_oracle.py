# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The expected values of float16 and bfloat16's text and reading
# (sgcl/core/float16.h), worked out from the definitions with exact
# rational arithmetic (fractions.Fraction), and checked against Swift's
# Float16 (tools/float16_oracle.swift, an independent oracle) for every
# binary16. Writes tests/numeric/float16_vectors.h:
#
#     python3 -I tools/float16_oracle.py /tmp/f16.txt > tests/numeric/float16_vectors.h
#
# The cases:
#   - the text, as std::to_chars writes the shortest form of a floating
#     value ([charconv.to.chars]): the fewest characters that read back as
#     the value, the closest to it among those, %f or %e whichever is
#     shorter, %f on a tie. The digits: the decimal with the fewest
#     significant digits inside the value's rounding interval (an end
#     included when the value's last bit is even: ties go to even), the
#     closest among those; written plainly when its exponent leaves no
#     point, the integer nearest the value (the same characters, closer);
#     for every bit pattern of both formats as a digest (FNV-1a 64 of
#     "hex:text\n" per value) and every 61st value in full;
#   - reading: texts at, just below and just above every 97th halfway point
#     of both formats (the exact decimal of the halfway point, and it with
#     a 1 appended after 30 zeros or with the last digit lowered and 9s
#     appended), the overflow thresholds and tiny values, each with the
#     value the definition rounds it to (to the nearest, ties to even) or
#     out of range (past the largest value, or a nonzero value rounding to
#     zero).
import sys
from fractions import Fraction

FORMATS = {
    'binary16': (10, 5, 15),
    'bfloat16': (7, 8, 127),
}


def value(fmt, bits):
    frac, exp, bias = FORMATS[fmt]
    sign = -1 if bits >> 15 else 1
    e = (bits >> frac) & ((1 << exp) - 1)
    m = bits & ((1 << frac) - 1)
    if e == (1 << exp) - 1:
        return None   # inf, nan
    if e == 0:
        return sign * Fraction(m, 1 << frac) * Fraction(2) ** (1 - bias)
    return sign * (1 + Fraction(m, 1 << frac)) * Fraction(2) ** (e - bias)


def max_finite(fmt):
    frac, exp, bias = FORMATS[fmt]
    return value(fmt, (((1 << exp) - 2) << frac) | ((1 << frac) - 1))


def ulp_above(fmt, bits):
    frac, exp, bias = FORMATS[fmt]
    nxt = bits + 1
    if ((nxt >> frac) & ((1 << exp) - 1)) == (1 << exp) - 1:
        # past the largest: the next power of two, as if the exponent went on
        return Fraction(2) ** (bias + 1) - value(fmt, bits)
    return value(fmt, nxt) - value(fmt, bits)


def shortest(fmt, bits):
    """The decimal with the fewest significant digits inside the value's
    rounding interval, the closest to the value among those (ties to the
    even last digit): its digits and the exponent of the first."""
    x = value(fmt, bits & 0x7fff)
    if x == 0:
        return ('0', 0)
    lo = (x + value(fmt, (bits & 0x7fff) - 1)) / 2
    hi = x + ulp_above(fmt, bits & 0x7fff) / 2
    even = (bits & 1) == 0
    e = 0   # floor(log10(x))
    while Fraction(10) ** (e + 1) <= x:
        e += 1
    while Fraction(10) ** e > x:
        e -= 1
    p = 1
    while True:
        k = e - p + 1   # the exponent of the last of p digits
        unit = Fraction(10) ** k
        n0 = (x / unit).__floor__()
        cands = []
        for n in (n0, n0 + 1):
            if n <= 0:
                continue
            v = n * unit
            if (lo < v < hi) or (even and (v == lo or v == hi)):
                cands.append(n)
        if cands:
            best = min(cands, key=lambda n: (abs(n * unit - x), n % 2))
            digits = str(best)
            return (digits.rstrip('0'), k + len(digits) - 1)
        p += 1


def round_half_even(q):
    n = q.__floor__()
    r = q - n
    if r > Fraction(1, 2) or (r == Fraction(1, 2) and n % 2 == 1):
        n += 1
    return n


def text_of(fmt, bits):
    """The std::to_chars form of the value (finite)."""
    sign = '-' if bits >> 15 else ''
    x = value(fmt, bits & 0x7fff)
    if x == 0:
        return sign + '0'
    d, e = shortest(fmt, bits)
    n = len(d)
    sci = d[0] + ('.' + d[1:] if n > 1 else '') + 'e' + ('-' if e < 0 else '+') + str(abs(e)).rjust(2, '0')
    if e >= n - 1:
        fixed = str(round_half_even(x))
    elif e >= 0:
        fixed = d[:e + 1] + '.' + d[e + 1:]
    else:
        fixed = '0.' + '0' * (-e - 1) + d
    return sign + (fixed if len(fixed) <= len(sci) else sci)


def fnv(text):
    h = 0xcbf29ce484222325
    for b in text.encode():
        h ^= b
        h = (h * 0x100000001b3) & 0xffffffffffffffff
    return h


def normalize_swift(text):
    t = text.lstrip('-')
    if t in ('inf', 'nan', 'snan'):
        return None
    mant, _, e = t.partition('e')
    exp = int(e) if e else 0
    ip, _, fp = mant.partition('.')
    digits = (ip + fp).lstrip('0')
    lead = len(ip.lstrip('0')) if ip.lstrip('0') else -(len(fp) - len(fp.lstrip('0')))
    if not digits:
        return ('0', 0)
    exponent = exp + (lead - 1 if ip.lstrip('0') else lead - 1)
    return (digits.rstrip('0'), exponent)


def special(fmt, bits):
    frac, exp, bias = FORMATS[fmt]
    return ((bits >> frac) & ((1 << exp) - 1)) == (1 << exp) - 1


def round_exact(fmt, v):
    """The bits v rounds to, or None when out of range (past the largest
    value, or nonzero rounding to zero)."""
    frac, exp, bias = FORMATS[fmt]
    sign = 0x8000 if v < 0 else 0
    a = abs(v)
    if a == 0:
        return sign
    top = max_finite(fmt)
    limit = top + ulp_above(fmt, ((((1 << exp) - 2) << frac) | ((1 << frac) - 1))) / 2
    if a >= limit:
        return None
    lo_bits, hi_bits = 0, ((((1 << exp) - 2) << frac) | ((1 << frac) - 1))
    if a >= top:
        return sign | hi_bits
    while hi_bits - lo_bits > 1:
        mid = (lo_bits + hi_bits) // 2
        if value(fmt, mid) <= a:
            lo_bits = mid
        else:
            hi_bits = mid
    below, above = value(fmt, lo_bits), value(fmt, hi_bits)
    if a == below:
        r = lo_bits
    elif a - below < above - a:
        r = lo_bits
    elif a - below > above - a:
        r = hi_bits
    else:
        r = lo_bits if lo_bits % 2 == 0 else hi_bits
    if r == 0:
        return None
    return sign | r


def exact_decimal(q):
    """The finite decimal text of a dyadic rational q > 0."""
    num, den = q.numerator, q.denominator
    places = 0
    while den != 1:
        num *= 10
        g = 2 if den % 2 == 0 else 5
        den //= g
        num //= g
        places += 1
    s = str(num)
    if places == 0:
        return s
    s = s.rjust(places + 1, '0')
    return s[:-places] + '.' + s[-places:]


def main():
    swift = {}
    with open(sys.argv[1]) as f:
        for line in f:
            h, d = line.split()
            swift[int(h, 16)] = d
    out = []
    out.append('//------------------------------------------------------------------------------')
    out.append('// SGCL: a C++20 application platform')
    out.append('// Copyright (c) 2022-2026 Sebastian Nibisz')
    out.append('// SPDX-License-Identifier: Apache-2.0')
    out.append('//------------------------------------------------------------------------------')
    out.append('// Generated by tools/float16_oracle.py from the definitions (exact rational')
    out.append("// arithmetic) and checked against Swift's Float16 (tools/float16_oracle.swift).")
    out.append('#pragma once')
    out.append('#include <cstdint>')
    out.append('namespace float16_vectors {')
    out.append('    struct Text { uint16_t bits; const char* text; };')
    out.append('    struct Read { const char* text; int binary16; int bfloat16; };   // -1: out of range')
    for fmt in ('binary16', 'bfloat16'):
        lines = []
        samples = []
        for bits in range(65536):
            if special(fmt, bits):
                continue
            t = text_of(fmt, bits)
            if fmt == 'binary16':
                sw = normalize_swift(swift[bits])
                mine = normalize_swift(t)
                if sw != mine:
                    raise SystemExit('Swift and the definition differ at %04x: %s %s' % (bits, swift[bits], t))
            lines.append('%04x:%s\n' % (bits, t))
            if bits % 61 == 0 or bits in (1, 0x8001, 0x6c04, 0x7bff):
                samples.append((bits, t))
        out.append('    inline constexpr uint64_t %s_digest = 0x%016xull;' % (fmt, fnv(''.join(lines))))
        out.append('    inline constexpr Text %s_text[] = {' % fmt)
        for bits, t in samples:
            out.append('        {0x%04x, "%s"},' % (bits, t))
        out.append('    };')
    texts = set()
    for fmt in FORMATS:
        frac, exp, bias = FORMATS[fmt]
        top = ((((1 << exp) - 2) << frac) | ((1 << frac) - 1))
        for bits in list(range(0, top, 97)) + [top - 1, 0, 1, 2, (1 << frac) - 1, 1 << frac]:
            mid = (value(fmt, bits) + value(fmt, bits) + ulp_above(fmt, bits)) / 2
            text = exact_decimal(mid)
            texts.add(text)
            texts.add(text + '0' * 30 + '1' if '.' in text else text + '.' + '0' * 30 + '1')
            # just below: the halfway point minus 10^-40
            below = mid - Fraction(1, 10 ** 40)
            if below > 0:
                n = (below * 10 ** 40).__floor__()
                s = str(n).rjust(41, '0')
                texts.add((s[:-40].lstrip('0') or '0') + '.' + s[-40:])
        texts.update(['1e-9', '1e-30', '1e-50', '1e-400', '65504', '65519.99', '65520', '1e5', '3.39e38', '3.4e38', '1e39', '0.1', '1',
                      '-2.5', '1.00048828125', '0', '-0', '5.9604644775390625e-8', '2.98023223876953125e-8',
                      '2.98023223876953125000001e-8', '2.9802322387695312499999e-8', '1e0', '123456789012345678901234567890'])
    out.append('    inline constexpr Read reads[] = {')
    for t in sorted(texts):
        q = Fraction(t)
        r16 = round_exact('binary16', q)
        rbf = round_exact('bfloat16', q)
        if t.startswith('-0') and q == 0:
            r16 = rbf = 0x8000
        out.append('        {"%s", %d, %d},' % (t, -1 if r16 is None else r16, -1 if rbf is None else rbf))
    out.append('    };')
    out.append('}')
    print('\n'.join(out))


main()
