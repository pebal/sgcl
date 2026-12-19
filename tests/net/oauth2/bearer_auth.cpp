//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::oidc::bearer_auth, the resource server's side (RFC 6750, RFC 9068,
// RFC 7662): JWT access tokens of keys of the program's and of a provider
// found by discovery (a key rotated fetched again), each refusal with its
// status and challenge (no token, another scheme, an empty one, a token
// tampered with, typ, aud, iss, exp and the leeway, a scope missing),
// access_token_of and authenticated_user; introspection against a server
// of the test's (active, not, another audience, expired, the cache, the
// endpoint down) and against the Go authorization server (go_oauth).
#include <tests/net/oauth2/go_as.h>
#include <sgcl/net/oidc.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <src/net/oidc/bearer_auth_state.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>

using namespace sgcl;
using oauth2_test::GoAs;
using oauth2_test::text;
namespace jose = sgcl::crypto::jose;
namespace http = sgcl::net::http;

namespace {
    const char* const Issuer = "https://login.example";
    const char* const Audience = "https://api.example";

    struct Answer {
        int status = 0;
        std::string challenge;
        std::string body;
    };

    Answer ask(const http::server& s, const std::string& authorization, bool with = true) {
        auto req = http::test_request("GET", "/orders");
        if (with) {
            req.set_header("Authorization", sgcl::string(authorization));
        }
        http::response_recorder rec;
        rec.serve(s, req);
        return Answer{rec.status(), text(rec.header("WWW-Authenticate")), text(rec.body())};
    }

    // A route that answers with what the middleware attached
    http::server protected_by(const net::oidc::bearer_auth& auth) {
        http::server s;
        s.use(auth);
        s.route("/orders", [](http::request r, http::response_writer w) {
            auto t = net::oidc::access_token_of(r);
            std::string out = text(r.authenticated_user());
            if (t) {
                out += "|" + text(t->subject) + "|" + text(t->client_id) + "|" + text(t->issuer) + "|";
                for (auto& sc : t->scopes) {
                    out += text(sc) + ",";
                }
                out += "|" + std::to_string(t->audience.size()) + "|" + (t->expiry ? "exp" : "none");
            }
            w.write(sgcl::string(out));
        });
        return s;
    }

    encoding::json claims(int64_t exp_in, const char* scope = "orders:read orders:write") {
        return encoding::json::object({{"iss", Issuer}, {"sub", "ann"}, {"aud", Audience}, {"client_id", "web"}, {"scope", scope},
                                       {"exp", time::now().unix_seconds() + exp_in}, {"iat", time::now().unix_seconds()}, {"jti", "1"}});
    }

    sgcl::string at_jwt(const encoding::json& c, const jose::jwk& key, const char* typ = "at+jwt") {
        jose::sign_options so;
        so.header = encoding::json::object({{"typ", typ}});
        return jose::jwt::sign(c, key, so);
    }
}

TEST(BearerAuth_Tests, JwtOfKeysOfTheProgram) {
    auto key = jose::jwk::generate(jose::algorithm::es256, {.kid = "k1"});
    auto other = jose::jwk::generate(jose::algorithm::es256, {.kid = "k1"});
    net::oidc::bearer_auth::options o;
    o.audience = Audience;
    o.scopes = {sgcl::string("orders:read")};
    o.realm = "api \"v1\"";
    auto s = protected_by(net::oidc::bearer_auth(jose::jwk_set{key.public_key()}, Issuer, o));
    // let in: the subject, the client, the scopes, the audience, the expiry
    auto good = ask(s, "Bearer " + text(at_jwt(claims(3600), key)));
    EXPECT_EQ(good.status, 200);
    EXPECT_EQ(good.body, "ann|ann|web|https://login.example|orders:read,orders:write,|1|exp");
    EXPECT_EQ(ask(s, "bearer   " + text(at_jwt(claims(3600), key)) + "  ").status, 200);   // the scheme's case, blanks
    EXPECT_EQ(ask(s, "Bearer " + text(at_jwt(claims(3600), key, "application/AT+JWT"))).status, 200);
    // no token, another scheme: the challenge alone
    auto none = ask(s, "", false);
    EXPECT_EQ(none.status, 401);
    EXPECT_EQ(none.challenge, "Bearer realm=\"api \\\"v1\\\"\"");
    EXPECT_EQ(ask(s, "Basic YTpi").challenge, none.challenge);
    EXPECT_EQ(ask(s, "Bearer").status, 401);   // no blank after the scheme: another scheme
    // blanks after the scheme alone: the field is trimmed, no token, the challenge alone
    auto empty = ask(s, "Bearer    ");
    EXPECT_EQ(empty.status, 401);
    EXPECT_EQ(empty.challenge, none.challenge);
    // refused tokens
    std::string tampered = text(at_jwt(claims(3600), key));
    tampered[tampered.size() - 5] = tampered[tampered.size() - 5] == 'A' ? 'B' : 'A';
    for (const std::string& bad : {tampered, text(at_jwt(claims(3600), other)), text(at_jwt(claims(3600), key, "JWT")), text(at_jwt(claims(-3600), key)),
                                   text(at_jwt(claims(3600).set("aud", "https://other.example"), key)),
                                   text(at_jwt(claims(3600).set("iss", "https://elsewhere"), key)), text(at_jwt(claims(3600).erase("exp"), key)),
                                   std::string("not.a.jwt"), std::string("x")}) {
        SCOPED_TRACE(bad);
        auto a = ask(s, "Bearer " + bad);
        EXPECT_EQ(a.status, 401);
        EXPECT_EQ(a.challenge.rfind("Bearer realm=\"api \\\"v1\\\"\", error=\"invalid_token\", error_description=\"", 0), 0u) << a.challenge;
    }
    // within the leeway
    EXPECT_EQ(ask(s, "Bearer " + text(at_jwt(claims(-30), key))).status, 200);
    // aud as an array holding ours
    EXPECT_EQ(ask(s, "Bearer " + text(at_jwt(claims(3600).set("aud", encoding::json::array({"x", Audience})), key))).status, 200);
    // a scope missing: 403 and the scopes needed
    auto scope = ask(s, "Bearer " + text(at_jwt(claims(3600, "orders:write"), key)));
    EXPECT_EQ(scope.status, 403);
    EXPECT_NE(scope.challenge.find("error=\"insufficient_scope\""), std::string::npos);
    EXPECT_NE(scope.challenge.find("scope=\"orders:read\""), std::string::npos);
    EXPECT_EQ(ask(s, "Bearer " + text(at_jwt(claims(3600, "orders:readx"), key))).status, 403);
    EXPECT_EQ(ask(s, "Bearer " + text(at_jwt(claims(3600, ""), key))).status, 403);
    // typ not required; no realm, no scopes
    net::oidc::bearer_auth::options loose;
    loose.audience = Audience;
    loose.require_jwt_type = false;
    loose.leeway = std::chrono::seconds(5);
    auto l = protected_by(net::oidc::bearer_auth(jose::jwk_set{key.public_key()}, Issuer, loose));
    EXPECT_EQ(ask(l, "Bearer " + text(at_jwt(claims(3600, ""), key, "JWT"))).status, 200);
    EXPECT_EQ(ask(l, "Bearer " + text(at_jwt(claims(-30), key))).status, 401);
    EXPECT_EQ(ask(l, "", false).challenge, "Bearer");
    // a token without a sub: the client is the user
    EXPECT_EQ(ask(l, "Bearer " + text(at_jwt(claims(3600).erase("sub"), key))).body.substr(0, 4), "web|");
}

TEST(BearerAuth_Tests, Construction) {
    auto key = jose::jwk::generate(jose::algorithm::es256);
    EXPECT_THROW(net::oidc::bearer_auth(jose::jwk_set{key.public_key()}, Issuer, {}), invalid_argument);
    net::oauth2::config c;
    EXPECT_THROW(net::oidc::bearer_auth(c, {}), invalid_argument);
    c.endpoints.introspection = "http://127.0.0.1:1/introspect";
    EXPECT_NO_THROW(net::oidc::bearer_auth(c, {}));   // no audience needed: the server answers for its tokens
    // a copy is the same middleware; a request not through it has no token
    net::oidc::bearer_auth::options o;
    o.audience = Audience;
    net::oidc::bearer_auth a(jose::jwk_set{key.public_key()}, Issuer, o);
    net::oidc::bearer_auth b = a;
    auto s = protected_by(b);
    EXPECT_EQ(ask(s, "Bearer " + text(at_jwt(claims(3600), key))).status, 200);
    EXPECT_FALSE(net::oidc::access_token_of(http::test_request("GET", "/")));
    // wrap: one route
    http::server one;
    one.route("/a", a.wrap([](http::request, http::response_writer w) { w.write("in"); }));
    one.route("/b", [](http::request, http::response_writer w) { w.write("open"); });
    http::response_recorder ra;
    ra.serve(one, http::test_request("GET", "/a"));
    EXPECT_EQ(ra.status(), 401);
    http::response_recorder rb;
    rb.serve(one, http::test_request("GET", "/b"));
    EXPECT_EQ(rb.body(), "open");
}

// The provider's keys: fetched at the first token, kept, fetched again
// for a key the set lacks
TEST(BearerAuth_Tests, ProviderKeys) {
    http::server srv;
    tracked_ptr jwks = make_tracked<sgcl::string>();
    tracked_ptr issuer = make_tracked<sgcl::string>();
    tracked_ptr fetched = make_tracked<std::atomic<int>>(0);
    srv.route("GET /.well-known/openid-configuration", [issuer](http::request, http::response_writer w) {
        w.write(sgcl::string("{\"issuer\":\"" + text(*issuer) + "\",\"jwks_uri\":\"" + text(*issuer) + "/keys\",\"token_endpoint\":\"" + text(*issuer) + "/token\"}"));
    });
    srv.route("GET /keys", [jwks, fetched](http::request, http::response_writer w) {
        ++*fetched;
        w.write(*jwks);
    });
    http::test_server ts(srv);
    *issuer = ts.url();
    auto k1 = jose::jwk::generate(jose::algorithm::es256, {.kid = "k1"});
    auto k2 = jose::jwk::generate(jose::algorithm::rs256, {.kid = "k2"});
    *jwks = jose::jwk_set{k1.public_key()}.to_json();
    auto p = net::oidc::provider::discover(*issuer);
    ASSERT_TRUE(p) << text(p.error().message());
    net::oidc::bearer_auth::options o;
    o.audience = Audience;
    auto s = protected_by(net::oidc::bearer_auth(*p, o));
    auto c = [&](int64_t exp_in) {
        return claims(exp_in).set("iss", *issuer);
    };
    EXPECT_EQ(fetched->load(), 0);
    EXPECT_EQ(ask(s, "Bearer " + text(at_jwt(c(3600), k1))).status, 200);
    EXPECT_EQ(fetched->load(), 1);
    EXPECT_EQ(ask(s, "Bearer " + text(at_jwt(c(3600), k1))).status, 200);
    EXPECT_EQ(fetched->load(), 1);
    // the provider rotated its keys: a fresh provider fetches the new set
    *jwks = jose::jwk_set{k1.public_key(), k2.public_key()}.to_json();
    auto q = net::oidc::provider::discover(*issuer);
    ASSERT_TRUE(q);
    auto s2 = protected_by(net::oidc::bearer_auth(*q, o));
    EXPECT_EQ(ask(s2, "Bearer " + text(at_jwt(c(3600), k2))).status, 200);
    // a key of no set: refused
    auto k3 = jose::jwk::generate(jose::algorithm::es256, {.kid = "k3"});
    EXPECT_EQ(ask(s2, "Bearer " + text(at_jwt(c(3600), k3))).status, 401);
    // the keys cannot be fetched: refused, not let in
    *jwks = "not json";
    auto r = net::oidc::provider::discover(*issuer);
    ASSERT_TRUE(r);
    auto s3 = protected_by(net::oidc::bearer_auth(*r, o));
    auto a = ask(s3, "Bearer " + text(at_jwt(c(3600), k1)));
    EXPECT_EQ(a.status, 401);
    EXPECT_NE(a.challenge.find("invalid_token"), std::string::npos);
}

// Introspection against a server of the test's: each answer, the cache
TEST(BearerAuth_Tests, Introspection) {
    http::server srv;
    tracked_ptr calls = make_tracked<std::atomic<int>>(0);
    srv.route("POST /introspect", [calls](http::request r, http::response_writer w) -> async::task<> {
        ++*calls;
        auto f = co_await r.async_form();
        const std::string t = f ? text(f->get("token")) : "";
        const int64_t now = time::now().unix_seconds();
        std::string body;
        if (t == "good" || t == "good2") {
            body = "{\"active\":true,\"scope\":\"orders:read\",\"client_id\":\"web\",\"sub\":\"ann\",\"aud\":\"" + std::string(Audience) + "\",\"exp\":" +
                   std::to_string(now + 3600) + "}";
        } else if (t == "noaud") {
            body = "{\"active\":true,\"scope\":\"orders:read\",\"client_id\":\"svc\"}";
        } else if (t == "otheraud") {
            body = "{\"active\":true,\"scope\":\"orders:read\",\"aud\":[\"x\",\"y\"]}";
        } else if (t == "expired") {
            body = "{\"active\":true,\"scope\":\"orders:read\",\"exp\":" + std::to_string(now - 10) + "}";
        } else if (t == "noscope") {
            body = "{\"active\":true,\"scope\":\"profile\",\"client_id\":\"web\"}";
        } else if (t == "broken") {
            w.set_status(500);
            body = "{}";
        } else {
            body = "{\"active\":false}";
        }
        w.write(sgcl::string(body));
    });
    http::test_server ts(srv);
    net::oauth2::config c;
    c.client_id = "api";
    c.client_secret = "api-secret";
    c.endpoints.introspection = ts.url() + "/introspect";
    net::oidc::bearer_auth::options o;
    o.audience = Audience;
    o.scopes = {sgcl::string("orders:read")};
    auto s = protected_by(net::oidc::bearer_auth(c, o));
    auto good = ask(s, "Bearer good");
    EXPECT_EQ(good.status, 200);
    EXPECT_EQ(good.body, "ann|ann|web||orders:read,|1|exp");
    EXPECT_EQ(ask(s, "Bearer noaud").body, "svc||svc||orders:read,|0|none");   // no sub: the client is the user; no aud: not checked
    for (const char* bad : {"inactive", "otheraud", "expired", "broken"}) {
        SCOPED_TRACE(bad);
        auto a = ask(s, std::string("Bearer ") + bad);
        EXPECT_EQ(a.status, 401);
        EXPECT_NE(a.challenge.find("invalid_token"), std::string::npos);
    }
    EXPECT_EQ(ask(s, "Bearer noscope").status, 403);
    // no cache: asked every time
    int before = calls->load();
    (void)ask(s, "Bearer good");
    (void)ask(s, "Bearer good");
    EXPECT_EQ(calls->load(), before + 2);
    // a cache: an active answer kept, an inactive one never
    o.introspection_cache = std::chrono::minutes(1);
    auto cached = protected_by(net::oidc::bearer_auth(c, o));
    before = calls->load();
    EXPECT_EQ(ask(cached, "Bearer good2").status, 200);
    EXPECT_EQ(ask(cached, "Bearer good2").status, 200);
    EXPECT_EQ(calls->load(), before + 1);
    (void)ask(cached, "Bearer inactive");
    (void)ask(cached, "Bearer inactive");
    EXPECT_EQ(calls->load(), before + 3);
    // the endpoint down
    c.endpoints.introspection = "http://127.0.0.1:1/introspect";
    auto down = protected_by(net::oidc::bearer_auth(c, o));
    auto d = ask(down, "Bearer good");
    EXPECT_EQ(d.status, 401);
    EXPECT_NE(d.challenge.find("introspection failed"), std::string::npos);
}

// DESIGN 778: the introspection cache keeps an answer under a keyed digest of
// the token (HMAC-SHA256 under the state's random 32-byte key), never the
// token (RULES 3.17; a key from input, RULES 5): after a request the cache
// holds no 8 bytes in a row of the token, its key is the digest; the same
// token again is answered from the cache (the endpoint asked once), another
// token misses. White-box: the middleware's state made and asked as
// bearer_serve asks it. On 64964f204 the cache was keyed by the token's text:
// the token was found in the cache
TEST(BearerAuth_Tests, TheIntrospectionCacheHoldsNoByteOfTheToken) {
    http::server srv;
    tracked_ptr calls = make_tracked<std::atomic<int>>(0);
    srv.route("POST /introspect", [calls](http::request r, http::response_writer w) -> async::task<> {
        ++*calls;
        (void)co_await r.async_form();
        w.write(sgcl::string("{\"active\":true,\"scope\":\"orders:read\",\"client_id\":\"web\",\"sub\":\"ann\",\"exp\":" +
                             std::to_string(time::now().unix_seconds() + 3600) + "}"));
    });
    http::test_server ts(srv);
    net::oauth2::config c;
    c.client_id = "api";
    c.client_secret = "api-secret";
    c.endpoints.introspection = ts.url() + "/introspect";
    tracked_ptr s = make_tracked<net::oidc::detail::BearerState>();
    s->introspection = c;
    s->cache = std::chrono::minutes(1);
    const std::string token = "opaque-access-token-0123456789abcdefghijklmnopqrstuvwxyz";
    const std::string other = "another-access-token-zyxwvutsrqponmlkjihgfedcba9876543210";
    auto first = net::oidc::detail::introspect(s, crypto::secret_text(token)).wait();
    ASSERT_TRUE(first) << text(first.error());
    EXPECT_EQ(text(first->subject), "ann");
    EXPECT_EQ(calls->load(), 1);
    {
        std::lock_guard<std::mutex> g(s->cache_lock);
        ASSERT_EQ(s->cached.size(), 1u);
        for (auto& [key, kept] : s->cached) {
            const std::string_view k = key.as_string_view();
            for (size_t i = 0; i + 8 <= token.size(); ++i) {
                EXPECT_EQ(k.find(std::string_view(token).substr(i, 8)), std::string_view::npos) << "the token's bytes at " << i << " in the cache's key";
            }
            const std::string answer = text(kept.second->claims.to_string());
            EXPECT_EQ(answer.find(token), std::string::npos) << "the token in the answer kept";
            // DESIGN778-FORM: the key is the digest of the token under the state's key
            const auto mac = crypto::hmac<crypto::sha256>::of(slice<const byte>(sgcl::string(token)), s->cache_key.as_span());
            EXPECT_EQ(k, std::string_view(reinterpret_cast<const char*>(mac.data()), mac.size()));
        }
    }
    auto again = net::oidc::detail::introspect(s, crypto::secret_text(token)).wait();
    ASSERT_TRUE(again);
    EXPECT_EQ(text(again->subject), "ann");
    EXPECT_EQ(calls->load(), 1) << "the same token is answered from the cache";
    auto miss = net::oidc::detail::introspect(s, crypto::secret_text(other)).wait();
    ASSERT_TRUE(miss);
    EXPECT_EQ(calls->load(), 2) << "another token is asked about";
    std::lock_guard<std::mutex> g(s->cache_lock);
    EXPECT_EQ(s->cached.size(), 2u);
    for (auto& [key, kept] : s->cached) {
        EXPECT_EQ(key.size(), 32u);
        EXPECT_EQ(key.as_string_view().find(std::string_view(other).substr(0, 8)), std::string_view::npos);
    }
}

// An introspection cache of duration::max() (DESIGN 1091): an answer kept to
// its exp (the cache's point the request's time plus the cache saturated at
// the end of int64_t, then bounded by what is left of the exp), one without
// exp until the process ends; the same token again answered from the cache,
// the endpoint asked once. Before, now + duration::max() overflowed into the
// past and nothing was ever answered from the cache. White-box, as
// bearer_serve asks the state
TEST(BearerAuth_Tests, AnIntrospectionCacheOfMaxKeepsTheAnswerToItsExp) {
    http::server srv;
    tracked_ptr calls = make_tracked<std::atomic<int>>(0);
    tracked_ptr exp = make_tracked<std::atomic<int64_t>>(0);   // the answer's exp (seconds); 0: none
    srv.route("POST /introspect", [calls, exp](http::request r, http::response_writer w) -> async::task<> {
        ++*calls;
        (void)co_await r.async_form();
        const int64_t e = exp->load();
        w.write(sgcl::string("{\"active\":true,\"scope\":\"orders:read\",\"client_id\":\"web\",\"sub\":\"ann\"" +
                             (e ? ",\"exp\":" + std::to_string(e) : std::string()) + "}"));
    });
    http::test_server ts(srv);
    net::oauth2::config c;
    c.client_id = "api";
    c.client_secret = "api-secret";
    c.endpoints.introspection = ts.url() + "/introspect";
    tracked_ptr s = make_tracked<net::oidc::detail::BearerState>();
    s->introspection = c;
    s->cache = duration::max();
    auto steady_ns = [] {
        return int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(sgcl::clock::now().time_since_epoch()).count());
    };
    // an answer with exp an hour ahead: kept, to that exp
    const int64_t w0 = time::now().unix_nano();   // the wall clock before the call
    exp->store(w0 / 1000000000 + 3600);
    const int64_t exp_ns = exp->load() * 1000000000;   // the answer's exp as the library reads it (whole seconds)
    const int64_t before = steady_ns();
    auto first = net::oidc::detail::introspect(s, crypto::secret_text("token-with-an-exp")).wait();
    const int64_t after = steady_ns();
    const int64_t w1 = time::now().unix_nano();   // the wall clock after the call
    ASSERT_TRUE(first) << text(first.error());
    EXPECT_EQ(calls->load(), 1);
    auto again = net::oidc::detail::introspect(s, crypto::secret_text("token-with-an-exp")).wait();
    ASSERT_TRUE(again);
    EXPECT_EQ(text(again->subject), "ann");
    EXPECT_EQ(calls->load(), 1) << "the same token is answered from the cache";
    {
        std::lock_guard<std::mutex> g(s->cache_lock);
        ASSERT_EQ(s->cached.size(), 1u);
        const int64_t until = s->cached.begin()->second.first;
        // The library's arithmetic, exactly: until = n + (exp_ns - w), n the
        // steady clock read where introspect starts, w the wall clock read at
        // the cache line after the endpoint answered (the cache's own point,
        // n + duration::max(), saturated and so the greater). before <= n <=
        // after, and w0 <= w <= w1 (the wall clock read in that order, not
        // stepped back meanwhile), so before + exp_ns - w1 <= until <= after +
        // exp_ns - w0: bounds with no margin, whatever the call's time
        EXPECT_GE(until, before + exp_ns - w1);
        EXPECT_LE(until, after + exp_ns - w0);
    }
    // an answer without exp: kept until the process ends
    exp->store(0);
    auto none = net::oidc::detail::introspect(s, crypto::secret_text("token-without-an-exp")).wait();
    ASSERT_TRUE(none) << text(none.error());
    EXPECT_EQ(calls->load(), 2);
    auto none_again = net::oidc::detail::introspect(s, crypto::secret_text("token-without-an-exp")).wait();
    ASSERT_TRUE(none_again);
    EXPECT_EQ(calls->load(), 2) << "the same token is answered from the cache";
    std::lock_guard<std::mutex> g(s->cache_lock);
    ASSERT_EQ(s->cached.size(), 2u);
    int64_t latest = 0;
    for (auto& [key, kept] : s->cached) {
        latest = std::max(latest, kept.first);
    }
    EXPECT_EQ(latest, std::numeric_limits<int64_t>::max());
}

// Introspection at the Go authorization server: its token let in, a revoked one not
TEST(BearerAuth_Tests, IntrospectionAgainstGo) {
    GoAs as;
    if (as.base.empty()) {
        GTEST_SKIP() << "no go";
    }
    auto cfg = as.config("web", "web-secret");
    auto t = cfg.client_credentials();
    ASSERT_TRUE(t) << text(t.error().message());
    net::oidc::bearer_auth::options o;
    o.scopes = {sgcl::string("read")};
    auto s = protected_by(net::oidc::bearer_auth(cfg, o));
    const std::string at(t->access_token.as_string_view());
    auto a = ask(s, "Bearer " + at);
    EXPECT_EQ(a.status, 200) << a.challenge;
    ASSERT_TRUE(cfg.revoke(t->access_token.as_string_view(), "access_token"));
    EXPECT_EQ(ask(s, "Bearer " + at).status, 401);
}

// The audit's finding net-mail-cloud 15 (DESIGN 540): an empty issuer is
// refused at construction (jwt::verify checks iss only when it is given, so
// a token of any issuer was taken), and a token naming no subject and no
// client is refused, never let in as the user ""
TEST(BearerAuthAudit, IssuerRequiredAndNobodyRefused) {
    auto key = jose::jwk::generate(jose::algorithm::es256);
    net::oidc::bearer_auth::options o;
    o.audience = Audience;
    EXPECT_THROW(net::oidc::bearer_auth(jose::jwk_set{key.public_key()}, "", o), invalid_argument);
    // with the issuer: a token of another issuer refused
    auto s = protected_by(net::oidc::bearer_auth(jose::jwk_set{key.public_key()}, Issuer, o));
    auto foreign = claims(3600);
    foreign = foreign.set("iss", "https://evil.example");
    EXPECT_EQ(ask(s, "Bearer " + text(at_jwt(foreign, key))).status, 401);
    EXPECT_EQ(ask(s, "Bearer " + text(at_jwt(claims(3600), key))).status, 200);
    // introspection: an active token of no sub and no client_id refused
    http::server srv;
    srv.route("POST /introspect", [](http::request r, http::response_writer w) -> async::task<> {
        auto f = co_await r.async_form();
        const std::string t = f ? text(f->get("token")) : "";
        if (t == "nobody") {
            w.write(sgcl::string("{\"active\":true,\"scope\":\"orders:read\"}"));
        } else if (t == "nobody-noscope") {
            w.write(sgcl::string("{\"active\":true,\"scope\":\"profile\"}"));
        } else if (t == "client") {
            w.write(sgcl::string("{\"active\":true,\"scope\":\"orders:read\",\"client_id\":\"svc\"}"));
        } else {
            w.write(sgcl::string("{\"active\":false}"));
        }
    });
    http::test_server ts(srv);
    net::oauth2::config c;
    c.client_id = "api";
    c.client_secret = "api-secret";
    c.endpoints.introspection = ts.url() + "/introspect";
    // a scope asked, so that a token of nobody and of the wrong scope would
    // be 403 if its scopes were looked at first
    net::oidc::bearer_auth::options scoped = o;
    scoped.scopes = {sgcl::string("orders:read")};
    auto i = protected_by(net::oidc::bearer_auth(c, scoped));
    auto nobody = ask(i, "Bearer nobody");
    EXPECT_EQ(nobody.status, 401);
    EXPECT_NE(nobody.challenge.find("invalid_token"), std::string::npos) << nobody.challenge;
    EXPECT_NE(nobody.challenge.find("no subject"), std::string::npos) << nobody.challenge;
    EXPECT_EQ(nobody.body.find("|"), std::string::npos);   // the handler never ran
    EXPECT_EQ(ask(i, "Bearer nobody-noscope").status, 401);   // invalid before its scopes are looked at
    auto client = ask(i, "Bearer client");
    EXPECT_EQ(client.status, 200);
    EXPECT_EQ(client.body.substr(0, 4), "svc|");
}
