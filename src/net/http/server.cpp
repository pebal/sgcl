//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/server.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/url.h>
#include <src/net/http/detail/h2/frame.h>
#include <src/net/http/detail/parser.h>
#include <src/net/http/detail/server_state.h>
#include <src/net/http/detail/wire.h>

#include <sgcl/net/http/server.h>
#include <sgcl/async/wait_group.h>
#include <src/net/http/detail/router.h>
#include <src/net/http/detail/h2/serve.h>
#include <src/net/connection_state.h>
#include <src/net/detail/url_text.h>
#include <src/net/http/detail/server_state_state.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>
#include <atomic>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <string>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        constinit std::atomic<void (*)()> server_close_test_hook = {nullptr};
        constinit std::atomic<void (*)()> server_link_test_hook = {nullptr};

        async::task<expected<void, io::error>> continue_unless_answered(net::connection c, tracked_ptr<WriterImpl> w) noexcept {
            if (w->head_sent) {
                co_return expected<void, io::error>();
            }
            co_return co_await send_continue(c);
        }

        // A response cut by write_idle_timeout: on_error told with its
        // request, a target of the absolute form (a URL, maybe with user
        // information) through url_in_message (RULES 4 "Errors"), one of
        // the origin form (a path, "*", which hold none) as it came
        SGCL_NOINLINE void report_response_cut(const ServerSettings& cfg, const RequestImpl& req, const io::error& e) {
            const std::string_view t = req.target.as_string_view();
            const string target = !t.empty() && t[0] != '/' && t != "*" ? net::detail::url_in_message(string(req.target)) : string(req.target);
            cfg.report(string::concat("a response to ", req.method.as_string_view(), " ", target.as_string_view(), " cut by write_idle_timeout: ",
                                      e.message().as_string_view()));
        }

        async::task<Next> serve_one(tracked_ptr<ServerImpl> s, tracked_ptr<ServerSettings> cfg, tracked_ptr<ServerConn> node, tracked_ptr<Wire> wire) noexcept {
            auto& c = node->c;
            auto start = sgcl::clock::now();
            auto read_limit = cfg->read_timeout > duration::zero() ? start + cfg->read_timeout : time_point();
            c.set_read_deadline(earlier(cfg->read_header_timeout > duration::zero() ? start + cfg->read_header_timeout : time_point(), read_limit));
            auto head = co_await wire->read_head(cfg->max_header_bytes);
            if (!head) {
                if (head.error().code() == net::errc::header_too_large) {
                    co_await send_refusal(c, 431);
                }
                co_return Next::end;
            }
            if (!*head) {
                co_return Next::end;
            }
            tracked_ptr req = make_tracked<RequestImpl>();
            req->received = start;   // the clock read before the head: no second read (the head is read at once after its bytes came)
            req->head = **head;
            RequestLine line;
            BodyFraming framing;
            int refused = check_request_head(req->head, line, req->fields, framing);
            auto host = HeadersAccess::find(req->fields, "host");
            if (refused) {
                // the method is known when the request line was read (a
                // refusal for the framing or Host): a HEAD gets no body
                bool head_request = line.method_size == 4 && req->head.as_string_view().substr(line.method_at, 4) == "HEAD";
                co_await send_refusal(c, refused, head_request);
                co_return Next::end;
            }
            req->method = method_name(req->head.as_string_view().substr(line.method_at, line.method_size));
            req->target = req->head.as_slice(line.target_at, line.target_size);
            req->minor = line.minor;
            std::string_view method = req->method.as_string_view();
            std::string_view target = req->target.as_string_view();
            std::string_view host_text = host ? *host : std::string_view();
            if (host && !host->empty()) {   // a slice of the head, for the url made later
                // an empty value is an empty piece, no place in the head
                // (DESIGN 1025): no offset of it is taken, and the request
                // is as one without Host (DESIGN 1107 F4)
                req->host = req->head.as_slice(size_t(host->data() - req->head.data()), host->size());
            }
            string route_path;   // the full parse's path, when the fast one refused
            string target_host;  // absolute-form: the target's authority, the request's host
            std::string_view path;
            if (auto fast = net::detail::origin_form_path(host_text.empty() ? std::string_view("localhost") : host_text, target)) {
                path = *fast;   // the url itself made only if the handler asks (RequestImpl::url_of)
                req->url_later = true;
            } else if (target.front() == '/') {
                if (auto u = net::url::parse(string("http://" + (host_text.empty() ? std::string("localhost") : std::string(host_text)) + std::string(target)))) {
                    req->url = std::move(*u);
                }
            } else if (target == "*" || method == "CONNECT") {
                if (auto u = net::url::parse(string("http://" + (method == "CONNECT" ? std::string(target) : (host_text.empty() ? std::string("localhost") : std::string(host_text))) + "/"))) {
                    req->url = std::move(*u);
                }
            } else {
                // absolute-form (RFC 9112 §3.2.2): the target's authority is
                // the request's host, the Host field ignored, for the routes
                // as for the request's URL (Go: r.Host = r.URL.Host); a host
                // the router and url() disagree on could pass a check of one
                // and be served by the other's handler. A target of another
                // scheme, or of no host, is refused (400: RFC 9110 §4.2.1)
                if (auto u = net::url::parse(string(req->target)); u && (u->scheme() == "http" || u->scheme() == "https") && !u->host().empty()) {
                    req->url = std::move(*u);
                    target_host = req->url->host();
                    req->host = target_host.as_slice();
                    host_text = req->host.empty() ? std::string_view() : req->host.as_string_view();
                }
            }
            if (!req->url_later) {
                if (!req->url) {
                    co_await send_refusal(c, 400, method == "HEAD");
                    co_return Next::end;
                }
                route_path = req->url->path();
                path = route_path.as_string_view();
            }
            bool expect_continue = false;
            if (auto expect = HeadersAccess::find(req->fields, "expect")) {
                if (iequal(trim_ows(*expect), "100-continue")) {
                    // in an HTTP/1.0 request ignored (RFC 9110 §10.1.1: such
                    // a client cannot read a 100; it sends its body at once)
                    expect_continue = line.minor == 1;
                } else {
                    co_await send_refusal(c, 417, method == "HEAD");
                    co_return Next::end;
                }
            }
            if (framing.kind == Framing::length) {
                req->content_length.emplace(framing.length);
                if (cfg->max_body_bytes && framing.length > cfg->max_body_bytes) {
                    co_await send_refusal(c, 413, method == "HEAD");
                    co_return Next::end;
                }
            } else if (framing.kind == Framing::none) {
                if (HeadersAccess::count(req->fields, "content-length")) {
                    req->content_length.emplace(0);
                }
            }
            c.set_read_deadline(read_limit);
            c.set_write_deadline(cfg->write_timeout > duration::zero() ? sgcl::clock::now() + cfg->write_timeout : time_point());

            tracked_ptr w = make_tracked<WriterImpl>();
            w->wire = wire;
            w->request = req;
            w->head_request = method == "HEAD";
            w->request_minor = line.minor;
            if (line.minor == 1) {
                w->close_after = HeadersAccess::has_token(req->fields, "connection", "close");
            } else {
                w->keep_alive_asked = HeadersAccess::has_token(req->fields, "connection", "keep-alive");
                w->close_after = !w->keep_alive_asked;
            }
            if (s->shutting_down.load()) {
                w->close_after = true;
            }
            if (framing.kind != Framing::none) {   // a request without a body has no Body: body() hands out an empty stream
                req->body = make_tracked<Body>(wire, framing, cfg->max_body_bytes, false);
                req->body->set_idle(cfg->body_idle_timeout, read_limit);
            }
            if (expect_continue && framing.kind != Framing::none) {
                net::connection conn = c;
                req->body->set_before_first_read([conn, w]() { return continue_unless_answered(conn, w); });
            }
            req->remote = c.remote_endpoint();
            req->conn = c;
            req->stop = node->stop.token();

            auto r = RequestAccess::make(req);
            auto writer = WriterAccess::make(w);
            if (cfg->observe) [[unlikely]] {
                cfg->observe(r);
            }
            try {
                if (auto t = run_request(*cfg, *s, req, r, writer, method, req->host, route_path.empty() ? slice_in(req->target, path) : route_path.as_slice())) {
                    co_await *t;
                }
            } catch (const std::exception& e) {
                handler_threw(*cfg, *req, *w, writer, e.what());
            } catch (...) {
                handler_threw(*cfg, *req, *w, writer, nullptr);
            }
            if (w->hijacked) {
                // the handler's task has ended with the connection taken over
                // (a WebSocket's accept, hijack()): the middlewares' end hook
                // runs with no body sent (0 bytes), so a session's id is
                // zeroed and an idempotency key let go as on every other end;
                // request_log, seeing `hijacked`, writes no record, as the
                // access log writes none (DESIGN 973)
                if (w->after_end) [[unlikely]] {
                    run_after_end(*cfg, *req, *w, 0);
                }
                co_return Next::hijacked;
            }
            // a body read past the limit, or broken, with nothing written
            // for it: the server answers 413 or 400
            auto& body = req->body;
            if (body && body->failed()) {
                w->close_after = true;
                if (!w->head_sent && !w->touched) {
                    writer.error(body_failure_status(*body));
                }
            }
            // what the handler left of the body is read after the response,
            // up to 256 KB (Go's bound); a declared rest past that closes the
            // connection, and the response says so
            constexpr uint64_t DrainBound = 256 * 1024;
            if (body && !body->done() && !body->failed() && framing.kind == Framing::length && framing.length - body->read_total() > DrainBound) {
                w->close_after = true;
            }
            // Expect: 100-continue and the 100 never sent (the handler read
            // nothing of the body): the client may send its body after the
            // final response or not (RFC 9110 §10.1.1), and its next bytes
            // cannot be told from a next request's; the connection ends with
            // the response (Go's closeAfterReply). Draining would have sent
            // the 100 after the final response and waited for a body that
            // may never come
            if (body && body->continue_pending() && !body->done() && !body->failed()) {
                w->close_after = true;
            }
            if (s->shutting_down.load()) {
                w->close_after = true;
            }
            // fields that cannot be written (a value of a user's with CR or
            // LF would split the response): the handler's mistake, answered
            // as a throw is, with a 500 of the server's own fields, and the
            // connection ends. The error a flush of the handler's gave back
            // is dropped with them: nothing of that head was sent
            if (!w->head_sent && !w->hijacked) {
                if (auto e = invalid_field(w->fields)) {
                    cfg->report(string("a handler of ") + req->method + " " + string(req->target) + " wrote " + *e);
                    w->close_after = true;
                    w->failed.reset();
                    w->fields = http::headers();
                    writer.error(status::internal_server_error);
                } else if (w->failed) {
                    // a file of the body that could not be read (write(file)),
                    // nothing sent yet: answered as a field that cannot be
                    cfg->report(string("a handler of ") + req->method + " " + string(req->target) + " wrote a file that failed: " + w->failed->message());
                    w->close_after = true;
                    w->failed.reset();
                    w->fields = http::headers();
                    writer.error(status::internal_server_error);
                }
            }
            const uint64_t body_bytes = w->body_bytes();   // before the finish gives the blocks back
            expected<void, io::error> sent;
            if (auto rest = w->finish_start(sent)) {   // a frame only when the connection would wait
                sent = co_await *rest;
            }
            log_access(*cfg, *req, *w, body_bytes, path, line.minor == 1 ? std::string_view("HTTP/1.1") : std::string_view("HTTP/1.0"), start);   // and the end hooks
            if (!sent) {
                if (net::detail::ConnectionAccess::impl(c).take_write_idle_cut()) [[unlikely]] {
                    // the client took no bytes for write_idle_timeout: the
                    // connection ends here, and on_error hears of it once
                    // with the request (DESIGN 1246)
                    report_response_cut(*cfg, *req, sent.error());
                }
                node->stop.request_stop();
                co_return Next::end;
            }
            bool drained = !body || (body->done() && !body->failed());
            if (body && !body->done() && !body->failed() && !w->close_after) {
                drained = co_await body->discard(DrainBound);
            }
            if (!drained) {
                co_await linger(c);
                co_return Next::end;
            }
            co_return !w->close_after ? Next::again : Next::end;
        }

        // The places a connection held given back: its place in
        // max_connections, and its address's (max_connections_per_address)
        // when it holds one
        void leave_places(ServerSettings& cfg, const ip_address& peer) {
            if (cfg.connections) {
                cfg.connections->leave();
            }
            if (peer.is_valid()) {
                cfg.leave_address(peer);
            }
        }

        // A connection cut by write_idle_timeout outside a response of
        // HTTP/1.1: on_error told with what the server knows, the peer's
        // address and the bound's error
        SGCL_NOINLINE void report_idle_cut(const ServerSettings& cfg, const net::connection& c) {
            const io::error e(error_code(ETIMEDOUT, std::system_category()), "write", "write_idle_timeout");
            cfg.report(string::concat("a connection of ", c.remote_endpoint().to_string().as_string_view(), " cut by write_idle_timeout: ", e.message().as_string_view()));
        }

        async::task<> hold_place(weak_ptr<net::detail::ConnImpl> conn, tracked_ptr<ServerSettings> cfg, ip_address peer) noexcept {
            for (;;) {
                bool open = false;
                {
                    tracked_ptr<net::detail::ConnImpl> c = conn.lock();
                    open = c && !c->is_closed();
                }
                if (!open) {
                    break;
                }
                co_await async::after(std::chrono::seconds(1));
            }
            leave_places(*cfg, peer);
        }

        // peer: the address whose place the connection holds
        // (max_connections_per_address), none (is_valid() false) when it
        // holds none
        async::task<> serve_connection(tracked_ptr<ServerImpl> s, tracked_ptr<ServerSettings> cfg, net::connection c, ip_address peer) noexcept {
            // the write's idle bound (write_idle_timeout) for every write of
            // the connection: the heads and bodies of HTTP/1.1, HTTP/2's
            // frames, a connection taken over (a WebSocket's, hijack());
            // TLS passes it to the socket under it
            net::detail::ConnectionAccess::impl(c).set_write_idle(cfg->write_idle_timeout);
            tracked_ptr node = make_tracked<ServerConn>(c, s->closing.token());
            if (auto hook = server_link_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook();
            }
            if (!s->link(node)) {
                // close() or shutdown() began before this connection was
                // linked, past their collection of the list: closed unserved
                (void)co_await c.async_close();
                leave_places(*cfg, peer);   // its place in max_connections and its address's
                s->running.done();
                co_return;
            }
            // every way the exchanges end comes back here, a hook of the
            // program's that throws (an access log's sink, a middleware's end
            // hook) among them: its exception is held until the connection
            // is closed and its places, its list entry and its running mark
            // are given back, then thrown on to on_unhandled as a task let go
            // of throws. A catch, not a guard whose destructor gives them
            // back: that destructor would run on the sweep's thread too, for
            // a frame found unreachable, and touch a server dying in the same
            // sweep (RULES 3.8)
            bool hijacked = false;
            std::exception_ptr thrown;
            try {
                hijacked = co_await serve_exchanges(s, cfg, node, c);
            } catch (...) {
                thrown = std::current_exception();
            }
            // a hijacked connection is the handler's now; any other ends here.
            // A write it cut by write_idle_timeout that no response told of
            // (HTTP/2's frames, a refusal the server wrote itself) is told
            // here, once (DESIGN 1246); a taken-over connection's writes are
            // the program's, which sees their error itself
            if (!hijacked) {
                if (net::detail::ConnectionAccess::impl(c).take_write_idle_cut()) [[unlikely]] {
                    report_idle_cut(*cfg, c);
                }
                (void)co_await c.async_close();
            }
            s->unlink(node);
            if (hijacked && ((cfg->connections && cfg->connections->limit()) || peer.is_valid())) {
                // its places in max_connections and its address's kept
                // until its close: a long-lived WebSocket counts as any
                // connection
                async::go(hold_place(weak_ptr<net::detail::ConnImpl>(tracked_ptr<net::detail::ConnImpl>(&net::detail::ConnectionAccess::impl(c))), cfg, peer));
            } else {
                leave_places(*cfg, peer);   // its place in max_connections and its address's
            }
            s->running.done();
            if (thrown) {
                std::rethrow_exception(thrown);
            }
        }

        async::task<bool> serve_exchanges(tracked_ptr<ServerImpl> s, tracked_ptr<ServerSettings> cfg, tracked_ptr<ServerConn> node, net::connection c) noexcept {
            tracked_ptr wire = make_tracked<Wire>(c);
            bool hijacked = false;
            // HTTP/2: chosen by ALPN on TLS, or the client's preface first on
            // a plain connection when h2c is on (by prior knowledge, RFC
            // 9113 §3.3); anything else is HTTP/1.1
            bool h2 = false;
            if (cfg->http2) {
                if (auto st = net::tls::state_of(c); st && st->alpn == "h2") {
                    h2 = true;
                }
            }
            bool first = true;
            for (;;) {
                if (h2) {
                    co_await h2::serve(s, cfg, node, wire);
                    break;
                }
                if (wire->buffered() == 0) {
                    wire->trim();   // a large response's or head's room not kept while the connection waits
                    node->state.store(ServerConn::idle);
                    if (s->shutting_down.load()) {
                        break;
                    }
                    c.set_read_deadline(deadline_after(cfg->idle_timeout));
                    expected<size_t, io::error> r = size_t(0);
                    for (;;) {   // wire->fill() in this frame (Wire::try_fill)
                        auto step = wire->try_fill();
                        if (step.done) {
                            r = std::move(step.result);
                            break;
                        }
                        if (step.slow) {
                            r = co_await wire->fill();
                            break;
                        }
                        if (auto ready = co_await step.ready; !ready) {
                            r = fail(ready);
                            break;
                        }
                    }
                    if (!r || *r == 0) {
                        break;
                    }
                    int expected = ServerConn::idle;
                    if (!node->state.compare_exchange_strong(expected, ServerConn::active)) {
                        break;   // shutdown took it while idle
                    }
                } else {
                    node->state.store(ServerConn::active);
                }
                if (first && cfg->h2c && !net::tls::state_of(c)) {
                    // the preface's first bytes decide (a request of HTTP/1.1
                    // never begins "PRI * HTTP/2.0"); the machine reads the rest.
                    // A preface cut short is waited for as a head is, from its
                    // first byte (read_header_timeout), not idle_timeout
                    const std::string_view preface(h2::Preface, h2::PrefaceSize);
                    if (cfg->read_header_timeout > duration::zero()) {
                        c.set_read_deadline(sgcl::clock::now() + cfg->read_header_timeout);
                    }
                    bool cut = false;
                    for (;;) {
                        auto v = wire->view();
                        const size_t k = std::min(v.size(), preface.size());
                        if (v.substr(0, k) != preface.substr(0, k)) {
                            break;
                        }
                        if (k == preface.size()) {
                            h2 = true;
                            break;
                        }
                        auto more = co_await wire->fill();   // a preface cut short: the rest decides
                        if (!more || *more == 0) {
                            cut = true;   // its time out, or the stream's end: nothing more comes
                            break;
                        }
                    }
                    if (cut) {
                        break;
                    }
                    if (h2) {
                        continue;
                    }
                }
                first = false;
                auto next = co_await serve_one(s, cfg, node, wire);
                if (next == Next::hijacked) {
                    hijacked = true;
                    break;
                }
                if (next == Next::end) {
                    break;
                }
            }
            if (!hijacked) {
                wire->let_go_room();   // the connection's work done: a head's or a frame's room past io's block not left to the sweep (DESIGN 1388)
            }
            co_return hijacked;
        }
    }

    server::server() noexcept
    : _impl(make_tracked<detail::ServerImpl>()) {
    }

    // The connections closed first, then the requests' stop: a handler the
    // stop wakes finds its connection closed, and nothing it answers (its
    // finish, a flush) reaches the client; the other order let a woken
    // handler's response out before the loop had closed its connection.
    // A connection accepted and not yet linked when the list is collected
    // is refused by link() (shutting_down is stored before the collection)
    // and closed unserved. A handler that ends on its own while close()
    // runs races the close of its connection, as in Go's Close. The stop's
    // wakes are quiet (async's rule 5): a handler they wake where the
    // workers cannot start is queued for their next start, and nothing is
    // thrown, as the page promises; the closes before it are noexcept
    // (DESIGN 1151: its std::system_error after the walk ended the program
    // through the noexcept closes of acme::test_server and http::test_server)
    void server::close() const noexcept {
        _impl->shutting_down.store(true);
        _impl->closed.store(true);
        _impl->close_listeners();
        for (auto& n : _impl->snapshot()) {
            (void)n->c.close();
        }
        if (auto hook = detail::server_close_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook();
        }
        async::detail::QuietWakes quiet;
        _impl->closing.request_stop();
    }

    namespace {
        // A registration after the first serve began: a mistake of the
        // program's (RULES §4 "Errors"), named by its operation
        [[noreturn]] SGCL_NOINLINE void registered_after_serve(const char* operation) {
            throw std::logic_error(std::string("sgcl::net::http::server::") + operation + ": called after a serve began (routes, middleware and not_found are given before serve)");
        }
    }

    void server::_add_route(string_view pattern, detail::Handler h) {
        std::lock_guard<std::mutex> g(_impl->config_lock);
        if (_impl->serving) {
            registered_after_serve("route");
        }
        size_t i = _impl->routes.add(pattern, h.raw_path);
        if (_impl->handlers.size() <= i) {
            _impl->handlers.resize(i + 1);
        }
        _impl->handlers[i] = std::move(h);
    }

    void server::_add_middleware(function<detail::Step(detail::Step)> wrap) {
        std::lock_guard<std::mutex> g(_impl->config_lock);
        if (_impl->serving) {
            registered_after_serve("use");
        }
        _impl->middleware.push_back(std::move(wrap));
    }

    void server::_set_not_found(detail::Handler h) {
        std::lock_guard<std::mutex> g(_impl->config_lock);
        if (_impl->serving) {
            registered_after_serve("not_found");
        }
        _impl->not_found = std::move(h);
    }

    auto server::_co_serve(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, net::listener l) noexcept -> async::task<expected<void, io::error>> {
        if (impl->shutting_down.load()) {
            (void)l.close();
            co_return io::detail::fail(net::detail::net_error(net::errc::server_closed, "serve", l.local_endpoint().to_string()));
        }
        impl->add_listener(l);
        if (impl->shutting_down.load()) {
            (void)l.close();
        }
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                if (impl->shutting_down.load()) {
                    co_return io::detail::fail(net::detail::net_error(net::errc::server_closed, "serve", l.local_endpoint().to_string()));
                }
                if (!async::detail::runtime_exiting()) {   // the end of the program (async/scheduler.h: runtime_exit) is no failure to report
                    cfg->report(string("accept: ") + c.error().message());
                }
                co_return io::detail::fail(c);
            }
            if (cfg->connections && !cfg->connections->try_enter()) {
                (void)c->close();   // past max_connections: closed at once, nothing read or made for it
                continue;
            }
            // past the share of the peer's address (max_connections_per_address,
            // DESIGN 1102, checked second: a connection max_connections
            // refuses never touches the table): closed at once as past
            // max_connections, its place there given back. A connection
            // without an IP address (a Unix socket's) counts in no address;
            // an IPv4-mapped one counts as its IPv4 address
            ip_address peer;   // the address this connection holds a place of; none when it holds none
            if (cfg->max_connections_per_address) {
                const ip_address a = c->remote_endpoint().address().unmap();
                if (a.is_v4() || a.is_v6()) {
                    if (!cfg->enter_address(a)) {
                        (void)c->close();
                        if (cfg->connections) {
                            cfg->connections->leave();
                        }
                        continue;
                    }
                    peer = a;
                }
            }
            impl->running.add();
            async::go(detail::serve_connection(impl, cfg, *c, peer));
        }
    }

    auto server::_co_shutdown(tracked_ptr<detail::ServerImpl> impl) noexcept -> async::task<> {
        impl->shutting_down.store(true);
        impl->close_listeners();
        for (auto& n : impl->snapshot()) {
            int expected = detail::ServerConn::idle;
            if (n->state.compare_exchange_strong(expected, detail::ServerConn::closed)) {
                (void)co_await n->c.async_close();
            }
        }
        co_await impl->running;
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        net::tls::config adjusted_alpn(net::tls::config c, bool http2) noexcept {
            vector<string> out;
            bool h2 = false;
            bool h1 = false;
            for (auto& p : c.alpn) {
                if (p == "h2") {
                    if (!http2) {
                        continue;
                    }
                    h2 = true;
                } else if (p == "http/1.1") {
                    h1 = true;
                }
                out.push_back(p);
            }
            if (http2 && !h2) {
                out.push_back(string("h2"));
            }
            if (!h1) {
                out.push_back(string("http/1.1"));
            }
            c.alpn = std::move(out);
            return c;
        }

        async::task<> run_handler(Handler h, request r, response_writer w) {
            if (h.step) {
                if (auto t = h.step(r, w)) {
                    co_await *t;
                }
            } else if (h.plain) {
                h.plain(r, w);
            } else if (h.awaited) {
                co_await h.awaited(r, w);
            } else {
                w.error(status::not_found);
            }
        }

        auto HandlerAccess::step(const handler& h) -> Step {
            if (h._h.step) {
                return h._h.step;
            }
            if (h._h.plain) {
                return [f = h._h.plain](request& r, response_writer& w) -> optional<async::task<>> {
                    f(r, w);
                    return nullopt;
                };
            }
            if (h._h.awaited) {
                return [f = h._h.awaited](request& r, response_writer& w) -> optional<async::task<>> {
                    return f(r, w);
                };
            }
            return [](request&, response_writer& w) -> optional<async::task<>> {
                w.error(status::not_found);
                return nullopt;
            };
        }
    }

    auto server::_settings() const noexcept -> tracked_ptr<detail::ServerSettings> {
        tracked_ptr cfg = make_tracked<detail::ServerSettings>();
        cfg->read_header_timeout = read_header_timeout;
        cfg->read_timeout = read_timeout;
        cfg->write_timeout = write_timeout;
        cfg->idle_timeout = idle_timeout;
        cfg->body_idle_timeout = body_idle_timeout;
        cfg->write_idle_timeout = write_idle_timeout;
        cfg->max_header_bytes = max_header_bytes ? max_header_bytes : 1;
        cfg->max_body_bytes = max_body_bytes;
        cfg->http2 = http2;
        cfg->h2c = h2c;
        cfg->max_concurrent_streams = max_concurrent_streams ? max_concurrent_streams : 1;
        cfg->on_error = on_error;
        cfg->access_log = _access_log;
        {
            std::lock_guard<std::mutex> g(_impl->config_lock);
            _impl->serving = true;   // the registrations end here (DESIGN 1144)
        }
        cfg->chain = detail::compose_chain(_impl);
        cfg->connections.emplace(max_connections);
        cfg->max_connections_per_address = max_connections_per_address;
        return cfg;
    }

    auto server::_co_serve_tls(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, string address,
                                                                net::tls::config c) noexcept -> async::task<expected<void, io::error>> {
        auto l = co_await net::tls::async_listen(address, c);
        if (!l) {
            co_return io::detail::fail(l);
        }
        co_return co_await _co_serve(impl, cfg, *l);
    }

    auto server::_co_serve_address(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, string address) noexcept -> async::task<expected<void, io::error>> {
        auto l = co_await net::tcp::async_listen(address);
        if (!l) {
            co_return io::detail::fail(l);
        }
        co_return co_await _co_serve(impl, cfg, *l);
    }

    namespace detail {
        auto ServerAccess::serve_observed(const server& s, const net::listener& l, function<void(const request&)> observe) -> async::task<expected<void, io::error>> {
            auto cfg = s._settings();
            cfg->observe = std::move(observe);
            return server::_co_serve(s._impl, cfg, l);
        }
    }
}

namespace sgcl::inline v1::net::http {
    auto handler::task(request req, response_writer w) const -> async::task<> {
        return detail::run_handler(_h, std::move(req), std::move(w));
    }

    auto server::async_serve(const string& address) const noexcept -> async::task<expected<void, io::error>> {
        return _co_serve_address(_impl, _settings(), address);
    }

    auto server::async_serve_tls(const string& address, const net::tls::config& c) const noexcept -> async::task<expected<void, io::error>> {
        return _co_serve_tls(_impl, _settings(), address, detail::adjusted_alpn(c, http2));
    }

    auto server::async_serve(const net::listener& l) const -> async::task<expected<void, io::error>> {
        io::detail::held(l, "net::listener");   // an empty listener: its logic_error at the call, before a task (DESIGN 1100)
        return _co_serve(_impl, _settings(), l);
    }

    auto server::async_shutdown() const noexcept -> async::task<> {
        return _co_shutdown(_impl);
    }
}
