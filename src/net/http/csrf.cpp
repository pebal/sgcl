//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/csrf.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/net/http/cookie.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/session.h>
#include <sgcl/net/http/status.h>
#include <src/crypto/detail/key_gate.h>

#include <sgcl/net/http/csrf.h>
#include <sgcl/encoding/mime.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>
#include <src/net/http/session_state.h>
#include <src/net/http/csrf_state.h>
#include <src/net/detail/secret_base64.h>
#include <sgcl/crypto/secure_zero.h>
#include <memory>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        bool same_origin(const CsrfState& st, const RequestImpl& req) {
            auto origin = HeadersAccess::find(req.fields, "origin");
            auto site = HeadersAccess::find(req.fields, "sec-fetch-site");
            if (site && !trim_ows(*site).empty()) {
                const std::string_view v = trim_ows(*site);
                if (v == "same-origin" || v == "none") {
                    return true;
                }
                return origin && st.trusted_origin(trim_ows(*origin));
            }
            if (!origin) {
                return true;
            }
            const std::string_view o = trim_ows(*origin);
            if (st.trusted_origin(o)) {
                return true;
            }
            const size_t scheme = o.find("://");
            if (scheme == std::string_view::npos) {
                return false;   // "null", or not an origin
            }
            std::string_view host = req.dispatch_host.as_string_view();
            if (host.empty()) {
                host = HeadersAccess::find(req.fields, "host").value_or(std::string_view());
            }
            return !host.empty() && iequal(o.substr(scheme + 3), trim_ows(host));
        }

        // The cookie's value of a random part: the part, ".", its HMAC under
        // the key; "" when the middleware is closed (no key to sign with)
        string csrf_signed(const CsrfState& st, const string& random) {
            array<byte, 32> mac;
            {
                const crypto::detail::KeyUse<const CsrfState> use(st);
                if (!use) {
                    return string();
                }
                mac = crypto::hmac<crypto::sha256>::of(span<const byte>(reinterpret_cast<const byte*>(random.data()), random.size()), st.key->as_span());
            }
            // the MAC's characters index no table (DESIGN 1582): the check
            // below makes the MAC of a random part the request chose, so a
            // coder whose loads its values choose would tell the cookie that
            // holds for it
            char text[net::detail::base64url_secret_size(32)];
            net::detail::encode_base64url_secret(text, span<const byte>(mac.data(), mac.size()));
            string out = string::concat(random, ".", std::string_view(text, sizeof text));
            crypto::detail::secure_zero(text, sizeof text);
            crypto::detail::secure_zero(mac.data(), mac.size());
            return out;
        }

        bool csrf_signature_holds(const CsrfState& st, std::string_view value) {
            const size_t dot = value.find('.');
            if (dot == std::string_view::npos || dot == 0) {
                return false;
            }
            const string expected = csrf_signed(st, string(value.substr(0, dot)));
            if (expected.empty()) {
                return false;   // closed: no cookie holds
            }
            return crypto::constant_time::equal(span<const byte>(reinterpret_cast<const byte*>(expected.data()), expected.size()),
                                                span<const byte>(reinterpret_cast<const byte*>(value.data()), value.size()));
        }

        void csrf_deny(const CsrfState& st, request& r, response_writer& w) {
            if (st.deny) {
                st.deny(r, w);
            } else {
                w.error(status::forbidden);
            }
        }

        string csrf_expected(const CsrfRequest& cr) {
            if (cr.st->kind == 1) {
                auto v = cr.session->find(CsrfSessionKey);
                return v ? *v : string();
            }
            return cr.cookie_token;
        }

        async::task<> csrf_by_form(tracked_ptr<CsrfState> st, Step next, request r, response_writer w, string expected) {
            auto form = co_await r.async_form();
            bool ok = false;
            if (form) {
                RequestAccess::impl(r)->form_read = *form;
                ok = csrf_equal(form->get(st->field).as_string_view(), expected.as_string_view());
            }
            if (!ok) {
                csrf_deny(*st, r, w);
                co_return;
            }
            if (auto t = next(r, w)) {
                co_await *t;
            }
        }
    }

    csrf::csrf(const crypto::secret_bytes& key, const options& o)
    : _s(make_tracked<detail::CsrfState>()) {
        _s->kind = uint8_t(o.kind);
        _s->trusted = o.trusted_origins;
        _s->header = o.header;
        _s->field = o.field;
        _s->cookie = o.cookie;
        _s->key = std::make_unique<crypto::secret_bytes>(key.clone());
        _s->deny = o.deny;
    }

    void csrf::close() noexcept {
        crypto::detail::close_keys(*sgcl::detail::nonnull(_s));
    }

    auto csrf::token(const request& req) -> string {
        auto cr = detail::RequestAccess::impl(req)->attachment(&detail::CsrfKey).template as<detail::CsrfRequest>();
        if (!cr || cr->st->kind == 0) {
            return string();
        }
        if (!cr->token.empty()) {
            return cr->token;
        }
        if (cr->st->kind == 1) {
            if (auto v = cr->session->find(detail::CsrfSessionKey)) {
                cr->token = *v;
            } else {
                cr->token = detail::csrf_random();
                cr->session->values.push_back(pair<string, string>(string(detail::CsrfSessionKey), cr->token));
                cr->session->changed = true;
            }
            return cr->token;
        }
        if (!cr->cookie_token.empty()) {
            cr->token = cr->cookie_token;
            return cr->token;
        }
        cr->token = detail::csrf_signed(*cr->st, detail::csrf_random());
        if (cr->token.empty()) {
            return cr->token;   // closed: no token, no cookie
        }
        if (!cr->writer->head_sent) {
            cookie c(cr->st->cookie, cr->token);
            c.path = "/";
            c.secure = true;
            c.http_only = true;
            c.same_site = "Lax";
            cr->writer->fields.add("Set-Cookie", c.to_string());
        }
        return cr->token;
    }

    auto csrf::_wrap(detail::Step next) const -> detail::Step {
        return [st = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            auto& req = detail::RequestAccess::impl(r);
            if (st->closed()) {
                // closed (close()): every unsafe request refused, as a check
                // that fails is; a safe one passes as before, without a token
                if (!detail::safe_method(req->method.as_string_view())) {
                    detail::csrf_deny(*st, r, w);
                    return nullopt;
                }
                return next(r, w);
            }
            if (st->kind != 0) {
                tracked_ptr cr = make_tracked<detail::CsrfRequest>();
                cr->st = st;
                cr->writer = detail::WriterAccess::impl(w);
                if (st->kind == 1) {
                    cr->session = req->attachment(&detail::SessionKey).template as<detail::SessionState>();
                    if (!cr->session) {
                        throw logic_error("http::csrf: synchronizer tokens need a sessions middleware before csrf");
                    }
                } else if (auto c = detail::request_cookie(req->fields, st->cookie.as_string_view()); c && detail::csrf_signature_holds(*st, c->as_string_view())) {
                    cr->cookie_token = *c;
                }
                req->attach(&detail::CsrfKey, cr);
                if (!detail::safe_method(req->method.as_string_view())) {
                    if (!detail::same_origin(*st, *req)) {
                        detail::csrf_deny(*st, r, w);
                        return nullopt;
                    }
                    const string expected = detail::csrf_expected(*cr);
                    if (auto sent = detail::HeadersAccess::find(req->fields, st->header.as_string_view())) {
                        if (!detail::csrf_equal(detail::trim_ows(*sent), expected.as_string_view())) {
                            detail::csrf_deny(*st, r, w);
                            return nullopt;
                        }
                        return next(r, w);
                    }
                    if (encoding::mime::essence_of(req->fields.get("Content-Type")) == "application/x-www-form-urlencoded" && !expected.empty()) {
                        return detail::csrf_by_form(st, next, r, w, expected);
                    }
                    detail::csrf_deny(*st, r, w);
                    return nullopt;
                }
                return next(r, w);
            }
            if (!detail::safe_method(req->method.as_string_view()) && !detail::same_origin(*st, *req)) {
                detail::csrf_deny(*st, r, w);
                return nullopt;
            }
            return next(r, w);
        };
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        string csrf_random() {
            // the token's characters from the constant-time coder (DESIGN
            // 1582); the random bytes zeroed after
            byte raw[32];
            crypto::random::fill(span<byte>(raw, sizeof raw));
            string out = net::detail::base64url_text(raw);
            crypto::detail::secure_zero(raw, sizeof raw);
            return out;
        }
    }
}
