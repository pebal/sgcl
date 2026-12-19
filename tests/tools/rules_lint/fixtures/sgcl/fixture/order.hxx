// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the answers of V8-V10 do not depend on the order
// in which a unit walks its functions (DESIGN 1031, fix round 2). The unit src/order.cxx walks them in the order
// declared here; each answer is the one a walk of that function alone gives. Every chain ends in a helper that only
// reads; it is undecided where the chain is deeper than five calls.
#pragma once
#include <sgcl/core/core.h>

namespace sgcl::fixture {
    // a helper the depth limit cut, reused by a later walk: p0 cuts yy at depth 4, p1 reaches it through x at depth
    // 3, p2 through x at depth 1
    size_t p0(const vector<int>& values);                          // expect: V9: y2 six calls deep, undecided
    size_t p1(const vector<int>& values);                          // expect: V9: y2 six calls deep, undecided
    size_t p2(const vector<int>& values);                          // expect: V8: y2 four calls deep, read
    // a helper walked whole at depth 2 (by r2), then reached at depth 4 (by r0), where a walk is cut
    size_t r2(const vector<int>& values);                          // expect: V8: z2 four calls deep, read
    size_t r0(const vector<int>& values);                          // expect: V9: z2 six calls deep, undecided
    // the bytes walk: as p0, p1, p2 over a chain of spans
    size_t q0(string_view text);                                   // expect: none: six calls deep, left out
    size_t q1(string_view text);                                   // expect: none: six calls deep, left out
    size_t q2(string_view text);                                   // expect: V10: four calls deep, read
}
