// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The parts of browse.cpp, out of line in a TU of their own
#include <cstddef>
#include <cstdio>
// Out of line in its own TU: writes "_type<v>._tcp." into out, returns the count
size_t fill(int v, char* out) noexcept {
    return size_t(std::snprintf(out, 64, "_type%d._tcp.", v));
}
#include <string>
#include <string_view>
// Out of line: a value made from a view taken by value (as StringMaker::make)
std::string make_string(std::string_view v) noexcept {
    return std::string(v);
}
