// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the unit that reads the fixture tree's public
// header, sgcl/fixture/api.hxx, whose lines say what the lint must find there.
#include "../sgcl/fixture/api.hxx"

namespace {
    struct Key {
        int k;
    };
}

// the instantiation of box_map, with its member templates: no S1 from it
void use_box_map(sgcl::fixture::box_map<Key, int>& m) {
    auto r = m.put(Key{1}, 2);
    m.hint(r.first, Key{3}, 4);
    (void)m.find(Key{1});
}
