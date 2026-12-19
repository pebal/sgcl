#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""That tools/overflow_ignorelist.txt takes effect, and no more, in the objects of an integer-overflow build.

    python3 -I tools/overflow_ignorelist_check.py [--ignorelist FILE] [--list-only] OBJ_OR_DIR...

Three checks:
- form: the list's sections are one, in the brace form clang 23 reads (`[{a,b}]`; a section `[a|b]` matches nothing,
  silently), and every line is a comment, a section, `fun:<glob>` or `src:<glob>`. --list-only stops here, with no
  objects: the form alone.
- no more: every `fun:` glob is read against the linkage names of every function the objects' debug information
  describes (llvm-dwarfdump; an inlined function keeps its name there, though it has no symbol), and a glob that takes
  more than one function (two qualified names once the template arguments and the parameters are taken off, a
  lambda inside a function counting as that function) is refused: an entry names one function, its overloads and its
  instantiations.
- effect: every call of a UBSan handler in the objects (llvm-objdump's relocations) is symbolized with its inlined
  frames (llvm-symbolizer); the innermost frame is the function whose code the check guards, and a frame that a
  `fun:` glob names, or whose function is defined in a file a `src:` glob names, is a check the list should have
  removed. A call at line 0 is one the compiler merged from several checks (in the trapping form, whose handlers
  end the program, the back end folds a function's calls into one, placed at line 0 of the function it lands in,
  libc++'s sort around an inlined comparator of the library): it stands for no one check and is counted apart.

The objects are those of a build with the preset agent-overflow, or of tests/fuzz/run.sh's overflow sets (a
directory is walked for `*.o`). They need debug information (`-g`, which both builds have). The `fun:` globs are
matched as clang matches them, against the mangled name, by fnmatch's `*` and `?`.

Exit status 0 when all three hold, 1 when one does not (each failure printed), 2 when the list or an object does
not read (package 1272a; docs/tools/overflow_checks.md).
"""
import argparse
import fnmatch
import json
import os
import re
import subprocess
import sys

LLVM = '/opt/homebrew/opt/llvm/bin'
RELOC = re.compile(r'^\s*([0-9a-f]+):\s+\S+\s+___ubsan_handle_(\w+)')
LINKAGE = re.compile(r'DW_AT_linkage_name\s*\("([^"]+)"\)')
SECTION = re.compile(r'^\[(?P<body>[^\]]*)\]$')


class CheckError(Exception):
    pass


def read_list(path):
    """The globs of the list: ([fun globs], [src globs]) with their line numbers, and the form's failures"""
    funs, srcs, failures, sections = [], [], [], 0
    with open(path, encoding='utf-8') as f:
        for number, raw in enumerate(f, 1):
            line = raw.strip()
            if not line or line.startswith('#'):
                continue
            m = SECTION.match(line)
            if m:
                sections += 1
                if '|' in m.group('body'):
                    failures.append('%s:%d: the section %s matches nothing in clang 23; write [{a,b}]' % (
                        path, number, line))
                continue
            kind, _, glob = line.partition(':')
            if kind == 'fun' and glob:
                funs.append((glob, number))
            elif kind == 'src' and glob:
                srcs.append((glob, number))
            else:
                failures.append('%s:%d: neither a section, fun:<glob> nor src:<glob>: %s' % (path, number, line))
    if sections != 1:
        failures.append('%s: %d sections; the list keeps its entries under one' % (path, sections))
    return funs, srcs, failures


def objects(paths):
    found = []
    for p in paths:
        if os.path.isdir(p):
            for d, _, names in os.walk(p):
                found += [os.path.join(d, n) for n in names if n.endswith('.o')]
        elif os.path.isfile(p):
            found.append(p)
        else:
            raise CheckError('%s: no object and no directory' % p)
    return sorted(found)


def run(args, text_in=None):
    r = subprocess.run(args, input=text_in, capture_output=True, text=True)
    if r.returncode != 0:
        raise CheckError('%s: %s' % (' '.join(args[:2]), r.stderr.strip()[:300]))
    return r.stdout


def linkage_names(obj):
    """The linkage names of the object's debug information: the dump (tens of MB for a unity object) filtered by grep
    before Python reads it"""
    dump = subprocess.Popen([os.path.join(LLVM, 'llvm-dwarfdump'), '--debug-info', obj], stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL)
    grep = subprocess.run(['/usr/bin/grep', '-o', 'DW_AT_linkage_name[^)]*)'], stdin=dump.stdout,
                          capture_output=True, text=True)
    dump.stdout.close()
    if dump.wait() != 0:
        raise CheckError('llvm-dwarfdump %s: exit %d' % (obj, dump.returncode))
    return set(LINKAGE.findall(grep.stdout))


def strip_nested(text, open_char, close_char):
    out, depth = [], 0
    for c in text:
        if c == open_char:
            depth += 1
        elif c == close_char and depth:
            depth -= 1
        elif not depth:
            out.append(c)
    return ''.join(out)


def function_key(demangled):
    """The qualified name of the function a name belongs to: template arguments and parameters taken off, and a
    lambda or a local class inside a function read as that function"""
    name = demangled.replace('(anonymous namespace)', 'ANON').replace('operator()', 'CALL')
    name = name.replace('operator<<', 'SHL').replace('operator>>', 'SHR').replace('operator<=>', 'CMP')
    name = name.replace('operator<', 'LT').replace('operator>', 'GT')
    name = strip_nested(name, '<', '>')
    head = name.split('(', 1)[0]
    head = head.rsplit(' ', 1)[-1]   # a return type before the name
    return head.strip()


def demangle(names):
    if not names:
        return {}
    out = run([os.path.join(LLVM, 'llvm-cxxfilt')], '\n'.join(names) + '\n').split('\n')
    return dict(zip(names, out))


def union(globs):
    """One pattern for all the globs, so that each name is matched once"""
    if not globs:
        return re.compile(r'(?!)')
    return re.compile('|'.join('(?:%s)' % fnmatch.translate(g) for g, _ in globs))


def check_no_more(funs, linkage_names):
    failures, unmatched = [], []
    any_glob = union(funs)
    names = sorted(n for n in linkage_names if any_glob.match(n))
    keys = demangle(names)
    for glob, number in funs:
        hits = [n for n in names if fnmatch.fnmatchcase(n, glob)]
        if not hits:
            unmatched.append((glob, number))
            continue
        by_key = {}
        for n in hits:
            by_key.setdefault(function_key(keys[n]), []).append(n)
        if len(by_key) > 1:
            failures.append('fun:%s (line %d) takes %d functions: %s' % (
                glob, number, len(by_key), '; '.join(sorted(by_key))))
    return failures, unmatched


def handler_frames(obj):
    """The innermost frame (function's linkage name, the file it is defined in, line) of every UBSan handler call
    in the object"""
    text = run([os.path.join(LLVM, 'llvm-objdump'), '-d', '-r', '--no-show-raw-insn', obj])
    addresses = ['0x' + m.group(1) for m in (RELOC.match(l) for l in text.split('\n')) if m]
    if not addresses:
        return []
    out = run([os.path.join(LLVM, 'llvm-symbolizer'), '--obj=' + obj, '--no-demangle', '--inlining',
               '--output-style=JSON'], '\n'.join(addresses) + '\n')
    frames = []
    for line in out.split('\n'):
        if not line.strip():
            continue
        record = json.loads(line)
        symbol = (record.get('Symbol') or [{}])[0]
        # the file the function is defined in (StartFileName), which `src:` decides by; the line's own file may be
        # another, or a header's at line 0 where the compiler merged two locations
        frames.append((symbol.get('FunctionName', ''), symbol.get('StartFileName') or symbol.get('FileName', ''),
                       symbol.get('Line', 0)))
    return frames


def check_effect(funs, srcs, objs):
    """The failures, the handler calls read, and those at line 0: one call the compiler merged from several checks
    (the trapping form's handlers end the program, and the back end folds the calls of one function into one, its
    place line 0 inside the function it was folded into), which stands for no one check and is not judged"""
    failures, calls, merged = [], 0, 0
    any_fun, any_src = union(funs), union(srcs)
    for obj in objs:
        for function, filename, line in handler_frames(obj):
            calls += 1
            if line == 0:
                merged += 1
                continue
            if not any_fun.match(function) and not any_src.match(filename):
                continue
            for glob, number in funs:
                if fnmatch.fnmatchcase(function, glob):
                    failures.append('%s: a check at %s:%d in %s, which fun:%s (line %d) names' % (
                        obj, filename, line, function, glob, number))
            for glob, number in srcs:
                if fnmatch.fnmatchcase(filename, glob):
                    failures.append('%s: a check at line %d of %s, defined in %s, which src:%s (line %d) names' % (
                        obj, line, function, filename, glob, number))
    return failures, calls, merged


def main(argv=None):
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('objects', nargs='*', help='the objects of an overflow build, or directories of them')
    ap.add_argument('--ignorelist', default=os.path.join(here, 'overflow_ignorelist.txt'))
    ap.add_argument('--list-only', action='store_true', help='the form of the list alone, no objects')
    a = ap.parse_args(argv)
    try:
        funs, srcs, failures = read_list(a.ignorelist)
        if a.list_only:
            for f in failures:
                print('form: ' + f)
            print('overflow_ignorelist_check: %d fun and %d src entries, %d failures of form' % (
                len(funs), len(srcs), len(failures)))
            return 1 if failures else 0
        objs = objects(a.objects)
        if not objs:
            raise CheckError('no object given')
        linkage = set()
        for obj in objs:
            linkage.update(linkage_names(obj))
        more, unmatched = check_no_more(funs, linkage)
        effect, calls, merged = check_effect(funs, srcs, objs)
    except (OSError, CheckError, ValueError) as e:
        print('overflow_ignorelist_check: %s' % e, file=sys.stderr)
        return 2
    for f in failures:
        print('form: ' + f)
    for f in more:
        print('more: ' + f)
    for f in effect:
        print('effect: ' + f)
    for glob, number in unmatched:
        print('unmatched: fun:%s (line %d) names no function of these objects' % (glob, number))
    print('overflow_ignorelist_check: %d objects, %d functions described, %d handler calls (%d merged, at line 0, '
          'not judged); %d fun and %d src entries, %d unmatched; %d failures of form, %d of more, %d of effect' % (
              len(objs), len(linkage), calls, merged, len(funs), len(srcs), len(unmatched), len(failures), len(more),
              len(effect)))
    return 1 if failures or more or effect else 0


if __name__ == '__main__':
    sys.exit(main())
