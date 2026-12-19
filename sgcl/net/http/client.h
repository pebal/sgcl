//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/cookie_jar.h>
#include <sgcl/net/http/form.h>
#include <sgcl/net/http/proxy.h>
#include <sgcl/net/http/cache.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/http/websocket.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/url.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::net::http {
    using dial_function = function<async::task<expected<net::connection, io::error>>(const net::url&, async::stop_token)>;

    namespace detail {
        struct ClientSettings;   // src/net/http/client_state.h (the library's alone)
        struct Pool;             // src/net/http/client_state.h
        SGCL_API async::task<expected<response, io::error>> send_request(tracked_ptr<ClientSettings> cfg, tracked_ptr<Pool> pool, tracked_ptr<RequestImpl> req) noexcept;
    }

    // An HTTP/1.1 and HTTP/2 client with a pool of connections (Go's Client and
    // Transport in one). A handle of one word: copies share the pool. The
    // settings are public fields, read by each request when it starts.
    //
    // The pool is keyed by the origin (scheme, host, port); idle
    // connections are taken last in first out and dropped past
    // idle_timeout. A connection goes back when the body of its response
    // has been read to its end, and is closed when anything went wrong,
    // the server said Connection: close, or the body was not read. A
    // connection from the pool the server ended while it waited is seen
    // before the request goes (where the transport can tell without
    // waiting), and the request goes on a new one whatever its method; one
    // that failed after it went and before a byte of the response is sent
    // once more on a new one only when it may go twice (an idempotent
    // method, or Idempotency-Key) and its body can be sent again (RFC 9110
    // §9.2.2, Go's isReplayable).
    //
    // Redirects are followed up to max_redirects (too_many_redirects past
    // it): 301, 302 and 303 as a GET without a body (HEAD stays HEAD),
    // 307 and 308 with the method and the body, unless the body is a
    // stream (then the 307 is the response). Authorization, Cookie and
    // Proxy-Authorization do not follow to a host that is neither the same
    // nor under it, nor from https to http; a redirect may go from http to
    // https and back, as in Go. With follow_redirects off the 3xx itself is the response (Go's
    // CheckRedirect returning ErrUseLastResponse), its Location unread.
    //
    // https:// is over TLS 1.3, or TLS 1.2 to a server without 1.3
    // (net/tls.h): the connection made by
    // net::tls::connect with the `tls` settings (the system's roots), the
    // server name the URL's host (an IP address is checked against the
    // certificate's addresses), port 443 by default. A dial function given
    // makes the transport and TLS goes over it.
    //
    // HTTP/2 (RFC 9113) is offered first by ALPN ("h2", then "http/1.1")
    // while http2 is on, as Go does; a server that picks it gets one
    // connection per origin shared by the requests, a stream each (a
    // second connection only when the first has as many streams as its
    // server allows), the others HTTP/1.1 as before. h2c sends http:// as
    // HTTP/2 by prior knowledge (no Upgrade), for servers known to speak
    // it. A request's timeouts hold for its stream alone: past one it is
    // reset and the connection goes on. A stream the server never
    // processed goes again on its own: REFUSED_STREAM for any method, one
    // above a GOAWAY's last or lost with its connection for one that may
    // go twice (a body in memory, never a stream's). response::proto() tells
    // which protocol answered.
    //
    // Proxies (proxy.h): the environment's as the client is made, or the
    // one in `proxy`. An http:// request goes to an HTTP proxy in
    // absolute-form with Basic Proxy-Authorization from the proxy's URL,
    // an https:// one through CONNECT's tunnel with TLS (and HTTP/2) to
    // the origin over it, any request through SOCKS5's tunnel; an https://
    // proxy is reached over TLS first. The pool keys a connection by its
    // route: the proxy and the origin for a tunnel, the proxy alone for
    // forwarded requests.
    namespace detail {
        struct ClientAccess;
    }

    // How a download goes on after a transfer stopped (download.h)
    struct download_options {
        // A path + ".part" left by an earlier download of the same URL
        // continued: Range from its size with If-Range and the validator
        // kept beside it in path + ".part.meta". A failure of the transfer
        // then keeps both for the next call (a status error never does)
        bool resume = false;
        // A body broken off in this call continued from where it stopped
        // (Range with If-Range), this many times, when the server named a
        // strong validator (a strong ETag, or Last-Modified)
        int retries = 2;
    };

    class client {
    public:
        SGCL_API client() noexcept;

        // A copy shares the pool and copies the settings. There is no move
        // of its own: a moved-from client is the same client, as a moved-
        // from tracked_ptr still points (a member-wise move left its dial
        // and its TLS settings empty, ALPN without http/1.1 among them)
        client(const client&) = default;
        client& operator=(const client&) = default;

        // The request sent, redirects followed: the response, whose body is
        // read next; the error of the connection, or of net: invalid_url,
        // unsupported_scheme, malformed_response, header_too_large,
        // too_many_redirects. A 4xx or 5xx is a response. send() blocks the
        // thread (the exchange runs on the scheduler and the thread waits:
        // never from a worker); in a task `co_await client.async_send(req)`.
        // A final response the server sends while the body is still being
        // written is the response: a refusal (300 or above) stops the body
        // within the sockets' buffers, the 1 MiB a body goes unwatched when
        // no write waits and a piece of 256 KB (a refusal that comes while
        // the client waits for a body's stream, at its next block); a 2xx
        // lets it go on to its end. Not caught: a
        // response the system no longer hands over after the peer's reset
        // (macOS keeps it; a system that flushes its queues at a reset, as
        // RFC 9293 3.10.7.4 says a TCP should, loses it, and the write's
        // error is the result). It holds while the client reads only from
        // a write that waits or past the unwatched 1 MiB; lifting it takes
        // a read before every block written
        SGCL_API expected<response, io::error> send(const request& req) const;

        SGCL_API async::task<expected<response, io::error>> async_send(const request& req) const noexcept;

        SGCL_API expected<response, io::error> get(const string& url) const;

        SGCL_API async::task<expected<response, io::error>> async_get(const string& url) const noexcept;

        SGCL_API expected<response, io::error> head(const string& url) const;

        SGCL_API async::task<expected<response, io::error>> async_head(const string& url) const noexcept;

        SGCL_API expected<response, io::error> post(const string& url, const string& content_type, const string& body) const;

        SGCL_API async::task<expected<response, io::error>> async_post(const string& url, const string& content_type, const string& body) const noexcept;

        // A form, multipart/form-data (form.h): its fields and its files,
        // each file read from disk as the body goes out
        SGCL_API expected<response, io::error> post(const string& url, const http::form& f) const;

        SGCL_API async::task<expected<response, io::error>> async_post(const string& url, const http::form& f) const noexcept;

        // The file at url saved to path (curl -fo path url): the body
        // streamed through path + ".part" renamed at its end, a status other
        // than 2xx the error net::errc::http_status and no file; the
        // response, its body read (download.h)
        // A body broken off is continued from where it stopped (Range
        // with If-Range) o.retries times, when the server named a strong
        // validator; o.resume continues a part an earlier call left
        SGCL_API expected<response, io::error> download(const string& url, const string& path, const download_options& o = {}) const;
        SGCL_API async::task<expected<response, io::error>> async_download(string url, string path, download_options o = {}) const noexcept;

        // A WebSocket to url (ws:// or wss://) through this client's dial:
        // its proxy (as a CONNECT tunnel), its TLS settings with ALPN
        // http/1.1 alone, its dial function (websocket.h)
        // `websocket(...)` on this thread, `co_await async_websocket(...)` in a task
        SGCL_API expected<http::websocket, io::error> websocket(const string& url) const;
        SGCL_API expected<http::websocket, io::error> websocket(const string& url, const http::websocket::options& o) const;
        SGCL_API async::task<expected<http::websocket, io::error>> async_websocket(string url) const noexcept;
        SGCL_API async::task<expected<http::websocket, io::error>> async_websocket(string url, http::websocket::options o) const noexcept;

        // The idle connections of the pool closed now
        SGCL_API void close_idle_connections() const noexcept;

        // The client closed, with every copy (they share the pool): its
        // connections closed, idle or in use (a request in flight and a body
        // being read end with io::errc::closed), the HTTP/2 connections
        // ended, the dials under way stopped, the kept Digest and Basic
        // spaces' passwords and the proxy key zeroed; a request after it
        // answers io::errc::closed. Waits for nothing; a second call does
        // nothing. The settings fields are left as they are (close.md)
        SGCL_API void close() const noexcept;

        duration timeout = duration::zero();                     // the whole exchange, the body's reading included; zero: none
        duration connect_timeout = std::chrono::seconds(30);
        duration response_header_timeout = duration::zero();     // from the request sent to the head of the response
        duration idle_timeout = std::chrono::seconds(90);        // a connection in the pool
        size_t max_idle_per_host = 16;                           // Go's default is 2
        int max_redirects = 10;
        // false: no redirect followed, a 3xx is the response as it came
        // (its Location, its body), Go's CheckRedirect returning
        // ErrUseLastResponse; its Set-Cookie still goes into the jar
        bool follow_redirects = true;
        size_t max_response_header_bytes = 1 << 20;
        // The most bytes response::text(), bytes() and json() read of a
        // body, as it comes out of the decoding when the client decodes it
        // (a small gzip body that inflates past it stops there): past it
        // they fail with net::errc::body_too_large and the connection is
        // closed. A body read as a stream (response::body(), save(),
        // download()) has no limit. 0: none
        uint64_t max_response_body_bytes = uint64_t(64) << 20;
        // How a connection is made; tcp::connect by default (and TLS over
        // it for https://). A unix socket (Docker's API), a test's
        // connection in memory
        dial_function dial;
        // https://: the TLS settings (roots, groups, cipher suites,
        // insecure_skip_verify, handshake_timeout, a client certificate in
        // identities); the server name is the URL's host when none is set;
        // a session cache of the client's own, shared by its connections
        // (tls.session_cache = nullopt: no resumption)
        net::tls::config tls = _default_tls();
        bool http2 = true;   // https: "h2" offered first by ALPN
        bool h2c = false;    // http:// as HTTP/2 by prior knowledge
        // The proxy of each request: the environment's (http_proxy,
        // HTTPS_PROXY, ALL_PROXY, NO_PROXY) as the client is made, or one
        // set; http::proxy() for none
        http::proxy proxy = http::proxy::from_environment();
        // The cookies of the requests (cookie_jar.h): the Set-Cookie of
        // every response, redirects among them, kept in it, and the Cookie
        // field of every request taken from it, after the request's own
        // pairs; none by default, as in Go
        optional<cookie_jar> jar;
        // The credentials of the requests (auth): a 401 of the origin of a
        // request's own URL (and of its redirects within that origin)
        // answered once with them, Digest when the server offers it (the
        // strongest algorithm: SHA-512/256, SHA-256, MD5), else Basic; the
        // protection space then remembered in the pool, so that the next
        // requests under it send Authorization at once (Digest: the nonce
        // again, its count grown; stale=true answered with the new nonce).
        // A request's own (request::set_credentials) wins, and so does a
        // URL's user:password@, which goes as Basic at once, as Go sends it.
        // None by default
        optional<http::credentials> credentials;   // rules-lint: ok the program's own field of a value it holds: close() is const and ends the pool; the library's copies (a request's settings, a Digest space) are zeroed by close_settings and close_keys; close.md has the program reset it
        // Accept-Encoding: gzip, deflate sent by the client itself on a
        // request that has no Accept-Encoding of its own and no Range, and
        // the body decoded as it is read: the response's Content-Encoding and
        // Content-Length removed, response::uncompressed() true (Go's
        // transparent gzip, with deflate too). false: nothing sent, nothing
        // decoded (Go's DisableCompression). A request that sets its own
        // Accept-Encoding gets the body as it came
        bool decompress = true;
        // The private cache of the client's GET and HEAD (cache.h, RFC 9111):
        // a fresh stored response served with no request, a stale one asked
        // again with its validators, stale-while-revalidate and
        // stale-if-error; none by default
        optional<http::cache> cache;

    private:
        friend struct detail::ClientAccess;

        SGCL_INLINE_HOT static net::tls::config _default_tls() noexcept {
            net::tls::config c;
            c.alpn = {string("http/1.1")};
            c.session_cache = net::tls::session_cache();   // the client's connections resume each other's sessions
            return c;
        }

        SGCL_API tracked_ptr<detail::ClientSettings> _settings() const noexcept;

        SGCL_INLINE_HOT static request _post(const string& url, const string& content_type, const string& body) noexcept {
            request r("POST", url);
            r.set_header("Content-Type", content_type);
            r.set_body(body);
            return r;
        }

        tracked_ptr<detail::Pool> _pool;
        function<async::task<expected<crypto::secret_text, io::error>>(bool)> _authorization;   // oauth2::token_source::client's: the whole value, a secret (DESIGN 1033)
    };

    namespace detail {
        // What the library's own users of a client reach (a reverse
        // proxy: the settings taken once, the pool shared)
        struct ClientAccess {
            SGCL_INLINE_HOT static tracked_ptr<ClientSettings> settings(const client& c) noexcept {
                return c._settings();
            }

            SGCL_INLINE_HOT static const tracked_ptr<Pool>& pool(const client& c) noexcept {
                return c._pool;
            }

            // A pool of its own, shared with no copy made before (a forward
            // proxy's rule on addresses: no connection another made)
            SGCL_API static void own_pool(client& c) noexcept;

            // The Authorization every request gets (oauth2::token_source::client)
            static void set_authorization(client& c, function<async::task<expected<crypto::secret_text, io::error>>(bool)> f) noexcept {
                c._authorization = std::move(f);
            }
        };
    }
}

#include <sgcl/net/http/download.h>   // IWYU pragma: export (download and the response's json and save: one API)
// DNS over HTTPS for net::dns, the resolver's transport of an "https://"
// server (src/net/http/detail/doh.cpp): installed into the resolver's hooks
// as this header is included, so that dns.h itself needs no HTTP. The
// pointer below links that source in, where the transport is a constant of
// the link: in place before any static initializer, no initializer of its
// own (sgcl/net/tls.h)
namespace sgcl::inline v1::net::detail {
    SGCL_API bool install_dns_https() noexcept;

#if defined(SGCL_WEAK_OVERRIDE)
    SGCL_API extern const bool dns_https_installed;

    [[gnu::used]] inline const bool* const dns_https_link = &dns_https_installed;
#else
    inline const bool dns_https_installed = install_dns_https();
#endif
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::download_options) == 8);
    static_assert(alignof(sgcl::net::http::download_options) == 4);
    static_assert(sizeof(sgcl::net::http::client) == 864);
    static_assert(alignof(sgcl::net::http::client) == 8);
}
#endif
// ABI layout end
