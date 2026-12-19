//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/websocket.h>
#include <sgcl/net/url.h>
#include <src/net/http/client_state.h>

#include <utility>

// The client's side of WebSocket: the opening handshake over the HTTP
// client's dial (download.h includes this at its end, after the client
// of the process's that websocket::connect goes through)
namespace sgcl::inline v1::net::http {
    namespace detail {
        // ws:// and wss:// as the HTTP URL the dial takes (http://,
        // https://); nullopt for another scheme
        SGCL_API optional<net::url> ws_http_url(const string& text) noexcept;

        // A client's opening handshake over the client's dial (its proxy as
        // a tunnel, its TLS with ALPN http/1.1, its dial function), within
        // the handshake's timeout
        SGCL_API async::task<expected<websocket, io::error>> ws_connect(tracked_ptr<ClientSettings> cfg, tracked_ptr<Pool> pool, string url, websocket::options o) noexcept;

        // A client's settings for a WebSocket: ALPN http/1.1 alone
        SGCL_INLINE_HOT tracked_ptr<ClientSettings> ws_settings(tracked_ptr<ClientSettings> cfg) noexcept {
            cfg->http2 = false;
            vector<string> alpn;
            for (auto& p : cfg->tls.alpn) {
                if (p != "h2") {
                    alpn.push_back(p);
                }
            }
            if (alpn.empty()) {
                alpn.push_back(string("http/1.1"));
            }
            cfg->tls.alpn = std::move(alpn);
            return cfg;
        }
    }
}
