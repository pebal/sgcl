#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The data of Brotli's format the decoder and the encoder of
sgcl::compress::brotli need, read from the text of RFC 7932 and nothing else
(DESIGN 571, 1171):

  Appendix A   the static dictionary (122,784 bytes in hexadecimal), and the
               bit depths NDBITS after it, from which section 8's recursion
               gives the offsets DOFFSET
  Appendix B   the 121 word transforms (prefix, transform, suffix)
  section 7.1  the lookup tables Lut0, Lut1 and Lut2, from which the four
               context modes' table is built (LSB6, MSB6, UTF8, Signed)

written to sgcl/compress/detail/brotli_dictionary.h (the small tables
inline, the rest declared SGCL_API extern) and
src/compress/detail/brotli_dictionary.cpp (the definitions).

  python3 -I tools/gen_brotli_dictionary.py <rfc7932.txt> <brotli_dictionary.h> <brotli_dictionary.cpp>

What it checks:
  - every length and CRC-32 the RFC states for its tables (the dictionary,
    the three lookup tables, the transforms' byte sequence) against what was
    read, the CRC-32 computed as the RFC's Appendix C defines it;
  - the data it writes, read back from the written source, against what was
    read from the RFC;
  - the data part of each output (from its namespace line to its end)
    against the file already there, when there is one: a difference stops the
    run with the first differing line, nothing written (the data of a
    published RFC does not change; --allow-data-change lets it).

The tables are Code Components of an IETF Document (the IETF Trust's Legal
Provisions, section 4.a and the list of Code Components it points to: "tables
of values"), under the Revised BSD License;
NOTICE has the entry, the outputs carry the notification of the Provisions'
section 6.d.
"""
import os
import re
import sys

HEADER_PATH = "sgcl/compress/detail/brotli_dictionary.h"
SOURCE_PATH = "src/compress/detail/brotli_dictionary.cpp"


def fail(message):
    sys.stderr.write("gen_brotli_dictionary: " + message + "\n")
    sys.exit(1)


def crc32_of(data):
    """The CRC-32 check value of RFC 7932, Appendix C"""
    crc = 0xFFFFFFFF
    for byte in data:
        c = (crc ^ byte) & 0xFF
        for _ in range(8):
            c = (0xEDB88320 ^ (c >> 1)) if c & 1 else (c >> 1)
        crc = c ^ (crc >> 8)
    return crc ^ 0xFFFFFFFF


def between(text, start, end):
    a = text.find(start)
    if a < 0:
        fail("the RFC's text has no %r" % start)
    b = text.find(end, a + len(start))
    if b < 0:
        fail("the RFC's text has no %r after %r" % (end, start))
    return text[a + len(start):b]


def numbers_of(part):
    """The numbers of the lines that hold only numbers and commas (the lines
    of a page's foot and head, which carry numbers too, are passed over)"""
    values = []
    for line in part.splitlines():
        if re.fullmatch(r"[\s\d,]+", line) and re.search(r"\d", line):
            values += [int(v) for v in re.findall(r"\d+", line)]
    return values


def read_dictionary(text):
    part = between(text, "Appendix A.  Static Dictionary Data", "Appendix B.  List of Word Transformations")
    stated = re.search(r"length is ([\d,]+) bytes and the CRC-32 of the byte\s+sequence is\s+(0x[0-9a-f]+)", part)
    if not stated:
        fail("Appendix A: no stated length and CRC-32")
    length, crc = int(stated.group(1).replace(",", "")), int(stated.group(2), 16)
    hex_text = "".join(m.group(1) for m in re.finditer(r"^ {6}([0-9a-f]+)$", part, re.M))
    if len(hex_text) % 2:
        fail("Appendix A: an odd number of hexadecimal digits")
    data = bytes.fromhex(hex_text)
    if len(data) != length or crc32_of(data) != crc:
        fail("Appendix A: %d bytes, CRC-32 0x%08x; the RFC states %d and 0x%08x" % (len(data), crc32_of(data), length, crc))
    ndbits = numbers_of(part[part.find("NDBITS :="):].replace("NDBITS :=", ""))
    if len(ndbits) != 25:
        fail("Appendix A: %d values of NDBITS, 25 expected" % len(ndbits))
    # section 8: DOFFSET[0] = 0, DOFFSET[length + 1] = DOFFSET[length] + length * NWORDS[length],
    # NWORDS[length] = 1 << NDBITS[length] for a length of 4 and more, none below
    offsets = [0]
    for n in range(24):
        offsets.append(offsets[n] + n * ((1 << ndbits[n]) if n >= 4 else 0))
    if offsets[24] + 24 * (1 << ndbits[24]) != len(data):
        fail("NDBITS: the words' sizes do not add up to the dictionary's")
    return data, ndbits, offsets


def read_lookup_tables(text):
    part = between(text, "7.1.  Context Modes and Context ID Lookup for Literals", "The context modes LSB6, MSB6, UTF8, and Signed")
    tables = {}
    for name, end in (("Lut0", "Lut1 :="), ("Lut1", "Lut2 :="), ("Lut2", "The lengths and the CRC-32")):
        values = numbers_of(between(part, name + " :=", end))
        stated = re.search(r"^\s+" + name + r"\s+(\d+)\s+(0x[0-9a-f]+)\s*$", part, re.M)
        if not stated:
            fail("section 7.1: no stated length and CRC-32 of " + name)
        if len(values) != int(stated.group(1)) or crc32_of(bytes(values)) != int(stated.group(2), 16):
            fail("section 7.1: %s does not match its stated length and CRC-32" % name)
        tables[name] = values
    # the four modes, each two halves of 256: the part of p1 and the part of p2,
    # Context ID = lut[512 * mode + p1] | lut[512 * mode + 256 + p2]
    lut = []
    lut += [p & 0x3F for p in range(256)] + [0] * 256                     # LSB6: p1 & 0x3f
    lut += [p >> 2 for p in range(256)] + [0] * 256                       # MSB6: p1 >> 2
    lut += tables["Lut0"] + tables["Lut1"]                                 # UTF8: Lut0[p1] | Lut1[p2]
    lut += [v << 3 for v in tables["Lut2"]] + tables["Lut2"]              # Signed: (Lut2[p1] << 3) | Lut2[p2]
    return lut


def c_literal(quoted):
    """The bytes of a C string literal as Appendix B writes them"""
    out = bytearray()
    body = quoted[1:-1]
    k = 0
    while k < len(body):
        c = body[k]
        if c != "\\":
            out += c.encode("latin-1")
            k += 1
            continue
        e = body[k + 1]
        if e == "x":
            m = re.match(r"[0-9a-fA-F]{1,2}", body[k + 2:])
            out.append(int(m.group(0), 16))
            k += 2 + len(m.group(0))
            continue
        simple = {"n": 10, "t": 9, "r": 13, '"': 34, "'": 39, "\\": 92}
        if e not in simple:
            fail("Appendix B: an escape \\%s this generator does not read" % e)
        out.append(simple[e])
        k += 2
    return bytes(out)


def read_transforms(text):
    part = between(text, "Appendix B.  List of Word Transformations", "Appendix C.  Computing CRC-32 Check Values")
    stated = re.search(r"The length of that sequence is (\d+)\s+bytes, and the CRC-32 is (0x[0-9a-f]+)", part)
    if not stated:
        fail("Appendix B: no stated length and CRC-32")
    literal = r'("(?:[^"\\]|\\.)*")'
    rows = re.findall(r"^\s+(\d+)\s+" + literal + r"\s+(\w+)\s+" + literal + r"\s*$", part, re.M)
    if [int(r[0]) for r in rows] != list(range(len(rows))) or len(rows) != 121:
        fail("Appendix B: %d transforms read, 121 in order expected" % len(rows))
    check = bytearray()
    transforms = []
    for _, prefix, name, suffix in rows:
        omit = re.fullmatch(r"Omit(First|Last)([1-9])", name)
        if name == "Identity":
            rfc_value, ours = 0, 0
        elif name == "FermentFirst":
            rfc_value, ours = 1, 10
        elif name == "FermentAll":
            rfc_value, ours = 2, 11
        elif omit and omit.group(1) == "First":
            rfc_value, ours = 2 + int(omit.group(2)), 11 + int(omit.group(2))
        elif omit:
            rfc_value, ours = 11 + int(omit.group(2)), int(omit.group(2))
        else:
            fail("Appendix B: an unknown transform " + name)
        p, s = c_literal(prefix), c_literal(suffix)
        # the RFC's check sequence: prefix, 0, the RFC's value of the transform, suffix, 0
        check += p + b"\0" + bytes([rfc_value]) + s + b"\0"
        transforms.append((p, ours, s))
    if len(check) != int(stated.group(1)) or crc32_of(bytes(check)) != int(stated.group(2), 16):
        fail("Appendix B: the transforms' sequence does not match its stated length and CRC-32")
    return transforms


def string_of(data):
    """A C++ literal of the bytes: printable ASCII as itself (the quote and the
    backslash escaped), any other byte as \\xhh closing a literal of its own"""
    out = '"'
    for b in data:
        if b in (0x22, 0x5C):
            out += "\\" + chr(b)
        elif 0x20 <= b < 0x7F:
            out += chr(b)
        else:
            out += '\\x%02x" "' % b
    return out + '"'


NOTICE_LINES = """//
// The tables are Code Components of an IETF Document (the IETF Trust's
// Legal Provisions Relating to IETF Documents, section 4), used under the
// Revised BSD License:
//
//   Copyright (c) 2016 IETF Trust and the persons identified as authors of
//   the code. All rights reserved.
//
//   Redistribution and use in source and binary forms, with or without
//   modification, is permitted pursuant to, and subject to the license terms
//   contained in, the Revised BSD License set forth in Section 4.c of the
//   IETF Trust's Legal Provisions Relating to IETF Documents
//   (https://trustee.ietf.org/license-info).
//
// The rest of the library is Apache-2.0; the data keeps its own license
// (NOTICE at the root of the tree).
"""

FRAME = """//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
// Data: RFC 7932 (Appendix A, Appendix B, section 7.1), Copyright (c) 2016 IETF Trust and the persons identified as the document authors; BSD-3-Clause, see NOTICE
//------------------------------------------------------------------------------
"""


def header_text(data, ndbits, offsets, transforms):
    out = FRAME
    out += "#pragma once\n\n"
    out += "#include <sgcl/core/detail/api.h>   // SGCL_API\n\n"
    out += "// Generated by tools/gen_brotli_dictionary.py from the text of RFC 7932: the\n"
    out += "// static dictionary (Appendix A), the word transforms (Appendix B) and the\n"
    out += "// lookup tables of the literals' context modes (section 7.1); do not edit.\n"
    out += NOTICE_LINES + "\n"
    out += "#include <cstdint>\n\n"
    out += "namespace sgcl::inline v1::compress::detail {\n"
    out += "    inline constexpr uint32_t BrotliDictionarySize = %d;\n\n" % len(data)
    out += "    // The bits of a word's index within its length (4..24), and where the words of a length begin\n"
    out += "    inline constexpr uint8_t BrotliDictionaryBits[25] = {%s};\n" % ", ".join(str(v) for v in ndbits)
    out += "    inline constexpr uint32_t BrotliDictionaryOffsets[25] = {%s};\n\n" % ", ".join(str(v) for v in offsets[:25])
    out += "    // The dictionary's bytes, eight to a word, the first in the low byte\n"
    out += "    SGCL_API extern uint64_t const BrotliDictionaryWords[%d];   // %s\n\n" % (len(data) // 8, SOURCE_PATH)
    out += "    // A transform: a prefix, an operation on the word (0 identity, 1..9 the last\n"
    out += "    // n bytes left out, 10 the first letter upper-cased, 11 all of them, 12..20\n"
    out += "    // the first n - 11 bytes left out), a suffix\n"
    out += "    struct BrotliTransform {\n"
    out += "        const char* prefix;\n"
    out += "        uint8_t type;\n"
    out += "        const char* suffix;\n"
    out += "    };\n\n"
    out += "    // The literals' context of the two bytes before, by mode (LSB6, MSB6, UTF8,\n"
    out += "    // Signed): BrotliContextLut[512 * mode + p1] | BrotliContextLut[512 * mode + 256 + p2]\n"
    out += "    SGCL_API extern uint8_t const BrotliContextLut[2048];   // %s\n\n" % SOURCE_PATH
    out += "    SGCL_API extern BrotliTransform const BrotliTransforms[%d];   // %s\n" % (len(transforms), SOURCE_PATH)
    out += "}\n"
    return out


def source_text(data, lut, transforms):
    out = FRAME
    out += "// The data of sgcl/compress/detail/brotli_dictionary.h (DESIGN 571: constant data compiled once, in the\n"
    out += "// library), generated by tools/gen_brotli_dictionary.py from the text of RFC 7932; do not edit.\n"
    out += NOTICE_LINES
    out += "#include <sgcl/compress/detail/brotli_dictionary.h>\n\n"
    out += "namespace sgcl::inline v1::compress::detail {\n"
    out += "    constinit uint64_t const BrotliDictionaryWords[%d] = {\n" % (len(data) // 8)
    for w in range(len(data) // 8):
        word = int.from_bytes(data[8 * w:8 * w + 8], "little")
        out += ("        " if w % 6 == 0 else " ") + "0x%016xull," % word + ("\n" if w % 6 == 5 else "")
    out += "\n    };\n\n"
    out += "    constinit uint8_t const BrotliContextLut[2048] = {\n"
    for i, v in enumerate(lut):
        out += ("        " if i % 32 == 0 else " ") + "%d," % v + ("\n" if i % 32 == 31 else "")
    out += "    };\n\n"
    out += "    constinit BrotliTransform const BrotliTransforms[%d] = {\n" % len(transforms)
    for i, (p, t, s) in enumerate(transforms):
        out += "        {%s, %d, %s},   // %d\n" % (string_of(p), t, string_of(s), i)
    out += "    };\n"
    out += "}\n"
    return out


def data_part(text):
    at = text.find("\nnamespace ")
    return text[at + 1:] if at >= 0 else ""


def check_unchanged(path, new_text):
    """The data part of the file already at `path` against the new one"""
    if not os.path.exists(path):
        return
    old = data_part(open(path, encoding="utf-8").read()).splitlines()
    new = data_part(new_text).splitlines()
    for n, (a, b) in enumerate(zip(old, new)):
        if a != b:
            fail("%s: the data differs from the file there, at line %d of its data part:\n  there: %s\n  new:   %s" % (path, n + 1, a[:120], b[:120]))
    if len(old) != len(new):
        fail("%s: the data part has %d lines there, %d new" % (path, len(old), len(new)))


def check_written(source, data, lut, transforms):
    """The written source read back: the words, the table and the transforms"""
    text = open(source, encoding="utf-8").read()
    words = re.findall(r"0x([0-9a-f]{16})ull", text)
    back = b"".join(int(w, 16).to_bytes(8, "little") for w in words)
    if back != data:
        fail(source + ": the words written do not read back as the dictionary")
    table = between(text, "BrotliContextLut[2048] = {", "};")
    if [int(v) for v in re.findall(r"\d+", table)] != lut:
        fail(source + ": the context table written does not read back")
    if len(re.findall(r"^        \{.*\},   // \d+$", text, re.M)) != len(transforms):
        fail(source + ": the transforms written do not read back")


def main(argv):
    args = [a for a in argv[1:] if not a.startswith("--")]
    allow_change = "--allow-data-change" in argv[1:]
    if len(args) != 3:
        sys.stderr.write("usage: gen_brotli_dictionary.py <rfc7932.txt> <brotli_dictionary.h> <brotli_dictionary.cpp> [--allow-data-change]\n")
        return 2
    rfc, header, source = args
    text = open(os.path.expanduser(rfc), encoding="utf-8").read()
    data, ndbits, offsets = read_dictionary(text)
    lut = read_lookup_tables(text)
    transforms = read_transforms(text)
    header_out = header_text(data, ndbits, offsets, transforms)
    source_out = source_text(data, lut, transforms)
    if not allow_change:
        check_unchanged(header, header_out)
        check_unchanged(source, source_out)
    for path, out in ((header, header_out), (source, source_out)):
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(out)
    check_written(source, data, lut, transforms)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
