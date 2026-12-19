//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/forward_proxy.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/reverse_proxy.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/url.h>

#include <sgcl/net/http/forward_proxy.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/http/client_state.h>
#include <src/net/http/detail/auth.h>
#include <src/net/detail/relay.h>
#include <src/net/http/request_state.h>
#include <src/net/http/reverse_proxy_state.h>
#include <src/net/http/forward_proxy_state.h>
#include <src/net/detail/lent.h>
#include <atomic>
#include <string>
#include <string_view>

#include <cstddef>
#include <cstdint>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        ForwardKind forward_kind(const RequestImpl& r) noexcept {
            if (r.method.as_string_view() == "CONNECT") {
                return ForwardKind::connect;
            }
            if (r.h2 || r.target.empty()) {
                return ForwardKind::none;
            }
            const char c = r.target.as_string_view().front();
            return c != '/' && c != '*' ? ForwardKind::absolute : ForwardKind::none;
        }

        string forward_target_of(const net::url& u) {
            std::string out(u.hostname().as_string_view());
            if (out.find(':') != std::string::npos) {
                out = "[" + out + "]";
            }
            out += ':';
            out += std::to_string(u.effective_port());
            return string(std::string_view(out));
        }

        bool connect_target_valid(std::string_view t) noexcept {
            auto colon = t.rfind(':');
            if (colon == std::string_view::npos || colon == 0 || colon + 1 == t.size() || t.size() - colon - 1 > 5) {
                return false;
            }
            uint32_t port = 0;
            for (char c : t.substr(colon + 1)) {
                if (c < '0' || c > '9') {
                    return false;
                }
                port = port * 10 + uint32_t(c - '0');
            }
            if (port == 0 || port > 65535) {
                return false;
            }
            auto host = t.substr(0, colon);
            if (host.front() == '[') {
                return host.size() > 2 && host.back() == ']';
            }
            return host.find(':') == std::string_view::npos;
        }

        bool forward_admitted(const ForwardState& s, request& r, response_writer& w, const string& target) {
            auto& in = *RequestAccess::impl(r);
            if (!s.authenticate && !s.allow_anonymous) {
                // who is served: authenticate decides; without it nobody,
                // unless allow_anonymous names the open proxy (DESIGN 1465).
                // authenticate's own refusal, before the rules and any dial
                w.headers().set("Proxy-Authenticate", s.challenge);
                w.error(status::proxy_authentication_required);
                return false;
            }
            if (s.authenticate) {
                auto field = HeadersAccess::find(in.fields, "proxy-authorization");
                // the decoded password lives in up->password for the hook's
                // time and is zeroed as the scope ends (DESIGN 761 Q10)
                optional<BasicCredentials> up;
                if (field) {
                    up = read_basic(*field);
                }
                if (!up || !s.authenticate(string(std::string_view(up->user)), up->password.as_string_view())) {
                    w.headers().set("Proxy-Authenticate", s.challenge);
                    w.error(status::proxy_authentication_required);
                    return false;
                }
            }
            if (s.allow && !s.allow(r.remote_endpoint(), target)) {
                w.error(status::forbidden);
                return false;
            }
            return true;
        }

        async::task<> forward_connect(tracked_ptr<ForwardState> s, request r, response_writer w) {
            auto& in = *RequestAccess::impl(r);
            if (!s->connect) {
                w.headers().set("Allow", "GET, HEAD, POST, PUT, DELETE, OPTIONS, PATCH");
                w.error(status::method_not_allowed);
                co_return;
            }
            const string target = in.target.empty() ? string() : string(in.target.as_string_view());
            if (!connect_target_valid(target.as_string_view())) {
                w.error(status::bad_request);
                co_return;
            }
            if (!forward_admitted(*s, r, w, target)) {
                co_return;
            }
            if (in.h2) {
                w.error(status::not_implemented);   // an HTTP/2 stream is no connection to hijack
                co_return;
            }
            async::stop_source dial_stop;
            if (s->timeout > duration::zero()) {
                dial_stop.stop_after(s->timeout);
            }
            expected<net::connection, io::error> out = s->dial ? co_await s->dial(target, dial_stop.token())
                                                               : co_await net::detail::dial(target, dial_stop.token(), time_point(), s->allow_address);
            const bool late = dial_stop.stop_requested();
            dial_stop.request_stop();
            if (out && late && s->dial) {
                (void)out->close();   // a dial of the program's that came back after its stop
                out = unexpected(io::error(std::make_error_code(std::errc::timed_out), "connect", target));
            }
            if (!out && late) {
                w.error(status::gateway_timeout);
                co_return;
            }
            if (!out) {
                w.error(forward_status_of(out.error()));
                co_return;
            }
            net::connection back = *out;
            // what the client sent past its CONNECT head, across the answer's
            // write and its own to the target: counted (RULES 3.6 e, DESIGN
            // 1423), given back before the relay
            sgcl::detail::CountedString rest;
            auto front = [&] {
                std::string got;
                auto t = WriterAccess::take_over(w, got);
                rest.assign(got.begin(), got.end());
                return t;
            }();
            if (!front) {
                (void)back.close();
                co_return;
            }
            net::connection client = *front;
            s->tunnels->add(client, back);
            const char established[] = "HTTP/1.1 200 Connection Established\r\n\r\n";
            bool ok = (bool)co_await net::detail::async_lent_write(client, span<const byte>(reinterpret_cast<const byte*>(established), sizeof established - 1));
            if (ok && !rest.empty()) {   // what the client sent past the CONNECT before the answer
                ok = co_await net::detail::relay_first(back, span<const byte>(reinterpret_cast<const byte*>(rest.data()), rest.size()), s->idle_timeout);
            }
            sgcl::detail::CountedString().swap(rest);
            if (ok) {
                co_await tunnel_relay(client, back, s->idle_timeout, r.stop());   // the server's close ends it too
            }
            (void)client.close();
            (void)back.close();
            s->tunnels->forget(client, back);
        }

        async::task<> forward_absolute(tracked_ptr<ForwardState> s, request r, response_writer w) {
            auto& in = *RequestAccess::impl(r);
            const net::url* u = in.url_of();
            if (!u || (u->scheme().as_string_view() != "http" && u->scheme().as_string_view() != "https") || u->hostname().empty() || u->effective_port() == 0) {
                w.error(status::bad_request);
                co_return;
            }
            if (!forward_admitted(*s, r, w, forward_target_of(*u))) {
                co_return;
            }
            co_await s->relay(r, w);
        }
    }

    forward_proxy::forward_proxy(const options& o)
    : _s(make_tracked<detail::ForwardState>(_relay(o))) {
        _s->authenticate = o.authenticate;
        std::string challenge = "Basic realm=\"";
        for (char c : o.realm.as_string_view()) {   // a quoted-string (RFC 7617 §2)
            if (c == '"' || c == '\\') {
                challenge += '\\';
            }
            challenge += c;
        }
        challenge += '"';
        _s->challenge = string(std::string_view(challenge));
        _s->allow = o.allow;
        _s->allow_address = o.allow_address;
        _s->dial = o.dial;
        _s->connect = o.connect;
        _s->timeout = o.timeout;
        _s->idle_timeout = o.idle_timeout;
        _s->allow_anonymous = o.allow_anonymous;
        detail::ProxyAccess::state(_s->relay).upgrade_idle = o.idle_timeout;   // an upgrade in absolute form: a tunnel too,
        detail::ProxyAccess::state(_s->relay).tunnels = _s->tunnels;           // counted and ended with the CONNECTs
    }

    size_t forward_proxy::tunnels() const noexcept {
        return _s->tunnels->count.load(std::memory_order_relaxed);
    }

    void forward_proxy::close() const {
        _s->tunnels->close();
        _s->relay.close();
    }

    auto forward_proxy::_relay(const options& o) -> reverse_proxy {
        reverse_proxy::options r;
        r.client = o.client;
        r.x_forwarded = false;
        r.via = o.via;
        r.retries = 0;
        r.max_fails = 0;
        r.rewrite = [](request& out, const request& in) {
            out.set_url(in.url().to_string());
        };
        if (o.allow_address && !r.client.dial && r.client.proxy.http.empty() && r.client.proxy.https.empty()) {
            // the origins dialed with the rule on their addresses (TLS
            // goes over the connection for https://, as over any dial),
            // in a pool of the proxy's own: a connection the program's
            // client made without the rule is never reused here
            detail::ClientAccess::own_pool(r.client);
            r.client.dial = [rule = o.allow_address](const net::url& u, async::stop_token stop) -> async::task<expected<net::connection, io::error>> {
                return net::detail::dial(detail::authority_of(u), std::move(stop), time_point(), rule);
            };
        }
        r.error_handler = [](response_writer& w, const request&, const io::error& e) {
            if (!w.header_sent()) {
                w.headers() = http::headers();
                w.error(detail::forward_status_of(e));
            }
        };
        return reverse_proxy(string("http://forward-proxy.invalid"), r);
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        optional<async::task<>> forward_step(const tracked_ptr<ForwardState>& s, request& r, response_writer& w) {
            switch (forward_kind(*RequestAccess::impl(r))) {
                case ForwardKind::connect:
                    return forward_connect(s, r, w);
                case ForwardKind::absolute:
                    return forward_absolute(s, r, w);
                case ForwardKind::none:
                    break;
            }
            return nullopt;
        }

        async::task<> forward_only(tracked_ptr<ForwardState> s, request r, response_writer w) {
            if (auto t = forward_step(s, r, w)) {
                co_await *t;
                co_return;
            }
            w.error(status::bad_request);   // not a request for a proxy: no absolute URL, no CONNECT
        }
    }

    auto forward_proxy::_wrap(detail::Step next) const -> detail::Step {
        return [s = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            if (auto t = detail::forward_step(s, r, w)) {
                return t;
            }
            return next(r, w);
        };
    }
}

namespace sgcl::inline v1::net::http {
    auto forward_proxy::operator()(request r, response_writer w) const noexcept -> async::task<> {
        return detail::forward_only(_s, std::move(r), std::move(w));
    }
}
