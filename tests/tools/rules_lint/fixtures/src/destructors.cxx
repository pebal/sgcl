// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): destructors never throw (RULES 3.8), codes D1 and
// D2; bad_alloc is never thrown (RULES 5, Exceptions), X1. Each line with an "expect:" comment says what the lint
// must find on it; a line without one must give nothing.
#include <new>
#include <stdexcept>

struct MayThrow {
    ~MayThrow() noexcept(false) {}  // expect: D1
};

struct Throws {
    bool bad = false;
    ~Throws() {
        if (bad) throw 1;  // expect: D2
    }
};

struct Catches {
    ~Catches() {
        try {
            throw 1;  // expect: none: caught in the destructor
        } catch (...) {
        }
    }
};

struct Lambda {
    ~Lambda() {
        auto f = [] { throw 1; };  // expect: none: the lambda's body, not the destructor's
        (void)f;
    }
};

void refuse() {
    throw std::bad_alloc();  // expect: X1
}

void refuse_length() {
    throw std::bad_array_new_length();  // expect: X1
}

void wrong_argument() {
    throw std::length_error("too long");  // expect: none
}
