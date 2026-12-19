//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// {name, getter, setter}: the reverse of the one order an entry has.
// expect: read-only entries belong to the view
#include <sgcl/core/mapper.h>

using namespace sgcl;

struct user {
    int id = 0;
};

int main() {
    auto m = mapper<user>({{"id", [](const user& u) { return u.id; }, [](user& u, int v) { u.id = v; }}});
    return int(m.size());
}
