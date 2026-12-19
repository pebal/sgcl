// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a unit that includes sgcl/fixture/escape.hxx and
// holds none of its bodies. Its rows of H3 are undecided (the coroutines' bodies lie in src/escape.cxx); the unit
// that holds the bodies decides them, and the driver's join gives "decided", whatever the order of the methods.
#include "../sgcl/fixture/escape.hxx"

namespace sgcl::fixture {
    int escape_user() {
        depth_handle d;
        chain_handle c;
        return d.size_sync() + c.async_size().wait();
    }
}
