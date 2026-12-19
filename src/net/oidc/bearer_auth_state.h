//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/oidc/bearer_auth.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/net/oauth2/oauth2.h>
#include <sgcl/net/oidc/oidc.h>

#include <sgcl/net/oidc/bearer_auth.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <src/crypto/detail/key_gate.h>
#include <mutex>

#include <chrono>
#include <cstdint>

namespace sgcl::inline v1::net::oidc {
    namespace detail {
        struct BearerState {
            // the JWT way: the provider's keys, or a set of the program's
            tracked_ptr<ProviderState> provider;
            optional<crypto::jose::jwk_set> keys;
            string issuer;
            // the introspection way: the config as given, its client secret
            // and its client's credentials read under a use of the gate (each
            // introspection a copy of its own), zeroed by close()
            optional<oauth2::config> introspection;
            duration cache;                    // how long an active answer is kept; zero: none
            std::mutex cache_lock;
            // the answers kept, under the token's keyed digest (introspection_key:
            // HMAC-SHA256 of the token under cache_key, its 32 bytes): no byte of
            // the token is kept (RULES 3.17), and a key from input is never the
            // map's (RULES 5, keys from input); until when (ns), what it was
            map<string, pair<int64_t, tracked_ptr<access_token>>> cached;
            // the key of that digest: 32 random bytes drawn when the state is
            // made (RULES 3.14), read under a use of the gate, zeroed by
            // close() (or, for a middleware never closed, when the state goes)
            crypto::secret_bytes cache_key = crypto::random::secret(32);   // rules-lint: ok zeroed by close(): close_keys' wipe(), cache_key.resize(0) (secret_bytes zeroes what it drops)
            // both
            string audience;
            vector<string> scopes;
            duration leeway = std::chrono::minutes(1);
            bool require_type = true;
            string realm;

            // The uses of the secrets, published per thread: a request's
            // check (bearer_serve); close() closes it, the secrets zeroed
            // and the cache emptied at once or by the use beside it, every
            // request after it refused 401 invalid_token (RULES 3.17; DESIGN
            // 1351)
            crypto::detail::ThreadGate gate;

            void wipe() noexcept {
                if (introspection) {
                    introspection->client_secret.clear();
                    introspection->http.credentials.reset();
                }
                cache_key.resize(0);   // the bytes dropped zeroed
                std::lock_guard<std::mutex> g(cache_lock);
                cached.clear();
            }
        };
    }
}
