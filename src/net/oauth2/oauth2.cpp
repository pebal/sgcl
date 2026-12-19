//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/oauth2/oauth2.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/url.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <sgcl/net/oauth2/oauth2.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")
#include <sgcl/crypto/sha256.h>
#include <src/net/detail/secret_text.h>
#include <src/encoding/detail/kind_values.h>
#include <sgcl/crypto/random.h>
#include <sgcl/async/mutex.h>
#include <src/net/http/detail/auth.h>
#include <src/net/detail/url_form.h>
#include <src/net/oauth2/oauth2_state.h>
#include <src/net/oauth2/token_json.h>
#include <src/net/detail/secret_base64.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/key_gate.h>
#include <string>
#include <string_view>
#include <src/net/detail/url_text.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::oauth2 {
    namespace {
        // A secret as application/x-www-form-urlencoded writes it, in a
        // secret_bytes of exactly the escaped length (zeroed when it goes):
        // the escaped form of a secret never passes through a string
        crypto::secret_bytes form_escape_secret(std::string_view v) noexcept {
            crypto::secret_bytes out(net::detail::url_form_size(v));
            net::detail::url_form_write(reinterpret_cast<char*>(out.as_span().data()), v);
            return out;
        }

        std::string_view text_of(const crypto::secret_bytes& b) noexcept {
            return std::string_view(reinterpret_cast<const char*>(b.as_span().data()), b.size());
        }
    }

    bool token::valid() const noexcept {
        if (access_token.empty()) {
            return false;
        }
        return !expiry || time::now().unix_milli() + 10000 < expiry->unix_milli();
    }

    auto pkce::generate() -> pkce {
        byte raw[32];
        crypto::random::fill(span<byte>(raw, sizeof raw));
        pkce out;
        // the verifier is a secret (RFC 7636 §4.1, §7.1; DESIGN 1608): its
        // base64url written by the constant-time coder (DESIGN 1582)
        // straight into its secret_text
        crypto::secret_bytes text(net::detail::base64url_secret_size(sizeof raw));
        net::detail::encode_base64url_secret(reinterpret_cast<char*>(text.as_span().data()), span<const byte>(raw, sizeof raw));
        out.verifier = crypto::secret_text(std::move(text));
        crypto::detail::secure_zero(raw, sizeof raw);
        auto h = crypto::sha256::of(out.verifier.as_span());
        out.challenge = encoding::base64::raw_url.encode(span<const byte>(h.data(), h.size()));
        return out;
    }

    namespace detail {
        string form_escape(const string& v) {
            net::query_params q;
            (void)q.add("v", v);
            const string all = q.to_string();
            return string(all.as_string_view().substr(2));
        }

        optional<time::datetime> seconds_from_now(const encoding::json& v) noexcept {
            if (auto n = encoding::detail::number_int(v); n && *n > 0) {
                return time::datetime::from_unix_milli(time::now().unix_milli() + *n * 1000, time::zone::utc());
            }
            return nullopt;
        }

        optional<time::datetime> unix_time(const encoding::json& v) noexcept {
            if (auto n = encoding::detail::number_int(v)) {
                return time::datetime::from_unix(*n, time::zone::utc());
            }
            return nullopt;
        }

        namespace {
            // An answer that is no 2xx: RFC 6749 §5.2's JSON object with
            // "error", or the status
            error error_answer(const expected<encoding::json, encoding::error>& v, int st) {
                if (v && v->is_object() && encoding::detail::string_of((*v)["error"])) {
                    return error(encoding::detail::string_or((*v)["error"]), encoding::detail::string_or((*v)["error_description"]), encoding::detail::string_or((*v)["error_uri"]), st);
                }
                return error(string("http_status"), string(std::string_view(std::to_string(st))), string(), st);
            }
        }

        async::task<expected<encoding::json, error>> read_json(http::response res, bool empty_ok) noexcept {
            auto body = co_await res.async_text();
            if (!body) {
                co_return unexpected(error(body.error()));
            }
            const int st = res.status();
            if (st >= 200 && st < 300 && empty_ok && body->empty()) {
                co_return encoding::json();
            }
            auto v = encoding::json::parse(*body);
            if (st >= 200 && st < 300) {
                if (!v || !v->is_object()) {
                    co_return unexpected(error(net::detail::net_error(net::errc::malformed_response, "POST", net::detail::url_in_message(res.url()))));
                }
                co_return std::move(*v);
            }
            co_return unexpected(error_answer(v, st));
        }

        namespace {
            // A token endpoint's 2xx answer read: the secret members (the
            // tokens, or the device code) in secret_texts, in the order of
            // the names asked for, and the rest of the object as a tree
            struct TokenReply {
                crypto::secret_text values[3];
                encoding::json rest;
            };

            // A form POSTed to an endpoint with the client's authentication,
            // its answer marked a secret when asked (defined below)
            async::task<expected<http::response, error>> send_form(const config& c, string endpoint, vector<pair<string, string>> fields, bool secret_reply,
                                                                   string secret_name, crypto::secret_text secret) noexcept;

            // The members a token endpoint's 2xx answer carries as secrets: the
            // tokens (RFC 6749 §5.1), or the device code (RFC 8628 §3.2)
            constexpr std::string_view TokenNames[] = {"access_token", "refresh_token"};
            constexpr std::string_view DeviceNames[] = {"device_code"};

            async::task<expected<TokenReply, error>> read_token_json(http::response res, bool device) noexcept {
                // the body read as a secret (its request asked for it with
                // set_secret_response: no byte of it left in the client's
                // buffers), zeroed when this returns; the secrets cut out of the
                // text straight into secret_texts, the rest parsed as before
                auto body = co_await res.async_secret_text();
                if (!body) {
                    co_return unexpected(error(body.error()));
                }
                const int st = res.status();
                if (st < 200 || st >= 300) {
                    // an error answer holds no token (RFC 6749 §5.2, RFC 8628 §3.5)
                    co_return unexpected(error_answer(encoding::json::parse(body->as_string_view()), st));
                }
                const span<const std::string_view> names = device ? span<const std::string_view>(DeviceNames) : span<const std::string_view>(TokenNames);
                auto cut = cut_secret_members(body->as_string_view(), names);
                if (!cut && cut.error() == CutFault::not_string) {
                    // as before the scanner: a token that is no string was read as none
                    co_return unexpected(error(string("invalid_response"), string(device ? "the device_code is not a string" : "the access_token or the refresh_token is not a string")));
                }
                if (!cut) {
                    co_return unexpected(error(net::detail::net_error(net::errc::malformed_response, "POST", net::detail::url_in_message(res.url()))));
                }
                auto v = encoding::json::parse(cut->rest);
                if (!v || !v->is_object()) {
                    co_return unexpected(error(net::detail::net_error(net::errc::malformed_response, "POST", net::detail::url_in_message(res.url()))));
                }
                TokenReply out;
                for (size_t k = 0; k < names.size(); ++k) {
                    out.values[k] = std::move(cut->values[k]);
                }
                out.rest = std::move(*v);
                co_return out;
            }

            expected<token, error> token_of(TokenReply& r) {
                token t;
                // the two secrets came out of the answer's text into secret_texts
                // (cut_secret_members) and are not in raw: a program reads them
                // through the fields alone (DESIGN 773, 1608)
                t.access_token = std::move(r.values[0]);
                if (t.access_token.empty()) {
                    return unexpected(error(string("invalid_response"), string("no access_token")));
                }
                const encoding::json& v = r.rest;
                t.token_type = encoding::detail::string_or(v["token_type"], "Bearer");
                t.refresh_token = std::move(r.values[1]);
                t.scope = encoding::detail::string_or(v["scope"]);
                t.id_token = encoding::detail::string_or(v["id_token"]);
                t.expiry = seconds_from_now(v["expires_in"]);
                t.raw = std::move(r.rest);
                return t;
            }

            // A form POSTed to the token or device authorization endpoint, its
            // answer read as a token's (read_token_json)
            async::task<expected<TokenReply, error>> post_token(const config& c, string endpoint, vector<pair<string, string>> fields, bool device,
                                                                 string secret_name = {}, crypto::secret_text secret = {}) noexcept {
                auto res = co_await send_form(c, std::move(endpoint), std::move(fields), true, std::move(secret_name), std::move(secret));
                if (!res) {
                    co_return unexpected(res.error());
                }
                co_return co_await read_token_json(*res, device);
            }

            // A form POSTed to the revocation or introspection endpoint, whose
            // answer holds no token (RFC 7009 §2.2, RFC 7662 §2.2): read_json
            async::task<expected<encoding::json, error>> post_json(const config& c, string endpoint, vector<pair<string, string>> fields, bool empty_ok,
                                                                    string secret_name, crypto::secret_text secret) noexcept {
                auto res = co_await send_form(c, std::move(endpoint), std::move(fields), false, std::move(secret_name), std::move(secret));
                if (!res) {
                    co_return unexpected(res.error());
                }
                co_return co_await read_json(*res, empty_ok);
            }
        }
    }

    auto config::authorization_url(const string& state, const pkce& p, const vector<pair<string, string>>& extra) const noexcept -> string {
        net::query_params q;
        (void)q.add("response_type", "code");
        (void)q.add("client_id", client_id);
        if (!redirect_url.empty()) {
            (void)q.add("redirect_uri", redirect_url);
        }
        if (!scopes.empty()) {
            (void)q.add("scope", string::join(scopes, " "));
        }
        (void)q.add("state", state);
        if (!p.challenge.empty()) {
            (void)q.add("code_challenge", p.challenge);
            (void)q.add("code_challenge_method", "S256");
        }
        for (auto& e : extra) {
            (void)q.add(e.first, e.second);
        }
        const std::string_view sep = endpoints.authorization.as_string_view().find('?') == std::string_view::npos ? "?" : "&";
        return string::concat(endpoints.authorization, sep, q.to_string());
    }

    auto config::async_client_credentials() const noexcept -> async::task<expected<token, error>> {
        vector<pair<string, string>> f = {{string("grant_type"), string("client_credentials")}};
        if (!scopes.empty()) {
            f.push_back({string("scope"), string::join(scopes, " ")});
        }
        return _co_token(*this, std::move(f));
    }

    auto config::_co_token(config c, vector<pair<string, string>> fields) noexcept -> async::task<expected<token, error>> {
        auto v = co_await detail::post_token(c, c.endpoints.token, std::move(fields), false);
        if (!v) {
            co_return unexpected(v.error());
        }
        co_return detail::token_of(*v);
    }

    auto config::_co_refresh(config c, token t) noexcept -> async::task<expected<token, error>> {
        if (t.refresh_token.empty()) {
            co_return unexpected(error(string("invalid_grant"), string("no refresh token")));
        }
        vector<pair<string, string>> f = {{string("grant_type"), string("refresh_token")}};
        auto v = co_await detail::post_token(c, c.endpoints.token, std::move(f), false, string("refresh_token"), t.refresh_token.clone());
        if (!v) {
            co_return unexpected(v.error());
        }
        auto fresh = detail::token_of(*v);
        if (fresh && fresh->refresh_token.empty()) {
            fresh->refresh_token = std::move(t.refresh_token);
        }
        co_return fresh;
    }

    auto config::_co_device(config c) noexcept -> async::task<expected<device_authorization, error>> {
        vector<pair<string, string>> f;
        if (!c.scopes.empty()) {
            f.push_back({string("scope"), string::join(c.scopes, " ")});
        }
        auto v = co_await detail::post_token(c, c.endpoints.device_authorization, std::move(f), true);
        if (!v) {
            co_return unexpected(v.error());
        }
        device_authorization d;
        d.device_code = std::move(v->values[0]);   // a secret (RFC 8628 §3.2, §5.3), read out of the text into a secret_text
        const encoding::json& j = v->rest;
        d.user_code = encoding::detail::string_or(j["user_code"]);
        d.verification_uri = encoding::detail::string_or(j["verification_uri"]);
        d.verification_uri_complete = encoding::detail::string_or(j["verification_uri_complete"]);
        if (d.device_code.empty() || d.user_code.empty() || d.verification_uri.empty()) {
            co_return unexpected(error(string("invalid_response"), string("no device_code, user_code or verification_uri")));
        }
        d.expiry = detail::seconds_from_now(j["expires_in"]).value_or(time::datetime::from_unix_milli(time::now().unix_milli() + 600000, time::zone::utc()));
        if (auto i = encoding::detail::number_int(j["interval"]); i && *i > 0) {
            d.interval = std::chrono::seconds(*i);
        }
        co_return d;
    }

    auto config::_co_device_token(config c, device_authorization d, async::stop_token stop) noexcept -> async::task<expected<token, error>> {
        duration interval = d.interval;
        for (;;) {
            if (stop.stop_requested()) {
                co_return unexpected(error(io::error(std::make_error_code(std::errc::operation_canceled), "device_token", c.endpoints.token)));
            }
            if (time::now().unix_milli() >= d.expiry.unix_milli()) {
                co_return unexpected(error(string("expired_token"), string("the device code expired before the user approved")));
            }
            // the interval slept in slices, so that a stop ends the wait soon
            for (int64_t left = interval.nanoseconds(); left > 0 && !stop.stop_requested(); left -= 100000000) {
                co_await async::sleep(duration(std::chrono::nanoseconds(left < 100000000 ? left : 100000000)));
            }
            if (stop.stop_requested()) {
                continue;
            }
            vector<pair<string, string>> f = {{string("grant_type"), string("urn:ietf:params:oauth:grant-type:device_code")}};
            auto v = co_await detail::post_token(c, c.endpoints.token, std::move(f), false, string("device_code"), d.device_code.clone());
            if (v) {
                co_return detail::token_of(*v);
            }
            const string code = v.error().code();
            if (code == "authorization_pending") {
                continue;
            }
            if (code == "slow_down") {
                interval = interval + duration(std::chrono::seconds(5));   // RFC 8628 §3.5
                continue;
            }
            co_return unexpected(v.error());
        }
    }

    auto config::_co_revoke(config c, crypto::secret_text tok, string hint) noexcept -> async::task<expected<void, error>> {
        vector<pair<string, string>> f;
        if (!hint.empty()) {
            f.push_back({string("token_type_hint"), hint});
        }
        auto v = co_await detail::post_json(c, c.endpoints.revocation, std::move(f), true, string("token"), std::move(tok));
        if (!v) {
            co_return unexpected(v.error());
        }
        co_return expected<void, error>();
    }

    auto config::_co_introspect(config c, crypto::secret_text tok) noexcept -> async::task<expected<introspection, error>> {
        auto v = co_await detail::post_json(c, c.endpoints.introspection, {}, false, string("token"), std::move(tok));
        if (!v) {
            co_return unexpected(v.error());
        }
        const encoding::json& j = *v;
        introspection out;
        out.active = encoding::detail::boolean_of(j["active"]).value_or(false);
        out.scope = encoding::detail::string_or(j["scope"]);
        out.client_id = encoding::detail::string_or(j["client_id"]);
        out.username = encoding::detail::string_or(j["username"]);
        out.token_type = encoding::detail::string_or(j["token_type"]);
        out.subject = encoding::detail::string_or(j["sub"]);
        out.issuer = encoding::detail::string_or(j["iss"]);
        if (j["aud"].is_array()) {
            for (size_t i = 0; i < j["aud"].size(); ++i) {
                out.audience.push_back(encoding::detail::string_or(j["aud"][i]));
            }
        } else if (j["aud"].is_string()) {
            out.audience.push_back(j["aud"].as_string());
        }
        out.expiry = detail::unix_time(j["exp"]);
        out.issued_at = detail::unix_time(j["iat"]);
        out.not_before = detail::unix_time(j["nbf"]);
        out.raw = j;
        co_return out;
    }

    namespace detail {
        namespace {
            async::task<expected<http::response, error>> send_form(const config& c, string endpoint, vector<pair<string, string>> fields, bool secret_reply,
                                                                   string secret_name, crypto::secret_text secret) noexcept {
                if (endpoint.empty()) {
                    co_return unexpected(error(io::error(std::make_error_code(std::errc::invalid_argument), "oauth2", "no endpoint for the request")));
                }
                if (c.auth != client_auth::basic) {
                    fields.push_back({string("client_id"), c.client_id});
                }
                http::request req("POST", endpoint);
                req.set_header("Content-Type", "application/x-www-form-urlencoded");
                req.set_header("Accept", "application/json");
                {
                    // the body made once, as a secret (DESIGN 1608): the plain
                    // fields, then the secret field and, for
                    // client_secret_post, the client's secret, each escaped
                    // into a wiping buffer of this block, joined straight into
                    // one secret_text and copied into the request's own (no
                    // string of it anywhere: the client sends it in place and
                    // zeroes what it wrote)
                    const string plain = form_of(fields);
                    crypto::secret_bytes escaped, escaped_client;
                    std::string_view sep1, name1, eq1, value1, sep2, name2, eq2, value2;
                    if (!secret_name.empty()) {
                        escaped = form_escape_secret(secret.as_string_view());
                        sep1 = plain.empty() ? "" : "&";
                        name1 = secret_name.as_string_view();
                        eq1 = "=";
                        value1 = text_of(escaped);
                    }
                    if (c.auth == client_auth::post && !c.client_secret.empty()) {
                        escaped_client = form_escape_secret(c.client_secret.as_string_view());
                        sep2 = plain.empty() && name1.empty() ? "" : "&";
                        name2 = "client_secret";
                        eq2 = "=";
                        value2 = text_of(escaped_client);
                    }
                    const crypto::secret_text body = net::detail::secret_concat({plain.as_string_view(), sep1, name1, eq1, value1, sep2, name2, eq2, value2});
                    req.set_secret_body(body);
                    req.set_secret_response(secret_reply);
                    if (c.auth == client_auth::basic) {
                        // RFC 6749 §2.3.1: the id and the secret form-urlencoded before Basic
                        const string id = form_escape(c.client_id);
                        escaped_client = form_escape_secret(c.client_secret.as_string_view());
                        // "Basic " and the base64 of id:secret straight into the request's secret, never a field (DESIGN 1033)
                        req.set_authorization(http::detail::basic_credentials(id.as_string_view(), text_of(escaped_client)));
                    }
                }
                secret.clear();   // the copy given: zeroed now, its escaped form is in the body
                auto res = co_await c.http.async_send(req);
                http::detail::RequestAccess::forget_secrets(req);   // the library's own request: its Authorization and body zeroed once sent (RULES 3.17)
                if (!res) {
                    co_return unexpected(error(res.error()));
                }
                co_return std::move(*res);
            }
        }
    }

    auto token_source::client() const -> http::client {
        http::client base;
        {
            const crypto::detail::KeyUse<detail::SourceState> use(*sgcl::detail::nonnull(_s));
            base = use ? _s->cfg.http : _s->plain;   // closed: the client without the credentials it zeroed
        }
        return client(base);
    }

    namespace detail {
        // What a token's request needs, copied under a use of the gate: the
        // token held while it is valid (unless forced), else the config and
        // the token to refresh from
        struct SourceTake {
            bool closed = false;
            optional<oauth2::token> valid;
            optional<config> cfg;
            oauth2::token current;
        };

        static SourceTake source_take(SourceState& s, bool force) {
            SourceTake out;
            const crypto::detail::KeyUse<SourceState> use(s);
            if (!use) {
                out.closed = true;
            } else if (!force && s.current.valid()) {
                out.valid = s.current;
            } else {
                out.cfg = s.cfg;
                out.current = s.current;
            }
            return out;
        }

        // The new token kept, under a use: false once closed (dropped)
        static bool source_keep(SourceState& s, const oauth2::token& t) {
            const crypto::detail::KeyUse<SourceState> use(s);
            if (!use) {
                return false;
            }
            s.current = t;
            return true;
        }

        static error source_closed() {
            return error(io::error(io::errc::closed, "oauth2", string("the token source is closed")));
        }
    }

    auto token_source::_co_token(tracked_ptr<detail::SourceState> s, bool force) noexcept -> async::task<expected<oauth2::token, error>> {
        auto guard = co_await s->lock.scoped_lock();
        detail::SourceTake taken = detail::source_take(*s, force);
        if (taken.closed) {
            co_return unexpected(detail::source_closed());
        }
        if (taken.valid) {
            co_return std::move(*taken.valid);
        }
        expected<oauth2::token, error> fresh = s->credentials ? co_await taken.cfg->async_client_credentials() : co_await taken.cfg->async_refresh(taken.current);
        taken = detail::SourceTake();   // the copies' secrets zeroed once sent
        if (!fresh) {
            co_return unexpected(fresh.error());
        }
        if (!detail::source_keep(*s, *fresh)) {
            co_return unexpected(detail::source_closed());   // closed while the endpoint answered: the new token not kept, not given
        }
        co_return *fresh;
    }

    void token_source::close() const noexcept {
        // the client secret, the client's credentials and the tokens zeroed,
        // at once or by the refresh copying them beside this; a token asked
        // for after it answers io::errc::closed (DESIGN 1351). The config's
        // client is the program's: its idle connections closed
        detail::SourceState& s = *sgcl::detail::nonnull(_s);
        crypto::detail::close_keys(s);
        s.plain.close_idle_connections();
    }

    token_source config::source(const token& t) const {
        tracked_ptr s = make_tracked<detail::SourceState>();
        s->cfg = *this;
        s->current = t;
        s->plain = http;
        s->plain.credentials.reset();
        return token_source(s);
    }

    token_source config::source() const {
        tracked_ptr s = make_tracked<detail::SourceState>();
        s->cfg = *this;
        s->credentials = true;
        s->plain = http;
        s->plain.credentials.reset();
        return token_source(s);
    }

    http::client token_source::client(const http::client& base) const {
        http::client c = base;
        auto s = _s;
        http::detail::ClientAccess::set_authorization(c, [s](bool refresh) -> async::task<expected<crypto::secret_text, io::error>> {
            auto t = co_await _co_token(s, refresh);
            if (!t) {
                co_return unexpected(t.error().transport() ? *t.error().transport()
                                                           : io::error(std::make_error_code(std::errc::permission_denied), "oauth2", t.error().message()));
            }
            // the field's value, from the token read where it lies, written
            // straight into a secret (DESIGN 1033)
            co_return net::detail::secret_concat({t->token_type.empty() || detail::iequal(t->token_type.as_string_view(), "bearer") ? std::string_view("Bearer") : t->token_type.as_string_view(),
                                                  std::string_view(" "), t->access_token.as_string_view()});
        });
        return c;
    }
}

namespace sgcl::inline v1::net::oauth2 {
    auto error::message() const noexcept -> string {
        if (_transport) {
            return _transport->message();
        }
        // error and error_description are the server's text: escaped
        std::string m;
        sgcl::detail::append_escaped_controls(m, _code.as_string_view());
        if (!_description.empty()) {
            m += ": ";
            sgcl::detail::append_escaped_controls(m, _description.as_string_view());
        }
        return string(m);
    }

    namespace detail {
        string form_of(const vector<pair<string, string>>& fields) {
            net::query_params q;
            for (auto& f : fields) {
                (void)q.add(f.first, f.second);
            }
            return q.to_string();
        }
    }

    namespace detail {
        namespace {
            // The code exchanged (RFC 6749 §4.1.3): the verifier a secret
            // field of the form (RFC 7636 §4.5), the code a plain one (the
            // redirect's query brought it, DESIGN 1608)
            async::task<expected<token, error>> exchange_code(config c, string code, pkce p) noexcept {
                vector<pair<string, string>> f = {{string("grant_type"), string("authorization_code")}, {string("code"), std::move(code)},
                                                  {string("redirect_uri"), c.redirect_url}};
                auto v = co_await post_token(c, c.endpoints.token, std::move(f), false, string("code_verifier"), std::move(p.verifier));
                if (!v) {
                    co_return unexpected(v.error());
                }
                co_return token_of(*v);
            }
        }
    }

    auto config::async_exchange(string code, pkce p) const noexcept -> async::task<expected<token, error>> {
        return detail::exchange_code(*this, std::move(code), std::move(p));
    }
}
