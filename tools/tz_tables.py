#!/usr/bin/env python3
# Generates the tz database built into a program (sgcl/time/tzdata.h, Go's
# time/tzdata) and the map of Windows' zone ids to the database's names (CLDR
# windowsZones). Run from the root of the repository:
#
#   python3 tools/tz_tables.py
#
#   sgcl/time/detail/tzdata_tables.h   every zone of the database: its local
#                                       time types, its transitions until the
#                                       footer's rule takes over, the rule
#   src/time/detail/windows_zones.h    Windows' zone ids, as the registry
#                                       names them, to the database's names
#
# The tables are the compiled library's (DESIGN 570/571): declared in the
# headers, defined in src/time/detail/tzdata_tables.cpp (tools/table_split.py,
# the "data" form) and src/time/detail/windows_zones.cpp (with the lookup).
#
# Sources, nothing downloaded: the TZif files of the system's database
# (/usr/share/zoneinfo; its +VERSION and tzdata.zi name the release and the
# links), and supplemental/windowsZones.xml of cldr-common-<CLDR>.zip in
# .ucd/<Unicode version>/ (the file tools/cldr_tables.py reads).
#
# A zone is kept as what tzcode's zic writes in its "slim" form (RFC 9636
# section 6): the transitions of the 64-bit block up to the last one the
# footer's POSIX TZ string does not give by itself, the rest left to the
# rule, which zone.h expands as it does for a file. The times are written as
# differences, each a run of 6-bit digits; the abbreviations and the footers
# are tables of their own, shared. A zone that is a link of another (the
# database's Link lines, or the same bytes) is the other's record under its
# own name.
import hashlib
import os
import re
import struct
import sys
import xml.etree.ElementTree as ET
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import table_split
import unicode_version   # the tree's Unicode version, one place (only its files are read here)

ZONEINFO = "/usr/share/zoneinfo"
CLDR = "46.0"
ZIP = os.path.join(unicode_version.UCD, f"cldr-common-{CLDR}.zip")
HEADER = """//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once
"""

def head(data):
    # HEADER with the line naming the third-party data a file carries: its
    # source, its holder and its licence, whose text NOTICE has
    rule = HEADER.split("\n")[0] + "\n#pragma once"
    return HEADER.replace(rule, f"// Data: {data}\n{rule}", 1)

CLDR_DATA = f"Unicode CLDR {CLDR}, Copyright Unicode, Inc.; Unicode-3.0, see NOTICE"
DIGITS = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_"

#------------------------------------------------------------------------------
# TZif
#------------------------------------------------------------------------------
def read_tzif(data):
    def header(at):
        assert data[at:at + 4] == b"TZif", "not TZif"
        version = data[at + 4]
        counts = struct.unpack(">6I", data[at + 20:at + 44])
        return version, counts

    version, (isut, isstd, leap, timecnt, typecnt, charcnt) = header(0)
    assert version >= ord("2"), "a file of version 1"
    at = 44 + timecnt * 5 + typecnt * 6 + charcnt + leap * 8 + isstd + isut
    version, (isut, isstd, leap, timecnt, typecnt, charcnt) = header(at)
    at += 44
    times = list(struct.unpack(f">{timecnt}q", data[at:at + 8 * timecnt]))
    at += 8 * timecnt
    idx = list(data[at:at + timecnt])
    at += timecnt
    types = []
    for k in range(typecnt):
        off, dst, ai = struct.unpack(">iBB", data[at + 6 * k:at + 6 * k + 6])
        types.append([off, dst, ai])
    at += 6 * typecnt
    chars = data[at:at + charcnt]
    at += charcnt
    assert leap == 0, "leap seconds"
    at += isstd + isut
    footer = data[at:].decode("ascii")
    assert footer.startswith("\n") and footer.endswith("\n")
    footer = footer[1:-1]
    for t in types:
        end = chars.index(b"\0", t[2])
        t[2] = chars[t[2]:end].decode("ascii")
    return times, idx, [tuple(t) for t in types], footer

#------------------------------------------------------------------------------
# POSIX TZ strings, to tell which transitions the footer gives by itself
#------------------------------------------------------------------------------
def parse_posix(s):
    i = 0

    def name():
        nonlocal i
        if s[i] == "<":
            j = s.index(">", i)
            n = s[i + 1:j]
            i = j + 1
            return n
        j = i
        while i < len(s) and s[i].isalpha():
            i += 1
        return s[j:i]

    def offset():
        nonlocal i
        m = re.match(r"([+-]?)(\d+)(?::(\d+))?(?::(\d+))?", s[i:])
        i += m.end()
        v = int(m.group(2)) * 3600 + int(m.group(3) or 0) * 60 + int(m.group(4) or 0)
        return -v if m.group(1) == "-" else v

    def date():
        nonlocal i
        m = re.match(r"M(\d+)\.(\d+)\.(\d+)|J(\d+)|(\d+)", s[i:])
        i += m.end()
        if m.group(1):
            d = ("M", int(m.group(1)), int(m.group(2)), int(m.group(3)))
        elif m.group(4):
            d = ("J", int(m.group(4)))
        else:
            d = ("n", int(m.group(5)))
        t = 7200
        if i < len(s) and s[i] == "/":
            i += 1
            t = offset()
        return d, t

    std = name()
    std_off = -offset()
    if i == len(s):
        return {"std": std, "std_off": std_off, "dst": None}
    dst = name()
    dst_off = std_off + 3600
    if i < len(s) and s[i] != ",":
        dst_off = -offset()
    assert s[i] == ","
    i += 1
    start = date()
    assert s[i] == ","
    i += 1
    end = date()
    assert i == len(s)
    return {"std": std, "std_off": std_off, "dst": dst, "dst_off": dst_off, "start": start, "end": end}

def days_from_civil(y, m, d):
    y -= m <= 2
    era = (y if y >= 0 else y - 399) // 400
    yoe = y - era * 400
    doy = (153 * (m + (-3 if m > 2 else 9)) + 2) // 5 + d - 1
    doe = yoe * 365 + yoe // 4 - yoe // 100 + doy
    return era * 146097 + doe - 719468

def leap(y):
    return y % 4 == 0 and (y % 100 != 0 or y % 400 == 0)

def rule_day(y, d):
    if d[0] == "J":
        n = d[1]
        day = n - 1 + (1 if leap(y) and n >= 60 else 0)
        return days_from_civil(y, 1, 1) + day
    if d[0] == "n":
        return days_from_civil(y, 1, 1) + d[1]
    _, m, w, wd = d
    first = days_from_civil(y, m, 1)
    dow = (first + 4) % 7          # 1970-01-01 a Thursday
    day = first + (wd - dow) % 7 + (w - 1) * 7
    ndays = [31, 29 if leap(y) else 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31][m - 1]
    while day >= first + ndays:
        day -= 7
    return day

def rule_changes(r, y):
    # the instants of the year's two changes: (start of DST, end of DST)
    (sd, st), (ed, et) = r["start"], r["end"]
    start = rule_day(y, sd) * 86400 + st - r["std_off"]
    end = rule_day(y, ed) * 86400 + et - r["dst_off"]
    return start, end

def rule_type_at(r, t):
    # (offset, dst, abbreviation) the rule gives at t
    if r["dst"] is None:
        return (r["std_off"], 0, r["std"])
    y = 1970 + t // 31556952
    best, dst = None, False
    for k in (y - 1, y, y + 1):
        s, e = rule_changes(r, k)
        for at, on in sorted([(s, True), (e, False)]):
            if at <= t and (best is None or at >= best):
                best, dst = at, on
    if dst:
        return (r["dst_off"], 1, r["dst"])
    return (r["std_off"], 0, r["std"])

def slim(times, idx, types, footer):
    # The shortest prefix of the transitions after whose last one the rule
    # gives every later transition and nothing else: cut at k (keep
    # times[:k+1]) when every transition after k is the rule's type at it
    # and between them the rule changes nothing
    if not footer or not times:
        return len(times)
    r = parse_posix(footer)
    n = len(times)
    for k in range(n):
        if all(rule_type_at(r, times[j]) == types[idx[j]] for j in range(k, n)):
            # and the rule has no change of its own between times[k] and the
            # end of the table that the table does not have: every change of
            # the rule in (times[k], times[-1]] is one of the table's
            if r["dst"] is not None:
                listed = set(times[k:])
                y0 = 1970 + times[k] // 31556952 - 1
                y1 = 1970 + times[-1] // 31556952 + 1
                ok = True
                for y in range(y0, y1 + 1):
                    for at in rule_changes(r, y):
                        if times[k] < at <= times[-1] and at not in listed:
                            if rule_type_at(r, at) != rule_type_at(r, at - 1):
                                ok = False
                if not ok:
                    continue
            return k + 1
    return n

#------------------------------------------------------------------------------
# the digits
#------------------------------------------------------------------------------
def varint(v):
    out = ""
    while True:
        g = v & 31
        v >>= 5
        if v:
            out += DIGITS[g | 32]
        else:
            out += DIGITS[g]
            return out

def zigzag(v):
    return v * 2 if v >= 0 else -v * 2 - 1

def cxx_string(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'

def chunked(text, width=100):
    return [text[i:i + width] for i in range(0, len(text), width)] or [""]

#------------------------------------------------------------------------------
# the database
#------------------------------------------------------------------------------
def database():
    version = open(os.path.join(ZONEINFO, "+VERSION")).read().strip()
    links = {}
    for line in open(os.path.join(ZONEINFO, "tzdata.zi")):
        p = line.split()
        if p and p[0] == "L":
            links[p[2]] = p[1]
    names = []
    for root, dirs, files in os.walk(ZONEINFO):
        dirs[:] = [d for d in dirs if d not in ("posix", "right")]
        for f in files:
            path = os.path.join(root, f)
            rel = os.path.relpath(path, ZONEINFO)
            if f in ("posixrules", "localtime") or rel.startswith("+"):
                continue
            with open(path, "rb") as fh:
                if fh.read(4) != b"TZif":
                    continue
            names.append(rel)
    names.sort()
    abbrs, footers = [], []
    def index_of(table, s):
        if s not in table:
            table.append(s)
        return table.index(s)

    records, record_of, by_bytes = [], {}, {}
    for n in names:
        data = open(os.path.join(ZONEINFO, n), "rb").read()
        key = hashlib.sha256(data).digest()
        if key in by_bytes:
            record_of[n] = by_bytes[key]
            continue
        times, idx, types, footer = read_tzif(data)
        keep = slim(times, idx, types, footer)
        times, idx = times[:keep], idx[:keep]
        # the types still used, type 0 first
        used = [0] + [i for i in dict.fromkeys(idx) if i != 0]
        remap = {old: new for new, old in enumerate(used)}
        text = varint(len(used))
        for old in used:
            off, dst, ab = types[old]
            text += varint(zigzag(off) * 2 + dst) + varint(index_of(abbrs, ab))
        text += varint(len(times))
        prev = None
        for t, i in zip(times, idx):
            if prev is None:
                text += varint(zigzag(t) * len(used) + remap[i])
            else:
                text += varint((t - prev) * len(used) + remap[i])
            prev = t
        # the footer's index in Footers, whose entry 0 is none
        text += varint(index_of(footers, footer) + 1 if footer else 0)
        record_of[n] = len(records)
        by_bytes[key] = len(records)
        records.append(text)
    return version, names, record_of, records, abbrs, footers

def write_tzdata():
    version, names, record_of, records, abbrs, footers = database()
    # entry 0 of the footers is the empty one
    out = [head(f"the tz database {version} (IANA's tzdata), public domain, see NOTICE"), "", "#include <cstdint>", ""]
    out.append(f"// The tz database {version}, read from the TZif files of the system's copy of it")
    out.append("// by tools/tz_tables.py: do not edit. Every zone a record of 6-bit digits")
    out.append("// (sgcl/time/tzdata.h reads them): the local time types, the transitions up")
    out.append("// to where the footer's POSIX TZ string takes over, the footer's index.")
    out.append("namespace sgcl::inline v1::time::detail::tzdata {")
    out.append(f"    inline constexpr const char Version[] = {cxx_string(version)};")
    out.append("")
    out.append("    inline constexpr const char* Abbreviations[] = {")
    for a in abbrs:
        out.append(f"        {cxx_string(a)},")
    out.append("    };")
    out.append("")
    out.append("    inline constexpr const char* Footers[] = {")
    out.append('        "",')
    for f in footers:
        out.append(f"        {cxx_string(f)},")
    out.append("    };")
    out.append("")
    out.append("    inline constexpr const char* Records[] = {")
    for r in records:
        parts = chunked(r)
        out.append("        " + "\n        ".join(cxx_string(p) for p in parts) + ",")
    out.append("    };")
    out.append("")
    out.append("    struct Name {")
    out.append("        const char* name;")
    out.append("        uint16_t record;")
    out.append("    };")
    out.append("")
    out.append("    // sorted by name, as strcmp orders them")
    out.append("    inline constexpr Name Names[] = {")
    for n in sorted(names, key=lambda s: s.encode()):
        out.append(f"        {{{cxx_string(n)}, {record_of[n]}}},")
    out.append("    };")
    out.append("}")
    text = "\n".join(out) + "\n"
    table_split.write("sgcl/time/detail/tzdata_tables.h", text)
    raw = sum(len(r) for r in records)
    print(f"tzdata {version}: {len(names)} names, {len(records)} records, {raw} digits of records, "
          f"{len(abbrs)} abbreviations, {len(footers)} footers, header {len(text)} bytes")

def write_windows():
    zf = zipfile.ZipFile(ZIP)
    root = ET.fromstring(zf.read("common/supplemental/windowsZones.xml"))
    rows = {}
    for m in root.iter("mapZone"):
        if m.get("territory") == "001":
            rows[m.get("other")] = m.get("type").split()[0]
    out = [head(CLDR_DATA), "", "#include <cstddef>", "#include <cstring>", "#include <string_view>", ""]
    out.append(f"// Windows' time zone ids (the key names of the registry's Time Zones, what")
    out.append(f"// GetDynamicTimeZoneInformation gives as TimeZoneKeyName) to the tz database's")
    out.append(f"// names, the zone of each id's territory 001: CLDR {CLDR}'s windowsZones.xml, by")
    out.append("// tools/tz_tables.py: do not edit.")
    out.append("namespace sgcl::inline v1::time::detail {")
    out.append("    struct WindowsZone {")
    out.append("        const char* windows;")
    out.append("        const char* iana;")
    out.append("    };")
    out.append("")
    out.append("    // sorted by the Windows id, as strcmp orders them")
    out.append(f"    SGCL_API extern WindowsZone const WindowsZones[{len(rows)}];   // src/time/detail/windows_zones.cpp")
    out.append("")
    out.append("    // The database's name of a Windows zone id, or an empty view")
    out.append("    SGCL_API std::string_view iana_of_windows(std::string_view id) noexcept;")
    out.append("}")
    text = "\n".join(out) + "\n"
    text = text.replace("#pragma once\n\n", '#pragma once\n\n#include <sgcl/core/detail/api.h>   // SGCL_API\n', 1)
    src = [head(CLDR_DATA).replace("#pragma once\n", "").rstrip("\n"),
           "// The bodies of src/time/detail/windows_zones.h (DESIGN 570: the compiled library; tools/move_bodies.py)",
           '#include <src/time/detail/windows_zones.h>', "",
           "#include <cstddef>", "#include <string_view>", "",
           "namespace sgcl::inline v1::time::detail {",
           "    std::string_view iana_of_windows(std::string_view id) noexcept {",
           "        size_t lo = 0, hi = sizeof(WindowsZones) / sizeof(WindowsZones[0]);",
           "        while (lo < hi) {",
           "            size_t mid = (lo + hi) / 2;",
           "            std::string_view w(WindowsZones[mid].windows);",
           "            if (w < id) {",
           "                lo = mid + 1;",
           "            } else if (id < w) {",
           "                hi = mid;",
           "            } else {",
           "                return WindowsZones[mid].iana;",
           "            }",
           "        }",
           "        return {};",
           "    }",
           "}", "",
           "namespace sgcl::inline v1::time::detail {",
           f"    constinit WindowsZone const WindowsZones[{len(rows)}] = {{"]
    for k in sorted(rows, key=lambda s: s.encode()):
        src.append(f"        {{{cxx_string(k)}, {cxx_string(rows[k])}}},")
    src += ["    };", "}"]
    table_split.write_text("src/time/detail/windows_zones.h", text)
    table_split.write_text("src/time/detail/windows_zones.cpp", "\n".join(src) + "\n")
    print(f"windowsZones: {len(rows)} ids, header {len(text)} bytes")

if __name__ == "__main__":
    write_tzdata()
    write_windows()
