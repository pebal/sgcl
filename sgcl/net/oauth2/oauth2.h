//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/response.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/json.h>
#include <sgcl/time/datetime.h>
#include <sgcl/core/family.h>

#include <chrono>
#include <cstdint>
#include <utility>

// An OAuth 2.0 client (RFC 6749, 6750) of an authorization server: the
// authorization code grant with PKCE (RFC 7636), the client credentials
// grant, the device authorization grant (RFC 8628), refresh, revocation
// (RFC 7009) and introspection (RFC 7662); a token source that refreshes by
// itself, and an http::client that sends its tokens. Its own namespace,
// sgcl::net::oauth2, as net::acme's.
namespace sgcl::inline v1::net::oauth2 {
    // An error of the protocol (RFC 6749 §5.2): the server's code
    // ("invalid_grant", "authorization_pending", ...), its description and
    // uri, the HTTP status; or a failure of the exchange itself (the
    // connection, a response that is not one of OAuth), then in transport()
    class SGCL_TYPE_VISIBLE error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        error() noexcept = default;

        error(const string& code, const string& description, const string& uri = {}, int status = 0) noexcept
        : _code(code), _description(description), _uri(uri), _status(status) {
        }

        explicit error(const io::error& transport) noexcept
        : _transport(transport) {
        }

        SGCL_INLINE_HOT string code() const noexcept {
            return _code;
        }

        SGCL_INLINE_HOT string description() const noexcept {
            return _description;
        }

        SGCL_INLINE_HOT string uri() const noexcept {
            return _uri;
        }

        SGCL_INLINE_HOT int status() const noexcept {
            return _status;
        }

        SGCL_INLINE_HOT optional<io::error> transport() const noexcept {
            return _transport;
        }

        // "invalid_grant: the code expired", or the transport's message
        SGCL_API string message() const noexcept;

    private:
        string _code;
        string _description;
        string _uri;
        int _status = 0;
        optional<io::error> _transport;
    };

    // A token of the token endpoint (RFC 6749 §5.1): the access token, its
    // type, a refresh token, the scope granted, OpenID Connect's ID token,
    // when it expires (now + expires_in when it was received), and the
    // response without its two secrets for the server's own fields. The
    // access and refresh tokens are secrets (crypto::secret_text, DESIGN
    // 773): read where they are used through as_string_view(), set from a
    // literal or by name, crypto::secret_text(s); a copy of the token copies
    // them with it, each copy its own zeroed storage; a token replaced
    // (a refresh) zeroes the old one. The ID token is a signed claims
    // document, not a credential: a string, also in raw
    struct token {
        crypto::secret_text access_token;
        string token_type = "Bearer";
        crypto::secret_text refresh_token;
        string scope;
        string id_token;
        optional<time::datetime> expiry;
        encoding::json raw;                  // the response without "access_token" and "refresh_token"

        // An access token not expired, with 10 seconds of margin (a token
        // that dies on its way is no use): x/oauth2's rule
        SGCL_API bool valid() const noexcept;
    };

    // PKCE (RFC 7636): a verifier of 43 characters (256 random bits,
    // base64url) and its S256 challenge. The verifier is a secret (§4.1,
    // §7.1; crypto::secret_text, DESIGN 1608): read where it is used through
    // as_string_view(); a copy of the struct copies it into storage of its
    // own, zeroed when that copy goes
    struct pkce {
        crypto::secret_text verifier;
        string challenge;

        SGCL_API static pkce generate();
    };

    // RFC 8628 §3.2: what the device shows its user, and what it polls
    // with. The device code is the credential the device polls with (§5.3):
    // a crypto::secret_text (DESIGN 1608), read out of the answer straight
    // into it, read where it is used through as_string_view(); a copy of
    // the struct copies it into storage of its own
    struct device_authorization {
        crypto::secret_text device_code;
        string user_code;
        string verification_uri;
        string verification_uri_complete;
        time::datetime expiry;
        duration interval = std::chrono::seconds(5);
    };

    // RFC 7662 §2.2: what the server says of a token
    struct introspection {
        bool active = false;
        string scope;
        string client_id;
        string username;
        string token_type;
        string subject;
        string issuer;
        vector<string> audience;
        optional<time::datetime> expiry;
        optional<time::datetime> issued_at;
        optional<time::datetime> not_before;
        encoding::json raw;
    };

    // How the client proves itself to the token endpoint (RFC 6749 §2.3.1)
    enum class client_auth : uint8_t {
        basic,   // client_secret_basic: Authorization: Basic of the id and the secret (form-urlencoded first), the default
        post,    // client_secret_post: client_id and client_secret in the form
        none,    // a public client: client_id in the form alone
    };

    // The endpoints of an authorization server (RFC 8414's names)
    struct endpoints {
        string authorization;
        string token;   // rules-lint: ok the token endpoint, a URL
        string device_authorization;
        string revocation;
        string introspection;
    };

    class token_source;
    class config;

    namespace detail {
        using namespace sgcl::net::http::detail;

        // A value as application/x-www-form-urlencoded writes it
        SGCL_API string form_escape(const string& v);

        // A form urlencoded (application/x-www-form-urlencoded)
        SGCL_API string form_of(const vector<pair<string, string>>& fields);

        SGCL_API optional<time::datetime> seconds_from_now(const encoding::json& v) noexcept;

        SGCL_API optional<time::datetime> unix_time(const encoding::json& v) noexcept;

        // A response of the server read: a 2xx's JSON object, or its error
        // (RFC 6749 §5.2: a JSON object with "error"; anything else an error
        // of the transport, net::errc::malformed_response or the status)
        SGCL_API async::task<expected<encoding::json, error>> read_json(http::response res, bool empty_ok) noexcept;

    }

    // A client of an authorization server (x/oauth2's Config): a value, its
    // fields set by name. The secret is a crypto::secret_text (DESIGN 773):
    // a literal sets it, a string by name, crypto::secret_text(s); a copy of
    // the config copies it with itself; it is read where a request is made
    // (the form or the Basic header) and kept, with the config, by a
    // token_source until its close() (or, for a source never closed, until
    // its state dies)
    class config {
    public:
        string client_id;
        crypto::secret_text client_secret;
        oauth2::endpoints endpoints;
        string redirect_url;
        vector<string> scopes;
        oauth2::client_auth auth = client_auth::basic;
        http::client http;                            // the client of the server's endpoints: its TLS, proxy, timeouts

        // The authorization request's URL (RFC 6749 §4.1.1): response_type
        // code, the client, the redirect, the scopes, the state, the PKCE
        // challenge (S256), and the extra parameters (OpenID's nonce, a
        // prompt) after them
        SGCL_API string authorization_url(const string& state, const pkce& p, const vector<pair<string, string>>& extra = {}) const noexcept;

        // The code of the redirect exchanged for a token (§4.1.3), with the
        // PKCE verifier
        expected<token, error> exchange(const string& code, const pkce& p) const {
            return async_exchange(code, p).wait();
        }

        SGCL_API async::task<expected<token, error>> async_exchange(string code, pkce p) const noexcept;

        // The client's own token (§4.4)
        expected<token, error> client_credentials() const {
            return async_client_credentials().wait();
        }

        SGCL_API async::task<expected<token, error>> async_client_credentials() const noexcept;

        // The codes of the device flow (RFC 8628 §3.1)
        expected<device_authorization, error> device_authorize() const {
            return async_device_authorize().wait();
        }

        async::task<expected<device_authorization, error>> async_device_authorize() const noexcept {
            return _co_device(*this);
        }

        // The token of the device flow polled for (§3.4, §3.5): every
        // interval, five seconds more on slow_down, until the user approves
        // (the token), denies (access_denied), the codes expire
        // (expired_token), or the stop ends it (ECANCELED in transport())
        expected<token, error> device_token(const device_authorization& d, const async::stop_token& stop = {}) const {
            return async_device_token(d, stop).wait();
        }

        async::task<expected<token, error>> async_device_token(device_authorization d, async::stop_token stop = {}) const noexcept {
            return _co_device_token(*this, std::move(d), std::move(stop));
        }

        // A new access token of a refresh token (§6); the refresh token kept
        // when the server sends no new one
        expected<token, error> refresh(const token& t) const {
            return async_refresh(t).wait();
        }

        async::task<expected<token, error>> async_refresh(token t) const noexcept {
            return _co_refresh(*this, std::move(t));
        }

        // A token revoked (RFC 7009 §2.1); the hint is "access_token" or
        // "refresh_token". The token is read where it lies (a literal, a
        // token's as_string_view()) and copied into a secret_text for the
        // request, which the coroutine form takes by value
        expected<void, error> revoke(string_view tok, const string& hint = {}) const {
            return async_revoke(crypto::secret_text(tok), hint).wait();
        }

        async::task<expected<void, error>> async_revoke(crypto::secret_text tok, string hint = {}) const noexcept {
            return _co_revoke(*this, std::move(tok), std::move(hint));
        }

        // What the server says of a token (RFC 7662); the token as revoke takes it
        expected<introspection, error> introspect(string_view tok) const {
            return async_introspect(crypto::secret_text(tok)).wait();
        }

        async::task<expected<introspection, error>> async_introspect(crypto::secret_text tok) const noexcept {
            return _co_introspect(*this, std::move(tok));
        }

        // A source of valid tokens from a token (refreshed by its refresh
        // token), or of the client's credentials (a new one when it expires)
        SGCL_API token_source source(const token& t) const;
        SGCL_API token_source source() const;

    private:
        SGCL_API static async::task<expected<token, error>> _co_token(config c, vector<pair<string, string>> fields) noexcept;

        SGCL_API static async::task<expected<token, error>> _co_refresh(config c, token t) noexcept;

        SGCL_API static async::task<expected<device_authorization, error>> _co_device(config c) noexcept;

        SGCL_API static async::task<expected<token, error>> _co_device_token(config c, device_authorization d, async::stop_token stop) noexcept;

        SGCL_API static async::task<expected<void, error>> _co_revoke(config c, crypto::secret_text tok, string hint) noexcept;

        SGCL_API static async::task<expected<introspection, error>> _co_introspect(config c, crypto::secret_text tok) noexcept;
    };

    namespace detail {
        // What a token source keeps: the config, the token, a lock that lets
        // one refresh run at a time
        struct SourceState;   // src/net/oauth2/oauth2_state.h (the library's alone)
    }

    // Valid tokens, refreshed when they expire, however many tasks ask at
    // once (one refresh at a time; the others wait for it and take its
    // token). A handle of one word: copies share the token
    class token_source {
    public:
        // The token now: the one held while it is valid, a refreshed one
        // when not (the refresh token, or a new client_credentials token)
        expected<oauth2::token, error> token() const {
            return async_token().wait();
        }

        async::task<expected<oauth2::token, error>> async_token() const noexcept {
            return _co_token(_s, false);
        }

        // The token refreshed now, whatever its expiry (a resource server
        // that answered invalid_token); the token held stays when the
        // refresh fails
        // `refresh(...)` on this thread, `co_await async_refresh(...)` in a task
        expected<oauth2::token, error> refresh() const {
            return async_refresh().wait();
        }

        async::task<expected<oauth2::token, error>> async_refresh() const noexcept {
            return _co_token(_s, true);
        }

        // An http::client that sends Authorization: Bearer of the source's
        // token with every request (refreshed when it expires) and answers a
        // 401 with error="invalid_token" by refreshing it and sending the
        // request again, once (x/oauth2's Config.Client). A copy of the
        // config's client, or of the one given (its settings, its pool)
        SGCL_API http::client client() const;

        SGCL_API http::client client(const http::client& base) const;

        // The source's work ended, for every copy: the config's client
        // secret, its client's credentials and the tokens zeroed (at once,
        // or by the refresh copying them beside this); a token asked for
        // after it, and every request of a client() made from the source,
        // answers io::errc::closed (the error's transport()). The config's
        // HTTP client is the program's: its idle connections closed. A
        // second close() does nothing more
        SGCL_API void close() const noexcept;

    private:
        friend class config;

        explicit token_source(tracked_ptr<detail::SourceState> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_API static async::task<expected<oauth2::token, error>> _co_token(tracked_ptr<detail::SourceState> s, bool force) noexcept;

        tracked_ptr<detail::SourceState> _s;
    };






}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::oauth2::error) == 72);
    static_assert(alignof(sgcl::net::oauth2::error) == 8);
    static_assert(sizeof(sgcl::net::oauth2::token) == 248);
    static_assert(alignof(sgcl::net::oauth2::token) == 8);
    static_assert(sizeof(sgcl::net::oauth2::pkce) == 96);
    static_assert(alignof(sgcl::net::oauth2::pkce) == 8);
    static_assert(sizeof(sgcl::net::oauth2::device_authorization) == 136);
    static_assert(alignof(sgcl::net::oauth2::device_authorization) == 8);
    static_assert(sizeof(sgcl::net::oauth2::introspection) == 176);
    static_assert(alignof(sgcl::net::oauth2::introspection) == 8);
    static_assert(sizeof(sgcl::net::oauth2::endpoints) == 40);
    static_assert(alignof(sgcl::net::oauth2::endpoints) == 8);
    static_assert(sizeof(sgcl::net::oauth2::config) == 1040);
    static_assert(alignof(sgcl::net::oauth2::config) == 8);
    static_assert(sizeof(sgcl::net::oauth2::token_source) == 8);
    static_assert(alignof(sgcl::net::oauth2::token_source) == 8);
}
#endif
// ABI layout end
