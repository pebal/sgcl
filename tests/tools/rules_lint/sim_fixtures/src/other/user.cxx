// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint's variants (DESIGN 806): a unit of another module than sgcl/fixture/sim_only.hxx
// that includes it only under SGCL_SIMULATION, so neither its twin's dependency information nor the module of the
// header names its unit of the variant (case 27).
#if SGCL_SIMULATION
#include "../../sgcl/fixture/sim_only.hxx"
#endif
