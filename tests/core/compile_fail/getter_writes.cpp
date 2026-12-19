//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A getter where a mapper's entry writes (its second element): an error.
// expect: read-only entries belong to the view
#include <sgcl/core/mapper.h>

using namespace sgcl;

struct user {
    int id = 0;
};

int main() {
    auto m = mapper<user>({{"id", [](const user& u) { return u.id; }}});
    return int(m.size());
}
