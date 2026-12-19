//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/cache.h>
#include <sgcl/net/http/cookie_jar.h>
#include <sgcl/net/http/form.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/proxy.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/url.h>
#include <src/core/detail/counted_memory.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/detail/write_part.h>
#include <src/net/http/detail/auth.h>
#include <src/net/http/detail/client_use.h>
#include <src/net/http/detail/h2/error.h>
#include <src/net/http/detail/h2/hpack.h>
#include <src/net/http/detail/h2/stream.h>
#include <src/net/http/detail/h2/transport.h>
#include <src/net/http/detail/parser.h>
#include <src/net/http/detail/wire.h>

#include <sgcl/net/http/client.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/random.h>
#include <sgcl/compress/limits.h>
#include <sgcl/async/select.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/compress/brotli.h>
#include <sgcl/compress/zlib.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/net/socks5.h>
#include <sgcl/async/timeout.h>
#include <src/net/http/detail/cache_control.h>
#include <src/net/detail/lent.h>
#include <src/net/detail/secret_text.h>
#include <src/net/connection_state.h>
#include <src/net/http/cache_state.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_state.h>
#include <src/net/http/client_state.h>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <src/net/detail/url_text.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        bool Outgoing::replayable() const noexcept {
            return body_kind != RequestBodyKind::stream;
        }

        auto CancelWatch::watch(tracked_ptr<CancelWatch> w) noexcept -> async::task<> {
            while (!w->done.load()) {
                bool stopped = false;
                co_await async::select(w->stop.on_stop([&] { stopped = true; }), async::timeout(WatchPeriod, [] {}));
                if (stopped) {
                    if (!w->done.load()) {
                        w->cancel();
                    }
                    co_return;
                }
            }
        }

        tracked_ptr<CancelWatch> CancelWatch::arm(const async::stop_token& stop, const net::connection& c, const tracked_ptr<http::detail::h2::ClientH2>& h, uint32_t id) {
            if (!stop.stop_possible()) {
                return tracked_ptr<CancelWatch>();
            }
            tracked_ptr w = make_tracked<CancelWatch>();
            w->stop = stop;
            w->conn = c;
            w->h2 = h;
            w->stream = id;
            w->timer = async::detail::add_weak_timer(due(sgcl::clock::now()), weak_ptr<void>(w), &CancelWatch::fire);
            return w;
        }

        void CancelWatch::fire(void* p) {
            auto w = static_cast<CancelWatch*>(p);
            if (w->done.load()) {
                return;
            }
            if (w->stop.stop_requested()) {
                w->cancel();
                return;
            }
            async::go(watch(tracked_ptr<CancelWatch>(w)));
        }

        string redacted_proxy(const string& text) noexcept {
            std::string_view v = text.as_string_view();
            size_t from = v.find("://");
            from = from == std::string_view::npos ? 0 : from + 3;
            size_t end = v.find_first_of("/?#", from);
            size_t at = v.rfind('@', end == std::string_view::npos ? v.size() : end);
            if (at == std::string_view::npos || at < from) {
                return text;
            }
            return string::concat(v.substr(0, from), "***", v.substr(at));
        }

        string proxy_pool_key(const ProxyTarget& t, const crypto::secret_bytes& key) noexcept {
            if (t.password.empty()) {
                return t.named;
            }
            const auto mac = crypto::hmac<crypto::sha256>::of(span<const byte>(t.password.as_span().data(), t.password.size()), key.as_span());
            char hex[33];
            static constexpr char digits[] = "0123456789abcdef";
            for (size_t i = 0; i < 16; ++i) {
                hex[2 * i] = digits[unsigned(mac[i]) >> 4];
                hex[2 * i + 1] = digits[unsigned(mac[i]) & 15];
            }
            hex[32] = 0;
            return string::concat(t.named, '#', std::string_view(hex, 32));
        }

        expected<Route, io::error> route_for(const ClientSettings& cfg, Pool& pool, const Outgoing& o) noexcept {
            Route r;
            const net::url& t = *o.target;
            const bool https = t.scheme() == "https";
            const string& chosen = https ? cfg.proxy.https : cfg.proxy.http;
            if (chosen.empty() || no_proxy_matches(cfg.proxy.no_proxy.as_string_view(), net::detail::UrlAccess::host_as_written(t).as_string_view(), t.effective_port())) {
                r.key = origin_key(t);
                return r;
            }
            auto p = parse_proxy_url(chosen);
            if (!p) {
                return unexpected(io::error(p.error().code(), o.method, string::concat(net::detail::url_in_message(t), " (proxy ", redacted_proxy(chosen), ')')));
            }
            string via;
            if (!p->password.empty()) {
                // the key's one reader beside the close that zeroes it: under
                // the pool's lock, closed after the mark (DESIGN 1351)
                std::lock_guard<std::mutex> g(pool.lock);
                if (pool.closed.load(std::memory_order_relaxed)) {
                    return unexpected(client_error(closed_error(), o));
                }
                // rules-lint: ok K6: the pool key: the hex of an HMAC of the password under the pool's random key, no secret's bytes
                via = proxy_pool_key(*p, pool.proxy_key);
            } else {
                via = proxy_pool_key(*p, pool.proxy_key);   // rules-lint: ok K6: the pool key holds the user, host and port and the hex of an HMAC of the password under the pool's random key, never the password's bytes (proxy_pool_key's comment; DESIGN 769)
            }
            if (p->kind == ProxyKind::socks5 || p->kind == ProxyKind::socks5h) {
                r.kind = Route::Kind::socks;
                r.key = string::concat(via, '|', origin_key(t));
            } else if (https) {
                r.kind = Route::Kind::tunnel;
                r.key = string::concat(via, '|', origin_key(t));
            } else {
                r.kind = Route::Kind::forward;
                r.key = string::concat(via, '|');
            }
            r.via = std::move(*p);
            return r;
        }

        io::error proxy_error(error_code code, const Outgoing& o, const Route& r, std::string_view answered) noexcept {
            if (answered.empty()) {
                return io::error(code, o.method, string::concat(net::detail::url_in_message(*o.target), " (through proxy ", r.via->shown, ')'));
            }
            return io::error(code, o.method, string::concat(net::detail::url_in_message(*o.target), " (through proxy ", r.via->shown, ", which answered ", answered, ')'));
        }

        optional<io::error> unsendable(const Outgoing& o) {
            auto fail = [](const std::string& what) {
                return io::error(std::make_error_code(std::errc::invalid_argument), "send", string(what));
            };
            auto visible = [](std::string_view s) {
                for (unsigned char c : s) {
                    if (c <= 0x20 || c >= 0x7F) {
                        return false;
                    }
                }
                return true;
            };
            if (!is_token(o.method.as_string_view())) {
                return fail("invalid method: " + printable(o.method.as_string_view()));
            }
            auto target = o.target->request_target();
            if (target.empty() || !visible(target.as_string_view())) {
                return fail("invalid target: " + printable(target.as_string_view()));
            }
            if (!HeadersAccess::count(o.fields, "host") && !visible(o.target->host().as_string_view())) {
                return fail("invalid host: " + printable(o.target->host().as_string_view()));
            }
            if (auto e = invalid_field(o.fields)) {
                return fail(std::string(e->as_string_view()));
            }
            for (unsigned char c : o.authorization.as_string_view()) {
                if (!field_value_char(c)) {
                    return fail("invalid header value: Authorization");   // the value never in the message
                }
            }
            if (!o.secret_fields.empty()) {
                if (auto e = unsendable_secret_fields(o.secret_fields)) {
                    return e;
                }
            }
            return nullopt;
        }

        // The names the client writes itself or that end at the hop (Host,
        // the framing, the connection's own: RFC 9110 §7.6.1, RFC 9113
        // §8.2.2), which a secret field would repeat beside the client's own
        static bool reserved_secret_name(std::string_view n) noexcept {
            return iequal(n, "host") || iequal(n, "content-length") || iequal(n, "transfer-encoding")
                || iequal(n, "connection") || iequal(n, "keep-alive") || iequal(n, "proxy-connection") || iequal(n, "te") || iequal(n, "upgrade");
        }

        optional<io::error> unsendable_secret_fields(const vector<SecretField>& fields) {
            auto fail = [](std::string what) {
                return io::error(std::make_error_code(std::errc::invalid_argument), "send", string(what));
            };
            for (auto& f : fields) {
                const std::string_view n = f.name.as_string_view();
                if (!is_token(n)) {
                    return fail("invalid header name: " + printable(n));
                }
                if (iequal(n, "authorization")) {
                    return fail("invalid secret header: Authorization (set_authorization)");
                }
                if (reserved_secret_name(n)) {
                    return fail("invalid secret header: " + printable(n) + " (the client's own)");
                }
                for (unsigned char c : f.value.as_string_view()) {
                    if (!field_value_char(c)) {
                        return fail("invalid header value: " + printable(n));   // the name, never the value
                    }
                }
            }
            return nullopt;
        }

        // This hop's Authorization secret as a field value (RFC 9110 §5.5:
        // no CR, LF, NUL or other control but HTAB), whoever made it (the
        // program, a token source's server): checked where it is set, as
        // unsendable checks the fields; the value never in the message
        // (RULES 4 "Errors")
        optional<io::error> unsendable_authorization(std::string_view value) {
            for (unsigned char c : value) {
                if (!field_value_char(c)) {
                    return io::error(std::make_error_code(std::errc::invalid_argument), "send", string("invalid header value: Authorization"));
                }
            }
            return nullopt;
        }

        optional<io::error> unsendable_authorization(const Outgoing& o) {
            return unsendable_authorization(o.authorization.as_string_view());
        }

        slice<const byte> body_in_memory(const Outgoing& o) noexcept {
            if (o.body_kind == RequestBodyKind::text) {
                return as_bytes(o.text.as_slice());
            }
            if (o.body_kind == RequestBodyKind::bytes) {
                return o.bytes.as_slice();
            }
            if (o.body_kind == RequestBodyKind::held) {
                return o.held;
            }
            return slice<const byte>();
        }

        // The head up to its last field: the request line, Host, the
        // fields (the program's Authorization left out when the request
        // has its secret, which replaces it; its Proxy-Authorization left
        // out unless the proxy forwards, for_the_proxy), the framing; no
        // line from the proxy URL, no Authorization secret, no final CRLF
        void head_lines(std::string& s, const Outgoing& o, bool& chunked, const ProxyTarget* forward) noexcept {
            s.reserve(256);
            s += o.method.as_string_view();
            s += ' ';
            if (forward) {
                s += o.target->scheme().as_string_view();
                s += "://";
                s += o.target->host().as_string_view();
            }
            s += o.target->request_target().as_string_view();
            s += " HTTP/1.1\r\n";
            if (!HeadersAccess::count(o.fields, "host")) {
                s += "Host: ";
                s += o.target->host().as_string_view();   // with the port when one is written
                s += "\r\n";
            }
            const bool secret = !o.authorization.empty();
            const bool fields = !o.secret_fields.empty();
            for (auto& f : HeadersAccess::fields(o.fields)) {
                auto n = f.first.as_string_view();
                if (iequal(n, "content-length") || iequal(n, "transfer-encoding") || (secret && iequal(n, "authorization"))) {
                    continue;
                }
                if (!forward && for_the_proxy(n)) {
                    continue;   // a field for a proxy that forwards: through a tunnel or straight it would reach the origin (DESIGN 1347)
                }
                if (fields && secret_field_of(o.secret_fields, n)) {
                    continue;   // the secret field of the name replaces the program's (DESIGN 1347)
                }
                s += n;
                s += ": ";
                s += f.second.as_string_view();
                s += "\r\n";
            }
            chunked = false;
            auto m = o.method.as_string_view();
            bool expects_body = m == "POST" || m == "PUT" || m == "PATCH";
            switch (o.body_kind) {
                case RequestBodyKind::none:
                    if (expects_body) {
                        s += "Content-Length: 0\r\n";
                    }
                    break;
                case RequestBodyKind::text:
                    s += "Content-Length: " + std::to_string(o.text.size()) + "\r\n";
                    break;
                case RequestBodyKind::bytes:
                    s += "Content-Length: " + std::to_string(o.bytes.size()) + "\r\n";
                    break;
                case RequestBodyKind::held:
                    s += "Content-Length: " + std::to_string(o.held.size()) + "\r\n";
                    break;
                case RequestBodyKind::secret:
                    s += "Content-Length: " + std::to_string(secret_body_of(o).size()) + "\r\n";   // the length is no secret
                    break;
                case RequestBodyKind::stream:
                    if (o.stream_length) {
                        s += "Content-Length: " + std::to_string(*o.stream_length) + "\r\n";
                    } else {
                        s += "Transfer-Encoding: chunked\r\n";
                        chunked = true;
                    }
                    break;
                case RequestBodyKind::form:
                    s += "Content-Length: " + std::to_string(*o.stream_length) + "\r\n";
                    break;
            }
        }

        bool proxy_line(const Outgoing& o, const ProxyTarget* forward) noexcept {
            return forward && forward->has_credentials() && !HeadersAccess::count(o.fields, "proxy-authorization")
                && !secret_field_of(o.secret_fields, "proxy-authorization");
        }

        std::string request_bytes(const Outgoing& o, bool& chunked, const ProxyTarget* forward) noexcept {
            std::string s;
            head_lines(s, o, chunked, forward);
            s += "\r\n";
            if (auto body = body_in_memory(o); !body.empty() && body.size() < BodyInPlaceMin) {
                s.append(reinterpret_cast<const char*>(body.data()), body.size());
            }
            return s;
        }

        crypto::secret_bytes secret_request_bytes(const Outgoing& o, bool& chunked, const ProxyTarget* forward) noexcept {
            std::string s;
            head_lines(s, o, chunked, forward);   // no secret byte in it: its growth frees none
            crypto::secret_text proxy = proxy_line(o, forward) ? forward->basic() : crypto::secret_text();
            slice<const byte> body = body_in_memory(o);
            if (body.size() >= BodyInPlaceMin) {
                body = slice<const byte>();
            }
            const std::string_view secret_body = secret_body_of(o);   // whole, whatever its length (DESIGN 1608)
            constexpr std::string_view ProxyName = "Proxy-Authorization: ";
            constexpr std::string_view Name = "Authorization: ";
            size_t n = s.size() + (proxy.empty() ? 0 : ProxyName.size() + proxy.size() + 2)
                     + (o.authorization.empty() ? 0 : Name.size() + o.authorization.size() + 2) + 2 + body.size() + secret_body.size();
            auto written = [forward](const SecretField& f) {
                return forward || !for_the_proxy(f.name.as_string_view());   // as head_lines leaves out the plain one
            };
            for (auto& f : o.secret_fields) {
                if (written(f)) {
                    n += f.name.size() + 2 + f.value.size() + 2;
                }
            }
            crypto::secret_bytes out(n);
            byte* at = out.as_span().data();
            auto put = [&at](std::string_view v) {
                sgcl::detail::copy_bytes(at, v.data(), v.size());
                at += v.size();
            };
            put(s);
            if (!proxy.empty()) {
                put(ProxyName);
                put(proxy.as_string_view());
                put("\r\n");
            }
            if (!o.authorization.empty()) {
                put(Name);
                put(o.authorization.as_string_view());
                put("\r\n");
            }
            for (auto& f : o.secret_fields) {
                if (!written(f)) {
                    continue;
                }
                put(f.name.as_string_view());
                put(": ");
                put(f.value.as_string_view());
                put("\r\n");
            }
            put("\r\n");
            if (!body.empty()) {
                put(std::string_view(reinterpret_cast<const char*>(body.data()), body.size()));
            }
            put(secret_body);
            return out;
        }

        constinit std::atomic<uint64_t> body_watches_begun = {0};
        constinit std::atomic<uint64_t> body_watches_ended = {0};

        void BodyWatch::begin() {
            if (answer) {
                return;
            }
            body_watches_begun.fetch_add(1, std::memory_order_relaxed);
            answer = make_tracked<EarlyAnswer>();
            c.set_read_deadline(deadline);
            net::detail::ConnectionAccess::impl(c).set_write_piece(WatchedWritePiece);   // a refusal ends the write within a piece (reset after the body)
            async::go(watch_answer(answer, wire, c, max_head, o.informational));   // the hook copied: the task keeps nothing of the exchange's frame
        }

        async::task<> watch_answer(tracked_ptr<EarlyAnswer> w, tracked_ptr<Wire> wire, net::connection c, size_t max_head,
                                   function<async::task<>(int, http::headers)> informational) noexcept {
            for (;;) {
                auto head = co_await wire->read_head(max_head);
                if (!head || !*head) {
                    w->head = std::move(head);   // the end or an error: the sending goes on, the exchange reports it after
                    break;
                }
                StatusLine line;
                http::headers fields;
                const bool parsed = !parse_response_head(**head, line, fields);
                if (parsed && line.status >= 100 && line.status < 200 && line.status != 101 && w->interim < Max1xx) {
                    // 100 Continue, 103 Early Hints: not the answer, the body goes on
                    ++w->interim;
                    if (informational) {
                        co_await informational(line.status, std::move(fields));
                    }
                    continue;
                }
                // the final head. A refusal (300 or above, or a head the
                // exchange will refuse) stops the body: the write waiting now
                // ended by its deadline, every later one refused at once
                // (RFC 9112 §9.5). A 2xx (or 101) is kept and the body goes on
                // to its end: a server may answer at once and read on (RFC
                // 9110 §10.1.1, rfc9110.txt:4495, full duplex); the exchange
                // reads the response after the body, as without a watch
                const bool refusal = !parsed || line.status >= 300 || (line.status < 200 && line.status != 101);
                w->head = std::move(head);
                if (refusal) {
                    w->answered.store(true);
                    c.set_write_deadline(sgcl::clock::now());
                }
                break;
            }
            body_watches_ended.fetch_add(1, std::memory_order_relaxed);
            w->done.set();
        }

        async::task<expected<void, io::error>> write_parts(net::connection c, vector<net::detail::WritePart> parts, BodyWatch& watch) noexcept {
            auto s = net::detail::ConnectionAccess::impl(c).start_write_parts(parts);
            expected<size_t, io::error> r = std::move(s.done);
            if (s.rest) {
                watch.begin();
                r = co_await std::move(*s.rest);
            }
            if (!r) {
                co_return io::detail::fail(r);
            }
            co_return expected<void, io::error>();
        }

        // rules-lint: ok the program's request head, held for the call it awaits
        async::task<expected<void, io::error>> write_head_and_body(net::connection c, std::string head, slice<const byte> body, BodyWatch& watch,
                                                                   crypto::secret_bytes secret) noexcept {
            auto& impl = net::detail::ConnectionAccess::impl(c);
            const span<const byte> lent = secret.empty() ? span<const byte>(reinterpret_cast<const byte*>(head.data()), head.size())
                                                         : span<const byte>(secret);   // lent: the frame keeps the head
            const bool in_head = body.size() < BodyInPlaceMin;
            const bool large = body.size() > UnwatchedBodyMax;   // past the unwatched bytes: watched even when no write waits
            vector<net::detail::WritePart> parts;   // held by this frame to the rest's end
            if (!in_head) {
                parts.push_back(net::detail::WritePart(lent));
                parts.push_back(large ? body.first(UnwatchedBodyMax) : body);
            }
            auto s = in_head ? impl.start_lent_write(lent) : impl.start_write_parts(parts);
            expected<size_t, io::error> r = std::move(s.done);
            if (s.rest) {
                watch.begin();
                r = co_await std::move(*s.rest);
            }
            if (!secret.empty()) {
                secret = crypto::secret_bytes();   // the head with a credential written, or not: zeroed now (DESIGN 1033)
            }
            if (r && large) {
                watch.begin();
                if (watch.answered()) {
                    watch.cut = true;   // refused: the rest not sent
                } else {
                    auto w = co_await c.async_write(body.subslice(UnwatchedBodyMax));   // in pieces, the deadline looked at before each
                    if (!w) {
                        co_return io::detail::fail(w);
                    }
                }
            }
            if (!r) {
                co_return io::detail::fail(r);
            }
            co_return expected<void, io::error>();
        }

        async::task<expected<void, io::error>> write_stream(net::connection c, io::reader stream, optional<uint64_t> length, bool chunked, BodyWatch& watch,
                                                            bool& source_failed) noexcept {
            tracked_ptr block = make_tracked<io::detail::CopyBlock>();   // managed: the stream's read may run on the pool, its slice holds the block
            uint64_t sent = 0;
            char size_line[24];
            vector<net::detail::WritePart> parts;
            for (;;) {
                size_t room = config::io_copy_buffer_size;
                if (length) {
                    if (sent == *length) {
                        break;
                    }
                    room = size_t(std::min<uint64_t>(room, *length - sent));
                }
                if (watch.answered()) {
                    watch.cut = true;
                    co_return expected<void, io::error>();   // refused: no block of the stream read again
                }
                slice<byte> buf(block, block->data(), room);
                auto n = co_await stream.async_read(buf);
                if (!n) {
                    source_failed = true;
                    co_return io::detail::fail(n);
                }
                if (*n == 0) {
                    if (length) {
                        source_failed = true;
                        co_return io::detail::fail(io::error(io::errc::unexpected_eof, "write", "body"));
                    }
                    break;
                }
                if (watch.answered()) {
                    watch.cut = true;
                    co_return expected<void, io::error>();   // answered: the rest is not sent (the exchange sees the answer)
                }
                if (chunked) {
                    // the size line, the bytes where they were read and the
                    // CRLF: one write (the line in this frame, the CRLF static)
                    int k = std::snprintf(size_line, sizeof(size_line), "%zx\r\n", *n);
                    parts.clear();
                    parts.push_back(net::detail::WritePart(span<const byte>(reinterpret_cast<const byte*>(size_line), size_t(k))));   // lent: this frame's
                    parts.push_back(slice<const byte>(buf.first(*n)));
                    parts.push_back(net::detail::WritePart(span<const byte>(reinterpret_cast<const byte*>("\r\n"), 2)));   // lent: static
                    auto r = co_await write_parts(c, std::move(parts), watch);
                    if (!r) {
                        co_return io::detail::fail(r);
                    }
                } else if (!watch.answer) {
                    // begun without waiting until a write would wait: then
                    // the watch begins, once, and the blocks after it are
                    // written the waiting way (no try before each: the
                    // socket's next send is the one the wait needs)
                    auto s = net::detail::ConnectionAccess::impl(c).start_write(slice<const byte>(buf.first(*n)));
                    expected<size_t, io::error> w = std::move(s.done);
                    if (s.rest) {
                        watch.begin();
                        w = co_await std::move(*s.rest);
                    }
                    if (!w) {
                        co_return io::detail::fail(w);
                    }
                } else {
                    auto w = co_await c.async_write(buf.first(*n));
                    if (!w) {
                        co_return io::detail::fail(w);
                    }
                }
                sent += *n;
                if (!watch.answer && sent > UnwatchedBodyMax) {
                    watch.begin();   // no write waited: watched from here all the same
                }
            }
            if (chunked && watch.answered()) {
                watch.cut = true;   // no terminator: the body did not end
            } else if (chunked) {
                auto s = net::detail::ConnectionAccess::impl(c).start_lent_write(span<const byte>(reinterpret_cast<const byte*>("0\r\n\r\n"), 5));   // lent: static
                expected<size_t, io::error> w = std::move(s.done);
                if (s.rest) {
                    watch.begin();
                    w = co_await std::move(*s.rest);
                }
                if (!w) {
                    co_return io::detail::fail(w);
                }
            }
            co_return expected<void, io::error>();
        }

        net::tls::config tls_for(const net::tls::config& base, const net::url& u, duration timeout) noexcept {
            net::tls::config c = base;
            if (c.server_name.empty()) {
                std::string host(net::detail::UrlAccess::host_as_written(u).as_string_view());
                if (host.size() > 1 && host.front() == '[' && host.back() == ']') {
                    host = host.substr(1, host.size() - 2);   // an IPv6 address, verified by its bytes
                }
                c.server_name = string(std::string_view(host));
            }
            if (timeout > duration::zero() && timeout < c.handshake_timeout) {
                c.handshake_timeout = timeout;
            }
            return c;
        }

        // The transport of a dial connected: held in the pool's list of
        // connections in use (a close meanwhile closes it, and the steps over
        // it end); false when the pool was closed, the transport closed
        static bool hold_transport(Pool& pool, Dialed& d, const net::connection& c) noexcept {
            tracked_ptr<BusyConnection> b = Pool::busy_record(c);   // made before the pool's lock (RULES 3.8)
            b->transport = weak_ptr<net::detail::ConnImpl>(tracked_ptr<net::detail::ConnImpl>(&net::detail::ConnectionAccess::impl(c)));   // its cell too
            if (!pool.hold(*b)) {
                (void)c.close();
                return false;
            }
            d.held = std::move(b);
            return true;
        }

        // The dial's end: a failure the close caused answers closed; a
        // connection made after the close is closed as it comes; the record
        // names the connection made over the transport; let go of where the
        // caller does not keep it held
        static void dial_ended(Pool& pool, Dialed& d, bool keep) noexcept {
            if (!d.c) {
                if (pool.closed.load()) {
                    d.c = io::detail::fail(closed_error());
                }
            } else if (d.held && !pool.rebind(*d.held, *d.c)) {
                (void)d.c->close();
                d.c = io::detail::fail(closed_error());
            }
            if (d.held && (!keep || !d.c)) {
                pool.let_go(*d.held);
                d.held = nullptr;
            }
        }

        async::task<Dialed> default_dial(const net::url& u, duration timeout, net::tls::config tls, tracked_ptr<Pool> pool, bool keep) noexcept {
            Dialed d;
            // rules-lint: ok the program's address, held for the call it awaits
            std::string address(net::detail::UrlAccess::host_as_written(u).as_string_view());
            address += ':';
            address += std::to_string(u.effective_port());
            const string where = string(std::string_view(address));
            const async::stop_token stop = pool->dials.token();   // the client's close() stops the connect (DESIGN 1351)
            if (u.scheme() != "https") {
                d.c = co_await net::detail::dial(where, stop, timeout > duration::zero() ? sgcl::clock::now() + timeout : time_point());
                if (d.c && keep && !hold_transport(*pool, d, *d.c)) {
                    d.c = io::detail::fail(closed_error());
                }
                dial_ended(*pool, d, keep);
                co_return d;
            }
            // the TCP connect and the handshake within handshake_timeout, as
            // tls::async_connect has them, the transport held in the pool
            // across the handshake, so that a close ends it
            net::tls::config c = tls_for(tls, u, timeout);
            const time_point deadline = sgcl::clock::now() + c.handshake_timeout;
            for (int attempt = 0;; ++attempt) {
                auto t = co_await net::detail::dial(where, stop, deadline);
                if (!t) {
                    d.c = std::move(t);
                    break;
                }
                if (!hold_transport(*pool, d, *t)) {
                    d.c = io::detail::fail(closed_error());
                    break;
                }
                d.c = co_await net::tls::detail::co_client(*t, c, deadline);
                vector<byte> retry = (d.c || attempt) ? vector<byte>() : net::tls::ech_retry_configs(d.c.error());
                if (retry.empty() || pool->closed.load()) {
                    break;
                }
                // ECH rejected with retry_configs from a server authenticated
                // for the public name: once more with them (RFC 9849 §6.1.6),
                // as tls::async_connect does
                pool->let_go(*d.held);
                d.held = nullptr;
                c.ech_config_list = retry;
            }
            dial_ended(*pool, d, keep);
            co_return d;
        }

        async::task<TunnelResult> open_tunnel(net::connection c, string authority, crypto::secret_text authorization, size_t max_head, time_point deadline) noexcept {
            TunnelResult out;
            c.set_deadline(deadline);
            crypto::secret_bytes request = connect_request(authority, authorization.as_string_view());
            authorization.clear();
            auto w = co_await net::detail::async_lent_write(c, span<const byte>(request));   // lent: this frame keeps it
            request = crypto::secret_bytes();   // zeroed once written (the proxy's credentials, DESIGN 1033)
            if (!w) {
                (void)c.close();
                out.code = w.error().code();
                co_return out;
            }
            tracked_ptr block = make_tracked<io::detail::CopyBlock>();   // managed: the slice of a read holds it
            sgcl::detail::CountedString got;   // the proxy's answer (its head, max_head at most) across the reads: counted (RULES 3.6 e, DESIGN 1433)
            size_t searched = 0;   // how far the search for the head's end has gone: linear in the head, each byte searched at most three times, whatever the reads' sizes (DESIGN 1628)
            for (;;) {
                size_t room = std::min<size_t>(config::io_copy_buffer_size, max_head + 1 - std::min(got.size(), max_head));
                auto n = co_await c.async_read(slice<byte>(block, block->data(), room));
                if (!n || *n == 0) {
                    (void)c.close();
                    out.code = n ? make_error_code(io::errc::unexpected_eof) : n.error().code();
                    co_return out;
                }
                got.append(reinterpret_cast<const char*>(block->data()), *n);
                auto a = read_connect_answer(got, max_head, searched);
                if (a.result == ConnectAnswer::kind::more) {
                    searched = head_search_resume(got.size());   // a line's end cut between two reads found by the next
                    continue;
                }
                if (a.result == ConnectAnswer::kind::established) {
                    c.set_deadline(time_point());
                    co_return out;
                }
                (void)c.close();
                if (a.status) {
                    out.answered = string::concat(std::to_string(a.status), a.reason.empty() ? "" : " ", a.reason);
                }
                out.code = a.result == ConnectAnswer::kind::auth_required ? make_error_code(net::errc::proxy_auth_required)
                           : a.result == ConnectAnswer::kind::refused   ? make_error_code(net::errc::proxy_refused)
                                                                         : make_error_code(net::errc::malformed_proxy_response);
                co_return out;
            }
        }

        async::task<Dialed> dial_through_proxy(tracked_ptr<ClientSettings> cfg, const Outgoing& o, const Route& r, duration timeout, tracked_ptr<Pool> pool,
                                               bool keep) noexcept {
            // the connection to the proxy held in the pool from its connect
            // to the dial's end (the TLS, the CONNECT or SOCKS5's handshake,
            // the origin's TLS over it), so that the client's close() ends
            // every step; the connect itself stopped by it (DESIGN 1351)
            Dialed d;
            auto end = [&](expected<net::connection, io::error> c) {
                d.c = std::move(c);
                dial_ended(*pool, d, keep);
                if (!d.c && d.c.error().code() == io::errc::closed && pool->closed.load()) {
                    d.c = io::detail::fail(client_error(closed_error(), o));   // the request named, as the proxy's errors name it
                }
                return std::move(d);
            };
            const ProxyTarget& p = *r.via;
            const time_point deadline = timeout > duration::zero() ? sgcl::clock::now() + timeout : time_point();
            auto left = [&] {
                if (deadline == time_point()) {
                    return duration::zero();
                }
                auto rest = duration(std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - sgcl::clock::now()));
                return rest > duration::zero() ? rest : duration(std::chrono::nanoseconds(1));
            };
            expected<net::connection, io::error> c = net::connection();
            if (cfg->dial) {
                async::stop_source stop(pool->dials.token());   // the client's close() stops it too: a dial of the program's that heeds its token
                if (timeout > duration::zero()) {
                    stop.stop_after(timeout);
                }
                auto at = net::url::parse(string::concat(p.kind == ProxyKind::https ? "https://" : "http://", p.host, ':', std::to_string(p.port), '/'));
                if (!at) {
                    co_return end(io::detail::fail(proxy_error(make_error_code(net::errc::invalid_url), o, r)));
                }
                c = co_await cfg->dial(*at, stop.token());
            } else {
                c = co_await net::detail::dial(p.address(), pool->dials.token(), deadline);
            }
            if (!c) {
                co_return end(io::detail::fail(pool->closed.load() ? closed_error() : proxy_error(c.error().code(), o, r)));
            }
            if (!hold_transport(*pool, d, *c)) {
                co_return end(io::detail::fail(closed_error()));
            }
            if (p.kind == ProxyKind::https) {
                net::tls::config tc = cfg->tls;
                // rules-lint: ok the program's proxy, held for the call it awaits
                std::string host(p.host.as_string_view());
                if (host.size() > 1 && host.front() == '[' && host.back() == ']') {
                    host = host.substr(1, host.size() - 2);
                }
                tc.server_name = string(std::string_view(host));
                tc.alpn = {string("http/1.1")};
                if (timeout > duration::zero() && left() < tc.handshake_timeout) {
                    tc.handshake_timeout = left();
                }
                c = co_await net::tls::async_client(*c, std::move(tc));
                if (!c) {
                    co_return end(io::detail::fail(proxy_error(c.error().code(), o, r)));
                }
            }
            if (r.kind == Route::Kind::forward) {
                co_return end(std::move(c));
            }
            if (r.kind == Route::Kind::tunnel) {
                auto t = co_await open_tunnel(*c, authority_of(*o.target), p.has_credentials() ? p.basic() : crypto::secret_text(), cfg->max_response_header_bytes, deadline);
                if (t.code) {
                    co_return end(io::detail::fail(proxy_error(t.code, o, r, t.answered.as_string_view())));
                }
            } else {
                string target = authority_of(*o.target);
                if (p.kind == ProxyKind::socks5 && !o.target->host_address()) {
                    // socks5://: the name resolved here, its first address
                    // sent; the lookup stopped by the client's close() too
                    async::stop_source stop(pool->dials.token());
                    if (timeout > duration::zero()) {
                        stop.stop_after(left());
                    }
                    auto found = co_await net::dns::async_lookup(o.target->hostname(), stop.token());
                    if (!found || found->empty()) {
                        (void)c->close();
                        co_return end(io::detail::fail(client_error(found ? io::error(net::errc::no_suitable_address, "lookup", o.target->hostname()) : found.error(), o)));
                    }
                    // one address goes in the request: the first IPv4 one,
                    // the family more networks reach, else the first
                    ip_address a = (*found)[0];
                    for (const auto& x : *found) {
                        if (x.unmap().is_v4()) {
                            a = x;
                            break;
                        }
                    }
                    target = a.unmap().is_v4() ? string::concat(a.unmap().to_string(), ':', std::to_string(o.target->effective_port()))
                                               : string::concat('[', a.to_string(), "]:", std::to_string(o.target->effective_port()));
                }
                net::socks5::options so;
                so.username = p.username;
                so.password = p.password.clone();   // the handshake's own copy, moved from frame to frame
                so.timeout = timeout > duration::zero() ? left() : duration::zero();
                c = co_await net::socks5::async_client(*c, target, std::move(so));
                if (!c) {
                    co_return end(io::detail::fail(proxy_error(c.error().code(), o, r)));
                }
            }
            if (o.target->scheme() == "https") {
                auto secured = co_await net::tls::async_client(*c, tls_for(cfg->tls, *o.target, timeout > duration::zero() ? left() : duration::zero()));
                if (!secured) {
                    co_return end(io::detail::fail(client_error(secured.error(), o)));
                }
                co_return end(std::move(secured));
            }
            co_return end(std::move(c));
        }

        async::task<Dialed> dial_origin(tracked_ptr<ClientSettings> cfg, const Outgoing& o, time_point deadline, const Route& route, tracked_ptr<Pool> pool,
                                        bool keep) noexcept {
            duration timeout = cfg->connect_timeout;
            if (deadline != time_point()) {
                auto left = duration(std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - sgcl::clock::now()));
                if (left <= duration::zero()) {
                    Dialed late;
                    late.c = io::detail::fail(io::error(error_code(ETIMEDOUT, std::system_category()), "dial", ""));
                    co_return late;
                }
                if (timeout <= duration::zero() || left < timeout) {
                    timeout = left;
                }
            }
            if (route.kind != Route::Kind::direct) {
                co_return co_await dial_through_proxy(cfg, o, route, timeout, pool, keep);
            }
            if (cfg->dial) {
                Dialed d;
                // the client's close() stops it too: a dial of the program's
                // that heeds its token (one that does not runs to its end,
                // its connection closed as it comes: dial_ended)
                async::stop_source stop(pool->dials.token());
                if (timeout > duration::zero()) {
                    stop.stop_after(timeout);
                }
                d.c = co_await cfg->dial(*o.target, stop.token());
                if (d.c && (keep || o.target->scheme() == "https") && !hold_transport(*pool, d, *d.c)) {
                    d.c = io::detail::fail(closed_error());
                } else if (d.c && o.target->scheme() == "https") {
                    // the dial gives the transport, TLS goes over it (Go's
                    // DialContext), the transport held across the handshake
                    d.c = co_await net::tls::async_client(*d.c, tls_for(cfg->tls, *o.target, timeout));
                }
                dial_ended(*pool, d, keep);
                co_return d;
            }
            co_return co_await default_dial(*o.target, timeout, cfg->tls, pool, keep);
        }

        size_t request_block_bound(const Outgoing& o) noexcept {
            constexpr size_t Field = 16;   // a literal's first byte and three integers of at most 5 bytes
            size_t n = 64 + 4 * Field + o.method.size() + o.target->scheme().size() + o.target->host().size() + o.target->request_target().size();
            for (auto& f : HeadersAccess::fields(o.fields)) {
                n += Field + f.first.size() + f.second.size();
            }
            n += Field + 20;                                         // content-length
            n += Field + 13 + o.authorization.size();                // authorization
            for (auto& f : o.secret_fields) {
                n += Field + f.name.size() + f.value.size();         // a secret field (DESIGN 1347)
            }
            return n;
        }

        void RequestBlock::encode(h2::Encoder& e, h2::Bytes& out) const noexcept {
            e.encode(out, ":method", o.method.as_string_view());
            e.encode(out, ":scheme", o.target->scheme().as_string_view());
            auto host = o.fields.get("Host");
            e.encode(out, ":authority", host.empty() ? o.target->host().as_string_view() : trim_ows(host.as_string_view()));
            e.encode(out, ":path", o.target->request_target().as_string_view());
            std::string name;
            for (auto& f : HeadersAccess::fields(o.fields)) {
                auto n = f.first.as_string_view();
                if (iequal(n, "host") || iequal(n, "connection") || iequal(n, "keep-alive") || iequal(n, "proxy-connection")
                    || iequal(n, "transfer-encoding") || iequal(n, "upgrade") || iequal(n, "content-length")) {
                    continue;
                }
                if (iequal(n, "te") && trim_ows(f.second.as_string_view()) != "trailers") {
                    continue;
                }
                if (for_the_proxy(n)) {
                    continue;   // HTTP/2 goes straight or through a tunnel, never to a proxy that forwards: it would reach the origin (DESIGN 1347)
                }
                if (!o.authorization.empty() && iequal(n, "authorization")) {
                    continue;   // the request's secret replaces the program's field (one Authorization, RFC 9110 §11.6.2)
                }
                if (!o.secret_fields.empty() && secret_field_of(o.secret_fields, n)) {
                    continue;   // the secret field of the name replaces the program's (DESIGN 1347)
                }
                name.assign(n);
                for (auto& c : name) {
                    if (c >= 'A' && c <= 'Z') {
                        c = char(c - 'A' + 'a');
                    }
                }
                e.encode(out, name, trim_ows(f.second.as_string_view()));   // no SP or HTAB at either end over HTTP/2 (RFC 9113 §8.2.1; HTTP/1.1's reader drops them)
            }
            auto m = o.method.as_string_view();
            switch (o.body_kind) {
                case RequestBodyKind::none:
                    if (m == "POST" || m == "PUT" || m == "PATCH") {
                        e.encode(out, "content-length", "0");
                    }
                    break;
                case RequestBodyKind::text:
                    e.encode(out, "content-length", std::to_string(o.text.size()));
                    break;
                case RequestBodyKind::bytes:
                    e.encode(out, "content-length", std::to_string(o.bytes.size()));
                    break;
                case RequestBodyKind::held:
                    e.encode(out, "content-length", std::to_string(o.held.size()));
                    break;
                case RequestBodyKind::secret:
                    e.encode(out, "content-length", std::to_string(secret_body_of(o).size()));
                    break;
                case RequestBodyKind::stream:
                case RequestBodyKind::form:
                    if (o.stream_length) {
                        e.encode(out, "content-length", std::to_string(*o.stream_length));
                    }
                    break;
            }
            // last: `out` was reserved to the bound, so it does not grow
            // with a secret in it; each a literal never indexed (§7.1.3)
            if (!o.authorization.empty()) {
                e.encode(out, "authorization", o.authorization.as_string_view());
            }
            for (auto& f : o.secret_fields) {
                if (for_the_proxy(f.name.as_string_view())) {
                    continue;   // left out as the program's plain one
                }
                name.assign(f.name.as_string_view());
                for (auto& c : name) {
                    if (c >= 'A' && c <= 'Z') {
                        c = char(c - 'A' + 'a');
                    }
                }
                e.encode_sensitive(out, name, trim_ows(f.value.as_string_view()));   // no SP or HTAB at either end over HTTP/2, as the program's fields
            }
        }

        // A secret body over HTTP/2 (DESIGN 1608): copied into a room of
        // this exchange's own (managed: a piece in place is a slice of its
        // owner), sent from there as pieces marked secret, each zeroed by
        // the connection's pump once its write ends, done or failed; what
        // the stream never took (its reset, the connection's end) zeroed by
        // _send_data. The machine's output never holds a byte of it, a
        // short body's included
        async::task<expected<void, io::error>> send_secret_body_h2(tracked_ptr<h2::ClientH2> h, uint32_t id, std::string_view text) noexcept {
            vector<byte> room;
            sgcl::detail::VectorOverwrite::resize(room, text.size());   // every byte written now
            sgcl::detail::copy_bytes(room.data(), text.data(), text.size());
            co_return co_await h->send_data_secret(id, room.as_slice(), true);
        }

        async::task<expected<void, io::error>> send_body_h2(tracked_ptr<h2::ClientH2> h, uint32_t id, const Outgoing& o, optional<io::error>& own) noexcept {
            switch (o.body_kind) {
                case RequestBodyKind::none:
                    co_return expected<void, io::error>();
                case RequestBodyKind::text:
                case RequestBodyKind::bytes:
                case RequestBodyKind::held:
                    // in place: the slice holds the request's string or vector
                    // until the connection's write of it is done
                    co_return co_await h->send_data_held(id, body_in_memory(o), true);
                case RequestBodyKind::secret:
                    co_return co_await send_secret_body_h2(h, id, secret_body_of(o));
                case RequestBodyKind::stream:
                case RequestBodyKind::form:
                    break;
            }
            io::reader stream = o.stream;
            if (o.body_kind == RequestBodyKind::form) {
                auto b = form_body(o.form);   // a fresh stream of the form, each attempt its own
                if (!b) {
                    own.emplace(b.error());
                    h->reset(id, h2::ErrorCode::cancel);
                    co_return io::detail::fail(b.error());
                }
                stream = b->first;
            }
            tracked_ptr block = make_tracked<io::detail::CopyBlock>();   // managed: the stream's read may run on the pool, its slice holds the block
            uint64_t sent = 0;
            for (;;) {
                size_t room = config::io_copy_buffer_size;
                if (o.stream_length) {
                    if (sent == *o.stream_length) {
                        break;
                    }
                    room = size_t(std::min<uint64_t>(room, *o.stream_length - sent));
                }
                slice<byte> buf(block, block->data(), room);
                auto n = co_await stream.async_read(buf);
                if (!n) {
                    own.emplace(n.error());
                    h->reset(id, h2::ErrorCode::cancel);
                    co_return io::detail::fail(n);
                }
                if (*n == 0) {
                    if (o.stream_length) {
                        own.emplace(io::error(io::errc::unexpected_eof, "write", "body"));
                        h->reset(id, h2::ErrorCode::cancel);
                        co_return io::detail::fail(*own);
                    }
                    break;
                }
                auto w = co_await h->send_data(id, buf.first(*n), false);
                if (!w) {
                    co_return io::detail::fail(w);
                }
                sent += *n;
            }
            co_return co_await h->send_data(id, slice<const byte>(), true);
        }

        void close_body_reader(const io::reader& stream) noexcept {
            if (!stream) {
                return;
            }
            try {
                (void)stream.close();   // the library's own readers (set_close_body): their close neither waits nor fails
            } catch (...) {
            }
        }

        async::task<> send_body_duplex(tracked_ptr<h2::ClientH2> h, uint32_t id, io::reader stream, bool close) noexcept {
            tracked_ptr block = make_tracked<io::detail::CopyBlock>();
            bool whole = false;
            for (;;) {
                slice<byte> buf(block, block->data(), config::io_copy_buffer_size);
                auto n = co_await stream.async_read(buf);
                if (!n) {
                    h->reset(id, h2::ErrorCode::cancel);
                    break;
                }
                if (*n == 0) {
                    whole = true;
                    break;
                }
                if (!co_await h->send_data(id, buf.first(*n), false)) {
                    break;   // the stream's or the connection's end: the response's reader has it
                }
            }
            if (close) {
                close_body_reader(stream);   // this task read it last: done with it at every end (RequestAccess::set_close_body)
            }
            if (whole) {
                (void)co_await h->send_data(id, slice<const byte>(), true);
            }
        }

        async::task<Attempt> round_trip_h2(tracked_ptr<ClientSettings> cfg, const Outgoing& o, time_point deadline, tracked_ptr<h2::ClientH2> h) noexcept {
            using Fate = h2::ClientStream::Fate;
            Attempt a;
            tracked_ptr st = make_tracked<h2::ClientStream>(tracked_ptr<h2::StreamOwner>(h));
            st->head_request = o.method.as_string_view() == "HEAD";
            const bool has_body = o.body_kind == RequestBodyKind::stream || o.body_kind == RequestBodyKind::form
                                  || (o.body_kind == RequestBodyKind::text && !o.text.empty())
                                  || (o.body_kind == RequestBodyKind::bytes && !o.bytes.empty())
                                  || (o.body_kind == RequestBodyKind::held && !o.held.empty())
                                  || !secret_body_of(o).empty();
            st->wants_informational = (bool)o.informational;
            if (o.secret_response) {
                st->wipe = true;   // before its HEADERS go: no DATA of it comes before (DESIGN 1608)
                h->wipes.store(true, std::memory_order_relaxed);
            }
            if (o.stop.stop_requested()) {
                a.error = client_error(canceled_error(), o);
                co_return a;
            }
            RequestBlock block(o);
            if (!h->open(st, block, !has_body)) {
                a.error = client_error(h2::stream_reset_error("write", h2::ErrorCode::refused_stream), o);
                a.retry_any = true;   // never sent
                co_return a;
            }
            h->arm(st, deadline, time_point());
            // a stop resets the stream until its body has ended
            tracked_ptr<CancelWatch> watch = CancelWatch::arm(o.stop, net::connection(), h, st->id);
            optional<io::error> own;
            if (has_body && o.duplex && o.body_kind == RequestBodyKind::stream) {
                o.take_body();
                async::go(send_body_duplex(h, st->id, o.stream, o.close_body));   // beside the response: the head may come before the body's end
            } else if (has_body) {
                if (o.body_kind == RequestBodyKind::stream) {
                    o.take_body();
                }
                (void)co_await send_body_h2(h, st->id, o, own);   // a failure shows as the stream's fate; an early answer wins
                if (o.body_kind == RequestBodyKind::stream) {
                    close_taken_body(o);   // done with it, whatever the stream's fate
                }
            }
            if (cfg->response_header_timeout > duration::zero()) {
                h->arm(st, time_point(), sgcl::clock::now() + cfg->response_header_timeout);
            }
            Fate fate = Fate::open;
            for (;;) {
                if (o.informational) {
                    for (auto& x : h->take_informational(st)) {
                        co_await o.informational(x.first, x.second);
                    }
                }
                fate = h->fate_of(st);
                if (fate != Fate::open) {
                    break;
                }
                (void)co_await st->headed.receive();
            }
            if (fate == Fate::headed) {
                tracked_ptr<ResponseImpl> impl = st->head;
                impl->url = *o.target;
                impl->body->set_on_end([st, watch](bool) {
                    st->cancel_timers();
                    if (watch) {
                        watch->finish();
                    }
                });
                a.result = ResponseAccess::make(impl);
                co_return a;
            }
            st->cancel_timers();
            if (watch) {
                watch->finish();
            }
            if (o.stop.stop_requested()) {
                a.error = client_error(canceled_error(), o);
                co_return a;
            }
            if (own) {
                a.error = client_error(*own, o);   // our stream failed and we reset: its error, not the reset's
                co_return a;
            }
            switch (fate) {
                case Fate::refused:
                    a.retry_any = true;
                    a.error = client_error(h2::stream_reset_error("read", h2::ErrorCode::refused_stream), o);
                    break;
                case Fate::unprocessed:
                case Fate::lost:
                    a.retry_idempotent = true;
                    a.error = client_error(io::error(std::make_error_code(std::errc::connection_reset), "read", ""), o);
                    break;
                case Fate::timed_out:
                    a.error = client_error(io::error(error_code(ETIMEDOUT, std::system_category()), "read", ""), o);
                    break;
                case Fate::too_large:
                    a.error = client_error(net::errc::header_too_large, o);
                    break;
                case Fate::malformed:
                    a.error = client_error(net::errc::malformed_response, o);
                    break;
                case Fate::closed:
                    a.error = client_error(closed_error(), o);   // the client's close(): never again (DESIGN 1351)
                    break;
                default:
                    a.error = client_error(h2::stream_reset_error("read", h2::ErrorCode::cancel), o);
                    break;
            }
            co_return a;
        }

        async::task<Attempt> round_trip(tracked_ptr<ClientSettings> cfg, tracked_ptr<Pool> pool, const Outgoing& o, time_point deadline, bool may_reuse) noexcept {
            Attempt a;
            if (pool->closed.load()) {
                a.error = client_error(closed_error(), o);   // the client's close(): before a connection is taken or dialed, a retry too (DESIGN 1351)
                co_return a;
            }
            auto routed = route_for(*cfg, *pool, o);
            if (!routed) {
                a.error = routed.error();
                co_return a;
            }
            const Route& route = *routed;
            const string& key = route.key;
            const bool https = o.target->scheme() == "https";
            const bool forward = route.kind == Route::Kind::forward;
            // a dial's error: complete when it came through a proxy
            auto dial_error = [&](const io::error& e) {
                return route.kind == Route::Kind::direct ? client_error(e, o) : e;
            };
            optional<IdleConnection> idle = may_reuse ? pool->take(key, cfg->idle_timeout) : optional<IdleConnection>();
            optional<net::connection> fresh;
            // the HTTP/1.1 connection's record in the pool's list of those in
            // use (DESIGN 1351): from take() or the dial, let go of where the
            // connection goes back or is closed
            tracked_ptr<BusyConnection> held;
            if (!idle && !forward && (https ? cfg->http2 : cfg->h2c)) {
                // HTTP/2: a connection of the origin with room, or the one
                // being dialed waited for, or a dial of this request's
                for (;;) {
                    if (pool->closed.load()) {
                        a.error = client_error(closed_error(), o);   // closed while it waited for another's dial
                        co_return a;
                    }
                    if (auto h = pool->take_h2(key)) {
                        co_return co_await round_trip_h2(cfg, o, deadline, h);
                    }
                    async::event mine;
                    if (auto other = pool->begin_dial(key, mine)) {
                        if (deadline == time_point()) {
                            co_await *other;
                        } else if (!co_await async::with_deadline(await_event(*other), deadline)) {
                            a.error = client_error(io::error(error_code(ETIMEDOUT, std::system_category()), "dial", ""), o);
                            co_return a;
                        }
                        if (may_reuse) {
                            idle = pool->take(key, cfg->idle_timeout);   // the server chose HTTP/1.1
                            if (idle) {
                                break;
                            }
                        }
                        continue;
                    }
                    const uint32_t known_limit = pool->h2_limit(key);
                    auto dialed = co_await dial_origin(cfg, o, deadline, route, pool, true);
                    tracked_ptr<h2::ClientH2> h;
                    bool refused = false;   // made after the client's close(): closed at once
                    if (dialed.c) {
                        const bool h2 = !https || [&] {
                            auto st = net::tls::state_of(*dialed.c);
                            return st && st->alpn == "h2";
                        }();
                        if (h2) {
                            if (dialed.held) {
                                pool->let_go(*dialed.held);   // the pool's HTTP/2 list holds it from here
                                dialed.held = nullptr;
                            }
                            h = make_tracked<h2::ClientH2>(*dialed.c, transport_settings(*cfg, known_limit));
                            h->set_on_closed([pool, key, h] {
                                pool->remove_h2(key, h);
                            });
                            h2::ClientH2::start(h);
                            (void)h->reserve();
                            if (!pool->add_h2(key, h)) {
                                async::detail::QuietWakes quiet;
                                h->close_now();
                                refused = true;
                            }
                        }
                    }
                    pool->end_dial(key, mine);
                    if (!dialed.c) {
                        a.error = dial_error(dialed.c.error());
                        co_return a;
                    }
                    if (refused) {
                        a.error = client_error(closed_error(), o);
                        co_return a;
                    }
                    if (h) {
                        co_return co_await round_trip_h2(cfg, o, deadline, h);
                    }
                    fresh = *dialed.c;   // HTTP/1.1 (ALPN)
                    held = dialed.held;
                    break;
                }
            }
            bool reused = (bool)idle;
            net::connection c;
            tracked_ptr<Wire> wire;
            // a failure before the body's end: the record out of the list
            // (its connection closed by the caller)
            auto let_go = [&] {
                if (held) {
                    pool->let_go(*held);
                    held = nullptr;
                }
            };
            if (idle) {
                c = idle->c;
                wire = idle->wire;
                held = idle->busy;
                // a request that may not go twice (retriable) looks first
                // whether the server ended the pooled connection while it
                // waited: then nothing of it has gone and it goes again on a
                // new connection, whatever its method (Go's
                // errServerClosedIdle with nothingWrittenError); once its
                // bytes went, a failure is the answer (RFC 9110 §9.2.2)
                // (a stream's body, never sent twice, looks too). Every
                // request looks at the bytes already in the buffer, which
                // costs nothing: a pooled connection holding bytes nobody
                // asked for (a 408 the server wrote before it closed) would
                // give them as the answer
                if (wire->buffered() || ((!o.retriable() || !o.replayable()) && wire->peer_gone())) {
                    (void)c.close();
                    let_go();
                    const bool stopped = o.stop.stop_requested();
                    a.retry = !stopped;
                    a.nothing_written = true;
                    a.error = client_error(stopped ? canceled_error() : io::error(std::make_error_code(std::errc::connection_reset), "write", ""), o);
                    co_return a;
                }
            } else {
                if (!fresh) {
                    auto dialed = co_await dial_origin(cfg, o, deadline, route, pool, true);
                    if (!dialed.c) {
                        a.error = dial_error(dialed.c.error());
                        co_return a;
                    }
                    fresh = *dialed.c;
                    held = dialed.held;
                }
                c = *fresh;
                wire = make_tracked<Wire>(c);
            }
            // a stop closes the connection until the body has ended
            if (o.stop.stop_requested()) {
                (void)c.close();
                let_go();
                a.error = client_error(canceled_error(), o);
                co_return a;
            }
            tracked_ptr<CancelWatch> watch = CancelWatch::arm(o.stop, c, nullptr, 0);
            // a failure past here: the watch ended, a stop's the error
            auto failed = [&](const io::error& e) {
                if (watch) {
                    watch->finish();
                }
                wire->let_go_room();   // the exchange failed, its watch done: a head's room past io's block not left to the sweep (DESIGN 1388)
                let_go();
                a.error = o.stop.stop_requested() ? client_error(canceled_error(), o) : e;
            };
            c.set_write_deadline(deadline);
            bool chunked = false;
            const ProxyTarget* via = forward ? &*route.via : nullptr;
            // rules-lint: ok the program's request bytes, held for the call it awaits
            std::string bytes;
            crypto::secret_bytes secret_head;   // a head with a credential (DESIGN 1033): built at its size, zeroed once written
            if (!o.authorization.empty() || !o.secret_fields.empty() || o.body_kind == RequestBodyKind::secret || proxy_line(o, via)) {
                secret_head = secret_request_bytes(o, chunked, via);
            } else {
                bytes = request_bytes(o, chunked, via);
            }
            if (o.secret_response) {
                // marked before the request goes: the body's first bytes may
                // come with the head, and every move of the buffer from then
                // on zeroes what it leaves (DESIGN 1608); for the connection's
                // life, a pooled one's next exchanges included
                wire->wipe = true;
            }
            // the read side watched from the first write that waits (DESIGN
            // 1057): an answer before the body's end stops the body
            BodyWatch body_watch{c, wire, o, cfg->max_response_header_bytes, deadline, nullptr};
            bool source_failed = false;   // the body's own stream failed, not the connection
            auto written = co_await write_head_and_body(c, std::move(bytes), body_in_memory(o), body_watch, std::move(secret_head));
            const bool streamed = o.body_kind == RequestBodyKind::stream || o.body_kind == RequestBodyKind::form;
            if (written && streamed && body_watch.answered()) {
                body_watch.cut = true;   // answered after the head: the stream not read, not sent
            } else if (written && o.body_kind == RequestBodyKind::stream) {
                o.take_body();
                written = co_await write_stream(c, o.stream, o.stream_length, chunked, body_watch, source_failed);
                close_taken_body(o);   // done with it, whatever its write's fate
            } else if (written && o.body_kind == RequestBodyKind::form) {
                auto b = form_body(o.form);   // a fresh stream of the form, each attempt its own
                source_failed = !b;
                written = b ? co_await write_stream(c, b->first, o.stream_length, false, body_watch, source_failed) : expected<void, io::error>(io::detail::fail(b.error()));
            }
            // an answer that came while the body went out is the response,
            // the write's failure (its deadline put in the past) not
            // reported. A write that failed by the peer's end (a reset, a
            // close) leaves to the read what the connection already holds:
            // a response there is the answer, else the write's error is
            if (body_watch.answer) {
                net::detail::ConnectionAccess::impl(c).set_write_piece(0);   // the body is over: the connection's writes as before
            }
            const bool answered = body_watch.answered();
            // the request did not go whole (a write the answer ended, a
            // rest left unsent): its connection is not kept. An answer that
            // came after the request went whole is an ordinary response
            const bool cut = body_watch.cut || (!written && answered);
            optional<io::error> write_error;
            if (!written && !answered) {
                const bool stopped = o.stop.stop_requested();
                const error_code wc = written.error().code();
                // the peer's end, listed: what it sent before is read below;
                // any other failure (a stop, a deadline, the own close, the
                // body's own stream, an error of the system) is the result
                const bool peer_end = wc == std::errc::broken_pipe || wc == std::errc::connection_reset || wc == std::errc::connection_aborted
                                   || wc == io::errc::unexpected_eof;
                if (source_failed || stopped || !peer_end) {
                    (void)co_await c.async_close();
                    if (body_watch.answer) {
                        co_await body_watch.answer->done;   // its read ended by the close
                    }
                    a.retry = reused && !stopped;
                    failed(client_error(written.error(), o));
                    co_return a;
                }
                write_error.emplace(client_error(written.error(), o));
            }
            auto header_deadline = cfg->response_header_timeout > duration::zero() ? sgcl::clock::now() + cfg->response_header_timeout : time_point();
            c.set_read_deadline(header_deadline == time_point() ? deadline : (deadline == time_point() || header_deadline < deadline ? header_deadline : deadline));   // a watch's read waiting is woken to it
            tracked_ptr impl = make_tracked<ResponseImpl>();
            StatusLine line;
            bool first = true;
            int interim = 0;   // the 1xx heads before the final one: at most Max1xx (Go's max1xxResponses)
            tracked_ptr<EarlyAnswer> watched = body_watch.answer;   // what the watch read, taken once
            for (;;) {
                expected<optional<string>, io::error> head = optional<string>();
                if (watched) {
                    co_await watched->done;
                    head = std::move(watched->head);
                    interim = watched->interim;
                    first = interim == 0;
                    watched = nullptr;
                } else {
                    head = co_await wire->read_head(cfg->max_response_header_bytes);
                }
                if (write_error && (!head || !*head)) {
                    // no response head after a write the peer ended: the write's error, its retry rule
                    (void)co_await c.async_close();
                    a.retry = reused && !o.stop.stop_requested();
                    failed(*write_error);
                    co_return a;
                }
                if (!head || !*head) {
                    (void)co_await c.async_close();
                    a.retry = reused && first && !o.stop.stop_requested() && (!head ? head.error().code() == std::errc::connection_reset || head.error().code() == std::errc::broken_pipe : true);
                    if (!head) {
                        failed(client_error(head.error().code() == net::errc::header_too_large ? net::detail::net_error(net::errc::header_too_large, "read", "") : head.error(), o));
                    } else {
                        failed(client_error(io::error(io::errc::unexpected_eof, "read", ""), o));
                    }
                    co_return a;
                }
                first = false;
                impl->head = **head;
                impl->fields = http::headers();
                if (parse_response_head(impl->head, line, impl->fields)) {
                    (void)co_await c.async_close();
                    failed(client_error(net::errc::malformed_response, o));
                    co_return a;
                }
                if (line.status >= 100 && line.status < 200 && line.status != 101) {
                    // 100 Continue, 103 Early Hints: the final response follows;
                    // a server that sends them without end is broken (or hostile)
                    if (++interim > Max1xx) {
                        (void)co_await c.async_close();
                        failed(client_error(net::errc::malformed_response, o));
                        co_return a;
                    }
                    if (o.informational) {
                        co_await o.informational(line.status, impl->fields);
                    }
                    continue;
                }
                if (line.status == 408 && reused && interim == 0 && o.retriable() && o.replayable()) {
                    // a 408 as the first head of a pooled connection: the
                    // server's end of it while it was idle (RFC 9110 §15.5.9:
                    // the client may repeat the request, on a new connection
                    // where this one is not usable), written before it came, as Go's
                    // transport takes it; nothing here tells it from a 408 the
                    // server gave this request after reading part of it, so a
                    // request that may go twice goes once more on a new
                    // connection, where a 408 is the response. One that may
                    // not keeps the 408 (the pool looked at its connection)
                    (void)co_await c.async_close();
                    a.retry = !o.stop.stop_requested();
                    failed(client_error(io::error(std::make_error_code(std::errc::connection_reset), "read", ""), o));
                    co_return a;
                }
                break;
            }
            BodyFraming framing;
            if (!response_framing(impl->fields, line.status, o.method.as_string_view() == "HEAD", framing)) {
                (void)co_await c.async_close();
                failed(client_error(net::errc::malformed_response, o));
                co_return a;
            }
            c.set_read_deadline(deadline);
            impl->status = line.status;
            impl->minor = line.minor;
            impl->url = *o.target;
            if (framing.kind == Framing::length) {
                impl->content_length.emplace(framing.length);
            } else if (framing.kind == Framing::none && HeadersAccess::count(impl->fields, "content-length")) {
                optional<uint64_t> cl;
                content_length(impl->fields, cl);
                set_optional(impl->content_length, cl);
            }
            bool keep = line.minor == 1 ? !HeadersAccess::has_token(impl->fields, "connection", "close")
                                        : HeadersAccess::has_token(impl->fields, "connection", "keep-alive");
            keep = keep && framing.kind != Framing::until_close && line.status != 101 && !cut && !write_error;   // an answer before the body's end: never pooled
            impl->body = make_tracked<Body>(wire, framing, 0, true);
            if (o.secret_response) {
                impl->body->set_wipe();   // the body's bytes zeroed where they leave the wire's buffer (DESIGN 1608)
            }
            size_t most = cfg->max_idle_per_host;
            duration idle_timeout = cfg->idle_timeout;
            impl->body->set_on_end([pool, key, c, wire, keep, most, idle_timeout, watch, held](bool clean) {
                if (watch) {
                    watch->finish();
                }
                if (clean && keep && wire->buffered() == 0) {
                    c.set_deadline(time_point());
                    wire->trim();   // a large head's room not kept by an idle connection
                    pool->put(key, IdleConnection{c, wire, sgcl::clock::now(), held}, most, idle_timeout);   // let go of in the list under put's lock
                } else {
                    wire->let_go_room();   // the connection's work done: not left to the sweep (DESIGN 1388)
                    if (held) {
                        pool->let_go(*held);
                    }
                    (void)c.close();
                }
            });
            a.result = ResponseAccess::make(impl);
            co_return a;
        }

        string merged_cookie(const http::headers& fields, const vector<string>& reset, const string& from_jar) noexcept {
            std::string out;
            for (auto& f : HeadersAccess::fields(fields)) {
                if (!iequal(f.first.as_string_view(), "cookie")) {
                    continue;
                }
                std::string_view v = f.second.as_string_view();
                while (!v.empty()) {
                    auto semi = v.find(';');
                    auto pair = trim_ows(v.substr(0, semi));
                    v = semi == std::string_view::npos ? std::string_view() : v.substr(semi + 1);
                    if (pair.empty()) {
                        continue;
                    }
                    auto name = trim_ows(pair.substr(0, pair.find('=')));
                    bool again = false;
                    for (auto& r : reset) {
                        again = again || r.as_string_view() == name;
                    }
                    if (!again) {
                        if (!out.empty()) {
                            out += "; ";
                        }
                        out += pair;
                    }
                }
            }
            if (!from_jar.empty()) {
                if (!out.empty()) {
                    out += "; ";
                }
                out += from_jar.as_string_view();
            }
            return string(std::string_view(out));
        }

        optional<http::headers> with_jar(const cookie_jar& jar, const Outgoing& o, const vector<string>& reset) noexcept {
            string from_jar = jar.header(*o.target);
            if (from_jar.empty() && (reset.empty() || !HeadersAccess::count(o.fields, "cookie"))) {
                return nullopt;
            }
            http::headers fields = o.fields;
            string merged = merged_cookie(o.fields, reset, from_jar);
            if (merged.empty()) {
                fields.erase("Cookie");
            } else {
                fields.set("Cookie", merged);
            }
            return fields;
        }

        tracked_ptr<AuthSpace> find_space(Pool& pool, const string& origin, std::string_view path) noexcept {
            std::lock_guard<std::mutex> g(pool.lock);
            tracked_ptr<AuthSpace> best;
            for (auto& s : pool.auth_spaces) {
                if (s->origin == origin && path.starts_with(s->path.as_string_view()) && (!best || s->path.size() > best->path.size())) {
                    best = s;
                }
            }
            return best;
        }

        // A space the pool lets go is closed, its password zeroed (RULES
        // 3.17)
        bool keep_space(Pool& pool, const tracked_ptr<AuthSpace>& sp, ClientSettings& cfg) noexcept {
            std::lock_guard<std::mutex> g(pool.lock);
            if (pool.closed.load(std::memory_order_relaxed)) {
                return false;   // the client's close(), marked under this lock: an exchange's 401 answered after it keeps no space (DESIGN 1351)
            }
            {
                const crypto::detail::KeyUse<ClientSettings> use(cfg);
                if (!use) {
                    return false;
                }
            }
            for (auto& s : pool.auth_spaces) {
                if (s->origin == sp->origin && s->realm == sp->realm) {
                    if (s != sp) {
                        crypto::detail::close_keys(*s);
                        s = sp;
                    }
                    return true;
                }
            }
            if (pool.auth_spaces.size() >= 256) {
                crypto::detail::close_keys(*pool.auth_spaces.front());
                pool.auth_spaces.erase(pool.auth_spaces.begin());   // the oldest dropped: a client of many realms
            }
            pool.auth_spaces.push_back(sp);
            return true;
        }

        std::string target_of(const net::url& u) {
            std::string out(u.path().as_string_view());
            if (out.empty()) {
                out = "/";
            }
            if (u.has_query()) {
                out += '?';
                out += u.query().as_string_view();
            }
            return out;
        }

        optional<std::string_view> auth_body_of(const Outgoing& o) noexcept {
            switch (o.body_kind) {
                case RequestBodyKind::none:
                    return std::string_view();
                case RequestBodyKind::text:
                    return o.text.as_string_view();
                case RequestBodyKind::bytes:
                    return std::string_view(reinterpret_cast<const char*>(o.bytes.data()), o.bytes.size());
                case RequestBodyKind::held:
                    return std::string_view(reinterpret_cast<const char*>(o.held.data()), o.held.size());
                case RequestBodyKind::secret:
                    return secret_body_of(o);   // hashed for auth-int, never kept
                default:
                    return nullopt;
            }
        }

        static crypto::secret_text space_authorization_of(AuthSpace& sp, const Outgoing& o);

        // A request finding the space closed answers its 401 again with its
        // own credentials. A plain function: the use never lies in the
        // exchange's frame
        optional<crypto::secret_text> space_authorization(AuthSpace& sp, const Outgoing& o) {
            const crypto::detail::KeyUse<AuthSpace> use(sp);
            if (!use) {
                return nullopt;
            }
            return space_authorization_of(sp, o);
        }

        static crypto::secret_text space_authorization_of(AuthSpace& sp, const Outgoing& o) {
            if (!sp.digest) {
                return basic_credentials(sp.creds.user.as_string_view(), sp.creds.password.as_string_view());
            }
            const uint32_t nc = sp.nc.fetch_add(1, std::memory_order_relaxed) + 1;
            char ncs[9];
            std::snprintf(ncs, sizeof ncs, "%08x", nc);
            byte raw[16];
            crypto::random::fill(span<byte>(raw, sizeof raw));
            std::string cnonce;
            // rules-lint: ok K6: the client nonce, sent in clear
            append_hex_bytes(cnonce, reinterpret_cast<const unsigned char*>(raw), sizeof raw);
            const std::string uri = target_of(*o.target);
            std::string body_hash;
            if (sp.qop == "auth-int") {
                body_hash = digest_hex(sp.algorithm.hash, auth_body_of(o).value_or(std::string_view()));
            }
            DigestInput in;
            in.algorithm = sp.algorithm;
            in.user = sp.creds.user.as_string_view();
            in.realm = sp.realm.as_string_view();
            in.password = sp.creds.password.as_string_view();
            in.method = o.method.as_string_view();
            in.uri = uri;
            in.nonce = sp.nonce.as_string_view();
            in.cnonce = cnonce;
            in.nc = std::string_view(ncs, 8);
            in.qop = sp.qop.as_string_view();
            in.body_hash = body_hash;
            std::string h = "Digest ";
            const std::string_view user = sp.creds.user.as_string_view();
            bool ascii = true;
            for (unsigned char c : user) {
                ascii = ascii && c >= 0x20 && c < 0x7F;
            }
            if (sp.userhash) {
                h += "username=\"";
                // rules-lint: ok no secret: h is the Digest header: the user, realm, nonce, cnonce and the response sent in the clear;
                // the password and HA1 stay in secret_bytes (digest_ha1, colon_joined), the value then a secret_text
                h += digest_hex(sp.algorithm.hash, std::string(user) + ":" + std::string(sp.realm.as_string_view()));
                h += "\"";
            } else if (ascii) {
                h += "username=";
                append_quoted(h, user);
            } else {
                h += "username*=";
                h += encode_ext_value(user);
            }
            h += ", realm=";
            append_quoted(h, sp.realm.as_string_view());
            h += ", uri=";
            append_quoted(h, uri);
            h += ", algorithm=";
            h += digest_algorithm_name(sp.algorithm);
            h += ", nonce=";
            append_quoted(h, sp.nonce.as_string_view());
            if (!sp.qop.empty()) {
                h += ", qop=";
                h += sp.qop.as_string_view();
                h += ", nc=";
                h.append(ncs, 8);
                h += ", cnonce=\"";
                h += cnonce;
                h += "\"";
            }
            h += ", response=\"";
            h += digest_response(in);
            h += "\"";
            if (!sp.opaque.empty()) {
                h += ", opaque=";
                append_quoted(h, sp.opaque.as_string_view());
            }
            if (sp.userhash) {
                h += ", userhash=true";
            }
            return crypto::secret_text(std::string_view(h));   // a response of a nonce, no password: kept where the request's Authorization is (DESIGN 1033)
        }

        tracked_ptr<AuthSpace> space_of_challenges(const http::headers& fields, const Outgoing& o, const string& origin,
                                                          const http::credentials& creds) {
            tracked_ptr<AuthSpace> best;
            int best_rank = -1;
            for (auto& value : fields.get_all("WWW-Authenticate")) {
                for (auto& c : parse_challenges(value.as_string_view())) {
                    int rank = -1;
                    tracked_ptr sp = make_tracked<AuthSpace>();
                    if (iequal(c.scheme, "basic")) {
                        rank = 0;
                    } else if (iequal(c.scheme, "digest") && c.param("nonce")) {
                        auto a = digest_algorithm(c.param("algorithm") ? std::string_view(*c.param("algorithm")) : std::string_view("MD5"));
                        if (!a) {
                            continue;
                        }
                        std::string qop;
                        if (auto q = c.param("qop")) {
                            bool auth = false, integrity = false;
                            std::string_view list = *q;
                            while (!list.empty()) {
                                const size_t comma = list.find(',');
                                const std::string_view item = trim_ows(list.substr(0, comma));
                                list = comma == std::string_view::npos ? std::string_view() : list.substr(comma + 1);
                                auth = auth || item == "auth";
                                integrity = integrity || item == "auth-int";
                            }
                            if (auth) {
                                qop = "auth";
                            } else if (integrity && auth_body_of(o)) {
                                qop = "auth-int";
                            } else {
                                continue;
                            }
                        }
                        rank = 10 + (a->hash == DigestHash::sha512_256 ? 30 : a->hash == DigestHash::sha256 ? 20 : 10) - (a->sess ? 1 : 0);
                        sp->digest = true;
                        sp->algorithm = *a;
                        sp->nonce = string(std::string_view(*c.param("nonce")));
                        if (auto op = c.param("opaque")) {
                            sp->opaque = string(std::string_view(*op));
                        }
                        sp->qop = string(std::string_view(qop));
                        auto uh = c.param("userhash");
                        sp->userhash = uh && iequal(*uh, "true");
                    } else {
                        continue;
                    }
                    if (rank > best_rank) {
                        if (auto realm = c.param("realm")) {
                            sp->realm = string(std::string_view(*realm));
                        }
                        best = sp;
                        best_rank = rank;
                    }
                }
            }
            if (best) {
                best->origin = origin;
                best->creds = creds;
                // the space: the paths at or under the directory of the target
                std::string_view path = o.target->path().as_string_view();
                const size_t slash = path.rfind('/');
                best->path = string(slash == std::string_view::npos ? std::string_view("/") : path.substr(0, slash + 1));
            }
            return best;
        }

        bool bearer_refused(const http::headers& fields) {
            for (auto& value : fields.get_all("WWW-Authenticate")) {
                for (auto& c : parse_challenges(value.as_string_view())) {
                    if (iequal(c.scheme, "bearer")) {
                        if (auto e = c.param("error"); e && *e == "invalid_token") {
                            return true;
                        }
                    }
                }
            }
            return false;
        }

        bool challenge_stale(const http::headers& fields) {
            for (auto& value : fields.get_all("WWW-Authenticate")) {
                for (auto& c : parse_challenges(value.as_string_view())) {
                    if (iequal(c.scheme, "digest")) {
                        if (auto s = c.param("stale"); s && iequal(*s, "true")) {
                            return true;
                        }
                    }
                }
            }
            return false;
        }

        void decode_body(const response& res, std::string_view method) {
            auto& impl = *ResponseAccess::impl(res);
            if (method == "HEAD" || impl.status == 204 || impl.status == 304 || (impl.status >= 100 && impl.status < 200) || !impl.body) {
                return;
            }
            auto coding = HeadersAccess::find(impl.fields, "content-encoding");
            if (!coding || HeadersAccess::count(impl.fields, "content-encoding") != 1) {
                return;
            }
            const std::string_view c = trim_ows(*coding);
            if (iequal(c, "gzip") || iequal(c, "x-gzip")) {
                impl.decoded = io::reader(compress::gzip::reader(io::reader(impl.body)));
            } else if (iequal(c, "deflate")) {
                impl.decoded = io::reader(compress::zlib::reader(io::reader(impl.body)));
            } else if (iequal(c, "br")) {
                impl.decoded = io::reader(compress::brotli::reader(io::reader(impl.body)));
            } else if (iequal(c, "zstd")) {
                // RFC 9659 §3: a window past 8 MB may be refused; twice the window held, so 16 MB and a margin
                compress::limits l;
                l.max_memory = uint64_t(32) << 20;
                impl.decoded = io::reader(compress::zstd::reader(io::reader(impl.body), l));
            } else {
                return;
            }
            impl.uncompressed = true;
            impl.reads_decoded = true;
            impl.fields.erase("Content-Encoding");
            impl.fields.erase("Content-Length");
            impl.content_length.reset();
        }

        async::task<slice<const byte>> cached_bytes(tracked_ptr<CacheEntry> e, bool head) noexcept {
            if (head) {
                co_return slice<const byte>();
            }
            if (e->file.empty()) {
                co_return static_cast<const vector<byte>&>(e->body).as_slice();   // a view that keeps the entry's bytes: no copy
            }
            if (auto data = co_await io::async_read_file(e->file + ".body")) {
                co_return static_cast<const vector<byte>&>(*data).as_slice();     // the file's bytes, read once
            }
            co_return slice<const byte>();
        }

        async::task<> save_head(tracked_ptr<CacheState> st, tracked_ptr<CacheEntry> e) noexcept {
            const string tmp = e->file + ".head.tmp";
            if (co_await io::async_write_file(tmp, string(std::string_view(st->head_of(*e))))) {
                (void)io::rename(tmp, e->file + ".head");
            }
        }

        response cached_response(const CacheEntry& e, const Outgoing& o, int64_t age, response::cache_status how, const slice<const byte>& bytes) {
            tracked_ptr impl = make_tracked<ResponseImpl>();
            impl->status = e.status;
            impl->fields = e.fields;
            impl->fields.set("Age", string(std::to_string(age < 0 ? 0 : age)));
            impl->url = *o.target;
            impl->uncompressed = e.uncompressed;
            impl->cache = uint8_t(how);
            impl->age = age < 0 ? 0 : age;
            // the body read straight out of the stored bytes: no connection, no buffer, no copy before the read
            impl->body = make_tracked<Body>(bytes, true);
            if (o.method.as_string_view() != "HEAD") {
                impl->content_length = uint64_t(bytes.size());
            }
            return ResponseAccess::make(impl);
        }

        tracked_ptr<CacheEntry> refresh_entry(CacheState& st, const tracked_ptr<CacheEntry>& old, const http::headers& fresh, int64_t request_time,
                                                     int64_t response_time) {
            // The copy reads only what no other thread writes once the entry
            // is published (store(), under the lock): the request's key and
            // Vary values, the status, the fields, the body and its size and
            // file, the times, all set before the store; the two words a send
            // writes on a published entry, its use (CacheState::find, under
            // the lock) and its revalidating flag (std::atomic_ref), are not
            // copied (CacheLastUse, CacheRevalidating): the copy's use is set by
            // its store, its flag starts false (DESIGN 1423)
            tracked_ptr renewed = make_tracked<CacheEntry>(*old);
            CacheEntry& e = *renewed;
            for (auto& f : HeadersAccess::fields(fresh)) {
                const std::string_view n = f.first.as_string_view();
                if (iequal(n, "content-length") || iequal(n, "transfer-encoding") || iequal(n, "content-encoding") || iequal(n, "connection")) {
                    continue;
                }
                e.fields.erase(n);
            }
            for (auto& f : HeadersAccess::fields(fresh)) {
                const std::string_view n = f.first.as_string_view();
                if (iequal(n, "content-length") || iequal(n, "transfer-encoding") || iequal(n, "content-encoding") || iequal(n, "connection")) {
                    continue;
                }
                e.fields.add(string(n), string(f.second.as_string_view()));
            }
            e.request_time = request_time;
            e.response_time = response_time;
            st.store(renewed);
            return renewed;
        }

        bool CacheTee::took(const expected<size_t, io::error>& n, const byte* data, size_t asked) {
            if (!n) {
                dropped = true;
                return false;
            }
            if (*n == 0) {
                if (asked == 0 || dropped || stored) {   // an empty read's 0 is no end (it stored a cut body as whole)
                    return false;
                }
                stored = true;
                entry->size = kept.size();
                return true;
            }
            if (!dropped) {
                if (kept.size() + *n > st->max_entry_bytes) {
                    dropped = true;
                    kept = vector<byte>();
                } else {
                    kept.insert(kept.end(), data, data + *n);
                }
            }
            return false;
        }

        auto CacheTee::store() -> async::task<> {
            if (st->directory.empty()) {
                // the bytes kept become the entry's (no copy), cut to their size when the growth left
                // more than an eighth of room: the entry lives on, its room with it
                if (kept.capacity() - kept.size() > kept.size() / 8) {
                    kept.shrink_to_fit();
                }
                entry->body = std::move(kept);
                st->store(entry);
            } else {
                // the body, then the head, each written whole and renamed into place
                const string file = st->file_of(*entry);
                const string body_tmp = file + ".body.tmp";
                const string head_tmp = file + ".head.tmp";
                const bool body_ok = co_await io::async_write_file(body_tmp, static_cast<const vector<byte>&>(kept).as_slice()) &&
                                     io::rename(body_tmp, file + ".body");
                if (body_ok && co_await io::async_write_file(head_tmp, string(std::string_view(st->head_of(*entry)))) &&
                    io::rename(head_tmp, file + ".head")) {
                    entry->file = file;
                    st->store(entry);
                }
            }
            kept = vector<byte>();
        }

        auto CacheTee::read(span<byte> out) -> expected<size_t, io::error> {
            auto n = inner.read(out);
            if (took(n, out.data(), out.size())) {
                store().wait();
            }
            return n;
        }

        auto CacheTee::async_read(slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
            auto n = co_await inner.async_read(out);
            if (took(n, out.data(), out.size())) {
                co_await store();
            }
            co_return n;
        }

        void store_response(const tracked_ptr<CacheState>& st, const response& res, const Outgoing& o, const string& key,
                                   int64_t request_time, int64_t response_time, std::string_view authorization) {
            auto& impl = *ResponseAccess::impl(res);
            tracked_ptr e = make_tracked<CacheEntry>();
            e->url = key;
            e->vary = st->vary_of(impl.fields, o.fields, authorization);
            e->status = impl.status;
            e->fields = impl.fields;
            e->request_time = request_time;
            e->response_time = response_time;
            e->uncompressed = impl.uncompressed;
            if (o.method.as_string_view() == "HEAD") {
                return;   // a HEAD's response has no body to store: only a GET's is kept
            }
            tracked_ptr tee = make_tracked<CacheTee>();
            tee->inner = impl.reads_decoded ? impl.decoded : io::reader(impl.body);
            tee->st = st;
            tee->entry = e;
            impl.decoded = io::reader(tee);
            impl.reads_decoded = true;
        }

        void invalidate(CacheState& st, const net::url& target, const response& res) {
            st.erase_url(target.without_fragment().to_string());
            for (const char* name : {"Location", "Content-Location"}) {
                auto v = res.header(name);
                if (v.empty()) {
                    continue;
                }
                if (auto u = target.resolve(v); u && u->scheme() == target.scheme() && u->host() == target.host()) {
                    st.erase_url(u->without_fragment().to_string());
                }
            }
        }

        async::task<> revalidate_in_background(tracked_ptr<ClientSettings> cfg, tracked_ptr<Pool> pool, tracked_ptr<RequestImpl> req,
                                                      tracked_ptr<CacheEntry> e, bool counted) noexcept {
            const OwnSettingsUse use(OwnSettingsUse::Adopt(), cfg, counted);   // the use the request took for it, ended with it
            // rules-lint: ok 2 levels: the request again carries cache_validate, so its verdict is validate, never stale_revalidating, and it starts no revalidation of its own; async::go runs it as a task of its own
            auto res = co_await send_request(cfg, pool, req);
            req->authorization.clear();   // the library's own copy of the request: its secret zeroed once sent (RULES 3.17)
            if (res) {
                (void)co_await res->async_bytes();   // the body read: a new response stored by the tee
            }
            std::atomic_ref<bool>(e->revalidating.on).store(false);
        }

        void OwnSettingsUse::end(ClientSettings& s) noexcept {
            if (s.users.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                crypto::detail::close_keys(s);   // the last use: the request's copy of the credentials zeroed now, not by the sweep
            }
        }

        optional<http::credentials> settings_credentials(ClientSettings& cfg) noexcept {
            const crypto::detail::KeyUse<ClientSettings> use(cfg);
            if (!use || !cfg.credentials) {
                return nullopt;
            }
            return cfg.credentials;
        }

        optional<async::task<expected<response, io::error>>> send_with(const tracked_ptr<ClientSettings>& cfg, const tracked_ptr<Pool>& pool, const request& r) {
            {
                const crypto::detail::KeyUse<ClientSettings> use(*cfg);
                if (!use) {
                    return nullopt;
                }
            }
            return send_request(cfg, pool, RequestAccess::impl(r));
        }

        // The pool's spaces answered with the credentials closed and dropped;
        // the caller holds pool.lock
        static void drop_spaces_locked(Pool& pool, const http::credentials& mine) noexcept {
            auto& spaces = pool.auth_spaces;
            size_t kept = 0;
            for (size_t i = 0; i < spaces.size(); ++i) {
                // the password compared first, in constant time, whatever the users
                const bool same = spaces[i]->creds.password == mine.password;
                if (same && spaces[i]->creds.user == mine.user) {
                    crypto::detail::close_keys(*spaces[i]);
                } else {
                    if (kept != i) {
                        spaces[kept] = spaces[i];
                    }
                    ++kept;
                }
            }
            while (spaces.size() > kept) {
                spaces.pop_back();
            }
        }

        void close_settings(Pool& pool, ClientSettings& cfg) noexcept {
            std::lock_guard<std::mutex> g(pool.lock);
            {
                const crypto::detail::KeyUse<ClientSettings> use(cfg);
                if (use && cfg.credentials) {
                    drop_spaces_locked(pool, *cfg.credentials);
                }
            }
            crypto::detail::close_keys(cfg);
        }

        void Pool::prune_locked(vector<net::connection>& orphans) noexcept {
            for (size_t i = busy.size(); i-- > 0;) {
                if (busy[i].record.expired()) {
                    if (tracked_ptr<net::detail::ConnImpl> t = busy[i].transport.lock()) {
                        orphans.push_back(net::detail::ConnectionAccess::make(t));   // its state kept past the record by a word that is no pointer: closed by the caller (BusyConnection)
                    }
                    remove_locked(i);   // the last moved here was looked at already
                }
            }
            busy_prune_at = std::max<size_t>(64, 2 * busy.size());
        }

        void Pool::close() noexcept {
            // taken out under the lock with no allocation (the containers
            // swapped with empty ones made before it), ended after it: the
            // descriptors closed, the HTTP/2 connections ended (their
            // forgetting takes this lock), the dials stopped, the waiters of
            // a dial woken to find the mark
            async::detail::QuietWakes quiet;   // noexcept: every wake quiet (DESIGN 1130), its own where a holder calls it
            map<string, vector<IdleConnection>> idle_all;
            map<string, vector<tracked_ptr<h2::ClientH2>>> h2_all;
            map<string, async::event> dialing;
            vector<BusyEntry> busy_all;
            vector<tracked_ptr<AuthSpace>> spaces;
            {
                std::lock_guard<std::mutex> g(lock);
                if (closed.load(std::memory_order_relaxed)) {
                    return;
                }
                closed.store(true, std::memory_order_seq_cst);
                idle_all.swap(idle);
                h2_all.swap(h2);
                dialing.swap(h2_dialing);
                busy_all.swap(busy);
                spaces.swap(auth_spaces);
                for (auto& sp : spaces) {
                    crypto::detail::close_keys(*sp);   // its password zeroed now, or by the use beside it
                }
                proxy_key.resize(0);   // zeroed: route_for reads it under this lock, closed after the mark
            }
            dials.request_stop();   // every dial under way: the library's connect ends at once, a program's dial that heeds its token too
            for (auto& e : busy_all) {
                if (tracked_ptr<BusyConnection> b = e.record.lock()) {
                    (void)b->c.close();   // a dial's handshake or an exchange: its reads and writes end with io::errc::closed
                } else if (tracked_ptr<net::detail::ConnImpl> t = e.transport.lock()) {
                    (void)net::detail::ConnectionAccess::make(t).close();   // a record gone, its transport's state still alive (BusyConnection)
                }
            }
            for (auto& [k, list] : idle_all) {
                for (auto& x : list) {
                    (void)x.c.close();
                }
            }
            for (auto& [k, list] : h2_all) {
                for (auto& h : list) {
                    h->close_now();
                }
            }
            for (auto& [k, e] : dialing) {
                e.set();
            }
        }

        void drop_spaces_of(Pool& pool, const http::credentials& c) noexcept {
            std::lock_guard<std::mutex> g(pool.lock);
            drop_spaces_locked(pool, c);
        }

        async::task<expected<response, io::error>> send_request(tracked_ptr<ClientSettings> cfg, tracked_ptr<Pool> pool, tracked_ptr<RequestImpl> req) noexcept {
            Outgoing o;
            UntakenBody untaken{o};   // a stream no task read, closed at the exchange's end (close_body)
            const OwnSettingsUse use(cfg);   // settings the request made for itself: closed by the last of their uses (DESIGN 1351)
            o.method = req->method;
            if (!req->url) {
                co_return io::detail::fail(net::detail::net_error(net::errc::invalid_url, req->method, net::detail::unparsed_url_in_message(req->url_text)));
            }
            o.target = *req->url;
            if (pool->closed.load()) {
                co_return io::detail::fail(client_error(closed_error(), o));   // the client's close(): before a cache is asked or a connection dialed (DESIGN 1351)
            }
            o.fields = req->fields;
            o.body_kind = req->body_kind;
            o.text = req->text;
            o.bytes = req->bytes;
            o.held = req->held;   // the slice: its owner shared, no bytes copied
            o.stream = req->stream;
            o.stream_length = req->stream_length;
            o.form = req->form;
            o.stop = req->stop;
            o.informational = req->on_informational;
            o.no_redirects = req->no_redirects;
            o.duplex = req->duplex;
            o.close_body = req->close_body && o.body_kind == RequestBodyKind::stream;
            if (o.body_kind == RequestBodyKind::form) {
                auto b = form_body(o.form);   // its length now, a file that cannot be read the send's error
                if (!b) {
                    co_return io::detail::fail(client_error(b.error(), o));
                }
                o.stream_length = b->second;
            }
            auto deadline = cfg->timeout > duration::zero() ? sgcl::clock::now() + cfg->timeout : time_point();
            vector<string> reset;   // the names of the cookies the exchange's responses set
            // the credentials of the exchange, for the origin of its first
            // URL alone: the request's own, a URL's user:password@ (sent at
            // once as Basic, as Go does), or the client's
            const string auth_origin = origin_key(*o.target);
            // the request's own Authorization (set_authorization), cloned per
            // hop into o.authorization, dropped where a redirect drops the
            // request's own credentials; zeroed with this frame's end
            crypto::secret_text own_authorization = req->authorization.empty() ? crypto::secret_text() : req->authorization.clone();
            // the request's secret fields (DESIGN 1347), copied once for the
            // exchange's hops, each value into storage of its own: a request
            // without one copies nothing
            if (!req->secret_fields.empty()) {
                o.secret_fields = req->secret_fields;
            }
            // the request's secret body (DESIGN 1608), copied once for the
            // exchange into a counted block of its own, zeroed with this
            // frame: a request without one copies nothing
            if (o.body_kind == RequestBodyKind::secret && req->secret_body) {
                o.secret_body = sgcl::detail::make_counted<crypto::secret_text>(req->secret_body->clone());
            }
            o.secret_response = req->secret_response;
            // a request with a secret field is neither answered from the
            // cache nor stored in it: its answer may depend on the field (an
            // SSE-C object is the plaintext of that key), which the cache's
            // key and Vary values, made of fields alone, do not see
            // so neither is a request with a secret body or a secret answer
            // (DESIGN 1608): the cache keeps bodies in memory nobody zeroes
            const bool secret_fields = !o.secret_fields.empty() || o.secret_body || o.secret_response;
            optional<http::credentials> creds = req->credentials;
            bool preemptive = false;
            if (!creds && !o.target->username().empty()) {
                // the URL's password is the program's text (DESIGN 761 Q9):
                // decoded straight into the exchange's secret_text, read for Basic
                creds.emplace(http::credentials{string(std::string_view(net::detail::url_unescape(o.target->username().as_string_view()))),
                                                net::detail::url_password_secret(o.target->password().as_string_view())});
                preemptive = true;
            }
            if (!creds) {
                creds = settings_credentials(*cfg);
            }
            // the codings asked for by the client itself: decoded when they come
            const bool asked_coding = cfg->decompress && !o.secret_response && !HeadersAccess::count(o.fields, "accept-encoding") && !HeadersAccess::count(o.fields, "range");
            if (asked_coding) {
                o.fields.set("Accept-Encoding", string(DecodedCodings));
            } else if (o.secret_response && !HeadersAccess::count(o.fields, "accept-encoding")) {
                // a secret answer in no coding (RFC 9110 §12.5.3: no field
                // means any): no decoder's window ever holds it (DESIGN 1608)
                o.fields.set("Accept-Encoding", string("identity"));
            }
            // the cache: a stored response of the URL served, revalidated or
            // asked again with its validators (RFC 9111 §4)
            tracked_ptr<CacheState> cst = cfg->cache ? CacheAccess::state(*cfg->cache) : tracked_ptr<CacheState>();
            const bool cache_method = o.method.as_string_view() == "GET" || o.method.as_string_view() == "HEAD";
            const string cache_key = cst ? o.target->without_fragment().to_string() : string();
            const int64_t request_time = cst ? cache_now() : 0;
            tracked_ptr<CacheEntry> cached;
            CacheVerdict verdict;
            bool conditional = false;
            if (cst && cache_method && !secret_fields) {
                // a request that could never be sent is refused before the
                // cache is asked, with the error the first hop gives (its
                // scheme, its fields, the request's own secret): whether or
                // not the cache holds its answer
                if (o.target->scheme() != "http" && o.target->scheme() != "https") {
                    co_return io::detail::fail(client_error(net::errc::unsupported_scheme, o));
                }
                if (auto e = unsendable(o)) {
                    co_return io::detail::fail(*e);
                }
                if (auto e = unsendable_authorization(own_authorization.as_string_view())) {
                    co_return io::detail::fail(*e);
                }
                const CacheControl req_cc = cache_control(o.fields);
                if (!req_cc.no_store) {
                    cached = cst->find(cache_key, o.fields, own_authorization.as_string_view());   // the request's own secret, as the hop sends it
                }
                if (cached) {
                    const CacheControl res_cc = cache_control(cached->fields);
                    const CacheTimes times = cache_times(cached->fields, cached->request_time, cached->response_time);
                    const int64_t age = current_age(times, request_time);
                    const int64_t lifetime = freshness_lifetime(cached->fields, res_cc, cached->status, times, cst->heuristic, cst->heuristic_max);
                    verdict = cache_verdict(req_cc, res_cc, lifetime, age);
                    if (req->cache_validate && verdict.use != CacheUse::validate) {
                        verdict.use = CacheUse::validate;   // a background revalidation validates
                    }
                    if (verdict.use == CacheUse::fresh) {
                        co_return cached_response(*cached, o, age, response::cache_status::hit, co_await cached_bytes(cached, o.method.as_string_view() == "HEAD"));
                    }
                    if (verdict.use == CacheUse::stale_revalidating) {
                        if (!std::atomic_ref<bool>(cached->revalidating.on).exchange(true)) {
                            // the request again, without a body (a GET or a HEAD), validating
                            tracked_ptr again = make_tracked<RequestImpl>();
                            again->method = req->method;
                            again->url_text = req->url_text;
                            again->url = req->url;
                            again->fields = req->fields;
                            again->credentials = req->credentials;
                            if (!req->authorization.empty()) {
                                again->authorization = req->authorization.clone();
                            }
                            again->cache_validate = true;
                            // rules-lint: ok 2 levels: the request again carries cache_validate, so its verdict is validate, never stale_revalidating, and it starts no revalidation of its own; async::go runs it as a task of its own
                            async::go(revalidate_in_background(cfg, pool, again, cached, OwnSettingsUse::take(cfg)));   // a use of the settings of its own, taken before the task starts
                        }
                        co_return cached_response(*cached, o, age, response::cache_status::stale, co_await cached_bytes(cached, o.method.as_string_view() == "HEAD"));
                    }
                    const bool own_conditions = HeadersAccess::count(o.fields, "if-none-match") || HeadersAccess::count(o.fields, "if-modified-since");
                    if (!own_conditions) {
                        if (auto tag = HeadersAccess::find(cached->fields, "etag")) {
                            o.fields.set("If-None-Match", string(*tag));
                            conditional = true;
                        }
                        if (auto lm = HeadersAccess::find(cached->fields, "last-modified")) {
                            o.fields.set("If-Modified-Since", string(*lm));
                            conditional = true;
                        }
                    }
                } else if (req_cc.only_if_cached) {
                    // §5.2.1.7: nothing stored, nothing asked: 504
                    tracked_ptr impl = make_tracked<ResponseImpl>();
                    impl->status = 504;
                    impl->url = *o.target;
                    auto ends = net::connection::in_memory();
                    impl->body = make_tracked<Body>(make_tracked<Wire>(ends.first), BodyFraming{Framing::none, 0}, 0, true);
                    co_return ResponseAccess::make(impl);
                }
            }
            // the final response: decoded when the client asked for a coding,
            // stored when the cache may keep it (a first hop's: a response
            // reached through a redirect is not kept), the cache's entries
            // of the URL dropped after an unsafe request
            auto finish = [&](response res, int redirects) -> response {
                if (asked_coding) {
                    decode_body(res, o.method.as_string_view());
                }
                auto& impl = *ResponseAccess::impl(res);
                if (cst) {
                    // a request with a secret field is one the cache does not
                    // take (none); an unsafe one still drops the URL's entries
                    impl.cache = uint8_t(secret_fields ? response::cache_status::none : response::cache_status::miss);
                    if (!cache_method && res.status() < 400) {
                        invalidate(*cst, *o.target, res);
                    } else if (cache_method && redirects == 0 && !secret_fields &&
                               storable(o.method.as_string_view(), res.status(), o.fields, cache_control(o.fields), impl.fields, cache_control(impl.fields),
                                        !own_authorization.empty())) {
                        store_response(cst, res, o, cache_key, request_time, cache_now(), own_authorization.as_string_view());
                    }
                }
                return res;
            };
            for (int redirects = 0;; ++redirects) {
                if (o.target->scheme() != "http" && o.target->scheme() != "https") {
                    co_return io::detail::fail(client_error(net::errc::unsupported_scheme, o));
                }
                if (auto e = unsendable(o)) {
                    co_return io::detail::fail(*e);
                }
                if (o.stop.stop_requested()) {
                    co_return io::detail::fail(client_error(canceled_error(), o));
                }
                // with a jar, this hop's cookies: the request's own and the
                // jar's, the request's own fields put back after the hop
                optional<http::headers> own;
                if (cfg->jar) {
                    if (auto fields = with_jar(*cfg->jar, o, reset)) {
                        own.emplace(std::move(o.fields));
                        o.fields = std::move(*fields);
                        if (auto e = unsendable(o)) {
                            co_return io::detail::fail(*e);
                        }
                    }
                }
                // credentials for this hop: at once for a space remembered (or
                // a URL's user:password@), after a 401 otherwise
                if (!own_authorization.empty()) {
                    o.authorization = own_authorization.clone();   // the request's own wins over the client's
                }
                const bool may_auth = creds && origin_key(*o.target) == auth_origin && !o.authorized();
                const bool bearer = cfg->authorization && origin_key(*o.target) == auth_origin && !o.authorized();
                if (bearer) {
                    auto a = co_await cfg->authorization(false);
                    if (!a) {
                        co_return io::detail::fail(a.error());
                    }
                    o.authorization = std::move(*a);
                }
                bool ours = false;
                string sent_realm;   // the realm of the space our Authorization was of
                if (may_auth) {
                    if (preemptive) {
                        o.authorization = basic_credentials(creds->user.as_string_view(), creds->password.as_string_view());
                        ours = true;
                    } else if (auto sp = find_space(*pool, auth_origin, o.target->path().as_string_view())) {
                        if (auto value = space_authorization(*sp, o)) {   // a space closed meanwhile: none sent, the 401 answered below
                            o.authorization = std::move(*value);
                            ours = true;
                            sent_realm = sp->realm;
                        }
                    }
                }
                if (auto e = unsendable_authorization(o)) {
                    co_return io::detail::fail(*e);
                }
                // a pooled connection that failed before a byte of the
                // response: once more on a new one when nothing of the request
                // went, or when it may go twice (an idempotent method or an
                // Idempotency-Key) and its body can be sent again; a POST the
                // server may have acted on is not sent again (RFC 9110 §9.2.2)
                auto again = [&](const Attempt& x) {
                    return x.error && x.retry && (x.nothing_written || (o.replayable() && o.retriable()));
                };
                auto a = co_await round_trip(cfg, pool, o, deadline, true);
                if (again(a)) {
                    a = co_await round_trip(cfg, pool, o, deadline, false);
                }
                // HTTP/2: a stream never processed goes again (REFUSED_STREAM
                // whatever the method, above a GOAWAY's last or lost with its
                // connection only one that may go twice), twice at most
                for (int more = 0; more < 2 && a.error && o.replayable()
                                   && (a.retry_any || (a.retry_idempotent && o.retriable())); ++more) {
                    a = co_await round_trip(cfg, pool, o, deadline, true);
                }
                // a 401 answered: once with the credentials, again for a
                // stale nonce; ours refused (not stale), the 401 is the answer
                for (int tries = 0; may_auth && !a.error && a.result->status() == 401 && tries < 2 && o.replayable(); ++tries) {
                    const http::headers& got = ResponseAccess::impl(*a.result)->fields;
                    const bool stale = challenge_stale(got);
                    auto sp = space_of_challenges(got, o, auth_origin, *creds);
                    if (!sp || (ours && !stale && sp->realm == sent_realm)) {
                        if (sp) {
                            crypto::detail::close_keys(*sp);   // its copy of the password zeroed now, not by the sweep
                        }
                        break;   // nothing of ours offered, or our credentials refused in their own realm
                    }
                    optional<crypto::secret_text> value;
                    if (keep_space(*pool, sp, *cfg)) {
                        value = space_authorization(*sp, o);
                    }
                    if (!value) {
                        // the settings closed by their holder (or the space
                        // by a close of its credentials): the 401 is the
                        // answer, the space's password zeroed now
                        crypto::detail::close_keys(*sp);
                        break;
                    }
                    sent_realm = sp->realm;
                    a.result->close();
                    o.authorization = std::move(*value);
                    ours = true;
                    if (auto e = unsendable_authorization(o)) {
                        co_return io::detail::fail(*e);
                    }
                    a = co_await round_trip(cfg, pool, o, deadline, true);
                    if (again(a)) {
                        a = co_await round_trip(cfg, pool, o, deadline, false);
                    }
                }
                // RFC 6750 §3.1: the token refused as invalid_token, a new one
                // asked for and the request sent again, once
                if (bearer && !a.error && a.result->status() == 401 && o.replayable() && bearer_refused(ResponseAccess::impl(*a.result)->fields)) {
                    auto fresh = co_await cfg->authorization(true);
                    if (fresh) {
                        a.result->close();
                        o.authorization = std::move(*fresh);
                        if (auto e = unsendable_authorization(o)) {
                            co_return io::detail::fail(*e);
                        }
                        a = co_await round_trip(cfg, pool, o, deadline, true);
                        if (again(a)) {
                            a = co_await round_trip(cfg, pool, o, deadline, false);
                        }
                    }
                }
                o.authorization.clear();   // the next hop makes its own (the request's own cloned again where it still goes)
                if (own) {
                    o.fields = std::move(*own);
                }
                if (redirects == 0 && cached && (a.error || (a.result->status() >= 500 && a.result->status() <= 504 && a.result->status() != 501))
                    && verdict.stale_on_error) {
                    if (!a.error) {
                        a.result->close();
                    }
                    co_return cached_response(*cached, o, verdict.age, response::cache_status::stale,
                                              co_await cached_bytes(cached, o.method.as_string_view() == "HEAD"));   // stale-if-error
                }
                if (a.error) {
                    co_return io::detail::fail(*a.error);
                }
                auto res = *a.result;
                ResponseAccess::impl(res)->max_read = cfg->max_response_body_bytes;
                ResponseAccess::impl(res)->secret = o.secret_response;   // response::secret_text() reads it (DESIGN 1608)
                if (redirects == 0 && cached && conditional && res.status() == 304) {
                    res.close();
                    cached = refresh_entry(*cst, cached, ResponseAccess::impl(res)->fields, request_time, cache_now());
                    if (!cached->file.empty()) {
                        co_await save_head(cst, cached);
                    }
                    co_return cached_response(*cached, o, 0, response::cache_status::revalidated, co_await cached_bytes(cached, o.method.as_string_view() == "HEAD"));
                }
                if (cfg->jar && HeadersAccess::count(ResponseAccess::impl(res)->fields, "set-cookie")) {
                    // every hop's Set-Cookie into the jar, as Go's client does
                    auto set = res.cookies();
                    cfg->jar->set_cookies(*o.target, set);
                    for (auto& c : set) {
                        reset.push_back(c.name);
                    }
                }
                int st = res.status();
                if (o.no_redirects || !cfg->follow_redirects || (st != 301 && st != 302 && st != 303 && st != 307 && st != 308)) {
                    co_return finish(res, redirects);
                }
                auto location = res.header("Location");
                if (location.empty()) {
                    co_return finish(res, redirects);
                }
                auto next = o.target->resolve(location);
                if (!next) {
                    co_return finish(res, redirects);
                }
                // the request's own credentials, cookies and secret body stay
                // with a host that is the same or under it, and never go from
                // https to plain http (below)
                const bool downgrade = o.target->scheme() == "https" && next->scheme() == "http";
                const bool elsewhere = downgrade || !same_or_sub_host(o.target->hostname().as_string_view(), next->hostname().as_string_view());
                // the hop keeps the method, and with it the body, on a 307 or
                // 308 and, for a GET or a HEAD, on a 301, 302 or 303; every
                // other method a 301, 302 or 303 turns into a GET without
                // its body
                const bool keeps_method = st == 307 || st == 308 || o.method.as_string_view() == "GET" || o.method.as_string_view() == "HEAD";
                if (keeps_method && elsewhere && o.body_kind == RequestBodyKind::secret) {
                    // a secret body is not carried there, and the request
                    // without it is another request: the 3xx is the answer
                    // (DESIGN 1608)
                    co_return finish(res, redirects);
                }
                if (st == 307 || st == 308) {
                    if (!o.replayable()) {
                        co_return finish(res, redirects);   // a stream cannot be sent again
                    }
                } else if (!keeps_method) {
                    o.method = "GET";
                    o.body_kind = RequestBodyKind::none;
                    o.text = string();
                    o.bytes = vector<byte>();
                    o.held = slice<const byte>();
                    o.secret_body.reset();   // zeroed now, the body dropped with the method (DESIGN 1608)
                    o.fields.erase("Content-Type");
                }
                if (redirects + 1 > cfg->max_redirects) {
                    res.close();
                    co_return io::detail::fail(client_error(net::errc::too_many_redirects, o));
                }
                // the request's own credentials and cookies stay with a host
                // that is the same or under it, and never go from https to
                // plain http, where anyone on the path reads them (curl's
                // rule; Go keeps them on a downgrade). The client's own
                // credentials follow the origin alone (may_auth)
                if (elsewhere) {
                    own_authorization.clear();
                    o.secret_fields.clear();   // each value zeroed as it goes (DESIGN 1347)
                    o.fields.erase("Authorization");
                    o.fields.erase("Cookie");
                    o.fields.erase("Proxy-Authorization");
                    o.fields.erase("WWW-Authenticate");
                }
                res.close();
                o.target = next->without_fragment();
            }
        }
    }

    namespace detail {
        namespace {
            // A pool held by a tracked_ptr, its weak self set (Pool::weak_self)
            tracked_ptr<Pool> make_pool() noexcept {
                tracked_ptr<Pool> p = make_tracked<Pool>();
                p->weak_self = weak_ptr<Pool>(p);
                return p;
            }
        }
    }

    client::client() noexcept
    : _pool(detail::make_pool()) {
    }

    void client::close_idle_connections() const noexcept {
        async::detail::QuietWakes quiet;   // the HTTP/2 connections' tasks woken quietly (DESIGN 1130): noexcept, a wake where the workers cannot start queues its task
        _pool->close_all();
    }

    void client::close() const noexcept {
        async::detail::QuietWakes quiet;   // every wake quiet (DESIGN 1130, 1479): noexcept, a wake where the workers cannot start queues its task
        _pool->close();
    }

    namespace detail {
        void ClientAccess::own_pool(client& c) noexcept {
            c._pool = make_pool();
        }
    }
}

namespace sgcl::inline v1::net::http {
    auto client::_settings() const noexcept -> tracked_ptr<detail::ClientSettings> {
        tracked_ptr cfg = make_tracked<detail::ClientSettings>();
        cfg->timeout = timeout;
        cfg->connect_timeout = connect_timeout;
        cfg->response_header_timeout = response_header_timeout;
        cfg->idle_timeout = idle_timeout;
        cfg->max_idle_per_host = max_idle_per_host;
        cfg->max_redirects = max_redirects;
        cfg->follow_redirects = follow_redirects;
        cfg->max_response_header_bytes = max_response_header_bytes ? max_response_header_bytes : 1;
        cfg->max_response_body_bytes = max_response_body_bytes;
        cfg->dial = dial;
        cfg->tls = tls;
        cfg->http2 = http2;
        cfg->h2c = h2c;
        cfg->proxy = proxy;
        cfg->jar = jar;
        cfg->credentials = credentials;
        cfg->decompress = decompress;
        cfg->cache = cache;
        cfg->authorization = _authorization;
        // "h2" first in ALPN while http2 is on, out of it while off
        vector<string> alpn;
        if (http2) {
            alpn.push_back(string("h2"));
        }
        for (auto& p : tls.alpn) {
            if (p != "h2") {
                alpn.push_back(p);
            }
        }
        cfg->tls.alpn = std::move(alpn);
        return cfg;
    }
}

namespace sgcl::inline v1::net::http {
    auto client::send(const request& req) const -> expected<response, io::error> {
        return async_send(req).wait();
    }

    auto client::async_send(const request& req) const noexcept -> async::task<expected<response, io::error>> {
        tracked_ptr<detail::ClientSettings> cfg = _settings();
        cfg->own = true;   // the request's own: closed at its exchange's end (DESIGN 1351)
        return detail::send_request(cfg, _pool, detail::RequestAccess::impl(req));
    }

    auto client::get(const string& url) const -> expected<response, io::error> {
        return send(request("GET", url));
    }

    auto client::async_get(const string& url) const noexcept -> async::task<expected<response, io::error>> {
        return async_send(request("GET", url));
    }

    auto client::head(const string& url) const -> expected<response, io::error> {
        return send(request("HEAD", url));
    }

    auto client::async_head(const string& url) const noexcept -> async::task<expected<response, io::error>> {
        return async_send(request("HEAD", url));
    }

    auto client::post(const string& url, const string& content_type, const string& body) const -> expected<response, io::error> {
        return send(_post(url, content_type, body));
    }

    auto client::async_post(const string& url, const string& content_type, const string& body) const noexcept -> async::task<expected<response, io::error>> {
        return async_send(_post(url, content_type, body));
    }

    auto client::post(const string& url, const http::form& f) const -> expected<response, io::error> {
        return send(request("POST", url).set_body(f));
    }

    auto client::async_post(const string& url, const http::form& f) const noexcept -> async::task<expected<response, io::error>> {
        return async_send(request("POST", url).set_body(f));
    }
}
