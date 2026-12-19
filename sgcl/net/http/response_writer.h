//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/family.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/http/cookie.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/connection.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <cstddef>
#include <string>
#include <type_traits>

namespace sgcl::inline v1 {
    template<class T>
    class mapper_view;
}

namespace sgcl::inline v1::txt {
    class html_stencil;
    class html_stencil_set;
    class value;
}

namespace sgcl::inline v1::io {
    class error;
}

namespace sgcl::inline v1::net::http {
    struct problem;   // problem.h

    namespace detail {
        // The server's side of one exchange: the response as the handler
        // builds it, and how it goes out (over the wire of HTTP/1.1, or on
        // an HTTP/2 stream when h2 is set, or into a record when record is
        // set: a response recorder's)
        struct WriterImpl;   // src/net/http/response_writer_state.h (the library's alone)

        struct WriterAccess;
    }

    // The response a handler writes (Go's http.ResponseWriter). write()
    // does not wait: it adds to a buffer in memory, and the server sends
    // the whole response once the handler returns, with an exact
    // Content-Length, so a handler that never waits is a plain function.
    // Streaming (a large body, server-sent events) is flush(): it sends the
    // head and what is buffered, and the body goes on chunked from there
    // (to an HTTP/1.0 client: to the end of the connection); a
    // Content-Length the handler set before the first flush is kept then.
    // This is simplicity bought with memory: a body built whole is held
    // whole until it is sent.
    //
    // The server writes the framing itself: a Transfer-Encoding or a
    // Content-Length of the handler's is not sent as it stands (a length
    // set before a flush is honoured, and a body that does not match it
    // closes the connection after it). "Connection: close" among the
    // handler's fields ends the connection after the response.
    //
    // A writer kept past its response (a task the handler started holds a
    // copy) writes nowhere once the server has sent the response: a write
    // or an error() is dropped, a flush is io::errc::closed, and the
    // connection, gone on to the next request, never sees its bytes.
    //
    // A writer of io (io::mixin::writer: req::writer takes it, so io::copy,
    // io::write and copy_from write into the body). A write takes all of
    // its bytes into the body and returns their number; one into a
    // response that has gone is io::errc::closed, and one after the writer's
    // first error (a failed flush, a file that could not be read) returns
    // that error; neither takes anything.
    class response_writer
    : public io::mixin::writer<response_writer> {
    public:
        using families = sgcl::families<io::family::writer>;

        // 200 unless set; 100 to 199 are not the handler's (invalid_argument),
        // nor anything outside 200 to 999; after the head has gone, ignored
        SGCL_API response_writer& set_status(int code);

        SGCL_API int status() const noexcept;

        SGCL_API response_writer& set_header(const string& name, const string& value) noexcept;

        SGCL_API response_writer& add_header(const string& name, const string& value) noexcept;

        // A Set-Cookie field added (one per cookie: several cookies are
        // several fields)
        SGCL_API response_writer& add_cookie(const cookie& c);

        // The fields of the response; changed after the head has gone, they
        // go nowhere
        SGCL_API http::headers& headers() const noexcept;

        // The bytes into the body: their number, or io::errc::closed after
        // the response has ended (the handler returned: a writer kept past
        // it); before that, a hijacked response's writes are taken and never
        // sent, as before. Once the writer holds an error (a flush that
        // failed, a file that could not be read, a field that cannot be
        // written), every write returns that first error and takes nothing
        // A text's bytes, read where they lie (DESIGN 973): a string, a text
        // slice, a literal, a std::string, a view — a string_view beside the
        // bytes' span, which no text converts to; a char* or a char array is
        // read to its NUL, as std reads one into a view
        SGCL_INLINE_HOT expected<size_t, io::error> write(string_view text) const noexcept {
            return _write(io::detail::bytes_of(text));
        }

        SGCL_API expected<size_t, io::error> write(span<const byte> data) const noexcept;

        // The file from its position to its end, as the body's bytes (the
        // position moved to the end). When it is all the body (HTTP/1.1,
        // nothing written before or after it, no flush), it goes after
        // the head by sendfile, the file's pages to the socket with no
        // copy through the process (over TLS read in blocks and sealed
        // where they lie), and its length is the Content-Length; else its
        // bytes are taken as write(bytes) takes them. Only the body:
        // Content-Type and the rest are the handler's. The bytes taken from
        // the file; a read of it that fails is its error (kept, as before,
        // for the flush to return), io::errc::closed after the response
        // has gone
        SGCL_API expected<size_t, io::error> write(const io::file& f) const;

        // Sends now: the head, if it has not gone, and what is buffered.
        // A handler runs on a worker, so it flushes as a task does, `co_await
        // w.async_flush()`; flush() blocks a thread (a response written from
        // one of the program's threads, never a worker). After the
        // response has ended (or been hijacked): io::errc::closed
        SGCL_API expected<void, io::error> flush() const;

        SGCL_API async::task<expected<void, io::error>> async_flush() const noexcept;

        // A value as the response's JSON (Gin's c.JSON, FastAPI's return of a
        // model): the status, Content-Type application/json, the value's
        // text through describe (encoding::json::stringify), what was
        // buffered dropped. On a writer that takes no more writes, what write
        // would refuse with, before the value is encoded and with nothing of
        // the response changed (io::errc::closed after the response has
        // ended, the writer's first error once it holds one); else a value
        // JSON has no text for (NaN, a cycle) is its error, and the response
        // is a 500. Defined in bind.h (server.h and http.h bring it in)
        template<class T>
        expected<void, io::error> json(const T& value, int code = 200);

        // The value's text through a view of T (encoding::json::stringify(value, view))
        template<class V, class T>
        expected<void, io::error> json(const V& value, const mapper_view<T>& view, int code = 200);

        // The status with its reason as text/plain ("404 Not Found" gives
        // "Not Found\n"), what was buffered dropped: Go's http.Error
        SGCL_INLINE_HOT void error(int code) {
            error(code, reason(code));
        }

        SGCL_API void error(int code, string_view message);

        // A problem detail as the response (RFC 9457, problem.h): the status,
        // application/problem+json — application/problem+xml when the
        // request's Accept prefers it (RFC 9110 §12.5.1) — and the problem's
        // text, what was buffered dropped. The first: the status alone,
        // about:blank with its reason phrase as title
        SGCL_API void problem(int code);

        SGCL_API void problem(int code, const http::problem& p);

        // A binding error of request::json/form/query answered
        // (problem::from: 422, 400 or 413, the field's pointer in "errors")
        SGCL_API void problem(const io::error& binding_error);

        // An html_stencil rendered as the response: text/html;
        // charset=utf-8, the status, the page written; with the request's
        // CSP nonce (csp.h) on each <script> and <style> of the template's
        // own text, and the limits of html_render_options. On a writer that
        // takes no more writes, what write would refuse with, before the page
        // is rendered and with nothing of the response changed
        // (io::errc::closed after the response has ended, the writer's first
        // error once it holds one); else a render that fails answers 500 and
        // is returned as net::errc::render_failed (the stencil's reason and
        // place in the error's path). html.h has the types' definitions
        SGCL_API expected<void, io::error> html(const txt::html_stencil& t, const txt::value& data, int code = 200);

        SGCL_API expected<void, io::error> html(const txt::html_stencil_set& s, string_view name, const txt::value& data, int code = 200);

        // The same with a value of the program's, through a view of T
        // (defined in html.h)
        template<class T>
            requires(!std::is_convertible_v<const T&, txt::value>)
        expected<void, io::error> html(const txt::html_stencil_set& s, string_view name, const T& data,
                                       const mapper_view<T>& view = mapper_view<T>(), int code = 200);

        // A redirect: the status (302 unless given; a 3xx) and Location as given
        SGCL_API void redirect(const string& location, int code = status::found);

        // The connection taken over (a WebSocket, a protocol of the
        // program's): the connection and a reader of what is left of it
        // (the bytes the server had read past this request first). The
        // server sends nothing more on it and does not close it. Only
        // before the head has gone: io::errc::closed after.
        SGCL_API expected<pair<net::connection, io::reader>, io::error> hijack() noexcept;

        // The fields sent after the body, its trailer section (RFC 9110
        // §6.5): set any time before the response ends. On HTTP/1.1 they
        // need a chunked body, so a response with trailers is chunked to a
        // client of HTTP/1.1 (one of HTTP/1.0, or a length the handler set
        // before a flush, gets none); on HTTP/2 they are the stream's last
        // HEADERS. The names known when the head goes are announced in a
        // Trailer field, unless the handler set one. A field that frames or
        // routes a message (Content-Length, Transfer-Encoding, Host,
        // Trailer, the connection's, Content-Type, Set-Cookie...) or is not
        // fit to be written is left out
        SGCL_API http::headers& trailers() const noexcept;

        // An informational response sent now, before the head: 103 Early
        // Hints with its Link fields, or any 1xx but 101 (a switch of
        // protocols is hijack()'s) and 100 (the server's own, when the
        // handler reads a body that expects it); invalid_argument for
        // another code. A client of HTTP/1.0 gets none (RFC 9110 §15.2):
        // success, nothing sent. After the head has gone (or the response
        // ended, or was hijacked): io::errc::closed; fields not fit to be
        // written: std::errc::invalid_argument, nothing sent. A handler is a
        // task and writes `co_await w.async_send_informational(103, f)`
        SGCL_API expected<void, io::error> send_informational(int code, const http::headers& fields = {}) const;

        SGCL_API async::task<expected<void, io::error>> async_send_informational(int code, const http::headers& fields = {}) const;

        // Whether the head has gone (a flush was made)
        SGCL_API bool header_sent() const noexcept;

    private:
        friend struct detail::WriterAccess;

        // The bytes into the body where they lie, copied (write's body):
        // the form of the text arguments, which have no owner (DESIGN 827)
        SGCL_API expected<size_t, io::error> _write(span<const byte> data) const noexcept;

        SGCL_INLINE_HOT explicit response_writer(const tracked_ptr<detail::WriterImpl>& impl) noexcept
        : _impl(impl) {
        }

        tracked_ptr<detail::WriterImpl> _impl;

        // A status the handler may set (set_status, json, html): 200 to 999,
        // a mistake of the program otherwise
        SGCL_INLINE_HOT static void _check_status(int code) {
            if (code < 200 || code > 999) {
                throw invalid_argument("http::response_writer: a status is 200 to 999");
            }
        }

        SGCL_INLINE_HOT static void _check_informational(int code) {
            if (code < 102 || code > 199) {
                throw invalid_argument("http::response_writer: an informational status is 102 to 199");
            }
        }

        SGCL_API static async::task<expected<void, io::error>> _co_flush(tracked_ptr<detail::WriterImpl> impl) noexcept;
    };

    namespace detail {
        struct WriterAccess {
            SGCL_INLINE_HOT static response_writer make(const tracked_ptr<WriterImpl>& impl) noexcept {
                return response_writer(impl);
            }

            SGCL_INLINE_HOT static const tracked_ptr<WriterImpl>& impl(const response_writer& w) noexcept {
                return w._impl;
            }

            // json(): a body not yet begun dropped, the content type JSON's
            SGCL_API static void json_head(const response_writer& w);

            // What a write would refuse with, as write checks it: closed after
            // the response has ended, else the writer's first error; nothing
            // while the writer takes writes. json() and html() ask it first,
            // before the value's text or the page is made
            SGCL_API static expected<void, io::error> held_error(const response_writer& w) noexcept;

            // The response broken off (a reverse proxy's backend failed
            // after the head went): no end is sent, the connection (HTTP/1.1)
            // ends, the stream (HTTP/2) is reset
            SGCL_API static void abort(const response_writer& w) noexcept;

            // async_flush begun without a frame (WriterImpl::flush_start),
            // with its checks: the result in `now`, or the task of the rest
            SGCL_API static optional<async::task<expected<void, io::error>>> flush_start(const response_writer& w, expected<void, io::error>& now);

            // The connection taken over as hijack() takes it, the bytes the
            // server had read past the request moved into rest (a
            // WebSocket's first frames), so that the taker reads the
            // connection itself
            SGCL_API static expected<net::connection, io::error> take_over(const response_writer& w, std::string& rest) noexcept;
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::response_writer) == 8);
    static_assert(alignof(sgcl::net::http::response_writer) == 8);
}
#endif
// ABI layout end
