#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/drop_unclosed.py (DESIGN 1275).

A scratch tree of sgcl/ headers holding the forms the list must take (a class
with close(), with async_close(), a nested public class, a qualified
out-of-line class, a class deriving close() from a detail base and stop()
from a provider, a struct whose members are public by default) and the forms
it must leave (a private close(), a close() of a class under detail/ or in a
namespace detail, a call of close() in an inline body, a stop() returning a
stop token, a static join(), an interface value), the functions returning a
channel it must take (a free one, an expected<> of one, an inline
definition, a public method returning a receive_channel, overloads as one)
and leave (a private method, a function in a namespace detail, a channel
parameter, a function of sgcl/async/channel.h, a method of
CHANNEL_OF_A_ROW), and a table of rows. Then:

  list        exactly the expected names, each with its kind (close, stop)
  check ok    a table with a row for each: status 0
  no row      a type without a row: status 1, named
  stale       a row whose type is not listed: status 1, named
  if/else     a row and a no-row of one type (two sides of an #if): no problem
  two rows    two rows of one type: status 1
  stale entry an entry of OPENS_WITHOUT_CLOSE no header declares: named; an
              entry of CHANNEL_OF_A_ROW no header declares: named
  command     --check on the command line: status 1, the missing row named
  --json      the list as JSON: each type's name, kind, header and line
  the tree    the real tree's table passes (the ctest's own question)

  tests/tools/drop_unclosed_test.py

The exit status is 0 when every case passes."""

import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
TOOL = os.path.join(TREE, 'tools', 'drop_unclosed.py')

FILES = {
    "sgcl/m/a.h": """#pragma once
#include <x.h>
namespace sgcl::inline v1::m {
    class file final {
    public:
        expected<void, error> close() const;   // listed: close
        int fd() const;
    };
    class quiet {
    public:
        void read();
    private:
        void close();                           // private: not listed
    };
    struct opened {
        async::task<void> async_close();        // a struct's member is public: listed
    };
    class reader {
    public:
        void read() { _f.close(); }             // a call in a body: not a declaration
    private:
        file _f;
    };
    class outer {
    public:
        class inner {
        public:
            void close();                       // listed as m::outer::inner
        };
    private:
        class hidden {
        public:
            void close();                       // a private class: not listed
        };
    };
    struct codec {
        class writer;
    };
    namespace detail {
        class Base {
        public:
            void close();                       // a detail class: not listed, a base
        };
        class Hidden {
        public:
            void close();
        };
    }
    class codec::writer final
    : public detail::Base {                     // listed as m::codec::writer: close from its base
    };
    class pacer
    : public mixin::stopper<pacer> {            // listed: stop from its provider
    };
    class token_holder {
    public:
        async::stop_token stop() const;         // a getter of a token: not listed
        static string join(int parts);          // static, with parameters: not listed
    };
    class runner {
    public:
        void stop() noexcept;                   // listed: stop
    };
    class reader_value {                         // an interface value of the list's: not listed
    public:
        void close() const;
    };
    async::channel<int> changes(const string& path, async::stop_token stop = {});   // listed: channel
    async::channel<int> changes(int fd);                                            // an overload: one row
    expected<async::channel<event>, error>
        watch(const string& path);                                                  // listed: channel
    inline channel<void> ticks(duration d) {                                        // listed: channel
        return make(d);
    }
    void feed(async::channel<int> to);                                              // a parameter: not listed
    class session {
    public:
        async::receive_channel<void> resizes() const;                               // listed as m::session::resizes
        async::channel<int> own() const;                                            // CHANNEL_OF_A_ROW: not listed
    private:
        async::channel<int> hidden() const;                                         // private: not listed
    };
    namespace detail {
        async::channel<int> inner();                                                // detail: not listed
    }
}
""",
    "sgcl/async/channel.h": """#pragma once
namespace sgcl::inline v1::async {
    template<class T>
    channel<T> make_channel(size_t room);                                           // the channel's own header: not listed
}
""",
    "sgcl/m/mixin/stopper.h": """#pragma once
namespace sgcl::inline v1::m::mixin {
    template<class D>
    struct stopper {
        void cancel() const;
    };
}
""",
    "sgcl/m/detail/inner.h": """#pragma once
namespace sgcl::inline v1::m {
    class in_detail_dir {
    public:
        void close();                           // a header under detail/: not listed
    };
}
""",
}

EXPECTED = {
    'm::file': 'close',
    'm::opened': 'close',
    'm::outer::inner': 'close',
    'm::codec::writer': 'close',
    'm::pacer': 'stop',
    'm::runner': 'stop',
    'm::changes': 'channel',
    'm::watch': 'channel',
    'm::ticks': 'channel',
    'm::session::resizes': 'channel',
}

TABLE_OK = """#include <tests/drop/row.h>
    rows = {
        DROP_ROW("m::changes", .make = h),
        DROP_ROW("m::codec::writer", .make = a),
        DROP_ROW("m::file", .make = b),
        DROP_ROW("m::opened", .make = c),
        DROP_ROW("m::outer::inner", .make = d),
        DROP_ROW("m::pacer", .make = e),
#if defined(X)
        DROP_ROW("m::runner", .make = f),
#else
        DROP_NO_ROW("m::runner", "no X here"),
#endif
        DROP_ROW("m::session::resizes", .make = i),
        DROP_ROW("m::ticks", .make = j),
        DROP_ROW("m::watch", .make = k),
    };
"""


def run(root, *args):
    p = subprocess.run([sys.executable, '-I', TOOL, '--root', root] + list(args), capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def main():
    failures = []

    def check(ok, what):
        print(('ok    ' if ok else 'FAIL  ') + what)
        if not ok:
            failures.append(what)

    tmp = tempfile.mkdtemp(prefix='drop-unclosed-test-')
    try:
        for rel, text in FILES.items():
            path = os.path.join(tmp, rel)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, 'w') as f:
                f.write(text)
        os.makedirs(os.path.join(tmp, 'tests', 'drop'))
        table = os.path.join(tmp, 'tests', 'drop', 'table.cpp')

        sys.path.insert(0, os.path.dirname(TOOL))
        # no bytecode beside the tool: an untracked tools/__pycache__/ in the tree this
        # test runs in stopped the build seat's next request
        sys.dont_write_bytecode = True
        import drop_unclosed
        drop_unclosed.INTERFACE_VALUES.add('m::reader_value')
        drop_unclosed.OPENS_WITHOUT_CLOSE.clear()
        drop_unclosed.CHANNEL_OF_A_ROW.clear()
        drop_unclosed.CHANNEL_OF_A_ROW['m::session::own'] = 'm::file'
        got = {t['name']: t['what'] for t in drop_unclosed.list_types(tmp)}
        check(got == EXPECTED, 'list: %s' % sorted(got.items()))

        def problems(text):
            with open(table, 'w') as f:
                f.write(text)
            return drop_unclosed.check(drop_unclosed.list_types(tmp), table, tmp)

        check(problems(TABLE_OK) == [], 'check ok: a row for each, the #if pair one row')
        p = problems(TABLE_OK.replace('        DROP_ROW("m::file", .make = b),\n', ''))
        check([(k, n) for k, n, _ in p] == [('no row', 'm::file')], 'no row: %s' % p)
        p = problems(TABLE_OK.replace('    };', '        DROP_ROW("m::gone", .make = g),\n    };'))
        check([(k, n) for k, n, _ in p] == [('stale row', 'm::gone')], 'stale: %s' % p)
        p = problems(TABLE_OK.replace('        DROP_ROW("m::pacer", .make = e),\n',
                                      '        DROP_ROW("m::pacer", .make = e),\n        DROP_ROW("m::pacer", .make = e2),\n'))
        check([(k, n) for k, n, _ in p] == [('two rows', 'm::pacer')], 'two rows: %s' % p)
        # an entry of OPENS_WITHOUT_CLOSE whose type no header declares: named, the rest of the table clean
        drop_unclosed.OPENS_WITHOUT_CLOSE['m::gone'] = 'a resource of a type taken out'
        p = problems(TABLE_OK)
        drop_unclosed.OPENS_WITHOUT_CLOSE.clear()
        check([(k, n) for k, n, _ in p] == [('stale entry', 'm::gone')], 'stale entry: %s' % p)
        drop_unclosed.CHANNEL_OF_A_ROW['m::session::gone'] = 'm::file'
        p = problems(TABLE_OK)
        del drop_unclosed.CHANNEL_OF_A_ROW['m::session::gone']
        check([(k, n) for k, n, _ in p] == [('stale entry', 'm::session::gone')], 'stale channel entry: %s' % p)

        # the command line over the scratch tree: --check's status and lines
        with open(table, 'w') as f:
            f.write(TABLE_OK.replace('        DROP_ROW("m::file", .make = b),\n', ''))
        code, out = run(tmp, '--check')
        check(code == 1 and 'no row: m::file' in out, 'the command line: status %d' % code)

        # --json over the scratch tree: every listed type with its kind, header and line (the subprocess has the
        # script's own INTERFACE_VALUES and CHANNEL_OF_A_ROW, so m::reader_value and m::session::own are listed
        # there)
        out_json = os.path.join(tmp, 'list.json')
        code, out = run(tmp, '--json', out_json)
        with open(out_json) as f:
            listed = json.load(f)
        want = dict(EXPECTED, **{'m::reader_value': 'close', 'm::session::own': 'channel'})
        check(code == 0 and {t['name']: t['what'] for t in listed} == want
              and [t['name'] for t in listed] == sorted(want),
              '--json: status %d, %s' % (code, [(t['name'], t['what']) for t in listed]))
        file_row = [t for t in listed if t['name'] == 'm::file']
        # line 4 of sgcl/m/a.h: #pragma once, #include, namespace, then `class file`
        check(file_row == [{'name': 'm::file', 'what': 'close', 'header': 'sgcl/m/a.h', 'line': 4}],
              '--json: the row of m::file %s' % file_row)

        # the real tree: its table covers its list
        code, out = run(TREE, '--check')
        check(code == 0, "the tree's table: status %d\n%s" % (code, out[-2000:]))
    finally:
        shutil.rmtree(tmp)
    print('%d failures' % len(failures))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
