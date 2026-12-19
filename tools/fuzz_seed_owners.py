#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""An account's name rewritten out of the owner fields of tar fuzz seeds (DESIGN 1193).

A tar archive made on a machine names the owner of each entry: the ustar
header's user name (uname, 32 bytes at offset 265) and group name (gname, 32
bytes at offset 297). An archive made by bsdtar in a work tree carries the
account's name there, in every header (an entry, its AppleDouble ._ entry, its
PAX extended header), and so does every seed made from it, plain or inside a
compressed wrapper, where no search of the file's own bytes sees it. The
companion of tools/fuzz_seed_paths.py, which rewrites a home path.

  tools/fuzz_seed_owners.py [--name NAME] [--remake-wrapper] FILE ...

NAME is the account's name to remove (the environment's USER when not given;
it is written nowhere, and the script never prints it). It becomes NEUTRAL,
"sgcl", in every header whose uname or gname is exactly NAME, and the
header's checksum is written again in the layout the old one had (its digits
and terminators). A FILE is a tar archive, a tar_wrapped harness's input (one
byte choosing a wrapper, then the archive), or an archive inside a gzip, bzip2,
xz, zstd or lz4 wrapper, told by its first bytes.

The wrapper is made again around the rewritten archive by the tool that made
it: gzip by zlib at level 6 with the old header's fields (flags, time, extra
flags, system, file name), bzip2 at level 9, xz at its default, zstd and lz4 by
their command-line tools at their defaults (zstd told the archive's size, as it
knows it when it reads a file, so the frame names it). Before it touches a file
the script asserts that this tool makes the old wrapper exactly from the old
archive; a wrapper it does not reproduce is refused unless --remake-wrapper is
given, which makes it new, a valid frame of the same archive whose bytes differ
from the old: the harness's reach over it is then the check (DESIGN 1193). The
six seeds below all reproduced.

What it asserts before it writes: the rewritten archive differs from the old
only in the uname and gname fields it rewrote and in those headers' checksums,
every rewritten header's checksum holds, NAME stands nowhere in the archive or
in the new file's own bytes (in any case), the new wrapper unwraps to the new
archive, and a second run changes nothing. A file it cannot clean (NAME in a
place other than those fields: a PAX record, a long name, the data) is left as
it was, exit status 1. The new bytes are written to a temporary file beside
FILE and put in its place by one rename, so a file is either the old one or
the new one whole. Exit status: 0 done, 1 a file left as it was (NAME outside
the owner fields), 2 a bad call or a file the script cannot handle, the run
stopping at it and the file untouched: no such file, a file it cannot read or
write (no write permission: refused before anything is made), no archive
found, a header that does not read (a size field that is not octal), a wrapper
not reproduced, a tool missing. Each such end prints "FILE: error: <reason>"
on the standard error, never a traceback (DESIGN 1193, the review's D3).

The seeds rewritten so (DESIGN 1193): tests/compress/fuzz/seeds/tar_wrapped/
plain_to_xz, plain_to_zstd, tar.gz, tar.bz2, tar.lz4 and tar.zst."""

import bz2
import lzma
import os
import shutil
import struct
import subprocess
import sys
import zlib

NEUTRAL = b"sgcl"
BLOCK = 512
FIELDS = ((265, 32), (297, 32))   # uname, gname
CHECKSUM = (148, 8)


class Refused(Exception):
    pass


def run(cmd, data):
    try:
        p = subprocess.run(cmd, input=data, capture_output=True, check=False)
    except OSError:
        raise Refused("%s is not there" % cmd[0])
    if p.returncode != 0:
        raise Refused("%s failed" % " ".join(cmd))
    return p.stdout


# ---------------------------------------------------------------- the wrappers

def gzip_parts(data):
    """(the header up to the deflate stream, its fields) of a gzip member written by gzip or zlib."""
    flags = data[3]
    at = 10
    if flags & 4:
        at += 2 + struct.unpack("<H", data[at:at + 2])[0]
    for bit in (8, 16):
        if flags & bit:
            at = data.index(b"\0", at) + 1
    if flags & 2:
        at += 2
    return data[:at]


def gzip_make(header, plain):
    c = zlib.compressobj(6, zlib.DEFLATED, -15, 8)
    return header + c.compress(plain) + c.flush() + struct.pack("<II", zlib.crc32(plain), len(plain) & 0xffffffff)


WRAPPERS = (
    ("gzip", b"\x1f\x8b\x08", lambda d: zlib.decompressobj(31).decompress(d),
     lambda old, plain: gzip_make(gzip_parts(old), plain)),
    ("bzip2", b"BZh", bz2.decompress, lambda old, plain: bz2.compress(plain, 9)),
    ("xz", b"\xfd7zXZ\x00", lzma.decompress, lambda old, plain: lzma.compress(plain, lzma.FORMAT_XZ)),
    ("zstd", b"\x28\xb5\x2f\xfd", lambda d: run(["zstd", "-dcq"], d), lambda old, plain: run(["zstd", "-qc", "--stream-size=%d" % len(plain)], plain)),
    ("lz4", b"\x04\x22\x4d\x18", lambda d: run(["lz4", "-dc"], d), lambda old, plain: run(["lz4", "-qc"], plain)),
)


# ---------------------------------------------------------------- the archive

def checksum_ok(h):
    field = h[CHECKSUM[0]:CHECKSUM[0] + CHECKSUM[1]]
    digits = field.split(b"\0")[0].strip(b" ")
    if not digits or any(c not in b"01234567" for c in digits):
        return False
    return int(digits, 8) == sum(h[:CHECKSUM[0]]) + 8 * 32 + sum(h[CHECKSUM[0] + CHECKSUM[1]:])


def with_checksum(h):
    """The header with its checksum written again in the layout of the old field."""
    old = h[CHECKSUM[0]:CHECKSUM[0] + CHECKSUM[1]]
    digits = len(old.split(b"\0")[0].strip(b" "))
    value = sum(h[:CHECKSUM[0]]) + 8 * 32 + sum(h[CHECKSUM[0] + CHECKSUM[1]:])
    lead = len(old) - len(old.lstrip(b" "))
    text = b" " * lead + b"%0*o" % (digits, value)
    field = text + old[len(text):]
    assert len(field) == CHECKSUM[1]
    return h[:CHECKSUM[0]] + field + h[CHECKSUM[0] + CHECKSUM[1]:]


def is_header(h):
    return len(h) == BLOCK and h[257:262] == b"ustar" and checksum_ok(h)


def rewrite_tar(tar, name):
    """(the rewritten archive, [(header offset, [field offsets])]) walking the headers and skipping their data."""
    out = bytearray(tar)
    done = []
    at = 0
    while at + BLOCK <= len(tar):
        h = tar[at:at + BLOCK]
        if h == bytes(BLOCK):
            at += BLOCK
            continue
        if not is_header(h):
            raise Refused("no tar header at byte %d" % at)
        fields = []
        for off, n in FIELDS:
            if h[off:off + n].split(b"\0")[0] == name:
                h = h[:off] + NEUTRAL.ljust(n, b"\0") + h[off + n:]
                fields.append(off)
        if fields:
            h = with_checksum(h)
            assert checksum_ok(h)
            out[at:at + BLOCK] = h
            done.append((at, fields))
        size = h[124:136].split(b"\0")[0].strip(b" ")
        if any(c not in b"01234567" for c in size):
            raise Refused("the tar header at byte %d has a size field that is not octal" % at)
        size = int(size or b"0", 8)
        at += BLOCK + (size + BLOCK - 1) // BLOCK * BLOCK
    return bytes(out), done


def changed_only_there(old, new, done):
    allowed = bytearray(len(old))
    for at, fields in done:
        for off in [CHECKSUM[0]] + fields:
            n = CHECKSUM[1] if off == CHECKSUM[0] else 32
            allowed[at + off:at + off + n] = b"\1" * n
    return len(old) == len(new) and all(a == b or allowed[i] for i, (a, b) in enumerate(zip(old, new)))


# ---------------------------------------------------------------- a file

def split(data):
    """(kind, prefix, archive, wrapper) of a seed: a plain archive, a harness input (one byte, then the archive), or
    a wrapped archive."""
    for kind, magic, unwrap, make in WRAPPERS:
        if data.startswith(magic):
            return kind, b"", unwrap(data), (unwrap, make)
    if is_header(data[:BLOCK]):
        return "tar", b"", data, None
    if is_header(data[1:1 + BLOCK]):
        return "tar after one byte", data[:1], data[1:], None
    raise Refused("no tar archive and no known wrapper")


def clean(data, name, remake):
    """(the new bytes, a line saying what was done)."""
    kind, prefix, tar, wrapper = split(data)
    if wrapper is not None:
        unwrap, make = wrapper
        if make(data, tar) != data:
            if not remake:
                raise Refused("%s does not make the old wrapper again from its archive (--remake-wrapper makes it new)"
                              % kind)
            how = "made new (the old %s wrapper not reproduced)" % kind
        else:
            how = "made again (the old %s wrapper reproduced first)" % kind
    new_tar, done = rewrite_tar(tar, name)
    assert changed_only_there(tar, new_tar, done)
    if wrapper is not None:
        new = make(data, new_tar)
        assert unwrap(new) == new_tar
    else:
        new = prefix + new_tar
        how = "no wrapper"
    low = name.lower()
    if low in new_tar.lower() or low in new.lower():
        raise LeftThere("the name stands in the archive outside the uname and gname fields")
    again, more = rewrite_tar(new_tar, name)
    assert again == new_tar and not more
    return new, "%s: %d headers rewritten, wrapper %s" % (kind, len(done), how)


class LeftThere(Exception):
    pass


def replace_with(path, data):
    """path's bytes become data, by a temporary file beside it renamed over it; a file without write permission is
    refused first (a rename would replace it all the same). The temporary file is removed on any failure."""
    if not os.access(path, os.W_OK):
        raise PermissionError("no permission to write it")
    tmp = path + ".fuzz_seed_owners.tmp"
    try:
        with open(tmp, "wb") as f:
            f.write(data)
        shutil.copymode(path, tmp)
        os.replace(tmp, path)
    except OSError:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise


def main(argv):
    name = os.environ.get("USER", "")
    remake = False
    files = []
    i = 0
    while i < len(argv):
        if argv[i] == "--name" and i + 1 < len(argv):
            name = argv[i + 1]
            i += 2
            continue
        if argv[i] == "--remake-wrapper":
            remake = True
        elif argv[i].startswith("-"):
            print(__doc__.split("\n\n")[1], file=sys.stderr)
            return 2
        else:
            files.append(argv[i])
        i += 1
    if not files or not name:
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    left = 0
    for path in files:
        try:
            with open(path, "rb") as f:
                data = f.read()
            new, said = clean(data, name.encode(), remake)
        except OSError as e:
            print("%s: error: %s" % (path, e), file=sys.stderr)
            return 2
        except Refused as e:
            print("%s: error: %s" % (path, e), file=sys.stderr)
            return 2
        except LeftThere as e:
            left += 1
            print("%s: error: %s; the file is left as it was" % (path, e))
            continue
        if new != data:
            try:
                replace_with(path, new)
            except OSError as e:
                print("%s: error: %s; the file is left as it was" % (path, e), file=sys.stderr)
                return 2
        print("%s: %s, %d bytes" % (path, said, len(new)))
    return 1 if left else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
