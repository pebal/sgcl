#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The shared library's exports (DESIGN 571 point 6, 574): every function a
header under sgcl/ declares and the library defines must be SGCL_API, or a
program linking the shared library finds it hidden (a link error, or with
the static library nothing at all, which is why only this check sees it).

    python3 -I tools/shared_exports.py --root <tree> --cxx <clang++> [--cxx-flags FLAGS] --objects <dir or objects>...

(--cxx-flags: flags the compiler is called with, one string as CMAKE_CXX_FLAGS
is: the ctest passes the build's, DESIGN 750)

(ctest shared_exports: the objects of the library built with SGCL_SHARED,
sgcl itself in such a build, else the shared variant sgcl_shared_engine_images,
which tests_core_images and the shared_* programs link and tests_core does not
build, DESIGN 1291: an object named and not built is an error, never a pass
over fewer functions)

  declared  one translation unit of every header under sgcl/ outside the
            detail directories (detail headers come in through them) and
            the headers of a variant the shared library is never built as
            (VARIANT_ONLY), compiled as a program of the shared library is
            (SGCL_SHARED),
            its AST dumped as JSON (clang) and read as a stream: the
            functions whose declaration lies in a header under sgcl/, not a
            template nor inside one (no member of a class template or of
            one of its specializations), not implicit, deleted, defaulted,
            constexpr or consteval, declared without `inline` and with no
            body anywhere in the headers (one that has one is inline): by
            their mangled names
  defined   the library's objects built with SGCL_SHARED (the shared
            variant's object directory): their defined symbols and whether
            each is exported (nm -m: "external" against "private external";
            ELF: readelf's visibility)

A function declared and defined but not exported is an error; one declared
but not defined in the library (another platform's, or defined nowhere) is
not this check's business.

  called    (--program-objects LIST, DESIGN 1105) the objects of the test
            programs that link the library itself (not a variant, not a
            white-box program of the shared build), one path a line in
            LIST, which tests/CMakeLists.txt generates; a line "skip
            <target>.dir/<source>" leaves out the objects of a source the
            shared build moves into a white-box program (those link the
            static library there); a path is compared in its normal form,
            so the Ninja generator's spelling of an object
            (<target>.dir/./<source>.o) matches as the Makefile
            generator's does (<target>.dir/<source>.o). Every function such an object calls (an
            undefined symbol of it) that the library defines and does not
            export is an error: a test hook or a private header's function
            declared in src/ (crypto's key_use_blocks, read by a test, was
            hidden: the first check reads only the headers under sgcl/, and
            the shared build's tests_crypto did not link). The objects not
            built yet are counted and passed over

The headers are those of --root (by default the tree this script lies in),
whatever the working directory (DESIGN 664: the unit's includes were found
from the working directory first, so a run from another tree read that
tree's headers, declared none of --root's and passed): the unit names every
header by its absolute path and clang runs in --root. A root with no header
to read, or headers that declare no function, is an error, never a pass.

The thrown types (DESIGN 580): a bad_expected_access<E> the library throws
(its typeinfo defined in the library's objects) is caught by a program's
catch only when the template and every type of E are of default
type visibility (SGCL_TYPE_VISIBLE, sgcl/core/detail/api.h): a type
hidden in the library has a typeinfo of its own there, another type to the
program. Every class or enumeration of E declared in a header under sgcl/
outside a detail namespace must carry the attribute in the headers (the
AST's TypeVisibilityAttr or VisibilityAttr, default); one that does not is
an error. Types of the library's own detail never reach a program's catch
by name; NOT_THROWN_OUT names the others the library throws only inside
itself, each with its reason."""
import argparse, os, posixpath, re, shlex, subprocess, sys

KEYS = re.compile(r'^(\s*)"(kind|name|mangledName|file|isImplicit|inline|constexpr|consteval|explicitlyDeleted|explicitlyDefaulted|range|visibility)": (.*?),?$')
FUNCS = {"FunctionDecl", "CXXMethodDecl", "CXXConstructorDecl", "CXXDestructorDecl", "CXXConversionDecl"}
TEMPLATES = {"FunctionTemplateDecl", "ClassTemplateDecl", "ClassTemplatePartialSpecializationDecl",
             "ClassTemplateSpecializationDecl", "VarTemplateDecl", "TypeAliasTemplateDecl"}
BODIES = {"CompoundStmt", "CoroutineBodyStmt", "CXXTryStmt"}
# Types of E the library throws and catches inside itself alone, kept hidden
# on purpose (DESIGN 580)
NOT_THROWN_OUT = {
    # bad_expected_access<string>: only inside the oidc bearer middleware
    # and the acme test server, never out of a public function; a visible
    # basic_string would make the type records of every string (PageInfo's
    # statics) of default visibility, read through the GOT on the paths that
    # make strings
    "sgcl::v1::basic_string",
}
# The headers of a variant of the library that is never a shared library,
# left out of the translation unit: what they declare is defined only in
# that variant, which no shared library holds, so no export of theirs can be
# missing (DESIGN 659)
VARIANT_ONLY = {
    # sgcl::sim, the simulation variant (DESIGN 531, 609): defined in
    # src/sim/, compiled into sgcl_sim alone, a static library ("Static only:
    # the simulation is a test tool, one engine per process", CMakeLists.txt);
    # its headers stop at an #error without SGCL_SIMULATION=1, which a program
    # of the shared library never has
    "sgcl/sim.h",
    "sgcl/sim/",
}
TYPES = {"CXXRecordDecl", "ClassTemplateSpecializationDecl", "EnumDecl"}
SCOPES = {"NamespaceDecl", "CXXRecordDecl", "ClassTemplateSpecializationDecl"}


def declared(root, cxx):
    headers = sorted(os.path.relpath(os.path.join(d, f), root)
                     for d, _, fs in os.walk(os.path.join(root, "sgcl")) if "/detail" not in d + "/"
                     for f in fs if f.endswith(".h"))
    variant = lambda h, v: h == v or v.endswith("/") and h.startswith(v)
    stale = [v for v in sorted(VARIANT_ONLY) if not any(variant(h, v) for h in headers)]
    if stale:
        sys.exit("shared_exports: VARIANT_ONLY names no header: " + " ".join(stale))
    left_out = [h for h in headers if any(variant(h, v) for v in VARIANT_ONLY)]
    headers = [h for h in headers if h not in left_out]
    print("shared_exports: %d headers of a variant never built shared left out (VARIANT_ONLY)" % len(left_out))
    if not headers:
        sys.exit("shared_exports: no header under %s to read" % os.path.join(root, "sgcl"))
    # each header by its path from the root on the include path, as a program
    # includes it (RULES 5)
    tu = "".join('#include <%s>\n' % h for h in headers)
    cmd = [*cxx, "-std=gnu++20", "-I", root, "-DSGCL_SHARED", "-x", "c++", "-fsyntax-only",
           "-Xclang", "-ast-dump=json", "-Xclang", "-ast-dump-filter=sgcl", "-"]
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, bufsize=1 << 20,
                         cwd=root)
    p.stdin.write(tu)
    p.stdin.close()
    sgcl_dir = os.path.join(os.path.realpath(root), "sgcl") + os.sep
    stack = []          # open objects: [indent, kind, fields]
    current_file = ""
    candidates = {}     # mangled -> header
    bodied = set()      # mangled names with a body somewhere (inline)
    types = set()       # qualified names of the classes and enumerations under sgcl/
    visible = set()     # those of them of default (type) visibility
    skip_file = False   # the file an "includedFrom" names is not the node's
    for line in p.stdout:
        s = line.strip()
        if s.startswith('"includedFrom"'):
            skip_file = True
        if s.endswith("{"):
            if s.startswith('"range"') and stack and len(line) - len(line.lstrip()) == stack[-1][0] + 2:
                stack[-1][2]["file"] = current_file   # the node's own loc came before it
            stack.append([len(line) - len(line.lstrip()), None, {}])
            continue
        if s in ("}", "},"):
            node = stack.pop()
            kind, f = node[1], node[2]
            if kind in BODIES and stack:
                stack[-1][2]["body"] = True
            # (the JSON names no value for type_visibility: SGCL_TYPE_VISIBLE's is default)
            if (kind == "TypeVisibilityAttr" or kind == "VisibilityAttr" and f.get("visibility") == "default") and stack:
                stack[-1][2]["visible"] = True
            if kind in TYPES and "name" in f and f.get("isImplicit") != "true" and f.get("file", "").startswith(sgcl_dir):
                q = "::".join([n[2].get("name", "") for n in stack if n[1] in SCOPES] + [f["name"]])
                types.add(q)
                if f.get("visible"):
                    visible.add(q)
            if kind in FUNCS and "mangledName" in f:
                m = f["mangledName"]
                if f.get("body") or f.get("inline") == "true":
                    bodied.add(m)
                elif (not any(n[1] in TEMPLATES for n in stack) and f.get("isImplicit") != "true"
                      and f.get("constexpr") != "true" and f.get("consteval") != "true"
                      and f.get("explicitlyDeleted") != "true" and f.get("explicitlyDefaulted") != "true"
                      and f.get("file", "").startswith(sgcl_dir)):
                    candidates.setdefault(m, os.path.relpath(f["file"], root))
            continue
        m = KEYS.match(line)
        if not m or not stack:
            continue
        key, value = m.group(2), m.group(3).strip('"')
        if key == "file":
            if not skip_file:
                current_file = os.path.realpath(value)
            skip_file = False
            continue
        top = stack[-1]
        if len(m.group(1)) != top[0] + 2:
            continue
        if key == "kind":
            top[1] = value
        else:
            top[2][key] = value
    if p.wait():
        sys.exit("shared_exports: the headers do not compile: " + " ".join(cmd))
    return {m: h for m, h in candidates.items() if m not in bodied}, types, visible


def defined(objects):
    out = {}   # symbol (no leading underscore) -> exported
    thrown = set()   # typeinfos of bad_expected_access<E> the objects define
    files = []
    for o in objects:
        if os.path.isdir(o):
            files += [os.path.join(d, f) for d, _, fs in os.walk(o) for f in fs if f.endswith((".o", ".obj"))]
        elif o.endswith((".o", ".obj")):
            files.append(o)
    if not files:
        sys.exit("shared_exports: no objects in " + " ".join(objects))
    # a library object named and not built (the ctest names the variant's
    # objects whether or not a target built them): nm would read nothing of
    # it and the check would pass over the functions it defines
    unbuilt = [f for f in files if not os.path.exists(f)]
    if unbuilt:
        sys.exit("shared_exports: %d of %d objects of the library not built (the first: %s): build the library first"
                 " (in a static build sgcl_shared_engine_images, which tests_core_images builds)"
                 % (len(unbuilt), len(files), unbuilt[0]))
    if sys.platform == "darwin":
        for i in range(0, len(files), 200):
            text = subprocess.run(["nm", "-m"] + files[i:i + 200], capture_output=True, text=True).stdout
            for l in text.splitlines():
                t = re.match(r"^[0-9a-f]+ \([^)]*\) .*?(\S*_ZTI\S*19bad_expected_access\S*)$", l)
                if t:
                    thrown.add(t.group(1)[1:] if t.group(1).startswith("__") else t.group(1))
                m = re.match(r"^[0-9a-f]+ \((__TEXT,[^)]*)\) (weak )?(private )?external (\S+)", l)
                if m and not m.group(2):
                    out[m.group(4)] = out.get(m.group(4), False) or not m.group(3)
    else:
        for f in files:
            text = subprocess.run(["readelf", "-sW", f], capture_output=True, text=True).stdout
            for l in text.splitlines():
                c = l.split()
                if len(c) >= 8 and c[6] != "UND" and c[7].startswith("_ZTI") and "19bad_expected_access" in c[7]:
                    thrown.add(c[7])
                if len(c) >= 8 and c[3] == "FUNC" and c[4] == "GLOBAL" and c[6] != "UND":
                    out[c[7]] = out.get(c[7], False) or c[5] == "DEFAULT"
    return out, thrown


def normal_path(path):
    """A path as the generators' spellings of one object compare: '/' for
    every separator, './' and 'x/../' taken out (the Ninja generator names
    a target's object <target>.dir/./<source>.o, the Makefile generator
    <target>.dir/<source>.o)"""
    return posixpath.normpath(path.replace("\\", "/"))


def called(listing):
    """The undefined symbols of the objects the list names, each with the
    first object that calls it; and how many listed objects are missing"""
    skips, files = [], []
    with open(listing) as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            if line.startswith("skip "):
                skips.append("/" + normal_path(line[5:].strip()).lstrip("/"))
            else:
                files.append(line)
    def moved(path):
        p = normal_path(path)
        return any(p.endswith(k + ".o") or p.endswith(k + ".obj") for k in skips)
    present = [f for f in files if os.path.exists(f) and not moved(f) and f.endswith((".o", ".obj"))]
    missing = sum(1 for f in files if not os.path.exists(f))
    out = {}
    if sys.platform == "darwin":
        for i in range(0, len(present), 200):
            batch = present[i:i + 200]
            text = subprocess.run(["nm", "-u"] + batch, capture_output=True, text=True).stdout
            current = batch[0] if len(batch) == 1 else None
            for l in text.splitlines():
                if not l.strip():
                    continue
                if l.endswith(":") and l[:-1] in batch:
                    current = l[:-1]
                    continue
                out.setdefault(l.strip(), current)
    else:
        for f in present:
            text = subprocess.run(["nm", "-u", f], capture_output=True, text=True).stdout
            for l in text.splitlines():
                c = l.split()
                if c:
                    out.setdefault(c[-1], f)
    return out, len(present), missing


def hidden_thrown(thrown, types, visible):
    """The classes and enumerations of the thrown bad_expected_access<E>,
    declared under sgcl/ outside detail, that are not SGCL_TYPE_VISIBLE"""
    names = sorted(thrown)
    text = subprocess.run(["c++filt"], input="\n".join(names), capture_output=True, text=True).stdout.splitlines()
    out = {}
    for demangled in text:
        m = re.match(r"^typeinfo for (sgcl::v1::bad_expected_access)<(.*)>$", demangled)
        if not m:
            continue
        for q in [m.group(1)] + re.findall(r"\bsgcl::v1::[A-Za-z_0-9:]*[A-Za-z_0-9]", m.group(2)):
            q = q.replace("sgcl::v1::", "sgcl::v1::", 1)
            if "::detail::" in q + "::" or q not in types or q in visible or q in NOT_THROWN_OUT:
                continue
            out.setdefault(q, demangled[len("typeinfo for "):])
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    ap.add_argument("--cxx", default=os.environ.get("CXX", "clang++"))
    ap.add_argument("--cxx-flags", default="")
    ap.add_argument("--objects", required=True, nargs="+", help="the objects (or their directory) of a library built with SGCL_SHARED")
    ap.add_argument("--program-objects", help="a file naming the objects of the test programs that link the library (and skip lines)")
    args = ap.parse_args()
    root = os.path.realpath(args.root)
    decl, types, visible = declared(root, [args.cxx, *shlex.split(args.cxx_flags)])
    if not decl:
        sys.exit("shared_exports: the headers under %s declare no function: they were not read"
                 % os.path.join(root, "sgcl"))
    defs, thrown = defined(args.objects)
    hidden = sorted((h, m) for m, h in decl.items() if m in defs and not defs[m])
    for h, m in hidden:
        name = subprocess.run(["c++filt", m], capture_output=True, text=True).stdout.strip()
        print("shared_exports: %s: %s is defined by the library but not exported (SGCL_API missing)" % (h, name))
    checked = sum(1 for m in decl if m in defs)
    print("shared_exports: %d functions declared under sgcl/, %d defined by the library, %d hidden" % (len(decl), checked, len(hidden)))
    bad = hidden_thrown(thrown, types, visible)
    for q, t in sorted(bad.items()):
        print("shared_exports: %s is thrown by the library in %s but hidden (SGCL_TYPE_VISIBLE missing)" % (q, t))
    print("shared_exports: %d bad_expected_access<E> thrown by the library, %d types of them hidden" % (len(thrown), len(bad)))
    used = []
    if args.program_objects:
        if not os.path.exists(args.program_objects):
            sys.exit("shared_exports: no list of the programs' objects at " + args.program_objects)
        calls, read, missing = called(args.program_objects)
        used = sorted((calls[m], m) for m in calls if m in defs and not defs[m])
        for o, m in used:
            name = subprocess.run(["c++filt", m], capture_output=True, text=True).stdout.strip()
            print("shared_exports: %s: %s is called by a test program and defined by the library but not exported (SGCL_API missing)"
                  % (os.path.relpath(o) if o else "?", name))
        print("shared_exports: %d objects of the test programs read (%d not built), %d hidden functions they call" % (read, missing, len(used)))
    return 1 if hidden or bad or used else 0


if __name__ == "__main__":
    sys.exit(main())
