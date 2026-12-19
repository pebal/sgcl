#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The types the drop harness must cover (RULES 7 "Boundaries", DESIGN 1040, 1275), read from the public headers.

RULES 7 asks, of every object holding a resource: dropped without close(), collected with force_collect(true),
its descriptors and tasks counted. tests/drop/ is the one harness that does it for every such type, a row per
type in one table (tests/drop/table.cpp). This script makes the list the table must cover, by reading the
headers, never by hand, so that a type entering the library later enters the list by itself:

  1. every public class of sgcl/ with a public member close() or async_close() (declared in the class, or by a
     using-declaration);
  2. every public class without one that names, in a public member function's declaration, the end of something
     it started: stop(), cancel(), shutdown() or join() (a thread, a timer, a task or a server that the object
     runs until told), or that is one of the handles the table names as opening a resource with none of those
     (OPENS_WITHOUT_CLOSE below, each with the resource);
  3. every public function of sgcl/, free or a public member of a public class, whose declared result names an
     async::channel, receive_channel or send_channel (an expected<> of one included): the channel is fed by a
     task, a timer or a system resource the library started for it (io::watch's watch, io::size_changes' signal
     wait, async::tick's timer, a server's queue of events), which the program lets go of by closing the channel
     or by the stop it passed; the kind `channel`, one row per name (overloads are one row). Not listed: a
     function of the channel's own header (sgcl/async/channel.h), and a method handing out a channel its object
     holds, whose object's row covers it (CHANNEL_OF_A_ROW below, each with that row).

Public: a class of a header under sgcl/ outside a directory detail/, outside a namespace detail or mixin (the
providers are bases, not objects), at namespace scope or a public member class of a public class. Not listed: a
family's interface value (io::reader, io::writer, io::stream, the other classes declaring a family::*'s
operations as an erasure of another object, INTERFACE_VALUES below): what it closes is its object's, whose own
row covers it.

    python3 -I tools/drop_unclosed.py                 the list, one type a line: name, kind, header:line
    python3 -I tools/drop_unclosed.py --check         the list against tests/drop/table.cpp: exits 1 naming
                                                      every listed type with no row, every row whose type is
                                                      not listed (a stale row), every type with two rows of one
                                                      kind (two DROP_ROW or two DROP_NO_ROW) and every entry of
                                                      OPENS_WITHOUT_CLOSE no header declares (a stale entry)
    python3 -I tools/drop_unclosed.py --json FILE     the list as JSON

What the list does not see, by its form: a function returning a generator (sync or async: its frame runs only
when its consumer asks, no task of its own; async::generator's own row drops one), a watch's receiver or another
range fed by the program's own sends, a function that starts a task and hands out only a callback's registration
or a task (async::task's row covers a dropped task), and a resource a function opens and hands out inside a value
of another name (a struct's field). Such a form enters the list by an entry of OPENS_WITHOUT_CLOSE or a change here.

A row of the table is a line `DROP_ROW("<name>", ...)` or `DROP_NO_ROW("<name>", "<why>")` (tests/drop/row.h).
"""

import argparse
import json
import os
import re
import sys

TREE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# The interface values of the families (MIXINS 8): a type-erased object's operations, its close() its object's
INTERFACE_VALUES = {
    'io::reader', 'io::writer', 'io::closer', 'io::seeker', 'io::reader_at', 'io::writer_at', 'io::stream',
    'io::random_source', 'io::file_system', 'io::fs', 'slog::handler',
}

# Public handles that open a resource and declare none of close(), stop(), cancel(), shutdown(), join(): read
# from their pages and sources (the resource named), kept here because no declaration says it. A name here that
# no header declares any more fails --check, so the entry cannot outlive its type.
OPENS_WITHOUT_CLOSE = {
    'async::generator': 'a coroutine frame suspended at a value',
    'async::supervisor': 'the tasks of its children, started by run()',
    'async::task': 'a task: its frame runs on the scheduler until its end',
    'async::task_group': 'the tasks of its children',
    'io::file_lock': 'a lock on a range of an open file',
    'io::process': 'a child process (its reaping)',
}

# Methods returning a channel the object itself holds (an accessor of its own state): what feeds the channel is the
# object's, whose row drops it. A name here that is no listed channel function any more fails --check.
CHANNEL_OF_A_ROW = {
    'net::grpc::client_call::requests': 'net::grpc::client_call',
    'net::grpc::client_call::responses': 'net::grpc::client_call',
}

# A declared result naming a channel: async::channel<T>, receive_channel<T>, send_channel<T> (qualified or not)
CHANNEL_RESULT_RE = re.compile(r'(?<![\w])(?:(?:sgcl::)?async::)?(?:receive_|send_)?channel\s*<')
FUNCTION_NAME_RE = re.compile(r'(?P<name>[A-Za-z_]\w*)\s*\($')

ACCESS_RE = re.compile(r'\b(public|private|protected)\s*:(?!:)')
CLOSE_RE = re.compile(r'(?<![\w.:~])(?<!->)(async_close|close)\s*\(')
STOP_RE = re.compile(r'(?<![\w.:~])(?<!->)(stop|cancel|shutdown|join)\s*\(\s*\)')
USING_CLOSE_RE = re.compile(r'\busing\s+[\w:<>, ]+::(async_close|close)\s*;')
CLASS_HEAD_RE = re.compile(
    r'(?:^|[\s;{}])(?P<template>template\s*<.*>\s*)?(?P<kind>class|struct)\s+'
    r'(?:\[\[[^\]]*\]\]\s*|alignas\s*\([^)]*\)\s*|SGCL_\w+\s*)*'
    r'(?P<name>(?:[A-Za-z_]\w*::)*[A-Za-z_]\w*)\s*(?:final\s*)?(?::(?!:)(?P<bases>[^{]*))?$', re.S)
NAMESPACE_HEAD_RE = re.compile(r'(?:^|[\s;{}])(?:inline\s+)?namespace\s+(?P<name>(?:inline\s+)?[\w:]*(?:::inline\s+[\w:]+)*)\s*$', re.S)


def _line_start(text, i):
    """Whether only blanks and tabs stand between the line's start and position i (a line, not the whole text
    before it, is looked at)."""
    k = text.rfind('\n', 0, i)
    return k >= 0 and text[k + 1:i].strip(' \t') == ''


def strip_code(text):
    """The text with comments, string and character literals blanked (newlines kept, so lines stay)."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == '/' and i + 1 < n and text[i + 1] == '/':
            j = text.find('\n', i)
            j = n if j < 0 else j
            out.append(' ' * (j - i))
            i = j
        elif c == '/' and i + 1 < n and text[i + 1] == '*':
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r'[^\n]', ' ', text[i:j]))
            i = j
        elif c == 'R' and i + 1 < n and text[i + 1] == '"' and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == '_')):
            m = re.match(r'R"([^(\s]*)\(', text[i:])
            if not m:
                out.append(c)
                i += 1
                continue
            end = ')' + m.group(1) + '"'
            j = text.find(end, i + m.end())
            j = n if j < 0 else j + len(end)
            out.append('""' + re.sub(r'[^\n]', ' ', text[i + 2:j]))
            i = j
        elif c == '"' or (c == "'" and not (i > 0 and text[i - 1].isalnum())):
            # a digit separator (1'000) is not a literal: a quote after a letter or digit
            j = i + 1
            while j < n and text[j] != c:
                if text[j] == '\\':
                    j += 1
                elif text[j] == '\n':
                    break
                j += 1
            j = min(j + 1, n)
            out.append(c + ' ' * max(0, j - i - 2) + (c if j - i >= 2 else ''))
            i = j
        elif c == '#' and (i == 0 or text[i - 1] == '\n' or _line_start(text, i)):
            # a preprocessor line (and its continuations) blanked: #if, #include, macros
            j = i
            while True:
                k = text.find('\n', j)
                if k < 0:
                    k = n
                    break
                if text[k - 1] == '\\':
                    j = k + 1
                    continue
                break
            out.append(re.sub(r'[^\n]', ' ', text[i:k]))
            i = k
        else:
            out.append(c)
            i += 1
    return ''.join(out)


def _strip_access(head):
    m = None
    for m in ACCESS_RE.finditer(head):
        pass
    return head[m.end():] if m else head


def _all_classes(root, funcs=None):
    """Every class of every header under sgcl/, detail and providers included (a base declares close() for the
    classes deriving it: compress's writers derive detail::DeflateWriter); with `funcs`, the public functions whose
    result names a channel appended to it (outside a directory detail/ or mixin/)."""
    recs = []
    for d, dirs, files in os.walk(os.path.join(root, 'sgcl')):
        dirs.sort()
        for fn in sorted(files):
            if fn.endswith('.h'):
                path = os.path.join(d, fn)
                rel = os.path.relpath(path, root)
                public_dir = '/detail/' not in rel and '/mixin/' not in rel
                recs.extend(_classes_with_access(path, rel, funcs if public_dir else None))
    return recs


BASE_RE = re.compile(r'(?:^|,)\s*(?:public|protected|private)?\s*(?:virtual\s+)?([\w:]+)')
TEMPLATE_ARGS_RE = re.compile(r'<[^<>]*>')


def _inherited(rec, by_name, memo, depth=0):
    """(close, stop) the class gets from its bases, by their last name (a template base by its template), the walk
    going at most 6 bases deep and skipping only a base that is the class itself.

    The answer depends on the class and the depth alone, so it is kept in `memo` under that pair and worked out
    once: bases are found by their last name, one name reaching every class of that name, and the walk without the
    memo went down the same bases once per path (129 million calls over the tree of 2026-11-12, 61 s of CPU; with
    the memo the whole run takes about 4 s). The answers are the walk's without the memo, depth cap included."""
    if depth > 6:
        return False, False
    key = (id(rec), depth)
    hit = memo.get(key)
    if hit is not None:
        return hit
    close = stop = False
    bases = rec['bases']
    for _ in range(3):   # nested template arguments, three levels
        bases = TEMPLATE_ARGS_RE.sub('', bases)
    for m in BASE_RE.finditer(bases):
        name = m.group(1).split('::')[-1]
        for b in by_name.get(name, []):
            if b is rec:
                continue
            ic, ist = _inherited(b, by_name, memo, depth + 1)
            close |= b['close'] or ic
            stop |= b['stop'] or ist
    memo[key] = (close, stop)
    return close, stop


def list_types(root=TREE):
    """The types the harness must cover: (name, what, header, line) sorted by name. A class gains a base's public
    close() or stop() by deriving it (`mixin::pacer<debounce>` gives cancel(), detail::DeflateWriter close()). The
    functions of point 3 come in the same list, the kind `channel`."""
    funcs = []
    recs = _all_classes(root, funcs)
    _CHANNEL_FUNCTIONS[os.path.abspath(root)] = funcs
    by_name = {}
    for r in recs:
        by_name.setdefault(r['name'].split('::')[-1], []).append(r)
    out = {}
    memo = {}
    for rec in recs:
        if not rec['public'] or rec['name'] in INTERFACE_VALUES or '/detail/' in rec['header'] \
                or '/mixin/' in rec['header']:
            continue
        inherited_close, inherited_stop = _inherited(rec, by_name, memo)
        what = None
        if rec['close'] or inherited_close:
            what = 'close'
        elif rec['stop'] or inherited_stop:
            what = 'stop'
        elif rec['name'] in OPENS_WITHOUT_CLOSE:
            what = 'opens'
        if what and rec['name'] not in out:
            out[rec['name']] = {'name': rec['name'], 'what': what, 'header': rec['header'], 'line': rec['line']}
    for fn in funcs:
        if fn['header'] == 'sgcl/async/channel.h' or fn['name'] in CHANNEL_OF_A_ROW or fn['name'] in out:
            continue
        out[fn['name']] = {'name': fn['name'], 'what': 'channel', 'header': fn['header'], 'line': fn['line']}
    return [out[k] for k in sorted(out)]


# The functions list_types read, by tree: check() looks at them again without reading the headers twice
_CHANNEL_FUNCTIONS = {}


def channel_functions(root=TREE):
    """Every public function whose result names a channel, CHANNEL_OF_A_ROW's included: [{name, header, line}],
    from the last list_types of that tree, else read now"""
    funcs = _CHANNEL_FUNCTIONS.get(os.path.abspath(root))
    if funcs is None:
        funcs = []
        _all_classes(root, funcs)
    return funcs


def _classes_with_access(path, rel, funcs=None):
    """Every class of the header, with whether it declares a public close() or stop() (the access of each
    member declaration applied) and whether it is public itself (outside a namespace detail or mixin, a public
    member class of a public class). With `funcs`, every public function whose declared result names a channel
    (a declaration or a definition's head, at a public namespace's scope or a public member of a public class) is
    appended to it as {name, header, line}, its name qualified as a class's."""
    with open(path, encoding='utf-8', errors='replace') as f:
        text = strip_code(f.read())
    recs = []
    stack = [['file', '', True, True, None]]
    last = 0
    paren = 0
    angle_template = 0
    i, n = 0, len(text)

    def scope_names():
        names = [s[1] for s in stack if s[0] in ('namespace', 'class') and s[1]]
        return [p for x in names for p in x.split('::') if p not in ('sgcl', 'v1')]

    def channel_function(decl, top, at):
        """A function declaration (or a definition's head) whose result names a channel, public where it
        stands: appended to funcs."""
        if funcs is None or not top[3] or (top[0] == 'class' and not top[2]):
            return
        if top[0] not in ('namespace', 'class'):
            return
        head = decl.split('(', 1)[0] + '(' if '(' in decl else ''
        if not head or re.search(r'\b(friend|using|typedef|operator|return|co_return|co_await)\b', head) \
                or '=' in head or not CHANNEL_RESULT_RE.search(head):
            return
        m = FUNCTION_NAME_RE.search(head)
        if not m or m.group('name') in ('channel', 'receive_channel', 'send_channel'):
            return
        name = '::'.join(scope_names() + [m.group('name')])
        if not any(f['name'] == name for f in funcs):
            funcs.append({'name': name, 'header': rel, 'line': text.count('\n', 0, at) + 1})

    def member(decl, top):
        rec = top[4]
        if rec is None or not top[2]:
            return
        # only the declarator part: what lies before '=' of a default member initializer, or a function's head
        if CLOSE_RE.search(decl) or USING_CLOSE_RE.search(decl):
            if not re.search(r'\b(return|if|while|co_await|co_return)\b', decl) and not re.search(r'(\.|->)\s*(async_)?close\s*\(', decl):
                rec['close'] = True
        if STOP_RE.search(decl) and not re.search(r'\b(return|if|while|co_await|co_return|static)\b', decl) \
                and not re.search(r'(\.|->)\s*(stop|cancel|shutdown|join)\s*\(', decl) \
                and not re.search(r'=\s*delete|stop_token', decl):
            rec['stop'] = True

    while i < n:
        c = text[i]
        if c == '(':
            paren += 1
        elif c == ')':
            paren = max(0, paren - 1)
        elif c == ';' and paren == 0:
            top = stack[-1]
            if top[0] == 'class':
                member(_strip_access(text[last:i]), top)
            decl = _strip_access(text[last:i]) if top[0] == 'class' else text[last:i]
            channel_function(decl.strip(), top, last + len(decl) - len(decl.lstrip()))
            last = i + 1
        elif c == '{':
            head = text[last:i]
            top = stack[-1]
            sh = _strip_access(head)
            mn = NAMESPACE_HEAD_RE.search(head) if top[0] in ('file', 'namespace') else None
            is_enum = re.search(r'\benum\b', sh) is not None
            mc = None
            if not mn and not is_enum and paren == 0 and top[0] in ('file', 'namespace', 'class'):
                mc = CLASS_HEAD_RE.search(sh)
                if mc and re.search(r'[=(]', sh[:mc.start('kind')]) and not mc.group('template'):
                    mc = None   # `x = struct {` or a parameter: not a class definition at this scope
            if mn:
                name = re.sub(r'\binline\s+', '', mn.group('name'))
                ps = top[3] and not any(p in ('detail', 'mixin') for p in name.split('::'))
                stack.append(['namespace', name, True, ps, None])
            elif mc:
                name = mc.group('name')
                ps = top[3] and (top[0] != 'class' or top[2])
                qual = '::'.join(scope_names() + [name])
                rec = {'name': qual, 'kind': mc.group('kind'), 'header': rel,
                       'line': text.count('\n', 0, i) + 1, 'public': ps, 'close': False, 'stop': False,
                       'template': bool(mc.group('template')), 'bases': mc.group('bases') or ''}
                recs.append(rec)
                stack.append(['class', name, mc.group('kind') == 'struct', ps, rec])
            else:
                if top[0] == 'class':
                    member(sh, top)
                channel_function((sh if top[0] == 'class' else head).strip(), top,
                                 last + len(head) - len(head.lstrip()))
                stack.append(['other', '', True, False, None])
            last = i + 1
        elif c == '}':
            if len(stack) > 1:
                stack.pop()
            last = i + 1
        elif c == ':' and stack[-1][0] == 'class' and paren == 0:
            seg = text[last:i + 1]
            m = re.search(r'\b(public|private|protected)\s*:$', seg)
            if m and (i + 1 >= n or text[i + 1] != ':') and text[i - 1] != ':':
                stack[-1][2] = m.group(1) == 'public'
                last = i + 1
        i += 1
    return recs


ROW_RE = re.compile(r'\bDROP_(ROW|NO_ROW)\s*\(\s*"([^"]+)"')


def rows_of(table):
    with open(table, encoding='utf-8') as f:
        text = f.read()
    rows = {}
    for m in ROW_RE.finditer(text):
        rows.setdefault(m.group(2), []).append((m.group(1), text.count('\n', 0, m.start()) + 1))
    return rows


def check(types, table, root=TREE):
    """The problems of the table against the list: [(kind, name, detail)]"""
    rows = rows_of(table)
    listed = {t['name'] for t in types}
    problems = []
    for t in types:
        if t['name'] not in rows:
            problems.append(('no row', t['name'], '%s:%d (%s)' % (t['header'], t['line'], t['what'])))
    for name, where in sorted(rows.items()):
        if name not in listed:
            problems.append(('stale row', name, 'table line %d: no public type of that name with close() '
                             'or a stop, nor a function returning a channel' % where[0][1]))
        elif max(sum(1 for k, _ in where if k == kind) for kind in ('ROW', 'NO_ROW')) > 1:
            # a row and a no-row of one type are the two sides of an #if (a partner only some builds have)
            problems.append(('two rows', name, 'table lines %s' % ', '.join(str(w[1]) for w in where)))
    for name in sorted(OPENS_WITHOUT_CLOSE):
        if name not in listed:
            problems.append(('stale entry', name, 'OPENS_WITHOUT_CLOSE names a type no header declares'))
    if CHANNEL_OF_A_ROW:
        funcs = {f['name'] for f in channel_functions(root)}
        for name, row in sorted(CHANNEL_OF_A_ROW.items()):
            if name not in funcs or row not in listed:
                problems.append(('stale entry', name, 'CHANNEL_OF_A_ROW names a function no header declares '
                                 'returning a channel, or a row (%s) not listed' % row))
    return problems


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--root', default=TREE)
    ap.add_argument('--table', default=None, help='the table (default tests/drop/table.cpp of the tree)')
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--json')
    a = ap.parse_args(argv)
    types = list_types(a.root)
    if a.json:
        with open(a.json, 'w') as f:
            json.dump(types, f, indent=1)
    if a.check:
        table = a.table or os.path.join(a.root, 'tests', 'drop', 'table.cpp')
        problems = check(types, table, a.root)
        for kind, name, detail in problems:
            print('drop_unclosed: %s: %s: %s' % (kind, name, detail))
        print('drop_unclosed: %d types listed, %d problems' % (len(types), len(problems)))
        return 1 if problems else 0
    for t in types:
        print('%-48s %-6s %s:%d' % (t['name'], t['what'], t['header'], t['line']))
    print('drop_unclosed: %d types and functions (close %d, stop %d, opens %d, channel %d)' % (
        len(types), sum(t['what'] == 'close' for t in types), sum(t['what'] == 'stop' for t in types),
        sum(t['what'] == 'opens' for t in types), sum(t['what'] == 'channel' for t in types)), file=sys.stderr)
    return 0


if __name__ == '__main__':
    sys.exit(main())
