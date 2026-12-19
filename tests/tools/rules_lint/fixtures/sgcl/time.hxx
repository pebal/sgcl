// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), the umbrella of the module time (sgcl/<m>.h, in
// RULES 4's order after async, io and txt; "Placement"), code I1.
#pragma once
#include "core/fixture_core.hxx"          // expect: none
#include "encoding/fixture_encoding.hxx"  // expect: I1: encoding is higher than time
