// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint under the path of secure_zero, whose fill stays with libc (DESIGN 639): no B1 here.
#pragma once
#include <cstddef>
#include <cstring>

inline void fixture_secure_zero(char* p, size_t n) {
    std::memset(p, 0, n);  // expect: none: secure_zero
}
