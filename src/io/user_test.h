//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the tests' hook in the process's
// account as io reads it (src/io/user.cpp, DESIGN 1585). Defined in the
// simulation's variant alone (sgcl_sim): a program of the library has no such
// hook, and only src/io/user.cpp under SGCL_SIMULATION and tests_sim include
// this header
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <atomic>

namespace sgcl::inline v1::io {
    struct user;
}

namespace sgcl::inline v1::io::detail {
    // When set and it answers true, the account the process runs as, as io
    // reads it off a run's thread: the ids of uid, euid, gid and egid, the
    // user of current_user, lookup_user of that account's name or id and the
    // groups of group_ids() (the account's group alone). A test makes the
    // process another account with it and shows that a run of the same seed
    // answers alike (tests/sim/machine_reads.cpp). Null in a program
    SGCL_API extern constinit std::atomic<bool (*)(user&)> process_account_test_hook;
}
