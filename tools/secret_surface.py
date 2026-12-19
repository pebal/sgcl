#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The public functions of crypto, compress, office and net that return, read or keep a secret (RULES 3.17, 13 point
3; DESIGN 1040, 1271; net since package 1340), read from the headers by the compiler's own parse, never by hand.

RULES 13 asks that every public function returning, reading or keeping a secret be run once under the freed-block
watch (tests/crypto/freed_watch.h), the secret's encoded forms searched too. This script makes the list such a run
must cover, so that a function entering the library later enters the list by itself; the table of
tests/crypto/secret_surface.cpp holds a row for every function listed, naming the test that runs it under the
watch, and --check holds the two together.

A function is listed when it is public and one of these holds:

  - its result names a secret form (crypto::secret<N>, secret_bytes, secret_text) or a holder (below), also inside
    an expected, an optional, a pair or a vector, or it is a static member of a holder template whose result names
    the class or its template's type parameter (a CRTP base's `Self generate()`): it returns a secret;
  - a parameter names a secret form, a holder or a family of secret keys (`const req::declares<family::signer>
    auto&`), or is a byte or text parameter (a span, a slice, a string, a string_view, a vector of bytes) whose name
    K1's vocabulary holds (password, passphrase, secret, pin, token, ...; tools/rules_lint's K1), or a byte parameter
    named as a key's bytes are (key, kek, ikm, seed, ...; KEY_BYTES): it reads or keeps one;
  - it is a non-static member function (a constructor, a destructor or an operator included) of a holder, or of a
    public base a holder derives from (mixin::aead's seal on an aes_gcm): its object is one.

A holder is a class that keeps a secret: a secret form itself; one declaring a family of secret keys
(SECRET_FAMILIES: private_key, decapsulator, key_agreement, signer, aead, stream_cipher); one with a field of a secret
form or of a holder (an options struct with a password, a key's state); one deriving from a holder; and a handle whose
state (`struct State;`, defined in src/) is one, read from the module's state headers, which the parse includes. Two
lists name what the parse cannot decide: NOT_HOLDERS, a record the field rule takes although it keeps no secret, with
the fact and the test that pins it; STATE_IN_SOURCE, a handle whose State is defined in a source file, with whether it
keeps one. --check fails on a stale entry of either and on a handle whose State the parse does not see and that has no
entry.

Public: declared in a header of sgcl/crypto, sgcl/compress, sgcl/office or sgcl/net outside a directory detail/; a free
function outside a namespace detail; a public member of a public class (outside detail, not PascalCase, not
beginning with `_`); and the public members of what a public class derives from within these modules and of what a
public alias names (p256::private_key is detail::EcdsaPrivateKey<detail::P256>; mixin::private_key's forms are every
private key's), each listed once, under the class that declares it. A provider's own constructor is left out (an
empty base's). Deleted functions, destructors and the moves and copies of a class that zeroes itself are listed too:
they are what lets a secret go; a deleted one's row names the test that holds it deleted. A hidden friend (an
operator== defined or declared inside a class) is a public function of no object, taken by what its parameters name,
under the namespace that holds it; a friendship a public class grants to a function of a namespace detail is not.

Read: every header under sgcl/<module>/ and src/<module>/ of the modules, each included after the modules'
umbrellas, so that a header no umbrella includes (smime.h) is read too and a header that needs another before it
finds it included; include guards read a header included twice once. A header that does not parse so fails the
script, naming its first error.

A module of PENDING has every function listed in the table too, but a row of it may name the module's pending test
instead of one that runs it under the watch: the function is listed and not yet run, named as such, never left out
(net, whose watch over the whole surface is a package of its own; package 1340 ran the functions its changes touched).
The pending test is a TEST of tests/crypto/secret_surface.cpp that counts those rows; a row of another module naming
it fails. Once every row of the module names a test that runs it, its entry goes.

    python3 -I tools/secret_surface.py              the list, one function a line: key, why, header:line
    python3 -I tools/secret_surface.py --check      the list against the table: exits 1 naming every function
                                                    with no row, every row whose function is not listed (stale),
                                                    two rows of one function, every row whose test is not a TEST
                                                    of tests/, and a pending test named outside its module; 77 when
                                                    libclang is not on this machine
    python3 -I tools/secret_surface.py --areas      per area of a PENDING module: the functions listed, run (a row
                                                    naming a test), pending (a row naming the pending test), and
                                                    without a row
    python3 -I tools/secret_surface.py --pending-rows   the rows a PENDING module's functions without one need, naming
                                                    its pending test, to paste into the table
"""

import argparse
import glob
import os
import re
import subprocess
import sys

TREE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LLVM = os.environ.get('LLVM', '/opt/homebrew/opt/llvm')
MODULES = ('crypto', 'compress', 'office', 'net')
# The modules whose rows may name a pending test (the function listed, not yet run under the watch): the test
PENDING = {
    'net': 'SecretSurface.NetPending',
}
# A PENDING module's areas, by the header's directory or name under sgcl/<module>/ (the first that matches); what no
# area names is "small clients"
AREAS = {
    'net': (
        ('http', ('http', 'grpc', 'jsonrpc', 'webdav')),
        ('mail', ('smtp', 'imap', 'pop3', 'dkim', 'arc', 'dmarc', 'spf', 'mta_sts', 'tls_rpt')),
        ('tls/dtls', ('tls', 'dtls', 'acme')),
        ('ssh/sftp', ('ssh', 'sftp')),
        ('s3/sigv4', ('s3', 'sigv4')),
        ('auth protocols', ('oauth2', 'oidc', 'saml', 'sasl')),
    ),
}
SMALL = 'small clients'
TABLE = os.path.join('tests', 'crypto', 'secret_surface.cpp')

SECRET_CLASS = re.compile(r'^sgcl::crypto::(secret|secret_bytes|secret_text)$')
SECRET_FORM = re.compile(r'\bsecret_bytes\b|\bsecret_text\b|\bsecret<\s*(\d+|N)\s*>')
# K1's vocabulary (tools/rules_lint's K1, docs/tools/rules_lint.md)
K1 = re.compile(r'^(password|passwd|passphrase|secret|secret_key|client_secret|api_key|hmac_key|nkey_seed|access_token|'
                r'refresh_token|oauth_token|auth_token|session_token|pin|token|secrets|passwords|\w+_password)$')
# A byte parameter of these names is a key's bytes (a cipher's, a MAC's, a KDF's input or a private scalar): K1 leaves
# `key` out, which names public keys elsewhere; in these four modules a public key is `public_key`, `peer`, `spki`
# (net's byte parameters named `key` are HMAC keys: sasl's hmac_of, sigv4's hmac)
KEY_BYTES = re.compile(r'^(key|kek|ikm|prk|seed|wrapping_key|sk|psk|shared_secret|private_key|d)$')
BYTES = re.compile(r'\bspan<\s*const\s+(std::)?byte\s*>|\bslice<\s*const\s+(std::)?byte\s*>')
BYTES_OR_TEXT = re.compile(r'\bspan<|\bslice<|\bstring_view\b|\bbasic_string\b|\bstring\b|\bvector<\s*(std::)?byte\s*>|'
                           r'\bvector<\s*(unsigned char|uint8_t)\s*>')
# The crypto families whose every member is a secret key: a private key, the half of a KEM that decapsulates, a key
# of a key agreement, a signer, an AEAD's and a stream cipher's key (its schedule held in the object)
SECRET_FAMILIES = re.compile(r'\bfamily::(private_key|decapsulator|key_agreement|signer|aead|stream_cipher)\b')
# A record the field rule takes for a holder although it keeps no secret, each with the fact that makes it so and the
# test that pins the fact; --check fails on an entry the rule would no longer take for a holder (stale)
NOT_HOLDERS = {
    'sgcl::office::detail::BookData':
        'its options hold no password: book_of, their one writer, resets it on a copy before the state is made '
        '(src/office/sheets.cpp; OfficeEncryption.AnOpenedWorkbookKeepsNoPassword)',
}
# A handle whose State is defined in a source file, which the parse does not read: whether that State keeps a secret.
# --check fails on a handle of the modules with a State the parse did not see and no entry here, and on an entry whose
# State the parse now sees or whose class is gone
STATE_IN_SOURCE = {
    'sgcl::crypto::sealer': (True, 'src/crypto/sealer.cpp: State::keys, the sealing keys, wiped at close()'),
    'sgcl::office::arrow_reader': (False, 'src/office/arrow_read.cpp: a mapped file or a stream and its batches; no secret'),
    'sgcl::office::arrow_writer': (False, 'src/office/arrow_write.cpp: the sink and the schema; no secret'),
    'sgcl::office::avro_file_reader': (False, 'src/office/avro_file.cpp: the source, the schema, a block; no secret'),
    'sgcl::office::avro_file_writer': (False, 'src/office/avro_file.cpp: the sink, the schema, a block; no secret'),
}
ROW = re.compile(r'SECRET_ROW\(\s*"((?:[^"\\]|\\.)*)"\s*,\s*"([A-Za-z0-9_]+)\.([A-Za-z0-9_]+)"\s*\)')


def libclang():
    """The clang bindings of the LLVM on this machine, or None."""
    lib = os.path.join(LLVM, 'lib', 'libclang.dylib' if sys.platform == 'darwin' else 'libclang.so')
    if not os.path.isfile(lib):
        return None
    def version(path):
        m = re.search(r'python3\.(\d+)', path)
        return int(m.group(1)) if m else 0

    for site in sorted(glob.glob(os.path.join(LLVM, 'lib', 'python3.*', 'site-packages')), key=version, reverse=True):
        if os.path.isdir(os.path.join(site, 'clang')):
            sys.path.insert(0, site)
            break
    try:
        import clang.cindex as ci
    except ImportError:
        return None
    ci.Config.set_library_file(lib)
    return ci


def headers(tree):
    """Every header of the modules under sgcl/ (a header no umbrella includes too: smime.h), then their state headers
    under src/."""
    found = []
    for top in ('sgcl', 'src'):
        for m in MODULES:
            for path in sorted(glob.glob(os.path.join(tree, top, m, '**', '*.h'), recursive=True)):
                found.append(os.path.relpath(path, tree))
    return found


def parse(ci, tree):
    """The translation unit of the modules' umbrellas, then every header of the modules and their state headers: a
    header that needs another included before it finds it included by the umbrellas (every public header compiles
    alone too, RULES 5), and include guards make a header included twice read once."""
    text = ''.join('#include <sgcl/%s.h>\n' % m for m in MODULES) + ''.join('#include <%s>\n' % h for h in headers(tree))
    args = ['-x', 'c++', '-std=c++20', '-I' + tree, '-DNDEBUG']
    clang = os.path.join(LLVM, 'bin', 'clang')
    rd = subprocess.run([clang, '-print-resource-dir'], stdout=subprocess.PIPE, text=True).stdout.strip()
    if rd:
        args += ['-resource-dir', rd]
    if sys.platform == 'darwin':
        sdk = subprocess.run(['xcrun', '--show-sdk-path'], stdout=subprocess.PIPE, text=True).stdout.strip()
        if sdk:
            args += ['-isysroot', sdk]
    tu = ci.Index.create().parse('secret_surface.cpp', args=args, unsaved_files=[('secret_surface.cpp', text)],
                                 options=ci.TranslationUnit.PARSE_SKIP_FUNCTION_BODIES)
    errors = [d for d in tu.diagnostics if d.severity >= 3]
    if errors:
        raise SystemExit('secret_surface: the headers do not parse: %s' % errors[0])
    return tu


class Surface:
    def __init__(self, ci, tree, tu):
        self.ci = ci
        self.tree = tree
        self.tu = tu
        K = ci.CursorKind
        self.records = (K.CLASS_DECL, K.STRUCT_DECL, K.CLASS_TEMPLATE, K.CLASS_TEMPLATE_PARTIAL_SPECIALIZATION)
        self.functions = (K.CXX_METHOD, K.FUNCTION_DECL, K.CONSTRUCTOR, K.DESTRUCTOR, K.FUNCTION_TEMPLATE,
                          K.CONVERSION_FUNCTION)
        self.defs = {}   # qualified name -> the definition's cursor
        self._gather(tu.cursor)
        self.holders = self._holders()

    # --- names and places -------------------------------------------------------------------------------------

    def qual(self, c):
        parts = []
        while c is not None and c.kind != self.ci.CursorKind.TRANSLATION_UNIT:
            if c.spelling and not (c.kind == self.ci.CursorKind.NAMESPACE and c.spelling == 'v1'):
                parts.append(c.spelling)
            c = c.semantic_parent
        return '::'.join(reversed(parts))

    def rel(self, c):
        f = c.location.file.name if c.location.file else ''
        return os.path.relpath(f, self.tree) if f else ''

    def in_modules(self, c):
        p = self.rel(c).split('/')
        return len(p) >= 3 and p[0] == 'sgcl' and p[1] in MODULES

    def _gather(self, c):
        for ch in c.get_children():
            if ch.kind == self.ci.CursorKind.NAMESPACE:
                self._gather(ch)
            elif ch.kind in self.records:
                if ch.is_definition():
                    self.defs.setdefault(self.qual(ch), ch)
                self._gather(ch)

    def record_of(self, t):
        """The definition of the record a type names (through aliases and template specializations)."""
        d = t.get_canonical().get_declaration()
        if d is None or d.kind == self.ci.CursorKind.NO_DECL_FOUND:
            return None
        tmpl = d.specialized_template
        if tmpl is not None and tmpl.kind in self.records:
            d = tmpl
        return self.defs.get(self.qual(d), d if d.is_definition() else None)

    # --- the holders ------------------------------------------------------------------------------------------

    def _holders(self):
        K = self.ci.CursorKind
        held = {q for q, (holds, _) in STATE_IN_SOURCE.items() if holds}
        held |= {q for q in self.defs if SECRET_CLASS.match(q)}   # the secret forms: their own members
        self.excepted = set()   # the NOT_HOLDERS entries the rule would take for holders
        changed = True
        while changed:
            changed = False
            for q, c in self.defs.items():
                if q in held:
                    continue
                if self._holds(c, held) or q + '::State' in held:   # a handle whose State is a holder
                    if q in NOT_HOLDERS:
                        self.excepted.add(q)
                        continue
                    held.add(q)
                    changed = True
        return held

    def _holds(self, c, held):
        K = self.ci.CursorKind
        for ch in c.get_children():
            if ch.kind == K.TYPE_ALIAS_DECL and ch.spelling == 'families':
                if SECRET_FAMILIES.search(ch.underlying_typedef_type.spelling) and 'crypto' in self.qual(c):
                    return True
            elif ch.kind == K.FIELD_DECL:
                if SECRET_FORM.search(ch.type.spelling) or self._names_holder(ch.type, held):
                    return True
            elif ch.kind == K.CXX_BASE_SPECIFIER:
                r = self.record_of(ch.type)
                if r is not None and self.qual(r) in held:
                    return True
        return False

    def _names_holder(self, t, held):
        r = self.record_of(t)
        if r is not None and self.qual(r) in held:
            return True
        for i in range(max(t.get_num_template_arguments(), 0)):
            a = t.get_template_argument_type(i)
            if a.kind != self.ci.TypeKind.INVALID and self._names_holder(a, held):
                return True
        if t.kind in (self.ci.TypeKind.LVALUEREFERENCE, self.ci.TypeKind.RVALUEREFERENCE, self.ci.TypeKind.POINTER):
            return self._names_holder(t.get_pointee(), held)
        return False

    def audit(self):
        """The exception lists against the parse: stale entries, and handles whose State the parse cannot see."""
        failures = []
        for q in sorted(NOT_HOLDERS):
            if q not in self.excepted:
                failures.append('NOT_HOLDERS names %s, which the rule no longer takes for a holder (or which is gone): '
                                'remove the entry' % q)
        unseen = set()
        for q, c in self.defs.items():
            if not self.in_modules(c) or '/detail/' in self.rel(c):
                continue
            for ch in c.get_children():
                if (ch.kind == self.ci.CursorKind.STRUCT_DECL and ch.spelling == 'State'
                        and q + '::State' not in self.defs):
                    unseen.add(q)
        for q in sorted(unseen - set(STATE_IN_SOURCE)):
            failures.append('%s: its State is defined where the parse does not read it: add it to STATE_IN_SOURCE, '
                            'saying whether it keeps a secret' % q)
        for q in sorted(set(STATE_IN_SOURCE) - unseen):
            failures.append('STATE_IN_SOURCE names %s, whose State the parse now reads (or which is gone): remove '
                            'the entry' % q)
        return failures

    def names_own_type(self, t, owner):
        """Whether a result type names the class itself or one of its template's type parameters (a CRTP base's
        `Self`, which the parse cannot resolve to the holder it is)."""
        names = {owner.spelling} | {c.spelling for c in owner.get_children()
                                    if c.kind == self.ci.CursorKind.TEMPLATE_TYPE_PARAMETER}
        return any(re.search(r'\b%s\b' % re.escape(n), t.spelling) for n in names if n)

    def holder_type(self, t):
        # a constrained parameter of a secret family (`const req::declares<family::signer> auto&`) is a key too
        return (bool(SECRET_FORM.search(t.spelling)) or bool(SECRET_FAMILIES.search(t.spelling))
                or self._names_holder(t, self.holders))

    # --- the public functions ---------------------------------------------------------------------------------

    def listed(self):
        out = {}
        seen_classes = set()
        K = self.ci.CursorKind
        A = self.ci.AccessSpecifier

        def public_name(ch):
            return not ch.spelling.startswith('_') and not ch.spelling[:1].isupper()

        def visit_class(c, via, of_holder=False):
            # a base's members are a holder's when the class deriving from it is one (mixin::aead's seal on an
            # aes_gcm): a class is visited once as a holder's and once as not
            q = self.qual(c)
            holder = of_holder or q in self.holders
            if (q, holder) in seen_classes:
                return
            seen_classes.add((q, holder))
            for ch in c.get_children():
                if ch.access_specifier in (A.PRIVATE, A.PROTECTED):
                    continue
                if ch.kind in self.functions and not ch.spelling.startswith('_'):
                    function(ch, holder, c)
                elif ch.kind == K.FRIEND_DECL:
                    # a hidden friend (an operator== of a key): a function of no object, listed by what its
                    # parameters name, as a free function is
                    # parameters name, as a free function is. A friendship granted to a function of a namespace
                    # detail from a public class (zip's zip_extract) is no public function; a detail class's friend,
                    # seen through a public alias (mldsa's private key), is
                    for f in ch.get_children():
                        if f.kind not in (K.FUNCTION_DECL, K.FUNCTION_TEMPLATE) or f.spelling.startswith('_'):
                            continue
                        if '::detail::' in self.qual(f) and '::detail::' not in q:
                            continue
                        function(f, False, c)
                elif ch.kind in self.records and ch.is_definition() and public_name(ch) and self.in_modules(ch):
                    visit_class(ch, via)
                elif ch.kind == K.CXX_BASE_SPECIFIER and ch.access_specifier == A.PUBLIC:
                    r = self.record_of(ch.type)
                    if r is not None and self.in_modules(r):   # io's providers of age's streams are io's
                        visit_class(r, via, holder)
                elif ch.kind in (K.TYPE_ALIAS_DECL, K.TYPEDEF_DECL) and public_name(ch):
                    r = self.record_of(ch.underlying_typedef_type)
                    if r is not None and self.in_modules(r):
                        visit_class(r, via)

        def function(f, of_holder, owner=None):
            if f.kind == K.CONSTRUCTOR and '::mixin::' in self.qual(f):
                return   # a provider's constructor: an empty base's, it touches nothing
            why = []
            if f.kind in (K.CXX_METHOD, K.FUNCTION_DECL, K.FUNCTION_TEMPLATE, K.CONVERSION_FUNCTION):
                if self.holder_type(f.result_type):
                    why.append('returns')
                elif of_holder and owner is not None and self.names_own_type(f.result_type, owner):
                    why.append('returns')   # a factory of a holder template: its result names Self or the class
            for a in self.params(f):
                if self.holder_type(a.type):
                    why.append('reads ' + (a.spelling or 'its parameter'))
                elif K1.match(a.spelling or '') and BYTES_OR_TEXT.search(a.type.spelling):
                    why.append('reads ' + a.spelling + ' (K1)')
                elif KEY_BYTES.match(a.spelling or '') and BYTES.search(a.type.spelling):
                    why.append('reads ' + a.spelling + ' (a key)')
            if of_holder and not (f.kind in (K.CXX_METHOD, K.FUNCTION_TEMPLATE) and f.is_static_method()):
                why.append('its object')
            if not why:
                return
            key = self.key(f)
            if key not in out:
                out[key] = (', '.join(dict.fromkeys(why)), '%s:%d' % (self.rel(f), f.location.line))

        def visit_namespace(c):
            for ch in c.get_children():
                if ch.kind == K.NAMESPACE:
                    if ch.spelling not in ('detail', 'mixin', 'std'):
                        visit_namespace(ch)
                    continue
                if not self.in_modules(ch) or '/detail/' in self.rel(ch):
                    continue
                if ch.kind in self.records and ch.is_definition() and public_name(ch):
                    visit_class(ch, None)
                elif (ch.kind in self.functions and not ch.spelling.startswith('_')
                      and ch.semantic_parent.kind not in self.records):   # a member defined out of its class: by it
                    function(ch, False)
                elif ch.kind in (K.TYPE_ALIAS_DECL, K.TYPEDEF_DECL) and public_name(ch):
                    r = self.record_of(ch.underlying_typedef_type)
                    if r is not None and self.in_modules(r):
                        visit_class(r, ch)

        visit_namespace(self.tu.cursor)
        return out

    def params(self, f):
        """The parameters of a function or a function template (whose get_arguments() is empty)."""
        if f.kind == self.ci.CursorKind.FUNCTION_TEMPLATE:
            return [c for c in f.get_children() if c.kind == self.ci.CursorKind.PARM_DECL]
        return list(f.get_arguments())

    def key(self, f):
        """The function's qualified name and its parameters as written, `const` and `&&` after them."""
        params = ', '.join(re.sub(r'\s+', ' ', a.type.spelling) for a in self.params(f))
        tail = ''
        if f.kind in (self.ci.CursorKind.CXX_METHOD, self.ci.CursorKind.CONVERSION_FUNCTION,
                      self.ci.CursorKind.FUNCTION_TEMPLATE):
            if f.semantic_parent.kind in self.records and f.is_const_method():
                tail += ' const'
        sig = f.type.spelling
        if sig.endswith('&&'):
            tail += ' &&'
        elif sig.endswith('&') and not sig.endswith('&&'):
            tail += ' &'
        return '%s(%s)%s' % (self.qual(f), params, tail)


def read_table(path):
    with open(path, encoding='utf-8') as fh:
        text = fh.read()
    rows = []
    for m in ROW.finditer(text):
        rows.append((m.group(1).replace('\\"', '"'), m.group(2) + '.' + m.group(3)))
    return rows


def tests_of(tree):
    """Every Suite.Name a TEST or TEST_F of tests/ declares."""
    names = set()
    pat = re.compile(r'^\s*TEST(?:_F)?\(\s*([A-Za-z0-9_]+)\s*,\s*([A-Za-z0-9_]+)\s*\)', re.M)
    for path in glob.glob(os.path.join(tree, 'tests', '**', '*.cpp'), recursive=True):
        with open(path, encoding='utf-8', errors='replace') as fh:
            for s, n in pat.findall(fh.read()):
                names.add(s + '.' + n)
    return names


def module_of(where):
    """The module of a listed function, from its header:line."""
    p = where.split(':')[0].split('/')
    return p[1] if len(p) >= 2 and p[0] == 'sgcl' else ''


def area_of(where):
    """The area of a function of a PENDING module (AREAS), from its header:line."""
    p = where.split(':')[0].split('/')
    if len(p) < 3:
        return SMALL
    name = p[2][:-2] if p[2].endswith('.h') else p[2]
    for area, names in AREAS.get(p[1], ()):
        if name in names:
            return area
    return SMALL


def areas(listed, rows):
    """Per area of each PENDING module: [listed, run, pending, without a row]."""
    by_key = dict(rows)
    out = {}
    for key, (why, where) in listed.items():
        m = module_of(where)
        if m not in PENDING:
            continue
        a = out.setdefault(m, {}).setdefault(area_of(where), [0, 0, 0, 0])
        a[0] += 1
        if key not in by_key:
            a[3] += 1
        elif by_key[key] == PENDING[m]:
            a[2] += 1
        else:
            a[1] += 1
    return out


def pending_rows(listed, rows):
    """The rows the functions of PENDING modules without one need, naming the module's pending test."""
    have = {key for key, _ in rows}
    return [(key, PENDING[module_of(where)]) for key, (why, where) in sorted(listed.items())
            if key not in have and module_of(where) in PENDING]


def check(listed, rows, tests):
    failures = []
    by_key = {}
    for key, test in rows:
        if key in by_key:
            failures.append('two rows of %s' % key)
        by_key[key] = test
        if key not in listed:
            failures.append('a row of %s, which the headers do not list (renamed or gone)' % key)
        elif test in PENDING.values() and PENDING.get(module_of(listed[key][1])) != test:
            failures.append('the row of %s names %s, the pending test of another module' % (key, test))
        if test not in tests:
            failures.append('the row of %s names %s, which no TEST of tests/ declares' % (key, test))
    for key in sorted(listed):
        if key not in by_key:
            failures.append('%s: %s (%s) has no row in %s' % (listed[key][1], key, listed[key][0], TABLE))
    return failures


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--check', action='store_true', help='the list against the table')
    ap.add_argument('--areas', action='store_true', help='per area of a PENDING module: listed, run, pending, no row')
    ap.add_argument('--pending-rows', action='store_true', help='the rows a PENDING module still needs, pending')
    ap.add_argument('--tree', default=TREE)
    ap.add_argument('--table', help='the table (default: tests/crypto/secret_surface.cpp of the tree)')
    a = ap.parse_args()
    ci = libclang()
    if ci is None:
        print('secret_surface: no libclang at %s (LLVM=<prefix>): skipped' % LLVM)
        return 77
    s = Surface(ci, a.tree, parse(ci, a.tree))
    listed = s.listed()
    if not a.check and not a.areas and not a.pending_rows:
        for key in sorted(listed):
            print('%s\t%s\t%s' % (key, listed[key][0], listed[key][1]))
        return 0
    rows = read_table(a.table or os.path.join(a.tree, TABLE))
    if a.pending_rows:
        for key, test in pending_rows(listed, rows):
            print('    SECRET_ROW("%s", "%s"),' % (key.replace('"', '\\"'), test))
        return 0
    by_area = areas(listed, rows)
    if a.areas:
        for m in sorted(by_area):
            for area in sorted(by_area[m]):
                n, run, pending, missing = by_area[m][area]
                print('%s\t%s\t%d listed\t%d run\t%d pending\t%d without a row' % (m, area, n, run, pending, missing))
        return 0
    failures = s.audit() + check(listed, rows, tests_of(a.tree))
    print('secret_surface: %d functions listed, %d rows' % (len(listed), len(rows)))
    for m in sorted(by_area):
        pending = sum(v[2] for v in by_area[m].values())
        print('secret_surface: %s: %d functions listed and not yet run (rows naming %s)' % (m, pending, PENDING[m]))
    for f in failures:
        print('FAIL: ' + f)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
