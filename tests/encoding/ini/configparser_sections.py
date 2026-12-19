# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The live reference of ini::to_string in tests/encoding/ini.cpp: Python's
# configparser as ini.h's dialect states it and tools/ini_oracle.py reads it
# (RawConfigParser, strict, no interpolation, keys in their case, comments
# on lines of their own, empty_lines_in_values; Python 3.12 to 3.15, the
# versions whose rows were compared; run as a program, python3 -I) reads
# each document the writer wrote today:
#
#   configparser_sections.py <documents>
#
# The documents in the corpus form ("#%%% <name>" before each, "#%%% end"
# after the last); for each, one line "<name>\t<sections>": each section in
# order as [name] and its keys in order as key=value; (the keys before the
# first header as the section []; \xNN for bytes outside printable ASCII and
# for ';', '[', ']', '=' and '\'), or "error <why>".
import sys

if not (3, 12) <= sys.version_info[:2] <= (3, 15):
    sys.exit('configparser_sections.py: Python %s is not a configparser compared with the oracle\'s: run 3.12 to 3.15'
             % sys.version.split()[0])

import configparser

GLOBAL = '\x01global'


def escape(s):
    out = ''
    for b in s.encode('utf-8'):
        if 0x20 <= b < 0x7F and b not in b';[]=\\':
            out += chr(b)
        else:
            out += '\\x%02x' % b
    return out


def parser():
    p = configparser.RawConfigParser(strict=True, empty_lines_in_values=True, interpolation=None,
                                     default_section='\x00none', comment_prefixes=('#', ';'),
                                     inline_comment_prefixes=None, allow_no_value=False)
    p.optionxform = str
    return p


def read(text):
    p = parser()
    try:
        p.read_string(text)
    except configparser.MissingSectionHeaderError:
        # ini.h's keys before the first header are the section "", which
        # configparser refuses: read under a header of a name no text has
        p = parser()
        try:
            p.read_string('[' + GLOBAL + ']\n' + text)
        except configparser.Error as e:
            return 'error %s' % type(e).__name__
    except configparser.Error as e:
        return 'error %s' % type(e).__name__
    out = ''
    for s in p.sections():
        out += '[' + escape('' if s == GLOBAL else s) + ']'
        for k, v in p.items(s):
            out += escape(k) + '=' + escape(v) + ';'
    return out


def cases(path):
    data = open(path, 'rb').read().decode('utf-8')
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
        print('%s\t%s' % (name, read(t)))


if __name__ == '__main__':
    main()
