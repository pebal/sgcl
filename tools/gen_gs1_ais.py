#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""src/codec/detail/gs1_ais.h: the GS1 Application Identifiers, each with its data field's format.

The writers of GS1-128, GS1 DataMatrix and GS1 DataBar Expanded check an element
string against its AI (DESIGN 1009): the AI must be one the GS1 General
Specifications assign, its data of the format and lengths the specification
gives, its characters of the set the format names. The data are the
specification's own tables, read from the PDF on disk:

  - Table 3-1 (section 3.2, "GS1 Application Identifiers in numerical order"):
    every AI with its format, "N2+X..20", "N4+N6+[-]", "N3+N13+[X..17]", ...;
  - Table 7-6 (section 7.8.5): the element strings of a predefined length,
    by their first two digits, held against the fixed formats of Table 3-1;
  - Tables 7-20, 7-21 and 7-22 (section 7.11): the character sets 82, 39 and
    64 (with base64's pad '='), by their coded representations (column/row
    of ISO/IEC 646).

    python3 -I tools/gen_gs1_ais.py <GS1_General_Specifications.pdf>

The text of the pages is read through the system's PDFKit (macOS), called with
Python's ctypes over the Objective-C runtime: no module is installed for it.
The script asserts what it read before it writes: the AIs of Table 3-1 in
ascending order, each one the table also names in its data title "AI (...)"
(but the rows the table spells otherwise, listed below), every format of the
form the notes of Table 3-1 define with a variable or optional part only last,
Table 7-6's lengths equal to the fixed formats of its AIs, the three sets of
82, 39 and 64 characters (65 with the pad). It writes the header only when its
text changes.
"""

import ctypes
import ctypes.util
import os
import re
import sys

PDF_PAGES = None   # filled by text_of()


def text_of(path):
    """Each page's text, through PDFKit's PDFPage.string."""
    objc = ctypes.cdll.LoadLibrary(ctypes.util.find_library("objc"))
    ctypes.cdll.LoadLibrary("/System/Library/Frameworks/Foundation.framework/Foundation")
    ctypes.cdll.LoadLibrary("/System/Library/Frameworks/PDFKit.framework/PDFKit")
    objc.objc_getClass.restype = ctypes.c_void_p
    objc.objc_getClass.argtypes = [ctypes.c_char_p]
    objc.sel_registerName.restype = ctypes.c_void_p
    objc.sel_registerName.argtypes = [ctypes.c_char_p]
    send_address = ctypes.cast(objc.objc_msgSend, ctypes.c_void_p).value

    def send(result, *arguments):
        return ctypes.CFUNCTYPE(result, ctypes.c_void_p, ctypes.c_void_p, *arguments)(send_address)

    def cls(name):
        return objc.objc_getClass(name.encode())

    def sel(name):
        return objc.sel_registerName(name.encode())

    vp = ctypes.c_void_p
    pool = send(vp)(send(vp)(cls("NSAutoreleasePool"), sel("alloc")), sel("init"))
    name = send(vp, ctypes.c_char_p)(cls("NSString"), sel("stringWithUTF8String:"), os.path.abspath(path).encode())
    url = send(vp, vp)(cls("NSURL"), sel("fileURLWithPath:"), name)
    doc = send(vp, vp)(send(vp)(cls("PDFDocument"), sel("alloc")), sel("initWithURL:"), url)
    if not doc:
        sys.exit("gen_gs1_ais: PDFKit cannot open " + path)
    pages = []
    for i in range(send(ctypes.c_ulong)(doc, sel("pageCount"))):
        page = send(vp, ctypes.c_ulong)(doc, sel("pageAtIndex:"), i)
        s = send(vp)(page, sel("string"))
        t = send(ctypes.c_char_p)(s, sel("UTF8String")) if s else b""
        pages.append((t or b"").decode("utf-8"))
    del pool
    return pages


def between(pages, start, end):
    """The text from the line that starts with `start` to the line that starts with `end`, and the page numbers."""
    first = next(i for i, p in enumerate(pages) if re.search(r"(?m)^" + re.escape(start), p))
    text, last = "", first
    for i in range(first, len(pages)):
        text += pages[i] + "\n"
        last = i
        if re.search(r"(?m)^" + re.escape(end), pages[i]):
            break
    text = text[re.search(r"(?m)^" + re.escape(start), text).start():]
    text = text[: re.search(r"(?m)^" + re.escape(end), text).start()]
    return text, first + 1, last + 1


def release_of(pages):
    m = re.search(r"Release (\d+\.\d+), (\w+), (\w+ \d+)", pages[0])
    assert m, "the release is on the first page"
    return m.group(1), m.group(2), m.group(3)


# The rows of Table 3-1 whose data title does not spell "AI (<the AI>)"
TITLES_OTHERWISE = {"7002": "N4+X..30 (7002)", "711": "AI 711)", "8112": "(AI 8112)", "91": "AIs (91 - 99)"}

FORMAT = re.compile(r"^N([234])\+(.+)$")
AI_TOKEN = re.compile(r"^(\d{2,4}|\d{3}[ns])(?:\(\d\))?$")
PART = re.compile(r"^(\[)?([NXYZ])(\.\.)?(\d+)(\])?$")


def table_3_1(pages):
    text, first, last = between(pages, "Table 3-1 GS1 Application Identifiers", "NOTES:")
    text = re.sub(r"Release \d+\.\d+, \w+, \w+ \d+ © \d+ GS1 AISBL", " ", text)
    text = re.sub(r"Page \d+ of \d+", " ", text)
    text = text.replace("GS1 General Specifications Standard", " ").replace("…", "..")
    tokens = text.split()
    ais, rows, dropped = [], [], []
    i = 0
    while i < len(tokens):
        t = tokens[i]
        if t == "91" and tokens[i + 1:i + 3] == ["to", "99"]:
            ais.append(["91-99", None])
            i += 3
            continue
        m = AI_TOKEN.match(t)
        if m:
            ais.append([m.group(1), None])
        f = FORMAT.match(t)
        if f:
            digits = int(f.group(1))
            for a in reversed(ais):
                width = 2 if a[0] == "91-99" else len(a[0])
                if a[1] is None and width == digits:
                    a[1] = f.group(2)
                    break
            else:
                dropped.append(t)
        i += 1
    rows = [(a, f) for a, f in ais if f is not None]
    # Table 3-1's one row without an AI: the example of note (5), "N3+X..20"
    assert dropped == ["N3+X..20"], dropped
    keys = [a for a, _ in rows]
    assert keys == sorted(keys), "Table 3-1's AIs in ascending order"
    assert len(set(keys)) == len(keys), "each AI once"
    named = set(re.findall(r"AIs? \((\d{2,4}[ns]?)\)", " ".join(tokens)))
    for a in keys:
        if a in named or re.match(r"^3\d\dn$", a):   # the measures' titles name a unit, not the AI
            continue
        key = "91" if a == "91-99" else a
        assert key in TITLES_OTHERWISE and TITLES_OTHERWISE[key] in " ".join(tokens), "AI " + a + " is named in its title"
    assert named <= set(keys), "every AI a title names is a row: " + str(named - set(keys))
    return rows, first, last


def parts_of(ai, form):
    """'X..20' -> [('X', 1, 20, False)]; 'N13+[X..17]' -> [('N', 13, 13, False), ('X', 0, 17, True)]."""
    out = []
    pieces = form.split("+")
    for k, piece in enumerate(pieces):
        if piece == "[-]":   # the sign of the temperatures (4330-4333): an optional '-' last
            out.append(("-", 1, 1, True))
        else:
            m = PART.match(piece)
            assert m and bool(m.group(1)) == bool(m.group(5)), "a format of the notes of Table 3-1: %s %s" % (ai, form)
            n = int(m.group(4))
            out.append((m.group(2), 1 if m.group(3) else n, n, bool(m.group(1))))
        assert k + 1 == len(pieces) or (not out[-1][3] and out[-1][1] == out[-1][2]), \
            "only the last part varies or may be left out: %s %s" % (ai, form)
    assert 1 <= len(out) <= 3, ai
    return out


def table_7_6(pages):
    text, first, _ = between(pages, "Table 7-6 Element strings with predefined length", "Note: Table 7-6")
    rows = {}
    for a, n in re.findall(r"(?m)^\(?(\d\d)\)? (\d+)$", text):
        rows[a] = int(n)
    assert len(rows) == 22, rows
    return rows, first


def sets(pages):
    text, first, last = between(pages, "Table 7-20 GS1 AI encodable character set 82", "7.12 Determination of century")
    at21 = text.index("Table 7-21")
    at22 = text.index("Table 7-22")

    def codes(part):
        return sorted({int(c) * 16 + int(r) for c, r in re.findall(r"(?<![\d/])([2-7])/(\d{1,2})(?![\d/])", part)})

    s82, s39, s64 = codes(text[:at21]), codes(text[at21:at22]), codes(text[at22:])
    assert len(s82) == 82 and len(s39) == 39 and len(s64) == 65, (len(s82), len(s39), len(s64))
    # set 64 a subset of 82 (the note of Table 7-22); set 39 holds '#', which 82 does not
    assert set(s64) <= set(s82) and ord("=") in s64 and ord("#") in s39 and ord("#") not in s82
    return s82, s39, s64, first, last


def words(codes):
    lo = sum(1 << c for c in codes if c < 64)
    hi = sum(1 << (c - 64) for c in codes if c >= 64)
    return "{0x%016XULL, 0x%016XULL}" % (lo, hi)


HEADER = """//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
"""


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: gen_gs1_ais.py <GS1_General_Specifications.pdf>")
    pages = text_of(sys.argv[1])
    release, status, date = release_of(pages)
    rows, p31a, p31b = table_3_1(pages)
    fixed, p76 = table_7_6(pages)
    s82, s39, s64, p7a, p7b = sets(pages)

    entries = []
    for ai, form in rows:
        parts = parts_of(ai, form)
        names = ["9%d" % k for k in range(1, 10)] if ai == "91-99" else [ai]
        for name in names:
            entries.append((name, form, parts))
    # Table 7-6: an AI whose first two digits it lists has a fixed length, its total there
    for name, form, parts in entries:
        if name[:2] in fixed:
            assert all(not o and lo == hi for _, lo, hi, o in parts), name + " of Table 7-6 is fixed"
            assert len(name) + sum(hi for _, _, hi, _ in parts) == fixed[name[:2]], name + " against Table 7-6"
    entries.sort(key=lambda e: e[0])

    lines = []
    for name, form, parts in entries:
        cells = ", ".join("{'%s', %d, %d, %s}" % (s, lo, hi, "true" if o else "false") for s, lo, hi, o in parts)
        lines.append('        {"%s", %d, {%s}},   // %s' % (name, len(parts), cells, form))

    out = HEADER + """// Data: the GS1 General Specifications, Release %s (%s, %s), its tables named below; GS1's terms, see NOTICE section 9
//------------------------------------------------------------------------------
// Generated by tools/gen_gs1_ais.py: do not edit.
// The tables: Table 3-1 (section 3.2, pages %d-%d),
// Table 7-6 (section 7.8.5, page %d), Tables 7-20, 7-21 and 7-22 (section 7.11, pages %d-%d).
#pragma once

#include <cstdint>

// The GS1 Application Identifiers of the GS1 General Specifications, Release
// %s, each with its data field: the parts its format names in Table 3-1,
// each of a character set ('N' digits, 'X' set 82, 'Y' set 39, 'Z' set 64 with
// base64's pad, '-' the sign of a temperature) and a length from `min` to `max`
// (fixed: min == max); a part `optional` may be left out (only the last
// varies or may be left out). The AIs whose fourth digit is a decimal point's
// position stand as "310n" (section 7.8.7: at most the digits of the last
// part less one), those whose fourth digit is a sequence number as "703s";
// AIs 91 to 99 one row each. %d rows, sorted.
namespace sgcl::inline v1::codec::detail {
    struct Gs1Part {
        char set;
        uint8_t min, max;
        bool optional;
    };

    struct Gs1Ai {
        char ai[5];
        uint8_t parts;
        Gs1Part part[3];
    };

    inline constexpr Gs1Ai Gs1Ais[] = {
%s
    };

    // The character sets, a bit a code (ISO/IEC 646, 0..127): 82 (Table 7-20),
    // 39 (Table 7-21), 64 with the pad '=' (Table 7-22)
    inline constexpr uint64_t Gs1Set82[2] = %s;
    inline constexpr uint64_t Gs1Set39[2] = %s;
    inline constexpr uint64_t Gs1Set64[2] = %s;
}
""" % (release, status, date, p31a, p31b, p76, p7a, p7b, release, len(entries), "\n".join(lines), words(s82), words(s39), words(s64))

    path = os.path.join("src", "codec", "detail", "gs1_ais.h")
    old = open(path, encoding="utf-8").read() if os.path.exists(path) else None
    if old != out:
        with open(path, "w", encoding="utf-8") as f:
            f.write(out)
    print("gen_gs1_ais: %d rows (%d AIs of Table 3-1), Release %s" % (len(entries), len(rows), release))


if __name__ == "__main__":
    main()
