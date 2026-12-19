//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A getter of a view with a parameter of auto: a compile-time error.
// expect: a getter's parameter is concrete
#include <sgcl/core/mapper.h>

using namespace sgcl;

struct user {
    int id = 0;
};

int main() {
    auto v = mapper_view<user>({{"id", [](const auto& u) { return u.id; }}});
    return int(v.size());
}
