//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the tests' hooks in
// sim::explore's waits for its worker processes and in a worker's waits for
// its parent (src/sim/explore.cpp)
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <atomic>

namespace sgcl::inline v1::sim::detail {
    // Called on the explorer's thread right before each of its waits for a
    // worker (0: the write of a line into a full pipe, 1: the read of a
    // replay's answer, 2: the poll over the busy workers), outside the parked
    // call: a test makes there what the wait must not keep
    // (tests/sim/workers_program.cpp). Null in a program
    SGCL_API extern constinit std::atomic<void (*)(int)> explore_wait_test_hook;

    // Called in a worker process, on its thread, right before each wait for
    // its parent's next line, with the number of seeds it has answered,
    // outside the parked read: a test makes there what the wait must not
    // keep (tests/sim/workers_program.cpp). Null in a program
    SGCL_API extern constinit std::atomic<void (*)(int)> explore_worker_test_hook;
}
