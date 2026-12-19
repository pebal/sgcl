//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/auth.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/status.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/http/detail/parser.h>
#include <src/net/http/detail/wire.h>

#include <sgcl/net/http/auth.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/async/coroutine.h>
#include <src/net/http/detail/auth.h>
#include <sgcl/encoding/base64.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/http/request_state.h>
#include <src/net/http/auth_state.h>
#include <memory>
#include <string>
#include <string_view>

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        void unauthorized(response_writer& w, const vector<string>& challenges) {
            for (auto& c : challenges) {
                w.add_header("WWW-Authenticate", c);
            }
            w.error(status::unauthorized);
        }

        std::string request_target(const RequestImpl& req) {
            if (!req.target.empty()) {
                return std::string(req.target.as_string_view());
            }
            std::string out = "/";
            if (auto u = const_cast<RequestImpl&>(req).url_of()) {
                out.assign(u->path().as_string_view());
                if (u->has_query()) {
                    out += '?';
                    out += u->query().as_string_view();
                }
            }
            return out;
        }

        optional<DigestCredentials> digest_credentials(DigestAuthState& st, const AuthChallenge& c, std::string_view target) {
            auto get = [&](std::string_view n) -> std::string_view {
                auto p = c.param(n);
                return p ? std::string_view(*p) : std::string_view();
            };
            DigestCredentials out;
            if (auto star = c.param("username*")) {
                auto u = decode_ext_value(*star);
                if (!u) {
                    return nullopt;
                }
                out.user = std::move(*u);
            } else if (auto u = c.param("username")) {
                out.user = *u;
            } else {
                return nullopt;
            }
            if (iequal(get("userhash"), "true")) {
                return nullopt;   // never offered: the name cannot be looked up from its hash
            }
            if (get("realm") != st.realm.as_string_view()) {
                return nullopt;
            }
            auto made = st.nonce_time(get("nonce"));
            if (!made) {
                return nullopt;
            }
            out.terms.made_ms = *made;
            const std::string_view algorithm_text = get("algorithm");
            auto algorithm = digest_algorithm(algorithm_text.empty() ? std::string_view("MD5") : algorithm_text);
            if (!algorithm) {
                return nullopt;
            }
            out.terms.algorithm = *algorithm;
            bool offered = false;
            for (auto& a : st.algorithms) {
                offered = offered || (a.hash == algorithm->hash && a.sess == algorithm->sess);
            }
            const std::string_view qop = get("qop");
            if (!offered || !(qop == "auth" || (qop == "auth-int" && st.auth_int))) {
                return nullopt;
            }
            if (get("uri") != target || (c.param("opaque") && get("opaque") != st.opaque.as_string_view())) {
                return nullopt;
            }
            const std::string_view nc_text = get("nc");
            if (nc_text.size() != 8) {
                return nullopt;
            }
            for (char ch : nc_text) {
                const int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
                if (d < 0) {
                    return nullopt;
                }
                out.terms.nc = out.terms.nc * 16 + uint64_t(d);
            }
            if (get("cnonce").empty()) {
                return nullopt;
            }
            return out;
        }

        DigestVerdict check_digest(DigestAuthState& st, DigestInput sent, std::string_view response, const DigestTerms& terms,
                                          std::string_view method, std::string_view target, std::string_view body_hash) {
            DigestVerdict out;
            // an unknown name hashed and compared as a known one (with no
            // password, never let in): its answer takes the same time. The
            // password the program gives is read for HA1 and dies with this
            // frame, its bytes zeroed
            auto password = st.password(string(sent.user));
            const int64_t now = auth_now_ms();
            DigestInput& in = sent;
            in.algorithm = terms.algorithm;
            in.realm = st.realm.as_string_view();
            in.password = password ? password->as_string_view() : std::string_view();
            in.method = method;
            in.uri = target;
            in.body_hash = body_hash;
            const std::string expected = digest_response(in);
            const bool match = crypto::constant_time::equal(span<const byte>(reinterpret_cast<const byte*>(expected.data()), expected.size()),
                                                            span<const byte>(reinterpret_cast<const byte*>(response.data()), response.size()));
            if (!password || !match) {
                return out;
            }
            if (now - terms.made_ms > st.lifetime_ms) {
                out.stale = true;   // the right password on a nonce past its time: a new nonce, no new password
                return out;
            }
            if (!st.take_count(std::string(in.nonce), terms.nc, now)) {
                return out;
            }
            out.ok = true;
            out.user = in.user;
            return out;
        }

        namespace {
            std::string_view param_of(const AuthChallenge& c, std::string_view n) noexcept {
                auto p = c.param(n);
                return p ? std::string_view(*p) : std::string_view();
            }
        }

        DigestVerdict check_digest(DigestAuthState& st, const AuthChallenge& c, std::string_view method, std::string_view target,
                                          std::string_view body_hash) {
            auto cred = digest_credentials(st, c, target);
            if (!cred) {
                return DigestVerdict();
            }
            DigestInput sent;
            sent.user = cred->user;
            sent.nonce = param_of(c, "nonce");
            sent.cnonce = param_of(c, "cnonce");
            sent.nc = param_of(c, "nc");
            sent.qop = param_of(c, "qop");
            return check_digest(st, sent, param_of(c, "response"), cred->terms, method, target, body_hash);
        }

        // rules-lint: ok moved into the first scope's local before the first suspension: empty across the body's read
        async::task<> digest_with_body(tracked_ptr<DigestAuthState> st, Step next, request r, response_writer w, AuthChallenge c, DigestAlgorithm a) {
            auto& req = RequestAccess::impl(r);
            // the request's target (the head limit), across the body's read:
            // counted (RULES 3.6 e, DESIGN 1423)
            const sgcl::detail::CountedString target = [&] {
                const std::string t = request_target(*req);
                return sgcl::detail::CountedString(t.begin(), t.end());
            }();
            // everything but the user's password and the response hash
            // checked before a byte of the body is read: a nonce that is not
            // the server's (its MAC), another realm or uri, reads nothing.
            // The challenge the middleware parsed (the head limit) is moved
            // into a scope that ends before the body's read; what the check
            // after the body reads of it waits across the read, so nothing is
            // parsed again: the terms; the nonce (the server's, its MAC
            // checked: NonceText characters) and the count (8 hex digits),
            // fixed; the user's name, cnonce and response, the peer's within
            // the head limit, counted (RULES 3.6 e, DESIGN 1429). The qop is
            // "auth-int", which the middleware matched to enter here
            DigestTerms terms;
            sgcl::detail::CountedString user;
            sgcl::detail::CountedString cnonce;
            sgcl::detail::CountedString response;
            std::array<char, DigestAuthState::NonceText> nonce;
            std::array<char, 8> nc;
            {
                const AuthChallenge parsed = std::move(c);
                auto cred = digest_credentials(*st, parsed, target);
                const std::string_view sent_nonce = param_of(parsed, "nonce");
                const std::string_view sent_nc = param_of(parsed, "nc");
                // digest_credentials took only a nonce of the server's
                // (NonceText characters) and a count of 8 digits
                if (!cred || sent_nonce.size() != nonce.size() || sent_nc.size() != nc.size()) {
                    unauthorized(w, st->challenges(auth_now_ms(), false));
                    co_return;
                }
                terms = cred->terms;
                user.assign(cred->user.data(), cred->user.size());
                const std::string_view sent_cnonce = param_of(parsed, "cnonce");
                cnonce.assign(sent_cnonce.data(), sent_cnonce.size());
                const std::string_view sent_response = param_of(parsed, "response");
                response.assign(sent_response.data(), sent_response.size());
                std::copy_n(sent_nonce.data(), nonce.size(), nonce.data());
                std::copy_n(sent_nc.data(), nc.size(), nc.data());
            }
            auto bytes = co_await r.async_bytes();
            if (!bytes) {
                w.error(req->body && req->body->error_status() == 413 ? status::content_too_large : status::bad_request);
                co_return;
            }
            const std::string_view body(reinterpret_cast<const char*>(bytes->data()), bytes->size());
            {
                DigestInput sent;
                sent.user = std::string_view(user);
                sent.nonce = std::string_view(nonce.data(), nonce.size());
                sent.cnonce = std::string_view(cnonce);
                sent.nc = std::string_view(nc.data(), nc.size());
                sent.qop = "auth-int";
                const DigestVerdict verdict = check_digest(*st, sent, std::string_view(response), terms, req->method.as_string_view(), target,
                                                           digest_hex(a.hash, body));
                if (!verdict.ok) {
                    unauthorized(w, st->challenges(auth_now_ms(), verdict.stale));
                    co_return;
                }
                req->attach(&AuthUserKey, make_tracked<string>(std::string_view(verdict.user)));
            }
            // the body again, from memory
            auto ends = net::connection::in_memory();
            tracked_ptr wire = make_tracked<Wire>(ends.first);
            wire->preload(body);
            req->body = make_tracked<Body>(wire, BodyFraming{Framing::length, bytes->size()}, 0, false);
            if (auto t = next(r, w)) {
                co_await *t;
            }
        }
    }

    basic_auth::basic_auth(const string& realm, function<bool(const string& user, string_view password)> verify)
    : _s(make_tracked<detail::BasicAuthState>()) {
        _s->realm = realm;
        std::string c = "Basic realm=";
        detail::append_quoted(c, realm.as_string_view());
        c += ", charset=\"UTF-8\"";
        _s->challenge = string(std::string_view(c));
        _s->verify = std::move(verify);
    }

    auto basic_auth::_wrap(detail::Step next) const -> detail::Step {
        return [st = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            auto& req = detail::RequestAccess::impl(r);
            if (auto field = detail::authorization_of(*req)) {
                // the decoded password lives in up->password for the hook's
                // time and is zeroed as the scope ends (DESIGN 761 Q10)
                if (auto up = detail::read_basic(*field)) {
                    const string user(std::string_view(up->user));
                    if (st->verify(user, up->password.as_string_view())) {
                        req->attach(&detail::AuthUserKey, make_tracked<string>(user));
                        return next(r, w);
                    }
                }
            }
            detail::unauthorized(w, vector<string>{st->challenge});
            return nullopt;
        };
    }

    digest_auth::digest_auth(const string& realm, function<optional<crypto::secret_text>(const string& user)> password, const options& o)
    : _s(make_tracked<detail::DigestAuthState>()) {
        if (o.algorithms.empty()) {
            throw invalid_argument("http::digest_auth: no algorithm");
        }
        _s->realm = realm;
        for (auto a : o.algorithms) {
            detail::DigestAlgorithm d;
            d.hash = a == algorithm::md5 || a == algorithm::md5_sess ? detail::DigestHash::md5
                     : a == algorithm::sha256 || a == algorithm::sha256_sess ? detail::DigestHash::sha256
                                                                             : detail::DigestHash::sha512_256;
            d.sess = a == algorithm::md5_sess || a == algorithm::sha256_sess || a == algorithm::sha512_256_sess;
            _s->algorithms.push_back(d);
        }
        _s->auth_int = o.auth_int;
        _s->lifetime_ms = o.nonce_lifetime.milliseconds() > 0 ? o.nonce_lifetime.milliseconds() : 1;
        _s->password = std::move(password);
        crypto::random::fill(_s->key->as_span());
        byte opaque[12];
        crypto::random::fill(span<byte>(opaque, sizeof opaque));
        // rules-lint: ok K6: the digest's opaque, sent in clear
        _s->opaque = encoding::base64::raw_url.encode(span<const byte>(opaque, sizeof opaque));
    }

    auto digest_auth::_wrap(detail::Step next) const -> detail::Step {
        return [st = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            auto& req = detail::RequestAccess::impl(r);
            bool stale = false;
            if (auto field = detail::authorization_of(*req)) {
                auto challenges = detail::parse_challenges(*field);
                if (challenges.size() == 1 && detail::iequal(challenges[0].scheme, "digest")) {
                    auto& c = challenges[0];
                    auto qop = c.param("qop");
                    auto alg = c.param("algorithm");
                    auto a = detail::digest_algorithm(alg ? std::string_view(*alg) : std::string_view("MD5"));
                    if (qop && *qop == "auth-int" && st->auth_int && a) {
                        return detail::digest_with_body(st, next, r, w, std::move(c), *a);
                    }
                    auto verdict = detail::check_digest(*st, c, req->method.as_string_view(), detail::request_target(*req), std::string_view());
                    if (verdict.ok) {
                        req->attach(&detail::AuthUserKey, make_tracked<string>(std::string_view(verdict.user)));
                        return next(r, w);
                    }
                    stale = verdict.stale;
                }
            }
            detail::unauthorized(w, st->challenges(detail::auth_now_ms(), stale));
            return nullopt;
        };
    }
}
