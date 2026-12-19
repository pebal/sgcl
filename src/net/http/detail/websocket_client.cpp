//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/websocket_client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/cookie.h>
#include <sgcl/net/http/download.h>   // websocket_client.h compiles after it
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/websocket.h>
#include <sgcl/net/url.h>
#include <src/net/http/detail/parser.h>
#include <src/net/http/detail/websocket.h>
#include <src/net/http/client_state.h>
#include <src/net/http/detail/websocket_client.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/detail/url_text.h>

#include <cerrno>
#include <cstddef>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::http {
    namespace detail {
        optional<net::url> ws_http_url(const string& text) noexcept {
            auto u = net::url::parse(text);
            if (!u) {
                return nullopt;
            }
            auto scheme = u->scheme();
            std::string_view rest = text.as_string_view().substr(text.as_string_view().find(':'));
            if (scheme == "ws") {
                auto h = net::url::parse(string::concat("http", rest));
                return h ? optional<net::url>(std::move(*h)) : nullopt;
            }
            if (scheme == "wss") {
                auto h = net::url::parse(string::concat("https", rest));
                return h ? optional<net::url>(std::move(*h)) : nullopt;
            }
            if (scheme == "http" || scheme == "https") {
                return *u;
            }
            return nullopt;
        }

        async::task<expected<websocket, io::error>> ws_connect(tracked_ptr<ClientSettings> cfg, tracked_ptr<Pool> pool, string url, websocket::options o) noexcept {
            auto target = ws_http_url(url);
            auto fail = [&](error_code code, std::string why) {
                const string shown = net::detail::url_in_message(url);   // no userinfo (DESIGN 1017)
                return io::error(code, "GET", why.empty() ? shown : string::concat(shown, " (", why, ')'));
            };
            if (!target) {
                co_return unexpected(fail(net::url::parse(url) ? make_error_code(net::errc::unsupported_scheme) : make_error_code(net::errc::invalid_url), ""));
            }
            if (o.stop.stop_requested()) {
                co_return unexpected(fail(error_code(ECANCELED, std::system_category()), ""));
            }
            Outgoing out;
            out.method = "GET";
            out.target = target->without_fragment();
            out.fields = o.headers;
            if (cfg->jar) {
                // the client's jar: its cookies with the handshake, as a browser sends them
                if (auto fields = with_jar(*cfg->jar, out, vector<string>())) {
                    out.fields = std::move(*fields);
                }
            }
            if (auto e = unsendable(out)) {
                co_return unexpected(*e);
            }
            // each subprotocol a token, each once (RFC 6455 §4.1, RFC 9110
            // §5.6.2): the names go into the handshake's
            // Sec-WebSocket-Protocol as they are, and one holding CR or LF
            // would start a field of its own
            for (size_t i = 0; i < o.subprotocols.size(); ++i) {
                const std::string_view p = o.subprotocols[i].as_string_view();
                bool repeated = false;
                for (size_t j = 0; j < i; ++j) {
                    repeated = repeated || o.subprotocols[j].as_string_view() == p;
                }
                if (!is_token(p) || repeated) {
                    co_return unexpected(fail(std::make_error_code(std::errc::invalid_argument),
                                              (repeated ? "a subprotocol twice: " : "invalid subprotocol: ") + printable(p)));
                }
            }
            if (pool->closed.load()) {
                co_return unexpected(client_error(closed_error(), out));   // the client's close() (DESIGN 1351)
            }
            auto routed = route_for(*cfg, *pool, out);
            if (!routed) {
                co_return unexpected(routed.error());
            }
            Route route = *routed;
            if (route.kind == Route::Kind::forward) {
                route.kind = Route::Kind::tunnel;   // an upgrade goes through a tunnel, never forwarded
            }
            const time_point deadline = o.handshake_timeout > duration::zero() ? sgcl::clock::now() + o.handshake_timeout : time_point();
            auto dialed = co_await dial_origin(cfg, out, deadline, route, pool, false);
            if (!dialed.c) {
                co_return unexpected(route.kind == Route::Kind::direct ? client_error(dialed.c.error(), out) : dialed.c.error());
            }
            net::connection c = *dialed.c;
            c.set_deadline(deadline);
            // the request (§4.1)
            const string key = ws_key();
            // rules-lint: ok the program's request, held for the call it awaits
            std::string req;
            req.reserve(256);
            req += "GET ";
            req += out.target->request_target().as_string_view();
            req += " HTTP/1.1\r\n";
            if (!HeadersAccess::count(out.fields, "host")) {
                req += "Host: ";
                req += out.target->host().as_string_view();
                req += "\r\n";
            }
            req += "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: ";
            req += key.as_string_view();
            req += "\r\n";
            // rules-lint: ok the program's protocols, held for the call it awaits
            std::vector<std::string> protocols;
            if (!o.subprotocols.empty()) {
                req += "Sec-WebSocket-Protocol: ";
                for (size_t i = 0; i < o.subprotocols.size(); ++i) {
                    if (i) {
                        req += ", ";
                    }
                    req += o.subprotocols[i].as_string_view();
                    protocols.emplace_back(o.subprotocols[i].as_string_view());
                }
                req += "\r\n";
            }
            if (o.compression) {
                req += "Sec-WebSocket-Extensions: permessage-deflate\r\n";
            }
            for (auto& f : HeadersAccess::fields(out.fields)) {
                auto n = f.first.as_string_view();
                if (iequal(n, "upgrade") || iequal(n, "connection") || iequal(n, "sec-websocket-key") || iequal(n, "sec-websocket-version")
                    || iequal(n, "sec-websocket-protocol") || iequal(n, "sec-websocket-extensions")) {
                    continue;
                }
                if (for_the_proxy(n)) {
                    continue;   // a handshake goes straight or through a tunnel, never to a proxy that forwards: it would reach the origin (DESIGN 1347)
                }
                req += n;
                req += ": ";
                req += f.second.as_string_view();
                req += "\r\n";
            }
            req += "\r\n";
            auto w = co_await c.async_write(string(std::string_view(req)));
            if (!w) {
                (void)c.close();
                co_return unexpected(client_error(w.error(), out));
            }
            tracked_ptr wire = make_tracked<Wire>(c);
            auto head = co_await wire->read_head(cfg->max_response_header_bytes);
            if (!head || !*head) {
                (void)c.close();
                co_return unexpected(client_error(head ? io::error(io::errc::unexpected_eof, "read", "") : head.error(), out));
            }
            StatusLine line;
            headers fields;
            string text = **head;
            if (parse_response_head(text, line, fields)) {
                (void)c.close();
                co_return unexpected(client_error(net::errc::malformed_response, out));
            }
            if (cfg->jar && HeadersAccess::count(fields, "set-cookie")) {
                vector<cookie> set;
                for (auto& f : HeadersAccess::fields(fields)) {
                    if (iequal(f.first.as_string_view(), "set-cookie")) {
                        if (auto c = parse_cookie(f.second.as_string_view())) {
                            set.push_back(std::move(*c));
                        }
                    }
                }
                cfg->jar->set_cookies(*out.target, set);
            }
            WsAnswer answer;
            if (const char* why = check_ws_answer(line.status, fields, key.as_string_view(), protocols, o.compression, answer)) {
                (void)c.close();
                co_return unexpected(fail(make_error_code(net::errc::websocket_handshake), std::to_string(line.status) + ": " + why));
            }
            c.set_deadline(time_point());
            std::string rest(wire->view());
            co_return WebSocketAccess::make(c, true, rest, o, answer.subprotocol, answer.deflate);
        }
    }
}

namespace sgcl::inline v1::net::http {
    expected<websocket, io::error> websocket::connect(const string& url) {
        return detail::default_client_instance().websocket(url);
    }

    expected<websocket, io::error> websocket::connect(const string& url, const options& o) {
        return detail::default_client_instance().websocket(url, o);
    }

    async::task<expected<websocket, io::error>> websocket::async_connect(string url) noexcept {
        return detail::default_client_instance().async_websocket(std::move(url));
    }

    async::task<expected<websocket, io::error>> websocket::async_connect(string url, options o) noexcept {
        return detail::default_client_instance().async_websocket(std::move(url), std::move(o));
    }

    expected<websocket, io::error> client::websocket(const string& url) const {
        return async_websocket(url).wait();
    }

    expected<http::websocket, io::error> client::websocket(const string& url, const http::websocket::options& o) const {
        return async_websocket(url, o).wait();
    }

    async::task<expected<http::websocket, io::error>> client::async_websocket(string url) const noexcept {
        return detail::ws_connect(detail::ws_settings(_settings()), _pool, std::move(url), http::websocket::options());
    }

    async::task<expected<http::websocket, io::error>> client::async_websocket(string url, http::websocket::options o) const noexcept {
        return detail::ws_connect(detail::ws_settings(_settings()), _pool, std::move(url), std::move(o));
    }
}
