// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the information codes P1 (a raw pointer field to
// a managed type, RULES 3.5), R1 (a root field, 3.4) and E1 (an explicit destructor call, 3.7). Each line with an
// "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>

using namespace sgcl;

struct Node {  // expect: P2: raw pointers beside a tracked word, no zeroing destructor
    int id = 0;
    Node* raw = nullptr;  // expect: P1
    tracked_ptr<Node> next;
    root_ptr<Node> keep;  // expect: R1
};

struct Plain {
    int n;
};

struct Unmanaged {
    Plain* plain = nullptr;  // expect: none: a Plain is never made managed
};

void info(Node& n) {
    tracked_ptr<Node> p = make_tracked<Node>();
    n.~Node();  // expect: E1
}
