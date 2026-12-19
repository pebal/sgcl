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
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/net/http/cookie.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/url.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/message_body.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>

#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::encoding {
    class json;
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct ResponseImpl;   // src/net/http/response_state.h (the library's alone)

        // The decoded body as text(), bytes() and json() read it: bytes past
        // `most` are net::errc::body_too_large, counted as they come out of
        // the decoder, so that a small body that decodes large (a gzip bomb)
        // stops there and not when memory does (a refused managed
        // allocation ends the process)
        class BoundedRead final : public io::mixin::reader<BoundedRead> {
        public:
            using families = sgcl::families<io::family::reader>;

            SGCL_INLINE_HOT BoundedRead(io::reader from, uint64_t most) noexcept
            : _from(std::move(from)), _most(most) {
            }

            SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept;

        private:
            io::reader _from;
            uint64_t _most;
            uint64_t _read = 0;
        };

        struct ResponseAccess;
    }

    // A response as the client receives it. A handle of one word. The body
    // read to its end gives the connection back to the client's pool by
    // itself, with no close() (Go asks for both the end and Close); close()
    // is for a body left unread.
    //
    // A status of 4xx or 5xx is a response, not an error (as in Go): ok()
    // tells a 2xx.
    class response
    : public net::mixin::message_body<response> {
    public:
        using families = sgcl::families<net::family::message_body>;

        SGCL_API int status() const noexcept;

        // The protocol the response came over, as Go's resp.Proto:
        // "HTTP/1.1", "HTTP/1.0" or "HTTP/2.0"
        SGCL_API string proto() const noexcept;

        // 200 to 299
        SGCL_API bool ok() const noexcept;

        // A field of the head, "" when there is none
        SGCL_API string header(string_view name) const noexcept;

        SGCL_API const http::headers& headers() const noexcept;

        // Content-Length as the response gave it; nullopt for chunked, none,
        // and a body the client decoded (uncompressed())
        SGCL_API optional<uint64_t> content_length() const noexcept;

        // How the client's cache (client::cache) answered: none (no cache, or
        // a request it does not take), miss (stored now, or not storable),
        // hit (fresh, no request sent), revalidated (a 304 refreshed the
        // stored response), stale (served stale: stale-while-revalidate, or
        // stale-if-error when the server failed)
        enum class cache_status : uint8_t { none, miss, hit, revalidated, stale };

        SGCL_API cache_status from_cache() const noexcept;

        // The age of a response the cache served (RFC 9111 §4.2.3), its Age
        // field; nullopt for one from the network
        SGCL_API optional<duration> age() const noexcept;

        // Whether the client decoded the body by itself: it asked for a
        // coding (client::decompress) and the response came in it; its
        // Content-Encoding and Content-Length then removed (Go's
        // Response.Uncompressed)
        SGCL_API bool uncompressed() const noexcept;

        // The cookies of the Set-Cookie fields, in their order (Go's
        // Response.Cookies); a field that holds no cookie is passed over
        SGCL_API vector<http::cookie> cookies() const noexcept;

        // The URL the response came from: the last of the redirects
        SGCL_API net::url url() const noexcept;

        // The whole body as text; the connection goes back to the pool.
        // text() blocks the thread (never from a worker); in a task
        // `co_await res.async_text()`. text(), bytes() and json() read at
        // most the client's max_response_body_bytes (decoded): past it
        // net::errc::body_too_large, the connection closed (HTTP/2: the
        // stream reset); body() has no
        // limit (text and bytes: mixin::message_body)
        SGCL_API async::task<expected<string, io::error>> async_text() const noexcept;

        SGCL_API async::task<expected<vector<byte>, io::error>> async_bytes() const noexcept;

        // The whole body as a secret (RULES 3.17, DESIGN 1608): read into a
        // crypto::secret_text, its room grown by doubling into a new block
        // with the old one zeroed, at most the client's
        // max_response_body_bytes (past it net::errc::body_too_large, as
        // text()); the connection goes back to the pool. Only for a
        // response whose request was sent with set_secret_response, which
        // made the client keep no byte of the body behind it:
        // std::logic_error at the call for any other, the async form too,
        // before its task is made. A body in a coding the program asked for
        // itself comes as it came (the client decodes only what it asked
        // for, and with set_secret_response asks for none). secret_text()
        // blocks the thread (never from a worker); in a task `co_await
        // res.async_secret_text()`
        SGCL_API expected<crypto::secret_text, io::error> secret_text() const;

        SGCL_API async::task<expected<crypto::secret_text, io::error>> async_secret_text() const;

        // The body as JSON: a value, or a T through describe (defined in
        // download.h, which client.h and http.h bring in)
        SGCL_API expected<encoding::json, io::error> json() const;
        SGCL_API async::task<expected<encoding::json, io::error>> async_json() const noexcept;
        template<class T>
        expected<T, io::error> json() const;
        template<class T>
        async::task<expected<T, io::error>> async_json() const noexcept;

        // The body streamed into the file at path, through a temporary
        // beside path (made with O_EXCL) renamed over it at its end
        // (nothing half-written left): the bytes written
        SGCL_API expected<uint64_t, io::error> save(const string& path) const;
        SGCL_API async::task<expected<uint64_t, io::error>> async_save(string path) const noexcept;

        // The body as a stream (decoded, when uncompressed()); its end
        // gives the connection back
        SGCL_API io::reader body() const noexcept;

        // The trailers of a chunked body, once it has been read to its end
        SGCL_API http::headers trailers() const noexcept;

        // The body given up: the rest dropped when the buffer holds it
        // (the connection back to the pool), the connection closed when it
        // does not. Does not wait, and never throws: where giving up an
        // HTTP/2 body has to start the workers and the system refuses a
        // thread, its stream's reset is sent at their next start; an
        // HTTP/1.1 connection given back where the timers' thread cannot
        // start keeps its idle expiry for the thread's next start.
        SGCL_API void close() const noexcept;

    private:
        friend struct detail::ResponseAccess;

        SGCL_INLINE_HOT explicit response(const tracked_ptr<detail::ResponseImpl>& impl) noexcept
        : _impl(impl) {
        }

        tracked_ptr<detail::ResponseImpl> _impl;

        // A decoded body read whole under max_read; a read that stopped
        // part way (the limit, the decoder's error) leaves the connection
        // closed, its body not read to its end
        SGCL_API static io::reader _decoded(const tracked_ptr<detail::ResponseImpl>& impl) noexcept;

        SGCL_API static async::task<expected<vector<byte>, io::error>> _co_bytes(tracked_ptr<detail::ResponseImpl> impl) noexcept;

        SGCL_API static async::task<expected<string, io::error>> _co_text(tracked_ptr<detail::ResponseImpl> impl) noexcept;

        SGCL_API static async::task<expected<crypto::secret_text, io::error>> _co_secret_text(tracked_ptr<detail::ResponseImpl> impl) noexcept;

    };

    namespace detail {
        struct ResponseAccess {
            SGCL_INLINE_HOT static response make(const tracked_ptr<ResponseImpl>& impl) noexcept {
                return response(impl);
            }

            SGCL_INLINE_HOT static const tracked_ptr<ResponseImpl>& impl(const response& r) noexcept {
                return r._impl;
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::response) == 8);
    static_assert(alignof(sgcl::net::http::response) == 8);
}
#endif
// ABI layout end
