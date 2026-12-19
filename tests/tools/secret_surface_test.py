#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/secret_surface.py (package 1271).

A scratch tree of sgcl/crypto/surface.h (under the umbrella sgcl/crypto.h; compress.h and office.h empty), of
sgcl/crypto/outside.h, which no umbrella includes, and of two headers of net (sgcl/net/http/answer.h and
sgcl/net/ping.h under sgcl/net.h), a module of PENDING. They hold the forms the list must take: a secret form's own
methods; every member of a class of a secret family, a constructor and a static factory of a template's Self
included; a function returning a secret form; a function taking a holder, an options struct that holds a secret by
a field; a text parameter of K1's vocabulary; a byte parameter named key; a member a holder inherits from a public
base; a hidden friend operator==; a function of the header outside the umbrella. And the forms it must leave: a
function of a namespace detail, a private member, a K1 name of a type that is no text, a byte parameter of another
name, a holder named in NOT_HOLDERS, a friendship a public class grants to a function of a namespace detail. And a
handle whose State the parse does not see. Then:

  list         exactly the expected keys
  no state     the handle without a STATE_IN_SOURCE entry: named
  state        with an entry saying it holds a secret: its members listed
  stale        a NOT_HOLDERS entry the rule would not take, a STATE_IN_SOURCE
               entry whose State the parse sees: each named
  table        a row for each: no failure; a missing row, a stale row, two
               rows of one key, a row naming no TEST: each named
  pending      net's functions listed; a row of one naming net's pending
               test passes and is counted pending by area (http, small
               clients), one naming a test counted run, none at all fails;
               the rows --pending-rows prints are those missing; the pending
               test named by a row of crypto fails
  the tree     the real tree's table passes (the ctest's own question)

  tests/tools/secret_surface_test.py

The exit status is 0 when every case passes, 77 without libclang."""

import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
TOOL = os.path.join(TREE, 'tools', 'secret_surface.py')

CRYPTO = """#pragma once
#include <cstddef>
#include <span>
#include <string_view>
namespace sgcl::inline v1 {
    using byte = std::byte;
    using string_view = std::string_view;
    template<class T> using span = std::span<T>;
    template<class... F> struct families {};
}
namespace sgcl::inline v1::crypto {
    namespace family {
        struct private_key {};
        struct aead {};
    }
    class secret_bytes {
    public:
        secret_bytes clone() const;            // listed: a secret form's own
        std::size_t size() const;              // listed
    };
    class key {
    public:
        using families = sgcl::families<family::private_key>;
        static key make();                     // listed: returns a holder
        int size() const;                      // listed: its object
        static int count();                    // not: static, nothing secret
        friend bool operator==(const key& a, const key& b) { return true; }   // listed: a hidden friend reading two
    private:
        void hidden() const;                   // not: private
    };
    template<class Self>
    class Base {
    public:
        using families = sgcl::families<family::aead>;
        static Self generate();                // listed: a factory of Self
        void seal() const;                     // listed: its object
    };
    class cipher : public Base<cipher> {
    public:
        explicit cipher(span<const byte> key); // listed: a key's bytes, and its object
    };
    struct opts {
        secret_bytes password;
        int rounds = 0;
    };
    struct outer {
        opts o;                                // a holder by a field of a holder
    };
    secret_bytes derive(int n);                // listed: returns a secret form
    void open(const opts& o);                  // listed: reads a holder
    void nested(const outer& o);               // listed
    void plain(int x);                         // not
    void login(string_view pin);               // listed: K1, text
    void pin_number(int pin);                  // not: K1's name, no text
    void mac(span<const byte> key);            // listed: a key's bytes
    void hash(span<const byte> data);          // not
    struct excused {
        secret_bytes kept;                     // a holder by the rule, excused by NOT_HOLDERS
    };
    void use(const excused& e);                // not: excused is no holder
    class handle {
    public:
        struct State;
        void run() const;                      // listed only when STATE_IN_SOURCE says its State holds one
    };
    namespace detail {
        void inner(const opts& o);             // not: a namespace detail
    }
    class door {
    public:
        friend void detail::inner(const opts& o);   // not: a friendship granted to a detail function
    };
}
"""

# A header no umbrella includes (smime.h's case): read all the same, after the umbrellas
OUTSIDE = """#pragma once
#include <sgcl/crypto/surface.h>
namespace sgcl::inline v1::crypto {
    void outside(const secret_bytes& s);       // listed: a secret form, in a header outside the umbrella
}
"""

EMPTY = "#pragma once\n"

# Two headers of net, a PENDING module: one of the area http, one no area names (small clients)
NET_HTTP = """#pragma once
#include <sgcl/crypto/surface.h>
namespace sgcl::inline v1::net::http {
    struct credentials {
        crypto::secret_bytes password;         // a holder by a field
    };
    void answer(const credentials& c);         // listed: reads a holder (net: pending, http)
    void status(int code);                     // not
}
"""

NET_PING = """#pragma once
#include <sgcl/net/http/answer.h>
namespace sgcl::inline v1::net {
    void ping(const http::credentials& c);     // listed (net: pending, small clients)
}
"""

NET = [
    'sgcl::net::http::answer(const credentials &)',
    'sgcl::net::ping(const http::credentials &)',
]

BASE = [
    'sgcl::crypto::Base::generate()',
    'sgcl::crypto::Base::seal() const',
    'sgcl::crypto::cipher::cipher(span<const byte>)',
    'sgcl::crypto::derive(int)',
    'sgcl::crypto::key::make()',
    'sgcl::crypto::key::size() const',
    'sgcl::crypto::login(string_view)',
    'sgcl::crypto::mac(span<const byte>)',
    'sgcl::crypto::nested(const outer &)',
    'sgcl::crypto::open(const opts &)',
    'sgcl::crypto::operator==(const key &, const key &)',
    'sgcl::crypto::outside(const secret_bytes &)',
    'sgcl::crypto::secret_bytes::clone() const',
    'sgcl::crypto::secret_bytes::size() const',
]


def load():
    spec = importlib.util.spec_from_file_location('secret_surface', TOOL)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def scratch(base):
    for rel, text in (('sgcl/crypto/surface.h', CRYPTO), ('sgcl/crypto/outside.h', OUTSIDE),
                      ('sgcl/crypto.h', '#include <sgcl/crypto/surface.h>\n'),
                      ('sgcl/compress.h', EMPTY), ('sgcl/office.h', EMPTY), ('sgcl/net/http/answer.h', NET_HTTP),
                      ('sgcl/net/ping.h', NET_PING),
                      ('sgcl/net.h', '#include <sgcl/net/http/answer.h>\n#include <sgcl/net/ping.h>\n')):
        path = os.path.join(base, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'w') as fh:
            fh.write(text)


def main():
    ss = load()
    ci = ss.libclang()
    if ci is None:
        print('secret_surface_test: no libclang: skipped')
        return 77
    failures = []

    def expect(what, cond, detail=''):
        if not cond:
            failures.append('%s %s' % (what, detail))

    base = tempfile.mkdtemp(prefix='secret_surface_test_')
    try:
        scratch(base)
        ss.NOT_HOLDERS = {'sgcl::crypto::excused': 'the test'}
        ss.STATE_IN_SOURCE = {}
        s = ss.Surface(ci, base, ss.parse(ci, base))
        listed = s.listed()
        expect('list', sorted(listed) == sorted(BASE + NET), '\n  got:      %s\n  expected: %s' % (sorted(listed), sorted(BASE + NET)))
        audit = s.audit()
        expect('no state', any('sgcl::crypto::handle' in a and 'STATE_IN_SOURCE' in a for a in audit), str(audit))
        expect('no state, nothing else', len(audit) == 1, str(audit))

        ss.STATE_IN_SOURCE = {'sgcl::crypto::handle': (True, 'the test')}
        s = ss.Surface(ci, base, ss.parse(ci, base))
        listed = s.listed()
        expect('state', 'sgcl::crypto::handle::run() const' in listed, str(sorted(listed)))
        expect('state, audit clean', s.audit() == [], str(s.audit()))

        ss.NOT_HOLDERS = {'sgcl::crypto::excused': 'the test', 'sgcl::crypto::secret_bytes_gone': 'stale'}
        ss.STATE_IN_SOURCE = {'sgcl::crypto::handle': (True, 'the test'), 'sgcl::crypto::key': (False, 'stale')}
        s = ss.Surface(ci, base, ss.parse(ci, base))
        audit = s.audit()
        expect('stale NOT_HOLDERS', any('secret_bytes_gone' in a for a in audit), str(audit))
        expect('stale STATE_IN_SOURCE', any('sgcl::crypto::key,' in a or "sgcl::crypto::key " in a for a in audit),
               str(audit))

        ss.NOT_HOLDERS = {'sgcl::crypto::excused': 'the test'}
        ss.STATE_IN_SOURCE = {'sgcl::crypto::handle': (True, 'the test')}
        s = ss.Surface(ci, base, ss.parse(ci, base))
        listed = s.listed()
        tests = {'Suite.Test'}
        rows = [(k, 'Suite.Test') for k in sorted(listed)]
        expect('table', ss.check(listed, rows, tests) == [], str(ss.check(listed, rows, tests)))
        missing = ss.check(listed, rows[1:], tests)
        expect('missing row', len(missing) == 1 and rows[0][0] in missing[0], str(missing))
        stale = ss.check(listed, rows + [('sgcl::crypto::gone()', 'Suite.Test')], tests)
        expect('stale row', len(stale) == 1 and 'gone' in stale[0], str(stale))
        if not rows:
            raise SystemExit('FAIL: nothing listed in the scratch tree')
        twice = ss.check(listed, rows + [rows[0]], tests)
        expect('two rows', len(twice) == 1 and 'two rows' in twice[0], str(twice))
        no_test = ss.check(listed, [(rows[0][0], 'Suite.Other')] + rows[1:], tests)
        expect('no TEST', len(no_test) == 1 and 'Suite.Other' in no_test[0], str(no_test))

        # net: its rows may name its pending test; a function of it without a row fails as any other
        pend = ss.PENDING['net']
        rows_out = rows
        rows = [r for r in rows if not r[0].startswith('sgcl::net::')]
        tests_p = tests | {pend}
        expect('pending listed', all(k in listed for k in NET), str(sorted(listed)))
        missing_net = ss.check(listed, rows, tests_p)
        expect('net without rows', len(missing_net) == 2 and all('sgcl::net::' in m for m in missing_net), str(missing_net))
        expect('pending rows printed', ss.pending_rows(listed, rows) == [(k, pend) for k in NET], str(ss.pending_rows(listed, rows)))
        with_net = rows + [(NET[0], pend), (NET[1], 'Suite.Test')]
        expect('pending rows pass', ss.check(listed, with_net, tests_p) == [], str(ss.check(listed, with_net, tests_p)))
        by_area = ss.areas(listed, with_net)
        expect('pending areas', by_area == {'net': {'http': [1, 0, 1, 0], 'small clients': [1, 1, 0, 0]}}, str(by_area))
        wrong = ss.check(listed, [(rows[0][0], pend)] + rows[1:] + [(k, pend) for k in NET], tests_p)
        expect('pending outside net', len(wrong) == 1 and 'another module' in wrong[0], str(wrong))
        stale_net = ss.check(listed, with_net + [('sgcl::net::gone()', pend)], tests_p)
        expect('stale net row', len(stale_net) == 1 and 'gone' in stale_net[0], str(stale_net))
        rows = rows_out

        table = os.path.join(base, 'table.cpp')
        with open(table, 'w') as fh:
            fh.write('TEST(Suite, Test) {}\n')
            for k, t in rows:
                fh.write('    SECRET_ROW("%s", "%s"),\n' % (k, t))
        read = ss.read_table(table)
        expect('read table', read == rows, str(read[:3]))
    finally:
        shutil.rmtree(base)

    r = subprocess.run([sys.executable, '-I', TOOL, '--check'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       text=True)
    expect('the tree', r.returncode == 0, r.stdout[-3000:])

    for f in failures:
        print('FAIL: ' + f)
    print('secret_surface_test: %s' % ('ok' if not failures else '%d failure(s)' % len(failures)))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
