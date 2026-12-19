# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The reference of big_endian and little_endian in tests/encoding/binary.cpp:
# Python's struct (the standard library, run as a program, python3 -I) reads
# the bytes the library wrote:
#
#   struct_read.py <bytes> <list>
#
# Each line of the list is "<format> <offset>", a format of struct of one
# number ('>H', '<q', '>f', ...); for each, one line of what struct.unpack_from
# reads there: an integer in decimal, a float as the 16 hex digits of the
# double it is ("nan" for a NaN, whose payload a float's widening need not
# keep).
import struct
import sys


def main():
    data = open(sys.argv[1], 'rb').read()
    for line in open(sys.argv[2]):
        fmt, offset = line.split()
        (v,) = struct.unpack_from(fmt, data, int(offset))
        if isinstance(v, float):
            print('nan' if v != v else struct.pack('>d', v).hex())
        else:
            print(v)


if __name__ == '__main__':
    main()
