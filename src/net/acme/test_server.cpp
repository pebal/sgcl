//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/acme/test_server.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/thread.h>   // dies_in_sweep
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/set.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/io/error.h>
#include <sgcl/net/acme/error.h>
#include <sgcl/net/acme/key.h>
#include <sgcl/net/acme/types.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/proxy.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/url.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/net/acme/detail/parse.h>

#include <sgcl/net/acme/test_server.h>
#include <src/encoding/detail/kind_values.h>
#include <sgcl/net/acme/client.h>
#include <src/net/acme/client_state.h>
#include <src/net/acme/detail/jws_verify.h>
#include <sgcl/net/http/server.h>
#include <src/net/acme/test_server_state.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::acme {
    namespace detail {
        const char* problem_name(errc c) noexcept {
            for (auto& t : problem_types) {
                if (t.code == c) {
                    return t.name.data();
                }
            }
            return "serverInternal";
        }

        void ts_common(TestServerState& s, http::response_writer& w) {
            w.set_header(string("Replay-Nonce"), s.new_nonce());
            w.set_header(string("Link"), string::concat("<", s.url("directory"), ">;rel=\"index\""));
            w.set_header(string("Cache-Control"), string("no-store"));
        }

        void ts_answer_problem(TestServerState& s, http::response_writer& w, const TsProblem& p) {
            ts_common(s, w);
            w.set_header(string("Content-Type"), string("application/problem+json"));
            if (p.retry_after > duration::zero()) {
                w.set_header(string("Retry-After"), string(std::to_string(whole_seconds(p.retry_after) > 0 ? whole_seconds(p.retry_after) : 1)));
            }
            if (!p.location.empty()) {
                w.set_header(string("Location"), p.location);
            }
            w.set_status(p.status);
            w.write(json::object({{"type", string::concat(problem_prefix, problem_name(p.code))}, {"detail", p.detail}, {"status", int64_t(p.status)}}).to_string());
        }

        void ts_answer_json(TestServerState& s, http::response_writer& w, int status_code, const json& body, const string& location) {
            ts_common(s, w);
            w.set_header(string("Content-Type"), string("application/json"));
            if (!location.empty()) {
                w.set_header(string("Location"), location);
            }
            w.set_status(status_code);
            w.write(body.to_string());
        }

        json ts_problem_json(const problem& p) {
            json o = json::object({{"type", p.type}, {"detail", p.detail}});
            if (p.status) {
                o = o.set(string("status"), json(int64_t(p.status)));
            }
            return o;
        }

        json ts_account_json(const TestServerState& s, const TsAccount& a) {
            json o = json::object({{"status", to_string(a.st)}, {"orders", s.url("orders", a.id)}});
            if (!a.contact.empty()) {
                o = o.set(string("contact"), strings_json(a.contact));
            }
            o = o.set(string("termsOfServiceAgreed"), json(a.terms));
            return o;
        }

        json ts_challenge_json(const TestServerState& s, const TsChallenge& c) {
            json o = json::object({{"type", c.type}, {"url", s.url("chall", c.id)}, {"status", to_string(c.st)}, {"token", c.token}});
            if (c.validated) {
                o = o.set(string("validated"), ts_time(*c.validated));
            }
            if (c.error) {
                o = o.set(string("error"), ts_problem_json(*c.error));
            }
            return o;
        }

        json ts_authz_json(const TestServerState& s, const TsAuthz& a) {
            auto list = json::array({});
            for (auto& id : a.challenges) {
                auto it = s.challenges.find(id);
                if (it != s.challenges.end()) {
                    list = list.push_back(ts_challenge_json(s, it->second));
                }
            }
            json o = json::object({{"identifier", ts_identifier_json(a.ident)}, {"status", to_string(a.st)}, {"expires", ts_time(a.expires)}, {"challenges", list}});
            if (a.wildcard) {
                o = o.set(string("wildcard"), json(true));
            }
            return o;
        }

        json ts_order_json(const TestServerState& s, const TsOrder& o) {
            auto ids = json::array({});
            for (auto& i : o.ids) {
                ids = ids.push_back(ts_identifier_json(i));
            }
            auto authzs = json::array({});
            for (auto& a : o.authzs) {
                authzs = authzs.push_back(json(s.url("authz", a)));
            }
            json out = json::object({{"status", to_string(o.st)}, {"expires", ts_time(o.expires)}, {"identifiers", ids}, {"authorizations", authzs},
                                     {"finalize", s.url("finalize", o.id)}});
            if (o.not_before) {
                out = out.set(string("notBefore"), ts_time(*o.not_before));
            }
            if (o.not_after) {
                out = out.set(string("notAfter"), ts_time(*o.not_after));
            }
            if (o.error) {
                out = out.set(string("error"), ts_problem_json(*o.error));
            }
            if (!o.cert.empty()) {
                out = out.set(string("certificate"), json(s.url("cert", o.cert)));
            }
            if (!o.replaces.empty()) {
                out = out.set(string("replaces"), json(o.replaces));
            }
            if (!o.profile.empty()) {
                out = out.set(string("profile"), json(o.profile));
            }
            return out;
        }

        expected<TsRequest, TsProblem> ts_verify(TestServerState& s, const http::request& req, const string& body, std::string_view resource, TsAuth auth) {
            {
                std::lock_guard<std::mutex> g(s.lock);
                for (size_t i = 0; i < s.faults.size(); ++i) {
                    auto& f = s.faults[i];
                    if (f.resource.empty() || f.resource.as_string_view() == resource) {
                        TsProblem p = ts_problem(f.code, string("a fault the test asked for"));
                        p.retry_after = f.retry_after;
                        if (--f.count <= 0) {
                            s.faults.erase(s.faults.begin() + i);
                        }
                        return unexpected(p);
                    }
                }
            }
            std::string_view ct = req.header(string("Content-Type")).as_string_view();
            if (ct.substr(0, 21) != "application/jose+json") {
                TsProblem p = ts_problem(errc::malformed, string("the Content-Type is not application/jose+json"));
                p.status = 415;
                return unexpected(p);
            }
            auto jws = parse_jws(body);
            if (!jws) {
                return unexpected(ts_problem(errc::malformed, jws.error()));
            }
            string want_url = string::concat(s.origin, req.url().path());
            if (jws->url != want_url) {
                return unexpected(ts_problem(errc::unauthorized, string::concat("the JWS url is not the request's: ", jws->url)));
            }
            {
                std::lock_guard<std::mutex> g(s.nonce_lock);
                auto it = s.nonces.find(jws->nonce);
                if (jws->nonce.empty() || it == s.nonces.end()) {
                    return unexpected(ts_problem(errc::bad_nonce, string("the nonce is not one of this server's, or was used")));
                }
                s.nonces.erase(it);
            }
            TsRequest r;
            const bool has_kid = !jws->kid.empty();
            const bool has_jwk = !jws->jwk.is_null();
            if (has_kid == has_jwk) {
                return unexpected(ts_problem(errc::malformed, string("a JWS with both kid and jwk, or neither")));
            }
            if ((auth == TsAuth::kid && !has_kid) || (auth == TsAuth::jwk && !has_jwk)) {
                return unexpected(ts_problem(errc::malformed, has_kid ? string("this resource takes a jwk, not a kid") : string("this resource takes a kid, not a jwk")));
            }
            if (has_kid) {
                std::string_view kid = jws->kid.as_string_view();
                string prefix = s.url("account", string("x"));
                std::string_view p = prefix.as_string_view().substr(0, prefix.size() - 1);
                if (kid.substr(0, p.size()) != p) {
                    return unexpected(ts_problem(errc::account_does_not_exist, string("a kid that is not an account of this server")));
                }
                string id(kid.substr(p.size()));
                std::lock_guard<std::mutex> g(s.lock);
                auto it = s.accounts.find(id);
                if (it == s.accounts.end()) {
                    return unexpected(ts_problem(errc::account_does_not_exist, string("no such account")));
                }
                if (it->second.st != status::valid) {
                    return unexpected(ts_problem(errc::unauthorized, string("the account is deactivated")));
                }
                r.account = id;
                r.key = it->second.key;
            } else {
                auto k = jwk_key(jws->jwk);
                if (!k) {
                    return unexpected(ts_problem(errc::bad_public_key, string("a JWK of no kind this server takes")));
                }
                r.key = std::move(*k);
            }
            if (jws->alg != r.key.alg()) {
                return unexpected(ts_problem(errc::bad_signature_algorithm, string::concat("the alg ", jws->alg, " is not the key's")));
            }
            string input = jws->signing_input();
            if (!jws_verify(r.key, jws->alg.as_string_view(), bytes_of(input.as_string_view()), jws->signature.as_slice())) {
                return unexpected(ts_problem(errc::malformed, string("the JWS signature does not verify")));
            }
            r.payload = jws->payload;
            r.jws = std::move(*jws);
            return r;
        }

        void ts_update_order(TestServerState& s, TsOrder& o) {
            if (o.st != status::pending) {
                return;
            }
            bool all = true;
            for (auto& id : o.authzs) {
                auto& a = s.authzs[id];
                if (a.st == status::invalid || a.st == status::deactivated || a.st == status::revoked || a.st == status::expired) {
                    o.st = status::invalid;
                    o.error = problem{string::concat(problem_prefix, "unauthorized"), string::concat("the authorization of ", a.ident.value, " is ", to_string(a.st)), 403, string(), a.ident, {}};
                    return;
                }
                all &= a.st == status::valid;
            }
            if (all) {
                o.st = status::ready;
            }
        }

        void ts_settle_locked(TestServerState& s, const string& chall_id, bool ok, const problem& why) {
            auto it = s.challenges.find(chall_id);
            if (it == s.challenges.end()) {
                return;
            }
            auto& c = it->second;
            auto& a = s.authzs[c.authz];
            if (ok) {
                c.st = status::valid;
                c.validated = time::now();
                a.st = status::valid;
            } else {
                c.st = status::invalid;
                c.error = why;
                a.st = status::invalid;
            }
            for (auto& [id, o] : s.orders) {
                for (auto& az : o.authzs) {
                    if (az == a.id) {
                        ts_update_order(s, o);
                        break;
                    }
                }
            }
        }

        void ts_settle(TestServerState& s, const string& chall_id, bool ok, const problem& why) {
            std::lock_guard<std::mutex> g(s.lock);
            ts_settle_locked(s, chall_id, ok, why);
        }

        async::task<> ts_validate(tracked_ptr<TestServerState> s, string chall_id) noexcept {
            TsChallenge c;
            identifier ident;
            string ka;
            {
                std::lock_guard<std::mutex> g(s->lock);
                c = s->challenges[chall_id];
                auto& a = s->authzs[c.authz];
                ident = a.ident;
                ka = ts_key_authorization(c, s->accounts[a.account]);
            }
            if (s->o.skip_validation) {
                ts_settle(*s, chall_id, true, problem());
                co_return;
            }
            if (c.type == "http-01") {
                // rules-lint: ok an identifier's host name from an order; the validation's fetch ends at the validator's timeout (10 s, the whole exchange; set in test_server's
                // constructor)
                std::string host(ident.value.as_string_view());
                if (ident.type == "ip" && host.find(':') != std::string::npos) {
                    host = "[" + host + "]";
                }
                // rules-lint: ok a URL of an identifier's host; the validation's fetch ends at the validator's timeout (10 s, the whole exchange; set in test_server's constructor)
                std::string url = "http://" + host + (s->o.http_port == 80 ? std::string() : ":" + std::to_string(s->o.http_port)) + "/.well-known/acme-challenge/"
                                  + std::string(c.token.as_string_view());
                auto res = co_await s->validator.async_get(string(url));
                if (!res) {
                    ts_settle(*s, chall_id, false, ts_failure("connection", res.error().message(), ident));
                    co_return;
                }
                auto body = co_await res->async_text();
                std::string_view got = body ? body->as_string_view() : std::string_view();
                while (!got.empty() && (got.back() == '\n' || got.back() == '\r' || got.back() == ' ' || got.back() == '\t')) {
                    got.remove_suffix(1);
                }
                if (res->status() != 200 || got != ka.as_string_view()) {
                    ts_settle(*s, chall_id, false, ts_failure("incorrectResponse", string::concat("the response is not the key authorization (status ", string(std::to_string(res->status())), ")"), ident));
                    co_return;
                }
                ts_settle(*s, chall_id, true, problem());
                co_return;
            }
            if (c.type == "tls-alpn-01") {
                // rules-lint: ok the program's validation host, held for the call it awaits
                std::string target = std::string(s->o.validation_host.as_string_view()) + ":" + std::to_string(s->o.tls_port);
                if (s->o.validation_host.as_string_view().find(':') != std::string_view::npos) {
                    target = "[" + std::string(s->o.validation_host.as_string_view()) + "]:" + std::to_string(s->o.tls_port);
                }
                auto t = co_await net::tcp::async_connect(string(target), 10 * second);
                if (!t) {
                    ts_settle(*s, chall_id, false, ts_failure("connection", t.error().message(), ident));
                    co_return;
                }
                tls::config cfg;
                if (ident.type == "ip") {
                    cfg.server_name = reverse_name(net::ip_address::parse(ident.value).value());
                } else {
                    cfg.server_name = ident.value;
                }
                cfg.alpn = {string("acme-tls/1")};
                cfg.insecure_skip_verify = true;
                auto conn = co_await tls::async_client(*t, cfg);
                if (!conn) {
                    ts_settle(*s, chall_id, false, ts_failure("tls", conn.error().message(), ident));
                    co_return;
                }
                auto st = tls::state_of(*conn);
                (void)co_await conn->async_close();
                if (!st || st->alpn != "acme-tls/1" || st->peer_certificates.empty()) {
                    ts_settle(*s, chall_id, false, ts_failure("tls", string("acme-tls/1 was not negotiated"), ident));
                    co_return;
                }
                const auto& cert = st->peer_certificates[0];
                bool names_ok;
                if (ident.type == "ip") {
                    auto ip = net::ip_address::parse(ident.value).value();
                    auto b = ip.bytes();
                    size_t from = ip.is_v4() ? 12 : 0;
                    names_ok = cert.dns_names().empty() && cert.ip_addresses().size() == 1 && cert.ip_addresses()[0].size == 16 - from;
                    for (size_t i = from; names_ok && i < 16; ++i) {
                        names_ok = cert.ip_addresses()[0].bytes[i - from] == byte(b[i]);
                    }
                } else {
                    names_ok = cert.ip_addresses().empty() && cert.dns_names().size() == 1 && cert.dns_names()[0] == ident.value;
                }
                auto h = crypto::sha256::of(bytes_of(ka.as_string_view()));
                bool ext_ok = false;
                for (auto& e : cert.extensions()) {
                    if (e.oid == "1.3.6.1.5.5.7.1.31") {
                        ext_ok = e.critical && e.value.size() == 34 && e.value[0] == byte(0x04) && e.value[1] == byte(0x20);
                        for (size_t i = 0; ext_ok && i < 32; ++i) {
                            ext_ok = e.value[2 + i] == h[i];
                        }
                    }
                }
                if (!names_ok || !ext_ok) {
                    ts_settle(*s, chall_id, false, ts_failure("incorrectResponse", string("the certificate is not for the name alone, or its acmeIdentifier is wrong"), ident));
                    co_return;
                }
                ts_settle(*s, chall_id, true, problem());
                co_return;
            }
            if (c.type == "dns-01") {
                string name = string::concat("_acme-challenge.", ident.value);
                auto h = crypto::sha256::of(bytes_of(ka.as_string_view()));
                string want = b64(bytes_of(h));
                if (!s->o.lookup_txt) {
                    ts_settle(*s, chall_id, false, ts_failure("dns", string::concat("no TXT record of ", name), ident));
                    co_return;
                }
                auto records = co_await s->o.lookup_txt(name);
                if (!records) {
                    ts_settle(*s, chall_id, false, ts_failure("dns", records.error().message(), ident));
                    co_return;
                }
                for (auto& r : *records) {
                    if (r == want) {
                        ts_settle(*s, chall_id, true, problem());
                        co_return;
                    }
                }
                ts_settle(*s, chall_id, false, ts_failure("incorrectResponse", string::concat("no TXT record of ", name, " holds the value"), ident));
                co_return;
            }
            ts_settle(*s, chall_id, false, ts_failure("malformed", string("a challenge of an unknown type"), ident));
        }

        void ts_issue(TestServerState& s, TsOrder& o) {
            const auto& csr = *o.csr;
            crypto::x509::certificate_template t;
            auto now = time::now();
            // backdated a minute (clocks apart), not a lifetime of seconds a test asks for
            const int64_t back = s.o.certificate_lifetime >= duration(hour) ? 60 : 0;
            time::datetime nb = o.not_before ? *o.not_before : time::datetime::from_unix(now.unix_seconds() - back, time::zone::utc());
            time::datetime na = o.not_after ? *o.not_after : nb + s.o.certificate_lifetime;
            t.not_before = nb;
            t.not_after = na;
            t.dns_names = csr.dns_names();
            t.ip_addresses = csr.ip_addresses();
            if (!csr.dns_names().empty()) {
                t.common_name = csr.dns_names()[0];
            }
            t.ext_key_usages = {crypto::x509::ext_key_usage::server_auth, crypto::x509::ext_key_usage::client_auth};
            auto leaf = crypto::x509::create_certificate(t, csr.raw_subject_public_key_info(), s.intermediates[0], *s.keys->intermediate).value();   // keys of the module's: no failure
            TsCert c;
            c.id = s.id();
            c.account = o.account;
            c.leaf = leaf;
            for (size_t i = 0; i < s.intermediates.size(); ++i) {
                c.chains.push_back(string::concat(ts_pem(leaf), ts_pem(s.intermediates[i])));
            }
            c.ari_id = renewal_id_of(leaf).value();
            o.cert = c.id;
            o.st = status::valid;
            s.certs[c.id] = c;
            s.cert_count.fetch_add(1);
        }

        optional<string> ts_csr_mismatch(const TsOrder& o, const crypto::x509::certificate_request& csr, const TsAccount& a) {
            set<string> want;
            for (auto& i : o.ids) {
                want.insert(string::concat(i.type, ":", i.value));
            }
            set<string> got;
            for (auto& d : csr.dns_names()) {
                got.insert(string::concat("dns:", d));
            }
            for (auto& ip : csr.ip_addresses()) {
                net::ip_address a4;
                if (ip.size == 4) {
                    a4 = net::ip_address::v4(uint8_t(ip.bytes[0]), uint8_t(ip.bytes[1]), uint8_t(ip.bytes[2]), uint8_t(ip.bytes[3]));
                } else {
                    array<uint8_t, 16> b16 = {};
                    for (size_t i = 0; i < 16; ++i) {
                        b16[i] = uint8_t(ip.bytes[i]);
                    }
                    a4 = net::ip_address::v6(b16);
                }
                got.insert(string::concat("ip:", a4.to_string()));
            }
            string cn = csr.subject().common_name();
            if (!cn.empty() && !want.contains(string::concat("dns:", cn)) && !want.contains(string::concat("ip:", cn))) {
                return string("the CSR's common name is not one of the order's identifiers");
            }
            if (got.size() != want.size()) {
                return string("the CSR does not ask for the order's identifiers");
            }
            for (auto& g : got) {
                if (!want.contains(g)) {
                    return string("the CSR does not ask for the order's identifiers");
                }
            }
            {
                // the CSR's key compared with the account's by their SPKI
                vector<byte> account_spki;
                if (a.key.p256) {
                    account_spki = a.key.p256->to_pkix_der();
                } else if (a.key.p384) {
                    account_spki = a.key.p384->to_pkix_der();
                } else if (a.key.ed25519) {
                    account_spki = a.key.ed25519->to_pkix_der();
                } else if (a.key.rsa) {
                    account_spki = a.key.rsa->to_pkix_der();
                }
                auto spki = csr.raw_subject_public_key_info();
                if (account_spki.size() == spki.size() && std::equal(account_spki.begin(), account_spki.end(), spki.begin())) {
                    return string("the CSR's key is the account's key");
                }
            }
            return nullopt;
        }
    }
}

namespace sgcl::inline v1::net::acme::detail {
    namespace {
        enum class TsBinding { unknown, wrong, verified };

        // An external account binding's MAC checked under the key of its key
        // id, the key decoded for this check alone and read under the lock
        // close() zeroes the keys under (RULES 3.17); a plain function: no
        // key in the handler's frame. A closed server knows no key id
        SGCL_NOINLINE TsBinding ts_binding(TestServerState& s, const ParsedJws& inner) {
            optional<crypto::secret_bytes> mac;
            {
                std::lock_guard<std::mutex> g(s.lock);
                for (auto& e : s.o.external_accounts) {
                    if (e.key_id == inner.kid && !e.hmac_key.empty()) {   // a key close() zeroed: a key id no longer known
                        // rules-lint: ok K6: decoded by ct_text in jws_verify.cpp (DESIGN 1582), its body in another unit
                        mac = b64_decode_secret(e.hmac_key.as_string_view());
                    }
                }
            }
            if (!mac) {
                return TsBinding::unknown;
            }
            string input = inner.signing_input();
            auto tag = crypto::hmac<crypto::sha256>::of(bytes_of(input.as_string_view()), mac->as_span());
            return crypto::constant_time::equal(tag, inner.signature.as_slice()) ? TsBinding::verified : TsBinding::wrong;
        }
    }

    async::task<> ts_new_account(tracked_ptr<TestServerState> s, http::request req, http::response_writer w) {
        auto body = co_await req.async_text();
        auto r = ts_verify(*s, req, body ? *body : string(), "new-account", TsAuth::jwk);
        if (!r) {
            ts_answer_problem(*s, w, r.error());
            co_return;
        }
        auto p = json::parse(r->payload);
        if (!p || !p->is_object()) {
            ts_answer_problem(*s, w, ts_problem(errc::malformed, string("the payload is not a JSON object")));
            co_return;
        }
        // the account of the key, if there is one
        {
            std::lock_guard<std::mutex> g(s->lock);
            for (auto& [id, a] : s->accounts) {
                if (a.key.canonical == r->key.canonical) {
                    ts_answer_json(*s, w, 200, ts_account_json(*s, a), s->url("account", id));
                    co_return;
                }
            }
        }
        if (encoding::detail::boolean_of((*p)["onlyReturnExisting"]).value_or(false)) {
            ts_answer_problem(*s, w, ts_problem(errc::account_does_not_exist, string("no account of this key")));
            co_return;
        }
        if (!s->o.terms_of_service.empty() && !encoding::detail::boolean_of((*p)["termsOfServiceAgreed"]).value_or(false)) {
            ts_answer_problem(*s, w, ts_problem(errc::malformed, string("the terms of service must be agreed to")));
            co_return;
        }
        TsAccount a;
        vector<string> contact;
        if (!strings_field(*p, "contact", contact, false)) {
            ts_answer_problem(*s, w, ts_problem(errc::malformed, string("contact is not an array of strings")));
            co_return;
        }
        for (auto& c : contact) {
            std::string_view v = c.as_string_view();
            if (v.substr(0, 7) != "mailto:") {
                ts_answer_problem(*s, w, ts_problem(errc::unsupported_contact, string::concat("only mailto: contacts: ", c)));
                co_return;
            }
            if (v.find('@') == std::string_view::npos || v.find(',') != std::string_view::npos) {
                ts_answer_problem(*s, w, ts_problem(errc::invalid_contact, string::concat("not an email address: ", c)));
                co_return;
            }
        }
        const json& eab_json = (*p)["externalAccountBinding"];
        if (s->o.require_external_account && eab_json.is_null()) {
            ts_answer_problem(*s, w, ts_problem(errc::external_account_required, string("an external account binding is required")));
            co_return;
        }
        if (!eab_json.is_null()) {
            auto inner = parse_jws(eab_json.to_string());
            if (!inner || inner->alg != "HS256" || inner->url != r->jws.url || !inner->nonce.empty() || inner->kid.empty()) {
                ts_answer_problem(*s, w, ts_problem(errc::malformed, string("an external account binding that is not a JWS of HS256 with a kid and the newAccount URL, without a nonce")));
                co_return;
            }
            const TsBinding binding = ts_binding(*s, *inner);
            if (binding == TsBinding::unknown) {
                ts_answer_problem(*s, w, ts_problem(errc::unauthorized, string("an external account binding of an unknown key id")));
                co_return;
            }
            if (binding == TsBinding::wrong) {
                ts_answer_problem(*s, w, ts_problem(errc::unauthorized, string("the external account binding's MAC does not verify")));
                co_return;
            }
            auto bound = json::parse(inner->payload);
            auto bound_key = bound ? jwk_key(*bound) : nullopt;
            if (!bound_key || bound_key->canonical != r->key.canonical) {
                ts_answer_problem(*s, w, ts_problem(errc::malformed, string("the external account binding is of another key")));
                co_return;
            }
        }
        a.key = r->key;
        a.contact = contact;
        a.terms = encoding::detail::boolean_of((*p)["termsOfServiceAgreed"]).value_or(false);
        string id;
        json out;
        {
            std::lock_guard<std::mutex> g(s->lock);
            a.id = id = s->id();
            s->accounts[id] = a;
            out = ts_account_json(*s, a);
        }
        ts_answer_json(*s, w, 201, out, s->url("account", id));
    }

    async::task<> ts_account(tracked_ptr<TestServerState> s, http::request req, http::response_writer w) {
        auto body = co_await req.async_text();
        auto r = ts_verify(*s, req, body ? *body : string(), "account", TsAuth::kid);
        if (!r) {
            ts_answer_problem(*s, w, r.error());
            co_return;
        }
        if (req.path_value(string("id")) != r->account) {
            ts_answer_problem(*s, w, ts_problem(errc::unauthorized, string("the account of the URL is not the signer's")));
            co_return;
        }
        json p = json::object({});
        if (!ts_post_as_get(*r)) {
            auto pj = json::parse(r->payload);
            if (!pj || !pj->is_object()) {
                ts_answer_problem(*s, w, ts_problem(errc::malformed, string("the payload is not a JSON object")));
                co_return;
            }
            p = *pj;
        }
        std::lock_guard<std::mutex> g(s->lock);
        auto& a = s->accounts[r->account];
        if (const json& c = p["contact"]; !c.is_null()) {
            vector<string> contact;
            if (!strings_field(p, "contact", contact, false)) {
                ts_answer_problem(*s, w, ts_problem(errc::malformed, string("contact is not an array of strings")));
                co_return;
            }
            a.contact = contact;
        }
        if (auto st = encoding::detail::string_of(p["status"])) {
            if (*st != "deactivated") {
                ts_answer_problem(*s, w, ts_problem(errc::malformed, string("an account's status may only become deactivated")));
                co_return;
            }
            a.st = status::deactivated;
        }
        ts_answer_json(*s, w, 200, ts_account_json(*s, a));
    }

    async::task<> ts_new_order(tracked_ptr<TestServerState> s, http::request req, http::response_writer w) {
        auto body = co_await req.async_text();
        auto r = ts_verify(*s, req, body ? *body : string(), "new-order", TsAuth::kid);
        if (!r) {
            ts_answer_problem(*s, w, r.error());
            co_return;
        }
        auto p = json::parse(r->payload);
        if (!p || !p->is_object() || !(*p)["identifiers"].is_array() || (*p)["identifiers"].size() == 0) {
            ts_answer_problem(*s, w, ts_problem(errc::malformed, string("an order without identifiers")));
            co_return;
        }
        TsOrder o;
        for (const json& i : (*p)["identifiers"].elements()) {
            identifier id;
            if (!identifier_of(i, id)) {
                ts_answer_problem(*s, w, ts_problem(errc::malformed, string("a malformed identifier")));
                co_return;
            }
            if (id.type == "ip") {
                auto a = net::ip_address::parse(id.value);
                if (!a || a->to_string() != id.value) {
                    ts_answer_problem(*s, w, ts_problem(errc::rejected_identifier, string::concat("not an IP address in its canonical text: ", id.value)));
                    co_return;
                }
            } else if (id.type == "dns") {
                std::string_view v = id.value.as_string_view();
                if (v.empty() || (v.find("*") != std::string_view::npos && (v.substr(0, 2) != "*." || v.find('*', 1) != std::string_view::npos))) {
                    ts_answer_problem(*s, w, ts_problem(errc::rejected_identifier, string::concat("not a DNS name: ", id.value)));
                    co_return;
                }
            } else {
                ts_answer_problem(*s, w, ts_problem(errc::unsupported_identifier, string::concat("an identifier of type ", id.type)));
                co_return;
            }
            o.ids.push_back(id);
        }
        optional<time::datetime> nb, na;
        if (!time_field(*p, "notBefore", nb) || !time_field(*p, "notAfter", na)) {
            ts_answer_problem(*s, w, ts_problem(errc::malformed, string("notBefore or notAfter that is not RFC 3339")));
            co_return;
        }
        o.not_before = nb;
        o.not_after = na;
        o.replaces = encoding::detail::string_or((*p)["replaces"]);
        o.profile = encoding::detail::string_or((*p)["profile"]);
        if (!o.profile.empty() && !s->o.profiles.contains(o.profile)) {
            ts_answer_problem(*s, w, ts_problem(errc::invalid_profile, string::concat("no profile ", o.profile)));
            co_return;
        }
        json out;
        string id;
        {
            std::lock_guard<std::mutex> g(s->lock);
            if (!o.replaces.empty()) {
                TsCert* found = nullptr;
                for (auto& [cid, c] : s->certs) {
                    if (c.ari_id == o.replaces) {
                        found = &c;
                    }
                }
                if (!found || found->account != r->account) {
                    ts_answer_problem(*s, w, ts_problem(errc::malformed, string("replaces: no certificate of this account has that id")));
                    co_return;
                }
                if (found->replaced) {
                    ts_answer_problem(*s, w, ts_problem(errc::already_replaced, string("the certificate was already replaced")));
                    co_return;
                }
                found->replaced = true;
            }
            o.id = id = s->id();
            o.account = r->account;
            o.expires = time::now() + 7 * 24 * hour;
            for (auto& i : o.ids) {
                bool wildcard = i.type == "dns" && i.value.as_string_view().substr(0, 2) == "*.";
                identifier bare = i;
                if (wildcard) {
                    bare.value = string(i.value.as_string_view().substr(2));
                }
                if (s->o.reuse_authorizations) {
                    string reused;
                    for (auto& [aid, a] : s->authzs) {
                        if (a.account == r->account && a.st == status::valid && a.ident == bare && a.wildcard == wildcard) {
                            reused = aid;
                        }
                    }
                    if (!reused.empty()) {
                        o.authzs.push_back(reused);
                        continue;
                    }
                }
                TsAuthz a;
                a.id = s->id();
                a.account = r->account;
                a.ident = bare;
                a.wildcard = wildcard;
                a.expires = time::now() + 7 * 24 * hour;
                // a wildcard by dns-01 alone (§7.1.3), an address by http-01 and
                // tls-alpn-01 alone (RFC 8738 §7)
                vector<const char*> types;
                if (wildcard) {
                    types = {"dns-01"};
                } else if (i.type == "ip") {
                    types = {"http-01", "tls-alpn-01"};
                } else {
                    types = {"http-01", "dns-01", "tls-alpn-01"};
                }
                for (auto t : types) {
                    TsChallenge c;
                    c.id = s->id();
                    c.authz = a.id;
                    c.type = string(t);
                    c.token = b64(crypto::random::bytes(32).as_slice());
                    a.challenges.push_back(c.id);
                    s->challenges[c.id] = c;
                }
                s->authzs[a.id] = a;
                o.authzs.push_back(a.id);
            }
            ts_update_order(*s, o);
            s->orders[id] = o;
            s->accounts[r->account].orders.push_back(id);
            s->order_count.fetch_add(1);
            out = ts_order_json(*s, o);
        }
        ts_answer_json(*s, w, 201, out, s->url("order", id));
    }

    async::task<> ts_order(tracked_ptr<TestServerState> s, http::request req, http::response_writer w) {
        auto body = co_await req.async_text();
        auto r = ts_verify(*s, req, body ? *body : string(), "order", TsAuth::kid);
        if (!r) {
            ts_answer_problem(*s, w, r.error());
            co_return;
        }
        std::lock_guard<std::mutex> g(s->lock);
        auto it = s->orders.find(req.path_value(string("id")));
        if (it == s->orders.end() || it->second.account != r->account) {
            ts_answer_problem(*s, w, TsProblem{errc::malformed, string("no such order"), 404, duration::zero(), string()});
            co_return;
        }
        auto& o = it->second;
        if (o.st == status::processing && sgcl::clock::now() >= o.ready_at) {
            ts_issue(*s, o);
        }
        if (o.st == status::processing) {
            w.set_header(string("Retry-After"), string("1"));
        }
        ts_answer_json(*s, w, 200, ts_order_json(*s, o));
    }

    async::task<> ts_authz(tracked_ptr<TestServerState> s, http::request req, http::response_writer w) {
        auto body = co_await req.async_text();
        auto r = ts_verify(*s, req, body ? *body : string(), "authz", TsAuth::kid);
        if (!r) {
            ts_answer_problem(*s, w, r.error());
            co_return;
        }
        std::lock_guard<std::mutex> g(s->lock);
        auto it = s->authzs.find(req.path_value(string("id")));
        if (it == s->authzs.end() || it->second.account != r->account) {
            ts_answer_problem(*s, w, TsProblem{errc::malformed, string("no such authorization"), 404, duration::zero(), string()});
            co_return;
        }
        auto& a = it->second;
        if (!ts_post_as_get(*r)) {
            auto p = json::parse(r->payload);
            if (!p || encoding::detail::string_or(p->operator[]("status")) != "deactivated") {
                ts_answer_problem(*s, w, ts_problem(errc::malformed, string("an authorization's status may only become deactivated")));
                co_return;
            }
            if (a.st == status::pending || a.st == status::valid) {
                a.st = status::deactivated;
                for (auto& [id, o] : s->orders) {
                    for (auto& az : o.authzs) {
                        if (az == a.id) {
                            ts_update_order(*s, o);
                        }
                    }
                }
            }
        }
        if (a.st == status::pending) {
            w.set_header(string("Retry-After"), string("1"));
        }
        ts_answer_json(*s, w, 200, ts_authz_json(*s, a));
    }

    async::task<> ts_chall(tracked_ptr<TestServerState> s, http::request req, http::response_writer w) {
        auto body = co_await req.async_text();
        auto r = ts_verify(*s, req, body ? *body : string(), "chall", TsAuth::kid);
        if (!r) {
            ts_answer_problem(*s, w, r.error());
            co_return;
        }
        string id = req.path_value(string("id"));
        bool start = false;
        json out;
        {
            std::lock_guard<std::mutex> g(s->lock);
            auto it = s->challenges.find(id);
            if (it == s->challenges.end() || s->authzs[it->second.authz].account != r->account) {
                ts_answer_problem(*s, w, TsProblem{errc::malformed, string("no such challenge"), 404, duration::zero(), string()});
                co_return;
            }
            auto& c = it->second;
            if (!ts_post_as_get(*r)) {
                auto p = json::parse(r->payload);
                if (!p || !p->is_object()) {
                    ts_answer_problem(*s, w, ts_problem(errc::malformed, string("the payload of a challenge's answer is not an object")));
                    co_return;
                }
                auto& a = s->authzs[c.authz];
                if (c.st == status::pending && a.st == status::pending) {
                    if (s->o.skip_validation) {
                        ts_settle_locked(*s, id, true, problem());   // valid in the answer itself
                    } else {
                        c.st = status::processing;
                        start = true;
                    }
                }
            }
            out = ts_challenge_json(*s, c);
            w.set_header(string("Link"), string::concat("<", s->url("authz", c.authz), ">;rel=\"up\""));
        }
        if (start) {
            async::go(ts_validate(s, id));
        }
        ts_answer_json(*s, w, 200, out);
    }

    async::task<> ts_finalize(tracked_ptr<TestServerState> s, http::request req, http::response_writer w) {
        auto body = co_await req.async_text();
        auto r = ts_verify(*s, req, body ? *body : string(), "finalize", TsAuth::kid);
        if (!r) {
            ts_answer_problem(*s, w, r.error());
            co_return;
        }
        auto p = json::parse(r->payload);
        auto csr_text = p ? encoding::detail::string_of((*p)["csr"]) : nullopt;
        auto der = csr_text ? b64_decode(*csr_text) : nullopt;
        if (!der) {
            ts_answer_problem(*s, w, ts_problem(errc::malformed, string("a finalize without a csr in base64url")));
            co_return;
        }
        auto csr = crypto::x509::certificate_request::parse(der->as_slice());
        if (!csr || !csr->check_signature()) {
            ts_answer_problem(*s, w, ts_problem(errc::bad_csr, string("the CSR does not parse or its signature does not verify")));
            co_return;
        }
        std::lock_guard<std::mutex> g(s->lock);
        auto it = s->orders.find(req.path_value(string("id")));
        if (it == s->orders.end() || it->second.account != r->account) {
            ts_answer_problem(*s, w, TsProblem{errc::malformed, string("no such order"), 404, duration::zero(), string()});
            co_return;
        }
        auto& o = it->second;
        if (o.st != status::ready) {
            ts_answer_problem(*s, w, ts_problem(errc::order_not_ready, string::concat("the order is ", to_string(o.st))));
            co_return;
        }
        if (auto why = ts_csr_mismatch(o, *csr, s->accounts[r->account])) {
            ts_answer_problem(*s, w, ts_problem(errc::bad_csr, *why));
            co_return;
        }
        o.csr = *csr;
        if (s->o.processing_time > duration::zero()) {
            o.st = status::processing;
            o.ready_at = sgcl::clock::now() + s->o.processing_time;
            w.set_header(string("Retry-After"), string("1"));
        } else {
            ts_issue(*s, o);
        }
        ts_answer_json(*s, w, 200, ts_order_json(*s, o), s->url("order", o.id));
    }

    async::task<> ts_cert(tracked_ptr<TestServerState> s, http::request req, http::response_writer w) {
        auto body = co_await req.async_text();
        auto r = ts_verify(*s, req, body ? *body : string(), "cert", TsAuth::kid);
        if (!r) {
            ts_answer_problem(*s, w, r.error());
            co_return;
        }
        string id = req.path_value(string("id"));
        string alt = req.path_value(string("alt"));
        std::lock_guard<std::mutex> g(s->lock);
        auto it = s->certs.find(id);
        if (it == s->certs.end() || it->second.account != r->account) {
            ts_answer_problem(*s, w, TsProblem{errc::malformed, string("no such certificate"), 404, duration::zero(), string()});
            co_return;
        }
        auto& c = it->second;
        size_t n = 0;
        if (!alt.empty()) {
            n = size_t(std::atoi(std::string(alt.as_string_view()).c_str()));
            if (n == 0 || n >= c.chains.size()) {
                ts_answer_problem(*s, w, TsProblem{errc::malformed, string("no such chain"), 404, duration::zero(), string()});
                co_return;
            }
        }
        ts_common(*s, w);
        for (size_t i = 0; i < c.chains.size(); ++i) {
            if (i == n) {
                continue;
            }
            string u = i == 0 ? s->url("cert", id) : string::concat(s->url("cert", id), "/", string(std::to_string(i)));
            w.add_header(string("Link"), string::concat("<", u, ">;rel=\"alternate\""));
        }
        w.set_header(string("Content-Type"), string("application/pem-certificate-chain"));
        w.write(c.chains[n]);
    }

    async::task<> ts_revoke(tracked_ptr<TestServerState> s, http::request req, http::response_writer w) {
        auto body = co_await req.async_text();
        auto r = ts_verify(*s, req, body ? *body : string(), "revoke-cert", TsAuth::either);
        if (!r) {
            ts_answer_problem(*s, w, r.error());
            co_return;
        }
        auto p = json::parse(r->payload);
        auto text = p ? encoding::detail::string_of((*p)["certificate"]) : nullopt;
        auto der = text ? b64_decode(*text) : nullopt;
        if (!der) {
            ts_answer_problem(*s, w, ts_problem(errc::malformed, string("a revocation without a certificate in base64url")));
            co_return;
        }
        int64_t reason = encoding::detail::number_int((*p)["reason"]).value_or(0);
        if (reason < 0 || reason > 10 || reason == 7) {
            ts_answer_problem(*s, w, ts_problem(errc::bad_revocation_reason, string("a reason RFC 5280 §5.3.1 does not have")));
            co_return;
        }
        std::lock_guard<std::mutex> g(s->lock);
        TsCert* found = nullptr;
        for (auto& [id, c] : s->certs) {
            auto raw = c.leaf->raw();
            if (raw.size() == der->size() && std::equal(raw.begin(), raw.end(), der->begin())) {
                found = &c;
            }
        }
        if (!found) {
            ts_answer_problem(*s, w, TsProblem{errc::malformed, string("no certificate of this CA"), 404, duration::zero(), string()});
            co_return;
        }
        bool allowed = !r->account.empty() ? found->account == r->account : false;
        if (r->account.empty()) {
            // by the certificate's key: the JWK's key is the leaf's
            const auto& pk = found->leaf->public_key();
            if (pk.kind() == crypto::x509::key_kind::p256 && r->key.p256) {
                allowed = pk.p256() == *r->key.p256;
            } else if (pk.kind() == crypto::x509::key_kind::p384 && r->key.p384) {
                allowed = pk.p384() == *r->key.p384;
            } else if (pk.kind() == crypto::x509::key_kind::ed25519 && r->key.ed25519) {
                allowed = pk.ed25519() == *r->key.ed25519;
            } else if (pk.kind() == crypto::x509::key_kind::rsa && r->key.rsa) {
                auto x = pk.rsa().to_pkix_der();
                auto y = r->key.rsa->to_pkix_der();
                allowed = x.size() == y.size() && std::equal(x.begin(), x.end(), y.begin());
            }
        }
        if (!allowed) {
            ts_answer_problem(*s, w, ts_problem(errc::unauthorized, string("neither the certificate's account nor its key")));
            co_return;
        }
        if (found->revoked) {
            ts_answer_problem(*s, w, ts_problem(errc::already_revoked, string("the certificate is already revoked")));
            co_return;
        }
        found->revoked = true;
        ts_common(*s, w);
        w.set_status(200);
    }

    async::task<> ts_key_change(tracked_ptr<TestServerState> s, http::request req, http::response_writer w) {
        auto body = co_await req.async_text();
        auto r = ts_verify(*s, req, body ? *body : string(), "key-change", TsAuth::kid);
        if (!r) {
            ts_answer_problem(*s, w, r.error());
            co_return;
        }
        auto inner = parse_jws(r->payload);
        if (!inner || inner->jwk.is_null() || !inner->kid.empty() || !inner->nonce.empty() || inner->url != r->jws.url) {
            ts_answer_problem(*s, w, ts_problem(errc::malformed, string("the inner JWS has no jwk, or a kid or a nonce, or another url")));
            co_return;
        }
        auto next = jwk_key(inner->jwk);
        if (!next) {
            ts_answer_problem(*s, w, ts_problem(errc::bad_public_key, string("a new key of no kind this server takes")));
            co_return;
        }
        string input = inner->signing_input();
        if (inner->alg != next->alg() || !jws_verify(*next, inner->alg.as_string_view(), bytes_of(input.as_string_view()), inner->signature.as_slice())) {
            ts_answer_problem(*s, w, ts_problem(errc::malformed, string("the inner JWS does not verify under the new key")));
            co_return;
        }
        auto p = json::parse(inner->payload);
        auto old = p ? jwk_key((*p)["oldKey"]) : nullopt;
        if (!p || encoding::detail::string_or((*p)["account"]) != r->jws.kid || !old || old->canonical != r->key.canonical) {
            ts_answer_problem(*s, w, ts_problem(errc::malformed, string("the inner payload's account or oldKey is not the signer's")));
            co_return;
        }
        std::lock_guard<std::mutex> g(s->lock);
        for (auto& [id, a] : s->accounts) {
            if (a.key.canonical == next->canonical) {
                TsProblem c = ts_problem(errc::malformed, string("the new key is another account's"));
                c.status = 409;
                c.location = s->url("account", id);
                ts_answer_problem(*s, w, c);
                co_return;
            }
        }
        auto& a = s->accounts[r->account];
        a.key = std::move(*next);
        ts_answer_json(*s, w, 200, ts_account_json(*s, a));
    }

    void ts_renewal_info(tracked_ptr<TestServerState> s, http::request req, http::response_writer w) {
        string id = req.path_value(string("id"));
        std::lock_guard<std::mutex> g(s->lock);
        for (auto& [cid, c] : s->certs) {
            if (c.ari_id == id) {
                time::datetime start, end;
                if (s->window_start) {
                    start = *s->window_start;
                    end = *s->window_end;
                } else {
                    int64_t nb = c.leaf->not_before().unix_seconds(), na = c.leaf->not_after().unix_seconds();
                    int64_t life = na - nb;
                    start = time::datetime::from_unix(nb + life * 2 / 3, time::zone::utc());
                    end = time::datetime::from_unix(nb + life * 2 / 3 + life / 9, time::zone::utc());
                }
                w.set_header(string("Retry-After"), string("21600"));
                w.set_header(string("Content-Type"), string("application/json"));
                w.write(json::object({{"suggestedWindow", json::object({{"start", ts_time(start)}, {"end", ts_time(end)}})}}).to_string());
                return;
            }
        }
        w.set_status(404);
        w.set_header(string("Content-Type"), string("application/problem+json"));
        w.write(json::object({{"type", string::concat(problem_prefix, "malformed")}, {"detail", "no certificate of that id"}, {"status", int64_t(404)}}).to_string());
    }

    void ts_directory(tracked_ptr<TestServerState> s, http::response_writer w) {
        json meta = json::object({{"externalAccountRequired", s->o.require_external_account}});
        if (!s->o.terms_of_service.empty()) {
            meta = meta.set(string("termsOfService"), json(s->o.terms_of_service));
        }
        if (!s->o.profiles.empty()) {
            json p = json::object({});
            for (auto& [k, v] : s->o.profiles) {
                p = p.set(k, json(v));
            }
            meta = meta.set(string("profiles"), p);
        }
        json d = json::object({{"newNonce", s->url("new-nonce")}, {"newAccount", s->url("new-account")}, {"newOrder", s->url("new-order")},
                               {"revokeCert", s->url("revoke-cert")}, {"keyChange", s->url("key-change")}, {"meta", meta}});
        if (s->o.renewal_info) {
            d = d.set(string("renewalInfo"), json(s->url("renewal-info")));
        }
        w.set_header(string("Content-Type"), string("application/json"));
        w.write(d.to_string());
    }
}

namespace sgcl::inline v1::net::acme {
    test_server::test_server(const options& o)
    : _s(make_tracked<detail::TestServerState>()) {
        using namespace detail;
        auto& s = *_s;
        s.o = o;
        s.keys = std::make_unique<TsKeys>();
        // the CA: a root, an intermediate it signs, and further roots that
        // cross-sign the intermediate's key for the alternate chains
        auto now = time::now();
        const int roots = 1 + (o.alternate_chains > 0 ? o.alternate_chains : 0);
        s.keys->intermediate.emplace(crypto::p256::private_key::generate());
        auto inter_spki = s.keys->intermediate->public_key().to_pkix_der();
        for (int i = 0; i < roots; ++i) {
            s.keys->roots.push_back(crypto::p256::private_key::generate());
            crypto::x509::certificate_template t;
            t.common_name = string::concat("sgcl acme test root ", string(std::to_string(i)));
            t.is_ca = true;
            t.not_before = now - 24 * hour;
            t.not_after = now + 3650 * 24 * hour;
            auto root = crypto::x509::create_certificate(t, s.keys->roots.back()).value();   // keys of the module's: no failure
            s.root_certs.push_back(root);
            s.pool.add(root);
            crypto::x509::certificate_template it;
            it.common_name = string("sgcl acme test intermediate");
            it.is_ca = true;
            it.max_path_length = 0;
            it.not_before = now - 24 * hour;
            it.not_after = now + 1825 * 24 * hour;
            s.intermediates.push_back(crypto::x509::create_certificate(it, inter_spki.as_slice(), root, s.keys->roots.back()).value());
        }
        // every name validated at validation_host
        string host = o.validation_host;
        s.validator.dial = [host](const net::url& u, async::stop_token) -> async::task<expected<net::connection, io::error>> {
            string port = string(std::to_string(u.effective_port()));
            string target = host.as_string_view().find(':') != std::string_view::npos ? string::concat("[", host, "]:", port) : string::concat(host, ":", port);
            co_return co_await net::tcp::async_connect(target, 10 * second);
        };
        s.validator.timeout = 10 * second;
        s.validator.proxy = http::proxy();   // the names at validation_host, never through the environment's proxy
        auto l = net::tcp::listen(o.address);
        if (!l) {
            throw std::runtime_error(std::string("sgcl::net::acme::test_server: ") + std::string(l.error().message().as_string_view()));
        }
        auto ep = l->local_endpoint();
        std::string addr = ep.address().is_v6() ? "[" + std::string(ep.address().to_string().as_string_view()) + "]" : std::string(ep.address().to_string().as_string_view());
        s.origin = string::concat(o.tls ? "https://" : "http://", string(addr), ":", string(std::to_string(ep.port())));
        s.base = string::concat(s.origin, "/acme");
        net::listener listener = *l;
        if (o.tls) {
            // its own certificate for the loopback, by the intermediate
            auto key = crypto::p256::private_key::generate();
            crypto::x509::certificate_template t;
            t.dns_names = {string("localhost")};
            crypto::x509::ip_address v4;
            v4.size = 4;
            v4.bytes[0] = byte(127);
            v4.bytes[3] = byte(1);
            crypto::x509::ip_address v6;
            v6.size = 16;
            v6.bytes[15] = byte(1);
            t.ip_addresses = {v4, v6};
            t.ext_key_usages = {crypto::x509::ext_key_usage::server_auth};
            auto spki = key.public_key().to_pkix_der();
            auto leaf = crypto::x509::create_certificate(t, spki.as_slice(), s.intermediates[0], *s.keys->intermediate).value();   // keys of the module's: no failure
            string chain = string::concat(ts_pem(leaf), ts_pem(s.intermediates[0]));
            auto key_pem = key.to_pem();
            tls::config cfg;
            cfg.identities = {tls::identity(chain, key_pem.as_span())};
            cfg.alpn = {string("http/1.1")};
            listener = tls::detail::make_listener(*l, cfg).value();
        }
        s.listener = listener;
        tracked_ptr<TestServerState> st = _s;
        s.srv.route("GET /acme/directory", [st](http::request, http::response_writer w) { ts_directory(st, w); });
        s.srv.route("HEAD /acme/new-nonce", [st](http::request, http::response_writer w) {
            w.set_header(string("Replay-Nonce"), st->new_nonce());
            w.set_header(string("Cache-Control"), string("no-store"));
            w.set_status(200);
        });
        s.srv.route("GET /acme/new-nonce", [st](http::request, http::response_writer w) {
            w.set_header(string("Replay-Nonce"), st->new_nonce());
            w.set_header(string("Cache-Control"), string("no-store"));
            w.set_status(204);
        });
        s.srv.route("POST /acme/new-account", [st](http::request r, http::response_writer w) { return ts_new_account(st, r, w); });
        s.srv.route("POST /acme/account/{id}", [st](http::request r, http::response_writer w) { return ts_account(st, r, w); });
        s.srv.route("POST /acme/new-order", [st](http::request r, http::response_writer w) { return ts_new_order(st, r, w); });
        s.srv.route("POST /acme/order/{id}", [st](http::request r, http::response_writer w) { return ts_order(st, r, w); });
        s.srv.route("POST /acme/authz/{id}", [st](http::request r, http::response_writer w) { return ts_authz(st, r, w); });
        s.srv.route("POST /acme/chall/{id}", [st](http::request r, http::response_writer w) { return ts_chall(st, r, w); });
        s.srv.route("POST /acme/finalize/{id}", [st](http::request r, http::response_writer w) { return ts_finalize(st, r, w); });
        s.srv.route("POST /acme/cert/{id}", [st](http::request r, http::response_writer w) { return ts_cert(st, r, w); });
        s.srv.route("POST /acme/cert/{id}/{alt}", [st](http::request r, http::response_writer w) { return ts_cert(st, r, w); });
        s.srv.route("POST /acme/revoke-cert", [st](http::request r, http::response_writer w) { return ts_revoke(st, r, w); });
        s.srv.route("POST /acme/key-change", [st](http::request r, http::response_writer w) { return ts_key_change(st, r, w); });
        s.srv.route("GET /acme/renewal-info/{id}", [st](http::request r, http::response_writer w) { ts_renewal_info(st, r, w); });
        s.srv.on_error = [](const string&) {};
        async::go([](http::server srv, net::listener l) -> async::task<> { (void)co_await srv.async_serve(l); }(s.srv, listener));
    }

    namespace {
        // What would change a moved-from server's state (DESIGN 675)
        void check_not_moved_from(const tracked_ptr<detail::TestServerState>& s) {
            if (!s) {
                throw invalid_argument("acme::test_server: moved from");
            }
        }
    }

    // A moved-from server (null state) answers as one closed for nothing:
    // no URL, no roots, no orders or certificates, nothing revoked
    string test_server::directory_url() const noexcept {
        return _s ? _s->url("directory") : string();
    }

    crypto::x509::certificate_pool test_server::roots() const noexcept {
        return _s ? _s->pool : crypto::x509::certificate_pool();
    }

    void test_server::fail_next(errc code, int count, const string& resource, duration retry_after) const {
        check_not_moved_from(_s);
        std::lock_guard<std::mutex> g(_s->lock);
        if (count > 0) {
            _s->faults.push_back(detail::TsFault{code, count, resource, retry_after});
        }
    }

    void test_server::set_renewal_window(const time::datetime& start, const time::datetime& end) const {
        check_not_moved_from(_s);
        std::lock_guard<std::mutex> g(_s->lock);
        _s->window_start = start;
        _s->window_end = end;
    }

    bool test_server::revoked(const crypto::x509::certificate& cert) const noexcept {
        if (!_s) {
            return false;
        }
        std::lock_guard<std::mutex> g(_s->lock);
        for (auto& [id, c] : _s->certs) {
            if (*c.leaf == cert) {
                return c.revoked;
            }
        }
        return false;
    }

    size_t test_server::orders() const noexcept {
        return _s ? _s->order_count.load() : 0;
    }

    size_t test_server::certificates() const noexcept {
        return _s ? _s->cert_count.load() : 0;
    }

    void test_server::close() const {
        if (_s) {
            _s->srv.close();
            // the external accounts' MAC keys zeroed under the lock a binding's
            // check reads them under (RULES 3.17): a binding after this is of
            // an unknown key id
            std::lock_guard<std::mutex> g(_s->lock);
            for (auto& e : _s->o.external_accounts) {
                e.hmac_key.clear();
            }
        }
    }
}

namespace sgcl::inline v1::net::acme {
    namespace detail {
        int status_of_code(errc c) noexcept {
            switch (c) {
                case errc::unauthorized:
                case errc::order_not_ready:
                case errc::user_action_required:
                    return 403;
                case errc::rate_limited: return 429;
                case errc::server_internal: return 500;
                case errc::account_does_not_exist: return 400;
                default: return 400;
            }
        }
    }
}

namespace sgcl::inline v1::net::acme {
    test_server::test_server(test_server&& o) noexcept
    : _s(std::move(o._s)) {
        o._s = nullptr;   // a tracked_ptr's move is a copy: the source would close what this one serves (DESIGN 675)
    }

    test_server& test_server::operator=(test_server&& o) noexcept {
        if (this != &o) {
            close();
            _s = std::move(o._s);
            o._s = nullptr;   // a tracked_ptr's move is a copy: the source would close what this one serves (DESIGN 675)
        }
        return *this;
    }

    // In a destructor the sweep runs (a test_server inside a garbage
    // object), a state that dies in the same sweep is left alone: it may be
    // destroyed already (core README, The rules, 5). A serving state is
    // held by its routes, which the serving server holds, so a dying one
    // was closed and has nothing to close (DESIGN 675)
    test_server::~test_server() {
        if (auto s = _s.if_alive()) {
            s->srv.close();
            // on a thread of the program, the MAC keys zeroed as close()
            // zeroes them (RULES 3.17); in a sweep (a server inside a managed
            // object) no lock is taken that a thread waiting for memory might
            // hold, the keys left to the state's own destructor
            if (!sgcl::detail::dies_in_sweep(this)) {
                std::lock_guard<std::mutex> g(s->lock);
                for (auto& e : s->o.external_accounts) {
                    e.hmac_key.clear();
                }
            }
        }
    }
}
