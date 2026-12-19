# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The compound file oracle of tests/encoding/compound_file.cpp (olefile, run
# as a program from the scratch venv ~/Programming/oracles/venv-g14,
# python3 -I):
#
#   cfb_oracle.py list <file>    every storage and stream, one a line, sorted
#                                by path: path ('/' between the names, each
#                                character outside printable ASCII as \xNN or
#                                \uNNNN), "storage" or "stream", the size,
#                                the SHA-256 of a stream's bytes in hex
#   cfb_oracle.py strict <file>  the same, olefile told to raise on every
#                                defect it finds that makes the file
#                                incorrect (raise_defects=DEFECT_INCORRECT;
#                                by default it raises on fatal ones alone and
#                                reads an incomplete sector as it lies)
import hashlib
import sys

import olefile


def shown(name):
    out = []
    for c in name:
        o = ord(c)
        if 0x20 <= o < 0x7F and c != '\\':
            out.append(c)
        elif o < 0x100:
            out.append('\\x%02x' % o)
        elif o < 0x10000:
            out.append('\\u%04x' % o)
        else:
            out.append('\\U%08x' % o)
    return ''.join(out)


def main():
    if len(sys.argv) != 3 or sys.argv[1] not in ('list', 'strict'):
        print('usage: cfb_oracle.py list|strict <file>')
        sys.exit(2)
    if sys.argv[1] == 'strict':
        ole = olefile.OleFileIO(sys.argv[2], raise_defects=olefile.DEFECT_INCORRECT)
    else:
        ole = olefile.OleFileIO(sys.argv[2])
    rows = []
    for parts in ole.listdir(streams=True, storages=True):
        path = '/'.join(shown(p) for p in parts)
        if ole.get_type(parts) == olefile.STGTY_STREAM:
            data = ole.openstream(parts).read()
            rows.append((path, 'stream %d %s' % (len(data), hashlib.sha256(data).hexdigest())))
        else:
            rows.append((path, 'storage 0'))
    rows.sort()
    for path, what in rows:
        print('%s\t%s' % (path, what))


main()
