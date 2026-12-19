//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/ssh/config.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/net/ssh/config.h>
#include <unistd.h>

#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        struct ConfigState {
            vector<tracked_ptr<ConfigEntry>> entries;
        };
    }
}
