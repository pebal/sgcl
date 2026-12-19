//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <cstdint>

namespace sgcl::inline v1::io {
    // What a simulated crash takes down (simulated_disk::crash,
    // net::simulated_network::host::crash, sim::machine::crash)
    enum class crash_kind : uint8_t {
        process,   // the program dies, the system stays up: every completed write stays (the page cache is the kernel's)
        power      // the machine loses power: only what was made durable stays, and a seeded part of the rest
    };
}
