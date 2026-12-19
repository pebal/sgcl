//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/ssh/known_hosts.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <sgcl/net/ssh/known_hosts.h>
#include <mutex>

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        struct KnownHostsState {
            std::mutex m;
            vector<KnownEntry> entries;
            string path;   // the file add() appends to; empty: none
        };
    }
}
