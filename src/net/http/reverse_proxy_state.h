//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/reverse_proxy.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/url.h>

#include <sgcl/net/http/reverse_proxy.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/http/detail/wire_state.h>
#include <sgcl/core/detail/thread.h>   // dies_in_sweep
#include <sgcl/hash/consistent.h>
#include <atomic>
#include <mutex>
#include <string>
#include <string_view>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sgcl::inline v1::net::http {
    namespace detail {
        // The fields of one connection (RFC 9110 §7.6.1), which a proxy does
        // not pass on: Go's list (Proxy-Authorization and -Authenticate are
        // the hop's credentials). Trailer is passed on in a response: the
        // trailers go after the body as they came
        SGCL_INLINE_HOT bool hop_by_hop(std::string_view n, bool response) noexcept {
            switch (n.size()) {
                case 2:
                    return iequal(n, "te");
                case 7:
                    return iequal(n, "upgrade") || (!response && iequal(n, "trailer"));
                case 10:
                    return iequal(n, "connection") || iequal(n, "keep-alive");
                case 16:
                    return iequal(n, "proxy-connection");
                case 17:
                    return iequal(n, "transfer-encoding");
                case 18:
                    return iequal(n, "proxy-authenticate");
                case 19:
                    return iequal(n, "proxy-authorization");
                default:
                    return false;
            }
        }

        // Whether a Connection field (any of them) names the field
        inline bool named_by_connection(const headers& h, std::string_view name) noexcept {
            return HeadersAccess::has_token(h, "connection", name);
        }

        // The fields that go on: every field but the hop-by-hop ones and
        // those the Connection fields name (RFC 9110 §7.6.1), and those the
        // caller drops (`skip`, true for a field it writes itself). An
        // upgrade keeps Upgrade, and its Connection becomes "Upgrade"
        template<class Skip>
        inline headers end_to_end(const headers& in, bool response, bool upgrade, Skip&& skip) noexcept {
            headers out;
            auto& to = HeadersAccess::fields(out);
            const auto& from = HeadersAccess::fields(in);
            to.reserve(from.size() + 4);
            const bool listed = HeadersAccess::count(in, "connection") != 0;
            for (auto& f : from) {
                auto n = f.first.as_string_view();
                if (upgrade && iequal(n, "upgrade")) {
                    to.push_back(f);
                    continue;
                }
                if (hop_by_hop(n, response) || skip(n)) {
                    continue;
                }
                if (listed && named_by_connection(in, n)) {
                    continue;
                }
                to.push_back(f);
            }
            if (upgrade) {
                out.add("Connection", "Upgrade");
            }
            return out;
        }

        // RFC 7239 §4: a forwarded-element is pairs of token "=" (token /
        // quoted-string) joined by ";", the elements by ",", OWS around
        // each separator. Whether the text is a list of them (an empty text
        // is not); the pairs' names and values are not interpreted
        SGCL_API bool forwarded_valid(std::string_view v) noexcept;

        // A value of a pair of Forwarded: as a token when it is one, else
        // quoted (an IPv6 address in its brackets, a host with its port)
        SGCL_API void forwarded_value(std::string& out, std::string_view v);

        // The element this hop adds: for=, host=, proto= (RFC 7239 §5.2–5.4)
        SGCL_API std::string forwarded_element(std::string_view client, std::string_view host, std::string_view proto);

        // The Forwarded fields of a request with this hop's element after
        // them, one field; fields that are not RFC 7239's dropped (no
        // element of theirs can be trusted to be where it says)
        SGCL_API std::string forwarded_append(const headers& h, std::string_view element);

        // A list field's values joined (X-Forwarded-For, Via), the new one
        // last
        SGCL_API std::string list_append(const headers& h, std::string_view name, std::string_view value);

        // The protocol of a message as Via writes it (RFC 9110 §7.6.3):
        // "1.1", "1.0", "2"
        SGCL_INLINE_HOT std::string_view via_protocol(bool h2, int minor) noexcept {
            return h2 ? std::string_view("2") : minor == 0 ? std::string_view("1.0") : std::string_view("1.1");
        }

        // The URL of the outgoing request: the backend's scheme and host,
        // its path joined with the request's by one slash and the queries
        // joined by "&" (Go's single-host joining), the request's as it
        // came, escapes kept
        SGCL_API string join_target(const net::url& backend, std::string_view backend_origin, std::string_view backend_path, std::string_view backend_query,
                                  std::string_view path, std::string_view query);

        // The path and the query of a received request as they came: the
        // origin-form target split at '?', or those of an absolute-form one;
        // those of its URL when a middleware rewrote it (set_url)
        SGCL_API void request_path_query(RequestImpl& in, string& holder, std::string_view& path, std::string_view& query);

        SGCL_INLINE_HOT bool idempotent_method(std::string_view m) noexcept {
            return m == "GET" || m == "HEAD" || m == "OPTIONS" || m == "TRACE" || m == "PUT" || m == "DELETE";
        }

        // One backend of a proxy, its counts and its health
        struct ProxyBackend {
            string text;                         // the URL as given
            net::url url;
            string origin;                       // "scheme://host[:port]" as the URL writes it
            string path;                         // its path, "" for "/"
            string query;
            std::atomic<int64_t> active = {0};   // requests in progress (least connections)
            std::atomic<uint64_t> requests = {0};
            std::atomic<uint64_t> failures = {0};
            std::atomic<int> fails = {0};        // failures in a row (passive health)
            std::atomic<int64_t> down_until = {0};   // ns of the module's clock: skipped before it
            std::atomic<bool> healthy = {true};  // the active check's verdict

            SGCL_INLINE_HOT explicit ProxyBackend(const net::url& u) noexcept
            : url(u) {
            }

            SGCL_INLINE_HOT bool available(int64_t now) const noexcept {
                return healthy.load(std::memory_order_relaxed) && down_until.load(std::memory_order_relaxed) <= now;
            }
        };

        // The tunnels of a proxy that counts them (forward_proxy's CONNECTs
        // and the requests in absolute form an origin upgraded): both ends
        // of each, for its close(), and their count, for tunnels()
        struct TunnelSet {
            std::mutex lock;
            vector<net::connection> open;
            std::atomic<size_t> count = {0};

            SGCL_API void add(const net::connection& a, const net::connection& b);

            SGCL_API void forget(const net::connection& a, const net::connection& b);

            // Both ends of every tunnel open now closed (their relays end)
            SGCL_API void close();
        };

        // One way of a tunnel (relay.h), then `done` set
        SGCL_API async::task<> tunnel_pump(net::connection from, net::connection to, duration idle, tracked_ptr<net::detail::RelayActivity> activity, async::event done) noexcept;

        // A tunnel's bytes both ways (relay.h) until both ways have ended,
        // or until `stop` (the server's close), which closes both ends: the
        // stop watched until the second way ends, not only the first
        SGCL_API async::task<> tunnel_relay(net::connection client, net::connection back, duration idle, async::stop_token stop) noexcept;

        SGCL_INLINE_HOT int64_t proxy_now() noexcept {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(sgcl::clock::now().time_since_epoch()).count();
        }

        // A random number for the random policy (splitmix64 over a shared
        // counter: not for secrets)
        SGCL_API uint64_t proxy_random(ProxyState& p) noexcept;

        // The backends a request has tried: a word of bits, more for a
        // proxy of more than 64
        struct TriedSet {
            uint64_t bits = 0;
            std::vector<bool> more;

            SGCL_INLINE_HOT bool has(size_t i) const noexcept {
                return i < 64 ? (bits >> i) & 1 : (i - 64 < more.size() && more[i - 64]);
            }

            SGCL_INLINE_HOT void add(size_t i) {
                if (i < 64) {
                    bits |= uint64_t(1) << i;
                } else {
                    if (more.size() <= i - 64) {
                        more.resize(i - 63);
                    }
                    more[i - 64] = true;
                }
            }
        };

        // The backend of the next attempt by the policy among those
        // available (healthy, past their cooldown) and not tried; every one
        // not tried when none is available (the proxy fails open); -1 when
        // all were tried
        // The backend of a ring's node: the first of that URL
        SGCL_API long backend_named(const ProxyState& p, const string& name) noexcept;

        SGCL_API long choose_backend(ProxyState& p, const TriedSet& tried, const optional<string>& key = nullopt);

        SGCL_API void backend_failed(ProxyState& p, ProxyBackend& b) noexcept;

        SGCL_INLINE_HOT void backend_succeeded(ProxyBackend& b) noexcept {
            if (b.fails.load(std::memory_order_relaxed)) {
                b.fails.store(0, std::memory_order_relaxed);
            }
        }

        // A request counted among a backend's active ones while it runs
        struct ActiveCount {
            ProxyBackend* b = nullptr;

            SGCL_INLINE_HOT void hold(ProxyBackend* x) noexcept {
                release();
                b = x;
                b->active.fetch_add(1, std::memory_order_relaxed);
                b->requests.fetch_add(1, std::memory_order_relaxed);
            }

            SGCL_INLINE_HOT void release() noexcept {
                if (b) {
                    b->active.fetch_sub(1, std::memory_order_relaxed);
                    b = nullptr;
                }
            }

            // In the sweep of an abandoned frame the backend may die with
            // it, its count with it (DESIGN 675)
            SGCL_INLINE_HOT ~ActiveCount() {
                if (!sgcl::detail::dies_in_sweep(b)) {
                    release();
                }
            }
        };

        // Whether the connection a server's request came over is TLS
        SGCL_API bool came_over_tls(const RequestImpl& in) noexcept;

        // The Host a request came with: the field, HTTP/2's :authority, or
        // the URL's (a test's request)
        SGCL_API std::string_view incoming_host(RequestImpl& in, string& holder);

        // The client's address as X-Forwarded-For and Forwarded write it:
        // the IP without its port (an IPv6 address in brackets for
        // Forwarded)
        SGCL_API std::string client_ip(const RequestImpl& in, bool bracketed);

        // The fields of the outgoing request (Go's ReverseProxy: the
        // incoming ones less the hop-by-hop, TE: trailers when the client
        // asked for trailers, X-Forwarded-*, Forwarded, Via, the Host by the
        // policy). The lists this hop appends to are what is left of the
        // incoming ones (a list a Connection field named is gone)
        SGCL_API headers outgoing_fields(const ProxyState& p, RequestImpl& in, bool upgrade);

        // The informational response of the backend passed on, 100
        // Continue aside (the server sends its own when the body is read)
        SGCL_API async::task<> forward_informational(response_writer w, int code, http::headers fields) noexcept;

        // The backend's error answered: by the program's handler, or 504
        // for a timeout and 502 for the rest
        SGCL_API void answer_error(const ProxyState& p, response_writer& w, const request& in, const io::error& e);

        SGCL_INLINE_HOT bool is_event_stream(const http::headers& h) noexcept {
            auto t = HeadersAccess::find(h, "content-type");
            if (!t) {
                return false;
            }
            auto v = trim_ows(t->substr(0, t->find(';')));
            return iequal(v, "text/event-stream");
        }

        // What the reader of a body hands to its writer (a flush interval):
        // a block read, or the end (n = 0), or the error
        struct BodyPiece {
            vector<byte> block;
            size_t n = 0;
            optional<io::error> error;
        };

        // The body read a block at a time into a channel, for a copy that
        // flushes on a timer between the blocks; the writer gives each block
        // back once written (`back`), so two blocks serve the whole body
        SGCL_API async::task<> read_pieces(io::reader body, size_t size, async::channel<tracked_ptr<BodyPiece>> out, async::channel<tracked_ptr<BodyPiece>> back) noexcept;

        // The trailers of the backend's body, read to its end, after the
        // client's
        SGCL_API void pass_trailers(const response& res, response_writer& w);

        // The backend's response passed back: its status and its fields
        // less the hop-by-hop ones (Via added), the program's modifier, the
        // body as it comes (flushed at once for a stream of events or a
        // body of no length, else when the buffer fills or the interval
        // passes), the trailers after it. A backend failing half-way breaks
        // the response off (a client reads it cut short); a client gone
        // ends the backend's
        SGCL_API async::task<> pass_response(tracked_ptr<ProxyState> p, request in, response_writer w, response res);

        // The response head of an upgrade, read off the backend's
        // connection: informational ones passed on, the final one parsed
        SGCL_API async::task<expected<tracked_ptr<ResponseImpl>, io::error>> upgrade_head(tracked_ptr<ProxyState> p, tracked_ptr<Wire> wire, response_writer w) noexcept;

        // Bytes written whole to a connection
        SGCL_API async::task<bool> write_text(net::connection c, sgcl::detail::CountedString bytes) noexcept;

        // A request that asks to switch protocols (WebSocket, any Upgrade
        // of HTTP/1.1): sent to the backend on a connection of its own; a
        // 101 back with the same protocol makes the two connections one
        // pipe of bytes until either ends, any other answer is passed back
        // as a response
        SGCL_API async::task<> proxy_upgrade(tracked_ptr<ProxyState> p, request in, response_writer w, string target);

        // One request passed on: the backend chosen, the outgoing request
        // made (Go's ReverseProxy), sent, retried on another backend when
        // the send failed and the request may go again, the response passed
        // back. What a hook of the program's throws goes to the server, as
        // a handler's throw does (500 when nothing was sent)
        // consistent_hash's key of a request; none when it has none (round
        // robin then)
        SGCL_API optional<string> proxy_key(const ProxyState& p, const request& in);

        // The active health check: every interval a GET of each backend's
        // health path, a 2xx or 3xx within the timeout its health; ends
        // with the proxy (its state gone or closed)
        SGCL_API async::task<> health_loop(weak_ptr<ProxyState> weak, duration interval) noexcept;
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct ProxyState {
            vector<tracked_ptr<ProxyBackend>> backends;
            tracked_ptr<ClientSettings> cfg;     // the client's settings, taken once
            tracked_ptr<Pool> pool;              // its pool, shared with the client given
            // rules-lint: ok no secret: the client's credentials are reset when the proxy is made; cfg holds them, closed by
            // close() (close_settings; NetCloseSecrets_Tests.ReverseProxyCloseForgetsItsDigestSpace)
            http::client client;
            function<void(request&, const request&)> rewrite;
            function<void(response_writer&, const response&)> modify_response;
            function<void(response_writer&, const request&, const io::error&)> error_handler;
            duration flush_interval;
            size_t buffer_size = 32 * 1024;
            bool preserve_host = false;
            bool x_forwarded = true;
            bool forwarded = false;
            string via;
            int policy = 0;                      // reverse_proxy::balancing
            uint8_t key_from = 0;                // consistent_hash's key: reverse_proxy::hash_key::source
            string key_name;                     // the header, cookie or parameter named
            optional<hash::ring> ring;           // consistent_hash: the backends' URLs on a ring
            int max_fails = 3;
            duration fail_timeout;
            string health_path;
            duration health_interval;
            duration health_timeout;
            int retries = 1;
            size_t retry_body_bytes = 0;
            std::atomic<uint64_t> next = {0};    // round robin's turn
            std::atomic<uint64_t> seed = {0x9E3779B97F4A7C15ull};
            std::atomic<bool> closed = {false};
            tracked_ptr<TunnelSet> tunnels;     // set (forward_proxy): an upgraded connection is a tunnel, counted, ended by its close() and the server's, relayed as one (tunnel_relay); null: copied until either side ends
            duration upgrade_idle = duration::zero();   // with tunnels: a tunnel silent both ways, or a write stalled, that long ends (forward_proxy's idle_timeout); zero: none
        };
    }
}
