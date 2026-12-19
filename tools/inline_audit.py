#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The function bodies left in the headers under sgcl/ (RULES 11.7, DESIGN 571,
664), from clang's AST dump of one umbrella header: a line per body with its
header, first and last line, length, name and whether it is a template, a
constexpr function, a coroutine or inside a lambda.

    python3 -I tools/inline_audit.py <tree> <umbrella.h> <out.tsv>

  <tree>        the root of a tree (the directory holding sgcl/)
  <umbrella.h>  the header to read, relative to the tree (sgcl/core.h)
  <out.tsv>     the file the list is written to: a new file, or one this
                tool wrote before (overwritten)

The rows, tab-separated: header, first line, last line, lines, name,
template, constexpr, coroutine, lambda (the last four 0 or 1). The number
of bodies is printed. A row names the file of its declaration's first
token: the header the body lies in, but for a declaration that begins with
a macro (SGCL_INLINE_HOT, SGCL_NOINLINE) the header that defines the macro
(sgcl/core/detail/os.h), with the first line of that #define and the last
line of the body, read as numbers of different files. An umbrella's list
holds the bodies of every header under sgcl/ it reaches.

The umbrella is read through a unit of one line, `#include <umbrella.h>`,
written into a temporary directory of the tool's own, not as clang's main
file: in the main file `#pragma once` does not stop the header from being
included a second time through a header it includes (sgcl/encoding/cbor.h
through detail/cbor_graph.h), which redefines everything and read as an
error (package 1540). The unit holds no body; the headers keep the paths
they had (<tree>/<umbrella.h> and those it includes through -I <tree>).

The arguments are checked before anything is read or written (DESIGN 664:
a run with them in the wrong order wrote an empty list over a library
header): the tree must hold sgcl/, the umbrella must be a header that
exists in it, and the output must not lie under the sgcl/ or src/ of the
tree or of the tree this tool is in, nor be a file that exists and is not
empty and not this tool's output (every line a row of the form above).
The list is written only when clang read the umbrella without an error.

Exit status: 0 with the list written, 1 when clang reports an error (nothing
written), 2 for arguments refused (nothing written)."""
import argparse, os, re, subprocess, sys, tempfile

USAGE = "inline_audit.py <tree> <umbrella.h> <out.tsv>"
HERE = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
ROW = re.compile(r"^[^\t\n]+\t\d+\t\d+\t-?\d+\t[^\t\n]*\t[01]\t[01]\t[01]\t[01]$")


def refuse(text):
    print("inline_audit: " + text, file=sys.stderr)
    print("usage: " + USAGE, file=sys.stderr)
    sys.exit(2)


def under(path, directory):
    return path == directory or path.startswith(directory + os.sep)


def own_output(path):
    """True for a file this tool may overwrite: empty, or every line a row of its list"""
    try:
        with open(path, encoding="utf-8") as f:
            return all(ROW.match(l.rstrip("\n")) for l in f)
    except (UnicodeDecodeError, OSError):
        return False


def check_arguments(tree, umbrella, out):
    tree = os.path.realpath(tree)
    if not os.path.isdir(os.path.join(tree, "sgcl")):
        refuse(f"{tree} holds no sgcl/: the first argument is the root of a tree")
    if os.path.isabs(umbrella) or not umbrella.endswith(".h"):
        refuse(f"{umbrella}: the second argument is a header relative to the tree (sgcl/core.h)")
    header = os.path.realpath(os.path.join(tree, umbrella))
    if not os.path.isfile(header) or not under(header, tree):
        refuse(f"{umbrella}: no such header in {tree}")
    target = os.path.realpath(out)
    for root in sorted({tree, HERE}):
        for d in ("sgcl", "src"):
            if under(target, os.path.join(root, d)):
                refuse(f"{out}: the output lies under {os.path.join(root, d)}, the library's sources")
    if os.path.isdir(target):
        refuse(f"{out} is a directory")
    if os.path.exists(target) and not own_output(target):
        refuse(f"{out} exists and is not this tool's output: remove it or name another file")
    return target


def audit(W, umbrella, errors, unit_dir):
    """{(file, first line, name): info} of the bodies in headers under sgcl/; None when clang failed"""
    # the umbrella is read through a unit of one line that includes it, never as the main file: there `#pragma once`
    # does not stop a header from being included again through a header it includes (sgcl/encoding/cbor.h through
    # detail/cbor_graph.h), and the second inclusion redefines everything (package 1540). The unit lies in the
    # tool's own temporary directory and holds no body; the rows name the headers as clang reaches them through
    # -I <tree>, the same paths as <tree>/<umbrella.h> and the headers it includes
    unit = os.path.join(unit_dir, "inline_audit_unit.cpp")
    with open(unit, "w") as f:
        f.write(f"#include <{umbrella}>\n")
    p = subprocess.Popen(["clang++", "-std=c++20", "-fsyntax-only", "-I", W, "-x", "c++", "-Xclang", "-ast-dump",
                          "-fno-color-diagnostics", unit], stdout=subprocess.PIPE, stderr=errors,
                         text=True, errors="ignore")
    decl_re = re.compile(r"^(?P<ind>[ |`-]*)(?P<kind>FunctionDecl|CXXMethodDecl|CXXConstructorDecl|CXXDestructorDecl|CXXConversionDecl|FunctionTemplateDecl|ClassTemplateDecl|ClassTemplatePartialSpecializationDecl|ClassTemplateSpecializationDecl|CompoundStmt|CoroutineBodyStmt|LambdaExpr|CXXRecordDecl)\b(?P<rest>.*)$")
    loc_re = re.compile(r"<(?P<a>[^,>]*)(?:, (?P<b>[^>]*))?>")
    cur_file = None
    stack = []   # (depth, kind, info)
    results = {}

    def fileline(s):
        nonlocal cur_file
        m = re.match(r"([^:<>]+\.h):(\d+):\d+", s)
        if m:
            cur_file = m.group(1)
            return cur_file, int(m.group(2))
        m = re.match(r"line:(\d+):\d+", s)
        if m:
            return cur_file, int(m.group(1))
        m = re.match(r"col:\d+", s)
        if m:
            return cur_file, None
        return None, None

    for line in p.stdout:
        m = decl_re.match(line)
        if not m:
            # still track file switches inside other nodes
            lm = re.search(r"<([^,>]*\.h):\d+:\d+", line)
            if lm:
                cur_file = lm.group(1)
            continue
        d = len(m.group("ind")) // 2
        kind = m.group("kind")
        rest = m.group("rest")
        while stack and stack[-1][0] >= d:
            stack.pop()
        lm = loc_re.search(rest)
        f1 = l1 = f2 = l2 = None
        if lm:
            f1, l1 = fileline(lm.group("a").strip())
            if lm.group("b"):
                f2, l2 = fileline(lm.group("b").strip())
        in_tmpl = any(k in ("FunctionTemplateDecl", "ClassTemplateDecl", "ClassTemplatePartialSpecializationDecl")
                      for _, k, _ in stack)
        in_lambda = any(k == "LambdaExpr" for _, k, _ in stack)
        if kind in ("FunctionDecl", "CXXMethodDecl", "CXXConstructorDecl", "CXXDestructorDecl", "CXXConversionDecl"):
            name = re.search(r" (?:used |referenced )*(?:implicit )?([~\w:<>=+\-*/!&|\[\]()]+) '", rest)
            info = {"file": f1 or cur_file, "start": l1, "end": l2, "name": name.group(1) if name else "?",
                    "tmpl": in_tmpl or "implicit" in rest.split("'")[0], "constexpr": "constexpr" in rest,
                    "lambda": in_lambda, "body": False, "coro": False, "implicit": " implicit " in rest}
            stack.append((d, kind, info))
        elif kind in ("CompoundStmt", "CoroutineBodyStmt"):
            for dd, k, info in reversed(stack):
                if isinstance(info, dict) and k in ("FunctionDecl", "CXXMethodDecl", "CXXConstructorDecl",
                                                    "CXXDestructorDecl", "CXXConversionDecl"):
                    if dd == d - 1:
                        info["body"] = True
                        if kind == "CoroutineBodyStmt":
                            info["coro"] = True
                        if info["file"] and "/sgcl/" in "/" + info["file"] and not info["implicit"]:
                            results[(info["file"], info["start"], info["name"])] = info
                    break
            stack.append((d, kind, None))
        else:
            stack.append((d, kind, None))
    if p.wait():
        errors.seek(0)
        sys.stderr.write(errors.read(3000).decode(errors="replace"))
        return None
    return results


def main():
    ap = argparse.ArgumentParser(prog="inline_audit.py", usage=USAGE,
                                 description="The function bodies left in the headers under sgcl/, from one umbrella.")
    ap.add_argument("tree", help="the root of a tree (the directory holding sgcl/)")
    ap.add_argument("umbrella", help="the header to read, relative to the tree (sgcl/core.h)")
    ap.add_argument("out", help="the list's file: a new one, or one this tool wrote before")
    args = ap.parse_args()
    out = check_arguments(args.tree, args.umbrella, args.out)
    with tempfile.TemporaryFile() as errors, tempfile.TemporaryDirectory(prefix="inline_audit.") as unit_dir:
        results = audit(args.tree, args.umbrella, errors, unit_dir)
    if results is None:
        print(f"inline_audit: clang reports an error in {args.umbrella}: nothing written", file=sys.stderr)
        return 1
    with open(out, "w") as o:
        for (f, s, n), i in results.items():
            if i["start"] is None or i["end"] is None:
                continue
            o.write(f"{f}\t{s}\t{i['end']}\t{i['end'] - s + 1}\t{n}\t{int(bool(i['tmpl']))}\t{int(i['constexpr'])}"
                    f"\t{int(i['coro'])}\t{int(i['lambda'])}\n")
    print(len(results))
    return 0


if __name__ == "__main__":
    sys.exit(main())
