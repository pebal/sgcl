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
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

// A strict Content Security Policy by nonce (CSP Level 3 §6.7.2.3,
// Google's and OWASP's strict-CSP recipe): a fresh nonce per request, the
// policy's header, and the nonce on every <script> and <style> of the
// templates a handler renders through response_writer::html.
namespace sgcl::inline v1::net::http {
    // The policy and how it is sent
    struct csp_options {
        // {nonce} is replaced by the request's nonce, wherever it stands.
        // The default is the strict CSP of Google's recipe: 'strict-dynamic'
        // lets the scripts a nonced script loads run; https: and
        // 'unsafe-inline' are what a browser before CSP 3 falls back to (one
        // of CSP 3 ignores them beside a nonce and 'strict-dynamic')
        string policy = "script-src 'nonce-{nonce}' 'strict-dynamic' https: 'unsafe-inline'; object-src 'none'; base-uri 'none'";
        bool report_only = false;   // Content-Security-Policy-Report-Only: the browser reports, blocks nothing
        string report_to;           // "; report-to <name>" added (a Reporting-Endpoints name of the program's); empty: none
    };

    namespace detail {
        struct CspState;   // src/net/http/csp.cpp (the library's alone)
    }

    // The middleware: each request a nonce of 128 random bits (crypto's
    // generator, base64: 24 characters), the policy's header with it set
    // before the handler runs (a handler that sets one wins), the nonce
    // kept for the request — request::csp_nonce() for HTML written by hand,
    // and response_writer::html writes it into the template's own <script>
    // and <style> tags (html_render_options::nonce): nothing for the
    // handler to do. A tag the data writes never gets it
    //
    //     srv.use(net::http::csp());
    //
    // With security_headers in use, its content_security_policy is left
    // empty: a browser enforces both policies of two headers, so the
    // stricter one wins for each directive (a CSP already on the response
    // when the middleware runs is reported once through slog). A handle of
    // one word: copies share the settings
    class csp {
    public:
        SGCL_API explicit csp(const csp_options& o = {});

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

        // The same settings: copies of one handle (DESIGN 1002)
        SGCL_INLINE_HOT friend bool operator==(const csp& a, const csp& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT csp(sgcl::detail::FromWord, const tracked_ptr<detail::CspState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::CspState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::CspState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::CspState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::csp_options) == 24);
    static_assert(alignof(sgcl::net::http::csp_options) == 8);
    static_assert(sizeof(sgcl::net::http::csp) == 8);
    static_assert(alignof(sgcl::net::http::csp) == 8);
}
#endif
// ABI layout end
