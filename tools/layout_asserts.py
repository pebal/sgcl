#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The frozen layout of the types the programs and the library share (DESIGN
571, point 3): static_asserts of sizeof, alignof and the offsets of the
fields, written into the headers from the compiler's own record layouts
(clang -Xclang -fdump-record-layouts), for Apple's arm64 (a cache line of
128 bytes) and for x86-64 (64 bytes: every other platform's numbers), never
from the code itself. A change of layout fails to compile until this is run
again, which is the decision to change the ABI (a new inline namespace).

    python3 -I tools/layout_asserts.py <root> [--check] [--cxx CXX] [--cxx-flags FLAGS] [module...]

--check writes nothing: it names every header whose asserts are out of date
(and the lines that differ) and exits 1 when there is one. Modules named:
only their tables (all modules otherwise). --cxx is the compiler (default
$CXX, else clang++ from PATH), a clang, which dumps both targets with -arch;
--cxx-flags are flags it is called with, one string as CMAKE_CXX_FLAGS is
(the ctest layout_asserts_check passes the build's compiler and flags, so the
layouts are those of the standard library the build compiles against: the
system's libc++ under tools/brew_clang.cmake, DESIGN 750).

The types come from the modules' tables, tools/move_bodies.d/<module>.py
(each module's package edits its own file):
  LAYOUT_STATES   (header, the type as the layout dump names it, its name in
                  the header): the asserts inside the class (its private
                  fields too), in a static member function _abi_layout() the
                  compiler checks and never emits
  LAYOUT_HANDLES  (header, the type spelled in namespace sgcl: one
                  instantiation of a template, or a class): sizeof and
                  alignof at the end of the header; (header, the type,
                  "fields"): the offsets of its fields too, in the list's order
  LAYOUT_STRUCTS  (header, the type spelled in namespace sgcl): sizeof,
                  alignof and the offsets of its fields at the end of the
                  header (a detail struct whose fields the inline code reads)
  LAYOUT_LIBCPP   the names of the three lists above whose layout holds a std
                  type by value that the standard libraries lay out otherwise
                  (a std::variant): the numbers are libc++'s, under which they
                  are measured, so their asserts stand under _LIBCPP_VERSION.
                  Under libstdc++ or MSVC's library nothing asserts them: a
                  program there is held to the library's layout by being
                  built against the same standard library, as any C++ library
                  asks. A type missing from this list fails the check of the
                  headers with GCC (tools/gcc_check.py)
The probe includes each module's umbrella header (sgcl/<module>.h) and every
header the tables name. Fields that are references, bit-fields or platform
types (a mutex) are not asserted; a type holding a platform type asserts
nothing past it.
"""
import argparse, difflib, os, re, shlex, subprocess, sys

PLATFORM_TYPES = re.compile(r"std::(mutex|condition_variable|thread|recursive_mutex|shared_mutex|function)\b")
BEGIN = "// ABI layout (tools/layout_asserts.py, DESIGN 571): generated"
END = "// ABI layout end"
# the end-of-header block, also as an earlier script marked it
BLOCK = re.compile(r"\n// ABI layout \([^)\n]*\): generated\n.*?// " + re.escape(END[3:]) + r"\n", re.S)
CLASS_BLOCK = re.compile(r"[ \t]*" + re.escape(BEGIN) + r"\n.*?" + re.escape(END) + r"\n", re.S)

def load_tables(root, only=()):
    """{module: {"LAYOUT_STATES": [...], "LAYOUT_HANDLES": [...], "LAYOUT_STRUCTS": [...]}}"""
    here = os.path.join(root, "tools", "move_bodies.d")
    out = {}
    for f in sorted(os.listdir(here)):
        if not f.endswith(".py") or (only and f[:-3] not in only):
            continue
        tables = {}
        exec(compile(open(os.path.join(here, f)).read(), os.path.join(here, f), "exec"), tables)
        mod = {k: list(tables.get(k, ())) for k in ("LAYOUT_STATES", "LAYOUT_HANDLES", "LAYOUT_STRUCTS", "LAYOUT_LIBCPP")}
        if any(mod.values()):
            out[f[:-3]] = mod
    return out

def dump(cxx, root, arch, modules, states, spelled):
    # the umbrellas, then every header a table names (an umbrella that
    # leaves some of its module's headers out: net's dkim.h, arc.h, ...)
    headers = sorted({s[0] for s in states} | {h[0] for h in spelled})
    probe = "".join(f'#include <sgcl/{m}.h>\n' for m in modules) + "".join(f'#include <{h}>\n' for h in headers)
    probe += "#include <cstddef>\nnamespace probe {\nusing namespace sgcl;\n"
    for k, (_, full, _) in enumerate(states):
        probe += f"inline constexpr size_t s_{k} = sizeof({full});\n"
    for k, (_, inst, *_) in enumerate(spelled):
        probe += f"inline constexpr size_t h_{k} = sizeof(sgcl::{inst});\n"
    probe += "}\n"
    r = subprocess.run([*cxx, "-std=gnu++20", "-arch", arch, "-I" + root, "-fsyntax-only", "-ferror-limit=0", "-Xclang",
                        "-fdump-record-layouts", "-x", "c++", "-"], input=probe, capture_output=True, text=True)
    # the asserts of a changed layout fail: the dump is complete all the same
    errors = [l for l in r.stderr.split("\n") if re.search(r"\berror:", l)]
    if r.returncode and (not errors or any("static assertion failed" not in l for l in errors)):
        sys.exit(r.stderr[:3000])
    layouts = {}
    for block in r.stdout.split("*** Dumping AST Record Layout")[1:]:
        lines = [l for l in block.split("\n") if "|" in l]
        if not lines:
            continue
        head = re.match(r"\s*0 \| (?:class|struct|union) (.+)$", lines[0])
        if not head:
            continue
        name = head.group(1).replace("sgcl::v1::", "sgcl::")
        fields, size, align = [], None, None
        for l in lines[1:]:
            mm = re.match(r"\s*(\d+)(?::(\d+)-(\d+))? \|( +)(.*)$", l)
            if mm:
                if len(mm.group(4)) != 3:
                    continue   # a field of a field
                text = mm.group(5)
                if mm.group(2) is not None:
                    fields.append((None, text))   # a bit-field: not asserted, nor what follows
                    continue
                if "(base)" in text or "(primary base)" in text or "vtable pointer" in text or "(empty)" in text:
                    continue
                fm = re.match(r"(.*?)\s*([A-Za-z_]\w*)$", text)
                fields.append((int(mm.group(1)), text) if fm else (None, text))
                continue
            sm = re.search(r"\[sizeof=(\d+), dsize=\d+, align=(\d+)", l)
            if sm:
                size, align = int(sm.group(1)), int(sm.group(2))
        if name not in layouts:
            layouts[name] = (size, align, fields)
    return layouts

def field_name(text):
    return re.match(r"(.*?)\s*([A-Za-z_]\w*)$", text).group(2)

def asserts(t, a, b, name, inside):
    """the lines: a = arm64's (size, align, fields), b = x86-64's"""
    def value(x, y):
        return str(x) if x == y else f"SGCL_ABI_LINE({x}, {y})"
    out = [f"static_assert(sizeof({t}) == {value(a[0], b[0])});", f"static_assert(alignof({t}) == {value(a[1], b[1])});"]
    if inside:
        for (oa, ta), (ob, tb) in zip(a[2], b[2]):
            if oa is None or ob is None or PLATFORM_TYPES.search(ta):
                break
            if "&" in ta.split(field_name(ta))[0]:
                continue   # a reference
            out.append(f"static_assert(offsetof({t}, {field_name(ta)}) == {value(oa, ob)});")
    return out

def of_libcpp(lines):
    """the lines of a type in LAYOUT_LIBCPP"""
    return ["#if defined(_LIBCPP_VERSION)   // holds a std type: libc++'s numbers", *lines, "#endif"]

def indented(lines, ind):
    return "".join(("" if l.startswith("#") else ind) + l + "\n" for l in lines)

def layout_key(layouts, inst):
    """the dump's record of a type spelled in namespace sgcl"""
    want = ("sgcl::" + inst).replace(" ", "")
    key = next((k for k in layouts if k.replace(" ", "") == want
                or ("<" in want and k.replace(" ", "").startswith(want[:-1] + ","))), None)
    if key is None and "<" in inst:
        # an alias (map<K, V> = ... with defaults): the dump's first record of that template
        base = inst.split("<")[0]
        key = next((k for k in layouts if re.match(r"sgcl::(basic_)?" + re.escape(base) + r"<", k)), None)
    if key is None:
        # string = basic_string<char>
        key = next((k for k in layouts if re.match(r"sgcl::basic_" + re.escape(inst) + r"<", k)), None)
    return key

def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("root")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--cxx", default=os.environ.get("CXX") or "clang++")
    ap.add_argument("--cxx-flags", default="")
    ap.add_argument("modules", nargs="*")
    args = ap.parse_intermixed_args()
    root, check, only = args.root, args.check, args.modules
    cxx = [args.cxx, *shlex.split(args.cxx_flags)]
    tables = load_tables(root, only)
    states = [s for t in tables.values() for s in t["LAYOUT_STATES"]]
    handles = [h for t in tables.values() for h in t["LAYOUT_HANDLES"]]
    structs = [s for t in tables.values() for s in t["LAYOUT_STRUCTS"]]
    modules = list(tables)
    libcpp = {n for t in tables.values() for n in t["LAYOUT_LIBCPP"]}
    unknown = libcpp - {s[2] for s in states} - {h[1] for h in handles + structs}
    if unknown:
        sys.exit("LAYOUT_LIBCPP names no type of the lists: " + ", ".join(sorted(unknown)))
    arm = dump(cxx, root, "arm64", modules, states, handles + structs)
    x86 = dump(cxx, root, "x86_64", modules, states, handles + structs)
    edits = {}
    for header, dumped, name in states:
        if dumped not in arm or dumped not in x86:
            sys.exit("no layout for " + dumped)
        lines = asserts(name, arm[dumped], x86[dumped], name, True)
        edits.setdefault(header, []).append(("class", name, of_libcpp(lines) if name in libcpp else lines))
    for kind, items in (("handle", handles), ("struct", structs)):
        for header, inst, *tag in items:
            key = layout_key(arm, inst)
            if key is None or key not in x86:
                sys.exit("no layout for " + inst)
            lines = asserts("sgcl::" + inst, arm[key], x86[key], inst, kind == "struct" or tag == ["fields"])
            edits.setdefault(header, []).append((kind, inst, of_libcpp(lines) if inst in libcpp else lines))
    stale = []
    for header, items in edits.items():
        path = os.path.join(root, header)
        t = open(path).read()
        new = t
        for kind, name, lines in items:
            if kind != "class":
                continue
            # replace an earlier block, else after the class's opening brace
            head = re.compile(r"\n(\s*)(?:struct|class)\s+(?:alignas\([^()]*(?:\([^()]*\))?[^()]*\)\s+)?" + re.escape(name) + r"\b[^;{]*\{\n")
            m = head.search(new)
            if not m:
                sys.exit(f"{header}: no class {name}")
            start = m.end()
            ind = " " * (len(m.group(1).split("\n")[-1]) + 4)
            text = (ind + BEGIN + "\n#if defined(SGCL_ABI_LAYOUT)\n" + ind + "static void _abi_layout() noexcept {\n#pragma GCC diagnostic push\n"
                    "#pragma GCC diagnostic ignored \"-Winvalid-offsetof\"\n"
                    + indented(lines, ind + "    ")
                    + "#pragma GCC diagnostic pop\n" + ind + "}\n#endif\n" + ind + END + "\n")
            old = CLASS_BLOCK.match(new, start)
            new = new[:start] + text + (new[old.end():] if old else new[start:])
        tail = [l for kind, _, lines in items if kind in ("handle", "struct") for l in lines]
        if tail:
            body = "namespace sgcl::inline v1::detail {\n" + indented(tail, "    ") + "}\n"
            if any("offsetof(" in l for l in tail):
                body = ("#include <cstddef>\n#pragma GCC diagnostic push\n#pragma GCC diagnostic ignored \"-Winvalid-offsetof\"\n" + body
                        + "#pragma GCC diagnostic pop\n")
            block = "\n// " + BEGIN[3:] + "\n#if defined(SGCL_ABI_LAYOUT)\n" + body + "#endif\n// " + END[3:] + "\n"
            new = BLOCK.sub(lambda _: block, new, count=1) if BLOCK.search(new) else new.rstrip("\n") + "\n" + block
        if new != t:
            stale.append(header)
            if check:
                diff = [l for l in difflib.unified_diff(t.split("\n"), new.split("\n"), lineterm="", n=0)
                        if l[:1] in "+-" and not l.startswith(("+++", "---"))]
                print(f"OUT OF DATE {header}:")
                for l in diff[:40]:
                    print("    " + l)
                if len(diff) > 40:
                    print(f"    ... {len(diff) - 40} more lines")
            else:
                open(path, "w").write(new)
    print(f"{len(edits)} headers, {len(states)} states, {len(handles)} handles, {len(structs)} structs ({', '.join(modules)}); "
          + ("out of date " if check else "changed ") + str(len(stale)))
    sys.exit(1 if check and stale else 0)

if __name__ == "__main__":
    main()
