#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The fixed texts the compress tests measure sizes on, made from the repository's own files (DESIGN 1527).

Two samples, each read from the git objects of COMMIT (never from the working
tree, so the bytes never follow the files again), the files of its PARTS each
whole, one after another, the last cut so that the text is the sample's size.
A directory of PARTS stands for every file with the sample's extension under
it at COMMIT, in path order; a file already taken is not taken twice.

  tests/compress/data/pages.txt   prose with code: README.md and the pages of
      docs/. Read by Brotli_Tests.SizesBesideLibbrotli,
      Bzip2_Tests.SizesBesideLibbz2 and Zstd_Tests.SizesBesideLibzstd.
  tests/compress/data/source.txt  C++ source: the .cpp files of src/compress,
      src/encoding and src/net in that order, whose first 1 MiB is
      src/compress's alone. Read by Zstd_Tests.FastLevelsOnFreshText,
      Zstd_Tests.AdjacentLevelsOnProseAndSource and
      Lzma_Tests.ALargeTextAndItsSize.

    python3 -I tools/compress_sample.py            write both samples
    python3 -I tools/compress_sample.py --check    make them again in memory and assert
                                                   that the committed files hold
                                                   those bytes, and their SHA256 too
    python3 -I tools/compress_sample.py --list     the files and the bytes taken of each

It reads the repository the script lies in (--repo another checkout), which
must hold COMMIT. The build does not run it; tools/generators_check.py lists
it among the generators it skips, since its scratch copy of the tree carries
no git objects.
"""
import argparse
import hashlib
import os
import subprocess
import sys

COMMIT = "90ae7886a10723ce4a769f14a5c4a89a420b8617"


class Sample:
    def __init__(self, output, size, sha256, extension, parts):
        self.output = output
        self.size = size
        self.sha256 = sha256
        self.extension = extension
        self.parts = parts


SAMPLES = [
    # README.md and the top-level pages, every module's README, the
    # collector's pages, then compress's pages and core's until the size
    Sample("tests/compress/data/pages.txt", 2 << 20,
           "d9b179706255b9f4c687767bcf61e43d189d287a80e7c43c5188591611d6421e", ".md",
           ["README.md", "docs/README.md", "docs/STYLE.md"]
           + ["docs/sgcl/%s/README.md" % m for m in (
               "async", "codec", "compress", "concurrent", "core", "crypto", "encoding", "hash", "immutable", "io",
               "math", "net", "office", "sim", "slog", "time", "txt")]
           + ["docs/garbage_collector/", "docs/sgcl/compress/", "docs/sgcl/core/"]),
    # the library's sources, as Zstd_Tests' fresh texts read them from the
    # tree before (src/compress, src/encoding, src/net in path order)
    Sample("tests/compress/data/source.txt", 1 << 20,
           "9e201021bc1a395fd61ff22a12f303f4e8944dc84a3d9bb96c14e821ebaad2e2", ".cpp",
           ["src/compress/", "src/encoding/", "src/net/"]),
]


def git(repo, *args):
    return subprocess.run(["git", "-C", repo, *args], check=True, capture_output=True,
                          env=dict(os.environ, LC_ALL="C")).stdout


def files(repo, sample):
    """The files of the sample's PARTS at COMMIT, in order, each once."""
    taken, out = set(), []
    for part in sample.parts:
        if part.endswith("/"):
            names = git(repo, "ls-tree", "-r", "--name-only", "-z", COMMIT, "--", part).decode().split("\0")
            names = sorted(n for n in names if n.endswith(sample.extension))
            if not names:
                sys.exit("compress_sample: no %s file under %s at %s" % (sample.extension, part, COMMIT))
        else:
            names = [part]
        for n in names:
            if n not in taken:
                taken.add(n)
                out.append(n)
    return out


def make(repo, sample):
    """The sample's bytes and, per file, how many of its bytes it holds."""
    data, used = bytearray(), []
    for name in files(repo, sample):
        if len(data) >= sample.size:
            break
        blob = git(repo, "cat-file", "blob", "%s:%s" % (COMMIT, name))
        take = min(len(blob), sample.size - len(data))
        data += blob[:take]
        used.append((name, take, len(blob)))
    if len(data) != sample.size:
        sys.exit("compress_sample: the files of %s hold %d bytes, fewer than %d" % (sample.output, len(data), sample.size))
    return bytes(data), used


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--repo", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--list", action="store_true")
    a = ap.parse_args()
    failed = False
    for sample in SAMPLES:
        data, used = make(a.repo, sample)
        digest = hashlib.sha256(data).hexdigest()
        path = os.path.join(a.repo, sample.output)
        if a.list:
            print(sample.output)
            for name, take, whole in used:
                print("%8d of %8d  %s" % (take, whole, name))
            print("%d files, %d bytes, sha256 %s" % (len(used), len(data), digest))
        elif a.check:
            with open(path, "rb") as f:
                committed = f.read()
            if committed != data:
                print("compress_sample: %s does not hold the files of %s (%d bytes, %d made)"
                      % (sample.output, COMMIT[:12], len(committed), len(data)))
                failed = True
            elif digest != sample.sha256:
                print("compress_sample: %s: the made text's sha256 %s is not %s" % (sample.output, digest, sample.sha256))
                failed = True
            else:
                print("compress_sample: %s reproduces (%d bytes, sha256 %s)" % (sample.output, len(data), digest))
        else:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)
            print("compress_sample: wrote %s (%d bytes, %d files, sha256 %s)"
                  % (sample.output, len(data), len(used), digest))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
