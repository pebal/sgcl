#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/proof_tie.py (DESIGN 1298, part 3).

A scratch tree holds a small class template `tiny<T>` (sgcl/core/tiny.h: a
constructor, two members, a const overload, a defaulted copy, a private
helper and a free function; a detail trait it uses and one it does not, and
a detail function of another header, sgcl/core/detail/tiny_bits.h, that its
helper calls), its contract class (tests/tiny_contracts.h), its pages
(docs/tiny/) and the record of its proof. --write fills the record; then,
each in a fresh copy of that tree, one change, and the findings the tool must
give, exactly:

  clean            nothing changed: status 0, no finding
  member_added     a public member without a contract: T1 and T4
  body_changed     a member's body changed: T5 for it alone
  comment_changed  a comment of a body changed: nothing (a stamp leaves comments out)
  page_changed     a sentence of a page changed: T7 for the members of that page
  page_removed     a page deleted: T7
  contract_removed a contract deleted: T1 (its member has none), T6 for no other
  contract_changed a contract's clause changed: T6
  contract_empty   a contract that calls no check: T3
  helper_changed   the contract header's shared text changed: T6 (shared)
  row_extra        a row naming no member: T4
  stray_contract   a contract naming no member: T2
  deleted_both     a deleted member with a deleted contract: T4 (its row), T5 and T6 for the `;` each leaves in the
                   texts outside the functions, no T3 (DESIGN 1337)
  deleted_contract a deleted contract of a member that is not deleted: T3 stays (with T4, T6)
  private_changed  a private member's body changed: T5 for it (DESIGN 1298, fix round 1)
  rest_changed     a data member of the class changed: T5 for the class's text outside its functions
  detail_changed   a detail trait the class uses changed: T8 for it
  detail_other     a detail function of another header the class calls changed: T8 for it
  detail_unused    a detail trait of the header the class does not use changed: nothing
  detail_nested    a detail function of a namespace below detail (detail::tiny_more, in the header) the class calls changed: T8
                   for it (the dumper writes such a namespace whole: its declarations were missed; DESIGN 1337)
  detail_nested_deep the function it calls, unqualified inside that namespace, changed: T8 for it (followed in the header)
  detail_head      the first word of that detail function changed, below a comment with characters outside
                   ASCII: T8 for it (the compiler's offsets count bytes: a text cut by them as characters
                   began ten characters late and missed it; DESIGN 1337)
  rewritten        a body changed, then --write: status 0
  refused          a header that does not compile: status 2

A second scratch tree holds a class `purse` whose members are defined apart
(DESIGN 1337): sgcl/core/purse.h declares it, defines two members inline in
the class and one inline after it; src/core/purse.cpp defines the rest, a
friend and a free function, beside a constant and a helper of its unnamed
namespace, a static function and a use of an access struct of a private
header (src/core/purse_access.h). Its record names the source file:

  src_clean            nothing changed: status 0
  src_body_changed     a member's body in the source changed: T5 for it alone
  src_friend_changed   a friend's body in the source changed: T5 for it
  src_free_changed     the free function's body in the source changed: T5 for it
  src_after_changed    the member defined inline after the class changed: T5 for it
  src_comment_changed  a comment in the source changed: nothing
  src_helper_changed   a helper of the unnamed namespace changed: T8 for it
  src_helper_deep      a helper the first helper calls changed: T8 for it (followed in the source)
  src_constant_changed a constant of the unnamed namespace changed: T8 for it
  src_static_changed   a static function of the source changed: T8 for it
  src_access_changed   the access struct of the private header changed: T8 for it
  src_missing          a member's definition taken out of the source: T9 (declared, defined nowhere) and T5
  src_unnamed          the record without its source line: T9 for every member defined in the source,
                       T5 for each (its text is its declaration alone), T8 for what the source used,
                       T5 for the class's text (the source's rest is no longer read)
  src_moved            a member moved from the class into the source, its body unchanged: T5 for it (the
                       declaration lost its body, the definition is spelled with the class's name: the text
                       the proof read is not the text there now) and for the class's text (the `;` that
                       ends a declaration without its body stands outside the declaration)
  src_extern_changed   a function of the source's named namespace (external linkage, not static) that the
                       constructor calls changed: T5 for the class's text, which holds the source's text outside
                       what the rows and `uses` stamp (DESIGN 1337, fix round 1: it passed with no finding)

A third scratch tree holds a class `wallet` whose free functions take it as a
later parameter (DESIGN 1574: decimal's format_value(txt::format_sink&, const
decimal&, …) and operator<<(std::ostream&, const decimal&)): put(char*, const
wallet&) and operator<<(std::ostream&, const wallet&), both listed and defined
in the source, and put(char*, size_t), a free function of a listed name none of
whose parameters names the class, which must not be tied:

  free_any_clean            nothing changed: status 0, the record holding a row for each of the two and none for
                            put(char*, size_t) (the tool before it tied neither: T2 for both contracts)
  free_any_removed          put's contract deleted: T1 for it
  free_any_stream_removed   operator<<'s contract deleted: T1 for it
  free_any_body_changed     put's body in the source changed: T5 for it

  tests/tools/proof_tie_test.py [--cxx CXX] [--cxx-flags FLAGS] [--keep DIR]

The exit status is 0 when every case passes, 77 (skipped) without a clang."""
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
TOOL = os.path.join(TREE, "tools", "proof_tie.py")

HEADER = """#pragma once
#include <cstddef>
#include <type_traits>
#include <sgcl/core/detail/tiny_bits.h>
namespace sgcl {
    namespace detail {
        template<class T>
        inline constexpr bool TinyPlain = std::is_trivially_copyable_v<T>;
        template<class T>
        inline constexpr bool TinyUnused = sizeof(T) > 1;
        namespace tiny_more {
            constexpr size_t tiny_spare() noexcept { return 1; }
            constexpr size_t tiny_extra() noexcept { return tiny_spare(); }
        }
    }

    template<class T>
    class tiny {
    public:
        tiny() noexcept : _n(0) {}
        tiny(const tiny&) requires(sizeof(T) > 0) = default;
        // the count
        size_t size() const noexcept { return _n; }
        void add(const T& v) { _check(); _v = v; ++_n; }
        T& last() noexcept { return _v; }
        const T& last() const noexcept { return _v; }
    private:
        void _check() const noexcept {
            if constexpr (detail::TinyPlain<T>) {
                (void)detail::tiny_limit();
                (void)detail::tiny_more::tiny_extra();
            }
        }
        T _v{};
        size_t _n;
    };

    template<class T>
    size_t drop(tiny<T>& t) { return t.size(); }
}
"""

BITS = """#pragma once
#include <cstddef>
namespace sgcl::detail {
    // eight … … … … … (five characters of three bytes each before the declaration)
    constexpr size_t tiny_limit() noexcept { return 8; }
}
"""

CONTRACTS = """#pragma once
#include <sgcl/core/tiny.h>
namespace tc {
    constexpr void check(bool ok, const char*) { if (!ok) { throw 1; } }
    template<class T>
    class checked {
    public:
        checked() noexcept { check(v.size() == 0, "post: empty"); }
        checked(const checked& o) : v(o.v) { check(v.size() == o.v.size(), "post: the same count"); }
        size_t size() const noexcept { check(true, "post"); return v.size(); }
        void add(const T& x) { const size_t n = v.size(); v.add(x); check(v.size() == n + 1, "post: one more"); }
        T& last() noexcept { check(v.size() > 0, "pre: not empty"); return v.last(); }
        const T& last() const noexcept { check(v.size() > 0, "pre: not empty"); return v.last(); }
        friend size_t drop(checked& c) { const size_t n = sgcl::drop(c.v); check(n == c.v.size(), "post: the count"); return n; }
        sgcl::tiny<T>& raw() noexcept { return v; }
    private:
        // shared: the vector checked
        sgcl::tiny<T> v;
    };
}
"""

PAGES = {
    "tiny.md": "# tiny\n\nMakes an empty tiny.\n",
    "size.md": "# size\n\nThe count.\n",
    "add.md": "# add\n\nAdds a value.\n",
    "last.md": "# last\n\nThe last value.\n",
    "drop.md": "# drop\n\nThe count, nothing dropped.\n",
}

RECORD = """# the record of tiny's proof
header sgcl/core/tiny.h
class tiny
free drop
contracts tests/tiny_contracts.h tc checked
pages docs/tiny
page-of SELF tiny.md
page-of friend drop drop.md
helper raw
checks check(
"""


P_HEADER = """#pragma once
#include <cstddef>
namespace sgcl {
    namespace detail {
        struct PurseAccess;
    }

    class purse {
    public:
        purse() noexcept = default;
        explicit purse(size_t coins);
        size_t coins() const noexcept { return _coins; }
        size_t take(size_t n);
        size_t half() const noexcept;
        bool empty() const noexcept { return _coins == 0; }
        friend purse operator+(const purse& a, const purse& b);
    private:
        size_t _coins = 0;
        friend struct detail::PurseAccess;
    };

    inline size_t purse::half() const noexcept {
        return _coins / 2;
    }

    size_t count(const purse& p);
}
"""

P_ACCESS = """#pragma once
#include <sgcl/core/purse.h>
namespace sgcl::detail {
    struct PurseAccess {
        static size_t raw(const purse& p) noexcept { return p._coins; }
    };
}
"""

P_SOURCE = """// the bodies of purse.h
#include <sgcl/core/purse.h>
#include <src/core/purse_access.h>
namespace sgcl {
    namespace {
        constexpr size_t most = 1000;

        size_t bounded(size_t n) {
            return n < most ? n : most;
        }

        size_t clamp(size_t n) {
            return bounded(n);
        }
    }

    static size_t twice(size_t n) {
        return n + n;
    }

    size_t fee(size_t n) {
        return n / 100;
    }

    purse::purse(size_t coins)
    : _coins(clamp(coins) - fee(0)) {
    }

    size_t purse::take(size_t n) {
        const size_t t = n < _coins ? n : _coins;
        _coins -= t;
        return t;
    }

    purse operator+(const purse& a, const purse& b) {
        return purse(twice(0) + a.coins() + b.coins());
    }

    size_t count(const purse& p) {
        return detail::PurseAccess::raw(p);
    }
}
"""

P_CONTRACTS = """#pragma once
#include <sgcl/core/purse.h>
namespace pc {
    using sgcl::purse;
    constexpr void check(bool ok, const char*) { if (!ok) { throw 1; } }
    class checked {
    public:
        checked() noexcept { check(v.coins() == 0, "post: empty"); }
        explicit checked(size_t coins) : v(coins) { check(v.coins() <= coins, "post: at most coins"); }
        size_t coins() const noexcept { check(true, "post"); return v.coins(); }
        size_t take(size_t n) { const size_t c = v.coins(); const size_t t = v.take(n); check(t <= n && v.coins() == c - t, "post: taken"); return t; }
        size_t half() const noexcept { check(true, "post"); return v.half(); }
        bool empty() const noexcept { check(true, "post"); return v.empty(); }
        friend checked operator+(const checked& a, const checked& b) { checked r; r.v = a.v + b.v; check(true, "post"); return r; }
        friend size_t count(const checked& c) { const size_t n = sgcl::count(c.v); check(n == c.v.coins(), "post: the coins"); return n; }
    private:
        purse v;
    };
}
"""

P_PAGES = {
    "purse.md": "# purse\n\nA purse of coins.\n",
    "coins.md": "# coins\n\nThe coins.\n",
    "take.md": "# take\n\nTakes coins.\n",
    "half.md": "# half\n\nHalf the coins.\n",
    "empty.md": "# empty\n\nWhether it is empty.\n",
    "operator_plus.md": "# operator+\n\nThe coins of both.\n",
    "count.md": "# count\n\nThe coins counted.\n",
}

P_RECORD = """# the record of purse's proof
header sgcl/core/purse.h
source src/core/purse.cpp
class purse
free count
contracts tests/purse_contracts.h pc checked
pages docs/purse
page-of SELF purse.md
page-of friend operator+ operator_plus.md
page-of friend count count.md
checks check(
"""


W_HEADER = """#pragma once
#include <cstddef>
#include <iosfwd>
namespace sgcl {
    class wallet {
    public:
        wallet() noexcept = default;
        size_t coins() const noexcept { return _coins; }
    private:
        size_t _coins = 0;
    };

    size_t put(char* sink, const wallet& w);
    size_t put(char* sink, size_t n);
    std::ostream& operator<<(std::ostream& os, const wallet& w);
}
"""

W_SOURCE = """// the bodies of wallet.h
#include <sgcl/core/wallet.h>
#include <ostream>
namespace sgcl {
    size_t put(char* sink, const wallet& w) {
        sink[0] = char('0' + w.coins() % 10);
        return 1;
    }

    size_t put(char* sink, size_t n) {
        sink[0] = char('0' + n % 10);
        return 1;
    }

    std::ostream& operator<<(std::ostream& os, const wallet& w) {
        return os << w.coins();
    }
}
"""

W_CONTRACTS = """#pragma once
#include <sgcl/core/wallet.h>
#include <ostream>
namespace wc {
    using sgcl::wallet;
    constexpr void check(bool ok, const char*) { if (!ok) { throw 1; } }
    class checked {
    public:
        checked() noexcept { check(v.coins() == 0, "post: empty"); }
        size_t coins() const noexcept { check(true, "post"); return v.coins(); }
        friend size_t put(char* sink, const checked& c) { const size_t n = sgcl::put(sink, c.v); check(n == 1, "post: one digit"); return n; }
        friend std::ostream& operator<<(std::ostream& os, const checked& c) { check(true, "post: the coins"); return os << c.v; }
    private:
        wallet v;
    };
}
"""

W_PAGES = {
    "wallet.md": "# wallet\n\nA wallet.\n",
    "coins.md": "# coins\n\nThe coins.\n",
    "put.md": "# put\n\nThe last digit of the coins.\n",
    "operator_out.md": "# operator<<\n\nWrites the coins.\n",
}

W_RECORD = """# the record of wallet's proof
header sgcl/core/wallet.h
source src/core/wallet.cpp
class wallet
free put operator<<
contracts tests/wallet_contracts.h wc checked
pages docs/wallet
page-of SELF wallet.md
page-of friend put put.md
page-of friend operator<< operator_out.md
checks check(
"""

# the keys as the compiler spells the parameter types
W_PUT = "friend put(char *, const SELF &)"
W_OUT = "friend operator<<(std::ostream &, const SELF &)"

FREE_ANY_CASES = [
    ("free_any_clean", [], 0, []),
    ("free_any_removed", [("tests/wallet_contracts.h",
                           '        friend size_t put(char* sink, const checked& c) { const size_t n = sgcl::put(sink, c.v); check(n == 1, "post: one digit"); return n; }\n',
                           "")], 1, [("T1", W_PUT)]),
    ("free_any_stream_removed", [("tests/wallet_contracts.h",
                                  '        friend std::ostream& operator<<(std::ostream& os, const checked& c) { check(true, "post: the coins"); return os << c.v; }\n',
                                  "")], 1, [("T1", W_OUT)]),
    ("free_any_body_changed", [("src/core/wallet.cpp", "sink[0] = char('0' + w.coins() % 10);", "sink[0] = char('0' + w.coins() % 8);")], 1,
     [("T5", W_PUT)]),
]


def write_wallet_tree(root):
    for rel, text in [("sgcl/core/wallet.h", W_HEADER), ("src/core/wallet.cpp", W_SOURCE),
                      ("tests/wallet_contracts.h", W_CONTRACTS), ("tests/wallet.tie", W_RECORD)] + \
            [("docs/wallet/" + k, v) for k, v in W_PAGES.items()]:
        p = os.path.join(root, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8") as f:
            f.write(text)


def write_source_tree(root):
    for rel, text in [("sgcl/core/purse.h", P_HEADER), ("src/core/purse_access.h", P_ACCESS), ("src/core/purse.cpp", P_SOURCE),
                      ("tests/purse_contracts.h", P_CONTRACTS), ("tests/purse.tie", P_RECORD)] + \
            [("docs/purse/" + k, v) for k, v in P_PAGES.items()]:
        p = os.path.join(root, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8") as f:
            f.write(text)


def write_tree(root):
    for rel, text in [("sgcl/core/tiny.h", HEADER), ("sgcl/core/detail/tiny_bits.h", BITS), ("tests/tiny_contracts.h", CONTRACTS), ("tests/tiny.tie", RECORD)] + \
            [("docs/tiny/" + k, v) for k, v in PAGES.items()]:
        p = os.path.join(root, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8") as f:
            f.write(text)


def edit(root, rel, old, new):
    p = os.path.join(root, rel)
    with open(p, encoding="utf-8") as f:
        s = f.read()
    if old not in s:
        raise AssertionError("the fixture has no `%s` in %s" % (old, rel))
    with open(p, "w", encoding="utf-8") as f:
        f.write(s.replace(old, new, 1))


def run(root, tool_args, extra=(), record="tests/tiny.tie"):
    r = subprocess.run([sys.executable, "-I", TOOL, os.path.join(root, record), "--root", root] + tool_args + list(extra),
                       capture_output=True, text=True)
    return r.returncode, [l for l in r.stdout.splitlines() if re.match(r"^T\d ", l)], r.stdout + r.stderr


CASES = [
    # name, the changes (file, old, new: new None deletes the file, old None appends), status, the findings: (code,
    # the member's key)
    ("clean", [], 0, []),
    ("member_added", [("sgcl/core/tiny.h", "        T& last() noexcept", "        void clear() noexcept { _n = 0; }\n        T& last() noexcept")],
     1, [("T1", "clear()"), ("T4", "clear()")]),
    ("body_changed", [("sgcl/core/tiny.h", "_v = v; ++_n;", "_v = v; _n += 1;")], 1, [("T5", "add(const T &)")]),
    ("comment_changed", [("sgcl/core/tiny.h", "// the count", "// the count of values added")], 0, []),
    ("page_changed", [("docs/tiny/last.md", "The last value.", "The value added last.")], 1,
     [("T7", "last()"), ("T7", "last() const")]),
    ("page_removed", [("docs/tiny/drop.md", "", None)], 1, [("T7", "friend drop(SELF &)")]),
    ("contract_removed", [("tests/tiny_contracts.h", '        void add(const T& x) { const size_t n = v.size(); v.add(x); check(v.size() == n + 1, "post: one more"); }\n', "")],
     1, [("T1", "add(const T &)")]),
    ("contract_changed", [("tests/tiny_contracts.h", "check(v.size() == n + 1", "check(v.size() >= n")], 1, [("T6", "add(const T &)")]),
    ("contract_empty", [("tests/tiny_contracts.h", 'size_t size() const noexcept { check(true, "post"); return v.size(); }',
                         "size_t size() const noexcept { return v.size(); }")], 1,
     [("T3", "size() const"), ("T6", "size() const")]),
    ("helper_changed", [("tests/tiny_contracts.h", 'if (!ok) { throw 1; }', 'if (!ok) { throw 2; }')], 1,
     [("T6", "the text outside the contracts")]),
    ("row_extra", [("tests/tiny.tie", None, "gone() | body 000000000000 | contract 000000000000 | page tiny.md 000000000000\n")], 1,
     [("T4", "gone()")]),
    ("private_changed", [("sgcl/core/tiny.h", "if constexpr (detail::TinyPlain<T>)", "if constexpr (!detail::TinyPlain<T>)")], 1,
     [("T5", "_check() const")]),
    ("rest_changed", [("sgcl/core/tiny.h", "T _v{};", "T _v{1};")], 1, [("T5", "the text of the class")]),
    ("detail_changed", [("sgcl/core/tiny.h", "std::is_trivially_copyable_v<T>;", "std::is_trivially_copyable_v<T> || true;")], 1,
     [("T8", "TinyPlain")]),
    ("detail_other", [("sgcl/core/detail/tiny_bits.h", "return 8;", "return 9;")], 1, [("T8", "tiny_limit")]),
    ("detail_unused", [("sgcl/core/tiny.h", "sizeof(T) > 1", "sizeof(T) > 2")], 0, []),
    ("detail_nested", [("sgcl/core/tiny.h", "{ return tiny_spare(); }", "{ return tiny_spare() + 0; }")], 1,
     [("T8", "tiny_more::tiny_extra")]),
    ("detail_nested_deep", [("sgcl/core/tiny.h", "return 1;", "return 2;")], 1, [("T8", "tiny_more::tiny_spare")]),
    ("detail_head", [("sgcl/core/detail/tiny_bits.h", "constexpr size_t tiny_limit()", "consteval size_t tiny_limit()")], 1,
     [("T8", "tiny_limit")]),
    ("stray_contract", [("tests/tiny_contracts.h", "        sgcl::tiny<T>& raw()", "        void stray() { check(true, \"x\"); }\n        sgcl::tiny<T>& raw()")],
     1, [("T2", "stray()")]),
    ("deleted_both", [("sgcl/core/tiny.h", "        tiny() noexcept : _n(0) {}", "        tiny() noexcept : _n(0) {}\n        tiny(std::nullptr_t) = delete;"),
                      ("tests/tiny_contracts.h", "        checked() noexcept {", "        checked(std::nullptr_t) = delete;\n        checked() noexcept {")],
     1, [("T4", "SELF(std::nullptr_t)"), ("T5", "the text of the class"), ("T6", "the text outside the contracts")]),
    ("deleted_contract", [("sgcl/core/tiny.h", "        tiny() noexcept : _n(0) {}", "        tiny() noexcept : _n(0) {}\n        tiny(std::nullptr_t) {}"),
                          ("tests/tiny_contracts.h", "        checked() noexcept {", "        checked(std::nullptr_t) = delete;\n        checked() noexcept {")],
     1, [("T3", "SELF(std::nullptr_t)"), ("T4", "SELF(std::nullptr_t)"), ("T6", "the text outside the contracts")]),
]


SOURCE_CASES = [
    ("src_clean", [], 0, []),
    ("src_body_changed", [("src/core/purse.cpp", "_coins -= t;", "_coins = _coins - t;")], 1, [("T5", "take(size_t)")]),
    ("src_friend_changed", [("src/core/purse.cpp", "a.coins() + b.coins()", "b.coins() + a.coins()")], 1,
     [("T5", "friend operator+(const SELF &, const SELF &)")]),
    ("src_free_changed", [("src/core/purse.cpp", "return detail::PurseAccess::raw(p);", "return p.coins();")], 1,
     [("T5", "friend count(const SELF &)")]),
    ("src_after_changed", [("sgcl/core/purse.h", "return _coins / 2;", "return _coins >> 1;")], 1, [("T5", "half() const")]),
    ("src_comment_changed", [("src/core/purse.cpp", "// the bodies of purse.h", "// the bodies of sgcl/core/purse.h")], 0, []),
    ("src_helper_changed", [("src/core/purse.cpp", "return bounded(n);", "return bounded(n + 0);")], 1, [("T8", "clamp")]),
    ("src_helper_deep", [("src/core/purse.cpp", "return n < most ? n : most;", "return n <= most ? n : most;")], 1,
     [("T8", "bounded")]),
    ("src_constant_changed", [("src/core/purse.cpp", "most = 1000;", "most = 1001;")], 1, [("T8", "most")]),
    ("src_static_changed", [("src/core/purse.cpp", "return n + n;", "return 2 * n;")], 1, [("T8", "twice")]),
    ("src_access_changed", [("src/core/purse_access.h", "return p._coins;", "return p._coins + 0;")], 1,
     [("T8", "PurseAccess")]),
    ("src_missing", [("src/core/purse.cpp", "    size_t purse::take(size_t n) {\n        const size_t t = n < _coins ? n : _coins;\n"
                      "        _coins -= t;\n        return t;\n    }\n", "")], 1,
     [("T9", "take(size_t)"), ("T5", "take(size_t)")]),
    ("src_unnamed", [("tests/purse.tie", "source src/core/purse.cpp\n", "")], 1,
     [("T9", "SELF(size_t)"), ("T9", "take(size_t)"), ("T9", "friend operator+(const SELF &, const SELF &)"),
      ("T9", "friend count(const SELF &)"), ("T5", "SELF(size_t)"), ("T5", "take(size_t)"),
      ("T5", "friend operator+(const SELF &, const SELF &)"), ("T5", "friend count(const SELF &)"),
      ("T8", "the record's row `uses most`"), ("T8", "the record's row `uses bounded`"), ("T8", "the record's row `uses clamp`"),
      ("T8", "the record's row `uses twice`"), ("T8", "PurseAccess"), ("T5", "the text of the class")]),
    ("src_moved", [("sgcl/core/purse.h", "bool empty() const noexcept { return _coins == 0; }", "bool empty() const noexcept;"),
                   ("src/core/purse.cpp", "    size_t purse::take(size_t n) {",
                    "    bool purse::empty() const noexcept { return _coins == 0; }\n\n    size_t purse::take(size_t n) {")], 1,
     [("T5", "empty() const"), ("T5", "the text of the class")]),
    ("src_extern_changed", [("src/core/purse.cpp", "return n / 100;", "return n / 10;")], 1, [("T5", "the text of the class")]),
]


def matches(found, want):
    """every finding wanted once, by its code and its member's key in backticks (or a text of its own), no other"""
    left = list(found)
    for code, text in want:
        needle = text if text.startswith(("the text", "the record's row")) else "`%s`" % text
        hit = next((l for l in left if l.startswith(code + " ") and needle in l), None)
        if hit is None:
            return False
        left.remove(hit)
    return not left


def main():
    # --name=value as --name value (a ctest passes flags so)
    args = sum(([a[:a.index("=")], a[a.index("=") + 1:]] if a.startswith("--") and "=" in a else [a] for a in sys.argv[1:]), [])
    extra, keep = [], None
    while args:
        a = args.pop(0)
        if a in ("--cxx", "--cxx-flags") and args:
            extra += [a, args.pop(0)]
        elif a == "--keep" and args:
            keep = os.path.abspath(args.pop(0))
        else:
            sys.exit("usage: proof_tie_test.py [--cxx CXX] [--cxx-flags FLAGS] [--keep DIR]")
    sys.path.insert(0, os.path.join(TREE, "tools"))
    sys.dont_write_bytecode = True
    import proof_ast
    try:
        proof_ast.compiler(extra[extra.index("--cxx") + 1] if "--cxx" in extra else None, None)
    except proof_ast.Refused:
        print("proof_tie_test: no clang: skipped")
        return 77
    work = keep or tempfile.mkdtemp(prefix="proof_tie_test.")
    base = os.path.join(work, "base")
    write_tree(base)
    rc, found, out = run(base, ["--write"], extra)
    failures = []
    if rc != 0:
        failures.append("write: status %d\n%s" % (rc, out))
    for name, changes, want_rc, want in CASES:
        root = os.path.join(work, name)
        shutil.copytree(base, root)
        for rel, old, new in changes:
            if new is None:
                os.remove(os.path.join(root, rel))
            elif old is None:
                with open(os.path.join(root, rel), "a") as f:
                    f.write(new)
            else:
                edit(root, rel, old, new)
        rc, found, out = run(root, [], extra)
        ok = rc == want_rc and matches(found, want)
        print("%-18s %s" % (name, "ok" if ok else "FAILED"))
        if not ok:
            failures.append("%s: status %d (want %d), findings:\n  %s\nwant %s\n%s" % (name, rc, want_rc, "\n  ".join(found), want, out))
    # a body changed, then --write: clean again
    root = os.path.join(work, "rewritten")
    shutil.copytree(base, root)
    edit(root, "sgcl/core/tiny.h", "_v = v; ++_n;", "_v = v; _n += 1;")
    run(root, ["--write"], extra)
    rc, found, out = run(root, [], extra)
    print("%-18s %s" % ("rewritten", "ok" if rc == 0 and not found else "FAILED"))
    if rc != 0 or found:
        failures.append("rewritten: status %d\n%s" % (rc, out))
    # a header that does not compile: status 2
    root = os.path.join(work, "refused")
    shutil.copytree(base, root)
    edit(root, "sgcl/core/tiny.h", "size_t size() const noexcept { return _n; }", "size_t size() const noexcept { return _n }")
    rc, found, out = run(root, [], extra)
    print("%-18s %s" % ("refused", "ok" if rc == 2 else "FAILED"))
    if rc != 2:
        failures.append("refused: status %d (want 2)\n%s" % (rc, out))
    # the class defined apart (DESIGN 1337)
    sbase = os.path.join(work, "src_base")
    write_source_tree(sbase)
    rc, found, out = run(sbase, ["--write"], extra, "tests/purse.tie")
    if rc != 0:
        failures.append("src write: status %d\n%s" % (rc, out))
    for name, changes, want_rc, want in SOURCE_CASES:
        root = os.path.join(work, name)
        shutil.copytree(sbase, root)
        for rel, old, new in changes:
            edit(root, rel, old, new)
        rc, found, out = run(root, [], extra, "tests/purse.tie")
        ok = rc == want_rc and matches(found, want)
        print("%-20s %s" % (name, "ok" if ok else "FAILED"))
        if not ok:
            failures.append("%s: status %d (want %d), findings:\n  %s\nwant %s\n%s" % (name, rc, want_rc, "\n  ".join(found), want, out))
    # free functions taking the class as a later parameter (DESIGN 1574)
    wbase = os.path.join(work, "wallet_base")
    write_wallet_tree(wbase)
    rc, found, out = run(wbase, ["--write"], extra, "tests/wallet.tie")
    if rc != 0:
        failures.append("wallet write: status %d\n%s" % (rc, out))
    with open(os.path.join(wbase, "tests/wallet.tie"), encoding="utf-8") as f:
        rows = [l.split(" | ")[0] for l in f.read().splitlines() if " | body " in l]
    tied = W_PUT in rows and W_OUT in rows and not any(r.startswith("friend put(char *, size_t)") for r in rows)
    for name, changes, want_rc, want in FREE_ANY_CASES:
        root = os.path.join(work, name)
        shutil.copytree(wbase, root)
        for rel, old, new in changes:
            edit(root, rel, old, new)
        rc, found, out = run(root, [], extra, "tests/wallet.tie")
        ok = rc == want_rc and matches(found, want) and (name != "free_any_clean" or tied)
        print("%-24s %s" % (name, "ok" if ok else "FAILED"))
        if not ok:
            failures.append("%s: status %d (want %d), rows %s, findings:\n  %s\nwant %s\n%s" % (name, rc, want_rc, rows, "\n  ".join(found), want, out))
    if not keep:
        shutil.rmtree(work, ignore_errors=True)
    for f in failures:
        print(f)
    print("proof_tie_test: %d of %d cases failed" % (len(failures), len(CASES) + 2 + len(SOURCE_CASES) + len(FREE_ANY_CASES)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
