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
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <chrono>
#include <cstdint>

// Live reload for development: a page reloads itself when a file it was
// made from changes (browser-sync's, Vite's), without a tool beside the
// program. Never for production.
namespace sgcl::inline v1::net::http {
    struct live_reload_options {
        vector<string> watch = {string("templates"), string("static")};   // directories of the disk watched (io::watch, recursive); one not there is left out
        string endpoint = "/__sgcl/live";                                  // the event stream's path
        duration coalesce = std::chrono::milliseconds(100);                // the changes within it sent as one; on macOS a kqueue note's wake without a path
                                                                           // waits up to 1 s past it for FSEvents' records, then decides (DESIGN 1051)
    };

    namespace detail {
        struct LiveReloadState;   // src/net/http/live_reload.cpp (the library's alone)
    }

    // The middleware. Every HTML response of at most 4 MiB written whole
    // (not flushed, not encoded already: put compression outside it) gets a
    // script of ~350 bytes before its last </body> (at its end when there is
    // none), with the request's CSP nonce when csp() runs before it; its
    // Content-Length and ETag go (the bytes changed). The script listens to
    // the endpoint's events (server-sent) and reloads the page on a change,
    // or, when only .css files changed, gives each stylesheet link a new
    // ?v= so it loads again. At most 64 event streams at once (more: 503),
    // each sent a comment every 15 s, which ends one whose browser left. A
    // request over an address that is not the loopback's logs a warning
    // once: what serves files to a network is no development server
    //
    //     if (dev) srv.use(net::http::live_reload());
    //
    // A handle of one word: copies share the watches, which end at close(),
    // or when the last copy goes
    class live_reload {
    public:
        SGCL_API explicit live_reload(const live_reload_options& o = {});

        // The changes sent so far
        SGCL_API uint64_t changes() const noexcept;

        // The watches ended (their descriptors given back as their tasks
        // see the stop, at once on a free worker) and the open event
        // streams with them; the middleware passes every later request on
        // untouched (no script, the endpoint to the next handler). Again:
        // nothing (DESIGN 1002)
        SGCL_API void close() const;

        // The same watches: copies of one handle
        SGCL_INLINE_HOT friend bool operator==(const live_reload& a, const live_reload& b) noexcept {
            return a._s == b._s;
        }

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT live_reload(sgcl::detail::FromWord, const tracked_ptr<detail::LiveReloadState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::LiveReloadState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LiveReloadState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::LiveReloadState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::live_reload_options) == 40);
    static_assert(alignof(sgcl::net::http::live_reload_options) == 8);
    static_assert(sizeof(sgcl::net::http::live_reload) == 8);
    static_assert(alignof(sgcl::net::http::live_reload) == 8);
}
#endif
// ABI layout end
