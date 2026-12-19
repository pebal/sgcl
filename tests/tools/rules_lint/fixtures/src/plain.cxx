// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the unit that makes the records of
// sgcl/fixture/plain.hxx managed, whose lines say what M1 finds there (RULES 3.2, pitfall 34, DESIGN 873); a node of
// a template instantiated with a std::string (the program's element, none), the two pairs of a cycle through a
// std::unique_ptr in both orders (DESIGN 882) and a record on the stack (none). A line without an "expect:" comment
// must give nothing.
#include "../sgcl/fixture/plain.hxx"

using namespace sgcl;
using namespace sgcl::fixture;

tracked_ptr<WriterState> made() {
    tracked_ptr<WriterState> w = make_tracked<WriterState>();
    w->reader = make_tracked<ReaderState>();
    tracked_ptr<Node<std::string>> node = make_tracked<Node<std::string>>();
    tracked_ptr<CycleHead1> head1 = make_tracked<CycleHead1>();  // pair 1: the head first
    tracked_ptr<CycleTail1> tail1 = make_tracked<CycleTail1>();
    tracked_ptr<CycleTail2> tail2 = make_tracked<CycleTail2>();  // pair 2: the tail first
    tracked_ptr<CycleHead2> head2 = make_tracked<CycleHead2>();
    NeverMade on_stack;
    on_stack.v.push_back(int(node->links.size()));
    return w;
}
