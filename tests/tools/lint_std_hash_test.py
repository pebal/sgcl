#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/lint_std_hash.py (DESIGN 540, 1043).

A scratch tree of sgcl/ and src/ whose files hold the forms the tool must
report and the forms it must pass over; a line it must report as an error
ends in `// ERROR`, one it must report as information in `// INFO` (comments,
which the scan does not read as code). Then:

  tree        the run over the scratch tree: exactly the marked errors and information lines, status 1
  info only   a run over the files with information alone: status 0 (information fails nothing)
  no info     --no-info prints no information line
  path        a run over one file reads that file alone

  tests/tools/lint_std_hash_test.py [--tool PATH] [--keep DIR]

The exit status is 0 when every case passes."""

import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))

FILES = {
    # the errors: a std table or a std::hash over keys that may be the input's
    "src/net/tables.cpp": """namespace sgcl::net {
    std::unordered_map<std::string, int> by_name;   // ERROR
    std::unordered_set<uint64_t> seen;   // ERROR
    std::unordered_map<const void*, int> by_address;
    std::unordered_map<std::string, int, detail::KeyedHash> keyed;
    std::unordered_map<std::string, int> marked;   // lint-std-hash: ok the names of the library's own table
    size_t h = std::hash<int>()(x);   // ERROR
    size_t s = std::hash<string>()(text);
    // std::unordered_map<std::string, int> in a comment
    const char* text = "std::unordered_map<std::string, int>";
}
template<> struct std::hash<sgcl::net::thing> { size_t operator()(const sgcl::net::thing&) const noexcept; };
""",
    # the information: sgcl's hash containers keyed by an integer with std::hash, in a module that reads input
    "src/net/jsonrpc/client.cpp": """namespace sgcl::net::jsonrpc {
    void batch() {
        map<int64_t, json> by_id;   // INFO
        sgcl::set<uint16_t> ids;   // INFO
        multimap<size_t, int> runs;   // INFO
        multiset<unsigned long long> big;   // INFO
        map<const uint32_t, int> constant;   // INFO
        map<string, int> by_name;
        map<int64_t, json, detail::IdHash> hashed;
        set<uint16_t, detail::KeyedHash> keyed;
        std::map<int64_t, json> ordered;
        sorted_map<int64_t, json> sorted;
        flat_map<int64_t, json> flat;
        // lint-std-hash: ok the positions 0..n the library numbers itself
        map<size_t, size_t> positions;
        x.map<int>(f);
    }
    template<class K, class V> class map;
    using table = map<int, int>;   // INFO
}
""",
    "src/crypto/parse.cpp": """map<uint32_t, int> tags;   // INFO
""",
    # a module that reads no outside data, a public header: no information
    "src/async/timers.cpp": """map<int64_t, int> by_id;
""",
    "sgcl/net/table.h": """#pragma once
map<int64_t, json> by_id;
""",
}

REPORTED = re.compile(r"^(\S+):(\d+): (error|info): ", re.M)


def write_tree(d):
    for rel, text in FILES.items():
        p = os.path.join(d, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8") as f:
            f.write(text)


def expected(files=FILES):
    out = set()
    for rel in files:
        for n, line in enumerate(FILES[rel].split("\n"), 1):
            if line.rstrip().endswith("// ERROR"):
                out.add((rel, n, "error"))
            elif line.rstrip().endswith("// INFO"):
                out.add((rel, n, "info"))
    return out


def run(tool, *args):
    r = subprocess.run([sys.executable, "-I", tool] + list(args), capture_output=True, text=True, timeout=300)
    return r.returncode, r.stdout, r.stderr


def reported(out):
    return {(m.group(1), int(m.group(2)), m.group(3)) for m in REPORTED.finditer(out)}


def main(argv):
    tool = os.path.join(TREE, "tools", "lint_std_hash.py")
    keep = None
    i = 0
    while i < len(argv):
        if argv[i] == "--tool" and i + 1 < len(argv):
            tool = os.path.abspath(argv[i + 1])
            i += 2
        elif argv[i] == "--keep" and i + 1 < len(argv):
            keep = os.path.abspath(argv[i + 1])
            i += 2
        else:
            print(__doc__)
            return 2
    d = keep or tempfile.mkdtemp(prefix="lint_std_hash_test_")
    failures = []

    def check(name, ok, detail=""):
        print("%s %s%s" % ("ok  " if ok else "FAIL", name, (": " + detail) if detail and not ok else ""))
        if not ok:
            failures.append(name)

    try:
        write_tree(d)
        want = expected()
        status, out, err = run(tool, "--root", d)
        got = reported(out)
        check("tree", status == 1 and got == want,
              "status %d, missed %s, extra %s, %s" % (status, sorted(want - got), sorted(got - want), err.strip()[-300:]))
        check("has_cases", {k for _, _, k in want} == {"error", "info"}, "a kind without a fixture")
        info_files = ["src/net/jsonrpc/client.cpp", "src/crypto/parse.cpp", "src/async/timers.cpp", "sgcl/net/table.h"]
        status, out, err = run(tool, "--root", d, *info_files)
        mine = expected(info_files)
        check("info_only", status == 0 and reported(out) == mine,
              "status %d, missed %s, extra %s" % (status, sorted(mine - reported(out)), sorted(reported(out) - mine)))
        status, out, err = run(tool, "--root", d, "--no-info", *info_files)
        check("no_info", status == 0 and not reported(out), "status %d: %s" % (status, out.strip()[-300:]))
        status, out, err = run(tool, "--root", d, "src/net/tables.cpp")
        mine = expected(["src/net/tables.cpp"])
        check("path", status == 1 and reported(out) == mine,
              "status %d, missed %s, extra %s" % (status, sorted(mine - reported(out)), sorted(reported(out) - mine)))
    finally:
        if not keep:
            shutil.rmtree(d, ignore_errors=True)
    print("%d case(s) failed" % len(failures) if failures else "all cases passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
