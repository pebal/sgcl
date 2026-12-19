//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bounds of txt::transliterator::transform (DESIGN 1013, 1060), read by
// the engine (src/txt/transliterate.cpp) and the tests: one growth bound
// for every transform, the text at most GrowthPerCodePoint times its code
// points and GrowthFloor; the work of a call; the weight of a step through
// the library's string API.
#pragma once

#include <sgcl/core/detail/api.h>

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::txt::detail {
    // The growth bound: 32 times the text and 1 Mi code points. The 16 of
    // DESIGN 615 was a guard against a program's rules that re-feed their
    // output through the cursor, never derived from the built-ins, and
    // refused a valid text: U+FDFA is 18 code points by NFKD, 21 at a step
    // inside Any-Latin (DESIGN 1060)
    inline constexpr long long GrowthPerCodePoint = 32;
    inline constexpr long long GrowthFloor = 1LL << 20;
    // the work of a call: 1 024 units a code point of its text and 1 Mi
    inline constexpr uint64_t TransformWorkPerCodePoint = 1024;
    inline constexpr uint64_t TransformWorkFloor = uint64_t(1) << 20;
    // a step through the library's string API costs 8 a code point of its input
    inline constexpr uint64_t TransformStringStepWeight = 8;
    // The work the process's last transform call spent, in the steps of its
    // bound (all of it where the bound was passed): for the tests, which
    // count the work of a call instead of timing it
    // (tests/txt/transliterate.cpp); the library only writes it
    SGCL_API extern constinit std::atomic<uint64_t> transform_work_spent;

    // The work of the sets of a text of rules (from_rules, one way), in the
    // ranges and strings their operations pass and the code points of the
    // strings a union gathers (copied, then sorted): 64 a code point of the
    // rules and 16 Mi; past it the rules are refused (reason::rules, as the
    // other bounds of a compile). A set referred to (a variable's, a
    // property's) is not walked where a use does not change it ([$v],
    // [:L:]); one combined with others is walked at each such use
    inline constexpr uint64_t RulesSetWorkPerCodePoint = 64;
    inline constexpr uint64_t RulesSetWorkFloor = uint64_t(1) << 24;
    // The work the process's last from_rules spent on sets, both ways
    // together: for the tests; the library only writes it
    SGCL_API extern constinit std::atomic<uint64_t> rules_set_work_spent;
}
