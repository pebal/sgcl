#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""A home path rewritten out of binary fuzz seeds, every offset and size kept (DESIGN 1182).

An object file compiled with debug information names the directory it was
compiled in and the absolute paths of its sources (DWARF's compilation
directory, include directories, file names; a Mach-O debug map's object
paths). Compiled in a work tree under a home directory, it carries the
account's name, and so does every seed made from it: the sections a harness
reads cut out of it, the fuzzer's own findings kept as regression seeds.
tools/lint_public_text.py (Y1) refuses such a file in the tracked tree.

A NEW seed compiled from the tree is compiled without the paths of the
machine: clang's -fdebug-prefix-map=<the tree's root>=. and
-fdebug-prefix-map=<the build directory>=build (the recipe of the stacktrace
objects is tests/CMakeLists.txt's stacktrace_objects, compiled there with
--target=<triple> -c -g -gdwarf-<version> -O1 -I <root>
tests/stacktrace/cases/elf_sample.cpp; a dSYM with dsymutil over a program
built so). A seed that holds such a path already, and every seed the fuzzer
made (no compilation reproduces it), is rewritten in place by this script:

  tools/fuzz_seed_paths.py --old-root ROOT FILE ...

ROOT is the directory the seed names, the root of the work tree it was built
in (`strings FILE | grep /Users/` shows it; it is given on the command line
and written nowhere). Every place where ROOT stands, and every place where a
part of it from its start stands that reaches past the home directory (a
seed the fuzzer cut short), is overwritten by as many bytes of NEW_ROOT,
"/sgcl" followed by "/." up to ROOT's length: a path of the same length that
names one directory, so no offset, size or string length of the file moves
and each harness reaches with it what it reached before. The script asserts,
before it writes the file: the file's length is kept, no byte outside the
rewritten places changed, and a second run changes nothing; and it checks
then that no home directory with a name is left (tools/lint_public_text.py's
own reading of a binary file): a file where one is left (a home the old root
does not start) is not written, it stays as it was, its siblings too, and the
run ends with status 1 (DESIGN 1193, the re-review's N2).

A seed whose debug sections are compressed holds the path inside the
compressed bytes, where no search of the file sees it: such a seed is made
from its uncompressed sibling, FILE_zlib and FILE_zstd from FILE, by
llvm-objcopy --compress-debug-sections=zlib (zstd), as tests/CMakeLists.txt
makes the stacktrace objects. For each FILE given that has such a sibling,
the script first asserts that the sibling is what llvm-objcopy makes of FILE
as it stands (Homebrew's LLVM, /opt/homebrew/opt/llvm/bin, or SGCL_LLVM),
then makes the rewritten FILE and its siblings from it in a temporary
directory, and only when all of them are made puts each in its place by a
temporary file beside it renamed over it; a rename that fails puts back the
ones already replaced, so FILE and its siblings are all old or all new (DESIGN
1193, the review's D3). Exit status: 0 done, 1 a file it could not clean (a
home left; it and its siblings left as they were), 2 a bad call or a file the
script cannot handle, the run stopping at it with it and its siblings
untouched: no llvm-objcopy where a sibling needs it, a sibling llvm-objcopy
does not reproduce, llvm-objcopy failing, a file it cannot read or write (no
write permission: refused before anything is made), an old root that is no
home's path. Each such end prints "FILE: error: <reason>" on the standard
error, never a traceback.

The seeds rewritten so (DESIGN 1182): 16 files under
tests/core/fuzz/seeds/{dwarf_info,dwarf_line,object_file}, made in a work tree
of package c1-g16a."""

import importlib.util
import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
HOME = re.compile(rb"/(?:Users|home)/[A-Za-z0-9._-]+")


def lint():
    spec = importlib.util.spec_from_file_location("lint_public_text", os.path.join(HERE, "lint_public_text.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def new_root(n):
    """A path of n bytes naming one directory: /sgcl/././... (n >= 5)."""
    base = b"/sgcl"
    out = base + b"/." * ((n - len(base)) // 2)
    return out + (b"/" if len(out) < n else b"")


def rewrite(data, old):
    """(the rewritten bytes, [(start, end)] of the places rewritten)."""
    home = HOME.match(old)
    if not home or home.end() >= len(old):
        raise ValueError("the old root starts with a home directory and goes past it")
    new = new_root(len(old))
    assert len(new) == len(old)
    out = bytearray(data)
    spans = []
    i = data.find(old[:home.end()])
    while i >= 0:
        n = 0
        while n < len(old) and i + n < len(data) and data[i + n] == old[n]:
            n += 1
        if n > home.end():   # past the home: a part of the root the fuzzer may have cut short
            out[i:i + n] = new[:n]
            spans.append((i, i + n))
        i = data.find(old[:home.end()], i + max(n, 1))
    return bytes(out), spans


def objcopy():
    path = os.path.join(os.environ.get("SGCL_LLVM", "/opt/homebrew/opt/llvm"), "bin", "llvm-objcopy")
    return path if os.access(path, os.X_OK) else None


class Failed(Exception):
    """A file the script cannot handle: status 2, the file and its siblings untouched."""


def compressed(tool, source, kind):
    """The bytes llvm-objcopy makes of source with its debug sections compressed by kind."""
    with tempfile.TemporaryDirectory(prefix="fuzz_seed_paths_") as d:
        out = os.path.join(d, "out")
        try:
            p = subprocess.run([tool, "--compress-debug-sections=" + kind, source, out], capture_output=True)
        except OSError as e:
            raise Failed("llvm-objcopy does not run: %s" % e)
        if p.returncode != 0:
            raise Failed("llvm-objcopy --compress-debug-sections=%s failed (status %d): %s"
                         % (kind, p.returncode, p.stderr.decode("utf-8", "replace").strip()))
        with open(out, "rb") as f:
            return f.read()


def compressed_bytes(tool, data, name, kind):
    """compressed() of a file holding data under name (llvm-objcopy reads a file), in a directory of its own."""
    with tempfile.TemporaryDirectory(prefix="fuzz_seed_paths_") as d:
        src = os.path.join(d, name)
        with open(src, "wb") as f:
            f.write(data)
        return compressed(tool, src, kind)


def replace_all(news):
    """Each (path, new bytes, old bytes) put in place by a temporary file beside it renamed over it, all or none: the
    write permission of every path checked first, every temporary file written before the first rename, and the
    old bytes put back on the paths already replaced when a rename fails."""
    for path, _, _ in news:
        if not os.access(path, os.W_OK):
            raise Failed("%s: no permission to write it" % path)
    temps = []
    try:
        for path, new, _ in news:
            tmp = path + ".fuzz_seed_paths.tmp"
            temps.append(tmp)
            with open(tmp, "wb") as f:
                f.write(new)
            shutil.copymode(path, tmp)
        done = []
        try:
            for (path, _, _), tmp in zip(news, temps):
                os.replace(tmp, path)
                done.append(path)
        except OSError:
            for path, _, old in news:
                if path in done:
                    with open(path, "wb") as f:
                        f.write(old)
            raise
    except OSError as e:
        raise Failed("%s (nothing replaced, or the replaced files put back)" % e)
    finally:
        for tmp in temps:
            if os.path.exists(tmp):
                os.unlink(tmp)


def siblings(path):
    return [(kind, path + "_" + kind) for kind in ("zlib", "zstd") if os.path.exists(path + "_" + kind)]


def main(argv):
    if len(argv) < 3 or argv[0] != "--old-root":
        print(__doc__.split("\n\n")[2], file=sys.stderr)
        return 2
    old = argv[1].rstrip("/").encode()
    files = argv[2:]
    check = lint()
    failed = 0
    tool = objcopy()
    for path in files:
        try:
            status = one(path, old, check, tool)
        except Failed as e:
            print("%s: error: %s" % (path, e), file=sys.stderr)
            return 2
        failed += status
    return 1 if failed else 0


def one(path, old, check, tool):
    """Rewrite one file and its siblings: 0 done, 1 a home left (nothing written); Failed for status 2."""
    olds = []
    try:
        for kind, sibling in siblings(path):
            if tool is None:
                raise Failed("%s is made by llvm-objcopy, which is not there" % sibling)
            with open(sibling, "rb") as f:
                before = f.read()
            if before != compressed(tool, path, kind):
                raise Failed("llvm-objcopy does not make %s of it: rewrite that one by hand" % sibling)
            olds.append((kind, sibling, before))
        with open(path, "rb") as f:
            data = f.read()
    except OSError as e:
        raise Failed(str(e))
    try:
        out, spans = rewrite(data, old)
    except ValueError as e:
        raise Failed(str(e))
    # what it wrote: the length, no byte outside the places, no home left, a second run a no-op
    assert len(out) == len(data), path
    inside = bytearray(len(data))
    for a, b in spans:
        inside[a:b] = b"\1" * (b - a)
    assert all(x == y or inside[k] for k, (x, y) in enumerate(zip(data, out))), path
    again, more = rewrite(out, old)
    assert again == out and not more, path
    left = [f for f in check.binary_findings(out) if f[0] == "Y1"]
    if left:   # checked before the write: a file the script cannot clean is left as it was
        print("%s: error: %d home paths are left that do not start with the old root; the file is left as it was"
              % (path, len(left)))
        return 1
    # everything made before anything is replaced: the siblings from the rewritten bytes, under FILE's own name
    news = [(path, out, data)] if out != data else []
    made = []
    for kind, sibling, before in olds:
        new = compressed_bytes(tool, out, os.path.basename(path), kind)
        made.append((sibling, kind, len(new)))
        if new != before:
            news.append((sibling, new, before))
    replace_all(news)
    for sibling, kind, n in made:
        print("%s: made again from %s by llvm-objcopy (%s), %d bytes" % (sibling, path, kind, n))
    print("%s: %d places rewritten, %d bytes, clean" % (path, len(spans), len(out)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
