//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/client.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <src/async/timer_state.h>   // add_timer_keeping (the pool's idle expiry)
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/cache.h>
#include <sgcl/net/http/cookie_jar.h>
#include <sgcl/net/http/form.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/proxy.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/url.h>
#include <sgcl/time/datetime.h>
#include <src/net/http/detail/h2/error.h>
#include <src/net/http/detail/h2/hpack.h>
#include <src/net/http/detail/h2/stream.h>

#include <sgcl/net/http/client.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/weak_ptr.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/http/detail/auth.h>
#include <src/net/http/detail/wire.h>
#include <src/net/http/detail/h2/transport.h>
#include <src/net/http/request_state.h>   // SecretField: a hop's secret fields
#include <src/core/detail/counted_memory.h>
#include <src/net/detail/write_part.h>
#include <sgcl/io/detail/tables.h>   // reads_through_async: CacheTee's answer for its inner reader
#include <charconv>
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
        // An HTTP/1.1 connection of the pool's from its dial to its close:
        // listed in Pool::busy while a dial makes it or an exchange uses it
        // (`at`: its place there, NotBusy while it is idle or closed; `id`:
        // the hold's, which the entry there carries), so that
        // client::close() closes it whatever it is doing (DESIGN 1351). One
        // a connection, made when its transport is connected, travelling
        // with it into the pool and out. Held by what uses the connection
        // (the dial's frame, the body's end, the idle list); the pool's list
        // holds it weakly, so that a response the program drops unread lets
        // its record go at the collection, as before the list. Where
        // nothing else keeps the transport, it goes in the same collection
        // and its sweep closes the descriptor, as before. Where something
        // else keeps it alive, the pool closes the transport of a record
        // gone while still listed (the next prune, or close()): a word
        // that is not a pointer, read as one where a frame is traced
        // conservatively, keeps the connection's state alive past the
        // response, and with it the descriptor, for as long as the word
        // stays (DESIGN 1669: the frame of an in-process peer's read, rooted
        // by the reactor while it waits for this very close)
        struct BusyConnection {
            static constexpr size_t NotBusy = ~size_t(0);

            net::connection c;   // the transport, then the connection the dial made over it (TLS, a tunnel's)
            size_t at = NotBusy;
            uint64_t id = 0;
            weak_ptr<BusyConnection> self;   // what a hold puts in the list: one cell for the record's life, made before the lock
            weak_ptr<net::detail::ConnImpl> transport;   // the dial's transport, weakly: what the list closes once the record is gone (one cell, made before the lock)
        };

        // An entry of the pool's list of connections in use
        struct BusyEntry {
            weak_ptr<BusyConnection> record;
            uint64_t id = 0;
            weak_ptr<net::detail::ConnImpl> transport;   // the record's, the cell shared
        };

        struct IdleConnection {
            net::connection c;
            tracked_ptr<Wire> wire;
            time_point since;
            tracked_ptr<BusyConnection> busy;
            uint64_t id = 0;
        };

        // What a dial gives: the connection, or why there is none, and the
        // record that holds it in the pool's list of connections in use
        // (null where the caller did not ask to keep it held)
        struct Dialed {
            expected<net::connection, io::error> c = net::connection();
            tracked_ptr<BusyConnection> held;
        };

        struct Pool;

        // A protection space a 401 of the client's was answered in: the
        // origin, the paths at or under `path` (RFC 7617 §2.2), the scheme
        // and, for Digest, what the challenge gave and the count of its
        // nonce. The next requests under it send Authorization at once
        struct AuthSpace {
            string origin;
            string realm;
            string path;
            bool digest = false;
            DigestAlgorithm algorithm;
            string nonce;
            string opaque;
            string qop;                       // "auth", "auth-int", or "" (RFC 2069's form)
            bool userhash = false;
            std::atomic<uint32_t> nc = {0};
            http::credentials creds;

            // The uses of the password, published per thread: each one an
            // Authorization made from the space (space_authorization,
            // synchronous). The space is closed when the pool lets it go (a
            // space of the same realm in its place, the oldest past 256) and
            // when a holder of the client closes its settings
            // (close_settings: the spaces of its credentials); a request then
            // finds it answering as if no space were kept (RULES 3.17,
            // package 1340)
            crypto::detail::ThreadGate gate;

            // The password zeroed: by the close or the last use beside it
            void wipe() noexcept {
                creds.password.clear();
            }
        };

        // What an idle connection's timer holds: the pool, weakly, and which
        // connection it is to close if it is still idle when it fires. A
        // timer made for the pool never keeps it (RULES 3.4; DESIGN 250's
        // form): a client dropped without close_idle_connections() lets its
        // pool and the idle connections in it go at the next collection that
        // finds them unreachable, or at idle_timeout by the timer if that
        // comes first; a timer that fires on a pool gone does nothing (DESIGN
        // 1082)
        struct PoolExpiry {
            weak_ptr<Pool> pool;
            string key;
            uint64_t id = 0;
        };

        // The idle connections, by origin ("http://example.com:80"), each
        // list last in first out. A connection put in the pool gets a timer
        // of idle_timeout (the module's timer thread) that closes it if it
        // is still there, and take() skips one past its time as well
        struct Pool;   // src/net/http/client_state.h (the library's alone)

        struct ClientSettings {
            duration timeout;
            duration connect_timeout;
            duration response_header_timeout;
            duration idle_timeout;
            size_t max_idle_per_host = 16;
            int max_redirects = 10;
            bool follow_redirects = true;
            size_t max_response_header_bytes = 1 << 20;
            uint64_t max_response_body_bytes = uint64_t(64) << 20;
            dial_function dial;
            net::tls::config tls;
            bool http2 = true;
            bool h2c = false;
            http::proxy proxy;
            optional<cookie_jar> jar;
            optional<http::credentials> credentials;
            bool decompress = true;
            optional<http::cache> cache;
            // the Authorization of every request to the origin of its own URL,
            // a token source's (oauth2.h); true asks for a new one (after a
            // 401 with error="invalid_token")
            function<async::task<expected<crypto::secret_text, io::error>>(bool)> authorization;   // the whole value ("Bearer <token>"), a secret (DESIGN 1033)

            // The uses of the credentials, published per thread: an
            // exchange's copy of them (settings_credentials). Settings made
            // per request are never closed; those a holder of a client takes
            // once and shares among its exchanges (a reverse proxy, a gRPC
            // channel, an event source, an S3 client) are closed by its
            // close(), close_settings (RULES 3.17, package 1340)
            crypto::detail::ThreadGate gate;

            // Settings a request made for itself (client::async_send): closed
            // by the last exchange that uses them as it ends (`users`: the
            // request's exchange and a background revalidation it started),
            // so that their copy of the credentials is zeroed then, not by
            // the sweep (RULES 3.17; DESIGN 1351). A holder's settings are
            // closed by its close()
            bool own = false;
            std::atomic<uint32_t> users = {0};

            // The credentials zeroed: by close_keys or the last copy beside it
            void wipe() noexcept {
                credentials.reset();
            }
        };

        // A use of settings a request made for itself, by an exchange or a
        // background revalidation: the last to end closes them. Nothing for
        // settings without credentials or a holder's
        // (a frame's local: a frame swept unfinished runs its destructor in
        // the sweep, which reads the settings through if_alive alone)
        struct OwnSettingsUse {
            tracked_ptr<ClientSettings> cfg;

            SGCL_INLINE_HOT explicit OwnSettingsUse(const tracked_ptr<ClientSettings>& s) noexcept {
                if (s->own && s->credentials) [[unlikely]] {
                    s->users.fetch_add(1, std::memory_order_relaxed);
                    cfg = s;
                }
            }

            // The use another frame took for this one (take: a background
            // revalidation's, taken before its task starts)
            struct Adopt {};

            SGCL_INLINE_HOT OwnSettingsUse(Adopt, const tracked_ptr<ClientSettings>& s, bool counted) noexcept {
                if (counted) [[unlikely]] {
                    cfg = s;
                }
            }

            // A use for another frame: true when one was taken
            SGCL_INLINE_HOT static bool take(const tracked_ptr<ClientSettings>& s) noexcept {
                if (s->own && s->credentials) [[unlikely]] {
                    s->users.fetch_add(1, std::memory_order_relaxed);
                    return true;
                }
                return false;
            }

            OwnSettingsUse(const OwnSettingsUse&) = delete;
            OwnSettingsUse& operator=(const OwnSettingsUse&) = delete;

            SGCL_INLINE_HOT ~OwnSettingsUse() {
                if (auto s = cfg.if_alive()) [[unlikely]] {
                    end(*s);
                }
            }

            SGCL_API static void end(ClientSettings& s) noexcept;
        };

        // The settings' credentials, copied under a use of their gate:
        // nothing once a reverse proxy closed the settings it shares
        SGCL_API optional<http::credentials> settings_credentials(ClientSettings& cfg) noexcept;


        // What one attempt sends
        struct Outgoing {
            string method;
            optional<net::url> target;         // always set: optional only for want of a default url
            http::headers fields;
            RequestBodyKind body_kind = RequestBodyKind::none;
            string text;
            vector<byte> bytes;
            slice<const byte> held;             // RequestBodyKind::held: the request's slice, its owner held
            io::reader stream;
            optional<uint64_t> stream_length;   // a form's: its length when the send began
            tracked_ptr<FormState> form;
            async::stop_token stop;                                         // request::set_stop
            function<async::task<>(int, http::headers)> informational;      // the 1xx, awaited before the final head
            bool no_redirects = false;
            bool duplex = false;                                            // HTTP/2: the stream's body beside the response (RequestImpl::duplex)
            bool close_body = false;                                        // the stream's reader closed once at every end of the exchange (RequestImpl::close_body)
            // A task began reading the stream: it closes the reader when it
            // is done with it (close_body), and the exchange's end does not
            mutable bool body_taken = false;
            // This hop's Authorization (DESIGN 1033): the request's own
            // (set_authorization) or the client's (Basic, Digest, a token
            // source's), never a field; written last, its wire bytes zeroed
            // once written. Cleared at each hop's end and with the exchange
            crypto::secret_text authorization;
            // The request's secret fields (DESIGN 1347), copied once for the
            // exchange, each value in storage of its own: never fields,
            // written last after the Authorization, their wire bytes zeroed
            // once written; dropped where a redirect drops the request's own
            // Authorization, zeroed with the exchange's frame
            vector<SecretField> secret_fields;
            // The request's secret body (DESIGN 1608), copied once for the
            // exchange into a counted block of its own: read by every
            // retry and followed redirect, written only into wiping
            // storage (secret_request_bytes, send_body_h2), zeroed when a
            // redirect drops the body and with the exchange's frame
            sgcl::detail::CountedPtr<crypto::secret_text> secret_body;
            bool secret_response = false;   // request::set_secret_response: every response's body read wiping

            SGCL_API bool replayable() const noexcept;

            // The stream body's reader taken by a task that reads it: with
            // close_body, that task closes it when done (close_taken_body)
            SGCL_INLINE_HOT void take_body() const noexcept {
                body_taken = true;
            }

            // The hop has an Authorization: its secret, or a field the
            // program set (which the secret, when both, replaces)
            SGCL_INLINE_HOT bool authorized() const noexcept {
                return !authorization.empty() || HeadersAccess::count(fields, "authorization");
            }

            SGCL_INLINE_HOT bool idempotent() const noexcept {
                auto m = method.as_string_view();
                return m == "GET" || m == "HEAD" || m == "OPTIONS" || m == "TRACE" || m == "PUT" || m == "DELETE";
            }

            // Whether the request may go again once it was sent and no
            // answer came (the server may have acted on it): an idempotent
            // method (RFC 9110 §9.2.2), or one that carries Idempotency-Key
            // or X-Idempotency-Key, as Go's isReplayable
            SGCL_INLINE_HOT bool retriable() const noexcept {
                return idempotent() || HeadersAccess::count(fields, "idempotency-key") || HeadersAccess::count(fields, "x-idempotency-key");
            }
        };

        // A stream body's reader told that its exchange is done with it
        // (RequestAccess::set_close_body): its close(), once; what a close
        // gives is no result of the exchange, which has its own
        SGCL_API void close_body_reader(const io::reader& stream) noexcept;

        // The task that took the stream (Outgoing::take_body) done with it,
        // whatever became of the body: the reader closed when the exchange
        // closes it
        SGCL_INLINE_HOT void close_taken_body(const Outgoing& o) noexcept {
            if (o.close_body) {
                close_body_reader(o.stream);
            }
        }

        // The exchange's end (a frame's local of send_request, destroyed on
        // every way out): a stream no task took is closed here, so that the
        // reader is told on every end of its exchange, the ones that end
        // before the body too
        struct UntakenBody {
            const Outgoing& o;

            SGCL_INLINE_HOT ~UntakenBody() {
                if (o.close_body && !o.body_taken) [[unlikely]] {
                    close_body_reader(o.stream);
                }
            }
        };

        // A request's stop watched while its exchange runs: a stop before
        // the end of its body cancels it (its connection closed, its HTTP/2
        // stream reset). Nothing watches an exchange that ends within
        // WatchAfter of its start, the most of them: a timer of the
        // module's (no task, no channel) is armed then cancelled. One that
        // lasts longer gets a task that waits for the stop, waking every
        // WatchPeriod to see whether the exchange has ended. A stop before
        // the timer is seen when it fires: a cancel at most twice WatchAfter
        // late (the timer's point on a grid of WatchAfter)
        struct CancelWatch {
            static constexpr duration WatchAfter = std::chrono::milliseconds(2);
            static constexpr duration WatchPeriod = std::chrono::milliseconds(100);

            async::stop_token stop;
            net::connection conn;                // HTTP/1.1: closed by a stop
            tracked_ptr<h2::ClientH2> h2;        // HTTP/2: the stream reset by a stop
            uint32_t stream = 0;
            std::atomic<bool> done = {false};
            tracked_ptr<async::detail::Timer> timer;

            SGCL_INLINE_HOT void cancel() {
                if (h2) {
                    h2->reset(stream, h2::ErrorCode::cancel);
                } else if (conn) {
                    (void)conn.close();
                }
            }

            // The exchange over: the timer taken out of the heap
            SGCL_INLINE_HOT void finish() noexcept {
                if (done.exchange(true)) {
                    return;
                }
                if (auto& t = timer) {
                    t->cancelled.store(true, std::memory_order_release);
                    async::detail::timer_cancelled(*t);
                }
            }

            SGCL_API static async::task<> watch(tracked_ptr<CancelWatch> w) noexcept;

            // The timer's call, on its thread: a stop already requested
            // cancels at once, else the watch begins
            SGCL_API static void fire(void* p);

            // The timer's point: WatchAfter on, rounded up to a multiple of
            // it, so that the exchanges of one interval share one point and
            // the timer's thread wakes once for them all, not once for each
            // (a cancelled timer still wakes it when its point comes)
            SGCL_INLINE_HOT static time_point due(time_point now) noexcept {
                using span = std::chrono::steady_clock::duration;
                const auto step = span(WatchAfter).count();
                const auto at = (now + WatchAfter).time_since_epoch().count();
                return time_point(span((at / step + 1) * step));
            }

            // A watch of the stop for the exchange, or none when the
            // request has no stop to watch
            SGCL_API static tracked_ptr<CancelWatch> arm(const async::stop_token& stop, const net::connection& c, const tracked_ptr<h2::ClientH2>& h, uint32_t id);
        };

        SGCL_INLINE_HOT io::error canceled_error() noexcept {
            return io::error(error_code(ECANCELED, std::system_category()), "send", "stop");
        }

        // The pool's key of a connection: scheme://host:port, one string of
        // its pieces (string::concat), the port's digits written on the stack
        SGCL_INLINE_HOT string origin_key(const net::url& u) noexcept {
            char port[8];
            auto end = std::to_chars(port, port + sizeof port, u.effective_port()).ptr;
            return string::concat(u.scheme(), "://", net::detail::UrlAccess::host_as_written(u), ':', std::string_view(port, size_t(end - port)));
        }

        // How a request reaches its origin: directly, or through a proxy —
        // an HTTP proxy that forwards a request in absolute-form (http://
        // targets), a tunnel by CONNECT (https:// targets), a SOCKS5 proxy
        // (any target). The pool's key: the origin for a direct one; the
        // proxy (proxy_pool_key) and the origin for a tunnel; the proxy
        // alone for forwarded requests, whose connections serve every
        // http:// origin
        struct Route {
            enum class Kind : uint8_t { direct, forward, tunnel, socks };
            Kind kind = Kind::direct;
            optional<ProxyTarget> via;
            string key;
        };

        // The text of a proxy's URL without its credentials, for an error
        SGCL_API string redacted_proxy(const string& text) noexcept;

        // The key a proxy's connections are pooled under: the scheme, the
        // user, the host and the port ("http://user@host:port") and, for a
        // target with a password, '#' and the hex of the first 16 bytes of
        // the HMAC-SHA256 of the password under the pool's proxy_key. The
        // password itself never lies in the pool's map (RULES 3.17, 5
        // "Keys from input"); two proxies that differ in the password alone
        // never share a connection (a collision of 128 bits), and the key
        // of one client says nothing of another's (the hash key is drawn
        // per pool: once when a client is made, anew when it gets a pool
        // of its own, so a client's requests find their connection). DESIGN
        // 769
        SGCL_API string proxy_pool_key(const ProxyTarget& t, const crypto::secret_bytes& key) noexcept;

        // The route of a request of the client whose settings and pool these
        // are (the pool's proxy_key names a proxy with a password: read under
        // the pool's lock, which close() zeroes it under; closed after it)
        SGCL_API expected<Route, io::error> route_for(const ClientSettings& cfg, Pool& pool, const Outgoing& o) noexcept;

        // What a request answers once its client was closed (DESIGN 1351)
        SGCL_INLINE_HOT io::error closed_error() noexcept {
            return io::error(io::errc::closed, "send", string("the client is closed"));
        }

        // A failure on the way through the proxy: the request named, and
        // the proxy (without its credentials) with what it answered
        SGCL_API io::error proxy_error(error_code code, const Outgoing& o, const Route& r, std::string_view answered = {}) noexcept;

        inline io::error client_error(net::errc e, const Outgoing& o) noexcept {
            return net::detail::net_error(e, o.method, net::detail::url_in_message(*o.target));   // no userinfo (DESIGN 1017)
        }

        inline io::error client_error(const io::error& e, const Outgoing& o) noexcept {
            return io::error(e.code(), o.method, net::detail::url_in_message(*o.target));
        }

        // What of the request cannot be written as it is (RFC 9110): a
        // method that is not a token, a target or a host with a space, a
        // control or a byte past ASCII, a field name that is not a token,
        // a value with CR, LF, NUL or another control. Each would let the
        // program's input end a line and start another (request
        // splitting), so the send fails with std::errc::invalid_argument,
        // the part named, before a connection is dialed. The hop's
        // Authorization and secret fields are checked with them, their
        // values never in the message
        SGCL_API optional<io::error> unsendable(const Outgoing& o);

        // What of a request's secret fields cannot be written (DESIGN
        // 1347): a name that is not a token, Authorization (its own form,
        // set_authorization), a name the client writes itself or that ends
        // at the hop (Host, the framing, the connection's own), a value with
        // CR, LF, NUL or another control; std::errc::invalid_argument, the
        // name in the message, never the value
        SGCL_API optional<io::error> unsendable_secret_fields(const vector<SecretField>& fields);

        // A field for the proxy alone (RFC 9110 §11.7.2): the program's
        // Proxy-Authorization, plain or secret, is written only on a route
        // whose proxy forwards the request; on every other route (a tunnel,
        // HTTP/2 inside it, straight, socks5) it would reach the origin and
        // is left out of the request (DESIGN 1347). A tunnel's CONNECT
        // carries the proxy URL's credentials alone
        inline bool for_the_proxy(std::string_view name) noexcept {
            return iequal(name, "proxy-authorization");
        }

        // A body in memory shorter than this goes in the head's buffer: a
        // piece of the write of its own is not worth it
        inline constexpr size_t BodyInPlaceMin = 1024;

        // The body's bytes the writes put out unwatched when none of them
        // waits (EarlyAnswer): past them the watch begins. A peer that
        // reads as fast as it comes (a lingering close) never makes a write
        // wait, and a body never watched would go whole after a refusal;
        // 1 MiB keeps the watch away from every body a socket's buffers
        // take at once, and is what such a peer may get after its answer
        // before the watch reads it (DESIGN 1057)
        inline constexpr size_t UnwatchedBodyMax = size_t(1) << 20;

        // The most bytes one system call of a write takes once the watch
        // began (ConnImpl::set_write_piece): a refusal ends the write within
        // one such call. Measured on a PUT of 16 MiB in memory to the
        // library's server on the loopback (bench net_more put_mem_16m,
        // ns per request, interleaved, load 15-20): 32 KB 4.06-4.64 ms, 64 KB
        // 3.33-3.40, 128 KB 3.11-3.33, 256 KB 3.13-3.24, no bound 3.07-3.24:
        // 256 KB costs nothing measurable and adds 0.5 MB to the bytes a
        // refused body still sends (DESIGN 1057)
        inline constexpr size_t WatchedWritePiece = size_t(256) << 10;

        // The body when it is in memory, as it lies (the slice holds its
        // string or vector); empty for none, for a stream and for a secret
        // body, which has no owner (secret_body_of)
        SGCL_API slice<const byte> body_in_memory(const Outgoing& o) noexcept;

        // A secret body's text (DESIGN 1608); empty for every other body
        SGCL_INLINE_HOT std::string_view secret_body_of(const Outgoing& o) noexcept {
            return o.body_kind == RequestBodyKind::secret && o.secret_body ? o.secret_body->as_string_view() : std::string_view();
        }

        // The head of a request, and a body in memory shorter than
        // BodyInPlaceMin; a longer one is written from where it lies
        // (write_head_and_body)
        // Through an HTTP proxy that forwards (`forward`), the target in
        // absolute-form (RFC 9112 §3.2.2: the scheme, the host and its port
        // as written, the path and the query; never the credentials). No
        // credential: a request with the secret Authorization or a secret
        // field, or through a proxy whose credentials go as
        // Proxy-Authorization (proxy_line), is made by secret_request_bytes
        SGCL_API std::string request_bytes(const Outgoing& o, bool& chunked, const ProxyTarget* forward = nullptr) noexcept;

        // Whether a request through `forward` carries the proxy's
        // credentials: it has them, and the request no field of its own
        // (a plain one or a secret one)
        SGCL_API bool proxy_line(const Outgoing& o, const ProxyTarget* forward) noexcept;

        // The same head with its credentials (DESIGN 1033): the head as
        // request_bytes writes it (the program's fields of the names of the
        // Authorization secret and of the secret fields left out, which
        // replace them), then Proxy-Authorization, Authorization and each
        // secret field (DESIGN 1347), the final CRLF and a short body or a
        // secret body whatever its length (DESIGN 1608), in wiping storage
        // of the exact size: no growth leaves a part of them behind, and the
        // caller zeroes it once written
        SGCL_API crypto::secret_bytes secret_request_bytes(const Outgoing& o, bool& chunked, const ProxyTarget* forward = nullptr) noexcept;

        // The read side of an HTTP/1.1 exchange watched while its request
        // goes out (DESIGN 1057; RFC 9112 §9.5: a client sending a message
        // body SHOULD monitor the connection for an error response and
        // cease transmitting the body). The watch begins when a write of the
        // request first has to wait for the socket, or when the writes have
        // put out UnwatchedBodyMax bytes of the body without a wait (a peer
        // that reads as fast as it comes never makes one wait): a request
        // whose head and body the first write takes whole, the body below
        // that, makes no task, no wait and no allocation of it. It reads response heads into the
        // connection's Wire in a task of its own (watch_answer): an interim
        // 1xx goes to the request's hook and the sending goes on. A final
        // head is kept; a refusal (300 or above, or a head the exchange
        // will refuse: one that does not parse, a 1xx past Max1xx) sets
        // `answered` and puts the write deadline in the past, which ends
        // the write waiting then (its lender awaits it to its end, pitfall
        // 31) and fails every later one at once, a 2xx (or 101) lets the
        // body go on to its end (a server may answer at once and read on,
        // RFC 9110 §10.1.1), the response read after it. From the watch's
        // beginning a write's system call takes at most a piece
        // (set_write_piece: WatchedWritePiece, 256 KB) and looks at the
        // deadline before the next, so a refusal ends a write within one
        // piece and the sockets' buffers, also against a peer that reads
        // as fast as it comes; a stream's writer looks at `answered`
        // before and after each read of the program's stream. Not seen at
        // once: a refusal that comes while the writer waits for the
        // program's stream is seen at its next block (a read of the
        // stream cannot be ended without losing what it took of it). The
        // end of the stream or a read's error is kept and the sending goes
        // on: the exchange reports it after the write, as it did without a
        // watch. The exchange awaits `done` before it reads the Wire
        // itself; a close of the connection (a stop, a failure) and the
        // read deadline (the request's, set when the watch begins) end the
        // watch's read. The connection is kept out of the pool only when
        // the request did not go whole (BodyWatch::cut); an answer read
        // after it went whole is an ordinary response. A write that fails
        // by the peer's end (EPIPE, ECONNRESET, ECONNABORTED, an unexpected
        // end of the stream) leaves the exchange to read what the
        // connection already holds: a response head there is the answer;
        // any other failure of a write is the result at once. A 408 as the
        // first head of a pooled connection, for a request that may go
        // twice, is the server's end of the idle connection: the request
        // goes once more on a new one (Go's transport the same).
        // Not caught: a response the system no longer hands over. A server
        // that closes with the body unread makes its system answer what
        // follows with a reset; macOS keeps for the reader what came
        // before it (measured, Darwin 25.5), a system that flushes its
        // queues at a reset (RFC 9293 3.10.7.4: a TCP should) loses it when the
        // client was not reading then, and the write's error is the result;
        // a response the server's own close discarded unsent reaches no
        // client. Holds as long as the watch reads only from a write that
        // waits or past UnwatchedBodyMax; catching the first would take a
        // read of the connection before every block written (a system call
        // per block).
        struct EarlyAnswer {
            async::event done;                    // the watch ended: what it read is below
            std::atomic<bool> answered = {false};  // a refusal came: the body stops
            expected<optional<string>, io::error> head = optional<string>();   // the final head, nullopt at the stream's end, or the read's error
            int interim = 0;                      // the 1xx heads handed to the hook before it
        };

        // The task of the watch: holds the state, the Wire and the
        // connection, nothing of the exchange's frame
        SGCL_API async::task<> watch_answer(tracked_ptr<EarlyAnswer> w, tracked_ptr<Wire> wire, net::connection c, size_t max_head,
                                           function<async::task<>(int, http::headers)> informational) noexcept;

        // What the watch begins with, in the exchange's frame; the writes of
        // the request call begin() where a write would wait
        struct BodyWatch {
            net::connection c;
            tracked_ptr<Wire> wire;
            const Outgoing& o;
            size_t max_head = 0;
            time_point deadline;               // the request's: the watch's read deadline until the request went out
            tracked_ptr<EarlyAnswer> answer;   // null until a write waited
            bool cut = false;                  // a writer left the body's rest unsent for the answer

            SGCL_API void begin();

            SGCL_INLINE_HOT bool answered() const noexcept {
                return answer && answer->answered.load();
            }
        };

        // The watches begun and ended, for a test's count (DESIGN 1057): a
        // request the first write takes whole begins none; every one begun
        // has ended when its exchange returns
        SGCL_API extern constinit std::atomic<uint64_t> body_watches_begun;
        SGCL_API extern constinit std::atomic<uint64_t> body_watches_ended;

        // Pieces as one write (net: ConnImpl::start_write_parts): a socket
        // takes them in one sendmsg, TLS seals its records from where they
        // lie. The pieces are held by the caller's frame across the wait.
        // A write that waits begins the watch
        SGCL_API async::task<expected<void, io::error>> write_parts(net::connection c, vector<net::detail::WritePart> parts, BodyWatch& watch) noexcept;

        // The head and a body in memory: one write, the body from where it
        // lies (its string or vector; no copy into the head's buffer). A
        // short body is already in the head (request_bytes). Begun without
        // a frame of the connection's (start_lent_write, start_write_parts):
        // the rest, when the socket would wait, begins the watch and is
        // awaited here. A head with a credential comes as `secret`
        // (secret_request_bytes; `head` then empty), zeroed once its write
        // ends, done or failed
        SGCL_API async::task<expected<void, io::error>> write_head_and_body(net::connection c, std::string head, slice<const byte> body, BodyWatch& watch,
                                                                            crypto::secret_bytes secret) noexcept;

        // A stream body: its length's worth, or chunked to its end; stopped
        // between blocks once the watch has an answer. `source_failed` set
        // when the stream itself failed (its read, its end before its
        // length), not the connection
        SGCL_API async::task<expected<void, io::error>> write_stream(net::connection c, io::reader stream, optional<uint64_t> length, bool chunked, BodyWatch& watch,
                                                                     bool& source_failed) noexcept;

        struct Attempt {
            optional<response> result;
            optional<io::error> error;
            bool retry = false;             // failed before a byte of the response on a pooled connection
            bool nothing_written = false;   // ...and before a byte of the request went (the server had closed it): any method again
            bool retry_any = false;         // HTTP/2: never processed (REFUSED_STREAM, a stream never opened): any method again (RFC 9113 §8.7)
            bool retry_idempotent = false;  // HTTP/2: above the GOAWAY's last, or the connection lost before the head: an idempotent one again
        };

        // The TLS settings of a connection to u: the client's, the server
        // name the URL's host (an address verified as one), the handshake
        // within the connect's timeout when that is shorter
        SGCL_API net::tls::config tls_for(const net::tls::config& base, const net::url& u, duration timeout) noexcept;

        // The library's own dial: TCP to the URL's host and port, TLS for
        // https, the connect stopped by the client's close() (the pool's
        // `dials`), the transport held in the pool's list across the
        // handshake; `keep`: the connection stays held after the dial (the
        // client's exchanges), else let go of (DESIGN 1351)
        SGCL_API async::task<Dialed> default_dial(const net::url& u, duration timeout, net::tls::config tls, tracked_ptr<Pool> pool, bool keep) noexcept;

        // A CONNECT's tunnel through the connection to the proxy: the
        // request written, the answer read to the end of its head and no
        // further (within max_head bytes); the code of a failure (the
        // connection then closed) and what the proxy answered, or none
        struct TunnelResult {
            error_code code;
            string answered;
        };

        SGCL_API async::task<TunnelResult> open_tunnel(net::connection c, string authority, crypto::secret_text authorization, size_t max_head, time_point deadline) noexcept;

        // The origin's "host:port" as a CONNECT and SOCKS5 name it: the host
        // as the URL writes it, an IPv6 address in its brackets
        SGCL_INLINE_HOT string authority_of(const net::url& u) noexcept {
            return string::concat(net::detail::UrlAccess::host_as_written(u), ':', std::to_string(u.effective_port()));
        }

        // A connection to the origin through the route's proxy, within the
        // timeout: the proxy dialed (the program's dial given the proxy's
        // URL, as Go's DialContext is), TLS to an https:// proxy (ALPN
        // http/1.1 alone), then CONNECT's tunnel or SOCKS5's handshake (a
        // name resolved here for socks5://, by the proxy for socks5h://),
        // then TLS to an https:// origin over it. Forwarded requests stop
        // at the connection to the proxy. The errors name the request and
        // the proxy. The connection to the proxy is held in the pool's list
        // from its connect on, so that the client's close() ends every step
        // (the connect itself stopped by it), and stays held after the dial
        // where `keep` asks it (DESIGN 1351)
        SGCL_API async::task<Dialed> dial_through_proxy(tracked_ptr<ClientSettings> cfg, const Outgoing& o, const Route& r, duration timeout, tracked_ptr<Pool> pool,
                                                        bool keep) noexcept;

        // A new connection to the target's origin, TLS for https, within
        // the connect's timeout and the request's deadline; through the
        // route's proxy when it has one (its errors complete: the request
        // and the proxy named). The client's close() stops it: a request
        // waiting for its dial answers io::errc::closed at once (a program's
        // dial that does not heed its token runs to its end, its connection
        // closed as it comes); `keep` as default_dial's (DESIGN 1351)
        SGCL_API async::task<Dialed> dial_origin(tracked_ptr<ClientSettings> cfg, const Outgoing& o, time_point deadline, const Route& route, tracked_ptr<Pool> pool,
                                                 bool keep) noexcept;

        // A request's field block for HTTP/2 (RFC 9113 §8.3.1): the
        // pseudo-fields, then its fields in lower case without HTTP/1.1's
        // connection fields (§8.2.2), Host as :authority, the length when
        // it is known
        // The most bytes RequestBlock's encoding of a request with an
        // Authorization can take (each field a literal of its name and value
        // at their length, never Huffman's longer form, with its integers;
        // the table size updates): its room, made before the transport's lock
        SGCL_API size_t request_block_bound(const Outgoing& o) noexcept;

        struct RequestBlock final : h2::FieldBlock {
            const Outgoing& o;

            SGCL_INLINE_HOT explicit RequestBlock(const Outgoing& o) noexcept
            : o(o) {
                if (!o.authorization.empty() || !o.secret_fields.empty()) {
                    secret = true;
                    bound = request_block_bound(o);
                }
            }

            SGCL_API void encode(h2::Encoder& e, h2::Bytes& out) const noexcept override;
        };

        // A request's body as DATA within the windows; a stream's read a
        // block at a time
        // The request's own stream failing (its read, or its end before its
        // length) is kept in `own`: the stream's reset that follows is ours,
        // and the send reports the stream's error, as over HTTP/1.1
        SGCL_API async::task<expected<void, io::error>> send_body_h2(tracked_ptr<h2::ClientH2> h, uint32_t id, const Outgoing& o, optional<io::error>& own) noexcept;

        // A stream's body sent while the response is read (a request made
        // duplex): its own task, the stream reset CANCEL when the body's
        // read fails, the end sent at the body's end. The response's reader
        // sees the reset as the exchange's error
        SGCL_API async::task<> send_body_duplex(tracked_ptr<h2::ClientH2> h, uint32_t id, io::reader stream) noexcept;

        // One exchange on an HTTP/2 connection, its place reserved: a
        // stream opened, the body sent, the head awaited
        SGCL_API async::task<Attempt> round_trip_h2(tracked_ptr<ClientSettings> cfg, const Outgoing& o, time_point deadline, tracked_ptr<h2::ClientH2> h) noexcept;

        inline async::task<> await_event(async::event e) noexcept {
            co_await e;
        }

        // The machine's settings of the client's HTTP/2 connections
        SGCL_INLINE_HOT h2::TransportSettings transport_settings(const ClientSettings& cfg, uint32_t known_limit) noexcept {
            h2::TransportSettings t;
            t.machine.max_header_list_size = uint32_t(std::min<size_t>(cfg.max_response_header_bytes, 0xFFFFFFFFu));
            if (known_limit) {
                t.machine.initial_concurrent_streams = known_limit;   // the origin's server already told another connection
            }
            t.idle_timeout = cfg.idle_timeout;
            return t;
        }

        SGCL_API async::task<Attempt> round_trip(tracked_ptr<ClientSettings> cfg, tracked_ptr<Pool> pool, const Outgoing& o, time_point deadline, bool may_reuse) noexcept;

        // Whether the headers of the credentials go with a redirect: to the
        // same host or to one under it, as Go decides
        SGCL_INLINE_HOT bool same_or_sub_host(std::string_view from, std::string_view to) noexcept {
            if (from == to) {
                return true;
            }
            return to.size() > from.size() && to.substr(to.size() - from.size()) == from && to[to.size() - from.size() - 1] == '.';
        }

        // The Cookie field of a request with a jar: the request's own pairs
        // (each Cookie field's), less those a response of this exchange set
        // again (the jar holds what it set now), then the jar's, in one
        // field as RFC 6265 §5.4 asks; Go's client merges the same way
        SGCL_API string merged_cookie(const http::headers& fields, const vector<string>& reset, const string& from_jar) noexcept;

        // A request's fields with the jar's cookies for its target, when the
        // jar has any or a response of the exchange set some again; nullopt
        // when the request goes as it is
        SGCL_API optional<http::headers> with_jar(const cookie_jar& jar, const Outgoing& o, const vector<string>& reset) noexcept;

        // The space of the pool that covers a target: its origin, a path at
        // or under the space's, the longest of them
        SGCL_API tracked_ptr<AuthSpace> find_space(Pool& pool, const string& origin, std::string_view path) noexcept;

        // A space kept, in the place of one of the same origin and realm
        // (that one closed; the oldest, closed, past 256), unless the
        // settings the exchange runs with were closed by their holder (read
        // under the pool's lock, as close_settings closes them) or the client
        // was closed (its mark, set under the same lock): false then, the
        // space the exchange's alone, its caller zeroing it
        SGCL_API bool keep_space(Pool& pool, const tracked_ptr<AuthSpace>& sp, ClientSettings& cfg) noexcept;

        // The request-target of origin-form, Digest's uri
        SGCL_API std::string target_of(const net::url& u);

        // The body of an attempt as it goes, when it is in memory, for
        // auth-int's hash; nullopt for a stream or a form
        SGCL_API optional<std::string_view> auth_body_of(const Outgoing& o) noexcept;

        // The Authorization of a space for an attempt: Basic's, or Digest's
        // response with the next count of its nonce and a fresh cnonce
        // (RFC 7616 §3.4), made under a use of the space's password: nothing
        // once the space is closed, as if no space were kept
        SGCL_API optional<crypto::secret_text> space_authorization(AuthSpace& sp, const Outgoing& o);

        // The space a 401 is answered in, made of its best challenge: Digest
        // of the strongest algorithm of ours (SHA-512/256, SHA-256, MD5; a
        // -sess form after its plain one) with qop auth (auth-int when it is
        // the only one and the body is in memory; RFC 2069's form when no
        // qop is offered), else Basic; null when it offers neither
        SGCL_API tracked_ptr<AuthSpace> space_of_challenges(const http::headers& fields, const Outgoing& o, const string& origin,
                                                          const http::credentials& creds);

        // Whether a 401 refuses a Bearer token as invalid_token (RFC 6750 §3.1)
        SGCL_API bool bearer_refused(const http::headers& fields);

        // Whether a 401's best challenge says the nonce we sent is stale
        SGCL_API bool challenge_stale(const http::headers& fields);

        // The codings the client asks for by itself (client::decompress)
        inline constexpr std::string_view DecodedCodings = "gzip, deflate, br, zstd";

        // A response in the coding the client asked for, decoded as it is
        // read: a reader of gzip, of deflate (zlib's framing, RFC 9110
        // §8.4.1.2), of br or of zstd over the body; Content-Encoding and Content-Length gone.
        // A coding of another name, or several, leaves the response as it
        // came, as does a response without a body
        SGCL_API void decode_body(const response& res, std::string_view method);

        // --- the cache (cache.h) ----------------------------------------------

        inline int64_t cache_now() noexcept {
            return time::now().unix_seconds();
        }

        // A stored response as a response: its head with Age, its body from
        // memory (or its file); HEAD gets the head alone
        // A stored response's body, from memory or from its file (read on the
        // scheduler's I/O); nothing for HEAD
        SGCL_API async::task<slice<const byte>> cached_bytes(tracked_ptr<CacheEntry> e, bool head) noexcept;

        // A disk entry's head written again (after a 304 renewed it)
        SGCL_API async::task<> save_head(tracked_ptr<CacheState> st, tracked_ptr<CacheEntry> e) noexcept;

        SGCL_API response cached_response(const CacheEntry& e, const Outgoing& o, int64_t age, response::cache_status how, const slice<const byte>& bytes);

        // The 304 of a revalidation merged into the stored head (RFC 9111
        // §3.2): each field of the 304 replaces the stored ones of its name,
        // but the framing's; the times renewed
        //
        // A stored entry is never changed in place (a response may be reading
        // it): the renewed one is a copy that takes its place
        SGCL_API tracked_ptr<CacheEntry> refresh_entry(CacheState& st, const tracked_ptr<CacheEntry>& old, const http::headers& fresh, int64_t request_time,
                                                     int64_t response_time);

        // What a response's body is read through to be stored as it goes: a
        // copy kept to its end (within max_entry_bytes), then the entry put in
        // the cache; a body broken off, or past the limit, stores nothing
        struct CacheTee : io::mixin::reader<CacheTee> {
        public:
            using families = sgcl::families<io::family::reader>;

            io::reader inner;
            tracked_ptr<CacheState> st;
            tracked_ptr<CacheEntry> entry;
            vector<byte> kept;   // the body as it is read: moved into the entry at its end
            bool dropped = false;
            bool stored = false;

            // The caller's span handed on to inner (as io's tee_reader hands
            // it on), what it gave kept then
            SGCL_API expected<size_t, io::error> read(span<byte> out);

            SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept;

            // What a read of `asked` bytes of inner gave into `data`, kept
            // (a failure, or more than max_entry_bytes, drops it): true at
            // the body's end, when the entry is to be stored; the 0 of a
            // read that asked for nothing is no end
            SGCL_API bool took(const expected<size_t, io::error>& n, const byte* data, size_t asked);

            // The entry stored: in memory, or written to the directory
            SGCL_API async::task<> store();

        private:
            friend struct io::detail::SourceBounce;

            // read hands the caller's span on to inner (io/reader.h:
            // SourceBounce): whether inner bounces a read of `request`
            SGCL_INLINE_HOT bool _reads_through_async(size_t request) const noexcept {
                return io::detail::reads_through_async(inner, request);
            }
        };

        // A response stored as its body is read (or at once, for one without
        // a body); the request's Vary values kept
        SGCL_API void store_response(const tracked_ptr<CacheState>& st, const response& res, const Outgoing& o, const string& key,
                                   int64_t request_time, int64_t response_time);

        // A successful unsafe request drops what the cache holds of its URL,
        // and of its Location and Content-Location of the same origin (§4.4)
        SGCL_API void invalidate(CacheState& st, const net::url& target, const response& res);

        // A stale response revalidated in the background (stale-while-
        // revalidate): the request sent again as a validation, its answer
        // stored or merged by the exchange itself
        SGCL_API async::task<expected<response, io::error>> send_request(tracked_ptr<ClientSettings> cfg, tracked_ptr<Pool> pool, tracked_ptr<RequestImpl> req) noexcept;

        // `counted`: the request took a use of its own settings for it
        // (OwnSettingsUse::take), which it ends
        SGCL_API async::task<> revalidate_in_background(tracked_ptr<ClientSettings> cfg, tracked_ptr<Pool> pool, tracked_ptr<RequestImpl> req,
                                                      tracked_ptr<CacheEntry> e, bool counted) noexcept;

        SGCL_API async::task<expected<response, io::error>> send_request(tracked_ptr<ClientSettings> cfg, tracked_ptr<Pool> pool, tracked_ptr<RequestImpl> req) noexcept;
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct Pool {
            std::mutex lock;
            map<string, vector<IdleConnection>> idle;
            uint64_t next_id = 0;
            // HTTP/2: the connections of an origin (one, a second only when
            // the first has as many streams as its server allows), and the
            // dial under way to an origin that others wait for
            map<string, vector<tracked_ptr<h2::ClientH2>>> h2;
            map<string, async::event> h2_dialing;
            // the protection spaces the client's 401s were answered in (RFC
            // 9110 §11.5), for the next requests under them (auth spaces)
            vector<tracked_ptr<AuthSpace>> auth_spaces;
            // the key of the pool keys' hash of a proxy's password
            // (proxy_pool_key): 32 random bytes drawn when the pool is made
            // (a client's constructor, ClientAccess::own_pool), shared by the
            // copies of the client that share the pool, zeroed by the
            // client's close() (under the lock, as route_for reads it) or,
            // for a client never closed, when the pool goes
            crypto::secret_bytes proxy_key = crypto::random::secret(32);   // rules-lint: ok zeroed by close(): Pool::close's proxy_key.resize(0) under the lock (secret_bytes zeroes what it drops; NetCloseSecrets_Tests.HttpClientCloseForgetsItsSpacesAndItsProxyKey)
            // the pool itself, weakly: what each idle connection's timer
            // holds (PoolExpiry), one cell for the pool's life, set once a
            // tracked_ptr holds it (make_pool), so that a put allocates no
            // cell of its own
            weak_ptr<Pool> weak_self;
            // The client's close() (DESIGN 1351): the mark, set once under
            // the lock (read without it where a request starts, under it
            // where a connection would be kept); the HTTP/1.1 connections in
            // use (BusyConnection), each hold and let-go a push or a swap
            // with the last and a pop, entries of records gone pruned when
            // the list reaches busy_prune_at; the dials' stop source, every
            // dial under a token of it. The list's bound (DESIGN 1347, G6):
            // an entry per HTTP/1.1 connection of the pool in use (a dial or
            // an exchange: a descriptor each) and the entries of records
            // gone until the next prune, at most max(64, twice the entries
            // the last prune kept): never past max(64, 2 n) + 1 for n in use
            // (HttpClientClose_Tests.TheListOfConnectionsInUseIsBoundedByWhatIsLive).
            // It is filled by the requests of this client and its copies
            // alone (the pool is theirs): no peer adds an entry, its share
            // is the whole
            std::atomic<bool> closed = {false};
            vector<BusyEntry> busy;
            size_t busy_prune_at = 64;
            uint64_t next_hold = 0;
            async::stop_source dials;

            // A record of a connection the dial just made (a record of its
            // own; made before any lock)
            static tracked_ptr<BusyConnection> busy_record(const net::connection& c) noexcept {
                tracked_ptr<BusyConnection> b = make_tracked<BusyConnection>();
                b->c = c;
                b->self = b;
                return b;
            }

            // The record listed (the lock held); the transports of the
            // records a prune found gone go to `orphans`, closed by the
            // caller after the lock
            SGCL_INLINE_HOT void hold_locked(BusyConnection& b, vector<net::connection>& orphans) noexcept {
                if (busy.size() >= busy_prune_at) [[unlikely]] {
                    prune_locked(orphans);
                }
                b.at = busy.size();
                b.id = ++next_hold;
                busy.push_back(BusyEntry{b.self, b.id, b.transport});
            }

            // False once closed
            bool hold(BusyConnection& b) noexcept {
                vector<net::connection> orphans;
                bool held = false;
                {
                    std::lock_guard<std::mutex> g(lock);
                    if (!closed.load(std::memory_order_relaxed)) {
                        hold_locked(b, orphans);
                        held = true;
                    }
                }
                for (auto& c : orphans) {
                    (void)c.close();
                }
                return held;
            }

            // The record out of the list (the lock held); nothing for one
            // not in it. The entry moved into its place tells its record its
            // new place; a record found elsewhere than its place says (one
            // whose lock failed while the collector looked at it when an
            // entry moved) is looked for
            SGCL_INLINE_HOT void let_go_locked(BusyConnection& b) noexcept {
                if (b.at == BusyConnection::NotBusy) {
                    return;
                }
                size_t i = b.at;
                if (i >= busy.size() || busy[i].id != b.id) [[unlikely]] {
                    i = busy.size();
                    for (size_t k = 0; k < busy.size(); ++k) {
                        if (busy[k].id == b.id) {
                            i = k;
                            break;
                        }
                    }
                }
                b.at = BusyConnection::NotBusy;
                if (i < busy.size()) {
                    remove_locked(i);
                }
            }

            void let_go(BusyConnection& b) noexcept {
                std::lock_guard<std::mutex> g(lock);
                let_go_locked(b);
            }

            // The entry at i out: the last moved into its place
            SGCL_INLINE_HOT void remove_locked(size_t i) noexcept {
                if (i + 1 != busy.size()) {
                    busy[i] = std::move(busy.back());
                    if (tracked_ptr<BusyConnection> m = busy[i].record.lock()) {
                        m->at = i;
                    }
                }
                busy.pop_back();
            }

            // The entries of records gone (a response dropped unread, its
            // exchange collected) taken out, the transport of each still
            // alive put in `orphans` for the caller to close after the lock;
            // the next prune at twice what stays: constant work a hold,
            // amortized
            SGCL_API void prune_locked(vector<net::connection>& orphans) noexcept;

            // The connection the dial made over the transport named by the
            // record; false once closed (the transport closed by the close)
            bool rebind(BusyConnection& b, const net::connection& c) noexcept {
                std::lock_guard<std::mutex> g(lock);
                if (closed.load(std::memory_order_relaxed)) {
                    return false;
                }
                b.c = c;
                return true;
            }

            // The client's close(): every connection, the dials stopped, the
            // spaces and the proxy key (client.cpp)
            SGCL_API void close() noexcept;

            // A connection of the origin with room for one more stream, the
            // room reserved (the pool's lock, then the connection's)
            tracked_ptr<h2::ClientH2> take_h2(const string& key) noexcept {
                std::lock_guard<std::mutex> g(lock);
                auto it = h2.find(key);
                if (it == h2.end()) {
                    return tracked_ptr<h2::ClientH2>();
                }
                for (auto& h : it->second) {
                    if (h->reserve()) {
                        return h;
                    }
                }
                return tracked_ptr<h2::ClientH2>();
            }

            // What the origin's server allows a connection, as one of its
            // connections learned it (0: none knows yet)
            uint32_t h2_limit(const string& key) noexcept {
                vector<tracked_ptr<h2::ClientH2>> list;
                {
                    std::lock_guard<std::mutex> g(lock);
                    auto it = h2.find(key);
                    if (it == h2.end()) {
                        return 0;
                    }
                    list = it->second;
                }
                uint32_t most = 0;
                for (auto& h : list) {
                    if (uint32_t n = h->learned_limit()) {
                        most = most ? std::min(most, n) : n;
                    }
                }
                return most;
            }

            // false once closed: the caller closes the connection
            SGCL_INLINE_HOT bool add_h2(const string& key, const tracked_ptr<h2::ClientH2>& h) noexcept {
                std::lock_guard<std::mutex> g(lock);
                if (closed.load(std::memory_order_relaxed)) {
                    return false;
                }
                h2[key].push_back(h);
                return true;
            }

            void remove_h2(const string& key, const tracked_ptr<h2::ClientH2>& h) noexcept {
                std::lock_guard<std::mutex> g(lock);
                auto it = h2.find(key);
                if (it == h2.end()) {
                    return;
                }
                auto& list = it->second;
                for (size_t i = 0; i < list.size(); ++i) {
                    if (list[i] == h) {
                        list.erase(list.begin() + i);
                        break;
                    }
                }
                if (list.empty()) {
                    h2.erase(it);
                }
            }

            // The dial to an origin: this request's (an event of its own
            // set, the result in the pool, when it ends) or another's to wait for
            SGCL_INLINE_HOT optional<async::event> begin_dial(const string& key, const async::event& mine) noexcept {
                std::lock_guard<std::mutex> g(lock);
                auto it = h2_dialing.find(key);
                if (it != h2_dialing.end()) {
                    return it->second;
                }
                h2_dialing.insert_or_assign(key, mine);
                return nullopt;
            }

            SGCL_INLINE_HOT void end_dial(const string& key, const async::event& mine) {
                {
                    std::lock_guard<std::mutex> g(lock);
                    h2_dialing.erase(key);
                }
                mine.set();
            }

            // the timer's: the connection closed if it is still idle
            void expire(const string& key, uint64_t id) {
                optional<net::connection> gone;
                {
                    std::lock_guard<std::mutex> g(lock);
                    auto it = idle.find(key);
                    if (it == idle.end()) {
                        return;
                    }
                    auto& list = it->second;
                    for (auto x = list.begin(); x != list.end(); ++x) {
                        if (x->id == id) {
                            gone = x->c;
                            list.erase(x);
                            break;
                        }
                    }
                    if (list.empty()) {
                        idle.erase(it);
                    }
                }
                if (gone) {
                    (void)gone->close();
                }
            }

            // An idle connection of the origin, held in the list of those in
            // use under the same lock; nothing once closed
            optional<IdleConnection> take(const string& key, duration idle_timeout) {
                vector<net::connection> stale;
                optional<IdleConnection> found;
                {
                    std::lock_guard<std::mutex> g(lock);
                    if (closed.load(std::memory_order_relaxed)) {
                        return nullopt;
                    }
                    auto it = idle.find(key);
                    if (it == idle.end()) {
                        return nullopt;
                    }
                    auto& list = it->second;
                    auto now = sgcl::clock::now();
                    while (!list.empty()) {
                        auto x = list.back();
                        list.pop_back();
                        if (idle_timeout > duration::zero() && now - x.since > std::chrono::nanoseconds(idle_timeout)) {
                            stale.push_back(x.c);
                            continue;
                        }
                        found = x;
                        if (x.busy) {
                            hold_locked(*x.busy, stale);   // a prune's orphans closed with the stale
                        }
                        break;
                    }
                    if (list.empty()) {
                        idle.erase(it);
                    }
                }
                for (auto& c : stale) {
                    (void)c.close();
                }
                return found;
            }

            // A connection back from its exchange: let go of in the list of
            // those in use and kept idle, under one lock; closed instead once
            // the client is closed
            void put(const string& key, IdleConnection x, size_t most, duration idle_timeout) {
                optional<net::connection> dropped;
                uint64_t id = 0;
                {
                    std::lock_guard<std::mutex> g(lock);
                    if (x.busy) {
                        let_go_locked(*x.busy);
                    }
                    if (closed.load(std::memory_order_relaxed)) {
                        dropped = x.c;
                    } else if (auto& list = idle[key]; most == 0) {
                        dropped = x.c;
                    } else {
                        if (list.size() >= most) {
                            dropped = list.front().c;
                            list.erase(list.begin());
                        }
                        id = x.id = ++next_id;
                        list.push_back(std::move(x));
                    }
                }
                if (dropped) {
                    (void)dropped->close();
                }
                if (id && idle_timeout > duration::zero()) {
                    tracked_ptr<PoolExpiry> e = make_tracked<PoolExpiry>();
                    e->pool = weak_self;
                    e->key = key;
                    e->id = id;
                    // Kept for the timers' next start where the thread
                    // cannot start (the process at its limit of threads):
                    // the add throws nothing, and the connection keeps its
                    // expiry. With add_timer the refusal was thrown, and a
                    // close() that gave the connection back (noexcept, its
                    // catch) left it pooled with no expiry (DESIGN 1500)
                    async::detail::add_timer_keeping(sgcl::clock::now() + idle_timeout, e, [](void* p) {
                        auto e = static_cast<PoolExpiry*>(p);
                        if (auto pool = e->pool.lock()) {   // held through the call; gone: its connections went with it
                            pool->expire(e->key, e->id);
                        }
                    });
                }
            }

            void close_all() {
                vector<net::connection> all;
                vector<tracked_ptr<h2::ClientH2>> multiplexed;
                {
                    std::lock_guard<std::mutex> g(lock);
                    for (auto& kv : idle) {
                        for (auto& x : kv.second) {
                            all.push_back(x.c);
                        }
                    }
                    idle.clear();
                    for (auto& kv : h2) {
                        for (auto& h : kv.second) {
                            multiplexed.push_back(h);
                        }
                    }
                }
                for (auto& c : all) {
                    (void)c.close();
                }
                for (auto& h : multiplexed) {
                    h->close_if_idle();   // GOAWAY and closed when no stream is open
                }
            }
        };
    }
}
