//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ip_set.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/rate_limiter.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/slog/logger.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

// The middlewares of the server that need nothing but the module and slog
// (server::use, or m.wrap(handler) for one route): cors (the Fetch
// standard's CORS protocol), recovery (a handler's exception logged and
// answered), request_log (a record of each exchange through slog) and
// body_limit. The shape they share (detail::Step, handler) is in
// detail/server_state.h; sessions, csrf, rate_limit, the authentications
// and compression have headers of their own.
namespace sgcl::inline v1::net::http {
    namespace detail {
        // What a cors middleware decided once, at its construction: the
        // lists joined as they are sent
        struct CorsState;   // src/net/http/middleware_state.h (the library's alone)

        // A list of a field ("a, b" with OWS) joined into one string
        SGCL_API string join_list(const vector<string>& items, bool lower);

        // Whether every name of a preflight's Access-Control-Request-Headers
        // is allowed: in the list, or a CORS-safelisted request header (Fetch
        // §2.2.2; Content-Type's value is not seen by a preflight, so it is
        // always listed when asked for)
        SGCL_API bool headers_allowed(const CorsState& s, std::string_view asked);

        // The CORS protocol before the handler (Fetch §3.2): a request
        // without Origin is not a CORS request and goes on as it is; a
        // preflight (OPTIONS with Access-Control-Request-Method) is answered
        // here, 204, with the permissions when the origin, the method and the
        // headers are allowed, and with none when not (the browser then
        // refuses the request); an actual request from an allowed origin gets
        // Access-Control-Allow-Origin (the origin echoed, or * for any origin
        // without credentials), -Allow-Credentials and -Expose-Headers.
        // Whether the handler is to run
        SGCL_API bool cors_before(const CorsState& s, const RequestImpl& req, WriterImpl& w);

        // What a recovery middleware keeps
        struct RecoveryState;   // src/net/http/middleware_state.h (the library's alone)

        // A handler's exception caught: logged at error (method, path,
        // error), and answered — by the program's answer, or a 500 of the
        // server's own fields — when nothing has gone yet; a response whose
        // head has gone is broken off, so that no client takes what went for
        // a whole response, and the connection ends after it
        SGCL_API void recovered(const RecoveryState& s, const request& r, response_writer& w, std::string_view what);

        SGCL_API async::task<> recover_task(tracked_ptr<RecoveryState> s, async::task<> t, request r, response_writer w);

        // A key's bucket, when it was last asked, and its place in the list
        // of the buckets by their last use
        struct RateBucket {
            async::rate_limiter limiter;
            int64_t used_ns = 0;
            string key;
            tracked_ptr<RateBucket> older;
            tracked_ptr<RateBucket> newer;

            SGCL_INLINE_HOT RateBucket(double per_second, size_t burst) noexcept
            : limiter(per_second, burst) {
            }
        };

        // What a rate_limit keeps: its rate, how a key is made, the buckets
        // by key (under a mutex: a request takes it once, for its bucket),
        // and the same buckets in a list by their last use, the least
        // recently used first: a bucket dropped (idle, or the oldest when
        // the keys are at max_keys) is the list's first, a step of its own.
        // A request costs the same with the table full as empty, so keys an
        // attacker turns over (IPv6 addresses of a /64, a header's values)
        // make no work that grows with max_keys (DESIGN 540)
        struct RateLimitState;   // src/net/http/middleware_state.h (the library's alone)

        // The record of request_log, once the response has gone: what
        // server::access_log writes
        struct RequestLogState;   // src/net/http/middleware_state.h (the library's alone)
    }

    // Cross-origin requests by the Fetch standard's CORS protocol: a
    // preflight answered (204 with the permissions, or none), an actual
    // request from an allowed origin let read its response
    //
    //     srv.use(net::http::cors({.origins = {"https://app.example"}, .credentials = true}));
    //
    // A handle of one word: copies share the settings
    class cors {
    public:
        struct options {
            vector<string> origins = {string("*")};    // origins allowed as browsers serialize them ("https://a.example:8443"); "*" any but "null"
            function<bool(const string&)> allow_origin;   // a predicate of the program's instead, given the Origin (wins over origins)
            vector<string> methods = {string("GET"), string("HEAD"), string("PUT"), string("PATCH"), string("POST"), string("DELETE")};
            vector<string> headers;                    // request headers allowed; empty: those a preflight asks for
            vector<string> exposed_headers;            // response headers a script may read beyond the safelisted
            bool credentials = false;                  // cookies and Authorization allowed: the origin echoed, never *; needs origins named or allow_origin
            duration max_age = std::chrono::minutes(5);   // how long a browser keeps a preflight's answer; zero: none sent
        };

        // Any origin but "null", the common methods, the headers a
        // preflight asks for, no credentials
        cors()
        : cors(options()) {
        }

        // invalid_argument for credentials with "*" among the origins and no
        // allow_origin: every site could then make requests with the user's
        // cookies and read the answers (the Fetch standard forbids "*" with
        // credentials; echoing each origin would undo that)
        SGCL_API explicit cors(const options& o);

        // The middleware around one handler: `srv.route("/api/", cors.wrap(api))`
        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        tracked_ptr<detail::CorsState> _s;
    };

    // A handler's exception caught: logged through slog at error (method,
    // path, error) and answered 500 (or as the program's answer says) when
    // nothing has gone yet; broken off when its head has
    //
    //     srv.use(net::http::recovery());
    class recovery {
    public:
        struct options {
            optional<slog::logger> log;                // where the record goes; slog's default logger when none
            function<void(const request&, response_writer&, const string& what)> answer;   // the answer; a 500 text/plain by default
        };

        // slog's default logger, a 500
        recovery()
        : recovery(options()) {
        }

        SGCL_API explicit recovery(const options& o);

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        tracked_ptr<detail::RecoveryState> _s;
    };

    // A record of every exchange through slog once its response has gone:
    // `method`, `path`, `proto`, `status`, `bytes` (of the body), `duration`
    // (from the request's first byte), `remote`, `user_agent`, and
    // `request_id` for an X-Request-ID; at info, at error for a 5xx.
    // server::access_log writes the same for the whole server; this one is
    // for a route or a group of them
    class request_log {
    public:
        SGCL_API explicit request_log(const slog::logger& log = slog::default_logger()) noexcept;

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        tracked_ptr<detail::RequestLogState> _s;
    };

    // The body's limit below the server's max_body_bytes, for one route or a
    // group: a Content-Length past it is answered 413 before the handler
    // runs (and the connection closed); a chunked body read past it is the
    // read's error, net::errc::body_too_large, and 413 when the handler
    // wrote nothing, as with the server's own limit. A limit of 0 takes no
    // body: a chunked one is refused before it is read
    //
    //     srv.route("POST /upload", net::http::body_limit(10 << 20).wrap(upload));
    class body_limit {
    public:
        explicit body_limit(uint64_t max_bytes) noexcept
        : _max(max_bytes) {
        }

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        uint64_t _max;
    };

    // Requests per key, a middleware: a token bucket per key
    // (async::rate_limiter, per_second tokens a second, burst at once); a
    // request whose key has no token now is answered 429 Too Many Requests
    // with Retry-After, the seconds until it would have one (RFC 6585 §4).
    // The key is the remote address by default (an IPv6 address by its
    // /64, the prefix one client holds at least; an IPv4-mapped one as its
    // IPv4 address), a field's value
    // (`.header = "X-API-Key"`), or the program's function
    //
    //     srv.route("/api/", net::http::rate_limit(10, 20).wrap(api));
    //
    // A handle of one word: copies share the buckets
    class rate_limit {
    public:
        struct options {
            string header;                             // the key is this field's value ("X-API-Key"); "" (a missing field) is one key
            function<string(const request&)> key;      // or the program's, which wins over header; by default the remote address (an IPv6 one by its /64, an IPv4-mapped one as its IPv4 address)
            duration idle = std::chrono::minutes(10);  // a key's bucket dropped after this long unused (it was full again long before)
            size_t max_keys = 100000;                  // at it the idle buckets dropped, then the least recently used (one step each)
        };

        // invalid_argument for a burst of 0, or a rate that is not a number
        rate_limit(double per_second, size_t burst)
        : rate_limit(per_second, burst, options()) {
        }

        SGCL_API rate_limit(double per_second, size_t burst, const options& o);

        // The buckets kept now
        SGCL_API size_t keys() const;

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        tracked_ptr<detail::RateLimitState> _s;
    };

    namespace detail {
        struct SecurityHeadersState;   // src/net/http/middleware_state.h (the library's alone)

        // Whether the connection a request came over is TLS
        SGCL_API bool request_over_tls(const RequestImpl& in) noexcept;
    }

    // The response headers of a hardened site (helmet's, Go's
    // unrolled/secure): Strict-Transport-Security over TLS (RFC 6797; never
    // over plain HTTP, where it means nothing), Content-Security-Policy,
    // X-Frame-Options, X-Content-Type-Options, Referrer-Policy, the
    // Cross-Origin-*-Policy headers, Permissions-Policy. Set before the
    // handler runs: a handler that sets one of them wins. An empty option
    // sends no header
    //
    //     srv.use(net::http::security_headers());
    //
    // A handle of one word: copies share the settings
    class security_headers {
    public:
        struct options {
            duration hsts_max_age = std::chrono::hours(24 * 365);   // Strict-Transport-Security's max-age; zero: no HSTS
            bool hsts_include_subdomains = true;
            bool hsts_preload = false;                              // the preload list's ask (hstspreload.org's rules are the site's)
            string content_security_policy = "default-src 'self'; base-uri 'self'; frame-ancestors 'none'; object-src 'none'";
            string frame_options = "DENY";                          // X-Frame-Options
            bool content_type_nosniff = true;                       // X-Content-Type-Options: nosniff
            string referrer_policy = "strict-origin-when-cross-origin";
            string cross_origin_opener_policy = "same-origin";
            string cross_origin_embedder_policy;                    // require-corp, credentialless; empty: none (it blocks embeds that do not opt in)
            string cross_origin_resource_policy = "same-origin";
            string permissions_policy;                              // "camera=(), microphone=()"; empty: none
        };

        security_headers()
        : security_headers(options()) {
        }

        SGCL_API explicit security_headers(const options& o);

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        tracked_ptr<detail::SecurityHeadersState> _s;
    };

    namespace detail {
        struct TimeoutState;   // src/net/http/middleware_state.h (the library's alone)

        SGCL_API async::task<> run_signalled(Step next, request r, response_writer w, async::event done);

        // The handler on a writer of its own, within the limit: what it wrote
        // copied to the real one when it ends in time, 503 when it does not
        // (its request's stop then requested, its later writes kept from the
        // client)
        SGCL_API async::task<> timeout_serve(tracked_ptr<TimeoutState> st, request r, response_writer w, Step next);
    }

    // A handler's time bounded (Go's http.TimeoutHandler): one that has not
    // ended within the limit is answered 503 Service Unavailable with the
    // message, and its request's stop() is requested, so that the work it
    // waits on is cancelled. The handler writes into a buffer of its own,
    // copied whole to the response when it ends in time; so it cannot
    // stream (a flush sends nothing) nor hijack, as in Go
    //
    //     srv.route("/report", net::http::timeout(std::chrono::seconds(5)).wrap(report));
    //
    // A handle of one word
    class timeout {
    public:
        SGCL_API explicit timeout(duration limit, const string& message = "Service Unavailable");

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        tracked_ptr<detail::TimeoutState> _s;
    };

    namespace detail {
        struct RealIpState;   // src/net/http/middleware_state.h (the library's alone)

        // An address of a forwarding field: "1.2.3.4", "[2001:db8::1]:4711",
        // "1.2.3.4:80", quoted or not; nullopt for "unknown", an obfuscated
        // name ("_hidden") or anything else
        SGCL_API optional<net::endpoint> forwarded_address(std::string_view v) noexcept;

        // The for= values of Forwarded (RFC 7239), every field's elements in order
        SGCL_API vector<string> forwarded_for(const headers& h);

        SGCL_API vector<string> list_values(const headers& h, std::string_view name);

        // The client of a request that came through trusted proxies: the
        // list read from its right end, the proxies' own addresses passed
        // over, the first one not trusted the client (all trusted: the
        // leftmost); nullopt to leave the address as it is
        SGCL_API optional<net::endpoint> real_client(const RealIpState& s, const RequestImpl& in);
    }

    // The client's address as the trusted proxies in front of the server
    // saw it (nginx's real_ip, chi's RealIP, Express's trust proxy): for a
    // request whose connection comes from a trusted proxy, X-Forwarded-For
    // (or the one field the options name instead: Forwarded's for=, RFC
    // 7239, or a field of one's own) read from its right end, the
    // trusted proxies' own addresses passed over, the first address not
    // trusted becomes request::remote_endpoint() — and so the access log's,
    // a rate limit's key, a handler's. A request from any other address is
    // left as it came: a client cannot claim an address by sending the
    // field itself. Behind a load balancer of the PROXY protocol
    // (proxy_protocol::listen) the connection's address is the client's
    // already; real_ip serves the proxies of HTTP
    //
    //     srv.use(net::http::real_ip(net::ip_set("10.0.0.0/8")));
    //
    // A handle of one word: copies share the settings
    class real_ip {
    public:
        // One field is read, the first the settings name: header, else
        // Forwarded, else X-Forwarded-For; the others are not looked at,
        // even when it is missing
        struct options {
            net::ip_set trusted;           // the proxies whose fields are believed; empty: none (nothing changes)
            bool forwarded = false;        // RFC 7239 Forwarded read instead of X-Forwarded-For (proxies that set it)
            bool x_forwarded_for = true;
            string header;                 // a field of one's own read instead of both ("X-Real-IP", "CF-Connecting-IP"); empty: none
        };

        SGCL_API explicit real_ip(const net::ip_set& trusted);

        SGCL_API explicit real_ip(const options& o);

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        tracked_ptr<detail::RealIpState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::cors) == 8);
    static_assert(alignof(sgcl::net::http::cors) == 8);
    static_assert(sizeof(sgcl::net::http::cors::options) == 144);
    static_assert(alignof(sgcl::net::http::cors::options) == 8);
    static_assert(sizeof(sgcl::net::http::recovery) == 8);
    static_assert(alignof(sgcl::net::http::recovery) == 8);
    static_assert(sizeof(sgcl::net::http::recovery::options) == 48);
    static_assert(alignof(sgcl::net::http::recovery::options) == 8);
    static_assert(sizeof(sgcl::net::http::request_log) == 8);
    static_assert(alignof(sgcl::net::http::request_log) == 8);
    static_assert(sizeof(sgcl::net::http::body_limit) == 8);
    static_assert(alignof(sgcl::net::http::body_limit) == 8);
    static_assert(sizeof(sgcl::net::http::rate_limit) == 8);
    static_assert(alignof(sgcl::net::http::rate_limit) == 8);
    static_assert(sizeof(sgcl::net::http::rate_limit::options) == 56);
    static_assert(alignof(sgcl::net::http::rate_limit::options) == 8);
    static_assert(sizeof(sgcl::net::http::security_headers) == 8);
    static_assert(alignof(sgcl::net::http::security_headers) == 8);
    static_assert(sizeof(sgcl::net::http::security_headers::options) == 80);
    static_assert(alignof(sgcl::net::http::security_headers::options) == 8);
    static_assert(sizeof(sgcl::net::http::timeout) == 8);
    static_assert(alignof(sgcl::net::http::timeout) == 8);
    static_assert(sizeof(sgcl::net::http::real_ip) == 8);
    static_assert(alignof(sgcl::net::http::real_ip) == 8);
    static_assert(sizeof(sgcl::net::http::real_ip::options) == 64);
    static_assert(alignof(sgcl::net::http::real_ip::options) == 8);
}
#endif
// ABI layout end
