// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint's variants (DESIGN 806): a header that only the branch of SGCL_SIMULATION of
// sim.hxx and src/other/user.cxx include, so no unit of the plain variant names it in its dependency information
// (case 27).
#pragma once
#include <string_view>

namespace sgcl::fixture {
    void simulated_only(std::string_view text);
}
