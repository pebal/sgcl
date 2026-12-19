//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The secret surface of net's auth protocols under the watch (package 1607;
// RULES 3.17, section 13 point 3; net_secret_watch.h): OAuth 2.0's client
// and its token source, OpenID Connect's provider and the bearer
// middleware, SAML's service provider, SASL's SCRAM on both sides.
//
// The roads that send a secret run against a peer of the test's own on a
// Unix socket in the test's temporary directory (net_auth_watch.h says
// why: a token request's body, a client's Basic credentials and a bearer
// token cross the hop in the clear, and the simulated network would keep
// them in managed segments of its own); the library's middleware is served
// by the library's server on such a socket too. SCRAM's exchange is in
// memory, as its API is. No socket of the machine's network, no keychain,
// no home directory.
//
// The watch searches before any collection can reach what the road made
// (tests/managed_scan.h collects before the road, and again only after the
// search), so a case asserts a road whose work ended: close(), done, an
// error. That a holder dropped without close() leaves nothing once
// collected is another assertion, made by a search after the collection,
// as package 1608's tests make it; every HTTP client, provider and token
// source a road here makes is closed (SCRAM's two sides gain close() with
// package 1608).
//
// The secrets searched for, in a freed block of any thread during the road
// and its collection and in the managed pages with the collector parked:
// the client's secret as given, as its form-urlencoded text and as the
// base64 of its Basic credentials; every access and refresh token the
// server issues, as given and form-urlencoded where a body carries it; the
// HTTP client's password; the SP's signing key; SCRAM's password, salted
// password, client key, stored and server keys and the proof; the PKCE
// verifier and the device code (crypto::secret_text since DESIGN 1608), as
// given and form-urlencoded. The authorization code is the program's text
// (it came in the redirect's query, a received head: DESIGN 1406, 1608)
// and a plain field of the token request's form, joined in a managed
// string before the secret fields (DESIGN 1608): searched in freed blocks
// alone, as given and form-urlencoded. A
// bearer token the library's server reads in a request's head is named by
// the form only the library's own request makes of it (its form-urlencoded
// text in an introspection's body): its bytes, and every form of a JWT,
// are the head's, which RULES 3.6 b leaves outside the count (DESIGN 1406).
#include <sgcl/async/coroutine.h>
#include <sgcl/async/timer.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/pbkdf2.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net/oidc.h>
#include <sgcl/net/saml.h>
#include <sgcl/net/sasl.h>
#include <sgcl/net/http/test.h>
#include <sgcl/net/simulated_network.h>
#include <sgcl/crypto/xmldsig.h>
#include <sgcl/crypto/rsa.h>
#include <src/net/oidc/bearer_auth_state.h>
#include <tests/crypto/net_ssh_watch.h>
#include <tests/common/temp_dir.h>
#include <tests/crypto/net_auth_watch.h>
#include <tests/crypto/net_secret_watch.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

using namespace sgcl;
using namespace secret_watch;
using namespace auth_watch;
namespace oauth2 = sgcl::net::oauth2;
namespace http = sgcl::net::http;

namespace {
    constexpr std::string_view ClientId = "watch-client";

    std::string text(const string& s) {
        return std::string(s.as_string_view());
    }

    template<class T>
    auto done(async::task<T> t) {
        return async::spawn(std::move(t)).wait();
    }

    // Until the flag is set, a net of 30 s
    bool until(const std::atomic<bool>& flag) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!flag.load() && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return flag.load();
    }

    // --- OAuth 2.0 ------------------------------------------------------

    constexpr size_t Tokens = 16;

    // The authorization server's secrets: the client's secret (and a wrong
    // one), every token it issues, the codes; made before the watch, on the
    // stack, with the forms the roads write them in
    struct AsSecrets {
        Text<48> secret, wrong;
        Text<96> secret_form, wrong_form;
        Text<160> basic;   // "Basic " and the base64 of the id and the escaped secret: what the server expects
        Text<112> access[Tokens];
        Text<160> access_form[Tokens];
        Text<32> refresh[Tokens];
        Text<64> refresh_form[Tokens];
        Text<32> refused;   // a refresh token the server refuses
        Text<64> refused_form;
        Text<48> code, device_code;
        Text<96> code_form, device_form;

        AsSecrets() {
            make_token(secret, 40);
            make_token(wrong, 40);
            put_form(secret_form, secret.view());
            put_form(wrong_form, wrong.view());
            Text<160> pair;
            pair.put(ClientId);
            pair.put(":");
            pair.put(secret_form.view());
            basic.put("Basic ");
            put_base64(basic, pair.view());
            for (size_t i = 0; i < Tokens; ++i) {
                make_token(access[i], i % 4 == 0 ? 100 : 28);   // past a secret_text's 64 inline bytes, and within them
                put_form(access_form[i], access[i].view());
                make_token(refresh[i], 24);
                put_form(refresh_form[i], refresh[i].view());
            }
            make_token(refused, 24);
            put_form(refused_form, refused.view());
            make_token(code, 32);
            put_form(code_form, code.view());
            make_token(device_code, 32);
            put_form(device_form, device_code.view());
        }

        void name(Known& k) const {
            k.add("client secret", secret.view());
            k.add("client secret", secret_form.view());
            k.add("wrong secret", wrong.view());
            k.add("wrong secret", wrong_form.view());
            for (size_t i = 0; i < Tokens; ++i) {
                k.add("access tokens", access[i].view());
                k.add("token forms", access_form[i].view());
                k.add("refresh tokens", refresh[i].view());
                k.add("token forms", refresh_form[i].view());
            }
            k.add("refresh tokens", refused.view());
            k.add("token forms", refused_form.view());
            k.add_outside("authorization code", code.view(), AllForms, "the program's text given to oauth2::config::exchange (a received head's, DESIGN 1406)");
            k.add_outside("authorization code", code_form.view(), AllForms, "a plain field of the token request's form, joined in a managed string (DESIGN 1608)");
            k.add("device code", device_code.view());
            k.add("device code", device_form.view());
        }
    };

    // The server of the case: RFC 6749's token endpoint (four grants), RFC
    // 8628's device endpoint, RFC 7009's revocation, RFC 7662's
    // introspection, and a resource that takes the current access token.
    // Each check of what it heard counted, so that the case knows the
    // forms it searched for are the ones the roads wrote
    struct As {
        const AsSecrets& s;
        std::mutex lock;
        size_t issued = 0;                 // the next token
        size_t current = 0;                // the last issued: the resource takes it
        size_t heard = 0;                  // requests whose secrets were the expected forms
        size_t refused = 0;                // answered with an error, as the road asked
        int device_polls = 0;
        bool api_refused_once = false;
        std::string_view verifier;         // the road's PKCE verifier, set before the exchange
        std::atomic<bool> hold{false}, held{false}, release{false};

        explicit As(const AsSecrets& secrets)
        : s(secrets) {
        }

        static void error(PeerAnswer& a, int status, std::string_view code) {
            char body[96];
            const int n = std::snprintf(body, sizeof body, "{\"error\":\"%.*s\"}", int(code.size()), code.data());
            a.status(status);
            a.json(std::string_view(body, size_t(n)));
        }

        void issue(PeerAnswer& a) {
            const size_t i = issued++;
            ASSERT_LT(i, Tokens) << "more tokens than the case made";
            current = i;
            char head[64];
            a.header("Cache-Control", "no-store");
            a.json("{\"access_token\":\"");
            a.body(s.access[i].view());
            a.body("\",\"token_type\":\"Bearer\",\"expires_in\":3600,\"refresh_token\":\"");
            a.body(s.refresh[i].view());
            const int n = std::snprintf(head, sizeof head, "\",\"scope\":\"read\",\"tenant\":\"t%zu\"}", i);
            a.body(std::string_view(head, size_t(n)));
        }

        bool client_ok(const PeerRequest& r) {
            const std::string_view auth = r.header("Authorization");
            if (!auth.empty()) {
                return auth == s.basic.view();
            }
            return PeerRequest::field(r.body, "client_id") == ClientId && PeerRequest::field(r.body, "client_secret") == s.secret_form.view();
        }

        void serve(const PeerRequest& r, PeerAnswer& a) {
            std::lock_guard<std::mutex> l(lock);
            const std::string_view path = r.path();
            if (r.method == "GET" && path == "/api") {
                // the resource: once a 401 of invalid_token, so that a
                // source's client refreshes and sends again
                if (r.header("Authorization").substr(0, 7) != "Bearer " || r.header("Authorization").substr(7) != s.access[current].view()) {
                    a.status(401);
                    a.header("WWW-Authenticate", "Bearer error=\"invalid_token\"");
                    return;
                }
                if (!api_refused_once) {
                    api_refused_once = true;
                    a.status(401);
                    a.header("WWW-Authenticate", "Bearer error=\"invalid_token\"");
                    return;
                }
                ++heard;
                a.body("the resource");
                return;
            }
            if (r.method != "POST") {
                a.status(404);
                return;
            }
            if (!client_ok(r)) {
                ++refused;
                a.header("WWW-Authenticate", "Basic realm=\"as\"");
                error(a, 401, "invalid_client");
                return;
            }
            const std::string_view form = r.body;
            if (path == "/token") {
                const std::string_view grant = PeerRequest::field(form, "grant_type");
                if (grant == "client_credentials") {
                    ++heard;
                    issue(a);
                } else if (grant == "authorization_code") {
                    Text<96> verifier;
                    put_form(verifier, this->verifier);
                    if (PeerRequest::field(form, "code") != s.code_form.view() || PeerRequest::field(form, "code_verifier") != verifier.view()) {
                        error(a, 400, "invalid_grant");
                        return;
                    }
                    ++heard;
                    issue(a);
                } else if (grant == "refresh_token") {
                    const std::string_view rt = PeerRequest::field(form, "refresh_token");
                    if (rt == s.refused_form.view()) {
                        ++refused;
                        error(a, 400, "invalid_grant");
                        return;
                    }
                    bool known = false;
                    for (size_t i = 0; i < Tokens; ++i) {
                        known = known || rt == s.refresh_form[i].view();
                    }
                    if (!known) {
                        error(a, 400, "invalid_grant");
                        return;
                    }
                    ++heard;
                    if (hold.load()) {
                        // a close() in the middle: the answer waits for it
                        held.store(true);
                        lock.unlock();
                        (void)until(release);
                        lock.lock();
                        hold.store(false);
                    }
                    issue(a);
                } else if (grant == "urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code") {   // as the form escapes it
                    if (PeerRequest::field(form, "device_code") != s.device_form.view()) {
                        error(a, 400, "invalid_grant");
                        return;
                    }
                    ++heard;
                    ++device_polls;
                    if (device_polls % 3 == 1) {
                        error(a, 400, "authorization_pending");
                    } else if (device_polls % 3 == 2) {
                        error(a, 400, "slow_down");
                    } else {
                        issue(a);
                    }
                } else {
                    error(a, 400, "unsupported_grant_type");
                }
                return;
            }
            if (path == "/device") {
                ++heard;
                a.json("{\"device_code\":\"");
                a.body(s.device_code.view());
                a.body("\",\"user_code\":\"WDJB-MJHT\",\"verification_uri\":\"http://as.test/device\",\"expires_in\":7200,\"interval\":1}");
                return;
            }
            if (path == "/revoke" || path == "/introspect") {
                const std::string_view tok = PeerRequest::field(form, "token");
                bool known = false;
                for (size_t i = 0; i < Tokens; ++i) {
                    known = known || tok == s.access_form[i].view() || tok == s.refresh_form[i].view();
                }
                if (!known) {
                    error(a, 400, "invalid_request");
                    return;
                }
                ++heard;
                if (path == "/introspect") {
                    a.json("{\"active\":true,\"scope\":\"read\",\"client_id\":\"watch-client\",\"token_type\":\"Bearer\",\"sub\":\"ann\",\"aud\":\"api\"}");
                }
                return;
            }
            a.status(404);
        }
    };

    oauth2::config config_of(const UnixHttpPeer& peer, const AsSecrets& s) {
        oauth2::config c;
        c.client_id = string(ClientId);
        c.client_secret = crypto::secret_text(s.secret.view());
        c.endpoints.authorization = "http://as.test/authorize";
        c.endpoints.token = "http://as.test/token";
        c.endpoints.device_authorization = "http://as.test/device";
        c.endpoints.revocation = "http://as.test/revoke";
        c.endpoints.introspection = "http://as.test/introspect";
        c.redirect_url = "http://app.test/callback";
        c.scopes = {string("read")};
        c.http = client_of(peer);
        c.http.connect_timeout = std::chrono::hours(1);   // the device flow's manual clock moves by hours at most
        c.http.timeout = std::chrono::hours(1);
        return c;
    }

    // A token the program held, expired: a source made of it refreshes
    oauth2::token expired_of(const AsSecrets& s, size_t i) {
        oauth2::token t;
        t.access_token = crypto::secret_text(s.access[i].view());
        t.refresh_token = crypto::secret_text(s.refresh[i].view());
        t.expiry = time::datetime::from_unix(1000, time::zone::utc());
        return t;
    }

    struct OAuth2Road {
        size_t steps = 0;
        size_t refused = 0;
    };

    // The device flow polled under the manual clock: the server answers
    // pending, then slow_down (five seconds more), then the token; the
    // time moved a second at a time until the task ends, never waited for
    SGCL_NOINLINE bool device_flow(const oauth2::config& c, OAuth2Road& r) {
        auto d = c.device_authorize();
        auto d2 = done(c.async_device_authorize());
        if (!d || !d2) {
            ADD_FAILURE() << "device authorization: " << (d ? std::string() : text(d.error().message())) << " / " << (d2 ? std::string() : text(d2.error().message()));
            return false;
        }
        bool ok = false;
        {
            async::manual_clock clock;
            clock.install();
            auto polled = async::spawn(c.async_device_token(*d));
            for (int i = 0; i < 600 && !polled.done(); ++i) {
                clock.advance(std::chrono::seconds(1));
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            auto t = polled.wait();
            ok = t.has_value() && !t->access_token.empty();
            EXPECT_TRUE(ok) << "device token: " << (t ? std::string("empty") : text(t.error().message()));
            // the blocking form, stopped before its first poll: no request
            async::stop_source stop;
            stop.request_stop();
            auto stopped = c.device_token(*d2, stop.token());
            r.refused += !stopped && stopped.error().transport() ? 1 : 0;
        }
        return ok;
    }

    SGCL_NOINLINE void oauth2_road(const UnixHttpPeer& peer, const AsSecrets& s, As& as, Known& k, OAuth2Road& r) {
        auto step = [&](int line, bool ok) {
            r.steps += ok ? 1 : 0;
            EXPECT_TRUE(ok) << "the road's step at line " << line;
        };
        const oauth2::config c = config_of(peer, s);
        // a wrong secret refused, by Basic and in the form
        oauth2::config bad = c;
        bad.client_secret = crypto::secret_text(s.wrong.view());
        r.refused += bad.client_credentials() ? 0 : 1;
        bad.auth = oauth2::client_auth::post;
        r.refused += done(bad.async_client_credentials()) ? 0 : 1;
        bad.client_secret.clear();
        // the client's own token, client_secret_basic and client_secret_post
        auto t0 = c.client_credentials();
        step(__LINE__, t0.has_value() && t0->valid() && t0->access_token.equals(s.access[0].view()));
        oauth2::config post = c;
        post.auth = oauth2::client_auth::post;
        auto t1 = done(post.async_client_credentials());
        step(__LINE__, t1.has_value() && t1->refresh_token.equals(s.refresh[1].view()));
        // the authorization code with PKCE: the URL, then the exchange
        const oauth2::pkce p = oauth2::pkce::generate();
        k.add("pkce verifier", p.verifier.as_string_view());
        {
            std::lock_guard<std::mutex> l(as.lock);
            as.verifier = p.verifier.as_string_view();
        }
        const string url = c.authorization_url(string("state-of-the-watch"), p, {{string("nonce"), string("n-0")}});
        step(__LINE__, url.as_string_view().find("code_challenge=") != std::string_view::npos);
        const string code(s.code.view());
        auto t2 = post.exchange(code, p);
        step(__LINE__, t2.has_value());
        auto t3 = done(c.async_exchange(code, p));
        step(__LINE__, t3.has_value());
        // refresh, both forms; a refresh token the server refuses
        auto t4 = c.refresh(*t2);
        step(__LINE__, t4.has_value() && t4->access_token.equals(s.access[4].view()));
        auto t5 = done(post.async_refresh(*t3));
        step(__LINE__, t5.has_value());
        oauth2::token gone = expired_of(s, 0);
        gone.refresh_token = crypto::secret_text(s.refused.view());
        r.refused += c.refresh(gone) ? 0 : 1;
        // revocation and introspection, both forms
        step(__LINE__, c.revoke(t4->access_token.as_string_view(), string("access_token")).has_value());
        step(__LINE__, done(post.async_revoke(t4->refresh_token.clone(), string("refresh_token"))).has_value());
        auto info = c.introspect(t5->access_token.as_string_view());
        step(__LINE__, info.has_value() && info->active);
        step(__LINE__, done(post.async_introspect(t5->refresh_token.clone())).has_value());
        // the device flow
        step(__LINE__, device_flow(c, r));
        // a token source of a token: refreshed when expired, asked again,
        // its client's request answered 401 invalid_token once (refreshed
        // and sent again); one of the client's credentials
        const oauth2::token_source src = c.source(expired_of(s, 4));
        auto a = src.token();
        step(__LINE__, a.has_value());
        step(__LINE__, src.refresh().has_value());
        step(__LINE__, done(src.async_token()).has_value());
        step(__LINE__, done(src.async_refresh()).has_value());
        const http::client web = src.client();
        auto res = web.get(string("http://as.test/api"));
        step(__LINE__, res.has_value() && res->status() == 200 && res->text().has_value());
        const http::client web2 = src.client(client_of(peer));
        auto res2 = web2.get(string("http://as.test/api"));
        step(__LINE__, res2.has_value() && res2->status() == 200 && res2->text().has_value());
        const oauth2::token_source own = post.source();
        step(__LINE__, own.token().has_value());
        own.close();
        src.close();
        r.refused += src.token() ? 0 : 1;   // closed
        r.refused += web.get(string("http://as.test/api")) ? 0 : 1;
        web2.close();
        // a close() in the middle of a refresh: the server's answer comes
        // after it, its token kept by nobody
        const oauth2::token_source mid = c.source(expired_of(s, 8));
        as.hold.store(true);
        auto pending = async::spawn(mid.async_refresh());
        step(__LINE__, until(as.held));
        mid.close();
        as.release.store(true);
        r.refused += pending.wait() ? 0 : 1;
        c.http.close();
    }
}

// Every request of oauth2::config in its blocking and its task form, with
// client_secret_basic and client_secret_post: a wrong secret refused, the
// client's own token, the authorization code with PKCE, refresh (a refresh
// token refused among them), revocation, introspection, the device flow;
// token sources of a token and of the client's credentials, their clients
// sending the token (a 401 of invalid_token answered by a refresh), their
// close(), a close() in the middle of a refresh. Nothing of the client's
// secret or of any token the server issued lies in a freed block or in
// managed memory
TEST(NetAuthSecretsWatch_Tests, OAuth2ClientAndSourcesLeaveNoSecretBehind) {
    const AsSecrets s;
    As as(s);
    sgcl_test::TempDir dir("w");
    UnixHttpPeer peer((dir.path() / "as").string(), [&as](const PeerRequest& r, PeerAnswer& a) { as.serve(r, a); });
    Known k;
    s.name(k);
    OAuth2Road r;
    const Outcome o = run(k, false, [&] { oauth2_road(peer, s, as, k, r); });
    peer.stop();
    EXPECT_EQ(r.steps, 20u);
    EXPECT_EQ(r.refused, 7u);
    EXPECT_GE(as.heard, 20u) << "the server heard fewer secrets in their forms than the road sent";
    EXPECT_EQ(as.refused, 3u);   // the two wrong secrets, the refused refresh token
    expect_clean("oauth2::config and token_source", k, o);
}

// --- SASL's SCRAM ----------------------------------------------------------------

namespace {
    namespace sasl = sgcl::net::sasl;

    // RFC 5802 3's keys of a password, worked out here from the
    // definitions (PBKDF2 of the password, HMACs of "Client Key" and
    // "Server Key", the hash of the client key), on the stack
    struct ScramKeys {
        unsigned char salted[32] = {}, client[32] = {}, stored[32] = {}, server[32] = {};
        size_t n = 0;
        sasl::scram_hash h;

        ScramKeys(sasl::scram_hash hash, std::string_view password, span<const byte> salt, uint32_t iterations)
        : h(hash) {
            const span<const byte> pw(reinterpret_cast<const byte*>(password.data()), password.size());
            const auto ck = bytes_of("Client Key");
            const auto sk = bytes_of("Server Key");
            if (h == sasl::scram_hash::sha256) {
                n = 32;
                const crypto::secret_bytes sp = crypto::pbkdf2<crypto::sha256>::derive(pw, salt, iterations, n);
                std::memcpy(salted, sp.as_span().data(), n);
                put(client, crypto::hmac<crypto::sha256>::of(ck, sp.as_span()));
                put(stored, crypto::sha256::of(span<const byte>(reinterpret_cast<const byte*>(client), n)));
                put(server, crypto::hmac<crypto::sha256>::of(sk, sp.as_span()));
            } else {
                n = 20;
                const crypto::secret_bytes sp = crypto::pbkdf2<crypto::sha1>::derive(pw, salt, iterations, n);
                std::memcpy(salted, sp.as_span().data(), n);
                put(client, crypto::hmac<crypto::sha1>::of(ck, sp.as_span()));
                put(stored, crypto::sha1::of(span<const byte>(reinterpret_cast<const byte*>(client), n)));
                put(server, crypto::hmac<crypto::sha1>::of(sk, sp.as_span()));
            }
        }

        ScramKeys(const ScramKeys&) = delete;
        ScramKeys& operator=(const ScramKeys&) = delete;

        ~ScramKeys() {
            crypto::detail::secure_zero(salted, sizeof salted);
            crypto::detail::secure_zero(client, sizeof client);
            crypto::detail::secure_zero(stored, sizeof stored);
            crypto::detail::secure_zero(server, sizeof server);
        }

        void name(Known& k, const char* group) const {
            k.add(group, salted, n);
            k.add(group, client, n);
            k.add(group, stored, n);
            k.add(group, server, n);
        }

        // The keys as derive() and parse() hold them: the stored and the
        // server key, the case's control that both sides work out the same
        bool same_as(const sasl::scram_credentials& c) const noexcept {
            return c.stored_key.size() == n && c.server_key.size() == n && std::memcmp(c.stored_key.as_span().data(), stored, n) == 0 &&
                   std::memcmp(c.server_key.as_span().data(), server, n) == 0;
        }

        // The proof of an exchange (RFC 5802 3): the client key XOR the
        // HMAC of the stored key over AuthMessage, which is the
        // client-first message without its GS2 header, the server-first,
        // and the client-final without its proof
        void proof(std::string_view client_first, std::string_view server_first, std::string_view client_final, unsigned char* out) const {
            const size_t gs2 = client_first.find(',', client_first.find(',') + 1) + 1;
            const size_t p = client_final.rfind(",p=");
            ASSERT_NE(p, std::string_view::npos);
            std::string auth;   // plain memory; public text (the three messages bar the proof)
            auth.reserve(client_first.size() + server_first.size() + client_final.size() + 2);
            auth.append(client_first.substr(gs2)).append(",").append(server_first).append(",").append(client_final.substr(0, p));
            const span<const byte> m(reinterpret_cast<const byte*>(auth.data()), auth.size());
            const span<const byte> key(reinterpret_cast<const byte*>(stored), n);
            if (h == sasl::scram_hash::sha256) {
                const auto sig = crypto::hmac<crypto::sha256>::of(m, key);
                for (size_t i = 0; i < n; ++i) {
                    out[i] = client[i] ^ uint8_t(sig[i]);
                }
            } else {
                const auto sig = crypto::hmac<crypto::sha1>::of(m, key);
                for (size_t i = 0; i < n; ++i) {
                    out[i] = client[i] ^ uint8_t(sig[i]);
                }
            }
        }

    private:
        template<size_t N>
        void put(unsigned char* to, const array<byte, N>& a) noexcept {
            std::memcpy(to, a.data(), N);
        }
    };

    struct ScramRoad {
        size_t steps = 0;
        size_t refused = 0;
    };

    // One exchange of a client and a server, the proof named to the watch;
    // whether each side took the other
    SGCL_NOINLINE bool scram_exchange(sasl::scram_client& c, sasl::scram_server& s, const ScramKeys& keys, Known& k) {
        const string cf = c.first();
        auto sf = s.first(cf.as_string_view());
        if (!sf) {
            return false;
        }
        auto cfin = c.final(sf->as_string_view());
        if (!cfin) {
            return false;
        }
        unsigned char proof[32];
        keys.proof(cf.as_string_view(), sf->as_string_view(), cfin->as_string_view(), proof);
        k.add("scram proofs", proof, keys.n);
        crypto::detail::secure_zero(proof, sizeof proof);
        auto sfin = s.final(cfin->as_string_view());
        if (!sfin) {
            return false;
        }
        return c.verify(sfin->as_string_view()).has_value() && c.verified() && s.authenticated();
    }

    SGCL_NOINLINE void scram_road(std::string_view password, std::string_view wrong, Known& k, ScramRoad& r) {
        auto step = [&](int line, bool ok) {
            r.steps += ok ? 1 : 0;
            EXPECT_TRUE(ok) << "the road's step at line " << line;
        };
        // the credentials: of a random salt, of a given one, written as
        // RFC 5803's text and read back, copied, moved, assigned
        const sasl::scram_credentials c256 = sasl::scram_credentials::derive(password);
        const ScramKeys k256(sasl::scram_hash::sha256, password, span<const byte>(c256.salt.data(), c256.salt.size()), c256.iterations);
        k256.name(k, "scram keys");
        step(__LINE__, k256.same_as(c256));
        const vector<byte> salt = {byte(0x51), byte(0xA7), byte(0x0C), byte(0x9E), byte(0x33), byte(0xD2), byte(0x48), byte(0x6B),
                                   byte(0x15), byte(0xF0), byte(0x7A), byte(0x2D), byte(0xC4), byte(0x89), byte(0x06), byte(0xBB)};
        const sasl::scram_credentials c1 = sasl::scram_credentials::derive(password, sasl::scram_hash::sha1, salt, 4096);
        const ScramKeys k1(sasl::scram_hash::sha1, password, span<const byte>(salt.data(), salt.size()), 4096);
        k1.name(k, "scram keys");
        step(__LINE__, k1.same_as(c1));
        const crypto::secret_text line = c256.to_string();
        auto back = sasl::scram_credentials::parse(line.as_string_view());
        step(__LINE__, back.has_value() && k256.same_as(*back));
        r.refused += sasl::scram_credentials::parse("SCRAM-SHA-256$4096:AAAA$BBBB") ? 0 : 1;
        sasl::scram_credentials copy(c1);
        sasl::scram_credentials moved(std::move(copy));
        sasl::scram_credentials assigned;
        assigned = moved;
        assigned = std::move(moved);
        step(__LINE__, k1.same_as(assigned));
        // the lookups hand out a copy of the test's credentials: a closure
        // keeps no key (a managed closure's keys stay until its sweep)
        const sasl::scram_credentials* const known256 = &c256;
        const sasl::scram_credentials* const known1 = &c1;
        auto lookup256 = [known256](const string& user) -> optional<sasl::scram_credentials> {
            return user == "ann" ? optional<sasl::scram_credentials>(*known256) : nullopt;
        };
        auto lookup1 = [known1](const string& user) -> optional<sasl::scram_credentials> {
            return user == "ann" ? optional<sasl::scram_credentials>(*known1) : nullopt;
        };
        // SCRAM-SHA-256, plain
        {
            sasl::scram_client c(sasl::scram_hash::sha256, "ann", password);
            sasl::scram_server s(sasl::scram_hash::sha256, lookup256);
            step(__LINE__, c.mechanism() == "SCRAM-SHA-256");
            step(__LINE__, scram_exchange(c, s, k256, k));
            step(__LINE__, s.user() == "ann" && s.authzid().empty());
        }
        // SCRAM-SHA-1-PLUS, bound to a channel's tls-exporter bytes, acting
        // as another identity
        {
            vector<byte> binding(32, byte(0x5C));
            sasl::scram_client::options co;
            co.authzid = "bob";
            co.binding = sasl::channel_binding::tls_exporter;
            co.binding_data = binding;
            sasl::scram_server::options so;
            so.tls_exporter = binding;
            so.plus_offered = true;
            sasl::scram_client c(sasl::scram_hash::sha1, "ann", password, co);
            sasl::scram_server s(sasl::scram_hash::sha1, lookup1, so);
            step(__LINE__, c.mechanism() == "SCRAM-SHA-1-PLUS");
            step(__LINE__, scram_exchange(c, s, k1, k));
            step(__LINE__, s.authzid() == "bob");
        }
        // a wrong password: the server refuses the proof, the client's keys
        // of it named too
        {
            const ScramKeys kw(sasl::scram_hash::sha256, wrong, span<const byte>(c256.salt.data(), c256.salt.size()), c256.iterations);
            kw.name(k, "wrong keys");
            sasl::scram_client c(sasl::scram_hash::sha256, "ann", wrong);
            sasl::scram_server s(sasl::scram_hash::sha256, lookup256);
            const string cf = c.first();
            auto sf = s.first(cf.as_string_view());
            ASSERT_TRUE(sf.has_value());
            auto cfin = c.final(sf->as_string_view());
            r.refused += cfin && !s.final(cfin->as_string_view()) && !s.authenticated() ? 1 : 0;
        }
        // a user the server does not know: answered as one it knows, then refused
        {
            sasl::scram_client c(sasl::scram_hash::sha256, "nobody", password);
            sasl::scram_server s(sasl::scram_hash::sha256, lookup256);
            const string cf = c.first();
            auto sf = s.first(cf.as_string_view());
            ASSERT_TRUE(sf.has_value());
            auto cfin = c.final(sf->as_string_view());
            r.refused += cfin && !s.final(cfin->as_string_view()) ? 1 : 0;
        }
        // a server's signature that is not the one: the client refuses it
        {
            sasl::scram_client c(sasl::scram_hash::sha256, "ann", password);
            sasl::scram_server s(sasl::scram_hash::sha256, lookup256);
            const string cf = c.first();
            auto sf = s.first(cf.as_string_view());
            ASSERT_TRUE(sf.has_value());
            auto cfin = c.final(sf->as_string_view());
            if (cfin) {
                unsigned char proof[32];
                k256.proof(cf.as_string_view(), sf->as_string_view(), cfin->as_string_view(), proof);
                k.add("scram proofs", proof, k256.n);
                crypto::detail::secure_zero(proof, sizeof proof);
            }
            r.refused += !c.verify("v=AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=") && !c.verified() ? 1 : 0;
        }
        // the server's side dropped half-way: the client-first answered,
        // no client-final ever comes (the connection's end)
        {
            sasl::scram_client c(sasl::scram_hash::sha256, "ann", password);
            sasl::scram_server s(sasl::scram_hash::sha256, lookup256);
            const string cf = c.first();
            r.refused += s.first(cf.as_string_view()) && !s.authenticated() ? 1 : 0;
            c.close();   // the exchange ended as a program ends one it gives up (DESIGN 1608)
            s.close();
        }
        // an exchange that fails half-way: a server-first that is no
        // answer to this client (its nonce not the client's)
        {
            sasl::scram_client c(sasl::scram_hash::sha256, "ann", password);
            (void)c.first();
            r.refused += c.final("r=not-this-clients-nonce,s=QUJD,i=4096") ? 0 : 1;
        }
    }
}

// Both sides of SCRAM-SHA-256 and SCRAM-SHA-1(-PLUS) in memory, as the API
// is: the credentials derived (a random salt, a given one), written as RFC
// 5803's text and read back, copied, moved and assigned; exchanges that
// succeed; a wrong password, a user not known, a server's signature that is
// not the one, an exchange that fails half-way. Nothing of the password,
// of the keys RFC 5802 derives from it or of a proof lies in a freed block
// or in managed memory
TEST(NetAuthSecretsWatch_Tests, ScramLeavesNoSecretBehind) {
    constexpr std::string_view Password = "Wq4/Tz9+Kd2=Lx7/Hm5+";
    constexpr std::string_view Wrong = "Jn8+Rc3/Vy6=Pb1+Gs0/";
    Known k;
    k.add("password", Password);
    k.add("password", Wrong);
    ScramRoad r;
    const Outcome o = run(k, false, [&] { scram_road(Password, Wrong, k, r); });
    EXPECT_EQ(r.steps, 10u);
    EXPECT_EQ(r.refused, 6u);
    EXPECT_GE(k.parts_of("scram proofs"), 3u);
    expect_clean("sasl::scram_client, scram_server and scram_credentials", k, o);
}


// --- OpenID Connect: the provider ---------------------------------------------------

namespace {
    namespace oidc = sgcl::net::oidc;

    constexpr std::string_view Issuer = "http://op.test";

    // The provider's half of the peer: discovery behind Basic (the HTTP
    // client's credentials), its keys, userinfo for the current access
    // token; every other path the authorization server's
    struct Op {
        As& as;
        const AsSecrets& s;
        std::string jwks;           // public: the provider's keys
        Text<96> basic;             // "Basic " and the base64 of "ann:" and the password
        std::atomic<size_t> asked{0};
        std::atomic<size_t> challenged{0};

        Op(As& a, const AsSecrets& secrets, const crypto::jose::jwk& key, std::string_view password)
        : as(a), s(secrets), jwks(text(crypto::jose::jwk_set{key.public_key()}.to_json())) {
            Text<64> pair;
            pair.put("ann:");
            pair.put(password);
            basic.put("Basic ");
            put_base64(basic, pair.view());
        }

        void serve(const PeerRequest& r, PeerAnswer& a) {
            const std::string_view path = r.path();
            if (path == "/.well-known/openid-configuration") {
                if (r.header("Authorization") != basic.view()) {
                    challenged.fetch_add(1);
                    a.status(401);
                    a.header("WWW-Authenticate", "Basic realm=\"op\"");
                    return;
                }
                asked.fetch_add(1);
                a.json("{\"issuer\":\"http://op.test\",\"authorization_endpoint\":\"http://op.test/authorize\",\"token_endpoint\":\"http://op.test/token\","
                       "\"userinfo_endpoint\":\"http://op.test/userinfo\",\"jwks_uri\":\"http://op.test/jwks\",\"revocation_endpoint\":\"http://op.test/revoke\","
                       "\"introspection_endpoint\":\"http://op.test/introspect\",\"device_authorization_endpoint\":\"http://op.test/device\"}");
                return;
            }
            if (path == "/jwks") {
                asked.fetch_add(1);
                a.json(jwks);
                return;
            }
            if (path == "/userinfo") {
                std::lock_guard<std::mutex> l(as.lock);
                const std::string_view auth = r.header("Authorization");
                if (auth.substr(0, 7) != "Bearer " || auth.substr(7) != s.access[as.current].view()) {
                    a.status(401);
                    a.header("WWW-Authenticate", "Bearer error=\"invalid_token\"");
                    return;
                }
                ++as.heard;
                a.json("{\"sub\":\"ann\",\"email\":\"ann@example.test\"}");
                return;
            }
            as.serve(r, a);
        }
    };

    // An ID token of the provider's (Core 2): not a credential, the API's
    // string; signed by the provider's key
    string id_token_of(const crypto::jose::jwk& key, std::string_view aud, std::string_view nonce) {
        const int64_t now = time::now().unix_seconds();
        char claims[320];
        const int n = std::snprintf(claims, sizeof claims, "{\"iss\":\"http://op.test\",\"sub\":\"ann\",\"aud\":\"%.*s\",\"exp\":%lld,\"iat\":%lld,\"nonce\":\"%.*s\"}",
                                    int(aud.size()), aud.data(), static_cast<long long>(now + 600), static_cast<long long>(now), int(nonce.size()), nonce.data());
        return crypto::jose::jwt::sign(value_of(encoding::json::parse(std::string_view(claims, size_t(n)))), key);
    }

    http::client given_client(const UnixHttpPeer& peer, std::string_view password) {
        http::client c = client_of(peer);
        c.credentials = http::credentials{string("ann"), crypto::secret_text(password)};
        return c;
    }

    // discover(issuer) makes the provider's own client, which the program
    // cannot point at the peer: a provider of the simulated network's main
    // host, its discovery served by the library's server. Nothing secret
    // passes (no credentials, no token); the provider is closed
    SGCL_NOINLINE bool own_client_provider() {
        net::simulated_network sim;
        sim.install();
        auto l = net::tcp::listen("10.0.0.1:80");
        if (!l) {
            return false;
        }
        http::server srv;
        srv.route("GET /.well-known/openid-configuration", [](http::request, http::response_writer w) {
            w.set_header("Content-Type", "application/json");
            (void)w.write(bytes_of("{\"issuer\":\"http://main\",\"token_endpoint\":\"http://main/token\",\"jwks_uri\":\"http://main/jwks\"}"));
        });
        auto serving = async::spawn(srv.async_serve(*l));
        auto p = oidc::provider::discover(string("http://main"));
        auto p2 = done(oidc::provider::async_discover(string("http://main")));
        const bool ok = p.has_value() && p2.has_value() && p->issuer() == "http://main" && p2->endpoints().token == "http://main/token";
        if (p) {
            p->close();
        }
        if (p2) {
            p2->close();
        }
        srv.close();
        (void)serving.wait();
        return ok;
    }

    struct OidcRoad {
        size_t steps = 0;
        size_t refused = 0;
    };

    SGCL_NOINLINE void oidc_road(const UnixHttpPeer& peer, const AsSecrets& s, const crypto::jose::jwk& key, std::string_view password, OidcRoad& r) {
        auto step = [&](int line, bool ok) {
            r.steps += ok ? 1 : 0;
            EXPECT_TRUE(ok) << "the road's step at line " << line;
        };
        // discovery through the program's client, its credentials asked for
        // by a 401; the client's own credentials reset once the provider
        // has its settings
        http::client given = given_client(peer, password);
        auto found = oidc::provider::discover(string(Issuer), given);
        given.credentials.reset();
        ASSERT_TRUE(found.has_value()) << text(found.error().message());
        const oidc::provider p = *found;
        const http::client given2 = given_client(peer, password);
        auto found2 = done(oidc::provider::async_discover(string(Issuer), given2));
        ASSERT_TRUE(found2.has_value());
        const oidc::provider p2 = *found2;
        step(__LINE__, p.issuer() == Issuer && p.metadata()["jwks_uri"].as_string() == "http://op.test/jwks" && p.endpoints().token == "http://op.test/token");
        // the client's configs in each form, each asking a token with its
        // secret (client_secret_basic)
        const oauth2::config c1 = p.config(string(ClientId), s.secret.view(), string("http://app.test/cb"), {string("profile")});
        const oauth2::config c2 = p.config(string(ClientId), crypto::secret_text(s.secret.view()), string("http://app.test/cb"));
        const oauth2::config c3 = p2.config({.client_id = string(ClientId), .client_secret = crypto::secret_text(s.secret.view()), .redirect_url = string("http://app.test/cb")});
        auto t1 = c1.client_credentials();
        step(__LINE__, t1.has_value());
        step(__LINE__, c2.client_credentials().has_value());
        auto t3 = c3.client_credentials();
        step(__LINE__, t3.has_value());
        // ID tokens verified (the keys fetched once), one for another client refused
        const oidc::provider::verify_options vo{.client_id = string(ClientId), .nonce = string("n-0")};
        step(__LINE__, p.verify(id_token_of(key, ClientId, "n-0"), vo).has_value());
        step(__LINE__, done(p.async_verify(id_token_of(key, ClientId, "n-0"), vo)).has_value());
        r.refused += p.verify(id_token_of(key, "another-client", "n-0"), vo) ? 0 : 1;
        // userinfo for the current token, both forms; another subject refused
        auto ui = p2.userinfo(*t3, string("ann"));
        step(__LINE__, ui.has_value() && (*ui)["email"].as_string() == "ann@example.test");
        step(__LINE__, done(p2.async_userinfo(*t3, string("ann"))).has_value());
        r.refused += p2.userinfo(*t3, string("bob")) ? 0 : 1;
        // closed: the keys dropped, a fetch refused
        p.close();
        p2.close();
        r.refused += p2.userinfo(*t3, string("ann")) ? 0 : 1;
        step(__LINE__, own_client_provider());
        c1.http.close();
        c3.http.close();
        given.close();   // the program's clients ended, as their page asks
        given2.close();
    }
}

// oidc::provider: discovery through the program's client (its Basic
// credentials asked for by a 401) in both forms, the metadata, the client's
// configs in each form, each asking a token with its secret, ID tokens
// verified, userinfo with the access token, close() and a fetch after it;
// discovery through the provider's own client. Nothing of the HTTP
// client's password, the client's secret or a token lies in a freed block
// or in managed memory
TEST(NetAuthSecretsWatch_Tests, OidcProviderLeavesNoSecretBehind) {
    const AsSecrets s;
    As as(s);
    Text<32> password;
    make_token(password, 24);
    const auto key = crypto::jose::jwk::generate(crypto::jose::algorithm::es256, {.kid = string("k1"), .alg = crypto::jose::algorithm::es256, .use = string("sig")});
    Op op(as, s, key, password.view());
    sgcl_test::TempDir dir("w");
    UnixHttpPeer peer((dir.path() / "op").string(), [&op](const PeerRequest& r, PeerAnswer& a) { op.serve(r, a); });
    Known k;
    s.name(k);
    k.add("http password", password.view());
    OidcRoad r;
    const Outcome o = run(k, false, [&] { oidc_road(peer, s, key, password.view(), r); });
    peer.stop();
    EXPECT_EQ(r.steps, 9u);
    EXPECT_EQ(r.refused, 3u);
    EXPECT_GE(op.challenged.load(), 2u) << "the client's credentials never asked for";
    expect_clean("oidc::provider", k, o);
}


// --- OpenID Connect: the resource server's middleware ---------------------------------

namespace {

    // A JWT access token (RFC 9068) of the provider's key: a bearer
    // credential, sent in a request's head
    string access_jwt(const crypto::jose::jwk& key, std::string_view aud, int64_t exp_from_now) {
        const int64_t now = time::now().unix_seconds();
        char claims[320];
        const int n = std::snprintf(claims, sizeof claims,
                                    "{\"iss\":\"http://op.test\",\"sub\":\"ann\",\"aud\":\"%.*s\",\"exp\":%lld,\"iat\":%lld,\"scope\":\"read write\",\"client_id\":\"watch-client\","
                                    "\"jti\":\"j%lld\"}",
                                    int(aud.size()), aud.data(), static_cast<long long>(now + exp_from_now), static_cast<long long>(now), static_cast<long long>(now));
        crypto::jose::sign_options so;
        so.header = value_of(encoding::json::parse("{\"typ\":\"at+jwt\"}"));
        return crypto::jose::jwt::sign(value_of(encoding::json::parse(std::string_view(claims, size_t(n)))), key, so);
    }

    // The library's server for the middleware, on a Unix socket of the
    // test's: its routes each behind one bearer_auth
    struct Resource {
        http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        Resource(const std::string& path, const oidc::bearer_auth& by_provider, const oidc::bearer_auth& by_keys, const oidc::bearer_auth& by_introspection)
        : listener(value_of(net::unix_domain::listen(string(path)))) {
            auto api = [](http::request r, http::response_writer w) {
                auto t = oidc::access_token_of(r);
                (void)w.write(bytes_of(t && t->subject == "ann" ? "taken" : "no claims"));
            };
            srv.route("/p/", by_provider.wrap(api));
            srv.route("/k/", by_keys.wrap(api));
            srv.route("/i/", by_introspection.wrap(api));
            serving = async::spawn(srv.async_serve(listener));
        }

        ~Resource() {
            srv.close();
            (void)serving.wait();
        }
    };

    // A request with a bearer token, by the test's own client (its bytes on
    // the stack, zeroed): the status
    int ask(const std::string& rs_path, const char* path, std::string_view token) {
        Text<512> field;
        field.put("Bearer ");
        field.put(token);
        return unix_get(rs_path, path, field.view());
    }

    struct BearerRoad {
        size_t taken = 0;
        size_t refused = 0;
    };

    SGCL_NOINLINE void bearer_road(const UnixHttpPeer& peer, const AsSecrets& s, As& as, const crypto::jose::jwk& key, std::string_view password,
                                   const std::string& rs_path, Known& k, BearerRoad& r) {
        const http::client given = given_client(peer, password);
        auto found = oidc::provider::discover(string(Issuer), given);
        ASSERT_TRUE(found.has_value()) << text(found.error().message());
        const oidc::provider p = *found;
        const oidc::bearer_auth by_provider(p, {.audience = string("api"), .scopes = {string("read")}});
        const oidc::bearer_auth by_keys(crypto::jose::jwk_set{key.public_key()}, string(Issuer), {.audience = string("api")});
        oauth2::config intro;
        intro.client_id = string(ClientId);
        intro.client_secret = crypto::secret_text(s.secret.view());
        intro.endpoints.introspection = "http://op.test/introspect";
        intro.http = client_of(peer);
        const oidc::bearer_auth by_introspection(intro, {.scopes = {string("read")}, .introspection_cache = std::chrono::minutes(1)});
        intro.client_secret.clear();
        // the cache's key (a white box: the middleware's state is its one word)
        static_assert(sizeof(oidc::bearer_auth) == sizeof(tracked_ptr<oidc::detail::BearerState>));
        const auto& state = *reinterpret_cast<const tracked_ptr<oidc::detail::BearerState>*>(&by_introspection);
        k.add("cache key", state->cache_key.as_span());
        {
            Resource rs(rs_path, by_provider, by_keys, by_introspection);
            // JWT access tokens: the provider's keys (fetched when first
            // needed), the program's; an expired one and one for another
            // resource refused. A JWT's every form a server would make is
            // the bytes its head holds (base64url, unreserved): not named
            const string jwt = access_jwt(key, "api", 600);
            const string old = access_jwt(key, "api", -600);
            const string other = access_jwt(key, "another-api", 600);
            r.taken += ask(rs_path, "/p/x", jwt.as_string_view()) == 200 ? 1 : 0;
            r.taken += ask(rs_path, "/k/x", jwt.as_string_view()) == 200 ? 1 : 0;
            r.refused += ask(rs_path, "/p/x", old.as_string_view()) == 401 ? 1 : 0;
            r.refused += ask(rs_path, "/k/x", other.as_string_view()) == 401 ? 1 : 0;
            // opaque tokens asked about by introspection, the answer kept in
            // the cache (the second ask sends nothing); one the server does
            // not know refused
            const size_t heard = as.heard;
            r.taken += ask(rs_path, "/i/x", s.access[1].view()) == 200 ? 1 : 0;
            r.taken += ask(rs_path, "/i/x", s.access[1].view()) == 200 ? 1 : 0;
            r.taken += as.heard == heard + 1 ? 1 : 0;
            r.taken += ask(rs_path, "/i/x", s.access[2].view()) == 200 ? 1 : 0;
            r.refused += ask(rs_path, "/i/x", s.refused.view()) == 401 ? 1 : 0;
            // closed: every request refused, the cache emptied, its key zeroed
            by_provider.close();
            by_keys.close();
            by_introspection.close();
            r.refused += ask(rs_path, "/p/x", jwt.as_string_view()) == 401 ? 1 : 0;
            r.refused += ask(rs_path, "/i/x", s.access[1].view()) == 401 ? 1 : 0;
        }
        p.close();
        given.close();   // the program's client ended, as its page asks
        intro.http.close();
    }
}

// oidc::bearer_auth, each constructor (the provider's keys, the program's,
// introspection with a cache), wrap() around a handler of the library's
// server and access_token_of() in it, close(); JWT and opaque tokens
// taken and refused. Nothing of the introspection client's secret, of the
// cache's key, of the HTTP client's password or of an opaque token's form
// in the introspection's body lies in a freed block or in managed memory.
// The resource's requests come from the test's own client on a Unix
// socket (zeroed stack buffers); the OP is the test's peer (the same)
TEST(NetAuthSecretsWatch_Tests, BearerAuthLeavesNoSecretBehind) {
    const AsSecrets s;
    As as(s);
    Text<32> password;
    make_token(password, 24);
    const auto key = crypto::jose::jwk::generate(crypto::jose::algorithm::es256, {.kid = string("k1"), .alg = crypto::jose::algorithm::es256, .use = string("sig")});
    Op op(as, s, key, password.view());
    sgcl_test::TempDir dir("w");
    UnixHttpPeer peer((dir.path() / "op").string(), [&op](const PeerRequest& r, PeerAnswer& a) { op.serve(r, a); });
    // The tokens the server hears in a head named by their form-urlencoded
    // texts alone, which only the introspection's body holds: their bytes
    // are the head's (DESIGN 1406), in freed blocks of the server's wire
    // as in its managed head
    Known k;
    k.add("client secret", s.secret.view());
    k.add("client secret", s.secret_form.view());
    k.add("http password", password.view());
    for (size_t i : {size_t(1), size_t(2)}) {
        k.add("token forms", s.access_form[i].view());
    }
    k.add("token forms", s.refused_form.view());
    BearerRoad r;
    const Outcome o = run(k, false, [&] { bearer_road(peer, s, as, key, password.view(), (dir.path() / "rs").string(), k, r); });
    peer.stop();
    EXPECT_EQ(r.taken, 6u);
    EXPECT_EQ(r.refused, 5u);
    EXPECT_EQ(k.parts_of("cache key"), 1u);
    expect_clean("oidc::bearer_auth", k, o);
}

namespace {
    // RFC 4648 5: base64url of bytes, without padding (JWS's form)
    template<size_t N>
    void put_base64url(Text<N>& out, std::string_view b) {
        static constexpr char U[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        size_t i = 0;
        for (; i + 3 <= b.size(); i += 3) {
            const unsigned v = unsigned(uint8_t(b[i])) << 16 | unsigned(uint8_t(b[i + 1])) << 8 | uint8_t(b[i + 2]);
            const char q[4] = {U[v >> 18], U[(v >> 12) & 63], U[(v >> 6) & 63], U[v & 63]};
            out.put(std::string_view(q, 4));
        }
        if (b.size() - i == 1) {
            const unsigned v = unsigned(uint8_t(b[i])) << 16;
            const char q[2] = {U[v >> 18], U[(v >> 12) & 63]};
            out.put(std::string_view(q, 2));
        } else if (b.size() - i == 2) {
            const unsigned v = unsigned(uint8_t(b[i])) << 16 | unsigned(uint8_t(b[i + 1])) << 8;
            const char q[3] = {U[v >> 18], U[(v >> 12) & 63], U[(v >> 6) & 63]};
            out.put(std::string_view(q, 3));
        }
    }

    // A JWT access token (RFC 9068) made on the stack (RFC 7515's compact
    // form, ES256 of RFC 7518 3.4: r || s over the SHA-256 of the signing
    // input): no text of the library holds it, so that what the watch finds
    // of it is the road's. The signature's 64 bytes in `signature`, whose
    // base64url is the token's third part
    template<size_t N>
    void own_jwt(Text<N>& out, unsigned char (&signature)[64], const crypto::p256::private_key& pk, std::string_view aud, int64_t exp_from_now) {
        const int64_t now = time::now().unix_seconds();
        char claims[320];
        const int n = std::snprintf(claims, sizeof claims,
                                    "{\"iss\":\"http://op.test\",\"sub\":\"ann\",\"aud\":\"%.*s\",\"exp\":%lld,\"iat\":%lld,\"scope\":\"read write\",\"client_id\":\"watch-client\"}",
                                    int(aud.size()), aud.data(), static_cast<long long>(now + exp_from_now), static_cast<long long>(now));
        put_base64url(out, "{\"alg\":\"ES256\",\"typ\":\"at+jwt\",\"kid\":\"k1\"}");
        out.put(".");
        put_base64url(out, std::string_view(claims, size_t(n)));
        const auto digest = crypto::sha256::of(bytes_of(out.view()));
        const auto sig = pk.sign_digest_raw(span<const byte>(digest.data(), digest.size()));
        out.put(".");
        put_base64url(out, std::string_view(reinterpret_cast<const char*>(sig.data()), sig.size()));
        static_assert(sizeof sig == sizeof signature);
        std::memcpy(signature, sig.data(), sizeof signature);
    }

    // The program's own request, its bearer token set by set_bearer_token
    // (the request's secret), served by a response_recorder through a route
    // behind each bearer_auth (the provider's keys, the program's,
    // introspection) or, `middleware` false, through the plain handler alone
    // (the control); the request's copy let go of by the page's way (set
    // empty) before the search. The statuses in `taken`
    SGCL_NOINLINE void own_token_road(const UnixHttpPeer& peer, const AsSecrets& s, const crypto::jose::jwk& key, std::string_view password,
                                      std::string_view jwt, bool middleware, size_t& taken) {
        const http::client given = given_client(peer, password);
        auto found = oidc::provider::discover(string(Issuer), given);
        ASSERT_TRUE(found.has_value()) << text(found.error().message());
        const oidc::provider p = *found;
        const oidc::bearer_auth by_provider(p, {.audience = string("api"), .scopes = {string("read")}});
        const oidc::bearer_auth by_keys(crypto::jose::jwk_set{key.public_key()}, string(Issuer), {.audience = string("api")});
        oauth2::config intro;
        intro.client_id = string(ClientId);
        intro.client_secret = crypto::secret_text(s.secret.view());
        intro.endpoints.introspection = "http://op.test/introspect";
        intro.http = client_of(peer);
        const oidc::bearer_auth by_introspection(intro, {.scopes = {string("read")}});
        intro.client_secret.clear();
        {
            http::server srv;
            auto api = [](http::request rq, http::response_writer w) {
                auto t = oidc::access_token_of(rq);
                (void)w.write(bytes_of(!t || t->subject == "ann" ? "taken" : "another subject"));
            };
            if (middleware) {
                srv.route("/p/", by_provider.wrap(api));
                srv.route("/k/", by_keys.wrap(api));
                srv.route("/i/", by_introspection.wrap(api));
            } else {
                srv.route("/p/", api);
                srv.route("/k/", api);
                srv.route("/i/", api);
            }
            auto served = [&](const char* path, std::string_view token) {
                http::request rq = http::test_request(string("GET"), string(path));
                rq.set_bearer_token(token);
                const http::response_recorder rec;
                rec.serve(srv, rq);
                rq.set_authorization(string_view());   // the request's copy zeroed now, as its page says
                return rec.status() == 200 ? size_t(1) : size_t(0);
            };
            taken += served("/p/x", jwt);
            taken += served("/k/x", jwt);
            taken += served("/i/x", s.access[1].view());
            srv.close();
        }
        by_provider.close();
        by_keys.close();
        by_introspection.close();
        p.close();
        given.close();
        intro.http.close();
    }
}

// oidc::bearer_auth's wrap() and access_token_of() on the program's own
// token (package 1607, round 1; the review's D2): a request the program
// built, its token set by set_bearer_token (a secret of the request, not a
// received head), served by http::response_recorder through each
// constructor's middleware: a JWT checked by the provider's keys and by the
// program's, an opaque token introspected. Nothing of the token (in every
// form; the opaque one also form-urlencoded, as the introspection's body
// carries it), of the introspection client's secret or of the HTTP client's
// password lies in a freed block or in managed memory once the request let
// go of its copy and everything closed. The same requests through the plain
// handler alone are the control.
// What it leaves out (package 1607, round 2; the review's D3): on the JWT
// road crypto::jose's parse of the token (jwt::verify, parse_unverified)
// keeps the header's and the payload's text and the signature decoded in
// managed memory it does not zero (src/crypto/jose.cpp:297-300,
// src/crypto/jose_state.h:56-60). That is the next stage's, by the owner's
// decision of 2026-12-01 (DESIGN 1607), with DESIGN 1406's inventory of
// received secrets. So the JWT is named by its signature's bytes, whose
// base64url is the token's third part: any copy of the token's text (D2's
// managed string, a plain one) is still found; and through bearer_auth the
// bytes alone, the form jose's parse keeps, are left out of the managed
// search. The header's and the claims' pieces are not named in either half:
// they are those of every token of the issuer (other cases' tokens among
// them)
TEST(NetAuthSecretsWatch_Tests, BearerAuthKeepsNoCopyOfTheProgramsToken) {
    const AsSecrets s;
    As as(s);
    Text<32> password;
    make_token(password, 24);
    const crypto::p256::private_key pk = crypto::p256::private_key::generate();
    const crypto::jose::jwk key(pk.clone(), {.kid = string("k1"), .alg = crypto::jose::algorithm::es256, .use = string("sig")});
    Op op(as, s, key, password.view());
    sgcl_test::TempDir dir("w");
    UnixHttpPeer peer((dir.path() / "op").string(), [&op](const PeerRequest& r, PeerAnswer& a) { op.serve(r, a); });
    Text<640> jwt;
    unsigned char signature[64];
    own_jwt(jwt, signature, pk, "api", 600);
    for (const bool middleware : {false, true}) {
        Known k;
        k.add("client secret", s.secret.view());
        k.add("client secret", s.secret_form.view());
        k.add("http password", password.view());
        // the JWT by its signature's bytes (their base64url: the token's
        // third part), as the case's head says
        if (middleware) {
            k.add_outside("the program's tokens", signature, sizeof signature, FormBytes,
                          "jose's parse of a token keeps its signature decoded (src/crypto/jose_state.h:56-60): the next stage's, by the owner's decision of 2026-12-01 (DESIGN 1607)");
        } else {
            k.add("the program's tokens", signature, sizeof signature);
        }
        k.add("the program's tokens", s.access[1].view());
        k.add("the program's tokens", s.access_form[1].view());
        size_t taken = 0;
        const Outcome o = run(k, false, [&] { own_token_road(peer, s, key, password.view(), jwt.view(), middleware, taken); });
        EXPECT_EQ(taken, 3u) << (middleware ? "through bearer_auth" : "the control");
        expect_clean(middleware ? "oidc::bearer_auth on the program's own token" : "the control: the plain handler", k, o);
    }
    peer.stop();
    crypto::detail::secure_zero(signature, sizeof signature);
}


// --- SAML: the service provider -----------------------------------------------------

namespace {
    namespace saml = sgcl::net::saml;

    std::string str(const string& s) {
        return std::string(s.as_string_view());
    }

    std::string when(int64_t seconds_from_now) {
        return str(time::datetime::from_unix(time::now().unix_seconds() + seconds_from_now, time::zone::utc()).to_string());
    }

    std::string b64_of(std::string_view s) {
        return str(encoding::base64::standard.encode(bytes_of(s)));
    }

    std::string form_value(std::string_view v) {
        Text<65536> t;
        put_percent(t, v);
        return std::string(t.view());
    }

    // The IdP of the case: its key (the test's, not watched: it signs what
    // the SP verifies) and its certificate
    struct Idp {
        crypto::p256::private_key key = crypto::p256::private_key::generate();
        crypto::x509::certificate cert = made(key);

        static crypto::x509::certificate made(const crypto::p256::private_key& k) {
            crypto::x509::certificate_template t;
            t.common_name = "idp.example.test";
            return value_of(crypto::x509::create_certificate(t, k));
        }

        std::string metadata() const {
            return "<md:EntityDescriptor xmlns:md=\"urn:oasis:names:tc:SAML:2.0:metadata\" xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\" entityID=\"https://idp.example.test\">"
                   "<md:IDPSSODescriptor protocolSupportEnumeration=\"urn:oasis:names:tc:SAML:2.0:protocol\"><md:KeyDescriptor use=\"signing\"><ds:KeyInfo><ds:X509Data>"
                   "<ds:X509Certificate>" +
                   str(encoding::base64::standard.encode(cert.raw())) +
                   "</ds:X509Certificate></ds:X509Data></ds:KeyInfo></md:KeyDescriptor>"
                   "<md:SingleLogoutService Binding=\"urn:oasis:names:tc:SAML:2.0:bindings:HTTP-Redirect\" Location=\"https://idp.example.test/slo\"/>"
                   "<md:SingleSignOnService Binding=\"urn:oasis:names:tc:SAML:2.0:bindings:HTTP-Redirect\" Location=\"https://idp.example.test/sso\"/>"
                   "</md:IDPSSODescriptor></md:EntityDescriptor>";
        }

        std::string sign(const std::string& xml, std::string_view id) const {
            crypto::xmldsig::sign_options o;
            o.id = string(id);
            o.insert_after = "Issuer";
            return str(value_of(crypto::xmldsig::sign_enveloped(string(xml), key, o)));
        }

        std::string assertion(std::string_view id, std::string_view in_response_to) const {
            return "<saml:Assertion xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\" ID=\"" + std::string(id) + "\" Version=\"2.0\" IssueInstant=\"" + when(0) +
                   "\"><saml:Issuer>https://idp.example.test</saml:Issuer><saml:Subject><saml:NameID>ann@example.test</saml:NameID>"
                   "<saml:SubjectConfirmation Method=\"urn:oasis:names:tc:SAML:2.0:cm:bearer\"><saml:SubjectConfirmationData Recipient=\"https://app.example.test/acs\" NotOnOrAfter=\"" +
                   when(300) + "\" InResponseTo=\"" + std::string(in_response_to) + "\"/></saml:SubjectConfirmation></saml:Subject><saml:Conditions NotBefore=\"" + when(-60) +
                   "\" NotOnOrAfter=\"" + when(300) +
                   "\"><saml:AudienceRestriction><saml:Audience>https://app.example.test</saml:Audience></saml:AudienceRestriction></saml:Conditions>"
                   "<saml:AuthnStatement AuthnInstant=\"" + when(-10) + "\" SessionIndex=\"_s1\"><saml:AuthnContext><saml:AuthnContextClassRef>"
                   "urn:oasis:names:tc:SAML:2.0:ac:classes:Password</saml:AuthnContextClassRef></saml:AuthnContext></saml:AuthnStatement></saml:Assertion>";
        }

        // A Response to the request, its assertion signed
        std::string response(std::string_view id, std::string_view in_response_to) const {
            return "<samlp:Response xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\" xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\" ID=\"_r" + std::string(id) +
                   "\" Version=\"2.0\" IssueInstant=\"" + when(0) + "\" Destination=\"https://app.example.test/acs\" InResponseTo=\"" + std::string(in_response_to) +
                   "\"><saml:Issuer>https://idp.example.test</saml:Issuer><samlp:Status><samlp:StatusCode Value=\"urn:oasis:names:tc:SAML:2.0:status:Success\"/>"
                   "</samlp:Status>" + sign(assertion(id, in_response_to), id) + "</samlp:Response>";
        }

        // The IdP's LogoutRequest by HTTP-POST, enveloped-signed
        std::string logout_request(std::string_view id) const {
            return sign("<samlp:LogoutRequest xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\" xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\" ID=\"" + std::string(id) +
                            "\" Version=\"2.0\" IssueInstant=\"" + when(0) +
                            "\" Destination=\"https://app.example.test/slo\"><saml:Issuer>https://idp.example.test</saml:Issuer><saml:NameID>ann@example.test</saml:NameID>"
                            "<samlp:SessionIndex>_s1</samlp:SessionIndex></samlp:LogoutRequest>",
                        id);
        }

        // The IdP's LogoutResponse to the SP's logout, by HTTP-POST
        std::string logout_response(std::string_view in_response_to) const {
            return sign("<samlp:LogoutResponse xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\" xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\" ID=\"_lo1\" Version=\"2.0\" "
                        "IssueInstant=\"" + when(0) + "\" Destination=\"https://app.example.test/slo\" InResponseTo=\"" + std::string(in_response_to) +
                            "\"><saml:Issuer>https://idp.example.test</saml:Issuer><samlp:Status><samlp:StatusCode Value=\"urn:oasis:names:tc:SAML:2.0:status:Success\"/>"
                            "</samlp:Status></samlp:LogoutResponse>",
                        "_lo1");
        }
    };

    saml::config sp_config(const saml::identity_provider& idp, const net::tls::identity& id) {
        saml::config c;
        c.entity_id = "https://app.example.test";
        c.acs_url = "https://app.example.test/acs";
        c.slo_url = "https://app.example.test/slo";
        c.idp = idp;
        c.identity = id;
        return c;
    }

    http::request posted(const char* target, std::string_view field, const std::string& xml) {
        auto req = http::test_request(string("POST"), string(target), string(std::string(field) + "=" + form_value(b64_of(xml))).as_string_view());
        req.set_header("Content-Type", "application/x-www-form-urlencoded");
        return req;
    }

    struct SamlRoad {
        size_t steps = 0;
        size_t refused = 0;
    };

    SGCL_NOINLINE void saml_road(const UnixHttpPeer& peer, const Idp& idp, net::tls::identity& p256_id, net::tls::identity& rsa_id, std::string_view password,
                                 SamlRoad& r) {
        auto step = [&](int line, bool ok) {
            r.steps += ok ? 1 : 0;
            EXPECT_TRUE(ok) << "the road's step at line " << line;
        };
        // the IdP's metadata fetched through the program's client, its
        // Basic credentials asked for by a 401; both forms
        const http::client first = given_client(peer, password);
        auto fetched = saml::identity_provider::fetch(string("http://idp.example.test/metadata"), first);
        ASSERT_TRUE(fetched.has_value()) << text(fetched.error().message());
        first.close();
        const http::client given = given_client(peer, password);
        auto fetched2 = done(saml::identity_provider::async_fetch(string("http://idp.example.test/metadata"), given));
        step(__LINE__, fetched2.has_value() && fetched2->sso_redirect_url == "https://idp.example.test/sso");
        given.close();
        // the SP of a P-256 key: its metadata, its requests (each signed),
        // a response taken by each form, a replay refused, the IdP's
        // logouts both ways
        const saml::service_provider sp(sp_config(*fetched, p256_id), saml::replay_cache(64));
        step(__LINE__, sp == sp && sp.settings().entity_id == "https://app.example.test");
        step(__LINE__, sp.metadata().as_string_view().find("X509Certificate") != std::string_view::npos);
        const saml::outgoing in1 = sp.login();
        const saml::outgoing in2 = sp.login(string_view("/home"));
        const saml::outgoing in3 = sp.login_post(string_view("/home"));
        step(__LINE__, in1.url.as_string_view().find("&Signature=") != std::string_view::npos && !in3.form_html.empty());
        auto a1 = sp.accept(string(b64_of(idp.response("_a1", in1.request_id.as_string_view()))).as_string_view(), string(), {in1.request_id});
        step(__LINE__, a1.has_value() && a1->name_id == "ann@example.test");
        r.refused += sp.accept(string(b64_of(idp.response("_a1", in1.request_id.as_string_view()))).as_string_view(), string(), {in1.request_id}) ? 0 : 1;
        step(__LINE__, sp.accept(posted("/acs", "SAMLResponse", idp.response("_a2", in2.request_id.as_string_view())), {in2.request_id}).has_value());
        step(__LINE__, done(sp.async_accept(posted("/acs", "SAMLResponse", idp.response("_a3", in3.request_id.as_string_view())), {in3.request_id})).has_value());
        const saml::outgoing out = sp.logout("ann@example.test", "_s1", "bye");
        step(__LINE__, out.url.as_string_view().find("&Signature=") != std::string_view::npos);
        auto lr = sp.accept_logout(posted("/slo", "SAMLRequest", idp.logout_request("_lr1")));
        step(__LINE__, lr.has_value() && lr->response_url.as_string_view().find("&Signature=") != std::string_view::npos);
        step(__LINE__, done(sp.async_accept_logout(posted("/slo", "SAMLRequest", idp.logout_request("_lr2")))).has_value());
        r.refused += sp.accept_logout(posted("/slo", "SAMLRequest", idp.logout_request("_lr1"))) ? 0 : 1;   // taken once
        step(__LINE__, sp.accept_logout_response(posted("/slo", "SAMLResponse", idp.logout_response(out.request_id.as_string_view())), {out.request_id}).has_value());
        step(__LINE__, done(sp.async_accept_logout_response(posted("/slo", "SAMLResponse", idp.logout_response(out.request_id.as_string_view())), {out.request_id})).has_value());
        // the SP of an RSA key: its requests signed with it
        const saml::service_provider sp2(sp_config(*fetched, rsa_id));
        step(__LINE__, sp2.login().url.as_string_view().find("&Signature=") != std::string_view::npos && !sp2.login_post().form_html.empty());
        step(__LINE__, sp2.logout("ann@example.test", "_s1").url.as_string_view().find("&Signature=") != std::string_view::npos);
        // the identities closed: no request goes unsigned, and a new SP of
        // a closed one is refused
        p256_id.close();
        rsa_id.close();
        try {
            (void)sp.login();
        } catch (const std::logic_error&) {
            ++r.refused;
        }
        try {
            (void)sp2.logout("ann@example.test", "_s1");
        } catch (const std::logic_error&) {
            ++r.refused;
        }
        try {
            const saml::service_provider sp3(sp_config(*fetched, p256_id));
        } catch (const std::invalid_argument&) {
            ++r.refused;
        }
    }
}

// saml::service_provider of a P-256 key and of an RSA key: the IdP's
// metadata fetched through the program's client (its Basic credentials
// asked for), the SP's metadata, requests of sign-in and logout (each
// signed with the SP's key), responses taken by each form and a replay
// refused, the IdP's logouts both ways, the identities closed and what is
// refused then. Nothing of the SP's keys or of the HTTP client's password
// lies in a freed block or in managed memory
TEST(NetAuthSecretsWatch_Tests, SamlServiceProviderLeavesNoKeyBehind) {
    const Idp idp;
    const Pki pki;
    const Pki::Leaf leaf = pki.leaf("app.example.test");
    const auto rsa = crypto::rsa::private_key::generate(2048);
    crypto::x509::certificate_template t;
    t.common_name = "app.example.test";
    const crypto::x509::certificate rsa_cert = value_of(crypto::x509::create_certificate(t, rsa));
    Text<32> password;
    make_token(password, 24);
    Text<96> basic;
    {
        Text<64> pair;
        pair.put("ann:");
        pair.put(password.view());
        basic.put("Basic ");
        put_base64(basic, pair.view());
    }
    const std::string metadata = idp.metadata();
    std::atomic<size_t> challenged{0};
    sgcl_test::TempDir dir("w");
    UnixHttpPeer peer((dir.path() / "idp").string(), [&](const PeerRequest& req, PeerAnswer& a) {
        if (req.header("Authorization") != basic.view()) {
            challenged.fetch_add(1);
            a.status(401);
            a.header("WWW-Authenticate", "Basic realm=\"idp\"");
            return;
        }
        a.header("Content-Type", "application/samlmetadata+xml");
        a.body(metadata);
    });
    Known k;
    k.add("http password", password.view());
    Scalar(leaf.key).add_to(k, "sp p256 key");
    ssh_watch::add_rsa(k, "sp rsa key", rsa);
    SamlRoad r;
    const Outcome o = run(k, false, [&] {
        auto p256_id = value_of(net::tls::identity::from_key(leaf.chain, leaf.key));
        auto rsa_id = value_of(net::tls::identity::from_pem(string(str(encoding::pem("CERTIFICATE", vector<byte>(rsa_cert.raw().begin(), rsa_cert.raw().end())).to_string())),
                                                                  rsa.to_pem().as_span()));
        saml_road(peer, idp, p256_id, rsa_id, password.view(), r);
    });
    peer.stop();
    EXPECT_EQ(r.steps, 14u);
    EXPECT_EQ(r.refused, 5u);
    EXPECT_GE(challenged.load(), 2u) << "the client's credentials never asked for";
    expect_clean("saml::service_provider", k, o);
}
