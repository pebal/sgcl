//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <src/net/http/response_writer_state.h>

#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/status.h>
#include <src/net/http/detail/wire.h>
#include <sgcl/net/connection.h>
#include <src/net/detail/limits.h>
#include <src/net/detail/place_table.h>
#include <sgcl/net/ip.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/slog/logger.h>

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>

// What the server of net::http keeps (its routes, its connections, the
// settings a serve() runs with) and what both of its protocols share: the
// dispatch of a request to its handler. server.h serves HTTP/1.1 over it,
// h2/serve.h HTTP/2.
namespace sgcl::inline v1::net::http {
    class server;

    namespace detail {
        // A hook chained after the ones set before it
        SGCL_API void add_before_head(WriterImpl& w, function<void(WriterImpl&)> f);

        SGCL_API void add_after_end(WriterImpl& w, function<void(const WriterImpl&, uint64_t)> f);

        // What a serve() runs with: the server's fields as they were when
        // it was called
        struct ServerSettings {
            duration read_header_timeout;
            duration read_timeout;
            duration write_timeout;
            duration idle_timeout;
            duration body_idle_timeout;
            duration write_idle_timeout;         // the connection's set_write_idle (DESIGN 1246)
            size_t max_header_bytes = 0;
            uint64_t max_body_bytes = 0;
            bool http2 = true;
            bool h2c = false;
            uint32_t max_concurrent_streams = 250;
            function<void(const string&)> on_error;
            optional<slog::logger> access_log;   // a record per exchange, when set (server::access_log)
            function<void(const request&)> observe;   // every request before its route (a test server's record, test.h)
            Step chain;                          // the middlewares of use() around the routing; empty: the routing alone
            optional<net::detail::Admission> connections;   // max_connections of this serve(): a place per connection (made by server::_settings)
            size_t max_connections_per_address = 0;           // zero: none
            // The places of each peer address (max_connections_per_address,
            // DESIGN 1102; the mail servers' table of DESIGN 1044), of this
            // serve() as its max_connections, under addresses_lock: a row
            // per address with a connection holding a place of
            // max_connections, dropped with its last; at most the places of
            // max_connections (a connection either check refuses takes no
            // row), nothing of a peer that left
            std::mutex addresses_lock;
            net::detail::PlaceTable<ip_address> addresses;   // plain: a row lives while its address holds a connection, freed with the last, never left to the sweep (PlaceTable)

            // A place of the address's: false, nothing taken, when it holds
            // max_connections_per_address places already
            bool enter_address(const ip_address& a) {
                std::lock_guard<std::mutex> g(addresses_lock);
                return addresses.enter(a, max_connections_per_address);
            }

            void leave_address(const ip_address& a) noexcept {
                std::lock_guard<std::mutex> g(addresses_lock);
                addresses.leave(a);
            }

            // on_error's own throw is swallowed, as dns's report swallows it:
            // a hook of the log never skips a connection's cleanup (its
            // places, its running mark) nor ends the accept loop
            SGCL_INLINE_HOT void report(const string& what) const {
                if (on_error) {
                    try {
                        on_error(what);
                    } catch (...) {
                    }
                } else {
                    std::cerr << "http: " << what << '\n';
                }
            }
        };

        // The record of one exchange, at info, or at error for a 5xx; every
        // attribute a view of the request and of the response's counts, the
        // remote address written into the line (endpoint::write_text), so
        // that a request adds nothing to the managed heap (DESIGN 283). A
        // request-id field (X-Request-ID) is written when the request has
        // one. `bytes` is the writer's body_bytes() taken before the finish,
        // which gives the body's blocks back
        SGCL_API void log_record(const slog::logger& log, const RequestImpl& req, const WriterImpl& w, uint64_t bytes, std::string_view path,
                               std::string_view proto, time_point start);

        // The end hooks of one exchange (after_end: request_log's record, a
        // session's and an idempotency key's end), out of line: a throw of
        // the program's (request_log's slog handler) told to on_error, the
        // response and the connection going on (DESIGN 1244)
        SGCL_API SGCL_NOINLINE void run_after_end(const ServerSettings& cfg, const RequestImpl& req, const WriterImpl& w, uint64_t bytes);

        // The access log's record and the end hooks, out of line: the same
        SGCL_API SGCL_NOINLINE void log_exchange(const ServerSettings& cfg, const RequestImpl& req, const WriterImpl& w, uint64_t bytes, std::string_view path,
                                                 std::string_view proto, time_point start);

        // The access log's record of one exchange, when the server has one
        // (server::access_log), and the writer's end hooks, when it has any
        SGCL_INLINE_HOT void log_access(const ServerSettings& cfg, const RequestImpl& req, const WriterImpl& w, uint64_t bytes, std::string_view path,
                                        std::string_view proto, time_point start) {
            if (cfg.access_log || w.after_end) {
                log_exchange(cfg, req, w, bytes, path, proto, start);
            }
        }

        // One connection of the server, in its list: the state the loop
        // and shutdown() hand it between with a compare-and-swap
        struct ServerConn;   // src/net/http/detail/server_state_state.h (the library's alone)

        struct ServerImpl;   // src/net/http/detail/server_state_state.h (the library's alone)

        // The server's answer to a request whose body failed with nothing
        // written for it: past the limit 413, its bytes stopped coming 408
        // (body_idle_timeout, read_timeout), anything else 400
        SGCL_INLINE_HOT int body_failure_status(const Body& b) noexcept {
            const int s = b.error_status();
            return s == 413 ? status::content_too_large : s == 408 ? status::request_timeout : status::bad_request;
        }

        SGCL_INLINE_HOT time_point deadline_after(duration d) noexcept {
            return d > duration::zero() ? sgcl::clock::now() + d : time_point();
        }

        SGCL_INLINE_HOT time_point earlier(time_point a, time_point b) noexcept {
            if (a == time_point()) {
                return b;
            }
            if (b == time_point()) {
                return a;
            }
            return a < b ? a : b;
        }

        // A response the server makes itself, before a handler: the status,
        // its reason as the body, and the end of the connection
        // The answer of a refusal and the connection's end; to a HEAD the
        // head alone, its Content-Length the body a GET would have had
        // (RFC 9110 §9.3.2: no content in an answer to HEAD — a client
        // reads none, and bytes after the head would be taken for the
        // next answer)
        inline std::string refusal(int code, std::string_view extra, bool head_request) noexcept {
            std::string body = std::to_string(code) + " " + reason(code) + "\n";
            std::string h = "HTTP/1.1 " + std::to_string(code) + " " + reason(code) + "\r\n";
            h += "Content-Type: text/plain; charset=utf-8\r\n";
            append_date_line(h);
            h += extra;
            h += "Connection: close\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n";
            return head_request ? h : h + body;
        }

        SGCL_INLINE_HOT std::string refusal(int code, std::string_view extra = {}) noexcept {
            return refusal(code, extra, false);
        }

        SGCL_API async::task<> linger(net::connection c) noexcept;

        // The refusal sent, and the connection lingered on: whatever the
        // client was still sending must not reset the connection under it
        SGCL_API async::task<> send_refusal(net::connection c, int code, bool head_request) noexcept;

        inline async::task<> send_refusal(net::connection c, int code) noexcept {
            co_await send_refusal(c, code, false);
        }

        SGCL_API async::task<expected<void, io::error>> send_continue(net::connection c) noexcept;

        enum class Next : uint8_t { again, end, hijacked };

        // A connection ended with a request's body unread: the writing half
        // closed first and the rest read and dropped for a while (half a
        // second, 1 MB at most), so that the client reads the response
        // before the close, which with its bytes still unread would be a
        // reset that loses it (Go's closeWrite and wait)
        SGCL_API async::task<> linger(net::connection c) noexcept;

        // The methods of nearly every request as strings made once, so
        // that a head's method costs no string of its own; another method
        // is made from the head's bytes. Held by a root never destroyed, as
        // the standard streams' files are: a static destructor may still
        // serve a request
        struct MethodNames {
            string get = "GET";
            string head = "HEAD";
            string post = "POST";
            string put = "PUT";
            string del = "DELETE";
            string patch = "PATCH";
            string options = "OPTIONS";
        };

        SGCL_API string method_name(std::string_view m) noexcept;


        // The route of a request found and its handler run, as far as it
        // goes without waiting: a plain handler (or a redirect, a 405, a
        // 404) is done on return, an awaited one's task is given back for
        // the caller to await in its own frame (no frame of this one's). A
        // throw of a plain handler goes to the caller's catch
        SGCL_API optional<async::task<>> dispatch(ServerImpl& s, const tracked_ptr<RequestImpl>& req, request& r, response_writer& writer, std::string_view method,
                                                std::string_view host_text, std::string_view path);

        // The request through the server's middlewares (use()) to its route,
        // or to its route alone when there are none: the host and the path
        // kept on the request for the innermost step, the router's
        SGCL_API optional<async::task<>> run_request(const ServerSettings& cfg, ServerImpl& s, const tracked_ptr<RequestImpl>& req, request& r,
                                                   response_writer& writer, std::string_view method, const string_slice& host, const string_slice& path);

        // A view into the text of `owner` as a slice of it, no copy; a view
        // elsewhere (none of the serve loops gives one) copied into a string
        // of its own: what a request keeps is owned (DESIGN 1002)
        SGCL_INLINE_HOT string_slice slice_in(const string_slice& owner, std::string_view v) {
            const uintptr_t at = reinterpret_cast<uintptr_t>(v.data());
            const uintptr_t from = reinterpret_cast<uintptr_t>(owner.data());
            if (v.empty()) {
                return string_slice();
            }
            if (at >= from && at - from <= owner.size() && v.size() <= owner.size() - (at - from)) {
                return owner.subslice(size_t(at - from), v.size());
            }
            return string(v).as_slice();
        }

        // The innermost step of a chain: the router, on what run_request kept;
        // a request a middleware rewrote (set_url) or made of its own is
        // routed by its URL, and one whose URL does not parse answered 500.
        // dispatch_host and dispatch_path stay the head's: the logs' path
        // and csrf's Host are what the client sent
        SGCL_API Step routing_step(tracked_ptr<ServerImpl> s);

        // The middlewares of use() around the routing, the first the outermost;
        // empty when there are none
        SGCL_API Step compose_chain(const tracked_ptr<ServerImpl>& s);

        // A handler threw: on_error hears of it, a 500 when nothing was
        // sent, and the connection (HTTP/1.1) ends after the response
        SGCL_API void handler_threw(const ServerSettings& cfg, const RequestImpl& req, WriterImpl& w, response_writer& writer, const char* what);
    }

    namespace detail {

        // The 100 Continue a body's first read sends (RFC 9110 §10.1.1),
        // unless the final response's head has gone already (a handler that
        // flushed, then read): a 1xx comes before the final response; after
        // it, the client would take it for the answer to its next request
        SGCL_API async::task<expected<void, io::error>> continue_unless_answered(net::connection c, tracked_ptr<WriterImpl> w) noexcept;

        // One exchange: the head read and checked, the handler run, the
        // response finished and the body drained; whether the connection
        // goes on
        SGCL_API async::task<Next> serve_one(tracked_ptr<ServerImpl> s, tracked_ptr<ServerSettings> cfg, tracked_ptr<ServerConn> node, tracked_ptr<Wire> wire) noexcept;

        // A hijacked connection (a WebSocket, a program's protocol) keeps its
        // place in max_connections, and its address's place
        // (max_connections_per_address) when it holds one, until it is
        // closed, however it is closed (by its handler, by the peer's end
        // through a read, by a close of the server), or let go of and
        // collected: looked at once a second, holding the connection weakly
        // so that it is not kept alive (the connection, the server's TLS
        // state). Go's LimitListener gives the place back at Close the same
        // way
        SGCL_API async::task<> hold_place(weak_ptr<net::detail::ConnImpl> conn, tracked_ptr<ServerSettings> cfg, ip_address peer) noexcept;

        // The exchanges of one linked connection, HTTP/1.1 or HTTP/2, to
        // its end: true when a handler took the connection over (hijacked)
        SGCL_API async::task<bool> serve_exchanges(tracked_ptr<ServerImpl> s, tracked_ptr<ServerSettings> cfg, tracked_ptr<ServerConn> node, net::connection c) noexcept;

        SGCL_API async::task<> serve_connection(tracked_ptr<ServerImpl> s, tracked_ptr<ServerSettings> cfg, net::connection c, ip_address peer) noexcept;
    }

}

