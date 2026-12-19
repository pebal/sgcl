// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the aliases.h of a module of the fixture tree, whose
// aliases of std types a public signature may use as it may use those of sgcl/core/aliases.h (RULES 4, Types;
// DESIGN 701, 1015). sgcl/fixture/api.hxx uses them.
#pragma once
#include <complex>

namespace sgcl::fixture {
    template<class T>
    using complex = std::complex<T>;
}
