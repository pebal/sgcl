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
#include <sgcl/core/family.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/server.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/slog/logger.h>

#include <chrono>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::net::http {
    class server;

    namespace detail {
        struct ServerSettings;   // src/net/http/detail/server_state.h (the library's alone)
        struct ServerImpl;       // src/net/http/detail/server_state_state.h

        // A TLS config's ALPN list as serve_tls() uses it (Go's
        // adjustNextProtos): h2 added at the end when on and absent, or
        // taken out when off; http/1.1 added at the end when absent
        SGCL_API net::tls::config adjusted_alpn(net::tls::config c, bool http2) noexcept;

        // A step of a handler: the request served as far as it goes without
        // waiting, the task of the rest when something waits (nullopt: done).
        // What a middleware wraps and passes the request on to: a plain
        // handler under plain middlewares runs with no frame of theirs
        using Step = function<optional<async::task<>>(request&, response_writer&)>;

        // A route's handler: one of a plain function, a task, or a step (a
        // handler made of middlewares, http::handler's)
        struct Handler {
            function<void(request, response_writer)> plain;
            function<async::task<>(request, response_writer)> awaited;
            Step step;
            bool raw_path = false;   // its route serves a path of empty segments as it came (s3::server's keys "a//b")
        };

        // A middleware of the library's: its private _wrap(Step) reached by
        // server::use and http::handler
        struct MiddlewareAccess {
            template<class M>
            requires requires(const M& m, Step s) { m._wrap(std::move(s)); }
            SGCL_INLINE_HOT static Step wrap(const M& m, Step next) {
                return m._wrap(std::move(next));
            }
        };

        template<class M>
        concept LibraryMiddleware = requires(const M& m, Step s) {
            { MiddlewareAccess::wrap(m, s) } -> std::same_as<Step>;
        };
    }

    // An HTTP/1.1 server with routes (Go's http.Server and ServeMux in
    // one). A handle of one word: copies share the routes and the
    // connections. The fields are read when serve() is called; route(),
    // use() and not_found() come before the first serve of the server or
    // of a copy, and throw std::logic_error after it (DESIGN 1144).
    //
    // A handler is a function of (request, response_writer): returning
    // void, for a handler that never waits (write() only buffers), or
    // async::task<>, for one that reads the body or calls other services.
    // Routes are patterns of Go 1.22 (detail/router.h): "GET /users/{id}",
    // "POST /upload", "/static/", "example.com/", "/{$}". A pattern that
    // conflicts with one already there is invalid_argument.
    //
    // A connection runs as one task: the head read under
    // read_header_timeout (from its first byte; idle_timeout before it),
    // checked by the rules of detail/parser.h, the handler, the response
    // finished, what the handler left of the body read (up to 256 KB,
    // else the connection closed), and the next request. Requests that
    // come pipelined are served in turn. A handler that throws gets a 500
    // (when nothing was sent yet), on_error hears of it, and the connection
    // ends; the server goes on.
    namespace detail {
        struct ServerAccess;
        struct HandlerAccess;

        // A handler of either kind run to its end, as a task
        SGCL_API async::task<> run_handler(Handler h, request r, response_writer w);

        template<class H>
        concept HandlerCallable = std::is_invocable_v<H&, request, response_writer>;

        // A middleware of the program's that filters: true, the request goes on
        template<class M>
        concept MiddlewareFilter = requires(M& m, request& r, response_writer& w) {
            { m(r, w) } -> std::convertible_to<bool>;
        };
    }

    // A handler of either kind, type-erased: a plain function of (request,
    // response_writer) or one that returns async::task<>, or what a
    // middleware's wrap() made of one. What server::route takes as it takes
    // the callable itself, and what a middleware passes a request on to:
    //
    //     net::http::handler api = [](net::http::request, net::http::response_writer w) { w.write("hi"); };
    //     srv.route("/api/", net::http::cors().wrap(api));
    //
    // A value: a copy calls the same function
    class handler {
    public:
        // Every request answered 404
        handler() noexcept = default;

        template<class H>
        requires(!std::is_same_v<std::decay_t<H>, handler> && detail::HandlerCallable<std::decay_t<H>>)
        handler(H h) {
            using R = std::invoke_result_t<std::decay_t<H>&, request, response_writer>;
            if constexpr (std::is_void_v<R>) {
                _h.plain = function<void(request, response_writer)>(std::move(h));
            } else {
                static_assert(std::is_same_v<R, async::task<>>, "a handler returns void or async::task<>");
                _h.awaited = function<async::task<>(request, response_writer)>(std::move(h));
            }
        }

        class call;

        // The request served when the call is awaited, `co_await next(req,
        // w)` in a middleware of the program's: a plain handler (and every
        // plain middleware before it) run then without suspending, one that
        // waits awaited in the awaiting task's frame, with no frame of its
        // own. What the handler throws comes out of the co_await. A call
        // never awaited runs nothing; one that must outlive its expression
        // is task() made of it
        call operator()(request req, response_writer w) const noexcept;

        // The request served as a task (a frame of its own; for a handler
        // started and kept, or one given to async::spawn)
        SGCL_API async::task<> task(request req, response_writer w) const;

    private:
        friend struct detail::HandlerAccess;
        detail::Handler _h;
    };

    // What handler::operator() gives: an awaitable, run when awaited
    class handler::call {
    public:
        SGCL_INLINE_HOT bool await_ready() {
            const detail::Handler& h = *_h;
            optional<async::task<>> t;
            if (h.step) {
                t = h.step(_r, _w);
            } else if (h.plain) {
                h.plain(_r, _w);
            } else if (h.awaited) {
                t = h.awaited(_r, _w);
            } else {
                _w.error(status::not_found);
            }
            if (!t) {
                return true;
            }
            _t.emplace(std::move(*t));
            _a.emplace(_t->operator co_await());
            return _a->await_ready();
        }

        template<class P>
        SGCL_INLINE_HOT std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) {   // the task's own: it may start by a transfer (async/coroutine.h: task::awaiter)
            return _a->await_suspend(h);
        }

        SGCL_INLINE_HOT void await_resume() {
            if (_a) {
                _a->await_resume();
            }
        }

    private:
        friend class handler;

        SGCL_INLINE_HOT call(const detail::Handler* h, request r, response_writer w) noexcept
        : _h(h), _r(std::move(r)), _w(std::move(w)) {
        }

        const detail::Handler* _h;
        request _r;
        response_writer _w;
        optional<async::task<>> _t;
        optional<async::task<>::awaiter> _a;
    };

    SGCL_INLINE_HOT handler::call handler::operator()(request req, response_writer w) const noexcept {
        return call(&_h, std::move(req), std::move(w));
    }

    namespace detail {
        struct HandlerAccess {
            SGCL_INLINE_HOT static const Handler& inner(const handler& h) noexcept {
                return h._h;
            }

            // The handler as a step: its own, or one made of its function
            SGCL_API static Step step(const handler& h);

            SGCL_INLINE_HOT static handler make(Step s) {
                handler out;
                out._h.step = std::move(s);
                return out;
            }

            // A middleware's handler around next: what next's route keeps (its raw path) kept too
            SGCL_INLINE_HOT static handler make(Step s, const handler& next) {
                handler out;
                out._h.step = std::move(s);
                out._h.raw_path = next._h.raw_path;
                return out;
            }

            // A handler whose route takes a path of empty segments as it came,
            // without the redirect to the path without them (s3::server: a
            // key "a//b" or "/a" is "/bucket/a//b", "/bucket//a")
            SGCL_INLINE_HOT static void keep_raw_path(handler& h) noexcept {
                h._h.raw_path = true;
            }
        };
    }

    class server
    : public net::mixin::server<server> {
    public:
        using families = sgcl::families<net::family::server>;

        SGCL_API server() noexcept;

        // A copy shares the routes and the connections and copies the
        // settings. There is no move of its own: a moved-from server is
        // the same server, its on_error and access log kept
        server(const server&) = default;
        server& operator=(const server&) = default;

        template<class Handler>
        server& route(string_view pattern, Handler handler) {
            _add_route(pattern, _handler(std::move(handler)));
            return *this;
        }

        // A middleware around every request: around the routing, so that a
        // request of no route (404, 405, the router's redirects) goes
        // through it too, as Go's cors(mux); the first given the outermost.
        // A middleware of the library (cors, recovery, request_log,
        // body_limit, rate_limit, sessions, csrf, basic_auth, digest_auth,
        // compression), a filter of the program's, `(request,
        // response_writer) -> bool` (true: the request goes on), or an
        // around, `(request, response_writer, const handler& next) ->
        // async::task<>`. Read when serve() is called, as the fields are
        template<class M>
        server& use(M m) {
            function<detail::Step(detail::Step)> wrap;
            if constexpr (detail::LibraryMiddleware<M>) {
                wrap = [m](detail::Step next) {
                    return detail::MiddlewareAccess::wrap(m, std::move(next));
                };
            } else if constexpr (detail::MiddlewareFilter<M>) {
                wrap = [m](detail::Step next) -> detail::Step {
                    return [m, next = std::move(next)](request& r, response_writer& w) mutable -> optional<async::task<>> {
                        if (!m(r, w)) {
                            return nullopt;
                        }
                        return next(r, w);
                    };
                };
            } else {
                static_assert(std::is_same_v<std::invoke_result_t<M&, request, response_writer, const handler&>, async::task<>>,
                              "a middleware is one of the library's, (request, response_writer) -> bool, or "
                              "(request, response_writer, const handler& next) -> async::task<>");
                wrap = [m](detail::Step next) -> detail::Step {
                    return [m, h = detail::HandlerAccess::make(std::move(next))](request& r, response_writer& w) mutable -> optional<async::task<>> {
                        return m(r, w, h);
                    };
                };
            }
            _add_middleware(std::move(wrap));
            return *this;
        }

        // What a request no route matches gets; a 404 text/plain by default
        template<class Handler>
        SGCL_INLINE_HOT server& not_found(Handler handler) {
            _set_not_found(_handler(std::move(handler)));
            return *this;
        }

        // Listens on the address (":8080") and serves until shutdown() or
        // close(): then net::errc::server_closed, as Go's ErrServerClosed.
        // serve() blocks the thread (main's, as Go's ListenAndServe), the
        // connections served on the scheduler; in a task `co_await
        // s.async_serve(":8080")` (serve: mixin::server)
        SGCL_API async::task<expected<void, io::error>> async_serve(const string& address) const noexcept;

        // Listens over TLS on the address with the config and serves (Go's
        // ListenAndServeTLS). The config's ALPN list is completed as Go
        // completes NextProtos: "h2" added when http2 is on and the list
        // has none ("h2" taken out when http2 is off), "http/1.1" added
        // when missing, the protocols already there kept in their order.
        // The server's order is the preference (tls: the first of ours the
        // client offers), so {"http/1.1"} given stays HTTP/1.1 for a client
        // offering both. A listener of the program's own (serve(listener))
        // keeps the ALPN it was made with. (serve_tls: mixin::server)
        SGCL_API async::task<expected<void, io::error>> async_serve_tls(const string& address, const net::tls::config& c) const noexcept;

        // The connections of a listener the program made (serve: mixin::server)
        SGCL_API async::task<expected<void, io::error>> async_serve(const net::listener& l) const;

        // Gracefully: the listeners closed, the idle connections closed,
        // the active ones ending after their current response (which says
        // Connection: close); returns when all of them have. A limit on it
        // is `co_await async::with_timeout(s.async_shutdown(), 10s)`, then
        // close(). (shutdown: mixin::server)
        SGCL_API async::task<> async_shutdown() const noexcept;

        // At once: every listener and connection closed, the reads and
        // writes in progress ended (io::errc::closed), every request's
        // stop() stopped. Throws nothing: a handler the stop wakes where the
        // workers cannot start is queued for their next start (DESIGN 1151)
        SGCL_API void close() const noexcept;

        duration read_header_timeout = std::chrono::seconds(10);   // the whole head, from its first byte (Slowloris); Go's is none
        duration read_timeout = duration::zero();                  // the head and the body; zero: none
        duration write_timeout = duration::zero();                 // the response, from the end of the head
        duration idle_timeout = std::chrono::seconds(120);         // for the next request on a kept connection
        duration body_idle_timeout = std::chrono::seconds(60);     // a read of the body waiting for its next bytes (slow POST; HTTP/2: the stream reset); zero: none. Go has none
        // A write of the connection waiting for the peer to take its next
        // bytes (a client that stops reading): the write fails ETIMEDOUT,
        // the connection ends, on_error is told once. A stall's bound, not
        // the response's: it starts again each time the socket can take
        // more of the write. A client's reads reach the server only as its
        // window opens, in steps its system chooses (measured here up to
        // 51 KB with an 8 KB send buffer, about 260 KB with the default):
        // a client reading less than one step within the bound is cut
        // while it reads. Zero: none. Go has none. Limit: a connection
        // over the pair in memory, the simulated network or an SSH channel
        // (ssh::client::listen) is never cut by it; those wait for the
        // peer and keep write_timeout
        duration write_idle_timeout = std::chrono::seconds(60);
        size_t max_header_bytes = 32 * 1024;                       // past it: 431
        uint64_t max_body_bytes = uint64_t(32) << 20;              // past it: 413; zero: none
        size_t max_connections = 10000;                            // of one serve(), at once: one past them is closed at once; zero: none. Go has none
        function<void(const string&)> on_error;                    // a handler's exception, a field or a file it could not send, an accept's failure; a line on stderr by default
        // HTTP/2 (RFC 9113) for a connection whose TLS agreed on "h2" by
        // ALPN: the listener's tls::config names it (alpn {"h2", "http/1.1"});
        // the same handlers, request::proto() "HTTP/2.0"
        bool http2 = true;
        // HTTP/2 on a plain connection by prior knowledge (h2c): the
        // client's preface recognised by its first bytes, HTTP/1.1 served
        // on the same port as before (tests, a network of one's own)
        bool h2c = false;
        uint32_t max_concurrent_streams = 250;                     // HTTP/2: the streams a client may have open, the handlers of a connection (Go: 250)
        // The connections of one serve() one peer address holds at once
        // (the connection's remote address without its port; an
        // IPv4-mapped one as its IPv4 address; a Unix socket's counts in
        // none): one past them is closed at once, as one past
        // max_connections, checked after it. Zero: none, the default: a
        // server behind a load balancer or a reverse proxy sees every
        // connection from the proxy's address; through a listener of
        // proxy_protocol::listen the address is the client's
        size_t max_connections_per_address = 0;

        // A record of every exchange, when the response is finished, to
        // the logger: `method`, `path`, `proto`, `status`, `bytes` (of the
        // body), `duration` (from the request's first byte), `remote`,
        // `user_agent`, and `request_id` when the request has an
        // X-Request-ID; at info, at error for a 5xx. Nothing managed per
        // request. access_log() alone is the default logger buffered (a
        // batch per worker, DESIGN 283); a logger given is used as it is
        // (options::buffered in it for the batches). Read when serve() is called,
        // as the fields are
        SGCL_INLINE_HOT server& access_log(const slog::logger& log) noexcept {
            _access_log.emplace(log);
            return *this;
        }

        SGCL_INLINE_HOT server& access_log() {
            _access_log.emplace(slog::detail::buffered_copy(slog::default_logger()));
            return *this;
        }

    private:
        friend struct detail::ServerAccess;

        // What route(), use() and not_found() (templates) give the server
        SGCL_API void _add_route(string_view pattern, detail::Handler h);

        SGCL_API void _add_middleware(function<detail::Step(detail::Step)> wrap);

        SGCL_API void _set_not_found(detail::Handler h);

        template<class H>
        static detail::Handler _handler(H h) noexcept(std::is_nothrow_move_constructible_v<H>) {
            if constexpr (std::is_same_v<std::decay_t<H>, handler>) {
                return detail::HandlerAccess::inner(h);
            } else {
                detail::Handler out;
                using R = std::invoke_result_t<H&, request, response_writer>;
                if constexpr (std::is_void_v<R>) {
                    out.plain = function<void(request, response_writer)>(std::move(h));
                } else {
                    static_assert(std::is_same_v<R, async::task<>>, "a handler returns void or async::task<>");
                    out.awaited = function<async::task<>(request, response_writer)>(std::move(h));
                }
                return out;
            }
        }

        SGCL_API tracked_ptr<detail::ServerSettings> _settings() const noexcept;

        tracked_ptr<detail::ServerImpl> _impl;
        optional<slog::logger> _access_log;

        SGCL_API static async::task<expected<void, io::error>> _co_serve(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, net::listener l) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_tls(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, string address,
                                                                    net::tls::config c) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_address(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, string address) noexcept;

        SGCL_API static async::task<> _co_shutdown(tracked_ptr<detail::ServerImpl> impl) noexcept;
    };

    namespace detail {
        // What the library's own users of a server reach (test.h: a test
        // server's record of the requests, a recorder's routing)
        struct ServerAccess {
            SGCL_INLINE_HOT static const tracked_ptr<ServerImpl>& impl(const server& s) noexcept {
                return s._impl;
            }

            template<class H>
            SGCL_INLINE_HOT static Handler handler(H h) {
                return server::_handler(std::move(h));
            }

            // serve(listener) with every request handed to `observe` before
            // its route (a test server's record of the requests)
            SGCL_API static async::task<expected<void, io::error>> serve_observed(const server& s, const net::listener& l, function<void(const request&)> observe);
        };
    }
}

#include <sgcl/net/http/bind.h>   // IWYU pragma: export (request::json<T>, form<T>, query<T> and response_writer::json: one API)
// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::handler) == 104);
    static_assert(alignof(sgcl::net::http::handler) == 8);
    static_assert(sizeof(sgcl::net::http::handler::call) == 64);
    static_assert(alignof(sgcl::net::http::handler::call) == 8);
    static_assert(sizeof(sgcl::net::http::server) == 144);
    static_assert(alignof(sgcl::net::http::server) == 8);
}
#endif
// ABI layout end
