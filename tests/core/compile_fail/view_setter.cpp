//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A setter in a view: an error, with the way out.
// expect: a view has no setters
#include <sgcl/core/mapper.h>

using namespace sgcl;

struct user {
    int id = 0;
};

int main() {
    auto v = mapper_view<user>({{"id", [](user& u, int x) { u.id = x; }}});
    return int(v.size());
}
