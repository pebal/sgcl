//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed), in its simulation variant
// alone: the tests' hook in place of the system's keyring behind
// crypto::keyring (src/crypto/keyring.cpp, DESIGN 1592). The library
// without the simulation compiles none of it: a program it links has no
// way to put anything in place of the system's secret store
#include <sgcl/core/detail/settings.h>

// Declared in the simulation variant alone: a unit of the library without it
// (SGCL_SIMULATION=0) sees nothing here
#if SGCL_SIMULATION
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/crypto/error.h>

#include <atomic>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::crypto::keyring::detail {
    // Which of the three calls reached the system's keyring
    enum class PlatformCall : uint8_t {
        Set = 1,
        Get,
        Remove
    };

    // Called in place of the system's keyring by set, get and remove where
    // they would call it, with the call and the names (the secret is not
    // handed over): what it answers is the call's result, errc{} for
    // success (get's secret then empty). A test counts through it the calls
    // that would have reached the host's store, and reaches none
    // (tests/sim/keyring.cpp). Null in a program
    using PlatformTestHook = errc (*)(PlatformCall call, std::string_view service, std::string_view account) noexcept;

    SGCL_API extern constinit std::atomic<PlatformTestHook> platform_test_hook;
}
#endif
