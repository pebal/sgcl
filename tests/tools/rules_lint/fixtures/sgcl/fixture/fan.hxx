// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a public function over five levels of helpers,
// each calling the next eight times, for V8 and for V10. Each helper's answer is kept once walked, so the unit makes
// a walk per helper, not one per call site (8^5 at the deepest level; DESIGN 1031, fix round 1).
#pragma once
#include <sgcl/core/core.h>

namespace sgcl::fixture {
    size_t fan_elements(const vector<int>& values);                // expect: V8: read five levels down, walked once each
    size_t fan_bytes(string_view text);                            // expect: V10: read five levels down, walked once each
}
