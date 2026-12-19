//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The deterministic simulation (sgcl::sim, DESIGN 531, 609): a test build
// only. Its programs link the library's simulation variant, sgcl_sim, which
// gives them SGCL_SIMULATION=1; a program linked with sgcl cannot include it.
#include <sgcl/sim/sim.h>   // IWYU pragma: export (the short form of the module's umbrella)
