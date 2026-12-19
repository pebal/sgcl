//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the tests' hook in what a thread
// outside a run reports to it (src/sim/world.cpp, DESIGN 909)
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <atomic>

namespace sgcl::inline v1::sim::detail {
    // Called on a thread that is not the run's after it read the run's word
    // and before it records its report there (take_frames, take_timer,
    // take_job, take_signals, escape): a test holds the thread there across
    // the run's end (tests/sim/escapes.cpp). Null in a program
    SGCL_API extern constinit std::atomic<void (*)()> foreign_report_test_hook;
}
