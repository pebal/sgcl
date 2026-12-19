#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The single byte tables of txt at two states of the tree, compared over the whole domain (DESIGN 1180).

The tables are those tools/unicode_tables.py writes into
sgcl/txt/detail/encoding_tables.h and src/txt/detail/encoding_tables.cpp: for
each single byte encoding the code point of every byte (U+FFFD where the byte
is nothing) and the encoder's table, a code point and its byte in each slot.
This script reads both files at a commit of the repository (git show) and at
another commit or in the work tree, and compares, encoding by encoding:

  - every one of the 256 bytes: the code point the old table decodes it to
    against the new one's;
  - every code point either encoder writes (the slots of both tables; a code
    point under 0x80 is its own byte in both): the old byte against the new.

It prints every difference, one a line, then the count of each kind:

  decode  <encoding> 0x<byte>  <old> -> <new>  <kind>
  encode  <encoding> U+<code point>  <old byte> -> <new byte>  <kind>

a byte nothing (undefined) or a code point not written being "none". The
kinds of a decoded byte: undefined -> C1 control, undefined -> private use,
undefined -> character, character -> undefined, another code point. The
kinds of a written code point: best-fit (either encoder writes it to a byte
that does not decode to it), written, no longer written, another byte (the
mirror of a decoded byte's difference: the code point is written where it is
read).

    python3 -I tools/single_byte_tables_diff.py [--old REV] [--new REV]

--old is the commit of the old tables (HEAD when omitted), --new the commit
of the new ones (the work tree when omitted). Run from the root of the
repository. Exit status 0 when the two states have the same tables, 1 when
they differ, 2 on bad arguments or a file it cannot read or parse.
"""
import argparse
import re
import subprocess
import sys
import unicodedata

HEADER = "sgcl/txt/detail/encoding_tables.h"
SOURCE = "src/txt/detail/encoding_tables.cpp"


def read(path, rev):
    # the file at a commit, or in the work tree when rev is None
    if rev is None:
        with open(path, encoding="utf-8") as f:
            return f.read()
    r = subprocess.run(["git", "show", f"{rev}:{path}"], capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"single_byte_tables_diff: {rev}:{path}: {r.stderr.strip()}")
    return r.stdout


def array(text, name):
    m = re.search(r"\b%s\[\] = \{(.*?)\};" % re.escape(name), text, re.S)
    if not m:
        print(f"single_byte_tables_diff: no array {name}", file=sys.stderr)
        sys.exit(2)
    values = [int(v, 16) for v in re.findall(r"0x[0-9A-Fa-f]+", m.group(1))]
    if len(values) != 256:
        print(f"single_byte_tables_diff: {name} has {len(values)} values, not 256", file=sys.stderr)
        sys.exit(2)
    return values


def tables(rev):
    # {enumerator: (preferred name, decode[256], {code point: byte})}, in the
    # order of the header's declarations
    header, source = read(HEADER, rev), read(SOURCE, rev)
    found = re.findall(r"// ([\w-]+)[^\n]*\n\s*SGCL_API extern char16_t const (\w+)_to\[256\];", header)
    if not found:
        print(f"single_byte_tables_diff: no table declared in {HEADER} at {rev or 'the work tree'}", file=sys.stderr)
        sys.exit(2)
    out = {}
    for preferred, name in found:
        decode = array(source, name + "_to")
        keys, values = array(source, name + "_keys"), array(source, name + "_bytes")
        encode = {c: b for c, b in zip(keys, values) if c}
        out[name] = (preferred, decode, encode)
    return out


def point(c):
    return "none" if c is None else f"U+{c:04X}"


def byte(b):
    return "none" if b is None else f"0x{b:02X}"


def decode_kind(old, new):
    if old == 0xFFFD:
        if 0x80 <= new <= 0x9F:
            return "undefined -> C1 control"
        if unicodedata.category(chr(new)) == "Co":
            return "undefined -> private use"
        return "undefined -> character"
    if new == 0xFFFD:
        return "character -> undefined"
    return "another code point"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--old", default="HEAD")
    ap.add_argument("--new", default=None)
    args = ap.parse_args()
    old, new = tables(args.old), tables(args.new)
    if set(old) != set(new):
        print(f"single_byte_tables_diff: the encodings differ: {sorted(set(old) ^ set(new))}", file=sys.stderr)
        return 2
    counts, lines = {}, []

    def count(kind, enc):
        counts.setdefault(kind, {}).setdefault(enc, 0)
        counts[kind][enc] += 1

    for name in new:
        preferred, dec_new, enc_new = new[name]
        _, dec_old, enc_old = old[name]
        for b in range(256):
            if dec_old[b] != dec_new[b]:
                kind = decode_kind(dec_old[b], dec_new[b])
                lines.append(f"decode  {preferred} {byte(b)}  "
                             f"{'none' if dec_old[b] == 0xFFFD else point(dec_old[b])} -> "
                             f"{'none' if dec_new[b] == 0xFFFD else point(dec_new[b])}  {kind}")
                count(kind, preferred)
        for c in sorted(set(enc_old) | set(enc_new)):
            bo, bn = enc_old.get(c), enc_new.get(c)
            if bo == bn:
                continue
            if (bo is not None and dec_old[bo] != c) or (bn is not None and dec_new[bn] != c):
                kind = "best-fit"
            elif bo is None:
                kind = "written"
            elif bn is None:
                kind = "no longer written"
            else:
                kind = "another byte"
            lines.append(f"encode  {preferred} {point(c)}  {byte(bo)} -> {byte(bn)}  {kind}")
            count(kind, preferred)
    for line in lines:
        print(line)
    print(f"# {args.old} against {args.new or 'the work tree'}: {len(lines)} differences")
    for kind in sorted(counts):
        per = counts[kind]
        print(f"#   {kind}: {sum(per.values())} ("
              + ", ".join(f"{e} {n}" for e, n in sorted(per.items())) + ")")
    return 1 if lines else 0


if __name__ == "__main__":
    sys.exit(main())
