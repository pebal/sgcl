//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/oidc/bearer_auth.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/oauth2/oauth2.h>
#include <sgcl/net/oidc/oidc.h>
#include <sgcl/time/datetime.h>

#include <sgcl/net/oidc/bearer_auth.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/sha256.h>
#include <src/encoding/detail/kind_values.h>
#include <src/net/detail/deadline.h>
#include <src/net/http/request_state.h>
#include <src/net/oidc/oidc_state.h>
#include <src/net/oidc/bearer_auth_state.h>
#include <src/crypto/detail/key_gate.h>
#include <mutex>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::oidc {
    namespace detail {
        vector<string> split_scopes(std::string_view s) {
            vector<string> out;
            size_t at = 0;
            while (at < s.size()) {
                while (at < s.size() && s[at] == ' ') {
                    ++at;
                }
                size_t e = s.find(' ', at);
                if (e == std::string_view::npos) {
                    e = s.size();
                }
                if (e > at) {
                    out.push_back(string(s.substr(at, e - at)));
                }
                at = e;
            }
            return out;
        }

        void bearer_refuse(const BearerState& s, http::response_writer& w, const char* error, std::string_view description) {
            std::string c = "Bearer";
            bool first = true;
            auto param = [&](const char* name, std::string_view value) {
                c += first ? " " : ", ";
                first = false;
                c += name;
                c += '=';
                put_quoted(c, value);
            };
            if (!s.realm.empty()) {
                param("realm", s.realm.as_string_view());
            }
            int code = http::status::unauthorized;
            if (error) {
                param("error", error);
                if (!description.empty()) {
                    param("error_description", description);
                }
                if (std::string_view(error) == "insufficient_scope") {
                    code = http::status::forbidden;
                    std::string need;
                    for (auto& x : s.scopes) {
                        if (!need.empty()) {
                            need += ' ';
                        }
                        need += x.as_string_view();
                    }
                    param("scope", need);
                }
            }
            w.add_header("WWW-Authenticate", string(std::string_view(c)));
            w.error(code);
        }

        bool has_scopes(const BearerState& s, const access_token& t) noexcept {
            for (auto& need : s.scopes) {
                bool found = false;
                for (auto& have : t.scopes) {
                    found = found || have == need;
                }
                if (!found) {
                    return false;
                }
            }
            return true;
        }

        // The token comes as the request's text (the program's own secret,
        // DESIGN 1033, or a received head's): carried as secret_text, zeroed
        // when the frame lets go of it, never a string
        async::task<expected<access_token, string>> verify_jwt(tracked_ptr<BearerState> s, crypto::secret_text raw) noexcept {
            crypto::jose::jwt::verify_options vo;
            vo.issuer = s->issuer;
            vo.audience = s->audience;
            vo.leeway = s->leeway;
            vo.require_expiration = true;
            tracked_ptr<KeySet> keys;
            if (!s->keys) {
                // the provider's close(): every token refused, whatever its
                // key word holds (DESIGN 1351)
                if (s->provider->closed.load(std::memory_order_seq_cst)) {
                    co_return unexpected(string("the provider is closed"));
                }
                keys = s->provider->keys.load();
                if (!keys) {
                    auto k = co_await ProviderAccess::refresh(s->provider, keys);
                    if (!k) {
                        co_return unexpected(string("the provider's keys could not be fetched"));
                    }
                    keys = *k;
                }
            }
            auto t = crypto::jose::jwt::verify(raw.as_string_view(), s->keys ? *s->keys : keys->set, vo);
            if (!t && !s->keys) {
                // a kid the set lacks: the keys rotated, fetched again (at most once a minute)
                auto peek = crypto::jose::jwt::parse_unverified(raw.as_string_view());
                const string kid = peek ? encoding::detail::string_or(peek->header()["kid"]) : string();
                if (!kid.empty() && !keys->set.find(kid)) {
                    auto k = co_await ProviderAccess::refresh(s->provider, keys);
                    if (k && *k != keys) {
                        t = crypto::jose::jwt::verify(raw.as_string_view(), (*k)->set, vo);
                    }
                }
            }
            if (!t) {
                co_return unexpected(string(t.error().message()));
            }
            if (s->require_type) {
                std::string typ(encoding::detail::string_or(t->header()["typ"]).as_string_view());
                for (auto& c : typ) {
                    c = char(std::tolower(uint8_t(c)));
                }
                if (typ != "at+jwt" && typ != "application/at+jwt") {
                    co_return unexpected(string("not an access token: typ is not at+jwt (RFC 9068 §4)"));
                }
            }
            access_token out;
            out.claims = t->claims();
            out.subject = t->subject();
            out.issuer = t->issuer();
            out.audience = t->audience();
            out.client_id = encoding::detail::string_or(out.claims["client_id"]);
            out.scopes = split_scopes(encoding::detail::string_or(out.claims["scope"]).as_string_view());
            out.expiry = t->expires_at();
            co_return out;
        }

        // The key of a token in the introspection cache: HMAC-SHA256 of the
        // token under the state's random key, its 32 bytes. The cache holds no
        // byte of the token, and a key the sender cannot choose
        static string introspection_key(const BearerState& s, std::string_view token) noexcept {
            crypto::hmac<crypto::sha256> mac(s.cache_key.as_span());
            mac.update(token);
            const auto d = mac.digest();
            return string(std::string_view(reinterpret_cast<const char*>(d.data()), d.size()));
        }

        // What an introspection needs of the secrets, taken under a use of
        // the gate: the cache's key of the token, the config's copy (its
        // secret and its client's credentials its own, zeroed with the
        // frame); nothing once closed
        static optional<pair<string, oauth2::config>> introspection_of(BearerState& s, std::string_view token) {
            const crypto::detail::KeyUse<BearerState> use(s);
            if (!use) {
                return nullopt;
            }
            return pair<string, oauth2::config>(s.cache > duration::zero() ? introspection_key(s, token) : string(), *s.introspection);
        }

        async::task<expected<access_token, string>> introspect(tracked_ptr<BearerState> s, crypto::secret_text raw) noexcept {
            const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(sgcl::clock::now().time_since_epoch()).count();
            auto taken = introspection_of(*s, raw.as_string_view());
            if (!taken) {
                co_return unexpected(string("the middleware is closed"));
            }
            const string key = taken->first;
            if (s->cache > duration::zero()) {
                std::lock_guard<std::mutex> g(s->cache_lock);
                auto it = s->cached.find(key);
                if (it != s->cached.end()) {
                    if (it->second.first > now) {
                        co_return *it->second.second;
                    }
                    s->cached.erase(it);
                }
            }
            auto r = co_await taken->second.async_introspect(std::move(raw));   // the request's text, handed on: its body a secret one (DESIGN 1608)
            taken.reset();   // the copy's secret zeroed once sent
            if (!r) {
                co_return unexpected(string("introspection failed: ") + r.error().message());
            }
            if (!r->active) {
                co_return unexpected(string("the token is not active"));
            }
            if (!s->audience.empty() && !r->audience.empty()) {
                bool ours = false;
                for (auto& a : r->audience) {
                    ours = ours || a == s->audience;
                }
                if (!ours) {
                    co_return unexpected(string("the token is not for this resource"));
                }
            }
            if (r->expiry && r->expiry->unix_nano() <= time::now().unix_nano()) {
                co_return unexpected(string("the token has expired"));
            }
            access_token out;
            out.subject = r->subject;
            out.client_id = r->client_id;
            out.issuer = r->issuer;
            out.audience = r->audience;
            out.scopes = split_scopes(r->scope.as_string_view());
            out.expiry = r->expiry;
            out.claims = r->raw;
            if (s->cache > duration::zero()) {
                // saturated: a cache of duration::max() keeps the answer to
                // its exp, one without exp until the process ends
                int64_t until = net::detail::deadline_after(now, s->cache);
                if (r->expiry) {
                    const int64_t left = r->expiry->unix_nano() - time::now().unix_nano();
                    until = std::min(until, net::detail::deadline_after(now, left));
                }
                tracked_ptr<access_token> kept = make_tracked<access_token>(out);   // made before the lock
                const crypto::detail::KeyUse<BearerState> use(*s);   // not kept once closed: the close emptied the cache
                if (use) {
                    std::lock_guard<std::mutex> g(s->cache_lock);
                    if (s->cached.size() >= 10000) {
                        s->cached.clear();   // a bound on the memory: the cache starts over
                    }
                    s->cached.insert_or_assign(key, pair<int64_t, tracked_ptr<access_token>>(until, kept));
                }
            }
            co_return out;
        }

        // Whether close() has not run: a use of the gate entered and left
        static bool bearer_open(BearerState& s) noexcept {
            const crypto::detail::KeyUse<BearerState> use(s);
            return bool(use);
        }

        async::task<> bearer_serve(tracked_ptr<BearerState> s, http::request r, http::response_writer w, Step next) {
            auto& req = http::detail::RequestAccess::impl(r);
            auto field = http::detail::authorization_of(*req);   // the request's secret (one the program built) or its field (DESIGN 1033)
            std::string_view v = field ? http::detail::trim_ows(*field) : std::string_view();
            if (v.size() < 7 || !http::detail::iequal(v.substr(0, 7), "bearer ")) {
                bearer_refuse(*s, w, nullptr, {});
                co_return;
            }
            std::string_view token = http::detail::trim_ows(v.substr(7));   // never empty: the field is trimmed
            if (!bearer_open(*s)) {
                bearer_refuse(*s, w, "invalid_token", "the middleware is closed");   // close(): every request refused (DESIGN 1351)
                co_return;
            }
            auto t = s->introspection ? co_await introspect(s, crypto::secret_text(token)) : co_await verify_jwt(s, crypto::secret_text(token));
            if (!t) {
                bearer_refuse(*s, w, "invalid_token", t.error().as_string_view());
                co_return;
            }
            // whom it lets in: the subject, or the client of a token of its
            // own; a token of neither (an introspection's answer may have
            // none) names nobody and is refused as invalid before its scopes
            // are looked at, never let in as an empty user
            const string user = !t->subject.empty() ? t->subject : t->client_id;
            if (user.empty()) {
                bearer_refuse(*s, w, "invalid_token", "the token names no subject and no client");
                co_return;
            }
            if (!has_scopes(*s, *t)) {
                bearer_refuse(*s, w, "insufficient_scope", "the token lacks a scope this resource needs");
                co_return;
            }
            req->attach(&http::detail::AuthUserKey, make_tracked<string>(user));
            req->attach(&AccessTokenKey, make_tracked<access_token>(std::move(*t)));
            if (auto task = next(r, w)) {
                co_await *task;
            }
        }
    }

    bearer_auth::bearer_auth(const provider& p, const options& o)
    : _s(_state(o)) {
        _require_audience(o);
        _require_issuer(p.issuer());
        _s->provider = detail::ProviderAccess::state(p);
        _s->issuer = p.issuer();
    }

    bearer_auth::bearer_auth(const crypto::jose::jwk_set& keys, const string& issuer, const options& o)
    : _s(_state(o)) {
        _require_audience(o);
        _require_issuer(issuer);
        _s->keys = keys;
        _s->issuer = issuer;
    }

    bearer_auth::bearer_auth(const oauth2::config& introspection, const options& o)
    : _s(_state(o)) {
        if (introspection.endpoints.introspection.empty()) {
            throw invalid_argument("sgcl::net::oidc::bearer_auth: the config has no introspection endpoint");
        }
        _s->introspection = introspection;
        _s->cache = o.introspection_cache;
    }

    void bearer_auth::close() const noexcept {
        // the introspection's client secret and credentials and the cache's
        // key zeroed, the cache emptied, at once or by the request using them
        // beside this; every request after it refused (DESIGN 1351). The
        // provider and the introspection's HTTP client are the program's:
        // the client's idle connections closed
        detail::BearerState& s = *sgcl::detail::nonnull(_s);
        crypto::detail::close_keys(s);
        if (s.introspection) {
            s.introspection->http.close_idle_connections();
        }
    }

    auto bearer_auth::_state(const options& o) -> tracked_ptr<detail::BearerState> {
        tracked_ptr s = make_tracked<detail::BearerState>();
        s->audience = o.audience;
        s->scopes = o.scopes;
        s->leeway = o.leeway;
        s->require_type = o.require_jwt_type;
        s->realm = o.realm;
        return s;
    }

    optional<access_token> access_token_of(const http::request& r) noexcept {
        auto a = http::detail::RequestAccess::impl(r)->attachment(&detail::AccessTokenKey).template as<access_token>();
        if (!a) {
            return nullopt;
        }
        return *a;
    }
}

namespace sgcl::inline v1::net::oidc {
    namespace detail {
        void put_quoted(std::string& out, std::string_view v) {
            out += '"';
            for (char c : v) {
                if (c == '"' || c == '\\') {
                    out += '\\';
                }
                out += uint8_t(c) < 0x20 || c == 0x7F ? ' ' : c;
            }
            out += '"';
        }
    }

    void bearer_auth::_require_audience(const options& o) {
        if (o.audience.empty()) {
            throw invalid_argument("sgcl::net::oidc::bearer_auth: a JWT access token needs the resource's audience");
        }
    }

    void bearer_auth::_require_issuer(const string& issuer) {
        if (issuer.empty()) {
            throw invalid_argument("sgcl::net::oidc::bearer_auth: a JWT access token needs its issuer");
        }
    }

    auto bearer_auth::_wrap(http::detail::Step next) const -> http::detail::Step {
        return [s = _s, next = std::move(next)](http::request& r, http::response_writer& w) -> optional<async::task<>> {
            return detail::bearer_serve(s, r, w, next);
        };
    }
}
