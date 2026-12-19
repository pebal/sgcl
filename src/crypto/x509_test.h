//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed), in its simulation variant
// alone: the tests' count of the reads of the Keychain's trust settings
// made on a run's thread (src/crypto/x509.cpp, DESIGN 1585). The library
// without the simulation compiles none of it
#include <sgcl/core/detail/settings.h>

// Declared in the simulation variant alone: a unit of the library without it
// (SGCL_SIMULATION=0) sees nothing here
#if SGCL_SIMULATION
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::crypto::x509::detail {
    // How many times load_keychain_roots began on the thread of a run of
    // sgcl::sim: a read of the host's anchors and of the trust settings of
    // the account running the program, which a run must never make. Only
    // counted, the read itself left as it is: a test reads the count
    // (tests/sim/machine_reads.cpp), a program nothing
    SGCL_API extern constinit std::atomic<uint64_t> keychain_reads_in_a_run;
}
#endif
