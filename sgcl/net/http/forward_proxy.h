//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/reverse_proxy.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/connection.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/net/ip.h>

#include <chrono>
#include <cstddef>

// A forward proxy as a handler (or a middleware) of http::server: the
// other side of the client's http::proxy. CONNECT opens a tunnel to
// "host:port" (RFC 9110 §9.3.6), a request in absolute form
// ("GET http://example.com/x HTTP/1.1", RFC 9112 §3.2.2) is sent on to its
// URL and its response passed back, as reverse_proxy passes a backend's;
// Proxy-Authorization (Basic) and allow rules decide who may go where:
// allow on the target as the client wrote it (a request in absolute form's
// host as the URL parser reads it), allow_address on each address the proxy
// connects to, a name's after its lookup.
namespace sgcl::inline v1::net::http {
    namespace detail {

        struct ForwardState;   // src/net/http/forward_proxy_state.h (the library's alone)

        SGCL_API async::task<> forward_only(tracked_ptr<ForwardState> s, request r, response_writer w);
    }

    // A forward proxy (Squid's job, Go's goproxy): a client configured
    // with it (http_proxy, curl --proxy, http::client::proxy) reaches any
    // origin through it. A handle of one word: copies share the settings
    // and the tunnels.
    //
    //     net::http::server srv;
    //     srv.use(net::http::forward_proxy({.authenticate = check}));   // the server's own routes stay its own
    //     srv.serve(":3128");
    class forward_proxy {
    public:
        struct options {
            // set: Proxy-Authorization (Basic, RFC 7617) required, else 407
            // with Proxy-Authenticate: Basic realm="<realm>"; empty: every
            // proxy request answered so, unless allow_anonymous.
            // The password is a view of bytes the proxy holds in a
            // crypto::secret_text for the hook's time and zeroes after it
            // (DESIGN 761 Q10, RULES 4 "Text in")
            function<bool(const string& username, string_view password)> authenticate;
            string realm = "proxy";
            // each request's target ("host:port", the scheme's port for an
            // absolute URL without one) as the client wrote it (an absolute
            // URL's host as the URL parser reads it: "127.1" is 127.0.0.1):
            // a name is not looked up; refused: 403; empty: every one
            function<bool(const endpoint& client, const string& target)> allow;
            // each address the proxy connects to (a name's after its lookup,
            // CONNECT's and the absolute form's), before it connects; every
            // address of a target refused: 403; empty: every one. The rule
            // on addresses (no loopback, no private networks) goes here:
            // `allow` cannot see where a name leads. The unspecified address
            // (0.0.0.0, ::), which reaches this machine, is refused before
            // the rule is asked. Not asked of the connections of a dial of
            // the program's, nor of a client with a dial or a proxy of its
            // own; asked of the requests in absolute form (a client without
            // either), they go through a pool of the proxy's own
            function<bool(const endpoint& target)> allow_address;
            // CONNECT's connections out; empty: TCP from here
            function<async::task<expected<net::connection, io::error>>(string target, async::stop_token stop)> dial;
            bool connect = true;                                  // CONNECT tunnels taken; false: 405
            http::client client = default_client();               // absolute-form requests sent on
            duration timeout = std::chrono::seconds(30);          // a tunnel's connection out
            duration idle_timeout = std::chrono::minutes(10);     // a tunnel silent both ways that long, or a write to a side that does not read stalled that long, ended; zero: none
            string via;                                           // Via appended both ways ("1.1 name"); empty: none
            // Without authenticate: false (the default) answers every
            // CONNECT and request in absolute form 407 with the challenge
            // of realm, before allow, allow_address or any connection out;
            // true relays every client's, an open proxy for whoever
            // reaches it. With authenticate set it changes nothing
            bool allow_anonymous = false;

            // The client the options start with: no proxy of its own (not
            // the environment's), 256 idle connections a host
            static http::client default_client() {
                return reverse_proxy::options::default_client();
            }
        };

        forward_proxy()
        : forward_proxy(options()) {
        }

        SGCL_API explicit forward_proxy(const options& o);

        forward_proxy(const forward_proxy&) = default;
        forward_proxy& operator=(const forward_proxy&) = default;

        // The handler: every request is the proxy's, one that is neither a
        // CONNECT nor in absolute form a 400. `srv.not_found(proxy)`
        SGCL_API async::task<> operator()(request r, response_writer w) const noexcept;

        // Around a handler: CONNECT and absolute-form requests taken, the
        // others go to `next`. `srv.use(proxy)` does the same around the
        // server's routing
        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

        // The tunnels open: CONNECT's, and the requests in absolute form
        // an origin upgraded
        SGCL_API size_t tunnels() const noexcept;

        // Every tunnel closed, the idle connections to the origins closed;
        // requests still go through it
        SGCL_API void close() const;

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API static reverse_proxy _relay(const options& o);

        SGCL_API detail::Step _wrap(detail::Step next) const;

        tracked_ptr<detail::ForwardState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::forward_proxy) == 8);
    static_assert(alignof(sgcl::net::http::forward_proxy) == 8);
    static_assert(sizeof(sgcl::net::http::forward_proxy::options) == 1040);
    static_assert(alignof(sgcl::net::http::forward_proxy::options) == 8);
}
#endif
// ABI layout end
