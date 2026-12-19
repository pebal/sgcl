// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint's variants (DESIGN 806): a public header that does not name the macro of the
// simulation, so its unit's twin under SGCL_SIMULATION reads the same and is left out; its finding stands for both.
#pragma once
#include <string_view>

namespace sgcl::fixture {
    void unchanged(std::string_view text);
}
