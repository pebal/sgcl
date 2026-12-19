//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/session.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>

#include <cstdint>
#include <string_view>

// Cross-site request forgery refused (net::http::csrf, a middleware):
// unsafe requests from another origin, by the Fetch metadata a browser
// sends (Sec-Fetch-Site) or else its Origin against the Host, as Go's
// http.CrossOriginProtection; and, when asked, a token a form or a script
// sends back, kept in the session (the synchronizer token) or in a signed
// cookie (the double-submit cookie), as OWASP's cheat sheet describes them.
namespace sgcl::inline v1::net::http {
    namespace detail {
        struct CsrfState;   // src/net/http/csrf_state.h (the library's alone)

        // What a request's csrf keeps for csrf::token: the middleware's
        // state, the session (synchronizer), the writer (a new cookie of
        // double_submit) and the token once made
        struct CsrfRequest {
            tracked_ptr<CsrfState> st;
            tracked_ptr<SessionState> session;
            tracked_ptr<WriterImpl> writer;
            string cookie_token;               // the request's cookie, when its signature held
            string token;
        };

        inline constexpr char CsrfKey = 0;
        inline constexpr std::string_view CsrfSessionKey = "_csrf";

        SGCL_INLINE_HOT bool safe_method(std::string_view m) noexcept {
            return m == "GET" || m == "HEAD" || m == "OPTIONS";
        }

        // Go's CrossOriginProtection.Check: Sec-Fetch-Site same-origin or
        // none passes; another value only for a trusted Origin; without it,
        // no Origin passes (not a browser, or one older than 2020), an
        // Origin trusted or of the request's Host passes, any other not.
        // An empty Sec-Fetch-Site is taken as none sent (Go's Header.Get
        // gives "" for both): a proxy that blanks it leaves the Origin
        // check
        SGCL_API bool same_origin(const CsrfState& st, const RequestImpl& req);

        // A token of 256 random bits, base64url without padding
        SGCL_API string csrf_random();

        // double_submit's cookie value: the random part and its HMAC-SHA256
        // under the key, "random.mac", as OWASP's signed double-submit
        SGCL_API string csrf_signed(const CsrfState& st, const string& random);

        // Whether a cookie value is one of ours: its mac compared in
        // constant time with the one made of its random part
        SGCL_API bool csrf_signature_holds(const CsrfState& st, std::string_view value);

        SGCL_INLINE_HOT bool csrf_equal(std::string_view a, std::string_view b) noexcept {
            return !a.empty() && crypto::constant_time::equal(span<const byte>(reinterpret_cast<const byte*>(a.data()), a.size()),
                                                              span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size()));
        }

        SGCL_API void csrf_deny(const CsrfState& st, request& r, response_writer& w);

        // The token an unsafe request must carry: the session's, or the
        // signed cookie's; "" when it has none (and then it is refused)
        SGCL_API string csrf_expected(const CsrfRequest& cr);

        // The token in a urlencoded form's field, the body read for it (and
        // kept for form()), then the handler or the refusal
        SGCL_API async::task<> csrf_by_form(tracked_ptr<CsrfState> st, Step next, request r, response_writer w, string expected);
    }

    // Cross-site request forgery refused, a middleware (server::use): an
    // unsafe request (not GET, HEAD or OPTIONS) from another origin is
    // answered 403 — by Sec-Fetch-Site, which every browser sends since
    // 2023, or else by its Origin against the Host, as Go's
    // http.CrossOriginProtection; a request with neither passes (not a
    // browser). With tokens, an unsafe request must also send back the token
    // csrf::token gave its page, in a field or a form's field: kept in the
    // session (synchronizer; a sessions middleware before this one) or in a
    // signed cookie (double_submit). Tokens compared in constant time.
    // A handle of one word: copies share the settings and the key, which
    // close() zeroes for all of them
    class csrf {
    public:
        enum class tokens : uint8_t {
            none,            // the origin check alone
            synchronizer,    // a token of the session's, sent back
            double_submit,   // a token of a signed cookie, sent back
        };

        struct options {
            tokens kind = tokens::none;
            vector<string> trusted_origins;            // cross-origin requests let through ("https://app.example")
            string header = "X-CSRF-Token";            // the field a script sends the token in
            string field = "csrf_token";               // the form field (application/x-www-form-urlencoded: the body read for it, form() gives it after)
            // double_submit's cookie: Secure, HttpOnly, SameSite=Lax, Path=/.
            // The __Host- prefix is what keeps a sibling subdomain from
            // setting a cookie and token pair of its own (the token is not
            // bound to a session): a name without it gives that up
            string cookie = "__Host-csrf";
            function<void(const request&, response_writer&)> deny;   // a refused request's answer; 403 Forbidden by default
        };

        // The origin check alone
        csrf()
        : csrf(options()) {
        }

        // double_submit's cookies signed under a key drawn now: they do not
        // outlive the process (the constructor with a key for several
        // processes behind one name)
        explicit csrf(const options& o)
        : csrf(crypto::random::secret(32), o) {
        }

        // double_submit's cookies signed under the key given (HMAC-SHA256;
        // 32 bytes or more advised)
        SGCL_API csrf(const crypto::secret_bytes& key, const options& o);

        // The token of the request, to put in its page's form (a hidden
        // field named as the options' field) or meta tag: the session's
        // (made and kept in it the first time) or the signed cookie's (a new
        // cookie set when the request had none, while the head has not
        // gone); "" with no tokens, or when no csrf middleware ran
        SGCL_API static string token(const request& req);   // rules-lint: ok the CSRF token of a response, bound to the session, not a credential

        // The end of the middleware's work (RULES 3.17): its key zeroed and
        // freed at once, or by the last check running on another thread
        // when it ends, for this handle and every copy (the servers it
        // wraps); a second call does nothing. Then it fails closed: every
        // unsafe request is refused as a failed check is (the deny option,
        // or 403), whatever the kind of tokens; a safe one passes, and
        // token() answers ""
        SGCL_API void close() noexcept;

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        tracked_ptr<detail::CsrfState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::csrf) == 8);
    static_assert(alignof(sgcl::net::http::csrf) == 8);
    static_assert(sizeof(sgcl::net::http::csrf::options) == 88);
    static_assert(alignof(sgcl::net::http::csrf::options) == 8);
}
#endif
// ABI layout end
