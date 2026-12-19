//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/net/http/server.h>
#include <sgcl/compress/brotli.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cstddef>

// Response compression of a server (net::http::compression, a middleware):
// the coding a client accepts (Accept-Encoding with q-values, RFC 9110
// §12.5.3) applied to the body of a response whose type is compressible,
// as the head is made, and to what follows a flush as it goes.
namespace sgcl::inline v1::net::http {
    namespace detail {

        struct CompressionState;   // src/net/http/compression_state.h (the library's alone)
    }

    // Response compression, a middleware (server::use): the coding the
    // client accepts by Accept-Encoding — zstd (RFC 8878, a window of 8 MB at
    // most as RFC 9659 asks), br (RFC 7932), gzip or deflate (zlib's framing,
    // as RFC 9110 names it) — in the server's order among those it takes with q above 0, applied to a
    // response whose Content-Type is in the list and whose body is at least
    // min_size; a response that flushes is compressed as it goes, each flush
    // a sync flush the client decodes at once. Vary: Accept-Encoding on every
    // response that could have been compressed (once: not when the response
    // names it already); Content-Length, Accept-Ranges
    // and a strong ETag's strength go with the identity. Not compressed: HEAD,
    // a status without a body, a 206, a response with a Content-Encoding of
    // the handler's. A compressed body's length tells something of its
    // contents (BREACH): a response over TLS that holds a secret (a CSRF
    // token) and text an attacker chose (a reflected parameter) can give the
    // secret away. Such pages are kept out of the middleware (its routes
    // served without it, or their type left out of `types`)
    //
    //     srv.use(net::http::compression());
    //
    // A handle of one word: copies share the settings
    class compression {
    public:
        struct options {
            vector<string> encodings = {string("zstd"), string("br"), string("gzip"), string("deflate")};   // the server's order
            compress::level gzip_level;                // gzip's and deflate's level: compress's default (6) unless set; 1 fastest, 9 smallest
            compress::brotli::level brotli_level = 4;  // br's quality: 4, a live response's (11 is for files compressed once)
            compress::zstd::level zstd_level = 3;      // zstd's level: 3, zstd's own default
            size_t min_size = 1024;                    // a whole body below it goes as it is
            vector<string> types = {string("text/"),          string("application/json"), string("application/javascript"),
                                    string("application/xml"), string("application/wasm"), string("image/svg+xml"),
                                    string("application/x-ndjson"), string("application/manifest+json")};   // a prefix ending in '/', or a type
        };

        // zstd, br, gzip, deflate in this order at their live levels, 1024
        // bytes and up, the compressible types
        compression()
        : compression(options()) {
        }

        SGCL_API explicit compression(const options& o);

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        tracked_ptr<detail::CompressionState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::compression) == 8);
    static_assert(alignof(sgcl::net::http::compression) == 8);
    static_assert(sizeof(sgcl::net::http::compression::options) == 72);
    static_assert(alignof(sgcl::net::http::compression::options) == 8);
}
#endif
// ABI layout end
