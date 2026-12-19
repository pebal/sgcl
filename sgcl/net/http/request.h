//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/form.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/multipart.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/message_body.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/url.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>

#include <concepts>
#include <cstdint>
#include <initializer_list>

namespace sgcl::inline v1 {
    template<class T>
    class mapper;
}

namespace sgcl::inline v1::net::http {
    // A user and a password a client answers a 401's challenge with
    // (client::credentials, request::set_credentials): Digest when the
    // server offers it, else Basic. The password is a secret (DESIGN 769):
    // a literal or a designated initializer sets it, a string by name,
    // crypto::secret_text(s); a copy of the struct copies it into storage
    // of its own, zeroed when it goes; read where the Authorization is made
    struct credentials {
        string user;
        crypto::secret_text password;
    };

    namespace detail {
        inline constexpr char AuthUserKey = 0;   // the user an authentication middleware let in (auth.h): request::authenticated_user()

        enum class RequestBodyKind : uint8_t { none, text, bytes, stream, form, held, secret };   // RequestImpl::BodyKind; held: a slice the library's caller owns (RequestAccess::set_body); secret: set_secret_body

        // What a request is made of, on either side
        struct RequestImpl;   // src/net/http/request_state.h (the library's alone)

        struct RequestAccess;
    }

    // A request: the same type for the client, which builds one and sends
    // it, and for the server, which hands the one it read to a handler, as
    // in Go. A handle of one word: a copy is the same request.
    //
    // The body of a received request is read with text(), bytes() or as a
    // stream, body(); each read is bounded by the server's max_body_bytes
    // (net::errc::body_too_large past it). A handler that does not read it
    // has what is left read for it after it returns, up to 256 KB (Go's
    // bound), and past that the connection is closed.
    class request
    : public net::mixin::message_body<request> {
    public:
        using families = sgcl::families<net::family::message_body>;

        // A request to send: the method as given ("GET", "POST"), the URL
        // parsed now and its error reported by the send (net::errc::invalid_url,
        // a text past 512 MiB among it: url.h's UrlMaxSize)
        SGCL_API request(const string& method, const string& url) noexcept;

        SGCL_API string method() const noexcept;

        // The protocol the request came over, as Go's r.Proto: "HTTP/1.1",
        // "HTTP/1.0" or "HTTP/2.0"
        SGCL_API string proto() const noexcept;

        // The URL: the client's as parsed, or, on the server, the one the
        // request was for ("http://" + Host + the target, or the target in
        // absolute form). A client request whose URL did not parse has
        // none: invalid_argument (the send reports it as invalid_url first)
        SGCL_API net::url url() const;

        // A field of the head, "" when there is none
        SGCL_API string header(string_view name) const noexcept;

        SGCL_API http::headers& headers() const noexcept;

        SGCL_API request& set_header(const string& name, const string& value) noexcept;

        SGCL_API request& add_header(const string& name, const string& value) noexcept;

        // The body to send, with its Content-Length
        SGCL_API request& set_body(const string& text) noexcept;

        SGCL_API request& set_body(vector<byte> bytes) noexcept;

        // A stream, read when the request is sent: with its length given,
        // Content-Length; without, chunked. A stream cannot be sent twice,
        // so a request with one is neither retried nor redirected with 307
        SGCL_API request& set_body(const io::reader& stream, optional<uint64_t> length = nullopt);

        // A form, multipart/form-data (form.h): Content-Type set to the
        // form's (its boundary), the body's length taken when it is sent
        // (the files' sizes then), each file read as the body goes out. A
        // form is sent again as it is, so a request with one is retried and
        // redirected with 307 as one of text is; a file that cannot be read
        // is the send's error
        SGCL_API request& set_body(const http::form& f) noexcept;

        // The body to send as a secret (RULES 3.17, DESIGN 1608), beside
        // set_secret_header: the text copied into a crypto::secret_text of
        // the request's own, never one of the other body forms, so that the
        // logs and the cache never see it. Sent with its Content-Length:
        // over HTTP/1.1 written with the head in wiping storage of their
        // exact size, over HTTP/2 copied into a room of the exchange's own,
        // sent from there and zeroed once written, done or failed; each
        // exchange copies it once, zeroed at the exchange's end. It replaces
        // another body (set_body), as a set_body replaces it; an empty text
        // takes it away. A redirect that keeps the method (a 307 or 308;
        // a 301, 302 or 303 of a GET or a HEAD) sends it again to the same
        // host or one under it, any port, never from https to http: such a
        // redirect to any other place is not followed, and is the
        // response. A 301, 302 or 303 of another method drops it with the
        // method (the hop is a GET without a body). A request with one is
        // neither served from the client's cache nor stored in it. The request
        // keeps its copy until it is set empty or the request is collected:
        // set it empty when the request will not go again, to zero it now.
        // A view (a literal, a const char*, a string) is copied; a
        // secret_text passes as itself and is copied the same way (the
        // RULES 3.17 pair)
        SGCL_API request& set_secret_body(string_view text) noexcept;

        template<std::same_as<crypto::secret_text> S>
        request& set_secret_body(const S& text) noexcept {
            return set_secret_body(text.as_string_view());
        }

        // The text set_secret_body set; empty when none. A reference into
        // the request, valid while it lives and until the next
        // set_secret_body or set_body
        SGCL_API const crypto::secret_text& secret_body() const noexcept;

        // The response's body is a secret (a token endpoint's answer;
        // DESIGN 1608): the client reads every response of the request's
        // exchange so that no buffer of its own keeps a byte of the body
        // once it has left it (the connection's read buffer over HTTP/1.1;
        // over HTTP/2 the connection's read room and the stream's own
        // buffer, a wiping one), read, dropped or given up by the
        // response's close(), a limit, a timeout or a stop (over HTTP/2 a
        // frame that comes after the stream's reset among them: the
        // connection, once it carried such a response, zeroes every byte
        // it reads, other streams' too); asks for no content coding (it sends
        // Accept-Encoding: identity unless the program set the field, and
        // decodes nothing), and neither serves the request from its cache
        // nor stores the answer there. The response is read whole by
        // response::secret_text(). Off by default
        SGCL_API request& set_secret_response(bool on = true) noexcept;

        SGCL_API bool secret_response() const noexcept;

        // The Authorization of a request to send, as a secret (RULES 3.17,
        // DESIGN 1033): the whole value ("Bearer <token>", "Basic <base64>",
        // another scheme's) copied into the request's own
        // crypto::secret_text, never one of its fields: header() and
        // headers() do not show it. Written last among the fields when the
        // request goes; the bytes of the head (HTTP/1.1) or of the HEADERS
        // frame (HTTP/2) that carry it are zeroed when that write ends,
        // done or failed. It wins over an Authorization field the program
        // set with set_header, which is then not sent (one Authorization,
        // RFC 9110 §11.6.2), and over the client's own credentials and
        // token source for this request. A redirect drops it where the
        // client drops the request's own Authorization (another host not
        // under the first, https to http). The request keeps its copy until
        // the value is set empty or the request is collected: set it empty
        // when the request will not go again, to zero it now. A value with
        // CR, LF or NUL fails the send with invalid_argument, the value not
        // in the message. A view (a literal, a const
        // char*, a string) is copied; a secret_text passes as itself and is
        // copied the same way (a template only so that a literal is not
        // ambiguous between the two)
        SGCL_API request& set_authorization(string_view value) noexcept;

        template<std::same_as<crypto::secret_text> S>
        request& set_authorization(const S& value) noexcept {
            return set_authorization(value.as_string_view());
        }

        // set_authorization of "Bearer " and the token (RFC 6750 §2.1),
        // written straight into the request's secret, no text of it on the
        // way; an empty token takes the Authorization away
        SGCL_API request& set_bearer_token(string_view token) noexcept;

        template<std::same_as<crypto::secret_text> S>
        request& set_bearer_token(const S& token) noexcept {
            return set_bearer_token(token.as_string_view());
        }

        // The value set_authorization, set_bearer_token or set_basic_auth
        // gave; empty when none. A reference into the request, valid while
        // it lives and until the next of those calls. A received request's
        // Authorization is a field of its head: header("Authorization"),
        // basic_auth()
        SGCL_API const crypto::secret_text& authorization() const noexcept;

        // A field whose value is a secret (a key's base64, a session token):
        // the value copied into a crypto::secret_text of the request's own,
        // under the name, never one of its fields: header() and headers()
        // do not show it. Written last among the fields, after the
        // Authorization, when the request goes; the bytes of the head
        // (HTTP/1.1) or of the HEADERS frame (HTTP/2, a literal never
        // indexed, RFC 7541 §7.1.3) that carry it are zeroed when that write
        // ends, done or failed. It wins over a field of the same name the
        // program set with set_header, which is then not sent. A redirect
        // drops it where it drops the request's own Authorization; a request
        // with one is neither served from the client's cache nor stored in
        // it. A Proxy-Authorization, this one as the plain field, goes only
        // to a proxy that forwards the request (plain http through an HTTP
        // proxy), in place of the proxy URL's credentials; on every other
        // route it is left out. The request keeps its copy until the value
        // is set empty under the name, which takes it away, or the request
        // is collected. A name
        // that is not a token, one the client writes itself (Host,
        // Content-Length, Transfer-Encoding, Connection, Keep-Alive,
        // Proxy-Connection, TE, Upgrade) or Authorization (set_authorization),
        // or a value with CR, LF or NUL fails the send with invalid_argument,
        // the value never in the message. A view (a literal, a const char*, a
        // string) is copied; a secret_text passes as itself and is copied the
        // same way (the RULES 3.17 pair)
        SGCL_API request& set_secret_header(const string& name, string_view value) noexcept;

        template<std::same_as<crypto::secret_text> S>
        request& set_secret_header(const string& name, const S& value) noexcept {
            return set_secret_header(name, value.as_string_view());
        }

        // The value set_secret_header set under the name (compared without
        // case); empty when none. A reference into the request, valid while
        // it lives and until the next set_secret_header (of any name: the
        // records may move). A received request's fields are its head's:
        // header(name)
        SGCL_API const crypto::secret_text& secret_header(string_view name) const noexcept;

        // Authorization: Basic of the user and the password, sent now
        // whatever the server asks (Go's SetBasicAuth): over https alone,
        // the password is in clear text. set_authorization of "Basic " and
        // the base64 of user:password, both read where they lie and the
        // value written in wiping storage of its exact size (DESIGN 1033)
        SGCL_API request& set_basic_auth(string_view user, string_view password) noexcept;

        // The user and the password of the request's Authorization: Basic
        // (Go's r.BasicAuth): the value set_authorization or set_basic_auth
        // gave, else the Authorization field (a received request's);
        // nullopt for none, another scheme, or a value that is not one. The
        // password lands in the struct's secret_text, the decoding buffer
        // zeroed
        SGCL_API optional<http::credentials> basic_auth() const noexcept;

        // The credentials the request answers a 401 of its origin with
        // (Digest when offered, else Basic), once; they win over the
        // client's (client::credentials). Not sent before the server asks,
        // nor to another origin a redirect leads to. The password is copied
        // into the request's secret_text (RULES 3.17); a secret_text passes
        // as itself and is copied the same way (a template only so that a
        // literal, a const char* and a string keep the string_view form)
        SGCL_API request& set_credentials(const string& user, string_view password) noexcept;

        template<std::same_as<crypto::secret_text> S>
        request& set_credentials(const string& user, const S& password) noexcept {
            return set_credentials(user, password.as_string_view());
        }

        // The user an authentication middleware of the server (basic_auth,
        // digest_auth) let in; "" for none
        SGCL_API string authenticated_user() const noexcept;

        // The server's side. {name} of the route's pattern, unescaped
        SGCL_API string path_value(string_view name) const noexcept;

        // The first value of the name in the query, "" when there is none:
        // found in the query's text where the URL holds it, only that value
        // decoded (the pairs before it are not made into strings):
        // query_params::first without its limit, which a URL's query is
        // within
        SGCL_API string query(string_view name) const noexcept;

        // The value of the first cookie of the name in the Cookie fields
        SGCL_API string cookie(string_view name) const noexcept;

        // Content-Length as the request gave it; nullopt for chunked or none
        SGCL_API optional<uint64_t> content_length() const noexcept;

        SGCL_API net::endpoint remote_endpoint() const noexcept;

        // What the TLS handshake of the connection a server's request came
        // over settled (Go's r.TLS): the client's certificates (mTLS),
        // whether the session was resumed, the protocol; nullopt for a
        // request over plain TCP and for a client's request
        SGCL_API optional<net::tls::state> tls() const noexcept;

        // A server's request: stopped when the server closes (close(), or
        // the end of a shutdown for this connection), a write of the
        // response fails or (HTTP/2) the connection ends. A client's: the
        // token set_stop gave, an empty one by default
        SGCL_API async::stop_token stop() const noexcept;

        // A client's request cancelled by the token (Go's
        // NewRequestWithContext): a stop before the send, or while it
        // waits for the connection, the head or the body, ends it with
        // ECANCELED (the connection closed, an HTTP/2 stream reset), the
        // reads of the body after it too. A watch of the token goes with
        // the exchange to the end of its body
        SGCL_API request& set_stop(const async::stop_token& token) noexcept;

        // The URL to send to, parsed now; its error reported by the send
        // (net::errc::invalid_url), as the constructor's. On a server's
        // request, in a middleware of server::use, a rewrite: the router
        // takes the request by this URL (a URL that does not parse: 500)
        SGCL_API request& set_url(const string& url) noexcept;

        // The whole body as text, bounded by the server's max_body_bytes.
        // text() blocks the thread (the reading runs on the scheduler and
        // the thread waits for it: never from a worker); a handler that is
        // a task writes `co_await req.async_text()` (text and bytes:
        // mixin::message_body)
        SGCL_API async::task<expected<string, io::error>> async_text() const noexcept;

        SGCL_API async::task<expected<vector<byte>, io::error>> async_bytes() const noexcept;

        // The body as a stream (reads bounded by max_body_bytes); an empty
        // stream for a request without a body
        SGCL_API io::reader body() const noexcept;

        // The body's parts, read as they come (multipart.h): a reader over
        // body() with the Content-Type's boundary, within the limits given
        // (1000 parts, 16 KB a part's head by default) and the server's
        // max_body_bytes; net::errc::not_multipart for a Content-Type that
        // is not multipart/..., malformed_multipart for one without a
        // boundary
        SGCL_API expected<multipart_reader, io::error> multipart() const noexcept;

        SGCL_API expected<multipart_reader, io::error> multipart(const multipart_reader::limits& l) const noexcept;

        // The fields of a form the body holds, in their order: of
        // application/x-www-form-urlencoded, or the parts of
        // multipart/form-data that are not files (a file's part is read
        // past: multipart() reads files); none for another Content-Type or
        // no body. The values together at most 10 MB, as Go's
        // ParseMultipartForm keeps them (net::errc::body_too_large past it),
        // within the server's max_body_bytes. The URL's query is query().
        // form() blocks the thread (the reading runs on the scheduler: never
        // from a worker); a handler that is a task writes
        // `co_await req.async_form()`
        SGCL_API expected<net::query_params, io::error> form() const;

        SGCL_API async::task<expected<net::query_params, io::error>> async_form() const noexcept;

        // The body as JSON into a T through describe (core/field_list.h;
        // Gin's ShouldBindJSON, FastAPI's model): read to its end, at most
        // max_bytes (net::errc::body_too_large past them, before a byte is
        // read for a Content-Length past them), then parsed; the error of a
        // body that is no T names the field ("/age"). The untyped value is
        // json<encoding::json>(). Defined in bind.h (server.h and http.h
        // bring it in). json() blocks the thread; a handler that is a task
        // writes `co_await req.async_json<T>()`
        template<class T>
        expected<T, io::error> json(uint64_t max_bytes = uint64_t(1) << 20) const;
        template<class T>
        async::task<expected<T, io::error>> async_json(uint64_t max_bytes = uint64_t(1) << 20) const noexcept;

        // The form's fields (form()) into a T through describe: each field
        // of T from the parameter of its name, a sequence or a set from every
        // value of the name, a field absent left as it is (an error when it
        // is required()); the text of a number, a bool, an enum's name, an
        // optional's value (empty: none) as CSV reads them
        template<class T>
        expected<T, io::error> form() const;
        template<class T>
        async::task<expected<T, io::error>> async_form() const noexcept;

        // The URL's query into a T, as form<T>() binds a form; nothing waits
        template<class T>
        expected<T, io::error> query() const;

        // The same through a mapper of T: its writable entries by their
        // names, through their setters (a refusal is invalid_value at the
        // field); every T of the value read through it
        template<class T>
        expected<T, io::error> json(const mapper<T>& m, uint64_t max_bytes = uint64_t(1) << 20) const;
        template<class T>
        async::task<expected<T, io::error>> async_json(mapper<T> m, uint64_t max_bytes = uint64_t(1) << 20) const noexcept;
        template<class T>
        expected<T, io::error> form(const mapper<T>& m) const;
        template<class T>
        async::task<expected<T, io::error>> async_form(mapper<T> m) const noexcept;
        template<class T>
        expected<T, io::error> query(const mapper<T>& m) const;

        // The trailers of a chunked body, once it has been read to its end
        SGCL_API http::headers trailers() const noexcept;

        // Proactive negotiation (RFC 9110 §12.5.1): the best of the offered
        // media types for the Accept field — each offer weighed by the most
        // specific range that matches it (type/subtype with its parameters,
        // then without, then type/*, then */*), the heaviest above q=0
        // chosen, the first offered of equal weight; "" when none is
        // acceptable (the handler answers 406). No Accept field: the first
        // offered. At most 8 KiB of the fields and 64 ranges are read
        // (longer: as no field), so a request costs O(field + ranges x
        // offers)
        //
        //     auto type = req.accepts({"application/json", "text/html"});
        SGCL_API string accepts(std::initializer_list<string> offered) const;

        SGCL_API string accepts(const vector<string>& offered) const;

        // The offered language tag RFC 4647 §3.4's lookup gives for
        // Accept-Language: the ranges by weight (q=0 never), each matched
        // exactly with a tag and then shortened by its last subtag (a
        // single-letter or digit subtag with the one after it) until one is;
        // "*" skipped; "" when none matches (the caller's default: §3.4.1).
        // A range never widens: "en" does not take "en-GB" (accepts_languages
        // does). No field: the first offered
        SGCL_API string accepts_language(const vector<string>& offered) const;

        // The offered tags Accept-Language takes by RFC 4647 §3.3.1's basic
        // filtering (HTTP/1.1's matching, RFC 9110 §12.5.4): a range matches
        // a tag it equals or begins up to a "-" ("en" takes "en-GB"), "*"
        // any; each tag weighed by its longest matching range's q, the
        // acceptable ones (q > 0) heaviest first, equal ones in the offers'
        // order; at most the first 256 offers. No field: all of them
        SGCL_API vector<string> accepts_languages(const vector<string>& offered) const;

        // The nonce of the page's Content Security Policy, made for this
        // request by the csp middleware (csp.h), for HTML the handler writes
        // by hand; "" without the middleware
        SGCL_API string csp_nonce() const noexcept;

        // A server's request: when the server began to read its head, its
        // first bytes come (HTTP/2: its HEADERS decoded), on sgcl::clock —
        // the start of the queue delay a load_shed measures. A client's:
        // the epoch
        SGCL_API time_point received_at() const noexcept;

    private:
        friend struct detail::RequestAccess;

        SGCL_INLINE_HOT explicit request(const tracked_ptr<detail::RequestImpl>& impl) noexcept
        : _impl(impl) {
        }

        tracked_ptr<detail::RequestImpl> _impl;

        SGCL_API static async::task<expected<vector<byte>, io::error>> _co_bytes(tracked_ptr<detail::RequestImpl> impl) noexcept;

        SGCL_API static async::task<expected<net::query_params, io::error>> _co_form(tracked_ptr<detail::RequestImpl> impl) noexcept;

        SGCL_API static async::task<expected<string, io::error>> _co_text(tracked_ptr<detail::RequestImpl> impl) noexcept;

    };

    namespace detail {
        struct RequestAccess {
            SGCL_INLINE_HOT static request make(const tracked_ptr<RequestImpl>& impl) noexcept {
                return request(impl);
            }

            SGCL_INLINE_HOT static const tracked_ptr<RequestImpl>& impl(const request& r) noexcept {
                return r._impl;
            }

            // HTTP/2: the request's body sent beside the response (gRPC's streams)
            SGCL_API static void set_duplex(const request& r) noexcept;

            // A stream body's reader closed by the client once, at every
            // end of its exchange (its close(); Go's Transport closes every
            // request's Body so): by the task that read it last, once that
            // task is done with it (the body read out, the stream reset, an
            // error, the connection gone), or at the exchange's end when no
            // task read it. For the library's own readers whose close does
            // not wait (gRPC's request stream gives back its message there;
            // DESIGN 1412)
            SGCL_API static void set_close_body(const request& r) noexcept;

            // The body as a slice with its owner, held as it is: no copy at
            // the call nor at a send (s3's put and upload_part, DESIGN 1007)
            SGCL_API static void set_body(const request& r, slice<const byte> body) noexcept;

            // The library's own request done with its secrets once it went:
            // its Authorization, its secret fields and its secret body zeroed
            // now, not left to the request's sweep (RULES 3.17; DESIGN 1033
            // D3, 1347, 1608)
            SGCL_API static void forget_secrets(const request& r) noexcept;
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::credentials) == 96);
    static_assert(alignof(sgcl::net::http::credentials) == 8);
    static_assert(sizeof(sgcl::net::http::request) == 8);
    static_assert(alignof(sgcl::net::http::request) == 8);
}
#endif
// ABI layout end
