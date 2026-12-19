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
#include <sgcl/net/oidc/oidc.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/oauth2/oauth2.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/json.h>
#include <sgcl/time/datetime.h>

#include <chrono>
#include <string>
#include <string_view>

// The resource server's side of OAuth 2.0: a middleware that lets in the
// requests whose bearer token (RFC 6750) is an access token of the
// authorization server for this resource — a JWT access token (RFC 9068)
// verified with the keys of the provider's JWKS (OIDC discovery), or any
// token asked about by introspection (RFC 7662) — with the scopes the
// route needs. The token's claims are the request's: access_token_of(r).
namespace sgcl::inline v1::net::oidc {
    // An access token a request came with, as the middleware took it
    // (RFC 9068 §2.2, RFC 7662 §2.2)
    struct access_token {
        string subject;                       // sub: the user, or the client for a token of its own
        string client_id;                     // the client the token was issued to
        string issuer;                        // iss
        vector<string> audience;              // aud
        vector<string> scopes;                // scope, split at its spaces
        optional<time::datetime> expiry;      // exp
        encoding::json claims;                // every claim (introspection: its whole answer)
    };

    namespace detail {
        inline constexpr char AccessTokenKey = 0;   // the request's access_token, attached by bearer_auth

        struct BearerState;   // src/net/oidc/bearer_auth_state.h (the library's alone)

        SGCL_API vector<string> split_scopes(std::string_view s);

        // A quoted-string of an auth-param (RFC 9110 §11.2): a backslash
        // before a quote and a backslash; a control character a space
        SGCL_API void put_quoted(std::string& out, std::string_view v);

        // The answer of RFC 6750 §3: 401 with the challenge (and the error
        // for a token that was there), 403 for a scope missing
        SGCL_API void bearer_refuse(const BearerState& s, http::response_writer& w, const char* error, std::string_view description);

        SGCL_API bool has_scopes(const BearerState& s, const access_token& t) noexcept;

        // A JWT access token of RFC 9068 §4: typ at+jwt, the issuer's
        // signature, the resource in aud, exp in the future; the token, the
        // request's text, carried as a secret (zeroed with the frame)
        SGCL_API async::task<expected<access_token, string>> verify_jwt(tracked_ptr<BearerState> s, crypto::secret_text raw) noexcept;

        // A token asked about by introspection (RFC 7662): active, the
        // resource in aud when the answer names one; an active answer kept
        // for the cache's time (never past its exp)
        SGCL_API async::task<expected<access_token, string>> introspect(tracked_ptr<BearerState> s, crypto::secret_text raw) noexcept;

        SGCL_API async::task<> bearer_serve(tracked_ptr<BearerState> s, http::request r, http::response_writer w, Step next);
    }

    // Bearer tokens checked for a resource server (RFC 6750), a middleware:
    // a request whose Authorization: Bearer is an access token for this
    // resource, with every scope `scopes` names, goes on — the token's
    // subject its authenticated_user(), its claims access_token_of(r) —
    // any other is 401 with WWW-Authenticate: Bearer (error="invalid_token"
    // for a token refused), or 403 error="insufficient_scope".
    //
    //     auto p = net::oidc::provider::discover("https://login.example.com");
    //     srv.use(net::oidc::bearer_auth(*p, {.audience = "https://api.example.com", .scopes = {"orders:read"}}));
    //
    // A handle of one word: copies share the settings and the cache
    class bearer_auth {
    public:
        struct options {
            string audience;                                // the resource's identifier: aud must hold it (RFC 9068 §4); required for a JWT (invalid_argument without)
            vector<string> scopes;                          // each needed in the token's scope; empty: none
            duration leeway = std::chrono::minutes(1);      // the clocks' skew allowed for exp, nbf and iat
            bool require_jwt_type = true;                   // a JWT's typ must be at+jwt (RFC 9068 §2.1)
            string realm;                                   // the challenge's realm; empty: none
            duration introspection_cache = duration::zero();   // introspection: an active answer kept this long (never past its exp); zero: none
        };

        // JWT access tokens of the provider (its issuer, the keys of its
        // JWKS, fetched again when a token names a key it lacks)
        SGCL_API bearer_auth(const provider& p, const options& o);

        // JWT access tokens of an issuer signed by keys of the program's;
        // invalid_argument for an empty issuer
        SGCL_API bearer_auth(const crypto::jose::jwk_set& keys, const string& issuer, const options& o);

        // Any token asked about at the authorization server's introspection
        // endpoint (RFC 7662), the resource server authenticated by the
        // config's client credentials
        SGCL_API bearer_auth(const oauth2::config& introspection, const options& o);

        // The middleware's work ended, for every copy: the introspection
        // config's client secret and its client's credentials zeroed, the
        // cache emptied and its key zeroed, every request after it refused
        // with 401 error="invalid_token"; a request being checked finishes.
        // The provider and the HTTP client are the program's: the client's
        // idle connections closed, nothing else of either. A second close()
        // does nothing more
        SGCL_API void close() const noexcept;

        // The middleware around one handler: `srv.route("/api/", auth.wrap(api))`
        SGCL_INLINE_HOT http::handler wrap(const http::handler& next) const {
            return http::detail::HandlerAccess::make(_wrap(http::detail::HandlerAccess::step(next)));
        }

    private:
        friend struct http::detail::MiddlewareAccess;

        // A JWT without its audience checked would be any token of the
        // issuer's, for any resource (RFC 9068 §4: aud MUST be validated)
        SGCL_API static void _require_audience(const options& o);

        // A JWT of any issuer would be taken without one: jwt::verify checks
        // iss only when it is given (RFC 9068 §4: iss MUST match)
        SGCL_API static void _require_issuer(const string& issuer);

        SGCL_API static tracked_ptr<detail::BearerState> _state(const options& o);

        SGCL_API http::detail::Step _wrap(http::detail::Step next) const;

        tracked_ptr<detail::BearerState> _s;
    };

    // The access token bearer_auth took for the request; nullopt for a
    // request it did not let in
    SGCL_API optional<access_token> access_token_of(const http::request& r) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::oidc::access_token) == 120);
    static_assert(alignof(sgcl::net::oidc::access_token) == 8);
    static_assert(sizeof(sgcl::net::oidc::bearer_auth) == 8);
    static_assert(alignof(sgcl::net::oidc::bearer_auth) == 8);
    static_assert(sizeof(sgcl::net::oidc::bearer_auth::options) == 64);
    static_assert(alignof(sgcl::net::oidc::bearer_auth::options) == 8);
}
#endif
// ABI layout end
