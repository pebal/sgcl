//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/ip.h>

#include <type_traits>
#include <utility>

// What a test of HTTP code needs (Go's net/http/httptest): a server on a
// port of the loopback in one line (test_server), with TLS on a
// certificate made at its start and HTTP/2 when asked, a client made for
// it, the requests it received; a response written by a handler without
// the network (response_recorder); a request as a server hands one to a
// handler (test_request).
namespace sgcl::inline v1::net::http {
    namespace detail {
        template<class H>
        concept TestHandler = std::is_invocable_v<H&, request, response_writer>;

        struct TestServerState;   // src/net/http/test_state.h (the library's alone)
        struct TestServerAccess;  // the tests' (tests/net/http/sweep_lock.cpp): the state of a server held apart from its handle
    }

    // A server of the program's handler (or routes) on a port of the
    // loopback, started in the constructor and closed by close() or the
    // destructor (Go's httptest.Server). Its URL, a client made for it (no
    // proxy, TLS trusting its certificate, HTTP/2 as it serves), what it
    // received. A guard of its scope: moved, never copied.
    class test_server {
    public:
        struct options {
            // https: a test CA and a leaf it signed (localhost, 127.0.0.1,
            // ::1) made now, the client trusting the CA
            bool tls = false;
            // HTTP/2: by ALPN over TLS, by prior knowledge (h2c) without;
            // HTTP/1.1 is served beside it either way
            bool http2 = false;
            // every request kept for requests(), as it reached its route
            bool keep_requests = false;
        };

        // A server of the one handler (every method and path), a function
        // of (request, response_writer) returning void or async::task<>
        template<detail::TestHandler Handler>
        explicit test_server(Handler handler) {
            http::server s;
            s.route("/", std::move(handler));
            _start(s, options());
        }

        template<detail::TestHandler Handler>
        test_server(Handler handler, const options& o) {
            http::server s;
            s.route("/", std::move(handler));
            _start(s, o);
        }

        // The routes of a server the program made; its fields (timeouts,
        // limits, on_error, http2) as they are, but http2 and h2c, which
        // options decide
        explicit test_server(const http::server& s) {
            _start(s, options());
        }

        test_server(const http::server& s, const options& o) {
            _start(s, o);
        }

        test_server(const test_server&) = delete;
        test_server& operator=(const test_server&) = delete;

        // The moved-from server is closed for nothing: url() empty, close()
        // does nothing
        SGCL_INLINE_HOT test_server(test_server&& other) noexcept
        : _s(std::move(other._s)) {
            other._s = nullptr;
        }

        SGCL_API test_server& operator=(test_server&& other) noexcept;

        // Closed at once (close() without its wait): the listener and the
        // connections closed, every request's stop() stopped
        ~test_server() {
            _close_now();
        }

        // "http://127.0.0.1:port", "https://127.0.0.1:port"; "" for a
        // moved-from server
        SGCL_API string url() const noexcept;

        // The address it listens on
        SGCL_API net::endpoint endpoint() const noexcept;

        // A client for it: no proxy, TLS that trusts the server's CA,
        // HTTP/2 (h2 by ALPN, or h2c) when the server speaks it. The same
        // client each time (a copy shares its pool); its idle connections
        // are closed with the server by close() or the destructor on a
        // thread of the program (a server swept unclosed leaves them: a
        // copy finds them stale at their next use). Any URL may be asked
        // through it
        SGCL_API http::client client() const;

        // The server serving, for its settings: its routes are fixed by the
        // constructor, a route added to it now throws std::logic_error
        SGCL_API http::server server() const;

        // The CA the server's certificate leads to (what client() trusts);
        // nullopt without TLS
        SGCL_API optional<crypto::x509::certificate> certificate() const;

        // The requests received in their order, as they reached their
        // routes (options::keep_requests; none otherwise): their heads, and
        // their bodies as far as the handlers read them
        SGCL_API vector<request> requests() const;

        // The connections of the clients closed now, the server going on
        // (Go's CloseClientConnections): a request in progress sees its
        // connection end
        SGCL_API void close_client_connections() const;

        // Closed: the listener, every connection and the client's idle
        // ones, every request's stop() stopped, and the handlers waited
        // for (Go's Close). A second close, or one of a moved-from server,
        // does nothing. close() blocks the thread (never from a worker); in
        // a task `co_await ts.async_close()`
        SGCL_API void close();

        SGCL_API async::task<> async_close();

    private:
        friend struct detail::TestServerAccess;

        tracked_ptr<detail::TestServerState> _s;

        SGCL_API void _check() const;

        // The server closed now, once: whether this call did it
        SGCL_API bool _close_now() noexcept;

        SGCL_API static async::task<> _co_wait(tracked_ptr<detail::TestServerState> s) noexcept;

        SGCL_API static async::task<> _co_none() noexcept;

        SGCL_API void _start(const http::server& routes, const options& o);
    };

    // A response written by a handler with no network (Go's
    // httptest.ResponseRecorder): writer() is a response_writer whose
    // flushes and end send nothing and keep everything. What the handler
    // wrote is read back: the status, the fields (as the head went at the
    // first flush, or as they stand), the body (flushed and buffered), the
    // trailers, the informational responses, the count of flushes. A
    // handle of one word: a copy is the same recorder.
    class response_recorder {
    public:
        SGCL_API response_recorder() noexcept;

        // The writer to hand to a handler: `handler(req, rec.writer())`, a
        // task's `.wait()` on a thread
        SGCL_INLINE_HOT response_writer writer() const noexcept {
            return detail::WriterAccess::make(_w);
        }

        // The request through the server's middlewares and routes as the
        // server routes it (its path values, a redirect, 404, 405), the
        // handler run to its end, then the middlewares' end of the response
        // (a session's cookie, a log's record); what a handler throws comes
        // out of serve(), after the middlewares' end hook (a session's id
        // zeroed). serve() blocks the thread (never from a worker); in a task `co_await
        // rec.async_serve(s, req)`
        void serve(const http::server& s, const request& r) const {
            async_serve(s, r).wait();
        }

        SGCL_API async::task<> async_serve(const http::server& s, const request& r) const noexcept;

        // The status written, 200 unless set
        SGCL_API int status() const noexcept;

        // The fields as the head went at the first flush, or as the writer
        // holds them when nothing was flushed
        SGCL_API http::headers headers() const noexcept;

        // The header named, "" when there is none
        SGCL_INLINE_HOT string header(string_view name) const noexcept {
            return headers().get(name);
        }

        // Everything written to the body: what the flushes took and what
        // is still buffered
        SGCL_API string body() const;

        // The trailers set
        SGCL_API http::headers trailers() const noexcept;

        // The informational responses sent (send_informational), in order
        SGCL_API vector<pair<int, http::headers>> informational() const noexcept;

        // How many flushes the handler made
        SGCL_API int flushes() const noexcept;

    private:
        tracked_ptr<detail::WriterImpl> _w;

        SGCL_API static async::task<> _co_serve(tracked_ptr<detail::ServerImpl> s, request r, response_writer w);
    };

    // A request as a server hands one to its handler (Go's
    // httptest.NewRequest): the method, the target (a path with its query,
    // "/users?id=7", the host then example.com; or a URL, whose host it is),
    // and the body, read through text(), bytes() and body() as a received
    // one is, with its Content-Length. HTTP/1.1, from 192.0.2.1:1234, a Host
    // field, a stop() never stopped. invalid_argument for a target that
    // does not parse
    SGCL_API request test_request(const string& method, const string& target, string_view body = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::test_server) == 8);
    static_assert(alignof(sgcl::net::http::test_server) == 8);
    static_assert(sizeof(sgcl::net::http::test_server::options) == 3);
    static_assert(alignof(sgcl::net::http::test_server::options) == 1);
    static_assert(sizeof(sgcl::net::http::response_recorder) == 8);
    static_assert(alignof(sgcl::net::http::response_recorder) == 8);
}
#endif
// ABI layout end
