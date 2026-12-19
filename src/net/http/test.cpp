//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/test.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/thread.h>   // sweeping: _close_now in a destructor of the sweep
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/proxy.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/url.h>
#include <src/net/http/detail/parser.h>
#include <src/net/http/detail/server_state.h>
#include <src/net/http/detail/wire.h>

#include <sgcl/net/http/test.h>
#include <sgcl/time/datetime.h>
#include <src/net/http/detail/test_certificate.h>
#include <src/net/http/detail/server_state_state.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>
#include <src/net/http/test_state.h>
#include <atomic>
#include <mutex>
#include <string>

#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http {
    auto test_server::url() const noexcept -> string {
        return _s ? _s->url : string();
    }

    auto test_server::endpoint() const noexcept -> net::endpoint {
        return _s ? _s->endpoint : net::endpoint();
    }

    auto test_server::client() const -> http::client {
        _check();
        return _s->client;
    }

    auto test_server::server() const -> http::server {
        _check();
        return _s->server;
    }

    auto test_server::certificate() const -> optional<crypto::x509::certificate> {
        _check();
        return _s->certificate;
    }

    auto test_server::requests() const -> vector<request> {
        _check();
        std::lock_guard<std::mutex> g(_s->lock);
        return _s->requests;
    }

    void test_server::close_client_connections() const {
        _check();
        auto& impl = *detail::ServerAccess::impl(_s->server);
        for (auto& n : impl.snapshot()) {
            (void)n->c.close();
        }
    }

    void test_server::close() {
        if (_close_now()) {
            (void)_s->serving.wait();
            _s->server.shutdown();
        }
    }

    bool test_server::_close_now() noexcept {
        // In a destructor the sweep runs (a test_server inside a garbage
        // object), its state may die in the same sweep, destroyed already:
        // it is left alone and closes its server itself (~TestServerState;
        // core README, The rules, 5; DESIGN 675)
        auto s = _s.if_alive();
        if (!s || s->closed.exchange(true)) {
            return false;
        }
        // On a sweeping thread (this handle in a garbage object, its state
        // held by something else) the client's pool is left alone, as
        // ~TestServerState leaves it: its lock is held while managed
        // memory is made, and a destructor of the sweep never takes it
        // (RULES 3.8, DESIGN 1236); the program's copies of client() find
        // their idle connections stale at the next use
        if (!sgcl::detail::sweeping) {
            s->client.close_idle_connections();
        }
        s->server.close();
        return true;
    }

    auto test_server::_co_wait(tracked_ptr<detail::TestServerState> s) noexcept -> async::task<> {
        (void)co_await s->serving;
        co_await s->server.async_shutdown();
    }

    void test_server::_start(const http::server& routes, const options& o) {
        _s = make_tracked<detail::TestServerState>();
        http::server s = routes;
        s.http2 = o.http2;
        s.h2c = o.http2 && !o.tls;
        // The client built where it stays, in the managed state: a client
        // built on this stack and copied in carried the stack's bytes in
        // its padding (after tls.revocation, follow_redirects ...), which
        // the copy's memcpy moves along, a stale pointer among them that
        // the Debug collector's check of data words reports
        http::client& c = _s->client;
        c.proxy = http::proxy();
        c.http2 = o.http2;
        c.h2c = o.http2 && !o.tls;
        expected<net::listener, io::error> l = net::tcp::listen("127.0.0.1:0");
        if (o.tls) {
            auto made = detail::make_test_certificates(time::now().unix_seconds());
            auto id = net::tls::identity::from_pem(made.leaf_pem + made.ca_pem, made.key_pem.as_span());
            if (!id) {
                throw std::system_error(id.error().code(), std::string(id.error().message().as_string_view()));
            }
            net::tls::config server_tls;
            server_tls.identities.push_back(*id);
            server_tls.alpn = o.http2 ? vector<string>{string("h2"), string("http/1.1")} : vector<string>{string("http/1.1")};
            l = net::tls::listen("127.0.0.1:0", server_tls);
            auto ca = crypto::x509::certificate::from_pem(made.ca_pem);
            if (ca) {
                _s->certificate.emplace(*ca);
            }
            c.tls.roots = crypto::x509::certificate_pool::from_pem(made.ca_pem);
        }
        if (!l) {
            throw std::system_error(l.error().code(), std::string(l.error().message().as_string_view()));
        }
        _s->endpoint = l->local_endpoint();
        _s->url = string::concat(o.tls ? "https://" : "http://", _s->endpoint.to_string());
        _s->server = s;
        if (o.keep_requests) {
            tracked_ptr<detail::TestServerState> state = _s;
            weak_ptr<detail::TestServerState> weak(state);   // the serving does not keep the test server
            _s->serving = detail::ServerAccess::serve_observed(s, *l, [weak](const request& r) {
                if (auto st = weak.lock()) {
                    std::lock_guard<std::mutex> g(st->lock);
                    st->requests.push_back(r);
                }
            });
        } else {
            _s->serving = s.async_serve(*l);
        }
        (void)_s->serving.spawn();
    }

    response_recorder::response_recorder() noexcept
    : _w(make_tracked<detail::WriterImpl>()) {
        _w->record = make_tracked<detail::RecordState>();
    }

    int response_recorder::status() const noexcept {
        return _w->record->head_sent ? _w->record->status : _w->status;
    }

    auto response_recorder::headers() const noexcept -> http::headers {
        return _w->record->head_sent ? _w->record->fields : _w->fields;
    }

    auto response_recorder::body() const -> string {
        auto& rec = *_w->record;
        _w->take_file();
        std::string out(reinterpret_cast<const char*>(rec.body.data()), rec.body.size());
        if (!_w->head_request && !_w->bodiless(status())) {
            _w->body.copy_to(out);
        }
        return string(std::string_view(out));
    }

    auto response_recorder::trailers() const noexcept -> http::headers {
        return _w->trailers;
    }

    auto response_recorder::informational() const noexcept -> vector<pair<int, http::headers>> {
        return _w->record->informational;
    }

    int response_recorder::flushes() const noexcept {
        return _w->record->flushes;
    }

    auto response_recorder::_co_serve(tracked_ptr<detail::ServerImpl> s, request r, response_writer w) -> async::task<> {
        auto& req = detail::RequestAccess::impl(r);
        auto u = req->url_of();
        string path = u ? u->path() : string("/");
        string host = req->fields.get("Host");
        if (host.empty() && u) {
            host = u->host();
        }
        req->dispatch_host = host.as_slice();
        req->dispatch_path = path.as_slice();
        if (auto& wi = detail::WriterAccess::impl(w); !wi->request) {
            wi->request = req;   // as a server's writer: w.problem negotiates by its Accept
        }
        auto chain = detail::compose_chain(s);
        try {
            if (auto t = chain ? chain(r, w) : detail::dispatch(*s, req, r, w, req->method.as_string_view(), host.as_string_view(), path.as_string_view())) {
                co_await *t;
            }
        } catch (...) {
            // what the handler throws comes out, after the middlewares' end
            // hook, as the server runs it on every end (a session's id
            // zeroed, DESIGN 973)
            auto& wi = *detail::WriterAccess::impl(w);
            if (wi.after_end) {
                wi.after_end(wi, wi.body_bytes());
            }
            throw;
        }
        // the end of the response, for the middlewares' hooks: the head's
        // last fields (a session's cookie), then the record of the end
        auto& wi = *detail::WriterAccess::impl(w);
        wi.finishing = true;
        wi.head_coming();
        if (wi.after_end) {
            wi.after_end(wi, wi.body_bytes());
        }
    }

    request test_request(const string& method, const string& target, string_view body) {
        tracked_ptr req = make_tracked<detail::RequestImpl>();
        req->method = method;
        auto t = target.as_string_view();
        const bool absolute = t.starts_with("http://") || t.starts_with("https://");
        auto u = absolute ? net::url::parse(target) : net::url::parse(string::concat("http://example.com", t.starts_with("/") ? "" : "/", t));
        if (!u || t.empty()) {
            throw invalid_argument("http::test_request: the target does not parse");
        }
        req->url = *u;
        req->url_text = target;
        req->fields.add("Host", u->host());
        req->remote = net::endpoint::parse("192.0.2.1:1234").value();
        req->minor = 1;
        req->stop = async::stop_source().token();
        if (!body.empty()) {
            // the body in the wire's buffer whole, its length the framing:
            // no read past it reaches the wire's connection, so there is none
            // (a pair in memory cost more than the rest of the request)
            tracked_ptr wire = make_tracked<detail::Wire>(net::connection());
            wire->preload(body);
            req->body = make_tracked<detail::Body>(wire, detail::BodyFraming{detail::Framing::length, body.size()}, 0, false);
            req->content_length.emplace(body.size());
            req->fields.add("Content-Length", string(std::to_string(body.size())));
        }
        return detail::RequestAccess::make(req);
    }
}

namespace sgcl::inline v1::net::http {
    auto test_server::async_close() -> async::task<> {
        if (_close_now()) {
            return _co_wait(_s);
        }
        return _co_none();
    }

    void test_server::_check() const {
        if (!_s) {
            throw invalid_argument("http::test_server: moved from");
        }
    }
}

namespace sgcl::inline v1::net::http {
    test_server& test_server::operator=(test_server&& other) noexcept {
        if (this != &other) {
            _close_now();
            _s = std::move(other._s);
            other._s = nullptr;
        }
        return *this;
    }
}

namespace sgcl::inline v1::net::http {
    auto test_server::_co_none() noexcept -> async::task<> {
        co_return;
    }
}

namespace sgcl::inline v1::net::http {
    auto response_recorder::async_serve(const http::server& s, const request& r) const noexcept -> async::task<> {
        return _co_serve(detail::ServerAccess::impl(s), r, writer());
    }
}
