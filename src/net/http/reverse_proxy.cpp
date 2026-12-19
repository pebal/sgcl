//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/reverse_proxy.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/proxy.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/url.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/http/detail/client_use.h>
#include <src/net/http/detail/parser.h>
#include <src/net/http/detail/wire.h>

#include <sgcl/net/http/reverse_proxy.h>
#include <sgcl/async/select.h>
#include <src/net/http/client_state.h>
#include <sgcl/async/when.h>
#include <sgcl/hash/consistent.h>
#include <src/net/detail/relay.h>
#include <src/net/detail/deadline.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_state.h>
#include <src/net/http/response_writer_state.h>
#include <src/net/tls/detail/impl_state.h>
#include <src/net/http/reverse_proxy_state.h>
#include <atomic>
#include <mutex>
#include <string>
#include <string_view>
#include <src/net/detail/url_text.h>
#include <src/net/detail/lent.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/detail/bytes.h>
#include <cstring>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        bool forwarded_valid(std::string_view v) noexcept {
            size_t i = 0;
            const size_t n = v.size();
            auto ows = [&] {
                while (i < n && (v[i] == ' ' || v[i] == '\t')) {
                    ++i;
                }
            };
            auto token = [&] {
                size_t from = i;
                while (i < n && token_char(uint8_t(v[i]))) {
                    ++i;
                }
                return i > from;
            };
            ows();
            if (i == n) {
                return false;
            }
            for (;;) {
                // a pair
                if (!token() || i == n || v[i] != '=') {
                    return false;
                }
                ++i;
                if (i < n && v[i] == '"') {
                    ++i;
                    for (;;) {
                        if (i == n) {
                            return false;
                        }
                        unsigned char c = uint8_t(v[i]);
                        if (c == '"') {
                            ++i;
                            break;
                        }
                        if (c == '\\') {
                            if (i + 1 == n) {
                                return false;
                            }
                            unsigned char q = uint8_t(v[i + 1]);
                            if (!(q == '\t' || (q >= 0x20 && q != 0x7F))) {
                                return false;
                            }
                            i += 2;
                            continue;
                        }
                        if (!(c == '\t' || (c >= 0x20 && c != 0x7F))) {
                            return false;
                        }
                        ++i;
                    }
                } else if (!token()) {
                    return false;
                }
                ows();
                if (i == n) {
                    return true;
                }
                if (v[i] != ';' && v[i] != ',') {
                    return false;
                }
                ++i;
                ows();
            }
        }

        void forwarded_value(std::string& out, std::string_view v) {
            if (is_token(v)) {
                out += v;
                return;
            }
            out += '"';
            for (char c : v) {
                if (c == '"' || c == '\\') {
                    out += '\\';
                }
                out += c;
            }
            out += '"';
        }

        std::string forwarded_element(std::string_view client, std::string_view host, std::string_view proto) {
            std::string e;
            e.reserve(64);
            e += "for=";
            forwarded_value(e, client);
            if (!host.empty()) {
                e += ";host=";
                forwarded_value(e, host);
            }
            e += ";proto=";
            e += proto;
            return e;
        }

        std::string forwarded_append(const headers& h, std::string_view element) {
            std::string out;
            bool valid = true;
            for (auto& f : HeadersAccess::fields(h)) {
                if (!iequal(f.first.as_string_view(), "forwarded")) {
                    continue;
                }
                auto v = trim_ows(f.second.as_string_view());
                if (!forwarded_valid(v)) {
                    valid = false;
                    break;
                }
                if (!out.empty()) {
                    out += ", ";
                }
                out += v;
            }
            if (!valid) {
                out.clear();
            }
            if (!out.empty()) {
                out += ", ";
            }
            out += element;
            return out;
        }

        std::string list_append(const headers& h, std::string_view name, std::string_view value) {
            std::string out;
            for (auto& f : HeadersAccess::fields(h)) {
                if (iequal(f.first.as_string_view(), name)) {
                    auto v = trim_ows(f.second.as_string_view());
                    if (v.empty()) {
                        continue;
                    }
                    if (!out.empty()) {
                        out += ", ";
                    }
                    out += v;
                }
            }
            if (!out.empty()) {
                out += ", ";
            }
            out += value;
            return out;
        }

        string join_target(const net::url& backend, std::string_view backend_origin, std::string_view backend_path, std::string_view backend_query,
                                  std::string_view path, std::string_view query) {
            std::string out;
            out.reserve(backend_origin.size() + backend_path.size() + path.size() + query.size() + backend_query.size() + 2);
            out += backend_origin;
            if (backend_path.empty() || backend_path == "/") {
                out += path.empty() ? std::string_view("/") : path;
            } else {
                const bool a = backend_path.back() == '/';
                const bool b = !path.empty() && path.front() == '/';
                out += backend_path;
                if (a && b) {
                    out += path.substr(1);
                } else if (!a && !b) {
                    if (!path.empty()) {
                        out += '/';
                        out += path;
                    }
                } else {
                    out += path;
                }
            }
            if (!backend_query.empty() && !query.empty()) {
                out += '?';
                out += backend_query;
                out += '&';
                out += query;
            } else if (!backend_query.empty() || !query.empty()) {
                out += '?';
                out += backend_query.empty() ? query : backend_query;
            }
            (void)backend;
            return string(std::string_view(out));
        }

        void request_path_query(RequestImpl& in, string& holder, std::string_view& path, std::string_view& query) {
            std::string_view t = in.target.empty() ? std::string_view() : in.target.as_string_view();
            if (!in.url_set && !t.empty() && t.front() == '/') {
                auto q = t.find('?');
                path = t.substr(0, q);
                query = q == std::string_view::npos ? std::string_view() : t.substr(q + 1);
                return;
            }
            if (auto u = in.url_of()) {
                holder = u->request_target();   // "/path?query" of an absolute-form target, or a test's request
                auto v = holder.as_string_view();
                auto q = v.find('?');
                path = v.substr(0, q);
                query = q == std::string_view::npos ? std::string_view() : v.substr(q + 1);
                return;
            }
            path = "/";
            query = {};
        }

        void TunnelSet::forget(const net::connection& a, const net::connection& b) {
            {
                std::lock_guard g(lock);
                for (size_t i = 0; i < open.size();) {
                    if (open[i] == a || open[i] == b) {
                        open[i] = open.back();
                        open.pop_back();
                    } else {
                        ++i;
                    }
                }
            }
            count.fetch_sub(1, std::memory_order_relaxed);
        }

        async::task<> tunnel_relay(net::connection client, net::connection back, duration idle, async::stop_token stop) noexcept {
            tracked_ptr<net::detail::RelayActivity> activity = net::detail::relay_activity();
            async::event forth_done, back_done;
            auto there = async::spawn(tunnel_pump(client, back, idle, activity, forth_done));
            auto here = async::spawn(tunnel_pump(back, client, idle, activity, back_done));
            bool stopped = false;
            co_await async::select(back_done.on_set([] {}), stop.on_stop([&stopped] { stopped = true; }));
            if (!stopped) {
                co_await async::select(forth_done.on_set([] {}), stop.on_stop([&stopped] { stopped = true; }));
            }
            if (stopped) {
                (void)client.close();
                (void)back.close();
            }
            co_await here;
            co_await there;
        }

        uint64_t proxy_random(ProxyState& p) noexcept {
            uint64_t z = p.seed.fetch_add(0x9E3779B97F4A7C15ull, std::memory_order_relaxed) + 0x9E3779B97F4A7C15ull;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        }

        long backend_named(const ProxyState& p, const string& name) noexcept {
            for (size_t i = 0; i < p.backends.size(); ++i) {
                if (p.backends[i]->text == name) {
                    return long(i);
                }
            }
            return -1;
        }

        long choose_backend(ProxyState& p, const TriedSet& tried, const optional<string>& key) {
            const size_t n = p.backends.size();
            if (n == 1) {
                return tried.has(0) ? -1 : 0;
            }
            const int64_t now = proxy_now();
            if (p.policy == 3 && key && p.ring) {
                // consistent hashing: the key's node, else the next of the ring
                // clockwise that is available (the same order for every request
                // of the key); every one not tried when none is
                if (auto first = p.ring->pick(*key)) {
                    long i = backend_named(p, *first);
                    if (i >= 0 && !tried.has(size_t(i)) && p.backends[size_t(i)]->available(now)) {
                        return i;
                    }
                }
                vector<string> order = p.ring->pick(*key, n);
                for (int pass = 0; pass < 2; ++pass) {
                    for (auto& name : order) {
                        long i = backend_named(p, name);
                        if (i >= 0 && !tried.has(size_t(i)) && (pass == 1 || p.backends[size_t(i)]->available(now))) {
                            return i;
                        }
                    }
                }
                return -1;
            }
            for (int pass = 0; pass < 2; ++pass) {
                auto eligible = [&](size_t i) {
                    return !tried.has(i) && (pass == 1 || p.backends[i]->available(now));
                };
                if (p.policy == 2) {   // random: among the eligible
                    size_t count = 0;
                    for (size_t i = 0; i < n; ++i) {
                        count += eligible(i) ? 1 : 0;
                    }
                    if (count) {
                        size_t k = size_t(proxy_random(p) % count);
                        for (size_t i = 0; i < n; ++i) {
                            if (eligible(i) && k-- == 0) {
                                return long(i);
                            }
                        }
                    }
                    continue;
                }
                const size_t start = size_t(p.next.fetch_add(1, std::memory_order_relaxed) % n);
                long best = -1;
                int64_t least = INT64_MAX;
                for (size_t j = 0; j < n; ++j) {
                    size_t i = (start + j) % n;
                    if (!eligible(i)) {
                        continue;
                    }
                    if (p.policy == 0 || p.policy == 3) {   // round robin (and a request without a key): the first eligible from the turn
                        return long(i);
                    }
                    int64_t a = p.backends[i]->active.load(std::memory_order_relaxed);
                    if (a < least) {   // least connections, ties broken by the turn
                        least = a;
                        best = long(i);
                    }
                }
                if (best >= 0) {
                    return best;
                }
            }
            return -1;
        }

        void backend_failed(ProxyState& p, ProxyBackend& b) noexcept {
            b.failures.fetch_add(1, std::memory_order_relaxed);
            if (p.max_fails > 0 && b.fails.fetch_add(1, std::memory_order_relaxed) + 1 >= p.max_fails) {
                b.fails.store(0, std::memory_order_relaxed);
                b.down_until.store(net::detail::deadline_after(proxy_now(), p.fail_timeout), std::memory_order_relaxed);   // max(): down for good
            }
        }

        bool came_over_tls(const RequestImpl& in) noexcept {
            return in.conn && dynamic_cast<const net::tls::detail::TlsImpl*>(&net::detail::ConnectionAccess::impl(in.conn)) != nullptr;
        }

        std::string_view incoming_host(RequestImpl& in, string& holder) {
            if (!in.host.empty()) {
                return in.host.as_string_view();
            }
            if (auto h = HeadersAccess::find(in.fields, "host")) {
                return *h;
            }
            if (auto u = in.url_of()) {
                holder = u->host();
                return holder.as_string_view();
            }
            return {};
        }

        std::string client_ip(const RequestImpl& in, bool bracketed) {
            auto a = in.remote.address().unmap();
            std::string ip(a.to_string().as_string_view());
            if (bracketed && a.is_v6()) {
                return "[" + ip + "]";
            }
            return ip;
        }

        headers outgoing_fields(const ProxyState& p, RequestImpl& in, bool upgrade) {
            headers out = end_to_end(in.fields, false, upgrade, [&](std::string_view n) {
                return iequal(n, "host") || iequal(n, "expect") || (p.x_forwarded && (iequal(n, "x-forwarded-host") || iequal(n, "x-forwarded-proto")));
            });
            // the cookie crumbs of an HTTP/2 request (one field a cookie, as
            // browsers send them) go on as one Cookie field, joined by "; "
            // (RFC 9113 §8.2.3): a backend of HTTP/1.1 may read only the
            // first (RFC 6265 §5.4: a user agent sends one). Several lines
            // of an HTTP/1.1 request are joined the same way
            if (HeadersAccess::count(out, "cookie") > 1) {
                std::string joined;
                for (auto& f : HeadersAccess::fields(out)) {
                    if (!iequal(f.first.as_string_view(), "cookie")) {
                        continue;
                    }
                    std::string_view v = trim_ows(f.second.as_string_view());
                    while (!v.empty() && (v.back() == ';' || v.back() == ' ' || v.back() == '\t')) {
                        v.remove_suffix(1);   // a crumb's own separator: not doubled
                    }
                    if (!v.empty()) {
                        if (!joined.empty()) {
                            joined += "; ";
                        }
                        joined += v;
                    }
                }
                if (joined.empty()) {
                    out.erase("Cookie");
                } else {
                    out.set("Cookie", string(std::string_view(joined)));
                }
            }
            string host_holder;
            const std::string_view host = incoming_host(in, host_holder);
            if (p.preserve_host && !host.empty()) {
                out.set("Host", string(host));
            }
            if (HeadersAccess::has_token(in.fields, "te", "trailers")) {
                out.set("TE", "trailers");
            }
            const bool tls = came_over_tls(in);
            if (p.x_forwarded) {
                out.set("X-Forwarded-For", string(std::string_view(list_append(out, "x-forwarded-for", client_ip(in, false)))));
                if (!host.empty()) {
                    out.set("X-Forwarded-Host", string(host));
                }
                out.set("X-Forwarded-Proto", tls ? "https" : "http");
            }
            if (p.forwarded) {
                auto e = forwarded_element(client_ip(in, true), host, tls ? "https" : "http");
                out.set("Forwarded", string(std::string_view(forwarded_append(out, e))));
            }
            if (!p.via.empty()) {
                std::string v(via_protocol(in.h2, in.minor));
                v += ' ';
                v += p.via.as_string_view();
                out.set("Via", string(std::string_view(list_append(out, "via", v))));
            }
            return out;
        }

        async::task<> forward_informational(response_writer w, int code, http::headers fields) noexcept {
            if (code == 100 || code == 101) {
                co_return;
            }
            headers f = end_to_end(fields, true, false, [](std::string_view) {
                return false;
            });
            (void)co_await w.async_send_informational(code, f);
        }

        void answer_error(const ProxyState& p, response_writer& w, const request& in, const io::error& e) {
            if (p.error_handler) {
                p.error_handler(w, in, e);
                return;
            }
            if (!w.header_sent()) {
                w.headers() = http::headers();
                w.error(e.is_timeout() ? status::gateway_timeout : status::bad_gateway);
            }
        }

        async::task<> read_pieces(io::reader body, size_t size, async::channel<tracked_ptr<BodyPiece>> out, async::channel<tracked_ptr<BodyPiece>> back) noexcept {
            size_t made = 0;
            for (;;) {
                // a block the writer is done with, else a new one while there
                // are fewer than two, else the wait for one to come back
                tracked_ptr<BodyPiece> piece;
                if (auto again = back.try_receive()) {
                    piece = std::move(*again);
                } else if (made < 2) {
                    piece = make_tracked<BodyPiece>();
                    piece->block = vector<byte>(size);
                    ++made;
                } else if (auto returned = co_await back.receive()) {
                    piece = std::move(*returned);
                } else {
                    break;   // the writer has gone
                }
                piece->n = 0;
                piece->error.reset();
                auto r = co_await body.async_read(piece->block.as_slice());
                if (!r) {
                    piece->error = r.error();
                } else {
                    piece->n = *r;
                }
                const bool last = !r || *r == 0;
                if (!co_await out.send(piece) || last) {
                    break;
                }
            }
            out.close();
        }

        void pass_trailers(const response& res, response_writer& w) {
            auto& body = ResponseAccess::impl(res)->body;
            if (!body) {
                return;
            }
            const auto& from = HeadersAccess::fields(body->trailers());
            if (from.empty()) {
                return;
            }
            auto& to = HeadersAccess::fields(w.trailers());
            for (auto& f : from) {
                to.push_back(f);
            }
        }

        async::task<> pass_response(tracked_ptr<ProxyState> p, request in, response_writer w, response res) {
            const int code = res.status();
            if (code < 200) {
                res.close();
                answer_error(*p, w, in, io::error(net::detail::net_error(net::errc::malformed_response, "proxy", "a switch of protocols the request did not ask for")));
                co_return;
            }
            w.set_status(code > 999 ? 502 : code);
            auto& resimpl = *ResponseAccess::impl(res);
            w.headers() = end_to_end(resimpl.fields, true, false, [](std::string_view) {
                return false;
            });
            if (!p->via.empty()) {
                std::string v(via_protocol(resimpl.h2, resimpl.minor));
                v += ' ';
                v += p->via.as_string_view();
                w.headers().set("Via", string(std::string_view(list_append(w.headers(), "via", v))));
            }
            if (p->modify_response) {
                p->modify_response(w, res);
                if (WriterAccess::impl(w)->body.size() || w.header_sent()) {
                    res.close();   // the program wrote a body of its own: the backend's dropped
                    w.headers().erase("Content-Length");
                    co_return;
                }
            }
            auto cl = res.content_length();
            const bool at_once = p->flush_interval < duration::zero() || !cl || is_event_stream(resimpl.fields);
            auto body = res.body();
            const size_t size = std::max<size_t>(p->buffer_size, 512);
            size_t pending = 0;
            auto fail_body = [&](const io::error& e) {
                if (!w.header_sent()) {
                    w.headers() = http::headers();
                    answer_error(*p, w, in, e);
                } else {
                    WriterAccess::abort(w);
                }
            };
            if (p->flush_interval > duration::zero() && !at_once) {
                // a reader of the backend's body beside the writer, which
                // flushes what is pending when the interval passes between
                // two blocks
                async::channel<tracked_ptr<BodyPiece>> pieces(1);
                // the blocks written given back to the reader: two blocks
                // alternate between them for the whole body
                async::channel<tracked_ptr<BodyPiece>> back(2);
                struct CloseBack {
                    async::channel<tracked_ptr<BodyPiece>>& c;

                    ~CloseBack() {
                        async::detail::QuietWakes quiet;   // a destructor's wake (rule 5 of async; DESIGN 1130)
                        c.close();   // the reader that waits for a block ends with the writer
                    }
                } close_back{back};
                async::go(read_pieces(body, size, pieces, back));
                for (;;) {
                    optional<tracked_ptr<BodyPiece>> got;
                    bool timed = false;
                    if (pending) {
                        co_await async::select(pieces.on_receive([&](optional<tracked_ptr<BodyPiece>> x) { got = std::move(x); }),
                                               async::after(p->flush_interval).on_set([&] { timed = true; }));
                    } else {
                        got = co_await pieces.receive();
                    }
                    if (timed) {
                        if (!co_await w.async_flush()) {
                            res.close();
                            pieces.close();
                            co_return;
                        }
                        pending = 0;
                        continue;
                    }
                    if (!got) {
                        break;
                    }
                    auto& piece = **got;
                    if (piece.error) {
                        fail_body(*piece.error);
                        co_return;
                    }
                    if (piece.n == 0) {
                        break;
                    }
                    w.write(piece.block.as_slice(0, piece.n));   // copied into the response: the block is free again
                    pending += piece.n;
                    (void)back.try_send(std::move(*got));       // room for both blocks: never refused
                    if (pending >= size) {
                        if (!co_await w.async_flush()) {
                            res.close();
                            pieces.close();
                            co_return;
                        }
                        pending = 0;
                    }
                }
            } else {
                vector<byte> block(cl ? size_t(std::min<uint64_t>(*cl, size)) + 1 : size);
                for (;;) {
                    auto r = co_await body.async_read(block.as_slice());
                    if (!r) {
                        fail_body(r.error());
                        co_return;
                    }
                    if (*r == 0) {
                        break;
                    }
                    w.write(block.as_slice(0, *r));
                    pending += *r;
                    if (at_once || pending >= size) {
                        if (!co_await w.async_flush()) {
                            res.close();   // the client gone: the backend's response given up
                            co_return;
                        }
                        pending = 0;
                    }
                }
            }
            pass_trailers(res, w);
        }

        async::task<expected<tracked_ptr<ResponseImpl>, io::error>> upgrade_head(tracked_ptr<ProxyState> p, tracked_ptr<Wire> wire, response_writer w) noexcept {
            for (;;) {
                auto head = co_await wire->read_head(p->cfg->max_response_header_bytes);
                if (!head) {
                    co_return unexpected(head.error());
                }
                if (!*head) {
                    co_return unexpected(io::error(io::errc::unexpected_eof, "read", "upgrade"));
                }
                tracked_ptr impl = make_tracked<ResponseImpl>();
                impl->head = **head;
                StatusLine line;
                if (parse_response_head(impl->head, line, impl->fields)) {
                    co_return unexpected(net::detail::net_error(net::errc::malformed_response, "read", "upgrade"));
                }
                impl->status = line.status;
                impl->minor = line.minor;
                if (line.status >= 100 && line.status < 200 && line.status != 101) {
                    co_await forward_informational(w, line.status, impl->fields);
                    continue;
                }
                co_return impl;
            }
        }

        async::task<> proxy_upgrade(tracked_ptr<ProxyState> p, request in, response_writer w, string target) {
            auto& inimpl = *RequestAccess::impl(in);
            Outgoing out;
            out.method = inimpl.method;
            auto u = net::url::parse(target);
            if (!u) {
                answer_error(*p, w, in, net::detail::net_error(net::errc::invalid_url, "proxy", net::detail::unparsed_url_in_message(target)));
                co_return;
            }
            out.target = *u;
            out.fields = outgoing_fields(*p, inimpl, true);
            if (p->rewrite) {
                request r(out.method, target);
                r.headers() = out.fields;
                p->rewrite(r, in);
                auto& ri = *RequestAccess::impl(r);
                if (!ri.url) {
                    answer_error(*p, w, in, net::detail::net_error(net::errc::invalid_url, "proxy", net::detail::unparsed_url_in_message(ri.url_text)));
                    co_return;
                }
                out.target = *ri.url;
                out.fields = ri.fields;
                if (!ri.authorization.empty()) {
                    // an Authorization the rewrite set goes as on the plain
                    // path (DESIGN 1033)
                    out.authorization = ri.authorization.clone();
                }
                if (!ri.secret_fields.empty()) {
                    out.secret_fields = ri.secret_fields;   // the rewrite's secret fields, as on the plain path (DESIGN 1347)
                }
                RequestAccess::forget_secrets(r);   // the library's own request: its copies done with
            }
            if (auto e = unsendable(out)) {
                answer_error(*p, w, in, *e);
                co_return;
            }
            auto routed = route_for(*p->cfg, *p->pool, out);
            if (!routed) {
                answer_error(*p, w, in, routed.error());
                co_return;
            }
            Route route = *routed;
            if (route.kind == Route::Kind::forward) {
                route.kind = Route::Kind::tunnel;   // an upgrade goes through a tunnel, never forwarded
            }
            const time_point deadline = p->cfg->timeout > duration::zero() ? sgcl::clock::now() + p->cfg->timeout : time_point();
            auto dialed = co_await dial_origin(p->cfg, out, deadline, route, p->pool, false);
            if (!dialed.c) {
                answer_error(*p, w, in, route.kind == Route::Kind::direct ? client_error(dialed.c.error(), out) : dialed.c.error());
                co_return;
            }
            net::connection back = *dialed.c;
            back.set_deadline(deadline);
            // the request's head toward the backend (the client's fields, the
            // head limit), across the backend's write: counted (RULES 3.6 e,
            // DESIGN 1429)
            sgcl::detail::CountedString head;
            head.reserve(512);
            head += out.method.as_string_view();
            head += ' ';
            head += out.target->request_target().as_string_view();
            head += " HTTP/1.1\r\n";
            if (!HeadersAccess::count(out.fields, "host")) {
                head += "Host: ";
                head += out.target->host().as_string_view();
                head += "\r\n";
            }
            const bool secret = !out.authorization.empty() || !out.secret_fields.empty();
            for (auto& f : HeadersAccess::fields(out.fields)) {
                if (!out.authorization.empty() && iequal(f.first.as_string_view(), "authorization")) {
                    continue;   // the secret wins: one Authorization (RFC 9110 §11.6.2)
                }
                if (for_the_proxy(f.first.as_string_view())) {
                    continue;   // an upgrade goes straight or through a tunnel, never to a proxy that forwards: it would reach the backend (DESIGN 1347)
                }
                if (!out.secret_fields.empty() && secret_field_of(out.secret_fields, f.first.as_string_view())) {
                    continue;   // the secret field of the name replaces it (DESIGN 1347)
                }
                head += f.first.as_string_view();
                head += ": ";
                head += f.second.as_string_view();
                head += "\r\n";
            }
            bool head_written = false;
            if (secret) {
                // the head with its Authorization line and its secret
                // fields' lines in wiping storage of its exact size, lent to
                // the write and zeroed once written (DESIGN 1033, 1347);
                // `head` never holds a byte of them
                const std::string_view v = out.authorization.as_string_view();
                size_t n = head.size() + (v.empty() ? 0 : 15 + v.size() + 2) + 2;
                for (auto& f : out.secret_fields) {
                    if (!for_the_proxy(f.name.as_string_view())) {   // left out as the plain one
                        n += f.name.size() + 2 + f.value.size() + 2;
                    }
                }
                crypto::secret_bytes all(n);
                byte* at = all.as_span().data();
                auto put = [&at](std::string_view t) {
                    sgcl::detail::copy_bytes(at, t.data(), t.size());
                    at += t.size();
                };
                put(std::string_view(head.data(), head.size()));
                if (!v.empty()) {
                    put("Authorization: ");
                    put(v);
                    put("\r\n");
                }
                for (auto& f : out.secret_fields) {
                    if (for_the_proxy(f.name.as_string_view())) {
                        continue;
                    }
                    put(f.name.as_string_view());
                    put(": ");
                    put(f.value.as_string_view());
                    put("\r\n");
                }
                put("\r\n");
                out.authorization.clear();
                out.secret_fields.clear();
                auto sent = co_await net::detail::async_lent_write(back, span<const byte>(all));   // lent: this frame keeps it
                all = crypto::secret_bytes();
                head_written = bool(sent);
            } else {
                head += "\r\n";
                head_written = co_await write_text(back, std::move(head));
            }
            if (!head_written) {
                (void)back.close();
                answer_error(*p, w, in, client_error(io::error(std::make_error_code(std::errc::broken_pipe), "write", ""), out));
                co_return;
            }
            // a body the request had (rare before a switch) goes as it came
            if (inimpl.body) {
                auto sent = co_await io::async_copy(back, in.body());
                if (!sent) {
                    (void)back.close();
                    answer_error(*p, w, in, client_error(sent.error(), out));
                    co_return;
                }
            }
            tracked_ptr wire = make_tracked<Wire>(back);
            auto got = co_await upgrade_head(p, wire, w);
            if (!got) {
                (void)back.close();
                answer_error(*p, w, in, client_error(got.error(), out));
                co_return;
            }
            tracked_ptr<ResponseImpl> resimpl = *got;
            const string asked = inimpl.fields.get("Upgrade");
            if (resimpl->status != 101) {
                // not switched: an answer as any other, its body off this
                // connection, which ends with it
                BodyFraming framing;
                if (!response_framing(resimpl->fields, resimpl->status, out.method.as_string_view() == "HEAD", framing)) {
                    (void)back.close();
                    answer_error(*p, w, in, client_error(net::errc::malformed_response, out));
                    co_return;
                }
                if (framing.kind == Framing::length) {
                    resimpl->content_length.emplace(framing.length);
                }
                resimpl->url = *out.target;
                resimpl->body = make_tracked<Body>(wire, framing, 0, true);
                resimpl->body->set_on_end([back](bool) {
                    (void)back.close();
                });
                back.set_deadline(time_point());
                co_await pass_response(p, in, w, ResponseAccess::make(resimpl));
                co_return;
            }
            const string agreed = resimpl->fields.get("Upgrade");
            if (!iequal(agreed.as_string_view(), asked.as_string_view())) {
                (void)back.close();
                answer_error(*p, w, in, net::detail::net_error(net::errc::malformed_response, "proxy", string::concat("the backend switched to \"", agreed, "\", not \"", asked, '"')));
                co_return;
            }
            // what the client sent past its upgrade head, across the 101's
            // write: counted (RULES 3.6 e, DESIGN 1429)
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
            const tracked_ptr<TunnelSet> set = p->tunnels;
            if (set) {
                set->add(client, back);
            }
            back.set_deadline(time_point());
            // the 101 passed back as it came, less the hop's own fields
            headers fields = end_to_end(resimpl->fields, true, true, [](std::string_view) {
                return false;
            });
            if (!p->via.empty()) {
                fields.set("Via", string::concat(resimpl->minor == 0 ? "1.0 " : "1.1 ", p->via));
            }
            // the backend's 101 and the bytes it sent past it, across the
            // client's write: counted (RULES 3.6 e, DESIGN 1429)
            sgcl::detail::CountedString answer = "HTTP/1.1 101 Switching Protocols\r\n";
            for (auto& f : HeadersAccess::fields(fields)) {
                answer += f.first.as_string_view();
                answer += ": ";
                answer += f.second.as_string_view();
                answer += "\r\n";
            }
            answer += "\r\n";
            answer += wire->view();   // what the backend sent past its head
            wire->consume(wire->buffered());
            const bool limited = set && p->upgrade_idle > duration::zero();
            if (limited) {   // a tunnel's first writes: each within its idle limit, as a relay's are
                client.set_write_deadline(sgcl::clock::now() + p->upgrade_idle);
            }
            bool ok = co_await write_text(client, std::move(answer));
            if (ok) {
                if (limited) {
                    back.set_write_deadline(sgcl::clock::now() + p->upgrade_idle);
                }
                ok = co_await write_text(back, std::move(rest));
            }
            if (!ok) {
                (void)client.close();
                (void)back.close();
                if (set) {
                    set->forget(client, back);
                }
                co_return;
            }
            if (limited) {
                client.set_write_deadline(time_point());
                back.set_write_deadline(time_point());
            }
            if (set) {   // forward_proxy's tunnel: ended by the server's close too
                co_await tunnel_relay(client, back, p->upgrade_idle, in.stop());
                set->forget(client, back);
            } else {
                (void)co_await async::when_any(client.async_copy_to(back), back.async_copy_to(client));
            }
            (void)co_await client.async_close();
            (void)co_await back.async_close();
        }

        optional<string> proxy_key(const ProxyState& p, const request& in) {
            if (p.policy != 3) {
                return nullopt;
            }
            string k;
            switch (p.key_from) {
                case 0: {
                    auto a = in.remote_endpoint().address();
                    if (!a.is_v4() && !a.is_v6()) {
                        return nullopt;
                    }
                    k = a.to_string();
                    break;
                }
                case 1: k = in.header(p.key_name); break;
                case 2: k = in.cookie(p.key_name); break;
                default: k = in.query(p.key_name); break;
            }
            if (k.empty()) {
                return nullopt;
            }
            return k;
        }

        async::task<> proxy_serve(tracked_ptr<ProxyState> p, request in, response_writer w) {
            auto& inimpl = *RequestAccess::impl(in);
            const optional<string> key = proxy_key(*p, in);
            string path_holder;
            std::string_view path;
            std::string_view query;
            request_path_query(inimpl, path_holder, path, query);
            const bool upgrade = !inimpl.h2 && inimpl.minor == 1 && HeadersAccess::count(inimpl.fields, "upgrade") && named_by_connection(inimpl.fields, "upgrade");
            // rules-lint: ok one bit a configured upstream; the program's own, held for the call it awaits
            TriedSet tried;
            ActiveCount active;
            if (upgrade) {
                long i = choose_backend(*p, tried, key);
                if (i < 0) {
                    answer_error(*p, w, in, net::detail::net_error(net::errc::server_closed, "proxy", "no backend"));
                    co_return;
                }
                auto& b = *p->backends[size_t(i)];
                active.hold(&b);
                co_await proxy_upgrade(p, in, w, join_target(b.url, b.origin.as_string_view(), b.path.as_string_view(), b.query.as_string_view(), path, query));
                co_return;
            }
            const std::string_view method = inimpl.method.as_string_view();
            const bool has_body = (bool)inimpl.body;
            const bool may_retry = p->retries > 0 && p->backends.size() > 1 && idempotent_method(method);
            optional<vector<byte>> replay;
            if (has_body && may_retry && inimpl.content_length && *inimpl.content_length <= p->retry_body_bytes) {
                auto all = co_await in.async_bytes();
                if (!all) {
                    w.error(inimpl.body->error_status() == 413 ? status::content_too_large : status::bad_request);
                    co_return;
                }
                replay.emplace(std::move(*all));
            }
            const headers fields = outgoing_fields(*p, inimpl, false);
            auto hook = [w](int code, http::headers f) {
                return forward_informational(w, code, std::move(f));
            };
            for (int attempt = 0;; ++attempt) {
                long i = choose_backend(*p, tried, key);
                if (i < 0) {
                    answer_error(*p, w, in, net::detail::net_error(net::errc::server_closed, "proxy", "no backend"));
                    co_return;
                }
                tried.add(size_t(i));
                auto& b = *p->backends[size_t(i)];
                active.hold(&b);
                request out(inimpl.method, join_target(b.url, b.origin.as_string_view(), b.path.as_string_view(), b.query.as_string_view(), path, query));
                auto& outimpl = *RequestAccess::impl(out);
                outimpl.fields = fields;
                if (replay) {
                    out.set_body(*replay);
                } else if (has_body) {
                    out.set_body(in.body(), inimpl.content_length);
                }
                outimpl.no_redirects = true;
                outimpl.on_informational = hook;
                outimpl.stop = inimpl.stop;
                if (p->rewrite) {
                    p->rewrite(out, in);
                }
                auto res = co_await send_request(p->cfg, p->pool, RequestAccess::impl(out));
                RequestAccess::forget_secrets(out);   // the library's own request: its Authorization and secret fields zeroed once sent (RULES 3.17; DESIGN 1347)
                if (!res) {
                    if (has_body && inimpl.body->failed()) {
                        // the client's body broke (gone, past the limit, its
                        // framing): no fault of the backend's
                        if (!w.header_sent()) {
                            w.error(inimpl.body->error_status() == 413 ? status::content_too_large : status::bad_request);
                        }
                        co_return;
                    }
                    backend_failed(*p, b);
                    const bool streamed = has_body && !replay;
                    if (may_retry && !streamed && attempt < p->retries && !inimpl.stop.stop_requested()) {
                        continue;
                    }
                    answer_error(*p, w, in, res.error());
                    co_return;
                }
                backend_succeeded(b);
                co_await pass_response(p, in, w, *res);
                co_return;
            }
        }

        // One round of the checks: each backend asked in turn, its answer
        // its health; false when the proxy is gone or closed. A coroutine of
        // its own, ended with the round, so that what the round holds of the
        // proxy (its state, the walk over its backends, the views of its
        // fields, the request's temporaries) lies in this frame, which nothing
        // reaches once the round is over: the loop's frame, asleep between
        // rounds, keeps only the weak pointer and the interval. A build
        // without optimization keeps every local of a coroutine in its frame
        // after its scope ends, and a loop that kept the round in its own
        // frame held the proxy's state through it while it slept: a proxy
        // dropped without close() was checked for good (DESIGN 938)
        async::task<bool> health_round(weak_ptr<ProxyState> weak) {
            auto p = weak.lock();
            if (!p || p->closed.load()) {
                co_return false;
            }
            for (size_t i = 0; i < p->backends.size(); ++i) {
                if (p->closed.load()) {
                    co_return false;
                }
                tracked_ptr<ProxyBackend> b = p->backends[i];
                request r("GET", join_target(b->url, b->origin.as_string_view(), b->path.as_string_view(), b->query.as_string_view(), p->health_path.as_string_view(), {}));
                RequestAccess::impl(r)->no_redirects = true;
                async::stop_source stop;
                stop.stop_after(p->health_timeout);
                r.set_stop(stop.token());
                auto res = co_await send_request(p->cfg, p->pool, RequestAccess::impl(r));
                bool ok = res && res->status() >= 200 && res->status() < 400;
                if (res) {
                    res->close();
                }
                b->healthy.store(ok, std::memory_order_relaxed);
            }
            co_return true;
        }

        async::task<> health_loop(weak_ptr<ProxyState> weak, duration interval) noexcept {
            do {
                co_await async::sleep(interval);
            } while (co_await health_round(weak));
        }
    }

    auto reverse_proxy::options::default_client() -> http::client {
        http::client c;
        c.proxy = http::proxy();
        c.max_idle_per_host = 256;
        return c;
    }

    reverse_proxy::reverse_proxy(const vector<string>& backends, const options& o)
    : _s(make_tracked<detail::ProxyState>()) {
        if (backends.empty()) {
            throw invalid_argument("http::reverse_proxy: no backend");
        }
        for (auto& text : backends) {
            auto u = net::url::parse(text);
            if (!u || (u->scheme() != "http" && u->scheme() != "https") || !u->has_host()) {
                throw invalid_argument("http::reverse_proxy: a backend is an http:// or https:// URL");
            }
            tracked_ptr b = make_tracked<detail::ProxyBackend>(*u);
            b->text = text;
            b->origin = string::concat(u->scheme(), "://", u->host());
            auto path = u->path();
            b->path = path == "/" ? string() : path;
            b->query = u->query();
            _s->backends.push_back(b);
        }
        _s->client = o.client;
        _s->client.credentials.reset();   // the settings below hold them, closed by close()
        _s->cfg = detail::ClientAccess::settings(o.client);
        _s->pool = detail::ClientAccess::pool(o.client);
        _s->rewrite = o.rewrite;
        _s->modify_response = o.modify_response;
        _s->error_handler = o.error_handler;
        _s->flush_interval = o.flush_interval;
        _s->buffer_size = o.buffer_size ? o.buffer_size : 1;
        _s->preserve_host = o.preserve_host;
        _s->x_forwarded = o.x_forwarded;
        _s->forwarded = o.forwarded;
        _s->via = o.via;
        _s->policy = int(o.policy);
        _s->key_from = uint8_t(o.key.from);
        _s->key_name = o.key.name;
        if (o.policy == balancing::consistent_hash && _s->backends.size() > 1) {
            // the URLs as given are the nodes: two proxies of one list agree
            hash::ring r(o.ring_points ? o.ring_points : 160);
            for (auto& b : _s->backends) {
                r.add(b->text);
            }
            _s->ring = r;
        }
        _s->max_fails = o.max_fails;
        _s->fail_timeout = o.fail_timeout;
        _s->health_path = o.health_path;
        _s->health_interval = o.health_interval > duration::zero() ? o.health_interval : std::chrono::seconds(10);
        _s->health_timeout = o.health_timeout > duration::zero() ? o.health_timeout : std::chrono::seconds(5);
        _s->retries = o.retries > 0 ? o.retries : 0;
        _s->retry_body_bytes = o.retry_body_bytes;
        if (!_s->health_path.empty()) {
            if (_s->health_path.as_string_view().front() != '/') {
                _s->health_path = string::concat("/", _s->health_path);
            }
            async::go(detail::health_loop(weak_ptr<detail::ProxyState>(_s), _s->health_interval));
        }
    }

    auto reverse_proxy::backends() const -> vector<backend> {
        vector<backend> out;
        const int64_t now = detail::proxy_now();
        for (auto& b : _s->backends) {
            backend x;
            x.url = b->text;
            x.healthy = b->available(now);
            x.active = b->active.load(std::memory_order_relaxed);
            x.requests = b->requests.load(std::memory_order_relaxed);
            x.failures = b->failures.load(std::memory_order_relaxed);
            out.push_back(std::move(x));
        }
        return out;
    }

    void reverse_proxy::close() const {
        _s->closed.store(true);
        _s->client.close_idle_connections();
        // the client's credentials zeroed (RULES 3.17): the settings its
        // exchanges share, at once or by the exchange copying them beside
        // this, and the pool's spaces answered with them dropped
        detail::close_settings(*_s->pool, *_s->cfg);
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        void TunnelSet::add(const net::connection& a, const net::connection& b) {
            {
                std::lock_guard g(lock);
                open.push_back(a);
                open.push_back(b);
            }
            count.fetch_add(1, std::memory_order_relaxed);
        }

        void TunnelSet::close() {
            vector<net::connection> now;
            {
                std::lock_guard g(lock);
                now = open;
            }
            for (auto& c : now) {
                (void)c.close();
            }
        }

        async::task<> tunnel_pump(net::connection from, net::connection to, duration idle, tracked_ptr<net::detail::RelayActivity> activity, async::event done) noexcept {
            co_await net::detail::relay_pump(from, to, idle, activity);
            done.set();
        }

        async::task<bool> write_text(net::connection c, sgcl::detail::CountedString bytes) noexcept {
            if (bytes.empty()) {
                co_return true;
            }
            const string text(std::string_view(bytes.data(), bytes.size()));   // the write keeps it: managed (RULES 3.6 c)
            sgcl::detail::CountedString().swap(bytes);   // not held twice across the write
            auto r = co_await c.async_write(text);
            co_return (bool)r;
        }
    }
}

namespace sgcl::inline v1::net::http {
    auto reverse_proxy::operator()(request r, response_writer w) const noexcept -> async::task<> {
        return detail::proxy_serve(_s, std::move(r), std::move(w));
    }
}
