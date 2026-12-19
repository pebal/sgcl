//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/ssh/agent.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ssh/keys.h>

#include <sgcl/net/ssh/agent.h>
#include <sgcl/net/connection.h>
#include <sgcl/async/mutex.h>
#include <src/net/ssh/detail/wire.h>
#include <string>
#include <string_view>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::ssh {
    namespace detail {

        inline constexpr uint8_t AgentConstrainLifetime = 1;
        inline constexpr uint32_t AgentRsaSha256 = 2;
        inline constexpr uint32_t AgentRsaSha512 = 4;
        inline constexpr uint32_t AgentMaxMessage = 256 * 1024;

        inline io::error agent_error(net::errc code, const string& path, std::string_view what) noexcept {
            return io::error(net::make_error_code(code), "ssh agent", string(std::string(path.as_string_view()) + ": " + std::string(what)));
        }

        // A request sent and its answer read (its type first). The request,
        // which may carry a private key (an add), is held in a buffer zeroed
        // on every end: sent, failed, or a task dropped before it ran
        SGCL_API async::task<expected<Bytes, io::error>> co_agent_call(tracked_ptr<AgentState> s, SecretBuffer request) noexcept;

        // co_agent_simple's work over a request held as a secret
        SGCL_API async::task<expected<void, io::error>> co_agent_simple_wiped(tracked_ptr<AgentState> s, SecretBuffer request, const char* what) noexcept;

        // An IDENTITIES_ANSWER read: the keys of kinds read here, with their
        // comments; false for one that breaks the protocol
        SGCL_API bool read_identities(const uint8_t* p, size_t n, vector<public_key>& out);

        // A SIGN_RESPONSE read: the signature blob; false for anything else
        SGCL_API bool read_sign_response(const uint8_t* p, size_t n, Bytes& sig);

        // A signature by the agent's key of a blob, with an algorithm's
        // flags (RSA: rsa-sha2-256 or -512). The data is lent: read into
        // the request before the first suspension, its owner the awaiting
        // caller's frame (a client's frame, agent::_co_sign's slice)
        SGCL_API async::task<expected<Bytes, io::error>> co_agent_sign(tracked_ptr<AgentState> s, string blob, span<const byte> data, uint32_t flags) noexcept;

        SGCL_API async::task<expected<tracked_ptr<AgentState>, io::error>> co_agent_connect(string path) noexcept;
    }
}

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        struct AgentState {
            net::connection c;
            async::mutex lock;   // one request and its answer at a time
            string path;
        };
    }
}
