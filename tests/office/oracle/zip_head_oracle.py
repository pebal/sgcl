# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The zip oracle of tests/office/encryption.cpp's mimetype test: Python's
# zipfile (the standard library, run as a program, python3 -I) reads each
# file given and prints one line a file of what it finds of the first
# entry: its name, its method (0: stored), the length of the extra field of
# its local header (zipfile's own reading of the local header,
# structFileHeader at the entry's header_offset), the offset of the
# local header and the entry's data in hex, or "error <why>":
#
#   zip_head_oracle.py <file>...
#   -> mimetype 0 0 0 6170706c...
import struct
import sys
import zipfile


def first_entry(path):
    with zipfile.ZipFile(path) as z:
        info = z.infolist()[0]
        with open(path, 'rb') as f:
            f.seek(info.header_offset)
            head = struct.unpack(zipfile.structFileHeader, f.read(zipfile.sizeFileHeader))
        extra = head[zipfile._FH_EXTRA_FIELD_LENGTH]
        data = z.read(info)
        return '%s %d %d %d %s' % (info.filename, info.compress_type, extra, info.header_offset, data.hex())


def main():
    for path in sys.argv[1:]:
        try:
            print(first_entry(path))
        except Exception as e:
            print('error %s' % e)


main()
