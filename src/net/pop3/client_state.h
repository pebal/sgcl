//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/pop3/client.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <src/net/pop3/detail/wire.h>

namespace sgcl::inline v1::net::pop3 {
    namespace detail {
        struct Pop3ClientState {
            tracked_ptr<Pop3Wire> wire;
            string server;         // "host:port", for the errors
            string greeting;
            string timestamp;      // APOP's "<...>" of the greeting
            vector<string> caps;
            bool tls = false;
            bool broken = false;
            duration timeout = 30 * second;
        };
    }
}
