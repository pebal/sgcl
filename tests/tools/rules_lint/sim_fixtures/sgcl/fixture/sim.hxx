// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint's variants (tests/tools/rules_lint_test.py, cases 24-28; DESIGN 806): a public
// header with a std type in a public signature (S1) in both variants, one only under SGCL_SIMULATION and one only
// without it. Its unit, src/fixture/sim.cxx, is compiled in both variants.
#pragma once
#include <string_view>

namespace sgcl::fixture {
    void both(std::string_view text);
#if SGCL_SIMULATION
    void simulated(std::string_view text);
#else
    void plain(std::string_view text);
#endif
}

#if SGCL_SIMULATION
#include "sim_only.hxx"
#endif
