//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/oidc/oidc.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <src/net/detail/secret_base64.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/oauth2/oauth2.h>
#include <sgcl/net/oidc/oidc.h>
#include <sgcl/async/mutex.h>
#include <sgcl/time/datetime.h>
#include <src/encoding/detail/kind_values.h>
#include <src/net/oidc/oidc_state.h>
#include <src/net/http/client_state.h>
#include <src/net/http/detail/client_use.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::oidc {
    auto request_secrets::generate() -> request_secrets {
        auto one = [] {
            byte raw[16];
            crypto::random::fill(span<byte>(raw, sizeof raw));
            string text = net::detail::base64url_text(raw);   // the constant-time coder (DESIGN 1582)
            crypto::detail::secure_zero(raw, sizeof raw);
            return text;
        };
        request_secrets out;
        out.state = one();
        out.nonce = one();
        return out;
    }

    namespace detail {
        async::task<expected<encoding::json, oauth2::error>> get_json(http::client c, http::request req) noexcept {
            req.set_header("Accept", "application/json");
            auto res = co_await c.async_send(req);
            if (!res) {
                co_return unexpected(oauth2::error(res.error()));
            }
            co_return co_await oauth2::detail::read_json(*res, false);
        }

        // What a fetch of the provider's answers once close() closed its
        // settings: nothing sent
        static oauth2::error provider_closed() {
            return oauth2::error(io::error(io::errc::closed, "oidc", string("the provider is closed")));
        }

        // A GET of a JSON object with the settings the provider took
        static async::task<expected<encoding::json, oauth2::error>> provider_json(tracked_ptr<ProviderState> s, http::request req) noexcept {
            req.set_header("Accept", "application/json");
            auto sent = http::detail::send_with(s->cfg, http::detail::ClientAccess::pool(s->http), req);
            if (!sent) {
                co_return unexpected(provider_closed());
            }
            auto res = co_await std::move(*sent);
            if (!res) {
                co_return unexpected(oauth2::error(res.error()));
            }
            co_return co_await oauth2::detail::read_json(*res, false);
        }
    }

    auto provider::issuer() const noexcept -> string {
        return _s->issuer;
    }

    auto provider::metadata() const noexcept -> encoding::json {
        return _s->metadata;
    }

    auto provider::endpoints() const noexcept -> oauth2::endpoints {
        return _s->endpoints;
    }

    auto provider::config(const string& client_id, string_view client_secret, const string& redirect_url,
                          const vector<string>& scopes) const -> oauth2::config {
        oauth2::config c;
        c.client_id = client_id;
        c.client_secret = crypto::secret_text(client_secret);
        c.redirect_url = redirect_url;
        c.endpoints = _s->endpoints;
        // the provider's client, its pool shared (DESIGN 1347, O1): one made
        // by discover(issuer) is ended by the provider's close(), which
        // then ends a config handed out before it too; connections are
        // reused between the provider and its configs
        c.http = _s->http;
        c.http.credentials = http::detail::settings_credentials(*_s->cfg);   // the program's client's, as given (nothing once closed)
        c.scopes.push_back(string("openid"));
        for (auto& s : scopes) {
            if (s != "openid") {
                c.scopes.push_back(s);
            }
        }
        return c;
    }

    async::task<expected<provider, oauth2::error>> provider::_co_discover(string issuer, http::client c, bool own) noexcept {
        std::string_view base = issuer.as_string_view();
        while (!base.empty() && base.back() == '/') {
            base.remove_suffix(1);
        }
        auto v = co_await detail::get_json(c, http::request("GET", string::concat(base, "/.well-known/openid-configuration")));
        if (!v) {
            co_return unexpected(v.error());
        }
        const encoding::json& m = *v;
        if (encoding::detail::string_or(m["issuer"]) != issuer) {
            co_return unexpected(detail::invalid("invalid_issuer", "the discovery document names another issuer"));
        }
        tracked_ptr s = make_tracked<detail::ProviderState>();
        s->issuer = issuer;
        s->metadata = m;
        s->cfg = http::detail::ClientAccess::settings(c);
        s->http = c;
        s->http.credentials.reset();   // the settings hold them, closed by close()
        s->own_client = own;
        s->endpoints.authorization = encoding::detail::string_or(m["authorization_endpoint"]);
        s->endpoints.token = encoding::detail::string_or(m["token_endpoint"]);
        s->endpoints.device_authorization = encoding::detail::string_or(m["device_authorization_endpoint"]);
        s->endpoints.revocation = encoding::detail::string_or(m["revocation_endpoint"]);
        s->endpoints.introspection = encoding::detail::string_or(m["introspection_endpoint"]);
        s->userinfo = encoding::detail::string_or(m["userinfo_endpoint"]);
        s->jwks_uri = encoding::detail::string_or(m["jwks_uri"]);
        if (s->jwks_uri.empty()) {
            co_return unexpected(detail::invalid("invalid_metadata", "the discovery document has no jwks_uri"));
        }
        co_return provider(s);
    }

    auto provider::_co_fetch_keys(tracked_ptr<detail::ProviderState> s) noexcept -> async::task<expected<void, oauth2::error>> {
        http::request req("GET", s->jwks_uri);
        req.set_header("Accept", "application/json");
        auto sent = http::detail::send_with(s->cfg, http::detail::ClientAccess::pool(s->http), req);
        if (!sent) {
            co_return unexpected(detail::provider_closed());
        }
        auto res = co_await std::move(*sent);
        s->fetched_ms = time::now().unix_milli();
        if (!res) {
            co_return unexpected(oauth2::error(res.error()));
        }
        auto text = co_await res->async_text();
        if (!text) {
            co_return unexpected(oauth2::error(text.error()));
        }
        if (!res->ok()) {
            co_return unexpected(oauth2::error(string("http_status"), string(std::string_view(std::to_string(res->status()))), string(), res->status()));
        }
        auto set = crypto::jose::jwk_set::parse(*text);
        if (!set) {
            co_return unexpected(detail::invalid("invalid_jwks", set.error().message()));
        }
        tracked_ptr box = make_tracked<detail::KeySet>();
        box->set = *set;
        s->keys.store(box);
        // A close() while the request ran: its mark looked at after the
        // store, and the set dropped again. close() stores the mark, then
        // the null set; the four seq_cst (pitfall 23), so whichever order
        // the two stores of the set take, none stays once both have run
        if (s->closed.load(std::memory_order_seq_cst)) {
            s->keys.store(tracked_ptr<detail::KeySet>());
            co_return unexpected(detail::provider_closed());
        }
        co_return expected<void, oauth2::error>();
    }

    auto provider::_co_refresh_keys(tracked_ptr<detail::ProviderState> s,
                                                                                              tracked_ptr<detail::KeySet> seen) noexcept -> async::task<expected<tracked_ptr<detail::KeySet>, oauth2::error>> {
        auto guard = co_await s->lock.scoped_lock();
        if (s->closed.load()) {
            co_return unexpected(detail::provider_closed());
        }
        tracked_ptr<detail::KeySet> now = s->keys.load();
        const int64_t last = s->fetched_ms.load();
        if (now == seen && (last == 0 || time::now().unix_milli() - last >= 60000)) {
            auto f = co_await _co_fetch_keys(s);
            now = s->keys.load();
            if (!f && !now) {
                co_return unexpected(f.error());
            }
        }
        if (!now) {
            co_return unexpected(detail::invalid("invalid_jwks", "the provider's keys could not be fetched"));
        }
        co_return now;
    }

    auto provider::_co_verify(tracked_ptr<detail::ProviderState> s, string raw, verify_options o) noexcept -> async::task<expected<id_token, oauth2::error>> {
        if (s->closed.load()) {
            co_return unexpected(detail::provider_closed());
        }
        tracked_ptr<detail::KeySet> keys = s->keys.load();
        if (!keys) {
            auto k = co_await _co_refresh_keys(s, keys);
            if (!k) {
                co_return unexpected(k.error());
            }
            keys = *k;
        }
        crypto::jose::jwt::verify_options vo;
        vo.issuer = s->issuer;
        vo.audience = o.client_id;
        vo.leeway = o.leeway;
        vo.require_expiration = true;
        auto t = crypto::jose::jwt::verify(raw, keys->set, vo);
        if (!t) {
            // a kid the set lacks: the provider rotated its keys, fetched again (at most once a minute)
            auto peek = crypto::jose::jwt::parse_unverified(raw);
            const string kid = peek ? encoding::detail::string_or(peek->header()["kid"]) : string();
            if (!kid.empty() && !keys->set.find(kid)) {
                auto k = co_await _co_refresh_keys(s, keys);
                if (k && *k != keys) {
                    t = crypto::jose::jwt::verify(raw, (*k)->set, vo);
                }
            }
        }
        if (!t) {
            co_return unexpected(detail::invalid("invalid_id_token", t.error().message()));
        }
        id_token out;
        out.claims = t->claims();
        out.issuer = t->issuer();
        out.subject = t->subject();
        out.audience = t->audience();
        out.nonce = encoding::detail::string_or(out.claims["nonce"]);
        auto iat = t->issued_at();
        if (out.subject.empty() || !iat) {
            co_return unexpected(detail::invalid("invalid_id_token", "an ID token has sub and iat (Core §2)"));
        }
        out.issued_at = *iat;
        out.expiry = *t->expires_at();
        const string azp = encoding::detail::string_or(out.claims["azp"]);
        if ((out.audience.size() > 1 || !azp.empty()) && azp != o.client_id) {
            co_return unexpected(detail::invalid("invalid_id_token", "azp is not the client"));
        }
        if (!o.nonce.empty() && out.nonce != o.nonce) {
            co_return unexpected(detail::invalid("invalid_id_token", "the nonce is not the request's"));
        }
        co_return out;
    }

    auto provider::_co_userinfo(tracked_ptr<detail::ProviderState> s, oauth2::token t,
                                                                             string subject) noexcept -> async::task<expected<encoding::json, oauth2::error>> {
        if (s->closed.load()) {
            co_return unexpected(detail::provider_closed());
        }
        if (s->userinfo.empty()) {
            co_return unexpected(oauth2::error(io::error(std::make_error_code(std::errc::invalid_argument), "oidc", "no userinfo endpoint")));
        }
        if (subject.empty()) {
            co_return unexpected(oauth2::error(io::error(std::make_error_code(std::errc::invalid_argument), "oidc", "userinfo without the ID token's subject (Core §5.3.2)")));
        }
        http::request req("GET", s->userinfo);
        req.set_bearer_token(t.access_token);   // the request's secret, never a field (DESIGN 1033)
        auto v = co_await detail::provider_json(s, req);
        req.set_authorization(string_view());   // the library's own request: its secret zeroed once sent (RULES 3.17)
        if (!v) {
            co_return unexpected(v.error());
        }
        if (encoding::detail::string_or((*v)["sub"]) != subject) {
            co_return unexpected(detail::invalid("invalid_userinfo", "sub is not the ID token's (Core §5.3.2)"));
        }
        co_return std::move(*v);
    }

    void provider::close() const noexcept {
        detail::ProviderState& s = *sgcl::detail::nonnull(_s);
        s.closed.store(true);
        const tracked_ptr<detail::KeySet> none;
        s.keys.store(none);   // the keys dropped: a verify after it answers closed
        // the client's credentials zeroed, at once or by the fetch copying
        // them beside this, the pool's spaces answered with them dropped; a
        // client discover(issuer) made closed whole, one the program gave
        // left to it, its idle connections closed (DESIGN 1351)
        http::detail::close_settings(*http::detail::ClientAccess::pool(s.http), *s.cfg);
        if (s.own_client) {
            s.http.close();
        } else {
            s.http.close_idle_connections();
        }
    }
}
