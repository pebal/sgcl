#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/lint_handles.py (DESIGN 448, 617).

Programs written into a scratch directory, each line that holds a sample
marked with what the tool must say of it (`// expect: <rule>`, or
`// expect: none`), are read by the tool once, with the library of the tree
(--root); the findings must be exactly the marked lines, each with its rule,
each an `error` (the samples' types are certain). Every finding kind has a
positive and a negative sample (container, layout, thread, new, throw,
static, fixture, and the docs' `to<std::vector<tracked_ptr<T>>>`), in every
form the tree writes its namespaces and names in:

  inline_v1        code inside `namespace sgcl::inline v1 {`
  inline_v1_net    code inside `namespace sgcl::inline v1::net {`
  nested_inline    code inside `namespace sgcl { inline namespace v1 {`
  v1_qualified     `sgcl::v1::string`, `sgcl::v1::net::connection`
  qualified        `sgcl::string`, `::sgcl::net::connection`
  alias            a namespace alias (of sgcl::net, of sgcl::v1) and an alias of a type
  using_decl       `using sgcl::string;`, `using sgcl::v1::net::connection;`
  using_directive  `using namespace sgcl;`

each with a type the library derives from a template (string, an alias of
basic_string<char>) and a one-word handle with hidden state
(net::connection), plus a class of the program that holds one. Then the
library's own forms: a class with an attribute macro before its name
(`class SGCL_TYPE_VISIBLE error`), a private type of src/ named through a
namespace alias, a name a member function defined out of its class finds in
that class. A second case
gives the tool a tree whose sgcl/ it cannot read (no explicit type found):
the run must stop with status 2, not report 0 findings.

  tests/tools/lint_handles_test.py [--root TREE] [--tool PATH] [--keep DIR]

--tool runs another version of the tool on the same samples (the version of
2a4889e32 finds none of them: the forms `sgcl::inline v1` were read as a
namespace `inline`, the classes after a macro, the headers of src/ and the
class of an out-of-line member were not read). The exit status is 0 when every sample passes.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))

# name -> (lines before, lines after, {placeholder: spelling} per variant)
FORMS = {
    'inline_v1': (['namespace sgcl::inline v1 {'], ['}'],
                  [{'H': 'string', 'TP': 'tracked_ptr'}, {'H': 'net::connection', 'TP': 'tracked_ptr'}]),
    'inline_v1_net': (['namespace sgcl::inline v1::net {'], ['}'],
                      [{'H': 'string', 'TP': 'tracked_ptr'}, {'H': 'connection', 'TP': 'tracked_ptr'}]),
    'nested_inline': (['namespace sgcl {', 'inline namespace v1 {'], ['}', '}'],
                      [{'H': 'string', 'TP': 'tracked_ptr'}, {'H': 'net::connection', 'TP': 'v1::tracked_ptr'}]),
    'v1_qualified': ([], [],
                     [{'H': 'sgcl::v1::string', 'TP': 'sgcl::v1::tracked_ptr'},
                      {'H': 'sgcl::v1::net::connection', 'TP': 'sgcl::v1::tracked_ptr'}]),
    'qualified': ([], [],
                  [{'H': 'sgcl::string', 'TP': 'sgcl::tracked_ptr'},
                   {'H': '::sgcl::net::connection', 'TP': '::sgcl::tracked_ptr'}]),
    'alias': (['namespace sn = sgcl::net;', 'namespace sv = sgcl::v1;', 'using text = sgcl::string;',
               'template<class T> using ptr = sgcl::tracked_ptr<T>;'], [],
              [{'H': 'text', 'TP': 'ptr'}, {'H': 'sn::connection', 'TP': 'sv::tracked_ptr'},
               {'H': 'sv::string', 'TP': 'ptr'}]),
    'using_decl': (['using sgcl::string;', 'using sgcl::v1::net::connection;', 'using sgcl::tracked_ptr;'], [],
                   [{'H': 'string', 'TP': 'tracked_ptr'}, {'H': 'connection', 'TP': 'tracked_ptr'}]),
    'using_directive': (['using namespace sgcl;'], [],
                        [{'H': 'string', 'TP': 'tracked_ptr'}, {'H': 'net::connection', 'TP': 'tracked_ptr'}]),
}

# Per finding kind: the positive and the negative samples. {H} a handle, {u} a unique suffix; the line
# that carries `// expect:` is the one the finding names.
SAMPLES = {
    'container': [
        'void container_pos_{u}() {',
        '    std::vector<{H}> v;   // expect: container',
        '    (void)v;',
        '}',
        'struct item_{u} {',
        '    {H} name;',
        '};',
        'void container_struct_{u}() {',
        '    std::map<int, std::pair<int, item_{u}>> m;   // expect: container',
        '    (void)m;',
        '}',
        'void container_template_{u}() {',
        '    std::deque<::sgcl::array<{H}, 2>> d;   // expect: container',
        '    std::list<::sgcl::optional<{H}>> l;   // expect: container',
        '    (void)d; (void)l;',
        '}',
        'void container_neg_{u}() {',
        '    ::sgcl::vector<{H}> v;   // expect: none',
        '    std::vector<::sgcl::box<{H}>> w;   // expect: none',
        '    std::vector<{H}*> p;   // expect: none',
        '    (void)v; (void)w; (void)p;',
        '}',
    ],
    'layout': [
        'void layout_pos_{u}() {',
        '    std::variant<int, {H}> v;   // expect: layout',
        '    (void)v;',
        '}',
        'void layout_neg_{u}() {',
        '    ::sgcl::variant<int, {H}> v;   // expect: none',
        '    (void)v;',
        '}',
    ],
    'thread': [
        'void thread_pos_{u}() {',
        '    {H} s;',
        '    std::thread t([s] { (void)s; });   // expect: thread',
        '    t.join();',
        '}',
        'void thread_neg_{u}() {',
        '    {H} s;',
        '    std::thread t([&s] { (void)s; });   // expect: none',
        '    t.join();',
        '}',
    ],
    'new': [
        'void new_pos_{u}() {',
        '    auto* p = new {H}();   // expect: new',
        '    (void)p;',
        '}',
        'void new_neg_{u}() {',
        '    auto* p = new ::sgcl::box<{H}>();   // expect: none',
        '    (void)p;',
        '}',
    ],
    'throw': [
        'void throw_pos_{u}() {',
        '    throw {H}();   // expect: throw',
        '}',
        'void throw_neg_{u}() {',
        '    {H} s;',
        '    (void)s;',
        '    throw std::runtime_error("refused");   // expect: none',
        '}',
    ],
    'static': [
        '{H} global_pos_{u};   // expect: static',
        '::sgcl::box<{H}> global_neg_{u};   // expect: none',
        'void static_pos_{u}() {',
        '    static {H} s;   // expect: static',
        '    (void)s;',
        '}',
        'void static_neg_{u}() {',
        '    static ::sgcl::box<{H}> s;   // expect: none',
        '    {H} t;   // expect: none',
        '    (void)s; (void)t;',
        '}',
    ],
    'fixture': [
        'struct fixture_pos_{u} : ::testing::Test {',
        '    {H} member;   // expect: fixture',
        '};',
        'struct fixture_neg_{u} : ::testing::Test {',
        '    ::sgcl::box<{H}> member;   // expect: none',
        '};',
    ],
}

# The docs' pattern (DESIGN 528): a range collected into a std::vector of tracked pointers
DOCS = [
    'template<class T>',
    'auto collect_pos_{u}(const ::sgcl::vector<{TP}<T>>& r) {',
    '    return r | ::sgcl::to<std::vector<{TP}<T>>>();   // expect: container',
    '}',
    'template<class T>',
    'auto collect_neg_{u}(const ::sgcl::vector<{TP}<T>>& r) {',
    '    return r | ::sgcl::to<::sgcl::vector<{TP}<T>>>();   // expect: none',
    '}',
]

# What the library's headers declare in forms of their own: a class with an attribute macro before its name
# (class SGCL_TYPE_VISIBLE error), a private type of src/ (DESIGN 571) named through a namespace alias, and
# a name a member function defined out of its class finds in the class
LIBRARY = [
    'namespace nd = sgcl::net::detail;',
    'void library_throw() {',
    '    throw sgcl::encoding::error();   // expect: throw',
    '}',
    'void library_private() {',
    '    std::vector<nd::ConnImpl> v;   // expect: container',
    '    std::vector<nd::ConnImpl*> p;   // expect: none',
    '    (void)v; (void)p;',
    '}',
    'namespace sample_ns {',
    '    struct holder {',
    '        using text = sgcl::string;',
    '        void f();',
    '        void g();',
    '    };',
    '}',
    'void sample_ns::holder::f() {',
    '    static text s;   // expect: static',
    '    (void)s;',
    '}',
    'void sample_ns::holder::g() {',
    '    static int n;   // expect: none',
    '    text t;   // expect: none',
    '    (void)n; (void)t;',
    '}',
]

# The review of 2026-10-18 (.agent/handoff/reviews/fix-lint-handles-2026-10-18.md): forms the tool missed,
# one program per finding of the review (sample_review_F1.cpp, ...); a `check` after the rule is the
# severity of a type the tool infers
REVIEW = {
    # F1: a variable with its constructor's arguments in parentheses
    'F1': [
        'namespace f1 {',
        'void f1_block(const sgcl::string& pat) {',
        '    static const sgcl::txt::regex re("a+");   // expect: static',
        '    static sgcl::txt::regex r(pat);   // expect: static',
        '    static sgcl::slog::logger l(42);   // expect: static',
        '    thread_local sgcl::string s("z");   // expect: static',
        '    static int n(3);   // expect: none',
        '    sgcl::string local("x");   // expect: none',
        '    (void)re; (void)r; (void)l; (void)s; (void)n; (void)local;',
        '}',
        'sgcl::txt::regex f1_global("a+");   // expect: static',
        'inline sgcl::txt::regex f1_inline("x");   // expect: static',
        'thread_local sgcl::string f1_thread(sgcl::string("t"));   // expect: static',
        'sgcl::string f1_function(int n);   // expect: none',
        'sgcl::string f1_function2(const sgcl::string& s, int n);   // expect: none',
        'sgcl::string f1_function3();   // expect: none',
        'sgcl::string f1_function4(sgcl::string, std::size_t);   // expect: none',
        'static sgcl::string f1_static_function(sgcl::string s);   // expect: none',
        '}',
        'namespace sgcl::inline v1::probe {',
        '    static string s4("y");   // expect: static',
        '    string probe_fn(string);   // expect: none',
        '}',
    ],
    # F2: the weak tables, a handle through a class nested in their base (struct Opened : Table)
    'F2': [
        'struct f2_node { int v; };',
        'void f2() {',
        '    std::vector<sgcl::weak_set<f2_node>> a;   // expect: container',
        '    std::vector<sgcl::weak_map<f2_node, int>> b;   // expect: container',
        '    std::vector<sgcl::weak_multimap<f2_node, int>> c;   // expect: container',
        '    std::vector<sgcl::concurrent::weak_set<f2_node>> d;   // expect: container',
        '    std::vector<sgcl::concurrent::weak_map<f2_node, int>> e;   // expect: container',
        '    std::vector<sgcl::concurrent::intern<int>> f;   // expect: container',
        '    std::vector<std::vector<int>> g;   // expect: none',
        '    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g;',
        '}',
        'static sgcl::weak_set<f2_node> f2_registry;   // expect: static',
    ],
    # F3: a handle that reaches a std container only through a template's argument
    'F3': [
        'template<class T> void f3_tc() {',
        '    std::vector<T> v;',
        '    (void)v;',
        '}',
        'template<class T> struct f3_holder {',
        '    std::vector<T> items;',
        '};',
        'template<class T> struct f3_in_place {',
        '    T item;',
        '};',
        'void f3_use() {',
        '    f3_tc<sgcl::txt::regex>();   // expect: container',
        '    f3_tc<int>();   // expect: none',
        '    f3_holder<sgcl::io::file> h;   // expect: container',
        '    f3_holder<int> hi;   // expect: none',
        '    f3_in_place<sgcl::io::file> p;   // expect: none',
        '    (void)h; (void)hi; (void)p;',
        '}',
    ],
    # F4: an exception object of the standard library that holds a handle
    'F4': [
        'void f4a() {',
        '    throw std::pair<int, sgcl::string>(1, sgcl::string("x"));   // expect: throw',
        '}',
        'void f4b() {',
        '    throw std::tuple<sgcl::txt::regex>();   // expect: throw',
        '}',
        'void f4c() {',
        '    throw std::make_pair(1, sgcl::string("x"));   // expect: throw',
        '}',
        'void f4d() {',
        '    throw std::make_tuple(1, sgcl::txt::regex("a"));   // expect: throw',
        '}',
        'void f4n() {',
        '    throw std::pair<int, int>(1, 2);   // expect: none',
        '}',
        'void f4m() {',
        '    throw std::make_pair(1, 2);   // expect: none',
        '}',
    ],
    # F5: an init-capture through std::move, a std::bind's arguments
    'F5': [
        'void f5_use(const sgcl::txt::regex&) {}',
        'void f5a() {',
        '    sgcl::string s;',
        '    std::thread t([s2 = std::move(s)] { (void)s2; });   // expect: thread check',
        '    t.join();',
        '}',
        'void f5b() {',
        '    sgcl::txt::regex re("a");',
        '    std::thread t(std::bind(f5_use, re));   // expect: thread',
        '    std::thread u(std::bind(f5_use, std::cref(re)));   // expect: none',
        '    std::thread w(std::bind_front(f5_use, re));   // expect: thread',
        '    t.join(); u.join(); w.join();',
        '}',
    ],
    # F6: a fixture whose base is named through a using-declaration or a using-directive
    'F6': [
        'namespace f6a {',
        '    using ::testing::Test;',
        '    struct fixture : Test {',
        '        sgcl::txt::regex re;   // expect: fixture',
        '    };',
        '    struct Base {};',
        '    struct plain : Base {',
        '        sgcl::txt::regex re;   // expect: none',
        '    };',
        '}',
        'namespace f6b {',
        '    using namespace testing;',
        '    struct fixture : Test {',
        '        sgcl::string s;   // expect: fixture',
        '    };',
        '}',
        'namespace f6c {',
        '    using Base = ::benchmark::Fixture;',
        '    struct fixture : Base {',
        '        sgcl::string s;   // expect: fixture',
        '    };',
        '}',
    ],
    # F7: decltype, a deduced std container, a macro of the file, a member typed by decltype
    'F7': [
        '#define F7_HANDLE_VEC(T) std::vector<T>',
        'void f7a() {',
        '    sgcl::txt::regex re("a");',
        '    std::vector<decltype(re)> v;   // expect: container',
        '    int k = 0;',
        '    std::vector<decltype(k)> w;   // expect: none',
        '    (void)v; (void)w;',
        '}',
        'void f7b(const sgcl::codec::image& img) {',
        '    std::vector v2{img};   // expect: container',
        '    int n = 3;',
        '    std::vector v3{n};   // expect: none',
        '    (void)v2; (void)v3;',
        '}',
        'void f7c() {',
        '    F7_HANDLE_VEC(sgcl::string) v;   // expect: container',
        '    F7_HANDLE_VEC(int) w;   // expect: none',
        '    (void)v; (void)w;',
        '}',
        'void f7d() {',
        '    std::vector<sgcl::async::event::wait_op> ops;   // expect: container',
        '    (void)ops;',
        '}',
        # a library function's return type behind SGCL_INLINE_HOT: expected<private_key, crypto::error>, the
        # error holds a string; what .value() gives is not inferred
        'void f7e() {',
        '    static const auto r = sgcl::crypto::ed25519::private_key::from_seed(sgcl::slice<const sgcl::byte>());   // expect: static check',
        '    static const auto k = sgcl::crypto::ed25519::private_key::from_seed(sgcl::slice<const sgcl::byte>()).value();   // expect: none',
        '    (void)r; (void)k;',
        '}',
    ],
    # the c1-sim branch's code before its fix c016f0da6 (src/io/simulated_disk.cpp), caught then only by the
    # Debug placement assertion: a struct local to a function holding a string, and pairs of strings, in
    # std::vector, inside namespace sgcl::inline v1::io, its detail and an unnamed namespace
    'c1sim': [
        'namespace sgcl::inline v1::io {',
        '    namespace detail {',
        '        namespace {',
        '            void walk(const string& path) {',
        '                struct Item {',
        '                    string path;',
        '                    bool listed;',
        '                };',
        '                std::vector<Item> stack;   // expect: container',
        '                stack.push_back(Item{path, false});',
        '            }',
        '            void move_all() {',
        '                std::vector<std::pair<string, string>> stack;   // expect: container',
        '                std::vector<std::pair<int, bool>> plain;   // expect: none',
        '                (void)stack; (void)plain;',
        '            }',
        '        }',
        '    }',
        '}',
    ],
    # the re-review of 2026-10-18 (R1-R5): neighbouring forms
    'R1': [
        'sgcl::string r1_run_cb(std::function<void()> cb);   // expect: none',
        'namespace sgcl::inline v1::x {',
        '    string r1_on_done2(const function<void(int)>& cb);   // expect: none',
        '}',
        'sgcl::txt::regex r1_make_re(std::function<bool(char)> pred);   // expect: none',
        'template<class T> sgcl::string r1_typed(decltype(T{}) v);   // expect: none',
        'sgcl::string r1_sized(char (&buf)[sizeof(int)]);   // expect: none',
    ],
    'R2': [
        'void r2() {',
        '    sgcl::txt::regex re("a");',
        '    std::vector<decltype(re)*> p;   // expect: none',
        '    std::vector<decltype(re)> v;   // expect: container',
        '    (void)p; (void)v;',
        '}',
    ],
    'R3': [
        'static const char* r3_pat = "a";',
        'static sgcl::txt::regex r3_r5(r3_pat);   // expect: static',
        'struct r3_type {};',
        'sgcl::txt::regex r3_function(r3_type);   // expect: none',
        'sgcl::txt::regex r3_unknown(unknown_type);   // expect: none',
    ],
    'R4': [
        'template<class T> struct r4_derived : std::vector<T> {};',
        'template<class T> struct r4_aliased {',
        '    using list = std::vector<T>;',
        '    list items;',
        '};',
        'void r4() {',
        '    r4_derived<sgcl::io::file> a;   // expect: container',
        '    r4_aliased<sgcl::txt::regex> b;   // expect: container',
        '    r4_derived<int> c;   // expect: none',
        '    r4_aliased<int> d;   // expect: none',
        '    (void)a; (void)b; (void)c; (void)d;',
        '}',
    ],
    'R5': [
        'template<class S> void r5(S&& s) {',
        '    std::thread b([t = std::forward<sgcl::string>(s)] { (void)t; });   // expect: thread check',
        '    std::thread c([t = std::forward<int>(s)] { (void)t; });   // expect: none',
        '    b.join(); c.join();',
        '}',
    ],
}

# F1 in a page: the docs' blocks are read as programs
REVIEW_PAGE = [
    'static const sgcl::txt::regex word("[a-z]+");   // expect: static',
    'void page_f1() {',
    '    static sgcl::txt::regex re("a+");   // expect: static',
    '    (void)re;',
    '}',
]

# F8: a module whose namespace the scan cannot read (txt/regex.h with a macro for its first name)
F8_HEADER = 'sgcl/txt/regex.h'
F8_FROM = 'namespace sgcl::inline v1::txt {'
F8_TO = 'namespace SGCL_NS::txt {'

# R6: one header of a module behind a macro while the module's canary (txt::regex) still reads: collate.h's
# namespace as a function-like macro, then as an object-like one
R6_HEADER = 'sgcl/txt/collate.h'
R6_TO = ['SGCL_NAMESPACE(txt) {', 'SGCL_TXT_BEGIN {']

HEAD = ['#include <deque>', '#include <list>', '#include <map>', '#include <stdexcept>', '#include <thread>',
        '#include <utility>', '#include <variant>', '#include <vector>', '#include <sgcl/core.h>',
        '#include <sgcl/net.h>', '']


def fill(lines, spell, u):
    out = []
    for line in lines:
        line = line.replace('{u}', u)
        for k, v in spell.items():
            line = line.replace('{%s}' % k, v)
        out.append(line)
    return out


def program(form, kinds, docs):
    before, after, variants = FORMS[form]
    body = []
    for vi, spell in enumerate(variants):
        for kind in kinds:
            body += fill(SAMPLES[kind], spell, '%s_%d' % (kind, vi))
        if docs:
            body += fill(DOCS, spell, 'docs_%d' % vi)
    return before + body + after


def expectations(lines):
    """{line number: (rule, severity)} of the marked lines, and the numbers of the lines marked none."""
    want, none = {}, set()
    for n, line in enumerate(lines, 1):
        m = re.search(r'// expect: (\w+)(?: (check))?', line)
        if m:
            if m.group(1) == 'none':
                none.add(n)
            else:
                want[n] = (m.group(1), m.group(2) or 'error')
    return want, none


def write_samples(d):
    """The programs: one .cpp per form, and a page (.md) per form with the docs' pattern in a ```cpp block.
    {path: (want, none, lines)}."""
    files = {}
    for form in FORMS:
        lines = HEAD + program(form, list(SAMPLES), False)
        path = os.path.join(d, 'sample_%s.cpp' % form)
        with open(path, 'w') as fh:
            fh.write('\n'.join(lines) + '\n')
        want, none = expectations(lines)
        files[path] = (want, none, lines)
        code = HEAD + program(form, [], True)
        page = ['# A page', '', 'Some text.', '', '```cpp'] + code + ['```', '']
        path = os.path.join(d, 'page_%s.md' % form)
        with open(path, 'w') as fh:
            fh.write('\n'.join(page) + '\n')
        want, none = expectations(page)
        files[path] = (want, none, page)
    for name, body in [('sample_library.cpp', LIBRARY)] + [('sample_review_%s.cpp' % k, v) for k, v in REVIEW.items()]:
        lines = HEAD + body
        path = os.path.join(d, name)
        with open(path, 'w') as fh:
            fh.write('\n'.join(lines) + '\n')
        want, none = expectations(lines)
        files[path] = (want, none, lines)
    page = ['# A page', '', '```c++'] + HEAD + REVIEW_PAGE + ['```', '']
    path = os.path.join(d, 'page_review_F1.md')
    with open(path, 'w') as fh:
        fh.write('\n'.join(page) + '\n')
    want, none = expectations(page)
    files[path] = (want, none, page)
    return files


FINDING = re.compile(r'^(.*):(\d+): (error|check): (\w+): (.*)$')


def run_tool(tool, root, paths):
    r = subprocess.run([sys.executable, '-I', tool, '--root', root] + paths, capture_output=True, text=True)
    found = {}
    for line in r.stdout.splitlines():
        m = FINDING.match(line)
        if m:
            found.setdefault(os.path.realpath(m.group(1)), {})[int(m.group(2))] = (m.group(3), m.group(4), m.group(5))
    return r.returncode, found, r.stdout, r.stderr


def check_samples(tool, root, d):
    files = write_samples(d)
    rc, found, out, err = run_tool(tool, root, sorted(files))
    failures = []
    positives = negatives = 0
    for path, (want, none, lines) in sorted(files.items()):
        got = found.get(os.path.realpath(path), {})
        name = os.path.basename(path)
        for n, (rule, sev) in sorted(want.items()):
            positives += 1
            g = got.get(n)
            if g is None:
                failures.append('%s:%d: not found (%s): %s' % (name, n, rule, lines[n - 1].strip()))
            elif g[1] != rule or g[0] != sev:
                failures.append('%s:%d: %s %s instead of %s %s: %s' % (name, n, g[0], g[1], sev, rule, g[2]))
        for n in sorted(none):
            negatives += 1
            if n in got:
                failures.append('%s:%d: a false finding (%s %s): %s' % (name, n, got[n][0], got[n][1], got[n][2]))
        for n in sorted(set(got) - set(want) - none):
            failures.append('%s:%d: an unmarked finding (%s %s): %s' % (name, n, got[n][0], got[n][1], got[n][2]))
    if rc not in (0, 1):
        failures.append('the tool ended with status %d: %s' % (rc, err.strip()[-400:]))
    return failures, positives, negatives


def check_unreadable_tree(tool, d):
    """A tree whose sgcl/ holds none of the explicit types: status 2 and the names, never '0 findings'."""
    tree = os.path.join(d, 'tree')
    os.makedirs(os.path.join(tree, 'sgcl', 'core'))
    with open(os.path.join(tree, 'sgcl', 'core', 'pointer.h'), 'w') as fh:
        fh.write('namespace sgcl::unknown_form v1 {\n    template<class T> class tracked_ptr { T* _p; };\n}\n')
    sample = os.path.join(tree, 'use.cpp')
    with open(sample, 'w') as fh:
        fh.write('#include <vector>\nstd::vector<sgcl::tracked_ptr<int>> v;\n')
    rc, found, out, err = run_tool(tool, tree, [sample])
    if rc != 2 or 'sgcl::tracked_ptr' not in err:
        return ['a tree it cannot read: status %d (2 expected), stderr: %s' % (rc, err.strip()[-300:])]
    return []


def check_unreadable_module(tool, root, d, header=F8_HEADER, frm=F8_FROM, to=F8_TO, name='module_tree',
                            use='sgcl::txt::regex'):
    """The library's headers copied, one module's namespace written in a form the scan cannot read: the run
    must stop with status 2 and name what it lost (F8, R6), not report 0 findings."""
    tree = os.path.join(d, name)
    for top in ('sgcl', 'src'):
        for base, dirs, names in os.walk(os.path.join(root, top)):
            for name in names:
                if name.endswith('.h'):
                    src = os.path.join(base, name)
                    dst = os.path.join(tree, os.path.relpath(src, root))
                    os.makedirs(os.path.dirname(dst), exist_ok=True)
                    shutil.copyfile(src, dst)
    path = os.path.join(tree, header)
    with open(path) as fh:
        text = fh.read()
    if frm not in text:
        return ['%s has no line %r to change' % (header, frm)]
    with open(path, 'w') as fh:
        fh.write(text.replace(frm, to, 1))
    sample = os.path.join(tree, 'use.cpp')
    with open(sample, 'w') as fh:
        fh.write('#include <vector>\nstd::vector<%s> v;\n' % use)
    rc, found, out, err = run_tool(tool, tree, [sample])
    if rc != 2 or os.path.basename(header) not in err and 'txt' not in err:
        return ['a module it cannot read (%s in %s): status %d (2 expected), stdout: %s, stderr: %s' % (
            to, header, rc, out.strip()[-200:], err.strip()[-300:])]
    return []


def main(argv):
    root, tool, keep = TREE, None, None
    args = list(argv)
    while args:
        a = args.pop(0)
        if a == '--root' and args:
            root = os.path.abspath(args.pop(0))
        elif a == '--tool' and args:
            tool = os.path.abspath(args.pop(0))
        elif a == '--keep' and args:
            keep = os.path.abspath(args.pop(0))
        else:
            print(__doc__.strip())
            return 2
    tool = tool or os.path.join(root, 'tools', 'lint_handles.py')
    d = keep or tempfile.mkdtemp(prefix='lint_handles_test_')
    if keep:
        os.makedirs(d, exist_ok=True)
    try:
        failures, positives, negatives = check_samples(tool, root, d)
        failures += check_unreadable_tree(tool, d)
        failures += check_unreadable_module(tool, root, d)
        for k, to in enumerate(R6_TO):
            failures += check_unreadable_module(tool, root, d, R6_HEADER, F8_FROM, to, 'header_tree_%d' % k,
                                                'sgcl::txt::collator')
    finally:
        if not keep:
            shutil.rmtree(d, ignore_errors=True)
    for f in failures:
        print('FAIL ' + f)
    print('%d positive and %d negative samples in %d forms, the library\'s forms and the review\'s: %d failure%s' % (
        positives, negatives, len(FORMS), len(failures), '' if len(failures) == 1 else 's'))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
