// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a public header of the fixture tree: the items of
// package 1084 that read a public declaration — S5 over the pieces a member's slice hands out (subslice, first,
// last), V12 where a copy is counted by its text (the text reading wins over the bytes the copy takes). The bodies of
// V12 lie in src/later.cxx. Each line with an "expect:" comment says what the lint must find on it; a line without
// one must give nothing.
#pragma once
#include <sgcl/core/core.h>
#include <sgcl/core/vector.h>

#include <cstddef>

namespace sgcl::fixture {
    // ---- S5: the pieces of a member's slice ------------------------------------------------------------------------
    struct later_names {
        vector<string> items;
        vector<int> numbers;
        slice<const string> head() const {
            return items.as_slice().first(2);   // expect: S5: first() of a vector<string> member's slice
        }
        slice<const string> middle() const {
            return slice<const string>(items).subslice(1, 1);   // expect: S5: subslice() of the conversion
        }
        slice<const string> tail() const {
            slice<const string> all = items.as_slice();
            return all.last(1);   // expect: S5: last() of a local made from the member
        }
        slice<const int> few() const {
            return numbers.as_slice().first(1);
        }
    };

    // ---- V12: a copy counted by its text ---------------------------------------------------------------------------
    void later_copy(char* to, const char* p);         // expect: V12: copy_bytes counted by strlen: text
    void later_cast_copy(byte* to, const char* p);    // expect: V12: a cast to bytes in a copy counted by char_traits::length
    void later_local_count(char* to, const char* p);  // expect: V12: the count through a local
    void later_view_count(char* to, const char* p);   // expect: V12: the size() of a string_view made from it
    void later_raw_copy(char* to, const char* p, int k);   // a copy counted by another number: bytes
}
