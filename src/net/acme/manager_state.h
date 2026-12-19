//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/acme/manager.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/event.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/acme/client.h>
#include <sgcl/net/acme/key.h>
#include <sgcl/net/tls.h>

#include <sgcl/net/acme/manager.h>
#include <mutex>

#include <atomic>

namespace sgcl::inline v1::net::acme {
    namespace detail {
        struct ManagerState {
            manager::options o;
            vector<string> names;
            std::mutex lock;
            map<string, ManagedCert> certs;
            map<string, string> http_tokens;            // http-01: token -> key authorization
            map<string, optional<tls::identity>> alpn_identities;   // tls-alpn-01: the validator's SNI -> the challenge's identity
            optional<acme::client> acme;                // made on first use (the account's key read or made, the account registered)
            optional<account_key> own_key;              // the account's key the manager made or read from its cache, under lock: closed by close(); a key of the options stays the program's
            optional<async::event> acme_pending;
            optional<io::error> acme_error;
            async::stop_source stop;
            std::atomic<bool> closed = false;
        };

        // The manager's state, for the white-box tests (its own account key
        // read under the lock: tests/crypto/net_acme_secrets_watch.cpp)
        struct ManagerAccess {
            static ManagerState& state(const manager& m) noexcept {
                return *m._s;
            }
        };
    }
}
