//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/test.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/ip.h>

#include <sgcl/net/http/test.h>
#include <atomic>
#include <mutex>

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct TestServerState {
            http::server server;
            // rules-lint: ok no secret: the test server's own client, made in its constructor with no credentials
            // (NetCloseSecrets_Tests.HttpTestServersClientLetsNoPasswordGo)
            http::client client;
            net::endpoint endpoint;
            string url;
            optional<crypto::x509::certificate> certificate;
            std::mutex lock;
            vector<request> requests;
            async::task<expected<void, io::error>> serving;
            std::atomic<bool> closed = {false};

            // Unclosed, this state dies only in a sweep with its test_server
            // (whose holder became garbage), which then leaves it alone
            // (test_server::_close_now; DESIGN 675): the server is closed
            // here. Its impl lives while it serves (the accept loop holds
            // it) and a dying one serves nothing. The client's pool is left
            // alone: its lock is held while managed memory is made, so a
            // destructor of the sweep never takes it (RULES 3.8, DESIGN
            // 1236). A pool that lives belongs to a copy of client() the
            // program holds, whose idle connections to the closed server
            // are found stale at their next use or closed by its
            // close_idle_connections(); a dying one's go with it
            ~TestServerState() {
                if (closed.load(std::memory_order_relaxed)) {
                    return;
                }
                if (ServerAccess::impl(server).if_alive()) {
                    server.close();
                }
            }
        };
    }
}
