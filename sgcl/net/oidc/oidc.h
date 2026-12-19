//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/oauth2/oauth2.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/json.h>
#include <sgcl/time/datetime.h>

#include <chrono>
#include <concepts>
#include <string_view>
#include <utility>

// OpenID Connect on net::oauth2 (Core 1.0, Discovery 1.0): a provider found
// by its issuer, its keys (jwks_uri) fetched when first needed and again
// when a token names a key the set lacks; ID tokens verified with
// crypto::jose (the signature by the provider's keys, iss, aud and azp,
// exp, iat, nonce, Core §3.1.3.7); the userinfo endpoint. Go's
// coreos/go-oidc in shape. Its own namespace, sgcl::net::oidc.
namespace sgcl::inline v1::net::oidc {
    // An ID token verified (Core §2): the claims a client decides by, and
    // all of them
    struct id_token {
        string issuer;
        string subject;
        vector<string> audience;
        time::datetime expiry;
        time::datetime issued_at;
        string nonce;
        encoding::json claims;
    };

    // The state and the nonce of one authorization request: 128 random bits
    // each, base64url; the state ties the redirect to the session (CSRF),
    // the nonce the ID token to the request (replay)
    struct request_secrets {
        string state;
        string nonce;

        SGCL_API static request_secrets generate();
    };

    class provider;

    namespace detail {
        using namespace sgcl::net::http::detail;

        // A key set as it was fetched, never changed: a new fetch publishes a new one
        struct KeySet {
            crypto::jose::jwk_set set;
        };

        // What a provider keeps: its metadata, its keys and when they came
        struct ProviderState;   // src/net/oidc/oidc_state.h (the library's alone)

        inline oauth2::error invalid(std::string_view code, std::string_view description) {
            return oauth2::error(string(code), string(description));
        }

        // A GET of a JSON object (the discovery document, the key set, userinfo)
        SGCL_API async::task<expected<encoding::json, oauth2::error>> get_json(http::client c, http::request req) noexcept;

        struct ProviderAccess;
    }

    // An OpenID provider (Discovery 1.0): its metadata read from
    // issuer + "/.well-known/openid-configuration", the issuer it names held
    // to the one asked for (§4.3). A handle of one word: copies share the
    // metadata and the keys
    class provider {
    public:
        // How an ID token is checked
        struct verify_options {
            string client_id;                                   // the audience: aud must hold it
            string nonce;                                       // the request's nonce; "" not checked
            duration leeway = std::chrono::minutes(1);          // the clocks' skew allowed for exp and iat
        };

        // The client's part of a config by name, in the order of the
        // positional config(): the id and the secret (two opaque tokens of
        // the provider), the redirect, the scopes after "openid"
        struct config_fields {
            string client_id;
            crypto::secret_text client_secret;   // a literal, or crypto::secret_text(s) of a string; copied with the struct
            string redirect_url;
            vector<string> scopes;
        };

        // Through an HTTP client of the default settings, the provider's
        // own: close() closes it
        static expected<provider, oauth2::error> discover(const string& issuer) {
            return async_discover(issuer).wait();
        }

        // Through the program's HTTP client: its settings taken now, its
        // credentials among them; close() ends the provider's use of it, the
        // program's client staying open
        static expected<provider, oauth2::error> discover(const string& issuer, const http::client& c) {
            return async_discover(issuer, c).wait();
        }

        static async::task<expected<provider, oauth2::error>> async_discover(string issuer) noexcept {
            return _co_discover(std::move(issuer), http::client(), true);
        }

        static async::task<expected<provider, oauth2::error>> async_discover(string issuer, http::client c) noexcept {
            return _co_discover(std::move(issuer), std::move(c), false);
        }

        SGCL_API string issuer() const noexcept;

        // The whole discovery document, for the provider's own members
        SGCL_API encoding::json metadata() const noexcept;

        // The endpoints of the metadata, for an oauth2::config
        SGCL_API oauth2::endpoints endpoints() const noexcept;

        // An oauth2::config of the provider's endpoints with the client's id,
        // secret and redirect, the scope "openid" first. The secret is read
        // through the view (a literal, a string, a secret_text's
        // as_string_view()) and copied into the config's secret_text
        SGCL_API oauth2::config config(const string& client_id, string_view client_secret, const string& redirect_url,
                              const vector<string>& scopes = {}) const;

        // config() from a crypto::secret_text, copied into the config's own
        // (RULES 3.17's pair for a secret kept). A template of the one type,
        // so that a literal, a const char* and a string still take the view
        // form above: a plain const secret_text& beside string_view would
        // make config("id", "secret", url) ambiguous (DESIGN 773)
        template<std::same_as<crypto::secret_text> S>
        oauth2::config config(const string& client_id, const S& client_secret, const string& redirect_url, const vector<string>& scopes = {}) const {
            return config(client_id, client_secret.as_string_view(), redirect_url, scopes);
        }

        // config() with the client's fields named:
        // config({.client_id = …, .client_secret = …, .redirect_url = …})
        oauth2::config config(const config_fields& f) const {
            return config(f.client_id, f.client_secret.as_string_view(), f.redirect_url, f.scopes);
        }

        // An ID token checked (Core §3.1.3.7): its signature by a key of the
        // provider's set (fetched again, at most once a minute, when the token
        // names a kid the set lacks), iss the provider's, aud holding the
        // client (and azp the client when there are several audiences, or
        // when it is there), exp not past and iat present, the nonce the
        // request's
        [[nodiscard]] expected<id_token, oauth2::error> verify(const string& raw, const verify_options& o) const {
            return async_verify(raw, o).wait();
        }

        async::task<expected<id_token, oauth2::error>> async_verify(string raw, verify_options o) const noexcept {
            return _co_verify(_s, std::move(raw), std::move(o));
        }

        // The claims of the userinfo endpoint (Core §5.3) for the token's
        // access token; its sub held to the subject given, the ID token's
        // (Core §5.3.2: it MUST match). The subject is required: an empty
        // one is an error of invalid_argument, nothing asked
        expected<encoding::json, oauth2::error> userinfo(const oauth2::token& t, const string& subject) const {
            return async_userinfo(t, subject).wait();
        }

        async::task<expected<encoding::json, oauth2::error>> async_userinfo(oauth2::token t, string subject) const noexcept {
            return _co_userinfo(_s, std::move(t), std::move(subject));
        }

        // The provider's work ended, for every copy: its keys dropped, the
        // copy of the HTTP client's credentials zeroed and the pool's spaces
        // answered with them dropped; an HTTP client discover(issuer) made
        // closed (http::client::close: a fetch in flight ends with
        // io::errc::closed), one the program gave left open, its idle
        // connections closed. A fetch after it (verify's keys, userinfo)
        // answers io::errc::closed; a config() made before keeps its own
        // client. A second close() does nothing more
        SGCL_API void close() const noexcept;

    private:
        friend struct detail::ProviderAccess;

        explicit provider(tracked_ptr<detail::ProviderState> s) noexcept
        : _s(std::move(s)) {
        }

        // `own`: the client is the provider's (discover(issuer))
        SGCL_API static async::task<expected<provider, oauth2::error>> _co_discover(string issuer, http::client c, bool own) noexcept;

        // The key set fetched (under the lock); kept when the fetch fails
        SGCL_API static async::task<expected<void, oauth2::error>> _co_fetch_keys(tracked_ptr<detail::ProviderState> s) noexcept;

        // The keys fetched, under the lock, when the set is still the one the
        // caller saw and a minute has passed since the last try (or there has
        // been none); the set to verify with after it
        SGCL_API static async::task<expected<tracked_ptr<detail::KeySet>, oauth2::error>> _co_refresh_keys(tracked_ptr<detail::ProviderState> s,
                                                                                                  tracked_ptr<detail::KeySet> seen) noexcept;

        SGCL_API static async::task<expected<id_token, oauth2::error>> _co_verify(tracked_ptr<detail::ProviderState> s, string raw, verify_options o) noexcept;

        SGCL_API static async::task<expected<encoding::json, oauth2::error>> _co_userinfo(tracked_ptr<detail::ProviderState> s, oauth2::token t,
                                                                                 string subject) noexcept;

        tracked_ptr<detail::ProviderState> _s;
    };

    namespace detail {
        // A provider's keys for the module's other users (bearer_auth.h)
        struct ProviderAccess {
            static const tracked_ptr<ProviderState>& state(const provider& p) noexcept {
                return p._s;
            }

            static async::task<expected<tracked_ptr<KeySet>, oauth2::error>> refresh(tracked_ptr<ProviderState> s, tracked_ptr<KeySet> seen) noexcept {
                return provider::_co_refresh_keys(std::move(s), std::move(seen));
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::oidc::id_token) == 104);
    static_assert(alignof(sgcl::net::oidc::id_token) == 8);
    static_assert(sizeof(sgcl::net::oidc::request_secrets) == 16);
    static_assert(alignof(sgcl::net::oidc::request_secrets) == 8);
    static_assert(sizeof(sgcl::net::oidc::provider) == 8);
    static_assert(alignof(sgcl::net::oidc::provider) == 8);
    static_assert(sizeof(sgcl::net::oidc::provider::verify_options) == 24);
    static_assert(alignof(sgcl::net::oidc::provider::verify_options) == 8);
    static_assert(sizeof(sgcl::net::oidc::provider::config_fields) == 128);
    static_assert(alignof(sgcl::net::oidc::provider::config_fields) == 8);
}
#endif
// ABI layout end
