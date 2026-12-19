//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <chrono>
#include <cstddef>
#include <cstdint>

// A reverse proxy (Go's net/http/httputil.ReverseProxy) as a handler of
// http::server: the request passed on to a backend through an http::client,
// the response passed back as it comes. The hop-by-hop fields both ways
// (RFC 9110 §7.6.1), X-Forwarded-For/-Host/-Proto, Forwarded (RFC 7239) and
// Via (RFC 9110 §7.6.3) as options, the trailers, 1xx informational
// responses, upgrades (WebSocket) as a pipe of bytes, the backend's errors
// as 502 and its timeouts as 504; several backends balanced, their health
// watched, idempotent requests retried on another.
namespace sgcl::inline v1::net::detail {
    struct RelayActivity;   // src/net/detail/relay.h (the library's alone)
}

namespace sgcl::inline v1::net::http {
    class reverse_proxy;

    namespace detail {

        // The settings of a proxy and its backends, shared by its copies
        struct ProxyState;   // src/net/http/reverse_proxy_state.h (the library's alone)

        class ProxyAccess;

        SGCL_API async::task<> proxy_serve(tracked_ptr<ProxyState> p, request in, response_writer w);
    }

    // A reverse proxy (Go's httputil.ReverseProxy): a handler of
    // http::server that passes each request on to a backend and its
    // response back. A handle of one word: copies share the backends and
    // their counts. The options are read when the proxy is made.
    class reverse_proxy {
    public:
        // How the backend of a request is chosen among several
        enum class balancing : uint8_t {
            round_robin,         // in turn
            least_connections,   // the one with the fewest requests in progress, in turn among equals
            random,              // at random
            consistent_hash,     // the backend of the request's key (options::key) on a ring of the backends: sticky
        };

        // What a request is hashed by under balancing::consistent_hash: the
        // client's address, or the value of a header, a cookie or a
        // parameter of the URL; a request without it goes by round robin
        struct hash_key {
            enum class source : uint8_t { ip, header, cookie, query };

            hash_key::source from = source::ip;
            string name;                            // the header's, the cookie's or the parameter's

            // The client's address (request::remote_endpoint), without its port
            static hash_key ip() noexcept {
                return hash_key();
            }

            // A field's value ("X-User-Id")
            static hash_key header(const string& name) noexcept {
                return hash_key{source::header, name};
            }

            // A cookie's value ("session")
            static hash_key cookie(const string& name) noexcept {
                return hash_key{source::cookie, name};
            }

            // A parameter of the URL's query ("tenant")
            static hash_key query(const string& name) noexcept {
                return hash_key{source::query, name};
            }

            friend bool operator==(const hash_key&, const hash_key&) noexcept = default;
        };

        // A backend and its counts, as backends() gives them
        struct backend {
            string url;
            bool healthy = true;     // passing its health checks, and not skipped after failures
            int64_t active = 0;      // requests in progress
            uint64_t requests = 0;   // requests sent to it
            uint64_t failures = 0;   // sends that failed (no response)
        };

        struct options {
            // The outgoing request changed before it goes: its URL
            // (set_url), its fields, its body; the incoming one beside it.
            // It is made already: the backend's URL with the request's path
            // and query, the fields less the hop-by-hop ones, the
            // X-Forwarded ones, the body as a stream
            function<void(request& out, const request& in)> rewrite;
            // The backend's response before it goes back: its status and
            // fields are in the writer (the hop-by-hop ones gone), to be
            // changed; a body written here replaces the backend's
            function<void(response_writer& w, const response& backend)> modify_response;
            // What the client gets when the backend cannot be reached or
            // fails before its head; 502 Bad Gateway by default, 504
            // Gateway Timeout for a timeout
            function<void(response_writer& w, const request& in, const io::error& e)> error_handler;
            // How the backends are reached: TLS (roots, a client
            // certificate), HTTP/2 (h2 by ALPN, h2c), a proxy, the
            // timeouts (timeout, response_header_timeout: past one 504),
            // the pool. By default no proxy (not the environment's) and 256
            // idle connections a backend
            http::client client = default_client();
            // How often what is buffered is flushed while a body comes:
            // zero, when the buffer fills; less than zero, after every
            // read. A stream of events (text/event-stream) and a body of no
            // length are flushed after every read whatever this says
            duration flush_interval = duration::zero();
            // The block a body is copied in, the bytes buffered before a flush
            size_t buffer_size = 32 * 1024;
            // The incoming Host sent on; by default the backend's
            bool preserve_host = false;
            // X-Forwarded-For (the client's address appended to the list),
            // X-Forwarded-Host and X-Forwarded-Proto (those of the request
            // replaced)
            bool x_forwarded = true;
            // Forwarded (RFC 7239): for=, host=, proto= appended
            bool forwarded = false;
            // Via (RFC 9110 §7.6.3) appended both ways with this name, "1.1
            // name"; empty: none
            string via;
            // Several backends: the policy, and passive health (a backend
            // failing max_fails times in a row is skipped for fail_timeout;
            // zero: never)
            balancing policy = balancing::round_robin;
            // consistent_hash: what a request is hashed by, and the points of
            // each backend on the ring (more spread the keys more evenly)
            hash_key key = hash_key::ip();
            size_t ring_points = 160;
            int max_fails = 3;
            duration fail_timeout = std::chrono::seconds(10);
            // Active health: every health_interval a GET of this path of
            // each backend; a 2xx or 3xx within health_timeout keeps it in
            // the turn. Empty: none
            string health_path;
            duration health_interval = std::chrono::seconds(10);
            duration health_timeout = std::chrono::seconds(5);
            // An idempotent request whose send failed tried again on as many
            // other backends; a body goes again only when it was read whole
            // first: a Content-Length of at most retry_body_bytes
            int retries = 1;
            size_t retry_body_bytes = 64 * 1024;

            // The client the options start with
            SGCL_API static http::client default_client();
        };

        // A proxy to one backend ("http://10.0.0.5:8080", a path joined
        // before the request's: "http://app/api"); invalid_argument for a
        // URL that is not http:// or https://
        explicit reverse_proxy(const string& url)
        : reverse_proxy(vector<string>{url}, options()) {
        }

        reverse_proxy(const string& url, const options& o)
        : reverse_proxy(vector<string>{url}, o) {
        }

        // A proxy balancing several backends; invalid_argument for none
        explicit reverse_proxy(const vector<string>& backends)
        : reverse_proxy(backends, options()) {
        }

        SGCL_API reverse_proxy(const vector<string>& backends, const options& o);

        // A copy shares the backends, their counts and the client's pool.
        // There is no move of its own: a moved-from proxy is the same proxy
        reverse_proxy(const reverse_proxy&) = default;
        reverse_proxy& operator=(const reverse_proxy&) = default;

        // The handler: `server.route("/", proxy)`. A task: it waits for
        // the backend
        SGCL_API async::task<> operator()(request r, response_writer w) const noexcept;

        // The backends with their counts, in the order given
        SGCL_API vector<backend> backends() const;

        // The health checks stopped and the idle connections to the
        // backends closed; requests still go through it
        SGCL_API void close() const;

    private:
        friend class detail::ProxyAccess;

        tracked_ptr<detail::ProxyState> _s;
    };

    namespace detail {
        // A proxy's state for the library's own users of it (forward_proxy)
        class ProxyAccess {
        public:
            SGCL_INLINE_HOT static ProxyState& state(const reverse_proxy& p) noexcept {
                return *p._s;
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::reverse_proxy) == 8);
    static_assert(alignof(sgcl::net::http::reverse_proxy) == 8);
    static_assert(sizeof(sgcl::net::http::reverse_proxy::hash_key) == 16);
    static_assert(alignof(sgcl::net::http::reverse_proxy::hash_key) == 8);
    static_assert(sizeof(sgcl::net::http::reverse_proxy::backend) == 40);
    static_assert(alignof(sgcl::net::http::reverse_proxy::backend) == 8);
    static_assert(sizeof(sgcl::net::http::reverse_proxy::options) == 1080);
    static_assert(alignof(sgcl::net::http::reverse_proxy::options) == 8);
}
#endif
// ABI layout end
