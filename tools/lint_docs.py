#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The form of the pages of docs/sgcl and docs/tools, checked against docs/STYLE.md, section 1.

What tools/run_blocks.py does for the programs, this does for the rest of a
page: it reads the Markdown and reports what breaks a rule of the form, one
line per finding, `path:line: rule: what`. It compiles nothing.

  tools/lint_docs.py                     every page under docs/sgcl and docs/tools
  tools/lint_docs.py PAGE|DIR ...        those pages, or the pages under DIR
  tools/lint_docs.py --changed           the pages of both that differ from git HEAD
  tools/lint_docs.py --root TREE ...     the pages and headers of another tree
  tools/lint_docs.py --update-baseline   freeze the V1 and V2 findings of the whole tree (below)

The headers of the tree (its sgcl/) are read once: the tags of every
module's family.h, the providers of its mixin/, the interface values (a
class with a member `const detail::<X>Table* _table`), the concepts of
`namespace req`, and every class with its bases and its `families` line.
A tree without sgcl/ (or without a tag in it) stops the run with status 2:
the rules of the families cannot be decided there. The exit status is 1
when anything was found, 0 when nothing was. The rules, by name:

  breadcrumb      the first line is `[sgcl](…) › …` (not on docs/sgcl/README.md)
  title           one `# ` title, `sgcl::`-qualified (a benchmarks page and
                  the list of the modules excepted); `<` and `>` escaped; a
                  class template's title carries its parameters
  html            no HTML tag outside code
  link-text       no backticks and no unescaped `<` in the text of a link
  link            a relative link names a file that exists, and its anchor
                  a heading of that file
  table           every table has a header row, each cell a capital letter
                  or a code span first, the first column not named Page
  include         an include line of a ```cpp block (a program or a names
                  block) that names a header of the tree in quotes: it is
                  included by its path from the root in angle brackets,
                  `#include <sgcl/core.h>`, and the remark of a names block
                  names the module's header so, `// or <sgcl/net/http.h>`
                  (RULES 5, DESIGN 1024); a quoted name of no file of the
                  tree (a header the program's build makes) is not read
  fragment        a ```cpp block after the first is a program (`int main(`)
                  or declarations alone (a deduction guide, a specialization):
                  no statement, call or assignment outside a program
  detail          a program names nothing from a detail namespace: what an
                  example needs and the public API does not give is a gap in
                  the API, reported and filled
  V1              a program drops a result by writing the call plainly, never
                  `(void)f(…)`: a `(void)` cast of a call stands only before
                  the result of a function the headers declare [[nodiscard]]
                  (the attribute on the function, by its name), on a line that
                  ends with the mark `// nodiscard: <why the program drops
                  it>`; the mark on any other call is itself a finding (STYLE,
                  section 2; DESIGN 981). A `(void)` before anything but a bare name is a
                  finding, in parentheses or not: `(void)(a + f())` too;
                  `(void)x;` of a variable is no call; `static_cast<void>(f())`
                  is not read as a cast
  V2              a program that closes an object whose close() returns a
                  result checks it: a statement that is a bare `x.close();`,
                  `co_await x.async_close();` or `x.async_close().wait();`
                  drops the result that tells whether the object closed
                  cleanly, the first error of a writer's writes (DESIGN 238).
                  Only a receiver the program declares is told apart: by its
                  type (`net::ssh::client c`), or by `auto c = <initializer>`
                  whose callee is a class's constructor, a static member or a
                  function of a module, or a member of an object the program
                  declares, the headers saying which class it makes and what
                  that class's close() returns (its own, or its base's);
                  a receiver the tool cannot follow (a parameter of a
                  function, a member, a name the program defines) is passed
  overloads       overloads numbered `// (n)` on the right, in one column per
                  block: the longest declaration line plus 4 spaces; never
                  the old `/*(n)*/` at the start of the line
  sections        the sections a page of a method, of a class and of a
                  README has, in their order; `## Members` is the old form
  readme          a README has no program; its tables are alphabetical; in
                  a module's README the tables Mixins, Families and
                  Requirements stand in that order
  file-name       a file named with letters, digits, `_` and `-` alone; an
                  operator's page by cppreference's names (operator_at.md)
  async-pair      `async_x` is on the page of `x`, never a page of its own
  enum            an enumeration's page has the table `Value | Description`
  constant        a constant or a variable has no page of its own
  box             a page listed in tools/box_types.txt (a type that holds
                  a tracked word) has the line `**Requires [box](…)
                  outside a stack or a managed object.**` once, exactly,
                  directly under its names block, its link resolving to
                  docs/sgcl/core/box/README.md; a page not listed has none;
                  a listed page that does not exist is reported on the list

The families of DESIGN 734 (STYLE, "The page of a family" to "The page of a
requirement", DESIGN 793):

  family-files    every tag of sgcl/<module>/family.h has its page
                  docs/sgcl/<module>/family/<tag>.md, and every page there
                  but the README names a tag of that header
  family-title    a tag's page is titled `sgcl::[<module>::]family::<tag>`,
                  with `\\<P\\>` exactly when the header's tag is a template,
                  P the header's parameter; the README of the families
                  `sgcl::[<module>::]family`
  family-sections a tag's page has the sections Contract, Implications,
                  Provider, Value, The form of a function, A class of the
                  program, Satisfied by, Example, See also: all of them, in
                  this order, and no other
  contract-table  the first table under `## Contract` has the header
                  `Member | Signature | Meaning | Condition | Complexity` and
                  a row at least
  family-provider under `## Provider`, a link to a provider's page, and to
                  the provider of the tag's name where the module's mixin/
                  has one, or else the text starts `None.`; under `## Value`,
                  a link to the page of every interface value that declares
                  the family, or else the text starts `None.`
  family-readme   the README of the families has the sections The rules,
                  Families, What each class declares, See also, in this
                  order; the rows of `## Families` are the module's tags,
                  each linking its page
  provider-files  every provider header of sgcl/<module>/mixin/ (but
                  mixin.h and detail/) has its page,
                  docs/sgcl/<module>/mixin/<name>/README.md or <name>.md,
                  and every such page names a header
  provider-title  a provider's page is titled
                  `sgcl::[<module>::]mixin::<name>\\<…\\>`, the parameters
                  those of its header, without their defaults
  provider-page   a provider's description links a family's page; it has
                  `## Template parameters`, `## Example`, `## See also`; its
                  programs name no `req::declares<` (the form of a function
                  is on the family's page)
  provider-readme the README of the providers has the sections The rules,
                  Mixins, Who derives what, See also, in this order, and no
                  `## Families`; the rows of `## Mixins` are the module's
                  providers, each linking its page
  req-dir         a directory `req/` stands only in docs/sgcl/core, and its
                  pages are its README and one per concept of a
                  `namespace req` of the headers
  from-group      a `#### From X` group names a provider as a program names
                  it under `using namespace sgcl;` — `mixin::x` for core's,
                  `<module>::mixin::x` for another module's — that the class
                  of the page derives, itself or through a base of `detail`
                  (a base the headers define as an alias is not refused);
                  every row of its table links a page in the provider's
                  directory
  from-missing    the page of a class that derives a provider which gives
                  members (a page of a method in its directory) has its
                  group
  families-line   the page of a public class whose header gives it a
                  `using families =` line shows one in its names block;
                  where the header lists the tags (`sgcl::families<…>`),
                  each of them stands in the page's line
  value-page      the page of an interface value has the line of box, its
                  families line, `## Rules` saying that an lvalue of a plain
                  object does not bind and that an empty value throws
                  `logic_error`, and `## How it works`
  removed-form    no page names a form the model of DESIGN 734 removed:
                  `mixin::x<D>&` or `<Derived>&` as a parameter,
                  `req::declares<…mixin::`, `detail::Declares`,
                  `mixin::mixin<`, a `req::<name>` that is no concept of a
                  `namespace req` of the headers, a `<module>::mixin::<name>`
                  or a bare `mixin::<name>` with no header

Every page but STYLE.md and those of docs/tools, the account of the engine
and the two READMEs of the root and of docs/ among them:

  private-reference  a page cites nothing its reader cannot open: the record
                  of decisions (`DESIGN 12`, `DESIGN.md`), the rule files
                  (`RULES 3.1`, `MIXINS.md`), their directory `.agent/` or a
                  package by its number (`package 1576`), in prose, in a
                  block and across a line break; the sentence gives the fact
                  itself. A run without an argument and --changed read
                  docs/garbage_collector, docs/README.md and README.md for
                  this rule too, and for no other

V1 and V2 are the codes with a baseline, tools/lint_docs_baseline.txt (DESIGN
981): one row a page and code, tab-separated, for the pages the programs of
which a package that was open when the codes came has yet to clean; the
findings of a listed page and code do not fail the run (the summary line
counts them as baselined), and a row whose page has no finding any more is
reported as a note: the package drops it. --update-baseline rewrites the file
from the whole tree. No other rule has a baseline.

The pages of docs/tools are not reference pages (STYLE, "The pages of
`docs/tools/`"): of the rules above only file-name, html, link, link-text
and table hold for them, and in place of the others:

  tool-page       no breadcrumb, one `# ` title; docs/tools/README.md has
                  the table `Tool | What it checks` and links every page of
                  docs/tools; a tool's page has none of the sections of a
                  reference page (Parameters, Return value, Member
                  functions…), shows its command in a ```sh block, gives its
                  exit codes, says how a finding is accepted or marked, and
                  has a section of what it does not cover

A page of docs/ outside docs/sgcl and docs/tools (the engine's account in
docs/garbage_collector, decided by its path; its benchmarks.md is a
benchmarks page) is no reference page either: of the rules above
file-name, html, link, link-text, table, include, fragment, detail, V1 and
V2 hold for it (the programs and blocks of STYLE section 2 are every
page's), and in place of the others:

  prose-page      no breadcrumb, one `# ` title, none of the sections of a
                  reference page (Parameters, Return value, Member
                  functions…)
"""

import os
import re
import subprocess
import sys

sys.dont_write_bytecode = True   # no __pycache__ left in tools/
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import include_spelling   # noqa: E402  the form of an include line (rule include)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DOCS = TOOLS = BOX_LIST = BOX_PAGE = SGCL = BASELINE = ''


def set_root(root):
    """The tree whose pages and headers are read: the script's own by default, --root's otherwise."""
    global ROOT, DOCS, TOOLS, BOX_LIST, BOX_PAGE, SGCL, BASELINE
    ROOT = os.path.abspath(root)
    DOCS = os.path.join(ROOT, 'docs', 'sgcl')
    TOOLS = os.path.join(ROOT, 'docs', 'tools')
    BOX_LIST = os.path.join(ROOT, 'tools', 'box_types.txt')
    BOX_PAGE = os.path.join(DOCS, 'core', 'box', 'README.md')
    SGCL = os.path.join(ROOT, 'sgcl')
    BASELINE = os.path.join(ROOT, 'tools', 'lint_docs_baseline.txt')


set_root(ROOT)

REFERENCE_SECTIONS = {'Parameters', 'Return value', 'Exceptions', 'Template parameters', 'Member types',
                      'Member objects', 'Member functions', 'Non-member functions', 'Deduction guides',
                      'Specializations', 'Iterator invalidation', 'Members'}

CLASS_SECTIONS = ['Rules', 'How it works', 'Template parameters', 'Member types', 'Member objects', 'Member functions',
                  'Requirements', 'Non-member functions', 'Deduction guides', 'Specializations', 'Complexity',
                  'Iterator invalidation', 'Example', 'Examples', 'See also']
METHOD_SECTIONS = ['How it works', 'Parameters', 'Return value', 'Complexity', 'Exceptions', 'Notes', 'Example', 'See also']
METHOD_REQUIRED = ['Parameters', 'Return value', 'Complexity', 'Exceptions', 'Example', 'See also']
REQ_SECTIONS = ['Satisfied by', 'Notes', 'Example', 'See also']
FAMILY_SECTIONS = ['Contract', 'Implications', 'Provider', 'Value', 'The form of a function', 'A class of the program',
                   'Satisfied by', 'Example', 'See also']
FAMILY_README_SECTIONS = ['The rules', 'Families', 'What each class declares', 'See also']
PROVIDER_README_SECTIONS = ['The rules', 'Mixins', 'Who derives what', 'See also']
CONTRACT_HEADER = ['Member', 'Signature', 'Meaning', 'Condition', 'Complexity']
OPERATOR_PAGES = {'operator_assign', 'operator_at', 'operator_cmp', 'operator_call', 'operator_deref',
                  'operator_bool', 'operator_arith', 'operator_inc', 'operator_conv', 'operator_logical'}
FUNCTION_SECTIONS = METHOD_SECTIONS
ENUM_SECTIONS = ['Rules', 'Example', 'Examples', 'See also']
BOX_LINE = re.compile(r'\*\*Requires \[box\]\(([^)\s]+)\) outside a stack or a managed object\.\*\*')
README_SECTIONS = ['The rules', 'Pointers', 'Functions', 'Classes', 'Sequences and associative containers',
                   'Weak containers', 'Immutable containers', 'Mixins', 'Families', 'Requirements', 'See also']
README_KINDS = ('readme', 'modules')


class TreeError(Exception):
    """A tree whose headers cannot be read: the run stops with status 2."""


# ---------------------------------------------------------------------------------------------------------------
# The headers: tags, providers, interface values, the concepts of req, the classes with their bases and lines

def strip_source(text):
    """C++ without its comments, string and character literals (emptied) and preprocessor lines (blanked), the
    length of every line kept, so that braces and keywords in them do not count."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c == '/' and text.startswith('//', i):
            j = text.find('\n', i)
            j = n if j < 0 else j
            out.append(' ' * (j - i))
            i = j
        elif c == '/' and text.startswith('/*', i):
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r'[^\n]', ' ', text[i:j]))
            i = j
        elif c == 'R' and text.startswith('R"', i) and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == '_')):
            m = re.match(r'R"([^(\s]*)\(', text[i:])
            if not m:
                out.append(c)
                i += 1
                continue
            end = text.find(')' + m.group(1) + '"', i)
            j = n if end < 0 else end + len(m.group(1)) + 2
            out.append('""' + re.sub(r'[^\n]', ' ', text[i + 2:j]))
            i = j
        elif c in '"\'':
            j = i + 1
            while j < n and text[j] != c and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            if c == "'" and i > 0 and text[i - 1].isalnum():   # a digit separator, 1'000
                out.append(c)
                i += 1
                continue
            out.append(c + ' ' * (min(j, n) - i - 1) + (c if j < n else ''))
            i = j + 1
        elif c == '#' and (i == 0 or text[i - 1] == '\n' or text[text.rfind('\n', 0, i) + 1:i].strip() == ''):
            j = i
            while True:
                k = text.find('\n', j)
                if k < 0:
                    k = n
                    break
                if text[k - 1] != '\\':
                    break
                j = k + 1
            out.append(re.sub(r'[^\n]', ' ', text[i:k]))
            i = k
        else:
            out.append(c)
            i += 1
    return ''.join(out)


def drop_template_heads(head):
    """`template<…>` lists removed from a declaration's head, so that `class T` in them is no class."""
    while True:
        m = re.search(r'\btemplate\s*<', head)
        if not m:
            return head
        depth, j = 1, m.end()
        while j < len(head) and depth:
            depth += {'<': 1, '>': -1}.get(head[j], 0)
            j += 1
        head = head[:m.start()] + ' ' + head[j:]


CLASS_HEAD = re.compile(r'^\s*(?:(?:public|private|protected)\s*:\s*)*(?:friend\s+)?(?:class|struct|union)\s+'
                        r'((?:(?:SGCL_\w+(?:\([^)]*\))?|alignas\s*\([^)]*\)|\[\[[^\]]*\]\])\s+)*)'
                        r'([A-Za-z_]\w*)\s*(final\s*)?(?::(?!:)\s*(.*))?$', re.S)
QUALIFIED_CLASS_HEAD = re.compile(CLASS_HEAD.pattern.replace(r'([A-Za-z_]\w*)\s*(final\s*)?', r'((?:[A-Za-z_]\w*::)+[A-Za-z_]\w*)\s*(final\s*)?'),
                                  re.S)
NAMESPACE_HEAD = re.compile(r'^\s*(?:inline\s+)?namespace\s*([\w:\s]*)$', re.S)


class ClassDef:
    def __init__(self, header, namespace, outer, name, bases):
        self.header = header        # the path from the tree's root, sgcl/io/file.h
        self.namespace = namespace  # ['io'], without sgcl, inline and v1
        self.outer = outer          # the enclosing classes, ['map'] for map::builder
        self.name = name
        self.bases = bases
        self.families = None        # the text after `using families =`, when the class has the line
        self.tables = False         # a member `const detail::<X>Table* _table`
        self.close = {}             # 'close' / 'async_close' -> 'void' or 'value': what the class's own member returns

    def module(self):
        parts = self.header.split(os.sep)
        return parts[1] if len(parts) > 2 else ''

    def path(self):
        return self.namespace + self.outer + [self.name]

    def public(self):
        return 'detail' not in self.namespace and not any(n[0].isupper() for n in self.outer + [self.name])


def namespace_names(text):
    names = []
    for part in re.split(r'::', text.replace(' ', '').replace('\n', '').replace('\t', '')):
        part = re.sub(r'^inline', '', part)
        if part and part not in ('v1', 'sgcl'):
            names.append(part)
    return names


FUNCTION_HEAD = re.compile(r'^(?P<ret>[^()=]*?)\b(?P<name>[A-Za-z_]\w*)\s*\((?P<rest>.*)$', re.S)
NOT_A_FUNCTION = {'alignas', 'decltype', 'requires', 'noexcept', 'static_assert', 'if', 'while', 'for', 'switch',
                  'return', 'sizeof', 'operator', 'using', 'typedef', 'friend', 'throw', 'co_return', 'else'}
NOT_A_TYPE = {'static', 'virtual', 'inline', 'constexpr', 'consteval', 'const', 'explicit', 'friend', 'noexcept',
              'typename', 'class', 'struct', 'auto', 'void', 'bool', 'int', 'unsigned', 'long', 'short', 'char',
              'nodiscard', 'extern', 'sgcl', 'std'}


def read_function(stack, statement, functions):
    """A declaration or definition head `<return type> name(…)` inside a namespace or a class: its place, its name
    and the identifiers of its return type are added to functions; a zero-argument close() or async_close() of a
    class is noted on the class (`void` where it returns nothing, else `value`)."""
    m = FUNCTION_HEAD.match(statement)
    if not m or m.group('name') in NOT_A_FUNCTION or re.search(r'\boperator\b|\btypedef\b|\busing\b|\bfriend\b', m.group('ret')):
        return
    ret, name = m.group('ret'), m.group('name')
    idents = {i for i in re.findall(r'[A-Za-z_]\w*', ret) if i not in NOT_A_TYPE and not i.startswith('SGCL_')}
    if not idents and not re.search(r'\b(?:void|bool|int|unsigned|long|short|char|auto)\b', ret):
        return      # a constructor or a destructor
    namespace = [n for kind, v in stack if kind == 'ns' for n in v]
    outer = [v.name for kind, v in stack if kind == 'class']
    functions.append((namespace, outer, name, idents))
    top = stack[-1]
    if top[0] == 'class' and name in ('close', 'async_close') and m.group('rest').lstrip().startswith(')'):
        returns_nothing = idents <= {'task', 'async'} if name == 'async_close' else False
        if name == 'close':
            returns_nothing = re.fullmatch(r'(?:\s*(?:SGCL_\w+|static|virtual|inline|constexpr|\[\[\w+\]\]))*\s*void\s*', ret) is not None
        else:
            returns_nothing = 'expected' not in idents
        top[1].close[name] = 'void' if returns_nothing else 'value'


def read_classes(header, text):
    """Every class or struct a header defines, with the namespace and the classes it stands in, its bases and
    its `families` line; a specialization (`class X<…>`) is not read. Also the aliases of templates a namespace
    declares (`using string = basic_string<char>`), and the names of every alias a namespace `detail` declares
    (`using SliceBase = typename SliceBaseOf<…>::type`)."""
    found = []
    stack = []   # ('ns', [names]) | ('class', ClassDef) | ('other', None)
    last = 0
    aliases = []
    detail_aliases = []
    functions = []     # (namespace, enclosing classes, name, identifiers of the return type) of every declaration
    late = []          # the classes defined outside their class (`class brotli::writer final : …`), as ClassDef
    for m in re.finditer(r'[{};]', text):
        head = text[last:m.start()]
        last = m.end()
        if m.group() == '{':
            h = drop_template_heads(head)
            ns = NAMESPACE_HEAD.match(h)
            if not ns and not CLASS_HEAD.match(h) and stack and stack[-1][0] in ('ns', 'class'):
                read_function(stack, h, functions)
            cls = CLASS_HEAD.match(h) if not re.search(r'\benum\b|=|\(\s*$', h) else None
            qual = QUALIFIED_CLASS_HEAD.match(h) if not cls and not ns and not re.search(r'\benum\b|=|\(\s*$', h) else None
            if ns:
                stack.append(('ns', namespace_names(ns.group(1))))
            elif cls and not re.search(r'[<>]\s*$', h.split(':')[0]):
                namespace = [n for kind, v in stack if kind == 'ns' for n in v]
                outer = [v.name for kind, v in stack if kind == 'class']
                c = ClassDef(header, namespace, outer, cls.group(2), (cls.group(4) or '').strip())
                found.append(c)
                stack.append(('class', c))
            elif qual and not re.search(r'[<>]\s*$', h.split(':')[0]):
                namespace = [n for kind, v in stack if kind == 'ns' for n in v]
                outer = [v.name for kind, v in stack if kind == 'class']
                names = qual.group(2).split('::')
                c = ClassDef(header, namespace, outer + names[:-1], names[-1], (qual.group(4) or '').strip())
                late.append(c)
                stack.append(('class', c))
            else:
                stack.append(('other', None))
        elif m.group() == '}':
            if stack:
                stack.pop()
        else:
            top = stack[-1] if stack else None
            statement = re.sub(r'^\s*(?:(?:public|private|protected)\s*:\s*)*', '', head).strip()
            if top and top[0] in ('ns', 'class'):
                read_function(stack, drop_template_heads(statement), functions)
            if top and top[0] == 'class':
                f = re.match(r'using\s+families\s*=\s*(.*)$', statement, re.S)
                if f:
                    top[1].families = ' '.join(f.group(1).split())
                if re.match(r'const\s+(?:\w+::)*detail::\w+Table\s*\*\s*_table\b', statement):
                    top[1].tables = True
            elif not top or top[0] == 'ns':
                a = re.match(r'using\s+([a-z_]\w*)\s*=\s*([A-Za-z_]\w*)\s*<', drop_template_heads(statement))
                namespace = [n for kind, v in stack if kind == 'ns' for n in v]
                if a:
                    aliases.append((namespace, a.group(1), a.group(2)))
                d = re.match(r'using\s+(\w+)\s*=', drop_template_heads(statement).strip())
                if d and 'detail' in namespace:
                    detail_aliases.append(d.group(1))
    return found, aliases, detail_aliases, functions, late


def balanced_args(text, start):
    """The text inside the <…> that opens at start, and the index after its >."""
    depth, j = 1, start + 1
    while j < len(text) and depth:
        depth += {'<': 1, '>': -1}.get(text[j], 0)
        j += 1
    return text[start + 1:j - 1], j


def split_args(args):
    out, depth, cur = [], 0, ''
    for ch in args:
        if ch in '<([{':
            depth += 1
        elif ch in '>)]}':
            depth -= 1
        if ch == ',' and depth == 0:
            out.append(cur.strip())
            cur = ''
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def parameter_names(template_args):
    """`class D, class CharT = char` -> ['D', 'CharT']"""
    names = []
    for a in split_args(template_args):
        a = a.split('=')[0].strip()
        m = re.search(r'(\w+)\s*$', a)
        if m:
            names.append(m.group(1))
    return names


NO_NAME = {'decltype', 'requires', 'noexcept', 'alignas', 'sizeof', 'operator'}


def nodiscard_in(text):
    """The names of the functions a header (without comments and literals) declares `[[nodiscard]]`: the attribute
    on the function itself; a class marked so is not read."""
    names = set()
    for m in re.finditer(r'\[\[nodiscard\]\]', text):
        decl = re.split(r'[;{]', text[m.end():m.end() + 600], maxsplit=1)[0]
        if re.match(r'\s*(?:class|struct|enum)\b', decl):
            continue
        for n in re.finditer(r'(~?\w+)\s*\(', drop_template_heads(decl)):
            if n.group(1) not in NO_NAME:
                names.add(n.group(1))
                break
    return names


class Headers:
    """What the pages are checked against, read once from the tree's sgcl/."""

    def __init__(self, root):
        sgcl = os.path.join(root, 'sgcl')
        if not os.path.isdir(sgcl):
            raise TreeError(f'{sgcl}: no such directory; the families cannot be checked without the headers')
        self.root = root
        self.modules = sorted(d for d in os.listdir(sgcl) if os.path.isdir(os.path.join(sgcl, d)))
        self.tags = {}        # module -> {tag: [parameter] or None}
        self.providers = {}   # module -> {name: [parameter]}
        self.concepts = set()
        self.classes = []
        self.late_classes = []   # classes defined outside their class, `class brotli::writer final : …`
        self.functions = []   # (module, namespace, enclosing classes, name, identifiers of the return type)
        self.nodiscard = set()   # the names of the functions declared [[nodiscard]]
        self.aliases = []     # (header, namespace, alias, template)
        self.detail_aliases = set()   # (module, name) of an alias in a namespace detail
        for d, dirs, files in os.walk(sgcl):
            dirs.sort()
            for f in sorted(files):
                if not f.endswith('.h'):
                    continue
                path = os.path.join(d, f)
                rel = os.path.relpath(path, root)
                with open(path, encoding='utf-8', errors='replace') as h:
                    text = strip_source(h.read())
                parts = rel.split(os.sep)
                classes, aliases, detail_aliases, functions, late = read_classes(rel, text)
                self.classes += classes
                self.late_classes += late
                self.nodiscard |= nodiscard_in(text)
                self.functions += [(parts[1] if len(parts) > 2 else '',) + fn for fn in functions]
                self.aliases += [(rel,) + a for a in aliases]
                self.detail_aliases.update((parts[1], a) for a in detail_aliases)
                for m in re.finditer(r'\bnamespace\s+req\s*\{', text):
                    body = text[m.end():self._close(text, m.end())]
                    self.concepts.update(re.findall(r'\bconcept\s+(\w+)', body))
                if len(parts) == 3 and f == 'family.h':
                    self.tags[parts[1]] = self._tags(text)
                if len(parts) == 4 and parts[2] == 'mixin' and f != 'mixin.h':
                    m = re.search(r'template\s*<', text)
                    for m in re.finditer(r'\btemplate\s*<', text):
                        args, end = balanced_args(text, m.end() - 1)
                        c = re.match(r'\s*(?:class|struct)\s+' + re.escape(f[:-2]) + r'\b\s*(?:final\s*)?[:{]', text[end:])
                        if c:
                            self.providers.setdefault(parts[1], {})[f[:-2]] = parameter_names(args)
                            break
        if not any(self.tags.values()):
            raise TreeError(f'{sgcl}: no tag in a family.h; the families cannot be checked')
        self.values = [c for c in self.classes if c.tables and c.public()]

    @staticmethod
    def _close(text, start):
        depth, j = 1, start
        while j < len(text) and depth:
            depth += {'{': 1, '}': -1}.get(text[j], 0)
            j += 1
        return j - 1

    def _tags(self, text):
        """The structs that stand directly in a `family` namespace of the header, a template's parameter with
        them."""
        tags = {}
        for m in re.finditer(r'\bnamespace\s+([\w:\s]*?)\s*\{', text):
            if namespace_names(m.group(1))[-1:] != ['family']:
                continue
            body_start = m.end()
            body = text[body_start:self._close(text, body_start)]
            depth, last = 0, 0
            for b in re.finditer(r'[{};]', body):
                if b.group() == '{':
                    if depth == 0:
                        self._tag(tags, body[last:b.start()])
                    depth += 1
                elif b.group() == '}':
                    depth -= 1
                elif depth == 0:
                    self._tag(tags, body[last:b.start()])
                if depth == 0 or b.group() == '{' and depth == 1:
                    last = b.end()
        return tags

    @staticmethod
    def _tag(tags, head):
        m = re.match(r'\s*(?:template\s*<(.*)>\s*)?struct\s+([a-z_]\w*)\s*$', head, re.S)
        if m:
            params = parameter_names(m.group(1)) if m.group(1) is not None else None
            if m.group(2) not in tags or params is not None:
                tags[m.group(2)] = params

    def classes_by_name(self, name):
        """Every class of the headers, a class defined outside its class too, of this unqualified name."""
        if not hasattr(self, '_by_name'):
            self._by_name = {}
            for c in self.classes + self.late_classes:
                self._by_name.setdefault(c.name, []).append(c)
        return self._by_name.get(name, [])

    def functions_named(self, name):
        """Every declaration `name` of the headers: (module, namespace, enclosing classes, name, identifiers)."""
        if not hasattr(self, '_functions_by_name'):
            self._functions_by_name = {}
            for f in self.functions:
                self._functions_by_name.setdefault(f[3], []).append(f)
        return self._functions_by_name.get(name, [])

    def provider_module(self, name, spelled, home):
        """The module of the provider a base or a heading names: `io::mixin::reader` io's, `sgcl::mixin::x`
        core's, a bare `mixin::x` the module of the class that names it when that module has one, else core's."""
        if spelled and spelled != 'sgcl':
            return spelled
        if not spelled and home in self.providers and name in self.providers[home]:
            return home
        return 'core'

    def find_class(self, header, path):
        """The class a page documents: by its header and its qualified name, through an alias of a template
        (`string` = `basic_string<char>`) where the header defines none of that name."""
        cands = [c for c in self.classes if c.header == header]
        exact = [c for c in cands if c.path() == path]
        if exact:
            return exact[0]
        for h, ns, alias, template in self.aliases:
            if h == header and alias == path[-1] and ns == path[:-1]:
                return self.find_class(header, path[:-1] + [template])
        by_name = [c for c in cands if c.name == path[-1] and c.public()]
        return by_name[0] if len(by_name) == 1 else None


_headers = []


def headers():
    if not _headers:
        _headers.append(Headers(ROOT))
    return _headers[0]


# ---------------------------------------------------------------------------------------------------------------
# The pages

def slug(heading):
    """GitHub's anchor of a heading: lower case, punctuation dropped, spaces to hyphens."""
    text = heading.replace('\\', '').strip().lower()
    text = re.sub(r'[^\w\- ]', '', text)
    return text.replace(' ', '-')


_anchor_cache = {}


def anchors(path):
    if path not in _anchor_cache:
        found, code = set(), False
        try:
            with open(path, encoding='utf-8') as f:
                for line in f:
                    if line.startswith('```'):
                        code = not code
                    elif not code:
                        m = re.match(r'#{1,6} (.*)$', line.rstrip())
                        if m:
                            found.add(slug(m.group(1)))
        except OSError:
            pass
        _anchor_cache[path] = found
    return _anchor_cache[path]


def strip_code_spans(line):
    return re.sub(r'`[^`]*`', '``', line)


_module_readme_cache = {}


def is_module_readme(path):
    """The README of a module (or of a group of a module, mixin/): its names block names the namespace,
    `#include "sgcl/core.h"   // namespace sgcl`. The README of a class's directory (vector/README.md) does not."""
    if path not in _module_readme_cache:
        found = False
        try:
            with open(path, encoding='utf-8') as f:
                m = re.search(r'^```cpp\n(.*?)^```', f.read(), re.S | re.M)
            found = bool(m) and '// namespace' in m.group(1)
        except OSError:
            pass
        _module_readme_cache[path] = found
    return _module_readme_cache[path]


def is_class_dir(directory):
    """A class's directory: its page is the README.md in it (vector/README.md), beside the pages of its methods."""
    readme = os.path.join(directory, 'README.md')
    return os.path.exists(readme) and not is_module_readme(readme)


def group_of(path):
    """('family'|'mixin'|'req', module, the rest of the path) for a page under a module's family/, mixin/ or
    req/ (docs/sgcl/io/family/reader.md: ('family', 'io', ['reader.md'])); None for any other page."""
    rel = os.path.relpath(path, DOCS).split(os.sep)
    if len(rel) >= 3 and rel[1] in ('family', 'mixin', 'req'):
        return rel[1], rel[0], rel[2:]
    return None


def kind_of(path):
    """method, class, req, readme, modules, benchmarks, tool, tools-index, prose or other."""
    if os.path.commonpath([os.path.abspath(path), TOOLS]) == TOOLS:
        return 'tools-index' if os.path.basename(path) == 'README.md' else 'tool'
    # a page of docs/ outside the reference (docs/sgcl) and the tools' pages: an account in prose, the engine's
    # pages of docs/garbage_collector among them (package 1084), read as the tools' pages are, no reference page
    if os.path.commonpath([os.path.abspath(path), DOCS]) != DOCS:
        return 'benchmarks' if os.path.basename(path) == 'benchmarks.md' else 'prose'
    rel = os.path.relpath(path, DOCS)
    name = os.path.basename(path)
    directory = os.path.dirname(path)
    if rel == 'README.md':
        return 'modules'
    if name == 'README.md':
        return 'readme' if is_module_readme(path) else 'class'
    if name == 'benchmarks.md':
        return 'benchmarks'
    if os.path.basename(directory) == 'req':
        return 'req'
    if is_class_dir(directory):   # vector/insert.md beside vector/README.md
        return 'method'
    return 'class'


def role_of(path, kind):
    """What a page is under the model of DESIGN 734: family, family-readme, provider, provider-readme, req,
    req-readme, or None; an interface value's page is found by its class (Page.role)."""
    g = group_of(path)
    if not g:
        return None
    group, _, rest = g
    if group == 'family':
        return 'family-readme' if rest == ['README.md'] else ('family' if len(rest) == 1 else None)
    if group == 'req':
        return 'req-readme' if rest == ['README.md'] else ('req' if len(rest) == 1 else None)
    if rest == ['README.md']:
        return 'provider-readme'
    if (len(rest) == 2 and rest[1] == 'README.md') or (len(rest) == 1 and kind == 'class'):
        return 'provider'
    return None


class Page:
    def __init__(self, path):
        self.path = path
        self.rel = os.path.relpath(path, ROOT)
        with open(path, encoding='utf-8') as f:
            self.lines = f.read().split('\n')
        self.kind = kind_of(path)
        self.findings = []
        self.is_constructor = False
        # the lines outside ``` blocks, and the blocks themselves
        self.prose, self.blocks, code = [], [], None
        for i, line in enumerate(self.lines, 1):
            if line.startswith('```'):
                if code is None:
                    code = (i, line[3:].strip(), [])
                else:
                    self.blocks.append(code)
                    code = None
            elif code is not None:
                code[2].append(line)
            else:
                self.prose.append((i, line))
        if self.kind == 'class':
            self.kind = self._kind_by_names()
        self.role = role_of(path, self.kind)
        g = group_of(path)
        self.module = g[1] if g else os.path.relpath(path, DOCS).split(os.sep)[0]
        self._class = False
        if self.role is None and self.kind == 'class':
            c = self.documented_class()
            if c is not None and c in headers().values:
                self.role = 'value'

    def _kind_by_names(self):
        """A page outside a class's directory: a class, a function, an enumeration or a constant, by what its
        names block declares under the name of its title."""
        if not self.blocks or self.blocks[0][1] != 'cpp':
            return 'class'
        titles = self.headings(1)
        if not titles:
            return 'class'
        name = re.split(r'::', titles[0][1].split(',')[0].split(' ')[0].replace('\\', ''))[-1]
        name = re.sub(r'<.*', '', name)
        text = '\n'.join(self.blocks[0][2])
        n = re.escape(name)
        if re.search(r'\benum\s+(class\s+|struct\s+)?' + n + r'\b', text):
            return 'enum'
        if re.search(r'\b(class|struct)\s+' + n + r'\b', text) or re.search(r'\bnamespace\s+[\w:]*\b' + n + r'\s*\{', text):
            return 'class'
        if re.search(r'\b' + n + r'\s*\(', text):
            return 'function'
        if re.search(r'\b(constexpr|const|extern)\b[^;(]*\b' + n + r'\b[^;(]*[;=]', text):
            return 'constant'
        return 'class'

    def report(self, line, rule, what):
        self.findings.append(f'{self.rel}:{line}: {rule}: {what}')

    def headings(self, level):
        mark = '#' * level + ' '
        return [(i, l[len(mark):].strip()) for i, l in self.prose if l.startswith(mark)]

    def title(self):
        t = self.headings(1)
        return t[0] if t else (1, '')

    def names_block(self):
        return self.blocks[0] if self.blocks and self.blocks[0][1] == 'cpp' else None

    def documented_class(self):
        """The ClassDef of the class the page documents: the first header of its names block, the qualified name
        of its title; None where the headers give none (an alias, a concept, a function)."""
        if self._class is not False:
            return self._class
        self._class = None
        names = self.names_block()
        if names:
            inc = re.search(r'#include\s+[<"](sgcl/[^">]+\.h)[>"]', '\n'.join(names[2]))
            title = self.title()[1].replace('\\', '')
            title = re.sub(r'\s*\(.*$', '', title.strip())
            depth, plain = 0, ''
            for ch in title:
                depth += {'<': 1, '>': -1}.get(ch, 0)
                if depth == 0 and ch == ',':
                    break       # a title of several names, `a, b`: the first; a comma inside <…> is a parameter's
                if depth == 0 and ch != '>':
                    plain += ch
            path = [n for n in plain.split('::') if n and n != 'sgcl']
            if inc and path and re.fullmatch(r'\w+', path[-1]):
                self._class = headers().find_class(inc.group(1), path)
        return self._class

    def sections(self):
        """{heading: (line, [prose lines up to the next `## `])} of the page's `## ` sections."""
        out, current = {}, None
        for i, l in self.prose:
            if l.startswith('## '):
                current = l[3:].strip()
                out[current] = (i, [])
            elif current is not None:
                out[current][1].append((i, l))
        return out

    def description(self):
        """The prose between the names block (or the title) and the first `## ` section."""
        names = self.names_block()
        start = names[0] + len(names[2]) + 1 if names else self.title()[0]
        out = []
        for i, l in self.prose:
            if i <= start:
                continue
            if l.startswith('## '):
                break
            out.append((i, l))
        return out

    def programs(self):
        return [(line, body) for line, lang, body in self.blocks if lang == 'cpp' and 'int main(' in '\n'.join(body)]


def check_breadcrumb(p):
    if p.kind == 'modules':
        return
    first = next(((i, l) for i, l in enumerate(p.lines, 1) if l.strip()), (1, ''))
    if not re.match(r'\[sgcl\]\([^)]*\) › ', first[1]):
        p.report(first[0], 'breadcrumb', 'the page does not open with `[sgcl](…) › …`')


def check_title(p):
    titles = p.headings(1)
    if len(titles) != 1:
        p.report(titles[1][0] if len(titles) > 1 else 1, 'title', f'{len(titles)} titles, one expected')
        return
    line, title = titles[0]
    if p.kind not in ('modules', 'benchmarks') and not title.startswith('sgcl::'):
        p.report(line, 'title', 'not qualified with sgcl::')
    if re.search(r'(?<!\\)[<>]', strip_code_spans(title)):
        p.report(line, 'title', 'an unescaped < or >: write \\< and \\>')
    if p.kind == 'class' and p.blocks and '\\<' not in title:
        names = '\n'.join(p.blocks[0][2])
        last = re.split(r'::|, ', title.split(' ')[0])[-1]
        if re.search(r'template<[^\n]*>\s*\n?\s*(class|struct)\s+' + re.escape(last) + r'\b', names):
            p.report(line, 'title', f'{last} is a template: the title carries its parameters')


def check_html(p):
    for i, line in p.prose:
        if re.search(r'(?<!\\)<[A-Za-z/][^>\n]*(?<!\\)>', strip_code_spans(line)):
            p.report(i, 'html', 'an HTML tag outside code (or an unescaped <T>)')


LINK = re.compile(r'\[((?:[^\[\]]|\[[^\]]*\])*)\]\(([^)\s]+)\)')


def _links(p, prose=None):
    """The links of the prose with the line they start on, a link whose text runs over a line break included."""
    prose = p.prose if prose is None else prose
    for k, (i, line) in enumerate(prose):
        for m in LINK.finditer(line):
            yield i, m
        if k + 1 < len(prose) and prose[k + 1][0] == i + 1 and line.strip():
            joined = line + ' ' + prose[k + 1][1]
            for m in LINK.finditer(joined):
                if m.start() < len(line) < m.end() - 1 and '](' not in line[m.start():]:
                    yield i, m


def link_targets(p, prose):
    """The files the relative links of these prose lines name, normalized."""
    out = []
    for _, m in _links(p, prose):
        target = m.group(2)
        if re.match(r'[a-z]+:', target):
            continue
        file = target.partition('#')[0]
        out.append(os.path.normpath(os.path.join(os.path.dirname(p.path), file)) if file else p.path)
    return out


def check_links(p):
    for i, m in _links(p):
        text, target = m.group(1), m.group(2)
        if '`' in text:
            p.report(i, 'link-text', f'backticks in the text of [{text}]')
        if re.search(r'(?<!\\)<', text):
            p.report(i, 'link-text', f'an unescaped < in the text of [{text}]')
        if re.match(r'[a-z]+:', target):
            continue
        file, _, anchor = target.partition('#')
        dest = os.path.normpath(os.path.join(os.path.dirname(p.path), file)) if file else p.path
        if not os.path.exists(dest):
            p.report(i, 'link', f'{target}: no such file')
        elif anchor and dest.endswith('.md') and anchor not in anchors(dest):
            p.report(i, 'link', f'{target}: no such heading')


def check_tables(p):
    previous = ''
    for i, line in p.prose:
        if re.match(r'\|\s*:?-{3,}', line):
            header = previous
            cells = [c.strip() for c in header.strip().strip('|').split('|')]
            if not header.startswith('|') or not any(cells):
                p.report(i - 1, 'table', 'a table without a header row')
            else:
                if cells[0] == 'Page':
                    p.report(i - 1, 'table', 'the first column is named after what the table lists, not Page')
                for c in cells:
                    if not c or not (c[0].isupper() or c[0] in '`['):
                        p.report(i - 1, 'table', f'the column "{c}" does not start with a capital letter')
        previous = line


def is_statements(text):
    """Code that runs, not declarations: a call to print or assert, a member call, an assignment."""
    for line in text.split('\n'):
        l = line.split('//')[0].strip()
        if not l or l.startswith(('template', 'using', '#')):
            continue
        if re.search(r'\b(assert|static_assert|println|print)\(|std::cout|\w\.\w+\(|\w->\w', l):
            return True
        if l.endswith(';') and re.search(r'[^=!<>]=[^=]', l) and not re.search(r'= *(default|delete|0)\b', l) \
                and 'constexpr' not in l:
            return True
    return False


def check_blocks(p):
    for n, (line, lang, body) in enumerate(p.blocks):
        if lang != 'cpp':
            continue
        text = '\n'.join(body)
        program = 'int main(' in text
        if program:
            for k, l in enumerate(body, line + 1):
                if re.search(r'\bdetail::', l.split('//')[0]):
                    p.report(k, 'detail', 'a program names detail::, a gap in the public API to report')
        if p.kind in README_KINDS and program:
            p.report(line, 'readme', 'a README has no program')
        if n > 0 and not program and p.kind != 'readme' and is_statements(text):
            p.report(line, 'fragment', 'a cpp block that is not a program')
        if not program:
            check_overload_numbers(p, line, body)


_INCLUDE_TREE = {}


def check_includes(p):
    """A header of the tree is included by its path from the root in angle brackets, in a program and in a names block
    alike, and the remark of a names block names the module's header so: `#include <sgcl/net/http/client.h>   // or
    <sgcl/net/http.h>` (RULES 5, STYLE section 1; DESIGN 1024). A quoted name of no file of the tree (a header the
    program's build makes) is not read."""
    tree = _INCLUDE_TREE.get(ROOT)
    if tree is None:
        tree = _INCLUDE_TREE[ROOT] = include_spelling.Tree(ROOT)
    for line, lang, body in p.blocks:
        if lang != 'cpp':
            continue
        for k, l in enumerate(body, line + 1):
            if 'include' not in l:
                continue
            kind, new = include_spelling.page_line(tree, l)
            if kind == 'quoted':
                p.report(k, 'include', f'`{l.strip()}`: a header of the tree is included by its path from the root in '
                                       f'angle brackets, `{new.strip()}`')


# ---------------------------------------------------------------------------------------------------------------
# The results a program drops (STYLE, section 2; DESIGN 981): V1, a `(void)` cast of a call; V2, a close() nobody reads

CALL_MARK = re.compile(r'//\s*nodiscard:\s*\S')


def program_lines(body):
    """A program's lines without comments, string and character literals (emptied): one entry per line."""
    return strip_source('\n'.join(body)).split('\n')


def code_end(code, i, c):
    """From code[i][c:], the line and the column after the `;` that ends the statement (a `;` at depth 0 of
    brackets), within 40 lines; None where there is none."""
    depth, j = 0, i
    while j < len(code) and j < i + 40:
        line = code[j]
        while c < len(line):
            ch = line[c]
            if ch in '([{':
                depth += 1
            elif ch in ')]}':
                depth -= 1
                if depth < 0:
                    return None
            elif ch == ';' and depth == 0:
                return j, c + 1
            c += 1
        j += 1
        c = 0
    return None


def statement_text(code, i, c, end):
    """The text of code[i][c:] up to the `;` of end = (line, column after it), the lines joined by a space."""
    j, e = end
    if j == i:
        return code[i][c:e - 1].strip()
    return ' '.join([code[i][c:].strip()] + [l.strip() for l in code[i + 1:j]] + [code[j][:e - 1].strip()])


def last_call(expr):
    """The name of the last call at depth 0 of an expression (`a.f(x)->g<T>(y)` -> `g`), '' where it ends in none."""
    e = expr.rstrip()
    if not e.endswith(')'):
        return ''
    depth = 0
    for k in range(len(e) - 1, -1, -1):
        if e[k] == ')':
            depth += 1
        elif e[k] == '(':
            depth -= 1
            if depth == 0:
                head = e[:k].rstrip()
                if head.endswith('>'):
                    d = 0
                    for m in range(len(head) - 1, -1, -1):
                        d += {'>': 1, '<': -1}.get(head[m], 0)
                        if d == 0:
                            head = head[:m].rstrip()
                            break
                m = re.search(r'(\w+)\s*$', head)
                return m.group(1) if m else ''
    return ''


def unwrapped(expr):
    """expr without the parentheses that enclose all of it: `(a + f(x))` -> `a + f(x)`; `(a)(b)` stays."""
    e = expr.strip()
    while e.startswith('(') and e.endswith(')'):
        depth = 0
        for k, ch in enumerate(e):
            if ch == '(':
                depth += 1
            elif ch == ')':
                depth -= 1
                if depth == 0:
                    break
        if k != len(e) - 1:
            break
        e = e[1:-1].strip()
    return e


def check_voids(p):
    """V1: in a program, a `(void)` cast of a call. A result the program drops is written plainly; the cast stands
    only before the result of a function the headers declare [[nodiscard]], on a line ending with the mark
    `// nodiscard: <why>`; the mark on any other call is itself a finding."""
    for line, body in p.programs():
        if '(void)' not in '\n'.join(body):
            continue
        code = program_lines(body)
        for i, l in enumerate(code):
            for m in re.finditer(r'(?<![\w>])\(void\)', l):
                end = code_end(code, i, m.end())
                if end is None:
                    continue
                expr = unwrapped(statement_text(code, i, m.end(), end))
                expr = unwrapped(re.sub(r'^co_await\s+', '', expr))
                if re.fullmatch(r'[A-Za-z_]\w*', expr):
                    continue        # `(void)x;`: a variable, no result of a call
                name = last_call(expr)
                if not name:
                    p.report(line + 1 + i, 'V1', '`(void)` before an expression that is no call and no bare name: '
                                                 'write the statement plainly, or leave it out')
                    continue
                marked = any(c.start() >= len(l.rstrip()) for c in CALL_MARK.finditer(body[i]))
                declared = name in headers().nodiscard
                k = line + 1 + i
                if marked and declared:
                    continue
                if marked:
                    p.report(k, 'V1', f'the mark `// nodiscard:` on {name}(…), which the headers do not declare '
                                      '[[nodiscard]]: write the call plainly')
                elif declared:
                    p.report(k, 'V1', f'`(void)` before {name}(…), a [[nodiscard]] result: the line ends with the '
                                      'mark `// nodiscard: <why the program drops it>`')
                else:
                    p.report(k, 'V1', f'`(void)` before {name}(…): a result the program drops is written plainly '
                                      '(`(void)` stands only before a [[nodiscard]] result, with the mark '
                                      '`// nodiscard: <why>`)')


# where a statement can start: the line's start, after `;`, `{`, `}`, a `)` that is not the cast `(void)`, `else`, `do`
START = r'(?:^|[;{}]|(?<!\(void)\)|\belse\b|\bdo\b)'
CLOSE_STATEMENTS = [
    (re.compile(START + r'\s*([A-Za-z_]\w*)\s*(?:\.|->)\s*close\s*\(\s*\)\s*;'), 'close'),
    (re.compile(START + r'\s*co_await\s+([A-Za-z_]\w*)\s*(?:\.|->)\s*async_close\s*\(\s*\)\s*;'), 'async_close'),
    (re.compile(START + r'\s*([A-Za-z_]\w*)\s*(?:\.|->)\s*async_close\s*\(\s*\)\s*\.\s*wait\s*\(\s*\)\s*;'),
     'async_close'),
]
NOT_A_DECLARED_TYPE = {'return', 'auto', 'co_await', 'new', 'delete', 'const', 'else', 'throw', 'co_return', 'case',
                       'typename', 'sizeof', 'if', 'while', 'for'}


def classes_named(parts, public=True):
    """The classes whose qualified name is parts (`['net', 'ssh', 'client']`), as the programs spell it, a class
    defined outside its class included; with public=False, the classes of `detail` too."""
    parts = [x for x in parts if x != 'sgcl']
    if not parts:
        return []
    return [c for c in headers().classes_by_name(parts[-1]) if (c.public() or not public) and c.path() == parts]


def base_names(bases):
    """The class names of a base clause (`public detail::WriterHandle<X, Y>, mixin::z<X>` -> WriterHandle, z)."""
    names = []
    for b in split_args(bases):
        b = re.sub(r'\b(?:public|protected|private|virtual)\b', '', b)
        b = re.sub(r'<.*', '', b, flags=re.S).strip()
        if b:
            names.append(b.split('::')[-1])
    return names


def class_close(c, member, seen=()):
    """What close (or async_close) of a class returns, `value` or `void`: its own member, else a base's; async_close
    of a class that has a close but no async_close of its own follows that close (STYLE: `x` and `async_x`)."""
    own = c.close.get(member) or (c.close.get('close') if member == 'async_close' else None)
    if own or c in seen:
        return own
    kinds = set()
    for name in base_names(c.bases):
        for b in headers().classes_by_name(name):
            if b in headers().classes:
                kinds.add(class_close(b, member, seen + (c,)))
    kinds.discard(None)
    return kinds.pop() if len(kinds) == 1 else None


def close_kind(classes, member):
    """`value` or `void`: what close of these classes returns, when those that have one agree; else None."""
    kinds = {class_close(c, member) for c in classes}
    kinds.discard(None)
    return kinds.pop() if len(kinds) == 1 else None


def returned_classes(module, namespace, outer, name):
    """The classes of the module named in the return types of the declarations `name`: of a function in that
    namespace, or of a member of that class (`outer`); with neither, of any in the module."""
    idents = set()
    for m, ns, out, n, ids in headers().functions_named(name):
        if m == module and (out[-len(outer):] == outer if outer else (not namespace or ns[-len(namespace):] == namespace)):
            idents |= ids
    return [c for i in sorted(idents) for c in headers().classes_by_name(i) if c.public() and c.module() == module]


def init_classes(before, init):
    """The classes an initializer makes: its callee (`net::ssh::client::connect(…)`, `l.accept()`) a class's
    constructor, a static member or a function of a module, a member of an object the program declares; the
    classes the headers name in its return type; [] where it cannot be told."""
    init = re.sub(r'^\s*(?:co_await\s+|\*\s*|std::move\s*\(\s*)', '', init)
    m = re.match(r'((?:sgcl\s*::\s*)?[A-Za-z_]\w*(?:\s*::\s*[A-Za-z_]\w*)*)\s*(?:<[^()]*>)?\s*\(', init)
    if m:
        parts = [x.strip() for x in m.group(1).split('::') if x.strip() != 'sgcl']
        own = classes_named(parts)                                    # the constructor of a class
        if own:
            return own
        for owner in (classes_named(parts[:-1]) if len(parts) > 1 else []):   # a static member of a class
            made = returned_classes(owner.module(), [], owner.outer + [owner.name], parts[-1])
            if made:
                return made
        module = parts[0] if parts[0] in headers().modules else 'core'
        sub = parts[1:-1] if parts[0] in headers().modules else parts[:-1]
        return returned_classes(module, sub, None, parts[-1])         # a function of the module
    m = re.match(r'((?:sgcl\s*::\s*)?[A-Za-z_]\w*(?:\s*::\s*[A-Za-z_]\w*)*)\s*(?:\.|->)\s*([A-Za-z_]\w*)\s*\(', init)
    if m:
        parts = [x.strip() for x in m.group(1).split('::') if x.strip() != 'sgcl']
        if len(parts) == 1:                                           # a member of an object of the program
            made = []
            for c in declared_classes(before, parts[0]):
                made += returned_classes(c.module(), [], c.outer + [c.name], m.group(2))
            return made
        module = parts[0] if parts[0] in headers().modules else 'core'  # `encoding::base64::standard.encoder_to(…)`
        return returned_classes(module, [], None, m.group(2))
    return []


def declared_classes(before, recv):
    """The classes of recv, from its declaration in the program text before the statement: `auto recv = <initializer>`,
    `auto [recv, …] = <initializer>` or `<type> recv`; [] where there is none or it cannot be told."""
    best = None
    for m in re.finditer(r'\bauto\s*(?:&&|&)?\s*(?:' + recv + r'|\[[^\]]*\b' + recv + r'\b[^\]]*\])\s*=\s*', before):
        end = text_end(before, m.end())
        if end is not None and (best is None or m.start() > best[0]):
            best = (m.start(), 'init', before[m.end():end], before[:m.start()])
    for m in re.finditer(r'(?<![\w:.>])((?:[A-Za-z_]\w*\s*::\s*)*[A-Za-z_]\w*)\s*(?:<[^;(){}]*>)?\s*(?:&&|&|\*)?\s+' + recv
                         + r'\s*(?=[({=;,)])', before):
        if m.group(1) not in NOT_A_DECLARED_TYPE and (best is None or m.start() > best[0]):
            best = (m.start(), 'type', m.group(1), '')
    if best is None:
        return []
    if best[1] == 'init':
        return init_classes(best[3], best[2])
    return classes_named([x.strip() for x in best[2].split('::')])


def text_end(text, c):
    """The index of the `;` at depth 0 of brackets after text[c:], None where there is none."""
    depth = 0
    for k in range(c, len(text)):
        ch = text[k]
        if ch in '([{':
            depth += 1
        elif ch in ')]}':
            depth -= 1
            if depth < 0:
                return None
        elif ch == ';' and depth == 0:
            return k
    return None


def check_closes(p):
    """V2: in a program, `x.close();` (or `co_await x.async_close();`) as a statement of its own where the headers
    say the close of x returns a result: the first error of the writes of an object surfaces there, so a program
    that closes checks it. Only a receiver the program declares, by `auto x = <a class, a static member or a
    function of a module>(…)` or by its type, is told apart; any other is passed."""
    for line, body in p.programs():
        if 'close()' not in '\n'.join(body).replace(' ', ''):
            continue
        code = program_lines(body)
        for i, l in enumerate(code):
            for pattern, member in CLOSE_STATEMENTS:
                m = pattern.search(l)
                if not m:
                    continue
                before = '\n'.join(code[:i + 1])[:sum(len(x) + 1 for x in code[:i]) + m.start(1)]
                if close_kind(declared_classes(before, m.group(1)), member) == 'value':
                    p.report(line + 1 + i, 'V2', f'`{m.group(1)}.{member}()` drops its result, which tells whether the '
                             'object closed cleanly (the first error of a writer\'s writes); check it, '
                             '`if (auto done = ...; !done) println("{}", done.error().message());` or print '
                             '`.has_value()`')


def check_overload_numbers(p, line, body):
    """Overload numbers are `// (n)` comments in one column per block: the longest declaration
    line of the block (its code, without a trailing comment) plus 4 spaces."""
    numbered = []
    longest = 0
    for k, l in enumerate(body, line + 1):
        if re.match(r'\s*/\*\(\d+\)\*/', l):
            p.report(k, 'overloads', 'the old form /*(n)*/: number an overload `// (n)` on the right')
        s = l.strip()
        if not s or s.startswith('#') or s.startswith('//'):
            continue
        m = re.search(r'//\s*\(\d+\)', l)
        if m:
            numbered.append((k, m.start()))
        code = l[:m.start()] if m else re.sub(r'\s*//.*$', '', l)
        longest = max(longest, len(code.rstrip()))
    for k, col in numbered:
        if col != longest + 4:
            p.report(k, 'overloads', f'`// (n)` at column {col + 1}, the block\'s is {longest + 5} '
                                     '(the longest declaration line plus 4 spaces)')


def check_order(p, allowed, required=(), rule='sections'):
    seen = p.headings(2)
    names = [h for _, h in seen]
    for i, h in seen:
        if h == 'Members':
            p.report(i, rule, '`## Members` is the old form: tables, and a page per method')
        elif h not in allowed:
            p.report(i, rule, f'`## {h}` is not a section of this kind of page')
    order = [allowed.index(h) for h in names if h in allowed]
    if order != sorted(order):
        p.report(seen[0][0] if seen else 1, rule, 'the sections are out of order: ' + ', '.join(names))
    for r in required:
        if r not in names and not (r == 'Return value' and p.is_constructor):
            p.report(1, rule, f'`## {r}` is missing')


def check_sections(p):
    p.is_constructor = p.kind == 'method' and \
        os.path.basename(p.path) == os.path.basename(os.path.dirname(p.path)) + '.md'
    if p.role == 'family':
        check_order(p, FAMILY_SECTIONS, FAMILY_SECTIONS, 'family-sections')
        return
    if p.role == 'family-readme':
        check_order(p, FAMILY_README_SECTIONS, FAMILY_README_SECTIONS, 'family-readme')
    elif p.role == 'provider-readme':
        check_order(p, PROVIDER_README_SECTIONS + ['Families'], PROVIDER_README_SECTIONS, 'provider-readme')
        for i, h in p.headings(2):
            if h == 'Families':
                p.report(i, 'provider-readme', '`## Families` is on the README of the families alone')
    if p.kind == 'method':
        check_order(p, METHOD_SECTIONS, METHOD_REQUIRED)
    elif p.kind == 'function':
        check_order(p, FUNCTION_SECTIONS, METHOD_REQUIRED)
    elif p.kind == 'enum':
        check_order(p, ENUM_SECTIONS, ['See also'])
    elif p.kind == 'class':
        check_order(p, CLASS_SECTIONS)
    elif p.kind == 'req':
        check_order(p, REQ_SECTIONS, ['Satisfied by', 'Example', 'See also'])
    elif p.kind == 'readme':
        names = [h for _, h in p.headings(2)]
        if 'Example' in names or 'Examples' in names:
            p.report(1, 'readme', 'a README has no `## Example`')
        if p.role is None:
            order = [README_SECTIONS.index(h) for h in names if h in ('Mixins', 'Families', 'Requirements')]
            if order != sorted(order):
                p.report(1, 'readme', 'the tables stand in the order Mixins, Families, Requirements')


def check_readme_tables(p):
    if p.kind not in README_KINDS:
        return
    rows = []
    for i, line in p.prose + [(0, '')]:
        m = re.match(r'\| \[([^\]]*)\]', line)
        if m:
            rows.append((i, m.group(1).replace('\\', '').lower()))
            continue
        names = [n for _, n in rows]
        if names != sorted(names):
            p.report(rows[0][0], 'readme', 'the rows of the table are not alphabetical')
        rows = []


def check_files(p):
    stem = os.path.basename(p.path)[:-3]
    if not re.fullmatch(r'[A-Za-z0-9_-]+', stem):
        p.report(1, 'file-name', f'{stem}.md: letters, digits, _ and - alone')
    if stem.startswith('operator') and stem not in OPERATOR_PAGES:
        p.report(1, 'file-name', f'{stem}.md: an operator page is one of ' + ', '.join(sorted(OPERATOR_PAGES)))
    if stem.startswith('async_') and os.path.exists(os.path.join(os.path.dirname(p.path), stem[6:] + '.md')):
        p.report(1, 'async-pair', f'{stem} belongs on the page of {stem[6:]}')
    if p.kind == 'constant' and stem != 'config':
        p.report(1, 'constant', 'a constant or a variable has no page: a row of the table that declares it')


def check_enum(p):
    if p.kind != 'enum':
        return
    if not any(re.match(r'\|\s*Value\s*\|', l) for _, l in p.prose):
        p.report(1, 'enum', 'no table `Value | Description` of the enumerators')


_box_cache = []


def box_list():
    """The pages of tools/box_types.txt, {absolute path: line of the list}: the first word of every line that
    is not a comment or blank."""
    if not _box_cache:
        listed = {}
        try:
            with open(BOX_LIST, encoding='utf-8') as f:
                for n, line in enumerate(f, 1):
                    if line.strip() and not line.startswith('#'):
                        listed[os.path.normpath(os.path.join(ROOT, line.split()[0]))] = n
        except OSError:
            pass
        _box_cache.append(listed)
    return _box_cache[0]


def box_hits(p):
    return [(i, l) for i, l in p.prose if 'Requires [box]' in l or 'Requires box' in l
            or 'Requires [rooted]' in l or 'Requires rooted' in l]


def check_box(p):
    """The line of box: on the page of a type that holds a tracked word, the one listed in
    tools/box_types.txt, directly under the names block, once; on any other page, none."""
    hits = box_hits(p)
    if p.path not in box_list():
        for i, _ in hits:
            p.report(i, 'box', 'the line of box on a page not in tools/box_types.txt: its type holds no '
                               'tracked word, or the list misses it')
        return
    for i, _ in hits[1:]:
        p.report(i, 'box', 'the line of box appears once')
    if not hits:
        p.report(1, 'box', 'listed in tools/box_types.txt, no line `**Requires [box](…) outside a stack or '
                           'a managed object.**` under the names block')
        return
    i, line = hits[0]
    m = BOX_LINE.fullmatch(line)
    if not m:
        p.report(i, 'box', 'not the line exactly: `**Requires [box](…) outside a stack or a managed object.**`')
    elif os.path.normpath(os.path.join(os.path.dirname(p.path), m.group(1))) != BOX_PAGE:
        p.report(i, 'box', f'{m.group(1)}: the link goes to docs/sgcl/core/box/README.md')
    names = p.blocks[0] if p.blocks and p.blocks[0][1] == 'cpp' else None
    end = names[0] + len(names[2]) + 1 if names else 0   # the closing ``` of the names block
    if not names or i != end + 2 or p.lines[end].strip() or (i < len(p.lines) and p.lines[i].strip()):
        p.report(i, 'box', 'the line of box stands directly under the names block, a blank line before and after')


def check_box_list(findings):
    for path, n in box_list().items():
        if not os.path.exists(path):
            findings.append(f'tools/box_types.txt:{n}: box: {os.path.relpath(path, ROOT)}: no such page')


def check_prose_page(p):
    """A page of docs/ outside docs/sgcl and docs/tools (docs/garbage_collector's account of the engine): no
    reference page, so neither a breadcrumb nor a reference page's sections, one title (package 1084)."""
    first = next(((i, l) for i, l in enumerate(p.lines, 1) if l.strip()), (1, ''))
    if re.match(r'\[sgcl\]\([^)]*\) › ', first[1]):
        p.report(first[0], 'prose-page', 'a page outside the reference has no breadcrumb')
    titles = p.headings(1)
    if len(titles) != 1:
        p.report(titles[1][0] if len(titles) > 1 else 1, 'prose-page', f'{len(titles)} titles, one expected')
    for i, h in p.headings(2):
        if h in REFERENCE_SECTIONS:
            p.report(i, 'prose-page', f'`## {h}` is a section of a reference page, not of a page in prose')


def check_tool_page(p):
    """A page of docs/tools: STYLE's section for them, in place of the rules of a reference page."""
    first = next(((i, l) for i, l in enumerate(p.lines, 1) if l.strip()), (1, ''))
    if re.match(r'\[sgcl\]\([^)]*\) › ', first[1]):
        p.report(first[0], 'tool-page', 'a page of docs/tools has no breadcrumb')
    titles = p.headings(1)
    if len(titles) != 1:
        p.report(titles[1][0] if len(titles) > 1 else 1, 'tool-page', f'{len(titles)} titles, one expected')
    prose = '\n'.join(l for _, l in p.prose)
    if p.kind == 'tools-index':
        if not any(re.match(r'\|\s*Tool\s*\|\s*What it checks\s*\|', l) for _, l in p.prose):
            p.report(1, 'tool-page', 'no table `Tool | What it checks`')
        linked = {os.path.normpath(os.path.join(os.path.dirname(p.path), t.split('#')[0]))
                  for _, l in p.prose for _, t in LINK.findall(l) if not re.match(r'\w+:', t)}
        for f in sorted(os.listdir(TOOLS)):
            if f.endswith('.md') and f != 'README.md' and os.path.join(TOOLS, f) not in linked:
                p.report(1, 'tool-page', f'{f} is not linked from the list of the tools')
        return
    for i, h in p.headings(2):
        if h in REFERENCE_SECTIONS:
            p.report(i, 'tool-page', f'`## {h}` is a section of a reference page, not of a tool\'s page')
    if not any(lang == 'sh' for _, lang, _ in p.blocks):
        p.report(1, 'tool-page', 'no ```sh block with the command that runs the tool')
    if not re.search(r'\bexit\b', prose, re.I):
        p.report(1, 'tool-page', 'no word of the exit codes')
    if not re.search(r'\b(mark|accept)', prose, re.I):
        p.report(1, 'tool-page', 'nothing on how a finding is accepted or marked')
    if not any('not cover' in h for _, h in p.headings(2)):
        p.report(1, 'tool-page', 'no section of what the tool does not cover')


# ---------------------------------------------------------------------------------------------------------------
# The families of DESIGN 734: tags, providers, values, req, the groups of the class pages

def module_prefix(module):
    return '' if module == 'core' else module + '::'


def check_family_title(p):
    if p.role not in ('family', 'family-readme'):
        return
    line, title = p.title()
    expected = f'sgcl::{module_prefix(p.module)}family'
    if p.role == 'family':
        tag = os.path.basename(p.path)[:-3]
        params = headers().tags.get(p.module, {}).get(tag)
        expected += '::' + tag + ('\\<' + ', '.join(params) + '\\>' if params else '')
    if title != expected:
        p.report(line, 'family-title', f'the title is `# {expected}` (the header\'s tag)')


def section_text(p, name):
    s = p.sections().get(name)
    return (s[0], s[1]) if s else (None, [])


def check_contract_table(p):
    if p.role != 'family':
        return
    line, prose = section_text(p, 'Contract')
    if line is None:
        p.report(1, 'contract-table', 'no `## Contract` with its table')
        return
    for k, (i, l) in enumerate(prose):
        if re.match(r'\|\s*:?-{3,}', l) and k > 0:
            cells = [c.strip() for c in prose[k - 1][1].strip().strip('|').split('|')]
            if cells != CONTRACT_HEADER:
                p.report(prose[k - 1][0], 'contract-table', 'the table of the contract is `' +
                         ' | '.join(CONTRACT_HEADER) + '`')
            elif not (k + 1 < len(prose) and prose[k + 1][1].startswith('|')):
                p.report(i, 'contract-table', 'the table of the contract has no row')
            return
    p.report(line, 'contract-table', 'no table under `## Contract`')


def starts_none(prose):
    text = ' '.join(l.strip() for _, l in prose if l.strip())
    return text.startswith('None.')


def check_family_provider(p):
    if p.role != 'family':
        return
    h = headers()
    tag = os.path.basename(p.path)[:-3]
    line, prose = section_text(p, 'Provider')
    if line is not None:
        targets = link_targets(p, prose)
        own = {os.path.join(DOCS, p.module, 'mixin', tag, 'README.md'),
               os.path.join(DOCS, p.module, 'mixin', tag + '.md')}
        providers = [t for t in targets if os.sep + 'mixin' + os.sep in t]
        if tag in h.providers.get(p.module, {}) and not own & set(targets):
            p.report(line, 'family-provider', f'the provider mixin::{tag} of the module: its page linked under '
                                               '`## Provider`')
        elif not providers and not starts_none(prose):
            p.report(line, 'family-provider', 'under `## Provider` a link to the provider\'s page, or `None.`')
    line, prose = section_text(p, 'Value')
    if line is not None:
        targets = link_targets(p, prose)
        values = [c for c in h.values if declares(c, p.module, tag)]
        for c in values:
            page = value_page(c)
            if page and page not in targets:
                p.report(line, 'family-provider', f'{"::".join(c.path())} declares the family: its page linked '
                                                   'under `## Value`')
        if not values and not starts_none(prose):
            p.report(line, 'family-provider', 'no value declares the family: `## Value` starts `None.` and why')


def declares(c, module, tag):
    """The class's families line lists the module's tag: `io::family::reader`, or a bare `family::reader` where
    the class stands in io and io has the tag (else core's, as lookup finds it)."""
    h = headers()
    home = c.namespace[0] if c.namespace else 'core'
    for spelled, name in tag_names(c.families or ''):
        owner = spelled if spelled and spelled != 'sgcl' else (home if name in h.tags.get(home, {}) else 'core')
        if name == tag and owner == module:
            return True
    return False


def value_page(c):
    base = os.path.join(DOCS, *c.namespace, c.name)
    for p in (os.path.join(base, 'README.md'), base + '.md'):
        if os.path.exists(p):
            return p
    return None


def check_family_readme(p):
    if p.role != 'family-readme':
        return
    tags = headers().tags.get(p.module, {})
    line, prose = section_text(p, 'Families')
    if line is None:
        return
    rows = {}
    for i, l in prose:
        m = re.match(r'\|\s*\[[^\]]*\]\(([^)#]+)', l)
        if m:
            rows[os.path.normpath(os.path.join(os.path.dirname(p.path), m.group(1)))] = i
    want = {os.path.join(os.path.dirname(p.path), t + '.md'): t for t in tags}
    for path, t in sorted(want.items()):
        if path not in rows:
            p.report(line, 'family-readme', f'no row of `## Families` links the page of the tag {t}')
    for path, i in rows.items():
        if path not in want:
            p.report(i, 'family-readme', f'{os.path.relpath(path, DOCS)}: a row of `## Families` that is no tag '
                                         'of the module\'s family.h')


def check_provider_title(p):
    if p.role != 'provider':
        return
    name = provider_name(p)
    params = headers().providers.get(p.module, {}).get(name)
    if params is None:
        return
    line, title = p.title()
    expected = f'sgcl::{module_prefix(p.module)}mixin::{name}\\<{", ".join(params)}\\>'
    if title != expected:
        p.report(line, 'provider-title', f'the title is `# {expected}` (the header\'s parameters)')


def provider_name(p):
    rest = group_of(p.path)[2]
    return rest[0] if len(rest) == 2 else rest[0][:-3]


def check_provider_page(p):
    if p.role != 'provider':
        return
    family = [t for t in link_targets(p, p.description()) if os.sep + 'family' + os.sep in t]
    if not family:
        p.report(p.title()[0], 'provider-page', 'the description links the page of the family it provides')
    names = [h for _, h in p.headings(2)]
    for s in ('Rules', 'Template parameters', 'Example', 'See also'):
        if s not in names:
            p.report(1, 'provider-page', f'`## {s}` is missing')
    for line, body in p.programs():
        for k, l in enumerate(body, line + 1):
            if 'req::declares<' in l:
                p.report(k, 'provider-page', 'req::declares< in a program of a provider: the form of a function '
                                             'is on the family\'s page')


def check_provider_readme(p):
    if p.role != 'provider-readme':
        return
    providers = headers().providers.get(p.module, {})
    line, prose = section_text(p, 'Mixins')
    if line is None:
        return
    rows = {}
    for i, l in prose:
        m = re.match(r'\|\s*\[[^\]]*\]\(([^)#]+)', l)
        if m:
            rows[os.path.normpath(os.path.join(os.path.dirname(p.path), m.group(1)))] = i
    want = {}
    for name in providers:
        d = os.path.join(os.path.dirname(p.path), name)
        want[os.path.join(d, 'README.md') if os.path.isdir(d) else d + '.md'] = name
    for path, name in sorted(want.items()):
        if path not in rows:
            p.report(line, 'provider-readme', f'no row of `## Mixins` links the page of the provider {name}')
    for path, i in rows.items():
        if path not in want:
            p.report(i, 'provider-readme', f'{os.path.relpath(path, DOCS)}: a row of `## Mixins` that is no '
                                           'provider of the module\'s mixin/')


def check_req_dir(p):
    g = group_of(p.path)
    if not g or g[0] != 'req':
        return
    if g[1] != 'core':
        p.report(1, 'req-dir', 'a directory req/ stands in docs/sgcl/core alone: a family\'s page is in family/')
    elif p.role == 'req' and os.path.basename(p.path)[:-3] not in headers().concepts:
        p.report(1, 'req-dir', f'{os.path.basename(p.path)[:-3]} is no concept of a namespace req: a family\'s '
                               'page is family/<tag>.md')


FROM = re.compile(r'#### From (?:(\w+)::)?mixin::(\w+)\s*$')


def required_spelling(module, name):
    return f'{module_prefix(module)}mixin::{name}'


def module_of(c):
    """The module of a class, from its header's path (`sgcl/<module>/…`): core's detail classes stand in
    `sgcl::detail`, a namespace that names no module, so the namespace cannot tell."""
    return re.split(r'[\\/]', c.header)[1]


def detail_bases(c):
    """The bases of `detail` a class names, each by its own name (`detail::SliceBase<T, slice<T>>` ->
    SliceBase), not the types of `detail` among a base's template arguments."""
    out = []
    for b in split_args(c.bases or ''):
        b = re.sub(r'^(?:(?:public|protected|private|virtual)\s+)*', '', b.strip())
        m = re.match(r'((?:\w+::)*)(\w+)\s*(?:<|$)', b)
        if m and 'detail' in m.group(1).split('::'):
            out.append(m.group(2))
    return out


def detail_classes(c, name):
    """The classes of `detail` of the class's module named so: core's stand in `sgcl::detail`, another
    module's in `sgcl::<module>::detail`."""
    home = module_of(c)
    return [b for b in headers().classes if b.name == name and 'detail' in b.namespace and module_of(b) == home]


def derived_providers(c, seen=None):
    """The providers a class's bases name, as (module, name), and those of a base of `detail` it derives
    (`sha3_256 : detail::Sha3<…>`, whose base derives `hash::mixin::hasher`): a page shows what its class
    gives, through a base the program never names as well."""
    h = headers()
    home = module_of(c)
    seen = seen if seen is not None else set()
    seen.add(id(c))
    out = []
    for m in re.finditer(r'(?:(\w+)::)?mixin::(\w+)\s*<', c.bases or ''):
        module = h.provider_module(m.group(2), m.group(1), home)
        if m.group(2) in h.providers.get(module, {}) and (module, m.group(2)) not in out:
            out.append((module, m.group(2)))
    for name in detail_bases(c):
        for b in detail_classes(c, name):
            if id(b) not in seen:
                out += [d for d in derived_providers(b, seen) if d not in out]
    return out


def unresolved_bases(c, seen=None):
    """Whether a class derives, itself or through a base of `detail`, a base the headers declare as an alias in
    a namespace `detail` (`slice : detail::SliceBase<T, slice<T>>`, the specialization chosen by `T`; `mixin::text`
    for characters alone): what it gives is decided at instantiation, so a group of such a page is not refused as
    underived. A base of `detail` the headers define as no alias is read as a class, or as one that gives
    nothing (a template whose specializations alone are defined)."""
    seen = seen if seen is not None else set()
    seen.add(id(c))
    home = module_of(c)
    for name in detail_bases(c):
        if (home, name) in headers().detail_aliases:
            return True
        if any(unresolved_bases(b, seen) for b in detail_classes(c, name) if id(b) not in seen):
            return True
    return False


def gives_members(module, name):
    d = os.path.join(DOCS, module, 'mixin', name)
    return os.path.isdir(d) and any(f.endswith('.md') and f != 'README.md' and not f.startswith('operator_')
                                    for f in os.listdir(d))


def check_from_groups(p):
    if p.kind != 'class' or p.role in ('provider', 'family', 'family-readme', 'provider-readme'):
        return
    h = headers()
    c = p.documented_class()
    derived = derived_providers(c) if c else []
    groups = []
    lines = p.prose
    for k, (i, l) in enumerate(lines):
        if not l.startswith('#### From '):
            continue
        m = FROM.match(l)
        if not m:
            p.report(i, 'from-group', 'a group is `#### From mixin::x` or `#### From <module>::mixin::x`')
            continue
        spelled, name = m.group(1), m.group(2)
        module = spelled if spelled and spelled != 'sgcl' else 'core'
        if name not in h.providers.get(module, {}):
            p.report(i, 'from-group', f'{l[10:]}: no such provider (a module\'s provider is spelled '
                                      '<module>::mixin::x)')
            continue
        groups.append((module, name))
        if c is not None and (module, name) not in derived and not unresolved_bases(c):
            p.report(i, 'from-group', f'{l[10:]}: the class does not derive it')
        d = os.path.join(DOCS, module, 'mixin', name)
        for j, row in lines[k + 1:]:
            if row.startswith('#'):
                break
            if not row.startswith('|') or re.match(r'\|\s*:?-{3,}', row) or re.match(r'\|\s*Function\s*\|', row):
                continue
            first = row.strip().strip('|').split('|')[0]
            targets = [os.path.normpath(os.path.join(os.path.dirname(p.path), t.split('#')[0]))
                       for _, t in LINK.findall(first) if not re.match(r'\w+:', t)]
            if not targets or not all(os.path.commonpath([t, d]) == d for t in targets):
                p.report(j, 'from-group', f'a row of the group links the page of the function in {name}\'s '
                                          'directory')
    if c is not None:
        for module, name in derived:
            if (module, name) not in groups and gives_members(module, name):
                p.report(p.title()[0], 'from-missing', f'the class derives {required_spelling(module, name)}: '
                                                       f'its group `#### From {required_spelling(module, name)}`')


def tag_names(text):
    """The tags a families line names, `family::contiguous<T>` -> ('', 'contiguous'), `io::family::reader` ->
    ('io', 'reader')."""
    return [(m.group(1) or '', m.group(2)) for m in re.finditer(r'(?:(\w+)::)?family::(\w+)', text)]


def check_families_line(p):
    if p.kind != 'class' or p.role in ('provider', 'family', 'family-readme', 'provider-readme'):
        return
    c = p.documented_class()
    if c is None or not c.families or not c.public():
        return
    names = p.names_block()
    block = '\n'.join(names[2]) if names else ''
    m = re.search(r'using\s+families\s*=\s*(.*?);', block, re.S)
    if not m:
        p.report(names[0] if names else 1, 'families-line', f'the header gives {c.name} `using families = '
                                                            f'{c.families}`: the names block shows the line')
        return
    if 'families<' not in c.families:
        return
    shown = {t for _, t in tag_names(m.group(1))}
    listed = {t for _, t in tag_names(c.families)}
    for tag in sorted(listed - shown):
        p.report(names[0], 'families-line', f'the line of the header lists family::{tag}, the page\'s does not')
    for tag in sorted(shown - listed):
        p.report(names[0], 'families-line', f'the page\'s line lists family::{tag}, the line of the header does not')


def check_value_page(p):
    if p.role != 'value':
        return
    if not box_hits(p):
        p.report(1, 'value-page', 'an interface value holds a tracked word: the line of box')
    names = p.names_block()
    if not names or 'using families' not in '\n'.join(names[2]):
        p.report(names[0] if names else 1, 'value-page', 'the names block shows the value\'s families line')
    line, prose = section_text(p, 'Rules')
    text = ' '.join(l for _, l in prose)
    if line is None:
        p.report(1, 'value-page', '`## Rules`: what the value is made from, what it keeps, the empty value')
    else:
        if 'logic_error' not in text:
            p.report(line, 'value-page', '`## Rules` says that an empty value throws `logic_error`')
        if 'lvalue' not in text:
            p.report(line, 'value-page', '`## Rules` says that an lvalue of a plain object does not bind')
    if 'How it works' not in [h for _, h in p.headings(2)]:
        p.report(1, 'value-page', '`## How it works`: the three words, the indirect call and its cost')


REMOVED = [
    (re.compile(r'\bmixin::\w+<\s*(?:D|Derived)\b[^<>]*>\s*&'), 'a provider as a parameter, `mixin::x<D>&`: a '
                                                              'function takes the full class'),
    (re.compile(r'<\s*Derived\s*>\s*&'), 'a provider as a parameter, `<Derived>&`'),
    (re.compile(r'req::declares<[^;\n]*?\bmixin::'), 'req::declares< of a provider: of a family\'s tag'),
    (re.compile(r'\bdetail::Declares\b'), 'detail::Declares: req::declares'),
    (re.compile(r'\bmixin::mixin<'), 'mixin::mixin<: a provider is never a parameter or a mark'),
]


def check_removed_forms(p):
    h = headers()
    for i, line in enumerate(p.lines, 1):
        for rx, what in REMOVED:
            if rx.search(line):
                p.report(i, 'removed-form', what)
        for m in re.finditer(r'(?<![\w/])(?:(\w+)::)?req::(\w+)', line):
            if m.group(2) not in h.concepts:
                p.report(i, 'removed-form', f'{m.group(0)}: no concept of a namespace req (a family is asked by '
                                            'req::declares<T, F>)')
        for m in re.finditer(r'(?<![\w/])(?:(\w+)::)?mixin::(?!operator\b)(\w+)\b(?!\.h)', line):
            module, name = m.group(1), m.group(2)
            if module == 'sgcl':
                if name not in h.providers.get('core', {}) and name != 'mixin':
                    p.report(i, 'removed-form', f'{m.group(0)}: no provider of that name in sgcl/core/mixin/')
            elif module:
                if module in h.modules and name not in h.providers.get(module, {}):
                    p.report(i, 'removed-form', f'{m.group(0)}: no provider of that name in sgcl/{module}/mixin/')
            elif not any(name in v for v in h.providers.values()) and name != 'mixin':
                p.report(i, 'removed-form', f'{m.group(0)}: no provider of that name in any module')


def check_family_files(findings, targets):
    """Every tag has its page and every page of family/ a tag; every provider has its page and every page of a
    provider a header; reported on the header or on the page, when the page or its directory is checked."""
    h = headers()
    checked = set(targets)
    for module in h.modules:
        tags = h.tags.get(module, {})
        fdir = os.path.join(DOCS, module, 'family')
        for tag in sorted(tags):
            page = os.path.join(fdir, tag + '.md')
            if not os.path.exists(page) and (os.path.join(fdir, 'README.md') in checked or not targets_given):
                findings.append(f'sgcl/{module}/family.h:1: family-files: the tag {tag} has no page '
                                f'docs/sgcl/{module}/family/{tag}.md')
        if os.path.isdir(fdir):
            for f in sorted(os.listdir(fdir)):
                page = os.path.join(fdir, f)
                if f.endswith('.md') and f != 'README.md' and f[:-3] not in tags and page in checked:
                    findings.append(f'{os.path.relpath(page, ROOT)}:1: family-files: no tag {f[:-3]} in '
                                    f'sgcl/{module}/family.h')
        providers = h.providers.get(module, {})
        mdir = os.path.join(DOCS, module, 'mixin')
        for name in sorted(providers):
            if not os.path.exists(os.path.join(mdir, name, 'README.md')) and \
                    not os.path.exists(os.path.join(mdir, name + '.md')) and \
                    (os.path.join(mdir, 'README.md') in checked or not targets_given):
                findings.append(f'sgcl/{module}/mixin/{name}.h:1: provider-files: the provider {name} has no '
                                f'page docs/sgcl/{module}/mixin/{name}/README.md')
        if os.path.isdir(mdir):
            for f in sorted(os.listdir(mdir)):
                page = os.path.join(mdir, f, 'README.md') if os.path.isdir(os.path.join(mdir, f)) \
                    else os.path.join(mdir, f)
                name = f[:-3] if f.endswith('.md') else f
                if f != 'README.md' and name not in providers and page in checked:
                    findings.append(f'{os.path.relpath(page, ROOT)}:1: provider-files: no header '
                                    f'sgcl/{module}/mixin/{name}.h')


# The words in capitals are the files' names; `design` and `rules` in small letters are words of a page.
PRIVATE = re.compile(r'(?<![\w-])(?:DESIGN|RULES|MIXINS)(?![\w-])(?:\.md\b)?(?:\s+\d+(?:\.\d+)*)?'
                     r'|(?<!\w)\.agent/|\b[Pp]ackages?\s+\d{3,4}\b')


def check_private_references(p):
    """A page cites nothing that the public tree does not hold."""
    if p.kind in ('tool', 'tools-index') or p.path == os.path.join(ROOT, 'docs', 'STYLE.md'):
        return
    text = '\n'.join(p.lines)
    for m in PRIVATE.finditer(text):
        cited = ' '.join(m.group(0).split())
        p.report(text.count('\n', 0, m.start()) + 1, 'private-reference',
                 f'`{cited}`: a reader cannot open it: the sentence gives the fact itself')


def prose_pages():
    """The pages outside docs/sgcl and docs/tools a run without a page reads for private-reference alone."""
    paths = [os.path.join(ROOT, 'README.md'), os.path.join(ROOT, 'docs', 'README.md'),
             *pages([os.path.join(ROOT, 'docs', 'garbage_collector')])]
    return [p for p in paths if os.path.exists(p)]


CHECKS = [check_files, check_enum, check_breadcrumb, check_title, check_html, check_links, check_tables, check_blocks,
          check_includes, check_voids, check_closes, check_sections, check_readme_tables, check_box, check_family_title, check_contract_table,
          check_family_provider, check_family_readme, check_provider_title, check_provider_page, check_provider_readme,
          check_req_dir, check_from_groups, check_families_line, check_value_page, check_removed_forms,
          check_private_references]
TOOL_CHECKS = [check_files, check_html, check_links, check_tables, check_tool_page]
PROSE_CHECKS = [check_files, check_html, check_links, check_tables, check_blocks, check_includes, check_voids,
                check_closes, check_prose_page, check_private_references]

targets_given = False


def pages(args):
    if not args:
        args = [DOCS, TOOLS]
    for a in args:
        a = os.path.abspath(a)
        if os.path.isdir(a):
            for d, _, files in os.walk(a):
                for f in sorted(files):
                    if f.endswith('.md'):
                        yield os.path.join(d, f)
        elif a.endswith('.md'):
            yield a


def changed():
    out = subprocess.run(['git', 'status', '--porcelain', '--untracked-files=all', '--', 'docs/sgcl', 'docs/tools'],
                         cwd=ROOT, capture_output=True, text=True, check=True).stdout
    paths = [l[3:].split(' -> ')[-1] for l in out.splitlines() if l[:2] != ' D']   # a rename: its new path
    return [os.path.join(ROOT, p) for p in paths if p.endswith('.md')]


BASELINED = ('V1', 'V2')
BASELINE_HEAD = """\
# The pages whose V1 and V2 findings tools/lint_docs.py does not fail on (DESIGN 981): the pages of the packages that
# were open when the two codes came, cleaned by their docs agents, each of which drops its rows (a row whose page has
# no finding any more is reported as a note). One row per page and code, tab-separated: the code and the page's path.
"""


def read_baseline():
    """{(code, path)} of the baseline file; none where the tree has no file."""
    rows = set()
    if os.path.exists(BASELINE):
        with open(BASELINE, encoding='utf-8') as f:
            for line in f:
                if line.strip() and not line.startswith('#'):
                    code, _, path = line.rstrip('\n').partition('\t')
                    rows.add((code, path))
    return rows


def finding_key(finding):
    """(code, page path) of a finding line `path:line: code: what`, None for any other code than V1 and V2."""
    m = re.match(r'(\S+?):\d+: (V[12]): ', finding)
    return (m.group(2), m.group(1)) if m else None


def main(argv):
    global targets_given
    args = argv[1:]
    update = '--update-baseline' in args
    args = [a for a in args if a != '--update-baseline']
    if update and args:
        print('lint_docs: --update-baseline takes the whole tree: no page, no --changed', file=sys.stderr)
        return 2
    if '--root' in args:
        k = args.index('--root')
        if k + 1 >= len(args):
            print('lint_docs: --root needs a directory', file=sys.stderr)
            return 2
        set_root(args[k + 1])
        del args[k:k + 2]
    try:
        headers()
    except TreeError as e:
        print(f'lint_docs: {e}', file=sys.stderr)
        return 2
    targets_given = bool(args)
    targets = changed() if args == ['--changed'] else list(pages(args))
    findings = []
    for path in sorted(set(targets)):
        p = Page(path)
        for check in (TOOL_CHECKS if p.kind in ('tool', 'tools-index') else
                      PROSE_CHECKS if p.kind == 'prose' else CHECKS):
            check(p)
        findings += p.findings
    if not args or args == ['--changed']:
        for path in prose_pages():
            p = Page(path)
            check_private_references(p)
            findings += p.findings
    check_family_files(findings, [os.path.abspath(t) for t in targets])
    check_box_list(findings)
    if update:
        rows = sorted({finding_key(f) for f in findings if finding_key(f)}, key=lambda r: (r[0], r[1]))
        with open(BASELINE, 'w', encoding='utf-8') as f:
            f.write(BASELINE_HEAD + ''.join(f'{code}\t{path}\n' for code, path in rows))
        print(f'lint_docs: baseline written, {len(rows)} rows ({os.path.relpath(BASELINE, ROOT)})')
        return 0
    frozen, seen, kept = read_baseline(), set(), []
    for f in findings:
        key = finding_key(f)
        if key in frozen:
            seen.add(key)
        else:
            kept.append(f)
    found_in = {os.path.relpath(t, ROOT) for t in targets}
    for code, path in sorted(frozen - seen):
        if path in found_in:
            print(f'{path}: note: the baseline row of {code} matches nothing any more: the page is clean, drop the row')
    for f in kept:
        print(f)
    baselined = len(findings) - len(kept)
    print(f'{len(targets)} pages, {len(kept)} findings' + (f', {baselined} baselined' if baselined else ''))
    return 1 if kept else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
