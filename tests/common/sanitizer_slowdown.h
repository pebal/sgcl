//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sanitizer::slowdown: what a wall-clock bound of a test is multiplied by
// under a sanitizer (RULES pitfall 3), which runs the same code
// several times slower: the thread sanitizer about tenfold (each memory
// access checked against the shadow of every thread; the timed tests of
// tests_encoding, 2026-10-13: 9 to 11 times the Debug build), the address
// sanitizer threefold, the undefined behaviour sanitizer twofold.
//
//     EXPECT_LT(seconds, 3.0 * sanitizer::slowdown);
//
// A bound that tells linear from quadratic work proves it in the Release
// and Debug runs; under a sanitizer it only keeps the test from failing on
// the sanitizer's own cost, the run being there for the memory and the
// races of the same code. Where a counter of the work exists (comparisons,
// nodes, allocations), a test counts that instead of timing.
//
// sanitizer::work_factor: what a bound on counted work (the instructions
// retired: linearity::WorkMeter, InstructionCounter, work_of) is multiplied
// by under a sanitizer, whose checks add instructions to the same code. A
// count is no clock, so this is a factor of its own, the instructions under
// the sanitizer over those of the plain build, not slowdown above. Every
// bound on what a meter returns takes it, stated in instructions or in the
// meter's nominal seconds (instructions / 8e9) alike: where the processor
// counts, both are counts; where it does not, work_of and WorkMeter fall
// back to the process's CPU time (or the wall clock), which slowdown
// stretches, and work_factor is at least slowdown for every sanitizer
// (asserted below), so such a bound is only looser there. slowdown is for
// the bounds on a clock alone (a steady_clock interval, a deadline):
//   - the undefined behaviour sanitizer, in the optimized build the stage
//     close runs (-O3, -fsanitize=undefined -fno-sanitize-recover=undefined),
//     where the bounds stated for a Release build run: 1.24 to 3.17 times
//     the Release count over the bounds of tests/io/glob.cpp and
//     tests/net/ssh/config.cpp (Homebrew clang 23, 2026-11-01: glob's 1024
//     literal runs 2.18e9 -> 6.92e9 instructions, 1024 alternatives with a
//     class 2.02e9 -> 6.31e9, 64 x 64 wildcard parts 2.11e10 -> 4.74e10, one
//     class against 32 767 components 8.2e6-9.6e6 -> 1.90e7; ssh's longest
//     pattern 5.75e5 -> 7.12e5; Apple clang 21 in the stage close's run 1.23
//     to 2.89), so 4: the largest, 3.17, with a quarter more for the next
//     compiler's checks (from clang 21 to 23 the literal runs' ratio rose
//     a tenth, 2.89 to 3.17);
//   - the address and thread sanitizers' builds are Debug builds, where the
//     bounds stated for Release skip; the bounds that run there hold in a
//     Debug build already and take their slowdown above as the factor
//     (their instruction counts not measured apart; OfficeArrow.
//     ABombIsRefusedBeforeItIsMade prints its count in every build).
//
//     EXPECT_LE(work, 4.2e9 * sanitizer::work_factor);
//
// The sanitizers are told apart here by the compiler's own macros, as
// sgcl/core/detail/os.h does for SGCL_TSAN and SGCL_ASAN (clang's
// __has_feature(undefined_behavior_sanitizer) for the undefined behaviour
// sanitizer, which os.h does not name: no library code depends on it).
#pragma once

namespace sanitizer {
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define SANITIZER_SLOWDOWN_TSAN 1
#elif __has_feature(address_sanitizer)
#define SANITIZER_SLOWDOWN_ASAN 1
#elif __has_feature(undefined_behavior_sanitizer)
#define SANITIZER_SLOWDOWN_UBSAN 1
#endif
#endif
#if !defined(SANITIZER_SLOWDOWN_TSAN) && defined(__SANITIZE_THREAD__)
#define SANITIZER_SLOWDOWN_TSAN 1
#endif
#if !defined(SANITIZER_SLOWDOWN_ASAN) && defined(__SANITIZE_ADDRESS__)
#define SANITIZER_SLOWDOWN_ASAN 1
#endif

#if defined(SANITIZER_SLOWDOWN_TSAN)
    inline constexpr double slowdown = 10;
    inline constexpr double work_factor = 10;
#elif defined(SANITIZER_SLOWDOWN_ASAN)
    inline constexpr double slowdown = 3;
    inline constexpr double work_factor = 3;
#elif defined(SANITIZER_SLOWDOWN_UBSAN)
    inline constexpr double slowdown = 2;
    inline constexpr double work_factor = 4;
#else
    inline constexpr double slowdown = 1;
    inline constexpr double work_factor = 1;
#endif
    static_assert(work_factor >= slowdown, "a bound on a meter's nominal seconds may be CPU time, which slowdown stretches");
}
