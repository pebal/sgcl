#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The memo of one unit's output, shared by tools/rules_lint.py, tools/gcc_check.py and tools/include_cleaner.py
(DESIGN 1341): a run over the whole tree looks every unit up, runs only the units whose inputs changed, and hands
the driver every unit's output, stored or new, so that the driver's join, the baseline and the marks are read whole
and the run's result is the result of a run without the memo.

What a unit's output depends on, and so its key:
  - the check's own identity: a name, its version, the hash of the binary it runs (the rules lint's clang tool,
    GCC, clang-include-cleaner) and any argument the driver adds (salt);
  - the unit's exact command (every -D, -I, -isystem, the plugin's and the tool's arguments);
  - the toolchain's identity: the SDK (its SDKSettings.json) and the compiler's version, standing for every file
    under the SDK and under the compiler's own directories (`toolchain_dirs`), which the walk does not read;
  - every file the unit can read: its #include, #include_next and #import lines followed through every branch of
    #if, in the including file's directory (a quoted name) and in every directory the command gives with -I,
    -iquote, -isystem or -idirafter — every directory that holds the name, not only the first the compiler takes
    — and the names `__has_include` probes, each found file keyed by its path and the hash of its content.
    A directory of -isystem outside the toolchain's (Homebrew's libraries of the oracles) is read as the tree is,
    file by file: an oracle's header changes no compiler's version (DESIGN 1344, correction 2).
A file appearing or vanishing in any directory a name is searched in changes the set of files found, and so the key.

A computed #include of one macro alone (tests/types.h's `#include SGCL_TEST_MODULE_HEADER`) is followed to the file
the command's -D names, and names nothing where the command leaves the macro undefined (the line then lies in a branch
the compiler skips, or the unit would not compile), both unless a file of the walk defines or undefines that macro
itself; the files of -include and -imacros are walked first. A unit whose walk meets any other computed #include, an
#embed or a __has_embed is never memoized: no walk of the text can name what it reads; nor one whose walk meets a
line the compiler could take as such a directive in a form the walk does not read (the rule above HIDDEN), so a hit
is a proof. The key is a sha256; the stored value is the unit's output as the
driver reads it (JSON), compressed, written under a temporary name and renamed, so a killed run leaves a miss and
never half an output. A hit renews the entry's time; `prune` removes the entries no run used for `PRUNE_DAYS`.
`verify` re-runs a sample of the hits without the memo: an output that differs from the stored one means a key that
missed an input or a check that is not deterministic, and the memo is dropped whole (`drop`).

  python3 -I tools/unit_memo.py --stats DIR          the entries of a memo directory, their size and age
  python3 -I tools/unit_memo.py --prune DIR [DAYS]   the entries no run used for DAYS days (14) removed
"""

import hashlib
import json
import os
import random
import re
import subprocess
import sys
import time
import zlib

VERSION = 1
PRUNE_DAYS = 14
MARKER = 'unit_memo.json'
ENTRY = re.compile(r'^[0-9a-f]{64}\.memo$')

# The walk's rule (DESIGN 1379). In a text read as the compiler's first two phases leave it (a byte-order mark
# before its first character dropped, every line splice removed), the walk READS a line only in this form: white
# space (space, tab, form feed, vertical tab) or nothing, `#`, white space or nothing, then one of
#   - `include`, `include_next` or `import`, white space or nothing, and a quoted or bracketed name or one macro's
#     name alone (INCLUDE);
#   - `define` or `undef`, white space, and the macro's name (DEFINE);
# and it reads `__has_include` and `__has_include_next` followed by white space, `(`, white space and such a name
# (PROBE). EVERY other line the compiler could take as a directive that brings in a file or defines or removes a
# macro leaves the text opaque, so the unit is never a hit (HIDDEN, INCLUDE's last group, EMBED):
#   - the sign `#`, `%:` or `??=` after nothing but white space and comments on its line (a comment's end is
#     taken wherever it stands), followed by white space and comments and one of the names include,
#     include_next, import, embed, define, undef, unless the line is in the read form: so a comment before the
#     sign, a comment between the sign and the name, or a sign other than `#` (the digraph; the trigraph, a
#     sign only where trigraphs are on);
#   - an include whose name is followed by anything but white space and a name the walk reads (a comment, for
#     one), and a define or undef whose name is not followed by white space and the macro's name;
#   - every `#embed` and `__has_embed`; `__has_include` or `__has_include_next` with a comment before its `(`, or
#     anything but a quoted or bracketed name inside its parentheses;
#   - the trigraph `??/` ending a line (a splice where trigraphs are on);
#   - the pragmas that make the compiler read another file: `include_alias` (redirects a later #include) and
#     `GCC dependency` (reads another file's date).
# The rule's second sentence, on the characters: the walk reads only a text whose every character the rule
# accounts for. A text holding a NUL byte anywhere is opaque (both compilers ignore a NUL as white space, with a
# warning, wherever it stands); so is a text with any of the nine trigraphs on a line the walk reads (an include or a
# probe: the name it reads is not the name the compiler reads where trigraphs are on), and a -D value holding one.
# Trigraphs are taken as on, as a command may turn them on, and the walk is exact for them: phase 1 turns the nine
# into `#`, `\` and seven punctuators, none of them white space, a comment's mark or an identifier's character, so a
# trigraph changes what the walk reads only as a sign (`??=`), as a splice (`??/` ending a line) or inside a line it
# reads, each of which leaves the text opaque. Every other character's part comes from the compilers' answers held
# by unit_memo_test case 21 (every byte, the Unicode white spaces, before the sign, after it, inside the name and
# after the name), made by tools/unit_memo_alphabet.py.
# A line the compiler takes as no such directive changes nothing: a sign after a token of the line, the
# directive's name run into the next word (`#defineX`, also after a splice), a character after the sign that is
# neither white space nor the name's first (U+FEFF past the text's start is no white space, C++ [lex.phases] 1, 3).
_WS = r'[ \t\f\v]'
_COMMENT = r'/\*(?:[^*]|\*(?!/))*\*/'              # a comment, over several lines too
_GAP = r'(?:%s|%s)*' % (_WS, _COMMENT)              # white space and comments
_NAMES = r'(?:include_next|include|import|embed|define|undef)\b'
# #include, #include_next, #import: a quoted or bracketed name, one macro's name alone on the line, or anything else
INCLUDE = re.compile(r'^%s*#%s*(?:include_next|include|import)\b%s*(?:"([^"\n]+)"|<([^>\n]+)>|'
                     r'([A-Za-z_]\w*)%s*(?://[^\n]*|/\*[^\n]*)?$|([^\n]))' % (_WS, _WS, _WS, _WS), re.M)
DEFINE = re.compile(r'^%s*#%s*(?:define|undef)%s+([A-Za-z_]\w*)' % (_WS, _WS, _WS), re.M)
PROBE = re.compile(r'__has_include(?:_next)?\s*\(\s*(?:"([^"\n]+)"|<([^>\n]+)>|([^)\s]))')
EMBED = re.compile(r'^%s*#%s*embed\b|__has_embed\b' % (_WS, _WS), re.M)
HIDDEN = re.compile(
    r'(?:^%(ws)s*(?:%%:|\?\?=)|\*/%(ws)s*(?:#|%%:|\?\?=))%(gap)s%(names)s'   # a comment before the sign, %:, ??=
    r'|^%(ws)s*#%(ws)s*%(comment)s%(gap)s%(names)s'                          # a comment after the #
    r'|^%(ws)s*#%(ws)s*(?:define|undef)\b(?!%(ws)s+[A-Za-z_])'               # a define or undef not read
    r'|__has_include(?:_next)?\b\s*%(comment)s(?:\s|%(comment)s)*\('        # a probe's ( after a comment
    r'|\?\?/%(ws)s*$'                                                        # a trigraph splice
    r'|\binclude_alias\b|\b(?:GCC|clang)(?:%(ws)s|%(comment)s)+dependency\b' # pragmas naming a file
    % {'ws': _WS, 'gap': _GAP, 'comment': _COMMENT, 'names': _NAMES}, re.M)
# The nine trigraphs (C++14 [lex.trigraph]; replaced in phase 1 where a command turns them on)
TRIGRAPH = re.compile(r"\?\?[=/'()!<>-]")
# A line splice (a backslash ending a line, white space after it as clang and GCC accept): the text is also read
# with every splice removed, so that `#inc\` newline `lude "x.h"` is read as the compiler reads it
SPLICE = re.compile(r'\\[ \t\f\v\r]*\n')
# The variables of the environment the compilers, xcrun and the tools' messages read (the include paths, the SDK,
# the deployment target, clang's override, GCC's own search, the language of GCC's messages); none or a value,
# each one in every key, so a run in another environment is another check.
ENVIRONMENT = ('CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH', 'OBJC_INCLUDE_PATH', 'OBJCPLUS_INCLUDE_PATH',
               'SDKROOT', 'DEVELOPER_DIR', 'MACOSX_DEPLOYMENT_TARGET', 'CCC_OVERRIDE_OPTIONS', 'GCC_EXEC_PREFIX',
               'COMPILER_PATH', 'GCC_COLORS', 'LANG', 'LC_ALL', 'LC_MESSAGES', 'LC_CTYPE')


def scan_text(text):
    """What a text includes: ([(quoted, name)], [the macros a computed #include names alone], whether it reads
    something else no walk can name (another computed #include or __has_include, an #embed or __has_embed, a
    directive `HIDDEN` names), the macros it #defines or #undefs). A byte-order mark at its start is no character of
    the text. A text with line splices is read with them removed, as the compiler reads it after phase 2, which
    decides what is opaque; the names and macros of its reading as written are taken too (more than the compiler
    reads, never less)."""
    if text.startswith('\ufeff'):
        text = text[1:]
    if '\\' not in text:
        return _scan_one(text)
    joined = SPLICE.sub('', text)
    out = _scan_one(joined)
    if joined != text:
        written = _scan_one(text)
        out = (out[0] + written[0], out[1] + written[1], out[2], out[3] | written[3])
    return out


def _trigraph_on_line(text, m):
    """Whether a trigraph stands on the lines a match spans (a name may end in one: `<a??>b.h>` reads `a??`)."""
    start = text.rfind('\n', 0, m.start()) + 1
    end = text.find('\n', m.end())
    return TRIGRAPH.search(text, start, len(text) if end < 0 else end) is not None


def _scan_one(text):
    names, macros, opaque = [], [], '\0' in text
    tri = '??' in text
    for m in INCLUDE.finditer(text):
        if m.group(3):
            macros.append(m.group(3))
        elif m.group(4):
            opaque = True
        else:
            names.append((m.group(1) is not None, m.group(1) or m.group(2)))
        if tri and _trigraph_on_line(text, m):
            opaque = True
    if '__has_include' in text:
        for m in PROBE.finditer(text):
            if m.group(3):
                opaque = True
            else:
                names.append((m.group(1) is not None, m.group(1) or m.group(2)))
            if tri and _trigraph_on_line(text, m):
                opaque = True
    if 'embed' in text and EMBED.search(text):
        opaque = True
    if not opaque and HIDDEN.search(text):
        opaque = True
    defined = set(DEFINE.findall(text)) if '#' in text and 'def' in text else set()
    return names, macros, opaque, defined


def parse_includes(text):
    """The names a text includes or probes, [(quoted, name)], and whether it reads something no walk of its text
    alone can name (a computed #include, which `IncludeWalk.closure` resolves only through the command's -D)."""
    names, macros, opaque, _ = scan_text(text)
    return names, opaque or bool(macros)


def defines(args):
    """The macros a command defines, {name: value}: -DNAME=VALUE, -D NAME=VALUE, -DNAME (1), -UNAME removing."""
    out = {}
    i = 0
    while i < len(args):
        a = args[i]
        if a in ('-D', '-U') and i + 1 < len(args):
            a, i = a + args[i + 1], i + 1
        if a.startswith('-D') and len(a) > 2:
            name, _, value = a[2:].partition('=')
            out[name] = value if '=' in a else '1'
        elif a.startswith('-U') and len(a) > 2:
            out.pop(a[2:], None)
        i += 1
    return out


def forced_includes(args):
    """The files a command includes before the unit's first line: -include FILE, -imacros FILE."""
    out = []
    for i, a in enumerate(args):
        for flag in ('-include', '-imacros'):
            if a == flag and i + 1 < len(args):
                out.append(args[i + 1])
            elif a.startswith(flag) and len(a) > len(flag) and flag == '-include' and not a.startswith('-include-'):
                out.append(a[len(flag):])
            elif a.startswith(flag) and len(a) > len(flag) and flag == '-imacros':
                out.append(a[len(flag):])
    return out


def macro_include(value):
    """(quoted, name) of a macro's value that names a file ("x.h" or <x.h>), else None."""
    v = value.strip()
    if len(v) > 2 and v[0] == '"' and v[-1] == '"' and '"' not in v[1:-1]:
        return True, v[1:-1]
    if len(v) > 2 and v[0] == '<' and v[-1] == '>' and '>' not in v[1:-1]:
        return False, v[1:-1]
    return None


def file_hash(path, cache):
    """The sha256 of a file's content, once per run."""
    h = cache.get(path)
    if h is None:
        try:
            with open(path, 'rb') as f:
                h = hashlib.sha256(f.read()).hexdigest()
        except OSError:
            h = 'unreadable'
        cache[path] = h
    return h


def binary_identity(path):
    """The hash of a program's file (the tool, the compiler): a rebuilt tool or an upgraded compiler is another
    check. The real path is followed, so a Homebrew link names the version it points at."""
    real = os.path.realpath(path)
    return {'path': real, 'sha256': file_hash(real, {})}


def sdk_path():
    try:
        r = subprocess.run(['xcrun', '--show-sdk-path'], capture_output=True, text=True)
    except OSError:
        return ''
    return r.stdout.strip() if r.returncode == 0 else ''


def compiler_sysroot(cxx):
    """The system root a compiler reads when its command names none: Homebrew's GCC was configured with the
    Command Line Tools' SDK, which is not xcrun's (`-print-sysroot`; '' where it reports none)."""
    try:
        r = subprocess.run([cxx, '-print-sysroot'], capture_output=True, text=True)
    except OSError:
        return ''
    return r.stdout.strip() if r.returncode == 0 else ''


def environment():
    """The values of `ENVIRONMENT` in this process, which the checks' processes inherit (None for an unset one)."""
    return {v: os.environ.get(v) for v in ENVIRONMENT}


def toolchain_identity(compiler_dirs=(), sdk=None):
    """What stands for the files of the SDK and of the compiler's own directories: the SDK's real path and its
    SDKSettings.json, and each compiler directory's real path (Homebrew's Cellar names the version). `sdk`: the SDK
    the check's compiler reads, xcrun's when None."""
    sdk = sdk_path() if sdk is None else sdk
    out = {'sdk': os.path.realpath(sdk) if sdk else ''}
    if sdk:
        out['sdk_settings'] = file_hash(os.path.join(sdk, 'SDKSettings.json'), {})
    out['compiler_dirs'] = sorted(os.path.realpath(d) for d in compiler_dirs if d)
    return out


def toolchain_dirs(compiler_dirs=(), sdk=None):
    """The directories whose files the toolchain's identity stands for: the SDK (by its link and its real path) and
    the compiler's own. A directory of -isystem under one of them is not read; any other is. `sdk` as for
    `toolchain_identity`."""
    out = []
    sdk = sdk_path() if sdk is None else sdk
    for d in [sdk] + list(compiler_dirs):
        if d:
            for p in {os.path.normpath(d), os.path.realpath(d)}:
                out.append(p.rstrip('/') + '/')
    return tuple(sorted(set(out)))


def search_dirs(args, directory):
    """The directories a command searches for a name, in its order: -iquote, -I, -isystem, -idirafter (the quoted
    names also search the including file's directory first, which the walk adds itself)."""
    dirs = []
    flags = ('-iquote', '-I', '-isystem', '-idirafter')
    for i, a in enumerate(args):
        for flag in flags:
            if a == flag and i + 1 < len(args):
                dirs.append(args[i + 1])
            elif a.startswith(flag) and len(a) > len(flag) and not a.startswith(flag + 'sysroot'):
                dirs.append(a[len(flag):])
    out = []
    for d in dirs:
        p = os.path.normpath(os.path.join(directory, d))
        if p not in out:
            out.append(p)
    return out


class IncludeWalk:
    """Every file a unit may read through its #include lines (every branch of #if followed, every directory that
    holds a name taken, the toolchain's directories left to its identity). One walk serves every unit of a run: a
    file is read once, a name resolved once per set of directories."""

    def __init__(self, skip=()):
        self.skip = tuple(skip)
        self.scans = {}      # path -> scan_text's answer
        self.resolved = {}   # (dirs id, including dir or '', quoted, name) -> (paths found)
        self.dirs_ids = {}
        self.isfile_cache = {}

    def _isfile(self, p):
        r = self.isfile_cache.get(p)
        if r is None:
            r = self.isfile_cache[p] = os.path.isfile(p)
        return r

    def scan(self, path):
        s = self.scans.get(path)
        if s is None:
            try:
                with open(path, encoding='utf-8-sig', errors='replace') as f:
                    text = f.read()
            except OSError:
                text = ''
            s = self.scans[path] = scan_text(text)
        return s

    def _skipped(self, p):
        return any(p.startswith(s) for s in self.skip)

    def resolve(self, dirs_id, dirs, including_dir, quoted, name):
        key = (dirs_id, including_dir if quoted else '', quoted, name)
        found = self.resolved.get(key)
        if found is None:
            out = []
            # `..` climbs from where a linked directory leads, as the system resolves it, not from its link's
            # parent: a name holding `..` is resolved on the real path
            up = '..' in name.split('/')
            if os.path.isabs(name):
                p = os.path.realpath(name) if up else os.path.normpath(name)
                if not self._skipped(p) and self._isfile(p):
                    out.append(p)
            else:
                for d in ([including_dir] if quoted else []) + dirs:
                    if self._skipped(d.rstrip('/') + '/'):
                        continue
                    p = os.path.realpath(os.path.join(d, name)) if up else os.path.normpath(os.path.join(d, name))
                    if not self._skipped(p) and self._isfile(p):
                        out.append(p)
            found = self.resolved[key] = tuple(out)
        return found

    def closure(self, path, dirs, macros=None, forced=(), cwd=None):
        """(the files the unit may read, the unit itself among them; False when it meets what no walk follows: an
        #embed, a computed #include of anything but one macro, or one macro the command's -D (`macros`, from
        `defines`) gives as no file's name, or as a name the walk finds in no directory (its value as the walk read
        it is not what the compiler reads: a unit so is not memoized, never a hit); a macro the command leaves
        undefined names nothing, its #include lying in a branch the compiler skips. Either answer holds only while no
        file of the walk defines or undefines the macro itself. `forced`: the files the command includes first
        (-include, -imacros; `forced_includes`), searched first in the compiler's working directory `cwd`, then in
        the unit's directory and the command's directories, each directory holding the name taken)"""
        t = tuple(dirs)
        dirs_id = self.dirs_ids.setdefault(t, len(self.dirs_ids))
        path = os.path.normpath(path)
        seen, stack, clear, used = {path}, [path], True, set()
        for name in forced:
            for here in ([os.path.normpath(cwd)] if cwd else []) + [os.path.dirname(path)]:
                for q in self.resolve(dirs_id, dirs, here, True, name):
                    if q not in seen:
                        seen.add(q)
                        stack.append(q)
        while stack:
            p = stack.pop()
            names, computed, opaque, _ = self.scan(p)
            if opaque:
                clear = False
            here = os.path.dirname(p)
            for m in computed:
                used.add(m)
                if macros is None:
                    clear = False   # a caller that gives no macros: every computed #include is unknown
                elif m in macros:
                    named = macro_include(macros[m])
                    if (named is None or TRIGRAPH.search(named[1])
                            or not self.resolve(dirs_id, dirs, here, named[0], named[1])):
                        clear = False
                    else:
                        names = names + [named]
            for quoted, name in names:
                for q in self.resolve(dirs_id, dirs, here, quoted, name):
                    if q not in seen:
                        seen.add(q)
                        stack.append(q)
        if used and any(used & self.scan(p)[3] for p in seen):
            clear = False   # a file of the walk defines the macro: its value at the #include is not the command's
        return seen, clear


def refuse(why):
    """A memo directory the call names wrongly: a mistake of the call, exit 2 as the tools' other bad calls."""
    sys.stderr.write('unit_memo: %s\n' % why)
    raise SystemExit(2)


class Memo:
    """A directory of stored outputs of one check."""

    def __init__(self, directory, check, salt):
        self.dir = os.path.abspath(directory)
        self.check = check
        self.salt = salt
        self.env = environment()
        self.hashes = {}
        self.hits, self.misses, self.opaque, self.stored = 0, 0, 0, 0
        os.makedirs(self.dir, exist_ok=True)
        marker = os.path.join(self.dir, MARKER)
        try:
            with open(marker, encoding='utf-8') as f:
                held = json.load(f)
        except (OSError, ValueError):
            held = None
        if held is None:
            if any(n != MARKER for n in os.listdir(self.dir)):
                refuse('%s holds files but no %s: not a memo directory' % (self.dir, MARKER))
            with open(marker, 'w', encoding='utf-8') as f:
                json.dump({'check': check, 'version': VERSION}, f)
        elif held.get('check') != check:
            refuse('%s is the memo of %s, not of %s' % (self.dir, held.get('check'), check))

    def key(self, unit, files):
        """The key of a unit: the memo's version, the check, its salt, the environment (`ENVIRONMENT`), the unit
        (its command as a JSON value) and every file it may read with the hash of its content."""
        parts = [VERSION, self.check, self.salt, self.env, unit, sorted((p, file_hash(p, self.hashes)) for p in files)]
        return hashlib.sha256(json.dumps(parts, sort_keys=True, separators=(',', ':')).encode()).hexdigest()

    def _path(self, key):
        return os.path.join(self.dir, key[:2], key + '.memo')

    def get(self, key):
        p = self._path(key)
        try:
            with open(p, 'rb') as f:
                value = json.loads(zlib.decompress(f.read()).decode('utf-8'))
        except (OSError, ValueError, zlib.error):
            return None
        try:
            os.utime(p)
        except OSError:
            pass
        return value

    def put(self, key, value):
        p = self._path(key)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        tmp = '%s.%d.tmp' % (p, os.getpid())
        with open(tmp, 'wb') as f:
            f.write(zlib.compress(json.dumps(value, sort_keys=True).encode('utf-8'), 6))
        os.replace(tmp, p)
        self.stored += 1

    def entries(self):
        for sub in sorted(os.listdir(self.dir)):
            d = os.path.join(self.dir, sub)
            if len(sub) == 2 and os.path.isdir(d):
                for n in sorted(os.listdir(d)):
                    if ENTRY.match(n) or n.endswith('.tmp'):
                        yield os.path.join(d, n)

    def prune(self, days=PRUNE_DAYS):
        """Remove the entries no run used for `days` days, and temporary files a killed run left; the count."""
        limit, n = time.time() - days * 86400, 0
        for p in list(self.entries()):
            try:
                if p.endswith('.tmp') or os.stat(p).st_mtime < limit:
                    os.remove(p)
                    n += 1
            except OSError:
                pass
        return n

    def drop(self):
        """Remove every entry (a verification found a difference); the marker stays."""
        n = 0
        for p in list(self.entries()):
            try:
                os.remove(p)
                n += 1
            except OSError:
                pass
        return n

    def summary(self):
        return '%d hits, %d misses, %d not memoized, %d stored' % (self.hits, self.misses, self.opaque, self.stored)


def sample(items, n, seed=None):
    """n items drawn at random (all of them when there are fewer)."""
    items = list(items)
    if n >= len(items):
        return items
    return random.Random(seed).sample(items, n)


def held(directory):
    """The memo a directory holds, of the check its marker names; exit 2 for a directory that holds none."""
    try:
        with open(os.path.join(directory, MARKER), encoding='utf-8') as f:
            check = json.load(f)['check']
    except (OSError, ValueError, KeyError, TypeError):
        refuse('%s holds no memo (no %s)' % (directory, MARKER))
    return Memo(directory, check, None)


def stats(directory):
    m = held(directory)
    n, size, oldest = 0, 0, time.time()
    for p in m.entries():
        st = os.stat(p)
        n, size, oldest = n + 1, size + st.st_size, min(oldest, st.st_mtime)
    print('unit_memo: %s (%s): %d entries, %.1f MB, the oldest used %.1f days ago' % (
        directory, m.check, n, size / 1e6, (time.time() - oldest) / 86400 if n else 0))
    return 0


if __name__ == '__main__':
    a = sys.argv[1:]
    if len(a) == 2 and a[0] == '--stats':
        sys.exit(stats(a[1]))
    if len(a) in (2, 3) and a[0] == '--prune' and (len(a) == 2 or a[2].isdigit()):
        print('unit_memo: %s: %d entries pruned' % (a[1], held(a[1]).prune(int(a[2]) if len(a) == 3 else PRUNE_DAYS)))
        sys.exit(0)
    sys.stderr.write('usage: unit_memo.py --stats DIR | --prune DIR [DAYS]\n')
    sys.exit(2)
