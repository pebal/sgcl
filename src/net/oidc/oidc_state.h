//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/oidc/oidc.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/atomic.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/encoding/json.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/oauth2/oauth2.h>
#include <sgcl/net/oidc/oidc.h>
#include <sgcl/async/mutex.h>

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::net::oidc {
    namespace detail {
        struct ProviderState {
            string issuer;
            encoding::json metadata;
            oauth2::endpoints endpoints;
            string userinfo;
            string jwks_uri;
            // the HTTP client: its settings taken once, when the provider is
            // made (cfg: the credentials, closed by close()), its copy here
            // without credentials (DESIGN 1351, package 1340's form); one
            // discover(issuer) made (own_client) is closed by close(), one
            // the program gave keeps its pool, its idle connections closed
            http::client http;   // rules-lint: ok a copy without credentials (reset when made); the settings (cfg) hold them, zeroed by close()'s close_settings (NetCloseSecrets_Tests.OidcProviderCloseLetsTheHttpCredentialsGo)
            tracked_ptr<http::detail::ClientSettings> cfg;
            bool own_client = false;
            std::atomic<bool> closed = {false};   // close(): a verify and a fetch answer io::errc::closed
            // rules-lint: ok fields of one state on one line: no contended path (one fetch of the keys at a time, under the lock; a verify reads them); padded only on a measured gain (RULES §6)
            async::mutex lock;                   // one fetch of the keys at a time
            sgcl::atomic<tracked_ptr<KeySet>> keys;   // the last set fetched, read without the lock
            // rules-lint: ok as the lock's line: written once per fetch, under the lock
            std::atomic<int64_t> fetched_ms{0};  // when the last fetch was tried; 0: never
        };
    }
}
