//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/imap/backend.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/net/imap/backend.h>

#include <mutex>

namespace sgcl::inline v1::net::imap {
    namespace detail {
        struct MemoryState {
            std::mutex m;
            map<string, tracked_ptr<MemUser>> users;
            Watchers watchers;
        };
    }
}
