# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The built-in transforms of txt::transliterator (DESIGN 615): CLDR's
# transform rules (common/transforms/*.xml, UTS #35 Part 2 section 10) of the
# set below and every transform they call, written as the rules' text (the
# comments taken out) with their IDs, their inverses and their aliases; and
# the binary properties of the UCD's PropList.txt, which the rules' sets may
# name. The rules are compiled by the library when a transform is first
# found, not here: the data is CLDR's text, the reading of it the library's.
#
# From the root of the tree (the zip and PropList.txt where
# tools/unicode_tables.py keeps them; this script downloads nothing):
#
#     python3 -I tools/cldr_transforms.py [--ucd DIR]
#
# writes src/txt/detail/cldr_transforms.h and .cpp.
import os
import re
import sys
import xml.etree.ElementTree as ET
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import unicode_version   # the tree's Unicode version, one place (only its files are read here)

CLDR = "46.0"
UCD = unicode_version.UCD
if "--ucd" in sys.argv:
    UCD = sys.argv[sys.argv.index("--ucd") + 1]
ZIP = os.path.join(UCD, f"cldr-common-{CLDR}.zip")
PROPLIST = os.path.join(UCD, "PropList.txt")
for f in (ZIP, PROPLIST):
    if not os.path.exists(f):
        sys.exit(f"{f} is missing (this script downloads nothing)")

# The set: every script's transform to Latin that Any-Latin composes, their
# inverses where CLDR defines them, Latin-ASCII, the accents and the
# publishing characters (the sketch 1c-g2-text.md, accepted 2026-10-18)
ENTRIES = [
    "Cyrillic-Latin", "Greek-Latin", "Armenian-Latin", "Georgian-Latin", "Hebrew-Latin", "Arabic-Latin",
    "Syriac-Latin", "Thaana-Latin", "Bengali-Latin", "Devanagari-Latin", "Gujarati-Latin", "Gurmukhi-Latin",
    "Kannada-Latin", "Malayalam-Latin", "Oriya-Latin", "Tamil-Latin", "Telugu-Latin", "Thai-Latin",
    "Hangul-Latin", "Hiragana-Latin", "Katakana-Latin", "Ethiopic-Latin/Williamson", "Han-Latin",
    "Latin-Cyrillic", "Latin-Greek", "Latin-Armenian", "Latin-Georgian", "Latin-Hebrew", "Latin-Arabic",
    "Latin-Syriac", "Latin-Thaana", "Latin-Bengali", "Latin-Devanagari", "Latin-Gujarati", "Latin-Gurmukhi",
    "Latin-Kannada", "Latin-Malayalam", "Latin-Oriya", "Latin-Tamil", "Latin-Telugu", "Latin-Thai",
    "Latin-Hangul", "Latin-Hiragana", "Latin-Katakana", "Latin-Ethiopic/Williamson", "Latin-ASCII",
    "Any-Accents", "Accents-Any", "Any-Publishing", "Publishing-Any", "Hiragana-Katakana", "Katakana-Hiragana",
    "Fullwidth-Halfwidth", "Halfwidth-Fullwidth",
]

# What the library does itself (its own steps, not CLDR's rules)
ENGINE = {"nfd", "nfc", "nfkd", "nfkc", "any-nfd", "any-nfc", "any-nfkd", "any-nfkc", "lower", "upper",
          "title", "any-lower", "any-upper", "any-title", "null", "any-null", "remove", "any-remove",
          "any-breakinternal", "any-latin", "latin"}

zf = zipfile.ZipFile(ZIP)

def first_word(s):
    return s.split()[0] if s and s.split() else None

def strip_comments(rules):
    """The rules without their comments: # outside a quote, an escape and a set"""
    out = []
    for line in rules.split("\n"):
        kept = []
        quote = False
        depth = 0
        i = 0
        while i < len(line):
            c = line[i]
            if c == "\\" and not quote:
                kept.append(line[i:i + 2])
                i += 2
                continue
            if c == "'":
                quote = not quote
            elif not quote and c == "[":
                depth += 1
            elif not quote and c == "]" and depth > 0:
                depth -= 1
            elif c == "#" and not quote and depth == 0:
                break
            kept.append(c)
            i += 1
        text = "".join(kept).strip()
        if text:
            out.append(text)
    return "\n".join(out)

# every transform of the zip: its forward and backward names, its rules
transforms = []    # (forward ids, backward ids, both, rules)
for name in sorted(zf.namelist()):
    if not name.startswith("common/transforms/") or not name.endswith(".xml"):
        continue
    root = ET.fromstring(zf.read(name))
    for t in root.iter("transform"):
        src, tgt, var = t.get("source"), t.get("target"), t.get("variant")
        base = f"{src}-{tgt}" + (f"/{var}" if var else "")
        back = f"{tgt}-{src}" + (f"/{var}" if var else "")
        forward = [w for w in (t.get("alias") or "").split()]
        backward = [w for w in (t.get("backwardAlias") or "").split()]
        if base not in forward:
            forward.insert(0, base)
        both = t.get("direction") == "both"
        if both and back not in backward:
            backward.insert(0, back)
        rules = "\n".join(r.text or "" for r in t.iter("tRule"))
        transforms.append((forward, backward if both else [], both, strip_comments(rules)))

def lookup(id_):
    low = id_.lower()
    for k, (fw, bw, both, rules) in enumerate(transforms):
        if any(w.lower() == low for w in fw):
            return k, True
        if any(w.lower() == low for w in bw):
            return k, False
    return None, None

ID_RE = re.compile(r"::\s*(?:\[[^;]*?\]\s*)?([A-Za-z][A-Za-z0-9_/-]*)?\s*(?:\(\s*([A-Za-z][A-Za-z0-9_/-]*)?\s*\))?\s*;")

def calls(rules):
    """The IDs a rule text calls, both ways"""
    out = []
    for m in ID_RE.finditer(rules):
        for g in (m.group(1), m.group(2)):
            if g:
                out.append(g)
    return out

wanted = []
seen = set()
work = list(ENTRIES)
while work:
    id_ = work.pop(0)
    if id_.lower() in ENGINE:
        continue
    k, _ = lookup(id_)
    if k is None:
        sys.exit(f"{id_}: no transform of CLDR {CLDR} has that name")
    if k in seen:
        continue
    seen.add(k)
    wanted.append(k)
    work.extend(calls(transforms[k][3]))

def cpp_string(s):
    """A C++ string literal of UTF-8 text, cut in pieces of at most 4000 bytes"""
    b = s.encode("utf-8")
    pieces = []
    cur = ""
    n = 0
    for ch in s:
        if ch == "\\":
            e = "\\\\"
        elif ch == '"':
            e = '\\"'
        elif ch == "\n":
            e = "\\n"
        elif ch == "?":
            e = "\\?"   # no trigraph
        else:
            e = ch
        cur += e
        n += len(e.encode("utf-8"))
        if n > 4000:
            pieces.append(cur)
            cur = ""
            n = 0
    pieces.append(cur)
    return "\n        ".join(f'"{p}"' for p in pieces)

# PropList.txt's binary properties
props = {}
for line in open(PROPLIST, encoding="utf-8"):
    line = line.split("#")[0].strip()
    if not line:
        continue
    cps, name = (x.strip() for x in line.split(";"))
    lo, _, hi = cps.partition("..")
    props.setdefault(name, []).append((int(lo, 16), int(hi or lo, 16)))

HEAD = f"""//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
// Data: Unicode CLDR {CLDR} (common/transforms) and the UCD {unicode_version.VERSION} (PropList.txt), Copyright Unicode, Inc.; Unicode-3.0, see NOTICE
//------------------------------------------------------------------------------
"""

with open(os.path.join("src", "txt", "detail", "cldr_transforms.h"), "w", encoding="utf-8") as h:
    h.write(HEAD)
    h.write("""#pragma once

// Written by tools/cldr_transforms.py: do not edit. The built-in transforms
// of txt::transliterator (CLDR's rules, as their text) and the binary
// properties of PropList.txt their sets may name; in an object file of
// their own, linked into a program that uses a transliterator
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::txt::detail {
    struct CldrTransform {
        const char* forward;     // its names one way, parted by spaces (the first its ID)
        const char* backward;    // its names the other way; empty where it has none
        const char* rules;       // the rules, comments taken out
    };

    extern const CldrTransform CldrTransforms[];
    extern const size_t CldrTransformCount;

    struct UcdBinaryProperty {
        const char* name;
        const uint32_t* ranges;  // first, last, first, last …
        size_t count;            // of ranges
    };

    extern const UcdBinaryProperty UcdBinaryProperties[];
    extern const size_t UcdBinaryPropertyCount;
}
""")

with open(os.path.join("src", "txt", "detail", "cldr_transforms.cpp"), "w", encoding="utf-8") as c:
    c.write(HEAD)
    c.write('// Written by tools/cldr_transforms.py: do not edit.\n#include <src/txt/detail/cldr_transforms.h>\n\n')
    c.write("namespace sgcl::inline v1::txt::detail {\n")
    for name in sorted(props):
        flat = ", ".join(f"0x{lo:X}, 0x{hi:X}" for lo, hi in props[name])
        c.write(f"    static const uint32_t Prop_{name}[] = {{{flat}}};\n")
    c.write("\n    const UcdBinaryProperty UcdBinaryProperties[] = {\n")
    for name in sorted(props):
        c.write(f'        {{"{name}", Prop_{name}, {len(props[name])}}},\n')
    c.write("    };\n\n")
    c.write(f"    const size_t UcdBinaryPropertyCount = {len(props)};\n\n")
    c.write("    const CldrTransform CldrTransforms[] = {\n")
    for k in wanted:
        fw, bw, both, rules = transforms[k]
        c.write(f'        {{"{" ".join(fw)}", "{" ".join(bw)}",\n        {cpp_string(rules)}}},\n')
    c.write("    };\n\n")
    c.write(f"    const size_t CldrTransformCount = {len(wanted)};\n")
    c.write("}\n")

total = sum(len(transforms[k][3].encode()) for k in wanted)
print(f"{len(wanted)} transforms, {total} bytes of rules; {len(props)} binary properties", file=sys.stderr)
