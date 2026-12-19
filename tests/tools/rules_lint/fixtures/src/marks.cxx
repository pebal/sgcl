// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): an exception marked in the code, on the line of
// the finding or on a comment line directly above it, and a mark in a branch of #if this platform does not compile
// (that platform's run checks it). Each line with an "expect:" comment says what the lint must find on it
// (CODE/marked: found and covered by the mark); a line without one must give nothing.
#include <cstddef>
#include <cstring>

void marked(char* to, const char* from, size_t n) {
    std::memcpy(to, from, n);  // rules-lint: ok a fixture of a mark on its line. expect: B1/marked
    // rules-lint: ok a fixture of a mark on the comment line above
    std::memmove(to, from, n);  // expect: B1/marked
#if defined(_WIN32)
    std::memset(to, 1, n);  // rules-lint: ok a fixture of a mark in a branch this platform skips. expect: none
#endif
}
