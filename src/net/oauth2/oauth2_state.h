//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/oauth2/oauth2.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/net/oauth2/oauth2.h>
#include <sgcl/net/http/client.h>
#include <sgcl/async/mutex.h>
#include <src/crypto/detail/key_gate.h>

namespace sgcl::inline v1::net::oauth2 {
    namespace detail {
        // The secrets (cfg.client_secret, its client's credentials,
        // current's tokens), read and written under a use of the gate: a
        // refresh copies the config and the token under one, awaits the
        // token endpoint with its copies (zeroed with its frame) and stores
        // the new token under another; a refresh replaces `current`, which
        // zeroes the old tokens at once. close() closes the gate: the
        // secrets zeroed at once or by the use beside it, a token asked
        // for after it answered io::errc::closed (RULES 3.17; DESIGN 1351)
        struct SourceState {
            config cfg;
            oauth2::token current;
            bool credentials = false;          // of client_credentials: a new token rather than a refresh
            async::mutex lock;
            // rules-lint: ok no credentials (reset when made), so nothing for close() to zero (NetCloseSecrets_Tests.TokenSourceCloseLetsTheSecretsGo)
            http::client plain;                // the config's client without its credentials: client() once closed, close()'s idle connections
            crypto::detail::ThreadGate gate;

            void wipe() noexcept {
                cfg.client_secret.clear();
                cfg.http.credentials.reset();
                current.access_token.clear();
                current.refresh_token.clear();
            }
        };
    }
}
