#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of the two seed scripts, tools/fuzz_seed_paths.py and tools/fuzz_seed_owners.py (DESIGN 1182, 1193).

Scratch files in a temporary directory; the account names are made up and the
home paths are built from pieces, so this file holds none of them whole.

  paths       a seed naming the old root is rewritten, same length, no home left, a second run a no-op; a
              seed holding a home the old root does not start: status 1 and the file left as it was (the
              re-review's N2: the check stands before the write)
  owners      a tar archive whose headers name a made-up owner (uname and gname), plain, after the harness's
              one byte, and in gzip, bzip2, xz, zstd and lz4 wrappers: rewritten to the neutral owner, the
              entries and their data the same, every header's checksum good, the name nowhere in the
              archive or the file, a second run a no-op; a wrapper the tool does not reproduce: status 2,
              the file as it was, made new with --remake-wrapper; the name in an entry's data: status 1,
              the file as it was; no name: status 2
  refusals    (the review's D3) a seed without write permission, for each script, and a tar header whose
              size field is not octal: status 2, "FILE: error: ...", no traceback, the file as it was; a
              seed with a compressed sibling made by a stand-in llvm-objcopy (SGCL_LLVM): rewritten with its
              sibling made again from it; the stand-in failing when it makes the sibling, or the sibling
              without write permission: status 2, the seed and its sibling both as they were

  tests/tools/fuzz_seed_test.py [--tools DIR] [--keep DIR]   (DIR of --tools: another copy of the two scripts)

The exit status is 0 when every case passes, 77 when a tool the cases need (zstd, lz4) is missing."""

import bz2
import gzip
import io
import lzma
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
PATHS = os.path.join(TREE, "tools", "fuzz_seed_paths.py")
OWNERS = os.path.join(TREE, "tools", "fuzz_seed_owners.py")

U = "/Us" "ers/"
OWNER = "zelmorvant"          # a made-up account
OTHER = "quillenbrook"        # another made-up account


OUTPUTS = []


def run(script, *args, env_user=OWNER, extra=None):
    env = dict(os.environ, USER=env_user, **(extra or {}))
    p = subprocess.run([sys.executable, "-I", script] + list(args), capture_output=True, text=True, env=env)
    if script == OWNERS:
        OUTPUTS.append(p.stdout + p.stderr)
    return p.returncode, p.stdout + p.stderr


def tar_of(owner, data_extra=b""):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as t:
        for name, data in (("d/a.txt", b"alpha\n" + data_extra), ("d/b", b"beta " * 300)):
            info = tarfile.TarInfo(name)
            info.size, info.mtime, info.uname, info.gname, info.uid, info.gid = len(data), 1700000000, owner, owner, 501, 20
            t.addfile(info, io.BytesIO(data))
    return buf.getvalue()


def listing(tar):
    out = []
    with tarfile.open(fileobj=io.BytesIO(tar), mode="r:") as t:
        for m in t.getmembers():
            out.append((m.name, m.size, m.mtime, m.uid, m.gid, m.uname, m.gname, t.extractfile(m).read()))
    return out


def tool(cmd, data):
    return subprocess.run(cmd, input=data, capture_output=True, check=True).stdout


def gzip6(plain):
    c = zlib.compressobj(6, zlib.DEFLATED, -15, 8)
    return (b"\x1f\x8b\x08\x08" + (1700000000).to_bytes(4, "little") + b"\x00\x03seed.tar\x00" + c.compress(plain)
            + c.flush() + zlib.crc32(plain).to_bytes(4, "little") + len(plain).to_bytes(4, "little"))


UNWRAP = {
    "plain": lambda d: d,
    "byte": lambda d: d[1:],
    "gzip": lambda d: zlib.decompressobj(31).decompress(d),
    "bzip2": bz2.decompress,
    "xz": lzma.decompress,
    "zstd": lambda d: tool(["zstd", "-dcq"], d),
    "lz4": lambda d: tool(["lz4", "-dc"], d),
}


def wrapped(kind, plain):
    return {"plain": lambda: plain, "byte": lambda: b"\x02" + plain, "gzip": lambda: gzip6(plain),
            "bzip2": lambda: bz2.compress(plain, 9), "xz": lambda: lzma.compress(plain),
            "zstd": lambda: tool(["zstd", "-qc", "--stream-size=%d" % len(plain)], plain), "lz4": lambda: tool(["lz4", "-qc"], plain)}[kind]()


def main(argv):
    global PATHS, OWNERS
    keep = None
    while argv:
        if argv[0] in ("--keep", "--tools") and len(argv) >= 2:
            if argv[0] == "--keep":
                keep = os.path.abspath(argv[1])
            else:
                PATHS = os.path.join(os.path.abspath(argv[1]), "fuzz_seed_paths.py")
                OWNERS = os.path.join(os.path.abspath(argv[1]), "fuzz_seed_owners.py")
            argv = argv[2:]
        else:
            print(__doc__.split("\n\n")[-2].strip(), file=sys.stderr)
            return 2
    if shutil.which("zstd") is None or shutil.which("lz4") is None:
        print("fuzz_seed_test: zstd or lz4 missing: skipped")
        return 77
    failures = []

    def check(name, ok, detail=""):
        print("%s %s%s" % ("PASS" if ok else "FAIL", name, "" if ok else ": " + str(detail)))
        if not ok:
            failures.append(name)

    d = keep or tempfile.mkdtemp(prefix="fuzz_seed_test_")
    try:
        os.makedirs(d, exist_ok=True)

        # paths
        root = U + OWNER + "/work/tree"
        seed = os.path.join(d, "seed.o")
        data = b"\0\1" + (root + "/tests/x.cpp").encode() + b"\0" + (root[:-3]).encode() + b"\0\2"
        open(seed, "wb").write(data)
        st, out = run(PATHS, "--old-root", root, seed)
        new = open(seed, "rb").read()
        check("paths: rewritten, same length, no home left", st == 0 and len(new) == len(data)
              and (U + OWNER).encode() not in new and b"/sgcl/." in new, out)
        st, out = run(PATHS, "--old-root", root, seed)
        check("paths: a second run changes nothing", st == 0 and open(seed, "rb").read() == new, out)
        other = os.path.join(d, "other.o")
        data = b"\0" + (root + "/x").encode() + b"\0" + (U + OTHER + "/y").encode() + b"\0"
        open(other, "wb").write(data)
        st, out = run(PATHS, "--old-root", root, other)
        check("paths: a home the old root does not start: status 1, the file left as it was",
              st == 1 and open(other, "rb").read() == data and "left as it was" in out, out)

        # owners
        plain = tar_of(OWNER)
        want = [m[:5] + ("sgcl", "sgcl") + m[7:] for m in listing(plain)]
        for kind in ("plain", "byte", "gzip", "bzip2", "xz", "zstd", "lz4"):
            f = os.path.join(d, "seed-" + kind)
            open(f, "wb").write(wrapped(kind, plain))
            st, out = run(OWNERS, f)
            new = open(f, "rb").read()
            tar = UNWRAP[kind](new)
            check("owners %s: rewritten, the entries the same, the owner neutral" % kind,
                  st == 0 and listing(tar) == want, out)
            check("owners %s: the name nowhere in the archive or the file" % kind,
                  OWNER.encode() not in tar.lower() and OWNER.encode() not in new.lower(), out)
            check("owners %s: only the owner fields and checksums changed" % kind,
                  len(tar) == len(plain) and sum(a != b for a, b in zip(tar, plain)) <= 2 * 8 * 3 + 2 * 3 * len(OWNER),
                  out)
            st, out = run(OWNERS, f)
            check("owners %s: a second run changes nothing" % kind, st == 0 and open(f, "rb").read() == new, out)
        f = os.path.join(d, "seed-gzip1")
        data = gzip.compress(plain, compresslevel=1, mtime=1700000000)
        open(f, "wb").write(data)
        st, out = run(OWNERS, f)
        check("owners: a wrapper not reproduced: status 2, the file as it was",
              st == 2 and open(f, "rb").read() == data and "--remake-wrapper" in out, out)
        st, out = run(OWNERS, "--remake-wrapper", f)
        new = open(f, "rb").read()
        check("owners: --remake-wrapper makes it new, the entries the same",
              st == 0 and listing(zlib.decompressobj(31).decompress(new)) == want and "made new" in out, out)
        f = os.path.join(d, "seed-data")
        data = tar_of(OWNER, data_extra=b"made by " + OWNER.encode() + b"\n")
        open(f, "wb").write(data)
        st, out = run(OWNERS, f)
        check("owners: the name in an entry's data: status 1, the file as it was",
              st == 1 and open(f, "rb").read() == data and "left as it was" in out, out)
        f = os.path.join(d, "seed-other")
        data = tar_of(OTHER)
        open(f, "wb").write(data)
        st, out = run(OWNERS, "--name", OWNER, f)
        check("owners: another owner is left alone", st == 0 and open(f, "rb").read() == data, out)
        st, out = run(OWNERS, f, env_user="")
        check("owners: no name: status 2", st == 2, out)
        check("owners: the name is never printed", not any(OWNER in o for o in OUTPUTS), len(OUTPUTS))

        # refusals (D3)
        def refused(name, st, out, f, data):
            check(name, st == 2 and open(f, "rb").read() == data and "Traceback" not in out
                  and (f + ": error: ") in out, out)

        f = os.path.join(d, "ro-owner.tar")
        data = tar_of(OWNER)
        open(f, "wb").write(data)
        os.chmod(f, 0o444)
        st, out = run(OWNERS, f)
        refused("refusals: owners, a seed without write permission: status 2, the file as it was", st, out, f, data)
        f = os.path.join(d, "bad-size.tar")
        h = bytearray(tar_of(OWNER))
        h[124:136] = b"zzzzzzzzzzz\0"
        h[148:156] = b" " * 8
        h[148:156] = b"%06o\0 " % sum(h[:512])
        data = bytes(h)
        open(f, "wb").write(data)
        st, out = run(OWNERS, f)
        refused("refusals: owners, a size field that is not octal: status 2, the file as it was", st, out, f, data)
        f = os.path.join(d, "ro-paths.o")
        data = b"\0" + (root + "/x").encode() + b"\0"
        open(f, "wb").write(data)
        os.chmod(f, 0o444)
        st, out = run(PATHS, "--old-root", root, f)
        refused("refusals: paths, a seed without write permission: status 2, the file as it was", st, out, f, data)

        # a stand-in llvm-objcopy: copies its input (so a sibling is the seed's own bytes), failing from call
        # SGCL_TEST_FAIL_FROM on when that is set; its calls counted in a file beside it
        llvm = os.path.join(d, "llvm")
        os.makedirs(os.path.join(llvm, "bin"))
        stand_in = os.path.join(llvm, "bin", "llvm-objcopy")
        open(stand_in, "w").write('#!/bin/sh\n'
                                  'n=$(cat "$0.count" 2>/dev/null || echo 0); n=$((n+1)); echo $n > "$0.count"\n'
                                  'if [ -n "$SGCL_TEST_FAIL_FROM" ] && [ $n -ge "$SGCL_TEST_FAIL_FROM" ]; then\n'
                                  '  echo "a made-up failure" >&2; exit 1; fi\n'
                                  'cp "$2" "$3"\n')
        os.chmod(stand_in, 0o755)

        def pair(name):
            f = os.path.join(d, name)
            data = b"\0\1" + (root + "/tests/y.cpp").encode() + b"\0"
            open(f, "wb").write(data)
            open(f + "_zlib", "wb").write(data)
            if os.path.exists(stand_in + ".count"):
                os.unlink(stand_in + ".count")
            return f, data

        f, data = pair("pair-ok.o")
        st, out = run(PATHS, "--old-root", root, f, extra={"SGCL_LLVM": llvm})
        new = open(f, "rb").read()
        check("refusals: paths with a sibling: both rewritten, the sibling made from the new seed",
              st == 0 and new != data and len(new) == len(data) and open(f + "_zlib", "rb").read() == new
              and (U + OWNER).encode() not in new, out)
        f, data = pair("pair-fail.o")
        st, out = run(PATHS, "--old-root", root, f, extra={"SGCL_LLVM": llvm, "SGCL_TEST_FAIL_FROM": "2"})
        check("refusals: paths, llvm-objcopy failing on the sibling: status 2, seed and sibling as they were",
              st == 2 and open(f, "rb").read() == data and open(f + "_zlib", "rb").read() == data
              and "Traceback" not in out and "a made-up failure" in out, out)
        f, data = pair("pair-ro.o")
        os.chmod(f + "_zlib", 0o444)
        st, out = run(PATHS, "--old-root", root, f, extra={"SGCL_LLVM": llvm})
        check("refusals: paths, a sibling without write permission: status 2, seed and sibling as they were",
              st == 2 and open(f, "rb").read() == data and open(f + "_zlib", "rb").read() == data
              and "Traceback" not in out and not [x for x in os.listdir(d) if x.endswith(".tmp")], out)
    finally:
        if not keep:
            shutil.rmtree(d, ignore_errors=True)
    print("fuzz_seed_test: %d failures" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
