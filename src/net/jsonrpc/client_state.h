//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/jsonrpc/client.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/net/http/client.h>

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::net::jsonrpc {
    namespace detail {
        struct RpcClientState {
            string url;
            // the HTTP client: its settings taken once, when the handle is
            // made (cfg: the credentials, closed by close()), its copy here
            // without credentials (DESIGN 1351, package 1340's form); one
            // the handle made (own_client: client(url)) is closed by close(),
            // one the program gave keeps its pool, its idle connections
            // closed
            http::client http;   // rules-lint: ok a copy without credentials (reset when made); the settings (cfg) hold them, zeroed by close()'s close_settings (NetCloseSecrets_Tests.JsonrpcClientCloseLetsTheHttpCredentialsGo)
            tracked_ptr<http::detail::ClientSettings> cfg;
            bool own_client = false;   // rules-lint: ok fields of one state on one line: no contended path (one increment per call beside a network round trip); padded only on a measured gain (RULES §6)
            std::atomic<int64_t> next_id = {0};
        };
    }
}
