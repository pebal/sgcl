//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/sasl.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <sgcl/net/sasl.h>
#include <sgcl/crypto/secret.h>
#include <atomic>
#include <memory>

#include <cstdint>
#include <string>

namespace sgcl::inline v1::net::sasl {
    namespace detail {
        struct ScramClientState {
            scram_hash hash = scram_hash::sha256;
            // plain: a name of the exchange (the user, prepared) (DESIGN 886)
            std::string user;           // prepared and escaped
            crypto::secret_text password;   // prepared; zeroed by final() on every way out, by close() and scram_end() when the exchange ends before it (RULES 3.17); a client let go of without either zeroes it when the sweep runs its state's destructor
            std::string authzid;   // plain: a name of the exchange (the authorization id) (DESIGN 886)
            channel_binding binding = channel_binding::none;
            vector<byte> binding_data;
            bool server_plus = false;   // binds none but could: "y"
            std::string nonce;   // plain: a nonce of the exchange (DESIGN 886)
            // plain: the GS2 header, a few names (DESIGN 886)
            std::string gs2;            // the GS2 header
            std::string first_bare;   // plain: the client's first message, one message of the exchange (DESIGN 886)
            vector<byte> server_signature;
            int stage = 0;              // 0 first, 1 final made, 2 verified, 3 failed
            bool bad_name = false;
            bool closed = false;        // close(): final() and verify() answer io::errc::closed
            uint32_t max_iterations = 1000000;
        };

        // Called by scram_end() with the state it has zeroed (tests: the
        // exchange of a client ended before final() leaves no password)
        SGCL_API extern constinit std::atomic<void (*)(const ScramClientState*)> scram_end_test_hook;
    }
}
namespace sgcl::inline v1::net::sasl {
    namespace detail {
        // The user's keys while a server's exchange runs: between first()
        // and the end of final() (or scram_end)
        struct ScramServerKeys {
            crypto::secret_bytes stored;   // StoredKey
            crypto::secret_bytes server;   // ServerKey
        };

        struct ScramServerState {
            scram_hash hash = scram_hash::sha256;
            function<optional<scram_credentials>(const string&)> lookup;
            vector<byte> tls_exporter;          // the channel's data, when there is a channel to bind
            vector<byte> tls_server_end_point;
            bool plus_offered = false;
            // plain: a nonce of the exchange (DESIGN 886)
            std::string nonce;                  // the server's part (tests)
            std::string client_first_bare;   // plain: the client's first message, one message of the exchange (DESIGN 886)
            std::string server_first;   // plain: the server's first message, one message of the exchange (DESIGN 886)
            std::string gs2;   // plain: the GS2 header, a few names (DESIGN 886)
            std::string full_nonce;   // plain: the nonce of both, two nonces (DESIGN 886)
            vector<byte> salt;                  // the user's, or one made of the name for a user not known
            uint32_t iterations = 0;
            // zeroed at the end of the work: the derived keys are dropped (their destructor zeroes) by final(), close() and
            // scram_end() (sasl.cpp; the tests' state hook reads whether they are there)
            // plain: derived keys, secrets: never in managed memory, where
            // their bytes would stay until the slot is reused (RULES 3.17,
            // secret_bytes' page); dropped, zeroed, when the work ends
            std::unique_ptr<ScramServerKeys> keys;
            bool unknown_user = false;
            string user;
            string authzid;
            int stage = 0;                      // 0 first, 1 final, 2 done, 3 failed
            bool closed = false;                // close(): first() and final() answer io::errc::closed
        };

        // Called with the state at the end of each of first(), final() and
        // scram_end() (tests: whether its keys are there)
        SGCL_API extern constinit std::atomic<void (*)(const ScramServerState*)> scram_server_test_hook;
    }
}
