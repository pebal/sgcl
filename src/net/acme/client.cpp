//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/acme/client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/io/error.h>
#include <sgcl/net/acme/error.h>
#include <sgcl/net/acme/key.h>
#include <sgcl/net/acme/types.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/url.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <src/crypto/detail/key_gate.h>

#include <sgcl/net/acme/client.h>
#include <src/net/acme/detail/parse.h>
#include <src/net/acme/detail/jws_verify.h>   // b64_decode_secret: the EAB's MAC key into a secret_bytes
#include <sgcl/txt/idna.h>
#include <src/net/acme/key_state.h>
#include <src/net/tls_state.h>
#include <src/net/acme/client_state.h>
#include <src/net/http/detail/client_use.h>
#include <src/net/detail/url_text.h>
#include <sgcl/encoding/pem.h>
#include <charconv>
#include <mutex>
#include <string>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::acme {
    namespace detail {
        duration retry_after_of(const http::headers& h) noexcept {
            string v = h.get(string("Retry-After"));
            if (v.empty()) {
                return duration::zero();
            }
            std::string_view s = v.as_string_view();
            uint64_t n = 0;
            auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
            if (ec == std::errc() && p == s.data() + s.size()) {
                return n > 86400ull * 365 ? duration(365 * 24 * hour) : duration(int64_t(n) * second);
            }
            if (auto t = h.date(string("Retry-After"))) {
                int64_t d = t->unix_seconds() - time::now().unix_seconds();
                return d <= 0 ? duration::zero() : d > 86400ll * 365 ? duration(365 * 24 * hour) : duration(d * second);
            }
            return duration::zero();
        }

        string resolved(const string& base, const string& ref) noexcept {
            if (ref.empty()) {
                return ref;
            }
            auto b = net::url::parse(base);
            if (!b) {
                return ref;
            }
            auto r = b->resolve(ref);
            return r ? r->to_string() : ref;
        }

        vector<string> links_of(const http::headers& h, std::string_view rel, const string& base) noexcept {
            vector<string> out;
            for (const string& field : h.get_all(string("Link"))) {
                std::string_view v = field.as_string_view();
                size_t at = 0;
                while (at < v.size()) {
                    size_t lt = v.find('<', at);
                    if (lt == std::string_view::npos) {
                        break;
                    }
                    size_t gt = v.find('>', lt);
                    if (gt == std::string_view::npos) {
                        break;
                    }
                    std::string_view target = v.substr(lt + 1, gt - lt - 1);
                    size_t next = v.find('<', gt);
                    std::string_view params = v.substr(gt + 1, next == std::string_view::npos ? std::string_view::npos : next - gt - 1);
                    // the parameters up to the next link: rel among them
                    size_t r = 0;
                    bool match = false;
                    while ((r = params.find("rel", r)) != std::string_view::npos) {
                        size_t eq = params.find_first_not_of(" \t", r + 3);
                        if (eq == std::string_view::npos || params[eq] != '=') {
                            r += 3;
                            continue;
                        }
                        size_t val = params.find_first_not_of(" \t", eq + 1);
                        if (val == std::string_view::npos) {
                            break;
                        }
                        std::string_view name;
                        if (params[val] == '"') {
                            size_t close = params.find('"', val + 1);
                            name = params.substr(val + 1, close == std::string_view::npos ? std::string_view::npos : close - val - 1);
                        } else {
                            size_t end = params.find_first_of(" \t;,", val);
                            name = params.substr(val, end == std::string_view::npos ? std::string_view::npos : end - val);
                        }
                        // a rel may list several relations, space-separated
                        size_t w = 0;
                        while (w < name.size()) {
                            size_t sp = name.find(' ', w);
                            std::string_view one = name.substr(w, sp == std::string_view::npos ? std::string_view::npos : sp - w);
                            if (one.size() == rel.size() && http::detail::iequal(one, rel)) {
                                match = true;
                            }
                            if (sp == std::string_view::npos) {
                                break;
                            }
                            w = sp + 1;
                        }
                        break;
                    }
                    if (match) {
                        out.push_back(resolved(base, string(target)));
                    }
                    if (next == std::string_view::npos) {
                        break;
                    }
                    at = next;
                }
            }
            return out;
        }

        io::error problem_error(const problem& p, const char* op, duration retry_after) noexcept {
            std::string what(p.detail.as_string_view());
            for (auto& s : p.subproblems) {
                what += what.empty() ? "" : "; ";
                if (!s.identifier.value.empty()) {
                    what += std::string(s.identifier.value.as_string_view()) + ": ";
                }
                what += std::string(s.detail.as_string_view());
            }
            if (retry_after > duration::zero()) {
                what += (what.empty() ? "" : " ") + std::string("(retry after ") + std::to_string(whole_seconds(retry_after)) + " s)";
            }
            return acme_error(p.code() == errc::unknown_problem ? errc::unknown_problem : p.code(), op, string(what));
        }

        // A request of a client whose manager closed it: its HTTP
        // credentials zeroed, nothing sent
        static io::error http_closed(const ClientState& s) {
            return io::error(io::errc::closed, "acme", net::detail::url_in_message(s.directory_url));   // no userinfo into a message (RULES 4)
        }

        void close_http_settings(ClientState& s) noexcept {
            http::detail::close_settings(*http::detail::ClientAccess::pool(s.http), *s.cfg);
        }

        async::task<expected<Reply, io::error>> co_get(tracked_ptr<ClientState> s, string url, const char* op) noexcept {
            http::request req(string("GET"), url);
            req.set_header(string("User-Agent"), s->user_agent);
            for (int attempt = 0;; ++attempt) {
                auto sent = http::detail::send_with(s->cfg, http::detail::ClientAccess::pool(s->http), req);
                if (!sent) {
                    co_return unexpected(http_closed(*s));
                }
                auto res = co_await std::move(*sent);
                if (!res) {
                    co_return unexpected(res.error());
                }
                Reply r;
                r.status = res->status();
                r.headers = res->headers();
                r.retry_after = retry_after_of(r.headers);
                s->keep_nonce(r.headers.get(string("Replay-Nonce")));
                auto body = co_await res->async_text();
                if (!body) {
                    co_return unexpected(body.error());
                }
                r.body = *body;
                if (r.status >= 400) {
                    problem p;
                    if (auto j = json::parse(r.body)) {
                        if (auto pp = parse_problem(*j)) {
                            p = *pp;
                        }
                    }
                    if (p.type.empty()) {
                        p.type = string("about:blank");
                        p.detail = string::concat("HTTP ", string(std::to_string(r.status)));
                    }
                    if ((p.code() == errc::rate_limited || r.status == 503) && r.retry_after > duration::zero() && r.retry_after <= s->max_retry_after && attempt < 3) {
                        co_await async::sleep(r.retry_after);
                        continue;
                    }
                    co_return unexpected(problem_error(p, op, r.retry_after));
                }
                co_return r;
            }
        }

        async::task<expected<acme::directory, io::error>> co_directory(tracked_ptr<ClientState> s) noexcept {
            {
                std::lock_guard<std::mutex> g(s->lock);
                if (s->dir) {
                    co_return *s->dir;
                }
            }
            auto r = co_await co_get(s, s->directory_url, "acme directory");
            if (!r) {
                co_return unexpected(r.error());
            }
            auto j = parse_json(r->body);
            if (!j) {
                co_return unexpected(j.error());
            }
            auto d = parse_directory(*j);
            if (!d) {
                co_return unexpected(d.error());
            }
            d->new_nonce = resolved(s->directory_url, d->new_nonce);
            d->new_account = resolved(s->directory_url, d->new_account);
            d->new_order = resolved(s->directory_url, d->new_order);
            d->new_authz = resolved(s->directory_url, d->new_authz);
            d->revoke_cert = resolved(s->directory_url, d->revoke_cert);
            d->key_change = resolved(s->directory_url, d->key_change);
            d->renewal_info = resolved(s->directory_url, d->renewal_info);
            std::lock_guard<std::mutex> g(s->lock);
            s->dir = *d;
            co_return *d;
        }

        async::task<expected<string, io::error>> co_nonce(tracked_ptr<ClientState> s) noexcept {
            if (auto n = s->take_nonce()) {
                co_return *n;
            }
            auto d = co_await co_directory(s);
            if (!d) {
                co_return unexpected(d.error());
            }
            http::request req(string("HEAD"), d->new_nonce);
            req.set_header(string("User-Agent"), s->user_agent);
            auto sent = http::detail::send_with(s->cfg, http::detail::ClientAccess::pool(s->http), req);
            if (!sent) {
                co_return unexpected(http_closed(*s));
            }
            auto res = co_await std::move(*sent);
            if (!res) {
                co_return unexpected(res.error());
            }
            string n = res->header(string("Replay-Nonce"));
            if (n.empty()) {
                co_return unexpected(acme_error(errc::malformed_response, "acme new-nonce", string("no Replay-Nonce in the answer of newNonce")));
            }
            co_return n;
        }

        async::task<expected<Reply, io::error>> co_post(tracked_ptr<ClientState> s, string url, string payload, Signer signer, const char* op,
                                                               tracked_ptr<const KeyState> key_override, string accept) noexcept {
            int bad_nonces = 0;
            int waits = 0;
            for (;;) {
                auto nonce = co_await co_nonce(s);
                if (!nonce) {
                    co_return unexpected(nonce.error());
                }
                account_key key = s->current_key();
                const KeyState& ks = key_override ? *key_override : KeyAccess::state(key);
                string kid = signer == Signer::account ? s->current_kid() : string();
                if (signer == Signer::account && kid.empty()) {
                    co_return unexpected(acme_error(errc::account_does_not_exist, op, string("no account: register_account first, or options::account_url")));
                }
                auto body = request_jws(ks, header(ks, kid, *nonce, url), payload, op);
                if (!body) {
                    co_return unexpected(body.error());
                }
                http::request req(string("POST"), url);
                req.set_header(string("Content-Type"), string("application/jose+json"));
                req.set_header(string("User-Agent"), s->user_agent);
                if (!accept.empty()) {
                    req.set_header(string("Accept"), accept);
                }
                req.set_body(*body);
                auto sent = http::detail::send_with(s->cfg, http::detail::ClientAccess::pool(s->http), req);
                if (!sent) {
                    co_return unexpected(http_closed(*s));
                }
                auto res = co_await std::move(*sent);
                if (!res) {
                    co_return unexpected(res.error());
                }
                Reply r;
                r.status = res->status();
                r.headers = res->headers();
                r.retry_after = retry_after_of(r.headers);
                s->keep_nonce(r.headers.get(string("Replay-Nonce")));
                auto text = co_await res->async_text();
                if (!text) {
                    co_return unexpected(text.error());
                }
                r.body = *text;
                if (r.status >= 400) {
                    problem p;
                    if (auto j = json::parse(r.body)) {
                        if (auto pp = parse_problem(*j)) {
                            p = *pp;
                        }
                    }
                    if (p.type.empty()) {
                        p.type = string("about:blank");
                        p.detail = string::concat("HTTP ", string(std::to_string(r.status)));
                    }
                    if (p.code() == errc::bad_nonce && bad_nonces < s->bad_nonce_retries) {
                        ++bad_nonces;
                        continue;   // the answer's nonce is in the pool now
                    }
                    if ((p.code() == errc::rate_limited || r.status == 503) && r.retry_after > duration::zero() && r.retry_after <= s->max_retry_after && waits < 3) {
                        ++waits;
                        co_await async::sleep(r.retry_after);
                        continue;
                    }
                    co_return unexpected(problem_error(p, op, r.retry_after));
                }
                r.location = resolved(url, r.headers.get(string("Location")));
                auto up = links_of(r.headers, "up", url);
                if (!up.empty()) {
                    r.link_up = up[0];
                }
                r.alternates = links_of(r.headers, "alternate", url);
                co_return r;
            }
        }

        expected<json, io::error> body_json(const Reply& r, const char* op) noexcept {
            auto j = json::parse(r.body);
            if (!j) {
                return unexpected(acme_error(errc::malformed_response, op, string::concat("a body that is not JSON: ", j.error().message())));
            }
            return std::move(*j);
        }

        json strings_json(const vector<string>& v) noexcept {
            auto b = json::array({});
            for (auto& x : v) {
                b = b.push_back(json(x));
            }
            return b;
        }

        async::task<expected<account, io::error>> co_register(tracked_ptr<ClientState> s, account_options o) noexcept {
            const char* op = "acme new-account";
            auto d = co_await co_directory(s);
            if (!d) {
                co_return unexpected(d.error());
            }
            vector<json::member> members;
            json payload = json::object({});
            if (!o.contact.empty()) {
                payload = payload.set(string("contact"), strings_json(o.contact));
            }
            if (o.terms_agreed) {
                payload = payload.set(string("termsOfServiceAgreed"), json(true));
            }
            if (o.only_return_existing) {
                payload = payload.set(string("onlyReturnExisting"), json(true));
            }
            if (o.external_account) {
                // the MAC key decoded (unpadded or padded base64url) into a secret_bytes of this frame, read by the
                // HMAC of the binding alone and zeroed when the frame ends
                // rules-lint: ok K6: decoded by ct_text in jws_verify.cpp (DESIGN 1582), its body in another unit
                auto mac = b64_decode_secret(o.external_account->hmac_key.as_string_view());
                if (!mac || o.external_account->key_id.empty()) {
                    co_return unexpected(acme_error(errc::malformed, op, string("an external account binding without a key id, or whose HMAC key is not base64url")));
                }
                account_key key = s->current_key();
                string eab_jws = eab(KeyAccess::state(key), o.external_account->key_id, span<const byte>(*mac), d->new_account);
                payload = payload.set(string("externalAccountBinding"), *json::parse(eab_jws));
            } else if (d->external_account_required && !o.only_return_existing) {
                co_return unexpected(acme_error(errc::external_account_required, op, string("the CA requires an external account binding (account_options::external_account)")));
            }
            auto r = co_await co_post(s, d->new_account, payload.to_string(), Signer::jwk, op);
            if (!r) {
                co_return unexpected(r.error());
            }
            if (r->location.empty()) {
                co_return unexpected(acme_error(errc::malformed_response, op, string("no Location of the account")));
            }
            auto j = body_json(*r, op);
            if (!j) {
                co_return unexpected(j.error());
            }
            auto a = with_op(parse_account(*j, r->location), op);
            if (!a) {
                co_return unexpected(a.error());
            }
            s->set_kid(r->location);
            co_return *a;
        }

        async::task<expected<string, io::error>> co_kid(tracked_ptr<ClientState> s) noexcept {
            string kid = s->current_kid();
            if (!kid.empty()) {
                co_return kid;
            }
            account_options o;
            o.only_return_existing = true;
            auto a = co_await co_register(s, o);
            if (!a) {
                co_return unexpected(a.error());
            }
            co_return a->url;
        }

        async::task<expected<account, io::error>> co_account_post(tracked_ptr<ClientState> s, string payload, const char* op) noexcept {
            auto kid = co_await co_kid(s);
            if (!kid) {
                co_return unexpected(kid.error());
            }
            auto r = co_await co_post(s, *kid, payload, Signer::account, op);
            if (!r) {
                co_return unexpected(r.error());
            }
            auto j = body_json(*r, op);
            if (!j) {
                co_return unexpected(j.error());
            }
            co_return with_op(parse_account(*j, *kid), op);
        }

        async::task<expected<void, io::error>> co_change_key(tracked_ptr<ClientState> s, account_key next) noexcept {
            const char* op = "acme key-change";
            auto d = co_await co_directory(s);
            if (!d) {
                co_return unexpected(d.error());
            }
            if (d->key_change.empty()) {
                co_return unexpected(acme_error(errc::unsupported, op, string("the directory has no keyChange")));
            }
            auto kid = co_await co_kid(s);
            if (!kid) {
                co_return unexpected(kid.error());
            }
            account_key old = s->current_key();
            const KeyState& nk = KeyAccess::state(next);
            json inner_header = json::object({{"jwk", nk.jwk_value}, {"url", d->key_change}});
            string inner_payload = json::object({{"account", *kid}, {"oldKey", KeyAccess::state(old).jwk_value}}).to_string();
            auto inner = request_jws(nk, inner_header, inner_payload, op);
            if (!inner) {
                co_return unexpected(inner.error());
            }
            auto r = co_await co_post(s, d->key_change, *inner, Signer::account, op);
            if (!r) {
                co_return unexpected(r.error());
            }
            std::lock_guard<std::mutex> g(s->lock);
            s->key = next;
            co_return expected<void, io::error>();
        }

        expected<identifier, io::error> identifier_of_name(const string& name, const char* op) noexcept {
            std::string_view v = name.as_string_view();
            if (!v.empty() && v.back() == '.') {
                v.remove_suffix(1);
            }
            if (v.empty()) {
                return unexpected(acme_error(errc::rejected_identifier, op, string("an empty name")));
            }
            std::string_view host = v;
            if (host.size() > 1 && host.front() == '[' && host.back() == ']') {
                host = host.substr(1, host.size() - 2);
            }
            if (auto a = net::ip_address::parse(string(host)); a && a->zone().empty()) {
                return identifier{string("ip"), a->to_string()};
            }
            bool wildcard = v.size() > 2 && v.substr(0, 2) == "*.";
            std::string_view rest = wildcard ? v.substr(2) : v;
            bool ascii = true;
            for (unsigned char c : rest) {
                ascii &= c < 0x80;
            }
            std::string out;
            if (ascii) {
                out.assign(rest);
                for (char& c : out) {
                    if (c >= 'A' && c <= 'Z') {
                        c = char(c - 'A' + 'a');
                    }
                }
            } else {
                auto a = txt::idna::to_ascii(string(rest), txt::idna::options::whatwg());
                if (!a) {
                    return unexpected(acme_error(errc::rejected_identifier, op, string::concat("a name IDNA refuses: ", name)));
                }
                out.assign(a->as_string_view());
            }
            for (char c : out) {
                if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.')) {
                    return unexpected(acme_error(errc::rejected_identifier, op, string::concat("a name with a character a DNS name has not: ", name)));
                }
            }
            // labels of 1 to 63 characters, none starting or ending with a hyphen (RFC 1123 §2.1)
            bool labels_ok = !out.empty() && out.size() <= 253;
            for (size_t at = 0; labels_ok && at <= out.size();) {
                size_t dot = out.find('.', at);
                size_t end = dot == std::string::npos ? out.size() : dot;
                labels_ok = end > at && end - at <= 63 && out[at] != '-' && out[end - 1] != '-';
                if (dot == std::string::npos) {
                    break;
                }
                at = dot + 1;
            }
            if (!labels_ok) {
                return unexpected(acme_error(errc::rejected_identifier, op, string::concat("not a DNS name: ", name)));
            }
            return identifier{string("dns"), string(wildcard ? "*." + out : out)};
        }

        async::task<expected<order, io::error>> co_new_order(tracked_ptr<ClientState> s, vector<string> names, order_options o) noexcept {
            const char* op = "acme new-order";
            if (names.empty()) {
                co_return unexpected(acme_error(errc::malformed, op, string("an order of no names")));
            }
            auto d = co_await co_directory(s);
            if (!d) {
                co_return unexpected(d.error());
            }
            auto kid = co_await co_kid(s);
            if (!kid) {
                co_return unexpected(kid.error());
            }
            auto ids = json::array({});
            for (auto& n : names) {
                auto id = identifier_of_name(n, op);
                if (!id) {
                    co_return unexpected(id.error());
                }
                ids = ids.push_back(identifier_json(*id));
            }
            json payload = json::object({{"identifiers", ids}});
            if (o.not_before) {
                payload = payload.set(string("notBefore"), json(o.not_before->format(time::rfc3339)));
            }
            if (o.not_after) {
                payload = payload.set(string("notAfter"), json(o.not_after->format(time::rfc3339)));
            }
            if (!o.replaces.empty()) {
                if (d->renewal_info.empty()) {
                    co_return unexpected(acme_error(errc::unsupported, op, string("replaces: the directory has no renewalInfo (RFC 9773)")));
                }
                payload = payload.set(string("replaces"), json(o.replaces));
            }
            if (!o.profile.empty()) {
                payload = payload.set(string("profile"), json(o.profile));
            }
            auto r = co_await co_post(s, d->new_order, payload.to_string(), Signer::account, op);
            if (!r) {
                co_return unexpected(r.error());
            }
            if (r->location.empty()) {
                co_return unexpected(acme_error(errc::malformed_response, op, string("no Location of the order")));
            }
            auto j = body_json(*r, op);
            if (!j) {
                co_return unexpected(j.error());
            }
            auto out = with_op(parse_order(*j, r->location), op);
            if (out) {
                out->retry_after = r->retry_after;
                for (auto& a : out->authorizations) {
                    a = resolved(r->location, a);
                }
                out->finalize = resolved(r->location, out->finalize);
                out->certificate = resolved(r->location, out->certificate);
            }
            co_return out;
        }

        async::task<expected<order, io::error>> co_get_order(tracked_ptr<ClientState> s, string url) noexcept {
            const char* op = "acme order";
            auto kid = co_await co_kid(s);
            if (!kid) {
                co_return unexpected(kid.error());
            }
            auto r = co_await co_post(s, url, string(), Signer::account, op);
            if (!r) {
                co_return unexpected(r.error());
            }
            auto j = body_json(*r, op);
            if (!j) {
                co_return unexpected(j.error());
            }
            auto out = with_op(parse_order(*j, url), op);
            if (out) {
                out->retry_after = r->retry_after;
                for (auto& a : out->authorizations) {
                    a = resolved(url, a);
                }
                out->finalize = resolved(url, out->finalize);
                out->certificate = resolved(url, out->certificate);
            }
            co_return out;
        }

        async::task<expected<authorization, io::error>> co_get_authorization(tracked_ptr<ClientState> s, string url, duration* retry_after) noexcept {
            const char* op = "acme authorization";
            auto kid = co_await co_kid(s);
            if (!kid) {
                co_return unexpected(kid.error());
            }
            auto r = co_await co_post(s, url, string(), Signer::account, op);
            if (!r) {
                co_return unexpected(r.error());
            }
            if (retry_after) {
                *retry_after = r->retry_after;
            }
            auto j = body_json(*r, op);
            if (!j) {
                co_return unexpected(j.error());
            }
            auto out = with_op(parse_authorization(*j, url), op);
            if (out) {
                for (auto& c : out->challenges) {
                    c.url = resolved(url, c.url);
                }
            }
            co_return out;
        }

        async::task<expected<challenge, io::error>> co_challenge_post(tracked_ptr<ClientState> s, string url, string payload, const char* op) noexcept {
            auto kid = co_await co_kid(s);
            if (!kid) {
                co_return unexpected(kid.error());
            }
            auto r = co_await co_post(s, url, payload, Signer::account, op);
            if (!r) {
                co_return unexpected(r.error());
            }
            auto j = body_json(*r, op);
            if (!j) {
                co_return unexpected(j.error());
            }
            auto out = with_op(parse_challenge(*j), op);
            if (out) {
                out->url = resolved(url, out->url);
            }
            co_return out;
        }

        async::task<expected<authorization, io::error>> co_wait_authorization(tracked_ptr<ClientState> s, string url) noexcept {
            const char* op = "acme authorization";
            const time_point deadline = sgcl::clock::now() + s->poll_timeout;
            for (;;) {
                duration ra = duration::zero();
                auto a = co_await co_get_authorization(s, url, &ra);
                if (!a) {
                    co_return unexpected(a.error());
                }
                if (a->status == status::valid) {
                    co_return *a;
                }
                if (a->status != status::pending) {
                    std::string what = std::string(a->identifier.value.as_string_view()) + ": the authorization is " + to_string(a->status);
                    for (auto& c : a->challenges) {
                        if (c.error) {
                            what += std::string("; ") + std::string(c.type.as_string_view()) + ": " + std::string(c.error->detail.as_string_view());
                        }
                    }
                    co_return unexpected(acme_error(errc::authorization_invalid, op, string(what)));
                }
                duration pause = poll_pause(ra, s->poll_interval);
                if (sgcl::clock::now() + pause > deadline) {
                    co_return unexpected(poll_timed_out(op, url));
                }
                co_await async::sleep(pause);
            }
        }

        async::task<expected<order, io::error>> co_wait_order(tracked_ptr<ClientState> s, string url) noexcept {
            const char* op = "acme order";
            const time_point deadline = sgcl::clock::now() + s->poll_timeout;
            for (;;) {
                auto o = co_await co_get_order(s, url);
                if (!o) {
                    co_return unexpected(o.error());
                }
                if (o->status == status::ready || o->status == status::valid) {
                    co_return *o;
                }
                if (o->status == status::invalid) {
                    std::string what = "the order is invalid";
                    if (o->error) {
                        what += ": " + std::string(problem_error(*o->error, op, duration::zero()).path().as_string_view());
                    }
                    co_return unexpected(acme_error(errc::order_invalid, op, string(what)));
                }
                duration pause = poll_pause(o->retry_after, s->poll_interval);
                if (sgcl::clock::now() + pause > deadline) {
                    co_return unexpected(poll_timed_out(op, url));
                }
                co_await async::sleep(pause);
            }
        }

        async::task<expected<order, io::error>> co_finalize(tracked_ptr<ClientState> s, order o, crypto::x509::certificate_request csr) noexcept {
            const char* op = "acme finalize";
            if (o.finalize.empty()) {
                co_return unexpected(acme_error(errc::malformed, op, string("an order without its finalize URL")));
            }
            auto kid = co_await co_kid(s);
            if (!kid) {
                co_return unexpected(kid.error());
            }
            string payload = json::object({{"csr", b64(csr.raw())}}).to_string();
            auto r = co_await co_post(s, o.finalize, payload, Signer::account, op);
            if (!r) {
                co_return unexpected(r.error());
            }
            auto j = body_json(*r, op);
            if (!j) {
                co_return unexpected(j.error());
            }
            auto now = with_op(parse_order(*j, o.url), op);
            if (!now) {
                co_return unexpected(now.error());
            }
            if (now->status == status::valid) {
                now->certificate = resolved(o.url, now->certificate);
                co_return *now;
            }
            if (now->status == status::invalid) {
                std::string what = "the order is invalid";
                if (now->error) {
                    what += ": " + std::string(problem_error(*now->error, op, duration::zero()).path().as_string_view());
                }
                co_return unexpected(acme_error(errc::order_invalid, op, string(what)));
            }
            if (r->retry_after > duration::zero()) {
                co_await async::sleep(poll_pause(r->retry_after, s->poll_interval));
            }
            auto done = co_await co_wait_order(s, o.url);
            if (done && done->status != status::valid) {
                // ready again after a finalize: the CA did not take the CSR
                co_return unexpected(acme_error(errc::order_invalid, op, string("the order is ready again after its finalize")));
            }
            co_return done;
        }

        async::task<expected<certificate_chain, io::error>> co_certificate(tracked_ptr<ClientState> s, string url) noexcept {
            const char* op = "acme certificate";
            auto kid = co_await co_kid(s);
            if (!kid) {
                co_return unexpected(kid.error());
            }
            auto r = co_await co_post(s, url, string(), Signer::account, op, {}, string("application/pem-certificate-chain"));
            if (!r) {
                co_return unexpected(r.error());
            }
            certificate_chain c;
            c.pem = r->body;
            c.alternates = r->alternates;
            auto blocks = encoding::pem::parse_all(c.pem);
            if (!blocks) {
                co_return unexpected(acme_error(errc::malformed_response, op, string::concat("a certificate chain that is not PEM: ", blocks.error().message())));
            }
            for (auto& b : *blocks) {
                if (b.type() != "CERTIFICATE") {
                    co_return unexpected(acme_error(errc::malformed_response, op, string("a block of the chain that is not a CERTIFICATE")));
                }
                auto cert = crypto::x509::certificate::parse(b.bytes().as_slice());
                if (!cert) {
                    co_return unexpected(acme_error(errc::malformed_response, op, string::concat("a certificate of the chain does not parse: ", cert.error().message())));
                }
                c.certificates.push_back(std::move(*cert));
            }
            if (c.certificates.empty()) {
                co_return unexpected(acme_error(errc::malformed_response, op, string("an empty certificate chain")));
            }
            co_return c;
        }

        async::task<expected<void, io::error>> co_revoke(tracked_ptr<ClientState> s, crypto::x509::certificate cert, revocation_reason reason,
                                                                tracked_ptr<const KeyState> certificate_key) noexcept {
            const char* op = "acme revoke-cert";
            auto d = co_await co_directory(s);
            if (!d) {
                co_return unexpected(d.error());
            }
            if (d->revoke_cert.empty()) {
                co_return unexpected(acme_error(errc::unsupported, op, string("the directory has no revokeCert")));
            }
            json payload = json::object({{"certificate", b64(cert.raw())}});
            if (reason != revocation_reason::unspecified) {
                payload = payload.set(string("reason"), json(int64_t(reason)));
            }
            if (!certificate_key) {
                auto kid = co_await co_kid(s);
                if (!kid) {
                    co_return unexpected(kid.error());
                }
            }
            auto r = co_await co_post(s, d->revoke_cert, payload.to_string(), certificate_key ? Signer::jwk : Signer::account, op, certificate_key);
            if (!r) {
                co_return unexpected(r.error());
            }
            co_return expected<void, io::error>();
        }

        expected<string, io::error> renewal_id_of(const crypto::x509::certificate& cert) noexcept {
            const auto& aki = cert.authority_key_id();
            if (aki.empty()) {
                return unexpected(acme_error(errc::malformed, "acme renewal-info", string("a certificate without an authorityKeyIdentifier")));
            }
            return string::concat(b64(aki.as_slice()), ".", b64(cert.serial_number().as_slice()));
        }

        async::task<expected<renewal_info, io::error>> co_renewal_info(tracked_ptr<ClientState> s, crypto::x509::certificate cert) noexcept {
            const char* op = "acme renewal-info";
            auto d = co_await co_directory(s);
            if (!d) {
                co_return unexpected(d.error());
            }
            if (d->renewal_info.empty()) {
                co_return unexpected(acme_error(errc::unsupported, op, string("the directory has no renewalInfo (RFC 9773)")));
            }
            auto id = renewal_id_of(cert);
            if (!id) {
                co_return unexpected(id.error());
            }
            // rules-lint: ok short: the CA directory's renewalInfo URL
            std::string base(d->renewal_info.as_string_view());
            if (base.empty() || base.back() != '/') {
                base += '/';
            }
            auto r = co_await co_get(s, string(base + std::string(id->as_string_view())), op);
            if (!r) {
                co_return unexpected(r.error());
            }
            auto j = body_json(*r, op);
            if (!j) {
                co_return unexpected(j.error());
            }
            auto info = with_op(parse_renewal_info(*j), op);
            if (info) {
                info->retry_after = r->retry_after;
            }
            co_return info;
        }

        string reverse_name(const net::ip_address& a) {
            auto b = a.bytes();
            std::string out;
            if (a.is_v4()) {
                for (int i = 15; i >= 12; --i) {
                    out += std::to_string(int(b[i])) + ".";
                }
                out += "in-addr.arpa";
            } else {
                static const char hex[] = "0123456789abcdef";
                for (int i = 15; i >= 0; --i) {
                    out += hex[b[i] & 15];
                    out += '.';
                    out += hex[b[i] >> 4];
                    out += '.';
                }
                out += "ip6.arpa";
            }
            return string(out);
        }

        expected<tls::identity, io::error> alpn_identity(const string& key_authorization, const string& name) {
            auto key = crypto::p256::private_key::generate();
            crypto::x509::certificate_template t;
            t.common_name = string();
            if (auto a = net::ip_address::parse(name)) {
                crypto::x509::ip_address ip;
                auto b = a->bytes();
                const size_t from = a->is_v4() ? 12 : 0;
                ip.size = uint8_t(16 - from);
                for (size_t i = from; i < 16; ++i) {
                    ip.bytes[i - from] = byte(b[i]);
                }
                t.ip_addresses.push_back(ip);
            } else {
                t.dns_names.push_back(name);
            }
            auto now = time::now();
            t.not_before = now - 24 * hour;
            t.not_after = now + 7 * 24 * hour;
            auto h = crypto::sha256::of(bytes_of(key_authorization.as_string_view()));
            crypto::x509::extension e;
            e.oid = string("1.3.6.1.5.5.7.1.31");   // id-pe-acmeIdentifier
            e.critical = true;
            e.value.push_back(byte(0x04));
            e.value.push_back(byte(0x20));
            for (auto b : h) {
                e.value.push_back(b);
            }
            t.extensions.push_back(std::move(e));
            crypto::x509::certificate cert = crypto::x509::create_certificate(t, key).value();   // a key of the module's: its signature does not fail
            string pem = encoding::pem(string("CERTIFICATE"), vector<byte>(cert.raw().begin(), cert.raw().end())).to_string();
            auto key_pem = key.to_pem();
            return tls::identity::from_pem(pem, key_pem.as_span());
        }
    }

    client::client(const string& directory_url, const account_key& key, const options& o)
    : _s(make_tracked<detail::ClientState>(directory_url, key)) {
        _s->cfg = http::detail::ClientAccess::settings(o.http);
        _s->http = o.http;
        _s->http.credentials.reset();   // the settings hold them
        _s->user_agent = o.user_agent.empty() ? string("sgcl-acme/1.0") : string::concat(o.user_agent, " sgcl-acme/1.0");
        _s->kid = o.account_url;
        _s->bad_nonce_retries = o.bad_nonce_retries < 0 ? 0 : o.bad_nonce_retries;
        _s->max_retry_after = o.max_retry_after;
        _s->poll_interval = o.poll_interval;
        _s->poll_timeout = o.poll_timeout;
    }

    void client::close() const noexcept {
        detail::ClientState& s = *sgcl::detail::nonnull(_s);
        // the credentials zeroed, at once or by the request copying them
        // beside this, the pool's spaces answered with them dropped; the
        // client is the program's: its idle connections closed (DESIGN 1351)
        detail::close_http_settings(s);
        s.http.close_idle_connections();
        vector<string> dropped;
        {
            std::lock_guard<std::mutex> g(s.lock);
            s.closed = true;   // a nonce a request in flight brings back after it is not kept
            dropped.swap(s.nonces);   // no allocation under the lock
        }
    }

    auto client::key() const noexcept -> account_key {
        return _s->current_key();
    }

    auto client::account_url() const noexcept -> string {
        return _s->current_kid();
    }

    auto client::directory_url() const noexcept -> string {
        return _s->directory_url;
    }

    auto client::_co_deactivate_authorization(tracked_ptr<detail::ClientState> s, string url) noexcept -> async::task<expected<acme::authorization, io::error>> {
        const char* op = "acme deactivate-authorization";
        auto kid = co_await detail::co_kid(s);
        if (!kid) {
            co_return unexpected(kid.error());
        }
        auto r = co_await detail::co_post(s, url, string("{\"status\":\"deactivated\"}"), detail::Signer::account, op);
        if (!r) {
            co_return unexpected(r.error());
        }
        auto j = detail::body_json(*r, op);
        if (!j) {
            co_return unexpected(j.error());
        }
        co_return detail::with_op(detail::parse_authorization(*j, url), op);
    }

    namespace detail {
        namespace {
            // The identity's key cloned into a jwk under a use of its state
            // (a plain frame: the use never spans a co_await); closed when
            // the identity's close() came first
            SGCL_NOINLINE optional<crypto::jose::jwk> revocation_jwk(const tls::detail::IdentityState& st, bool& closed) {
                const crypto::detail::KeyUse<const tls::detail::IdentityState> use(st);
                if (!use) {
                    closed = true;
                    return nullopt;
                }
                return jwk_of_identity(*st.key);
            }
        }
    }

    auto client::_co_revoke_by_key(tracked_ptr<detail::ClientState> s, tls::identity id, revocation_reason reason) noexcept -> async::task<expected<void, io::error>> {
        const auto& st = tls::detail::IdentityAccess::state(id);
        // a KeyState over a clone of the identity's key, of a kind ACME signs
        // with, cloned under a use of the identity (identity::close(), DESIGN 1101)
        bool closed = false;
        optional<crypto::jose::jwk> jwk = detail::revocation_jwk(st, closed);
        if (closed) {
            co_return unexpected(io::error(io::errc::closed, "acme revoke", string("the identity is closed")));
        }
        if (!jwk) {
            co_return unexpected(io::error(crypto::errc::unsupported, "acme revoke",
                                           string("revocation by the certificate's key: ACME signs here with P-256, P-384, Ed25519 or RSA, not with "
                                                  "P-521, Ed448 or a key on a token")));
        }
        // the clone is the task's alone: closed (zeroed) on the way out
        // once the revocation is answered, not left to a sweep (RULES 3.17)
        tracked_ptr<const detail::KeyState> state = detail::make_key_state(*jwk);
        expected<void, io::error> r = co_await detail::co_revoke(s, st.certificates[0], reason, state);
        jwk->close();
        co_return r;
    }
}

namespace sgcl::inline v1::net::acme {
    auto client::dns01_value(string_view token) const -> string {
        auto ka = key_authorization(token);
        auto h = crypto::sha256::of(detail::bytes_of(ka.as_string_view()));
        // rules-lint: ok K6: a hash of the key authorization, a public DNS record
        return detail::b64(detail::bytes_of(h));
    }
}

namespace sgcl::inline v1::net::acme {
    async::task<expected<acme::account, io::error>> client::async_update_account(vector<string> contact) const noexcept {
        return detail::co_account_post(_s, detail::json::object({{"contact", detail::strings_json(contact)}}).to_string(), "acme update-account");
    }
}

namespace sgcl::inline v1::net::acme {
    auto client::directory() const -> expected<acme::directory, io::error> {
        return async_directory().wait();
    }

    auto client::async_directory() const noexcept -> async::task<expected<acme::directory, io::error>> {
        return detail::co_directory(_s);
    }
}
