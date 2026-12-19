//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The default view of a type with no describe: an error.
// expect: T has no default view
#include <sgcl/core/mapper.h>

using namespace sgcl;

struct point {
    double x = 0;
};

int main() {
    mapper_view<point> v;
    return int(v.size());
}
