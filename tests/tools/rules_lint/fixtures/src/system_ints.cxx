// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the body that gives a parameter of
// sgcl/fixture/system_ints.hxx to the system as a descriptor (S9, package 1506). No line here gives a row: S9 stands
// at the public declaration.
#include "../sgcl/fixture/system_ints.hxx"

extern "C" long write(int descriptor, const void* data, unsigned long size);

namespace sgcl::fixture_sysint {
    void file::write_to(int target, const void* data) {
        (void)::write(target, data, 1);
    }
    void file::resize(int size) {
        (void)size;
    }
}
