// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a run-time length given to libc (RULES 5, Bytes),
// code B1, with the exceptions by rule (bytes.h and bytes.cpp, the engine's fills, secure_zero: DESIGN 639), and a
// C++ object copied as bytes (RULES 3.12), B2. Each line with an "expect:" comment says what the lint must find on
// it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <sgcl/core/detail/bytes.h>
#include <cstring>

#include "../sgcl/core/detail/bytes.h"
#include "../sgcl/core/detail/maker.h"
#include "../sgcl/crypto/secure_zero.h"

using namespace sgcl;

struct Trivial {
    int a, b;
};

struct Object {
    string s;
};

void bytes(char* to, const char* from, size_t n, Trivial* t, Object* o, const Object* p) {
    std::memcpy(to, from, n);                    // expect: B1
    std::memmove(to, from, n);                   // expect: B1
    std::memset(to, 0, n);                       // expect: B1
    std::memcpy(to, from, 16);                   // expect: none: a fixed width is an instruction
    std::memset(t, 0, sizeof(Trivial));          // expect: none
    std::memcpy(t, t + 1, sizeof(Trivial));      // expect: none
    std::memcpy(o, p, sizeof(Object));           // expect: B2
    std::memset(o, 0, sizeof(Object));           // expect: B2
    detail::copy_bytes(to, from, n);             // expect: none: the replacement
    detail::copy_bytes(o, p, sizeof(Object));    // expect: B2
    detail::fill_bytes(t, 0, n * sizeof(Trivial));  // expect: none
    fixture_bytes_helper(to, from, n);
    fixture_engine_fill(to, n);
    fixture_engine_copy(to, from, n);
    fixture_secure_zero(to, n);
}
