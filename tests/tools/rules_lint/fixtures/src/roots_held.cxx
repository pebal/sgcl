// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): R1 (information, RULES 3.4) beyond a root field
// (package 1506): a root an element of a std container or holder keeps, a member of such an element, and a root in
// static or thread_local storage, directly or in what the variable holds, the row's detail telling a registry (a
// growing container) from a process-lifetime root. Each line with an "expect:" comment says what the lint must find
// on it; a line without one must give nothing.
#include <sgcl/core/core.h>

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <vector>

namespace sgcl::fixture_roots {
    struct Node {
        int id = 0;
    };
    struct Entry {
        root_ptr<Node> keep;  // expect: R1: a field, as before
        int n = 0;
    };
    struct Plain {
        int n = 0;
    };
    struct Registry {
        std::vector<root_ptr<Node>> roots;                     // expect: R1: an element of a std container
        std::map<int, Entry> entries;                          // expect: R1: a member of an element
        std::array<root_ptr<Node>, 2> two;                     // expect: R1: a fixed holder of std
        std::optional<std::tuple<int, root_ptr<Node>>> maybe;  // expect: R1: a tuple's pack inside an optional
        std::unique_ptr<Entry> owned;                          // expect: none: a std::unique_ptr's record is not opened
        std::vector<Plain> plain;                              // expect: none: no root in the element
        std::vector<int> ints;                                 // expect: none
    };

    root_ptr<Node> process_root;                // expect: R1: a process-lifetime root
    thread_local root_ptr<Node> thread_root;    // expect: R1: a root for the thread's life
    std::vector<root_ptr<Node>> registry;       // expect: R1: a registry, a growing container
    Entry fixed_entry;                          // expect: R1: a root in a record a variable holds by value
    std::array<Plain, 2> plain_pair;            // expect: none
    int plain_count = 0;                        // expect: none

    int once() {
        static root_ptr<Node> kept;  // expect: R1: a static local
        return kept ? 1 : 0;
    }
}
