# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The live reference of toml::to_string in tests/encoding/toml.cpp: Python's
# tomllib (TOML 1.0: Python 3.11 to 3.14, as tools/toml_oracle.py says; run
# as a program, python3.N -I) reads each document the writer wrote today:
#
#   tomllib_values.py <documents>
#
# The documents in the corpus form ("#%%% <name>" before each, "#%%% end"
# after the last); for each, one line "<name>\t<value>", the value in the
# form of tools/toml_oracle.py (s"text" a string, \xNN for bytes outside
# printable ASCII, i an integer, f the 16 hex digits of a float's bits or
# f-nan, b1 or b0, O an offset date-time as Unix seconds and microseconds,
# L a local date-time, D a local date, T a local time, [ ] an array, { } a
# table with its keys sorted by their UTF-8 bytes), or "error <why>".
import sys

if not (3, 11) <= sys.version_info[:2] <= (3, 14):
    sys.exit('tomllib_values.py: Python %s reads TOML 1.1, not the TOML 1.0 the library writes: run it with 3.11 to 3.14'
             % sys.version.split()[0])

import datetime
import math
import struct
import tomllib


def text(s):
    out = '"'
    for b in s.encode('utf-8'):
        c = chr(b)
        if c in '"\\':
            out += '\\' + c
        elif 0x20 <= b < 0x7F:
            out += c
        else:
            out += '\\x%02x' % b
    return out + '"'


def dump(v):
    if isinstance(v, bool):
        return 'b1' if v else 'b0'
    if isinstance(v, int):
        return 'i%d' % v
    if isinstance(v, float):
        return 'f-nan' if math.isnan(v) else 'f' + struct.pack('>d', v).hex()
    if isinstance(v, str):
        return 's' + text(v)
    if isinstance(v, datetime.datetime):
        if v.tzinfo is not None:
            delta = v - datetime.datetime(1970, 1, 1, tzinfo=datetime.timezone.utc)
            return 'O%d.%06d' % (delta.days * 86400 + delta.seconds, delta.microseconds)
        return 'L%04d-%02d-%02dT%02d:%02d:%02d.%06d' % (v.year, v.month, v.day, v.hour, v.minute, v.second, v.microsecond)
    if isinstance(v, datetime.date):
        return 'D%04d-%02d-%02d' % (v.year, v.month, v.day)
    if isinstance(v, datetime.time):
        return 'T%02d:%02d:%02d.%06d' % (v.hour, v.minute, v.second, v.microsecond)
    if isinstance(v, list):
        return '[ ' + ''.join(dump(x) + ' ' for x in v) + ']'
    if isinstance(v, dict):
        return '{ ' + ''.join(text(k) + '=' + dump(v[k]) + ' ' for k in sorted(v, key=lambda k: k.encode('utf-8'))) + '}'
    raise TypeError(type(v))


def cases(path):
    data = open(path, 'rb').read().decode('utf-8', errors='surrogateescape')
    at = data.find('#%%% ')
    while at >= 0:
        nl = data.index('\n', at)
        name = data[at + 5:nl]
        nxt = data.find('\n#%%% ', nl)
        if nxt < 0 or name == 'end':
            return
        yield name, data[nl + 1:nxt + 1]
        at = nxt + 1


def main():
    for name, t in cases(sys.argv[1]):
        try:
            value = dump(tomllib.loads(t))
        except (tomllib.TOMLDecodeError, ValueError, OverflowError, UnicodeError) as e:
            value = 'error %s' % str(e).replace('\n', ' ').replace('\t', ' ')
        print('%s\t%s' % (name, value))


if __name__ == '__main__':
    main()
