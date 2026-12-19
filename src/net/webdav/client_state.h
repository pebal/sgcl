//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/webdav/client.h, which the programs see declared only (DESIGN 571
// point 2; hidden by hand: the state is nested in the handle's class)
#include <sgcl/core/string.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/webdav/client.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/tracked_ptr.h>
#include <src/crypto/detail/key_gate.h>

#include <string>
#include <cerrno>
#include <ctime>

namespace sgcl::inline v1::net::webdav {
    namespace detail {
        struct DavClientState {
            // plain: a name (the root's URL) (DESIGN 886)
            std::string base;        // the root's URL, without its trailing "/"
            // plain: a name (the root's path) (DESIGN 886)
            std::string base_path;   // its path, for the hrefs of answers
            // the HTTP client: its settings taken once, when the handle is
            // made (cfg: the credentials, closed by close()), its copy here
            // without credentials (DESIGN 1351, package 1340's form); one
            // the handle made (own_client) is closed by close(), one the
            // program gave keeps its pool, its idle connections closed
            http::client http;   // rules-lint: ok a copy without credentials (reset when made); the settings (cfg) hold them, zeroed by close()'s close_settings (NetCloseSecrets_Tests.WebdavClientCloseLetsTheCredentialsGo)
            tracked_ptr<http::detail::ClientSettings> cfg;
            bool own_client = false;
            crypto::secret_text authorization;   // "Basic " + base64(user:password), the credential every request carries, read under a use of the gate

            // The uses of the Basic credential, published per thread: a
            // request's copy of it (dav_send); close() closes it, the
            // credential zeroed at once or by the use beside it (RULES 3.17)
            crypto::detail::ThreadGate gate;

            void wipe() noexcept {
                authorization.clear();
            }
        };

        // The request sent with the settings and the Basic credential the
        // handle took: nothing once close() closed them
        optional<async::task<expected<http::response, io::error>>> dav_send(DavClientState& s, http::request& r);
    }

    struct client::State : detail::DavClientState {
        // the lock token if_token keeps, the If header made of it per
        // request; atomic: if_token may store it while another thread's
        // call reads it (RULES 3.14)
        sgcl::atomic<string> if_token;
    };
}
