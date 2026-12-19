// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint under the path of the library's byte replacements, whose libc calls are the rule's
// own (RULES 5, Bytes): no B1 here.
#pragma once
#include <cstddef>
#include <cstring>

inline void fixture_bytes_helper(char* to, const char* from, size_t n) {
    std::memcpy(to, from, n);  // expect: none: the replacements' own file
}
