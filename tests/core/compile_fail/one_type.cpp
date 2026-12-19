//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// An entry's setter and getter of two types: an error.
// expect: an entry has one type
#include <sgcl/core/mapper.h>

using namespace sgcl;

struct user {
    int id = 0;
    string name;
};

int main() {
    auto m = mapper<user>({{"id", &user::id, &user::name}});
    return int(m.size());
}
