//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// {name, member, member} in a view: the second member would write.
// expect: a view has no setters
#include <sgcl/core/mapper.h>

using namespace sgcl;

struct user {
    int id = 0;
};

int main() {
    auto v = mapper_view<user>({{"id", &user::id, &user::id}});
    return int(v.size());
}
